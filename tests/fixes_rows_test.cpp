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
        constexpr uint32_t others[] = { 0x01, 0x2F, 0x31, 0x33 };  // other actions (0x33: the HUD's next song)

        // Off: every action as it was, anywhere.
        for (bool race : { false, true })
            for (bool pursuit : { false, true })
                for (uint32_t a : { up, down, others[0], others[1], others[2], others[3] })
                {
                    const rules::TraxChoice c = TraxSkip(false, a, race, pursuit);
                    CHECK(c.action == a && !c.nextSong, "off: action %02X as it was (race %d, pursuit %d)", a, race, pursuit);
                }
        // On, free roam (pursuit or not): the original's D-pad.
        for (bool pursuit : { false, true })
            for (uint32_t a : { up, down })
            {
                const rules::TraxChoice c = TraxSkip(true, a, false, pursuit);
                CHECK(c.action == a && !c.nextSong, "free roam: action %02X as it was (pursuit %d)", a, pursuit);
            }
        // On, in a race: Up = the next song and nothing else, Down = Up's standings.
        rules::TraxChoice c = TraxSkip(true, up, true, false);
        CHECK(c.action == none && c.nextSong, "race, D-pad Up: the next song, no standings");
        c = TraxSkip(true, down, true, false);
        CHECK(c.action == up && !c.nextSong, "race, D-pad Down: the standings");
        // In a race during a pursuit: no song (the game blocks Engage there), standings on Down.
        c = TraxSkip(true, up, true, true);
        CHECK(c.action == none && !c.nextSong, "race in a pursuit, D-pad Up: nothing");
        c = TraxSkip(true, down, true, true);
        CHECK(c.action == up && !c.nextSong, "race in a pursuit, D-pad Down: the standings");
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
        CHECK(Contains(o.description, "standings move from D-pad Up to D-pad Down"), "says the standings move: %s", o.description);
        CHECK(Contains(o.description, "Free roam is unchanged"), "says free roam stays: %s", o.description);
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
        CHECK(fixesRows == 15, "the Fixes page: 15 rows (12 + the three back), %d", fixesRows);
    }
}

int main()
{
    TestMirrorRule();
    TestMirrorRow();
    TestPercentRule();
    TestPercentRow();
    TestTraxRule();
    TestTraxRow();
    TestBootNextScreenRule();
    TestUnlockAndTheRowsOut();

    if (g_failures)
    {
        printf("fixes_rows_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("fixes_rows_test: all passed\n");
    return 0;
}
