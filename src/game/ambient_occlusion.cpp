// Screen-space AO runs before alpha. DXR runs after alpha so depth-writing
// foliage and its texture cutouts can occlude rays. The D3D12 backend delays
// reflection-enabled packets until the scene target changes, after late glass.
#include "common/options.h"
#include "d3d/occlusion.h"
#include "xdk/hle.h"

using namespace kernel;

namespace {

constexpr uint32_t kProjection = 0x297720;  // camera to screen, written only by the camera begin update 0x2B830

}  // namespace

namespace game {
bool RayEffectsRequested() {
    const auto& o = Opt();
    if (!o.AllowsRayTracing()) return false;
    return o.raytraced_ao || o.raytraced_reflections || o.raytraced_shadows ||
           o.raytraced_volumetrics || o.raytraced_gi || o.raytracing_debug;
}
void OcclusionAfterAlpha() {
    if (RayEffectsRequested() || Opt().EnhancedShaders())
        d3d::Occlusion(&G<float>(kProjection), Opt().ambient_occlusion == 2, d3d::SceneCheckpoint::RayEffects);
    else if (d3d::TemporalInputsRequested())
        d3d::Occlusion(&G<float>(kProjection), false, d3d::SceneCheckpoint::TemporalOnly);
}
}
// Screen-space-only AO retains its original position before transparent draws.
void AmbientOcclusion(X86Context&, uint8_t*) {
    if (game::RayEffectsRequested() && (game::Opt().shader_preset != 2 || game::Opt().raytraced_ao)) return;
    const auto& options = game::Opt();
    uint32_t mode = options.ambient_occlusion;
    if (mode && options.shader_preset != game::kNativePreset)
        d3d::Occlusion(&G<float>(kProjection), mode == 2);
}
