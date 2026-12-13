#pragma once

#include "frontier/renderer.hpp"
#include <filesystem>

namespace jsd {
struct MaterialMipmaps {
    int edge{};
    std::vector<rf::gfx::PreparedMipChain> maps;
    rf::gfx::PreparedMipChain compressedAlbedo;
    rf::gfx::PreparedMipChain compressedNormal;
    rf::gfx::TextureBlocks albedoBlocks=rf::gfx::TextureBlocks::None;
};
enum class MaterialAlbedoStorage { Pixels, PreferBlocks };

// Reads compiled maps where present and supports the original image strip for source builds.
MaterialMipmaps loadMaterialMipmaps(const std::filesystem::path& strip,unsigned mapCount);
// Selects the authored mip tail whose largest level fits maxEdge.
MaterialMipmaps loadMaterialMipmaps(const std::filesystem::path& strip,unsigned mapCount,int maxEdge);
// With PreferBlocks, a compact material may leave maps[0] empty. Pass compressedAlbedo
// and albedoBlocks to Renderer::stageTextureMips to upload it without expanding the pixels.
MaterialMipmaps loadMaterialMipmaps(const std::filesystem::path& strip,unsigned mapCount,int maxEdge,
                                  MaterialAlbedoStorage);
// Returns false for images that are not prepared material strips.
bool compileMaterialMipmaps(const std::filesystem::path& strip,const std::filesystem::path& output);
bool compileMaterialMipmaps(const std::filesystem::path& strip,const std::filesystem::path& output,
                           MaterialAlbedoStorage);
}
