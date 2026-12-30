// Tests for the Xbox 360 achievements' data (game/achievements_data.h,
// header only): the SPA (XDBF) parser on a small hand-made file, the XEX
// resource lookup, the Blacklist sync's arithmetic, achievements.txt, and the
// notification's chime (apu/chime_synth.h).
// With NFSMW_SPA_FILE set to the SPA cut from your own default.xex (the
// resource "454107D9"), it also checks the real file: 15 achievements worth
// 1000, each with a name and a 64x64 PNG icon.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/achievements_test.cpp -o build/achievements_test && build/achievements_test
#include <apu/chime_mix.h>
#include <apu/chime_synth.h>
#include <game/achievements_data.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do                                                                              \
    {                                                                               \
        if (!(cond))                                                                \
        {                                                                           \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                           \
        }                                                                           \
    } while (0)

namespace
{
    void Put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(uint8_t(x >> 8)); v.push_back(uint8_t(x)); }
    void Put32(std::vector<uint8_t>& v, uint32_t x) { Put16(v, uint16_t(x >> 16)); Put16(v, uint16_t(x)); }
    void Put64(std::vector<uint8_t>& v, uint64_t x) { Put32(v, uint32_t(x >> 32)); Put32(v, uint32_t(x)); }

    // An XDBF with two achievements, English and partial French strings and one image.
    std::vector<uint8_t> MakeSpa()
    {
        std::vector<uint8_t> xach = { 'X', 'A', 'C', 'H' };
        Put32(xach, 1); Put32(xach, 0); Put16(xach, 2);
        auto ach = [&](uint16_t id, uint16_t label, uint16_t desc, uint16_t un, uint32_t image, uint16_t gs) {
            const size_t start = xach.size();
            Put16(xach, id); Put16(xach, label); Put16(xach, desc); Put16(xach, un);
            Put32(xach, image); Put16(xach, gs);
            xach.resize(start + 0x24, 0);
        };
        ach(1, 10, 11, 12, 7, 10);
        ach(2, 20, 21, 22, 9, 350);  // image 9 isn't in the file

        std::vector<uint8_t> xstr = { 'X', 'S', 'T', 'R' };
        Put32(xstr, 1); Put32(xstr, 0);
        const std::vector<std::pair<uint16_t, std::string>> strs = {
            { 10, "Defeat One" }, { 11, "Done one." }, { 12, "Do one." }, { 20, "Defeat Two" }, { 21, "Done two." },
        };
        Put16(xstr, uint16_t(strs.size()));
        for (const auto& [id, s] : strs)
        {
            Put16(xstr, id); Put16(xstr, uint16_t(s.size()));
            xstr.insert(xstr.end(), s.begin(), s.end());
        }
        std::vector<uint8_t> french = { 'X', 'S', 'T', 'R' };
        Put32(french, 1); Put32(french, 0); Put16(french, 3);
        Put16(french, 10); Put16(french, 2);
        french.insert(french.end(), { 0xC3, 0x89 });  // É
        Put16(french, 11); Put16(french, 0);  // empty
        Put16(french, 20); Put16(french, 9);  // truncated

        const std::vector<uint8_t> png = { 0x89, 'P', 'N', 'G', 1, 2, 3 };

        struct E { uint16_t ns; uint64_t id; const std::vector<uint8_t>* data; };
        const E entries[] = { { 1, achievements::kXach, &xach }, { 3, 1, &xstr }, { 3, 4, &french }, { 2, 7, &png } };
        std::vector<uint8_t> f = { 'X', 'D', 'B', 'F' };
        Put32(f, 0x10000); Put32(f, 4); Put32(f, 4); Put32(f, 2); Put32(f, 0);  // table room for 4, 2 free slots
        std::vector<uint8_t> data;
        for (const E& e : entries)
        {
            Put16(f, e.ns); Put64(f, e.id); Put32(f, uint32_t(data.size())); Put32(f, uint32_t(e.data->size()));
            data.insert(data.end(), e.data->begin(), e.data->end());
        }
        f.resize(24 + 4 * 18 + 2 * 8, 0);
        f.insert(f.end(), data.begin(), data.end());
        return f;
    }

    void TestParse()
    {
        const std::vector<uint8_t> f = MakeSpa();
        auto spa = achievements::ParseSpa(f);
        CHECK(spa.has_value());
        if (!spa)
            return;
        CHECK(spa->achievements.size() == 2);
        const auto* one = spa->Find(1);
        CHECK(one && one->name == "Defeat One" && one->unlocked == "Done one." && one->locked == "Do one." && one->gamerscore == 10);
        const auto* two = spa->Find(2);
        CHECK(two && two->name == "Defeat Two" && two->locked.empty() && two->gamerscore == 350);
        CHECK(spa->Image(7).size() == 7);
        CHECK(spa->Image(9).empty());
        CHECK(!spa->Find(3));

        // Not an SPA, cut short, a table that runs past the end.
        CHECK(!achievements::ParseSpa(std::span<const uint8_t>(f.data(), 20)));
        std::vector<uint8_t> bad = f;
        bad[0] = 'Y';
        CHECK(!achievements::ParseSpa(bad));
        bad = f;
        bad[11] = 0xFF;  // a table of 255 entries: past the end of the file
        CHECK(!achievements::ParseSpa(bad));
        // An entry whose data runs past the end: that section is missing.
        bad = f;
        bad.resize(bad.size() - 3);  // the PNG's last bytes
        auto cut = achievements::ParseSpa(bad);
        CHECK(cut && cut->Image(7).empty() && cut->achievements.size() == 2);
    }

    void TestLocales()
    {
        using namespace achievements;
        CHECK(SpaLocale(0) == 1 && SpaLocale(1) == 4 && SpaLocale(2) == 3);
        CHECK(SpaLocale(3) == 6 && SpaLocale(4) == 5);
        for (int id : { 5, 6, 7, 12, 13, -1 })
            CHECK(SpaLocale(id) == kEnglish);

        auto f = MakeSpa();
        auto fr = ParseSpa(f, 1);
        CHECK(fr && fr->Find(1) && fr->Find(2));
        if (!fr || !fr->Find(1) || !fr->Find(2))
            return;
        const auto* one = fr->Find(1);
        CHECK(one->name == "\xC3\x89" && one->unlocked == "Done one." && one->locked == "Do one.");
        CHECK(one->gamerscore == 10 && one->imageId == 7 && fr->Image(7).size() == 7);
        CHECK(fr->Find(2)->name == "Defeat Two");
        auto de = ParseSpa(f, 2);
        CHECK(de && de->Find(1) && de->Find(1)->name == "Defeat One");

        f[24 + 18 + 1] = 0;  // hide the English entry
        fr = ParseSpa(f, 1);
        CHECK(fr && fr->Find(1) && fr->Find(1)->name == "\xC3\x89" && fr->Find(1)->locked.empty());
        de = ParseSpa(f, 2);
        CHECK(de && de->Find(1) && de->Find(1)->name.empty());
    }

    void TestResource()
    {
        std::vector<uint8_t> info;
        Put32(info, 4 + 2 * 16);
        const char a[8] = { 'O', 'T', 'H', 'E', 'R' };
        info.insert(info.end(), a, a + 8); Put32(info, 0x82C00000); Put32(info, 100);
        const char b[8] = { '4', '5', '4', '1', '0', '7', 'D', '9' };
        info.insert(info.end(), b, b + 8); Put32(info, 0x82C90000); Put32(info, 236000);
        auto never = [](uint32_t) { return false; };
        auto r = achievements::FindSpaResource(info, "454107D9", never);
        CHECK(r && r->address == 0x82C90000 && r->size == 236000);
        // Another name: the first whose data starts with XDBF.
        auto xdbfAt = [](uint32_t address) { return address == 0x82C00000; };
        r = achievements::FindSpaResource(info, "45410000", xdbfAt);
        CHECK(r && r->address == 0x82C00000);
        CHECK(!achievements::FindSpaResource(info, "45410000", never));
        CHECK(!achievements::FindSpaResource(std::span<const uint8_t>(info.data(), 2), "454107D9", never));
    }

    void TestBin()
    {
        CHECK(achievements::BeatenFromBin(15) == 0);  // racing for Sonny's spot
        CHECK(achievements::BeatenFromBin(14) == 1);  // Sonny beaten
        CHECK(achievements::BeatenFromBin(2) == 13);
        CHECK(achievements::BeatenFromBin(1) == 14);  // racing Razor: Razor's own only at the final race
        CHECK(achievements::BeatenFromBin(0) == 0);
        CHECK(achievements::BeatenFromBin(16) == 0);
        CHECK(achievements::BeatenFromBin(255) == 0);
        CHECK(achievements::BeatenFromBin(-1) == 0);
    }

    void TestCareerPreview()
    {
        using namespace achievements;
        Spa spa;
        for (uint16_t id = 1; id <= 15; ++id)
        {
            Achievement a;
            a.id = id;
            spa.achievements.push_back(a);
        }
        CHECK(Preview(0, 7, spa, {}).missing.none());
        for (int bin : { -1, 0, 15, 16, 255 })
            CHECK(Preview(1, bin, spa, {}).missing.none());
        const CareerPreview eight = Preview(1, 7, spa, {});
        CHECK(eight.missing.count() == 8 && eight.missing[1] && eight.missing[8]);
        CHECK(eight != Preview(2, 7, spa, {}));
        CHECK(eight != Preview(1, 6, spa, {}));
        CHECK(Preview(1, 1, spa, {}).missing.count() == 14);
        const std::vector<Unlock> unlocked{ { 1, 100 }, { 8, 200 }, { 15, 300 }, { 60000, 400 } };
        const CareerPreview six = Preview(1, 7, spa, unlocked);
        CHECK(six.missing.count() == 6 && !six.missing[1] && !six.missing[8]);
        CHECK(Preview(1, 14, spa, unlocked).missing.none());
        spa.achievements.erase(spa.achievements.begin() + 1);
        CHECK(Preview(1, 7, spa, unlocked).missing.count() == 5);
    }

    void TestStore()
    {
        std::vector<achievements::Unlock> u = { { 1, 1765300000 }, { 15, 1765400000 } };
        const std::string text = achievements::FormatStore(u);
        auto back = achievements::ParseStore(text);
        CHECK(back.size() == 2 && back[0].id == 1 && back[0].time == 1765300000 && back[1].id == 15);
        // Comments, blank and broken lines, a repeat, a missing time, CRLF.
        back = achievements::ParseStore("# x\n\n3 100\r\nnonsense\n3 200\n0 5\n-2 5\n7\n70000 1\n");
        CHECK(back.size() == 2 && back[0].id == 3 && back[0].time == 100 && back[1].id == 7 && back[1].time == 0);
        CHECK(achievements::ParseStore("").empty());
    }

    void TestChime()
    {
        using namespace apu::chime;
        const Sounds s = Synthesize();
        CHECK(s.open.size() == size_t(kOpenSeconds * kRate) * 2);
        CHECK(s.close.size() == size_t(kCloseSeconds * kRate) * 2);
        auto peak = [](const std::vector<float>& v) {
            float p = 0.0f;
            for (float x : v)
                p = std::max(p, std::abs(x));
            return p;
        };
        CHECK(peak(s.open) > 0.25f && peak(s.open) <= kPeak + 1e-4f);
        CHECK(peak(s.close) > 0.03f && peak(s.close) < peak(s.open) * 0.6f);  // the close is quieter
        for (const auto* v : { &s.open, &s.close })
        {
            CHECK(std::abs(v->back()) < 1e-3f && std::abs((*v)[v->size() - 2]) < 1e-3f);  // faded out, no click
            CHECK(std::abs(v->front()) < 1e-3f);  // starts from silence
        }
        // The close's drop: its loudest moment near kCloseDropAt, not before.
        size_t loudest = 0;
        for (size_t i = 0; i < s.close.size(); i += 2)
            if (std::abs(s.close[i]) > std::abs(s.close[loudest]))
                loudest = i;
        const double at = double(loudest / 2) / kRate;
        CHECK(at > kCloseDropAt - 0.01 && at < kCloseDropAt + 0.2);
        const Sounds again = Synthesize();
        CHECK(again.open == s.open && again.close == s.close);  // the same every time
    }

    // The chime in the game's frames (apu/chime_mix.h): 256 samples at a time,
    // 6 or 8 channels, on the front pair only.
    void TestChimeMix()
    {
        const apu::chime::Sounds s = apu::chime::Synthesize();
        constexpr uint32_t kFrame = 256;
        for (uint32_t channels : { 6u, 8u })
        {
            apu::ChimeMix mix;
            std::vector<float> left, right;
            float others = 0.0f;
            auto frame = [&](float game) {
                std::vector<float> f(size_t(kFrame) * channels, game);
                const bool any = mix.Add(f.data(), kFrame, channels);
                for (uint32_t i = 0; i < kFrame; i++)
                {
                    left.push_back(f[size_t(i) * channels] - game);
                    right.push_back(f[size_t(i) * channels + 1] - game);
                    for (uint32_t c = 2; c < channels; c++)
                        others = std::max(others, std::abs(f[size_t(i) * channels + c] - game));
                }
                return any;
            };
            CHECK(!frame(0.0f) && left[0] == 0.0f && left[kFrame - 1] == 0.0f);  // nothing until one starts

            // The open alone: the very samples, in order, then nothing.
            left.clear(), right.clear();
            mix.Start(0, s.open);
            const size_t n = s.open.size() / 2;
            size_t frames = 0;
            while (frame(0.0f))
                frames++;
            CHECK(frames == (n + kFrame - 1) / kFrame);
            bool same = true;
            for (size_t i = 0; i < left.size(); i++)
                same &= left[i] == (i < n ? s.open[i * 2] : 0.0f) && right[i] == (i < n ? s.open[i * 2 + 1] : 0.0f);
            CHECK(same);
            CHECK(others == 0.0f);

            // The close starting while the open still plays: both, summed; the
            // open started again: from its first sample.
            left.clear(), right.clear();
            mix.Start(0, s.open);
            frame(0.0f), frame(0.0f);
            mix.Start(1, s.close);
            frame(0.0f), frame(0.0f);
            mix.Start(0, s.open);
            frame(0.0f);
            same = true;
            for (size_t i = 0; i < 5 * kFrame; i++)
            {
                float want = i < 4 * kFrame ? s.open[i * 2] : s.open[(i - 4 * kFrame) * 2];
                if (i >= 2 * kFrame)
                    want += s.close[(i - 2 * kFrame) * 2];
                same &= std::abs(left[i] - want) < 1e-7f;
            }
            CHECK(same);

            // On top of the game's own sound, not in its place.
            left.clear(), right.clear();
            while (frame(0.25f))
                ;
            CHECK(others == 0.0f);
            CHECK(!frame(0.25f) && left.back() == 0.0f);
        }
    }

    void TestRealFile()
    {
        const char* path = std::getenv("NFSMW_SPA_FILE");
        if (!path)
            return;
        std::ifstream in(path, std::ios::binary);
        std::vector<uint8_t> f((std::istreambuf_iterator<char>(in)), {});
        auto spa = achievements::ParseSpa(f);
        CHECK(spa.has_value());
        if (!spa)
            return;
        int total = 0;
        for (const auto& a : spa->achievements)
        {
            total += a.gamerscore;
            CHECK(!a.name.empty() && !a.unlocked.empty() && !a.locked.empty());
            auto png = spa->Image(a.imageId);
            CHECK(png.size() > 24 && png[0] == 0x89 && png[1] == 'P');
            if (png.size() > 24)
                CHECK(achievements::detail::Be32(&png[16]) == 64 && achievements::detail::Be32(&png[20]) == 64);
            std::printf("  %2u %3uG %s\n", a.id, a.gamerscore, a.name.c_str());
        }
        CHECK(spa->achievements.size() == 15);
        CHECK(total == 1000);
    }
}

int main()
{
    TestParse();
    TestLocales();
    TestResource();
    TestBin();
    TestCareerPreview();
    TestStore();
    TestChime();
    TestChimeMix();
    TestRealFile();
    if (g_failures)
    {
        std::fprintf(stderr, "achievements_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("achievements_test: ok\n");
    return 0;
}
