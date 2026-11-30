#pragma once
#include <cstdint>
#include <cstddef>

namespace mods {
struct ShaderPolicy {
    bool (*Enhanced)(uint32_t preset);
    bool (*Native)(uint32_t preset);
    bool enhanced(uint32_t preset) const {
        return Enhanced(preset);
    }
    bool native(uint32_t preset) const {
        return Native(preset);
    }
};
struct TextureProvider {
    uint64_t (*Lookup)(const uint8_t* bytes, size_t size, uint32_t width, uint32_t height, uint32_t format);
    uint64_t lookup(const uint8_t* bytes, size_t size, uint32_t width, uint32_t height, uint32_t format) const {
        return Lookup(bytes, size, width, height, format);
    }
};
struct ControlBindings {
    void (*Remap)(const char* bindings, const uint8_t* analog, uint16_t buttons, uint8_t* output, uint16_t* digital);
    void remap(const char* bindings, const uint8_t* analog, uint16_t buttons, uint8_t* output, uint16_t* digital) const {
        Remap(bindings, analog, buttons, output, digital);
    }
};
struct FrontendTiming {
    uint32_t (*Advance)(uint32_t tick);
    uint32_t advance(uint32_t tick) const {
        return Advance(tick);
    }
};
struct FocusAudio {
    bool (*ShouldMute)(bool enabled, void* window);
    bool shouldMute(bool enabled, void* window) const {
        return ShouldMute(enabled, window);
    }
};
struct PromptPolicy {
    int (*Legend)(const char* key);
    int legend(const char* key) const {
        return Legend(key);
    }
};
struct BlackOpsMenu {
    bool (*TakePage)();
    bool (*Rifle)();
    void (*Toggle)();
    bool takePage() const {
        return TakePage();
    }
    bool rifle() const {
        return Rifle();
    }
    void toggle() const {
        Toggle();
    }
};
struct DebugControls {
    float (*Movement)(float speed, float dt, float forward, float side, float vertical, bool sprint);
    float movement(float speed, float dt, float forward, float side, float vertical, bool sprint) const {
        return Movement(speed, dt, forward, side, vertical, sprint);
    }
};
}
