#include "app/Presentation.hpp"
#include "app/WindowOutput.hpp"
#include "app/app.h"
#include <atomic>

namespace app
{
    namespace
    {
        std::atomic<float> s_FrameRate{};
        std::atomic<std::uint32_t> s_RenderPercent{ Get().render_percent }, s_Limit{ Get().fps_cap };
        std::atomic<bool> s_VSync{ Get().vsync };
        std::atomic<bool> s_RequestedHDR{}, s_HDRAvailable{};
    }

    void recordFrameRate(float fps)
    {
        s_FrameRate.store(fps, std::memory_order_relaxed);
    }

    void recordHDRSupport(bool supported)
    {
        s_HDRAvailable.store(supported, std::memory_order_relaxed);
    }

    float renderFraction()
    {
        return s_RenderPercent.load(std::memory_order_relaxed) / 100.0f;
    }

    bool verticalSync()
    {
        return s_VSync.load(std::memory_order_relaxed);
    }

    void pacePresentation()
    {
        Get().fps_cap = s_Limit.load(std::memory_order_relaxed);
        Pace();
    }

    bool requestedHDR()
    {
        return s_RequestedHDR.load(std::memory_order_relaxed);
    }

    const blackout::PresentationTiming& presentationTiming()
    {
        static constexpr blackout::PresentationTiming s_Timing{ []
        {
            return s_FrameRate.load(std::memory_order_relaxed);
        } };
        return s_Timing;
    }

    const blackout::Presentation& presentation()
    {
        static constexpr blackout::Presentation s_Operations{
            WindowOutput::request,
            [](std::uint32_t scale, std::uint32_t limit, bool vsync, bool hdr)
        {
            s_RenderPercent.store(scale, std::memory_order_relaxed);
            s_Limit.store(limit, std::memory_order_relaxed);
            s_VSync.store(vsync, std::memory_order_relaxed);
            s_RequestedHDR.store(hdr, std::memory_order_relaxed);
        },
            []
        {
            return s_HDRAvailable.load(std::memory_order_relaxed);
        }
        };
        return s_Operations;
    }
}
