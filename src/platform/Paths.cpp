#include "platform/Paths.hpp"

#include <SDL3/SDL_filesystem.h>

namespace blackout::platform
{
    std::filesystem::path executableDirectory()
    {
        // SDL keeps the string; it needs no initialization.
        if (const char* base = SDL_GetBasePath())
        {
            return std::filesystem::path(reinterpret_cast<const char8_t*>(base));
        }
        return std::filesystem::current_path();
    }
}
