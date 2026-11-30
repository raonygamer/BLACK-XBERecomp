#include "mods/lifecycle/ModManager.hpp"
#include "mods/services/Providers.hpp"
#include "common/debug.h"
#include "common/menu.h"
#include "common/options.h"
#include "app/app.h"
#include "game/layout.h"
#include "core/log.h"
#include "kernel/memory.h"
#include "kernel/kernel.h"
#include "xdk/hle.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace debug {
using namespace kernel;
using namespace layout;
namespace {
thread_local bool tracking_spawn = false;
thread_local uint32_t spawn_allocated = 0;
bool Span(uint32_t p, uint32_t size) {
    if (!p || p > UINT32_MAX - size) return false;
    for (uint32_t at = p & ~0xfffu; at <= ((p + size - 1) & ~0xfffu); at += 4096)
        if (!mem::IsCommitted(at)) return false;
    return true;
}
uint32_t WorldCamera() {
    uint32_t display = R32(kDisplay), owner = R32(0x2D12B8), game = R32(kGame);
    if (!game || R32(game + kGameState) == game + kFrontEnd ||
        !Span(display, 0xD4F0) || !Span(owner, 0x16A5)) return 0;
    uint32_t camera = display + 0xD450;
    return R32(camera + 0x68) == owner + 0x740 && G<uint8_t>(owner + 0x16A4) ? camera : 0;
}
std::string GuestString(uint32_t address) {
    std::string text;
    for (unsigned i = 0; i < 256; ++i) {
        if (!Span(address, i + 1)) return {};
        char c = G<char>(address + i);
        if (!c) return text;
        text += c;
    }
    return {};
}
// The global weapon definitions contain all 17 usable weapons, but each stage
// registers only some pickup models. Keep debug-owned copies so a spawned
// weapon never points into another stage's streaming allocation.
void LoadWeaponModels(X86Context& ctx, uint32_t manager, uint32_t header) {
    static bool attempted = false;
    static std::map<uint64_t, uint32_t> models;
    if (!attempted) {
        uint32_t resources = R32(0x2D45D8);
        if (!Span(resources, 0xCBC)) return;
        // These four normal bundles cover every defined weapon, including P90,
        // MP5, M16, MAC10 and Remington. ReadGameFile also supports ISO installs.
        constexpr unsigned levels[] = {0, 3, 4, 6};
        for (unsigned level : levels) {
            std::vector<uint8_t> bytes;
            char path[96];
            std::snprintf(path, sizeof(path), "D:\\levels\\level_%02u\\stg_0001\\guns.bin", level);
            if (!ReadGameFile(path, bytes) || bytes.size() < 32 || bytes.size() > 4 * 1024 * 1024) {
                LOGR("debug weapons: cannot read %s", path);
                continue;
            }
            auto word = [&](size_t offset) { uint32_t value; std::memcpy(&value, bytes.data()+offset, 4); return value; };
            bool valid = true;
            for (unsigned field : {0u, 4u}) {
                uint32_t dictionary = word(field);
                if (dictionary > bytes.size()-16) { valid = false; break; }
                uint64_t table = uint64_t(dictionary) + word(dictionary+12);
                uint32_t count = word(dictionary+8);
                if (count > 4096 || table + uint64_t(count)*16 > bytes.size()) { valid = false; break; }
                for (uint32_t i=0; i<count; ++i)
                    if (uint64_t(dictionary)+word(size_t(table)+i*16+8) >= bytes.size()) valid = false;
            }
            if (!valid) { LOGR("debug weapons: invalid bundle %s", path); continue; }
            std::array<uint32_t, 11> textures, geometry;
            for (unsigned i=0; i<11; ++i) {
                textures[i] = R32(resources+0xC64+i*4);
                geometry[i] = R32(resources+0xC90+i*4);
            }
            if (std::find(textures.begin(), textures.end(), 0) == textures.end() ||
                std::find(geometry.begin(), geometry.end(), 0) == geometry.end()) {
                LOGR("debug weapons: no temporary resource dictionary slot");
                break;
            }
            uint32_t package = mem::AllocContiguous(uint32_t(bytes.size()), 0, UINT32_MAX, 128);
            if (!package) { LOGR("debug weapons: bundle allocation failed"); continue; }
            std::memcpy(HostPtr(package), bytes.data(), bytes.size());
            // Resolve these materials against their own textures, not a copy
            // owned by the current stage that disappears on a level change.
            for (unsigned i=0; i<11; ++i) {
                G<uint32_t>(resources+0xC64+i*4) = 0;
                G<uint32_t>(resources+0xC90+i*4) = 0;
            }
            X86Context saved = ctx;
            ctx.eax = package;
            // Native relocation also initializes each model's material bindings.
            CallGuest(ctx, 0xB5F20, {});
            ctx = saved;
            uint32_t dictionary = R32(package+4), table = R32(dictionary+12);
            for (unsigned i=0; i<R32(dictionary+8); ++i)
                models.try_emplace(G<uint64_t>(table+i*16), R32(table+i*16+8));
            // Do not occupy stage streaming slots or hand ownership to its
            // unload path. The model and its bound textures live in package.
            for (unsigned i=0; i<11; ++i) {
                G<uint32_t>(resources+0xC64+i*4) = textures[i];
                G<uint32_t>(resources+0xC90+i*4) = geometry[i];
            }
            LOGR("debug weapons: retained %s (%zu bytes)", path, bytes.size());
        }
        attempted = true;
    }
    uint32_t entries = R32(header+8), table = R32(manager+0x5800);
    unsigned count = G<uint8_t>(header);
    if (!Span(entries, count*24) || !Span(table, count*4)) return;
    for (unsigned i=0; i<count; ++i) {
        if (Span(R32(table+i*4), 16)) continue;
        auto found = models.find(G<uint64_t>(entries+i*24+8));
        if (found != models.end()) G<uint32_t>(table+i*4) = found->second;
    }
}
bool PickupAvailable(uint32_t manager, uint32_t header, int kind, unsigned variant) {
    constexpr unsigned table[] = {2, 1, 0, 3, 4};
    unsigned index = variant;
    for (unsigned i = 0; i < table[kind]; ++i) index += G<uint8_t>(header + i);
    uint32_t models = R32(manager + 0x5800);
    if (!Span(models, (index + 1) * 4) || !Span(R32(models + index * 4), 16)) return false;
    if (kind != 2) return true;
    uint32_t entries = R32(header + 8), inventory = R32(0x2D12D0);
    if (!Span(entries, (variant + 1) * 24) || !Span(inventory, 4)) return false;
    uint32_t weapons = R32(inventory);
    if (!Span(weapons, 8)) return false;
    unsigned count = G<uint8_t>(weapons + 1);
    uint32_t records = R32(weapons + 4);
    if (!count || count > 127 || !Span(records, count * 32)) return false;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t record = records + i * 32;
        if (R32(record) == R32(entries + variant * 24) &&
            R32(record + 4) == R32(entries + variant * 24 + 4) && Span(R32(record + 8), 0x65)) return true;
    }
    return false;
}
std::string PickupName(X86Context& ctx, uint32_t header, int kind, unsigned variant) {
    uint32_t resources = R32(0x2D45D8), key = 0;
    bool hash = false;
    if (kind == 3) {
        uint32_t entries = R32(header + 0x14);
        if (!Span(entries, (variant + 1) * 8)) return {};
        uint64_t id = G<uint64_t>(entries + variant * 8);
        // GlobData's objective models, identified by their bp1_* material names.
        switch (id) {
        case 0x5595594AA5229000ull: return "Blue documents";  // bp1_blue
        case 0x5595594A2AD8E600ull: return "Black documents"; // bp1_black
        case 0x55955BA5E7CC0000ull: return "Red documents";   // bp1_red
        case 0x55955B603B4E6600ull: return "Plans";           // bp1_plans
        case 0x5595596641019000ull: return "Briefcase";       // bp1_case
        default: return {};
        }
    }
    if (!Span(resources, 0xD14)) return {};
    // The same label tables used by the pickup HUD at 0x12B510.
    if (kind == 0 && variant < 2) key = R32(0x2AB724 + variant * 4);
    if (kind == 1 && variant < 10) key = R32(0x2AB6D4 + variant * 4);
    if (kind == 4 && variant < 18) key = R32(0x2AB740 + variant * 4);
    if (kind == 2) {
        uint32_t entries = R32(header + 8), inventory = R32(0x2D12D0);
        if (!Span(entries, (variant + 1) * 24) || !Span(inventory, 4)) return {};
        uint32_t weapons = R32(inventory);
        if (!Span(weapons, 8)) return {};
        unsigned weapon = G<uint8_t>(entries + variant * 24 + 16);
        uint32_t records = R32(weapons + 4);
        if (weapon >= G<uint8_t>(weapons + 1) || !Span(records, (weapon + 1) * 32)) return {};
        uint32_t definition = R32(records + weapon * 32 + 24);
        if (!Span(definition, 16)) return {};
        key = R32(definition + 12); hash = true;
    }
    if (!key || (!hash && GuestString(key).empty())) return {};
    X86Context saved = ctx;
    ctx.ecx = hash ? resources : key;
    uint32_t text = CallGuest(ctx, hash ? 0x1F3A80 : 0x1F3AC0, {hash ? key : resources});
    auto name = GuestString(text);
    ctx = saved;
    return name;
}
void RefreshPickupNames(X86Context& ctx, uint32_t header) {
    static uint32_t previous_header = 0;
    static auto last = std::chrono::steady_clock::time_point{};
    auto now = std::chrono::steady_clock::now();
    if (header == previous_header && now - last < std::chrono::seconds(1)) return;
    bool changed = header != previous_header;
    previous_header = header; last = now;
    PickupNames names;
    constexpr const char* fallback[] = {"Health pickup", "Ammunition", "Weapon", "Objective item", "Suppressor"};
    for (int kind = 0; kind < 5; ++kind)
        for (int i = 0; i < pickup_counts[kind]; ++i) {
            if (!PickupAvailable(R32(0x2D0D64), header, kind, i)) {
                names[kind].emplace_back();
                continue;
            }
            auto name = PickupName(ctx, header, kind, i);
            if (name.empty()) name = std::string(fallback[kind]) + " " + std::to_string(i + 1);
            if (changed) LOGR("debug pickup: category %d variant %d name %s", kind, i, name.c_str());
            names[kind].push_back(std::move(name));
        }
    PublishPickupNames(std::move(names));
}
void Spawn(X86Context& ctx, int request) {
    uint32_t manager = R32(0x2D0D64);
    if (!Span(manager, 0x5854)) { spawn_result = -1; return; }
    uint32_t header = R32(manager + 0x5844);
    if (!Span(header, 0x1C)) { spawn_result = -1; return; }
    LoadWeaponModels(ctx, manager, header);
    // The native switch orders its five tables as 2, 1, 0, 3, 4.
    constexpr int table[] = {2, 1, 0, 3, 4};
    for (int kind = 0; kind < 5; ++kind) pickup_counts[kind] = G<uint8_t>(header + table[kind]);
    RefreshPickupNames(ctx, header);
    if (request < 0) return;
    spawn_result = -1;
    int kind = request / 256, variant = request % 256;
    if (kind > 4 || variant >= pickup_counts[kind]) return;
    if (!PickupAvailable(manager, header, kind, variant)) return;
    uint32_t camera = WorldCamera();
    if (!camera) return;
    uint32_t rw = R32(camera + 0x58);
    if (!Span(rw, 8)) return;
    uint32_t frame = R32(rw + 4);
    if (!Span(frame, 0x90)) return;
    static uint32_t matrix = mem::AllocSystem(64, 16);
    if (!matrix) return;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) G<float>(matrix + r * 16 + c * 4) = r == c ? 1.0f : 0.0f;
    for (int i = 0; i < 3; ++i)
        G<float>(matrix + 48 + i * 4) = G<float>(frame + 0x40 + i * 4) + 3 * G<float>(frame + 0x30 + i * 4);
    const X86Context saved = ctx;
    ctx.eax = manager;
    tracking_spawn = true;
    spawn_allocated = 0;
    CallGuest(ctx, 0x1E1290, {uint32_t(kind), uint32_t(variant), matrix});
    tracking_spawn = false;
    ctx = saved;
    spawn_result = spawn_allocated ? 1 : -2;
    LOGR("debug: pickup category %d variant %d allocation %08X", kind, variant, spawn_allocated);
}
}
void Tick(X86Context& ctx) {
    if constexpr (!enabled) return;
    if (!mods::Service("debug.controls.1")) { flying = false; panel = false; ready = false; return; }
    ready = WorldCamera() != 0;
    if (!ready) flying = false;
    int spawn = spawn_request.exchange(-1);
    if (ready && (panel || spawn >= 0)) Spawn(ctx, spawn);
    if (!ready) for (auto& count : pickup_counts) count = 0;
    int level = level_request.exchange(-1);
    if (level < 0 || !ready || level > 8 || level == 2) return;
    uint32_t game = R32(kGame), ui = R32(kUi);
    if (!ui || !G<uint8_t>(ui + kUiReady)) return;
    // RestartMission owns the current world's teardown and the loader transition.
    // Select the destination before it runs, just as StartNewMission does.
    const X86Context saved = ctx;
    G<uint8_t>(game + 0x2020C) = uint8_t(level);
    G<uint8_t>(game + 0x2020D) = 1;
    G<uint8_t>(game + 0x2020E) = 1;
    flying = false;
    ready = false;
    LOGR("debug: loading mission %d", level);
    CallGuest(ctx, 0x124190, {0});
    ctx = saved;
}

