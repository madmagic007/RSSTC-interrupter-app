
#include "PulseGenerator.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

uint32_t PulseGenerator::periodToTicks(uint32_t bps) {
    return TIMER_RESOLUTION / bps;
}

uint32_t PulseGenerator::pulseWidthToTicks(uint32_t onTimeUs) {
    return onTimeUs;
}

bool PulseGenerator::setPulseEventCallbacks(PulseEventCallback onStart,
                                            PulseEventCallback onEnd) {
    if (initialized || timerHandle != nullptr || onStart == nullptr ||
        onEnd == nullptr) {
        return false;
    }

    pulseStartCallback = onStart;
    pulseEndCallback = onEnd;
    return true;
}

bool PulseGenerator::onTimerEmpty(mcpwm_timer_handle_t,
                                  const mcpwm_timer_event_data_t*, void*) {
    if (timerStopPending) {
        timerRunning = false;
        timerStopPending = false;
        BaseType_t taskWoken = pdFALSE;
        xSemaphoreGiveFromISR(
            static_cast<SemaphoreHandle_t>(timerStoppedSemaphore), &taskWoken);
        return taskWoken == pdTRUE;
    }

    if (outputEnabled && currentOnTimeUs > 0 && pulseStartCallback != nullptr) {
        pulseStartCallback();
    }
    return false;
}

bool PulseGenerator::onTimerFull(mcpwm_timer_handle_t,
                                 const mcpwm_timer_event_data_t*, void*) {
    if (oneShotMode && oneShotActive) {
        outputEnabled = false;
        timerRunning = false;
        oneShotActive = false;
    }
    return false;
}

bool PulseGenerator::onComparatorReached(mcpwm_cmpr_handle_t,
                                         const mcpwm_compare_event_data_t*,
                                         void*) {
    if (outputEnabled && currentOnTimeUs > 0 && pulseEndCallback != nullptr) {
        pulseEndCallback();
    }
    return false;
}

bool PulseGenerator::begin(uint8_t pin, const NumberCapability& bpsCapability,
                           const NumberCapability& onTimeCapability) {
    return begin(pin, bpsCapability.value, onTimeCapability.value,
                 bpsCapability.max, onTimeCapability.max);
}

bool PulseGenerator::begin(uint8_t pin, uint32_t bps, uint32_t onTimeUs, uint32_t maxBPS, uint32_t maxOnTime) {
    if (bps < MIN_BPS || bps > 1000) {
        return false;
    }
    return beginInternal(pin, bps, onTimeUs, maxBPS, maxOnTime,
                         periodToTicks(bps), false);
}

bool PulseGenerator::beginOneShot(uint8_t pin, uint32_t maxOnTimeUs) {
    if (maxOnTimeUs > MAX_ONE_SHOT_WIDTH_US) {
        return false;
    }
    return beginInternal(pin, 0, 0, 0, maxOnTimeUs,
                         maxOnTimeUs + 1, true);
}

