#include "scene_state.hpp"
#include "../render_graph.hpp"
#include "draw_bundles.hpp"
#include "driving_budget.hpp"
#include "async_schedule.hpp"
#include <frontier/detail/reflection_extent.hpp>

#include <algorithm>
#include <bit>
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

using ScenePipelines=std::array<ID3D12PipelineState*,16>;

void directDraws(ID3D12GraphicsCommandList* commands,const ScenePipelines& pipelines,std::span<const Batch> batches) {
    // ExecuteIndirect clears its VB/IB and constant slots. Start fresh at
    // every direct range, including after an indirect run of the same mesh.
    ID3D12PipelineState* previousPipeline=nullptr;
    const Mesh* previousMesh=nullptr;
    for (const auto& batch:batches) {
        const auto& mesh=*batch.mesh;
        auto* pso=pipelines[batch.pipeline];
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
    }
}

bool parallelDraws(SceneState& state,const ScenePipelines& pipelines,std::span<const Batch> batches,Statistics& stats) {
    auto& submission=state.submission;
    if (!submission.bundlesEnabled || !submission.workers) return false;
    const auto count=recordingLanes(batches.size(),submission.workers->count());
    if (count<2) return false;
    auto& gpu=state.gpu;
    auto slots=gpu.drawBundles().take(count);
    if (slots.empty()) return false;
    auto* const device=gpu.device();
    auto* const root=state.root.Get();
    auto* const descriptors=gpu.srvHeap();
    std::array<bool,4> ready{};
    const auto lanes=submission.workers->parallelFor(count,1,[&](std::size_t first,std::size_t end) {
        for (auto i=first;i<end;++i) {
            auto& slot=slots[i];
            if (!slot.begin(device)) continue;
            auto* list=slot.list.Get();
            // The identical root preserves the parent's CBV and SRV bindings.
            // Bundles set their own topology and PSO; targets, viewport and
            // resource barriers remain on the parent direct command list.
            ID3D12DescriptorHeap* heaps[]={descriptors};
            list->SetDescriptorHeaps(1,heaps);
            list->SetGraphicsRootSignature(root);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const auto lo=i*batches.size()/count;
            const auto hi=(i+1)*batches.size()/count;
            directDraws(list,pipelines,batches.subspan(lo,hi-lo));
            ready[i]=SUCCEEDED(list->Close());
        }
    });
    // Commit all or none. Preserve exact blending order regardless of the
    // order in which the independent recording jobs finished.
    for (std::size_t i=0;i<count;++i) if (!ready[i]) {
        submission.bundlesEnabled=false;
        return false;
    }
    auto* commands=gpu.commands();
    for (const auto& slot:slots) commands->ExecuteBundle(slot.list.Get());
    stats.workerCommandLists+=static_cast<unsigned>(count);
    stats.commandRecordingLanes=std::max(stats.commandRecordingLanes,lanes);
    return true;
}

