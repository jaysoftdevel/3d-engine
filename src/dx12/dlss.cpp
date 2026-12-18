#include "dlss.hpp"

#if defined(JSD_HAS_DLSS)
#include "device.hpp"
#include <nvsdk_ngx_helpers.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#endif

namespace rf::gfx::dx12 {

#if defined(JSD_HAS_DLSS)
namespace {
namespace fs=std::filesystem;
constexpr auto quality=NVSDK_NGX_PerfQuality_Value_MaxQuality;

fs::path applicationDirectory() {
    std::wstring path(32768,L'\0');
    const DWORD count=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
    if (!count || count>=path.size()) return {};
    path.resize(count);
    return fs::path(path).parent_path();
}

fs::path dataDirectory() {
    std::wstring root(32768,L'\0');
    const DWORD count=GetEnvironmentVariableW(L"LOCALAPPDATA",root.data(),DWORD(root.size()));
    if (!count || count>=root.size()) return {};
    root.resize(count);
    if (!fs::path(root).is_absolute()) return {};
    auto directory=fs::path(root)/L"JSD"/L"NGX"/JSD_DLSS_PROJECT_ID;
    fs::create_directories(directory);
    return directory;
}
}

struct Dlss::Impl {
    Device& gpu;
    NVSDK_NGX_Parameter* caps{};
    NVSDK_NGX_Parameter* parameters{};
    NVSDK_NGX_Handle* feature{};
    ComPtr<ID3D12Resource> output;
    Descriptor srv;
    unsigned width{},height{},displayWidth{},displayHeight{};
    bool initialized{},supported{},prepared{},resetHistory{true};
    const char* message="DLSS initialization pending";
    char error[128]{};

    explicit Impl(Device& device):gpu(device) {}
    ~Impl() {
        // Device removal can invalidate the fence during teardown.
        try { releaseFeature(); } catch (...) {
            if (feature) NVSDK_NGX_D3D12_ReleaseFeature(feature);
        }
        if (parameters) NVSDK_NGX_D3D12_DestroyParameters(parameters);
        if (caps) NVSDK_NGX_D3D12_DestroyParameters(caps);
        if (initialized) NVSDK_NGX_D3D12_Shutdown1(gpu.device());
    }

    bool fail(const char* reason,NVSDK_NGX_Result code=NVSDK_NGX_Result_Success) {
        supported=prepared=false;
        message=reason;
        if (NVSDK_NGX_FAILED(code)) {
            std::snprintf(error,sizeof(error),"%s (NGX 0x%08X)",reason,unsigned(code));
            message=error;
        }
        return false;
    }

    bool initialize() {
        const auto adapter=gpu.adapterInfo();
        if (adapter.software || adapter.vendorId!=0x10de)
            return fail("DLSS requires a supported NVIDIA GPU");
        fs::path data;
        try {
            const auto directory=applicationDirectory();
            if (directory.empty() || !fs::is_regular_file(directory/L"nvngx_dlss.dll"))
                return fail("DLSS runtime nvngx_dlss.dll missing beside executable");
            data=dataDirectory();
        } catch (const fs::filesystem_error&) {
            return fail("DLSS runtime or local application data inaccessible");
        }
        if (data.empty()) return fail("DLSS local application data unavailable");
        auto result=NVSDK_NGX_D3D12_Init_with_ProjectID(JSD_DLSS_PROJECT_ID,NVSDK_NGX_ENGINE_TYPE_CUSTOM,
            JSD_DLSS_ENGINE_VERSION,data.c_str(),gpu.device());
        if (NVSDK_NGX_FAILED(result)) return fail("DLSS initialization failed",result);
        initialized=true;
        result=NVSDK_NGX_D3D12_GetCapabilityParameters(&caps);
        if (NVSDK_NGX_FAILED(result) || !caps) return fail("DLSS capability query failed",result);
        int needsUpdate=0,supportedFeature=0;
        NVSDK_NGX_Parameter_GetI(caps,NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,&needsUpdate);
        if (needsUpdate) return fail("DLSS requires a newer NVIDIA driver");
        result=NVSDK_NGX_Parameter_GetI(caps,NVSDK_NGX_Parameter_SuperSampling_Available,&supportedFeature);
        if (NVSDK_NGX_FAILED(result) || !supportedFeature)
            return fail("DLSS Super Resolution unsupported by GPU or driver",result);
        result=NVSDK_NGX_D3D12_AllocateParameters(&parameters);
        if (NVSDK_NGX_FAILED(result) || !parameters) return fail("DLSS parameter allocation failed",result);
        message="DLSS Super Resolution available";
        supported=true;
        return true;
    }

