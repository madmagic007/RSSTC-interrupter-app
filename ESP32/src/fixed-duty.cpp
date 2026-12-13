#include "BLEEngine.h"
#include "capabilities/CapabilityRegistry.h"
#include "modules/FixedDutyModule.h"

static FixedDutyModule fixedDutyModule;

void setup() {
    Serial.begin(115200);
    if (!fixedDutyModule.registerCapabilities()) {
        return;
    }
    CapabilityRegistry::setActiveModule(fixedDutyModule.getName());
    if (!fixedDutyModule.setup()) {
        return;
    }
    BLEEngine::initBLE("Fixed Duty Interrupter");
}

void loop() {
    fixedDutyModule.loop();
    delay(10);
}
