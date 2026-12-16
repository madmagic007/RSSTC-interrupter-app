#include "BursterModule.h"

#include <driver/gptimer.h>
#include <freertos/FreeRTOS.h>

#include "BLEEngine.h"
#include "PulseGenerator.h"
#include "capabilities/CapabilityRegistry.h"
#include "capabilities/NumberCapability.h"
#include "telemetry/NumberTelemetry.h"
#include "telemetry/OcpUvloTelemetry.h"

static constexpr uint8_t OUTPUT_PIN = 14;
static constexpr uint32_t TIMER_RESOLUTION_HZ = 1000000;
static constexpr uint32_t MAX_PULSE_ON_TIME_US = 50;
static constexpr uint32_t MIN_PULSE_ON_TIME_US = 10;
static constexpr uint32_t MIN_INTER_PULSE_OFF_TIME_US = 50;
static constexpr uint32_t MAX_BURST_DURATION_US = 1000;
static constexpr uint32_t MAX_ACTUAL_BURST_DURATION_US =
    MAX_BURST_DURATION_US + 4;
static constexpr uint8_t MAX_PULSES_PER_BURST = 10;
static constexpr uint32_t INITIAL_BURST_DELAY_US = 1000;
static constexpr uint32_t DUTY_TENTHS_SCALE = 1000;

struct BurstPattern {
    bool enabled = false;
    uint8_t pulseCount = 0;
    uint16_t pulseOnTimeUs = 0;
    uint16_t pulseOffTimeUs = 0;
    uint16_t pulsePeriodUs = 0;
    uint16_t actualBurstDurationUs = 0;
    uint32_t burstPeriodUs = 0;
};

static OcpUvloTelemetry ocpUvloTelemetry;
static bool capabilitiesRegistered = false;
static bool timerInitialized = false;
static bool gptimerEnabled = false;
static bool gptimerRunning = false;
static bool pulseGeneratorInitialized = false;
static bool shuttingDown = false;
static bool schedulerArmed = false;
static bool burstActive = false;
static bool alarmUpdateFailed = false;
static uint8_t pulseStartCount = 0;
static uint8_t pulseEndCount = 0;
static uint64_t currentBurstAlarm = 0;
static uint32_t pendingGeneration = 0;
static uint32_t reportedGeneration = UINT32_MAX;
static BurstPattern pendingPattern;
static BurstPattern activePattern;
static portMUX_TYPE burstStateMux = portMUX_INITIALIZER_UNLOCKED;

static gptimer_handle_t burstTimer = nullptr;

static void onBurstSettingChanged(const Capability&, void*);
static void updateSchedulerForSettings(const BurstPattern& pattern,
                                       bool allowRearm);
static NumberCapability burstTimeCapability(
    "Burst time (us)", 150, 0, MAX_BURST_DURATION_US,
    onBurstSettingChanged);
static NumberCapability burstsPerSecondCapability(
    "Bursts per second", 0, 0, 200, onBurstSettingChanged);
static NumberCapability pulsesPerBurstCapability(
    "Pulses per burst", 2, 2, MAX_PULSES_PER_BURST,
    onBurstSettingChanged);

static NumberTelemetry pulseOnTimeTelemetry("Pulse on time (us)");
static NumberTelemetry actualPulsesPerSecondTelemetry(
    "Actual pulses per second");
static NumberTelemetry actualDutyTelemetry("Actual duty (%)", 0, 1);
static NumberTelemetry equivalentPulsesPerSecondTelemetry(
    "Equivalent continuous pulses per second");
static NumberTelemetry equivalentDutyTelemetry(
    "Equivalent continuous duty (%)", 0, 1);

