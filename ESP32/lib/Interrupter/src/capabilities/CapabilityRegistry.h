#pragma once

#include <map>
#include <vector>

#include "Capability.h"
#include "NumberCapability.h"
#include "ButtonCapability.h"
#include "ToggleCapability.h"
#include "EnumCapability.h"


class CapabilityRegistry {
public:
    using ChangeCallback = Capability::ChangeCallback;
    using BeforeChangeCallback = bool (*)(Capability& capability,
                                          uint32_t& candidate);
    using Map = std::map<String, Capability*>;
    using List = std::vector<Capability*>;

    static bool registerCapability(Capability& capability);
    static bool registerCapability(Capability& capability,
                                   const String& moduleName);
    static bool setValue(Capability& capability, uint32_t value);
    static void setActiveModule(const String& moduleName);
    static const String& activeModule();
    static void resetModule(const String& moduleName);

    static void setBeforeChangeCallback(BeforeChangeCallback callback);
    static void setChangeCallback(ChangeCallback callback, void* context = nullptr);
    static const List& all();
    static String id(const Capability& capability);
    static String scope(const Capability& capability);
    static String module(const Capability& capability);
    static String definitionJson(const Capability& capability);
    static String valueJson(const Capability& capability);
    static bool applyIncomingJson(const String& json);
    static bool applyIncomingJson(JsonObjectConst updates);

private:
    CapabilityRegistry() = delete;

    struct Registration {
        Capability* capability;
        String id;
        String module;
    };

    static Capability* find(const String& id);
    static bool isRegistered(const Capability& capability);
    static bool registerCapability(Capability& capability,
                                   const String& moduleName, bool system);
    static void rebuildActiveList();
    static bool applyValue(Capability& capability, uint32_t value,
                           bool runBeforeChange, bool reportToRemote);

    static inline std::map<String, Registration> capabilities;
    static inline std::vector<const Registration*> registrationOrder;
    static inline List activeCapabilities;
    static inline String activeModuleName;
    static inline BeforeChangeCallback beforeChangeCallback = nullptr;
    static inline ChangeCallback changeCallback = nullptr;
    static inline void* changeContext = nullptr;
};
