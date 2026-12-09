// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See mods.h.
//
// Mod download job (README.md): what to fetch comes from the built-in pack
// list (pack_list.h), so nothing goes online before the Download button.
#include "mods.h"

#include <download/download.h>
#include <download/unpack.h>
#include <install/result.h>  // FormatSize
#include <report/report.h>
#include <ui/ui.h>
#include <update/release_names.h>  // SB_APP_NAME
#include <user/paths.h>

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <system_error>

namespace mods
{
    namespace
    {
        namespace fs = std::filesystem;

        // Removes download parts and hash sidecars in mods_update/ that no
        // pack on the list names anymore (older releases).
        void DropStrangers(const fs::path& folder)
        {
            std::error_code ec;
            std::vector<fs::path> strangers;
            for (const auto& entry : fs::directory_iterator(folder, ec))
            {
                if (!entry.is_regular_file(ec))
                    continue;
                std::string name = entry.path().filename().string();
                if (name.ends_with(".part"))
                    name.resize(name.size() - 5);
                else if (name.ends_with(".sha256"))
                    name.resize(name.size() - 7);
                else
                    continue;
                bool known = false;
                for (const packs::Pack& p : packs::All())
                    known |= name == p.file;
                if (!known)
                    strangers.push_back(entry.path());
            }
            for (const fs::path& path : strangers)
            {
                fprintf(stderr, "[mods] deleted %s (not on the pack list)\n",
                    path.string().c_str());
                std::filesystem::remove(path, ec);
            }
        }

        bool Resolve(const fs::path& data, const packs::Pack& pack,
            download::Target& target, download::Failure& f)
        {
            (void)f;
            DropStrangers(UpdateFolder(data));
            target.url = packs::DownloadUrl(pack, target.allowHttp);
            target.name = pack.file;
            target.sha256 = pack.sha256;  // ours, pinned: not the server's .sha256
            target.size = pack.size;      // ours: no HEAD
            target.version = std::format("v{}", pack.version);
            target.spaceFactor = 2;  // the zip plus an unpacked copy
            return true;
        }

        // Only the listed files of the zip get unpacked (a pack can be on the
        // list in part); the zip's SHA-256 was checked before this.
        void KeepListed(const packs::Pack& pack, download::ZipArchive& zip)
        {
            auto& c = zip.contents;
            const size_t before = c.files;
            std::erase_if(c.entries, [&](const download::ZipEntry& e) {
                return !e.directory && !packs::FindFile(pack, e.path);
            });
            c.files = c.unpackedSize = 0;
            for (const download::ZipEntry& e : c.entries)
                if (!e.directory)
                {
                    c.files++;
                    c.unpackedSize += e.size;
                }
            if (c.files != before)
                fprintf(stderr, "[mods] %s: %zu of %zu files unpacked (the rest isn't on the pack list)\n",
                    pack.key, size_t(c.files), before);
        }

        bool Finish(const fs::path& data, const packs::Pack& entry,
            const download::Context& ctx, const fs::path& file, std::string& log,
            download::Failure& f)
        {
            using download::Error;
            download::ZipArchive zip;
            const download::ZipCheck check = download::OpenZip(file, entry.key, zip);
            if (check.error != download::ZipError::None)
            {
                const bool rejected = check.error == download::ZipError::Rejected;
                f = { rejected ? Error::Rejected : Error::Damaged, check.detail };
                if (f.error == Error::Rejected)
                    f.message = "The download isn't a " SB_APP_NAME " mod.";
                return false;
            }
            KeepListed(entry, zip);
            const uint64_t size = zip.contents.unpackedSize, files = zip.contents.files;
            const std::optional<uint64_t> free = download::FreeSpace(UpdateFolder(data));
            if (free && *free < size)
            {
                f = download::NoSpace(size, *free, "unpacking");
                return false;
            }

            const fs::path target = UpdateFolder(data) / entry.key;
            ctx.Progress(0, files);
            const download::Extracted got = download::ExtractZip(zip, target,
                [&] { return ctx.Cancelled(); },
                [&](uint64_t done) { ctx.Progress(done, files); });
            switch (got.result)
            {
            case download::Extract::Ok: break;
            case download::Extract::Cancelled:
                f = { Error::Cancelled, got.detail };
                return false;
            case download::Extract::Damaged:
                f = { Error::Damaged, got.detail };
                return false;
            case download::Extract::CantWrite:
                f = download::CantWrite(got.detail, "unpacking");
                return false;
            }
            {
                const fs::path version = target / kVersionFile;
                std::ofstream out(version, std::ios::binary | std::ios::trunc);
                out << VersionFileText(std::format("{}-v{}", entry.key, entry.version));
                if (!out.flush())
                {
                    std::error_code ec;
                    fs::remove_all(target, ec);
                    f = download::CantWrite(version, "VERSION");
                    return false;
                }
            }
            const std::string unpacked =
                std::format("{} files, {}", files, install::FormatSize(size));

            // The set is complete. If were exiting there's no time to move it
            // in (copying across drives can be slow), next start does that.
            if (ctx.Exiting())
            {
                log = std::format("unpacked ({}); waits for the next start (exiting)",
                    unpacked);
                return true;
            }
            std::string error;
            const Placed placed = PlaceSet(data, entry.key, error);
            Refresh(data, entry.key);
            if (placed == Placed::Failed)
            {
                f = download::CantWrite(ModsFolder(data) / entry.key, error);
                return false;
            }
            const char* what =
                placed == Placed::Installed ? "installed" : "waits for the next start";
            log = std::format("{} ({})", what, unpacked);
            return true;
        }

