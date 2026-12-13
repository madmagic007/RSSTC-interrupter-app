#include "MusicalModule.h"

#include <TrackStore.h>
#include "BLEEngine.h"
#include "telemetry/OcpUvloTelemetry.h"
#include "TonePlayer.h"
#include "capabilities/ButtonCapability.h"
#include "capabilities/CapabilityRegistry.h"
#include "capabilities/EnumCapability.h"
#include "capabilities/NumberCapability.h"
#include "telemetry/BooleanTelemetry.h"
#include "telemetry/StringTelemetry.h"

#include <vector>

static constexpr uint8_t OUTPUT_PIN = 14;

static TonePlayer tonePlayer(OUTPUT_PIN);
static OcpUvloTelemetry ocpUvloTelemetry;

static TrackStore trackStore;
static std::vector<String> trackNames;
static volatile bool trackLoaded = false;
static String loadedTrackName;
static bool trackStoreInitialized = false;
static bool capabilitiesRegistered = false;

static void onPlay(const Capability& capability, void* context);
static void onPauseResume(const Capability& capability, void* context);
static void onStop(const Capability& capability, void* context);

static EnumCapability selectedTrackCapability("Track");
static NumberCapability onTimeCapability("On time", 100, 10, 100, &TonePlayer::setOnTimeUs);
static NumberCapability deadTimeCapability("Dead time", 300, 5, 500, &TonePlayer::setDeadTimeUs);
static StringTelemetry trackLoadedTelemetry("Track loaded");
static BooleanTelemetry playbackTelemetry("Playing");
static ButtonCapability playButton("Play", onPlay);
static ButtonCapability pauseResumeButton("Pause / Resume", onPauseResume);
static ButtonCapability stopButton("Stop", onStop);

static void updatePlaybackTelemetry() {
    const String loadedTrack = trackLoaded ? loadedTrackName : "";
    const bool playing =
        TonePlayer::isSequenceActive() && !TonePlayer::isSequencePaused();

    if (trackLoadedTelemetry.value != loadedTrack) {
        trackLoadedTelemetry.setValue(loadedTrack);
        BLEEngine::reportTelemetry(trackLoadedTelemetry);
    }
    if (playbackTelemetry.value != playing) {
        playbackTelemetry.setValue(playing);
        BLEEngine::reportTelemetry(playbackTelemetry);
    }
}

static void onPlay(const Capability& capability, void*) {
    if (capability.value == 0) return;

    TonePlayer::stopPlayingSequence();
    trackStore.unload();
    trackLoaded = false;
    updatePlaybackTelemetry();

    if (selectedTrackCapability.value >= trackNames.size()) {
        Serial.println("Playback failed: no track is selected");
        return;
    }

    const String& trackName = trackNames[selectedTrackCapability.value];
    if (!trackStore.load(trackName.c_str())) {
        Serial.printf("Playback failed: %s\n", trackStore.error());
        return;
    }

    if (!TonePlayer::startPlayingSequence(
            trackStore.data(), trackStore.length())) {
        Serial.println("Playback failed: sequence could not be started");
        trackStore.unload();
        return;
    }

    trackLoaded = true;
    loadedTrackName = trackName;
    updatePlaybackTelemetry();
    Serial.printf("Playing track: %s\n", trackName.c_str());
}

static void onPauseResume(const Capability& capability, void*) {
    if (capability.value == 0) return;

    if (trackLoaded && TonePlayer::isSequenceActive()) {
        if (TonePlayer::isSequencePaused()) {
            TonePlayer::resumePlayingSequence();
            Serial.println("Playback resumed");
        } else {
            TonePlayer::pausePlayingSequence();
            Serial.println("Playback paused");
        }
    }

    updatePlaybackTelemetry();
}

static void onStop(const Capability& capability, void*) {
    if (capability.value == 0) return;

    TonePlayer::stopPlayingSequence();
    trackStore.unload();
    trackLoaded = false;
    updatePlaybackTelemetry();
    Serial.println("Playback stopped");
}

bool MusicalModule::registerCapabilities() {
    if (!trackStoreInitialized) {
        const bool trackStoreReady = trackStore.begin();
        if (!trackStoreReady) {
            Serial.println(trackStore.error());
        } else if (!trackStore.getTrackNames(trackNames)) {
            Serial.println(trackStore.error());
        } else if (trackNames.empty()) {
            Serial.println("No .tsq tracks found in LittleFS");
        }

        if (trackStoreReady) {
            trackStore.list(Serial);
        }
        trackStoreInitialized = trackStoreReady;
    }

    std::vector<String> trackOptions = trackNames;
    if (trackOptions.empty()) {
        trackOptions.push_back("No tracks available");
    }
    if (!selectedTrackCapability.setOptions(trackOptions)) {
        Serial.println("Failed to set track capability options");
        return false;
    }

    if (!capabilitiesRegistered) {
        if (!BLEEngine::registerCapability(selectedTrackCapability, getName()) ||
            !BLEEngine::registerCapability(playButton, getName()) ||
            !BLEEngine::registerCapability(pauseResumeButton, getName()) ||
            !BLEEngine::registerCapability(stopButton, getName()) ||
            !BLEEngine::registerCapability(onTimeCapability, getName()) ||
            !BLEEngine::registerCapability(deadTimeCapability, getName())) {
            Serial.println("Failed to register musical capabilities");
            return false;
        }
        if (!BLEEngine::registerTelemetry(trackLoadedTelemetry, getName()) ||
            !BLEEngine::registerTelemetry(playbackTelemetry, getName())) {
            Serial.println("Failed to register playback telemetry");
            return false;
        }
        if (!ocpUvloTelemetry.registerTelemetry(getName())) {
            return false;
        }
        capabilitiesRegistered = true;
    }

    return true;
}

bool MusicalModule::setup() {
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    TonePlayer::setOnTimeUs(onTimeCapability.value);
    TonePlayer::setDeadTimeUs(deadTimeCapability.value);

    if (!ocpUvloTelemetry.begin()) {
        return false;
    }
    TonePlayer::setPulseEventCallbacks(
        OcpUvloTelemetry::pulseStarted, OcpUvloTelemetry::pulseEnded);
    if (!tonePlayer.begin()) {
        TonePlayer::setPulseEventCallbacks(nullptr, nullptr);
        ocpUvloTelemetry.end();
        Serial.println("Failed to initialize musical playback hardware");
        return false;
    }

    return true;
}

void MusicalModule::loop() {
    ocpUvloTelemetry.update();

    if (trackLoaded && !TonePlayer::isSequenceActive() &&
        !TonePlayer::isSequencePaused()) {
        trackStore.unload();
        trackLoaded = false;
        updatePlaybackTelemetry();
    }

    static uint32_t lastHeartbeatMs = 0;
    const uint32_t now = millis();
    if (now - lastHeartbeatMs >= 1000) {
        BLEEngine::sendBLEHeartbeat();
        lastHeartbeatMs = now;
    }

    delay(200);
}

bool MusicalModule::deactivate() {
    TonePlayer::stopPlayingSequence();
    trackStore.unload();
    trackLoaded = false;
    updatePlaybackTelemetry();

    const bool playerEnded = tonePlayer.end();
    TonePlayer::setPulseEventCallbacks(nullptr, nullptr);
    const bool interruptsDetached = ocpUvloTelemetry.end();
    pinMode(OUTPUT_PIN, OUTPUT);
    digitalWrite(OUTPUT_PIN, LOW);
    return playerEnded && interruptsDetached;
}
