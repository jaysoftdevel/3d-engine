#pragma once
#include <frontier/renderer.hpp>
#include "shader_pack.hpp"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>
#include "session_cache_file.hpp"

namespace rf::gfx::detail {

// Staging is immutable. The upload queue only borrows a view until the next
// read. A renderer owns its archive and reads it on its upload thread.
class MeshArchive {
    using File=std::shared_ptr<std::FILE>;
    File current_;
    std::size_t end_{},remaining_,chunkBytes_;
    bool disabled_{};
    std::vector<unsigned char> raw_,packed_;
    std::size_t stored_{},original_{};
    std::vector<Vertex> vertices_;
    std::vector<unsigned> indices_;
    static_assert(std::is_trivially_copyable_v<Vertex>);
public:
    struct Ref {
        File file;
        unsigned offset{},vertexCount{},indexCount{},stored{};
        std::size_t bytes() const noexcept { return vertexCount*sizeof(Vertex)+indexCount*sizeof(unsigned); }
    };
    struct View { std::span<const Vertex> vertices; std::span<const unsigned> indices; };
    explicit MeshArchive(std::size_t ram=128u<<20,std::size_t chunk=128u<<20)
        : remaining_(ram),chunkBytes_(std::min<std::size_t>(chunk,128u<<20)) {}

    ~MeshArchive() {
        if (original_) std::fprintf(stderr,"JSD staged mesh cache: %.1f MiB encoded from %.1f MiB of uploads.\n",
            double(stored_)/1048576.,double(original_)/1048576.);
    }

    Ref stage(std::vector<Vertex>& vertices,std::vector<unsigned>& indices) {
        const auto bytes=vertices.size()*sizeof(Vertex)+indices.size()*sizeof(unsigned);
        const auto allocated=vertices.capacity()*sizeof(Vertex)+indices.capacity()*sizeof(unsigned);
        if (allocated<=remaining_) { remaining_-=allocated; return {}; }
        if (disabled_ || !bytes) return {};
        // The shader cache codec is byte-exact and already ships on both
        // platforms. Skip its lookup table for tiny or incompressible data.
        raw_.resize(bytes);
        const auto split=vertices.size()*sizeof(Vertex);
        std::memcpy(raw_.data(),vertices.data(),split);
        if (!indices.empty()) std::memcpy(raw_.data()+split,indices.data(),bytes-split);
        if (bytes>=2048u) packed_=packShader(raw_);
        else packed_.clear();
        const auto& payload=!packed_.empty() && packed_.size()<bytes?packed_:raw_;
        const auto size=payload.size();
        if (!current_ || end_+size>chunkBytes_) {
            current_=sessionCacheFile();
            end_=0;
        }
        // Reads and staging can interleave as new city districts are built.
        auto* f=current_.get();
        if (!f || std::fseek(f,static_cast<long>(end_),SEEK_SET)!=0 ||
            std::fwrite(payload.data(),1,size,f)!=size) {
            std::fputs("JSD: temporary mesh storage unavailable, keeping new meshes in RAM.\n",stderr);
            disabled_=true;
            return {};
        }
        Ref ref{current_,static_cast<unsigned>(end_),static_cast<unsigned>(vertices.size()),
                static_cast<unsigned>(indices.size()),static_cast<unsigned>(size)};
        end_+=size;
        stored_+=size;
        original_+=bytes;
        std::vector<Vertex>().swap(vertices);
        std::vector<unsigned>().swap(indices);
        return ref;
    }
    View read(const Ref& ref,std::span<const Vertex> vertices,std::span<const unsigned> indices) {
        if (!ref.file) return {vertices,indices};
        auto* f=ref.file.get();
        vertices_.resize(ref.vertexCount);
        indices_.resize(ref.indexCount);
        raw_.resize(ref.bytes());
        auto& payload=ref.stored==ref.bytes()?raw_:packed_;
        payload.resize(ref.stored);
        if (std::fseek(f,static_cast<long>(ref.offset),SEEK_SET)!=0 ||
            std::fread(payload.data(),1,ref.stored,f)!=ref.stored ||
            (ref.stored!=ref.bytes() && !unpackShader(payload,raw_)))
            throw std::runtime_error("Cannot read staged geometry from temporary storage");
        const auto split=ref.vertexCount*sizeof(Vertex);
        std::memcpy(vertices_.data(),raw_.data(),split);
        if (ref.indexCount) std::memcpy(indices_.data(),raw_.data()+split,ref.bytes()-split);
        return {vertices_,indices_};
    }
};
}
