// CDirectSoundStream, the object carries the XDK's own vtable
#include "sound/Sound.hpp"
#include "xdk/layout.h"

using namespace kernel;
using namespace sound;

constexpr uint32_t s_StreamVtable = SYM(DSound_StreamVtable); // CDirectSoundStream XMediaObject vtable
constexpr uint32_t s_StreamVtable2 = SYM(DSound_StreamVtable2);
constexpr uint32_t s_PacketPending = 0x8000000A;          // E_PENDING
constexpr uint32_t s_Flushed = 0x80004004;                // E_ABORT
static thread_local std::vector<Done> s_FlushedCallbacks; // run by the STREAM call that flushed them, once g_lock is let go

// DSSTREAMDESC
constexpr uint32_t s_StreamDescFlags = 0;
constexpr uint32_t s_StreamDescMaxPackets = 4;
constexpr uint32_t s_StreamDescFormat = 8;
constexpr uint32_t s_StreamDescCallback = 12;
constexpr uint32_t s_StreamDescContext = 16;
constexpr uint32_t s_StreamDescMixBins = 20;

HLE_STDCALL(DirectSoundCreateStream, 2)
{
    XDK_REQUIRE("dsound", XDK_KEY(CDirectSoundStream_Vtable), XDK_KEY(CDirectSoundStream_Vtable2), XDK_DATA(DSound_StreamVtable), XDK_DATA(DSound_StreamVtable2));
    std::lock_guard<std::recursive_mutex> lock(Lock);
    start();
    uint32_t desc = a[0];
    uint32_t obj = mem::AllocSystem(0x80);
    std::memset(HostPtr(obj), 0, 0x80);
    W32(obj + XDK_CDirectSoundStream_Vtable, s_StreamVtable);
    W32(obj + XDK_CDirectSoundStream_Vtable2, s_StreamVtable2);
    Voice& v = Voices[obj];
    v.Obj = obj;
    v.Stream = true;
    uint32_t flags = R32(desc + s_StreamDescFlags);
    v.MaxPackets = std::max<uint32_t>(R32(desc + s_StreamDescMaxPackets), 1);
    readFormat(v, R32(desc + s_StreamDescFormat));
    v.Callback = R32(desc + s_StreamDescCallback);
    v.Context = R32(desc + s_StreamDescContext);
    setBins(v, R32(desc + s_StreamDescMixBins));
    v.Is3D = flags & s_Caps3D;
    v.Headroom = defaultHeadroom(flags);
    W32(a[1], obj);
    return 0;
}

#define STREAM(name, nargs)                                   \
    static uint32_t str_##name(Voice& v, const Args& a);      \
    HLE_STDCALL(CDirectSoundStream_##name, nargs)             \
    {                                                         \
        uint32_t r;                                           \
        std::vector<Done> flushed;                            \
        {                                                     \
            std::lock_guard<std::recursive_mutex> lock(Lock); \
            Voice* v = find(a[0]);                            \
            r = v ? str_##name(*v, a) : s_ErrorFail;          \
            flushed.swap(s_FlushedCallbacks);                 \
        }                                                     \
        run(ctx, flushed);                                    \
        return r;                                             \
    }                                                         \
    static uint32_t str_##name([[maybe_unused]] Voice& v, [[maybe_unused]] const Args& a)

// the stream's callbacks still queued and those of its flushed packets, in order, go to the calling thread
static void FlushStream(Voice& v)
{
    for (auto& pk : v.Packets) complete(v, pk, s_Flushed);
    v.Packets.clear();
    v.Filter.reset();
    v.Pos = 0;
    for (auto it = PendingCompletions.begin(); it != PendingCompletions.end();)
    {
        if (it->Voice != v.Obj)
        {
            ++it;
            continue;
        }
        s_FlushedCallbacks.push_back(*it);
        it = PendingCompletions.erase(it);
    }
    deactivate(v);
}

STREAM(AddRef, 1)
{
    return uint32_t(++v.Refs);
}

STREAM(SetFormat, 2)
{
    readFormat(v, a[1]);
    v.Freq = 0; // the XDK sets the pitch back to the new format's own rate
    v.Block = -1;
    return 0;
}

STREAM(Release, 1)
{
    if (--v.Refs > 0)
        return uint32_t(v.Refs);
    FlushStream(v);
    uint32_t obj = v.Obj;
    Voices.erase(obj);
    mem::FreeSystem(obj);
    return 0;
}

STREAM(GetInfo, 2)
{
    uint32_t info = a[1];
    W32(info, 0x3); // fixed sample size, fixed packet alignment
    W32(info + 4, v.Tag == s_FormatXboxAdpcm ? s_AdpcmBlockBytes * v.Channels : v.Align);
    W32(info + 8, 0);
    W32(info + 12, 0);
    return 0;
}

STREAM(GetStatus, 2)
{
    W32(a[1], v.Packets.size() < v.MaxPackets ? 1u : 0u); // XMEDIASTATUS_ACCEPT_INPUT
    return 0;
}

STREAM(Process, 3)
{
    uint32_t in = a[1];
    if (!in)
        return 0;
    // XMEDIAPACKET: data, size, completed size, status, context
    Packet pk{ R32(in), R32(in + 4), R32(in + 8), R32(in + 12), R32(in + 16) };
    if (pk.CompletedPtr)
        W32(pk.CompletedPtr, 0);
    if (pk.StatusPtr)
        W32(pk.StatusPtr, s_PacketPending);
    if (!v.Active)
        v.Filter.reset();
    v.Packets.push_back(pk);
    v.Active = true;
    v.Ending = false;
    return 0;
}

STREAM(Discontinuity, 1)
{
    if (!v.Packets.empty())
        v.Ending = true;
    else if (v.Active)
        FlushStream(v);
    return 0;
}

STREAM(Flush, 1)
{
    FlushStream(v);
    return 0;
}

STREAM(FlushEx, 4)
{
    if (a[3] && !v.Active)
        return 0;
    FlushStream(v);
    return 0;
}

STREAM(Pause, 2)
{
    v.Paused = a[1] == 1;
    v.Sync = a[1] == 2;
    return 0;
}

STREAM(SetVolume, 2)
{
    v.Volume = db(int32_t(a[1]));
    return 0;
}

STREAM(SetFrequency, 2)
{
    v.Freq = a[1];
    return 0;
}

STREAM(SetFilter, 2)
{
    return setFilter(v, a[1]);
}

STREAM(SetHeadroom, 2)
{
    v.Headroom = db(-int32_t(a[1]));
    return 0;
}

STREAM(SetMixBinVolumes, 2)
{
    setBinVolumes(v, a[1]);
    return 0;
}

STREAM(SetMixBins, 2)
{
    setBins(v, a[1]);
    return 0;
}

STREAM(SetMaxDistance, 3)
{
    v.MaxDist = f32(a[1]);
    return 0;
}

STREAM(SetMinDistance, 3)
{
    v.MinDist = f32(a[1]);
    return 0;
}

STREAM(SetPosition, 5)
{
    for (int i = 0; i < 3; i++) v.P[i] = f32(a[1 + i]);
    return 0;
}

STREAM(SetVelocity, 5)
{
    return 0;
}

STREAM(SetI3DL2Source, 3)
{
    return 0;
}
