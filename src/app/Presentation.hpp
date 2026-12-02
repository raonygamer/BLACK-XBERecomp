#pragma once
#include <blackout/Presentation.hpp>

namespace app
{
    const blackout::Presentation& presentation();
    const blackout::PresentationTiming& presentationTiming();
    void recordFrameRate(float fps);
}
