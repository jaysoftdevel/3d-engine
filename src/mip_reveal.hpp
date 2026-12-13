#pragma once

#include <algorithm>

namespace rf::gfx::detail {

// Operate in mip space relative to the most detailed resident level. The
// sampler first sees the previously available detail and naturally trilinears
// into the newly uploaded mips over the next few frames.
class MipReveal {
    static constexpr float duration=.18f;
    float initialLod{};
    float elapsed{};

public:
    float minLod() const {
        const float t=elapsed/duration;
        return initialLod*(1.f-t*t*(3.f-2.f*t));
    }

    void promote(int addedLevels) {
        initialLod=minLod()+float(addedLevels);
        elapsed=0.f;
    }

    bool advance(float seconds) {
        if (initialLod==0.f || elapsed>=duration || !(seconds>0.f)) return false;
        elapsed=std::min(duration,elapsed+seconds);
        return true;
    }
};

} // namespace rf::gfx::detail
