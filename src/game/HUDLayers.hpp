#pragma once
#include <blackout/HUDLayer.hpp>
#include <limits>
#include <memory>
#include <span>
#include <vector>
namespace game
{
    class HUDLayers
    {
    public:
        std::span<const std::shared_ptr<const blackout::HUDLayer>> visible();
        void finish();

    private:
        std::uint64_t m_Revision{ std::numeric_limits<std::uint64_t>::max() };
        std::vector<std::weak_ptr<const blackout::HUDLayer>> m_Registered;
        std::vector<std::shared_ptr<const blackout::HUDLayer>> m_Visible;
    };
}
