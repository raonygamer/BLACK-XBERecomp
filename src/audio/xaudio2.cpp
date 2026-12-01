// mixer output through XAudio2
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// mmreg.h requires the Windows SDK scalar types.
#include <mmreg.h>
#include <xaudio2.h>

#include <atomic>
#include <future>
#include <optional>
#include <thread>
#include <vector>

#include "app/app.h"
#include "audio/output.h"
#include "common/options.h"
#include "core/log.h"

namespace audio
{

    namespace
    {

        // the console's stereo downmix in the DOLBY image: centre and back pair at -3 dB, no sub
        constexpr float kCentreFold = 0.707f;
        constexpr float kBackFold = 0.707f;
        constexpr DWORD kFront = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY;
        constexpr DWORD kBack = SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
        constexpr DWORD kSide = SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT;
        // the speaker of each source channel, in Speaker order
        constexpr DWORD kSourceSpeaker[kChannels] = { SPEAKER_FRONT_LEFT, SPEAKER_FRONT_RIGHT, SPEAKER_FRONT_CENTER,
                                                      SPEAKER_LOW_FREQUENCY, SPEAKER_BACK_LEFT, SPEAKER_BACK_RIGHT };

        std::atomic<bool> g_surround{ false };
        std::atomic<bool> g_mono{ false };
        std::atomic<bool> g_paused{ false };

        struct Output
        {
            mods::AudioRouting::Selection RoutingSelection{};
            std::uint64_t RegistryRevision{};
            IXAudio2* xa = nullptr;
            IXAudio2MasteringVoice* master = nullptr;
            IXAudio2SourceVoice* voice = nullptr;
        };

        // the master's speakers have a centre, a sub and a back or side pair
        bool HasSurround(DWORD mask)
        {
            bool back = (mask & kBack) == kBack;
            bool side = (mask & kSide) == kSide;
            return (mask & kFront) == kFront && (back || side);
        }

        WAVEFORMATEXTENSIBLE MixFormat()
        {
            // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT: ksmedia.h needs ks.h, which breaks GUID_NULL
            static const GUID kFloat = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
            WAVEFORMATEXTENSIBLE wf{};
            wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            wf.Format.nChannels = kChannels;
            wf.Format.nSamplesPerSec = kRate;
            wf.Format.wBitsPerSample = 32;
            wf.Format.nBlockAlign = kChannels * sizeof(float);
            wf.Format.nAvgBytesPerSec = kRate * kChannels * sizeof(float);
            wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
            wf.Samples.wValidBitsPerSample = 32;
            wf.dwChannelMask = kFront | kBack;
            wf.SubFormat = kFloat;
            return wf;
        }

        // output index of a speaker in a channel mask, outputs follow the mask's bit order
        int OutputOf(DWORD mask, DWORD speaker)
        {
            if (!(mask & speaker))
                return -1;
            DWORD below = mask & (speaker - 1);
            int index = 0;
            for (; below; below &= below - 1) index++;
            return index;
        }

        // every source channel on its own speaker, the back pair on the side pair when the master has no back pair
        std::vector<float> SurroundMatrix(DWORD mask, uint32_t outputs)
        {
            std::vector<float> m(outputs * kChannels, 0.0f);
            bool no_back = (mask & kBack) != kBack;
            for (uint32_t s = 0; s < kChannels; s++)
            {
                DWORD speaker = kSourceSpeaker[s];
                if (no_back && speaker == SPEAKER_BACK_LEFT)
                    speaker = SPEAKER_SIDE_LEFT;
                if (no_back && speaker == SPEAKER_BACK_RIGHT)
                    speaker = SPEAKER_SIDE_RIGHT;
                int o = OutputOf(mask, speaker);
                if (o >= 0)
                    m[o * kChannels + s] = 1.0f;
            }
            return m;
        }

        // L = FL + kCentreFold C + kBackFold BL and R = FR + kCentreFold C + kBackFold BR without the sub, on the first two
        // outputs. Mono, or a mono master, hears the average of the two, as the console's mono downmix.
        std::vector<float> FoldToStereo(uint32_t outputs)
        {
            static const float kLeft[kChannels] = { 1, 0, kCentreFold, 0, kBackFold, 0 };
            static const float kRight[kChannels] = { 0, 1, kCentreFold, 0, 0, kBackFold };
            std::vector<float> m(outputs * kChannels, 0.0f);
            bool average = outputs == 1;
            for (uint32_t s = 0; s < kChannels; s++)
            {
                float left = kLeft[s];
                float right = kRight[s];
                if (average)
                {
                    left = (kLeft[s] + kRight[s]) * 0.5f;
                    right = left;
                }
                m[s] = left;
                if (outputs > 1)
                    m[kChannels + s] = right;
            }
            return m;
        }

        uint32_t MasterOutputs(IXAudio2MasteringVoice* master)
        {
            XAUDIO2_VOICE_DETAILS details{};
            master->GetVoiceDetails(&details);
            return details.InputChannels;
        }

