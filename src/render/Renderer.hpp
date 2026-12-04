#pragma once

#include "render/DrawTypes.hpp"
#include "render/PassObserver.hpp"
#include "render/RenderTypes.hpp"

#include <cstdint>
#include <optional>
#include <span>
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

        // Shaders and textures live until destroyed, as targets do. A shader is made from a
        // SPIR-V module whose entry point is main.
        virtual ShaderHandle createShader(ShaderStage stage, std::span<const std::uint32_t> module) = 0;
        virtual void destroyShader(ShaderHandle shader) = 0;
        virtual TextureHandle createTexture(const TextureDescription& description) = 0;
        // Replaces one level of one face or slice range with texels laid out as the texture's
        // format is, rows rowPitch bytes apart. A volume's level takes all of its slices,
        // each rows × rowPitch bytes. Uploads may happen inside a pass.
        virtual void updateTexture(TextureHandle texture, std::uint32_t level, std::uint32_t face, std::span<const std::byte> texels, std::uint32_t rowPitch) = 0;
        virtual void destroyTexture(TextureHandle texture) = 0;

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

        // Draws inside the open pass. A draw's pipeline formats must be the pass's.
        void draw(const DrawCall& call);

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
        virtual void onDraw(const PassInfo& pass, const DrawCall& call) = 0;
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