bool PulseGenerator::beginInternal(uint8_t pin, uint32_t bps,
                                   uint32_t onTimeUs, uint32_t maxBPS,
                                   uint32_t maximumOnTimeUs,
                                   uint32_t periodTicks, bool useOneShotMode) {
    if (initialized) {
        return false;
    }

    if ((!useOneShotMode &&
         (maxBPS < MIN_BPS || maxBPS > 1000 ||
          bps < MIN_BPS || bps > maxBPS)) ||
        maximumOnTimeUs > MAX_TIMER_PERIOD_TICKS ||
        onTimeUs > maximumOnTimeUs ||
        periodTicks == 0 || periodTicks > MAX_TIMER_PERIOD_TICKS) {
        return false;
    }

    const uint32_t pulseWidthTicks = pulseWidthToTicks(onTimeUs);

    if (periodTicks == 0 || periodTicks > MAX_TIMER_PERIOD_TICKS ||
        pulseWidthTicks >= periodTicks) {
        return false;
    }

    mcpwm_timer_handle_t timer = nullptr;
    mcpwm_oper_handle_t oper = nullptr;
    mcpwm_cmpr_handle_t comparator = nullptr;
    mcpwm_gen_handle_t generator = nullptr;

    SemaphoreHandle_t stoppedSemaphore = xSemaphoreCreateBinary();
    if (stoppedSemaphore == nullptr) {
        return false;
    }
    timerStoppedSemaphore = stoppedSemaphore;

    mcpwm_timer_config_t timerConfig = {};
    timerConfig.group_id = 0;
    timerConfig.clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT;
    timerConfig.resolution_hz = TIMER_RESOLUTION;
    timerConfig.count_mode = MCPWM_TIMER_COUNT_MODE_UP;
    timerConfig.period_ticks = periodTicks;
    timerConfig.flags.update_period_on_empty = false;

    if (mcpwm_new_timer(&timerConfig, &timer) != ESP_OK) {
        vSemaphoreDelete(stoppedSemaphore);
        timerStoppedSemaphore = nullptr;
        return false;
    }
    timerHandle = timer;

    mcpwm_operator_config_t operatorConfig = {};
    operatorConfig.group_id = 0;

    if (mcpwm_new_operator(&operatorConfig, &oper) != ESP_OK) {
        end();
        return false;
    }
    operatorHandle = oper;

    if (mcpwm_operator_connect_timer(oper, timer) != ESP_OK) {
        end();
        return false;
    }

    mcpwm_comparator_config_t comparatorConfig = {};
    comparatorConfig.flags.update_cmp_on_tez = false;

    if (mcpwm_new_comparator(oper, &comparatorConfig, &comparator) != ESP_OK) {
        end();
        return false;
    }
    comparatorHandle = comparator;

    mcpwm_generator_config_t generatorConfig = {};
    generatorConfig.gen_gpio_num = pin;

    if (mcpwm_new_generator(oper, &generatorConfig, &generator) != ESP_OK) {
        end();
        return false;
    }
    generatorHandle = generator;

    const mcpwm_generator_action_t startAction =
        pulseWidthTicks == 0 ? MCPWM_GEN_ACTION_LOW : MCPWM_GEN_ACTION_HIGH;
    if (mcpwm_generator_set_action_on_timer_event(
        generator,
        MCPWM_GEN_TIMER_EVENT_ACTION(
            MCPWM_TIMER_DIRECTION_UP,
            MCPWM_TIMER_EVENT_EMPTY,
            startAction
        )
    ) != ESP_OK) {
        end();
        return false;
    }

    if (mcpwm_generator_set_action_on_compare_event(
        generator,
        MCPWM_GEN_COMPARE_EVENT_ACTION(
            MCPWM_TIMER_DIRECTION_UP,
            comparator,
            MCPWM_GEN_ACTION_LOW
        )
    ) != ESP_OK) {
        end();
        return false;
    }

    if (useOneShotMode &&
        mcpwm_generator_set_action_on_timer_event(
            generator,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP,
                MCPWM_TIMER_EVENT_FULL,
                MCPWM_GEN_ACTION_LOW
            )
        ) != ESP_OK) {
        end();
        return false;
    }

    if (mcpwm_comparator_set_compare_value(comparator, pulseWidthTicks) != ESP_OK) {
        end();
        return false;
    }

    mcpwm_timer_event_callbacks_t timerCallbacks = {};
    timerCallbacks.on_empty = onTimerEmpty;
    timerCallbacks.on_full = onTimerFull;
    if (mcpwm_timer_register_event_callbacks(
            timer, &timerCallbacks, nullptr) != ESP_OK) {
        end();
        return false;
    }

    if (pulseEndCallback != nullptr) {
        mcpwm_comparator_event_callbacks_t comparatorCallbacks = {};
        comparatorCallbacks.on_reach = onComparatorReached;
        if (mcpwm_comparator_register_event_callbacks(
                comparator, &comparatorCallbacks, nullptr) != ESP_OK) {
            end();
            return false;
        }
    }

    if (mcpwm_timer_enable(timer) != ESP_OK) {
        end();
        return false;
    }
    timerEnabled = true;

    outputPin = pin;
    currentBps = bps;
    currentOnTimeUs = onTimeUs;
    maxBps = maxBPS;
    maxOnTimeUs = maximumOnTimeUs;
    configuredPeriodTicks = periodTicks;
    initialized = true;
    oneShotMode = useOneShotMode;
    oneShotActive = false;
    outputEnabled = onTimeUs != 0;

    if (onTimeUs != 0 && !oneShotMode &&
        mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP) != ESP_OK) {
        initialized = false;
        outputEnabled = false;
        end();
        return false;
    }
    timerRunning = onTimeUs != 0 && !oneShotMode;

    return true;
}

