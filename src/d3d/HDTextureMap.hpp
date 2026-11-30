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
inline uint64_t HDTextureHash(const uint8_t* bytes, size_t size) {
    if (!bytes || !size || size % 8) return 0;
    uint64_t hash = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < size; i += 8) {
        uint64_t word = 0;
        for (unsigned b = 0; b < 8; ++b) word |= uint64_t(bytes[i + b]) << (b * 8);
        hash = (hash ^ word) * 0x100000001b3ull;
    }
    return hash;
}

class HDTextureMap {
    struct Shape { uint32_t Width, Height, Format; };
    std::unordered_map<uint64_t, Shape> m_Entries;
public:
    void load(std::istream& input) {
        m_Entries.clear();
        std::string line;
        while (std::getline(input, line)) {
            std::istringstream row(line);
            uint64_t hash;
            Shape shape;
            std::string name;
            if (!(row >> std::hex >> hash >> std::dec >> shape.Width >> shape.Height >>
                  std::hex >> shape.Format >> name)) continue;
            if (!hash || !shape.Width || !shape.Height) continue;
            if (shape.Format != 0x0b && shape.Format != 0x0c && shape.Format != 0x0e && shape.Format != 0x0f) continue;
            m_Entries.emplace(hash, shape);
        }
    }
    size_t size() const { return m_Entries.size(); }
    uint64_t find(const uint8_t* bytes, size_t size, uint32_t width, uint32_t height, uint32_t format) const {
        if (m_Entries.empty()) return 0;
        uint64_t hash = HDTextureHash(bytes, size);
        auto it = m_Entries.find(hash);
        if (it == m_Entries.end()) return 0;
        const Shape& s = it->second;
        return s.Width == width && s.Height == height && s.Format == format ? hash : 0;
    }
};
}  // namespace gpu
