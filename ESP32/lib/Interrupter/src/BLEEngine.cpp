#include "BLEEngine.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {

constexpr size_t MAX_DEFINITION_NOTIFICATION_BYTES = 220;

String makeEnumOptionsChunk(const String& id, size_t index, size_t count,
                            const std::vector<String>& options,
                            size_t first, size_t last) {
    JsonDocument document;
    document["enum_options_chunk"] = true;
    document["id"] = id;
    document["chunk_index"] = index;
    document["chunk_count"] = count;
    JsonArray values = document["options"].to<JsonArray>();
    for (size_t optionIndex = first; optionIndex < last; ++optionIndex) {
        values.add(options[optionIndex]);
    }

    String json;
    serializeJson(document, json);
    return json;
}

bool publishCapabilityDefinition(BLECharacteristic* characteristic,
                                const Capability& capability) {
    const String id = CapabilityRegistry::id(capability);
    const String scope = CapabilityRegistry::scope(capability);
    const String module = CapabilityRegistry::module(capability);
    const String definition =
        capability.getDefinitionJson(id, scope, module);
    if (definition.length() <= MAX_DEFINITION_NOTIFICATION_BYTES) {
        characteristic->setValue(definition);
        characteristic->notify();
        return true;
    }

    const std::vector<String>* options = capability.enumOptions();
    if (options == nullptr || options->empty()) {
        Serial.println("Capability definition exceeds BLE notification limit: " + id);
        return false;
    }

    std::vector<std::pair<size_t, size_t>> chunks;
    size_t chunkStart = 0;
    for (size_t optionIndex = 0; optionIndex < options->size(); ++optionIndex) {
        const String candidate = makeEnumOptionsChunk(
            id, UINT32_MAX, UINT32_MAX, *options, chunkStart, optionIndex + 1);
        if (candidate.length() > MAX_DEFINITION_NOTIFICATION_BYTES) {
            if (chunkStart == optionIndex) {
                Serial.println("Enum option exceeds BLE notification limit: " + id);
                return false;
            }
            chunks.emplace_back(chunkStart, optionIndex);
            chunkStart = optionIndex;
            const String singleOption = makeEnumOptionsChunk(
                id, UINT32_MAX, UINT32_MAX, *options, chunkStart, optionIndex + 1);
            if (singleOption.length() > MAX_DEFINITION_NOTIFICATION_BYTES) {
                Serial.println("Enum option exceeds BLE notification limit: " + id);
                return false;
            }
        }
    }
    chunks.emplace_back(chunkStart, options->size());

    JsonDocument metadata;
    if (deserializeJson(metadata, capability.getDefinitionJson(
            id, scope, module, false))) {
        Serial.println("Failed to build chunked enum definition: " + id);
        return false;
    }
    metadata["options_chunked"] = true;
    metadata["option_count"] = options->size();
    metadata["chunk_count"] = chunks.size();
    String metadataJson;
    serializeJson(metadata, metadataJson);
    if (metadataJson.length() > MAX_DEFINITION_NOTIFICATION_BYTES) {
        Serial.println("Enum definition metadata exceeds BLE notification limit: " + id);
        return false;
    }

    characteristic->setValue(metadataJson);
    characteristic->notify();
    delay(100);
    for (size_t chunkIndex = 0; chunkIndex < chunks.size(); ++chunkIndex) {
        const String chunk = makeEnumOptionsChunk(
            id, chunkIndex, chunks.size(), *options,
            chunks[chunkIndex].first, chunks[chunkIndex].second);
        if (chunk.length() > MAX_DEFINITION_NOTIFICATION_BYTES) {
            Serial.println("Chunked enum definition exceeds BLE notification limit: " + id);
            return false;
        }
        characteristic->setValue(chunk);
        characteristic->notify();
        delay(100);
    }
    return true;
}

}  // namespace

void BLEEngine::resetControlMessageIds() {
    lastControlMessageId = 0;
    hasControlMessageId = false;
}

bool BLEEngine::isStaleOrDuplicateControlMessage(uint64_t id) {
    if (hasControlMessageId && id <= lastControlMessageId) {
        return true;
    }

    lastControlMessageId = id;
    hasControlMessageId = true;
    return false;
}

void BLEEngine::definitionsRequestTask(void*) {
    uint8_t request;
    if (xQueueReceive(definitionsRequestQueue, &request, 0) == pdTRUE &&
        request == 1) {
        if (!BLEEngine::publishCapabilitySnapshot()) {
            Serial.println("Capability snapshot could not be fully sent");
        }
        BLEEngine::publishTelemetrySnapshot();
    }

    vTaskDelete(nullptr);
}

bool BLEEngine::registerCapability(Capability& capability) {
    return CapabilityRegistry::registerCapability(capability);
}

bool BLEEngine::registerCapability(Capability& capability,
                                   const String& moduleName) {
    return CapabilityRegistry::registerCapability(capability, moduleName);
}

void BLEEngine::reportCapabilityDefinitions() {
    if (!publishCapabilitySnapshot()) {
        Serial.println("Capability snapshot could not be fully sent");
    }
}

