#include "d3d/map_additive.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

int main(int argc,char** argv) {
    std::vector<uint8_t> bytes(1024);
    auto word=[&](size_t at,uint32_t v){std::memcpy(bytes.data()+at,&v,4);};
    auto number=[&](size_t at,float v){std::memcpy(bytes.data()+at,&v,4);};
    word(0,24);word(4,0xa0);
    for(int i=0;i<3;++i){number(0xa0+i*4,-10);number(0xb0+i*4,10);number(0x250+i*4,2);number(0x260+i*4,-2);}
    word(0x240,0x0100150a);word(0x270,6);word(0x274,3);word(0x278,0x30);
    for(int i=0;i<9;++i)number(0x210+i*4,float(i+1));
    auto records=d3d::ReadMapAdditives(bytes);
    if(records.size()!=1 || !records[0].local)return 1;
    auto m=records[0];
    auto replace=[&](auto& list){return d3d::ReplaceLocalAdditive(list,3,m.constants.data(),m.constants.data()+4,m.constants[8]);};
    if(!replace(records))return 2;
    auto distant=m;distant.local=false;records.push_back(distant);
    if(replace(records))return 3; // ambiguous signatures must survive
    records.clear();if(replace(records))return 4;
    number(0x250,1002);number(0x260,998);
    records=d3d::ReadMapAdditives(bytes);
    if(records.size()!=1 || records[0].local || replace(records))return 5;
    word(0x278,0x7fffffff);
    if(!d3d::ReadMapAdditives(bytes).empty())return 6;
    if(!d3d::ReadMapAdditives(std::span(bytes).first(100)).empty())return 7;
    if(argc>1){
        int total=0,foundry_distant=0,moon_halos=0;
        for(int level:{0,1,3,4,5,6,7,8})for(int unit=1;unit<100;++unit){
            char path[128];std::snprintf(path,sizeof(path),"/levels/level_%02d/Unit_%02d.bin",level,unit);
            std::ifstream input(std::string(argv[1])+path,std::ios::binary);if(!input)break;
            bytes.assign(std::istreambuf_iterator<char>(input),{});
            records=d3d::ReadMapAdditives(bytes);total+=int(records.size());
            for(const auto& record:records){
                if(level==3 && record.constants[8]==500000){
                    if(record.local)return 8;
                    ++foundry_distant;
                }
                if(level==1 && record.constants[8]==9999 && !record.local)++moon_halos;
            }
        }
        std::printf("Retail inventory: %d draws, %d distant foundry glows, %d distant Treneska draws\n",total,foundry_distant,moon_halos);
        if(total!=305 || foundry_distant!=27 || moon_halos<3)return 9;
    }
    puts("PASS: local, distant, unknown, ambiguous, malformed additive records");
}