static uint32_t pulseOnTimeFor(uint32_t durationUs,
                               uint32_t pulsesPerBurst) {
    if (durationUs == 0 || pulsesPerBurst < 2) {
        return 0;
    }

    const uint32_t minimumOffTimeUs =
        (pulsesPerBurst - 1) * MIN_INTER_PULSE_OFF_TIME_US;
    if (durationUs <= minimumOffTimeUs) {
        return 0;
    }

    const uint32_t availableOnTimePerPulseUs =
        (durationUs - minimumOffTimeUs) / pulsesPerBurst;
    if (availableOnTimePerPulseUs < MIN_PULSE_ON_TIME_US) {
        return 0;
    }
    return availableOnTimePerPulseUs < MAX_PULSE_ON_TIME_US
        ? availableOnTimePerPulseUs
        : MAX_PULSE_ON_TIME_US;
}

static BurstPattern calculateBurstPattern(
    uint32_t durationUs, uint32_t burstsPerSecond,
    uint32_t pulsesPerBurst) {
    BurstPattern pattern;
    if (durationUs == 0 || pulsesPerBurst < 2 ||
        pulsesPerBurst > MAX_PULSES_PER_BURST) {
        return pattern;
    }

    const uint32_t pulseOnTimeUs =
        pulseOnTimeFor(durationUs, pulsesPerBurst);
    if (pulseOnTimeUs < MIN_PULSE_ON_TIME_US ||
        pulseOnTimeUs > MAX_PULSE_ON_TIME_US) {
        return pattern;
    }

    const uint32_t gapCount = pulsesPerBurst - 1;
    const uint32_t offTimeTotalUs =
        durationUs - pulsesPerBurst * pulseOnTimeUs;
    const uint32_t pulseOffTimeUs =
        (offTimeTotalUs + gapCount / 2) / gapCount;
    if (pulseOffTimeUs < MIN_INTER_PULSE_OFF_TIME_US) {
        return pattern;
    }

    pattern.pulseCount = pulsesPerBurst;
    pattern.pulseOnTimeUs = pulseOnTimeUs;
    pattern.pulseOffTimeUs = pulseOffTimeUs;
    pattern.pulsePeriodUs = pulseOnTimeUs + pulseOffTimeUs;
    pattern.actualBurstDurationUs =
        pulsesPerBurst * pulseOnTimeUs + gapCount * pulseOffTimeUs;
    pattern.burstPeriodUs = burstsPerSecond == 0
        ? 0
        : TIMER_RESOLUTION_HZ / burstsPerSecond;
    const uint32_t stopDelayUs =
        (pulsesPerBurst + 1) * pattern.pulsePeriodUs;
    if (pattern.actualBurstDurationUs > MAX_ACTUAL_BURST_DURATION_US ||
        (burstsPerSecond != 0 &&
         (pattern.actualBurstDurationUs > pattern.burstPeriodUs ||
          stopDelayUs >= pattern.burstPeriodUs))) {
        return BurstPattern{};
    }

    pattern.enabled = burstsPerSecond != 0;
    return pattern;
}

static bool isTimingSafe(uint32_t durationUs, uint32_t burstsPerSecond,
                         uint32_t pulsesPerBurst) {
    if (durationUs == 0 || burstsPerSecond == 0) {
        return true;
    }
    if (durationUs > MAX_BURST_DURATION_US) {
        return false;
    }

    return calculateBurstPattern(
               durationUs, burstsPerSecond, pulsesPerBurst)
        .enabled;
}

static void reportCalculatedTelemetry(NumberTelemetry& telemetry,
                                      uint32_t value) {
    if (telemetry.value == value || !telemetry.setValue(value)) {
        return;
    }
    BLEEngine::reportTelemetry(telemetry);
}

