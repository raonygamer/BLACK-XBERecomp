#pragma once

#include <bjit/Memory.hpp>

// BLACK's DirectSound library (XDK 5849, USA default.xbe), in its DSOUND section from
// 0x217FC0 to 0x224EB4. Each function is named as the XDK names it; all are stdcall, and
// the return that removes their arguments shows how many they take. These are every entry
// the title reaches: the calls into the section from the title's code and its XMV player,
// and the stream vtables. The C wrappers the title also calls (IDirectSoundStream_SetVolume
// 0x21984B, _SetHeadroom 0x219850, _SetMixBinVolumes 0x219855, _Pause 0x21985A, _FlushEx
// 0x21985F, _SetMixBins 0x21A20F) only jump or forward to the methods below.
namespace blackout::dsound::symbols
{
    using bjit::Address;

    // HRESULT (pguidDeviceId, ppDirectSound, pUnkOuter); ret 0xC at 0x21B53A. Stores the
    // interface, the object plus 8, through its second argument at 0x21B524.
    constexpr Address DirectSoundCreate = 0x0021B4F6;
    // HRESULT (pdssd, ppStream); ret 8. The title's one call is at 0x1488CF.
    constexpr Address DirectSoundCreateStream = 0x0021B53D;
    // void (); ret at 0x21989F. Runs the library's deferred work (0x218693) under its
    // lock; the title calls it once a frame (0x8CB21) and its XMV player while it waits.
    constexpr Address DirectSoundDoWork = 0x00219877;
    // void (); chooses the HRTF tables the 3D pass reads (0x8C748).
    constexpr Address DirectSoundUseLightHRTF = 0x002182B6;

    // IDirectSound: the first argument is the interface.
    constexpr Address IDirectSound_CommitDeferredSettings = 0x0021ACF4; // (this); ret 4
    constexpr Address IDirectSound_CommitEffectData = 0x00219677;       // (this); ret 4
    constexpr Address IDirectSound_CreateSoundBuffer = 0x0021B1EC;      // (this, pdsbd, ppBuffer, pUnkOuter); ret 0x10
    constexpr Address IDirectSound_DownloadEffectsImage = 0x002195FF;   // (this, pvImage, dwSize, pImageLoc, ppImageDesc); ret 0x14
    constexpr Address IDirectSound_EnableHeadphones = 0x0021968F;       // (this, fEnabled); ret 8
    constexpr Address IDirectSound_GetEffectData = 0x00219626;          // (this, dwEffectIndex, dwOffset, pvData, dwDataSize); ret 0x14
    constexpr Address IDirectSound_GetOutputLevels = 0x002196CB;        // (this, pOutputLevels, bResetPeakValues); ret 0xC
    constexpr Address IDirectSound_GetSpeakerConfig = 0x002195E3;       // (this, pdwSpeakerConfig); ret 8
    constexpr Address IDirectSound_Release = 0x0021828A;                // (this); ret 4
    constexpr Address IDirectSound_SetDistanceFactor = 0x0021B210;      // (this, flDistanceFactor, dwApply); ret 0xC
    constexpr Address IDirectSound_SetDopplerFactor = 0x0021B234;       // (this, flDopplerFactor, dwApply); ret 0xC
    constexpr Address IDirectSound_SetEffectData = 0x0021964D;          // (this, dwEffectIndex, dwOffset, pvData, dwDataSize, dwApply); ret 0x18
    constexpr Address IDirectSound_SetI3DL2Listener = 0x0021B330;       // (this, pds3dl, dwApply); ret 0xC
    constexpr Address IDirectSound_SetMixBinHeadroom = 0x002196AB;      // (this, dwMixBin, dwHeadroom); ret 0xC
    constexpr Address IDirectSound_SetOrientation = 0x0021B258;         // (this, xFront, yFront, zFront, xTop, yTop, zTop, dwApply); ret 0x20
    constexpr Address IDirectSound_SetPosition = 0x0021B2A2;            // (this, x, y, z, dwApply); ret 0x14
    constexpr Address IDirectSound_SetRolloffFactor = 0x0021B2D7;       // (this, flRolloffFactor, dwApply); ret 0xC
    constexpr Address IDirectSound_SetVelocity = 0x0021B2FB;            // (this, x, y, z, dwApply); ret 0x14
    constexpr Address IDirectSound_SynchPlayback = 0x002196EB;          // (this); ret 4

