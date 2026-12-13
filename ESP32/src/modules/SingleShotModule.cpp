#include "SingleShotModule.h"

#include "BLEEngine.h"
#include "PulseGenerator.h"
#include "capabilities/ButtonCapability.h"
#include "capabilities/NumberCapability.h"
#include "telemetry/OcpUvloTelemetry.h"

static constexpr uint8_t OUTPUT_PIN = 14;

static OcpUvloTelemetry ocpUvloTelemetry;
static bool capabilitiesRegistered = false;
static bool outputInitialized = false;

static void firePulse(const Capability&, void*);
static NumberCapability pulseWidthCapability(
    "Pulse width (us)", 100, 0, PulseGenerator::MAX_ONE_SHOT_WIDTH_US);
static ButtonCapability fireButton("Fire", firePulse);

static void firePulse(const Capability& capability, void*) {
    if (capability.value == 0) {
        return;
    }

    if (!PulseGenerator::fireOnce(pulseWidthCapability.value)) {
        Serial.println("Single Shot: pulse request failed or a pulse is already active");
    }
}

bool SingleShotModule::registerCapabilities() {
    if (capabilitiesRegistered) {
        return true;
    }

    if (!BLEEngine::registerCapability(pulseWidthCapability, getName()) ||
        !BLEEngine::registerCapability(fireButton, getName()) ||
        !ocpUvloTelemetry.registerTelemetry(getName())) {
        Serial.println("Single Shot: failed to register capabilities or telemetry");
        return false;
    }

    capabilitiesRegistered = true;
    return true;
}

bool SingleShotModule::setup() {
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    if (!ocpUvloTelemetry.begin()) {
        return false;
    }
    if (!PulseGenerator::setPulseEventCallbacks(
            OcpUvloTelemetry::pulseStarted, OcpUvloTelemetry::pulseEnded) ||
        !PulseGenerator::beginOneShot(
            OUTPUT_PIN, PulseGenerator::MAX_ONE_SHOT_WIDTH_US)) {
        ocpUvloTelemetry.end();
        Serial.println("Single Shot: failed to initialize pulse generator");
        return false;
    }

    outputInitialized = true;
    return true;
}

void SingleShotModule::loop() {
    ocpUvloTelemetry.update();
}

bool SingleShotModule::deactivate() {
    if (!outputInitialized) {
        pinMode(OUTPUT_PIN, OUTPUT);
        digitalWrite(OUTPUT_PIN, LOW);
        return true;
    }

    if (!PulseGenerator::end()) {
        Serial.println("Single Shot: failed to release pulse generator");
        return false;
    }
    if (!ocpUvloTelemetry.end()) {
        Serial.println("Single Shot: failed to release OCP/UVLO interrupts");
        return false;
    }

    outputInitialized = false;
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    return true;
}
