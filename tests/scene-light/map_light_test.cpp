#include "d3d/map_light.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

int main(int argc, char** argv) {
    std::vector<uint8_t> bytes(1024);
    auto word = [&](size_t at, uint32_t value) { std::memcpy(bytes.data()+at, &value, 4); };
    auto number = [&](size_t at, float value) { std::memcpy(bytes.data()+at, &value, 4); };
    word(0, 24); word(4, 0xa0); word(0x24, 0x100);
    word(0x100, 0xe02064d5); word(0x104, 0xbcdf4eb7); word(0x108, 1); word(0x10c, 16);
    word(0x118, 0x40); word(0x140, 0x40001);
    std::memcpy(bytes.data()+0x184, "Moon", 5);
    word(0x240, 0x01001000); word(0x244, uint32_t(-0x100));
    for (int i=0;i<3;++i) {
        number(0xa0+i*4, -10); number(0xb0+i*4, 10);
        number(0x250+i*4, i==2 ? 102 : 2); number(0x260+i*4, i==2 ? 98 : -2);
    }
    word(0x270, 6); word(0x274, 3); word(0x278, 0x30);
    auto lights = d3d::ReadMapCelestials(bytes);
    if (lights.size()!=1 || lights[0].position[2]!=100 || !lights[0].moon) return 1;
    float view[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}, direction[3];
    if (!d3d::MapLightDirection(lights,view,direction) || direction[2]!=1) return 2;
    bool moon = false;
    if (!d3d::MapLightDirection(lights,view,direction,&moon) || !moon) return 11;
    std::memcpy(bytes.data()+0x184, "Sun", 4);
    auto sunlight = d3d::ReadMapCelestials(bytes);
    if (sunlight.size()!=1 || sunlight[0].moon) return 12;
    if (!d3d::MapLightDirection(sunlight,view,direction,&moon) || moon) return 13;
    view[12]=-10;
    if (!d3d::MapLightDirection(lights,view,direction) || std::abs(direction[0]+10/std::sqrt(10100.f))>1e-6f) return 3;
    // A second unit's moon must not illuminate the first unit.
    auto other=lights[0]; other.minimum={100,-10,-10};other.maximum={200,10,10};other.position={150,100,0};lights.push_back(other);
    view[12]=-150;
    if (!d3d::MapLightDirection(lights,view,direction) || direction[1]!=1) return 4;
    // Dockyard uses an uppercase name and the unflagged binding variant.
    std::memcpy(bytes.data()+0x184, "MOON", 5);
    word(0x240, 0x01000000);
    if (d3d::ReadMapCelestials(bytes).size()!=1) return 9;
    std::memcpy(bytes.data()+0x184, "Moonlight", 10);
    if (!d3d::ReadMapCelestials(bytes).empty()) return 10;
    std::memcpy(bytes.data()+0x184, "MOON", 5);
    // Reject truncated descriptors and malicious dictionary lengths.
    if (!d3d::ReadMapCelestials(std::span(bytes).first(0x277)).empty()) return 5;
    word(0x108,UINT32_MAX);
    if (!d3d::ReadMapCelestials(bytes).empty()) return 6;
    if (argc>1) {
        const int maps[]={0,1,3,4,5,6,7,8}, units[]={1,5,5,7,7,7,3,7};
        for (int map=0;map<8;++map) {
            size_t total=0;
            for (int unit=1;unit<=units[map];++unit) {
                char file[80]; std::snprintf(file,sizeof(file),"/levels/level_%02d/Unit_%02d.bin",maps[map],unit);
                std::ifstream input(std::string(argv[1])+file,std::ios::binary);
                if (!input) return 7;
                bytes.assign(std::istreambuf_iterator<char>(input),{});
                auto parsed=d3d::ReadMapCelestials(bytes); total+=parsed.size();
                for (const auto& light:parsed) {
                    if ((maps[map]==1 || maps[map]==6) && !light.moon) return 14;
                    std::printf("Map %02d unit %d: %s %.3f %.3f %.3f\n",maps[map],unit,
                        light.moon ? "moon" : "sun",light.position[0],light.position[1],light.position[2]);
                }
            }
            if (total != (maps[map]==1 ? 3u : maps[map]==6 ? 4u : 0u)) return 8;
        }
    }
    std::puts("PASS: map celestial placements, camera translation, unit selection and malformed input");
}
