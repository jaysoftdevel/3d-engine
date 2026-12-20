#pragma once

// The OpenGL driver still owns specialization, linking and program binaries.
// Build-time SPIR-V avoids parsing the GLSL again on a cold driver cache.
#include "shader_policy.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace rf::gfx::detail::spirv {
struct Parameter { const char* name; int location, count; };
struct Program {
    std::uint64_t key;
    const char* identity;
    std::span<const std::uint32_t> vertex, stage, control, evaluation;
    std::span<const Parameter> parameters;
};
#include "gl_spirv.inc"

struct Unsupported {};
template<class RendererImpl>
unsigned load(RendererImpl& r, std::string_view vs, std::string_view fs,
              const char* tc=nullptr, const char* te=nullptr) {
    const char* overrideMode=std::getenv("JSD_GL_SPIRV");
    if (overrideMode && std::string_view(overrideMode)=="0") return 0;
    if (!maySpecialize(r.caps.version,r.programCache->retrievable())) return 0;
    const auto key=sourceKey(vs,fs,tc?tc:"",te?te:"");
    const auto* variant=std::find_if(std::begin(programs),std::end(programs),
        [key](const auto& entry){return entry.key==key;});
    if (variant==std::end(programs)) return 0; // Custom material or extension path.
    auto& gl=r.gl;
    using Binary=void(*)(int,const unsigned*,unsigned,const void*,int);
    using Specialize=void(*)(unsigned,const char*,unsigned,const unsigned*,const unsigned*);
    using Interface=void(*)(unsigned,unsigned,unsigned,int*);
    using Resource=void(*)(unsigned,unsigned,unsigned,int,const unsigned*,int,int*,int*);
    const auto binary=reinterpret_cast<Binary>(r.context.resolve("glShaderBinary"));
    const auto specialize=reinterpret_cast<Specialize>(r.context.resolve("glSpecializeShader"));
    const auto getInterface=reinterpret_cast<Interface>(r.context.resolve("glGetProgramInterfaceiv"));
    const auto resource=reinterpret_cast<Resource>(r.context.resolve("glGetProgramResourceiv"));
    if (!binary || !specialize || !getInterface || !resource) return 0;
    constexpr int spirvFormat=0x9551;
    int n=0;
    gl.GetIntegerv(0x8df9,&n);
    if (n<1 || n>256) return 0;
    std::vector<int> formats(n);
    gl.GetIntegerv(0x8df8,formats.data());
    if (std::find(formats.begin(),formats.end(),spirvFormat)==formats.end()) return 0;

    const auto build=[&]() {
        const auto program=gl.CreateProgram();
        if (r.programCache->retrievable()) gl.ProgramParameteri(program,0x8257,1);
        const auto attach=[&](unsigned type,std::span<const std::uint32_t> words) {
            const unsigned shader=gl.CreateShader(type);
            binary(1,&shader,spirvFormat,words.data(),int(words.size_bytes()));
            specialize(shader,"main",0,nullptr,nullptr);
            int ok=0;
            gl.GetShaderiv(shader,vl::GL_COMPILE_STATUS,&ok);
            if (ok) gl.AttachShader(program,shader);
            gl.DeleteShader(shader);
            return ok!=0;
        };
        bool compute=variant->vertex.empty();
        int linked=0;
        if ((compute || attach(vl::GL_VERTEX_SHADER,variant->vertex)) &&
                (variant->control.empty() || attach(0x8e88,variant->control)) &&
                (variant->evaluation.empty() || attach(0x8e87,variant->evaluation)) &&
                attach(compute?0x91B9:vl::GL_FRAGMENT_SHADER,variant->stage)) {
            gl.LinkProgram(program);
            gl.GetProgramiv(program,vl::GL_LINK_STATUS,&linked);
        }
        if (!linked) {
            gl.DeleteProgram(program);
            // Do not store a source-linked fallback under a SPIR-V cache key.
            throw Unsupported{};
        }
        return program;
    };
    unsigned program=0;
    try {
        program=r.programCache->get(variant->identity,{},nullptr,nullptr,build);
    } catch (const Unsupported&) {
        for (int i=0;i<16 && gl.GetError()!=vl::GL_NO_ERROR;++i) {}
        return 0;
    }
    // SPIR-V does not require the driver to retain OpName. Only use
    // locations that survived linking, including after a binary cache hit.
    const unsigned properties[]{0x930e,0x92fb}; // GL_LOCATION, GL_ARRAY_SIZE
    int active=0;
    getInterface(program,0x92e1,0x92f5,&active); // GL_UNIFORM, GL_ACTIVE_RESOURCES
    const auto params=variant->parameters;
    const auto slots=params.empty()?0:params.back().location+params.back().count;
    std::vector<int> lengths(slots);
    for (int i=0;i<active;++i) {
        int p[]{-1,0};
        resource(program,0x92e1,i,2,properties,2,nullptr,p);
        if (p[0]>=0 && p[0]<slots) lengths[p[0]]=p[1];
    }
    auto& table=r.uniforms[program];
    table.clear();
    table.reserve(slots);
    for (const auto& p:params) {
        const int length=lengths[p.location];
        table[p.name].location=length>0?p.location:-1;
        if (p.count>1) for (int j=0;j<p.count;++j)
            table[std::string(p.name)+"["+std::to_string(j)+"]"].location=j<length?p.location+j:-1;
    }
    return program;
}
} // namespace rf::gfx::detail::spirv
