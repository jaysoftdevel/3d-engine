#include "scene_state.hpp"
#include "dx12_shaders.hpp"

#include <cstddef>
#include <cstdio>

namespace rf::gfx::dx12 {

namespace {
template<std::size_t N> D3D12_SHADER_BYTECODE bytecode(const std::array<unsigned char,N>& shader) {
    return {shader.data(),shader.size()};
}
D3D12_STATIC_SAMPLER_DESC sampler(unsigned index,D3D12_FILTER filter,D3D12_TEXTURE_ADDRESS_MODE address) {
    D3D12_STATIC_SAMPLER_DESC result{};
    result.Filter=filter;
    result.AddressU=result.AddressV=result.AddressW=address;
    result.MaxAnisotropy=1;
    result.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    result.MaxLOD=D3D12_FLOAT32_MAX;
    result.ShaderRegister=index;
    result.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
    return result;
}
ComPtr<ID3D12RootSignature> createRoot(Device& gpu,std::uint64_t& key) {
    std::array<D3D12_ROOT_PARAMETER1,9> definitions{};
    definitions[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
    definitions[0].Descriptor={0,0,D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE};
    definitions[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    definitions[1].Constants={1,0,1};
    for (unsigned i=0;i<definitions.size()-2u;++i) {
        definitions[i+2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        definitions[i+2].Descriptor={i,0,D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE};
    }
    std::array samplers{
        sampler(0,D3D12_FILTER_ANISOTROPIC,D3D12_TEXTURE_ADDRESS_MODE_WRAP),
        sampler(1,D3D12_FILTER_MIN_MAG_MIP_LINEAR,D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
        sampler(2,D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT,D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
        sampler(3,D3D12_FILTER_MIN_MAG_MIP_LINEAR,D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
        sampler(4,D3D12_FILTER_MIN_MAG_MIP_LINEAR,D3D12_TEXTURE_ADDRESS_MODE_WRAP),
        sampler(5,D3D12_FILTER_ANISOTROPIC,D3D12_TEXTURE_ADDRESS_MODE_WRAP),
        sampler(6,D3D12_FILTER_ANISOTROPIC,D3D12_TEXTURE_ADDRESS_MODE_WRAP),
        sampler(7,D3D12_FILTER_ANISOTROPIC,D3D12_TEXTURE_ADDRESS_MODE_WRAP)
    };
    samplers[0].MaxAnisotropy=16;
    samplers[5].MaxAnisotropy=2;
    samplers[6].MaxAnisotropy=4;
    samplers[7].MaxAnisotropy=8;
    samplers[2].ComparisonFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
    samplers[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
    samplers[2].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
    samplers[3].AddressU=D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc{};
    desc.Version=D3D_ROOT_SIGNATURE_VERSION_1_1;
    desc.Desc_1_1={static_cast<unsigned>(definitions.size()),definitions.data(),
        static_cast<unsigned>(samplers.size()),samplers.data(),
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT|
        D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED};
    ComPtr<ID3DBlob> serialized,errors;
    const auto status=D3D12SerializeVersionedRootSignature(&desc,&serialized,&errors);
    if (FAILED(status) && errors) throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
    require(status,"Serialize scene root signature");
    key=PipelineCache::fingerprint({static_cast<const std::byte*>(serialized->GetBufferPointer()),
        serialized->GetBufferSize()});
    ComPtr<ID3D12RootSignature> root;
    require(gpu.device()->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),
        IID_PPV_ARGS(&root)),"Create scene root signature");
    return root;
}

enum class Depth { Off,Read,Write,Shadow,Sky };
using Blend=AlphaMode;
enum class Attachment { Color, ReflectionSurface, Motion, ReflectionSurfaceMotion, PreserveAlpha, OccludedLighting };
ComPtr<ID3D12PipelineState> makePipeline(SceneState& state,std::string_view name,D3D12_SHADER_BYTECODE vertex,
    D3D12_SHADER_BYTECODE pixel,DXGI_FORMAT format,Depth depth,Blend blend=Blend::Opaque,
    bool layout=false,bool twoSided=false,bool wireframe=false,Attachment attachment=Attachment::Color) {
    static constexpr D3D12_INPUT_ELEMENT_DESC columns[]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,
        0,offsetof(Vertex,p),D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,offsetof(Vertex,n),D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,offsetof(Vertex,c),D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,offsetof(Vertex,u),D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature=state.root.Get();
    desc.VS=vertex;
    desc.PS=pixel;
    if (layout) desc.InputLayout={columns,static_cast<unsigned>(std::size(columns))};
    desc.SampleMask=~0u;
    desc.SampleDesc.Count=1;
    desc.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    if (format!=DXGI_FORMAT_UNKNOWN) {
        desc.NumRenderTargets=1;
        desc.RTVFormats[0]=format;
    }
    desc.RasterizerState.FillMode=wireframe?D3D12_FILL_MODE_WIREFRAME:D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode=layout && !twoSided?D3D12_CULL_MODE_BACK:D3D12_CULL_MODE_NONE;
    desc.RasterizerState.FrontCounterClockwise=TRUE;
    desc.RasterizerState.DepthClipEnable=TRUE;
    if (depth==Depth::Shadow) {
        desc.RasterizerState.DepthBias=32;
        desc.RasterizerState.SlopeScaledDepthBias=1.2f;
    }
    const auto stencil=D3D12_DEPTH_STENCILOP_DESC{D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,
        D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
    desc.DepthStencilState.FrontFace=desc.DepthStencilState.BackFace=stencil;
    desc.DepthStencilState.StencilReadMask=desc.DepthStencilState.StencilWriteMask=0xff;
    desc.DepthStencilState.DepthEnable=depth!=Depth::Off;
    desc.DepthStencilState.DepthWriteMask=depth==Depth::Write || depth==Depth::Shadow?
        D3D12_DEPTH_WRITE_MASK_ALL:D3D12_DEPTH_WRITE_MASK_ZERO;
    desc.DepthStencilState.DepthFunc=depth==Depth::Shadow?D3D12_COMPARISON_FUNC_LESS_EQUAL:
        depth==Depth::Sky?D3D12_COMPARISON_FUNC_EQUAL:D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    if (depth!=Depth::Off) desc.DSVFormat=depthFormat;
    auto& output=desc.BlendState.RenderTarget[0];
    output.BlendEnable=blend==Blend::Blend || blend==Blend::Additive;
    output.SrcBlend=output.BlendEnable?D3D12_BLEND_SRC_ALPHA:D3D12_BLEND_ONE;
    output.DestBlend=blend==Blend::Additive?D3D12_BLEND_ONE:blend==Blend::Blend?
        D3D12_BLEND_INV_SRC_ALPHA:D3D12_BLEND_ZERO;
    output.BlendOp=output.BlendOpAlpha=D3D12_BLEND_OP_ADD;
    output.SrcBlendAlpha=D3D12_BLEND_ONE;
    output.DestBlendAlpha=D3D12_BLEND_ZERO;
    output.LogicOp=D3D12_LOGIC_OP_NOOP;
    output.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
    if (attachment==Attachment::ReflectionSurface || attachment==Attachment::ReflectionSurfaceMotion)
        desc.RTVFormats[desc.NumRenderTargets++]=reflectionSurfaceFormat;
    if (attachment==Attachment::Motion || attachment==Attachment::ReflectionSurfaceMotion)
        desc.RTVFormats[desc.NumRenderTargets++]=hdrFormat;
    if (desc.NumRenderTargets>1) {
        desc.BlendState.IndependentBlendEnable=TRUE;
        for (unsigned index=1;index<desc.NumRenderTargets;++index)
            desc.BlendState.RenderTarget[index]=output;
    }
    if (attachment==Attachment::OccludedLighting) {
        output.BlendEnable=TRUE;
        // compositeOcclusionPs supplies reflection RGB and scalar visibility.
        output.SrcBlend=output.DestBlend=D3D12_BLEND_SRC_ALPHA;
    }
    if (attachment==Attachment::PreserveAlpha || attachment==Attachment::OccludedLighting)
        output.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    return state.cache.create(name,desc,state.rootKey);
}

bool needsMotionPipelines(const GraphicsSettings& settings) {
    return settings.antiAliasing==AntiAliasing::TAA || (!settings.wireframe && settings.motionBlur!=Quality::Off);
}
}

SceneState::SceneState(Device& device,const GraphicsSettings& settings,const RendererStartup& options,
    ShaderCacheStatistics& stats):gpu(device),cache(device,options,stats),root(createRoot(gpu,rootKey)) {
    const bool all=options.warmup==ShaderWarmup::All;
    deferredWarmup=all && options.deferOptionalWarmup;
    const bool eager=all && !deferredWarmup;
    const bool warmShadows=eager || settings.shadows!=Quality::Off;
    const bool warmReflections=eager || settings.reflections!=Quality::Off;
    const bool warmOpaqueMotion=eager || needsMotionPipelines(settings);
    const unsigned meshCount=settings.wireframe?16u:8u;
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 waves{};
    const bool shadowTiles=gpu.supportsAsyncCompute() &&
        SUCCEEDED(gpu.device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1,&waves,sizeof(waves))) &&
        waves.WaveOps && waves.WaveLaneCountMin<=32u && waves.WaveLaneCountMax>=32u;
    const unsigned planned=14u+(gpu.supportsAsyncCompute()?2u:0u)+(shadowTiles?1u:0u)+
        meshCount*5u/2u+static_cast<unsigned>(particlePipelines.size())+
        (warmShadows?static_cast<unsigned>(shadowPipelines.size()):0u)+
        (warmReflections?static_cast<unsigned>(reflectionSurfacePipelines.size()):0u)+
        (warmOpaqueMotion?meshCount/2u:0u)+
        (warmOpaqueMotion && warmReflections?static_cast<unsigned>(reflectiveMotionPipelines.size()):0u);
    const auto progress=[&] {
        if (options.progress) options.progress({"Preparing Direct3D 12 pipelines",stats.loaded+stats.compiled,
            stats.loaded,stats.compiled,stats.enabled,planned});
    };
    progress();
    D3D12_COMPUTE_PIPELINE_STATE_DESC fog{};
    fog.pRootSignature=root.Get();
    fog.CS=bytecode(integrateFogCs);
    integrateFog=cache.create("fog-integration",fog,rootKey);
    progress();
    if (gpu.supportsAsyncCompute()) {
        try {
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature=root.Get();
            compute.CS=bytecode(ambientOcclusionCs);
            computeOcclusion=cache.create("ambient-occlusion-compute",compute,rootKey);
            compute.CS=bytecode(particleSetupCs);
            computeParticles=cache.create("particle-setup-compute",compute,rootKey);
            if (shadowTiles) {
                compute.CS=bytecode(shadowBoundsCs);
                computeShadowBounds=cache.create("shadow-bounds-wave32",compute,rootKey);
            }
        } catch (const std::exception& e) {
            if (FAILED(gpu.device()->GetDeviceRemovedReason())) throw;
            std::fprintf(stderr,"Using serial shader fallback for unavailable compute pipelines. %s\n",e.what());
        }
        progress();
    }
    sky=makePipeline(*this,"sky",bytecode(fullscreenVs),bytecode(skyPs),hdrFormat,Depth::Sky);
    progress();
    bloomPrefilter=makePipeline(*this,"bloom-prefilter",bytecode(fullscreenVs),bytecode(bloomPrefilterPs),hdrFormat,Depth::Off);
    progress();
    bloom=makePipeline(*this,"bloom",bytecode(fullscreenVs),bytecode(bloomPs),hdrFormat,Depth::Off);
    progress();
    auto resolveShader=bytecode(resolvePs);
#ifdef JSD_D3D12_AGILITY
    if (gpu.adapterInfo().d3d12ShaderModel>=0x6a) resolveShader=bytecode(resolvePs610);
#endif
    resolve=makePipeline(*this,"resolve",bytecode(fullscreenVs),resolveShader,outputFormat,Depth::Off);
    if (gpu.hdr10())
        resolveHdr10=makePipeline(*this,"resolve-pq",bytecode(fullscreenVs),resolveShader,
            DXGI_FORMAT_R10G10B10A2_UNORM,Depth::Off);
    progress();
    temporalResolve=makePipeline(*this,"temporal-reconstruct",bytecode(fullscreenVs),bytecode(temporalPs),hdrFormat,Depth::Off);
    progress();
    motionResolve=makePipeline(*this,"motion-filter",bytecode(fullscreenVs),bytecode(motionResolvePs),hdrFormat,Depth::Off);
    progress();
    traceReflection=makePipeline(*this,"screen-reflection-trace",bytecode(fullscreenVs),bytecode(screenReflectionPs),
        hdrFormat,Depth::Off);
    progress();
    compositeReflection=makePipeline(*this,"screen-reflection-composite",bytecode(fullscreenVs),
        bytecode(compositeReflectionPs),hdrFormat,Depth::Off,Blend::Additive,false,false,false,Attachment::PreserveAlpha);
    reduceReflectionDepth=makePipeline(*this,"reflection-depth-reduction",bytecode(fullscreenVs),
        bytecode(reduceReflectionDepthPs),DXGI_FORMAT_R32_FLOAT,Depth::Off);
    progress();
    luminancePipeline=makePipeline(*this,"luminance-tiles",bytecode(fullscreenVs),bytecode(luminanceTilesPs),
        hdrFormat,Depth::Off);
    progress();
    meterPipeline=makePipeline(*this,"exposure-meter",bytecode(fullscreenVs),bytecode(exposureMeterPs),
        hdrFormat,Depth::Off);
    progress();
    traceOcclusion=makePipeline(*this,"ambient-occlusion",bytecode(fullscreenVs),bytecode(ambientOcclusionPs),
        hdrFormat,Depth::Off);
    progress();
    compositeOcclusion=makePipeline(*this,"occluded-lighting-composite",bytecode(fullscreenVs),
        bytecode(compositeOcclusionPs),hdrFormat,Depth::Off,Blend::Opaque,false,false,false,Attachment::OccludedLighting);
    progress();
    // Opaque, alpha-mask (foliage), and both kinds of transparent material are used in normal driving.
    for (unsigned index=0;index<meshCount;++index) {
        pipeline(index);
        progress();
        if ((index&4u)==0) {
            cameraDepthPipeline(index);
            progress();
            motionPipeline(index);
            progress();
            pipeline(index,true);
            progress();
            if (warmOpaqueMotion) {
                opaqueMotionPipeline(index,false);
                progress();
            }
        }
    }
    if (warmShadows) for (unsigned index=0;index<shadowPipelines.size();++index) {
        shadowPipeline(index);
        progress();
    }
    if (warmReflections) for (unsigned index=0;index<reflectionSurfacePipelines.size();++index) {
        reflectionPipeline(index,index<4u);
        progress();
    }
    if (warmOpaqueMotion && warmReflections)
        for (unsigned index=0;index<reflectiveMotionPipelines.size();++index) {
            opaqueMotionPipeline(index,true);
            progress();
        }
    for (unsigned index=0;index<particlePipelines.size();++index) {
        particlePipeline(index);
        progress();
    }
    if (options.progress) options.progress({"Graphics ready",planned,stats.loaded,stats.compiled,stats.enabled,planned});
}

void SceneState::warmupDeferredPipelines(ShaderCacheStatistics& stats,
    const std::function<void(const ShaderBuildProgress&)>& progress) {
    if (!deferredWarmup) return;
    enum class Family { Shadow, Reflection, Motion, ReflectedMotion };
    struct Pending { Family family; unsigned variant; };
    std::vector<Pending> pending;
    const auto append=[&](auto pipelines,Family family) {
        for (unsigned index=0;index<pipelines.size();++index)
            if (!pipelines[index]) pending.push_back({family,index});
    };
    append(std::span(shadowPipelines),Family::Shadow);
    append(std::span(reflectionSurfacePipelines),Family::Reflection);
    append(std::span(opaqueMotionPipelines).first(meshPipelines[8]?opaqueMotionPipelines.size():4u),Family::Motion);
    append(std::span(reflectiveMotionPipelines),Family::ReflectedMotion);
    if (pending.empty()) {
        deferredWarmup=false;
        return;
    }
    const unsigned planned=static_cast<unsigned>(pending.size());
    const unsigned initiallyCached=stats.loaded,initiallyCompiled=stats.compiled;
    const auto notify=[&](unsigned completed) {
        if (progress) progress({"Preparing driving pipelines",completed,stats.loaded-initiallyCached,
            stats.compiled-initiallyCompiled,stats.enabled,planned});
    };
    notify(0);
    unsigned completed=0;
    for (const auto& job:pending) {
        switch (job.family) {
        case Family::Shadow: shadowPipeline(job.variant); break;
        case Family::Reflection: reflectionPipeline(job.variant,job.variant<4u); break;
        case Family::Motion: opaqueMotionPipeline(job.variant<4u?job.variant:job.variant+4u,false); break;
        case Family::ReflectedMotion: opaqueMotionPipeline(job.variant,true); break;
        }
        notify(++completed);
    }
    deferredWarmup=false;
}

void SceneState::prepareConfiguredPipelines(const GraphicsSettings& settings) {
    if (settings.shadows!=Quality::Off)
        for (unsigned index=0;index<shadowPipelines.size();++index) shadowPipeline(index);
    if (settings.reflections!=Quality::Off)
        for (unsigned index=0;index<reflectionSurfacePipelines.size();++index) reflectionPipeline(index,index<4u);
    if (needsMotionPipelines(settings)) {
        const bool reflective=settings.reflections!=Quality::Off && !settings.wireframe;
        for (unsigned index=0;index<4;++index) {
            opaqueMotionPipeline(index+(settings.wireframe?8u:0u),false);
            if (reflective) opaqueMotionPipeline(index,true);
        }
    }
    if (settings.worldRayReflections || settings.worldRayShadows) {
        // Warm both common depth layouts while loading a city or changing
        // presets. First contact-shadow use must not compile a new MRT layout.
        const bool reflective=settings.reflections!=Quality::Off;
        const auto warm=[&](bool prepass) {
            prepareRays(settings.worldRayShadows,settings.worldRayReflections,prepass,
                needsMotionPipelines(settings),reflective);
            dxrSurface=false;
        };
        warm(false);
        if (settings.worldRayShadows &&
            (settings.shadows>=Quality::High || settings.textureQuality!=TextureQuality::Lowest)) warm(true);
        if (settings.worldRayReflections && !dxrBlocked && settings.reflections>=Quality::High)
            prepareWaveDepth();
    }
    if (!settings.wireframe) return;
    for (unsigned index=8;index<meshPipelines.size();++index) {
        pipeline(index);
        if ((index&4u)!=0) continue;
        cameraDepthPipeline(index);
        motionPipeline(index);
        pipeline(index,true);
    }
}

bool SceneState::prepareRays(bool shadow,bool reflection,bool prepass,bool motion,bool reflective) {
    dxrSurface=false;
    if (dxrBlocked || (!shadow && !reflection)) return false;
    try {
        // Create the exact MRT and depth layout before starting any draw. An
        // unsupported variant can still fall back for the entire current frame.
        if (reflection && !dxrTrace)
            dxrTrace=makePipeline(*this,"dxr-reflection-trace",bytecode(fullscreenVs),
                bytecode(dxr_screenReflectionPs),hdrFormat,Depth::Off);
        dxrSurface=shadow;
        if (shadow) {
            for (unsigned index=0;index<4;++index) {
                if (motion && !prepass) opaqueMotionPipeline(index,reflective);
                else if (reflective) reflectionPipeline(index,prepass);
                else pipeline(index,prepass);
            }
        }
        return true;
    } catch (const std::exception& e) {
        dxrSurface=false;
        dxrBlocked=true;
        if (FAILED(gpu.device()->GetDeviceRemovedReason())) throw;
        std::fprintf(stderr,"DXR pipelines disabled. %s\n",e.what());
        return false;
    }
}

bool SceneState::prepareWaveDepth() {
    if (waveDepthChecked) return waveDepth.Get()!=nullptr;
    waveDepthChecked=true;
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 waves{};
    if (FAILED(gpu.device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1,&waves,sizeof(waves))) ||
        !waves.WaveOps || waves.WaveLaneCountMin>32 || waves.WaveLaneCountMax<32) return false;
    try {
        D3D12_COMPUTE_PIPELINE_STATE_DESC description{};
        description.pRootSignature=root.Get();
        description.CS=bytecode(reduceReflectionDepthCs);
        waveDepth=cache.create("reflection-depth-wave32",description,rootKey);
        return true;
    } catch (const std::exception& e) {
        if (FAILED(gpu.device()->GetDeviceRemovedReason())) throw;
        std::fprintf(stderr,"Using raster reflection depth reduction. %s\n",e.what());
        return false;
    }
}

bool SceneState::prepareDlssPipelines() {
    if (dlssBlocked) return false;
    try {
        if (!dlssVelocity) dlssVelocity=makePipeline(*this,"dlss-motion",bytecode(fullscreenVs),
            bytecode(dlssMotionPs),DXGI_FORMAT_R16G16_FLOAT,Depth::Off);
        if (!dlssPublish) dlssPublish=makePipeline(*this,"dlss-publish",bytecode(fullscreenVs),
            bytecode(dlssPublishPs),hdrFormat,Depth::Off);
        return true;
    } catch (const std::exception& e) {
        dlssBlocked=true;
        if (FAILED(gpu.device()->GetDeviceRemovedReason())) throw;
        std::fprintf(stderr,"DLSS pipelines disabled. %s\n",e.what());
        return false;
    }
}

SceneState::~SceneState() {
    try {
        dxrCity.suspend(gpu);
        dlssMotionTarget.release(gpu);
        scene.release(gpu);
        preview.release(gpu);
        froxels.release(gpu);
        particleAxes.release(gpu);
        shadowBounds.release(gpu);
        if (temporal.motion.color) gpu.retire(std::move(temporal.motion.color),temporal.motion.srv);
        for (auto& history:temporal.history)
            if (history.color) gpu.retire(std::move(history.color),history.srv);
        sun.release(gpu);
        sunFar.release(gpu);
        if (bloomPrefilterTarget.color) gpu.retire(std::move(bloomPrefilterTarget.color),bloomPrefilterTarget.srv);
        if (bloomTarget.color) gpu.retire(std::move(bloomTarget.color),bloomTarget.srv);
        motionFiltered.release(gpu);
        reflectionSurface.release(gpu);
        reflectionDepthFine.release(gpu);
        reflectionDepthCoarse.release(gpu);
        for (auto& trace:reflections.traces) trace.release(gpu);
        exposureTiles.release(gpu);
        for (auto& meter:exposureMeters) meter.release(gpu);
        for (auto& target:occlusion.targets) target.release(gpu);
    } catch (...) {}
}

ID3D12PipelineState* SceneState::reflectionPipeline(unsigned index,bool depthReadOnly) {
    auto& handle=(dxrSurface?dxrSurfacePipelines:reflectionSurfacePipelines)[(index&3u)+(depthReadOnly?0u:4u)];
    if (!handle) {
        const bool cutout=(index&2u)!=0;
        const auto pixel=dxrSurface?
            (cutout?bytecode(dxr_reflectionSurfaceMaskPs):bytecode(dxr_reflectionSurfacePs)):
            (cutout?bytecode(reflectionSurfaceMaskPs):bytecode(reflectionSurfacePs));
        handle=makePipeline(*this,std::string(dxrSurface?"dxr-":"")+(depthReadOnly?"reflection-surface-":"reflection-write-depth-")+std::to_string(index&3u),
            bytecode(sceneVs),pixel,hdrFormat,depthReadOnly?Depth::Read:Depth::Write,Blend::Opaque,true,
            (index&1u)!=0,false,Attachment::ReflectionSurface);
    }
    return handle.Get();
}

ID3D12PipelineState* SceneState::pipeline(unsigned index,bool depthReadOnly) {
    const auto alpha=static_cast<AlphaMode>((index/2)%4);
    const bool blended=alpha==AlphaMode::Blend || alpha==AlphaMode::Additive;
    const bool readVariant=depthReadOnly && !blended;
    const bool ray=dxrSurface && !blended && index<4u;
    auto& handle=ray?(readVariant?dxrRead[index]:dxrMesh[index]):
        readVariant?readDepthPipelines[(index&3u)+(index>=8u?4u:0u)]:meshPipelines[index];
    if (!handle) {
        const bool cutout=alpha==AlphaMode::Mask;
        const auto pixel=ray?(cutout?bytecode(dxr_sceneMaskPs):bytecode(dxr_scenePs)):
            (cutout?bytecode(sceneMaskPs):bytecode(scenePs));
        handle=makePipeline(*this,std::string(ray?"dxr-":"")+(readVariant?"mesh-read-depth-":"mesh-")+std::to_string(index),
            bytecode(sceneVs),pixel,hdrFormat,
            blended || readVariant?Depth::Read:Depth::Write,blended?alpha:Blend::Opaque,true,(index&1)!=0,index>=8);
    }
    return handle.Get();
}

ID3D12PipelineState* SceneState::cameraDepthPipeline(unsigned index) {
    auto& handle=cameraDepthPipelines[(index&3u)+(index>=8u?4u:0u)];
    if (!handle) {
        const bool cutout=(index&2u)!=0;
        handle=makePipeline(*this,"camera-depth-"+std::to_string(index),
            cutout?bytecode(sceneVs):bytecode(solidDepthVs),
            cutout?bytecode(cameraDepthPs):D3D12_SHADER_BYTECODE{},DXGI_FORMAT_UNKNOWN,Depth::Write,
            Blend::Opaque,true,(index&1u)!=0,index>=8u);
    }
    return handle.Get();
}

ID3D12PipelineState* SceneState::motionPipeline(unsigned index) {
    auto& handle=motionPipelines[(index&3u)+(index>=8u?4u:0u)];
    if (!handle) {
        const bool cutout=(index&2u)!=0;
        const auto vertex=cutout?bytecode(motionVs):bytecode(solidMotionVs);
        const auto pixel=cutout?bytecode(motionMaskPs):bytecode(motionPs);
        handle=makePipeline(*this,"camera-motion-"+std::to_string(index),vertex,pixel,hdrFormat,Depth::Write,
            Blend::Opaque,true,(index&1u)!=0,index>=8u);
    }
    return handle.Get();
}

ID3D12PipelineState* SceneState::opaqueMotionPipeline(unsigned index,bool reflective) {
    const bool ray=dxrSurface && index<4u;
    auto& handle=ray?(reflective?dxrReflectiveMotion[index]:dxrOpaqueMotion[index]):
        reflective?reflectiveMotionPipelines[index&3u]:
        opaqueMotionPipelines[(index&3u)+(index>=8u?4u:0u)];
    if (!handle) {
        const bool cutout=(index&2u)!=0;
        const auto pixel=ray?
            (reflective?(cutout?bytecode(dxr_temporalReflectionSurfaceMaskPs):bytecode(dxr_temporalReflectionSurfacePs)):
                (cutout?bytecode(dxr_temporalSceneMaskPs):bytecode(dxr_temporalScenePs))):
            reflective
            ?(cutout?bytecode(temporalReflectionSurfaceMaskPs):bytecode(temporalReflectionSurfacePs))
            :(cutout?bytecode(temporalSceneMaskPs):bytecode(temporalScenePs));
        handle=makePipeline(*this,std::string(ray?"dxr-":"")+(reflective?"reflective-opaque-motion-":"opaque-motion-")+std::to_string(index),
            bytecode(motionVs),pixel,hdrFormat,Depth::Write,Blend::Opaque,true,(index&1u)!=0,index>=8u,
            reflective?Attachment::ReflectionSurfaceMotion:Attachment::Motion);
    }
    return handle.Get();
}

ID3D12PipelineState* SceneState::shadowPipeline(unsigned index) {
    auto& handle=shadowPipelines[index];
    if (!handle) {
        const bool cutout=(index&2u)!=0;
        handle=makePipeline(*this,"shadow-"+std::to_string(index),cutout?bytecode(shadowVs):bytecode(solidShadowVs),
            cutout?bytecode(shadowPs):D3D12_SHADER_BYTECODE{},
            DXGI_FORMAT_UNKNOWN,Depth::Shadow,Blend::Opaque,true,(index&1u)!=0);
    }
    return handle.Get();
}

ID3D12PipelineState* SceneState::particlePipeline(unsigned index) {
    auto& handle=particlePipelines[index];
    if (!handle) handle=makePipeline(*this,"particles-"+std::to_string(index),bytecode(particleVs),bytecode(particlePs),hdrFormat,
        Depth::Read,index==0?Blend::Blend:Blend::Additive);
    return handle.Get();
}

} // namespace rf::gfx::dx12
