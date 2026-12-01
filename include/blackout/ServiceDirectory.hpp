#pragma once
#include <cstdint>

namespace blackout
{
    struct ServiceDirectory
    {
        using Visitor = void (*)(void*, const char*);
        std::uint64_t (*Revision)();
        void (*Visit)(const char*, void*, Visitor);

        std::uint64_t revision() const
        {
            return Revision();
        }
        // Names are valid during the callback. Acquire the service to access its interface.
        void visit(const char* prefix, void* context, Visitor visitor) const
        {
            Visit(prefix, context, visitor);
        }
    };
    inline constexpr char ServiceDirectoryService[] = "blackout.services.directory.1";
}
