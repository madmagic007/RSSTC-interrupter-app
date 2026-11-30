#pragma once

#include <Arduino.h>
#include <map>
#include <vector>

#include "Module.h"

class ModuleRegistry {
public:
    static bool registerModule(Module& module);
    static bool unregisterModule(const String& name);

    static bool activate(const String& name);
    static bool activate(Module& module);

    static Module* activeModule();
    static const String& activeModuleName();

    static void loop();

    static const std::vector<String>& names();

private:
    ModuleRegistry() = delete;

    static inline std::map<String, Module*> modules;
    static inline std::vector<String> registrationOrder;
    static inline Module* currentModule = nullptr;
    static inline String currentModuleName;
};
