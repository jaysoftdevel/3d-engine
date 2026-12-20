#include "fsr2.hpp"
#include "device.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
#include <utility>
#if defined(JSD_HAS_FSR2)
#include <ffx_fsr2.h>
#include <dx12/ffx_fsr2_dx12.h>
#endif

namespace rf::gfx::dx12 {
#if defined(JSD_HAS_FSR2)
struct Fsr2::Impl {
    Device& gpu;
    FfxFsr2Context context{};
    std::vector<std::byte> scratch;
    ComPtr<ID3D12Resource> output;
    Descriptor srv{};
    unsigned w{},h{},ow{},oh{};
    float dt{},fov{},nearZ{},farZ{};
    bool initialized{},failed{},reset=true;
    explicit Impl(Device& device):gpu(device) {}
    void release() {
        if (initialized) {
            gpu.waitIdle();
            ffxFsr2ContextDestroy(&context);
            initialized=false;
        }
        if (output) gpu.retire(std::move(output),std::exchange(srv,Descriptor{}));
        reset=true;
    }
    ~Impl() { try { release(); } catch (...) {} }
    bool create(unsigned width,unsigned height) {
        release();
        ow=width;
        oh=height;
        FfxFsr2ContextDescription desc{};
        desc.flags=FFX_FSR2_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR2_ENABLE_AUTO_EXPOSURE |
            FFX_FSR2_ENABLE_DEPTH_INVERTED | FFX_FSR2_ENABLE_DYNAMIC_RESOLUTION;
        desc.displaySize={ow,oh};
        desc.maxRenderSize=desc.displaySize;
        desc.device=ffxGetDeviceDX12(gpu.device());
        scratch.assign(ffxFsr2GetScratchMemorySizeDX12(),std::byte{});
        if (ffxFsr2GetInterfaceDX12(&desc.callbacks,gpu.device(),scratch.data(),scratch.size())!=FFX_OK)
            return false;
        if (ffxFsr2ContextCreate(&context,&desc)!=FFX_OK) return false;
        initialized=true;
        D3D12_RESOURCE_DESC tex{};
        tex.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        tex.Width=ow;
        tex.Height=oh;
        tex.DepthOrArraySize=tex.MipLevels=1;
        tex.SampleDesc.Count=1;
        tex.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        tex.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT,D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
            D3D12_MEMORY_POOL_UNKNOWN,1,1};
        if (FAILED(gpu.device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&tex,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&output)))) return false;
        srv=gpu.allocateSrv();
        gpu.device()->CreateShaderResourceView(output.Get(),nullptr,srv.cpu);
        return true;
    }
};
bool Fsr2::available() const noexcept { return !impl || !impl->failed; }
bool Fsr2::prepare(Device& gpu,unsigned w,unsigned h,unsigned ow,unsigned oh,float delta,float fov,
                  float nearPlane,float farPlane) {
    if (!available() || !w || !h || w>ow || h>oh || nearPlane<=0 || farPlane<=nearPlane) return false;
    if (!impl) impl=std::make_unique<Impl>(gpu);
    auto& p=*impl;
    if (!p.initialized || p.ow!=ow || p.oh!=oh) {
        try {
            if (!p.create(ow,oh)) p.failed=true;
        } catch (const std::exception&) {
            if (FAILED(gpu.device()->GetDeviceRemovedReason())) throw;
            p.failed=true;
        }
        if (p.failed) {
            p.release();
            std::fprintf(stderr,"[JSD D3D12] FSR 2 initialization failed. Using engine TAA.\n");
            return false;
        }
        std::fprintf(stderr,"[JSD D3D12] AMD FSR 2 active at %ux%u output.\n",ow,oh);
    }
    p.w=w; p.h=h;
    p.dt=std::clamp(delta*1000.f,1.f,200.f);
    p.fov=fov; p.nearZ=nearPlane; p.farZ=farPlane;
    return true;
}
void Fsr2::disable() {
    // Preserve the history allocation across brief returns to native resolution.
    if (impl) impl->reset=true;
}
unsigned Fsr2::outputSrv() const noexcept { return impl?impl->srv.index:~0u; }
bool Fsr2::evaluate(ID3D12Resource* color,ID3D12Resource* depth,ID3D12Resource* motion,
                    float jitterU,float jitterV,bool reset) {
    if (!impl || !impl->initialized || !color || !depth || !motion) return false;
    auto& p=*impl;
    auto& gpu=p.gpu;
    auto* ctx=&p.context;
    FfxFsr2DispatchDescription d{};
    d.commandList=ffxGetCommandListDX12(gpu.commands());
    d.color=ffxGetResourceDX12(ctx,color,L"Scene HDR");
    d.depth=ffxGetResourceDX12(ctx,depth,L"Reversed depth");
    d.motionVectors=ffxGetResourceDX12(ctx,motion,L"Motion in render pixels");
    d.output=ffxGetResourceDX12(ctx,p.output.Get(),L"FSR 2 output",FFX_RESOURCE_STATE_UNORDERED_ACCESS);
    d.exposure=d.reactive=d.transparencyAndComposition=ffxGetResourceDX12(ctx,nullptr);
    d.jitterOffset={jitterU*float(p.w),jitterV*float(p.h)};
    d.motionVectorScale={1.f,1.f};
    d.renderSize={p.w,p.h};
    d.frameTimeDelta=p.dt;
    d.preExposure=1.f;
    d.reset=reset || p.reset;
    // The raster projection has finite, reversed near and far depth.
    d.cameraNear=p.farZ;
    d.cameraFar=p.nearZ;
    d.cameraFovAngleVertical=p.fov;
    d.viewSpaceToMetersFactor=1.f;
    const auto pixel=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const auto sampledDepth=D3D12_RESOURCE_STATE_DEPTH_READ | pixel;
    const auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    gpu.transition(color,pixel,read);
    gpu.transition(depth,sampledDepth,read);
    gpu.transition(motion,pixel,read);
    gpu.transition(p.output.Get(),pixel,write);
    const auto result=ffxFsr2ContextDispatch(ctx,&d);
    gpu.transition(p.output.Get(),write,pixel);
    gpu.transition(motion,read,pixel);
    gpu.transition(depth,read,sampledDepth);
    gpu.transition(color,read,pixel);
    p.failed=result!=FFX_OK;
    if (p.failed) std::fprintf(stderr,"[JSD D3D12] FSR 2 dispatch failed. Using engine TAA.\n");
    p.reset=p.failed;
    return !p.failed;
}
#else
struct Fsr2::Impl {};
bool Fsr2::available() const noexcept { return false; }
bool Fsr2::prepare(Device&,unsigned,unsigned,unsigned,unsigned,float,float,float,float) { return false; }
void Fsr2::disable() {}
bool Fsr2::evaluate(ID3D12Resource*,ID3D12Resource*,ID3D12Resource*,float,float,bool) { return false; }
unsigned Fsr2::outputSrv() const noexcept { return ~0u; }
#endif
Fsr2::Fsr2()=default;
Fsr2::~Fsr2()=default;
}
