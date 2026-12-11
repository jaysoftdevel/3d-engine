#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace jsd {
using AssetPackageTag=std::array<char,8>;

struct AssetReadStatistics {
    std::uint64_t bytes{}, reads{};
    double milliseconds{};
};

// Measure synchronous file reads on the calling thread. Returns the previous sink.
AssetReadStatistics* setAssetReadStatistics(AssetReadStatistics*) noexcept;

// Mount before starting the game. Existing callers can use ordinary disk paths.
void mountAssetPackages(const std::filesystem::path& assetRoot,
                        const std::vector<std::filesystem::path>& packages,AssetPackageTag);
bool assetFileExists(const std::filesystem::path&);
std::vector<unsigned char> readAssetFile(const std::filesystem::path&,std::size_t maximum=128u*1024u*1024u);
}
