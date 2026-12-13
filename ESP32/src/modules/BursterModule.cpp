#include "BursterModule.h"

#include <driver/gptimer.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>

#include "BLEEngine.h"
#include "telemetry/OcpUvloTelemetry.h"
#include "capabilities/CapabilityRegistry.h"
#include "capabilities/NumberCapability.h"
#include "telemetry/NumberTelemetry.h"

static constexpr uint8_t OUTPUT_PIN = 14;
static constexpr uint32_t TIMER_RESOLUTION_HZ = 1000000;
static constexpr uint32_t MAX_PULSE_ON_TIME_US = 50;
static constexpr uint32_t MIN_PULSE_ON_TIME_US = 10;
static constexpr uint32_t MIN_INTER_PULSE_OFF_TIME_US = 50;
static constexpr uint32_t MAX_BURST_DURATION_US = 1000;
static constexpr uint8_t MAX_PULSES_PER_BURST = 10;
static constexpr uint8_t MAX_SEGMENTS_PER_BURST =
    MAX_PULSES_PER_BURST * 2 - 1;
static constexpr uint32_t DUTY_TENTHS_SCALE = 1000;

static OcpUvloTelemetry ocpUvloTelemetry;
static bool capabilitiesRegistered = false;
static bool timerInitialized = false;
static bool timerRunning = false;
static volatile bool settingsChanged = false;
static gptimer_handle_t burstTimer = nullptr;
static volatile bool patternActive = false;
static volatile bool waitingForBurst = false;
static volatile bool alarmUpdateFailed = false;
static volatile bool pulseOutputHigh = false;
static volatile uint8_t segmentIndex = 0;
static uint8_t segmentCount = 0;
static uint16_t segmentDurations[MAX_SEGMENTS_PER_BURST] = {};
static uint32_t gapAfterBurstUs = 0;
static gptimer_alarm_config_t nextAlarm = {};

static void onBurstSettingChanged(const Capability&, void*);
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

static void onBurstSettingChanged(const Capability&, void*) {
    settingsChanged = true;
}

