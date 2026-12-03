// The window shown while the game code builds
#include "app/compiler/CompilerWindow.hpp"

#include <xinput.h>

#include <algorithm>
#include <fstream>
#include <thread>

#include <SDL3/SDL.h>

#include "core/input.h"
#include "core/log.h"

namespace app::compiler
{

    namespace
    {

        // the F10 panel's colours
        constexpr COLORREF s_Background = RGB(9, 8, 6);
        constexpr COLORREF s_Text = RGB(230, 224, 214);
        constexpr COLORREF s_Dim = RGB(158, 148, 128);
        constexpr COLORREF s_BarEmpty = RGB(31, 26, 18);
        constexpr COLORREF s_BarFull = RGB(184, 148, 77);

        HWND s_Window = nullptr;
        bool s_Start = false;          // the player picked Start once the game was ready
        bool s_DeleteCompiler = false; // ticked on the ready page
        uint64_t s_CompilerBytes = 0;
        constexpr UINT s_BuildDone = WM_APP + 1;

        std::wstring stageText()
        {
            switch (BuildProgress.Stage.load())
            {
            case Stage::Translating:
                return L"Translating the game's code";
            case Stage::Compiling:
                return L"Compiling the game's code, file " +
                       std::to_wstring(std::min(BuildProgress.FilesDone + 1, BuildProgress.FilesTotal.load())) + L" of " +
                       std::to_wstring(BuildProgress.FilesTotal);
            case Stage::Linking:
                return L"Linking the game's code";
            default:
                return L"Start the game now?";
            }
        }

        // from the rate the files compiled so far went at, once every compiler has finished one
        std::wstring timeLeftText()
        {
            if (BuildProgress.Stage != Stage::Compiling)
                return {};
            uint64_t done = BuildProgress.BytesDone;
            if (BuildProgress.FilesDone < BuildProgress.FirstWave || !done)
                return L"Working out the time left";
            double elapsed = double(nowMs() - BuildProgress.CompileStart);
            double left = elapsed * double(BuildProgress.BytesTotal - done) / double(done);
            int minutes = int(left / 60000.0 + 0.5);
            if (minutes < 1)
                return L"Less than a minute left";
            return L"About " + std::to_wstring(minutes) + (minutes == 1 ? L" minute left" : L" minutes left");
        }

        float fraction()
        {
            switch (BuildProgress.Stage.load())
            {
            case Stage::Translating:
                return 0.0f;
            case Stage::Compiling:
                return BuildProgress.BytesTotal ? float(BuildProgress.BytesDone) / float(BuildProgress.BytesTotal) : 0.0f;
            default:
                return 1.0f;
            }
        }

