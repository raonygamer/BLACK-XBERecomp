#pragma once

#include <cstdint>

// Methods of the NV2A's 3D class, Kelvin (NV097): offsets into its method space, as the
// XDK's Direct3D library writes them into the push buffer. Names follow xemu's
// nv2a_regs.h, without the NV097_ prefix.
namespace blackout::nv2a::kelvin
{
    constexpr std::uint32_t MethodSpace = 0x2000;

    constexpr std::uint32_t NoOperation = 0x0100;

    // Surfaces: the clip rectangle's x and width, y and height (16 bits each); the
    // formats; the pitches (color low, zeta high); the offsets into their DMA contexts.
    constexpr std::uint32_t SetSurfaceClipHorizontal = 0x0200;
    constexpr std::uint32_t SetSurfaceClipVertical = 0x0204;
    constexpr std::uint32_t SetSurfaceFormat = 0x0208;
    constexpr std::uint32_t SetSurfacePitch = 0x020C;
    constexpr std::uint32_t SetSurfaceColorOffset = 0x0210;
    constexpr std::uint32_t SetSurfaceZetaOffset = 0x0214;

    // Register combiners.
    constexpr std::uint32_t SetCombinerAlphaInput = 0x0260;
    constexpr std::uint32_t SetCombinerSpecularFogCW0 = 0x0288;
    constexpr std::uint32_t SetCombinerSpecularFogCW1 = 0x028C;
    constexpr std::uint32_t SetCombinerFactor0 = 0x0A60;
    constexpr std::uint32_t SetCombinerFactor1 = 0x0A80;
    constexpr std::uint32_t SetCombinerAlphaOutput = 0x0AA0;
    constexpr std::uint32_t SetCombinerColorInput = 0x0AC0;
    constexpr std::uint32_t SetSpecularFogFactor = 0x1E20;
    constexpr std::uint32_t SetCombinerColorOutput = 0x1E40;
    constexpr std::uint32_t SetCombinerControl = 0x1E60;
    constexpr std::uint32_t SetShaderStageProgram = 0x1E70;
    constexpr std::uint32_t SetDotRGBMapping = 0x1E74;
    constexpr std::uint32_t SetShaderOtherStageInput = 0x1E78;
    constexpr std::uint32_t SetShaderClipPlaneMode = 0x17F8;

    // Fog.
    constexpr std::uint32_t SetFogMode = 0x029C;
    constexpr std::uint32_t SetFogGenMode = 0x02A0;
    constexpr std::uint32_t SetFogEnable = 0x02A4;
    constexpr std::uint32_t SetFogColor = 0x02A8;
    // Three floats: bias, scale and an unused third.
    constexpr std::uint32_t SetFogParams = 0x09C0;
    constexpr std::uint32_t SetFogPlane = 0x09D0;

    // Fragment tests, blending and rasterization.
    constexpr std::uint32_t SetAlphaTestEnable = 0x0300;
    constexpr std::uint32_t SetBlendEnable = 0x0304;
    constexpr std::uint32_t SetCullFaceEnable = 0x0308;
    constexpr std::uint32_t SetDepthTestEnable = 0x030C;
    constexpr std::uint32_t SetLightingEnable = 0x0314;
    constexpr std::uint32_t SetStencilTestEnable = 0x032C;
    constexpr std::uint32_t SetPolyOffsetFillEnable = 0x0338;
    constexpr std::uint32_t SetAlphaFunc = 0x033C;
    constexpr std::uint32_t SetAlphaRef = 0x0340;
    constexpr std::uint32_t SetBlendFuncSFactor = 0x0344;
    constexpr std::uint32_t SetBlendFuncDFactor = 0x0348;
    constexpr std::uint32_t SetBlendColor = 0x034C;
    constexpr std::uint32_t SetBlendEquation = 0x0350;
    constexpr std::uint32_t SetDepthFunc = 0x0354;
    constexpr std::uint32_t SetColorMask = 0x0358;
    constexpr std::uint32_t SetDepthMask = 0x035C;
    constexpr std::uint32_t SetStencilMask = 0x0360;
    constexpr std::uint32_t SetStencilFunc = 0x0364;
    constexpr std::uint32_t SetStencilFuncRef = 0x0368;
    constexpr std::uint32_t SetStencilFuncMask = 0x036C;
    constexpr std::uint32_t SetStencilOpFail = 0x0370;
    constexpr std::uint32_t SetStencilOpZFail = 0x0374;
    constexpr std::uint32_t SetStencilOpZPass = 0x0378;
    constexpr std::uint32_t SetShadeMode = 0x037C;
    constexpr std::uint32_t SetPolygonOffsetScaleFactor = 0x0384;
    constexpr std::uint32_t SetPolygonOffsetBias = 0x0388;
    constexpr std::uint32_t SetClipMin = 0x0394;
    constexpr std::uint32_t SetClipMax = 0x0398;
    constexpr std::uint32_t SetCullFace = 0x039C;
    constexpr std::uint32_t SetFrontFace = 0x03A0;
    constexpr std::uint32_t SetTwoSideLightEnable = 0x17C4;

    // The fixed-function matrices, 16 floats each, row by row.
    constexpr std::uint32_t SetTextureMatrixEnable = 0x0420;
    constexpr std::uint32_t SetProjectionMatrix = 0x0440;
    // Four model view matrices, then their four inverses.
    constexpr std::uint32_t SetModelViewMatrix = 0x0480;
    constexpr std::uint32_t SetInverseModelViewMatrix = 0x0580;
    constexpr std::uint32_t SetCompositeMatrix = 0x0680;
    // One per texture stage.
    constexpr std::uint32_t SetTextureMatrix = 0x06C0;
    constexpr std::uint32_t SetViewportOffset = 0x0A20;
    constexpr std::uint32_t SetViewportScale = 0x0AF0;

