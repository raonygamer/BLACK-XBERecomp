#include "apu/Mixer.hpp"
#include "d3d/Direct3D.hpp"
#include "dsound/DirectSound.hpp"
#include "nv2a/GPU.hpp"
#include "platform/AudioOutput.hpp"
#include "platform/Gamepads.hpp"
#include "platform/Paths.hpp"
#include "platform/Window.hpp"
#include "render/RendererFactory.hpp"
#include "xinput/XInput.hpp"

#include <bjit/Recompiler.hpp>
#include <bkrnl/Kernel.hpp>

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <optional>
#include <print>
#include <string_view>
#include <thread>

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

    // Where the title's hard disk lives: the platform's per-user data folder.
    std::filesystem::path defaultStorageRoot()
    {
#ifdef _WIN32
        if (const char* appData = std::getenv("LOCALAPPDATA"))
        {
            return std::filesystem::path(appData) / "Blackout" / "Storage";
        }
#else
        if (const char* dataHome = std::getenv("XDG_DATA_HOME"); dataHome && *dataHome)
        {
            return std::filesystem::path(dataHome) / "blackout" / "storage";
        }
        if (const char* home = std::getenv("HOME"))
        {
            return std::filesystem::path(home) / ".local" / "share" / "blackout" / "storage";
        }
#endif
        return std::filesystem::current_path() / "storage";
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
    std::filesystem::path storageRoot = defaultStorageRoot();
    std::filesystem::path xbe;
    for (int i = 1; i < argc; i++)
    {
        const std::string_view argument = argv[i];
        if (argument == "--storage" && i + 1 < argc)
        {
            storageRoot = argv[++i];
        }
        else if (xbe.empty())
        {
            xbe = argv[i];
        }
        else
        {
            std::println(stderr, "usage: blackout [--storage <folder for the hard disk>] [path to BLACK's default.xbe]");
            return EXIT_FAILURE;
        }
    }
    // Without one, the game is the disc's files beside blackout.
    if (xbe.empty())
    {
        xbe = blackout::platform::executableDirectory() / "default.xbe";
    }
    try
    {
        bjit::Recompiler recompiler;
        if (auto loaded = recompiler.loadXBE(xbe); !loaded)
        {
            std::println(stderr, "Blackout: {}", loaded.error().Message);
            return EXIT_FAILURE;
        }
        // Twice the console's 640x480 to start with; the image scales to the window.
        const auto window = blackout::platform::Window::create("Blackout", { 1280, 960 });
        const auto renderer = blackout::render::createRenderer(window.get());
        blackout::nv2a::GPU gpu(*renderer);
        // The output opens first: the console's audio setting reports its speakers.
        blackout::apu::Mixer mixer;
        const auto audio = blackout::platform::AudioOutput::open(mixer);
        mixer.setSurround(audio->channels() >= blackout::apu::SpeakerCount);
        // Opened on the main thread, whose event loop keeps the controllers current.
        const auto gamepads = blackout::platform::Gamepads::open();
        bkrnl::KernelOptions options;
        options.Speakers = mixer.surround() ? bkrnl::SpeakerLayout::Surround : bkrnl::SpeakerLayout::Stereo;
        options.DiscRoot = std::filesystem::absolute(xbe).parent_path();
        options.StorageRoot = std::move(storageRoot);
        auto kernel = bkrnl::Kernel::attach(recompiler, std::move(options));
        if (!kernel)
        {
            std::println(stderr, "Blackout: {}", kernel.error().Message);
            return EXIT_FAILURE;
        }
        // Declared after the kernel, so that it stops the title before the kernel goes.
        blackout::d3d::Direct3D direct3D(recompiler, *kernel, gpu);
        blackout::dsound::DirectSound directSound(recompiler, *kernel, mixer);
        blackout::xinput::XInput xinput(recompiler, *kernel, gamepads.get());
        if (auto started = kernel->start(); !started)
        {
            std::println(stderr, "Blackout: {}", started.error().Message);
            return EXIT_FAILURE;
        }
        // The title runs on threads of its own; the main thread serves the window until the
        // title stops or the user closes it.
        std::optional<bjit::Result<bjit::StopInfo>> stop;
        if (window)
        {
            std::thread waiter([&]
            {
                stop = recompiler.waitForStop();
                window->stop();
            });
            if (window->run())
            {
                recompiler.requestStop();
            }
            waiter.join();
        }
        else
        {
            stop = recompiler.waitForStop();
        }
        if (!*stop)
        {
            std::println(stderr, "Blackout: {}", stop->error().Message);
            return EXIT_FAILURE;
        }
        printStop(**stop);
    }
    catch (const std::exception& error)
    {
        std::println(stderr, "Blackout: {}", error.what());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
