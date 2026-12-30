// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Controls > Controller (GitHub #27): which pad input each of the
// game's driving actions is on. Header only and SDL-free:
// game/controller_remap.cpp gives the game these bindings, ui/settings_menu.cpp
// draws one row per action, tests/controller_layout_test.cpp checks the rules.
//
// A layout has one input per action and no input twice, so nothing is left
// unbound: assigning an input that another action has swaps the two. The
// default is the game's own default control type (Options > Controls:
// Control Type 1, stick steering), and a layout equal to it changes nothing
// at all: the game builds its own bindings, for whichever control type the
// player chose. A layout that differs replaces every control type's driving
// actions (steering stays on the left stick) and the HUD's D-pad actions;
// the menus keep their own bindings (A, B, ...), which are other attrib data.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include <game/controller_hash.h>
#include <user/settings.h>

namespace game::controller
{
    // The inputs an action can be put on (Start pauses, and the left stick
    // steers: neither is offered). Page order.
    enum class Input : uint8_t
    {
        A, B, X, Y, LB, RB, LT, RT,
        LeftStickClick, RightStickClick,
        RightStickUp, RightStickDown, RightStickLeft, RightStickRight,
        DpadUp, DpadDown, DpadLeft, DpadRight,
        Back,
        Count
    };
    constexpr size_t kInputs = size_t(Input::Count);

    enum class Kind : uint8_t { Button, Trigger, StickDirection };

    // The controls screen's 17 label slots (the game's table: 17 slots of 5
    // configurations), as feelbadinc numbered them.
    enum class Slot : uint8_t
    {
        LT, LS, RT, Y, B, A, X, DpadUp, DpadLeft, DpadRight, DpadDown,
        LB, RB, Back, RsUp, RsDown, Start, Count, None = 0xFF
    };
    constexpr size_t kSlots = size_t(Slot::Count);

    struct InputInfo
    {
        Input input;
        const char* token;      // settings.toml
        const char* label;      // the page
        const char* attrib;     // its name in the game's controller records
        Kind kind;
        uint16_t button;        // XInput's bit (0: a trigger or a stick direction)
        Slot slot;              // where the controls picture labels it (None: nowhere)
    };

    // XInput's bits (hid/key_map.h's, as literals).
    namespace bit
    {
        constexpr uint16_t DpadUp = 0x0001, DpadDown = 0x0002, DpadLeft = 0x0004, DpadRight = 0x0008;
        constexpr uint16_t Start = 0x0010, Back = 0x0020, LeftThumb = 0x0040, RightThumb = 0x0080;
        constexpr uint16_t LB = 0x0100, RB = 0x0200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;
    }

    constexpr InputInfo kInputTable[kInputs] = {
        { Input::A, "a", "A", "A", Kind::Button, bit::A, Slot::A },
        { Input::B, "b", "B", "B", Kind::Button, bit::B, Slot::B },
        { Input::X, "x", "X", "X", Kind::Button, bit::X, Slot::X },
        { Input::Y, "y", "Y", "Y", Kind::Button, bit::Y, Slot::Y },
        { Input::LB, "lb", "LB", "Black", Kind::Button, bit::LB, Slot::LB },
        { Input::RB, "rb", "RB", "White", Kind::Button, bit::RB, Slot::RB },
        { Input::LT, "lt", "LT", "L", Kind::Trigger, 0, Slot::LT },
        { Input::RT, "rt", "RT", "R", Kind::Trigger, 0, Slot::RT },
        { Input::LeftStickClick, "ls_click", "Left Stick Click", "LThumb", Kind::Button, bit::LeftThumb, Slot::None },
        { Input::RightStickClick, "rs_click", "Right Stick Click", "RThumb", Kind::Button, bit::RightThumb, Slot::None },
        { Input::RightStickUp, "rs_up", "Right Stick Up", "ARY_U", Kind::StickDirection, 0, Slot::RsUp },
        { Input::RightStickDown, "rs_down", "Right Stick Down", "ARY_D", Kind::StickDirection, 0, Slot::RsDown },
        { Input::RightStickLeft, "rs_left", "Right Stick Left", "ARX_L", Kind::StickDirection, 0, Slot::None },
        { Input::RightStickRight, "rs_right", "Right Stick Right", "ARX_R", Kind::StickDirection, 0, Slot::None },
        { Input::DpadUp, "dpad_up", "D-pad Up", "DUp", Kind::Button, bit::DpadUp, Slot::DpadUp },
        { Input::DpadDown, "dpad_down", "D-pad Down", "DDown", Kind::Button, bit::DpadDown, Slot::DpadDown },
        { Input::DpadLeft, "dpad_left", "D-pad Left", "DLeft", Kind::Button, bit::DpadLeft, Slot::DpadLeft },
        { Input::DpadRight, "dpad_right", "D-pad Right", "DRight", Kind::Button, bit::DpadRight, Slot::DpadRight },
        { Input::Back, "back", "Back", "Back", Kind::Button, bit::Back, Slot::Back },
    };

