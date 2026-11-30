#include "modules/MusicalModule.h"
#include "BLEEngine.h"
#include "capabilities/CapabilityRegistry.h"

static MusicalModule musicalModule;

void setup() {
    Serial.begin(115200);
    if (!musicalModule.registerCapabilities()) {
        return;
    }
    CapabilityRegistry::setActiveModule(musicalModule.getName());
    if (!musicalModule.setup()) {
        return;
    }
    BLEEngine::initBLE("Musical Interrupter");
}

void loop() {
    musicalModule.loop();
}