        DWORD MasterMask(IXAudio2MasteringVoice* master, uint32_t outputs)
        {
            DWORD mask = 0;
            master->GetChannelMask(&mask);
            if (mask)
                return mask;
            // a device that names no speakers has the usual layout for its channel count
            if (outputs == 2)
                return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
            if (outputs == 6)
                return kFront | kBack;
            if (outputs == 8)
                return kFront | kBack | kSide;
            return mask;
        }

        const char* OutputName()
        {
            if (g_mono)
                return "mono";
            return g_surround ? "5.1" : "stereo";
        }

        void UpdateRouting(Output& out)
        {
            const auto registry = mods::ServiceRevision();
            const auto routing = mods::Service<mods::AudioRouting>(mods::AudioRoutingService);
            const auto selection = routing ? routing->read() : 0;
            if (registry == out.RegistryRevision && selection == out.RoutingSelection)
                return;
            out.RegistryRevision = registry;
            out.RoutingSelection = selection;

            uint32_t outputs = MasterOutputs(out.master);
            DWORD mask = MasterMask(out.master, outputs);
            bool surround = HasSurround(mask);
            bool mono = false;
            // a 5.1 mix on a device without 5.1 speakers is folded to stereo
            std::vector<float> m = surround ? SurroundMatrix(mask, outputs) : FoldToStereo(outputs);
            if (routing)
                routing->configure(selection, outputs, m.data(), surround, mono);
            const HRESULT result = out.voice->SetOutputMatrix(out.master, kChannels, outputs, m.data());
            if (FAILED(result))
            {
                LOGE("audio: could not apply output matrix (%lX)", static_cast<unsigned long>(result));
                return;
            }
            g_surround = surround;
            g_mono = mono;
            LOGR("audio: %s output, %u device channels, speakers %lX", OutputName(), outputs, mask);
        }

        std::optional<Output> Open()
        {
            Output out;
            if (FAILED(XAudio2Create(&out.xa, 0, XAUDIO2_DEFAULT_PROCESSOR)))
                return std::nullopt;
            if (FAILED(out.xa->CreateMasteringVoice(&out.master)))
                return std::nullopt;
            WAVEFORMATEXTENSIBLE wf = MixFormat();
            if (FAILED(out.xa->CreateSourceVoice(&out.voice, &wf.Format)))
                return std::nullopt;
            UpdateRouting(out);
            return out;
        }

        void Pump(Output& out, const std::function<void(float*, uint32_t)>& render)
        {
            out.voice->Start();
            constexpr uint32_t kFrames = kRate / 100;
            constexpr uint32_t kMinQueued = 3;
            constexpr uint32_t kMaxQueued = 10;
            // one slot more than can be queued, so the one rendered is never one XAudio2 still reads
            constexpr uint32_t kSlots = kMaxQueued + 1;
            std::vector<float> bufs(kSlots * kFrames * kChannels);
            uint32_t depth = kMinQueued;
            bool stopped = false;
            bool background = false;
            ULONGLONG next_focus_check = 0;
            for (uint32_t n = 0;;)
            {
                // A compositor can suspend presentation before the game reaches its focus check at Swap.
                ULONGLONG now = GetTickCount64();
                if (now >= next_focus_check)
                {
                    UpdateRouting(out);
                    auto policy = mods::Service<mods::FocusAudio>("window.background-pause.1");
                    background = policy && policy->shouldMute(app::Window());
                    next_focus_check = now + 20;
                }
                bool pause = background || g_paused.load();
                if (pause != stopped)
                {
                    stopped = pause;
                    if (pause)
                    {
                        out.master->SetVolume(0);
                        out.voice->Stop();
                    }
                    else
                    {
                        out.voice->Start();
                        out.master->SetVolume(1);
                    }
                }
                if (stopped)
                {
                    Sleep(10);
                    continue;
                }
                XAUDIO2_VOICE_STATE st;
                out.voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
                // a starved voice crackles: queue one buffer more each time, up to kMaxQueued
                if (n && !st.BuffersQueued && depth < kMaxQueued)
                {
                    depth++;
                    LOGI("audio: output starved, queueing %u ms", depth * 10);
                }
                if (st.BuffersQueued >= depth)
                {
                    Sleep(2);
                    continue;
                }
                float* b = &bufs[(n % kSlots) * kFrames * kChannels];
                render(b, kFrames);
                XAUDIO2_BUFFER xb{};
                xb.AudioBytes = kFrames * kChannels * sizeof(float);
                xb.pAudioData = reinterpret_cast<const BYTE*>(b);
                out.voice->SubmitSourceBuffer(&xb);
                n++; // only a submitted buffer takes a slot, XAudio2 still reads the queued ones
            }
        }

    } // namespace

    bool IsSurround()
    {
        return g_surround;
    }

    bool IsMono()
    {
        return g_mono;
    }

    void SetPaused(bool paused)
    {
        g_paused = paused;
    }

    void StartOutput(std::function<void(float*, uint32_t)> render)
    {
        std::promise<void> opened;
        std::future<void> known = opened.get_future();
        std::thread([render, opened = std::move(opened)]() mutable
        {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::optional<Output> out = Open();
            opened.set_value();
            if (!out)
            {
                LOGE("audio: XAudio2 unavailable, no sound");
                return;
            }
            Pump(*out, render);
        }).detach();
        known.wait();
    }

} // namespace audio
