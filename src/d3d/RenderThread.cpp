// The Direct3D 12 backend on a thread of its own. The title's render thread records each call with what the console
// takes at call time (state changes, resource headers, indices, rects) and goes on; vertex, texture and surface memory
// are read when the draw runs, as the console's GPU reads them after the call returns. The XDK's fences, busy checks
// and locks wait for that.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <smmintrin.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/diag.h"
#include "core/log.h"
#include "game/MenuIcons.hpp"
#include "gpu/backend.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace gpu
{

    namespace
    {

        // commands handed over at once, so the render thread keeps close behind and a wait is short
        constexpr uint32_t s_BatchCommands = 64;

        // resource headers the render thread reads: common, data, lock, format, size
        constexpr uint32_t s_HeaderBytes = 20;
        constexpr uint32_t s_HeaderSlot = 32;
        constexpr uint32_t s_HeaderRing = 1u << 20; // guest memory for header copies; a copy is renewed after half a ring

        enum class WaitFor : uint8_t
        {
            ReadBack,
            Resource,
            Fence,
            Flush,
            Copy,
            Frame,
            Count
        };

        enum class Op : uint8_t
        {
            State,
            Draw,
            Clear,
            Copy,
            Present,
            Sync,
            RecordLate,
            Flush,
            Gamma,
            ClearReport,
            GetReport
        };

        struct Cmd
        {
            Op Op;
            uint32_t A = 0;
            uint32_t B = 0;
            uint32_t C = 0;
            uint32_t D = 0;
            float F = 0;
            // data and size: bytes in Batch::bytes
            uint32_t Data = 0;
            uint32_t Size = 0;
            // index in Batch::vs / ps: the shader changed
            int32_t Vs = -1;
            int32_t Ps = -1;
            Surface S1;
            Surface S2;
        };

        struct Batch
        {
            uint64_t ID = 0;
            std::vector<Cmd> Cmds;
            std::vector<blackout::ViewSprite> Sprites;
            std::vector<uint8_t> Bytes;
            std::vector<std::shared_ptr<VertexShader>> Vs;
            std::vector<std::shared_ptr<PixelShader>> Ps;
        };

        // the plain data in State, around its shader pointers and the resource headers (sent as copies); of the transforms only
        // view, projection, texture and world are drawn with, of the simple render states only those src/d3d/D3D12Backend.cpp and
        // MakePixelKey read: alpha test to depth offset, the combiner constants and the final combiner constants
        struct Range
        {
            size_t Off;
            size_t Len;
        };

        size_t at(const State& s, const void* p)
        {
            return size_t(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(&s));
        }

        // bytes of the simple render states from method first to method last
        size_t simpleBytes(uint32_t first, uint32_t last)
        {
            return size_t(last - first) + sizeof(uint32_t);
        }

        std::vector<Range> stateRanges()
        {
            static const State s_S;
            return {
                { at(s_S, &s_S.simple[kMAlphaTestEnable >> 2]), simpleBytes(kMAlphaTestEnable, kMDepthOffset) },
                { at(s_S, &s_S.simple[kMPsConstant0 >> 2]), simpleBytes(kMPsConstant0, kMPsAlphaOutputs - 4) },
                { at(s_S, &s_S.simple[kMPsFinalConstant0 >> 2]), simpleBytes(kMPsFinalConstant0, kMPsFinalConstant1) },
                { at(s_S, &s_S.rs), at(s_S, &s_S.textures) - at(s_S, &s_S.rs) },
                { at(s_S, &s_S.index_buffer), at(s_S, &s_S.vs) - at(s_S, &s_S.index_buffer) },
                { at(s_S, &s_S.vsc), at(s_S, &s_S.rt) - at(s_S, &s_S.vsc) },
                { at(s_S, &s_S.scissor_count), at(s_S, &s_S.transforms) - at(s_S, &s_S.scissor_count) },
                { at(s_S, &s_S.transforms[2]), 2 * sizeof(s_S.transforms[0]) },
                { at(s_S, &s_S.transforms[16]), 4 * sizeof(s_S.transforms[0]) },
                { at(s_S, &s_S.transforms[256]), sizeof(s_S.transforms[0]) },
                { at(s_S, &s_S.material), sizeof(State) - at(s_S, &s_S.material) },
            };
        }

        // equal bytes, 16 at a time: most of the state is compared on every draw
        bool same(const uint8_t* a, const uint8_t* b, size_t n)
        {
            size_t i = 0;
            __m128i diff = _mm_setzero_si128();
            for (; i + 16 <= n; i += 16)
                diff = _mm_or_si128(diff, _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i))));
            if (!_mm_testz_si128(diff, diff))
                return false;
            return i == n || !std::memcmp(a + i, b + i, n - i);
        }

        constexpr size_t s_Piece = 64; // bytes compared and sent at once

        // equal 64 byte pieces, the scan over the state on every draw
        bool samePiece(const uint8_t* a, const uint8_t* b)
        {
            __m128i diff = _mm_setzero_si128();
            for (size_t i = 0; i < s_Piece; i += 16)
            {
                __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i));
                __m128i y = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i));
                diff = _mm_or_si128(diff, _mm_xor_si128(x, y));
            }
            return _mm_testz_si128(diff, diff);
        }

        using Clock = std::chrono::steady_clock;

        uint64_t ns(Clock::time_point t)
        {
            return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count());
        }

        class Threaded final : public Backend
        {
        public:
            explicit Threaded(std::unique_ptr<Backend> inner) :
                m_Inner(std::move(inner)),
                m_Ranges(stateRanges())
            {
                m_Ring = mem::AllocSystem(s_HeaderRing, 64);
                m_Cur = newBatch();
                std::thread([this]
                {
                    run();
                }).detach();
            }

            ~Threaded() override
            {
                {
                    std::lock_guard lock(m_);
                    m_Stop = true;
                }
                m_Cv.notify_all();
                std::unique_lock lock(m_);
                // at exit the worker may be gone mid-batch: then the inner backend is left, not freed under it
                if (!m_DoneCv.wait_for(lock, std::chrono::milliseconds(500), [&]
                {
                    return m_Exited;
                }))
                    (void)m_Inner.release();
            }

            bool Init(uint32_t width, uint32_t height) override
            {
                return m_Inner->Init(width, height);
            }

            void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override
            {
                auto t = Clock::now();
                sendState(s);
                Cmd c{ Op::Draw };
                c.A = prim;
                c.B = start;
                c.C = count;
                if (indices)
                {
                    c.D = 1;
                    c.Data = put(indices, size_t(count) * 2);
                }
                m_Cur->Cmds.push_back(c);
                for (uint32_t tex : s.textures) use(tex);
                for (uint32_t pal : s.palettes) use(pal);
                for (const auto& st : s.streams) use(st.vb);
                use(s.rt.header);
                use(s.zs.header);
                written(s.rt);
                if (m_Cur->Cmds.size() >= s_BatchCommands)
                    submit();
                g_perf_capture_ns += ns(t);
            }

            void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) override
            {
                auto t = Clock::now();
                sendState(s);
                Cmd c{ Op::Clear };
                c.A = count;
                c.B = flags;
                c.C = color;
                c.D = stencil;
                c.F = z;
                if (count && rects)
                {
                    c.Data = put(rects, size_t(count) * 16);
                    c.Size = count * 16;
                }
                m_Cur->Cmds.push_back(c);
                use(s.rt.header);
                use(s.zs.header);
                if (flags & kClearTarget)
                    written(s.rt);
                g_perf_capture_ns += ns(t);
            }

            // rects and points are taken now; the copy itself, CPU or GPU, runs in order like the console's
            void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override
            {
                auto t = Clock::now();
                Cmd c{ Op::Copy };
                c.A = count;
                c.B = count && src_rects ? scratch(kernel::HostPtr(src_rects), count * 16) : 0;
                c.C = count && dst_points ? scratch(kernel::HostPtr(dst_points), count * 8) : 0;
                c.S1 = src;
                c.S1.header = header(src.header);
                c.S2 = dst;
                c.S2.header = header(dst.header);
                m_Cur->Cmds.push_back(c);
                use(src.header);
                use(dst.header);
                written(dst);
                g_perf_capture_ns += ns(t);
            }

            void Present(const Surface& front) override
            {
                auto t = Clock::now();
                Cmd c{ Op::Present };
                c.S1 = front;
                c.S1.header = header(front.header);
                m_Cur->Cmds.push_back(c);
                use(front.header);
                m_Cur->Sprites = game::sprites();
                uint64_t id = submit();
                g_perf_capture_ns += ns(t);
                // the title records one frame while the one before it draws
                wait(m_LastPresent, WaitFor::Frame, nullptr);
                m_LastPresent = id;
            }

            void Sync(uint32_t data, uint32_t) override
            {
                readBack(data, false);
            }

            void SyncLate(uint32_t data) override
            {
                if (!m_Inner->DeliverLate(data))
                {
                    if (diag::Perf())
                    {
                        LOG_FIRST(16, "render thread: no finished copy of %08X for a NOOVERWRITE lock, reading it back now", data);
                    }
                    m_Written.insert(data);
                    readBack(data, true);
                }
                Cmd c{ Op::RecordLate };
                c.A = data;
                m_Cur->Cmds.push_back(c);
            }

            void Flush() override
            {
                m_Cur->Cmds.push_back(Cmd{ Op::Flush });
                wait(submit(), WaitFor::Flush, "flush");
            }

            void SetGamma(const uint8_t* ramp) override
            {
                Cmd c{ Op::Gamma };
                c.Data = put(ramp, 768);
                m_Cur->Cmds.push_back(c);
            }

            void ClearReport() override
            {
                m_Cur->Cmds.push_back(Cmd{ Op::ClearReport });
            }

            void GetReport(uint32_t report) override
            {
                Cmd c{ Op::GetReport };
                c.A = report;
                m_Cur->Cmds.push_back(c);
            }

            uint32_t Fence() override
            {
                return uint32_t(m_Cur->ID);
            }

            bool FencePending(uint32_t fence) override
            {
                return fence > m_Done.load();
            }

            void WaitFence(uint32_t fence) override
            {
                wait(fence, WaitFor::Fence, "fence");
            }

            bool Busy(uint32_t resource) override
            {
                auto it = m_LastUse.find(resource);
                return it != m_LastUse.end() && it->second > m_Done.load();
            }

            void WaitResource(uint32_t resource) override
            {
                auto it = m_LastUse.find(resource);
                if (it != m_LastUse.end())
                    wait(it->second, WaitFor::Resource, "resource");
            }

        private:
            Batch* newBatch()
            {
                Batch* b;
                {
                    std::lock_guard lock(m_);
                    if (m_Free.empty())
                    {
                        b = new Batch;
                    }
                    else
                    {
                        b = m_Free.back();
                        m_Free.pop_back();
                    }
                }
                b->ID = ++m_NextID;
                return b;
            }

            uint32_t put(const void* p, size_t n)
            {
                size_t at = (m_Cur->Bytes.size() + 3) & ~size_t(3);
                m_Cur->Bytes.resize(at + n);
                std::memcpy(m_Cur->Bytes.data() + at, p, n);
                return uint32_t(at);
            }

            void readBack(uint32_t data, bool late)
            {
                // only surfaces the GPU wrote since the last read-back hold anything newer than guest memory
                if (!m_Written.erase(data))
                    return;
                (late ? g_perf_sync_late : g_perf_sync_block)++;
                if (diag::Perf() && m_Logged.insert(uint64_t(data) << 1 | (late ? 1 : 0)).second)
                {
                    const char* why = late ? "a NOOVERWRITE lock without a finished copy" : "a lock / BlockOnResource";
                    LOGI("render thread: read-back of %08X for %s", data, why);
                }
                Cmd c{ Op::Sync };
                c.A = data;
                m_Cur->Cmds.push_back(c);
                wait(submit(), WaitFor::ReadBack, "read-back");
            }

            // bytes the render thread reads through a guest address, in the header ring
            uint32_t scratch(const void* p, uint32_t n)
            {
                uint32_t size = (n + s_HeaderSlot - 1) & ~(s_HeaderSlot - 1);
                if (m_RingPos % s_HeaderRing + size > s_HeaderRing)
                    m_RingPos += s_HeaderRing - m_RingPos % s_HeaderRing;
                uint32_t at = m_Ring + uint32_t(m_RingPos % s_HeaderRing);
                m_RingPos += size;
                std::memcpy(kernel::HostPtr(at), p, n);
                return at;
            }

            // A header as it is now. The console's push buffer takes a texture's format and address, and a surface's or vertex
            // buffer's address, when they are set; the title points the same header elsewhere before the GPU gets there.
            uint32_t header(uint32_t header)
            {
                if (!header || !m_Ring)
                    return header;
                // vertex buffer, index buffer and palette headers are 12 bytes: reading 20 can run off the end of the heap
                const uint32_t type = kernel::R32(header) & 0x70000; // 0 vertex, 0x10000 index, 0x30000 palette
                uint8_t now[s_HeaderBytes] = {};
                std::memcpy(now, kernel::HostPtr(header), type < 0x20000 || type == 0x30000 ? 12 : s_HeaderBytes);
                Recent<HeaderCopy>& r = m_RecentHeaders[(header >> 3) & 63];
                HeaderCopy& c = r.Key == header ? *r.Value : m_Headers[header];
                r = { header, &c };
                if (c.Made && !std::memcmp(c.Bytes, now, s_HeaderBytes) && m_RingPos - c.Made < s_HeaderRing / 2)
                    return c.At;
                c.At = scratch(now, s_HeaderBytes);
                c.Made = m_RingPos;
                std::memcpy(c.Bytes, now, s_HeaderBytes);
                return c.At;
            }

            // a field of the render thread's State, when it differs from what was sent
            void delta(const void* field, const void* value, size_t n)
            {
                uint8_t* sent = reinterpret_cast<uint8_t*>(&m_Sent) + at(m_Sent, field);
                if (same(sent, static_cast<const uint8_t*>(value), n))
                    return;
                std::memcpy(sent, value, n);
                uint32_t head[2] = { uint32_t(at(m_Sent, field)), uint32_t(n) };
                size_t at = m_Cur->Bytes.size();
                m_Cur->Bytes.resize(at + 8 + n);
                std::memcpy(m_Cur->Bytes.data() + at, head, 8);
                std::memcpy(m_Cur->Bytes.data() + at + 8, value, n);
            }

            // the pieces of a range that changed, the last one shorter when the range ends inside it
            void sendRange(const uint8_t* now, const Range& r)
            {
                const uint8_t* sent = reinterpret_cast<const uint8_t*>(&m_Sent);
                size_t off = r.Off;
                size_t end = r.Off + r.Len;
                for (; off + s_Piece <= end; off += s_Piece)
                {
                    if (!samePiece(sent + off, now + off))
                        delta(sent + off, now + off, s_Piece);
                }
                if (off < end)
                    delta(sent + off, now + off, end - off);
            }

            // what changed since the last command, in 64 byte pieces
            void sendState(const State& s)
            {
                const uint8_t* now = reinterpret_cast<const uint8_t*>(&s);
                Cmd c{ Op::State };
                size_t first = m_Cur->Bytes.size();
                for (const Range& r : m_Ranges) sendRange(now, r);
                std::array<uint32_t, 4> textures;
                for (size_t i = 0; i < 4; i++) textures[i] = header(s.textures[i]);
                delta(&m_Sent.textures, &textures, sizeof(textures));
                std::array<uint32_t, 4> palettes;
                for (size_t i = 0; i < 4; i++) palettes[i] = header(s.palettes[i]);
                delta(&m_Sent.palettes, &palettes, sizeof(palettes));
                auto streams = s.streams;
                for (auto& st : streams) st.vb = header(st.vb);
                delta(&m_Sent.streams, &streams, sizeof(streams));
                Surface rt = s.rt;
                Surface zs = s.zs;
                rt.header = header(rt.header);
                zs.header = header(zs.header);
                delta(&m_Sent.rt, &rt, sizeof(rt));
                delta(&m_Sent.zs, &zs, sizeof(zs));
                if (s.vs.get() != m_Sent.vs.get())
                {
                    m_Sent.vs = s.vs;
                    c.Vs = int32_t(m_Cur->Vs.size());
                    m_Cur->Vs.push_back(s.vs);
                }
                if (s.ps.get() != m_Sent.ps.get())
                {
                    m_Sent.ps = s.ps;
                    c.Ps = int32_t(m_Cur->Ps.size());
                    m_Cur->Ps.push_back(s.ps);
                }
                if (m_Cur->Bytes.size() == first && c.Vs < 0 && c.Ps < 0)
                    return;
                c.Data = uint32_t(first);
                c.Size = uint32_t(m_Cur->Bytes.size() - first);
                m_Cur->Cmds.push_back(c);
            }

            // resources by guest header: the batch that last read them
            void use(uint32_t header)
            {
                if (!header)
                    return;
                Recent<uint64_t>& r = m_RecentUses[(header >> 3) & 63];
                if (r.Key != header)
                    r = { header, &m_LastUse[header] };
                *r.Value = m_Cur->ID;
            }

            void written(const Surface& s)
            {
                if (s.header)
                    m_Written.insert(mem::VirtualFromPhysical(s.data));
            }

            uint64_t submit()
            {
                uint64_t id = m_Cur->ID;
                {
                    std::lock_guard lock(m_);
                    m_Queue.push_back(m_Cur);
                }
                m_Cv.notify_one();
                m_Cur = newBatch();
                return id;
            }

            void wait(uint64_t id, WaitFor kind, const char* why)
            {
                if (!id || m_Done.load() >= id)
                    return;
                if (id >= m_Cur->ID)
                    id = submit();
                auto t = Clock::now();
                {
                    std::unique_lock lock(m_);
                    m_DoneCv.wait(lock, [&]
                    {
                        return m_Done.load() >= id;
                    });
                }
                uint64_t ns = gpu::ns(t);
                g_perf_wait_ns += ns;
                g_perf_wait_kind_ns[size_t(kind)] += ns;
                if (why)
                {
                    g_perf_waits++;
                    if (diag::Perf())
                        LOG_FIRST(32, "render thread: the title waited %.2f ms for a %s", ns / 1e6, why);
                }
            }

            void run()
            {
                using SetDescription = HRESULT(WINAPI*)(HANDLE, PCWSTR);
                if (auto set = reinterpret_cast<SetDescription>(
                        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"))
                    ))
                    set(GetCurrentThread(), L"render");
                for (;;)
                {
                    Batch* b;
                    {
                        std::unique_lock lock(m_);
                        m_Cv.wait(lock, [&]
                        {
                            return m_Stop || !m_Queue.empty();
                        });
                        if (m_Queue.empty())
                            break;
                        b = m_Queue.front();
                        m_Queue.pop_front();
                    }
                    for (const Cmd& c : b->Cmds) execute(*b, c);
                    uint64_t id = b->ID;
                    b->Cmds.clear();
                    b->Bytes.clear();
                    b->Vs.clear();
                    b->Ps.clear();
                    {
                        std::lock_guard lock(m_);
                        m_Free.push_back(b);
                        m_Done.store(id);
                    }
                    m_DoneCv.notify_all();
                }
                std::lock_guard lock(m_);
                m_Exited = true;
                m_DoneCv.notify_all();
            }

            void execute(Batch& b, const Cmd& c)
            {
                const uint8_t* data = b.Bytes.data() + c.Data;
                switch (c.Op)
                {
                case Op::State: {
                    uint8_t* s = reinterpret_cast<uint8_t*>(&m_State);
                    for (const uint8_t* p = data; p < data + c.Size;)
                    {
                        uint32_t head[2];
                        std::memcpy(head, p, 8);
                        std::memcpy(s + head[0], p + 8, head[1]);
                        p += 8 + head[1];
                    }
                    if (c.Vs >= 0)
                        m_State.vs = b.Vs[size_t(c.Vs)];
                    if (c.Ps >= 0)
                        m_State.ps = b.Ps[size_t(c.Ps)];
                    break;
                }
                case Op::Draw:
                    m_Inner->Draw(m_State, c.A, c.B, c.C, c.D ? data : nullptr);
                    break;
                case Op::Clear:
                    m_Inner->Clear(m_State, c.A, c.Size ? data : nullptr, c.B, c.C, c.F, c.D);
                    break;
                case Op::Copy:
                    m_Inner->Copy(c.S1, c.S2, c.A, c.B, c.C);
                    break;
                case Op::Present:
                    game::swapSprites(b.Sprites);
                    m_Inner->Present(c.S1);
                    game::swapSprites(b.Sprites);
                    b.Sprites.clear();
                    break;
                case Op::Sync:
                    m_Inner->Sync(c.A, 0);
                    break;
                case Op::RecordLate:
                    m_Inner->RecordLate(c.A);
                    break;
                case Op::Flush:
                    m_Inner->Flush();
                    break;
                case Op::Gamma:
                    m_Inner->SetGamma(data);
                    break;
                case Op::ClearReport:
                    m_Inner->ClearReport();
                    break;
                case Op::GetReport:
                    m_Inner->GetReport(c.A);
                    break;
                }
            }

            std::unique_ptr<Backend> m_Inner;
            std::vector<Range> m_Ranges;

            // the title's thread
            struct HeaderCopy
            {
                uint32_t At = 0;
                uint64_t Made = 0; // ring_pos_ after it was written
                uint8_t Bytes[s_HeaderBytes];
            };

            std::unordered_map<uint32_t, HeaderCopy> m_Headers;

            // the last few lookups, in front of the maps (their elements stay put)
            template <typename T>
            struct Recent
            {
                uint32_t Key = 0;
                T* Value = nullptr;
            };

            std::array<Recent<HeaderCopy>, 64> m_RecentHeaders{};
            std::array<Recent<uint64_t>, 64> m_RecentUses{};
            uint32_t m_Ring = 0;
            uint64_t m_RingPos = 0;
            Batch* m_Cur = nullptr;
            State m_Sent; // the state as the render thread will have it
            std::unordered_map<uint32_t, uint64_t> m_LastUse;
            std::unordered_set<uint32_t> m_Written; // surfaces drawn since their last read-back, by data address
            std::unordered_set<uint64_t> m_Logged;  // perf diagnostic: read-backs named once, by address and kind
            uint64_t m_NextID = 0;
            uint64_t m_LastPresent = 0;

            // the render thread
            State m_State;

            std::mutex m_;
            std::condition_variable m_Cv;
            std::condition_variable m_DoneCv;
            std::deque<Batch*> m_Queue;
            std::vector<Batch*> m_Free;
            std::atomic<uint64_t> m_Done{ 0 };
            bool m_Stop = false;
            bool m_Exited = false;
        };

    } // namespace

    std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner)
    {
        return std::make_unique<Threaded>(std::move(inner));
    }

} // namespace gpu
