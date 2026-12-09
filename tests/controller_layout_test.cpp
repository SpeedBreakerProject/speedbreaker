// Tests for game/controller_layout.h and game/controller_hash.h (Settings > Controls > Controller, GitHub #27): the
// game's attrib keys, the inputs and actions, a layout's rules (one input per action, assigning swaps, defaults,
// normalizing a file's or the environment's layout), the controls picture's slots, and the [controller] options in
// user/settings.cpp (keys, defaults, the round trip through settings.toml, Reset).
#include <game/controller_layout.h>
#include <user/settings.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace game::controller;

static Layout With(std::initializer_list<std::pair<Action, Input>> changes)
{
    Layout l = DefaultLayout();
    for (auto [a, i] : changes)
        l[size_t(a)] = i;
    return l;
}

int main(int argc, char** argv)
{
    // The hashes: feelbadinc's keys from the game (PR #109's runtime/game/fixes.cpp), and the class key the map
    // builder passes (lis r3,11758; ori r3,r3,6552 in sub_8239D8F0).
    static_assert(hash::Key32("GAMEACTION_GAS") == 0x06525329 && hash::Key32("GAMEACTION_NOS") == 0xABC46A0F);
    CHECK(hash::Key32("GAMEACTION_BRAKE") == 0x82A9B7D8 && hash::Key32("GAMEACTION_HANDBRAKE") == 0x1AAF2C13 &&
        hash::Key32("GAMEACTION_GAMEBREAKER") == 0x98D605B8 && hash::Key32("CAMERAACTION_LOOKBACK") == 0x8DC18FAF &&
        hash::Key32("CAMERAACTION_CHANGE") == 0x2F478795 && hash::Key32("GAMEACTION_SHIFTUP") == 0x06DBD3C3 &&
        hash::Key32("GAMEACTION_SHIFTDOWN") == 0x50638735 && hash::Key32("HUDACTION_ENGAGE_EVENT") == 0xBBAB56EF &&
        hash::Key32("HUDACTION_PAD_LEFT") == 0xE2D51BDC && hash::Key32("HUDACTION_PAD_RIGHT") == 0x713C8F5C &&
        hash::Key32("HUDACTION_PAD_DOWN") == 0x112B5D2D, "feelbadinc's action keys");
    CHECK(hash::Key32("controller") == 0x2DEE1998, "the class: %08X", hash::Key32("controller"));
    // An input's StringKey: 64-bit hash (high, low), then the 32-bit one (feelbadinc's records).
    struct { const char* name; uint32_t ids[3]; } inputs[] = {
        { "A", { 0x61E1B0BB, 0x80F12F70, 0x48FC13CF } }, { "B", { 0x2B5A6A57, 0xADF315F3, 0xB2ED475C } },
        { "X", { 0x2CDDC4B6, 0xFB6A597B, 0xE1338132 } }, { "Y", { 0x9C3A7275, 0x10D0A3BD, 0x4D917D0F } },
        { "Black", { 0xFCA03E74, 0x510FD477, 0xB2AE322C } }, { "White", { 0xB0267E91, 0x93C47837, 0x30BF88B3 } },
        { "L", { 0xD163F591, 0xE00E5C1A, 0xE9195336 } }, { "R", { 0x11B730F9, 0xBEE9739B, 0xB62B540F } },
        { "ARY_U", { 0x67C2F1B5, 0x73B1CF5C, 0x7C1D0B82 } }, { "ARY_D", { 0x0CF006D1, 0x01109F79, 0x41A218C3 } },
        { "RThumb", { 0xDA6456EF, 0xE751C392, 0xAFA0BD9E } }, { "ALX_L", { 0xD9F3C916, 0xBE968E6C, 0xEB417D4D } },
        { "DUp", { 0x076010AA, 0x264C6514, 0x5AC3F396 } }, { "DDown", { 0xE7367324, 0x3C719305, 0x3FB3C47C } },
        { "DLeft", { 0xA7041223, 0x59B11FE6, 0x3859BBB1 } }, { "DRight", { 0x71A5F5D0, 0x058A2BD5, 0x574BE632 } },
    };
    for (const auto& in : inputs)
    {
        const uint64_t h64 = hash::Key64(in.name);
        CHECK(uint32_t(h64 >> 32) == in.ids[0] && uint32_t(h64) == in.ids[1] && hash::Key32(in.name) == in.ids[2],
            "%s: %08X %08X %08X", in.name, uint32_t(h64 >> 32), uint32_t(h64), hash::Key32(in.name));
    }
    // Longer than a block (12 and 24 bytes): the hashes' loops, against values the game's data gives
    // (dump-bindings.txt: Back, LThumb, Start were matched by the same functions in tools/img.py, h64.py).
    CHECK(hash::Key32("FRONTENDACTION_RTRIGGER") == 0x8D005B54 && hash::Key32("DEBUGACTION_TOGGLEDEMOCAMERAS") == 0xEDD2A2F3,
        "lookup2 past 12 bytes");

    // The inputs: in order, each named in the game's records once, with a token and a label of its own; buttons
    // have one XInput bit, triggers and stick directions none.
    std::set<std::string> tokens, labels, attribs;
    for (size_t i = 0; i < kInputs; i++)
    {
        const InputInfo& in = kInputTable[i];
        CHECK(size_t(in.input) == i, "input %zu in order", i);
        CHECK(tokens.insert(in.token).second && labels.insert(in.label).second && attribs.insert(in.attrib).second, "input %zu unique", i);
        if (in.kind == Kind::Button)
            CHECK(in.button && (in.button & (in.button - 1)) == 0, "%s: one bit", in.token);
        else
            CHECK(in.button == 0, "%s: no bit", in.token);
    }
    CHECK(kInputs == 19, "%zu inputs", kInputs);
    for (const char* never : { "start", "ls_left", "ls_right", "ls_up", "ls_down" })
        CHECK(!tokens.count(never), "%s is not offered (Start pauses, the left stick steers)", never);

    // The actions: configuration 1's bindings (the game's data, AD37E45A and 26190AC6).
    const Layout def = DefaultLayout();
    CHECK(Valid(def), "the default is a layout");
    CHECK(def[size_t(Action::Gas)] == Input::RT && def[size_t(Action::Brake)] == Input::LT && def[size_t(Action::Ebrake)] == Input::A &&
        def[size_t(Action::Nitrous)] == Input::B && def[size_t(Action::Speedbreaker)] == Input::X &&
        def[size_t(Action::ShiftUp)] == Input::RightStickUp && def[size_t(Action::ShiftDown)] == Input::RightStickDown &&
        def[size_t(Action::Camera)] == Input::RB && def[size_t(Action::LookBack)] == Input::Y && def[size_t(Action::LookBack2)] == Input::LB &&
        def[size_t(Action::Reset)] == Input::Back && def[size_t(Action::Engage)] == Input::DpadUp &&
        def[size_t(Action::PadLeft)] == Input::DpadLeft && def[size_t(Action::PadRight)] == Input::DpadRight &&
        def[size_t(Action::PadDown)] == Input::DpadDown, "configuration 1");
    CHECK(Info(Action::LookBack).attrib == std::string("CAMERAACTION_LOOKBACK") && Info(Action::LookBack2).attrib == std::string("CAMERAACTION_LOOKBACK"),
        "Look Back's two rows are one attribute");
    // One attribute's rows give its records in page order: Look Back's are Y, then LB, as the game's own (the records
    // controller_remap.cpp writes were compared with the game's own in a logged swap).
    CHECK(size_t(Action::LookBack) < size_t(Action::LookBack2) && def[size_t(Action::LookBack)] == Input::Y, "Look Back's record order");
    for (const ActionInfo& a : kActionTable)
        CHECK(a.hud == (std::string(a.attrib).rfind("HUDACTION_", 0) == 0), "%s: HUD or not by its name", a.attrib);
    CHECK(Info(Action::Gas).flag == 0 && Info(Action::Nitrous).flag == 0 && Info(Action::Speedbreaker).flag == 1 &&
        Info(Action::Camera).flag == 1 && Info(Action::Camera).deadzone == 0.3f && Info(Action::LookBack).deadzone == 0.3f,
        "the data's flags and deadzones");
    // Gas and Brake on a stick: the deadzone configuration 5 has (0.46); a press-action keeps its own.
    CHECK(RecordDeadzone(Info(Action::Gas), Input::RightStickUp) == 0.46f && RecordDeadzone(Info(Action::Gas), Input::RT) == 0.0f &&
        RecordDeadzone(Info(Action::Gas), Input::A) == 0.0f && RecordDeadzone(Info(Action::ShiftUp), Input::RightStickUp) == 0.0f &&
        RecordDeadzone(Info(Action::LookBack), Input::RightStickDown) == 0.46f, "deadzones");

    // Conflicts and swaps: assigning a used input swaps the two actions; a free one moves the action; the same one
    // changes nothing; nothing is ever unbound or doubled.
    {
        // GitHub #27's example: Speedbreaker on B, Nitrous on X.
        Layout l = Assign(def, Action::Speedbreaker, Input::B);
        CHECK(l[size_t(Action::Speedbreaker)] == Input::B && l[size_t(Action::Nitrous)] == Input::X && Valid(l), "#27: swapped");
        CHECK(Assign(def, Action::Nitrous, Input::X) == l, "the same layout from the other row");
        CHECK(!IsDefault(l) && IsDefault(Assign(l, Action::Nitrous, Input::B)), "and back");
        Layout m = Assign(def, Action::Speedbreaker, Input::RightStickClick);  // free
        CHECK(m[size_t(Action::Speedbreaker)] == Input::RightStickClick && ActionOn(m, Input::X) == Action::Count && Valid(m), "free input");
        CHECK(Assign(def, Action::Gas, Input::RT) == def, "its own input");
        Layout n = Assign(def, Action::Gas, Input::A);  // gas on a button, e-brake on the trigger
        CHECK(n[size_t(Action::Gas)] == Input::A && n[size_t(Action::Ebrake)] == Input::RT && Valid(n), "gas on A");
        Layout h = Assign(def, Action::Nitrous, Input::DpadUp);  // a driving action on the HUD's D-pad: the HUD action moves
        CHECK(h[size_t(Action::Engage)] == Input::B && Valid(h), "HUD and driving share one layout");
        // Every assignment from every layout reached so far stays valid.
        Layout walk = def;
        for (size_t step = 0; step < 400; step++)
        {
            walk = Assign(walk, Action((step * 7) % kActions), Input((step * 11) % kInputs));
            if (!Valid(walk))
            {
                CHECK(false, "step %zu", step);
                break;
            }
        }
    }

    // Reset: the default layout, which means the game's own controls.
    CHECK(IsDefault(DefaultLayout()), "reset");

    // Normalize: a valid layout as it is; a doubled input keeps the first action (page order), the second takes its
    // default if free, else the first free input; out-of-range values the same.
    {
        Layout dup = With({ { Action::Nitrous, Input::X } });  // Speedbreaker's X too
        Layout n = Normalize(dup);
        CHECK(Valid(n) && n[size_t(Action::Nitrous)] == Input::X, "the first keeps X");
        CHECK(n[size_t(Action::Speedbreaker)] == Input::B, "Speedbreaker takes the free default... %s", Info(n[size_t(Action::Speedbreaker)]).token);
        Layout both = With({ { Action::Nitrous, Input::X }, { Action::Ebrake, Input::B } });  // B is E-Brake's now: X's Speedbreaker...
        Layout m = Normalize(both);
        CHECK(Valid(m) && m[size_t(Action::Ebrake)] == Input::B && m[size_t(Action::Nitrous)] == Input::X, "earlier rows keep theirs");
        CHECK(m[size_t(Action::Speedbreaker)] == Input::A, "Speedbreaker: its X taken, its default taken, the first free one (A, E-Brake's old)");
        Layout bad = def;
        bad[size_t(Action::Camera)] = Input(200);
        CHECK(Normalize(bad) == def, "out of range: its default");
        CHECK(Normalize(def) == def && Normalize(With({ { Action::Speedbreaker, Input::B }, { Action::Nitrous, Input::X } })) ==
            With({ { Action::Speedbreaker, Input::B }, { Action::Nitrous, Input::X } }), "valid ones unchanged");
    }

    // The controls picture: each slot names the action on its input; configuration 1's own layout names its own
    // actions; with the right stick's click used and its up not, the click goes where the picture of configurations
    // 2 and 4 draws it.
    {
        const Picture p = PictureOf(def);
        CHECK(p.shownAs == 0, "configuration 1's picture");
        for (const ActionInfo& a : kActionTable)
            CHECK(p.slots[size_t(a.slot)] == a.action, "%s on its slot", a.attrib);
        CHECK(p.slots[size_t(Slot::LS)] == Action::Count && p.slots[size_t(Slot::Start)] == Action::Count, "left stick and Start: the game's");
        Layout l = Assign(def, Action::Speedbreaker, Input::B);
        const Picture q = PictureOf(l);
        CHECK(q.slots[size_t(Slot::B)] == Action::Speedbreaker && q.slots[size_t(Slot::X)] == Action::Nitrous, "#27's picture");
        Layout c = Assign(Assign(def, Action::Camera, Input::RightStickClick), Action::ShiftUp, Input::RB);
        const Picture r = PictureOf(c);
        CHECK(r.shownAs == 1 && r.slots[size_t(Slot::RsUp)] == Action::Camera && r.slots[size_t(Slot::RB)] == Action::ShiftUp, "the click's picture");
        Layout u = Assign(def, Action::Camera, Input::RightStickClick);  // both the click and up: up's picture, the click unnamed
        CHECK(PictureOf(u).shownAs == 0 && PictureOf(u).slots[size_t(Slot::RsUp)] == Action::ShiftUp, "up wins the slot");
    }

    // The options: one per action, in order, the [controller] table, the default input, hidden (the page draws them),
    // live, an environment variable each; every input a value of each, saved by its token.
    for (size_t i = 0; i < kActions; i++)
    {
        const settings::Option& o = settings::Info(kActionTable[i].id);
        CHECK(o.table == std::string("controller") && o.category == settings::Category::Controls && o.type == settings::Type::Enum &&
            o.hidden && o.apply == settings::Apply::Live && o.env && o.entries.size() == kInputs, "%s", o.key);
        CHECK(o.defaultValue == double(int32_t(kActionTable[i].defaultInput)), "%s: default", o.key);
        for (size_t k = 0; k < kInputs; k++)
            CHECK(o.entries[k].value == int32_t(k) && o.entries[k].token == std::string(kInputTable[k].token), "%s entry %zu", o.key, k);
    }
    CHECK(settings::Find("controller", "nitrous") == &settings::Info(settings::Id::PadNitrous) &&
        settings::Find("controller", "look_back_2") == &settings::Info(settings::Id::PadLookBack2), "keys");

    // The round trip: #27's layout set, saved, loaded back; Reset puts the defaults back; a hand edit that doubles an
    // input loads normalized.
    {
        const std::filesystem::path dir = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / "controller_layout_test";
        std::filesystem::create_directories(dir);
        const std::filesystem::path file = dir / "settings.toml";
        settings::Load(file);
        CHECK(IsDefault(StoredLayout()) && IsDefault(EffectiveLayout()), "no file: the default");
        const Layout want = Assign(def, Action::Speedbreaker, Input::B);
        for (size_t i = 0; i < kActions; i++)
            settings::Set(kActionTable[i].id, double(int32_t(want[i])));
        CHECK(StoredLayout() == want && EffectiveLayout() == want, "set");
        CHECK(settings::Save(file), "saved");
        std::stringstream text;
        {
            std::ifstream in(file);
            text << in.rdbuf();
        }  // closed first: Windows refuses to remove a file that is still open
        CHECK(text.str().find("[controller]") != std::string::npos && text.str().find("speedbreaker = \"b\"") != std::string::npos &&
            text.str().find("nitrous = \"x\"") != std::string::npos, "the file: %s", text.str().substr(text.str().find("[controller]")).substr(0, 200).c_str());
        for (size_t i = 0; i < kActions; i++)
            settings::Reset(kActionTable[i].id);
        CHECK(IsDefault(StoredLayout()), "reset");
        settings::Load(file);
        CHECK(StoredLayout() == want, "loaded back");
        // A hand edit: X twice.
        std::string edited = text.str();
        const size_t at = edited.find("nitrous = \"x\"");
        edited.replace(at, std::string("nitrous = \"x\"").size(), "nitrous = \"b\"");
        const size_t at2 = edited.find("speedbreaker = \"b\"");
        edited.replace(at2, std::string("speedbreaker = \"b\"").size(), "speedbreaker = \"x\"");
        const size_t at3 = edited.find("ebrake = \"a\"");
        edited.replace(at3, std::string("ebrake = \"a\"").size(), "ebrake = \"x\"");
        std::ofstream(file) << edited;
        settings::Load(file);
        const Layout got = StoredLayout();
        CHECK(Valid(got) && got[size_t(Action::Ebrake)] == Input::X && got[size_t(Action::Nitrous)] == Input::B &&
            got[size_t(Action::Speedbreaker)] == Input::A, "a doubled X loads as a layout (E-Brake keeps it, Speedbreaker gets A)");
        std::error_code removed;
        std::filesystem::remove(file, removed);  // the test's own scratch file
        CHECK(!removed, "the scratch file removed: %s", removed.message().c_str());
    }

    if (g_failures)
    {
        printf("controller_layout_test: %d failures\n", g_failures);
        return 1;
    }
    printf("controller_layout_test: all passed\n");
    return 0;
}
