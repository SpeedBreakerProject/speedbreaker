// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Startup: find the installed game (or run the first-run installer), load
// its default.xex into guest memory, wire the imports, and run the game's
// entry point on a guest thread while the main thread runs the window.
//
//   SpeedBreaker                       the installed game (install::FindGameInstall)
//   SpeedBreaker path/to/default.xex   a specific XEX (development)
//   SpeedBreaker --install <image>     and the other commands in install/install_cli.h

#include "stdafx.h"
#include "kernel/arena.h"
#include "kernel/memory_status.h"
#include "kernel/module.h"
#include "kernel/frame_sync.h"
#include "kernel/write_watch.h"
#include "kernel/dispatcher.h"
#include "cpu/guest_time.h"
#include <video/presenter.h>
#include <gpu/renderer.h>
#include <game/hfr.h>
#include <game/controller_remap.h>
#include <hid/input.h>
#include <cpu/guest_thread.h>
#include <cpu/host_cpu.h>
#include <download/download.h>
#include <install/install_cli.h>
#include <install/locate.h>
#include <install/placement.h>
#include <install/sha256.h>
#include <mods/mods.h>  // mod downloads: swap on start, mod state
#include <platform/quit_signals.h>
#include <region/region.h>
#include <report/report.h>
#include <ui/installer_screen.h>
#include <ui/ui.h>
#include <update/updater.h>  // the startup check: --after-update, NoteWindowUp
#include <user/paths.h>
#include <user/settings.h>
#include <user/version_check.h>
#include <game/fixes.h>
#include <game/language.h>
#include <game/black_edition.h>
#include <game/achievements.h>

#include <SDL3/SDL.h>
#if defined(__APPLE__) && TARGET_OS_IOS
#include <SDL3/SDL_main.h>  // SDL starts UIKit and calls main() from it
#include <platform/ios_files.h>
#include <platform/ios_ui.h>
#endif
#ifdef __ANDROID__
#include <SDL3/SDL_main.h>  // SDL's Java activity loads libmain.so and calls SDL_main
#include <platform/android.h>
#include <video/gpu_choice.h>  // why the graphics couldn't start
#endif
#ifdef _WIN32
#include <install/game_shortcut.h>
#endif

#include <cerrno>
#include <csignal>
#include <map>
#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <unordered_map>

#include <platform/fault.h>
#include <platform/startup.h>
#include <platform/thread.h>
#include <platform/timer.h>

#include <file.h>
#include <image.h>
#include <xex.h>

extern std::unordered_map<size_t, const char*> XamExports;
extern std::unordered_map<size_t, const char*> XboxKernelExports;

Memory g_memory;

namespace
{
    constexpr size_t DEFAULT_GUEST_STACK = 1024 * 1024;
    constexpr size_t HOST_STACK = 64 * 1024 * 1024;  // each guest call is a host call

    uint32_t ReadBE32(const uint8_t* p)
    {
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    }

