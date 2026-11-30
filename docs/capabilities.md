# Capabilities and telemetry

Capabilities are remotely writable controls. Telemetry values are read-only reports from firmware. Both are registered with the BLE engine and described to the Android app.

## Capability types

| Type | Class | Definition-specific data | Behavior |
| --- | --- | --- | --- |
| Number | `NumberCapability` | `min`, `max` | Bounded unsigned integer control. Values are clamped to the configured range. |
| Toggle | `ToggleCapability` | — | Boolean on/off value represented internally as `0` or `1`. |
| Button | `ButtonCapability` | — | Momentary action. A nonzero write invokes its callback, then the value resets to zero without sending a reset report. |
| Enum | `EnumCapability` | `options` | Integer index into an ordered list of strings. |

### Number controls

The basic constructor is:

```cpp
NumberCapability pulseWidth("Pulse width", 30, 0, 200);
```

The arguments are name, initial/default value, minimum, maximum, and optionally a callback. The value is unsigned; the default maximum is `INT32_MAX`.

The constructor accepts a `Capability::ChangeCallback` with a `Capability&` and context pointer. Convenience overloads accept callbacks taking the new value as `uint32_t` and returning either `void` or `bool`; the return value of the `bool` form is not used as a validation result.

### Enum controls

```cpp
EnumCapability mode("Mode", 0);
mode.setOptions({"Regular", "Musical"});
```

Options are ordered and the stored value is their zero-based index. `setOptions` fails for an empty list. The initial/current value must be within the options range; setting a list that no longer contains the current index resets it to index zero.

## Defaults and callbacks

Each capability captures its constructor value as `defaultValue`. Module switching resets that module's capabilities to those defaults.

An individual callback can be passed when constructing a capability. The callback type is:

```cpp
using ChangeCallback = void (*)(const Capability& capability, void* context);
```

It runs when a non-momentary capability's value changes. For buttons it runs on a nonzero press; the button then resets internally. A write of zero to a button does nothing.

The registry also provides two global hooks:

```cpp
CapabilityRegistry::setBeforeChangeCallback(beforeChange);
CapabilityRegistry::setChangeCallback(onAnyChange, context);
```

- `BeforeChangeCallback` has signature `bool(Capability&, uint32_t&)`. It is called for incoming BLE updates, before applying the value. Return `false` to reject the update; the callback may modify the candidate by reference. The adjusted value is normalized and validated again.
- The global `ChangeCallback` has the same signature as the individual callback and runs after an accepted, changed, non-button value.
- Individual callbacks are invoked for a changed value whether the value came from an accepted BLE update or from the registry's local `setValue` path. The before-change hook is for incoming BLE updates, not local direct changes.
- A value that is unchanged does not invoke change callbacks.

Number values are normalized to their min/max bounds before validation. Toggle values normalize to zero or one. Enum values must be valid option indices. Invalid values are rejected.

## Registering controls

System controls are available regardless of active module:

```cpp
BLEEngine::registerCapability(systemControl);
```

Module-owned controls are associated with the registering module name:

```cpp
BLEEngine::registerCapability(moduleControl, getName());
```

Registration names must be non-empty, and the stable identifiers are `system:<name>` for system capabilities and `module:<module-name>:<name>` for module capabilities. Names can therefore be reused by different modules.

The registry retains registered module capabilities, but its active view exposes system capabilities and only the active module's capabilities. Writes for inactive modules are rejected.

## Telemetry types

| Type | Class | Value |
| --- | --- | --- |
| Number | `NumberTelemetry` | Unsigned numeric value |
| Boolean | `BooleanTelemetry` | `true` or `false` |
| String | `StringTelemetry` | Text |

Telemetry is registered as system or module-owned in the same way as capabilities:

```cpp
BLEEngine::registerTelemetry(systemTelemetry);
BLEEngine::registerTelemetry(moduleTelemetry, getName());
```

Call `setValue(...)` on telemetry to update its local value, and `BLEEngine::reportTelemetry(...)` when the Android app should receive the update. Module telemetry is reported only while its module is active.

See [BLE protocol](./ble.md) for definition and update payload details.