    // 32 words: one vertex program instruction each four, stored at the load slot, which
    // then advances.
    constexpr std::uint32_t SetTransformProgram = 0x0B00;
    constexpr std::uint32_t SetTransformProgramWords = 32;
    // 32 words: one constant register each four, stored at the load slot, which then
    // advances.
    constexpr std::uint32_t SetTransformConstant = 0x0B80;
    constexpr std::uint32_t SetTransformConstantWords = 32;
    // Bits 0 and 1: 2 runs the vertex program, otherwise the fixed-function pipeline.
    constexpr std::uint32_t SetTransformExecutionMode = 0x1E94;
    // The program slot the next instruction loads into.
    constexpr std::uint32_t SetTransformProgramLoad = 0x1E9C;
    // The slot the program starts at.
    constexpr std::uint32_t SetTransformProgramStart = 0x1EA0;
    // The constant register the next constant loads into.
    constexpr std::uint32_t SetTransformConstantLoad = 0x1EA4;

    // Immediate vertices and inline attribute values.
    constexpr std::uint32_t SetVertex3F = 0x1500;
    constexpr std::uint32_t SetVertex4F = 0x1518;
    constexpr std::uint32_t SetDiffuseColor4UB = 0x156C;
    // Per attribute: two floats, two shorts in one word, four bytes in one word, four
    // shorts in two words, four floats.
    constexpr std::uint32_t SetVertexData2F = 0x1880;
    constexpr std::uint32_t SetVertexData2S = 0x1900;
    constexpr std::uint32_t SetVertexData4UB = 0x1940;
    constexpr std::uint32_t SetVertexData4S = 0x1980;
    constexpr std::uint32_t SetVertexData4F = 0x1A00;

    // Vertex arrays, per attribute: the offset into the DMA context bit 31 selects, and
    // the format: type in bits 0 to 3, components in 4 to 7 (0 disables the array),
    // stride in bytes from bit 8.
    constexpr std::uint32_t SetVertexDataArrayOffset = 0x1720;
    constexpr std::uint32_t SetVertexDataArrayFormat = 0x1760;

    // The primitive type, from 1 (points) to 10 (polygon), begins a primitive; 0 ends it.
    constexpr std::uint32_t SetBeginEnd = 0x17FC;
    // Two 16-bit indices a word, the first in the low half.
    constexpr std::uint32_t ArrayElement16 = 0x1800;
    constexpr std::uint32_t ArrayElement32 = 0x1808;
    // The first vertex in bits 0 to 23, the count less one in 24 to 31.
    constexpr std::uint32_t DrawArrays = 0x1810;
    // Vertices written whole, each enabled attribute in order.
    constexpr std::uint32_t InlineArray = 0x1818;

    // Clears: the zeta and color values, the parts to clear (depth bit 0, stencil bit 1,
    // color channels bits 4 to 7, which starts the clear), the rectangle as minimum and
    // maximum (inclusive) in 16 bits each.
    constexpr std::uint32_t SetZStencilClearValue = 0x1D8C;
    constexpr std::uint32_t SetColorClearValue = 0x1D90;
    constexpr std::uint32_t ClearSurface = 0x1D94;
    constexpr std::uint32_t SetClearRectHorizontal = 0x1D98;
    constexpr std::uint32_t SetClearRectVertical = 0x1D9C;

    // Texture stages, each TextureStride apart.
    constexpr std::uint32_t SetTextureOffset = 0x1B00;
    constexpr std::uint32_t SetTextureFormat = 0x1B04;
    constexpr std::uint32_t SetTextureAddress = 0x1B08;
    constexpr std::uint32_t SetTextureControl0 = 0x1B0C;
    constexpr std::uint32_t SetTextureControl1 = 0x1B10;
    constexpr std::uint32_t SetTextureFilter = 0x1B14;
    constexpr std::uint32_t SetTextureImageRect = 0x1B1C;
    constexpr std::uint32_t SetTexturePalette = 0x1B20;
    constexpr std::uint32_t SetTextureBorderColor = 0x1B24;
    constexpr std::uint32_t SetTextureBumpEnvMatrix = 0x1B28;
    constexpr std::uint32_t SetTextureBumpEnvScale = 0x1B38;
    constexpr std::uint32_t SetTextureBumpEnvOffset = 0x1B3C;
    constexpr std::uint32_t TextureStride = 0x40;

    // The vertex program's instruction slots and constant registers, and the attributes.
    constexpr std::uint32_t ProgramSlots = 136;
    constexpr std::uint32_t ConstantRegisters = 192;
    constexpr std::uint32_t Attributes = 16;

    // Where the fixed-function state lives among the constant registers (xemu's
    // NV_IGRAPH_XF_XFCTX_* layout).
    constexpr std::uint32_t CompositeMatrixRow = 0x00;
    constexpr std::uint32_t ProjectionMatrixRow = 0x04;
    constexpr std::uint32_t ModelViewMatrixRow = 0x08;
    constexpr std::uint32_t InverseModelViewMatrixRow = 0x0C;
    constexpr std::uint32_t FogPlaneRow = 0x39;
    constexpr std::uint32_t ViewportScaleRow = 0x3A;
    constexpr std::uint32_t ViewportOffsetRow = 0x3B;
    constexpr std::uint32_t TextureMatrixRow = 0x44;

    // Attributes the fixed-function names refer to.
    constexpr std::uint32_t PositionAttribute = 0;
    constexpr std::uint32_t DiffuseAttribute = 3;
}
