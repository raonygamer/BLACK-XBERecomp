#pragma once
#include <blackout/MenuFont.hpp>

namespace game
{
    class FontMetrics
    {
    public:
        static std::uint32_t current(X86Context& cpu);
        static float measure(std::uint32_t font, const char* text);
        static const blackout::MenuFont& service();
    };
}
