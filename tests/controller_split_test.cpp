// Tests for game/controller_split.h (Settings > Controls > Controller, GitHub #27, round 2): with a controller layout in
// use, the keyboard's and a wheel's presses keep the game's own bindings while the controller's follow the layout; and
// ui/controls_legend.h (the Controls page's footer: no "Y: clear" on the Controller rows, and a waiting row's own).
//
// The game's side is modelled as it reads a map (sub_8239DB08, sub_8239DD68): each entry reads its input's value, a
// "value" entry (flag 0) passes it on, a "press" entry (flag 1) is 1 from 0.5 up; an action is its entries' largest.
#include <game/controller_split.h>
#include <ui/controls_legend.h>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <random>
#include <string_view>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace game::controller;
namespace sp = game::controller::split;

namespace
{
    // The device inputs, by name (the table's order: kDeviceInputs).
    size_t In(std::string_view name)
    {
        for (size_t i = 0; i < sp::kDeviceInputCount; i++)
            if (name == sp::kDeviceInputs[i].name)
                return i;
        printf("  no device input %.*s\n", int(name.size()), name.data());
        return 0;
    }

    // Some of the game's action numbers (made up: the split only compares them).
    enum : int32_t { kSteerL = 1, kSteerR = 2, kGas = 10, kBrake = 11, kEbrake = 12, kNos = 13, kBreaker = 14, kCamera = 15, kLookBack = 16 };
    constexpr int32_t kActionsModelled[] = { kSteerL, kSteerR, kGas, kBrake, kEbrake, kNos, kBreaker, kCamera, kLookBack };

    struct Binding { int32_t action; size_t input; int flag; };
    using Map = std::vector<Binding>;

    // The game's own Control Type 1 (stick), as its data has it (NFSMW_CONTROLLER_LOG=all dumps it).
    Map OwnMap()
    {
        return { { kSteerL, In("ALX_L"), 0 }, { kSteerR, In("ALX_R"), 0 }, { kGas, In("R"), 0 }, { kBrake, In("L"), 0 },
                 { kEbrake, In("A"), 0 }, { kNos, In("B"), 0 }, { kBreaker, In("X"), 1 }, { kCamera, In("White"), 1 },
                 { kLookBack, In("Y"), 0 }, { kLookBack, In("Black"), 0 } };
    }

    // GitHub #27's layout: Speedbreaker on B, Nitrous on X (built from Control Type 1: steering stays on the stick).
    Map SwapMap()
    {
        Map m = OwnMap();
        for (Binding& b : m)
            if (b.action == kNos)
                b.input = In("X");
            else if (b.action == kBreaker)
                b.input = In("B");
        return m;
    }

    float Read(const Binding& b, const float* values)
    {
        const float v = values[b.input];
        return b.flag == 0 ? v : v >= 0.5f ? 1.0f : 0.0f;
    }

    std::vector<sp::Entry> Entries(const Map& m, const float* values)
    {
        std::vector<sp::Entry> e;
        for (const Binding& b : m)
            e.push_back({ b.action, Read(b, values) });
        return e;
    }

    float ActionValue(const std::vector<sp::Entry>& entries, int32_t action)
    {
        float v = 0.0f;
        for (const sp::Entry& e : entries)
            if (e.action == action)
                v = std::max(v, e.value);
        return v;
    }

    // One read of a map as the hook does it: off (no layout: the holder has the game's own map, read as it is), or the
    // layout's map with the split when Wanted.
    std::vector<sp::Entry> ReadMap(bool layout, const float* merged, const hid::Sources& src)
    {
        if (!layout)
            return Entries(OwnMap(), merged);
        if (!sp::Wanted(true, true, 0, src))
            return Entries(SwapMap(), merged);
        float pad[sp::kDeviceInputCount], key[sp::kDeviceInputCount];
        for (size_t i = 0; i < sp::kDeviceInputCount; i++)
        {
            pad[i] = sp::ControllerValue(merged[i], src, &sp::kDeviceInputs[i]);
            key[i] = sp::KeyboardValue(merged[i], src, &sp::kDeviceInputs[i]);
        }
        std::vector<sp::Entry> entries = Entries(SwapMap(), pad);
        const std::vector<sp::Entry> own = Entries(OwnMap(), key);
        CHECK(sp::Merge(entries, own) == 0, "an own-map action with no layout entry");
        return entries;
    }

