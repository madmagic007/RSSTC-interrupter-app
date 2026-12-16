#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>

#include "driver/mcpwm_prelude.h"

class PulseGenerator {
public:
    static constexpr uint32_t TIMER_RESOLUTION_HZ = 1000000;
    static constexpr uint32_t MAX_PERIOD_US = 65535;
    using PulseEventCallback = void (*)();

    static bool setPulseEventCallbacks(PulseEventCallback onStart = nullptr,
                                       PulseEventCallback onEnd = nullptr);
    static bool begin(uint8_t pin, uint32_t onTimeUs, uint32_t offTimeUs,
                      bool bufferUpdates = true, bool stopAtFull = false);
    static bool beginFrequency(uint8_t pin, uint32_t frequencyHz, uint32_t onTimeUs);
    static bool set(uint32_t onTimeUs, uint32_t offTimeUs);
    static bool setFromIsr(uint32_t onTimeUs, uint32_t offTimeUs);
    static bool setFrequency(uint32_t frequencyHz, uint32_t onTimeUs);
    static bool setBps(uint32_t bps);
    static bool setOnTimeUs(uint32_t onTimeUs);
    static bool start();
    static bool IRAM_ATTR startFromIsr();
    static bool IRAM_ATTR requestStopFromIsr();
    static bool isRunning();
    static bool IRAM_ATTR isRunningFromIsr();
    static bool stop();
    static bool end();

private:
    static bool setInternal(uint32_t onTimeUs, uint32_t offTimeUs,
                            bool fromIsr);
    static bool startInternal(bool fromIsr);
    static bool requestStopInternal(bool fromIsr);
    static bool IRAM_ATTR onTimerEmpty(
        mcpwm_timer_handle_t timer,
        const mcpwm_timer_event_data_t* eventData, void* userData);
    static bool IRAM_ATTR onTimerStopped(
        mcpwm_timer_handle_t timer,
        const mcpwm_timer_event_data_t* eventData, void* userData);
    static bool IRAM_ATTR onComparatorReached(
        mcpwm_cmpr_handle_t comparator,
        const mcpwm_compare_event_data_t* eventData, void* userData);

    static inline mcpwm_timer_handle_t timerHandle = nullptr;
    static inline mcpwm_oper_handle_t operatorHandle = nullptr;
    static inline mcpwm_cmpr_handle_t comparatorHandle = nullptr;
    static inline mcpwm_gen_handle_t generatorHandle = nullptr;
    static inline portMUX_TYPE stateMux = portMUX_INITIALIZER_UNLOCKED;
    static inline PulseEventCallback pulseStartCallback = nullptr;
    static inline PulseEventCallback pulseEndCallback = nullptr;
    static inline uint32_t configuredPeriodTicks = 0;
    static inline uint32_t currentOnTimeUs = 0;
    static inline int outputPin = -1;
    static inline bool initialized = false;
    static inline bool timerEnabled = false;
    static inline bool timerRunning = false;
    static inline bool outputEnabled = false;
    static inline bool timerStopPending = false;
    static inline bool stopAtFull = false;
};
