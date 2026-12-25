#include "jsd/asset_package.hpp"
#include "../../third_party/stb/stb_image.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <memory>
#include <shared_mutex>
#include <mutex>
#include <span>
#include <stdexcept>
#include <unordered_map>

namespace jsd {
namespace {
constexpr std::uint64_t headerSize=24, recordSize=32;

struct Member {
    std::filesystem::path package;
    std::uint64_t offset{};
    std::uint32_t stored{}, size{}, crc{}, method{};
};
struct Root {
    std::filesystem::path directory;
    std::unordered_map<std::uint64_t,Member> members;
};
std::vector<Root> roots;
std::shared_mutex mountMutex;
thread_local AssetReadStatistics* readStatistics=nullptr;

std::uint64_t little(std::span<const unsigned char> bytes) {
    std::uint64_t value=0;
    for (auto i=bytes.rbegin();i!=bytes.rend();++i) value=(value<<8u)|*i;
    return value;
}
template<std::size_t N>
std::array<unsigned char,N> readRecord(std::ifstream& in) {
    std::array<unsigned char,N> bytes;
    if (!in.read(reinterpret_cast<char*>(bytes.data()),N))
        throw std::runtime_error("Truncated asset package index");
    return bytes;
}
std::uint64_t key(const std::filesystem::path& relative) {
    std::uint64_t value=14695981039346656037ull;
    for (const auto c:relative.generic_u8string()) {
        value^=static_cast<unsigned char>(c);
        value*=1099511628211ull;
    }
    return value;
}
std::uint32_t crc32(std::span<const unsigned char> bytes) {
    static constexpr auto table=[] {
        std::array<std::uint32_t,256> entries{};
        for (std::uint32_t i=0;i<entries.size();++i) {
            std::uint32_t n=i;
            for (int bit=0;bit<8;++bit) n=(n>>1)^((n&1u)?0xedb88320u:0u);
            entries[i]=n;
        }
        return entries;
    }();
    std::uint32_t crc=0xffffffffu;
    for (const unsigned char c:bytes) crc=table[(crc^c)&255u]^(crc>>8);
    return ~crc;
}
void indexPackage(Root& root,const std::filesystem::path& package,AssetPackageTag expected) {
    const auto length=std::filesystem::file_size(package);
    std::ifstream in(package,std::ios::binary);
    const auto header=readRecord<headerSize>(in);
    const auto bytes=std::span(header);
    const auto count=little(bytes.subspan(12,4)),index=little(bytes.subspan(16,8));
    if (!std::equal(expected.begin(),expected.end(),header.begin()) || little(bytes.subspan(8,4))!=1 ||
        count==0 || count>250000 || index<headerSize || index>length || count*recordSize!=length-index ||
        index>std::uint64_t(INT64_MAX))
        throw std::runtime_error("Invalid asset package header");
    in.seekg(std::streamoff(index));
    std::vector<std::pair<std::uint64_t,std::uint64_t>> ranges;
    ranges.reserve(std::size_t(count));
    for (std::uint64_t i=0;i<count;++i) {
        const auto row=readRecord<recordSize>(in);
        const auto data=std::span(row);
        const auto id=little(data.first(8));
        Member asset{package,little(data.subspan(8,8)),std::uint32_t(little(data.subspan(16,4))),
            std::uint32_t(little(data.subspan(20,4))),std::uint32_t(little(data.subspan(24,4))),
            std::uint32_t(little(data.subspan(28,4)))};
        // The index contains hashes, not paths. Accept large raw records here,
        // then require an explicit larger budget before readRaw allocates.
        // Compressed entries keep the original limit on both buffers.
        const auto itemLimit=asset.method==0 ? largeGlbBytes : defaultAssetBytes;
        if (asset.offset<headerSize || asset.offset>index || asset.stored>index-asset.offset ||
            asset.size==0 || asset.size>itemLimit || asset.stored==0 || asset.stored>itemLimit ||
            asset.method>1 || (asset.method==0 && asset.stored!=asset.size))
            throw std::runtime_error("Invalid asset package entry");
        ranges.emplace_back(asset.offset,asset.offset+asset.stored);
        if (!root.members.emplace(id,std::move(asset)).second)
            throw std::runtime_error("Duplicate packaged asset");
    }
    std::sort(ranges.begin(),ranges.end());
    for (std::size_t i=1;i<ranges.size();++i)
        if (ranges[i-1].second>ranges[i].first) throw std::runtime_error("Overlapping package entries");
}

const Root* findRoot(const std::filesystem::path& path,std::filesystem::path& relative) {
    for (const auto& root:roots) {
        relative=path.lexically_relative(root.directory);
        if (!relative.empty() && relative!="." && *relative.begin()!="..") return &root;
    }
    return nullptr;
}
std::vector<unsigned char> readRaw(const std::filesystem::path& name,std::size_t bytes,std::uint64_t offset=0) {
    std::vector<unsigned char> data(bytes);
    using Clock=std::chrono::steady_clock;
    const auto started=readStatistics?Clock::now():Clock::time_point{};
    {
        std::ifstream in(name,std::ios::binary);
        in.seekg(std::streamoff(offset));
        if (!in.read(reinterpret_cast<char*>(data.data()),std::streamsize(bytes)))
            throw std::runtime_error("Cannot read asset bytes");
    }
    if (readStatistics) {
        readStatistics->bytes+=bytes;
        ++readStatistics->reads;
        readStatistics->milliseconds+=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
    }
    return data;
}
}

AssetReadStatistics* setAssetReadStatistics(AssetReadStatistics* next) noexcept {
    auto* previous=readStatistics;
    readStatistics=next;
    return previous;
}

void mountAssetPackages(const std::filesystem::path& directory,const std::vector<std::filesystem::path>& packages,
                        AssetPackageTag tag) {
    if (packages.empty()) throw std::invalid_argument("No asset packages to mount");
    Root prepared{std::filesystem::absolute(directory).lexically_normal(),{}};
    for (const auto& file:packages) indexPackage(prepared,std::filesystem::absolute(file),tag);
    std::unique_lock lock(mountMutex);
    if (std::any_of(roots.begin(),roots.end(),[&](const Root& root){return root.directory==prepared.directory;}))
        throw std::runtime_error("Asset package directory already mounted");
    roots.push_back(std::move(prepared));
}
bool assetFileExists(const std::filesystem::path& path) {
    const auto normalized=std::filesystem::absolute(path).lexically_normal();
    {
        std::shared_lock lock(mountMutex);
        std::filesystem::path relative;
        if (const auto* root=findRoot(normalized,relative)) return root->members.contains(key(relative));
    }
    return std::filesystem::is_regular_file(normalized);
}
std::vector<unsigned char> readAssetFile(const std::filesystem::path& path,std::size_t maximum) {
    const auto normalized=std::filesystem::absolute(path).lexically_normal();
    Member asset;
    {
        std::shared_lock lock(mountMutex);
        std::filesystem::path relative;
        if (const auto* root=findRoot(normalized,relative)) {
            const auto found=root->members.find(key(relative));
            if (found==root->members.end()) throw std::runtime_error("Required asset is missing from its package");
            asset=found->second;
        }
    }
    if (asset.package.empty()) {
        const auto size=std::filesystem::file_size(normalized);
        if (size>maximum) throw std::runtime_error("Asset exceeds the size limit");
        return readRaw(normalized,std::size_t(size));
    }
    if (asset.size>maximum) throw std::runtime_error("Packaged asset exceeds the size limit");
    auto encoded=readRaw(asset.package,asset.stored,asset.offset);
    if (asset.method==0) {
        if (crc32(encoded)!=asset.crc) throw std::runtime_error("Packaged asset failed its checksum");
        return encoded;
    }
    std::vector<unsigned char> result(asset.size);
    const int count=stbi_zlib_decode_buffer(reinterpret_cast<char*>(result.data()),int(result.size()),
                                           reinterpret_cast<const char*>(encoded.data()),int(encoded.size()));
    if (count!=int(result.size()) || crc32(result)!=asset.crc)
        throw std::runtime_error("Packaged asset could not be decoded");
    return result;
}
}
