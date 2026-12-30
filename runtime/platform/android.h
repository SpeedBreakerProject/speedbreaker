// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Android's own glue (platform/android.cpp, compiled on Android only). The
// game is libmain.so, started by SDL's Java activity
// (scripts/android/app/java/local/speedbreaker/android/SpeedBreakerActivity.java)
// at SDL_main on its own thread. An app has no HOME, no terminal and a
// working folder of /, so before anything else in main():
//   - stdout and stderr go to logcat (tag "SpeedBreaker"), line by line; the
//     session log (report/log.cpp) tees from there as it does everywhere
//   - HOME and XDG_DATA_HOME are the app's internal files folder
//     (/data/user/0/<package>/files: settings, saves, logs), XDG_CACHE_HOME
//     its cache folder (pipeline and shader caches), and the working folder
//     is the internal files folder
//   - the game data lives in the app's external files folder
//     (/storage/emulated/0/Android/data/<package>/files/game), which adb can
//     push to and which goes with the app: GameFolder()
//   - Save Bug Report's .zip goes to the shared Downloads folder through
//     MediaStore (SaveToDownloads), where the Files app shows it: the app's
//     own folders can't be reached without adb
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <string_view>

namespace platform::android
{
    // The above, first thing in main(); returns what it did for the log.
    std::string Prepare();

    // "Android 15, samsung SM-X920", for a message a screenshot of which is
    // the whole report (main.cpp: the graphics couldn't start).
    std::string DeviceLine();

    // Where the game data is looked for (install/locate.cpp: with the
    // installer's marker, as for an install in the user folder); empty
    // before Prepare() or when Android has no external storage mounted.
    std::filesystem::path GameFolder();

    // A new file in the shared Downloads folder (MediaStore, Android 10 and
    // later: no storage permission for an app's own files), written whole
    // by SpeedBreakerActivity.saveToDownloads. Any thread (it's attached to
    // Java for the call). True with the name it was saved as (MediaStore
    // adds " (1)" to a name that's taken), else false with why not.
    bool SaveToDownloads(const std::string& name, const char* mimeType, const std::vector<uint8_t>& data, std::string& savedName,
        std::string& error);

    // What Android's own log holds from this app, whole lines, the newest
    // `maxBytes` of them. The graphics driver says there why it refused a
    // shader (tag AdrenoVK-0 on Qualcomm's), which Vulkan only calls "failed".
    // Without a permission an app reads its own lines, earlier starts' too
    // while the phone still has them, and nobody else's. Our own output (tag
    // "SpeedBreaker") is left out: the session logs have it. `problemsOnly`:
    // this start's warnings and errors, without their times. Runs `logcat`
    // and waits for it, 3 s at most; empty when it can't. Any thread, but not
    // from a signal handler.
    std::string SystemLog(bool problemsOnly, size_t maxBytes);

    // Android's file picker (the Storage Access Framework, which SDL's
    // SDL_ShowOpenFileDialog opens) answers with a content:// URI, not a
    // path: the file may be in Downloads, on an SD card or a USB drive, or
    // with a cloud drive, none of which the app may read by path.
    bool IsDocumentUri(std::string_view text);

    struct Document
    {
        int fd = -1;        // open for reading, the caller's to close; -1: `error` says why
        std::string name;   // the file's name as the picker shows it; else the URI's last part
        std::string where;  // what the descriptor is (its /proc/self/fd link), for the log
        std::string error;  // why it couldn't be opened (the Java exception)
    };

    // Opens a picked file for reading: ContentResolver.openFileDescriptor
    // through JNI (Android's own classes only), and its display name. The
    // app may open it while the picker's grant lasts, which is as long as
    // the activity: enough for an install, which never resumes later (a new
    // one picks the image again), so no lasting grant is taken. A descriptor
    // already open keeps reading if the grant goes. May block (a cloud drive
    // fetching the file): call it off the main thread. Any thread will do
    // (SDL attaches it to Java).
    Document OpenDocument(const std::string& uri);

    // Tells the display the window's frame rate (video/frame_rate_vote.h):
    // ANativeWindow_setFrameRateWithChangeStrategy (Android 12, API 31), else
    // ANativeWindow_setFrameRate (Android 11, API 30: that call with "only if
    // seamless"), looked up at run time: the app runs from Android 10 (API
    // 29), which has neither. `window` is SDL's ANativeWindow
    // (SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER). 0: done; -errno: Android's
    // answer; 1: no such call on this Android. `call` names the function used
    // (nullptr when there is none). Any thread.
    int SetFrameRate(void* window, float hz, int8_t compatibility, int8_t changeStrategy, const char*& call);

    // The display the activity is on (Activity.getWindowManager()
    // .getDefaultDisplay(), Android's own classes through JNI): its modes
    // (Display.getSupportedModes(): size in pixels and refresh rate each) and
    // the current one (Display.getMode()), for the frame-rate vote's choice
    // at 60 fps (video/frame_rate_vote.h). Empty with `error` set when they
    // can't be read. A few Java calls: once at the start and after a window
    // or display change, not every frame. Any thread (SDL attaches it).
    struct DisplayMode
    {
        int width = 0;
        int height = 0;
        float hz = 0.0f;
    };
    struct DisplayModes
    {
        std::vector<DisplayMode> modes;
        DisplayMode current;
        std::string error;
    };
    DisplayModes GetDisplayModes();
}
