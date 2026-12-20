#include "surface_damage_tests.hpp"
#include "camera_depth_tests.hpp"
#include "mesh_streaming_tests.hpp"
#include "texture_mip_tests.hpp"
#include "low_beam_tests.hpp"
#include "ambient_plane_tests.hpp"
#include <frontier/platform.hpp>
#include <frontier/renderer.hpp>
#include "../src/streaming_budget.hpp"
#include "../src/dx12/windows_version.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using rf::gfx::dx12::supportsWindowsD3D12;
static_assert(!supportsWindowsD3D12({10,18362,2000}));
static_assert(!supportsWindowsD3D12({10,18363,1349}));
static_assert(supportsWindowsD3D12({10,18363,1350}));
static_assert(!supportsWindowsD3D12({10,19041,{}}));
static_assert(!supportsWindowsD3D12({10,19042,788}));
static_assert(supportsWindowsD3D12({10,19041,789}));
static_assert(supportsWindowsD3D12({10,19042,789}));
static_assert(supportsWindowsD3D12({10,19045,{}}));
static_assert(supportsWindowsD3D12({10,22000,{}}));

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

void textureCopyQueueTest(rf::gfx::Renderer& renderer) {
    using namespace rf::gfx;
    const auto previous=renderer.settings().requested;
    auto settings=GraphicsSettings::minimal();
    settings.textureQuality=TextureQuality::High;
    renderer.setSettings(settings);
    const Camera camera{{0,0,-2},{0,0,1},50.f,.08f};
    renderer.begin(camera);
    renderer.end();
    const auto& memory=renderer.statistics();
    if (detail::streamingBudget(renderer.capabilities().dedicatedVideoMemoryBytes,
        memory.gpuMemoryBudgetBytes,memory.gpuMemoryUsageBytes,0u,0u).copyMipUpload) {
        PreparedMipChain mips;
        for (int edge=512;edge>0;edge/=2) mips.emplace_back(std::size_t(edge)*edge*4u,180);
        const auto texture=renderer.stageTextureMips(512,512,std::move(mips),false,TextureBlocks::None,128);
        const auto coarse=renderer.textureFootprint(texture);
        for (int i=0;i<100;++i) {
            renderer.begin(camera);
            renderer.prepareTexture(texture,512,600.f,TexturePriority::LookAhead);
            renderer.end();
            if (!renderer.statistics().texturePreparedPending) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        require(!renderer.statistics().texturePreparedPending && coarse.readyBytes<coarse.targetBytes,
            "Read-ahead staging should produce a prepared upload and a coarse texture");
        renderer.begin(camera);
        renderer.requestTexture(texture,512,600.f,TexturePriority::LookAhead);
        renderer.end();
        const auto& queued=renderer.statistics();
        require(queued.copyMipUploadBytes>0u && queued.copyMipInFlightTextures==1u &&
            renderer.textureFootprint(texture).readyBytes==coarse.readyBytes,
            "A dedicated queue should upload planned mips while the renderer retains the coarse view");
        renderer.waitForGpu();
        renderer.begin(camera);
        renderer.requestTexture(texture,512,1.f);
        renderer.end();
        const auto full=renderer.textureFootprint(texture);
        require(renderer.statistics().copyMipPublished==1u && full.readyBytes==full.targetBytes,
            "The texture should publish its completed mip chain on the graphics queue");
        renderer.destroyTexture(texture);
        renderer.check();
    }
    renderer.setSettings(previous);
}

void cityRayQueryTest(rf::Platform& platform,rf::gfx::Renderer& renderer) {
    using namespace rf::gfx;
    const auto previous=renderer.settings().requested;
    const auto caps=renderer.capabilities();
    const bool dxr=caps.hardwareRayTracing;
    require(!dxr || (caps.rayTracingTier>=11 && caps.shaderModel>=0x66 && caps.bindlessTextures),
        "Inline DXR requires tier 1.1 and the native bindless renderer");
    require(!platform.offscreen || (!caps.lowLatencyPresentation && !caps.maximumFrameLatency),
        "An offscreen renderer must not wait on a DXGI swap chain");
    auto settings=GraphicsSettings::minimal();
    settings.antiAliasing=AntiAliasing::Off;
    settings.textureQuality=TextureQuality::Ultra;
    settings.shadows=settings.reflections=Quality::High;
    settings.globalIllumination=GlobalIllumination::AmbientProbe;
    settings.renderScale=1.f;
    settings.sharpening=0.f;
    const auto configure=[&](bool shadows,bool reflections) {
        settings.worldRayShadows=shadows;
        settings.worldRayReflections=reflections;
        const auto effective=renderer.setSettings(settings).effective;
        require(effective.worldRayShadows==(dxr && shadows) &&
                effective.worldRayReflections==(dxr && reflections),
            "The renderer must resolve both DXR switches independently for the active adapter");
    };

    // Neither proxy has a raster mesh. The tower is outside the left edge of the
    // camera and the thin, emissive panel should appear only in the glossy road.
    const std::array proxies{
        ReflectionBox{{-8,2,1},{1,1.8f,1},.17f,{.4f,.4f,.4f,1}},
        ReflectionBox{{0,3,6},{2,2,.08f},-.08f,{.9f,.01f,.01f,1},0,{8.f,.01f,.01f,1}}};
    renderer.setReflectionGeometry(proxies);
    const Camera camera{{0,2.4f,-5},rf::normalized(rf::V3{0,-.44f,1}),56.f,.08f};
    Environment env;
    env.sunDirection=rf::normalized(rf::V3{-4,1,0});
    env.sunIntensity=6.f;
    env.ambientIntensity=.15f;
    env.shadowDistance=48.f;
    env.contactShadows=false;
    env.fogDensity=0.f;
    env.useReflectionGeometry=true;
    Material road;
    road.albedo={.42f,.42f,.42f,1};
    road.roughness=.12f;
    road.clearcoat=.8f;
    road.clearcoatRoughness=.08f;
    road.castShadow=false;
    const auto frame=[&](bool shadows,bool reflections,unsigned count,FramePixels* capture=nullptr) {
        renderer.begin(camera,env);
        renderer.primitive(Primitive::Box,{{0,-.5f,4},{24,1,24}},road);
        renderer.primitive(Primitive::Box,{{3,1,3},{1,2,1}},{});
        renderer.end();
        const auto stats=renderer.statistics();
        require(stats.dxrShadows==(dxr && shadows) && stats.dxrReflections==(dxr && reflections),
            "DXR must follow the requested passes, sun, geometry and environment for this frame");
        if (dxr && (shadows || reflections))
            require(stats.dxrInstances==count && stats.dxrBytes>0,
                "The active GPU acceleration structure must contain the current proxy set");
        if (!dxr || !count || (!settings.worldRayShadows && !settings.worldRayReflections))
            require(!stats.dxrInstances && !stats.dxrBytes,"No DXR geometry should remain after removal or fallback");
        require(stats.screenReflectionPasses>=2 && (env.sunIntensity<=0.f || stats.shadowCascades>0),
            "Visible geometry must retain screen reflections and mapped sun shadows alongside DXR");
        if (capture) {
            *capture=renderer.captureRgba();
            require(capture->rgba.size()==std::size_t(platform.width)*platform.height*4u,
                "The native output readback must contain a complete frame");
        }
        platform.present();
        return stats;
    };

    FramePixels lit,shadowed,night,reflected;
    configure(false,false);
    frame(false,false,2,&lit);
    configure(true,false);
    frame(true,false,2,&shadowed);
    configure(true,true);
    const auto resident=frame(true,true,2).dxrBytes;
    for (unsigned i=0;i<5;++i)
        require(frame(true,true,2).dxrBytes==resident,"Static city geometry must stay stable across in-flight frames");
    env.sunIntensity=0.f;
    env.sunDirection={0,-1,0};
    frame(false,true,2);
    configure(false,true);
    env.useReflectionGeometry=false;
    frame(false,false,2,&night);
    env.useReflectionGeometry=true;
    frame(false,true,2,&reflected);
    if (dxr) {
        unsigned darker=0,redder=0;
        for (std::size_t p=0;p<lit.rgba.size();p+=4) {
            darker+=int(lit.rgba[p+1])>int(shadowed.rgba[p+1])+12;
            redder+=int(reflected.rgba[p])>int(night.rgba[p])+15 &&
                int(reflected.rgba[p])>int(reflected.rgba[p+1])+15;
        }
        require(darker>32,"An off-camera tower must cast a visible proxy shadow onto the road");
        require(redder>32,"A proxy-only night sign must add red light to the glossy road");
    }

    configure(false,false);
    frame(false,false,2);

    // Request the native Quality ratio at a standard display size. The tiny
    // test surface is below the driver minimum on some NGX versions.
    const int width=platform.width,height=platform.height;
    if (caps.vendorUpscaling && platform.offscreen) {
        platform.width=1920;
        platform.height=1080;
    }
    settings.antiAliasing=AntiAliasing::TAA;
    settings.upscaler=Upscaler::Temporal;
    settings.renderScale=2.f/3.f;
    env.sunDirection=rf::normalized(rf::V3{-4,1,0});
    env.sunIntensity=6.f;
    configure(true,true);
    for (int i=0;i<3;++i) {
        const auto stats=frame(true,true,2);
        require(stats.dlssActive==caps.vendorUpscaling && stats.renderWidth<stats.outputWidth &&
                (stats.dlssActive || stats.temporalUpscaling),
            "Quality reconstruction should use DLSS when available and temporal reconstruction otherwise");
    }
    platform.width=width;
    platform.height=height;
    settings.antiAliasing=AntiAliasing::Off;
    settings.upscaler=Upscaler::Off;
    settings.renderScale=1.f;
    configure(false,true);
    renderer.setReflectionGeometry(std::span<const ReflectionBox>(proxies).last(1));
    require(!frame(false,true,1).dlssActive,"Native output must stop DLSS after a preset change");
    renderer.setReflectionGeometry({});
    frame(false,false,0);
    renderer.waitForGpu();
    renderer.check();
    renderer.setSettings(previous);
}
}