bool PulseGenerator::fireOnce(uint32_t onTimeUs) {
    if (!initialized || !oneShotMode || oneShotActive ||
        onTimeUs > maxOnTimeUs) {
        return false;
    }
    if (onTimeUs == 0) {
        return true;
    }

    auto comparator = static_cast<mcpwm_cmpr_handle_t>(comparatorHandle);
    auto generator = static_cast<mcpwm_gen_handle_t>(generatorHandle);
    auto timer = static_cast<mcpwm_timer_handle_t>(timerHandle);

    if (mcpwm_comparator_set_compare_value(
            comparator, pulseWidthToTicks(onTimeUs)) != ESP_OK ||
        mcpwm_generator_set_action_on_timer_event(
            generator,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP,
                MCPWM_TIMER_EVENT_EMPTY,
                MCPWM_GEN_ACTION_HIGH
            )
        ) != ESP_OK) {
        return false;
    }

    currentOnTimeUs = onTimeUs;
    outputEnabled = true;
    oneShotActive = true;
    timerRunning = true;
    if (mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_STOP_FULL) != ESP_OK) {
        outputEnabled = false;
        oneShotActive = false;
        timerRunning = false;
        mcpwm_generator_set_action_on_timer_event(
            generator,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP,
                MCPWM_TIMER_EVENT_EMPTY,
                MCPWM_GEN_ACTION_LOW
            )
        );
        return false;
    }

    return true;
}

bool PulseGenerator::enable() {
    if (!initialized || oneShotMode || currentOnTimeUs == 0) {
        return false;
    }

    auto generator = static_cast<mcpwm_gen_handle_t>(generatorHandle);
    if (mcpwm_generator_set_action_on_timer_event(
        generator,
        MCPWM_GEN_TIMER_EVENT_ACTION(
            MCPWM_TIMER_DIRECTION_UP,
            MCPWM_TIMER_EVENT_EMPTY,
            MCPWM_GEN_ACTION_HIGH
        )
    ) != ESP_OK) {
        return false;
    }

    if (outputEnabled) {
        return true;
    }

    auto timer = static_cast<mcpwm_timer_handle_t>(timerHandle);
    outputEnabled = true;
    if (mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP) != ESP_OK) {
        outputEnabled = false;
        return false;
    }
    timerRunning = true;

    return true;
}

bool PulseGenerator::disable() {
    if (!initialized || oneShotMode) {
        return false;
    }

    return stopAtPeriodBoundary();
}

bool PulseGenerator::stopAtPeriodBoundary() {
    if (oneShotMode) {
        while (oneShotActive) {
            vTaskDelay(1);
        }
        return true;
    }

    if (!timerRunning && !timerStopPending) {
        outputEnabled = false;
        return true;
    }

    SemaphoreHandle_t stoppedSemaphore =
        static_cast<SemaphoreHandle_t>(timerStoppedSemaphore);
    if (stoppedSemaphore == nullptr) {
        return false;
    }

    if (timerStopPending) {
        if (xSemaphoreTake(stoppedSemaphore, pdMS_TO_TICKS(100)) != pdTRUE) {
            return false;
        }
        return true;
    }

    auto generator = static_cast<mcpwm_gen_handle_t>(generatorHandle);
    if (mcpwm_generator_set_action_on_timer_event(
            generator,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP,
                MCPWM_TIMER_EVENT_EMPTY,
                MCPWM_GEN_ACTION_LOW
            )
        ) != ESP_OK) {
        return false;
    }

    xSemaphoreTake(stoppedSemaphore, 0);
    outputEnabled = false;
    timerStopPending = true;
    auto timer = static_cast<mcpwm_timer_handle_t>(timerHandle);
    if (mcpwm_timer_start_stop(timer, MCPWM_TIMER_STOP_EMPTY) != ESP_OK) {
        timerStopPending = false;
        outputEnabled = true;
        mcpwm_generator_set_action_on_timer_event(
            generator,
            MCPWM_GEN_TIMER_EVENT_ACTION(
                MCPWM_TIMER_DIRECTION_UP,
                MCPWM_TIMER_EVENT_EMPTY,
                MCPWM_GEN_ACTION_HIGH
            )
        );
        return false;
    }

    return xSemaphoreTake(stoppedSemaphore, pdMS_TO_TICKS(100)) == pdTRUE;
}

