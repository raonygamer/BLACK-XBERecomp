// IDirectSoundBuffer
#include "sound/Sound.hpp"

using namespace kernel;
using namespace sound;

// DSBUFFERDESC: size, flags, bytes, format, mix bins
constexpr uint32_t s_BufferDescFlags = 4;
constexpr uint32_t s_BufferDescBytes = 8;
constexpr uint32_t s_BufferDescFormat = 12;
constexpr uint32_t s_BufferDescMixBins = 16;

static uint32_t NewBuffer(uint32_t desc, uint32_t out)
{
    std::lock_guard<std::recursive_mutex> lock(Lock);
    start();
    uint32_t obj = mem::AllocSystem(0x40);
    std::memset(HostPtr(obj), 0, 0x40);
    Voice& v = Voices[obj];
    v.Obj = obj;
    uint32_t flags = R32(desc + s_BufferDescFlags);
    uint32_t bytes = R32(desc + s_BufferDescBytes);
    readFormat(v, R32(desc + s_BufferDescFormat));
    setBins(v, R32(desc + s_BufferDescMixBins));
    v.Is3D = flags & s_Caps3D;
    v.Headroom = defaultHeadroom(flags);
    if (bytes)
    {
        v.Data = v.Owned = mem::AllocContiguous(bytes, 0, 0xFFFFFFFF, 4);
        v.Bytes = v.PlayLen = v.LoopLen = bytes;
    }
    W32(out, obj);
    return 0;
}

HLE_STDCALL(DirectSoundCreateBuffer, 2)
{
    return NewBuffer(a[0], a[1]);
}

HLE_STDCALL(IDirectSound_CreateSoundBuffer, 4)
{
    return NewBuffer(a[1], a[2]);
}

