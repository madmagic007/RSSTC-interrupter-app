#include "PulseGenerator.h"

#include <freertos/FreeRTOS.h>

bool PulseGenerator::setPulseEventCallbacks(PulseEventCallback onStart,
                                            PulseEventCallback onEnd) {
    if (initialized || timerHandle != nullptr || operatorHandle != nullptr ||
        comparatorHandle != nullptr || generatorHandle != nullptr) {
        return false;
    }

    pulseStartCallback = onStart;
    pulseEndCallback = onEnd;
    return true;
}

bool IRAM_ATTR PulseGenerator::onTimerEmpty(
    mcpwm_timer_handle_t, const mcpwm_timer_event_data_t*, void*) {
    PulseEventCallback callback = nullptr;
    portENTER_CRITICAL_ISR(&stateMux);
    if (timerRunning && outputEnabled && currentOnTimeUs > 0) {
        callback = pulseStartCallback;
    }
    portEXIT_CRITICAL_ISR(&stateMux);

    if (callback != nullptr) {
        callback();
    }
    return false;
}

bool IRAM_ATTR PulseGenerator::onTimerStopped(
    mcpwm_timer_handle_t, const mcpwm_timer_event_data_t*, void*) {
    portENTER_CRITICAL_ISR(&stateMux);
    timerRunning = false;
    outputEnabled = false;
    timerStopPending = false;
    portEXIT_CRITICAL_ISR(&stateMux);

    return false;
}

bool IRAM_ATTR PulseGenerator::onComparatorReached(
    mcpwm_cmpr_handle_t, const mcpwm_compare_event_data_t*, void*) {
    PulseEventCallback callback = nullptr;
    portENTER_CRITICAL_ISR(&stateMux);
    if (timerRunning && currentOnTimeUs > 0) {
        callback = pulseEndCallback;
    }
    portEXIT_CRITICAL_ISR(&stateMux);

    if (callback != nullptr) {
        callback();
    }
    return false;
}

bool PulseGenerator::begin(uint8_t pin, uint32_t onTimeUs,
                           uint32_t offTimeUs, bool bufferUpdates,
                           bool stopAtFull) {
    const uint64_t periodTicks =
        static_cast<uint64_t>(onTimeUs) + offTimeUs;
    if (initialized || periodTicks == 0 ||
        periodTicks > MAX_PERIOD_US || onTimeUs >= periodTicks) {
        return false;
    }

    mcpwm_timer_config_t timerConfig = {};
    timerConfig.group_id = 0;
    timerConfig.clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT;
    timerConfig.resolution_hz = TIMER_RESOLUTION_HZ;
    timerConfig.count_mode = MCPWM_TIMER_COUNT_MODE_UP;
    timerConfig.period_ticks = periodTicks;
    timerConfig.intr_priority = 3;
    timerConfig.flags.update_period_on_empty = bufferUpdates;
    if (mcpwm_new_timer(&timerConfig, &timerHandle) != ESP_OK) {
        end();
        return false;
    }

    mcpwm_operator_config_t operatorConfig = {};
    operatorConfig.group_id = 0;
    if (mcpwm_new_operator(&operatorConfig, &operatorHandle) != ESP_OK ||
        mcpwm_operator_connect_timer(operatorHandle, timerHandle) != ESP_OK) {
        end();
        return false;
    }

    mcpwm_comparator_config_t comparatorConfig = {};
    comparatorConfig.intr_priority = 3;
    comparatorConfig.flags.update_cmp_on_tez = bufferUpdates;
    if (mcpwm_new_comparator(
            operatorHandle, &comparatorConfig, &comparatorHandle) != ESP_OK) {
        end();
        return false;
    }

    mcpwm_generator_config_t generatorConfig = {};
    generatorConfig.gen_gpio_num = pin;
    if (mcpwm_new_generator(
            operatorHandle, &generatorConfig, &generatorHandle) != ESP_OK) {
        end();
        return false;
    }

    const mcpwm_generator_action_t startAction =
        onTimeUs == 0 ? MCPWM_GEN_ACTION_LOW : MCPWM_GEN_ACTION_HIGH;
    if (mcpwm_generator_set_action_on_timer_event(
            generatorHandle,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY,
                startAction)) != ESP_OK ||
        mcpwm_generator_set_action_on_compare_event(
            generatorHandle,
            MCPWM_GEN_COMPARE_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP, comparatorHandle,
                MCPWM_GEN_ACTION_LOW)) != ESP_OK ||
        mcpwm_comparator_set_compare_value(
            comparatorHandle, onTimeUs) != ESP_OK) {
        end();
        return false;
    }

    mcpwm_timer_event_callbacks_t timerCallbacks = {};
    timerCallbacks.on_empty =
        pulseStartCallback == nullptr ? nullptr : onTimerEmpty;
    timerCallbacks.on_stop = onTimerStopped;
    if (mcpwm_timer_register_event_callbacks(
            timerHandle, &timerCallbacks, nullptr) != ESP_OK) {
        end();
        return false;
    }

    if (pulseEndCallback != nullptr) {
        mcpwm_comparator_event_callbacks_t comparatorCallbacks = {};
        comparatorCallbacks.on_reach = onComparatorReached;
        if (mcpwm_comparator_register_event_callbacks(
                comparatorHandle, &comparatorCallbacks, nullptr) != ESP_OK) {
            end();
            return false;
        }
    }

    if (mcpwm_timer_enable(timerHandle) != ESP_OK) {
        end();
        return false;
    }

    timerEnabled = true;
    configuredPeriodTicks = periodTicks;
    currentOnTimeUs = onTimeUs;
    outputPin = pin;
    PulseGenerator::stopAtFull = stopAtFull;
    initialized = true;
    return true;
}

