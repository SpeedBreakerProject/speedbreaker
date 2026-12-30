// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See locate.h.
#include "locate.h"
#include "installer.h"
#include "placement.h"

#include <user/paths.h>
#ifdef __ANDROID__
#include <platform/android.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <iterator>
#include <map>
#include <mutex>
#include <set>

#ifdef _WIN32
#include <platform/folders.h>
#include <platform/os.h>
#else
#include <pwd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#ifdef __APPLE__
#include <sys/mount.h>
#endif
#include <unistd.h>
#endif

#include <platform/file_io.h>

namespace install
{
    namespace
    {
        namespace fs = std::filesystem;

        bool Hidden(const fs::path& path)
        {
            std::string name = path.filename().string();
            return !name.empty() && name[0] == '.';
        }

#if !defined(__APPLE__) && !defined(_WIN32)
        std::string UserName()
        {
            if (const char* user = std::getenv("USER"); user && *user)
                return user;
            if (const passwd* pw = getpwuid(getuid()))
                return pw->pw_name;
            return {};
        }
#endif

        // default.xex in `dir`, as spelled on disk.
        std::optional<fs::path> FindXex(const fs::path& dir)
        {
            std::error_code ec;
            fs::path xex = dir / "default.xex";
            if (fs::is_regular_file(xex, ec))
                return xex;
            // DEFAULT.XEX from a tool that upper-cases names, on a
            // case-sensitive file system.
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code fileEc;
                if (PathEqualsIgnoreCase(it->path().filename().string(), "default.xex") && it->is_regular_file(fileEc))
                    return it->path();
            }
            return std::nullopt;
        }

        // default.xex in `dir` with the manifest's size (and, if asked, the
        // current marker beside it), as spelled on disk. For a compiled-in
        // manifest, any region's: `used` (if given) says which.
        std::optional<fs::path> UsableXex(const fs::path& dir, bool requireMarker, const Manifest& requested,
            const Manifest** used = nullptr)
        {
            std::error_code ec;
            std::optional<fs::path> found = FindXex(dir);
            if (!found)
                return std::nullopt;
            const fs::path& xex = *found;
            uint64_t size = fs::file_size(xex, ec);
            if (ec)
                return std::nullopt;
            const Manifest& manifest = Pick(requested, ManifestForXexFile(xex));
            if (size != manifest.Xex().size)
                return std::nullopt;
            if (requireMarker && ReadInstallMarker(dir) != std::optional<std::string>(manifest.version))
                return std::nullopt;
            if (used)
                *used = &manifest;
            return xex;
        }

        GameInstall Found(const fs::path& dir, const fs::path& xex, InstallOrigin origin, const Manifest& manifest)
        {
            std::error_code ec;
            GameInstall install;
            fs::path absolute = fs::absolute(dir, ec);
            install.path = (ec ? dir : absolute).lexically_normal();
            install.xex = install.path / xex.filename();
            install.origin = origin;
            install.marker = ReadInstallMarker(dir) == std::optional<std::string>(manifest.version);
            install.manifest = &manifest;
            return install;
        }

