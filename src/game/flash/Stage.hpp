#pragma once
#include <blackout/NativeStage.hpp>
namespace game
{
    class Stage
    {
    public:
        static const blackout::NativeStage& api();

    private:
        static void place(std::uint32_t clip, float x, float y, float scale);
    };
}
