#pragma once

#include <frontier/renderer.hpp>
#include "camera_depth_tests.hpp"
#include <cmath>
#include <utility>

// Use deterministic lighting and reset histories between captures. Exercise
// the full material path without relying on an SSR hit or a sky panorama.
template<class Check>
void pavementFilmGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto original=renderer.settings().requested;
    auto mode=GraphicsSettings::legacy();
    mode.textureQuality=TextureQuality::Ultra;
    mode.reflections=Quality::Ultra;
    mode.shadows=mode.ambientOcclusion=mode.motionBlur=mode.bloom=mode.depthOfField=Quality::Off;
    mode.globalIllumination=GlobalIllumination::Off;
    mode.antiAliasing=AntiAliasing::Off;
    mode.autoExposure=mode.stochasticLighting=false;
    renderer.setSettings(mode);
    const auto show=[&](float wet,float rain,float seconds) {
        Environment night;
        night.skyColor=night.groundColor={0,0,0,1};
        night.sunIntensity=night.ambientIntensity=night.fogDensity=0.f;
        night.rainIntensity=rain;
        night.atmosphere.time=seconds;
        renderer.resetHistory();
        renderer.begin({{0,1.3f,-3},{0,-.17f,1},60.f,.08f},night);
        Material pavement;
        pavement.albedo={.17f,.17f,.17f,1};
        pavement.roughness=.81f;
        pavement.wetness=wet;
        pavement.surfaceWaterFilm=true;
        pavement.clearcoat=.32f*wet;
        pavement.clearcoatRoughness=.23f;
        renderer.primitive(Primitive::Box,{{0,-.15f,6},{25,.3f,24}},pavement);
        renderer.light(pointLightLumens({0,2.6f,6},820.f,16.f,{1.f,.56f,.29f,1}));
        renderer.end();
        renderer.check();
        return renderer.captureRgba();
    };
    const auto bare=show(0.f,0.f,0.f),wet=show(.88f,0.f,0.f);
    const auto calm=show(.88f,0.f,.17f),rain=show(.88f,.95f,0.f),falling=show(.88f,.95f,.17f);
    unsigned bright=0,dark=0,stableChanges=0,rainChanges=0;
    for (std::size_t i=0;i<wet.rgba.size();i+=4u) {
        bright+=wet.rgba[i]>bare.rgba[i]+6 && wet.rgba[i]>wet.rgba[i+2]+4;
        dark+=bare.rgba[i]>wet.rgba[i]+2;
        stableChanges+=std::abs(int(wet.rgba[i])-int(calm.rgba[i]))>2;
        rainChanges+=std::abs(int(rain.rgba[i])-int(falling.rgba[i]))>2;
    }
    check(bright>8 && dark>16,"Ultra wet pavement preserves lamp color and absorbs light outside the reflection");
    check(stableChanges<=2 && rainChanges>stableChanges+6,
        "Ultra water remains stable without rain and responds to moving rain impacts");
    renderer.setSettings(original);
}

