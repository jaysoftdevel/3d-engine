#include "../third_party/smaa/Textures/SearchTex.h"
#include "internal.hpp"
#include "shaders.hpp"
#include "reflection_shader.hpp"
#include "smaa_area.hpp"
#include "smaa_shader.hpp"
#include "oit_shader.hpp"
#include <bit>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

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
Renderer::Impl::Impl(Context c, GraphicsSettings s, RendererStartup startup) : context(std::move(c)), warmup(startup.warmup) {
    if (!context.resolve || !context.dimensions)
        throw std::invalid_argument("Context requires resolver and dimensions callbacks");
    gl.load(context.resolve);
    caps.renderer = reinterpret_cast<const char *>(gl.GetString(GL_RENDERER));
    caps.version = reinterpret_cast<const char *>(gl.GetString(GL_VERSION));
    gl.GetIntegerv(0x821B, &caps.major);
    gl.GetIntegerv(0x821C, &caps.minor);
    if (caps.major < 3 || (caps.major == 3 && caps.minor < 3))
        throw std::runtime_error("Frontier requires desktop OpenGL 3.3 or newer");
    gl.GetIntegerv(0x0D33, &caps.maxTextureSize);
    gl.GetIntegerv(0x8872, &caps.maxFragmentTextureUnits);
    gl.GetIntegerv(0x8D57, &caps.maxSamples);
    int colorSamples = 1, depthSamples = 1;
    gl.GetIntegerv(0x910E, &colorSamples);
    gl.GetIntegerv(0x910F, &depthSamples);
    caps.maxSamples = std::max(1, std::min({caps.maxSamples, colorSamples, depthSamples}));
    int extensions = 0;
    gl.GetIntegerv(0x821D, &extensions);
    const bool gl42 = caps.major > 4 || (caps.major == 4 && caps.minor >= 2);
    bool baseInstance = gl42;
    bool computeExtension = false, storageExtension = false, multiDrawExtension = false, bindlessExtension = false;
    for (int i = 0; i < extensions; i++) {
        std::string e = reinterpret_cast<const char *>(gl.GetStringi(0x1F03, i));
        if (e == "GL_EXT_texture_filter_anisotropic" || e == "GL_ARB_texture_filter_anisotropic")
            caps.anisotropicFiltering = true;
        if (e=="GL_EXT_texture_compression_s3tc" || e=="GL_EXT_texture_compression_dxt1")
            bc1=true;
        if (e=="GL_EXT_texture_sRGB" || e=="GL_EXT_texture_compression_s3tc_srgb")
            bc1Srgb=true;
        if (e=="GL_ARB_base_instance")
            baseInstance=true;
        computeExtension |= e == "GL_ARB_compute_shader";
        storageExtension |= e == "GL_ARB_shader_storage_buffer_object";
        multiDrawExtension |= e == "GL_ARB_multi_draw_indirect" || e == "GL_ARB_draw_indirect";
        bindlessExtension |= e == "GL_ARB_bindless_texture";
        caps.meshShaderExtension |= e == "GL_NV_mesh_shader" || e == "GL_EXT_mesh_shader";
        caps.rayTracingExtension |= e == "GL_NV_ray_tracing" || e == "GL_EXT_ray_tracing";
    }
    const bool gl43 = caps.major > 4 || (caps.major == 4 && caps.minor >= 3);
    caps.computeShaders = (gl43 || computeExtension) && gl.DispatchCompute && gl.ImageMemoryBarrier;
    caps.shaderStorage = (gl43 || storageExtension) && gl.BindBufferBase && gl.BindBufferRange;
    caps.indirectDraw = (gl43 || multiDrawExtension) && gl.DrawElementsIndirect && gl.MultiDrawElementsIndirect;
    caps.bindlessTextures = bindlessExtension && gl.GetTextureHandle && gl.MakeTextureHandleResident &&
                            gl.MakeTextureHandleNonResident && gl.UniformHandleui64;
    caps.perAttachmentBlend = caps.major >= 4 && gl.BlendFunci && gl.BlendFuncSeparatei;
    caps.volumeTargets = gl.FramebufferTextureLayer != nullptr;
    if (caps.anisotropicFiltering)
        gl.GetFloatv(0x84FF, &caps.maxAnisotropy);
    caps.hardwareTessellation = (caps.major >= 4) && gl.PatchParameteri;
    caps.gpuVirtualTexturing = gl42 &&
        caps.maxTextureSize>=2048 && gl.BindImageTexture && gl.ImageMemoryBarrier;
    caps.instanceStreaming = baseInstance && gl.DrawArraysInstancedBaseInstance && gl.DrawElementsInstancedBaseInstance;
    if (caps.hardwareTessellation)
        gl.GetIntegerv(0x8E7E, &caps.maxTessellationLevel);
    programCache=std::make_unique<detail::ProgramCache>(gl,std::move(startup));
    report = resolveSettings(s, caps);
    gl.GenBuffers(1, &instanceBuffer);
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
        const auto variant=[](std::string source,const char* defines) {
            source.replace(0,17,"#version 420 core");
            source.insert(source.find('\n')+1,defines);
            return source;
        };
        schedule(virtualSceneProgram,warmup==ShaderWarmup::Driving && !minimalFrame(),
                 variant(shader::meshVertex,""),variant(shader::sceneFragment,"#define JSD_VIRTUAL_MATERIAL\n"));
    }
    schedule(minimalProgram,minimalFrame(),shader::meshVertex, shader::minimalFragment);
    if (caps.perAttachmentBlend) {
        std::string oitSource = shader::sceneFragment;
        oitSource.insert(oitSource.find('\n') + 1, "#define JSD_OIT\n");
        schedule(oitSceneProgram, false, shader::meshVertex, std::move(oitSource));
        schedule(oitCompositeProgram, false, shader::fullscreen, shader::oitComposite);
    }
    schedule(shadowProgram,!minimalFrame(),shader::shadowVertex, shader::shadowFragment);
    if (caps.hardwareTessellation) {
        const bool tessellated=settings().terrainTessellation!=Quality::Off &&
            settings().tessellationBackend==TessellationBackend::Hardware;
        std::string fs = shader::sceneFragment;
        fs.replace(0, 17, "#version 400 core");
        schedule(tessProgram,tessellated,shader::tessVertex, fs, shader::tessControl, shader::tessEvaluation);
        schedule(tessShadowProgram,tessellated,shader::tessVertex, "#version 400 core\nvoid main(){}",
                                    shader::tessControl, shader::tessEvaluation);
    }
    schedule(aoProgram,settings().ambientOcclusion>=Quality::Medium,shader::fullscreen, shader::aoFragment);
    schedule(aoBlurProgram,settings().ambientOcclusion>=Quality::Medium,shader::fullscreen, shader::aoBlur);
    schedule(lightingProgram,!minimalFrame(),shader::fullscreen, shader::hybridLighting(caps.maxFragmentTextureUnits >= 18));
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
void Renderer::Impl::schedule(ShaderProgram& pass,bool active,std::string vertex,std::string fragment,
                              const char* control,const char* evaluation) {
    pass.prepare(gl,[this,vertex=std::move(vertex),fragment=std::move(fragment),control,evaluation] {
        return program(vertex,fragment,control,evaluation);
    });
    if (active || warmup==ShaderWarmup::All) startupPrograms.push_back(&pass);
}
void Renderer::Impl::scheduleCompute(ShaderProgram& pass,std::string source) {
    // Compute programs are few and cheap to build, so they link on first use and bypass the binary cache.
    pass.prepare(gl,[this,source=std::move(source)] { return linkCompute(source); });
}
unsigned Renderer::Impl::linkCompute(const std::string& source) {
    const unsigned shader = gl.CreateShader(0x91B9);
    const char* text = source.c_str();
    gl.ShaderSource(shader, 1, &text, nullptr);
    gl.CompileShader(shader);
    int ok = 0;
    gl.GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char message[8192]{};
        gl.GetShaderInfoLog(shader, sizeof(message), nullptr, message);
        gl.DeleteShader(shader);
        throw std::runtime_error(std::string("Compute shader compile: ") + message);
    }
    const unsigned p = gl.CreateProgram();
    gl.AttachShader(p, shader);
    gl.LinkProgram(p);
    gl.DeleteShader(shader);
    gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char message[8192]{};
        gl.GetProgramInfoLog(p, sizeof(message), nullptr, message);
        gl.DeleteProgram(p);
        throw std::runtime_error(std::string("Compute shader link: ") + message);
    }
    uniforms.erase(p);
    return p;
}
unsigned Renderer::Impl::program(const std::string &vs, const std::string &fs, const char *tcs,
                                 const char *tes) {
    const auto program=programCache->get(vs,fs,tcs,tes,[&]{return linkProgram(vs,fs,tcs,tes);});
    uniforms.erase(program);return program;
}
const ShaderCacheStatistics& Renderer::shaderCacheStatistics() const {return impl->programCache->statistics();}
unsigned Renderer::Impl::linkProgram(const std::string& vs,const std::string& fs,const char* tcs,const char* tes){
    std::vector<unsigned> shaders;
    unsigned p = gl.CreateProgram();
    if(programCache->retrievable())gl.ProgramParameteri(p,0x8257,1);
    try {
        auto attach = [&](unsigned type, const std::string &source) {
            unsigned s = gl.CreateShader(type);
            shaders.push_back(s);
            const char *text = source.c_str();
            gl.ShaderSource(s, 1, &text, nullptr);
            gl.CompileShader(s);
            int ok = 0;
            gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                char message[8192]{};
                gl.GetShaderInfoLog(s, sizeof(message), nullptr, message);
                throw std::runtime_error(std::string("Shader compile: ") + message);
            }
            gl.AttachShader(p, s);
        };
        attach(GL_VERTEX_SHADER, vs);
        if (tcs)
            attach(0x8E88, tcs);
        if (tes)
            attach(0x8E87, tes);
        attach(GL_FRAGMENT_SHADER, fs);
        gl.LinkProgram(p);
        int ok = 0;
        gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            char message[8192]{};
            gl.GetProgramInfoLog(p, sizeof(message), nullptr, message);
            throw std::runtime_error(std::string("Shader link: ") + message);
        }
        for (auto s : shaders)
            gl.DeleteShader(s);
        uniforms.erase(p);
        return p;
    } catch (...) {
        for (auto s : shaders)
            gl.DeleteShader(s);
        gl.DeleteProgram(p);
        throw;
    }
}
// Vertex layout and per-instance attributes of the bound vertex array; shared by meshes and meshlet-ordered copies.
void Renderer::Impl::describeVertexArray(unsigned vbo) {
    gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
    size_t offsets[] = {offsetof(Vertex, p), offsetof(Vertex, n), offsetof(Vertex, c), offsetof(Vertex, u)};
    for (unsigned i = 0; i < 4; i++) {
        gl.EnableVertexAttribArray(i);
        gl.VertexAttribPointer(i,
                               i == 2   ? 4
                               : i == 3 ? 2
                                        : 3,
                               GL_FLOAT, 0, sizeof(Vertex), reinterpret_cast<void *>(offsets[i]));
    }
    gl.BindBuffer(GL_ARRAY_BUFFER, instanceBuffer);
    for (unsigned col = 0; col < 4; col++)
        for (unsigned kind = 0; kind < 2; kind++) {
            unsigned attribute = 4 + kind * 4 + col;
            gl.EnableVertexAttribArray(attribute);
            gl.VertexAttribPointer(attribute, 4, GL_FLOAT, 0, sizeof(GpuInstance),
                                   reinterpret_cast<void *>((kind ? offsetof(GpuInstance, previous)
                                                                  : offsetof(GpuInstance, model)) +
                                                            col * 4 * sizeof(float)));
            gl.VertexAttribDivisor(attribute, 1);
        }
    gl.EnableVertexAttribArray(12);
    gl.VertexAttribPointer(12, 4, GL_FLOAT, 0, sizeof(GpuInstance),
                           reinterpret_cast<void *>(offsetof(GpuInstance, color)));
    gl.VertexAttribDivisor(12, 1);
    for (unsigned col = 0; col < 3; col++) {
        gl.EnableVertexAttribArray(13 + col);
        gl.VertexAttribPointer(
            13 + col, 4, GL_FLOAT, 0, sizeof(GpuInstance),
            reinterpret_cast<void *>(offsetof(GpuInstance, normal) + col * 4 * sizeof(float)));
        gl.VertexAttribDivisor(13 + col, 1);
    }
}
GpuMesh Renderer::Impl::upload(std::span<const Vertex> v) {
    // Deduplicate complete vertices: UV/normal/color seams remain distinct.
    using VertexKey = std::array<unsigned, 12>;
    struct VertexHash {
        size_t operator()(const VertexKey &key) const {
            size_t h = 1469598103934665603ull;
            for (auto value : key)
                h = (h ^ value) * 1099511628211ull;
            return h;
        }
    };
    std::unordered_map<VertexKey, unsigned, VertexHash> lookup;
    lookup.reserve(v.size());
    std::vector<Vertex> vertices;
    std::vector<unsigned> indices;
    vertices.reserve(v.size());
    indices.reserve(v.size());
    for (const auto &vertex : v) {
        std::array<float, 12> values{vertex.p.x, vertex.p.y, vertex.p.z, vertex.n.x, vertex.n.y, vertex.n.z,
                                     vertex.c.r, vertex.c.g, vertex.c.b, vertex.c.a, vertex.u,   vertex.v};
        auto key = std::bit_cast<VertexKey>(values);
        auto [entry, inserted] = lookup.try_emplace(key, unsigned(vertices.size()));
        if (inserted)
            vertices.push_back(vertex);
        indices.push_back(entry->second);
    }
    if (vertices.size()*sizeof(Vertex)+indices.size()*sizeof(unsigned)<v.size_bytes())
        return upload(vertices,indices);
    return upload(v,{});
}

