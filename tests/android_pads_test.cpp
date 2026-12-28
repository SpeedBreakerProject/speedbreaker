// Tests for hid/android_pads.h (controllers on Android that SDL has no layout for, or one without triggers; GitHub #154); hid/input.cpp
// is read (argv[1]) to check it looks at each device as it comes. Header only; from the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/android_pads_test.cpp -o build/android_pads_test &&
//   build/android_pads_test runtime/hid/input.cpp
#include <hid/android_pads.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace hid::android_pads;

// A GUID as SDL prints it, "050000007e05000009200000ffff0f00".
static Parts FromText(const char* text)
{
    uint8_t guid[16] = {};
    for (int i = 0; i < 16; i++)
    {
        unsigned v = 0;
        sscanf(text + 2 * i, "%2x", &v);
        guid[i] = uint8_t(v);
    }
    return PartsOf(guid);
}

static bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

int main(int argc, char** argv)
{
    // Two of SDL's own entries: a Pro Controller, an Xbox One S one.
    const Parts pro = FromText("050000007e05000009200000ffff0f00"), xbox = FromText("050000005e040000fd020000ff7f3f00");
    CHECK(pro.buttons == 0xFFFF && pro.axes == 0x000F, "%04x %04x", pro.buttons, pro.axes);
    CHECK(xbox.buttons == 0x7FFF && xbox.axes == 0x003F, "%04x %04x", xbox.buttons, xbox.axes);

    // The Pro Controller's parts give what SDL's own entry for it says.
    const std::string p = LayoutFor(pro, "Pro Controller");
    CHECK(p.rfind("none,Pro Controller,a:b0,", 0) == 0, "%s", p.c_str());
    for (const char* part : { "a:b0,", "b:b1,", "back:b4,", "dpdown:b12,", "dpleft:b13,", "dpright:b14,", "dpup:b11,", "guide:b5,", "leftshoulder:b9,",
             "leftstick:b7,", "lefttrigger:b15,", "leftx:a0,", "lefty:a1,", "rightshoulder:b10,", "rightstick:b8,", "righttrigger:b16,", "rightx:a2,",
             "righty:a3,", "start:b6,", "x:b2,", "y:b3," })
        CHECK(Has(p, part), "%s in %s", part, p.c_str());

    // Trigger axes are used where there are any, and then L2 and R2 aren't buttons too.
    const std::string x = LayoutFor({ 0xFFFF, 0x003F }, "X");
    CHECK(Has(x, "lefttrigger:a4,righttrigger:a5,") && !Has(x, ":b15") && !Has(x, ":b16"), "%s", x.c_str());

    // What a device doesn't say it has isn't in its layout.
    const std::string small = LayoutFor({ 0x000F, 0x0003 }, "");
    CHECK(small == "none,*,a:b0,b:b1,x:b2,y:b3,leftx:a0,lefty:a1,", "%s", small.c_str());
    CHECK(Has(LayoutFor(pro, "A, B"), "none,A  B,a:b0,"), "a comma in the name");
    CHECK(LayoutFor({ 0xFFFF, 0x800F }, "X") != "", "the bit for another order of the axes");

    // Not controllers: a TV remote (a centre key counts as A), a keyboard, a pad's motion sensors, one Joy-Con's buttons without a stick.
    for (Parts none : { Parts{ 0x7811, 0 }, Parts{ 0, 0 }, Parts{ 0, 0x003F }, Parts{ 0x000F, 0 }, Parts{ 0x0007, 0x0003 } })
        CHECK(LayoutFor(none, "X").empty(), "%04x %04x", none.buttons, none.axes);

    // Triggers for a layout of SDL's that has none: only where L2 is a button and no trigger is an axis.
    const std::string sdl = "0500...,Pad,a:b0,b:b1,x:b2,y:b3,start:b6,leftx:a0,lefty:a1,";
    CHECK(WithTriggers(sdl, pro) == sdl + "lefttrigger:b15,righttrigger:b16,", "%s", WithTriggers(sdl, pro).c_str());
    CHECK(WithTriggers("0500...,Pad,a:b0,leftx:a0", pro) == "0500...,Pad,a:b0,leftx:a0,lefttrigger:b15,righttrigger:b16,", "no comma at its end");
    CHECK(WithTriggers(sdl, { 0x7FFF, 0x000F }).empty(), "no L2");
    CHECK(WithTriggers(sdl, { 0xFFFF, 0x003F }).empty(), "trigger axes");
    CHECK(WithTriggers(sdl + "lefttrigger:a4,righttrigger:a5,", pro).empty(), "has them");
    CHECK(WithTriggers(sdl + "paddle1:b15,", pro).empty(), "b15 is something else there");
    CHECK(WithTriggers("0500...,Joy-Con (R),a:b1,b:b2,", pro).empty(), "no stick in it");
    CHECK(WithTriggers("", pro).empty(), "no layout");

    // input.cpp looks at each device as it comes, on Android only, after the wheel had its turn.
    if (argc > 1)
    {
        std::ifstream f(argv[1]);
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string src = ss.str();
        const size_t event = src.find("void HandleEvent(const SDL_Event& e)");
        CHECK(event != std::string::npos, "HandleEvent");
        const size_t wheel = src.find("wheel::HandleEvent(e);", event), android = src.find("#if defined(__ANDROID__)", event),
                     added = src.find("e.type == SDL_EVENT_JOYSTICK_ADDED", event), look = src.find("LookAtDevice(e.jdevice.which);", event),
                     gamepad = src.find("e.type == SDL_EVENT_GAMEPAD_ADDED", event);
        CHECK(wheel < android && android < added && added < look && look < gamepad && gamepad != std::string::npos, "%zu %zu %zu %zu %zu", wheel, android, added, look, gamepad);
        CHECK(src.find("pads::LayoutFor(parts, name)") != std::string::npos && src.find("SDL_SetGamepadMapping(id, layout.c_str())") != std::string::npos, "the layout is set");
    }

    printf(g_failures ? "android_pads_test: %d FAILED\n" : "android_pads_test: OK\n", g_failures);
    return g_failures != 0;
}