    // hid/input.cpp's merge of the two (key_map.h: buttons OR in; a key replaces a trigger or an axis), as the device's
    // values: the controller's state, then the keyboard's on top.
    struct State
    {
        uint16_t padButtons = 0, keyButtons = 0;
        float padLt = 0, padRt = 0, padLx = 0;  // padLx: -1..1
        bool keyLt = false, keyRt = false;
        float keyLx = 0;   // -1, 0, 1 while keyAxis
        bool keyAxis = false;
        bool wheel = false;
    };

    void Merged(const State& s, float* v, hid::Sources& src)
    {
        for (size_t i = 0; i < sp::kDeviceInputCount; i++)
            v[i] = 0.0f;
        const uint16_t buttons = s.padButtons | s.keyButtons;
        for (size_t i = 0; i < sp::kDeviceInputCount; i++)
            if (sp::kDeviceInputs[i].part == sp::Part::Button)
                v[i] = (buttons & sp::kDeviceInputs[i].bit) ? 1.0f : 0.0f;
        v[In("L")] = s.keyLt ? 1.0f : s.padLt;
        v[In("R")] = s.keyRt ? 1.0f : s.padRt;
        const float lx = s.keyAxis ? s.keyLx : s.padLx;
        v[In("ALX_L")] = lx < 0 ? -lx : 0.0f;
        v[In("ALX_R")] = lx > 0 ? lx : 0.0f;
        src = {};
        src.wheel = s.wheel;
        src.padButtons = s.wheel ? 0 : s.padButtons;
        src.keyButtons = s.keyButtons;
        src.keyLeftTrigger = s.keyLt;
        src.keyRightTrigger = s.keyRt;
        src.keyAxes = s.keyAxis ? 1 : 0;
    }

    // The action values a state gives, off or with #27's layout.
    std::vector<float> Actions(bool layout, const State& s)
    {
        float v[sp::kDeviceInputCount];
        hid::Sources src;
        Merged(s, v, src);
        const std::vector<sp::Entry> e = ReadMap(layout, v, src);
        std::vector<float> out;
        for (int32_t a : kActionsModelled)
            out.push_back(ActionValue(e, a));
        return out;
    }

    float Action(bool layout, const State& s, int32_t action)
    {
        float v[sp::kDeviceInputCount];
        hid::Sources src;
        Merged(s, v, src);
        return ActionValue(ReadMap(layout, v, src), action);
    }
}

