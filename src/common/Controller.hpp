#pragma once
#include "core/input.h"
#include <blackout/GamepadEffects.hpp>
#include <cstdint>

namespace controller
{
    int pressedButton();
    blackout::GamepadDevice feedbackDevice(int port);
    const blackout::GamepadOutput& output();
    bool touchpadDevice(unsigned vendor, unsigned product);
    blackout::GamepadDevice activeDevice();
    void poll();
}
