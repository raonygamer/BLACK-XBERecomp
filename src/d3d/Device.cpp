#include "d3d/Device.hpp"

#include "Log.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace blackout::d3d
{
    namespace
    {
        constexpr std::uint32_t s_OK = 0;
        constexpr std::uint32_t s_InvalidCall = 0x8876086C;
        constexpr std::uint32_t s_OutOfMemory = 0x8007000E;

        // Contiguous memory is mapped at 0x80000000 plus its physical address.
        constexpr bjit::Address s_PhysicalWindow = 0x80000000;
        // Rows of render targets start at multiples of 64 bytes.
        constexpr std::uint32_t s_PitchAlignment = 64;
        // Linear 2D, one level, in DMA context A; the format goes in bits 8 to 15.
        constexpr std::uint32_t s_SurfaceFormatBits = 0x00010021;
        // The GPU's time, and what the library keeps beside it.
        constexpr std::uint32_t s_GPUTimeBlock = 0x60;
        constexpr std::uint32_t s_PureDevice = 0x10; // D3DCREATE_PUREDEVICE

        // D3DPRESENT_INTERVAL_ONE, TWO, THREE and FOUR are the bits 1, 2, 4 and 8, which
        // D3DPRESENT_INTERVAL_IMMEDIATE, 0x80000000, may join: then a frame late for its
        // vertical blank is shown at once, as a frame already past its blank is here. Default,
        // 0, is one blank. Returns the vertical blanks between frames shown, 0 for none.
        std::uint32_t verticalBlanksOf(std::uint32_t interval)
        {
            constexpr std::uint32_t immediate = 0x80000000;
            switch (interval & ~immediate)
            {
            case 0:
                return interval & immediate ? 0 : 1;
            case 2:
                return 2;
            case 4:
                return 3;
            case 8:
                return 4;
            default:
                return 1;
            }
        }

        // D3DSWAP_DEFAULT is D3DSWAP_COPY | D3DSWAP_FINISH (0x2773CA); D3DSWAP_FINISH ends the
        // frame and shows it (0x277415 to 0x27744B).
        constexpr std::uint32_t s_SwapDefault = 0x5;
        constexpr std::uint32_t s_SwapFinish = 0x4;

        struct SurfaceShape
        {
            std::uint32_t Width;
            std::uint32_t Height;
            std::uint32_t Pitch;
        };

        SurfaceShape shapeOf(const layout::Surface& surface)
        {
            return {
                (surface.Size & 0xFFF) + 1,
                (surface.Size >> 12 & 0xFFF) + 1,
                ((surface.Size >> 24) + 1) * s_PitchAlignment,
            };
        }
    }

    Device::Device(bkrnl::Kernel& kernel, nv2a::GPU& gpu) :
        m_Kernel(kernel),
        m_GPU(gpu),
        m_Push(kernel, gpu),
        m_VerticalBlank(kernel)
    {
    }

    Device::~Device()
    {
        for (const bjit::Address surface : m_Surfaces)
        {
            destroySurface(surface);
        }
        if (m_GPUTime)
        {
            m_Kernel.freePool(m_GPUTime);
        }
    }

    std::uint32_t Device::create(bjit::Address presentParameters, std::uint32_t behaviorFlags, bjit::Address returnedDevice)
    {
        if (returnedDevice)
        {
            bjit::store<std::uint32_t>(returnedDevice, 0);
        }
        if (m_Created || !presentParameters)
        {
            return s_InvalidCall;
        }
        const auto parameters = bjit::load<layout::PresentParameters>(presentParameters);
        const auto backFormat = static_cast<Format>(parameters.BackBufferFormat);
        const auto depthFormat = static_cast<Format>(parameters.AutoDepthStencilFormat);
        const std::uint32_t width = parameters.BackBufferWidth ? parameters.BackBufferWidth : 640;
        const std::uint32_t height = parameters.BackBufferHeight ? parameters.BackBufferHeight : 480;
        logLine("d3d: device {}x{}, format {:#x}, {} back buffers, multisample {:#x}, depth {:#x}, flags {:#x}, interval {:#x}", width, height, parameters.BackBufferFormat, parameters.BackBufferCount, parameters.MultiSampleType, parameters.EnableAutoDepthStencil ? parameters.AutoDepthStencilFormat : 0, parameters.Flags, parameters.FullScreenPresentationInterval);
        if (colorSurfaceFormat(backFormat) == nv2a::ColorFormat::None || (parameters.EnableAutoDepthStencil && zetaSurfaceFormat(depthFormat) == nv2a::ZetaFormat::None))
        {
            return s_InvalidCall;
        }

        std::memset(&state(), 0, sizeof(layout::Device));
        layout::Device& device = state();
        bjit::store<bjit::Address>(layout::Device::InstancePointer, layout::Device::Instance);
        device.Flags = behaviorFlags & s_PureDevice;
        device.VertexShader = layout::Device::FVFShader;

        std::uint32_t pushBufferSize = bjit::load<std::uint32_t>(layout::Settings::PushBufferSize);
        if (!pushBufferSize)
        {
            pushBufferSize = layout::Settings::DefaultPushBufferSize;
            bjit::store(layout::Settings::PushBufferSize, pushBufferSize);
        }
        m_GPUTime = m_Kernel.allocatePool(s_GPUTimeBlock);
        if (!m_GPUTime || !m_Push.allocate(pushBufferSize))
        {
            return s_OutOfMemory;
        }
        std::memset(bjit::toPointer<void>(m_GPUTime), 0, s_GPUTimeBlock);
        device.GPUTime = m_GPUTime;
        device.Push = m_Push.base();
        device.PushThreshold = m_Push.threshold();
        device.PushBase = m_Push.base();
        device.PushLimit = m_Push.limit();

        // A front buffer and the back buffers; the first back buffer is drawn into first.
        const bjit::Address front = createSurface(width, height, backFormat);
        const bjit::Address back = createSurface(width, height, backFormat);
        const bjit::Address depth = parameters.EnableAutoDepthStencil ? createSurface(width, height, depthFormat) : 0;
        if (!front || !back || (parameters.EnableAutoDepthStencil && !depth))
        {
            return s_OutOfMemory;
        }
        device.FrontBuffer = front;
        device.BackBuffer = back;
        device.RenderTarget = back;
        device.AutoDepth = depth;
        device.DepthStencil = depth;
        // The render target's shape, as D3DDevice_SetRenderTarget keeps it. The NV2A layer
        // renders each pixel once, so there is no multisampling to scale for.
        device.TargetWidth = width;
        device.TargetHeight = height;
        device.SampleScaleX = 1.0f;
        device.SampleScaleY = 1.0f;
        if (depth)
        {
            const nv2a::ZetaSurface zeta = zetaSurface(depth);
            device.DepthScale = zeta.Format == nv2a::ZetaFormat::Z16 ? 65535.0f : 16777215.0f;
            device.DepthPitch = zeta.Memory.Pitch;
        }
        // The render target and the depth buffer each hold a device reference, which
        // D3DDevice_SetRenderTarget gives back when it sets others (0x26A4B6).
        for (const bjit::Address bound : { back, depth })
        {
            if (bound)
            {
                bjit::store(bound, bjit::load<std::uint32_t>(bound) + layout::Surface::DeviceReference);
            }
        }

        m_GPU.setBackBuffer(colorSurface(back).Memory.Address);
        m_GPU.setSurfaces(colorSurface(back), zetaSurface(depth));
        initializeEvents();
        // D3DPRESENT_INTERVAL_DEFAULT is one vertical blank.
        // The swaps read it from the render state, which the title may change.
        bjit::store(layout::RenderState::PresentationInterval, parameters.FullScreenPresentationInterval);
        m_Created = true;
        m_VerticalBlank.startClock(VerticalBlank::ConsolePeriod);
        if (returnedDevice)
        {
            bjit::store<bjit::Address>(returnedDevice, layout::Device::Instance);
        }
        return s_OK;
    }

    bjit::Address Device::makeSpace(std::uint32_t bytes)
    {
        layout::Device& device = state();
        device.Push = m_Push.makeSpace(device.Push, bytes);
        device.PushThreshold = m_Push.threshold();
        device.PushBase = m_Push.base();
        device.PushLimit = m_Push.limit();
        completeWork();
        return device.Push;
    }

    void Device::kickOff()
    {
        m_Push.execute(state().Push);
        completeWork();
    }

    void Device::waitToSwap()
    {
        const std::uint32_t blanks = m_Created ? verticalBlanksOf(bjit::load<std::uint32_t>(layout::RenderState::PresentationInterval)) : 0;
        if (blanks)
        {
            m_VerticalBlank.waitPast(m_ShownAt + blanks - 1);
        }
    }

    std::uint32_t Device::swap(std::uint32_t flags)
    {
        layout::Device& device = state();
        if (!flags)
        {
            flags = s_SwapDefault;
        }
        kickOff();
        if (flags & s_SwapFinish)
        {
            // One back buffer, drawn into again once shown: the renderer has copied it by then.
            m_GPU.present(colorSurface(device.BackBuffer));
            device.SwapCount++;
            device.FlipCount = device.SwapCount;
            m_ShownAt = m_VerticalBlank.count();
            // The state the frame's end pushed must be pushed again (0x277456).
            bjit::store(layout::Device::DirtyFlags, bjit::load<std::uint32_t>(layout::Device::DirtyFlags) | layout::Device::DirtyAfterSwap);
        }
        return device.SwapCount;
    }

    void Device::completeWork() noexcept
    {
        if (m_GPUTime)
        {
            bjit::store<std::uint32_t>(m_GPUTime, state().Time);
        }
    }

    bjit::Address Device::createSurface(std::uint32_t width, std::uint32_t height, Format format)
    {
        const std::uint32_t pitch = (width * bytesPerPixel(format) + s_PitchAlignment - 1) / s_PitchAlignment * s_PitchAlignment;
        const bjit::Address data = m_Kernel.allocateContiguous(pitch * height);
        const bjit::Address header = m_Kernel.allocatePool(sizeof(layout::Surface));
        if (!data || !header)
        {
            if (data)
            {
                m_Kernel.freeContiguous(data);
            }
            if (header)
            {
                m_Kernel.freePool(header);
            }
            return 0;
        }
        const layout::Surface surface{
            .Common = layout::Surface::CreatedByLibrary | layout::Surface::TypeSurface | 1,
            .Data = data - s_PhysicalWindow,
            .Lock = 0,
            .Format = s_SurfaceFormatBits | static_cast<std::uint32_t>(linearFormat(format)) << 8,
            .Size = (width - 1) | (height - 1) << 12 | (pitch / s_PitchAlignment - 1) << 24,
            .Parent = 0,
        };
        bjit::store(header, surface);
        m_Surfaces.push_back(header);
        return header;
    }

    void Device::destroySurface(bjit::Address header)
    {
        const auto surface = bjit::load<layout::Surface>(header);
        m_Kernel.freeContiguous(surface.Data + s_PhysicalWindow);
        m_Kernel.freePool(header);
    }

    void Device::initializeEvents()
    {
        for (const std::size_t offset : { offsetof(layout::Device, VerticalBlankEvent), offsetof(layout::Device, MiniportEvent) })
        {
            const bjit::Address event = layout::Device::Instance + static_cast<bjit::Address>(offset);
            // An empty wait list points at itself.
            const bjit::Address list = event + offsetof(layout::KernelEvent, WaitListFlink);
            bjit::store(event, layout::KernelEvent{
                                   .Type = layout::KernelEvent::NotificationEvent,
                                   .Absolute = 0,
                                   .Size = sizeof(layout::KernelEvent) / 4,
                                   .Inserted = 0,
                                   .SignalState = 1,
                                   .WaitListFlink = list,
                                   .WaitListBlink = list,
                               });
        }
    }

    nv2a::ColorSurface Device::colorSurface(bjit::Address header) const
    {
        if (!header)
        {
            return {};
        }
        const auto surface = bjit::load<layout::Surface>(header);
        const SurfaceShape shape = shapeOf(surface);
        return {
            .Memory = { surface.Data + s_PhysicalWindow, shape.Pitch, shape.Width, shape.Height },
            .Format = colorSurfaceFormat(static_cast<Format>(surface.Format >> 8 & 0xFF)),
        };
    }

    nv2a::ZetaSurface Device::zetaSurface(bjit::Address header) const
    {
        if (!header)
        {
            return {};
        }
        const auto surface = bjit::load<layout::Surface>(header);
        const SurfaceShape shape = shapeOf(surface);
        return {
            .Memory = { surface.Data + s_PhysicalWindow, shape.Pitch, shape.Width, shape.Height },
            .Format = zetaSurfaceFormat(static_cast<Format>(surface.Format >> 8 & 0xFF)),
        };
    }
}
