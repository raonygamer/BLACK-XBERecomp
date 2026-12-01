#pragma once
#include "core/input.h"
#include <blackout/GamepadBindings.hpp>
#include <blackout/GamepadEffects.hpp>
#include <cstdint>

namespace controller
{
    using Prompt = blackout::ButtonPrompt;
    Prompt button(int action);
    Prompt physicalButton(int physical);
    void processButtons(int port, input::Pad& physical, bool gameplay);
    blackout::AimPressure readAimTrigger();
    const blackout::GamepadOutput& output();
    const char* deviceIcon();
    blackout::GamepadLayout layout();
    const blackout::GamepadHardware& hardware();
    void captureBinding(blackout::GamepadCapture& state, int action);
    using TriggerGauges = blackout::TriggerGauges;
    TriggerGauges update(bool playing);
}