GpuMesh Renderer::Impl::upload(std::span<const Vertex> v, std::span<const unsigned> indices) {
    GpuMesh m;
    m.count=indices.empty()?v.size():indices.size();
    m.uniqueVertices=v.size();
    gl.GenVertexArrays(1,&m.vao);
    gl.GenBuffers(1,&m.vbo);
    gl.BindVertexArray(m.vao);
    gl.BindBuffer(GL_ARRAY_BUFFER,m.vbo);
    gl.BufferData(GL_ARRAY_BUFFER,v.size_bytes(),v.data(),0x88E4);
    if (!indices.empty()) {
        gl.GenBuffers(1,&m.ibo);
        gl.BindBuffer(0x8893,m.ibo);
        gl.BufferData(0x8893,indices.size_bytes(),indices.data(),0x88E4);
    }
    describeVertexArray(m.vbo);
    if (!v.empty()) {
        V3 lo = v[0].p, hi = lo;
        for (auto &p : v) {
            lo = {std::min(lo.x, p.p.x), std::min(lo.y, p.p.y), std::min(lo.z, p.p.z)};
            hi = {std::max(hi.x, p.p.x), std::max(hi.y, p.p.y), std::max(hi.z, p.p.z)};
        }
        m.center = (lo + hi) * .5f;
        m.halfExtent = (hi - lo) * .5f;
        for (auto &p : v) {
            m.radius = std::max(m.radius, distance(p.p, m.center));
            m.maxAbsV = std::max(m.maxAbsV, std::abs(p.v));
        }
    }
    return m;
}
void Renderer::Impl::destroy(GpuMesh &m) {
    for(auto &lod:m.lods)destroy(lod);
    if (m.meshletBuffer)
        gl.DeleteBuffers(1, &m.meshletBuffer);
    if (m.meshletIbo)
        gl.DeleteBuffers(1, &m.meshletIbo);
    if (m.meshletVao)
        gl.DeleteVertexArrays(1, &m.meshletVao);
    if (m.ibo)
        gl.DeleteBuffers(1, &m.ibo);
    if (m.vbo)
        gl.DeleteBuffers(1, &m.vbo);
    if (m.vao)
        gl.DeleteVertexArrays(1, &m.vao);
    m = {};
}
void Renderer::Impl::destroy(Tile &t) {
    destroy(t.mesh);
    if (t.heightMap)
        gl.DeleteTextures(1, &t.heightMap);
    t = {};
}
unsigned Renderer::Impl::texture(int w, int h, unsigned internal, unsigned format, unsigned type,
                                 const void *data) {
    unsigned tex = 0;
    gl.GenTextures(1, &tex);
    gl.BindTexture(GL_TEXTURE_2D, tex);
    gl.TexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, data);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}
