#include "internal.hpp"

#include <limits>
#include <stdexcept>

namespace rf::gfx {
using namespace vl;
namespace {
constexpr unsigned drawFramebuffer=0x8CA9, drawFramebufferBinding=0x8CA6, depthAttachment=0x8D00;
constexpr unsigned renderbuffer=0x8D41, depth24=0x81A6, depthBit=0x0100, depthTest=0x0B71;
constexpr unsigned cullFace=0x0B44, less=0x0201;

constexpr auto vertex=R"GLSL(#version 460 core
layout(location=0)in vec3 position;
layout(location=1)in vec3 normal;
layout(location=2)in vec4 color;
layout(location=3)in vec2 texcoord;
uniform mat4 viewProjection,model;
uniform int backdrop;
out vec3 P,N;
out vec4 tint;
out vec2 uv;
void main(){
 if(backdrop!=0){
  uv=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
  gl_Position=vec4(uv*2.-1.,.99,1.);
  tint=vec4(1.);
  P=N=vec3(0.);
 }else{
  vec4 world=model*vec4(position,1.);
  P=world.xyz;
  N=transpose(inverse(mat3(model)))*normal;
  tint=color;
  uv=texcoord;
  gl_Position=viewProjection*world;
  gl_Position.y=-gl_Position.y;
 }
}
)GLSL";
constexpr auto fragment=R"GLSL(#version 460 core
in vec3 P,N;
in vec4 tint;
in vec2 uv;
uniform vec3 right,up,toEye,emissive;
uniform vec4 albedo;
uniform float gloss,metallic,scale,normalScale,alphaCutoff;
uniform int backdrop,alphaMode,textured,hasNormal;
uniform sampler2D albedoMap,normalMap;
out vec4 color;
void main(){
 if(backdrop!=0){
  vec2 p=uv-vec2(.5,.45);
  float falloff=max(0.,1.-dot(p*vec2(1.3,1.7),p*vec2(1.3,1.7)));
  color=vec4(vec3(.038,.062,.095)+vec3(.041,.073,.105)*falloff,1.);
  return;
 }
 vec4 base=albedo*tint;
 if(textured!=0)base*=texture(albedoMap,uv*scale);
 if(alphaMode==1&&base.a<alphaCutoff)discard;
 vec3 n=normalize(N);
 if(hasNormal!=0){
  vec3 dx=dFdx(P),dy=dFdy(P);
  vec2 ux=dFdx(uv),uy=dFdy(uv);
  float det=ux.x*uy.y-ux.y*uy.x;
  if(abs(det)>1e-9){
   vec3 t=(dx*uy.y-dy*ux.y)/det;
   t=normalize(t-n*dot(t,n));
   vec3 b=normalize(cross(n,t))*sign(dot(cross(n,t),(dy*ux.x-dx*uy.x)/det));
   vec3 relief=texture(normalMap,uv*scale).rgb*2.-1.;
   n=normalize(n+(t*relief.x+b*relief.y)*normalScale*.64);
  }
 }
 vec3 key=normalize(toEye*.72+up*.91-right*.59);
 vec3 rim=normalize(-toEye*.54+up*.58+right*.81);
 float facing=abs(dot(n,toEye));
 float diffuse=.40+.61*max(0.,dot(n,key))+.36*max(0.,dot(n,rim));
 float highlight=pow(max(0.,dot(n,normalize(key+toEye))),mix(7.,92.,gloss));
 vec3 ray=reflect(-toEye,n);
 float softbox=pow(max(0.,dot(ray,normalize(up*.65+right*.37+toEye*.28))),2.8);
 float fresnel=pow(1.-facing,3.);
 vec3 spec=mix(vec3(.065),max(base.rgb,vec3(.15)),metallic);
 vec3 lit=base.rgb*diffuse+spec*(.48*highlight+.45*softbox+.20*fresnel)+emissive*.52;
 if(alphaMode==2)lit+=vec3(.18,.28,.37)*(.57*softbox+.72*fresnel);
 float alpha=alphaMode>=2?clamp(base.a+.39*fresnel,0.,1.):1.;
 color=vec4(pow(max(lit/(1.+.24*lit),vec3(0.)),vec3(1./2.2)),alpha);
}
)GLSL";

}

