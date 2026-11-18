#include "d3d/temporal_camera.h"
#include <cstdio>
#include <limits>

int main() {
    d3d::TemporalCamera previous;
    previous.view={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    previous.projection={1,1,0,0,-10.f/9,10.f/9};
    previous.width=previous.height=64;previous.frame=1;previous.mission=1;
    auto current=previous;current.frame=2;
    d3d::TemporalMatrix transform;
    std::array<float,2> motion;
    auto close=[](float a,float b){return std::abs(a-b)<1e-5f;};
    float depth=previous.projection[5]+previous.projection[4]/5;
    if(!d3d::CameraReprojection(current,previous,transform) ||
       !d3d::CameraMotion(transform,.5f,.5f,depth,0,0,motion) || !close(motion[0],0) || !close(motion[1],0)) return 1;
    // Projection jitter alone must not become object/camera motion.
    if(!d3d::CameraMotion(transform,.5f+.25f/64,.5f-.375f/64,depth,.25f/64,-.375f/64,motion) ||
       !close(motion[0],0) || !close(motion[1],0)) return 2;
    // Camera moves right by one unit. The same world point moves left by 6.4 pixels.
    current.view[12]=-1;
    if(!d3d::CameraReprojection(current,previous,transform) ||
       !d3d::CameraMotion(transform,.4f,.5f,depth,0,0,motion) || !close(motion[0],.1f) || !close(motion[1],0)) return 3;
    if(!d3d::SkyReprojection(current,previous,transform) ||
       !d3d::CameraMotion(transform,.5f,.5f,1,0,0,motion) || !close(motion[0],0) || !close(motion[1],0)) return 11;
    current.view[12]=0;current.view[13]=-1;
    if(!d3d::CameraReprojection(current,previous,transform) ||
       !d3d::CameraMotion(transform,.5f,.6f,depth,0,0,motion) || !close(motion[0],0) || !close(motion[1],-.1f)) return 4;
    // A 45-degree yaw centers world point (5,0,5), formerly at the right edge.
    current=previous;current.frame=2;
    float c=std::sqrt(.5f);
    current.view={c,0,c,0, 0,1,0,0, -c,0,c,0, 0,0,0,1};
    float rotated_depth=previous.projection[5]+previous.projection[4]/std::sqrt(50.f);
    if(!d3d::CameraReprojection(current,previous,transform) ||
       !d3d::CameraMotion(transform,.5f,.5f,rotated_depth,0,0,motion) || !close(motion[0],.5f) || !close(motion[1],0)) return 10;
    current=previous;current.frame=2;current.mission=3;
    if(d3d::CameraReprojection(current,previous,transform)) return 5;
    current.mission=1;current.width=128;
    if(d3d::CameraReprojection(current,previous,transform)) return 6;
    current.width=64;current.frame=4;
    if(d3d::CameraReprojection(current,previous,transform)) return 7;
    current.frame=2;current.view.fill(0);
    if(d3d::CameraReprojection(current,previous,transform)) return 8;
    current=previous;current.frame=2;current.projection[0]=std::numeric_limits<float>::quiet_NaN();
    if(d3d::CameraReprojection(current,previous,transform)) return 9;
    std::puts("PASS: static camera motion, jitter removal, translation axes, history resets and invalid cameras");
}
