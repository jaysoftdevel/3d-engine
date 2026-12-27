#include "cinematic_shaders.hpp"
#include "internal.hpp"
#include "shaders.hpp"
#include <cmath>
#include <cstddef>
#include <stdexcept>
namespace rf::gfx {
using namespace vl;
void Renderer::Impl::initializeCinematic() {
    schedule(skyProgram,true,cinematic::skyVertex, cinematic::sky);
    schedule(particleProgram,true,cinematic::particleVertex, cinematic::particleFragment);
    schedule(imageProgram,true,cinematic::imageVertex, cinematic::imageFragment);
    gl.GenVertexArrays(1,&imageVao);
    gl.GenBuffers(1,&imageVbo);
    gl.BindVertexArray(imageVao);
    gl.BindBuffer(GL_ARRAY_BUFFER,imageVbo);
    constexpr std::array offsets{offsetof(ImageInstance,rectangle),offsetof(ImageInstance,uv),offsetof(ImageInstance,tint)};
    for (unsigned n=0;n<offsets.size();++n) {
        gl.EnableVertexAttribArray(n);
        gl.VertexAttribPointer(n,4,GL_FLOAT,0,sizeof(ImageInstance),reinterpret_cast<const void*>(offsets[n]));
        gl.VertexAttribDivisor(n,1);
    }
    gl.GenVertexArrays(1, &particleVao);
    gl.GenBuffers(1, &particleVbo);
    gl.BindVertexArray(particleVao);
    gl.BindBuffer(GL_ARRAY_BUFFER, particleVbo);
    for (unsigned n = 0; n < 4; n++) {
        gl.EnableVertexAttribArray(n);
        gl.VertexAttribDivisor(n, 1);
    }
    bindParticleAttributes(0);
    constexpr int size = 32;
    std::vector<unsigned char> volume(size * size * size * 4);
    for (int z = 0; z < size; z++)
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                for (int c = 0; c < 4; c++)
                    volume[((z * size + y) * size + x) * 4 + c] =
                        hash(x * 1723 + y * 731 + z * 9431 + c * 17237) & 255;
    gl.GenTextures(1, &noiseVolume);
    gl.BindTexture(0x806F, noiseVolume);
    gl.TexImage3D(0x806F, 0, GL_RGBA8, size, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, volume.data());
    gl.TexParameteri(0x806F, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.TexParameteri(0x806F, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (auto p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, unsigned(0x8072)})
        gl.TexParameteri(0x806F, p, 0x2901);
}

void Renderer::Impl::releaseCinematic() {
    gl.DeleteBuffers(1,&imageVbo);
    gl.DeleteVertexArrays(1,&imageVao);
    gl.DeleteBuffers(1, &particleVbo);
    gl.DeleteVertexArrays(1, &particleVao);
    gl.DeleteTextures(1, &noiseVolume);
}
void Renderer::particles(std::span<const ParticleSprite> particles) {
    if (inspection_.stage<InspectionStage::Effects) return;
    auto &i = *impl;
    if (i.particleCommands.size() + particles.size() > 131072)
        throw std::invalid_argument("particle sprite budget exceeded");
    for (auto &p : particles) {
        for (float f :
             {p.position.x, p.position.y, p.position.z, p.velocity.x, p.velocity.y, p.velocity.z, p.color.r,
              p.color.g, p.color.b, p.color.a, p.size, p.rotation, p.stretch, p.softness, p.age})
            if (!std::isfinite(f))
                throw std::invalid_argument("nonfinite particle sprite");
        if (p.size <= 0 || p.softness < 0 || p.stretch < 0 || int(p.style) < 0 || p.style>ParticleStyle::LightCone)
            throw std::invalid_argument("invalid particle sprite");
        if (p.flight) {
            const auto& f=*p.flight;
            for (float value:{f.wind.x,f.wind.y,f.wind.z,f.surfaceNormal.x,f.surfaceNormal.y,f.surfaceNormal.z,
                             f.time,f.gravity,f.drag,f.surfaceHeight})
                if (!std::isfinite(value))
                    throw std::invalid_argument("nonfinite particle flight");
            if (f.time<0.f || f.drag<0.f)
                throw std::invalid_argument("invalid particle flight");
        }
    }
    i.particleCommands.reserve(i.particleCommands.size()+particles.size());
    for (const auto& p:particles) i.particleCommands.push_back(sampleSprite(p));
    i.rendered = false;
}
void Renderer::Impl::bindParticleAttributes(std::size_t first) {
    for (unsigned n=0;n<4;++n)
        gl.VertexAttribPointer(n,4,GL_FLOAT,0,sizeof(ParticleInstance),
            reinterpret_cast<const void*>(first*sizeof(ParticleInstance)+n*4*sizeof(float)));
    particleAttributeStart=first;
}
void Renderer::Impl::prepareParticles() {
    auto& order=particleOrder;
    order.clear();
    if (particleCommands.empty())
        return;
    const float farLimit=camera.farPlane>0?camera.farPlane:settings().viewDistance;
    // The projected sprite bounds below include its glow, cone or spark
    // tail. Cull against the actual jittered projection used by the pass.
    const CullingFrustum frustum(vp,camera.position,camera.direction,farLimit);
    const V3 forward=normalized(camera.direction);
    const float inverseProjectionHeight=2.f/(projection.m[5]*float(height));
    order.reserve(particleCommands.size());
    for (std::size_t n=0;n<particleCommands.size();++n) {
        const auto& particle=particleCommands[n];
        const float depth=dot(particle.position-camera.position,forward);
        float size=particle.size,extension=1.f;
        if (particle.style==ParticleStyle::Light) {
            const float pixel=std::max(0.f,depth)*inverseProjectionHeight;
            size=std::max(size,2.45f*pixel)+1.5f*pixel;
        }
        else if (particle.style==ParticleStyle::LightCone)
            size+=length(particle.velocity);
        else if (particle.style==ParticleStyle::Spark) {
            // Conservative support for the offset tail and the pixel filter.
            const float tangent=length(particle.position-camera.position)/std::max(.001f,depth);
            const float travel=size*std::min(32.f,length(particle.velocity)*tangent*particle.stretch);
            size=std::max(size,1.55f*depth*inverseProjectionHeight)+1.74f*travel;
        }
        else extension+=length(particle.velocity)*particle.stretch;
        const float extent=1.415f*size*extension+.004f;
        if (particle.color.a>=.001f && frustum.intersects({particle.position,{extent,extent,extent}}))
            order.emplace_back(depth,n);
    }
    stats.culledSprites=unsigned(particleCommands.size()-order.size());
    if (order.empty()) return;
    // Sort by the projected center used by the GPU so flight across a pane changes its layer.
    std::sort(order.begin(),order.end(),[](const auto& a,const auto& b) {
        return a.first==b.first?a.second<b.second:a.first>b.first;
    });
    auto& gpu=particleInstances;
    gpu.clear();
    gpu.reserve(order.size());
    for (std::size_t n=0;n<order.size();++n) {
        const auto index=order[n].second;
        auto p = particleCommands[index];
        if (!filterVapour(p,camera,projection.m[5])) {
            ++stats.culledSprites;
            continue;
        }
        // Transparent glass interleaves draws by this same depth order.
        if (gpu.size()!=n) order[gpu.size()]=order[n];
        if (p.style==ParticleStyle::Spark) projectSpark(p,camera,inverseProjectionHeight);
        gpu.push_back({p.position.x, p.position.y, p.position.z, p.size, p.velocity.x, p.velocity.y,
                       p.velocity.z, p.stretch, p.color.r, p.color.g, p.color.b, p.color.a, p.rotation,
                       p.softness, p.age, float(p.style)});
        if (p.ballistic) ++stats.ballisticParticleSprites;
        if (p.style==ParticleStyle::Light) {
            ++stats.lightSprites;
            stats.farthestLightSpriteMetres=std::max(stats.farthestLightSpriteMetres,distance(camera.position,p.position));
        }
    }
    order.resize(gpu.size());
    if (order.empty()) return;
    gl.UseProgram(particleProgram);
    matrix(particleProgram, "vp", vp);
    matrix(particleProgram, "view", view);
    projectionTerms(particleProgram, false);
    vector(particleProgram, "right", {view.m[0], view.m[4], view.m[8]});
    vector(particleProgram, "up", {view.m[1], view.m[5], view.m[9]});
    vector(particleProgram, "eye", camera.position);
    vector(particleProgram, "sun", normalized(environment.sunDirection));
    vector(particleProgram, "sunColor",
           {environment.sunColor.r, environment.sunColor.g, environment.sunColor.b});
    vector(particleProgram, "skyColor",
           {environment.skyColor.r, environment.skyColor.g, environment.skyColor.b});
    bindLayerFog(particleProgram);
    scalar(particleProgram, "sunIntensity", environment.sunIntensity);
    gl.Uniform2f(uniform(particleProgram, "viewport"), static_cast<float>(width), static_cast<float>(height));
    scalar(particleProgram,"projectionHeight",projection.m[5]*float(height)*.5f);
    gl.BindBuffer(GL_ARRAY_BUFFER, particleVbo);
    gl.BufferData(GL_ARRAY_BUFFER,gpu.size()*sizeof(ParticleInstance),gpu.data(),GL_STREAM_DRAW);
    stats.particleSprites=static_cast<unsigned>(gpu.size());
}
void Renderer::Impl::drawParticles(std::size_t first,std::size_t count) {
    // The soft intersection test reads the finished scene depth. This target only attaches color.
    gl.BindFramebuffer(GL_FRAMEBUFFER,particleColorFbo);
    unsigned outputs[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT0+1};
    gl.DrawBuffers(compactScene?1:2,outputs);
    gl.ColorMaski(1,0,0,0,1);
    gl.Disable(0x0B71);
    gl.DepthMask(0);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    gl.UseProgram(particleProgram);
    sampler(particleProgram,"depthMap",sceneDepth,0);
    bind(particleProgram,"noiseVolume",noiseVolume,1,0x806F);
    bind(particleProgram,"smokeLights",lightDataTexture,2,0x8C2A);
    bind(particleProgram,"smokeLightRanges",lightGridTexture,3,0x8C2A);
    bind(particleProgram,"smokeLightIndices",lightIndexTexture,4,0x8C2A);
    gl.Uniform4f(uniform(particleProgram,"smokeGrid"),
        float(lightGridWidth),float(lightGridHeight),float(lightGridShift),float(lightGridSlices));
    gl.Uniform2f(uniform(particleProgram,"smokeGridDepth"),lightGridNear,lightGridDepthScale);
    gl.BindVertexArray(particleVao);
    if (caps.instanceStreaming) {
        gl.DrawArraysInstancedBaseInstance(GL_TRIANGLES,0,6,static_cast<GLsizei>(count),static_cast<GLuint>(first));
    } else {
        if (first!=particleAttributeStart) {
            gl.BindBuffer(GL_ARRAY_BUFFER,particleVbo);
            bindParticleAttributes(first);
        }
        gl.DrawArraysInstanced(GL_TRIANGLES,0,6,static_cast<GLsizei>(count));
    }
    ++stats.particleDrawCalls;
    ++stats.drawCalls;
    stats.triangles+=static_cast<unsigned>(count)*2;
    gl.ColorMaski(1, 1, 1, 1, 1);
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
}
void Renderer::image(TextureId texture, float x, float y, float w, float h, Color tint) {
    imageRegion(texture,x,y,w,h,{},tint);
}
void Renderer::imageRegion(TextureId texture,float x,float y,float w,float h,ImageRegion region,Color tint) {
    auto found=impl->textures.find(texture.value);
    if (found==impl->textures.end() || !std::isfinite(x+y+w+h) || w<=0.f || h<=0.f ||
        !(region.u0>=0.f && region.v0>=0.f && region.u1<=1.f && region.v1<=1.f &&
          region.u0<region.u1 && region.v0<region.v1))
        throw std::invalid_argument("invalid UI image");
    auto &image=found->second;
    if (!image.screenImage) { image.screenImage=true; impl->upload(image); }
    impl->uiImages.push_back({texture,{{x,y,w,h},region,tint},impl->ui.size()});
}
} // namespace rf::gfx