template<class Check>
void sceneEffectsGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    rf::gfx::cameraDepthGraphicsTests(renderer,check);
    pavementFilmGraphicsTests(renderer,check);
    using namespace rf;
    using namespace rf::gfx;
    const auto original=renderer.settings().requested;
    auto settings=GraphicsSettings::legacy();
    settings.antiAliasing=AntiAliasing::Off;
    settings.shadows=Quality::Off;
    settings.globalIllumination=GlobalIllumination::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.reflections=Quality::Medium;
    settings.autoExposure=false;
    renderer.setSettings(settings);
    Environment environment;
    environment.sunIntensity=environment.ambientIntensity=environment.fogDensity=0.f;
    environment.skyColor=environment.groundColor={0,0,0,1};
    const Camera camera{{0,2,-5},{0,-.18f,1},58,.08f};
    const auto mesh=renderer.createMesh(makeBox());

    Material water;
    water.albedo={.09f,.09f,.11f,1};
    water.planarReflection=true;
    water.roughness=.1f;
    water.clearcoat=.25f;
    Material wall;
    wall.emissive={8,0,0,1};
    Material underwater;
    underwater.emissive={0,8,0,1};
    const auto reflected=[&](bool enabled) {
        environment.reflectionPlaneHeight=enabled?std::optional(0.f):std::nullopt;
        renderer.resetHistory();
        renderer.begin(camera,environment);
        renderer.submit({mesh,{{0,-.015f,6},{24,.03f,22}},water,21});
        Draw tower{mesh,{{0,7.3f,9},{7,2.f,.26f}},wall,22};
        tower.drawInCamera=false;
        renderer.submit(tower);
        renderer.submit({mesh,{{0,-.41f,4},{24,.22f,28}},underwater,23});
        renderer.end();
        renderer.check();
        const auto image=renderer.captureRgba();
        unsigned red=0,green=0;
        for (std::size_t i=std::size_t(image.height/2)*image.width*4;i<image.rgba.size();i+=4) {
            red+=image.rgba[i]>image.rgba[i+1]+26 && image.rgba[i]>image.rgba[i+2]+26;
            green+=image.rgba[i+1]>image.rgba[i]+26 && image.rgba[i+1]>image.rgba[i+2]+26;
        }
        return std::pair{red,green};
    };
    const auto fallback=reflected(false);
    const auto mirror=reflected(true);
    check(renderer.statistics().planarReflectionCaptures==1 && renderer.statistics().culledDraws>=1 &&
        mirror.first>fallback.first*2+30,
        "the first planar capture reflects geometry above the main view");
    check(mirror.second<=fallback.second+4,"the planar camera clips geometry below the water");

    environment.reflectionPlaneHeight={};
    environment.skyColor=environment.groundColor={.25f,.31f,.37f,1};
    ParticleSprite spray;
    spray.position={-1,2.1f,0};
    spray.velocity={4,1,0};
    spray.color={6,.20f,.1f,1};
    spray.size=.22f;
    spray.style=ParticleStyle::WaterDrop;
    spray.flight=ParticleFlight{{},{0,1,0},0,-4,1,0};
    const auto renderDrop=[&](float time) {
        spray.age=time*.5f;
        spray.flight->time=time;
        renderer.begin(camera,environment);
        auto behind=spray;
        behind.position.z=-14.f;
        const std::array drops{spray,behind};
        renderer.particles(drops);
        renderer.end();
        renderer.check();
        const auto image=renderer.captureRgba();
        double sum=0;
        unsigned count=0;
        for (int y=0;y<image.height;++y) for (int x=0;x<image.width;++x) {
            const auto i=(std::size_t(y)*image.width+x)*4;
            if (image.rgba[i]>image.rgba[i+1]+22 && image.rgba[i]>image.rgba[i+2]+22) {
                ++count;
                sum+=double(x)/image.width;
            }
        }
        return std::pair{count?sum/count:0.,count};
    };
    const auto spawn=renderDrop(0.f);
    const auto flying=renderDrop(.54f);
    check(renderer.statistics().ballisticParticleSprites==1 && renderer.statistics().culledSprites==1 &&
        spawn.second>5 && flying.second>5 &&
        std::abs(spawn.first-flying.first)>.08,"the drawn droplet follows the launch trajectory used for culling");
    check(renderDrop(1.9f).second==0,"a droplet fades when it crosses the road surface");

    // The front lamp must keep its own path through the fog as the opaque depth behind it changes.
    const auto atCenter=[](const auto& frame) {
        return int(frame.rgba[(std::size_t(frame.height/2)*frame.width+frame.width/2)*4]);
    };
    Environment mist;
    mist.sunIntensity=mist.ambientIntensity=mist.fogDensity=0.f;
    mist.skyColor=mist.groundColor={0,0,0,1};
    mist.aerial={.09f,2.f,50.f,{.9f,.9f,.9f,1}};
    ParticleSprite nearby;
    nearby.position={0,2,1};
    nearby.color={.72f,0,0,1};
    nearby.style=ParticleStyle::Light;
    nearby.size=.3f;
    Material dark;
    dark.albedo={0,0,0,1};
    const auto foggedLamp=[&](float wallZ,bool light=true,bool misty=true) {
        auto air=mist;
        if (!misty) air.aerial.extinctionPerMetre=0.f;
        renderer.begin({{0,2,-4},{0,0,1},58,.08f},air);
        renderer.submit({mesh,{{0,2,wallZ},{20,20,.14f}},dark});
        if (light) renderer.particles(std::span(&nearby,1));
        renderer.end();
        return atCenter(renderer.captureRgba());
    };
    for (auto quality:{Quality::Off,Quality::Medium}) {
        settings.volumetricFog=quality;
        settings.fogDensity=0.f;
        renderer.setSettings(settings);
        const int clear=foggedLamp(55.f,true,false);
        const int nearWall=foggedLamp(7.f),farWall=foggedLamp(55.f);
        check(farWall>65 && std::abs(farWall-nearWall)<=2 && clear>farWall+7 &&
            foggedLamp(0.f,true)==foggedLamp(0.f,false),
            "fog attenuates particles at their own depth and the final opaque depth still blocks them");
        check(renderer.statistics().opaqueDepthCopies==0 && !renderer.statistics().opaqueDepthPrepass,
            "a simple scene with no prepass consumers avoids the extra depth draw and copy");
    }
    settings.volumetricFog=Quality::Off;
    renderer.setSettings(settings);

    ParticleSprite rain;
    rain.position={0,2,1};
    rain.velocity={0,-13.f,0};
    rain.size=.085f;
    rain.stretch=.56f;
    rain.softness=.19f;
    rain.color={.72f,.81f,.94f,.82f};
    rain.style=ParticleStyle::Rain;
    auto stillAir=mist;
    stillAir.aerial={};
    const auto rainStreak=[&](bool lit,bool hidden) {
        renderer.begin({{0,2,-4},{0,0,1},58,.08f},stillAir);
        if (hidden) renderer.submit({mesh,{{0,2,.22f},{4,4,.18f}},dark});
        if (lit) {
            auto lamp=spotLightLumens({0,2,2.3f},{0,0,-1},310.f,9.f,.34f,.88f);
            lamp.fogScattering=1.f;
            renderer.light(lamp);
        }
        renderer.particles(std::span(&rain,1));
        renderer.end();
        renderer.check();
        return atCenter(renderer.captureRgba());
    };
    const int unlitRain=rainStreak(false,false);
    check(rainStreak(true,false)>unlitRain+16 && rainStreak(true,true)<=unlitRain+3,
        "nearby fixtures light rain streaks and opaque road geometry still hides them");

    settings.reflections=Quality::Off;
    settings.stochasticLighting=true;
    settings.directLightSamples=12;
    settings.denoiser=Denoiser::ATrous;
    settings.bloom=Quality::High;
    settings.bloomStrength=1.f;
    auto complexity=mist;
    complexity.aerial={};
    complexity.bloomScale=0.f;
    const auto renderReceiver=[&](bool stochastic,bool bloom) {
        settings.stochasticLighting=stochastic;
        complexity.bloomScale=bloom?1.f:0.f;
        renderer.setSettings(settings);
        renderer.begin({{0,2,-4},{0,0,1},58,.08f},complexity);
        Material card;
        card.albedo={.63f,.58f,.52f,1};
        card.emissive={3.5f,.28f,.12f,1};
        renderer.submit({mesh,{{0,2,1},{1,1,.08f}},card});
        Light lamp;
        lamp.position={.9f,2,-1};
        renderer.light(lamp);
        renderer.end();
        return renderer.captureRgba();
    };
    const auto exact=renderReceiver(false,false);
    const auto stillExact=renderReceiver(true,false);
    check(exact.rgba==stillExact.rgba && !renderer.statistics().directLightFiltered &&
        renderer.statistics().bloomPasses==0,
        "deterministic lights bypass denoising and zero bloom skips optical scatter");
    const auto scattered=renderReceiver(false,true);
    unsigned coloredHalo=0;
    for (std::size_t pixel=0;pixel<exact.rgba.size();pixel+=4) {
        coloredHalo+=exact.rgba[pixel]<30 && scattered.rgba[pixel]>exact.rgba[pixel]+6 &&
            scattered.rgba[pixel]>scattered.rgba[pixel+1]+4;
    }
    check(renderer.statistics().bloomPasses==2 && coloredHalo>=8 &&
        std::abs(int(exact.rgba[0])-int(scattered.rgba[0]))<=2,
        "HDR scatter preserves emitter color and confines the halo to two reduced-resolution passes");
    // At 70% peak metering the blue emitter never crossed this knee.
    // Check an unsaturated surface and the blue falloff outside the lens.
    const auto previousThreshold=settings.bloomThreshold;
    settings.bloom=Quality::Ultra;
    settings.bloomThreshold=1.5f;
    renderer.setSettings(settings);
    const auto signal=[&](float gain) {
        Environment dark;
        dark.skyColor=dark.groundColor={0,0,0,1};
        dark.sunIntensity=dark.ambientIntensity=dark.fogDensity=0.f;
        dark.bloomScale=gain;
        renderer.resetHistory(true);
        renderer.begin({{0,0,-4},{0,0,1},58,.08f},dark);
        Material lens;
        lens.albedo={0,0,0,1};
        lens.emissive={.008f,.076f,1.64f,1};
        renderer.submit({mesh,{{0,0,1},{.8f,.8f,.08f}},lens});
        renderer.end();
        return renderer.captureRgba();
    };
    const auto unlitHalo=signal(0.f),blueHalo=signal(1.f);
    unsigned bluePixels=0;
    for (std::size_t i=0;i<blueHalo.rgba.size();i+=4)
        bluePixels+=unlitHalo.rgba[i+2]<16 && blueHalo.rgba[i+2]>unlitHalo.rgba[i+2]+4 &&
            blueHalo.rgba[i+2]>blueHalo.rgba[i]+3;
    check(bluePixels>=8 && blueHalo.rgba[2]<=unlitHalo.rgba[2]+2 && renderer.statistics().bloomPasses==2,
        "Max bloom admits saturated blue light without fogging a black background or adding a pass");
    settings.bloomThreshold=previousThreshold;
    settings.stochasticLighting=false;
    settings.bloom=Quality::Off;
    renderer.setSettings(settings);

    const auto changedPixels=[](const auto& a,const auto& b) {
        unsigned changed=0;
        for (std::size_t i=0;i<a.rgba.size();i+=4)
            changed+=std::abs(int(a.rgba[i])-int(b.rgba[i]))>6;
        return changed;
    };
    settings.reflections=Quality::Off;
    settings.globalIllumination=GlobalIllumination::AmbientProbe;
    environment.ambientIntensity=1.1f;
    const auto contact=[&](Quality ao) {
        settings.ambientOcclusion=ao;
        renderer.setSettings(settings);
        renderer.begin(camera,environment);
        Material plaster;
        plaster.albedo={.63f,.65f,.67f,1};
        renderer.submit({mesh,{{0,-.10f,4},{16,.20f,20}},plaster,25});
        renderer.submit({mesh,{{0,.60f,2},{2.5f,1.2f,1.f}},plaster,26});
        renderer.end();
        renderer.check();
        return renderer.captureRgba();
    };
    const auto flat=contact(Quality::Off);
    check(changedPixels(flat,contact(Quality::Medium))>60,
        "half-resolution ambient occlusion shades contact surfaces");

    std::array<unsigned char,32*32*4> testTexture{};
    for (unsigned y=0;y<32;++y) for (unsigned x=0;x<32;++x) {
        const auto i=(y*32+x)*4;
        testTexture[i]=static_cast<unsigned char>(x*8);
        testTexture[i+1]=static_cast<unsigned char>(y*8);
        testTexture[i+2]=72;
        testTexture[i+3]=255;
    }
    const auto image=renderer.createTexture(32,32,testTexture,false);
    const auto room=[&](float depth) {
        renderer.resetHistory();
        renderer.begin({{2.8f,1.6f,-5.f},{-2.8f,-.35f,5.f},54.f,.08f},environment);
        Material card;
        card.emissive={1.5f,1.f,1.f,1};
        card.emissiveTexture=image;
        card.interiorDepthMetres=depth;
        renderer.submit({mesh,{{0,1.25f,0},{2.4f,2.4f,.02f}},card,27});
        renderer.end();
        renderer.check();
        return renderer.captureRgba();
    };
    const auto panel=room(0.f);
    check(changedPixels(panel,room(.80f))>60,"an oblique view reveals the depth of a textured room");
    renderer.destroyTexture(image);

    settings.ambientOcclusion=Quality::Off;
    settings.globalIllumination=GlobalIllumination::Off;
    renderer.setSettings(settings);
    environment.ambientIntensity=0.f;
    environment.skyColor=environment.groundColor={0,0,0,1};
    const Camera front{{0,1,-5},{0,0,1},58,.08f};
    const auto middle=[](const auto& frame) {
        return frame.rgba[(std::size_t(frame.height/2)*frame.width+frame.width/2)*4];
    };
    renderer.begin(front,environment);
    Material receiver;
    receiver.albedo={.65f,.65f,.65f,1};
    renderer.submit({mesh,{{0,1,1},{4,4,.2f}},receiver,31});
    Light far;
    far.position={0,1,57};
    far.radius=1.1f;
    for (unsigned i=0;i<148;++i) renderer.light(far);
    Light near;
    near.position={0,1,-1.7f};
    near.radius=6.f;
    near.intensity=16.f;
    near.color={1,0,0,1};
    renderer.light(near);
    renderer.end();
    renderer.check();
    check(renderer.statistics().lightClusterDepthSlices>1 && renderer.statistics().lightTileOverflows==0 &&
        renderer.statistics().maxLightsPerCluster>=148u &&
        middle(renderer.captureRgba())>55,
        "nearby lighting survives a saturated far cluster in the same screen tiles");

    settings.exposureCompensation=-3.f;
    settings.bloom=Quality::Low;
    const auto bright=[&](AntiAliasing aa) {
        settings.antiAliasing=aa;
        renderer.setSettings(settings);
        Material emitter;
        emitter.emissive={10.f,5.f,1.3f,1};
        for (unsigned n=0;n<21;++n) {
            renderer.begin(front,environment);
            renderer.submit({mesh,{{0,1,1},{1.4f,1.4f,.12f}},emitter,32});
            renderer.end();
        }
        renderer.check();
        return middle(renderer.captureRgba());
    };
    const int hdr=bright(AntiAliasing::Off),resolved=bright(AntiAliasing::TAA);
    check(hdr>165 && std::abs(hdr-resolved)<=3,
        "temporal reconstruction preserves HDR radiance through exposure and bloom");
    renderer.destroyMesh(mesh);
    renderer.setSettings(original);
}
