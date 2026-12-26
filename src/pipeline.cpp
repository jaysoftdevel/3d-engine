#include "internal.hpp"
#include "render_graph.hpp"
#include <chrono>

namespace rf::gfx {

using namespace vl;

void Renderer::Impl::pipeline() {
    auto cpuStart = std::chrono::steady_clock::now();
    instanceOffset = instanceCapacity;
    gpuRegionSerial = ~0u;
    stats.frameId=std::uint64_t(frameIndex)+1;
    if (frameIndex && (distance(lastEye, camera.position) > 10 || dot(lastDirection, camera.direction) < .5f)) {
        historyValid = false;
        focusValid = false;directHistoryValid=false;
    }
    bool query = false;
    unsigned qi = queryIndex % 3;
    if (settings().gpuProfiling || settings().gpuTargetHz>0) {
        int ready = 0;
        if (queryActive[qi])
            gl.GetQueryObjectiv(gpuQueries[qi], 0x8867, &ready);
        if (ready) {
            if (settings().gpuProfiling) collectProfiles();
            unsigned long long ns;
            gl.GetQueryObjectui64v(gpuQueries[qi], 0x8866, &ns);
            stats.gpuMilliseconds = lastGpuMilliseconds = ns / 1000000.;
            stats.gpuTimingFrameId=lastGpuTimingFrameId=queryFrameIds[qi];
            gpuBudget.observe(stats.gpuMilliseconds,settings().gpuTargetHz);
            queryActive[qi] = false;
        }
        if (!queryActive[qi]) {
            gl.BeginQuery(0x88BF, gpuQueries[qi]);
            queryFrameIds[qi]=stats.frameId;
            query = true;
        }
    }
    const bool timeUploads=beginProfile(ProfilePass::Upload);
    const auto uploadsStarted=timeUploads?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    allocate();
    const auto layer=environment.inspectionStage;
    if (layer>=InspectionStage::Surface) streamVirtualTextures();
    streamResources();
    ++streamingFrame;
    if (timeUploads) stats.resourceStreamingCpuMilliseconds=
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-uploadsStarted).count();
    finishProfile(ProfilePass::Upload,timeUploads);
    stats.renderWidth = width;
    stats.renderHeight = height;
    stats.outputWidth = outputWidth;
    stats.outputHeight = outputHeight;
    stats.gpuBudgetLevel=gpuBudget.level();
    view = lookAt(camera.position, camera.position + camera.direction);
    const float farDistance=camera.farPlane>0?camera.farPlane:settings().viewDistance;
    projection = perspective(camera.fovDegrees * pi / 180, float(outputWidth) / outputHeight,
                             camera.nearPlane,cameraRasterFar(camera.nearPlane,farDistance));
    jitter={};
    if (settings().antiAliasing == AntiAliasing::TAA) {
        // Measure motion from an anchor so slow translation or panning eventually restarts jitter.
        const auto direction = normalized(camera.direction);
        if (!historyValid || distance(camera.position,jitterAnchor.position)>.002f ||
            distance(direction,jitterAnchor.direction)>.00022f ||
            std::abs(camera.fovDegrees-jitterAnchor.fovDegrees)>.012f ||
            camera.nearPlane!=jitterAnchor.nearPlane || farDistance!=jitterAnchor.farPlane) {
            jitterAnchor=camera;
            jitterAnchor.direction=direction;
            jitterAnchor.farPlane=farDistance;
            stationaryFrames=0;
        } else if (stationaryFrames<temporalJitterPeriod) {
            ++stationaryFrames;
        }
        auto halton = [](unsigned n, unsigned base) {
            float value = 0, factor = 1;
            for (; n; n /= base) {
                factor /= base;
                value += factor * (n % base);
            }
            return value;
        };
        // Keep the sample footprint fixed once the view settles. TAA still resolves moving objects.
        if (stationaryFrames<temporalJitterPeriod) {
            lightSamplePhase=frameIndex&1023u;
            jitter={(.5f-halton(frameIndex%temporalJitterPeriod+1,2))/width,
                (.5f-halton(frameIndex%temporalJitterPeriod+1,3))/height};
        }
        // Perspective divides by -z, so these entries move the image by +jitter UV.
        projection.m[8]-=2.f*jitter[0];
        projection.m[9]-=2.f*jitter[1];
    } else {
        stationaryFrames=0;
        lightSamplePhase=0;
    }
    vp = projection * view;
    // vp is invariant for the rest of the frame; cache its inverse instead of recomputing per drawCommands() pass.
    invVp = inverse(vp);
    if (!historyValid) {
        previousVP = vp;
        previousView = view;
        previousJitter=jitter;
    }
    stats.lightweightRendering=compactScene;
    const int colorCount=sceneColorCount();
    stats.sceneColorAttachments=unsigned(colorCount);
    const auto mirror=layer>=InspectionStage::Screen?planarView(farDistance):std::nullopt;
    prepareCommands(mirror);
    const auto instanceStart=std::chrono::steady_clock::now();
    uploadPreparedInstances();
    stats.instanceStreamCpuMilliseconds=
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-instanceStart).count();
    stats.lightGridCpuMilliseconds=0.;
    if (!surfaceDamageTexels.empty()) {
        gl.BindBuffer(0x8C2A,surfaceDamageBuffer);
        gl.BufferData(0x8C2A,surfaceDamageTexels.size()*sizeof(surfaceDamageTexels.front()),
            surfaceDamageTexels.data(),GL_STREAM_DRAW);
    }
    invProjection = inverse(projection);
    cameraInverseView = inverse(view);
    stats.msaaSamples = allocatedSamples;
    stats.shadowResolution = shadowSize;
    stats.textureBytes=static_cast<unsigned>(stats.virtualTextureBytes);
    for (auto &[id, t] : textures) {
        (void)id;
        const auto bytes=t.mips.empty()?std::size_t(t.uploadedWidth)*t.uploadedHeight*4*4/3:t.residentBytes;
        stats.textureBytes+=static_cast<unsigned>(std::min(bytes,
            std::size_t(std::numeric_limits<unsigned>::max()-stats.textureBytes)));
        if (t.compression) stats.compressedTextureBytes+=bytes;
    }
    if (terrainRequested)
        streamTerrain();
    gl.Disable(GL_BLEND);gl.Enable(0x0B71);gl.PolygonMode(0x0408,0x1B02);
    using I=graph::Image;
    const bool transparent=!transparentOrder.empty() || !particleCommands.empty();
    const auto& plan=layer<InspectionStage::Lighting?graph::unlitPlan:
        layer<InspectionStage::Effects?graph::lightingPlans[unsigned(!compactScene)]:
        graph::scenePlans[(!compactScene?2u:0u)+unsigned(transparent)];
    unsigned color=sceneColor;
    plan.execute([&](I stage) {
        switch (stage) {
        case I::Shadow: {
            const bool timed=shadowFbo && beginProfile(ProfilePass::Shadow);
            drawShadows();
            updateLocalShadows();
            finishProfile(ProfilePass::Shadow,timed);
            break;
        }
        case I::Probe: {
            const bool timed=(requestedProbes[0] || environment.reflectionPlaneHeight) && beginProfile(ProfilePass::Probe);
            updateProbe();
            if (layer>=InspectionStage::Screen) updatePlanarReflection(mirror);
            finishProfile(ProfilePass::Probe,timed);
            break;
        }
        case I::Opaque: {
            if (layer<InspectionStage::Lighting) {
                drawOpaqueScene(farDistance);
                break;
            }
            const auto start=std::chrono::steady_clock::now();
            uploadLights();
            stats.lightGridCpuMilliseconds=
                std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            drawOpaqueScene(farDistance);
            break;
        }
        case I::Lit: color=lightOpaqueScene(); break;
        case I::Atmosphere: {
            const bool timed=beginProfile(ProfilePass::Fog);
            color=applyAtmosphere(color);
            finishProfile(ProfilePass::Fog,timed);
            break;
        }
        case I::Transparent: {
            const bool timed=beginProfile(ProfilePass::Transparency);
            color=drawTransparency(color);
            finishProfile(ProfilePass::Transparency,timed);
            break;
        }
        case I::Scene: {
            if (layer<InspectionStage::Grade) {
                // Raw linear output. No metering, tone curve, lens, bloom,
                // speed effects or grading. The HUD is drawn later by end().
                const auto aa=settings().antiAliasing;
                if (layer==InspectionStage::Screen && (aa==AntiAliasing::TAA ||
                    aa==AntiAliasing::FXAA || aa==AntiAliasing::SMAA || spatialUpscaling())) {
                    if (aa==AntiAliasing::TAA) color=temporalResolve(color);
                    antialias(color);
                } else {
                    const auto read=color==sceneColor?sceneFbo:color==lit.texture?lit.fbo:
                        color==fogTarget.texture?fogTarget.fbo:aerialTarget.fbo;
                    gl.BindFramebuffer(0x8CA8,read); // GL_READ_FRAMEBUFFER
                    gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
                    gl.BindFramebuffer(0x8CA9,outputFramebuffer());
                    gl.BlitFramebuffer(0,0,width,height,0,0,outputWidth,outputHeight,GL_COLOR_BUFFER_BIT,GL_LINEAR);
                    gl.BindFramebuffer(GL_FRAMEBUFFER,outputFramebuffer());
                    gl.Viewport(0,0,outputWidth,outputHeight);
                }
                if (layer>=InspectionStage::Effects) drawLines();
            } else {
                const bool timed=beginProfile(ProfilePass::Post);
                postProcessScene(color,farDistance);
                drawLines();
                finishProfile(ProfilePass::Post,timed);
            }
            break;
        }
        default: throw std::logic_error("Invalid OpenGL scene pass");
        }
    });
    auto& lightsUsed=lightStreams[frameIndex%3u];
    if (lightsUsed.busy && !lightsUsed.fence) lightsUsed.fence=gl.FenceSync(0x9117,0);
    stats.graphPasses+=plan.size();
    // The synthesised frame must exclude UI, which is drawn after the scene and warped by nothing.
    if (layer==InspectionStage::Full) captureFrame();
    gl.BindSampler(13, 0);
    gl.BindFramebuffer(GL_FRAMEBUFFER, outputFramebuffer());
    gl.Viewport(0, 0, outputWidth, outputHeight);
    previousVP = vp;
    previousView = view;
    previousJitter=jitter;
    lastEye = camera.position;
    lastDirection = camera.direction;
    historyValid = true;
    frameIndex++;
    stats.temporalHistoryValid = settings().antiAliasing == AntiAliasing::TAA && historyValid;
    stats.cpuMilliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpuStart).count();
    if (query) {
        gl.EndQuery(0x88BF);
        queryActive[qi] = true;
    }
    queryIndex++;
}

} // namespace rf::gfx