static void updateCalculatedTelemetry() {
    const BurstPattern pattern = calculateBurstPattern(
        burstTimeCapability.value, burstsPerSecondCapability.value,
        pulsesPerBurstCapability.value);
    const uint32_t actualPulsesPerSecond =
        pattern.enabled
            ? pattern.pulseCount * burstsPerSecondCapability.value
            : 0;
    const uint32_t equivalentPulsesPerSecond =
        pattern.actualBurstDurationUs > pattern.pulseOnTimeUs
            ? ((pattern.pulseCount - 1) * TIMER_RESOLUTION_HZ +
               (pattern.actualBurstDurationUs -
                pattern.pulseOnTimeUs) / 2) /
                  (pattern.actualBurstDurationUs -
                   pattern.pulseOnTimeUs)
            : 0;
    const uint32_t equivalentDutyTenthsPercent =
        (pattern.pulseOnTimeUs * equivalentPulsesPerSecond +
         DUTY_TENTHS_SCALE / 2) / DUTY_TENTHS_SCALE;
    const uint32_t roundedActualDutyTenthsPercent =
        (pattern.pulseOnTimeUs * actualPulsesPerSecond +
         DUTY_TENTHS_SCALE / 2) / DUTY_TENTHS_SCALE;

    reportCalculatedTelemetry(
        pulseOnTimeTelemetry, pattern.pulseOnTimeUs);
    reportCalculatedTelemetry(
        actualPulsesPerSecondTelemetry, actualPulsesPerSecond);
    reportCalculatedTelemetry(
        actualDutyTelemetry, roundedActualDutyTenthsPercent);
    reportCalculatedTelemetry(
        equivalentPulsesPerSecondTelemetry,
        equivalentPulsesPerSecond);
    reportCalculatedTelemetry(
        equivalentDutyTelemetry, equivalentDutyTenthsPercent);
}

static bool enforceBurstSafety(Capability& incoming, uint32_t& candidate) {
    uint32_t durationUs = burstTimeCapability.value;
    uint32_t burstsPerSecond = burstsPerSecondCapability.value;
    uint32_t pulsesPerBurst = pulsesPerBurstCapability.value;

    if (&incoming == &burstTimeCapability) {
        durationUs = candidate;
    } else if (&incoming == &burstsPerSecondCapability) {
        burstsPerSecond = candidate;
    } else if (&incoming == &pulsesPerBurstCapability) {
        pulsesPerBurst = candidate;
    }

    if (isTimingSafe(durationUs, burstsPerSecond, pulsesPerBurst)) {
        return true;
    }

    Serial.printf("Burster: rejected unsafe update to %s\n",
                  incoming.name.c_str());
    BLEEngine::reportCapability(incoming);
    return false;
}

static bool IRAM_ATTR scheduleAlarm(uint64_t alarmCount) {
    gptimer_alarm_config_t alarm = {};
    alarm.alarm_count = alarmCount;
    alarm.reload_count = 0;
    alarm.flags.auto_reload_on_alarm = false;
    return gptimer_set_alarm_action(burstTimer, &alarm) == ESP_OK;
}

static void recordAlarmUpdateFailure() {
    portENTER_CRITICAL(&burstStateMux);
    alarmUpdateFailed = true;
    portEXIT_CRITICAL(&burstStateMux);
}

static void updateSchedulerForSettings(const BurstPattern& pattern,
                                       bool allowRearm) {
    if (!timerInitialized || !gptimerRunning || !pattern.enabled) {
        return;
    }

    bool rearm = false;
    uint64_t previousAlarm = 0;
    portENTER_CRITICAL(&burstStateMux);
    if (!shuttingDown && !burstActive) {
        if (schedulerArmed) {
            if (!allowRearm) {
                portEXIT_CRITICAL(&burstStateMux);
                return;
            }
            schedulerArmed = false;
            previousAlarm = currentBurstAlarm;
            rearm = true;
        } else if (PulseGenerator::isRunning()) {
            portEXIT_CRITICAL(&burstStateMux);
            return;
        }
    } else {
        portEXIT_CRITICAL(&burstStateMux);
        return;
    }
    portEXIT_CRITICAL(&burstStateMux);

    uint64_t now = 0;
    if (gptimer_get_raw_count(burstTimer, &now) != ESP_OK) {
        recordAlarmUpdateFailure();
        return;
    }

    uint64_t alarmCount = rearm
        ? previousAlarm + pattern.burstPeriodUs
        : now + INITIAL_BURST_DELAY_US;
    if (alarmCount <= now + 100) {
        alarmCount = now + INITIAL_BURST_DELAY_US;
    }
    if (!scheduleAlarm(alarmCount)) {
        recordAlarmUpdateFailure();
        return;
    }

    portENTER_CRITICAL(&burstStateMux);
    if (!shuttingDown && !burstActive) {
        schedulerArmed = true;
    }
    portEXIT_CRITICAL(&burstStateMux);
}

