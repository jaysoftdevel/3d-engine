#pragma once

#include "device.hpp"

#include <array>

namespace rf::gfx::dx12 {

// Each lane owns its allocator and command list. A slot can only be used
// once in a direct batch, even when several passes are flushed separately.
struct DrawBundle {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    bool begin(ID3D12Device* device) {
        if (!allocator && FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_BUNDLE,
            IID_PPV_ARGS(allocator.GetAddressOf())))) return false;
        if (!list) return SUCCEEDED(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_BUNDLE,
            allocator.Get(),nullptr,IID_PPV_ARGS(list.GetAddressOf())));
        return SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator.Get(),nullptr));
    }
};

struct DrawBundles {
    // Two shadow cascades, camera depth, color and transparency.
    std::array<DrawBundle,5*4> storage;
    std::size_t used{};
    std::span<DrawBundle> take(std::size_t lanes) {
        if (lanes>storage.size()-used) return {};
        const auto start=used;
        used+=lanes;
        return std::span(storage).subspan(start,lanes);
    }
    void reclaim() { used=0; }
};

} // namespace rf::gfx::dx12
