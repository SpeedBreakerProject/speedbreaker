// Tests for gpu::store (runtime/gpu/shader_store.h): a store of finished
// pipelines with a hole in it isn't handed to the driver, one that two starts
// in a row didn't survive is left out once, a cut or holed .spv is compiled
// again, and an earlier version's store is taken over and left alone. From the
// repo root:
//   clang++ -std=c++20 -O2 -UNDEBUG -Iruntime tests/shader_store_test.cpp -o build/shader_store_test
//   build/shader_store_test
#include <gpu/shader_store.h>

#include <algorithm>

using namespace gpu::store;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::vector<uint8_t> Store(size_t bytes, uint32_t seed)
{
    std::vector<uint8_t> out(bytes);
    uint32_t x = seed;
    for (uint8_t& b : out)
    {
        x = x * 1664525u + 1013904223u;
        b = uint8_t(x >> 24);
    }
    return out;
}

static void Sums()
{
    const std::vector<uint8_t> a = Store(100003, 1), b = Store(120000, 2), c = Store(130001, 3);
    const std::string text = SumTextForSave(SumOf(a), std::nullopt);
    auto Is = [](const std::vector<uint8_t>& data, const std::optional<std::string>& sums) { return Check(SumOf(data), sums); };
    CHECK(Is(a, std::nullopt) == Whole::Unknown, "no sums");
    CHECK(Is(a, text) == Whole::Yes, "as saved");
    CHECK(Is(a, "") == Whole::No && Is(a, std::string(23, '\0')) == Whole::No, "a sum file emptied or zeroed by the same power cut");
    // What a computer switched off can leave: a hole of zeros, a cut end, old bytes; one bit.
    std::vector<uint8_t> hole = a, cut = a, bit = a;
    std::fill(hole.begin() + 4096, hole.begin() + 8192, uint8_t(0));
    cut.resize(65536);
    CHECK(Is(hole, text) == Whole::No, "a hole of zeros");
    CHECK(Is(cut, text) == Whole::No, "a cut end");
    for (size_t at : { size_t(0), size_t(31), size_t(32), size_t(50000), a.size() - 1 })
    {
        bit = a;
        bit[at] ^= 0x10;
        CHECK(Is(bit, text) == Whole::No, "one bit at %zu", at);
    }
    // The lanes don't stand in for each other: two blocks swapped, two words of a block swapped.
    std::vector<uint8_t> swapped = a;
    std::swap_ranges(swapped.begin(), swapped.begin() + 32, swapped.begin() + 32);
    CHECK(Is(swapped, text) == Whole::No, "blocks swapped");
    swapped = a;
    std::swap_ranges(swapped.begin(), swapped.begin() + 8, swapped.begin() + 8);
    CHECK(Is(swapped, text) == Whole::No, "words swapped");
    CHECK(Hash(nullptr, 0) != Hash(a.data(), 1), "nothing");

    // Three saves, switched off between the sums and the store at each: the
    // store on disk is always one of the two named. The second save's store
    // can't be written at first (a full disk): the first one stays good.
    std::string sums;
    const std::vector<uint8_t>* onDisk = nullptr;
    auto Save = [&](const std::vector<uint8_t>& next, bool written) {
        sums = SumTextForSave(SumOf(next), onDisk ? std::optional(SumOf(*onDisk)) : std::nullopt);
        if (onDisk)
            CHECK(Is(*onDisk, sums) == Whole::Yes, "the sums are there, the store isn't yet");
        if (written)
            onDisk = &next;
        CHECK(Is(*onDisk, sums) == Whole::Yes, "afterwards");
    };
    Save(a, true);
    Save(b, false);
    Save(c, false);
    CHECK(onDisk == &a, "two saves failed");
    Save(b, true);
    Save(c, true);
    CHECK(ReadSums(sums).size() == 2, "%zu lines", ReadSums(sums).size());
    CHECK(Is(a, sums) == Whole::No, "the one before the last two");
    CHECK(ReadSums(SumTextForSave(SumOf(c), SumOf(c))).size() == 1, "the same store again: one line");

    // The text.
    CHECK(SumText({ { 5, 0xAB } }) == "1 5 00000000000000ab\n", "%s", SumText({ { 5, 0xAB } }).c_str());
    CHECK(ReadSums("").empty() && ReadSums("2 5 ab\n").empty() && ReadSums("1 5 ab").empty() && ReadSums(std::string(40, '\0')).empty(),
        "empty, another format, cut off, zeros");
    CHECK(ReadSums("1 5 ab\nrubbish\n") == std::vector<Sum>({ { 5, 0xAB } }), "a good line, then rubbish");
}

static void Starts()
{
    // Crash, crash, left out; the start without it draws its ten seconds: from the beginning.
    int file = 0;
    Start s = Begin(file);
    CHECK(s.use && s.starts == 1, "the first");
    s = Begin(file = s.starts);
    CHECK(s.use && s.starts == 2, "after one that ended early");
    s = Begin(file = s.starts);
    CHECK(!s.use && s.starts == 0, "after two");
    s = Begin(file = s.starts);
    CHECK(s.use && s.starts == 1, "the next one tries again");
    CHECK(ReadStarts("2\n") == 2 && ReadStarts("") == 0 && ReadStarts("-3") == 0 && ReadStarts("x") == 0 && ReadStarts("99999") == 0, "the file");
}

