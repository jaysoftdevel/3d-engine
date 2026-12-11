#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace jsd {
// C++20 UTF-8 path construction, including Windows native wide paths.
inline std::filesystem::path utf8_path(std::string_view bytes){
    return std::filesystem::path(std::u8string(bytes.begin(),bytes.end()));
}

// JSON asset names are UTF-8 even when the host uses wide native paths.
inline std::string path_utf8(const std::filesystem::path& path) {
    const auto text=path.generic_u8string();
    return {reinterpret_cast<const char*>(text.data()),text.size()};
}
}
