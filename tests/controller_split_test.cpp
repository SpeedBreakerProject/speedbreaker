// Tests for game/controller_split.h (per-map context routing, Split/Merge
// against controller and wheel BasePad), game/controller_hash.h (NFSMW attrib
// hashes), and ui/controls_legend.h (footer legend). Header only; from the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/controller_split_test.cpp -o build/controller_split_test && build/controller_split_test
#include <game/controller_keys.h>
#include <game/controller_split.h>
#include <ui/controls_legend.h>

#include <cmath>
#include <cstdio>
#include <string_view>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace game::controller;
namespace sp = game::controller::split;
namespace gk = game::keys;
namespace km = hid::keymap;

int main()
{
    // Compile-time NFSMW hash checks + all 24 X360 device input lookups.
    static_assert(hash::Key32("R") == 0xB62B540Fu, "known NFSMW hash");
    static_assert(sp::Find(hash::Key32("White")) != nullptr && sp::Find(hash::Key32("White"))->bit == km::button::RightShoulder, "White == RB");
    static_assert(sp::Find(hash::Key32("Black")) != nullptr && sp::Find(hash::Key32("Black"))->bit == km::button::LeftShoulder, "Black == LB");

    CHECK(sp::kDeviceInputCount == 24, "%zu device inputs", sp::kDeviceInputCount);
    for (size_t i = 0; i < sp::kDeviceInputCount; i++)
        CHECK(sp::Find(hash::Key32(sp::kDeviceInputs[i].name)) == &sp::kDeviceInputs[i], "Find(%s)", sp::kDeviceInputs[i].name);
    CHECK(sp::Find(0x12345678u) == nullptr, "unknown hash -> null");

    auto val = [](const char* name, const hid::BasePad& base, const km::Resolved& key, float fb = -1.0f) {
        return sp::DeviceInputValue(sp::Find(hash::Key32(name)), base, key, fb);
    };

    // Unknown device input passes fallback through untouched.
    CHECK(sp::DeviceInputValue(nullptr, hid::BasePad{}, km::Resolved{}, 0.42f) == 0.42f, "fallback");

    // Context isolation: player is using Control Type 2 (Gas=A, NOS=RT).
    // Keyboard holds MenuAccept (Menu -> A), Engage (HUD -> DpadUp), Ebrake (Driving -> B).
    hid::Sources src{};
    src.base.rt = 0.55f;
    src.base.axes[size_t(km::Axis::LX)] = -0.35f;  // physical stick left
    bool opDown[gk::kOperations] = {};
    opDown[size_t(gk::Operation::MenuAccept)] = true;
    opDown[size_t(gk::Operation::Engage)] = true;
    opDown[size_t(gk::Operation::Ebrake)] = true;
    const km::Resolved driving = gk::Resolve(2, gk::Context::Driving, opDown);
    const km::Resolved hud = gk::Resolve(2, gk::Context::Hud, opDown);
    const km::Resolved menu = gk::Resolve(2, gk::Context::Menu, opDown);

    // Map::Type (Driving): sees controller RT + LX_L + keyboard B; ignores Menu A and HUD DUp.
    CHECK(std::fabs(val("R", src.base, driving) - 0.55f) < 1e-5f, "Driving preserves controller RT");
    CHECK(std::fabs(val("ALX_L", src.base, driving) - 0.35f) < 1e-5f, "Driving preserves controller LX left");
    CHECK(val("ALX_R", src.base, driving) == 0.0f, "LX right is 0 when stick leans left");
    CHECK(val("B", src.base, driving) == 1.0f, "Driving gets Ebrake (B)");
    CHECK(val("A", src.base, driving) == 0.0f, "MenuAccept does NOT press Driving Gas (A) in Type 2");
    CHECK(val("DUp", src.base, driving) == 0.0f, "HUD Engage does NOT bleed into Driving map");

    // Map::Hud (HUD): sees DUp, ignores Driving B and Menu A.
    CHECK(val("DUp", src.base, hud) == 1.0f && val("A", src.base, hud) == 0.0f && val("B", src.base, hud) == 0.0f, "HUD isolated");

    // Map::Other (Menus / Pause): sees Menu A, ignores Driving B and HUD DUp.
    CHECK(val("A", src.base, menu) == 1.0f && val("B", src.base, menu) == 0.0f && val("DUp", src.base, menu) == 0.0f, "Menu isolated");

    // Split/Merge helpers for custom controller layouts (#27 + keyboard + wheel).
    CHECK(!sp::NeedsSplitMerge(false, 0, true, true), "non-layout map needs no split");
    CHECK(!sp::NeedsSplitMerge(true, 1, true, true), "player 2+ needs no split");
    CHECK(!sp::NeedsSplitMerge(true, 0, false, false), "pad-only needs no split");
    CHECK(sp::NeedsSplitMerge(true, 0, false, true), "layout + keyboard splits");
    CHECK(sp::NeedsSplitMerge(true, 0, true, false), "layout + wheel splits");

    // ControllerValue vs KeyboardAndWheelValue: keyboard holding LT overrides pad's partial LT without blocking other pad controls.
    hid::Sources padAndKey = src;
    padAndKey.base.lt = 0.25f;
    km::Resolved ltKey{};
    ltKey.leftTrigger = true;
    CHECK(sp::ControllerValue(-1.0f, padAndKey, ltKey, sp::Find(hash::Key32("L"))) == 0.0f, "pad LT zeroed while key holds LT");
    CHECK(std::fabs(sp::KeyboardAndWheelValue(-1.0f, padAndKey, ltKey, sp::Find(hash::Key32("L"))) - 1.0f) < 1e-5f, "own LT reads 1.0");
    CHECK(std::fabs(sp::ControllerValue(-1.0f, padAndKey, ltKey, sp::Find(hash::Key32("R"))) - 0.55f) < 1e-5f, "pad RT stays 0.55");
    CHECK(sp::KeyboardAndWheelValue(-1.0f, padAndKey, ltKey, sp::Find(hash::Key32("R"))) == 0.0f, "non-wheel owns no RT");

    // Wheel routes all BasePad inputs through own rather than controller holder,
    // leaving wheel buttons unmodified when controller remapping is skipped for src.wheel.
    padAndKey.wheel = true;
    padAndKey.base.buttons = km::button::B;
    CHECK(sp::ControllerValue(-1.0f, padAndKey, km::Resolved{}, sp::Find(hash::Key32("R"))) == 0.0f, "wheel zeros controller holder");
    CHECK(std::fabs(sp::KeyboardAndWheelValue(-1.0f, padAndKey, km::Resolved{}, sp::Find(hash::Key32("R"))) - 0.55f) < 1e-5f, "wheel reads via own");
    CHECK(sp::ControllerValue(-1.0f, padAndKey, km::Resolved{}, sp::Find(hash::Key32("B"))) == 0.0f &&
          sp::KeyboardAndWheelValue(-1.0f, padAndKey, km::Resolved{}, sp::Find(hash::Key32("B"))) == 1.0f,
          "wheel keeps raw physical button unaffected by controller remapping");

    // Merge picks the larger value per action without dropping unmerged entries.
    sp::Entry layoutEntries[] = { { 1, 0.2f }, { 2, 0.8f } };
    const sp::Entry ownEntries[] = { { 1, 0.9f }, { 2, 0.3f }, { 99, 1.0f } };
    CHECK(sp::Merge(layoutEntries, ownEntries) == 1, "one unmerged action");
    CHECK(std::fabs(layoutEntries[0].value - 0.9f) < 1e-5f && std::fabs(layoutEntries[1].value - 0.8f) < 1e-5f, "larger wins per action");

    // Triggers and sticks: active keyboard overrides/fills axis without bleed.
    hid::BasePad trigBase;
    trigBase.lt = 0.25f;
    trigBase.axes[size_t(km::Axis::LX)] = 0.1f;  // resting wheel drift
    km::Resolved trigKey;
    trigKey.leftTrigger = true;
    trigKey.axisSet[size_t(km::Axis::RY)] = true;
    trigKey.axis[size_t(km::Axis::RY)] = 1.0f;
    trigKey.axisSet[size_t(km::Axis::LX)] = true;
    trigKey.axis[size_t(km::Axis::LX)] = -1.0f;
    CHECK(val("L", trigBase, trigKey) == 1.0f && val("ARY_U", trigBase, trigKey) == 1.0f && val("ARY_D", trigBase, trigKey) == 0.0f, "trig & Y+");
    CHECK(val("ALX_L", trigBase, trigKey) == 1.0f && val("ALX_R", trigBase, trigKey) == 0.0f, "keyboard axis overrides drift cleanly");

    // Footer legend variants (#27 + keyboard).
    CHECK(std::string_view(ui::controls::Legend(ui::controls::Row::Keyboard)).find("A: set key") != std::string_view::npos &&
          std::string_view(ui::controls::Legend(ui::controls::Row::Keyboard)).find("Y: clear") != std::string_view::npos &&
          std::string_view(ui::controls::Legend(ui::controls::Row::Keyboard)).find("Q E / LB RB: page") != std::string_view::npos, "Keyboard legend");
    CHECK(std::string_view(ui::controls::Legend(ui::controls::Row::Controller)).find("Y:") == std::string_view::npos &&
          std::string_view(ui::controls::Legend(ui::controls::Row::Controller)).find("A: set button") != std::string_view::npos &&
          std::string_view(ui::controls::Legend(ui::controls::Row::Controller)).find("Q E / LB RB: page") != std::string_view::npos, "Controller legend");
    CHECK(std::string_view(ui::controls::Legend(ui::controls::Row::ControllerSecondary)).find("Y: clear") != std::string_view::npos &&
          std::string_view(ui::controls::Legend(ui::controls::Row::ControllerSecondary)).find("A: set button") != std::string_view::npos &&
          std::string_view(ui::controls::Legend(ui::controls::Row::ControllerSecondary)).find("Q E / LB RB: page") != std::string_view::npos, "ControllerSecondary legend");
    CHECK(std::string_view(ui::controls::Legend(ui::controls::Row::ControllerReset)).find("A: reset") != std::string_view::npos, "ControllerReset legend");
    CHECK(std::string_view(ui::controls::Legend(ui::controls::Row::ControllerWaiting)).find("Start: cancel") != std::string_view::npos, "ControllerWaiting legend");

    printf("%s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
