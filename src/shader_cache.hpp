#pragma once
#include "frontier/renderer.hpp"
#include "gl.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string_view>

namespace rf::gfx::detail {
class ProgramCache {
    vl::GL& gl;
    RendererStartup startup;
    ShaderCacheStatistics counters;
    std::filesystem::path directory;
    std::string identity;
    std::vector<int> formats;
    unsigned planned{},pendingStores{};
    std::size_t pendingBytes{};
    std::filesystem::path lastStored;
    void report(std::string_view phase);
    void trim(const std::filesystem::path& keep) noexcept;
    unsigned getBinary(std::array<std::uint64_t,2> key,const std::function<unsigned()>& build);
public:
    ProgramCache(vl::GL&,RendererStartup);
    unsigned get(const std::string&,const std::string&,const char*,const char*,const std::function<unsigned()>&);
    unsigned getCompute(const std::string&,const std::function<unsigned()>&);
    bool retrievable() const {return counters.enabled;}
    void beginWarmup(unsigned count);
    void complete();
    void maintain() noexcept;
    ~ProgramCache() { maintain(); }
    const ShaderCacheStatistics& statistics() const {return counters;}
};
}
