// The runs of plain registers out of a command buffer (gpu/register_runs.h):
// the words come out as WriteRegister would leave them, nothing beside the run
// is touched, and no register that WriteRegister treats specially, or that a
// game reads back, counts as plain. Arguments: gpu/command_processor.cpp and
// video/display_gamma.h, whose special registers must lie below kPlain; then
// any number of folders with the games' generated code, in which nothing may
// reach a register from kPlain on through the CPU's view of them.
//
//   clang++ -std=c++20 -O2 -UNDEBUG -Iruntime tests/register_runs_test.cpp -o /tmp/register_runs_test && /tmp/register_runs_test runtime/gpu/command_processor.cpp runtime/video/display_gamma.h ppc
#include <gpu/register_runs.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(ok, ...) \
    do { if (!(ok)) { printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_failures++; } } while (0)

static std::string Read(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}

static void Words()
{
    std::vector<uint8_t> from(4 * 700 + 64);
    uint32_t random = 7;
    for (uint8_t& b : from)
        b = uint8_t((random = random * 1664525 + 1013904223) >> 24);
    std::vector<uint32_t> to(700 + 64);
    for (uint32_t count = 1; count <= 600; count += count < 90 ? 1 : 51)
        for (uint32_t off = 0; off < 5; off++)       // the buffer's bytes, at any place
            for (uint32_t at = 8; at < 17; at++)     // the registers', at any word
            {
                std::fill(to.begin(), to.end(), 0xCDCDCDCDu);
                gpu::runs::Swap(&to[at], &from[off], count);
                int wrong = 0;
                for (uint32_t i = 0; i < to.size(); i++)
                {
                    uint32_t want = 0xCDCDCDCDu;
                    if (i >= at && i < at + count)
                    {
                        const uint8_t* b = &from[off + (i - at) * 4];
                        want = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
                    }
                    wrong += to[i] != want;
                }
                CHECK(wrong == 0, "%u words from byte %u to word %u: %d wrong", count, off, at, wrong);
            }
}

static void Which()
{
    using gpu::runs::Plain;
    constexpr uint32_t kRegisters = 0x5003;
    CHECK(Plain(0x00012000, 0x2000, 2, kRegisters) && Plain(0x0FFF4000, 0x4000, 0x1000, kRegisters), "plain runs");
    CHECK(!Plain(0x00001FFF, 0x1FFF, 1, kRegisters) && !Plain(0x00021FFF, 0x1FFF, 3, kRegisters), "a run that begins below");
    CHECK(!Plain(0x0001A000, 0x2000, 2, kRegisters), "one register again and again");
    CHECK(Plain(0, 0x5002, 1, kRegisters) && !Plain(0, 0x5002, 2, kRegisters) && !Plain(0, 0x7FFF, 1, kRegisters), "beyond the last register");
}

// Every register that WriteRegister names, and the gamma ramp's.
static void Special(const char* commandProcessor, const char* gamma)
{
    const std::string text = Read(commandProcessor), ramp = Read(gamma);
    const size_t start = text.find("void WriteRegister(uint32_t index, uint32_t value)"), end = text.find("\n        }\n", start);
    CHECK(start != std::string::npos && end != std::string::npos && !ramp.empty(), "WriteRegister and the gamma ramp's registers");
    if (start == std::string::npos || end == std::string::npos)
        return;
    const std::string body = text.substr(start, end - start);
    int found = 0;
    const std::regex constant(R"(constexpr uint32_t (REG_\w+|kReg\w+) = (0x[0-9A-Fa-f]+))");
    for (const std::string* from : { &text, &ramp })
        for (std::sregex_iterator it(from->begin(), from->end(), constant), none; it != none; ++it)
        {
            const std::string name = (*it)[1];
            if (from == &text && !std::regex_search(body, std::regex("\\b" + name + "\\b")))
                continue;
            found++;
            CHECK(std::stoul((*it)[2], nullptr, 16) < gpu::runs::kPlain, "%s %s", name.c_str(), (*it)[2].str().c_str());
        }
    CHECK(found >= 8, "only %d special registers found", found);
    CHECK(text.find("gpu::runs::Plain(packet, base, count, REGISTER_COUNT)") != std::string::npos, "the command processor asks Plain");
}

// The games' code: 0x7FC80000 is made with lis rN,32712 and the register is a
// displacement or an ori/addi after it. 32713 to 32715 (0x7FC9 to 0x7FCB) would
// reach registers from 0x4000 on, and a displacement of 0x8000 or more one from
// 0x2000 on.
static void Games(int count, char** folders)
{
    for (int i = 0; i < count; i++)
    {
        int files = 0, reaches = 0;
        for (const auto& entry : std::filesystem::directory_iterator(folders[i]))
        {
            if (entry.path().extension() != ".cpp")
                continue;
            files++;
            std::ifstream f(entry.path());
            std::string line, base;
            int age = 0;
            while (std::getline(f, line))
            {
                const size_t c = line.find("// ");
                if (c == std::string::npos || line.find_first_not_of(" \t") != c)
                    continue;
                const std::string op = line.substr(c + 3);
                char r[8] = {}, a[8] = {};
                long v = 0;
                if (sscanf(op.c_str(), "lis r%7[0-9],%ld", r, &v) == 2)
                {
                    base = v == 32712 ? std::string(r) : base == r ? std::string() : base;
                    age = 0;
                    reaches += v == 32712;
                    CHECK(v != 32713 && v != 32714, "%s: %s", entry.path().filename().string().c_str(), op.c_str());
                }
                else if (!base.empty() && ++age < 60 && sscanf(op.c_str(), "ori r%7[0-9],r%7[0-9],%ld", r, a, &v) == 3 && base == a)
                    CHECK(uint32_t(v) / 4 < gpu::runs::kPlain, "%s: %s", entry.path().filename().string().c_str(), op.c_str());
            }
        }
        CHECK(files > 100 && reaches >= 5, "%s: %d files, %d reaches for a register", folders[i], files, reaches);
    }
}

int main(int argc, char** argv)
{
    Words();
    Which();
    if (argc > 2)
        Special(argv[1], argv[2]);
    if (argc > 3)
        Games(argc - 3, argv + 3);
    printf(g_failures ? "register_runs_test: %d failure(s)\n" : "register_runs_test: ok\n", g_failures);
    return g_failures ? 1 : 0;
}
