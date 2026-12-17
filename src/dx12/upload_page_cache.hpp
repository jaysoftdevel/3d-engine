#pragma once

#include <chrono>
#include <cstddef>
#include <vector>

namespace rf::gfx::dx12 {

inline constexpr std::size_t uploadPageSize=4u*1024u*1024u;
inline constexpr auto uploadPageIdleLimit=std::chrono::seconds(8);

// The caller has waited for this command slot's fence. Its mapped pages are
// safe to recycle or release while other slots remain in flight.
template<class Page>
void recycleUploadPages(std::vector<Page>& pages,std::chrono::steady_clock::time_point now) {
    for (auto& page:pages) {
        if (page.used) page.lastUsed=now;
        page.used=0;
    }
    unsigned warmPages=0;
    std::erase_if(pages,[&](const Page& page) {
        const bool warm=page.size==uploadPageSize && warmPages++<2u;
        return !warm && now-page.lastUsed>=uploadPageIdleLimit;
    });
}

} // namespace rf::gfx::dx12