    void retireOutput() {
        if (output) gpu.retire(std::move(output),std::exchange(srv,Descriptor{}));
        prepared=false;
        resetHistory=true;
    }

    void releaseFeature() {
        if (feature) {
            // NGX keeps internal history resources live until the last dispatch finishes.
            gpu.waitIdle();
            NVSDK_NGX_D3D12_ReleaseFeature(feature);
            feature=nullptr;
            // Evaluation writes resource pointers into the parameter map.
            // Do not carry those bindings into a differently sized feature.
            parameters->Reset();
        }
        retireOutput();
    }

    bool allocateOutput() {
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT,D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
            D3D12_MEMORY_POOL_UNKNOWN,1,1};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=displayWidth;
        desc.Height=displayHeight;
        desc.DepthOrArraySize=desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count=1;
        desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(gpu.device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&output))))
            return fail("DLSS output allocation failed");
        try {
            srv=gpu.allocateSrv();
        } catch (const std::runtime_error&) {
            output.Reset();
            return fail("DLSS shader descriptor unavailable");
        }
        gpu.device()->CreateShaderResourceView(output.Get(),nullptr,srv.cpu);
        return true;
    }

    bool prepare(unsigned w,unsigned h,unsigned ow,unsigned oh) {
        if (!supported) return false;
        if ((feature || output) && width==w && height==h && displayWidth==ow && displayHeight==oh) {
            prepared=output || allocateOutput();
            return prepared;
        }
        prepared=false;
        resetHistory=true;
        unsigned optimalW{},optimalH{},maxW{},maxH{},minW{},minH{};
        float sharpness{};
        const auto qualitySize=[](unsigned source,unsigned target) {
            return source && source<target && std::abs(double(source)-double(target)*2.0/3.0)<=1.0;
        };
        if (!qualitySize(w,ow) || !qualitySize(h,oh)) {
            message="DLSS Quality requires a two-thirds render scale";
            return false;
        }
        const auto result=NGX_DLSS_GET_OPTIMAL_SETTINGS(caps,ow,oh,quality,&optimalW,&optimalH,
            &maxW,&maxH,&minW,&minH,&sharpness);
        // The game rounds the fixed Quality scale to whole source pixels.
        const auto accepted=[](unsigned value,unsigned ideal,unsigned minimum,unsigned maximum) {
            return ideal && ((value>=minimum && value<=maximum) ||
                (value+1u>=ideal && value<=ideal+1u));
        };
        if (NVSDK_NGX_FAILED(result) || !accepted(w,optimalW,minW,maxW) || !accepted(h,optimalH,minH,maxH)) {
            message="DLSS Quality unavailable at this resolution";
            return false;
        }
        releaseFeature();
        width=w;
        height=h;
        displayWidth=ow;
        displayHeight=oh;
        prepared=allocateOutput();
        return prepared;
    }

    bool create(ID3D12GraphicsCommandList* list) {
        NVSDK_NGX_DLSS_Create_Params params{};
        params.Feature.InWidth=width;
        params.Feature.InHeight=height;
        params.Feature.InTargetWidth=displayWidth;
        params.Feature.InTargetHeight=displayHeight;
        params.Feature.InPerfQualityValue=quality;
        params.InFeatureCreateFlags=NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
            NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
            NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        const auto result=NGX_D3D12_CREATE_DLSS_EXT(list,1,1,&feature,parameters,&params);
        if (NVSDK_NGX_FAILED(result) || !feature) return fail("DLSS feature creation failed",result);
        return true;
    }

    bool evaluate(ID3D12Resource* hdr,ID3D12Resource* depth,ID3D12Resource* motion,
                  float jitterU,float jitterV,bool reset) {
        if (!prepared) return false;
        if (!hdr || !depth || !motion || !std::isfinite(jitterU) || !std::isfinite(jitterV)) {
            message="DLSS frame inputs unavailable";
            resetHistory=true;
            return false;
        }
        auto* list=gpu.commands();
        if (!feature && !create(list)) return false;
        NVSDK_NGX_D3D12_DLSS_Eval_Params params{};
        params.Feature.pInColor=hdr;
        params.Feature.pInOutput=output.Get();
        params.pInDepth=depth;
        params.pInMotionVectors=motion;
        params.InRenderSubrectDimensions.Width=width;
        params.InRenderSubrectDimensions.Height=height;
        // JSD stores the projected image displacement in top-left UV space.
        // NGX uses the same axes, with offsets measured in source pixels.
        params.InJitterOffsetX=jitterU*float(width);
        params.InJitterOffsetY=jitterV*float(height);
        params.InMVScaleX=params.InMVScaleY=1.f;
        params.InPreExposure=params.InExposureScale=1.f;
        params.InReset=reset || resetHistory;

        const auto pixel=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        const auto sampledDepth=D3D12_RESOURCE_STATE_DEPTH_READ | pixel;
        const auto compute=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const auto writable=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        gpu.transition(hdr,pixel,compute);
        gpu.transition(depth,sampledDepth,compute);
        gpu.transition(motion,pixel,compute);
        gpu.transition(output.Get(),pixel,writable);
        const auto result=NGX_D3D12_EVALUATE_DLSS_EXT(list,feature,parameters,&params);
        // Restore the exact input states even when the caller must fall back to TAA.
        gpu.transition(output.Get(),writable,pixel);
        gpu.transition(motion,compute,pixel);
        gpu.transition(depth,compute,sampledDepth);
        gpu.transition(hdr,compute,pixel);
        if (NVSDK_NGX_FAILED(result)) return fail("DLSS evaluation failed",result);
        resetHistory=false;
        message="DLSS Super Resolution active (Quality)";
        return true;
    }
};

