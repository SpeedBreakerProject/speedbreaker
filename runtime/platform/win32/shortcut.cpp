// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See platform/shortcut.h.
#include <platform/shortcut.h>
#include <platform/os.h>

#include <objbase.h>
#include <objidl.h>
#include <shlguid.h>
#include <shobjidl.h>

#include <cstdint>
#include <exception>
#include <format>
#include <functional>
#include <thread>
#include <vector>

namespace platform
{
    namespace
    {
        std::string Failed(const char* call, HRESULT hr)
        {
            return std::format("{} failed (HRESULT 0x{:08X})", call, uint32_t(hr));
        }

        // A COM interface pointer, released when it goes.
        template <class T>
        struct Com
        {
            T* p = nullptr;
            Com() = default;
            Com(const Com&) = delete;
            Com& operator=(const Com&) = delete;
            ~Com()
            {
                if (p)
                    p->Release();
            }
            T* operator->() const { return p; }
            void** Out() { return reinterpret_cast<void**>(&p); }
        };

        // Runs `work` on a new thread in a COM apartment of its own (single-
        // threaded, as the shell's objects want), and waits for it. "" or
        // what failed.
        std::string InApartment(const std::function<std::string()>& work)
        {
            std::string error;
            try
            {
                std::thread([&] {
                    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                    if (FAILED(hr))
                    {
                        error = Failed("CoInitializeEx", hr);
                        return;
                    }
                    error = work();
                    CoUninitialize();
                }).join();
            }
            catch (const std::exception& e)
            {
                error = std::format("no thread for the shell's objects: {}", e.what());
            }
            return error;
        }

        // A string the shell fills in (MAX_PATH is its usual limit; room for more).
        std::filesystem::path Filled(const std::vector<wchar_t>& buffer)
        {
            return std::filesystem::path(std::wstring(buffer.data()));
        }
    }

    std::filesystem::path ProgramFile()
    {
        std::vector<wchar_t> buffer(MAX_PATH);
        for (;;)
        {
            DWORD n = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
            if (n == 0)
                return {};
            if (n < buffer.size())
                return std::filesystem::path(std::wstring(buffer.data(), n));
            if (buffer.size() >= 32768)
                return {};
            buffer.resize(buffer.size() * 2);  // cut off: a longer path
        }
    }

    std::string WriteShortcut(const std::filesystem::path& link, const Shortcut& shortcut)
    {
        return InApartment([&]() -> std::string {
            Com<IShellLinkW> shell;
            HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, shell.Out());
            if (FAILED(hr))
                return Failed("CoCreateInstance(ShellLink)", hr);
            if (FAILED(hr = shell->SetPath(shortcut.target.c_str())))
                return Failed("IShellLinkW::SetPath", hr);
            if (FAILED(hr = shell->SetWorkingDirectory(shortcut.workingDir.c_str())))
                return Failed("IShellLinkW::SetWorkingDirectory", hr);
            if (!shortcut.icon.empty() && FAILED(hr = shell->SetIconLocation(shortcut.icon.c_str(), 0)))
                return Failed("IShellLinkW::SetIconLocation", hr);
            Com<IPersistFile> file;
            if (FAILED(hr = shell->QueryInterface(IID_IPersistFile, file.Out())))
                return Failed("QueryInterface(IPersistFile)", hr);
            // Replaces a file of that name (a read-only one fails: access denied).
            if (FAILED(hr = file->Save(link.c_str(), TRUE)))
                return Failed("IPersistFile::Save", hr);
            return {};
        });
    }

    std::optional<Shortcut> ReadShortcut(const std::filesystem::path& link)
    {
        Shortcut out;
        std::string error = InApartment([&]() -> std::string {
            Com<IShellLinkW> shell;
            HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, shell.Out());
            if (FAILED(hr))
                return Failed("CoCreateInstance(ShellLink)", hr);
            Com<IPersistFile> file;
            if (FAILED(hr = shell->QueryInterface(IID_IPersistFile, file.Out())))
                return Failed("QueryInterface(IPersistFile)", hr);
            if (FAILED(hr = file->Load(link.c_str(), STGM_READ)))
                return Failed("IPersistFile::Load", hr);
            std::vector<wchar_t> buffer(32768, L'\0');
            if (FAILED(hr = shell->GetPath(buffer.data(), int(buffer.size()), nullptr, SLGP_RAWPATH)))
                return Failed("IShellLinkW::GetPath", hr);
            out.target = Filled(buffer);
            buffer.assign(buffer.size(), L'\0');
            if (FAILED(hr = shell->GetWorkingDirectory(buffer.data(), int(buffer.size()))))
                return Failed("IShellLinkW::GetWorkingDirectory", hr);
            out.workingDir = Filled(buffer);
            buffer.assign(buffer.size(), L'\0');
            int index = 0;
            if (FAILED(hr = shell->GetIconLocation(buffer.data(), int(buffer.size()), &index)))
                return Failed("IShellLinkW::GetIconLocation", hr);
            out.icon = Filled(buffer);
            return {};
        });
        if (!error.empty())
            return std::nullopt;
        return out;
    }
}
