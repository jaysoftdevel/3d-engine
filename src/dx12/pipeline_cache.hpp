#pragma once

#include "device.hpp"

namespace rf::gfx::dx12 {

class PipelineCache {
public:
    PipelineCache(Device&,const RendererStartup&,ShaderCacheStatistics&);
    ComPtr<ID3D12PipelineState> create(std::string_view name,D3D12_GRAPHICS_PIPELINE_STATE_DESC description,
        std::uint64_t rootKey);
    ComPtr<ID3D12PipelineState> create(std::string_view name,D3D12_COMPUTE_PIPELINE_STATE_DESC description,
        std::uint64_t rootKey);
    static std::uint64_t fingerprint(std::span<const std::byte>,std::uint64_t seed=14695981039346656037ull);

private:
    template<class Description,class CreateState>
    ComPtr<ID3D12PipelineState> createCached(std::string_view name,Description description,
        std::uint64_t sourceKey,CreateState createState);

    Device& gpu_;
    ShaderCacheStatistics& stats_;
    std::filesystem::path directory_;
};

} // namespace rf::gfx::dx12
