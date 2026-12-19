// Tests for hid/key_map.h and game/controller_keys.h: Xbox 360 primitives,
// collection hashes, and exhaustive checking of all 38 operations across all
// 10 Xbox 360 Control Types (`Driving`, `HUD`, `Menus`), context isolation,
// and Merge. Header only; from the repo root:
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
    case Operation::MenuUp:       return C::DpadUp;
    case Operation::MenuDown:     return C::DpadDown;
    case Operation::MenuLeft:     return C::DpadLeft;
    case Operation::MenuRight:    return C::DpadRight;
    case Operation::MenuAccept:   return C::A;
    case Operation::MenuBack:     return C::B;
    case Operation::MenuStart:    return C::Start;
    case Operation::MenuPrevTab:  return C::LB;
    case Operation::MenuNextTab:  return C::RB;
    case Operation::MenuActionX:  return C::X;
    case Operation::MenuOptionY:  return C::Y;
    case Operation::MenuZoomIn:   return C::RightTrigger;
    case Operation::MenuZoomOut:  return C::LeftTrigger;
    case Operation::MenuCamUp:    return C::RightStickUp;
    case Operation::MenuCamDown:  return C::RightStickDown;
    case Operation::MenuCamLeft:  return C::RightStickLeft;
    case Operation::MenuCamRight: return C::RightStickRight;
    case Operation::MenuTrax:     return C::LeftStickClick;
    case Operation::MenuExtraRS:  return C::RightStickClick;
    case Operation::Count:        break;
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
    CHECK(kOperations == 38, "%zu operations", kOperations);
    std::set<settings::Id> ids;
    int driving = 0, hud = 0, menu = 0;
    for (size_t i = 0; i < kOperations; i++)
    {
        CHECK(size_t(kEntries[i].op) == i, "entry %zu is its operation", i);
        CHECK(ids.insert(kEntries[i].id).second && ids.insert(kEntries[i].id2).second, "entry %zu unique settings", i);
        CHECK(kEntries[i].id == settings::Id(size_t(settings::Id::KeyAccelerate) + 2 * i), "entry %zu in settings order", i);
        CHECK(kEntries[i].id2 == settings::Id(size_t(kEntries[i].id) + 1), "entry %zu second key follows", i);
        CHECK(kEntries[i].id2 <= settings::Id::KeyMenuExtraRS2, "entry %zu within Key options", i);
        if (kEntries[i].context == Context::Driving)
            driving++;
        else if (kEntries[i].context == Context::Hud)
            hud++;
        else
            menu++;
    }
    CHECK(driving == 12 && hud == 7 && menu == 19, "context counts: %d/%d/%d", driving, hud, menu);
    CHECK(&EntryOf(settings::Id::KeyAccelerate) == &kEntries[0] &&
          &EntryOf(settings::Id::KeyAccelerate2) == &kEntries[0] &&
          &EntryOf(settings::Id::KeyMenuExtraRS2) == &kEntries[kOperations - 1], "EntryOf");

    // Context groups: Driving+HUD together, Menus separate.
    CHECK(SameGroup(Context::Driving, Context::Hud) && SameGroup(Context::Hud, Context::Driving), "Driving+HUD group");
    CHECK(!SameGroup(Context::Driving, Context::Menu) && !SameGroup(Context::Hud, Context::Menu), "Menus isolated");

    // Exhaustive verification: every one of the 38 operations across all 10 Control Types (380 cases).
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

            // Own context activates exact button / trigger / axis; other two contexts stay completely empty.
            km::Resolved wantResolved;
            km::Apply(wantResolved, want);
            for (Context ctx : { Context::Driving, Context::Hud, Context::Menu })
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

    // Unallocated official Xbox 360 buttons across Driving, HUD, and Menus (Control Types 1-10).
    CHECK(kUnallocCount == 19, "%zu unallocated slots", kUnallocCount);
    CHECK(IsUnallocKeyId(settings::Id::KeyUnallocB) && IsUnallocKeyId(settings::Id::KeyUnallocBack2) &&
          !IsUnallocKeyId(settings::Id::KeyMenuExtraRS2), "IsUnallocKeyId");
    CHECK(&UnallocEntryOf(settings::Id::KeyUnallocB) == &kUnallocEntries[0] &&
          &UnallocEntryOf(settings::Id::KeyUnallocBack2) == &kUnallocEntries[kUnallocCount - 1], "UnallocEntryOf");
    CHECK(SameGroup(Context::Driving, Context::Unallocated) && !SameGroup(Context::Menu, Context::Unallocated),
          "Unallocated groups with Driving/HUD");

    for (int t = 1; t <= kControlTypes; t++)
    {
        int unallocDrvCount = 0;
        int unallocAllCount = 0;
        for (const UnallocEntry& u : kUnallocEntries)
        {
            if (!IsAllocatedInDrivingHud(u.pad, t))
                unallocDrvCount++;
            if (!IsAllocated(u.pad, t, game::controller::DefaultLayout()))
                unallocAllCount++;
        }
        const int wantDrvCount = (t == 1 || t == 3 || t == 6 || t == 8) ? 5 : 6;
        CHECK(unallocDrvCount == wantDrvCount, "Type %d Driving/HUD unallocated count %d != %d", t, unallocDrvCount, wantDrvCount);
        const int wantAllCount = t <= 5 ? 2 : 0;
        CHECK(unallocAllCount == wantAllCount, "Type %d page-wide unallocated count %d != %d", t, unallocAllCount, wantAllCount);
    }
    CHECK(!IsAllocatedInDrivingHud(km::Control::B, 5) && !IsAllocatedInDrivingHud(km::Control::X, 5) &&
          IsAllocatedInDrivingHud(km::Control::B, 1) && IsAllocatedInDrivingHud(km::Control::X, 1),
          "B and X unallocated in Type 5 Driving/HUD only");
    CHECK(!IsAllocatedInDrivingHud(km::Control::RightStickClick, 1) &&
          IsAllocatedInDrivingHud(km::Control::RightStickClick, 2) &&
          !IsAllocatedInDrivingHud(km::Control::DpadUp, 6) &&
          IsAllocatedInDrivingHud(km::Control::LeftStickUp, 6),
          "R-Stick Click & D-pad/L-Stick Up Driving/HUD unallocated rules");
    CHECK(IsAllocatedInMenus(km::Control::RightStickClick) &&
          IsAllocatedInMenus(km::Control::RightStickLeft) &&
          IsAllocatedInMenus(km::Control::RightStickRight) &&
          !IsAllocatedInMenus(km::Control::LeftStickUp) &&
          !IsAllocatedInMenus(km::Control::LeftStickDown) &&
          !IsAllocatedInMenus(km::Control::Back),
          "Menus allocate R-Stick Click/Left/Right but leave L-Stick Up/Down & Back");
    CHECK(IsAllocated(km::Control::RightStickClick, 1, game::controller::DefaultLayout()) &&
          !IsAllocated(km::Control::LeftStickUp, 1, game::controller::DefaultLayout()) &&
          !IsAllocated(km::Control::LeftStickDown, 1, game::controller::DefaultLayout()) &&
          IsAllocated(km::Control::LeftStickUp, 6, game::controller::DefaultLayout()),
          "Combined page-wide allocation excludes Menu buttons on Types 1-5 and hides all on Types 6-10");

    // Remapping a Menu primary (MenuExtraRS -> L-Stick Up) moves L-Stick Up out
    // of Not Allocated and exposes R-Stick Click on Types 1/3 (while Type 2 keeps
    // R-Stick Click allocated in Driving).
    std::array<km::Control, kOperations> menuMove{};
    menuMove.fill(km::Control::Count);
    menuMove[size_t(Operation::MenuExtraRS)] = km::Control::LeftStickUp;
    CHECK(IsAllocated(km::Control::LeftStickUp, 1, game::controller::DefaultLayout(),
              game::controller::DefaultSecondaryLayout(), false, menuMove) &&
          !IsAllocated(km::Control::RightStickClick, 1, game::controller::DefaultLayout(),
              game::controller::DefaultSecondaryLayout(), false, menuMove) &&
          IsAllocated(km::Control::RightStickClick, 2, game::controller::DefaultLayout(),
              game::controller::DefaultSecondaryLayout(), false, menuMove),
          "Menu primary remap dynamically updates Not Allocated without cross-mode duplicates");

    std::array<km::Control, kOperations> menuSecMove{};
    menuSecMove.fill(km::Control::Count);
    menuSecMove[size_t(Operation::MenuUp)] = km::Control::LeftStickDown;
    CHECK(IsAllocated(km::Control::LeftStickDown, 1, game::controller::DefaultLayout(),
              game::controller::DefaultSecondaryLayout(), false, {}, menuSecMove),
          "Menu secondary assignment removes input from Not Allocated");

    // Custom #27 layouts seeded from every Control Type are valid and update Not Allocated dynamically.
    for (int t = 1; t <= kControlTypes; t++)
    {
        const game::controller::Layout seeded = SeedPadLayoutFromControlType(t);
        CHECK(game::controller::Valid(seeded), "SeedPadLayoutFromControlType(%d) valid", t);
    }
    CHECK(ControllerActionFor(Operation::Accelerate) == game::controller::Action::Gas &&
          ControllerActionFor(Operation::SteerLeft) == game::controller::Action::Count,
          "ControllerActionFor mapping");
    const game::controller::Layout custom = game::controller::Assign(
        game::controller::DefaultLayout(),
        game::controller::Action::Speedbreaker,
        game::controller::Input::RightStickClick);
    CHECK(IsAllocatedInCustomLayout(km::Control::RightStickClick, custom) &&
          !IsAllocatedInCustomLayout(km::Control::X, custom),
          "Custom #27 swap moves X to Not Allocated and hides R-Stick Click");
    game::controller::SecondaryLayout sec = game::controller::DefaultSecondaryLayout();
    sec[game::controller::SecondaryIndex(game::controller::Action::Gas)] = game::controller::Input::RightStickClick;
    CHECK(IsAllocatedInCustomLayout(km::Control::RightStickClick, game::controller::DefaultLayout(), sec) &&
          !IsAllocatedInCustomLayout(km::Control::RightStickLeft, game::controller::DefaultLayout(), sec),
          "Secondary controller assignment removes input from Not Allocated");
    const km::Control extra[] = { km::Control::RightStickRight };
    CHECK(IsExtraPadAllocated(km::Control::RightStickRight, extra) &&
          IsAllocatedInCustomLayout(km::Control::RightStickRight, game::controller::DefaultLayout(),
              game::controller::DefaultSecondaryLayout(), extra),
          "Non-#27 Driving/HUD secondary assignment removes input from Not Allocated");
    hid::BasePad padSecBase{};
    padSecBase.buttons = km::button::DpadLeft;
    padSecBase.lt = 0.8f;
    padSecBase.axes[size_t(km::Axis::RY)] = 0.8f;
    CHECK(IsControllerInputDown(padSecBase, game::controller::Input::DpadLeft) &&
          IsControllerInputDown(padSecBase, game::controller::Input::LT) &&
          IsControllerInputDown(padSecBase, game::controller::Input::RightStickUp) &&
          !IsControllerInputDown(padSecBase, game::controller::Input::RightStickDown) &&
          !IsControllerInputDown(padSecBase, game::controller::Input::RT),
          "IsControllerInputDown");
    std::array<km::Control, kOperations> primOverrides{};
    primOverrides.fill(km::Control::Count);
    primOverrides[size_t(Operation::MenuAccept)] = km::Control::B;
    primOverrides[size_t(Operation::MenuBack)] = km::Control::A;
    hid::BasePad menuIn{};
    menuIn.buttons = km::button::B;
    CHECK(ApplyPadPrimaryOverrides(menuIn, 1, Context::Menu, primOverrides).buttons == km::button::A,
          "constexpr ApplyPadPrimaryOverrides swaps Menu buttons cleanly");

    // Compile-time Resolve check.
    constexpr bool kNone[kOperations] = {};
    static_assert(Resolve(1, Context::Driving, kNone).buttons == 0, "constexpr Resolve");

    printf("%s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