    // Walks the import-library header on the raw file. Xex2LoadImage has
    // already replaced function thunks (type 1) with stubs and byteswapped
    // every record to host order. Type-0 records are pointer slots: a slot
    // whose ordinal is a function gets that function's thunk address (so
    // indirect calls through it hit our stub); a data export gets a zeroed
    // guest block the runtime owns.
    void WireImports(const std::vector<uint8_t>& file)
    {
        auto* header = static_cast<const uint8_t*>(getOptHeaderPtr(file.data(), XEX_HEADER_IMPORT_LIBRARIES));
        if (header == nullptr)
            return;

        uint32_t stringTableSize = ReadBE32(header + 4);
        uint32_t numLibraries = ReadBE32(header + 8);
        std::vector<std::string> names;
        const char* strings = reinterpret_cast<const char*>(header + 12);
        for (size_t i = 0, off = 0; i < numLibraries; i++)
        {
            names.emplace_back(strings + off);
            off += ((names.back().size() + 1) + 3) & ~size_t(3);
        }

        size_t functionSlots = 0, dataExports = 0;
        const uint8_t* lib = header + 12 + stringTableSize;
        for (uint32_t i = 0; i < numLibraries; i++)
        {
            uint16_t nameIndex = (lib[0x24] << 8) | lib[0x25];
            uint16_t count = (lib[0x26] << 8) | lib[0x27];
            const std::string& libName = names[nameIndex];
            const auto* table = libName == "xam.xex" ? &XamExports
                : libName == "xboxkrnl.exe" ? &XboxKernelExports : nullptr;

            // First pass: ordinal -> thunk address for this library's functions.
            // The loader overwrote function thunks, so recover their ordinals
            // from the raw (still encrypted-free) header order: in a XEX, a
            // function's type-0 slot record precedes its type-1 thunk record.
            std::map<uint32_t, uint32_t> thunkByOrdinal;
            uint32_t pendingOrdinal = UINT32_MAX;
            for (uint16_t im = 0; im < count; im++)
            {
                uint32_t addr = ReadBE32(lib + 0x28 + im * 4);
                auto* rec = static_cast<uint8_t*>(g_memory.Translate(addr));
                if (ReadBE32(rec) == 0x60000000)  // our nop/blr stub (big-endian nop)
                {
                    if (pendingOrdinal != UINT32_MAX)
                        thunkByOrdinal[pendingOrdinal] = addr;
                    pendingOrdinal = UINT32_MAX;
                    continue;
                }
                uint32_t data;
                memcpy(&data, rec, 4);  // host order after the loader's swap
                pendingOrdinal = data & 0xFFFF;
            }

            for (uint16_t im = 0; im < count; im++)
            {
                uint32_t addr = ReadBE32(lib + 0x28 + im * 4);
                auto* rec = static_cast<uint8_t*>(g_memory.Translate(addr));
                if (ReadBE32(rec) == 0x60000000)
                    continue;

                uint32_t data;
                memcpy(&data, rec, 4);
                uint32_t ordinal = data & 0xFFFF;

                uint32_t value;
                if (auto it = thunkByOrdinal.find(ordinal); it != thunkByOrdinal.end())
                {
                    value = it->second;
                    functionSlots++;
                }
                else
                {
                    // Data export (KeTimeStampBundle, ExLoadedCommandLine, ...).
                    // Real contents come in Phase 4; a zeroed block keeps early
                    // reads from faulting.
                    value = arena::Alloc(0x1000);
                    dataExports++;
                    const char* name = nullptr;
                    if (table != nullptr)
                        if (auto n = table->find(ordinal); n != table->end())
                            name = n->second;
                    std::string_view shortName = name ? name : "?";
                    if (shortName.starts_with("__imp__"))
                        shortName.remove_prefix(7);
                    if (!module::InitializeDataExport(std::string(shortName).c_str(), value))
                        fprintf(stderr, "[loader] data import %s!%.*s (ordinal %u) has no initialiser (zeroed)\n",
                            libName.c_str(), int(shortName.size()), shortName.data(), ordinal);
                }

                uint32_t be = ByteSwap(value);
                memcpy(rec, &be, 4);
            }

            lib += ReadBE32(lib);
        }

        fprintf(stderr, "[loader] wired %zu function import slots, %zu data imports\n", functionSlots, dataExports);
    }

    struct GuestMainParams
    {
        uint32_t entry;
        uint32_t stackSize;
    };
    std::atomic<bool> s_guestReturned{ false };  // the game's entry point returned

    void* GuestMain(void* arg)
    {
        auto* params = static_cast<GuestMainParams*>(arg);
        GuestThread::SetDefaultStackSize(params->stackSize);
        SetHostThreadName("nfsmw-main");
        if (g_memory.FindFunction(params->entry) == nullptr)
        {
            fprintf(stderr, "[runtime] no recompiled function at the entry point\n");
            report::FlushLog();
            std::_Exit(2);
        }
        fprintf(stderr, "[runtime] calling entry %08X\n", params->entry);
        uint32_t result = GuestThread::Start({ params->entry, 0, 0 });
        fprintf(stderr, "[runtime] entry point returned %08X\n", result);
        s_guestReturned = true;
        return nullptr;
    }

    // default.xex in a game folder, whatever its case (a tool may have
    // written DEFAULT.XEX; Linux file systems are case-sensitive).
    std::filesystem::path FindXex(const std::filesystem::path& dir)
    {
        std::filesystem::path exact = dir / "default.xex";
        std::error_code ec;
        if (std::filesystem::exists(exact, ec))
            return exact;
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        {
            std::string name = it->path().filename().string();
            if (name.size() == 11 && std::equal(name.begin(), name.end(), "default.xex",
                    [](char a, char b) { return std::tolower(uint8_t(a)) == b; }))
                return it->path();
        }
        return exact;
    }

    // A game copy set up by hand as the player knows it: ~ for the home
    // folder; on iOS SpeedBreaker's folder in the Files app (install/locate.h).
    std::string ShownCopy(const std::filesystem::path& folder)
    {
#if defined(__APPLE__) && TARGET_OS_IOS
        constexpr bool ios = true;
#else
        constexpr bool ios = false;
#endif
#ifdef _WIN32
        const char* home = nullptr;  // never HOME on Windows (Git Bash and MSYS2 set it)
#else
        const char* home = std::getenv("HOME");
#endif
        return install::ShownFolder(folder, home ? home : "", ios, "SpeedBreaker");
    }

#ifndef _WIN32
#if defined(__linux__) && defined(__aarch64__)
    // Whether a data abort was a write: ESR_EL1's ISS bit 6 (WnR), which the
    // kernel passes in an esr_context record among those after the
    // registers (asm/sigcontext.h; declared here, as that header clashes
    // with glibc's). No record: a write, which unprotects.
    bool FaultWasWrite(const ucontext_t* uc)
    {
        struct Record { uint32_t magic, size; };
        constexpr uint32_t kEsrMagic = 0x45535201;
        const uint8_t* p = uc->uc_mcontext.__reserved;
        const uint8_t* end = p + sizeof(uc->uc_mcontext.__reserved);
        while (p + sizeof(Record) + sizeof(uint64_t) <= end)
        {
            Record head;
            memcpy(&head, p, sizeof(head));
            if (head.magic == 0 || head.size < sizeof(Record))
                break;
            if (head.magic == kEsrMagic)
            {
                uint64_t esr;
                memcpy(&esr, p + sizeof(Record), sizeof(esr));
                return (esr >> 6) & 1;
            }
            p += head.size;
        }
        return true;
    }
#endif

