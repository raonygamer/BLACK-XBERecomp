#include "nv2a/TextureCache.hpp"

#include "Log.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <optional>

namespace blackout::nv2a
{
    namespace
    {
        // Contiguous memory is mapped at 0x80000000 plus its physical address.
        constexpr bjit::Address s_PhysicalWindow = 0x80000000;
        // Cube faces start at multiples of 128 bytes.
        constexpr std::size_t s_CubeFaceAlignment = 128;
        // Frames a texture stays without being drawn with.
        constexpr std::uint64_t s_Lifetime = 600;

        std::uint64_t mix(std::uint64_t hash, std::uint64_t value) noexcept
        {
            hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
            return hash;
        }
    }

    std::size_t TextureCache::StageHash::operator()(const TextureStageState& stage) const noexcept
    {
        std::uint64_t hash = mix(stage.Address, stage.Format);
        hash = mix(hash, stage.Control1);
        hash = mix(hash, stage.ImageRect);
        return static_cast<std::size_t>(mix(hash, stage.Palette));
    }

    TextureCache::TextureCache(render::Renderer& renderer) :
        m_Renderer(renderer)
    {
    }

    TextureCache::~TextureCache()
    {
        for (const auto& [stage, entry] : m_Entries)
        {
            if (entry.Result.Texture)
            {
                m_Renderer.destroyTexture(entry.Result.Texture);
            }
        }
    }

    std::optional<TextureCache::Shape> TextureCache::shapeOf(const TextureStageState& stage)
    {
        const std::optional<TextureFormatInfo> info = textureFormatInfo(stage.Format >> 8 & 0xFF);
        if (!info)
        {
            return std::nullopt;
        }
        const bool cube = stage.Format & 0x4;
        const std::uint32_t dimensions = stage.Format >> 4 & 0xF;
        Shape shape{
            .Info = *info,
            .Type = cube ? render::TextureType::Cube : dimensions == 3 ? render::TextureType::Volume
                                                                       : render::TextureType::Texture2D,
            .Width = 1u << (stage.Format >> 20 & 0xF),
            .Height = 1u << (stage.Format >> 24 & 0xF),
            .Depth = dimensions == 3 ? 1u << (stage.Format >> 28 & 0xF) : 1u,
            .Levels = std::max(stage.Format >> 16 & 0xF, 1u),
            .Faces = cube ? 6u : 1u,
            .Pitch = 0,
            .FaceBytes = 0,
            .TotalBytes = 0,
        };
        if (info->Layout == TextureLayout::Linear)
        {
            shape.Width = stage.ImageRect >> 16;
            shape.Height = stage.ImageRect & 0xFFFF;
            shape.Levels = 1;
            shape.Pitch = stage.Control1 >> 16;
            if (shape.Type != render::TextureType::Texture2D || shape.Width == 0 || shape.Height == 0 || shape.Pitch == 0)
            {
                return std::nullopt;
            }
            shape.FaceBytes = std::size_t{ shape.Pitch } * shape.Height;
            shape.TotalBytes = shape.FaceBytes;
            return shape;
        }
        // Levels stop at 1 by 1.
        const std::uint32_t largest = std::max({ shape.Width, shape.Height, shape.Depth });
        shape.Levels = std::min(shape.Levels, static_cast<std::uint32_t>(std::bit_width(largest)));
        for (std::uint32_t level = 0; level < shape.Levels; level++)
        {
            shape.FaceBytes += levelBytes(*info, std::max(shape.Width >> level, 1u), std::max(shape.Height >> level, 1u), std::max(shape.Depth >> level, 1u));
        }
        if (cube)
        {
            shape.FaceBytes = (shape.FaceBytes + s_CubeFaceAlignment - 1) / s_CubeFaceAlignment * s_CubeFaceAlignment;
        }
        shape.TotalBytes = shape.FaceBytes * shape.Faces;
        return shape;
    }

    std::uint64_t TextureCache::hashContents(const TextureStageState& stage, const Shape& shape) const
    {
        // A fast hash of the texels, eight bytes at a time, and of the palette.
        const auto* bytes = bjit::toPointer<const std::byte>(stage.Address);
        std::uint64_t hash = 0xCBF29CE484222325ull ^ shape.TotalBytes;
        std::size_t i = 0;
        for (; i + 8 <= shape.TotalBytes; i += 8)
        {
            std::uint64_t word;
            std::memcpy(&word, bytes + i, 8);
            hash = (hash ^ word) * 0x100000001B3ull;
            hash ^= hash >> 29;
        }
        for (; i < shape.TotalBytes; i++)
        {
            hash = (hash ^ static_cast<std::uint64_t>(bytes[i])) * 0x100000001B3ull;
        }
        if (shape.Info.Encoding == TexelEncoding::I8)
        {
            const auto* palette = bjit::toPointer<const std::uint32_t>(s_PhysicalWindow + (stage.Palette & ~0x3Fu));
            const std::uint32_t entries = 256u >> (stage.Palette >> 2 & 3);
            for (std::uint32_t entry = 0; entry < entries; entry++)
            {
                hash = mix(hash, palette[entry]);
            }
        }
        return hash;
    }

