#pragma once

#include <BLEUtils.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <freertos/queue.h>

#include "capabilities/CapabilityRegistry.h"
#include "telemetry/Telemetry.h"

#define INTERRUPTER_SERVICE_UUID       "00000000-0000-0000-0000-000000000000"
#define CAPABILITY_DEFINITIONS_UUID    "11111111-1111-1111-1111-111111111111"
#define DEVICE_REPORTS_UUID            "22222222-2222-2222-2222-222222222222"
#define CONTROL_WRITE_UUID             "33333333-3333-3333-3333-333333333333"
#define TELEMETRY_UPDATES_UUID         "44444444-4444-4444-4444-444444444444"
#define TELEMETRY_DEFINITIONS_UUID     "55555555-5555-5555-5555-555555555555"
#define HOST_REQUESTS_UUID             "66666666-6666-6666-6666-666666666666"

class BLEEngine {
    public:
        static void initBLE(const String& name);

        static bool registerCapability(Capability& capability);
        static bool registerCapability(Capability& capability,
                                       const String& moduleName);
        static void reportCapabilityDefinitions();
        static void reportCapability(const Capability& capability);

        static bool registerTelemetry(const Telemetry& telemetry);
        static bool registerTelemetry(const Telemetry& telemetry,
                                      const String& moduleName);
        static void reportTelemetryDefinitions();
        static void reportTelemetry(const Telemetry& value);
        static void reportTelemetrySnapshot();
        static void reportActiveModuleSnapshot();

        static void sendBLEHeartbeat();

    private:
        BLEEngine() = delete;

        static void definitionsRequestTask(void* parameter);
        static void resetControlMessageIds();
        static bool isStaleOrDuplicateControlMessage(uint64_t id);

        static inline bool connected = false;
        static inline bool definitionsRequested = false;
        static inline QueueHandle_t definitionsRequestQueue = nullptr;
        static inline uint64_t lastControlMessageId = 0;
        static inline bool hasControlMessageId = false;

        struct TelemetryRegistration {
            const Telemetry* telemetry;
            String id;
            String module;
        };
        static inline std::map<String, TelemetryRegistration> telemetries;

        static inline BLECharacteristic* capabilityChars = nullptr;
        static inline BLECharacteristic* reportChars = nullptr;
        static inline BLECharacteristic* telemetryDefinitionsChars = nullptr;
        static inline BLECharacteristic* telemetryUpdatesChars = nullptr;

        static void publishCapabilitySnapshot();
        static void publishTelemetrySnapshot();

        friend class ServerCallbacks;
        friend class ValueCallbacks;
        friend class RequestCallbacks;
};
