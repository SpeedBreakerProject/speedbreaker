// Tests for Settings > Controls options (user/settings.h): all 76 operation Key
// options (38 pairs) in [keys] with v0.2.8 defaults, validation, settings.toml
// round-trip, ResolveKeys, one-time legacy v0.2.8 [keys] migration across
// Control Types 1-10, and the [controller] options.
// Links user/settings.cpp, platform file_io, and XenonRecomp's vendored toml++;
// no SDL. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime -isystem tools/XenonRecomp/thirdparty/tomlplusplus/include \
//     tests/settings_keys_test.cpp runtime/user/settings.cpp runtime/platform/posix/file_io.cpp -o build/settings_keys_test && build/settings_keys_test
#include <game/controller_keys.h>
#include <game/controller_layout.h>
#include <user/key_names.h>
#include <user/settings.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::string ReadAll(const std::filesystem::path& file)
{
    std::ifstream f(file);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

int main()
{
    using namespace settings;
    using keynames::Code;
    namespace gk = game::keys;
    namespace km = hid::keymap;

    // All 76 operation Key options: live, shown, in [keys], no env, known defaults;
    // plus [controller] options.
    int keys = 0, padCount = 0;
    std::set<std::string> names;
    for (const Option& o : Options())
    {
        if (o.type != Type::Key)
        {
            CHECK(std::string_view(o.table) != "keys", "%s.%s: only Key options in [keys]", o.table, o.key);
            if (std::string_view(o.table) == "controller")
                padCount++;
            else
                CHECK(o.env != nullptr, "%s.%s: non-Key has env", o.table, o.key);
            continue;
        }
        keys++;
        CHECK(std::string_view(o.table) == "keys", "%s: in [keys]", o.key);
        CHECK(o.category == Category::Controls && o.apply == Apply::Live && !o.hidden, "%s: Controls live shown", o.key);
        CHECK(o.env == nullptr, "%s: no env", o.key);
        CHECK(names.insert(o.key).second, "%s: unique key name", o.key);
        CHECK(o.defaultValue >= 0 && o.defaultValue == std::floor(o.defaultValue) && keynames::Known(uint16_t(o.defaultValue)),
            "%s: valid default key", o.key);
        CHECK(o.min == 0 && o.max == 0 && o.step == 0 && o.entries.empty(), "%s: no range", o.key);
    }
    CHECK(keys == int(gk::kOperations * 2),
          "%d Key options (expected %zu)", keys, gk::kOperations * 2);
    CHECK(padCount == int(game::controller::kActions + game::controller::kSecondaryActions + gk::kExtraSecondaryCount + gk::kExtraPrimaryCount),
          "%d [controller] options (expected %zu)", padCount,
          game::controller::kActions + game::controller::kSecondaryActions + gk::kExtraSecondaryCount + gk::kExtraPrimaryCount);
    CHECK(std::string_view(CategoryName(Category::Controls)) == "Controls", "category name");

    struct Default { Id id; const char* key; const char* label; const char* first; const char* second; };
    const Default defaults[] = {
        { Id::KeyAccelerate, "accelerate", "Accelerate", "w", "none" },
        { Id::KeyBrake, "brake", "Brake / Reverse", "s", "none" },
        { Id::KeySteerLeft, "steer_left", "Steer Left", "a", "left" },
        { Id::KeySteerRight, "steer_right", "Steer Right", "d", "right" },
        { Id::KeyEbrake, "ebrake", "E-Brake", "space", "none" },
        { Id::KeyNitrous, "nitrous", "Nitrous", "backspace", "none" },
        { Id::KeySpeedbreaker, "speedbreaker", "Speedbreaker", "left_shift", "none" },
        { Id::KeyShiftUp, "shift_up", "Shift Up", "o", "none" },
        { Id::KeyShiftDown, "shift_down", "Shift Down", "l", "none" },
        { Id::KeyCamera, "camera", "Change Camera", "e", "none" },
        { Id::KeyLookBack, "look_back", "Look Back", "left_ctrl", "q" },
        { Id::KeyReset, "reset", "Reset Car", "escape", "none" },
        { Id::KeyPause, "pause", "Pause Game", "return", "none" },
        { Id::KeyEngage, "engage", "Enter Shop / Engage Event", "up", "none" },
        { Id::KeyWorldMap, "world_map", "World Map", "left", "none" },
        { Id::KeySms, "sms", "SMS System", "right", "none" },
        { Id::KeyBlacklist, "blacklist", "Blacklist", "down", "none" },
        { Id::KeyNextSong, "next_song", "Next Song", "z", "none" },
        { Id::KeySkipCutscene, "skip_cutscene", "Skip Cutscene", "space", "none" },
        { Id::KeyMenuUp, "menu_up", "Up", "up", "none" },
        { Id::KeyMenuDown, "menu_down", "Down", "down", "none" },
        { Id::KeyMenuLeft, "menu_left", "Left", "left", "a" },
        { Id::KeyMenuRight, "menu_right", "Right", "right", "d" },
        { Id::KeyMenuAccept, "menu_accept", "Accept", "space", "none" },
        { Id::KeyMenuBack, "menu_back", "Back", "backspace", "escape" },
        { Id::KeyMenuStart, "menu_start", "Start / Help", "return", "none" },
        { Id::KeyMenuPrevTab, "menu_prev_tab", "Menu Action (LB)", "q", "none" },
        { Id::KeyMenuNextTab, "menu_next_tab", "Showcase / Menu (RB)", "e", "none" },
        { Id::KeyMenuActionX, "menu_action_x", "Menu Action (X)", "left_shift", "none" },
        { Id::KeyMenuOptionY, "menu_option_y", "Menu Option (Y)", "left_ctrl", "none" },
        { Id::KeyMenuZoomIn, "menu_zoom_in", "Next Tab / Zoom In", "w", "none" },
        { Id::KeyMenuZoomOut, "menu_zoom_out", "Prev Tab / Zoom Out", "s", "none" },
        { Id::KeyMenuCamUp, "menu_cam_up", "Camera / Map Cursor Up", "o", "none" },
        { Id::KeyMenuCamDown, "menu_cam_down", "Camera / Map Cursor Down", "l", "none" },
        { Id::KeyMenuCamLeft, "menu_cam_left", "Camera / Map Cursor Left", "k", "none" },
        { Id::KeyMenuCamRight, "menu_cam_right", "Camera / Map Cursor Right", "semicolon", "none" },
        { Id::KeyMenuTrax, "menu_trax", "EA Trax / L-Stick", "z", "none" },
        { Id::KeyMenuExtraRS, "menu_extra_rs", "R-Stick Click", "c", "none" },
    };
    static_assert(std::size(defaults) == gk::kOperations, "one test row per operation");

    size_t previous = size_t(Id::WheelSettingsVersion);
    std::map<uint16_t, std::string> usedByContext[3];
    for (size_t idx = 0; idx < std::size(defaults); idx++)
    {
        const Default& d = defaults[idx];
        const Option& o = Info(d.id);
        const Option& o2 = Info(Id(size_t(d.id) + 1));
        CHECK(std::string_view(o.key) == d.key, "%s", o.key);
        CHECK(std::string_view(o2.key) == std::string(d.key) + "_2", "%s_2", d.key);
        CHECK(o2.type == Type::Key && std::string_view(o.label) == d.label && std::string_view(o2.label) == d.label, "%s labels", d.key);
        CHECK(o.defaultValue == double(Code(d.first)) && o2.defaultValue == double(Code(d.second)), "%s defaults", d.key);
        CHECK(size_t(d.id) == previous + 1, "%s order", o.key);
        previous = size_t(d.id) + 1;

        auto& used = usedByContext[size_t(gk::kEntries[idx].context)];
        for (uint16_t c : { Code(d.first), Code(d.second) })
            if (c != keynames::kNone)
                CHECK(used.emplace(c, d.key).second, "default key collision for %s (%s vs %s)",
                    keynames::Token(c), used[c].c_str(), d.key);
    }
    CHECK(std::string_view(Info(Id(previous + 1)).table) == "controller", "controller follows keys");

#ifdef _WIN32
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("speedbreaker-keys-" + std::to_string(_getpid()));
    std::error_code scratchError;
    std::filesystem::remove_all(dir, scratchError);
    if (!std::filesystem::create_directory(dir, scratchError))
        return 2;
#else
    std::string pattern = (std::filesystem::temp_directory_path() / "speedbreaker-keys-XXXXXX").string();
    if (!mkdtemp(pattern.data()))
        return 2;
    const std::filesystem::path dir = pattern;
#endif
    const std::filesystem::path file = dir / "settings.toml";

    // New [keys] load, validation, Save/Load round-trip.
    {
        std::ofstream f(file);
        f << "[keys]\n"
             "accelerate = \"up\"\n"
             "brake = \"Keypad_1\"\n"
             "steer_left_2 = \"none\"\n"
             "pause = \"escape\"\n"
             "menu_cam_left = \"K\"\n"
             "menu_cam_up = \"LEFT_SHIFT\"\n"
             "ebrake = \"Left Shift\"\n"
             "nitrous = 42\n"
             "speedbreaker = true\n"
             "camera = \"f1\"\n"
             "look_back = \"left_gui\"\n";
    }
    CHECK(Load(file), "loads: %s", LastError().c_str());
    CHECK(GetInt(Id::KeyAccelerate) == Code("up"), "accelerate -> up");
    CHECK(GetInt(Id::KeyBrake) == Code("keypad_1"), "brake -> keypad_1");
    CHECK(GetInt(Id::KeySteerLeft2) == keynames::kNone, "steer_left_2 -> none");
    CHECK(GetInt(Id::KeyPause) == Code("escape"), "pause -> escape");
    CHECK(GetInt(Id::KeyMenuCamLeft) == Code("k"), "menu_cam_left -> k");
    CHECK(GetInt(Id::KeyMenuCamUp) == Code("left_shift"), "menu_cam_up -> left_shift");
    CHECK(GetInt(Id::KeyEbrake) == Code("space"), "invalid string keeps default");
    CHECK(GetInt(Id::KeyNitrous) == Code("backspace"), "number keeps default");
    CHECK(GetInt(Id::KeySpeedbreaker) == Code("left_shift"), "bool keeps default");
    CHECK(GetInt(Id::KeyCamera) == Code("e") && GetInt(Id::KeyLookBack) == Code("left_ctrl"), "F1/GUI refused");
    CHECK(IsDefault(Id::KeyCamera) && !IsDefault(Id::KeyAccelerate), "IsDefault");

    // Key Set validation including Escape.
    CHECK(Set(Id::KeyEbrake, Code("return")) == SetResult::Applied, "set return");
    CHECK(Set(Id::KeyEbrake, Code("return")) == SetResult::Unchanged, "same key");
    CHECK(Set(Id::KeyPause, Code("p")) == SetResult::Applied &&
          Set(Id::KeyPause, Code("escape")) == SetResult::Applied &&
          GetInt(Id::KeyPause) == Code("escape"), "set escape");
    CHECK(Set(Id::KeyEbrake, keynames::kNone) == SetResult::Applied && GetInt(Id::KeyEbrake) == 0, "none");
    CHECK(Set(Id::KeyEbrake, 58) == SetResult::Invalid && Set(Id::KeyEbrake, 227) == SetResult::Invalid, "reserved keys refused");
    CHECK(Set(Id::KeyEbrake, double(Code("return")) + 0.5) == SetResult::Invalid && Set(Id::KeyEbrake, NAN) == SetResult::Invalid, "bad key values");
    CHECK(Reset(Id::KeyEbrake) == SetResult::Applied && IsDefault(Id::KeyEbrake), "reset key");

    // ResolveKeys routes configured keys per context & Control Type.
    CHECK(Set(Id::KeyAccelerate, Code("g")) == SetResult::Applied, "set accelerate -> g");
    hid::KeyMask held;
    held.Set(Code("g"));
    CHECK(gk::ResolveKeys(held, 1, gk::Context::Driving).rightTrigger, "ResolveKeys Type 1 gas (g)");
    CHECK(gk::ResolveKeys(held, 2, gk::Context::Driving).buttons == km::button::A, "ResolveKeys Type 2 gas (A)");
    CHECK(gk::ResolveKeys(held, 5, gk::Context::Driving).axis[size_t(km::Axis::RY)] > 0.9f, "ResolveKeys Type 5 gas (R-Stick Up)");
    CHECK(gk::ResolveKeys(held, 1, gk::Context::Hud).buttons == 0 &&
          !gk::ResolveKeys(held, 1, gk::Context::Hud).rightTrigger, "ResolveKeys Driving key does not fire HUD");
    hid::KeyMask rawDrv, latchedDrv;
    rawDrv.Set(uint16_t(GetInt(Id::KeyAccelerate)));
    rawDrv.Set(uint16_t(GetInt(Id::KeySteerLeft)));
    rawDrv.Set(uint16_t(GetInt(Id::KeyEbrake)));
    rawDrv.Set(uint16_t(GetInt(Id::KeyReset)));
    rawDrv.Set(uint16_t(GetInt(Id::KeyCamera)));
    latchedDrv.Set(uint16_t(GetInt(Id::KeyCamera)));
    const km::Resolved resumedDrv = gk::ResolveKeys(latchedDrv, rawDrv, 1, gk::Context::Driving);
    CHECK(resumedDrv.rightTrigger && resumedDrv.axisSet[size_t(km::Axis::LX)] &&
          resumedDrv.axis[size_t(km::Axis::LX)] == -1.0f &&
          (resumedDrv.buttons & (km::button::A | km::button::Back)) == 0 &&
          (resumedDrv.buttons & km::button::RightShoulder) == km::button::RightShoulder,
          "Accelerate/Steer bypass transition latch while Ebrake/Reset stay latched");
    // Empty `keys` (e.g. closing SpeedBreaker's Settings window with W held): gas/steering still come through `rawKeys`.
    const km::Resolved afterSettingsDrv = gk::ResolveKeys(hid::KeyMask{}, rawDrv, 1, gk::Context::Driving);
    const km::Resolved afterSettingsMenu = gk::ResolveKeys(hid::KeyMask{}, rawDrv, 1, gk::Context::Menu);
    CHECK(afterSettingsDrv.rightTrigger && afterSettingsDrv.axis[size_t(km::Axis::LX)] == -1.0f &&
          (afterSettingsDrv.buttons & (km::button::A | km::button::Back)) == 0 &&
          afterSettingsMenu.buttons == 0,
          "Gas and steering pass through rawKeys after Settings closes while Reset/Menu stay latched");
    CHECK(Set(Id::KeyAccelerate, Code("up")) == SetResult::Applied, "restore accelerate -> up");

    CHECK(Save(file), "saves: %s", LastError().c_str());
    std::string text = ReadAll(file);
    CHECK(text.find("\n[keys]\n") != std::string::npos && text.find("accelerate = \"up\"\n") != std::string::npos &&
          text.find("menu_cam_right = \"semicolon\"\n") != std::string::npos, "[keys] written");

    CHECK(Set(Id::KeyEbrake, Code("backslash")) == SetResult::Applied && Set(Id::KeyReset, Code("apostrophe")) == SetResult::Applied, "symbol keys");
    CHECK(Save(file) && Load(file), "symbol round-trip");
    CHECK(GetInt(Id::KeyEbrake) == Code("backslash") && GetInt(Id::KeyReset) == Code("apostrophe") && GetInt(Id::MasterVolume) == 100, "values survived");

    // One-time v0.2.8 migration: loading a customized v0.2.8 settings.toml carries
    // legacy pad-named [keys] into matching operations across Driving, HUD, and Menus,
    // without touching unrelated keys, and persists migrated keys once via MigrateLegacyKeys().
    const std::filesystem::path legacyFile = dir / "legacy_v028.toml";
    {
        std::ofstream f(legacyFile);
        f << "[keys]\n"
             "right_trigger = \"i\"\n"
             "left_trigger = \"k\"\n"
             "left_stick_left = \"j\"\n"
             "left_stick_right = \"l\"\n"
             "left_stick_right_2 = \"none\"\n"
             "a = \"n\"\n"
             "b = \"m\"\n"
             "x = \"v\"\n"
             "y = \"c\"\n"
             "lb = \"u\"\n"
             "rb = \"tab\"\n"
             "start = \"f\"\n"
             "back = \"delete\"\n"
             "dpad_up = \"t\"\n"
             "dpad_down = \"g\"\n"
             "dpad_left = \"r\"\n"
             "dpad_right = \"y\"\n"
             "right_stick_up = \"1\"\n"
             "right_stick_down = \"2\"\n";
    }
    CHECK(Load(legacyFile), "loads v0.2.8 file: %s", LastError().c_str());
    CHECK(GetInt(Id::KeyAccelerate) == Code("i") && GetInt(Id::KeyMenuZoomIn) == Code("i"), "right_trigger -> accelerate + menu_zoom_in");
    CHECK(GetInt(Id::KeyBrake) == Code("k") && GetInt(Id::KeyMenuZoomOut) == Code("k"), "left_trigger -> brake + menu_zoom_out");
    CHECK(GetInt(Id::KeySteerLeft) == Code("j") && GetInt(Id::KeySteerLeft2) == Code("left") &&
          GetInt(Id::KeyMenuLeft2) == Code("j"), "left_stick_left -> steer_left (keeps steer_left_2 default) + menu_left_2");
    CHECK(GetInt(Id::KeySteerRight) == Code("l") && GetInt(Id::KeySteerRight2) == keynames::kNone &&
          GetInt(Id::KeyMenuRight2) == Code("l"), "left_stick_right + _2=none -> steer_right + steer_right_2=none + menu_right_2");
    CHECK(GetInt(Id::KeyEbrake) == Code("n") && GetInt(Id::KeySkipCutscene) == Code("n") &&
          GetInt(Id::KeyMenuAccept) == Code("n"), "a -> ebrake + skip_cutscene + menu_accept");
    CHECK(GetInt(Id::KeyNitrous) == Code("m") && GetInt(Id::KeyMenuBack) == Code("m"), "b -> nitrous + menu_back");
    CHECK(GetInt(Id::KeySpeedbreaker) == Code("v") && GetInt(Id::KeyMenuActionX) == Code("v"), "x -> speedbreaker + menu_action_x");
    CHECK(GetInt(Id::KeyLookBack) == Code("c") && GetInt(Id::KeyLookBack2) == Code("u") &&
          GetInt(Id::KeyMenuOptionY) == Code("c"), "y + lb -> look_back + look_back_2");
    CHECK(GetInt(Id::KeyCamera) == Code("tab") && GetInt(Id::KeyMenuNextTab) == Code("tab"), "rb -> camera + menu_next_tab");
    CHECK(GetInt(Id::KeyPause) == Code("f") && GetInt(Id::KeyMenuStart) == Code("f"), "start -> pause + menu_start");
    CHECK(GetInt(Id::KeyReset) == Code("delete") && GetInt(Id::KeyMenuBack2) == Code("delete"), "back -> reset + menu_back_2");
    CHECK(GetInt(Id::KeyEngage) == Code("t") && GetInt(Id::KeyMenuUp) == Code("t"), "dpad_up -> engage + menu_up");
    CHECK(GetInt(Id::KeyBlacklist) == Code("g") && GetInt(Id::KeyMenuDown) == Code("g"), "dpad_down -> blacklist + menu_down");
    CHECK(GetInt(Id::KeyWorldMap) == Code("r") && GetInt(Id::KeyMenuLeft) == Code("r"), "dpad_left -> world_map + menu_left");
    CHECK(GetInt(Id::KeySms) == Code("y") && GetInt(Id::KeyMenuRight) == Code("y"), "dpad_right -> sms + menu_right");
    CHECK(GetInt(Id::KeyShiftUp) == Code("1") && GetInt(Id::KeyMenuCamUp) == Code("1"), "right_stick_up -> shift_up + menu_cam_up");
    CHECK(GetInt(Id::KeyShiftDown) == Code("2") && GetInt(Id::KeyMenuCamDown) == Code("2"), "right_stick_down -> shift_down + menu_cam_down");
    CHECK(GetInt(Id::KeyMenuPrevTab) == Code("u"), "lb -> menu_prev_tab");

    CHECK(MigrateLegacyKeys() && !MigrateLegacyKeys(), "one-time MigrateLegacyKeys");
    const std::string migratedText = ReadAll(legacyFile);
    CHECK(migratedText.find("\nright_trigger =") == std::string::npos &&
          migratedText.find("\ndpad_up =") == std::string::npos &&
          migratedText.find("\naccelerate = \"i\"\n") != std::string::npos &&
          migratedText.find("\nlook_back_2 = \"u\"\n") != std::string::npos, "legacy keys replaced cleanly on disk");
    CHECK(Load(legacyFile) && !MigrateLegacyKeys() &&
          GetInt(Id::KeyAccelerate) == Code("i") && GetInt(Id::KeyLookBack2) == Code("u"),
        "migrated keys reload cleanly without re-migrating");

    // Edge case: v0.2.8 file with lb = "none" and y_2 customized -> look_back_2 takes y_2, menu_prev_tab = none.
    const std::filesystem::path legacyY2File = dir / "legacy_y2.toml";
    {
        std::ofstream f(legacyY2File);
        f << "[keys]\n"
             "y_2 = \"backslash\"\n"
             "lb = \"none\"\n";
    }
    CHECK(Load(legacyY2File) && GetInt(Id::KeyLookBack2) == Code("backslash") && GetInt(Id::KeyMenuPrevTab) == keynames::kNone &&
          GetInt(Id::KeyMenuBack2) == Code("escape"),
        "lb = none falls back to y_2 for look_back_2, menu_back_2 stays escape");

    // Control Type 2 legacy [keys] carryover: re-applies v0.2.8 pad bindings
    // for Type 2 once the profile Control Type is observed, instead of leaving Type 1.
    const std::filesystem::path legacyType2File = dir / "legacy_type2.toml";
    {
        std::ofstream f(legacyType2File);
        f << "[keys]\n"
             "a = \"w\"\n"
             "x = \"s\"\n"
             "b = \"space\"\n"
             "right_trigger = \"n\"\n"
             "left_trigger = \"left_shift\"\n"
             "lb = \"u\"\n"
             "rb = \"e\"\n"
             "y = \"left_ctrl\"\n"
             "back = \"delete\"\n";
    }
    CHECK(Load(legacyType2File) && HasPendingLegacyKeys() && LegacyKeysControlType() == 1,
          "legacy_type2 loads with Type 1 pending");
    CHECK(CarryLegacyKeysForControlType(2) && !CarryLegacyKeysForControlType(2),
          "CarryLegacyKeysForControlType(2) updates once");
    CHECK(GetInt(Id::KeyAccelerate) == Code("w") &&
          GetInt(Id::KeyBrake) == Code("s") &&
          GetInt(Id::KeyEbrake) == Code("space") &&
          GetInt(Id::KeyNitrous) == Code("n") &&
          GetInt(Id::KeySpeedbreaker) == Code("left_shift") &&
          GetInt(Id::KeyShiftDown) == Code("u") &&
          GetInt(Id::KeyShiftUp) == Code("e") &&
          GetInt(Id::KeyLookBack) == Code("left_ctrl") &&
          GetInt(Id::KeyLookBack2) == Code("q") &&
          GetInt(Id::KeySkipCutscene) == Code("w") &&
          GetInt(Id::KeyReset) == Code("delete") &&
          GetInt(Id::KeyMenuBack2) == Code("delete"),
          "Type 2 carries a->Accelerate, x->Brake, b->Ebrake, RT->Nitrous, LT->Speedbreaker, LB/RB->ShiftDown/Up, back->menu_back_2");
    CHECK(MigrateLegacyKeys() && !HasPendingLegacyKeys(), "MigrateLegacyKeys saves Type 2 carryover");
    const std::string t2Text = ReadAll(legacyType2File);
    CHECK(t2Text.find("\naccelerate = \"w\"\n") != std::string::npos &&
          t2Text.find("\nebrake = \"space\"\n") != std::string::npos &&
          t2Text.find("\nmenu_back_2 = \"delete\"\n") != std::string::npos &&
          t2Text.find("\nright_trigger =") == std::string::npos,
          "Type 2 migrated file persisted cleanly");

    // Control Type 6 (D-pad steer) legacy carryover: steering on D-pad Left/Right, HUD on L-Stick, LookBack2 keeps lb.
    const std::filesystem::path legacyType6File = dir / "legacy_type6.toml";
    {
        std::ofstream f(legacyType6File);
        f << "[keys]\n"
             "dpad_left = \"a\"\n"
             "dpad_right = \"d\"\n"
             "left_stick_up = \"i\"\n"
             "left_stick_left = \"j\"\n"
             "y = \"left_ctrl\"\n"
             "lb = \"u\"\n"
             "b_2 = \"p\"\n"
             "back = \"delete\"\n";
    }
    CHECK(Load(legacyType6File) && CarryLegacyKeysForControlType(6), "Type 6 carryover applies");
    CHECK(GetInt(Id::KeySteerLeft) == Code("a") && GetInt(Id::KeySteerRight) == Code("d") &&
          GetInt(Id::KeyEngage) == Code("i") && GetInt(Id::KeyWorldMap) == Code("j") &&
          GetInt(Id::KeyLookBack) == Code("left_ctrl") && GetInt(Id::KeyLookBack2) == Code("u") &&
          GetInt(Id::KeyMenuUp2) == Code("i") && GetInt(Id::KeyMenuBack2) == Code("p"),
          "Type 6 maps D-pad steer, L-Stick HUD, LookBack2<-lb, and prefers b_2 over back");

    // Early Save() on title screen before profile Control Type is known keeps old
    // v0.2.8 [keys] names on disk instead of overwriting them with Type 1 guesses.
    const std::filesystem::path legacyEarlyFile = dir / "legacy_early_save.toml";
    {
        std::ofstream f(legacyEarlyFile);
        f << "[keys]\n"
             "a = \"w\"\n"
             "back = \"delete\"\n";
    }
    CHECK(Load(legacyEarlyFile) && HasPendingLegacyKeys(), "early save test loads v0.2.8 keys");
    CHECK(Set(Id::MasterVolume, 55) == SetResult::Applied && Save() && !Dirty() && HasPendingLegacyKeys(),
          "early Save() saves non-key changes while keeping legacy keys pending");
    const std::string earlyText = ReadAll(legacyEarlyFile);
    const size_t earlyKeysAt = earlyText.find("\n[keys]\n");
    const size_t earlyCtrlAt = earlyText.find("\n[controller]\n");
    const std::string earlyKeysSection = (earlyKeysAt != std::string::npos && earlyCtrlAt != std::string::npos)
        ? earlyText.substr(earlyKeysAt, earlyCtrlAt - earlyKeysAt) : std::string{};
    CHECK(earlyText.find("master_volume = 55") != std::string::npos &&
          earlyKeysSection.find("\na = \"w\"\n") != std::string::npos &&
          earlyKeysSection.find("\nback = \"delete\"\n") != std::string::npos &&
          earlyKeysSection.find("\nebrake =") == std::string::npos &&
          earlyKeysSection.find("\naccelerate =") == std::string::npos,
          "early Save() preserves v0.2.8 key names in [keys] without writing guessed Type 1 keys");
    CHECK(Load(legacyEarlyFile) && HasPendingLegacyKeys() && GetInt(Id::MasterVolume) == 55,
          "early-saved file reloads with old keys intact");
    CHECK(ConfirmLegacyControlType(2) &&
          GetInt(Id::KeyAccelerate) == Code("w") &&
          GetInt(Id::KeyEbrake) == Code("space") &&
          GetInt(Id::KeyMenuBack2) == Code("delete"),
          "Type 2 observed after early save carries a->Accelerate cleanly");
    CHECK(MigrateLegacyKeys() && !HasPendingLegacyKeys(), "final save drops old names once Type 2 confirmed");
    const std::string finalizedText = ReadAll(legacyEarlyFile);
    const size_t finKeysAt = finalizedText.find("\n[keys]\n");
    const size_t finCtrlAt = finalizedText.find("\n[controller]\n");
    const std::string finKeysSection = (finKeysAt != std::string::npos && finCtrlAt != std::string::npos)
        ? finalizedText.substr(finKeysAt, finCtrlAt - finKeysAt) : std::string{};
    CHECK(finKeysSection.find("\naccelerate = \"w\"\n") != std::string::npos &&
          finKeysSection.find("\nebrake = \"space\"\n") != std::string::npos &&
          finKeysSection.find("\nmenu_back_2 = \"delete\"\n") != std::string::npos &&
          finKeysSection.find("\na = \"w\"\n") == std::string::npos,
          "finalized file writes operation format in [keys] and removes legacy keys");

    // Optional non-#27 secondary and primary Xbox 360 bindings resolve cleanly per context.
    for (const auto& o : Options())
        if (std::string_view(o.table) == "controller")
            Reset(o.id);
    Set(Id::PadSteerLeft2, double(int32_t(km::Control::DpadLeft)));
    Set(Id::PadMenuAccept2, double(int32_t(km::Control::RightTrigger)));
    Set(Id::PadMenuUp2, double(int32_t(km::Control::LeftStickUp)));
    hid::BasePad padSecBase{};
    padSecBase.buttons = km::button::DpadLeft;
    padSecBase.rt = 1.0f;
    padSecBase.axes[size_t(km::Axis::LY)] = 0.9f;
    const km::Resolved drvPadSec = gk::ResolvePadSecondaries(padSecBase, 1, gk::Context::Driving);
    const km::Resolved menuPadSec = gk::ResolvePadSecondaries(padSecBase, 1, gk::Context::Menu);
    CHECK(drvPadSec.axisSet[size_t(km::Axis::LX)] && drvPadSec.axis[size_t(km::Axis::LX)] == -1.0f &&
          (drvPadSec.buttons & km::button::A) == 0,
          "Steer Left secondary resolves cleanly in Driving without Menu bleed");
    CHECK((menuPadSec.buttons & (km::button::A | km::button::DpadUp)) == (km::button::A | km::button::DpadUp) &&
          !menuPadSec.axisSet[size_t(km::Axis::LX)],
          "Menu Accept + L-Stick Up secondaries resolve cleanly in Menu without Driving bleed");

    // Non-#27 Primary overrides remap Menu swap, Steer analog axis, and HUD isolation safely.
    Set(Id::PadMenuAccept, double(int32_t(km::Control::B)));
    Set(Id::PadMenuBack, double(int32_t(km::Control::A)));
    Set(Id::PadSteerLeft, double(int32_t(km::Control::RightStickLeft)));
    Set(Id::PadPause, double(int32_t(km::Control::Back)));
    Set(Id::PadSkipCutscene, double(int32_t(km::Control::Y)));
    CHECK(gk::HasMenuPadPrimary() && gk::HasExtraDrivingPrimary(), "custom primary flags active");

    hid::BasePad rawMenu{};
    rawMenu.buttons = km::button::B;
    const hid::BasePad remappedMenu = gk::RemapPadBase(rawMenu, 1, gk::Context::Menu);
    CHECK(remappedMenu.buttons == km::button::A, "Menu Accept <-> Back swap turns physical B into A");
    const hid::BasePad untouchedDrv = gk::RemapPadBase(rawMenu, 1, gk::Context::Driving);
    CHECK(untouchedDrv.buttons == km::button::B, "Menu swap does NOT alter Driving buttons");

    hid::BasePad rawSteer{};
    rawSteer.axes[size_t(km::Axis::LX)] = -0.5f;   // ignored since SteerLeft moved off L-Stick
    rawSteer.axes[size_t(km::Axis::RX)] = -0.75f;  // drives SteerLeft analog smoothly
    const hid::BasePad remappedSteer = gk::RemapPadBase(rawSteer, 1, gk::Context::Driving);
    CHECK(std::fabs(remappedSteer.axes[size_t(km::Axis::LX)] - (-0.75f)) < 1e-5f, "remapped SteerLeft carries analog magnitude");

    hid::BasePad rawHud{};
    rawHud.buttons = km::button::A | km::button::Y | km::button::Back;
    const hid::BasePad remappedHud = gk::RemapPadBase(rawHud, 1, gk::Context::Hud);
    CHECK((remappedHud.buttons & (km::button::A | km::button::Start)) == (km::button::A | km::button::Start) &&
          (remappedHud.buttons & (km::button::Back | km::button::Y)) == (km::button::Back | km::button::Y),
          "HUD Pause=Back & SkipCutscene=Y drive Start & A");
    hid::BasePad rawHudOnlyA{};
    rawHudOnlyA.buttons = km::button::A;
    CHECK((gk::RemapPadBase(rawHudOnlyA, 1, gk::Context::Hud).buttons & km::button::A) == 0,
          "physical A no longer fires SkipCutscene once moved to Y");

    const game::controller::Layout hudEngageOnA = game::controller::Assign(
        game::controller::DefaultLayout(), game::controller::Action::Engage, game::controller::Input::A);
    hid::BasePad rawHudPhysicalA{};
    rawHudPhysicalA.buttons = km::button::A;
    const hid::BasePad splitHudKeepA = gk::RemapPadBase(rawHudPhysicalA, 1, gk::Context::Hud, true, hudEngageOnA);
    CHECK((splitHudKeepA.buttons & km::button::A) != 0,
          "Split #27 HUD Engage=A preserves physical A even when SkipCutscene moved to Y");

    std::filesystem::remove_all(dir);
    printf("%s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
