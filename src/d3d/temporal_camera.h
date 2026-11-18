#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace d3d {
using TemporalMatrix = std::array<float, 16>;
struct TemporalCamera {
    TemporalMatrix view{}; // row-vector world-to-view, matching the guest camera
    std::array<float, 6> projection{}; // inverse XY scale, center XY, depth numerator/offset
    uint32_t width = 0, height = 0;
    uint64_t frame = 0;
    int mission = -1;
};
template<class T>
inline std::array<T,16> Multiply(const std::array<T,16>& a, const std::array<T,16>& b) {
    std::array<T,16> out{};
    for (unsigned row=0; row<4; ++row) for (unsigned col=0; col<4; ++col)
        for (unsigned k=0; k<4; ++k) out[row*4+col] += a[row*4+k]*b[k*4+col];
    return out;
}
template<class T>
inline bool Invert(const std::array<T,16>& matrix, std::array<T,16>& inverse) {
    double rows[4][8]{};
    for (unsigned r=0;r<4;++r) for(unsigned c=0;c<4;++c) {
        if (!std::isfinite(matrix[r*4+c])) return false;
        rows[r][c]=matrix[r*4+c]; rows[r][c+4]=r==c;
    }
    for(unsigned col=0;col<4;++col) {
        unsigned pivot=col;
        for(unsigned r=col+1;r<4;++r) if(std::abs(rows[r][col])>std::abs(rows[pivot][col])) pivot=r;
        if(std::abs(rows[pivot][col])<1e-12) return false;
        for(unsigned c=0;c<8;++c) std::swap(rows[col][c],rows[pivot][c]);
        double divisor=rows[col][col];
        for(unsigned c=0;c<8;++c) rows[col][c]/=divisor;
        for(unsigned r=0;r<4;++r) if(r!=col) {
            double factor=rows[r][col];
            for(unsigned c=0;c<8;++c) rows[r][c]-=factor*rows[col][c];
        }
    }
    for(unsigned r=0;r<4;++r) for(unsigned c=0;c<4;++c) {
        inverse[r*4+c]=T(rows[r][c+4]);
        if(!std::isfinite(inverse[r*4+c])) return false;
    }
    return true;
}
template<class T>
inline bool TemporalViewProjection(const TemporalCamera& camera, std::array<T,16>& vp) {
    const auto& p=camera.projection;
    if(!camera.width || !camera.height || !std::all_of(p.begin(),p.end(),[](float v){return std::isfinite(v);}) ||
       std::abs(p[0])<1e-8f || std::abs(p[1])<1e-8f || std::abs(p[4])<1e-8f) return false;
    std::array<T,16> projection{T(1)/p[0],0,0,0, 0,T(1)/p[1],0,0, p[2],p[3],p[5],1, 0,0,p[4],0};
    std::array<T,16> view;
    std::copy(camera.view.begin(),camera.view.end(),view.begin());
    vp=Multiply(view,projection);
    return std::all_of(vp.begin(),vp.end(),[](T v){return std::isfinite(v);});
}
inline bool CameraReprojection(const TemporalCamera& current, const TemporalCamera& previous, TemporalMatrix& transform) {
    if(current.mission<0 || current.mission!=previous.mission || current.frame==0 || previous.frame!=current.frame-1 ||
       current.width!=previous.width || current.height!=previous.height) return false;
    // Combining projection with large world translations in float loses the
    // small depth terms. Keep every intermediate in double, including the
    // inverse result and final product, and round only the uploaded matrix.
    std::array<double,16> current_vp,previous_vp,inverse,previous_inverse;
    if(!TemporalViewProjection(current,current_vp) || !TemporalViewProjection(previous,previous_vp) || !Invert(current_vp,inverse) || !Invert(previous_vp,previous_inverse))
        return false;
    auto precise=Multiply(inverse,previous_vp);
    std::copy(precise.begin(),precise.end(),transform.begin());
    return std::all_of(transform.begin(),transform.end(),[](float v){return std::isfinite(v);});
}
// Infinite sky has camera rotation but no translational parallax.
inline bool SkyReprojection(TemporalCamera current, TemporalCamera previous, TemporalMatrix& transform) {
    for(unsigned i=12;i<15;++i) current.view[i]=previous.view[i]=0;
    return CameraReprojection(current,previous,transform);
}
// Reference for GPU camera-only motion. UVs and returned displacement use a
// top-left origin; depth is normalized to [0,1]. Both camera matrices exclude
// jitter. Remove the current raster jitter before reprojection; FSR receives
// previous-minus-current motion without jitter cancellation enabled.
inline bool CameraMotion(const TemporalMatrix& transform, float u, float v, float depth,
                         float jitter_u, float jitter_v, std::array<float,2>& motion) {
    u-=jitter_u; v-=jitter_v;
    const float clip[4]={u*2-1,1-v*2,depth,1};
    float previous[4]{};
    for(unsigned c=0;c<4;++c) for(unsigned r=0;r<4;++r) previous[c]+=clip[r]*transform[r*4+c];
    if(!std::all_of(std::begin(previous),std::end(previous),[](float x){return std::isfinite(x);}) || previous[3]<=1e-8f)
        return false;
    motion={(previous[0]/previous[3]+1)*.5f-u,(1-previous[1]/previous[3])*.5f-v};
    return true;
}
}
