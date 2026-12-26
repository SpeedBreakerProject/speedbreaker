// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Need for Speed: Most Wanted's keyboard operations (Settings > Controls):
// 38 game operations across Driving, HUD, and Menus (Primary and Secondary
// keys in [keys] of settings.toml), mapped across all 10 Xbox 360 Control
// Types and resolved per map context (`Driving`, `HUD`, `Menu`) from the
// collection hash at holder + 628 in sub_8239DB08.
//
// Kept under game/ rather than hid/ so hid/ stays free of game-specific
// action lists. Header only and SDL-free; tests/key_map_test.cpp checks
// every operation across all 10 Control Types.
#pragma once
#include <game/controller_layout.h>
#include <hid/input_sources.h>
#include <hid/key_map.h>
#include <user/settings.h>

#include <cstddef>
#include <cstdint>

namespace game::keys
{
    namespace km = hid::keymap;
    using PadInput = km::Control;

    constexpr int kControlTypes = 10;

    // Input map collection hashes (0x8206247C order: config * 2 + stick steering)
    // and the two HUD collections (D-pad HUD for stick-steering types 1-5,
    // left-stick HUD for D-pad-steering types 6-10).
    inline constexpr uint32_t kTypeCollections[kControlTypes] = {
        0x73928352, 0xAD37E45A, 0x35229E26, 0x58341EC2, 0xEAA1761D,
        0x58CB8BB8, 0xE7901ECC, 0xCFA829CC, 0x80D3785A, 0x2BC75215,
    };
    inline constexpr uint32_t kHudDpad = 0x26190AC6;   // stick-steering Types 1-5 (D-pad HUD)
    inline constexpr uint32_t kHudStick = 0xCAAE372F;  // D-pad-steering Types 6-10 (L-Stick HUD)

    // Converts an index (0-9) into kTypeCollections (`config * 2 + stick`)
    // to its 1-based Control Type (1-10), or 0 if out of range.
    constexpr int ControlTypeFromCollectionIndex(size_t index)
    {
        if (index >= size_t(kControlTypes))
            return 0;
        const bool dpadSteer = (index % 2) == 0;
        const int cfg = int(index / 2);
        return (dpadSteer ? 6 : 1) + cfg;
    }

    // Returns 1-10 if `collection` is one of kTypeCollections, else 0.
    constexpr int ControlTypeFromCollectionHash(uint32_t collection)
    {
        for (size_t i = 0; i < size_t(kControlTypes); i++)
            if (kTypeCollections[i] == collection)
                return ControlTypeFromCollectionIndex(i);
        return 0;
    }

    constexpr int NormalizeControlType(int type)
    {
        return (type >= 1 && type <= kControlTypes) ? type : 1;
    }

    // Game context each operation routes to: Driving (Map::Type), HUD
    // (Map::Hud), Menus (Map::Other), and Unallocated gameplay buttons (Driving).
    enum class Context : uint8_t { Driving, Hud, Menu, Unallocated };

    // True when two contexts are active at the same time (Driving+HUD+Unallocated vs Menus),
    // so sharing a key between them may be unintended.
    constexpr bool SameGroup(Context a, Context b)
    {
        return (a == Context::Menu) == (b == Context::Menu);
    }

    enum class Operation : uint8_t
    {
        // Driving
        Accelerate, Brake, SteerLeft, SteerRight,
        Ebrake, Nitrous, Speedbreaker, ShiftUp, ShiftDown,
        Camera, LookBack, Reset,
        // HUD
        Pause, Engage, WorldMap, Sms, Blacklist, NextSong, SkipCutscene,
        // Menus
        MenuUp, MenuDown, MenuLeft, MenuRight,
        MenuAccept, MenuBack, MenuStart,
        MenuPrevTab, MenuNextTab, MenuActionX, MenuOptionY,
        MenuZoomIn, MenuZoomOut,
        MenuCamUp, MenuCamDown, MenuCamLeft, MenuCamRight,
        MenuTrax, MenuExtraRS,
        Count
    };
    constexpr size_t kOperations = size_t(Operation::Count);

    struct Entry
    {
        Operation op;
        Context context;
        settings::Id id;
        settings::Id id2;
    };

