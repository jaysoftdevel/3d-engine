#pragma once

#include <algorithm>
#include <vector>

namespace rf::gfx::dx11 {

// Track queue membership explicitly. A finite "far away" priority must
// never suppress the first request for a staged mesh or texture.
struct StreamDemand {
    float distance{};
    bool queued{};

    void request(std::vector<unsigned>& queue,unsigned id,float metres) {
        if (queued) {
            distance=std::min(distance,metres);
            return;
        }
        queue.push_back(id);
        distance=metres;
        queued=true;
    }
};

} // namespace rf::gfx::dx11
