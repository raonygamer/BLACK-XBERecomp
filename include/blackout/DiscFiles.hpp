#pragma once
namespace blackout
{
    // Paths are relative to the game disc root, on either an image or an extracted disc.
    struct DiscFiles
    {
        bool (*Contains)(const char* relativePath);
        bool contains(const char* relativePath) const
        {
            return Contains(relativePath);
        }
    };
    inline constexpr char DiscFilesService[] = "game.disc.files.1";
}
