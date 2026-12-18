package me.madmagic.rsstcinterrupterapp;

import android.app.Application;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.le.ScanResult;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import androidx.annotation.NonNull;
import androidx.lifecycle.AndroidViewModel;

import me.madmagic.rsstcinterrupterapp.controlEntries.ControlEntry;
import me.madmagic.rsstcinterrupterapp.telemetryValues.TelemetryEntry;
import org.json.JSONException;
import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.UUID;

public class BLEViewModel extends AndroidViewModel implements BLEManager.Listener {

    public interface UiListener {
        void onCapabilitiesChanged();
        void onCapabilityValueChanged(String name);
        void onTelemetryChanged();
        void onTelemetryValueChanged(String name);
        void onDefinitionsComplete(boolean hasCapabilities, boolean hasTelemetry);
        void onScanResult(ScanResult scanResult);
        void onConnectionStateChanged(boolean connected, String name, String address);
        void onActiveModuleChanged(String module);
    }

    private final BLEManager bleManager;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final Map<String, ControlEntry> capabilities = new LinkedHashMap<>();
    private final List<ControlEntry> capabilityEntries = new ArrayList<>();
    private final Map<String, TelemetryEntry> telemetry = new LinkedHashMap<>();
    private final List<TelemetryEntry> telemetryEntries = new ArrayList<>();
    private final Map<String, ControlEntry> stagedCapabilities = new LinkedHashMap<>();
    private final List<ControlEntry> stagedCapabilityEntries = new ArrayList<>();
    private final Map<String, PendingEnumOptions> pendingEnumOptions =
            new LinkedHashMap<>();
    private final Map<String, TelemetryEntry> stagedTelemetry = new LinkedHashMap<>();
    private final List<TelemetryEntry> stagedTelemetryEntries = new ArrayList<>();
    private String stagedCapabilityModule;
    private String stagedTelemetryModule;
    private volatile UiListener uiListener;
    private volatile String connectedDeviceName;
    private String connectedDeviceAddress;
    private String activeModule;
    private volatile boolean connected;
    private boolean capabilityDefinitionsComplete;
    private boolean telemetryDefinitionsComplete;

    private static final class PendingEnumOptions {
        final JSONObject definition;
        final JSONArray[] chunks;
        final int expectedOptionCount;

        PendingEnumOptions(JSONObject definition, int chunkCount,
                           int expectedOptionCount) {
            this.definition = definition;
            this.chunks = new JSONArray[chunkCount];
            this.expectedOptionCount = expectedOptionCount;
        }
    }

    public BLEViewModel(@NonNull Application application) {
        super(application);
        bleManager = new BLEManager(application);
        bleManager.setListener(this);
    }

    public void setUiListener(UiListener listener) {
        uiListener = listener;
        if (listener == null) return;

        listener.onConnectionStateChanged(
                connected, connectedDeviceName, connectedDeviceAddress);
        if (activeModule != null) {
            listener.onActiveModuleChanged(activeModule);
        }
        listener.onCapabilitiesChanged();
        listener.onTelemetryChanged();
        if (areAllDefinitionsComplete()) {
            listener.onDefinitionsComplete(!capabilities.isEmpty(), !telemetry.isEmpty());
        }
    }

    public Map<String, ControlEntry> getCapabilities() {
        return capabilities;
    }

    public List<ControlEntry> getCapabilityEntries() {
        return capabilityEntries;
    }

    public Map<String, TelemetryEntry> getTelemetry() {
        return telemetry;
    }

    public List<TelemetryEntry> getTelemetryEntries() {
        return telemetryEntries;
    }

    public void startScanning() {
        bleManager.startScanning();
    }

    public void stopScanning() {
        bleManager.stopScanning();
    }

    public void connect(BluetoothDevice device) {
        bleManager.connect(device);
    }

    public void writeCapabilityValue(String name, int value) {
        bleManager.queueControlValue(name, value);
    }