static void onBurstSettingChanged(const Capability&, void*) {
    const BurstPattern pattern = calculateBurstPattern(
        burstTimeCapability.value, burstsPerSecondCapability.value,
        pulsesPerBurstCapability.value);

    portENTER_CRITICAL(&burstStateMux);
    pendingPattern = pattern;
    ++pendingGeneration;
    portEXIT_CRITICAL(&burstStateMux);

    updateSchedulerForSettings(pattern, true);
}

static void IRAM_ATTR onPulseStarted() {
    bool pulseStarted = false;
    portENTER_CRITICAL_ISR(&burstStateMux);
    if (burstActive && pulseStartCount < activePattern.pulseCount) {
        ++pulseStartCount;
        pulseStarted = true;
    }
    portEXIT_CRITICAL_ISR(&burstStateMux);

    if (pulseStarted) {
        OcpUvloTelemetry::pulseStarted();
    }
}

static void IRAM_ATTR onPulseEnded() {
    bool pulseEnded = false;
    bool finalPulse = false;
    uint64_t nextBurstAlarm = 0;
    BurstPattern nextPattern;

    portENTER_CRITICAL_ISR(&burstStateMux);
    if (burstActive && pulseEndCount < pulseStartCount) {
        ++pulseEndCount;
        pulseEnded = true;
        if (pulseEndCount == activePattern.pulseCount) {
            burstActive = false;
            finalPulse = true;
            nextBurstAlarm =
                currentBurstAlarm + pendingPattern.burstPeriodUs;
            nextPattern = pendingPattern;
        }
    }
    portEXIT_CRITICAL_ISR(&burstStateMux);

    if (!pulseEnded) {
        return;
    }
    OcpUvloTelemetry::pulseEnded();
    if (!finalPulse) {
        return;
    }

    if (!PulseGenerator::requestStopFromIsr()) {
        portENTER_CRITICAL_ISR(&burstStateMux);
        alarmUpdateFailed = true;
        portEXIT_CRITICAL_ISR(&burstStateMux);
        return;
    }

    bool alarmScheduled = false;
    if (nextPattern.enabled) {
        alarmScheduled = scheduleAlarm(nextBurstAlarm);
    }
    portENTER_CRITICAL_ISR(&burstStateMux);
    schedulerArmed = alarmScheduled;
    if (nextPattern.enabled && !alarmScheduled) {
        alarmUpdateFailed = true;
    }
    portEXIT_CRITICAL_ISR(&burstStateMux);
}

static bool IRAM_ATTR onBurstTimerAlarm(
    gptimer_handle_t, const gptimer_alarm_event_data_t* event, void*) {
    BurstPattern pattern;
    bool startBurst = false;

    portENTER_CRITICAL_ISR(&burstStateMux);
    schedulerArmed = false;
    if (!shuttingDown) {
        activePattern = pendingPattern;
        pattern = activePattern;
        if (pattern.enabled && !PulseGenerator::isRunningFromIsr()) {
            burstActive = true;
            pulseStartCount = 0;
            pulseEndCount = 0;
            currentBurstAlarm = event->alarm_value;
            startBurst = true;
        } else if (pattern.enabled) {
            alarmUpdateFailed = true;
        }
    }
    portEXIT_CRITICAL_ISR(&burstStateMux);

    if (!startBurst) {
        return false;
    }

    if (!PulseGenerator::setFromIsr(
            pattern.pulseOnTimeUs, pattern.pulseOffTimeUs) ||
        !PulseGenerator::startFromIsr()) {
        portENTER_CRITICAL_ISR(&burstStateMux);
        burstActive = false;
        alarmUpdateFailed = true;
        portEXIT_CRITICAL_ISR(&burstStateMux);
    }
    return false;
}

