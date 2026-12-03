// Translation, compilation and linking of the recompiled game code
#include "app/compiler/CodeBuild.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <string_view>
#include <thread>

#include <toml++/toml.hpp>

#include "app/BuildProcesses.hpp"
#include "app/app.h"
#include "core/log.h"
#include "hook_exports.h"
#include "image_symbols.h"
#include "kernel/disc.h"

namespace app::compiler
{

    Progress BuildProgress;
    std::wstring BuildFailure;

    namespace
    {

        namespace fs = std::filesystem;

        // as CMakePresets.json and CMakeLists.txt compile it for build.bat
        constexpr wchar_t s_ClangFlags[] =
            L"-target x86_64-pc-windows-msvc -fms-compatibility-version=19.40 -std=c++23 -O2 -march=x86-64-v2 "
            L"-fno-strict-aliasing -DNDEBUG -DX86_GAME_CODE -nostdinc -nostdinc++ -w";
        constexpr wchar_t s_LinkFlags[] = L"/dll /noentry /nodefaultlib /machine:x64 /opt:noicf";
        constexpr uint64_t s_JobMemory = 512ull << 20; // a compiler's peak on the biggest file is about half of this
        constexpr uint64_t s_DiskNeeded = 1ull << 30;  // both images' sources, objects and DLLs, with room to spare

        // the config in compiler\config whose [xbe] path is this xbe; an included one has no path
        fs::path configFor(const std::string& xbe)
        {
            std::error_code ec;
            for (auto& e : fs::directory_iterator(compilerDir() / "config", ec))
            {
                try
                {
                    toml::table t = toml::parse_file(e.path().string());
                    if (fs::path(t["xbe"]["path"].value_or(std::string())).filename() == xbe)
                        return e.path();
                }
                catch (const toml::parse_error&)
                {
                }
            }
            return {};
        }

        fs::path workDir(const Image& image)
        {
            return compilerDir() / "work" / image.Exe;
        }

        fs::path stampFile(const Image& image)
        {
            return workDir(image) / "built.txt";
        }

        std::wstring quote(const fs::path& path)
        {
            return L"\"" + path.wstring() + L"\"";
        }