void Renderer::Impl::upload(GpuTexture &t) {
    if (!t.mips.empty()) {
        refreshStreamTexture(t);
        return;
    }
    if (t.screenImage && t.object && t.pixels.empty()) return; // GPU-rendered UI atlas.
    int cap =
        std::min(caps.maxTextureSize, t.screenImage?std::max(2048,textureEdgeLimit(settings().textureQuality)):textureEdgeLimit(settings().textureQuality));
    float scale = std::min(1.f, float(cap) / std::max(t.width, t.height));
    int w = std::max(1, int(t.width * scale)), h = std::max(1, int(t.height * scale));
    if(settings().textureQuality==TextureQuality::Lowest&&!t.averageReady&&t.width<=64&&t.height<=64){std::array<double,4>sum{};for(size_t n=0;n<size_t(t.width)*t.height;n++)for(int c=0;c<4;c++)sum[c]+=t.pixels[n*4+c];for(int c=0;c<4;c++)t.average[c]=float(sum[c]/(double(t.width)*t.height*255));t.averageReady=true;}
    if (t.object && t.uploadedWidth == w && t.uploadedHeight == h) {
        gl.BindTexture(GL_TEXTURE_2D, t.object);
        if (caps.anisotropicFiltering)
            gl.TexParameterf(GL_TEXTURE_2D, 0x84FE, settings().anisotropy);
        return;
    }
    std::vector<unsigned char> resized;
    const unsigned char *pixels = t.pixels.data();
    if (w != t.width || h != t.height) {
    resized.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int x0 = x * t.width / w, x1 = std::max(x0 + 1, (x + 1) * t.width / w), y0 = y * t.height / h,
                y1 = std::max(y0 + 1, (y + 1) * t.height / h);
            unsigned sum[4]{};
            for (int sy = y0; sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++)
                    for (int c = 0; c < 4; c++)
                        sum[c] += t.pixels[(sy * t.width + sx) * 4 + c];
            unsigned count = (x1 - x0) * (y1 - y0);
            for (int c = 0; c < 4; c++)
                resized[(y * w + x) * 4 + c] = sum[c] / count;
        }
    pixels = resized.data();
    }
    if(settings().textureQuality==TextureQuality::Lowest&&!t.averageReady){std::array<double,4>sum{};for(size_t n=0;n<size_t(w)*h;n++)for(int c=0;c<4;c++)sum[c]+=pixels[n*4+c];for(int c=0;c<4;c++)t.average[c]=float(sum[c]/(double(w)*h*255));t.averageReady=true;}
    if (!t.object)
        gl.GenTextures(1, &t.object);
    gl.BindTexture(GL_TEXTURE_2D, t.object);
    gl.TexImage2D(GL_TEXTURE_2D, 0, t.srgb ? 0x8C43 : GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                  pixels);
    gl.GenerateMipmap(GL_TEXTURE_2D);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2703);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x2901);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x2901);
    if (caps.anisotropicFiltering)
        gl.TexParameterf(GL_TEXTURE_2D, 0x84FE, settings().anisotropy);
    t.uploadedWidth = w;
    t.uploadedHeight = h;
}
const Capabilities &Renderer::capabilities() const {
    return impl->caps;
}
const SettingsReport &Renderer::settings() const {
    return impl->report;
}
const Statistics &Renderer::statistics() const {
    return impl->stats;
}
SettingsReport Renderer::setSettings(GraphicsSettings s) {
    auto old = impl->report.effective;
    auto next = resolveSettings(s, impl->caps);
    impl->report = next;
    if (old.gpuTargetHz!=next.effective.gpuTargetHz) impl->gpuBudget={};
    if (old != next.effective) {
        // Uniform/texture-only edits retain all existing framebuffer storage.
        impl->buffersDirty |= old.renderScale != next.effective.renderScale ||
            old.antiAliasing != next.effective.antiAliasing ||
            old.msaaSamples != next.effective.msaaSamples || old.shadows != next.effective.shadows ||
            (old.ambientOcclusion == Quality::Off) != (next.effective.ambientOcclusion == Quality::Off) ||
            (old.ambientOcclusion >= Quality::Medium) != (next.effective.ambientOcclusion >= Quality::Medium) ||
            (old.depthOfField == Quality::Off) != (next.effective.depthOfField == Quality::Off) ||
            (old.volumetricFog == Quality::Off) != (next.effective.volumetricFog == Quality::Off) ||
            (old.motionBlur == Quality::Off) != (next.effective.motionBlur == Quality::Off) ||
            (old.reflections == Quality::Off) != (next.effective.reflections == Quality::Off) ||
            old.globalIllumination != next.effective.globalIllumination ||
            (old.illuminationQuality == Quality::Off) != (next.effective.illuminationQuality == Quality::Off) ||
            old.bloom != next.effective.bloom || old.stochasticLighting!=next.effective.stochasticLighting ||
            old.orderIndependentTransparency != next.effective.orderIndependentTransparency ||
            old.upscaler != next.effective.upscaler || old.frameInterpolation != next.effective.frameInterpolation ||
            old.denoiser != next.effective.denoiser || old.reservoirLighting != next.effective.reservoirLighting ||
            old.worldRayShadows != next.effective.worldRayShadows ||
            old.screenSpaceRefraction != next.effective.screenSpaceRefraction ||
            old.visibilityBuffer != next.effective.visibilityBuffer ||
            old.worldIllumination != next.effective.worldIllumination ||
            old.pagedShadows != next.effective.pagedShadows ||
            (old.subsurfaceScattering == Quality::Off) != (next.effective.subsurfaceScattering == Quality::Off);
        if (old.autoFocus != next.effective.autoFocus || old.depthOfField != next.effective.depthOfField)
            impl->focusValid = false;
        impl->historyValid = false;impl->directHistoryValid=false;
        if (old.textureQuality != next.effective.textureQuality ||
            old.anisotropy != next.effective.anisotropy) {
            impl->sunShadowsValid = false;
            for (auto &[id, t] : impl->textures) {
                (void)id;
                impl->upload(t);
            }
        }
    }
    return next;
}
namespace {
void validateMeshVertices(std::span<const Vertex> v) {
    for (auto &p : v)
        for (float f : {p.p.x, p.p.y, p.p.z, p.n.x, p.n.y, p.n.z, p.c.r, p.c.g, p.c.b, p.c.a, p.u, p.v})
            if (!std::isfinite(f))
                throw std::invalid_argument("Mesh contains nonfinite vertices");
    for (auto &p : v)
        if (dot(p.n, p.n) < 1e-12f)
            throw std::invalid_argument("Mesh contains a zero-length normal");
}
}

