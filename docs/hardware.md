# Hardware and examples

## PlatformIO environments

Builds are defined in `ESP32/platformio.ini`:

| Environment | Purpose |
| --- | --- |
| `regular` | Regular configurable pulse train using MCPWM. |
| `mains-ramped` | Zero-cross-triggered pulses for mains-ramped QCW coils. |
| `musical` | Playback of stored tone sequences. |
| `modular` | One firmware image containing selectable Regular and Musical modules. |
| `test` | Test entry point. |

Run `pio run -e <environment>` from `ESP32/`.

## Pulse generation

For regular pulse trains, use `PulseGenerator`. It uses ESP32 MCPWM hardware to generate pulse edges, avoiding CPU work for each edge. Optional pulse start/end callbacks can observe MCPWM pulse boundaries; they execute in interrupt context.

`PulseGenerator::begin(...)` configures the output and rate/width limits. `enable()`, `disable()`, and `end()` control its lifecycle. The `regular` example exposes pulse width and BPS controls; changing them updates the hardware generator through capability callbacks.

## Interrupts and timers

`Interrupter` provides GPIO interrupt registration and a hardware timer for timing-sensitive work. Interrupt callbacks execute in interrupt context, so their execution should be short and safe for that context. CPU interrupt timing includes software and interrupt latency.

Use the hardware pulse generator for pulse edges where consistent timing is required; use software interrupts/timers for synchronization and event handling.

## Musical playback

`TrackStore` mounts LittleFS, enumerates `.tsq` files, and loads a selected sequence into memory only when playback is requested. Upload a LittleFS filesystem image containing track files before using the musical example.

The `musical` example provides:

- `Track` — selects a track; selection does not itself load or play the track.
- `Play`, `Pause / Resume`, and `Stop` — playback actions.
- `On time` and `Dead time` — pulse timing settings.
- `Track loaded` and `Playing` — telemetry. Together they distinguish unloaded/idle, paused, and playing states.

Stopping playback unloads the sequence. `TonePlayer` drives playback with ESP32 timers and MCPWM; its `begin()` and `end()` methods acquire and release hardware resources to support module switching.
