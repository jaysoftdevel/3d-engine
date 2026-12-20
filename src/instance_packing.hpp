#pragma once

#include "frontier/jobs.hpp"
#include <span>

namespace rf::gfx::detail {

// Each surviving draw appears exactly once. Keep adjacent instances in
// batch order, even if different ranges finish on different CPU cores.
template<class Draw,class Instance>
void packInstances(Jobs& jobs,const std::vector<Draw>& prepared,std::span<const std::size_t> order,
                   std::vector<Instance>& storage,std::span<unsigned> slots={}) {
    storage.resize(order.size());
    const auto pack=[&](std::size_t first,std::size_t end) {
        for (auto dest=first;dest<end;++dest) {
            const auto source=order[dest];
            storage[dest]=prepared[source].instance;
            if (!slots.empty()) slots[source]=unsigned(dest);
        }
    };
    constexpr std::size_t grain=2048;
    if (order.size()<=grain) pack(0,order.size());
    else jobs.parallelFor(order.size(),grain,pack);
}
} // namespace rf::gfx::detail
