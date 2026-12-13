#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>

#include "telemetry/NumberTelemetry.h"

class OcpUvloTelemetry {
public:
    bool registerTelemetry(const String& moduleName,
                           bool includeOcpTripCount = false);
    bool begin();
    bool end();
    void update();

    static void IRAM_ATTR pulseStarted();
    static void IRAM_ATTR pulseEnded();

private:
    static constexpr uint8_t UVLO_PIN = 20;
    static constexpr uint8_t OCP_PIN = 19;
    static constexpr uint8_t PULSE_HISTORY_SIZE = 10;

    static void IRAM_ATTR onUvloTrip();
    static void IRAM_ATTR onOcpTrip();

    void startPulse();
    void finishPulse();

    NumberTelemetry uvloTripCount{"UVLO trip count"};
    NumberTelemetry ocpTripCount{"OCP trip count"};
    NumberTelemetry averageOcpTripsPerPulse{
        "Average OCP trips per pulse", 0, 1};
    bool includeOcpTripCount = false;
    uint32_t lastReportMs = 0;
    portMUX_TYPE pulseMux = portMUX_INITIALIZER_UNLOCKED;
    uint16_t currentPulseOcpTrips = 0;
    uint16_t recentPulseOcpTrips[PULSE_HISTORY_SIZE] = {};
    uint32_t recentOcpTripSum = 0;
    uint8_t recentPulseCount = 0;
    uint8_t nextPulseHistoryIndex = 0;
    bool pulseWindowActive = false;

    static OcpUvloTelemetry* volatile activeInstance;
};
