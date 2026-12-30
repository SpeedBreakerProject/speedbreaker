// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// What every draw writes in wide blocks after its constants lies in
// DrawScratch, not on the stack (runtime/gpu/renderer.cpp, Draw): there a
// store that straddles a page border waited for the draw's write-combined
// stores into the ring, and it was the frames' sizes that decided whether one
// did (up to 45% more time a draw on the Steam Machine, after a change
// elsewhere in the function). A new local array in Draw has to be looked at
// once: into DrawScratch if every draw fills it, else into the list here. The
// rest of the frame, the compiler's own copies too, is laid out on page
// borders by the aligned local at Draw's start.
#include <cstdio>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>

static int s_failed = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAILED %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); s_failed++; } } while (0)

namespace
{
    size_t Count(const std::string& text, const std::string& what)
    {
        size_t n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
            n++;
        return n;
    }

    // The names of the arrays in `text` that aren't static, one declaration a line.
    std::set<std::string> LocalArrays(const std::string& text)
    {
        static const std::regex declared(R"(^ +(?!static |constexpr |return |delete |//)(?:const )?[A-Za-z_][A-Za-z0-9_:<>]* ([A-Za-z_][A-Za-z0-9_]*)\[[^\]]+\](?:;| = |\{))");
        std::set<std::string> names;
        std::istringstream lines(text);
        std::smatch m;
        for (std::string line; std::getline(lines, line);)
            if (std::regex_search(line, m, declared))
                names.insert(m[1]);
        return names;
    }
}

int main(int argc, char** argv)
{
    CHECK((LocalArrays("    float a[16];\n    static int b[4];\n    x[3] = 1;\n    const uint32_t c[3] = { 1, 2, 3 };\n    ns::T d[N]{};\n    // float e[2];\n    float(&f)[16] = s.m;\n")
        == std::set<std::string>{ "a", "c", "d" }), "the reader of declarations");

    std::ifstream f(argc > 1 ? argv[1] : "", std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    std::string text = s.str();
    std::erase(text, '\r');
    const size_t from = text.find("    void Draw(uint32_t initiatorValue, uint32_t dmaBase, uint32_t dmaSizeValue)\n"), to = text.find("\n    }\n", from);
    CHECK(from != std::string::npos && to != std::string::npos && to - from > 50000, "Draw isn't where it was");
    if (from != std::string::npos && to != std::string::npos)
    {
        std::string draw = text.substr(from, to - from);
        for (const char* use : { "VkDescriptorImageInfo(&textureInfos)[96] = scratch.textures;", "gpu::bars::Plan& barPlan = scratch.barPlan;\n        barPlan = {};",
                 "VkWriteDescriptorSet(&writes)[97] = scratch.writes;", "static constinit DrawScratch scratch{};" })
            CHECK(Count(draw, use) == 1, "once in Draw: %s", use);
        CHECK(Count(draw, "float(&c)[16] = scratch.matrix;") == 2 && Count(draw, "float c[16];") == 0, "both front-end checks read the matrix from there");
        CHECK(Count(draw, "        alignas(4096) char page[16];\n        __asm__ volatile(\"\" : : \"r\"(page) : \"memory\");\n") == 1 &&
            draw.find("alignas(4096) char page[16];") < draw.find("if (!s_vk)"), "Draw's frame isn't on page borders");
        // The two blocks with fixed places themselves.
        for (const char* block : { "struct alignas(4096) DrawScratch\n", "struct alignas(4096) BoundState\n" })
        {
            const size_t a = draw.find(block), b = draw.find("\n        };\n", a);
            CHECK(a != std::string::npos && b != std::string::npos, "no %s", block);
            if (a != std::string::npos && b != std::string::npos)
                draw.erase(a, b - a);
        }
        // Small ones that fill in words, and those of rare draws (logs, a
        // menu's edges, a stopped copy, a clear in a pass).
        const std::set<std::string> known = { "slotMasks", "stencil", "blendConstants", "bias", "reuseAt", "mx", "p", "colours", "copies", "desc", "fills",
            "edgeHits", "ca", "cr" };
        for (const std::string& name : LocalArrays(draw))
            CHECK(known.count(name), "a new array in Draw: %s (into DrawScratch if every draw fills it, else into this test's list)", name.c_str());
    }
    printf(s_failed ? "draw_scratch_test: %d failed\n" : "draw_scratch_test: ok\n", s_failed);
    return s_failed ? 1 : 0;
}
