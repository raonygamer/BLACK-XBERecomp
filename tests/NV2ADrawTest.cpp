#include "Check.hpp"

#include "nv2a/PrimitiveAssembly.hpp"
#include "nv2a/TextureFormat.hpp"

#include <cstring>
#include <vector>

namespace blackout::tests
{
    namespace
    {
        const TestCase s_Swizzle("Swizzled textures unswizzle in Morton order", []
        {
            const nv2a::SwizzleMasks square = nv2a::swizzleMasks(4, 4, 1);
            BLACKOUT_CHECK(square.X == 0x5 && square.Y == 0xA && square.Z == 0);
            // Wider than high: the extra width's bits follow the interleaved ones.
            const nv2a::SwizzleMasks wide = nv2a::swizzleMasks(8, 2, 1);
            BLACKOUT_CHECK(wide.X == 0xD && wide.Y == 0x2);

            // A 4 by 4 A8R8G8B8 texture whose texels hold their Morton offset.
            std::vector<std::uint32_t> swizzled(16);
            for (std::uint32_t i = 0; i < 16; i++)
            {
                swizzled[i] = i;
            }
            std::vector<std::uint32_t> out;
            const auto info = nv2a::textureFormatInfo(0x06);
            BLACKOUT_CHECK(info.has_value());
            nv2a::decodeLevel(*info, std::as_bytes(std::span(swizzled)), 4, 4, 1, 0, {}, out);
            // (1, 0) is offset 1, (0, 1) offset 2, (3, 3) offset 15.
            BLACKOUT_CHECK(out[1] == 1 && out[4] == 2 && out[15] == 15 && out[2] == 4);
        });

        const TestCase s_Formats("Texel formats convert to blue-first 8-bit channels", []
        {
            const std::uint16_t texel = 0xF800; // R5G6B5 red
            std::vector<std::uint32_t> out;
            nv2a::decodeLevel(*nv2a::textureFormatInfo(0x11), std::as_bytes(std::span(&texel, 1)), 1, 1, 1, 2, {}, out);
            BLACKOUT_CHECK(out[0] == 0xFFFF0000);
            const std::uint8_t index = 2;
            const std::uint32_t palette[3] = { 0, 0, 0x80123456 };
            nv2a::decodeLevel(*nv2a::textureFormatInfo(0x0B), std::as_bytes(std::span(&index, 1)), 1, 1, 1, 0, palette, out);
            BLACKOUT_CHECK(out[0] == 0x80123456);
        });

        const TestCase s_DXT1("DXT1 blocks decode", []
        {
            // Color 0 white, color 1 black, every texel index 1 but the first, which is 0.
            const std::uint8_t block[8] = { 0xFF, 0xFF, 0x00, 0x00, 0x54, 0x55, 0x55, 0x55 };
            std::vector<std::uint32_t> out;
            nv2a::decodeLevel(*nv2a::textureFormatInfo(0x0C), std::as_bytes(std::span(block)), 4, 4, 1, 0, {}, out);
            BLACKOUT_CHECK(out[0] == 0xFFFFFFFF && out[1] == 0xFF000000 && out[15] == 0xFF000000);
        });

        const TestCase s_Primitives("Quads, quad strips and line loops are rewritten", []
        {
            std::vector<std::uint32_t> out;
            const std::vector<std::uint32_t> quad = { 0, 1, 2, 3, 4 };
            nv2a::rewritePrimitive(nv2a::Primitive::Quads, quad, out);
            BLACKOUT_CHECK((out == std::vector<std::uint32_t>{ 0, 1, 2, 0, 2, 3 }));
            const std::vector<std::uint32_t> strip = { 0, 1, 2, 3, 4, 5 };
            nv2a::rewritePrimitive(nv2a::Primitive::QuadStrip, strip, out);
            BLACKOUT_CHECK((out == std::vector<std::uint32_t>{ 0, 1, 3, 0, 3, 2, 2, 3, 5, 2, 5, 4 }));
            nv2a::rewritePrimitive(nv2a::Primitive::LineLoop, std::vector<std::uint32_t>{ 7, 8, 9 }, out);
            BLACKOUT_CHECK((out == std::vector<std::uint32_t>{ 7, 8, 9, 7 }));
            BLACKOUT_CHECK(nv2a::topologyOf(nv2a::Primitive::Polygon) == render::Topology::TriangleFan);
        });
    }
}
