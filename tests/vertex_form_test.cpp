// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// How translated vertex shaders read their vertices (gpu/shader_translator.h):
//   - VertexWordsAhead(): every fetch of Most Wanted's own vertex shaders
//     (game/shaders, the dumped microcode; this part is left out without them)
//     takes the same words read together as read one by one: the same fetch
//     constant, index, stride and word, in the same order, the byte order
//     from the same place, none of them after r0 (the vertex index) changed
//     (also in a program made to change it between two fetches), and none of
//     them past the end of the vertex. Programs made here, which need no file,
//     have what the game's haven't: r0 changed by arithmetic, a fetch that
//     may not run, another index;
//   - the CPU model of vertexInRing() against vmem()'s search: every vertex of
//     a draw's copy is read there, from the same words, the last ones too (a
//     range that is copied isn't in the GPU's own copy of guest memory); any
//     other from guest memory;
//   - gpuSwap4() against gpuSwap(); the models are of the GLSL as it is;
//   - PLAIN_VERTICES: main() runs the program once for the vertex itself and
//     has none of the rectangle lists' code; the general form is still there;
//   - gpu/renderer.cpp: the index pulling and the corner's making are set for
//     rectangle lists only, and those always get the general form; the
//     constants are where FixedConstantBase() says.
// Arguments: the shader folder (game/shaders), runtime/gpu/renderer.cpp.
//
// Build by hand (from the repo root):
//   c++ -std=c++20 -O2 -UNDEBUG -I runtime tests/vertex_form_test.cpp runtime/gpu/shader_translator.cpp runtime/gpu/xenos/ucode.cpp -o build/vertex_form_test
//   build/vertex_form_test game/shaders runtime/gpu/renderer.cpp
#include <gpu/shader_translator.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    int s_failures = 0;

