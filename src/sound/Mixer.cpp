// decoding, levels and the mix
#include <chrono>

#include "sound/Sound.hpp"

namespace sound
{

    const int s_Index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
    const int s_Step[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21,
        23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
        73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
        230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
        724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
        2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
        7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
        22385, 24623, 27086, 29794, 32767
    };

    // one 36 byte per channel IMA block, the voice plays 64 of its 65 frames
    void decodeBlock(const uint8_t* b, int ch, int16_t* out)
    {
        for (int c = 0; c < ch; c++)
        {
            // header per channel: 16 bit first sample, step index
            int pred = int16_t(b[c * 4] | b[c * 4 + 1] << 8);
            int idx = std::min<int>(b[c * 4 + 2], 88);
            out[c] = int16_t(pred);
            const uint8_t* d = b + ch * 4;
            for (int k = 0; k < 8; k++)
            {
                // 4 bytes of 8 nibbles per channel, channels interleaved
                for (int j = 0; j < 8; j++)
                {
                    int n = (d[(k * ch + c) * 4 + j / 2] >> ((j & 1) * 4)) & 15;
                    int step = s_Step[idx];
                    int diff = step >> 3;
                    if (n & 1)
                        diff += step >> 2;
                    if (n & 2)
                        diff += step >> 1;
                    if (n & 4)
                        diff += step;
                    pred = std::clamp(n & 8 ? pred - diff : pred + diff, -32768, 32767);
                    idx = std::clamp(idx + s_Index[n], 0, 88);
                    out[(1 + k * 8 + j) * ch + c] = int16_t(pred);
                }
            }
        }
    }

    // The decoded ADPCM block at guest address at. A frame between two blocks reads both, so the one before stays too.
    const int16_t* decodedBlock(Voice& v, int64_t at)
    {
        if (at == v.Block)
            return v.Decoded[v.Slot];
        int64_t before = v.BlockDecodedNow ? v.Block : -1;
        if (at != v.SpareBlock)
        {
            int16_t* into = v.Decoded[v.Slot ^ 1];
            decodeBlock(static_cast<const uint8_t*>(HostPtr(uint32_t(at))), std::min<int>(v.Channels, 8), into);
        }
        v.SpareBlock = before;
        v.Block = at;
        v.Slot ^= 1;
        v.BlockDecodedNow = true;
        return v.Decoded[v.Slot];
    }

    // sample of channel c at frame f of memory starting at data
    float sample(Voice& v, uint32_t data, uint32_t f, int c)
    {
        c = std::min<int>(c, v.Channels - 1);
        const uint8_t* p = static_cast<const uint8_t*>(HostPtr(data));
        if (v.Tag == s_FormatXboxAdpcm)
        {
            int64_t at = int64_t(data) + int64_t(f / s_AdpcmFrames) * s_AdpcmBlockBytes * v.Channels;
            return decodedBlock(v, at)[(f % s_AdpcmFrames) * v.Channels + c] / 32768.0f;
        }
        if (v.Bits == 8)
            return (p[f * v.Align + c] - 128) / 128.0f;
        int16_t s;
        std::memcpy(&s, p + f * v.Align + c * 2, 2);
        return s / 32768.0f;
    }

    void complete(Voice& v, Packet& pk, uint32_t status)
    {
        if (pk.CompletedPtr)
            W32(pk.CompletedPtr, status == 0 ? pk.Size : pk.Used);
        if (pk.StatusPtr)
            W32(pk.StatusPtr, status);
        if (v.Callback)
        {
            PendingCompletions.push_back({ v.Obj, v.Callback, v.Context, pk.Context, status });
            DoneCv.notify_one();
        }
        else if (pk.Context)
        {
            if (ObjectRef e = FromHandle(pk.Context))
                SetEvent(*e);
        }
    }

    // Degrees from straight ahead, plus to the right. The library's octant estimate (0x21BC01), not atan2: it picks
    // the 3 degree HRTF entry and the interaural delay.
    float azimuth(const float d[3], const float front[3], const float right[3])
    {
        float ahead = d[0] * front[0] + d[1] * front[1] + d[2] * front[2];
        float side = d[0] * right[0] + d[1] * right[1] + d[2] * right[2];
        float a = std::fabs(ahead);
        float s = std::fabs(side);
        float deg = 0;
        if (a > s)
            deg = 45 * s / a;
        else if (s > 0)
            deg = 90 - 45 * a / s;
        if (ahead < 0)
            deg = 180 - deg;
        return side < 0 ? -deg : deg;
    }

