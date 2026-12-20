#pragma once
#include <string>
#include "smaa_shader.hpp"
namespace rf::gfx::shader {
template<class Emit>
void smaaStages(Emit&& emit) {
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
    emit(vertex("out vec2 texcoord;out vec4 offsets[3];", "SMAAEdgeDetectionVS(texcoord,offsets);"),
                fragment("in vec2 texcoord;in vec4 offsets[3];uniform sampler2D source;out vec4 color;",
                         "color=vec4(SMAAColorEdgeDetectionPS(texcoord,offsets,source),0,1);"));
    emit(vertex("out vec2 texcoord;out vec2 pixcoord;out vec4 offsets[3];",
                                       "SMAABlendingWeightCalculationVS(texcoord,pixcoord,offsets);"),
                                fragment("in vec2 texcoord;in vec2 pixcoord;in vec4 offsets[3];uniform "
                                         "sampler2D edgesTex,areaTex,searchTex;out vec4 color;",
                                         "color=SMAABlendingWeightCalculationPS(texcoord,pixcoord,offsets,"
                                         "edgesTex,areaTex,searchTex,vec4(0));"));
    emit(
        vertex("out vec2 texcoord;out vec4 offsets;", "SMAANeighborhoodBlendingVS(texcoord,offsets);"),
        fragment("in vec2 texcoord;in vec4 offsets;uniform sampler2D source,blendTex;out vec4 color;",
                 "color=SMAANeighborhoodBlendingPS(texcoord,offsets,source,blendTex);"));
}
} // namespace rf::gfx::shader
