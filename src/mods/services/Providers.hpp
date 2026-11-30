#pragma once
#include <cstdint>
#include <cstddef>
namespace mods {
struct ShaderPolicy {
    bool (*enhanced)(uint32_t);
    bool (*native)(uint32_t);
};
struct TextureProvider {
    uint64_t (*lookup)(const uint8_t*, size_t, uint32_t, uint32_t, uint32_t);
};
struct ControlBindings { void (*remap)(const char*, const uint8_t*, uint16_t, uint8_t*, uint16_t*); };
struct FrontendTiming { uint32_t (*advance)(uint32_t); };
struct FocusAudio { bool (*shouldMute)(bool, void*); };
}
namespace mods {
struct PromptPolicy { int (*legend)(const char*); };
struct HUDCanvas {
    float X, Bottom, Scale;
    int LeftTrigger, RightTrigger;
    bool Keyboard;
    bool (*bound)(int);
    float (*labelWidth)(int, float);
    void (*hint)(int, float, float, float, bool);
    void (*track)(const void*, int, float, float, float);
    const void* Gauges;
};
struct HUDProvider { void (*draw)(const HUDCanvas&); };
}
namespace mods {
struct BlackOpsMenu {
    bool (*takePage)();
    bool (*rifle)();
    void (*toggle)();
};
}
namespace mods {
struct DebugControls { float (*movement)(float, float, float, float, float, bool); };
}