void renderBatches(SceneState& state,std::span<const Batch> batches,ScenePass pass,Statistics* stats) {
    if (batches.empty()) return;
    auto* commands=state.gpu.commands();
    // Resolve lazy PSOs and gather statistics on the owning thread before
    // workers access immutable batches and the per-pass pipeline table.
    ScenePipelines pipelines{};
    unsigned triangles=0;
    for (const auto& batch:batches) {
        triangles+=batch.mesh->count/3u*batch.count;
        auto*& pso=pipelines[batch.pipeline];
        if (!pso) pso=pass==ScenePass::Shadow?state.shadowPipeline(batch.pipeline):
            pass==ScenePass::Depth?state.cameraDepthPipeline(batch.pipeline):
            pass==ScenePass::MotionDepth?state.motionPipeline(batch.pipeline):
            pass==ScenePass::OpaqueWithMotion || pass==ScenePass::ReflectiveOpaqueWithMotion?
                state.opaqueMotionPipeline(batch.pipeline,pass==ScenePass::ReflectiveOpaqueWithMotion):
            pass==ScenePass::ReflectiveOpaque || pass==ScenePass::ReflectiveOpaqueWithDepth?
                state.reflectionPipeline(batch.pipeline,pass==ScenePass::ReflectiveOpaqueWithDepth):
            state.pipeline(batch.pipeline,pass==ScenePass::ColorWithDepth);
    }
    if (stats) {
        stats->drawCalls+=static_cast<unsigned>(batches.size());
        stats->bindlessBatches+=static_cast<unsigned>(batches.size());
        stats->triangles+=triangles;
    }
    const auto& submission=state.submission;
    if (stats && batches.data()==submission.opaque) {
        const auto& args=submission.arguments;
        const auto& plan=submission.plan;
        unsigned next=0;
        for (const auto& run:plan.runs) {
            if (run.first>next) directDraws(commands,pipelines,batches.subspan(next,run.first-next));
            auto* signature=run.indexed?submission.indices.Get():submission.vertices.Get();
            commands->SetPipelineState(pipelines[batches[run.first].pipeline]);
            commands->ExecuteIndirect(signature,run.count,args.resource,args.offset+run.offset,nullptr,0);
            next=run.first+run.count;
        }
        if (next<batches.size()) directDraws(commands,pipelines,batches.subspan(next));
        const auto calls=static_cast<unsigned>(plan.runs.size());
        stats->drawCalls-=plan.commands-calls;
        stats->indirectDraws+=calls;
        stats->indirectCommands+=plan.commands;
        return;
    }
    if (!stats || !parallelDraws(state,pipelines,batches,*stats)) directDraws(commands,pipelines,batches);
}

// A direct-list cut invalidates all bindings, but the original upload and
// its per-frame addresses remain valid until the final graphics fence.
struct SceneBindings {
    std::array<D3D12_GPU_VIRTUAL_ADDRESS,8> addresses{};

    void graphics(SceneState& state) const {
        auto* commands=state.gpu.commands();
        ID3D12DescriptorHeap* heaps[]={state.gpu.srvHeap()};
        commands->SetDescriptorHeaps(1,heaps);
        commands->SetGraphicsRootSignature(state.root.Get());
        commands->SetGraphicsRootConstantBufferView(0,addresses.front());
        commands->SetGraphicsRoot32BitConstant(1,0,0);
        for (unsigned n=1;n<addresses.size();++n)
            commands->SetGraphicsRootShaderResourceView(n+1,addresses[n]);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }

    void compute(SceneState& state,ID3D12GraphicsCommandList* commands,unsigned output) const {
        ID3D12DescriptorHeap* heaps[]={state.gpu.srvHeap()};
        commands->SetDescriptorHeaps(1,heaps);
        commands->SetComputeRootSignature(state.root.Get());
        commands->SetComputeRootConstantBufferView(0,addresses.front());
        commands->SetComputeRoot32BitConstant(1,output,0);
        for (unsigned n=1;n<addresses.size();++n)
            commands->SetComputeRootShaderResourceView(n+1,addresses[n]);
    }
};

