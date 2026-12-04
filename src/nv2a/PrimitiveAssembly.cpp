#include "nv2a/PrimitiveAssembly.hpp"

namespace blackout::nv2a
{
    std::optional<render::Topology> topologyOf(Primitive primitive) noexcept
    {
        switch (primitive)
        {
        case Primitive::Points:
            return render::Topology::Points;
        case Primitive::Lines:
            return render::Topology::Lines;
        case Primitive::LineLoop:
        case Primitive::LineStrip:
            return render::Topology::LineStrip;
        case Primitive::Triangles:
        case Primitive::Quads:
        case Primitive::QuadStrip:
            return render::Topology::Triangles;
        case Primitive::TriangleStrip:
            return render::Topology::TriangleStrip;
        case Primitive::TriangleFan:
        case Primitive::Polygon:
            return render::Topology::TriangleFan;
        case Primitive::None:
            break;
        }
        return std::nullopt;
    }

    bool needsRewrite(Primitive primitive) noexcept
    {
        return primitive == Primitive::LineLoop || primitive == Primitive::Quads || primitive == Primitive::QuadStrip;
    }

    void rewritePrimitive(Primitive primitive, std::span<const std::uint32_t> vertices, std::vector<std::uint32_t>& out)
    {
        out.clear();
        switch (primitive)
        {
        case Primitive::Quads:
            out.reserve(vertices.size() / 4 * 6);
            for (std::size_t i = 0; i + 4 <= vertices.size(); i += 4)
            {
                out.insert(out.end(), { vertices[i], vertices[i + 1], vertices[i + 2], vertices[i], vertices[i + 2], vertices[i + 3] });
            }
            break;
        case Primitive::QuadStrip:
            // Quad i is 2i, 2i + 1, 2i + 3, 2i + 2 around its edge.
            for (std::size_t i = 0; i + 4 <= vertices.size(); i += 2)
            {
                out.insert(out.end(), { vertices[i], vertices[i + 1], vertices[i + 3], vertices[i], vertices[i + 3], vertices[i + 2] });
            }
            break;
        case Primitive::LineLoop:
            out.assign(vertices.begin(), vertices.end());
            if (vertices.size() > 1)
            {
                out.push_back(vertices.front());
            }
            break;
        default:
            out.assign(vertices.begin(), vertices.end());
            break;
        }
    }
}
