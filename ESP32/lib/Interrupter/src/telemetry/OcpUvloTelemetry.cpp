#include "OcpUvloTelemetry.h"

#include "BLEEngine.h"
#include "Interrupter.h"

OcpUvloTelemetry* volatile OcpUvloTelemetry::activeInstance = nullptr;

bool OcpUvloTelemetry::registerTelemetry(const String& moduleName,
                                         bool registerOcpTripCount) {
    includeOcpTripCount = registerOcpTripCount;
    if (!BLEEngine::registerTelemetry(uvloTripCount, moduleName) ||
        (includeOcpTripCount &&
         !BLEEngine::registerTelemetry(ocpTripCount, moduleName)) ||
        !BLEEngine::registerTelemetry(
            averageOcpTripsPerPulse, moduleName)) {
        Serial.println("Failed to register fault telemetry");
        return false;
    }
    return true;
}

bool OcpUvloTelemetry::begin() {
    if (activeInstance != nullptr && activeInstance != this) {
        Serial.println("Fault telemetry is already active");
        return false;
    }

    activeInstance = this;
    pinMode(UVLO_PIN, INPUT_PULLDOWN);
    pinMode(OCP_PIN, INPUT_PULLUP);
    if (!Interrupter::registerGpioInterrupt(UVLO_PIN, RISING, onUvloTrip)) {
        activeInstance = nullptr;
        Serial.println("Failed to register UVLO interrupt");
        return false;
    }
    if (!Interrupter::registerGpioInterrupt(OCP_PIN, FALLING, onOcpTrip)) {
        Interrupter::unregisterGpioInterrupt(UVLO_PIN);
        activeInstance = nullptr;
        Serial.println("Failed to register OCP interrupt");
        return false;
    }

    return true;
}

bool OcpUvloTelemetry::end() {
    const bool uvloDetached =
        Interrupter::unregisterGpioInterrupt(UVLO_PIN);
    const bool ocpDetached =
        Interrupter::unregisterGpioInterrupt(OCP_PIN);
    if (activeInstance == this) {
        activeInstance = nullptr;
    }

    portENTER_CRITICAL(&pulseMux);
    pulseWindowActive = false;
    currentPulseOcpTrips = 0;
    portEXIT_CRITICAL(&pulseMux);
    return uvloDetached && ocpDetached;
}

void OcpUvloTelemetry::update() {
    uint32_t pulseCount;
    uint32_t tripSum;
    portENTER_CRITICAL(&pulseMux);
    pulseCount = recentPulseCount;
    tripSum = recentOcpTripSum;
    portEXIT_CRITICAL(&pulseMux);

    const uint32_t averageTenths =
        pulseCount == 0 ? 0 : (tripSum * 10 + pulseCount / 2) / pulseCount;
    averageOcpTripsPerPulse.setValue(averageTenths);

    const uint32_t now = millis();
    if (now - lastReportMs >= 1000) {
        BLEEngine::reportTelemetrySnapshot();
        lastReportMs = now;
    }
}

void IRAM_ATTR OcpUvloTelemetry::onUvloTrip() {
    OcpUvloTelemetry* instance = activeInstance;
    if (instance != nullptr) {
        instance->uvloTripCount.increment();
    }
}

void IRAM_ATTR OcpUvloTelemetry::onOcpTrip() {
    OcpUvloTelemetry* instance = activeInstance;
    if (instance == nullptr) {
        return;
    }

    if (instance->includeOcpTripCount) {
        instance->ocpTripCount.increment();
    }

    portENTER_CRITICAL_ISR(&instance->pulseMux);
    if (instance->pulseWindowActive) {
        instance->currentPulseOcpTrips++;
    }
    portEXIT_CRITICAL_ISR(&instance->pulseMux);
}

void IRAM_ATTR OcpUvloTelemetry::pulseStarted() {
    OcpUvloTelemetry* instance = activeInstance;
    if (instance != nullptr) {
        instance->startPulse();
    }
}

void IRAM_ATTR OcpUvloTelemetry::pulseEnded() {
    OcpUvloTelemetry* instance = activeInstance;
    if (instance != nullptr) {
        instance->finishPulse();
    }
}

void IRAM_ATTR OcpUvloTelemetry::startPulse() {
    portENTER_CRITICAL_ISR(&pulseMux);
    currentPulseOcpTrips = 0;
    pulseWindowActive = true;
    portEXIT_CRITICAL_ISR(&pulseMux);
}

void IRAM_ATTR OcpUvloTelemetry::finishPulse() {
    portENTER_CRITICAL_ISR(&pulseMux);
    if (pulseWindowActive) {
        if (recentPulseCount == PULSE_HISTORY_SIZE) {
            recentOcpTripSum -=
                recentPulseOcpTrips[nextPulseHistoryIndex];
        } else {
            recentPulseCount++;
        }

        recentPulseOcpTrips[nextPulseHistoryIndex] = currentPulseOcpTrips;
        recentOcpTripSum += currentPulseOcpTrips;
        nextPulseHistoryIndex =
            (nextPulseHistoryIndex + 1) % PULSE_HISTORY_SIZE;
        pulseWindowActive = false;
    }
    portEXIT_CRITICAL_ISR(&pulseMux);
}
