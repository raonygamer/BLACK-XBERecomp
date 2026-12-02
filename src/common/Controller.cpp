#include "common/Controller.hpp"
#include "ControllerSensors.hpp"

#include "common/MouseKeyboard.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <blackout/PresentationServices.hpp>
#include <cmath>

namespace controller
{
    namespace
    {
        using Family = blackout::GamepadFamily;
        using enum blackout::GamepadFamily;
        std::atomic<blackout::GamepadDevice> s_ActiveDevice{};
        std::atomic<SDL_JoystickID> s_ActiveID{ 0 };
        // Published by device enumeration. Polling a guest port needs no SDL calls.
        std::array<std::atomic<blackout::GamepadDevice>, 4> s_Devices{};
        int s_DevicePort{ -1 };
        bool SDLCALL deviceInput(void*, SDL_Event* event)
        {
            ControllerSensors::receive(*event);
            switch (event->type)
            {
            case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
            case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
            case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
                s_ActiveID = event->gtouchpad.which;
                input::touchpad(event->gtouchpad.which, event->gtouchpad.finger, event->type != SDL_EVENT_GAMEPAD_TOUCHPAD_UP);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                input::touchpadRemoved(event->gdevice.which);
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                if (event->gbutton.button == SDL_GAMEPAD_BUTTON_TOUCHPAD)
                    input::touchpad(event->gbutton.which, -1, event->gbutton.down);
                if (event->gbutton.down)
                    s_ActiveID = event->gbutton.which;
                break;
            }
            if (event->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs(int(event->gaxis.value)) > 16384)
                s_ActiveID = event->gaxis.which;
            return true;
        }
        SDL_Gamepad* activeGamepad()
        {
            if (auto id = s_ActiveID.load())
            {
                if (auto* pad = SDL_GetGamepadFromID(id))
                    return pad;
            }
            return SDL_GetGamepadFromPlayerIndex(0);
        }
    }

