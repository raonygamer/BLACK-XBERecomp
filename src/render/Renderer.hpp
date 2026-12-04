#pragma once

#include "render/PassObserver.hpp"
#include "render/RenderTypes.hpp"

#include <optional>
#include <vector>

namespace blackout::render
{
    // The renderer abstraction the NV2A layer draws through. Backends implement the
    // protected hooks; the public functions keep the frame and pass structure, and tell
    // observers about its borders, the same way for every backend.
    //
    // Recording happens on one thread at a time.
    class Renderer
    {
    public:
        virtual ~Renderer() = default;
        Renderer(const Renderer&) = delete;
        Renderer& operator=(const Renderer&) = delete;

        virtual const Capabilities& capabilities() const noexcept = 0;

        // Targets live until destroyed; destroying one a recorded frame uses is deferred by
        // the backend until the frame has finished on the GPU.
        virtual TargetHandle createTarget(const TargetDescription& description) = 0;
        virtual void destroyTarget(TargetHandle target) = 0;

        void addObserver(PassObserver& observer);
        void removeObserver(PassObserver& observer);

        // Opens a pass into color and depth, either of which may be absent, ending the open
        // one. Begins a frame first if none is open.
        void beginPass(TargetHandle color, TargetHandle depth, Extent size, bool backBuffer);
        void endPass();

        bool inPass() const noexcept
        {
            return m_Pass.has_value();
        }

        // Clears inside the open pass.
        void clear(const ClearValues& values);

        // Ends the frame, showing source.
        void present(TargetHandle source, Extent size);

        std::uint64_t frameIndex() const noexcept
        {
            return m_Frame.Index;
        }

    protected:
        Renderer() = default;

        virtual void onFrameBegin(const FrameInfo& frame) = 0;
        virtual void onPassBegin(const PassInfo& pass) = 0;
        virtual void onClear(const PassInfo& pass, const ClearValues& values) = 0;
        virtual void onPassEnd(const PassInfo& pass) = 0;
        virtual void onPresent(const PresentInfo& present) = 0;

    private:
        void beginFrame();

        std::vector<PassObserver*> m_Observers;
        FrameInfo m_Frame;
        bool m_FrameOpen = false;
        std::uint32_t m_PassCount = 0;
        std::optional<PassInfo> m_Pass;
    };
}
