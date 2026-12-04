#pragma once

#include "d3d/Device.hpp"
#include "nv2a/GPU.hpp"

#include <bjit/HostCall.hpp>
#include <bjit/Recompiler.hpp>
#include <bkrnl/Kernel.hpp>

#include <mutex>
#include <vector>

namespace blackout::d3d
{
    // The replacement of the title's Direct3D library. Binds the library functions that
    // reach the GPU's hardware, or that decide what is rendered where, to host functions
    // over the NV2A layer; the rest of the library stays the title's own code, and the
    // methods it writes reach the NV2A layer through the push buffer.
    //
    // The title's threads call it; it serializes them, as one device serves them all.
    class Direct3D
    {
    public:
        Direct3D(bjit::Recompiler& recompiler, bkrnl::Kernel& kernel, nv2a::GPU& gpu);
        // Stops the title first, so that no title thread is inside a replacement.
        ~Direct3D();
        Direct3D(const Direct3D&) = delete;
        Direct3D& operator=(const Direct3D&) = delete;

    private:
        template <typename Function>
        void bind(bjit::Address address, bjit::CallingConvention convention, std::uint32_t argumentCount, Function function);

        bjit::Recompiler& m_Recompiler;
        nv2a::GPU& m_GPU;
        Device m_Device;
        // Recursive, for replacements that call title code which calls another.
        std::recursive_mutex m_Mutex;
        std::vector<bjit::Address> m_Bound;
    };
}
