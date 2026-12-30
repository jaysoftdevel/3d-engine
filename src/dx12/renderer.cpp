#include "frontier/punctual.hpp"
#include "scene_state.hpp"
#include "resource_state.hpp"
#include <chrono>
#include <cstdio>
#include <cmath>
#include <stdexcept>

namespace rf::gfx {
namespace {
bool finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
float scatterRandom(std::uint32_t key) {
    key^=key>>16;
    key*=2146121005u;
    key^=key>>15;
    key*=2221713035u;
    return float((key^(key>>16))>>8)*(1.f/16777216.f);
}
Color mixColor(Color a,Color b,float t) {
    return {mix(a.r,b.r,t),mix(a.g,b.g,t),mix(a.b,b.b,t),mix(a.a,b.a,t)};
}
void ribbon(std::vector<Vertex>& vertices,V3 a,V3 b,V3 sideA,V3 sideB,V3 normal,Color from,Color to) {
    const Vertex p{a-sideA,normal,from,0,0},q{a+sideA,normal,from,1,0};
    const Vertex r{b+sideB,normal,to,1,1},s{b-sideB,normal,to,0,1};
    vertices.insert(vertices.end(),{p,q,r,p,r,s});
}
}

Renderer::Impl::Impl(Platform& p,GraphicsSettings s,RendererStartup options):platform(p),gpu(p.direct3DDevice()) {
    const auto driver=platform.graphicsDriver();
    const auto adapter=gpu.adapterInfo();
    caps.renderer=driver.renderer;
    caps.version=driver.version;
    caps.major=static_cast<int>(adapter.d3d12FeatureLevel>>12);
    caps.minor=static_cast<int>((adapter.d3d12FeatureLevel>>8)&0xfu);
    caps.maxTextureSize=D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    caps.maxAnisotropy=float(D3D12_MAX_MAXANISOTROPY);
    caps.anisotropicFiltering=true;
    caps.temporalAA=true;
    caps.bindlessTextures=true;
    caps.instanceStreaming=true;
    caps.nativeDirect3D12=true;
    caps.dedicatedVideoMemoryBytes=adapter.software?0u:adapter.dedicatedBytes;
    caps.enhancedBarriers=adapter.d3d12EnhancedBarriers;
    caps.variableRateShading=gpu.supportsVrs();
    caps.shaderModel=adapter.d3d12ShaderModel;
    caps.nvidiaAdapter=!adapter.software && adapter.vendorId==0x10deu;
    caps.rayTracingTier=adapter.d3d12RayTracingTier;
    caps.hardwareRayTracing=adapter.d3d12HardwareRayTracing;
    caps.meshShaders=adapter.d3d12MeshShaders;
    caps.waveOps=adapter.d3d12WaveOps;
    caps.nativeFloat16=adapter.d3d12NativeFloat16;
    caps.shaderExecutionReordering=adapter.d3d12ShaderExecutionReordering;
    caps.unifiedMemory=adapter.d3d12UnifiedMemory;
    caps.localVideoMemoryBudgetBytes=adapter.localVideoMemoryBudgetBytes;
    caps.maximumFrameLatency=adapter.d3d12MaximumFrameLatency;
    caps.lowLatencyPresentation=caps.maximumFrameLatency!=0;
    caps.hdr10Output=gpu.hdr10();
    caps.variableRefreshPresentation=gpu.variableRefresh();
    report=resolveSettings(s,caps);
    sceneState=std::make_shared<dx12::SceneState>(gpu,report.effective,options,shader);
    caps.indirectDraw=sceneState->submission.initialize(gpu,sceneState->root.Get(),jobs);
    caps.fsr2Available=sceneState->fsr2.available();
    wchar_t preference[2]{};
    sceneState->preferFsr=caps.fsr2Available &&
        GetEnvironmentVariableW(L"JSD_FSR2",preference,2)==1 && preference[0]==L'1';
    if (caps.nvidiaAdapter && caps.hardwareRayTracing) {
        caps.vendorUpscaling=sceneState->dlss.initialize(gpu);
        std::fprintf(stderr,"[JSD D3D12] %s\n",sceneState->dlss.status());
    }
}
Renderer::Impl::~Impl() {
    try {
        gpu.waitIdle();
        for (auto& entry:textures) {
            auto& texture=entry.second;
            if (texture.rawSrv) gpu.retire({},texture.rawSrv);
            gpu.retire(std::move(texture.resource),texture.srv);
        }
    } catch (...) {}
}
Renderer::Renderer(Platform& p,GraphicsSettings s,RendererStartup options):impl(std::make_unique<Impl>(p,s,std::move(options))) {
    impl->primitives={createMesh(makeBox()),createMesh(makeRock()),createMesh(makeCylinder())};
    constexpr std::array<unsigned char,4> neutral{255,255,255,255},normal{128,128,255,255};
    impl->white=createTexture(1,1,neutral,false);
    impl->flatNormal=createTexture(1,1,normal,false);
}
Renderer::Renderer(Context,GraphicsSettings,RendererStartup) {
    throw std::invalid_argument("Direct3D 12 rendering requires a native Platform window or offscreen target");
}
Renderer::~Renderer() = default;
Jobs& Renderer::preparationJobs() { return impl->jobs; }
const Capabilities& Renderer::capabilities() const { return impl->caps; }
const ShaderCacheStatistics& Renderer::shaderCacheStatistics() const { return impl->shader; }
void Renderer::warmupDeferredShaders(const std::function<void(const ShaderBuildProgress&)>& progress) {
    impl->sceneState->warmupDeferredPipelines(impl->shader,progress);
}
const SettingsReport& Renderer::settings() const { return impl->report; }
SettingsReport Renderer::setSettings(GraphicsSettings s) {
    const auto resolved=resolveSettings(s,impl->caps);
    if (resolved.effective!=impl->report.effective) {
        // A timing-driven change in the internal render size keeps valid
        // display-sized history. drawScene checks whether history itself resized.
        auto previous=impl->report.effective;
        previous.renderScale=resolved.effective.renderScale;
        if (previous!=resolved.effective) {
            // Scale alone is not a pipeline variant. In particular do not
            // re-enter both ray tracing warm-up paths during a drive.
            impl->sceneState->prepareConfiguredPipelines(resolved.effective);
            resetHistory(false);
        }
    }
    impl->report=resolved;
    return impl->report;
}
const Statistics& Renderer::statistics() const {
    auto& i=*impl;
    if (i.report.effective.gpuProfiling) i.gpu.updateGpuStatistics(i.stats);
    return i.stats;
}
void Renderer::observe(SceneObserver* observer) {
    impl->observer=observer;
    if (!observer) return;
    observer->meshCreated(impl->primitives[0],makeBox());
    observer->meshCreated(impl->primitives[1],makeRock());
    observer->meshCreated(impl->primitives[2],makeCylinder());
}

void Renderer::beginScene(const Camera& camera,const Environment& environment) {
    auto& i=*impl;
    if (!finite(camera.position) || !finite(camera.direction) || length(camera.direction)<.001f ||
        !(camera.fovDegrees>=10.f && camera.fovDegrees<=150.f) || !(camera.nearPlane>0.f) ||
        !std::isfinite(camera.farPlane) || camera.farPlane<0.f ||
        camera.nearPlane>=(camera.farPlane>0.f?camera.farPlane:i.report.effective.viewDistance))
        throw std::invalid_argument("Invalid camera projection");
    if (!environment.daylightGrade.valid())
        throw std::invalid_argument("Scene grade outside [0,1]");
    if (camera.optics) camera.optics->validate();
    i.camera=camera;
    i.camera.direction=normalized(camera.direction);
    if (camera.optics) i.camera.fovDegrees=camera.optics->verticalFovDegrees();
    i.environment=environment;
    i.draws.clear();
    i.ground.reset();
    i.lights.clear();
    i.fogRegions.clear();
    i.sprites.clear();
    i.worldLines.clear();
    i.hairVertices.clear();
    i.damageMarks.clear();
    i.projectedTires.clear();
    i.ui.clear();
    i.uiImages.clear();
    i.presentedUiVertices=i.presentedUiImages=0;
    i.stats={};
    i.uiOnly=false;
    i.rendered=false;
}
void Renderer::beginUi(Color background) {
    if (!std::isfinite(background.r+background.g+background.b+background.a))
        throw std::invalid_argument("Nonfinite UI background");
    begin({{}, {0,0,1},60.f,.08f,std::nullopt});
    impl->uiOnly=true;
    impl->clearColor=background;
}
void Renderer::submitScene(const Draw& draw) {
    auto& i=*impl;
    if (!i.meshes.contains(draw.mesh.value) && !dx12::assets(i).meshes.contains(draw.mesh.value))
        throw std::invalid_argument("Unknown mesh handle");
    const auto& material=draw.material;
    for (const auto texture:{material.albedoTexture,material.normalTexture,material.ormTexture,material.emissiveTexture})
        if (texture.value && !i.textures.contains(texture.value)) throw std::invalid_argument("Unknown material texture");
    if (draw.surfaceDamage.marks.value>i.damageMarks.size() ||
        (draw.surfaceDamage.marks.value && draw.tireContact.radius>0.f))
        throw std::invalid_argument("Invalid frame-local surface damage handle or conflicting tire deformation");
    if (!(material.parallaxDepthMetres>=0.f && material.parallaxDepthMetres<=.08f) ||
        !(material.thinTransmission>=0.f && material.thinTransmission<=1.f) ||
        !(std::abs(material.anisotropy)<=.95f) ||
        (material.thinTransmission>0.f && !(material.subsurfaceRadius>0.f && material.subsurfaceRadius<=.25f)))
        throw std::invalid_argument("Invalid material optics");
    if (i.observer) i.observer->submitted(draw);
    if (!i.observer || !i.observer->recordOnly) i.draws.push_back(draw);
    i.rendered=false;
}
void Renderer::tireDecals(std::span<const TireDecal> marks) {
    if (inspection_.stage<InspectionStage::Effects) return;
    auto& i=*impl;
    if (marks.size()>2048 || i.rendered)
        throw std::invalid_argument("Invalid tire decal submission");
    i.projectedTires.assign(marks.begin(),marks.end());
    i.rendered=false;
}
void Renderer::primitive(Primitive primitive,const Transform& transform,const Material& material) {
    const auto index=static_cast<unsigned>(primitive);
    if (index>=impl->primitives.size()) throw std::invalid_argument("Unknown primitive");
    submit({impl->primitives[index],transform,material});
}
void Renderer::light(const Light& light) {
    if (inspection_.stage<InspectionStage::Lighting) return;
    validatePunctual(light);
    auto& i=*impl;
    if (!finite(light.position) || !finite(light.direction) || (!(light.radius>0.f) && !punctual(light)) ||
        !(light.intensity>=0.f) || !std::isfinite(light.radius+light.intensity) ||
        !(light.sourceRadiusMetres>0.f) || !std::isfinite(light.sourceRadiusMetres) ||
        !finite(light.sourceSpan) || !finite(light.sourceCrossSpan) ||
        (light.radius>0.f && (length(light.sourceSpan)>light.radius || length(light.sourceCrossSpan)>light.radius)) ||
        !(light.contactShadowReach>=0.f) || !std::isfinite(light.contactShadowReach) ||
        !(light.fogScattering>=0.f && light.fogScattering<=1.f))
        throw std::invalid_argument("Invalid light");
    if (i.observer) i.observer->lightSubmitted(light);
    if (i.lights.size()<4096) i.lights.push_back(light);
    i.rendered=false;
}
void Renderer::reflectionProbe(const ReflectionProbe&) {}
void Renderer::fogVolume(const FogVolume& fog) {
    if (inspection_.stage<InspectionStage::Effects) return;
    if (fog.density<=0.f || !finite(fog.position) || !finite(fog.halfExtent) ||
        !finite(fog.velocity) || !std::isfinite(fog.density+fog.noiseScale+fog.anisotropy+
            fog.albedo.r+fog.albedo.g+fog.albedo.b+fog.emission.r+fog.emission.g+fog.emission.b) ||
        std::min({fog.halfExtent.x,fog.halfExtent.y,fog.halfExtent.z})<=0.f) return;
    auto& i=*impl;
    if (i.report.effective.volumetricFog>=Quality::Medium) {
        if (i.fogRegions.size()<64) i.fogRegions.push_back(fog);
        i.rendered=false;
        return;
    }
    const float size=std::max({fog.halfExtent.x,fog.halfExtent.y,fog.halfExtent.z});
    const float amount=clamp(fog.density*size*.27f,0.f,.44f);
    if (size>0.f && amount>0.f) {
        const Color color{fog.albedo.r+fog.emission.r,fog.albedo.g+fog.emission.g,fog.albedo.b+fog.emission.b,amount};
        const ParticleSprite mist{fog.position,fog.velocity,color,size,0.f,0.f,.8f,0.f,ParticleStyle::Steam,{}};
        particles(std::span(&mist,1));
    }
}
void Renderer::particles(std::span<const ParticleSprite> sprites) {
    if (inspection_.stage<InspectionStage::Effects) return;
    auto& i=*impl;
    if (sprites.size()>100000 || i.sprites.size()+sprites.size()>100000)
        throw std::invalid_argument("Particle budget exceeded");
    i.sprites.insert(i.sprites.end(),sprites.begin(),sprites.end());
    i.rendered=false;
}
void Renderer::terrainScene(const Terrain& terrain) {
    impl->ground=terrain.enabled?std::optional(terrain):std::nullopt;
    impl->rendered=false;
}
void Renderer::scatterScene(const ProceduralScatter& scatter) {
    if (!scatter.height || scatter.count>32768 || !scatter.id ||
        !(scatter.minScale>0.f && scatter.maxScale>=scatter.minScale && scatter.maxSlope>=0.f) ||
        !(scatter.halfExtent.x>0.f && scatter.halfExtent.z>0.f) || !impl->meshes.contains(scatter.mesh.value))
        throw std::invalid_argument("Invalid procedural scatter");
    // Use the same seeded placement as the project export so prop transforms are stable across frames.
    for (unsigned j=0;j<scatter.count;++j) {
        const auto key=j*5u+scatter.seed;
        auto p=scatter.center+V3{(scatterRandom(key)-.5f)*2.f*scatter.halfExtent.x,0.f,
            (scatterRandom(key+1u)-.5f)*2.f*scatter.halfExtent.z};
        p.y=scatter.height(p.x,p.z);
        if (!finite(p)) continue;
        const bool excluded=std::ranges::any_of(scatter.exclusions,[&](const AABB& box) {
            return box.lo.x<box.hi.x && p.x>=box.lo.x && p.x<=box.hi.x && p.y>=box.lo.y &&
                p.y<=box.hi.y && p.z>=box.lo.z && p.z<=box.hi.z;
        });
        const float dx=(scatter.height(p.x+.1f,p.z)-scatter.height(p.x-.1f,p.z))*5.f;
        const float dz=(scatter.height(p.x,p.z+.1f)-scatter.height(p.x,p.z-.1f))*5.f;
        if (excluded || std::hypot(dx,dz)>scatter.maxSlope) continue;
        const float scale=mix(scatter.minScale,scatter.maxScale,scatterRandom(key+2u));
        const float angle=2.f*pi*scatterRandom(key+3u);
        const auto up=normalized(V3{-dx,1.f,-dz});
        const auto tangent=normalized(cross(V3{0.f,0.f,1.f},up));
        const auto bitangent=cross(up,tangent);
        const auto x=(tangent*std::cos(angle)+bitangent*std::sin(angle))*scale;
        const auto z=(bitangent*std::cos(angle)-tangent*std::sin(angle))*scale;
        const auto y=up*scale;
        p.y+=scale*scatter.heightOffset;
        Mat4 model;
        model.m={x.x,x.y,x.z,0.f,y.x,y.y,y.z,0.f,z.x,z.y,z.z,0.f,p.x,p.y,p.z,1.f};
        auto material=scatter.material;
        const float tint=.82f+.3f*std::floor(scatterRandom(key+4u)*8.f)/7.f;
        material.albedo.r*=tint;
        material.albedo.g*=tint;
        material.albedo.b*=tint;
        submit({scatter.mesh,{},material,0x4000000000000000ull+scatter.id*100000+j,model});
        ++impl->stats.proceduralInstances;
    }
}
void Renderer::lines(std::span<const LineSegment> lines,const Mat4& transform) {
    if (inspection_.stage<InspectionStage::Effects) return;
    auto& list=impl->worldLines;
    if (lines.size()>131072 || list.size()+lines.size()>131072) throw std::invalid_argument("Line budget exceeded");
    for (auto line:lines) {
        line.a=transformPoint(transform,line.a);
        line.b=transformPoint(transform,line.b);
        if (!finite(line.a) || !finite(line.b) || !std::isfinite(line.width) || line.width<0.f)
            throw std::invalid_argument("Invalid world line");
        list.push_back(line);
    }
    impl->rendered=false;
}
void Renderer::hair(const HairStrands& hair,const Mat4& model,std::uint64_t objectId) {
    if (inspection_.stage<InspectionStage::Effects) return;
    (void)objectId;
    auto& i=*impl;
    if (hair.points.size()<2 || hair.points.size()>1048576 || hair.starts.empty() || hair.starts.front()!=0 ||
        !(hair.rootWidth>0.f && hair.rootWidth<=.05f && hair.tipWidth>0.f && hair.tipWidth<=.05f))
        throw std::invalid_argument("Invalid hair strand array");
    auto& vertices=i.hairVertices;
    for (std::size_t strand=0;strand<hair.starts.size();++strand) {
        const auto first=std::size_t(hair.starts[strand]);
        const auto end=strand+1<hair.starts.size()?std::size_t(hair.starts[strand+1]):hair.points.size();
        if (end>hair.points.size() || end<=first || end-first<2) throw std::invalid_argument("Invalid strand range");
        for (auto k=first;k+1<end && vertices.size()+6<=196608;k++) {
            const auto a=transformPoint(model,hair.points[k]),b=transformPoint(model,hair.points[k+1]);
            if (!finite(a) || !finite(b)) throw std::invalid_argument("Invalid strand point");
            const auto normal=normalized(i.camera.position-(a+b)*.5f);
            const auto side=normalized(cross(b-a,normal));
            if (length(side)<.01f) continue;
            const float t0=float(k-first)/float(end-first-1),t1=float(k-first+1)/float(end-first-1);
            ribbon(vertices,a,b,side*mix(hair.rootWidth,hair.tipWidth,t0),side*mix(hair.rootWidth,hair.tipWidth,t1),normal,
                mixColor(hair.rootColor,hair.tipColor,t0),mixColor(hair.rootColor,hair.tipColor,t1));
            ++i.stats.hairSegments;
        }
    }
    ++i.stats.hairGrooms;
    i.rendered=false;
}
void Renderer::Impl::ensureOutput() {
    platform.dimensions();
    const int width=std::clamp(platform.width,1,caps.maxTextureSize);
    const int height=std::clamp(platform.height,1,caps.maxTextureSize);
    gpu.beginOutput(width,height);
    const auto [outputWidth,outputHeight]=gpu.outputSize();
    stats.outputWidth=static_cast<unsigned>(outputWidth);
    stats.outputHeight=static_cast<unsigned>(outputHeight);
}
void Renderer::render() {
    auto& i=*impl;
    if (i.rendered || (i.observer && i.observer->recordOnly)) return;
    const auto start=std::chrono::steady_clock::now();
    const bool profiling=i.report.effective.gpuProfiling;
    i.gpu.resetQueueWait(profiling);
    i.ensureOutput();
    if (i.uiOnly) {
        const float color[]={i.clearColor.r,i.clearColor.g,i.clearColor.b,i.clearColor.a};
        i.gpu.commands()->ClearRenderTargetView(i.gpu.outputView(),color,0,nullptr);
    } else {
        i.stats.frameId=i.gpu.nextSceneFrameId();
        if (profiling) i.gpu.beginTiming(i.stats.frameId);
        i.streamResources();
        const auto submitted=i.draws.size();
        if (i.ground) {
            const auto& ground=*i.ground;
            constexpr float tile=64.f;
            const int x=static_cast<int>(std::floor(i.camera.position.x/tile));
            const int z=static_cast<int>(std::floor(i.camera.position.z/tile));
            const int divisions=24+static_cast<int>(i.report.effective.terrainTessellation)*16;
            if (!i.terrainMesh.value || i.terrainX!=x || i.terrainZ!=z || i.terrainDivisions!=divisions ||
                i.terrainRevision!=ground.revision || i.terrainSeed!=ground.seed) {
                const auto height=[&](float a,float b) { return ground.height?ground.height(a,b):terrainHeight(a,b,ground.seed); };
                const auto side=static_cast<unsigned>(divisions+1);
                std::vector<Vertex> vertices;
                std::vector<unsigned> indices;
                vertices.reserve(std::size_t(side)*side);
                indices.reserve(std::size_t(divisions)*divisions*6);
                constexpr float radius=3.f*tile;
                for (int row=0;row<=divisions;++row) for (int col=0;col<=divisions;++col) {
                    const float px=tile*(x+.5f)-radius+float(col)*2.f*radius/divisions;
                    const float pz=tile*(z+.5f)-radius+float(row)*2.f*radius/divisions;
                    const V3 n=normalized(V3{height(px-.5f,pz)-height(px+.5f,pz),1.f,
                        height(px,pz-.5f)-height(px,pz+.5f)});
                    vertices.push_back({{px,height(px,pz),pz},n,ground.color?ground.color(px,pz):Color{},px*.125f,pz*.125f});
                    if (row==divisions || col==divisions) continue;
                    const unsigned k=unsigned(row)*side+unsigned(col);
                    indices.insert(indices.end(),{k,k+side,k+1,k+1,k+side,k+side+1});
                }
                const auto updated=createIndexedMesh(vertices,indices);
                if (i.terrainMesh.value) destroyMesh(i.terrainMesh);
                i.terrainMesh=updated;
                i.terrainX=x; i.terrainZ=z; i.terrainDivisions=divisions;
                i.terrainRevision=ground.revision; i.terrainSeed=ground.seed;
            }
            i.draws.push_back({i.terrainMesh,{},ground.material});
            i.stats.terrainSubdivisions=static_cast<unsigned>(divisions);
            i.stats.visibleTerrainTiles=i.stats.residentTerrainTiles=1;
        }
        if (!i.hairVertices.empty()) {
            if (i.hairMesh.value) updateMesh(i.hairMesh,i.hairVertices);
            else i.hairMesh=createMesh(i.hairVertices);
            Material mat;
            mat.doubleSided=true;
            mat.castShadow=false;
            i.draws.push_back({i.hairMesh,{},mat});
        }
        if (!i.worldLines.empty()) {
            std::vector<Vertex> vertices;
            vertices.reserve(i.worldLines.size()*6);
            const float pixel=std::tan(i.camera.fovDegrees*pi/360.f)/float(std::max(1u,i.stats.outputHeight));
            for (const auto& line:i.worldLines) {
                const auto eye=i.camera.position-(line.a+line.b)*.5f;
                const auto n=normalized(eye);
                const auto across=normalized(cross(line.b-line.a,n));
                if (length(across)<.01f) continue;
                const auto side=across*(std::max(.08f,length(eye))*pixel*line.width);
                ribbon(vertices,line.a,line.b,side,side,n,line.color,line.color);
            }
            if (!vertices.empty()) {
                if (i.lineMesh.value) updateMesh(i.lineMesh,vertices);
                else i.lineMesh=createMesh(vertices);
                Material mat;
                mat.doubleSided=true;
                mat.castShadow=mat.receiveShadow=false;
                i.draws.push_back({i.lineMesh,{},mat});
                i.stats.lineSegments=static_cast<unsigned>(vertices.size()/6u);
                i.stats.lineUploadBytes=vertices.size()*sizeof(Vertex);
            }
        }
        i.drawScene();
        if (profiling) i.gpu.endTiming();
        i.draws.resize(submitted);
    }
    i.rendered=true;
    i.presentedUiVertices=i.presentedUiImages=0;
    i.stats.cpuMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    i.stats.gpuQueueWaitMilliseconds=i.gpu.queueWaitMilliseconds();
    i.gpu.resetQueueWait(false);
}
void Renderer::waitForGpu() {
    if (impl->resourceState) impl->resourceState->copyQueue.wait();
    impl->gpu.waitIdle();
}
void Renderer::check() { impl->gpu.check(); }
void Renderer::resetHistory() { resetHistory(true); }
void Renderer::resetHistory(bool resetExposure) {
    impl->sceneState->temporal.valid=false;
    impl->sceneState->occlusion.valid=false;
    if (resetExposure) impl->sceneState->exposureValid=false;
    impl->stats.temporalHistoryValid=false;
}
bool Renderer::presentInterpolated(float) { return false; }
bool Renderer::presentLatest() { return false; }
std::optional<VisibilityHit> Renderer::pick(int,int) { return {}; }
bool Renderer::reloadMaterialShaders(const std::string&,const std::string&,std::string& error) {
    error="Direct3D 12 material shaders are compiled by DXC during the build";
    return false;
}
}