bool PulseGenerator::end() {
    if (timerHandle == nullptr && operatorHandle == nullptr &&
        comparatorHandle == nullptr && generatorHandle == nullptr) {
        initialized = false;
        outputEnabled = false;
        timerEnabled = false;
        timerRunning = false;
        oneShotMode = false;
        oneShotActive = false;
        timerStopPending = false;
        pulseStartCallback = nullptr;
        pulseEndCallback = nullptr;
        if (timerStoppedSemaphore != nullptr) {
            vSemaphoreDelete(
                static_cast<SemaphoreHandle_t>(timerStoppedSemaphore));
            timerStoppedSemaphore = nullptr;
        }
        return true;
    }

    if (initialized && !stopAtPeriodBoundary()) {
        return false;
    }

    auto timer = static_cast<mcpwm_timer_handle_t>(timerHandle);
    auto generator = static_cast<mcpwm_gen_handle_t>(generatorHandle);
    auto comparator = static_cast<mcpwm_cmpr_handle_t>(comparatorHandle);
    auto oper = static_cast<mcpwm_oper_handle_t>(operatorHandle);

    if (generator != nullptr && mcpwm_del_generator(generator) != ESP_OK) {
        return false;
    }
    generatorHandle = nullptr;
    if (comparator != nullptr && mcpwm_del_comparator(comparator) != ESP_OK) {
        return false;
    }
    comparatorHandle = nullptr;
    if (oper != nullptr && mcpwm_del_operator(oper) != ESP_OK) {
        return false;
    }
    operatorHandle = nullptr;
    if (timer != nullptr && timerEnabled) {
        if (mcpwm_timer_disable(timer) != ESP_OK) {
            return false;
        }
        timerEnabled = false;
    }
    if (timer != nullptr && mcpwm_del_timer(timer) != ESP_OK) {
        return false;
    }

    timerHandle = nullptr;
    comparatorHandle = nullptr;
    generatorHandle = nullptr;
    operatorHandle = nullptr;
    initialized = false;
    outputEnabled = false;
    timerEnabled = false;
    timerRunning = false;
    oneShotMode = false;
    oneShotActive = false;
    timerStopPending = false;
    currentBps = 0;
    currentOnTimeUs = 0;
    maxBps = 0;
    maxOnTimeUs = 0;
    configuredPeriodTicks = 0;
    pulseStartCallback = nullptr;
    pulseEndCallback = nullptr;
    outputPin = -1;
    if (timerStoppedSemaphore != nullptr) {
        vSemaphoreDelete(
            static_cast<SemaphoreHandle_t>(timerStoppedSemaphore));
        timerStoppedSemaphore = nullptr;
    }
    return true;
}

bool PulseGenerator::set(uint32_t bps, uint32_t onTimeUs) {
    if (!initialized || oneShotMode) {
        return false;
    }

    if (bps < MIN_BPS || bps > maxBps || onTimeUs > maxOnTimeUs) {
        return false;
    }

    const uint32_t periodTicks = periodToTicks(bps);
    const uint32_t pulseWidthTicks = pulseWidthToTicks(onTimeUs);

    if (periodTicks == 0 || periodTicks > MAX_TIMER_PERIOD_TICKS ||
        pulseWidthTicks >= periodTicks) {
        return false;
    }

    if (!stopAtPeriodBoundary()) {
        return false;
    }

    auto timer = static_cast<mcpwm_timer_handle_t>(timerHandle);
    auto comparator = static_cast<mcpwm_cmpr_handle_t>(comparatorHandle);
    auto generator = static_cast<mcpwm_gen_handle_t>(generatorHandle);

    if (mcpwm_timer_set_period(timer, periodTicks) != ESP_OK) {
        return false;
    }

    if (mcpwm_comparator_set_compare_value(comparator, pulseWidthTicks) != ESP_OK) {
        return false;
    }

    const mcpwm_generator_action_t startAction =
        pulseWidthTicks == 0 ? MCPWM_GEN_ACTION_LOW : MCPWM_GEN_ACTION_HIGH;
    if (mcpwm_generator_set_action_on_timer_event(
        generator,
        MCPWM_GEN_TIMER_EVENT_ACTION(
            MCPWM_TIMER_DIRECTION_UP,
            MCPWM_TIMER_EVENT_EMPTY,
            startAction
        )
    ) != ESP_OK) {
        return false;
    }

    currentBps = bps;
    currentOnTimeUs = onTimeUs;
    configuredPeriodTicks = periodTicks;

    if (onTimeUs == 0) {
        return true;
    }
    return enable();
}

bool PulseGenerator::setBps(uint32_t bps) {
    return set(bps, currentOnTimeUs);
}

bool PulseGenerator::setOnTimeUs(uint32_t onTimeUs) {
    return set(currentBps, onTimeUs);
}