    // Interaural delay in samples, above 0 the left ear hears later. Black's light HRTF table (0x2233B0) holds it
    // in the last byte of the far ear's filter, one entry every 3 degrees. With speakers behind the listener a sound
    // behind takes the entry of its mirror in front (0x4D4D6C in Double Agent).
    float itd(float azimuth, bool surround)
    {
        if (surround && std::fabs(azimuth) > 90)
            azimuth = std::copysign(180 - std::fabs(azimuth), azimuth);
        static const uint8_t s_Delay[61] = { 0, 2, 3, 4, 4, 5, 6, 9, 10, 11, 12, 12, 13, 14, 17, 18,
                                             19, 20, 21, 21, 22, 23, 24, 25, 26, 28, 29, 29, 31, 30, 30, 31,
                                             30, 28, 27, 28, 27, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15,
                                             14, 13, 13, 12, 11, 8, 7, 6, 6, 3, 2, 2, 0 };
        if (!(std::fabs(azimuth) <= 180))
            return 0;
        int deg = int(std::fabs(azimuth) + 1.5f) / 3 * 3;
        float delay = s_Delay[deg / 3];
        return azimuth < 0 ? -delay : delay;
    }

    // distance attenuation, 1.0 inside the minimum distance
    float attenuation(const Voice& v, float dist)
    {
        if (dist <= v.MinDist)
            return 1.0f;
        if (v.Curve.empty())
            return v.MinDist / std::min(dist, v.MaxDist);
        if (v.MaxDist <= v.MinDist)
            return 1.0f;
        // points spread evenly from min to max distance, 1.0 at min
        float pos = (std::min(dist, v.MaxDist) - v.MinDist) / (v.MaxDist - v.MinDist) * v.Curve.size();
        size_t i = std::min(size_t(pos), v.Curve.size() - 1);
        float from = i ? v.Curve[i - 1] : 1.0f;
        return from + (v.Curve[i] - from) * (pos - i);
    }

    // Share of a 3D voice for the crosstalk pair behind, by power (0x4D1986 in Double Agent): none to 45 degrees,
    // half at 90, all from 135, drawn towards half and half within half a unit of the head. Black turns sounds on the
    // horizontal plane only, so no elevation.
    float backShare(float azimuth, float dist)
    {
        float back = std::clamp(std::fabs(azimuth) / 90 - 0.5f, 0.0f, 1.0f);
        if (dist < 0.5f)
            back = ((back - 0.5f) * dist + 1) * 0.5f;
        return back;
    }

    // Where a 3D voice sits for the library's 3D pass (DSOUND 0x219074): distance attenuation and azimuth
    Place locate(const Voice& v)
    {
        Place at;
        if (!v.Is3D || v.Mode == 2)
            return at;
        at.On = true;
        bool rel = v.Mode == 1; // the position is already in listener space
        float d[3] = { v.P[0], v.P[1], v.P[2] };
        for (int i = 0; i < 3 && !rel; i++) d[i] -= Listener[i];
        float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        at.Att = attenuation(v, dist);
        static const float s_HeadFront[3] = { 0, 0, 1 };
        static const float s_HeadRight[3] = { 1, 0, 0 };
        float right[3] = { Top[1] * Front[2] - Top[2] * Front[1], Top[2] * Front[0] - Top[0] * Front[2],
                           Top[0] * Front[1] - Top[1] * Front[0] };
        float level[3] = { d[0], 0, d[2] }; // the library turns the sound on the horizontal plane only
        const float* front = rel ? s_HeadFront : Front;
        const float* side = rel ? s_HeadRight : right;
        at.Azimuth = azimuth(level, front, side);
        // surround without headphones splits the crosstalk pairs (0x4CF3F7 in Double Agent)
        if (audio::isSurround() && !Headphones)
        {
            float back = backShare(at.Azimuth, dist);
            at.Front = std::sqrt(1 - back);
            at.Back = std::sqrt(back);
        }
        return at;
    }

    // mix bins 6 to 9 are the crosstalk front left, front right, back left and back right
    constexpr uint32_t s_CrosstalkFrontLeft = 6;
    constexpr uint32_t s_CrosstalkFrontRight = 7;
    constexpr uint32_t s_CrosstalkBackLeft = 8;
    constexpr uint32_t s_CrosstalkBackRight = 9;

