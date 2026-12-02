#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <future>
#include <mutex>

namespace mods
{
    // Native callers wait for their own result. Only the worker executes queued CRT calls.
    class GuestHeapWorker
    {
    public:
        using Request = std::packaged_task<std::uint32_t()>;
        using StartThread = void (*)(GuestHeapWorker&);

        explicit GuestHeapWorker(StartThread start) :
            m_Start(start)
        {
        }

        std::uint32_t submit(Request request);
        void run();
        void stop();

    private:
        StartThread m_Start;
        std::mutex m_Mutex;
        std::condition_variable m_Changed;
        std::deque<Request> m_Requests;
        bool m_Started = false;
        bool m_Ready = false;
        bool m_Stopped = false;
    };
}
