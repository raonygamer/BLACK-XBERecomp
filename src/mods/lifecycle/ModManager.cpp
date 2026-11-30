#include "mods/services/ServiceRegistry.hpp"
#include "mods/symbols/FunctionAliases.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <fstream>
#include <set>
#include <mutex>
#include <algorithm>
#define BLACK_MOD_HOST
#include "mods/compat/LegacyAPI.hpp"
#include "mods/hooks/HookRegistry.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include "mods/lifecycle/ActivationPolicy.hpp"
#include "mods/lifecycle/ModPreferences.hpp"
#include "mods/manifest/DependencyOrder.hpp"
#include "mods/manifest/ModIndex.hpp"
#include "mods/memory/GuestHeap.hpp"
#include "mods/memory/GuestCall.hpp"
#include "app/app.h"
#include "core/log.h"
#include "cpu/x86_context.h"
#include "kernel/memory.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>

extern const char kImageSha1[];
namespace mods {
namespace {
namespace fs = std::filesystem;
struct Patch {
    uint32_t Address;
    std::vector<uint8_t> Before, After;
};
struct Module {
    HMODULE Library{};
    blackout::EventFunction Event{};
    blackout::UnloadFunction Unload{};
    std::vector<std::shared_ptr<Module>> Dependencies;
    ~Module() { if (Library) FreeLibrary(Library); }
};
struct Mod {
    Manifest Info;
    fs::path Directory;
    std::u8string UTF8;
    std::atomic<bool> Loaded{}, Enabled{};
    bool Failed{}, Retiring{};
    std::string Status = "Disabled";
    blackout::ModAPI API{};
    std::shared_ptr<Module> Code;
    std::map<blackout::Handle, void*> Hooks;
    std::map<blackout::Handle, Patch> Patches;
};
std::map<std::string, Mod> s_Mods;
std::map<std::string, BlackSymbol, std::less<>> s_Names;
std::map<uint32_t, void*> s_Functions;
std::vector<BlackSymbol> s_Symbols;
std::vector<blackout::Symbol> s_PublicSymbols;
BlackModApi s_LegacyAPI{};
LoadPlan s_Plan;
ModIndex s_Index;
ActivationPolicy s_Activation;
ModPreferences s_Preferences;
thread_local Mod* s_Caller{};
blackout::Handle s_NextHandle = 1;
std::recursive_mutex s_Lifecycle;
ServiceRegistry s_Services;
FunctionAliases s_FunctionAliases;
blackout::EventInfo s_Context{blackout::Event::Frame, false, true, -1, nullptr};
bool s_Ready{}, s_Shutdown{}, s_Dirty = true;
struct CallerScope {
    Mod* Previous;
    explicit CallerScope(Mod& mod) : Previous(std::exchange(s_Caller, &mod)) {}
    ~CallerScope() { s_Caller = Previous; }
};
const BlackSymbol* FindSymbol(const char* name) {
    if (!name) return nullptr;
    auto it = s_Names.find(name);
    return it == s_Names.end() ? nullptr : &it->second;
}

const char* LoadedVersion(const char* uuid) {
    if (!uuid) return nullptr;
    std::string id(uuid);
    for (auto& c : id) if (c >= 'A' && c <= 'F') c += 'a' - 'A';
    auto it = s_Mods.find(s_Index.resolve(id));
    if (it == s_Mods.end() || !it->second.Loaded) return nullptr;
    return it->second.Info.VersionText.c_str();
}

void AddSymbol(const std::string& name, uint32_t va) {
    auto [it, inserted] = s_Names.try_emplace(name);
    if (inserted) it->second = {it->first.c_str(), va, s_Functions.contains(va)};
}

void BuildSymbols() {
    auto dll = GetModuleHandleW(L"Black.dll");
    auto mapping = reinterpret_cast<const X86FuncMapping*>(GetProcAddress(dll, "X86FuncMappings"));
    if (!mapping) throw std::runtime_error("missing loaded game function table");
    for (; mapping->host; ++mapping) {
        char name[16];
        std::snprintf(name, sizeof(name), "sub_%08X", mapping->guest);
        // Calls into a built-in host override can bypass its DLL import stub.
        auto override_fn = GetProcAddress(GetModuleHandleW(nullptr), name);
        s_Functions.emplace(mapping->guest, override_fn ? reinterpret_cast<void*>(override_fn)
                                                     : reinterpret_cast<void*>(mapping->host));
        AddSymbol(name, mapping->guest);
    }
    static constexpr struct { const char* name; uint32_t va; } aliases[] = {
#include "mod_symbols.inc"
    };
    for (auto& alias : aliases) AddSymbol(alias.name, alias.va);
    for (auto& [name, symbol] : s_Names) s_Symbols.push_back(symbol);
}

BlackGuestFn ResolveFunction(uint32_t va) {
    auto it = s_Functions.find(va);
    return it == s_Functions.end() ? nullptr : reinterpret_cast<BlackGuestFn>(it->second);
}

bool Accessible(uint32_t address, size_t size) {
    if (!size || size > (1ull << 32) - address) return false;
    uint64_t end = address + uint64_t(size);
    for (uint64_t page = address & ~uint32_t(4095); page < end; page += 4096)
        if (!mem::IsCommitted(static_cast<uint32_t>(page))) return false;
    return true;
}

int ReadGuest(uint32_t address, void* out, size_t size) {
    if (!out || !size || size > (1ull << 32) - address) return 0;
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), mem::Base() + address, out, size, &copied) && copied == size;
}

