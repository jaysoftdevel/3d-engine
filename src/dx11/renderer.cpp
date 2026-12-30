#include "frontier/punctual.hpp"
#include "scene.hpp"
#include "../surface_damage.hpp"
#include "../particle_sample.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace rf::gfx {

namespace {
bool finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
void quad(std::vector<Vertex>& vertices,V3 a,V3 b,V3 c,V3 d,V3 normal,Color from,Color to,float u=0.f) {
    const Vertex p{a,normal,from,u,0},q{b,normal,from,u+1,0},r{c,normal,to,u+1,1},s{d,normal,to,u,1};
    vertices.insert(vertices.end(),{p,q,r,p,r,s});
}
void ribbon(std::vector<Vertex>& vertices,V3 a,V3 b,V3 side,V3 normal,Color from,Color to) {
    quad(vertices,a-side,a+side,b+side,b-side,normal,from,to);
}
float random01(std::uint32_t key) {
    key^=key>>16u;
    key*=2146121005u;
    key^=key>>15u;
    key*=2221713035u;
    return float((key^(key>>16u))>>8u)*(1.f/16777216.f);
}
}

Renderer::Impl::Impl(Platform& p,GraphicsSettings settings,const RendererStartup& options)
    : platform(p),gpu(p.direct3DDevice()) {
    const auto driver=platform.graphicsDriver();
    const auto level=gpu.adapterInfo().d3d11FeatureLevel;
    caps.renderer=driver.renderer;
    caps.version=driver.version;
    caps.major=int(level>>12u);
    caps.minor=int((level>>8u)&15u);
    caps.nativeDirect3D11=true;
    caps.shaderModel=0x50;
    caps.maxTextureSize=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    caps.maxAnisotropy=16;
    caps.anisotropicFiltering=true;
    caps.temporalAA=false;
    caps.imageBasedLighting=false;
    report=resolveSettings(settings,caps);
    constexpr unsigned programs=9u;
    if (options.progress) options.progress({"Preparing Direct3D 11 shaders",0,0,0,false,programs});
    const auto start=std::chrono::steady_clock::now();
    overlay=std::make_unique<dx11::Overlay>(gpu);
    scene=std::make_unique<dx11::Scene>(gpu);
    shader.compiled=programs;
    shader.compileMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    if (options.progress) options.progress({"Direct3D 11 shaders ready",programs,0,programs,false,programs});
}
Renderer::Impl::~Impl() {
    // Drop context bindings before another renderer uses this Platform.
    gpu.context().ClearState();
}
Renderer::Renderer(Platform& platform,GraphicsSettings settings,RendererStartup startup)
    : impl(std::make_unique<Impl>(platform,settings,startup)) {
    impl->primitives={createMesh(makeBox()),createMesh(makeRock()),createMesh(makeCylinder())};
    constexpr std::array<unsigned char,4> neutral{255,255,255,255},normal{128,128,255,255};
    impl->white=createTexture(1,1,neutral,false);
    impl->flatNormal=createTexture(1,1,normal,false);
}
Renderer::Renderer(Context,GraphicsSettings,RendererStartup) {
    throw std::invalid_argument("Direct3D 11 requires a native Platform window or offscreen target");
}
Renderer::~Renderer()=default;
Jobs& Renderer::preparationJobs() { return impl->jobs; }
const Capabilities& Renderer::capabilities() const { return impl->caps; }
const SettingsReport& Renderer::settings() const { return impl->report; }
const ShaderCacheStatistics& Renderer::shaderCacheStatistics() const { return impl->shader; }
void Renderer::warmupDeferredShaders(const std::function<void(const ShaderBuildProgress&)>&) {}
SettingsReport Renderer::setSettings(GraphicsSettings settings) {
    impl->report=resolveSettings(settings,impl->caps);
    return impl->report;
}
const Statistics& Renderer::statistics() const {
    if (impl->report.effective.gpuProfiling) {
        impl->scene->statistics(impl->stats);
        impl->gpu.memoryStatistics(impl->stats);
    }
    return impl->stats;
}
void Renderer::observe(SceneObserver* observer) {
    impl->observer=observer;
    if (!observer) return;
    observer->meshCreated(impl->primitives[0],makeBox());
    observer->meshCreated(impl->primitives[1],makeRock());
    observer->meshCreated(impl->primitives[2],makeCylinder());
}
void Renderer::beginScene(const Camera& camera,const Environment& environment) {
    const auto range=camera.farPlane>0?camera.farPlane:impl->report.effective.viewDistance;
    if (!finite(camera.position) || !finite(camera.direction) || length(camera.direction)<.001f ||
        !(camera.nearPlane>0.f && camera.nearPlane<range) || !std::isfinite(range) ||
        !(camera.fovDegrees>=10.f && camera.fovDegrees<=150.f))
        throw std::invalid_argument("Invalid Direct3D 11 camera");
    if (!environment.daylightGrade.valid())
        throw std::invalid_argument("Scene grade outside [0,1]");
    if (camera.optics) camera.optics->validate();
    auto& i=*impl;
    i.camera=camera;
    i.camera.direction=normalized(camera.direction);
    if (camera.optics) i.camera.fovDegrees=camera.optics->verticalFovDegrees();
    i.environment=environment;
    i.draws.clear();
    i.lights.clear();
    i.ground.reset();
    i.sprites.clear();
    i.extraGeometry.clear();
    i.tireMarks.clear();
    i.damage.clear();
    i.ui.clear();
    i.images.clear();
    i.presentedVertices=i.presentedImages=0;
    i.stats={};
    i.uiOnly=false;
    i.rendered=false;
}
void Renderer::beginUi(Color background) {
    if (!std::isfinite(background.r+background.g+background.b+background.a))
        throw std::invalid_argument("Nonfinite UI background");
    begin({{}, {0,0,1},60.f,.08f,std::nullopt});
    impl->background=background;
    impl->uiOnly=true;
}
void Renderer::submitScene(const Draw& draw) {
    auto& i=*impl;
    if (!i.meshes.contains(draw.mesh.value) || draw.surfaceDamage.marks.value>i.damage.size())
        throw std::invalid_argument("Invalid Direct3D 11 draw");
    if (i.observer) i.observer->submitted(draw);
    if (!i.observer || !i.observer->recordOnly) i.draws.push_back(draw);
    i.rendered=false;
}
void Renderer::primitive(Primitive type,const Transform& transform,const Material& material) {
    submit({impl->primitives.at(unsigned(type)),transform,material});
}
void Renderer::light(const Light& light) {
    if (inspection_.stage<InspectionStage::Lighting) return;
    validatePunctual(light);
    if (!finite(light.position) || !finite(light.direction) || (!(light.radius>0.f) && !punctual(light)) ||
        !finite(light.sourceSpan) || !finite(light.sourceCrossSpan) ||
        (light.radius>0.f && (length(light.sourceSpan)>light.radius || length(light.sourceCrossSpan)>light.radius)) ||
        !(light.intensity>=0.f) || !std::isfinite(light.radius+light.intensity))
        throw std::invalid_argument("Invalid Direct3D 11 light");
    if (impl->observer) impl->observer->lightSubmitted(light);
    if (impl->lights.size()<4096) impl->lights.push_back(light);
    impl->rendered=false;
}
void Renderer::reflectionProbe(const ReflectionProbe&) {}
void Renderer::setReflectionGeometry(std::span<const ReflectionBox>) {}
void Renderer::terrainScene(const Terrain& ground) {
    impl->ground=ground.enabled?std::optional(ground):std::nullopt;
    impl->rendered=false;
}
void Renderer::fogVolume(const FogVolume& fog) {
    if (inspection_.stage<InspectionStage::Effects) return;
    if (!(fog.density>0 && finite(fog.position) && finite(fog.halfExtent))) return;
    const auto size=std::max({fog.halfExtent.x,fog.halfExtent.y,fog.halfExtent.z});
    if (size<=0) return;
    const ParticleSprite mist{fog.position,fog.velocity,{fog.albedo.r+fog.emission.r,
        fog.albedo.g+fog.emission.g,fog.albedo.b+fog.emission.b,std::min(.28f,fog.density*size*.18f)},
        size,0.f,0.f,.8f,0.f,ParticleStyle::Steam,{}};
    particles(std::span(&mist,1));
}
void Renderer::scatterScene(const ProceduralScatter& scatter) {
    if (!scatter.height || scatter.count>32768u || !scatter.id || !impl->meshes.contains(scatter.mesh.value))
        throw std::invalid_argument("Invalid Direct3D 11 scatter");
    for (unsigned n=0;n<scatter.count;++n) {
        const auto key=n*5u+scatter.seed;
        auto p=scatter.center+V3{(random01(key)-.5f)*2.f*scatter.halfExtent.x,0.f,
            (random01(key+1u)-.5f)*2.f*scatter.halfExtent.z};
        p.y=scatter.height(p.x,p.z);
        if (!finite(p)) continue;
        if (std::ranges::any_of(scatter.exclusions,[&](const AABB& a) {
            return p.x>=a.lo.x && p.x<=a.hi.x && p.y>=a.lo.y && p.y<=a.hi.y && p.z>=a.lo.z && p.z<=a.hi.z;
        })) continue;
        const float dx=scatter.height(p.x+.5f,p.z)-scatter.height(p.x-.5f,p.z);
        const float dz=scatter.height(p.x,p.z+.5f)-scatter.height(p.x,p.z-.5f);
        if (std::hypot(dx,dz)>scatter.maxSlope) continue;
        const float scale=mix(scatter.minScale,scatter.maxScale,random01(key+2u));
        p.y+=scale*scatter.heightOffset;
        submit({scatter.mesh,{p,{scale,scale,scale},random01(key+3u)*2.f*pi},scatter.material,
            0x4000000000000000ull+scatter.id*100000u+n});
        ++impl->stats.proceduralInstances;
    }
}
void Renderer::particles(std::span<const ParticleSprite> sprites) {
    if (inspection_.stage<InspectionStage::Effects) return;
    if (sprites.size()>100000u || impl->sprites.size()+sprites.size()>100000u)
        throw std::invalid_argument("Particle budget exceeded");
    impl->sprites.insert(impl->sprites.end(),sprites.begin(),sprites.end());
    impl->rendered=false;
}
void Renderer::lines(std::span<const LineSegment> lines,const Mat4& basis) {
    if (inspection_.stage<InspectionStage::Effects) return;
    auto& i=*impl;
    if (lines.size()>131072) throw std::invalid_argument("Line budget exceeded");
    const auto height=std::max(1,i.platform.height);
    const float pixel=std::tan(i.camera.fovDegrees*pi/360.f)/float(height);
    for (const auto& line:lines) {
        const auto a=transformPoint(basis,line.a),b=transformPoint(basis,line.b);
        const auto eye=i.camera.position-(a+b)*.5f;
        const auto side=normalized(cross(b-a,eye))*std::max(.08f,length(eye))*pixel*line.width;
        if (length(side)<.00001f) continue;
        ribbon(i.extraGeometry,a,b,side,normalized(eye),line.color,line.color);
        ++i.stats.lineSegments;
    }
    i.rendered=false;
}
void Renderer::hair(const HairStrands& hair,const Mat4& model,std::uint64_t) {
    if (inspection_.stage<InspectionStage::Effects) return;
    if (hair.starts.empty() || hair.starts.front()!=0u || hair.points.size()>1048576u)
        throw std::invalid_argument("Invalid hair strands");
    auto& i=*impl;
    for (std::size_t strand=0;strand<hair.starts.size();++strand) {
        const std::size_t first=hair.starts[strand],end=strand+1u<hair.starts.size()?hair.starts[strand+1u]:hair.points.size();
        if (end>hair.points.size() || end<=first || end-first<2u) throw std::invalid_argument("Invalid hair strand bounds");
        for (auto k=first;k+1u<end && i.extraGeometry.size()<196608u;++k) {
            const auto a=transformPoint(model,hair.points[k]),b=transformPoint(model,hair.points[k+1u]);
            const auto normal=normalized(i.camera.position-(a+b)*.5f);
            const auto side=normalized(cross(b-a,normal))*mix(hair.rootWidth,hair.tipWidth,float(k-first)/float(end-first));
            ribbon(i.extraGeometry,a,b,side,normal,hair.rootColor,hair.tipColor);
            ++i.stats.hairSegments;
        }
    }
    ++i.stats.hairGrooms;
    i.rendered=false;
}
SurfaceDamageId Renderer::surfaceDamage(std::span<const SurfaceMark> marks) {
    if (inspection_.stage<InspectionStage::Vertex) return {};
    if (marks.empty()) return {};
    detail::surfaceMarkBounds(marks);
    impl->damage.emplace_back(marks.begin(),marks.end());
    return {unsigned(impl->damage.size())};
}
void Renderer::tireDecals(std::span<const TireDecal> marks) {
    if (inspection_.stage<InspectionStage::Effects) return;
    if (marks.size()>2048u) throw std::invalid_argument("Tire decal budget exceeded");
    impl->tireMarks.assign(marks.begin(),marks.end());
    impl->rendered=false;
}

