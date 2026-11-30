#include "mods/memory/GuestHeap.hpp"
#include "kernel/kernel.h"

namespace mods {
namespace {
constexpr std::uint32_t kCRTAllocate = 0x000A1E2F;
constexpr std::uint32_t kCRTFree = 0x000A3791;
constexpr std::uint32_t kProcessHeap = 0x00566154;

bool HeapReady() {
    auto thread = kernel::Current();
    return thread && thread->ctx && thread->ctx->esp && mem::IsCommitted(kProcessHeap) && kernel::R32(kProcessHeap);
}

std::uint32_t CallHeap(std::uint32_t routine, std::uint32_t argument) {
    auto& ctx = kernel::CurrentContext();
    struct RestoreContext {
        X86Context& Live;
        X86Context Saved;
        ~RestoreContext() { Live = Saved; }
    } restore{ctx, ctx};
    return kernel::CallGuest(ctx, routine, {argument});
}
}

std::uint32_t AllocateGuest(std::uint32_t bytes) {
    return HeapReady() ? CallHeap(kCRTAllocate, bytes) : 0;
}

bool FreeGuest(std::uint32_t address) {
    if (!address) return true;
    if (!HeapReady()) return false;
    CallHeap(kCRTFree, address);
    return true;
}
}
