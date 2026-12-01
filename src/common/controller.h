#pragma once
#include "core/input.h"
#include <blackout/GamepadBindings.hpp>
#include <blackout/GamepadEffects.hpp>
#include <cstdint>

namespace controller
{
    using Prompt = blackout::ButtonPrompt;
    Prompt Button(int action);
    Prompt PhysicalButton(int physical);
    void ProcessButtons(int port, input::Pad& physical, bool gameplay);
    blackout::AimPressure ReadAimTrigger();
    const blackout::GamepadOutput& Output();
    const char* DeviceIcon();
    blackout::GamepadLayout Layout();
    const blackout::GamepadHardware& Hardware();
    void CaptureBinding(blackout::GamepadCapture& state, int action);
    using TriggerGauges = blackout::TriggerGauges;
    TriggerGauges Update(bool playing);
}
