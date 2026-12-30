#pragma once
#include <frontier/renderer.hpp>
#include "shader_pack.hpp"
#include <atomic>
#include <condition_variable>
#include <exception>
#include <deque>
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
    struct Chunk {
        std::shared_ptr<std::FILE> file=sessionCacheFile();
        std::mutex cursor;
    };
    struct Writer {
        std::shared_ptr<Chunk> chunk;
        std::size_t end{};
        bool failed{};
    } foreground_;
    struct Write;
    std::size_t remaining_,chunkBytes_;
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
        std::shared_ptr<Chunk> file;
        unsigned offset{},vertexCount{},indexCount{},stored{};
        std::shared_ptr<Write> pending{};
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
            worker_.join(); // Finish at most the current read or write.
        }
        if (original_) std::fprintf(stderr,"JSD staged mesh cache: %.1f MiB encoded from %.1f MiB of uploads.\n",
            double(stored_)/1048576.,double(original_)/1048576.);
    }

    static constexpr unsigned maxWrites=256;
    static constexpr std::size_t maxWriteBytes=32u<<20;

private:
    // The owner retains the original buffers until publication. Uploading a
    // newly authored mesh never waits for its own compression or disk write.
    struct Write {
        std::shared_ptr<Decoded> raw=std::make_shared<Decoded>();
        std::size_t capacity{};
        Ref encoded;
        std::atomic<bool> done{};
    };
    using Ticket=std::shared_ptr<Write>;
    std::deque<Ticket> pending_,writes_; // owner only, then protected by queueMutex_
    std::shared_ptr<Decoded> borrowed_;
    std::size_t pendingBytes_{};
    bool background_{};

    static const Ref& published(const Ref& ref) {
        return ref.pending && !ref.pending->raw ? ref.pending->encoded : ref;
    }
    void collectWrites() {
        // Only the owner switches a reference from RAM to disk. A worker
        // finishing between ready() and read() cannot provoke a blocking read.
        while (!pending_.empty()) {
            auto& item=*pending_.front();
            if (!item.done.load(std::memory_order_acquire)) break;
            pendingBytes_-=item.capacity;
            if (item.encoded.file) {
                stored_+=item.encoded.stored;
                original_+=item.encoded.bytes();
                item.raw.reset();
            } else disabled_=true; // Keep failed writes readable in RAM.
            pending_.pop_front();
        }
    }

    Ref store(Writer& writer,const std::vector<Vertex>& vertices,const std::vector<unsigned>& indices,
              std::vector<unsigned char>& raw,std::vector<unsigned char>& packed) const {
        if (writer.failed) return {};
        const auto split=vertices.size()*sizeof(Vertex);
        const auto bytes=split+indices.size()*sizeof(unsigned);
        raw.resize(bytes);
        if (split) std::memcpy(raw.data(),vertices.data(),split);
        if (!indices.empty()) std::memcpy(raw.data()+split,indices.data(),bytes-split);
        if (bytes>=2048u) packShaderInto(raw,packed);
        else packed.clear();
        const auto& payload=!packed.empty() && packed.size()<bytes?packed:raw;
        const auto size=payload.size();
        if (!writer.chunk || writer.end+size>chunkBytes_) {
            writer.chunk=std::make_shared<Chunk>();
            writer.end=0;
        }
        // Loading and live writes use different chunks. A slow write never
        // holds the cursor of the base city or the work queue mutex.
        std::lock_guard lock(writer.chunk->cursor);
        auto* f=writer.chunk->file.get();
        if (!f || std::fseek(f,static_cast<long>(writer.end),SEEK_SET)!=0 ||
            std::fwrite(payload.data(),1,size,f)!=size) {
            std::fputs("JSD: temporary mesh storage unavailable, keeping new meshes in RAM.\n",stderr);
            writer.failed=true;
            return {};
        }
        Ref ref{writer.chunk,static_cast<unsigned>(writer.end),static_cast<unsigned>(vertices.size()),
                static_cast<unsigned>(indices.size()),static_cast<unsigned>(size)};
        writer.end+=size;
        return ref;
    }

