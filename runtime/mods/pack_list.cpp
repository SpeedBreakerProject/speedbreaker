// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See pack_list.h.
#include "pack_list.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace mods::packs
{
    namespace
    {
#include "pack_list.inc"

        bool EnvOn(const char* name)
        {
            const char* v = std::getenv(name);
            return v && *v && std::strcmp(v, "0") != 0;
        }

        // "http://127.0.0.1:8080/x" -> true: http to the loopback only. The
        // host, an optional port (digits), then '/' or the end: nothing else,
        // so no user part ("http://127.0.0.1:80@example.com" is example.com).
        bool HttpLoopback(std::string_view url)
        {
            constexpr std::string_view kHttp = "http://";
            if (!url.starts_with(kHttp))
                return false;
            std::string_view rest = url.substr(kHttp.size());
            for (std::string_view host : { "127.0.0.1", "localhost", "[::1]" })
                if (rest.starts_with(host))
                {
                    std::string_view after = rest.substr(host.size());
                    if (after.starts_with(':'))
                    {
                        size_t end = 1;
                        while (end < after.size() && after[end] >= '0' && after[end] <= '9')
                            end++;
                        if (end == 1)
                            return false;  // no port after the ':'
                        after = after.substr(end);
                    }
                    return after.empty() || after[0] == '/';
                }
            return false;
        }
    }

    std::span<const Pack> All()
    {
        return kPacks;
    }

    uint32_t ThisPlatform()
    {
#if defined(_WIN32)
        return kWindows;
#elif defined(__APPLE__) && TARGET_OS_IOS
        return kIos;
#elif defined(__APPLE__)
        return kMacOs;
#else
        return kLinux;
#endif
    }

    const Pack* Find(std::string_view key)
    {
        for (const Pack& p : kPacks)
            if (key == p.key && (p.platforms & ThisPlatform()))
                return &p;
        return nullptr;
    }

    const File* FindFile(const Pack& pack, std::string_view path)
    {
        const File* begin = pack.files;
        const File* end = pack.files + pack.fileCount;
        const File* it = std::lower_bound(begin, end, path,
            [](const File& f, std::string_view p) { return std::string_view(f.path) < p; });
        return it != end && path == it->path ? it : nullptr;
    }

    bool UnlistedAllowed()
    {
        // Read each time (a getenv; the tests change it), logged the first time it's on.
        const bool on = EnvOn("NFSMW_MODS_UNLISTED");
        static std::once_flag logged;
        if (on)
            std::call_once(logged, [] {
                fprintf(stderr,
                    "[mods] DEVELOPER SWITCH NFSMW_MODS_UNLISTED is set: texture files that are "
                    "NOT on SpeedBreaker's pack list will be loaded, and listed ones are not "
                    "checked. For pack authors testing their work only; never set it to play.\n");
            });
        return on;
    }

    std::string DownloadBase(bool& http)
    {
        static std::once_flag logged;
        http = false;
        const char* v = std::getenv("NFSMW_MODS_DOWNLOAD_BASE");
        if (!v || !*v)
            return {};
        std::string base(v);
        while (!base.empty() && base.back() == '/')
            base.pop_back();
        const bool https = base.starts_with("https://") && base.size() > 8;
        const bool loopback = HttpLoopback(base);
        std::call_once(logged, [&] {
            fprintf(stderr,
                https || loopback
                    ? "[mods] NFSMW_MODS_DOWNLOAD_BASE: packs download from %s/<file> "
                      "(a test setting; the listed SHA-256 still decides what installs)\n"
                    : "[mods] NFSMW_MODS_DOWNLOAD_BASE=%s refused: only https, or http to "
                      "127.0.0.1, localhost or [::1]\n",
                base.c_str());
        });
        if (!https && !loopback)
            return {};
        http = loopback;
        return base;
    }

    std::string DownloadUrl(const Pack& pack, bool& http)
    {
        std::string base = DownloadBase(http);
        if (base.empty())
        {
            http = false;
            return pack.url;
        }
        return base + "/" + pack.file;
    }

    const File* Listed(const Pack& pack, const std::filesystem::path& packFolder,
        const std::filesystem::path& path, uint64_t size)
    {
        const std::filesystem::path rel = path.lexically_relative(packFolder);
        if (rel.empty() || rel.is_absolute())
            return nullptr;
        const std::u8string text = rel.generic_u8string();
        const std::string_view view(reinterpret_cast<const char*>(text.data()), text.size());
        if (view.starts_with("../") || view == "..")
            return nullptr;
        const File* file = FindFile(pack, view);
        return file && file->size == size ? file : nullptr;
    }
}
