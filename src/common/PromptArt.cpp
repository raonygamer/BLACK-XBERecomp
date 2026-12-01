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
                readAlpha(Icons[i], level, alpha + rect->Y * width + rect->X, width);
            }
    }
    void drawUIIcon(const Icon& icon, ImDrawList* list, ImVec2 at, float size, float opacity)
    {
        auto* atlas = ImGui::GetIO().Fonts;
        int level = size <= 42 ? 0 : size <= 85 ? 1
                                                : 2;
        auto rect = atlas->GetCustomRectByIndex(s_Rectangles[&icon - Icons][level]);
        ImVec2 lo, hi;
        atlas->CalcCustomRectUV(rect, &lo, &hi);
        list->AddImage(atlas->TexID, at, { at.x + size, at.y + size }, lo, hi, IM_COL32(255, 255, 255, int(opacity * 255.f)));
    }
}