    void CrashHandler(int sig, siginfo_t* info, void* context)
    {
        // A store to a write-watched page (textures), or an access to one
        // the GPU still uses: unprotect (after waiting) and retry.
        bool isWrite = true;
#if defined(__APPLE__) && defined(__aarch64__)
        // ESR_EL1 data abort, ISS bit 6: WnR.
        isWrite = (static_cast<ucontext_t*>(context)->uc_mcontext->__es.__esr >> 6) & 1;
#elif defined(__APPLE__) && defined(__x86_64__)
        // Page-fault error code, bit 1: the access was a write.
        isWrite = (static_cast<ucontext_t*>(context)->uc_mcontext->__es.__err & 2) != 0;
#elif defined(__linux__) && defined(__x86_64__)
        // Page-fault error code, bit 1: the access was a write.
        isWrite = (static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_ERR] & 2) != 0;
#elif defined(__linux__) && defined(__aarch64__)
        isWrite = FaultWasWrite(static_cast<ucontext_t*>(context));
#else
        (void)context;
#endif
#if defined(__APPLE__) && defined(__aarch64__)
        writewatch::t_faultPc = reinterpret_cast<const void*>(static_cast<ucontext_t*>(context)->uc_mcontext->__ss.__pc);
#elif defined(__APPLE__) && defined(__x86_64__)
        writewatch::t_faultPc = reinterpret_cast<const void*>(static_cast<ucontext_t*>(context)->uc_mcontext->__ss.__rip);
#elif defined(__linux__) && defined(__x86_64__)
        writewatch::t_faultPc = reinterpret_cast<const void*>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__linux__) && defined(__aarch64__)
        writewatch::t_faultPc = reinterpret_cast<const void*>(static_cast<ucontext_t*>(context)->uc_mcontext.pc);
#endif
        if ((sig == SIGSEGV || sig == SIGBUS) && writewatch::HandleFault(info->si_addr, isWrite))
            return;
        // A real crash: the log, and a crash report the next launch mentions
        // (report/crash.cpp; async-signal-safe).
        report::WriteCrashReport(sig, info, context);
        _exit(128 + sig);
    }
#endif
}

// The installed disc's release, before settings load: a PAL disc's own
// language (Spanish, German) is the Language row's default there (a
// settings.toml a save wrote keeps the language it holds). Cheap: the
// installs' default.xex sizes (install/locate.h).
static void SetReleaseDefaults(int argc, char** argv)
{
    const install::Manifest* manifest = nullptr;
    if (argc > 1)
        manifest = install::ManifestForXexFile(argv[1]);
    else if (std::optional<install::GameInstall> game = install::FindGameInstall())
        manifest = game->manifest;
    if (!manifest)
        return;
    if (const int32_t language = game::language::DiscLanguage(manifest->region); language >= 0)
        settings::SetDeviceDefault(settings::Id::GameLanguage, language, std::format("the language of the {} disc", manifest->regionName));
}

