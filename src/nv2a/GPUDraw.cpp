#include "nv2a/GPU.hpp"

#include "Log.hpp"

#include <algorithm>
#include <bit>

// The GPU's draws: gathering a primitive's vertices from the methods, and translating the
// Kelvin state into the renderer's draw call.
namespace blackout::nv2a
{
    namespace
    {
        using shader::nv2a::AttributeDecode;
        using shader::nv2a::FogFunction;
        using shader::nv2a::FogSource;
        using shader::nv2a::FragmentShaderKey;
        using shader::nv2a::TextureKind;
        using shader::nv2a::Vec4;
        using shader::nv2a::VertexShaderKey;

        constexpr bjit::Address s_PhysicalWindow = 0x80000000;
        // The physical memory DMA contexts reach.
        constexpr std::uint32_t s_PhysicalSize = 128u << 20;
        // Bytes an immediate-mode vertex takes: every attribute's inline value.
        constexpr std::uint32_t s_ImmediateStride = kelvin::Attributes * sizeof(Kelvin::Vector);

        // NV097_SET_VERTEX_DATA_ARRAY_FORMAT's types.
        enum ArrayType : std::uint32_t
        {
            UnsignedByteD3D = 0,
            Short = 1,
            Float = 2,
            UnsignedByteOGL = 4,
            ShortUnnormalized = 5,
            Compressed = 6
        };

        // How one attribute's array is read.
        struct AttributeLayout
        {
            bool Enabled = false;
            render::VertexFormat Format;
            AttributeDecode Decode = AttributeDecode::Plain;
            // Bytes the attribute takes in a vertex, and bytes the fetch reads, which is
            // more where three components are read as four.
            std::uint32_t Bytes = 0;
            std::uint32_t ReadBytes = 0;
            std::uint32_t Stride = 0;
            bjit::Address Address = 0;
        };

        AttributeLayout attributeLayout(const Kelvin& kelvin, std::uint32_t attribute)
        {
            const std::uint32_t format = kelvin.value(kelvin::SetVertexDataArrayFormat + attribute * 4);
            const std::uint32_t components = format >> 4 & 0xF;
            AttributeLayout layout;
            if (components == 0)
            {
                return layout;
            }
            layout.Enabled = true;
            layout.Stride = format >> 8;
            layout.Address = s_PhysicalWindow + (kelvin.value(kelvin::SetVertexDataArrayOffset + attribute * 4) & 0x7FFFFFFF);
            // Three 8 or 16-bit components are read as four, with w forced to 1, as not
            // every device fetches three.
            const auto widen = [&](render::VertexComponent type, std::uint32_t componentBytes)
            {
                layout.Bytes = components * componentBytes;
                if (components == 3)
                {
                    layout.Format = { type, 4 };
                    layout.Decode = AttributeDecode::ForceW1;
                    layout.ReadBytes = 4 * componentBytes;
                }
                else
                {
                    layout.Format = { type, static_cast<std::uint8_t>(components) };
                    layout.ReadBytes = layout.Bytes;
                }
            };
            switch (format & 0xF)
            {
            case UnsignedByteD3D:
                layout.Format = { render::VertexComponent::UNorm8BGRA, 4 };
                layout.Bytes = components;
                layout.ReadBytes = 4;
                layout.Decode = components == 4 ? AttributeDecode::Plain : AttributeDecode::ForceW1;
                break;
            case UnsignedByteOGL:
                widen(render::VertexComponent::UNorm8, 1);
                break;
            case Short:
                widen(render::VertexComponent::SNorm16, 2);
                break;
            case ShortUnnormalized:
                widen(render::VertexComponent::SInt16, 2);
                break;
            case Float:
                layout.Format = { render::VertexComponent::Float32, static_cast<std::uint8_t>(components) };
                layout.Bytes = components * 4;
                layout.ReadBytes = layout.Bytes;
                break;
            case Compressed:
                layout.Format = { render::VertexComponent::UInt32, 1 };
                layout.Decode = AttributeDecode::Packed;
                layout.Bytes = 4;
                layout.ReadBytes = 4;
                break;
            default:
                layout.Enabled = false;
                break;
            }
            return layout;
        }

