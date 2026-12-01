#pragma once
#include "gpu/ext.h"

namespace gpu
{
    // Both backing textures represent one guest surface. Its address, dirty tracking
    // and readback history stay with the guest surface when the render scale changes.
    struct PresentationSurface
    {
        Target Alternate;
        bool Presenting{};
        std::uint64_t RetryFrame{};
        void exchange(Target& surface);
    };
}
