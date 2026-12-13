#include "CapabilityRegistry.h"
#include "BLEEngine.h"

bool CapabilityRegistry::registerCapability(Capability& capability) {
    return registerCapability(capability, "", true);
}

bool CapabilityRegistry::registerCapability(Capability& capability,
                                            const String& moduleName) {
    return registerCapability(capability, moduleName, false);
}

bool CapabilityRegistry::registerCapability(Capability& capability,
                                            const String& moduleName,
                                            bool system) {
    if (capability.name.isEmpty() ||
        (!system && moduleName.isEmpty()) ||
        !capability.validate(capability.value)) {
        return false;
    }

    const String identifier = system
        ? String("system:") + capability.name
        : String("module:") + moduleName + ":" + capability.name;
    if (capabilities.count(identifier) != 0) {
        return capabilities[identifier].capability == &capability;
    }

    auto registration = capabilities.emplace(identifier, Registration{
        &capability, identifier, system ? String() : moduleName});
    registrationOrder.push_back(&registration.first->second);
    rebuildActiveList();
    return true;
}

Capability* CapabilityRegistry::find(const String& id) {
    auto it = capabilities.find(id);
    if (it != capabilities.end() &&
        !it->second.module.isEmpty() &&
        it->second.module != activeModuleName) {
        return nullptr;
    }
    if (it == capabilities.end()) {
        const String systemId = String("system:") + id;
        it = capabilities.find(systemId);
    }
    if (it == capabilities.end() && !activeModuleName.isEmpty()) {
        it = capabilities.find(
            String("module:") + activeModuleName + ":" + id);
    }
    return it == capabilities.end() ? nullptr : it->second.capability;
}

bool CapabilityRegistry::setValue(Capability& capability, uint32_t value) {
    return isRegistered(capability) && applyValue(capability, value, false, true);
}

bool CapabilityRegistry::isRegistered(const Capability& capability) {
    for (const auto& entry : capabilities) {
        if (entry.second.capability == &capability) {
            return true;
        }
    }
    return false;
}

bool CapabilityRegistry::applyValue(Capability& capability, uint32_t value,
                                    bool runBeforeChange,
                                    bool reportToRemote) {
    const uint32_t requestedValue = value;
    value = capability.normalizeValue(value);
    if (!capability.validate(value)) {
        return false;
    }

    if (capability.isMomentary()) {
        if (value == 0) {
            return true;
        }

        capability.value = value;
        capability.invokeChangeCallback();
        capability.value = 0;
        return true;
    }

    if (runBeforeChange && beforeChangeCallback != nullptr) {
        const bool accepted = beforeChangeCallback(capability, value);
        if (!accepted) {
            return false;
        }

        value = capability.normalizeValue(value);
        if (!capability.validate(value)) {
            return false;
        }
    }

    const uint32_t previousValue = capability.value;
    if (!capability.setValue(value, false)) {
        return false;
    }

    const bool changed = capability.value != previousValue;
    const bool shouldReport = (reportToRemote && changed) ||
                              (!reportToRemote && value != requestedValue);
    if (changed) {
        capability.invokeChangeCallback();
    }

    if (changed && changeCallback != nullptr) {
        changeCallback(capability, changeContext);
    }
    if (shouldReport) {
        BLEEngine::reportCapability(capability);
    }
    return true;
}

void CapabilityRegistry::setBeforeChangeCallback(
    BeforeChangeCallback callback) {
    beforeChangeCallback = callback;
}

void CapabilityRegistry::setChangeCallback(ChangeCallback callback, void* context) {
    changeCallback = callback;
    changeContext = context;
}

const CapabilityRegistry::List& CapabilityRegistry::all() {
    return activeCapabilities;
}

void CapabilityRegistry::setActiveModule(const String& moduleName) {
    activeModuleName = moduleName;
    rebuildActiveList();
}

const String& CapabilityRegistry::activeModule() {
    return activeModuleName;
}

void CapabilityRegistry::resetModule(const String& moduleName) {
    for (const auto& entry : capabilities) {
        const Registration& registration = entry.second;
        if (registration.module == moduleName) {
            Capability* capability = registration.capability;
            const bool changed = capability->value != capability->defaultValue;
            capability->setValue(capability->defaultValue, false);
            if (changed && !capability->isMomentary()) {
                capability->invokeChangeCallback();
            }
        }
    }
}

String CapabilityRegistry::id(const Capability& capability) {
    for (const auto& entry : capabilities) {
        if (entry.second.capability == &capability) {
            return entry.second.id;
        }
    }
    return "";
}

String CapabilityRegistry::scope(const Capability& capability) {
    for (const auto& entry : capabilities) {
        if (entry.second.capability == &capability) {
            return entry.second.module.isEmpty() ? "system" : "module";
        }
    }
    return "";
}

String CapabilityRegistry::module(const Capability& capability) {
    for (const auto& entry : capabilities) {
        if (entry.second.capability == &capability) {
            return entry.second.module;
        }
    }
    return "";
}

String CapabilityRegistry::definitionJson(const Capability& capability) {
    return capability.getDefinitionJson(
        id(capability), scope(capability), module(capability));
}

String CapabilityRegistry::valueJson(const Capability& capability) {
    return capability.getValueJson(
        id(capability), scope(capability), module(capability));
}

void CapabilityRegistry::rebuildActiveList() {
    activeCapabilities.clear();
    for (const Registration* registration : registrationOrder) {
        if (registration->module.isEmpty() ||
            registration->module == activeModuleName) {
            activeCapabilities.push_back(registration->capability);
        }
    }
}

bool CapabilityRegistry::applyIncomingJson(const String& json) {
    JsonDocument document;
    const DeserializationError error = deserializeJson(document, json);

    if (error) {
        Serial.printf("Invalid capability JSON: %s\n", error.c_str());
        return false;
    }

    if (!document.is<JsonObject>()) {
        Serial.println("Invalid capability update: expected a JSON object");
        return false;
    }

    return applyIncomingJson(document.as<JsonObjectConst>());
}

bool CapabilityRegistry::applyIncomingJson(JsonObjectConst updates) {
    bool allUpdatesAccepted = true;
    for (JsonPairConst entry : updates) {
        const String name = entry.key().c_str();
        const JsonVariantConst incomingValue = entry.value();
        uint32_t value;

        if (incomingValue.is<bool>()) {
            value = incomingValue.as<bool>() ? 1u : 0u;
        } else if (incomingValue.is<uint32_t>()) {
            value = incomingValue.as<uint32_t>();
        } else {
            Serial.println("Capability update rejected: invalid value for " + name);
            allUpdatesAccepted = false;
            continue;
        }

        Capability* capability = find(name);
        if (capability == nullptr || !applyValue(*capability, value, true, false)) {
            Serial.println("Capability update rejected: " + name);
            allUpdatesAccepted = false;
        }
    }

    return allUpdatesAccepted;
}