bool PulseGenerator::beginFrequency(uint8_t pin, uint32_t frequencyHz,
                                    uint32_t onTimeUs) {
    if (frequencyHz == 0) {
        return false;
    }
    const uint32_t periodTicks = TIMER_RESOLUTION_HZ / frequencyHz;
    if (periodTicks <= onTimeUs) {
        return false;
    }
    return begin(pin, onTimeUs, periodTicks - onTimeUs);
}

bool PulseGenerator::setInternal(uint32_t onTimeUs, uint32_t offTimeUs,
                                 bool fromIsr) {
    const uint64_t periodTicks =
        static_cast<uint64_t>(onTimeUs) + offTimeUs;
    if (!initialized || periodTicks == 0 ||
        periodTicks > MAX_PERIOD_US || onTimeUs >= periodTicks) {
        return false;
    }

    bool running;
    bool stopPending;
    if (fromIsr) {
        portENTER_CRITICAL_ISR(&stateMux);
        running = timerRunning;
        stopPending = timerStopPending;
        portEXIT_CRITICAL_ISR(&stateMux);
    } else {
        portENTER_CRITICAL(&stateMux);
        running = timerRunning;
        stopPending = timerStopPending;
        portEXIT_CRITICAL(&stateMux);
    }
    if (stopPending || (fromIsr && running)) {
        return false;
    }

    if (!fromIsr && onTimeUs == 0 && running && !stop()) {
        return false;
    }

    auto timer = timerHandle;
    auto comparator = comparatorHandle;
    auto generator = generatorHandle;
    if (mcpwm_timer_set_period(timer, periodTicks) != ESP_OK ||
        mcpwm_comparator_set_compare_value(
            comparator, onTimeUs) != ESP_OK ||
        mcpwm_generator_set_action_on_timer_event(
            generator,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY,
                onTimeUs == 0
                    ? MCPWM_GEN_ACTION_LOW
                    : MCPWM_GEN_ACTION_HIGH)) != ESP_OK) {
        return false;
    }

    if (fromIsr) {
        portENTER_CRITICAL_ISR(&stateMux);
        configuredPeriodTicks = periodTicks;
        currentOnTimeUs = onTimeUs;
        portEXIT_CRITICAL_ISR(&stateMux);
    } else {
        portENTER_CRITICAL(&stateMux);
        configuredPeriodTicks = periodTicks;
        currentOnTimeUs = onTimeUs;
        portEXIT_CRITICAL(&stateMux);
    }
    return true;
}

