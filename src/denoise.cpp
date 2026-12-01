#include "atrous_shader.hpp"
#include "internal.hpp"
#include "shaders.hpp"
#include <stdexcept>

namespace rf::gfx {
using namespace vl;

void Renderer::Impl::initializeDenoise() {
    const bool atrous = settings().denoiser == Denoiser::ATrous && settings().stochasticLighting;
    schedule(atrousTemporalProgram, atrous, shader::fullscreen, lighting::atrousTemporal);
    schedule(atrousFilterProgram, atrous, shader::fullscreen, lighting::atrousFilter);
}
unsigned Renderer::Impl::multiTarget(std::initializer_list<unsigned> textures) {
    unsigned fbo = 0;
    gl.GenFramebuffers(1, &fbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    std::array<unsigned, 4> attachments{};
    unsigned count = 0;
    for (const unsigned texture : textures) {
        attachments[count] = GL_COLOR_ATTACHMENT0 + count;
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, attachments[count], GL_TEXTURE_2D, texture, 0);
        ++count;
    }
    gl.DrawBuffers(int(count), attachments.data());
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Incomplete multi-target framebuffer");
    return fbo;
}
void Renderer::Impl::allocateDenoise() {
    if (settings().denoiser != Denoiser::ATrous || !settings().stochasticLighting || compactScene)
        return;
    atrousIntegrated = target();
    for (unsigned i = 0; i < 2; ++i) {
        atrousHistory[i] = target();
        atrousMoments[i] = target();
    }
    for (unsigned i = 0; i < 2; ++i) {
        atrousTemporalFbo[i] = multiTarget({atrousIntegrated.texture, atrousMoments[i].texture});
        atrousFirstFbo[i] = multiTarget({directHistory[i].texture, atrousHistory[i].texture});
    }
}
void Renderer::Impl::releaseDenoise() {
    for (auto *fbo : {&atrousTemporalFbo[0], &atrousTemporalFbo[1], &atrousFirstFbo[0], &atrousFirstFbo[1]})
        if (*fbo) {
            gl.DeleteFramebuffers(1, fbo);
            *fbo = 0;
        }
    destroy(atrousIntegrated);
    for (auto &t : atrousHistory)
        destroy(t);
    for (auto &t : atrousMoments)
        destroy(t);
}
void Renderer::Impl::denoiseDirectLight() {
    const unsigned next = 1 - directIndex;
    if (settings().denoiser == Denoiser::ATrous && atrousIntegrated.fbo) {
        const bool valid = historyValid && directHistoryValid;
        gl.UseProgram(atrousTemporalProgram);
        sampler(atrousTemporalProgram, "source", sceneDirect, 0);
        sampler(atrousTemporalProgram, "historyColor", atrousHistory[directIndex].texture, 1);
        sampler(atrousTemporalProgram, "historyMoments", atrousMoments[directIndex].texture, 2);
        sampler(atrousTemporalProgram, "motionMap", sceneMotion, 3);
        sampler(atrousTemporalProgram, "surfaceMap", sceneSurface, 4);
        gl.Uniform2f(uniform(atrousTemporalProgram, "pixel"), 1.f / width, 1.f / height);
        integer(atrousTemporalProgram, "valid", valid);
        fullscreen(atrousTemporalProgram, atrousTemporalFbo[next]);
        // The previous frame's filtered light is no longer needed here, so its target is the middle scratch buffer.
        struct Iteration { unsigned input, output; int step; };
        const std::array<Iteration, 3> iterations{{
            {atrousIntegrated.texture, atrousFirstFbo[next], 1},
            {directHistory[next].texture, directHistory[directIndex].fbo, 2},
            {directHistory[directIndex].texture, directHistory[next].fbo, 4}}};
        gl.UseProgram(atrousFilterProgram);
        sampler(atrousFilterProgram, "moments", atrousMoments[next].texture, 4);
        sampler(atrousFilterProgram, "depthMap", sceneDepth, 2);
        sampler(atrousFilterProgram, "normalMap", sceneNormal, 3);
        projectionTerms(atrousFilterProgram, false);
        gl.Uniform2f(uniform(atrousFilterProgram, "pixel"), 1.f / width, 1.f / height);
        for (std::size_t i = 0; i < iterations.size(); ++i) {
            sampler(atrousFilterProgram, "source", iterations[i].input, 0);
            integer(atrousFilterProgram, "stepSize", iterations[i].step);
            integer(atrousFilterProgram, "first", i == 0);
            fullscreen(atrousFilterProgram, iterations[i].output);
        }
        stats.atrousDenoiser = true;
    } else {
        gl.UseProgram(directDenoiseProgram);
        sampler(directDenoiseProgram, "source", sceneDirect, 0);
        sampler(directDenoiseProgram, "history", directHistory[directIndex].texture, 1);
        sampler(directDenoiseProgram, "depthMap", sceneDepth, 2);
        sampler(directDenoiseProgram, "normalMap", sceneNormal, 3);
        sampler(directDenoiseProgram, "motionMap", sceneMotion, 4);
        sampler(directDenoiseProgram, "surfaceMap", sceneSurface, 5);
        sampler(directDenoiseProgram, "albedoMap", sceneAlbedo, 6);
        projectionTerms(directDenoiseProgram, false);
        gl.Uniform2f(uniform(directDenoiseProgram, "pixel"), 1.f / width, 1.f / height);
        integer(directDenoiseProgram, "valid", historyValid && directHistoryValid);
        fullscreen(directDenoiseProgram, directHistory[next].fbo);
    }
    directIndex = next;
    directHistoryValid = true;
}
} // namespace rf::gfx
