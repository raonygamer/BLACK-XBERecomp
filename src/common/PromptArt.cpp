#include "common/PromptUI.hpp"
#include <array>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace prompts
{
    namespace
    {
        ImFont* s_HUDFont = nullptr;
        using Rects = std::array<int, 3>;
        std::array<Rects, std::size(Icons)> s_Rectangles{};
        std::array<std::array<ImVec2, 3>, std::size(Icons)> s_ArtworkOffset{};

        const uint8_t* resource()
        {
            static const auto* s_Bytes = []
            {
                auto module = GetModuleHandleW(nullptr);
                auto resource = FindResourceW(module, L"PROMPTART", MAKEINTRESOURCEW(10));
                return static_cast<const uint8_t*>(LockResource(LoadResource(module, resource)));
            }();
            return s_Bytes;
        }
    }

    void readAlpha(const Icon& icon, int level, uint8_t* output, int stride)
    {
        int side = 32 << level;
        auto data = resource();
        if (!data)
        {
            for (int y = 0; y < side; ++y) std::memset(output + y * stride, 0, side);
            return;
        }
        auto cursor = data + icon.Offsets[level];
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

    ImFont* hudFont()
    {
        return s_HUDFont ? s_HUDFont : ImGui::GetFont();
    }

    void prepareUIAtlas()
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
                s_HUDFont = atlas->AddFontFromFileTTF(path.c_str(), 32);
        }
        atlas->TexDesiredWidth = 2048;
        for (auto& ids : s_Rectangles)
            for (int i = 0; i < 3; ++i) ids[i] = atlas->AddCustomRectRegular(32 << i, 32 << i);
        unsigned char* alpha;
        int width, height;
        atlas->GetTexDataAsAlpha8(&alpha, &width, &height);
        for (size_t i = 0; i < s_Rectangles.size(); ++i)
            for (int level = 0; level < 3; ++level)
            {
                auto* rect = atlas->GetCustomRectByIndex(s_Rectangles[i][level]);
                auto mask = alpha + rect->Y * width + rect->X;
                readAlpha(Icons[i], level, mask, width);
                const int side = 32 << level;
                int left = side, right = -1, top = side, bottom = -1;
                for (int y = 0; y < side; ++y)
                    for (int x = 0; x < side; ++x)
                        if (mask[y * width + x] >= 128)
                        {
                            left = std::min(left, x);
                            right = std::max(right, x);
                            top = std::min(top, y);
                            bottom = std::max(bottom, y);
                        }
                if (right >= left)
                    s_ArtworkOffset[i][level] = { .5f * (side - left - right - 1) / side, .5f * (side - top - bottom - 1) / side };
            }
    }

    void drawUIIcon(const Icon& icon, ImDrawList* list, ImVec2 at, float size, float opacity)
    {
        drawUIIcon(icon, list, at, { size, size }, opacity);
    }

    void drawUIIcon(const Icon& icon, ImDrawList* list, ImVec2 at, ImVec2 extent, float opacity)
    {
        auto* atlas = ImGui::GetIO().Fonts;
        const float size = std::max(extent.x, extent.y);
        int level = size <= 32 ? 0 : size <= 64 ? 1
                                                : 2;
        auto rect = atlas->GetCustomRectByIndex(s_Rectangles[&icon - Icons][level]);
        ImVec2 lo, hi;
        atlas->CalcCustomRectUV(rect, &lo, &hi);
        const auto offset = s_ArtworkOffset[&icon - Icons][level];
        at.x += extent.x * offset.x;
        at.y += extent.y * offset.y;
        list->AddImage(atlas->TexID, at, { at.x + extent.x, at.y + extent.y }, lo, hi, IM_COL32(255, 255, 255, int(opacity * 255.f)));
    }
}
