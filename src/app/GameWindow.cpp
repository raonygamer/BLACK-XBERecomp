// Portions adapted from XboxXBE-Recomp. See licenses/XboxXBE-Recomp.txt.
#include "GameWindow.hpp"
#include "WindowOutput.hpp"
#include "app/app.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "kernel/kernel.h"
#include <atomic>
#include <stdexcept>

namespace app
{
    namespace
    {
        std::atomic<HWND> s_Window{};
        constexpr UINT s_ApplyPlacement = WM_APP + 1, s_OpenWindow = WM_APP + 2;
    }

    void* Window()
    {
        return s_Window.load();
    }

    void OpenGameWindow(bool apply)
    {
        SendMessageW(s_Window.load(), s_OpenWindow, apply, 0);
    }

    void ApplyDisplay()
    {
        PostMessageW(s_Window.load(), s_ApplyPlacement, 0, 0);
    }

    GameWindow::GameWindow(HINSTANCE instance, bool splash, bool handover)
    {
        WNDCLASSEXW type{ sizeof(type) };
        type.style = CS_HREDRAW | CS_VREDRAW;
        type.lpfnWndProc = dispatch;
        type.hInstance = instance;
        type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        type.lpszClassName = kGame.name;
        if (!RegisterClassExW(&type))
            throw std::runtime_error("Could not register the game window.");
        const HWND window = CreateWindowExW(0, type.lpszClassName, kGame.title, WS_POPUP, 0, 0, 1280, 720, nullptr, nullptr, instance, nullptr);
        if (!window)
            throw std::runtime_error("Could not create the game window.");
        if (handover || !splash)
            WindowOutput::apply(window);
        if (!handover && !splash)
            ShowWindow(window, SW_SHOW);
    }

    GameWindow::~GameWindow()
    {
        if (const HWND window = s_Window.load())
            DestroyWindow(window);
    }

    LRESULT CALLBACK GameWindow::dispatch(HWND window, UINT message, WPARAM word, LPARAM parameter)
    {
        if (message == WM_NCCREATE)
            s_Window.store(window);
        if (intptr_t result{}; kGame.message && kGame.message(window, message, word, parameter, &result))
            return result;

        switch (message)
        {
        case WM_KEYDOWN:
            if (word == VK_F3)
            {
                gpu::g_capture = true;
                for (auto& thread : kernel::Threads())
                    if (thread->ctx)
                    {
                        LOGI("thread %X", thread->id);
                        kernel::LogGuestStack(*thread->ctx, 32);
                    }
            }
            return 0;
        case WM_ACTIVATE:
            WindowOutput::activate(window, LOWORD(word) != WA_INACTIVE, kernel::g_relaunching);
            break;
        case s_ApplyPlacement:
            if (IsIconic(window))
                ShowWindow(window, SW_RESTORE);
            WindowOutput::apply(window);
            return 0;
        case s_OpenWindow:
            CloseSplash();
            if (word)
                WindowOutput::apply(window);
            ShowWindow(window, SW_SHOW);
            SetForegroundWindow(window);
            return 0;
        case WM_CLOSE:
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            WindowOutput::release();
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            s_Window.store(nullptr);
            break;
        }
        return DefWindowProcW(window, message, word, parameter);
    }

    int GameWindow::pump()
    {
        MSG message{};
        BOOL received{};
        while ((received = GetMessageW(&message, nullptr, 0, 0)) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return received < 0 ? 1 : static_cast<int>(message.wParam);
    }
}