    // The library's level of a 3D voice in a bin (0x21E94D): the crosstalk pairs take their shares, every bin takes the
    // distance attenuation. Left and right come from the HRTF.
    float binScale(const Place& at, uint32_t bin)
    {
        if (!at.On)
            return 1.0f;
        if (bin == s_CrosstalkFrontLeft || bin == s_CrosstalkFrontRight)
            return at.Att * at.Front;
        if (bin == s_CrosstalkBackLeft || bin == s_CrosstalkBackRight)
            return at.Att * at.Back;
        return at.Att;
    }

    // Row of a voice channel's level. A mono 3D voice leaves the HRTF as two ears: the left ear feeds the left
    // crosstalk bins, the right ear the right ones, every other bin hears the voice as it is.
    uint32_t rowOf(const Place& at, const Voice& v, uint32_t c, uint32_t bin)
    {
        if (!at.On || v.Channels != 1)
            return c;
        if (bin == s_CrosstalkFrontLeft || bin == s_CrosstalkBackLeft)
            return s_LeftEar;
        if (bin == s_CrosstalkFrontRight || bin == s_CrosstalkBackRight)
            return s_RightEar;
        return s_Dry;
    }

    // The speaker each mix bin reaches. Bins 0 to 5 are the speakers, the crosstalk bins join the front and back pairs.
    // Black's effects image adds bins 19 to 24 to FL FR BL BR C LFE (effects 7 to 12) and bins 25 and 13 to 16 to
    // FL FR BL BR C inverted (effects 2 to 6), with the filters the game sets at boot (0xB8950 through SetEffectData).
    // The game's pan law sends a negative gain to the inverted bins (0x8D480). The rest are effect sends.
    constexpr int8_t s_NoSpeaker = -1;
    constexpr int8_t s_BinSpeaker[32] = {
        audio::FrontLeft, audio::FrontRight, audio::Centre, audio::Sub, audio::BackLeft, audio::BackRight,
        audio::FrontLeft, audio::FrontRight, audio::BackLeft, audio::BackRight,
        s_NoSpeaker, s_NoSpeaker, s_NoSpeaker,
        audio::FrontRight, audio::BackLeft, audio::BackRight, audio::Centre,
        s_NoSpeaker, s_NoSpeaker,
        audio::FrontLeft, audio::FrontRight, audio::BackLeft, audio::BackRight, audio::Centre, audio::Sub,
        audio::FrontLeft,
        s_NoSpeaker, s_NoSpeaker, s_NoSpeaker, s_NoSpeaker, s_NoSpeaker, s_NoSpeaker
    };
    constexpr uint32_t s_InvertedBins = 1u << 13 | 1u << 14 | 1u << 15 | 1u << 16 | 1u << 25;

    // slots that reach one speaker add up, as the voice processor and the effects add into the bins
    void placeBin(uint32_t bin, float x, float g[s_Outs])
    {
        bool inverted = s_InvertedBins >> bin & 1;
        g[s_BinSpeaker[bin]] += inverted ? -x : x;
    }

    // Gain of each row on host left and right and into the reverb.
    // Rows are the voice's channels, or the two ears and the voice itself for a mono 3D voice. A hardware voice
    // holds two channels and owns a run of slots, which alternate between them.
    Gains levels(const Voice& v, const Place& at)
    {
        static const uint8_t s_Front[2] = { 0, 1 };
        const uint8_t* bin = v.Nbins ? v.Bin : s_Front;
        uint32_t n = v.Nbins ? v.Nbins : 2;
        uint32_t voices = (std::max<uint32_t>(v.Channels, 1) - 1) / 2 + 1;
        uint32_t per = std::max<uint32_t>(n / voices, 2);
        uint32_t step = v.Channels == 1 ? 1 : 2;
        bool speakers = false;
        // muted speaker bins do not count: such a voice is heard through its effect send
        for (uint32_t s = 0; s < n; s++)
        {
            uint32_t b = bin[s];
            int8_t to = s_BinSpeaker[b];
            bool speaker = to != s_NoSpeaker && to != audio::Sub;
            speakers |= speaker && v.BinMb[b] > -10000;
        }
        Gains g;
        for (uint32_t c = 0; c < v.Channels && c < 2; c++)
        {
            for (uint32_t s = c; s < per && s < n; s += step)
            {
                uint32_t b = bin[s];
                float x = db(v.BinMb[b]) * v.Volume * v.Headroom * binScale(at, b);
                uint32_t r = rowOf(at, v, c, b);
                if (s_Sends >> b & 1)
                {
                    g.Send[r] += std::ldexp(x, -BinHeadroom[b]);
                    continue;
                }
                if (speakers && s_BinSpeaker[b] == s_NoSpeaker)
                    continue; // other effect sends
                float* row = g.Out[r];
                if (speakers)
                {
                    placeBin(b, x, row);
                    continue;
                }
                // a voice with no speaker bin plays on the front pair
                row[audio::FrontLeft] = std::max(row[audio::FrontLeft], x);
                row[audio::FrontRight] = std::max(row[audio::FrontRight], x);
            }
        }
        // a sound placed at NaN goes silent alone; its NaN gain would silence the whole mix
        for (uint32_t r = 0; r < s_Rows; r++)
        {
            for (uint32_t o = 0; o < s_Outs; o++)
                if (!std::isfinite(g.Out[r][o]))
                    g.Out[r][o] = 0;
            if (!std::isfinite(g.Send[r]))
                g.Send[r] = 0;
        }
        return g;
    }

