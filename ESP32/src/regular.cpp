#include "modules/RegularModule.h"
#include "BLEEngine.h"
#include "capabilities/CapabilityRegistry.h"

static RegularModule regularModule;

void setup() {
    if (!regularModule.registerCapabilities()) {
        return;
    }
    CapabilityRegistry::setActiveModule(regularModule.getName());
    if (!regularModule.setup()) {
        return;
    }
    BLEEngine::initBLE("DRSSTC Interrupter");
}

void loop() {
    regularModule.loop();
}
