// Tests for settings::MenuOrder() (runtime/user/settings.cpp): the settings
// menu shows Internal Resolution first on the Graphics page, and nothing
// else changes: every other page keeps the table's (Id) order, a save
// writes the same keys in the same order as before, and a file saved before
// loads to the same values. From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime -isystem tools/XenonRecomp/thirdparty/tomlplusplus/include
//     tests/settings_order_test.cpp runtime/user/settings.cpp runtime/platform/posix/file_io.cpp -o build/settings_order_test
//   build/settings_order_test <scratch folder>
// The scratch folder's settings files are written and read; nothing else.
#include <user/settings.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>  // std::istreambuf_iterator
#include <string>
#include <vector>

using settings::Category;
using settings::Id;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace
{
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

    void WriteFile(const std::filesystem::path& path, const std::string& text)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    std::string ReadFile(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // A page's options as the menu lists them (`menu`) or in Id order.
    std::vector<Id> Page(Category category, bool menu, bool shownOnly)
    {
        std::vector<Id> out;
        auto add = [&](Id id) {
            const settings::Option& o = settings::Info(id);
            if (o.category == category && !(shownOnly && o.hidden))
                out.push_back(id);
        };
        if (menu)
            for (Id id : settings::MenuOrder())
                add(id);
        else
            for (const settings::Option& o : settings::Options())
                add(o.id);
        return out;
    }

    std::string Labels(const std::vector<Id>& ids)
    {
        std::string text;
        for (Id id : ids)
            text += (text.empty() ? "" : ", ") + std::string(settings::Info(id).label);
        return text;
    }

    // "table.key" for every option line of a saved file, in file order.
    std::vector<std::string> FileKeys(const std::string& text)
    {
        std::vector<std::string> keys;
        std::string table;
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t end = text.find('\n', pos);
            std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            pos = end == std::string::npos ? text.size() : end + 1;
            if (line.empty() || line[0] == '#')
                continue;
            if (line[0] == '[')
            {
                table = line.substr(1, line.find(']') - 1);
                continue;
            }
            if (size_t eq = line.find(" = "); eq != std::string::npos && table != "app")
                keys.push_back(table + "." + line.substr(0, eq));
        }
        return keys;
    }
}

