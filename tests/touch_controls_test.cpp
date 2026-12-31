// Tests for hid/touch_controls.h (Buttons/Tilt/Menu layouts, top edge pinning,
// GAS->NOS slide combo, tilt steering math, multi-touch, and non-overlap).
#include <hid/touch_controls.h>

#include <cmath>
#include <cstdio>

namespace touch = hid::touch;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool Overlaps(const touch::Rect& a, const touch::Rect& b)
{
    return a.x < b.Right() && a.Right() > b.x && a.y < b.Bottom() && a.Bottom() > b.y;
}

static void CheckLayout(const char* name, touch::Rect work, int scale, touch::LayoutMode mode, bool extras, float screenTop)
{
    const touch::Layout layout = touch::BuildLayout(work, scale, mode, extras, screenTop);
    const float topBound = screenTop >= 0.0f ? screenTop : work.y;
    for (size_t i = 0; i < touch::kControls; i++)
    {
        const touch::Shape& s = layout.shapes[i];
        if (s.rect.Empty())
            continue;
        CHECK(s.control == touch::Control(i), "%s: slot %zu mismatch", name, i);
        CHECK(s.rect.x >= work.x - 0.5f && s.rect.y >= topBound - 0.5f &&
                  s.rect.Right() <= work.Right() + 0.5f && s.rect.Bottom() <= work.Bottom() + 0.5f,
            "%s: control %zu out of bounds (%.1f,%.1f %.1fx%.1f)", name, i, s.rect.x, s.rect.y, s.rect.w, s.rect.h);
        for (size_t j = i + 1; j < touch::kControls; j++)
            if (!layout.shapes[j].rect.Empty())
                CHECK(!Overlaps(s.rect, layout.shapes[j].rect), "%s: control %zu overlaps %zu", name, i, j);
    }
    if (touch::UsesTilt(mode))
    {
        CHECK(!layout.tiltBar.Empty(), "%s: tilt bar missing", name);
        for (size_t i = 0; i < touch::kControls; i++)
            if (!layout.shapes[i].rect.Empty())
                CHECK(!Overlaps(layout.tiltBar, layout.shapes[i].rect), "%s: tilt bar overlaps %zu", name, i);
    }
}

