package io.github.c4rl0s79.emustartnew;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Environment;
import android.provider.Settings;

import java.io.File;

// Gry leżą we wspólnej pamięci, bo prywatnego katalogu programu emulatory nie widzą. System wymaga na to zgody.
final class Storage {
    private Storage() {}

    static boolean allowed() {
        return Environment.isExternalStorageManager();
    }

    static String folder() {
        return Environment.getExternalStorageDirectory().getPath();
    }

    // Pamięć urządzenia i karty SD.
    static String roots(Context context) {
        StringBuilder out = new StringBuilder(folder());
        for (File dir : context.getExternalFilesDirs(null)) {
            int end = dir == null ? -1 : dir.getPath().indexOf("/Android/");
            String root = end < 0 ? folder() : dir.getPath().substring(0, end);
            if (!root.equals(folder())) {
                out.append('\n').append(root);
            }
        }
        return out.toString();
    }

    static void ask(Activity activity) {
        activity.runOnUiThread(() -> {
            try {
                activity.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + activity.getPackageName())));
            } catch (ActivityNotFoundException e) {
                activity.startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        });
    }
}
