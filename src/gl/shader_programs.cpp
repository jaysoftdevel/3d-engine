#include "../internal.hpp"
#include "version.hpp"
#ifdef JSD_GL_SPIRV
#include "spirv.hpp"
#endif
#include "../../third_party/smaa/Textures/SearchTex.h"
#include "../smaa_area.hpp"
#include "../smaa_stages.hpp"

#include <stdexcept>
#include <string>

namespace rf::gfx {

using namespace vl;

void Renderer::Impl::schedule(ShaderProgram& pass,bool active,std::string vertex,std::string fragment,
                              const char* control,const char* evaluation) {
    pass.prepare(gl,[this,vertex=std::move(vertex),fragment=std::move(fragment),control,evaluation] {
        return program(vertex,fragment,control,evaluation);
    });
    if (warmup==ShaderWarmup::Driving && deferOptionalWarmup) {
        // Only prime variants that a drive with these settings can use. The
        // menu can still force a lazy link before the deferred pass runs.
        const auto& config=settings();
        const bool scene=!minimalFrame();
        const bool drivingPass=&pass==&speedEffectsProgram || &pass==&previewProgram ||
            &pass==&lineProgram || &pass==(scene?&scatterProgram:&scatterMinimalProgram) ||
            (&pass==&scatterShadowProgram && config.shadows!=Quality::Off) ||
            (scene && ((&pass==&visibilityProgram && config.visibilityBuffer) ||
                (&pass==&rtShadowProgram && config.worldRayShadows) ||
                ((&pass==&giInjectProgram || &pass==&giResolveProgram) && config.worldIllumination)));
        const bool defer=drivingPass || (active && (&pass==&virtualSceneProgram ||
            &pass==&focusProgram || &pass==&dofProgram || &pass==&motionProgram ||
            &pass==&tessProgram || &pass==&tessShadowProgram || &pass==&oitSceneProgram ||
            &pass==&oitCompositeProgram));
        if (defer) {
            deferredPrograms.push_back(&pass);
            return;
        }
    }
    if (active) startupPrograms.push_back(&pass);
    else if (warmup==ShaderWarmup::All)
        (deferOptionalWarmup?deferredPrograms:startupPrograms).push_back(&pass);
}
void Renderer::Impl::scheduleCompute(ShaderProgram& pass,std::string source) {
    const bool native46=gl_version::supports(caps.major,caps.minor,desktopOpenGLMinor);
    if (!native46) gl_version::use450(source);
    pass.prepare(gl,[this,source=std::move(source)] {
#ifdef JSD_GL_SPIRV
        if (gl_version::supports(caps.major,caps.minor,desktopOpenGLMinor)) {
            if (const auto p=detail::spirv::load(*this,{},source)) return p;
        }
#endif
        const auto program=programCache->getCompute(source,[&]{return linkCompute(source);});
        uniforms.erase(program);
        return program;
    });
    if (warmup==ShaderWarmup::All)
        (deferOptionalWarmup?deferredPrograms:startupPrograms).push_back(&pass);
    else if (warmup==ShaderWarmup::Driving && deferOptionalWarmup &&
             ((&pass==&gpuCullProgram && settings().gpuDrivenRendering) ||
              (&pass==&meshletCullProgram && settings().meshletCulling)))
        deferredPrograms.push_back(&pass);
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
    if (programCache->retrievable()) gl.ProgramParameteri(p,0x8257,1);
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
    return p;
}
unsigned Renderer::Impl::program(const std::string &vs, const std::string &fs, const char *tcs,
                                 const char *tes) {
    // Adapt before cache lookup so the source key describes what was linked.
    // The embedded SPIR-V catalogue is built for the 4.6 path only.
    if (!gl_version::supports(caps.major,caps.minor,desktopOpenGLMinor)) {
        std::string vertex=vs,fragment=fs,control=tcs?tcs:"",evaluation=tes?tes:"";
        gl_version::use450(vertex);
        gl_version::use450(fragment);
        gl_version::use450(control);
        gl_version::use450(evaluation);
        const char* tc=tcs?control.c_str():nullptr;
        const char* te=tes?evaluation.c_str():nullptr;
        const auto id=programCache->get(vertex,fragment,tc,te,[&]{return linkProgram(vertex,fragment,tc,te);});
        uniforms.erase(id);
        return id;
    }
#ifdef JSD_GL_SPIRV
    if (const auto p=detail::spirv::load(*this,vs,fs,tcs,tes)) return p;
#endif
    const auto program=programCache->get(vs,fs,tcs,tes,[&]{return linkProgram(vs,fs,tcs,tes);});
    uniforms.erase(program);return program;
}
const ShaderCacheStatistics& Renderer::shaderCacheStatistics() const {return impl->programCache->statistics();}

void Renderer::warmupDeferredShaders(const std::function<void(const ShaderBuildProgress&)>& progress) {
    auto& deferred=impl->deferredPrograms;
    // A previous warmup may have yielded to the loading screen, or a program
    // may already have linked during an opening draw.
    std::erase_if(deferred,[](const auto* pass) { return pass->linked()!=0; });
    if (deferred.empty()) return;
    const auto initial=shaderCacheStatistics();
    const auto planned=static_cast<unsigned>(deferred.size());
    if (progress) progress({"Preparing driving shaders",0,0,0,initial.enabled,planned});
    unsigned completed=0;
    for (const auto* pass:deferred) {
        static_cast<void>(static_cast<unsigned>(*pass));
        ++completed;
        if (progress) {
            const auto& stats=shaderCacheStatistics();
            progress({"Preparing driving shaders",completed,stats.loaded-initial.loaded,
                stats.compiled-initial.compiled,stats.enabled,planned});
        }
    }
    deferred.clear();
    impl->programCache->maintain();
}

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

void Renderer::Impl::initializeSmaa() {
    const bool smaa=settings().antiAliasing==AntiAliasing::SMAA;
    ShaderProgram* stages[]{&smaaEdgeProgram,&smaaWeightProgram,&smaaBlendProgram};
    unsigned stage=0;
    shader::smaaStages([&](std::string vertex,std::string fragment) {
        schedule(*stages[stage++],smaa,std::move(vertex),std::move(fragment));
    });
    gl.PixelStorei(0x0CF5, 1);
    smaaArea = texture(160, 560, 0x822B, 0x8227, GL_UNSIGNED_BYTE, smaaAreaBytes);
    smaaSearch = texture(64, 16, 0x8229, 0x1903, GL_UNSIGNED_BYTE, searchTexBytes);
    gl.PixelStorei(0x0CF5, 4);
}

} // namespace rf::gfx