    void TextureCache::upload(const TextureStageState& stage, const Shape& shape, render::TextureHandle texture)
    {
        const auto* base = bjit::toPointer<const std::byte>(stage.Address);
        const bool passThrough = shape.Info.Layout == TextureLayout::Compressed && m_Renderer.capabilities().BlockCompression;
        m_Palette.clear();
        if (shape.Info.Encoding == TexelEncoding::I8)
        {
            const auto* palette = bjit::toPointer<const std::uint32_t>(s_PhysicalWindow + (stage.Palette & ~0x3Fu));
            m_Palette.assign(palette, palette + (256u >> (stage.Palette >> 2 & 3)));
        }
        for (std::uint32_t face = 0; face < shape.Faces; face++)
        {
            std::size_t offset = face * shape.FaceBytes;
            for (std::uint32_t level = 0; level < shape.Levels; level++)
            {
                const std::uint32_t width = std::max(shape.Width >> level, 1u);
                const std::uint32_t height = std::max(shape.Height >> level, 1u);
                const std::uint32_t depth = std::max(shape.Depth >> level, 1u);
                const std::size_t bytes = shape.Info.Layout == TextureLayout::Linear ? shape.FaceBytes : levelBytes(shape.Info, width, height, depth);
                const std::span<const std::byte> source(base + offset, bytes);
                if (passThrough)
                {
                    m_Renderer.updateTexture(texture, level, face, source, (width + 3) / 4 * shape.Info.Bytes);
                }
                else
                {
                    decodeLevel(shape.Info, source, width, height, depth, shape.Pitch, m_Palette, m_Decoded);
                    m_Renderer.updateTexture(texture, level, face, std::as_bytes(std::span(m_Decoded)), width * 4);
                }
                offset += bytes;
            }
        }
    }

    CachedTexture TextureCache::texture(const TextureStageState& stage, std::uint64_t frame)
    {
        auto [it, inserted] = m_Entries.try_emplace(stage);
        Entry& entry = it->second;
        entry.UsedFrame = frame;
        if (!inserted && (entry.CheckedFrame == frame || !entry.Result.Texture))
        {
            return entry.Result;
        }
        entry.CheckedFrame = frame;
        const std::optional<Shape> shape = shapeOf(stage);
        if (!shape)
        {
            if (inserted)
            {
                logLine("nv2a: texture format {:#x} at {:#010x} is not supported", stage.Format >> 8 & 0xFF, stage.Address);
            }
            return entry.Result;
        }
        const std::uint64_t hash = hashContents(stage, *shape);
        if (!inserted && hash == entry.ContentHash)
        {
            return entry.Result;
        }
        entry.ContentHash = hash;
        if (inserted)
        {
            const bool passThrough = shape->Info.Layout == TextureLayout::Compressed && m_Renderer.capabilities().BlockCompression;
            render::Format format = render::Format::BGRA8;
            if (passThrough)
            {
                format = shape->Info.Encoding == TexelEncoding::DXT1 ? render::Format::BC1 : shape->Info.Encoding == TexelEncoding::DXT3 ? render::Format::BC2
                                                                                                                                         : render::Format::BC3;
            }
            entry.Result = {
                .Texture = m_Renderer.createTexture({
                    .Type = shape->Type,
                    .Size = { shape->Width, shape->Height },
                    .Depth = shape->Depth,
                    .Levels = shape->Levels,
                    .PixelFormat = format,
                    .TitleAddress = stage.Address,
                }),
                .Type = shape->Type,
                .Kind = shape->Type == render::TextureType::Cube      ? shader::nv2a::TextureKind::Cube
                        : shape->Type == render::TextureType::Volume  ? shader::nv2a::TextureKind::Volume
                        : shape->Info.Layout == TextureLayout::Linear ? shader::nv2a::TextureKind::Texel2D
                                                                      : shader::nv2a::TextureKind::Normalized2D,
                .Size = { shape->Width, shape->Height },
            };
        }
        if (entry.Result.Texture)
        {
            upload(stage, *shape, entry.Result.Texture);
        }
        return entry.Result;
    }

    void TextureCache::sweep(std::uint64_t frame)
    {
        std::erase_if(m_Entries, [&](const auto& item)
        {
            const Entry& entry = item.second;
            if (frame - entry.UsedFrame < s_Lifetime)
            {
                return false;
            }
            if (entry.Result.Texture)
            {
                m_Renderer.destroyTexture(entry.Result.Texture);
            }
            return true;
        });
    }
}
