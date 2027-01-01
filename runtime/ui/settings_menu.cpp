// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The settings menu, built from settings::Options(): one page per category,
// one row per option, in settings::MenuOrder()'s order. Made for a
// controller first: the D-pad picks a row, left/right changes it, A
// toggles, LB/RB turn pages, B closes. The mouse works too (a click
// selects a row, its arrows change it, the tabs turn pages), and touch as
// the mouse (on iOS a drag scrolls the rows: ui.cpp).
// Advanced also has Save Bug Report (report/bug_report.cpp), Check for
// Updates (update_dialog.cpp) with Check for Updates at Startup under it
// (neither on Android's beta: update/check.h CheckOffered), the build's
// identity (version and commit) and the legal notice. The footer's last
// button is Quit Game, which asks first (quit_game.h; not on iPhone or
// iPad); while a check (at startup or pressed) has found a newer version,
// its first is "Update to v0.2.5", on every page, which opens the update
// dialog with it.
#include <stdafx.h>
#include "ui.h"
#include "controls_legend.h"
#include "quit_game.h"

#include <apu/audio.h>       // the 7.1 Speakers row's note: the output's channels
#include <game/achievements.h>  // the achievement list, manual import and reset
#include <game/controller_keys.h>    // NFSMW operation key & screen-aware mapping
#include <game/controller_layout.h>  // Settings > Controls > Controller (#27)
#include <game/controller_remap.h>   // detected Xbox 360 Control Type (1-10)
#include <game/language.h>   // the Language row's note: what the installed files give
#include <gpu/renderer.h>    // Internal Resolution's labels: what each entry renders now
#include <hid/input.h>       // PlayerOneGamepad() for Controller remapping
#include <hid/key_map.h>     // Xbox 360 badge primitives
#include <hid/wheel.h>       // the Wheel page: the device, its pedals and what they read
#include <mods/mods.h>       // mod rows on the Mods page: downloaded or not
#include <region/region.h>   // the ESRB row: USA only
#include <report/report.h>
#include <update/apply.h>
#include <update/updater.h>  // the footer's "Update to v0.2.5"; CheckOffered: whether the rows are there
#include <user/key_names.h>  // a key's name in the file, when SDL has none
#include <user/settings.h>
#include <video/frame_rate.h>
#include <video/picture_fit.h>
#include <video/presenter.h>

#include <imgui.h>
#include <imgui_internal.h>  // ClosePopupToLevel, SetFocusID: dialogs and hover focus
#include <SDL3/SDL_gamepad.h>   // Controller rows read player 1's controller
#include <SDL3/SDL_keyboard.h>  // a key row's label on this layout

#include <bit>
#include <initializer_list>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

namespace ui
{
    namespace
    {
        using settings::Category;
        using settings::Id;
        namespace pad = game::controller;

        Category s_category = Category::Display;
        bool s_tabPending = false;   // s_category was changed by LB/RB; the tab bar catches up next frame
        bool s_focusFirstRow = true; // put the cursor on the page's first row when the window opens or the page turns
        bool s_controlsTopFocused = false;  // Controls row 0 had focus last frame (scrolls header back into view on Up)
        Id s_described = Id::Count;  // the row the help line describes
        bool s_describedBugReport = false;  // ...or Save Bug Report's
        bool s_describedTestVibration = false;  // Settings > Input > Test Vibration
        bool s_describedUpdate = false;     // ...or Check for Updates'
        bool s_describedGoBack = false;     // ...or Go Back's
        bool s_opened = true;        // just opened: take focus
        // The Controls page: each row has up to 4 cells:
        //   0 = Controller Primary   (all operations)
        //   1 = Controller Secondary (all operations)
        //   2 = Keyboard Primary
        //   3 = Keyboard Secondary
        Id s_waiting = Id::Count;    // the Key option a row waits for; Count: no wait
        SDL_Scancode s_refused = SDL_SCANCODE_UNKNOWN;      // a press the wait wouldn't take; the help line says so
        SDL_Scancode s_takenKey = SDL_SCANCODE_UNKNOWN;     // the key a wait took or refused, until its release
        SDL_Scancode s_pendingShift = SDL_SCANCODE_UNKNOWN; // Shift held while waiting: binds on release unless paired (e.g. Shift+Esc)
        SDL_Scancode s_takenShift = SDL_SCANCODE_UNKNOWN;   // Shift consumed in a combo/cancel, until its release
        int s_slotRow = -1;          // the UI row whose chosen cell s_slot is
        int s_slot = 2;              // 0: Ctrl Primary, 1: Ctrl Secondary, 2: Kb Primary, 3: Kb Secondary
        constexpr const char* kPressAKey = "Press a key";
        constexpr const char* kNoKey = "none";
        game::keys::Operation s_padWaitingOp = game::keys::Operation::Count;
        bool s_padWaitingSecondary = false;
        uint32_t s_padHeld = 0;      // PadInputsHeld's bits when wait began
        uint32_t s_padTaken = 0;     // the input a wait took, owned from ImGui until released
        game::keys::Operation s_describedOp = game::keys::Operation::Count;
        bool s_describedSlotIsPad = false;
        bool s_describedPadSec = false;
        enum class AchRow { None, Show, Sync, Reset };
        AchRow s_achHelp = AchRow::None;
        AchRow s_achArmed = AchRow::None;
        uint64_t s_achUntil = 0;
        achievements::CareerPreview s_preview;
        int s_resetCount = 0;
        // The Wheel page's Calibrate row (CalibrateRow; hid/wheel.h runs it).
        bool s_describedCal = false;       // the help line describes that row

        void EndWait()
        {
            s_waiting = Id::Count;
            s_refused = SDL_SCANCODE_UNKNOWN;
            s_pendingShift = SDL_SCANCODE_UNKNOWN;
        }

        void EndPadWait()
        {
            s_padWaitingOp = game::keys::Operation::Count;
            s_padWaitingSecondary = false;
        }

        bool WaitingForPad()
        {
            return s_padWaitingOp != game::keys::Operation::Count;
        }

        uint32_t PadInputsHeld(bool allowLeftStick)
        {
            SDL_Gamepad* g = hid::PlayerOneGamepad();
            if (!g)
                return 0;
            using K = hid::keymap::Control;
            uint32_t held = 0;
            auto set = [&](K k, bool on) { if (on) held |= 1u << uint32_t(k); };
            set(K::A, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH));
            set(K::B, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST));
            set(K::X, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_WEST));
            set(K::Y, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_NORTH));
            set(K::LB, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
            set(K::RB, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER));
            const auto axis = [&](SDL_GamepadAxis a) { return float(SDL_GetGamepadAxis(g, a)) / 32767.0f; };
            set(K::LeftTrigger, axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 0.5f);
            set(K::RightTrigger, axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.5f);
            set(K::LeftStickClick, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_LEFT_STICK));
            set(K::RightStickClick, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_RIGHT_STICK));
            const float ry = axis(SDL_GAMEPAD_AXIS_RIGHTY), rx = axis(SDL_GAMEPAD_AXIS_RIGHTX);
            set(K::RightStickUp, ry < -0.6f);
            set(K::RightStickDown, ry > 0.6f);
            set(K::RightStickLeft, rx < -0.6f);
            set(K::RightStickRight, rx > 0.6f);
            if (allowLeftStick)
            {
                const float ly = axis(SDL_GAMEPAD_AXIS_LEFTY), lx = axis(SDL_GAMEPAD_AXIS_LEFTX);
                set(K::LeftStickUp, ly < -0.6f);
                set(K::LeftStickDown, ly > 0.6f);
                set(K::LeftStickLeft, lx < -0.6f);
                set(K::LeftStickRight, lx > 0.6f);
            }
            set(K::DpadUp, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP));
            set(K::DpadDown, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN));
            set(K::DpadLeft, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT));
            set(K::DpadRight, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT));
            set(K::Back, SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK));
            return held;
        }

        bool PadStartHeld()
        {
            SDL_Gamepad* g = hid::PlayerOneGamepad();
            return g && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_START);
        }

        void LogChange(const settings::Option& o, double from, settings::SetResult result);

        void SetPadLayout(const pad::Layout& next)
        {
            const pad::Layout now = pad::StoredLayout();
            for (size_t i = 0; i < pad::kActions; i++)
                if (next[i] != now[i] || settings::GetStoredValue(pad::kActionTable[i].id) != double(int32_t(next[i])))
                {
                    const settings::Option& o = settings::Info(pad::kActionTable[i].id);
                    LogChange(o, settings::GetStoredValue(o.id), settings::Set(o.id, double(int32_t(next[i]))));
                }
        }

        void CommitPadLayout(const pad::Layout& next, int activeType, const pad::SecondaryLayout& sec)
        {
            const pad::Layout normalized = (next == game::keys::SeedPadLayoutFromControlType(activeType) && pad::IsSecondaryDefault(sec))
                ? pad::DefaultLayout()
                : next;
            SetPadLayout(normalized);
        }

        hid::keymap::Control StoredOpPadPrimaryCtrl(game::keys::Operation op)
        {
            if (game::keys::ControllerActionFor(op) != pad::Action::Count)
                return hid::keymap::Control::Count;
            const settings::Id pid = game::keys::PadPrimaryIdFor(op);
            if (pid == Id::Count)
                return hid::keymap::Control::Count;
            const int v = int(settings::GetStoredValue(pid));
            return (v >= 0 && size_t(v) < hid::keymap::kControls) ? hid::keymap::Control(v) : hid::keymap::Control::Count;
        }

        void SetOpPadPrimaryCtrl(game::keys::Operation op, hid::keymap::Control ctrl)
        {
            if (game::keys::ControllerActionFor(op) != pad::Action::Count)
                return;
            const settings::Id pid = game::keys::PadPrimaryIdFor(op);
            if (pid == Id::Count)
                return;
            const settings::Option& o = settings::Info(pid);
            LogChange(o, settings::GetStoredValue(o.id), settings::Set(o.id, double(int32_t(ctrl))));
        }

        hid::keymap::Control StoredOpPadSecondaryCtrl(game::keys::Operation op)
        {
            const settings::Id sid = game::keys::PadSecondaryIdFor(op);
            if (sid == Id::Count)
                return hid::keymap::Control::Count;
            const int v = int(settings::GetStoredValue(sid));
            if (game::keys::ControllerActionFor(op) != pad::Action::Count)
                return (v >= 0 && size_t(v) < pad::kInputs)
                    ? game::keys::PadInputFromControllerInput(pad::Input(v))
                    : hid::keymap::Control::Count;
            return (v >= 0 && size_t(v) < hid::keymap::kControls)
                ? hid::keymap::Control(v)
                : hid::keymap::Control::Count;
        }

        void SetOpPadSecondaryCtrl(game::keys::Operation op, hid::keymap::Control ctrl)
        {
            const settings::Id sid = game::keys::PadSecondaryIdFor(op);
            if (sid == Id::Count)
                return;
            const settings::Option& o = settings::Info(sid);
            if (game::keys::ControllerActionFor(op) != pad::Action::Count)
            {
                const pad::Input in = ctrl == hid::keymap::Control::Count
                    ? pad::Input::Count
                    : game::keys::ControllerInputFromPadInput(ctrl);
                LogChange(o, settings::GetStoredValue(o.id), settings::Set(o.id, double(int32_t(in))));
                return;
            }
            LogChange(o, settings::GetStoredValue(o.id), settings::Set(o.id, double(int32_t(ctrl))));
        }

        hid::keymap::Control Non27NativeDefault(game::keys::Operation op, int activeType, bool customLayoutMap)
        {
            const int opType = (customLayoutMap && (op == game::keys::Operation::SteerLeft || op == game::keys::Operation::SteerRight))
                ? 1 : activeType;
            return game::keys::PadInputFor(op, opType);
        }

        hid::keymap::Control EffectiveOpPadPrimaryCtrl(game::keys::Operation op,
            const pad::Layout& padLayout, bool customLayoutMap, int activeType)
        {
            const pad::Action padAct = game::keys::ControllerActionFor(op);
            if (padAct != pad::Action::Count && customLayoutMap)
                return game::keys::PadInputFromControllerInput(padLayout[size_t(padAct)]);
            if (padAct == pad::Action::Count && game::keys::HasPadControl(op))
                if (const hid::keymap::Control custom = StoredOpPadPrimaryCtrl(op); custom != hid::keymap::Control::Count)
                    return custom;
            return Non27NativeDefault(op, activeType, customLayoutMap);
        }

        bool SameNon27Group(game::keys::Operation a, game::keys::Operation b)
        {
            using Op = game::keys::Operation;
            if (!game::keys::HasPadControl(a) || !game::keys::HasPadControl(b))
                return false;
            if (game::keys::ControllerActionFor(a) != pad::Action::Count ||
                game::keys::ControllerActionFor(b) != pad::Action::Count)
                return false;
            const auto ctxA = game::keys::kEntries[size_t(a)].context;
            const auto ctxB = game::keys::kEntries[size_t(b)].context;
            if (ctxA == game::keys::Context::Menu || ctxB == game::keys::Context::Menu)
                return ctxA == game::keys::Context::Menu && ctxB == game::keys::Context::Menu;
            const bool garageA = (ctxA == game::keys::Context::Camera || ctxA == game::keys::Context::Showcase);
            const bool garageB = (ctxB == game::keys::Context::Camera || ctxB == game::keys::Context::Showcase);
            if (garageA || garageB)
                return garageA && garageB;
            if (ctxA == game::keys::Context::WorldMap || ctxB == game::keys::Context::WorldMap)
                return ctxA == game::keys::Context::WorldMap && ctxB == game::keys::Context::WorldMap;
            const bool steerA = (a == Op::SteerLeft || a == Op::SteerRight);
            const bool steerB = (b == Op::SteerLeft || b == Op::SteerRight);
            return steerA == steerB;
        }

        void AssignNon27Primary(game::keys::Operation op, hid::keymap::Control ctrl,
            const pad::Layout& padLayout, bool customLayoutMap, int activeType)
        {
            const hid::keymap::Control defSelf = Non27NativeDefault(op, activeType, customLayoutMap);
            const hid::keymap::Control oldEff = EffectiveOpPadPrimaryCtrl(op, padLayout, customLayoutMap, activeType);
            if (ctrl == oldEff)
                return;
            for (const auto& sibling : game::keys::kEntries)
            {
                if (sibling.op == op || !SameNon27Group(op, sibling.op))
                    continue;
                if (EffectiveOpPadPrimaryCtrl(sibling.op, padLayout, customLayoutMap, activeType) == ctrl)
                {
                    const hid::keymap::Control defSib = Non27NativeDefault(sibling.op, activeType, customLayoutMap);
                    SetOpPadPrimaryCtrl(sibling.op, oldEff == defSib ? hid::keymap::Control::Count : oldEff);
                    break;
                }
            }
            SetOpPadPrimaryCtrl(op, ctrl == defSelf ? hid::keymap::Control::Count : ctrl);
            if (StoredOpPadSecondaryCtrl(op) == ctrl)
                SetOpPadSecondaryCtrl(op, hid::keymap::Control::Count);
        }

        bool IsShiftScancode(SDL_Scancode sc)
        {
            return sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT;
        }

        constexpr int kCategories = int(Category::Count);

#if SB_QUIT_GAME
        constexpr const char* kQuitPopup = "quit";
        quit::Prompt s_quit;