int main()
{
    for (touch::LayoutMode mode : { touch::LayoutMode::Buttons, touch::LayoutMode::Tilt, touch::LayoutMode::Menu })
        for (bool extras : { false, true })
        {
            if (mode == touch::LayoutMode::Menu && extras)
                continue;
            CheckLayout("4:3 100%", { 0, 0, 960, 720 }, 100, mode, extras, 0.0f);
            CheckLayout("4:3 140%", { 0, 0, 960, 720 }, 140, mode, extras, 0.0f);
            CheckLayout("16:9 75%", { 0, 0, 1280, 720 }, 75, mode, extras, 0.0f);
            CheckLayout("16:9 100%", { 0, 0, 1280, 720 }, 100, mode, extras, 0.0f);
            CheckLayout("16:9 140%", { 0, 0, 1280, 720 }, 140, mode, extras, 0.0f);
            CheckLayout("20:9 inset", { 120, 48, 2160, 972 }, 100, mode, extras, 0.0f);
            CheckLayout("20:9 inset 140%", { 120, 48, 2160, 972 }, 140, mode, extras, 0.0f);
            CheckLayout("tiny phone", { 48, 24, 800, 336 }, 100, mode, extras, 0.0f);
        }

    // Top bar pins to screenTop (0), not work.y (48).
    const touch::Layout layout = touch::BuildLayout({ 120, 48, 1040, 672 }, 100, touch::LayoutMode::Buttons, false, 0.0f);
    const touch::Rect back = layout.shapes[size_t(touch::Control::Back)].rect;
    const touch::Rect start = layout.shapes[size_t(touch::Control::Start)].rect;
    const touch::Rect menu = layout.shapes[size_t(touch::Control::Menu)].rect;
    CHECK(back.y <= 3.0f && start.y <= 3.0f && menu.y <= 3.0f, "top bar pinned flush to top edge");
    CHECK(back.h <= 30.0f && start.h <= 30.0f && menu.h <= 30.0f, "top bar slim height");
    CHECK(start.x - back.Right() >= 30.0f && menu.x - start.Right() >= 30.0f, "top bar spaced wide");

    // Clean driving Buttons layout hides D-pad and LOOK; Always shows them.
    CHECK(layout.shapes[size_t(touch::Control::DpadUp)].rect.Empty(), "clean buttons hides dpad");
    CHECK(layout.shapes[size_t(touch::Control::Y)].rect.Empty(), "clean buttons hides LOOK");
    const touch::Layout fullButtons = touch::BuildLayout({ 0, 0, 1280, 720 }, 100, touch::LayoutMode::Buttons, true, 0.0f);
    CHECK(!fullButtons.shapes[size_t(touch::Control::DpadUp)].rect.Empty(), "full buttons shows dpad");
    CHECK(!fullButtons.shapes[size_t(touch::Control::Y)].rect.Empty(), "full buttons shows LOOK");

    // Tilt layout: clean hides extras; full shows extras.
    const touch::Layout tiltClean = touch::BuildLayout({ 0, 0, 1280, 720 }, 100, touch::LayoutMode::Tilt, false, 0.0f);
    CHECK(tiltClean.shapes[size_t(touch::Control::B)].rect.CenterX() < 640.0f, "tilt NOS on left");
    CHECK(tiltClean.shapes[size_t(touch::Control::X)].rect.CenterX() < 640.0f, "tilt SB on left");
    CHECK(tiltClean.shapes[size_t(touch::Control::Gas)].rect.CenterX() > 640.0f, "tilt GAS on right");
    CHECK(tiltClean.shapes[size_t(touch::Control::Brake)].rect.CenterX() > 640.0f, "tilt BRK on right");
    CHECK(tiltClean.shapes[size_t(touch::Control::DpadUp)].rect.Empty(), "clean tilt hides dpad");
    CHECK(tiltClean.shapes[size_t(touch::Control::A)].rect.Empty(), "clean tilt hides HB");
    const touch::Layout tiltFull = touch::BuildLayout({ 0, 0, 1280, 720 }, 100, touch::LayoutMode::Tilt, true, 0.0f);
    CHECK(!tiltFull.shapes[size_t(touch::Control::DpadUp)].rect.Empty(), "full tilt shows dpad");
    CHECK(!tiltFull.shapes[size_t(touch::Control::A)].rect.Empty(), "full tilt shows HB");

    // Menu layout: D-pad and A/B/X/Y only (no steer or pedals).
    const touch::Layout menuLayout = touch::BuildLayout({ 0, 0, 1280, 720 }, 100, touch::LayoutMode::Menu, false, 0.0f);
    CHECK(!menuLayout.shapes[size_t(touch::Control::DpadUp)].rect.Empty(), "menu has dpad");
    CHECK(!menuLayout.shapes[size_t(touch::Control::A)].rect.Empty() && !menuLayout.shapes[size_t(touch::Control::B)].rect.Empty(), "menu has A/B");
    CHECK(menuLayout.shapes[size_t(touch::Control::Gas)].rect.Empty() && menuLayout.shapes[size_t(touch::Control::Steer)].rect.Empty(), "menu hides pedals/steer");

    // GAS -> NOS drag combo keeps GAS held while toggling NOS.
    const touch::Rect steer = fullButtons.shapes[size_t(touch::Control::Steer)].rect;
    const touch::Rect gas = fullButtons.shapes[size_t(touch::Control::Gas)].rect;
    const touch::Rect nos = fullButtons.shapes[size_t(touch::Control::B)].rect;
    const touch::Rect topMenu = fullButtons.shapes[size_t(touch::Control::Menu)].rect;

    touch::Tracker tracker;
    CHECK(tracker.OnDown(fullButtons, 1, gas.CenterX(), gas.CenterY()), "gas down");
    touch::InputState s = tracker.Sample(fullButtons);
    CHECK(s.rt == 1.0f && (s.buttons & hid::keymap::button::B) == 0 && !s.gasNosCombo, "gas only initially");

    CHECK(tracker.OnMotion(fullButtons, 1, nos.CenterX(), nos.CenterY()), "slide up to nos");
    s = tracker.Sample(fullButtons);
    CHECK(s.rt == 1.0f && (s.buttons & hid::keymap::button::B) != 0 && s.gasNosCombo, "gas+nos both active");
    CHECK(touch::Held(s, touch::Control::Gas) && touch::Held(s, touch::Control::B), "both highlighted");

    CHECK(tracker.OnMotion(fullButtons, 1, gas.CenterX(), gas.CenterY()), "slide back down to gas");
    s = tracker.Sample(fullButtons);
    CHECK(s.rt == 1.0f && (s.buttons & hid::keymap::button::B) == 0 && !s.gasNosCombo, "nos off while gas stays on");

    CHECK(tracker.OnUp(1), "gas lifted");
    s = tracker.Sample(fullButtons);
    CHECK(!s.AnyGameInput(), "both released");

    // Direct NOS tap does not engage GAS.
    CHECK(tracker.OnDown(fullButtons, 2, nos.CenterX(), nos.CenterY()), "direct nos down");
    s = tracker.Sample(fullButtons);
    CHECK(s.rt == 0.0f && (s.buttons & hid::keymap::button::B) != 0, "direct nos only");
    tracker.Clear();

    // Steering rocker & tilt math.
    CHECK(touch::SteerValue(steer, steer.x) == -1.0f, "full left");
    CHECK(touch::SteerValue(steer, steer.Right()) == 1.0f, "full right");
    CHECK(touch::SteerValue(steer, steer.CenterX()) == 0.0f, "center deadzone");
    CHECK(touch::TiltSteerValue(0.3f, 100) == 0.0f, "tilt deadzone holds zero");
    CHECK(touch::TiltSteerValue(-2.5f, 100) < 0.0f && touch::TiltSteerValue(2.5f, 100) > 0.0f, "tilt signs");
    CHECK(touch::TiltSteerValue(2.0f, 200) > touch::TiltSteerValue(2.0f, 100), "higher sensitivity responds stronger");

    // Menu button fires one-shot edge and is not an XInput button.
    CHECK(tracker.OnDown(fullButtons, 3, topMenu.CenterX(), topMenu.CenterY()), "menu down");
    CHECK(tracker.TakeMenuPressed() && !tracker.TakeMenuPressed(), "menu edge one-shot");

    if (g_failures)
    {
        printf("touch_controls_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("touch_controls_test: all checks passed\n");
    return 0;
}