    // 3D levels follow the listener once a game frame: stepped per block, a fast turn clicks
    Gains updateRamp(Voice& v, const Gains& g, uint32_t frames)
    {
        if (!v.HasGain)
            v.Gain = g;
        v.HasGain = true;
        Gains step;
        for (uint32_t r = 0; r < s_Rows; r++)
        {
            for (uint32_t o = 0; o < s_Outs; o++) step.Out[r][o] = (g.Out[r][o] - v.Gain.Out[r][o]) / float(frames);
            step.Send[r] = (g.Send[r] - v.Gain.Send[r]) / float(frames);
        }
        return step;
    }

    // a row's level on one output or on the reverb send, ramped across the block
    struct Lane
    {
        uint32_t Row;
        uint32_t Out;
        float Gain;
        float Step;
    };

    // The levels a block can hear. A level that is zero at both ends of its ramp only ever adds zero to a mix that
    // starts at +0, so leaving it out changes no bit.
    struct Lanes
    {
        Lane Out[s_Rows * s_Outs];
        uint32_t Outs = 0;
        Lane Send[s_Rows];
        uint32_t Sends = 0;
    };

    Lanes audibleLanes(const Gains& from, const Gains& step)
    {
        Lanes l;
        for (uint32_t r = 0; r < s_Rows; r++)
        {
            for (uint32_t o = 0; o < s_Outs; o++)
            {
                if (from.Out[r][o] != 0 || step.Out[r][o] != 0)
                    l.Out[l.Outs++] = { r, o, from.Out[r][o], step.Out[r][o] };
            }
            if (from.Send[r] != 0 || step.Send[r] != 0)
                l.Send[l.Sends++] = { r, 0, from.Send[r], step.Send[r] };
        }
        return l;
    }

    // one frame of the voice's rows into the mix, each level a step further along its ramp
    void mixFrame(Lanes& l, const float s[s_Rows], float* frame, float& send)
    {
        for (uint32_t k = 0; k < l.Outs; k++)
        {
            Lane& a = l.Out[k];
            a.Gain += a.Step;
            frame[a.Out] += s[a.Row] * a.Gain;
        }
        for (uint32_t k = 0; k < l.Sends; k++)
        {
            Lane& a = l.Send[k];
            a.Gain += a.Step;
            send += s[a.Row] * a.Gain;
        }
    }

    // the 3D voice's recent samples, the ear further from the sound reads them later
    void pushEar(Voice& v, float x)
    {
        v.Ear[v.EarPos % s_EarLength] = x;
        v.EarPos++;
    }

    float earAt(const Voice& v, float delay)
    {
        float back = std::max(delay, 0.0f);
        uint32_t whole = uint32_t(back);
        float part = back - float(whole);
        float now = v.Ear[(v.EarPos - 1 - whole) % s_EarLength];
        float before = v.Ear[(v.EarPos - 2 - whole) % s_EarLength];
        return now + (before - now) * part;
    }