    inline constexpr Entry kEntries[kOperations] = {
        // Driving
        { Operation::Accelerate, Context::Driving, settings::Id::KeyAccelerate, settings::Id::KeyAccelerate2 },
        { Operation::Brake, Context::Driving, settings::Id::KeyBrake, settings::Id::KeyBrake2 },
        { Operation::SteerLeft, Context::Driving, settings::Id::KeySteerLeft, settings::Id::KeySteerLeft2 },
        { Operation::SteerRight, Context::Driving, settings::Id::KeySteerRight, settings::Id::KeySteerRight2 },
        { Operation::Ebrake, Context::Driving, settings::Id::KeyEbrake, settings::Id::KeyEbrake2 },
        { Operation::Nitrous, Context::Driving, settings::Id::KeyNitrous, settings::Id::KeyNitrous2 },
        { Operation::Speedbreaker, Context::Driving, settings::Id::KeySpeedbreaker, settings::Id::KeySpeedbreaker2 },
        { Operation::ShiftUp, Context::Driving, settings::Id::KeyShiftUp, settings::Id::KeyShiftUp2 },
        { Operation::ShiftDown, Context::Driving, settings::Id::KeyShiftDown, settings::Id::KeyShiftDown2 },
        { Operation::Camera, Context::Driving, settings::Id::KeyCamera, settings::Id::KeyCamera2 },
        { Operation::LookBack, Context::Driving, settings::Id::KeyLookBack, settings::Id::KeyLookBack2 },
        { Operation::Reset, Context::Driving, settings::Id::KeyReset, settings::Id::KeyReset2 },
        // HUD
        { Operation::Pause, Context::Hud, settings::Id::KeyPause, settings::Id::KeyPause2 },
        { Operation::Engage, Context::Hud, settings::Id::KeyEngage, settings::Id::KeyEngage2 },
        { Operation::WorldMap, Context::Hud, settings::Id::KeyWorldMap, settings::Id::KeyWorldMap2 },
        { Operation::Sms, Context::Hud, settings::Id::KeySms, settings::Id::KeySms2 },
        { Operation::Blacklist, Context::Hud, settings::Id::KeyBlacklist, settings::Id::KeyBlacklist2 },
        { Operation::NextSong, Context::Hud, settings::Id::KeyNextSong, settings::Id::KeyNextSong2 },
        { Operation::SkipCutscene, Context::Hud, settings::Id::KeySkipCutscene, settings::Id::KeySkipCutscene2 },
        // Menus
        { Operation::MenuUp, Context::Menu, settings::Id::KeyMenuUp, settings::Id::KeyMenuUp2 },
        { Operation::MenuDown, Context::Menu, settings::Id::KeyMenuDown, settings::Id::KeyMenuDown2 },
        { Operation::MenuLeft, Context::Menu, settings::Id::KeyMenuLeft, settings::Id::KeyMenuLeft2 },
        { Operation::MenuRight, Context::Menu, settings::Id::KeyMenuRight, settings::Id::KeyMenuRight2 },
        { Operation::MenuAccept, Context::Menu, settings::Id::KeyMenuAccept, settings::Id::KeyMenuAccept2 },
        { Operation::MenuBack, Context::Menu, settings::Id::KeyMenuBack, settings::Id::KeyMenuBack2 },
        { Operation::MenuStart, Context::Menu, settings::Id::KeyMenuStart, settings::Id::KeyMenuStart2 },
        { Operation::MenuPrevTab, Context::Menu, settings::Id::KeyMenuPrevTab, settings::Id::KeyMenuPrevTab2 },
        { Operation::MenuNextTab, Context::Menu, settings::Id::KeyMenuNextTab, settings::Id::KeyMenuNextTab2 },
        { Operation::MenuActionX, Context::Menu, settings::Id::KeyMenuActionX, settings::Id::KeyMenuActionX2 },
        { Operation::MenuOptionY, Context::Menu, settings::Id::KeyMenuOptionY, settings::Id::KeyMenuOptionY2 },
        { Operation::MenuZoomIn, Context::Menu, settings::Id::KeyMenuZoomIn, settings::Id::KeyMenuZoomIn2 },
        { Operation::MenuZoomOut, Context::Menu, settings::Id::KeyMenuZoomOut, settings::Id::KeyMenuZoomOut2 },
        { Operation::MenuCamUp, Context::Menu, settings::Id::KeyMenuCamUp, settings::Id::KeyMenuCamUp2 },
        { Operation::MenuCamDown, Context::Menu, settings::Id::KeyMenuCamDown, settings::Id::KeyMenuCamDown2 },
        { Operation::MenuCamLeft, Context::Menu, settings::Id::KeyMenuCamLeft, settings::Id::KeyMenuCamLeft2 },
        { Operation::MenuCamRight, Context::Menu, settings::Id::KeyMenuCamRight, settings::Id::KeyMenuCamRight2 },
        { Operation::MenuTrax, Context::Menu, settings::Id::KeyMenuTrax, settings::Id::KeyMenuTrax2 },
        { Operation::MenuExtraRS, Context::Menu, settings::Id::KeyMenuExtraRS, settings::Id::KeyMenuExtraRS2 },
    };

    consteval bool EntriesInOrder()
    {
        for (size_t i = 0; i < kOperations; i++)
            if (size_t(kEntries[i].op) != i ||
                size_t(kEntries[i].id) != size_t(settings::Id::KeyAccelerate) + 2 * i ||
                size_t(kEntries[i].id2) != size_t(kEntries[i].id) + 1)
                return false;
        return true;
    }
    static_assert(EntriesInOrder(), "one Entry per Operation, in Operation order, over the Key options in pairs");

    constexpr const Entry& EntryOf(settings::Id id)
    {
        return kEntries[(size_t(id) - size_t(settings::Id::KeyAccelerate)) / 2];
    }

