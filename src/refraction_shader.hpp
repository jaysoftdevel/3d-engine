#pragma once
namespace rf::gfx::lighting {
// Copies the lit opaque scene and its view depth into one mipmapped target the glass shader samples.
inline const char *refractionCopy = R"GLSL(#version 460 core
in vec2 texcoord;out vec4 color;
uniform sampler2D source,motion;
void main(){
 ivec2 pixel=ivec2(gl_FragCoord.xy);
 color=vec4(texelFetch(source,pixel,0).rgb,texelFetch(motion,pixel,0).w);
}
)GLSL";

// A thin dielectric slab: the ray bends toward the normal on entry, crosses the glass and leaves parallel to the
// incoming ray, so the background appears displaced sideways by the lateral offset. The displacement is projected at
// the depth of the surface behind the pane. The snapshot's alpha holds that view depth. A sample that lands on
// something nearer than the pane would reveal geometry the glass cannot refract, so it falls back to the straight ray.
inline const char *refractedBackground = R"GLSL(
uniform sampler2D refractionMap;uniform int refraction;uniform float glassThickness;uniform vec2 projectionScale;
vec3 refractedBackground(vec3 normal,vec3 toEye,float rough){
 // A back face of a closed pane arrives with its normal turned away; the ray still enters from the viewer's side.
 if(dot(normal,toEye)<0.)normal=-normal;
 vec2 size=vec2(textureSize(refractionMap,0));
 vec2 uv=gl_FragCoord.xy/size;
 float behind=texelFetch(refractionMap,ivec2(gl_FragCoord.xy),0).a;
 // Sky pixels carry no depth; treat them as far away.
 if(behind<=0.)behind=viewDistance;
 vec3 incident=-toEye;
 vec3 inside=refract(incident,normal,1./glassIOR);
 vec3 path=inside*(glassThickness/max(dot(inside,-normal),.2));
 vec3 lateral=path-incident*dot(path,incident);
 vec3 shift=(view*vec4(lateral,0.)).xyz;
 vec2 moved=uv+shift.xy*projectionScale/max(behind,.1)*.5;
 float edge=smoothstep(0.,.04,min(min(moved.x,moved.y),min(1.-moved.x,1.-moved.y)));
 moved=mix(uv,clamp(moved,vec2(0),vec2(1)),edge);
 float seen=textureLod(refractionMap,moved,0.).a;
 if(seen>0.&&seen<linearDepths.y-.02)moved=uv;
 // Rougher panes sample coarser levels of the snapshot, which frosts the view.
 float level=clamp((rough-.1)*7.,0.,7.);
 return textureLod(refractionMap,moved,level).rgb;
}
)GLSL";
}
