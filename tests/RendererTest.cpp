#include "Check.hpp"

#include "nv2a/GPU.hpp"
#include "render/PassObserver.hpp"
#include "render/null/NullRenderer.hpp"

#include <string>
#include <vector>

namespace blackout::tests
{
    namespace
    {
        struct Borders final : render::PassObserver
        {
            std::vector<std::string> Events;
            std::vector<render::PassInfo> Passes;

            void frameBegin(render::Renderer&, const render::FrameInfo& frame) override
            {
                Events.push_back("frame " + std::to_string(frame.Index));
            }

            void passBegin(render::Renderer&, const render::PassInfo& pass) override
            {
                Events.push_back("pass " + std::to_string(pass.Index));
                Passes.push_back(pass);
            }

            void passEnd(render::Renderer&, const render::PassInfo& pass) override
            {
                Events.push_back("end " + std::to_string(pass.Index));
            }

            void present(render::Renderer&, const render::PresentInfo&) override
            {
                Events.push_back("present");
            }

            void frameEnd(render::Renderer&, const render::FrameInfo& frame) override
            {
                Events.push_back("frame end " + std::to_string(frame.Index));
            }
        };

        nv2a::ColorSurface color(bjit::Address address)
        {
            return { { address, 2560, 640, 480 }, nv2a::ColorFormat::X8R8G8B8_Z8R8G8B8 };
        }

        const TestCase s_Passes("Clears into the same surfaces form one pass, and observers see its borders", []
        {
            render::NullRenderer renderer;
            Borders borders;
            renderer.addObserver(borders);
            nv2a::GPU gpu(renderer);
            const nv2a::ZetaSurface depth{ { 0x80200000, 2560, 640, 480 }, nv2a::ZetaFormat::Z24S8 };
            gpu.setBackBuffer(0x80100000);

            gpu.setSurfaces(color(0x80300000), depth);
            gpu.clear({ .Color = true, .Area = { 0, 0, 640, 480 } });
            gpu.clear({ .Depth = true, .Area = { 0, 0, 640, 480 } });
            gpu.setSurfaces(color(0x80100000), depth);
            gpu.clear({ .Color = true, .Area = { 0, 0, 640, 480 } });
            gpu.present(color(0x80100000));
            // Rebinding the same surfaces does not split the next frame's pass.
            gpu.setSurfaces(color(0x80100000), depth);
            gpu.clear({ .Color = true, .Area = { 0, 0, 640, 480 } });
            gpu.setSurfaces(color(0x80100000), depth);
            gpu.clear({ .Color = true, .Area = { 0, 0, 640, 480 } });
            gpu.present(color(0x80100000));

            const std::vector<std::string> expected = {
                "frame 0",
                "pass 0",
                "end 0",
                "pass 1",
                "end 1",
                "present",
                "frame end 0",
                "frame 1",
                "pass 0",
                "end 0",
                "present",
                "frame end 1",
            };
            BLACKOUT_CHECK(borders.Events == expected);
            BLACKOUT_CHECK(borders.Passes.size() == 3);
            if (borders.Passes.size() == 3)
            {
                BLACKOUT_CHECK(!borders.Passes[0].BackBuffer);
                BLACKOUT_CHECK(borders.Passes[1].BackBuffer);
                BLACKOUT_CHECK(borders.Passes[0].Depth == borders.Passes[1].Depth);
                BLACKOUT_CHECK(borders.Passes[0].Color != borders.Passes[1].Color);
                BLACKOUT_CHECK(borders.Passes[1].Color == borders.Passes[2].Color);
            }
            renderer.removeObserver(borders);
        });
    }
}
