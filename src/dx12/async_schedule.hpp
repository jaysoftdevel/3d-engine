#pragma once

#include <cstddef>
#include <cstdint>

namespace rf::gfx::dx12 {

// Two independent one-way fences use the same increasing phase numbers.
// The submit callback publishes the producer list, enqueues the compute wait
// and dispatch, then signals completion. Subsequent graphics can overlap this
// launch but must first consume the previous result, when one exists.
class ComputeTimeline {
public:
    bool pending() const noexcept { return pending_!=0; }
    template<class Wait>
    void join(Wait wait) {
        if (pending_) wait(pending_);
        pending_=0;
    }
    template<class Submit,class Wait>
    void launch(Submit submit,Wait wait) {
        const auto phase=++serial_;
        submit(phase);
        join(wait);
        pending_=phase;
    }
private:
    std::uint64_t serial_{},pending_{};
};

// Each cut submits a DIRECT list. Only create a cut when there is substantial
// independent work on both sides. Share the cut with particle setup, preferring
// the longer opaque/reflective window. No extra cut just for a few sprites.
struct ComputeSchedule {
    bool fog{},occlusion{},particles{};
    constexpr bool particlesWithFog() const { return particles && !occlusion; }
    constexpr bool particlesWithOcclusion() const { return particles && occlusion; }
};

// The near cascade has a four-gather receiver-plane filter. Its reduction
// only shares an existing async fog cut, with enough pixels to amortize it.
inline constexpr bool reduceSunDepth(ComputeSchedule plan,unsigned quality,unsigned edge,
                                      unsigned width,unsigned height) {
    return plan.fog && quality>=3u && edge>=16u && edge%16u==0u &&
        std::size_t(width)*height*3u>=std::size_t(edge)*edge;
}

inline constexpr ComputeSchedule computeSchedule(bool available,bool prepass,unsigned width,unsigned height,
        std::size_t opaqueBatches,bool fog,bool occlusion,std::size_t sprites) {
    if (!available || !prepass || opaqueBatches<64u || std::size_t(width)*height<640u*360u) return {};
    return {fog,occlusion,(fog || occlusion) && sprites>=512u && sprites<=256u*16384u};
}

} // namespace rf::gfx::dx12
