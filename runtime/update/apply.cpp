// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See apply.h.
#include <stdafx.h>
#include "apply.h"
#include "release_names.h"
#include "signature.h"
#include "swap.h"
#include "update_list.h"

#include <cpu/host_cpu.h>
#include <download/unpack.h>
#include <install/placement.h>
#include <platform/child.h>
#include <platform/file_io.h>
#include <report/internal.h>
#include <report/report.h>
#include <user/paths.h>

#include "updater.h"

#include <csignal>
#include <fcntl.h>
#include <fstream>

#ifdef __APPLE__
#include <crt_externs.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#endif
#ifdef __linux__
#include <sys/syscall.h>
#endif
#ifdef _WIN32
#include <io.h>
#include <platform/os.h>
#include <process.h>
#else
#include <unistd.h>
#endif

#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define SB_UPDATE_NOW 0
#else
#define SB_UPDATE_NOW 1
#endif

namespace fs = std::filesystem;

namespace update::apply
{
    std::string VersionLine()
    {
        const char* tag = report::ReleaseTag();
        return std::format(SB_APP_NAME " {} ({})", *tag ? std::string(tag) : std::format("v{} development build", report::Version()), report::BuildId());
    }

    namespace
    {
        std::string Label(const std::string& tag)
        {
            ReleaseTag t;
            return ParseReleaseTag(tag, t) ? ReleaseLabel(t) : tag;
        }
    }

#if SB_UPDATE_NOW
    namespace
    {
        // The file a player (or Steam) starts, the plan's own place for it,
        // and how the new version is started for --version.
#if defined(__APPLE__)
        constexpr const char* kProgram = "Program.app";  // (the real app keeps the name the player gave it)
        constexpr bool kProgramFirst = true;
#elif defined(_WIN32)
        constexpr const char* kProgram = SB_ASSET_PREFIX ".exe";
        constexpr bool kProgramFirst = true;
#else
        constexpr const char* kProgram = "speedbreaker.sh";
        constexpr bool kProgramFirst = false;
#endif
        constexpr const char* kSums = "SHA256SUMS";
        constexpr size_t kMaxSums = 256 << 10;

        struct Place
        {
            fs::path program;     // the app (macOS), or the folder the game runs from
            fs::path root;        // swap.h's folder: root/.update
            std::string blocked;  // one line for the player
        };

        std::string ReadText(const fs::path& path, size_t limit)
        {
            std::ifstream in(path, std::ios::binary);
            std::string text(limit + 1, '\0');
            if (!in)
                return {};
            in.read(text.data(), std::streamsize(text.size()));
            text.resize(size_t(in.gcount()));
            return text.size() > limit ? std::string() : text;
        }

        bool WriteText(const fs::path& path, std::string_view text)
        {
            fs::path part = path;
            part += ".new";
            {
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                out.write(text.data(), std::streamsize(text.size()));
                if (!out.flush())
                    return false;
            }
            return platform::AtomicReplace(part, path) == 0;
        }

        std::string FirstLine(std::string text)
        {
            text.resize(std::min(text.find_first_of("\r\n"), text.size()));
            return text;
        }

        // For the log: what a tool said, on one line.
        std::string OneLine(std::string text)
        {
            for (char& c : text)
                if (c == '\n' || c == '\r')
                    c = ' ';
            while (!text.empty() && text.back() == ' ')
                text.pop_back();
            return text.size() > 400 ? "..." + text.substr(text.size() - 400) : text;
        }

        std::string HowItEnded(const platform::ChildRun& run)
        {
            return std::format("{}{}{}", run.error.empty() ? std::format("exit code {}", run.exitCode) : run.error, run.output.empty() ? "" : ": ", OneLine(run.output));
        }

#ifdef __APPLE__
        bool SameDrive(const fs::path& a, const fs::path& b)
        {
            struct stat x{}, y{};
            return stat(a.c_str(), &x) == 0 && stat(b.c_str(), &y) == 0 && x.st_dev == y.st_dev;
        }

        // Whether two folders can change places in one step where `root` is.
        // APFS can, FAT can, HFS+ and exFAT can't, and what a drive says of
        // itself (VOL_CAP_INT_RENAME_SWAP) is wrong for two of the four: so
        // anywhere but on APFS it is tried, with two empty folders.
        bool CanSwap(const fs::path& root)
        {
            struct statfs drive{};
            if (statfs(root.c_str(), &drive) == 0 && std::strcmp(drive.f_fstypename, "apfs") == 0)
                return true;
            const fs::path a = root / ".update-a", b = root / ".update-b";
            mkdir(a.c_str(), 0755);
            mkdir(b.c_str(), 0755);
            const bool can = renamex_np(a.c_str(), b.c_str(), RENAME_SWAP) == 0;
            rmdir(a.c_str());
            rmdir(b.c_str());
            return can;
        }
#endif

