// The recompiled game code is built on the player's PC, so a release carries none of it: xbe_recomp translates each
// xbe of GameInfo::images to C++, clang compiles that and lld links it into <exe>.dll beside the executables, all from
// the compiler folder. The first start does this behind a progress window. Finished objects are kept, so a closed window
// or a crash loses only the files in progress and the next start carries on.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <string_view>
#include <thread>

#include <toml++/toml.hpp>

#include <SDL3/SDL.h>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "hook_exports.h"
#include "image_symbols.h"
#include "kernel/disc.h"

namespace dispatch
{
    bool Load(const std::filesystem::path& dll); // cpu/dispatch.cpp
}

namespace app
{

    namespace
    {

        namespace fs = std::filesystem;

        // an executable and the xbe recompiled into it, from GameInfo::images, with the config that names that xbe
        struct Image
        {
            std::wstring Exe;
            std::string XBE;
            fs::path Config;
        };

        // as CMakePresets.json and CMakeLists.txt compile it for build.bat
        constexpr wchar_t s_ClangFlags[] =
            L"-target x86_64-pc-windows-msvc -fms-compatibility-version=19.40 -std=c++23 -O2 -march=x86-64-v2 "
            L"-fno-strict-aliasing -DNDEBUG -DX86_GAME_CODE -nostdinc -nostdinc++ -w";
        constexpr wchar_t s_LinkFlags[] = L"/dll /noentry /nodefaultlib /machine:x64 /opt:noicf";
        constexpr uint64_t s_JobMemory = 512ull << 20; // a compiler's peak on the biggest file is about half of this
        constexpr uint64_t s_DiskNeeded = 1ull << 30;  // both images' sources, objects and DLLs, with room to spare

        // the F10 panel's colours
        constexpr COLORREF s_Background = RGB(9, 8, 6);
        constexpr COLORREF s_Text = RGB(230, 224, 214);
        constexpr COLORREF s_Dim = RGB(158, 148, 128);
        constexpr COLORREF s_BarEmpty = RGB(31, 26, 18);
        constexpr COLORREF s_BarFull = RGB(184, 148, 77);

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

        Progress s_Progress;
        std::wstring s_Failure; // the step that failed, written by the build thread before it ends
        HWND s_Window = nullptr;
        bool s_Start = false;          // the player picked Start once the game was ready
        bool s_DeleteCompiler = false; // ticked on the ready page
        uint64_t s_CompilerBytes = 0;
        constexpr UINT s_BuildDone = WM_APP + 1;

        int64_t nowMs()
        {
            using namespace std::chrono;
            return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        }

        fs::path compilerDir()
        {
            return ExeDir() / "compiler";
        }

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

        fs::path workDir(const Image& image)
        {
            return compilerDir() / "work" / image.Exe;
        }

        fs::path codeDll(const Image& image)
        {
            return ExeDir() / (image.Exe + L".dll");
        }

        fs::path stampFile(const Image& image)
        {
            return workDir(image) / "built.txt";
        }

        std::wstring quote(const fs::path& path)
        {
            return L"\"" + path.wstring() + L"\"";
        }

        fs::path compileLog()
        {
            return ExeDir() / "logs" / "compile.log";
        }

        // keeps the failed step for the message the player sees; false, to return
        bool recordFailure(const std::wstring& what)
        {
            s_Failure = what;
            LOGE("Game code: %ls", what.c_str());
            return false;
        }

        // an image to build, with what its finished DLL is stamped with
        struct Target
        {
            const Image* Image = nullptr;
            std::vector<uint8_t> XBE;
            std::string Stamp;
        };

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
            fs::file_time_type built = fs::last_write_time(codeDll(*target.Image), ec);
            if (ec)
                return false;
            std::ifstream f(stampFile(*target.Image));
            if (!f)
                return built > fs::last_write_time(ExeDir() / (target.Image->Exe + L".exe"), ec);
            std::string line;
            return std::getline(f, line) && line == target.Stamp;
        }

        // an image's xbe from the game in assets: the extracted file, else the mounted disc image
        bool readXbe(const GameFiles& game, const char* name, std::vector<uint8_t>& out)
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

