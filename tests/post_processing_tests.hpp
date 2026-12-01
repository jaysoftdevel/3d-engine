#pragma once

#include <frontier/renderer.hpp>
#include <jsd/assets.hpp>
#include "process_id.hpp"

template<class Check>
void postProcessingGraphicsTests(rf::gfx::Renderer& renderer,Check check) {
    using namespace rf;
    using namespace rf::gfx;
    const auto initial=renderer.settings().requested;
    const auto screenshot=std::filesystem::temp_directory_path()/
        ("jsd-post-"+std::to_string(jsdTestProcessId())+".ppm");
    const auto capture=[&] {
        renderer.check();
        renderer.screenshot(screenshot);
        return jsd::loadImage(screenshot);
    };
    const auto luma=[](const jsd::Image& image,int x,int y) {
        const auto* p=&image.rgba[(std::size_t(y)*image.width+x)*4];
        return int(p[0])*3/10+int(p[1])*6/10+int(p[2])/10;
    };
    // Horizontal centroid of the bright pixels, in pixels, or -1 when nothing is lit.
    const auto centroid=[&](const jsd::Image& image) {
        double sum=0,count=0;
        for (int y=0;y<image.height;++y)
            for (int x=0;x<image.width;++x)
                if (luma(image,x,y)>110) { sum+=x;count+=1; }
        return count>0?sum/count:-1.;
    };
    auto settings=GraphicsSettings::legacy();
    settings.shadows=Quality::Off;
    settings.ambientOcclusion=Quality::Off;
    settings.sharpening=0.f;
    settings.viewDistance=64.f;
    Environment env;
    env.sunIntensity=env.ambientIntensity=env.fogDensity=0.f;
    env.skyColor=env.groundColor={0,0,0,1};
    Camera camera{{0,1,-6},{0,0,1},55,.08f};
    Material lamp;
    lamp.albedo={0,0,0,1};
    lamp.emissive={4,4,4,1};
    lamp.castShadow=false;

    // Spatial reconstruction of a half-resolution render.
    settings.renderScale=.5f;
    settings.upscaler=Upscaler::Off;
    renderer.setSettings(settings);
    const auto box=renderer.createMesh(makeBox());
    const auto draw=[&](float x) {
        renderer.begin(camera,env);
        renderer.submit({box,{{x,1,2},{1.4f,1.4f,1.4f},0.f},lamp,7});
        renderer.end();
    };
    draw(0);
    const auto cubic=capture();
    check(!renderer.statistics().spatialUpscaling,"the cubic path reports no spatial upscaling");
    settings.upscaler=Upscaler::Spatial;
    renderer.setSettings(settings);
    draw(0);
    const auto spatial=capture();
    check(renderer.statistics().spatialUpscaling && spatial.width==cubic.width && spatial.height==cubic.height,
          "spatial upscaling reconstructs the full output size from the render scale");
    check(luma(spatial,spatial.width/2,spatial.height/2)>=luma(cubic,cubic.width/2,cubic.height/2)-3 &&
          luma(spatial,2,2)<=2,
          "spatial upscaling preserves flat regions without ringing into the background");
    // Anti-ringing: no output texel may exceed the brightest value in the source image.
    int brightest=0;
    for (int y=0;y<spatial.height;++y)
        for (int x=0;x<spatial.width;++x)
            brightest=std::max(brightest,luma(spatial,x,y));
    int cubicBrightest=0;
    for (int y=0;y<cubic.height;++y)
        for (int x=0;x<cubic.width;++x)
            cubicBrightest=std::max(cubicBrightest,luma(cubic,x,y));
    check(brightest<=cubicBrightest+6,"spatial upscaling does not overshoot the source range");
    settings.upscaler=Upscaler::Off;
    settings.renderScale=1.f;
    renderer.setSettings(settings);

    // Frame interpolation: a moving emitter lands between its two rendered positions.
    settings.frameInterpolation=true;
    renderer.setSettings(settings);
    check(!renderer.presentInterpolated(.5f),"interpolation needs two rendered frames first");
    const auto moving=[&](float x) {
        renderer.begin(camera,env);
        renderer.submit({box,{{x,1,2},{1.2f,1.2f,1.2f},0.f},lamp,7});
        renderer.end();
    };
    bool throws=false;
    try { renderer.presentInterpolated(1.f); } catch (const std::invalid_argument&) { throws=true; }
    check(throws,"interpolation time must lie strictly between the frames");
    moving(-.45f);
    const double first=centroid(capture());
    moving(.45f);
    const double second=centroid(capture());
    check(first>=0 && std::abs(second-first)>25,"the emitter moves between rendered frames");
    const bool presented=renderer.presentInterpolated(.5f);
    const double between=centroid(capture());
    check(presented && renderer.statistics().interpolatedFrames==1,"interpolation presents a synthesised frame");
    check(between>=0 && std::abs(between-(first+second)*.5)<std::abs(second-first)*.3,
          "the synthesised frame places the emitter halfway between the rendered frames");
    check(renderer.presentLatest() && std::abs(centroid(capture())-second)<.01,
          "the latest rendered scene can be restored after interpolated presentation");
    settings.frameInterpolation=false;
    renderer.setSettings(settings);
    check(!renderer.presentInterpolated(.5f),"interpolation is off unless requested");

    // The filmic curve is an alternative to ACES with a different shoulder.
    settings.toneMapper=ToneMapper::ACES;
    renderer.setSettings(settings);
    draw(0);
    const auto aces=capture();
    settings.toneMapper=ToneMapper::Filmic;
    renderer.setSettings(settings);
    draw(0);
    const auto filmic=capture();
    const int acesCentre=luma(aces,aces.width/2,aces.height/2),filmicCentre=luma(filmic,filmic.width/2,filmic.height/2);
    check(filmicCentre>0 && filmicCentre<255 && filmicCentre!=acesCentre,
          "the filmic tone mapper compresses highlights differently from ACES");
    settings.toneMapper=ToneMapper::ACES;
    renderer.destroyMesh(box);

    // Variance-guided filtering keeps the mean energy of stochastic direct light while smoothing it.
    settings.stochasticLighting=true;
    settings.directLightSamples=1;
    settings.antiAliasing=AntiAliasing::Off;
    const auto lit=[&](Denoiser denoiser) {
        settings.denoiser=denoiser;
        renderer.setSettings(settings);
        Environment room;
        room.sunIntensity=0.f;
        room.ambientIntensity=.05f;
        room.fogDensity=0.f;
        jsd::Image last;
        for (int frame=0;frame<8;++frame) {
            renderer.begin({{0,3,-5},normalized(V3{0,-.5f,1}),55,.08f},room);
            renderer.primitive(Primitive::Box,{{0,-.1f,3},{12,.2f,12},0},{{.55f,.5f,.45f,1}});
            for (int n=0;n<10;++n) {
                Light light;
                light.position={-4.5f+float(n)*1.0f,1.2f,2.f+float(n%3)};
                light.color={1.f,.85f+.01f*float(n),.7f,1};
                light.intensity=14.f;
                light.radius=4.f;
                renderer.light(light);
            }
            renderer.end();
            if (frame==7) last=capture(); else renderer.check();
        }
        return last;
    };
    const auto mean=[&](const jsd::Image& image) {
        double sum=0;
        for (int y=image.height/2;y<image.height;++y)
            for (int x=0;x<image.width;++x)
                sum+=luma(image,x,y);
        return sum/(double(image.width)*(image.height-image.height/2));
    };
    const auto roughness=[&](const jsd::Image& image) {
        double sum=0;
        for (int y=image.height/2+1;y<image.height;++y)
            for (int x=1;x<image.width;++x)
                sum+=std::abs(luma(image,x,y)-luma(image,x-1,y))+std::abs(luma(image,x,y)-luma(image,x,y-1));
        return sum/(double(image.width)*(image.height-image.height/2));
    };
    const auto basic=lit(Denoiser::Basic);
    const bool basicUsed=!renderer.statistics().atrousDenoiser;
    const auto wavelet=lit(Denoiser::ATrous);
    check(basicUsed && renderer.statistics().atrousDenoiser,"the wavelet denoiser replaces the bilateral filter when selected");
    const double basicMean=mean(basic),waveletMean=mean(wavelet);
    check(waveletMean>1. && std::abs(waveletMean-basicMean)<=std::max(6.,basicMean*.25),
          "wavelet filtering preserves the average energy of stochastic direct light");
    check(roughness(wavelet)<=roughness(basic)*1.35+3.,
          "wavelet filtering is no rougher than the bilateral filter");

    std::filesystem::remove(screenshot);
    renderer.setSettings(initial);
}
