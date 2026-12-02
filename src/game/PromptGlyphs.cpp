// Inline prompt artwork in the game's 2D font renderer. Keep its pen, colour, shadow and batching.
#include "common/PromptArt.hpp"
#include "game/Layout.hpp"
#include <array>

using namespace kernel;
namespace
{
    const prompts::Icon* current(const X86Context& ctx)
    {
        return prompts::fromCode(G<uint16_t>(R32(ctx.ebp + 0x0c)));
    }
    // An ordinary font glyph supplies advance and baseline; only its texture region changes.
    uint32_t placeholder(uint32_t font)
    {
        uint32_t glyph = R32(font + layout::s_FontGlyphs + 'W' * 4);
        uint32_t last = R32(font + layout::s_FontLastGlyph);
        while (glyph && glyph != last && G<uint16_t>(glyph + layout::s_GlyphCode) != 'W') glyph += layout::s_GlyphSize;
        return glyph;
    }

    struct InkBox
    {
        int Left{ 64 }, Top{ 64 }, Right{}, Bottom{};
    };

    std::array<InkBox, std::size(prompts::Icons)> s_Ink;

    uint32_t atlas()
    {
        // 16 columns of 64-pixel cells in a 1024x1024 BGRA texture, Xbox Morton order.
        static_assert(std::size(prompts::Icons) <= 256);
        static uint32_t s_Atlas = []
        {
            uint32_t pixels = mem::AllocContiguous(1024 * 1024 * 4, 0, 0xffffffff, 4096);
            uint32_t header = mem::AllocSystem(32);
            if (!pixels || !header)
                return 0u;
            uint32_t interleave[1024]{};
            for (int i = 0; i < 1024; ++i)
                for (int bit = 0; bit < 10; ++bit) interleave[i] |= ((i >> bit) & 1) << (bit * 2);
            auto* dst = static_cast<uint32_t*>(HostPtr(pixels));
            std::fill_n(dst, 1024 * 1024, 0x00ffffff);
            uint8_t alpha[64 * 64];
            for (size_t i = 0; i < std::size(prompts::Icons); ++i)
            {
                prompts::readAlpha(prompts::Icons[i], 1, alpha, 64);
                for (int y = 0; y < 64; ++y)
                    for (int x = 0; x < 64; ++x)
                    {
                        if (alpha[y * 64 + x])
                        {
                            auto& ink = s_Ink[i];
                            ink.Left = std::min(ink.Left, x);
                            ink.Top = std::min(ink.Top, y);
                            ink.Right = std::max(ink.Right, x + 1);
                            ink.Bottom = std::max(ink.Bottom, y + 1);
                        }
                        dst[interleave[(i % 16) * 64 + x] | (interleave[(i / 16) * 64 + y] << 1)] =
                            (uint32_t(alpha[y * 64 + x]) << 24) | 0xffffff;
                    }
            }
            W32(header, 0x40001);
            W32(header + 4, mem::PhysicalFromVirtual(pixels));
            W32(header + 12, 0x0aa10620);
            return header;
        }();
        return s_Atlas;
    }
}
void PromptGlyphMetrics(X86Context& ctx, uint8_t*)
{
    if (current(ctx))
        if (auto glyph = placeholder(ctx.ebx))
            ctx.esi = glyph;
}
void PromptGlyphTexture(X86Context& ctx, uint8_t*)
{
    if (current(ctx))
        if (auto texture = atlas())
            ctx.edi = texture;
}
void PromptGlyphUV(X86Context& ctx, uint8_t*)
{
    auto icon = current(ctx);
    if (!icon || !atlas())
        return;
    int index = int(icon - prompts::Icons);
    float u = float((index % 16) * 64) / 1024;
    float v = float((index / 16) * 64) / 1024;
    G<float>(ctx.ebp - 0x98) = u;
    G<float>(ctx.ebp - 0x94) = v;
    G<float>(ctx.ebp - 0x90) = u + 64.0f / 1024;
    G<float>(ctx.ebp - 0x8c) = v + 64.0f / 1024;
}

// The pickup renderer caches two UV corners per glyph for its shadow and colour
// passes. Mark the completed quad in that cache, after all visibility tests.
void HudGlyphUV(X86Context& ctx, uint8_t*)
{
    auto icon = prompts::fromCode(G<uint16_t>(R32(ctx.ebp - 8)));
    if (icon && atlas())
        G<float>(ctx.ebx - 8) = -2.0f - float(icon - prompts::Icons);
}

bool DrawHudGlyphs(X86Context& ctx)
{
    constexpr uint32_t points = 0x2edb00, coords = 0x2eeae0;
    if (ctx.eax != points || R32(ctx.esp + 12) != coords || R32(ctx.esp) == 0xfffffff0)
        return false;
    uint32_t count = R32(ctx.esp + 8);
    uint32_t offset = R32(ctx.esp + 4);
    uint32_t font = R32(0x56ef30);
    auto draw = [&](uint32_t first, uint32_t length)
    {
        if (!length)
            return;
        X86Context call = ctx;
        call.eax = points + first * 16;
        CallGuest(call, 0xd6c00, { offset, length, coords + first * 16 });
    };
    auto bind = [&](uint32_t texture)
    {
        X86Context call = ctx;
        if (R32(0x2f3710))
            CallGuest(call, 0xd4c50, {});
        W32(0x56ef30, texture);
        CallGuest(call, 0x29ef0, {});
    };
    uint32_t cursor = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        auto& uv = G<std::array<float, 4>>(coords + i * 16);
        if (!(uv[0] <= -2 && uv[0] > -2 - float(std::size(prompts::Icons))))
            continue;
        unsigned index = unsigned(-2 - uv[0]);
        auto saved = uv;
        draw(cursor, i - cursor);
        bind(atlas());
        const auto& ink = s_Ink[index];
        const float width = float(ink.Right - ink.Left), height = float(ink.Bottom - ink.Top);
        const float u = float(index % 16 * 64), v = float(index / 16 * 64);
        uv = { (u + ink.Left) / 1024, (v + ink.Top) / 1024, (u + ink.Right) / 1024, (v + ink.Bottom) / 1024 };

        auto& xy = G<std::array<float, 4>>(points + i * 16);
        const auto original = xy;
        // Size the visible artwork against the native line, with the same centre
        // and pen advance for colour and shadow. Wide bindings keep their aspect.
        const float scale = (xy[3] - xy[1]) * 1.35f / std::max({ 1.f, width, height });
        const float halfWidth = width * scale * .5f, halfHeight = height * scale * .5f;
        const float x = (xy[0] + xy[2]) * .5f, y = (xy[1] + xy[3]) * .5f;
        xy = { x - halfWidth, y - halfHeight, x + halfWidth, y + halfHeight };
        draw(i, 1);
        xy = original;
        uv = saved;
        bind(font);
        cursor = i + 1;
    }
    if (!cursor)
        return false;
    draw(cursor, count - cursor);
    ctx.esp += 4;
    return true;
}