int main() {
    try {
        rf::Platform platform(true, 320, 180);
        rf::gfx::surfaceDamageGraphicsTests(platform,require);
        auto settings=rf::gfx::GraphicsSettings::minimal();
        settings.renderScale=1.f;
        {
            rf::gfx::RendererStartup options;
            options.cacheShaders=false;
            options.deferOptionalWarmup=true;
            rf::gfx::Renderer deferred(platform,settings,options);
            const auto before=deferred.shaderCacheStatistics().compiled;
            unsigned planned=0;
            struct YieldWarmup {};
            try {
                deferred.warmupDeferredShaders([&](const auto& step) {
                    planned=step.planned;
                    if (step.completed==1) throw YieldWarmup{};
                });
            } catch (const YieldWarmup&) {}
            require(planned>1 && deferred.shaderCacheStatistics().compiled==before+1,
                "Optional Direct3D pipelines can yield after one completed variant");
            unsigned completed=0;
            deferred.warmupDeferredShaders([&](const auto& step) {
                require(step.planned==planned-1,"Native warmup should resume only with unfinished pipelines");
                completed=step.completed;
            });
            require(completed==planned-1 && deferred.shaderCacheStatistics().compiled==before+planned,
                "Resumed native warmup should compile each remaining pipeline once");
        }
        rf::gfx::ShaderBuildProgress startupProgress;
        rf::gfx::RendererStartup startup;
        startup.cacheShaders=false;
        startup.warmup=rf::gfx::ShaderWarmup::Configured;
        startup.progress=[&](const auto& progress) { startupProgress=progress; };
        rf::gfx::Renderer renderer(platform, settings,startup);
        require(platform.graphicsDriver().isDirect3D12(), "Expected an active native Direct3D 12 driver");
        require(renderer.capabilities().nativeDirect3D12 && renderer.capabilities().shaderModel>=0x66,
                "Expected Shader Model 6.6 or higher");
        const auto warmPipelines=renderer.shaderCacheStatistics().compiled;
        require(warmPipelines>=18 && startupProgress.phase=="Graphics ready" &&
                startupProgress.completed==startupProgress.planned && startupProgress.planned==warmPipelines,
                "Expected the driving pipeline set to be ready before rendering");

        rf::gfx::textureMipRevealTest(renderer,require);
        rf::gfx::packedBc7UploadTest(renderer,require);
        rf::gfx::textureReadAheadTest(renderer,require);
        textureCopyQueueTest(renderer);

        renderer.begin({{0,0,-4}, {0,0,1}, 60.f, .08f, std::nullopt});
        rf::gfx::Material material;
        material.albedo={1.f,.06f,.01f,1.f};
        material.emissive={1.f,.04f,0.f,1.f};
        renderer.primitive(rf::gfx::Primitive::Box, {}, material);
        renderer.rect(0,0,1280,720,{0,1,0,1});
        renderer.render();
        require(renderer.shaderCacheStatistics().compiled==warmPipelines,
                "The first opaque scene draw should reuse its startup pipeline");
        renderer.waitForGpu();
        const auto scene=renderer.captureRgba();
        require(scene.width==320 && scene.height==180 && scene.rgba.size()==320u*180u*4u,
                "Expected full-resolution scene readback");
        const auto center=(std::size_t(90)*320+160)*4;
        require(scene.rgba[center]>scene.rgba[center+1]+24, "Expected the emissive mesh before the UI pass");

        renderer.end();
        const auto combined=renderer.captureRgba();
        require(combined.rgba.size()==scene.rgba.size(), "Composited readback size changed");
        require(combined.rgba[center+1]>200 && combined.rgba[center]<40,
                "Expected the UI overlay after the scene pass");
        platform.present();

        auto profiling=settings;
        profiling.gpuProfiling=true;
        require(renderer.setSettings(profiling).effective.gpuProfiling,
                "Direct3D 12 timestamp profiling is available in effective settings");
        std::uint64_t measuredFrame=0;
        for (int frame=0;frame<4;++frame) {
            renderer.begin({{0,0,-4},{0,0,1},60.f,.08f,std::nullopt});
            renderer.primitive(rf::gfx::Primitive::Box,{},material);
            renderer.end();
            const auto stats=renderer.statistics();
            require(stats.frameId>measuredFrame && stats.gpuTimingFrameId<stats.frameId,
                    "GPU timestamps must describe a submitted frame");
            measuredFrame=stats.frameId;
            platform.present();
        }
        renderer.waitForGpu();
        const auto timed=renderer.statistics();
        const auto passes=timed.gpuUploadMilliseconds+timed.shadowMilliseconds+timed.volumetricMilliseconds+
            timed.geometryMilliseconds+timed.reflectionMilliseconds+timed.transparentMilliseconds+timed.postMilliseconds;
        require(timed.gpuTimingFrameId==measuredFrame && timed.gpuMilliseconds>0.0 &&
                std::abs(timed.gpuMilliseconds-passes)<.001 &&
                timed.particleMilliseconds>=0.0 && timed.particleMilliseconds<=timed.transparentMilliseconds,
                "Fence-complete timestamps describe the measured scene and its passes");

        settings.shadows=rf::gfx::Quality::Low;
        renderer.setSettings(settings);
        const auto shadowPipelines=renderer.shaderCacheStatistics().compiled;
        require(shadowPipelines>warmPipelines,"Expected newly enabled shadows to prepare their pipelines immediately");
        const auto box=renderer.createMesh(rf::gfx::makeBox());
        rf::gfx::Environment sunlight;
        sunlight.sunDirection={0,0,-1};
        sunlight.sunIntensity=3.f;
        sunlight.ambientIntensity=.04f;
        sunlight.fogDensity=0.f;
        sunlight.shadowDistance=28.f;

        const auto renderReceiver=[&](bool withCaster,unsigned cascades=1u) {
            renderer.begin({{0,0,-4},{0,0,1},60.f,.08f,std::nullopt},sunlight);
            rf::gfx::Material receiver;
            receiver.castShadow=false;
            renderer.submit({box,{},receiver});

            rf::gfx::Material cutout;
            cutout.albedo={0,1,0,0};
            cutout.emissive={0,1,0,1};
            cutout.alphaMode=rf::gfx::AlphaMode::Mask;
            cutout.castShadow=false;
            renderer.submit({box,{{0,0,-1.7f}},cutout});

            rf::gfx::Draw caster{box,{{0,0,-1.7f}},{}};
            caster.drawInCamera=false;
            caster.material.castShadow=withCaster;
            caster.material.emissive={0,1,0,1};
            renderer.submit(caster);
            renderer.primitive(rf::gfx::Primitive::Box,{{-200,0,-4}},receiver);

            renderer.render();
            const auto stats=renderer.statistics();
            require(stats.sceneDraws==2 && stats.culledDraws==2,
                "Only camera-visible draws should enter the color pass");
            require(stats.shadowCascades==(withCaster?cascades:0u),
                "Only frames with shadow casters should execute the shadow pass");
            renderer.waitForGpu();
            const auto image=renderer.captureRgba();
            require(image.rgba.size()==320u*180u*4u,"Expected complete lighting test readback");
            const int red=image.rgba[center],green=image.rgba[center+1];
            require(green<red+12,"The alpha cutout or shadow-only draw wrote visible color");
            renderer.end();
            platform.present();
            return red;
        };
        const int lit=renderReceiver(false);
        const int shaded=renderReceiver(true);
        require(lit>shaded+16,"An off-camera opaque caster must still shadow a visible receiver");
        require(renderer.shaderCacheStatistics().compiled==shadowPipelines,
                "First shadow draw must reuse the pipelines prepared with the settings");

        auto splitSettings=settings;
        splitSettings.shadows=rf::gfx::Quality::High;
        renderer.setSettings(splitSettings);
        sunlight.shadowDistance=150.f;
        const int splitLit=renderReceiver(false,2);
        const int splitShaded=renderReceiver(true,2);
        require(splitLit>splitShaded+16,
                "The near cascade should retain contact between a lit receiver and its caster");
        const auto distantReceiver=[&](bool withCaster) {
            rf::gfx::Camera distantCamera{{0,0,-4},{0,0,1},60.f,.08f};
            distantCamera.farPlane=220.f;
            renderer.begin(distantCamera,sunlight);
            rf::gfx::Material receiver;
            receiver.castShadow=false;
            renderer.submit({box,{{0,0,165},{16,16,12}},receiver});
            rf::gfx::Draw caster{box,{{0,0,145},{16,16,12}},{}};
            caster.drawInCamera=false;
            caster.material.castShadow=withCaster;
            renderer.submit(caster);
            renderer.render();
            const auto stats=renderer.statistics();
            require(stats.shadowCascades==(withCaster?1u:0u) &&
                    stats.shadowResolution==(withCaster?1024u:0u),
                    "A distant caster should only activate the lower-resolution far cascade");
            renderer.waitForGpu();
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return int(image.rgba[center]);
        };
        const int farLit=distantReceiver(false);
        const int farShaded=distantReceiver(true);
        require(farLit>farShaded+16,
                "Distant receivers should remain shadowed when the near cascade is empty");
        sunlight.shadowDistance=28.f;
        renderer.setSettings(settings);

        // The small block does not enter the sun atlas. Any extra shading on
        // its left is from the camera-depth contact pass.
        const auto contactFrame=[&](rf::gfx::Quality quality) {
            auto contactSettings=settings;
            contactSettings.shadows=quality;
            renderer.setSettings(contactSettings);
            auto sceneLight=sunlight;
            sceneLight.sunDirection={.78f,.62f,.02f};
            renderer.begin({{0,1.7f,-3.3f},{0,-.32f,1},56.f,.08f},sceneLight);
            rf::gfx::Material ground;
            ground.albedo={.46f,.46f,.46f,1};
            ground.castShadow=false;
            renderer.submit({box,{{0,-.035f,0},{6,.07f,5}},ground});
            rf::gfx::Material block=ground;
            block.albedo={.09f,.09f,.09f,1};
            renderer.submit({box,{{0,.114f,0},{.22f,.228f,.62f}},block});
            renderer.render();
            const auto stats=renderer.statistics();
            require(stats.shadowCascades==0 && stats.opaqueDepthPrepass==(quality==rf::gfx::Quality::High),
                "Camera depth is available for contacts independently of the sun atlas");
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return image;
        };
        const auto withoutContact=contactFrame(rf::gfx::Quality::Low);
        const auto withContact=contactFrame(rf::gfx::Quality::High);
        unsigned contactPixels=0;
        for (std::size_t p=0;p<withContact.rgba.size();p+=4)
            contactPixels+=int(withoutContact.rgba[p])-int(withContact.rgba[p])>7?1u:0u;
        require(contactPixels>8,"Camera-depth contacts shade the road immediately next to the block");
        renderer.setSettings(settings);

        const auto reflectionFrame=[&](rf::gfx::Quality quality,bool board,bool contactDepth=false,bool ao=false) {
            auto reflectionSettings=rf::gfx::GraphicsSettings::minimal();
            reflectionSettings.renderScale=1.f;
            reflectionSettings.globalIllumination=rf::gfx::GlobalIllumination::AmbientProbe;
            reflectionSettings.reflections=quality;
            reflectionSettings.ambientOcclusion=ao?rf::gfx::Quality::High:rf::gfx::Quality::Off;
            if (contactDepth) reflectionSettings.shadows=rf::gfx::Quality::High;
            renderer.setSettings(reflectionSettings);
            const auto preparedPipelines=renderer.shaderCacheStatistics().compiled;
            rf::gfx::Environment studio;
            studio.sunIntensity=studio.fogDensity=0.f;
            studio.ambientIntensity=1.f;
            studio.skyColor=studio.groundColor={.10f,.10f,.10f,1.f};
            renderer.begin({{0,1.7f,-4},{0,-.23f,1},56.f,.08f},studio);
            if (contactDepth) {
                // A visible light whose short reach ends in free space requests
                // contact depth without illuminating either test surface.
                rf::gfx::Light lamp{{0.f,1.58f,-3.5f},.23f};
                lamp.contactShadowReach=.12f;
                renderer.light(lamp);
            }
            rf::gfx::Material floor;
            floor.albedo={.24f,.24f,.24f,1.f};
            floor.metallic=.8f;
            floor.roughness=.14f;
            renderer.submit({box,{{0,-.04f,1.5f},{8,.08f,15}},floor});
            if (board) {
                rf::gfx::Material emitter;
                emitter.albedo={0,0,0,1};
                emitter.roughness=1.f;
                emitter.emissive={3.5f,.025f,.010f,1.f};
                renderer.submit({box,{{0,1,3},{1.6f,1.64f,.16f}},emitter});
            }
            renderer.render();
            require(renderer.shaderCacheStatistics().compiled==preparedPipelines,
                    "First reflection draw must reuse the pipelines prepared with the settings");
            const auto stats=renderer.statistics();
            const bool enabled=quality!=rf::gfx::Quality::Off;
            require(stats.screenReflectionPasses==(enabled?2u:0u) &&
                stats.sceneColorAttachments==(enabled?2u:1u),
                "Only reflection-enabled Direct3D frames allocate the opaque reflection attachment and trace/composite");
            require(stats.opaqueDepthPrepass==contactDepth,
                "Only camera-depth consumers during opaque shading should force a depth prepass");
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return image;
        };
        const auto noReflection=reflectionFrame(rf::gfx::Quality::Off,true);
        const auto basePasses=renderer.statistics().postPasses;
        const auto aoOnly=reflectionFrame(rf::gfx::Quality::Off,true,false,true);
        require(renderer.statistics().postPasses==basePasses+2u,"AO requires a trace and a composite");
        const auto both=reflectionFrame(rf::gfx::Quality::High,true,false,true);
        require(renderer.statistics().postPasses==basePasses+3u && both.rgba!=aoOnly.rgba,
            "Reflections and AO must share the final composite and retain reflection energy");
        const auto withReflection=reflectionFrame(rf::gfx::Quality::High,true);
        const auto prepassReflection=reflectionFrame(rf::gfx::Quality::High,true,true);
        require(withReflection.rgba==prepassReflection.rgba,
            "Opaque depth written in the reflection draw should match a separate camera-depth pass");
        unsigned reflectedPixels=0;
        for (int y=95;y<130;++y) for (int x=125;x<195;++x) {
            const auto p=(std::size_t(y)*withReflection.width+x)*4u;
            reflectedPixels+=int(withReflection.rgba[p])-int(noReflection.rgba[p])>12 &&
                int(withReflection.rgba[p])-int(withReflection.rgba[p+1])>15;
        }
        require(reflectedPixels>16,"Glossy pavement reflects the visible red sign below its direct image");
        const auto missingBoard=reflectionFrame(rf::gfx::Quality::High,false);
        const auto fallbackOnly=reflectionFrame(rf::gfx::Quality::Off,false);
        require(missingBoard.rgba==fallbackOnly.rgba,"Rays missing opaque geometry leave the environment reflection intact");

        auto temporalSettings=rf::gfx::GraphicsSettings::minimal();
        temporalSettings.renderScale=.5f;
        temporalSettings.upscaler=rf::gfx::Upscaler::Temporal;
        renderer.setSettings(temporalSettings);
        rf::gfx::Environment darkness;
        darkness.sunIntensity=darkness.ambientIntensity=darkness.fogDensity=0.f;
        darkness.skyColor=darkness.groundColor={0,0,0,1};
        darkness.contactShadows=false;
        const auto movingLamp=[&](float x,unsigned attachments,bool contactDepth,
                                  unsigned renderWidth=160u,bool upscaled=true,bool spatial=false) {
            renderer.begin({{0,0,-5},{0,0,1},60.f,.08f,std::nullopt},darkness);
            rf::gfx::Material emitter;
            emitter.albedo={0,0,0,1};
            emitter.emissive={4.f,0.f,0.f,1.f};
            renderer.submit({box,{{x,0,0}},emitter,77});
            renderer.render();
            const auto stats=renderer.statistics();
            require(stats.temporalUpscaling==upscaled && stats.temporalHistoryValid && stats.spatialUpscaling==spatial &&
                stats.opaqueDepthPrepass==contactDepth && stats.sceneColorAttachments==attachments &&
                stats.renderWidth==renderWidth && stats.outputWidth==320,
                "Direct3D temporal HDR resolves with the selected scene scale and upscaler");
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return image;
        };
        const auto brightX=[](const rf::gfx::FramePixels& image) {
            int sum=0,count=0;
            for (int x=0;x<image.width;++x) {
                const auto p=(std::size_t(image.height/2)*image.width+x)*4u;
                if (image.rgba[p]>140 && image.rgba[p]>image.rgba[p+1]+24) {
                    sum+=x;
                    ++count;
                }
            }
            return count?sum/count:-1;
        };
        const int before=brightX(movingLamp(-1.35f,2u,false));
        const auto nextFrame=movingLamp(1.35f,2u,false);
        const int after=brightX(nextFrame);
        require(before>=0 && after>=0 && std::abs(after-before)>40,
            "The half-resolution emitter moves between reconstructed frames");
        const auto disoccluded=(std::size_t(nextFrame.height/2)*nextFrame.width+before)*4u;
        require(nextFrame.rgba[disoccluded]<12, "Temporal history rejects disoccluded Direct3D pixels");
        temporalSettings.reflections=rf::gfx::Quality::High;
        renderer.setSettings(temporalSettings);
        movingLamp(0.f,3u,false);
        temporalSettings.shadows=rf::gfx::Quality::High;
        darkness.contactShadows=true;
        renderer.setSettings(temporalSettings);
        movingLamp(0.f,3u,false); // Unlit scene does not need contact depth.
        darkness.sunIntensity=.5f;
        movingLamp(0.f,2u,true);
        temporalSettings.renderScale=.75f;
        renderer.setSettings(temporalSettings);
        require(renderer.statistics().temporalHistoryValid,
            "Changing only the internal scale retains display-sized temporal history");
        movingLamp(0.f,2u,true,240);
        darkness.sunIntensity=0.f;
        darkness.contactShadows=false;
        temporalSettings.reflections=temporalSettings.shadows=rf::gfx::Quality::Off;
        temporalSettings.antiAliasing=rf::gfx::AntiAliasing::TAA;
        temporalSettings.upscaler=rf::gfx::Upscaler::Off;
        temporalSettings.renderScale=1.f;
        renderer.setSettings(temporalSettings);
        const int nativeBefore=brightX(movingLamp(-1.35f,2u,false,320,false));
        const auto nativeFrame=movingLamp(1.35f,2u,false,320,false);
        require(nativeBefore>=0,"The native-resolution test needs a visible emitter");
        const auto nativeDisoccluded=(std::size_t(nativeFrame.height/2)*nativeFrame.width+nativeBefore)*4u;
        require(nativeFrame.rgba[nativeDisoccluded]<12,"Native-resolution temporal history rejects disocclusions");
        temporalSettings.renderScale=1.5f;
        renderer.setSettings(temporalSettings);
        movingLamp(0.f,2u,false,480,false);
        temporalSettings.renderScale=.5f;
        temporalSettings.upscaler=rf::gfx::Upscaler::Spatial;
        renderer.setSettings(temporalSettings);
        movingLamp(0.f,2u,false,160,false,true);

        rf::gfx::Environment skyline;
        skyline.atmosphere.enabled=true;
        skyline.atmosphere.clouds=rf::gfx::Quality::Off;
        skyline.sunIntensity=0.f;
        skyline.skyColor={.025f,.045f,.09f,1.f};
        skyline.fogDensity=0.f;
        skyline.stars.intensity=.7f;
        const auto renderSky=[&](float altitude,bool stars) {
            skyline.sunDirection={0.f,altitude,-1.f};
            skyline.stars.enabled=stars;
            renderer.begin({{0,0,0},{.04f,.45f,1.f},66.f,.08f,std::nullopt},skyline);
            renderer.render();
            renderer.waitForGpu();
            auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return image.rgba;
        };
        for (const bool maximum:{false,true}) {
            auto nightPreset=maximum?rf::gfx::GraphicsSettings::max():rf::gfx::GraphicsSettings::high();
            nightPreset.renderScale=maximum?2.f:1.f;
            nightPreset.toneMapper=maximum?rf::gfx::ToneMapper::Filmic:rf::gfx::ToneMapper::ACES;
            nightPreset.bloom=maximum?rf::gfx::Quality::Ultra:rf::gfx::Quality::High;
            renderer.setSettings(nightPreset);
            const auto dayWithStars=renderSky(.75f,true);
            const auto dayWithoutStars=renderSky(.75f,false);
            require(dayWithStars==dayWithoutStars,"Daylight should hide the procedural stars");
            const auto stars=renderSky(-.9f,true);
            const auto sky=renderSky(-.9f,false);
            unsigned starPixels=0;
            for (std::size_t i=0;i<stars.size();i+=4)
                starPixels+=stars[i+2]>sky[i+2]+3;
            require(starPixels>0 && starPixels<stars.size()/100,
                "The night sky should retain a sparse, faint star field");
        }

        const auto fogLuminance=[&](float altitude) {
            auto nightFog=skyline;
            nightFog.sunDirection={0.f,altitude,-1.f};
            nightFog.aerial={.24f,0.f,40.f,{.8f,.89f,1.f,1.f},.20f};
            renderer.begin({{0,0,-4},{0,0,1},60.f,.08f,std::nullopt},nightFog);
            rf::gfx::Material wall;
            wall.albedo={.14f,.15f,.17f,1.f};
            renderer.submit({box,{{0,0,5}},wall});
            renderer.render();
            renderer.waitForGpu();
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return int(image.rgba[center+1]);
        };
        require(fogLuminance(.75f)>fogLuminance(-.9f)+45,
            "Night mist should preserve silhouettes instead of filling the scene with daylight airlight");

        auto clarity=rf::gfx::GraphicsSettings::max();
        clarity.renderScale=2.f;
        clarity.toneMapper=rf::gfx::ToneMapper::Filmic;
        clarity.exposureCompensation=0.f;
        clarity.vignette=0.f;
        clarity.bloom=rf::gfx::Quality::Off;
        renderer.setSettings(clarity);
        const auto renderNeutral=[&](rf::gfx::Environment environment,rf::V3 position) {
            renderer.begin({{0,0,-4},{0,0,1},60.f,.08f,std::nullopt},environment);
            rf::gfx::Material material;
            material.albedo={0,0,0,1};
            material.emissive={.1f,.1f,.1f,1};
            renderer.submit({box,{position},material});
            renderer.render();
            renderer.waitForGpu();
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return int(image.rgba[center+1]);
        };
        rf::gfx::Environment neutral;
        neutral.sunIntensity=neutral.ambientIntensity=neutral.fogDensity=0.f;
        const int gray=renderNeutral(neutral,{});
        require(gray>=73 && gray<=81,"Linear Filmic midtones should receive one display transfer");
        neutral.aerial={.006f,0.f,48.f,{.75f,.75f,.75f,1.f},0.f};
        const rf::V3 distant{0,0,16.f};
        const int authored=renderNeutral(neutral,distant);
        require(authored>gray+10,"Explicit atmospheric extinction should still scatter light");
        neutral.fogDensity=.85f;
        require(authored==renderNeutral(neutral,distant),
            "Legacy haze should not override the authored atmospheric density");

        auto lensSettings=rf::gfx::GraphicsSettings::minimal();
        lensSettings.renderScale=1.f;
        lensSettings.antiAliasing=rf::gfx::AntiAliasing::Off;
        lensSettings.bloom=lensSettings.shadows=lensSettings.reflections=rf::gfx::Quality::Off;
        lensSettings.maximumBlur=10.f;
        rf::gfx::Camera focusCamera{{0,0,-4},{0,0,1},60.f,.08f,std::nullopt};
        rf::gfx::CameraOptics lens;
        lens.fNumber=.15f;
        lens.focalLengthMetres=.05f;
        lens.sensorHeightMetres=.036f;
        lens.focusDistanceMetres=3.97f;
        focusCamera.optics=lens;
        neutral.aerial={};
        neutral.fogDensity=0.f;
        const auto captureFocus=[&](rf::gfx::Quality quality) {
            lensSettings.depthOfField=quality;
            renderer.setSettings(lensSettings);
            renderer.begin(focusCamera,neutral);
            rf::gfx::Material emit;
            emit.albedo={0,0,0,1};
            emit.emissive={0,2,0,1};
            renderer.primitive(rf::gfx::Primitive::Box,{{.70f,0,0},{.40f,1.10f,.06f}},emit);
            emit.emissive={2,2,2,1};
            for (float x=-.8f;x> -4.5f;x-=.53f)
                renderer.primitive(rf::gfx::Primitive::Box,{{x,0,7.f},{.20f,3.8f,.08f}},emit);
            renderer.render();
            require(!renderer.statistics().opaqueDepthPrepass,"Lens-only rendering should reuse camera depth");
            renderer.waitForGpu();
            const auto pixels=renderer.captureRgba();
            renderer.end();
            platform.present();
            return pixels;
        };
        const auto sharpFocus=captureFocus(rf::gfx::Quality::Off);
        const auto blurredFocus=captureFocus(rf::gfx::Quality::High);
        unsigned blurredPixels=0, sharpSubject=0;
        for (int y=0;y<sharpFocus.height;++y) for (int x=0;x<sharpFocus.width;++x) {
            const auto at=(std::size_t(y)*sharpFocus.width+x)*4;
            if (x>sharpFocus.width/2 && std::abs(int(sharpFocus.rgba[at])-int(blurredFocus.rgba[at]))>8)
                ++blurredPixels;
            if (sharpFocus.rgba[at+1]>140 && sharpFocus.rgba[at+1]>sharpFocus.rgba[at]+40 &&
                std::abs(int(sharpFocus.rgba[at+1])-int(blurredFocus.rgba[at+1]))<=3)
                ++sharpSubject;
        }
        require(blurredPixels>100 && sharpSubject>200,"Thin-lens focus should soften the distant scene and keep the subject sharp");

        auto shutterSettings=lensSettings;
        shutterSettings.depthOfField=rf::gfx::Quality::Off;
        shutterSettings.motionBlurStrength=1.f;
        neutral.deltaSeconds=1.f/60.f;
        auto shutterCamera=focusCamera;
        shutterCamera.optics.reset();
        const auto driveShutter=[&](rf::gfx::Quality quality,bool contactPrepass) {
            shutterSettings.motionBlur=quality;
            shutterSettings.shadows=contactPrepass?rf::gfx::Quality::High:rf::gfx::Quality::Off;
            neutral.contactShadows=contactPrepass;
            neutral.sunIntensity=contactPrepass?.25f:0.f;
            renderer.setSettings(shutterSettings);
            renderer.resetHistory();
            rf::gfx::FramePixels image;
            unsigned stillPasses=0;
            for (float movement : {-.64f,-.64f,.17f}) {
                renderer.begin(shutterCamera,neutral);
                for (int stripe=-7;stripe<=7;++stripe) {
                    rf::gfx::Material emit;
                    emit.albedo={0,0,0,1};
                    emit.emissive=stripe%2?rf::Color{.85f,.85f,.85f,1}:rf::Color{.10f,.10f,.10f,1};
                    renderer.submit({box,{{movement+float(stripe)*.24f,0.f,.2f},{.24f,1.3f,.1f}},emit,
                        std::uint64_t(stripe+20)});
                }
                rf::gfx::Material subject;
                subject.albedo={0,0,0,1};
                subject.emissive={0,1.3f,0,1};
                renderer.submit({box,{{0,0,-1.f},{.5f,.5f,.1f}},subject,60});
                renderer.render();
                if (movement<0.f) stillPasses=renderer.statistics().postPasses;
                if (movement>0.f) {
                    require(renderer.statistics().postPasses==stillPasses+unsigned(quality!=rf::gfx::Quality::Off),
                        "Native shutter must skip only the stationary filter");
                    renderer.waitForGpu();
                    image=renderer.captureRgba();
                }
                renderer.end();
                platform.present();
            }
            require(!renderer.statistics().temporalHistoryValid &&
                renderer.statistics().opaqueDepthPrepass==contactPrepass,
                "Motion blur must reuse the opaque attachment or prepass without enabling TAA");
            return image;
        };
        for (const bool contactPrepass : {false,true}) {
            const auto open=driveShutter(rf::gfx::Quality::High,contactPrepass);
            const auto sharp=driveShutter(rf::gfx::Quality::Off,contactPrepass);
            unsigned changed=0;
            for (std::size_t channel=0;channel<open.rgba.size();channel+=4)
                changed+=std::abs(int(open.rgba[channel])-int(sharp.rgba[channel]))>5;
            require(changed>100 && open.rgba[center+1]==sharp.rgba[center+1],
                "Native motion blur must smooth moving detail while preserving the stationary foreground");
        }

        auto bloomSettings=settings;
        bloomSettings.shadows=rf::gfx::Quality::Off;
        bloomSettings.renderScale=1.f;
        bloomSettings.antiAliasing=rf::gfx::AntiAliasing::Off;
        bloomSettings.bloomThreshold=1.f;
        bloomSettings.bloomStrength=.36f;
        bloomSettings.sharpening=0.f;
        rf::gfx::Environment black;
        black.sunIntensity=black.ambientIntensity=black.fogDensity=0.f;
        black.skyColor=black.groundColor={0,0,0,1};
        const auto renderEmitter=[&](rf::gfx::Quality quality,float energy,float exposure=0.f) {
            bloomSettings.bloom=quality;
            bloomSettings.exposureCompensation=exposure;
            renderer.setSettings(bloomSettings);
            renderer.begin({{0,0,-4},{0,0,1},60.f,.08f,std::nullopt},black);
            rf::gfx::Material emitter;
            emitter.albedo={0,0,0,1};
            emitter.emissive={energy,.06f*energy,.02f*energy,1};
            renderer.submit({box,{{0,0,0},{.09f,.09f,.09f}},emitter});
            renderer.render();
            require(renderer.statistics().bloomPasses==(quality==rf::gfx::Quality::Off?0u:2u),
                "Bloom should run HDR extraction and blur only when enabled");
            renderer.waitForGpu();
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return image.rgba;
        };
        require(renderEmitter(rf::gfx::Quality::Ultra,.2f)==renderEmitter(rf::gfx::Quality::Off,.2f),
            "Sub-threshold emitters should retain their original color and produce no halo");
        require(renderEmitter(rf::gfx::Quality::Ultra,.2f,4.f)!=renderEmitter(rf::gfx::Quality::Off,.2f,4.f),
            "Bloom threshold should use the exposed brightness of a saturated emitter");
        const auto isolated=renderEmitter(rf::gfx::Quality::Off,24.f);
        const auto bloom=renderEmitter(rf::gfx::Quality::Ultra,24.f);
        unsigned haloPixels=0;
        for (int dy=-8;dy<=8;++dy) for (int dx=-8;dx<=8;++dx) {
            if (std::abs(dx)<=2 && std::abs(dy)<=2) continue;
            const auto at=(std::size_t(90+dy)*320+std::size_t(160+dx))*4;
            if (bloom[at]>isolated[at]+4 && bloom[at]>bloom[at+1]+4) ++haloPixels;
        }
        require(haloPixels>=12 && bloom[center]==isolated[center],
            "Above-threshold bloom should spread the HDR emitter color and preserve its resolved core");
        auto fogSettings=bloomSettings;
        fogSettings.bloom=rf::gfx::Quality::Off;
        fogSettings.volumetricFog=rf::gfx::Quality::Medium;
        renderer.setSettings(fogSettings);
        const auto renderFog=[&](bool withLight) {
            renderer.begin({{0,0,0},{0,0,1},60.f,.08f,std::nullopt},black);
            rf::gfx::FogVolume mist;
            mist.position={0,0,7};
            mist.halfExtent={2.f,2.f,5.f};
            mist.density=.19f;
            mist.albedo={.8f,.8f,.8f,1.f};
            renderer.fogVolume(mist);
            if (withLight) {
                rf::gfx::Light beam;
                beam.position={0.f,0.f,.5f};
                beam.color={1,0,0,1};
                beam.radius=23.f;
                beam.intensity=70.f;
                beam.type=rf::gfx::LightType::Spot;
                beam.direction={0,0,1};
                renderer.light(beam);
            }
            renderer.render();
            require(renderer.statistics().froxelCells>0 && renderer.statistics().fogVolumes==1,
                "Bounded mist must feed the integrated froxel pass");
            const auto image=renderer.captureRgba();
            renderer.end();
            platform.present();
            return std::array{image.rgba[center],image.rgba[center+1]};
        };
        const auto darkFog=renderFog(false);
        const auto litFog=renderFog(true);
        require(litFog[0]>darkFog[0]+15 && litFog[0]>litFog[1]+15,
            "A local spot light must scatter its color through froxel mist");

        renderer.destroyMesh(box);
        cityRayQueryTest(platform,renderer);
        rf::gfx::meshStreamingBudgetTests(renderer,require);
        rf::gfx::lowBeamGraphicsTests(renderer,require);
        rf::gfx::ambientPlaneGraphicsTests(renderer,require);
        rf::gfx::cameraDepthGraphicsTests(renderer,require);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Direct3D 12 render test failed: " << error.what() << '\n';
        return 1;
    }
}
