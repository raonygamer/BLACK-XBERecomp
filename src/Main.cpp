#include <bjit/Recompiler.hpp>
#include <bkrnl/Kernel.hpp>

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <print>
#include <string_view>

namespace
{
    constexpr const char* reasonName(bjit::StopReason reason)
    {
        switch (reason)
        {
        case bjit::StopReason::None:
            return "none";
        case bjit::StopReason::Fault:
            return "fault";
        case bjit::StopReason::UnsupportedInstruction:
            return "unsupported instruction";
        case bjit::StopReason::UndecodableInstruction:
            return "undecodable instruction";
        case bjit::StopReason::KernelCall:
            return "kernel call";
        case bjit::StopReason::InvalidTarget:
            return "jump outside loaded code";
        case bjit::StopReason::ThreadExit:
            return "thread exit";
        case bjit::StopReason::Terminated:
            return "terminated";
        }
        return "unknown";
    }

    void printStop(const bjit::StopInfo& stop)
    {
        std::print("BLACK stopped: {}", reasonName(stop.Reason));
        if (stop.Reason == bjit::StopReason::KernelCall)
        {
            const std::string_view name = bkrnl::exportName(stop.KernelOrdinal);
            std::print(" (ordinal {}, {})", stop.KernelOrdinal, name.empty() ? "unknown" : name);
        }
        else if (stop.Reason == bjit::StopReason::Fault)
        {
            std::print(" (at {:#010x})", stop.FaultAddress);
        }
        const bjit::RegisterState& r = stop.Registers;
        std::println(" on thread {} at {:#010x} {}", stop.Thread, r.EIP, stop.Instruction);
        std::println("  eax {:08x}  ecx {:08x}  edx {:08x}  ebx {:08x}", r.EAX, r.ECX, r.EDX, r.EBX);
        std::println("  esp {:08x}  ebp {:08x}  esi {:08x}  edi {:08x}", r.ESP, r.EBP, r.ESI, r.EDI);
    }
}

int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--version")
    {
        std::println("Blackout {} (bJIT {}, bKRNL {})", BLACKOUT_VERSION, bjit::version(), bkrnl::version());
        return EXIT_SUCCESS;
    }
    if (argc != 2)
    {
        std::println(stderr, "usage: Blackout <path to BLACK's default.xbe>");
        return EXIT_FAILURE;
    }
    try
    {
        bjit::Recompiler recompiler;
        if (auto loaded = recompiler.loadXBE(argv[1]); !loaded)
        {
            std::println(stderr, "Blackout: {}", loaded.error().Message);
            return EXIT_FAILURE;
        }
        auto kernel = bkrnl::Kernel::attach(recompiler);
        if (!kernel)
        {
            std::println(stderr, "Blackout: {}", kernel.error().Message);
            return EXIT_FAILURE;
        }
        if (auto started = kernel->start(); !started)
        {
            std::println(stderr, "Blackout: {}", started.error().Message);
            return EXIT_FAILURE;
        }
        auto stop = recompiler.waitForStop();
        if (!stop)
        {
            std::println(stderr, "Blackout: {}", stop.error().Message);
            return EXIT_FAILURE;
        }
        printStop(*stop);
    }
    catch (const std::exception& error)
    {
        std::println(stderr, "Blackout: {}", error.what());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
