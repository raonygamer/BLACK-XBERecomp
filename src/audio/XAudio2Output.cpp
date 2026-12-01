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
#include "audio/Output.hpp"
#include "common/Options.hpp"
#include "core/log.h"

namespace audio
{

    namespace
    {

        // the console's stereo downmix in the DOLBY image: centre and back pair at -3 dB, no sub
        constexpr float s_CentreFold = 0.707f;
        constexpr float s_BackFold = 0.707f;
        constexpr DWORD s_Front = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY;
        constexpr DWORD s_Back = SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
        constexpr DWORD s_Side = SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT;
        // the speaker of each source channel, in Speaker order
        constexpr DWORD s_SourceSpeaker[s_Channels] = { SPEAKER_FRONT_LEFT, SPEAKER_FRONT_RIGHT, SPEAKER_FRONT_CENTER,
                                                        SPEAKER_LOW_FREQUENCY, SPEAKER_BACK_LEFT, SPEAKER_BACK_RIGHT };

        std::atomic<bool> s_Surround{ false };
        std::atomic<bool> s_Mono{ false };
        std::atomic<bool> s_Paused{ false };

        struct Output
        {
            mods::AudioRouting::Selection RoutingSelection{};
            std::uint64_t RegistryRevision{};
            IXAudio2* Xa = nullptr;
            IXAudio2MasteringVoice* Master = nullptr;
            IXAudio2SourceVoice* Voice = nullptr;
        };

        // the master's speakers have a centre, a sub and a back or side pair
        bool hasSurround(DWORD mask)
        {
            bool back = (mask & s_Back) == s_Back;
            bool side = (mask & s_Side) == s_Side;
            return (mask & s_Front) == s_Front && (back || side);
        }

        WAVEFORMATEXTENSIBLE mixFormat()
        {
            // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT: ksmedia.h needs ks.h, which breaks GUID_NULL
            static const GUID s_Float = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
            WAVEFORMATEXTENSIBLE wf{};
            wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            wf.Format.nChannels = s_Channels;
            wf.Format.nSamplesPerSec = s_Rate;
            wf.Format.wBitsPerSample = 32;
            wf.Format.nBlockAlign = s_Channels * sizeof(float);
            wf.Format.nAvgBytesPerSec = s_Rate * s_Channels * sizeof(float);
            wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
            wf.Samples.wValidBitsPerSample = 32;
            wf.dwChannelMask = s_Front | s_Back;
            wf.SubFormat = s_Float;
            return wf;
        }

        // output index of a speaker in a channel mask, outputs follow the mask's bit order
        int outputOf(DWORD mask, DWORD speaker)
        {
            if (!(mask & speaker))
                return -1;
            DWORD below = mask & (speaker - 1);
            int index = 0;
            for (; below; below &= below - 1) index++;
            return index;
        }

        // every source channel on its own speaker, the back pair on the side pair when the master has no back pair
        std::vector<float> surroundMatrix(DWORD mask, uint32_t outputs)
        {
            std::vector<float> m(outputs * s_Channels, 0.0f);
            bool no_back = (mask & s_Back) != s_Back;
            for (uint32_t s = 0; s < s_Channels; s++)
            {
                DWORD speaker = s_SourceSpeaker[s];
                if (no_back && speaker == SPEAKER_BACK_LEFT)
                    speaker = SPEAKER_SIDE_LEFT;
                if (no_back && speaker == SPEAKER_BACK_RIGHT)
                    speaker = SPEAKER_SIDE_RIGHT;
                int o = outputOf(mask, speaker);
                if (o >= 0)
                    m[o * s_Channels + s] = 1.0f;
            }
            return m;
        }

        // L = FL + kCentreFold C + kBackFold BL and R = FR + kCentreFold C + kBackFold BR without the sub, on the first two
        // outputs. Mono, or a mono master, hears the average of the two, as the console's mono downmix.
        std::vector<float> foldToStereo(uint32_t outputs)
        {
            static const float s_Left[s_Channels] = { 1, 0, s_CentreFold, 0, s_BackFold, 0 };
            static const float s_Right[s_Channels] = { 0, 1, s_CentreFold, 0, 0, s_BackFold };
            std::vector<float> m(outputs * s_Channels, 0.0f);
            bool average = outputs == 1;
            for (uint32_t s = 0; s < s_Channels; s++)
            {
                float left = s_Left[s];
                float right = s_Right[s];
                if (average)
                {
                    left = (s_Left[s] + s_Right[s]) * 0.5f;
                    right = left;
                }
                m[s] = left;
                if (outputs > 1)
                    m[s_Channels + s] = right;
            }
            return m;
        }

        uint32_t masterOutputs(IXAudio2MasteringVoice* master)
        {
            XAUDIO2_VOICE_DETAILS details{};
            master->GetVoiceDetails(&details);
            return details.InputChannels;
        }

