// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#include "update_list.h"
#include "json.h"

#include <download/unpack.h>
#include <install/sha256.h>

#include <algorithm>
#include <charconv>
#include <format>
#include <set>

namespace update
{
    namespace
    {
#ifdef SB_GAME_CARBON
        constexpr std::string_view kGame = "carbon";
#else
        constexpr std::string_view kGame = "mw";
#endif
        // No release file comes near this (2 GB is GitHub's own limit).
        constexpr uint64_t kMaxFileBytes = uint64_t(2) << 30;

        bool Text(const json::Value& object, std::string_view name, std::string& out, std::string& error, bool optional = false)
        {
            const json::Value* v = object.Member(name, error);
            if (!error.empty())
                return false;
            if (!v && optional)
                return true;
            if (!v || v->kind != json::Kind::String || v->text.empty() || v->text.size() > 200)
            {
                error = std::format("\"{}\" isn't there as a text", name);
                return false;
            }
            out = v->text;
            return true;
        }

        bool Whole(const json::Value& object, std::string_view name, uint64_t& out, std::string& error)
        {
            const json::Value* v = object.Member(name, error);
            if (!error.empty())
                return false;
            const char* end = v ? v->text.data() + v->text.size() : nullptr;
            if (!v || v->kind != json::Kind::Number || std::from_chars(v->text.data(), end, out).ptr != end || out == 0 || out > kMaxFileBytes)
            {
                error = std::format("\"{}\" isn't there as a size", name);
                return false;
            }
            return true;
        }

        std::string_view PlatformName(Platform p)
        {
            switch (p)
            {
            case Platform::MacOS: return "macos";
            case Platform::Linux: return "steamos";
            case Platform::Windows: return "windows";
            case Platform::IOS: return "ios";
            case Platform::Android: return "android";
            default: return "";
            }
        }
    }

    bool ParseUpdateList(std::string_view text, UpdateList& out, std::string& error)
    {
        out = {};
        error.clear();
        json::Value root;
        if (text.size() > kMaxListBytes)
        {
            error = "too long for an update list";
            return false;
        }
        if (!json::Parse(text, root, error))
            return false;
        if (root.kind != json::Kind::Object)
        {
            error = "not a JSON object";
            return false;
        }
        uint64_t format = 0;
        if (!Whole(root, "format", format, error))
            return false;
        if (format != 1)
        {
            error = std::format("format {}, which this version doesn't know", format);
            return false;
        }
        if (!Text(root, "game", out.game, error) || !Text(root, "repo", out.repo, error) || !Text(root, "tag", out.tag, error) ||
            !Text(root, "version", out.version, error) || !Text(root, "commit", out.commit, error))
            return false;
        const json::Value* files = root.Member("files", error);
        if (!error.empty())
            return false;
        if (!files || files->kind != json::Kind::Array || files->values.empty())
        {
            error = "no \"files\"";
            return false;
        }
        std::set<std::string> names;
        for (const json::Value& f : files->values)
        {
            ListedFile file;
            install::Sha256Digest digest;
            if (f.kind != json::Kind::Object)
            {
                error = "a file that isn't an object";
                return false;
            }
            if (!Text(f, "name", file.name, error) || !Text(f, "platform", file.platform, error) || !Text(f, "arch", file.arch, error) ||
                !Text(f, "sha256", file.sha256, error) || !Whole(f, "size", file.size, error) || !Whole(f, "unpacked", file.unpacked, error) ||
                !Text(f, "min_os", file.minOs, error, true))
                return false;
            if (!download::PlainFileName(file.name) || !names.insert(file.name).second)
            {
                error = "a file name that isn't one, or is there twice";
                return false;
            }
            if (!install::FromHex(file.sha256, digest))
            {
                error = file.name + ": its SHA-256 isn't one";
                return false;
            }
            file.sha256 = install::ToHex(digest);
            out.files.push_back(std::move(file));
        }
        return true;
    }

    const ListedFile* FileFor(const UpdateList& list, const Running& running, std::string_view tag, std::string& error)
    {
        error.clear();
        ReleaseTag listed, now;
        if (list.game != kGame || list.repo != SB_GITHUB_REPO)
            error = std::format("the list is for {} ({})", list.game, list.repo);
        else if (list.tag != tag)
            error = std::format("the list is {}'s, not {}'s", list.tag, tag);
        else if (!ParseReleaseTag(list.tag, listed) || FormatSemver(listed.version) != list.version)
            error = std::format("the list's tag {} and version {} don't belong together", list.tag, list.version);
        else if (!ParseReleaseTag(running.tag, now))
            error = "this is a development build";
        else if (CompareReleaseTags(listed, now) <= 0)
            error = std::format("{} isn't newer than {}", list.tag, running.tag);
        if (!error.empty())
            return nullptr;
        const std::string_view platform = PlatformName(running.device.platform);
        const std::string_view arch = running.device.arch == Arch::Arm64 ? "arm64" : running.device.arch == Arch::X86_64 ? "x86_64" : "";
        for (const std::string& name : DeviceAssetNames(running.device, list.version, listed.windowsBeta))
            for (const ListedFile& file : list.files)
                if (file.name == name)
                {
                    if (file.platform == platform && file.arch == arch)
                        return &file;
                    error = std::format("the list says {} is for {} {}", file.name, file.platform, file.arch);
                    return nullptr;
                }
        error = "the list has no file for this device";
        return nullptr;
    }

    bool OsAtLeast(std::string_view have, std::string_view need)
    {
        while (!have.empty() || !need.empty())
        {
            auto next = [](std::string_view& s) {
                uint64_t n = 0;
                const auto end = std::from_chars(s.data(), s.data() + s.size(), n).ptr;
                s.remove_prefix(size_t(end - s.data()));
                s.remove_prefix(std::min(s.find('.') == 0 ? size_t(1) : s.size(), s.size()));
                return n;
            };
            const uint64_t a = next(have), b = next(need);
            if (a != b)
                return a > b;
        }
        return true;
    }

    std::string SignatureName(const Device& device)
    {
        return UpdateListName(device) + ".sig";
    }

    std::string ReleaseFileUrl(std::string_view base, std::string_view tag, std::string_view name)
    {
        return std::format("{}" SB_GITHUB_REPO "/releases/download/{}/{}", base, tag, name);
    }
}
