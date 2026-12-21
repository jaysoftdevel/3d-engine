#pragma once

#include <algorithm>

namespace rf::gfx::detail {

// Operate in mip space relative to the most detailed resident level. The
// sampler first sees the previously available detail and naturally trilinears
// into the newly uploaded mips over the next few frames.
class MipReveal {
    static constexpr float duration=.18f;
    float initialLod{};
    float initialRate{};
    float elapsed{};

public:
    float minLod() const {
        const float t=elapsed/duration;
        // Hermite segment ending at zero with zero velocity. A second
        // upload mid-transition keeps the current sharpening velocity.
        return (1.f-t)*(1.f-t)*(initialLod*(1.f+2.f*t)-initialRate*t);
    }

    void promote(int addedLevels) {
        const float t=elapsed/duration;
        const float rate=(1.f-t)*(6.f*t*initialLod+(1.f-3.f*t)*initialRate);
        initialLod=minLod()+float(addedLevels);
        initialRate=std::clamp(rate,0.f,3.f*initialLod);
        elapsed=0.f;
    }

    bool advance(float seconds) {
        if (initialLod==0.f || elapsed>=duration || !(seconds>0.f)) return false;
        elapsed=std::min(duration,elapsed+seconds);
        return true;
    }
};

} // namespace rf::gfx::detail
