#pragma once

#include <algorithm>

namespace rf::gfx::detail {

// Operate in mip space relative to the most detailed resident level. The
// sampler first sees the previously available detail and naturally trilinears
// into the newly uploaded mips over the next few frames.
class MipReveal {
    float initialLod{};
    float initialRate{};
    float elapsed{};

    // A cold 64 -> 1024 facade has four octaves to traverse. Spreading
    // that over 420 ms avoids racing past the intermediate levels. Keep
    // the short response for single-level changes and small refinements.
    float duration() const {
        return .18f+.12f*std::clamp(initialLod-2.f,0.f,3.f);
    }

public:
    float minLod() const {
        const float t=elapsed/duration();
        // Hermite segment ending at zero with zero velocity. A second
        // upload mid-transition keeps the current sharpening velocity.
        return (1.f-t)*(1.f-t)*(initialLod*(1.f+2.f*t)-initialRate*t);
    }

    void promote(int addedLevels) {
        const float previous=duration();
        const float t=elapsed/previous;
        const float rate=(1.f-t)*(6.f*t*initialLod+(1.f-3.f*t)*initialRate);
        initialLod=minLod()+float(addedLevels);
        // Keep the derivative in levels per second across duration changes.
        initialRate=std::clamp(rate*(duration()/previous),0.f,3.f*initialLod);
        elapsed=0.f;
    }

    bool advance(float seconds) {
        if (initialLod==0.f || elapsed>=duration() || !(seconds>0.f)) return false;
        elapsed=std::min(duration(),elapsed+seconds);
        return true;
    }

    bool advanceFrame(float seconds,bool preload) {
        // A slow frame must not skip the visible transition. Synchronous
        // warming and captures still finish at the final level immediately.
        return advance(preload?duration():std::min(seconds,1.f/30.f));
    }
};

} // namespace rf::gfx::detail
