#include "common/Controller.hpp"
#include "ControllerSensors.hpp"

#include "common/input/DeviceActivity.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <SDL3/SDL.h>
#include <array>
#include <atomic>
#include <blackout/PresentationServices.hpp>

namespace controller
{
    namespace
    {
        using Family = blackout::GamepadFamily;
        using enum blackout::GamepadFamily;
        std::atomic<blackout::GamepadDevice> s_ActiveDevice{};
        // Published by device enumeration. Polling a guest port needs no SDL calls.
        std::array<std::atomic<blackout::GamepadDevice>, 4> s_Devices{};
        int s_DevicePort{ -1 };

        void signal(unsigned device, blackout::GamepadSignal event, int value = 0)
        {
            if (auto activity = input::deviceActivity())
                activity->gamepad(device, event, value);
        }

        bool SDLCALL deviceInput(void*, SDL_Event* event)
        {
            ControllerSensors::receive(*event);
            using enum blackout::GamepadSignal;
            switch (event->type)
            {
            case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
            case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
            case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
                signal(event->gtouchpad.which, event->type == SDL_EVENT_GAMEPAD_TOUCHPAD_UP ? ReleaseTouch : Touch, event->gtouchpad.finger);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                signal(event->gdevice.which, Removed);
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                if (event->gbutton.button == SDL_GAMEPAD_BUTTON_TOUCHPAD)
                    signal(event->gbutton.which, event->gbutton.down ? Touch : ReleaseTouch, -1);
                else if (event->gbutton.down)
                    signal(event->gbutton.which, ButtonDown);
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                signal(event->gaxis.which, Axis, event->gaxis.value);
                break;
            }
            return true;
        }

        Family family(SDL_GamepadType type)
        {
            switch (type)
            {
            case SDL_GAMEPAD_TYPE_PS5:
                return DualSense;
            case SDL_GAMEPAD_TYPE_PS3:
            case SDL_GAMEPAD_TYPE_PS4:
                return PlayStation;
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
            case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
                return Nintendo;
            case SDL_GAMEPAD_TYPE_XBOX360:
            case SDL_GAMEPAD_TYPE_XBOXONE:
                return Xbox;
            default:
                return Generic;
            }
        }

        SDL_Gamepad* activeGamepad()
        {
            if (auto activity = input::deviceActivity())
            {
                if (auto id = activity->selectedGamepad())
                    if (auto* pad = SDL_GetGamepadFromID(id))
                        return pad;
            }
            return SDL_GetGamepadFromPlayerIndex(0);
        }
    }

    blackout::GamepadPressures readActive()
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
        blackout::GamepadPressures pressures{};
        if (pad)
        {
            for (std::size_t i = 0; i < pressures.size(); ++i)
                if (buttons[i] != SDL_GAMEPAD_BUTTON_INVALID)
                    pressures[i] = SDL_GetGamepadButton(pad, buttons[i]) ? INT16_MAX : 0;
            pressures[6] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
            pressures[7] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        }
        SDL_UnlockJoysticks();
        return pressures;
    }

    blackout::GamepadDevice feedbackDevice(int port)
    {
        return static_cast<unsigned>(port) < s_Devices.size() ? s_Devices[port].load(std::memory_order_relaxed) : blackout::GamepadDevice{};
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

    bool describeDevice(unsigned vendor, unsigned product, blackout::GamepadModel& model)
    {
        SDL_LockJoysticks();
        bool found = false;
        int count{};
        auto ids = SDL_GetGamepads(&count);
        for (int i = 0; ids && i < count; ++i)
        {
            const auto id = ids[i];
            if (vendor != SDL_GetGamepadVendorForID(id) || product != SDL_GetGamepadProductForID(id))
                continue;
            auto* pad = SDL_GetGamepadFromID(id);
            const auto touchpads = static_cast<std::uint32_t>(pad ? SDL_GetNumGamepadTouchpads(pad) : 0);
            if (!found || touchpads > model.Touchpads)
                model = { family(SDL_GetGamepadTypeForID(id)), touchpads };
            found = true;
        }
        SDL_free(ids);
        SDL_UnlockJoysticks();
        return found;
    }

    blackout::GamepadDevice activeDevice()
    {
        return s_ActiveDevice.load(std::memory_order_relaxed);
    }

    void poll()
    {
        static const bool s_Watching = SDL_AddEventWatch(deviceInput, nullptr);
        if (s_Watching)
            ControllerSensors::update();
        SDL_LockJoysticks();
        auto* pad = activeGamepad();
        const Family type = family(pad ? SDL_GetGamepadType(pad) : SDL_GAMEPAD_TYPE_UNKNOWN);
        const blackout::GamepadDevice device{ pad ? SDL_GetGamepadID(pad) : 0, type };
        s_ActiveDevice.store(device, std::memory_order_relaxed);
        const int port = pad ? SDL_GetGamepadPlayerIndex(pad) : -1;
        if (port != s_DevicePort && static_cast<unsigned>(s_DevicePort) < s_Devices.size())
            s_Devices[s_DevicePort].store({}, std::memory_order_relaxed);
        if (static_cast<unsigned>(port) < s_Devices.size())
            s_Devices[port].store(device, std::memory_order_relaxed);
        s_DevicePort = port;
        SDL_UnlockJoysticks();
    }
}
