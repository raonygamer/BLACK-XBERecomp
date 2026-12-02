#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace app
{
    class GameWindow
    {
    public:
        GameWindow(HINSTANCE instance, bool splash, bool handover);
        ~GameWindow();
        GameWindow(const GameWindow&) = delete;
        GameWindow& operator=(const GameWindow&) = delete;
        int pump();

    private:
        static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM word, LPARAM parameter);
    };
}