int main()
{
    // The device's inputs: all 24 of the game's input table, found by the key the device keeps (lookup2: the record keys'
    // hash::Key32, which round 1's test checks against feelbadinc's records: A is 48FC13CF there).
    CHECK(sp::kDeviceInputCount == 24, "%zu", sp::kDeviceInputCount);
    for (const sp::DeviceInput& in : sp::kDeviceInputs)
        CHECK(sp::Find(hash::Key32(in.name)) == &in, "%s", in.name);
    CHECK(sp::Find(0x48FC13CF) && !strcmp(sp::Find(0x48FC13CF)->name, "A"), "A's key");
    CHECK(sp::Find(hash::Key32("W_LEFT")) == nullptr && sp::Find(0) == nullptr, "not a device input");
    // Every button bit once; the axes in halves; one input per trigger.
    {
        uint32_t bits = 0;
        int halves[4] = {}, triggers = 0;
        for (const sp::DeviceInput& in : sp::kDeviceInputs)
        {
            if (in.part == sp::Part::Button)
            {
                CHECK(!(bits & in.bit) && std::popcount(unsigned(in.bit)) == 1, "%s's bit", in.name);
                bits |= in.bit;
            }
            if (in.part == sp::Part::Axis)
                halves[in.axis]++;
            triggers += in.part == sp::Part::LeftTrigger || in.part == sp::Part::RightTrigger;
        }
        CHECK(bits == 0xF3FF, "the 14 buttons: %04X", bits);
        CHECK(halves[0] == 2 && halves[1] == 2 && halves[2] == 2 && halves[3] == 2 && triggers == 2, "axes and triggers");
    }

    // The parts. Keyboard only: B held by the key.
    {
        hid::Sources s;
        s.keyButtons = 0x2000;
        const sp::DeviceInput* b = &sp::kDeviceInputs[In("B")];
        CHECK(sp::ControllerValue(1.0f, s, b) == 0.0f && sp::KeyboardValue(1.0f, s, b) == 1.0f, "keyboard only");
        const sp::DeviceInput* x = &sp::kDeviceInputs[In("X")];
        CHECK(sp::ControllerValue(1.0f, s, x) == 1.0f && sp::KeyboardValue(1.0f, s, x) == 0.0f, "an input the keyboard doesn't hold");
    }
    // Controller only.
    {
        hid::Sources s;
        s.padButtons = 0x2000;
        const sp::DeviceInput* b = &sp::kDeviceInputs[In("B")];
        CHECK(sp::ControllerValue(1.0f, s, b) == 1.0f && sp::KeyboardValue(1.0f, s, b) == 0.0f, "pad only");
        CHECK(!s.Any() && !sp::Wanted(true, true, 0, s), "the controller alone: no split");
    }
    // Both at once on one button: both parts have it.
    {
        hid::Sources s;
        s.padButtons = 0x2000;
        s.keyButtons = 0x2000;
        const sp::DeviceInput* b = &sp::kDeviceInputs[In("B")];
        CHECK(sp::ControllerValue(1.0f, s, b) == 1.0f && sp::KeyboardValue(1.0f, s, b) == 1.0f, "both on B");
    }
    // A trigger and an axis a key holds are the key's (the merge has replaced the controller's value there).
    {
        hid::Sources s;
        s.keyRightTrigger = true;
        s.keyAxes = 1;
        const sp::DeviceInput* r = &sp::kDeviceInputs[In("R")];
        const sp::DeviceInput* l = &sp::kDeviceInputs[In("L")];
        CHECK(sp::ControllerValue(1.0f, s, r) == 0.0f && sp::KeyboardValue(1.0f, s, r) == 1.0f, "RT by a key");
        CHECK(sp::ControllerValue(0.6f, s, l) == 0.6f && sp::KeyboardValue(0.6f, s, l) == 0.0f, "LT the pad's");
        for (const char* half : { "ALX_L", "ALX_R" })
            CHECK(sp::ControllerValue(0.7f, s, &sp::kDeviceInputs[In(half)]) == 0.0f &&
                sp::KeyboardValue(0.7f, s, &sp::kDeviceInputs[In(half)]) == 0.7f, "%s by a key", half);
        CHECK(sp::ControllerValue(0.7f, s, &sp::kDeviceInputs[In("ARX_L")]) == 0.7f, "the right stick: the pad's");
    }
    // A wheel: the whole state is the wheel's (and the keyboard's), the controller's buttons too (it isn't read then).
    {
        hid::Sources s;
        s.wheel = true;
        s.padButtons = 0x2000;
        for (const sp::DeviceInput& in : sp::kDeviceInputs)
            CHECK(sp::ControllerValue(0.8f, s, &in) == 0.0f && sp::KeyboardValue(0.8f, s, &in) == 0.8f, "wheel: %s", in.name);
        CHECK(sp::KeyboardHolds(s, nullptr) && sp::ControllerValue(0.8f, s, nullptr) == 0.0f, "wheel: an input we don't know");
        CHECK(s.Any() && sp::Wanted(true, true, 0, s), "a wheel: the split");
    }
    // An input we don't know is the controller's.
    {
        hid::Sources s;
        s.keyButtons = 0xFFFF;
        CHECK(sp::ControllerValue(0.5f, s, nullptr) == 0.5f && sp::KeyboardValue(0.5f, s, nullptr) == 0.0f, "unknown input");
    }

    // When: layout off (no layout of ours this run) never; a map not built with a layout never (the menus'); another
    // player's device never; nothing the keyboard or a wheel holds, no split.
    {
        hid::Sources key;
        key.keyButtons = 0x2000;
        CHECK(!sp::Wanted(false, true, 0, key) && !sp::Wanted(false, false, 0, key), "layout off: the original");
        CHECK(!sp::Wanted(true, false, 0, key), "not a layout map");
        CHECK(!sp::Wanted(true, true, 1, key) && !sp::Wanted(true, true, 3, key), "another player's device");
        CHECK(!sp::Wanted(true, true, 0, hid::Sources{}), "nothing held by the keyboard");
        CHECK(sp::Wanted(true, true, 0, key), "player 1's layout map, a key held");
    }

    // Merge: the own map's action values go to the layout map's first entry for each action, the larger counting.
    {
        std::vector<sp::Entry> layout = { { kNos, 0.0f }, { kBreaker, 1.0f }, { kLookBack, 0.2f }, { kLookBack, 0.0f } };
        const std::vector<sp::Entry> own = { { kNos, 1.0f }, { kBreaker, 0.0f }, { kLookBack, 0.0f }, { kLookBack, 0.9f }, { 99, 1.0f }, { 98, 0.0f } };
        CHECK(sp::Merge(layout, own) == 1, "one pressed action not in the layout's map");
        CHECK(layout[0].value == 1.0f && layout[1].value == 1.0f && layout[2].value == 0.9f && layout[3].value == 0.0f,
            "%.2f %.2f %.2f %.2f", layout[0].value, layout[1].value, layout[2].value, layout[3].value);
        std::vector<sp::Entry> unread = { { kNos, -1.0f } };  // an entry with no input reads -1 (no value)
        sp::Merge(unread, std::vector<sp::Entry>{ { kNos, -1.0f } });
        CHECK(unread[0].value == -1.0f, "no value stays no value");
    }

    // The whole read, #27's layout (Speedbreaker on B, Nitrous on X) against the page untouched.
    {
        State keyB;  // Backspace: the keyboard's B
        keyB.keyButtons = 0x2000;
        CHECK(Action(true, keyB, kNos) == 1.0f && Action(true, keyB, kBreaker) == 0.0f, "keyboard B: Nitrous, as untouched");
        CHECK(Action(false, keyB, kNos) == 1.0f && Action(false, keyB, kBreaker) == 0.0f, "keyboard B untouched: Nitrous");
        State keyX;  // Left Shift: the keyboard's X
        keyX.keyButtons = 0x4000;
        CHECK(Action(true, keyX, kBreaker) == 1.0f && Action(true, keyX, kNos) == 0.0f, "keyboard X: Speedbreaker, as untouched");
        State padB;
        padB.padButtons = 0x2000;
        CHECK(Action(true, padB, kBreaker) == 1.0f && Action(true, padB, kNos) == 0.0f, "pad B: Speedbreaker (the layout)");
        CHECK(Action(false, padB, kNos) == 1.0f && Action(false, padB, kBreaker) == 0.0f, "pad B untouched: Nitrous");
        State both;  // both press B at once: each its own meaning
        both.padButtons = 0x2000;
        both.keyButtons = 0x2000;
        CHECK(Action(true, both, kBreaker) == 1.0f && Action(true, both, kNos) == 1.0f, "both on B: Speedbreaker and Nitrous");
        State gas;  // W on the keyboard, the pad's B: gas and Speedbreaker
        gas.keyRt = true;
        gas.padButtons = 0x2000;
        CHECK(Action(true, gas, kGas) == 1.0f && Action(true, gas, kBreaker) == 1.0f && Action(true, gas, kNos) == 0.0f, "W and pad B");
        State steer;  // A held (the keyboard's left), the pad's stick pushed right: the key has the axis
        steer.keyAxis = true;
        steer.keyLx = -1.0f;
        steer.padLx = 0.5f;
        CHECK(Action(true, steer, kSteerL) == 1.0f && Action(true, steer, kSteerR) == 0.0f, "steering: the key's");
        CHECK(Action(false, steer, kSteerL) == 1.0f && Action(false, steer, kSteerR) == 0.0f, "steering untouched: the key's");
        State padRt;  // the pad's trigger at 0.6 while the keyboard holds nothing: its value as it is
        padRt.padRt = 0.6f;
        CHECK(Action(true, padRt, kGas) == 0.6f, "pad RT 0.6: %.2f", Action(true, padRt, kGas));
        State wheel;  // a wheel's B (the wheel's own page maps it): Nitrous, as untouched
        wheel.wheel = true;
        wheel.keyButtons = 0x2000;  // (input.cpp: the wheel's buttons are the state's; the test puts them on the key side)
        CHECK(Action(true, wheel, kNos) == 1.0f && Action(true, wheel, kBreaker) == 0.0f, "wheel B: Nitrous, as untouched");
    }

    // 2,000 random states each: every keyboard-only state does with the layout what it does untouched; every
    // controller state does what the layout's map makes of it (round 1's behaviour), the keyboard holding a key
    // nothing here binds (D-pad Up: the split runs) or not; both at once on different inputs, each action the larger of
    // the two; a wheel's state (with the keyboard's) as untouched.
    {
        std::mt19937 rng(27);
        auto bits = [&] { return uint16_t(rng() & 0xF3FF); };
        auto unit = [&] { return float(rng() % 101) / 100.0f; };
        auto values = [&](bool layout, const State& s) {  // a map read as it is, no split
            float v[sp::kDeviceInputCount];
            hid::Sources src;
            Merged(s, v, src);
            const std::vector<sp::Entry> e = Entries(layout ? SwapMap() : OwnMap(), v);
            std::vector<float> out;
            for (int32_t a : kActionsModelled)
                out.push_back(ActionValue(e, a));
            return out;
        };
        int keyDiff = 0, padDiff = 0, padKeyDiff = 0, bothDiff = 0, wheelDiff = 0;
        for (int i = 0; i < 2000; i++)
        {
            State k;
            k.keyButtons = bits();
            k.keyRt = rng() & 1;
            k.keyLt = rng() & 1;
            k.keyAxis = rng() & 1;
            k.keyLx = k.keyAxis ? float(int(rng() % 3) - 1) : 0.0f;
            keyDiff += Actions(true, k) != Actions(false, k);

            State p;
            p.padButtons = bits();
            p.padRt = unit();
            p.padLt = unit();
            p.padLx = unit() * 2 - 1;
            padDiff += Actions(true, p) != values(true, p);
            State pk = p;
            pk.keyButtons = 0x0001;
            pk.padButtons &= ~0x0001;
            padKeyDiff += Actions(true, pk) != values(true, p);

            // Both at once, on different buttons (a trigger or an axis is the key's while held: above).
            State b;
            b.padButtons = bits();
            b.keyButtons = bits() & ~b.padButtons;
            State bp, bk;
            bp.padButtons = b.padButtons;
            bk.keyButtons = b.keyButtons;
            const std::vector<float> got = Actions(true, b), fromPad = values(true, bp), fromKey = values(false, bk);
            for (size_t a = 0; a < got.size(); a++)
                bothDiff += got[a] != std::max(fromPad[a], fromKey[a]);

            State w = k;
            w.wheel = true;  // a controller beside it isn't read (input.cpp): none in the state
            wheelDiff += Actions(true, w) != Actions(false, w);
        }
        CHECK(keyDiff == 0, "%d keyboard states differ from untouched", keyDiff);
        CHECK(padDiff == 0, "%d controller states differ from the layout's map", padDiff);
        CHECK(padKeyDiff == 0, "%d controller states differ from the layout's map with a key held", padKeyDiff);
        CHECK(bothDiff == 0, "%d actions of both at once differ from the larger part", bothDiff);
        CHECK(wheelDiff == 0, "%d wheel states differ from untouched", wheelDiff);
    }

    // The Controls page's legend: the keyboard's rows as they were; the Controller rows without Y.
    {
        using ui::controls::Legend;
        using ui::controls::Row;
        const std::string_view key = Legend(Row::Keyboard), pad = Legend(Row::Controller), reset = Legend(Row::ControllerReset);
        CHECK(key == "A: set key   Y: clear   X: default   LB RB: page   B: close", "keyboard rows: %s", key.data());
        CHECK(pad.find("Y:") == std::string_view::npos && reset.find("Y:") == std::string_view::npos, "no Y on the Controller rows");
        CHECK(pad == "A: set button   X: default   LB RB: page   B: close", "Controller rows: %s", pad.data());
        CHECK(reset == "A: reset   LB RB: page   B: close", "Reset to Default: %s", reset.data());
        for (std::string_view l : { key, pad, reset })
            CHECK(l.ends_with("LB RB: page   B: close"), "%s", l.data());
        // While a Controller row waits: LB, RB and B are buttons it takes, Start cancels.
        const std::string_view waiting = Legend(Row::ControllerWaiting);
        CHECK(waiting == "Any button: set   Start: cancel", "a waiting Controller row: %s", waiting.data());
        CHECK(waiting.find("LB") == std::string_view::npos && waiting.find("RB") == std::string_view::npos &&
            waiting.find("B: close") == std::string_view::npos, "no page turn or close named while it waits: %s", waiting.data());
    }

    if (g_failures)
    {
        printf("controller_split_test: %d failures\n", g_failures);
        return 1;
    }
    printf("controller_split_test: all passed\n");
    return 0;
}
