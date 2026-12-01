#pragma once
#include <cstdint>

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
struct IUnknown;

namespace blackout
{
    struct FrameUpload
    {
        ID3D12Resource* Resource{};
        void* Data{};
        std::uint64_t Offset{}, GPUAddress{};
    };

    // Borrowed on the presentation thread while recording to the bound BGRA8 output.
    // Coordinates are physical pixels. Draw premultiplied colour over the existing target.
    struct OutputFrame
    {
        ID3D12Device* Device;
        ID3D12GraphicsCommandList* Commands;
        std::uint32_t Width, Height;
        float ViewLeft, ViewTop, ViewWidth, ViewHeight;
        void* Context;
        bool (*Allocate)(void*, std::uint64_t, std::uint32_t, FrameUpload&);
        void (*Retain)(void*, IUnknown*);
        bool allocate(std::uint64_t bytes, std::uint32_t alignment, FrameUpload& allocation) const
        {
            return Allocate(Context, bytes, alignment, allocation);
        }
        // Hold a GPU dependency through completion of this command list.
        void retain(IUnknown* object) const
        {
            Retain(Context, object);
        }
    };
    struct OutputPass
    {
        void (*Record)(const OutputFrame&);
        void record(const OutputFrame& frame) const
        {
            Record(frame);
        }
    };
    inline constexpr char OutputPassPrefix[] = "render.output.1.";
}
