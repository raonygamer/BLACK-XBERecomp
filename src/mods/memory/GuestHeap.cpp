#include "mods/memory/GuestHeap.hpp"
#include "kernel/kernel.h"
#include "mods/memory/GuestHeapWorker.hpp"

namespace mods
{
    namespace
    {
        struct GuestCRT
        {
            static constexpr std::uint32_t Allocate = 0x000A1E2F;
            static constexpr std::uint32_t Reallocate = 0x000A394A;
            static constexpr std::uint32_t Free = 0x000A3791;
            static constexpr std::uint32_t ProcessHeap = 0x00566154;

            static bool ready()
            {
                return mem::Base() && mem::IsCommitted(ProcessHeap) && kernel::R32(ProcessHeap);
            }
        };

        // The SDK owns the native thread and can enter its callback after startup times out.
        // Keep its synchronization object valid through process exit.
        GuestHeapWorker& worker()
        {
            static auto* const s_Worker = new GuestHeapWorker([](GuestHeapWorker& worker)
            {
                kernel::StartHostThread("Blackout guest heap", [&worker](X86Context&)
                {
                    worker.run();
                });
            });
            return *s_Worker;
        }

        template <class... Args>
        std::uint32_t callHeap(std::uint32_t routine, Args... args)
        {
            if (!GuestCRT::ready())
                return 0;
            auto call = [=]() -> std::uint32_t
            {
                auto thread = kernel::Current();
                if (!thread || !thread->ctx || !thread->ctx->esp || !GuestCRT::ready())
                    return 0;
                auto& ctx = *thread->ctx;
                struct RestoreContext
                {
                    X86Context& Live;
                    X86Context Saved;
                    ~RestoreContext()
                    {
                        Live = Saved;
                    }
                } restore{ ctx, ctx };
                auto result = kernel::CallGuest(ctx, routine, { args... });
                return routine == GuestCRT::Free ? 1 : result;
            };
            if (kernel::Current())
                return call();
            try
            {
                return worker().submit(GuestHeapWorker::Request(call));
            }
            catch (const std::exception&)
            {
                return 0;
            }
        }
    }

    std::uint32_t allocateGuest(std::uint32_t bytes)
    {
        return callHeap(GuestCRT::Allocate, bytes);
    }

    std::uint32_t reallocateGuest(std::uint32_t address, std::uint32_t bytes)
    {
        return callHeap(GuestCRT::Reallocate, address, bytes);
    }

    bool freeGuest(std::uint32_t address)
    {
        return !address || callHeap(GuestCRT::Free, address);
    }

    void stopGuestHeap()
    {
        worker().stop();
    }
}
