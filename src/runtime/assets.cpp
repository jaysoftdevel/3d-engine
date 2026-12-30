#include <frontier/punctual.hpp>
#include "jsd/filesystem.hpp"
#include "jsd/assets.hpp"
#include "jsd/detail/json.hpp"
#include "jsd/rigid_batches.hpp"
#include "jsd/rigid_upload.hpp"
#include "jsd/texture_build_cache.hpp"
#include "frontier/jobs.hpp"
#include "../texture_filter.hpp"
#include "../texture_blocks.hpp"
#include "jsd/asset_package.hpp"
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#define CGLTF_IMPLEMENTATION
#include "../../third_party/cgltf/cgltf.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 16384
#include "../../third_party/stb/stb_image.h"
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
namespace jsd {
namespace {
Image decode(std::span<const unsigned char> data) {
    int w = 0, h = 0, n = 0;
    constexpr size_t maxImageBytes = 256u * 1024u * 1024u;
    if (data.empty() || data.size() > std::size_t(std::numeric_limits<int>::max()))
        throw std::invalid_argument("Invalid encoded image size");
    const auto length = static_cast<int>(data.size());
    if (!stbi_info_from_memory(data.data(), length, &w, &h, &n))
        throw std::runtime_error(std::string("image header: ") + stbi_failure_reason());
    if (size_t(w) * h * 4 > maxImageBytes)
        throw std::runtime_error("decoded image too large");
    stbi_uc *p = stbi_load_from_memory(data.data(), length, &w, &h, &n, 4);
    if (!p)
        throw std::runtime_error(std::string("image decode: ") + stbi_failure_reason());
    if (size_t(w) * h * 4 > maxImageBytes) {
        stbi_image_free(p);
        throw std::runtime_error("decoded image too large");
    }
    Image image{w, h, 4, {p, p + size_t(w) * h * 4}};
    stbi_image_free(p);
    return image;
}
std::filesystem::path safePath(const std::filesystem::path &path, const std::filesystem::path &root) {
    auto p = std::filesystem::weakly_canonical(path), r = std::filesystem::weakly_canonical(root);
    auto a = p.begin(), b = r.begin();
    for (; b != r.end(); ++a, ++b)
        if (a == p.end() || *a != *b)
            throw std::runtime_error("glTF resource escapes allowed root");
    return p;
}
std::vector<unsigned char> base64(std::string_view text) {
    static const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<unsigned char> out;
    unsigned value = 0, bits = 0;
    for (unsigned char c : text) {
        if (c == '=')
            break;
        auto index = alphabet.find(c);
        if (index == std::string::npos) {
            if (std::isspace(c))
                continue;
            throw std::runtime_error("invalid embedded image encoding");
        }
        value = (value << 6) | unsigned(index);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((value >> bits) & 255);
        }
    }
    return out;
}
std::vector<Mat4> worldMatrices(const SceneAsset &a, std::vector<Mat4> local) {
    std::vector<int> visited(a.nodes.size());
    std::function<void(int)> visit = [&](int i) {
        if (visited[i] == 2)
            return;
        if (visited[i] == 1)
            throw std::runtime_error("glTF hierarchy cycle");
        visited[i] = 1;
        int p = a.nodes[i].parent;
        if (p >= 0) {
            visit(p);
            local[i] = local[p] * local[i];
        }
        visited[i] = 2;
    };
    for (int i = 0; i < int(a.nodes.size()); i++)
        visit(i);
    return local;
}
// Decoding and mip packing share a fixed pool, even when vehicle builds overlap.
rf::Jobs* rigidTextureHelpers() {
    static const auto helpers=[]()->std::unique_ptr<rf::Jobs>{
        const unsigned cpus=rf::availableHardwareThreads();
        if (cpus<4u) return {};
        try { return std::make_unique<rf::Jobs>(cpus>=6u?2u:1u); }
        catch (const std::system_error&) { return {}; }
    }();
    return helpers.get();
}

// Borrow only embedded maps. External file reads and their package accounting
// stay on the caller. Oversized, tiny or malformed maps use the serial path.
std::span<const unsigned char> batchImage(const cgltf_image& image) {
#ifdef STBI_THREAD_LOCAL
    if (!image.uri && image.buffer_view) {
        const auto size=image.buffer_view->size;
        const auto* p=cgltf_buffer_view_data(image.buffer_view);
        int width=0,height=0,channels=0;
        if (p && size>0 && size<=std::size_t(std::numeric_limits<int>::max()) &&
            stbi_info_from_memory(p,static_cast<int>(size),&width,&height,&channels) &&
            width>0 && height>0 && width<=4096 && height<=4096 && width*height>=256*256)
            return {p,size};
    }
#else
    (void)image;
#endif
    return {};
}

// Independent BC blocks can be encoded in parallel with no changes to
// their bitstream. Keep the display thread free and cap extra workers even
// on many-core systems. Small maps do not need a pool or intermediate copy.
std::vector<unsigned char> packRigidMip(gfx::TextureBlocks format,int width,int height,
                                        std::span<const unsigned char> pixels) {
    RigidUpload::checkpoint();
    if (pixels.size()<256u*1024u || height<8)
        return gfx::compressTextureBlocks(format,width,height,pixels);
    auto* helpers=rigidTextureHelpers();
    const auto stride=gfx::detail::textureBlockBytes(format,width,4);
    const auto rows=(std::size_t(height)+3u)/4u;
    std::vector<unsigned char> packed(rows*stride);
    // Each batch ends on a four-texel boundary. Only the final band can
    // require edge padding. Re-check the selection between batches.
    const std::size_t batch=std::max<std::size_t>(1u,49152u/unsigned(width));
    for (std::size_t first=0;first<rows;first+=batch) {
        RigidUpload::checkpoint();
        const auto count=std::min(batch,rows-first);
        auto encode=[&](std::size_t lo,std::size_t hi) {
            const int y=int((first+lo)*4u);
            const int h=std::min(int((hi-lo)*4u),height-y);
            const auto pitch=std::size_t(width)*4u;
            const auto block=gfx::compressTextureBlocks(format,width,h,pixels.subspan(y*pitch,h*pitch));
            std::copy(block.begin(),block.end(),packed.data()+(first+lo)*stride);
        };
        if (helpers) helpers->parallelFor(count,std::max<std::size_t>(1,4096u/unsigned(width)),encode);
        else encode(0,count);
    }
    return packed;
}

// Direct-mapped slots bound disk use even when the garage changes. Keep
// uncompressed levels for the observer and for adapters without the format.
gfx::PreparedMipChain rigidBlocks(gfx::TextureBlocks format,int w,int h,bool srgb,
                                   const gfx::PreparedMipChain& levels) {
    gfx::PreparedMipChain packed;
    packed.reserve(levels.size());
    const auto pixels=levels.front().size()/4u;
    const auto dir=pixels>=(1u<<20)?texture_build::directory():std::filesystem::path{};
    std::optional<texture_build::Slot> cache;
    if (!dir.empty()) {
        // Bump the encoder revision if block fitting or mip generation changes.
        const auto hash=texture_build::checksum(levels.front());
        const auto large=pixels>(4u<<20);
        const auto slot=std::string(large?"large-":"medium-")+std::to_string(hash%(large?16u:32u));
        cache.emplace(dir,slot,texture_build::Key{0x4a53444243000001ull,hash,
            (std::uint64_t(w)<<32)|unsigned(h),std::uint64_t(format)*2u+unsigned(srgb)});
    }
    if (cache && cache->present()) {
        int x=w,y=h;
        for (std::size_t i=0;i<levels.size();++i) {
            packed.emplace_back(gfx::detail::textureBlockBytes(format,x,y));
            x=std::max(1,x/2);
            y=std::max(1,y/2);
        }
        if (cache->load(packed)) return packed;
        packed.clear();
    }
    for (const auto& rgba:levels) {
        packed.push_back(packRigidMip(format,w,h,rgba));
        w=std::max(1,w/2);
        h=std::max(1,h/2);
    }
    RigidUpload::checkpoint();
    if (cache) cache->save(packed);
    return packed;
}

std::vector<gfx::Material> uploadMaterials(gfx::Renderer &renderer, SceneAsset &asset,
                                           std::vector<gfx::TextureId> &textures,
                                           RigidTextureStorage storage=RigidTextureStorage::Rgba) {
    using Format=gfx::TextureBlocks;
    std::map<std::tuple<int, bool, Format>, gfx::TextureId> uploaded;
    // Rigid models discard source images after registration. Reuse an
    // unshared top level instead of copying up to 64 MiB while driving.
    // Shared images may still be needed with a different format or gamma.
    const bool prepare=RigidUpload::active() && storage==RigidTextureStorage::Compressed;
    std::vector<std::size_t> uses;
    if (prepare) {
        uses.resize(asset.images.size());
        for (const auto& m:asset.materials)
            for (const auto index:{m.albedo,m.normal,m.orm,m.emissive})
                if (index>=0) ++uses.at(index);
    }
    const auto texture = [&](int index, bool srgb,Format blocks=Format::None) {
        if (index < 0)
            return gfx::TextureId{};
        auto &image = asset.images.at(index);
        const int edge=std::max(image.width,image.height);
        if (storage==RigidTextureStorage::Rgba || std::min(image.width,image.height)<4 || edge<128 || edge>4096)
            blocks=Format::None;
        const auto key = std::tuple{index, srgb,blocks};
        if (const auto it = uploaded.find(key); it != uploaded.end())
            return it->second;
        gfx::TextureId id{};
        if (prepare && edge>=128 && edge<=4096) {
            // Mip filtering and BC compression dominate cold imports. Do both
            // on the builder, retaining raw levels for adapters lacking BC.
            gfx::PreparedMipChain levels,packed;
            if (uses[index]==1u) levels.push_back(std::move(image.rgba));
            else levels.push_back(image.rgba);
            const int w=image.width,h=image.height;
            for (int x=w,y=h;x>1 || y>1;) {
                RigidUpload::checkpoint();
                const int nx=std::max(1,x/2),ny=std::max(1,y/2);
                levels.push_back(gfx::detail::resizeRgba(levels.back(),x,y,nx,ny,srgb));
                x=nx;
                y=ny;
            }
            blocks=gfx::detail::compatibleTextureBlocks(blocks,levels,{});
            if (blocks!=Format::None) packed=rigidBlocks(blocks,w,h,srgb,levels);
            // Return unused buffers to this worker. A discarded 4096-square
            // RGBA chain alone would free over 85 MiB during a driving frame.
            RigidUpload::run([&]{
                id=renderer.consumeTextureMips(w,h,levels,srgb,blocks,128,packed);
            });
        } else {
            RigidUpload::run([&]{
                id=blocks==Format::None?renderer.createTexture(image.width,image.height,image.rgba,srgb):
                    renderer.stageTexture(image.width,image.height,image.rgba,srgb,blocks,edge);
            });
        }
        textures.push_back(id);
        uploaded.emplace(key, id);
        return id;
    };
    std::vector<gfx::Material> materials;
    materials.reserve(asset.materials.size());
    textures.reserve(asset.images.size() * 2);
    for (const auto &source : asset.materials) {
        auto material = source.material;
        material.albedoTexture = texture(source.albedo,true,
            material.alphaMode==gfx::AlphaMode::Opaque?Format::BC7:Format::None);
        material.normalTexture = texture(source.normal,false,Format::BC5Normal);
        material.ormTexture = texture(source.orm, false);
        material.emissiveTexture = texture(source.emissive, true);
        materials.push_back(material);
    }
    return materials;
}
} // namespace
Image loadImage(const std::filesystem::path &p) {
    return decode(readAssetFile(p));
}
Image decodeImage(std::span<const unsigned char> bytes) {
    return decode(bytes);
}
HdrImage loadHdr(const std::filesystem::path &p) {
    auto data = readAssetFile(p);
    int w, h, n;
    // readAssetFile limits this buffer to 128 MiB.
    float *image = stbi_loadf_from_memory(data.data(), static_cast<int>(data.size()), &w, &h, &n, 3);
    if (!image)
        throw std::runtime_error("cannot decode HDR image");
    if (size_t(w) * h * 3 > 64 * 1024 * 1024) {
        stbi_image_free(image);
        throw std::runtime_error("HDR image too large");
    }
    HdrImage result{w, h, {image, image + size_t(w) * h * 3}};
    stbi_image_free(image);
    return result;
}
SceneAsset loadGltf(const std::filesystem::path &path, const std::filesystem::path &allowedRoot) {
    return loadGltf(path, allowedRoot, MeshStorage::Expanded);
}
SceneAsset loadGltf(const std::filesystem::path &path, const std::filesystem::path &allowedRoot,
                    MeshStorage storage) {
    return loadGltf(path, allowedRoot, storage, GltfBudget::Standard);
}
SceneAsset loadGltf(const std::filesystem::path &path, const std::filesystem::path &allowedRoot,
                    MeshStorage storage, GltfBudget budget) {
    auto root = allowedRoot.empty() ? std::filesystem::absolute(path).parent_path()
                                    : std::filesystem::absolute(allowedRoot);
    auto full = safePath(std::filesystem::absolute(path), root);
    cgltf_options options{};
    options.file.user_data = &root;
    options.file.read = [](const cgltf_memory_options *, const cgltf_file_options *file, const char *name,
                           cgltf_size *size, void **data) -> cgltf_result {
        try {
            auto bytes = readAssetFile(safePath(jsd::utf8_path(name), *static_cast<std::filesystem::path *>(file->user_data)));
            size_t n = *size ? *size : bytes.size();
            if (n > bytes.size())
                return cgltf_result_data_too_short;
            *data = std::malloc(n);
            if (!*data)
                return cgltf_result_out_of_memory;
            std::memcpy(*data, bytes.data(), n);
            *size = n;
            return cgltf_result_success;
        } catch (...) {
            return cgltf_result_io_error;
        }
    };
    options.file.release = [](const cgltf_memory_options *, const cgltf_file_options *, void *data,
                              cgltf_size) { std::free(data); };
    // cgltf uses UTF-8 strings; filesystem paths are UTF-16 on Windows.
    const auto utf8 = full.u8string();
    const std::string gltfPath(utf8.begin(), utf8.end());
    // Only the main binary gets the larger budget. External buffers and
    // image references still go through readAssetFile with the default bound.
    const bool large = budget == GltfBudget::LargeIndexedGlb;
    if (large && (storage != MeshStorage::Indexed || full.extension() != ".glb"))
        throw std::invalid_argument("Large model budget requires an indexed .glb");
    if (large) options.type = cgltf_file_type_glb;
    const auto encoded=readAssetFile(full, large ? largeGlbBytes : defaultAssetBytes);
    cgltf_data *raw = nullptr;
    if (cgltf_parse(&options, encoded.data(), encoded.size(), &raw) != cgltf_result_success)
        throw std::runtime_error("cannot parse glTF");
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> guard(raw, cgltf_free);
    if (cgltf_load_buffers(&options, raw, gltfPath.c_str()) != cgltf_result_success ||
        cgltf_validate(raw) != cgltf_result_success)
        throw std::runtime_error("invalid glTF buffers/accessors");
    if (raw->nodes_count > 100000 || raw->meshes_count > 10000 || raw->images_count > 1024)
        throw std::runtime_error("glTF limits exceeded");
    SceneAsset out;
    // Accessors may reuse a buffer many times. Bound the total decoded
    // geometry before reserving any new primitive, independently of file size.
    std::size_t remainingGeometry = std::size_t{2} * 1024u * 1024u * 1024u;
    out.images.resize(raw->images_count);
    for (size_t i = 0; i < raw->images_count; ++i) {
        RigidUpload::checkpoint();
        if (large && i+1<raw->images_count) {
            // At most one map per lane per batch. Each decode has the usual
            // validation and its own output. All workers finish before the
            // cgltf buffer can be released or a cancellation can unwind it.
            std::array<std::span<const unsigned char>,3> batch;
            size_t count=0;
            while (count<batch.size() && i+count<raw->images_count) {
                batch[count]=batchImage(raw->images[i+count]);
                if (batch[count].empty()) break;
                ++count;
            }
            if (count>=2) {
                if (auto* pool=rigidTextureHelpers()) {
                    count=std::min<size_t>(count,pool->count()+1u);
                    pool->parallelFor(count,1,[&](size_t lo,size_t hi) {
                        for (auto j=lo;j<hi;++j) out.images[i+j]=decode(batch[j]);
                    });
                    RigidUpload::checkpoint();
                    i+=count-1;
                    continue;
                }
            }
        }
        auto &image = raw->images[i];
        std::vector<unsigned char> data;
        if (image.uri) {
            std::string uri = image.uri;
            if (uri.starts_with("data:")) {
                auto comma = uri.find(',');
                if (comma == std::string::npos || uri.substr(0, comma).find(";base64") == std::string::npos)
                    throw std::runtime_error("embedded images must use base64");
                data = base64(uri.substr(comma + 1));
            } else
                data = readAssetFile(safePath(full.parent_path() / jsd::utf8_path(uri), root));
        } else if (image.buffer_view) {
            auto *p = cgltf_buffer_view_data(image.buffer_view);
            if (!p)
                throw std::runtime_error("missing image data");
            // The encoded GLB and cgltf buffers outlive this synchronous decode.
            out.images[i]=decode({p, image.buffer_view->size});
            continue;
        } else
            throw std::runtime_error("empty glTF image");
        out.images[i]=decode(data);
    }
    auto imageIndex = [&](const cgltf_texture_view &v) {
        return v.texture && v.texture->image ? int(v.texture->image - raw->images) : -1;
    };
    for (size_t i = 0; i < raw->materials_count; i++) {
        auto &m = raw->materials[i];
        AssetMaterial material;
        if (m.name)
            material.name = m.name;
        auto &p = m.pbr_metallic_roughness;
        material.material.albedo = {p.base_color_factor[0], p.base_color_factor[1], p.base_color_factor[2],
                                    p.base_color_factor[3]};
        material.material.roughness = p.roughness_factor;
        material.material.metallic = p.metallic_factor;
        material.material.emissive = {m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2], 1};
        if (m.has_emissive_strength) {
            material.material.emissive.r *= m.emissive_strength.emissive_strength;
            material.material.emissive.g *= m.emissive_strength.emissive_strength;
            material.material.emissive.b *= m.emissive_strength.emissive_strength;
        }
        if (m.has_clearcoat) {
            material.material.clearcoat = m.clearcoat.clearcoat_factor;
            material.material.clearcoatRoughness = m.clearcoat.clearcoat_roughness_factor;
        }
        material.material.normalScale = m.normal_texture.scale;
        material.material.alphaCutoff = m.alpha_cutoff;
        material.material.alphaMode = m.alpha_mode == cgltf_alpha_mode_blend  ? gfx::AlphaMode::Blend
                                      : m.alpha_mode == cgltf_alpha_mode_mask ? gfx::AlphaMode::Mask
                                                                              : gfx::AlphaMode::Opaque;
        material.material.doubleSided = m.double_sided;
        // The renderer models thin dielectric transmission as a blended pane.
        // Textured transmission keeps the material's authored alpha fallback.
        if (m.has_transmission && m.transmission.transmission_factor > 0 &&
            !m.transmission.transmission_texture.texture) {
            material.material.alphaMode = gfx::AlphaMode::Blend;
            material.material.albedo.a *= 1.f - m.transmission.transmission_factor;
            material.material.glassIOR = m.has_ior ? m.ior.ior : 1.5f;
            material.material.glassThickness = m.has_volume ? m.volume.thickness_factor : .004f;
            material.material.castShadow = false;
        }
        material.albedo = imageIndex(p.base_color_texture);
        material.normal = imageIndex(m.normal_texture);
        material.orm = imageIndex(p.metallic_roughness_texture);
        material.emissive = imageIndex(m.emissive_texture);
        out.materials.push_back(material);
    }
    std::vector<std::vector<int>> meshIndices(raw->meshes_count);
    for (size_t mi = 0; mi < raw->meshes_count; mi++)
        for (size_t pi = 0; pi < raw->meshes[mi].primitives_count; pi++) {
            RigidUpload::checkpoint();
            auto &p = raw->meshes[mi].primitives[pi];
            if (p.type != cgltf_primitive_type_triangles || p.has_draco_mesh_compression)
                throw std::runtime_error("requires uncompressed triangle glTF primitives");
            const cgltf_accessor *position = nullptr, *normal = nullptr, *uv = nullptr, *color = nullptr,
                                 *joints = nullptr, *weights = nullptr;
            for (size_t ai = 0; ai < p.attributes_count; ai++) {
                auto &a = p.attributes[ai];
                if (a.type == cgltf_attribute_type_position)
                    position = a.data;
                if (a.type == cgltf_attribute_type_normal)
                    normal = a.data;
                if (a.type == cgltf_attribute_type_texcoord && a.index == 0)
                    uv = a.data;
                if (a.type == cgltf_attribute_type_color && a.index == 0)
                    color = a.data;
                if (a.type == cgltf_attribute_type_joints && a.index == 0)
                    joints = a.data;
                if (a.type == cgltf_attribute_type_weights && a.index == 0)
                    weights = a.data;
            }
            if (!position)
                throw std::runtime_error("glTF mesh has no position");
            size_t count = p.indices ? p.indices->count : position->count;
            const bool indexed = storage == MeshStorage::Indexed && p.indices && normal;
            const bool detailed = large && indexed;
            if (count % 3 || count > (detailed ? 36000000u : 3000000u))
                throw std::runtime_error("invalid triangle budget");
            MeshAsset mesh;
            mesh.material = p.material ? int(p.material - raw->materials) : -1;
            const size_t vertexCount = indexed ? position->count : count;
            if (indexed && vertexCount > (detailed ? 8000000u : 1000000u))
                throw std::runtime_error("invalid indexed vertex budget");
            if (large) {
                const auto bytes = vertexCount * (sizeof(gfx::Vertex) +
                    (joints && weights ? sizeof(SkinWeight) : 0u)) + (indexed ? count*sizeof(unsigned) : 0u);
                if (bytes > remainingGeometry)
                    throw std::length_error("Decoded vehicle geometry exceeds 2 GiB");
                remainingGeometry -= bytes;
            }
            mesh.vertices.reserve(vertexCount);
            if (indexed) {
                mesh.indices.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    if ((i & 262143u)==0) RigidUpload::checkpoint();
                    const auto index = cgltf_accessor_read_index(p.indices, i);
                    if (index >= vertexCount)
                        throw std::runtime_error("mesh index outside position accessor");
                    mesh.indices.push_back(static_cast<unsigned>(index));
                }
            }
            for (size_t i = 0; i < vertexCount; i++) {
                if ((i & 65535u)==0) RigidUpload::checkpoint();
                size_t index = p.indices && !indexed ? cgltf_accessor_read_index(p.indices, i) : i;
                float v[4] = {0, 0, 0, 1};
                if (!cgltf_accessor_read_float(position, index, v, 3))
                    throw std::runtime_error("invalid position accessor");
                gfx::Vertex vertex;
                vertex.p = {v[0], v[1], v[2]};
                if (normal) {
                    cgltf_accessor_read_float(normal, index, v, 3);
                    vertex.n = {v[0], v[1], v[2]};
                }
                if (uv) {
                    cgltf_accessor_read_float(uv, index, v, 2);
                    vertex.u = v[0];
                    vertex.v = v[1];
                }
                if (color) {
                    v[3] = 1;
                    cgltf_accessor_read_float(color, index, v, cgltf_num_components(color->type));
                    vertex.c = {v[0], v[1], v[2], v[3]};
                }
                mesh.vertices.push_back(vertex);
                if (joints && weights) {
                    cgltf_uint indices[4]{};
                    cgltf_accessor_read_uint(joints, index, indices, 4);
                    cgltf_accessor_read_float(weights, index, v, 4);
                    SkinWeight weight;
                    float total = v[0] + v[1] + v[2] + v[3];
                    for (int k = 0; k < 4; k++) {
                        weight.joints[k] = indices[k];
                        weight.weights[k] = total > 0 ? v[k] / total : float(k == 0);
                    }
                    mesh.weights.push_back(weight);
                }
            }
            if (!normal)
                for (size_t i = 0; i < count; i += 3) {
                    V3 n = rf::normalized(rf::cross(mesh.vertices[i + 1].p - mesh.vertices[i].p,
                                                    mesh.vertices[i + 2].p - mesh.vertices[i].p));
                    for (int j = 0; j < 3; j++)
                        mesh.vertices[i + j].n = n;
                }
            if (out.meshes.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max()))
                throw std::length_error("glTF mesh index limit reached");
            meshIndices[mi].push_back(static_cast<int>(out.meshes.size()));
            out.meshes.push_back(std::move(mesh));
        }
    // A definition is a resource, not an emitter until a scene node references it.
    const auto *active = raw->scene ? raw->scene : raw->scenes_count ? raw->scenes : nullptr;
    std::vector<bool> live(raw->nodes_count, !active);
    if (active && raw->lights_count) {
        std::vector<const cgltf_node*> stack;
        for (size_t i=0; i<active->nodes_count; ++i) stack.push_back(active->nodes[i]);
        while (!stack.empty()) {
            auto *node=stack.back();
            stack.pop_back();
            auto index=size_t(node-raw->nodes);
            if (live.at(index)) continue;
            live[index]=true;
            for (size_t i=0; i<node->children_count; ++i) stack.push_back(node->children[i]);
        }
    }
    for (size_t i = 0; i < raw->nodes_count; i++) {
        auto &n = raw->nodes[i];
        AssetNode node;
        if (n.light && live[i]) {
            auto &k = *n.light;
            gfx::Light l;
            switch (k.type) {
            case cgltf_light_type_spot: l.type=gfx::LightType::Spot; break;
            case cgltf_light_type_point: l.type=gfx::LightType::Point; break;
            case cgltf_light_type_directional: l.type=gfx::LightType::Directional; break;
            default: throw std::runtime_error("Invalid KHR_lights_punctual type");
            }
            l.falloff=gfx::LightFalloff::Punctual;
            l.position={};
            l.direction={0,0,-1};
            l.color={k.color[0], k.color[1], k.color[2], 1.f};
            l.intensity=k.intensity;
            l.radius=l.type==gfx::LightType::Directional ? 0.f : k.range;
            if (l.type==gfx::LightType::Spot) {
                l.innerCone=k.spot_inner_cone_angle;
                l.outerCone=k.spot_outer_cone_angle;
            }
            if (n.extras.data && l.type!=gfx::LightType::Directional) {
                using Json=nlohmann::json;
                const auto extras=Json::parse(n.extras.data,nullptr,false);
                const auto& meta=extras.is_object() && extras.contains("vehicleLight") ?
                    extras.at("vehicleLight"):extras;
                // Optional node-local LED aperture. A missing or malformed pair
                // leaves the original KHR source intact, including its beam profile.
                const auto halfAxis=[&](const char* key) -> rf::V3 {
                    const auto v=meta.find(key);
                    if (v==meta.end() || !v->is_array() || v->size()!=3 ||
                        !std::all_of(v->begin(),v->end(),[](const auto& c){return c.is_number();})) return {};
                    const rf::V3 a{v->at(0).get<float>(),v->at(1).get<float>(),v->at(2).get<float>()};
                    return std::isfinite(rf::length(a))?a:rf::V3{};
                };
                const auto u=halfAxis("sourceSpan"),v=halfAxis("sourceCrossSpan");
                if (rf::length(u)>0.f && rf::length(v)>0.f &&
                    rf::length(rf::cross(u,v))>1.e-5f*rf::length(u)*rf::length(v)) {
                    l.sourceSpan=u;
                    l.sourceCrossSpan=v;
                }
            }
            l.contactShadowReach=0.f;
            l.stableDirectLighting=true;
            gfx::validatePunctual(l);
            out.lights.push_back({i, l, k.name ? k.name : "", n.extras.data ? n.extras.data : ""});
        }
        if (n.name)
            node.name = n.name;
        node.parent = n.parent ? int(n.parent - raw->nodes) : -1;
        node.skin = n.skin ? int(n.skin - raw->skins) : -1;
        node.translation = {n.translation[0], n.translation[1], n.translation[2]};
        node.scale = {n.scale[0], n.scale[1], n.scale[2]};
        node.rotation = {n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]};
        node.matrixTransform = n.has_matrix;
        cgltf_node_transform_local(&n, node.local.m.data());
        if (n.mesh)
            node.meshes = meshIndices.at(n.mesh - raw->meshes);
        out.nodes.push_back(node);
    }
    for (size_t i = 0; i < raw->skins_count; i++) {
        auto &s = raw->skins[i];
        AssetSkin skin;
        for (size_t j = 0; j < s.joints_count; j++) {
            skin.joints.push_back(static_cast<int>(s.joints[j] - raw->nodes));
            Mat4 m = Mat4::identity();
            if (s.inverse_bind_matrices &&
                !cgltf_accessor_read_float(s.inverse_bind_matrices, j, m.m.data(), 16))
                throw std::runtime_error("invalid bind matrices");
            skin.inverseBind.push_back(m);
        }
        out.skins.push_back(std::move(skin));
    }
    for (size_t i = 0; i < raw->animations_count; i++) {
        auto &a = raw->animations[i];
        AnimationClip clip;
        clip.name = a.name ? a.name : "animation";
        for (size_t j = 0; j < a.channels_count; j++) {
            auto &c = a.channels[j];
            if (!c.target_node || c.target_path == cgltf_animation_path_type_weights)
                continue;
            auto &s = *c.sampler;
            AnimationTrack track;
            track.node = static_cast<int>(c.target_node - raw->nodes);
            track.property = c.target_path == cgltf_animation_path_type_translation
                                 ? TrackProperty::Translation
                             : c.target_path == cgltf_animation_path_type_rotation ? TrackProperty::Rotation
                                                                                   : TrackProperty::Scale;
            track.interpolation = s.interpolation == cgltf_interpolation_type_step ? Interpolation::Step
                                  : s.interpolation == cgltf_interpolation_type_cubic_spline
                                      ? Interpolation::Cubic
                                      : Interpolation::Linear;
            for (size_t k = 0; k < s.input->count; k++) {
                float t;
                cgltf_accessor_read_float(s.input, k, &t, 1);
                if (!std::isfinite(t) || (k && t <= track.times.back()))
                    throw std::runtime_error("invalid animation times");
                track.times.push_back(t);
                clip.duration = std::max(clip.duration, t);
            }
            for (size_t k = 0; k < s.output->count; k++) {
                std::array<float, 4> v{0, 0, 0, 1};
                cgltf_accessor_read_float(s.output, k, v.data(),
                                          track.property == TrackProperty::Rotation ? 4 : 3);
                track.values.push_back(v);
            }
            if (track.values.size() !=
                track.times.size() * (track.interpolation == Interpolation::Cubic ? 3 : 1))
                throw std::runtime_error("invalid animation track");
            clip.tracks.push_back(std::move(track));
        }
        out.animations.push_back(std::move(clip));
    }
    return out;
}
std::vector<Mat4> sampleAnimation(const SceneAsset &a, int clipIndex, float seconds, bool loop) {
    std::vector<V3> positions, scales;
    std::vector<Quat> rotations;
    for (auto &n : a.nodes) {
        positions.push_back(n.translation);
        scales.push_back(n.scale);
        rotations.push_back(n.rotation);
    }
    std::vector<bool> animated(a.nodes.size());
    if (clipIndex >= 0) {
        auto &clip = a.animations.at(clipIndex);
        float t = loop && clip.duration > 0 ? std::fmod(std::max(0.f, seconds), clip.duration)
                                            : rf::clamp(seconds, 0, clip.duration);
        for (auto &track : clip.tracks) {
            if (track.times.empty())
                continue;
            size_t b = std::upper_bound(track.times.begin(), track.times.end(), t) - track.times.begin();
            size_t i = b ? b - 1 : 0, j = std::min(i + 1, track.times.size() - 1);
            float dt = track.times[j] - track.times[i], u = dt > 0 ? rf::clamp((t - track.times[i]) / dt) : 0;
            auto A = track.values[track.interpolation == Interpolation::Cubic ? i * 3 + 1 : i],
                 B = track.values[track.interpolation == Interpolation::Cubic ? j * 3 + 1 : j], value = A;
            if (track.interpolation == Interpolation::Cubic) {
                for (int k = 0; k < 4; k++)
                    value[k] = (2 * u * u * u - 3 * u * u + 1) * A[k] +
                               (u * u * u - 2 * u * u + u) * dt * track.values[i * 3 + 2][k] +
                               (-2 * u * u * u + 3 * u * u) * B[k] +
                               (u * u * u - u * u) * dt * track.values[j * 3][k];
            } else if (track.interpolation == Interpolation::Linear) {
                for (int k = 0; k < 4; k++)
                    value[k] = rf::mix(A[k], B[k], u);
                if (track.property == TrackProperty::Rotation) {
                    auto q = rf::slerp({A[0], A[1], A[2], A[3]}, {B[0], B[1], B[2], B[3]}, u);
                    value = {q.x, q.y, q.z, q.w};
                }
            }
            if (track.property == TrackProperty::Translation)
                positions[track.node] = {value[0], value[1], value[2]};
            else if (track.property == TrackProperty::Scale)
                scales[track.node] = {value[0], value[1], value[2]};
            else
                rotations[track.node] = rf::normalize({value[0], value[1], value[2], value[3]});
            animated[track.node] = true;
        }
    }
    std::vector<Mat4> local;
    for (size_t i = 0; i < a.nodes.size(); i++)
        local.push_back(a.nodes[i].matrixTransform && !animated[i]
                            ? a.nodes[i].local
                            : rf::compose(positions[i], rotations[i], scales[i]));
    return worldMatrices(a, std::move(local));
}
std::vector<gfx::Vertex> skinMesh(const MeshAsset &m, std::span<const Mat4> palette) {
    if (m.weights.size() != m.vertices.size())
        throw std::invalid_argument("missing skin weights");
    std::vector<Mat4> normalMatrices;
    for (auto &matrix : palette)
        normalMatrices.push_back(rf::inverse(matrix));
    auto result = m.vertices;
    for (size_t i = 0; i < result.size(); i++) {
        V3 position{}, normal{};
        for (int k = 0; k < 4; k++) {
            auto &w = m.weights[i];
            if (w.weights[k] == 0)
                continue;
            if (w.joints[k] >= palette.size())
                throw std::invalid_argument("skin joint outside palette");
            position += rf::transformPoint(palette[w.joints[k]], m.vertices[i].p) * w.weights[k];
            auto &nm = normalMatrices[w.joints[k]].m;
            auto n = m.vertices[i].n;
            normal += V3{nm[0] * n.x + nm[1] * n.y + nm[2] * n.z, nm[4] * n.x + nm[5] * n.y + nm[6] * n.z,
                         nm[8] * n.x + nm[9] * n.y + nm[10] * n.z} *
                      w.weights[k];
        }
        result[i].p = position;
        result[i].n = rf::normalized(normal);
    }
    return result;
}
GpuScene::GpuScene(gfx::Renderer &r, SceneAsset a) : asset(std::move(a)), renderer(&r) {
    try {
        // Animated meshes use the dynamic triangle-stream update path.
        for (auto &mesh : asset.meshes) {
            if (mesh.indices.empty())
                continue;
            std::vector<gfx::Vertex> vertices;
            std::vector<SkinWeight> weights;
            vertices.reserve(mesh.indices.size());
            if (!mesh.weights.empty())
                weights.reserve(mesh.indices.size());
            for (const auto index : mesh.indices) {
                vertices.push_back(mesh.vertices.at(index));
                if (!mesh.weights.empty())
                    weights.push_back(mesh.weights.at(index));
            }
            mesh.vertices = std::move(vertices);
            mesh.weights = std::move(weights);
            mesh.indices.clear();
        }
        materials = uploadMaterials(r, asset, textures);
        for (size_t node = 0; node < asset.nodes.size(); node++)
            for (auto mesh : asset.nodes[node].meshes) {
                auto id = r.createMesh(asset.meshes.at(mesh).vertices);
                meshes.push_back(id);
                records.push_back({int(node), mesh, id});
            }
    } catch (...) {
        for (auto id : meshes)
            r.destroyMesh(id);
        for (auto id : textures)
            r.destroyTexture(id);
        throw;
    }
}
GpuScene::~GpuScene() {
    for (auto m : meshes)
        renderer->destroyMesh(m);
    for (auto t : textures)
        renderer->destroyTexture(t);
}
void GpuScene::draw(float seconds, int animation, const Mat4 &root, uint64_t idBase) {
    auto pose = sampleAnimation(asset, animation, seconds);
    for (const auto& source : asset.lights) {
        if (source.light.intensity<=0.f) continue;
        auto light=gfx::transformPunctual(source.light,root*pose.at(source.node));
        light.shadowId=idBase ? idBase+source.node+1 : 0;
        renderer->light(light);
    }
    for (auto &record : records) {
        auto &node = asset.nodes[record.node];
        auto &m = asset.meshes[record.mesh];
        if (node.skin >= 0 && !m.weights.empty()) {
            auto &s = asset.skins.at(node.skin);
            std::vector<Mat4> palette;
            auto inv = rf::inverse(pose[record.node]);
            for (size_t j = 0; j < s.joints.size(); j++)
                palette.push_back(inv * pose.at(s.joints[j]) * s.inverseBind[j]);
            renderer->updateMesh(record.gpu, skinMesh(m, palette));
        }
        gfx::Draw draw;
        draw.mesh = record.gpu;
        draw.material = m.material >= 0 ? materials.at(m.material) : gfx::Material{};
        draw.material.temporalReactive = node.skin >= 0;
        draw.objectId = idBase + record.node * 1000 + record.mesh;
        draw.modelMatrix = root * pose[record.node];
        renderer->submit(draw);
    }
}
GpuRigidModel::GpuRigidModel(gfx::Renderer &r, const std::filesystem::path &path,
                             const std::filesystem::path &allowedRoot)
    : GpuRigidModel(r,path,allowedRoot,{}) {}