#endif

        bool Pressed(ImGuiKey key)
        {
            return ImGui::IsKeyPressed(key, true);
        }

        int PageDelta()
        {
            if (s_waiting != Id::Count || WaitingForPad() || s_padTaken)
                return 0;
            int delta = 0;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false))
                delta--;
            if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false))
                delta++;
            return delta;
        }

        // iPhone and iPad: the Controls page only while a keyboard or a
        // controller is connected (nothing to bind without one). The Wheel page, on every
        // device, only while a wheel is plugged in: nothing on it means
        // anything otherwise. Switching the wheel off doesn't take the page
        // away with it (hid/wheel.h's Found against Playing), or the row
        // that switched it off couldn't switch it back on.
        bool PageShown(Category c)
        {
            if (c == Category::Wheel)
                return hid::wheel::Found();
            if (c == Category::Game)  // Language isn't shown on iPhone and iPad; Black Edition is, everywhere
                return !settings::Info(Id::GameLanguage).hidden || !settings::Info(Id::BlackEdition).hidden;
            if (c == Category::Mods)
                return mods::Available();
            if (c == Category::Achievements)  // none without the game's SPA
                return !achievements::Data().achievements.empty();
#if defined(__APPLE__) && TARGET_OS_IOS
            if (c == Category::Controls)
                return SDL_HasKeyboard() || hid::PlayerOneGamepad();
#endif
            return true;
        }

        // A key's name for a cell: on this keyboard's layout ("Z" on a
        // French Mac for the position the file calls "w"), else SDL's name
        // of the position (the platform's: "Left Option" on a Mac), else the
        // file's. "none" for no key. Main thread.
        std::string KeyLabel(double stored)
        {
            if (stored == double(settings::keynames::kNone))
                return kNoKey;
            if (!(stored >= 1 && stored < double(SDL_SCANCODE_COUNT)))
                return "?";
            SDL_Scancode sc = SDL_Scancode(int(stored));
            const char* name = SDL_GetKeyName(SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false));
            if (!name || !name[0])
                name = SDL_GetScancodeName(sc);
            if (!name || !name[0])
                name = settings::keynames::Token(uint16_t(stored));
            return name && name[0] ? name : "?";
        }

        // A key the wait refused, for the help line.
        std::string RefusedName(SDL_Scancode sc)
        {
            std::string name = KeyLabel(double(sc));
            return name == "?" || name == kNoKey ? "That key" : name;
        }

        // The other operations in the same active screen scope that share any of
        // this row's keys, in page order, each once; "" when none.
        std::string SharedWith(settings::Id id1, settings::Id id2, game::keys::Operation op)
        {
            const double mine[2] = { settings::GetStoredValue(id1), settings::GetStoredValue(id2) };
            std::string text;
            for (const auto& other : game::keys::kEntries)
            {
                if (other.id == id1 || !game::keys::OperationsConflict(op, other.op))
                    continue;
                const double theirs[2] = { settings::GetStoredValue(other.id), settings::GetStoredValue(other.id2) };
                bool shared = false;
                for (double m : mine)
                    for (double th : theirs)
                        shared |= m != double(settings::keynames::kNone) && m == th;
                if (shared)
                    text += (text.empty() ? "" : ", ") + std::string(settings::Info(other.id).label);
            }
            return text;
        }

        const char* PadBadgeLabel(pad::Input in)
        {
            if (size_t(in) >= pad::kInputs)
                return kNoKey;
            return hid::keymap::Info(game::keys::PadInputFromControllerInput(in)).label;
        }

        const char* PadCtrlLabel(hid::keymap::Control c)
        {
            if (size_t(c) >= hid::keymap::kControls)
                return kNoKey;
            return hid::keymap::Info(c).label;
        }

        std::string PadSharedWith(hid::keymap::Control targetCtrl, game::keys::Operation selfOp, bool selfSecondary,
            const pad::Layout& padLayout, bool customLayoutMap, int activeType)
        {
            if (size_t(targetCtrl) >= hid::keymap::kControls)
                return {};
            std::string text;
            auto addLabel = [&](const char* name) {
                text += (text.empty() ? "" : ", ") + std::string(name);
            };
            for (const auto& other : game::keys::kEntries)
            {
                if (other.op != selfOp && !game::keys::OperationsConflict(selfOp, other.op))
                    continue;
                const bool samePrim = other.op == selfOp && !selfSecondary;
                if (!samePrim)
                {
                    const hid::keymap::Control primCtrl = EffectiveOpPadPrimaryCtrl(other.op, padLayout, customLayoutMap, activeType);
                    if (primCtrl == targetCtrl)
                        addLabel(settings::Info(other.id).label);
                }
                const bool sameSec = other.op == selfOp && selfSecondary;
                if (!sameSec)
                {
                    const hid::keymap::Control secCtrl = other.op == game::keys::Operation::LookBack
                        ? (customLayoutMap
                            ? game::keys::PadInputFromControllerInput(padLayout[size_t(pad::Action::LookBack2)])
                            : ((activeType == 1 || activeType == 6) ? hid::keymap::Control::LB : hid::keymap::Control::Count))
                        : StoredOpPadSecondaryCtrl(other.op);
                    if (secCtrl == targetCtrl)
                        addLabel((std::string(settings::Info(other.id).label) + " (2nd)").c_str());
                }
            }
            return text;
        }

        std::string FormatOpBindings(game::keys::Operation op, int activeType)
        {
            const auto& entry = game::keys::kEntries[size_t(op)];
            const pad::Layout padLayout = pad::StoredLayout();
            const bool customLayoutMap = !pad::IsDefault(padLayout) || !pad::IsSecondaryDefault(pad::StoredSecondaryLayout());
            std::string pad = PadCtrlLabel(EffectiveOpPadPrimaryCtrl(op, padLayout, customLayoutMap, activeType));
            if (const hid::keymap::Control sec = StoredOpPadSecondaryCtrl(op); sec != hid::keymap::Control::Count)
                pad += "/" + std::string(PadCtrlLabel(sec));
            const std::string k1 = KeyLabel(settings::GetStoredValue(entry.id));
            const std::string k2 = KeyLabel(settings::GetStoredValue(entry.id2));
            std::string key;
            if (k1 != kNoKey && k2 != kNoKey)
                key = k1 + "/" + k2;
            else if (k1 != kNoKey)
                key = k1;
            else if (k2 != kNoKey)
                key = k2;
            return key.empty() ? pad : (key + " (" + pad + ")");
        }

        // A key cell is as wide as the widest name among the operation keys,
        // "Press a key" or "none"; a row has two and a gap.
        float KeyCellWidth()
        {
            float width = std::max(ImGui::CalcTextSize(kPressAKey).x, ImGui::CalcTextSize(kNoKey).x);
            for (const auto& o : settings::Options())
                if (o.type == settings::Type::Key)
                    width = std::max(width, ImGui::CalcTextSize(KeyLabel(settings::GetStoredValue(o.id)).c_str()).x);
            return width;
        }

        float KeyCellGap()
        {
            return kSpaceS * Scale();
        }

        float PadCellWidth()
        {
            const float s = Scale();
            float w = std::max({
                ImGui::CalcTextSize("Primary").x,
                ImGui::CalcTextSize("Secondary").x,
                ImGui::CalcTextSize("Press btn").x,
                ImGui::CalcTextSize(kNoKey).x,
            });
            for (const auto& in : hid::keymap::kControlTable)
                w = std::max(w, ImGui::CalcTextSize(in.label).x);
            return w + 10.0f * s;
        }

        float PadColumnWidth(float padCellWidth)
        {
            return 2.0f * padCellWidth + KeyCellGap();
        }

        bool IsPadOption(Id id)
        {
            return id >= Id::PadGas && id <= Id::PadMapBack;
        }

        ImU32 XboxBadgeColor(hid::keymap::Control in)
        {
            using hid::keymap::Control;
            switch (in)
            {
            case Control::A:  return IM_COL32(0x5C, 0xC8, 0x6E, 0xFF);
            case Control::B:  return IM_COL32(0xF0, 0x5A, 0x4F, 0xFF);
            case Control::X:  return IM_COL32(0x5B, 0xA8, 0xF5, 0xFF);
            case Control::Y:  return IM_COL32(0xE8, 0xB8, 0x4B, 0xFF);
            case Control::LeftTrigger:
            case Control::RightTrigger:
            case Control::LB:
            case Control::RB: return IM_COL32(0xD2, 0xD8, 0xE2, 0xFF);
            default:          return IM_COL32(0xB4, 0xBA, 0xC4, 0xFF);
            }
        }

        // A value as the menu shows it: Internal Resolution's entries name the
        // size they render, Shadow Resolution's Auto names the map size, and
        // Shadow Edges' Auto names its look.
        std::string ValueText(const settings::Option& o, double value)
        {
            std::string text = settings::FormatValue(o.id, value);
            if (text == "?")
                return text;
            if (o.id == Id::ShadowEdges && int32_t(value) == int32_t(settings::ShadowEdgesMode::Auto))
                return std::format("{} ({})", text, gpu::renderer::SmoothShadowEdges(int32_t(value)) ? "Smooth" : "Classic");
            if (o.id == Id::InternalResolution || (o.id == Id::ShadowResolution && int32_t(value) == settings::kShadowResolutionAuto))
            {
                uint32_t regionW = 0, regionH = 0;
                video::FrameRegion(regionW, regionH);
                if (!regionW || !regionH)
                    return text;
                if (o.id == Id::InternalResolution)
                    return video::ResolutionLabel(text, gpu::renderer::InternalResolutionScale(int32_t(value), regionW, regionH));
                const gpu::RenderScale shadow = gpu::renderer::ShadowResolutionScale(int32_t(value), regionW, regionH);
                return std::format("{} ({}x{})", text, shadow.x.Size(1600), shadow.y.Size(1600));
            }
            return text;
        }

        // Widest value this option can show, for the value column.
        float ValueWidth(const settings::Option& o)
        {
            float width = 0.0f;
            auto measure = [&](double v) { width = std::max(width, ImGui::CalcTextSize(ValueText(o, v).c_str()).x); };
            switch (o.type)
            {
            case settings::Type::Bool:
                measure(0);
                measure(1);
                break;
            case settings::Type::Enum:
                for (const auto& e : o.entries)
                    measure(e.value);
                break;
            case settings::Type::Key:
                width = 2 * KeyCellWidth() + KeyCellGap();
                break;
            default:
                measure(o.min);
                measure(o.max);
                measure(settings::GetStoredValue(o.id));
                break;
            }
            return width;
        }

        // Every change the menu makes goes to the log (a player's report
        // then says what they changed and when, and tests read it).
        void LogChange(const settings::Option& o, double from, settings::SetResult result)
        {
            const char* how = "";
            switch (result)
            {
            case settings::SetResult::Applied: how = "applied now"; break;
            case settings::SetResult::Deferred: how = "at the next launch"; break;
            case settings::SetResult::Overridden: how = "saved; the environment keeps this run's value"; break;
            case settings::SetResult::Unchanged: return;
            case settings::SetResult::Invalid: how = "invalid"; break;
            }
            fprintf(stderr, "[settings] menu: %s.%s %s -> %s (%s)\n", o.table, o.key, settings::FormatValue(o.id, from).c_str(),
                settings::FormatValue(o.id, settings::GetStoredValue(o.id)).c_str(), how);
        }

        void Change(const settings::Option& o, double stored, int delta, bool wrap)
        {
            double next = settings::StepValue(o.id, stored, delta);
            // A (or a click) on an enum at its last entry starts over.
            if (wrap && next == stored && o.type == settings::Type::Enum && !o.entries.empty())
                next = delta > 0 ? o.entries.front().value : o.entries.back().value;
            if (next != stored)
                LogChange(o, stored, settings::Set(o.id, next));
        }

        // A line in grey that goes on in the next one at the window's edge
        // (ImGui::TextDisabled runs out of it).
        void DimmedLine(const char* text)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
        }

        // A row's description in grey, under its status line.
        void RowDescription(const settings::Option& o)
        {
            DimmedLine(o.description);
        }

        // Row of a downloadable mod (mods/mods.h): its folder, or null.
        const char* ModKey(Id id)
        {
            const mods::Mod* mod = mods::FindMod(id);
            return mod ? mod->key : nullptr;
        }

        // What A (Enter, a click) does on a mod row: opens the download dialog
        // if the files are missing or older than the ones in the manifest.
        enum class ModAction { None, Download, Update };
        ModAction ModActionOf(Id id)
        {
            const char* key = ModKey(id);
            if (!key)
                return ModAction::None;
            switch (mods::GetState(key).status)
            {
            case mods::Status::Missing: return ModAction::Download;
            case mods::Status::UpdateAvailable: return ModAction::Update;
            default: return ModAction::None;
            }
        }

        // Status line of a mod row while it has an action. False: none.
        // A choice that needs the missing mod says it does nothing yet.
        bool ModActionLine(const settings::Option& o, double choice)
        {
            const ModAction action = ModActionOf(o.id);
            if (action == ModAction::None)
                return false;
            PushAccentText();
            if (action == ModAction::Update)
                ImGui::TextUnformatted("Press A to update.");
            else if (choice != o.defaultValue)
                ImGui::TextUnformatted(
                    "Not applied until the mod is downloaded. Press A to download.");
            else
                ImGui::TextUnformatted("Press A to download.");
            PopAccentText();
            return true;
        }

        void RestartApplyLine(const settings::Option& o)
        {
            if (const char* env = settings::EnvOverride(o.id))
                ImGui::TextDisabled("%s sets this for this run: %s. The choice here is saved for later runs.", env,
                    ValueText(o, settings::GetValue(o.id)).c_str());
            else if (settings::RestartPending(o.id))
            {
                PushAccentText();
                ImGui::TextUnformatted("Takes effect the next time the game starts.");
                PopAccentText();
            }
            else
                ImGui::TextDisabled("Changes take effect the next time the game starts.");
        }

        // Row of a Restart option (Fixes, Mods): current state (currentText,
        // or the entry label), description, restart note.
        void RestartRow(const settings::Option& o, const char* (*currentText)(double choice) = nullptr)
        {
            const char* env = settings::EnvOverride(o.id);
            const double choice = env ? settings::GetValue(o.id) : settings::GetStoredValue(o.id);
            // A pack's row (four lines fit above the buttons): its value is on
            // the row, so no "Current:" line; the developer switch, or files the
            // list's checks turned away, instead of the description; then the
            // pack's credit and notice from SpeedBreaker's pack list.
            if (const mods::Mod* mod = mods::FindMod(o.id))
            {
                if (mods::packs::UnlistedAllowed())
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.94f, 0.35f, 0.31f, 1.0f));
                    ImGui::TextWrapped("Developer switch NFSMW_MODS_UNLISTED is set: files that aren't on "
                                       "SpeedBreaker's pack list are loaded too. For pack authors only.");
                    ImGui::PopStyleColor();
                }
                else if (const uint64_t refused = mods::RefusedFiles())
                    ImGui::TextDisabled("%llu file%s not on SpeedBreaker's pack list %s not loaded.",
                        (unsigned long long)refused, refused == 1 ? "" : "s", refused == 1 ? "was" : "were");
                else
                    RowDescription(o);
                if (const mods::packs::Pack* pack = mods::PackOf(*mod))
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::TextWrapped("%s %s", pack->credit, pack->notice);
                    ImGui::PopStyleColor();
                }
            }
            else
            {
                ImGui::TextDisabled("Current: %s.", currentText ? currentText(choice) : ValueText(o, choice).c_str());
                RowDescription(o);
            }
            if (ModActionLine(o, choice))
                ;  // the RESTART marker covers the rest
            else
                RestartApplyLine(o);
        }

        // A row the menu shows: not hidden, a mod's only while its pack is on
        // this platform's list (mods::RowOffered), and Smooth Motion only where the
        // display can show it (video::HfrOffered) or while it's on (so it
        // can be turned off from any screen).
        bool Shown(const settings::Option& o)
        {
            if (o.hidden || !mods::RowOffered(o.id))
                return false;
            if (o.id == Id::UpdateCheck)  // with Check for Updates, where there is one (not Android's beta)
                return update::CheckOffered(update::ThisDevice());
            if (o.id == Id::SmoothMotion)
                return video::HfrOffered() || settings::GetStoredValue(o.id) != 0.0 || settings::GetBool(o.id);
            if (o.id == Id::HideEsrbDisclaimer)  // the non-US builds have no such notice
                return region::Current() == region::Release::Usa;
            return true;
        }

        float RowHeight()
        {
            return ImGui::GetFrameHeight() + 10.0f * Scale();
        }

        // Rows keep their text kSpaceL inside the highlight, which spans the
        // table: the label from its left edge, and the right arrow's point
        // from its right edge (ImGui::RenderArrow draws the point a fifth of
        // the font inside the glyph box centred in the square button).
        float LabelInset()
        {
            return kSpaceL * Scale();
        }

        float ValueInset()
        {
            float arrow = ImGui::GetFrameHeight(), font = ImGui::GetFontSize();
            return std::max(0.0f, LabelInset() - ((arrow - font) * 0.5f + font * 0.2f));
        }

        // A row's label, drawn here rather than by its Selectable (after it:
        // the highlight is the Selectable's item rect).
        float RowLabel(ImVec2 pos, const char* label, bool dimmed = false)
        {
            float mid = (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f;
            ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x, CentredTextTop(mid)),
                ImGui::GetColorU32(dimmed ? ImGuiCol_TextDisabled : ImGuiCol_Text), label);
            return mid;
        }

        // Why a row does nothing now, or nullptr: it is shown dimmed and its value
        // doesn't change; the cursor still stops on it, and the help line says this.
        const char* DisabledReason(Id id)
        {
            if (id == Id::Fullscreen && video::FullscreenLocked())
                return "Always on in Game Mode: Steam sets the resolution (Properties > Game Resolution).";
            if (id == Id::MotionBlurShutter && settings::GetInt(Id::MotionBlur) != settings::kMotionBlurPerObject)
                return "Select Per-object Motion Blur to change Shutter Speed. Your shutter choice is kept while blur is Original or Off.";
            // The Wheel page has no Vibration row of its own: its line says where it is.
            if (id == Id::VibrationStrength && !settings::GetBool(Id::Vibration))
                return "Vibration is off: turn it on to set this.";
            if (id == Id::ForceFeedback && !settings::GetBool(Id::Vibration))
                return "Vibration (Input) is off: turn it on to set this.";
            return nullptr;
        }

        void FocusRow(ImGuiID rowId, bool& focused)
        {
            ImGui::SetFocusID(rowId, ImGui::GetCurrentWindow());
            if (ImGuiContext* g = ImGui::GetCurrentContext())
                g->NavCursorVisible = true;
            focused = true;
        }

        void OptionRow(const settings::Option& o, float valueWidth, bool focus)
        {
            float s = Scale();
            const float rowHeight = RowHeight();
            double stored = settings::GetStoredValue(o.id);
            // Game Mode always runs fullscreen: shown, not changeable.
            const bool locked = DisabledReason(o.id) != nullptr;
            if (locked && o.id == Id::Fullscreen)
                stored = 1.0;
            ImGui::PushID(int(o.id));
            ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);
            ImGui::TableNextColumn();

            if (focus)
                ImGui::SetKeyboardFocusHere();
            // The highlight spans the row wherever the label starts.
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + LabelInset());
            ImVec2 labelPos = ImGui::GetCursorScreenPos();
            // Locked rows stay focusable so controller users can read the reason.
            bool activated = ImGui::Selectable("##row", false,
                ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, rowHeight));
            const ImGuiID rowId = ImGui::GetItemID();
            bool focused = ImGui::IsItemFocused();
            if (focus)
                FocusRow(rowId, focused);
            bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
            if (o.category == Category::Achievements ? hovered || activated : focused || (hovered && s_described == Id::Count))
                s_described = o.id;
            const float mid = RowLabel(labelPos, o.label, locked);

            // Markers after the label: mod files, set
            // by the environment, waits for a restart.
            {
                float x = labelPos.x + ImGui::CalcTextSize(o.label).x + 10.0f * s;
                ImDrawList* draw = ImGui::GetWindowDrawList();
                auto marker = [&](const char* text, ImU32 color) {
                    ImGui::PushFont(nullptr, 15.0f);
                    ImVec2 size = ImGui::CalcTextSize(text);
                    float y = CentredTextTop(mid);
                    ImVec2 pad(5.0f * s, 1.0f * s);
                    draw->AddRectFilled(ImVec2(x, y - pad.y), ImVec2(x + size.x + pad.x * 2, y + size.y + pad.y),
                        (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 0x40), 3.0f * s);
                    draw->AddText(ImVec2(x + pad.x, y), color, text);
                    ImGui::PopFont();
                    x += size.x + pad.x * 2 + 6.0f * s;
                };
                if (const char* key = ModKey(o.id))
                {
                    switch (mods::GetState(key).status)
                    {
                    case mods::Status::Missing:
                        marker("NOT DOWNLOADED", IM_COL32(0xF0, 0x5A, 0x4F, 0xFF));
                        break;
                    case mods::Status::UpdateAvailable:
                        marker("UPDATE AVAILABLE",
                            ImGui::GetColorU32(ImGuiCol_PlotLines));
                        break;
                    default:
                        marker("DOWNLOADED", IM_COL32(0x5C, 0xC8, 0x6E, 0xFF));
                        break;
                    }
                }
                if (ModKey(o.id) && mods::packs::UnlistedAllowed())
                    marker("UNLISTED FILES ON", IM_COL32(0xF0, 0x5A, 0x4F, 0xFF));
                if (settings::EnvOverride(o.id))
                    marker("ENV", ImGui::GetColorU32(ImGuiCol_TextDisabled));
                if (settings::RestartPending(o.id))
                    marker("RESTART", ImGui::GetColorU32(ImGuiCol_PlotLines));
                // The row is the saved choice; the system (the green button)
                // changed the window this session: say what it is now.
                if (o.id == Id::Fullscreen && !locked && video::FullscreenWindowDiffers())
                    marker(video::WindowFullscreen() ? "NOW FULLSCREEN" : "NOW WINDOWED", ImGui::GetColorU32(ImGuiCol_TextDisabled));
            }

            int delta = 0;
            bool wrap = false;
            if (focused)
            {
                if (Pressed(ImGuiKey_GamepadDpadLeft) || Pressed(ImGuiKey_GamepadLStickLeft) || Pressed(ImGuiKey_LeftArrow))
                    delta = -1;
                if (Pressed(ImGuiKey_GamepadDpadRight) || Pressed(ImGuiKey_GamepadLStickRight) || Pressed(ImGuiKey_RightArrow))
                    delta = 1;
            }
            // A (or Enter) on an on/off or a choice row moves it on. A click
            // or tap on the row only selects it (and shows what it does): the
            // arrows change it, so a touch that only meant to look, or to
            // scroll, changes nothing. A pointer activates on its release.
            const bool byPointer = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
            // A mod row with something to fetch opens the download dialog
            // instead, on a click too; left/right still change it.
            if (activated && !locked && ModActionOf(o.id) != ModAction::None)
                mods::OpenDownloadDialog(ModKey(o.id));
            else if (activated && !byPointer
                && (o.type == settings::Type::Bool || o.type == settings::Type::Enum))
            {
                delta = 1;
                wrap = true;
            }

            // The value, between arrows (mouse only: the controller changes
            // the focused row with left/right, so the arrows stay out of its way).
            ImGui::TableNextColumn();
            float arrow = ImGui::GetFrameHeight();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowHeight - arrow) * 0.5f);
            ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::BeginDisabled(locked);
            if (ImGui::ArrowButton("##less", ImGuiDir_Left))
                delta = -1;
            ImGui::SameLine(0, 0);
            ImVec2 valueMin = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(valueWidth, arrow));
            ImGui::SameLine(0, 0);
            if (ImGui::ArrowButton("##more", ImGuiDir_Right))
                delta = 1;
            ImGui::EndDisabled();
            ImGui::PopStyleColor();
            ImGui::PopItemFlag();

            std::string text = ValueText(o, stored);
            ImVec2 size = ImGui::CalcTextSize(text.c_str());
            ImDrawList* draw = ImGui::GetWindowDrawList();
            ImU32 color = ImGui::GetColorU32(locked ? ImGuiCol_TextDisabled : focused ? ImGuiCol_PlotLines : ImGuiCol_Text);
            draw->AddText(ImVec2(valueMin.x + (valueWidth - size.x) * 0.5f, CentredTextTop(mid)), color, text.c_str());
            // Numbers get a bar showing where they sit in their range.
            if ((o.type == settings::Type::Int || o.type == settings::Type::Float) && o.max > o.min)
            {
                float t = float(std::clamp((stored - o.min) / (o.max - o.min), 0.0, 1.0));
                float y = valueMin.y + arrow - 3.0f * s;
                draw->AddRectFilled(ImVec2(valueMin.x, y), ImVec2(valueMin.x + valueWidth, y + 2.0f * s), ImGui::GetColorU32(ImGuiCol_FrameBg));
                draw->AddRectFilled(ImVec2(valueMin.x, y), ImVec2(valueMin.x + valueWidth * t, y + 2.0f * s),
                    ImGui::GetColorU32(locked ? ImGuiCol_TextDisabled : ImGuiCol_SliderGrab));
            }

            if (delta && !locked)
                Change(o, stored, delta, wrap);
            ImGui::PopID();
        }

        // Section header inside the 3-column Controls operations table
        // (Operation | Controller Primary/Secondary | Keyboard Primary/Secondary).
        void ControlsHeading(const char* title, const char* subtitle,
            float padCellWidth, float badgeColWidth, float keyColWidth,
            bool showColumnNames, ImU32 titleColor = 0, bool customBadge = false)
        {
            const float s = Scale();
            const float lineH = ImGui::GetTextLineHeight();
            const float rowHeight = showColumnNames ? std::max(RowHeight(), lineH * 2.0f + 8.0f * s) : RowHeight();
            ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);
            ImGui::TableNextColumn();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + LabelInset());
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowHeight - lineH) * 0.5f);
            if (titleColor)
                ImGui::PushStyleColor(ImGuiCol_Text, titleColor);
            else
                PushAccentText();
            ImGui::TextUnformatted(title);
            if (titleColor)
                ImGui::PopStyleColor();
            else
                PopAccentText();
            if (subtitle)
            {
                ImGui::SameLine(0.0f, 8.0f * s);
                const ImVec2 sz = ImGui::CalcTextSize(subtitle);
                const float x = ImGui::GetCursorScreenPos().x;
                const float mid = ImGui::GetItemRectMin().y + ImGui::GetItemRectSize().y * 0.5f;
                const float y = CentredTextTop(mid);
                const ImVec2 pad(6.0f * s, 1.5f * s);
                const ImU32 fillCol = customBadge ? IM_COL32(0xEB, 0xA8, 0x3A, 0x32) : IM_COL32(0x64, 0xB5, 0xF6, 0x26);
                const ImU32 borderCol = customBadge ? IM_COL32(0xEB, 0xA8, 0x3A, 0x90) : IM_COL32(0x64, 0xB5, 0xF6, 0x70);
                const ImU32 textCol = customBadge ? IM_COL32(0xFF, 0xC6, 0x5C, 0xFF) : IM_COL32(0x7C, 0xC8, 0xFF, 0xFF);
                ImDrawList* draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(
                    ImVec2(x, y - pad.y),
                    ImVec2(x + sz.x + pad.x * 2.0f, y + sz.y + pad.y),
                    fillCol, 4.0f * s);
                draw->AddRect(
                    ImVec2(x, y - pad.y),
                    ImVec2(x + sz.x + pad.x * 2.0f, y + sz.y + pad.y),
                    borderCol, 4.0f * s, 0, 1.0f * s);
                draw->AddText(ImVec2(x + pad.x, y), textCol, subtitle);
                ImGui::Dummy(ImVec2(sz.x + pad.x * 2.0f, sz.y));
            }

            const float gap = KeyCellGap();
            const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            const ImU32 groupCol = ImGui::GetColorU32(ImGuiCol_Text);

            ImGui::TableNextColumn();
            if (showColumnNames)
            {
                const ImVec2 cellMin = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImVec2(badgeColWidth, rowHeight));
                const float padX[2] = { cellMin.x, cellMin.x + padCellWidth + gap };
                const float spanW = 2.0f * padCellWidth + gap;
                const float topY = CentredTextTop(cellMin.y + rowHeight * 0.28f);
                const float subY = CentredTextTop(cellMin.y + rowHeight * 0.72f);
                ImDrawList* draw = ImGui::GetWindowDrawList();
                const ImVec2 gsz = ImGui::CalcTextSize("Controller");
                draw->AddText(ImVec2(padX[0] + (spanW - gsz.x) * 0.5f, topY), groupCol, "Controller");
                const char* labels[2] = { "Primary", "Secondary" };
                for (int i = 0; i < 2; i++)
                {
                    const ImVec2 sz = ImGui::CalcTextSize(labels[i]);
                    draw->AddText(ImVec2(padX[i] + (padCellWidth - sz.x) * 0.5f, subY), dim, labels[i]);
                }
            }

            ImGui::TableNextColumn();
            if (showColumnNames)
            {
                const ImVec2 min = ImGui::GetCursorScreenPos();
                ImGui::Dummy(ImVec2(keyColWidth, rowHeight));
                const float cell = (keyColWidth - gap) * 0.5f;
                const float cellX[2] = { min.x, min.x + cell + gap };
                const float topY = CentredTextTop(min.y + rowHeight * 0.28f);
                const float subY = CentredTextTop(min.y + rowHeight * 0.72f);
                ImDrawList* draw = ImGui::GetWindowDrawList();
                const ImVec2 gsz = ImGui::CalcTextSize("Keyboard");
                draw->AddText(ImVec2(cellX[0] + (keyColWidth - gsz.x) * 0.5f, topY), groupCol, "Keyboard");
                const char* labels[2] = { "Primary", "Secondary" };
                for (int i = 0; i < 2; i++)
                {
                    const ImVec2 sz = ImGui::CalcTextSize(labels[i]);
                    draw->AddText(ImVec2(cellX[i] + (cell - sz.x) * 0.5f, subY), dim, labels[i]);
                }
            }
        }

        void DrawBadge(const ImVec2& cellMin, float colWidth, float mid, const char* text, ImU32 color,
            bool editable = false, bool chosen = false, bool waitingHere = false)
        {
            const float s = Scale();
            const ImVec2 sz = ImGui::CalcTextSize(text);
            const ImVec2 pad(7.0f * s, 2.0f * s);
            const float x = cellMin.x + (colWidth - sz.x) * 0.5f;
            const float y = CentredTextTop(mid);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            ImU32 drawColor = color;
            ImU32 fill = (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, editable ? 0x36 : 0x26);
            ImU32 border = (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, editable ? 0x78 : 0x48);
            float thickness = 1.0f * s;
            if (waitingHere)
            {
                PushAccentText();
                drawColor = ImGui::GetColorU32(ImGuiCol_Text);
                PopAccentText();
                fill = (drawColor & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 0x3E);
                border = drawColor;
                thickness = 1.5f * s;
            }
            else if (chosen)
            {
                const ImU32 accent = ImGui::GetColorU32(ImGuiCol_PlotLines);
                drawColor = accent;
                fill = (accent & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 0x36);
                border = accent;
                thickness = 1.5f * s;
            }
            draw->AddRectFilled(
                ImVec2(x - pad.x, y - pad.y),
                ImVec2(x + sz.x + pad.x, y + sz.y + pad.y),
                fill, 4.0f * s);
            draw->AddRect(
                ImVec2(x - pad.x, y - pad.y),
                ImVec2(x + sz.x + pad.x, y + sz.y + pad.y),
                border, 4.0f * s, 0, thickness);
            draw->AddText(ImVec2(x, y), drawColor, text);
            if (chosen && !waitingHere)
                draw->AddLine(ImVec2(x, y + sz.y + 2.0f * s), ImVec2(x + sz.x, y + sz.y + 2.0f * s), drawColor, 1.0f * s);
        }

        struct KeyHint { const char* key; const char* action; };

        void DrawKeyHints(std::initializer_list<KeyHint> hints)
        {
            const float s = Scale();
            const float lineHeight = ImGui::GetTextLineHeight();
            const float avail = ImGui::GetContentRegionAvail().x;
            const ImVec2 start = ImGui::GetCursorScreenPos();
            float x = start.x;
            float y = start.y;
            const ImVec2 pad(5.0f * s, 1.0f * s);
            const float afterKey = 6.0f * s;
            const float afterItem = 14.0f * s;
            const ImU32 keyFill = IM_COL32(0xD2, 0xD8, 0xE2, 0x28);
            const ImU32 keyBorder = IM_COL32(0xD2, 0xD8, 0xE2, 0x68);
            const ImU32 keyText = ImGui::GetColorU32(ImGuiCol_Text);
            const ImU32 actionText = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            for (const KeyHint& h : hints)
            {
                const ImVec2 keySz = ImGui::CalcTextSize(h.key);
                const ImVec2 actSz = ImGui::CalcTextSize(h.action);
                const float itemW = keySz.x + pad.x * 2.0f + afterKey + actSz.x;
                if (x > start.x && (x - start.x) + itemW > avail)
                {
                    x = start.x;
                    y += lineHeight + ImGui::GetStyle().ItemSpacing.y;
                }
                draw->AddRectFilled(
                    ImVec2(x, y - pad.y),
                    ImVec2(x + keySz.x + pad.x * 2.0f, y + keySz.y + pad.y),
                    keyFill, 3.0f * s);
                draw->AddRect(
                    ImVec2(x, y - pad.y),
                    ImVec2(x + keySz.x + pad.x * 2.0f, y + keySz.y + pad.y),
                    keyBorder, 3.0f * s, 0, 1.0f * s);
                draw->AddText(ImVec2(x + pad.x, y), keyText, h.key);
                draw->AddText(ImVec2(x + keySz.x + pad.x * 2.0f + afterKey, y), actionText, h.action);
                x += itemW + afterItem;
            }
            ImGui::Dummy(ImVec2(avail, (y - start.y) + lineHeight + pad.y));
        }

        bool ShiftHeld(const ImGuiIO& io)
        {
            return io.KeyShift || ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift);
        }

        bool OtherModHeld(const ImGuiIO& io)
        {
            return io.KeyCtrl || io.KeyAlt || io.KeySuper
                || ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl)
                || ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt)
                || ImGui::IsKeyDown(ImGuiKey_LeftSuper) || ImGui::IsKeyDown(ImGuiKey_RightSuper);
        }

        bool HoverCanMoveFocus(bool hovered)
        {
            const ImGuiIO& io = ImGui::GetIO();
            const bool mouseMoved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
            return hovered && mouseMoved && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)
                && s_waiting == Id::Count && !WaitingForPad() && !ImGui::IsAnyItemActive();
        }

        void FocusHoveredRow(ImGuiID rowId, bool hoverMove, bool& focused)
        {
            if (hoverMove && !focused)
                FocusRow(rowId, focused);
        }

        // Unified Controls row with 4 cells:
        //   0 = Controller Primary   (#27, non-#27 editable, or fixed native label)
        //   1 = Controller Secondary
        //   2 = Keyboard Primary
        //   3 = Keyboard Secondary
        void ControlsRow(const char* label, settings::Id id1, settings::Id id2,
            game::keys::Operation op, pad::Action padAction,
            const char* padText1, ImU32 padColor1, bool padDimmed1,
            const char* padText2, ImU32 padColor2, bool padDimmed2,
            const pad::Layout& padLayout, bool padCustom, int activeType,
            float padCellWidth, float badgeColWidth, float keyColWidth, bool focus,
            bool* outFocused = nullptr, bool disabled = false)
        {
            const float s = Scale();
            const float rowHeight = RowHeight();
            const bool hasPad27 = padAction != pad::Action::Count;
            const bool padEditable = game::keys::HasPadControl(op);
            const int uiId = int(id1);
            const int minSlot = 0;
            const int maxSlot = 3;

            ImGui::PushID(uiId);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);
            ImGui::TableNextColumn();
            if (focus)
                ImGui::SetKeyboardFocusHere();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + LabelInset());
            const ImVec2 labelPos = ImGui::GetCursorScreenPos();
            const bool activated = ImGui::Selectable("##row", false,
                ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, rowHeight));
            const ImGuiID rowId = ImGui::GetItemID();
            bool focused = ImGui::IsItemFocused();
            const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
            const bool hoverMove = HoverCanMoveFocus(hovered);
            const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
            const ImGuiIO& io = ImGui::GetIO();
            if (focus)
                FocusRow(rowId, focused);
            else
                FocusHoveredRow(rowId, hoverMove, focused);
            if (outFocused)
                *outFocused = focused;

            const int activeSlot = std::clamp(s_slot, minSlot, maxSlot);
            if (focused || (hovered && s_described == Id::Count && s_describedOp == game::keys::Operation::Count))
            {
                s_described = id1;
                s_describedOp = op;
                s_describedSlotIsPad = activeSlot <= 1;
                s_describedPadSec = s_describedSlotIsPad && activeSlot == 1;
            }
            const float mid = RowLabel(labelPos, label, disabled);

            if (focused && s_slotRow != uiId)
                s_slotRow = uiId;
            const bool waitingKey = s_waiting == id1 || s_waiting == id2;
            if (waitingKey && (disabled || !focused))
                EndWait();
            const bool waitingPad = s_padWaitingOp == op;
            if (waitingPad && (disabled || !padEditable || !focused))
            {
                fprintf(stderr, "[settings] menu: %s: no new button (the cursor moved on)\n", settings::Info(id1).label);
                EndPadWait();
            }

            const float gap = KeyCellGap();

            // Column 1: Controller Primary & Secondary pills.
            ImGui::TableNextColumn();
            const float badgeArrow = ImGui::GetFrameHeight();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowHeight - badgeArrow) * 0.5f);
            const ImVec2 badgeMin = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(badgeColWidth, badgeArrow));
            const float padCellX[2] = { badgeMin.x, badgeMin.x + padCellWidth + gap };

            // Column 2: Keyboard Primary & Secondary key cells.
            ImGui::TableNextColumn();
            const float arrow = ImGui::GetFrameHeight();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowHeight - arrow) * 0.5f);
            const ImVec2 min = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(keyColWidth, arrow));
            const float cell = (keyColWidth - gap) * 0.5f;
            const float cellX[2] = { min.x, min.x + cell + gap };
            ImDrawList* draw = ImGui::GetWindowDrawList();

            if (!disabled && hoverMove)
            {
                const float mx = io.MousePos.x;
                if (mx >= padCellX[0] && mx < padCellX[0] + padCellWidth)
                    s_slot = 0;
                else if (mx >= padCellX[1] && mx < padCellX[1] + padCellWidth)
                    s_slot = 1;
                for (int i = 0; i < 2; i++)
                    if (mx >= cellX[i] && mx < cellX[i] + cell)
                        s_slot = 2 + i;
            }

            const Id ids[2] = { id1, id2 };
            const bool byPointer = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
            const bool byActivateKey = ImGui::IsKeyPressed(ImGuiKey_Enter, false)
                || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)
                || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false);

            if (!disabled && padEditable && waitingPad && focused)
            {
                const bool sec = s_padWaitingSecondary;
                const bool allowLS = !hasPad27;
                const uint32_t held = PadInputsHeld(allowLS);
                const uint32_t pressed = held & ~s_padHeld;
                s_padHeld &= held;
                if (PadStartHeld() || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                {
                    fprintf(stderr, "[settings] menu: %s: no new button (cancelled)\n", settings::Info(id1).label);
                    EndPadWait();
                }
                else if (pressed)
                {
                    const uint32_t bitIdx = uint32_t(std::countr_zero(pressed));
                    const hid::keymap::Control ctrl = hid::keymap::Control(bitIdx);
                    const pad::Layout baseLayout = pad::IsDefault(padLayout)
                        ? game::keys::SeedPadLayoutFromControlType(activeType)
                        : padLayout;
                    const bool customLayoutMap = !pad::IsDefault(padLayout) || !pad::IsSecondaryDefault(pad::StoredSecondaryLayout());
                    if (hasPad27 && (!sec || op == game::keys::Operation::LookBack))
                    {
                        const pad::Input input = game::keys::ControllerInputFromPadInput(ctrl);
                        if (input != pad::Input::Count)
                        {
                            const pad::Action targetAct = sec ? pad::Action::LookBack2 : padAction;
                            const pad::ActionInfo& a = pad::Info(targetAct);
                            const settings::Option& po = settings::Info(a.id);
                            const pad::Action had = pad::ActionOn(baseLayout, input);
                            fprintf(stderr, "[settings] menu: %s.%s: %s pressed%s%s%s\n", po.table, po.key, pad::Info(input).label,
                                had != pad::Action::Count && had != targetAct ? " (" : "",
                                had != pad::Action::Count && had != targetAct ? settings::Info(pad::Info(had).id).label : "",
                                had != pad::Action::Count && had != targetAct ? " takes this row's old one)" : "");
                            if (!sec && StoredOpPadSecondaryCtrl(op) == ctrl)
                                SetOpPadSecondaryCtrl(op, hid::keymap::Control::Count);
                            CommitPadLayout(pad::Assign(baseLayout, targetAct, input), activeType, pad::StoredSecondaryLayout());
                        }
                    }
                    else if (!hasPad27 && !sec)
                    {
                        AssignNon27Primary(op, ctrl, padLayout, customLayoutMap, activeType);
                    }
                    else
                    {
                        if (hasPad27 && pad::IsDefault(padLayout) && baseLayout != padLayout)
                            SetPadLayout(baseLayout);
                        const hid::keymap::Control primaryCtrl = hasPad27
                            ? game::keys::PadInputFromControllerInput(baseLayout[size_t(padAction)])
                            : EffectiveOpPadPrimaryCtrl(op, padLayout, customLayoutMap, activeType);
                        SetOpPadSecondaryCtrl(op, ctrl == primaryCtrl ? hid::keymap::Control::Count : ctrl);
                    }
                    s_padTaken = 1u << bitIdx;
                    EndPadWait();
                }
            }
            else if (!disabled && activated && byPointer)
            {
                if (waitingKey)
                    EndWait();
                if (waitingPad)
                    EndPadWait();
                const float x = io.MousePos.x;
                s_slotRow = uiId;
                if (x >= padCellX[0] && x < padCellX[0] + padCellWidth)
                    s_slot = 0;
                else if (x >= padCellX[1] && x < padCellX[1] + padCellWidth)
                    s_slot = 1;
                for (int i = 0; i < 2; i++)
                    if (x >= cellX[i] && x < cellX[i] + cell)
                    {
                        s_slot = 2 + i;
                        break;
                    }
            }
            else if (!disabled && activated && !byPointer && byActivateKey && s_waiting == Id::Count && !WaitingForPad())
            {
                if (activeSlot <= 1)
                {
                    if (padEditable)
                    {
                        s_padWaitingOp = op;
                        s_padWaitingSecondary = (activeSlot == 1);
                        s_padHeld = PadInputsHeld(!hasPad27);
                        fprintf(stderr, "[settings] menu: %s (%s): waiting for a button\n",
                            settings::Info(id1).label, s_padWaitingSecondary ? "secondary" : "primary");
                    }
                }
                else
                {
                    s_waiting = ids[activeSlot - 2];
                    s_refused = SDL_SCANCODE_UNKNOWN;
                }
            }
            else if (!disabled && focused && s_waiting == Id::Count && !WaitingForPad() && !popupOpen)
            {
                if (Pressed(ImGuiKey_GamepadDpadLeft) || Pressed(ImGuiKey_GamepadLStickLeft) || Pressed(ImGuiKey_LeftArrow))
                    s_slot = std::max(minSlot, activeSlot - 1);
                if (Pressed(ImGuiKey_GamepadDpadRight) || Pressed(ImGuiKey_GamepadLStickRight) || Pressed(ImGuiKey_RightArrow))
                    s_slot = std::min(maxSlot, activeSlot + 1);
                const bool plain = !ShiftHeld(io) && !OtherModHeld(io);
                if (activeSlot == 0 && padEditable)
                {
                    if ((plain && ImGui::IsKeyPressed(ImGuiKey_1, false))
                        || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false))
                    {
                        if (hasPad27)
                        {
                            if (padCustom && !pad::IsDefault(padLayout))
                            {
                                const pad::Input defIn = game::keys::SeedPadLayoutFromControlType(activeType)[size_t(padAction)];
                                if (StoredOpPadSecondaryCtrl(op) == game::keys::PadInputFromControllerInput(defIn))
                                    SetOpPadSecondaryCtrl(op, hid::keymap::Control::Count);
                                CommitPadLayout(pad::Assign(padLayout, padAction, defIn), activeType, pad::StoredSecondaryLayout());
                            }
                        }
                        else if (StoredOpPadPrimaryCtrl(op) != hid::keymap::Control::Count)
                        {
                            const hid::keymap::Control defIn = Non27NativeDefault(op, activeType, padCustom);
                            AssignNon27Primary(op, defIn, padLayout, padCustom, activeType);
                        }
                    }
                }
                else if (activeSlot == 1 && padEditable)
                {
                    if (op == game::keys::Operation::LookBack)
                    {
                        if ((plain && ImGui::IsKeyPressed(ImGuiKey_1, false))
                            || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false))
                        {
                            if (padCustom && !pad::IsDefault(padLayout))
                            {
                                const pad::Input defIn = game::keys::SeedPadLayoutFromControlType(activeType)[size_t(pad::Action::LookBack2)];
                                CommitPadLayout(pad::Assign(padLayout, pad::Action::LookBack2, defIn), activeType, pad::StoredSecondaryLayout());
                            }
                        }
                    }
                    else
                    {
                        if ((plain && (ImGui::IsKeyPressed(ImGuiKey_1, false) || ImGui::IsKeyPressed(ImGuiKey_2, false)))
                            || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false)
                            || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false))
                        {
                            if (StoredOpPadSecondaryCtrl(op) != hid::keymap::Control::Count)
                            {
                                SetOpPadSecondaryCtrl(op, hid::keymap::Control::Count);
                                if (hasPad27 && padLayout == game::keys::SeedPadLayoutFromControlType(activeType)
                                    && pad::IsSecondaryDefault(pad::StoredSecondaryLayout()))
                                    SetPadLayout(pad::DefaultLayout());
                            }
                        }
                    }
                }
                else if (activeSlot >= 2)
                {
                    const int keyIdx = activeSlot - 2;
                    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) || (plain && ImGui::IsKeyPressed(ImGuiKey_2, false)))
                    {
                        const settings::Option& slot = settings::Info(ids[keyIdx]);
                        LogChange(slot, settings::GetStoredValue(slot.id), settings::Set(slot.id, settings::keynames::kNone));
                    }
                    if (plain && ImGui::IsKeyPressed(ImGuiKey_1, false))
                    {
                        const settings::Option& slot = settings::Info(ids[keyIdx]);
                        LogChange(slot, settings::GetStoredValue(slot.id), settings::Reset(slot.id));
                    }
                    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false))
                        for (Id id : ids)
                            LogChange(settings::Info(id), settings::GetStoredValue(id), settings::Reset(id));
                }
            }

            // Switch temporarily back to Column 1 so ImGui sets Column 1's clip rect
            // for both Rect and AddText inside the Xbox badge pills.
            ImGui::TablePushColumnChannel(1);
            {
                const ImU32 disabledCol = ImGui::GetColorU32(ImGuiCol_TextDisabled);
                const bool wait1 = !disabled && padEditable && waitingPad && !s_padWaitingSecondary;
                const bool wait2 = !disabled && padEditable && waitingPad && s_padWaitingSecondary;
                const bool chosen1 = !disabled && focused && activeSlot == 0;
                const bool chosen2 = !disabled && focused && activeSlot == 1;
                const char* disp1 = wait1 ? "Press btn" : padText1;
                const ImU32 col1 = disabled ? disabledCol
                    : ((padDimmed1 && !chosen1 && !wait1) ? disabledCol : padColor1);
                DrawBadge(ImVec2(padCellX[0], badgeMin.y), padCellWidth, mid, disp1, col1, !disabled && padEditable, chosen1, wait1);
                const char* disp2 = wait2 ? "Press btn" : padText2;
                const ImU32 col2 = disabled ? disabledCol
                    : ((padDimmed2 && !chosen2 && !wait2) ? disabledCol : padColor2);
                DrawBadge(ImVec2(padCellX[1], badgeMin.y), padCellWidth, mid, disp2, col2, !disabled && padEditable, chosen2, wait2);
            }
            ImGui::TablePopColumnChannel();

            for (int i = 0; i < 2; i++)
            {
                const bool waitingHere = !disabled && s_waiting == ids[i];
                const bool chosen = !disabled && focused && activeSlot == (2 + i);
                const double stored = settings::GetStoredValue(ids[i]);
                const std::string text = waitingHere ? kPressAKey : KeyLabel(stored);
                const ImVec2 size = ImGui::CalcTextSize(text.c_str());
                ImU32 color;
                if (disabled)
                    color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
                else if (waitingHere)
                {
                    PushAccentText();
                    color = ImGui::GetColorU32(ImGuiCol_Text);
                    PopAccentText();
                }
                else if (chosen)
                    color = ImGui::GetColorU32(ImGuiCol_PlotLines);
                else
                    color = ImGui::GetColorU32(stored == double(settings::keynames::kNone) ? ImGuiCol_TextDisabled : ImGuiCol_Text);
                const ImVec2 at(cellX[i] + (cell - size.x) * 0.5f, CentredTextTop(mid));
                draw->AddText(at, color, text.c_str());
                if (!disabled && chosen)
                    draw->AddLine(ImVec2(at.x, at.y + size.y + 2.0f * s), ImVec2(at.x + size.x, at.y + size.y + 2.0f * s), color, 1.0f * s);
            }
            ImGui::PopID();
        }

        const char* BugReportValue()
        {
            switch (report::GetBugReportState())
            {
            case report::BugReportState::Saving: return "Saving...";
            case report::BugReportState::Saved: return "Saved";
            case report::BugReportState::Failed: return "Failed";
            default: return "Save";
            }
        }

        // An action, not an option: a label and what it shows now (no
        // arrows). True when A (or a click) pressed it.
        bool ActionRow(const char* id, const char* label, const char* value, float valueWidth, bool& described, bool dimmed = false)
        {
            const float rowHeight = RowHeight();
            ImGui::PushID(id);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);
            ImGui::TableNextColumn();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + LabelInset());
            ImVec2 labelPos = ImGui::GetCursorScreenPos();
            bool activated = ImGui::Selectable("##row", false,
                ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, ImVec2(0, rowHeight));
            bool focused = ImGui::IsItemFocused();
            const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
            if (s_category == Category::Controls)
                FocusHoveredRow(ImGui::GetItemID(), HoverCanMoveFocus(hovered), focused);
            // IsItemHovered follows navigation too. A mouse over another
            // action must not confirm or describe a previously focused row.
            if (s_category == Category::Achievements)
                described = activated || hovered;
            else if (focused || (hovered && s_described == Id::Count))
                described = true;
            const float mid = RowLabel(labelPos, label, dimmed);
            ImGui::TableNextColumn();
            float arrow = ImGui::GetFrameHeight();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowHeight - arrow) * 0.5f);
            ImVec2 min = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(valueWidth + arrow * 2, arrow));
            ImVec2 size = ImGui::CalcTextSize(value);
            ImGui::GetWindowDrawList()->AddText(ImVec2(min.x + arrow + (valueWidth - size.x) * 0.5f, CentredTextTop(mid)),
                ImGui::GetColorU32(dimmed ? ImGuiCol_TextDisabled : focused ? ImGuiCol_PlotLines : ImGuiCol_Text), value);
            ImGui::PopID();
            return activated;
        }

        // Settings > Input > Test Vibration, under Vibration Strength: A
        // rumbles player 1's controller as a hard knock would, at the
        // strength set (hid::TestVibration). Its value says what A does and
        // then what is under way, as the other action rows' do (Calibrate's
        // Start, Save Bug Report's Saving...). With no controller, or while
        // Vibration is off, Start dimmed: the help line says why, as on the
        // other dimmed rows.
        void TestVibrationRow(float valueWidth)
        {
            const bool pad = hid::PlayerOneGamepad() != nullptr, on = settings::GetBool(Id::Vibration);
            const char* value = pad && on && hid::TestingVibration() ? "Rumbling..." : "Start";
            if (ActionRow("test-vibration", "Test Vibration", value, valueWidth, s_describedTestVibration, !pad || !on) && pad && on)
                hid::TestVibration();
        }

        // Settings > Wheel > Calibrate. The wheels we know say which axis
        // each pedal is, and where the axes rest tells a pedal from the
        // wheel itself (hid/wheel_map.h) - but three identical springs on a
        // wheel we don't know can only be told apart by someone pressing
        // them, and which way the wheel turns only by someone turning it.
        //
        // So: one step at a time, each showing what it has found and
        // waiting for A to accept it. B gives up. The help line shows what
        // every axis reads as it happens, so a wheel can be checked over
        // without leaving the page.
        using Step = hid::wheel::Step;

        void CancelCalibrate()
        {
            if (hid::wheel::Calibrating())
                hid::wheel::StopCalibrate();
        }

        // Every axis and what it reads now, for the help line.
        std::string WheelReadings()
        {
            const hid::wheel::Assignment axes = hid::wheel::Axes();
            const hid::wheel::Reading now = hid::wheel::Last();
            std::string text = axes.steer < 0
                ? "Steering: none"
                : std::format("Steering axis {}{}: {:+.0f}%", axes.steer,
                      settings::GetBool(Id::InvertSteering) ? " inverted" : "", double(now.steer) * 100.0);
            struct Row { const char* name; int axis; float value; };
            for (const Row& row : { Row{ "Throttle", axes.throttle, now.throttle }, Row{ "Brake", axes.brake, now.brake },
                                    Row{ "Clutch", axes.clutch, now.clutch } })
                text += row.axis < 0 ? std::format("   {}: none", row.name)
                                     : std::format("   {} {}: {:.0f}%", row.name, row.axis, double(row.value) * 100.0);
            return text;
        }

        void CalibrateRow(float valueWidth)
        {
            const bool calibrating = hid::wheel::Calibrating();
            // While it runs, the value column counts the steps off: the
            // names are too long for it, and the help line has them.
            const std::string value = calibrating
                ? std::format("{}/{}", size_t(hid::wheel::CalibratingStep()) + 1, hid::wheel::kStepCount)
                : std::string("Start");
            const bool activated = ActionRow("wheel-calibrate", "Calibrate", value.c_str(), valueWidth, s_describedCal);
            if (!calibrating)
            {
                if (activated)
                    hid::wheel::StartCalibrate();
                return;
            }
            // The keyboard's and a controller's keys (the wheel's own go to
            // Calibrate itself): A, Enter or a click keeps, right skips, left
            // goes back; B or Esc stops, at the end of the menu's frame. The
            // page owns these keys meanwhile (SettingsMenu), so the cursor stays
            // here and A can't change another row on the way.
            if (activated || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false))
                hid::wheel::KeepStep();
            else if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false) || ImGui::IsKeyPressed(ImGuiKey_RightArrow, false))
                hid::wheel::SkipStep();
            else if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, false) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false))
                hid::wheel::BackStep();
        }

        // A (or a click) saves the report.
        void BugReportRow(float valueWidth)
        {
            if (ActionRow("bug-report", "Save Bug Report", BugReportValue(), valueWidth, s_describedBugReport))
                report::SaveBugReport();
        }

        // A (or a click) asks GitHub, and the dialog shows the answer.
        void UpdateRow(float valueWidth)
        {
            if (ActionRow("check-updates", "Check for Updates", UpdateRowValue(), valueWidth, s_describedUpdate))
                OpenUpdateDialog();
        }

        // The version before the last update, while it is kept (update/apply.h).
        void GoBackRow(float valueWidth)
        {
            if (const std::string previous = update::apply::PreviousLabel(); !previous.empty())
                if (ActionRow("go-back", ("Go Back to " + previous).c_str(), "Restart", valueWidth, s_describedGoBack))
                    OpenRestartDialog(true);
        }

        // A second press on the same row confirms the same operation.
        // Moving away, closing the menu or changing the preview cancels it.
        void AchievementRows(float valueWidth)
        {
            const uint64_t now = SDL_GetTicks();
            const int unlocked = achievements::UnlockedCount();
            const auto preview = achievements::CurrentCareer();
            if (now >= s_achUntil || (s_achArmed == AchRow::Sync && preview != s_preview)
                || (s_achArmed == AchRow::Reset && unlocked != s_resetCount))
                s_achArmed = AchRow::None;
            s_preview = preview;

            auto row = [&](AchRow action, const char* id, const char* label, const char* value, bool enabled) {
                bool described = false;
                const bool armed = s_achArmed == action;
                const bool pressed = ActionRow(id, label, armed ? "Press again" : value, valueWidth, described, !enabled);
                if (described)
                    s_achHelp = action;
                if (!pressed || !enabled)
                    return false;
                if (action == AchRow::Show || armed)
                {
                    s_achArmed = AchRow::None;
                    return true;
                }
                s_achArmed = action;
                s_achUntil = now + 4000;
                s_resetCount = unlocked;
                return false;
            };

            const auto shown = std::format("{} / {}", unlocked, achievements::Data().achievements.size());
            if (row(AchRow::Show, "achievements-show", "Show Achievements", shown.c_str(), true))
                OpenAchievementsPanel();
            if (row(AchRow::Sync, "achievements-sync", "Sync from Career", "Sync", preview.missing.any()))
            {
                const int added = achievements::SyncFromCareer(preview);
                fprintf(stderr, "[settings] menu: Sync from Career (%d added)\n", added);
                s_preview = achievements::CurrentCareer();
            }
            if (row(AchRow::Reset, "achievements-reset", "Reset Achievements", "Reset", unlocked > 0))
            {
                fprintf(stderr, "[settings] menu: achievements reset\n");
                achievements::ResetAll();
            }
        }

        bool AchievementHelp()
        {
            if (s_achHelp == AchRow::None)
                return false;
            if (s_achHelp == AchRow::Sync)
            {
                ImGui::TextWrapped("Add missing achievements for rivals beaten in this career. This runs once. "
                                   "Razor's achievement requires the final race.");
                const int missing = int(s_preview.missing.count());
                if (s_preview.bin < 1 || s_preview.bin > 16)
                    ImGui::TextDisabled("Load a career to use this.");
                else if (s_preview.bin >= 15)
                    ImGui::TextDisabled("No Blacklist rivals beaten yet.");
                else if (!missing)
                    ImGui::TextDisabled("All available achievements from this career are already unlocked.");
                else if (s_achArmed == AchRow::Sync)
                {
                    PushAccentText();
                    ImGui::Text("Press again to unlock %d achievement%s.", missing, missing == 1 ? "" : "s");
                    PopAccentText();
                }
                else
                    ImGui::TextDisabled("Blacklist spot %d. %d achievement%s to unlock.", s_preview.bin,
                        missing, missing == 1 ? "" : "s");
                return true;
            }

            const int unlocked = achievements::UnlockedCount();
            if (s_achHelp == AchRow::Reset)
            {
                ImGui::TextWrapped("Clear achievements for all careers. Your saved games stay intact. "
                                   "Loading a career will not restore achievements automatically.");
                if (!unlocked)
                {
                    ImGui::TextDisabled("No achievements to reset.");
                    return true;
                }
                if (s_achArmed == AchRow::Reset)
                {
                    PushAccentText();
                    ImGui::Text("Press again to reset %d achievement%s.", unlocked, unlocked == 1 ? "" : "s");
                    PopAccentText();
                    return true;
                }
            }
            else
                ImGui::TextWrapped("View the Blacklist achievements, what each is for and when you unlocked it.");
            int total = 0;
            const auto& all = achievements::Data().achievements;
            for (const achievements::Achievement& a : all)
                total += a.gamerscore;
            ImGui::TextDisabled("%d of %d unlocked, %d of %d gamerscore.", unlocked, int(all.size()),
                achievements::UnlockedScore(), total);
            return true;
        }

        bool QuitPromptOpen()
        {
#if SB_QUIT_GAME
            return ImGui::IsPopupOpen(kQuitPopup);
#else
            return false;
#endif
        }

