#include "PortReader.hpp"
#include "common/Controller.hpp"
#include "common/MouseKeyboard.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <algorithm>
#include <utility>

namespace controller
{
    namespace
    {
        blackout::GamepadButtons buttons(const input::Pad& pad)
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

    void PortReader::map(int port, input::Pad& raw)
    {
        if (port == 0)
            poll();
        if (const auto mapper = mods::service<blackout::PortMapping>(blackout::PortMappingService))
        {
            blackout::PadReport sample{ buttons(raw), raw.lx, raw.ly, raw.rx, raw.ry };
            if (mapper->map(input::portContext(port, feedbackDevice(port)), sample, s_Sample))
                input::updateCursor();
            const auto& mapped = sample.Buttons;
            std::ranges::copy(mapped.Analog, raw.analog);
            raw.buttons = mapped.Digital;
            raw.connected = mapped.Connected;
            raw.lx = sample.LX;
            raw.ly = sample.LY;
            raw.rx = sample.RX;
            raw.ry = sample.RY;
        }
        else if (s_Sample)
            *s_Sample = buttons(raw);
    }

    const blackout::InputPolling& PortReader::service()
    {
        static constexpr blackout::InputPolling s_Polling{ [](int port)
        {
            blackout::PortButtons sample{};
            if (static_cast<unsigned>(port) >= 4)
                return sample;
            // Poll invokes the host pad callback synchronously on this thread, before returning its mapped buttons.
            PortReader reader(sample.Physical);
            sample.Logical = buttons(input::Poll(port));
            return sample;
        }, input::leftButton };
        return s_Polling;
    }
}
