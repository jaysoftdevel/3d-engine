#include "../internal.hpp"
#include "version.hpp"
#include "../oit_shader.hpp"
#include "../reflection_shader.hpp"
#include "../shaders.hpp"

#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

namespace rf::gfx {

using namespace vl;

namespace {
Context fromPlatform(Platform &p) {
    return {[&p](const char *n) { return p.resolve(n); },
            [&p] {
                p.dimensions();
                return std::pair{p.width, p.height};
            },
            p.offscreen, {}};
}
} // namespace
Renderer::Renderer(Platform &p, GraphicsSettings s, RendererStartup startup) : Renderer(fromPlatform(p), s, std::move(startup)) {}
Renderer::Renderer(Context c, GraphicsSettings s, RendererStartup startup) : impl(std::make_unique<Impl>(std::move(c), s, std::move(startup))) {
    impl->primitives[0] = createMesh(makeBox());
    impl->primitives[1] = createMesh(makeRock());
    impl->primitives[2] = createMesh(makeCylinder());
    impl->programCache->complete();
}
Renderer::~Renderer() = default;
Renderer::Impl::Impl(Context c, GraphicsSettings s, RendererStartup startup)
    : context(std::move(c)), warmup(startup.warmup), deferOptionalWarmup(startup.deferOptionalWarmup) {
    if (!context.resolve || !context.dimensions)
        throw std::invalid_argument("Context requires resolver and dimensions callbacks");
    gl.load(context.resolve);
    caps.renderer = reinterpret_cast<const char *>(gl.GetString(GL_RENDERER));
    caps.version = reinterpret_cast<const char *>(gl.GetString(GL_VERSION));
    gl.GetIntegerv(0x821B, &caps.major);
    gl.GetIntegerv(0x821C, &caps.minor);
    gl.GetIntegerv(0x0D33, &caps.maxTextureSize);
    gl.GetIntegerv(0x8872, &caps.maxFragmentTextureUnits);
    gl.GetIntegerv(0x8D57, &caps.maxSamples);
    int colorSamples = 1, depthSamples = 1;
    gl.GetIntegerv(0x910E, &colorSamples);
    gl.GetIntegerv(0x910F, &depthSamples);
    caps.maxSamples = std::max(1, std::min({caps.maxSamples, colorSamples, depthSamples}));
    int extensions = 0;
    gl.GetIntegerv(0x821D, &extensions);
    bool bindlessExtension=false;
    caps.anisotropicFiltering=gl_version::supports(caps.major,caps.minor,desktopOpenGLMinor);
    for (int i = 0; i < extensions; i++) {
        std::string e = reinterpret_cast<const char *>(gl.GetStringi(0x1F03, i));
        if (e=="GL_EXT_texture_compression_s3tc" || e=="GL_EXT_texture_compression_dxt1")
            bc1=true;
        if (e=="GL_EXT_texture_sRGB" || e=="GL_EXT_texture_compression_s3tc_srgb")
            bc1Srgb=true;
        bindlessExtension |= e == "GL_ARB_bindless_texture";
        caps.anisotropicFiltering |= e=="GL_EXT_texture_filter_anisotropic" ||
                                     e=="GL_ARB_texture_filter_anisotropic";
        caps.meshShaderExtension |= e == "GL_NV_mesh_shader" || e == "GL_EXT_mesh_shader";
        caps.rayTracingExtension |= e == "GL_NV_ray_tracing" || e == "GL_EXT_ray_tracing";
    }
    caps.computeShaders=true;
    caps.shaderStorage=true;
    caps.indirectDraw=true;
    caps.bindlessTextures = bindlessExtension && gl.GetTextureHandle && gl.MakeTextureHandleResident &&
                            gl.MakeTextureHandleNonResident && gl.UniformHandleui64;
    caps.perAttachmentBlend=true;
    caps.volumeTargets=true;
    caps.maxAnisotropy=1.f;
    if (caps.anisotropicFiltering) gl.GetFloatv(0x84FF,&caps.maxAnisotropy);
    caps.hardwareTessellation=true;
    caps.gpuVirtualTexturing=caps.maxTextureSize>=2048;
    caps.instanceStreaming=true;
    gl.GetIntegerv(0x8E7E,&caps.maxTessellationLevel);
    programCache=std::make_unique<detail::ProgramCache>(gl,std::move(startup));
    report = resolveSettings(s, caps);
    gl.CreateBuffers(1, &instanceBuffer);
    // Hardware-compared bilinear taps at texel corners sum four exact nearest comparisons per fetch for PCF.
    gl.GenSamplers(1, &shadowSampler);
    for (auto [name, value] : std::array<std::pair<unsigned, int>, 6>{{{GL_TEXTURE_MIN_FILTER, 0x2601},
                                                                      {GL_TEXTURE_MAG_FILTER, 0x2601},
                                                                      {GL_TEXTURE_WRAP_S, 0x812D},
                                                                      {GL_TEXTURE_WRAP_T, 0x812D},
                                                                      {0x884C, 0x884E},
                                                                      {0x884D, 0x0203}}})
        gl.SamplerParameteri(shadowSampler, name, value);
    const float shadowBorder[] = {1, 1, 1, 1};
    gl.SamplerParameterfv(shadowSampler, 0x1004, shadowBorder);
    gl.GenVertexArrays(1, &fullscreenVao);
    schedule(sceneProgram,!minimalFrame(),shader::meshVertex, shader::sceneFragment);
    if (caps.gpuVirtualTexturing) {
        auto virtualFragment=shader::sceneFragment;
        virtualFragment.insert(virtualFragment.find('\n')+1,"#define JSD_VIRTUAL_MATERIAL\n");
        schedule(virtualSceneProgram,warmup==ShaderWarmup::Driving && !minimalFrame(),
                 shader::meshVertex,std::move(virtualFragment));
    }
    schedule(minimalProgram,minimalFrame(),shader::meshVertex, shader::minimalFragment);
    auto minimalOpaqueSource=shader::minimalFragment;
    minimalOpaqueSource.insert(minimalOpaqueSource.find('\n')+1,"#define JSD_COMPACT_OPAQUE\n");
    schedule(minimalOpaqueProgram,minimalFrame(),shader::meshVertex,std::move(minimalOpaqueSource));
    if (caps.perAttachmentBlend) {
        std::string oitSource = shader::sceneFragment;
        oitSource.insert(oitSource.find('\n') + 1, "#define JSD_OIT\n");
        const bool active=settings().orderIndependentTransparency && !minimalFrame();
        schedule(oitSceneProgram,active,shader::meshVertex,std::move(oitSource));
        schedule(oitCompositeProgram,active,shader::fullscreen,shader::oitComposite);
    }
    schedule(shadowProgram,!minimalFrame(),shader::shadowVertex, shader::shadowFragment);
    if (caps.hardwareTessellation) {
        const bool tessellated=settings().terrainTessellation!=Quality::Off &&
            settings().tessellationBackend==TessellationBackend::Hardware;
        schedule(tessProgram,tessellated,shader::tessVertex,shader::sceneFragment,
                 shader::tessControl,shader::tessEvaluation);
        schedule(tessShadowProgram,tessellated,shader::tessVertex, "#version 460 core\nvoid main(){}",
                                    shader::tessControl, shader::tessEvaluation);
    }
    schedule(aoProgram,settings().ambientOcclusion>=Quality::Medium,shader::fullscreen, shader::aoFragment);
    schedule(aoBlurProgram,settings().ambientOcclusion>=Quality::Medium,shader::fullscreen, shader::aoBlur);
    schedule(lightingProgram,!minimalFrame(),shader::fullscreen,
        shader::hybridLighting(caps.maxFragmentTextureUnits>=18,caps.maxFragmentTextureUnits>=19));
    schedule(dofProgram,settings().depthOfField!=Quality::Off ||
        (warmup==ShaderWarmup::Driving && !minimalFrame()),shader::fullscreen,shader::dofFragment);
    schedule(tonemapProgram,true,shader::tonemapVertex, shader::tonemapFragment);
    schedule(fxaaProgram,settings().antiAliasing==AntiAliasing::FXAA,shader::fullscreen, shader::fxaaFragment);
    schedule(uiProgram,true,shader::uiVertex, shader::uiFragment);
    initializePreviews();
    gl.GenVertexArrays(1, &uiVao);
    gl.GenBuffers(1, &uiVbo);
    gl.BindVertexArray(uiVao);
    gl.BindBuffer(GL_ARRAY_BUFFER, uiVbo);
    gl.EnableVertexAttribArray(0);
    gl.VertexAttribPointer(0, 2, GL_FLOAT, 0, sizeof(UiVertex), nullptr);
    gl.EnableVertexAttribArray(1);
    gl.VertexAttribPointer(1, 4, GL_FLOAT, 0, sizeof(UiVertex),
                           reinterpret_cast<void *>(offsetof(UiVertex, c)));
    initializeLines();
    initializeSmaa();
    initializeAdvanced();
    initializeLighting();
    initializeStableLighting();
    initializeCinematic();
    initializeUpscale();
    initializeDenoise();
    initializeSubsurface();
    initializeGpuDriven();
    initializeMeshlets();
    initializeHair();
    initializeBindless();
    initializeRtShadows();
    initializeRefraction();
    initializeVisibility();
    initializeWorldGi();
    programCache->beginWarmup(static_cast<unsigned>(startupPrograms.size()));
    for (const auto* pass:startupPrograms) static_cast<void>(static_cast<unsigned>(*pass));
    startupPrograms.clear();
}
Renderer::Impl::~Impl() {
    releaseHair();
    releaseMeshlets();
    releaseGpuDriven();
    releaseVirtualCache();
    releaseReflectionGeometry();
    releaseLines();
    releaseCinematic();
    releaseLighting();
    releaseStableLighting();
    releaseAdvanced();
    releaseTargets();
    for (auto &[k, t] : tiles) {
        (void)k;
        destroy(t);
    }
    for (auto &[id, m] : meshes) {
        (void)id;
        destroy(m);
    }
    for (auto &[id, t] : textures) {
        (void)id;
        releaseBindless(t);
        gl.DeleteTextures(1, &t.object);
    }
    releaseBindlessTable();
    gl.DeleteTextures(1, &smaaArea);
    gl.DeleteTextures(1, &smaaSearch);
    gl.DeleteFramebuffers(1,&previewFramebuffer);
    gl.DeleteRenderbuffers(1,&previewDepth);
    gl.DeleteBuffers(1, &instanceBuffer);
    gl.DeleteSamplers(1, &shadowSampler);
    gl.DeleteBuffers(1, &uiVbo);
    gl.DeleteVertexArrays(1, &uiVao);
    gl.DeleteVertexArrays(1, &fullscreenVao);
}

} // namespace rf::gfx
