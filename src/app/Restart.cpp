#include "app/Restart.hpp"
#include "app/app.h"
#include <stdexcept>
#include <string>
#include <vector>
#include <windows.h>

namespace
{
    constexpr wchar_t s_SessionEvent[] = L"BLACKOUT_SESSION_RESTART_EVENT";
    HANDLE s_RestartEvent = nullptr;
}

namespace app
{
    bool restartGame()
    {
        if (!s_RestartEvent || !SetEvent(s_RestartEvent))
            return false;
        if (PostMessageW(static_cast<HWND>(Window()), WM_CLOSE, 0, 0))
            return true;
        ResetEvent(s_RestartEvent);
        return false;
    }
}

// Steam and Proton track the original process. Keep that process waiting while each
// game session owns the window, and start the next session only after shutdown completes.
extern "C" int WINAPI BlackoutGameMain(HINSTANCE, HINSTANCE, PWSTR, int);

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR arguments, int show)
{
    wchar_t inherited[128]{};
    DWORD size = GetEnvironmentVariableW(s_SessionEvent, inherited, static_cast<DWORD>(std::size(inherited)));
    if (size && size < std::size(inherited))
    {
        SetEnvironmentVariableW(s_SessionEvent, nullptr);
        s_RestartEvent = OpenEventW(EVENT_MODIFY_STATE, FALSE, inherited);
        if (s_RestartEvent)
        {
            try
            {
                return BlackoutGameMain(instance, previous, arguments, show);
            }
            catch (const std::exception& failure)
            {
                MessageBoxA(nullptr, failure.what(), "Blackout startup", MB_ICONERROR);
                return 1;
            }
        }
    }

    std::vector<wchar_t> executable(32768);
    DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length || length >= executable.size())
        return 1;
    auto name = L"Local\\BlackoutSession-" + std::to_wstring(GetCurrentProcessId());
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, name.c_str());
    if (!event)
        return 1;
    DWORD result = 1;
    if (SetEnvironmentVariableW(s_SessionEvent, name.c_str()))
    {
        do
        {
            STARTUPINFOW startup{ sizeof(startup) };
            PROCESS_INFORMATION session{};
            std::wstring command = GetCommandLineW();
            if (!CreateProcessW(executable.data(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &session))
            {
                MessageBoxW(nullptr, L"Could not start the game session.", L"Black", MB_ICONERROR);
                result = 1;
                break;
            }
            CloseHandle(session.hThread);
            WaitForSingleObject(session.hProcess, INFINITE);
            GetExitCodeProcess(session.hProcess, &result);
            CloseHandle(session.hProcess);
        }
        while (result == 0 && WaitForSingleObject(event, 0) == WAIT_OBJECT_0);
    }
    CloseHandle(event);
    return static_cast<int>(result);
}
