#include "apu/Reverb.hpp"

#include "apu/Voice.hpp"

#include <algorithm>
#include <cmath>

namespace blackout::apu
{
    namespace
    {
        constexpr float s_CoreRate = 24000;
        constexpr float s_FadeStep = 1 / 128.0f;

        float linear(float hundredths)
        {
            return std::pow(10.0f, hundredths / 2000.0f);
        }
    }

    // The offset keeps silence out of denormals.
    float Reverb::Pole::run(float x) noexcept
    {
        return Z = A * Z + B * x + 1e-20f;
    }

    // A delay of the whole line reads its oldest sample.
    float Reverb::Line::at(std::uint32_t delay) const noexcept
    {
        const auto size = static_cast<std::uint32_t>(Samples.size());
        const std::uint32_t back = delay < size ? delay : delay % size;
        return Samples[Write >= back ? Write - back : Write + size - back];
    }

    void Reverb::Line::put(float x) noexcept
    {
        Samples[Write] = x;
        if (++Write == Samples.size())
        {
            Write = 0;
        }
    }

    Reverb::Reverb()
    {
        for (std::uint32_t i = 0; i < s_LineCount; i++)
        {
            m_Lines[i].Samples.assign(s_LineLengths[i], 0.0f);
        }
    }

    // y = A y1 + B x: hundredths of a decibel at 0 Hz, highFrequency more at reference Hz.
    Reverb::Pole Reverb::design(int hundredths, int highFrequency, float reference, float rate)
    {
        Pole pole;
        if (hundredths <= -10000)
        {
            return pole;
        }
        // 1.0 is past the DSP's fractions and comes out as -1.
        pole.B = hundredths ? linear(float(hundredths)) : -1;
        if (highFrequency >= 0)
        {
            return pole;
        }
        pole.B = linear(float(hundredths));
        const float g = linear(2.0f * float(highFrequency));
        const float c = std::cos(6.2831853f * reference / rate);
        pole.A = (1 - g * c - std::sqrt(2 * g * (1 - c) - g * g * (1 - c * c))) / (1 - g);
        pole.B *= 1 - pole.A;
        return pole;
    }

    // The library's own conversion of the listener's values.
    void Reverb::set(const Listener& listener)
    {
        static constexpr float s_Gain[4] = { 0.57f, 0.52f, 0.54f, 0.6f };
        static constexpr float s_Tap[4] = { 0.1052f, 0.0673f, 0.1737f, 0.2404f };
        static constexpr float s_Comb[4] = { 0.2469f, 0.2209f, 0.2311f, 0.2608f };
        static constexpr float s_CombBase[4] = { 0.003651f, 0.003515f, 0.003673f, 0.003946f };
        static constexpr float s_Chain[8] = { 0.040023f, 0.288186f, 0.603764f, 0.851905f, 0.021224f, 0.37542f, 0.623583f, 0.759229f };
        static constexpr float s_Sign[8] = { 1, -1, -1, 1, 1, 1, -1, -1 };
        static constexpr int s_Input[4] = { 0, 58, 134, 232 };
        const float* const p = listener.Values;
        const auto align = [](int n)
        {
            return (n + 1) & ~3;
        };
        // Taps are read in blocks of 4 samples, 16 back at least.
        const auto tap = [](int n)
        {
            return static_cast<std::uint32_t>(std::max((n + 3) & ~3, 16));
        };
        const float decay = std::max(p[3], 0.1f);
        const float ratio = std::max(p[4], 0.1f);
        const float diffusion = std::clamp(p[9] * 0.01f, 0.0f, 1.0f);
        const float scale = std::clamp((2 - p[10] * 0.01f) * (decay - 1) * 5, 1.0f, 60.0f);
        const float factor = scale >= 2.5f ? 1.0f : (scale - 0.8f) * 0.5882353f;
        // A loop of n samples loses 60 dB in the decay time, high frequencies sooner by the
        // ratio.
        const auto loop = [&](int n)
        {
            const float x = float(n) / s_CoreRate / decay * -6000.0f;
            const int low = int(x);
            const int high = int(ratio < 1 ? x / ratio : x);
            return design(low, high - low, p[11], s_CoreRate);
        };
        Parameters q{};
        q.InputLowPass = design(0, int(p[1]), p[11], 48000);
        const int reflections = align(int(p[6] * s_CoreRate));
        const int reverb = int(p[8] * s_CoreRate);
        const int echo = int(factor * s_CoreRate);
        int previous = 0;
        q.Reflections = tap(reflections);
        q.Late = linear(p[7] + p[0]);
        for (int k = 0; k < 4; k++)
        {
            q.Early[k] = linear(p[5] + p[0]) * s_Gain[k];
            q.Taps[k] = tap(reflections + align(int(float(reverb) * s_Tap[k])));
            q.Inputs[k] = tap(reflections + align(reverb) + s_Input[k]);
            q.Combs[k] = tap(std::min(align(int((p[8] * s_Comb[k] + s_CombBase[k]) * s_CoreRate)), s_LineLengths[4 + k] - 1));
            q.LoopLowPass[k] = loop(s_LineLengths[8 + k]);
            // Echo times count from the input; a stage of the chain holds 250 ms.
            const int a = align(int(factor * s_Chain[k] * s_CoreRate));
            const int b = align(int(factor * s_Chain[4 + k] * s_CoreRate));
            const int most = std::max(a, b) - previous;
            const float shrink = most > 5999 ? 5999.0f / float(most) : 0;
            q.Chain[k * 2] = tap(shrink != 0 ? align(int(float(a - previous) * shrink)) : a - previous);
            q.Chain[k * 2 + 1] = tap(shrink != 0 ? align(int(float(b - previous) * shrink)) : b - previous);
            previous = b;
        }
        q.Echo = tap(std::min(align(echo), 23999));
        for (Pole& pole : q.ChainLowPass)
        {
            pole = loop(echo >> 2);
        }
        q.EchoLowPass[0] = q.EchoLowPass[1] = loop(echo);
        for (int k = 0; k < 8; k++)
        {
            q.Diffusion[k] = diffusion * s_Sign[k];
        }
        q.Rest = diffusion > 0 ? 1 - diffusion : -1;
        q.Cross = 0.2f * diffusion;
        (m_On ? m_Next : m_Now) = q;
        m_Pending = m_On;
        m_On = true;
    }

