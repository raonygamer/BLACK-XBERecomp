#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <dxgiformat.h>
#include "gpu/vertex.h"

namespace d3d {
// Read the attributes actually used by a sprite draw, including assembled quads.
inline bool LightVertex(const gpu::Assembled& a,uint32_t draw_index,unsigned reg,float out[4]) {
    if(!(a.regs&(1u<<reg)))return false;
    uint32_t index=draw_index;
    if(a.index_count) {
        if(draw_index>=a.index_count||!a.index_src)return false;
        if(a.index16){uint16_t value;std::memcpy(&value,static_cast<const uint8_t*>(a.index_src)+draw_index*2,2);index=value;}
        else std::memcpy(&index,static_cast<const uint8_t*>(a.index_src)+draw_index*4,4);
        int64_t adjusted=int64_t(index)+a.base_vertex;if(adjusted<0||adjusted>=a.vertex_count)return false;index=uint32_t(adjusted);
    }
    if(index>=a.vertex_count)return false;
    out[0]=out[1]=out[2]=0;out[3]=1;
    if(!a.vertices.empty()) {
        size_t at=(size_t(index)*std::popcount(a.regs)+std::popcount(unsigned(a.regs)&((1u<<reg)-1)))*4;
        if(at+4>a.vertices.size())return false;
        std::copy_n(a.vertices.data()+at,4,out);
    } else {
        auto& element=a.elements[reg];if(element.buffer>=a.buffer_count)return false;
        auto& buffer=a.buffers[element.buffer];size_t at=size_t(index)*buffer.stride+element.offset;
        unsigned bytes=0;
        switch(element.format) {
        case DXGI_FORMAT_R32G32B32A32_FLOAT:bytes=16;break;
        case DXGI_FORMAT_R32G32B32_FLOAT:bytes=12;break;
        case DXGI_FORMAT_R32G32_FLOAT:bytes=8;break;
        case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM:bytes=4;break;
        default:return false;
        }
        if(!buffer.src||at+bytes>buffer.bytes)return false;
        const uint8_t* p=buffer.src+at;
        if(element.format==DXGI_FORMAT_R8G8B8A8_UNORM||element.format==DXGI_FORMAT_B8G8R8A8_UNORM) {
            for(unsigned i=0;i<4;++i)out[i]=p[i]/255.f;
            if(element.format==DXGI_FORMAT_B8G8R8A8_UNORM)std::swap(out[0],out[2]);
        } else std::memcpy(out,p,bytes);
    }
    for(unsigned i=0;i<4;++i)if(!std::isfinite(out[i]))return false;
    return true;
}
// BC1/2/3 sprite radiance averaged once per original texture revision. Source
// alpha and RGB both contribute; dark borders and smoke do not become full lights.
inline std::array<float,4> ParticleRadiance(std::span<const uint8_t> blocks,unsigned width,unsigned height,unsigned format) {
    std::array<double,3> sum{};double energy=0;unsigned samples=0;
    unsigned stride=format==0x0c?8:16;
    if(format!=0x0c&&format!=0x0e&&format!=0x0f)return {};
    unsigned columns=(width+3)/4,rows=(height+3)/4;
    if(blocks.size()<size_t(columns)*rows*stride)return {};
    for(unsigned by=0;by<rows;++by)for(unsigned bx=0;bx<columns;++bx) {
        const uint8_t* block=blocks.data()+(size_t(by)*columns+bx)*stride;
        const uint8_t* color=block+(stride==16?8:0);
        uint16_t endpoints[2];std::memcpy(endpoints,color,4);
        float palette[4][3]{};
        for(unsigned i=0;i<2;++i) {palette[i][0]=((endpoints[i]>>11)&31)/31.f;palette[i][1]=((endpoints[i]>>5)&63)/63.f;palette[i][2]=(endpoints[i]&31)/31.f;}
        for(unsigned c=0;c<3;++c) {
            if(format!=0x0c||endpoints[0]>endpoints[1]) {palette[2][c]=(2*palette[0][c]+palette[1][c])/3;palette[3][c]=(palette[0][c]+2*palette[1][c])/3;}
            else palette[2][c]=(palette[0][c]+palette[1][c])*.5f;
        }
        uint32_t selectors;std::memcpy(&selectors,color+4,4);
        uint64_t alpha_bits=0;float alpha[8]={block[0]/255.f,block[1]/255.f};
        if(format==0x0f) {
            for(unsigned b=0;b<6;++b)alpha_bits|=uint64_t(block[b+2])<<(8*b);
            if(block[0]>block[1])for(unsigned k=2;k<8;++k)alpha[k]=((8-k)*alpha[0]+(k-1)*alpha[1])/7;
            else {for(unsigned k=2;k<6;++k)alpha[k]=((6-k)*alpha[0]+(k-1)*alpha[1])/5;alpha[6]=0;alpha[7]=1;}
        }
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            if(bx*4+x>=width||by*4+y>=height)continue;
            unsigned i=y*4+x,index=(selectors>>(2*i))&3;float opacity=1;
            if(format==0x0e)opacity=((block[i/2]>>(4*(i&1)))&15)/15.f;
            if(format==0x0f)opacity=alpha[(alpha_bits>>(3*i))&7];
            if(format==0x0c&&endpoints[0]<=endpoints[1]&&index==3)opacity=0;
            float intensity=std::max({palette[index][0],palette[index][1],palette[index][2]})*opacity;
            for(unsigned c=0;c<3;++c)sum[c]+=palette[index][c]*opacity;
            energy+=intensity;++samples;
        }
    }
    if(!samples||energy/samples<.015)return {};
    double peak=std::max({sum[0],sum[1],sum[2],.001});
    return {float(sum[0]/peak),float(sum[1]/peak),float(sum[2]/peak),float(energy/samples)};
}
}
