#include "mods/memory/GuestHeapWorker.hpp"
#include <array>
#include <atomic>
#include <cassert>
#include <thread>

namespace
{
    std::thread s_Thread;
}

int main()
{
    using mods::GuestHeapWorker;
    GuestHeapWorker worker([](GuestHeapWorker& self)
    {
        s_Thread = std::thread([&self]
        {
            self.run();
        });
    });
    std::array<std::future<unsigned>, 8> results;
    std::atomic<unsigned> completed{};
    for (unsigned index = 0; index < results.size(); ++index)
    {
        results[index] = std::async(std::launch::async, [&, index]
        {
            return worker.submit(GuestHeapWorker::Request([&, index]
            {
                assert(std::this_thread::get_id() == s_Thread.get_id());
                ++completed;
                return index + 1;
            }));
        });
    }
    for (unsigned index = 0; index < results.size(); ++index)
        assert(results[index].get() == index + 1);
    worker.stop();
    s_Thread.join();
    assert(completed == results.size());
    assert(!worker.submit(GuestHeapWorker::Request([]
    {
        return 1;
    })));
}