int main(int argc, char** argv)
{
    // Windows: no drive-error dialogs, UTF-8 in the console
    // (platform/startup.h), and 1 ms sleeps instead of the 15.6 ms tick
    // (platform/timer.h).
    platform::PrepareProcess();
    platform::RaiseTimerResolution();
#ifdef __ANDROID__
    // No HOME, no terminal and / as the working folder: the app's own
    // folders and logcat first (platform/android.h).
    std::string androidSetup = platform::android::Prepare();
#endif
#if defined(__APPLE__) && TARGET_OS_IOS
    // iOS starts an app in /, which it can't write. Relative paths (test
    // output in build/, a ./game/files development copy) mean the app's
    // Documents folder instead: the one Finder and the Files app show.
    if (const char* home = std::getenv("HOME"))
        chdir((std::string(home) + "/Documents").c_str());
#endif
    // Which folder the game runs from, before anything changes directory:
    // the installer never puts the game inside it (install/placement.h), and
    // a portable.txt there keeps all of SpeedBreaker's data in it
    // (user/portable.h).
    install::SetProgramPath(argc > 0 ? argv[0] : nullptr);
    // Before anything uses the per-user folders: portable mode or not, and
    // then (not in portable mode) nfsmw-recomp's folders become
    // SpeedBreaker's (user/paths.h). A portable folder that can't be written
    // (a read-only drive, a locked card) is still used: the game plays, and
    // the player is told settings and saves won't be kept; never a quiet
    // switch to the home folder, which would split saves between two places.
    const portable::Layout& portableLayout = portable::Detect(install::BundleFolder());
    const int portableError = portable::CheckWritable(portableLayout);
    std::string migrated = MigrateUserFolders() + portable::Describe(portableLayout);
#ifdef __ANDROID__
    migrated = androidSetup + migrated;
#endif
    if (portableError)
        migrated += std::format("[paths] portable mode: {} can't be written ({}): settings and saves won't be kept\n",
            portableLayout.data.string(), strerror(portableError));
    // The name volume mixers and the desktop show (before SDL starts).
    SDL_SetAppMetadata("SpeedBreaker", report::BuildString(), nullptr);
    if (std::optional<int> code = install::RunInstallCommand(argc, argv))
    {
        fputs(migrated.c_str(), stderr);
        return *code;
    }

    // stderr also goes to GetUserPath()/logs/<date>_<time>.log from here on
    // (report/log.cpp); its copying thread starts after the core split.
    report::StartSessionLog();
    fputs(migrated.c_str(), stderr);
    hostcpu::ReserveFastCore();  // before any other thread starts
    report::StartLogWriter();
    report::RegisterThread("main (window)");

    // The guest's 4 GB (kernel/memory.cpp, reserved before main): where it
    // went, or why it couldn't, and on iOS what the app's signature allows
    // (kernel/memory_status.h). For the log, the system summary and, when
    // the game can't start, the page that says why.
    memstatus::Status memory;
    memory.base = reinterpret_cast<uintptr_t>(g_memory.base);
    memory.failure = memstatus::Failure(g_memory.base ? 0 : std::max(g_memory.failedStep, 1));
    memory.error = g_memory.failedError;
    memstatus::Gather(memory);
    fprintf(stderr, "%s\n", memstatus::LogLine(memory).c_str());
    report::SetSystemItem("Memory", memstatus::SummaryItem(memory));
    if (g_memory.base == nullptr)
    {
        // An iOS copy signed without Extended Virtual Addressing (a free
        // Apple Account's sideload) ends up here: say so on screen rather
        // than vanish. Before the game's code runs at all.
        memstatus::Message message = memstatus::StartupFailure(memory);
        fprintf(stderr, "[runtime] could not reserve 4 GB of guest address space: %s\n", message.title.c_str());
        for (const std::string& p : message.paragraphs)
            fprintf(stderr, "[runtime]   %s\n", p.c_str());
        settings::Load();
        if (video::Initialize())
        {
            ui::RunStartupError(message.title, message.paragraphs, message.details, [] { return video::RunFrame(); });
            video::Shutdown();
        }
        else if (const char* h = std::getenv("NFSMW_HEADLESS"); !h || h[0] != '1')
        {
            // No window for the page: the system's own message box.
            std::string text;
            for (const std::string& p : message.paragraphs)
                text += p + "\n\n";
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, message.title.c_str(), (text + message.details).c_str(), nullptr);
        }
        report::FlushLog();
        return 1;
    }

    writewatch::Initialize();
    // Waits parked without a timeout while the game was suspended wake once
    // it's back (from guesttime's own thread: see guest_time.h).
    guesttime::SetResumeHook(dispatcher::WakeAfterResume);

    report::PrepareCrashReports();
#ifdef _WIN32
    // A vectored handler for the write watch, the crash report for the rest.
    platform::InstallFaultHandlers();
#else
    struct sigaction sa{};
    sa.sa_sigaction = CrashHandler;
    sa.sa_flags = SA_SIGINFO;
    for (int sig : { SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGFPE, SIGABRT })
        sigaction(sig, &sa, nullptr);
#endif
    // SIGTERM, SIGINT and SIGHUP quit the game as its window's close button
    // does (platform/quit_signals.h; Windows: SIGINT and SIGBREAK, Ctrl+C and
    // Ctrl+Break in a console build's console): before SDL starts, which
    // leaves them to us.
    quitsignals::Install();
#ifdef __ANDROID__
    // A return from main() ends the process, as the quit paths do. SDL's
    // activity would only close, and the process stay in memory until the next
    // tap on the app's icon, when SDL ends it and Android starts a new one.
    // (Before the marker's guard below, so that it runs after it.)
    struct EndProcessOnReturn
    {
        ~EndProcessOnReturn()
        {
            report::FlushLog();
            std::_Exit(0);
        }
    } endProcessOnReturn;
