#pragma once

#include <chrono>
#include <cstddef>
#include <vector>

namespace rf::gfx::dx12 {

inline constexpr std::size_t uploadPageSize=4u*1024u*1024u;
inline constexpr std::size_t spareUploadBytes=4u*uploadPageSize;
inline constexpr auto uploadPageIdleLimit=std::chrono::seconds(8);

// A small recurring upload must not keep an otherwise idle bulk page
// resident. Reuse an oversized allocation for another comparable request.
inline constexpr bool matchingUploadPage(std::size_t pageBytes,std::size_t request) {
    return request<=uploadPageSize?pageBytes==uploadPageSize:
        pageBytes>=request && pageBytes-request<=uploadPageSize;
}

// The caller has waited for this command slot's fence. Its mapped pages are
// safe to recycle or release while other slots remain in flight.
template<class Page>
void recycleUploadPages(std::vector<Page>& pages,std::chrono::steady_clock::time_point now) {
    for (auto& page:pages) {
        if (page.used) page.lastUsed=now;
        page.used=0;
    }
    unsigned warmPages=0;
    std::size_t spare=spareUploadBytes;
    std::erase_if(pages,[&](const Page& page) {
        const bool warm=page.size==uploadPageSize && warmPages++<2u;
        if (warm || now==page.lastUsed) return false;
        // Beyond two warm pages and the most recent batch's working set,
        // allow a bounded reserve per command slot for intermittent bursts.
        if (page.size>spare || now-page.lastUsed>=uploadPageIdleLimit) return true;
        spare-=page.size;
        return false;
    });
}

} // namespace rf::gfx::dx12
