#pragma once

namespace blackout
{
    // Lowercase SHA-1 hex digests, valid for the process lifetime once the game is selected.
    struct GameImage
    {
        char SourceSHA1[41];    // Executable supplied by the player.
        char GuestSHA1[41];     // Executable passed to the guest loader after regional conversion.
        const char* TargetSHA1; // Executable used to build the host.
    };

    inline constexpr char GameImageService[] = "game.image.1";
}