    // The stream's two channels at its position, between this frame and the next. Finished packets complete on the
    // way; false once it has run dry.
    bool streamFrame(Voice& v, float s[2])
    {
        uint32_t f = uint32_t(v.Pos);
        while (!v.Packets.empty() && f >= framesOf(v, v.Packets.front().Size))
        {
            Packet pk = v.Packets.front();
            v.Packets.pop_front();
            pk.Used = pk.Size;
            complete(v, pk, 0);
            v.Pos -= framesOf(v, pk.Size);
            f = uint32_t(v.Pos);
        }
        if (v.Packets.empty())
        {
            v.Pos = 0;
            if (v.Ending)
                deactivate(v);
            return false;
        }
        Packet& pk = v.Packets.front();
        float t = float(v.Pos - f);
        int channels = std::min<int>(v.Channels, 2);
        for (int c = 0; c < channels; c++)
        {
            float now = sample(v, pk.Data, f, c);
            float next = now;
            if (f + 1 < framesOf(v, pk.Size))
                next = sample(v, pk.Data, f + 1, c);
            else if (v.Packets.size() > 1)
                next = sample(v, v.Packets[1].Data, 0, c);
            s[c] = now + (next - now) * t;
        }
        if (channels == 1)
            s[1] = s[0]; // a mono voice reads its one channel as both
        return true;
    }

    // a buffer's frames it plays to, or loops between; the mix holds the lock, so they stay for the block
    struct Region
    {
        uint32_t Start;
        uint32_t End;
    };

    Region regionOf(const Voice& v)
    {
        Region at;
        at.Start = v.Looping ? framesOf(v, v.LoopStart) : 0;
        at.End = framesOf(v, v.Looping ? v.LoopStart + v.LoopLen : v.PlayLen);
        return at;
    }

    // The buffer's two channels at its position, looping or stopping at the end of its region; false once stopped.
    bool bufferFrame(Voice& v, const Region& region, float s[2])
    {
        uint32_t f = uint32_t(v.Pos);
        uint32_t start = region.Start;
        uint32_t end = region.End;
        if (f >= end)
        {
            if (!v.Looping || end <= start)
            {
                v.Playing = false;
                v.Pos = 0;
                return false;
            }
            v.Pos = start + std::fmod(v.Pos - start, double(end - start));
            f = uint32_t(v.Pos);
        }
        if (!v.Data)
            return false;
        uint32_t base = v.Data + v.PlayStart;
        // the frame after the last is the loop start, or the last again
        uint32_t next = f;
        if (f + 1 < end)
            next = f + 1;
        else if (v.Looping)
            next = start;
        float t = float(v.Pos - f);
        int channels = std::min<int>(v.Channels, 2);
        for (int c = 0; c < channels; c++)
        {
            float now = sample(v, base, f, c);
            s[c] = now + (sample(v, base, next, c) - now) * t;
        }
        if (channels == 1)
            s[1] = s[0]; // a mono voice reads its one channel as both
        return true;
    }

    // one voice's block into the mix and the reverb send
    void mixVoice(Voice& v, float* out, float* send, uint32_t frames)
    {
        Place at = locate(v);
        Gains g = levels(v, at);
        bool ears = at.On && v.Channels == 1;
        float itd = sound::itd(at.Azimuth, audio::isSurround());
        if (!v.HasGain)
            v.Itd = itd;
        float itd_step = (itd - v.Itd) / float(frames);
        Gains dg = updateRamp(v, g, frames);
        Lanes lanes = audibleLanes(v.Gain, dg);
        Region region = regionOf(v);
        double step = double(v.Freq ? v.Freq : v.Rate) / audio::s_Rate;
        // the game may have rewritten sample memory since the last block: a block left behind is decoded again
        v.SpareBlock = -1;
        v.BlockDecodedNow = false;
        for (uint32_t i = 0; i < frames; i++)
        {
            float s[s_Rows];
            bool more = v.Stream ? streamFrame(v, s) : bufferFrame(v, region, s);
            if (!more)
                break;
            // before the ears, the bins and the reverb send, as the voice processor does
            v.Filter.run(s, v.Channels);
            s[s_Dry] = s[0];
            if (ears)
            {
                v.Itd += itd_step;
                pushEar(v, s[0]);
                s[s_LeftEar] = earAt(v, v.Itd);
                s[s_RightEar] = earAt(v, -v.Itd);
            }
            mixFrame(lanes, s, out + i * s_Outs, send[i]);
            v.Pos += step;
        }
        v.Gain = g;
        v.Itd = itd;
    }

    // the device clips once, after the fold to stereo sums the speakers
    void render(float* out, uint32_t frames)
    {
        std::memset(out, 0, frames * s_Outs * sizeof(float));
        static std::vector<float> s_Send; // the output thread alone renders
        s_Send.assign(frames, 0.0f);
        std::lock_guard<std::recursive_mutex> lock(Lock);
        for (auto& [obj, v] : Voices)
        {
            if (v.Paused || v.Sync || (!v.Stream && !v.Playing))
                continue;
            mixVoice(v, out, s_Send.data(), frames);
        }
        RoomReverb.run(s_Send.data(), out, frames);
    }