void validateMesh(std::span<const Vertex> v) {
    if (v.empty() || v.size()%3 || v.size()>3000000)
        throw std::invalid_argument("Mesh must contain a bounded triangle list");
    validateMeshVertices(v);
}
MeshId Renderer::createMesh(std::span<const Vertex> v) {
    validateMesh(v);
    unsigned id = impl->nextMesh++;
    impl->meshes.emplace(id, impl->upload(v));
    if(impl->observer)impl->observer->meshCreated({id},v);
    return {id};
}
void validateIndexedMesh(std::span<const Vertex> vertices,std::span<const unsigned> triangles) {
    if (vertices.empty() || vertices.size()>1000000 || triangles.empty() ||
        triangles.size()%3 || triangles.size()>3000000 ||
        std::any_of(triangles.begin(),triangles.end(),[&](unsigned index){return index>=vertices.size();}))
        throw std::invalid_argument("Mesh must contain bounded triangle indices");
    validateMeshVertices(vertices);
}
void observeIndexedMesh(SceneObserver& observer,MeshId id,std::span<const Vertex> vertices,
                        std::span<const unsigned> triangles) {
    std::vector<Vertex> expanded;
    expanded.reserve(triangles.size());
    for (auto index:triangles) expanded.push_back(vertices[index]);
    observer.meshCreated(id,expanded);
}
MeshId Renderer::createIndexedMesh(std::span<const Vertex> vertices, std::span<const unsigned> triangles) {
    validateIndexedMesh(vertices,triangles);
    const MeshId id{impl->nextMesh++};
    impl->meshes.emplace(id.value,impl->upload(vertices,triangles));
    if (impl->observer) observeIndexedMesh(*impl->observer,id,vertices,triangles);
    return id;
}
void Renderer::observe(SceneObserver *observer){impl->observer=observer;if(observer){observer->meshCreated(impl->primitives[0],makeBox());observer->meshCreated(impl->primitives[1],makeRock());observer->meshCreated(impl->primitives[2],makeCylinder());}}
void Renderer::destroyMesh(MeshId id) {
    for (auto primitive : impl->primitives)
        if (primitive == id)
            throw std::invalid_argument("Built-in primitive meshes are engine-owned");
    auto it = impl->meshes.find(id.value);
    if (const auto staged=impl->stagedMeshes.find(id.value); staged!=impl->stagedMeshes.end()) {
        if (it!=impl->meshes.end())
            impl->streamedMeshBytes-=staged->second.bytes();
        impl->stagedMeshes.erase(staged);
    }
    if (it != impl->meshes.end()) {
        impl->destroy(it->second);
        impl->meshes.erase(it);
    }
}
TextureId Renderer::createTexture(int w, int h, std::span<const unsigned char> bytes, bool srgb) {
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || size_t(w) * h * 4 != bytes.size() ||
        bytes.size() > 256 * 1024 * 1024)
        throw std::invalid_argument("Invalid bounded RGBA texture");
    GpuTexture t;
    t.width = w;
    t.height = h;
    t.srgb = srgb;
    t.pixels.assign(bytes.begin(), bytes.end());
    impl->upload(t);
    unsigned id = impl->nextTexture++;
    impl->textures.emplace(id, std::move(t));
    if(impl->observer)impl->observer->textureCreated({id},w,h,bytes,srgb);
    return {id};
}
void Renderer::destroyTexture(TextureId id) {
    auto it = impl->textures.find(id.value);
    if (it != impl->textures.end()) {
        impl->sunShadowsValid = false;
        impl->releaseBindless(it->second);
        impl->gl.DeleteTextures(1, &it->second.object);
        impl->textures.erase(it);
    }
}
std::pair<int, int> Renderer::textureDimensions(TextureId id) const {
    auto it = impl->textures.find(id.value);
    if (it == impl->textures.end())
        return {};
    return {it->second.uploadedWidth, it->second.uploadedHeight};
}
void Renderer::begin(const Camera &camera, const Environment &environment) {
    auto &i = *impl;
    for (float f : {camera.position.x,          camera.position.y,
                    camera.position.z,          camera.direction.x,
                    camera.direction.y,         camera.direction.z,
                    environment.sunDirection.x, environment.sunDirection.y,
                    environment.sunDirection.z, environment.sunColor.r,
                    environment.sunColor.g,     environment.sunColor.b,
                    environment.skyColor.r,     environment.skyColor.g,
                    environment.skyColor.b,     environment.groundColor.r,
                    environment.groundColor.g,  environment.groundColor.b,
                    environment.sunIntensity,   environment.ambientIntensity,
                    environment.fogDensity,     environment.storm,environment.bloomScale,environment.sunAngularRadius})
        if (!std::isfinite(f))
            throw std::invalid_argument("Nonfinite camera/environment state");
    if (!std::isfinite(camera.fovDegrees) || camera.fovDegrees < 10 || camera.fovDegrees > 150 ||
        !std::isfinite(camera.nearPlane) || camera.nearPlane <= 0 ||
        !std::isfinite(camera.farPlane) || camera.farPlane<0 ||
        camera.nearPlane >= (camera.farPlane>0?camera.farPlane:i.settings().viewDistance) || length(camera.direction) < .001f)
        throw std::invalid_argument("Invalid camera projection");
    auto &a = environment.atmosphere;
    for (float f : {a.time, a.turbidity, a.cloudCoverage, a.cloudDensity, a.cloudBase, a.cloudThickness,
                    a.wind.x, a.wind.y, a.wind.z, environment.shadowDistance, environment.imageRotation, environment.deltaSeconds})
        if (!std::isfinite(f))
            throw std::invalid_argument("Nonfinite atmosphere");
    if (int(a.clouds) < 0 || int(a.clouds) > 4 || a.cloudCoverage < 0 || a.cloudCoverage > 1 ||
        a.cloudDensity < 0 || a.cloudDensity > 10 || a.cloudThickness < 1 || a.cloudBase < 1 ||
        environment.shadowDistance < 0 || environment.bloomScale<0 || environment.bloomScale>4 ||
        environment.sunAngularRadius<0 || environment.sunAngularRadius>.2f)
        throw std::invalid_argument("Invalid atmosphere/shadow range");
    if (camera.optics) camera.optics->validate();
    for (float weight:{environment.imageLightingWeight,environment.imageBackgroundWeight})
        if (!std::isfinite(weight) || weight<0 || weight>1)
            throw std::invalid_argument("Invalid HDR environment weight");
    const auto& aerial=environment.aerial;
    for (float v:{aerial.extinctionPerMetre,aerial.referenceHeightMetres,aerial.scaleHeightMetres,
                   aerial.albedo.r,aerial.albedo.g,aerial.albedo.b})
        if (!std::isfinite(v)) throw std::invalid_argument("Nonfinite aerial perspective");
    if (aerial.extinctionPerMetre<0 || aerial.extinctionPerMetre>.25f ||
        aerial.scaleHeightMetres<1 || aerial.albedo.r<0 || aerial.albedo.g<0 || aerial.albedo.b<0 ||
        aerial.albedo.r>1 || aerial.albedo.g>1 || aerial.albedo.b>1)
        throw std::invalid_argument("Invalid aerial perspective");
    if (environment.sunIlluminanceLux && (!std::isfinite(*environment.sunIlluminanceLux) || *environment.sunIlluminanceLux < 0))
        throw std::invalid_argument("Invalid sun illuminance");
    i.camera = camera;
    if (camera.optics) i.camera.fovDegrees = camera.optics->verticalFovDegrees();
    i.camera.direction = normalized(camera.direction);
    i.environment = environment;
    if (environment.sunIlluminanceLux) {
        float y=.2126f*environment.sunColor.r+.7152f*environment.sunColor.g+.0722f*environment.sunColor.b;
        if (y<=0 && *environment.sunIlluminanceLux>0) throw std::invalid_argument("Illuminant must have positive luminance");
        if (y>0) {i.environment.sunColor.r/=y;i.environment.sunColor.g/=y;i.environment.sunColor.b/=y;}
        i.environment.sunIntensity = *environment.sunIlluminanceLux;
    }
    i.commands.clear();
    i.surfaceDamageTexels.clear();
    i.surfaceDamageRanges.clear();
    i.lineCommands.clear();
    i.requestedProbes={};i.activeProbes={};i.fogVolumes.clear();i.contactDepthValid=false;i.scatterCommands.clear();
    for (const auto id:i.textureRequests)
        if (auto it=i.textures.find(id);it!=i.textures.end()) it->second.requestedMip=-1;
    i.textureRequests.clear();
    for (const auto id:i.meshRequests)
        if (auto it=i.stagedMeshes.find(id);it!=i.stagedMeshes.end()) it->second.requested=false;
    i.meshRequests.clear();
    i.lights.clear();
    i.physicalLighting = environment.sunIlluminanceLux.has_value() || (camera.optics && camera.optics->physicalExposure);
    i.particleCommands.clear();
    i.hairCommands.clear();
    i.uiImages.clear();
    i.ui.clear();
    i.uiBackground.reset();
    i.terrainRequested = false;
    i.rendered = false;
    i.stats = {};
    i.stats.gpuMilliseconds = i.lastGpuMilliseconds;
    i.stats.terrainWorkers = i.jobs.count();
}
void Renderer::beginUi(Color background) {
    for(float value:{background.r,background.g,background.b,background.a})
        if(!std::isfinite(value))throw std::invalid_argument("Nonfinite UI background");
    begin({{}, {0,0,1},60.f,.08f,std::nullopt});
    impl->uiBackground=background;
    resetHistory(false);
}
SurfaceDamageId Renderer::surfaceDamage(std::span<const SurfaceMark> marks) {
    if (marks.empty()) return {};
    auto& ranges=impl->surfaceDamageRanges;
    auto& texels=impl->surfaceDamageTexels;
    if (marks.size()>8 || ranges.size()>=2048 || impl->rendered)
        throw std::invalid_argument("Invalid surface damage registration for this frame");
    float padding=0.f;
    uint64_t stamp=1469598103934665603ull;
    for (const auto& m:marks) {
        for (float v:{m.center.x,m.center.y,m.center.z,m.offset.x,m.offset.y,m.offset.z,m.radius}) {
            if (!std::isfinite(v)) throw std::invalid_argument("Nonfinite surface damage");
            stamp=(stamp^std::bit_cast<unsigned>(v))*1099511628211ull;
        }
        const float displacement=length(m.offset);
        if (m.radius<=0.f || m.radius>5.f || displacement>m.radius*.48f ||
            !std::isfinite(m.abrasion) || m.abrasion<0.f || m.abrasion>1.f ||
            !std::isfinite(m.travel.x) || !std::isfinite(m.travel.y) || !std::isfinite(m.travel.z))
            throw std::invalid_argument("Invalid surface mark radius, offset or abrasion");
        padding+=displacement;
    }
    ranges.push_back({unsigned(texels.size()),padding,stamp});
    texels.push_back({float(marks.size()),0.f,0.f,0.f});
    for (const auto& m:marks) {
        const auto travel=normalized(m.travel);
        texels.push_back({m.center.x,m.center.y,m.center.z,m.radius});
        texels.push_back({m.offset.x,m.offset.y,m.offset.z,m.abrasion});
        texels.push_back({travel.x,travel.y,travel.z,0.f});
    }
    return {unsigned(ranges.size())};
}
void Renderer::submit(const Draw &draw) {
    auto &i = *impl;
    if (!i.meshes.contains(draw.mesh.value))
        throw std::invalid_argument("Unknown mesh handle");
    if (const auto staged=i.stagedMeshes.find(draw.mesh.value);staged!=i.stagedMeshes.end())
        staged->second.requestedFrame=i.frameIndex;
    if (draw.material.albedoTexture.value && !i.textures.contains(draw.material.albedoTexture.value))
        throw std::invalid_argument("Unknown texture handle");
    if (draw.material.virtualTexture.value && (!i.vt.sources.contains(draw.material.virtualTexture.value) ||
            draw.material.alphaMode!=AlphaMode::Opaque || draw.material.surface!=SurfaceKind::Textured))
        throw std::invalid_argument("Invalid opaque virtual material");
    auto &t = draw.transform;
    for (float f : {t.position.x,
                    t.position.y,
                    t.position.z,
                    t.scale.x,
                    t.scale.y,
                    t.scale.z,
                    t.yaw,
                    draw.material.roughness,
                    draw.material.metallic,
                    draw.material.albedo.r,
                    draw.material.albedo.g,
                    draw.material.albedo.b,
                    draw.material.albedo.a,
                    draw.material.emissive.r,
                    draw.material.emissive.g,
                    draw.material.emissive.b,
                    t.pitch,
                    t.roll,
                    draw.material.textureScale,
                    draw.material.macroVariation,
                    draw.material.clearcoat,
                    draw.material.clearcoatRoughness,
                    draw.material.windStrength,
                    draw.material.occlusionStrength})
        if (!std::isfinite(f))
            throw std::invalid_argument("Nonfinite draw state");
    for(float f:{draw.material.wetness,draw.material.dust,draw.material.sheen,draw.material.wetnessVariation,
                 draw.material.grazingOpacity,draw.material.glassReflectance,draw.material.indirectSpecular,draw.material.diffuseWrap})
        if(!std::isfinite(f)||f<0||f>1)throw std::invalid_argument("Invalid material layer weight");
    if (unsigned(draw.material.waterMotion)>unsigned(WaterMotion::Ripple) ||
        !std::isfinite(draw.material.waveStrength) || draw.material.waveStrength<0.f || draw.material.waveStrength>4.f)
        throw std::invalid_argument("Invalid water displacement");
    const auto [tireRadius,tireCompression]=draw.tireContact;
    if (!std::isfinite(tireRadius) || !std::isfinite(tireCompression) || tireRadius<0.f ||
        tireCompression<0.f || tireCompression>tireRadius*.25f)
        throw std::invalid_argument("Invalid tire contact dimensions");
    if (draw.surfaceDamage.marks.value>i.surfaceDamageRanges.size() ||
        (draw.surfaceDamage.marks.value && tireRadius>0.f))
        throw std::invalid_argument("Invalid frame-local surface damage handle or conflicting tire deformation");
    const float ior=draw.material.glassIOR;
    if (!std::isfinite(ior) || (ior!=0.f && (ior<1.f || ior>2.6f || draw.material.alphaMode!=AlphaMode::Blend)))
        throw std::invalid_argument("Glass IOR requires a blended material and a value between 1 and 2.6");
    if (!std::isfinite(draw.material.glassThickness) || draw.material.glassThickness<0.f || draw.material.glassThickness>10.f)
        throw std::invalid_argument("Glass thickness must be between 0 and 10 metres");
    const auto& detail=draw.material.detail;
    if (!std::isfinite(detail.cellsPerMetre) || detail.cellsPerMetre<0 || detail.cellsPerMetre>1024)
        throw std::invalid_argument("Invalid material detail scale");
    for (float strength:{detail.color,detail.relief,detail.roughness})
        if (!std::isfinite(strength) || strength<0.f || strength>1.f)
            throw std::invalid_argument("Invalid material detail strength");
    if(!std::isfinite(draw.material.anisotropy)||std::abs(draw.material.anisotropy)>.95f)
        throw std::invalid_argument("Invalid material anisotropy");
    if (int(draw.material.surface)<0||int(draw.material.surface)>int(SurfaceKind::CorridorDeck)||draw.material.surfaceSeed>2147483647u)
        throw std::invalid_argument("Invalid procedural surface");
    if (draw.material.occlusionStrength < 0 || draw.material.occlusionStrength > 1 ||
        draw.material.textureScale <= 0 || draw.material.macroVariation < 0 ||
        draw.material.macroVariation > 1 || draw.material.clearcoat < 0 || draw.material.clearcoat > 1 ||
        draw.material.clearcoatRoughness < 0 || draw.material.clearcoatRoughness > 1 ||
        int(draw.material.projection) < 0 || int(draw.material.projection) > 1)
        throw std::invalid_argument("Invalid material mapping/coating");
    {
        const auto &m = draw.material;
        const auto invalidChannel = [](float v) { return !std::isfinite(v) || v < 0; };
        if (!std::isfinite(m.subsurface) || m.subsurface < 0 || m.subsurface > 1 ||
            !std::isfinite(m.subsurfaceRadius) || m.subsurfaceRadius <= 0 || m.subsurfaceRadius > .25f ||
            invalidChannel(m.subsurfaceColor.r) || invalidChannel(m.subsurfaceColor.g) ||
            invalidChannel(m.subsurfaceColor.b))
            throw std::invalid_argument("Invalid subsurface scattering");
    }
    if (t.scale.x <= 0 || t.scale.y <= 0 || t.scale.z <= 0)
        throw std::invalid_argument("Scale must be positive");
    for (auto id : {draw.material.normalTexture, draw.material.ormTexture, draw.material.emissiveTexture})
        if (id.value && !i.textures.contains(id.value))
            throw std::invalid_argument("Unknown PBR texture");
    if (draw.modelMatrix)
        for (float value : draw.modelMatrix->m)
            if (!std::isfinite(value))
                throw std::invalid_argument("Nonfinite model matrix");
    if(i.observer)i.observer->submitted(draw);
    i.commands.push_back(draw);
    i.rendered = false;
}
void Renderer::primitive(Primitive primitive, const Transform &t, const Material &m) {
    int index = int(primitive);
    if (index < 0 || index > 2)
        throw std::invalid_argument("Unknown primitive");
    Draw draw;
    draw.mesh = impl->primitives[index];
    draw.transform = t;
    draw.material = m;
    submit(draw);
}
void Renderer::terrain(const Terrain &t) {
    impl->terrainSpec = t;
    impl->terrainRequested = t.enabled;
    impl->rendered = false;
}
void Renderer::render() {
    auto &i=*impl;
    if (i.rendered) return;
    if (i.uiBackground) {
        const auto [width,height]=i.context.dimensions();
        const int limit=std::min(i.caps.maxTextureSize,8192);
        const int w=std::clamp(width,1,limit),h=std::clamp(height,1,limit);
        i.buffersDirty|=i.outputWidth!=w || i.outputHeight!=h;
        i.outputWidth=i.stats.outputWidth=w;
        i.outputHeight=i.stats.outputHeight=h;
        i.stats.gpuMilliseconds=0;
        const auto color=*i.uiBackground;
        i.gl.BindFramebuffer(GL_FRAMEBUFFER,i.outputFramebuffer());
        i.gl.Viewport(0,0,w,h);
        i.gl.Disable(0x0C11); // Scissor test
        i.gl.ColorMask(1,1,1,1);
        i.gl.ClearColor(color.r,color.g,color.b,color.a);
        i.gl.Clear(GL_COLOR_BUFFER_BIT);
    } else i.pipeline();
    i.rendered=true;
}
void Renderer::end() {
    if(impl->observer&&impl->observer->recordOnly)return;
    render();
    impl->drawUi();
}
void Renderer::screenshot(const std::string &path) {
    screenshot(std::filesystem::path(path));
}
void Renderer::screenshot(const std::filesystem::path &path) {
    std::ofstream output(path, std::ios::binary);
    if (!output)
        throw std::runtime_error("Cannot write capture");
    screenshot(output);
}
void Renderer::screenshot(std::ostream &output) {
    auto &i = *impl;
    i.gl.Finish();
    const std::size_t width=std::size_t(i.outputWidth), height=std::size_t(i.outputHeight);
    std::vector<unsigned char> pixels(width*height*4u);
    i.gl.ReadPixels(0, 0, i.outputWidth, i.outputHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    std::vector<char> row(width*3u);
    output << "P6\n" << width << ' ' << height << "\n255\n";
    for (std::size_t y=height;y>0;--y) {
        const auto* source=pixels.data()+(y-1)*width*4u;
        for (std::size_t x=0;x<width;++x) {
            row[3*x]=char(source[4*x]);
            row[3*x+1]=char(source[4*x+1]);
            row[3*x+2]=char(source[4*x+2]);
        }
        output.write(row.data(),std::streamsize(row.size()));
    }
    if (!output)
        throw std::runtime_error("Capture write failed");
}
void Renderer::check() {
    unsigned error = impl->gl.GetError();
    if (error)
        throw std::runtime_error("OpenGL error: " + std::to_string(error));
}
void Renderer::Impl::initializeSmaa() {
    const bool smaa=settings().antiAliasing==AntiAliasing::SMAA;
    std::string common = "#version 330 core\n#define SMAA_GLSL_3\n#define SMAA_PRESET_ULTRA\nuniform vec4 "
                         "rtMetrics;\n#define SMAA_RT_METRICS rtMetrics\n";
    auto vertex = [&](const std::string &outputs, const std::string &body) {
        return common + "#define SMAA_INCLUDE_PS 0\n" + smaaReference + "\n" + outputs +
               "\nvoid "
               "main(){texcoord=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(texcoord*2.-1.,0,1)"
               ";" +
               body + "}\n";
    };
    auto fragment = [&](const std::string &inputs, const std::string &body) {
        return common + "#define SMAA_INCLUDE_VS 0\n" + smaaReference + "\n" + inputs + "\nvoid main(){" +
               body + "}\n";
    };
    schedule(smaaEdgeProgram,smaa,vertex("out vec2 texcoord;out vec4 offsets[3];", "SMAAEdgeDetectionVS(texcoord,offsets);"),
                fragment("in vec2 texcoord;in vec4 offsets[3];uniform sampler2D source;out vec4 color;",
                         "color=vec4(SMAAColorEdgeDetectionPS(texcoord,offsets,source),0,1);"));
    schedule(smaaWeightProgram,smaa,vertex("out vec2 texcoord;out vec2 pixcoord;out vec4 offsets[3];",
                                       "SMAABlendingWeightCalculationVS(texcoord,pixcoord,offsets);"),
                                fragment("in vec2 texcoord;in vec2 pixcoord;in vec4 offsets[3];uniform "
                                         "sampler2D edgesTex,areaTex,searchTex;out vec4 color;",
                                         "color=SMAABlendingWeightCalculationPS(texcoord,pixcoord,offsets,"
                                         "edgesTex,areaTex,searchTex,vec4(0));"));
    schedule(smaaBlendProgram,smaa,
        vertex("out vec2 texcoord;out vec4 offsets;", "SMAANeighborhoodBlendingVS(texcoord,offsets);"),
        fragment("in vec2 texcoord;in vec4 offsets;uniform sampler2D source,blendTex;out vec4 color;",
                 "color=SMAANeighborhoodBlendingPS(texcoord,offsets,source,blendTex);"));
    gl.PixelStorei(0x0CF5, 1);
    smaaArea = texture(160, 560, 0x822B, 0x8227, GL_UNSIGNED_BYTE, smaaAreaBytes);
    smaaSearch = texture(64, 16, 0x8229, 0x1903, GL_UNSIGNED_BYTE, searchTexBytes);
    gl.PixelStorei(0x0CF5, 4);
}
} // namespace rf::gfx
extern "C" const char *frontier_engine_version() {
    return rf::gfx::Version;
}

