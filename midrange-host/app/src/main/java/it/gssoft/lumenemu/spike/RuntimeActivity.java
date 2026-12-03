// SPDX-License-Identifier: GPL-2.0-or-later
package it.gssoft.lumenemu.spike;

import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import android.text.InputFilter;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.RelativeLayout;
import android.widget.TextView;
import android.widget.Toast;

import org.libsdlgen4.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.regex.Pattern;

/**
 * SDL3 activity that runs the PS4 runtime (liblumen_android_gen4.so) in its own process.
 *
 * The class name is fixed by the runtime's JNI exports
 * (Java_it_gssoft_lumenemu_spike_RuntimeActivity_*, source/gen4/src/lumen/android_ui.cpp:355-528).
 * The on* callbacks and verifyHttpsPeer are looked up by name on the activity's class.
 */
public class RuntimeActivity extends SDLActivity {
    static final String EXTRA_ROOT = "io.github.sie9hart.ps4midrange.ROOT";
    static final String EXTRA_DATA = "io.github.sie9hart.ps4midrange.DATA";
    static final String EXTRA_WIDTH = "io.github.sie9hart.ps4midrange.WIDTH";
    static final String EXTRA_HEIGHT = "io.github.sie9hart.ps4midrange.HEIGHT";
    static final String EXTRA_DIAGNOSTICS = "io.github.sie9hart.ps4midrange.DIAGNOSTICS";
    static final String EXTRA_MODULE_POLICY = "io.github.sie9hart.ps4midrange.MODULE_POLICY";
    static final String EXTRA_ENVIRONMENT = "io.github.sie9hart.ps4midrange.ENVIRONMENT";

    static final String FAILURE_FILE = "last-session-failure.txt";

    private static final String TAG = "Ps4MidrangeRuntime";
    private static final Pattern ENV_NAME = Pattern.compile("[A-Za-z_][A-Za-z0-9_]*");
    private static final long FORCE_STOP_DELAY_MS = 8000;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private TextView progressView;
    private AlertDialog imeDialog;
    private boolean uiAttached;
    private boolean exitRequested;
    private long exitRequestedAt;

    // ---- Runtime JNI (exported by liblumen_android_gen4.so) ----
    private native void nativeAttachRuntimeUi();
    private native void nativeDetachRuntimeUi();
    private native boolean nativeImeDialogAccept(long generation, String text, int cursor);
    private native void nativeImeDialogCancel(long generation);
    private native boolean nativeRequestExit();
    // Ignored until the runtime reports input ready, and while a physical pad is connected.
    private native void nativeVirtualButton(int button, boolean pressed);
    private native void nativeVirtualAxis(int axis, int value);
    private native void nativeResetVirtualController();
    private native long nativeGetPresentedFrameCount();
    private native long nativeGetGuestFlipCount();

    private VirtualPadView padView;
    private TextView fpsView;
    private long lastFlips = -1;
    private long lastPresented;
    private long lastSampleAt;

    /** Once a second: frames the game submitted (its real frame rate) and frames shown. */
    private final Runnable fpsTick = new Runnable() {
        @Override
        public void run() {
            long now = SystemClock.uptimeMillis();
            long flips = nativeGetGuestFlipCount();
            long presented = nativeGetPresentedFrameCount();
            if (lastFlips >= 0 && now > lastSampleAt) {
                float seconds = (now - lastSampleAt) / 1000f;
                String text = String.format(java.util.Locale.ROOT, "game %.0f fps · shown %.0f",
                        (flips - lastFlips) / seconds, (presented - lastPresented) / seconds);
                fpsView.setText(text);
                Log.i(TAG, "fps " + text);
            }
            lastFlips = flips;
            lastPresented = presented;
            lastSampleAt = now;
            handler.postDelayed(this, 1000);
        }
    };

    // ---- SDL contract ----

    @Override
    protected String[] getLibraries() {
        // SDL3 is linked statically into liblumen_android_gen4.so (source/gen4/externals/CMakeLists.txt:109).
        // Its NEEDED closure inside the APK is libc++_shared.so and liblumen_android_documents.so.
        return new String[] {"c++_shared", "lumen_android_documents", "lumen_android_gen4"};
    }

