package me.madmagic.rsstcinterrupterapp.controlEntries;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;
import android.widget.TextView;
import com.google.android.material.slider.Slider;
import me.madmagic.rsstcinterrupterapp.R;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.Locale;
import java.util.function.BiConsumer;

public class NumberCapability extends ControlEntry {

    private final int min, max;
    private final int decimals;

    public NumberCapability(JSONObject o) throws JSONException {
        super(o);
        min = o.getInt("min");
        max = o.getInt("max");
        decimals = o.optInt("decimals", 0);
        if (decimals < 0 || decimals > 2) {
            throw new JSONException("Number capability decimals must be between 0 and 2");
        }
    }

    @Override
    public int getViewType() {
        return TYPE_NUMBER;
    }

    @Override
    public int getLayoutId() {
        return R.layout.item_slider;
    }

    static class ViewHolder {
        TextView itemName;
        TextView valueBubble;
        Slider slider;
        View row;
        NumberCapability entry;
        BiConsumer<String, Integer> callback;
        final Handler handler = new Handler(Looper.getMainLooper());
        Integer lastSentValue;
        Runnable sampleSliderValue;
        boolean trackingTouch;
        boolean cancelingTouch;
        boolean ignoreTouchUntilRelease;
    }

    @Override
    public void bindView(View view, BiConsumer<String, Integer> callback) {
        ViewHolder holder = (ViewHolder) view.getTag();

        if (holder == null) {
            holder = new ViewHolder();

            holder.itemName = view.findViewById(R.id.itemName);
            holder.slider = view.findViewById(R.id.slider);
            holder.valueBubble = view.findViewById(R.id.sliderValueBubble);
            holder.row = view;
            ViewHolder sliderHolder = holder;
            holder.slider.addOnChangeListener((slider, value, fromUser) ->
                    updateValueBubble(sliderHolder));
            holder.slider.addOnLayoutChangeListener(
                    (slider, left, top, right, bottom,
                     oldLeft, oldTop, oldRight, oldBottom) ->
                            updateValueBubble(sliderHolder));
            holder.valueBubble.addOnLayoutChangeListener(
                    (bubble, left, top, right, bottom,
                     oldLeft, oldTop, oldRight, oldBottom) ->
                            updateValueBubble(sliderHolder));
            holder.slider.setOnTouchListener((sliderView, event) -> {
                if (sliderHolder.cancelingTouch) {
                    return false;
                }
                if (!sliderHolder.ignoreTouchUntilRelease) {
                    return false;
                }
                if (event.getActionMasked() == MotionEvent.ACTION_UP ||
                        event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                    sliderHolder.ignoreTouchUntilRelease = false;
                }
                return true;
            });
            sliderHolder.sampleSliderValue = () -> {
                sendSliderValue(sliderHolder);
                sliderHolder.handler.postDelayed(
                        sliderHolder.sampleSliderValue, 50);
            };
            holder.slider.addOnSliderTouchListener(new Slider.OnSliderTouchListener() {
                @Override
                public void onStartTrackingTouch(Slider slider) {
                    sliderHolder.trackingTouch = true;
                    sliderHolder.handler.removeCallbacks(sliderHolder.sampleSliderValue);
                    sliderHolder.handler.postDelayed(
                            sliderHolder.sampleSliderValue, 20);
                }

                @Override
                public void onStopTrackingTouch(Slider slider) {
                    sliderHolder.trackingTouch = false;
                    sliderHolder.handler.removeCallbacks(sliderHolder.sampleSliderValue);
                    if (!sliderHolder.cancelingTouch) {
                        sendSliderValue(sliderHolder);
                    }
                }
            });

            view.setTag(holder);
        }

        if (holder.entry != this) {
            holder.handler.removeCallbacks(holder.sampleSliderValue);
            holder.trackingTouch = false;
            holder.lastSentValue = value;
        }

        holder.entry = this;
        holder.callback = callback;
        holder.itemName.setText(name);
        holder.valueBubble.setText(formatValue(value, decimals));
        holder.slider.setValueFrom(min);
        holder.slider.setValueTo(max);
        holder.slider.setLabelFormatter(rawValue ->
                formatValue(Math.round(rawValue), decimals));
        if (!holder.trackingTouch) {
            holder.slider.setValue(value);
        }
        updateValueBubble(holder);
    }

    @Override
    public void bindViewForRemoteUpdate(
            View view, BiConsumer<String, Integer> callback) {
        ViewHolder holder = (ViewHolder) view.getTag();
        if (holder != null && holder.entry == this && holder.trackingTouch &&
                Math.round(holder.slider.getValue()) != value) {
            holder.cancelingTouch = true;
            holder.ignoreTouchUntilRelease = true;
            holder.handler.removeCallbacks(holder.sampleSliderValue);

            long now = SystemClock.uptimeMillis();
            MotionEvent cancelEvent = MotionEvent.obtain(
                    now, now, MotionEvent.ACTION_CANCEL, 0f, 0f, 0);
            holder.slider.dispatchTouchEvent(cancelEvent);
            cancelEvent.recycle();

            holder.trackingTouch = false;
            holder.cancelingTouch = false;
        }
        if (holder != null) {
            holder.lastSentValue = value;
        }
        bindView(view, callback);
    }

    private static String formatValue(int rawValue, int decimals) {
        int scale = 1;
        for (int i = 0; i < decimals; i++) {
            scale *= 10;
        }
        return String.format(
                Locale.getDefault(), "%." + decimals + "f",
                rawValue / (double) scale);
    }

    private static void updateValueBubble(ViewHolder holder) {
        if (holder.entry == null) {
            return;
        }

        holder.valueBubble.setText(formatValue(
                Math.round(holder.slider.getValue()), holder.entry.decimals));
        holder.valueBubble.post(() -> {
            if (holder.row.getWidth() == 0 || holder.slider.getWidth() == 0 ||
                    holder.valueBubble.getWidth() == 0) {
                return;
            }

            float range = holder.entry.max - holder.entry.min;
            float fraction = range > 0
                    ? (holder.slider.getValue() - holder.entry.min) / range
                    : 0f;
            float trackPadding = holder.slider.getTrackSidePadding();
            float trackWidth = holder.slider.getWidth() - 2f * trackPadding;
            float centerX = holder.slider.getLeft() + trackPadding +
                    fraction * trackWidth;
            float bubbleX = centerX - holder.valueBubble.getWidth() / 2f;
            bubbleX = Math.max(
                    0f,
                    Math.min(bubbleX,
                            holder.row.getWidth() - holder.valueBubble.getWidth()));
            holder.valueBubble.setX(bubbleX);
        });
    }

    private static void sendSliderValue(ViewHolder holder) {
        if (holder.entry == null) {
            return;
        }

        int value = (int) holder.slider.getValue();
        holder.entry.setValue(value);
        if (holder.lastSentValue == null || holder.lastSentValue != value) {
            holder.lastSentValue = value;
            holder.callback.accept(holder.entry.id, value);
        }
    }
}
