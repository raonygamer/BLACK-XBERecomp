#include "mods/services/RuntimeHost.hpp"
#include "app/GameImage.hpp"
#include "app/Restart.hpp"
#include "common/Controller.hpp"
#include "common/Aspect.hpp"
#include <blackout/RasterLayers.hpp>
#include "common/MouseKeyboard.hpp"
#include "common/input/PortReader.hpp"
#include "kernel/memory.h"
#include "mods/lifecycle/ModManager.hpp"
#include "mods/memory/GuestCall.hpp"
#include "mods/memory/GuestHeap.hpp"
#include "mods/menu/PreferenceStore.hpp"
#include "mods/services/GameDisc.hpp"
#include "mods/services/ServiceRegistry.hpp"

#include "d3d/GuestResources.hpp"
#include "d3d/MaterialPrograms.hpp"
#include "d3d/RenderMarkers.hpp"
#include <bit>
#include <blackout/ContiguousMemory.hpp>
#include <blackout/GuestGraphicsMemory.hpp>
#include <blackout/MenuSurface.hpp>
#include <blackout/SceneSnapshot.hpp>
#include <blackout/ServiceDirectory.hpp>
#include <blackout/WindowPointer.hpp>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <algorithm>
#include <fstream>
#include <mutex>
#include <set>
#include <windows.h>
#define BLACK_MOD_HOST
#include "app/Presentation.hpp"
#include "app/app.h"
#include "core/log.h"
#include "cpu/x86_context.h"
#include <blackout/PointerInput.hpp>
#include <cstdio>

namespace dispatch
{
    uint32_t HostThunk(X86Func* function);
}

namespace mods
{
    namespace
    {
        ServiceRegistry s_Services;

        bool accessible(uint32_t address, size_t size)
        {
            if (!size || size > (1ull << 32) - address)
                return false;
            uint64_t end = address + uint64_t(size);
            for (uint64_t page = address & ~uint32_t(4095); page < end; page += 4096)
                if (!mem::IsCommitted(static_cast<uint32_t>(page)))
                    return false;
            return true;
        }

        int readGuest(uint32_t address, void* out, size_t size)
        {
            if (!out || !size || size > (1ull << 32) - address)
                return 0;
            SIZE_T copied = 0;
            return ReadProcessMemory(GetCurrentProcess(), mem::Base() + address, out, size, &copied) && copied == size;
        }

        void visitSymbols(void* context, blackout::RuntimeGuest::SymbolVisitor visit)
        {
            const auto game = GetModuleHandleW(L"Black.dll");
            const auto executable = GetModuleHandleW(nullptr);
            const auto mappings = reinterpret_cast<const X86FuncMapping*>(GetProcAddress(game, "X86FuncMappings"));
            if (!mappings)
                throw std::runtime_error("Missing game function table");
            for (auto item = mappings; item->host; ++item)
            {
                char name[16];
                std::snprintf(name, sizeof(name), "sub_%08X", item->guest);
                auto override = GetProcAddress(executable, name);
                visit(context, name, item->guest, override ? reinterpret_cast<blackout::GuestFunction>(override) : reinterpret_cast<blackout::GuestFunction>(item->host));
            }

            static constexpr struct
            {
                const char* Name;
                uint32_t Address;
            } s_Aliases[] = {

#include "mod_symbols.inc"
            };
            for (const auto& alias : s_Aliases) visit(context, alias.Name, alias.Address, nullptr);
        }

