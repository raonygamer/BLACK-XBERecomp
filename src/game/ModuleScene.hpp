#pragma once
#include <blackout/MenuFrame.hpp>
namespace game
{
    void FinalizeMenuLayout(X86Context& cpu, std::uint32_t root);
    void PlaceMenuFrame(X86Context& cpu, std::uint32_t main);
    void LayoutMenuFrame(X86Context& cpu, std::uint32_t main, const blackout::MenuRowLayout& rows = {});
    bool UpdateModuleScene(X86Context& cpu);
}
