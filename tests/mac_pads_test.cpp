// Tests for hid/mac_pads.h (controllers left to macOS on a Mac, with a layout of our own; GitHub #123); hid/input.cpp is read (argv[1]) to
// check that SDL gets both before its controllers start. Header only; from the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/mac_pads_test.cpp -o build/mac_pads_test && build/mac_pads_test runtime/hid/input.cpp
#include <hid/mac_pads.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace hid::mac_pads;

int main(int argc, char** argv)
{
    CHECK(IgnoreList() == "0x2563/0x0581", "\"%s\"", IgnoreList().c_str());
    CHECK(Layouts().find('\n') == std::string::npos, "one controller, one line");

    for (const Pad& p : kPads)
    {
        std::stringstream line(p.layout);
        std::string guid, name, part;
        std::getline(line, guid, ',');
        std::getline(line, name, ',');
        // The GUID names the same device: bus 3 (USB), no checksum (any name fits), then the ids, low byte first.
        char head[33];
        snprintf(head, sizeof(head), "03000000%02x%02x0000%02x%02x0000", p.vendor & 0xFF, p.vendor >> 8, p.product & 0xFF, p.product >> 8);
        CHECK(guid.size() == 32 && guid.rfind(head, 0) == 0, "%s: %s, expected %s…", name.c_str(), guid.c_str(), head);
        CHECK(!name.empty(), "a name");

        std::map<std::string, std::string> fields;
        std::set<std::string> from;
        while (std::getline(line, part, ','))
        {
            const size_t colon = part.find(':');
            CHECK(colon != std::string::npos, "%s: \"%s\"", name.c_str(), part.c_str());
            if (colon == std::string::npos)
                continue;
            CHECK(fields.emplace(part.substr(0, colon), part.substr(colon + 1)).second, "%s: %s twice", name.c_str(), part.c_str());
            CHECK(from.insert(part.substr(colon + 1)).second, "%s: %s has two jobs", name.c_str(), part.c_str());
        }
        for (const char* needed : { "a", "b", "x", "y", "back", "start", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger", "leftstick",
                 "rightstick", "dpup", "dpright", "dpdown", "dpleft", "leftx", "lefty", "rightx", "righty" })
            CHECK(fields.count(needed), "%s: no %s", name.c_str(), needed);
        CHECK(fields["platform"] == "Mac OS X", "%s: SDL leaves out a line for another platform", name.c_str());
    }

    if (argc > 1)
    {
        std::ifstream f(argv[1], std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        const std::string input = s.str();
        const size_t start = input.find("SDL_InitSubSystem(SDL_INIT_GAMEPAD)");
        const size_t ignore = input.find("SDL_SetHint(SDL_HINT_HIDAPI_IGNORE_DEVICES, mac_pads::IgnoreList().c_str())");
        const size_t layouts = input.find("SDL_SetHint(SDL_HINT_GAMECONTROLLERCONFIG, mac_pads::Layouts().c_str())");
        CHECK(start != std::string::npos, "%s starts SDL's controllers", argv[1]);
        CHECK(ignore < start && layouts < start, "both are set before SDL's controllers start");
    }

    printf(g_failures ? "mac_pads_test: %d failures\n" : "mac_pads_test: OK\n", g_failures);
    return g_failures ? 1 : 0;
}
