#pragma once

#include "platform/Gamepads.hpp"
#include "xinput/XInputLayout.hpp"

#include <bjit/HostCall.hpp>
#include <bjit/Recompiler.hpp>
#include <bkrnl/Kernel.hpp>

#include <array>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace blackout::xinput
{
    // The replacement of the title's XInput library. Binds every entry of the library the
    // title reaches to host functions over the platform's game controllers, so that none
    // of the library's own code, which drives the console's USB host controller, runs.
    //
    // Gamepads are the one device type: the host's controllers on the console's four
    // ports, read as the console's controller with its analog face buttons, the left
    // shoulder as White and the right as Black. Feedback completes as it is set.
    class XInput
    {
    public:
        // gamepads may be null, where the system has none: no controller is ever connected.
        XInput(bjit::Recompiler& recompiler, bkrnl::Kernel& kernel, platform::Gamepads* gamepads);
        // Stops the title first, so that no title thread is inside a replacement.
        ~XInput();
        XInput(const XInput&) = delete;
        XInput& operator=(const XInput&) = delete;

    private:
        struct Device
        {
            std::uint32_t Port = 0;
            std::uint32_t PacketNumber = 0;
            layout::Gamepad Last{};
        };

        void bind(bjit::Address address, std::uint32_t argumentCount, bjit::HostFunction function);
        // The ports with a gamepad now, kept in the library's table as the library keeps it.
        // Needs the lock.
        std::uint32_t refreshGamepads();
        std::uint32_t getState(bjit::Address handle, bjit::Address state);
        std::uint32_t setState(bjit::Address handle, bjit::Address feedback);

        bjit::Recompiler& m_Recompiler;
        bkrnl::Kernel& m_Kernel;
        platform::Gamepads* m_Gamepads;
        std::vector<bjit::Address> m_Bound;

        std::mutex m_Mutex;
        bool m_Initialized = false;
        // Handles are pool blocks, so that each is a distinct title address; keyed by it.
        std::unordered_map<bjit::Address, Device> m_Devices;
    };
}
