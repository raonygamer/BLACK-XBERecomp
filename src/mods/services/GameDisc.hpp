#pragma once
#include <blackout/DiscDirectory.hpp>
#include <blackout/DiscFiles.hpp>
#include <blackout/DiscReader.hpp>

namespace mods
{
    class GameDisc
    {
    public:
        static const blackout::DiscReader& reader();
        static bool contains(const char* relativePath);
        static const blackout::DiscFiles& service();
        static const blackout::DiscDirectory& directory();
    };
}