    @Override
    protected String getMainFunction() {
        return "LumenAndroidGen4MainV1"; // source/gen4/src/lumen/android_main.cpp:70
    }

    @Override
    protected String[] getArguments() {
        return buildArguments(getIntent());
    }

    /**
     * argv[1..10] for LumenAndroidGen4MainV1; SDL prepends argv[0] = "app_process".
     * See android_main.cpp:72-129.
     */
    static String[] buildArguments(Intent intent) {
        return new String[] {
            stringExtra(intent, EXTRA_ROOT, ""),                         // [1] game folder (eboot.bin, sce_sys/)
            stringExtra(intent, EXTRA_DATA, ""),                         // [2] runtime data dir, outside [1]
            String.valueOf(intent.getIntExtra(EXTRA_WIDTH, 1280)),       // [3] 320..7680
            String.valueOf(intent.getIntExtra(EXTRA_HEIGHT, 720)),       // [4] 240..4320
            intent.getBooleanExtra(EXTRA_DIAGNOSTICS, false) ? "1" : "0", // [5] honoured by non-NDEBUG builds only
            "0",                                                          // [6] must be "0"
            stringExtra(intent, EXTRA_MODULE_POLICY, "eboot-only"),      // [7] eboot-only | known-system
            "",                                                           // [8] driver directory: empty = system
            "",                                                           // [9] driver name: empty = system
            "system",                                                     // [10] loader: system Vulkan driver
        };
    }

    private static String stringExtra(Intent intent, String name, String fallback) {
        String value = intent.getStringExtra(name);
        return value != null ? value : fallback;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (mBrokenLibraries || isFinishing()) {
            return;
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // The SDL thread starts later (onResume + surface), so these reach getenv() in time.
        applyEnvironment(getIntent().getStringArrayExtra(EXTRA_ENVIRONMENT));

        progressView = new TextView(this);
        progressView.setTextColor(Color.WHITE);
        progressView.setBackgroundColor(0x99000000);
        progressView.setPadding(24, 12, 24, 12);
        progressView.setGravity(Gravity.START);
        progressView.setText("Starting PS4 runtime");
        RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
        params.addRule(RelativeLayout.ALIGN_PARENT_BOTTOM);
        params.addRule(RelativeLayout.ALIGN_PARENT_START);
        mLayout.addView(progressView, params);

        padView = new VirtualPadView(this, new VirtualPadView.Sink() {
            @Override
            public void button(int index, boolean pressed) {
                nativeVirtualButton(index, pressed);
            }

            @Override
            public void axis(int axis, int value) {
                nativeVirtualAxis(axis, value);
            }
        });
        mLayout.addView(padView, new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.MATCH_PARENT));
        watchSystemBars();
        hideSystemBars();

        fpsView = new TextView(this);
        fpsView.setTextColor(Color.WHITE);
        fpsView.setBackgroundColor(0x88000000);
        fpsView.setPadding(16, 6, 16, 6);
        fpsView.setTextSize(12);
        RelativeLayout.LayoutParams fpsParams = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
        fpsParams.addRule(RelativeLayout.ALIGN_PARENT_BOTTOM);
        fpsParams.addRule(RelativeLayout.CENTER_HORIZONTAL);
        mLayout.addView(fpsView, fpsParams);
        if (hasEnvironment(getIntent().getStringArrayExtra(EXTRA_ENVIRONMENT), "SILVER_HORN_HIDE_FPS=1")) {
            fpsView.setVisibility(View.GONE);
        } else {
            handler.postDelayed(fpsTick, 1000);
        }

        nativeAttachRuntimeUi();
        uiAttached = true;
    }

    private static boolean hasEnvironment(String[] entries, String wanted) {
        if (entries != null) {
            for (String entry : entries) {
                if (entry.replace(" ", "").equals(wanted)) {
                    return true;
                }
            }
        }
        return false;
    }

