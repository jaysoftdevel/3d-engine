#include "internal.hpp"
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
    streamVirtualTextures();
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
    const auto mirror=planarView(farDistance);
    prepareCommands(mirror);
    uploadPreparedInstances();
    if (!surfaceDamageTexels.empty()) {
        gl.BindBuffer(0x8C2A,surfaceDamageBuffer);
        gl.BufferData(0x8C2A,surfaceDamageTexels.size()*sizeof(surfaceDamageTexels.front()),
            surfaceDamageTexels.data(),GL_STREAM_DRAW);
    }
    invProjection = inverse(projection);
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
    const bool timeShadows=shadowFbo && beginProfile(ProfilePass::Shadow);
    drawShadows();
    updateLocalShadows();
    finishProfile(ProfilePass::Shadow,timeShadows);
    const bool timeProbes=(requestedProbes[0] || environment.reflectionPlaneHeight) && beginProfile(ProfilePass::Probe);
    updateProbe();
    updatePlanarReflection(mirror);
    finishProfile(ProfilePass::Probe,timeProbes);
    uploadLights();
    drawOpaqueScene(farDistance);
    const unsigned litScene=lightOpaqueScene();
    const bool timeFog=beginProfile(ProfilePass::Fog);
    const unsigned opaque=applyAtmosphere(litScene);
    finishProfile(ProfilePass::Fog,timeFog);
    const bool timeTransparency=beginProfile(ProfilePass::Transparency);
    const unsigned composed=drawTransparency(opaque);
    finishProfile(ProfilePass::Transparency,timeTransparency);
    const bool timePost=beginProfile(ProfilePass::Post);
    postProcessScene(composed,farDistance);
    drawLines();
    finishProfile(ProfilePass::Post,timePost);
    // The synthesised frame must exclude UI, which is drawn after the scene and warped by nothing.
    captureFrame();
    gl.BindSampler(13, 0);
    gl.BindFramebuffer(GL_FRAMEBUFFER, outputFramebuffer());
    gl.Viewport(0, 0, outputWidth, outputHeight);
    previousVP = vp;
    previousView = view;
    previousJitter=jitter;
    lastEye = camera.position;
    lastDirection = camera.direction;
    previousModels.clear();
    if(!compactScene)for (const auto &c : prepared)
        if (c.source && c.source->objectId && !c.source->staticTransform)
            previousModels[c.source->objectId] = {c.instance.model,c.source->tireContact.compression};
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