        void publishHostServices()
        {
            static constexpr blackout::ServiceDirectory s_Directory{ serviceRevision, [](const char* prefix, void* context, blackout::ServiceDirectory::Visitor visit)
            {
                if (prefix && visit)
                    for (const auto& name : s_Services.names(prefix))
                        visit(context, name.c_str());
            } };
            s_Services.publishHost(blackout::ServiceDirectoryService, &s_Directory);
            s_Services.publishHost(blackout::GameImageService, &app::selectedImage());
            s_Services.publishHost(blackout::PresentationService, &app::presentation());
            s_Services.publishHost(blackout::PresentationTimingService, &app::presentationTiming());
            s_Services.publishHost(blackout::GuestMaterialService, &d3d::MaterialPrograms::service());
            s_Services.publishHost(blackout::GuestMaterialParametersService, &d3d::MaterialPrograms::parametersService());
            static constexpr blackout::GuestGraphicsMemory s_SystemMemory{ [](std::uint32_t size, std::uint32_t alignment) -> std::uint32_t
            {
                if (!size || size > mem::kSystemSize || alignment > mem::kSystemSize || !std::has_single_bit(alignment))
                    return 0;
                return mem::AllocSystem(size, alignment);
            }, mem::FreeSystem, mem::PhysicalFromVirtual, mem::VirtualFromPhysical, d3d::retireSystemResource };
            s_Services.publishHost(blackout::GuestGraphicsMemoryService, &s_SystemMemory);
            static constexpr blackout::ContiguousMemory s_Memory{ mem::AllocContiguous, mem::FreeContiguous };
            s_Services.publishHost(blackout::ContiguousMemoryService, &s_Memory);
            s_Services.publishHost(blackout::DiscReaderService, &GameDisc::reader());
            s_Services.publishHost(blackout::DiscFilesService, &GameDisc::service());
            static constexpr blackout::RasterLayers s_Layers{ []() -> blackout::RasterDimensions
            {
                return { game::aspect(), app::RenderScale(1) };
            }, d3d::setForeground, d3d::setOverlay };
            s_Services.publishHost(blackout::RasterLayersService, &s_Layers);
            static constexpr blackout::RasterViews s_Views{ d3d::exchangeView };
            s_Services.publishHost(blackout::RasterViewsService, &s_Views);
            static constexpr blackout::SceneSnapshot s_Snapshot{ d3d::pauseScene };
            s_Services.publishHost(blackout::SceneSnapshotService, &s_Snapshot);
            static constexpr blackout::WindowPointer s_WindowPointer{ input::setMenu, input::cursor, input::takeWheel };
            s_Services.publishHost(blackout::WindowPointerService, &s_WindowPointer);
            static constexpr blackout::PointerInput s_Pointer{ input::readPointer, input::keyboardActive };
            s_Services.publishHost(blackout::PointerInputService, &s_Pointer);
            s_Services.publishHost(blackout::RelativePointerService, &input::relativePointer());
            s_Services.publishHost(blackout::KeyboardHardwareService, &input::hardware());
            s_Services.publishHost(blackout::TextInputService, &input::textInput());
            s_Services.publishHost(blackout::PreferenceStringTableService, &settings::PreferenceStore::stringTable());
            s_Services.publishHost(blackout::PreferenceStringsService, &settings::PreferenceStore::strings());
            s_Services.publishHost(blackout::InputPollingService, &controller::PortReader::service());
            static constexpr blackout::ActiveGamepad s_ActivePad{ controller::activeDevice };
            s_Services.publishHost(blackout::ActiveGamepadService, &s_ActivePad);
            s_Services.publishHost(blackout::GamepadHardwareService, &controller::hardware());
            s_Services.publishHost(blackout::GamepadOutputService, &controller::output());
            static constexpr blackout::PreferenceFile s_Preferences{ app::Save };
            s_Services.publishHost(blackout::PreferenceFileService, &s_Preferences);
            s_Services.publishHost(blackout::PreferenceTablesService, &settings::PreferenceStore::tables());
            s_Services.publishHost(blackout::PreferencesService, &settings::PreferenceStore::service());
        }
    }

    std::vector<std::shared_ptr<const void>> services(std::string_view prefix)
    {
        return s_Services.matching(prefix);
    }

    std::uint64_t serviceRevision()
    {
        return s_Services.revision();
    }

    std::shared_ptr<const void> service(const char* name)
    {
        return s_Services.acquire(name);
    }

    const blackout::RuntimeHost& hostCapabilities()
    {
        static const blackout::RuntimeHost s_Host = []
        {
            publishHostServices();
            return blackout::RuntimeHost{
                blackout::RuntimeABIVersion, sizeof(blackout::RuntimeHost), { app::selectedImage().GuestSHA1, mem::Base(), visitSymbols, accessible, readGuest, allocateGuest, freeGuest, reallocateGuest, invokeGuest }, { [](void* owner, bool (*active)(const void*), const char* name, const void* value, void* token, void (*release)(void*))
            {
                std::shared_ptr<void> lifetime(token, release);
                return s_Services.publish(owner, active, name, { std::move(lifetime), value });
            }, [](const char* name, const void* owner)
            {
                return s_Services.acquireForMod(name, owner);
            }, [](blackout::ServiceLease lease)
            {
                s_Services.release(lease);
            }, [](void* owner)
            {
                s_Services.removeOwner(owner);
            }, [](const void* owner)
            {
                return s_Services.hasClient(owner);
            }, [](const void* owner)
            {
                return s_Services.suspendClients(owner);
            }, [](const void* owner)
            {
                s_Services.resumeClients(owner);
            }, []
            {
                s_Services.changed();
            } },
                [](const char* message)
            {
                if (message)
                    LOGR("Mods: %s", message);
            },
                app::Window,
                app::restartGame,
                dispatch::HostThunk
            };
        }();
        return s_Host;
    }
}
