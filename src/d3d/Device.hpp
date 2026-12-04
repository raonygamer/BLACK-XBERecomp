#pragma once

#include "d3d/D3DLayout.hpp"
#include "d3d/Format.hpp"
#include "d3d/PushBuffer.hpp"
#include "d3d/VerticalBlank.hpp"
#include "nv2a/GPU.hpp"

#include <bjit/Memory.hpp>
#include <bkrnl/Kernel.hpp>

#include <cstdint>
#include <vector>

namespace blackout::d3d
{
    // The library's device, kept by the replacement: the static CDevice the title and the
    // library's remaining functions read, its frame buffers, and the push buffer.
    //
    // The NV2A layer reads the title's resources when it records the work that uses them,
    // so from the title's side the GPU has finished all work it was given: fences are
    // passed as soon as they are set.
    class Device
    {
    public:
        Device(bkrnl::Kernel& kernel, nv2a::GPU& gpu);
        ~Device();
        Device(const Device&) = delete;
        Device& operator=(const Device&) = delete;

        // Direct3D_CreateDevice. Returns an HRESULT.
        std::uint32_t create(bjit::Address presentParameters, std::uint32_t behaviorFlags, bjit::Address returnedDevice);

        // D3D_MakeRequestedSpace: runs what the title pushed, and returns where to push
        // next, with at least bytes of room.
        bjit::Address makeSpace(std::uint32_t bytes);
        // CDevice_KickOff and D3D_BlockOnTime: run what the title pushed.
        void kickOff();

        // D3DDevice_Swap's wait for the last frame shown to have had its presentation
        // interval of vertical blanks, as the library's flips wait on the display. Called by
        // the thread that swaps, without the replacement's lock, before swap.
        void waitToSwap();
        // D3DDevice_Swap: shows the back buffer. Returns the swaps so far.
        std::uint32_t swap(std::uint32_t flags);

    private:
        layout::Device& state() const noexcept
        {
            return *bjit::toPointer<layout::Device>(layout::Device::Instance);
        }

        // The GPU has reached the device's time.
        void completeWork() noexcept;
        // A surface the device owns, with one reference of the device's. Fails with 0.
        bjit::Address createSurface(std::uint32_t width, std::uint32_t height, Format format);
        void destroySurface(bjit::Address surface);
        nv2a::ColorSurface colorSurface(bjit::Address surface) const;
        nv2a::ZetaSurface zetaSurface(bjit::Address surface) const;
        // The miniport's events, as the library's initialization makes them (0x272F73 to
        // 0x272F95).
        void initializeEvents();

        bkrnl::Kernel& m_Kernel;
        nv2a::GPU& m_GPU;
        PushBuffer m_Push;
        bjit::Address m_GPUTime = 0;
        std::vector<bjit::Address> m_Surfaces;
        bool m_Created = false;
        // Vertical blanks between frames shown, from D3DPRESENT_INTERVAL; 0 for none.
        std::uint32_t m_VerticalBlanksPerFrame = 1;
        // The vertical blank the last frame was shown after.
        std::uint64_t m_ShownAt = 0;
        // Last, so that its clock stops before the rest goes.
        VerticalBlank m_VerticalBlank;
    };
}