bool BLEEngine::publishCapabilitySnapshot() {
    if (!connected || capabilityChars == nullptr) {
        return false;
    }

    bool definitionsSent = true;
    capabilityChars->setValue("{\"snapshot\":\"begin\",\"scope\":\"system\"}");
    capabilityChars->notify();
    for (const Capability* entry : CapabilityRegistry::all()) {
        const Capability& capability = *entry;
        if (CapabilityRegistry::scope(capability) != "system") continue;

        definitionsSent =
            publishCapabilityDefinition(capabilityChars, capability) &&
            definitionsSent;
        delay(100);
    }
    if (definitionsSent) {
        capabilityChars->setValue(
            "{\"definitions_complete\":true,\"scope\":\"system\"}");
        capabilityChars->notify();
    }

    const String activeModule = CapabilityRegistry::activeModule();
    JsonDocument marker;
    marker["snapshot"] = "begin";
    marker["scope"] = "module";
    marker["module"] = activeModule;
    String markerJson;
    serializeJson(marker, markerJson);
    capabilityChars->setValue(markerJson);
    capabilityChars->notify();

    for (const Capability* entry : CapabilityRegistry::all()) {
        const Capability& capability = *entry;
        if (CapabilityRegistry::scope(capability) != "module") continue;

        definitionsSent =
            publishCapabilityDefinition(capabilityChars, capability) &&
            definitionsSent;
        delay(100);
    }

    if (definitionsSent) {
        marker.clear();
        marker["definitions_complete"] = true;
        marker["scope"] = "module";
        marker["module"] = activeModule;
        markerJson = "";
        serializeJson(marker, markerJson);
        capabilityChars->setValue(markerJson);
        capabilityChars->notify();
    }
    return definitionsSent;
}

void BLEEngine::reportCapability(const Capability& capability) {
    if (!connected || reportChars == nullptr) {
        return;
    }

    reportChars->setValue(CapabilityRegistry::valueJson(capability));
    reportChars->notify();
}

bool BLEEngine::registerTelemetry(const Telemetry& telemetry) {
    if (telemetry.name.isEmpty()) {
        return false;
    }

    const String id = String("system:") + telemetry.name;
    if (telemetries.count(id) != 0) {
        return telemetries[id].telemetry == &telemetry;
    }
    telemetries[id] = TelemetryRegistration{&telemetry, id, ""};
    return true;
}

bool BLEEngine::registerTelemetry(const Telemetry& telemetry,
                                  const String& moduleName) {
    if (telemetry.name.isEmpty()) {
        return false;
    }

    if (moduleName.isEmpty()) {
        return false;
    }
    const String id = String("module:") + moduleName + ":" + telemetry.name;
    if (telemetries.count(id) != 0) {
        return telemetries[id].telemetry == &telemetry;
    }
    telemetries[id] = TelemetryRegistration{&telemetry, id, moduleName};
    return true;
}

void BLEEngine::reportTelemetryDefinitions() {
    publishTelemetrySnapshot();
}

void BLEEngine::publishTelemetrySnapshot() {
    if (!connected || telemetryDefinitionsChars == nullptr) {
        return;
    }

    telemetryDefinitionsChars->setValue(
        "{\"snapshot\":\"begin\",\"scope\":\"system\"}");
    telemetryDefinitionsChars->notify();
    for (const auto& entry : telemetries) {
        const TelemetryRegistration& registration = entry.second;
        if (!registration.module.isEmpty()) continue;

        telemetryDefinitionsChars->setValue(registration.telemetry->toJson(
            registration.id, "system", ""));
        telemetryDefinitionsChars->notify();
        delay(100);
    }
    telemetryDefinitionsChars->setValue(
        "{\"definitions_complete\":true,\"scope\":\"system\"}");
    telemetryDefinitionsChars->notify();

    const String activeModule = CapabilityRegistry::activeModule();
    JsonDocument marker;
    marker["snapshot"] = "begin";
    marker["scope"] = "module";
    marker["module"] = activeModule;
    String markerJson;
    serializeJson(marker, markerJson);
    telemetryDefinitionsChars->setValue(markerJson);
    telemetryDefinitionsChars->notify();

    for (const auto& entry : telemetries) {
        const TelemetryRegistration& registration = entry.second;
        if (registration.module != activeModule) continue;

        telemetryDefinitionsChars->setValue(registration.telemetry->toJson(
            registration.id, "module", registration.module));
        telemetryDefinitionsChars->notify();
        delay(100);
    }

    marker.clear();
    marker["definitions_complete"] = true;
    marker["scope"] = "module";
    marker["module"] = activeModule;
    markerJson = "";
    serializeJson(marker, markerJson);
    telemetryDefinitionsChars->setValue(markerJson);
    telemetryDefinitionsChars->notify();
}

void BLEEngine::reportTelemetry(const Telemetry& telementry) {
    if (!connected || telemetryUpdatesChars == nullptr) {
        return;
    }

    for (const auto& entry : telemetries) {
        const TelemetryRegistration& registration = entry.second;
        if (registration.telemetry != &telementry) continue;
        if (!registration.module.isEmpty() &&
            registration.module != CapabilityRegistry::activeModule()) {
            return;
        }
        telemetryUpdatesChars->setValue(telementry.toJson(
            registration.id,
            registration.module.isEmpty() ? "system" : "module",
            registration.module));
        telemetryUpdatesChars->notify();
        return;
    }
}