bool Authorized(void* owner) { return s_Caller && s_Caller == owner && !s_Caller->Retiring; }

const blackout::Symbol* FindPublicSymbol(const char* name) {
    if (!name) return nullptr;
    auto it = std::lower_bound(s_PublicSymbols.begin(), s_PublicSymbols.end(), name,
        [](const auto& symbol, const char* key) { return std::strcmp(symbol.Name, key) < 0; });
    if (it != s_PublicSymbols.end() && std::strcmp(it->Name, name) == 0) return &*it;
    return s_FunctionAliases.find(name);
}

blackout::Handle RegisterSymbol(void* owner, const char* name, const char* mangledName, uint32_t address) {
    if (!Authorized(owner) || !s_Functions.contains(address) || FindSymbol(name) || FindSymbol(mangledName)) return 0;
    auto handle = s_NextHandle++;
    return s_FunctionAliases.add(owner, handle, name, address, mangledName) ? handle : 0;
}

blackout::Handle RegisterFunctionAlias(void* owner, const char* alias, const char* targetName) {
    auto target = FindPublicSymbol(targetName);
    return target && target->IsFunction ? RegisterSymbol(owner, alias, nullptr, target->GuestAddress) : 0;
}

blackout::Handle RegisterHook(void* owner, uint32_t address, blackout::GuestFunction replacement, blackout::GuestFunction* original) {
    if (!Authorized(owner) || !replacement || !original) return 0;
    auto target = s_Functions.find(address);
    if (target == s_Functions.end()) return 0;
    const auto handle = s_NextHandle++;
    s_Caller->Hooks.emplace(handle, target->second);
    if (InstallHook(target->second, replacement, original, s_Caller->Code, &s_Caller->Loaded)) return handle;
    s_Caller->Hooks.erase(handle);
    return 0;
}

blackout::Handle PatchGuest(void* owner, uint32_t address, const void* expected, const void* bytes, size_t size) {
    if (!Authorized(owner) || !bytes || !Accessible(address, size)) return 0;
    for (auto& [id, mod] : s_Mods)
        for (auto& [handle, patch] : mod.Patches)
            if (address < patch.Address + patch.After.size() && patch.Address < address + size) return 0;
    auto dest = mem::Base() + address;
    auto first = static_cast<const uint8_t*>(bytes);
    if (expected && std::memcmp(dest, expected, size)) return 0;
    auto handle = s_NextHandle++;
    s_Caller->Patches.emplace(handle, Patch{address, {dest, dest + size}, {first, first + size}});
    std::memmove(dest, bytes, size);
    return handle;
}

bool Unregister(void* owner, blackout::Handle handle) {
    if (!s_Caller || owner != s_Caller) return false;
    auto& mod = *s_Caller;
    if (auto node = mod.Hooks.extract(handle)) {
        RemoveHook(node.mapped());
        return true;
    }
    if (auto node = mod.Patches.extract(handle)) {
        auto& patch = node.mapped();
        auto dest = mem::Base() + patch.Address;
        if (Accessible(patch.Address, patch.After.size()) && !std::memcmp(dest, patch.After.data(), patch.After.size()))
            std::memcpy(dest, patch.Before.data(), patch.Before.size());
        return true;
    }
    return s_FunctionAliases.remove(owner, handle);
}

bool PublishService(void* owner, const char* name, const void* value) {
    if (!Authorized(owner) || !name || !*name || !value) return false;
    return s_Services.publish(owner, s_Caller->Loaded, name, {s_Caller->Code, value});
}

