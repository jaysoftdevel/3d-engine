#pragma once

#include <array>
#include <cstddef>
#include <span>

namespace rf::gfx::dx12 {

// The direct queue can write several slots of one geometry page before it
// needs that page as vertex/index input. Flush at draw and command boundaries.
// Keep the set bounded even during a city preload, with no heap allocations.
template<class Resource>
class GeometryWrites {
public:
    static constexpr std::size_t capacity=64;

    template<class Publish>
    bool begin(Resource page,Publish publish) {
        for (std::size_t i=0;i<count_;++i)
            if (pages_[i]==page) return false;
        if (count_==capacity) flush(publish);
        pages_[count_++]=page;
        return true;
    }

    template<class Publish>
    void flush(Publish publish) {
        if (!count_) return;
        publish(std::span<const Resource>(pages_.data(),count_));
        count_=0;
    }
private:
    std::array<Resource,capacity> pages_{};
    std::size_t count_{};
};
} // namespace rf::gfx::dx12
