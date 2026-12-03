#pragma once
#include <array>
#include <blackout/Upscaling.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

namespace gpu::d3d12
{

    // What an upscaler knows across frames: the plan of the frame being drawn and the cameras that
    // saw this world and the last one.
    class TemporalView
    {
    public:
        // asks for the plan of the frame about to be drawn
        void begin(std::shared_ptr<const blackout::Upscaler> upscaler, const blackout::UpscaleSizes& sizes, std::uint64_t present);
        // the frame has a world, seen by this camera over this depth range
        void see(const blackout::SceneCamera& camera, float minDepth, float maxDepth, std::uint64_t present);
        // the frame has been upscaled, or is past being so
        void finish();

        bool upscales() const
        {
            return bool(m_Upscaler);
        }

        // a plan is waiting for its frame to be upscaled, so the world is drawn jittered
        bool planned() const
        {
            return m_Planned;
        }

        const blackout::Upscaler& upscaler() const
        {
            return *m_Upscaler;
        }

        const blackout::UpscalePlan& plan() const
        {
            return m_Plan;
        }

        const blackout::UpscaleSizes& sizes() const
        {
            return m_Sizes;
        }

        // the camera as the jittered picture has it, for a view of this many pixels
        blackout::SceneCamera jittered(blackout::SceneCamera camera, float width, float height) const;

        // from this frame's clip space to the last frame's, both without jitter, over row vectors
        const std::array<float, 16>& reprojection() const
        {
            return m_Reprojection;
        }

        const blackout::SceneCamera& camera() const
        {
            return m_Camera;
        }

        float minDepth() const
        {
            return m_MinDepth;
        }

        float maxDepth() const
        {
            return m_MaxDepth;
        }

        bool reset() const
        {
            return m_Reset;
        }

        // since the last upscaled frame
        float milliseconds() const;

    private:
        std::shared_ptr<const blackout::Upscaler> m_Upscaler;
        blackout::UpscaleSizes m_Sizes{};
        blackout::UpscalePlan m_Plan{};
        blackout::SceneCamera m_Camera{};
        std::array<float, 16> m_Reprojection{};
        float m_MinDepth{}, m_MaxDepth{ 1 };
        std::optional<std::uint64_t> m_Seen;     // the present whose world the camera saw
        std::optional<std::uint64_t> m_Upscaled; // the present last upscaled
        std::uint64_t m_Present{};
        std::chrono::steady_clock::time_point m_Finished{};
        bool m_Planned{}, m_Reset{ true };
    };

} // namespace gpu::d3d12
