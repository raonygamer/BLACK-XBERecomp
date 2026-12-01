#pragma once
#include <blackout/MenuFrame.hpp>
namespace game
{
    void finalizeMenuLayout(X86Context& cpu, std::uint32_t root);
    void placeMenuFrame(X86Context& cpu, std::uint32_t main);
    void layoutMenuFrame(X86Context& cpu, std::uint32_t main, const blackout::MenuRowLayout& rows = {});
    bool updateModuleScene(X86Context& cpu);
}