void Send(Mod& mod, blackout::Event event, const char* id = nullptr) {
    if (!mod.Code || !mod.Code->Event) return;
    CallerScope scope(mod);
    auto info = s_Context;
    info.Type = event;
    info.ModID = id;
    try { mod.Code->Event(&info); }
    catch (...) { LOGE("Mods: event threw in %s", mod.Info.Name.c_str()); mod.Failed = true; s_Dirty = true; }
}

void Broadcast(blackout::Event event, const char* id = nullptr) {
    for (const auto& key : s_Plan.order) {
        auto& mod = s_Mods.at(key);
        if (mod.Loaded) Send(mod, event, id);
    }
}

void Retire(Mod& mod) {
    mod.Retiring = true;
    bool wasLoaded = mod.Loaded.exchange(false);
    if (wasLoaded) Send(mod, blackout::Event::BeforeDisable);
    s_Services.removeOwner(&mod);
    s_FunctionAliases.removeOwner(&mod);
    CallerScope scope(mod);
    while (!mod.Hooks.empty()) Unregister(&mod, mod.Hooks.begin()->first);
    mod.Status = "Unloading";
    if (wasLoaded) Broadcast(blackout::Event::ModDisabled, mod.Info.UUID.c_str());
}

// Active hook invocations, rendering services and dependents retain the module.
// Finalize on a later game Tick once every external lease has returned.
bool Finish(Mod& mod) {
    if (!mod.Retiring || mod.Code.use_count() != 1) return false;
    CallerScope scope(mod);
    if (mod.Code->Unload) {
        try { mod.Code->Unload(); } catch (...) { LOGE("Mods: unload threw in %s", mod.Info.Name.c_str()); }
    }
    while (!mod.Patches.empty()) Unregister(&mod, mod.Patches.begin()->first);
    mod.Code.reset();
    mod.Retiring = false;
    if (!mod.Failed) mod.Status = "Disabled";
    return true;
}

void Initialize(Mod& mod) {
    auto file = mod.Directory / L"mod.dll";
    mod.Code = std::make_shared<Module>();
    mod.Code->Library = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    bool ok = false;
    if (auto dll = mod.Code->Library) {
        CallerScope scope(mod);
        try {
            auto dir = reinterpret_cast<const char*>(mod.UTF8.c_str());
            if (mod.Info.APIVersion == 1) {
                auto init = reinterpret_cast<decltype(&BlackModInit)>(GetProcAddress(dll, "BlackModInit"));
                ok = init && init(&s_LegacyAPI, dir);
            } else {
                auto init = reinterpret_cast<blackout::LoadFunction>(GetProcAddress(dll, "BlackoutLoad"));
                mod.Code->Event = reinterpret_cast<blackout::EventFunction>(GetProcAddress(dll, "BlackoutEvent"));
                mod.Code->Unload = reinterpret_cast<blackout::UnloadFunction>(GetProcAddress(dll, "BlackoutUnload"));
                ok = init && init(&mod.API, dir);
            }
        } catch (...) { LOGE("Mods: initialization threw in %s", mod.Info.Name.c_str()); }
    }
    if (!ok) {
        mod.Failed = true;
        Retire(mod);
        mod.Status = "Load failed";
        LOGE("Mods: %s failed initialization (%ls)", mod.Info.UUID.c_str(), file.c_str());
        return;
    }
    for (const auto& dep : mod.Info.Dependencies)
        if (!dep.Optional) mod.Code->Dependencies.push_back(s_Mods.at(dep.Reference).Code);
    mod.Loaded = true;
    mod.Status = "Enabled";
    Send(mod, blackout::Event::Enabled);
    Broadcast(blackout::Event::ModEnabled, mod.Info.UUID.c_str());
}

std::string DisableBlocker(const std::string& id) {
    for (const auto& uuid : s_Plan.order) {
        const auto& consumer = s_Mods.at(uuid);
        if (!consumer.Enabled && !consumer.Code) continue;
        for (const auto& dependency : consumer.Info.Dependencies)
            if (!dependency.Optional && dependency.Reference == id) return consumer.Info.Name;
    }
    if (s_Services.hasClient(&s_Mods.at(id))) return "a running mod";
    return {};
}

