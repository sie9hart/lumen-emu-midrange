// SPDX-License-Identifier: GPL-2.0-or-later
package it.gssoft.lumenemu.spike;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** Picks a game folder and starts RuntimeActivity with the runtime's launch arguments. */
public final class HostLauncherActivity extends Activity {
    private static final String PREFS = "launcher";
    private static final String KEY_FOLDER = "folder";
    private static final String KEY_EBOOT_ONLY = "ebootOnly";
    private static final String KEY_FULL_HD = "fullHd";
    private static final String KEY_DIAGNOSTICS = "diagnostics";
    private static final String KEY_ENVIRONMENT = "environment";
    /** Debug builds only: start this folder right away (adb: am start ... --es <this> <path>). */
    static final String EXTRA_AUTOSTART_FOLDER = "io.github.sie9hart.ps4midrange.AUTOSTART_FOLDER";
    /** Debug builds only: KEY=VALUE entries that replace the environment box (am start --esa). */
    static final String EXTRA_AUTOSTART_ENV = "io.github.sie9hart.ps4midrange.AUTOSTART_ENV";

    private EditText folderField;
    private CheckBox ebootOnlyBox;
    private CheckBox fullHdBox;
    private CheckBox diagnosticsBox;
    private EditText environmentField;
    private Button accessButton;
    private TextView statusView;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);

        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        column.setPadding(pad, pad, pad, pad);

        accessButton = new Button(this);
        accessButton.setText("Grant all-files access");
        accessButton.setOnClickListener(view -> openAllFilesAccessSettings());
        column.addView(accessButton);

        column.addView(label("Game folder (holds eboot.bin and sce_sys/param.sfo)"));
        folderField = new EditText(this);
        folderField.setSingleLine(true);
        folderField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        folderField.setText(prefs.getString(KEY_FOLDER, "/sdcard/"));
        column.addView(folderField);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        Button browse = new Button(this);
        browse.setText("Browse");
        browse.setOnClickListener(view -> browse(startDirectory()));
        Button start = new Button(this);
        start.setText("Start");
        start.setOnClickListener(view -> launch());
        buttons.addView(browse);
        buttons.addView(start);
        column.addView(buttons);

        ebootOnlyBox = checkBox("Load only eboot.bin (ignore sce_module)",
                prefs.getBoolean(KEY_EBOOT_ONLY, false));
        fullHdBox = checkBox("Output 1920x1080 (default 1280x720)",
                prefs.getBoolean(KEY_FULL_HD, false));
        diagnosticsBox = checkBox("Native diagnostics (Debug native builds only)",
                prefs.getBoolean(KEY_DIAGNOSTICS, false));
        column.addView(ebootOnlyBox);
        column.addView(fullHdBox);
        column.addView(diagnosticsBox);

        column.addView(label("Extra environment, one KEY=VALUE per line"));
        environmentField = new EditText(this);
        environmentField.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        environmentField.setMinLines(2);
        environmentField.setText(prefs.getString(KEY_ENVIRONMENT, ""));
        column.addView(environmentField);

        statusView = new TextView(this);
        statusView.setTextIsSelectable(true);
        statusView.setPadding(0, pad, 0, 0);
        column.addView(statusView);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(column);
        setContentView(scroll);
        // Only on a fresh start: when the runtime process dies, Android recreates this activity
        // with the same intent, and starting again would loop crash -> relaunch.
        if (savedInstanceState == null) {
            autoStart(getIntent());
        }
    }

    /** Lets a test run start a folder from adb without tapping through the launcher. */
    private void autoStart(Intent intent) {
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0 || intent == null) {
            return;
        }
        String folder = intent.getStringExtra(EXTRA_AUTOSTART_FOLDER);
        if (folder == null || folder.trim().isEmpty()) {
            return;
        }
        // Consume the request so a recreated or re-delivered intent cannot start it twice.
        intent.removeExtra(EXTRA_AUTOSTART_FOLDER);
        setIntent(intent);
        folderField.setText(folder.trim());
        String[] environment = intent.getStringArrayExtra(EXTRA_AUTOSTART_ENV);
        if (environment != null) {
            environmentField.setText(String.join("\n", environment));
        }
        launch();
    }

    @Override
    protected void onResume() {
        super.onResume();
        accessButton.setVisibility(
                Environment.isExternalStorageManager() ? View.GONE : View.VISIBLE);
        File failure = new File(getFilesDir(), RuntimeActivity.FAILURE_FILE);
        if (failure.isFile()) {
            try {
                String text = new String(Files.readAllBytes(failure.toPath()), StandardCharsets.UTF_8);
                statusView.setText("Last session failed:\n" + text);
            } catch (IOException error) {
                statusView.setText("Last session failed (record unreadable).");
            }
        }
    }

    private TextView label(String text) {
        TextView view = new TextView(this);
        view.setText(text);
        return view;
    }

    private CheckBox checkBox(String text, boolean checked) {
        CheckBox box = new CheckBox(this);
        box.setText(text);
        box.setChecked(checked);
        return box;
    }

    private void openAllFilesAccessSettings() {
        Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                Uri.parse("package:" + getPackageName()));
        try {
            startActivity(intent);
        } catch (RuntimeException error) {
            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    private File startDirectory() {
        File current = new File(folderField.getText().toString().trim());
        while (current != null && !current.isDirectory()) {
            current = current.getParentFile();
        }
        return current != null ? current : Environment.getExternalStorageDirectory();
    }

    /** A small folder browser; tapping a folder opens it. */
    private void browse(File directory) {
        if (!Environment.isExternalStorageManager()) {
            statusView.setText("Grant all-files access first.");
            return;
        }
        File[] children = directory.listFiles(File::isDirectory);
        List<File> folders = new ArrayList<>();
        if (children != null) {
            folders.addAll(Arrays.asList(children));
        }
        folders.sort((a, b) -> a.getName().compareToIgnoreCase(b.getName()));
        final File parent = directory.getParentFile();
        List<String> names = new ArrayList<>();
        if (parent != null) {
            names.add("..");
        }
        for (File folder : folders) {
            names.add(new File(folder, "eboot.bin").isFile()
                    ? folder.getName() + "   [eboot.bin]" : folder.getName() + "/");
        }
        new AlertDialog.Builder(this)
                .setTitle(directory.getPath())
                .setItems(names.toArray(new String[0]), (dialog, which) -> {
                    int index = parent != null ? which - 1 : which;
                    browse(index < 0 ? parent : folders.get(index));
                })
                .setPositiveButton("Use this folder",
                        (dialog, which) -> folderField.setText(directory.getPath()))
                .setNegativeButton(android.R.string.cancel, null)
                .show();
    }

    private void launch() {
        if (!Environment.isExternalStorageManager()) {
            statusView.setText("Grant all-files access first.");
            return;
        }
        File root;
        try {
            root = new File(folderField.getText().toString().trim()).getCanonicalFile();
        } catch (IOException error) {
            statusView.setText("Invalid folder: " + error.getMessage());
            return;
        }
        // The same checks the runtime makes before it starts (source/gen4/src/lumen/admission.cpp:230-263).
        File sys = new File(root, "sce_sys");
        if (!new File(root, "eboot.bin").isFile() || !new File(sys, "param.sfo").isFile()) {
            statusView.setText("Missing eboot.bin or sce_sys/param.sfo in " + root);
            return;
        }
        if (new File(sys, "param.json").exists()) {
            statusView.setText("This folder holds PS5 content; this host runs PS4 content only.");
            return;
        }
        File modules = new File(root, "sce_module");
        boolean hasKnownModules = new File(modules, "libc.prx").isFile()
                || new File(modules, "libSceFios2.prx").isFile();
        String policy = !ebootOnlyBox.isChecked() && hasKnownModules ? "known-system" : "eboot-only";

        File data = new File(getFilesDir(), "ps4-data");
        if (!data.isDirectory() && !data.mkdirs()) {
            statusView.setText("Cannot create " + data);
            return;
        }

        List<String> environment = new ArrayList<>();
        for (String line : environmentField.getText().toString().split("\n")) {
            if (!line.trim().isEmpty()) {
                environment.add(line.trim());
            }
        }

        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                .putString(KEY_FOLDER, root.getPath())
                .putBoolean(KEY_EBOOT_ONLY, ebootOnlyBox.isChecked())
                .putBoolean(KEY_FULL_HD, fullHdBox.isChecked())
                .putBoolean(KEY_DIAGNOSTICS, diagnosticsBox.isChecked())
                .putString(KEY_ENVIRONMENT, environmentField.getText().toString())
                .apply();
        //noinspection ResultOfMethodCallIgnored
        new File(getFilesDir(), RuntimeActivity.FAILURE_FILE).delete();

        Intent intent = new Intent(this, RuntimeActivity.class)
                .putExtra(RuntimeActivity.EXTRA_ROOT, root.getPath())
                .putExtra(RuntimeActivity.EXTRA_DATA, data.getPath())
                .putExtra(RuntimeActivity.EXTRA_WIDTH, fullHdBox.isChecked() ? 1920 : 1280)
                .putExtra(RuntimeActivity.EXTRA_HEIGHT, fullHdBox.isChecked() ? 1080 : 720)
                .putExtra(RuntimeActivity.EXTRA_DIAGNOSTICS, diagnosticsBox.isChecked())
                .putExtra(RuntimeActivity.EXTRA_MODULE_POLICY, policy)
                .putExtra(RuntimeActivity.EXTRA_ENVIRONMENT, environment.toArray(new String[0]));
        statusView.setText("Starting " + root + " (" + policy + ")");
        startActivity(intent);
    }
}
