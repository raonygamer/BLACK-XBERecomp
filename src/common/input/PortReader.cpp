#include "PortReader.hpp"
#include "common/mouse_keyboard.h"
#include <algorithm>
#include <utility>
namespace controller
{
    namespace
    {
        blackout::GamepadButtons Buttons(const input::Pad& pad)
        {
            blackout::GamepadButtons sample{};
            std::ranges::copy(pad.analog, sample.Analog.begin());
            sample.Digital = pad.buttons;
            sample.Connected = pad.connected;
            return sample;
        }
    }
    thread_local blackout::GamepadButtons* PortReader::s_Sample{};
    PortReader::PortReader(blackout::GamepadButtons& output) :
        m_Previous(std::exchange(s_Sample, &output))
    {
    }
    PortReader::~PortReader()
    {
        s_Sample = m_Previous;
    }
    void PortReader::observe(const input::Pad& raw)
    {
        if (s_Sample)
            *s_Sample = Buttons(raw);
    }
    const blackout::InputPolling& PortReader::service()
    {
        static constexpr blackout::InputPolling polling{ [](int port)
        {
            blackout::PortButtons sample{};
            if (static_cast<unsigned>(port) >= 4)
                return sample;
            // Poll invokes the host pad callback synchronously on this thread, before returning its mapped buttons.
            PortReader reader(sample.Physical);
            sample.Logical = Buttons(input::Poll(port));
            return sample;
        }, input::LeftButton };
        return polling;
    }
}