void Camera(uint32_t camera) {
    if constexpr (!enabled) return;
    static bool active = false;
    static uint32_t world = 0;
    static float pos[3], yaw, pitch, hand, up_sign;
    static auto last = std::chrono::steady_clock::now();
    auto provider = mods::Service<mods::DebugControls>("debug.controls.1");
    if (!provider || !flying) { active = false; last = std::chrono::steady_clock::now(); return; }
    if (camera != WorldCamera()) return;
    auto now = std::chrono::steady_clock::now();
    float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 0.05f);
    last = now;
    uint32_t rw = R32(camera + 0x58);
    if (!Span(rw, 8)) return;
    uint32_t frame = R32(rw + 4);
    if (!Span(frame, 0x90)) return;
    auto get = [frame](int row, int col) { return G<float>(frame + 0x10 + row * 16 + col * 4); };
    if (!active || world != R32(kWorld)) {
        world = R32(kWorld);
        for (int i = 0; i < 3; ++i) pos[i] = get(3, i);
        yaw = std::atan2(get(2, 0), get(2, 2));
        pitch = std::asin(std::clamp(get(2, 1), -1.0f, 1.0f));
        hand = std::cos(yaw) * get(0, 0) - std::sin(yaw) * get(0, 2) < 0 ? -1.0f : 1.0f;
        up_sign = hand * get(1, 1) < 0 ? -1.0f : 1.0f;
        active = true;
        mouse_x = mouse_y = 0;
        LOGR("debug: fly camera at %.2f %.2f %.2f", pos[0], pos[1], pos[2]);
    }
    int dx = mouse_x.exchange(0), dy = mouse_y.exchange(0);
    bool controls = !panel && !app::MenuOpen() && GetForegroundWindow() == app::Window();
    if (controls) {
        yaw -= hand * float(dx) * 0.0015f;
        pitch = std::clamp(pitch - float(dy) * 0.0015f, -1.5533f, 1.5533f);
    }
    float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
    float m[4][3] = {{hand * cy, 0, -hand * sy},
        {-hand * up_sign * sp * sy, hand * up_sign * cp, -hand * up_sign * sp * cy},
        {cp * sy, sp, cp * cy}, {pos[0], pos[1], pos[2]}};
    if (controls) {
        auto key = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        float forward = float(key('W')) - float(key('S'));
        float side = float(key('D')) - float(key('A'));
        float vertical = float(key(VK_SPACE)) - float(key(VK_CONTROL));
        float amount = provider->movement(speed, dt, forward, side, vertical, key(VK_SHIFT));
        for (int i = 0; i < 3; ++i)
            pos[i] += amount * (forward * m[2][i] - side * m[0][i] + (i == 1 ? vertical : 0));
    }
    for (int i = 0; i < 3; ++i) m[3][i] = pos[i];
    // Both the renderer and its frustum must see the same camera.
    for (uint32_t offset : {0x10u, 0x50u})
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 3; ++col) G<float>(frame + offset + row * 16 + col * 4) = m[row][col];
}
}

