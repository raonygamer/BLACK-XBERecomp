// I3DL2 reverb, ported from the Half-Life 2 recomp: the XDK effect is the same DSP code in both effects images
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "audio/Output.hpp"

namespace sound
{

    // The XDK's I3DL2 reverb as its DSP program runs it: a 24 kHz core, delays in samples at that rate
    struct Reverb
    {
        struct Pole
        {
            float A = 0;
            float B = 0;
            float Z = 0;

            float run(float x)
            {
                return Z = A * Z + B * x + 1e-20f;
            } // the offset keeps silence out of denormals
        };

        struct Line
        {
            std::vector<float> S;
            uint32_t W = 0;

            // a delay of the whole line reads its oldest sample
            float at(uint32_t delay) const
            {
                uint32_t size = uint32_t(S.size());
                uint32_t back = delay < size ? delay : delay % size;
                return S[W >= back ? W - back : W + size - back];
            }

            void put(float x)
            {
                S[W] = x;
                if (++W == S.size())
                    W = 0;
            }
        };

        struct Params
        {
            uint32_t Refl;
            uint32_t Tap[4];
            uint32_t In[4];
            uint32_t Chain[8];
            uint32_t Comb[4];
            uint32_t Echo;
            float Early[4];
            float Late;
            float Diff[8];
            float Rest;
            float Cross;
            Pole InLp;
            Pole ChainLp[3];
            Pole LoopLp[4];
            Pole EchoLp[2];
        };

        static constexpr int Len[14] = { 6000, 6000, 6000, 6000, 680, 612, 640, 720, 1392, 1684, 2044, 2476, 24000, 24000 };
        Line DelayLines[14];
        Params Now;
        Params Next;
        bool On = false;
        bool Pending = false;
        float Fade = 1;
        float Held[4] = {};
        uint32_t Tick = 0;

        Reverb()
        {
            for (int i = 0; i < 14; i++) DelayLines[i].S.assign(Len[i], 0.0f);
        }

        static float lin(float mb)
        {
            return std::pow(10.0f, mb / 2000.0f);
        }

        // y = a * y1 + b * x: mb millibels at 0 Hz, hf more at ref Hz
        static Pole design(int mb, int hf, float ref, float rate)
        {
            Pole p;
            if (mb <= -10000)
                return p;
            // 1.0 is past the DSP's fractions and comes out as -1
            p.B = mb ? lin(float(mb)) : -1;
            if (hf >= 0)
                return p;
            p.B = lin(float(mb));
            float g = lin(2.0f * hf);
            float c = std::cos(6.2831853f * ref / rate);
            p.A = (1 - g * c - std::sqrt(2 * g * (1 - c) - g * g * (1 - c * c))) / (1 - g);
            p.B *= 1 - p.A;
            return p;
        }

        // DSI3DL2LISTENER as 12 floats, the library's own conversion
        void set(const float* p)
        {
            static const float s_Gain[4] = { 0.57f, 0.52f, 0.54f, 0.6f };
            static const float s_Tap[4] = { 0.1052f, 0.0673f, 0.1737f, 0.2404f };
            static const float s_Comb[4] = { 0.2469f, 0.2209f, 0.2311f, 0.2608f };
            static const float s_CombBase[4] = { 0.003651f, 0.003515f, 0.003673f, 0.003946f };
            static const float s_Chain[8] = { 0.040023f, 0.288186f, 0.603764f, 0.851905f,
                                              0.021224f, 0.37542f, 0.623583f, 0.759229f };
            static const float s_Sign[8] = { 1, -1, -1, 1, 1, 1, -1, -1 };
            static const int s_Input[4] = { 0, 58, 134, 232 };
            auto al = [](int n)
            {
                return (n + 1) & ~3;
            };
            // taps are read in blocks of 4 samples, 16 back at least
            auto tap = [](int n)
            {
                return uint32_t(std::max((n + 3) & ~3, 16));
            };
            float decay = std::max(p[3], 0.1f);
            float ratio = std::max(p[4], 0.1f);
            float d = std::clamp(p[9] * 0.01f, 0.0f, 1.0f);
            float sc = std::clamp((2 - p[10] * 0.01f) * (decay - 1) * 5, 1.0f, 60.0f);
            float f = sc >= 2.5f ? 1.0f : (sc - 0.8f) * 0.5882353f;
            // a loop of n samples loses 60 dB in the decay time, high frequencies sooner by the ratio
            auto loop = [&](int n)
            {
                float x = n / 24000.0f / decay * -6000.0f;
                int lf = int(x);
                int hf = int(ratio < 1 ? x / ratio : x);
                return design(lf, hf - lf, p[11], 24000);
            };
            Params q;
            q.InLp = design(0, int(p[1]), p[11], 48000);
            int refl = al(int(p[6] * 24000));
            int rev = int(p[8] * 24000);
            int echo = int(f * 24000);
            int prev = 0;
            q.Refl = tap(refl);
            q.Late = lin(p[7] + p[0]);
            for (int k = 0; k < 4; k++)
            {
                q.Early[k] = lin(p[5] + p[0]) * s_Gain[k];
                q.Tap[k] = tap(refl + al(int(rev * s_Tap[k])));
                q.In[k] = tap(refl + al(rev) + s_Input[k]);
                q.Comb[k] = tap(std::min(al(int((p[8] * s_Comb[k] + s_CombBase[k]) * 24000)), Len[4 + k] - 1));
                q.LoopLp[k] = loop(Len[8 + k]);
                // echo times count from the input, a stage of the chain holds 250 ms
                int a = al(int(f * s_Chain[k] * 24000));
                int b = al(int(f * s_Chain[4 + k] * 24000));
                int m = std::max(a, b) - prev;
                float r = m > 5999 ? 5999.0f / m : 0;
                q.Chain[k * 2] = tap(r ? al(int((a - prev) * r)) : a - prev);
                q.Chain[k * 2 + 1] = tap(r ? al(int((b - prev) * r)) : b - prev);
                prev = b;
            }
            q.Echo = tap(std::min(al(echo), 23999));
            for (int k = 0; k < 3; k++) q.ChainLp[k] = loop(echo >> 2);
            q.EchoLp[0] = q.EchoLp[1] = loop(echo);
            for (int k = 0; k < 8; k++) q.Diff[k] = d * s_Sign[k];
            q.Rest = d > 0 ? 1 - d : -1;
            q.Cross = 0.2f * d;
            // a change fades out, swaps, fades in
            (On ? Next : Now) = q;
            Pending = On;
            On = true;
        }