        std::vector<Target> staleTargets(const GameFiles& game, const std::vector<Image>& images)
        {
            std::vector<Target> stale;
            for (const Image& image : images)
            {
                Target target{ &image };
                if (!readXbe(game, image.XBE.c_str(), target.XBE))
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

        // starts and waits on the build's processes; closing the job, or this process ending, ends them all
        class Processes
        {
        public:
            Processes()
            {
                m_Job = CreateJobObjectW(nullptr, nullptr);
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
                limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(m_Job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
                SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
                DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE;
                DWORD attributes = FILE_ATTRIBUTE_NORMAL;
                m_Log = CreateFileW(compileLog().c_str(), FILE_APPEND_DATA, share, &inherit, CREATE_ALWAYS, attributes, nullptr);
            }

            ~Processes()
            {
                CloseHandle(m_Job);
                if (m_Log != INVALID_HANDLE_VALUE)
                    CloseHandle(m_Log);
            }

            // null when it did not start; its output goes to logs\compile.log
            HANDLE start(std::wstring command, const fs::path& dir)
            {
                STARTUPINFOW si{ sizeof(si) };
                si.dwFlags = STARTF_USESTDHANDLES;
                si.hStdOutput = m_Log;
                si.hStdError = m_Log;
                PROCESS_INFORMATION pi{};
                DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS;
                if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, flags, nullptr, dir.c_str(), &si, &pi))
                {
                    LOGE("game code: could not start %ls (%lu)", command.c_str(), GetLastError());
                    return nullptr;
                }
                AssignProcessToJobObject(m_Job, pi.hProcess);
                ResumeThread(pi.hThread);
                CloseHandle(pi.hThread);
                return pi.hProcess;
            }

            // closes the process; 0 when it exited cleanly
            static DWORD exitCode(HANDLE process)
            {
                DWORD code = 1;
                GetExitCodeProcess(process, &code);
                CloseHandle(process);
                return code;
            }

            static bool succeeded(HANDLE process)
            {
                return exitCode(process) == 0;
            }

            // false when cancelled, which ends every process of the build
            bool waitAll(std::vector<HANDLE>& processes)
            {
                while (WaitForMultipleObjects(DWORD(processes.size()), processes.data(), TRUE, 250) == WAIT_TIMEOUT)
                    if (s_Progress.Cancel)
                        return cancel();
                return true;
            }

            bool cancel()
            {
                TerminateJobObject(m_Job, 1);
                return false;
            }

        private:
            HANDLE m_Job = nullptr;
            HANDLE m_Log = INVALID_HANDLE_VALUE;
        };

        // xbe_recomp writes each image's C++ into its work folder, the images side by side
        bool translate(std::vector<Target>& targets, Processes& run)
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
            if (!run.waitAll(processes))
                return false;
            bool ok = true;
            constexpr DWORD kDllNotFound = 0xC0000135; // STATUS_DLL_NOT_FOUND, the process never started
            const wchar_t* missing_runtime = L"xbe_recomp.exe needs msvcp140.dll and vcruntime140.dll beside it in the compiler folder. Extract the whole release again, then start the game.";
            for (size_t i = 0; i < processes.size(); i++)
            {
                DWORD code = Processes::exitCode(processes[i]);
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
        bool finishJob(const Job& job, HANDLE process)
        {
            std::wstring name = job.Source.parent_path().filename().wstring() + L"\\" + job.Source.filename().wstring();
            if (!Processes::succeeded(process))
                return recordFailure(L"Compiling " + name + L" failed.");
            fs::path temp = job.Object;
            temp += ".tmp";
            std::error_code ec;
            fs::rename(temp, job.Object, ec);
            if (ec)
                return recordFailure(L"Saving the compiled " + name + L" failed.");
            s_Progress.BytesDone += job.Bytes;
            s_Progress.FilesDone++;
            return true;
        }

        // the biggest files first, as many at once as Slots allows
        bool compile(std::vector<Job>& jobs, Processes& run)
        {
            std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b)
            {
                return a.Bytes > b.Bytes;
            });
            size_t slots = workerSlots();
            LOGR("Game code: compiling %zu files, %zu at a time", jobs.size(), slots);
            for (const Job& job : jobs) s_Progress.BytesTotal += job.Bytes;
            s_Progress.FilesTotal = uint32_t(jobs.size());
            s_Progress.FirstWave = uint32_t(std::min(slots, jobs.size()));
            s_Progress.CompileStart = nowMs();
            s_Progress.Stage = Stage::Compiling;

            std::vector<HANDLE> running;
            std::vector<const Job*> running_jobs;
            size_t next = 0;
            while (next < jobs.size() || !running.empty())
            {
                for (; running.size() < slots && next < jobs.size(); next++)
                {
                    HANDLE process = run.start(compileCommand(jobs[next]), jobs[next].Source.parent_path());
                    if (!process)
                    {
                        recordFailure(L"clang.exe could not be started.");
                        return run.cancel();
                    }
                    running.push_back(process);
                    running_jobs.push_back(&jobs[next]);
                }
                DWORD wait = WaitForMultipleObjects(DWORD(running.size()), running.data(), FALSE, 250);
                if (s_Progress.Cancel)
                    return run.cancel();
                if (wait == WAIT_TIMEOUT)
                    continue;
                size_t done = wait - WAIT_OBJECT_0;
                if (done >= running.size())
                {
                    recordFailure(L"Waiting on the compilers failed.");
                    return run.cancel();
                }
                if (!finishJob(*running_jobs[done], running[done]))
                    return run.cancel();
                running.erase(running.begin() + done);
                running_jobs.erase(running_jobs.begin() + done);
            }
            return true;
        }

