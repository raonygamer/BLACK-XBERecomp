#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace subtitles
{

    struct Word
    {
        int Start, End;
        std::string Text;
    };
    struct Cue
    {
        int Start, End;
        std::vector<Word> Words;
    };
    struct Caption
    {
        const Cue* ActiveCue{};
        const std::string* Speaker{};
        int Elapsed{};
    };

} // namespace subtitles

struct X86Context;
namespace subtitles
{
    struct Provider
    {
        std::array<Caption, 2> (*Current)();
        void (*Mission)(X86Context&, uint8_t*);
        void (*Enemy)(X86Context&, uint8_t*);
        void (*Stop)(X86Context&, uint8_t*);
        void mission(X86Context& cpu, uint8_t* base) const
        {
            Mission(cpu, base);
        }
        void enemy(X86Context& cpu, uint8_t* base) const
        {
            Enemy(cpu, base);
        }
        void stop(X86Context& cpu, uint8_t* base) const
        {
            Stop(cpu, base);
        }
    };
}