    // IDirectSoundBuffer: the first argument is the buffer.
    constexpr Address IDirectSoundBuffer_GetCurrentPosition = 0x0021980F; // (this, pdwPlayCursor, pdwWriteCursor); ret 0xC
    constexpr Address IDirectSoundBuffer_GetStatus = 0x002197F3;          // (this, pdwStatus); ret 8
    constexpr Address IDirectSoundBuffer_Play = 0x00219773;               // (this, dwReserved1, dwReserved2, dwFlags); ret 0x10
    constexpr Address IDirectSoundBuffer_Release = 0x002182A0;            // (this); ret 4
    constexpr Address IDirectSoundBuffer_SetAllParameters = 0x0021A18B;   // (this, pds3db, dwApply); ret 0xC
    constexpr Address IDirectSoundBuffer_SetBufferData = 0x0021A7FD;      // (this, pvBufferData, dwBufferBytes); ret 0xC
    constexpr Address IDirectSoundBuffer_SetCurrentPosition = 0x0021982F; // (this, dwPlayCursor); ret 8
    constexpr Address IDirectSoundBuffer_SetFilter = 0x0021971F;          // (this, pFilterDesc); ret 8
    constexpr Address IDirectSoundBuffer_SetFormat = 0x0021A7E1;          // (this, pwfxFormat); ret 8
    constexpr Address IDirectSoundBuffer_SetFrequency = 0x0021A137;       // (this, dwFrequency); ret 8
    constexpr Address IDirectSoundBuffer_SetHeadroom = 0x0021973B;        // (this, dwHeadroom); ret 8
    constexpr Address IDirectSoundBuffer_SetI3DL2Source = 0x0021A1CF;     // (this, pds3db, dwApply); ret 0xC
    constexpr Address IDirectSoundBuffer_SetLoopRegion = 0x002197D3;      // (this, dwLoopStart, dwLoopLength); ret 0xC
    constexpr Address IDirectSoundBuffer_SetMixBins = 0x0021A16F;         // (this, pMixBins); ret 8
    constexpr Address IDirectSoundBuffer_SetMixBinVolumes = 0x00219757;   // (this, pMixBins); ret 8
    constexpr Address IDirectSoundBuffer_SetOutputBuffer = 0x0021A153;    // (this, pOutputBuffer); ret 8
    constexpr Address IDirectSoundBuffer_SetPlayRegion = 0x0021A1EF;      // (this, dwPlayStart, dwPlayLength); ret 0xC
    constexpr Address IDirectSoundBuffer_SetRolloffCurve = 0x0021A1AB;    // (this, pflPoints, dwPointCount, dwApply); ret 0x10
    constexpr Address IDirectSoundBuffer_SetVolume = 0x00219703;          // (this, lVolume); ret 8
    constexpr Address IDirectSoundBuffer_Stop = 0x00219797;               // (this); ret 4
    constexpr Address IDirectSoundBuffer_StopEx = 0x002197AF;             // (this, rtTimeStamp low, high, dwFlags); ret 0x10

    // CDirectSoundStream, through its vtables or the C wrappers: the first argument is the
    // stream. The second vtable's AddRef and Release (0x2193A1, 0x2193AB) take 4 from the
    // stream they are given and jump here.
    constexpr Address CDirectSoundStream_AddRef = 0x00218D5D;           // (this); ret 4, vtable 0
    constexpr Address CDirectSoundStream_Release = 0x00218DA4;          // (this); ret 4, vtable 1
    constexpr Address CDirectSoundStream_GetInfo = 0x00218DF2;          // (this, pInfo); ret 8, vtable 2
    constexpr Address CDirectSoundStream_GetStatus = 0x00218EF1;        // (this, pdwStatus); ret 8, vtable 3, which XMV calls (0x23F1E5)
    constexpr Address CDirectSoundStream_Process = 0x00218F42;          // (this, pInputBuffer, pOutputBuffer); ret 0xC, vtable 4
    constexpr Address CDirectSoundStream_Discontinuity = 0x00218E59;    // (this); ret 4, vtable 5
    constexpr Address CDirectSoundStream_Flush = 0x00218EA6;            // (this); ret 4, vtable 6
    constexpr Address CDirectSoundStream_FlushEx = 0x0021900A;          // (this, rtTimeStamp low, high, dwFlags); ret 0x10
    constexpr Address CDirectSoundStream_Pause = 0x00218FB9;            // (this, dwPause); ret 8
    constexpr Address CDirectSoundStream_SetHeadroom = 0x0021953F;      // (this, dwHeadroom); ret 8
    constexpr Address CDirectSoundStream_SetMixBins = 0x0021A0E5;       // (this, pMixBins); ret 8
    constexpr Address CDirectSoundStream_SetMixBinVolumes = 0x00219591; // (this, pMixBins); ret 8
    constexpr Address CDirectSoundStream_SetVolume = 0x002194ED;        // (this, lVolume); ret 8
}