#if SB_QUIT_GAME
        // Quit Game's prompt (quit_game.h), at the settings window's top
        // level like the other dialogs. True while it is open: B is its, not
        // the menu's.
        bool DrawQuitPrompt()
        {
            if (!ImGui::IsPopupOpen(kQuitPopup))
            {
                if (s_quit.Dismiss() == quit::Outcome::Cancelled)
                    fprintf(stderr, "[ui] Quit Game: cancelled (the prompt closed)\n");
                return false;
            }
            ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            if (!ImGui::BeginPopupModal(kQuitPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar))
            {
                if (s_quit.Dismiss() == quit::Outcome::Cancelled)
                    fprintf(stderr, "[ui] Quit Game: cancelled (the prompt closed)\n");
                return false;
            }
            s_quit.Shown();
            ImGui::TextUnformatted("Quit SpeedBreaker? Progress since your last save will be lost.");
            ImGui::Spacing();
            const bool quitPressed = ImGui::Button("Quit");
            ImGui::SameLine();
            if (s_quit.TakeFocus())
                ImGui::SetKeyboardFocusHere();  // Cancel (quit::Prompt::kDefaultFocus)
            const bool cancelPressed = ImGui::Button("Cancel");
            ImGui::SetItemDefaultFocus();
            quit::Outcome outcome = quit::Outcome::None;
            const char* how = "";
            if (cancelPressed)
            {
                outcome = s_quit.Press(quit::Button::Cancel);
                how = "Cancel";
            }
            else if (quitPressed)
                outcome = s_quit.Press(quit::Button::Quit);
            else if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            {
                outcome = s_quit.Back();
                how = "B or Escape";
            }
            if (outcome == quit::Outcome::Cancelled)
            {
                fprintf(stderr, "[ui] Quit Game: cancelled (%s)\n", how);
                ImGui::CloseCurrentPopup();
            }
            else if (outcome == quit::Outcome::Quit)
            {
                // The way out a window close takes: RunFrame returns false on
                // its next poll and main() shuts the game down.
                fprintf(stderr, "[ui] Quit Game: quitting (as closing the window does)\n");
                ImGui::CloseCurrentPopup();
                SDL_Event e{};
                e.type = SDL_EVENT_QUIT;
                e.quit.timestamp = SDL_GetTicksNS();
                if (!SDL_PushEvent(&e))
                {
                    fprintf(stderr, "[ui] Quit Game: couldn't queue the quit: %s\n", SDL_GetError());
                    Toast("Couldn't quit. Close the game's window instead.");
                    s_quit.QuitFailed();
                }
            }
            ImGui::EndPopup();
            return true;
        }
