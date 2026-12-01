#include "common/prompt_ui.h"
#include <array>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace prompts
{
    namespace
    {
        ImFont* hud_font = nullptr;
        using Rects = std::array<int, 3>;
        std::array<Rects, std::size(icons)> rectangles{};
        const uint8_t* Resource()
        {
            static const auto* bytes = []
            {
                auto module = GetModuleHandleW(nullptr);
                auto resource = FindResourceW(module, L"PROMPTART", MAKEINTRESOURCEW(10));
                return static_cast<const uint8_t*>(LockResource(LoadResource(module, resource)));
            }();
            return bytes;
        }
    }

    void ReadAlpha(const Icon& icon, int level, uint8_t* output, int stride)
    {
        int side = 32 << level;
        auto data = Resource();
        if (!data)
        {
            for (int y = 0; y < side; ++y) std::memset(output + y * stride, 0, side);
            return;
        }
        auto cursor = data + icon.offsets[level];
        int count = 0;
        bool repeat = false;
        uint8_t value = 0;
        for (int y = 0; y < side; ++y)
        {
            for (int x = 0; x < side; ++x)
            {
                if (count == 0)
                {
                    auto tag = *cursor++;
                    repeat = tag & 128;
                    count = (tag & 127) + 1;
                    if (repeat)
                        value = *cursor++;
                }
                output[y * stride + x] = repeat ? value : *cursor++;
                --count;
            }
        }
    }

    ImFont* HudFont()
    {
        return hud_font ? hud_font : ImGui::GetFont();
    }

    void PrepareUiAtlas()
    {
        auto* atlas = ImGui::GetIO().Fonts;
        if (atlas->Fonts.empty())
            atlas->AddFontDefault();
        char windows[MAX_PATH];
        UINT length = GetWindowsDirectoryA(windows, MAX_PATH);
        if (length && length < MAX_PATH)
        {
            std::string path = std::string(windows) + "/Fonts/arialbd.ttf";
            if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES)
                hud_font = atlas->AddFontFromFileTTF(path.c_str(), 32);
        }
        atlas->TexDesiredWidth = 2048;
        for (auto& ids : rectangles)
            for (int i = 0; i < 3; ++i) ids[i] = atlas->AddCustomRectRegular(32 << i, 32 << i);
        unsigned char* alpha;
        int width, height;
        atlas->GetTexDataAsAlpha8(&alpha, &width, &height);
        for (size_t i = 0; i < rectangles.size(); ++i)
            for (int level = 0; level < 3; ++level)
            {
                auto* rect = atlas->GetCustomRectByIndex(rectangles[i][level]);
                ReadAlpha(icons[i], level, alpha + rect->Y * width + rect->X, width);
            }
    }
    void DrawUiIcon(const Icon& icon, ImDrawList* list, ImVec2 at, float size, float opacity)
    {
        auto* atlas = ImGui::GetIO().Fonts;
        int level = size <= 42 ? 0 : size <= 85 ? 1
                                                : 2;
        auto rect = atlas->GetCustomRectByIndex(rectangles[&icon - icons][level]);
        ImVec2 lo, hi;
        atlas->CalcCustomRectUV(rect, &lo, &hi);
        list->AddImage(atlas->TexID, at, { at.x + size, at.y + size }, lo, hi, IM_COL32(255, 255, 255, int(opacity * 255.f)));
    }
}