SceneBindings bindQueue(SceneState& state,const Frame& frame,const RenderQueue& queue,Statistics* stats) {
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
    SceneBindings bindings;
    for (unsigned n=0;n<offsets.size();++n) bindings.addresses[n]=buffer.gpu+offsets[n];
    bindings.graphics(state);
    if (stats) {
        ++stats->instanceBufferAllocations;
        ++stats->instanceUploads;
        stats->instanceUploadBytes=queue.instances.size()*sizeof(Instance);
    }
    return bindings;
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
    state.submission.prepare(gpu,stats?std::span<const Batch>(queue.opaque):std::span<const Batch>{});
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
    // Contact shadows require camera depth. In dense scenes the same depth
    // and motion draw rejects hidden shading even with contacts disabled.
    // Sparse scenes still fuse motion into the material pass.
    const bool depthPrepass=(frame.sceneFeatures[1]!=0 || queue.earlyDepth) && !queue.opaque.empty();
    const bool fusedMotion=motionBuffer && !depthPrepass;
    const bool depthBeforeTranslucency=reflections || ambientOcclusion || queue.depthSprites ||
        (frame.froxelGrid[0]!=0 && queue.lightSpriteStart!=0);
    const bool vendorResolve=temporal && (&targets==&state.scene) && (state.dlssFrame || state.fsrFrame);
    const bool solarBloom=frame.resources[3]!=noIndex && frame.celestialOptions[1]>.5f &&
        frame.sunDirection[1]>0.f && frame.sunColorIntensity[3]>0.f;
    const bool speedDepth=frame.speedOptions[0]>.0001f || frame.speedOptions[1]>.0001f;
    const bool lateDepth=!depthPrepass && !depthBeforeTranslucency &&
        (speedDepth || frame.postLens[2]>0.f || vendorResolve || solarBloom);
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
    const auto schedule=computeSchedule(&targets==&state.scene && gpu.canOverlapScene(),
        depthPrepass,targets.width,targets.height,queue.opaque.size(),frame.froxelGrid[0]!=0,
        ambientOcclusion && state.computeOcclusion.Get(),state.computeParticles?queue.sprites.size():0u);
    auto& ao=state.occlusion;
    ColorTarget* previousAO=nullptr;
    ColorTarget* currentAO=nullptr;
    if (ambientOcclusion) {
        const auto [w,h]=tier?traceExtent(targets.width,targets.height,tier):
            std::array{std::min(960u,(targets.width+1u)/2u),std::min(540u,(targets.height+1u)/2u)};
        auto& previous=ao.targets[ao.slot];
        if (ao.valid && motionBuffer && state.temporal.valid && previous.width==w && previous.height==h) {
            previousAO=&previous;
            frame.occlusionResources[2]=previous.srv.index;
            frame.occlusionReprojection=ao.jitter;
        }
        ao.slot=motionBuffer?1u-ao.slot:0u;
        if (!motionBuffer) ao.targets[1].release(gpu);
        currentAO=&ao.targets[ao.slot];
        // Keep history resident if the cut threshold changes from frame to frame.
        currentAO->ensure(gpu,w,h,hdrFormat,state.computeOcclusion.Get()!=nullptr);
        frame.occlusionResources[1]=currentAO->srv.index;
    }
    const bool shadowTiles=state.computeShadowBounds && frame.resources[1]!=noIndex &&
        reduceSunDepth(schedule,frame.shadowResources[1],state.sun.edge,targets.width,targets.height);
    if (shadowTiles) {
        const auto side=state.sun.edge/16u;
        state.shadowBounds.ensure(gpu,side,side,DXGI_FORMAT_R32_UINT,true);
        frame.asyncResources[3]=state.shadowBounds.srv.index;
    }
    if (schedule.particles) {
        const auto count=static_cast<unsigned>(queue.sprites.size());
        auto& axes=state.particleAxes;
        const auto rows=(count+255u)/256u;
        if (rows>axes.height) axes.ensure(gpu,512u,std::bit_ceil(rows),DXGI_FORMAT_R32G32B32A32_FLOAT,true);
        frame.asyncResources[0]=axes.srv.index;
        frame.asyncResources[1]=count;
        frame.asyncResources[2]=axes.uav.index;
    }
    const auto bindings=bindQueue(state,frame,queue,stats);
    const auto frameConstants=bindings.addresses.front();
    auto* commands=gpu.commands();
    constexpr auto pixelRead=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    constexpr auto shaderRead=pixelRead | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    constexpr auto computeWrite=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const auto setupParticles=[&](ID3D12GraphicsCommandList* compute) {
        // The transition belongs to the direct producer list, before the
        // graphicsReady signal. The dispatch reads the original sorted upload.
        gpu.transition(state.particleAxes.color.Get(),pixelRead,computeWrite);
        compute->SetPipelineState(state.computeParticles.Get());
        compute->Dispatch(4u,(frame.asyncResources[1]+255u)/256u,1u);
        if (stats) {
            ++stats->asyncComputeDispatches;
            stats->asyncParticleSprites=frame.asyncResources[1];
        }
    };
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
        gpu.transition(fog.volume.Get(),pixelRead,computeWrite);
        auto* compute=schedule.fog?gpu.beginCompute():commands;
        bindings.compute(state,compute,fog.uav.index);
        compute->SetPipelineState(state.integrateFog.Get());
        compute->Dispatch((fog.width+7u)/8u,(fog.height+7u)/8u,1u);
        if (schedule.fog) {
            // Cascade sampling for shadowed fog runs alongside camera depth.
            if (shadowTiles) {
                auto& tiles=state.shadowBounds;
                gpu.transition(tiles.color.Get(),pixelRead,computeWrite);
                compute->SetComputeRoot32BitConstant(1,tiles.uav.index,0);
                compute->SetPipelineState(state.computeShadowBounds.Get());
                compute->Dispatch(tiles.width,tiles.height,1u);
                if (stats) {
                    ++stats->asyncComputeDispatches;
                    stats->asyncShadowTiles=tiles.width*tiles.height;
                }
            }
            if (schedule.particlesWithFog()) setupParticles(compute);
            gpu.dispatchAsync();
            bindings.graphics(state);
            if (stats) {
                ++stats->asyncComputeDispatches;
                stats->asyncShadowedFog=frame.resources[1]!=noIndex;
            }
        } else gpu.transition(fog.volume.Get(),computeWrite,pixelRead);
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
    constexpr auto sharedDepth=D3D12_RESOURCE_STATE_DEPTH_READ | shaderRead;
    if (depthPrepass) {
        if (motionBuffer) {
            const auto& motion=state.temporal.motion;
            gpu.transition(motion.color.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            const auto motionView=motion.view();
            commands->OMSetRenderTargets(1,&motionView,FALSE,&depth);
            constexpr float empty[]={0.f,0.f,0.f,0.f};
            commands->ClearRenderTargetView(motionView,empty,0,nullptr);
            renderBatches(state,queue.opaque,ScenePass::MotionDepth,stats);
            gpu.transition(motion.color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,
                schedule.occlusion && previousAO?shaderRead:pixelRead);
        } else {
            commands->OMSetRenderTargets(0,nullptr,FALSE,&depth);
            renderBatches(state,queue.opaque,ScenePass::Depth,stats);
        }
        gpu.transition(targets.depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,schedule.occlusion?sharedDepth:sampledDepth);
        if (stats) stats->opaqueDepthPrepass=true;
        if (schedule.occlusion) {
            if (previousAO) gpu.transition(previousAO->color.Get(),pixelRead,shaderRead);
            gpu.transition(currentAO->color.Get(),pixelRead,computeWrite);
            auto* compute=gpu.beginCompute();
            bindings.compute(state,compute,currentAO->uav.index);
            compute->SetPipelineState(state.computeOcclusion.Get());
            compute->Dispatch((currentAO->width+7u)/8u,(currentAO->height+7u)/8u,1u);
            if (schedule.particlesWithOcclusion()) setupParticles(compute);
            // Launching AO also joins a pending fog dispatch. Depth, motion and
            // history remain read-only until the lighting composite.
            gpu.dispatchAsync();
            if (stats) {
                ++stats->asyncComputeDispatches;
                stats->asyncOcclusion=true;
            }
        } else if (schedule.fog) gpu.joinCompute();
        if (schedule.fog || schedule.occlusion) {
            bindings.graphics(state);
            viewport(commands,0,0,static_cast<int>(targets.width),static_cast<int>(targets.height));
        }
        if (schedule.fog) gpu.transition(state.froxels.volume.Get(),computeWrite,pixelRead);
        if (shadowTiles) gpu.transition(state.shadowBounds.color.Get(),computeWrite,pixelRead);
        if (schedule.particlesWithFog())
            gpu.transition(state.particleAxes.color.Get(),computeWrite,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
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
                if (!schedule.occlusion) gpu.transition(targets.depth.Get(),sampledDepth,compute);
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
                if (!schedule.occlusion) gpu.transition(targets.depth.Get(),compute,sampledDepth);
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
        if (schedule.occlusion) {
            gpu.joinCompute();
            gpu.transition(currentAO->color.Get(),computeWrite,pixelRead);
            gpu.transition(targets.depth.Get(),sharedDepth,sampledDepth);
            if (previousAO) {
                gpu.transition(previousAO->color.Get(),shaderRead,pixelRead);
                gpu.transition(state.temporal.motion.color.Get(),shaderRead,pixelRead);
            }
            if (schedule.particlesWithOcclusion())
                gpu.transition(state.particleAxes.color.Get(),computeWrite,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            bindings.graphics(state);
            if (hierarchy) bindFrameConstants(gpu,frame);
        } else {
            drawFullscreenTarget(gpu,*currentAO,state.traceOcclusion.Get());
            if (stats) ++stats->drawCalls;
        }
        ao.valid=motionBuffer;
        ao.jitter=frame.temporalOptions;
        if (stats) ++stats->postPasses;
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
    if (!queue.transparent.empty()) renderBatches(state,queue.transparent,ScenePass::Color,stats);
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
    if (schedule.particles)
        gpu.transition(state.particleAxes.color.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,pixelRead);
    if (stats) gpu.timestamp(TimingPoint::Post);
    using I=graph::Image;
    const bool meterEnabled=frame.exposureResources[2]!=0u;
    const bool blurEnabled=frame.postMotion[0]>0.f;
    const auto plan=graph::postPlan({.temporal=temporal,.exposure=meterEnabled,
        .bloom=frame.resources[3]!=noIndex,.motion=blurEnabled,
        .splitReductions=true,.reuseScene=true,.width=targets.width,.height=targets.height,
        .postWidth=resolveWidth,.postHeight=resolveHeight});
    if (stats) stats->graphPasses+=plan.size();
    if (temporal) state.temporal.slot=1u-state.temporal.slot;
    const auto nextMeter=1u-state.exposureSlot;
    auto& meter=state.exposureMeters[nextMeter];
    if (meterEnabled) {
        state.exposureTiles.ensure(gpu,12,8);
        meter.ensure(gpu,1,1);
    } else if (&targets==&state.scene) state.exposureValid=false;
    const bool shareScene=blurEnabled && plan.storage(I::Motion)==I::Scene;
    if (shareScene) {
        // The entire HDR attachment has been consumed by the temporal pass.
        // Reuse the same COM object and views, with normal state barriers.
        // The two temporal histories remain independent across frames.
        state.motionFiltered.release(gpu);
        if (stats) {
            ++stats->graphAliases;
            stats->graphReusedBytes+=std::uint64_t(resolveWidth)*resolveHeight*8u;
        }
    } else if (blurEnabled) state.motionFiltered.ensure(gpu,resolveWidth,resolveHeight);
    if (lateDepth) {
        gpu.transition(targets.depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,sampledDepth);
        frame.sceneFeatures[0]=targets.depthSrv.index;
        bindFrameConstants(gpu,frame);
    }
    const auto transition=[&](I physical,graph::Use use) {
        ID3D12Resource* resource=nullptr;
        switch (physical) {
        case I::Scene: resource=targets.hdr.Get(); break;
        case I::Temporal: resource=state.temporal.history[state.temporal.slot].color.Get(); break;
        case I::Luminance: resource=state.exposureTiles.color.Get(); break;
        case I::Exposure: resource=meter.color.Get(); break;
        case I::Prefilter: resource=state.bloomPrefilterTarget.color.Get(); break;
        case I::Bloom: resource=state.bloomTarget.color.Get(); break;
        case I::Motion: resource=state.motionFiltered.color.Get(); break;
        case I::Display: return; // Back buffer stays writable for the overlay.
        default: throw std::logic_error("Invalid DX12 post target");
        }
        constexpr auto rt=D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (use==graph::Use::Sample) gpu.transition(resource,rt,pixelRead);
        else gpu.transition(resource,pixelRead,rt);
        if (stats) ++stats->graphTransitions;
    };
    const auto drawTo=[&](D3D12_CPU_DESCRIPTOR_HANDLE view,unsigned w,unsigned h,ID3D12PipelineState* pipeline) {
        commands->OMSetRenderTargets(1,&view,FALSE,nullptr);
        viewport(commands,0,0,static_cast<int>(w),static_cast<int>(h));
        commands->SetPipelineState(pipeline);
        commands->DrawInstanced(3,1,0,0);
    };
    const auto drawColor=[&](const ColorTarget& target,ID3D12PipelineState* pipeline) {
        drawTo(target.view(),target.width,target.height,pipeline);
    };
    plan.execute(transition,[&](I stage) {
        switch (stage) {
        case I::Temporal: {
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
            drawTo(history.view(),history.width,history.height,vendorOutput?state.dlssPublish.Get():state.temporalResolve.Get());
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
            break;
        }
        case I::Luminance:
            if (state.exposureValid) frame.exposureResources[0]=state.exposureMeters[state.exposureSlot].srv.index;
            frame.exposureResources[1]=state.exposureTiles.srv.index;
            bindFrameConstants(gpu,frame);
            drawColor(state.exposureTiles,state.luminancePipeline.Get());
            break;
        case I::Exposure:
            drawColor(meter,state.meterPipeline.Get());
            frame.exposureResources[0]=meter.srv.index;
            bindFrameConstants(gpu,frame);
            state.exposureSlot=nextMeter;
            state.exposureValid=true;
            if (stats) {
                stats->drawCalls+=2;
                stats->postPasses+=2;
            }
            break;
        case I::Prefilter:
            drawColor(state.bloomPrefilterTarget,state.bloomPrefilter.Get());
            break;
        case I::Bloom:
            commands->SetGraphicsRoot32BitConstant(1,state.bloomPrefilterTarget.srv.index,0);
            drawColor(state.bloomTarget,state.bloom.Get());
            if (stats) {
                stats->drawCalls+=2;
                stats->bloomPasses+=2;
                stats->postPasses+=2;
            }
            break;
        case I::Motion:
            drawTo(shareScene?targets.colorView():state.motionFiltered.view(),
                   resolveWidth,resolveHeight,state.motionResolve.Get());
            frame.temporalResources[2]=frame.resources[2];
            frame.resources[2]=shareScene?targets.srv.index:state.motionFiltered.srv.index;
            bindFrameConstants(gpu,frame);
            if (stats) {
                ++stats->drawCalls;
                ++stats->postPasses;
            }
            break;
        case I::Display:
            commands->OMSetRenderTargets(1,&destination,FALSE,nullptr);
            viewport(commands,x,y,width,height);
            commands->SetPipelineState(gpu.hdr10() && &targets==&state.scene ? state.resolveHdr10.Get() : state.resolve.Get());
            commands->DrawInstanced(3,1,0,0);
            break;
        default: throw std::logic_error("Invalid DX12 post pass");
        }
    });
    state.dxrSurface=false;
    if (depthPrepass || depthBeforeTranslucency || lateDepth)
        gpu.transition(targets.depth.Get(),sampledDepth,D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (stats) {
        ++stats->drawCalls;
        // The raw swap-chain transfer is a draw, not a grading pass.
        if (frame.exposureResources[3]>=static_cast<unsigned>(InspectionStage::Grade) ||
            frame.displayModes[1] || frame.displayModes[2]) ++stats->postPasses;
        stats->speedEffectsApplied=frame.speedOptions[0]>.0001f || frame.speedOptions[1]>.0001f || frame.effects[0]>.0001f;
        stats->spatialUpscaling=frame.displayModes[2]!=0;
    }
}

} // namespace rf::gfx::dx12
