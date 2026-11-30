#include "modules/ModuleRegistry.h"
#include "BLEEngine.h"
#include "capabilities/CapabilityRegistry.h"

bool ModuleRegistry::registerModule(Module& module) {
    const String& name = module.getName();
    if (name.isEmpty() || modules.count(name) != 0) {
        return false;
    }

    if (!module.registerCapabilities()) {
        return false;
    }

    modules.emplace(name, &module);
    registrationOrder.push_back(name);
    return true;
}

bool ModuleRegistry::unregisterModule(const String& name) {
    const auto module = modules.find(name);
    if (module == modules.end()) {
        return false;
    }

    if (currentModule == module->second) {
        if (!currentModule->deactivate()) {
            return false;
        }
        CapabilityRegistry::resetModule(name);
        currentModule = nullptr;
        currentModuleName = "";
        CapabilityRegistry::setActiveModule("");
        BLEEngine::reportActiveModuleSnapshot();
    }

    modules.erase(module);
    for (auto it = registrationOrder.begin(); it != registrationOrder.end(); ++it) {
        if (*it == name) {
            registrationOrder.erase(it);
            break;
        }
    }
    return true;
}

bool ModuleRegistry::activate(const String& name) {
    const auto module = modules.find(name);
    if (module == modules.end()) {
        return false;
    }

    if (currentModule == module->second) {
        return true;
    }

    if (currentModule != nullptr) {
        if (!currentModule->deactivate()) {
            return false;
        }
        CapabilityRegistry::resetModule(currentModuleName);
    }

    currentModule = module->second;
    currentModuleName = name;
    CapabilityRegistry::setActiveModule(name);
    if (!currentModule->setup()) {
        currentModule->deactivate();
        CapabilityRegistry::resetModule(name);
        currentModule = nullptr;
        currentModuleName = "";
        CapabilityRegistry::setActiveModule("");
        BLEEngine::reportActiveModuleSnapshot();
        return false;
    }

    BLEEngine::reportActiveModuleSnapshot();
    return true;
}

bool ModuleRegistry::activate(Module& module) {
    return activate(module.getName());
}

Module* ModuleRegistry::activeModule() {
    return currentModule;
}

const String& ModuleRegistry::activeModuleName() {
    return currentModuleName;
}

void ModuleRegistry::loop() {
    if (currentModule != nullptr) {
        currentModule->loop();
    }
}

const std::vector<String>& ModuleRegistry::names() {
    return registrationOrder;
}
