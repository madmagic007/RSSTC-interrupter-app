#include "ButtonCapability.h"

ButtonCapability::ButtonCapability(const String& name, ChangeCallback callback,
                                   void* context)
    : Capability(name, 0u, callback, context) {}

bool ButtonCapability::validate(uint32_t candidate) const {
    return candidate == 0 || candidate == 1;
}

bool ButtonCapability::isMomentary() const {
    return true;
}

uint32_t ButtonCapability::normalizeValue(uint32_t candidate) const {
    return candidate ? 1u : 0u;
}

CapabilityType ButtonCapability::type() const {
    return CapabilityType::Button;
}