    // Xbox 360 controller input assigned to `op` under `controlType` (1-10),
    // matching the game's controller collections (0x8206247C + HUD + Frontend).
    constexpr PadInput PadInputFor(Operation op, int controlType)
    {
        const int t = NormalizeControlType(controlType);
        const bool dpadSteer = t >= 6;
        const int cfg = dpadSteer ? (t - 6) : (t - 1);  // 0..4
        switch (op)
        {
        case Operation::Accelerate:
            return cfg == 4 ? PadInput::RightStickUp : cfg == 1 ? PadInput::A : PadInput::RightTrigger;
        case Operation::Brake:
            return cfg == 4 ? PadInput::RightStickDown : cfg == 1 ? PadInput::X : PadInput::LeftTrigger;
        case Operation::SteerLeft:     return dpadSteer ? PadInput::DpadLeft : PadInput::LeftStickLeft;
        case Operation::SteerRight:    return dpadSteer ? PadInput::DpadRight : PadInput::LeftStickRight;
        case Operation::Ebrake:
            return cfg == 0 ? PadInput::A : cfg == 4 ? PadInput::LeftTrigger : PadInput::B;
        case Operation::Nitrous:
            return cfg == 0 ? PadInput::B : cfg == 2 ? PadInput::RB : cfg == 3 ? PadInput::A : PadInput::RightTrigger;
        case Operation::Speedbreaker:
            return cfg == 0 ? PadInput::X : cfg == 1 ? PadInput::LeftTrigger : cfg == 2 ? PadInput::LB :
                   cfg == 3 ? PadInput::RB : PadInput::RightStickClick;
        case Operation::ShiftUp:
            if (cfg == 1 || cfg == 4) return PadInput::RB;
            if (cfg == 3) return PadInput::Y;
            return PadInput::RightStickUp;
        case Operation::ShiftDown:
            if (cfg == 1 || cfg == 4) return PadInput::LB;
            if (cfg == 3) return PadInput::X;
            return PadInput::RightStickDown;
        case Operation::Camera:
            return cfg == 0 ? PadInput::RB : (cfg == 1 || cfg == 3) ? PadInput::RightStickClick : PadInput::Y;
        case Operation::LookBack:
            return cfg == 2 ? PadInput::X : cfg == 3 ? PadInput::LB : cfg == 4 ? PadInput::A : PadInput::Y;
        case Operation::Reset:         return PadInput::Back;
        case Operation::Pause:         return PadInput::Start;
        case Operation::Engage:        return dpadSteer ? PadInput::LeftStickUp : PadInput::DpadUp;
        case Operation::WorldMap:      return dpadSteer ? PadInput::LeftStickLeft : PadInput::DpadLeft;
        case Operation::Sms:           return dpadSteer ? PadInput::LeftStickRight : PadInput::DpadRight;
        case Operation::Blacklist:     return dpadSteer ? PadInput::LeftStickDown : PadInput::DpadDown;
        case Operation::NextSong:      return PadInput::LeftStickClick;
        case Operation::SkipCutscene:  return PadInput::A;
        case Operation::MenuUp:        return PadInput::DpadUp;
        case Operation::MenuDown:      return PadInput::DpadDown;
        case Operation::MenuLeft:      return PadInput::DpadLeft;
        case Operation::MenuRight:     return PadInput::DpadRight;
        case Operation::MenuAccept:    return PadInput::A;
        case Operation::MenuBack:      return PadInput::B;
        case Operation::MenuStart:     return PadInput::Start;
        case Operation::MenuPrevTab:   return PadInput::LB;
        case Operation::MenuNextTab:   return PadInput::RB;
        case Operation::MenuActionX:   return PadInput::X;
        case Operation::MenuOptionY:   return PadInput::Y;
        case Operation::MenuZoomIn:    return PadInput::RightTrigger;
        case Operation::MenuZoomOut:   return PadInput::LeftTrigger;
        case Operation::MenuCamUp:     return PadInput::RightStickUp;
        case Operation::MenuCamDown:   return PadInput::RightStickDown;
        case Operation::MenuCamLeft:   return PadInput::RightStickLeft;
        case Operation::MenuCamRight:  return PadInput::RightStickRight;
        case Operation::MenuTrax:      return PadInput::LeftStickClick;
        case Operation::MenuExtraRS:   return PadInput::RightStickClick;
        case Operation::Count:         break;
        }
        return PadInput::A;
    }

    // Official Xbox 360 hardware inputs that can lack any Driving/HUD
    // operation in one or more of the 10 Control Types.
    struct UnallocEntry
    {
        PadInput pad;
        settings::Id id;
        settings::Id id2;
    };

    inline constexpr UnallocEntry kUnallocEntries[] = {
        { PadInput::B, settings::Id::KeyUnallocB, settings::Id::KeyUnallocB2 },
        { PadInput::X, settings::Id::KeyUnallocX, settings::Id::KeyUnallocX2 },
        { PadInput::RightStickClick, settings::Id::KeyUnallocRThumb, settings::Id::KeyUnallocRThumb2 },
        { PadInput::DpadUp, settings::Id::KeyUnallocDpadUp, settings::Id::KeyUnallocDpadUp2 },
        { PadInput::DpadDown, settings::Id::KeyUnallocDpadDown, settings::Id::KeyUnallocDpadDown2 },
        { PadInput::LeftStickUp, settings::Id::KeyUnallocLSUp, settings::Id::KeyUnallocLSUp2 },
        { PadInput::LeftStickDown, settings::Id::KeyUnallocLSDown, settings::Id::KeyUnallocLSDown2 },
        { PadInput::RightStickUp, settings::Id::KeyUnallocRSUp, settings::Id::KeyUnallocRSUp2 },
        { PadInput::RightStickDown, settings::Id::KeyUnallocRSDown, settings::Id::KeyUnallocRSDown2 },
        { PadInput::RightStickLeft, settings::Id::KeyUnallocRSLeft, settings::Id::KeyUnallocRSLeft2 },
        { PadInput::RightStickRight, settings::Id::KeyUnallocRSRight, settings::Id::KeyUnallocRSRight2 },
        { PadInput::Y, settings::Id::KeyUnallocY, settings::Id::KeyUnallocY2 },
        { PadInput::LB, settings::Id::KeyUnallocLB, settings::Id::KeyUnallocLB2 },
        { PadInput::RB, settings::Id::KeyUnallocRB, settings::Id::KeyUnallocRB2 },
        { PadInput::LeftTrigger, settings::Id::KeyUnallocLT, settings::Id::KeyUnallocLT2 },
        { PadInput::RightTrigger, settings::Id::KeyUnallocRT, settings::Id::KeyUnallocRT2 },
        { PadInput::DpadLeft, settings::Id::KeyUnallocDpadLeft, settings::Id::KeyUnallocDpadLeft2 },
        { PadInput::DpadRight, settings::Id::KeyUnallocDpadRight, settings::Id::KeyUnallocDpadRight2 },
        { PadInput::Back, settings::Id::KeyUnallocBack, settings::Id::KeyUnallocBack2 },
    };
    constexpr size_t kUnallocCount = std::size(kUnallocEntries);

    consteval bool UnallocInOrder()
    {
        for (size_t i = 0; i < kUnallocCount; i++)
            if (size_t(kUnallocEntries[i].id) != size_t(settings::Id::KeyUnallocB) + 2 * i ||
                size_t(kUnallocEntries[i].id2) != size_t(kUnallocEntries[i].id) + 1)
                return false;
        return true;
    }
    static_assert(UnallocInOrder(), "kUnallocEntries match KeyUnalloc* pairs in settings::Id");

    constexpr bool IsUnallocKeyId(settings::Id id)
    {
        return size_t(id) >= size_t(settings::Id::KeyUnallocB) &&
               size_t(id) <= size_t(settings::Id::KeyUnallocBack2);
    }

    constexpr const UnallocEntry& UnallocEntryOf(settings::Id id)
    {
        return kUnallocEntries[(size_t(id) - size_t(settings::Id::KeyUnallocB)) / 2];
    }