bool Dlss::initialize(Device& gpu) {
    if (impl) return available();
    impl=std::make_unique<Impl>(gpu);
    return impl->initialize();
}
bool Dlss::available() const noexcept { return impl && impl->supported; }
const char* Dlss::status() const noexcept { return impl?impl->message:"DLSS initialization pending"; }
bool Dlss::prepare(unsigned w,unsigned h,unsigned ow,unsigned oh) {
    return impl && impl->prepare(w,h,ow,oh);
}
void Dlss::disable() {
    if (!impl) return;
    if (impl->prepared) impl->message="DLSS Super Resolution available";
    // The feature cannot be released until its last dispatch finishes. Keep
    // it for reuse, but return the display-sized output through the GPU fence.
    impl->retireOutput();
}
bool Dlss::evaluate(ID3D12Resource* hdr,ID3D12Resource* depth,ID3D12Resource* motion,
                    float jitterU,float jitterV,bool reset) {
    return impl && impl->evaluate(hdr,depth,motion,jitterU,jitterV,reset);
}
unsigned Dlss::outputSrv() const noexcept { return impl?impl->srv.index:~0u; }

#else

struct Dlss::Impl {};
bool Dlss::initialize(Device&) { return false; }
bool Dlss::available() const noexcept { return false; }
const char* Dlss::status() const noexcept { return "DLSS SDK disabled in this build"; }
bool Dlss::prepare(unsigned,unsigned,unsigned,unsigned) { return false; }
void Dlss::disable() {}
bool Dlss::evaluate(ID3D12Resource*,ID3D12Resource*,ID3D12Resource*,float,float,bool) { return false; }
unsigned Dlss::outputSrv() const noexcept { return ~0u; }

#endif

Dlss::Dlss()=default;
Dlss::~Dlss()=default;
}
