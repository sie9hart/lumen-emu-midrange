// SPDX-License-Identifier: GPL-2.0-or-later
package it.gssoft.lumenemu.spike;

import android.app.Activity;
import android.content.Intent;
import android.os.Environment;

import java.io.File;
import java.io.IOException;
import java.util.List;

/** Starts RuntimeActivity for a game folder; shared by the library and the advanced screen. */
final class GameLauncher {
    private GameLauncher() {
    }

    /** Returns null when the game was started, otherwise why it was not. */
    static String launch(Activity activity, File folder, boolean ebootOnly, boolean fullHd,
                         boolean diagnostics, List<String> environment) {
        if (!Environment.isExternalStorageManager()) {
            return "Grant all-files access first.";
        }
        File root;
        try {
            root = folder.getCanonicalFile();
        } catch (IOException error) {
            return "Invalid folder: " + error.getMessage();
        }
        // The same checks the runtime makes before it starts (source/gen4/src/lumen/admission.cpp:230-263).
        File sys = new File(root, "sce_sys");
        if (!new File(root, "eboot.bin").isFile() || !new File(sys, "param.sfo").isFile()) {
            return "Missing eboot.bin or sce_sys/param.sfo in " + root;
        }
        if (new File(sys, "param.json").exists()) {
            return "This folder holds PS5 content; this host runs PS4 content only.";
        }
        File modules = new File(root, "sce_module");
        boolean hasKnownModules = new File(modules, "libc.prx").isFile()
                || new File(modules, "libSceFios2.prx").isFile();
        String policy = !ebootOnly && hasKnownModules ? "known-system" : "eboot-only";

        File data = new File(activity.getFilesDir(), "ps4-data");
        if (!data.isDirectory() && !data.mkdirs()) {
            return "Cannot create " + data;
        }
        //noinspection ResultOfMethodCallIgnored
        new File(activity.getFilesDir(), RuntimeActivity.FAILURE_FILE).delete();

        Intent intent = new Intent(activity, RuntimeActivity.class)
                .putExtra(RuntimeActivity.EXTRA_ROOT, root.getPath())
                .putExtra(RuntimeActivity.EXTRA_DATA, data.getPath())
                .putExtra(RuntimeActivity.EXTRA_WIDTH, fullHd ? 1920 : 1280)
                .putExtra(RuntimeActivity.EXTRA_HEIGHT, fullHd ? 1080 : 720)
                .putExtra(RuntimeActivity.EXTRA_DIAGNOSTICS, diagnostics)
                .putExtra(RuntimeActivity.EXTRA_MODULE_POLICY, policy)
                .putExtra(RuntimeActivity.EXTRA_ENVIRONMENT, environment.toArray(new String[0]));
        activity.startActivity(intent);
        return null;
    }

    static String policyName(File root, boolean ebootOnly) {
        File modules = new File(root, "sce_module");
        boolean known = new File(modules, "libc.prx").isFile()
                || new File(modules, "libSceFios2.prx").isFile();
        return !ebootOnly && known ? "known-system" : "eboot-only";
    }
}