        Place FindPlace()
        {
            Place p;
            std::error_code ec;
            p.program = install::BundleFolder();
            if (p.program.empty())
            {
                p.blocked = "This copy's folder isn't known, so it can't replace itself.";
                return p;
            }
#ifdef __APPLE__
            if (p.program.extension() != ".app")
            {
                p.blocked = "This copy isn't an app, so it can't replace itself.";
                return p;
            }
            const fs::path beside = p.program.parent_path();
            struct statfs drive{};
            const bool readOnly = statfs(p.program.c_str(), &drive) == 0 && (drive.f_flags & MNT_RDONLY);
            if (readOnly || p.program.string().find("/AppTranslocation/") != std::string::npos)
            {
                p.blocked = "To update from here, first move " SB_APP_NAME " to the Applications folder and open it there.";
                return p;
            }
            if (access(p.program.c_str(), W_OK) != 0 || platform::CheckWritableFolder(beside, platform::NewEntry::Folder) != 0)
            {
                p.blocked = std::format("Your account can't change {}. Get the update from the download page.", beside.string());
                return p;
            }
            // The data folder, out of sight of Spotlight; the last step is a
            // rename, so it must be the app's own drive.
            p.root = GetUserPath() / "updates";
            fs::create_directories(p.root, ec);
            if (!SameDrive(p.root, p.program))
                p.root = beside;
            if (!CanSwap(p.root))
            {
                p.blocked = "This drive's format doesn't let " SB_APP_NAME " replace itself. Get the update from the download page.";
                return p;
            }
#else
            p.root = p.program;
            if (!fs::is_regular_file(p.program / kProgram, ec) || !fs::is_regular_file(p.program / kSums, ec))
            {
                p.blocked = "This copy isn't a whole download, so it can't replace itself.";
                return p;
            }
#ifdef _WIN32
            if (_wcsicmp(install::RunningProgram().filename().c_str(), fs::path(kProgram).c_str()) != 0)
            {
                p.blocked = std::format("To update from here, {} has to have its own name.", kProgram);
                return p;
            }
#endif
            if (platform::CheckWritableFolder(p.program, platform::NewEntry::File) != 0 || platform::CheckWritableFolder(p.program, platform::NewEntry::Folder) != 0)
            {
                p.blocked = std::format("{} can't be written to. Get the update from the download page.", p.program.string());
                return p;
            }
#ifdef __linux__
            for (const char* tool : { "tar", "xz" })
                if (access((std::string("/usr/bin/") + tool).c_str(), X_OK) != 0)
                {
                    p.blocked = std::format("Updating from here needs {}, which this system doesn't have.", tool);
                    return p;
                }
#endif
#endif
            return p;
        }

        const Place& Here()
        {
            static const Place place = FindPlace();
            return place;
        }

        fs::path Work()
        {
            return Here().root / swap::kFolder;
        }

        // What the menu asks every frame, read from disk only when it changes.
        std::mutex s_mutex;
        std::string s_readyTag, s_previousTag, s_note;
        intptr_t s_lock = -1;   // .update, held while this copy runs (ClaimWork)
        bool s_second = false;  // another copy holds it
        // incoming/ is filled by a download's last step (its own thread) and
        // taken by Restart Now and Go Back (the main thread): one at a time.
        std::mutex s_incoming;
        // Which of the two was pressed: from then on incoming/ is the swap's.
        enum class Asked { Nothing, Update, GoBack };
        std::atomic<Asked> s_asked{ Asked::Nothing };

#ifdef __APPLE__
        // Every copy of the app on the data folder's drive has the same
        // .update. `app` says which of them the swap, the trial and the kept
        // version belong to. (An app that isn't there any more was moved, or
        // replaced: then the version decides, swap::Tidy.)
        bool AnotherApps()
        {
            const std::string app = FirstLine(ReadText(Work() / "app", 4096));
            std::error_code ec;
            return !app.empty() && app != Here().program.string() && fs::is_directory(fs::path(app), ec);
        }
#else
        bool AnotherApps() { return false; }
#endif

        // incoming/ is free for a download: no swap is under way, or only one
        // of which nothing has happened yet (called off then). On a Mac the
        // files don't tell which of the two it is.
        bool IncomingIsFree()
        {
            if (s_asked != Asked::Nothing)
                return false;
            if (!swap::Pending(Here().root))
                return true;
#ifdef __APPLE__
            return false;
#else
            return swap::CallOff(Here().root, true);
#endif
        }

        void ReadState()
        {
            std::string ready, previous;
            // (A swap that isn't finished still needs what is in incoming/,
            // and is neither waiting for a restart nor done.)
            if (!Here().root.empty() && !swap::Pending(Here().root))
            {
                std::error_code ec;
                ready = FirstLine(ReadText(Work() / "ready", 200));
                ReleaseTag then, now;
                if (!ready.empty() && (!ParseReleaseTag(ready, then) || !fs::is_directory(Work() / "incoming", ec) ||
                                          (ParseReleaseTag(report::ReleaseTag(), now) && CompareReleaseTags(then, now) <= 0)))
                {
                    // This version or an older one (the player updated by hand meanwhile).
                    fprintf(stderr, "[update] %s waited for a restart: no longer newer than this version, deleted\n", ready.c_str());
                    platform::RemoveFile(Work() / "ready");
                    fs::remove_all(Work() / "incoming", ec);
                    ready.clear();
                }
                if (!AnotherApps())
                    previous = swap::PreviousTag(Here().root, report::ReleaseTag());
            }
            std::lock_guard lock(s_mutex);
            s_readyTag = ready;
            s_previousTag = previous;
        }

