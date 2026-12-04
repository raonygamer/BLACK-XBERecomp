#include "Check.hpp"

#include "apu/ADPCM.hpp"
#include "apu/Mixer.hpp"

#include <bjit/Recompiler.hpp>

#include <cmath>
#include <cstring>
#include <vector>

namespace blackout::tests
{
    namespace
    {
        // Title memory for sample data, which the mixer reads where the title put it.
        struct SampleMemory
        {
            bjit::Recompiler Recompiler;
            bjit::Address Base = 0;

            explicit SampleMemory(std::uint32_t size)
            {
                const auto reserved = Recompiler.reserveTitleMemory(0x10000000, 0x20000000, size);
                if (reserved && Recompiler.commitTitleMemory(*reserved, size))
                {
                    Base = *reserved;
                }
            }
        };

        struct Played final : apu::PacketListener
        {
            std::vector<apu::VoiceID> Voices;

            void packetPlayed(apu::VoiceID voice) override
            {
                Voices.push_back(voice);
            }
        };

        // Renders frames of stereo.
        std::vector<float> renderStereo(apu::Mixer& mixer, std::uint32_t frames)
        {
            std::vector<float> out(std::size_t(frames) * 2);
            mixer.render(out, 2);
            return out;
        }

        const TestCase s_ADPCMBlock("An Xbox ADPCM block decodes as IMA ADPCM", []
        {
            // A mono block: first sample 1000, step index 0, then codes of 7 rise and of 0 hold.
            std::uint8_t block[36] = { 0xE8, 0x03, 0, 0 };
            std::memset(block + 4, 0x77, 4);
            std::int16_t frames[65] = {};
            apu::decodeADPCMBlock(block, 1, frames);
            BLACKOUT_CHECK(frames[0] == 1000);
            // Step 7: 7/8 + 7/4 + 7/2 + 7 -> 0 + 1 + 3 + 7 = 11.
            BLACKOUT_CHECK(frames[1] == 1011);
            BLACKOUT_CHECK(frames[8] > frames[7]);
            // Code 0 adds step / 8 and lowers the index, so the rest keeps rising, more slowly.
            bool rising = true;
            for (int i = 9; i < 65; i++)
            {
                rising &= frames[i] >= frames[i - 1];
            }
            BLACKOUT_CHECK(rising);
            BLACKOUT_CHECK(frames[64] - frames[63] < frames[9] - frames[8]);
        });

        const TestCase s_BufferPlays("A 2D buffer plays on the front pair and stops at its end", []
        {
            SampleMemory memory(0x1000);
            BLACKOUT_CHECK(memory.Base != 0);
            if (!memory.Base)
            {
                return;
            }
            // 100 frames of mono 16-bit at half scale.
            for (std::uint32_t i = 0; i < 100; i++)
            {
                bjit::store<std::int16_t>(memory.Base + i * 2, 16384);
            }
            apu::Mixer mixer;
            {
                const auto lock = mixer.lock();
                apu::Voice& voice = mixer.addVoice(1);
                voice.Data = memory.Base;
                voice.Bytes = voice.PlayLength = voice.LoopLength = 200;
                voice.Playing = true;
            }
            const std::vector<float> out = renderStereo(mixer, 200);
            BLACKOUT_CHECK(std::fabs(out[0] - 0.5f) < 1e-3f && std::fabs(out[1] - 0.5f) < 1e-3f);
            BLACKOUT_CHECK(out[2 * 150] == 0 && out[2 * 150 + 1] == 0);
            const auto lock = mixer.lock();
            BLACKOUT_CHECK(!mixer.findVoice(1)->Playing);
        });

        const TestCase s_StreamPackets("A stream plays its packets in order and reports each", []
        {
            SampleMemory memory(0x1000);
            if (!memory.Base)
            {
                BLACKOUT_CHECK(memory.Base != 0);
                return;
            }
            Played played;
            apu::Mixer mixer;
            {
                const auto lock = mixer.lock();
                mixer.setPacketListener(&played);
                apu::Voice& voice = mixer.addVoice(7);
                voice.Stream = true;
                voice.Active = true;
                voice.Packets.push_back({ memory.Base, 64 * 2 });
                voice.Packets.push_back({ memory.Base + 0x100, 64 * 2 });
            }
            static_cast<void>(renderStereo(mixer, 100));
            BLACKOUT_CHECK(played.Voices.size() == 1 && played.Voices[0] == 7);
            static_cast<void>(renderStereo(mixer, 100));
            BLACKOUT_CHECK(played.Voices.size() == 2);
            const auto lock = mixer.lock();
            BLACKOUT_CHECK(mixer.findVoice(7)->Packets.empty());
        });

        const TestCase s_SurroundFold("A 5.1 mix folds to stereo as the console's downmix", []
        {
            SampleMemory memory(0x1000);
            if (!memory.Base)
            {
                BLACKOUT_CHECK(memory.Base != 0);
                return;
            }
            for (std::uint32_t i = 0; i < 64; i++)
            {
                bjit::store<std::int16_t>(memory.Base + i * 2, 8192);
            }
            apu::Mixer mixer;
            {
                const auto lock = mixer.lock();
                apu::Voice& voice = mixer.addVoice(1);
                voice.Data = memory.Base;
                voice.Bytes = voice.PlayLength = voice.LoopLength = 128;
                voice.Playing = true;
                // The centre alone, at full volume.
                voice.BinCount = 1;
                voice.Bins[0] = apu::Centre;
            }
            const std::vector<float> out = renderStereo(mixer, 16);
            BLACKOUT_CHECK(std::fabs(out[0] - 0.25f * 0.707f) < 1e-3f);
            BLACKOUT_CHECK(std::fabs(out[1] - 0.25f * 0.707f) < 1e-3f);
        });
    }
}