static bool initializePulseGenerator() {
    if (!PulseGenerator::setPulseEventCallbacks(
            onPulseStarted, onPulseEnded) ||
        !PulseGenerator::begin(OUTPUT_PIN, 1, 1)) {
        Serial.println("Burster: failed to initialize pulse generator");
        return false;
    }

    pulseGeneratorInitialized = true;
    return true;
}

static bool initializeBurstScheduler() {
    gptimer_config_t timerConfig = {};
    timerConfig.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    timerConfig.direction = GPTIMER_COUNT_UP;
    timerConfig.resolution_hz = TIMER_RESOLUTION_HZ;
    timerConfig.intr_priority = 3;
    if (gptimer_new_timer(&timerConfig, &burstTimer) != ESP_OK) {
        Serial.println("Burster: failed to create GPTimer");
        return false;
    }

    gptimer_event_callbacks_t callbacks = {};
    callbacks.on_alarm = onBurstTimerAlarm;
    if (gptimer_register_event_callbacks(
            burstTimer, &callbacks, nullptr) != ESP_OK ||
        gptimer_enable(burstTimer) != ESP_OK) {
        Serial.println("Burster: failed to initialize GPTimer");
        if (gptimer_del_timer(burstTimer) != ESP_OK) {
            Serial.println("Burster: failed to release GPTimer");
        }
        burstTimer = nullptr;
        return false;
    }
    gptimerEnabled = true;
    if (gptimer_start(burstTimer) != ESP_OK) {
        Serial.println("Burster: failed to start GPTimer");
        gptimer_disable(burstTimer);
        gptimerEnabled = false;
        gptimer_del_timer(burstTimer);
        burstTimer = nullptr;
        return false;
    }
    gptimerRunning = true;
    timerInitialized = true;
    return true;
}

static void ensureSchedulerForPendingSettings() {
    BurstPattern pattern;
    portENTER_CRITICAL(&burstStateMux);
    pattern = pendingPattern;
    portEXIT_CRITICAL(&burstStateMux);
    updateSchedulerForSettings(pattern, false);
}

static bool stopBurstOutput() {
    portENTER_CRITICAL(&burstStateMux);
    shuttingDown = true;
    schedulerArmed = false;
    const bool pulseNeedsClosing =
        burstActive && pulseStartCount > pulseEndCount;
    burstActive = false;
    portEXIT_CRITICAL(&burstStateMux);

    if (pulseNeedsClosing) {
        OcpUvloTelemetry::pulseEnded();
    }
    if (pulseGeneratorInitialized && !PulseGenerator::stop()) {
        Serial.println("Burster: failed to stop pulse generator");
        return false;
    }

    if (gptimerRunning) {
        if (gptimer_stop(burstTimer) != ESP_OK) {
            Serial.println("Burster: failed to stop GPTimer");
            return false;
        }
        gptimerRunning = false;
    }
    if (gptimerEnabled) {
        if (gptimer_disable(burstTimer) != ESP_OK) {
            Serial.println("Burster: failed to disable GPTimer");
            return false;
        }
        gptimerEnabled = false;
    }
    if (burstTimer != nullptr) {
        if (gptimer_del_timer(burstTimer) != ESP_OK) {
            Serial.println("Burster: failed to release GPTimer");
            return false;
        }
        burstTimer = nullptr;
    }

    if (pulseGeneratorInitialized) {
        if (!PulseGenerator::end()) {
            Serial.println("Burster: failed to release pulse generator");
            return false;
        }
        pulseGeneratorInitialized = false;
    }
    timerInitialized = false;
    CapabilityRegistry::setBeforeChangeCallback(nullptr);
    if (!ocpUvloTelemetry.end()) {
        Serial.println("Burster: failed to detach safety telemetry");
        return false;
    }
    return true;
}