        // Every file's contents on the drive before anything relies on them.
        bool Flush(const fs::path& folder, std::string& error)
        {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(folder, fs::directory_options::none, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec) || it->is_symlink(ec))
                    continue;
#ifdef _WIN32
                const int fd = platform::OpenFile(it->path(), O_RDWR);
                const bool ok = fd >= 0 && _commit(fd) == 0;
                if (fd >= 0)
                    _close(fd);
#else
                const int fd = platform::OpenFile(it->path(), O_RDONLY | O_CLOEXEC);
                const bool ok = fd >= 0 && fsync(fd) == 0;
                if (fd >= 0)
                    close(fd);
#endif
                if (!ok)
                {
                    error = it->path().string() + ": " + std::strerror(errno);
                    return false;
                }
            }
            if (ec)
                error = ec.message();
            platform::SyncDirectory(folder);
            return !ec;
        }

        // Both versions' plans. The Mac's has one entry: the app.
        // `checked`: the unpacked files were held against their list just now.
        bool Plans(const std::string& to, bool checked, swap::Plan& forward, swap::Plan& back, std::string& error)
        {
            const std::string from = report::ReleaseTag();
#ifdef __APPLE__
            forward = { from, to, true, { { swap::Entry::Kind::Folder, kProgram } } };
            back = { to, from, false, forward.entries };
            return true;
#else
            std::vector<swap::Sum> oldSums, newSums;
            if (!swap::ParseSums(ReadText(Here().root / kSums, kMaxSums), oldSums, error) ||
                !swap::ParseSums(ReadText(Work() / "incoming" / kSums, kMaxSums), newSums, error) ||
                (!checked && !(error = swap::CheckTree(Work() / "incoming", newSums)).empty()) ||
                !swap::MakePlans(from, to, oldSums, newSums, kProgram, kProgramFirst, forward, back, error))
                return false;
            if (const std::string own = swap::InTheWay(Here().root, forward, oldSums); !own.empty())
            {
                error = std::format("the new version brings {}, and something of that name that isn't this version's is there already", own);
                return false;
            }
            return true;
#endif
        }

        using download::Error;
        using download::Failure;

        constexpr const char* kCantInstall = "This download can't be installed here. Nothing was changed. Please use the download page.";

        // Runs one of the system's tools; false with `f`.
        bool Tool(const download::Context& ctx, const fs::path& program, const std::vector<std::string>& args, const char* what, Failure& f)
        {
            platform::ChildOptions options;
            options.plainEnvironment = true;
            options.timeoutSeconds = 300;
            options.cancelled = [&] { return ctx.Cancelled(); };
            const platform::ChildRun run = platform::RunChild(program, args, options);
            if (run.Ok())
                return true;
            f = { run.cancelled ? Error::Cancelled : Error::Rejected, std::format("{}: {}", what, HowItEnded(run)), 0, kCantInstall };
            return false;
        }

        // The file unpacked to .update/incoming, and checked.
        bool Unpack(const download::Context& ctx, const fs::path& file, Failure& f)
        {
            const fs::path work = Work(), incoming = work / "incoming";
            std::error_code ec;
#if defined(__APPLE__)
            const fs::path mount = work / "mount";
            fs::create_directories(mount, ec);
            fs::create_directories(incoming, ec);
            if (ec)
            {
                f = download::CantWrite(work, ec.message());
                return false;
            }
            // (A mount an earlier try left behind.)
            platform::ChildOptions quiet;
            quiet.plainEnvironment = true;
            quiet.timeoutSeconds = 60;
            // (A macOS after 27 may come without hdiutil, which 27 calls
            // deprecated; diskutil does the same there.)
            const bool hdiutil = access("/usr/bin/hdiutil", X_OK) == 0;
            auto detach = [&] {
                return hdiutil ? platform::RunChild("/usr/bin/hdiutil", { "detach", mount.string(), "-force" }, quiet)
                               : platform::RunChild("/usr/sbin/diskutil", { "eject", mount.string() }, quiet);
            };
            if (!SameDrive(mount, work))
                detach();
            if (!(hdiutil ? Tool(ctx, "/usr/bin/hdiutil", { "attach", "-readonly", "-nobrowse", "-noautoopen", "-mountpoint", mount.string(), file.string() }, "the disc image", f)
                          : Tool(ctx, "/usr/sbin/diskutil", { "image", "attach", "--readOnly", "--nobrowse", "--mountPoint", mount.string(), file.string() }, "the disc image", f)))
                return false;
            fs::path app;
            for (fs::directory_iterator it(mount, ec), end; !ec && it != end; it.increment(ec))
                if (it->path().extension() == ".app" && it->is_directory() && !it->is_symlink())
                    app = it->path();
            const bool copied = !app.empty() && Tool(ctx, "/usr/bin/ditto", { app.string(), (incoming / kProgram).string() }, "copying the app", f);
            if (app.empty())
                f = { Error::Rejected, "no app in the disc image", 0, kCantInstall };
            const platform::ChildRun detached = detach();
            if (!detached.Ok())
                fprintf(stderr, "[update] the disc image stays mounted for now: %s\n", HowItEnded(detached).c_str());
            fs::remove(mount, ec);
            return copied && Tool(ctx, "/usr/bin/codesign", { "--verify", "--deep", "--strict", (incoming / kProgram).string() }, "the app's signature", f);
#else
#if defined(_WIN32)
            download::ZipArchive zip;
            if (const download::ZipCheck check = download::OpenZip(file, "", zip, true); check.error != download::ZipError::None)
            {
                f = { Error::Rejected, check.detail, 0, kCantInstall };
                return false;
            }
            const uint64_t files = zip.contents.files;
            ctx.Progress(0, files);
            const download::Extracted got = download::ExtractZip(zip, incoming, [&] { return ctx.Cancelled(); }, [&](uint64_t done) { ctx.Progress(done, files); });
            if (got.result == download::Extract::CantWrite)
                f = download::CantWrite(got.detail, "unpacking");
            else if (got.result != download::Extract::Ok)
                f = { got.result == download::Extract::Cancelled ? Error::Cancelled : Error::Damaged, got.detail };
            if (got.result != download::Extract::Ok)
                return false;
#else
            // One folder in it, which becomes incoming/. (The archive is the
            // signed list's own, byte for byte; what it may hold is checked below.)
            const fs::path unpacked = work / "unpacked";
            fs::remove_all(unpacked, ec);
            fs::create_directories(unpacked, ec);
            if (ec)
            {
                f = download::CantWrite(unpacked, ec.message());
                return false;
            }
            if (!Tool(ctx, "/usr/bin/tar", { "-xJf", file.string(), "-C", unpacked.string(), "--no-same-owner" }, "unpacking", f))
                return false;
            fs::path top;
            size_t entries = 0;
            for (fs::directory_iterator it(unpacked, ec), end; !ec && it != end; it.increment(ec), entries++)
                top = it->path();
            if (entries != 1 || fs::is_symlink(top, ec) || !fs::is_directory(top, ec))
            {
                f = { Error::Rejected, std::format("{} entries at its top, not one folder", entries), 0, kCantInstall };
                return false;
            }
            fs::rename(top, incoming, ec);
            if (ec)
            {
                f = download::CantWrite(incoming, ec.message());
                return false;
            }
            fs::remove_all(unpacked, ec);
#endif
            std::vector<swap::Sum> sums;
            std::string error;
            if (!swap::ParseSums(ReadText(incoming / kSums, kMaxSums), sums, error) || !(error = swap::CheckTree(incoming, sums)).empty())
            {
                f = { Error::Rejected, "its files: " + error, 0, kCantInstall };
                return false;
            }
            return true;
#endif
        }

        fs::path NewProgram()
        {
#ifdef __APPLE__
            return Work() / "incoming" / kProgram / "Contents" / "MacOS" / install::RunningProgram().filename();
#else
            return Work() / "incoming" / kProgram;
#endif
        }

        bool Prepare(const download::Context& ctx, const fs::path& file, const std::string& tag, std::string& log, Failure& f)
        {
            const auto started = std::chrono::steady_clock::now();
            const fs::path work = Work();
            std::error_code ec;
            std::lock_guard incoming(s_incoming);
            if (ctx.Cancelled())
            {
                f = { Error::Cancelled, "cancelled" };
                return false;
            }
            if (s_second)
            {
                f = { Error::Rejected, "another copy of the game is running from here", 0, kCantInstall };
                return false;
            }
            if (!IncomingIsFree())
            {
                f = { Error::Rejected, "an earlier swap isn't finished", 0, kCantInstall };
                return false;
            }
            // One that waited before this one.
            platform::RemoveFile(work / "ready");
            platform::RemoveFile(work / "told");
            fs::remove_all(work / "incoming", ec);
            {
                std::lock_guard lock(s_mutex);
                s_readyTag.clear();
            }
            std::string error;
            bool ok = Unpack(ctx, file, f);
            if (swap::Plan forward, back; ok && !Plans(tag, true, forward, back, error))
            {
                f = { Error::Rejected, error, 0, kCantInstall };
                ok = false;
            }
            if (ok)
            {
                // It starts here at all, and is what the list says.
                platform::ChildOptions options;
                options.timeoutSeconds = 60;
                options.cancelled = [&] { return ctx.Cancelled(); };
                options.without = { "DISPLAY", "WAYLAND_DISPLAY" };  // no message on screen from a launcher that refuses
                const platform::ChildRun run = platform::RunChild(NewProgram(), { "--version" }, options);
                const std::string want = SB_APP_NAME " " + tag + " (";
                ok = run.Ok() && (run.output.starts_with(want) || run.output.find("\n" + want) != std::string::npos);
                if (!ok)
                    f = { run.cancelled ? Error::Cancelled : Error::Rejected, std::format("its --version: {}", HowItEnded(run)), 0,
                        std::format("{} doesn't start on this device, so it wasn't installed. Nothing was changed.", Label(tag)) };
            }
            if (ok && !Flush(work / "incoming", error))
            {
                f = download::CantWrite(work, error);
                ok = false;
            }
            if (ok && !WriteText(work / "ready", tag + "\n"))
            {
                f = download::CantWrite(work / "ready", std::strerror(errno));
                ok = false;
            }
            if (!ok)
            {
                fs::remove_all(work / "incoming", ec);
                fs::remove_all(work / "unpacked", ec);
                return false;
            }
            platform::SyncDirectory(work);
            log = std::format("unpacked and checked in {:.1f} s, {} waits for a restart", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(), tag);
            ReadState();
            return true;
        }

        // The release's file, from its signed list.
        bool Resolve(const download::Context& ctx, const Running& running, const std::string& tag, download::Target& target, Failure& f)
        {
            constexpr const char* kNoList = "This release can't be installed from here. Please use the download page.";
            // (Before the download, not only after it.)
            if (std::lock_guard incoming(s_incoming); !IncomingIsFree())
            {
                f = { Error::Rejected, "an earlier swap isn't finished", 0, kCantInstall };
                return false;
            }
            std::string base = "https://github.com/";
            if (const char* feed = std::getenv("NFSMW_UPDATE_FEED"); feed && *feed)
            {
                // (A test's server. What it offers must be signed all the same.)
                base = feed;
                if (!base.ends_with('/'))
                    base += '/';
                target.allowHttp = true;
            }
            const std::string listName = UpdateListName(running.device);
            std::string text, signature, error;
            if (!ctx.Get(ReleaseFileUrl(base, tag, listName), kMaxListBytes, text, f, "the update list", true, target.allowHttp) ||
                !ctx.Get(ReleaseFileUrl(base, tag, SignatureName(running.device)), 1024, signature, f, "its signature", true, target.allowHttp))
            {
                if (f.error == Error::NotAvailable)
                    f.message = kNoList;
                return false;
            }
            if (!Signed(text, signature, UpdateKeys()))
            {
                f = { Error::Rejected, std::format("{}: the signature isn't one of the project's keys'", listName), 0,
                    "This update isn't signed by the " SB_APP_NAME " project, so nothing was installed." };
                return false;
            }
            UpdateList list;
            if (!ParseUpdateList(text, list, error))
            {
                f = { Error::Rejected, listName + ": " + error, 0, kNoList };
                return false;
            }
            const ListedFile* file = FileFor(list, running, tag, error);
            if (!file)
            {
                f = { Error::Rejected, listName + ": " + error, 0, kNoList };
                return false;
            }
#ifdef __APPLE__
            char have[32] = {};
            size_t size = sizeof(have) - 1;
            if (sysctlbyname("kern.osproductversion", have, &size, nullptr, 0) == 0 && !OsAtLeast(have, file->minOs))
            {
                f = { Error::Rejected, std::format("needs macOS {}, this is {}", file->minOs, have), 0,
                    std::format("{} needs macOS {} or newer. This Mac has {}, and your version keeps working.", Label(tag), file->minOs, have) };
                return false;
            }
#endif
            target.url = ReleaseFileUrl(base, tag, file->name);
            target.name = file->name;
            target.sha256 = file->sha256;
            target.size = file->size;
            target.version = Label(tag);
            // The file, and its contents beside it.
            target.spaceFactor = uint32_t(1 + (file->unpacked + file->size - 1) / file->size);
            fprintf(stderr, "[update] %s: signed list for %s (%s): %s, %llu bytes\n", tag.c_str(), list.game.c_str(), list.commit.c_str(), file->name.c_str(),
                (unsigned long long)file->size);
            return true;
        }

        void WriteFailed(const std::string& why)
        {
            fprintf(stderr, "[update] the swap failed: %s\n", why.c_str());
            WriteText(Work() / "failed", why + "\n");
        }

        // The game's own arguments, for the version that takes over.
        std::vector<std::string> Arguments(int argc, char** argv)
        {
            std::vector<std::string> args;
            for (int i = 1; i < argc; i++)
                args.emplace_back(argv[i]);
            return args;
        }