    constexpr const InputInfo& Info(Input i) { return kInputTable[size_t(i)]; }

    consteval bool InputsInOrder()
    {
        for (size_t i = 0; i < kInputs; i++)
            if (size_t(kInputTable[i].input) != i)
                return false;
        return true;
    }
    static_assert(InputsInOrder(), "one InputInfo per Input, in Input order");

    // The actions a row puts on an input: every action the game's control
    // types bind, but steering (the left stick, below), and the HUD map's
    // D-pad ones. The HUD's Pause (Start), Skip Cutscene (A, in cutscenes
    // only: beside E-Brake by the game's own design) and Next Song (Left Stick
    // Click: the HUD acts on no such action in a race) stay as the game has
    // them. Configuration 1 has Look Back on two buttons (Y, then LB), so it has two rows.
    // Page order.
    enum class Action : uint8_t
    {
        Gas, Brake, Ebrake, Nitrous, Speedbreaker, ShiftUp, ShiftDown, Camera, LookBack, LookBack2, Reset,
        Engage, PadLeft, PadRight, PadDown,
        Count
    };
    constexpr size_t kActions = size_t(Action::Count);

    // What the game's own configuration 1 (stick steering) has for each,
    // as its attrib data says (NFSMW_CONTROLLER_LOG=all dumps it).
    struct ActionInfo
    {
        Action action;
        settings::Id id;        // its option ([controller] table)
        const char* attrib;     // the game's action name (its key: hash::Key32)
        Input defaultInput;
        bool hud;               // the HUD map's (HUDACTION_*), not the control type's
        uint32_t flag;          // the record's flag: 1 for a press, 0 for a value
        float deadzone;
        Slot slot;              // where configuration 1's controls picture names it
    };

    constexpr ActionInfo kActionTable[kActions] = {
        { Action::Gas, settings::Id::PadGas, "GAMEACTION_GAS", Input::RT, false, 0, 0.0f, Slot::RT },
        { Action::Brake, settings::Id::PadBrake, "GAMEACTION_BRAKE", Input::LT, false, 0, 0.0f, Slot::LT },
        { Action::Ebrake, settings::Id::PadEbrake, "GAMEACTION_HANDBRAKE", Input::A, false, 0, 0.0f, Slot::A },
        { Action::Nitrous, settings::Id::PadNitrous, "GAMEACTION_NOS", Input::B, false, 0, 0.0f, Slot::B },
        { Action::Speedbreaker, settings::Id::PadSpeedbreaker, "GAMEACTION_GAMEBREAKER", Input::X, false, 1, 0.0f, Slot::X },
        { Action::ShiftUp, settings::Id::PadShiftUp, "GAMEACTION_SHIFTUP", Input::RightStickUp, false, 1, 0.0f, Slot::RsUp },
        { Action::ShiftDown, settings::Id::PadShiftDown, "GAMEACTION_SHIFTDOWN", Input::RightStickDown, false, 1, 0.0f, Slot::RsDown },
        { Action::Camera, settings::Id::PadCamera, "CAMERAACTION_CHANGE", Input::RB, false, 1, 0.3f, Slot::RB },
        { Action::LookBack, settings::Id::PadLookBack, "CAMERAACTION_LOOKBACK", Input::Y, false, 0, 0.3f, Slot::Y },
        { Action::LookBack2, settings::Id::PadLookBack2, "CAMERAACTION_LOOKBACK", Input::LB, false, 0, 0.3f, Slot::LB },
        { Action::Reset, settings::Id::PadReset, "GAMEACTION_RESET", Input::Back, false, 1, 0.0f, Slot::Back },
        { Action::Engage, settings::Id::PadEngage, "HUDACTION_ENGAGE_EVENT", Input::DpadUp, true, 1, 0.0f, Slot::DpadUp },
        { Action::PadLeft, settings::Id::PadWorldMap, "HUDACTION_PAD_LEFT", Input::DpadLeft, true, 1, 0.0f, Slot::DpadLeft },
        { Action::PadRight, settings::Id::PadSms, "HUDACTION_PAD_RIGHT", Input::DpadRight, true, 1, 0.0f, Slot::DpadRight },
        { Action::PadDown, settings::Id::PadBlacklist, "HUDACTION_PAD_DOWN", Input::DpadDown, true, 1, 0.0f, Slot::DpadDown },
    };