GpuRigidModel::GpuRigidModel(gfx::Renderer &r,const std::filesystem::path &path,
                             const std::filesystem::path &allowedRoot,std::string_view deferredNodePrefix)
    : GpuRigidModel(r,loadGltf(path,allowedRoot,MeshStorage::Indexed),deferredNodePrefix) {}
GpuRigidModel::GpuRigidModel(gfx::Renderer &r,SceneAsset asset,std::string_view deferredNodePrefix,
                             RigidTextureStorage textureStorage)
    : renderer(r) {
    if (!asset.skins.empty() || !asset.animations.empty())
        throw std::invalid_argument("Rigid glTF models require unskinned, unanimated nodes");
    const auto pose = sampleAnimation(asset, -1, 0.f);
    for (const auto& source : asset.lights)
        lights_.push_back(gfx::transformPunctual(source.light,pose.at(source.node)));
    struct MeshRange { std::size_t first = 0, count = 0; };
    std::vector<MeshRange> ranges(asset.meshes.size());
    meshes.reserve(asset.meshes.size());
    std::vector<bool> deferred(asset.meshes.size(),!deferredNodePrefix.empty());
    for (const auto& node:asset.nodes)
        if (!node.name.starts_with(deferredNodePrefix))
            for (const auto meshIndex:node.meshes) deferred.at(meshIndex)=false;
    try {
        const auto materials = uploadMaterials(renderer,asset,textures,textureStorage);
        asset.images.clear(); // Renderer now owns the texture data. Release CPU pixels before remapping.
        for (size_t i = 0; i < asset.nodes.size(); ++i) {
            for (const auto meshIndex : asset.nodes[i].meshes) {
                auto &source = asset.meshes.at(meshIndex);
                auto &range = ranges.at(meshIndex);
                if (!range.count) {
                    range.first = meshes.size();
                    const bool staged = deferred.at(meshIndex);
                    // Native, already-calibrated GLBs can also exceed the
                    // immediate renderer's per-draw vertex or index limits.
                    const bool splitResident = !source.indices.empty() &&
                        (source.vertices.size() > 1000000u || source.indices.size() > 3000000u);
                    const bool splitPreview = RigidUpload::active() &&
                        source.vertices.size()*sizeof(gfx::Vertex)+source.indices.size()*sizeof(unsigned)>
                            detail::rigidBatchBytes;
                    if (staged || splitResident || splitPreview) {
                        detail::stageRigidTriangles(source, [&](std::vector<gfx::Vertex>&& vertices,
                                                                std::vector<unsigned>&& indices) {
                            // Reserve the ownership slot before creating the GPU handle.
                            auto& handle = meshes.emplace_back();
                            RigidUpload::run([&] {
                                if (!staged)
                                    handle = indices.empty() ? renderer.createMesh(vertices)
                                        : renderer.createIndexedMesh(vertices, indices);
                                else
                                    handle = indices.empty() ? renderer.stageMesh(std::move(vertices))
                                        : renderer.stageIndexedMesh(std::move(vertices), std::move(indices));
                            }, staged ? RigidUpload::Kind::Stage : RigidUpload::Kind::Create);
                        });
                    } else {
                        auto& handle = meshes.emplace_back();
                        RigidUpload::run([&] {
                            handle = source.indices.empty() ? renderer.createMesh(source.vertices)
                                : renderer.createIndexedMesh(source.vertices, source.indices);
                        });
                    }
                    range.count = meshes.size() - range.first;
                    // Large split inputs are no longer needed, even for instanced nodes.
                    source.vertices = std::vector<gfx::Vertex>{};
                    source.indices = std::vector<unsigned>{};
                }
                const auto material = source.material;
                for (std::size_t batch = 0; batch < range.count; ++batch)
                    parts_.push_back({asset.nodes[i].name,
                                      material < 0 ? std::string{} : asset.materials.at(material).name,
                                      meshes[range.first + batch],
                                      material < 0 ? gfx::Material{} : materials.at(material), pose[i], batch != 0});
            }
        }
    } catch (...) {
        release();
        throw;
    }
}
void GpuRigidModel::drawLights(const Mat4& root,uint64_t idBase) const {
    for (size_t i=0; i<lights_.size(); ++i) {
        if (lights_[i].intensity<=0.f) continue;
        auto light=gfx::transformPunctual(lights_[i],root);
        light.shadowId=idBase ? idBase+i+1 : 0;
        renderer.light(light);
    }
}
void GpuRigidModel::requestTextures(int edgePixels,float distanceMetres) {
    for (const auto texture:textures) renderer.requestTexture(texture,edgePixels,distanceMetres);
}
void GpuRigidModel::release() {
    for (auto mesh : meshes)
        if (mesh.value)
            RigidUpload::run([&]{ renderer.destroyMesh(mesh); },RigidUpload::Kind::Release);
    for (auto texture : textures)
        RigidUpload::run([&]{ renderer.destroyTexture(texture); },RigidUpload::Kind::Release);
}
GpuRigidModel::~GpuRigidModel() {
    release();
}
} // namespace jsd
