#pragma once

#include "apu/Mixer.hpp"
#include "dsound/DSoundLayout.hpp"

#include <bjit/HostCall.hpp>
#include <bjit/Recompiler.hpp>
#include <bkrnl/Kernel.hpp>

#include <deque>
#include <span>
#include <unordered_map>
#include <vector>

namespace blackout::dsound
{
    // The replacement of the title's DirectSound library. Binds every entry of the library
    // the title reaches to host functions over the APU-style mixer, so that none of the
    // library's own code, which drives the console's audio hardware, runs.
    //
    // Buffers and streams are objects in title memory that name mixer voices. Their state
    // is guarded by the mixer's lock, which the output thread takes as it mixes. Stream
    // callbacks run as the library runs them: on the title's thread, in DirectSoundDoWork,
    // or at once in the call that flushed or released their stream.
    class DirectSound final : private apu::PacketListener
    {
    public:
        DirectSound(bjit::Recompiler& recompiler, bkrnl::Kernel& kernel, apu::Mixer& mixer);
        // Stops the title first, so that no title thread is inside a replacement.
        ~DirectSound();
        DirectSound(const DirectSound&) = delete;
        DirectSound& operator=(const DirectSound&) = delete;

    private:
        struct Buffer
        {
            std::uint32_t References = 1;
            // Sample memory the buffer allocated itself, rather than the title's.
            bjit::Address OwnedData = 0;
        };

        struct Stream
        {
            std::uint32_t References = 1;
            std::uint32_t MaxPackets = 1;
            bjit::Address Callback = 0;
            bjit::Address Context = 0;
            // As the title queued them, in step with the voice's packets.
            std::deque<layout::MediaPacket> Packets;
        };

        // A stream callback still to run.
        struct Completion
        {
            bjit::Address Stream;
            bjit::Address Callback;
            bjit::Address Context;
            std::uint32_t PacketContext;
            std::uint32_t Status;
        };

        void bind(bjit::Address address, std::uint32_t argumentCount, bjit::HostFunction function);
        void bindDevice();
        void bindBuffers();
        void bindStreams();

        // Each of these needs the mixer's lock.
        void readFormat(apu::Voice& voice, bjit::Address format);
        void setFilter(apu::Voice& voice, bjit::Address description);
        void setMixBins(apu::Voice& voice, bjit::Address mixBins);
        void setMixBinVolumes(apu::Voice& voice, bjit::Address mixBins);
        void completePacket(bjit::Address id, const Stream& stream, const layout::MediaPacket& packet, std::uint32_t completed, std::uint32_t status, std::vector<Completion>& callbacks);
        // Completes the stream's packets as flushed, and moves its callbacks still to run,
        // in order, to callbacks.
        void flushStream(bjit::Address id, Stream& stream, apu::Voice& voice, std::vector<Completion>& callbacks);
        bjit::Address describeEffectsImage(bjit::Address image, std::uint32_t size);

        void packetPlayed(apu::VoiceID voice) override;
        // Runs callbacks on the calling title thread; the lock must not be held.
        static void runCallbacks(bjit::CallFrame& frame, std::span<const Completion> callbacks);

        bjit::Recompiler& m_Recompiler;
        bkrnl::Kernel& m_Kernel;
        apu::Mixer& m_Mixer;
        std::vector<bjit::Address> m_Bound;

        bjit::Address m_Device = 0;
        std::unordered_map<bjit::Address, Buffer> m_Buffers;
        std::unordered_map<bjit::Address, Stream> m_Streams;
        std::vector<Completion> m_Completions;
        std::vector<bjit::Address> m_EffectsMemory;
    };
}
