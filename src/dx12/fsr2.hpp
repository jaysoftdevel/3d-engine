#pragma once
#include <memory>

struct ID3D12Resource;

namespace rf::gfx::dx12 {
class Device;

class Fsr2 {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Fsr2();
    ~Fsr2();
    bool available() const noexcept;
    bool prepare(Device&,unsigned,unsigned,unsigned,unsigned,float delta,float fov,float nearPlane,float farPlane);
    void disable();
    bool evaluate(ID3D12Resource* color,ID3D12Resource* depth,ID3D12Resource* motion,
                  float jitterU,float jitterV,bool reset);
    unsigned outputSrv() const noexcept;
};
}
