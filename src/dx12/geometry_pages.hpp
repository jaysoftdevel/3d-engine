#pragma once
#include <algorithm>
#include <bit>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace rf::gfx::dx12 {

// A committed D3D12 buffer per bollard or curb wastes almost the entire
// allocation. Keep like-sized meshes together and recycle holes as cells
// leave the view. Separate permanent and streamed lifetimes.
template<class Resource> class GeometryPages {
public:
    static constexpr std::size_t limit=128u<<10;
    struct Slot { unsigned page{},offset{}; };
    struct Allocation { Resource resource; Slot slot; bool fresh; };

    template<class Factory>
    Allocation acquire(std::size_t bytes,bool streamed,Factory create) {
        if (!bytes || bytes>limit) throw std::invalid_argument("Invalid geometry page request");
        const auto size=static_cast<unsigned>(bytes);
        const auto unit=std::max(256u,std::bit_floor(size)/4u);
        const unsigned stride=(size+unit-1u)/unit*unit;
        const unsigned key=stride+unsigned(streamed);
        auto& free=available_[key];
        const bool fresh=free.empty();
        if (fresh) {
            const unsigned capacity=std::clamp(stride*32u,256u<<10,2u<<20);
            const unsigned length=(capacity+65535u)&~65535u;
            auto resource=create(length);
            const auto id=++next_;
            auto& page=pages_[id];
            page.resource=std::move(resource);
            page.key=key;
            page.count=length/stride;
            page.offsets.reserve(page.count);
            for (auto n=page.count;n>0;--n) page.offsets.push_back((n-1u)*stride);
            free.push_back(id);
        }
        const unsigned id=free.back();
        auto& page=pages_.at(id);
        const Slot slot{id,page.offsets.back()};
        page.offsets.pop_back();
        if (page.offsets.empty()) free.pop_back();
        return {page.resource,slot,fresh};
    }

    // Only the last slot retires the buffer through the frame fence.
    bool release(Slot slot) {
        auto& page=pages_.at(slot.page);
        auto& free=available_.at(page.key);
        if (page.offsets.empty()) free.push_back(slot.page);
        page.offsets.push_back(slot.offset);
        if (page.offsets.size()!=page.count) return false;
        std::erase(free,slot.page);
        pages_.erase(slot.page);
        return true;
    }
private:
    struct Page {
        Resource resource{};
        unsigned key{},count{};
        std::vector<unsigned> offsets;
    };
    unsigned next_{};
    std::map<unsigned,Page> pages_;
    std::map<unsigned,std::vector<unsigned>> available_;
};
}
