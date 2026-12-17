#pragma once

#include "frontier/jobs.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>

namespace rf::gfx::detail {

// Keys refer to immutable mip sources. Only the render thread mutates the cache.
// Worker captures own their inputs, including those for destroyed textures.
template<class Value>
class PreparedTextureCache {
    using Key=std::pair<unsigned,int>;
    struct Entry {
        std::future<Value> result;
        std::optional<Value> value;
        std::size_t bytes;
        std::uint64_t lastUse;
        float distance;
        bool discarded{};
    };
    static constexpr std::size_t byteLimit=64u*1024u*1024u;
    static constexpr unsigned jobLimit=20u,entryLimit=64u;
    static constexpr std::uint64_t retainFrames=180u;
    std::map<Key,Entry> entries_;
    std::size_t bytes_=0;
    unsigned pending_=0;
    std::unique_ptr<Jobs> workers_;

    void erase(typename std::map<Key,Entry>::iterator it) {
        bytes_-=it->second.bytes;
        entries_.erase(it);
    }

public:
    template<class Task>
    void stage(unsigned id,int level,std::uint64_t frame,std::size_t bytes,float distance,bool visible,Task&& task) {
        const Key key{id,level};
        if (const auto found=entries_.find(key);found!=entries_.end()) {
            found->second.lastUse=frame;
            found->second.distance=distance;
            return;
        }
        if (pending_>=(visible?jobLimit:jobLimit-2u) || bytes>byteLimit) return;
        while (bytes>byteLimit-bytes_ || entries_.size()>=entryLimit) {
            auto victim=entries_.end();
            for (auto entry=entries_.begin();entry!=entries_.end();++entry) {
                if (!entry->second.value || frame-entry->second.lastUse<=8u) continue;
                if (victim==entries_.end() || entry->second.lastUse<victim->second.lastUse ||
                    (entry->second.lastUse==victim->second.lastUse && entry->second.distance>victim->second.distance))
                    victim=entry;
            }
            if (victim==entries_.end()) return;
            erase(victim);
        }
        if (!workers_) {
            const auto threads=availableHardwareThreads();
            workers_=std::make_unique<Jobs>(threads>=8u?3u:threads>=4u?2u:1u);
        }
        auto result=workers_->submit(std::forward<Task>(task));
        entries_.emplace(key,Entry{std::move(result),{},bytes,frame,distance});
        bytes_+=bytes;
        ++pending_;
    }

    void collect(std::uint64_t frame) {
        for (auto entry=entries_.begin();entry!=entries_.end();) {
            auto& current=entry->second;
            if (current.result.valid() &&
                current.result.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
                --pending_;
                try {
                    if (!current.discarded) current.value=current.result.get();
                } catch (...) {
                    current.discarded=true;
                }
                if (current.discarded) {
                    erase(entry++);
                    continue;
                }
            }
            if (current.value && frame-current.lastUse>retainFrames) erase(entry++);
            else ++entry;
        }
    }

    const Value* get(unsigned id,int level,std::uint64_t frame) {
        const auto found=entries_.find({id,level});
        if (found==entries_.end() || !found->second.value) return nullptr;
        found->second.lastUse=frame;
        return &*found->second.value;
    }

    void remove(unsigned id) {
        for (auto entry=entries_.lower_bound({id,0});entry!=entries_.end() && entry->first.first==id;) {
            if (entry->second.value) erase(entry++);
            else (entry++)->second.discarded=true;
        }
    }

    std::size_t bytes() const noexcept { return bytes_; }
    unsigned pending() const noexcept { return pending_; }
};

} // namespace rf::gfx::detail