        // a DLL serves the executable it was linked against and the xbe it was translated from
        bool stampFor(const Image& image, const std::vector<uint8_t>& xbe, std::string& stamp)
        {
            WIN32_FILE_ATTRIBUTE_DATA exe{};
            fs::path path = ExeDir() / (image.Exe + L".exe");
            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &exe))
                return false;
            uint64_t size = (uint64_t(exe.nFileSizeHigh) << 32) | exe.nFileSizeLow;
            uint64_t time = (uint64_t(exe.ftLastWriteTime.dwHighDateTime) << 32) | exe.ftLastWriteTime.dwLowDateTime;
            stamp = std::to_string(size) + " " + std::to_string(time) + " " + Sha1(xbe);
            return true;
        }

        // build.bat's DLL has no stamp: it is current when newer than the executable it was linked against
        bool current(const Target& target)
        {
            std::error_code ec;
            fs::file_time_type built = fs::last_write_time(codeDLL(*target.Image), ec);
            if (ec)
                return false;
            std::ifstream f(stampFile(*target.Image));
            if (!f)
                return built > fs::last_write_time(ExeDir() / (target.Image->Exe + L".exe"), ec);
            std::string line;
            return std::getline(f, line) && line == target.Stamp;
        }

        // an image's xbe from the game in assets: the extracted file, else the mounted disc image
        bool readXBE(const GameFiles& game, const char* name, std::vector<uint8_t>& out)
        {
            if (std::string_view(name) == IMAGE_XBE)
            {
                out = game.xbe;
                return true;
            }
            std::ifstream f(game.dir / name, std::ios::binary);
            if (f)
            {
                out.assign(std::istreambuf_iterator<char>(f), {});
                return true;
            }
            const kernel::Disc* disc = kernel::MountedDisc();
            return disc && disc->Load(name, out);
        }

        // a source to compile and the object it makes
        struct Job
        {
            fs::path Source;
            fs::path Object;
            uint64_t Bytes = 0;
        };

        uint32_t partitionCount(const Image& image)
        {
            try
            {
                toml::table t = toml::parse_file(image.Config.string());
                return uint32_t(t["xbe"]["partitions"].value_or(int64_t(0)));
            }
            catch (const toml::parse_error&)
            {
                return 0;
            }
        }

        // the newest of what every object of an image is built from besides its own source
        fs::file_time_type sharedInputsTime(const Image& image)
        {
            std::error_code ec;
            fs::file_time_type newest = fs::last_write_time(workDir(image) / "x86_recomp_shared.h", ec);
            newest = std::max(newest, fs::last_write_time(compilerDir() / "clang.exe", ec));
            for (auto& e : fs::recursive_directory_iterator(compilerDir() / "include", ec))
                newest = std::max(newest, e.last_write_time(ec));
            return newest;
        }

        // the image's sources whose object is missing or older than what it is built from
        void addJobs(const Image& image, std::vector<Job>& jobs)
        {
            fs::path work = workDir(image);
            std::vector<std::string> names{ "x86_func_mapping" };
            for (uint32_t i = 0; i < partitionCount(image); i++) names.push_back("x86_recomp." + std::to_string(i));
            fs::file_time_type shared = sharedInputsTime(image);
            for (const std::string& name : names)
            {
                Job job{ work / (name + ".cpp"), work / (name + ".obj") };
                std::error_code ec;
                job.Bytes = fs::file_size(job.Source, ec);
                fs::file_time_type built = fs::last_write_time(job.Object, ec);
                if (!ec && built > shared && built > fs::last_write_time(job.Source, ec))
                    continue;
                jobs.push_back(std::move(job));
            }
        }

        // compilers that run at once: one a logical processor, as many as the free memory holds
        size_t workerSlots()
        {
            MEMORYSTATUSEX mem{ sizeof(mem) };
            GlobalMemoryStatusEx(&mem);
            size_t by_memory = size_t(mem.ullAvailPhys / s_JobMemory);
            size_t by_cpu = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
            return std::clamp<size_t>(std::min(by_memory, by_cpu), 1, MAXIMUM_WAIT_OBJECTS);
        }

        // xbe_recomp writes each image's C++ into its work folder, the images side by side
        bool translate(std::vector<Target>& targets, BuildProcesses& run)
        {
            std::vector<HANDLE> processes;
            for (Target& target : targets)
            {
                fs::path work = workDir(*target.Image);
                fs::path xbe = work / target.Image->XBE;
                std::ofstream(xbe, std::ios::binary).write(reinterpret_cast<const char*>(target.XBE.data()), target.XBE.size());
                std::wstring command = quote(compilerDir() / "xbe_recomp.exe") + L" " + quote(target.Image->Config);
                command += L" " + quote(xbe) + L" " + quote(work) + L" --xdk " + quote(compilerDir() / "xdk");
                HANDLE process = run.start(command, work);
                if (!process)
                    return recordFailure(L"xbe_recomp.exe could not be started.");
                processes.push_back(process);
            }
            if (!run.waitAll(processes, BuildProgress.Cancel))
                return false;
            bool ok = true;
            constexpr DWORD kDllNotFound = 0xC0000135; // STATUS_DLL_NOT_FOUND, the process never started
            const wchar_t* missing_runtime = L"xbe_recomp.exe needs msvcp140.dll and vcruntime140.dll beside it in the compiler folder. Extract the whole release again, then start the game.";
            for (size_t i = 0; i < processes.size(); i++)
            {
                DWORD code = run.finish(processes[i]);
                const std::string& xbe = targets[i].Image->XBE;
                if (code == kDllNotFound)
                    ok = recordFailure(missing_runtime);
                else if (code)
                    ok = recordFailure(L"Translating " + std::wstring(xbe.begin(), xbe.end()) + L" failed.");
            }
            return ok;
        }

        std::wstring compileCommand(const Job& job)
        {
            fs::path include = compilerDir() / "include";
            std::wstring command = quote(compilerDir() / "clang.exe") + L" " + s_ClangFlags;
            command += L" -isystem " + quote(include / "freestanding") + L" -I" + quote(include) + L" -c ";
            return command + job.Source.filename().wstring() + L" -o " + job.Object.filename().wstring() + L".tmp";
        }

        // an object is written beside its final name and moved there once whole
        bool finishJob(const Job& job, DWORD exitCode)
        {
            std::wstring name = job.Source.parent_path().filename().wstring() + L"\\" + job.Source.filename().wstring();
            if (exitCode != 0)
                return recordFailure(L"Compiling " + name + L" failed.");
            fs::path temp = job.Object;
            temp += ".tmp";
            std::error_code ec;
            fs::rename(temp, job.Object, ec);
            if (ec)
                return recordFailure(L"Saving the compiled " + name + L" failed.");
            BuildProgress.BytesDone += job.Bytes;
            BuildProgress.FilesDone++;
            return true;
        }

        // the biggest files first, as many at once as Slots allows
        bool compile(std::vector<Job>& jobs, BuildProcesses& run)
        {
            std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b)
            {
                return a.Bytes > b.Bytes;
            });
            size_t slots = workerSlots();
            LOGR("Game code: compiling %zu files, %zu at a time", jobs.size(), slots);
            for (const Job& job : jobs) BuildProgress.BytesTotal += job.Bytes;
            BuildProgress.FilesTotal = uint32_t(jobs.size());
            BuildProgress.FirstWave = uint32_t(std::min(slots, jobs.size()));
            BuildProgress.CompileStart = nowMs();
            BuildProgress.Stage = Stage::Compiling;

            std::vector<HANDLE> running;
            std::vector<const Job*> running_jobs;
            size_t next = 0;
            while (next < jobs.size() || !running.empty())
            {
                if (BuildProgress.Cancel)
                    return false;
                for (; running.size() < slots && next < jobs.size(); next++)
                {
                    HANDLE process = run.start(compileCommand(jobs[next]), jobs[next].Source.parent_path());
                    if (!process)
                    {
                        recordFailure(L"clang.exe could not be started.");
                        return false;
                    }
                    running.push_back(process);
                    running_jobs.push_back(&jobs[next]);
                }
                DWORD wait = WaitForMultipleObjects(DWORD(running.size()), running.data(), FALSE, 250);
                if (BuildProgress.Cancel)
                    return false;
                if (wait == WAIT_TIMEOUT)
                    continue;
                size_t done = wait - WAIT_OBJECT_0;
                if (done >= running.size())
                {
                    recordFailure(L"Waiting on the compilers failed.");
                    return false;
                }
                if (!finishJob(*running_jobs[done], run.finish(running[done])))
                    return false;
                running.erase(running.begin() + done);
                running_jobs.erase(running_jobs.begin() + done);
            }
            return true;
        }

        // lld links the objects against the executable's exports into the DLL, then the stamp says what it was built from
        bool link(const Target& target, BuildProcesses& run)
        {
            const Image& image = *target.Image;
            fs::path work = workDir(image);
            std::wstring command = quote(compilerDir() / "lld-link.exe") + L" " + s_LinkFlags + L" /def:exports.def";
            const auto output = codeDLL(image);
            const fs::path pending = output.wstring() + L".tmp";
            command += L" /implib:code.lib /out:" + quote(pending);
            command += L" " + quote(compilerDir() / (image.Exe + L".lib")) + L" x86_func_mapping.obj";
            for (uint32_t i = 0; i < partitionCount(image); i++) command += L" x86_recomp." + std::to_wstring(i) + L".obj";
            std::wstring dll = codeDLL(image).filename().wstring();
            std::vector<HANDLE> process{ run.start(command, work) };
            if (!process[0])
                return recordFailure(L"lld-link.exe could not be started.");
            if (!run.waitAll(process, BuildProgress.Cancel))
                return false;
            if (run.finish(process[0]) != 0)
            {
                std::wstring hint = L" If the game is already running, close it, then start it again.";
                return recordFailure(L"Linking " + dll + L" failed." + hint);
            }
            // An interrupted publish must never pair a new DLL with the previous image’s stamp.
            const auto stamp = stampFile(image);
            const fs::path pendingStamp = stamp.wstring() + L".tmp";
            std::ofstream next(pendingStamp);
            next << target.Stamp << '\n';
            next.close();
            if (!next)
                return recordFailure(L"Writing the game code build stamp failed.");
            std::ofstream invalid(stamp, std::ios::trunc);
            invalid.close();
            if (!invalid)
                return recordFailure(L"Updating the game code build stamp failed.");
            if (!MoveFileExW(pending.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return recordFailure(L"Installing " + dll + L" failed. Close any running copy of the game and retry.");
            if (!MoveFileExW(pendingStamp.c_str(), stamp.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return recordFailure(L"Installing the game code build stamp failed.");
            return true;
        }

    } // namespace

    int64_t nowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    fs::path compilerDir()
    {
        return ExeDir() / "compiler";
    }

    std::vector<Image> installedImages()
    {
        std::vector<Image> images;
        for (auto& [xbe, exe] : kGame.images)
        {
            std::string name = exe;
            images.push_back({ std::wstring(name.begin(), name.end()), xbe, configFor(xbe) });
        }
        return images;
    }

    fs::path codeDLL(const Image& image)
    {
        return ExeDir() / (image.Exe + L".dll");
    }

    fs::path compileLog()
    {
        return ExeDir() / "logs" / "compile.log";
    }

    // keeps the failed step for the message the player sees; false, to return
    bool recordFailure(const std::wstring& what)
    {
        BuildFailure = what;
        LOGE("Game code: %ls", what.c_str());
        return false;
    }

    std::vector<Target> staleTargets(const GameFiles& game, const std::vector<Image>& images)
    {
        std::vector<Target> stale;
        for (const Image& image : images)
        {
            Target target{ &image };
            if (!readXBE(game, image.XBE.c_str(), target.XBE))
            {
                LOGR("Game code: no %s in the game files, %ls is not built", image.XBE.c_str(), image.Exe.c_str());
                continue;
            }
            if (!stampFor(image, target.XBE, target.Stamp) || current(target))
                continue;
            stale.push_back(std::move(target));
        }
        return stale;
    }

    bool build(std::vector<Target>& targets)
    {
        BuildProcesses run(compileLog());
        if (!run.ready())
            return recordFailure(L"The compiler job or compile log could not be opened.");
        if (!translate(targets, run))
            return false;
        std::vector<Job> jobs;
        for (const Target& target : targets) addJobs(*target.Image, jobs);
        if (!compile(jobs, run))
            return false;
        BuildProgress.Stage = Stage::Linking;
        for (const Target& target : targets)
            if (!link(target, run))
                return false;
        return true;
    }

    // what stops a build before it starts, for the player to fix; empty when nothing does
    std::wstring buildBlocker(const std::vector<Target>& targets)
    {
        for (const wchar_t* tool : { L"clang.exe", L"lld-link.exe", L"xbe_recomp.exe" })
        {
            std::error_code ec;
            if (!fs::exists(compilerDir() / tool, ec))
                return L"The compiler folder is missing files. Extract the whole release again, then start the game.";
        }
        for (const Target& target : targets)
        {
            if (target.Image->Config.empty())
                return L"The compiler folder is missing files. Extract the whole release again, then start the game.";
            std::error_code ec;
            fs::create_directories(workDir(*target.Image), ec);
            if (ec)
                return L"The game's folder cannot be written to. Move it somewhere you can write to, such as Documents.";
        }
        ULARGE_INTEGER free{};
        if (GetDiskFreeSpaceExW(compilerDir().c_str(), &free, nullptr, nullptr) && free.QuadPart < s_DiskNeeded)
            return L"Preparing the game needs 1 GB of free space on the drive it is on.";
        return {};
    }

} // namespace app::compiler
