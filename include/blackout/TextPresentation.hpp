#pragma once
#include <cstddef>
namespace blackout
{
    struct TextPresentation
    {
        using Write = void (*)(void*, const char*, std::size_t);
        void (*Caption)(const char*, std::size_t, bool, void*, Write);
    };
    inline constexpr char TextPresentationService[] = "ui.text.presentation.1";
}