        // one 24 kHz sample in, front left, front right, back left, back right out
        void frame(float x, float o[4])
        {
            static const float s_Feed[4] = { -0.4f, 0.4f, -0.4f, -0.4f };
            Params& q = Now;
            Line* l = DelayLines;
            float t = l[0].at(q.Refl);
            float e[4];
            float in[4];
            float c[8];
            float u[4];
            float sum = 0;
            for (int k = 0; k < 4; k++)
            {
                e[k] = t + l[0].at(q.Tap[k]) + s_Feed[k] * l[4 + k].at(q.Comb[k]);
                in[k] = l[0].at(q.In[k]);
                c[k * 2] = l[k].at(q.Chain[k * 2]);
                c[k * 2 + 1] = l[k].at(q.Chain[k * 2 + 1]);
            }
            // the echoes, front and back
            float sa = c[1] + c[2] + c[4] + c[7];
            float sb = c[0] + c[3] + c[5] + c[6];
            float ea = q.Rest * sa + l[12].at(q.Echo);
            float eb = q.Rest * sb + l[13].at(q.Echo);
            // even diffusers read inputs 0 and 1, odd ones 2 and 3
            for (int j = 0; j < 4; j++)
            {
                const float* pair = j & 1 ? in + 2 : in;
                u[j] = l[8 + j].at(0) + q.Diff[j * 2] * pair[0] + q.Diff[j * 2 + 1] * pair[1];
                sum += u[j];
            }
            for (int j = 0; j < 4; j++)
            {
                o[j] = q.Early[j] * e[j] + q.Late * u[j] + q.Late * 0.5f * (j < 2 ? ea : eb);
                l[4 + j].put(e[j]);
                l[8 + j].put(q.LoopLp[j].run(u[j] - 0.5f * sum + q.Cross * (sa + sb)));
            }
            l[0].put(x);
            for (int k = 0; k < 3; k++) l[k + 1].put(q.ChainLp[k].run(c[k * 2 + 1]));
            l[12].put(q.EchoLp[0].run(ea));
            l[13].put(q.EchoLp[1].run(eb));
        }

        // a pending change fades the output out and swaps, then fades back in
        void updateFade()
        {
            if (!Pending)
            {
                Fade = std::min(Fade + 1 / 128.0f, 1.0f);
                return;
            }
            Fade -= 1 / 128.0f;
            if (Fade > 0)
                return;
            Now = Next;
            Pending = false;
            Fade = 0;
        }

        // adds the reverb of the 48 kHz send to the front and back pairs
        void run(const float* send, float* out, uint32_t frames)
        {
            static const audio::Speaker s_Out[4] = { audio::FrontLeft, audio::FrontRight, audio::BackLeft, audio::BackRight };
            for (uint32_t i = 0; On && i < frames; i++)
            {
                float x = Now.InLp.run(send[i] * 0.5f);
                float o[4];
                // the core runs at 24 kHz, every other 48 kHz frame
                if (!(Tick++ & 1))
                {
                    updateFade();
                    frame(x, o);
                    for (int k = 0; k < 4; k++) Held[k] = o[k] * Fade;
                }
                for (int k = 0; k < 4; k++) out[i * audio::s_Channels + s_Out[k]] += Held[k];
            }
        }
    };

    inline Reverb RoomReverb;

} // namespace sound
