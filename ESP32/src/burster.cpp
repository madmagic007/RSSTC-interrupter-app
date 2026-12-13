#include "BLEEngine.h"
#include "capabilities/CapabilityRegistry.h"
#include "modules/BursterModule.h"

static BursterModule bursterModule;

void setup() {
    Serial.begin(115200);
    if (!bursterModule.registerCapabilities()) {
        return;
    }
    CapabilityRegistry::setActiveModule(bursterModule.getName());
    if (!bursterModule.setup()) {
        return;
    }
    BLEEngine::initBLE("Burster Interrupter");
}

void loop() {
    bursterModule.loop();
    delay(10);
}
