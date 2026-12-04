#include "dsound/DirectSound.hpp"
#include "dsound/Symbols.hpp"

#include <algorithm>
#include <cstring>

namespace blackout::dsound
{
    using bjit::Address;
    using bjit::CallFrame;
    using layout::MediaPacket;

    namespace
    {
        constexpr std::uint32_t s_OK = 0;
        constexpr std::uint32_t s_Fail = 0x80004005;
        constexpr std::uint32_t s_OutOfMemory = 0x8007000E;
        // XMEDIASTATUS_ACCEPT_INPUT.
        constexpr std::uint32_t s_AcceptsInput = 1;
        // DSSTREAMPAUSE_ values.
        constexpr std::uint32_t s_Pause = 1;
        constexpr std::uint32_t s_PauseUntilSynchronized = 2;
        // DSSTREAMFLUSHEX_ASYNC: flush only a stream that is playing.
        constexpr std::uint32_t s_FlushAsynchronously = 1;

        float headroomFor(std::uint32_t flags)
        {
            return flags & layout::Caps::NoDefaultHeadroom ? 1.0f : apu::gainOf(-600);
        }
    }

    void DirectSound::completePacket(Address id, const Stream& stream, const MediaPacket& packet, std::uint32_t completed, std::uint32_t status, std::vector<Completion>& callbacks)
    {
        if (packet.CompletedSize)
        {
            bjit::store(packet.CompletedSize, completed);
        }
        if (packet.Status)
        {
            bjit::store(packet.Status, status);
        }
        if (stream.Callback)
        {
            callbacks.push_back({ id, stream.Callback, stream.Context, packet.CompletionEventOrContext, status });
        }
        else if (packet.CompletionEventOrContext)
        {
            m_Kernel.setEvent(packet.CompletionEventOrContext);
        }
    }

    void DirectSound::flushStream(Address id, Stream& stream, apu::Voice& voice, std::vector<Completion>& callbacks)
    {
        const auto queued = std::ranges::stable_partition(m_Completions, [id](const Completion& completion)
        {
            return completion.Stream != id;
        });
        callbacks.insert(callbacks.end(), queued.begin(), queued.end());
        m_Completions.erase(queued.begin(), queued.end());
        // The packet playing reports what it played.
        std::uint32_t played = voice.bytesOf(static_cast<std::uint32_t>(voice.Position));
        for (const MediaPacket& packet : stream.Packets)
        {
            completePacket(id, stream, packet, std::min(played, packet.MaxSize), MediaPacket::StatusFlushed, callbacks);
            played = 0;
        }
        stream.Packets.clear();
        voice.Packets.clear();
        voice.Filter.reset();
        voice.Position = 0;
        voice.deactivate();
    }

    void DirectSound::packetPlayed(apu::VoiceID voice)
    {
        const auto found = m_Streams.find(voice);
        if (found == m_Streams.end() || found->second.Packets.empty())
        {
            return;
        }
        Stream& stream = found->second;
        const MediaPacket packet = stream.Packets.front();
        stream.Packets.pop_front();
        completePacket(voice, stream, packet, packet.MaxSize, MediaPacket::StatusSuccess, m_Completions);
    }