    // An action's record on an input: its flag, and its deadzone, but a value
    // (flag 0) on a stick direction past 0.46, as the game's configuration 5
    // has Gas and Brake on the right stick.
    constexpr float RecordDeadzone(const ActionInfo& a, Input i)
    {
        if (a.flag == 0 && kInputTable[size_t(i)].kind == Kind::StickDirection)
            return a.deadzone > 0.46f ? a.deadzone : 0.46f;
        return a.deadzone;
    }

    constexpr const ActionInfo& Info(Action a) { return kActionTable[size_t(a)]; }

    consteval bool ActionsInOrder()
    {
        for (size_t i = 0; i < kActions; i++)
            if (size_t(kActionTable[i].action) != i || size_t(kActionTable[i].id) != size_t(settings::Id::PadGas) + i || kActionTable[i].slot != kInputTable[size_t(kActionTable[i].defaultInput)].slot)
                return false;
        return true;
    }
    static_assert(ActionsInOrder(), "one ActionInfo per Action, in Action order, over the Pad options in order");

    // One input per action.
    using Layout = std::array<Input, kActions>;

    constexpr Layout DefaultLayout()
    {
        Layout l{};
        for (size_t i = 0; i < kActions; i++)
            l[i] = kActionTable[i].defaultInput;
        return l;
    }

    constexpr bool IsDefault(const Layout& l) { return l == DefaultLayout(); }

    // No input twice, every one of them an input.
    constexpr bool Valid(const Layout& l)
    {
        bool used[kInputs] = {};
        for (Input i : l)
        {
            if (size_t(i) >= kInputs || used[size_t(i)])
                return false;
            used[size_t(i)] = true;
        }
        return true;
    }

    // The action on an input; Action::Count: none.
    constexpr Action ActionOn(const Layout& l, Input input)
    {
        for (size_t i = 0; i < kActions; i++)
            if (l[i] == input)
                return Action(i);
        return Action::Count;
    }

    // `action` on `input`; the action that had it (if another) takes
    // `action`'s old input: the two swap, so nothing is left unbound.
    constexpr Layout Assign(Layout l, Action action, Input input)
    {
        const Action other = ActionOn(l, input);
        if (other != Action::Count && other != action)
            l[size_t(other)] = l[size_t(action)];
        l[size_t(action)] = input;
        return l;
    }

    // A layout from the file or the environment as it is if valid; else
    // each action past the first on an input (in page order), or on no
    // input, takes its default if that is free, else the first free input.
    constexpr Layout Normalize(Layout l)
    {
        if (Valid(l))
            return l;
        bool used[kInputs] = {};
        bool redo[kActions] = {};
        for (size_t i = 0; i < kActions; i++)
        {
            const size_t in = size_t(l[i]);
            if (in >= kInputs || used[in])
                redo[i] = true;
            else
                used[in] = true;
        }
        for (size_t i = 0; i < kActions; i++)
        {
            if (!redo[i])
                continue;
            size_t pick = size_t(kActionTable[i].defaultInput);
            if (used[pick])
                for (pick = 0; pick < kInputs && used[pick]; pick++) {}
            l[i] = Input(pick);
            used[pick] = true;
        }
        return l;
    }

    // The layout in settings: stored (what the page shows and edits) or in
    // effect this run (an environment variable wins), normalized.
    inline Layout StoredLayout()
    {
        Layout l{};
        for (size_t i = 0; i < kActions; i++)
            l[i] = Input(int(settings::GetStoredValue(kActionTable[i].id)));
        return Normalize(l);
    }

    inline Layout EffectiveLayout()
    {
        Layout l{};
        for (size_t i = 0; i < kActions; i++)
            l[i] = Input(settings::GetInt(kActionTable[i].id));
        return Normalize(l);
    }

