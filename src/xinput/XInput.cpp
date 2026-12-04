#include "xinput/XInput.hpp"

#include "Log.hpp"
#include "xinput/Symbols.hpp"

#include <cstring>

namespace blackout::xinput
{
    using bjit::Address;
    using bjit::CallFrame;
    using platform::GamepadButton;

    namespace
    {
        constexpr std::uint8_t s_Pressed = 0xFF;

        std::uint8_t analog(const platform::GamepadState& state, GamepadButton button)
        {
            return state.held(button) ? s_Pressed : 0;
        }

        // From 0 to 32767, to the controller's 0 to 255.
        std::uint8_t analog(std::uint16_t trigger)
        {
            return static_cast<std::uint8_t>(trigger * 255u / 32767u);
        }

        layout::Gamepad toGamepad(const platform::GamepadState& state)
        {
            constexpr std::pair<GamepadButton, std::uint16_t> digital[] = {
                { GamepadButton::DpadUp, layout::Gamepad::DpadUp },
                { GamepadButton::DpadDown, layout::Gamepad::DpadDown },
                { GamepadButton::DpadLeft, layout::Gamepad::DpadLeft },
                { GamepadButton::DpadRight, layout::Gamepad::DpadRight },
                { GamepadButton::Start, layout::Gamepad::Start },
                { GamepadButton::Back, layout::Gamepad::Back },
                { GamepadButton::LeftStick, layout::Gamepad::LeftThumb },
                { GamepadButton::RightStick, layout::Gamepad::RightThumb },
            };
            layout::Gamepad pad{};
            for (const auto& [button, bit] : digital)
            {
                pad.Buttons |= state.held(button) ? bit : 0;
            }
            pad.AnalogButtons[layout::A] = analog(state, GamepadButton::South);
            pad.AnalogButtons[layout::B] = analog(state, GamepadButton::East);
            pad.AnalogButtons[layout::X] = analog(state, GamepadButton::West);
            pad.AnalogButtons[layout::Y] = analog(state, GamepadButton::North);
            pad.AnalogButtons[layout::Black] = analog(state, GamepadButton::RightShoulder);
            pad.AnalogButtons[layout::White] = analog(state, GamepadButton::LeftShoulder);
            pad.AnalogButtons[layout::LeftTrigger] = analog(state.LeftTrigger);
            pad.AnalogButtons[layout::RightTrigger] = analog(state.RightTrigger);
            pad.ThumbLX = state.LeftX;
            pad.ThumbLY = state.LeftY;
            pad.ThumbRX = state.RightX;
            pad.ThumbRY = state.RightY;
            return pad;
        }
    }

    void XInput::bind(Address address, std::uint32_t argumentCount, bjit::HostFunction function)
    {
        m_Recompiler.bindFunction(address, std::move(function), bjit::CallingConvention::Stdcall, argumentCount);
        m_Bound.push_back(address);
    }