void Reconcile() {
    std::set<std::string> wanted;
    for (const auto& id : s_Plan.order) {
        auto& mod = s_Mods.at(id);
        if (!s_Activation.effective(id, mod.Enabled) || mod.Failed || s_Shutdown) continue;
        if ((mod.Info.Activation == "gameplay" && !s_Context.Gameplay) ||
            (mod.Info.Activation == "frontend" && s_Context.Gameplay)) {
            if (!mod.Code) mod.Status = "Waiting for " + mod.Info.Activation;
            continue;
        }
        auto missing = std::ranges::find_if(mod.Info.Dependencies, [&](const auto& d) { return !d.Optional && !wanted.contains(d.Reference); });
        if (missing != mod.Info.Dependencies.end()) {
            if (!mod.Code) mod.Status = "Requires " + s_Mods.at(missing->Reference).Info.Name;
            continue;
        }
        wanted.insert(id);
    }
    for (auto i = s_Plan.order.rbegin(); i != s_Plan.order.rend(); ++i) {
        auto& mod = s_Mods.at(*i);
        if (mod.Loaded && !wanted.contains(*i)) Retire(mod);
        if (Finish(mod) || mod.Retiring) s_Dirty = true;
    }
    for (const auto& id : s_Plan.order) {
        auto& mod = s_Mods.at(id);
        if (!wanted.contains(id) || mod.Code) continue;
        if (std::ranges::any_of(mod.Info.Dependencies, [&](const auto& d) { return !d.Optional && !s_Mods.at(d.Reference).Loaded; })) {
            mod.Status = "Waiting for dependency";
            continue;
        }
        Initialize(mod);
        s_Dirty = true;
    }
}
}

std::shared_ptr<const void> Service(const char* name) {
    return s_Services.acquire(name);
}

void Load() {
    std::lock_guard lock(s_Lifecycle);
    if (s_Ready) return;
    try {
        const auto root = app::ExeDir() / "mods";
        fs::create_directories(root);
        std::set<std::string> enabled;
        s_Preferences.load(root);
        std::map<std::string, const Manifest*> available;
        for (auto& entry : fs::directory_iterator(root)) {
            if (!entry.is_directory() || !fs::exists(entry.path() / "mod.json")) continue;
            try {
                auto info = ReadManifest(entry.path() / "mod.json");
                s_Index.add(info);
                auto [it, added] = s_Mods.try_emplace(info.UUID);
                auto& mod = it->second;
                if (!added) {
                    mod.Status = "Duplicate UUID"; mod.Failed = true; available.erase(info.UUID);
                    continue;
                }
                mod.Info = std::move(info);
                mod.Directory = entry.path();
                mod.UTF8 = mod.Directory.u8string();
                s_Preferences.rememberLegacy(it->first);
                mod.Enabled = s_Preferences.requested(it->first, mod.Info.DefaultEnabled);
                if (mod.Enabled) enabled.insert(it->first);
                available.emplace(it->first, &mod.Info);
            } catch (const std::exception& e) { LOGE("Mods: %ls: %s",entry.path().c_str(), e.what()); }
        }
        for (auto& [uuid, mod] : s_Mods) {
            try {
                if (s_Index.ambiguous(mod.Info.ID)) throw std::runtime_error("Duplicate mod ID");
                s_Index.resolveDependencies(mod.Info);
            } catch (const std::exception& error) {
                mod.Status = error.what();
                available.erase(uuid);
            }
        }
        BuildSymbols();
        s_Plan = Plan(available);
        for (auto it = s_Plan.order.rbegin(); it != s_Plan.order.rend(); ++it) {
            if (!enabled.contains(*it)) continue;
            for (const auto& dep : s_Mods.at(*it).Info.Dependencies) {
                if (dep.Optional || !s_Preferences.requested(dep.Reference, true)) continue;
                enabled.insert(dep.Reference);
                s_Mods.at(dep.Reference).Enabled = true;
            }
        }
        s_Activation.initialize(s_Plan, available, enabled);
        if (std::filesystem::exists(root / "enabled.txt") && !std::filesystem::exists(root / "preferences.txt"))
            s_Preferences.save({}, false);
        for (auto& [id, reason] : s_Plan.errors) s_Mods.at(id).Status = reason;
        s_LegacyAPI = {1, sizeof(s_LegacyAPI), kImageSha1, s_Symbols.data(), s_Symbols.size(), FindSymbol, LoadedVersion,
            ResolveFunction, ReadGuest,
            [](uint32_t a,const void* e,const void* b,size_t n)->int { return PatchGuest(s_Caller,a,e,b,n)!=0; },
            [](uint32_t a,BlackGuestFn f,BlackGuestFn* o)->int { return RegisterHook(s_Caller,a,f,o)!=0; }};
        for (const auto& symbol : s_Symbols)
            s_PublicSymbols.push_back({symbol.name, symbol.guest_address, symbol.is_function});
        for (auto& [id, mod] : s_Mods) {
            mod.API = {blackout::APIVersion, sizeof(mod.API), kImageSha1, s_PublicSymbols.data(), s_PublicSymbols.size(),
                FindPublicSymbol, ResolveFunction, ReadGuest, LoadedVersion, mem::Base(), &mod, RegisterHook, PatchGuest, Unregister, PublishService,
                [](void* owner, bool enabled) { if (Authorized(owner)) SetEnabled(s_Caller->Info.UUID, enabled); },
                [](const char* name) { return s_Services.acquireForMod(name, s_Caller); },
                [](blackout::ServiceLease lease) { s_Services.release(lease); },
                [](const char* message) { if (message) LOGR("Mods: %s", message); }, AllocateGuest, FreeGuest, ReallocateGuest,
                [](uint32_t address, const uint32_t* words, size_t count, blackout::GuestCallResult* result) {
                    return InvokeGuest(ResolveFunction(address), words, count, result);
                }, RegisterFunctionAlias, RegisterSymbol};
        }
        s_Ready = true;
        Reconcile();
    } catch (const std::exception& e) { LOGE("Mods: %s", e.what()); }
}

