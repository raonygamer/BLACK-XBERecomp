#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <unordered_map>
#include "d3d/texture_pack_map.h"

namespace d3d {
// Asset names for diagnostics only; a name is not a material classification.
inline std::unordered_map<uint64_t,std::string> ReadMapTextureNames(std::span<const uint8_t> bytes) {
    std::unordered_map<uint64_t,std::string> names;
    auto fits=[&](uint64_t at,uint64_t count){return at<=bytes.size() && count<=bytes.size()-at;};
    auto word=[&](size_t at){uint32_t v;std::memcpy(&v,bytes.data()+at,4);return v;};
    if(!fits(0,0x28)||word(0)!=24)return names;
    uint64_t dict=word(0x24);
    if(!fits(dict,16)||word(dict)!=0xe02064d5||word(dict+4)!=0xbcdf4eb7)return names;
    uint64_t table=dict+word(dict+12),count=word(dict+8);
    if(!fits(table,count*16))return names;
    for(uint64_t i=0;i<count;++i){
        uint64_t texture=dict+word(table+i*16+8);
        if(!fits(texture,0x68)||word(texture)!=0x40001)continue;
        uint64_t w=word(texture+0x38),h=word(texture+0x3c),size=0;
        if(!w||!h||w>16384||h>16384)continue;
        switch(word(texture+0x34)){
        case 0x0b:size=w*h;break;
        case 0x0c:size=((w+3)/4)*((h+3)/4)*8;break;
        case 0x0e:case 0x0f:size=((w+3)/4)*((h+3)/4)*16;break;
        default:continue;
        }
        uint64_t data=texture+word(texture+4);
        if(!fits(data,size))continue;
        const char* name=reinterpret_cast<const char*>(bytes.data()+texture+0x44);
        size_t length=0;while(length<32&&name[length]>=32&&name[length]<=126)++length;
        if(!length||length==32||name[length])continue;
        uint64_t hash=gpu::HdTextureHash(bytes.data()+data,size);
        if(!hash)continue;
        auto [entry,inserted]=names.try_emplace(hash,std::string(name,length));
        if(!inserted&&entry->second!=std::string(name,length))entry->second="(multiple asset names)";
    }
    return names;
}
}