    void DirectSound::bindStreams()
    {
        bind(symbols::DirectSoundCreateStream, 2, [this](CallFrame& frame)
        {
            const auto description = bjit::load<layout::StreamDescription>(frame.argument(0));
            const auto lock = m_Mixer.lock();
            const Address object = m_Kernel.allocatePool(layout::Stream::Size);
            if (!object)
            {
                frame.returns(s_OutOfMemory);
                return;
            }
            std::memset(bjit::toPointer<void>(object), 0, layout::Stream::Size);
            bjit::store(object, layout::Stream{ layout::Stream::MediaObjectVtable, layout::Stream::SecondVtable });
            m_Streams[object] = Stream{
                .References = 1,
                .MaxPackets = std::max(description.MaxAttachedPackets, 1u),
                .Callback = description.Callback,
                .Context = description.Context,
                .Packets = {},
            };
            apu::Voice& voice = m_Mixer.addVoice(object);
            voice.Stream = true;
            readFormat(voice, description.Format);
            setMixBins(voice, description.MixBins);
            voice.Is3D = description.Flags & layout::Caps::Control3D;
            voice.Headroom = headroomFor(description.Flags);
            bjit::store(frame.argument(1), object);
            frame.returns(s_OK);
        });

        // The stream methods: each finds the stream and its voice under the lock, or fails.
        // Callbacks a method flushed run on the calling thread once the lock is let go.
        const auto method = [this](Address address, std::uint32_t arguments, auto function)
        {
            bind(address, arguments, [this, function](CallFrame& frame)
            {
                std::vector<Completion> flushed;
                std::uint32_t result = s_Fail;
                {
                    const auto lock = m_Mixer.lock();
                    const Address object = frame.argument(0);
                    const auto stream = m_Streams.find(object);
                    apu::Voice* const voice = m_Mixer.findVoice(object);
                    if (stream != m_Streams.end() && voice)
                    {
                        result = function(frame, stream->second, *voice, flushed);
                    }
                }
                runCallbacks(frame, flushed);
                if (!frame.ended())
                {
                    frame.returns(result);
                }
            });
        };

        method(symbols::CDirectSoundStream_AddRef, 1, [](CallFrame&, Stream& stream, apu::Voice&, std::vector<Completion>&) -> std::uint32_t
        {
            return ++stream.References;
        });
        method(symbols::CDirectSoundStream_Release, 1, [this](CallFrame& frame, Stream& stream, apu::Voice& voice, std::vector<Completion>& flushed) -> std::uint32_t
        {
            if (--stream.References > 0)
            {
                return stream.References;
            }
            const Address object = frame.argument(0);
            flushStream(object, stream, voice, flushed);
            m_Mixer.removeVoice(object);
            m_Streams.erase(object);
            m_Kernel.freePool(object);
            return 0;
        });
        method(symbols::CDirectSoundStream_GetInfo, 2, [](CallFrame& frame, Stream&, apu::Voice& voice, std::vector<Completion>&) -> std::uint32_t
        {
            const apu::SampleFormat& format = voice.Format;
            const std::uint32_t sample = format.Coding == apu::Encoding::XboxADPCM ? apu::ADPCMBlockBytes * format.Channels : format.BlockAlign;
            bjit::store(frame.argument(1), layout::MediaInfo{ layout::MediaInfo::FixedSampleSize | layout::MediaInfo::FixedPacketAlignment, sample, 0, 0 });
            return s_OK;
        });
        method(symbols::CDirectSoundStream_GetStatus, 2, [](CallFrame& frame, Stream& stream, apu::Voice&, std::vector<Completion>&) -> std::uint32_t
        {
            bjit::store(frame.argument(1), stream.Packets.size() < stream.MaxPackets ? s_AcceptsInput : 0u);
            return s_OK;
        });
        method(symbols::CDirectSoundStream_Process, 3, [](CallFrame& frame, Stream& stream, apu::Voice& voice, std::vector<Completion>&) -> std::uint32_t
        {
            const Address input = frame.argument(1);
            if (!input)
            {
                return s_OK;
            }
            const auto packet = bjit::load<MediaPacket>(input);
            if (packet.CompletedSize)
            {
                bjit::store<std::uint32_t>(packet.CompletedSize, 0);
            }
            if (packet.Status)
            {
                bjit::store(packet.Status, MediaPacket::StatusPending);
            }
            if (!voice.Active)
            {
                voice.Filter.reset();
            }
            stream.Packets.push_back(packet);
            voice.Packets.push_back({ packet.Buffer, packet.MaxSize });
            voice.Active = true;
            voice.Ending = false;
            return s_OK;
        });
        // Plays out what is queued, then goes quiet.
        method(symbols::CDirectSoundStream_Discontinuity, 1, [this](CallFrame& frame, Stream& stream, apu::Voice& voice, std::vector<Completion>& flushed) -> std::uint32_t
        {
            if (!voice.Packets.empty())
            {
                voice.Ending = true;
            }
            else if (voice.Active)
            {
                flushStream(frame.argument(0), stream, voice, flushed);
            }
            return s_OK;
        });
        method(symbols::CDirectSoundStream_Flush, 1, [this](CallFrame& frame, Stream& stream, apu::Voice& voice, std::vector<Completion>& flushed) -> std::uint32_t
        {
            flushStream(frame.argument(0), stream, voice, flushed);
            return s_OK;
        });
        method(symbols::CDirectSoundStream_FlushEx, 4, [this](CallFrame& frame, Stream& stream, apu::Voice& voice, std::vector<Completion>& flushed) -> std::uint32_t
        {
            if (frame.argument(3) & s_FlushAsynchronously && !voice.Active)
            {
                return s_OK;
            }
            flushStream(frame.argument(0), stream, voice, flushed);
            return s_OK;
        });
        method(symbols::CDirectSoundStream_Pause, 2, [](CallFrame& frame, Stream&, apu::Voice& voice, std::vector<Completion>&) -> std::uint32_t
        {
            voice.Paused = frame.argument(1) == s_Pause;
            voice.Synchronized = frame.argument(1) == s_PauseUntilSynchronized;
            return s_OK;
        });
        method(symbols::CDirectSoundStream_SetVolume, 2, [](CallFrame& frame, Stream&, apu::Voice& voice, std::vector<Completion>&) -> std::uint32_t
        {
            voice.Volume = apu::gainOf(static_cast<std::int32_t>(frame.argument(1)));
            return s_OK;
        });
        method(symbols::CDirectSoundStream_SetHeadroom, 2, [](CallFrame& frame, Stream&, apu::Voice& voice, std::vector<Completion>&) -> std::uint32_t
        {
            voice.Headroom = apu::gainOf(-static_cast<std::int32_t>(frame.argument(1)));
            return s_OK;
        });
        method(symbols::CDirectSoundStream_SetMixBins, 2, [this](CallFrame& frame, Stream&, apu::Voice& voice, std::vector<Completion>&) -> std::uint32_t
        {
            setMixBins(voice, frame.argument(1));
            return s_OK;
        });
        method(symbols::CDirectSoundStream_SetMixBinVolumes, 2, [this](CallFrame& frame, Stream&, apu::Voice& voice, std::vector<Completion>&) -> std::uint32_t
        {
            setMixBinVolumes(voice, frame.argument(1));
            return s_OK;
        });
    }
}