        // `found`: the images of an Xbox 360 game (a default.xex in an XDVDFS
        // tree). `others`: every other .iso of the size.
        void Consider(const fs::path& file, uint64_t minSize, const Manifest& manifest,
            std::set<fs::path>& seen, std::vector<DiscImageCandidate>& found, std::vector<DiscImageCandidate>& others)
        {
            std::string extension = file.extension().string();
            if (!PathEqualsIgnoreCase(extension, ".iso"))
                return;
#ifdef _WIN32
            // Only in the cloud (OneDrive): opening it would download 7 GB.
            if (platform::IsCloudOnly(file))
                return;
#endif
            std::error_code ec;
            uint64_t size = fs::file_size(file, ec);
            if (ec || size < minSize)
                return;
            fs::path key = fs::weakly_canonical(file, ec);
            if (!seen.insert(ec ? file : key).second)
                return;

            // Only XDVDFS images whose tree reads can install; a truncated one is
            // kept (with its status) so the UI can say why it won't install
            // rather than leave the user wondering where their image went.
            std::unique_ptr<DiscSource> source;
            Result opened = OpenDiscSource(file, source, { .allowTruncated = true });
            DiscImageCandidate candidate;
            candidate.path = file;
            candidate.size = size;
            if (!source || !source->Find("default.xex"))
            {
                // Not an Xbox 360 game's image (another console's or game's, a
                // video disc, a file that only has the name): kept apart, with
                // the check's reason and what the installer needs, for a scan
                // that finds nothing to install (FindDiscImages).
                candidate.status = !opened.Ok() || !source ? opened : CheckGameVersion(*source, manifest);
                others.push_back(std::move(candidate));
                return;
            }
            XexIdentity identity;
            Result checked = CheckGameVersion(*source, manifest, &identity);
            candidate.titleId = identity.titleId;
            candidate.xexMatches = checked.Ok();
            candidate.status = opened.Ok() ? checked : opened;
            found.push_back(std::move(candidate));
        }
    }

    namespace
    {
        std::string LowerAscii(std::string_view text)
        {
            std::string out(text);
            for (char& c : out)
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
            return out;
        }

        // Every file under `dir` by its lower-case '/'-separated path, for a
        // name that isn't there as spelled (CheckCopy). As the installer
        // lists a folder: linked folders followed, hidden entries skipped,
        // bounded so a folder that isn't a disc can't take long.
        std::map<std::string, fs::path> ListFiles(const fs::path& dir)
        {
            std::map<std::string, fs::path> files;
            std::error_code ec;
            size_t entries = 0;
            fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied
                | fs::directory_options::follow_directory_symlink, ec), end;
            for (; !ec && it != end && ++entries <= 100000; it.increment(ec))
            {
                if (Hidden(it->path()) || it.depth() >= 8)
                {
                    it.disable_recursion_pending();
                    continue;
                }
                std::error_code typeEc;
                if (it->is_regular_file(typeEc))
                    files.emplace(LowerAscii(it->path().lexically_relative(dir).generic_string()), it->path());
            }
            return files;
        }

        // No default.xex, but a folder of the disc's (NFS/, Movies/: the
        // first part of a path the manifests list): a copy cut short before
        // default.xex arrived, not just a folder of that name.
        bool HoldsDiscFolders(const fs::path& dir, const Manifest& requested)
        {
            std::set<std::string> folders;
            const Manifest* self = &requested;
            for (const Manifest* m : IsGameManifest(requested) ? GameManifests() : std::span<const Manifest* const>(&self, 1))
                for (const ManifestFile& f : m->files)
                    if (size_t slash = f.path.find('/'); slash != std::string_view::npos)
                        folders.insert(LowerAscii(f.path.substr(0, slash)));
            std::error_code ec;
            for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code typeEc;
                if (folders.contains(LowerAscii(it->path().filename().string())) && it->is_directory(typeEc))
                    return true;
            }
            return false;
        }

        // A line said once a process: startup looks for the game twice (the
        // disc's language default, then the game itself).
        bool FirstTime(const std::string& line)
        {
            static std::mutex mutex;
            static std::set<std::string> said;
            std::lock_guard lock(mutex);
            return said.insert(line).second;
        }

        // The check's result for the log: a whole copy in one line (with
        // what the check took), one that isn't with every file it lacks.
        void LogCopyCheck(const CopyCheck& check, const char* where)
        {
            const std::string folder = check.path.string();
            if (!check.manifest)
            {
                std::string line = std::format("[install] {} ({}) holds the disc's folders but no default.xex: an "
                    "incomplete copy, not used", where, folder);
                if (FirstTime(line))
                    fprintf(stderr, "%s\n", line.c_str());
                return;
            }
            const std::string region = check.manifest->regionName.empty() ? "test" : std::string(check.manifest->regionName);
            if (check.Whole())
            {
                std::string line = std::format("[install] {} ({}): all {} files of the {} disc there, with their sizes",
                    where, folder, check.listed, region);
                if (FirstTime(line))
                    fprintf(stderr, "%s (checked in %.2f ms)\n", line.c_str(), check.milliseconds);
                return;
            }
            std::string what = check.missing.empty() ? std::string()
                : std::format("{} of its {} files missing", check.missing.size(), check.listed);
            if (!check.wrongSize.empty())
                what += what.empty() ? std::format("{} of its {} files the wrong size", check.wrongSize.size(), check.listed)
                                     : std::format(", {} the wrong size", check.wrongSize.size());
            std::string line = std::format("[install] {} ({}) is not a whole copy of the {} disc: {}; not used", where, folder,
                region, what);
            if (!FirstTime(line))
                return;
            fprintf(stderr, "%s\n", line.c_str());
            for (const std::string& path : check.missing)
                fprintf(stderr, "[install]   missing: %s\n", path.c_str());
            for (const CopyCheck::WrongSize& w : check.wrongSize)
                fprintf(stderr, "[install]   wrong size: %s is %llu bytes, should be %llu\n", w.path.c_str(),
                    (unsigned long long)w.size, (unsigned long long)w.expected);
        }

        fs::path AbsoluteFolder(const fs::path& dir)
        {
            std::error_code ec;
            fs::path absolute = fs::absolute(dir, ec);
            return (ec ? dir : absolute).lexically_normal();
        }
    }

    CopyCheck CheckCopy(const std::filesystem::path& dir, const Manifest& manifest)
    {
        const auto start = std::chrono::steady_clock::now();
        CopyCheck check;
        check.path = dir;
        check.manifest = &manifest;
        check.listed = manifest.files.size();
        std::optional<std::map<std::string, fs::path>> listing;  // only once a name isn't there as spelled
        for (const ManifestFile& f : manifest.files)
        {
            platform::FileInfo info;
            bool there = platform::InfoOf(dir / fs::path(f.path), info) == 0 && info.regular;
            if (!there)
            {
                // Another case on a case-sensitive file system: the game's own
                // lookups ignore case, so such a copy runs as it is.
                if (!listing)
                    listing = ListFiles(dir);
                auto it = listing->find(LowerAscii(f.path));
                there = it != listing->end() && platform::InfoOf(it->second, info) == 0 && info.regular;
            }
            if (!there)
                check.missing.emplace_back(f.path);
            else if (info.size != f.size)
                check.wrongSize.push_back({ std::string(f.path), info.size, f.size });
        }
        check.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return check;
    }

    std::string DescribeIncompleteCopy(const CopyCheck& check, const std::string& shown, bool installer)
    {
        if (check.manifest && check.Whole())
            return {};
        const size_t missing = check.missing.size(), wrong = check.wrongSize.size();
        std::string what;
        if (!check.manifest)
            what = "default.xex is missing";
        else if (missing && wrong)
            what = std::format("{} of the disc's {} files {} missing and {} {} the wrong size", missing, check.listed,
                missing == 1 ? "is" : "are", wrong, wrong == 1 ? "is" : "are");
        else if (missing)
            what = std::format("{} of the disc's {} files {} missing", missing, check.listed, missing == 1 ? "is" : "are");
        else
            what = std::format("{} of the disc's {} files {} the wrong size", wrong, check.listed, wrong == 1 ? "is" : "are");
        const char* state = missing || !check.manifest ? "incomplete" : "damaged";
        if (installer)
            return std::format("The game copy in {} is {}: {}. Copy every file of the extracted disc there again, or install "
                "the game here.", shown, state, what);
        return std::format("The game copy in {} is {} ({}), so it wasn't used. Copy every file of the extracted disc there "
            "again to play from it.", shown, state, what);
    }

    std::string ShownFolder(const std::filesystem::path& folder, const std::string& home, bool ios, std::string_view app)
    {
        // iOS spells the container /private/var/... in one place and
        // /var/... in another: compare without the /private.
        auto plain = [](std::string text)
        {
            if (text.starts_with("/private/"))
                text.erase(0, 8);
            while (text.size() > 1 && text.back() == '/')
                text.pop_back();
            return text;
        };
        const std::string path = plain(folder.generic_string());
        const std::string h = plain(home);
        auto under = [&](const std::string& base) {
            return !base.empty() && base != "/" && path.starts_with(base) && (path.size() == base.size() || path[base.size()] == '/');
        };
        if (ios)
        {
            const std::string documents = h + "/Documents";
            if (!h.empty() && under(documents))
            {
                std::string inside = fs::path(path.substr(documents.size())).relative_path().generic_string();
                return std::format("{}({}'s folder in the Files app)", inside.empty() ? std::string() : inside + " ", app);
            }
            return folder.string();
        }
        if (under(h))
            return "~" + path.substr(h.size());
        return folder.string();
    }

    namespace
    {
        // A folder set up by hand (NFSMW_GAME_DIR, ./game/files): Found if it
        // is a whole copy; otherwise nullopt, and `passedOver` gets it when
        // it is a copy at all (a default.xex of a manifest's size, or the
        // disc's folders without default.xex) with what it lacks.
        std::optional<GameInstall> ByHand(const fs::path& dir, InstallOrigin origin, const char* where,
            const Manifest& requested, std::vector<CopyCheck>* passedOver)
        {
            const Manifest* used = &requested;
            std::optional<fs::path> xex = UsableXex(dir, false, requested, &used);
            CopyCheck check;
            if (xex)
                check = CheckCopy(dir, *used);
            else if (!FindXex(dir) && HoldsDiscFolders(dir, requested))
                check.missing = { "default.xex" };
            else
                return std::nullopt;  // nothing there, or another default.xex: not this game's copy
            check.path = AbsoluteFolder(dir);
            check.origin = origin;
            LogCopyCheck(check, where);
            if (xex && check.Whole())
                return Found(dir, *xex, origin, *used);
            if (passedOver)
                passedOver->push_back(std::move(check));
            return std::nullopt;
        }
    }

    const Manifest* InstalledRegion(const std::filesystem::path& dir)
    {
        if (!ReadInstallMarker(dir))
            return nullptr;
        const Manifest* used = nullptr;
        if (!UsableXex(dir, false, GameManifest(), &used))
            return nullptr;
        return used && IsGameManifest(*used) ? used : nullptr;
    }

    bool IsUsableInstall(const std::filesystem::path& dir, bool requireMarker, const Manifest& manifest)
    {
        return UsableXex(dir, requireMarker, manifest).has_value();
    }

    std::optional<GameInstall> FindGameInstall(const Manifest& requested, std::vector<CopyCheck>* passedOver)
    {
        const Manifest* manifest = &requested;
        // Set up by hand: used only when whole (ByHand logs what isn't).
        if (const char* env = std::getenv("NFSMW_GAME_DIR"); env && *env)
        {
            std::vector<CopyCheck> incomplete;
            if (std::optional<GameInstall> found = ByHand(env, InstallOrigin::Environment, "NFSMW_GAME_DIR", requested, &incomplete))
                return found;
            if (incomplete.empty())
            {
                std::string sizes;
                for (const Manifest* m : IsGameManifest(requested) ? GameManifests() : std::span<const Manifest* const>(&manifest, 1))
                    sizes += std::format("{}{}", sizes.empty() ? "" : " or ", m->Xex().size);
                fprintf(stderr, "[install] NFSMW_GAME_DIR=%s has no default.xex of %s bytes; ignoring it\n", env, sizes.c_str());
            }
            else if (passedOver)
                passedOver->insert(passedOver->end(), incomplete.begin(), incomplete.end());
        }
        if (std::optional<GameInstall> found = ByHand("game/files", InstallOrigin::Development, "./game/files", requested, passedOver))
            return found;

        // An install the player put on another drive.
        if (std::optional<fs::path> recorded = RecordedInstallPath())
        {
            RecoverInterruptedInstall(*recorded, requested);
            if (std::optional<fs::path> xex = UsableXex(*recorded, true, requested, &manifest))
                return Found(*recorded, *xex, InstallOrigin::User, *manifest);
            // Why, for the log (the installer screen says it to the player:
            // DescribeRecordedInstall).
            std::error_code ec;
            fs::file_status status = fs::status(*recorded, ec);
            std::string why = status.type() == fs::file_type::not_found ? "isn't there now (a drive not connected?)"
                : ec ? std::format("can't be read ({})", ec.message())
                     : "isn't a current install (files missing, or an older version)";
            fprintf(stderr, "[install] the game was installed in %s, which %s\n", recorded->string().c_str(), why.c_str());
        }

#ifdef __ANDROID__
        // The game data in the app's external files folder (adb push, or a
        // copy of an install made elsewhere: platform/android.h), with the
        // installer's marker as for any install.
        if (fs::path android = platform::android::GameFolder(); !android.empty())
        {
            if (std::optional<fs::path> xex = UsableXex(android, true, requested, &manifest))
                return Found(android, *xex, InstallOrigin::User, *manifest);
            std::error_code aec;
            if (fs::exists(android / "default.xex", aec))
            {
                std::optional<std::string> marker = ReadInstallMarker(android);
                fprintf(stderr, "[install] %s is not a current install (marker %s)\n", android.c_str(), marker ? marker->c_str() : "missing");
            }
        }
#endif
        fs::path user = DefaultInstallPath();
        // A crash in the middle of a reinstall can leave the old install at
        // .previous, with nothing (or the new install) in its place.
        RecoverInterruptedInstall(user, requested);
        if (std::optional<fs::path> xex = UsableXex(user, true, requested, &manifest))
            return Found(user, *xex, InstallOrigin::User, *manifest);
        std::error_code ec;
        if (fs::exists(user / "default.xex", ec))
        {
            std::optional<std::string> marker = ReadInstallMarker(user);
            std::string versions;
            for (const Manifest* m : IsGameManifest(requested) ? GameManifests() : std::span<const Manifest* const>(&manifest, 1))
                versions += std::format("{}{} ({})", versions.empty() ? "" : " or ", m->version, m->region.empty() ? "test" : m->region);
            fprintf(stderr, "[install] %s is not a current install (marker %s, manifest %s): reinstall\n",
                user.string().c_str(), marker ? marker->c_str() : "missing", versions.c_str());
        }
        return std::nullopt;
    }

    namespace
    {
        fs::path LocationFile()
        {
            return GetUserPath() / "game-location";
        }

#ifndef _WIN32
        // A folder that is the root of a mounted file system.
        bool IsMountPoint(const fs::path& dir)
        {
            struct stat self{}, parent{};
            if (stat(dir.c_str(), &self) != 0 || stat(dir.parent_path().c_str(), &parent) != 0)
                return false;
            return S_ISDIR(self.st_mode) && self.st_dev != parent.st_dev;
        }
#endif
    }

    std::optional<std::filesystem::path> ReadInstallRecord(const std::filesystem::path& file, const portable::Layout& layout)
    {
        FILE* f = platform::OpenStdioFile(file, "rb");
        if (!f)
            return std::nullopt;
        char buffer[4096];
        size_t n = fread(buffer, 1, sizeof(buffer) - 1, f);
        fclose(f);
        // Absolute, or (portable mode) relative to SpeedBreaker's folder; no
        // trailing separator (records before v0.1.1 kept `--dest dir/`'s).
        return portable::ParseRecord(std::string_view(buffer, n), layout);
    }

    bool WriteInstallRecord(const std::filesystem::path& file, const std::string& text)
    {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        fs::path temp = file;
        temp += ".tmp";
        FILE* f = platform::OpenStdioFile(temp, "wb");
        if (!f)
            return false;
        std::string line = text + "\n";
        bool ok = fwrite(line.data(), 1, line.size(), f) == line.size();
        ok = fflush(f) == 0 && ok;
        fsync(fileno(f));
        fclose(f);
        if (ok)
            fs::rename(temp, file, ec);
        return ok && !ec;
    }

    std::optional<std::filesystem::path> RecordedInstallPath()
    {
        return ReadInstallRecord(LocationFile(), portable::Current());
    }

    bool RecordInstallPath(const std::filesystem::path& dir)
    {
        std::error_code ec;
        fs::path file = LocationFile();
        // As the installer compares folders: absolute, links resolved, no
        // trailing separator (`--dest dir/` and `dir` are one record).
        fs::path folder = ResolvedFolder(dir);
        if (SameFolder(folder, DefaultInstallPath()))
        {
            fs::remove(file, ec);
            return !ec;
        }
        // In portable mode, a folder inside SpeedBreaker's is recorded
        // relative to it, so the record still holds once the folder moves.
        return WriteInstallRecord(file, portable::RecordText(folder, portable::Current()));
    }

    std::vector<InstallDestination> InstallDestinations()
    {
        std::vector<InstallDestination> out;
        // Portable mode: SpeedBreaker's own folder (its data/game), and no
        // drive's folder, which would leave the game behind when the folder
        // moves. Choose a folder... still takes any folder.
        if (portable::Current().Active())
        {
            out.push_back({ "SpeedBreaker's folder", DefaultInstallPath(), false });
            return out;
        }
        out.push_back({ "Internal storage", DefaultInstallPath(), false });
#ifndef _WIN32
        auto addVolume = [&](const fs::path& volume)
        {
            if (Hidden(volume) || !IsMountPoint(volume))
                return;
            // Not read-only drives (a disc), nor the system's hidden volumes
            // (macOS Recovery, Preboot, VM).
            struct statvfs vfs{};
            if (statvfs(volume.c_str(), &vfs) != 0 || (vfs.f_flag & ST_RDONLY))
                return;
#ifdef __APPLE__
            struct statfs sfs{};
            if (statfs(volume.c_str(), &sfs) != 0 || (sfs.f_flags & MNT_DONTBROWSE))
                return;
#endif
            std::string label = volume.filename().string();
            out.push_back({ label.empty() ? volume.string() : label, volume / kUserFolderName / "game", true });
        };
#endif
        std::error_code ec;
#ifdef _WIN32
        // Every other local drive that takes files: <drive>:\SpeedBreaker\game.
        for (const platform::Drive& drive : platform::Drives())
            if (!drive.system && !drive.readOnly)
                out.push_back({ drive.label, drive.root / kUserFolderName / "game", drive.removable });
#elif defined(__APPLE__)
        for (fs::directory_iterator it("/Volumes", ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code sameEc;
            if (!fs::equivalent(it->path(), "/", sameEc))
                addVolume(it->path());
        }
#else
        std::string user = UserName();
        std::vector<fs::path> parents = { "/run/media", "/media" };
        if (!user.empty())
        {
            parents.push_back(fs::path("/run/media") / user);
            parents.push_back(fs::path("/media") / user);
        }
        for (const fs::path& parent : parents)
            for (fs::directory_iterator it(parent, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
                addVolume(it->path());
#endif
        return out;
    }

    std::vector<std::filesystem::path> DiscImageSearchFolders()
    {
        std::vector<fs::path> folders;
        auto add = [&](const fs::path& dir)
        {
            std::error_code ec;
            if (fs::is_directory(dir, ec) && std::find(folders.begin(), folders.end(), dir) == folders.end())
                folders.push_back(dir);
        };
#ifdef _WIN32
        // The profile folder (never HOME: Git Bash and MSYS2 set it), the
        // shell's Downloads, Desktop and Documents (wherever OneDrive or the
        // player moved them), Games, and the root of every other local drive.
        fs::path profile = platform::GetKnownFolder(platform::KnownFolder::Profile);
        if (!profile.empty())
            add(profile);
        for (platform::KnownFolder known : { platform::KnownFolder::Downloads, platform::KnownFolder::Desktop, platform::KnownFolder::Documents })
            if (fs::path dir = platform::GetKnownFolder(known); !dir.empty())
                add(dir);
        if (!profile.empty())
            add(profile / "Games");
        for (const platform::Drive& drive : platform::Drives())
            if (!drive.system)
                add(drive.root);
#else
        if (const char* home = std::getenv("HOME"); home && *home)
        {
            fs::path h = home;
            add(h);
            for (const char* sub : { "Downloads", "Desktop", "Documents", "Games" })
                add(h / sub);
        }
#endif
#ifdef _WIN32
#elif defined(__APPLE__)
        // /Volumes also lists the startup disk (a link to /): skip it, a scan of
        // the whole system disk is what the folders above avoid.
        std::error_code ec;
        for (fs::directory_iterator it("/Volumes", ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code sameEc;
            if (!Hidden(it->path()) && !fs::equivalent(it->path(), "/", sameEc))
                add(it->path());
        }
#else
        // SteamOS mounts SD cards and USB drives at /run/media/<user>/<label>
        // (older releases: /run/media/<device>); other distributions use
        // /run/media/<user> or /media/<user>, or /media/<label>. Every folder
        // inside those is a mount point to search.
        auto addChildren = [&](const fs::path& dir)
        {
            std::error_code ec;
            for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
                if (!Hidden(it->path()))
                    add(it->path());
        };
        std::string user = UserName();
        addChildren("/run/media");
        if (!user.empty())
            addChildren(fs::path("/run/media") / user);
        addChildren("/media");
        if (!user.empty())
            addChildren(fs::path("/media") / user);
#endif
        return folders;
    }

    std::vector<DiscImageCandidate> FindDiscImages(const std::vector<std::filesystem::path>& folders,
        uint64_t minSize, const std::atomic<bool>* cancel, const Manifest& manifest)
    {
        std::vector<DiscImageCandidate> found, others;
        std::set<fs::path> seenFiles, listedDirs;
        fs::path library;
#ifndef _WIN32
        if (const char* home = std::getenv("HOME"); home && *home)
            library = fs::path(home) / "Library";
#endif
        auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };

        // Lists `dir`'s .iso files (once per directory, however it is reached)
        // and, for a search folder, collects its subfolders.
        auto list = [&](const fs::path& dir, std::vector<fs::path>* subdirs)
        {
            std::error_code ec;
            fs::path key = fs::weakly_canonical(dir, ec);
            bool filesListed = !listedDirs.insert(ec ? dir : key).second;
            if (filesListed && !subdirs)
                return;
            for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
                 !ec && it != end && !cancelled(); it.increment(ec))
            {
                const fs::path& path = it->path();
                if (Hidden(path))
                    continue;
                std::error_code typeEc;
                if (it->is_directory(typeEc))
                {
                    // ~/Library holds no disc images, and its subfolders are
                    // where macOS privacy prompts come from.
                    if (subdirs && path != library)
                        subdirs->push_back(path);
                }
                else if (!filesListed && it->is_regular_file(typeEc))
                {
                    Consider(path, minSize, manifest, seenFiles, found, others);
                }
            }
        };

        for (const fs::path& folder : folders)
        {
            std::vector<fs::path> subdirs;
            list(folder, &subdirs);
            std::sort(subdirs.begin(), subdirs.end());
            for (const fs::path& sub : subdirs)
            {
                if (cancelled())
                    return found;
                list(sub, nullptr);
            }
        }

        // A file that isn't an Xbox 360 game's image is listed only when the
        // scan found nothing to install: left out then, a Rescan showed nothing
        // and the player had no word on why (GitHub issue #108). Beside an
        // image that installs, it would only be one more row to pass.
        if (std::none_of(found.begin(), found.end(), [](const DiscImageCandidate& c) { return c.status.Ok(); }))
            found.insert(found.end(), std::make_move_iterator(others.begin()), std::make_move_iterator(others.end()));

        std::sort(found.begin(), found.end(), [](const DiscImageCandidate& a, const DiscImageCandidate& b)
        {
            if (a.status.Ok() != b.status.Ok())
                return a.status.Ok();
            return a.path < b.path;
        });
        return found;
    }
}
