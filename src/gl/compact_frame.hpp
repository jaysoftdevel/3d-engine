#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace rf::gfx::detail {

// Driving-only allowance for speculative uploads. A mesh can be up to
// 3 MiB and cannot be split at arbitrary vertices. Admit an oversized
// request once, then charge the excess to subsequent frames. A submitted
// draw always bypasses the speculative allowance, even during payback.
struct MeshReadAhead {
    static constexpr std::size_t slice=384u<<10;
    std::size_t outstanding{};
    void begin(bool limited) {
        outstanding=limited && outstanding>slice ? outstanding-slice : 0;
    }
    bool exhausted() const { return outstanding>=slice; }
    bool fits(std::size_t bytes) const {
        return !outstanding || (!exhausted() && bytes<=slice-outstanding);
    }
    void charge(std::size_t bytes) { outstanding+=bytes; }
};

// The compact forward pass has no depth prepass. Draw nearby opaque
// batches first so the depth test can reject hidden fragments. Partition
// whole runs (including distant instances of the same mesh) so material
// order within each band and the number of instanced draws are preserved.
template<class Prepared>
void foregroundFirst(const Prepared& prepared,std::vector<std::size_t>& order,
                     std::vector<std::size_t>& scratch) {
    if (order.size()<2) return;
    scratch.resize(order.size());
    std::size_t front=0,back=order.size();
    for (std::size_t start=0;start<order.size();) {
        const auto& first=prepared[order[start]];
        float nearest=first.distanceSquared;
        auto end=start+1;
        while (end<order.size()) {
            const auto& next=prepared[order[end]];
            if (next.mesh!=first.mesh || next.lodLevel!=first.lodLevel || next.key!=first.key) break;
            nearest=std::min(nearest,next.distanceSquared);
            ++end;
        }
        const bool close=nearest<48.f*48.f;
        for (;start<end;++start)
            scratch[close?front++:--back]=order[start];
    }
    std::reverse(scratch.begin()+front,scratch.end());
    order.swap(scratch);
}
}