    // One 24 kHz sample in; front left, front right, back left and back right out.
    void Reverb::frame(float x, float out[4]) noexcept
    {
        static constexpr float s_Feed[4] = { -0.4f, 0.4f, -0.4f, -0.4f };
        Parameters& q = m_Now;
        Line* const l = m_Lines;
        const float t = l[0].at(q.Reflections);
        float early[4];
        float input[4];
        float chain[8];
        float diffused[4];
        float sum = 0;
        for (int k = 0; k < 4; k++)
        {
            early[k] = t + l[0].at(q.Taps[k]) + s_Feed[k] * l[4 + k].at(q.Combs[k]);
            input[k] = l[0].at(q.Inputs[k]);
            chain[k * 2] = l[k].at(q.Chain[k * 2]);
            chain[k * 2 + 1] = l[k].at(q.Chain[k * 2 + 1]);
        }
        // The echoes, front and back.
        const float front = chain[1] + chain[2] + chain[4] + chain[7];
        const float back = chain[0] + chain[3] + chain[5] + chain[6];
        const float echoFront = q.Rest * front + l[12].at(q.Echo);
        const float echoBack = q.Rest * back + l[13].at(q.Echo);
        // Even diffusers read inputs 0 and 1, odd ones 2 and 3.
        for (int j = 0; j < 4; j++)
        {
            const float* const pair = j & 1 ? input + 2 : input;
            diffused[j] = l[8 + j].at(0) + q.Diffusion[j * 2] * pair[0] + q.Diffusion[j * 2 + 1] * pair[1];
            sum += diffused[j];
        }
        for (int j = 0; j < 4; j++)
        {
            out[j] = q.Early[j] * early[j] + q.Late * diffused[j] + q.Late * 0.5f * (j < 2 ? echoFront : echoBack);
            l[4 + j].put(early[j]);
            l[8 + j].put(q.LoopLowPass[j].run(diffused[j] - 0.5f * sum + q.Cross * (front + back)));
        }
        l[0].put(x);
        for (int k = 0; k < 3; k++)
        {
            l[k + 1].put(q.ChainLowPass[k].run(chain[k * 2 + 1]));
        }
        l[12].put(q.EchoLowPass[0].run(echoFront));
        l[13].put(q.EchoLowPass[1].run(echoBack));
    }

    void Reverb::updateFade() noexcept
    {
        if (!m_Pending)
        {
            m_Fade = std::min(m_Fade + s_FadeStep, 1.0f);
            return;
        }
        m_Fade -= s_FadeStep;
        if (m_Fade > 0)
        {
            return;
        }
        m_Now = m_Next;
        m_Pending = false;
        m_Fade = 0;
    }

    void Reverb::run(std::span<const float> send, std::span<float> out)
    {
        static constexpr Speaker s_Outputs[4] = { FrontLeft, FrontRight, BackLeft, BackRight };
        if (!m_On)
        {
            return;
        }
        for (std::size_t i = 0; i < send.size(); i++)
        {
            const float x = m_Now.InputLowPass.run(send[i] * 0.5f);
            // The core runs at 24 kHz, every other 48 kHz frame.
            if ((m_Tick++ & 1) == 0)
            {
                float o[4];
                updateFade();
                frame(x, o);
                for (int k = 0; k < 4; k++)
                {
                    m_Held[k] = o[k] * m_Fade;
                }
            }
            for (int k = 0; k < 4; k++)
            {
                out[i * SpeakerCount + s_Outputs[k]] += m_Held[k];
            }
        }
    }
}