#endif

        void HelpLine()
        {
            if (AchievementHelp())
                return;
            if (s_describedUpdate)
            {
                UpdateRowHelp();
                return;
            }
            if (s_describedGoBack)
            {
                ImGui::TextWrapped("The last update kept the version before it. Going back restarts the game as that version; your saves "
                                   "and settings stay.");
                return;
            }
            if (s_describedBugReport)
            {
#if defined(__APPLE__) && TARGET_OS_IOS
                ImGui::TextWrapped("Saves the recent logs, crash and hang reports, your settings, a system summary and a screenshot "
                                   "in one .zip in the Files app (SpeedBreaker folder). Nothing is uploaded: send the file yourself.");
#elif defined(__ANDROID__)
                ImGui::TextWrapped("Saves the recent logs, crash and hang reports, your settings, a system summary and a screenshot "
                                   "in one .zip in your Downloads folder (the Files app shows it). Nothing is uploaded: send the file yourself.");
#else
                ImGui::TextWrapped("Saves the recent logs, crash and hang reports, your settings, a system summary and a screenshot "
                                   "in one .zip on the Desktop (or the game's data folder). Nothing is uploaded: send the file yourself.");
#endif
                std::string message = report::BugReportMessage();
                const bool saved = report::GetBugReportState() == report::BugReportState::Saved;
                // One line under the description (the footer has room for no
                // more): a path too long for it gives way to the file's name,
                // or to the reason it failed. The toast has the whole text.
                if (ImGui::CalcTextSize(message.c_str()).x > ImGui::GetContentRegionAvail().x)
                {
#ifdef _WIN32
                    size_t cut = saved ? message.find_last_of("\\/") : message.rfind(": ");
#else
                    size_t cut = saved ? message.rfind('/') : message.rfind(": ");
#endif
                    if (saved && cut == std::string::npos && (cut = message.rfind(": ")) != std::string::npos)
                        cut++;  // iOS: "Saved to the Files app, SpeedBreaker folder: <name>"
                    if (cut != std::string::npos)
                        message = saved ? "Saved: " + message.substr(cut + 1) : "Couldn't save the bug report: " + message.substr(cut + 2);
                }
                if (saved)
                {
                    PushAccentText();
                    ImGui::TextUnformatted(message.c_str());
                    PopAccentText();
                }
                else
                    ImGui::TextDisabled("%s", message.empty() ? " " : message.c_str());
                return;
            }
            if (s_describedTestVibration)
            {
                if (!hid::PlayerOneGamepad())
                    ImGui::TextDisabled("No controller is connected.");
                else if (!settings::GetBool(Id::Vibration))
                    ImGui::TextDisabled("Vibration is off: turn it on to try it.");
                else
                    ImGui::TextDisabled("A rumbles the controller as a hard knock in a race would, at %d%% (Vibration Strength).",
                        int(settings::GetValue(Id::VibrationStrength)));
                return;
            }
            if (s_describedCal)
            {
                if (hid::wheel::Calibrating())
                {
                    const hid::wheel::Step step = hid::wheel::CalibratingStep();
                    const hid::wheel::Candidate c = hid::wheel::Watch();
                    const char* name = hid::wheel::StepName(step);
                    PushAccentText();
                    if (!c.found)
                        ImGui::TextWrapped("%zu of %zu, %s. %s%s", size_t(step) + 1, hid::wheel::kStepCount, name,
                            hid::wheel::StepAsk(step), hid::wheel::StepIsButton(step) ? "." : ", then A to keep it.");
                    else if (hid::wheel::StepIsButton(step))
                        ImGui::TextWrapped("%s: button %d. A, or the same button again, keeps it; another button replaces it.",
                            name, c.button);
                    else
                        ImGui::TextWrapped("%s: axis %d, %+d to %+d, %.0f%% of its travel. A keeps it.", name, c.axis, int(c.rest),
                            int(c.full), double(c.moved) * 100.0);
                    PopAccentText();
                    ImGui::TextDisabled(hid::wheel::StepIsButton(step)
                        ? "D-pad right skips, left goes back, down stops (keeping what's set). Esc stops too."
                        : "D-pad right skips, left goes back; B, Esc or D-pad down stops (keeping what's set).");
                }
                else
                    ImGui::TextWrapped("Teaches the game your wheel: both ends of its turn, each pedal, and a button for "
                                       "every control, one at a time. A keeps what each step saw; the D-pad skips a step "
                                       "or goes back. Only a wheel that comes out wrong needs this.");
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", WheelReadings().c_str());
                ImGui::PopStyleColor();
                return;
            }
            if (WaitingForPad())
            {
                const auto& waitEntry = game::keys::kEntries[size_t(s_padWaitingOp)];
                const char* opLabel = settings::Info(waitEntry.id).label;
                const char* ctxName = [&] {
                    switch (waitEntry.context)
                    {
                    case game::keys::Context::Driving:  return "driving";
                    case game::keys::Context::Hud:      return "HUD";
                    case game::keys::Context::Menu:     return "menu";
                    case game::keys::Context::Camera:   return "car camera";
                    case game::keys::Context::Showcase: return "showcase";
                    case game::keys::Context::WorldMap: return "world map";
                    }
                    return "menu";
                }();
                PushAccentText();
                if (!s_padWaitingSecondary)
                    ImGui::TextWrapped("Press the Xbox 360 input for %s (Primary; swaps with %s actions).", opLabel, ctxName);
                else
                    ImGui::TextWrapped("Press a second Xbox 360 input for %s (Secondary).", opLabel);
                PopAccentText();
                DrawKeyHints({ { "Start", "Cancel" }, { "Esc", "Cancel" } });
                return;
            }
            if (s_describedOp == game::keys::Operation::NextSong && !settings::GetBool(Id::InGameTraxSkip))
            {
                const int activeType = game::controller::DetectedControlType();
                ImGui::TextWrapped("%s", settings::Info(Id::KeyNextSong).description);
                PushAccentText();
                ImGui::TextWrapped("Disabled: turn on \"%s\" in Settings > Fixes to enable and edit this.",
                    settings::Info(Id::InGameTraxSkip).label);
                PopAccentText();
                ImGui::TextDisabled("Original game ignores HUD Next Song (%s) while driving.",
                    PadCtrlLabel(game::keys::PadInputFor(game::keys::Operation::NextSong, activeType)));
                return;
            }
            if (s_describedSlotIsPad && s_describedOp != game::keys::Operation::Count)
            {
                const game::keys::Operation op = s_describedOp;
                const auto& opEntry = game::keys::kEntries[size_t(op)];
                const settings::Option& rowOpt = settings::Info(opEntry.id);
                const pad::Action padAct = game::keys::ControllerActionFor(op);
                const bool isLookBackSec = op == game::keys::Operation::LookBack && s_describedPadSec;
                const bool is27Slot = padAct != pad::Action::Count && (!s_describedPadSec || isLookBackSec);
                const pad::Layout padLayout = pad::StoredLayout();
                const bool customLayoutMap = !pad::IsDefault(padLayout) || !pad::IsSecondaryDefault(pad::StoredSecondaryLayout());
                const int activeType = game::controller::DetectedControlType();
                bool canReset = false;
                ImGui::TextWrapped("%s", rowOpt.description);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                if (s_describedPadSec && !isLookBackSec)
                {
                    const hid::keymap::Control cur = StoredOpPadSecondaryCtrl(op);
                    const std::string also = PadSharedWith(cur, op, true, padLayout, customLayoutMap, activeType);
                    ImGui::TextWrapped("Controller Secondary: %s.%s%s",
                        size_t(cur) < hid::keymap::kControls ? PadCtrlLabel(cur) : "none (optional dual button)",
                        also.empty() ? "" : "  Also: ",
                        also.empty() ? "" : (also + ".").c_str());
                    canReset = cur != hid::keymap::Control::Count;
                }
                else if (is27Slot)
                {
                    const pad::Action targetAct = isLookBackSec ? pad::Action::LookBack2 : padAct;
                    const pad::Input defIn = game::keys::SeedPadLayoutFromControlType(activeType)[size_t(targetAct)];
                    const pad::Input cur = padLayout[size_t(targetAct)];
                    canReset = customLayoutMap && cur != defIn;
                    if (!customLayoutMap)
                    {
                        ImGui::TextWrapped("Controller %s: Control Type %d (changing switches to Custom).",
                            isLookBackSec ? "Secondary" : "Primary", activeType);
                    }
                    else
                    {
                        const hid::keymap::Control curCtrl = game::keys::PadInputFromControllerInput(cur);
                        const std::string also = PadSharedWith(curCtrl, op, isLookBackSec, padLayout, customLayoutMap, activeType);
                        ImGui::TextWrapped("Controller %s: Custom (%s; Control Type %d default: %s).%s%s",
                            isLookBackSec ? "Secondary" : "Primary",
                            pad::Info(cur).label, activeType, pad::Info(defIn).label,
                            also.empty() ? "" : "  Also: ", also.empty() ? "" : (also + ".").c_str());
                    }
                }
                else
                {
                    const hid::keymap::Control storedPrim = StoredOpPadPrimaryCtrl(op);
                    const hid::keymap::Control defCtrl = Non27NativeDefault(op, activeType, customLayoutMap);
                    canReset = storedPrim != hid::keymap::Control::Count;
                    if (!canReset)
                    {
                        if (opEntry.context == game::keys::Context::Menu)
                            ImGui::TextWrapped("Controller Primary: Menu default (%s; changing switches Menus & Shops to Custom).",
                                PadCtrlLabel(defCtrl));
                        else if (opEntry.context == game::keys::Context::Camera)
                            ImGui::TextWrapped("Controller Primary: Car Camera default (%s; changing switches Garage & Showcase to Custom).",
                                PadCtrlLabel(defCtrl));
                        else if (opEntry.context == game::keys::Context::Showcase)
                            ImGui::TextWrapped("Controller Primary: Showcase default (%s; changing switches Garage & Showcase to Custom).",
                                PadCtrlLabel(defCtrl));
                        else if (opEntry.context == game::keys::Context::WorldMap)
                            ImGui::TextWrapped("Controller Primary: World Map default (%s; changing switches World Map to Custom).",
                                PadCtrlLabel(defCtrl));
                        else
                            ImGui::TextWrapped("Controller Primary: Control Type %d (%s; changing switches to Custom).",
                                activeType, PadCtrlLabel(defCtrl));
                    }
                    else
                    {
                        const std::string also = PadSharedWith(storedPrim, op, false, padLayout, customLayoutMap, activeType);
                        ImGui::TextWrapped("Controller Primary: Custom (%s; default: %s).%s%s",
                            PadCtrlLabel(storedPrim), PadCtrlLabel(defCtrl),
                            also.empty() ? "" : "  Also: ", also.empty() ? "" : (also + ".").c_str());
                    }
                }
                ImGui::PopStyleColor();
                if (s_describedPadSec && !isLookBackSec)
                {
                    if (canReset)
                        DrawKeyHints({ { "Enter / A", "Change" }, { "2 / Y", "Clear" }, { "1 / X", "Default" } });
                    else
                        DrawKeyHints({ { "Enter / A", "Set" } });
                }
                else if (!canReset)
                    DrawKeyHints({ { "Enter / A", "Change" } });
                else
                    DrawKeyHints({ { "Enter / A", "Change" }, { "1 / X", "Default" } });
                return;
            }
            if (s_described == Id::Count)
            {
                ImGui::TextDisabled(" ");
                ImGui::TextDisabled(" ");
                return;
            }
            const settings::Option& o = settings::Info(s_described);
            if (o.type == settings::Type::Key)
            {
                const auto& opEntry = game::keys::EntryOf(o.id);
                const settings::Id id1 = opEntry.id;
                const settings::Id id2 = opEntry.id2;
                if (s_waiting == id1 || s_waiting == id2)
                {
                    const char* slotName = s_waiting == id1 ? "Primary" : "Secondary";
                    PushAccentText();
                    if (s_refused != SDL_SCANCODE_UNKNOWN)
                        ImGui::TextWrapped("%s can't be used here. Press another key for %s (%s).",
                            RefusedName(s_refused).c_str(), o.label, slotName);
                    else
                        ImGui::TextWrapped("Press the key for %s (%s).", o.label, slotName);
                    PopAccentText();
                    DrawKeyHints({ { "Shift+Esc", "Cancel" } });
                    return;
                }
                const int activeType = game::controller::DetectedControlType();
                const game::keys::Operation op = opEntry.op;
                const pad::Layout padLayout = pad::StoredLayout();
                const bool customLayoutMap = !pad::IsDefault(padLayout) || !pad::IsSecondaryDefault(pad::StoredSecondaryLayout());
                std::string xboxLabel = PadCtrlLabel(EffectiveOpPadPrimaryCtrl(op, padLayout, customLayoutMap, activeType));
                if (op == game::keys::Operation::LookBack)
                {
                    if (customLayoutMap)
                    {
                        if (padLayout[size_t(pad::Action::LookBack2)] != pad::Input::Count)
                            xboxLabel += std::string(" / ") + PadBadgeLabel(padLayout[size_t(pad::Action::LookBack2)]);
                    }
                    else if (activeType == 1 || activeType == 6)
                        xboxLabel += " / LB";
                }
                else if (const hid::keymap::Control secCtrl = StoredOpPadSecondaryCtrl(op); secCtrl != hid::keymap::Control::Count)
                {
                    xboxLabel += std::string(" / ") + PadCtrlLabel(secCtrl);
                }
                const std::string also = SharedWith(id1, id2, op);
                ImGui::TextWrapped("%s", o.description);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Xbox 360: %s.%s%s", xboxLabel.c_str(),
                    also.empty() ? "" : "  Also: ", also.empty() ? "" : (also + ".").c_str());
                ImGui::PopStyleColor();
                DrawKeyHints({
                    { "Enter", "Set" },
                    { "1", "Default" },
                    { "2", "Clear" },
                });
                return;
            }
            if (const char* reason = DisabledReason(o.id))
            {
                DimmedLine(reason);
                return;
            }
            // The window's own fullscreen button (or the system) changed it for
            // this session; the setting still decides how the game starts.
            if (o.id == Id::Fullscreen && video::FullscreenWindowDiffers() && !settings::EnvOverride(o.id))
            {
                ImGui::TextDisabled("The window is %s for now. The game starts %s, as set here.",
                    video::WindowFullscreen() ? "fullscreen" : "windowed", settings::GetBool(Id::Fullscreen) ? "fullscreen" : "windowed");
                return;
            }
            // Language: what the installed files give the language chosen
            // here (the one this run has, under NFSMW_LANGUAGE), then when
            // it applies.
            if (o.id == Id::GameLanguage)
            {
                const char* env = settings::EnvOverride(o.id);
                const double value = env ? settings::GetValue(o.id) : settings::GetStoredValue(o.id);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", game::language::MenuNote(int32_t(value)).c_str());
                ImGui::PopStyleColor();
                if (env)
                    ImGui::TextDisabled("%s sets this for this run: %s. The choice here is saved for later runs.", env,
                        settings::FormatValue(o.id, value).c_str());
                else if (settings::RestartPending(o.id))
                {
                    PushAccentText();
                    ImGui::TextUnformatted("Takes effect the next time the game starts.");
                    PopAccentText();
                }
                else
                    ImGui::TextDisabled("Changes take effect the next time the game starts.");
                return;
            }
            if (o.id == Id::HdHudMod)
            {
                RestartRow(o, [](double choice) {
                    return choice != 0.0 ? "HD HUD textures" : "Original HUD textures";
                });
                return;
            }
            if (o.id == Id::MainMenuQuit)
            {
                const char* env = settings::EnvOverride(o.id);
                const double choice = env ? settings::GetValue(o.id) : settings::GetStoredValue(o.id);
                const int activeType = game::controller::DetectedControlType();
                ImGui::TextDisabled("Current: %s   |   Trigger: Menus & Shops > Back (%s)",
                    choice != 0.0 ? "Quit enabled." : "Original behavior.",
                    FormatOpBindings(game::keys::Operation::MenuBack, activeType).c_str());
                RowDescription(o);
                RestartApplyLine(o);
                return;
            }
            if (o.id == Id::FixCopSpoilerDamage || o.id == Id::FixTimebug || o.id == Id::FixSpeedCameraSigns)
            {
                RestartRow(o, [](double choice) { return choice != 0.0 ? "Bugfix" : "Original behavior"; });
                return;
            }
            if (o.id == Id::GamepadPrompts || o.id == Id::IntroVideos)
            {
                RestartRow(o);
                return;
            }
            // Black Edition: what it adds, then when it applies (at launch, as
            // Language: the game's flag is set before any of its code runs).
            if (o.id == Id::BlackEdition)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", o.description);
                ImGui::PopStyleColor();
                if (const char* env = settings::EnvOverride(o.id))
                    ImGui::TextDisabled("%s sets this for this run: %s. The choice here is saved for later runs.", env,
                        ValueText(o, settings::GetValue(o.id)).c_str());
                else if (settings::RestartPending(o.id))
                {
                    PushAccentText();
                    ImGui::TextUnformatted("Takes effect the next time the game starts.");
                    PopAccentText();
                }
                else
                    ImGui::TextDisabled("Changes take effect the next time the game starts.");
                return;
            }
            if (o.id == Id::AchievementNotifications || o.id == Id::AchievementSound)
            {
                RowDescription(o);
                if (const char* env = settings::EnvOverride(o.id))
                    ImGui::TextDisabled("%s sets this for this run: %s.", env, ValueText(o, settings::GetValue(o.id)).c_str());
                else if (o.id == Id::AchievementSound && !settings::GetBool(Id::AchievementNotifications))
                    ImGui::TextDisabled("Turn on Notifications to hear the sound.");
                return;
            }
            // 7.1 Speakers: what it does, then (below) what this output is.
            // (Other rows show only the line below: their descriptions have
            // been left out of the help line since the Controls page, PR #12.)
            if (o.id == Id::Speakers71)
                ImGui::TextWrapped("%s", o.description);
            // The experiment's finer scale wins over Screen Resolution's.
            if (float scale = video::PresentScaleOverride(); o.id == Id::PresentScale && scale > 0.0f)
                ImGui::TextDisabled("NFSMW_PRESENT_SCALE sets %.2f for this run.", double(scale));
            else if (const char* env = settings::EnvOverride(o.id))
                ImGui::TextDisabled("%s sets this for this run: %s. The choice here is saved for later runs.", env,
                    ValueText(o, settings::GetValue(o.id)).c_str());
            else if (settings::RestartPending(o.id))
            {
                PushAccentText();
                ImGui::TextUnformatted("Takes effect the next time the game starts.");
                PopAccentText();
            }
            // Low shares: what a controller's motors may not do (the
            // description says it in settings.toml; the menu shows it here,
            // where it matters).
            else if (o.id == Id::VibrationStrength && settings::GetStoredValue(o.id) <= 30)
                ImGui::TextDisabled("At 30%% and below, some controllers' motors don't start for the lightest effects.");
            // Per-object blur says what it is and costs, and its shutter which
            // choice suits which frame rate (the descriptions are in settings.toml).
            else if (o.id == Id::MotionBlur && settings::GetInt(o.id) == settings::kMotionBlurPerObject)
                ImGui::TextDisabled("Experimental: blurs each car along its own movement. Costs a slow graphics chip some speed.");
            else if (o.id == Id::MotionBlurShutter)
                ImGui::TextDisabled("Short suits 60 fps. Long gives stronger trails, for 30 fps.");
            else if (o.id == Id::SmoothMotion && settings::GetBool(o.id) && video::FrameRate() == 30)
                ImGui::TextDisabled("Off while the game runs at 30 fps (Frame Rate).");
            else if (o.id == Id::SmoothMotion && settings::GetBool(o.id) && !video::HfrOffered())
                ImGui::TextDisabled("This screen shows 60 pictures a second: nothing to add here.");
            else if (o.id == Id::Hdr || o.id == Id::HdrFormat || o.id == Id::HdrStrength || o.id == Id::HdrPaperWhite)
                ImGui::TextDisabled("In use: %s.", video::HdrStatus());
            // What this output is, so a 7.1 owner can tell it applies.
            else if (o.id == Id::Speakers71)
            {
                const int channels = apu::OutputChannels();
                if (apu::SurroundOnBothPairs())
                    ImGui::TextDisabled("In use: 7.1, the surround channels on both pairs.");
                else if (channels == 8)
                    ImGui::TextDisabled("This output is 7.1 (8 channels).%s",
                        settings::GetBool(o.id) ? "" : " Off: one of its surround pairs is silent.");
                else if (channels > 0)
                    ImGui::TextDisabled("This output has %d channel%s, not 7.1: nothing changes here.", channels, channels == 1 ? "" : "s");
                else
                    ImGui::TextDisabled("No sound output.");
            }
            else if (o.apply == settings::Apply::Restart)
                ImGui::TextDisabled("Changes take effect the next time the game starts.");
            else if (std::string note = o.id == Id::FrameRate ? video::AutoFrameRateNote() : std::string(); !note.empty())
                ImGui::TextDisabled("%s", note.c_str());  // what Auto runs at now
            else if (o.id == Id::HideEsrbDisclaimer || o.id == Id::HideXboxLiveEntry)
            {
                ImGui::TextDisabled("Current: %s", settings::GetBool(o.id) ? "Hidden." : "Shown.");
                RowDescription(o);
            }
            else if (o.id == Id::InGameTraxSkip)
            {
                const int activeType = game::controller::DetectedControlType();
                ImGui::TextDisabled("Current: %s", settings::GetBool(o.id) ? "Allow skip." : "Original behavior.");
                RowDescription(o);
                ImGui::TextDisabled("Active — Race skip: %s  |  Standings: %s  |  Next Song: %s",
                    FormatOpBindings(game::keys::Operation::Engage, activeType).c_str(),
                    FormatOpBindings(game::keys::Operation::Blacklist, activeType).c_str(),
                    FormatOpBindings(game::keys::Operation::NextSong, activeType).c_str());
            }
            else if (o.id == Id::PercentComplete1Lap)
            {
                ImGui::TextDisabled("Current: %s", settings::GetBool(o.id) ? "Percent complete." : "Original behavior.");
                RowDescription(o);
            }
            else if (o.id == Id::FixBustedScenes || o.id == Id::FixLeaderboardRefresh
                || o.id == Id::FixPursuitCrashes || o.id == Id::FixStuckWeather || o.id == Id::FixBusDepotGlass)
            {
                ImGui::TextDisabled("Current: %s", settings::GetBool(o.id) ? "Bugfix." : "Original behavior.");
                RowDescription(o);
            }
            else if (o.id == Id::Subtitles || o.id == Id::MirrorInChaseCams
                || o.id == Id::TipsOnLoadscreens)
            {
                ImGui::TextDisabled("Current: %s.", ValueText(o, settings::GetValue(o.id)).c_str());
                RowDescription(o);
            }
            // The wheel the page is about - and, for the two rows that need
            // its motors, whether this system can drive them at all (on a Mac
            // only the wheels SDL's own Logitech driver takes: hid/wheel.h).
            else if (o.category == Category::Wheel)
            {
                const std::string name = hid::wheel::Name();
                if ((o.id == Id::ForceFeedback || o.id == Id::CenteringForce) && !hid::wheel::HasForceFeedback())
                    DimmedLine(((name.empty() ? "This wheel" : name) + ": this system can't drive its motors, so this does nothing. "
                                "Steering, the pedals and the buttons all work.").c_str());
                else if (!name.empty())
                    ImGui::TextDisabled("%s is connected.", name.c_str());
                else
                    ImGui::TextDisabled(" ");
            }
            else
                ImGui::TextDisabled(" ");
        }
    }

    void DrawSettings()
    {
        float s = Scale();
        ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImVec2 size(std::min(viewport->WorkSize.x - 2 * kSpaceL * s, 860.0f * s), std::min(viewport->WorkSize.y - 2 * kSpaceL * s, 600.0f * s));
        ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(size, ImGuiCond_Always);
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar;
        // Keep the focus (a click or a touchscreen tap outside the panel
        // would leave the D-pad nothing to move).
        if (s_opened || !ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow))
            ImGui::SetNextWindowFocus();
        if (s_opened)
        {
            s_opened = false;
            s_focusFirstRow = true;
        }
        if (!ImGui::Begin("Settings", nullptr, flags))
        {
            ImGui::End();
            return;
        }