void BLEEngine::reportTelemetrySnapshot() {
    if (!connected || telemetryUpdatesChars == nullptr) {
        return;
    }

    for (const auto& entry : telemetries) {
        const TelemetryRegistration& registration = entry.second;
        if (registration.module.isEmpty() ||
            registration.module == CapabilityRegistry::activeModule()) {
            reportTelemetry(*registration.telemetry);
        }
        delay(20);
    }
}

void BLEEngine::reportActiveModuleSnapshot() {
    publishCapabilitySnapshot();
    publishTelemetrySnapshot();
}

void BLEEngine::sendBLEHeartbeat() {
    if (!connected || reportChars == nullptr) {
        return;
    }

    reportChars->setValue("hb");
    reportChars->notify();
}

class ServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer*) override {
        BLEDevice::getAdvertising()->stop();
        BLEEngine::connected = true;
        BLEEngine::definitionsRequested = false;
        BLEEngine::resetControlMessageIds();
        xQueueReset(BLEEngine::definitionsRequestQueue);
        Serial.println("Phone connected");
    }

    void onDisconnect(BLEServer*) override {
        BLEEngine::connected = false;
        xQueueReset(BLEEngine::definitionsRequestQueue);
        BLEDevice::getAdvertising()->start();
        Serial.println("Phone disconnected");
    }
};

class ValueCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic* characteristic) override {
        const String data = characteristic->getValue();
        JsonDocument document;
        const DeserializationError error = deserializeJson(document, data);
        if (error || !document.is<JsonObject>()) {
            Serial.println("Control message rejected: expected JSON object");
            return;
        }

        JsonObjectConst message = document.as<JsonObjectConst>();
        const JsonVariantConst idValue = message["id"];
        const JsonVariantConst values = message["values"];
        if (!idValue.is<uint64_t>() || !values.is<JsonObjectConst>()) {
            Serial.println("Control message rejected: expected numeric id and values object");
            return;
        }

        if (BLEEngine::isStaleOrDuplicateControlMessage(idValue.as<uint64_t>())) {
            return;
        }

        CapabilityRegistry::applyIncomingJson(values.as<JsonObjectConst>());
    }
};

class RequestCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic* characteristic) override {
        const String request = characteristic->getValue();

        if (request == "defs") {
            if (BLEEngine::definitionsRequested) {
                return;
            }

            BLEEngine::definitionsRequested = true;
            const uint8_t queuedRequest = 1;
            if (xQueueSend(BLEEngine::definitionsRequestQueue, &queuedRequest, 0) != pdTRUE) {
                BLEEngine::definitionsRequested = false;
                Serial.println("Failed to queue BLE definitions request");
                return;
            }

            if (xTaskCreate(BLEEngine::definitionsRequestTask, "ble_defs", 4096, nullptr, 1, nullptr) != pdPASS) {
                xQueueReset(BLEEngine::definitionsRequestQueue);
                BLEEngine::definitionsRequested = false;
                Serial.println("Failed to create BLE definitions task");
            }
        } else {
            Serial.println("Unknown BLE request: " + request);
        }
    }
};

void BLEEngine::initBLE(const String& name) {
    definitionsRequestQueue = xQueueCreate(1, sizeof(uint8_t));
    if (definitionsRequestQueue == nullptr) {
        Serial.println("Failed to create BLE definitions request queue");
        return;
    }

    BLEDevice::init(name);
    BLEDevice::setMTU(247);

    BLEServer* server = BLEDevice::createServer();
    server->setCallbacks(new ServerCallbacks());

    BLEService* service = server->createService(INTERRUPTER_SERVICE_UUID);
    capabilityChars = service->createCharacteristic(
        CAPABILITY_DEFINITIONS_UUID,
        BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
    reportChars = service->createCharacteristic(
        DEVICE_REPORTS_UUID,
        BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
    telemetryDefinitionsChars = service->createCharacteristic(
        TELEMETRY_DEFINITIONS_UUID,
        BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
    telemetryUpdatesChars = service->createCharacteristic(
        TELEMETRY_UPDATES_UUID,
        BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);

    BLECharacteristic* valueChars = service->createCharacteristic(
        CONTROL_WRITE_UUID,
        BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    valueChars->setCallbacks(new ValueCallbacks());

    BLECharacteristic* requestChars = service->createCharacteristic(
        HOST_REQUESTS_UUID, BLECharacteristic::PROPERTY_WRITE);
    requestChars->setCallbacks(new RequestCallbacks());

    service->start();

    BLEAdvertising* advertising = BLEDevice::getAdvertising();
    advertising->addServiceUUID(INTERRUPTER_SERVICE_UUID);
    advertising->setScanResponse(true);
    advertising->setMinPreferred(0x06);
    advertising->setMaxPreferred(0x12);
    advertising->start();
}
