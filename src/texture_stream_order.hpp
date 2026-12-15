#pragma once

#include <frontier/renderer.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>
#include <vector>

namespace rf::gfx::detail {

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