void Renderer::render() {
    auto& i=*impl;
    if (i.rendered || (i.observer && i.observer->recordOnly)) return;
    const auto start=std::chrono::steady_clock::now();
    i.platform.dimensions();
    i.gpu.beginOutput(std::clamp(i.platform.width,1,i.caps.maxTextureSize),
        std::clamp(i.platform.height,1,i.caps.maxTextureSize));
    const auto [width,height]=i.gpu.outputSize();
    auto* out=i.gpu.outputView();
    if (i.uiOnly) {
        const float clear[]{i.background.r,i.background.g,i.background.b,i.background.a};
        i.gpu.context().ClearRenderTargetView(out,clear);
    } else {
        const auto originalSize=i.draws.size();
        if (i.ground) {
            constexpr float tile=64.f;
            const auto& ground=*i.ground;
            const int column=int(std::floor(i.camera.position.x/tile)),row=int(std::floor(i.camera.position.z/tile));
            if (!i.terrainMesh.value || column!=i.terrainX || row!=i.terrainZ ||
                i.terrainRevision!=ground.revision || i.terrainSeed!=ground.seed) {
                constexpr unsigned divisions=48u,edge=divisions+1u;
                std::vector<Vertex> vertices;
                std::vector<unsigned> indices;
                vertices.reserve(edge*edge);
                indices.reserve(divisions*divisions*6u);
                const auto elevation=[&](float x,float z) { return ground.height?ground.height(x,z):terrainHeight(x,z,ground.seed); };
                const float cx=tile*(float(column)+.5f),cz=tile*(float(row)+.5f);
                for (unsigned z=0;z<edge;++z) for (unsigned x=0;x<edge;++x) {
                    const auto a=cx+tile*(6.f*float(x)/float(divisions)-3.f);
                    const auto b=cz+tile*(6.f*float(z)/float(divisions)-3.f);
                    vertices.push_back({{a,elevation(a,b),b},normalized(V3{elevation(a-.5f,b)-elevation(a+.5f,b),
                        1.f,elevation(a,b-.5f)-elevation(a,b+.5f)}),ground.color?ground.color(a,b):Color{},a*.125f,b*.125f});
                    if (x==divisions || z==divisions) continue;
                    const auto at=z*edge+x;
                    indices.insert(indices.end(),{at,at+edge,at+1u,at+1u,at+edge,at+edge+1u});
                }
                const auto mesh=createIndexedMesh(vertices,indices);
                destroyMesh(i.terrainMesh);
                i.terrainMesh=mesh;
                i.terrainX=column;
                i.terrainZ=row;
                i.terrainRevision=ground.revision;
                i.terrainSeed=ground.seed;
            }
            i.draws.push_back({i.terrainMesh,{},ground.material});
            i.stats.visibleTerrainTiles=i.stats.residentTerrainTiles=1u;
        }
        const auto dynamic=[&](MeshId& mesh,const std::vector<Vertex>& vertices,const Material& material,float range=0.f) {
            if (vertices.empty()) return;
            if (mesh.value) updateMesh(mesh,vertices);
            else mesh=createMesh(vertices);
            Draw draw{mesh,{},material};
            draw.viewDistanceOverride=range;
            i.draws.push_back(draw);
        };
        Material overlayMaterial;
        overlayMaterial.doubleSided=true;
        overlayMaterial.castShadow=overlayMaterial.receiveShadow=false;
        dynamic(i.extras,i.extraGeometry,overlayMaterial);
        auto& rubber=i.tireVertices;
        rubber.clear();
        rubber.reserve(i.tireMarks.size()*6u);
        for (const auto& mark:i.tireMarks) {
            const auto f=mark.from+V3{0,.008f,0},t=mark.to+V3{0,.008f,0};
            const auto side=normalized(cross(t-f,{0,1,0}));
            quad(rubber,f-side*mark.fromWidth,f+side*mark.fromWidth,t+side*mark.toWidth,t-side*mark.toWidth,
                {0,1,0},{.019f,.017f,.015f,mark.fromOpacity},{.019f,.017f,.015f,mark.toOpacity});
        }
        overlayMaterial.alphaMode=AlphaMode::Blend;
        overlayMaterial.depthBias=1.f;
        dynamic(i.decalsMesh,rubber,overlayMaterial);
        overlayMaterial.depthBias=0.f;
        if (!i.sprites.empty()) {
            auto& mist=i.mistVertices;
            auto& glow=i.glowVertices;
            mist.clear();
            glow.clear();
            const auto look=i.camera.direction;
            const auto right=normalized(cross(look,std::abs(look.y)>.999f?V3{0,0,1}:V3{0,1,0}));
            const auto up=cross(right,look);
            const float cameraFar=i.camera.farPlane>0.f?i.camera.farPlane:i.report.effective.viewDistance;
            const auto visibility=cameraVisibilityMatrix(i.camera.position,look,i.camera.fovDegrees,
                float(width)/float(height),i.camera.nearPlane,cameraFar,
                rasterGuardScale(unsigned(width),unsigned(height)));
            const CullingFrustum frustum(visibility,i.camera.position,look,cameraFar);
            // Keep the compatibility renderer bounded even in spray from a full grid.
            std::array<const Light*,12> mistLights{};
            bool ranked=false;
            const auto rankMistLights=[&] {
                ranked=true;
                std::array<float,12> ranks{};
                ranks.fill(72.f*72.f);
                for (const auto& light:i.lights) {
                    const auto offset=light.position-i.camera.position;
                    const auto d=light.type==LightType::Directional?0.f:dot(offset,offset);
                    if (!(d<ranks.back())) continue;
                    const auto where=std::lower_bound(ranks.begin(),ranks.end(),d);
                    const auto slot=where-ranks.begin();
                    std::move_backward(where,ranks.end()-1,ranks.end());
                    std::move_backward(mistLights.begin()+slot,mistLights.end()-1,mistLights.end());
                    ranks[slot]=d;
                    mistLights[slot]=&light;
                }
            };
            const float halfView=std::tan(i.camera.fovDegrees*pi/360.f);
            const float pixelAngle=2.f*halfView/float(height);
            const float focal=1.f/halfView;
            for (const auto& source:i.sprites) {
                auto sprite=sampleSprite(source);
                if (!filterVapour(sprite,i.camera,focal)) {
                    ++i.stats.culledSprites;
                    continue;
                }
                const bool spark=sprite.style==ParticleStyle::Spark;
                if (spark) projectSpark(sprite,i.camera,pixelAngle);
                if (sprite.color.a<.001f) continue;
                const auto center=sprite.position;
                const float size=spark?sprite.size:std::max(.01f,sprite.size);
                const bool rain=sprite.style==ParticleStyle::Rain;
                const V3 projected=(spark || rain || sprite.style==ParticleStyle::PrelitRain || sprite.style>=ParticleStyle::InkFlame)?sprite.velocity-look*dot(sprite.velocity,look):V3{};
                const float lengthOnScreen=length(projected);
                const float extension=1.f+std::min(32.f,lengthOnScreen*sprite.stretch);
                const float extent=sprite.style==ParticleStyle::LightCone?size+length(sprite.velocity):
                    size*(1.f+extension);
                if (!frustum.intersects({center,{extent,extent,extent}})) {
                    ++i.stats.culledSprites;
                    continue;
                }
                // The compatibility path approximates shafts with radial sprites.
                // Taper overlapping soft cross sections along the real beam,
                // using the camera depth test independently for each section.
                if (sprite.style==ParticleStyle::LightCone) {
                    const float reach=length(sprite.velocity);
                    for (int slice=0;slice<12;++slice) {
                        const float t=(float(slice)+.5f)/12.f;
                        const float h=t*t;
                        const float radius=std::max(.025f,mix(sprite.softness,size,h));
                        const auto point=center+sprite.velocity*h;
                        const auto x=right*radius,y=up*radius;
                        auto tone=sprite.color;
                        tone.a*=std::min(1.f,reach*t/(6.f*radius))*(1.f-h*h)/(1.f+h*reach*.82f);
                        quad(glow,point-x-y,point+x-y,point+x+y,point-x+y,look*-1.f,tone,tone);
                    }
                    ++i.stats.particleSprites;
                    continue;
                }
                if (sprite.style==ParticleStyle::LensFlare) {
                    // Short diffraction rays use the same additive pass as the halo.
                    const auto lobe=[&](V3 x,V3 y,float weight) {
                        auto tone=sprite.color; tone.a*=weight;
                        quad(glow,center-x-y,center+x-y,center+x+y,center-x+y,look*-1.f,tone,tone);
                    };
                    lobe(right*(size*.56f),up*(size*.56f),.30f);
                    lobe(right*size,up*(size*.024f),.81f);
                    for(float sign:{-1.f,1.f})
                        lobe((right*.5f+up*(sign*.866f))*(size*.51f),
                            (up*.5f-right*(sign*.866f))*(size*.02f),.19f);
                    ++i.stats.particleSprites;
                    continue;
                }
                const bool light=sprite.style==ParticleStyle::Light || sprite.style==ParticleStyle::Spark;
                if (light) {
                    ++i.stats.lightSprites;
                    i.stats.farthestLightSpriteMetres=std::max(i.stats.farthestLightSpriteMetres,distance(center,i.camera.position));
                }
                auto tint=sprite.color;
                if (sprite.ballistic) ++i.stats.ballisticParticleSprites;
                if (sprite.style==ParticleStyle::WaterMist || sprite.style==ParticleStyle::Smoke ||
                    sprite.style==ParticleStyle::WaterDrop) {
                    const auto& sky=i.environment.skyColor;
                    const float sun=.11f+.16f*std::clamp(i.environment.sunIntensity,0.f,3.f);
                    V3 incident{sky.r*.69f+sun,sky.g*.69f+sun,sky.b*.69f+sun};
                    if (!ranked) rankMistLights();
                    for (auto* lamp:mistLights) {
                        if (!lamp) break;
                        if (punctual(*lamp)) {
                            incident+=V3{lamp->color.r,lamp->color.g,lamp->color.b}*
                                std::min(1.33f,.068f*lamp->intensity*punctualWeight(*lamp,center));
                            continue;
                        }
                        const auto delta=center-lamp->position;
                        const float squared=dot(delta,delta);
                        if (squared>lamp->radius*lamp->radius || squared<.0001f) continue;
                        float falloff=1.f-squared/(lamp->radius*lamp->radius);
                        if (vehicleLowBeam(*lamp)) {
                            // Use the surface shader's baseline radial fade.
                            // The incident term below squares it once.
                            const float angular=lowBeamWeight(delta/std::sqrt(squared),
                                normalized(lamp->direction),std::cos(lamp->outerCone));
                            const float q=squared/(lamp->radius*lamp->radius);
                            falloff=(1.f-q*q)*std::sqrt(angular*lowBeamRangeWeight(squared,lamp->radius));
                        } else if (lamp->type==LightType::Spot) {
                            const float cosine=dot(lamp->direction,delta)/std::sqrt(squared);
                            const float rim=std::cos(lamp->outerCone);
                            falloff*=std::clamp((cosine-rim)/std::max(.01f,std::cos(lamp->innerCone)-rim),0.f,1.f);
                        }
                        incident+=V3{lamp->color.r,lamp->color.g,lamp->color.b}*
                            std::min(1.33f,.068f*lamp->intensity*falloff*falloff/(squared+1.f));
                    }
                    tint.r*=std::min(2.35f,incident.x);
                    tint.g*=std::min(2.35f,incident.y);
                    tint.b*=std::min(2.35f,incident.z);
                }
                const auto vertical=lengthOnScreen>.01f?projected/lengthOnScreen:up;
                const auto horizontal=lengthOnScreen>.01f?cross(look,vertical):right;
                if (rain) {
                    const auto& sky=i.environment.skyColor;
                    const float fill=.22f+.33f*std::clamp(i.environment.sunIntensity,0.f,1.f);
                    tint.r*=fill+sky.r*.59f;
                    tint.g*=fill+sky.g*.59f;
                    tint.b*=fill+sky.b*.59f;
                }
                const float radius=spark?size:size*.5f;
                const auto x=horizontal*radius,y=vertical*(radius*extension);
                // Pack the spark profile into U=[2,3] of the existing glow batch.
                quad(light?glow:mist,center-x-y,center+x-y,center+x+y,center-x+y,look*-1.f,tint,tint,spark?2.f:0.f);
                ++i.stats.particleSprites;
            }
            dynamic(i.particlesMesh,mist,overlayMaterial,cameraFar);
            overlayMaterial.alphaMode=AlphaMode::Additive;
            dynamic(i.glowsMesh,glow,overlayMaterial,cameraFar);
            i.stats.particleDrawCalls=unsigned(!mist.empty())+unsigned(!glow.empty());
        }
        i.stats.frameId=++i.frameId;
        if (i.report.effective.gpuProfiling) {
            i.scene->statistics(i.stats);
            i.scene->beginTiming(i.stats.frameId);
        }
        i.stream(false);
        i.scene->stamp(1);
        i.drawScene(i.draws,i.camera,i.environment,out,width,height);
        i.scene->endTiming();
        i.draws.resize(originalSize);
    }
    i.stats.outputWidth=unsigned(width);
    i.stats.outputHeight=unsigned(height);
    i.stats.cpuMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    i.rendered=true;
}