    constexpr bool IsAllocatedInDrivingHud(PadInput input, int controlType)
    {
        const int t = NormalizeControlType(controlType);
        if ((t == 1 || t == 6) && input == PadInput::LB)
            return true;  // secondary Look Back
        for (const Entry& e : kEntries)
        {
            if (e.context == Context::Menu)
                continue;
            if (PadInputFor(e.op, t) == input)
                return true;
        }
        return false;
    }

    // Converts a #27 controller::Input to its hid::keymap::Control equivalent.
    constexpr PadInput PadInputFromControllerInput(game::controller::Input in)
    {
        using CIn = game::controller::Input;
        switch (in)
        {
        case CIn::A:               return PadInput::A;
        case CIn::B:               return PadInput::B;
        case CIn::X:               return PadInput::X;
        case CIn::Y:               return PadInput::Y;
        case CIn::LB:              return PadInput::LB;
        case CIn::RB:              return PadInput::RB;
        case CIn::LT:              return PadInput::LeftTrigger;
        case CIn::RT:              return PadInput::RightTrigger;
        case CIn::LeftStickClick:  return PadInput::LeftStickClick;
        case CIn::RightStickClick: return PadInput::RightStickClick;
        case CIn::RightStickUp:    return PadInput::RightStickUp;
        case CIn::RightStickDown:  return PadInput::RightStickDown;
        case CIn::RightStickLeft:  return PadInput::RightStickLeft;
        case CIn::RightStickRight: return PadInput::RightStickRight;
        case CIn::DpadUp:          return PadInput::DpadUp;
        case CIn::DpadDown:        return PadInput::DpadDown;
        case CIn::DpadLeft:        return PadInput::DpadLeft;
        case CIn::DpadRight:       return PadInput::DpadRight;
        case CIn::Back:            return PadInput::Back;
        case CIn::Count:           break;
        }
        return PadInput::A;
    }

    // Converts a hid::keymap::Control back to controller::Input (or Count if fixed-only).
    constexpr game::controller::Input ControllerInputFromPadInput(PadInput in)
    {
        using CIn = game::controller::Input;
        switch (in)
        {
        case PadInput::A:               return CIn::A;
        case PadInput::B:               return CIn::B;
        case PadInput::X:               return CIn::X;
        case PadInput::Y:               return CIn::Y;
        case PadInput::LB:              return CIn::LB;
        case PadInput::RB:              return CIn::RB;
        case PadInput::LeftTrigger:     return CIn::LT;
        case PadInput::RightTrigger:    return CIn::RT;
        case PadInput::LeftStickClick:  return CIn::LeftStickClick;
        case PadInput::RightStickClick: return CIn::RightStickClick;
        case PadInput::RightStickUp:    return CIn::RightStickUp;
        case PadInput::RightStickDown:  return CIn::RightStickDown;
        case PadInput::RightStickLeft:  return CIn::RightStickLeft;
        case PadInput::RightStickRight: return CIn::RightStickRight;
        case PadInput::DpadUp:          return CIn::DpadUp;
        case PadInput::DpadDown:        return CIn::DpadDown;
        case PadInput::DpadLeft:        return CIn::DpadLeft;
        case PadInput::DpadRight:       return CIn::DpadRight;
        case PadInput::Back:            return CIn::Back;
        default:                        return CIn::Count;
        }
    }

    // #27 controller::Action for an Operation, or Action::Count for non-remappable rows
    // (Steer Left/Right, Pause, Next Song, Skip Cutscene, and Menu operations).
    constexpr game::controller::Action ControllerActionFor(Operation op)
    {
        using A = game::controller::Action;
        switch (op)
        {
        case Operation::Accelerate:   return A::Gas;
        case Operation::Brake:        return A::Brake;
        case Operation::Ebrake:       return A::Ebrake;
        case Operation::Nitrous:      return A::Nitrous;
        case Operation::Speedbreaker: return A::Speedbreaker;
        case Operation::ShiftUp:      return A::ShiftUp;
        case Operation::ShiftDown:    return A::ShiftDown;
        case Operation::Camera:       return A::Camera;
        case Operation::LookBack:     return A::LookBack;
        case Operation::Reset:        return A::Reset;
        case Operation::Engage:       return A::Engage;
        case Operation::WorldMap:     return A::PadLeft;
        case Operation::Sms:          return A::PadRight;
        case Operation::Blacklist:    return A::PadDown;
        default:                      return A::Count;
        }
    }

    // Builds a valid 15-input #27 Layout seeded from the active Control Type's
    // stick configuration (1..5), keeping LookBack2 on LB for Type 1/6 and on
    // unused RightStickLeft for Types 2..5 / 7..10.
    constexpr game::controller::Layout SeedPadLayoutFromControlType(int controlType)
    {
        const int t = NormalizeControlType(controlType);
        const int stickType = ((t - 1) % 5) + 1;
        if (stickType == 1)
            return game::controller::DefaultLayout();
        using A = game::controller::Action;
        game::controller::Layout l{};
        l[size_t(A::Gas)] = ControllerInputFromPadInput(PadInputFor(Operation::Accelerate, stickType));
        l[size_t(A::Brake)] = ControllerInputFromPadInput(PadInputFor(Operation::Brake, stickType));
        l[size_t(A::Ebrake)] = ControllerInputFromPadInput(PadInputFor(Operation::Ebrake, stickType));
        l[size_t(A::Nitrous)] = ControllerInputFromPadInput(PadInputFor(Operation::Nitrous, stickType));
        l[size_t(A::Speedbreaker)] = ControllerInputFromPadInput(PadInputFor(Operation::Speedbreaker, stickType));
        l[size_t(A::ShiftUp)] = ControllerInputFromPadInput(PadInputFor(Operation::ShiftUp, stickType));
        l[size_t(A::ShiftDown)] = ControllerInputFromPadInput(PadInputFor(Operation::ShiftDown, stickType));
        l[size_t(A::Camera)] = ControllerInputFromPadInput(PadInputFor(Operation::Camera, stickType));
        l[size_t(A::LookBack)] = ControllerInputFromPadInput(PadInputFor(Operation::LookBack, stickType));
        l[size_t(A::LookBack2)] = game::controller::Input::RightStickLeft;
        l[size_t(A::Reset)] = ControllerInputFromPadInput(PadInputFor(Operation::Reset, stickType));
        l[size_t(A::Engage)] = ControllerInputFromPadInput(PadInputFor(Operation::Engage, stickType));
        l[size_t(A::PadLeft)] = ControllerInputFromPadInput(PadInputFor(Operation::WorldMap, stickType));
        l[size_t(A::PadRight)] = ControllerInputFromPadInput(PadInputFor(Operation::Sms, stickType));
        l[size_t(A::PadDown)] = ControllerInputFromPadInput(PadInputFor(Operation::Blacklist, stickType));
        return l;
    }