// The files themselves: v0.2.10 (one file, no sums) and this version by turns
// on one folder, as a player does who goes back once and returns.
static void Files()
{
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / ("shader_store_test_" + std::to_string(std::rand()) + std::to_string(uintptr_t(&g_failures) & 0xFFFF));
    fs::remove_all(folder);
    fs::create_directories(folder);
    auto Put = [&](const char* name, const std::vector<uint8_t>& data) {
        FILE* f = std::fopen((folder / name).string().c_str(), "wb");
        CHECK(f && std::fwrite(data.data(), 1, data.size(), f) == data.size() && std::fclose(f) == 0, "%s", name);
    };
    auto Text = [&](const char* name) -> std::optional<std::string> {
        FILE* f = std::fopen((folder / name).string().c_str(), "rb");
        if (!f)
            return std::nullopt;
        char text[256];
        const size_t n = std::fread(text, 1, sizeof(text), f);
        std::fclose(f);
        return std::string(text, n);
    };
    // As CreatePipelineCache: what the driver gets, or nothing; `onDisk` as s_storeOnDisk.
    std::optional<Sum> onDisk;
    auto Start = [&](const std::vector<uint8_t>& want, bool before, const char* what) {
        const Loaded store = Load(folder);
        CHECK(store.data == want && store.before == before, "%s: %zu bytes%s", what, store.data.size(), store.before ? ", an earlier version's" : "");
        onDisk.reset();
        if (!store.data.empty() && !store.before)
        {
            onDisk = SumOf(store.data);
            CHECK(Check(*onDisk, Text(kSums)) == Whole::Yes, "%s: whole", what);
        }
    };
    // As SavePipelineCache.
    auto Save = [&](const std::vector<uint8_t>& next) {
        const std::string sums = SumTextForSave(SumOf(next), onDisk);
        Put(kSums, std::vector<uint8_t>(sums.begin(), sums.end()));
        Put(kFile, next);
        onDisk = SumOf(next);
    };
    const std::vector<uint8_t> old1 = Store(50001, 4), old2 = Store(50002, 5), ours1 = Store(60001, 6), ours2 = Store(60002, 7);
    Start({}, false, "a new player");
    Put(kFileBefore, old1);
    Start(old1, true, "after the update");
    Put(kSums, { 'x' });  // switched off between the first save's sums and its store: the old one is still taken
    Start(old1, true, "after the update, once more");
    Save(ours1);
    Start(ours1, false, "the next start");
    Put(kFileBefore, old2);  // back to v0.2.10 once, which saves its own
    Start(ours1, false, "after going back once");
    Save(ours2);
    Start(ours2, false, "the start after that");
    CHECK(Load(folder).data != old2 && Text(kFileBefore)->size() == 256, "v0.2.10's is still there");
    Put(kFile, {});
    CHECK(Load(folder).before && Load(folder).data == old2, "ours emptied by a power cut: the earlier version's");
    std::vector<uint8_t> hole = ours2;
    std::fill(hole.begin() + 4096, hole.begin() + 8192, uint8_t(0));
    Put(kFile, hole);
    CHECK(!Load(folder).before && Check(SumOf(Load(folder).data), Text(kSums)) == Whole::No, "ours with a hole in it is seen");
    fs::remove_all(folder);
}

static void Spirv()
{
    auto op = [](uint32_t code, uint32_t length) { return length << 16 | code; };
    // Header (magic, version 1.5, generator, bound, 0); OpCapability Shader; OpMemoryModel; OpFunctionEnd.
    const std::vector<uint32_t> good = { 0x07230203u, 0x00010500u, 0, 9, 0, op(17, 2), 1, op(14, 3), 0, 1, op(56, 1) };
    CHECK(SpirvWhole(good.data(), good.size()), "whole");
    for (size_t n = 0; n < good.size(); n++)
        CHECK(!SpirvWhole(good.data(), n), "cut to %zu words", n);
    for (size_t at : { size_t(0), size_t(3), size_t(5), size_t(7), size_t(10) })
    {
        std::vector<uint32_t> hole = good;
        hole[at] = 0;
        CHECK(!SpirvWhole(hole.data(), hole.size()), "a zero at %zu", at);
    }
    std::vector<uint32_t> longer = good;
    longer.push_back(0);
    CHECK(!SpirvWhole(longer.data(), longer.size()), "a word too many");
    longer = good;
    longer[7] = op(14, 60000);
    CHECK(!SpirvWhole(longer.data(), longer.size()), "an instruction past the end");
}

int main()
{
    Sums();
    Starts();
    Files();
    Spirv();
    printf(g_failures ? "shader_store_test: %d FAILURES\n" : "shader_store_test: all passed\n", g_failures);
    return g_failures != 0;
}
