#pragma once

#include <memory>

struct ID3D12Resource;

namespace rf::gfx::dx12 {
class Device;

// One NGX feature per view. Destroy it before its Device.
class Dlss {
public:
    Dlss();
    ~Dlss();
    Dlss(const Dlss&)=delete;
    Dlss& operator=(const Dlss&)=delete;

    bool initialize(Device& gpu);
    bool available() const noexcept;
    const char* status() const noexcept;
    // Before recording scene commands, since changing feature dimensions may
    // require draining uses of the old feature. Disabling retires the output
    // and resets history without blocking on the command queue.
    bool prepare(unsigned renderWidth,unsigned renderHeight,unsigned displayWidth,unsigned displayHeight);
    void disable();

    // Unbind render targets first. NGX may change command list state even on
    // failure. Rebind the engine's descriptor heaps, root signature and constants.
    bool evaluate(ID3D12Resource* hdr,ID3D12Resource* depth,ID3D12Resource* motion,
                  float jitterU,float jitterV,bool reset);
    unsigned outputSrv() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