int main(int argc, char** argv)
{
    std::filesystem::path dir = argc > 1 ? argv[1] : "settings_order_test_out";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);

    // 1. MenuOrder() holds every option once.
    {
        std::vector<int> seen(settings::kCount, 0);
        for (Id id : settings::MenuOrder())
            if (size_t(id) < settings::kCount)
                seen[size_t(id)]++;
        CHECK(settings::MenuOrder().size() == settings::kCount, "%zu of %zu", settings::MenuOrder().size(), settings::kCount);
        for (size_t i = 0; i < settings::kCount; i++)
            CHECK(seen[i] == 1, "%s listed %d times", settings::Options()[i].label, seen[i]);
    }

    // 2. Graphics: Internal Resolution first, then the rest in Id order;
    // every other page exactly in Id order.
    for (int c = 0; c < int(Category::Count); c++)
    {
        const Category category = Category(c);
        const std::vector<Id> menu = Page(category, true, false);
        std::vector<Id> expected = Page(category, false, false);
        if (category == Category::Graphics)
        {
            std::erase(expected, Id::InternalResolution);
            expected.insert(expected.begin(), Id::InternalResolution);
        }
        CHECK(menu == expected, "%s: %s", settings::CategoryName(category), Labels(menu).c_str());
    }

    // 3. The Graphics page as a player sees it (hidden options left out),
    // pinned: Internal Resolution, then the order it had before.
    {
        const std::vector<Id> pinned = {
            Id::InternalResolution, Id::AntiAliasing, Id::Scaling, Id::Sharpening, Id::Anisotropy, Id::Mipmaps,
            Id::ShadowResolution, Id::ShadowEdges, Id::SharpUi, Id::MovieUpscaling, Id::MotionBlur, Id::MotionBlurShutter,
        };
        const std::vector<Id> shown = Page(Category::Graphics, true, true);
        CHECK(shown == pinned, "Graphics: %s", Labels(shown).c_str());
        printf("Graphics page: %s\n", Labels(shown).c_str());
    }

    // The file: no option's value comes from the environment here.
    for (const settings::Option& o : settings::Options())
        SetEnv(o.env, nullptr);

    // 4. A file as a save before this change wrote its [video] table (the
    // same keys, Internal Resolution between Mipmaps and Shadow Resolution)
    // loads to the same values.
    const std::filesystem::path old = dir / "settings-old.toml";
    WriteFile(old,
        "[video]\n"
        "anti_aliasing = false\n"
        "scaling = \"linear\"\n"
        "sharpening = 0.5\n"
        "anisotropic_filtering = \"8x\"\n"
        "mipmaps = false\n"
        "internal_resolution = \"1.5x\"\n"
        "shadow_resolution = \"2x\"\n");
    CHECK(settings::Load(old), "the old file loads");
    CHECK(!settings::GetBool(Id::AntiAliasing), "anti-aliasing off");
    CHECK(settings::GetStoredValue(Id::Scaling) == double(settings::ScalingMode::Linear), "upscaling %.0f",
        settings::GetStoredValue(Id::Scaling));
    CHECK(settings::GetStoredValue(Id::Sharpening) == 0.5, "sharpening %.2f", settings::GetStoredValue(Id::Sharpening));
    CHECK(settings::GetStoredValue(Id::Anisotropy) == 8, "anisotropy %.0f", settings::GetStoredValue(Id::Anisotropy));
    CHECK(!settings::GetBool(Id::Mipmaps), "mipmaps off");
    CHECK(settings::GetStoredValue(Id::InternalResolution) == 3, "internal resolution %.0f (1.5x is 3)",
        settings::GetStoredValue(Id::InternalResolution));
    CHECK(settings::GetStoredValue(Id::ShadowResolution) == 4, "shadow resolution %.0f (2x is 4)",
        settings::GetStoredValue(Id::ShadowResolution));
    CHECK(!settings::IsDefault(Id::InternalResolution), "1.5x isn't the default");

    // 5. A save writes every option's key in Id order, table by table: the
    // [video] table's keys as before, Internal Resolution after Mipmaps.
    const std::filesystem::path saved = dir / "settings.toml";
    CHECK(settings::Save(saved), "saved");
    const std::vector<std::string> keys = FileKeys(ReadFile(saved));
    std::vector<std::string> expected;
    for (const settings::Option& o : settings::Options())
        expected.push_back(std::string(o.table) + "." + o.key);
    CHECK(keys == expected, "%zu keys in the file, %zu options", keys.size(), expected.size());
    {
        const std::vector<std::string> video = {
            "fullscreen", "vsync", "frame_rate", "smooth_motion", "present_scale", "anti_aliasing", "scaling", "aspect_ratio",
            "brightness", "xbox_display_gamma", "cooler_colors", "yellow_filter", "saturation", "hdr", "hdr_format", "hdr_strength", "hdr_paper_white",
            "sharpening", "anisotropic_filtering", "mipmaps", "internal_resolution", "shadow_resolution", "shadow_edges",
            "sharper_ui", "movie_upscaling", "motion_blur", "motion_blur_shutter", "window_width", "window_height", "shadow_resolution_version",
        };
        std::vector<std::string> got;
        for (const std::string& k : keys)
            if (k.starts_with("video."))
                got.push_back(k.substr(6));
        CHECK(got == video, "the [video] table's %zu keys", got.size());
    }

    // 6. The saved file loads back to the same values.
    CHECK(settings::Load(saved), "the saved file loads");
    CHECK(settings::GetStoredValue(Id::InternalResolution) == 3, "internal resolution %.0f after a reload",
        settings::GetStoredValue(Id::InternalResolution));
    CHECK(settings::GetStoredValue(Id::Anisotropy) == 8, "anisotropy %.0f after a reload", settings::GetStoredValue(Id::Anisotropy));

    std::filesystem::remove_all(dir, ec);
    if (g_failures)
    {
        printf("settings_order_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("settings_order_test: all passed\n");
    return 0;
}
