#pragma once
#include <cstdint>

namespace blackout
{
    // Borrowed handles for one live native Flash text field. Rebind after a page change.
    struct FlashText
    {
        std::uint32_t Buffer{}, FieldData{};
        explicit operator bool() const
        {
            return Buffer && FieldData;
        }
    };
}