namespace rf::gfx {
void Renderer::captureBuffers(const std::filesystem::path &directory) {
    auto &i = *impl;
    std::filesystem::create_directories(directory);
    i.gl.Finish();
    for (int pass = 0; pass < 5; pass++) {
        i.gl.BindFramebuffer(0x8CA8, pass == 4 ? i.lit.fbo : i.sceneFbo);
        if(!i.compactScene||pass==0||pass==4)i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0 + (pass == 4 ? 0 : pass));
        std::vector<unsigned char> bytes(size_t(i.width) * i.height * 4);
        if(!i.compactScene||pass==0||pass==4)i.gl.ReadPixels(0, 0, i.width, i.height, vl::GL_RGBA, vl::GL_UNSIGNED_BYTE, bytes.data());else for(size_t n=0;n<bytes.size();n+=4){bytes[n]=pass==1?128:0;bytes[n+1]=pass==1?128:0;bytes[n+2]=pass==1?255:0;bytes[n+3]=255;}
        const char *name[] = {"scene", "normal", "material", "motion", "lighting"};
        std::ofstream f(directory / (std::string(name[pass]) + ".ppm"), std::ios::binary);
        f << "P6\n" << i.width << ' ' << i.height << "\n255\n";
        for (int y = i.height - 1; y >= 0; y--)
            for (int x = 0; x < i.width; x++)
                f.write(reinterpret_cast<char *>(bytes.data() + (size_t(y) * i.width + x) * 4), 3);
    }
    std::ofstream(directory/"pipeline.txt") << (i.compactScene?"lightweight forward; deferred normal/material/motion dumps are neutral placeholders\n":"full material pipeline\n");
    if(i.exposure[i.exposureIndex].fbo){
        std::array<float,4> exposure{};i.gl.BindFramebuffer(0x8CA8,i.exposure[i.exposureIndex].fbo);i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0);
        i.gl.ReadPixels(0,0,1,1,vl::GL_RGBA,vl::GL_FLOAT,exposure.data());
        std::ofstream(directory/"lighting-state.txt")<<"meteredExposure="<<exposure[0]<<"\ncompensationEV="<<i.settings().exposureCompensation<<"\nlocalExposure="<<i.settings().localExposure<<"\nshadowedSpots="<<i.stats.localShadowMaps<<"\nshadowUpdates="<<i.stats.localShadowUpdates<<'\n';
    }
    if (i.focusValid && i.focus[i.focusIndex].fbo) {
        std::array<float, 4> distance{};
        i.gl.BindFramebuffer(0x8CA8, i.focus[i.focusIndex].fbo);
        i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0);
        i.gl.ReadPixels(0, 0, 1, 1, vl::GL_RGBA, vl::GL_FLOAT, distance.data());
        std::ofstream(directory / "autofocus.txt") << distance[0] << '\n';
    }
    i.gl.BindFramebuffer(0x8CA8, i.outputFramebuffer());
}
} // namespace rf::gfx