        // lld links the objects against the executable's exports into the DLL, then the stamp says what it was built from
        bool link(const Target& target, Processes& run)
        {
            const Image& image = *target.Image;
            fs::path work = workDir(image);
            std::wstring command = quote(compilerDir() / "lld-link.exe") + L" " + s_LinkFlags + L" /def:exports.def";
            command += L" /implib:code.lib /out:" + quote(codeDll(image));
            command += L" " + quote(compilerDir() / (image.Exe + L".lib")) + L" x86_func_mapping.obj";
            for (uint32_t i = 0; i < partitionCount(image); i++) command += L" x86_recomp." + std::to_wstring(i) + L".obj";
            std::wstring dll = codeDll(image).filename().wstring();
            std::vector<HANDLE> process{ run.start(command, work) };
            if (!process[0])
                return recordFailure(L"lld-link.exe could not be started.");
            if (!run.waitAll(process))
                return false;
            if (!Processes::succeeded(process[0]))
            {
                std::wstring hint = L" If the game is already running, close it, then start it again.";
                return recordFailure(L"Linking " + dll + L" failed." + hint);
            }
            std::ofstream(stampFile(image)) << target.Stamp << "\n";
            return true;
        }

        bool build(std::vector<Target>& targets)
        {
            Processes run;
            if (!translate(targets, run))
                return false;
            std::vector<Job> jobs;
            for (const Target& target : targets) addJobs(*target.Image, jobs);
            if (!compile(jobs, run))
                return false;
            s_Progress.Stage = Stage::Linking;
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

        std::wstring stageText()
        {
            switch (s_Progress.Stage.load())
            {
            case Stage::Translating:
                return L"Translating the game's code";
            case Stage::Compiling:
                return L"Compiling the game's code, file " +
                       std::to_wstring(std::min(s_Progress.FilesDone + 1, s_Progress.FilesTotal.load())) + L" of " +
                       std::to_wstring(s_Progress.FilesTotal);
            case Stage::Linking:
                return L"Linking the game's code";
            default:
                return L"Start the game now?";
            }
        }

        // from the rate the files compiled so far went at, once every compiler has finished one
        std::wstring timeLeftText()
        {
            if (s_Progress.Stage != Stage::Compiling)
                return {};
            uint64_t done = s_Progress.BytesDone;
            if (s_Progress.FilesDone < s_Progress.FirstWave || !done)
                return L"Working out the time left";
            double elapsed = double(nowMs() - s_Progress.CompileStart);
            double left = elapsed * double(s_Progress.BytesTotal - done) / double(done);
            int minutes = int(left / 60000.0 + 0.5);
            if (minutes < 1)
                return L"Less than a minute left";
            return L"About " + std::to_wstring(minutes) + (minutes == 1 ? L" minute left" : L" minutes left");
        }

        float fraction()
        {
            switch (s_Progress.Stage.load())
            {
            case Stage::Translating:
                return 0.0f;
            case Stage::Compiling:
                return s_Progress.BytesTotal ? float(s_Progress.BytesDone) / float(s_Progress.BytesTotal) : 0.0f;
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
            bool ready = s_Progress.Stage == Stage::Ready;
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
            if (s_Progress.Stage == Stage::Ready && s_DeleteCompiler)
                deleteCompiler();
            DeleteObject(reinterpret_cast<HFONT>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)));
            DestroyWindow(hwnd);
        }

        // once ready: Start or Enter starts the game, Exit, Escape or the close button leaves, Space ticks the delete box
        void onClick(HWND hwnd, LPARAM lp)
        {
            if (s_Progress.Stage != Stage::Ready)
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
            if (s_Progress.Stage != Stage::Ready)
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
            bool ready = s_Progress.Stage == Stage::Ready;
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
                    s_Progress.Cancel = true;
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
            std::wstring text = L"Preparing the game failed. " + s_Failure;
            if (std::wstring tail = compileLogTail(); !tail.empty())
                text += L"\n\nThe last lines of the log:\n\n" + tail;
            text += L"\n\nThe full details are in logs\\compile.log.";
            MessageBoxW(nullptr, text.c_str(), kGame.title, MB_ICONERROR);
        }

        // the build on its own thread, the window on this one; false when it failed, the player stopped it, or chose Exit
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
                    s_Progress.Stage = Stage::Ready;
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
            if (!ok && !s_Progress.Cancel)
                showFailure();
            return ok && s_Start;
        }

    } // namespace

    bool PrepareGameCode(const GameFiles& game)
    {
        // one build at a time: a second copy of the game started meanwhile waits for it, then finds the DLL current
        std::wstring mutex_name = std::wstring(kGame.name) + L"-GameCode";
        HANDLE lock = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
        WaitForSingleObject(lock, INFINITE);
        std::vector<Image> images = installedImages();
        std::vector<Target> stale = staleTargets(game, images);
        for (const Target& target : stale) LOGR("Game code: building %ls.dll", target.Image->Exe.c_str());
        bool built = stale.empty() || buildWithWindow(stale);
        ReleaseMutex(lock);
        CloseHandle(lock);
        if (!built)
            return false;
        for (const Image& image : images)
            if (image.XBE == IMAGE_XBE && dispatch::Load(codeDll(image)))
                return true;
        MessageBoxW(nullptr, L"The game's code could not be loaded, see the log in the logs folder.", kGame.title, MB_ICONERROR);
        return false;
    }

} // namespace app