    blackout::GamepadLayout layout()
    {
        auto provider = mods::service<blackout::GamepadBindings>(blackout::GamepadBindingsService);
        return provider ? provider->layout() : blackout::GamepadLayout{};
    }
    static int pressedButton()
    {
        SDL_LockJoysticks();
        auto* pad = activeGamepad();
        constexpr SDL_GamepadButton buttons[] = {
            SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
            SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
            SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID,
            SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
            SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK,
            SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK
        };
        int pressed = -1;
        if (pad)
        {
            for (int i = 0; i < 16; ++i)
            {
                bool down = i == 6 || i == 7
                                ? SDL_GetGamepadAxis(pad, i == 6 ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8192
                                : SDL_GetGamepadButton(pad, buttons[i]);
                if (down)
                {
                    pressed = i;
                    break;
                }
            }
        }
        SDL_UnlockJoysticks();
        return pressed;
    }
    const blackout::GamepadHardware& hardware()
    {
        static constexpr blackout::GamepadHardware s_Hardware{ pressedButton, input::captureCancelled, physicalButton };
        return s_Hardware;
    }
    void captureBinding(blackout::GamepadCapture& state, int action)
    {
        if (auto provider = mods::service<blackout::GamepadBindings>(blackout::GamepadBindingsService))
            provider->capture(state, action);
        else
            state.Done = true;
    }
    void processButtons(int port, input::Pad& pad, bool gameplay)
    {
        auto mapping = mods::service<blackout::GamepadBindings>(blackout::GamepadBindingsService);
        auto effects = mods::service<blackout::GamepadEffects>(blackout::GamepadEffectsService);
        if (!mapping && !effects)
            return;
        const auto layout = mapping ? mapping->layout() : blackout::GamepadLayout{};
        if (effects && static_cast<unsigned>(port) < s_Devices.size())
        {
            const auto device = s_Devices[port].load(std::memory_order_relaxed);
            const bool active = pad.buttons || std::ranges::any_of(pad.analog, [](auto value)
            {
                return value != 0;
            });
            effects->filter({ port, device, pad.connected, active, gameplay, layout.Keys }, pad.analog[6], pad.analog[7]);
        }
        if (mapping && pad.connected && gameplay)
            mapping->remap(layout, pad.analog, pad.buttons);
    }
    blackout::AimPressure readAimTrigger()
    {
        auto provider = mods::service<blackout::GamepadEffects>(blackout::GamepadEffectsService);
        return provider ? provider->aim() : blackout::AimPressure{};
    }
    const blackout::GamepadOutput& output()
    {
        static constexpr blackout::GamepadOutput s_Hardware{
            [](std::uint32_t id, const char* key) -> std::int64_t
        {
            if (!id || !key || !SDL_WasInit(SDL_INIT_GAMEPAD))
                return 0;
            SDL_LockJoysticks();
            auto* pad = SDL_GetGamepadFromID(id);
            auto value = pad ? SDL_GetNumberProperty(SDL_GetJoystickProperties(SDL_GetGamepadJoystick(pad)), key, 0) : 0;
            SDL_UnlockJoysticks();
            return value;
        },
            [](std::uint32_t id, const std::uint8_t* data, std::size_t size)
        {
            if (!id || !data || !size || size > INT_MAX || !SDL_WasInit(SDL_INIT_GAMEPAD))
                return false;
            SDL_LockJoysticks();
            auto* pad = SDL_GetGamepadFromID(id);
            bool sent = pad && SDL_SendGamepadEffect(pad, data, int(size));
            SDL_UnlockJoysticks();
            return sent;
        }
        };
        return s_Hardware;
    }
    Prompt button(int action)
    {
        auto artwork = mods::service<blackout::GamepadPrompts>(blackout::GamepadPromptsService);
        return artwork ? artwork->action(action) : Prompt{ "", "" };
    }
    Prompt physicalButton(int i)
    {
        auto artwork = mods::service<blackout::GamepadPrompts>(blackout::GamepadPromptsService);
        return artwork ? artwork->physical(i) : Prompt{ "", "" };
    }

    bool touchpadDevice(unsigned vendor, unsigned product)
    {
        bool found = false;
        int count{};
        auto ids = SDL_GetGamepads(&count);
        for (int i = 0; ids && i < count; ++i)
        {
            const auto type = SDL_GetGamepadTypeForID(ids[i]);
            if ((type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5) && vendor == SDL_GetGamepadVendorForID(ids[i]) && product == SDL_GetGamepadProductForID(ids[i]))
                found = true;
        }
        SDL_free(ids);
        return found;
    }

    blackout::GamepadDevice activeDevice()
    {
        return s_ActiveDevice.load(std::memory_order_relaxed);
    }
    TriggerGauges update(bool playing)
    {
        static const bool s_Watching = SDL_AddEventWatch(deviceInput, nullptr);
        if (s_Watching)
            ControllerSensors::update();
        SDL_LockJoysticks();
        auto* pad = activeGamepad();
        Family type = Generic;
        switch (pad ? SDL_GetGamepadType(pad) : SDL_GAMEPAD_TYPE_UNKNOWN)
        {
        case SDL_GAMEPAD_TYPE_PS5:
            type = DualSense;
            break;
        case SDL_GAMEPAD_TYPE_PS3:
        case SDL_GAMEPAD_TYPE_PS4:
            type = PlayStation;
            break;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
            type = Nintendo;
            break;
        case SDL_GAMEPAD_TYPE_XBOX360:
        case SDL_GAMEPAD_TYPE_XBOXONE:
            type = Xbox;
            break;
        default:
            break;
        }
        const blackout::GamepadDevice device{ pad ? SDL_GetGamepadID(pad) : 0, type };
        s_ActiveDevice.store(device, std::memory_order_relaxed);
        const int port = pad ? SDL_GetGamepadPlayerIndex(pad) : -1;
        if (port != s_DevicePort && static_cast<unsigned>(s_DevicePort) < s_Devices.size())
            s_Devices[s_DevicePort].store({}, std::memory_order_relaxed);
        if (static_cast<unsigned>(port) < s_Devices.size())
            s_Devices[port].store(device, std::memory_order_relaxed);
        s_DevicePort = port;
        SDL_UnlockJoysticks();
        auto provider = mods::service<blackout::GamepadEffects>(blackout::GamepadEffectsService);
        return provider ? provider->update(device, layout().Keys, playing) : TriggerGauges{};
    }
}
