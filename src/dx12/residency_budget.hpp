#pragma once

#include "../streaming_budget.hpp"

namespace rf::gfx::dx12 {

constexpr std::size_t remainingBytes(std::size_t limit,std::size_t used) {
    return limit-std::min(limit,used);
}

// Intrusive, frame-protected LRU. Links live in the staged mesh map whose
// element addresses survive rehash. Only the render thread mutates this list.
// One splice per distinct mesh per frame replaces a scan and sort on overflow.
class MeshRecency {
public:
    struct Link {
        Link* older{};
        Link* newer{};
        std::uint64_t frame{};
        unsigned id{};
    };
    void use(Link& link,unsigned id,std::uint64_t frame,std::size_t bytes) noexcept {
        if (link.id && link.frame==frame) return;
        if (frame!=epoch_) { epoch_=frame; pinned_=0; }
        if (link.id) detach(link);
        else ++count_;
        link={last_,nullptr,frame,id};
        if (last_) last_->newer=&link;
        else first_=&link;
        last_=&link;
        pinned_+=bytes;
    }
    void remove(Link& link,std::size_t bytes) noexcept {
        if (!link.id) return;
        if (link.frame==epoch_) pinned_-=bytes;
        detach(link);
        link={};
        --count_;
    }
    unsigned victim(std::uint64_t frame) const noexcept {
        return first_ && first_->frame!=frame?first_->id:0u;
    }
    std::size_t pinned(std::uint64_t frame) const noexcept { return frame==epoch_?pinned_:0u; }
    std::size_t size() const noexcept { return count_; }
private:
    void detach(Link& link) noexcept {
        if (link.older) link.older->newer=link.newer;
        else first_=link.newer;
        if (link.newer) link.newer->older=link.older;
        else last_=link.older;
    }
    Link* first_{};
    Link* last_{};
    std::uint64_t epoch_{};
    std::size_t pinned_{},count_{};
};

struct ResidencyBudget {
    detail::StreamingBudget limits{};
    bool pressure{};
};

// Use one fixed grant until the next DXGI sample. Resident sizes must come
// from that same sample, never the growing cache size in a later frame.
constexpr ResidencyBudget residencyBudget(std::uint64_t dedicated,std::uint64_t budget,
        std::uint64_t usage,std::size_t meshes,std::size_t mips,bool nvidia,bool unified) {
    using detail::streamMiB;
    constexpr auto gib=1024ull*streamMiB;
    if (unified || dedicated<6u*gib || !budget) return {};

    const auto capacity=std::min(dedicated,budget);
    const auto free=capacity-std::min(usage,capacity);
    const auto reserve=std::max<std::uint64_t>(512u*streamMiB,capacity/6u);
    const auto room=free-std::min(free,reserve);
    auto limits=detail::streamingBudget(dedicated,capacity,usage,meshes,mips);
    const bool wide=nvidia && dedicated>=8u*gib && capacity>=6u*gib;
    if (wide) {
        // Keep the 1/4 + 5/8 split of new headroom. The remainder covers
        // aligned allocations, replaced resources and copies awaiting fences.
        const auto grant=[](std::size_t resident,std::uint64_t growth,std::uint64_t cap,std::size_t floor) {
            return std::max(floor,static_cast<std::size_t>(std::min<std::uint64_t>(
                std::min<std::uint64_t>(resident,cap)+growth,cap)));
        };
        // The long drive exhausted a 945 MiB mesh cache on a 12 GiB card
        // while 4 GiB of local budget was still free. Only grow out of the
        // existing guarded DXGI grant. Pressure and trim rules still apply.
        const auto meshCap=capacity>=10u*gib?std::min<std::uint64_t>(capacity/7u,1536u*streamMiB):
            std::min<std::uint64_t>(capacity/12u,1024u*streamMiB);
        limits.meshes=grant(meshes,room/4u,meshCap,
            detail::StreamingBudget{}.meshes);
        limits.textureDetail=grant(mips,room/8u*5u,std::min<std::uint64_t>(capacity/5u,3072u*streamMiB),
            detail::StreamingBudget{}.textureDetail);
        if (room>=512u*streamMiB) {
            // A complete 4K BC7 level can travel on COPY. Keep the CPU
            // staging and direct command list budgets independently bounded.
            const bool large=dedicated>=12u*gib && capacity>=9u*gib;
            limits.meshUpload=(large?10u:8u)*streamMiB;
            limits.directMipUpload=4u*streamMiB;
            limits.copyMipUpload=(large?32u:24u)*streamMiB;
        }
    }

    // Stop growth before reclaiming anything. Only request a trim once
    // half the safety reserve is gone, in bounded steps per memory sample.
    const bool pressure=free<reserve/2u;
    if (pressure) {
        const auto trim=[](std::size_t cap,std::size_t used,std::size_t step,std::size_t floor) {
            return std::min(cap,std::max(floor,remainingBytes(used,step)));
        };
        limits.meshes=trim(limits.meshes,meshes,32u*streamMiB,detail::StreamingBudget{}.meshes);
        limits.textureDetail=trim(limits.textureDetail,mips,96u*streamMiB,detail::StreamingBudget{}.textureDetail);
    }
    return {limits,pressure};
}

// A single large promotion can otherwise trigger hundreds of tiny cache
// replacements, each mip replacement allocating a committed D3D resource.
// Keep explicit loading unrestricted. A newly submitted mesh without a
// resident proxy keeps its original same-frame admission policy.
struct EvictionAllowance { unsigned meshes,mips; };
constexpr EvictionAllowance evictionAllowance(bool driving,bool pressure,bool immediate) {
    if (!driving) return {~0u,~0u};
    if (pressure) return {48u,4u};
    return {immediate?~0u:128u,12u};
}

// Callers remove victims from the back. A pressure trim consumes a small
// suffix, so avoid sorting thousands of protected or retained resources.
template<class Ids,class Prefer>
void orderForEviction(Ids& ids,unsigned budget,Prefer preferred) {
    if (budget>=ids.size()) std::ranges::sort(ids,preferred);
    else std::partial_sort(ids.rbegin(),ids.rbegin()+budget,ids.rend(),
        [&](unsigned a,unsigned b) { return preferred(b,a); });
}

struct CopyAllowance {
    std::size_t upload{},destinations{};

