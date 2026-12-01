#include "HUDLayers.hpp"
#include "mods/lifecycle/ModManager.hpp"
namespace game
{
    std::span<const std::shared_ptr<const blackout::HUDLayer>> HUDLayers::visible()
    {
        const auto revision = mods::serviceRevision();
        if (m_Revision != revision)
        {
            m_Registered.clear();
            for (const auto& value : mods::services(blackout::HUDLayerPrefix))
                m_Registered.emplace_back(std::static_pointer_cast<const blackout::HUDLayer>(value));
            m_Revision = revision;
        }
        for (const auto& entry : m_Registered)
            if (auto layer = entry.lock(); layer && layer->visible())
                m_Visible.push_back(std::move(layer));
        return m_Visible;
    }
    void HUDLayers::finish()
    {
        m_Visible.clear();
    }
}
