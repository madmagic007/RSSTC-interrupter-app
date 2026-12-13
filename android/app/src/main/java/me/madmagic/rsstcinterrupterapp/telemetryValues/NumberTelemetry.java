package me.madmagic.rsstcinterrupterapp.telemetryValues;

import org.json.JSONException;
import org.json.JSONObject;

import java.util.Locale;

public class NumberTelemetry extends TelemetryEntry {
    public long value;
    private final int decimals;

    public NumberTelemetry(JSONObject definition) throws JSONException {
        super(definition, TYPE_NUMBER);
        decimals = definition.optInt("decimals", 0);
        if (decimals < 0 || decimals > 2) {
            throw new JSONException("Number telemetry decimals must be between 0 and 2");
        }
    }

    @Override
    protected void updateValue(JSONObject data) throws JSONException {
        value = data.getLong("value");
    }

    @Override
    public String getDisplayValue() {
        long scale = 1;
        for (int i = 0; i < decimals; i++) {
            scale *= 10;
        }
        return String.format(
                Locale.getDefault(), "%." + decimals + "f",
                value / (double) scale);
    }
}
