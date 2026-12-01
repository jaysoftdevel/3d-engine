#include "internal.hpp"
#include "shaders.hpp"
#include "world_gi_shader.hpp"

namespace rf::gfx {
using namespace vl;

namespace {
constexpr int dimension = 64, atlasEdge = 512, stride = 3;
constexpr unsigned texture3D = 0x806F, clampToEdge = 0x812F, wrapR = 0x8072, points = 0;
// Light that is no longer seen fades with this time constant.
constexpr float persistenceSeconds = 5.f;
}

void Renderer::Impl::initializeWorldGi() {
    schedule(giInjectProgram, false, lighting::giInjectVertex, lighting::giInjectFragment);
    schedule(giResolveProgram, false, shader::fullscreen, lighting::giResolve);
}
void Renderer::Impl::allocateWorldGi() {
    giValid = false;
    if (!settings().worldIllumination || compactScene || !gl.FramebufferTextureLayer)
        return;
    giAccum = texture(atlasEdge, atlasEdge, GL_RGBA16F, GL_RGBA, GL_FLOAT);
    gl.BindTexture(GL_TEXTURE_2D, giAccum);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2600);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, 0x2600);
    gl.GenFramebuffers(1, &giAccumFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, giAccumFbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, giAccum, 0);
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
    gl.GenFramebuffers(1, &giSliceFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, giSliceFbo);
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
    gl.ClearColor(0, 0, 0, 0);
    for (auto &volume : giVolume) {
        gl.GenTextures(1, &volume);
        gl.BindTexture(texture3D, volume);
        gl.TexImage3D(texture3D, 0, GL_RGBA16F, dimension, dimension, dimension, 0, GL_RGBA, GL_FLOAT, nullptr);
        gl.TexParameteri(texture3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl.TexParameteri(texture3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        for (unsigned axis : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, wrapR})
            gl.TexParameteri(texture3D, axis, clampToEdge);
        gl.Viewport(0, 0, dimension, dimension);
        for (int slice = 0; slice < dimension; ++slice) {
            gl.FramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, volume, 0, slice);
            gl.Clear(GL_COLOR_BUFFER_BIT);
        }
    }
    giCurrent = 0;
}
void Renderer::Impl::releaseWorldGi() {
    for (auto *fbo : {&giAccumFbo, &giSliceFbo})
        if (*fbo) {
            gl.DeleteFramebuffers(1, fbo);
            *fbo = 0;
        }
    if (giAccum) {
        gl.DeleteTextures(1, &giAccum);
        giAccum = 0;
    }
    for (auto &volume : giVolume)
        if (volume) {
            gl.DeleteTextures(1, &volume);
            volume = 0;
        }
    giValid = false;
}
bool Renderer::Impl::worldGiActive() const {
    return giAccumFbo && settings().worldIllumination && !customMaterialShader && !compactScene && !probeCapture;
}

void Renderer::Impl::updateWorldGi() {
    giVoxel = std::clamp(settings().viewDistance / 160.f, .25f, 1.f);
    // The volume origin moves in steps of eight voxels so the history shifts rarely and by whole voxels.
    const float snap = giVoxel * 8.f, half = giVoxel * dimension * .5f;
    const V3 origin{std::floor((camera.position.x - half) / snap) * snap,
                    std::floor((camera.position.y - half) / snap) * snap,
                    std::floor((camera.position.z - half) / snap) * snap};
    const int shift[3]{int(std::lround((origin.x - giOrigin.x) / giVoxel)),
                       int(std::lround((origin.y - giOrigin.y) / giVoxel)),
                       int(std::lround((origin.z - giOrigin.z) / giVoxel))};

    // Scatter the lit screen into the atlas: additive radiance and sample count per voxel.
    gl.BindFramebuffer(GL_FRAMEBUFFER, giAccumFbo);
    gl.Viewport(0, 0, atlasEdge, atlasEdge);
    gl.ClearColor(0, 0, 0, 0);
    gl.Clear(GL_COLOR_BUFFER_BIT);
    gl.Disable(0x0B71);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_ONE);
    gl.UseProgram(giInjectProgram);
    sampler(giInjectProgram, "lit", lit.texture, 0);
    sampler(giInjectProgram, "depthMap", sceneDepth, 1);
    matrix(giInjectProgram, "invVp", invVp);
    vector(giInjectProgram, "origin", origin);
    scalar(giInjectProgram, "voxel", giVoxel);
    integer(giInjectProgram, "sceneWidth", width);
    integer(giInjectProgram, "sceneHeight", height);
    const int columns = (width + stride - 1) / stride, rows = (height + stride - 1) / stride;
    integer(giInjectProgram, "offsetX", int(frameIndex % stride));
    integer(giInjectProgram, "offsetY", int((frameIndex / stride) % stride));
    integer(giInjectProgram, "columns", columns);
    integer(giInjectProgram, "stride", stride);
    gl.BindVertexArray(fullscreenVao);
    gl.DrawArrays(points, 0, columns * rows);
    gl.Disable(GL_BLEND);
    ++stats.postPasses;
    ++stats.drawCalls;

    // Merge into the history, one slice at a time.
    const unsigned next = 1 - giCurrent;
    const float dt = std::clamp(environment.deltaSeconds, 0.f, .25f);
    gl.UseProgram(giResolveProgram);
    sampler(giResolveProgram, "accum", giAccum, 0);
    bind(giResolveProgram, "history", giVolume[giCurrent], 1, texture3D);
    integer(giResolveProgram, "shiftX", shift[0]);
    integer(giResolveProgram, "shiftY", shift[1]);
    integer(giResolveProgram, "shiftZ", shift[2]);
    integer(giResolveProgram, "valid", giValid);
    scalar(giResolveProgram, "retention", std::exp(-dt / persistenceSeconds));
    gl.BindFramebuffer(GL_FRAMEBUFFER, giSliceFbo);
    gl.Viewport(0, 0, dimension, dimension);
    gl.BindVertexArray(fullscreenVao);
    for (int slice = 0; slice < dimension; ++slice) {
        gl.FramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, giVolume[next], 0, slice);
        integer(giResolveProgram, "slice", slice);
        gl.DrawArrays(GL_TRIANGLES, 0, 3);
    }
    ++stats.postPasses;
    ++stats.drawCalls;
    giCurrent = next;
    giOrigin = origin;
    giValid = true;
}
} // namespace rf::gfx
