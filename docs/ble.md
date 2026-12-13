# BLE protocol

`BLEEngine` owns BLE setup, control writes, reports, and telemetry. The Android app discovers the characteristics below after connecting.

## Characteristics

| Purpose | UUID macro |
| --- | --- |
| Service | `INTERRUPTER_SERVICE_UUID` |
| Capability definitions | `CAPABILITY_DEFINITIONS_UUID` |
| Device reports (capability values and heartbeat) | `DEVICE_REPORTS_UUID` |
| Control writes | `CONTROL_WRITE_UUID` |
| Telemetry updates | `TELEMETRY_UPDATES_UUID` |
| Telemetry definitions | `TELEMETRY_DEFINITIONS_UUID` |
| Host requests | `HOST_REQUESTS_UUID` |

The UUID constants are declared in `ESP32/lib/Interrupter/src/BLEEngine.h`.

The host writes `defs` to the host requests characteristic to request definitions. Control updates are JSON objects containing a monotonically increasing numeric `id` and a `values` object. The registry resolves identifiers, validates values, applies callbacks, and rejects writes for unknown or inactive module controls.

## Definition snapshots

Capability definitions and telemetry definitions are sent on their respective characteristics. Each snapshot consists of individual JSON notifications:

1. A `snapshot: begin` marker for the system scope.
2. The system definitions, one JSON object per notification.
3. A system `definitions_complete` marker.
4. A begin marker for the active module scope, with its module name (empty when no module is active).
5. Active-module definitions, one object per notification.
6. A module `definitions_complete` marker.

Definitions include stable `id` and `scope` fields. Module definitions also include `module`. Number capability and telemetry definitions include `decimals` (0-2; omitted by older firmware, interpreted as 0). Numeric values are unsigned scaled integers: the displayed number is the wire value divided by 10 to the power of `decimals`. For example, value `100` with `decimals: 1` is displayed as `10.0`. IDs use `system:<name>` or `module:<module-name>:<name>`. Scope metadata lets the host keep system definitions while replacing module definitions.

The current implementation spaces definition notifications by 100 ms. The MTU is requested as 247 by the ESP32 and Android clients, but the negotiated MTU can be lower. JSON definitions are not fragmented at the application layer, so a definition must fit within the negotiated notification payload.

## Switching and Android staging

When the active module changes, the ESP32 sends new capability and telemetry snapshots. On Android, incoming module definitions are staged temporarily. Once the matching module `definitions_complete` marker arrives, Android removes old module-scoped controls/telemetry and installs the staged definitions. System entries are retained. The app does not cache definitions for unloaded modules.

The completion marker makes replacement atomic from the UI's perspective: it avoids replacing the displayed module with a partial definition set. Capability and telemetry snapshots complete separately because they are sent over separate characteristics.

## Value reports

Capability values and telemetry updates carry the stable entry ID and scope metadata, allowing Android to update the correct active entry. Button controls are momentary: the ESP32 invokes the callback for a nonzero write and resets the button internally without reporting the reset value.