    // Settings Id for an operation's optional secondary controller binding
    // (`PadLookBack2` for LookBack; `Pad*2` for all other 37 operations).
    constexpr settings::Id PadSecondaryIdFor(Operation op)
    {
        switch (op)
        {
        case Operation::Accelerate:   return settings::Id::PadGas2;
        case Operation::Brake:        return settings::Id::PadBrake2;
        case Operation::SteerLeft:    return settings::Id::PadSteerLeft2;
        case Operation::SteerRight:   return settings::Id::PadSteerRight2;
        case Operation::Ebrake:       return settings::Id::PadEbrake2;
        case Operation::Nitrous:      return settings::Id::PadNitrous2;
        case Operation::Speedbreaker: return settings::Id::PadSpeedbreaker2;
        case Operation::ShiftUp:      return settings::Id::PadShiftUp2;
        case Operation::ShiftDown:    return settings::Id::PadShiftDown2;
        case Operation::Camera:       return settings::Id::PadCamera2;
        case Operation::LookBack:     return settings::Id::PadLookBack2;
        case Operation::Reset:        return settings::Id::PadReset2;
        case Operation::Pause:        return settings::Id::PadPause2;
        case Operation::Engage:       return settings::Id::PadEngage2;
        case Operation::WorldMap:     return settings::Id::PadWorldMap2;
        case Operation::Sms:          return settings::Id::PadSms2;
        case Operation::Blacklist:    return settings::Id::PadBlacklist2;
        case Operation::NextSong:     return settings::Id::PadNextSong2;
        case Operation::SkipCutscene: return settings::Id::PadSkipCutscene2;
        case Operation::MenuUp:       return settings::Id::PadMenuUp2;
        case Operation::MenuDown:     return settings::Id::PadMenuDown2;
        case Operation::MenuLeft:     return settings::Id::PadMenuLeft2;
        case Operation::MenuRight:    return settings::Id::PadMenuRight2;
        case Operation::MenuAccept:   return settings::Id::PadMenuAccept2;
        case Operation::MenuBack:     return settings::Id::PadMenuBack2;
        case Operation::MenuStart:    return settings::Id::PadMenuStart2;
        case Operation::MenuPrevTab:  return settings::Id::PadMenuPrevTab2;
        case Operation::MenuNextTab:  return settings::Id::PadMenuNextTab2;
        case Operation::MenuActionX:  return settings::Id::PadMenuActionX2;
        case Operation::MenuOptionY:  return settings::Id::PadMenuOptionY2;
        case Operation::MenuZoomIn:   return settings::Id::PadMenuZoomIn2;
        case Operation::MenuZoomOut:  return settings::Id::PadMenuZoomOut2;
        case Operation::MenuCamUp:    return settings::Id::PadMenuCamUp2;
        case Operation::MenuCamDown:  return settings::Id::PadMenuCamDown2;
        case Operation::MenuCamLeft:  return settings::Id::PadMenuCamLeft2;
        case Operation::MenuCamRight: return settings::Id::PadMenuCamRight2;
        case Operation::MenuTrax:     return settings::Id::PadMenuTrax2;
        case Operation::MenuExtraRS:  return settings::Id::PadMenuExtraRS2;
        case Operation::Count:        break;
        }
        return settings::Id::Count;
    }

    // Settings Id for an operation's primary controller binding (#27's PadGas..PadBlacklist
    // or non-#27 override PadSteerLeft..PadMenuExtraRS).
    constexpr settings::Id PadPrimaryIdFor(Operation op)
    {
        if (const game::controller::Action act = ControllerActionFor(op); act != game::controller::Action::Count)
            return game::controller::Info(act).id;
        switch (op)
        {
        case Operation::SteerLeft:    return settings::Id::PadSteerLeft;
        case Operation::SteerRight:   return settings::Id::PadSteerRight;
        case Operation::Pause:        return settings::Id::PadPause;
        case Operation::NextSong:     return settings::Id::PadNextSong;
        case Operation::SkipCutscene: return settings::Id::PadSkipCutscene;
        case Operation::MenuUp:       return settings::Id::PadMenuUp;
        case Operation::MenuDown:     return settings::Id::PadMenuDown;
        case Operation::MenuLeft:     return settings::Id::PadMenuLeft;
        case Operation::MenuRight:    return settings::Id::PadMenuRight;
        case Operation::MenuAccept:   return settings::Id::PadMenuAccept;
        case Operation::MenuBack:     return settings::Id::PadMenuBack;
        case Operation::MenuStart:    return settings::Id::PadMenuStart;
        case Operation::MenuPrevTab:  return settings::Id::PadMenuPrevTab;
        case Operation::MenuNextTab:  return settings::Id::PadMenuNextTab;
        case Operation::MenuActionX:  return settings::Id::PadMenuActionX;
        case Operation::MenuOptionY:  return settings::Id::PadMenuOptionY;
        case Operation::MenuZoomIn:   return settings::Id::PadMenuZoomIn;
        case Operation::MenuZoomOut:  return settings::Id::PadMenuZoomOut;
        case Operation::MenuCamUp:    return settings::Id::PadMenuCamUp;
        case Operation::MenuCamDown:  return settings::Id::PadMenuCamDown;
        case Operation::MenuCamLeft:  return settings::Id::PadMenuCamLeft;
        case Operation::MenuCamRight: return settings::Id::PadMenuCamRight;
        case Operation::MenuTrax:     return settings::Id::PadMenuTrax;
        case Operation::MenuExtraRS:  return settings::Id::PadMenuExtraRS;
        default:                      return settings::Id::Count;
        }
    }

