package dev.imaterial.cornelia.eris.bridge;

import android.app.Activity;
import android.app.Application;
import android.graphics.BitmapFactory;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.Base64;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.lang.ref.WeakReference;
import java.nio.charset.StandardCharsets;

/** One foreground confirmation per process. Never add a window or retain the game Activity. */
final class ErisBootToast implements Application.ActivityLifecycleCallbacks {
    private final Application app;
    private final boolean loaded;
    private volatile String version = "";
    private boolean consumed;

    private ErisBootToast(Application app, boolean loaded) {
        this.app = app;
        this.loaded = loaded;
    }

    static void schedule(Application app, boolean loaded, String primaryDir) {
        ErisBootToast callback = new ErisBootToast(app, loaded);
        app.registerActivityLifecycleCallbacks(callback);
        if (loaded && !TextUtils.isEmpty(primaryDir)) {
            Thread reader = new Thread(() -> callback.readVersion(primaryDir), "ErisPackVersion");
            reader.setDaemon(true);
            reader.start();
        }
    }

    private void readVersion(String dir) {
        try (FileInputStream input = new FileInputStream(new File(dir, "translations/installed-state.json"))) {
            byte[] data = new byte[4096];
            int size = 0;
            while (size < data.length) {
                int n = input.read(data, size, data.length - size);
                if (n <= 0) break;
                size += n;
            }
            Object value = new JSONObject(new String(data, 0, size, StandardCharsets.UTF_8)).opt("version");
            if (value instanceof String && ((String) value).matches("[A-Za-z0-9._+-]{1,32}")) {
                version = (String) value;
            }
        } catch (Throwable ignored) {
            // The pack is optional. A missing, late or malformed version never delays the pill.
        }
    }

    @Override public void onActivityResumed(Activity activity) {
        if (consumed) return;
        consumed = true;
        try {
            app.unregisterActivityLifecycleCallbacks(this);
            WeakReference<Activity> owner = new WeakReference<>(activity);
            // A plain Handler.post can run before the first traversal attaches the window.
            // View.post also queues the callback when decor is not yet attached.
            if (!activity.getWindow().getDecorView().post(() -> show(owner.get()))) fallback();
        } catch (Throwable ignored) {
            fallback();
        }
    }

    private String message() {
        if (!loaded) return "liberis.so failed to load";
        String current = version;
        return current.isEmpty() ? "liberis.so loaded" : "liberis.so loaded · " + current;
    }

    private void fallback() {
        try {
            Toast.makeText(app, message(), Toast.LENGTH_SHORT).show();
        } catch (Throwable ignored) {
            // Cosmetic only.
        }
    }

    @SuppressWarnings("deprecation")
    private void show(Activity activity) {
        LinearLayout pill = null;
        try {
            if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
            View decor = activity.getWindow().getDecorView();
            if (!(decor instanceof FrameLayout) || !decor.isAttachedToWindow()) {
                fallback();
                return;
            }
            float density = decor.getResources().getDisplayMetrics().density;
            int pad = Math.round(8 * density);
            pill = new LinearLayout(activity);
            pill.setGravity(Gravity.CENTER_VERTICAL);
            pill.setPadding(pad, pad, 2 * pad, pad);
            pill.setClickable(false);
            pill.setFocusable(false);
            pill.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
            pill.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
            GradientDrawable background = new GradientDrawable();
            background.setCornerRadius(24 * density);
            background.setColor(loaded ? 0xE61E1833 : 0xE6491422);
            background.setStroke(Math.max(1, Math.round(density)), loaded ? 0x80A78BFA : 0xFFF87171);
            pill.setBackground(background);

            byte[] bytes = Base64.decode(CHIBI_PNG, Base64.DEFAULT);
            ImageView icon = new ImageView(activity);
            icon.setImageBitmap(BitmapFactory.decodeByteArray(bytes, 0, bytes.length));
            GradientDrawable circle = new GradientDrawable();
            circle.setShape(GradientDrawable.OVAL);
            circle.setColor(0xFF463361);
            icon.setBackground(circle);
            icon.setClipToOutline(true);
            int side = Math.round(24 * density);
            pill.addView(icon, side, side);

            TextView label = new TextView(activity);
            label.setPadding(pad, 0, 0, 0);
            label.setText(message());
            label.setTextSize(13);
            label.setTextColor(0xFFF8EFFF);
            label.setSingleLine();
            label.setEllipsize(TextUtils.TruncateAt.END);
            pill.addView(label);

            WindowInsets insets = decor.getRootWindowInsets();
            FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                    Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
            params.setMargins(2 * pad, 0, 2 * pad,
                    6 * pad + (insets == null ? 0 : insets.getSystemWindowInsetBottom()));
            pill.setAlpha(0f);
            ((FrameLayout) decor).addView(pill, params);
            pill.animate().alpha(1f).setDuration(220).start();
            // Independent removal also covers cancelled animations and detached windows.
            WeakReference<View> ref = new WeakReference<>(pill);
            Handler handler = new Handler(Looper.getMainLooper());
            handler.postDelayed(() -> fade(ref.get()), 3020);
            handler.postDelayed(() -> remove(ref.get()), 3320);
        } catch (Throwable ignored) {
            remove(pill);
            fallback();
        }
    }

