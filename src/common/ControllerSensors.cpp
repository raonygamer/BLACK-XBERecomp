#include "ControllerSensors.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <blackout/ControllerMotion.hpp>
#include <set>
#include <utility>

namespace controller
{
    namespace
    {
        std::atomic<bool> s_Requested{};
        // Updated on the same thread as the host's device enumeration.
        std::set<std::pair<SDL_JoystickID, SDL_SensorType>> s_Owned;
        std::uint64_t s_LastScan{};

        blackout::AuxiliaryButton auxiliary(std::uint8_t button)
        {
            using enum blackout::AuxiliaryButton;
            switch (button)
            {
            case SDL_GAMEPAD_BUTTON_TOUCHPAD:
                return Touchpad;
            case SDL_GAMEPAD_BUTTON_MISC1:
                return Misc;
            case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1:
                return RightPaddle1;
            case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1:
                return LeftPaddle1;
            case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2:
                return RightPaddle2;
            case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2:
                return LeftPaddle2;
            default:
                return None;
            }
        }
    }

    void ControllerSensors::update()
    {
        auto listener = mods::service<blackout::ControllerSensors>(blackout::ControllerSensorsService);
        const bool requested = listener && listener->requested();
        if (!requested && !s_Requested.exchange(false))
            return;
        if (!SDL_WasInit(SDL_INIT_GAMEPAD))
        {
            s_Requested.store(false);
            s_Owned.clear();
            s_LastScan = 0;
            return;
        }
        if (!requested)
        {
            SDL_LockJoysticks();
            for (auto [id, type] : s_Owned)
                if (auto* pad = SDL_GetGamepadFromID(id))
                    SDL_SetGamepadSensorEnabled(pad, type, false);
            SDL_UnlockJoysticks();
            s_Owned.clear();
            s_LastScan = 0;
            return;
        }
        s_Requested.store(true);
        const auto now = SDL_GetTicksNS();
        if (s_LastScan && now - s_LastScan < 1000000000ULL)
            return;
        s_LastScan = now;
        SDL_LockJoysticks();
        std::erase_if(s_Owned, [](const auto& key)
        {
            return !SDL_GetGamepadFromID(key.first);
        });
        int count = 0;
        auto ids = SDL_GetGamepads(&count);
        for (int i = 0; ids && i < count; ++i)
        {
            auto* pad = SDL_GetGamepadFromID(ids[i]);
            if (!pad)
                continue;
            for (auto type : { SDL_SENSOR_GYRO, SDL_SENSOR_ACCEL })
                if (SDL_GamepadHasSensor(pad, type) && !SDL_GamepadSensorEnabled(pad, type) && SDL_SetGamepadSensorEnabled(pad, type, true))
                    s_Owned.emplace(ids[i], type);
        }
        SDL_free(ids);
        SDL_UnlockJoysticks();
    }

    void ControllerSensors::receive(const SDL_Event& event)
    {
        if (!s_Requested.load(std::memory_order_relaxed))
            return;
        if (event.type != SDL_EVENT_GAMEPAD_SENSOR_UPDATE && event.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.type != SDL_EVENT_GAMEPAD_BUTTON_UP && event.type != SDL_EVENT_GAMEPAD_REMOVED)
            return;
        auto listener = mods::service<blackout::ControllerSensors>(blackout::ControllerSensorsService);
        if (!listener)
            return;
        if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
            listener->disconnect(event.gdevice.which);
        else if (event.type == SDL_EVENT_GAMEPAD_SENSOR_UPDATE)
        {
            auto& reading = event.gsensor;
            if (reading.sensor == SDL_SENSOR_GYRO || reading.sensor == SDL_SENSOR_ACCEL)
                listener->receive(reading.which, reading.sensor == SDL_SENSOR_GYRO ? blackout::PadSensor::AngularVelocity : blackout::PadSensor::Acceleration, { reading.data[0], reading.data[1], reading.data[2] }, reading.sensor_timestamp ? reading.sensor_timestamp : reading.timestamp);
        }
        else if (auto key = auxiliary(event.gbutton.button); key != blackout::AuxiliaryButton::None)
            listener->button(event.gbutton.which, key, event.gbutton.down);
    }
}
