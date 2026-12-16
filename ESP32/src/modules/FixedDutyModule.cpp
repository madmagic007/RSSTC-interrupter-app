#include "FixedDutyModule.h"

#include "BLEEngine.h"
#include "telemetry/OcpUvloTelemetry.h"
#include "PulseGenerator.h"
#include "capabilities/CapabilityRegistry.h"
#include "capabilities/NumberCapability.h"

static constexpr uint8_t OUTPUT_PIN = 14;
static constexpr uint32_t MAX_PULSE_WIDTH_US = 1000;
static constexpr uint32_t DUTY_SCALE = 1000;

static bool capabilitiesRegistered = false;
static bool outputInitialized = false;
static OcpUvloTelemetry ocpUvloTelemetry;

static void onOutputSettingChanged(const Capability&, void*);
static NumberCapability bpsCapability("BPS", 16, 16, 200, onOutputSettingChanged);
static NumberCapability dutyCapability(
    "Duty (%)", 0, 0, 100, 1, onOutputSettingChanged);

static uint32_t pulseWidthForDuty(uint32_t bps, uint32_t dutyTenthsPercent) {
    if (bps == 0 || dutyTenthsPercent == 0) {
        return 0;
    }

    const uint32_t periodUs = 1000000 / bps;
    const uint32_t calculatedPulseWidthUs =
        (periodUs * dutyTenthsPercent + DUTY_SCALE / 2) / DUTY_SCALE;
    return calculatedPulseWidthUs;
}

static uint32_t maxSafeDuty(uint32_t bps) {
    const uint32_t periodUs = 1000000 / bps;
    return min(dutyCapability.max,
               (MAX_PULSE_WIDTH_US * DUTY_SCALE) / periodUs);
}

static bool enforceOutputSafety(Capability& incoming, uint32_t& candidate) {
    if (&incoming == &dutyCapability) {
        const uint32_t pulseWidthUs =
            pulseWidthForDuty(bpsCapability.value, candidate);
        if (pulseWidthUs > MAX_PULSE_WIDTH_US) {
            Serial.printf(
                "Fixed Duty: rejected duty %lu; maximum safe duty at %lu BPS is %lu\n",
                static_cast<unsigned long>(candidate),
                static_cast<unsigned long>(bpsCapability.value),
                static_cast<unsigned long>(maxSafeDuty(bpsCapability.value)));
            candidate = dutyCapability.value;
        }
        return true;
    }

    if (&incoming == &bpsCapability) {
        const uint32_t safeDuty = maxSafeDuty(candidate);
        if (dutyCapability.value > safeDuty &&
            !CapabilityRegistry::setValue(dutyCapability, safeDuty)) {
            Serial.println("Fixed Duty: failed to reduce duty for safe BPS");
            return false;
        }
    }

    return true;
}

static void onOutputSettingChanged(const Capability&, void*) {
    if (!outputInitialized) {
        return;
    }
    const uint32_t pulseWidthUs =
        pulseWidthForDuty(bpsCapability.value, dutyCapability.value);
    if (!PulseGenerator::setFrequency(bpsCapability.value, pulseWidthUs)) {
        Serial.println("Fixed Duty: failed to update pulse generator");
        return;
    }
    if (pulseWidthUs > 0 && !PulseGenerator::start()) {
        Serial.println("Fixed Duty: failed to start pulse generator");
    }
}

bool FixedDutyModule::registerCapabilities() {
    if (capabilitiesRegistered) {
        return true;
    }

    if (!BLEEngine::registerCapability(bpsCapability, getName()) ||
        !BLEEngine::registerCapability(dutyCapability, getName())) {
        Serial.println("Fixed Duty: failed to register capabilities");
        return false;
    }
    if (!ocpUvloTelemetry.registerTelemetry(getName())) {
        return false;
    }

    capabilitiesRegistered = true;
    return true;
}

bool FixedDutyModule::setup() {
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    if (!ocpUvloTelemetry.begin()) {
        return false;
    }
    if (!PulseGenerator::setPulseEventCallbacks(
            OcpUvloTelemetry::pulseStarted, OcpUvloTelemetry::pulseEnded) ||
        !PulseGenerator::beginFrequency(
            OUTPUT_PIN, bpsCapability.value,
            pulseWidthForDuty(bpsCapability.value, dutyCapability.value)) ||
        (dutyCapability.value > 0 && !PulseGenerator::start())) {
        ocpUvloTelemetry.end();
        Serial.println("Fixed Duty: failed to initialize pulse generator");
        return false;
    }

    outputInitialized = true;
    CapabilityRegistry::setBeforeChangeCallback(enforceOutputSafety);
    return true;
}

void FixedDutyModule::loop() {
    ocpUvloTelemetry.update();
}

bool FixedDutyModule::deactivate() {
    if (!outputInitialized) {
        CapabilityRegistry::setBeforeChangeCallback(nullptr);
        pinMode(OUTPUT_PIN, OUTPUT);
        digitalWrite(OUTPUT_PIN, LOW);
        return true;
    }

    if (!PulseGenerator::end()) {
        Serial.println("Fixed Duty: failed to release pulse generator");
        return false;
    }
    if (!ocpUvloTelemetry.end()) {
        Serial.println("Fixed Duty: failed to release OCP/UVLO interrupts");
        return false;
    }
    CapabilityRegistry::setBeforeChangeCallback(nullptr);
    outputInitialized = false;
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    return true;
}