        DWORD masterMask(IXAudio2MasteringVoice* master, uint32_t outputs)
        {
            DWORD mask = 0;
            master->GetChannelMask(&mask);
            if (mask)
                return mask;
            // a device that names no speakers has the usual layout for its channel count
            if (outputs == 2)
                return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
            if (outputs == 6)
                return s_Front | s_Back;
            if (outputs == 8)
                return s_Front | s_Back | s_Side;
            return mask;
        }

        const char* outputName()
        {
            if (s_Mono)
                return "mono";
            return s_Surround ? "5.1" : "stereo";
        }

        void updateRouting(Output& out)
        {
            const auto registry = mods::serviceRevision();
            const auto routing = mods::service<mods::AudioRouting>(mods::AudioRoutingService);
            const auto selection = routing ? routing->read() : 0;
            if (registry == out.RegistryRevision && selection == out.RoutingSelection)
                return;
            out.RegistryRevision = registry;
            out.RoutingSelection = selection;

            uint32_t outputs = masterOutputs(out.Master);
            DWORD mask = masterMask(out.Master, outputs);
            bool surround = hasSurround(mask);
            bool mono = false;
            // a 5.1 mix on a device without 5.1 speakers is folded to stereo
            std::vector<float> m = surround ? surroundMatrix(mask, outputs) : foldToStereo(outputs);
            if (routing)
                routing->configure(selection, outputs, m.data(), surround, mono);
            const HRESULT result = out.Voice->SetOutputMatrix(out.Master, s_Channels, outputs, m.data());
            if (FAILED(result))
            {
                LOGE("audio: could not apply output matrix (%lX)", static_cast<unsigned long>(result));
                return;
            }
            s_Surround = surround;
            s_Mono = mono;
            LOGR("audio: %s output, %u device channels, speakers %lX", outputName(), outputs, mask);
        }

        std::optional<Output> open()
        {
            Output out;
            if (FAILED(XAudio2Create(&out.Xa, 0, XAUDIO2_DEFAULT_PROCESSOR)))
                return std::nullopt;
            if (FAILED(out.Xa->CreateMasteringVoice(&out.Master)))
                return std::nullopt;
            WAVEFORMATEXTENSIBLE wf = mixFormat();
            if (FAILED(out.Xa->CreateSourceVoice(&out.Voice, &wf.Format)))
                return std::nullopt;
            updateRouting(out);
            return out;
        }

        void pump(Output& out, const std::function<void(float*, uint32_t)>& render)
        {
            out.Voice->Start();
            constexpr uint32_t kFrames = s_Rate / 100;
            constexpr uint32_t kMinQueued = 3;
            constexpr uint32_t kMaxQueued = 10;
            // one slot more than can be queued, so the one rendered is never one XAudio2 still reads
            constexpr uint32_t kSlots = kMaxQueued + 1;
            std::vector<float> bufs(kSlots * kFrames * s_Channels);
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
                    updateRouting(out);
                    auto policy = mods::service<mods::FocusAudio>("window.background-pause.1");
                    background = policy && policy->shouldMute(app::Window());
                    next_focus_check = now + 20;
                }
                bool pause = background || s_Paused.load();
                if (pause != stopped)
                {
                    stopped = pause;
                    if (pause)
                    {
                        out.Master->SetVolume(0);
                        out.Voice->Stop();
                    }
                    else
                    {
                        out.Voice->Start();
                        out.Master->SetVolume(1);
                    }
                }
                if (stopped)
                {
                    Sleep(10);
                    continue;
                }
                XAUDIO2_VOICE_STATE st;
                out.Voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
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
                float* b = &bufs[(n % kSlots) * kFrames * s_Channels];
                render(b, kFrames);
                XAUDIO2_BUFFER xb{};
                xb.AudioBytes = kFrames * s_Channels * sizeof(float);
                xb.pAudioData = reinterpret_cast<const BYTE*>(b);
                out.Voice->SubmitSourceBuffer(&xb);
                n++; // only a submitted buffer takes a slot, XAudio2 still reads the queued ones
            }
        }

    } // namespace

    bool isSurround()
    {
        return s_Surround;
    }

    bool isMono()
    {
        return s_Mono;
    }

    void setPaused(bool paused)
    {
        s_Paused = paused;
    }

    void startOutput(std::function<void(float*, uint32_t)> render)
    {
        std::promise<void> opened;
        std::future<void> known = opened.get_future();
        std::thread([render, opened = std::move(opened)]() mutable
        {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::optional<Output> out = open();
            opened.set_value();
            if (!out)
            {
                LOGE("audio: XAudio2 unavailable, no sound");
                return;
            }
            pump(*out, render);
        }).detach();
        known.wait();
    }

} // namespace audio
