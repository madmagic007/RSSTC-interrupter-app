# Project documentation

Detailed guides for the ESP32 BLE Interrupter library and Android application.

## Guides

- [Capabilities and telemetry](./capabilities.md) — available control and telemetry types, defaults, validation, callbacks, and registration.
- [Firmware modules](./modules.md) — writing, registering, activating, and deactivating modules; includes the bundled modular firmware.
- [BLE protocol](./ble.md) — characteristics, definition snapshots, module scopes, and Android-side replacement behavior.
- [Hardware and examples](./hardware.md) — pulse generation, interrupts, and musical playback.

## Project layout

- `ESP32/lib/Interrupter/` — reusable firmware library.
- `ESP32/src/` — PlatformIO firmware entry points and module implementations.
- `ESP32/data/` — LittleFS musical track files.
- `android/` — Android BLE controller application.

Build firmware from `ESP32/` with PlatformIO, for example `pio run -e regular`. Available environments are `regular`, `mains-ramped`, `musical`, `modular`, and `test`.