bool SetEnabled(const std::string& id, bool enabled) {
    std::lock_guard lock(s_Lifecycle);
    auto it = s_Mods.find(id);
    if (it == s_Mods.end() || !std::ranges::count(s_Plan.order, id)) return false;
    auto changes = enabled ? s_Activation.requiredFor(id) : std::set<std::string>{id};
    if (!enabled && !DisableBlocker(id).empty()) return false;
    const bool suspend = !enabled && it->second.Enabled && !s_Activation.effective(id, false);
    if (suspend && !s_Services.suspendClients(&it->second)) return false;
    if (!s_Preferences.save(changes, enabled)) {
        if (suspend) s_Services.resumeClients(&it->second);
        return false;
    }
    for (const auto& key : changes) {
        auto& mod = s_Mods.at(key);
        if (enabled) s_Services.resumeClients(&mod);
        mod.Enabled = enabled;
        mod.Failed = false;
        if (!enabled && !mod.Code) mod.Status = "Disabled";
    }
    s_Dirty = true;
    return true;
}
std::vector<ModInfo> List() {
    std::lock_guard lock(s_Lifecycle);
    std::vector<ModInfo> result;
    for (auto& [id, mod] : s_Mods) {
        auto& m = mod.Info;
        ModInfo row{id, m.Name, m.VersionText, m.Author, m.Description, mod.Status, m.Activation, mod.Enabled, m.ID, {}};
        row.RequiresRestart = m.RequiresRestart;
        if (mod.Enabled) row.DisableBlocker = DisableBlocker(id);
        row.PendingRestart = s_Activation.effective(id, mod.Enabled) != mod.Enabled;
        if (row.PendingRestart)
            row.Status = mod.Enabled ? "Restart to enable" : "Restart to disable";
        for (auto& dep : m.Dependencies) {
            auto it = s_Mods.find(dep.Reference);
            row.Dependencies.push_back((it == s_Mods.end() ? dep.Reference : it->second.Info.Name) + " " + dep.Expression +
                                       (dep.Optional ? " (optional)" : ""));
        }
        result.push_back(std::move(row));
    }
    std::ranges::sort(result, {}, &ModInfo::Name);
    return result;
}

void Tick(bool gameplay, bool focused, int level) {
    std::lock_guard lock(s_Lifecycle);
    if (!s_Ready || s_Shutdown) return;
    const auto old = s_Context;
    if (old.Level != level && old.Level >= 0) Broadcast(blackout::Event::LevelLeft);
    if (old.Gameplay && !gameplay) Broadcast(blackout::Event::GameplayLeft);
    s_Context = {blackout::Event::Frame, gameplay, focused, level, nullptr};
    if (std::exchange(s_Dirty, false) || gameplay != old.Gameplay) Reconcile();
    if (gameplay && !old.Gameplay) Broadcast(blackout::Event::GameplayEntered);
    if (level >= 0 && old.Level != level) Broadcast(blackout::Event::LevelEntered);
    if (focused != old.Focused) Broadcast(focused ? blackout::Event::FocusGained : blackout::Event::FocusLost);
    Broadcast(blackout::Event::Frame);
}
void Shutdown() {
    std::unique_lock lock(s_Lifecycle);
    if (!s_Ready || std::exchange(s_Shutdown, true)) return;
    Broadcast(blackout::Event::Shutdown);
    Reconcile();
    lock.unlock();
    StopGuestHeap();
}
}