bool PulseGenerator::set(uint32_t onTimeUs, uint32_t offTimeUs) {
    return setInternal(onTimeUs, offTimeUs, false);
}

bool PulseGenerator::setFromIsr(uint32_t onTimeUs, uint32_t offTimeUs) {
    return setInternal(onTimeUs, offTimeUs, true);
}

bool PulseGenerator::setFrequency(uint32_t frequencyHz,
                                  uint32_t onTimeUs) {
    if (frequencyHz == 0) {
        return false;
    }
    const uint32_t periodTicks = TIMER_RESOLUTION_HZ / frequencyHz;
    if (periodTicks <= onTimeUs) {
        return false;
    }
    return set(onTimeUs, periodTicks - onTimeUs);
}

bool PulseGenerator::setBps(uint32_t bps) {
    uint32_t onTimeUs;
    portENTER_CRITICAL(&stateMux);
    onTimeUs = currentOnTimeUs;
    portEXIT_CRITICAL(&stateMux);
    if (!setFrequency(bps, onTimeUs)) {
        return false;
    }
    return onTimeUs == 0 || start();
}

bool PulseGenerator::setOnTimeUs(uint32_t onTimeUs) {
    uint32_t periodTicks;
    portENTER_CRITICAL(&stateMux);
    periodTicks = configuredPeriodTicks;
    portEXIT_CRITICAL(&stateMux);
    if (periodTicks <= onTimeUs) {
        return false;
    }
    if (!set(onTimeUs, periodTicks - onTimeUs)) {
        return false;
    }
    return onTimeUs == 0 || start();
}

bool PulseGenerator::startInternal(bool fromIsr) {
    if (!initialized) {
        return false;
    }

    bool running;
    bool stopPending;
    uint32_t onTimeUs;
    if (fromIsr) {
        portENTER_CRITICAL_ISR(&stateMux);
        running = timerRunning;
        stopPending = timerStopPending;
        onTimeUs = currentOnTimeUs;
        if (!running && !stopPending && onTimeUs > 0) {
            timerRunning = true;
            outputEnabled = true;
        }
        portEXIT_CRITICAL_ISR(&stateMux);
    } else {
        portENTER_CRITICAL(&stateMux);
        running = timerRunning;
        stopPending = timerStopPending;
        onTimeUs = currentOnTimeUs;
        if (!running && !stopPending && onTimeUs > 0) {
            timerRunning = true;
            outputEnabled = true;
        }
        portEXIT_CRITICAL(&stateMux);
    }

    if (running) {
        return true;
    }
    if (stopPending) {
        return false;
    }
    if (onTimeUs == 0) {
        return true;
    }

    if (mcpwm_generator_set_force_level(
            generatorHandle, -1, true) != ESP_OK ||
        mcpwm_generator_set_action_on_timer_event(
            generatorHandle,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY,
                MCPWM_GEN_ACTION_HIGH)) != ESP_OK ||
        mcpwm_timer_start_stop(
            timerHandle, MCPWM_TIMER_START_NO_STOP) != ESP_OK) {
        if (fromIsr) {
            portENTER_CRITICAL_ISR(&stateMux);
            timerRunning = false;
            outputEnabled = false;
            portEXIT_CRITICAL_ISR(&stateMux);
        } else {
            portENTER_CRITICAL(&stateMux);
            timerRunning = false;
            outputEnabled = false;
            portEXIT_CRITICAL(&stateMux);
        }
        return false;
    }
    return true;
}

bool PulseGenerator::start() {
    return startInternal(false);
}

bool IRAM_ATTR PulseGenerator::startFromIsr() {
    return startInternal(true);
}