#endif
    // From here on a return from main() is a clean end too (an unknown
    // option, a cancelled install, a XEX that can't be read): the session's
    // crash marker goes (report.h). The quit paths' std::_Exit runs no
    // destructors: they clear it themselves.
    struct ClearMarkerOnReturn
    {
        ~ClearMarkerOnReturn() { report::ClearCrashMarker(); }
    } clearMarkerOnReturn;

    // --after-update [<pid>]: this start is an update's restart (the
    // updater's relaunch, update/updater.h): no startup check, the update
    // just checked. The rest of the command line is as without it.
    if (argc > 1 && std::strcmp(argv[1], "--after-update") == 0)
    {
        int skip = argc > 2 && argv[2][0] >= '0' && argv[2][0] <= '9' ? 2 : 1;
        fprintf(stderr, "[runtime] started after an update%s%s\n", skip == 2 ? " from pid " : "", skip == 2 ? argv[2] : "");
        update::NoteAfterUpdate();
        argv[skip] = argv[0];
        argv += skip;
        argc -= skip;
    }
    // Anything else starting with '-' is a mistake, not a XEX path.
    if (argc > 1 && argv[1][0] == '-')
    {
        fprintf(stderr, "[runtime] unknown option %s. Usage:\n"
                        "  %s                          run the installed game (or install it)\n"
                        "  %s path/to/default.xex      run a specific XEX (development)\n"
                        "  %s --install <image|folder> [--dest <dir>] | --verify <image|folder> | --find-images | --where\n",
            argv[1], argv[0], argv[0], argv[0]);
        return 2;
    }

#if defined(__APPLE__) && TARGET_OS_IOS
    // Frame Rate on an iPhone (an A-series GPU; MoltenVK names the Vulkan
    // device after this Metal one): 30 up to the A17 Pro, Auto after it. An
    // iPhone 15 Pro Max (A17 Pro) needs ~20 ms of GPU a frame in a busy race
    // even before it warms up: Auto dropped it to 30 a minute in, and its
    // player found the steady 30 better than the 45-55 at 60 (and the
    // switching messages a distraction). Newer GPUs start at 60 under
    // Auto. iPads keep 60, the A-series ones too (iPad mini, iPad): 30 and
    // Auto are a choice there.
    if (std::string gpu = platform::ios::GpuName(); platform::ios::IsPhone() && gpu.starts_with("Apple A"))
    {
        int generation = std::atoi(gpu.c_str() + 7);  // "Apple A17 Pro GPU" -> 17
        bool older = generation > 0 && generation <= 17;
        settings::SetDeviceDefault(settings::Id::FrameRate, older ? 30 : settings::kFrameRateAuto, "an iPhone, " + gpu);
    }
#endif
    SetReleaseDefaults(argc, argv);
    bool settingsLoaded = settings::Load();
    hfr::Init();  // Smooth Motion, for this run
    // Which version ran last: a line in the log (so a bug report shows when a
    // problem began), the "What's new" note below, and this version recorded
    // as the last (user/version_check.h).
    version::Change versionChange = version::Change::Same;
    std::string lastVersion;  // the last session's ("": not known)
    if (settingsLoaded)
    {
        // Before the version is recorded: it reads the last one (GitHub #90).
        settings::MigrateShadowResolution();
        std::string last = lastVersion = settings::LastVersion();
        versionChange = version::Classify(last, settings::FileFound(), report::Version());
        fprintf(stderr, "[version] %s\n", version::Describe(versionChange, last, report::Version()).c_str());
        if (versionChange != version::Change::Same)
            settings::RecordVersion(report::Version());
    }
    else
        fprintf(stderr, "[version] v%s (the last version isn't known: settings.toml didn't load)\n", report::Version());
    // The window must live on the main thread (macOS); the game gets its own.
    bool windowed = video::Initialize();
#if defined(_WIN32) && defined(SB_WINDOWS_GUI)
    // The Windows-subsystem build (the download) has no console: without
    // a window there would be nothing to see at all, the game running on
    // unseen (the headless mode, meant for tests) or ending without a word.
    // Say so in a box instead; the log has why.
    if (const char* headless = std::getenv("NFSMW_HEADLESS"); !windowed && !(headless && headless[0] == '1'))
    {
        fprintf(stderr, "[runtime] no window: a message box says so, then the game ends\n");
        report::FlushLog();
        // Windows' own box: SDL's may need the video driver that just failed.
        int answer = MessageBoxA(nullptr,
            "SpeedBreaker couldn't start its graphics. It needs a graphics card with Vulkan 1.2 and an up-to-date "
            "driver: update your graphics driver and try again.\n\nThe game's log is in %LOCALAPPDATA%\\SpeedBreaker\\logs.",
            "SpeedBreaker", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        fprintf(stderr, "[runtime] message box closed (%d)\n", answer);
        return 1;
    }
#endif
#ifdef __ANDROID__
    // An app has no console either: without this it would close without a
    // word (nothing installed yet), or play on behind a black screen.
    // Android's own dialog, which needs none of the game's graphics, says
    // what the phone lacks.
    if (const char* headless = std::getenv("NFSMW_HEADLESS"); !windowed && !(headless && headless[0] == '1'))
    {
        const video::GpuProblemText message = video::DescribeGpuProblem(video::StartupProblem(), report::VersionString(),
            platform::android::DeviceLine());
        fprintf(stderr, "[runtime] no window: a message says so, then the game ends: %s. %s\n", message.title.c_str(), message.text.c_str());
        report::FlushLog();
        const bool shown = SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, message.title.c_str(), message.text.c_str(), nullptr);
        fprintf(stderr, "[runtime] the message %s\n", shown ? "was closed" : SDL_GetError());
        return 1;
    }
