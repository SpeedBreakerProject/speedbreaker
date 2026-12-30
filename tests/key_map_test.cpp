// Tests for hid/key_map.h and game/controller_keys.h: Xbox 360 primitives,
// collection hashes, and exhaustive checking of all 51 operations across all
// 10 Xbox 360 Control Types (`Driving`, `HUD`, `Menu`, `Camera`, `Showcase`, `WorldMap`),
// menu-screen routing, context isolation, non-#27 overrides, #27 seeding, and Merge. Header only; from the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/key_map_test.cpp -o build/key_map_test && build/key_map_test
#include <game/controller_keys.h>
#include <hid/key_map.h>

#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <set>
#include <string_view>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace game::keys;
namespace km = hid::keymap;

static km::Resolved Press(std::initializer_list<Operation> held, int controlType, Context ctx)
{
    bool down[kOperations] = {};
    for (Operation op : held)
        down[size_t(op)] = true;
    return Resolve(controlType, ctx, down);
}

static bool NoAxis(const km::Resolved& r)
{
    for (size_t a = 0; a < size_t(km::Axis::Count); a++)
        if (r.axisSet[a] || r.axis[a] != 0.0f)
            return false;
    return true;
}

static km::Control ExpectedPadInput(Operation op, int controlType)
{
    const bool dpad = controlType >= 6;
    const int cfg = dpad ? (controlType - 6) : (controlType - 1);
    using C = km::Control;
    switch (op)
    {
    case Operation::Accelerate:
        return cfg == 4 ? C::RightStickUp : cfg == 1 ? C::A : C::RightTrigger;
    case Operation::Brake:
        return cfg == 4 ? C::RightStickDown : cfg == 1 ? C::X : C::LeftTrigger;
    case Operation::SteerLeft:    return dpad ? C::DpadLeft : C::LeftStickLeft;
    case Operation::SteerRight:   return dpad ? C::DpadRight : C::LeftStickRight;
    case Operation::Ebrake:       return cfg == 0 ? C::A : cfg == 4 ? C::LeftTrigger : C::B;
    case Operation::Nitrous:      return cfg == 0 ? C::B : cfg == 2 ? C::RB : cfg == 3 ? C::A : C::RightTrigger;
    case Operation::Speedbreaker:
        return cfg == 0 ? C::X : cfg == 1 ? C::LeftTrigger : cfg == 2 ? C::LB :
               cfg == 3 ? C::RB : C::RightStickClick;
    case Operation::ShiftUp:
        if (cfg == 1 || cfg == 4) return C::RB;
        if (cfg == 3) return C::Y;
        return C::RightStickUp;
    case Operation::ShiftDown:
        if (cfg == 1 || cfg == 4) return C::LB;
        if (cfg == 3) return C::X;
        return C::RightStickDown;
    case Operation::Camera:       return cfg == 0 ? C::RB : (cfg == 1 || cfg == 3) ? C::RightStickClick : C::Y;
    case Operation::LookBack:     return cfg == 2 ? C::X : cfg == 3 ? C::LB : cfg == 4 ? C::A : C::Y;
    case Operation::Reset:        return C::Back;
    case Operation::Pause:        return C::Start;
    case Operation::Engage:       return dpad ? C::LeftStickUp : C::DpadUp;
    case Operation::WorldMap:     return dpad ? C::LeftStickLeft : C::DpadLeft;
    case Operation::Sms:          return dpad ? C::LeftStickRight : C::DpadRight;
    case Operation::Blacklist:    return dpad ? C::LeftStickDown : C::DpadDown;
    case Operation::NextSong:     return C::LeftStickClick;
    case Operation::SkipCutscene: return C::A;
    case Operation::MenuUp:         return C::DpadUp;
    case Operation::MenuDown:       return C::DpadDown;
    case Operation::MenuLeft:       return C::DpadLeft;
    case Operation::MenuRight:      return C::DpadRight;
    case Operation::MenuAccept:     return C::A;
    case Operation::MenuBack:       return C::B;
    case Operation::MenuStart:      return C::Start;
    case Operation::MenuTabPrev:    return C::LeftTrigger;
    case Operation::MenuTabNext:    return C::RightTrigger;
    case Operation::MenuPrevTab:    return C::LB;
    case Operation::MenuNextTab:    return C::RB;
    case Operation::MenuActionX:    return C::X;
    case Operation::MenuOptionY:    return C::Y;
    case Operation::MenuTrax:       return C::LeftStickClick;
    case Operation::MenuExtraRS:    return C::RightStickClick;
    case Operation::CarCamUp:       return C::RightStickUp;
    case Operation::CarCamDown:     return C::RightStickDown;
    case Operation::CarCamLeft:     return C::RightStickLeft;
    case Operation::CarCamRight:    return C::RightStickRight;
    case Operation::ShowcaseZoomIn: return C::RightTrigger;
    case Operation::ShowcaseZoomOut:return C::LeftTrigger;
    case Operation::MapCursorUp:    return C::RightStickUp;
    case Operation::MapCursorDown:  return C::RightStickDown;
    case Operation::MapCursorLeft:  return C::RightStickLeft;
    case Operation::MapCursorRight: return C::RightStickRight;
    case Operation::MapPrevTab:     return C::DpadLeft;
    case Operation::MapNextTab:     return C::DpadRight;
    case Operation::MapZoomIn:      return C::RightTrigger;
    case Operation::MapZoomOut:     return C::LeftTrigger;
    case Operation::MapGps:         return C::A;
    case Operation::MapIcons:       return C::X;
    case Operation::MapBack:        return C::B;
    case Operation::Count:          break;
    }
    return C::Count;
}

