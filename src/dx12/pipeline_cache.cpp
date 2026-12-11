#include "pipeline_cache.hpp"

#include <atomic>
#include <chrono>
#include <fstream>

namespace rf::gfx::dx12 {
namespace {

constexpr std::size_t cacheLimit=8u*1024u*1024u;
struct Header {
    std::uint64_t shaderKey;
    std::uint64_t digest;
};

std::wstring environment(const wchar_t* name) {
    const auto size=GetEnvironmentVariableW(name,nullptr,0);
    if (!size) return {};
    std::wstring value(size,L'\0');
    const auto used=GetEnvironmentVariableW(name,value.data(),size);
    if (!used || used>=size) return {};
    value.resize(used);
    return value;
}

std::span<const std::byte> bytes(const void* data,std::size_t size) {
    return {static_cast<const std::byte*>(data),size};
}

// Only write complete entries. A simultaneous startup may safely replace an equivalent blob.
bool store(const std::filesystem::path& file,const Header& header,std::span<const std::byte> data) {
    static std::atomic_uint serial{};
    auto temporary=file;
    temporary+=L".tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++serial);
    std::ofstream out(temporary,std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(&header),sizeof(header));
    out.write(reinterpret_cast<const char*>(data.data()),static_cast<std::streamsize>(data.size()));
    out.close();
    if (out && MoveFileExW(temporary.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING)) return true;
    std::error_code error;
    std::filesystem::remove(temporary,error);
    return false;
}

} // namespace

PipelineCache::PipelineCache(Device& gpu,const RendererStartup& options,ShaderCacheStatistics& stats)
    :gpu_(gpu),stats_(stats) {
    D3D12_FEATURE_DATA_SHADER_CACHE support{};
    stats_.supported=SUCCEEDED(gpu.device()->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE,&support,sizeof(support))) &&
        (support.SupportFlags&D3D12_SHADER_CACHE_SUPPORT_SINGLE_PSO)!=0;
    if (!stats_.supported || !options.cacheShaders || environment(L"JSD_SHADER_CACHE")==L"0") return;
    auto root=options.cacheDirectory;
    if (root.empty()) root=environment(L"JSD_SHADER_CACHE_DIR");
    if (root.empty()) {
        const auto local=environment(L"LOCALAPPDATA");
        if (local.empty()) return;
        root=std::filesystem::path(local)/L"JSD"/L"shader-cache";
    }
    const auto adapter=gpu.adapterInfo();
    directory_=root/(L"dx12-pso-v1-"+std::to_wstring(adapter.vendorId)+L"-"+std::to_wstring(adapter.deviceId));
    std::error_code error;
    std::filesystem::create_directories(directory_,error);
    stats_.enabled=!error && std::filesystem::is_directory(directory_,error);
}

std::uint64_t PipelineCache::fingerprint(std::span<const std::byte> source,std::uint64_t seed) {
    for (const auto value:source) seed=(seed^std::to_integer<unsigned char>(value))*1099511628211ull;
    return seed;
}

template<class Description,class CreateState>
ComPtr<ID3D12PipelineState> PipelineCache::createCached(std::string_view name,Description description,
    std::uint64_t sourceKey,CreateState createState) {
    using Clock=std::chrono::steady_clock;
    using Milliseconds=std::chrono::duration<double,std::milli>;
    ComPtr<ID3D12PipelineState> state;
    const auto create=[&] {
        return (gpu_.device()->*createState)(&description,IID_PPV_ARGS(state.GetAddressOf()));
    };
    std::filesystem::path file;
    if (stats_.enabled) {
        file=directory_/(std::string(name)+".bin");
        const auto began=Clock::now();
        std::ifstream in(file,std::ios::binary|std::ios::ate);
        if (in) {
            const auto payload=static_cast<std::streamoff>(in.tellg())-std::streamoff(sizeof(Header));
            Header header{};
            in.seekg(0);
            in.read(reinterpret_cast<char*>(&header),sizeof(header));
            if (in && payload>0 && payload<=std::streamoff(cacheLimit) && header.shaderKey==sourceKey) {
                std::vector<std::byte> data(static_cast<std::size_t>(payload));
                in.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(payload));
                if (in && fingerprint(data)==header.digest) {
                    // D3D12 also checks the pipeline description, device compatibility and driver version.
                    description.CachedPSO={data.data(),data.size()};
                    const auto status=create();
                    description.CachedPSO={};
                    if (SUCCEEDED(status)) {
                        ++stats_.loaded;
                        stats_.binaryBytes+=data.size();
                        stats_.cacheBytes+=sizeof(Header)+data.size();
                        stats_.loadMilliseconds+=Milliseconds(Clock::now()-began).count();
                        return state;
                    }
                    state.Reset();
                    gpu_.check();
                }
            }
            ++stats_.rejected;
        }
    }

    const auto began=Clock::now();
    require(create(),"Create Direct3D 12 scene pipeline state");
    ++stats_.compiled;
    stats_.compileMilliseconds+=Milliseconds(Clock::now()-began).count();
    if (stats_.enabled) {
        ComPtr<ID3DBlob> blob;
        if (SUCCEEDED(state->GetCachedBlob(blob.GetAddressOf())) && blob &&
            blob->GetBufferSize()>0 && blob->GetBufferSize()<=cacheLimit) {
            const auto data=bytes(blob->GetBufferPointer(),blob->GetBufferSize());
            if (store(file,{sourceKey,fingerprint(data)},data)) {
                ++stats_.stored;
                stats_.binaryBytes+=data.size();
                stats_.cacheBytes+=sizeof(Header)+data.size();
            }
        }
    }
    return state;
}

ComPtr<ID3D12PipelineState> PipelineCache::create(std::string_view name,D3D12_GRAPHICS_PIPELINE_STATE_DESC description,
    std::uint64_t rootKey) {
    auto key=rootKey;
    if (stats_.enabled) {
        key=fingerprint(bytes(description.VS.pShaderBytecode,description.VS.BytecodeLength),key);
        key=fingerprint(bytes(description.PS.pShaderBytecode,description.PS.BytecodeLength),key);
    }
    return createCached(name,description,key,&ID3D12Device::CreateGraphicsPipelineState);
}

ComPtr<ID3D12PipelineState> PipelineCache::create(std::string_view name,D3D12_COMPUTE_PIPELINE_STATE_DESC description,
    std::uint64_t rootKey) {
    const auto key=stats_.enabled?fingerprint(bytes(description.CS.pShaderBytecode,description.CS.BytecodeLength),rootKey):rootKey;
    return createCached(name,description,key,&ID3D12Device::CreateComputePipelineState);
}

} // namespace rf::gfx::dx12
