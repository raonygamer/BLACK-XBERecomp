// Portions adapted from XboxXBE-Recomp. See licenses/XboxXBE-Recomp.txt.
#include "GameSession.hpp"
#include "CrashReport.hpp"
#include "GameWindow.hpp"
#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/kernel.h"
#include <algorithm>
#include <cwchar>
#include <stdexcept>
#include <timeapi.h>

namespace app
{
    std::filesystem::path ExeDir()
    {
        std::wstring path(32768, L'\0');
        const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!size || size >= path.size())
            throw std::runtime_error("Could not locate the game executable.");
        path.resize(size);
        return std::filesystem::path(path).parent_path();
    }

    int Instance()
    {
        static const int s_Instance = []
        {
            const auto* argument = std::wcsstr(GetCommandLineW(), L"--instance");
            return argument ? std::clamp(_wtoi(argument + 10), 0, 8) : 0;
        }();
        return s_Instance;
    }

    int GameSession::run(HINSTANCE instance)
    {
        CrashReport::install();
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const bool relaunched = std::wcsstr(GetCommandLineW(), L"--relaunched") != nullptr;
        const int index = Instance();
        std::string log = kGame.log;
        if (index > 1)
            log += "-" + std::to_string(index);
        logx::Init((ExeDir() / "logs").string(), log, relaunched);
        if (relaunched && !logx::kVerbose)
            LOGR("Relaunched: %s", IMAGE_XBE);
        else
            LogSystem();

        GameFiles game;
        if (!FindGame(game) || !PrepareGameCode(game))
            return 1;

        const bool splash = OpenSplash();
        const bool handover = StartHandover();
        GameWindow window(instance, splash, handover);
        input::Init();
        if (index)
        {
            const auto title = std::wstring(kGame.title) + L" [" + std::to_wstring(index) + L"]";
            SetWindowTextW(static_cast<HWND>(Window()), title.c_str());
        }
        const auto hdd = ExeDir() / (index > 1 ? L"hdd" + std::to_wstring(index) : L"hdd");
        timeBeginPeriod(1);
        if (!kernel::Boot(std::move(game.xbe), IMAGE_XBE, game.dir.string(), hdd.string()))
        {
            timeEndPeriod(1);
            MessageBoxW(static_cast<HWND>(Window()), L"The game failed to start. See the log in the logs folder.", kGame.short_title, MB_ICONERROR);
            return 1;
        }
        const int status = window.pump();
        timeEndPeriod(1);
        logx::Flush();
        kernel::Shutdown(status);
    }
}
