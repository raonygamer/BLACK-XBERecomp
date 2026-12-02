#include "mods/memory/GuestCall.hpp"
#include "kernel/kernel.h"
#include <cstring>

namespace mods
{
    bool invokeGuest(blackout::GuestFunction function, const std::uint32_t* words, std::size_t count, blackout::GuestCallResult* result, const blackout::GuestRegisterArgument* registers, std::size_t registerCount)
    {
        auto thread = kernel::Current();
        if (!function || !result || !thread || !thread->ctx || (count && !words) || (registerCount && !registers) || registerCount > 7)
            return false;
        auto& ctx = *thread->ctx;
        if (thread->stack_size > thread->stack_top || ctx.esp > thread->stack_top)
            return false;
        const auto limit = thread->stack_top - thread->stack_size;
        if (ctx.esp <= limit || count >= (ctx.esp - limit) / sizeof(std::uint32_t))
            return false;

        struct CallFrame
        {
            X86Context& Live;
            X86Context Saved;

            ~CallFrame()
            {
                Live = Saved;
            }
        } frame{ ctx, ctx };

        for (std::size_t i = 0; i < registerCount; ++i)
        {
            const auto& argument = registers[i];
            switch (argument.Register)
            {
            case blackout::GuestRegister::EAX:
                ctx.eax = argument.Value;
                break;
            case blackout::GuestRegister::EBX:
                ctx.ebx = argument.Value;
                break;
            case blackout::GuestRegister::ECX:
                ctx.ecx = argument.Value;
                break;
            case blackout::GuestRegister::EDX:
                ctx.edx = argument.Value;
                break;
            case blackout::GuestRegister::ESI:
                ctx.esi = argument.Value;
                break;
            case blackout::GuestRegister::EDI:
                ctx.edi = argument.Value;
                break;
            case blackout::GuestRegister::EBP:
                ctx.ebp = argument.Value;
                break;
            default:
                return false;
            }
        }
        ctx.esp -= static_cast<std::uint32_t>(count * sizeof(std::uint32_t));
        if (count)
            std::memcpy(kernel::HostPtr(ctx.esp), words, count * sizeof(std::uint32_t));
        ctx.esp -= sizeof(std::uint32_t);
        kernel::W32(ctx.esp, 0xFFFFFFF0u);
        function(&ctx, mem::Base());
        result->Integer = (std::uint64_t(ctx.edx) << 32) | ctx.eax;
        result->Floating = ctx.st[ctx.top & 7];
        return true;
    }
}
