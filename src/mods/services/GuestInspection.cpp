#include "GuestInspection.hpp"
#include "kernel/kernel.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace dispatch
{
    bool InCode(std::uint32_t address);
}

namespace mods
{
    namespace
    {
        template <class T>
        bool sampleMemory(const T* address, T& copy)
        {
            SIZE_T copied{};
            return ReadProcessMemory(GetCurrentProcess(), address, &copy, sizeof(copy), &copied) && copied == sizeof(copy);
        }

        void visitThreads(void* context, blackout::GuestInspection::Visitor visitor)
        {
            if (!visitor)
                return;
            for (const auto& thread : kernel::Threads())
            {
                // The dispatcher stores the live CPU on the native thread's stack. Its
                // storage can disappear after enumeration, even with the thread record pinned.
                X86Context* live{};
                X86Context cpu{};
                if (!sampleMemory(&thread->ctx, live) || !live || !sampleMemory(live, cpu) || cpu.fs_base != thread->kpcr)
                    continue;
                const auto limit = thread->stack_top - thread->stack_size;
                visitor(context, { thread->id, limit, thread->stack_top, cpu.eax, cpu.ecx, cpu.edx, cpu.ebx, cpu.esp, cpu.ebp, cpu.esi, cpu.edi });
            }
        }
    }

    const blackout::GuestInspection& guestInspection()
    {
        static constexpr blackout::GuestInspection s_Inspection{ visitThreads, dispatch::InCode };
        return s_Inspection;
    }
}
