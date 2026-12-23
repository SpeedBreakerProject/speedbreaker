// SpeedBreaker for Android. GPL-3.0-or-later (see COPYING).
//
// SDL's activity, with the game's libmain.so. In a debuggable (test) build
// only, the command line comes from the launching intent:
// `adb shell am start -n local.speedbreaker.android.test/local.speedbreaker.android.SpeedBreakerActivity
// --es args "--verify /storage/emulated/0/Android/data/local.speedbreaker.android.test/files/game"`
// runs one of the installer's commands (install/install_cli.h) instead of the
// game; its output is in logcat (tag SpeedBreaker). (The class keeps this
// Java package whatever the app's package is: scripts/android/build_apk.sh.)
package local.speedbreaker.android;

import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.pm.ApplicationInfo;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.MediaStore;
import android.system.Os;
import android.util.Log;
import android.view.WindowManager;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.io.OutputStream;
import org.libsdl.app.SDLActivity;

public class SpeedBreakerActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    // The activity is exported (the launcher starts it), so any app can start
    // it with any extras: a build that isn't debuggable (a release) ignores
    // the "args" extra and always starts the game.
    @Override
    protected String[] getArguments() {
        String args = null;
        try {
            args = getIntent() != null ? getIntent().getStringExtra("args") : null;
        } catch (RuntimeException e) {  // extras that don't unparcel
            Log.w("SpeedBreaker", "the launching intent's extras: " + e);
        }
        if (args == null || args.trim().isEmpty())
            return new String[0];
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) {
            Log.w("SpeedBreaker", "the launching intent's args extra is ignored: not a debuggable build");
            return new String[0];
        }
        return args.trim().split("\\s+");
    }

    // KEY=VALUE lines in the external files folder's env.txt (adb push)
    // become environment variables before libmain.so loads (its static
    // initialisers read the NFSMW_* switches), in every build: Android's
    // counterpart of a desktop's environment variables. SB_ANDROID_ENV lists
    // them for the log.
    private void applyEnvFile() {
        File dir = getExternalFilesDir(null);
        if (dir == null)
            return;
        File file = new File(dir, "env.txt");
        if (!file.isFile())
            return;
        StringBuilder names = new StringBuilder();
        try (BufferedReader in = new BufferedReader(new FileReader(file))) {
            String line;
            while ((line = in.readLine()) != null) {
                line = line.trim();
                int eq = line.indexOf('=');
                if (line.isEmpty() || line.startsWith("#") || eq <= 0)
                    continue;
                Os.setenv(line.substring(0, eq), line.substring(eq + 1), true);
                names.append(names.length() > 0 ? " " : "").append(line);
            }
            Os.setenv("SB_ANDROID_ENV", names.toString(), true);
        } catch (Exception e) {
            Log.w("SpeedBreaker", "env.txt: " + e);
        }
    }

    // Save Bug Report (report/bug_report.cpp, through platform/android.cpp's
    // SaveToDownloads, on the report's own thread): the .zip as a new file in
    // the shared Downloads folder, which the Files app shows and a browser
    // can attach from. MediaStore takes an app's own new files there without
    // a storage permission (Android 10 and later). Returns the name it was
    // saved as (MediaStore adds " (1)" to a name that's taken), or "!" and
    // why it wasn't.
    public String saveToDownloads(String name, String mimeType, byte[] data) {
        ContentResolver resolver = getContentResolver();
        Uri uri = null;
        try {
            ContentValues values = new ContentValues();
            values.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
            values.put(MediaStore.MediaColumns.MIME_TYPE, mimeType);
            values.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
            values.put(MediaStore.MediaColumns.IS_PENDING, 1);  // hidden from other apps until it's whole
            uri = resolver.insert(MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values);
            if (uri == null)
                return "!MediaStore made no file";
            try (OutputStream out = resolver.openOutputStream(uri, "w")) {
                if (out == null)
                    throw new IOException("MediaStore gave no stream to write");
                out.write(data);
            }
            values.clear();
            values.put(MediaStore.MediaColumns.IS_PENDING, 0);
            resolver.update(uri, values, null, null);
            String saved = name;
            try (Cursor c = resolver.query(uri, new String[] { MediaStore.MediaColumns.DISPLAY_NAME }, null, null, null)) {
                if (c != null && c.moveToFirst() && c.getString(0) != null)
                    saved = c.getString(0);
            }
            return saved;
        } catch (Exception e) {
            if (uri != null) {
                try {
                    resolver.delete(uri, null, null);  // no half-written file left behind
                } catch (Exception ignored) {
                }
            }
            return "!" + e;
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        applyEnvFile();
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }
}