#if defined(__APPLE__)
        // The decided swap: the two apps change places, then the one that
        // left is put away. False: nothing has changed.
        bool SwapApps()
        {
            const fs::path work = Work();
            if (renamex_np(Here().program.c_str(), (work / "incoming" / kProgram).c_str(), RENAME_SWAP) != 0)
            {
                WriteFailed(std::format("{}: {}", Here().program.string(), std::strerror(errno)));
                swap::CallOff(Here().root, true);
                return false;
            }
            return true;
        }

        swap::Finished PutAway()
        {
            const fs::path work = Work();
            std::error_code ec;
            if (fs::exists(work / "incoming" / kProgram, ec))
            {
                fs::create_directories(work / "outgoing", ec);
                fs::rename(work / "incoming" / kProgram, work / "outgoing" / kProgram, ec);
            }
            return swap::Finish(Here().root);
        }

        // A new instance of the app that is in place now. (`open` starts it
        // afresh: of this process' environment it gets the game's and SDL's switches only.)
        bool OpenApp(const std::vector<std::string>& args)
        {
            std::vector<std::string> words = { "-n", "-a", Here().program.string() };
            for (char** e = *_NSGetEnviron(); *e; e++)
                for (std::string_view keep : { "NFSMW_", "SDL_", "HOME=" })
                    if (std::string_view(*e).starts_with(keep))
                        words.insert(words.end(), { "--env", *e });
            words.insert(words.end(), { "--args", "--after-update", std::to_string(getpid()) });
            words.insert(words.end(), args.begin(), args.end());
            platform::ChildOptions options;
            options.plainEnvironment = true;
            options.timeoutSeconds = 30;
            const platform::ChildRun run = platform::RunChild("/usr/bin/open", words, options);
            if (!run.Ok())
                fprintf(stderr, "[update] couldn't start the app again: %s\n", HowItEnded(run).c_str());
            return run.Ok();
        }

        void WaitForEnd(int pid)
        {
            for (int i = 0; i < 200 && pid > 1 && kill(pid, 0) == 0; i++)
                usleep(50'000);
        }
#elif defined(_WIN32)
        // The swap is decided: the version that comes does it, from where it
        // is, once this process has ended.
        bool StartHelper(const std::vector<std::string>& args)
        {
            std::vector<std::string> words = { "--finish-update", std::to_string(_getpid()) };
            words.insert(words.end(), args.begin(), args.end());
            std::string error;
            if (platform::StartProgram(NewProgram(), words, Here().root, error))
                return true;
            WriteFailed("the helper didn't start: " + error);
            swap::CallOff(Here().root, true);
            return false;
        }

        void WaitForEnd(int pid)
        {
            platform::WaitForProcess(static_cast<unsigned long>(pid), 15);
        }
#else
        void WaitForEnd(int) {}  // (the launcher took this process' place: it is the same one)
#endif

        std::atomic<bool> s_framesShown{ false };
        int s_frames = 0;  // (main thread)

        // .update is the running copy's as long as it runs. A second copy
        // started beside it (an impatient double click, right after an
        // update) finishes nothing there and doesn't count as a start that
        // showed no picture. (A lock that can't be had at all: as alone.)
        void ClaimWork()
        {
            if (s_lock < 0)
                s_lock = platform::LockFolder(Work(), s_second);
        }

        // --after-update [<pid>] at the front of the arguments: how many
        // words it is (0: it isn't there).
        int AfterUpdateWords(int argc, char** argv)
        {
            if (argc < 2 || std::strcmp(argv[1], "--after-update") != 0)
                return 0;
            return argc > 2 && argv[2][0] >= '0' && argv[2][0] <= '9' ? 2 : 1;
        }
    }

    void WaitForOldCopy(int argc, char** argv)
    {
        if (AfterUpdateWords(argc, argv) == 2)
            WaitForEnd(std::atoi(argv[2]));
    }

    bool Supported()
    {
        return !UpdateKeys().empty();
    }

    const std::string& Blocked()
    {
        static const std::string kSecond = "The game is running twice. Close the other one to update from here.";
        return s_second ? kSecond : Here().blocked;
    }

    download::Task UpdateTask(const Result& result)
    {
        download::Task task;
        const std::string tag = result.latestTag;
        task.label = "update " + tag;
        task.folder = Work();
        task.keepFolder = true;  // ClaimWork's lock is on this very folder
        std::error_code ec;
        fs::create_directories(task.folder, ec);
        ClaimWork();
        task.userAgent = std::string("SpeedBreaker/") + report::Version();
        task.resolve = [tag, running = RunningBuild()](const download::Context& ctx, download::Target& target, Failure& f) {
            return Resolve(ctx, running, tag, target, f);
        };
        task.finish = [tag](const download::Context& ctx, const fs::path& file, std::string& log, Failure& f) {
            return Prepare(ctx, file, tag, log, f);
        };
        return task;
    }

    std::string ReadyTag()
    {
        std::lock_guard lock(s_mutex);
        return s_readyTag;
    }

    std::string ReadyLabel()
    {
        const std::string tag = ReadyTag();
        return tag.empty() ? tag : Label(tag);
    }

    std::string PreviousLabel()
    {
        std::lock_guard lock(s_mutex);
        return s_previousTag.empty() ? s_previousTag : Label(s_previousTag);
    }

    namespace
    {
        // incoming/ for the main thread: a download that is at its last step
        // ends first (it looks at Cancelled() all the time).
        std::unique_lock<std::mutex> TakeIncoming()
        {
            std::unique_lock lock(s_incoming, std::try_to_lock);
            if (!lock)
            {
                download::Close();
                lock.lock();
            }
            return lock;
        }
    }

    bool RestartToUpdate(std::string& message)
    {
        const auto incoming = TakeIncoming();
        const std::string tag = ReadyTag();
        swap::Plan forward, back;
        std::string error;
#ifdef __APPLE__
        if (!tag.empty())
            WriteText(Work() / "app", Here().program.string() + "\n");
#endif
        if (tag.empty() || !Plans(tag, false, forward, back, error) || !swap::Begin(Here().root, forward, back, error))
        {
            // What waited isn't whole any more.
            fprintf(stderr, "[update] %s can't be installed: %s\n", tag.c_str(), error.empty() ? "its files have changed" : error.c_str());
            std::error_code ec;
            if (!swap::Pending(Here().root))
            {
                platform::RemoveFile(Work() / "ready");
                fs::remove_all(Work() / "incoming", ec);
            }
            ReadState();
            message = "The downloaded update isn't whole any more. Nothing was changed. Please download it again.";
            return false;
        }
        fprintf(stderr, "[update] Restart Now: %s -> %s, %zu entries\n", forward.from.c_str(), forward.to.c_str(), forward.entries.size());
        s_asked = Asked::Update;
        return true;
    }

    bool RestartToGoBack(std::string& message)
    {
        const auto incoming = TakeIncoming();
        std::string error;
        if (PreviousLabel().empty() || !swap::BeginGoBack(Here().root, error))
        {
            fprintf(stderr, "[update] can't go back: %s\n", error.c_str());
            ReadState();
            message = "The version before can't be put back. Nothing was changed.";
            return false;
        }
        fprintf(stderr, "[update] Go Back pressed\n");
        s_asked = Asked::GoBack;
        return true;
    }

    void RestartIfAsked(int argc, char** argv)
    {
        if (s_frames > 0 && !s_second && !AnotherApps() && !Here().root.empty())
            swap::EndTrial(Here().root);  // it had its picture up, however shortly, and ended as it should
        if (s_asked == Asked::Nothing)
            return;
        const std::vector<std::string> args = Arguments(argc, argv);
#if defined(__APPLE__)
        if (SwapApps())
            PutAway();
        OpenApp(args);
#elif defined(_WIN32)
        if (!StartHelper(args))
        {
            std::string error;
            platform::StartProgram(Here().root / kProgram, args, Here().root, error);
        }
#else
        const fs::path launcher = Here().root / kProgram;
        fprintf(stderr, "[update] restarting through %s\n", launcher.string().c_str());
        report::FlushLog();
        std::vector<std::string> words = { launcher.string(), "--after-update" };
        words.insert(words.end(), args.begin(), args.end());
        std::vector<char*> raw;
        for (std::string& w : words)
            raw.push_back(w.data());
        raw.push_back(nullptr);
        // A new program keeps this one's cores, blocked and ignored signals,
        // and open files: none of that is meant for it. (Signals with a
        // handler go back to their default by themselves, at the exec. Not
        // here: the game's threads still run, and a write to a texture's
        // protected page needs the SIGSEGV handler up to the last moment.)
        hostcpu::RestoreForExec();
        for (int sig = 1; sig < NSIG; sig++)
            if (struct sigaction now{}; sigaction(sig, nullptr, &now) == 0 && !(now.sa_flags & SA_SIGINFO) && now.sa_handler == SIG_IGN)
                signal(sig, SIG_DFL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        if (const int terminal = report::detail::TerminalFd(); terminal >= 0 && terminal != 2)
            dup2(terminal, 2);
        constexpr unsigned kCloseOnExec = 4;  // CLOSE_RANGE_CLOEXEC
        if (syscall(SYS_close_range, 3u, ~0u, kCloseOnExec) != 0)
            for (int fd = 3; fd < 4096; fd++)
                fcntl(fd, F_SETFD, FD_CLOEXEC);
        execv(raw[0], raw.data());
        // (Still here: the next start, from Steam, swaps.)
#endif
    }

    bool AtStart(int& argc, char**& argv)
    {
        bool after = false;
        if (const int skip = AfterUpdateWords(argc, argv))
        {
            fprintf(stderr, "[runtime] started after an update%s%s\n", skip == 2 ? " from pid " : "", skip == 2 ? argv[2] : "");
            WaitForOldCopy(argc, argv);
            argv[skip] = argv[0];
            argv += skip;
            argc -= skip;
            after = true;
        }
        const Place& here = Here();
        std::error_code ec;
        if (here.root.empty() || !fs::is_directory(here.root / swap::kFolder, ec))
        {
            if (after)
                NoteAfterUpdate();
            return false;
        }
        ClaimWork();
        if (s_second)
        {
#if !defined(__linux__)
            // That copy is an update's helper, or a game that is about to
            // make way for one: the version that comes is started by it.
            if (swap::Pending(here.root) && !after)
            {
                fprintf(stderr, "[update] an update is being put in place, which starts the game itself: this start ends here\n");
                return true;
            }
#endif
            fprintf(stderr, "[update] another copy of the game is running from here: what an update left is that one's\n");
            return false;
        }
        const std::string tag = report::ReleaseTag();
        if (AnotherApps())
        {
            fprintf(stderr, "[update] the update files are another copy's of the app\n");
            ReadState();
            return false;
        }
        if (const std::string did = swap::Tidy(here.root, tag); !did.empty())
            fprintf(stderr, "[update] %s\n", did.c_str());
        std::string note, failedTag;
        std::string later;  // a swap that something held up half way: what follows
        bool leave = false, decidedHere = false;  // (this is the version a swap was to bring)
        auto plan = [&] {
            swap::Plan p;
            std::string error;
            return swap::Parse(ReadText(Work() / "swap", kMaxSums), p, error) ? p : swap::Plan{};
        };
        if (const swap::Plan decided = plan(); !decided.to.empty())
        {
            decidedHere = decided.to == tag;
#ifdef __linux__
            // The launcher has just tried, and its log says why it couldn't.
            constexpr bool kTried = true;
#else
            constexpr bool kTried = false;
#endif
            if (decided.to != tag && swap::CallOff(here.root, kTried))
            {
                fprintf(stderr, "[update] %s -> %s was decided and never began: called off\n", decided.from.c_str(), decided.to.c_str());
                if (kTried)
                    WriteFailed("the launcher couldn't put it in place");
                platform::RemoveFile(Work() / "told");  // (it waits for a restart again: said again)
            }
            else
            {
#if defined(__APPLE__)
                const swap::Finished done = PutAway();
#elif defined(__linux__)
                const swap::Finished done{ swap::Outcome::Failed, decided, "the launcher's log says why" };
#else
                const swap::Finished done = swap::Finish(here.root);
#endif
                fprintf(stderr, "[update] %s -> %s: %s\n", decided.from.c_str(), decided.to.c_str(),
                    done.outcome == swap::Outcome::Done ? "finished at this start" : ("not finished yet: " + done.detail).c_str());
                if (decided.to != tag)
                    later = std::format("{} takes over at the next start: one of its files was in use.", Label(decided.to));
                else if (done.outcome == swap::Outcome::Failed)
                    later = std::format("This is {} now. Some of its files were in use and follow at the next start.", Label(tag));
            }
        }
#if !defined(__linux__)
        // (On Linux the launcher counts, before the game starts.)
        if (!swap::Pending(here.root) && swap::CountTrial(here.root, failedTag))
        {
            fprintf(stderr, "[update] %s was started twice and never showed its picture: the version before comes back\n", failedTag.c_str());
            const std::vector<std::string> args = Arguments(argc, argv);
#ifdef __APPLE__
            leave = SwapApps();
            if (leave)
            {
                PutAway();
                OpenApp(args);  // (should it not start: the player's next start is that version)
            }
#else
            leave = StartHelper(args);
#endif
        }
#endif
        ReadState();
        if (leave)
            return true;
        if (const std::string back = swap::TakeRolledBack(here.root); !back.empty() && back != tag)
            note = std::format("{} failed to start twice, so this is {} again. Your saves and settings are as they were.", Label(back), Label(tag));
        else if (!later.empty())
            note = later;
        else if (const std::string why = FirstLine(ReadText(Work() / "failed", 1000)); !why.empty() && !decidedHere)
            note = "The update couldn't be put in place, and nothing was changed.";
        else if (after)
        {
            const std::string previous = PreviousLabel();
            note = previous.empty() ? std::format("This is {} again.", Label(tag))
                                    : std::format("Updated to {}. Settings > Advanced > Go Back returns to {}.", Label(tag), previous);
        }
        else if (const std::string ready = ReadyLabel(); !ready.empty() && FirstLine(ReadText(Work() / "told", 200)) != ready)
        {
            note = std::format("{} is downloaded: open Settings to restart into it.", ready);
            WriteText(Work() / "told", ready + "\n");  // once
        }
        platform::RemoveFile(Work() / "failed");
        if (after)
            NoteAfterUpdate();
        if (!note.empty())
            fprintf(stderr, "[update] note: %s\n", note.c_str());
        std::lock_guard lock(s_mutex);
        s_note = note;
        return false;
    }

    std::string TakeNote()
    {
        std::lock_guard lock(s_mutex);
        return std::exchange(s_note, {});
    }

    void NoteFrame()
    {
        if (s_framesShown || s_second)
            return;
        static const auto first = std::chrono::steady_clock::now();
        if (++s_frames < 120 || std::chrono::steady_clock::now() - first < std::chrono::seconds(5))
            return;
        s_framesShown = true;
        if (!Here().root.empty() && !AnotherApps())
            swap::EndTrial(Here().root);
    }

#ifdef _WIN32
    int FinishUpdate(int argc, char** argv)
    {
        // This exe is <folder>\.update\incoming\SpeedBreaker.exe.
        const fs::path incoming = install::RunningProgram().parent_path(), root = incoming.parent_path().parent_path();
        if (argc < 3 || incoming.filename() != "incoming" || incoming.parent_path().filename() != swap::kFolder)
            return 2;
        platform::WaitForProcess(std::strtoul(argv[2], nullptr, 10), 60);
        // A file something else has open for a moment (an antivirus on the
        // new exe, a folder that is being synchronised): again, for a while.
        // .update is the helper's meanwhile (until it ends): a start beside
        // it sees that and leaves (AtStart), a second helper waits.
        swap::Finished done;
        intptr_t lock = -1;
        bool busy = false;
        for (int i = 0; i < 60; i++)
        {
            if (lock < 0)
                lock = platform::LockFolder(root / swap::kFolder, busy);
            if (lock < 0 && busy)
                done = { swap::Outcome::Failed, {}, "another copy of the game is running from here" };
            else
                done = swap::Finish(root);
            if (done.outcome != swap::Outcome::Failed)
                break;
            Sleep(500);
        }
        if (done.outcome == swap::Outcome::Failed && !(lock < 0 && busy))
        {
            swap::CallOff(root, true);  // (false when the exe is the new one already: its start finishes the rest)
            WriteText(root / swap::kFolder / "failed", done.detail + "\n");
        }
        std::vector<std::string> args = { "--after-update", std::to_string(_getpid()) };
        for (int i = 3; i < argc; i++)
            args.emplace_back(argv[i]);
        std::string error;
        return platform::StartProgram(root / kProgram, args, root, error) ? 0 : 1;
    }
#endif

#else  // a phone or a tablet: a notice and a link only
    bool Supported() { return false; }
    const std::string& Blocked() { static const std::string none; return none; }
    download::Task UpdateTask(const Result&) { return {}; }
    std::string ReadyTag() { return {}; }
    std::string ReadyLabel() { return {}; }
    std::string PreviousLabel() { return {}; }
    bool RestartToUpdate(std::string&) { return false; }
    bool RestartToGoBack(std::string&) { return false; }
    void RestartIfAsked(int, char**) {}
    void WaitForOldCopy(int, char**) {}
    bool AtStart(int&, char**&) { return false; }
    std::string TakeNote() { return {}; }
    void NoteFrame() {}
#endif
}
