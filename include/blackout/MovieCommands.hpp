#pragma once
namespace blackout
{
    struct MovieCommands
    {
        bool (*SkipPressed)();
        bool skipPressed() const
        {
            return SkipPressed();
        }
    };
    inline constexpr char MovieCommandsService[] = "movie.commands.1";
}
