#include "EnumCapability.h"

EnumCapability::EnumCapability(const String& name, uint32_t initialValue,
                               ChangeCallback callback, void* context)
    : Capability(name, initialValue, callback, context) {}

EnumCapability::EnumCapability(const String& name, uint32_t initialValue,
                               const std::vector<String>& enumOptions,
                               ChangeCallback callback, void* context)
    : Capability(name, initialValue, callback, context), values(enumOptions) {}

bool EnumCapability::setOptions(const std::vector<String>& options) {
    if (options.empty()) return false;

    values = options;
    if (value >= values.size()) {
        value = 0;
    }
    return true;
}

bool EnumCapability::validate(uint32_t candidate) const {
    return candidate < values.size();
}

const std::vector<String>* EnumCapability::enumOptions() const {
    return &values;
}

CapabilityType EnumCapability::type() const {
    return CapabilityType::Enum;
}

void EnumCapability::writeParams(JsonDocument& document,
                                 bool includeEnumOptions) const {
    Capability::writeParams(document, includeEnumOptions);

    if (!includeEnumOptions) {
        return;
    }
    JsonArray optionsArray = document["options"].to<JsonArray>();
    for (const String& option : values) {
        optionsArray.add(option);
    }
}
