#include "texture_copy_queue.hpp"

#include <algorithm>
#include <iterator>
#include <limits>

namespace rf::gfx::dx12 {

TextureCopyQueue::~TextureCopyQueue() {
    try { wait(); } catch (...) {}
}

bool TextureCopyQueue::initialize(ID3D12Device& device) {
    if (tried_) return ready();
    tried_=true;
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type=D3D12_COMMAND_LIST_TYPE_COPY;
    ComPtr<ID3D12CommandQueue> queue;
    if (FAILED(device.CreateCommandQueue(&desc,IID_PPV_ARGS(queue.GetAddressOf()))) ||
        FAILED(device.CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(fence_.GetAddressOf())))) return false;
    for (auto& batch:batches_) {
        if (FAILED(device.CreateCommandAllocator(desc.Type,IID_PPV_ARGS(batch.allocator.GetAddressOf()))) ||
            FAILED(device.CreateCommandList(0,desc.Type,batch.allocator.Get(),nullptr,IID_PPV_ARGS(batch.list.GetAddressOf()))) ||
            FAILED(batch.list->Close())) return false;
    }
    queue_=std::move(queue);
    queue_->SetName(L"JSD texture read-ahead copy queue");
    return true;
}

bool TextureCopyQueue::begin() {
    if (active_) return true;
    if (!queue_) return false;
    for (auto& batch:batches_) {
        if (batch.submitted) continue;
        require(batch.allocator->Reset(),"Reset texture copy allocator");
        require(batch.list->Reset(batch.allocator.Get(),nullptr),"Reset texture copy commands");
        active_=&batch;
        return true;
    }
    return false;
}

void TextureCopyQueue::record(TexturePromotion promotion,std::span<const PreparedTextureUpload* const> readyMips) {
    auto& batch=*active_;
    batch.staging.reserve(batch.staging.size()+readyMips.size());
    batch.textures.push_back(std::move(promotion));
    for (unsigned level=0;level<readyMips.size();++level) {
        const auto& upload=*readyMips[level];
        batch.staging.push_back(upload.resource);
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource=upload.resource.Get();
        source.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint=upload.layout;
        D3D12_TEXTURE_COPY_LOCATION target{};
        target.pResource=batch.textures.back().texture.Get();
        target.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        target.SubresourceIndex=level;
        // A new DEFAULT texture promotes from COMMON and decays when this
        // copy batch completes. Its older mip tail stays on the graphics queue.
        batch.list->CopyTextureRegion(&target,0,0,0,&source,nullptr);
    }
}

void TextureCopyQueue::submit() {
    if (!active_) return;
    auto& batch=*active_;
    require(batch.list->Close(),"Close texture copy commands");
    if (!batch.textures.empty()) {
        ID3D12CommandList* commands[]={batch.list.Get()};
        queue_->ExecuteCommandLists(1,commands);
        require(queue_->Signal(fence_.Get(),serial_+1u),"Signal texture copy fence");
        batch.submitted=++serial_;
    }
    active_=nullptr;
}

void TextureCopyQueue::collect(std::vector<TexturePromotion>& readyTextures) {
    if (!serial_) return;
    const auto completed=fence_->GetCompletedValue();
    if (completed==std::numeric_limits<std::uint64_t>::max()) return;
    for (auto& batch:batches_) {
        if (!batch.submitted || batch.submitted>completed) continue;
        readyTextures.insert(readyTextures.end(),std::make_move_iterator(batch.textures.begin()),
            std::make_move_iterator(batch.textures.end()));
        batch.textures.clear();
        batch.staging.clear();
        batch.submitted=0;
    }
}

void TextureCopyQueue::wait() const {
    // Only explicit preload, GPU-idle diagnostics and teardown wait for this
    // queue. Driving polls completion and continues using the earlier mip view.
    if (serial_ && fence_->GetCompletedValue()<serial_)
        require(fence_->SetEventOnCompletion(serial_,nullptr),"Wait for texture copy fence");
}

std::size_t TextureCopyQueue::pendingBytes() const noexcept {
    std::size_t bytes=0;
    for (const auto& batch:batches_) for (const auto& texture:batch.textures) bytes+=texture.uploadBytes;
    return bytes;
}
std::size_t TextureCopyQueue::pendingTextureBytes() const noexcept {
    std::size_t bytes=0;
    for (const auto& batch:batches_) for (const auto& texture:batch.textures) bytes+=texture.textureBytes;
    return bytes;
}
unsigned TextureCopyQueue::pendingBatches() const noexcept {
    return static_cast<unsigned>(std::ranges::count_if(batches_,[](const Batch& b) { return b.submitted!=0; }));
}
unsigned TextureCopyQueue::pendingTextures() const noexcept {
    unsigned count=0;
    for (const auto& batch:batches_) count+=static_cast<unsigned>(batch.textures.size());
    return count;
}

} // namespace rf::gfx::dx12
