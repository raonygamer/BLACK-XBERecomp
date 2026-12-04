// Where the world's vertices were on screen a frame earlier, so what moves by itself, a soldier or the weapon, has
// motion of its own. Each draw's clip positions are streamed out as it is drawn and paired with the same draw's of the
// frame before.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <array>
#include <cstdint>
#include <d3d12.h>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

namespace gpu::d3d12
{

    class ObjectMotion
    {
    public:
        // a clip position as streamed out
        static constexpr std::uint32_t PositionBytes = 4 * sizeof(float);

        struct Draw
        {
            std::uint64_t Identity; // what the same draw keeps from one frame to the next
            std::uint32_t Vertices; // of its triangle list
            D3D12_RECT Scissor;
            float NearPlane;                  // the plane under which the draw writes its own depth, 0 without
            std::span<const float> Constants; // the vertex constants, which tell like draws apart
        };

        // a draw seen in two frames running, its positions in each
        struct Pair
        {
            D3D12_VERTEX_BUFFER_VIEW Current, Previous;
            std::uint32_t Vertices;
            D3D12_RECT Scissor;
            float NearPlane;
        };

        // binds the stream the next draw's positions go to; false leaves the draw out
        bool capture(ID3D12Device& device, ID3D12GraphicsCommandList& commands, const Draw& draw, std::uint64_t present);
        // unbinds the stream once the draw is issued
        static void finish(ID3D12GraphicsCommandList& commands);
        // the draws of this frame that the frame before drew too, their positions readable as vertices
        std::span<const Pair> pairs(ID3D12GraphicsCommandList& commands, std::uint64_t present);
        // keeps the buffers alive in the list given, then lets them and what was captured go
        void release(std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& garbage);

    private:
        struct Record
        {
            std::uint64_t Offset;
            std::uint32_t Vertices;
            D3D12_RECT Scissor;
            float NearPlane;
            std::size_t Constants; // where in the frame's constants they start
        };

        struct Frame
        {
            std::optional<std::uint64_t> Present;
            std::vector<std::pair<std::uint64_t, Record>> Draws; // by identity, in drawing order
            std::vector<float> Constants;
            std::uint64_t Bytes{};
        };

        struct Buffer
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> Resource;
            D3D12_RESOURCE_STATES State{ D3D12_RESOURCE_STATE_COMMON };
        };

        bool create(ID3D12Device& device);
        // makes the older frame the one captured into, its stream empty
        void start(ID3D12GraphicsCommandList& commands, std::uint64_t present);
        static void transition(ID3D12GraphicsCommandList& commands, Buffer& buffer, D3D12_RESOURCE_STATES state);

        std::array<Buffer, 2> m_Streams;
        std::array<Frame, 2> m_Frames;
        Buffer m_Filled; // the stream's filled size, which the GPU keeps
        Microsoft::WRL::ComPtr<ID3D12Resource> m_Zero;
        std::vector<Pair> m_Pairs;
        std::uint32_t m_Current{};
        bool m_Failed{};
    };

} // namespace gpu::d3d12
