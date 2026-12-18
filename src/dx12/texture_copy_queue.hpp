#pragma once

#include "device.hpp"
#include <array>
#include <span>
#include <vector>

namespace rf::gfx::dx12 {

struct PreparedTextureUpload {
    ComPtr<ID3D12Resource> resource;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
};

struct TexturePromotion {
    unsigned id{};
    int top{}, oldTop{};
    std::size_t uploadBytes{}, textureBytes{};
    ComPtr<ID3D12Resource> texture;
};

// Owns the destinations and staging references until the copy fence completes.
// A promotion is published on the graphics queue only after collect returns it.
class TextureCopyQueue {
public:
    ~TextureCopyQueue();
    bool initialize(ID3D12Device&);
    bool ready() const noexcept { return bool(queue_); }
    bool begin();
    void record(TexturePromotion,std::span<const PreparedTextureUpload* const>);
    void submit();
    void collect(std::vector<TexturePromotion>&);
    void wait() const;
    std::size_t pendingBytes() const noexcept;
    std::size_t pendingTextureBytes() const noexcept;
    unsigned pendingTextures() const noexcept;
    unsigned pendingBatches() const noexcept;

private:
    struct Batch {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        std::vector<TexturePromotion> textures;
        std::vector<ComPtr<ID3D12Resource>> staging;
        std::uint64_t submitted{};
    };
    bool tried_{};
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12Fence> fence_;
    std::array<Batch,3> batches_;
    Batch* active_{};
    std::uint64_t serial_{};
};

} // namespace rf::gfx::dx12