static uint32_t pulseOnTimeFor(uint32_t durationUs, uint32_t pulsesPerBurst) {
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

static bool isTimingSafe(uint32_t durationUs, uint32_t burstsPerSecond,
                         uint32_t pulsesPerBurst) {
    if (durationUs == 0 || burstsPerSecond == 0) {
        return true;
    }

    if (durationUs > MAX_BURST_DURATION_US) {
        return false;
    }

    const uint32_t burstPeriodUs = TIMER_RESOLUTION_HZ / burstsPerSecond;
    if (durationUs > burstPeriodUs) {
        return false;
    }

    const uint32_t pulseOnTimeUs =
        pulseOnTimeFor(durationUs, pulsesPerBurst);
    const uint32_t offTimeTotalUs =
        durationUs - pulsesPerBurst * pulseOnTimeUs;
    const uint32_t baseOffTimeUs = offTimeTotalUs / (pulsesPerBurst - 1);

    return pulseOnTimeUs >= MIN_PULSE_ON_TIME_US &&
           pulseOnTimeUs <= MAX_PULSE_ON_TIME_US &&
           baseOffTimeUs >= MIN_INTER_PULSE_OFF_TIME_US;
}

static void reportCalculatedTelemetry(NumberTelemetry& telemetry,
                                     uint32_t value) {
    if (telemetry.value == value || !telemetry.setValue(value)) {
        return;
    }
    BLEEngine::reportTelemetry(telemetry);
}

static void updateCalculatedTelemetry() {
    const uint32_t durationUs = burstTimeCapability.value;
    const uint32_t burstsPerSecond = burstsPerSecondCapability.value;
    const uint32_t pulsesPerBurst = pulsesPerBurstCapability.value;
    const uint32_t pulseOnTimeUs =
        pulseOnTimeFor(durationUs, pulsesPerBurst);
    const uint32_t actualPulsesPerSecond =
        durationUs == 0 ? 0 : pulsesPerBurst * burstsPerSecond;
    const uint32_t equivalentPulsesPerSecond =
        durationUs > pulseOnTimeUs && pulsesPerBurst > 1
            ? ((pulsesPerBurst - 1) * TIMER_RESOLUTION_HZ +
               (durationUs - pulseOnTimeUs) / 2) /
                  (durationUs - pulseOnTimeUs)
            : 0;
    const uint32_t equivalentDutyTenthsPercent =
        (pulseOnTimeUs * equivalentPulsesPerSecond +
         DUTY_TENTHS_SCALE / 2) / DUTY_TENTHS_SCALE;
    const uint32_t roundedActualDutyTenthsPercent =
        (pulseOnTimeUs * actualPulsesPerSecond +
         DUTY_TENTHS_SCALE / 2) / DUTY_TENTHS_SCALE;

    reportCalculatedTelemetry(pulseOnTimeTelemetry, pulseOnTimeUs);
    reportCalculatedTelemetry(
        actualPulsesPerSecondTelemetry, actualPulsesPerSecond);
    reportCalculatedTelemetry(
        actualDutyTelemetry, roundedActualDutyTenthsPercent);
    reportCalculatedTelemetry(
        equivalentPulsesPerSecondTelemetry, equivalentPulsesPerSecond);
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

static void IRAM_ATTR setOutputFromIsr(bool high) {
    if (high) {
        REG_WRITE(GPIO_OUT_W1TS_REG, 1U << OUTPUT_PIN);
    } else {
        REG_WRITE(GPIO_OUT_W1TC_REG, 1U << OUTPUT_PIN);
    }
}

static bool IRAM_ATTR scheduleAlarm(uint64_t alarmCount) {
    nextAlarm.alarm_count = alarmCount;
    nextAlarm.reload_count = 0;
    nextAlarm.flags.auto_reload_on_alarm = false;
    return gptimer_set_alarm_action(burstTimer, &nextAlarm) == ESP_OK;
}

static void IRAM_ATTR startPulseFromIsr() {
    if (!pulseOutputHigh) {
        pulseOutputHigh = true;
        setOutputFromIsr(true);
        OcpUvloTelemetry::pulseStarted();
    }
}

static void IRAM_ATTR endPulseFromIsr() {
    if (pulseOutputHigh) {
        pulseOutputHigh = false;
        setOutputFromIsr(false);
        OcpUvloTelemetry::pulseEnded();
    }
}

static bool IRAM_ATTR onBurstTimerAlarm(
    gptimer_handle_t, const gptimer_alarm_event_data_t* event, void*) {
    if (!patternActive) {
        return false;
    }

    if (waitingForBurst) {
        waitingForBurst = false;
        segmentIndex = 0;
        startPulseFromIsr();
        if (!scheduleAlarm(event->alarm_value + segmentDurations[0])) {
            patternActive = false;
            endPulseFromIsr();
            alarmUpdateFailed = true;
        }
        return false;
    }

    const uint8_t nextSegment = segmentIndex + 1;
    if (nextSegment >= segmentCount) {
        endPulseFromIsr();
        waitingForBurst = true;
        if (!scheduleAlarm(event->alarm_value + gapAfterBurstUs)) {
            patternActive = false;
            alarmUpdateFailed = true;
            endPulseFromIsr();
        }
        return false;
    }

    segmentIndex = nextSegment;
    if ((nextSegment % 2) == 0) {
        startPulseFromIsr();
    } else {
        endPulseFromIsr();
    }
    if (!scheduleAlarm(event->alarm_value + segmentDurations[nextSegment])) {
        patternActive = false;
        alarmUpdateFailed = true;
        endPulseFromIsr();
    }
    return false;
}

static bool stopBurstTimer() {
    patternActive = false;
    waitingForBurst = false;
    endPulseFromIsr();
    if (!timerRunning) {
        return true;
    }

    if (gptimer_stop(burstTimer) != ESP_OK) {
        Serial.println("Burster: failed to stop timer");
        return false;
    }
    timerRunning = false;
    return true;
}

static bool configureBurstOutput() {
    const uint32_t durationUs = burstTimeCapability.value;
    const uint32_t burstsPerSecond = burstsPerSecondCapability.value;
    const uint32_t pulsesPerBurst = pulsesPerBurstCapability.value;

    if (!stopBurstTimer()) {
        return false;
    }

    if (durationUs == 0 || burstsPerSecond == 0) {
        alarmUpdateFailed = false;
        return true;
    }

    const uint32_t requiredSegments = pulsesPerBurst * 2 - 1;
    segmentCount = requiredSegments;
    const uint32_t pulseOnTimeUs = pulseOnTimeFor(durationUs, pulsesPerBurst);
    const uint32_t offTimeTotalUs =
        durationUs - pulsesPerBurst * pulseOnTimeUs;
    const uint32_t baseOffTimeUs = offTimeTotalUs / (pulsesPerBurst - 1);
    const uint32_t longerOffPeriods =
        offTimeTotalUs % (pulsesPerBurst - 1);
    uint32_t offPeriodIndex = 0;
    for (uint32_t index = 0; index < segmentCount; ++index) {
        if ((index % 2) == 0) {
            segmentDurations[index] = pulseOnTimeUs;
        } else {
            segmentDurations[index] = static_cast<uint16_t>(
                baseOffTimeUs +
                (offPeriodIndex < longerOffPeriods ? 1 : 0));
            offPeriodIndex++;
        }
    }

    const uint32_t burstPeriodUs = TIMER_RESOLUTION_HZ / burstsPerSecond;
    gapAfterBurstUs = burstPeriodUs - durationUs;
    segmentIndex = 0;
    waitingForBurst = false;
    alarmUpdateFailed = false;
    if (gptimer_set_raw_count(burstTimer, 0) != ESP_OK ||
        !scheduleAlarm(segmentDurations[0])) {
        Serial.println("Burster: failed to configure timer alarm");
        return false;
    }

    patternActive = true;
    setOutputFromIsr(true);
    if (gptimer_start(burstTimer) != ESP_OK) {
        patternActive = false;
        setOutputFromIsr(false);
        Serial.println("Burster: failed to start timer");
        return false;
    }
    timerRunning = true;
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

    gptimer_config_t timerConfig = {};
    timerConfig.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    timerConfig.direction = GPTIMER_COUNT_UP;
    timerConfig.resolution_hz = TIMER_RESOLUTION_HZ;
    if (gptimer_new_timer(&timerConfig, &burstTimer) != ESP_OK) {
        ocpUvloTelemetry.end();
        Serial.println("Burster: failed to create timer");
        return false;
    }

    gptimer_event_callbacks_t callbacks = {};
    callbacks.on_alarm = onBurstTimerAlarm;
    if (gptimer_register_event_callbacks(burstTimer, &callbacks, nullptr) != ESP_OK ||
        gptimer_enable(burstTimer) != ESP_OK) {
        Serial.println("Burster: failed to initialize timer");
        gptimer_del_timer(burstTimer);
        burstTimer = nullptr;
        ocpUvloTelemetry.end();
        return false;
    }

    timerInitialized = true;
    settingsChanged = false;
    CapabilityRegistry::setBeforeChangeCallback(enforceBurstSafety);
    const bool outputConfigured = configureBurstOutput();
    updateCalculatedTelemetry();
    return outputConfigured;
}

void BursterModule::loop() {
    ocpUvloTelemetry.update();

    if (settingsChanged && timerInitialized) {
        settingsChanged = false;
        if (!configureBurstOutput()) {
            Serial.println("Burster: failed to apply updated timing");
        }
        updateCalculatedTelemetry();
    }

    if (alarmUpdateFailed) {
        alarmUpdateFailed = false;
        Serial.println("Burster: failed to schedule the next pulse edge");
    }
}

bool BursterModule::deactivate() {
    settingsChanged = false;
    if (!timerInitialized) {
        CapabilityRegistry::setBeforeChangeCallback(nullptr);
        const bool interruptsDetached = ocpUvloTelemetry.end();
        pinMode(OUTPUT_PIN, OUTPUT);
        digitalWrite(OUTPUT_PIN, LOW);
        return interruptsDetached;
    }

    if (!stopBurstTimer()) {
        return false;
    }
    if (gptimer_disable(burstTimer) != ESP_OK) {
        Serial.println("Burster: failed to disable timer");
        return false;
    }
    if (gptimer_del_timer(burstTimer) != ESP_OK) {
        Serial.println("Burster: failed to release timer");
        return false;
    }

    CapabilityRegistry::setBeforeChangeCallback(nullptr);
    const bool interruptsDetached = ocpUvloTelemetry.end();
    burstTimer = nullptr;
    timerInitialized = false;
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    return interruptsDetached;
}
