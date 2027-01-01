// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#include "swap.h"

#include <download/unpack.h>
#include <install/sha256.h>
#include <platform/file_io.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <set>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace update::swap
{
    namespace
    {
        constexpr std::string_view kHeader = "speedbreaker-swap 1";
        constexpr size_t kMaxText = 64 << 10;

        // The player's own things can stand at the top of the folder:
        // portable mode's data and caches, a game installed there.
        constexpr std::array<std::string_view, 6> kPlayers = { "data", "cache", "game", "save", "saves", "portable.txt" };

        char Lower(char c)
        {
            return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        }

        // A tag in a plan: plain characters, a sane length.
        bool TagText(std::string_view tag)
        {
            return !tag.empty() && tag.size() <= 64 && std::ranges::all_of(tag, [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_';
            });
        }

        bool ReadText(const fs::path& path, std::string& out)
        {
            out.clear();
            std::FILE* f = platform::OpenStdioFile(path, "rb");
            if (!f)
                return false;
            char buffer[4096];
            size_t n;
            while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0 && out.size() <= kMaxText)
                out.append(buffer, n);
            const bool ok = !std::ferror(f) && out.size() <= kMaxText;
            std::fclose(f);
            return ok;
        }

        // Whole or not at all: written beside it, flushed, renamed over it.
        bool WriteText(const fs::path& path, std::string_view text, std::string& error)
        {
            fs::path part = path;
            part += ".part";
            std::FILE* f = platform::OpenStdioFile(part, "wb");
            bool ok = f && std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
#ifdef _WIN32
            ok = ok && _commit(_fileno(f)) == 0;
#else
            ok = ok && fsync(fileno(f)) == 0;
#endif
            int code = ok ? 0 : errno;
            if (f && std::fclose(f) != 0 && ok)
            {
                ok = false;
                code = errno;
            }
            if (ok)
            {
                code = platform::AtomicReplace(part, path);
                ok = code == 0;
            }
            if (!ok)
            {
                error = std::format("{}: {}", path.filename().string(), std::strerror(code));
                platform::RemoveFile(part);
                return false;
            }
            platform::SyncDirectory(path.parent_path());
            return true;
        }

        // There at all (a broken link counts).
        bool There(const fs::path& path)
        {
            std::error_code ec;
            return fs::exists(fs::symlink_status(path, ec));
        }

        std::string TopName(std::string_view path)
        {
            return std::string(path.substr(0, path.find('/')));
        }

        // The top of a version's folder: name -> is a folder.
        bool Tops(const std::vector<Sum>& sums, std::map<std::string, bool>& out, std::string& error)
        {
            out.clear();
            out["SHA256SUMS"] = false;  // the list doesn't list itself
            for (const Sum& sum : sums)
            {
                const std::string top = TopName(sum.path);
                const bool folder = top.size() != sum.path.size();
                if (!EntryName(top))
                {
                    error = "the list names " + top + ", which an update never touches";
                    return false;
                }
                auto [it, added] = out.try_emplace(top, folder);
                if (!added && it->second != folder)
                {
                    error = top + " is both a file and a folder in the list";
                    return false;
                }
            }
            return true;
        }
    }

    bool EntryName(std::string_view name)
    {
        if (!download::PlainFileName(name))
            return false;
        // Windows' and a Mac's file names don't tell case apart.
        return std::ranges::none_of(kPlayers, [&](std::string_view own) {
            return own.size() == name.size() && std::ranges::equal(own, name, {}, {}, Lower);
        });
    }

    std::string Format(const Plan& plan)
    {
        std::string text = std::format("{}\nfrom {}\nto {}\n{}\n", kHeader, plan.from, plan.to, plan.keep ? "keep" : "drop");
        for (const Entry& e : plan.entries)
            text += std::format("{} {}\n", e.kind == Entry::Kind::Folder ? "dir" : e.kind == Entry::Kind::File ? "file" : "gone", e.name);
        return text + "end\n";
    }

    bool Parse(std::string_view text, Plan& out, std::string& error)
    {
        out = {};
        std::vector<std::string_view> lines;
        while (!text.empty())
        {
            const size_t end = text.find('\n');
            if (end == std::string_view::npos)
            {
                error = "the plan is cut short";
                return false;
            }
            lines.push_back(text.substr(0, end));
            text.remove_prefix(end + 1);
        }
        if (lines.size() < 6 || lines[0] != kHeader)
        {
            error = "not a plan this version knows";
            return false;
        }
        if (lines.back() != "end")
        {
            error = "the plan is cut short";
            return false;
        }
        if (!lines[1].starts_with("from ") || !TagText(lines[1].substr(5)) || !lines[2].starts_with("to ") || !TagText(lines[2].substr(3)) ||
            (lines[3] != "keep" && lines[3] != "drop"))
        {
            error = "the plan's first lines aren't right";
            return false;
        }
        out.from = lines[1].substr(5);
        out.to = lines[2].substr(3);
        out.keep = lines[3] == "keep";
        std::set<std::string, std::less<>> seen;
        for (size_t i = 4; i + 1 < lines.size(); i++)
        {
            const size_t space = lines[i].find(' ');
            const std::string_view word = lines[i].substr(0, space);
            const std::string_view name = space == std::string_view::npos ? std::string_view() : lines[i].substr(space + 1);
            Entry e;
            if (word == "dir")
                e.kind = Entry::Kind::Folder;
            else if (word == "file")
                e.kind = Entry::Kind::File;
            else if (word == "gone")
                e.kind = Entry::Kind::Gone;
            else
            {
                error = std::format("line {} of the plan isn't known", i + 1);
                return false;
            }
            if (!EntryName(name) || !seen.emplace(name).second)
            {
                error = std::format("line {} of the plan names something an update never touches, or the same thing twice", i + 1);
                return false;
            }
            e.name = name;
            out.entries.push_back(std::move(e));
        }
        return true;
    }

    bool ParseSums(std::string_view text, std::vector<Sum>& out, std::string& error)
    {
        out.clear();
        std::set<std::string> seen;
        size_t line = 0;
        while (!text.empty())
        {
            line++;
            const size_t end = text.find('\n');
            std::string_view row = text.substr(0, end);
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
            if (row.ends_with('\r'))
                row.remove_suffix(1);
            install::Sha256Digest digest;
            bool ok = row.size() > 66 && install::FromHex(row.substr(0, 64), digest) && (row.substr(64, 2) == "  " || row.substr(64, 2) == " *");
            std::string_view path = ok ? row.substr(66) : std::string_view();
            // Plain names all the way down (so no "..", no absolute path),
            // and '+' in them: lib/cxx/libstdc++.so.6.
            for (std::string_view rest = path; ok;)
            {
                const size_t slash = rest.find('/');
                std::string part(rest.substr(0, slash));
                std::replace(part.begin(), part.end(), '+', '_');
                ok = download::PlainFileName(part);
                if (slash == std::string_view::npos)
                    break;
                rest.remove_prefix(slash + 1);
            }
            if (!ok || !seen.emplace(path).second)
            {
                error = std::format("line {} of SHA256SUMS isn't a checksum and a new plain file name", line);
                return false;
            }
            out.push_back({ install::ToHex(digest), std::string(path) });
        }
        if (out.empty())
            error = "SHA256SUMS is empty";
        return !out.empty();
    }

    bool MakePlans(const std::string& from, const std::string& to, const std::vector<Sum>& oldSums,
        const std::vector<Sum>& newSums, std::string_view program, bool programFirst, Plan& forward, Plan& back, std::string& error)
    {
        std::map<std::string, bool> was, will;
        if (!TagText(from) || !TagText(to))
        {
            error = "a version without a tag";
            return false;
        }
        if (!Tops(oldSums, was, error) || !Tops(newSums, will, error))
            return false;
        for (const auto* tops : { &was, &will })
            if (auto it = tops->find(std::string(program)); it == tops->end() || it->second)
            {
                error = std::format("no {} in the list", program);
                return false;
            }
        auto plan = [&](const std::map<std::string, bool>& out, const std::map<std::string, bool>& in) {
            std::vector<Entry> entries;
            for (bool folders : { true, false })
                for (const auto& [name, folder] : in)
                    if (folder == folders && name != program)
                        entries.push_back({ folder ? Entry::Kind::Folder : Entry::Kind::File, name });
            for (const auto& [name, folder] : out)
                if (!in.contains(name))
                    entries.push_back({ Entry::Kind::Gone, name });
            entries.insert(programFirst ? entries.begin() : entries.end(), Entry{ Entry::Kind::File, std::string(program) });
            return entries;
        };
        // A file where the other version has a folder of that name: neither
        // kind of step fits, and no release has done it.
        for (const auto& [name, folder] : will)
            if (auto it = was.find(name); it != was.end() && it->second != folder)
            {
                error = name + " is a file in one version and a folder in the other";
                return false;
            }
        // The same for a name of which only the case has changed: on Windows
        // and on most Macs the two are one file.
        for (const auto& [name, folder] : will)
            for (const auto& [old, oldFolder] : was)
                if (name != old && std::ranges::equal(name, old, {}, Lower, Lower))
                {
                    error = name + " and " + old + " differ in their case only";
                    return false;
                }
        forward = { from, to, true, plan(was, will) };
        back = { to, from, false, plan(will, was) };
        return true;
    }

    std::string InTheWay(const fs::path& root, const Plan& forward, const std::vector<Sum>& oldSums)
    {
        for (const Entry& e : forward.entries)
            if (e.kind != Entry::Kind::Gone && e.name != "SHA256SUMS" &&
                std::ranges::none_of(oldSums, [&](const Sum& sum) { return TopName(sum.path) == e.name; }) && There(root / e.name))
                return e.name;
        return {};
    }

    std::string CheckTree(const fs::path& folder, const std::vector<Sum>& sums)
    {
        std::map<std::string, const Sum*> want;
        for (const Sum& sum : sums)
            want[sum.path] = &sum;
        std::error_code ec;
        std::vector<char> buffer(1 << 20);
        fs::recursive_directory_iterator it(folder, ec), end;
        if (ec)
            return "can't read the unpacked files: " + ec.message();
        for (; it != end; it.increment(ec))
        {
            if (ec)
                return "can't read the unpacked files: " + ec.message();
            const std::string path = it->path().lexically_relative(folder).generic_string();
            const fs::file_status status = it->symlink_status(ec);
            if (ec)
                return path + ": " + ec.message();
            if (fs::is_directory(status))
                continue;
            if (!fs::is_regular_file(status))
                return path + " is neither a file nor a folder";
            if (path == "SHA256SUMS")
                continue;
            auto sum = want.find(path);
            if (sum == want.end())
                return path + " isn't in SHA256SUMS";
            std::FILE* f = platform::OpenStdioFile(it->path(), "rb");
            if (!f)
                return path + ": " + std::strerror(errno);
            install::Sha256 hash;
            size_t n;
            while ((n = std::fread(buffer.data(), 1, buffer.size(), f)) > 0)
                hash.Update(buffer.data(), n);
            const bool readAll = !std::ferror(f);
            std::fclose(f);
            if (!readAll)
                return path + " can't be read";
            if (install::ToHex(hash.Finish()) != sum->second->sha256)
                return path + " doesn't have its checksum";
            want.erase(sum);
        }
        return want.empty() ? std::string() : want.begin()->first + " is missing";
    }

    bool Begin(const fs::path& root, const Plan& forward, const Plan& back, std::string& error)
    {
        const fs::path work = root / kFolder;
        for (const Entry& e : forward.entries)
            if (e.kind != Entry::Kind::Gone && !There(work / "incoming" / e.name))
            {
                error = e.name + " isn't among the unpacked files";
                return false;
            }
        std::error_code ec;
        fs::remove_all(work / "outgoing", ec);  // of a swap that was called off
        if (ec)
        {
            error = "outgoing: " + ec.message();
            return false;
        }
        return WriteText(work / "back.new", Format(back), error) && WriteText(work / "swap", Format(forward), error);
    }

    bool BeginGoBack(const fs::path& root, std::string& error)
    {
        const fs::path work = root / kFolder;
        std::string text;
        Plan plan;
        // (previous/ may have become incoming/ already, in a start that was
        // cut off right there; `back` is still here then.)
        const bool kept = There(work / "previous"), halfway = !kept && There(work / "incoming") && !There(work / "ready");
        if ((!kept && !halfway) || !ReadText(work / "back", text))
        {
            error = "no earlier version is kept";
            return false;
        }
        if (!Parse(text, plan, error))
            return false;
        std::error_code ec;
        if (kept)
        {
            // A download that waits goes: it can be made again.
            fs::remove(work / "ready", ec);
            fs::remove_all(work / "incoming", ec);
            if (!ec)
                fs::rename(work / "previous", work / "incoming", ec);
        }
        if (!ec)
            fs::remove_all(work / "outgoing", ec);
        if (!ec)
            fs::remove(work / "back.new", ec);
        if (int code = ec ? 0 : platform::AtomicReplace(work / "back", work / "swap"); ec || code)
        {
            error = ec ? ec.message() : std::strerror(code);
            return false;
        }
        platform::SyncDirectory(work);
        return true;
    }

    Finished Finish(const fs::path& root, const std::function<bool()>& cut)
    {
        const fs::path work = root / kFolder, in = work / "incoming", out = work / "outgoing";
        Finished result;
        std::string text;
        if (!There(work / "swap"))
            return result;
        result.outcome = Outcome::Failed;
        if (!ReadText(work / "swap", text))
        {
            result.detail = "the plan can't be read";
            return result;
        }
        if (!Parse(text, result.plan, result.detail))
            return result;

        std::error_code ec;
        auto failed = [&](const std::string& what) {
            result.detail = std::format("{}: {}", what, ec ? ec.message() : "in the way");
            return result;
        };
        // True after a change on disk: stop here (a test's power cut).
        auto stop = [&] {
            if (!cut || !cut())
                return false;
            result.detail = "cut off";
            return true;
        };
        if (!There(out))
        {
            fs::create_directory(out, ec);
            if (ec)
                return failed("outgoing");
            if (stop())
                return result;
        }
        for (const Entry& e : result.plan.entries)
        {
            const fs::path now = root / e.name, next = in / e.name, old = out / e.name;
            if (e.kind == Entry::Kind::Gone)
            {
                if (!There(now))
                    continue;
                if (There(old))
                    return failed(e.name);
                fs::rename(now, old, ec);
                if (ec)
                    return failed(e.name);
                if (stop())
                    return result;
                continue;
            }
            if (!There(next))
                continue;  // it is in place already
            if (e.kind == Entry::Kind::Folder)
            {
                if (There(now))
                {
                    if (There(old))
                        return failed(e.name);
                    fs::rename(now, old, ec);
                    if (ec)
                        return failed(e.name);
                    if (stop())
                        return result;
                }
                fs::rename(next, now, ec);
                if (ec)
                {
                    // The game must still start: the old one goes back.
                    std::error_code undo;
                    if (There(old) && !There(now))
                        fs::rename(old, now, undo);
                    return failed(e.name);
                }
            }
            else
            {
                // The old one gets a second name among the outgoing files,
                // then the new one takes its place in one step: the file a
                // player (or Steam) starts is never missing.
                if (There(now) && !There(old))
                {
                    fs::create_hard_link(now, old, ec);
                    if (ec)
                    {
                        // No hard links on this drive (FAT, exFAT).
                        fs::path part = old;
                        part += ".part";
                        fs::copy_file(now, part, fs::copy_options::overwrite_existing, ec);
                        if (!ec)
                            fs::rename(part, old, ec);
                        if (ec)
                            return failed(e.name);
                    }
                    if (stop())
                        return result;
                }
                if (int code = platform::AtomicReplace(next, now))
                {
                    ec = std::error_code(code, std::generic_category());
                    return failed(e.name);
                }
            }
            if (stop())
                return result;
        }
        platform::SyncDirectory(root);

        // Everything is in place. The version that left is kept, or goes.
        if (result.plan.keep)
        {
            // (Empty: a start before this one got past this step.)
            if (!fs::is_empty(out, ec) && !ec)
            {
                fs::remove_all(work / "previous", ec);
                if (ec)
                    return failed("previous");
                if (stop())
                    return result;
                fs::rename(out, work / "previous", ec);
                if (ec)
                    return failed("previous");
                if (stop())
                    return result;
            }
            if (There(work / "back.new"))
            {
                if (int code = platform::AtomicReplace(work / "back.new", work / "back"))
                {
                    ec = std::error_code(code, std::generic_category());
                    return failed("back");
                }
                if (stop())
                    return result;
            }
            if (!WriteText(work / "trial", "0\n", result.detail))
                return result;
            if (stop())
                return result;
        }
        else
            platform::RemoveFile(work / "trial");
        fs::remove_all(out, ec);
        if (ec)
            return failed("outgoing");
        if (stop())
            return result;
        fs::remove_all(in, ec);
        if (ec)
            return failed("incoming");
        if (stop())
            return result;
        platform::RemoveFile(work / "ready");
        if (stop())
            return result;
        // Last: from here on there is nothing left to finish.
        if (platform::RemoveFile(work / "swap") != 0)
        {
            ec = std::error_code(errno, std::generic_category());
            return failed("swap");
        }
        platform::SyncDirectory(work);
        result.outcome = Outcome::Done;
        result.detail.clear();
        return result;
    }

    bool Pending(const fs::path& root)
    {
        return There(root / kFolder / "swap");
    }

    bool CallOff(const fs::path& root, bool tried)
    {
        const fs::path work = root / kFolder;
        std::string text, error;
        Plan plan;
        if (!ReadText(work / "swap", text) || !Parse(text, plan, error))
            return false;
        // Every new file still waits: nothing has changed places.
        for (const Entry& e : plan.entries)
            if (e.kind == Entry::Kind::Gone ? There(work / "outgoing" / e.name) : !There(work / "incoming" / e.name))
                return false;
        // A folder that moved out and didn't get its successor.
        for (const Entry& e : plan.entries)
            if (e.kind == Entry::Kind::Folder && There(work / "outgoing" / e.name))
                return false;
        std::error_code ec;
        fs::remove_all(work / "outgoing", ec);
        if (!plan.keep)
        {
            // Going back: the version before is the kept one again (in
            // BeginGoBack's order backwards; it knows the state between the two).
            if (platform::AtomicReplace(work / "swap", work / "back") != 0)
                return false;
            fs::rename(work / "incoming", work / "previous", ec);
            if (tried && There(work / "trial"))
                WriteText(work / "trial", "1\n", error);
            return true;
        }
        if (platform::RemoveFile(work / "swap") != 0)
            return false;
        platform::RemoveFile(work / "back.new");
        return true;
    }

    std::string Tidy(const fs::path& root, const std::string& running)
    {
        const fs::path work = root / kFolder;
        std::string text, error;
        Plan plan;
        std::error_code ec;
        if (running.empty())
            return {};
        if (Pending(root))
        {
            if (!ReadText(work / "swap", text) || !Parse(text, plan, error) || running == plan.from || running == plan.to)
                return {};
            // The plan last: cut off before that, the next start does this again.
            for (const char* name : { "ready", "trial", "back.new" })
                platform::RemoveFile(work / name);
            for (const char* name : { "incoming", "outgoing" })
                fs::remove_all(work / name, ec);
            platform::RemoveFile(work / "swap");
            return std::format("{} -> {} was under way, but this is {}, put here by hand: dropped", plan.from, plan.to, running);
        }
        const bool known = ReadText(work / "back", text) && Parse(text, plan, error);
        if (There(work / "trial") && (!known || plan.from != running))
        {
            platform::RemoveFile(work / "trial");
            return std::format("{} was on trial, but this is {}, put here by hand", known ? plan.from : "another version", running);
        }
        if (known && plan.from == running && !There(work / "previous") && There(work / "incoming") && !There(work / "ready"))
        {
            fs::rename(work / "incoming", work / "previous", ec);
            return ec ? "the version before can't be put back among the kept ones: " + ec.message() : plan.to + " is the kept version again: going back to it was cut off";
        }
        return {};
    }

    std::string PreviousTag(const fs::path& root, const std::string& running)
    {
        const fs::path work = root / kFolder;
        std::string text, error;
        Plan plan;
        if (running.empty() || Pending(root) || !There(work / "previous") || !ReadText(work / "back", text) || !Parse(text, plan, error) || plan.from != running)
            return {};
        return plan.to;
    }

    bool CountTrial(const fs::path& root, std::string& failed)
    {
        const fs::path work = root / kFolder;
        std::string text, error;
        if (!ReadText(work / "trial", text))
            return false;
        const int starts = !text.empty() && text[0] >= '0' && text[0] <= '9' ? text[0] - '0' : 0;
        Plan plan;
        if (starts >= 2 && ReadText(work / "back", text) && Parse(text, plan, error) &&
            WriteText(work / "rolledback", plan.from + "\n", error) && BeginGoBack(root, error))
        {
            // (`trial` stays until Finish is through.)
            failed = plan.from;
            return true;
        }
        WriteText(work / "trial", std::format("{}\n", std::min(starts + 1, 9)), error);
        return false;
    }

    void EndTrial(const fs::path& root)
    {
        platform::RemoveFile(root / kFolder / "trial");
    }

    std::string TakeRolledBack(const fs::path& root)
    {
        std::string text;
        const fs::path note = root / kFolder / "rolledback";
        if (!ReadText(note, text))
            return {};
        platform::RemoveFile(note);
        if (const size_t end = text.find_first_of("\r\n"); end != std::string::npos)
            text.resize(end);
        return TagText(text) ? text : std::string();
    }
}