    constexpr size_t kExtraSecondaryCount = 24;
    constexpr size_t kExtraPrimaryCount = 24;

    template <typename ReadId>
    inline std::array<PadInput, kOperations> ReadNon27PadControls(bool secondary, ReadId&& readId)
    {
        std::array<PadInput, kOperations> out{};
        out.fill(PadInput::Count);
        for (const Entry& e : kEntries)
        {
            if (ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const settings::Id sid = secondary ? PadSecondaryIdFor(e.op) : PadPrimaryIdFor(e.op);
            if (sid == settings::Id::Count)
                continue;
            const int v = readId(sid);
            if (v >= 0 && size_t(v) < km::kControls)
                out[size_t(e.op)] = PadInput(v);
        }
        return out;
    }

    inline std::array<PadInput, kOperations> StoredPadPrimaries()
    {
        return ReadNon27PadControls(false, [](settings::Id id) { return int(settings::GetStoredValue(id)); });
    }

    inline std::array<PadInput, kOperations> StoredPadSecondaries()
    {
        return ReadNon27PadControls(true, [](settings::Id id) { return int(settings::GetStoredValue(id)); });
    }

    inline std::array<PadInput, kOperations> EffectivePadPrimaries()
    {
        return ReadNon27PadControls(false, [](settings::Id id) { return settings::GetInt(id); });
    }

    inline std::array<PadInput, kOperations> EffectivePadSecondaries()
    {
        return ReadNon27PadControls(true, [](settings::Id id) { return settings::GetInt(id); });
    }

    inline bool HasStoredNon27Pad(bool menuMatch, bool secondary)
    {
        for (const Entry& e : kEntries)
        {
            if (ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            if ((e.context == Context::Menu) != menuMatch)
                continue;
            const settings::Id sid = secondary ? PadSecondaryIdFor(e.op) : PadPrimaryIdFor(e.op);
            if (sid == settings::Id::Count)
                continue;
            const int v = int(settings::GetStoredValue(sid));
            if (v >= 0 && size_t(v) < km::kControls)
                return true;
        }
        return false;
    }

    inline bool HasExtraDrivingPrimary()   { return HasStoredNon27Pad(false, false); }
    inline bool HasExtraDrivingSecondary() { return HasStoredNon27Pad(false, true); }
    inline bool HasMenuPadPrimary()        { return HasStoredNon27Pad(true, false); }
    inline bool HasMenuPadSecondary()      { return HasStoredNon27Pad(true, true); }

    constexpr bool IsExtraPadAllocated(PadInput input, std::span<const PadInput> extraDriving)
    {
        if (size_t(input) >= km::kControls)
            return false;
        for (const PadInput ex : extraDriving)
            if (ex == input)
                return true;
        return false;
    }

    constexpr bool IsExtraPadAllocated(PadInput input, std::span<const game::controller::Input> extraDriving)
    {
        const game::controller::Input cin = ControllerInputFromPadInput(input);
        if (cin == game::controller::Input::Count)
            return false;
        for (const game::controller::Input ex : extraDriving)
            if (ex == cin)
                return true;
        return false;
    }

    constexpr bool IsAllocatedInCustomLayout(PadInput input, const game::controller::Layout& padLayout,
        const game::controller::SecondaryLayout& secLayout = game::controller::DefaultSecondaryLayout(),
        std::span<const PadInput> extraSec = {},
        std::span<const PadInput> extraPrim = {})
    {
        if (input == PadInput::LeftStickLeft || input == PadInput::LeftStickRight ||
            input == PadInput::Start || input == PadInput::LeftStickClick || input == PadInput::A)
            return true;  // steering, pause, EA Trax skip, cutscene skip stay allocated in #27
        if (IsExtraPadAllocated(input, extraPrim) || IsExtraPadAllocated(input, extraSec))
            return true;
        const game::controller::Input cin = ControllerInputFromPadInput(input);
        if (cin == game::controller::Input::Count)
            return false;
        return game::controller::ActionOn(padLayout, cin) != game::controller::Action::Count
            || game::controller::SecondaryActionOn(secLayout, cin) != game::controller::Action::Count;
    }

    // True when `input` is assigned to any Menu operation (`MenuUp..MenuExtraRS`),
    // either via an explicit primary override/default or an optional secondary.
    constexpr bool IsAllocatedInMenus(PadInput input,
        std::span<const PadInput> primOverrides = {},
        std::span<const PadInput> secOverrides = {})
    {
        if (size_t(input) >= km::kControls)
            return false;
        for (const Entry& e : kEntries)
        {
            if (e.context != Context::Menu)
                continue;
            const size_t idx = size_t(e.op);
            const PadInput prim = (idx < primOverrides.size() && primOverrides[idx] != PadInput::Count)
                ? primOverrides[idx]
                : PadInputFor(e.op, 1);
            if (prim == input)
                return true;
            if (idx < secOverrides.size() && secOverrides[idx] == input)
                return true;
        }
        return false;
    }

    // True when `input` is already allocated anywhere in Driving, HUD, or Menus
    // (active Control Type, #27 custom layout/secondaries, or non-#27 overrides).
    constexpr bool IsAllocated(PadInput input, int controlType,
        const game::controller::Layout& padLayout,
        const game::controller::SecondaryLayout& secLayout = game::controller::DefaultSecondaryLayout(),
        bool customLayoutMap = false,
        std::span<const PadInput> primOverrides = {},
        std::span<const PadInput> secOverrides = {})
    {
        if (size_t(input) >= km::kControls)
            return false;
        const int t = NormalizeControlType(controlType);
        for (const Entry& e : kEntries)
        {
            if (e.context == Context::Menu)
                continue;
            const size_t idx = size_t(e.op);
            const game::controller::Action act = ControllerActionFor(e.op);
            if (act != game::controller::Action::Count)
            {
                const PadInput prim = customLayoutMap
                    ? PadInputFromControllerInput(padLayout[size_t(act)])
                    : PadInputFor(e.op, t);
                if (prim == input)
                    return true;
                if (e.op == Operation::LookBack)
                {
                    const PadInput lb2 = customLayoutMap
                        ? PadInputFromControllerInput(padLayout[size_t(game::controller::Action::LookBack2)])
                        : ((t == 1 || t == 6) ? PadInput::LB : PadInput::Count);
                    if (lb2 == input)
                        return true;
                }
                const size_t secIdx = game::controller::SecondaryIndex(act);
                if (secIdx < game::controller::kSecondaryActions &&
                    PadInputFromControllerInput(secLayout[secIdx]) == input)
                    return true;
            }
            else
            {
                const int opType = (customLayoutMap && (e.op == Operation::SteerLeft || e.op == Operation::SteerRight)) ? 1 : t;
                const PadInput prim = (idx < primOverrides.size() && primOverrides[idx] != PadInput::Count)
                    ? primOverrides[idx]
                    : PadInputFor(e.op, opType);
                if (prim == input)
                    return true;
                if (idx < secOverrides.size() && secOverrides[idx] == input)
                    return true;
            }
        }
        return IsAllocatedInMenus(input, primOverrides, secOverrides);
    }

    // Reads normalized [0, 1] deflection/press of Xbox 360 control `in` from XInput BasePad.
    // XInput stick Y is positive up (`key_map.h` + `input.cpp`).
    constexpr float ReadPadControl(const hid::BasePad& base, PadInput in)
    {
        if (size_t(in) >= km::kControls)
            return 0.0f;
        const auto& info = km::kControlTable[size_t(in)];
        switch (info.role)
        {
        case km::Role::Button:       return (base.buttons & info.button) ? 1.0f : 0.0f;
        case km::Role::LeftTrigger:  return std::clamp(base.lt, 0.0f, 1.0f);
        case km::Role::RightTrigger: return std::clamp(base.rt, 0.0f, 1.0f);
        case km::Role::AxisNeg:      return std::clamp(-base.axes[size_t(info.axis)], 0.0f, 1.0f);
        case km::Role::AxisPos:      return std::clamp(base.axes[size_t(info.axis)], 0.0f, 1.0f);
        }
        return 0.0f;
    }

    constexpr void ClearPadControl(hid::BasePad& base, PadInput in)
    {
        if (size_t(in) >= km::kControls)
            return;
        const auto& info = km::kControlTable[size_t(in)];
        switch (info.role)
        {
        case km::Role::Button:       base.buttons &= uint16_t(~info.button); break;
        case km::Role::LeftTrigger:  base.lt = 0.0f; break;
        case km::Role::RightTrigger: base.rt = 0.0f; break;
        case km::Role::AxisNeg:
            if (base.axes[size_t(info.axis)] < 0.0f)
                base.axes[size_t(info.axis)] = 0.0f;
            break;
        case km::Role::AxisPos:
            if (base.axes[size_t(info.axis)] > 0.0f)
                base.axes[size_t(info.axis)] = 0.0f;
            break;
        }
    }

    constexpr void WritePadControl(hid::BasePad& base, PadInput in, float v)
    {
        v = std::clamp(v, 0.0f, 1.0f);
        if (v <= 0.0f || size_t(in) >= km::kControls)
            return;
        const auto& info = km::kControlTable[size_t(in)];
        switch (info.role)
        {
        case km::Role::Button:
            if (v > 0.5f)
                base.buttons |= info.button;
            break;
        case km::Role::LeftTrigger:
            base.lt = std::max(base.lt, v);
            break;
        case km::Role::RightTrigger:
            base.rt = std::max(base.rt, v);
            break;
        case km::Role::AxisNeg:
        {
            const float pos = std::max(0.0f, base.axes[size_t(info.axis)]);
            const float neg = std::max(std::max(0.0f, -base.axes[size_t(info.axis)]), v);
            base.axes[size_t(info.axis)] = std::clamp(pos - neg, -1.0f, 1.0f);
            break;
        }
        case km::Role::AxisPos:
        {
            const float pos = std::max(std::max(0.0f, base.axes[size_t(info.axis)]), v);
            const float neg = std::max(0.0f, -base.axes[size_t(info.axis)]);
            base.axes[size_t(info.axis)] = std::clamp(pos - neg, -1.0f, 1.0f);
            break;
        }
        }
    }

    constexpr bool IsPadControlDown(const hid::BasePad& base, PadInput in)
    {
        if (size_t(in) >= km::kControls)
            return false;
        const auto& info = km::kControlTable[size_t(in)];
        if (info.role == km::Role::Button)
            return (base.buttons & info.button) != 0;
        const float thresh = (info.role == km::Role::LeftTrigger || info.role == km::Role::RightTrigger) ? 0.5f : 0.6f;
        return ReadPadControl(base, in) > thresh;
    }

    constexpr bool IsControllerInputDown(const hid::BasePad& base, game::controller::Input in)
    {
        return size_t(in) < game::controller::kInputs && IsPadControlDown(base, PadInputFromControllerInput(in));
    }

    // Applies non-#27 primary controller overrides (`SteerLeft/Right`, `Pause`,
    // `NextSong`, `SkipCutscene`, and `MenuUp..MenuExtraRS`) onto `raw` for `context`.
    constexpr hid::BasePad ApplyPadPrimaryOverrides(const hid::BasePad& raw, int controlType, Context context,
        std::span<const PadInput> primaryOverrides,
        bool customLayoutMap = false,
        const game::controller::Layout& hudLayout = game::controller::DefaultLayout())
    {
        const int t = NormalizeControlType(controlType);
        hid::BasePad out = raw;
        auto targetOf = [&](const Entry& e) -> PadInput {
            const int opType = (customLayoutMap && (e.op == Operation::SteerLeft || e.op == Operation::SteerRight)) ? 1 : t;
            return PadInputFor(e.op, opType);
        };
        auto overrideOf = [&](Operation op) -> PadInput {
            return size_t(op) < primaryOverrides.size() ? primaryOverrides[size_t(op)] : PadInput::Count;
        };
        for (const Entry& e : kEntries)
        {
            if (e.context != context || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const PadInput custom = overrideOf(e.op);
            const PadInput nativeIn = targetOf(e);
            if (custom == PadInput::Count || custom == nativeIn)
                continue;
            if (customLayoutMap && context == Context::Hud)
            {
                const game::controller::Input cin = ControllerInputFromPadInput(nativeIn);
                const game::controller::Action act = game::controller::ActionOn(hudLayout, cin);
                if (act != game::controller::Action::Count && game::controller::Info(act).hud)
                    continue;
            }
            ClearPadControl(out, nativeIn);
        }
        for (const Entry& e : kEntries)
        {
            if (e.context != context || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const PadInput custom = overrideOf(e.op);
            const PadInput nativeIn = targetOf(e);
            if (custom == PadInput::Count || custom == nativeIn)
                continue;
            WritePadControl(out, nativeIn, ReadPadControl(raw, custom));
        }
        return out;
    }

    inline bool HasPadPrimaryOverrides(Context context)
    {
        for (const Entry& e : kEntries)
        {
            if (e.context != context || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const int v = settings::GetInt(PadPrimaryIdFor(e.op));
            if (v >= 0 && size_t(v) < km::kControls)
                return true;
        }
        return false;
    }

    inline hid::BasePad RemapPadBase(const hid::BasePad& raw, int controlType, Context context,
        bool customLayoutMap = false,
        const game::controller::Layout& hudLayout = game::controller::DefaultLayout())
    {
        const auto overrides = EffectivePadPrimaries();
        return ApplyPadPrimaryOverrides(raw, controlType, context, overrides, customLayoutMap, hudLayout);
    }

    // Resolves optional secondary Xbox 360 bindings on operations not managed
    // directly by #27's attrib hook (Steering, Pause, Next Song, Skip Cutscene,
    // and Menus) for `context` under `controlType`.
    inline km::Resolved ResolvePadSecondaries(const hid::BasePad& base, int controlType, Context context)
    {
        const int t = NormalizeControlType(controlType);
        km::Resolved r;
        for (const Entry& e : kEntries)
        {
            if (e.context != context || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const int v = settings::GetInt(PadSecondaryIdFor(e.op));
            if (v >= 0 && size_t(v) < km::kControls && IsPadControlDown(base, PadInput(v)))
                km::Apply(r, PadInputFor(e.op, t));
        }
        for (float& v : r.axis)
            v = std::clamp(v, -1.0f, 1.0f);
        return r;
    }

    constexpr Context ContextOfKeyId(settings::Id id)
    {
        return IsUnallocKeyId(id) ? Context::Unallocated : EntryOf(id).context;
    }

    constexpr PadInput PadInputForKeyId(settings::Id id, int controlType)
    {
        return IsUnallocKeyId(id) ? UnallocEntryOf(id).pad : PadInputFor(EntryOf(id).op, controlType);
    }

    constexpr const char* XboxLabelFor(Operation op, int controlType)
    {
        const int t = NormalizeControlType(controlType);
        if (op == Operation::LookBack && (t == 1 || t == 6))
            return "Y / LB";
        return km::Info(PadInputFor(op, t)).label;
    }

    constexpr const char* XboxLabelForKeyId(settings::Id id, int controlType)
    {
        if (IsUnallocKeyId(id))
            return km::Info(UnallocEntryOf(id).pad).label;
        return XboxLabelFor(EntryOf(id).op, controlType);
    }

    // Resolves `pressed[op]` into an Xbox 360 pad state for `context` under
    // `controlType` (1-10). Also supports Look Back's secondary LB binding on
    // Control Types 1 & 6 matching the game's collection records.
    constexpr km::Resolved Resolve(int controlType, Context context, const bool (&pressed)[kOperations])
    {
        const int t = NormalizeControlType(controlType);
        km::Resolved r;
        for (size_t i = 0; i < kOperations; i++)
        {
            if (!pressed[i] || kEntries[i].context != context)
                continue;
            km::Apply(r, PadInputFor(kEntries[i].op, t));
        }
        for (float& v : r.axis)
            v = std::clamp(v, -1.0f, 1.0f);
        return r;
    }

    // Convenience helper: checks held keyboard scancodes against each Key
    // setting directly and resolves `context` for `controlType`. When
    // resolving `Context::Driving`, also applies keys bound to Xbox 360 inputs
    // currently shown under `Not Allocated` for `controlType`.
    inline km::Resolved ResolveKeys(const hid::KeyMask& held, int controlType, Context context)
    {
        const int t = NormalizeControlType(controlType);
        km::Resolved r;
        if (held.Any())
        {
            for (size_t i = 0; i < kOperations; i++)
            {
                if (kEntries[i].context != context)
                    continue;
                const int k1 = settings::GetInt(kEntries[i].id);
                const int k2 = settings::GetInt(kEntries[i].id2);
                if ((k1 > 0 && held.Down(uint16_t(k1))) || (k2 > 0 && held.Down(uint16_t(k2))))
                    km::Apply(r, PadInputFor(kEntries[i].op, t));
            }
            if (context == Context::Driving)
            {
                const game::controller::Layout padLayout = game::controller::EffectiveLayout();
                const game::controller::SecondaryLayout secLayout = game::controller::EffectiveSecondaryLayout();
                const auto primOverrides = EffectivePadPrimaries();
                const auto secOverrides = EffectivePadSecondaries();
                const bool customLayoutMap = !game::controller::IsDefault(padLayout)
                    || !game::controller::IsSecondaryDefault(secLayout);
                for (const UnallocEntry& u : kUnallocEntries)
                {
                    if (IsAllocated(u.pad, t, padLayout, secLayout, customLayoutMap, primOverrides, secOverrides))
                        continue;
                    const int k1 = settings::GetInt(u.id);
                    const int k2 = settings::GetInt(u.id2);
                    if ((k1 > 0 && held.Down(uint16_t(k1))) || (k2 > 0 && held.Down(uint16_t(k2))))
                        km::Apply(r, u.pad);
                }
            }
            for (float& v : r.axis)
                v = std::clamp(v, -1.0f, 1.0f);
        }
        return r;
    }
}
