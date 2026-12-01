#pragma once

namespace blackout
{
    struct Projection
    {
        float FieldOfView;
        float ModelScale = 1;
        float ModelNearPlane = 0;
        float CullingScale = 1;
    };

    struct CameraProjection
    {
        void (*Transform)(float zoom, float aimedZoom, Projection& projection);
        void transform(float zoom, float aimedZoom, Projection& projection) const
        {
            Transform(zoom, aimedZoom, projection);
        }
    };
    inline constexpr char CameraProjectionService[] = "game.camera.projection.1";
}
