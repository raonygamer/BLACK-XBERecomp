#pragma once
#include "core/input.h"
#include <blackout/GamepadBindings.hpp>
#include <blackout/GamepadEffects.hpp>
#include <blackout/GamepadPrompts.hpp>
#include <cstdint>

namespace controller
{
    using Prompt = blackout::ButtonPrompt;
    Prompt physicalButton(int physical);
    blackout::GamepadDevice feedbackDevice(int port);
    const blackout::GamepadOutput& output();
    bool touchpadDevice(unsigned vendor, unsigned product);
    blackout::GamepadDevice activeDevice();
    const blackout::GamepadHardware& hardware();
    void poll();
}
