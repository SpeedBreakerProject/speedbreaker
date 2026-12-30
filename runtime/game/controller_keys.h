// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Need for Speed: Most Wanted's input operations (Settings > Controls):
// 51 game operations across Driving (12), HUD (7), Menus & Shops (15),
// Garage Car Camera (4), Car Showcase (2), and World Map (11), each with
// Primary and Secondary keyboard ([keys]) bindings resolved per active
// map/screen context in sub_8239DB08 across all 10 Xbox 360 Control Types:
//   - Controller bindings on Driving/HUD's 14 core actions remain on
//     GitHub #27's native attrib layout (`controller_layout.h`), keeping all
//     10 Control Types' analog fidelity, Player 2, and controller diagrams.
//   - Non-#27 Driving/HUD (`Steer`, `Pause`, `Next Song`, `Skip Cutscene`),
//     `Menus & Shops`, `Garage & Showcase`, and `World Map` support optional
//     controller Primary & Secondary overrides (`default` / `none` when untouched).
//
// Kept under game/ rather than hid/ so hid/ stays free of game-specific
// action lists. Header only and SDL-free; tests/key_map_test.cpp checks
// every operation across all 10 Control Types and screen contexts.
#pragma once
#include <game/controller_layout.h>
#include <hid/input_sources.h>
#include <hid/key_map.h>
#include <user/settings.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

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
    // (Map::Hud), and separated Menu scopes (Map::Other).
    enum class Context : uint8_t { Driving, Hud, Menu, Camera, Showcase, WorldMap };

    // Active screen variant inside Map::Other (detected from loaded .fng).
    enum class MenuScreen : uint8_t { Normal, Showcase, WorldMap };

    constexpr bool IsMenuGroup(Context c)
    {
        return c != Context::Driving && c != Context::Hud;
    }

    // True when two contexts belong to the same runtime realm (Driving+HUD vs
    // World Map vs Menu+Garage/Showcase). ShowcaseZoom vs MenuTab* separation is
    // refined further by OperationsConflict().
    constexpr bool SameGroup(Context a, Context b)
    {
        if (a == Context::Driving || a == Context::Hud)
            return b == Context::Driving || b == Context::Hud;
        if (b == Context::Driving || b == Context::Hud)
            return false;
        if (a == Context::WorldMap || b == Context::WorldMap)
            return a == b;
        return true;
    }

    enum class Operation : uint8_t
    {
        // Driving
        Accelerate, Brake, SteerLeft, SteerRight,
        Ebrake, Nitrous, Speedbreaker, ShiftUp, ShiftDown,
        Camera, LookBack, Reset,
        // HUD
        Pause, Engage, WorldMap, Sms, Blacklist, NextSong, SkipCutscene,
        // Menus & Shops
        MenuUp, MenuDown, MenuLeft, MenuRight,
        MenuAccept, MenuBack, MenuStart,
        MenuTabPrev, MenuTabNext,
        MenuPrevTab, MenuNextTab, MenuActionX, MenuOptionY,
        MenuTrax, MenuExtraRS,
        // Garage & Showcase Car Camera
        CarCamUp, CarCamDown, CarCamLeft, CarCamRight,
        // Car Showcase (keyboard-only)
        ShowcaseZoomIn, ShowcaseZoomOut,
        // World Map (keyboard-only)
        MapCursorUp, MapCursorDown, MapCursorLeft, MapCursorRight,
        MapPrevTab, MapNextTab, MapZoomIn, MapZoomOut,
        MapGps, MapIcons, MapBack,
        Count
    };
    constexpr size_t kOperations = size_t(Operation::Count);

    struct Entry
    {
        Operation op;
        Context context;
        settings::Id id;
        settings::Id id2;
        settings::Id padId;
        settings::Id padId2;
    };

    inline constexpr Entry kEntries[kOperations] = {
        // Driving (#27 actions + non-#27 Steer Left/Right)
        { Operation::Accelerate, Context::Driving, settings::Id::KeyAccelerate, settings::Id::KeyAccelerate2, settings::Id::PadGas, settings::Id::PadGas2 },
        { Operation::Brake, Context::Driving, settings::Id::KeyBrake, settings::Id::KeyBrake2, settings::Id::PadBrake, settings::Id::PadBrake2 },
        { Operation::SteerLeft, Context::Driving, settings::Id::KeySteerLeft, settings::Id::KeySteerLeft2, settings::Id::PadSteerLeft, settings::Id::PadSteerLeft2 },
        { Operation::SteerRight, Context::Driving, settings::Id::KeySteerRight, settings::Id::KeySteerRight2, settings::Id::PadSteerRight, settings::Id::PadSteerRight2 },
        { Operation::Ebrake, Context::Driving, settings::Id::KeyEbrake, settings::Id::KeyEbrake2, settings::Id::PadEbrake, settings::Id::PadEbrake2 },
        { Operation::Nitrous, Context::Driving, settings::Id::KeyNitrous, settings::Id::KeyNitrous2, settings::Id::PadNitrous, settings::Id::PadNitrous2 },
        { Operation::Speedbreaker, Context::Driving, settings::Id::KeySpeedbreaker, settings::Id::KeySpeedbreaker2, settings::Id::PadSpeedbreaker, settings::Id::PadSpeedbreaker2 },
        { Operation::ShiftUp, Context::Driving, settings::Id::KeyShiftUp, settings::Id::KeyShiftUp2, settings::Id::PadShiftUp, settings::Id::PadShiftUp2 },
        { Operation::ShiftDown, Context::Driving, settings::Id::KeyShiftDown, settings::Id::KeyShiftDown2, settings::Id::PadShiftDown, settings::Id::PadShiftDown2 },
        { Operation::Camera, Context::Driving, settings::Id::KeyCamera, settings::Id::KeyCamera2, settings::Id::PadCamera, settings::Id::PadCamera2 },
        { Operation::LookBack, Context::Driving, settings::Id::KeyLookBack, settings::Id::KeyLookBack2, settings::Id::PadLookBack, settings::Id::PadLookBack2 },
        { Operation::Reset, Context::Driving, settings::Id::KeyReset, settings::Id::KeyReset2, settings::Id::PadReset, settings::Id::PadReset2 },
        // HUD (#27 actions + Pause/NextSong/SkipCutscene)
        { Operation::Pause, Context::Hud, settings::Id::KeyPause, settings::Id::KeyPause2, settings::Id::PadPause, settings::Id::PadPause2 },
        { Operation::Engage, Context::Hud, settings::Id::KeyEngage, settings::Id::KeyEngage2, settings::Id::PadEngage, settings::Id::PadEngage2 },
        { Operation::WorldMap, Context::Hud, settings::Id::KeyWorldMap, settings::Id::KeyWorldMap2, settings::Id::PadWorldMap, settings::Id::PadWorldMap2 },
        { Operation::Sms, Context::Hud, settings::Id::KeySms, settings::Id::KeySms2, settings::Id::PadSms, settings::Id::PadSms2 },
        { Operation::Blacklist, Context::Hud, settings::Id::KeyBlacklist, settings::Id::KeyBlacklist2, settings::Id::PadBlacklist, settings::Id::PadBlacklist2 },
        { Operation::NextSong, Context::Hud, settings::Id::KeyNextSong, settings::Id::KeyNextSong2, settings::Id::PadNextSong, settings::Id::PadNextSong2 },
        { Operation::SkipCutscene, Context::Hud, settings::Id::KeySkipCutscene, settings::Id::KeySkipCutscene2, settings::Id::PadSkipCutscene, settings::Id::PadSkipCutscene2 },
        // Menus & Shops
        { Operation::MenuUp, Context::Menu, settings::Id::KeyMenuUp, settings::Id::KeyMenuUp2, settings::Id::PadMenuUp, settings::Id::PadMenuUp2 },
        { Operation::MenuDown, Context::Menu, settings::Id::KeyMenuDown, settings::Id::KeyMenuDown2, settings::Id::PadMenuDown, settings::Id::PadMenuDown2 },
        { Operation::MenuLeft, Context::Menu, settings::Id::KeyMenuLeft, settings::Id::KeyMenuLeft2, settings::Id::PadMenuLeft, settings::Id::PadMenuLeft2 },
        { Operation::MenuRight, Context::Menu, settings::Id::KeyMenuRight, settings::Id::KeyMenuRight2, settings::Id::PadMenuRight, settings::Id::PadMenuRight2 },
        { Operation::MenuAccept, Context::Menu, settings::Id::KeyMenuAccept, settings::Id::KeyMenuAccept2, settings::Id::PadMenuAccept, settings::Id::PadMenuAccept2 },
        { Operation::MenuBack, Context::Menu, settings::Id::KeyMenuBack, settings::Id::KeyMenuBack2, settings::Id::PadMenuBack, settings::Id::PadMenuBack2 },
        { Operation::MenuStart, Context::Menu, settings::Id::KeyMenuStart, settings::Id::KeyMenuStart2, settings::Id::PadMenuStart, settings::Id::PadMenuStart2 },
        { Operation::MenuTabPrev, Context::Menu, settings::Id::KeyMenuTabPrev, settings::Id::KeyMenuTabPrev2, settings::Id::PadMenuTabPrev, settings::Id::PadMenuTabPrev2 },
        { Operation::MenuTabNext, Context::Menu, settings::Id::KeyMenuTabNext, settings::Id::KeyMenuTabNext2, settings::Id::PadMenuTabNext, settings::Id::PadMenuTabNext2 },
        { Operation::MenuPrevTab, Context::Menu, settings::Id::KeyMenuPrevTab, settings::Id::KeyMenuPrevTab2, settings::Id::PadMenuPrevTab, settings::Id::PadMenuPrevTab2 },
        { Operation::MenuNextTab, Context::Menu, settings::Id::KeyMenuNextTab, settings::Id::KeyMenuNextTab2, settings::Id::PadMenuNextTab, settings::Id::PadMenuNextTab2 },
        { Operation::MenuActionX, Context::Menu, settings::Id::KeyMenuActionX, settings::Id::KeyMenuActionX2, settings::Id::PadMenuActionX, settings::Id::PadMenuActionX2 },
        { Operation::MenuOptionY, Context::Menu, settings::Id::KeyMenuOptionY, settings::Id::KeyMenuOptionY2, settings::Id::PadMenuOptionY, settings::Id::PadMenuOptionY2 },
        { Operation::MenuTrax, Context::Menu, settings::Id::KeyMenuTrax, settings::Id::KeyMenuTrax2, settings::Id::PadMenuTrax, settings::Id::PadMenuTrax2 },
        { Operation::MenuExtraRS, Context::Menu, settings::Id::KeyMenuExtraRS, settings::Id::KeyMenuExtraRS2, settings::Id::PadMenuExtraRS, settings::Id::PadMenuExtraRS2 },
        // Garage & Showcase Car Camera
        { Operation::CarCamUp, Context::Camera, settings::Id::KeyCarCamUp, settings::Id::KeyCarCamUp2, settings::Id::PadCarCamUp, settings::Id::PadCarCamUp2 },
        { Operation::CarCamDown, Context::Camera, settings::Id::KeyCarCamDown, settings::Id::KeyCarCamDown2, settings::Id::PadCarCamDown, settings::Id::PadCarCamDown2 },
        { Operation::CarCamLeft, Context::Camera, settings::Id::KeyCarCamLeft, settings::Id::KeyCarCamLeft2, settings::Id::PadCarCamLeft, settings::Id::PadCarCamLeft2 },
        { Operation::CarCamRight, Context::Camera, settings::Id::KeyCarCamRight, settings::Id::KeyCarCamRight2, settings::Id::PadCarCamRight, settings::Id::PadCarCamRight2 },
        // Car Showcase Zoom
        { Operation::ShowcaseZoomIn, Context::Showcase, settings::Id::KeyShowcaseZoomIn, settings::Id::KeyShowcaseZoomIn2, settings::Id::PadShowcaseZoomIn, settings::Id::PadShowcaseZoomIn2 },
        { Operation::ShowcaseZoomOut, Context::Showcase, settings::Id::KeyShowcaseZoomOut, settings::Id::KeyShowcaseZoomOut2, settings::Id::PadShowcaseZoomOut, settings::Id::PadShowcaseZoomOut2 },
        // World Map
        { Operation::MapCursorUp, Context::WorldMap, settings::Id::KeyMapCursorUp, settings::Id::KeyMapCursorUp2, settings::Id::PadMapCursorUp, settings::Id::PadMapCursorUp2 },
        { Operation::MapCursorDown, Context::WorldMap, settings::Id::KeyMapCursorDown, settings::Id::KeyMapCursorDown2, settings::Id::PadMapCursorDown, settings::Id::PadMapCursorDown2 },
        { Operation::MapCursorLeft, Context::WorldMap, settings::Id::KeyMapCursorLeft, settings::Id::KeyMapCursorLeft2, settings::Id::PadMapCursorLeft, settings::Id::PadMapCursorLeft2 },
        { Operation::MapCursorRight, Context::WorldMap, settings::Id::KeyMapCursorRight, settings::Id::KeyMapCursorRight2, settings::Id::PadMapCursorRight, settings::Id::PadMapCursorRight2 },
        { Operation::MapPrevTab, Context::WorldMap, settings::Id::KeyMapPrevTab, settings::Id::KeyMapPrevTab2, settings::Id::PadMapPrevTab, settings::Id::PadMapPrevTab2 },
        { Operation::MapNextTab, Context::WorldMap, settings::Id::KeyMapNextTab, settings::Id::KeyMapNextTab2, settings::Id::PadMapNextTab, settings::Id::PadMapNextTab2 },
        { Operation::MapZoomIn, Context::WorldMap, settings::Id::KeyMapZoomIn, settings::Id::KeyMapZoomIn2, settings::Id::PadMapZoomIn, settings::Id::PadMapZoomIn2 },
        { Operation::MapZoomOut, Context::WorldMap, settings::Id::KeyMapZoomOut, settings::Id::KeyMapZoomOut2, settings::Id::PadMapZoomOut, settings::Id::PadMapZoomOut2 },
        { Operation::MapGps, Context::WorldMap, settings::Id::KeyMapGps, settings::Id::KeyMapGps2, settings::Id::PadMapGps, settings::Id::PadMapGps2 },
        { Operation::MapIcons, Context::WorldMap, settings::Id::KeyMapIcons, settings::Id::KeyMapIcons2, settings::Id::PadMapIcons, settings::Id::PadMapIcons2 },
        { Operation::MapBack, Context::WorldMap, settings::Id::KeyMapBack, settings::Id::KeyMapBack2, settings::Id::PadMapBack, settings::Id::PadMapBack2 },
    };

    constexpr bool ActiveInMenuScreen(Operation op, MenuScreen screen)
    {
        if (size_t(op) >= kOperations)
            return false;
        const Context ctx = kEntries[size_t(op)].context;
        switch (screen)
        {
        case MenuScreen::WorldMap:
            return ctx == Context::WorldMap;
        case MenuScreen::Showcase:
            return ctx == Context::Camera || ctx == Context::Showcase ||
                   (ctx == Context::Menu && op != Operation::MenuTabPrev && op != Operation::MenuTabNext);
        case MenuScreen::Normal:
            return ctx == Context::Menu || ctx == Context::Camera;
        }
        return false;
    }

    // True when two operations can run on the same active game screen, so
    // sharing a key or controller button between them may conflict.
    constexpr bool OperationsConflict(Operation a, Operation b)
    {
        if (a == b || size_t(a) >= kOperations || size_t(b) >= kOperations)
            return false;
        const Context ca = kEntries[size_t(a)].context;
        const Context cb = kEntries[size_t(b)].context;
        if (!SameGroup(ca, cb))
            return false;
        auto isShopTab = [](Operation op) { return op == Operation::MenuTabPrev || op == Operation::MenuTabNext; };
        if ((ca == Context::Showcase && isShopTab(b)) || (cb == Context::Showcase && isShopTab(a)))
            return false;
        return true;
    }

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

    constexpr bool HasPadControl(Operation op)
    {
        return size_t(op) < kOperations && kEntries[size_t(op)].padId != settings::Id::Count;
    }

    constexpr settings::Id PadPrimaryIdFor(Operation op)
    {
        return size_t(op) < kOperations ? kEntries[size_t(op)].padId : settings::Id::Count;
    }

    constexpr settings::Id PadSecondaryIdFor(Operation op)
    {
        return size_t(op) < kOperations ? kEntries[size_t(op)].padId2 : settings::Id::Count;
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
        case Operation::MenuTabPrev:   return PadInput::LeftTrigger;
        case Operation::MenuTabNext:   return PadInput::RightTrigger;
        case Operation::MenuPrevTab:   return PadInput::LB;
        case Operation::MenuNextTab:   return PadInput::RB;
        case Operation::MenuActionX:   return PadInput::X;
        case Operation::MenuOptionY:   return PadInput::Y;
        case Operation::MenuTrax:      return PadInput::LeftStickClick;
        case Operation::MenuExtraRS:   return PadInput::RightStickClick;
        case Operation::CarCamUp:      return PadInput::RightStickUp;
        case Operation::CarCamDown:    return PadInput::RightStickDown;
        case Operation::CarCamLeft:    return PadInput::RightStickLeft;
        case Operation::CarCamRight:   return PadInput::RightStickRight;
        case Operation::ShowcaseZoomIn:  return PadInput::RightTrigger;
        case Operation::ShowcaseZoomOut: return PadInput::LeftTrigger;
        case Operation::MapCursorUp:     return PadInput::RightStickUp;
        case Operation::MapCursorDown:   return PadInput::RightStickDown;
        case Operation::MapCursorLeft:   return PadInput::RightStickLeft;
        case Operation::MapCursorRight:  return PadInput::RightStickRight;
        case Operation::MapPrevTab:      return PadInput::DpadLeft;
        case Operation::MapNextTab:      return PadInput::DpadRight;
        case Operation::MapZoomIn:       return PadInput::RightTrigger;
        case Operation::MapZoomOut:      return PadInput::LeftTrigger;
        case Operation::MapGps:          return PadInput::A;
        case Operation::MapIcons:        return PadInput::X;
        case Operation::MapBack:         return PadInput::B;
        case Operation::Count:         break;
        }
        return PadInput::A;
    }

    // Continuous driving motion operations (gas, brake, steering) kept out of
    // transition latching so held keys work immediately when resuming from menus.
    constexpr bool IsDrivingMotion(Operation op)
    {
        return op == Operation::Accelerate || op == Operation::Brake ||
               op == Operation::SteerLeft  || op == Operation::SteerRight;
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
        return PadInput::Count;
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

    // #27 controller::Action for an Operation, or Action::Count for non-#27 rows
    // (Steer Left/Right, Pause, Next Song, Skip Cutscene, Menus, Camera, Showcase, World Map).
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

    // Applies non-#27 controller-editable primary overrides (`SteerLeft/Right`,
    // `Pause`, `NextSong`, `SkipCutscene`, `Menus & Shops`, `Car Camera`) onto `raw`
    // for operations matching `pred`. Leaves all #27 actions and keyboard-only ops alone.
    template <typename Pred>
    constexpr hid::BasePad ApplyPadPrimaryOverridesWhere(const hid::BasePad& raw, int controlType,
        std::span<const PadInput> primaryOverrides,
        bool customLayoutMap,
        const game::controller::Layout& hudLayout,
        Pred&& pred)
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
            if (!pred(e.op, e.context) || !HasPadControl(e.op) || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const PadInput custom = overrideOf(e.op);
            const PadInput nativeIn = targetOf(e);
            if (custom == PadInput::Count || custom == nativeIn)
                continue;
            if (customLayoutMap && e.context == Context::Hud)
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
            if (!pred(e.op, e.context) || !HasPadControl(e.op) || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const PadInput custom = overrideOf(e.op);
            const PadInput nativeIn = targetOf(e);
            if (custom == PadInput::Count || custom == nativeIn)
                continue;
            WritePadControl(out, nativeIn, ReadPadControl(raw, custom));
        }
        return out;
    }

    constexpr hid::BasePad ApplyPadPrimaryOverrides(const hid::BasePad& raw, int controlType, Context context,
        std::span<const PadInput> primaryOverrides,
        bool customLayoutMap = false,
        const game::controller::Layout& hudLayout = game::controller::DefaultLayout())
    {
        return ApplyPadPrimaryOverridesWhere(raw, controlType, primaryOverrides, customLayoutMap, hudLayout,
            [context](Operation, Context c) { return c == context; });
    }

    constexpr hid::BasePad ApplyPadPrimaryOverridesForMenu(const hid::BasePad& raw, int controlType, MenuScreen screen,
        std::span<const PadInput> primaryOverrides,
        bool customLayoutMap = false,
        const game::controller::Layout& hudLayout = game::controller::DefaultLayout())
    {
        return ApplyPadPrimaryOverridesWhere(raw, controlType, primaryOverrides, customLayoutMap, hudLayout,
            [screen](Operation op, Context) { return ActiveInMenuScreen(op, screen); });
    }

    inline std::array<PadInput, kOperations> EffectivePadPrimaries()
    {
        std::array<PadInput, kOperations> out{};
        out.fill(PadInput::Count);
        for (const Entry& e : kEntries)
        {
            if (!HasPadControl(e.op) || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const int v = settings::GetInt(e.padId);
            if (v >= 0 && size_t(v) < km::kControls)
                out[size_t(e.op)] = PadInput(v);
        }
        return out;
    }

    template <typename Pred>
    inline bool HasPadPrimaryMatching(bool useStored, Pred&& pred)
    {
        for (const Entry& e : kEntries)
        {
            if (!pred(e.op, e.context) || !HasPadControl(e.op) || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const int v = useStored ? int(settings::GetStoredValue(e.padId)) : settings::GetInt(e.padId);
            if (v >= 0 && size_t(v) < km::kControls)
                return true;
        }
        return false;
    }

    inline bool HasPadPrimaryOverrides(Context context)
    {
        return HasPadPrimaryMatching(false, [context](Operation, Context c) { return c == context; });
    }

    inline bool HasPadPrimaryOverridesForMenu(MenuScreen screen)
    {
        return HasPadPrimaryMatching(false, [screen](Operation op, Context) { return ActiveInMenuScreen(op, screen); });
    }

    template <typename Pred>
    inline bool HasPadSecondaryMatching(bool useStored, Pred&& pred)
    {
        for (const Entry& e : kEntries)
        {
            if (!pred(e.op, e.context) || !HasPadControl(e.op) || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const int v = useStored ? int(settings::GetStoredValue(e.padId2)) : settings::GetInt(e.padId2);
            if (v >= 0 && size_t(v) < km::kControls)
                return true;
        }
        return false;
    }

    inline bool HasExtraDrivingPrimary()
    {
        return HasPadPrimaryMatching(true, [](Operation, Context c) {
            return c == Context::Driving || c == Context::Hud;
        });
    }

    inline bool HasExtraDrivingSecondary()
    {
        return HasPadSecondaryMatching(true, [](Operation, Context c) {
            return c == Context::Driving || c == Context::Hud;
        });
    }

    inline bool HasMenuPadCustom()
    {
        return HasPadPrimaryMatching(true, [](Operation, Context c) { return c == Context::Menu; })
            || HasPadSecondaryMatching(true, [](Operation, Context c) { return c == Context::Menu; });
    }

    inline bool HasCameraPadCustom()
    {
        return HasPadPrimaryMatching(true, [](Operation, Context c) { return c == Context::Camera || c == Context::Showcase; })
            || HasPadSecondaryMatching(true, [](Operation, Context c) { return c == Context::Camera || c == Context::Showcase; });
    }

    inline bool HasWorldMapPadCustom()
    {
        return HasPadPrimaryMatching(true, [](Operation, Context c) { return c == Context::WorldMap; })
            || HasPadSecondaryMatching(true, [](Operation, Context c) { return c == Context::WorldMap; });
    }

    inline hid::BasePad RemapPadBase(const hid::BasePad& raw, int controlType, Context context,
        bool customLayoutMap = false,
        const game::controller::Layout& hudLayout = game::controller::DefaultLayout())
    {
        const auto overrides = EffectivePadPrimaries();
        return ApplyPadPrimaryOverrides(raw, controlType, context, overrides, customLayoutMap, hudLayout);
    }

    inline hid::BasePad RemapPadBaseForMenu(const hid::BasePad& raw, int controlType, MenuScreen screen,
        bool customLayoutMap = false,
        const game::controller::Layout& hudLayout = game::controller::DefaultLayout())
    {
        const auto overrides = EffectivePadPrimaries();
        return ApplyPadPrimaryOverridesForMenu(raw, controlType, screen, overrides, customLayoutMap, hudLayout);
    }

    // Resolves optional secondary Xbox 360 bindings on non-#27 controller-editable
    // operations (`Steer`, `Pause`, `Next Song`, `Skip Cutscene`, `Menus`, `Car Camera`).
    // (#27 actions and their secondaries live directly in controller_remap.cpp's attrib hook.)
    template <typename Pred>
    inline km::Resolved ResolvePadSecondariesWhere(const hid::BasePad& base, int controlType, Pred&& pred)
    {
        const int t = NormalizeControlType(controlType);
        km::Resolved r;
        for (const Entry& e : kEntries)
        {
            if (!pred(e.op, e.context) || !HasPadControl(e.op) || ControllerActionFor(e.op) != game::controller::Action::Count)
                continue;
            const int v = settings::GetInt(e.padId2);
            if (v >= 0 && size_t(v) < km::kControls && IsPadControlDown(base, PadInput(v)))
                km::Apply(r, PadInputFor(e.op, t));
        }
        for (float& v : r.axis)
            v = std::clamp(v, -1.0f, 1.0f);
        return r;
    }

    inline km::Resolved ResolvePadSecondaries(const hid::BasePad& base, int controlType, Context context)
    {
        return ResolvePadSecondariesWhere(base, controlType, [context](Operation, Context c) { return c == context; });
    }

    inline km::Resolved ResolvePadSecondariesForMenu(const hid::BasePad& base, int controlType, MenuScreen screen)
    {
        return ResolvePadSecondariesWhere(base, controlType, [screen](Operation op, Context) { return ActiveInMenuScreen(op, screen); });
    }

    constexpr Context ContextOfKeyId(settings::Id id)
    {
        return EntryOf(id).context;
    }

    constexpr PadInput PadInputForKeyId(settings::Id id, int controlType)
    {
        return PadInputFor(EntryOf(id).op, controlType);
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
        return XboxLabelFor(EntryOf(id).op, controlType);
    }

    template <typename Pred>
    constexpr km::Resolved ResolveWhere(int controlType, const bool (&pressed)[kOperations], Pred&& pred)
    {
        const int t = NormalizeControlType(controlType);
        km::Resolved r;
        for (size_t i = 0; i < kOperations; i++)
        {
            if (!pressed[i] || !pred(kEntries[i].op, kEntries[i].context))
                continue;
            km::Apply(r, PadInputFor(kEntries[i].op, t));
        }
        for (float& v : r.axis)
            v = std::clamp(v, -1.0f, 1.0f);
        return r;
    }

    constexpr km::Resolved Resolve(int controlType, Context context, const bool (&pressed)[kOperations])
    {
        return ResolveWhere(controlType, pressed, [context](Operation, Context c) { return c == context; });
    }

    constexpr km::Resolved ResolveMenu(int controlType, MenuScreen screen, const bool (&pressed)[kOperations])
    {
        return ResolveWhere(controlType, pressed, [screen](Operation op, Context) { return ActiveInMenuScreen(op, screen); });
    }

    template <typename Pred>
    inline km::Resolved ResolveKeysWhere(const hid::KeyMask& held, const hid::KeyMask& motionHeld, int controlType,
        bool allowDrivingMotion, Pred&& pred)
    {
        const int t = NormalizeControlType(controlType);
        km::Resolved r;
        if (held.Any() || (allowDrivingMotion && motionHeld.Any()))
        {
            for (size_t i = 0; i < kOperations; i++)
            {
                if (!pred(kEntries[i].op, kEntries[i].context))
                    continue;
                const hid::KeyMask& mask = (allowDrivingMotion && IsDrivingMotion(kEntries[i].op))
                    ? motionHeld : held;
                if (!mask.Any())
                    continue;
                const int k1 = settings::GetInt(kEntries[i].id);
                const int k2 = settings::GetInt(kEntries[i].id2);
                if ((k1 > 0 && mask.Down(uint16_t(k1))) || (k2 > 0 && mask.Down(uint16_t(k2))))
                    km::Apply(r, PadInputFor(kEntries[i].op, t));
            }
            for (float& v : r.axis)
                v = std::clamp(v, -1.0f, 1.0f);
        }
        return r;
    }

    // Checks held keyboard scancodes against each Key setting and resolves
    // `context` for `controlType`. `motionHeld` (raw unlatched keys) drives
    // continuous gas/brake/steering so holding them across menu resume applies
    // immediately while `held` keeps other operations transition-latched.
    inline km::Resolved ResolveKeys(const hid::KeyMask& held, const hid::KeyMask& motionHeld, int controlType, Context context)
    {
        return ResolveKeysWhere(held, motionHeld, controlType, context == Context::Driving,
            [context](Operation, Context c) { return c == context; });
    }

    inline km::Resolved ResolveKeys(const hid::KeyMask& held, int controlType, Context context)
    {
        return ResolveKeys(held, held, controlType, context);
    }

    inline km::Resolved ResolveKeysForMenu(const hid::KeyMask& held, int controlType, MenuScreen screen)
    {
        return ResolveKeysWhere(held, held, controlType, false,
            [screen](Operation op, Context) { return ActiveInMenuScreen(op, screen); });
    }
}
