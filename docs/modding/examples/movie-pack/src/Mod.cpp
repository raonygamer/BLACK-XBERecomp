#include <blackout/ModAPI.hpp>
#include <blackout/MovieFolder.hpp>

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char* directory)
{
    // false, and a failed mod in the menu, while assets/videos holds no MP4
    return blackout::compatible(api) && blackout::MovieFolder::publish(*api, directory);
}
