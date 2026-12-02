#include "RuntimeCandidates.hpp"
#include "app/app.h"
#include "core/log.h"
#include "mods/lifecycle/ModManager.hpp"
#include "mods/memory/GuestHeap.hpp"
#include "mods/services/RuntimeHost.hpp"
#include <atomic>
#include <stdexcept>
#include <windows.h>

namespace mods
{
    namespace
    {
        std::atomic<const blackout::Runtime*> s_Runtime{};

        struct Library
        {
            HMODULE Handle;

            ~Library()
            {
                if (Handle)
                    FreeLibrary(Handle);
            }
        };
    }

    void load()
    {
        const auto root = app::ExeDir() / "mods";
        const auto rootText = root.u8string();
        for (const auto& directory : runtimeCandidates(root))
        {
            const auto file = directory / L"mod.dll";
            Library library{ LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) };
            const auto query = library.Handle ? reinterpret_cast<blackout::QueryRuntime>(GetProcAddress(library.Handle, "BlackoutQueryRuntime")) : nullptr;
            const auto runtime = query ? query(blackout::RuntimeABIVersion) : nullptr;
            if (!runtime || !runtime->compatible(blackout::RuntimeABIVersion))
            {
                LOGE("Skipping incompatible runtime at %ls", file.c_str());
                continue;
            }
            const auto ownText = directory.u8string();
            const auto path = reinterpret_cast<const char*>(ownText.c_str());
            if (!runtime->acceptsPackage(path, [](const char* reason)
            {
                LOGE("Runtime package validation: %s", reason);
            }))
            {
                LOGE("Skipping invalid runtime package at %ls", file.c_str());
                continue;
            }
            // Once startup runs, its hooks and service leases can outlive a game frame.
            library.Handle = nullptr;
            if (!runtime->start(hostCapabilities(), reinterpret_cast<const char*>(rootText.c_str()), path))
                throw std::runtime_error("The selected Blackout runtime could not initialize.");
            s_Runtime.store(runtime);
            LOGR("Blackout runtime: %ls", file.c_str());
            return;
        }
        LOGR("No compatible runtime provider found. Continuing without a runtime.");
        MessageBoxW(
            static_cast<HWND>(app::Window()),
            L"No runtime provider was found. The game may lack essential desktop integration, compatibility fixes, input support, "
            L"and other functionality normally provided by a runtime. Gameplay may be difficult or impossible.\n\n"
            L"Restore the bundled runtime or install a compatible runtime provider for the intended gameplay experience.",
            L"No runtime provider found", MB_OK | MB_ICONWARNING
        );
    }

    bool windowMessage(void* hwnd, std::uint32_t message, std::uintptr_t wp, std::intptr_t lp, std::intptr_t* result)
    {
        const auto runtime = s_Runtime.load();
        return runtime && runtime->windowMessage(hwnd, message, wp, lp, result);
    }

    void shutdown()
    {
        if (auto runtime = s_Runtime.exchange(nullptr))
        {
            runtime->shutdown();
            stopGuestHeap();
        }
    }
}
