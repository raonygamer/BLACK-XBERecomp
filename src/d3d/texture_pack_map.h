#pragma once
#include <cstddef>
#include <cstdint>
#include <istream>
#include <sstream>
#include <string>
#include <unordered_map>

namespace gpu {
// Compatibility with portingpete's BLACK HD Reimagined map: FNV-1a over
// little-endian 64-bit words, not the SDK's native texture hash. Palette bytes
// are deliberately absent, matching the map's treatment of palette animation.
inline uint64_t HdTextureHash(const uint8_t* bytes, size_t size) {
    if (!bytes || !size || size % 8) return 0;
    uint64_t hash = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < size; i += 8) {
        uint64_t word = 0;
        for (unsigned b = 0; b < 8; ++b) word |= uint64_t(bytes[i + b]) << (b * 8);
        hash = (hash ^ word) * 0x100000001b3ull;
    }
    return hash;
}

class HdTextureMap {
    struct Shape { uint32_t width, height, format; };
    std::unordered_map<uint64_t, Shape> entries_;
public:
    void Load(std::istream& input) {
        entries_.clear();
        std::string line;
        while (std::getline(input, line)) {
            std::istringstream row(line);
            uint64_t hash;
            Shape shape;
            std::string name;
            if (!(row >> std::hex >> hash >> std::dec >> shape.width >> shape.height >>
                  std::hex >> shape.format >> name)) continue;
            if (!hash || !shape.width || !shape.height) continue;
            if (shape.format != 0x0b && shape.format != 0x0c && shape.format != 0x0e && shape.format != 0x0f) continue;
            entries_.emplace(hash, shape);
        }
    }
    size_t Size() const { return entries_.size(); }
    uint64_t Find(const uint8_t* bytes, size_t size, uint32_t width, uint32_t height, uint32_t format) const {
        if (entries_.empty()) return 0;
        uint64_t hash = HdTextureHash(bytes, size);
        auto it = entries_.find(hash);
        if (it == entries_.end()) return 0;
        const Shape& s = it->second;
        return s.width == width && s.height == height && s.format == format ? hash : 0;
    }
};
}  // namespace gpu
