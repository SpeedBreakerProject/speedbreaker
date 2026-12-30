// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// The one-time hint for opening the settings (ui/menu_hint.h): when it shows
// (a calm moment, not recorded, not a scripted run), when it waits and when
// it never does (closed before, the settings opened, NFSMW_MENU_HINT=0), its
// words on each platform (the ways ui.cpp opens the settings there), the
// platform a machine is; and the record in settings.toml ([app] menu_hint,
// user/settings.cpp as the game links it), in a scratch folder (the
// argument). With ui.cpp's and the Android manifest's paths too: Android's
// Back opens them (GitHub #150). With notice.cpp's as well: what the hint
// says works while it is still up.
//
// Build by hand (from the repo root):
//   c++ -std=c++20 -O2 -UNDEBUG -I runtime -isystem tools/XenonRecomp/thirdparty/tomlplusplus/include \
//     tests/menu_hint_test.cpp runtime/user/settings.cpp runtime/platform/posix/file_io.cpp -o build/menu_hint_test
//   build/menu_hint_test build/menu_hint_scratch runtime/ui/ui.cpp scripts/android/app/AndroidManifest.xml runtime/ui/notice.cpp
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

    // The code without its comments and spaces.
    std::string Squash(const std::string& source)
    {
        std::string code, r;
        std::istringstream in(source);
        for (std::string line; std::getline(in, line);)
            code += line.substr(0, line.find("//")) + "\n";
        for (char c : code)
            if (c != ' ' && c != '\n' && c != '\t' && c != '\r')
                r += c;
        return r;
    }

    // Android's Back, as SDL sends it (a key, SDL_SCANCODE_AC_BACK): what is
    // wrong with ui.cpp's handling of it and the app's manifest, or null.
    const char* BackFault(const std::string& ui, const std::string& manifest)
    {
        const std::string code = Squash(ui);
        // One press, one step: in a menu Escape's, from the game the settings.
        // (Held, it repeats: acting on those, a long press would open the
        // settings and close them again.)
        if (code.find("caseSDL_EVENT_KEY_DOWN:{#ifdef__ANDROID__if(e.key.scancode==SDL_SCANCODE_AC_BACK){if(e.key.repeat)return;"
                      "if(s_settingsOpen||s_modal)ProcessEvent(BackAsEscape(e));elseOpenSettings();return;}#endif") == std::string::npos)
            return "its press";
        if (code.find("caseSDL_EVENT_KEY_UP:#ifdef__ANDROID__if(e.key.scancode==SDL_SCANCODE_AC_BACK){ProcessEvent(BackAsEscape(e));return;}#endif") ==
            std::string::npos)
            return "its release";
        // Both of them: the menus read the key, a Controls row the scancode.
        // (Still AC_BACK, ProcessEvent would call itself without end.)
        if (code.find("e.key.key=SDLK_ESCAPE;e.key.scancode=SDL_SCANCODE_ESCAPE;returne;") == std::string::npos)
            return "Back as Escape";
        // From Android 16, an app for it that doesn't opt out gets no Back key.
        if (manifest.find("android:enableOnBackInvokedCallback=\"false\"") == std::string::npos)
            return "the manifest";
        return nullptr;
    }

    void AndroidBack(const char* uiPath, const char* manifestPath)
    {
        printf("Android's Back:\n");
        const std::string ui = Read(uiPath), manifest = Read(manifestPath);
        CHECK(!ui.empty() && !manifest.empty(), "can't read %s or %s", uiPath, manifestPath);
        const char* fault = BackFault(ui, manifest);
        CHECK(!fault, "%s", fault);
        // Planted: each cut must be noticed.
        const struct
        {
            const char *what, *from, *to;
            bool inManifest;
        } cuts[] = {
            { "repeats act", "                if (e.key.repeat)\n                    return;\n                if (s_settingsOpen || s_modal)", "                if (s_settingsOpen || s_modal)", false },
            { "it closes the settings from a dialog", "if (s_settingsOpen || s_modal)\n                    ProcessEvent", "if (s_settingsOpen)\n                    ProcessEvent", false },
            { "its release is dropped", "                ProcessEvent(BackAsEscape(e));\n                return;", "                return;", false },
            { "the scancode stays Back's", "            e.key.scancode = SDL_SCANCODE_ESCAPE;\n", "", false },
            { "no opt-out", "android:enableOnBackInvokedCallback=\"false\"", "", true },
        };
        for (const auto& c : cuts)
        {
            std::string copy = c.inManifest ? manifest : ui;
            const size_t at = copy.find(c.from);
            CHECK(at != std::string::npos, "planted '%s': its text isn't there", c.what);
            if (at == std::string::npos)
                continue;
            copy.replace(at, std::strlen(c.from), c.to);
            const char* found = c.inManifest ? BackFault(ui, copy) : BackFault(copy, manifest);
            CHECK(found, "planted '%s' went unnoticed", c.what);
            printf("  planted '%s': noticed (%s)\n", c.what, found ? found : "-");
        }
    }

    // The hint is on the screen and the player does what it says: it closes
    // and the settings open, by every way there is. What is wrong with that in
    // ui.cpp and notice.cpp, or null.
    const char* OverTheHintFault(const std::string& ui, const std::string& notice)
    {
        const std::string code = Squash(ui), panel = Squash(notice);
        auto has = [&code](const char* what) { return code.find(what) != std::string::npos; };
        if (!has("boolSettingsMayToggle(){return!s_modal||s_modalGivesWay;}"))
            return "when they may";
        // (Taken out before it runs: it clears both.)
        if (!has("voidFlipSettings(){if(autoclear=std::exchange(s_modalGivesWay,nullptr))clear();s_settingsOpen?CloseSettings():OpenSettings();}"))
            return "the page goes first";
        if (!has("if(!SettingsMayToggle())returnfalse;if(chord.back&&chord.start&&!chord.fired){chord.fired=true;FlipSettings();returntrue;"))
            return "Back + Start";
        if (!has("if(toggle&&!e.key.repeat&&SettingsMayToggle()){ToggleSettings();return;}"))
            return "F1 and Cmd+,";
        if (!has("if(TrackFinger(e.tfinger)&&SettingsMayToggle()){fprintf(stderr,\"[ui]three-fingertap\\n\");FlipSettings();}"))
            return "three fingers";
        if (!has("voidToggleSettings(){if(!s_ready||!SettingsMayToggle())return;FlipSettings();}"))
            return "the Mac's menu";
        if (!has("s_modal=std::move(draw);s_modalGivesWay=std::move(giveWay);"))
            return "a page that doesn't give way";
        if (panel.find("SetModal([notice]{Draw(*notice);},[notice]{Close(*notice,\"thesettingsopened\");});") == std::string::npos)
            return "the notice gives way";
        return nullptr;
    }

    void OverTheHint(const char* uiPath, const char* noticePath)
    {
        printf("What the hint says, while it is up:\n");
        const std::string ui = Read(uiPath), notice = Read(noticePath);
        CHECK(!ui.empty() && !notice.empty(), "can't read %s or %s", uiPath, noticePath);
        const char* fault = OverTheHintFault(ui, notice);
        CHECK(!fault, "%s", fault);
        const struct
        {
            const char *what, *from, *to;
            bool inNotice;
        } cuts[] = {
            { "any page gives way", "return !s_modal || s_modalGivesWay;", "return true;", false },
            { "the settings open under the page", "                clear();\n            s_settingsOpen", "                ;\n            s_settingsOpen", false },
            { "Back + Start as before", "            if (!SettingsMayToggle())\n                return false;", "            if (s_modal)\n                return false;", false },
            { "F1 as before", "!e.key.repeat && SettingsMayToggle()", "!e.key.repeat && !s_modal", false },
            { "three fingers as before", "TrackFinger(e.tfinger) && SettingsMayToggle()", "TrackFinger(e.tfinger) && !s_modal", false },
            { "the last page's way out stays", "        s_modalGivesWay = std::move(giveWay);\n", "", false },
            { "the notice doesn't give way", ", [notice] { Close(*notice, \"the settings opened\"); }", "", true },
        };
        for (const auto& c : cuts)
        {
            std::string copy = c.inNotice ? notice : ui;
            const size_t at = copy.find(c.from);
            CHECK(at != std::string::npos, "planted '%s': its text isn't there", c.what);
            if (at == std::string::npos)
                continue;
            copy.replace(at, std::strlen(c.from), c.to);
            const char* found = c.inNotice ? OverTheHintFault(ui, copy) : OverTheHintFault(copy, notice);
            CHECK(found, "planted '%s' went unnoticed", c.what);
            printf("  planted '%s': noticed (%s)\n", c.what, found ? found : "-");
        }
    }
}

int main(int argc, char** argv)
{
    const std::filesystem::path scratch = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / "menu_hint_test";
    WhenItShows();
    Words();
    Platforms();
    Once(scratch);
    if (argc > 3)
        AndroidBack(argv[2], argv[3]);
    if (argc > 4)
        OverTheHint(argv[2], argv[4]);
    printf(s_failures ? "\n%d FAILED\n" : "\nall passed\n", s_failures);
    return s_failures ? 1 : 0;
}
