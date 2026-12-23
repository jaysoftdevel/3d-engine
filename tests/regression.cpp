#include <string>
#include "../src/particle_sample.hpp"
#include "cinematic_tests.hpp"
#include "lighting_tests.hpp"
#include "ambient_plane_tests.hpp"
#include "low_beam_tests.hpp"
#include "pavement_tests.hpp"
#include "anti_aliasing_tests.hpp"
#include "camera_collision_tests.hpp"
#include "procedural_surface_tests.hpp"
#include "light_bounds_tests.hpp"
#include "minimal_tests.hpp"
#include "runtime_tests.hpp"
#include "processing_tests.hpp"
#include "vehicle_tests.hpp"
#include "optics_tests.hpp"
#include "virtual_texture_tests.hpp"
#include "transparency_tests.hpp"
#include "post_processing_tests.hpp"
#include "subsurface_tests.hpp"
#include "reservoir_tests.hpp"
#include "gpu_driven_tests.hpp"
#include "hair_tests.hpp"
#include "bindless_tests.hpp"
#include "mesh_streaming_tests.hpp"
#include "texture_mip_tests.hpp"
#include "ray_shadow_tests.hpp"
#include "meshlet_tests.hpp"
#include "illumination_tests.hpp"
#include "refraction_tests.hpp"
#include "visibility_tests.hpp"
#include "world_gi_tests.hpp"
#include "paged_shadow_tests.hpp"
#include "scene_effects_tests.hpp"
#include "surface_damage_tests.hpp"
#include "../src/shader_pack.hpp"
#include "../src/texture_filter.hpp"
#include <frontier/detail/sample_budget.hpp>
#include <frontier/frontier.hpp>
#include <jsd/game_shell.hpp>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include "process_id.hpp"
using namespace rf;
using namespace rf::gfx;
int main(int argc, char **argv) {
    try {
        int checks = 0;
        auto test = [&](bool value, const char *name) {
            if (!value)
                throw std::runtime_error(name);
            checks++;
            std::cout << "PASS " << name << '\n';
        };
        cameraCollisionTests(test);lightingUnitTests(test);
        surfaceDamageUnitTests(test);
        const std::array<unsigned char,8> ramp{0,0,0,0,255,255,255,255};
        const auto filteredColor=rf::gfx::detail::resizeRgba(ramp,2,1,1,1,true);
        test(filteredColor==std::vector<unsigned char>{188,188,188,128},
            "sRGB textures downsample in linear light with independent alpha");
        const std::array<unsigned char,12> odd{0,0,0,255,120,120,120,255,240,240,240,255};
        const auto filteredData=rf::gfx::detail::resizeRgba(odd,3,1,2,1,false);
        test(filteredData==std::vector<unsigned char>{40,40,40,255,200,200,200,255},
            "non-power-of-two downsampling weights fractional texel coverage");
        test(GraphicsDriver{"llvmpipe (LLVM 19, 256 bits)", "4.5"}.isSoftware() &&
             GraphicsDriver{"zink (Softpipe)", "4.5"}.isSoftware() &&
             GraphicsDriver{"D3D12 (Microsoft Basic Render Driver)", "4.4"}.isSoftware() &&
             GraphicsDriver{"Google SwiftShader", "4.2"}.isSoftware(),
             "known CPU renderers are rejected for hardware-only desktop play");
        test(!GraphicsDriver{"AMD Radeon RX 7900 XTX", "4.6"}.isSoftware() &&
             !GraphicsDriver{"D3D12 (NVIDIA GeForce RTX 4070)", "4.6"}.isSoftware(),
             "native and translated GPU OpenGL renderers are accepted");
        const GraphicsDriver radeon{"AMD Radeon RX 7900 XTX (radeonsi)", "4.6 (Core Profile) Mesa 25.0", "AMD"};
        const GraphicsDriver nvidia{"NVIDIA GeForce RTX 4070", "4.6.0 NVIDIA 580.0", "NVIDIA Corporation"};
        test(radeon.isMesa() && !radeon.isSoftware() && !radeon.isDirect3D12() &&
             radeon.supportsDesktopOpenGL46() && nvidia.supportsDesktopOpenGL46() && !nvidia.isMesa(),
             "Mesa Radeon and proprietary NVIDIA OpenGL are hardware drivers");
        test(GraphicsDriver{"D3D12 (WARP)", "4.2 (Core Profile) Mesa 25.0"}.isSoftware() &&
             GraphicsDriver{"GDI Generic", "1.1.0", "Microsoft Corporation"}.isSoftware() &&
             !GraphicsDriver{"GDI Generic", "1.1.0"}.supportsDesktopOpenGL46() &&
             !GraphicsDriver{"GPU", "OpenGL ES 4.6"}.supportsDesktopOpenGL46() &&
             !GraphicsDriver{"GPU", "3.3"}.supportsDesktopOpenGL46() &&
             !GraphicsDriver{"GPU", "4.5 Core Profile"}.supportsDesktopOpenGL46() &&
             !GraphicsDriver{"GPU", "4.6bad"}.supportsDesktopOpenGL46() &&
             GraphicsDriver{"GPU", "4.6"}.supportsDesktopOpenGL46(),
             "software and unsupported context versions are distinguished");
        strandTests(test);
        opticsTests(test);
        lightBoundsTests(test);
        detail::SampleBudget gpu;
        for (int i=0;i<38;++i) gpu.observe(29.,60);
        test(gpu.level()==3 && gpu.samples(32,8)==17 && gpu.samples(0,8)==0,
             "GPU sampling budget responds to sustained pressure while preserving disabled passes");
        for (int i=0;i<20;++i) gpu.observe(8.,60);
        test(gpu.level()==3,"brief GPU headroom does not cause a rapid budget oscillation");
        for (int i=0;i<280;++i) gpu.observe(8.,60);
        test(gpu.level()==0 && gpu.samples(32,8)==32,"GPU budget restores full samples in sustained headroom");
        std::vector<unsigned char> binary(64000),decoded(binary.size());
        for (std::size_t i=0;i<binary.size();++i) binary[i]=static_cast<unsigned char>(i%151);
        auto packed=detail::packShader(binary);
        test(packed.size()<binary.size()/3 && detail::unpackShader(packed,decoded) && decoded==binary,
             "shader binary compression preserves overlapping matches and literal bytes");
        packed.pop_back();
        test(!detail::unpackShader(packed,decoded),"truncated compressed shader data is rejected");
        auto round=makeCylinder(40);bool radial=true,capsHard=true;
        for(size_t i=0;i<round.size();i++){
            const auto&v=round[i];
            if(i%12<6)radial&=std::abs(dot(v.n,normalized(V3{v.p.x,0,v.p.z}))-1)<1e-5f;
            else capsHard&=std::abs(v.n.y)>.999f;
        }
        test(radial&&capsHard&&round.size()==480,"smooth cylinder lighting preserves hard caps and triangle budget");
        Capabilities caps;
        caps.maxSamples = 4;
        caps.maxAnisotropy = 4;
        caps.anisotropicFiltering = true;
        caps.hardwareTessellation = false;
        auto s = GraphicsSettings::high();
        s.antiAliasing = AntiAliasing::MSAA;
        s.msaaSamples = 8;
        s.anisotropy = 16;
        s.tessellationBackend = TessellationBackend::Hardware;
        auto r = resolveSettings(s, caps);
        test(r.effective.msaaSamples == 4 && r.requested.msaaSamples == 8,
             "requested MSAA preserved and effective samples clamped");
        test(r.effective.anisotropy == 4, "anisotropy uses driver limit");
        test(r.effective.tessellationBackend == TessellationBackend::Mesh,
             "hardware tessellation falls back on 3.3");
        caps.maxSamples = 1;
        r = resolveSettings(s, caps);
        test(r.effective.antiAliasing == AntiAliasing::FXAA,
             "unsupported MSAA selects reported FXAA fallback");
        s.viewDistance = std::numeric_limits<float>::quiet_NaN();
        r = resolveSettings(s, caps);
        test(std::isfinite(r.effective.viewDistance), "nonfinite view distance normalized");
        s.orderIndependentTransparency = true;
        r = resolveSettings(s, caps);
        test(r.requested.orderIndependentTransparency && !r.effective.orderIndependentTransparency,
             "weighted transparency falls back to sorted blending without per-attachment blend");
        caps.perAttachmentBlend = true;
        test(resolveSettings(s, caps).effective.orderIndependentTransparency,
             "weighted transparency stays enabled when blending per attachment is available");
        s.stochasticLighting = true;
        s.reservoirLighting = true;
        s.antiAliasing = AntiAliasing::Off;
        caps.maxFragmentTextureUnits = 16;
        test(!resolveSettings(s, caps).effective.reservoirLighting,
             "reservoir lighting needs the spare texture unit");
        caps.maxFragmentTextureUnits = 32;
        test(resolveSettings(s, caps).effective.reservoirLighting,
             "reservoir lighting stays enabled with enough texture units");
        s.stochasticLighting = false;
        test(!resolveSettings(s, caps).effective.reservoirLighting,
             "reservoir lighting requires the stochastic light selection");
        s.gpuDrivenRendering = true;
        test(!resolveSettings(s, caps).effective.gpuDrivenRendering &&
             resolveSettings(s, caps).requested.gpuDrivenRendering,
             "GPU-driven rendering falls back to CPU culling without compute and indirect draws");
        caps.computeShaders = caps.shaderStorage = caps.indirectDraw = caps.instanceStreaming = true;
        test(resolveSettings(s, caps).effective.gpuDrivenRendering,
             "GPU-driven rendering stays enabled when its prerequisites exist");
        s.multiBounceIllumination = true;
        s.globalIllumination = GlobalIllumination::AmbientProbe;
        test(!resolveSettings(s, caps).effective.multiBounceIllumination,
             "multi-bounce feedback needs the screen-space gather");
        s.globalIllumination = GlobalIllumination::Hybrid;
        s.illuminationQuality = Quality::Medium;
        caps.maxFragmentTextureUnits = 16;
        test(!resolveSettings(s, caps).effective.multiBounceIllumination,
             "multi-bounce feedback needs the seventeenth texture unit");
        caps.maxFragmentTextureUnits = 32;
        test(resolveSettings(s, caps).effective.multiBounceIllumination,
             "multi-bounce feedback stays enabled with the gather and a spare unit");
        s.multiBounceIllumination = false;
        s.screenSpaceRefraction = true;
        caps.maxFragmentTextureUnits = 19;
        test(!resolveSettings(s, caps).effective.screenSpaceRefraction,
             "refraction needs the twentieth texture unit");
        caps.maxFragmentTextureUnits = 32;
        test(resolveSettings(s, caps).effective.screenSpaceRefraction,
             "refraction stays enabled with a spare unit");
        s.screenSpaceRefraction = false;
        s.visibilityBuffer = true;
        s.antiAliasing = AntiAliasing::MSAA;
        s.stochasticLighting=s.reservoirLighting=true;
        const auto fallback=resolveSettings(s,caps);
        test(fallback.effective.antiAliasing==AntiAliasing::FXAA &&
             fallback.effective.visibilityBuffer && fallback.effective.reservoirLighting,
             "an MSAA fallback preserves compatible visibility and reservoir passes");
        caps.maxSamples=4;
        test(!resolveSettings(s, caps).effective.visibilityBuffer && resolveSettings(s, caps).requested.visibilityBuffer,
             "the visibility buffer is dropped under MSAA");
        s.antiAliasing = AntiAliasing::Off;
        test(resolveSettings(s, caps).effective.visibilityBuffer,
             "the visibility buffer stays enabled without MSAA");
        s.visibilityBuffer = false;
        s.stochasticLighting=s.reservoirLighting=false;
        s.worldIllumination = true;
        s.globalIllumination = GlobalIllumination::AmbientProbe;
        caps.volumeTargets = true;
        test(!resolveSettings(s, caps).effective.worldIllumination,
             "the world radiance volume replaces a screen-space gather that is not selected");
        s.globalIllumination = GlobalIllumination::Hybrid;
        s.illuminationQuality = Quality::Medium;
        caps.maxFragmentTextureUnits = 17;
        test(!resolveSettings(s, caps).effective.worldIllumination,
             "the world radiance volume needs its own texture unit");
        caps.maxFragmentTextureUnits = 32;
        caps.volumeTargets = false;
        test(!resolveSettings(s, caps).effective.worldIllumination,
             "the world radiance volume needs 3D texture slices as render targets");
        caps.volumeTargets = true;
        test(resolveSettings(s, caps).effective.worldIllumination,
             "the world radiance volume stays enabled when its prerequisites exist");
        s.worldIllumination = false;
        auto path = std::filesystem::temp_directory_path() /
                    ("frontier-settings-" + std::to_string(jsdTestProcessId()) + ".ini");
        std::string error;
        s = GraphicsSettings::ultra();s.minExposureEV=-2;s.maxExposureEV=3;s.localExposure=.3f;
        s.gpuTargetHz=90;s.worldRayReflections=true;s.orderIndependentTransparency=true;s.multiBounceIllumination=true;s.screenSpaceRefraction=true;s.visibilityBuffer=true;s.worldIllumination=true;s.pagedShadows=true;
        s.upscaler=Upscaler::Spatial;s.denoiser=Denoiser::ATrous;s.frameInterpolation=true;s.toneMapper=ToneMapper::Filmic;
        test(saveSettings(path, s, error), "settings save");
        auto restored = GraphicsSettings::legacy();
        test(loadSettings(path, restored, error) && restored == s, "all graphics settings roundtrip");
        s.upscaler=Upscaler::Temporal;
        s.renderScale=.75f;
        test(saveSettings(path,s,error) && loadSettings(path,restored,error) && restored==s,
            "the temporal upscaling preference roundtrips");
        Capabilities native;
        native.nativeDirect3D12=true;
        native.temporalAA=false;
        test(resolveSettings(s,native).effective.antiAliasing==AntiAliasing::TAA,
            "subnative Direct3D uses temporal anti-aliasing with the temporal upscaler");
        native.temporalAA=true;
        for (const float scale:{1.f,1.5f}) {
            auto fullSize=s;
            fullSize.renderScale=scale;
            fullSize.upscaler=Upscaler::Off;
            fullSize.antiAliasing=AntiAliasing::TAA;
            test(resolveSettings(fullSize,native).effective.antiAliasing==AntiAliasing::TAA,
                "Direct3D temporal anti-aliasing does not depend on resizing the scene");
        }
        native.nativeDirect3D12=false;
        native.temporalAA=false;
        test(resolveSettings(s,native).effective.upscaler==Upscaler::Spatial,
            "an unsupported temporal upscaler falls back to spatial reconstruction");
        {
            std::ofstream f(path);
            f << "version=1\nanti_aliasing=made-up\n";
        }
        auto before = restored;
        test(!loadSettings(path, restored, error) && before == restored,
             "invalid configuration leaves current settings unchanged");
        std::filesystem::remove(path);
        Jobs jobs(2);
        auto a = jobs.submit([] { return 42; });
        test(a.get() == 42, "terrain job pool completes futures");
        Mat4 p = perspective(1.2f, 1.7f);
        auto identity = p * inverse(p);
        test(std::abs(identity.m[0] - 1) < .001f && std::abs(identity.m[15] - 1) < .001f,
             "projection inverse reconstructs identity");
        auto vertical = lookAt({0, 0, 0}, {0, 1, 0});
        test(std::abs(vertical.m[0]) + std::abs(vertical.m[8]) > .9f,
             "vertical view keeps a valid camera basis");
        test(std::string(frontier_engine_version()) == rf::gfx::Version, "exported engine version symbol");
        {
            ParticleSprite drop;
            drop.style=ParticleStyle::WaterMist;
            drop.position={0,2,0};
            drop.velocity={4,2,0};
            drop.color={1,1,1,1};
            drop.size=2;
            drop.age=.75f;
            drop.flight=ParticleFlight{{},{0,1,0},.5f,-4.f,0.f,2.484f};
            const auto pose=sampleSprite(drop);
            test(pose.ballistic && pose.position.x==2.f && pose.position.y==2.5f &&
                 pose.velocity.y==0.f && std::abs(pose.size-4.475f)<.0001f &&
                 std::abs(pose.color.a-.0625f)<.0001f && drop.color.a==1.f && drop.position.x==0.f,
                 "mist expands and fades at the road without advancing the source twice");
            Camera camera;
            camera.position={};
            camera.direction={0,0,1};
            auto cloud=pose;
            cloud.position={0,0,10};
            cloud.size=1.f;
            test(filterVapour(cloud,camera,1.f) && cloud.size==1.f && cloud.color.a==pose.color.a,
                 "distant wheel spray retains simulation size and opacity");
            cloud.position.z=2.f;
            test(filterVapour(cloud,camera,1.f) && cloud.size/2.f<.22f && cloud.color.a<pose.color.a,
                 "large spray quad has bounded projected area and soft fade");
            cloud.position.z=.1f;
            test(!filterVapour(cloud,camera,1.f),"camera inside a plume skips the full-screen quad");
            cloud.style=ParticleStyle::Light;
            test(filterVapour(cloud,camera,1.f),"vapour filter must leave lights alone");
            drop.flight=ParticleFlight{{2,0,0},{},.5f,0.f,2.f,0.f};
            const auto drag=sampleSprite(drop);
            test(std::abs(drag.position.x-(2.f-std::exp(-1.f)))<.00001f &&
                 std::abs(drag.velocity.x-(2.f+2.f*std::exp(-1.f)))<.00001f,
                 "wind and drag produce consistent positions and velocities");
        }
        processingTests(test);
        minimalSettingsTests(test);
        vehicleTests(test);
        runtimeTests(test);
        cinematicTests(test);
        if (argc > 1 && std::string(argv[1]) == "--graphics") {
            Platform platform(true, 640, 360);
            surfaceDamageGraphicsTests(platform,test);
            {
                auto settings=GraphicsSettings::legacy();
                settings.globalIllumination=GlobalIllumination::AmbientProbe;
                Renderer ground(platform,settings);
                const Camera eye{{1.8f,1.15f,-2.2f},normalized(V3{-1.8f,-.65f,5.4f}),50,.06f,std::nullopt};
                Environment room;
                room.sunIntensity=0.f;
                room.ambientIntensity=.88f;
                room.fogDensity=0.f;
                const auto render=[&](bool contact) {
                    settings.ambientOcclusion=contact?Quality::Low:Quality::Off;
                    ground.setSettings(settings);
                    ground.begin(eye,room);
                    ground.primitive(Primitive::Box,{{0,-.15f,4},{7,.30f,7},0},{{.54f,.49f,.41f,1}});
                    ground.primitive(Primitive::Box,{{0,.82f,3.4f},{1.6f,1.64f,1.55f},0},{{.46f,.41f,.36f,1}});
                    ground.end();
                    ground.check();
                    std::ostringstream image;
                    ground.screenshot(image);
                    return image.str();
                };
                const auto unoccluded=render(false);
                const auto before=ground.statistics();
                const auto occluded=render(true);
                test(unoccluded!=occluded && ground.statistics().postPasses==before.postPasses &&
                     ground.statistics().drawCalls==before.drawCalls,
                     "contact occlusion grounds objects in the existing lighting pass");

                room.ambientIntensity=0.f;
                room.sunIntensity=2.f;
                room.sunDirection={.94f,0,.34f};
                const auto leaf=[&](float wrap) {
                    ground.begin({{0,0,-3},{0,0,1},50,.06f,std::nullopt},room);
                    Material material{{.26f,.45f,.11f,1}};
                    material.diffuseWrap=wrap;
                    ground.primitive(Primitive::Box,{{0,0,2},{2,2,1},0},material);
                    ground.end();
                    ground.check();
                    std::ostringstream image;
                    ground.screenshot(image);
                    const auto bytes=image.str();
                    const auto midpoint=(platform.height/2*platform.width+platform.width/2)*3;
                    return static_cast<unsigned char>(bytes[bytes.size()-platform.width*platform.height*3+midpoint+1]);
                };
                test(leaf(.56f)>leaf(0.f),"directional diffuse wrap softly lights the back of foliage");
            }
            {
                const auto render = [](Renderer& active) {
                    const std::array<Vertex,3> triangle{{
                        {{-.7f,-.7f,0},{0,0,-1}},{{0,.7f,0},{0,0,-1}},{{.7f,-.7f,0},{0,0,-1}}
                    }};
                    const auto mesh = active.createMesh(triangle);
                    active.begin({{0,0,-6},{0,0,1},50,.05f,std::nullopt});
                    Material red, blue;
                    red.albedo = {.8f,.1f,.1f,1};
                    blue.albedo = {.1f,.2f,.8f,1};
                    active.primitive(Primitive::Box,{{-1.4f,0,3},{1,1,1},0},red);
                    active.primitive(Primitive::Box,{{1.4f,0,3},{1,1,1},0},blue);
                    active.submit({mesh,{{0,0,3},{1,1,1},0},red});
                    active.end();
                    active.check();
                    std::ostringstream frame;
                    active.screenshot(frame);
                    return frame.str();
                };
                auto settings = GraphicsSettings::minimal();
                Renderer streaming(platform,settings);
                if (streaming.capabilities().instanceStreaming) {
                    const auto image = render(streaming);
                    const auto stats = streaming.statistics();
                    test(stats.instanceUploads == 1 && stats.instanceBufferAllocations == 1 &&
                         stats.instanceUploadBytes > 0,"instance draws share one upload and one frame allocation");
                    Context incomplete{
                        [&](const char* name) -> void* {
                            if (std::string_view(name).ends_with("BaseInstance"))
                                return nullptr;
                            return platform.resolve(name);
                        },
                        [&]{return std::pair{platform.width,platform.height};},true,{}
                    };
                    bool rejected=false;
                    try {
                        Renderer unsupported(std::move(incomplete),settings);
                    } catch (const std::runtime_error& error) {
                        rejected=std::string_view(error.what()).find("BaseInstance")!=std::string_view::npos;
                    }
                    test(rejected && !image.empty(),"OpenGL reports a missing required base-instance entry point");
                }
            }
            {
                const auto dir=std::filesystem::temp_directory_path()/
                    ("jsd-warmup-"+std::to_string(jsdTestProcessId()));
                std::filesystem::remove_all(dir);
                auto initial=GraphicsSettings::balanced();
                initial.antiAliasing=AntiAliasing::TAA;
                initial.terrainTessellation=Quality::Off;
                ShaderBuildProgress progress;
                RendererStartup startup{true,dir,[&](const auto& step){progress=step;},ShaderWarmup::Configured};
                unsigned configured;
                bool cacheSupported;
                {
                    Renderer active(platform,initial,startup);
                    configured=progress.planned;
                    const auto& cold=active.shaderCacheStatistics();
                    cacheSupported=cold.enabled;
                    test(configured>0 && progress.completed==configured && cold.compiled==configured &&
                        progress.phase=="Graphics ready","configured cold start reports its exact shader plan");
                }
                {
                    Renderer active(platform,initial,startup);
                    const auto& shaders=active.shaderCacheStatistics();
                    if (cacheSupported)
                        test(shaders.loaded==configured && shaders.compiled==0,"configured warm start restores the same plan");
                    auto changed=initial;
                    changed.viewDistance=60;
                    changed.antiAliasing=AntiAliasing::SMAA;
                    changed.motionBlur=Quality::Low;
                    active.setSettings(changed);
                    const auto draw=[&](float x) {
                        active.begin({{x,2,-5},{0,-.16f,1},62,.08f,std::nullopt});
                        active.primitive(Primitive::Box,{{0,1,2},{2,2,2},0});
                        active.end();
                        active.check();
                    };
                    draw(0.f);
                    const auto afterSmaa=shaders.compiled+shaders.loaded;
                    test(afterSmaa>=configured+3,"SMAA variants link on first use");
                    draw(0.f);
                    test(shaders.compiled+shaders.loaded==afterSmaa,
                         "stationary frames leave the deferred shutter shader untouched");
                    draw(.15f);
                    const auto linked=shaders.compiled+shaders.loaded;
                    test(linked==afterSmaa+1,"motion blur links on the first moving frame with valid history");
                    draw(.30f);
                    test(shaders.compiled+shaders.loaded==linked,"later frames reuse deferred shaders");
                    test(progress.completed==configured,"late shader use leaves completed startup progress alone");
                }
                startup.cacheShaders=false;
                startup.warmup=ShaderWarmup::All;
                Renderer all(platform,initial,startup);
                test(progress.completed==progress.planned && progress.planned>configured,
                    "full shader warmup retains the SDK default and includes deferred variants");
                const auto full=progress.planned;
                std::cout<<"Shader warmup "<<configured<<" configured / "<<full<<" full\n";
                startup.deferOptionalWarmup=true;
                Renderer opening(platform,initial,startup);
                test(progress.completed==configured && progress.planned==configured,
                    "opening startup links only configured programs before playback");
                struct YieldWarmup {};
                const auto beforeYield=opening.shaderCacheStatistics().compiled;
                bool yielded=false;
                try {
                    opening.warmupDeferredShaders([](const ShaderBuildProgress& step) {
                        if (step.completed==1) throw YieldWarmup{};
                    });
                } catch (const YieldWarmup&) { yielded=true; }
                test(yielded && opening.shaderCacheStatistics().compiled==beforeYield+1,
                    "driving warmup can yield after one completed program");
                const auto remaining=full-configured-1u;
                unsigned completed=0, callbacks=0;
                bool reportsPlan=true;
                const auto onDeferred=[&](const ShaderBuildProgress& step) {
                    reportsPlan &= step.planned==remaining && step.completed==callbacks;
                    completed=step.completed;
                    ++callbacks;
                };
                opening.warmupDeferredShaders(onDeferred);
                test(completed==remaining && reportsPlan,
                    "driving warmup resumes with only the unfinished programs");
                opening.warmupDeferredShaders(onDeferred);
                test(callbacks==remaining+1u,"driving warmup does not repeat completed work");
                std::filesystem::remove_all(dir);
            }
            Renderer renderer(platform, GraphicsSettings::legacy());
            // Maps may be the first captured frame, before any 3D targets exist.
            renderer.beginUi({.08f,.18f,.31f,1});
            renderer.end();
            renderer.validateFrame();
            const auto mapFrame=renderer.captureRgba();
            test(mapFrame.width>0 && mapFrame.height>0 && mapFrame.rgba.size()>=4 &&
                 mapFrame.rgba[2]>mapFrame.rgba[0] && renderer.statistics().postPasses==0,
                 "standalone map capture validates without a scene render");
            textureMipRevealTest(renderer,test);
            packedBc7UploadTest(renderer,test);
            textureReadAheadTest(renderer,test);
            virtualTextureGraphicsTests(renderer,test);
            lightingGraphicsTests(renderer,test);
            ambientPlaneGraphicsTests(renderer,test);
            lowBeamGraphicsTests(renderer,test);
            pavementGraphicsTests(renderer,test);
            antiAliasingGraphicsTests(renderer,test);
            sceneEffectsGraphicsTests(renderer,test);
            proceduralSurfaceTests(renderer,test);
            transparencyGraphicsTests(renderer,test);
            postProcessingGraphicsTests(renderer,test);
            subsurfaceGraphicsTests(renderer,test);
            reservoirGraphicsTests(renderer,test);
            gpuDrivenGraphicsTests(renderer,test);
            hairGraphicsTests(renderer,test);
            bindlessGraphicsTests(renderer,test);
            rayShadowGraphicsTests(renderer,test);
            meshletGraphicsTests(renderer,test);
            illuminationGraphicsTests(renderer,test);
            refractionGraphicsTests(renderer,test);
            visibilityGraphicsTests(renderer,test);
            meshBindingTests(renderer,test);
            worldIlluminationGraphicsTests(renderer,test);
            pagedShadowGraphicsTests(renderer,test);
            std::vector<unsigned char> pixels(2048 * 1024 * 4, 180);
            auto texture = renderer.createTexture(2048, 1024, pixels);
            s = renderer.settings().requested;
            s.textureQuality = TextureQuality::Low;
            renderer.setSettings(s);
            test(renderer.textureDimensions(texture) == std::pair{512, 256},
                 "texture quality changes actual GPU allocation");
            s.textureQuality = TextureQuality::High;
            renderer.setSettings(s);
            test(renderer.textureDimensions(texture) == std::pair{2048, 1024},
                 "raising quality restores retained source texture");
            bool rejected = false;
            try {
                renderer.createMesh(std::vector<Vertex>(2));
            } catch (const std::invalid_argument &) {
                rejected = true;
            }
            test(rejected, "invalid triangle mesh rejected");
            rejected = false;
            Camera invalidCamera;
            invalidCamera.position.x = std::numeric_limits<float>::quiet_NaN();
            try {
                renderer.begin(invalidCamera);
            } catch (const std::invalid_argument &) {
                rejected = true;
            }
            test(rejected, "nonfinite camera rejected before rendering");
            Camera camera{{8, 5, -12}, normalized(V3{-8, -3, 15}), 70, .08f};
            meshStreamingBudgetTests(renderer,test);
            {
                const std::array<Vertex,3> corners{{
                    {{0,0,0},{0,1,0}},{{1,0,1},{0,1,0}},{{1,0,0},{0,1,0}}}};
                std::vector<Vertex> repeated;
                for (unsigned i=0;i<4;++i) repeated.insert(repeated.end(),corners.begin(),corners.end());
                repeated[3].u=.5f;
                repeated[6].n={1,0,0};
                const auto mesh=renderer.stageMesh(std::move(repeated));
                const auto bytes=renderer.meshFootprint(mesh).targetBytes;
                test(bytes==5u*sizeof(Vertex)+12u*sizeof(unsigned),
                     "staged triangles pack repeated vertices and keep UV and normal seams");
                renderer.begin(camera);
                renderer.preloadMeshes(std::span(&mesh,1u));
                test(renderer.meshFootprint(mesh).readyBytes==bytes &&
                     renderer.statistics().meshUploadBytes==bytes,
                     "GL preloading and memory accounting use the same staged representation");
                renderer.end();
                renderer.destroyMesh(mesh);
            }
            {
                const std::vector<Vertex> corners{
                    {{0,0,0},{0,1,0}},{{1,0,0},{0,1,0}},{{1,0,1},{0,1,0}},{{0,0,1},{0,1,0}}};
                const std::vector<unsigned> indices{0,2,1,0,3,2};
                const auto detail=renderer.stageIndexedMesh(corners,indices);
                renderer.begin(camera);
                test(!renderer.requestMesh(detail,2.f),"indexed detail stays deferred until requested");
                renderer.end();
                const auto bytes=corners.size()*sizeof(Vertex)+indices.size()*sizeof(unsigned);
                test(renderer.statistics().meshUploadBytes>=bytes,"indexed streaming counts both buffer sizes");
                renderer.begin(camera);
                test(renderer.requestMesh(detail,2.f),"resident indexed detail accepts the original handle");
                Draw piece;
                piece.mesh=detail;
                renderer.submit(piece);
                renderer.end();
                renderer.check();
                renderer.destroyMesh(detail);
            }
            {
                const auto prior=renderer.settings().requested;
                renderer.setSettings(GraphicsSettings::minimal());
                const std::array<Vertex,3> triangle{{
                    {{0,0,0},{0,1,0}},{{1,0,1},{0,1,0}},{{1,0,0},{0,1,0}}}};
                constexpr auto cap=96u*1024u*1024u;
                constexpr auto vertexCount=(3u*1024u*1024u/sizeof(Vertex)/3u)*3u;
                std::vector<Vertex> vertices(vertexCount);
                for (std::size_t i=0;i<vertices.size();++i) {
                    vertices[i]=triangle[i%triangle.size()];
                    vertices[i].u=float(i); // Keep this pressure fixture non-indexable.
                }
                const auto blocks=cap/(vertices.size()*sizeof(Vertex))+1;
                std::vector<MeshId> cached;
                for (std::size_t i=0;i<blocks;++i) {
                    const auto detail=renderer.stageMesh(vertices);
                    renderer.begin(camera);
                    if (!cached.empty())
                        test(renderer.requestMesh(cached.front(),2.f),"the active detail is resident under cache pressure");
                    renderer.requestMesh(detail,3.f);
                    renderer.end();
                    cached.push_back(detail);
                }
                test(renderer.statistics().streamedMeshBytes<=cap && renderer.statistics().pendingStreamedMeshes==0,
                     "a new detail uploads within the cache limit before old batches age out");
                renderer.begin(camera);
                test(renderer.requestMesh(cached.back(),3.f) && renderer.requestMesh(cached.front(),2.f),
                     "the new detail and active detail both stay resident");
                test(!renderer.requestMesh(cached[1],3.f),"the least recently viewed detail was evicted");
                renderer.end();
                for (const auto mesh:cached) renderer.destroyMesh(mesh);
                renderer.setSettings(prior);
            }
            auto draw = [&] {
                renderer.begin(camera);
                Material m;
                m.albedo = {.7f, .3f, .2f, 1};
                m.albedoTexture = texture;
                renderer.primitive(Primitive::Box, {{0, 1, 2}, {3, 2, 3}, 0}, m);
                Terrain terrain;
                terrain.height = [](float, float) { return 0.f; };
                renderer.terrain(terrain);
                renderer.end();
                renderer.check();
            };
            for (auto aa : {AntiAliasing::Off, AntiAliasing::FXAA, AntiAliasing::SMAA, AntiAliasing::MSAA,
                            AntiAliasing::TAA}) {
                s = GraphicsSettings::legacy();
                s.viewDistance = 64;
                s.antiAliasing = aa;
                renderer.setSettings(s);
                draw();
                test(renderer.statistics().drawCalls > 0, "AA mode renders without GL errors");
            }
            s = GraphicsSettings::high();
            s.viewDistance = 64;
            s.depthOfField = Quality::High;
            renderer.setSettings(s);
            draw();
            test(renderer.statistics().postPasses >= 8, "combined effects execute multipass pipeline");
            test(renderer.statistics().shadowResolution >= 1024, "shadow quality allocates actual map");
            s.tessellationBackend = TessellationBackend::Mesh;
            renderer.setSettings(s);
            draw();
            test(!renderer.statistics().hardwareTessellation, "explicit mesh terrain backend renders");
            if (renderer.capabilities().hardwareTessellation) {
                s.tessellationBackend = TessellationBackend::Hardware;
                renderer.setSettings(s);
                draw();
                test(renderer.statistics().hardwareTessellation,
                     "hardware terrain tessellation executes patch path");
            }
            s = GraphicsSettings::legacy();
            s.viewDistance = 64;
            s.shadows = Quality::High;
            renderer.setSettings(s);
            auto shadowFrame = [&](const Camera &eye, float x, float time, bool wind) {
                Environment env;
                env.atmosphere.time = time;
                renderer.begin(eye, env);
                Material caster;
                caster.windStrength = wind ? .08f : 0.f;
                renderer.primitive(Primitive::Box, {{x, 1, 2}, {3, 2, 3}, 0}, caster);
                renderer.end();
                renderer.check();
                return renderer.statistics().drawCalls;
            };
            const auto renderedShadow = shadowFrame(camera, 0, 0, false);
            const auto reusedShadow = shadowFrame(camera, 0, 1, false);
            test(reusedShadow < renderedShadow, "static casters reuse the shadow atlas");
            test(shadowFrame(camera, 1, 1, false) > reusedShadow, "moving a caster redraws shadow cascades");
            auto shiftedCamera = camera;
            shiftedCamera.position.x += .2f;
            test(shadowFrame(shiftedCamera, 1, 1, false) > reusedShadow,
                 "moving the camera redraws shadow cascades");
            const auto windyShadow = shadowFrame(camera, 0, 1, true);
            test(shadowFrame(camera, 0, 2, true) == windyShadow && windyShadow > reusedShadow,
                 "wind animation redraws shadow cascades");
            s.viewDistance=170;
            renderer.setSettings(s);
            auto distantShadow = [&](float offset) {
                Environment env;
                env.sunDirection={0,1,0};
                env.shadowDistance=110.f;
                renderer.begin({{0,3,-8},{0,0,1},66,.08f},env);
                renderer.primitive(Primitive::Box,{{0,1,1},{2,2,2},0});
                renderer.primitive(Primitive::Box,{{offset,1,91},{3,2,3},0});
                renderer.end();
                renderer.check();
                return renderer.statistics().drawCalls;
            };
            const auto everyCascade=distantShadow(0);
            const auto farCascade=distantShadow(3);
            const auto cachedCascades=distantShadow(3);
            test(cachedCascades<farCascade && farCascade<everyCascade,
                 "moving distant casters redraw only affected shadow cascades");
            s = GraphicsSettings::legacy();
            s.viewDistance = 64;
            renderer.setSettings(s);
            auto distanceScene = [&] {
                renderer.begin({{0, 2, -5}, {0, 0, 1}, 70, .08f});
                renderer.primitive(Primitive::Box, {{0, 1, 2}, {2, 2, 2}, 0});
                renderer.primitive(Primitive::Box, {{0, 1, 150}, {2, 2, 2}, 0});
                renderer.end();
                renderer.check();
                return renderer.statistics().triangles;
            };
            auto nearCount = distanceScene();
            s.viewDistance = 256;
            renderer.setSettings(s);
            auto farCount = distanceScene();
            test(farCount > nearCount, "view distance changes submitted scene geometry");
            s = GraphicsSettings::high();
            s.viewDistance = 64;
            s.antiAliasing = AntiAliasing::TAA;
            s.renderScale = .67f;
            renderer.setSettings(s);
            draw();
            draw();
            test(renderer.statistics().renderWidth == 429 && renderer.statistics().outputWidth == 640 &&
                     renderer.statistics().temporalHistoryValid,
                 "temporal upscaling keeps full output resolution and history");
            s = GraphicsSettings::legacy();
            s.viewDistance = 64;
            renderer.setSettings(s);
            renderer.begin(camera);
            Light lamp;
            lamp.position = {0, 4, 0};
            renderer.light(lamp);
            renderer.primitive(Primitive::Box, {{0, 1, 2}, {2, 2, 2}, 0});
            renderer.end();
            renderer.check();
            test(renderer.statistics().localLights == 1, "tiled local lighting submits real light data");
            std::vector<float> hdr(16 * 8 * 3, 2);
            auto environment = renderer.createEnvironment(16, 8, hdr);
            Environment env;
            env.image = environment;
            renderer.begin(camera, env);
            renderer.primitive(Primitive::Box, {{0, 1, 2}, {2, 2, 2}, 0});
            renderer.end();
            renderer.check();
            test(environment.value != 0, "HDR environment prefilter and BRDF lookup render successfully");
            renderer.destroyEnvironment(environment);
            std::string reloadError;
            test(!renderer.reloadMaterialShaders("invalid shader", "invalid shader", reloadError) &&
                     !reloadError.empty(),
                 "shader reload rejects invalid programs transactionally");
            draw();
            auto motionBox = renderer.createMesh(makeBox());
            auto movingFrame = [&](Quality blur, const char *label) {
                auto option = GraphicsSettings::legacy();
                option.viewDistance = 64;
                option.motionBlur = blur;
                renderer.setSettings(option);
                unsigned stillPasses=0;
                for (int frame = 0; frame < 3; frame++) {
                    renderer.begin(camera);
                    Draw object;
                    object.mesh = motionBox;
                    object.objectId = 1234;
                    object.transform = {{frame==2 ? 1.f : -1.f, 1, 2}, {3, 2, 3}, 0};
                    object.material.albedo = {.9f, .15f, .1f, 1};
                    renderer.submit(object);
                    renderer.end();
                    renderer.check();
                    if (frame==1) stillPasses=renderer.statistics().postPasses;
                    if (frame==2)
                        test(renderer.statistics().postPasses==stillPasses+unsigned(blur!=Quality::Off),
                            "Stationary shutter skips one filter while moving models retain it");
                }
                auto file = std::filesystem::temp_directory_path() /
                            (std::string(label) + std::to_string(jsdTestProcessId()) + ".ppm");
                renderer.screenshot(file);
                std::ifstream input(file, std::ios::binary);
                std::string bytes((std::istreambuf_iterator<char>(input)), {});
                std::filesystem::remove(file);
                return bytes;
            };
            auto sharp = movingFrame(Quality::Off, "jsd-sharp-"),
                 blurred = movingFrame(Quality::High, "jsd-blur-");
            test(sharp != blurred, "object motion vectors produce visible motion blur");
            auto overlapCenter = [&](bool nearFirst) {
                auto option = GraphicsSettings::legacy();
                option.viewDistance = 64;
                renderer.setSettings(option);
                renderer.begin({{0, 1, -6}, {0, 0, 1}, 60, .08f});
                auto box = [&](float z, Color color) {
                    Draw draw;
                    draw.mesh = motionBox;
                    draw.transform = {{0, 1, z}, {2, 2, .5f}, 0};
                    draw.material.albedo = color;
                    renderer.submit(draw);
                };
                Color red{.9f, .05f, .05f, 1}, green{.05f, .9f, .05f, 1};
                if (nearFirst) {
                    box(0, red);
                    box(4, green);
                } else {
                    box(4, green);
                    box(0, red);
                }
                renderer.end();
                renderer.check();
                auto file = std::filesystem::temp_directory_path() /
                            ("jsd-overlap-" + std::to_string(jsdTestProcessId()) + ".ppm");
                renderer.screenshot(file);
                std::ifstream input(file, std::ios::binary);
                std::string bytes((std::istreambuf_iterator<char>(input)), {});
                std::filesystem::remove(file);
                int width = 0, height = 0;
                std::istringstream header(bytes);
                std::string magic;
                int range = 0;
                header >> magic >> width >> height >> range;
                size_t offset = size_t(header.tellg()) + 1 + (size_t(height / 2) * width + width / 2) * 3;
                std::array<int, 3> center{};
                if (offset + 2 < bytes.size())
                    center = {uint8_t(bytes[offset]), uint8_t(bytes[offset + 1]), uint8_t(bytes[offset + 2])};
                return center;
            };
            for (bool nearFirst : {true, false}) {
                auto center = overlapCenter(nearFirst);
                test(center[0] > center[1] * 2,
                     "depth prepass keeps the nearest opaque surface regardless of draw order");
            }
            cinematicGraphicsTests(test, renderer);
            autofocusGraphicsTests(test, renderer);
            opticsGraphicsTests(test, renderer);
            minimalGraphicsTests(test,renderer);
            compactSurfaceDepthTests(test,renderer);
            compactLightingTests(test,renderer);
            renderer.destroyMesh(motionBox);
            renderer.destroyTexture(texture);
            test(renderer.textureDimensions(texture) == std::pair{0, 0},
                 "destroyed texture handle is retired");
        }
        std::cout << checks << " checks passed.\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAILED: " << e.what() << '\n';
        return 1;
    }
}
