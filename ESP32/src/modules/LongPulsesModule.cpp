#include "LongPulsesModule.h"

#include "BLEEngine.h"
#include "telemetry/OcpUvloTelemetry.h"
#include "PulseGenerator.h"
#include "capabilities/CapabilityRegistry.h"
#include "capabilities/NumberCapability.h"
#include "telemetry/NumberTelemetry.h"

static constexpr uint8_t OUTPUT_PIN = 14;
static constexpr uint32_t MIN_BPS = 16;
static constexpr uint32_t MAX_BPS = 200;
static constexpr uint32_t MAX_PULSE_WIDTH_US = 3000;
static constexpr uint32_t MAX_DUTY_PRODUCT = 100000;

static bool capabilitiesRegistered = false;
static bool outputInitialized = false;
static OcpUvloTelemetry ocpUvloTelemetry;

static void onOutputSettingChanged(const Capability&, void*);
static NumberCapability pulseWidthCapability(
    "Pulse width", 0, 0, MAX_PULSE_WIDTH_US, onOutputSettingChanged);
static NumberCapability bpsCapability(
    "BPS", 16, MIN_BPS, MAX_BPS, onOutputSettingChanged);
static NumberTelemetry actualDutyTelemetry("Actual duty (%)", 0, 1);

static uint32_t maxSafePulseWidth(uint32_t bps) {
    return min(MAX_PULSE_WIDTH_US, MAX_DUTY_PRODUCT / bps);
}

static uint32_t maxSafeBps(uint32_t pulseWidthUs) {
    if (pulseWidthUs == 0) {
        return MAX_BPS;
    }

    return max(MIN_BPS,
               min(MAX_BPS, MAX_DUTY_PRODUCT / pulseWidthUs));
}

static bool enforceOutputSafety(Capability& incoming, uint32_t& candidate) {
    if (&incoming == &bpsCapability) {
        const uint32_t safeWidthUs = maxSafePulseWidth(candidate);
        if (pulseWidthCapability.value > safeWidthUs &&
            !CapabilityRegistry::setValue(
                pulseWidthCapability, safeWidthUs)) {
            Serial.println("Long pulses: failed to limit pulse width for safe BPS");
            return false;
        }
    } else if (&incoming == &pulseWidthCapability) {
        const uint32_t safeBps = maxSafeBps(candidate);
        if (bpsCapability.value > safeBps &&
            !CapabilityRegistry::setValue(bpsCapability, safeBps)) {
            Serial.println("Long pulses: failed to limit BPS for safe pulse width");
            return false;
        }
    }

    return true;
}

static void onOutputSettingChanged(const Capability&, void*) {
    if (!outputInitialized) {
        return;
    }
    if (!PulseGenerator::setFrequency(
            bpsCapability.value, pulseWidthCapability.value)) {
        Serial.println("Long pulses: failed to update pulse generator");
        return;
    }
    if (pulseWidthCapability.value > 0 && !PulseGenerator::start()) {
        Serial.println("Long pulses: failed to start pulse generator");
    }
}

static void updateActualDutyTelemetry() {
    const uint32_t dutyTenthsPercent =
        (pulseWidthCapability.value * bpsCapability.value + 500) / 1000;
    if (actualDutyTelemetry.value == dutyTenthsPercent ||
        !actualDutyTelemetry.setValue(dutyTenthsPercent)) {
        return;
    }
    BLEEngine::reportTelemetry(actualDutyTelemetry);
}

bool LongPulsesModule::registerCapabilities() {
    if (capabilitiesRegistered) {
        return true;
    }

    if (!BLEEngine::registerCapability(pulseWidthCapability, getName()) ||
        !BLEEngine::registerCapability(bpsCapability, getName()) ||
        !BLEEngine::registerTelemetry(actualDutyTelemetry, getName())) {
        Serial.println("Long pulses: failed to register capabilities or telemetry");
        return false;
    }
    if (!ocpUvloTelemetry.registerTelemetry(getName(), true)) {
        return false;
    }

    capabilitiesRegistered = true;
    return true;
}

bool LongPulsesModule::setup() {
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    if (!ocpUvloTelemetry.begin()) {
        return false;
    }
    if (!PulseGenerator::setPulseEventCallbacks(
            OcpUvloTelemetry::pulseStarted, OcpUvloTelemetry::pulseEnded) ||
        !PulseGenerator::beginFrequency(
            OUTPUT_PIN, bpsCapability.value, pulseWidthCapability.value) ||
        (pulseWidthCapability.value > 0 && !PulseGenerator::start())) {
        ocpUvloTelemetry.end();
        Serial.println("Long pulses: failed to initialize pulse generator");
        return false;
    }

    outputInitialized = true;
    CapabilityRegistry::setBeforeChangeCallback(enforceOutputSafety);
    return true;
}

void LongPulsesModule::loop() {
    ocpUvloTelemetry.update();
    updateActualDutyTelemetry();
}

bool LongPulsesModule::deactivate() {
    if (!outputInitialized) {
        CapabilityRegistry::setBeforeChangeCallback(nullptr);
        pinMode(OUTPUT_PIN, OUTPUT);
        digitalWrite(OUTPUT_PIN, LOW);
        return true;
    }

    if (!PulseGenerator::end()) {
        Serial.println("Long pulses: failed to release pulse generator");
        return false;
    }
    if (!ocpUvloTelemetry.end()) {
        Serial.println("Long pulses: failed to release OCP/UVLO interrupts");
        return false;
    }
    CapabilityRegistry::setBeforeChangeCallback(nullptr);
    outputInitialized = false;
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    return true;
}
