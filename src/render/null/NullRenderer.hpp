#pragma once

#include "render/Renderer.hpp"

namespace blackout::render
{
    // Records nothing. The title runs, and observers see the frame structure, where no
    // other backend is available.
    class NullRenderer final : public Renderer
    {
    public:
        NullRenderer();

        const Capabilities& capabilities() const noexcept override
        {
            return m_Capabilities;
        }

        TargetHandle createTarget(const TargetDescription& description) override;
        void destroyTarget(TargetHandle target) override;

        ShaderHandle createShader(ShaderStage, std::span<const std::uint32_t>) override
        {
            return ShaderHandle{ m_NextHandle++ };
        }

        void destroyShader(ShaderHandle) override
        {
        }

        TextureHandle createTexture(const TextureDescription&) override
        {
            return TextureHandle{ m_NextHandle++ };
        }

        void updateTexture(TextureHandle, std::uint32_t, std::uint32_t, std::span<const std::byte>, std::uint32_t) override
        {
        }

        void destroyTexture(TextureHandle) override
        {
        }

    protected:
        void onFrameBegin(const FrameInfo&) override
        {
        }

        void onPassBegin(const PassInfo&) override
        {
        }

        void onClear(const PassInfo&, const ClearValues&) override
        {
        }

        void onDraw(const PassInfo&, const DrawCall&) override
        {
        }

        void onPassEnd(const PassInfo&) override
        {
        }

        void onPresent(const PresentInfo&) override
        {
        }

    private:
        Capabilities m_Capabilities;
        std::uint32_t m_NextTarget = 1;
        std::uint32_t m_NextHandle = 1;
    };
}