#endif
    if (!settingsLoaded)
        ui::Toast(settings::LastError(), 12.0);  // a mistake in settings.toml: it was kept as .bad
    if (portableError)
        ui::Toast(std::format("SpeedBreaker's folder can't be written ({}): settings and saves won't be kept this time. "
            "Move the folder to a drive it can write to.", strerror(portableError)), 12.0);
    // iOS: a copy without Increased Memory Limit (a free Apple Account's
    // sideload) starts, but iOS may close it in a busy scene: say so once.
    if (std::string notice = memstatus::LowMemoryNotice(memory); !notice.empty())
    {
        fprintf(stderr, "[memory] %s\n", notice.c_str());
        ui::Toast(notice, 12.0);
    }
    // A crash marker left by a session of this version or a later one is a
    // session that ended without quitting; v0.1.5 and older left theirs after
    // every session. iOS ends apps without a word (none quits there).
#if defined(__APPLE__) && TARGET_OS_IOS
    report::NoticePreviousCrash(false);
#else
    report::NoticePreviousCrash(!lastVersion.empty() && version::Compare(lastVersion, report::Version()) >= 0);
#endif

#ifndef _WIN32
    // NFSMW_LIFELINE_PID (scripts/steamos/speedbreaker.sh): the launcher's PID. The
    // game runs in a container, not as the launcher's child, so Steam
    // stopping the launcher never reaches it: exit once the launcher is gone.
    if (const char* v = std::getenv("NFSMW_LIFELINE_PID"))
        if (pid_t lifeline = pid_t(std::atoi(v)); lifeline > 1)
            std::thread([lifeline] {
                while (kill(lifeline, 0) == 0 || errno != ESRCH)
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                fprintf(stderr, "[runtime] launcher (pid %d) is gone: exiting\n", int(lifeline));
                FrameSyncShutdown();
                download::Shutdown();
                if (settings::Dirty())
                    settings::Save();
                gpu::renderer::Shutdown();
                report::ClearCrashMarker();
                report::FlushLog();
                std::_Exit(0);
            }).detach();
