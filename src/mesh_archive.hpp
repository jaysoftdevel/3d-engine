#pragma once
#include <frontier/renderer.hpp>
#include "shader_pack.hpp"
#include <atomic>
#include <condition_variable>
#include <exception>
#include <map>
#include <mutex>
#include <thread>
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
// read. Only the renderer owns the index and upload views. The worker
// receives immutable chunk references, never pointers into the scene.
class MeshArchive {
    using File=std::shared_ptr<std::FILE>;
    File current_;
    std::size_t end_{},remaining_,chunkBytes_;
    bool disabled_{};
    std::vector<unsigned char> raw_,packed_;
    std::size_t stored_{},original_{};
    struct Decoded {
        std::vector<Vertex> vertices;
        std::vector<unsigned> indices;
    } uploaded_;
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
        if (worker_.joinable()) {
            {
                std::lock_guard lock(queueMutex_);
                stopping_=true;
            }
            wake_.notify_one();
            worker_.join(); // Finish at most the current read, not the forecast.
        }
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
        std::lock_guard lock(fileMutex_);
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
private:
    struct Request {
        explicit Request(const Ref& source) : ref(source) {}
        Ref ref;
        Decoded data;
        std::exception_ptr error;
        std::atomic<bool> complete{};
        std::uint64_t stamp{};
    };
    using Key=std::pair<std::uintptr_t,unsigned>;
    static Key key(const Ref& ref) { return {reinterpret_cast<std::uintptr_t>(ref.file.get()),ref.offset}; }
    using Job=std::shared_ptr<Request>;
    std::map<Key,Job> prepared_;
    std::uint64_t stamp_{};
    std::mutex fileMutex_,queueMutex_;
    std::condition_variable wake_;
    std::vector<Job> batch_,queue_;
    std::size_t next_{};
    bool stopping_{};
    std::thread worker_;

    void decode(const Ref& ref,Decoded& output,std::vector<unsigned char>& raw,std::vector<unsigned char>& packed) {
        auto* f=ref.file.get();
        raw.resize(ref.bytes());
        auto& payload=ref.stored==ref.bytes()?raw:packed;
        payload.resize(ref.stored);
        {
            // The archive uses a shared file cursor. Never hold it while
            // allocating memory, decompressing, issuing uploads or waiting.
            std::lock_guard lock(fileMutex_);
            if (std::fseek(f,static_cast<long>(ref.offset),SEEK_SET)!=0 ||
                std::fread(payload.data(),1,ref.stored,f)!=ref.stored)
                throw std::runtime_error("Cannot read staged geometry from temporary storage");
        }
        if (ref.stored!=ref.bytes() && !unpackShader(payload,raw))
            throw std::runtime_error("Cannot decode staged geometry from temporary storage");
        output.vertices.resize(ref.vertexCount);
        output.indices.resize(ref.indexCount);
        const auto split=ref.vertexCount*sizeof(Vertex);
        std::memcpy(output.vertices.data(),raw.data(),split);
        if (ref.indexCount) std::memcpy(output.indices.data(),raw.data()+split,ref.bytes()-split);
    }
    void run() {
        std::vector<unsigned char> raw,packed;
        for (;;) {
            Job job;
            {
                std::unique_lock lock(queueMutex_);
                wake_.wait(lock,[&] { return stopping_ || next_<queue_.size(); });
                if (stopping_) return;
                job=std::move(queue_[next_++]);
            }
            // A camera turn may have queued the active item again.
            if (job->complete.load(std::memory_order_relaxed)) continue;
            try { decode(job->ref,job->data,raw,packed); }
            catch (...) { job->error=std::current_exception(); }
            job->complete.store(true,std::memory_order_release);
        }
    }

public:
    // Replace the previous forecast in nearest-first order. Keep ready
    // results across frames. No thread per mesh or unbounded backlog.
    static constexpr unsigned maxRequests=192;
    static constexpr std::size_t maxDecodedBytes=24u<<20;
    template<class Lookup>
    void prime(std::span<const unsigned> requests,Lookup source) {
        if (!original_ || (requests.empty() && prepared_.empty())) return;
        ++stamp_;
        std::size_t room=maxDecodedBytes;
        unsigned slots=maxRequests;
        for (const auto id:requests) {
            if (!slots || !room) break;
            const auto& ref=source(id);
            if (!ref.file || ref.bytes()>room) continue;
            auto& item=prepared_[key(ref)];
            if (!item) item=std::make_shared<Request>(ref);
            if (item->stamp==stamp_) continue;
            item->stamp=stamp_;
            --slots;
            room-=ref.bytes();
            if (!item->complete.load(std::memory_order_relaxed)) batch_.push_back(item);
        }
        std::erase_if(prepared_,[&](const auto& entry) { return entry.second->stamp!=stamp_; });
        if (!worker_.joinable()) {
            if (batch_.empty()) return;
            worker_=std::thread([this] { run(); });
        }
        const bool pending=!batch_.empty();
        {
            std::lock_guard lock(queueMutex_);
            queue_.swap(batch_);
            next_=0;
        }
        batch_.clear();
        if (pending) wake_.notify_one();
    }
    bool ready(const Ref& ref) const {
        if (!ref.file) return true;
        const auto it=prepared_.find(key(ref));
        return it!=prepared_.end() && it->second->complete.load(std::memory_order_acquire);
    }
    View read(const Ref& ref,std::span<const Vertex> vertices,std::span<const unsigned> indices) {
        if (!ref.file) return {vertices,indices};
        auto it=prepared_.find(key(ref));
        if (it!=prepared_.end() && it->second->complete.load(std::memory_order_acquire)) {
            if (it->second->error) std::rethrow_exception(it->second->error);
            uploaded_=std::move(it->second->data);
            prepared_.erase(it);
        } else {
            // Explicit preload and a newly visible draw must still work
            // immediately even if the worker has not reached that mesh.
            decode(ref,uploaded_,raw_,packed_);
        }
        return {uploaded_.vertices,uploaded_.indices};
    }
};
}
