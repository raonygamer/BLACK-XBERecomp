#pragma once

#include <cstdint>

// Methods of the NV2A's 3D class, Kelvin (NV097): offsets into its method space, as the
// XDK's Direct3D library writes them into the push buffer.
namespace blackout::nv2a::kelvin
{
    constexpr std::uint32_t MethodSpace = 0x2000;

    constexpr std::uint32_t NoOperation = 0x0100;
    // The primitive type, from 1 (points) to 10 (polygon), begins a primitive; 0 ends it.
    constexpr std::uint32_t SetBeginEnd = 0x17FC;
    // 32 words: one vertex program instruction each four, stored at the load slot, which
    // then advances.
    constexpr std::uint32_t SetTransformProgram = 0x0B00;
    constexpr std::uint32_t SetTransformProgramWords = 32;
    // 32 words: one constant register each four, stored at the load slot, which then
    // advances.
    constexpr std::uint32_t SetTransformConstant = 0x0B80;
    constexpr std::uint32_t SetTransformConstantWords = 32;
    // The program slot the next instruction loads into.
    constexpr std::uint32_t SetTransformProgramLoad = 0x1E9C;
    // The constant register the next constant loads into.
    constexpr std::uint32_t SetTransformConstantLoad = 0x1EA4;

    // The vertex program's instruction slots and constant registers.
    constexpr std::uint32_t ProgramSlots = 136;
    constexpr std::uint32_t ConstantRegisters = 192;
}
