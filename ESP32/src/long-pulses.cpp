#include "BLEEngine.h"
#include "capabilities/CapabilityRegistry.h"
#include "modules/LongPulsesModule.h"

static LongPulsesModule longPulsesModule;

void setup() {
    Serial.begin(115200);
    if (!longPulsesModule.registerCapabilities()) {
        return;
    }
    CapabilityRegistry::setActiveModule(longPulsesModule.getName());
    if (!longPulsesModule.setup()) {
        return;
    }
    BLEEngine::initBLE("Long Pulses Interrupter");
}

void loop() {
    longPulsesModule.loop();
    delay(10);
}