        // The host of a URL ("github.com"), for "Couldn't reach ...".
        std::string HostOf(std::string_view url)
        {
            const size_t start = url.find("://");
            if (start == std::string_view::npos)
                return "the server";
            std::string_view rest = url.substr(start + 3);
            return std::string(rest.substr(0, rest.find_first_of("/:")));
        }

        download::Task MakeTask(const packs::Pack& pack)
        {
            const fs::path data = GetUserPath();
            const packs::Pack* entry = &pack;  // the list lives as long as the program
            download::Task task;
            task.label = pack.key;
            bool http = false;
            task.host = HostOf(packs::DownloadUrl(pack, http));
            task.local = true;
            task.folder = UpdateFolder(data);
            task.userAgent = std::format("SpeedBreaker/{}", report::Version());
            task.resolve = [data, entry](const download::Context&,
                               download::Target& target, download::Failure& f) {
                return Resolve(data, *entry, target, f);
            };
            task.finish = [data, entry](const download::Context& ctx,
                              const fs::path& file, std::string& log,
                              download::Failure& f) {
                return Finish(data, *entry, ctx, file, log, f);
            };
            return task;
        }
    }

    void OpenDownloadDialog(std::string_view key)
    {
        const Mod* mod = FindMod(key);
        const packs::Pack* pack = mod ? PackOf(*mod) : nullptr;
        if (!pack)
            return;
        const settings::Id id = mod->setting;
        const settings::Option& o = settings::Info(id);
        const State state = GetState(key);
        const bool update = state.status == Status::UpdateAvailable;
        const uint64_t have = std::max(state.installed, state.pending);
        const bool choice = o.type == settings::Type::Enum;

        ui::DownloadDialog d;
        d.title = std::format("{} {}", update ? "Update" : "Download", o.label);
        d.name = o.label;
        if (update && have)
            d.have = std::format("You have v{}.", have);
        d.credit = pack->credit;
        d.notice = pack->notice;
        d.start = [task = MakeTask(*pack)] { download::Start(task); };
        if (choice)
        {
            // A choice of packs: tell where to pick one.
            d.note = std::format(
                "Choose your pack in Mods > {}.\nRestart " SB_APP_NAME
                " to apply changes.",
                o.label);
        }
        else
        {
            d.question = [id, label = std::string(o.label)] {
                if (settings::GetStoredValue(id) != 0.0)
                    return std::string();
                return std::format("Turn on {}?", label);
            };
            d.yes = "Turn on";
            d.confirm = [id] {
                const settings::Option& o = settings::Info(id);
                const double from = settings::GetStoredValue(id);
                const settings::SetResult result = settings::Set(id, 1.0);
                const std::string to =
                    settings::FormatValue(id, settings::GetStoredValue(id));
                fprintf(stderr, "[settings] menu: %s.%s %s -> %s (download dialog%s)\n",
                    o.table, o.key, settings::FormatValue(id, from).c_str(), to.c_str(),
                    result == settings::SetResult::Overridden
                        ? "; the environment keeps this run's value" : "");
            };
            d.restart = [id] { return settings::RestartPending(id); };
        }
        fprintf(stderr, "[mods] %s: %s dialog\n", mod->key,
            update ? "update" : "download");
        ui::OpenDownloadDialog(std::move(d));
    }
}