    @Override
    public void onDataReceived(UUID uuid, JSONObject data) {
        mainHandler.post(() -> {
            if (BLEManager.CAPS_DEFS_UUID.equals(uuid)) {
                if (data.optBoolean("definitions_complete")) {
                    if (!pendingEnumOptions.isEmpty()) {
                        Log.e("BLE", "Capability snapshot ended with incomplete enum options");
                        return;
                    }
                    if ("module".equals(data.optString("scope"))) {
                        String module = data.optString("module", "");
                        if (module.equals(stagedCapabilityModule)) {
                            replaceModuleCapabilities();
                            stagedCapabilityModule = null;
                            capabilityDefinitionsComplete = true;
                        }
                    } else if (!data.has("scope")) {
                        capabilityDefinitionsComplete = true;
                    }
                    onDefinitionCompletionChanged();
                    return;
                }

                if ("begin".equals(data.optString("snapshot")) &&
                        "module".equals(data.optString("scope"))) {
                    stagedCapabilities.clear();
                    stagedCapabilityEntries.clear();
                    stagedCapabilityModule = data.optString("module", "");
                    setActiveModule(stagedCapabilityModule);
                    return;
                }
                if ("begin".equals(data.optString("snapshot")) &&
                        "system".equals(data.optString("scope"))) {
                    pendingEnumOptions.clear();
                    setActiveModule(null);
                    capabilityDefinitionsComplete = false;
                    telemetryDefinitionsComplete = false;
                    return;
                }

                if (data.optBoolean("enum_options_chunk")) {
                    appendEnumOptionsChunk(data);
                    return;
                }
                if (data.optBoolean("options_chunked")) {
                    beginEnumOptionsTransfer(data);
                    return;
                }

                processCapabilityDefinition(data);
            } else if (BLEManager.DEVICE_REPOTS_UUID.equals(uuid)) {
                String id = data.optString("id", data.optString("name"));
                ControlEntry capability = capabilities.get(id);
                if (capability == null) return;

                capability.setValue(data.optInt("value"));
                UiListener listener = uiListener;
                if (listener != null) {
                    listener.onCapabilityValueChanged(id);
                }
            } else if (BLEManager.TELEMETRY_DEFS_UUIDS.equals(uuid)) {
                if (data.optBoolean("definitions_complete")) {
                    if ("module".equals(data.optString("scope"))) {
                        String module = data.optString("module", "");
                        if (module.equals(stagedTelemetryModule)) {
                            replaceModuleTelemetry();
                            stagedTelemetryModule = null;
                            telemetryDefinitionsComplete = true;
                        }
                    } else if (!data.has("scope")) {
                        telemetryDefinitionsComplete = true;
                    }
                    onDefinitionCompletionChanged();
                    return;
                }

                if ("begin".equals(data.optString("snapshot")) &&
                        "module".equals(data.optString("scope"))) {
                    stagedTelemetry.clear();
                    stagedTelemetryEntries.clear();
                    stagedTelemetryModule = data.optString("module", "");
                    setActiveModule(stagedTelemetryModule);
                    return;
                }
                if ("begin".equals(data.optString("snapshot")) &&
                        "system".equals(data.optString("scope"))) {
                    setActiveModule(null);
                    telemetryDefinitionsComplete = false;
                    return;
                }

                final TelemetryEntry entry;
                try {
                    entry = TelemetryEntry.create(data);
                } catch (JSONException e) {
                    Log.e("BLE", "Failed to parse telemetry definition", e);
                    return;
                }
                if ("module".equals(entry.scope)) {
                    if (stagedTelemetryModule == null ||
                            !stagedTelemetryModule.equals(entry.module)) return;
                    stagedTelemetry.put(entry.id, entry);
                    stagedTelemetryEntries.add(entry);
                } else {
                    putTelemetry(entry);
                    UiListener listener = uiListener;
                    if (listener != null) listener.onTelemetryChanged();
                }
            } else if (BLEManager.TELEMETRY_UPDATES_UUID.equals(uuid)) {
                String id = data.optString("id", data.optString("name"));
                TelemetryEntry entry = telemetry.get(id);
                if (entry == null) return;

                try {
                    entry.setValue(data);
                } catch (JSONException e) {
                    Log.e("BLE", "Failed to parse telemetry update for " + id, e);
                    return;
                }
                UiListener listener = uiListener;
                if (listener != null) {
                    listener.onTelemetryValueChanged(id);
                }
            }

        });
    }

    private void beginEnumOptionsTransfer(JSONObject definition) {
        String id = definition.optString("id", "");
        int chunkCount = definition.optInt("chunk_count", 0);
        int optionCount = definition.optInt("option_count", -1);
        if (id.isEmpty() || chunkCount <= 0 || optionCount <= 0 ||
                chunkCount > optionCount) {
            Log.e("BLE", "Invalid chunked enum definition metadata");
            return;
        }
        pendingEnumOptions.put(
                id, new PendingEnumOptions(definition, chunkCount, optionCount));
    }

    private void appendEnumOptionsChunk(JSONObject chunk) {
        String id = chunk.optString("id", "");
        PendingEnumOptions transfer = pendingEnumOptions.get(id);
        int chunkIndex = chunk.optInt("chunk_index", -1);
        int chunkCount = chunk.optInt("chunk_count", 0);
        JSONArray options = chunk.optJSONArray("options");
        if (transfer == null || chunkIndex < 0 ||
                chunkIndex >= transfer.chunks.length ||
                chunkCount != transfer.chunks.length || options == null ||
                transfer.chunks[chunkIndex] != null) {
            Log.e("BLE", "Rejected invalid or duplicate enum options chunk for " + id);
            return;
        }

        for (int i = 0; i < options.length(); i++) {
            if (!(options.opt(i) instanceof String)) {
                Log.e("BLE", "Rejected non-string enum option in chunk for " + id);
                return;
            }
        }
        transfer.chunks[chunkIndex] = options;
        for (JSONArray receivedChunk : transfer.chunks) {
            if (receivedChunk == null) return;
        }

        JSONArray completeOptions = new JSONArray();
        for (JSONArray receivedChunk : transfer.chunks) {
            for (int i = 0; i < receivedChunk.length(); i++) {
                completeOptions.put(receivedChunk.opt(i));
            }
        }
        pendingEnumOptions.remove(id);
        if (completeOptions.length() != transfer.expectedOptionCount) {
            Log.e("BLE", "Enum option count mismatch for " + id);
            return;
        }

        try {
            transfer.definition.remove("options_chunked");
            transfer.definition.remove("option_count");
            transfer.definition.put("options", completeOptions);
            processCapabilityDefinition(transfer.definition);
        } catch (JSONException e) {
            Log.e("BLE", "Failed to assemble enum definition for " + id, e);
        }
    }