#define BUFFER(name, nargs)                                \
    static uint32_t Buffer##name(Voice& v, const Args& a); \
    HLE_STDCALL(IDirectSoundBuffer_##name, nargs)          \
    {                                                      \
        std::lock_guard<std::recursive_mutex> lock(Lock);  \
        Voice* v = find(a[0]);                             \
        return v ? Buffer##name(*v, a) : s_ErrorFail;      \
    }                                                      \
    static uint32_t Buffer##name([[maybe_unused]] Voice& v, [[maybe_unused]] const Args& a)

constexpr uint32_t s_InvalidCall = 0x88780032u; // DSERR_INVALIDCALL

BUFFER(Release, 1)
{
    if (--v.Refs > 0)
        return uint32_t(v.Refs);
    uint32_t obj = v.Obj;
    if (v.Owned)
        mem::FreeContiguous(v.Owned);
    Voices.erase(obj);
    mem::FreeSystem(obj);
    return 0;
}

BUFFER(Unlock, 5)
{
    return 0;
}

BUFFER(SetBufferData, 3)
{
    if (a[1] == v.Data && a[2] == v.Bytes)
        return 0;
    if (v.Owned != a[1])
    {
        if (v.Owned)
            mem::FreeContiguous(v.Owned);
        v.Owned = 0;
    }
    v.Data = a[1];
    if (!a[1] && a[2])
        v.Data = v.Owned = mem::AllocContiguous(a[2], 0, 0xFFFFFFFF, 4); // a size with no data
    v.Filter.reset();
    v.Bytes = v.PlayLen = v.LoopLen = a[2];
    v.PlayStart = v.LoopStart = 0;
    v.Pos = 0;
    v.Block = -1;
    return 0;
}

BUFFER(Play, 4)
{
    if (!v.Playing || (a[3] & 2))
        v.Filter.reset();
    v.Playing = true;
    v.Looping = a[3] & 1;
    if (a[3] & 2)
        v.Pos = 0;
    v.Sync = a[3] & 4;
    return 0;
}

BUFFER(Stop, 1)
{
    v.Playing = false;
    return 0;
}

// (this, time low, time high, flags): stops now, the release envelope is not reproduced
BUFFER(StopEx, 4)
{
    v.Playing = false;
    return 0;
}

// (this, start, length) in bytes, 0 length plays to the end. The loop becomes the whole region.
BUFFER(SetPlayRegion, 3)
{
    if (a[1] > v.Bytes || a[2] > v.Bytes - a[1])
        return s_InvalidCall;
    v.PlayStart = a[1];
    v.PlayLen = v.LoopLen = a[2] ? a[2] : v.Bytes - a[1];
    v.LoopStart = 0;
    v.Pos = 0;
    v.Block = -1;
    return 0;
}

BUFFER(SetLoopRegion, 3)
{
    if (a[1] > v.PlayLen || a[2] > v.PlayLen - a[1])
        return s_InvalidCall;
    v.LoopStart = a[1];
    v.LoopLen = a[2] ? a[2] : v.PlayLen - a[1];
    return 0;
}

BUFFER(GetStatus, 2)
{
    constexpr uint32_t kStatusPlaying = 1; // DSBSTATUS_PLAYING
    constexpr uint32_t kStatusLooping = 4; // DSBSTATUS_LOOPING
    uint32_t status = 0;
    if (v.Playing)
        status |= kStatusPlaying;
    if (v.Playing && v.Looping)
        status |= kStatusLooping;
    W32(a[1], status);
    return 0;
}

BUFFER(GetCurrentPosition, 3)
{
    uint32_t p = bytesOf(v, uint32_t(v.Pos));
    if (a[1])
        W32(a[1], p);
    if (a[2])
        W32(a[2], v.PlayLen ? (p + bytesOf(v, 64 * 4)) % v.PlayLen : 0);
    return 0;
}

BUFFER(SetCurrentPosition, 2)
{
    v.Pos = framesOf(v, a[1]);
    return 0;
}

BUFFER(Lock, 8)
{
    uint32_t off = a[1];
    uint32_t n = a[2];
    if (a[7] & 1)
        n = v.Bytes; // DSBLOCK_ENTIREBUFFER
    if (!v.Bytes)
        return s_ErrorFail;
    off %= v.Bytes;
    uint32_t first = std::min(n, v.Bytes - off);
    W32(a[3], v.Data + off);
    W32(a[4], first);
    if (a[5])
        W32(a[5], n > first ? v.Data : 0);
    if (a[6])
        W32(a[6], n > first ? n - first : 0);
    return 0;
}

BUFFER(SetVolume, 2)
{
    v.Volume = db(int32_t(a[1]));
    return 0;
}

BUFFER(SetFrequency, 2)
{
    v.Freq = a[1];
    return 0;
}

BUFFER(SetFilter, 2)
{
    return setFilter(v, a[1]);
}

BUFFER(SetHeadroom, 2)
{
    v.Headroom = db(-int32_t(a[1]));
    return 0;
}

BUFFER(SetMixBinVolumes, 2)
{
    setBinVolumes(v, a[1]);
    return 0;
}

BUFFER(SetMixBins, 2)
{
    setBins(v, a[1]);
    return 0;
}

BUFFER(SetMaxDistance, 3)
{
    v.MaxDist = f32(a[1]);
    return 0;
}

BUFFER(SetMinDistance, 3)
{
    v.MinDist = f32(a[1]);
    return 0;
}

BUFFER(SetPosition, 5)
{
    for (int i = 0; i < 3; i++) v.P[i] = f32(a[1 + i]);
    return 0;
}

BUFFER(SetVelocity, 5)
{
    return 0;
}

BUFFER(SetI3DL2Source, 3)
{
    return 0;
}

// DS3DBUFFER
constexpr uint32_t s_K3DBufferPosition = 4;
constexpr uint32_t s_K3DBufferMinDistance = 0x34;
constexpr uint32_t s_K3DBufferMaxDistance = 0x38;
constexpr uint32_t s_K3DBufferMode = 0x3C;

// (this, DS3DBUFFER, apply)
BUFFER(SetAllParameters, 3)
{
    for (int i = 0; i < 3; i++) v.P[i] = f32(R32(a[1] + s_K3DBufferPosition + i * 4));
    v.MinDist = f32(R32(a[1] + s_K3DBufferMinDistance));
    v.MaxDist = f32(R32(a[1] + s_K3DBufferMaxDistance));
    v.Mode = R32(a[1] + s_K3DBufferMode);
    return 0;
}

// (this, points, count, apply)
BUFFER(SetRolloffCurve, 4)
{
    v.Curve.clear();
    for (uint32_t i = 0; a[1] && i < std::min<uint32_t>(a[2], 64); i++) v.Curve.push_back(f32(R32(a[1] + i * 4)));
    return 0;
}

BUFFER(SetOutputBuffer, 2)
{
    return 0;
} // the voice keeps its own mix bins

BUFFER(SetFormat, 2)
{
    readFormat(v, a[1]);
    v.Freq = 0;
    v.Block = -1;
    return 0;
}
