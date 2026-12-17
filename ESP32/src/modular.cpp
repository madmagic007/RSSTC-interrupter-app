#include "BLEEngine.h"
#include "capabilities/ButtonCapability.h"
#include "capabilities/CapabilityRegistry.h"
#include "capabilities/EnumCapability.h"
#include "modules/ModuleRegistry.h"
#include "modules/BursterModule.h"
#include "modules/LongPulsesModule.h"
#include "modules/MusicalModule.h"
#include "modules/RegularModule.h"
#include "modules/SingleShotModule.h"

static RegularModule regularModule("Regular");
static MusicalModule musicalModule("Musical");
static LongPulsesModule longPulsesModule("Long pulses");
static BursterModule bursterModule("Burster");
static SingleShotModule singleShotModule("Single Shot");
static volatile bool switchRequested = false;

static EnumCapability selectedModuleCapability("Mode");
static ButtonCapability switchModuleButton(
    "Switch mode", [](const Capability&, void*) {
        switchRequested = true;
    });

void setup() {
    Serial.begin(115200);

    if (!ModuleRegistry::registerModule(regularModule) ||
        !ModuleRegistry::registerModule(musicalModule) ||
        !ModuleRegistry::registerModule(longPulsesModule) ||
        !ModuleRegistry::registerModule(bursterModule) ||
        !ModuleRegistry::registerModule(singleShotModule)) {
        Serial.println("Failed to register modules");
        return;
    }

    if (!selectedModuleCapability.setOptions(ModuleRegistry::names())) {
        Serial.println("Failed to set module selection options");
        return;
    }

    if (!ModuleRegistry::activate("Regular")) {
        Serial.println("Failed to activate the default Regular module");
        return;
    }

    if (!BLEEngine::registerCapability(selectedModuleCapability) ||
        !BLEEngine::registerCapability(switchModuleButton)) {
        Serial.println("Failed to register module selection capabilities");
        return;
    }

    BLEEngine::initBLE("Multi Interrupter");
}

void loop() {
    if (switchRequested) {
        switchRequested = false;
        const auto& names = ModuleRegistry::names();
        if (selectedModuleCapability.value >= names.size() ||
            !ModuleRegistry::activate(
                names[selectedModuleCapability.value])) {
            Serial.println("Failed to activate selected module");
        }
    }

    ModuleRegistry::loop();
    static uint32_t lastHeartbeatMs = 0;
    const uint32_t now = millis();
    if (now - lastHeartbeatMs >= 1000) {
        BLEEngine::sendBLEHeartbeat();
        lastHeartbeatMs = now;
    }
    delay(10);
}
