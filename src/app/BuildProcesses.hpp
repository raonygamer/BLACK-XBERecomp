#pragma once
#include <array>
#include <atomic>
#include <filesystem>
#include <span>
#include <string>
#include <windows.h>

namespace app
{
    class BuildProcesses
    {
    public:
        explicit BuildProcesses(const std::filesystem::path& log);
        ~BuildProcesses();
        BuildProcesses(const BuildProcesses&) = delete;
        BuildProcesses& operator=(const BuildProcesses&) = delete;
        bool ready() const;
        HANDLE start(std::wstring command, const std::filesystem::path& directory);
        DWORD finish(HANDLE process);
        bool waitAll(std::span<const HANDLE> processes, const std::atomic<bool>& cancelled) const;

    private:
        HANDLE m_Job{};
        HANDLE m_Log = INVALID_HANDLE_VALUE;
        std::array<HANDLE, MAXIMUM_WAIT_OBJECTS> m_Children{};
    };
}