    private static void applyEnvironment(String[] entries) {
        if (entries == null) {
            return;
        }
        for (String entry : entries) {
            int split = entry.indexOf('=');
            if (split <= 0) {
                continue;
            }
            String name = entry.substring(0, split).trim();
            String value = entry.substring(split + 1).trim();
            if (!ENV_NAME.matcher(name).matches()) {
                Log.w(TAG, "Ignoring environment entry " + entry);
                continue;
            }
            Log.i(TAG, "setenv " + name + "=" + value);
            SDLActivity.nativeSetenv(name, value);
        }
    }

    /**
     * SDL asks for FULL_USER for a resizable window, which overrides the manifest and leaves the
     * 16:9 picture in a portrait strip when the user's rotation is locked. PS4 output is always
     * landscape: keep either landscape side, whatever the lock says.
     */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        // SDL sets the window style around window creation; hide the system bars after it.
        handler.postDelayed(this::hideSystemBars, 300);
    }

    /**
     * Full screen through WindowInsetsController: on Android 15 the status bar came back over the
     * top of the picture with only the old SYSTEM_UI flags. A swipe shows the bars briefly.
     */
    private void hideSystemBars() {
        if (mBrokenLibraries) {
            return;
        }
        SDLActivity.setWindowStyle(true);
        Window window = getWindow();
        window.setDecorFitsSystemWindows(false);
        WindowInsetsController controller = window.getInsetsController();
        if (controller != null) {
            controller.setSystemBarsBehavior(
                    WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            controller.hide(WindowInsets.Type.systemBars());
        }
    }

    private void watchSystemBars() {
        View decor = getWindow().getDecorView();
        decor.setOnApplyWindowInsetsListener((view, insets) -> {
            // Something (SDL's window style, a system dialog) brought the bars back: hide again.
            if (insets.isVisible(WindowInsets.Type.statusBars())
                    || insets.isVisible(WindowInsets.Type.navigationBars())) {
                handler.removeCallbacks(hideBarsAgain);
                handler.postDelayed(hideBarsAgain, 2000);
            }
            return view.onApplyWindowInsets(insets);
        });
    }

    private final Runnable hideBarsAgain = this::hideSystemBars;

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (mBrokenLibraries) {
            return;
        }
        if (hasFocus) {
            hideSystemBars();
        } else if (padView != null) {
            // A finger held while the window loses focus never sends its UP.
            padView.releaseAll();
            nativeResetVirtualController();
        }
    }

    @Override
    public void onBackPressed() {
        if (mBrokenLibraries) {
            super.onBackPressed();
            return;
        }
        long now = SystemClock.uptimeMillis();
        if (exitRequested && now - exitRequestedAt < 3000) {
            forceStop("second back press");
            return;
        }
        // Cooperative stop: the runtime pushes SDL_EVENT_QUIT and RunSession returns
        // (android_ui.cpp:444-458); SDLMain then finishes this activity.
        exitRequested = true;
        exitRequestedAt = now;
        nativeRequestExit();
        Toast.makeText(this, "Stopping (press back again to force)", Toast.LENGTH_SHORT).show();
        handler.postDelayed(() -> forceStop("runtime did not stop"), FORCE_STOP_DELAY_MS);
    }

    private void forceStop(String reason) {
        Log.w(TAG, "Ending the runtime process: " + reason);
        Process.killProcess(Process.myPid());
    }

    @Override
    protected void onDestroy() {
        handler.removeCallbacksAndMessages(null);
        if (uiAttached) {
            nativeDetachRuntimeUi();
            uiAttached = false;
        }
        if (imeDialog != null) {
            imeDialog.dismiss();
            imeDialog = null;
        }
        boolean finishing = isFinishing();
        if (finishing && mSDLThread != null && mSDLThread.isAlive()) {
            // The guest is still running; SDL's own quit path would tear SDL down under it.
            forceStop("destroyed while running");
        }
        super.onDestroy();
        if (finishing) {
            // Never reuse process-lifetime guest state (android_main.cpp:64-66).
            forceStop("session finished");
        }
    }

    // ---- Callbacks from the runtime (looked up with GetMethodID on this class) ----

    /** android_main.cpp:45-55. Called on any thread right before the process exits. */
    public void onNativeSessionFailure(byte[] message, boolean graphics, String gpuName) {
        String text = new String(message, StandardCharsets.UTF_8);
        Log.e(TAG, "PS4 session failed (graphics=" + graphics + ", gpu=" + gpuName + "): " + text);
        String record = "time=" + System.currentTimeMillis() + "\n"
                + "graphics=" + graphics + "\n"
                + "gpu=" + gpuName + "\n"
                + text + "\n";
        File file = new File(getFilesDir(), FAILURE_FILE);
        try (FileOutputStream out = new FileOutputStream(file)) {
            out.write(record.getBytes(StandardCharsets.UTF_8));
            out.getFD().sync();
        } catch (IOException error) {
            Log.e(TAG, "Cannot record the failure", error);
        }
    }

    /** android_ui.cpp:162-186. */
    public void onNativeRuntimeInputReady(boolean ready) {
        runOnUiThread(() -> {
            if (ready && progressView != null) {
                progressView.setVisibility(TextView.GONE);
            }
        });
    }

    /** android_ui.cpp:188-220. */
    public void onNativeRuntimeProgress(int progressPermille, String message) {
        runOnUiThread(() -> {
            if (progressView == null) {
                return;
            }
            progressView.setText(message + " (" + (progressPermille / 10) + "%)");
            progressView.setVisibility(progressPermille >= 1000 ? TextView.GONE : TextView.VISIBLE);
        });
    }

    /**
     * android_ui.cpp:135-160. The on-screen pad shows only while no physical controller is
     * connected (the runtime ignores it then anyway); it comes back when the controller goes.
     */
    public void onNativeControllerState(boolean connected, boolean notify) {
        runOnUiThread(() -> {
            if (padView == null) {
                return;
            }
            boolean wasVisible = padView.getVisibility() == View.VISIBLE;
            if (connected && wasVisible) {
                nativeResetVirtualController();
            }
            padView.setVisibility(connected ? View.GONE : View.VISIBLE);
            if (notify && connected == wasVisible) {
                Toast.makeText(this, connected ? "Controller connected: touch controls hidden"
                        : "Controller disconnected: touch controls shown", Toast.LENGTH_SHORT).show();
            }
        });
    }

    /**
     * android_ui.cpp:288-351. A null text (generation 0) closes the dialog; otherwise the
     * guest asks for text input.
     */
    public void onNativeImeDialog(long generation, String text, String title, String placeholder,
                                  int cursor, int maxTextLength, int type, int option, int enterLabel) {
        runOnUiThread(() -> showImeDialog(generation, text, title, placeholder, cursor, maxTextLength));
    }

    private void showImeDialog(long generation, String text, String title, String placeholder,
                               int cursor, int maxTextLength) {
        if (imeDialog != null) {
            imeDialog.dismiss();
            imeDialog = null;
        }
        if (generation == 0 || text == null || isFinishing()) {
            return;
        }
        EditText field = new EditText(this);
        field.setSingleLine(false);
        if (maxTextLength > 0) {
            field.setFilters(new InputFilter[] {new InputFilter.LengthFilter(maxTextLength)});
        }
        field.setText(text);
        field.setSelection(Math.max(0, Math.min(cursor, field.length())));
        if (placeholder != null) {
            field.setHint(placeholder);
        }
        imeDialog = new AlertDialog.Builder(this)
                .setTitle(title == null || title.isEmpty() ? "Text input" : title)
                .setView(field)
                .setCancelable(false)
                .setPositiveButton(android.R.string.ok, (dialog, which) -> {
                    String value = field.getText().toString();
                    nativeImeDialogAccept(generation, value, value.length());
                })
                .setNegativeButton(android.R.string.cancel,
                        (dialog, which) -> nativeImeDialogCancel(generation))
                .create();
        imeDialog.show();
    }

    /**
     * HTTPS peer check for the runtime's TLS client
     * (source/gen4/src/core/libraries/network/android_https_trust.h:29).
     */
    public static boolean verifyHttpsPeer(byte[] hostname, byte[][] certificates) {
        return Gen4HttpsTrust.verify(hostname, certificates);
    }
}