namespace rf::gfx {
void Renderer::validateFrame() {
    auto &i = *impl;
    i.gl.Finish();
    std::vector<float> pixels(size_t(i.width) * i.height * 4);
    for (int pass = 0; pass < 5; pass++) {
        if(i.compactScene&&pass>0&&pass<4)continue;
        i.gl.BindFramebuffer(0x8CA8, pass == 4 ? i.lit.fbo : i.sceneFbo);
        i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0 + (pass == 4 ? 0 : pass));
        i.gl.ReadPixels(0, 0, i.width, i.height, vl::GL_RGBA, vl::GL_FLOAT, pixels.data());
        auto bad = std::find_if(pixels.begin(), pixels.end(), [](float f) { return !std::isfinite(f); });
        if (bad != pixels.end()) {
            size_t index = bad - pixels.begin();
            int x = int(index / 4 % i.width), y = int(index / 4 / i.width);
            std::string message = "Nonfinite frame buffer " + std::to_string(pass) + " at " +
                                  std::to_string(x) + "," + std::to_string(y) + " channel " +
                                  std::to_string(index % 4) + " value " + std::to_string(*bad);
            i.gl.BindFramebuffer(0x8CA8, i.sceneFbo);
            for (int attachment : {1, 2}) {
                if(i.compactScene)break;
                std::array<float, 4> values{};
                i.gl.ReadBuffer(vl::GL_COLOR_ATTACHMENT0 + attachment);
                i.gl.ReadPixels(x, y, 1, 1, vl::GL_RGBA, vl::GL_FLOAT, values.data());
                message += " attachment " + std::to_string(attachment) + ":";
                for (float value : values)
                    message += " " + std::to_string(value);
            }
            i.gl.BindFramebuffer(0x8CA8, i.outputFramebuffer());
            throw std::runtime_error(message);
        }
    }
    i.gl.BindFramebuffer(0x8CA8, i.outputFramebuffer());
}
} // namespace rf::gfx
