#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace blackout::nv2a
{
    // Receives the methods a push buffer holds, one value at a time.
    class MethodSink
    {
    public:
        virtual void method(std::uint32_t subchannel, std::uint32_t method, std::uint32_t value) = 0;

    protected:
        ~MethodSink() = default;
    };

    struct DecodeResult
    {
        // Words decoded; a command whose data the words do not hold whole is left.
        std::size_t Consumed = 0;
        // A word that is no method header: a jump, a call, or one the NV2A would reject.
        // Decoding stops at it.
        bool Unsupported = false;
    };

    // Decodes the method headers of a push buffer the title's Direct3D library wrote, and
    // hands each method and value to sink: increasing methods step through the method
    // space, non-increasing ones repeat one method.
    DecodeResult decodeMethods(std::span<const std::uint32_t> words, MethodSink& sink);
}