    private void processCapabilityDefinition(JSONObject data) {
        try {
            ControlEntry capability = ControlEntry.create(data);
            if (capability == null) return;

            if ("module".equals(capability.scope)) {
                if (stagedCapabilityModule == null ||
                        !stagedCapabilityModule.equals(capability.module)) return;
                stagedCapabilities.put(capability.id, capability);
                stagedCapabilityEntries.add(capability);
            } else {
                putCapability(capability);
                UiListener listener = uiListener;
                if (listener != null) listener.onCapabilitiesChanged();
            }
        } catch (JSONException e) {
            Log.e("BLE", "Failed to parse capability definition", e);
        }
    }

    private void putCapability(ControlEntry entry) {
        ControlEntry previous = capabilities.put(entry.id, entry);
        if (previous != null) capabilityEntries.remove(previous);
        capabilityEntries.add(entry);
    }

    private void replaceModuleCapabilities() {
        capabilityEntries.removeIf(entry -> "module".equals(entry.scope));
        capabilities.values().removeIf(entry -> "module".equals(entry.scope));
        for (ControlEntry entry : stagedCapabilityEntries) {
            capabilities.put(entry.id, entry);
            capabilityEntries.add(entry);
        }
        stagedCapabilities.clear();
        stagedCapabilityEntries.clear();
        UiListener listener = uiListener;
        if (listener != null) listener.onCapabilitiesChanged();
    }

    private void putTelemetry(TelemetryEntry entry) {
        TelemetryEntry previous = telemetry.put(entry.id, entry);
        if (previous != null) telemetryEntries.remove(previous);
        telemetryEntries.add(entry);
    }

    private void replaceModuleTelemetry() {
        telemetryEntries.removeIf(entry -> "module".equals(entry.scope));
        telemetry.values().removeIf(entry -> "module".equals(entry.scope));
        for (TelemetryEntry entry : stagedTelemetryEntries) {
            telemetry.put(entry.id, entry);
            telemetryEntries.add(entry);
        }
        stagedTelemetry.clear();
        stagedTelemetryEntries.clear();
        UiListener listener = uiListener;
        if (listener != null) listener.onTelemetryChanged();
    }

    private boolean areAllDefinitionsComplete() {
        return capabilityDefinitionsComplete && telemetryDefinitionsComplete;
    }

    private void onDefinitionCompletionChanged() {
        if (!areAllDefinitionsComplete()) return;

        UiListener listener = uiListener;
        if (listener != null) {
            listener.onDefinitionsComplete(!capabilities.isEmpty(), !telemetry.isEmpty());
        }
    }

    private void setActiveModule(String module) {
        if (Objects.equals(module, activeModule)) return;
        activeModule = module;
        UiListener listener = uiListener;
        if (listener != null) {
            listener.onActiveModuleChanged(module);
        }
    }

    @Override
    public void onScanResult(ScanResult scanResult) {
        UiListener listener = uiListener;
        if (listener != null) {
            listener.onScanResult(scanResult);
        }
    }

    @Override
    public void onConnectionStateChanged(boolean connected, String name, String address) {
        mainHandler.post(() -> {
            boolean newConnection = connected
                    && (!this.connected || !address.equalsIgnoreCase(
                            connectedDeviceAddress == null ? "" : connectedDeviceAddress));
            this.connected = connected;
            connectedDeviceName = connected ? name : null;
            if (connected) {
                connectedDeviceAddress = address;
            }
            if (newConnection || !connected) {
                capabilities.clear();
                capabilityEntries.clear();
                telemetry.clear();
                telemetryEntries.clear();
                stagedCapabilities.clear();
                stagedCapabilityEntries.clear();
                pendingEnumOptions.clear();
                stagedTelemetry.clear();
                stagedTelemetryEntries.clear();
                stagedCapabilityModule = null;
                stagedTelemetryModule = null;
                activeModule = null;
                capabilityDefinitionsComplete = false;
                telemetryDefinitionsComplete = false;
            }
            if (!connected) {
                connectedDeviceAddress = null;
            }

            UiListener listener = uiListener;
            if (listener != null) {
                listener.onConnectionStateChanged(
                        connected, connectedDeviceName, connectedDeviceAddress);
                if (newConnection || !connected) {
                    listener.onActiveModuleChanged(null);
                }
                if (!connected) {
                    listener.onCapabilitiesChanged();
                    listener.onTelemetryChanged();
                }
            }
        });
    }

    @Override
    protected void onCleared() {
        uiListener = null;
        bleManager.setListener(null);
        bleManager.shutdown();
    }
}
