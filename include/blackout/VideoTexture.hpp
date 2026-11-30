#pragma once
#include <cstdint>

namespace blackout {
struct VideoTextureFrame {
    const std::uint8_t* Pixels;
    std::uint32_t Width, Height, Pitch;
    std::uint64_t Serial;
};
struct VideoTexture {
    bool (*Acquire)(std::uint32_t, VideoTextureFrame*);
    void (*Release)();
    bool acquire(std::uint32_t guestData, VideoTextureFrame& frame) const { return Acquire(guestData, &frame); }
    void release() const { Release(); }
};
inline constexpr char VideoTextureService[] = "graphics.video-texture.1";
}