#endif

    std::filesystem::path xexPath;
    std::string gameOrigin;  // for the system summary
    // Game copies set up by hand (NFSMW_GAME_DIR, ./game/files) passed over
    // for missing or wrong-sized files (install/locate.h): the log names the
    // files; the player is told on the installer screen, or by a toast when
    // the game starts from its install instead.
    std::vector<install::CopyCheck> incomplete;
    if (argc > 1)
    {
        // A specific XEX (development): its folder is the disc, unless
        // NFSMW_GAME_DIR says otherwise.
        xexPath = argv[1];
        if (!std::getenv("NFSMW_GAME_DIR"))
        {
            SetGamePath(std::filesystem::absolute(xexPath).parent_path());
            // Run as named, whatever the folder holds; the log says what it
            // lacks against the disc its default.xex is (ManifestForXexFile:
            // the Spanish and UK ones share a size).
            if (const install::Manifest* manifest = install::ManifestForXexFile(xexPath))
                if (install::CopyCheck check = install::CheckCopy(GetGamePath(), *manifest); !check.Whole())
                    fprintf(stderr, "[install] %s lacks files of the %.*s disc (%zu missing, %zu the wrong size; the first: %s): "
                        "run anyway, as the XEX was named on the command line\n", GetGamePath().string().c_str(),
                        int(manifest->regionName.size()), manifest->regionName.data(), check.missing.size(),
                        check.wrongSize.size(), check.missing.empty() ? check.wrongSize[0].path.c_str() : check.missing[0].c_str());
        }
        gameOrigin = "the XEX on the command line";
    }
    else if (std::optional<install::GameInstall> game = install::FindGameInstall(install::GameManifest(), &incomplete))
    {
        SetGamePath(game->path);
        xexPath = game->xex;  // as spelled on disk
        gameOrigin = game->origin == install::InstallOrigin::Environment ? "NFSMW_GAME_DIR"
            : game->origin == install::InstallOrigin::Development ? "./game/files"
            : game->marker ? "installed by the game's installer" : "installed";
        // A copy set up by hand came first but isn't whole: the game started
        // from the next one found; the player put that copy there to use it.
        for (const install::CopyCheck& check : incomplete)
            if (std::string notice = install::DescribeIncompleteCopy(check, ShownCopy(check.path), false); !notice.empty())
            {
                fprintf(stderr, "[install] %s\n", notice.c_str());
                if (windowed)
                    ui::Toast(notice, 12.0);
            }
#ifdef _WIN32
        // An update unpacked into a new folder: SpeedBreaker's shortcuts (in
        // the game folder, on the desktop) follow the SpeedBreaker.exe that
        // runs (install/game_shortcut.h).
        if (game->origin == install::InstallOrigin::User)
            install::RefreshShortcuts(game->path);
#endif
#if defined(__APPLE__) && TARGET_OS_IOS
        // The installer keeps its install out of iCloud and computer backups,
        // but one made by an earlier build wasn't: mark it now (the same mark
        // again is harmless). Only the installer's own, in SpeedBreaker's
        // folder: never a folder set up by hand.
        if (game->origin == install::InstallOrigin::User && game->marker)
        {
            std::error_code ec;
            std::filesystem::path user = std::filesystem::absolute(GetUserPath(), ec).lexically_normal();
            std::filesystem::path inside = game->path.lexically_normal().lexically_relative(user);
            if (!inside.empty() && *inside.begin() != ".." && *inside.begin() != ".")
                platform::ios::ExcludeFromBackup(game->path);
        }
#endif
    }
    else if (windowed)
    {
        // First run: install from the player's disc image. A copy set up by
        // hand that isn't whole is said at the top of the page.
        std::string notice;
        for (const install::CopyCheck& check : incomplete)
            if (std::string line = install::DescribeIncompleteCopy(check, ShownCopy(check.path), true); !line.empty())
                notice += (notice.empty() ? "" : "\n") + line;
        std::optional<std::filesystem::path> installed = ui::RunInstaller([] { return video::RunFrame(); }, notice);
        if (!installed)
        {
            if (settings::Dirty())
                settings::Save();
            video::Shutdown();
            return 0;
        }
        SetGamePath(*installed);
        xexPath = FindXex(*installed);
        gameOrigin = "installed by the game's installer just now";
    }
    else
    {
        fprintf(stderr, "[runtime] the game isn't installed. Install it from your disc image with:\n"
                        "  %s --install <image.iso or extracted folder>\n", argv[0]);
        return 1;
    }
    fprintf(stderr, "[runtime] game files: %s\n", GetGamePath().string().c_str());

    std::vector<uint8_t> file = LoadFile(xexPath);
    if (file.empty())
    {
        fprintf(stderr, "[runtime] cannot read %s\n", xexPath.string().c_str());
        return 1;
    }

    Image image = Xex2LoadImage(file.data(), file.size());
    if (image.base != PPC_IMAGE_BASE || image.size > PPC_IMAGE_SIZE)
    {
        fprintf(stderr, "[runtime] %s doesn't match this build (base %08zX size %X; expected %08llX size <= %llX)\n",
            xexPath.string().c_str(), image.base, image.size, PPC_IMAGE_BASE, PPC_IMAGE_SIZE);
        return 1;
    }
    memcpy(g_memory.Translate(image.base), image.data.get(), image.size);
    fprintf(stderr, "[loader] image %08zX-%08zX, entry %08zX\n", image.base, image.base + image.size, image.entry_point);

    // Which game files this is, then the whole system summary for the log.
    {
        std::string sha = install::ToHex(install::Sha256Of(file.data(), file.size()));
        const install::Manifest* known = install::ManifestForXexHash(sha);
        const install::Manifest& manifest = known ? *known : install::GameManifest();
        report::SetSystemItem("Game", std::format("{} ({}); default.xex {} bytes, SHA-256 {} ({}); manifest {}",
            GetGamePath().string(), gameOrigin, file.size(), sha,
            known ? std::format("a supported version: {}", manifest.regionName) : std::string("NOT a supported version"),
            manifest.version));
        // That release's own recompiled code and addresses (region/region.h).
        region::Release release = region::Release::Usa;
        if (known && region::FromId(known->region, release) && release != region::Release::Usa)
        {
            if (!region::Available(release))
            {
                fprintf(stderr, "[runtime] %s is the %.*s release's default.xex, and this build has no recompiled code "
                    "for it (built without ppc-%.*s/)\n", xexPath.string().c_str(), int(known->regionName.size()),
                    known->regionName.data(), int(known->region.size()), known->region.data());
                return 1;
            }
            region::Select(release);
            report::RefreshGuestSymbols();
            // A first run that installed a PAL disc just now loaded the
            // settings before the disc was known: its language (Spanish,
            // German) becomes the default and this run's (SetReleaseDefaults
            // does it before loading on later runs).
            const int32_t language = game::language::DiscLanguage(known->region);
            if (language >= 0 && settings::IsDefault(settings::Id::GameLanguage)
                && !settings::EnvOverride(settings::Id::GameLanguage) && settings::GetInt(settings::Id::GameLanguage) != language)
            {
                settings::SetDeviceDefault(settings::Id::GameLanguage, language,
                    std::format("the language of the {} disc, installed this run", known->regionName));
                settings::Reset(settings::Id::GameLanguage);
                game::language::SetLaunchLanguage(language);
            }
        }
    }
    report::LogSystemSummary();
    // Black Edition (#100): the game's own flag, once, before any guest code runs.
    game::black_edition::ApplyAtLaunch();
    // The 360's achievements (game/achievements.h): the SPA among the XEX's
    // resources (optional header 0x000002FF), in the image just loaded.
    {
        std::span<const uint8_t> resources;
        if (auto* info = static_cast<const uint8_t*>(getOptHeaderPtr(file.data(), 0x000002FF));
            info && info >= file.data() && info + 4 <= file.data() + file.size())
        {
            const size_t size = size_t(info[0]) << 24 | size_t(info[1]) << 16 | size_t(info[2]) << 8 | info[3];
            resources = { info, std::min<size_t>(size, size_t(file.data() + file.size() - info)) };
        }
        achievements::Load(resources);
    }

    // Downloaded mod sets move in before the game indexes mods (mods/mods.h).
    mods::StartSession(GetUserPath());
    fixes::ApplyAtBoot();  // the Restart fixes that write game data, before the game's code runs

    g_userHeap.Init();
    module::Initialize(file, uint32_t(image.base), image.size, uint32_t(image.entry_point));
    WireImports(file);

    GuestMainParams params{ uint32_t(image.entry_point), DEFAULT_GUEST_STACK };
    if (auto* stack = static_cast<const be<uint32_t>*>(getOptHeaderPtr(file.data(), XEX_HEADER_DEFAULT_STACK_SIZE)))
        params.stackSize = std::max<uint32_t>(*stack, DEFAULT_GUEST_STACK);

    platform::Thread thread{};
    platform::StartThread(&thread, HOST_STACK, GuestMain, &params);
    report::StartWatchdog();  // hang reports (and the NFSMW_TEST_* switches)