X86_EXTERN_FUNC(__imp__sub_001F37E0);
X86_FUNC(sub_001F37E0) {
    if (!debug::enabled || !mods::Service("debug.controls.1")) { __imp__sub_001F37E0(ctx,base); return; }
    // The streaming queue copies this path immediately. Keep the native loader,
    // callbacks and resource ownership; only redirect absent first-person files.
    std::string path = debug::GuestString(ctx.ecx);
    std::string key = path;
    for (char& c : key) c = c == '/' ? '\\' : char(std::tolower(static_cast<unsigned char>(c)));
    size_t level = key.find("levels\\level_"), gun = key.find("\\fpguns\\");
    if (level != std::string::npos && gun != std::string::npos && gun > level &&
        (key.ends_with(".db") || key.ends_with(".wdd"))) {
        static std::mutex lock;
        static std::map<std::string, uint32_t> redirects;
        std::lock_guard guard(lock);
        auto [entry, inserted] = redirects.try_emplace(key, 0);
        if (inserted) {
            std::vector<uint8_t> bytes;
            std::string relative = key.substr(level);
            if (!kernel::ReadGameFile("D:\\" + relative, bytes)) {
                std::string filename = key.substr(gun + 8);
                // The disc ships P90's first-person asset only as BG1_P95.
                if (filename.starts_with("bg1_p90.")) filename.replace(0, 7, "bg1_p95");
                for (unsigned source : {0u, 1u, 3u, 4u, 5u, 6u, 7u, 8u}) {
                    char folder[48];
                    std::snprintf(folder, sizeof(folder), "levels\\level_%02u\\fpguns\\", source);
                    std::string candidate = std::string(folder) + filename;
                    if (!kernel::ReadGameFile("D:\\" + candidate, bytes)) continue;
                    std::string replacement = path.substr(0, level) + candidate;
                    uint32_t address = mem::AllocSystem(uint32_t(replacement.size()+1), 16);
                    if (address) {
                        std::memcpy(kernel::HostPtr(address), replacement.c_str(), replacement.size()+1);
                        entry->second = address;
                        LOGR("debug weapon stream: %s -> %s", path.c_str(), replacement.c_str());
                    }
                    break;
                }
                if (!entry->second) LOGR("debug weapon stream: no asset for %s", path.c_str());
            }
        }
        if (entry->second) ctx.ecx = entry->second;
    }
    __imp__sub_001F37E0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_000D2F40);
X86_FUNC(sub_000D2F40) {
    uint32_t camera = ctx.edi;
    __imp__sub_000D2F40(ctx, base);
    debug::Camera(camera);
}

X86_EXTERN_FUNC(__imp__sub_001CE380);
X86_FUNC(sub_001CE380) {
    __imp__sub_001CE380(ctx, base);
    if (debug::tracking_spawn) debug::spawn_allocated = ctx.eax;
}

X86_EXTERN_FUNC(__imp__sub_000D0510);
X86_FUNC(sub_000D0510) {
    // Preserve native camera culling. Off-screen caster retention was too costly.
    __imp__sub_000D0510(ctx, base);
}
