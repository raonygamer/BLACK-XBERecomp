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
        const auto candidates = runtimeCandidates(root);
        if (candidates.empty())
        {
            LOGR("No Blackout runtime found. Starting the original game.");
            return;
        }
        for (const auto& directory : candidates)
        {
            const auto file = directory / L"mod.dll";
            Library library{ LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) };
            const auto query = library.Handle ? reinterpret_cast<blackout::QueryRuntime>(GetProcAddress(library.Handle, "BlackoutQueryRuntime")) : nullptr;
            const auto runtime = query ? query(blackout::RuntimeABIVersion) : nullptr;
            if (!runtime || runtime->Version != blackout::RuntimeABIVersion || runtime->Size < sizeof(*runtime) || !runtime->Start || !runtime->Tick || !runtime->Shutdown)
            {
                LOGE("Skipping incompatible runtime at %ls", file.c_str());
                continue;
            }
            // Once startup runs, its hooks and service leases can outlive a game frame.
            library.Handle = nullptr;
            const auto ownText = directory.u8string();
            if (!runtime->Start(&hostCapabilities(), reinterpret_cast<const char*>(rootText.c_str()), reinterpret_cast<const char*>(ownText.c_str())))
                throw std::runtime_error("The selected Blackout runtime could not initialize.");
            s_Runtime.store(runtime);
            LOGR("Blackout runtime: %ls", file.c_str());
            return;
        }
        throw std::runtime_error("No compatible Blackout runtime was found in mods or mods/bundled.");
    }
    void tick(bool gameplay, bool focused, int level)
    {
        if (auto runtime = s_Runtime.load())
            runtime->Tick(gameplay, focused, level);
    }
    void shutdown()
    {
        if (auto runtime = s_Runtime.exchange(nullptr))
        {
            runtime->Shutdown();
            stopGuestHeap();
        }
    }
}
