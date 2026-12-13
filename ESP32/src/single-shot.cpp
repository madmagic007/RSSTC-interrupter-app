#include "BLEEngine.h"
#include "capabilities/CapabilityRegistry.h"
#include "modules/SingleShotModule.h"

static SingleShotModule singleShotModule;

void setup() {
    Serial.begin(115200);
    if (!singleShotModule.registerCapabilities()) {
        return;
    }
    CapabilityRegistry::setActiveModule(singleShotModule.getName());
    if (!singleShotModule.setup()) {
        return;
    }
    BLEEngine::initBLE("Single Shot Interrupter");
}

void loop() {
    singleShotModule.loop();
    delay(10);
}