int main()
{
    // Generic hid::keymap primitives stay self-contained and match XInput bits.
    CHECK(km::kControls == 24, "%zu controls", km::kControls);
    for (size_t i = 0; i < km::kControls; i++)
    {
        CHECK(size_t(km::kControlTable[i].control) == i, "control %zu in order", i);
        CHECK(km::kControlTable[i].label && km::kControlTable[i].label[0], "control %zu label", i);
    }
    CHECK(km::button::DpadUp == 0x0001 && km::button::DpadDown == 0x0002 &&
          km::button::DpadLeft == 0x0004 && km::button::DpadRight == 0x0008 &&
          km::button::Start == 0x0010 && km::button::Back == 0x0020 &&
          km::button::LeftThumb == 0x0040 && km::button::RightThumb == 0x0080 &&
          km::button::LeftShoulder == 0x0100 && km::button::RightShoulder == 0x0200 &&
          km::button::A == 0x1000 && km::button::B == 0x2000 &&
          km::button::X == 0x4000 && km::button::Y == 0x8000, "XInput bits");

    // Collection hash -> 1-based Control Type mapping (0x8206247C order: cfg * 2 + stick).
    CHECK(kControlTypes == 10, "%d control types", kControlTypes);
    CHECK(ControlTypeFromCollectionIndex(0) == 6 && ControlTypeFromCollectionIndex(1) == 1 &&
          ControlTypeFromCollectionIndex(8) == 10 && ControlTypeFromCollectionIndex(9) == 5, "collection odd=stick even=dpad");
    CHECK(ControlTypeFromCollectionIndex(size_t(-1)) == 0 && ControlTypeFromCollectionIndex(10) == 0, "invalid collection index");
    for (size_t i = 0; i < size_t(kControlTypes); i++)
        CHECK(ControlTypeFromCollectionHash(kTypeCollections[i]) == ControlTypeFromCollectionIndex(i),
            "collection hash[%zu]", i);
    CHECK(kHudDpad == 0x26190AC6u && kHudStick == 0xCAAE372Fu, "HUD collection hashes");
    CHECK(ControlTypeFromCollectionHash(kHudDpad) == 0 && ControlTypeFromCollectionHash(kHudStick) == 0 &&
          ControlTypeFromCollectionHash(0x12345678u) == 0, "non-driving hashes -> 0");
    CHECK(NormalizeControlType(0) == 1 && NormalizeControlType(11) == 1 && NormalizeControlType(7) == 7, "normalize");

    // Every operation once, in order, paired cleanly with Key* settings IDs.
    CHECK(kOperations == 51, "%zu operations", kOperations);
    std::set<settings::Id> ids;
    int driving = 0, hud = 0, menu = 0, camera = 0, showcase = 0, worldMap = 0;
    for (size_t i = 0; i < kOperations; i++)
    {
        CHECK(size_t(kEntries[i].op) == i, "entry %zu is its operation", i);
        CHECK(ids.insert(kEntries[i].id).second && ids.insert(kEntries[i].id2).second, "entry %zu unique settings", i);
        CHECK(kEntries[i].id == settings::Id(size_t(settings::Id::KeyAccelerate) + 2 * i), "entry %zu in settings order", i);
        CHECK(kEntries[i].id2 == settings::Id(size_t(kEntries[i].id) + 1), "entry %zu second key follows", i);
        CHECK(kEntries[i].id2 <= settings::Id::KeyMapBack2, "entry %zu within Key options", i);
        switch (kEntries[i].context)
        {
        case Context::Driving:  driving++; break;
        case Context::Hud:      hud++; break;
        case Context::Menu:     menu++; break;
        case Context::Camera:   camera++; break;
        case Context::Showcase: showcase++; break;
        case Context::WorldMap: worldMap++; break;
        }
    }
    CHECK(driving == 12 && hud == 7 && menu == 15 && camera == 4 && showcase == 2 && worldMap == 11,
          "context counts: %d/%d/%d/%d/%d/%d", driving, hud, menu, camera, showcase, worldMap);
    CHECK(&EntryOf(settings::Id::KeyAccelerate) == &kEntries[0] &&
          &EntryOf(settings::Id::KeyAccelerate2) == &kEntries[0] &&
          &EntryOf(settings::Id::KeyMapBack2) == &kEntries[kOperations - 1], "EntryOf");

    // Context groups & operation conflicts.
    CHECK(SameGroup(Context::Driving, Context::Hud) && SameGroup(Context::Hud, Context::Driving), "Driving+HUD group");
    CHECK(!SameGroup(Context::Driving, Context::Menu) && !SameGroup(Context::Hud, Context::Menu), "Menus isolated from Driving+HUD");
    CHECK(!SameGroup(Context::Menu, Context::WorldMap) && !SameGroup(Context::Driving, Context::WorldMap), "WorldMap isolated");
    CHECK(SameGroup(Context::Menu, Context::Camera) && SameGroup(Context::Showcase, Context::Camera), "Menu/Camera/Showcase share group");
    CHECK(!OperationsConflict(Operation::MenuTabPrev, Operation::ShowcaseZoomOut) &&
          !OperationsConflict(Operation::MenuTabNext, Operation::ShowcaseZoomIn) &&
          OperationsConflict(Operation::MenuUp, Operation::CarCamUp) &&
          OperationsConflict(Operation::ShowcaseZoomIn, Operation::CarCamUp), "screen-aware OperationsConflict");

    // Exhaustive verification: every one of the 51 operations across all 10 Control Types (510 cases).
    for (int t = 1; t <= kControlTypes; t++)
    {
        for (size_t i = 0; i < kOperations; i++)
        {
            const Operation op = kEntries[i].op;
            const Context ownCtx = kEntries[i].context;
            const km::Control want = ExpectedPadInput(op, t);
            CHECK(PadInputFor(op, t) == want, "Type %d op %zu pad input", t, i);

            const char* label = XboxLabelFor(op, t);
            if (op == Operation::LookBack && (t == 1 || t == 6))
                CHECK(std::string_view(label) == "Y / LB", "Type %d LookBack label '%s'", t, label);
            else
                CHECK(std::string_view(label) == km::Info(want).label, "Type %d op %zu label", t, i);

            // Own context activates exact button / trigger / axis; all other contexts stay completely empty.
            km::Resolved wantResolved;
            km::Apply(wantResolved, want);
            for (Context ctx : { Context::Driving, Context::Hud, Context::Menu, Context::Camera, Context::Showcase, Context::WorldMap })
            {
                const km::Resolved got = Press({ op }, t, ctx);
                if (ctx == ownCtx)
                {
                    CHECK(got.buttons == wantResolved.buttons &&
                          got.leftTrigger == wantResolved.leftTrigger &&
                          got.rightTrigger == wantResolved.rightTrigger,
                          "Type %d op %zu buttons/triggers", t, i);
                    for (size_t a = 0; a < size_t(km::Axis::Count); a++)
                        CHECK(got.axisSet[a] == wantResolved.axisSet[a] &&
                              std::fabs(got.axis[a] - wantResolved.axis[a]) < 1e-6f,
                              "Type %d op %zu axis %zu", t, i, a);
                }
                else
                {
                    CHECK(got.buttons == 0 && !got.leftTrigger && !got.rightTrigger && NoAxis(got),
                        "Type %d op %zu leaked into context %d", t, i, int(ctx));
                }
            }
        }
    }

    // Opposing axes cancel to 0 with axisSet=true; Merge preserves distinct fields.
    km::Resolved cancel = Press({ Operation::SteerLeft, Operation::SteerRight }, 1, Context::Driving);
    CHECK(cancel.axisSet[size_t(km::Axis::LX)] && cancel.axis[size_t(km::Axis::LX)] == 0.0f, "Type 1 opposing steer cancels to 0");
    km::Resolved dpadCancel = Press({ Operation::SteerLeft, Operation::SteerRight }, 6, Context::Driving);
    CHECK((dpadCancel.buttons & (km::button::DpadLeft | km::button::DpadRight)) ==
          (km::button::DpadLeft | km::button::DpadRight), "Type 6 D-pad steer bits");

    km::Resolved d5 = Press({ Operation::Accelerate, Operation::Pause }, 5, Context::Driving);
    km::Resolved h5 = Press({ Operation::Accelerate, Operation::Pause }, 5, Context::Hud);
    CHECK(d5.axisSet[size_t(km::Axis::RY)] && d5.axis[size_t(km::Axis::RY)] == 1.0f && d5.buttons == 0, "Type 5 Driving excludes HUD Pause");
    CHECK(h5.buttons == km::button::Start && NoAxis(h5), "Type 5 HUD includes Pause, excludes Driving Gas");
    km::Resolved merged = km::Merge(d5, h5);
    CHECK(merged.axisSet[size_t(km::Axis::RY)] && merged.axis[size_t(km::Axis::RY)] == 1.0f &&
          merged.buttons == km::button::Start, "Merge Driving + HUD");

    // IsDrivingMotion covers continuous gas, brake, and steering operations only.
    static_assert(IsDrivingMotion(Operation::Accelerate) && IsDrivingMotion(Operation::Brake) &&
                  IsDrivingMotion(Operation::SteerLeft) && IsDrivingMotion(Operation::SteerRight) &&
                  !IsDrivingMotion(Operation::Ebrake) && !IsDrivingMotion(Operation::Reset),
                  "IsDrivingMotion covers gas, brake, and steering only");

    // Non-#27 controller primary overrides (`ApplyPadPrimaryOverrides`), #27 action
    // exclusion, and #27 Control Type seeding (`SeedPadLayoutFromControlType`).
    for (int t = 1; t <= kControlTypes; t++)
    {
        const auto seeded = SeedPadLayoutFromControlType(t);
        CHECK(game::controller::Normalize(seeded) == seeded, "Type %d SeedPadLayout valid", t);
        if (t == 1 || t == 6)
            CHECK(seeded == game::controller::DefaultLayout(), "Type %d seeds DefaultLayout", t);
    }

    std::array<km::Control, kOperations> prims{};
    prims.fill(km::Control::Count);
    prims[size_t(Operation::Accelerate)] = km::Control::A;  // #27 action -> ignored by ApplyPadPrimaryOverrides
    prims[size_t(Operation::Ebrake)] = km::Control::X;      // #27 action -> ignored
    prims[size_t(Operation::SteerLeft)] = km::Control::RightStickLeft;
    prims[size_t(Operation::Pause)] = km::Control::Back;
    prims[size_t(Operation::MenuAccept)] = km::Control::B;
    prims[size_t(Operation::MenuBack)] = km::Control::A;

    hid::BasePad drvIn{};
    drvIn.rt = 0.75f;
    drvIn.buttons = km::button::A;
    drvIn.axes[size_t(km::Axis::LX)] = -0.4f;
    drvIn.axes[size_t(km::Axis::RX)] = -0.8f;
    const hid::BasePad drvOut = ApplyPadPrimaryOverrides(drvIn, 1, Context::Driving, prims);
    CHECK(std::fabs(drvOut.rt - 0.75f) < 1e-5f && (drvOut.buttons & km::button::A) == km::button::A,
          "#27 Driving actions stay untouched by ApplyPadPrimaryOverrides (analog RT preserved)");
    CHECK(std::fabs(drvOut.axes[size_t(km::Axis::LX)] - (-0.8f)) < 1e-5f,
          "non-#27 SteerLeft remap applies cleanly");

    hid::BasePad hudIn{};
    hudIn.buttons = km::button::Back;
    CHECK((ApplyPadPrimaryOverrides(hudIn, 1, Context::Hud, prims).buttons & km::button::Start) == km::button::Start,
          "non-#27 HUD Pause=Back drives Start");

    hid::BasePad menuIn{};
    menuIn.buttons = km::button::B;
    CHECK(ApplyPadPrimaryOverrides(menuIn, 1, Context::Menu, prims).buttons == km::button::A,
          "ApplyPadPrimaryOverrides swaps Menu Accept/Back cleanly");
    CHECK(ApplyPadPrimaryOverrides(menuIn, 1, Context::Driving, prims).buttons == km::button::B,
          "Menu swap leaves Driving B untouched");
    CHECK(ApplyPadPrimaryOverridesForMenu(menuIn, 1, MenuScreen::WorldMap, prims).buttons == km::button::B,
          "WorldMap screen leaves Menu overrides untouched");

    prims[size_t(Operation::ShowcaseZoomIn)] = km::Control::LB;
    prims[size_t(Operation::MapPrevTab)] = km::Control::LB;
    prims[size_t(Operation::MapZoomIn)] = km::Control::LeftTrigger;
    hid::BasePad lbIn{};
    lbIn.buttons = km::button::LeftShoulder;
    const hid::BasePad scOut = ApplyPadPrimaryOverridesForMenu(lbIn, 1, MenuScreen::Showcase, prims);
    CHECK(scOut.rt > 0.9f && (scOut.buttons & km::button::DpadLeft) == 0,
          "ShowcaseZoomIn=LB drives RT on Showcase without triggering WorldMap MapPrevTab");
    const hid::BasePad wmOut = ApplyPadPrimaryOverridesForMenu(lbIn, 1, MenuScreen::WorldMap, prims);
    CHECK((wmOut.buttons & km::button::DpadLeft) == km::button::DpadLeft && wmOut.rt == 0.0f,
          "MapPrevTab=LB drives DpadLeft on WorldMap without triggering ShowcaseZoomIn or MapZoomIn=LT");
    const hid::BasePad normOut = ApplyPadPrimaryOverridesForMenu(lbIn, 1, MenuScreen::Normal, prims);
    CHECK(normOut.rt == 0.0f && (normOut.buttons & km::button::LeftShoulder) == km::button::LeftShoulder,
          "Normal menu leaves Showcase & WorldMap controller overrides inactive");

    // Compile-time Resolve & ResolveMenu check.
    constexpr bool kNone[kOperations] = {};
    static_assert(Resolve(1, Context::Driving, kNone).buttons == 0, "constexpr Resolve");
    static_assert(ResolveMenu(1, MenuScreen::WorldMap, kNone).buttons == 0, "constexpr ResolveMenu");

    // MenuScreen routing: WorldMap, Showcase, and Normal isolate tabs vs zoom vs map cursor cleanly.
    {
        bool menuSet[kOperations] = {};
        menuSet[size_t(Operation::MenuTabNext)] = true;
        menuSet[size_t(Operation::CarCamRight)] = true;
        menuSet[size_t(Operation::ShowcaseZoomOut)] = true;
        menuSet[size_t(Operation::MapPrevTab)] = true;
        menuSet[size_t(Operation::MapCursorLeft)] = true;

        const km::Resolved normalR = ResolveMenu(1, MenuScreen::Normal, menuSet);
        CHECK(normalR.rightTrigger && !normalR.leftTrigger &&
              normalR.axis[size_t(km::Axis::RX)] > 0.9f && normalR.buttons == 0,
              "Normal menu gets MenuTabNext (RT) + CarCamRight, ignores ShowcaseZoom & WorldMap");

        const km::Resolved showcaseR = ResolveMenu(1, MenuScreen::Showcase, menuSet);
        CHECK(showcaseR.leftTrigger && !showcaseR.rightTrigger &&
              showcaseR.axis[size_t(km::Axis::RX)] > 0.9f && showcaseR.buttons == 0,
              "Showcase gets ShowcaseZoomOut (LT) + CarCamRight, excludes MenuTabNext & WorldMap");

        const km::Resolved mapR = ResolveMenu(1, MenuScreen::WorldMap, menuSet);
        CHECK(!mapR.leftTrigger && !mapR.rightTrigger &&
              (mapR.buttons & km::button::DpadLeft) == km::button::DpadLeft &&
              mapR.axis[size_t(km::Axis::RX)] < -0.9f,
              "WorldMap gets MapPrevTab (DpadLeft) + MapCursorLeft (RX-), ignores Menu & Showcase");
    }

    printf("%s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