    constexpr bool fits(std::size_t bytes,std::size_t destination) const {
        return bytes<=upload && destination<=destinations;
    }
};

// One normal submission and at most one smaller batch behind it. If the
// direct queue waited, let pending copies drain before adding more work.
constexpr CopyAllowance copyAllowance(std::size_t rate,unsigned batches,std::size_t pending,bool waited) {
    if (!rate || batches>=2u || (waited && batches)) return {};
    const auto bytes=waited?std::min(rate,8u*detail::streamMiB):batches?rate/2u:rate;
    return {bytes,remainingBytes(rate*5u/2u,pending)};
}

// Only prepared, currently requested mips may use COPY. A live loader
// can overlap a busy visible queue with the direct list. A drive gives
// forecasts priority, then uses spare bandwidth after the direct pass.
enum class CopyWork { Disabled, Loading, Forecast, Remainder };

constexpr CopyWork copyWork(bool preloadView,bool paced,bool ready,bool pressure,bool waited,
                            CopyAllowance allowance,std::size_t visible,std::size_t forecast) {
    if (!ready || !allowance.upload || !allowance.destinations || pressure) return CopyWork::Disabled;
    if (!preloadView && forecast) return CopyWork::Forecast;
    if (waited || visible<4u) return CopyWork::Disabled;
    if (preloadView) return paced?CopyWork::Loading:CopyWork::Disabled;
    return CopyWork::Remainder;
}

inline constexpr unsigned loadingTextureAllocations=48u;

// A small final batch should finish in this pass without waiting another
// frame to collect COPY completions. Stop counting as soon as it cannot.
template<class Requests,class Bytes>
bool exceedsDirectSlice(const Requests& requests,std::size_t budget,Bytes pendingBytes) {
    if (requests.size()>loadingTextureAllocations) return true;
    for (const auto& entry:requests) {
        const auto bytes=pendingBytes(entry.second);
        if (bytes>budget) return true;
        budget-=bytes;
    }
    return false;
}

// Never dispatch a partially prepared visible target, nor trade a small
// upload for a second fence and publication pass. During loading leave
// the highest-priority item on DIRECT to guarantee independent progress.
constexpr bool copyCandidate(CopyWork work,bool first,int oldTop,int top,int goal,std::size_t bytes) {
    if (work==CopyWork::Disabled || top>=oldTop) return false;
    if (work==CopyWork::Forecast) return true;
    return !(work==CopyWork::Loading && first) && top==goal && bytes>=256u*1024u;
}

} // namespace rf::gfx::dx12