    private static void fade(View pill) {
        try {
            if (pill != null && pill.isAttachedToWindow()) pill.animate().alpha(0f).setDuration(300).start();
        } catch (Throwable ignored) {
            remove(pill);
        }
    }

    private static void remove(View pill) {
        try {
            if (pill != null && pill.getParent() instanceof ViewGroup) {
                ((ViewGroup) pill.getParent()).removeView(pill);
            }
        } catch (Throwable ignored) {
            // Window already gone.
        }
    }

    @Override public void onActivityCreated(Activity activity, Bundle state) {}
    @Override public void onActivityStarted(Activity activity) {}
    @Override public void onActivityPaused(Activity activity) {}
    @Override public void onActivityStopped(Activity activity) {}
    @Override public void onActivitySaveInstanceState(Activity activity, Bundle state) {}
    @Override public void onActivityDestroyed(Activity activity) {}

    // docs/design/fav_push_notif_129001.png, downsampled to 48 x 48 for the resource-free DEX.
    private static final String CHIBI_PNG =
            "iVBORw0KGgoAAAANSUhEUgAAADAAAAAwCAYAAABXAvmHAAAAAXNSR0IArs4c6QAAAARnQU1BAACx" +
            "jwv8YQUAAAAJcEhZcwAADsMAAA7DAcdvqGQAABnBSURBVGhDjZrnUxxZmq/5Y27EvRH3xn7Z2Jkd" +
            "0zu902N6pnt2e3amZ6d9q1tthJDBeydAwgkjJITwTjghrCSchIeiKMpSnvJFVQGVeG+fG5mo1WYm" +
            "5t4PvyiyMrPy95zznvecfA8hISEhIQe+4P86Wt9qPAiue/eWhMDesuD7RgfCmm9zOeDTVkwEVkrs" +
            "Kyv37SsrpeefwTLHiiZ5dsWWbVoJlr38/v9Dyy/v/+a3xHsdeeYVRax2RZmgW9HE6lcm0kaXVhwO" +
            "3/Hmpm9v6aWfJcG/v7IaON3efbIfCL4ueg85CAb/59Ha9grA2cYOZ+vbnG18ox3Y38XWq0a442Cr" +
            "ysdmhVfSTo0f0w0lhlQDW5U+NivPv/+HennNRoWX1TLP+fHL77arF/HedqBLMmNItaCPs6IskHGw" +
            "KsDO/nc8bcPxGcdbu6cHK6u/D9n1B1s5g93ACntLwW8VCHK8sYFTpsOWq2atzM3KfbuktQo35psK" +
            "psKn8d9xIDxwsFx6fu4f6ZtrgmV2/CU2nPlW6e9vzq+WO1i4ZWIuTocmSY/iugbFg3EONgT2l4RX" +
            "3kSvHJyIHrUhe/6g/2x9SzL8Xe0vC2z6fRhKZazedb16SLDMSeCeicnwESxZFumhS/fsLBYvfM/M" +
            "DyWe892xSdeKx8IDJ7YcI5Yso9QA31y3UenGkmVGGa9Dm2hg6toM9lENJxsb3/N3urbJXmBlNWTf" +
            "H/Szusm+f+V7Ol5fxz6sxpU3z1r5twDrFW7m06eQRynxl4i94cSRZ8Z/5/8N4C9ZwJlvlgwHy0Rw" +
            "K7Loaey5VqkhxOss+Wq8RQtY0hdQJ86jjjEguznGTsDHwVLwlb+z1U12/UtCyL5v2Yewwb5v+ZUO" +
            "/CvsBvwYK2Ssl3pYLrVJEh8auGdmOnIMU8a5kcDdBebT5gh+pxX/kYwZ6lehJDaGLk3GdOQs/jt2" +
            "dqp9NHxVT8KbabR/9QRj6gK6ZCPT1+RSY56srb3yeCZssLe4FAzZX1z2Edxgf3H5lY5XVvEpjbgK" +
            "dWxULlJ+oRxXgZHNKi/WbAVTEXLcBQtsVLmx3FQznz4rjYsfmv2hxJ6cTxfvPYcXw8hbbGDs2qjU" +
            "INtVi8xny0l6O4nQ169T/Jda5pMtqKP1zJVMcii8bOTFZc5WNtjzigDeJR8r6+x7l17pWBBw9CgJ" +
            "FC3wMKyeyF/HMB43ym6tH03yFJpEA0v3bKxXulEmiiGgY/WB828M/1AipDFDjuWmltXy8+u3q32o" +
            "E6fRJZpZu7+ItUBF1p+ySH47jQ9+dJGGC90spLmQJUwTNFk5EsPIu8TZ8jp7nkAwZN8T8LG8xr4n" +
            "IOlwcZk9nw97tYqHXzQQ//sE4n+XSNXHDezXBJiOGmE2UclGpUdKh7OxkwRKLKw+sCOUncd68O+Y" +
            "F7Va7mIhW4UuTcFW1aJ0vzF/jvZLTTR80sJcioLVcjc57+aQ+U4WX7wWSuLv8piJUTMTrmBxWM9J" +
            "UJB8ni2tsecWAVwBH0tr7Lv9nPiXOQksEdQa0GfJuPH2TZLeSuHaG5E8ufyC6ZRRcv58k8w/Z9AU" +
            "Vo/3jgVZzDiCmD3KHaw9cPwNyCuViQBO3AU69KkKlsrs1F+qIfWdVBLeSib6t7FE/SaOvqgnDEQO" +
            "kPlOBtd/FUH0rzPpujTA1Z/GMFDcBZsbktezwBp7rkAw5MDp9xEQOPUv41NZqMvuozSxi4prPcT9" +
            "Po3wN6Kp+qiV2k9buPLGdeJ/l0Tq2+kkvpVIzJsJNH32kO1KN9vVTrYqHGyWO74H812tVzhZuWdm" +
            "LmGSexdKCf9VFMlvpZH+HxkkvpVC6GtX+ORnoRT/dxkZb98k7N+juPyLRDSJZlJ+n8VHP/0C67iK" +
            "0yUB/AL7Tr8I4JN6YM/h5mH+CGkXe0j4pJ3kS11EvVfC5Z9HkPF2MUlvFhD7RjrX34iUWiv+zXSa" +
            "L3RgTlNy2Oxlr8nJTrmDnSoH25UOtiodbNeef26KYBUOtiucrD0wo0meJHDfzFzGOKWflBL923hC" +
            "/+064X8s4vq7NXz1+1yS/1hC2u+K+PLn0bR90U/5hw/50//+kDtRd2B1HXxB9h2LwZADx6I0iBdn" +
            "DaRe7KQgapjMS10kfvyIy+/k8+WPI7l7oYuK5Bmyv+gi779qKH+/ldkkFd48K6asWU67Fznu83DQ" +
            "5Ga3+hxiv83FQbuL/Ucutqsc7NQ42G92sdVuZT5xitMeP2ePAuzVeHEW6ai52ETqpQ7iP2wi+v06" +
            "si494dYfy4j8VQKf/fQqkb9K5fOfXCb8P2PZtXkgsMq+3RsMObB7fSLNsXuRptxeEj9vJ+ViB5F/" +
            "qeOrtwrJ+vIx9xJekPxZG9f+2kjpxx14c5zs1npx5Mxjvalgr8nN0QsPh4/d7NY62K1xcNDl5rDT" +
            "xcmwl916B3sNTo67PGy0mtHGT3LQ7GGz2s5mpYOTxmVGogfJDOsg7oOHxH/QROR7TXz0ehzxb8Zy" +
            "6RfX+eBfvuTizy7z8b98jbp3HFa32Ld5giEHCx4fnmWOHIucLvpoud3NlT+Xc/VPpWSE9pIf8Zzc" +
            "632kXGgl8ZMWot5vZDZ1hv26RezZOqxZCoQyB3vtTnYrz1ta1G69U2r9vWYnm+U2CeygwcXy3Xl0" +
            "SVMcNHgIlBhYLbdJywdN4hjpnzUS92kHl9+p4KN/z+TrX8YQ97tYrv0ygYoPuyWI9398kflnU0hz" +
            "14I7GHJodflwL3Fo9YBvhZxL2bz7T5+Q8Jt8CiNekBbaTcz7zYT94S6pX3dy4+sutBkKdmo8OPP0" +
            "EoC3wMhWrZ3tuvO4/0Y79Q526sQBvSD1wmGzB0+BEm3iOIctizjz5giWWVm5v4Dlxiwtl7vIvdzF" +
            "rY9aKP/gIUXv3uPWf96h7P1G5LFa0n5bREXKPcknriUOrK5gyKHZ6RMPjixucPkoCSviymuR9F4e" +
            "o+fqOEXvPSL+3Vquf1hHzIc19IUNsVRsZ63SIa2TDGkT2LOVbFQtSIa36+3fqsHOVq0NoczCbqOD" +
            "w1Yvpsxx5pNHOWxbxHZLTvCBFf9dPaYbs5hSFQTvW1kpXWD9gZvVMi/mDAu33skn+e1krr4WR8y7" +
            "iRyJY8C9xIHlGwCHnyOzizOXj8qYUi79axytoe2UflLCw0+7GLgmo+lSP91f9rCQbsJ3x8pqhQ1X" +
            "vpr5tAHsN5WsVpjZaXSw02B/pd2HdjaqrKyWmdltcnDU5kWb2o8tZ5Kj1kX0Gf2sPDDiKVJjyVRg" +
            "SJOzXedhvdLBaoWdVTFzVXmZSZCT9FYaEb+O4dOffc3ihBq8KxwYHcGQQ6PDh93HodEB7gBTD/v4" +
            "9EdXSH47RcrTfRFP2a0O4LttZSZiFFOaXlpFeovVuAsUmG734sxSsVw6z36zUzItqcnOQasY81rW" +
            "yo3stzg5afUxn9WDUKHhuMWHu7aTpQolrlwVC1lzmG7MsFXrlswL5XaC4vxRLk6Si5S+X070b+K4" +
            "9Pp1XMOKcwCDPRhyaLD7sC1yaLBzanEjyHRcfuMaYa+Hc/2XsZiyNezUelircCCPHsGSrpO62V0o" +
            "w3tXhuF+C5a0GRzZ0xw+crPXbJe032znoM2JO1fGTv0C200LuEqU9EVUocsfQ3VzhKHiMgy3BzAm" +
            "TWLLnMOaNcN2vZu1ynPjwoPzGXyr2os8cYaIX8by+WuhuJ7PIiaeA70tGHI0b/Nh9XI0b+PU6ORA" +
            "Zab4vTI+/3E4j7/qZKfGJ7XIZrULTeI45nQV7mI1s2m9jKW205xSwFRML/Kkx6zVWzhsdXDQKra+" +
            "GEYW3LcmOWn3EKycx1o4jqKoGaHCiq3sBZbpp2ju9CGP6USbPIkha5KtehfrVWL4vOwFaQniYLnE" +
            "TeuFXlL+K5O1GR1S1OgWgiFHOpsPi5cjnY1Tg4N1mYbxuCmeX57Glq1is+a8S7fqXGhSxphLHMda" +
            "OIUu6ymB1gFOlzT4ChU465+w3WDi+JGLwzY7h812gndVLBUqJJjlYjXLDRP4Hw9yVGtjc6gfCLDe" +
            "M8ty8xD2FAXWW9NsN7hYrxaTxEvj98XXzgXpZciQZGMsYYwdtR6x0Q+1IoDW6sPs5khr5VRvZ3VS" +
            "hSJpBnnULAu5c2xUu6VcvVblwJo9w0LKHOvNKnyVz9mdHmbNNIL37gArPUMstY5z3Ozm6JGdw/oF" +
            "vLcm2a23EHygZqlQibWhDeu9F3RcL+d+bi7NNc00RhXRkX8fV5oMZ56c3YfubwEqxBcoE0ulFmk1" +
            "O59sYix6jLUp1TmAxhoMOVJbfBhdHKktnM7bWB1XIk+QMRMpx56nYqPaJf2Y8MDGUqkeS+IkfSl1" +
            "VHyaTezVRK5eTuXqH6Iw33vMpm6C1TI1px0eVovVeG5OsFWpx545RrBpEktbL40Xinn9X//CP/3o" +
            "r7z2849486fv85P/8Vs63qvClTcjAWyIAFUihBPfHT3+EpP08mNIMzMVPUVQHMQWD4cqSzDkWGX2" +
            "YXByrDJzpltgdUSBPF6GPEqO4yXARo2DxWIDe/VuOj6q5M//57+58vbX/PO/fcgf/nqdn/zqAvl/" +
            "jOZ0cY6V3lmOah0YErtxZoxgLxrAljfArlmOpqmXgFFLTnEVYVmlXMkqJbewCo9mkpq/5vHiy1ZW" +
            "K61s1jgkgPVKJ54iLYt3DKxWODHdMDMVIWOpbwYsbo6UpmDI8ZzZh87B8ZwJtFaCg3LkcXIJwJ6n" +
            "lgDE+HcXajDcmOD2GzdoKyxFWFwgJus+scW1hKbe4UX7U04cKnadBlZuz2HN7cHfNYi98Slro8Ow" +
            "5+Z0yw2sMj74nLbWbopKatGrlRyuexm/WYcpZVgyv14lhqwIID5XjbdYz2qFC3OmmalwOd7OyXMA" +
            "hTEYcqww+tDaOVYYQWPF3zOFKlHJbLQce+45gNgDK/ctqFNGMeYM019ay9GaH8XUBK2Nj9HKpjhc" +
            "d8KOl5N1O66CYdYH+iGoYWl4GAQTbC3CphvWHLDrgTUbCFbYtHG0bsc/PoQ24SkbVU7WvgPgLFDh" +
            "KZ5nrcKF9aaZqesKXC3jYHZxNGsIhhzLDT7UNo7lBtCYcTaPoUvRMRszIxW0RAAxrW3XudElj+O6" +
            "PYsgn4Idh/Rw1hZgyw4bDthwcbruxlH3lFP7NKw5OVkRz3tgww3rLlizg2CBoOlcK0bYdrFjmUCe" +
            "1MxGuTjmbNK4WxMBbqvwFJ0DiEUveYQO/d0RMNo4mtEHQ05m9D5UC5zM6EFjQn/vOYYUA4q4lyFU" +
            "dT6It+qdePI0TEf24GmbgB0rBM3nrSt+ri7AhpOToJMd4yys22DTC5svzX8P4OW90v2Wc3CfHHNZ" +
            "D8E7Yvb5LoDyFYAt24Qiep7xuGegNHAiFwFk8z6UVk5keunL5/HNKOImUSeqcOSrWRcBquznYVRi" +
            "YfxWHXM5vWxadLDjOje+KvaE/dygGCbbnnPj3zUvyQViqIlh9I3EY/GcbwZ33RCB22KR6yVAxfcB" +
            "7DlmlHHzdFxoZHNAwZk4Bk6mdD4UFs5m9OyNKBmIacCSp0AVr8Seq3oFILZK8J4NTXE1hrYW5IUd" +
            "cOA/NywaF829MuqRjJ0JYi/8EOIHenl+W9+H6mYrrhwDQrlNWgcJ5WLVT4m78BzAkWdBHW9i8FoH" +
            "9ppBzlQiwITWx6wZ5HoC7ZM8T2zAWaJEGa9iIUcpAaxXiaXABfzFVjQ51SxNNmJs7UVd18mZBPED" +
            "k5sejpetHPkMsOX9W9PflXh+18Fc+R2mwx9hylBIS/XzaqATW+4crtvnAM58C6o4I5PxfSjyHnEi" +
            "04kAGh9yEyj0mMsGUOQ/xntfjSpehfXW3HkPVDpYKbPizFUzFv6YvrActt1zOCYn8KtmOdtZ/Ftj" +
            "fzeE/o72/OxZh3lysRJd6hSa5HEpcYglS7HcuJAzhzP/HMBTYEUZa0R1Yxx5djPrT6eDIafjGh8y" +
            "E8zMo8ztxl7Th/vuHKp4tVRCF6tv52tzO8b0ScYjBnn+2ThTmU2An+M1N2dSCP3A/PZLKDED7Qf+" +
            "PsyOn7PNeWZzGui78AxdxrhUsdiq9bBYbMFTYMGaPYcjTycBeIusqOONqNKn0RZ3sFDZFww5HVX7" +
            "mDZyOq5mJrOdYOcIzjuzqBM0mDJnJQBxVSiGkT5tkv5LPYyEy+j5sAv5/RZpQYbYA+vfmj8W7Gw5" +
            "tdI4OFq24lONcSim0+9C7PjhwIbqfgOjX4/x4voQ2rQx9NJLjRd3gQFHnh7zzTlsud8BSDAymzCN" +
            "q26A2ey2YMjpiMqHzMBevxxZRht7Q9M4imfQJeukksmaCPBA3JwwY8qQ0XnhEUPh0/SHDdP1QQfK" +
            "8i5OD1yw7z+H2PKyG7CwMNLDrlHBumoC+2Q/R4L9W4C9AMebCyjv1dP/+RDTcWpGowZRJ41hz9VK" +
            "K2Cx3ir+bcxUsJCtlSa1xWIRwIAseobgo1Em05qDIafDcxKA0D6GKvcRxyNyCUCfOn8OUOGW6N0F" +
            "WixZMpo/aGQwQk7/tRH6wkZ4duEF47fa2QoY4Gzl2xA6EMuUNk6XbHC48q35g2X2/XosTXd59mUj" +
            "wxFqRqJnkCeNMnT5MYt3TFLV25ylxpmnlSrf1ltaqXjsKbRKhWVZ5CxrjydQ5rQHQ05fiABGvHUD" +
            "mO91cTp8DmBM178CEFeCjjwNlqwZWj5ppi98loHwCXrDhhiKnOXJ5xM8udyKbWSIMzHed33nqVWM" +
            "/29mYTHbHCyxbZzE0/CApb5mBqL7GYhQ8iJqirnkER592iLtP2xUedCnzbFYZECdPIP5publjo5Z" +
            "2nqaiVKx0jiOu6ZfCDl7rvAxY8R2vxtn5RNOnstwFM1gzjRgfgkgbgt5Cs2YM2cYujZIZ9gkg5Ey" +
            "eq4851n4DE+vy+j6XMGLqFL8g4/YderhcBm2X6bQgyVON5ysjnbjrS3jbG6IDUUfPaFD9EVpGYwc" +
            "ZzpmkLqPO3EWaNmo8qJJlrN0z8Jc4jSmTI0UBZYsk7RrMxulxVM+xlb3iBByNjArAcwXthF4OMhh" +
            "3yTOIjmWTHEAKSQAMSOIe2DGjFlkMcM0f/GCweg5eq68oOeaXFL9xRe0pVZxqO9HeNKCMPyMo2Wb" +
            "FO+7JhmB9lr8jTUczgxief6Yu4lppH2QS0+EhoGI5/Rf6af+4hCGrBlWH3iZi5+S3ovlsZPSro64" +
            "pDFl6KW9s7kYPdbCEU6eTwdDzvrlPqYNqPOaWGt7wW7PGM7iOcyZ8+fzQKVHyghiJjDf1CKL6qP9" +
            "6yGexWh4cn2Ux1flPAnXcuPjYkI/u0L7nbuwpATNEOv97Sx1t7DaVsfu826wTGJ61kb4hUjiw1LI" +
            "//I+XeFq+q/08Dh0mKbL0yjTJlgsdDAXP8lmlZvpqHEMN9RsVnsw3FChiFVLk5n+1iinQ1MvASbm" +
            "Ud5qYK9znM2OYVxFKkyZWhZyVC8B9BgzxHdWPY8uNDNwbYCOcBX9UZO0XZHRFaGm5dIItyPyiQ9N" +
            "4Mm9Eiab69iYG+DMNIZjqIOnZaW0FN4mJTSGkvQHNBQ2UHWphZ7rs/SHdtIZqaQpTM5k/CjmDBPa" +
            "1Gm2ahaZjBxDf0PFVo0XU5YCWdQsmkQLmvQJDp6OBUPO+mZ8jGmZzazjsGeS9bYXuIu06G8opeW0" +
            "uGPiKzFhuKFAn6Gi+kIfTy538ihskpEEFW1XJuiOMlD/+TMac2rJTSok6stErn0ay/2UW8jb60m6" +
            "mkL0l8lkRd+mMPUunZU9VBbUUhZbQduFVvoixnmWaKL1upKnV4akVYDl5ixbNT4mwkfRp6ukHSGx" +
            "QacjptClWKXBvdE+FAw5eybzM6JBkVnH8ZMphIeDeO8Y0KbOYLmlkkb/cqmV+VQ5sthJHl6W8Shs" +
            "iIefNTOaYqI7fIL2K3oaI5vpb++jo6qL+qJmGu+2EBuWSlxYMpmxt+mq6qXmdiNPGp4x0DqEQWFi" +
            "5vEIte9WMJRq51migcfROtq/GmQmcgqnuBKu9DJ2bYT5NJW0PeXMm5dCSpdikV66Vhr6gyFnT2XL" +
            "vFChzGzk5MkkK3UD+O6IXSjDfFPJ0l1xc3oBTdL55NVyTU5nrJHaT5vpvTrMeOI89aGPqMmtxK6z" +
            "ox5T03C3jd6mAW7nVRKfVETDg8dUFzYhG5RjUZgxz5qwzdt5lt1KVfgDnidp6U9coDdhgfZLw0xc" +
            "G8JXYsRfYmX8+ijaFJVUlbDlzjMdPYImyYQqUYe3/NmqCPCcSSNzGQ856ZkgUD2Ar8SK7sYUpptz" +
            "Uvr0FpnQJU/R+cVzHkUY6IjQ0R6h4dZ/FBD3pzha7jZSW/CQ1rLH1N9ppru+j7bGbq6lVvNpYjP3" +
            "ShrpfThEeX4dPfVP6XnYR09JO+VXi+nvHCL7ciYRHyQT/14hTReHmY4aYLHYhLfQzET4GOokFf67" +
            "ZqlRlUkTyGPVmNLtzOf2OkLOns3+gudKrLlPoVfGavUogQIb86mT2LI1LJU4cecbWchU0vl5K10J" +
            "vfQWDzL8cJzB1hckhaVyI+oW9zLK6G14RtAj8KS9j8S4XELzx/hLromrMQW01z9F1ienq+4pdXn1" +
            "5F9IozKvjszYHFIiMumo7aS35Rn3Q8vRJU3gyDGwWeFjOmISXdI8aw+cDF3uljypYjX48gSm44e/" +
            "kv5j5ezZxB/mbzxT+Ct6BfO9+lV9dZMwk9YtGNLnBF+xXZhPUwjahElhrrRG2LH0C46RbmH00RNh" +
            "zb8uPK7vEtJjM4WCzCIhL/228LCiSSi4dVd43DggFA2vCB8+CAjZhU+F6NAk4XFNt/C05ZmQ9kW8" +
            "EPFZtHD9YowQ9km4MNYzLpimDYJBYRb6H3QJyvhxQZsyK6xVeIQXoc8FRaxKCJY5hZYP6wVdumx1" +
            "NnbGNJ9uDRW9/1+VTfqJWYuvZwAAAABJRU5ErkJggg==";
}
