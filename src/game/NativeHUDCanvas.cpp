#include "game/HUDLayers.hpp"
#include <algorithm>
#include <bit>
#include <cstring>

#include "app/app.h"
#include "common/Aspect.hpp"
#include "game/Layout.hpp"
#include "xdk/hle.h"
#include "xdk/layout.h"
#include <blackout/HUDLayer.hpp>

using namespace kernel;
using namespace layout;

namespace
{

    // the game's 2D layer: Text(font, wide text, x, y, size, rgba floats), viewport pixels from the top left
    constexpr uint32_t s_Begin = 0xD99A0;
    constexpr uint32_t s_Text = 0xD9600;
    constexpr uint32_t s_Flush = 0xD4C50;
    constexpr uint32_t s_End = 0xD3740;
    constexpr uint32_t s_ApplyStates = 0x29EF0;
    constexpr uint32_t s_Quads = 0x2F3710;
    constexpr uint32_t s_Texture = 0x56EF30;
    constexpr uint32_t s_Font = 0x2F433C; // the small font

    struct View
    {
        float Unit;   // viewport pixels per line of a 480 frame
        float Narrow; // a wide frame is shown stretched: glyphs are drawn narrower by as much
    };

    // the glyph 0xD9600 draws for a code
    uint32_t glyph(uint32_t font, uint16_t code)
    {
        uint32_t glyph = R32(font + s_FontGlyphs + (code & 0x7F) * 4);
        uint32_t last = R32(font + s_FontLastGlyph);
        while (G<uint16_t>(glyph + s_GlyphCode) != code && glyph != last) glyph += s_GlyphSize;
        return glyph;
    }

    // in lines of a 480 frame, at kSize
    float textWidth(uint32_t font, const char* text, float size)
    {
        float advance = 0;
        for (const char* c = text; *c; c++) advance += G<float>(glyph(font, uint8_t(*c)) + s_GlyphAdvance);
        return advance * G<float>(font + s_FontScale) * size;
    }

    struct TextColour
    {
        float Red, Green, Blue;
    };

    // x and y in lines of a 480 frame from the output's top left
    void drawText(X86Context& ctx, uint32_t font, const View& view, const char* text, float x, float y, bool shadow, float size, TextColour ink, float alpha)
    {
        static const uint32_t s_Block = mem::AllocSystem(0x210);
        uint32_t colour = s_Block;
        uint32_t chars = s_Block + 0x10;
        int n = std::min(int(std::strlen(text)), 255);
        for (int i = 0; i <= n; i++) G<uint16_t>(chars + i * 2) = i < n ? uint8_t(text[i]) : 0;
        for (int s = shadow; s >= 0; s--)
        {
            G<float>(colour) = s ? 0 : ink.Red;
            G<float>(colour + 4) = s ? 0 : ink.Green;
            G<float>(colour + 8) = s ? 0 : ink.Blue;
            G<float>(colour + 12) = alpha;
            float px = (x + s) * view.Unit * view.Narrow;
            float py = (y + s) * view.Unit;
            CallGuest(ctx, s_Text, { font, chars, std::bit_cast<uint32_t>(px), std::bit_cast<uint32_t>(py), std::bit_cast<uint32_t>(size * view.Unit), colour });
        }
    }

    // Native solid-rectangle callback. Its argument holds viewport x, y, width, height and RGBA.
    void drawRectangle(X86Context& ctx, const View& view, float x, float y, float width, float height, float grey, float alpha)
    {
        static const uint32_t s_Rect = mem::AllocSystem(8 * sizeof(float));
        G<float>(s_Rect) = x * view.Unit * view.Narrow;
        G<float>(s_Rect + 4) = y * view.Unit;
        G<float>(s_Rect + 8) = width * view.Unit * view.Narrow;
        G<float>(s_Rect + 12) = height * view.Unit;
        for (unsigned i = 0; i < 3; ++i) G<float>(s_Rect + 16 + 4 * i) = grey;
        G<float>(s_Rect + 28) = alpha;
        CallGuest(ctx, 0xD71A0, { s_Rect });
    }

    struct NativeCanvas
    {
        X86Context& CPU;
        uint32_t Font;
        View Frame;
    };

    float measureHUDText(void* context, const char* text, float size)
    {
        const auto& canvas = *static_cast<NativeCanvas*>(context);
        return textWidth(canvas.Font, text, size) / canvas.Frame.Narrow;
    }

    void drawHUDText(void* context, const char* text, float x, float y, float size, float grey, float alpha)
    {
        auto& canvas = *static_cast<NativeCanvas*>(context);
        drawText(canvas.CPU, canvas.Font, canvas.Frame, text, x, y, true, size, { grey, grey, grey }, alpha);
    }

    void drawHUDRect(void* context, float x, float y, float width, float height, float grey, float alpha)
    {
        auto& canvas = *static_cast<NativeCanvas*>(context);
        drawRectangle(canvas.CPU, canvas.Frame, x, y, width, height, grey, alpha);
    }

    void drawPlainText(void* context, const char* text, float x, float y, float size, float grey, float alpha)
    {
        auto& canvas = *static_cast<NativeCanvas*>(context);
        drawText(canvas.CPU, canvas.Font, canvas.Frame, text, x, y, false, size, { grey, grey, grey }, alpha);
    }
}

// D3DVIEWPORT8
constexpr uint32_t s_ViewportWidth = 8;
constexpr uint32_t s_ViewportHeight = 12;

// the back buffer is the target here, the frame is shown next
void DrawOverlay(X86Context& ctx, uint8_t*)
{
    uint32_t font = R32(s_Font);
    uint32_t viewport = SYM(D3D_Device) + XDK_CDevice_Viewport;
    float w = float(R32(viewport + s_ViewportWidth));
    float h = float(R32(viewport + s_ViewportHeight));
    if (!font || !(h > 0 && w > 0))
        return;
    thread_local game::HUDLayers s_Layers;
    auto layers = s_Layers.visible();
    if (layers.empty())
        return;
    View view{ h / 480, w / h / game::aspect() };
    float& width = G<float>(font + s_FontScale);
    float game_width = width;
    float output_width = game::aspect() * 480;
    CallGuest(ctx, s_Begin, {});
    width = game_width * view.Narrow;
    NativeCanvas canvas{ ctx, font, view };
    const blackout::HUDCanvas drawing{ &canvas, output_width, measureHUDText, drawHUDText, drawHUDRect, drawPlainText };
    for (const auto& layer : layers)
        layer->draw(drawing);
    s_Layers.finish();
    width = game_width;
    if (R32(s_Quads))
        CallGuest(ctx, s_Flush, {});
    CallGuest(ctx, s_End, {});
    W32(s_Texture, 0);
    CallGuest(ctx, s_ApplyStates, {});
}