        // Title memory in the physical window, where all of it is.
        const std::byte* physical(bjit::Address address, std::size_t bytes)
        {
            if (address < s_PhysicalWindow || address - s_PhysicalWindow + bytes > s_PhysicalSize)
            {
                return nullptr;
            }
            return bjit::toPointer<const std::byte>(address);
        }

        render::BlendFactor blendFactor(std::uint32_t value)
        {
            using enum render::BlendFactor;
            switch (value)
            {
            case 0x0000:
                return Zero;
            case 0x0001:
                return One;
            case 0x0300:
                return SourceColor;
            case 0x0301:
                return InverseSourceColor;
            case 0x0302:
                return SourceAlpha;
            case 0x0303:
                return InverseSourceAlpha;
            case 0x0304:
                return DestinationAlpha;
            case 0x0305:
                return InverseDestinationAlpha;
            case 0x0306:
                return DestinationColor;
            case 0x0307:
                return InverseDestinationColor;
            case 0x0308:
                return SourceAlphaSaturate;
            case 0x8001:
                return ConstantColor;
            case 0x8002:
                return InverseConstantColor;
            case 0x8003:
                return ConstantAlpha;
            case 0x8004:
                return InverseConstantAlpha;
            default:
                return One;
            }
        }

        render::BlendOperation blendOperation(std::uint32_t value)
        {
            switch (value)
            {
            case 0x800A:
                return render::BlendOperation::Subtract;
            case 0x800B:
            case 0xF005:
                return render::BlendOperation::ReverseSubtract;
            case 0x8007:
                return render::BlendOperation::Minimum;
            case 0x8008:
                return render::BlendOperation::Maximum;
            default:
                return render::BlendOperation::Add;
            }
        }

        // GL's comparisons, 0x200 (never) to 0x207 (always), in the abstraction's order.
        render::CompareOperation compareOperation(std::uint32_t value)
        {
            return static_cast<render::CompareOperation>(value & 7);
        }

        render::StencilOperation stencilOperation(std::uint32_t value)
        {
            using enum render::StencilOperation;
            switch (value)
            {
            case 0x0000:
                return Zero;
            case 0x1E01:
                return Replace;
            case 0x1E02:
                return IncrementClamp;
            case 0x1E03:
                return DecrementClamp;
            case 0x150A:
                return Invert;
            case 0x8507:
                return IncrementWrap;
            case 0x8508:
                return DecrementWrap;
            default:
                return Keep;
            }
        }

        // A8R8G8B8 to red, green, blue and alpha from 0 to 1.
        Vec4 colorOf(std::uint32_t value)
        {
            return { static_cast<float>(value >> 16 & 0xFF) / 255.0f, static_cast<float>(value >> 8 & 0xFF) / 255.0f, static_cast<float>(value & 0xFF) / 255.0f,
                     static_cast<float>(value >> 24) / 255.0f };
        }

        render::AddressMode addressMode(std::uint32_t value)
        {
            switch (value)
            {
            case 2:
                return render::AddressMode::MirroredRepeat;
            case 3:
            case 5:
                return render::AddressMode::ClampToEdge;
            case 4:
                return render::AddressMode::ClampToBorder;
            default:
                return render::AddressMode::Repeat;
            }
        }

        render::SamplerDescription samplerOf(const Kelvin& kelvin, std::uint32_t stage, std::uint32_t levels)
        {
            const std::uint32_t base = stage * kelvin::TextureStride;
            const std::uint32_t address = kelvin.value(kelvin::SetTextureAddress + base);
            const std::uint32_t filter = kelvin.value(kelvin::SetTextureFilter + base);
            const std::uint32_t border = kelvin.value(kelvin::SetTextureBorderColor + base);
            const std::uint32_t minify = filter >> 16 & 0xFF;
            const std::uint32_t magnify = filter >> 24 & 0xF;
            render::SamplerDescription sampler{
                .Minify = minify == 1 || minify == 3 || minify == 5 ? render::Filter::Nearest : render::Filter::Linear,
                .Magnify = magnify == 1 ? render::Filter::Nearest : render::Filter::Linear,
                .Mipmap = levels <= 1 || minify <= 2 || minify == 7 ? render::MipmapMode::None
                          : minify <= 4                             ? render::MipmapMode::Nearest
                                                                    : render::MipmapMode::Linear,
                .U = addressMode(address & 0xF),
                .V = addressMode(address >> 8 & 0xF),
                .W = addressMode(address >> 16 & 0xF),
                // Signed 5.8 fixed point in bits 0 to 12.
                .LevelBias = static_cast<float>(static_cast<std::int32_t>(filter << 19) >> 19) / 256.0f,
                // The border can only be opaque white or transparent black.
                .WhiteBorder = (border >> 24) >= 0x80 && (border >> 8 & 0xFF) >= 0x80,
            };
            return sampler;
        }