    // The controls screen's picture for a layout: which action each label
    // slot names (Action::Count: none), and the configuration whose picture
    // icons it is drawn with: 0 draws the right stick's slots as up and down,
    // 1 as a click and down (the game's configurations 2 and 4 put the camera
    // on the click).
    struct Picture
    {
        std::array<Action, kSlots> slots;
        uint32_t shownAs;
    };

    constexpr Picture PictureOf(const Layout& l)
    {
        Picture p{};
        p.slots.fill(Action::Count);
        const bool click = ActionOn(l, Input::RightStickClick) != Action::Count;
        const bool up = ActionOn(l, Input::RightStickUp) != Action::Count;
        p.shownAs = click && !up ? 1 : 0;
        for (size_t i = 0; i < kInputs; i++)
        {
            const InputInfo& in = kInputTable[i];
            Slot slot = in.slot;
            if (p.shownAs == 1 && in.input == Input::RightStickUp)
                slot = Slot::None;
            if (p.shownAs == 1 && in.input == Input::RightStickClick)
                slot = Slot::RsUp;
            if (slot != Slot::None)
                p.slots[size_t(slot)] = ActionOn(l, in.input);
        }
        return p;
    }

    // Optional secondary controller inputs for all driving/HUD actions other
    // than LookBack (which uses Action::LookBack2 in #27's Layout above).
    // Input::Count means unassigned ("none").
    constexpr size_t kSecondaryActions = 13;

    struct SecondaryInfo
    {
        Action primary;
        settings::Id id;
    };

    constexpr SecondaryInfo kSecondaryTable[kSecondaryActions] = {
        { Action::Gas, settings::Id::PadGas2 },
        { Action::Brake, settings::Id::PadBrake2 },
        { Action::Ebrake, settings::Id::PadEbrake2 },
        { Action::Nitrous, settings::Id::PadNitrous2 },
        { Action::Speedbreaker, settings::Id::PadSpeedbreaker2 },
        { Action::ShiftUp, settings::Id::PadShiftUp2 },
        { Action::ShiftDown, settings::Id::PadShiftDown2 },
        { Action::Camera, settings::Id::PadCamera2 },
        { Action::Reset, settings::Id::PadReset2 },
        { Action::Engage, settings::Id::PadEngage2 },
        { Action::PadLeft, settings::Id::PadWorldMap2 },
        { Action::PadRight, settings::Id::PadSms2 },
        { Action::PadDown, settings::Id::PadBlacklist2 },
    };

    consteval bool SecondariesInOrder()
    {
        for (size_t i = 0; i < kSecondaryActions; i++)
            if (size_t(kSecondaryTable[i].id) != size_t(settings::Id::PadGas2) + i)
                return false;
        return true;
    }
    static_assert(SecondariesInOrder(), "kSecondaryTable matches PadGas2..PadBlacklist2 in order");

    using SecondaryLayout = std::array<Input, kSecondaryActions>;

    constexpr SecondaryLayout DefaultSecondaryLayout()
    {
        SecondaryLayout s{};
        s.fill(Input::Count);
        return s;
    }

    constexpr bool IsSecondaryDefault(const SecondaryLayout& s)
    {
        return s == DefaultSecondaryLayout();
    }

    constexpr size_t SecondaryIndex(Action primary)
    {
        for (size_t i = 0; i < kSecondaryActions; i++)
            if (kSecondaryTable[i].primary == primary)
                return i;
        return kSecondaryActions;
    }

    constexpr Action SecondaryActionOn(const SecondaryLayout& s, Input input)
    {
        if (size_t(input) >= kInputs)
            return Action::Count;
        for (size_t i = 0; i < kSecondaryActions; i++)
            if (s[i] == input)
                return kSecondaryTable[i].primary;
        return Action::Count;
    }

    constexpr SecondaryLayout NormalizeSecondary(SecondaryLayout s)
    {
        for (Input& in : s)
            if (size_t(in) > kInputs)
                in = Input::Count;
        return s;
    }

    inline SecondaryLayout StoredSecondaryLayout()
    {
        SecondaryLayout s{};
        for (size_t i = 0; i < kSecondaryActions; i++)
            s[i] = Input(int(settings::GetStoredValue(kSecondaryTable[i].id)));
        return NormalizeSecondary(s);
    }

    inline SecondaryLayout EffectiveSecondaryLayout()
    {
        SecondaryLayout s{};
        for (size_t i = 0; i < kSecondaryActions; i++)
            s[i] = Input(settings::GetInt(kSecondaryTable[i].id));
        return NormalizeSecondary(s);
    }
}
