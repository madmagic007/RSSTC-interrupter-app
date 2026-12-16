#include "SingleShotModule.h"

#include "BLEEngine.h"
#include "PulseGenerator.h"
#include "capabilities/ButtonCapability.h"
#include "capabilities/NumberCapability.h"
#include "telemetry/OcpUvloTelemetry.h"

static constexpr uint8_t OUTPUT_PIN = 14;
static constexpr uint32_t STOP_WINDOW_US = 50;

static OcpUvloTelemetry ocpUvloTelemetry;
static bool capabilitiesRegistered = false;
static bool outputInitialized = false;
static volatile bool stopFailed = false;
static portMUX_TYPE stopFailureMux = portMUX_INITIALIZER_UNLOCKED;

static void firePulse(const Capability&, void*);
static void onSingleShotPulseEnded();
static NumberCapability pulseWidthCapability(
    "Pulse width (us)", 100, 0, 1000);
static ButtonCapability fireButton("Fire", firePulse);

static void firePulse(const Capability& capability, void*) {
    if (capability.value == 0) {
        return;
    }

    if (PulseGenerator::isRunning()) {
        return;
    }

    const uint32_t onTimeUs = pulseWidthCapability.value;
    if (!PulseGenerator::set(onTimeUs, STOP_WINDOW_US) ||
        !PulseGenerator::start()) {
        Serial.println("Single Shot: failed to start pulse");
    }
}

static void onSingleShotPulseEnded() {
    OcpUvloTelemetry::pulseEnded();
    if (!PulseGenerator::requestStopFromIsr()) {
        portENTER_CRITICAL_ISR(&stopFailureMux);
        stopFailed = true;
        portEXIT_CRITICAL_ISR(&stopFailureMux);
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
        Serial.println("Single Shot: fault telemetry initialization failed");
        return false;
    }
    if (!PulseGenerator::setPulseEventCallbacks(
            OcpUvloTelemetry::pulseStarted, onSingleShotPulseEnded) ||
        !PulseGenerator::begin(
        OUTPUT_PIN, 100, STOP_WINDOW_US, false, true)) {
        ocpUvloTelemetry.end();
        Serial.println("Single Shot: failed to initialize pulse generator");
        return false;
    }

    outputInitialized = true;
    return true;
}

void SingleShotModule::loop() {
    ocpUvloTelemetry.update();
    bool failed;
    portENTER_CRITICAL(&stopFailureMux);
    failed = stopFailed;
    stopFailed = false;
    portEXIT_CRITICAL(&stopFailureMux);
    if (failed) {
        Serial.println("Single Shot: failed to request pulse stop");
    }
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
