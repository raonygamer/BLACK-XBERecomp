#include "platform/Gamepads.hpp"

#include "Log.hpp"
#include "platform/SDLSession.hpp"

#include <SDL3/SDL.h>

#include <algorithm>

namespace blackout::platform
{
    namespace
    {
        // SDL ends a rumble after at most this long; a held one is asked for again before.
        constexpr std::uint32_t s_RumbleMilliseconds = 60'000;
        constexpr std::chrono::milliseconds s_RumbleRenewal{ 30'000 };

        constexpr std::pair<SDL_GamepadButton, GamepadButton> s_Buttons[] = {
            { SDL_GAMEPAD_BUTTON_SOUTH, GamepadButton::South },
            { SDL_GAMEPAD_BUTTON_EAST, GamepadButton::East },
            { SDL_GAMEPAD_BUTTON_WEST, GamepadButton::West },
            { SDL_GAMEPAD_BUTTON_NORTH, GamepadButton::North },
            { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, GamepadButton::LeftShoulder },
            { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, GamepadButton::RightShoulder },
            { SDL_GAMEPAD_BUTTON_BACK, GamepadButton::Back },
            { SDL_GAMEPAD_BUTTON_START, GamepadButton::Start },
            { SDL_GAMEPAD_BUTTON_LEFT_STICK, GamepadButton::LeftStick },
            { SDL_GAMEPAD_BUTTON_RIGHT_STICK, GamepadButton::RightStick },
            { SDL_GAMEPAD_BUTTON_DPAD_UP, GamepadButton::DpadUp },
            { SDL_GAMEPAD_BUTTON_DPAD_DOWN, GamepadButton::DpadDown },
            { SDL_GAMEPAD_BUTTON_DPAD_LEFT, GamepadButton::DpadLeft },
            { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, GamepadButton::DpadRight },
        };

        // SDL's vertical axes grow downwards.
        std::int16_t upwards(std::int16_t value)
        {
            return static_cast<std::int16_t>(std::clamp(-static_cast<std::int32_t>(value), -32768, 32767));
        }

        std::uint16_t trigger(std::int16_t value)
        {
            return static_cast<std::uint16_t>(std::max<std::int16_t>(value, 0));
        }
    }

    std::unique_ptr<Gamepads> Gamepads::open()
    {
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        {
            logLine("platform: no game controller support: {}", SDL_GetError());
            return nullptr;
        }
        return std::unique_ptr<Gamepads>(new Gamepads());
    }

    Gamepads::~Gamepads()
    {
        for (Port& port : m_Ports)
        {
            close(port);
        }
        quitSubsystem(SDL_INIT_GAMEPAD);
    }

    void Gamepads::close(Port& port)
    {
        if (port.Gamepad)
        {
            SDL_CloseGamepad(port.Gamepad);
        }
        port = {};
    }

    std::uint32_t Gamepads::refresh()
    {
        std::scoped_lock lock(m_Mutex);
        for (std::uint32_t i = 0; i < PortCount; i++)
        {
            Port& port = m_Ports[i];
            if (port.Gamepad && !SDL_GamepadConnected(port.Gamepad))
            {
                logLine("platform: the controller on port {} disconnected", i + 1);
                close(port);
            }
        }
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        for (int i = 0; ids && i < count; i++)
        {
            const SDL_JoystickID id = ids[i];
            const bool known = std::ranges::any_of(m_Ports, [&](const Port& port)
            {
                return port.Gamepad && port.ID == id;
            });
            const auto free = std::ranges::find_if(m_Ports, [](const Port& port)
            {
                return port.Gamepad == nullptr;
            });
            if (known || free == m_Ports.end())
            {
                continue;
            }
            SDL_Gamepad* gamepad = SDL_OpenGamepad(id);
            if (!gamepad)
            {
                continue;
            }
            free->Gamepad = gamepad;
            free->ID = id;
            const char* name = SDL_GetGamepadName(gamepad);
            logLine("platform: {} on port {}", name ? name : "a controller", free - m_Ports.begin() + 1);
        }
        SDL_free(ids);
        std::uint32_t connected = 0;
        for (std::uint32_t i = 0; i < PortCount; i++)
        {
            connected |= m_Ports[i].Gamepad ? 1u << i : 0u;
        }
        return connected;
    }

    std::optional<GamepadState> Gamepads::state(std::uint32_t port)
    {
        std::scoped_lock lock(m_Mutex);
        if (port >= PortCount || !m_Ports[port].Gamepad)
        {
            return std::nullopt;
        }
        Port& entry = m_Ports[port];
        SDL_Gamepad* gamepad = entry.Gamepad;
        GamepadState state;
        for (const auto& [button, bit] : s_Buttons)
        {
            state.Buttons |= SDL_GetGamepadButton(gamepad, button) ? static_cast<std::uint32_t>(bit) : 0u;
        }
        state.LeftX = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX);
        state.LeftY = upwards(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));
        state.RightX = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX);
        state.RightY = upwards(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY));
        state.LeftTrigger = trigger(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        state.RightTrigger = trigger(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        // Titles read their controllers every frame, which keeps a held rumble going.
        if ((entry.RumbleLow || entry.RumbleHigh) && std::chrono::steady_clock::now() - entry.RumbleIssued >= s_RumbleRenewal)
        {
            renewRumble(entry);
        }
        return state;
    }

    void Gamepads::setRumble(std::uint32_t port, std::uint16_t low, std::uint16_t high)
    {
        std::scoped_lock lock(m_Mutex);
        if (port >= PortCount || !m_Ports[port].Gamepad)
        {
            return;
        }
        Port& entry = m_Ports[port];
        if (entry.RumbleLow == low && entry.RumbleHigh == high)
        {
            return;
        }
        entry.RumbleLow = low;
        entry.RumbleHigh = high;
        renewRumble(entry);
    }

    void Gamepads::renewRumble(Port& port)
    {
        // Controllers without motors refuse, which changes nothing.
        static_cast<void>(SDL_RumbleGamepad(port.Gamepad, port.RumbleLow, port.RumbleHigh, port.RumbleLow || port.RumbleHigh ? s_RumbleMilliseconds : 0));
        port.RumbleIssued = std::chrono::steady_clock::now();
    }
}