bool BursterModule::registerCapabilities() {
    if (capabilitiesRegistered) {
        return true;
    }

    if (!BLEEngine::registerCapability(burstTimeCapability, getName()) ||
        !BLEEngine::registerCapability(burstsPerSecondCapability, getName()) ||
        !BLEEngine::registerCapability(pulsesPerBurstCapability, getName())) {
        Serial.println("Burster: failed to register capabilities");
        return false;
    }
    if (!BLEEngine::registerTelemetry(pulseOnTimeTelemetry, getName()) ||
        !BLEEngine::registerTelemetry(
            actualPulsesPerSecondTelemetry, getName()) ||
        !BLEEngine::registerTelemetry(actualDutyTelemetry, getName()) ||
        !BLEEngine::registerTelemetry(
            equivalentPulsesPerSecondTelemetry, getName()) ||
        !BLEEngine::registerTelemetry(equivalentDutyTelemetry, getName())) {
        Serial.println("Burster: failed to register calculated telemetry");
        return false;
    }
    if (!ocpUvloTelemetry.registerTelemetry(getName())) {
        return false;
    }

    capabilitiesRegistered = true;
    return true;
}

bool BursterModule::setup() {
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    if (!ocpUvloTelemetry.begin()) {
        return false;
    }

    const BurstPattern initialPattern = calculateBurstPattern(
        burstTimeCapability.value, burstsPerSecondCapability.value,
        pulsesPerBurstCapability.value);
    portENTER_CRITICAL(&burstStateMux);
    shuttingDown = false;
    pendingPattern = initialPattern;
    activePattern = initialPattern;
    schedulerArmed = false;
    burstActive = false;
    alarmUpdateFailed = false;
    pulseStartCount = 0;
    pulseEndCount = 0;
    portEXIT_CRITICAL(&burstStateMux);

    if (!initializePulseGenerator()) {
        ocpUvloTelemetry.end();
        return false;
    }
    CapabilityRegistry::setBeforeChangeCallback(enforceBurstSafety);
    if (!initializeBurstScheduler()) {
        CapabilityRegistry::setBeforeChangeCallback(nullptr);
        PulseGenerator::end();
        pulseGeneratorInitialized = false;
        ocpUvloTelemetry.end();
        return false;
    }

    updateCalculatedTelemetry();
    reportedGeneration = pendingGeneration;
    ensureSchedulerForPendingSettings();
    return true;
}

void BursterModule::loop() {
    ensureSchedulerForPendingSettings();
    ocpUvloTelemetry.update();

    bool reportAlarmFailure = false;
    portENTER_CRITICAL(&burstStateMux);
    if (alarmUpdateFailed) {
        alarmUpdateFailed = false;
        reportAlarmFailure = true;
    }
    const uint32_t generation = pendingGeneration;
    portEXIT_CRITICAL(&burstStateMux);

    if (generation != reportedGeneration) {
        updateCalculatedTelemetry();
        reportedGeneration = generation;
    }
    if (reportAlarmFailure) {
        Serial.println("Burster: failed to schedule the next burst");
    }
}

bool BursterModule::deactivate() {
    if (!timerInitialized && !pulseGeneratorInitialized) {
        CapabilityRegistry::setBeforeChangeCallback(nullptr);
        const bool interruptsDetached = ocpUvloTelemetry.end();
        pinMode(OUTPUT_PIN, OUTPUT);
        digitalWrite(OUTPUT_PIN, LOW);
        return interruptsDetached;
    }

    return stopBurstOutput();
}
