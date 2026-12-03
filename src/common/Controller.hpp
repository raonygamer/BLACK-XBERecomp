#pragma once
#include "core/input.h"
#include <blackout/GamepadEffects.hpp>
#include <blackout/GamepadTransport.hpp>
#include <cstdint>

namespace controller
{
    blackout::GamepadPressures readActive();
    blackout::GamepadDevice feedbackDevice(int port);
    const blackout::GamepadOutput& output();
    bool describeDevice(unsigned vendor, unsigned product, blackout::GamepadModel& model);
    blackout::GamepadDevice activeDevice();
    void poll();
}
