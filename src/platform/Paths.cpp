#include "platform/Paths.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

#include <system_error>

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

    std::filesystem::path cacheDirectory()
    {
        std::filesystem::path base;
        if (char* preferences = SDL_GetPrefPath("", "blackout"))
        {
            base = std::filesystem::path(reinterpret_cast<const char8_t*>(preferences));
            SDL_free(preferences);
        }
        else
        {
            base = executableDirectory();
        }
        const std::filesystem::path cache = base / "cache";
        std::error_code error;
        std::filesystem::create_directories(cache, error);
        return error ? std::filesystem::path() : cache;
    }
}
