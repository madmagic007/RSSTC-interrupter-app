#include "modules/Module.h"

Module::Module(const String& moduleName) : name(moduleName) {}

const String& Module::getName() const {
    return name;
}

bool Module::registerCapabilities() {
    return true;
}

bool Module::setup() {
    return true;
}

void Module::loop() {}

bool Module::deactivate() {
    return true;
}
