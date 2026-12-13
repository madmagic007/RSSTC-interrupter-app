package me.madmagic.rsstcinterrupterapp;

import android.Manifest;
import android.annotation.SuppressLint;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.le.ScanResult;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.View;
import android.widget.ListView;
import androidx.core.graphics.Insets;
import androidx.core.view.GravityCompat;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.appcompat.app.AppCompatActivity;
import androidx.constraintlayout.widget.Guideline;
import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;
import androidx.drawerlayout.widget.DrawerLayout;
import androidx.lifecycle.ViewModelProvider;
import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.navigation.NavigationView;
import me.madmagic.rsstcinterrupterapp.controlEntries.ControlAdapter;
import me.madmagic.rsstcinterrupterapp.telemetryValues.TelemetryAdapter;

@SuppressLint("MissingPermission")
public class MainActivity extends AppCompatActivity {

    private static final String TELEMETRY_SPLIT_PREFERENCE = "telemetry_split";
    private static final String TELEMETRY_SPLIT_SCOPED_PREFIX = "telemetry_split_scoped_";
    private static final String AUTO_SCAN_PREFERENCE = "auto_scan_at_startup";
    private static final float DEFAULT_TELEMETRY_SPLIT = 0.68f;
    private static final float MIN_TELEMETRY_SPLIT = 0.42f;
    private static final float MAX_TELEMETRY_SPLIT = 0.82f;

