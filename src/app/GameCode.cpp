// The recompiled game code is built on the player's PC, so a release carries none of it: xbe_recomp translates each
// xbe of GameInfo::images to C++, clang compiles that and lld links it into <exe>.dll beside the executables, all from
// the compiler folder. The first start does this behind a progress window. Finished objects are kept, so a closed window
// or a crash loses only the files in progress and the next start carries on.
#include "app/compiler/CodeBuild.hpp"
#include "app/compiler/CompilerWindow.hpp"
#include "core/log.h"
#include "image_symbols.h"

namespace dispatch
{
    bool Load(const std::filesystem::path& dll); // cpu/dispatch.cpp
}

namespace app
{

    bool PrepareGameCode(const GameFiles& game)
    {
        // one build at a time: a second copy of the game started meanwhile waits for it, then finds the DLL current
        std::wstring mutex_name = std::wstring(kGame.name) + L"-GameCode";
        HANDLE lock = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
        WaitForSingleObject(lock, INFINITE);
        std::vector<compiler::Image> images = compiler::installedImages();
        std::vector<compiler::Target> stale = compiler::staleTargets(game, images);
        for (const compiler::Target& target : stale) LOGR("Game code: building %ls.dll", target.Image->Exe.c_str());
        bool built = stale.empty() || compiler::buildWithWindow(stale);
        ReleaseMutex(lock);
        CloseHandle(lock);
        if (!built)
            return false;
        for (const compiler::Image& image : images)
            if (image.XBE == IMAGE_XBE && dispatch::Load(compiler::codeDLL(image)))
                return true;
        MessageBoxW(nullptr, L"The game's code could not be loaded, see the log in the logs folder.", kGame.title, MB_ICONERROR);
        return false;
    }

} // namespace app
