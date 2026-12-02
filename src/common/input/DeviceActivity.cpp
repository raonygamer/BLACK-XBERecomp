#include "DeviceActivity.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <limits>

namespace input
{
    std::shared_ptr<const blackout::InputActivity> deviceActivity()
    {
        thread_local std::weak_ptr<const blackout::InputActivity> s_Provider;
        thread_local std::uint64_t s_Revision = std::numeric_limits<std::uint64_t>::max();
        const auto revision = mods::serviceRevision();
        if (revision != s_Revision)
        {
            auto provider = mods::service<blackout::InputActivity>(blackout::InputActivityService);
            s_Provider = provider;
            s_Revision = revision;
            return provider;
        }
        return s_Provider.lock();
    }
}