    private BLEViewModel bleViewModel;
    private ControlAdapter controlAdapter;
    private TelemetryAdapter telemetryAdapter;
    private float telemetrySplit;
    private String connectedDeviceAddress;
    private String activeModule;
    private boolean autoScanAtStartup;
    private boolean autoConnectFirstDevice;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);

        View main = findViewById(R.id.main);
        MaterialToolbar topAppBar = findViewById(R.id.topAppBar);
        int toolbarHeight = topAppBar.getLayoutParams().height;
        int toolbarPaddingStart = topAppBar.getPaddingStart();
        int toolbarPaddingEnd = topAppBar.getPaddingEnd();
        int toolbarPaddingBottom = topAppBar.getPaddingBottom();
        ViewCompat.setOnApplyWindowInsetsListener(main, (view, windowInsets) -> {
            Insets safeInsets = windowInsets.getInsets(
                    WindowInsetsCompat.Type.systemBars()
                            | WindowInsetsCompat.Type.displayCutout());
            view.setPadding(safeInsets.left, 0, safeInsets.right, safeInsets.bottom);
            androidx.constraintlayout.widget.ConstraintLayout.LayoutParams toolbarLayoutParams =
                    (androidx.constraintlayout.widget.ConstraintLayout.LayoutParams)
                            topAppBar.getLayoutParams();
            toolbarLayoutParams.height = toolbarHeight + safeInsets.top;
            topAppBar.setLayoutParams(toolbarLayoutParams);
            topAppBar.setPaddingRelative(
                    toolbarPaddingStart,
                    safeInsets.top,
                    toolbarPaddingEnd,
                    toolbarPaddingBottom);
            return windowInsets;
        });
        ViewCompat.requestApplyInsets(main);

        Guideline telemetryStart = findViewById(R.id.telemetryStart);
        View divider = findViewById(R.id.telemetryDivider);
        View telemetryBoundary = findViewById(R.id.telemetryBoundary);
        autoScanAtStartup = getPreferences(MODE_PRIVATE)
                .getBoolean(AUTO_SCAN_PREFERENCE, true);
        autoConnectFirstDevice = autoScanAtStartup;
        telemetrySplit = loadTelemetrySplit(null, null);
        telemetrySplit = clampTelemetrySplit(telemetrySplit);
        telemetryStart.setGuidelinePercent(telemetrySplit);
        configureDraggableDivider(telemetryStart, divider);

        bleViewModel = new ViewModelProvider(this).get(BLEViewModel.class);
        DrawerLayout drawerLayout = findViewById(R.id.drawerLayout);
        NavigationView navigationView = findViewById(R.id.navigationView);
        ViewCompat.setOnApplyWindowInsetsListener(navigationView, (view, windowInsets) -> {
            Insets safeInsets = windowInsets.getInsets(
                    WindowInsetsCompat.Type.systemBars()
                            | WindowInsetsCompat.Type.displayCutout());
            view.setPadding(safeInsets.left, safeInsets.top, safeInsets.right, safeInsets.bottom);
            return windowInsets;
        });
        topAppBar.setOnMenuItemClickListener(item -> {
            if (item.getItemId() == R.id.openNavigationMenu) {
                drawerLayout.openDrawer(GravityCompat.END);
                return true;
            }

            return false;
        });

        ScanResultPopup popup = new ScanResultPopup(
                this, autoScanAtStartup, enabled -> {
                    autoScanAtStartup = enabled;
                    getPreferences(MODE_PRIVATE).edit()
                            .putBoolean(AUTO_SCAN_PREFERENCE, enabled)
                            .apply();
                }) {
            @Override
            protected void onDeviceSelected(BluetoothDevice device) {
                bleViewModel.connect(device);
            }
        };
        View.OnClickListener openScanPopup = view -> {
            popup.clearDevices();
            bleViewModel.startScanning();
            popup.show();
        };
        topAppBar.setOnClickListener(openScanPopup);

        ListView listContainer = findViewById(R.id.valuesContainer);
        ListView telemetryList = findViewById(R.id.telemetryContainer);
        listContainer.setVisibility(View.GONE);
        telemetryList.setVisibility(View.GONE);
        divider.setVisibility(View.GONE);
        telemetryBoundary.setVisibility(View.GONE);

        controlAdapter = new ControlAdapter(this, bleViewModel.getCapabilityEntries(), bleViewModel.getCapabilities(), bleViewModel::writeCapabilityValue);
        listContainer.setAdapter(controlAdapter);

        telemetryAdapter = new TelemetryAdapter(this, bleViewModel.getTelemetryEntries(), bleViewModel.getTelemetry());
        telemetryList.setAdapter(telemetryAdapter);

        bleViewModel.setUiListener(new BLEViewModel.UiListener() {
            @Override
            public void onCapabilitiesChanged() {
                controlAdapter.notifyDataSetChanged();
            }

            @Override
            public void onCapabilityValueChanged(String name) {
                controlAdapter.refreshVisibleEntry(name, listContainer);
            }

            @Override
            public void onTelemetryChanged() {
                telemetryAdapter.notifyDataSetChanged();
            }

            @Override
            public void onTelemetryValueChanged(String name) {
                telemetryAdapter.refreshVisibleEntry(name, telemetryList);
            }

            @Override
            public void onDefinitionsComplete(boolean hasCapabilities, boolean hasTelemetry) {
                runOnUiThread(() -> {
                    listContainer.setVisibility(hasCapabilities ? View.VISIBLE : View.GONE);
                    telemetryList.setVisibility(hasTelemetry ? View.VISIBLE : View.GONE);

                    boolean showDivider = hasCapabilities && hasTelemetry;
                    divider.setVisibility(showDivider ? View.VISIBLE : View.GONE);
                    telemetryBoundary.setVisibility(showDivider ? View.VISIBLE : View.GONE);

                    if (showDivider) {
                        telemetryStart.setGuidelinePercent(telemetrySplit);
                    } else if (hasCapabilities) {
                        telemetryStart.setGuidelinePercent(1f);
                    } else if (hasTelemetry) {
                        telemetryStart.setGuidelinePercent(0f);
                    }
                });
            }

            @Override
            public void onScanResult(ScanResult scanResult) {
                BluetoothDevice device = scanResult.getDevice();
                runOnUiThread(() -> {
                    if (autoConnectFirstDevice) {
                        autoConnectFirstDevice = false;
                        bleViewModel.stopScanning();
                        bleViewModel.connect(device);
                        return;
                    }
                    String str = String.format(
                            "%s, (%s)", device.getName(), device.getAddress());
                    popup.addDevice(str, device);
                });
            }

            @Override
            public void onConnectionStateChanged(
                    boolean connected, String name, String address) {
                runOnUiThread(() -> {
                    topAppBar.setTitle(
                            connected && name != null && !name.isEmpty()
                                    ? name
                                    : getString(R.string.no_interrupter_connected));
                    connectedDeviceAddress = connected ? address : null;
                    activeModule = null;
                    if (connected) {
                        telemetrySplit = loadTelemetrySplit(
                                connectedDeviceAddress, null);
                        telemetryStart.setGuidelinePercent(telemetrySplit);
                    }
                    listContainer.setVisibility(View.GONE);
                    telemetryList.setVisibility(View.GONE);
                    divider.setVisibility(View.GONE);
                    telemetryBoundary.setVisibility(View.GONE);
                    if (connected) {
                        telemetryStart.setGuidelinePercent(telemetrySplit);
                        popup.clearDevices();
                    }
                });
            }

            @Override
            public void onActiveModuleChanged(String module) {
                runOnUiThread(() -> {
                    activeModule = module;
                    if (connectedDeviceAddress != null) {
                        telemetrySplit = loadTelemetrySplit(
                                connectedDeviceAddress, activeModule);
                        telemetryStart.setGuidelinePercent(telemetrySplit);
                    }
                });
            }
        });

        navigationView.setNavigationItemSelectedListener(item -> {
            if (item.getItemId() == R.id.actionScan) {
                openScanPopup.onClick(navigationView);
            } else if (item.getItemId() == R.id.actionMenu) {
                new androidx.appcompat.app.AlertDialog.Builder(this)
                        .setMessage(R.string.no_actions_available)
                        .setPositiveButton(android.R.string.ok, null)
                        .show();
            }
            drawerLayout.closeDrawers();
            return true;
        });

        requestBluetoothPermissionsIfNot();
    }

    private void configureDraggableDivider(Guideline guideline, View divider) {
        View root = findViewById(R.id.main);
        divider.setOnClickListener(view -> {});
        divider.setOnTouchListener(new View.OnTouchListener() {
            private final int[] rootLocation = new int[2];

            @Override
            public boolean onTouch(View view, MotionEvent event) {
                switch (event.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        return true;
                    case MotionEvent.ACTION_MOVE:
                        int height = root.getHeight();
                        if (height > 0) {
                            root.getLocationOnScreen(rootLocation);
                            telemetrySplit = clampTelemetrySplit(
                                    (event.getRawY() - rootLocation[1]) / height);
                            guideline.setGuidelinePercent(telemetrySplit);
                        }
                        return true;
                    case MotionEvent.ACTION_UP:
                        saveTelemetrySplit();
                        view.performClick();
                        return true;
                    case MotionEvent.ACTION_CANCEL:
                        saveTelemetrySplit();
                        return true;
                    default:
                        return false;
                }
            }
        });
    }

    private float loadTelemetrySplit(String deviceAddress, String module) {
        android.content.SharedPreferences preferences = getPreferences(MODE_PRIVATE);
        if (deviceAddress == null) {
            return clampTelemetrySplit(preferences.getFloat(
                    TELEMETRY_SPLIT_PREFERENCE, DEFAULT_TELEMETRY_SPLIT));
        }

        String key = getScopedTelemetrySplitPreference(deviceAddress, module);
        float fallback = preferences.getFloat(
                TELEMETRY_SPLIT_PREFERENCE, DEFAULT_TELEMETRY_SPLIT);
        return clampTelemetrySplit(preferences.getFloat(key, fallback));
    }

    private void saveTelemetrySplit() {
        android.content.SharedPreferences preferences = getPreferences(MODE_PRIVATE);
        if (connectedDeviceAddress == null) {
            preferences.edit()
                    .putFloat(TELEMETRY_SPLIT_PREFERENCE, telemetrySplit)
                    .apply();
            return;
        }

        preferences.edit()
                .putFloat(
                        getScopedTelemetrySplitPreference(
                                connectedDeviceAddress, activeModule),
                        telemetrySplit)
                .apply();
    }

    private static String getScopedTelemetrySplitPreference(
            String deviceAddress, String module) {
        String scope = deviceAddress + "\u0000" + (module == null ? "" : module);
        String encodedScope = android.util.Base64.encodeToString(
                scope.getBytes(java.nio.charset.StandardCharsets.UTF_8),
                android.util.Base64.NO_WRAP | android.util.Base64.URL_SAFE);
        return TELEMETRY_SPLIT_SCOPED_PREFIX + encodedScope;
    }

    private static float clampTelemetrySplit(float split) {
        return Math.max(MIN_TELEMETRY_SPLIT, Math.min(MAX_TELEMETRY_SPLIT, split));
    }

    @Override
    protected void onDestroy() {
        if (bleViewModel != null) {
            bleViewModel.setUiListener(null);
        }
        super.onDestroy();
    }

    private static final int REQUEST_BLE_PERMISSIONS = 1;

    private void requestBluetoothPermissionsIfNot() {
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.BLUETOOTH_CONNECT)
                == PackageManager.PERMISSION_GRANTED) {

            if (autoScanAtStartup) {
                autoConnectFirstDevice = true;
                bleViewModel.startScanning();
            }
            return;
        };

        ActivityCompat.requestPermissions(this,
                new String[]{
                        Manifest.permission.BLUETOOTH_SCAN,
                        Manifest.permission.BLUETOOTH_CONNECT
                },
                REQUEST_BLE_PERMISSIONS);
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQUEST_BLE_PERMISSIONS) {
            boolean granted = true;
            for (int result : grantResults) {
                if (result != PackageManager.PERMISSION_GRANTED) {
                    granted = false;
                    break;
                }
            }

            if (granted && autoScanAtStartup) {
                autoConnectFirstDevice = true;
                bleViewModel.startScanning();
            } else if (!granted) {
                requestBluetoothPermissionsIfNot();
            }
        }
    }
}