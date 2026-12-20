#pragma once

#include <frontier/jobs.hpp>
#include <algorithm>
#include <vector>

namespace rf::gfx::detail {

// Merge adjacent, stable subranges in source order. Equal keys (including
// coplanar transparent layers) retain the original submission order.
template<class Less>
void orderQueue(Jobs& jobs,std::vector<std::size_t>& order,
                std::vector<std::size_t>& scratch,const Less& less) {
    constexpr std::size_t grain=3072u;
    const auto count=order.size();
    if (count<4*grain || availableHardwareThreads()==1u) {
        std::stable_sort(order.begin(),order.end(),less);
        return;
    }
    const std::size_t blocks=std::min<std::size_t>(8,count/grain);
    const auto at=[=](std::size_t b) { return count*std::min(b,blocks)/blocks; };
    jobs.parallelFor(blocks,1,[&](std::size_t first,std::size_t end) {
        for (auto block=first;block<end;++block)
            std::stable_sort(order.begin()+at(block),order.begin()+at(block+1),less);
    });
    scratch.resize(count);
    for (std::size_t width=1;width<blocks;width*=2u) {
        const auto pairs=(blocks+2u*width-1u)/(2u*width);
        const auto merge=[&](std::size_t first,std::size_t end) {
            for (auto i=first;i<end;++i) {
                const auto block=i*width*2u;
                const auto mid=order.cbegin()+at(block+width);
                std::merge(order.cbegin()+at(block),mid,mid,order.cbegin()+at(block+2u*width),
                           scratch.begin()+at(block),less);
            }
        };
        if (pairs==1) merge(0,1);
        else jobs.parallelFor(pairs,1,merge);
        order.swap(scratch);
    }
}
} // namespace rf::gfx::detail