public:
    MeshStagingScope tryBackground() {
        if (background_) return MeshStagingScope(nullptr);
        collectWrites();
        // Leave room for a burst of terrain and prop meshes this slice.
        if (pending_.size()>maxWrites-48u || pendingBytes_>maxWriteBytes-(8u<<20))
            return MeshStagingScope(nullptr);
        return MeshStagingScope(&background_);
    }

    Ref stage(std::vector<Vertex>& vertices,std::vector<unsigned>& indices) {
        const auto allocated=vertices.capacity()*sizeof(Vertex)+indices.capacity()*sizeof(unsigned);
        if (allocated<=remaining_) { remaining_-=allocated; return {}; }
        if (disabled_ || (vertices.empty() && indices.empty())) return {};
        if (background_) {
            // A single oversized batch cannot overcommit the queue. Its
            // original vectors remain valid just like the normal RAM tier.
            if (pending_.size()>=maxWrites || allocated>maxWriteBytes-pendingBytes_) return {};
            if (!worker_.joinable()) worker_=std::thread([this] { run(); });
            auto ticket=std::make_shared<Write>();
            ticket->capacity=allocated;
            ticket->raw->vertices.swap(vertices);
            ticket->raw->indices.swap(indices);
            pending_.push_back(ticket);
            pendingBytes_+=allocated;
            Ref ref{nullptr,0,static_cast<unsigned>(ticket->raw->vertices.size()),
                    static_cast<unsigned>(ticket->raw->indices.size()),0,ticket};
            {
                std::lock_guard lock(queueMutex_);
                writes_.push_back(std::move(ticket));
            }
            wake_.notify_one();
            return ref;
        }
        auto ref=store(foreground_,vertices,indices,raw_,packed_);
        if (!ref.file) { disabled_=true; return {}; }
        stored_+=ref.stored;
        original_+=ref.bytes();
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
        std::atomic_flag claimed{};
        std::atomic<bool> complete{};
        std::uint64_t stamp{};
    };
    using Key=std::pair<std::uintptr_t,unsigned>;
    static Key key(const Ref& ref) { return {reinterpret_cast<std::uintptr_t>(ref.file.get()),ref.offset}; }
    using Job=std::shared_ptr<Request>;
    std::map<Key,Job> prepared_;
    std::uint64_t stamp_{};
    std::mutex queueMutex_;
    std::condition_variable wake_;
    std::vector<Job> batch_,queue_;
    std::size_t next_{};
    bool stopping_{};
    std::thread worker_;

    void decode(const Ref& ref,Decoded& output,std::vector<unsigned char>& raw,std::vector<unsigned char>& packed) {
        auto* f=ref.file->file.get();
        raw.resize(ref.bytes());
        auto& payload=ref.stored==ref.bytes()?raw:packed;
        payload.resize(ref.stored);
        {
            // The archive uses a shared file cursor. Never hold it while
            // allocating memory, decompressing, issuing uploads or waiting.
            std::lock_guard lock(ref.file->cursor);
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
    // A visible draw or a loading slice may get here before the worker.
    // Claim a queued job exactly once without waiting on the worker's I/O.
    bool prepare(const Job& job,std::vector<unsigned char>& raw,std::vector<unsigned char>& packed) {
        if (!job->claimed.test_and_set(std::memory_order_relaxed)) {
            try { decode(job->ref,job->data,raw,packed); }
            catch (...) { job->error=std::current_exception(); }
            job->complete.store(true,std::memory_order_release);
            return true;
        }
        return job->complete.load(std::memory_order_acquire);
    }
    void run() {
        std::vector<unsigned char> raw,packed;
        Writer writer;
        unsigned reads=0;
        for (;;) {
            Job job;
            Ticket write;
            {
                std::unique_lock lock(queueMutex_);
                wake_.wait(lock,[&] { return stopping_ || next_<queue_.size() || !writes_.empty(); });
                if (stopping_) return;
                // Prioritise forecast reads without starving the bounded writer.
                if (next_<queue_.size() && (writes_.empty() || reads<3u)) {
                    job=std::move(queue_[next_++]);
                    ++reads;
                } else {
                    write=std::move(writes_.front());
                    writes_.pop_front();
                    reads=0;
                }
            }
            if (write) {
                try { write->encoded=store(writer,write->raw->vertices,write->raw->indices,raw,packed); }
                catch (...) { writer.failed=true; }
                write->done.store(true,std::memory_order_release);
                continue;
            }
            if (job) prepare(job,raw,packed);
        }
    }

public:
    // Replace the previous forecast in nearest-first order. Keep ready
    // results across frames. No thread per mesh or unbounded backlog.
    static constexpr unsigned maxRequests=192;
    static constexpr std::size_t maxDecodedBytes=24u<<20;
    template<class Lookup>
    void prime(std::span<const unsigned> requests,Lookup source) {
        collectWrites();
        if (!original_ || (requests.empty() && prepared_.empty())) return;
        ++stamp_;
        std::size_t room=maxDecodedBytes;
        unsigned slots=maxRequests;
        for (const auto id:requests) {
            if (!slots || !room) break;
            const auto& entry=source(id);
            const auto& ref=published(entry);
            if (!ref.file || ref.bytes()>room) continue;
            auto& item=prepared_[key(ref)];
            if (!item) item=std::make_shared<Request>(ref);
            if (item->stamp==stamp_) continue;
            item->stamp=stamp_;
            --slots;
            room-=ref.bytes();
            if (!item->complete.load(std::memory_order_relaxed)) batch_.push_back(item);
        }
        // A brief camera reversal used to discard every decoded forecast.
        // Retain completed work only in the spare slots and bytes left after
        // this frame's requests. Never queue stale work or displace live jobs.
        std::erase_if(prepared_,[&](const auto& entry) {
            const auto& job=*entry.second;
            if (job.stamp==stamp_) return false;
            if (!slots || stamp_-job.stamp>32 || job.ref.bytes()>room ||
                !job.complete.load(std::memory_order_acquire) || job.error) return true;
            --slots;
            room-=job.ref.bytes();
            return false;
        });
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
    bool ready(const Ref& source) const {
        const auto& ref=published(source);
        if (!ref.file) return true;
        const auto it=prepared_.find(key(ref));
        return it!=prepared_.end() && it->second->complete.load(std::memory_order_acquire);
    }
    View read(const Ref& source,std::span<const Vertex> vertices,std::span<const unsigned> indices) {
        borrowed_.reset();
        const auto& ref=published(source);
        if (ref.pending) {
            borrowed_=ref.pending->raw;
            return {borrowed_->vertices,borrowed_->indices};
        }
        if (!ref.file) return {vertices,indices};
        auto it=prepared_.find(key(ref));
        if (it!=prepared_.end() && prepare(it->second,raw_,packed_)) {
            if (it->second->error) std::rethrow_exception(it->second->error);
            // Keep the borrowed spans valid even if the next prime evicts
            // this immutable result before the next read.
            borrowed_={it->second,&it->second->data};
            return {borrowed_->vertices,borrowed_->indices};
        } else {
            // Explicit preload and a newly visible draw must still work
            // immediately even if the worker has not reached that mesh.
            decode(ref,uploaded_,raw_,packed_);
        }
        return {uploaded_.vertices,uploaded_.indices};
    }
};
}
