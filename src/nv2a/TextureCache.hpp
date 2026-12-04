#pragma once

#include "nv2a/TextureFormat.hpp"
#include "render/Renderer.hpp"
#include "shader/nv2a/FragmentShaderTranslator.hpp"

#include <bjit/Memory.hpp>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace blackout::nv2a
{
    // What a texture stage's methods say about its texture.
    struct TextureStageState
    {
        bjit::Address Address = 0;
        // NV097_SET_TEXTURE_FORMAT, NV097_SET_TEXTURE_CONTROL1 (pitch in the high half),
        // NV097_SET_TEXTURE_IMAGE_RECT (width high, height low) and
        // NV097_SET_TEXTURE_PALETTE.
        std::uint32_t Format = 0;
        std::uint32_t Control1 = 0;
        std::uint32_t ImageRect = 0;
        std::uint32_t Palette = 0;

        friend bool operator==(const TextureStageState&, const TextureStageState&) = default;
    };

    struct CachedTexture
    {
        render::TextureHandle Texture;
        render::TextureType Type = render::TextureType::Texture2D;
        shader::nv2a::TextureKind Kind = shader::nv2a::TextureKind::None;
        render::Extent Size;
    };

    // The renderer's copies of the title's textures, made when a draw first samples one
    // and made again when the title memory under it changes, which is checked at most once
    // a frame. Textures no draw has used for a while are destroyed.
    class TextureCache
    {
    public:
        explicit TextureCache(render::Renderer& renderer);
        ~TextureCache();
        TextureCache(const TextureCache&) = delete;
        TextureCache& operator=(const TextureCache&) = delete;

        // The texture a stage samples, or one with no Texture where its format is not
        // supported.
        CachedTexture texture(const TextureStageState& stage, std::uint64_t frame);

        // Destroys textures unused for a while; called once a frame.
        void sweep(std::uint64_t frame);

    private:
        struct StageHash
        {
            std::size_t operator()(const TextureStageState& stage) const noexcept;
        };

        struct Entry
        {
            CachedTexture Result;
            std::uint64_t ContentHash = 0;
            std::uint64_t CheckedFrame = ~std::uint64_t{ 0 };
            std::uint64_t UsedFrame = 0;
        };

        // The texture's shape, from its format.
        struct Shape
        {
            TextureFormatInfo Info;
            render::TextureType Type;
            std::uint32_t Width;
            std::uint32_t Height;
            std::uint32_t Depth;
            std::uint32_t Levels;
            std::uint32_t Faces;
            std::uint32_t Pitch;
            std::size_t FaceBytes;
            std::size_t TotalBytes;
        };

        static std::optional<Shape> shapeOf(const TextureStageState& stage);
        std::uint64_t hashContents(const TextureStageState& stage, const Shape& shape) const;
        void upload(const TextureStageState& stage, const Shape& shape, render::TextureHandle texture);

        render::Renderer& m_Renderer;
        std::unordered_map<TextureStageState, Entry, StageHash> m_Entries;
        std::vector<std::uint32_t> m_Decoded;
        std::vector<std::uint32_t> m_Palette;
    };
}
