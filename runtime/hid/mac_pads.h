// Controllers whose buttons don't get through SDL's own drivers on a Mac. They are left to macOS instead, and since SDL then has no layout
// for them, theirs is here. Header only (tests/mac_pads_test.cpp); hid/input.cpp hands both to SDL before its controllers start.
#pragma once

#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>

namespace hid::mac_pads
{
    struct Pad
    {
        uint16_t vendor;
        uint16_t product;
        const char* layout;  // a line as in SDL's gamepad database
    };

    inline constexpr Pad kPads[] = {
        // Redgear Pro, wired ("ShanWan Readgear"; GitHub #123). It answers as a PlayStation 3 controller, so SDL's driver for those takes it,
        // and nothing it sends arrives. Left to macOS, with this layout, it worked for the player who reported it (SDL 3.4.16, macOS 27).
        { 0x2563, 0x0581,
            "03000000632500008105000005010000,Redgear Pro,a:b1,b:b2,x:b0,y:b3,back:b8,start:b9,guide:b12,leftshoulder:b4,rightshoulder:b5,"
            "lefttrigger:b6,righttrigger:b7,leftstick:b10,rightstick:b11,dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,"
            "leftx:a0,lefty:a1,rightx:a2,righty:a3,platform:Mac OS X," },
    };

    // For SDL_HINT_HIDAPI_IGNORE_DEVICES: "0x2563/0x0581", with commas between several.
    inline std::string IgnoreList()
    {
        std::string list;
        for (const Pad& p : kPads)
        {
            char id[16];
            snprintf(id, sizeof(id), "0x%04x/0x%04x", unsigned(p.vendor), unsigned(p.product));
            list += (list.empty() ? "" : ",") + std::string(id);
        }
        return list;
    }

    // For SDL_HINT_GAMECONTROLLERCONFIG: one layout a line.
    inline std::string Layouts()
    {
        std::string lines;
        for (const Pad& p : kPads)
            lines += (lines.empty() ? "" : "\n") + std::string(p.layout);
        return lines;
    }
}
