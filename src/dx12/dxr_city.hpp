#pragma once
#include "device.hpp"
#include <vector>

namespace rf::gfx::dx12 {

// A city is submitted once per load. No address or descriptor can be
// overwritten until all earlier frame fences referencing it have retired.
class DxrCity {
    std::vector<ReflectionBox> source_;
    ComPtr<ID3D12Resource> cube_,city_,surfaces_;
    Descriptor cityView_,surfaceView_;
    std::uint64_t bytes_{};
    bool failed_{};
    void build(Device&);
    void discard(Device&);
public:
    void replace(Device&,std::span<const ReflectionBox> geometry);
    void suspend(Device&);
    bool ensure(Device&);
    unsigned instances() const { return city_?static_cast<unsigned>(source_.size()):0u; }
    std::uint64_t bytes() const { return bytes_; }
    unsigned sceneIndex() const { return cityView_.index; }
    unsigned surfaceIndex() const { return surfaceView_.index; }
};
}
