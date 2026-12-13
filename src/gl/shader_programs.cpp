#include "../internal.hpp"
#include "../../third_party/smaa/Textures/SearchTex.h"
#include "../smaa_area.hpp"
#include "../smaa_shader.hpp"

#include <stdexcept>
#include <string>

namespace rf::gfx {

using namespace vl;

void Renderer::Impl::schedule(ShaderProgram& pass,bool active,std::string vertex,std::string fragment,
                              const char* control,const char* evaluation) {
    pass.prepare(gl,[this,vertex=std::move(vertex),fragment=std::move(fragment),control,evaluation] {
        return program(vertex,fragment,control,evaluation);
    });
    if (active) startupPrograms.push_back(&pass);
    else if (warmup==ShaderWarmup::All)
        (deferOptionalWarmup?deferredPrograms:startupPrograms).push_back(&pass);
}
void Renderer::Impl::scheduleCompute(ShaderProgram& pass,std::string source) {
    pass.prepare(gl,[this,source=std::move(source)] {
        const auto program=programCache->getCompute(source,[&]{return linkCompute(source);});
        uniforms.erase(program);
        return program;
    });
    if (warmup==ShaderWarmup::All)
        (deferOptionalWarmup?deferredPrograms:startupPrograms).push_back(&pass);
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
    std::string common = "#version 460 core\n#define SMAA_GLSL_3\n#define SMAA_PRESET_ULTRA\nuniform vec4 "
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