#define CHECK(cond, ...)                                                    \
    do                                                                      \
    {                                                                       \
        if (!(cond))                                                        \
        {                                                                   \
            s_failures++;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
            fprintf(stderr, __VA_ARGS__);                                   \
            fprintf(stderr, "\n");                                          \
        }                                                                   \
    } while (0)

    std::string ReadText(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    size_t Count(const std::string& text, const std::string& what)
    {
        size_t n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size()))
            n++;
        return n;
    }

    // ---- What a shader's fetches read, from its GLSL: one entry per word.
    struct Word
    {
        int constant, stride, word;
        std::string index;
        int endianWord;  // the fetch constant's dword its byte order is in (constant * 2 + 1)
        bool operator==(const Word&) const = default;
    };

    std::string Name(const Word& w)
    {
        return "constant " + std::to_string(w.constant) + " stride " + std::to_string(w.stride) + " word " + std::to_string(w.word) + " index " + w.index +
            " endian " + std::to_string(w.endianWord);
    }

    // The words read together at the start of runVertex(), by name (vw95_0.x).
    std::map<std::string, Word> WordsAhead(const std::string& body, size_t& end, const std::string& name)
    {
        std::map<std::string, Word> words;
        end = 0;
        static const std::regex block(
            R"(    uvec4 (vw(\d+)_0[^;]*);\n    \{\n        uint a = \(\(fetchDword\((\d+)u, (\d+)u\) & 0xFFFFFFFCu\) \+ uint\(int\(floor\(r\[0\]\.x\)\) \* (\d+)\) \* 4u\) & 0x1FFFFFFFu;\n        uint vendian = fetchDword\((\d+)u, (\d+)u\) & 3u;\n        uint at = vertexInRing\(a, (\d+)u\);\n)");
        static const std::regex load(R"( (vw\d+_\d+) = uvec4\(([^;]*)\);)");
        static const std::regex item(R"((0u|g_ring\[at \+ (\d+)u\]|memLoad\(a \+ (\d+)u\))(, |$))");
        std::smatch m;
        size_t from = 0;
        while (true)
        {
            const std::string rest = body.substr(from);
            if (!std::regex_search(rest, m, block))
                break;
            const int constant = std::stoi(m[2]), stride = std::stoi(m[5]), need = std::stoi(m[8]);
            CHECK(std::stoi(m[3]) * 3 + std::stoi(m[4]) / 2 == constant && std::stoi(m[4]) % 2 == 0, "%s: vw%d from another constant", name.c_str(), constant);
            const int endian = std::stoi(m[6]) * 6 + std::stoi(m[7]);
            const size_t start = from + size_t(m.position(0)) + size_t(m.length(0));
            const size_t close = body.find("\n    }\n", start);
            CHECK(close != std::string::npos, "%s: vw%d: no end", name.c_str(), constant);
            if (close == std::string::npos)
                return words;
            const std::string loads = body.substr(start, close - start);
            // Both halves (the copy in the ring, guest memory) load the same words into the same places.
            std::map<std::string, int> ring, memory;
            for (std::sregex_iterator l(loads.begin(), loads.end(), load), none; l != none; ++l)
            {
                const std::string items = (*l)[2], vec = (*l)[1];
                int c = 0;
                for (std::sregex_iterator i(items.begin(), items.end(), item); i != none; ++i, c++)
                    if ((*i)[2].matched)
                        ring[vec + "." + "xyzw"[c]] = std::stoi((*i)[2]);
                    else if ((*i)[3].matched)
                        memory[vec + "." + "xyzw"[c]] = std::stoi((*i)[3]);
                CHECK(c == 4, "%s: %s has %d parts", name.c_str(), vec.c_str(), c);
                CHECK(Count(loads, vec + " = gpuSwap4(" + vec + ", vendian);") == 1, "%s: %s isn't swapped once", name.c_str(), vec.c_str());
            }
            CHECK(!ring.empty() && ring == memory, "%s: vw%d: the ring's words aren't guest memory's", name.c_str(), constant);
            int last = 0;
            for (auto& [at, word] : ring)
            {
                words[at] = { constant, stride, word, "r[0].x", endian };
                last = std::max(last, word);
            }
            CHECK(need == (last + 1) * 4, "%s: vw%d asks for %d bytes, its last word is %d", name.c_str(), constant, need, last);
            CHECK(need <= stride * 4, "%s: vw%d asks for %d bytes of a vertex of %d", name.c_str(), constant, need, stride * 4);
            from = close + 7;
            end = from;
        }
        return words;
    }

    std::vector<Word> Words(const std::string& glsl, const std::string& name, size_t& together)
    {
        std::vector<Word> out;
        together = 0;
        const size_t begin = glsl.find("void runVertex(uint logicalIndex)"), stop = glsl.find("\nvoid main()", begin);
        CHECK(begin != std::string::npos && stop != std::string::npos, "%s: no runVertex", name.c_str());
        if (begin == std::string::npos || stop == std::string::npos)
            return out;
        const std::string body = glsl.substr(begin, stop - begin);
        size_t from = 0;
        const std::map<std::string, Word> ahead = WordsAhead(body, from, name);
        static const std::regex token(
            R"(float vindex = ([^;]*);|fetchDword\((\d+)u, (\d+)u\), vf1 = fetchDword\((\d+)u, (\d+)u\);|uint\(ivindex \* (\d+) \+ \((-?\d+)\)\)|vmem\(vbase \+ (\d+)u\)|(vw\d+_\d+\.[xyzw])|\br\[0\]\.x = )");
        Word now{};
        int offset = 0;
        bool changed = false;  // r[0].x written since the index came in
        for (std::sregex_iterator t(body.begin() + std::ptrdiff_t(from), body.end(), token), none; t != none; ++t)
        {
            const std::smatch& m = *t;
            if (m[1].matched)
                now.index = m[1];
            else if (m[2].matched)
            {
                now.constant = std::stoi(m[2]) * 3 + std::stoi(m[3]) / 2;
                now.endianWord = std::stoi(m[4]) * 6 + std::stoi(m[5]);
            }
            else if (m[6].matched)
            {
                now.stride = std::stoi(m[6]);
                offset = std::stoi(m[7]);
            }
            else if (m[8].matched)
            {
                now.word = offset + std::stoi(m[8]) / 4;
                out.push_back(now);
            }
            else if (m[9].matched)
            {
                const auto w = ahead.find(m[9]);
                CHECK(w != ahead.end(), "%s: %s is never loaded", name.c_str(), m[9].str().c_str());
                CHECK(!changed, "%s: %s stands for r[0].x after it was written", name.c_str(), m[9].str().c_str());
                if (w != ahead.end())
                    out.push_back(w->second);
                together++;
            }
            else if (from != 0 || !out.empty())
                changed = true;
        }
        return out;
    }

    void TestShaders(const std::filesystem::path& folder)
    {
        size_t shaders = 0, words = 0, together = 0;
        std::error_code ec;
        std::vector<std::filesystem::path> files;
        for (const auto& f : std::filesystem::directory_iterator(folder, ec))
            if (f.path().filename().string().starts_with("vs_") && f.path().extension() == ".bin")
                files.push_back(f.path());
        if (files.empty())
        {
            printf("no vertex shaders in %s: the part on the game's own shaders is left out\n", folder.string().c_str());
            return;
        }
        for (const auto& f : files)
        {
            const std::string name = f.stem().string(), bytes = ReadText(f);
            std::vector<uint32_t> ucode(bytes.size() / 4);
            for (size_t i = 0; i < ucode.size(); i++)
                ucode[i] = uint32_t(uint8_t(bytes[i * 4])) << 24 | uint32_t(uint8_t(bytes[i * 4 + 1])) << 16 | uint32_t(uint8_t(bytes[i * 4 + 2])) << 8 |
                    uint32_t(uint8_t(bytes[i * 4 + 3]));
            gpu::TranslateOptions options;
            options.vertexWords = 0;
            const gpu::TranslatedShader apart = gpu::TranslateShader(gpu::ShaderStage::Vertex, ucode.data(), ucode.size(), options);
            options.vertexWords = 1;
            const gpu::TranslatedShader ahead = gpu::TranslateShader(gpu::ShaderStage::Vertex, ucode.data(), ucode.size(), options);
            CHECK(apart.ok && ahead.ok, "%s: %s%s", name.c_str(), apart.error.c_str(), ahead.error.c_str());
            size_t none = 0, some = 0;
            const std::vector<Word> a = Words(apart.glsl, name, none), b = Words(ahead.glsl, name, some);
            CHECK(none == 0, "%s: words together in the other form", name.c_str());
            CHECK(a.size() == b.size(), "%s: %zu words by themselves, %zu with some together", name.c_str(), a.size(), b.size());
            for (size_t i = 0; i < std::min(a.size(), b.size()); i++)
                CHECK(a[i] == b[i], "%s: word %zu: %s / %s", name.c_str(), i, Name(a[i]).c_str(), Name(b[i]).c_str());
            shaders++;
            words += a.size();
            together += some;
            // The two forms of main().
            for (const std::string* g : { &apart.glsl, &ahead.glsl })
            {
                const size_t main = g->find("\nvoid main()"), plain = g->find("#ifdef PLAIN_VERTICES", main), other = g->find("#else", plain),
                    end = g->find("#endif", other);
                CHECK(main != std::string::npos && plain != std::string::npos && other != std::string::npos && end != std::string::npos,
                    "%s: main() hasn't both forms", name.c_str());
                if (end == std::string::npos)
                    continue;
                const std::string p = g->substr(plain, other - plain), rest = g->substr(other, end - other);
                CHECK(p.ends_with("    runVertex(vid);\n    vec4 pos = o_position;\n#define it o_interpT\n") && Count(p, "runVertex(vid);") == 1 &&
                    Count(p, "for (") == 0 && Count(p, "pc.indexInfo") == 0, "%s: the plain form", name.c_str());
                CHECK(Count(rest, "runVertex(first + c);") == 1 && Count(rest, "(pc.indexInfo >> 3) & 3u") == 1, "%s: the general form", name.c_str());
                // The index as the draw gives it, and a rectangle's fourth corner.
                CHECK(Count(*g, "    o_position = vec4(0.0, 0.0, 0.0, 1.0);\n    r[0].x = float(fetchIndex(logicalIndex) + pc.indexOffset);\n") == 1,
                    "%s: the vertex's index", name.c_str());
                CHECK(Count(rest, "pos = pos + o_position - pos0;") == 1 && Count(rest, "it[i] = it[i] + o_interpT[i] - it0[i];") == 1 &&
                    Count(rest, "uint corner = k == 0u ? 0u : k == 1u ? 1u : k == 2u ? 2u : k == 3u ? 1u : k == 4u ? 3u : 2u;") == 1, "%s: the fourth corner", name.c_str());
            }
        }
        CHECK(shaders >= 39, "%zu vertex shaders", shaders);
        CHECK(together >= words * 9 / 10, "only %zu of %zu words are read together", together, words);
        printf("%zu vertex shaders: %zu words, %zu of them read together, all the same words\n", shaders, words, together);
    }

    // A program that writes r0 between two fetches by r0.x (none of the game's
    // does): the first fetch of vs_ced640ba8d4bd15d, into r2, sent into r0.
    // What comes after it must read by the new r0.x, so not from the words
    // loaded ahead for the old one.
    void TestIndexChanged(const std::filesystem::path& folder)
    {
        const std::string bytes = ReadText(folder / "vs_ced640ba8d4bd15d.bin");
        if (bytes.empty())
            return;
        std::vector<uint32_t> ucode(bytes.size() / 4);
        for (size_t i = 0; i < ucode.size(); i++)
            ucode[i] = uint32_t(uint8_t(bytes[i * 4])) << 24 | uint32_t(uint8_t(bytes[i * 4 + 1])) << 16 | uint32_t(uint8_t(bytes[i * 4 + 2])) << 8 |
                uint32_t(uint8_t(bytes[i * 4 + 3]));
        // A vertex fetch's first dword: opcode 0 (5 bits), source register (6),
        // its relative bit, destination register (6), its relative bit, 1,
        // constant (5) and its third (2).
        size_t changed = 0;
        for (size_t i = 0; i + 2 < ucode.size() && !changed; i += 3)
            if ((ucode[i] & 0x07FFFFFFu) == ((2u << 12) | (1u << 19) | (31u << 20) | (2u << 25)))
            {
                ucode[i] &= ~(63u << 12);
                changed++;
            }
        CHECK(changed == 1, "the first fetch of vs_ced640ba8d4bd15d wasn't found");
        gpu::TranslateOptions options;
        options.vertexWords = 1;
        const gpu::TranslatedShader ahead = gpu::TranslateShader(gpu::ShaderStage::Vertex, ucode.data(), ucode.size(), options);
        size_t together = 0;
        const std::vector<Word> words = Words(ahead.glsl, "vs_ced640ba8d4bd15d with r0 written", together);
        CHECK(ahead.ok && words.size() == 8 && together == 3, "%zu words, %zu together", words.size(), together);
    }

    // A fetch past the vertex's end, as two of the game's shaders have them: a
    // program of three vertex fetches made here. A vertex of 24 bytes (constant
    // 95, indexed by r0.x): words 0 to 3 into r1, 4 and 5 into r2, and words 6
    // and 7, the next vertex's, into r3. The first six are read together, the
    // last two by themselves; the helpers' text is what the models below model.
    void TestPastTheStride()
    {
        auto fetch = [](uint32_t dest, uint32_t swizzle, uint32_t format, uint32_t stride, uint32_t offset) {
            const bool mini = stride == 0;
            return std::vector<uint32_t>{ (dest << 12) | (1u << 19) | (31u << 20) | (2u << 25), swizzle | (1u << 13) | (format << 16) | (uint32_t(mini) << 30),
                stride | (offset << 8) };
        };
        // One "exec, end of program": three instructions from address 1, all fetches.
        std::vector<uint32_t> ucode = { 1u | (3u << 12) | (0x15u << 16), 2u << 12, 0u };
        for (const std::vector<uint32_t>& i : { fetch(1, 0x688, 38, 6, 0), fetch(2, 0xFC8, 37, 0, 4), fetch(3, 0xFC8, 37, 0, 6) })
            ucode.insert(ucode.end(), i.begin(), i.end());
        gpu::TranslateOptions options;
        options.vertexWords = 1;
        const gpu::TranslatedShader t = gpu::TranslateShader(gpu::ShaderStage::Vertex, ucode.data(), ucode.size(), options);
        size_t together = 0;
        const std::vector<Word> words = Words(t.glsl, "three fetches", together);
        CHECK(t.ok && words.size() == 8 && together == 6, "%s: %zu words, %zu together", t.error.c_str(), words.size(), together);
        for (size_t i = 0; i < words.size(); i++)
            CHECK(words[i].constant == 95 && words[i].stride == 6 && words[i].word == int(i), "word %zu: %s", i, Name(words[i]).c_str());
        CHECK(Count(t.glsl, "uint at = vertexInRing(a, 24u);") == 1, "the vertex of 24 bytes");
        for (const char* text : { R"(uint vmem(uint byteAddress)
{
    uint a = byteAddress & 0x1FFFFFFFu;
    for (int r = 0; r < 4; r++)
    {
        uint d = a - pc.vfRedirect[r].x;
        if (d < pc.vfRedirect[r].y)
            return g_ring[(pc.vfRedirect[r].z + d) >> 2];
    }
    return memLoad(a >> 2);
}
)", R"(uint vertexInRing(uint a, uint need)
{
    uvec4 d = uvec4(a) - uvec4(pc.vfRedirect[0].x, pc.vfRedirect[1].x, pc.vfRedirect[2].x, pc.vfRedirect[3].x);
    uvec4 size = uvec4(pc.vfRedirect[0].y, pc.vfRedirect[1].y, pc.vfRedirect[2].y, pc.vfRedirect[3].y);
    bvec4 starts = lessThan(d, size), ends = greaterThanEqual(size - d, uvec4(need));
    uint at = starts.w && ends.w ? (pc.vfRedirect[3].z + d.w) >> 2 : 0xFFFFFFFFu;
    at = starts.z && ends.z ? (pc.vfRedirect[2].z + d.z) >> 2 : at;
    at = starts.y && ends.y ? (pc.vfRedirect[1].z + d.y) >> 2 : at;
    return starts.x && ends.x ? (pc.vfRedirect[0].z + d.x) >> 2 : at;
}
)", R"(uvec4 gpuSwap4(uvec4 v, uint endian)
{
    uvec4 s8 = ((v << 8) & 0xFF00FF00u) | ((v >> 8) & 0x00FF00FFu);
    v = (endian == 1u || endian == 2u) ? s8 : v;
    return (endian == 2u || endian == 3u) ? (v >> 16) | (v << 16) : v;
}
)" })
            CHECK(Count(t.glsl, text) == 1, "no longer as the models below have it: %.60s", text);
    }

    // Fetches the words loaded ahead must not stand for, though none of the
    // game's shaders has them: a fetch of words 0 to 3 by r0.x, an instruction,
    // and a fetch of words 4 and 5 by the same register.
    void TestByItself()
    {
        const std::vector<uint32_t> first = { (1u << 12) | (1u << 19) | (31u << 20) | (2u << 25), 0x688u | (1u << 13) | (38u << 16), 6u },
            second = { (2u << 12) | (1u << 19) | (31u << 20) | (2u << 25), 0xFC8u | (1u << 13) | (37u << 16) | (1u << 30), 4u << 8 };
        // max <dest>, r1, r1, and no scalar operation (retain_prev).
        auto alu = [](uint32_t dest) { return std::vector<uint32_t>{ dest | (50u << 26), 0u, (1u << 8) | (1u << 16) | (2u << 24) | (3u << 30) }; };
        auto with = [](std::vector<uint32_t> i, size_t word, uint32_t bits) { i[word] |= bits; return i; };
        struct Case { const char* name; std::vector<uint32_t> one, middle, two; size_t together; bool block = false; };
        const Case cases[] = {
            { "r1.x written", first, alu(1u | (1u << 16)), second, 6 },
            { "r0.y written", first, alu(2u << 16), second, 6 },
            { "r0.x written", first, alu(1u << 16), second, 4 },
            { "r[a0 + 2].x written", first, alu(2u | (1u << 6) | (1u << 16)), second, 4 },
            { "the second fetch under a condition", first, alu(1u | (1u << 16)), with(second, 1, 1u << 31), 4 },
            { "the second fetch in a conditional block", first, alu(1u | (1u << 16)), second, 4, true },
            { "the index in r0.y", with(first, 0, 1u << 30), alu(1u | (1u << 16)), second, 0 },
        };
        for (const Case& c : cases)
        {
            // "exec, end of program": three instructions from address 1, the first and the last fetches; or two of them, and
            // "exec where the predicate is set, end of program" for the last.
            std::vector<uint32_t> ucode = { 1u | (3u << 12) | (0x11u << 16), 2u << 12, 0u };
            if (c.block)
                ucode = { 1u | (2u << 12) | (1u << 16), (1u << 12) | ((3u | (1u << 12)) << 16), 1u | (((6u << 12) | (1u << 10)) << 16) };
            for (const std::vector<uint32_t>* i : { &c.one, &c.middle, &c.two })
                ucode.insert(ucode.end(), i->begin(), i->end());
            gpu::TranslateOptions options;
            options.vertexWords = 1;
            const gpu::TranslatedShader t = gpu::TranslateShader(gpu::ShaderStage::Vertex, ucode.data(), ucode.size(), options);
            size_t together = 0;
            const std::vector<Word> words = Words(t.glsl, c.name, together);
            CHECK(t.ok && words.size() == 6 && together == c.together, "%s: %s%zu words, %zu together, not %zu", c.name, t.error.c_str(), words.size(), together, c.together);
        }
    }

    // ---- CPU models of the GLSL.
    struct Range { uint32_t base, size, ring; };

    // vmem(): where one word is read (true: the ring, false: guest memory).
    bool Vmem(const Range (&r)[4], uint32_t byteAddress, uint32_t& word)
    {
        const uint32_t a = byteAddress & 0x1FFFFFFFu;
        for (const Range& x : r)
            if (a - x.base < x.size)
            {
                word = (x.ring + (a - x.base)) >> 2;
                return true;
            }
        word = a >> 2;
        return false;
    }

    uint32_t VertexInRing(const Range (&r)[4], uint32_t a, uint32_t need)
    {
        uint32_t at = 0xFFFFFFFFu;
        for (int i = 3; i >= 0; i--)
        {
            const uint32_t d = a - r[i].base;
            if (d < r[i].size && r[i].size - d >= need)
                at = (r[i].ring + d) >> 2;
        }
        return at;
    }

    uint32_t Swap(uint32_t v, uint32_t endian)
    {
        if (endian == 1u || endian == 2u)
            v = ((v << 8) & 0xFF00FF00u) | ((v >> 8) & 0x00FF00FFu);
        if (endian == 2u || endian == 3u)
            v = (v >> 16) | (v << 16);
        return v;
    }

    void TestModels()
    {
        uint32_t seed = 2005;
        auto rnd = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
        size_t inCopy = 0, outside = 0, cut = 0;
        for (int k = 0; k < 50000; k++)
        {
            // Copies as the renderer makes them: a draw's whole vertices, by
            // their stride, word-aligned, apart from each other; unused ones empty.
            Range r[4]{};
            uint32_t stride[4]{}, count[4]{};
            uint32_t base = 0x1000 + rnd(64) * 4, ring = 0x40000;
            const uint32_t used = rnd(5);
            for (uint32_t i = 0; i < used; i++)
            {
                stride[i] = (1 + rnd(24)) * 4;
                count[i] = 1 + rnd(12);
                r[i] = { base, stride[i] * count[i], ring };
                base += r[i].size + rnd(32) * 4;
                ring += r[i].size + rnd(8) * 16;
            }
            // Every vertex of every copy, asked for up to one of its words.
            for (uint32_t i = 0; i < used; i++)
            {
                const uint32_t need = (1 + rnd(stride[i] / 4)) * 4;
                for (uint32_t v = 0; v < count[i]; v++)
                {
                    const uint32_t a = r[i].base + v * stride[i], at = VertexInRing(r, a, need);
                    for (uint32_t w = 0; w < need / 4; w++)
                    {
                        uint32_t word;
                        const bool copied = Vmem(r, a + w * 4, word);
                        CHECK(copied && at != 0xFFFFFFFFu && word == at + w, "word %u of vertex %u of %u (%u bytes, %u asked for): %x, one by one %x", w, v, count[i],
                            stride[i], need, at + w, word);
                    }
                    inCopy++;
                }
                // (Asked for more than it has, the last one isn't found: a
                // shader mustn't; TestPastTheStride.)
                cut += VertexInRing(r, r[i].base + (count[i] - 1) * stride[i], stride[i] + 4) == 0xFFFFFFFFu;
            }
            // A vertex in none of them.
            const uint32_t a = base + rnd(100) * 4;
            CHECK(VertexInRing(r, a, (1 + rnd(24)) * 4) == 0xFFFFFFFFu, "a vertex outside every copy found in one");
            outside++;
        }
        CHECK(inCopy > 300000 && outside == 50000 && cut > 90000, "the cases: %zu in a copy, %zu outside, %zu cut off", inCopy, outside, cut);
        for (uint32_t endian = 0; endian < 4; endian++)
            for (int k = 0; k < 1000; k++)
            {
                const uint32_t v = seed ^ (rnd(65536) << 16);
                const uint32_t s8 = ((v << 8) & 0xFF00FF00u) | ((v >> 8) & 0x00FF00FFu);
                uint32_t x = endian == 1u || endian == 2u ? s8 : v;                      // gpuSwap4
                x = endian == 2u || endian == 3u ? (x >> 16) | (x << 16) : x;
                CHECK(x == Swap(v, endian), "swap %u of %08x", endian, v);
            }
    }

    void TestRenderer(const std::string& src)
    {
        const std::string list = "case xenos::PrimitiveType::kRectangleList:";
        size_t sets = 0;
        for (size_t at = src.find("pc.indexInfo"); at != std::string::npos; at = src.find("pc.indexInfo", at + 1))
        {
            const size_t from = src.rfind("case xenos::PrimitiveType::", at), stop = src.find("break;", from);
            CHECK(from != std::string::npos && src.compare(from, list.size(), list) == 0 && at < stop, "pc.indexInfo outside the rectangle lists' case");
            sets++;
        }
        for (size_t at = src.find("pc.indexAddress"); at != std::string::npos; at = src.find("pc.indexAddress", at + 1))
        {
            const size_t from = src.rfind("case xenos::PrimitiveType::", at);
            CHECK(from != std::string::npos && src.compare(from, list.size(), list) == 0, "pc.indexAddress outside the rectangle lists' case");
        }
        CHECK(sets == 2, "%zu places set pc.indexInfo", sets);
        CHECK(Count(src, "(initiator.prim_type == xenos::PrimitiveType::kRectangleList || !plainVertices ? kPipelineRectangles : 0u)") == 1,
            "a rectangle list's draw takes the general form");
        CHECK(Count(src, "const uint32_t fallbackVariants = drawBits | (key.pad & kPipelineMotionMask);") == 1 &&
                Count(src, "key.pad = fallbackVariants;") == 1,
            "the pipeline taken while a variant compiles keeps the draw's form and the motion variant");
        CHECK(Count(src, "VertexModule(vs, (key.pad & kPipelineRectangles) != 0") == 1, "the pipeline's module is the key's form");
        CHECK(Count(src, "rectangles ? \"\" : \"#define PLAIN_VERTICES\\n\"") == 1, "the general form has no PLAIN_VERTICES");
        // The draw's copies in the ring: the shader looks at four, and one cut
        // to the draw's vertices holds the last one whole.
        CHECK(Count(src, "r.size <= kSnapshotMax && copyCount + stillCount < 4 &&") == 1, "a draw copies more ranges than the shader looks at");
        CHECK(Count(src, "uint64_t(vertexMax) * stride + std::max(stride, extent);") == 1 && Count(src, "uint64_t(copyMax) * stride + std::max(stride, extent);") == 1,
            "a range cut to the draw's vertices loses the end of the last one");
        // FixedConstantBase(): the shaders' own 0u and 256u.
        CHECK(Count(src, "pc.vsConstBase = ") == 1 && Count(src, "pc.vsConstBase = 0;") == 1, "a vertex shader's constants aren't at 0");
        CHECK(Count(src, "pc.psConstBase = ") == 1 && Count(src, "pc.psConstBase = 256;") == 1, "a pixel shader's constants aren't at 256");
    }
}

int main(int argc, char** argv)
{
    if (argc != 3)
    {
        fprintf(stderr, "usage: vertex_form_test <game/shaders> <runtime/gpu/renderer.cpp>\n");
        return 2;
    }
    TestModels();
    TestRenderer(ReadText(argv[2]));
    TestPastTheStride();
    TestByItself();
    TestShaders(argv[1]);
    TestIndexChanged(argv[1]);
    if (s_failures)
    {
        fprintf(stderr, "%d failures\n", s_failures);
        return 1;
    }
    printf("ok\n");
    return 0;
}
