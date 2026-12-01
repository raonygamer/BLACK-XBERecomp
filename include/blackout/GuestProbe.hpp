#pragma once
#include <blackout/ModAPI.hpp>
#include <string>

namespace blackout
{
    // A named instruction boundary exported by a recompiled image. False chooses the
    // configured alternate branch at conditional sites. Unregistered sites continue normally.
    struct GuestProbe
    {
        bool (*Invoke)(X86Context&);
        bool publish(const ModAPI& api, const char* site) const
        {
            return api.publishService((std::string("guest.probe.") + site).c_str(), this);
        }
    };
}