bool PulseGenerator::requestStopInternal(bool fromIsr) {
    bool running;
    bool stopPending;
    if (fromIsr) {
        portENTER_CRITICAL_ISR(&stateMux);
        running = timerRunning;
        stopPending = timerStopPending;
        if (running && !stopPending) {
            outputEnabled = false;
            timerStopPending = true;
        }
        portEXIT_CRITICAL_ISR(&stateMux);
    } else {
        portENTER_CRITICAL(&stateMux);
        running = timerRunning;
        stopPending = timerStopPending;
        if (running && !stopPending) {
            outputEnabled = false;
            timerStopPending = true;
        }
        portEXIT_CRITICAL(&stateMux);
    }

    if (!running || stopPending) {
        return true;
    }

    const mcpwm_timer_event_t stopEvent =
        stopAtFull ? MCPWM_TIMER_EVENT_FULL : MCPWM_TIMER_EVENT_EMPTY;
    const mcpwm_timer_start_stop_cmd_t stopCommand =
        stopAtFull ? MCPWM_TIMER_STOP_FULL : MCPWM_TIMER_STOP_EMPTY;
    if (mcpwm_generator_set_action_on_timer_event(
            generatorHandle,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP, stopEvent,
                MCPWM_GEN_ACTION_LOW)) != ESP_OK ||
        mcpwm_timer_start_stop(
            timerHandle, stopCommand) != ESP_OK) {
        if (fromIsr) {
            portENTER_CRITICAL_ISR(&stateMux);
            timerStopPending = false;
            outputEnabled = true;
            portEXIT_CRITICAL_ISR(&stateMux);
        } else {
            portENTER_CRITICAL(&stateMux);
            timerStopPending = false;
            outputEnabled = true;
            portEXIT_CRITICAL(&stateMux);
        }
        mcpwm_generator_set_action_on_timer_event(
            generatorHandle,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY,
                MCPWM_GEN_ACTION_HIGH));
        return false;
    }
    return true;
}

bool IRAM_ATTR PulseGenerator::requestStopFromIsr() {
    return requestStopInternal(true);
}

bool PulseGenerator::isRunning() {
    portENTER_CRITICAL(&stateMux);
    const bool running = timerRunning;
    portEXIT_CRITICAL(&stateMux);
    return running;
}

bool IRAM_ATTR PulseGenerator::isRunningFromIsr() {
    portENTER_CRITICAL_ISR(&stateMux);
    const bool running = timerRunning;
    portEXIT_CRITICAL_ISR(&stateMux);
    return running;
}

bool PulseGenerator::stop() {
    bool running;
    bool stopPending;
    portENTER_CRITICAL(&stateMux);
    running = timerRunning;
    stopPending = timerStopPending;
    portEXIT_CRITICAL(&stateMux);
    if (!running && !stopPending) {
        return true;
    }

    if (!stopPending && !requestStopInternal(false)) {
        return false;
    }

    const TickType_t timeout = pdMS_TO_TICKS(100);
    const TickType_t startTime = xTaskGetTickCount();
    while (isRunning()) {
        if (xTaskGetTickCount() - startTime >= timeout) {
            return false;
        }
        vTaskDelay(1);
    }
    return true;
}

bool PulseGenerator::end() {
    if (initialized && !stop()) {
        return false;
    }

    if (generatorHandle != nullptr) {
        mcpwm_generator_set_force_level(generatorHandle, 0, true);
        if (mcpwm_del_generator(generatorHandle) != ESP_OK) {
            return false;
        }
        generatorHandle = nullptr;
    }
    if (comparatorHandle != nullptr) {
        if (mcpwm_del_comparator(comparatorHandle) != ESP_OK) {
            return false;
        }
        comparatorHandle = nullptr;
    }
    if (operatorHandle != nullptr) {
        if (mcpwm_del_operator(operatorHandle) != ESP_OK) {
            return false;
        }
        operatorHandle = nullptr;
    }
    if (timerHandle != nullptr && timerEnabled) {
        if (mcpwm_timer_disable(timerHandle) != ESP_OK) {
            return false;
        }
        timerEnabled = false;
    }
    if (timerHandle != nullptr) {
        if (mcpwm_del_timer(timerHandle) != ESP_OK) {
            return false;
        }
        timerHandle = nullptr;
    }
    portENTER_CRITICAL(&stateMux);
    initialized = false;
    timerEnabled = false;
    timerRunning = false;
    outputEnabled = false;
    timerStopPending = false;
    stopAtFull = false;
    configuredPeriodTicks = 0;
    currentOnTimeUs = 0;
    outputPin = -1;
    portEXIT_CRITICAL(&stateMux);
    pulseStartCallback = nullptr;
    pulseEndCallback = nullptr;
    return true;
}
