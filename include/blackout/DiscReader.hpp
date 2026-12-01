#pragma once
#include <cstdint>
namespace blackout
{
    struct DiscReader
    {
        using Visitor = bool (*)(void*, const std::uint8_t*, std::uint32_t);
        // The byte span is valid only during the synchronous visit.
        bool (*Visit)(const char*, std::uint32_t, void*, Visitor);
        bool visit(const char* path, std::uint32_t maxBytes, void* context, Visitor visitor) const
        {
            return Visit(path, maxBytes, context, visitor);
        }
    };
    inline constexpr char DiscReaderService[] = "game.disc.reader.1";
}
