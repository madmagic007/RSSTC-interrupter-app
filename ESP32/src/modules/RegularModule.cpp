#include "RegularModule.h"

#include "BLEEngine.h"
#include "telemetry/OcpUvloTelemetry.h"
#include "PulseGenerator.h"
#include "capabilities/NumberCapability.h"
#include "telemetry/NumberTelemetry.h"

static constexpr uint8_t PIN_OUTPUT = 14;

static void onPulseWidthChanged(const Capability&, void*);
static NumberCapability pulseWidthUS(
    "Pulse width", 0, 0, 200, onPulseWidthChanged);
static NumberCapability beatsPerSecond("BPS", 16, PulseGenerator::MIN_BPS, 1000, &PulseGenerator::setBps);
static NumberTelemetry actualDutyTelemetry("Actual duty (%)", 0, 1);
static OcpUvloTelemetry ocpUvloTelemetry;
static bool capabilitiesRegistered = false;

static void onPulseWidthChanged(const Capability&, void*) {
    if (!PulseGenerator::setOnTimeUs(pulseWidthUS.value)) {
        Serial.println("Regular: failed to update pulse width");
    }
}

static void updateActualDutyTelemetry() {
    const uint32_t dutyTenthsPercent =
        (pulseWidthUS.value * beatsPerSecond.value + 500) / 1000;
    if (actualDutyTelemetry.value == dutyTenthsPercent ||
        !actualDutyTelemetry.setValue(dutyTenthsPercent)) {
        return;
    }
    BLEEngine::reportTelemetry(actualDutyTelemetry);
}

bool RegularModule::registerCapabilities() {
    if (!capabilitiesRegistered) {
        if (!BLEEngine::registerCapability(pulseWidthUS, getName()) ||
            !BLEEngine::registerCapability(beatsPerSecond, getName()) ||
            !BLEEngine::registerTelemetry(actualDutyTelemetry, getName())) {
            Serial.println("Failed to register interrupter capabilities");
            return false;
        }
        if (!ocpUvloTelemetry.registerTelemetry(getName(), true)) {
            return false;
        }
        capabilitiesRegistered = true;
    }
    return true;
}

bool RegularModule::setup() {
    Serial.begin(115200);

    if (!ocpUvloTelemetry.begin()) {
        return false;
    }

    if (!PulseGenerator::setPulseEventCallbacks(
            OcpUvloTelemetry::pulseStarted, OcpUvloTelemetry::pulseEnded) ||
        !PulseGenerator::begin(PIN_OUTPUT, beatsPerSecond, pulseWidthUS)) {
        ocpUvloTelemetry.end();
        Serial.println("Failed to initialize pulse generator");
        return false;
    }

    return true;
}

void RegularModule::loop() {
    delay(1000);
    updateActualDutyTelemetry();
    ocpUvloTelemetry.update();
}

bool RegularModule::deactivate() {
    const bool generatorEnded = PulseGenerator::end();
    if (!generatorEnded) {
        return false;
    }

    pinMode(PIN_OUTPUT, OUTPUT);
    digitalWrite(PIN_OUTPUT, LOW);
    return ocpUvloTelemetry.end();
}
