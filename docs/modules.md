# Firmware modules

A `Module` represents one operating mode in a firmware application. It has Arduino-like `setup()` and `loop()` methods, a registration name, and a `deactivate()` cleanup hook.

## Implement a module

```cpp
#include <modules/Module.h>

class ExampleModule : public Module {
public:
    ExampleModule() : Module("Example") {}

    bool registerCapabilities() override {
        return true;
    }

    bool setup() override {
        // Initialize this mode's hardware.
        return true;
    }

    void loop() override {
        // Runs while this module is active.
    }

    bool deactivate() override {
        // Stop timers and release resources. Return false on cleanup failure.
        return true;
    }
};
```

`registerCapabilities()` defaults to success and can be overridden to register controls and telemetry. It runs once when `registerModule()` is called. Module objects and their controls should have static or otherwise long-lived storage; the registry retains references to them.

## Register and run

```cpp
#include <modules/ModuleRegistry.h>

static ExampleModule example;

void setup() {
    if (!ModuleRegistry::registerModule(example)) {
        Serial.println("Module registration failed");
        return;
    }
    if (!ModuleRegistry::activate("Example")) {
        Serial.println("Module activation failed");
    }
}

void loop() {
    ModuleRegistry::loop();
}
```

Module names must be unique and non-empty. Registration fails if capability registration fails. `ModuleRegistry::names()` returns registered names in registration order. `activeModule()` and `activeModuleName()` identify the currently active mode.

## Lifecycle and failure behavior

- Activating the already active module is a no-op.
- When changing modes, the current module's `deactivate()` runs first. If it returns `false`, the switch is stopped and the current module remains active.
- After successful cleanup, the old module's capabilities are reset to their constructor defaults.
- The selected module becomes active and its `setup()` runs. If setup fails, its cleanup hook is called, its capabilities are reset, and the registry has no active module.
- Only the active module's `loop()` runs.
- `unregisterModule(name)` removes the module from the module registry. If it is active, it must first deactivate successfully.

Modules should stop active timers, interrupt sources, outputs, and playback before releasing resources. A failed cleanup should return `false`, rather than allowing a second module to start on potentially busy hardware.

## Controls and telemetry ownership

Register a module's controls and telemetry with its module name, typically `getName()`. Their BLE definitions are scoped to that module. System-scoped controls and telemetry are registered without a module name and persist across module changes.

When a module is deactivated, its capabilities reset to their captured defaults and invoke the individual callback if a non-momentary value changed. This lets callbacks restore local/hardware settings. Buttons are momentary and are not called during reset.

The Android app receives a fresh definition snapshot after switching. It retains system entries and replaces the previously displayed module entries; it does not cache definitions for inactive modules. See [BLE protocol](./ble.md).

## Bundled modules and build environments

`RegularModule`, `MusicalModule`, `FixedDutyModule`, `BursterModule`, and `SingleShotModule` are implemented under `ESP32/src/modules/`. Their names can be supplied when constructing them (for example, `RegularModule regularModule("Regular")` in `modular.cpp`); standalone builds omit the argument and use the default names. The `regular`, `musical`, `fixed-duty`, `burster`, and `single-shot` environments use these same implementations through standalone Arduino entry points, so they can be built independently without a module manager.

The `modular` environment registers all five modules, activates `Regular` at boot, and offers system-scoped `Mode` and `Switch mode` controls. The app receives the active module's controls when it requests definitions; choose another mode and press the switch button to change modes.

- `Fixed Duty` provides `BPS` (16-200) and `Duty (%)` (0.0-10.0%, with one decimal place). Zero duty produces a 0 us pulse and leaves the output low. A safety override enforces a 1000 us maximum pulse width: unsafe duty increases are rejected and the last safe value is reported back; lowering BPS automatically reduces duty when needed to remain within the limit. The module uses the MCPWM-based `PulseGenerator`.
- `Regular` reports calculated actual duty (`Pulse width × BPS`) as `Actual duty (%)`, with one decimal place. This is derived from the configured pulse width and rate.
- `Burster` provides burst duration (0-1,000 us), bursts per second (0-200), and pulses per burst (2-10). Each burst starts with an ON slot and alternates OFF gaps, ending ON. Pulse ON time is capped at 50 us and has a 10 us minimum; the remaining burst duration is distributed across OFF gaps, each at least 50 us. For active output, the chosen duration and pulse count must leave room for a valid ON time and the minimum OFF gaps. A zero duration or burst rate disables output. Unsafe capability updates are rejected and the last accepted value is reported back. At the maximum pulse count and burst rate, the 50 us ON-time cap limits average duty to 10%.
- `Burster` reports calculated telemetry for pulse ON time (us), average actual pulses per second (`pulses per burst × bursts per second`), and actual duty. It also reports the equivalent continuous pulse rate at the in-burst cadence and the duty that rate would produce. Duty values display as percentages with one decimal place (for example `10.0%`). These are calculated values, not pulse counts measured from the output.
- `Single Shot` provides a `Pulse width (us)` slider from 0 to 1,000 and a `Fire` button. Each press starts one MCPWM-timed pulse; zero width does nothing. The timer stops itself at the end of the pulse.

All selectable modules include shared UVLO trip-count and average OCP trips-per-pulse telemetry. The average is calculated over the most recent ten output pulses and displayed to one decimal place. Regular additionally reports the total OCP trip count; Fixed Duty, Burster, and Musical omit that total. The shared `OcpUvloTelemetry` helper owns the common GPIO interrupts, pulse-window accounting, and reporting.

Build from the `ESP32/` directory:

```sh
pio run -e regular
pio run -e musical
pio run -e fixed-duty
pio run -e burster
pio run -e single-shot
pio run -e modular
```
