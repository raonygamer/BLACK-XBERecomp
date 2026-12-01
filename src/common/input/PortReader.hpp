#pragma once
#include "core/input.h"
#include <blackout/InputPolling.hpp>
namespace controller
{
    class PortReader
    {
    public:
        static const blackout::InputPolling& service();
        static void observe(const input::Pad& raw);

    private:
        explicit PortReader(blackout::GamepadButtons& output);
        ~PortReader();
        PortReader(const PortReader&) = delete;
        PortReader& operator=(const PortReader&) = delete;
        blackout::GamepadButtons* m_Previous;
        static thread_local blackout::GamepadButtons* s_Sample;
    };
}
