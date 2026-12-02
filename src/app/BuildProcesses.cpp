#include "BuildProcesses.hpp"
#include "core/log.h"
#include <algorithm>

namespace app
{
    BuildProcesses::BuildProcesses(const std::filesystem::path& log)
    {
        m_Job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!m_Job || !SetInformationJobObject(m_Job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        {
            LOGE("game code: could not configure compiler job (%lu)", GetLastError());
            return;
        }

        SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
        m_Log = CreateFileW(log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (m_Log == INVALID_HANDLE_VALUE)
            LOGE("game code: could not open compiler log (%lu)", GetLastError());
    }

    BuildProcesses::~BuildProcesses()
    {
        if (m_Job)
            CloseHandle(m_Job);
        // Closing the job initiates termination. Release the build lock only after the workers have stopped writing.
        for (auto child : m_Children)
            if (child)
            {
                WaitForSingleObject(child, INFINITE);
                CloseHandle(child);
            }
        if (m_Log != INVALID_HANDLE_VALUE)
            CloseHandle(m_Log);
    }

    bool BuildProcesses::ready() const
    {
        return m_Log != INVALID_HANDLE_VALUE;
    }

    HANDLE BuildProcesses::start(std::wstring command, const std::filesystem::path& directory)
    {
        const auto slot = std::ranges::find(m_Children, nullptr);
        if (!ready() || slot == m_Children.end())
            return nullptr;
        STARTUPINFOW startup{ sizeof(startup) };
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = startup.hStdError = m_Log;
        PROCESS_INFORMATION process{};
        constexpr DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS;
        if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, flags, nullptr, directory.c_str(), &startup, &process))
        {
            LOGE("game code: could not start %ls (%lu)", command.c_str(), GetLastError());
            return nullptr;
        }
        const bool assigned = AssignProcessToJobObject(m_Job, process.hProcess);
        if (!assigned || ResumeThread(process.hThread) == DWORD(-1))
        {
            LOGE("game code: could not %s compiler process (%lu)", assigned ? "resume" : "assign", GetLastError());
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, INFINITE);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            return nullptr;
        }
        CloseHandle(process.hThread);
        *slot = process.hProcess;
        return process.hProcess;
    }

    DWORD BuildProcesses::finish(HANDLE process)
    {
        const auto slot = std::ranges::find(m_Children, process);
        DWORD code{};
        if (!process || slot == m_Children.end() || !GetExitCodeProcess(process, &code))
            return 1;
        CloseHandle(process);
        *slot = nullptr;
        return code;
    }

    bool BuildProcesses::waitAll(std::span<const HANDLE> processes, const std::atomic<bool>& cancelled) const
    {
        while (!cancelled)
        {
            const DWORD status = WaitForMultipleObjects(static_cast<DWORD>(processes.size()), processes.data(), TRUE, 250);
            if (status == WAIT_OBJECT_0)
                return !cancelled;
            if (status != WAIT_TIMEOUT)
            {
                LOGE("game code: waiting for compiler processes failed (%lu)", GetLastError());
                break;
            }
        }
        return false;
    }
}
