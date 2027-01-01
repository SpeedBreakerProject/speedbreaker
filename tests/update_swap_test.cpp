// Tests for update/swap.h: the plan's text, SHA256SUMS, what changes places,
// and the swap itself on made-up folders, cut off after every single change
// on disk and finished by the next start (the SteamOS launcher's copy of
// the same steps: launcher_swap_test.sh). From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/update_swap_test.cpp runtime/update/swap.cpp runtime/download/unpack.cpp
//     runtime/download/inflate.cpp runtime/update/json.cpp runtime/install/sha256.cpp runtime/platform/posix/file_io.cpp -o build/update_swap_test
//   build/update_swap_test <scratch folder>
#include <update/swap.h>

#include <install/sha256.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; \
    printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace fs = std::filesystem;
using namespace update::swap;

static void Put(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

static std::string Get(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}

// Every path below a folder with its text ("/" for a folder).
static std::map<std::string, std::string> State(const fs::path& root)
{
    std::map<std::string, std::string> out;
    for (const auto& e : fs::recursive_directory_iterator(root))
        out[e.path().lexically_relative(root).generic_string()] = e.is_directory() ? "/" : Get(e.path());
    return out;
}

static std::string Sha(const std::string& text)
{
    return install::ToHex(install::Sha256Of(text.data(), text.size()));
}

// A version's files, with its SHA256SUMS.
static std::vector<Sum> Version(const fs::path& root, const std::string& v, std::initializer_list<const char*> names)
{
    std::vector<Sum> sums;
    std::string text;
    for (const char* name : names)
    {
        const std::string body = v + " " + name + "\n";
        Put(root / name, body);
        sums.push_back({ Sha(body), name });
        text += sums.back().sha256 + "  " + name + "\n";
    }
    Put(root / "SHA256SUMS", text);
    return sums;
}

static void PlanText()
{
    const std::string hash(64, 'a');
    auto sums = [&](std::initializer_list<const char*> names) {
        std::vector<Sum> out;
        for (const char* n : names)
            out.push_back({ hash, n });
        return out;
    };
    const auto v1 = sums({ "README.md", "VERSION", "lib/SpeedBreaker", "lib/a.so", "licenses/x.txt", "old.json", "speedbreaker.sh" });
    const auto v2 = sums({ "README.md", "VERSION", "lib/SpeedBreaker", "lib/cxx/c.so", "licenses/x.txt", "new.txt", "speedbreaker.sh" });
    Plan forward, back, read;
    std::string error;
    CHECK(MakePlans("v1", "v2", v1, v2, "speedbreaker.sh", false, forward, back, error), "%s", error.c_str());
    // The launcher test's own text: both read the same plan.
    const std::string want = "speedbreaker-swap 1\nfrom v1\nto v2\nkeep\ndir lib\ndir licenses\nfile README.md\nfile SHA256SUMS\n"
        "file VERSION\nfile new.txt\ngone old.json\nfile speedbreaker.sh\nend\n";
    CHECK(Format(forward) == want, "got:\n%s", Format(forward).c_str());
    const std::string wantBack = "speedbreaker-swap 1\nfrom v2\nto v1\ndrop\ndir lib\ndir licenses\nfile README.md\nfile SHA256SUMS\n"
        "file VERSION\nfile old.json\ngone new.txt\nfile speedbreaker.sh\nend\n";
    CHECK(Format(back) == wantBack, "got:\n%s", Format(back).c_str());
    CHECK(Parse(want, read, error) && read == forward, "%s", error.c_str());
    CHECK(Parse(wantBack, read, error) && read == back, "%s", error.c_str());
    // Windows: the exe first.
    CHECK(MakePlans("v1", "v2", v1, v2, "speedbreaker.sh", true, forward, back, error) && forward.entries[0].name == "speedbreaker.sh" &&
        back.entries[0].name == "speedbreaker.sh" && forward.entries.size() == 8, "first");

    auto no = [&](std::string text, const char* what) { CHECK(!Parse(text, read, error) && !error.empty(), "%s", what); };
    auto with = [&](const std::string& from, const std::string& to) { std::string t = want; t.replace(t.find(from), from.size(), to); return t; };
    no("", "empty");
    no(want.substr(0, want.size() - 4), "no end");
    no(want.substr(0, want.size() - 1), "no last line end");
    no(want + "dir x\n", "after the end");
    no(with("swap 1", "swap 2"), "another format");
    no(with("keep", "perhaps"), "keep or drop");
    no(with("from v1", "from v 1"), "a tag with a space");
    no(with("dir lib\n", "link lib\n"), "an unknown step");
    for (const char* bad : { "data", "Data", "cache", "CACHE", "portable.txt", "game", "save", "..", ".update", "lib/cxx", "a b", "", "licenses" })
        no(with("dir lib\n", std::string("dir ") + bad + "\n"), bad);

    CHECK(!MakePlans("v1", "v2", v1, sums({ "speedbreaker.sh", "data/x" }), "speedbreaker.sh", false, forward, back, error), "the player's data in a list");
    CHECK(!MakePlans("v1", "v2", v1, sums({ "README.md" }), "speedbreaker.sh", false, forward, back, error), "no program");
    CHECK(!MakePlans("v1", "v2", v1, sums({ "speedbreaker.sh", "README.md/x" }), "speedbreaker.sh", false, forward, back, error), "a file becomes a folder");
    CHECK(!MakePlans("v1", "v2", v1, sums({ "speedbreaker.sh", "Readme.md" }), "speedbreaker.sh", false, forward, back, error) &&
        error.find("case") != std::string::npos, "a name of which only the case has changed");
    CHECK(!MakePlans("", "v2", v1, v2, "speedbreaker.sh", false, forward, back, error), "no tag");
}

static void Sums()
{
    std::vector<Sum> out;
    std::string error;
    const std::string hash(64, 'A');
    CHECK(ParseSums(hash + "  lib/SpeedBreaker\n" + hash + " *README.md\r\n" + hash + "  VERSION", out, error) && out.size() == 3 &&
        out[0].sha256 == std::string(64, 'a') && out[1].path == "README.md", "%s", error.c_str());
    for (const char* bad : { "/etc/passwd", "../x", "lib/../x", "lib//x", "lib/", "a b", "lib/.hidden", "C:\\x", "" })
        CHECK(!ParseSums(hash + "  " + bad + "\n", out, error), "%s", bad);
    CHECK(!ParseSums(hash + "  a\n" + hash + "  a\n", out, error), "twice");
    CHECK(ParseSums(hash + "  lib/cxx/libstdc++.so.6\n" + hash + "  licenses/libstdc++/GPL-3.0-or-later.txt\n", out, error) &&
        out[0].path == "lib/cxx/libstdc++.so.6", "the packages' own names: %s", error.c_str());
    CHECK(!ParseSums(hash + " a\n", out, error) && !ParseSums(hash.substr(1) + "  a\n", out, error) && !ParseSums("\n", out, error) &&
        !ParseSums("", out, error), "malformed");
}

static void Trees(const fs::path& scratch)
{
    const fs::path d = scratch / "tree";
    auto sums = Version(d, "v2", { "speedbreaker.sh", "lib/SpeedBreaker", "lib/cxx/c.so" });
    CHECK(CheckTree(d, sums).empty(), "%s", CheckTree(d, sums).c_str());
    Put(d / "lib/extra", "x");
    CHECK(CheckTree(d, sums).find("lib/extra isn't in") == 0, "%s", CheckTree(d, sums).c_str());
    fs::remove(d / "lib/extra");
    Put(d / "lib/cxx/c.so", "v2 lib/cxx/c.sO\n");
    CHECK(CheckTree(d, sums) == "lib/cxx/c.so doesn't have its checksum", "%s", CheckTree(d, sums).c_str());
    fs::remove(d / "lib/cxx/c.so");
    CHECK(CheckTree(d, sums) == "lib/cxx/c.so is missing", "%s", CheckTree(d, sums).c_str());
#ifndef _WIN32
    fs::create_symlink("../SpeedBreaker", d / "lib/cxx/c.so");
    CHECK(CheckTree(d, sums) == "lib/cxx/c.so is neither a file nor a folder", "%s", CheckTree(d, sums).c_str());
#endif
    CHECK(!CheckTree(scratch / "nothing", sums).empty(), "no folder");
}

static const std::map<std::string, std::string> kPlayers = { { "data/save/NAME", "a save" }, { "cache/c", "a cache" }, { "portable.txt", "" },
    { "My game.iso", "an image" }, { "last-run.log", "a log" } };

static void Installed(const fs::path& root, bool programFirst)
{
    auto v1 = Version(root, "v1", { "speedbreaker.sh", "README.md", "VERSION", "old.json", "lib/SpeedBreaker", "lib/a.so", "lib/b.so", "licenses/x.txt" });
    for (const auto& [name, text] : kPlayers)
        Put(root / name, text);
    auto v2 = Version(root / ".update/incoming", "v2", { "speedbreaker.sh", "README.md", "VERSION", "new.txt", "lib/SpeedBreaker", "lib/a.so", "lib/c.so", "licenses/x.txt" });
    Put(root / ".update/ready", "v2");
    Plan forward, back;
    std::string error;
    CHECK(MakePlans("v1", "v2", v1, v2, "speedbreaker.sh", programFirst, forward, back, error), "%s", error.c_str());
    CHECK(Begin(root, forward, back, error), "%s", error.c_str());
}

// The work (`go`, given a cut) in one go from `start`, then with every cut;
// each time the next start (`next`) must come to the same end.
template <class Go, class Next>
static std::map<std::string, std::string> EveryCut(const char* name, const fs::path& scratch, const fs::path& start, Go&& go, Next&& next)
{
    const fs::path whole = scratch / (std::string(name) + "-whole"), d = scratch / "cut";
    auto trialless = [](std::map<std::string, std::string> s) { s.erase(".update/trial"); return s; };
    fs::copy(start, whole, fs::copy_options::recursive);
    go(whole, [] { return false; });
    const auto want = State(whole);
    int cuts = 0;
    for (int at = 1; at < 80; at++)
    {
        fs::remove_all(d);
        fs::copy(start, d, fs::copy_options::recursive);
        int n = 0;
        go(d, [&] { return ++n == at; });
        if (n < at)
            break;
        cuts++;
        CHECK(fs::exists(d / "speedbreaker.sh"), "%s, cut after %d: nothing to start", name, at);
        next(d);
        const auto got = State(d);
        CHECK(trialless(got) == trialless(want), "%s, cut after %d: another end", name, at);
        if (trialless(got) != trialless(want))
            for (const auto& [path, text] : got)
                if (auto it = want.find(path); it == want.end() || it->second != text)
                    printf("    %s\n", path.c_str());
    }
    CHECK(cuts > 8, "%s: only %d cuts", name, cuts);
    printf("%s: %d cuts\n", name, cuts);
    return want;
}

static void Swaps(const fs::path& scratch, bool programFirst)
{
    const fs::path start = scratch / (programFirst ? "first" : "last");
    Installed(start, programFirst);
    const auto before = State(start);
    auto finish = [](const fs::path& d, const std::function<bool()>& cut) { Finish(d, cut); };
    auto next = [](const fs::path& d) {
        Finished f = Finish(d);
        CHECK(f.outcome != Outcome::Failed, "%s", f.detail.c_str());
    };
    const std::string update = programFirst ? "update-first" : "update-last";
    auto after = EveryCut(update.c_str(), scratch, start, finish, next);
    for (const char* name : { "speedbreaker.sh", "README.md", "VERSION", "new.txt", "lib/SpeedBreaker", "lib/c.so", "licenses/x.txt" })
        CHECK(after[name] == std::string("v2 ") + name + "\n", "%s: %s", name, after[name].c_str());
    CHECK(!after.contains("old.json") && !after.contains("lib/b.so"), "files v2 doesn't have");
    for (const auto& [name, text] : kPlayers)
        CHECK(after.contains(name) && after[name] == text, "the player's %s", name.c_str());
    for (const char* name : { "speedbreaker.sh", "old.json", "lib/b.so" })
        CHECK(after[std::string(".update/previous/") + name] == std::string("v1 ") + name + "\n", "%s isn't kept", name);
    for (const char* name : { "incoming", "outgoing", "ready", "swap", "back.new" })
        CHECK(!after.contains(std::string(".update/") + name), "%s is left over", name);
    const fs::path updated = scratch / (update + "-whole");
    CHECK(PreviousTag(updated, "v2") == "v1" && after[".update/trial"] == "0\n", "kept, on trial");
    CHECK(PreviousTag(updated, "v3").empty() && PreviousTag(updated, "").empty(), "kept from another version");

    // The folder from before the update, without .update.
    auto was = before;
    std::erase_if(was, [](const auto& e) { return e.first.starts_with(".update"); });
    // Settings > Go Back.
    EndTrial(updated);
    auto back = EveryCut((update + "-goback").c_str(), scratch, updated,
        [](const fs::path& d, const std::function<bool()>& cut) {
            std::string error;
            CHECK(BeginGoBack(d, error), "%s", error.c_str());
            Finish(d, cut);
        }, next);
    std::erase_if(back, [](const auto& e) { return e.first.starts_with(".update"); });
    CHECK(back == was, "going back isn't the folder from before");

    // A version that never shows its picture: two starts, then back by itself.
    const fs::path bad = scratch / (update + "-bad");
    fs::copy(updated, bad, fs::copy_options::recursive);
    Put(bad / ".update/trial", "0\n");
    std::string failed;
    CHECK(!CountTrial(bad, failed) && !CountTrial(bad, failed) && Get(bad / ".update/trial") == "2\n", "two starts");
    // The way back is decided, and can't be carried out: it isn't forgotten,
    // and isn't tried at every single start either.
    const fs::path held = scratch / (update + "-held");
    fs::copy(bad, held, fs::copy_options::recursive);
    for (int round = 0; round < 3; round++)
    {
        CHECK(CountTrial(held, failed) && Pending(held) && CallOff(held, true) && !Pending(held), "round %d: decided and called off", round);
        CHECK(Get(held / ".update/trial") == "1\n" && PreviousTag(held, "v2") == "v1", "round %d: still on trial", round);
        CHECK(!CountTrial(held, failed), "round %d: the start after that runs", round);
    }
    CHECK(CountTrial(held, failed) && Finish(held).outcome == Outcome::Done && Get(held / "README.md") == "v1 README.md\n" && !fs::exists(held / ".update/trial"), "and back in the end");
    // The power went after it was decided: the next start goes on with it.
    const fs::path dark = scratch / (update + "-dark");
    fs::copy(bad, dark, fs::copy_options::recursive);
    CHECK(CountTrial(dark, failed) && Tidy(dark, "v2").empty() && CallOff(dark) && CountTrial(dark, failed) && Finish(dark).outcome == Outcome::Done &&
        Get(dark / "README.md") == "v1 README.md\n", "decided again at once");
    // ... or between its two steps.
    const fs::path between = scratch / (update + "-between");
    fs::copy(bad, between, fs::copy_options::recursive);
    fs::rename(between / ".update/previous", between / ".update/incoming");
    CHECK(PreviousTag(between, "v2").empty() && !Tidy(between, "v2").empty() && PreviousTag(between, "v2") == "v1" && Tidy(between, "v2").empty(), "the kept one is put back");
    CHECK(CountTrial(between, failed) && Finish(between).outcome == Outcome::Done && Get(between / "README.md") == "v1 README.md\n", "and back from there");
    // Another version, put there by hand: it stays, nothing is taken back.
    const fs::path hand = scratch / (update + "-hand");
    fs::copy(bad, hand, fs::copy_options::recursive);
    Put(hand / "README.md", "v3 README.md\n");
    CHECK(!Tidy(hand, "v3").empty() && !CountTrial(hand, failed) && !CountTrial(hand, failed) && !CountTrial(hand, failed) && !Pending(hand) &&
        Get(hand / "README.md") == "v3 README.md\n", "the player's own version");
    for (int cut : { 0, 2, 5, 9 })
    {
        const fs::path part = scratch / (update + "-part");
        fs::remove_all(part);
        fs::copy(start, part, fs::copy_options::recursive);
        int n = 0;
        if (cut)
            Finish(part, [&] { return ++n == cut; });
        CHECK(Tidy(part, "v1").empty() && Tidy(part, "v2").empty() && Pending(part) && PreviousTag(part, "v2").empty(), "cut %d: either of the two goes on", cut);
        auto want = State(part);
        std::erase_if(want, [](const auto& e) { return e.first.starts_with(".update"); });
        CHECK(!Tidy(part, "v3").empty() && !Pending(part) && Finish(part).outcome == Outcome::Nothing, "cut %d: a third one: dropped", cut);
        auto got = State(part);
        CHECK(!got.contains(".update/incoming") && !got.contains(".update/ready") && !got.contains(".update/outgoing"), "cut %d: nothing left over", cut);
        std::erase_if(got, [](const auto& e) { return e.first.starts_with(".update"); });
        CHECK(got == want, "cut %d: the folder stays as the player made it", cut);
    }

    CHECK(CountTrial(bad, failed) && failed == "v2" && Finish(bad).outcome == Outcome::Done, "the third start goes back");
    CHECK(TakeRolledBack(bad) == "v2" && TakeRolledBack(bad).empty(), "told once");
    auto rolled = State(bad);
    std::erase_if(rolled, [](const auto& e) { return e.first.starts_with(".update"); });
    CHECK(rolled == was && !CountTrial(bad, failed), "the folder from before");
    // One whose picture came up is never taken back.
    const fs::path good = scratch / (update + "-good");
    fs::copy(updated, good, fs::copy_options::recursive);
    Put(good / ".update/trial", "0\n");
    CHECK(!CountTrial(good, failed), "a start");
    EndTrial(good);
    for (int i = 0; i < 4; i++)
        CHECK(!CountTrial(good, failed), "start %d", i);

    // Called off while nothing has happened; not any more after that.
    const fs::path off = scratch / (update + "-off");
    fs::copy(start, off, fs::copy_options::recursive);
    CHECK(CallOff(off) && !fs::exists(off / ".update/swap") && fs::exists(off / ".update/ready") && fs::exists(off / ".update/incoming/lib/SpeedBreaker") &&
        Finish(off).outcome == Outcome::Nothing, "called off");
    const fs::path late = scratch / (update + "-late");
    fs::copy(start, late, fs::copy_options::recursive);
    int n = 0;
    Finish(late, [&] { return ++n == 3; });
    CHECK(!CallOff(late) && Finish(late).outcome == Outcome::Done, "too late to call off");
    // Going back, called off: the folder as it was, the way back still there.
    const fs::path backOff = scratch / (update + "-backoff");
    fs::copy(updated, backOff, fs::copy_options::recursive);
    std::string error;
    CHECK(BeginGoBack(backOff, error) && PreviousTag(backOff, "v2").empty() && CallOff(backOff), "going back, called off");
    auto now = State(backOff), then = State(updated);
    std::erase_if(now, [](const auto& e) { return e.first == ".update/trial"; });
    std::erase_if(then, [](const auto& e) { return e.first == ".update/trial"; });
    CHECK( now == then && PreviousTag(backOff, "v2") == "v1" && Finish(backOff).outcome == Outcome::Nothing, "the folder as it was");
    CHECK(BeginGoBack(backOff, error) && Finish(backOff).outcome == Outcome::Done && Get(backOff / "README.md") == "v1 README.md\n", "and back after all");
}

// A player's own folder where the new version brings one of that name.
static void OwnNames(const fs::path& scratch)
{
    const fs::path d = scratch / "own";
    auto v1 = Version(d, "v1", { "speedbreaker.sh", "README.md", "lib/a.so" });
    auto v2 = Version(d / ".update/incoming", "v2", { "speedbreaker.sh", "README.md", "lib/a.so", "mods/HOW.txt", "NEWS.md" });
    Plan forward, back;
    std::string error;
    CHECK(MakePlans("v1", "v2", v1, v2, "speedbreaker.sh", false, forward, back, error) && InTheWay(d, forward, v1).empty(), "nothing in the way");
    Put(d / "mods/mine.txt", "the player's");
    CHECK(InTheWay(d, forward, v1) == "mods", "got \"%s\"", InTheWay(d, forward, v1).c_str());
    fs::remove_all(d / "mods");
    Put(d / "NEWS.md", "the player's");
    CHECK(InTheWay(d, forward, v1) == "NEWS.md", "got \"%s\"", InTheWay(d, forward, v1).c_str());
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        printf("usage: %s <scratch folder>\n", argv[0]);
        return 2;
    }
    const fs::path scratch = argv[1];
    fs::remove_all(scratch);
    fs::create_directories(scratch);
    PlanText();
    Sums();
    Trees(scratch);
    OwnNames(scratch);
    Swaps(scratch, false);
    Swaps(scratch, true);
    fs::remove_all(scratch);
    printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}
