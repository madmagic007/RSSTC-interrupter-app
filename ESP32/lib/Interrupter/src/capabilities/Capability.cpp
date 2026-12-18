#include "Capability.h"

#include <utility>

Capability::Capability(const String& capabilityName, uint32_t initialValue,
                       ChangeCallback callback, void* context)
    : name(capabilityName), value(initialValue), defaultValue(initialValue),
      changeCallback(callback),
      changeContext(context) {}

uint32_t Capability::normalizeValue(uint32_t candidate) const {
    return candidate;
}

bool Capability::isMomentary() const {
    return false;
}

void Capability::setMemberChangeCallback(
    std::function<void(const Capability&)> callback) {
    memberChangeCallback = std::move(callback);
}

bool Capability::setValue(uint32_t candidate) {
    return setValue(candidate, true);
}

bool Capability::setValue(uint32_t candidate, bool invokeCallback) {
    candidate = normalizeValue(candidate);
    if (!validate(candidate)) {
        return false;
    }

    const uint32_t previousValue = value;
    value = candidate;
    if (invokeCallback && value != previousValue) {
        invokeChangeCallback();
    }

    return true;
}

void Capability::invokeChangeCallback() const {
    if (memberChangeCallback) {
        memberChangeCallback(*this);
    }

    if (changeCallback != nullptr) {
        changeCallback(*this, changeContext);
    }
}

const std::vector<String>* Capability::enumOptions() const {
    return nullptr;
}

void Capability::writeParams(JsonDocument& document,
                             bool) const {
    document["name"] = name;
    document["type"] = static_cast<uint8_t>(type());
    document["value"] = value;
}

String Capability::getDefinitionJson() const {
    JsonDocument document;
    writeParams(document);

    String json;
    serializeJson(document, json);

    return json;
}

String Capability::getValueJson() const {
    JsonDocument document;
    document["name"] = name;
    document["value"] = value;

    String json;
    serializeJson(document, json);

    return json;
}

String Capability::getDefinitionJson(const String& id, const String& scope,
                                     const String& module,
                                     bool includeEnumOptions) const {
    JsonDocument document;
    writeParams(document, includeEnumOptions);
    document["id"] = id;
    document["scope"] = scope;
    if (!module.isEmpty()) {
        document["module"] = module;
    }

    String json;
    serializeJson(document, json);
    return json;
}

String Capability::getValueJson(const String& id, const String& scope,
                                const String& module) const {
    JsonDocument document;
    document["id"] = id;
    document["name"] = name;
    document["value"] = value;
    document["scope"] = scope;
    if (!module.isEmpty()) {
        document["module"] = module;
    }

    String json;
    serializeJson(document, json);
    return json;
}
