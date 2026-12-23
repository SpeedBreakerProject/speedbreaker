// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// The one-time hint for opening the settings (ui/menu_hint.h): when it shows
// (a calm moment, not recorded, not a scripted run), when it waits and when
// it never does (closed before, the settings opened, NFSMW_MENU_HINT=0), its
// words on each platform (the ways ui.cpp opens the settings there), the
// platform a machine is; and the record in settings.toml ([app] menu_hint,
// user/settings.cpp as the game links it), in a scratch folder (the
// argument).
//
// Build by hand (from the repo root):
//   c++ -std=c++20 -O2 -UNDEBUG -I runtime -isystem tools/XenonRecomp/thirdparty/tomlplusplus/include \
//     tests/menu_hint_test.cpp runtime/user/settings.cpp runtime/platform/posix/file_io.cpp -o build/menu_hint_test
//   build/menu_hint_test build/menu_hint_scratch
#include <ui/menu_hint.h>
#include <user/settings.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
    int s_failures = 0;

#define CHECK(cond, ...)                                                    \
    do                                                                      \
    {                                                                       \
        if (!(cond))                                                        \
        {                                                                   \
            s_failures++;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
            fprintf(stderr, __VA_ARGS__);                                   \
            fprintf(stderr, "\n");                                          \
        }                                                                   \
    } while (0)

    using ui::MenuHint;
    using Platform = MenuHint::Platform;
    using Verdict = MenuHint::Verdict;

    void SetEnv(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value)
            setenv(name, value, 1);
        else
            unsetenv(name);