        void drawLine(HDC dc, RECT row, const std::wstring& text, COLORREF color, UINT align)
        {
            SetTextColor(dc, color);
            DrawTextW(dc, text.c_str(), int(text.size()), &row, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }

        void fillBox(HDC dc, const RECT& box, COLORREF color)
        {
            HBRUSH brush = CreateSolidBrush(color);
            FillRect(dc, &box, brush);
            DeleteObject(brush);
        }

        // top to bottom: a heading, the stage, the bar, then the percentage and time left, or the buttons once ready
        struct Layout
        {
            RECT Heading;
            RECT Stage;
            RECT Bar;
            RECT Bottom;
            RECT Start;
            RECT Exit;
            RECT DeleteToggle;
        };

        Layout arrange(const RECT& client, int unit)
        {
            Layout l;
            l.Heading = { client.left + unit, client.top + unit, client.right - unit, client.top + unit * 3 };
            l.Stage = l.Heading;
            OffsetRect(&l.Stage, 0, unit * 2);
            l.Bar = { l.Stage.left, l.Stage.bottom + unit / 2, l.Stage.right, l.Stage.bottom + unit / 2 + unit };
            l.Bottom = { l.Bar.left, l.Bar.bottom + unit / 2, l.Bar.right, l.Bar.bottom + unit / 2 + unit * 2 };
            l.Exit = { l.Bottom.right - unit * 8, l.Bottom.top, l.Bottom.right, l.Bottom.bottom };
            l.Start = { l.Exit.left - unit * 9, l.Bottom.top, l.Exit.left - unit, l.Bottom.bottom };
            l.DeleteToggle = { l.Bottom.left, l.Bottom.top, l.Start.left - unit, l.Bottom.bottom };
            return l;
        }

        // how lit each ready page control is, 0 to 1, fading with the cursor over it
        struct Glow
        {
            float Start = 0;
            float Exit = 0;
            float Toggle = 0;
        };

        Glow s_Glow;
        bool s_Pad = false; // a controller is connected, so the labels name its buttons
        constexpr float s_FadeMs = 120.0f;

        COLORREF mix(COLORREF from, COLORREF to, float t)
        {
            auto channel = [t](int a, int b)
            {
                return BYTE(a + (b - a) * t + 0.5f);
            };
            return RGB(channel(GetRValue(from), GetRValue(to)), channel(GetGValue(from), GetGValue(to)), channel(GetBValue(from), GetBValue(to)));
        }

        // the controller button that presses a control, shown only with a controller connected
        std::wstring buttonLabel(const std::wstring& text, const wchar_t* button)
        {
            return s_Pad ? text + L" (" + button + L")" : text;
        }

        void paintButton(HDC dc, const RECT& box, const std::wstring& text, float glow)
        {
            fillBox(dc, box, mix(s_BarEmpty, s_BarFull, glow));
            drawLine(dc, box, text, mix(s_Text, s_Background, glow), DT_CENTER);
        }

        void paintChoices(HDC dc, const Layout& l, int unit)
        {
            paintButton(dc, l.Start, buttonLabel(L"Start", L"A"), s_Glow.Start);
            paintButton(dc, l.Exit, buttonLabel(L"Exit", L"B"), s_Glow.Exit);
            int middle = (l.DeleteToggle.top + l.DeleteToggle.bottom) / 2;
            RECT box{ l.DeleteToggle.left, middle - unit / 2, l.DeleteToggle.left + unit, middle + unit / 2 };
            fillBox(dc, box, mix(s_BarEmpty, s_BarFull, s_Glow.Toggle));
            InflateRect(&box, -unit / 4, -unit / 4);
            if (s_DeleteCompiler)
                fillBox(dc, box, mix(s_BarFull, s_Background, s_Glow.Toggle));
            RECT label = l.DeleteToggle;
            label.left += unit * 3 / 2;
            std::wstring megabytes = std::to_wstring(s_CompilerBytes >> 20);
            drawLine(dc, label, buttonLabel(L"Delete the compiler files, " + megabytes + L" MB", L"X"), s_Text, DT_LEFT);
        }

        void paint(HDC dc, const RECT& client, int unit)
        {
            Layout l = arrange(client, unit);
            bool ready = BuildProgress.Stage == Stage::Ready;
            fillBox(dc, client, s_Background);
            SetBkMode(dc, TRANSPARENT);
            const wchar_t* heading = ready ? L"The game is ready." : L"Preparing the game for this PC. This only happens once.";
            drawLine(dc, l.Heading, heading, s_Text, DT_LEFT);
            drawLine(dc, l.Stage, stageText(), s_Dim, DT_LEFT);
            fillBox(dc, l.Bar, s_BarEmpty);
            RECT filled = l.Bar;
            filled.right = l.Bar.left + LONG(float(l.Bar.right - l.Bar.left) * fraction());
            fillBox(dc, filled, s_BarFull);
            if (ready)
            {
                paintChoices(dc, l, unit);
                return;
            }
            drawLine(dc, l.Bottom, std::to_wstring(int(fraction() * 100.0f)) + L"%", s_Dim, DT_LEFT);
            drawLine(dc, l.Bottom, timeLeftText(), s_Dim, DT_RIGHT);
        }

        int unit(HWND hwnd)
        {
            return MulDiv(10, GetDpiForWindow(hwnd), 96);
        }

        // painted off screen, then copied, so the bar does not flicker
        void paintWindow(HWND hwnd)
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            RECT client;
            GetClientRect(hwnd, &client);
            HDC memory = CreateCompatibleDC(dc);
            HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
            HGDIOBJ old_bitmap = SelectObject(memory, bitmap);
            HGDIOBJ old_font = SelectObject(memory, reinterpret_cast<HFONT>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)));
            paint(memory, client, unit(hwnd));
            BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old_font);
            SelectObject(memory, old_bitmap);
            DeleteObject(bitmap);
            DeleteDC(memory);
            EndPaint(hwnd, &ps);
        }

        // what the compiler folder holds, shown beside the delete box
        uint64_t compilerBytes()
        {
            uint64_t bytes = 0;
            std::error_code ec;
            for (auto& e : fs::recursive_directory_iterator(compilerDir(), ec))
                if (e.is_regular_file(ec))
                    bytes += e.file_size(ec);
            return bytes;
        }

        // the game runs from the DLLs alone; a later release brings the compiler again
        void deleteCompiler()
        {
            std::error_code ec;
            fs::remove_all(compilerDir(), ec);
            if (ec)
                LOGE("Game code: deleting the compiler folder failed: %s", ec.message().c_str());
            else
                LOGR("Game code: compiler folder deleted");
        }

        void closeWindowWith(HWND hwnd, bool start)
        {
            s_Start = start;
            if (BuildProgress.Stage == Stage::Ready && s_DeleteCompiler)
                deleteCompiler();
            DeleteObject(reinterpret_cast<HFONT>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)));
            DestroyWindow(hwnd);
        }

        // once ready: Start or Enter starts the game, Exit, Escape or the close button leaves, Space ticks the delete box
        void onClick(HWND hwnd, LPARAM lp)
        {
            if (BuildProgress.Stage != Stage::Ready)
                return;
            RECT client;
            GetClientRect(hwnd, &client);
            Layout l = arrange(client, unit(hwnd));
            POINT at{ short(LOWORD(lp)), short(HIWORD(lp)) };
            if (PtInRect(&l.Start, at))
                closeWindowWith(hwnd, true);
            else if (PtInRect(&l.Exit, at))
                closeWindowWith(hwnd, false);
            else if (PtInRect(&l.DeleteToggle, at))
                s_DeleteCompiler = !s_DeleteCompiler;
        }

        float approach(float glow, bool lit, float step)
        {
            return lit ? std::min(glow + step, 1.0f) : std::max(glow - step, 0.0f);
        }

        // read with each repaint: the cursor, so leaving the window or another window over it unlights too, and controllers
        void updateReadyPage(HWND hwnd)
        {
            static int64_t s_Last = nowMs();
            int64_t now = nowMs();
            float step = float(now - s_Last) / s_FadeMs;
            s_Last = now;
            s_Pad = SDL_HasGamepad();
            POINT at;
            GetCursorPos(&at);
            bool over = WindowFromPoint(at) == hwnd;
            ScreenToClient(hwnd, &at);
            RECT client;
            GetClientRect(hwnd, &client);
            Layout l = arrange(client, unit(hwnd));
            s_Glow.Start = approach(s_Glow.Start, over && PtInRect(&l.Start, at), step);
            s_Glow.Exit = approach(s_Glow.Exit, over && PtInRect(&l.Exit, at), step);
            s_Glow.Toggle = approach(s_Glow.Toggle, over && PtInRect(&l.DeleteToggle, at), step);
        }

        // a controller's A starts, B leaves and X ticks the delete box, once ready; on the press, not the hold
        void pollController(HWND hwnd)
        {
            static uint16_t s_Held = 0;
            uint16_t now = input::HeldOnAnyController();
            uint16_t pressed = now & ~s_Held;
            s_Held = now;
            if (BuildProgress.Stage != Stage::Ready)
                return;
            if (pressed & XINPUT_GAMEPAD_X)
                s_DeleteCompiler = !s_DeleteCompiler;
            if (pressed & XINPUT_GAMEPAD_A)
                closeWindowWith(hwnd, true);
            else if (pressed & XINPUT_GAMEPAD_B)
                closeWindowWith(hwnd, false);
        }

        LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
        {
            bool ready = BuildProgress.Stage == Stage::Ready;
            switch (msg)
            {
            case WM_PAINT:
                paintWindow(hwnd);
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_TIMER:
                if (ready)
                    updateReadyPage(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                pollController(hwnd);
                return 0;
            case WM_LBUTTONUP:
                onClick(hwnd, lp);
                return 0;
            case WM_KEYDOWN:
                if (ready && wp == VK_SPACE)
                    s_DeleteCompiler = !s_DeleteCompiler;
                if (ready && (wp == VK_RETURN || wp == VK_ESCAPE))
                    closeWindowWith(hwnd, wp == VK_RETURN);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_CLOSE: {
                if (ready)
                {
                    closeWindowWith(hwnd, false);
                    return 0;
                }
                const wchar_t* question = L"Stop preparing the game? What is done so far is kept, and the next start carries on.";
                if (MessageBoxW(hwnd, question, kGame.title, MB_YESNO | MB_ICONQUESTION) == IDYES)
                    BuildProgress.Cancel = true;
                return 0;
            }
            case s_BuildDone:
                if (!wp)
                {
                    closeWindowWith(hwnd, false); // failed or stopped; ready stays up for the player's pick
                    return 0;
                }
                s_CompilerBytes = compilerBytes();
                FlashWindow(hwnd, TRUE);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        // centred on the primary monitor, sized for its DPI, in the message font
        HWND openWindow()
        {
            HINSTANCE inst = GetModuleHandleW(nullptr);
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.lpfnWndProc = wndProc;
            wc.hInstance = inst;
            wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
            wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
            std::wstring class_name = std::wstring(kGame.name) + L"GameCode";
            wc.lpszClassName = class_name.c_str();
            RegisterClassExW(&wc);
            UINT dpi = GetDpiForSystem();
            DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
            RECT r{ 0, 0, MulDiv(520, dpi, 96), MulDiv(130, dpi, 96) };
            AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
            int w = r.right - r.left;
            int h = r.bottom - r.top;
            int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
            int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
            HWND hwnd = CreateWindowExW(0, wc.lpszClassName, kGame.title, style, x, y, w, h, nullptr, nullptr, inst, nullptr);
            NONCLIENTMETRICSW metrics{ sizeof(metrics) };
            SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(CreateFontIndirectW(&metrics.lfMessageFont)));
            SetTimer(hwnd, 1, 16, nullptr); // the controller and cursor are read with each repaint
            ShowWindow(hwnd, SW_SHOW);
            return hwnd;
        }

        // the last lines of logs\compile.log, where a compiler's error is
        std::wstring compileLogTail()
        {
            constexpr size_t kTailBytes = 1500;
            std::ifstream f(compileLog(), std::ios::binary | std::ios::ate);
            if (!f)
                return {};
            std::streamoff size = f.tellg();
            std::streamoff start = size > std::streamoff(kTailBytes) ? size - std::streamoff(kTailBytes) : 0;
            std::string tail(size_t(size - start), '\0');
            f.seekg(start);
            f.read(tail.data(), std::streamsize(tail.size()));
            if (start)
                tail.erase(0, tail.find('\n') + 1); // from a whole line
            int length = MultiByteToWideChar(CP_UTF8, 0, tail.data(), int(tail.size()), nullptr, 0);
            std::wstring text(size_t(length), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, tail.data(), int(tail.size()), text.data(), length);
            return text;
        }

        void showFailure()
        {
            std::wstring text = L"Preparing the game failed. " + BuildFailure;
            if (std::wstring tail = compileLogTail(); !tail.empty())
                text += L"\n\nThe last lines of the log:\n\n" + tail;
            text += L"\n\nThe full details are in logs\\compile.log.";
            MessageBoxW(nullptr, text.c_str(), kGame.title, MB_ICONERROR);
        }

    } // namespace

    bool buildWithWindow(std::vector<Target>& targets)
    {
        if (std::wstring blocker = buildBlocker(targets); !blocker.empty())
        {
            MessageBoxW(nullptr, blocker.c_str(), kGame.title, MB_ICONERROR);
            return false;
        }
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); // no sleep while it works
        input::Init();
        s_Window = openWindow();
        bool ok = false;
        std::thread worker([&]
        {
            ok = build(targets);
            if (ok)
                BuildProgress.Stage = Stage::Ready;
            PostMessageW(s_Window, s_BuildDone, ok, 0);
        });
        MSG msg;
        while (IsWindow(s_Window) && GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        worker.join();
        SetThreadExecutionState(ES_CONTINUOUS);
        if (!ok && !BuildProgress.Cancel)
            showFailure();
        return ok && s_Start;
    }

} // namespace app::compiler
