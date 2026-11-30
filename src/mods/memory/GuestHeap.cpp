#include "mods/memory/GuestHeap.hpp"
#include "mods/memory/GuestHeapWorker.hpp"
#include "kernel/kernel.h"

namespace mods {
namespace {
struct GuestCRT {
    static constexpr std::uint32_t s_Allocate = 0x000A1E2F;
    static constexpr std::uint32_t s_Reallocate = 0x000A394A;
    static constexpr std::uint32_t s_Free = 0x000A3791;
    static constexpr std::uint32_t s_ProcessHeap = 0x00566154;

    static bool ready() {
        return mem::Base() && mem::IsCommitted(s_ProcessHeap) && kernel::R32(s_ProcessHeap);
    }
};

// The SDK owns the native thread and can enter its callback after startup times out.
// Keep its synchronization object valid through process exit.
GuestHeapWorker& Worker() {
    static auto* const s_Worker = new GuestHeapWorker([](GuestHeapWorker& worker) {
        kernel::StartHostThread("Blackout guest heap", [&worker](X86Context&) { worker.run(); });
    });
    return *s_Worker;
}

template<class... Args>
std::uint32_t CallHeap(std::uint32_t routine, Args... args) {
    if (!GuestCRT::ready()) return 0;
    auto call = [=]() -> std::uint32_t {
        auto thread = kernel::Current();
        if (!thread || !thread->ctx || !thread->ctx->esp || !GuestCRT::ready()) return 0;
        auto& ctx = *thread->ctx;
        struct RestoreContext {
            X86Context& Live;
            X86Context Saved;
            ~RestoreContext() { Live = Saved; }
        } restore{ctx, ctx};
        auto result = kernel::CallGuest(ctx, routine, {args...});
        return routine == GuestCRT::s_Free ? 1 : result;
    };
    if (kernel::Current()) return call();
    try { return Worker().submit(GuestHeapWorker::Request(call)); }
    catch (const std::exception&) { return 0; }
}
}

std::uint32_t AllocateGuest(std::uint32_t bytes) { return CallHeap(GuestCRT::s_Allocate, bytes); }
std::uint32_t ReallocateGuest(std::uint32_t address, std::uint32_t bytes) {
    return CallHeap(GuestCRT::s_Reallocate, address, bytes);
}
bool FreeGuest(std::uint32_t address) { return !address || CallHeap(GuestCRT::s_Free, address); }
void StopGuestHeap() { Worker().stop(); }
}