#endif
    }

    // The title screen a minute in: frames for 60 s, no load or movie for
    // 20 s, the controls idle 10 s, nothing else open.
    MenuHint::Inputs Calm()
    {
        MenuHint::Inputs in;
        in.sessionSec = 60;
        in.flowingSec = 20;
        in.movieQuietSec = 20;
        in.idleSec = 10;
        return in;
    }

    void Expect(const char* what, const MenuHint::Inputs& in, Verdict verdict)
    {
        const MenuHint::Decision d = MenuHint::Decide(in);
        const char* name = d.verdict == Verdict::Show ? "SHOW" : d.verdict == Verdict::Wait ? "wait" : "never";
        printf("  %-48s %s (%s)\n", what, name, d.reason);
        CHECK(d.verdict == verdict, "%s: %s", what, d.reason);
    }

    void WhenItShows()
    {
        printf("when it shows:\n");
        Expect("the title screen, a minute in", Calm(), Verdict::Show);
        auto in = Calm();
        in.sessionSec = 29;
        Expect("29 s in (the logos, the intro)", in, Verdict::Wait);
        in = Calm();
        in.flowingSec = 4;
        Expect("4 s after a load", in, Verdict::Wait);
        in = Calm();
        in.movieQuietSec = 1;
        Expect("a movie a second ago", in, Verdict::Wait);
        in = Calm();
        in.uiBusy = true;
        Expect("another panel open (the installer, What's new)", in, Verdict::Wait);
        in = Calm();
        in.idleSec = 1;
        Expect("the controls in use (a race)", in, Verdict::Wait);
        in = Calm();
        in.recorded = true;
        Expect("closed before, or the settings opened", in, Verdict::Never);
        in = Calm();
        in.scriptedBy = "NFSMW_INPUT_SCRIPT";
        Expect("a scripted run", in, Verdict::Never);
        in = Calm();
        in.forced = 0;
        Expect("NFSMW_MENU_HINT=0", in, Verdict::Never);
        in = Calm();
        in.forced = 1;
        in.recorded = true;
        in.scriptedBy = "NFSMW_UI_KEYS";
        Expect("NFSMW_MENU_HINT=1, recorded, scripted", in, Verdict::Show);
        in.idleSec = 0;
        Expect("NFSMW_MENU_HINT=1, the controls in use", in, Verdict::Wait);

        CHECK(MenuHint::Forced(nullptr) == -1 && MenuHint::Forced("") == -1 && MenuHint::Forced("0") == 0 &&
                MenuHint::Forced("1") == 1 && MenuHint::Forced("2") == -1 && MenuHint::Forced("10") == -1,
            "NFSMW_MENU_HINT's values");

        for (const char* name : { "NFSMW_VIRTUAL_PAD", "NFSMW_UI_KEYS", "NFSMW_INPUT_SCRIPT", "NFSMW_CHECK_PRESENT_SEC",
                 "NFSMW_TEST_NO_BROWSER" })
            SetEnv(name, nullptr);
        CHECK(MenuHint::ScriptedBy() == nullptr, "no test variable set: %s", MenuHint::ScriptedBy());
        SetEnv("NFSMW_UI_KEYS", "");
        CHECK(MenuHint::ScriptedBy() == nullptr, "an empty one counts as unset");
        SetEnv("NFSMW_UI_KEYS", "26:Shot");
        CHECK(MenuHint::ScriptedBy() && !std::strcmp(MenuHint::ScriptedBy(), "NFSMW_UI_KEYS"), "NFSMW_UI_KEYS gives it away");
        SetEnv("NFSMW_UI_KEYS", nullptr);
    }

    bool Has(const char* text, const char* part)
    {
        return std::strstr(text, part) != nullptr;
    }

    void Words()
    {
        printf("its words:\n");
        for (Platform p : { Platform::Windows, Platform::Mac, Platform::LinuxDesktop, Platform::GameMode, Platform::SteamDeck,
                 Platform::SteamFrame, Platform::IPhoneIPad, Platform::Android })
        {
            const char* text = MenuHint::Text(p);
            printf("  %-18s %s\n", MenuHint::Name(p), text);
            CHECK(*MenuHint::Name(p) && Has(text, "SpeedBreaker's settings") && Has(text, "The game pauses while they're open."),
                "%s: %s", MenuHint::Name(p), text);
        }
        // What ui.cpp takes there: F1 (a keyboard), Cmd+, (macOS), Back +
        // Start (a controller: View + Menu on newer Xbox pads and the Deck),
        // a three-finger tap (a touchscreen).
        CHECK(Has(MenuHint::Text(Platform::Windows), "F1") && Has(MenuHint::Text(Platform::Windows), "Back + Start"), "Windows");
        CHECK(Has(MenuHint::Text(Platform::LinuxDesktop), "F1") && Has(MenuHint::Text(Platform::LinuxDesktop), "Back + Start"), "Linux");
        CHECK(Has(MenuHint::Text(Platform::Mac), "Cmd+,") && Has(MenuHint::Text(Platform::Mac), "Back + Start"), "Mac");
        CHECK(Has(MenuHint::Text(Platform::GameMode), "Back + Start"), "Game Mode");
        CHECK(Has(MenuHint::Text(Platform::SteamDeck), "View") && Has(MenuHint::Text(Platform::SteamDeck), "Menu") &&
                Has(MenuHint::Text(Platform::SteamDeck), "three fingers"),
            "Steam Deck");
        CHECK(Has(MenuHint::Text(Platform::SteamFrame), "Menu + View"), "Steam Frame");
        CHECK(Has(MenuHint::Text(Platform::IPhoneIPad), "three fingers") && Has(MenuHint::Text(Platform::IPhoneIPad), "View + Menu"),
            "iPhone and iPad");
        CHECK(Has(MenuHint::Text(Platform::Android), "three fingers") && Has(MenuHint::Text(Platform::Android), "Back + Start"), "Android");
        CHECK(!Has(MenuHint::Text(Platform::IPhoneIPad), "F1") && !Has(MenuHint::Text(Platform::SteamDeck), "F1"),
            "no F1 where there's usually no keyboard");
    }

    void Platforms()
    {
        printf("the platform:\n");
        CHECK(MenuHint::PlatformOf(true, false, false, false, false, false, "", "") == Platform::Windows, "Windows");
        CHECK(MenuHint::PlatformOf(false, true, false, false, false, false, "", "") == Platform::Mac, "Mac");
        CHECK(MenuHint::PlatformOf(false, true, true, false, false, false, "", "") == Platform::IPhoneIPad, "iOS");
        CHECK(MenuHint::PlatformOf(false, false, false, true, false, false, "", "") == Platform::Android, "Android");
        CHECK(MenuHint::PlatformOf(false, false, false, false, true, true, "Valve", "") == Platform::SteamFrame, "Frame");
        CHECK(MenuHint::PlatformOf(false, false, false, false, false, true, "Valve", "Jupiter") == Platform::SteamDeck, "Deck LCD");
        CHECK(MenuHint::PlatformOf(false, false, false, false, false, false, "Valve", "Galileo") == Platform::SteamDeck,
            "Deck OLED, Desktop Mode");
        CHECK(MenuHint::PlatformOf(false, false, false, false, false, true, "Valve", "Fremont") == Platform::GameMode,
            "Steam Machine, Game Mode");
        CHECK(MenuHint::PlatformOf(false, false, false, false, false, false, "LENOVO", "20XW") == Platform::LinuxDesktop, "a PC");
        printf("  this machine: %s\n", MenuHint::Name(MenuHint::ThisPlatform(false)));
    }

    std::string Read(const std::filesystem::path& path)
    {
        std::ifstream f(path);
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }

    // Once: not recorded at first; the record keeps the file's other [app]
    // keys and its options; later loads and saves keep it.
    void Once(const std::filesystem::path& scratch)
    {
        printf("recorded once (settings.toml):\n");
        std::error_code ec;
        std::filesystem::remove_all(scratch, ec);
        std::filesystem::create_directories(scratch, ec);
        const std::filesystem::path file = scratch / "settings.toml";
        std::ofstream(file) << "[audio]\nmaster_volume = 50\n\n[app]\nlast_version = \"0.2.8\"\nrefresh_notices = \"90\"\n";
        CHECK(settings::Load(file) && !settings::MenuHintRecorded(), "load: not recorded");
        auto in = Calm();
        in.recorded = settings::MenuHintRecorded();
        CHECK(MenuHint::Decide(in).verdict == Verdict::Show, "first time");
        CHECK(settings::RecordMenuHint(), "record");
        in.recorded = settings::MenuHintRecorded();
        CHECK(MenuHint::Decide(in).verdict == Verdict::Never, "again this run");
        std::string text = Read(file);
        CHECK(text.find("menu_hint = true") != std::string::npos && text.find("refresh_notices = \"90\"") != std::string::npos &&
                text.find("last_version = \"0.2.8\"") != std::string::npos && text.find("master_volume = 50") != std::string::npos,
            "file after the record:\n%s", text.c_str());
        CHECK(settings::Load(file) && settings::MenuHintRecorded(), "reload");
        CHECK(settings::GetInt(settings::Id::MasterVolume) == 50, "the options as they were");
        CHECK(settings::RecordVersion("0.2.9") && settings::RecordRumbleNote() && settings::Save(), "version, rumble note, save");
        text = Read(file);
        CHECK(text.find("menu_hint = true") != std::string::npos && text.find("xbox_usb_rumble_note = true") != std::string::npos,
            "after a save:\n%s", text.c_str());
        CHECK(settings::Load(file) && settings::MenuHintRecorded(), "reload after a save");
        // A new player: no file at all; the record makes one with only [app].
        std::filesystem::remove(file, ec);
        CHECK(settings::Load(file) && !settings::MenuHintRecorded(), "no file");
        CHECK(settings::RecordMenuHint() && settings::MenuHintRecorded(), "record without a file");
        text = Read(file);
        CHECK(text.find("menu_hint = true") != std::string::npos && text.find("master_volume") == std::string::npos,
            "a new file holds the record and no option:\n%s", text.c_str());
        // Without the key: not recorded, and nothing written by other records.
        std::ofstream(file) << "[app]\nlast_version = \"0.2.8\"\n";
        CHECK(settings::Load(file) && !settings::MenuHintRecorded() && settings::RecordVersion("0.2.9"), "plain");
        text = Read(file);
        CHECK(text.find("menu_hint") == std::string::npos, "the key appeared:\n%s", text.c_str());
        std::ofstream(file) << "[app]\nmenu_hint = \"yes\"\n";
        CHECK(settings::Load(file) && !settings::MenuHintRecorded(), "not a bool");
        printf("  recorded, not shown again, kept by other records and a save: %s\n", s_failures ? "see failures" : "ok");
        std::filesystem::remove_all(scratch, ec);
    }
}

int main(int argc, char** argv)
{
    const std::filesystem::path scratch = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / "menu_hint_test";
    WhenItShows();
    Words();
    Platforms();
    Once(scratch);
    printf(s_failures ? "\n%d FAILED\n" : "\nall passed\n", s_failures);
    return s_failures ? 1 : 0;
}
