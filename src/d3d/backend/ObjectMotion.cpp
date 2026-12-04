#include "d3d/backend/ObjectMotion.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace gpu::d3d12
{

    namespace
    {

        using Microsoft::WRL::ComPtr;

        // room for a million vertices a frame, several times what the game's levels draw
        constexpr std::uint64_t s_StreamBytes = 16ull << 20;

        ComPtr<ID3D12Resource> buffer(ID3D12Device& device, std::uint64_t bytes, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state)
        {
            const D3D12_HEAP_PROPERTIES properties{ type };
            D3D12_RESOURCE_DESC description{};
            description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            description.Width = bytes;
            description.Height = description.DepthOrArraySize = description.MipLevels = 1;
            description.SampleDesc.Count = 1;
            description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> result;
            device.CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &description, state, nullptr, IID_PPV_ARGS(&result));
            return result;
        }

        // how far apart two draws' constants are, giving up past a limit
        float distance(std::span<const float> a, std::span<const float> b, float limit)
        {
            float sum = 0;
            for (std::size_t i = 0; i < a.size() && sum < limit; ++i) sum += std::min(std::abs(a[i] - b[i]), 1e6f);
            return sum;
        }

    } // namespace

    bool ObjectMotion::create(ID3D12Device& device)
    {
        if (m_Zero || m_Failed)
            return !m_Failed;
        for (auto& stream : m_Streams) stream = { buffer(device, s_StreamBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON) };
        m_Filled = { buffer(device, sizeof(std::uint64_t), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON) };
        m_Zero = buffer(device, sizeof(std::uint64_t), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped{};
        const D3D12_RANGE none{};
        if (!m_Streams[0].Resource || !m_Streams[1].Resource || !m_Filled.Resource || !m_Zero || FAILED(m_Zero->Map(0, &none, &mapped)))
        {
            m_Failed = true;
            return false;
        }
        std::memset(mapped, 0, sizeof(std::uint64_t));
        m_Zero->Unmap(0, nullptr);
        return true;
    }

    void ObjectMotion::transition(ID3D12GraphicsCommandList& commands, Buffer& buffer, D3D12_RESOURCE_STATES state)
    {
        if (buffer.State == state)
            return;
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition = { buffer.Resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, buffer.State, state };
        commands.ResourceBarrier(1, &barrier);
        buffer.State = state;
    }

    void ObjectMotion::start(ID3D12GraphicsCommandList& commands, std::uint64_t present)
    {
        m_Current ^= 1;
        auto& frame = m_Frames[m_Current];
        frame.Present = present;
        frame.Draws.clear();
        frame.Constants.clear();
        frame.Bytes = 0;
        transition(commands, m_Filled, D3D12_RESOURCE_STATE_COPY_DEST);
        commands.CopyBufferRegion(m_Filled.Resource.Get(), 0, m_Zero.Get(), 0, sizeof(std::uint64_t));
        transition(commands, m_Filled, D3D12_RESOURCE_STATE_STREAM_OUT);
    }

    bool ObjectMotion::capture(ID3D12Device& device, ID3D12GraphicsCommandList& commands, const Draw& draw, std::uint64_t present)
    {
        if (!draw.Vertices || !create(device))
            return false;
        if (m_Frames[m_Current].Present != present)
            start(commands, present);
        auto& frame = m_Frames[m_Current];
        const std::uint64_t bytes = std::uint64_t(draw.Vertices) * PositionBytes;
        if (bytes > s_StreamBytes - frame.Bytes)
            return false;
        auto& stream = m_Streams[m_Current];
        transition(commands, stream, D3D12_RESOURCE_STATE_STREAM_OUT);
        frame.Draws.emplace_back(draw.Identity, Record{ frame.Bytes, draw.Vertices, draw.Scissor, draw.NearPlane, frame.Constants.size() });
        frame.Constants.insert(frame.Constants.end(), draw.Constants.begin(), draw.Constants.end());
        frame.Bytes += bytes;
        // one stream for the frame: the filled size kept by the GPU puts each draw after the last
        const D3D12_STREAM_OUTPUT_BUFFER_VIEW view{ stream.Resource->GetGPUVirtualAddress(), s_StreamBytes, m_Filled.Resource->GetGPUVirtualAddress() };
        commands.SOSetTargets(0, 1, &view);
        return true;
    }

    void ObjectMotion::finish(ID3D12GraphicsCommandList& commands)
    {
        const D3D12_STREAM_OUTPUT_BUFFER_VIEW none{};
        commands.SOSetTargets(0, 1, &none);
    }

    std::span<const ObjectMotion::Pair> ObjectMotion::pairs(ID3D12GraphicsCommandList& commands, std::uint64_t present)
    {
        m_Pairs.clear();
        const auto& now = m_Frames[m_Current];
        const auto& before = m_Frames[m_Current ^ 1];
        if (now.Present != present || !before.Present || *before.Present + 1 != present || now.Draws.empty() || before.Draws.empty())
            return {};
        std::unordered_multimap<std::uint64_t, const Record*> earlier;
        earlier.reserve(before.Draws.size());
        for (const auto& [identity, record] : before.Draws) earlier.emplace(identity, &record);
        auto& stream = m_Streams[m_Current];
        auto& previous = m_Streams[m_Current ^ 1];
        const std::size_t count = now.Constants.size() / std::max<std::size_t>(now.Draws.size(), 1);
        for (const auto& [identity, record] : now.Draws)
        {
            // of the like draws of the frame before, the one whose constants are nearest, each paired once
            const auto [first, last] = earlier.equal_range(identity);
            auto best = last;
            float nearest = std::numeric_limits<float>::max();
            for (auto candidate = first; candidate != last; ++candidate)
            {
                if (candidate->second->Vertices != record.Vertices)
                    continue;
                if (best == last && std::next(candidate) == last)
                {
                    best = candidate;
                    break;
                }
                const float apart = distance({ now.Constants.data() + record.Constants, count }, { before.Constants.data() + candidate->second->Constants, count }, nearest);
                if (apart < nearest)
                {
                    nearest = apart;
                    best = candidate;
                }
            }
            if (best == last)
                continue;
            const std::uint32_t bytes = record.Vertices * PositionBytes;
            m_Pairs.push_back({ { stream.Resource->GetGPUVirtualAddress() + record.Offset, bytes, PositionBytes }, { previous.Resource->GetGPUVirtualAddress() + best->second->Offset, bytes, PositionBytes }, record.Vertices, record.Scissor, record.NearPlane });
            earlier.erase(best);
        }
        transition(commands, stream, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        transition(commands, previous, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        return m_Pairs;
    }

    void ObjectMotion::release(std::vector<ComPtr<ID3D12Resource>>& garbage)
    {
        for (auto& stream : m_Streams)
            if (stream.Resource)
                garbage.push_back(std::move(stream.Resource));
        if (m_Filled.Resource)
            garbage.push_back(std::move(m_Filled.Resource));
        if (m_Zero)
            garbage.push_back(std::move(m_Zero));
        *this = {};
    }

} // namespace gpu::d3d12