using dx11::UiVertex;
#include "../ui_shapes.inc"

void Renderer::image(TextureId id,float x,float y,float width,float height,Color tint) {
    imageRegion(id,x,y,width,height,{},tint);
}
void Renderer::imageRegion(TextureId id,float x,float y,float width,float height,ImageRegion region,Color tint) {
    if (!impl->textures.contains(id.value) || !std::isfinite(x+y+width+height) || width<=0 || height<=0 ||
        !(region.u0>=0.f && region.v0>=0.f && region.u0<region.u1 && region.v0<region.v1 && region.u1<=1.f && region.v1<=1.f))
        throw std::invalid_argument("Invalid Direct3D 11 UI image");
    impl->images.push_back({id,impl->ui.size(),x,y,width,height,region,tint});
}
void Renderer::Impl::drawUi() {
    if (presentedVertices==ui.size() && presentedImages==images.size()) return;
    struct Batch { ID3D11ShaderResourceView* texture; unsigned first,count; };
    std::vector<Batch> batches;
    overlayVertices.clear();
    auto vertex=std::size_t(presentedVertices);
    const auto shapes=[&](std::size_t end) {
        if (end<=vertex) return;
        batches.push_back({nullptr,unsigned(overlayVertices.size()),unsigned(end-vertex)});
        while (vertex<end) {
            const auto& at=ui[vertex++];
            overlayVertices.push_back({at.x,at.y,-1.f,-1.f,at.color});
        }
    };
    for (std::size_t slot=presentedImages;slot<images.size();++slot) {
        const auto& image=images[slot];
        shapes(image.first);
        const auto map=textures.find(image.texture.value);
        if (map==textures.end()) continue;
        const auto& region=image.region;
        auto* view=map->second.uiView?map->second.uiView.Get():map->second.view.Get();
        if (!batches.empty() && batches.back().texture==view) batches.back().count+=6u;
        else batches.push_back({view,unsigned(overlayVertices.size()),6u});
        const dx11::OverlayVertex a{image.x,image.y,region.u0,region.v0,image.tint},
            b{image.x+image.w,image.y,region.u1,region.v0,image.tint},
            c{image.x+image.w,image.y+image.h,region.u1,region.v1,image.tint},
            d{image.x,image.y+image.h,region.u0,region.v1,image.tint};
        overlayVertices.insert(overlayVertices.end(),{a,b,c,a,c,d});
    }
    shapes(ui.size());
    overlay->begin(1280.f,720.f,false);
    auto* data=overlay->uploadVertices(overlayVertices);
    for (const auto& batch:batches) overlay->vertices(data,batch.first,batch.count,batch.texture);
    stats.drawCalls+=unsigned(batches.size());
    presentedVertices=unsigned(ui.size());
    presentedImages=unsigned(images.size());
}
void Renderer::end() {
    if (impl->observer && impl->observer->recordOnly) return;
    render();
    impl->drawUi();
}
void Renderer::waitForGpu() { impl->gpu.wait(); }
void Renderer::check() { impl->gpu.check(); }
void Renderer::resetHistory() {}
void Renderer::resetHistory(bool) {}
bool Renderer::presentInterpolated(float) { return false; }
bool Renderer::presentLatest() { return false; }
std::optional<VisibilityHit> Renderer::pick(int,int) { return {}; }
bool Renderer::reloadMaterialShaders(const std::string&,const std::string&,std::string& error) {
    error="Direct3D 11 shaders use the bundled Shader Model 5 source";
    return false;
}
FramePixels Renderer::captureRgba() {
    if (!impl->rendered) throw std::logic_error("Render a frame before capturing it");
    return impl->gpu.capture();
}
void Renderer::screenshot(const std::string& path) { screenshot(std::filesystem::path(path)); }
void Renderer::screenshot(const std::filesystem::path& path) {
    std::ofstream out(path,std::ios::binary);
    if (!out) throw std::runtime_error("Cannot write capture");
    screenshot(out);
}
void Renderer::screenshot(std::ostream& out) {
    const auto frame=captureRgba();
    const auto width=std::size_t(frame.width);
    std::vector<char> row(width*3u);
    out<<"P6\n"<<frame.width<<' '<<frame.height<<"\n255\n";
    for (int y=0;y<frame.height;++y) {
        const auto* source=frame.rgba.data()+std::size_t(y)*width*4u;
        for (std::size_t x=0;x<width;++x) std::memcpy(row.data()+3u*x,source+4u*x,3u);
        out.write(row.data(),std::streamsize(row.size()));
    }
    if (!out) throw std::runtime_error("Capture write failed");
}
void Renderer::validateFrame() {
    const auto frame=captureRgba();
    if (frame.width<=0 || frame.height<=0 || frame.rgba.size()!=std::size_t(frame.width)*std::size_t(frame.height)*4u)
        throw std::runtime_error("Invalid Direct3D 11 frame readback");
    impl->gpu.check();
}
void Renderer::captureBuffers(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    screenshot(directory/"scene.ppm");
}
}
