// The build of the recompiled game code, and the state the compiler window shows of it
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "app/app.h"

namespace app::compiler
{

    namespace fs = std::filesystem;

    // an executable and the xbe recompiled into it, from GameInfo::images, with the config that names that xbe
    struct Image
    {
        std::wstring Exe;
        std::string XBE;
        fs::path Config;
    };

    enum class Stage
    {
        Translating,
        Compiling,
        Linking,
        Ready
    };

    // written by the build thread, read by the window
    struct Progress
    {
        std::atomic<Stage> Stage{ Stage::Translating };
        std::atomic<uint64_t> BytesDone{ 0 };
        std::atomic<uint64_t> BytesTotal{ 0 };
        std::atomic<uint32_t> FilesDone{ 0 };
        std::atomic<uint32_t> FilesTotal{ 0 };
        std::atomic<uint32_t> FirstWave{ 1 };   // files compiled before the time left is worth showing
        std::atomic<int64_t> CompileStart{ 0 }; // steady clock ms
        std::atomic<bool> Cancel{ false };
    };

    // an image to build, with what its finished DLL is stamped with
    struct Target
    {
        const Image* Image = nullptr;
        std::vector<uint8_t> XBE;
        std::string Stamp;
    };

    extern Progress BuildProgress;    // written by the build thread, read by the window
    extern std::wstring BuildFailure; // the step that failed, written by the build thread before it ends

    int64_t nowMs();

    fs::path compilerDir();

    std::vector<Image> installedImages();

    fs::path codeDLL(const Image& image);

    fs::path compileLog();

    // keeps the failed step for the message the player sees; false, to return
    bool recordFailure(const std::wstring& what);

    std::vector<Target> staleTargets(const GameFiles& game, const std::vector<Image>& images);

    bool build(std::vector<Target>& targets);

    // what stops a build before it starts, for the player to fix; empty when nothing does
    std::wstring buildBlocker(const std::vector<Target>& targets);

} // namespace app::compiler
