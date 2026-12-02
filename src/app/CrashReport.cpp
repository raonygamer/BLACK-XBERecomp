// Portions adapted from XboxXBE-Recomp. See licenses/XboxXBE-Recomp.txt.
#include "CrashReport.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "app/app.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include <csignal>
#include <dbghelp.h>

namespace app
{
    namespace
    {
        LONG WINAPI reportException(EXCEPTION_POINTERS* exception)
        {
            if (auto* thread = kernel::Current(); exception && thread && thread->ctx)
            {
                const auto& record = *exception->ExceptionRecord;
                LOGE("exception %08lX at %p on guest thread %X", record.ExceptionCode, record.ExceptionAddress, thread->id);
                if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2)
                {
                    const auto address = record.ExceptionInformation[1];
                    LOGE("  %s %llX, guest %08llX", record.ExceptionInformation[0] ? "write" : "read", address, address - reinterpret_cast<uintptr_t>(kernel::g_base));
                }
                kernel::LogGuestStack(*thread->ctx, 256);
            }
            const auto directory = ExeDir() / "CrashDumps";
            CreateDirectoryW(directory.c_str(), nullptr);
            SYSTEMTIME time{};
            GetLocalTime(&time);
            wchar_t filename[96]{};
            swprintf_s(filename, L"%ls.%04u.%02u.%02u_%02u.%02u.%02u.dmp", kGame.name, time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
            const HANDLE file = CreateFileW((directory / filename).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                MINIDUMP_EXCEPTION_INFORMATION info{ GetCurrentThreadId(), exception, FALSE };
                constexpr auto flags = static_cast<MINIDUMP_TYPE>(MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
                MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, flags, exception ? &info : nullptr, nullptr, nullptr);
                CloseHandle(file);
            }
            logx::Flush();
            return EXCEPTION_CONTINUE_SEARCH;
        }
    }

    void CrashReport::install()
    {
        SetUnhandledExceptionFilter(reportException);
        std::signal(SIGABRT, [](int)
        {
            reportException(nullptr);
        });
    }
}
