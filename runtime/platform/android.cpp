// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See android.h.
#ifdef __ANDROID__
#include "android.h"

#include <video/frame_rate_vote.h>

#include <SDL3/SDL.h>
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <jni.h>

#include <cerrno>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace platform::android
{
    namespace
    {
        std::filesystem::path s_gameFolder;

        // fd 1 and 2 -> a pipe -> logcat, a line at a time (logcat truncates
        // a message at about 4 KB; longer lines are split).
        void* LogcatPump(void* arg)
        {
            int fd = int(reinterpret_cast<intptr_t>(arg));
            char buffer[4096];
            size_t used = 0;
            for (;;)
            {
                ssize_t n = read(fd, buffer + used, sizeof(buffer) - 1 - used);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    break;
                used += size_t(n);
                size_t start = 0;
                for (size_t i = 0; i < used; ++i)
                    if (buffer[i] == '\n')
                    {
                        buffer[i] = 0;
                        __android_log_write(ANDROID_LOG_INFO, "SpeedBreaker", buffer + start);
                        start = i + 1;
                    }
                if (start == 0 && used == sizeof(buffer) - 1)
                {
                    buffer[used] = 0;
                    __android_log_write(ANDROID_LOG_INFO, "SpeedBreaker", buffer);
                    used = 0;
                }
                else if (start > 0)
                {
                    memmove(buffer, buffer + start, used - start);
                    used -= start;
                }
            }
            return nullptr;
        }

        bool RedirectToLogcat()
        {
            int fds[2];
            if (pipe(fds) != 0)
                return false;
            setvbuf(stdout, nullptr, _IOLBF, 0);
            setvbuf(stderr, nullptr, _IONBF, 0);
            dup2(fds[1], 1);
            dup2(fds[1], 2);
            close(fds[1]);
            pthread_t thread;
            if (pthread_create(&thread, nullptr, LogcatPump, reinterpret_cast<void*>(intptr_t(fds[0]))) != 0)
                return false;
            pthread_setname_np(thread, "logcat pump");
            pthread_detach(thread);
            return true;
        }

        // A pending Java exception as text ("java.io.FileNotFoundException:
        // ..."), cleared; empty when there is none.
        std::string TakeException(JNIEnv* env)
        {
            if (!env->ExceptionCheck())
                return {};
            jthrowable thrown = env->ExceptionOccurred();
            env->ExceptionClear();
            std::string text = "a Java exception";
            jclass throwable = env->FindClass("java/lang/Throwable");
            jmethodID toString = throwable ? env->GetMethodID(throwable, "toString", "()Ljava/lang/String;") : nullptr;
            if (env->ExceptionCheck())
            {
                env->ExceptionClear();
                return text;
            }
            if (!thrown || !toString)
                return text;
            auto s = static_cast<jstring>(env->CallObjectMethod(thrown, toString));
            if (env->ExceptionCheck())
            {
                env->ExceptionClear();
                return text;
            }
            if (const char* c = s ? env->GetStringUTFChars(s, nullptr) : nullptr)
            {
                text = c;
                env->ReleaseStringUTFChars(s, c);
            }
            return text;
        }

        // The last part of a content URI's path, %-decoded, after its last
        // '/' or ':' ("primary%3ADownload%2FNFSMW.iso" -> "NFSMW.iso"): the
        // name to show when the provider gives none.
        std::string UriName(const std::string& uri)
        {
            std::string_view last = uri;
            if (size_t q = last.find_first_of("?#"); q != std::string_view::npos)
                last = last.substr(0, q);
            if (size_t slash = last.rfind('/'); slash != std::string_view::npos)
                last = last.substr(slash + 1);
            auto hex = [](char c) {
                return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            };
            std::string decoded;
            for (size_t i = 0; i < last.size(); i++)
            {
                if (last[i] == '%' && i + 2 < last.size() && hex(last[i + 1]) >= 0 && hex(last[i + 2]) >= 0)
                {
                    decoded += char(hex(last[i + 1]) * 16 + hex(last[i + 2]));
                    i += 2;
                }
                else
                    decoded += last[i];
            }
            if (size_t cut = decoded.find_last_of("/:"); cut != std::string::npos && cut + 1 < decoded.size())
                decoded = decoded.substr(cut + 1);
            return decoded.empty() ? uri : decoded;
        }
    }

    bool IsDocumentUri(std::string_view text)
    {
        return text.starts_with("content://");
    }

    Document OpenDocument(const std::string& uri)
    {
        Document doc;
        doc.name = UriName(uri);
        auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        if (!env)
        {
            doc.error = std::format("no Java environment ({})", SDL_GetError());
            return doc;
        }
        if (env->PushLocalFrame(32) != 0)
        {
            doc.error = TakeException(env);
            return doc;
        }
        // Every local reference below lives in this frame, the activity's
        // too; each way out pops it.
        auto fail = [&](const char* what) {
            std::string thrown = TakeException(env);
            doc.error = thrown.empty() ? std::string(what) : thrown;
            env->PopLocalFrame(nullptr);
            return doc;
        };
        auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
        jclass uriClass = activity ? env->FindClass("android/net/Uri") : nullptr;
        jclass contextClass = uriClass ? env->FindClass("android/content/Context") : nullptr;
        jclass resolverClass = contextClass ? env->FindClass("android/content/ContentResolver") : nullptr;
        jclass pfdClass = resolverClass ? env->FindClass("android/os/ParcelFileDescriptor") : nullptr;
        jclass cursorClass = pfdClass ? env->FindClass("android/database/Cursor") : nullptr;
        jclass stringClass = cursorClass ? env->FindClass("java/lang/String") : nullptr;
        if (!stringClass)
            return fail("no activity");
        jmethodID parse = env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
        jmethodID getResolver = env->GetMethodID(contextClass, "getContentResolver", "()Landroid/content/ContentResolver;");
        jmethodID query = env->GetMethodID(resolverClass, "query", "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;"
            "[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;");
        jmethodID open = env->GetMethodID(resolverClass, "openFileDescriptor",
            "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;");
        jmethodID detach = env->GetMethodID(pfdClass, "detachFd", "()I");
        jmethodID moveToFirst = env->GetMethodID(cursorClass, "moveToFirst", "()Z");
        jmethodID getString = env->GetMethodID(cursorClass, "getString", "(I)Ljava/lang/String;");
        jmethodID closeCursor = env->GetMethodID(cursorClass, "close", "()V");
        if (!parse || !getResolver || !query || !open || !detach || !moveToFirst || !getString || !closeCursor)
            return fail("a Java method is missing");
        jobject juri = env->CallStaticObjectMethod(uriClass, parse, env->NewStringUTF(uri.c_str()));
        jobject resolver = juri && !env->ExceptionCheck() ? env->CallObjectMethod(activity, getResolver) : nullptr;
        if (!resolver || env->ExceptionCheck())
            return fail("no content resolver");

        // Its name first (OpenableColumns.DISPLAY_NAME), so a file that
        // won't open is still named; the URI's own name if there is none.
        jobjectArray columns = env->NewObjectArray(1, stringClass, env->NewStringUTF("_display_name"));
        jobject cursor = columns ? env->CallObjectMethod(resolver, query, juri, columns, nullptr, nullptr, nullptr) : nullptr;
        if (std::string thrown = TakeException(env); !thrown.empty())
            fprintf(stderr, "[android] no name for %s: %s\n", uri.c_str(), thrown.c_str());
        else if (cursor)
        {
            if (env->CallBooleanMethod(cursor, moveToFirst) && !env->ExceptionCheck())
            {
                auto name = static_cast<jstring>(env->CallObjectMethod(cursor, getString, jint(0)));
                if (!env->ExceptionCheck() && name)
                    if (const char* c = env->GetStringUTFChars(name, nullptr))
                    {
                        if (*c)
                            doc.name = c;
                        env->ReleaseStringUTFChars(name, c);
                    }
            }
            TakeException(env);
            env->CallVoidMethod(cursor, closeCursor);
            TakeException(env);
        }

        jobject pfd = env->CallObjectMethod(resolver, open, juri, env->NewStringUTF("r"));
        if (!pfd || env->ExceptionCheck())
            return fail("no file descriptor");
        // (After an exception the returned value means nothing: no close.)
        jint fd = env->CallIntMethod(pfd, detach);
        if (env->ExceptionCheck() || fd < 0)
            return fail("no file descriptor");
        env->PopLocalFrame(nullptr);
        doc.fd = fd;
        char link[PATH_MAX];
        ssize_t n = readlink(std::format("/proc/self/fd/{}", fd).c_str(), link, sizeof(link) - 1);
        doc.where = n > 0 ? std::string(link, size_t(n)) : std::format("(readlink: {})", strerror(errno));
        return doc;
    }

    std::string DeviceLine()
    {
        auto property = [](const char* name) {
            char value[PROP_VALUE_MAX] = {};
            return std::string(__system_property_get(name, value) > 0 ? value : "?");
        };
        return std::format("Android {}, {} {}", property("ro.build.version.release"), property("ro.product.manufacturer"),
            property("ro.product.model"));
    }

    std::string Prepare()
    {
        std::string log;
        bool logcat = RedirectToLogcat();
        const char* internal = SDL_GetAndroidInternalStoragePath();
        const char* cache = SDL_GetAndroidCachePath();
        const char* external = SDL_GetAndroidExternalStoragePath();
        // Development: SB_DATA_DIR=<name> (env.txt) keeps this run's
        // settings, saves and logs in files/<name> instead of files/, so a
        // scripted test run starts from a fresh profile and leaves the
        // player's own alone.
        std::string data = internal ? internal : "";
        if (const char* dir = std::getenv("SB_DATA_DIR"); internal && dir && *dir && !strchr(dir, '/'))
        {
            data = std::string(internal) + "/" + dir;
            mkdir(data.c_str(), 0700);
            log += std::format("[android] SB_DATA_DIR: settings, saves and logs in {}\n", data);
        }
        if (internal)
        {
            setenv("HOME", data.c_str(), 1);
            setenv("XDG_DATA_HOME", data.c_str(), 1);
            if (chdir(data.c_str()) != 0)
                log += std::format("[android] chdir {}: {}\n", data, strerror(errno));
        }
        if (cache)
            setenv("XDG_CACHE_HOME", cache, 1);
        // Landscape only: SDL otherwise asks Android for any orientation
        // the window's shape allows (its setOrientation overrides the
        // manifest's sensorLandscape), and a portrait window shows the game
        // sideways-squeezed.
        SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
        if (external)
            s_gameFolder = std::filesystem::path(external) / "game";
        // (env.txt beside the game data: applied by SpeedBreakerActivity
        // before libmain.so loads, since static initialisers read NFSMW_*.)
        if (const char* list = std::getenv("SB_ANDROID_ENV"); list && *list)
            log += std::format("[android] env.txt set: {}\n", list);
        log += std::format("[android] SDK {}, stderr to logcat: {}; data {}, cache {}, game data {}\n",
            SDL_GetAndroidSDKVersion(), logcat ? "yes" : "NO", internal ? internal : "(none)", cache ? cache : "(none)",
            s_gameFolder.empty() ? "(no external storage)" : s_gameFolder.string());
        return log;
    }

    std::filesystem::path GameFolder()
    {
        return s_gameFolder;
    }

    std::string SystemLog(bool problemsOnly, size_t maxBytes)
    {
        int fds[2];
        if (pipe2(fds, O_CLOEXEC) != 0)
            return {};
        std::string pid = std::format("--pid={}", getpid());
        std::vector<const char*> args{ "logcat", "-d", "-v" };
        if (problemsOnly)
            args.insert(args.end(), { "tag", pid.c_str(), "SpeedBreaker:S", "*:W" });
        else
            args.insert(args.end(), { "threadtime", "SpeedBreaker:S", "*:V" });
        args.push_back(nullptr);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
        posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
        pid_t child = -1;
        int failed = posix_spawn(&child, "/system/bin/logcat", &actions, nullptr, const_cast<char* const*>(args.data()), environ);
        posix_spawn_file_actions_destroy(&actions);
        close(fds[1]);
        std::string text;
        if (!failed)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            char buffer[16384];
            while (true)
            {
                int left = int(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count());
                pollfd ready{ fds[0], POLLIN, 0 };
                int n = left > 0 ? poll(&ready, 1, left) : 0;
                if (n < 0 && errno == EINTR)
                    continue;
                ssize_t got = n > 0 ? read(fds[0], buffer, sizeof(buffer)) : 0;
                if (got < 0 && errno == EINTR)
                    continue;
                if (got <= 0)
                    break;
                text.append(buffer, size_t(got));
                if (text.size() > 2 * maxBytes + sizeof(buffer))
                    text.erase(0, text.size() - maxBytes);
            }
            kill(child, SIGKILL);  // done already, or out of time
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
        }
        close(fds[0]);
        if (text.size() > maxBytes)
        {
            size_t line = text.find('\n', text.size() - maxBytes);
            text.erase(0, line == std::string::npos ? text.size() : line + 1);
        }
        return text;
    }

    bool SaveToDownloads(const std::string& name, const char* mimeType, const std::vector<uint8_t>& data, std::string& savedName,
        std::string& error)
    {
        if (data.size() > size_t(INT32_MAX))
        {
            error = "too big for one Java array";
            return false;
        }
        JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        if (!env)
        {
            error = "this thread couldn't be attached to Java";
            return false;
        }
        // Every local reference made here goes with the frame (a thread that
        // was attached for this call keeps its references until it ends).
        if (env->PushLocalFrame(8) != 0)
        {
            env->ExceptionClear();
            error = "out of Java memory";
            return false;
        }
        std::string answer;
        // The activity's own class (SpeedBreakerActivity): FindClass from a
        // thread attached here would see only the system's classes.
        jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
        jmethodID method = nullptr;
        jstring jname = nullptr, jmime = nullptr;
        jbyteArray bytes = nullptr;
        if (activity && !env->ExceptionCheck())
            method = env->GetMethodID(env->GetObjectClass(activity), "saveToDownloads", "(Ljava/lang/String;Ljava/lang/String;[B)Ljava/lang/String;");
        if (method && !env->ExceptionCheck())
            jname = env->NewStringUTF(name.c_str());
        if (jname && !env->ExceptionCheck())
            jmime = env->NewStringUTF(mimeType);
        if (jmime && !env->ExceptionCheck())
            bytes = env->NewByteArray(jsize(data.size()));
        if (bytes && !env->ExceptionCheck())
        {
            env->SetByteArrayRegion(bytes, 0, jsize(data.size()), reinterpret_cast<const jbyte*>(data.data()));
            jobject text = env->ExceptionCheck() ? nullptr : env->CallObjectMethod(activity, method, jname, jmime, bytes);
            if (text && !env->ExceptionCheck())
                if (const char* chars = env->GetStringUTFChars(static_cast<jstring>(text), nullptr))
                {
                    answer = chars;
                    env->ReleaseStringUTFChars(static_cast<jstring>(text), chars);
                }
        }
        const bool thrown = env->ExceptionCheck();
        if (thrown)
            env->ExceptionClear();
        env->PopLocalFrame(nullptr);
        if (!answer.empty() && answer[0] != '!')
        {
            savedName = answer;
            return true;
        }
        error = !answer.empty() ? answer.substr(1)
            : !activity        ? "no Java activity"
            : !method          ? "the app has no saveToDownloads"
            : thrown           ? "a Java exception"
                               : "no answer from Java";
        return false;
    }

    // (ANATIVEWINDOW_CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS, 0, is declared for
    // API 31 and later only, which this build's API 29 can't name.)
    static_assert(video::FrameRateVote::kCompatibilityDefault == ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
    static_assert(video::FrameRateVote::kCompatibilityFixedSource == ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);

    int SetFrameRate(void* window, float hz, int8_t compatibility, int8_t changeStrategy, const char*& call)
    {
        using WithStrategy = int32_t (*)(ANativeWindow*, float, int8_t, int8_t);
        using Plain = int32_t (*)(ANativeWindow*, float, int8_t);
        // libandroid.so is loaded already (linked, and SDL's own).
        static void* const lib = dlopen("libandroid.so", RTLD_NOW);
        static const WithStrategy withStrategy =
            lib ? reinterpret_cast<WithStrategy>(dlsym(lib, "ANativeWindow_setFrameRateWithChangeStrategy")) : nullptr;
        static const Plain plain = lib ? reinterpret_cast<Plain>(dlsym(lib, "ANativeWindow_setFrameRate")) : nullptr;
        call = withStrategy ? "ANativeWindow_setFrameRateWithChangeStrategy" : plain ? "ANativeWindow_setFrameRate" : nullptr;
        if (!call)
            return 1;
        if (!window)
            return -EINVAL;
        // Held for the call (the window SDL gives up when Android takes the
        // surface away stays valid while the presenter's VkSurfaceKHR on it
        // lives; this reference only covers the call itself).
        ANativeWindow* w = static_cast<ANativeWindow*>(window);
        ANativeWindow_acquire(w);
        const int32_t result = withStrategy ? withStrategy(w, hz, compatibility, changeStrategy) : plain(w, hz, compatibility);
        ANativeWindow_release(w);
        return int(result);
    }

    DisplayModes GetDisplayModes()
    {
        DisplayModes out;
        JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        if (!env)
        {
            out.error = std::format("no Java environment ({})", SDL_GetError());
            return out;
        }
        // Every local reference below lives in this frame (each mode's is let
        // go as it is read); each way out pops it.
        if (env->PushLocalFrame(16) != 0)
        {
            out.error = TakeException(env);
            return out;
        }
        auto fail = [&](const char* what) {
            std::string thrown = TakeException(env);
            out.error = thrown.empty() ? std::string(what) : thrown;
            out.modes.clear();
            env->PopLocalFrame(nullptr);
            return out;
        };
        auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
        jclass activityClass = activity ? env->FindClass("android/app/Activity") : nullptr;
        jclass managerClass = activityClass ? env->FindClass("android/view/WindowManager") : nullptr;
        jclass displayClass = managerClass ? env->FindClass("android/view/Display") : nullptr;
        jclass modeClass = displayClass ? env->FindClass("android/view/Display$Mode") : nullptr;
        if (!modeClass)
            return fail(activity ? "no android.view.Display.Mode" : "no activity");
        // (Activity.getDisplay() is Android 11's; the activity's own window
        // manager names the same display on every Android.)
        jmethodID getWindowManager = env->GetMethodID(activityClass, "getWindowManager", "()Landroid/view/WindowManager;");
        jmethodID getDefaultDisplay = env->GetMethodID(managerClass, "getDefaultDisplay", "()Landroid/view/Display;");
        jmethodID getMode = env->GetMethodID(displayClass, "getMode", "()Landroid/view/Display$Mode;");
        jmethodID getSupportedModes = env->GetMethodID(displayClass, "getSupportedModes", "()[Landroid/view/Display$Mode;");
        jmethodID getWidth = env->GetMethodID(modeClass, "getPhysicalWidth", "()I");
        jmethodID getHeight = env->GetMethodID(modeClass, "getPhysicalHeight", "()I");
        jmethodID getRefreshRate = env->GetMethodID(modeClass, "getRefreshRate", "()F");
        if (env->ExceptionCheck() || !getWindowManager || !getDefaultDisplay || !getMode || !getSupportedModes || !getWidth ||
            !getHeight || !getRefreshRate)
            return fail("a Java method is missing");
        jobject manager = env->CallObjectMethod(activity, getWindowManager);
        jobject display = manager && !env->ExceptionCheck() ? env->CallObjectMethod(manager, getDefaultDisplay) : nullptr;
        if (!display || env->ExceptionCheck())
            return fail("no display");
        auto read = [&](jobject mode, DisplayMode& m) {
            m.width = int(env->CallIntMethod(mode, getWidth));
            m.height = env->ExceptionCheck() ? 0 : int(env->CallIntMethod(mode, getHeight));
            m.hz = env->ExceptionCheck() ? 0.0f : float(env->CallFloatMethod(mode, getRefreshRate));
            return !env->ExceptionCheck();
        };
        jobject current = env->CallObjectMethod(display, getMode);
        if (env->ExceptionCheck() || (current && !read(current, out.current)))
            return fail("no current mode");
        auto modes = static_cast<jobjectArray>(env->CallObjectMethod(display, getSupportedModes));
        if (!modes || env->ExceptionCheck())
            return fail("no modes");
        const jsize count = env->GetArrayLength(modes);
        for (jsize i = 0; i < count; i++)
        {
            jobject mode = env->GetObjectArrayElement(modes, i);
            DisplayMode m;
            const bool ok = mode && !env->ExceptionCheck() && read(mode, m);
            if (mode)
                env->DeleteLocalRef(mode);
            if (!ok)
                return fail("a mode couldn't be read");
            out.modes.push_back(m);
        }
        env->PopLocalFrame(nullptr);
        return out;
    }
}
#endif
