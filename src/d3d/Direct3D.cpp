#include "d3d/Direct3D.hpp"

#include "d3d/Symbols.hpp"

#include <algorithm>

namespace blackout::d3d
{
    using bjit::CallFrame;
    using bjit::CallingConvention;
    using bjit::Register;

    template <typename Function>
    void Direct3D::bind(bjit::Address address, CallingConvention convention, std::uint32_t argumentCount, Function function)
    {
        m_Recompiler.bindFunction(address, [this, function = std::move(function)](CallFrame& frame)
        {
            std::scoped_lock lock(m_Mutex);
            function(frame);
        }, convention, argumentCount);
        m_Bound.push_back(address);
    }

    Direct3D::Direct3D(bjit::Recompiler& recompiler, bkrnl::Kernel& kernel, nv2a::GPU& gpu) :
        m_Recompiler(recompiler),
        m_GPU(gpu),
        m_Device(kernel, gpu)
    {
        bind(symbols::Direct3D_CreateDevice, CallingConvention::Stdcall, 6, [this](CallFrame& frame)
        {
            frame.returns(m_Device.create(frame.argument(4), frame.argument(3), frame.argument(5)));
        });
        bind(symbols::D3DDevice_MakeSpace, CallingConvention::Cdecl, 0, [this](CallFrame& frame)
        {
            frame.returns(m_Device.makeSpace(0));
        });
        bind(symbols::D3D_MakeRequestedSpace, CallingConvention::Stdcall, 1, [this](CallFrame& frame)
        {
            const std::uint32_t needed = frame.registerValue(Register::EAX);
            frame.returns(m_Device.makeSpace(std::max(needed, frame.argument(0))));
        });
        bind(symbols::CDevice_KickOff, CallingConvention::Cdecl, 0, [this](CallFrame&)
        {
            m_Device.kickOff();
        });
        bind(symbols::D3D_BlockOnTime, CallingConvention::Stdcall, 2, [this](CallFrame&)
        {
            m_Device.kickOff();
        });
        // The wait for the display is outside the lock, so that other threads' calls go on.
        m_Recompiler.bindFunction(symbols::D3DDevice_Swap, [this](CallFrame& frame)
        {
            m_Device.waitToSwap();
            std::scoped_lock lock(m_Mutex);
            frame.returns(m_Device.swap(frame.argument(0)));
        }, CallingConvention::Stdcall, 1);
        m_Bound.push_back(symbols::D3DDevice_Swap);
    }

    Direct3D::~Direct3D()
    {
        m_Recompiler.requestStop();
        static_cast<void>(m_Recompiler.waitForStop());
        for (const bjit::Address address : m_Bound)
        {
            static_cast<void>(m_Recompiler.unbindFunction(address));
        }
    }
}
