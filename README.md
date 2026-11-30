# ESP32 BLE Interrupter

This project is a library and set of examples for building your own 
ESP32 wireless interrupter with (optional) BLE remote controllability.

The examples are selected with PlatformIO environments:

- `regular`      — Your classic configurable pulse train using MCPWM.
- `mains-ramped` — zero-cross-triggered pulses for mains ramped QCW coils.
- `musical`      — Musical playback from pre-computed stored tone sequences.

Build an example with `pio run -e regular` (replace `regular` with another
environment). To add a module, create a source file in `src/` and an
environment in `platformio.ini` whose `build_src_filter` selects it.

## BLE and capabilities

`BLEEngine` provides and handles all the underlying BLE connectivity and
comunications layer. A capability is a control variable That gets exposed
to the remote over BLE.
Four control and 3 read-only type and are currently available:

| Type | Class | Description |
| --- | --- | --- |
| Number | `NumberCapability` | A bounded numeric setting. |
| Toggle | `ToggleCapability` | An on/off setting. |
| Button | `ButtonCapability` | A momentary action. |
| Enum | `EnumCapability` | A choice from a set of options. |
| Numeric telemetry | `NumberTelemetry` | A numeric value reported by the ESP32. |
| Boolean telemetry | `BooleanTelemetry` | A true/false value reported by the ESP32. |
| String telemetry | `StringTelemetry` | A text value reported by the ESP32. |

Callbacks are available for individual changes, global changes, and
pre-change safety checks. 
//TODO detailed wiki 

## Firmware modules

The library also provides a small module system for firmware applications that
want to switch between independent operating modes. A module resembles an
Arduino sketch and owns its own `setup()` and `loop()` methods:

```cpp
#include <modules/ModuleRegistry.h>

class RegularModule : public Module {
public:
    RegularModule() : Module("Regular") {}

    bool registerCapabilities() override {
        return true;
    }

    bool setup() override {
        // Initialize this mode's hardware.
        return true;
    }

    void loop() override {
        // Run this mode while it is active.
    }
};

static RegularModule regularModule;

void setup() {
    ModuleRegistry::registerModule(regularModule);
    ModuleRegistry::activate("Regular");
}

void loop() {
    ModuleRegistry::loop();
}
```

Registration names must be unique and non-empty. Activating a module calls its
`setup()`, and switching modules calls the current module's `deactivate()` hook
before setting up the next one. Return `false` from `deactivate()` to prevent a
switch when cleanup fails. Only the active module's `loop()` is called.
Switching back to the active module is a no-op.

Use `ModuleRegistry::names()` to inspect registered names and
`ModuleRegistry::activeModuleName()` or `activeModule()` for the current mode.
This module basis intentionally does not add BLE capabilities or mode controls.

Modules register their controls once in `registerCapabilities()`, assigning
each capability and telemetry item to the module. The active capability view
contains system controls plus only the active module's controls. The registry
keeps module objects and their captured capability defaults; switching away
resets those values, and switching back initializes the hardware from defaults.

The `regular` and `musical` PlatformIO environments use the same implementations
as `RegularModule` and `MusicalModule` under `ESP32/src/modules/`, through their
thin Arduino entry-point files. They can still be built independently with
`pio run -e regular` or `pio run -e musical`. Their module deactivation hooks
stop and release mode-specific hardware resources before another module starts.
The standalone wrappers initialize BLE after setting up their module. The
shared modular entry point initializes BLE once.

Build the combined entry point with `pio run -e modular`. It registers
`Regular` and `Musical`, exposes a system-scoped `Mode` enum and `Switch mode`
button, and performs a switch when the button is pressed. No mode is activated
at boot; select one and press the button to activate it.

Capability and telemetry definitions include a stable `id` and `scope`
(`system` or `module`); module definitions also identify their module. Snapshot
begin/complete markers let Android stage the new module definitions and replace
the previous module's controls and telemetry while preserving system controls.
BLE writes use the stable IDs, so module-local names may be reused safely.

## Generating pulses

`Interrupter` provides GPIO interrupt registration and a hardware timer. Use
these when pulses must be synchronized to an external event, as in
`mains-ramped`. The callbacks run on the CPU in interrupt context, so their
timing includes software and interrupt latency.

For a regular pulse train, prefer `PulseGenerator`. It uses the ESP32 MCPWM
peripheral to generate pulse edges in hardware, without CPU work for each
edge, resulting in near perfect timing and near 0 jitter. CPU callbacks can
observe MCPWM pulse boundaries when needed, but do not generate the waveform.

## Music playback

`TrackStore` mounts LittleFS, lists `.tsq` files, and loads a sequence into
memory only when playback is requested. The `musical` example exposes a track
enum and Play, Pause / Resume, and Stop buttons over BLE. Changing the enum
selects a track without loading or starting it; Stop resets the player and
unloads the sequence. `On time` and `Dead time` tune pulse timing. The
`Track loaded` and `Playing` telemetry values are booleans; together they
distinguish idle, paused, and playing states. `TonePlayer` drives playback with
ESP32 timers and MCPWM. Upload a LittleFS filesystem image containing the
track files to use playback.
