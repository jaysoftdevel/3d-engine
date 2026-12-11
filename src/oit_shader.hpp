#pragma once
namespace rf::gfx::shader {
// Resolves weighted blended accumulation: colour is the coverage-weighted mean and alpha is 1 - revealage.
inline const char *oitComposite = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;uniform sampler2D accum,reveal;
void main(){
 float r=texture(reveal,texcoord).r;
 if(r>=.99999)discard;
 vec4 a=texture(accum,texcoord);
 color=vec4(a.rgb/max(a.a,1.e-5),1.-r);
})GLSL";
} // namespace rf::gfx::shader
