#pragma once

#include "frontier/jobs.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

namespace rf::gfx::detail {

// Keys refer to immutable mip sources. Only the render thread mutates the cache.
// Worker captures own their inputs, including those for destroyed textures.
template<class Value,std::size_t byteLimit=64u*1024u*1024u,unsigned jobLimit=20u,unsigned entryLimit=64u>
class PreparedTextureCache {
    using Key=std::pair<unsigned,int>;
    struct Entry {
        std::function<Value()> task;
        std::future<Value> result;
        std::optional<Value> value;
        std::size_t bytes;
        std::uint64_t lastUse;
        float distance;
        bool visible;
        bool discarded{};
    };
    static_assert(jobLimit>2u && entryLimit>=jobLimit);
    static constexpr std::uint64_t retainFrames=180u,queueGraceFrames=8u;
    std::map<Key,Entry> entries_;
    using Iterator=typename std::map<Key,Entry>::iterator;
    std::size_t bytes_=0;
    unsigned pending_=0, running_=0;
    std::unique_ptr<Jobs> workers_;

    void erase(Iterator it) {
        if (it->second.task) --pending_;
        bytes_-=it->second.bytes;
        entries_.erase(it);
    }

    static auto rank(Key key,std::uint64_t frame,float distance,bool visible) {
        // Prefer visible, recently requested, nearby work. For a texture's
        // adjacent levels, finish the larger mip index before its refinement.
        return std::tuple(!visible,~frame,distance,key.first,-key.second);
    }

    static auto rank(Iterator it) {
        const auto& item=it->second;
        return rank(it->first,item.lastUse,item.distance,item.visible);
    }

    bool admit(Key key,std::uint64_t frame,std::size_t bytes,float distance,bool visible) {
        if (bytes>byteLimit) return false;
        const unsigned limit=visible?jobLimit:jobLimit-2u;
        if (pending_<limit && bytes<=byteLimit-bytes_ && entries_.size()<entryLimit) return true;

        const auto incoming=rank(key,frame,distance,visible);
        std::array<Iterator,entryLimit> victims;
        unsigned count=0,availableJobs=pending_;
        std::size_t availableBytes=byteLimit-bytes_;
        for (auto it=entries_.begin();it!=entries_.end();++it) {
            const auto& current=it->second;
            if (current.result.valid()) continue; // An active job owns its reservation.
            const bool inactive=frame-current.lastUse>queueGraceFrames;
            if (!inactive && !(visible && !current.visible) && !(current.task && incoming<rank(it))) continue;
            victims[count++]=it;
            availableJobs-=unsigned(bool(current.task));
            availableBytes+=current.bytes;
        }
        if (availableJobs>=limit || availableBytes<bytes || (!count && entries_.size()>=entryLimit)) return false;

        std::sort(victims.begin(),victims.begin()+count,[](Iterator a,Iterator b) { return rank(a)>rank(b); });
        for (unsigned i=0;i<count;++i) {
            const bool roomForValue=bytes<=byteLimit-bytes_ && entries_.size()<entryLimit;
            if (roomForValue && pending_<limit) break;
            if (roomForValue && !victims[i]->second.task) continue;
            erase(victims[i]);
        }
        return true;
    }

public:
    template<class Task>
    void stage(unsigned id,int level,std::uint64_t frame,std::size_t bytes,float distance,bool visible,Task&& task) {
        const Key key{id,level};
        if (const auto found=entries_.find(key);found!=entries_.end()) {
            auto& current=found->second;
            if (current.lastUse!=frame || (visible && !current.visible)) {
                current.lastUse=frame;
                current.distance=distance;
                current.visible=visible;
            } else if (current.visible==visible) {
                current.distance=std::min(current.distance,distance);
            }
            return;
        }
        if (!admit(key,frame,bytes,distance,visible)) return;
        entries_.emplace(key,Entry{std::forward<Task>(task),{},{},bytes,frame,distance,visible});
        bytes_+=bytes;
        ++pending_;
    }

    void collect(std::uint64_t frame) {
        for (auto entry=entries_.begin();entry!=entries_.end();) {
            auto& current=entry->second;
            if (current.result.valid() &&
                current.result.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
                --pending_;
                --running_;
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
            if ((current.value && frame-current.lastUse>retainFrames) ||
                (current.task && frame-current.lastUse>queueGraceFrames)) erase(entry++);
            else ++entry;
        }
        if (pending_==running_) return;
        if (!workers_) {
            const auto threads=availableHardwareThreads();
            workers_=std::make_unique<Jobs>(threads>=8u?3u:threads>=4u?2u:1u);
        }
        // Find the best waiting tasks once per frame. A worker only takes
        // ownership when it has capacity, so a new visible request can pass
        // speculative work that has not started yet.
        if (running_>=workers_->count()) return;
        std::array<Iterator,entryLimit> waiting;
        unsigned count=0;
        for (auto it=entries_.begin();it!=entries_.end();++it)
            if (it->second.task) waiting[count++]=it;
        const unsigned slots=std::min(count,unsigned(workers_->count())-running_);
        std::partial_sort(waiting.begin(),waiting.begin()+slots,waiting.begin()+count,
            [](Iterator a,Iterator b) { return rank(a)<rank(b); });
        for (unsigned i=0;i<slots;++i) {
            auto& current=waiting[i]->second;
            current.result=workers_->submit(current.task);
            current.task={};
            ++running_;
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
            if (!entry->second.result.valid()) erase(entry++);
            else (entry++)->second.discarded=true;
        }
    }

    std::size_t bytes() const noexcept { return bytes_; }
    unsigned pending() const noexcept { return pending_; }
};

} // namespace rf::gfx::detail