        std::uint64_t mix(std::uint64_t hash, std::uint64_t value) noexcept
        {
            return hash ^ (value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2));
        }
    }

    void GPU::beginPrimitive(Primitive primitive)
    {
        m_Primitive = primitive;
        m_Source = VertexSource::None;
        m_Ranges.clear();
        m_Elements.clear();
        m_InlineWords.clear();
        m_ImmediateVertices.clear();
    }

    void GPU::endPrimitive()
    {
        draw();
        m_Primitive = Primitive::None;
        m_Source = VertexSource::None;
    }

    void GPU::addImmediateVertex()
    {
        if (m_Primitive == Primitive::None || (m_Source != VertexSource::None && m_Source != VertexSource::Immediate))
        {
            return;
        }
        m_Source = VertexSource::Immediate;
        const auto& attributes = m_Kelvin.inlineAttributes();
        m_ImmediateVertices.insert(m_ImmediateVertices.end(), attributes.begin(), attributes.end());
    }

    FragmentShaderKey GPU::fragmentKey() const
    {
        using namespace kelvin;
        FragmentShaderKey key;
        key.CombinerControl = m_Kelvin.value(SetCombinerControl);
        for (std::uint32_t i = 0; i < shader::nv2a::CombinerStages; i++)
        {
            key.ColorInputs[i] = m_Kelvin.value(SetCombinerColorInput + i * 4);
            key.ColorOutputs[i] = m_Kelvin.value(SetCombinerColorOutput + i * 4);
            key.AlphaInputs[i] = m_Kelvin.value(SetCombinerAlphaInput + i * 4);
            key.AlphaOutputs[i] = m_Kelvin.value(SetCombinerAlphaOutput + i * 4);
        }
        // Stages past the count change nothing.
        for (std::uint32_t i = std::min<std::uint32_t>(key.CombinerControl & 0xFF, shader::nv2a::CombinerStages); i < shader::nv2a::CombinerStages; i++)
        {
            key.ColorInputs[i] = key.ColorOutputs[i] = key.AlphaInputs[i] = key.AlphaOutputs[i] = 0;
        }
        key.FinalInputs0 = m_Kelvin.value(SetCombinerSpecularFogCW0);
        key.FinalInputs1 = m_Kelvin.value(SetCombinerSpecularFogCW1);
        key.StageProgram = m_Kelvin.value(SetShaderStageProgram);
        key.OtherStageInput = m_Kelvin.value(SetShaderOtherStageInput);
        key.DotMapping = m_Kelvin.value(SetDotRGBMapping);
        key.ClipPlaneMode = m_Kelvin.value(SetShaderClipPlaneMode);
        key.AlphaTest = m_Kelvin.value(SetAlphaTestEnable) != 0;
        key.AlphaFunction = static_cast<std::uint8_t>(key.AlphaTest ? m_Kelvin.value(SetAlphaFunc) & 7 : 7);
        key.FlatShading = m_Kelvin.value(SetShadeMode) == 0x1D00;
        key.TwoSidedLighting = m_Kelvin.value(SetTwoSideLightEnable) != 0;
        return key;
    }

    void GPU::fillFragmentConstants(shader::nv2a::FragmentConstants& constants) const
    {
        using namespace kelvin;
        for (std::uint32_t i = 0; i < shader::nv2a::CombinerStages; i++)
        {
            constants.Factor0[i] = colorOf(m_Kelvin.value(SetCombinerFactor0 + i * 4));
            constants.Factor1[i] = colorOf(m_Kelvin.value(SetCombinerFactor1 + i * 4));
        }
        constants.FinalFactor[0] = colorOf(m_Kelvin.value(SetSpecularFogFactor));
        constants.FinalFactor[1] = colorOf(m_Kelvin.value(SetSpecularFogFactor + 4));
        // Red in the low byte.
        const std::uint32_t fog = m_Kelvin.value(SetFogColor);
        constants.FogColor = { static_cast<float>(fog & 0xFF) / 255.0f, static_cast<float>(fog >> 8 & 0xFF) / 255.0f, static_cast<float>(fog >> 16 & 0xFF) / 255.0f,
                               static_cast<float>(fog >> 24) / 255.0f };
        constants.AlphaReference = { static_cast<float>(m_Kelvin.value(SetAlphaRef) & 0xFF), 0.0f, 0.0f, 0.0f };
        for (std::uint32_t i = 0; i < shader::nv2a::TextureStages; i++)
        {
            const std::uint32_t base = i * TextureStride;
            for (std::uint32_t j = 0; j < 4; j++)
            {
                constants.BumpMatrix[i][j] = m_Kelvin.floatValue(SetTextureBumpEnvMatrix + base + j * 4);
            }
            constants.BumpLuminance[i] = { m_Kelvin.floatValue(SetTextureBumpEnvScale + base), m_Kelvin.floatValue(SetTextureBumpEnvOffset + base), 0.0f, 0.0f };
        }
    }

    void GPU::fillVertexConstants(shader::nv2a::VertexConstants& constants) const
    {
        constants.Constants = m_Kelvin.constants();
        constants.InlineAttributes = m_Kelvin.inlineAttributes();
        const float depthMaximum = m_Zeta.Format == ZetaFormat::Z16 ? 65535.0f : 16777215.0f;
        constants.Surface = { static_cast<float>(m_PassSize.Width), static_cast<float>(m_PassSize.Height), 1.0f / depthMaximum, 0.0f };
        constants.Fog = { m_Kelvin.floatValue(kelvin::SetFogParams), m_Kelvin.floatValue(kelvin::SetFogParams + 4), 0.0f, 0.0f };
    }

    void GPU::bindTextures(render::DrawCall& call, FragmentShaderKey& key, shader::nv2a::FragmentConstants& constants)
    {
        using namespace kelvin;
        const std::uint64_t frame = m_Renderer.frameIndex();
        for (std::uint32_t stage = 0; stage < shader::nv2a::TextureStages; stage++)
        {
            const std::uint32_t base = stage * TextureStride;
            const std::uint32_t control0 = m_Kelvin.value(SetTextureControl0 + base);
            constants.TextureScale[stage] = { 1.0f, 1.0f, 1.0f, 1.0f };
            key.Textures[stage] = TextureKind::None;
            if (!shader::nv2a::stageSamples(shader::nv2a::stageMode(key.StageProgram, stage)))
            {
                continue;
            }
            const TextureStageState state{
                .Address = s_PhysicalWindow + (m_Kelvin.value(SetTextureOffset + base) & 0x7FFFFFFF),
                .Format = m_Kelvin.value(SetTextureFormat + base),
                .Control1 = m_Kelvin.value(SetTextureControl1 + base),
                .ImageRect = m_Kelvin.value(SetTextureImageRect + base),
                .Palette = m_Kelvin.value(SetTexturePalette + base),
            };
            const std::optional<TextureFormatInfo> info = textureFormatInfo(state.Format >> 8 & 0xFF);
            const bool linear = info && info->Layout == TextureLayout::Linear;
            const bool cube = state.Format & 0x4;
            const bool volume = (state.Format >> 4 & 0xF) == 3;
            render::TextureBinding& binding = call.Textures[stage];
            binding.Type = cube ? render::TextureType::Cube : volume ? render::TextureType::Volume
                                                                     : render::TextureType::Texture2D;
            TextureKind kind = cube ? TextureKind::Cube : volume ? TextureKind::Volume
                                                      : linear   ? TextureKind::Texel2D
                                                                 : TextureKind::Normalized2D;
            render::Extent size{ state.ImageRect >> 16, state.ImageRect & 0xFFFF };
            std::uint32_t levels = 1;
            if (control0 >> 30 & 1)
            {
                if (const TargetKey* target = binding.Type == render::TextureType::Texture2D ? targetAt(state.Address) : nullptr)
                {
                    // The title draws into the texture's memory: sample what it drew.
                    binding.Target = m_Targets.at(*target);
                    size = { target->Width, target->Height };
                }
                else
                {
                    const CachedTexture cached = m_Textures.texture(state, frame);
                    binding.Texture = cached.Texture;
                    if (cached.Texture)
                    {
                        kind = cached.Kind;
                        size = cached.Size;
                    }
                    levels = std::max(state.Format >> 16 & 0xF, 1u);
                }
            }
            binding.Sampler = samplerOf(m_Kelvin, stage, levels);
            key.Textures[stage] = kind;
            key.AlphaKill |= static_cast<std::uint8_t>((control0 >> 2 & 1) << stage);
            if (kind == TextureKind::Texel2D && size.Width && size.Height)
            {
                constants.TextureScale[stage] = { 1.0f / static_cast<float>(size.Width), 1.0f / static_cast<float>(size.Height), 1.0f, 1.0f };
            }
        }
    }

    void GPU::fillState(render::DrawCall& call) const
    {
        using namespace kelvin;
        render::BlendState& blend = call.Pipeline.Blend;
        blend.Enable = m_Kelvin.value(SetBlendEnable) != 0;
        blend.SourceColor = blend.SourceAlpha = blendFactor(m_Kelvin.value(SetBlendFuncSFactor));
        blend.DestinationColor = blend.DestinationAlpha = blendFactor(m_Kelvin.value(SetBlendFuncDFactor));
        blend.ColorOperation = blend.AlphaOperation = blendOperation(m_Kelvin.value(SetBlendEquation));
        const std::uint32_t mask = m_Kelvin.value(SetColorMask);
        blend.WriteMask = static_cast<std::uint8_t>((mask >> 16 & 1) | (mask >> 8 & 1) << 1 | (mask & 1) << 2 | (mask >> 24 & 1) << 3);
        call.Pipeline.ColorFormat = m_PassColor ? render::Format::BGRA8 : render::Format::Unknown;
        call.Pipeline.DepthFormat = m_PassDepth ? (m_Zeta.Format == ZetaFormat::Z16 ? render::Format::Depth16 : render::Format::Depth24Stencil8) : render::Format::Unknown;

        render::DrawState& state = call.State;
        state.DepthTest = m_PassDepth && m_Kelvin.value(SetDepthTestEnable) != 0;
        state.DepthWrite = state.DepthTest && m_Kelvin.value(SetDepthMask) != 0;
        state.DepthCompare = compareOperation(m_Kelvin.value(SetDepthFunc));
        state.Stencil = {
            .Enable = m_PassDepth && m_Kelvin.value(SetStencilTestEnable) != 0,
            .Fail = stencilOperation(m_Kelvin.value(SetStencilOpFail)),
            .DepthFail = stencilOperation(m_Kelvin.value(SetStencilOpZFail)),
            .Pass = stencilOperation(m_Kelvin.value(SetStencilOpZPass)),
            .Compare = compareOperation(m_Kelvin.value(SetStencilFunc)),
            .Reference = static_cast<std::uint8_t>(m_Kelvin.value(SetStencilFuncRef)),
            .CompareMask = static_cast<std::uint8_t>(m_Kelvin.value(SetStencilFuncMask)),
            .WriteMask = static_cast<std::uint8_t>(m_Kelvin.value(SetStencilMask)),
        };
        if (m_Kelvin.value(SetCullFaceEnable))
        {
            switch (m_Kelvin.value(SetCullFace))
            {
            case 0x404:
                state.Cull = render::CullMode::Front;
                break;
            case 0x408:
                state.Cull = render::CullMode::FrontAndBack;
                break;
            default:
                state.Cull = render::CullMode::Back;
                break;
            }
        }
        state.Front = m_Kelvin.value(SetFrontFace) == 0x900 ? render::FrontFace::Clockwise : render::FrontFace::CounterClockwise;
        state.DepthBias = m_Kelvin.value(SetPolyOffsetFillEnable) != 0;
        state.DepthBiasConstant = m_Kelvin.floatValue(SetPolygonOffsetBias);
        state.DepthBiasSlope = m_Kelvin.floatValue(SetPolygonOffsetScaleFactor);
        state.BlendConstant = colorOf(m_Kelvin.value(SetBlendColor));
        state.Viewport = { 0, 0, m_PassSize.Width, m_PassSize.Height };
        state.Scissor = state.Viewport;
    }

    void GPU::draw()
    {
        using namespace kelvin;
        const std::optional<render::Topology> topology = topologyOf(m_Primitive);
        if (!topology || m_Source == VertexSource::None)
        {
            return;
        }
        beginPass();
        if (!m_Renderer.inPass())
        {
            return;
        }

        // The vertex shader's code, without the arrays, which decide which attributes it reads
        // from them.
        VertexShaderKey vertexKey;
        vertexKey.Program = (m_Kelvin.value(SetTransformExecutionMode) & 3) == 2;
        if (vertexKey.Program)
        {
            vertexKey.Instructions = shader::nv2a::vertexProgram(m_Kelvin.program(), m_Kelvin.value(SetTransformProgramStart));
        }
        vertexKey.FlatShading = m_Kelvin.value(SetShadeMode) == 0x1D00;
        if (m_Kelvin.value(SetFogEnable))
        {
            switch (m_Kelvin.value(SetFogMode))
            {
            case 0x2601:
                vertexKey.Fog = FogFunction::Linear;
                break;
            case 0x800:
                vertexKey.Fog = FogFunction::Exponential;
                break;
            case 0x801:
                vertexKey.Fog = FogFunction::ExponentialSquared;
                break;
            case 0x802:
                vertexKey.Fog = FogFunction::ExponentialAbsolute;
                break;
            case 0x803:
                vertexKey.Fog = FogFunction::ExponentialSquaredAbsolute;
                break;
            case 0x804:
                vertexKey.Fog = FogFunction::LinearAbsolute;
                break;
            default:
                break;
            }
            if (!vertexKey.Program)
            {
                switch (m_Kelvin.value(SetFogGenMode))
                {
                case 1:
                    vertexKey.FogFrom = FogSource::Radial;
                    break;
                case 2:
                    vertexKey.FogFrom = FogSource::Planar;
                    break;
                case 3:
                    vertexKey.FogFrom = FogSource::AbsolutePlanar;
                    break;
                case 6:
                    vertexKey.FogFrom = FogSource::FogCoordinate;
                    break;
                default:
                    break;
                }
            }
        }
        if (!vertexKey.Program)
        {
            for (std::uint32_t i = 0; i < shader::nv2a::TextureStages; i++)
            {
                vertexKey.TextureMatrices |= static_cast<std::uint8_t>((m_Kelvin.value(SetTextureMatrixEnable + i * 4) != 0) << i);
            }
        }
        const std::uint16_t inputs = shader::nv2a::vertexShaderInputs(vertexKey);

        // The vertices.
        render::DrawCall call;
        call.Pipeline.PrimitiveTopology = *topology;
        std::uint32_t first = 0;
        std::uint32_t last = 0;
        bool indexed = needsRewrite(m_Primitive);
        m_Sequence.clear();
        if (m_Source == VertexSource::Arrays)
        {
            if (!m_Elements.empty())
            {
                indexed = true;
                m_Sequence.assign(m_Elements.begin(), m_Elements.end());
            }
            else if (m_Ranges.size() == 1 && !indexed)
            {
                first = m_Ranges.front().First;
                last = first + m_Ranges.front().Count - 1;
            }
            else
            {
                indexed = true;
                for (const ArrayRange& range : m_Ranges)
                {
                    for (std::uint32_t i = 0; i < range.Count; i++)
                    {
                        m_Sequence.push_back(range.First + i);
                    }
                }
            }
            if (indexed)
            {
                if (m_Sequence.empty())
                {
                    return;
                }
                const auto [lowest, highest] = std::ranges::minmax_element(m_Sequence);
                first = *lowest;
                last = *highest;
            }
            for (std::uint32_t attribute = 0; attribute < Attributes; attribute++)
            {
                const AttributeLayout layout = attributeLayout(m_Kelvin, attribute);
                if (!layout.Enabled || !(inputs >> attribute & 1))
                {
                    continue;
                }
                const bjit::Address start = layout.Address + first * layout.Stride;
                const std::size_t bytes = std::size_t{ last - first } * layout.Stride + layout.ReadBytes;
                const std::byte* data = physical(start, bytes);
                if (!data)
                {
                    continue;
                }
                const std::uint8_t binding = call.Pipeline.BindingCount++;
                call.Pipeline.Bindings[binding] = { layout.Stride };
                call.Pipeline.Attributes[call.Pipeline.AttributeCount++] = { static_cast<std::uint8_t>(attribute), binding, layout.Format, 0 };
                call.Vertices[binding] = { data, bytes };
                vertexKey.ArrayInputs |= static_cast<std::uint16_t>(1u << attribute);
                vertexKey.Decode[attribute] = layout.Decode;
            }
            call.Count = last - first + 1;
        }
        else if (m_Source == VertexSource::Inline)
        {
            // Each enabled attribute in order, packed.
            std::array<std::uint32_t, Attributes> offsets{};
            std::array<AttributeLayout, Attributes> layouts{};
            std::uint32_t stride = 0;
            for (std::uint32_t attribute = 0; attribute < Attributes; attribute++)
            {
                layouts[attribute] = attributeLayout(m_Kelvin, attribute);
                if (layouts[attribute].Enabled)
                {
                    offsets[attribute] = stride;
                    stride += layouts[attribute].Bytes;
                }
            }
            if (stride == 0)
            {
                return;
            }
            const std::uint32_t vertices = static_cast<std::uint32_t>(m_InlineWords.size() * 4 / stride);
            // A word past the end, for attributes read wider than they are.
            m_InlineWords.push_back(0);
            for (std::uint32_t attribute = 0; attribute < Attributes; attribute++)
            {
                if (layouts[attribute].Enabled && (inputs >> attribute & 1))
                {
                    call.Pipeline.Attributes[call.Pipeline.AttributeCount++] = { static_cast<std::uint8_t>(attribute), 0, layouts[attribute].Format, offsets[attribute] };
                    vertexKey.ArrayInputs |= static_cast<std::uint16_t>(1u << attribute);
                    vertexKey.Decode[attribute] = layouts[attribute].Decode;
                }
            }
            call.Pipeline.BindingCount = 1;
            call.Pipeline.Bindings[0] = { stride };
            call.Vertices[0] = std::as_bytes(std::span(m_InlineWords));
            call.Count = vertices;
        }
        else
        {
            for (std::uint32_t attribute = 0; attribute < Attributes; attribute++)
            {
                if (inputs >> attribute & 1)
                {
                    call.Pipeline.Attributes[call.Pipeline.AttributeCount++] = {
                        static_cast<std::uint8_t>(attribute), 0, { render::VertexComponent::Float32, 4 }, attribute * static_cast<std::uint32_t>(sizeof(Kelvin::Vector))
                    };
                }
            }
            vertexKey.ArrayInputs = inputs;
            call.Pipeline.BindingCount = 1;
            call.Pipeline.Bindings[0] = { s_ImmediateStride };
            call.Vertices[0] = std::as_bytes(std::span(m_ImmediateVertices));
            call.Count = static_cast<std::uint32_t>(m_ImmediateVertices.size() / Attributes);
        }
        if (call.Count == 0)
        {
            return;
        }
        if (indexed)
        {
            if (m_Sequence.empty())
            {
                for (std::uint32_t i = 0; i < call.Count; i++)
                {
                    m_Sequence.push_back(first + i);
                }
            }
            rewritePrimitive(m_Primitive, m_Sequence, m_Indices);
            for (std::uint32_t& index : m_Indices)
            {
                index -= first;
            }
            call.Indices = std::as_bytes(std::span(m_Indices));
            call.WideIndices = true;
            call.Count = static_cast<std::uint32_t>(m_Indices.size());
            if (call.Count == 0)
            {
                return;
            }
        }

        // Shaders, textures, state and uniforms.
        FragmentShaderKey fragmentKey = this->fragmentKey();
        bindTextures(call, fragmentKey, m_FragmentConstants);
        call.Pipeline.VertexShader = m_Shaders.vertexShader(vertexKey);
        call.Pipeline.FragmentShader = m_Shaders.fragmentShader(fragmentKey);
        if (!call.Pipeline.VertexShader || !call.Pipeline.FragmentShader)
        {
            return;
        }
        fillState(call);
        const std::uint64_t version = mix(m_Kelvin.vertexUniformGeneration(), m_PassGeneration);
        if (version != m_VertexConstantsVersion)
        {
            fillVertexConstants(m_VertexConstants);
            m_VertexConstantsVersion = version;
        }
        call.VertexUniforms = { std::as_bytes(std::span(&m_VertexConstants, 1)), version };
        fillFragmentConstants(m_FragmentConstants);
        call.FragmentUniforms = { std::as_bytes(std::span(&m_FragmentConstants, 1)), 0 };
        m_Renderer.draw(call);
    }
}
