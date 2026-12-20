#include "scene_state.hpp"
#include "driving_budget.hpp"
#include <frontier/detail/reflection_extent.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace rf::gfx::dx12 {

namespace {
void viewport(ID3D12GraphicsCommandList* commands,int x,int y,int width,int height) {
    const D3D12_VIEWPORT view{float(x),float(y),float(width),float(height),0.f,1.f};
    const D3D12_RECT clip{x,y,x+width,y+height};
    commands->RSSetViewports(1,&view);
    commands->RSSetScissorRects(1,&clip);
}

void renderBatches(SceneState& state,std::span<const Batch> batches,ScenePass pass,Statistics* stats) {
    auto* commands=state.gpu.commands();
    // Resolve each variant once per pass. The same index may refer to a
    // different pipeline on the next pass, preview or scene.
    std::array<ID3D12PipelineState*,16> pipelines{};
    ID3D12PipelineState* previousPipeline=nullptr;
    const Mesh* previousMesh=nullptr;
    for (const auto& batch:batches) {
        const auto& mesh=*batch.mesh;
        auto*& pso=pipelines[batch.pipeline];
        if (!pso) pso=pass==ScenePass::Shadow?state.shadowPipeline(batch.pipeline):
            pass==ScenePass::Depth?state.cameraDepthPipeline(batch.pipeline):
            pass==ScenePass::MotionDepth?state.motionPipeline(batch.pipeline):
            pass==ScenePass::OpaqueWithMotion || pass==ScenePass::ReflectiveOpaqueWithMotion?
                state.opaqueMotionPipeline(batch.pipeline,pass==ScenePass::ReflectiveOpaqueWithMotion):
            pass==ScenePass::ReflectiveOpaque || pass==ScenePass::ReflectiveOpaqueWithDepth?
                state.reflectionPipeline(batch.pipeline,pass==ScenePass::ReflectiveOpaqueWithDepth):
            state.pipeline(batch.pipeline,pass==ScenePass::ColorWithDepth);
        if (pso!=previousPipeline) {
            commands->SetPipelineState(pso);
            previousPipeline=pso;
        }
        if (&mesh!=previousMesh) {
            commands->IASetVertexBuffers(0,1,&mesh.vb);
            if (mesh.ib.BufferLocation) commands->IASetIndexBuffer(&mesh.ib);
            previousMesh=&mesh;
        }
        commands->SetGraphicsRoot32BitConstant(1,batch.first,0);
        if (mesh.ib.BufferLocation) commands->DrawIndexedInstanced(mesh.count,batch.count,0,0,0);
        else commands->DrawInstanced(mesh.count,batch.count,0,0);
        if (stats) {
            ++stats->drawCalls;
            ++stats->bindlessBatches;
            stats->triangles+=mesh.count/3u*batch.count;
        }
    }
}

D3D12_GPU_VIRTUAL_ADDRESS bindQueue(SceneState& state,const Frame& frame,const RenderQueue& queue,Statistics* stats) {
    auto& gpu=state.gpu;
    const std::array<std::span<const std::byte>,8> data{std::as_bytes(std::span(&frame,1)),
        std::as_bytes(std::span(queue.instances)),std::as_bytes(std::span(queue.lights)),
        std::as_bytes(std::span(queue.damage)),std::as_bytes(std::span(queue.sprites)),
        std::as_bytes(std::span(queue.tileRanges)),std::as_bytes(std::span(queue.tileLights)),
        std::as_bytes(std::span(queue.fogRegions))};
    std::array<std::size_t,data.size()> offsets{};
    std::size_t bytes=0;
    for (std::size_t n=0;n<data.size();++n) {
        bytes=(bytes+15u)&~std::size_t(15u);
        offsets[n]=bytes;
        bytes+=std::max<std::size_t>(16u,data[n].size());
    }
    const auto buffer=gpu.allocateUpload(bytes,D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    for (std::size_t n=0;n<data.size();++n) {
        if (data[n].empty()) std::memset(buffer.cpu+offsets[n],0,16u);
        else std::memcpy(buffer.cpu+offsets[n],data[n].data(),data[n].size());
    }
    auto* commands=gpu.commands();
    ID3D12DescriptorHeap* heaps[]={gpu.srvHeap()};
    commands->SetDescriptorHeaps(1,heaps);
    commands->SetGraphicsRootSignature(state.root.Get());
    commands->SetGraphicsRootConstantBufferView(0,buffer.gpu);
    commands->SetGraphicsRoot32BitConstant(1,0,0);
    for (unsigned n=1;n<offsets.size();++n)
        commands->SetGraphicsRootShaderResourceView(n+1,buffer.gpu+offsets[n]);
    if (frame.froxelGrid[0]!=0) {
        commands->SetComputeRootSignature(state.root.Get());
        commands->SetComputeRootConstantBufferView(0,buffer.gpu);
        commands->SetComputeRoot32BitConstant(1,state.froxels.uav.index,0);
        for (unsigned n=1;n<offsets.size();++n)
            commands->SetComputeRootShaderResourceView(n+1,buffer.gpu+offsets[n]);
    }
    commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (stats) {
        ++stats->instanceBufferAllocations;
        ++stats->instanceUploads;
        stats->instanceUploadBytes=queue.instances.size()*sizeof(Instance);
    }
    return buffer.gpu;
}

void drawFullscreenTarget(Device& gpu,const ColorTarget& target,ID3D12PipelineState* pipeline) {
    auto* commands=gpu.commands();
    gpu.transition(target.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto renderView=target.view();
    commands->OMSetRenderTargets(1,&renderView,FALSE,nullptr);
    viewport(commands,0,0,static_cast<int>(target.width),static_cast<int>(target.height));
    commands->SetPipelineState(pipeline);
    commands->DrawInstanced(3,1,0,0);
    gpu.transition(target.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

void bindFrameConstants(Device& gpu,const Frame& frame) {
    const auto upload=gpu.allocateUpload(sizeof(Frame),D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    std::memcpy(upload.cpu,&frame,sizeof(Frame));
    gpu.commands()->SetGraphicsRootConstantBufferView(0,upload.gpu);
}
}

void renderScene(SceneState& state,SceneTargets& targets,const Frame& input,const RenderQueue& queue,
    D3D12_CPU_DESCRIPTOR_HANDLE destination,int x,int y,int width,int height,bool shadeSkyCoarsely,Statistics* stats) {
    auto& gpu=state.gpu;
    // Covers both scene rendering and preview draws on the direct list.
    gpu.finishGeometryWrites();
    auto frame=input;
    frame.displaySize={float(width),float(height),1.f/float(width),1.f/float(height)};
    const bool motionBuffer=frame.temporalResources[0]!=noIndex;
    const bool temporal=frame.temporalResources[3]!=0u;
    const auto tier=frame.shadowResources[2];
    const bool ambientOcclusion=frame.occlusionResources[0]!=0u && !queue.opaque.empty();
    const auto resolveWidth=temporal?state.temporal.history.front().width:targets.width;
    const auto resolveHeight=temporal?state.temporal.history.front().height:targets.height;
    // Keep the material attachment and ray budget bounded even at extreme supersampling scales.
    const bool reflections=frame.reflectionOptions[0]!=0 && !queue.opaque.empty() &&
        std::size_t(targets.width)*targets.height<=detail::reflectionSurfacePixels;
    const bool hierarchy=reflections && frame.reflectionOptions[0]>=3u && targets.width>=960u;
    if (!hierarchy && &targets==&state.scene) {
        state.reflectionDepthFine.release(gpu);
        state.reflectionDepthCoarse.release(gpu);
    }
    auto& reflectionHistory=state.reflections;
    const bool preserveTrace=reflections && motionBuffer &&
        frame.reflectionOptions[0]>=static_cast<unsigned>(Quality::High);
    if (reflections) {
        state.reflectionSurface.ensure(gpu,targets.width,targets.height,reflectionSurfaceFormat);
        const auto [traceWidth,traceHeight]=traceExtent(targets.width,targets.height,tier);
        const auto& previous=reflectionHistory.traces[reflectionHistory.slot];
        if (preserveTrace && reflectionHistory.valid && state.temporal.valid &&
            previous.width==traceWidth && previous.height==traceHeight) {
            frame.reflectionOptions[3]=previous.srv.index;
            frame.reflectionReprojection=reflectionHistory.reprojection;
        }
        reflectionHistory.slot=preserveTrace?1u-reflectionHistory.slot:0u;
        auto& current=reflectionHistory.traces[reflectionHistory.slot];
        current.ensure(gpu,traceWidth,traceHeight);
        if (!preserveTrace) reflectionHistory.traces[1].release(gpu);
        frame.sceneFeatures[2]=state.reflectionSurface.srv.index;
        frame.sceneFeatures[3]=current.srv.index;
        frame.reflectionOptions[1]=traceWidth;
        frame.reflectionOptions[2]=traceHeight;
    } else if (&targets==&state.scene && frame.reflectionOptions[0]==0) {
        state.reflectionSurface.release(gpu);
        for (auto& trace:reflectionHistory.traces) trace.release(gpu);
    }
    if (frame.bloomOptions[1]>.001f) {
        const auto w=(static_cast<unsigned>(width)+1u)/2u,h=(static_cast<unsigned>(height)+1u)/2u;
        state.bloomPrefilterTarget.ensure(gpu,std::min(w,(resolveWidth+1u)/2u),
            std::min(h,(resolveHeight+1u)/2u));
        state.bloomTarget.ensure(gpu,(std::min(static_cast<unsigned>(width),resolveWidth)+3u)/4u,
            (std::min(static_cast<unsigned>(height),resolveHeight)+3u)/4u);
        frame.resources[3]=state.bloomTarget.srv.index;
    }
    if (frame.froxelGrid[0]!=0) {
        auto& fog=state.froxels;
        fog.ensure(gpu,frame.froxelGrid[0],frame.froxelGrid[1],frame.froxelGrid[2]);
        frame.froxelGrid[3]=fog.srv.index;
    }
    // Contact shadows need opaque depth while shading. In other scenes, write temporal motion
    // alongside the opaque color and reflection surface so geometry only needs one submission.
    const bool depthPrepass=frame.sceneFeatures[1]!=0 && !queue.opaque.empty();
    const bool fusedMotion=motionBuffer && !depthPrepass;
    const bool depthBeforeTranslucency=reflections || ambientOcclusion ||
        (frame.froxelGrid[0]!=0 && queue.lightSpriteStart!=0);
    const bool vendorResolve=temporal && (&targets==&state.scene) && (state.dlssFrame || state.fsrFrame);
    const bool solarBloom=frame.resources[3]!=noIndex && frame.celestialOptions[1]>.5f &&
        frame.sunDirection[1]>0.f && frame.sunColorIntensity[3]>0.f;
    const bool lateDepth=!depthPrepass && !depthBeforeTranslucency && (frame.postLens[2]>0.f || vendorResolve || solarBloom);
    const bool traceRays=reflections && (frame.rayResources[2]&1u);
    const bool shadowRays=!queue.opaque.empty() && (frame.rayResources[2]&2u);
    const bool rayActive=state.prepareRays(shadowRays,traceRays,depthPrepass,motionBuffer,reflections);
    const bool waveDepth=hierarchy && rayActive && traceRays && state.prepareWaveDepth();
    if (!rayActive) frame.rayResources={noIndex,noIndex,0u,0u};
    if (stats) {
        stats->dxrReflections=rayActive && traceRays;
        stats->worldReflectionTracing=stats->dxrReflections;
        stats->dxrShadows=rayActive && shadowRays;
        stats->rayTracedShadows=stats->dxrShadows;
    }
    if (depthPrepass) frame.sceneFeatures[0]=targets.depthSrv.index;
    const auto frameConstants=bindQueue(state,frame,queue,stats);
    auto* commands=gpu.commands();
    if (stats) gpu.timestamp(TimingPoint::Shadows);
    const auto renderSun=[&](SunTarget& sun,std::span<const Batch> batches) {
        constexpr auto sunRead=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        gpu.transition(sun.depth.Get(),sunRead,D3D12_RESOURCE_STATE_DEPTH_WRITE);
        const auto view=sun.view();
        commands->OMSetRenderTargets(0,nullptr,FALSE,&view);
        commands->ClearDepthStencilView(view,D3D12_CLEAR_FLAG_DEPTH,1.f,0,0,nullptr);
        viewport(commands,0,0,static_cast<int>(sun.edge),static_cast<int>(sun.edge));
        renderBatches(state,batches,ScenePass::Shadow,stats);
        gpu.transition(sun.depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,sunRead);
    };
    if (frame.resources[1]!=noIndex) renderSun(state.sun,queue.shadows);
    if (frame.shadowResources[0]!=noIndex) {
        // Both depth draws share shaders, instance data and the same cutout behaviour.
        auto distant=frame;
        distant.sunViewProjection=frame.sunFarViewProjection;
        bindFrameConstants(gpu,distant);
        renderSun(state.sunFar,queue.farShadows);
        commands->SetGraphicsRootConstantBufferView(0,frameConstants);
    }
    if (stats) gpu.timestamp(TimingPoint::Volumetrics);
    if (frame.froxelGrid[0]!=0) {
        auto& fog=state.froxels;
        gpu.transition(fog.volume.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        commands->SetPipelineState(state.integrateFog.Get());
        commands->Dispatch((fog.width+7u)/8u,(fog.height+7u)/8u,1u);
        gpu.transition(fog.volume.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (stats) {
            stats->fogVolumes=static_cast<unsigned>(queue.fogRegions.size());
            stats->froxelCells=fog.width*fog.height*fog.slices;
        }
    }
    if (stats) gpu.timestamp(TimingPoint::Geometry);
    gpu.transition(targets.hdr.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto color=targets.colorView(),depth=targets.depthViewHandle();
    const auto depthRead=targets.depthReadViewHandle();
    commands->ClearDepthStencilView(depth,D3D12_CLEAR_FLAG_DEPTH,0.f,0,0,nullptr);
    viewport(commands,0,0,static_cast<int>(targets.width),static_cast<int>(targets.height));
    constexpr auto sampledDepth=D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (depthPrepass) {
        if (motionBuffer) {
            const auto& motion=state.temporal.motion;
            gpu.transition(motion.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            const auto motionView=motion.view();
            commands->OMSetRenderTargets(1,&motionView,FALSE,&depth);
            constexpr float empty[]={0.f,0.f,0.f,0.f};
            commands->ClearRenderTargetView(motionView,empty,0,nullptr);
            renderBatches(state,queue.opaque,ScenePass::MotionDepth,stats);
            gpu.transition(motion.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        } else {
            commands->OMSetRenderTargets(0,nullptr,FALSE,&depth);
            renderBatches(state,queue.opaque,ScenePass::Depth,stats);
        }
        gpu.transition(targets.depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,sampledDepth);
        if (stats) stats->opaqueDepthPrepass=true;
    }
    const auto opaqueDepth=depthPrepass?depthRead:depth;
    const std::array<float,4> empty{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE,3> views{color};
    unsigned viewCount=1;
    if (reflections) {
        auto& surface=state.reflectionSurface;
        gpu.transition(surface.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto view=surface.view();
        commands->ClearRenderTargetView(view,empty.data(),0,nullptr);
        views[viewCount++]=view;
    }
    if (fusedMotion) {
        const auto& motion=state.temporal.motion;
        gpu.transition(motion.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto view=motion.view();
        commands->ClearRenderTargetView(view,empty.data(),0,nullptr);
        views[viewCount++]=view;
    }
    commands->OMSetRenderTargets(viewCount,views.data(),FALSE,&opaqueDepth);
    if (frame.effects[1]<=0.f) {
        const std::array background{frame.skyAmbient[0],frame.skyAmbient[1],frame.skyAmbient[2],1.f};
        commands->ClearRenderTargetView(color,background.data(),0,nullptr);
    }
    const auto opaquePass=fusedMotion?(reflections?ScenePass::ReflectiveOpaqueWithMotion:ScenePass::OpaqueWithMotion):
        reflections?(depthPrepass?ScenePass::ReflectiveOpaqueWithDepth:ScenePass::ReflectiveOpaque):
        depthPrepass?ScenePass::ColorWithDepth:ScenePass::Color;
    renderBatches(state,queue.opaque,opaquePass,stats);
    if (!depthPrepass && depthBeforeTranslucency) {
        gpu.transition(targets.depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,sampledDepth);
        frame.sceneFeatures[0]=targets.depthSrv.index;
        bindFrameConstants(gpu,frame);
    }
    if (depthBeforeTranslucency)
        commands->OMSetRenderTargets(1,&color,FALSE,&depthRead);
    else if (fusedMotion) commands->OMSetRenderTargets(1,&color,FALSE,&opaqueDepth);
    if (reflections) {
        gpu.transition(state.reflectionSurface.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (fusedMotion) {
        gpu.transition(state.temporal.motion.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (stats) stats->sceneColorAttachments=viewCount;
    if (frame.effects[1]>0.f) {
        // Reversed depth leaves uncovered pixels at zero. The sky pass tests that exact value.
        commands->SetPipelineState(state.sky.Get());
        ComPtr<ID3D12GraphicsCommandList5> rates;
        if (shadeSkyCoarsely && SUCCEEDED(commands->QueryInterface(IID_PPV_ARGS(&rates))))
            rates->RSSetShadingRate(D3D12_SHADING_RATE_2X2,nullptr);
        commands->DrawInstanced(3,1,0,0);
        if (rates) rates->RSSetShadingRate(D3D12_SHADING_RATE_1X1,nullptr);
        if (stats) ++stats->drawCalls;
    }
    if (stats) gpu.timestamp(TimingPoint::Reflections);
    if (reflections) {
        if (hierarchy) {
            auto& fine=state.reflectionDepthFine;
            auto& coarse=state.reflectionDepthCoarse;
            fine.ensure(gpu,(targets.width+3u)/4u,(targets.height+3u)/4u,DXGI_FORMAT_R32_FLOAT,waveDepth);
            coarse.ensure(gpu,(fine.width+3u)/4u,(fine.height+3u)/4u,DXGI_FORMAT_R32_FLOAT,waveDepth);
            if (waveDepth) {
                // Both levels are produced by one wave per 16x16 tile. The only
                // dependency is the original opaque depth, still bound as a DSV.
                commands->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
                constexpr auto pixel=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                constexpr auto compute=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                constexpr auto write=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                gpu.transition(targets.depth.Get(),sampledDepth,compute);
                gpu.transition(fine.color.Get(),pixel,write);
                gpu.transition(coarse.color.Get(),pixel,write);
                frame.reflectionDepthHierarchy={fine.uav.index,coarse.uav.index,targets.depthSrv.index,0u};
                const auto constants=gpu.allocateUpload(sizeof(Frame),D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
                std::memcpy(constants.cpu,&frame,sizeof(Frame));
                commands->SetComputeRootSignature(state.root.Get());
                commands->SetComputeRootConstantBufferView(0,constants.gpu);
                commands->SetPipelineState(state.waveDepth.Get());
                commands->Dispatch(coarse.width,coarse.height,1u);
                gpu.transition(fine.color.Get(),write,pixel);
                gpu.transition(coarse.color.Get(),write,pixel);
                gpu.transition(targets.depth.Get(),compute,sampledDepth);
            } else {
                frame.reflectionDepthHierarchy[2]=targets.depthSrv.index;
                bindFrameConstants(gpu,frame);
                drawFullscreenTarget(gpu,fine,state.reduceReflectionDepth.Get());
                frame.reflectionDepthHierarchy[2]=fine.srv.index;
                bindFrameConstants(gpu,frame);
                drawFullscreenTarget(gpu,coarse,state.reduceReflectionDepth.Get());
            }
            frame.reflectionDepthHierarchy[0]=fine.srv.index;
            frame.reflectionDepthHierarchy[1]=coarse.srv.index;
            bindFrameConstants(gpu,frame);
        }
        gpu.transition(targets.hdr.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        drawFullscreenTarget(gpu,reflectionHistory.traces[reflectionHistory.slot],
            rayActive && traceRays?state.dxrTrace.Get():state.traceReflection.Get());
        gpu.transition(targets.hdr.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        if (stats) {
            // The final composite is shared with AO and counted below.
            const unsigned steps=waveDepth?2u:hierarchy?3u:1u;
            stats->drawCalls+=waveDepth?1u:steps;
            stats->postPasses+=steps;
            stats->screenReflectionPasses=steps+1u;
        }
    }
    if (&targets==&state.scene) {
        reflectionHistory.valid=preserveTrace;
        reflectionHistory.reprojection=frame.temporalOptions;
    }
    if (ambientOcclusion) {
        auto& occlusion=state.occlusion;
        const auto [w,h]=tier?traceExtent(targets.width,targets.height,tier):
            std::array{std::min(960u,(targets.width+1u)/2u),std::min(540u,(targets.height+1u)/2u)};
        const auto& previous=occlusion.targets[occlusion.slot];
        if (occlusion.valid && motionBuffer && state.temporal.valid && previous.width==w && previous.height==h) {
            frame.occlusionResources[2]=previous.srv.index;
            frame.occlusionReprojection=occlusion.jitter;
        }
        // Without motion there is no history read, so one target suffices.
        occlusion.slot=motionBuffer?1u-occlusion.slot:0u;
        if (!motionBuffer) occlusion.targets[1].release(gpu);
        auto& current=occlusion.targets[occlusion.slot];
        current.ensure(gpu,w,h);
        frame.occlusionResources[1]=current.srv.index;
        bindFrameConstants(gpu,frame);
        drawFullscreenTarget(gpu,current,state.traceOcclusion.Get());
        occlusion.valid=motionBuffer;
        occlusion.jitter=frame.temporalOptions;
        if (stats) {
            ++stats->drawCalls;
            ++stats->postPasses;
        }
    } else if (&targets==&state.scene) state.occlusion.valid=false;
    if (ambientOcclusion || reflections) {
        // Both traces consume opaque depth. AO never reads the scene color,
        // so defer reflection blending until both traces are available.
        commands->OMSetRenderTargets(1,&color,FALSE,nullptr);
        viewport(commands,0,0,static_cast<int>(targets.width),static_cast<int>(targets.height));
        commands->SetPipelineState(ambientOcclusion?state.compositeOcclusion.Get():state.compositeReflection.Get());
        commands->DrawInstanced(3,1,0,0);
        commands->OMSetRenderTargets(1,&color,FALSE,&depthRead);
        if (stats) {
            ++stats->drawCalls;
            ++stats->postPasses;
        }
    }
    if (stats) gpu.timestamp(TimingPoint::Transparency);
    renderBatches(state,queue.transparent,ScenePass::Color,stats);
    if (stats) gpu.timestamp(TimingPoint::Particles);
    const auto spriteCount=static_cast<unsigned>(queue.sprites.size());
    if (spriteCount) {
        const std::array offsets{0u,queue.lightSpriteStart,spriteCount};
        for (unsigned i=0;i<2;++i) {
            const auto count=offsets[i+1]-offsets[i];
            if (!count) continue;
            commands->SetPipelineState(state.particlePipeline(i));
            commands->SetGraphicsRoot32BitConstant(1,offsets[i],0);
            commands->DrawInstanced(6,count,0,0);
            if (stats) {
                ++stats->drawCalls;
                ++stats->particleDrawCalls;
                stats->triangles+=count*2u;
            }
        }
    }
    if (stats) gpu.timestamp(TimingPoint::Post);
    gpu.transition(targets.hdr.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (lateDepth) {
        gpu.transition(targets.depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,sampledDepth);
        frame.sceneFeatures[0]=targets.depthSrv.index;
        bindFrameConstants(gpu,frame);
    }
    if (temporal) {
        state.temporal.slot=1u-state.temporal.slot;
        const auto& history=state.temporal.history[state.temporal.slot];
        const Float4 historySize{float(resolveWidth),float(resolveHeight),1.f/float(resolveWidth),1.f/float(resolveHeight)};
        if (historySize!=frame.displaySize) {
            auto resolveFrame=frame;
            resolveFrame.displaySize=historySize;
            bindFrameConstants(gpu,resolveFrame);
        }
        bool vendorOutput=false;
        if (vendorResolve) {
            drawFullscreenTarget(gpu,state.dlssMotionTarget,state.dlssVelocity.Get());
            commands->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
            auto evaluate=[&](auto& backend) {
                return backend.evaluate(targets.hdr.Get(),targets.depth.Get(),state.dlssMotionTarget.color.Get(),
                    frame.temporalOptions[0],frame.temporalOptions[1],frame.temporalResources[1]==noIndex);
            };
            vendorOutput=state.fsrFrame?evaluate(state.fsr2):evaluate(state.dlss);
            // Both SDKs own command-list state during evaluation, even on failure.
            // Fullscreen passes use the bindless heap, frame CBV and draw index.
            ID3D12DescriptorHeap* heaps[]={gpu.srvHeap()};
            commands->SetDescriptorHeaps(1,heaps);
            commands->SetGraphicsRootSignature(state.root.Get());
            commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commands->SetGraphicsRoot32BitConstant(1,0,0);
            auto publish=frame;
            publish.displaySize=historySize;
            if (vendorOutput) publish.temporalResources[2]=state.fsrFrame?state.fsr2.outputSrv():state.dlss.outputSrv();
            bindFrameConstants(gpu,publish);
            if (stats) {
                stats->dlssActive=vendorOutput && state.dlssFrame;
                stats->fsr2Active=vendorOutput && state.fsrFrame;
                ++stats->postPasses;
                ++stats->drawCalls;
            }
        }
        drawFullscreenTarget(gpu,history,vendorOutput?state.dlssPublish.Get():state.temporalResolve.Get());
        frame.resources[2]=history.srv.index;
        frame.sourceSize=historySize;
        frame.upVector[3]=1.f;
        bindFrameConstants(gpu,frame);
        if (stats) {
            stats->temporalHistoryValid=true;
            stats->temporalUpscaling=resolveWidth>targets.width || resolveHeight>targets.height;
            ++stats->drawCalls;
            ++stats->postPasses;
        }
    }
    if (frame.exposureResources[2]!=0u) {
        state.exposureTiles.ensure(gpu,12,8);
        const auto next=1u-state.exposureSlot;
        auto& meter=state.exposureMeters[next];
        meter.ensure(gpu,1,1);
        if (state.exposureValid) frame.exposureResources[0]=state.exposureMeters[state.exposureSlot].srv.index;
        frame.exposureResources[1]=state.exposureTiles.srv.index;
        bindFrameConstants(gpu,frame);
        drawFullscreenTarget(gpu,state.exposureTiles,state.luminancePipeline.Get());
        drawFullscreenTarget(gpu,meter,state.meterPipeline.Get());
        frame.exposureResources[0]=meter.srv.index;
        bindFrameConstants(gpu,frame);
        state.exposureSlot=next;
        state.exposureValid=true;
        if (stats) {
            stats->drawCalls+=2;
            stats->postPasses+=2;
        }
    } else if (&targets==&state.scene) state.exposureValid=false;
    if (frame.resources[3]!=noIndex) {
        drawFullscreenTarget(gpu,state.bloomPrefilterTarget,state.bloomPrefilter.Get());
        commands->SetGraphicsRoot32BitConstant(1,state.bloomPrefilterTarget.srv.index,0);
        drawFullscreenTarget(gpu,state.bloomTarget,state.bloom.Get());
        if (stats) {
            stats->drawCalls+=2;
            stats->bloomPasses+=2;
            stats->postPasses+=2;
        }
    }
    if (frame.postMotion[0]>0.f) {
        state.motionFiltered.ensure(gpu,resolveWidth,resolveHeight);
        drawFullscreenTarget(gpu,state.motionFiltered,state.motionResolve.Get());
        frame.temporalResources[2]=frame.resources[2];
        frame.resources[2]=state.motionFiltered.srv.index;
        bindFrameConstants(gpu,frame);
        if (stats) {
            ++stats->drawCalls;
            ++stats->postPasses;
        }
    }
    commands->OMSetRenderTargets(1,&destination,FALSE,nullptr);
    viewport(commands,x,y,width,height);
    commands->SetPipelineState(gpu.hdr10() && &targets==&state.scene ? state.resolveHdr10.Get() : state.resolve.Get());
    commands->DrawInstanced(3,1,0,0);
    state.dxrSurface=false;
    if (depthPrepass || depthBeforeTranslucency || lateDepth)
        gpu.transition(targets.depth.Get(),sampledDepth,D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (stats) {
        ++stats->drawCalls;
        ++stats->postPasses;
        stats->speedEffectsApplied=frame.speedOptions[0]>.0001f || frame.speedOptions[1]>.0001f || frame.effects[0]>.0001f;
        stats->spatialUpscaling=frame.displayModes[2]!=0;
    }
}

} // namespace rf::gfx::dx12
