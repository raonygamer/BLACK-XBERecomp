#include "mods/memory/GuestHeapWorker.hpp"
#include <chrono>

namespace mods
{
    std::uint32_t GuestHeapWorker::submit(Request request)
    {
        auto result = request.get_future();
        {
            std::unique_lock lock(m_Mutex);
            if (m_Stopped)
                return 0;
            if (!m_Started)
            {
                m_Started = true;
                m_Start(*this);
            }
            if (!m_Ready && !m_Changed.wait_for(lock, std::chrono::seconds(5), [this]
            {
                return m_Ready || m_Stopped;
            }))
                return 0;
            if (m_Stopped)
                return 0;
            m_Requests.push_back(std::move(request));
        }
        m_Changed.notify_all();
        return result.get();
    }

    void GuestHeapWorker::run()
    {
        std::unique_lock lock(m_Mutex);
        m_Ready = true;
        m_Changed.notify_all();
        for (;;)
        {
            m_Changed.wait(lock, [this]
            {
                return m_Stopped || !m_Requests.empty();
            });
            if (m_Requests.empty())
                break;
            auto request = std::move(m_Requests.front());
            m_Requests.pop_front();
            lock.unlock();
            request();
            lock.lock();
        }
        m_Ready = false;
        m_Changed.notify_all();
    }

    void GuestHeapWorker::stop()
    {
        std::unique_lock lock(m_Mutex);
        m_Stopped = true;
        m_Changed.notify_all();
        m_Changed.wait(lock, [this]
        {
            return !m_Ready;
        });
    }
}
