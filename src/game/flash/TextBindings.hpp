#pragma once
#include <blackout/FlashText.hpp>
struct X86Context;

namespace game
{
    class TextBindings
    {
    public:
        static blackout::FlashText bind(X86Context& cpu, std::uint32_t clip, const char* originalVariable, const char* variable);
        static void write(blackout::FlashText field, const char* text);
        static std::uint32_t lookup(std::uint32_t id);
    };
}
