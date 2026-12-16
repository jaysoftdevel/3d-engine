#pragma once

#include <frontier/renderer.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <limits>
#include <utility>
#include <vector>

namespace rf::gfx::detail {

inline constexpr int streamedMipForEdge(unsigned edge,unsigned limit) {
    // At level L the integer edge is edge >> L, so the first fitting
    // level is the first power of two greater than edge / (limit+1).
    return static_cast<int>(std::bit_width(edge/(limit+1u)));
}

struct TextureDemand {
    std::uint64_t frame{}, queuedFrame{}, firstPending{}, lastPending{};
    float distance{};
    int level{-1};
    TexturePriority priority{TexturePriority::Visible};

    bool request(std::uint64_t now,int top,int resident,float metres,TexturePriority kind) {
        if (frame!=now || level<0 || (kind==TexturePriority::Visible && priority==TexturePriority::LookAhead)) {
            frame=now;
            level=top;
            distance=metres;
            priority=kind;
        } else if (kind==priority) {
            level=std::min(level,top);
            distance=std::min(distance,metres);
        }
        if (!waiting(resident)) {
            firstPending=0;
            return false;
        }
        if (!firstPending || now-lastPending>2u) firstPending=now;
        lastPending=now;
        if (queuedFrame==now) return false;
        queuedFrame=now;
        return true;
    }

    bool waiting(int resident) const { return level>=0 && level<resident; }
    unsigned age(std::uint64_t now) const {
        return static_cast<unsigned>(std::min(now-firstPending,std::uint64_t{std::numeric_limits<unsigned>::max()-1u}));
    }
};

inline constexpr unsigned textureQueue(TexturePriority priority) {
    return priority==TexturePriority::LookAhead?1u:0u;
}

using TextureQueues=std::array<std::vector<std::pair<float,unsigned>>,2>;

inline constexpr std::size_t uploadBudgetForFrame(std::size_t bytes,float seconds) {
    // At 30 Hz allow up to the same bytes per second as at 60 Hz.
    // Limit each submission when frames become longer still.
    if (!(seconds>1.f/60.f)) return bytes;
    return static_cast<std::size_t>(static_cast<double>(bytes)*std::min(seconds*60.f,2.f));
}

inline constexpr std::size_t textureBurstBacklog=12u;
inline constexpr auto textureBurstCpuTime=std::chrono::microseconds(2500);

inline std::size_t textureBurstAllowance(const TextureQueues& queues,std::size_t base,const Statistics& stats) {
    // Keep the normal budget when it can keep up, including a small tolerance
    // for rows that could not fit at the end of the last copy.
    if (queues[0].size()<textureBurstBacklog || stats.mipUploadBytes<base-base/16u) return 0u;
    return std::min(base,2u*base-std::min(2u*base,stats.mipUploadBytes));
}

template<class Lookup,class Resident>
void orderTextureRequests(TextureQueues& queues,const std::vector<unsigned>& requested,
                          std::uint64_t frame,Lookup lookup,Resident resident) {
    for (auto& queue:queues) queue.clear();
    for (const auto id:requested) {
        const auto* request=lookup(id);
        if (!request || request->frame!=frame || !request->waiting(resident(id))) continue;
        const auto priority=textureQueue(request->priority);
        // A growing age bonus limits starvation from continuously entering the
        // view of closer materials. Ignore older work that has left the request set.
        const float ageing=priority==0u?12.f:42.f;
        queues[priority].emplace_back(request->distance-ageing*float(std::min(request->age(frame),240u)),id);
    }
    for (auto& queue:queues) std::sort(queue.begin(),queue.end());
}

template<class Stream>
void shareTextureBudget(const TextureQueues& queues,std::size_t bytes,Statistics& stats,Stream stream) {
    const auto left=[&] { return bytes-std::min(bytes,stats.mipUploadBytes); };
    if (queues[1].empty()) {
        stream(0u,left());
        return;
    }
    // Reserve room for read-ahead even when nearby maps need work every frame.
    // Either lane can use spare bandwidth when the other has finished.
    const auto before=left();
    stream(0u,before-before/4u);
    const auto predicted=stats.mipUploadBytes;
    stream(1u,left());
    stats.lookAheadMipUploadBytes+=stats.mipUploadBytes-predicted;
    if (!queues[0].empty() && left()) stream(0u,left());
}

template<class Lookup,class Resident>
void countPendingTextures(const TextureQueues& queues,std::uint64_t frame,Statistics& stats,
                          Lookup lookup,Resident resident) {
    for (unsigned lane=0;lane<queues.size();++lane) {
        unsigned pending=0;
        for (const auto& entry:queues[lane]) {
            auto& demand=lookup(entry.second);
            if (demand.waiting(resident(entry.second))) {
                ++pending;
                stats.oldestTextureRequestFrames=std::max(stats.oldestTextureRequestFrames,demand.age(frame)+1u);
            } else demand.firstPending=0;
        }
        (lane==0u?stats.pendingVisibleTextures:stats.pendingLookAheadTextures)=pending;
    }
}

} // namespace rf::gfx::detail
