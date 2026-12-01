#include "InputCapture.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/InputCapture.hpp>
#include <limits>

namespace input
{
    namespace
    {
        class CaptureList
        {
        public:
            template <class F>
            bool visit(F&& call)
            {
                auto revision = mods::ServiceRevision();
                if (m_Revision != revision)
                {
                    m_Providers.clear();
                    for (const auto& service : mods::Services(blackout::InputCapturePrefix))
                        m_Providers.push_back(std::static_pointer_cast<const blackout::InputCapture>(service));
                    m_Revision = revision;
                }
                for (const auto& entry : m_Providers)
                    if (auto provider = entry.lock(); provider && call(*provider))
                        return true;
                return false;
            }

        private:
            std::uint64_t m_Revision{ std::numeric_limits<std::uint64_t>::max() };
            std::vector<std::weak_ptr<const blackout::InputCapture>> m_Providers;
        };
        thread_local CaptureList s_List;
    }
    bool InputCapture::key(int key, bool repeat)
    {
        return s_List.visit([&](const auto& p)
        {
            return p.Key && p.Key(key, repeat);
        });
    }
    bool InputCapture::motion(int x, int y)
    {
        return s_List.visit([&](const auto& p)
        {
            return p.Motion && p.Motion(x, y);
        });
    }
    bool InputCapture::blocksGame()
    {
        return s_List.visit([](const auto& p)
        {
            return p.BlocksGame && p.BlocksGame();
        });
    }
    bool InputCapture::showsCursor()
    {
        return s_List.visit([](const auto& p)
        {
            return p.ShowsCursor && p.ShowsCursor();
        });
    }
}
