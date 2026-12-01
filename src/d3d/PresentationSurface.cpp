#include "PresentationSurface.hpp"
#include <utility>

namespace gpu
{
    void PresentationSurface::exchange(Target& surface)
    {
        std::swap(surface.res, Alternate.res);
        std::swap(surface.state, Alternate.state);
        std::swap(surface.view, Alternate.view);
        std::swap(surface.w, Alternate.w);
        std::swap(surface.h, Alternate.h);
        std::swap(surface.fb, Alternate.fb);
        std::swap(surface.fb_state, Alternate.fb_state);
        Presenting = !Presenting;
    }
}