    int64_t nowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    void run(X86Context& ctx, const std::vector<Done>& done)
    {
        for (const Done& d : done) CallGuest(ctx, d.Callback, { d.Context, d.PacketContext, d.Status });
    }

    void start()
    {
        if (Started)
            return;
        Started = true;
        audio::startOutput(render);
        // for a title that never calls DirectSoundDoWork: its callbacks come from here instead
        StartHostThread("dsound", [](X86Context& ctx)
        {
            constexpr int64_t kPumpMs = 250;
            for (;;)
            {
                std::vector<Done> done;
                {
                    std::unique_lock<std::recursive_mutex> lock(Lock);
                    DoneCv.wait_for(lock, std::chrono::milliseconds(50));
                    if (nowMs() - Pumped < kPumpMs)
                        continue;
                    done.assign(PendingCompletions.begin(), PendingCompletions.end());
                    PendingCompletions.clear();
                }
                run(ctx, done);
            }
        });
    }

    // WAVEFORMATEX
    constexpr uint32_t s_WfxChannels = 2;
    constexpr uint32_t s_WfxRate = 4;
    constexpr uint32_t s_WfxBlockAlign = 12;
    constexpr uint32_t s_WfxBits = 14;

    void readFormat(Voice& v, uint32_t wfx)
    {
        if (!wfx)
            return;
        v.Filter.reset();
        v.Tag = R16(wfx);
        v.Channels = std::max<uint16_t>(R16(wfx + s_WfxChannels), 1);
        v.Rate = R32(wfx + s_WfxRate);
        v.Align = std::max<uint16_t>(R16(wfx + s_WfxBlockAlign), 1);
        v.Bits = R16(wfx + s_WfxBits);
        if (v.Tag != s_FormatPCM && v.Tag != s_FormatXboxAdpcm)
            LOG_FIRST(8, "dsound: format tag %X not supported", v.Tag);
    }

    // DSFILTERDESC: mode, PEQ Q, four coefficients. Null resends the last one (XDK 0x21F205), so nothing changes
    constexpr uint32_t s_FilterDescMode = 0;
    constexpr uint32_t s_FilterDescCoefficients = 8;

    uint32_t setFilter(Voice& v, uint32_t desc)
    {
        if (!desc)
            return 0;
        uint32_t mode = R32(desc + s_FilterDescMode) & 3;
        uint32_t coefficients[4];
        for (int i = 0; i < 4; i++) coefficients[i] = R32(desc + s_FilterDescCoefficients + i * 4);
        bool applied = v.Filter.set(mode, coefficients, v.Is3D, v.Channels);
        if (!applied)
            LOG_FIRST(8, "dsound: filter mode %u not supported", mode);
        return 0;
    }

    // DSMIXBINS: count, then a pointer to (bin, volume) pairs of 8 bytes
    constexpr uint32_t s_MixBinsPairs = 4;
    constexpr uint32_t s_MixBinPairSize = 8;
    constexpr uint32_t s_MixBinPairVolume = 4;

    // DSMIXBINS: the voice's bins and their volumes
    void setBins(Voice& v, uint32_t mixbins)
    {
        v.Nbins = 0; // none listed: front left and right
        if (!mixbins)
            return;
        uint32_t n = std::min<uint32_t>(R32(mixbins), 8);
        uint32_t pairs = R32(mixbins + s_MixBinsPairs);
        for (uint32_t i = 0; i < n; i++)
        {
            uint32_t pair = pairs + i * s_MixBinPairSize;
            v.Bin[i] = R32(pair) & 31;
            v.BinMb[v.Bin[i]] = int32_t(R32(pair + s_MixBinPairVolume));
        }
        v.Nbins = uint8_t(n);
    }

    // volumes only, the bins stay
    void setBinVolumes(Voice& v, uint32_t mixbins)
    {
        if (!mixbins)
            return;
        uint32_t n = std::min<uint32_t>(R32(mixbins), 32);
        uint32_t pairs = R32(mixbins + s_MixBinsPairs);
        for (uint32_t i = 0; i < n; i++)
        {
            uint32_t pair = pairs + i * s_MixBinPairSize;
            v.BinMb[R32(pair) & 31] = int32_t(R32(pair + s_MixBinPairVolume));
        }
    }

    // 600 mB unless 3D or a mix in or effect in buffer
    float defaultHeadroom(uint32_t flags)
    {
        return flags & 0x382010 ? 1.0f : db(-600);
    }

} // namespace sound