    XInput::XInput(bjit::Recompiler& recompiler, bkrnl::Kernel& kernel, platform::Gamepads* gamepads) :
        m_Recompiler(recompiler),
        m_Kernel(kernel),
        m_Gamepads(gamepads)
    {
        bind(symbols::XInitDevices, 2, [this](CallFrame&)
        {
            std::scoped_lock lock(m_Mutex);
            m_Initialized = true;
            bjit::store(layout::DeviceType::Gamepad, layout::DeviceType{});
        });
        bind(symbols::XGetDeviceChanges, 3, [this](CallFrame& frame)
        {
            const Address type = frame.argument(0);
            std::uint32_t insertions = 0;
            std::uint32_t removals = 0;
            if (type == layout::DeviceType::Gamepad)
            {
                std::scoped_lock lock(m_Mutex);
                if (m_Initialized)
                {
                    const std::uint32_t current = refreshGamepads();
                    auto table = bjit::load<layout::DeviceType>(type);
                    insertions = current & ~table.PreviousConnected;
                    removals = table.PreviousConnected & ~current;
                    table.PreviousConnected = current;
                    table.ChangeConnected = 0;
                    bjit::store(type, table);
                }
            }
            bjit::store(frame.argument(1), insertions);
            bjit::store(frame.argument(2), removals);
            frame.returns((insertions | removals) != 0);
        });
        bind(symbols::XInputOpen, 4, [this](CallFrame& frame)
        {
            const Address type = frame.argument(0);
            const std::uint32_t port = frame.argument(1);
            std::scoped_lock lock(m_Mutex);
            if (type != layout::DeviceType::Gamepad || port >= platform::Gamepads::PortCount || (refreshGamepads() & 1u << port) == 0)
            {
                frame.returns(0);
                return;
            }
            const Address handle = m_Kernel.allocatePool(4);
            if (handle)
            {
                m_Devices.emplace(handle, Device{ .Port = port });
            }
            frame.returns(handle);
        });
        bind(symbols::XInputClose, 1, [this](CallFrame& frame)
        {
            const Address handle = frame.argument(0);
            std::scoped_lock lock(m_Mutex);
            const auto it = m_Devices.find(handle);
            if (it == m_Devices.end())
            {
                return;
            }
            if (m_Gamepads)
            {
                m_Gamepads->setRumble(it->second.Port, 0, 0);
            }
            m_Devices.erase(it);
            m_Kernel.freePool(handle);
        });
        bind(symbols::XInputGetState, 2, [this](CallFrame& frame)
        {
            frame.returns(getState(frame.argument(0), frame.argument(1)));
        });
        bind(symbols::XInputSetState, 2, [this](CallFrame& frame)
        {
            frame.returns(setState(frame.argument(0), frame.argument(1)));
        });
    }

    XInput::~XInput()
    {
        m_Recompiler.requestStop();
        static_cast<void>(m_Recompiler.waitForStop());
        for (const Address address : m_Bound)
        {
            static_cast<void>(m_Recompiler.unbindFunction(address));
        }
        for (const auto& [handle, device] : m_Devices)
        {
            if (m_Gamepads)
            {
                m_Gamepads->setRumble(device.Port, 0, 0);
            }
            m_Kernel.freePool(handle);
        }
    }

    std::uint32_t XInput::refreshGamepads()
    {
        const std::uint32_t current = m_Gamepads ? m_Gamepads->refresh() : 0;
        bjit::store(layout::DeviceType::Gamepad + offsetof(layout::DeviceType, CurrentConnected), current);
        return current;
    }

    std::uint32_t XInput::getState(Address handle, Address state)
    {
        std::scoped_lock lock(m_Mutex);
        const auto it = m_Devices.find(handle);
        if (it == m_Devices.end() || !m_Gamepads)
        {
            return layout::DeviceNotConnected;
        }
        Device& device = it->second;
        const auto current = m_Gamepads->state(device.Port);
        if (!current)
        {
            return layout::DeviceNotConnected;
        }
        const layout::Gamepad pad = toGamepad(*current);
        if (std::memcmp(&pad, &device.Last, sizeof(pad)) != 0)
        {
            device.Last = pad;
            device.PacketNumber++;
        }
        bjit::store(state + layout::State::PacketNumber, device.PacketNumber);
        bjit::store(state + layout::State::Pad, pad);
        return layout::Success;
    }

    std::uint32_t XInput::setState(Address handle, Address feedback)
    {
        Address event = 0;
        {
            std::scoped_lock lock(m_Mutex);
            const auto it = m_Devices.find(handle);
            const bool connected = it != m_Devices.end() && m_Gamepads && (m_Gamepads->refresh() & 1u << it->second.Port) != 0;
            if (!connected)
            {
                bjit::store(feedback + layout::Feedback::Status, layout::DeviceNotConnected);
                return layout::DeviceNotConnected;
            }
            // The left motor is the heavy, low frequency one.
            const auto left = bjit::load<std::uint16_t>(feedback + layout::Feedback::LeftMotorSpeed);
            const auto right = bjit::load<std::uint16_t>(feedback + layout::Feedback::RightMotorSpeed);
            m_Gamepads->setRumble(it->second.Port, left, right);
            bjit::store(feedback + layout::Feedback::Status, layout::Success);
            event = bjit::load<Address>(feedback + layout::Feedback::Event);
        }
        if (event)
        {
            static_cast<void>(m_Kernel.setEvent(event));
        }
        return layout::IOPending;
    }
}