#if defined(__APPLE__) && TARGET_OS_IOS
        // No F1 key to speak of: the controller's chord (its Back and Start
        // are View and Menu on an Xbox pad), or touch.
        TitleText("Settings", "View + Menu on a controller, or tap with three fingers");
#elif defined(__APPLE__)
        TitleText("Settings", "F1 or Cmd+, / Back + Start");
#elif defined(__ANDROID__)
        // A phone: touch, or the controller's chord (as ui/menu_hint.h words
        // it there). F1 works too, but a phone rarely has a keyboard.
        TitleText("Settings", "Tap with three fingers, or Back + Start on a controller");
#else
        TitleText("Settings", "F1 / Back + Start");
#endif

        if (s_padTaken)
            s_padTaken &= PadInputsHeld(true);

        // Pages: LB or RB (and Q or E, on a keyboard), wrapping round.
        const bool dialog = ImGui::IsPopupOpen("reset") || UpdateDialogOpen() || AchievementsPanelOpen()
            || DownloadDialogOpen() || QuitPromptOpen();
        if (int delta = dialog ? 0 : PageDelta())
        {
            Category next = s_category;
            do
                next = Category((int(next) + delta + kCategories) % kCategories);
            while (!PageShown(next));
            s_category = next;
            s_tabPending = true;
            s_focusFirstRow = true;
            s_slotRow = -1;
            s_slot = 2;
        }
        if (!PageShown(s_category))  // the keyboard, or the wheel, went away while on its page
        {
            s_category = Category::Input;
            s_tabPending = true;
            s_focusFirstRow = true;
        }
        // X on the Controls page is the rows' (KeyRow: the row's default
        // keys). To ImGui it is also the window-switching key: a press
        // starts the toggle and the release moves the cursor to the root
        // window. Owning the key while the page shows keeps that off; the
        // rows' IsKeyPressed, which accepts any owner, still sees it.
        if (s_category == Category::Controls)
            ImGui::SetKeyOwner(ImGuiKey_GamepadFaceLeft, ImHashStr("controls-x"));
        s_described = Id::Count;
        s_describedOp = game::keys::Operation::Count;
        s_describedSlotIsPad = false;
        s_describedPadSec = false;
        s_describedBugReport = false;
        s_describedTestVibration = false;
        s_describedUpdate = false;
        s_describedGoBack = false;
        s_describedCal = false;
        if (s_waiting != Id::Count && settings::Info(s_waiting).category != s_category)
            EndWait();
        if (WaitingForPad() && s_category != Category::Controls)
            EndPadWait();
        if (hid::wheel::Calibrating() && s_category != Category::Wheel)
            CancelCalibrate();  // the page has gone (or the wheel has)
        // While waiting for a controller button (or until it is released),
        // own gamepad navigation keys so ImGui doesn't move focus or close the menu.
        if (WaitingForPad() || s_padTaken != 0)
            for (ImGuiKey key : { ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight,
                     ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight,
                     ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceRight, ImGuiKey_GamepadFaceLeft, ImGuiKey_GamepadFaceUp,
                     ImGuiKey_GamepadL1, ImGuiKey_GamepadR1, ImGuiKey_GamepadL2, ImGuiKey_GamepadR2,
                     ImGuiKey_GamepadL3, ImGuiKey_GamepadR3, ImGuiKey_GamepadBack, ImGuiKey_GamepadStart,
                     ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Escape })
                ImGui::SetKeyOwner(key, ImHashStr("controls-pad"));
        // While Calibrate runs, the keys that move around and pick rows are
        // its own (CalibrateRow reads them; IsKeyPressed accepts any owner):
        // the cursor stays on its row and A can't change another on the way.
        if (hid::wheel::Calibrating())
            for (ImGuiKey key : { ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight,
                     ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_GamepadFaceDown,
                     ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space })
                ImGui::SetKeyOwner(key, ImHashStr("wheel-calibrate"));
        s_achHelp = AchRow::None;
        // For the B check at the end: B's nav cancel (in ImGui's NewFrame,
        // before this) takes the waiting row's focus, and KeyRow then ends
        // the wait before that check could see it.
        const bool wasWaiting = s_waiting != Id::Count;
        const bool padWasWaiting = WaitingForPad();
        // Stretch the tabs to fill the bar.
        float tabPadding = ImGui::GetStyle().FramePadding.x;
        {
            float names = 0.0f;
            int tabs = 0;
            for (int c = 0; c < kCategories; c++)
                if (PageShown(Category(c)))
                {
                    names += ImGui::CalcTextSize(settings::CategoryName(Category(c))).x;
                    tabs++;
                }
            if (tabs > 0)
            {
                // tab = name + padding*2 + 1px, see TabItemCalcSize
                float room = ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemInnerSpacing.x * (tabs - 1) - names - tabs;
                // Leave room for the full Achievements label when Mods or Wheel is visible.
                const float minPadding = PageShown(Category::Achievements) ? 2.0f : 8.0f;
                tabPadding = std::max(std::floor(room / (2 * tabs)), minPadding * s);
            }
        }
        // BeginTabBar keeps its own copy of the padding for the labels, so it needs it too
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(tabPadding, ImGui::GetStyle().FramePadding.y));
        const bool tabBar = ImGui::BeginTabBar("pages", ImGuiTabBarFlags_NoTooltip);
        ImGui::PopStyleVar();
        if (tabBar)
        {
            for (int c = 0; c < kCategories; c++)
            {
                Category category = Category(c);
                if (!PageShown(category))
                    continue;
                ImGuiTabItemFlags tabFlags = (s_tabPending && category == s_category) ? ImGuiTabItemFlags_SetSelected : 0;
                ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(tabPadding, ImGui::GetStyle().FramePadding.y));
                bool open = ImGui::BeginTabItem(settings::CategoryName(category), nullptr, tabFlags);
                ImGui::PopStyleVar(); // tabs only, not the page
                ImGui::PopItemFlag();
                if (!open)
                    continue;
                if (!s_tabPending && category != s_category)
                {
                    s_category = category;  // clicked
                    s_focusFirstRow = true;
                    s_slotRow = -1;
                    s_slot = 2;
                }
                if (category == s_category)
                    s_tabPending = false;
                // Only once the page shown is the one chosen: the frame after
                // LB/RB still draws the old page.
                bool focusFirst = s_focusFirstRow && category == s_category;
                if (focusFirst)
                    s_focusFirstRow = false;

                float footer = ImGui::GetTextLineHeightWithSpacing() * 4.0f + ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 3;
                // A row's highlight reaches half an item spacing past the
                // row (Selectable pads itself to meet its neighbours), and
                // its focus outline a pixel or so further: so past the first
                // and last rows too, where the list's edge cut it. The list
                // keeps room for it, and starts that much higher so the rows
                // stay where they were.
                const ImVec2 cellPadding(category == Category::Controls ? kSpaceS * s : kSpaceM * s, 2.0f * s);
                const float overhang = std::ceil(std::max(0.0f, ImGui::GetStyle().ItemSpacing.y * 0.5f - cellPadding.y + s));
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() - overhang);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, overhang));
                if (focusFirst)
                    ImGui::SetNextWindowScroll(ImVec2(-1.0f, 0.0f));
                bool rows = ImGui::BeginChild("rows", ImVec2(0, -footer),
                    ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding);
                ImGui::PopStyleVar();
                if (rows)
                {
                    float valueWidth = 0.0f;
                    if (category == Category::Controls)
                        valueWidth = 2 * KeyCellWidth() + KeyCellGap();
                    else
                    {
                        for (const auto& o : settings::Options())
                            if (o.category == category && Shown(o))
                                valueWidth = std::max(valueWidth, ValueWidth(o));
                        if (category == Category::Advanced)
                            for (const char* text : { "Saving...", "Checking...", "Couldn't check (offline)", UpdateRowValue() })
                                valueWidth = std::max(valueWidth, ImGui::CalcTextSize(text).x);
                        if (category == Category::Input)
                            for (const char* text : { "Start", "Rumbling..." })
                                valueWidth = std::max(valueWidth, ImGui::CalcTextSize(text).x);
                        if (category == Category::Wheel)
                            for (const char* text : { "Start", "17/17" })
                                valueWidth = std::max(valueWidth, ImGui::CalcTextSize(text).x);
                        if (category == Category::Achievements)
                            for (const char* text : { "Sync", "Press again", "Reset", "15 / 15" })
                                valueWidth = std::max(valueWidth, ImGui::CalcTextSize(text).x);
                        valueWidth += 2 * kSpaceM * s;
                    }
                    float arrow = ImGui::GetFrameHeight();
                    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, cellPadding);
                    if (category == Category::Controls)
                    {
                        const int activeType = game::controller::DetectedControlType();
                        const pad::Layout padLayout = pad::StoredLayout();
                        const pad::SecondaryLayout secLayout = pad::StoredSecondaryLayout();
                        const bool customLayoutMap = !pad::IsDefault(padLayout) || !pad::IsSecondaryDefault(secLayout);
                        const bool padCustom = customLayoutMap || game::keys::HasExtraDrivingPrimary() || game::keys::HasExtraDrivingSecondary();
                        const bool menuCustom = game::keys::HasMenuPadCustom();
                        const bool garageCustom = game::keys::HasCameraPadCustom();
                        const bool worldMapCustom = game::keys::HasWorldMapPadCustom();
                        const std::string typeNote = padCustom
                            ? std::string("Custom")
                            : std::format("Control Type {}", activeType);
                        const float padCellWidth = PadCellWidth();
                        const float badgeColWidth = PadColumnWidth(padCellWidth);
                        if (ImGui::BeginTable("controls_ops", 3))
                        {
                            ImGui::TableSetupColumn("operation", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableSetupColumn("xbox", ImGuiTableColumnFlags_WidthFixed, badgeColWidth);
                            ImGui::TableSetupColumn("keys", ImGuiTableColumnFlags_WidthFixed, valueWidth);
                            bool firstRowFocused = false;
                            auto drawRows = [&](auto&& pred) {
                                for (const auto& e : game::keys::kEntries)
                                {
                                    if (!pred(e.context))
                                        continue;
                                    const pad::Action padAction = game::keys::ControllerActionFor(e.op);
                                    const bool padEditable = game::keys::HasPadControl(e.op);
                                    const hid::keymap::Control padIn1 = EffectiveOpPadPrimaryCtrl(e.op, padLayout, customLayoutMap, activeType);
                                    const char* padText1 = PadCtrlLabel(padIn1);
                                    const ImU32 color1 = XboxBadgeColor(padIn1);

                                    const char* padText2 = kNoKey;
                                    ImU32 color2 = IM_COL32(0xB4, 0xBA, 0xC4, 0xFF);
                                    bool dimmed2 = true;
                                    if (e.op == game::keys::Operation::LookBack)
                                    {
                                        if (customLayoutMap)
                                        {
                                            const pad::Input lbIn = padLayout[size_t(pad::Action::LookBack2)];
                                            padText2 = PadBadgeLabel(lbIn);
                                            color2 = XboxBadgeColor(game::keys::PadInputFromControllerInput(lbIn));
                                            dimmed2 = lbIn == pad::Input::Count;
                                        }
                                        else if (activeType == 1 || activeType == 6)
                                        {
                                            padText2 = "LB";
                                            color2 = XboxBadgeColor(hid::keymap::Control::LB);
                                            dimmed2 = false;
                                        }
                                    }
                                    else
                                    {
                                        const hid::keymap::Control secCtrl = StoredOpPadSecondaryCtrl(e.op);
                                        if (secCtrl != hid::keymap::Control::Count)
                                        {
                                            padText2 = PadCtrlLabel(secCtrl);
                                            color2 = XboxBadgeColor(secCtrl);
                                            dimmed2 = false;
                                        }
                                    }

                                    const bool rowDisabled = e.op == game::keys::Operation::NextSong
                                        && !settings::GetBool(Id::InGameTraxSkip);
                                    ControlsRow(settings::Info(e.id).label, e.id, e.id2, e.op, padAction,
                                        padText1, color1, !padEditable,
                                        padText2, color2, !padEditable || dimmed2,
                                        padLayout, customLayoutMap, activeType, padCellWidth, badgeColWidth, valueWidth, focusFirst,
                                        e.op == game::keys::Operation::Accelerate ? &firstRowFocused : nullptr, rowDisabled);
                                    focusFirst = false;
                                }
                            };
                            ControlsHeading("Driving & HUD", typeNote.c_str(), padCellWidth,
                                badgeColWidth, valueWidth, true, 0, padCustom);
                            drawRows([](game::keys::Context c) {
                                return c == game::keys::Context::Driving || c == game::keys::Context::Hud;
                            });
                            ControlsHeading("Menus & Shops", menuCustom ? "Custom" : nullptr,
                                padCellWidth, badgeColWidth, valueWidth, false, 0, menuCustom);
                            drawRows([](game::keys::Context c) { return c == game::keys::Context::Menu; });
                            ControlsHeading("Garage & Showcase", garageCustom ? "Custom" : nullptr,
                                padCellWidth, badgeColWidth, valueWidth, false, 0, garageCustom);
                            drawRows([](game::keys::Context c) {
                                return c == game::keys::Context::Camera || c == game::keys::Context::Showcase;
                            });
                            ControlsHeading("World Map", worldMapCustom ? "Custom" : nullptr,
                                padCellWidth, badgeColWidth, valueWidth, false, 0, worldMapCustom);
                            drawRows([](game::keys::Context c) { return c == game::keys::Context::WorldMap; });
                            ImGui::EndTable();
                            const bool navUp = ImGui::IsKeyPressed(ImGuiKey_UpArrow, false)
                                || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp, false)
                                || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, false);
                            if (firstRowFocused && (!s_controlsTopFocused || navUp))
                                ImGui::SetScrollY(0.0f);
                            s_controlsTopFocused = firstRowFocused;
                        }
                    }
                    else if (ImGui::BeginTable("options", 2))
                    {
                        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthFixed, valueWidth + arrow * 2 + ValueInset());
                        for (Id id : settings::MenuOrder())
                            if (const auto& o = settings::Info(id); o.category == category && Shown(o) && o.id != Id::UpdateCheck)
                            {
                                OptionRow(o, valueWidth, focusFirst);
                                focusFirst = false;
                            }
                        if (category == Category::Input)
                            TestVibrationRow(valueWidth);
                        if (category == Category::Wheel)
                            CalibrateRow(valueWidth);
                        if (category == Category::Achievements)
                            AchievementRows(valueWidth);
                        if (category == Category::Advanced)
                        {
                            BugReportRow(valueWidth);
                            // Check for Updates and the startup check's switch under
                            // it, where there is one (not Android's beta).
                            if (Shown(settings::Info(Id::UpdateCheck)))
                            {
                                UpdateRow(valueWidth);
                                OptionRow(settings::Info(Id::UpdateCheck), valueWidth, false);
                                GoBackRow(valueWidth);
                            }
                        }
                        ImGui::EndTable();
                    }
                    ImGui::PopStyleVar();
                    // Which build this is, for bug reports by hand: under
                    // the rows, lined up with their labels.
                    if (category == Category::Advanced)
                    {
                        ImGui::Spacing();
                        ImGui::Indent(LabelInset());
                        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - LabelInset());
                        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                        ImGui::TextWrapped("SpeedBreaker %s", report::BuildString());
                        // GPL-3.0 section 5(d): the interface shows the
                        // legal notices (NOTICE, THIRD_PARTY_NOTICES.md).
                        ImGui::TextWrapped("Copyright (C) 2026 project(u) and SpeedBreaker contributors. Free software under the "
                                           "GPL-3.0-or-later, with no warranty; third-party licenses come with the game. Not affiliated "
                                           "with Electronic Arts or Valve.");
                        ImGui::PopStyleColor();
                        ImGui::PopTextWrapPos();
                        ImGui::Unindent(LabelInset());
                    }
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }

        if (s_achHelp != s_achArmed || s_category != Category::Achievements || dialog)
            s_achArmed = AchRow::None;
        ImGui::Separator();
        HelpLine();

        // Buttons (the help above runs to up to four lines).
        ButtonRowAtBottom();
        bool anyChanged = false;
        // The Wheel page's pedal axes are hidden options, and Reset page
        // does put them back, so they count as a change of the page.
        const bool hiddenCounts = s_category == Category::Wheel || s_category == Category::Controls;
        for (const auto& o : settings::Options())
            if (o.category == s_category && (Shown(o) || (o.hidden && (s_category == Category::Wheel || IsPadOption(o.id)))) && !settings::IsDefault(o.id))
                anyChanged = true;
        // A newer version (update/updater.h): first, so Down from the rows
        // lands on it.
        if (const std::string update = update::FooterLabel(); !update.empty())
        {
            PushAccentText();
            const bool pressed = ImGui::Button(update.c_str());
            PopAccentText();
            if (pressed)
                ShowUpdateDialog();
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(!anyChanged);
        if (ImGui::Button("Reset page"))
            ImGui::OpenPopup("reset");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Close"))
            CloseSettings();
#if SB_QUIT_GAME
        // Last, after Close: Down from the rows lands on the footer's first
        // button, so Quit Game takes a Right more, and then asks.
        ImGui::SameLine();
        if (ImGui::Button("Quit Game") && s_quit.Choose() == quit::Outcome::Asking)
        {
            fprintf(stderr, "[ui] Quit Game: asking\n");
            ImGui::OpenPopup(kQuitPopup);
        }
#endif
        ImGui::SameLine();
        {
            const auto controlsLegendRow = []() {
                if (WaitingForPad())
                    return ui::controls::Row::ControllerWaiting;
                if (s_describedSlotIsPad)
                    return s_describedPadSec
                        ? ui::controls::Row::ControllerSecondary
                        : ui::controls::Row::Controller;
                return ui::controls::Row::Keyboard;
            };
            const bool controlsRowLocked = (s_describedSlotIsPad
                    && s_describedOp != game::keys::Operation::Count
                    && !game::keys::HasPadControl(s_describedOp))
                || (s_describedOp == game::keys::Operation::NextSong && !settings::GetBool(Id::InGameTraxSkip));
            const char* legend = s_category == Category::Controls
                ? (controlsRowLocked ? "Q E / LB RB: page   B: close" : ui::controls::Legend(controlsLegendRow()))
                : "D-pad: choose, change   Q E / LB RB: page   B: close";
            for (const char* shorter : { "Q E / LB RB: page   B: close", "B: close" })
                if (ImGui::GetCursorPosX() + ImGui::CalcTextSize(legend).x > ImGui::GetWindowContentRegionMax().x)
                    legend = shorter;
            float w = ImGui::CalcTextSize(legend).x;
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - w));
            ImGui::TextDisabled("%s", legend);
        }

        bool popup = false;  // a dialog has the input: B is its, not the menu's
        if (ImGui::BeginPopupModal("reset", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar))
        {
            popup = true;
            ImGui::Text("Reset every %s setting to its default?", settings::CategoryName(s_category));
            ImGui::Spacing();
            if (ImGui::Button("Reset"))
            {
                for (const auto& o : settings::Options())
                    if (o.category == s_category && (Shown(o) || (o.hidden && IsPadOption(o.id))))
                    {
                        double from = settings::GetStoredValue(o.id);
                        LogChange(o, from, settings::Reset(o.id));
                    }
                if (s_category == Category::Controls)
                {
                    EndWait();
                    EndPadWait();
                }
                // The pedals' axes are hidden options: the loop above
                // leaves them, so the wheel puts them back itself.
                if (s_category == Category::Wheel)
                {
                    CancelCalibrate();
                    hid::wheel::ResetAxes();
                    fprintf(stderr, "[settings] menu: calibrate: back to the device's own axes\n");
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::SetItemDefaultFocus();
            ImGui::EndPopup();
        }
        if (DrawUpdateDialog())
            popup = true;
        if (DrawDownloadDialog())
            popup = true;
        if (DrawAchievementsPanel())
            popup = true;
#if SB_QUIT_GAME
        if (DrawQuitPrompt())
            popup = true;
#endif
        // B (or Esc) closes the menu; while a Controls row was waiting for
        // a key at the top of this frame it ends the wait instead (the
        // cursor goes with it, as after the Reset dialog: the next D-pad
        // press brings it back). The Esc key itself never gets here then:
        // SettingsMenuTakesKey took its press.
        if (!popup && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() &&
            (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        {
            if (wasWaiting)
                EndWait();
            else if (padWasWaiting)
                EndPadWait();
            else if (hid::wheel::Calibrating())
                CancelCalibrate();  // wheel.cpp logs where it stopped
            else
                CloseSettings();
        }
        ImGui::End();
    }

    void ResetSettingsMenu()
    {
        s_opened = true;
        s_category = Category::Display;
        s_tabPending = true;
        s_focusFirstRow = true;
        s_controlsTopFocused = false;
        EndWait();  // a wait the menu was closed under is over
        EndPadWait();
        CancelCalibrate();  // ...and so is a step it was asking for
        s_takenKey = SDL_SCANCODE_UNKNOWN;
        s_takenShift = SDL_SCANCODE_UNKNOWN;
        s_padHeld = 0;
        s_padTaken = 0;
        s_slotRow = -1;
        s_slot = 2;
        // A dialog the menu was closed under (Start or Back alone closes it
        // from anywhere) doesn't come back with it.
        if (ImGuiContext* g = ImGui::GetCurrentContext(); g && g->OpenPopupStack.Size > 0)
            ImGui::ClosePopupToLevel(0, false);
        ForgetUpdateDialog();
        ForgetDownloadDialog();
        s_achArmed = AchRow::None;
        ForgetAchievementsPanel();
    }

    bool SettingsMenuTakesKey(const SDL_KeyboardEvent& key)
    {
        // A Shift pressed for a Shift+combo (such as Shift+Esc to cancel) or
        // absorbed with another key stays out of ImGui until its release.
        if (s_takenShift != SDL_SCANCODE_UNKNOWN && key.scancode == s_takenShift)
        {
            if (!key.down)
                s_takenShift = SDL_SCANCODE_UNKNOWN;
            if (!key.down || key.repeat)
                return true;
            s_takenShift = SDL_SCANCODE_UNKNOWN;
        }
        // The key a wait took or refused stays down a moment longer. ImGui never saw
        // it go down, so its OS repeats would read as fresh presses (Enter
        // would start a new wait, an arrow would move the cursor): they and
        // its release stay out of ImGui too.
        if (s_takenKey != SDL_SCANCODE_UNKNOWN && key.scancode == s_takenKey)
        {
            if (!key.down)
                s_takenKey = SDL_SCANCODE_UNKNOWN;
            if (!key.down || key.repeat)
                return true;
            s_takenKey = SDL_SCANCODE_UNKNOWN;  // pressed anew: its release went by unseen
        }
        if (s_waiting == Id::Count)
            return false;
        const settings::Option& o = settings::Info(s_waiting);
        if (!key.down)
        {
            if (s_pendingShift != SDL_SCANCODE_UNKNOWN && key.scancode == s_pendingShift)
            {
                s_pendingShift = SDL_SCANCODE_UNKNOWN;
                double from = settings::GetStoredValue(o.id);
                LogChange(o, from, settings::Set(o.id, double(key.scancode)));
                EndWait();
                return true;
            }
            return false;
        }
        if (key.repeat)
            return key.scancode == s_pendingShift;
        if (IsShiftScancode(key.scancode))
        {
            if (key.mod & SDL_KMOD_GUI)
            {
                s_takenKey = key.scancode;
                s_refused = key.scancode;
                fprintf(stderr, "[settings] menu: %s.%s: %s can't be used\n", o.table, o.key, RefusedName(key.scancode).c_str());
                return true;
            }
            if (s_pendingShift != SDL_SCANCODE_UNKNOWN && s_pendingShift != key.scancode)
                s_takenShift = s_pendingShift;
            s_pendingShift = key.scancode;
            return true;
        }
        if (s_pendingShift != SDL_SCANCODE_UNKNOWN)
        {
            s_takenShift = s_pendingShift;
            s_pendingShift = SDL_SCANCODE_UNKNOWN;
        }
        s_takenKey = key.scancode;
        if (key.scancode == SDL_SCANCODE_ESCAPE && (s_takenShift != SDL_SCANCODE_UNKNOWN || (key.mod & SDL_KMOD_SHIFT)))
        {
            fprintf(stderr, "[settings] menu: %s.%s: no new key (Shift+Esc)\n", o.table, o.key);
            EndWait();
            return true;
        }
        // Not a key of the table (Cmd / Windows, F1, the media keys), or a
        // key pressed with Cmd / Windows held: the wait goes on and the help
        // line says so. (Cmd+, still closes the menu on a Mac: ProcessEvent's
        // toggle sees the comma before this does; the Cmd press before it
        // lands here and is refused.) Its repeats and release stay out of
        // ImGui like a taken key's: s_takenKey is already set. Note: Esc alone
        // is known and binds normally; Shift+Esc cancels above.
        if (key.scancode == SDL_SCANCODE_UNKNOWN || !settings::keynames::Known(uint16_t(key.scancode)) || (key.mod & SDL_KMOD_GUI))
        {
            s_refused = key.scancode;
            fprintf(stderr, "[settings] menu: %s.%s: %s can't be used\n", o.table, o.key, RefusedName(key.scancode).c_str());
            return true;
        }
        double from = settings::GetStoredValue(o.id);
        LogChange(o, from, settings::Set(o.id, double(key.scancode)));
        EndWait();
        return true;
    }

    bool SettingsMenuWaitsForPad()
    {
        return WaitingForPad();
    }

    void ForgetQuitPrompt()
    {
#if SB_QUIT_GAME
        if (s_quit.Dismiss() == quit::Outcome::Cancelled)
            fprintf(stderr, "[ui] Quit Game: cancelled (the menu closed)\n");
#endif
    }
}