#ifdef __linux__
    // NFSMW_ALLOW_DEBUGGER=1: let gdb/perf attach with Yama ptrace_scope 1.
    if (const char* v = std::getenv("NFSMW_ALLOW_DEBUGGER"); v && v[0] == '1')
        prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
#endif

    if (!windowed)
    {
        // No window (NFSMW_HEADLESS=1): the game runs until its entry point
        // returns, or until a requested termination, which ends it as the
        // window's quit path below does.
        while (!s_guestReturned.load() && !quitsignals::Requested())
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (int sig = quitsignals::Requested())
        {
            fprintf(stderr, "[runtime] %s: quitting\n", quitsignals::Name(sig));
            FrameSyncShutdown();  // PR #93's frame hand-over: no game thread left blocked
            if (game::controller::ProfileControlTypeSeen())
                settings::MigrateLegacyKeys();
            if (settings::Dirty())
                settings::Save();
            gpu::renderer::Shutdown();
            report::ClearCrashMarker();
            report::FlushLog();
            std::_Exit(0);
        }
        platform::JoinThread(thread);
        report::FlushLog();
        return 0;
    }
    // The first launch of a newer version: what's new in it, once.
    // NFSMW_WHATS_NEW=1 shows it every launch (testing), =0 never.
    {
        const char* force = std::getenv("NFSMW_WHATS_NEW");
        bool show = force && *force ? force[0] == '1' : version::ShowWhatsNew(versionChange, ui::WhatsNewEntry());
        if (show)
            ui::ShowWhatsNew(report::Version());
    }
    // iOS: the "needs a controller" notice, a few seconds into the game
    // (not over the installer).
    hid::NoteGameStarting();
    // The update check at startup, a few seconds from now (update/updater.h).
    update::NoteWindowUp();
    while (video::RunFrame())
        ;
    if (int sig = quitsignals::Requested())
        fprintf(stderr, "[runtime] %s: quitting, as the window's close button does\n", quitsignals::Name(sig));
    fprintf(stderr, "[runtime] window closed\n");
    FrameSyncShutdown();  // PR #93's frame hand-over: no game thread left blocked
    download::Shutdown();
    if (game::controller::ProfileControlTypeSeen())
        settings::MigrateLegacyKeys();
    if (settings::Dirty())
        settings::Save();
    gpu::renderer::Shutdown();
    video::Shutdown();
    // A clean end: no crash marker left (a crash in the shutdown above still
    // reported one).
    report::ClearCrashMarker();
    // The session log's last lines are still in its pipe: let them out
    // before _Exit takes the thread that copies them.
    report::FlushLog();
    std::_Exit(0);
}
