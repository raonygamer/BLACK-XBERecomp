#pragma once

#include <array>
#include <string>
#include <vector>

namespace subtitles {

struct Word {
    int start, end;
    std::string text;
};
struct Cue {
    int start, end;
    std::vector<Word> words;
};
struct Caption {
    const Cue* cue{};
    const std::string* speaker{};
    int elapsed{};
};
std::array<Caption, 2> Current();

}  // namespace subtitles

struct X86Context;
namespace subtitles {
struct Provider {
    std::array<Caption, 2> (*current)();
    void (*mission)(X86Context&, uint8_t*);
    void (*enemy)(X86Context&, uint8_t*);
    void (*stop)(X86Context&, uint8_t*);
};
}