void Renderer::Impl::initializePreviews() {
    schedule(previewProgram,false,vertex,fragment);
}

TextureId Renderer::createMeshPreviews(int tileWidth,int tileHeight,V3 viewFrom,std::span<const MeshPreview> previews) {
    auto& i=*impl;
    constexpr int columns=2;
    if (tileWidth<16 || tileHeight<16 || tileWidth>512 || tileHeight>512 || previews.empty() || previews.size()>4 ||
        !std::isfinite(dot(viewFrom,viewFrom)) || length(viewFrom)<.001f)
        throw std::invalid_argument("Invalid mesh preview atlas");
    const int width=tileWidth*columns,height=tileHeight*((int(previews.size())+columns-1)/columns);
    if (width>i.caps.maxTextureSize || height>i.caps.maxTextureSize)
        throw std::invalid_argument("Mesh preview atlas exceeds texture limit");

    const V3 eye=normalized(viewFrom);
    const auto view=lookAt(eye,{});
    const auto model=[&](const Draw& draw) { return draw.modelMatrix?*draw.modelMatrix:i.model(draw.transform); };
    const V3 right{view.m[0],view.m[4],view.m[8]},up{view.m[1],view.m[5],view.m[9]};
    constexpr float limit=std::numeric_limits<float>::infinity();
    V3 lo{limit,limit,limit},hi{-limit,-limit,-limit};
    for (const auto& preview:previews) for (const auto& draw:preview.parts) {
        const auto& mesh=i.meshes.at(draw.mesh.value);
        const auto transform=view*model(draw);
        for (float z:{-1.f,1.f}) for (float y:{-1.f,1.f}) for (float x:{-1.f,1.f}) {
            const auto v=transformPoint(transform,mesh.center+V3{x*mesh.halfExtent.x,y*mesh.halfExtent.y,z*mesh.halfExtent.z});
            lo={std::min(lo.x,v.x),std::min(lo.y,v.y),std::min(lo.z,v.z)};
            hi={std::max(hi.x,v.x),std::max(hi.y,v.y),std::max(hi.z,v.z)};
        }
    }
    if (!std::isfinite(dot(hi-lo,hi-lo))) return {};
    const float aspect=float(tileWidth)/float(tileHeight);
    const auto center=(lo+hi)*.5f;
    const float h=std::max({.015f,(hi.y-lo.y)*.59f,(hi.x-lo.x)*.59f/aspect});
    const auto projection=orthographic(center.x-h*aspect,center.x+h*aspect,center.y-h,center.y+h,-hi.z-.1f,-lo.z+.1f)*view;
    const unsigned program=i.previewProgram;
    auto& gl=i.gl;
    int previous=0,viewport[4]{};
    gl.GetIntegerv(drawFramebufferBinding,&previous);
    gl.GetIntegerv(0x0BA2,viewport);
    if (!i.previewFramebuffer) {
        gl.GenFramebuffers(1,&i.previewFramebuffer);
        gl.GenRenderbuffers(1,&i.previewDepth);
    }
    gl.BindFramebuffer(drawFramebuffer,i.previewFramebuffer);
    if (i.previewWidth!=width || i.previewHeight!=height) {
        gl.BindRenderbuffer(renderbuffer,i.previewDepth);
        gl.RenderbufferStorage(renderbuffer,depth24,width,height);
        gl.FramebufferRenderbuffer(drawFramebuffer,depthAttachment,renderbuffer,i.previewDepth);
        i.previewWidth=width;
        i.previewHeight=height;
    }
    gl.ActiveTexture(GL_TEXTURE0);
    const unsigned object=i.texture(width,height,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE);
    gl.FramebufferTexture2D(drawFramebuffer,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,object,0);
    gl.BindTexture(GL_TEXTURE_2D,0);
    if (gl.CheckFramebufferStatus(drawFramebuffer)!=GL_FRAMEBUFFER_COMPLETE) {
        gl.BindFramebuffer(drawFramebuffer,unsigned(previous));
        gl.DeleteTextures(1,&object);
        throw std::runtime_error("Cannot allocate mesh preview atlas");
    }
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
    gl.Disable(GL_SCISSOR_TEST);
    gl.Disable(cullFace);
    gl.Disable(GL_BLEND);
    gl.ColorMask(1,1,1,1);
    gl.DepthMask(1);
    gl.DepthFunc(less);
    gl.ClearColor(.038f,.062f,.095f,1.f);
    gl.Clear(GL_COLOR_BUFFER_BIT|depthBit);

    gl.UseProgram(program);
    const auto uniform=[&](std::string_view name) { return i.uniform(program,name); };
    const auto vec=[&](std::string_view name,V3 v) { gl.Uniform3f(uniform(name),v.x,v.y,v.z); };
    const auto matrix=[&](std::string_view name,const Mat4& m) { gl.UniformMatrix4fv(uniform(name),1,0,m.m.data()); };
    const auto setMap=[&](const char* map,const char* enabled,TextureId id,int unit) {
        const auto found=i.textures.find(id.value);
        const unsigned handle=found!=i.textures.end()?found->second.object:0u;
        i.bind(program,map,handle,unit,GL_TEXTURE_2D);
        gl.BindSampler(unsigned(unit),0);
        gl.Uniform1i(uniform(enabled),handle!=0);
    };
    matrix("viewProjection",projection);
    vec("right",right); vec("up",up); vec("toEye",eye);
    for (std::size_t n=0;n<previews.size();++n) {
        gl.Viewport(int(n%columns)*tileWidth,int(n/columns)*tileHeight,tileWidth,tileHeight);
        gl.Uniform1i(uniform("backdrop"),1);
        gl.Disable(depthTest);
        gl.BindVertexArray(i.fullscreenVao);
        gl.DrawArrays(GL_TRIANGLES,0,3);
        gl.Uniform1i(uniform("backdrop"),0);
        gl.Enable(depthTest);
        const auto renderParts=[&](bool transparent) {
            if (transparent) gl.Enable(GL_BLEND);
            gl.DepthMask(!transparent);
            gl.ColorMask(1,1,1,!transparent);
            for (const auto& draw:previews[n].parts) {
                const auto& m=draw.material;
                if ((m.alphaMode>=AlphaMode::Blend)!=transparent) continue;
                if (transparent)
                    gl.BlendFunc(GL_SRC_ALPHA,m.alphaMode==AlphaMode::Additive?GL_ONE:GL_ONE_MINUS_SRC_ALPHA);
                const auto& mesh=i.meshes.at(draw.mesh.value);
                matrix("model",model(draw));
                gl.Uniform4f(uniform("albedo"),m.albedo.r,m.albedo.g,m.albedo.b,m.albedo.a);
                gl.Uniform1f(uniform("gloss"),1.f-m.roughness);
                gl.Uniform1f(uniform("metallic"),m.metallic);
                gl.Uniform1f(uniform("scale"),m.textureScale);
                gl.Uniform1f(uniform("normalScale"),m.normalScale);
                gl.Uniform1f(uniform("alphaCutoff"),m.alphaCutoff);
                gl.Uniform1i(uniform("alphaMode"),int(m.alphaMode));
                vec("emissive",{m.emissive.r,m.emissive.g,m.emissive.b});
                setMap("albedoMap","textured",m.albedoTexture,0);
                setMap("normalMap","hasNormal",m.normalTexture,1);
                gl.BindVertexArray(mesh.vao);
                if (mesh.ibo) gl.DrawElementsInstanced(GL_TRIANGLES,mesh.count,0x1405,nullptr,1);
                else gl.DrawArrays(GL_TRIANGLES,0,mesh.count);
            }
            gl.Disable(GL_BLEND);
            gl.DepthMask(1);
        };
        renderParts(false);
        renderParts(true);
    }
    gl.Disable(depthTest);
    gl.ColorMask(1,1,1,1);
    gl.FramebufferTexture2D(drawFramebuffer,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
    gl.BindFramebuffer(drawFramebuffer,unsigned(previous));
    gl.Viewport(viewport[0],viewport[1],viewport[2],viewport[3]);
    const auto id=i.nextTexture++;
    GpuTexture image;
    image.object=object;
    image.width=image.uploadedWidth=width;
    image.height=image.uploadedHeight=height;
    image.srgb=false;
    image.screenImage=true;
    i.textures.emplace(id,std::move(image));
    return {id};
}
} // namespace rf::gfx
