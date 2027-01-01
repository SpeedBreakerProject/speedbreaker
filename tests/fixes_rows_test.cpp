// Tests for Settings > Fixes rows that came back from PR #109 (2026-11-27):
// their decisions (game/fixes_rules.h, header only) and their rows in
// user/settings (the [fixes] table, the environment variables, the defaults:
// each one off, or Shown, so a player who never opens the page gets the
// original game), and Unlock All Content as a developer variable only.
// Links user/settings.cpp (toml++ from XenonRecomp's vendored copy); no SDL.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime -Itools/XenonRecomp/thirdparty/tomlplusplus/include \
//     tests/fixes_rows_test.cpp runtime/user/settings.cpp runtime/platform/posix/file_io.cpp \
//     -o build/fixes_rows_test && build/fixes_rows_test
#include <game/fixes_rules.h>
#include <user/settings.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <process.h>  // _getpid
#define getpid _getpid
#else
#include <unistd.h>  // getpid
#endif

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace
{
    using settings::Id;
    namespace rules = fixes::rules;

    void SetEnv(const char* name, const char* value)
    {
        if (!name)
            return;
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value)
            setenv(name, value, 1);
        else
            unsetenv(name);
#endif
    }

    bool Contains(const char* text, std::string_view part)
    {
        return text && std::string_view(text).find(part) != std::string_view::npos;
    }

    // A settings file that isn't there: Load gives the defaults and the
    // environment's overrides, and writes nothing.
    std::filesystem::path AbsentFile()
    {
        return std::filesystem::temp_directory_path()
            / ("speedbreaker-fixes-rows-absent-" + std::to_string(getpid())) / "settings.toml";
    }

    void ClearEnv()
    {
        for (const settings::Option& o : settings::Options())
            SetEnv(o.env, nullptr);
    }

    // Fix Timebug: the game's two float clocks as the game steps them (the
    // sim clock, then the scripted events' own), with the fix on none of
    // them, on the first only (v0.2.8 to v0.2.10) or on both.
    struct Clocks
    {
        int counted;  // how many of the two the fix counts
        float sim = 0.0f, events = 0.0f;
        rules::ExactClock simCount, eventCount;
        double real = 0.0;

        void Step(float step)
        {
            real += double(step);
            sim = sim + step;  // sub_82468148
            if (counted > 0)
                sim = simCount.Stepped(sim, double(step));
            float next = events + step;  // sub_82467F70
            if (counted > 1)
                next = eventCount.Stepped(next, double(step));
            events = next;  // sub_823A0288
        }

        void WorldStarts() { sim = events = 0.0f; real = 0.0; }
        void WorldEnds() { sim = 0.0f; }
        void Run(double seconds, float step)
        {
            for (int64_t n = int64_t(seconds / double(step) + 0.5); n > 0; n--)
                Step(step);
        }
    };

    void TestTwoClocks()
    {
        constexpr float k60 = 1.0f / 60.0f, k30 = 1.0f / 30.0f;

        // As the original: both wrong, but by the same.
        Clocks original{ 0 };
        original.Run(2040.0, k60);
        CHECK(original.sim == original.events, "%f %f", original.sim, original.events);
        CHECK(std::fabs(double(original.sim) - original.real) > 2.0, "34 minutes are %f s wrong", double(original.sim) - original.real);

        // The first alone: right, and the scenes' clock seconds away from it.
        Clocks first{ 1 };
        first.Run(2040.0, k60);
        CHECK(std::fabs(double(first.sim) - first.real) < 0.001, "%f", double(first.sim) - first.real);
        CHECK(std::fabs(double(first.events) - double(first.sim)) > 2.0, "%f", double(first.events) - double(first.sim));

        // Both: the same at every step, and right, over hours, at 30 and 60
        // fps, with speedbreaker's shorter steps in between, and across the
        // worlds' starts and ends.
        for (const float step : { k60, k30 })
        {
            Clocks both{ 2 };
            for (int world = 0; world < 3; world++)
            {
                both.WorldStarts();
                for (int part = 0; part < 6; part++)
                {
                    for (int n = 0; n < 72000; n++)
                    {
                        both.Step(n % 9000 < 600 ? step * 0.35f : step);
                        if (both.sim != both.events)
                        {
                            CHECK(false, "world %d, step %d: %f %f", world, part * 72000 + n, both.sim, both.events);
                            return;
                        }
                    }
                    CHECK(std::fabs(double(both.sim) - both.real) < 0.002, "%f of %f", double(both.sim) - both.real, both.real);
                }
                // The game sets only the sim clock back when a world ends:
                // steps after that go on in the events' clock, as before.
                const double end = both.real;
                both.WorldEnds();
                both.Run(1.0, step);
                CHECK(std::fabs(double(both.sim) - 1.0) < 0.02 && std::fabs(double(both.events) - end - 1.0) < 0.02, "%f %f", both.sim, both.events);
            }
        }
    }

    // Mirror in Chase Cams: only the two chase cameras lose the mirror, and
    // only when Hidden is chosen.
    void TestMirrorRule()
    {
        for (uint32_t camera = 0; camera < 4; camera++)
        {
            CHECK(!rules::HideMirror(false, camera), "Shown keeps the mirror in camera %u", camera);
            CHECK(rules::HideMirror(true, camera) == (camera >= 2), "Hidden, camera %u (0 bumper, 1 hood, 2-3 chase)", camera);
        }
    }

    void TestMirrorRow()
    {
        const settings::Option& o = settings::Info(Id::MirrorInChaseCams);
        CHECK(o.id == Id::MirrorInChaseCams, "the row's id");
        CHECK(std::string_view(o.table) == "fixes" && std::string_view(o.key) == "mirror_in_chase_cams",
            "[fixes] mirror_in_chase_cams: [%s] %s", o.table, o.key);
        CHECK(std::string_view(o.label) == "Mirror in Chase Cams", "label %s", o.label);
        CHECK(o.category == settings::Category::Fixes && o.type == settings::Type::Enum, "a Fixes enum");
        CHECK(o.apply == settings::Apply::Live && !o.hidden, "live, shown");
        CHECK(o.env && std::string_view(o.env) == "NFSMW_FIX_MIRROR_CHASE_CAMS", "NFSMW_FIX_MIRROR_CHASE_CAMS");
        CHECK(settings::DefaultValue(Id::MirrorInChaseCams) == double(int32_t(settings::MirrorInChaseCams::Shown)),
            "Shown by default (the Xbox 360's picture)");
        CHECK(o.entries.size() == 2, "two values: %zu", o.entries.size());
        if (o.entries.size() == 2)
        {
            CHECK(o.entries[0].value == int32_t(settings::MirrorInChaseCams::Shown)
                && std::string_view(o.entries[0].token) == "shown", "shown");
            CHECK(o.entries[1].value == int32_t(settings::MirrorInChaseCams::Hidden)
                && std::string_view(o.entries[1].token) == "hidden", "hidden");
        }
        CHECK(Contains(o.description, "Hidden: no mirror in the two chase cameras")
            && Contains(o.description, "bumper and hood cameras keep it"), "says what Hidden does: %s", o.description);

        ClearEnv();
        CHECK(settings::Load(AbsentFile()), "defaults load");
        CHECK(settings::GetInt(Id::MirrorInChaseCams) == int32_t(settings::MirrorInChaseCams::Shown), "no file: Shown");
        SetEnv("NFSMW_FIX_MIRROR_CHASE_CAMS", "hidden");
        CHECK(settings::Load(AbsentFile()), "loads with the variable");
        CHECK(settings::GetInt(Id::MirrorInChaseCams) == int32_t(settings::MirrorInChaseCams::Hidden), "the variable: Hidden");
        CHECK(Contains(settings::EnvOverride(Id::MirrorInChaseCams), "NFSMW_FIX_MIRROR_CHASE_CAMS"), "the override is reported");
        ClearEnv();
    }

    // Percent Complete in 1-Lap Races: only a race of exactly one lap.
    void TestPercentRule()
    {
        CHECK(rules::PercentInsteadOfLap(1, 1), "a race of one lap");
        CHECK(rules::PercentInsteadOfLap(4, 1), "any race type, one lap");
        for (uint32_t laps : { 0u, 2u, 3u, 10u })
            CHECK(!rules::PercentInsteadOfLap(1, laps), "%u laps keep LAP x/y", laps);
        CHECK(!rules::PercentInsteadOfLap(0, 1), "no race (type 0)");
    }

    void TestPercentRow()
    {
        const settings::Option& o = settings::Info(Id::PercentComplete1Lap);
        CHECK(o.id == Id::PercentComplete1Lap, "the row's id");
        CHECK(std::string_view(o.table) == "fixes" && std::string_view(o.key) == "percent_complete_1_lap_races",
            "[fixes] percent_complete_1_lap_races: [%s] %s", o.table, o.key);
        CHECK(std::string_view(o.label) == "Percent Complete in 1-Lap Races", "label %s", o.label);
        for (const char* text : { o.key, o.label, o.description, o.env })
            CHECK(!Contains(text, "arbon"), "no other game's name: %s", text);
        CHECK(o.category == settings::Category::Fixes && o.type == settings::Type::Bool, "a Fixes on/off row");
        CHECK(o.apply == settings::Apply::Live && !o.hidden, "live, shown");
        CHECK(o.env && std::string_view(o.env) == "NFSMW_FIX_RACE_PROGRESS", "NFSMW_FIX_RACE_PROGRESS (the PR's)");
        CHECK(settings::DefaultValue(Id::PercentComplete1Lap) == 0, "off by default");
        CHECK(Contains(o.description, "LAP 1/1") && Contains(o.description, "COMPLETE %"), "says both: %s", o.description);

        ClearEnv();
        CHECK(settings::Load(AbsentFile()) && !settings::GetBool(Id::PercentComplete1Lap), "no file: off");
        SetEnv("NFSMW_FIX_RACE_PROGRESS", "1");
        CHECK(settings::Load(AbsentFile()) && settings::GetBool(Id::PercentComplete1Lap), "the variable: on");
        ClearEnv();
    }

    // Skip EA Trax In-Game: what each HUD action becomes.
    void TestTraxRule()
    {
        using rules::TraxSkip;
        constexpr uint32_t up = rules::kActionEngage, down = rules::kActionPadDown, none = rules::kActionNone;
        constexpr uint32_t others[] = { 0x01, 0x2F, 0x31 };  // other HUD actions (not 0x33 Next Song)

        // Off: every action as it was, anywhere.
        for (bool race : { false, true })
            for (bool pursuit : { false, true })
                for (uint32_t a : { up, down, 0x33u, others[0], others[1], others[2] })
                {
                    const rules::TraxChoice c = TraxSkip(false, a, race, pursuit);
                    CHECK(c.action == a && !c.nextSong, "off: action %02X as it was (race %d, pursuit %d)", a, race, pursuit);
                }
        // On, free roam (pursuit or not): the original's D-pad; Next Song (0x33) skips.
        for (bool pursuit : { false, true })
        {
            for (uint32_t a : { up, down })
            {
                const rules::TraxChoice c = TraxSkip(true, a, false, pursuit);
                CHECK(c.action == a && !c.nextSong, "free roam: action %02X as it was (pursuit %d)", a, pursuit);
            }
            const rules::TraxChoice ns = TraxSkip(true, rules::kActionNextSong, false, pursuit);
            CHECK(ns.action == none && ns.nextSong, "free roam, Next Song (0x33): next song (pursuit %d)", pursuit);
        }
        // On, in a race: Up = the next song and nothing else, Down = Up's standings, 0x33 = next song.
        rules::TraxChoice c = TraxSkip(true, up, true, false);
        CHECK(c.action == none && c.nextSong, "race, D-pad Up: the next song, no standings");
        c = TraxSkip(true, down, true, false);
        CHECK(c.action == up && !c.nextSong, "race, D-pad Down: the standings");
        c = TraxSkip(true, rules::kActionNextSong, true, false);
        CHECK(c.action == none && c.nextSong, "race, Next Song (0x33): the next song");
        // In a race during a pursuit: no D-pad Up song (the game blocks Engage there), standings on Down, 0x33 skips.
        c = TraxSkip(true, up, true, true);
        CHECK(c.action == none && !c.nextSong, "race in a pursuit, D-pad Up: nothing");
        c = TraxSkip(true, down, true, true);
        CHECK(c.action == up && !c.nextSong, "race in a pursuit, D-pad Down: the standings");
        c = TraxSkip(true, rules::kActionNextSong, true, true);
        CHECK(c.action == none && c.nextSong, "race in a pursuit, Next Song (0x33): next song");
        // Every other action, on, in a race: untouched.
        for (uint32_t a : others)
        {
            c = TraxSkip(true, a, true, false);
            CHECK(c.action == a && !c.nextSong, "race: action %02X untouched", a);
        }
    }

    void TestTraxRow()
    {
        const settings::Option& o = settings::Info(Id::InGameTraxSkip);
        CHECK(o.id == Id::InGameTraxSkip, "the row's id");
        CHECK(std::string_view(o.table) == "fixes" && std::string_view(o.key) == "in_game_trax_skip",
            "[fixes] in_game_trax_skip (the PR's): [%s] %s", o.table, o.key);
        CHECK(o.category == settings::Category::Fixes && o.type == settings::Type::Bool, "a Fixes on/off row");
        CHECK(o.apply == settings::Apply::Live && !o.hidden, "live, shown");
        CHECK(o.env && std::string_view(o.env) == "NFSMW_FIX_TRAX_SKIP", "NFSMW_FIX_TRAX_SKIP (the PR's)");
        CHECK(settings::DefaultValue(Id::InGameTraxSkip) == 0, "off by default");
        CHECK(Contains(o.description, "Enter Shop / Engage Event") && Contains(o.description, "Blacklist"),
            "says the race song/standings operations: %s", o.description);
        CHECK(Contains(o.description, "Next Song") && Contains(o.description, "free roam Engage / Blacklist stays unchanged"),
            "says free roam Next Song & Engage/Blacklist: %s", o.description);
        CHECK(!Contains(o.description, "Modern") && !Contains(o.description, "RB"), "no Modern Gamepad Layouts left: %s", o.description);
    }

    // Intro Videos at Original: the boot sequence's next screen always runs
    // the original (v0.2.7's); the other values skip it only when r3 is 0.
    void TestBootNextScreenRule()
    {
        for (uint32_t r3 : { 0u, 1u, 0x82000000u })
            CHECK(rules::BootNextScreenOriginal(true, r3), "Original: the original, r3 %08X", r3);
        CHECK(!rules::BootNextScreenOriginal(false, 0), "a skip and r3 0: not the original");
        CHECK(rules::BootNextScreenOriginal(false, 0x82000000u), "a skip and a sequence: the original");
        CHECK(settings::DefaultValue(Id::IntroVideos) == double(int32_t(settings::IntroVideos::Original)), "Intro Videos: Original by default");
    }

    // Fix Speed Camera Signs: the two lost signs get the road's height, once;
    // every other sign, and every other kind at the same place, stays.
    void TestSignRule()
    {
        using rules::SignHeight;
        CHECK(SignHeight(13, 1890.6f, 1913.6f, 142.4f) == 149.7f, "Blacklist 7: up onto the street");
        CHECK(SignHeight(13, 3635.9f, 703.2f, -2.3f) == -10.8f, "Blacklist 8: down into the tunnel");
        CHECK(SignHeight(13, 1890.63f, 1913.57f, 142.38f) == 149.7f, "the game's numbers aren't rounded");
        for (const rules::LostSign& s : rules::kLostSigns)
        {
            CHECK(SignHeight(13, s.x, s.y, s.road) == s.road, "put right once: stays");
            for (uint32_t type : { 1u, 8u, 9u, 10u, 11u, 12u, 14u })
                CHECK(SignHeight(type, s.x, s.y, s.was) == s.was, "type %u isn't a speed camera's", type);
            CHECK(SignHeight(13, s.x + 1, s.y, s.was) == s.was && SignHeight(13, s.x, s.y - 1, s.was) == s.was, "a metre beside: another sign");
            CHECK(SignHeight(13, s.x, s.y, s.was + 1) == s.was + 1, "another height: another sign");
        }
        // Some of the other 37, as the game lists them.
        constexpr float others[][3] = { { 2057.7f, -160.1f, 107.1f }, { 2886.2f, 2236.9f, 100.4f }, { 1642.2f, -82.6f, 100.3f },
            { 4678.4f, 575.4f, 5.8f }, { -330.8f, 2335.2f, 240.4f }, { 4130.2f, 2701.9f, 16.2f }, { 326.2f, -433.4f, 122.7f } };
        for (const auto& s : others)
            CHECK(SignHeight(13, s[0], s[1], s[2]) == s[2], "the sign at %.1f %.1f stays at %.1f", s[0], s[1], s[2]);
    }

    void TestSignRow()
    {
        const settings::Option& o = settings::Info(Id::FixSpeedCameraSigns);
        CHECK(o.id == Id::FixSpeedCameraSigns, "the row's id");
        CHECK(std::string_view(o.table) == "fixes" && std::string_view(o.key) == "fix_speed_camera_signs", "[%s] %s", o.table, o.key);
        CHECK(o.category == settings::Category::Fixes && o.type == settings::Type::Bool, "a Fixes on/off row");
        CHECK(o.apply == settings::Apply::Restart && !o.hidden, "from the next start (a sign is made with its piece of road), shown");
        CHECK(settings::DefaultValue(Id::FixSpeedCameraSigns) == 0, "off by default");
        CHECK(!settings::GetBool(Id::FixSpeedCameraSigns), "nothing loaded yet: off");
        // The first Load is the launch, and a row of this kind keeps its value.
        ClearEnv();
        SetEnv("NFSMW_FIX_SPEED_CAMERA_SIGNS", "1");
        CHECK(settings::Load(AbsentFile()) && settings::GetBool(Id::FixSpeedCameraSigns), "the variable at the launch: on");
        ClearEnv();
        CHECK(settings::Load(AbsentFile()) && settings::GetBool(Id::FixSpeedCameraSigns), "a later load: as at the launch");
    }

    void TestBusDepotGlassRow()
    {
        const settings::Option& o = settings::Info(Id::FixBusDepotGlass);
        CHECK(o.id == Id::FixBusDepotGlass, "the row's id");
        CHECK(std::string_view(o.table) == "fixes" && std::string_view(o.key) == "fix_bus_depot_glass", "[%s] %s", o.table, o.key);
        CHECK(o.category == settings::Category::Fixes && o.type == settings::Type::Bool, "a Fixes on/off row");
        CHECK(o.apply == settings::Apply::Live && !o.hidden, "live fix in Settings > Fixes, shown");
        CHECK(settings::DefaultValue(Id::FixBusDepotGlass) == 1, "on by default, the one fix that is");
        ClearEnv();
        CHECK(settings::Load(AbsentFile()) && settings::GetBool(Id::FixBusDepotGlass), "no settings file yet: on");
        SetEnv("NFSMW_FIX_BUS_DEPOT_GLASS", "0");
        CHECK(settings::Load(AbsentFile()) && !settings::GetBool(Id::FixBusDepotGlass), "the variable turns it off");
        ClearEnv();
    }

    // Unlock All Content: a developer variable only (no row, no key, nothing
    // saved); the rows decided out stay out.
    void TestUnlockAndTheRowsOut()
    {
        CHECK(!rules::EnvOn(nullptr) && !rules::EnvOn("") && !rules::EnvOn("0"), "unset, empty or 0: off");
        CHECK(rules::EnvOn("1") && rules::EnvOn("yes"), "1 (or anything else): on");
        constexpr std::string_view out[] = {
            "unlock_all_things", "longer_alias_names", "modern_gamepad_layouts", "show_hud_on_lookback",
            "hide_subtitle_background", "nfsu2_loyalty_bonus", "max_performance_on_shop", "world_map_anywhere",
            "carbon_style_lap_progress",
        };
        int fixesRows = 0;
        for (const settings::Option& o : settings::Options())
        {
            CHECK(!(o.env && std::string_view(o.env) == "NFSMW_FIX_UNLOCK_ALL"), "%s.%s: NFSMW_FIX_UNLOCK_ALL is no row's", o.table, o.key);
            CHECK(!Contains(o.key, "unlock") && !Contains(o.label, "Unlock"), "%s.%s: no Unlock row", o.table, o.key);
            if (o.category != settings::Category::Fixes)
                continue;
            fixesRows++;
            for (std::string_view key : out)
                CHECK(std::string_view(o.key) != key, "%s: decided out", o.key);
        }
        CHECK(fixesRows == 17, "the Fixes page: 17 rows (12 + the three back + camera signs + bus depot glass), %d", fixesRows);
    }
}

int main()
{
    TestSignRow();  // first: it needs the process's first Load
    TestBusDepotGlassRow();
    TestTwoClocks();
    TestMirrorRule();
    TestMirrorRow();
    TestPercentRule();
    TestPercentRow();
    TestTraxRule();
    TestTraxRow();
    TestBootNextScreenRule();
    TestSignRule();
    TestUnlockAndTheRowsOut();

    if (g_failures)
    {
        printf("fixes_rows_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("fixes_rows_test: all passed\n");
    return 0;
}
