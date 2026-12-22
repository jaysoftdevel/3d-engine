#pragma once

#include <string>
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
    settings.antiAliasing=AntiAliasing::TAA;
    settings.upscaler=Upscaler::Off;
    renderer.setSettings(settings);
    draw(0);
    const unsigned temporalPasses=renderer.statistics().postPasses;
    settings.upscaler=Upscaler::Spatial;
    renderer.setSettings(settings);
    draw(0);
    check(renderer.statistics().temporalHistoryValid && renderer.statistics().spatialUpscaling &&
          renderer.statistics().postPasses==temporalPasses+1,
          "temporal reconstruction and spatial upscaling both execute in one frame");
    (void)capture();

    settings.upscaler=Upscaler::Temporal;
    settings.antiAliasing=AntiAliasing::Off;
    renderer.setSettings(settings);
    draw(-1.35f);
    const auto old=capture();
    draw(1.35f);
    const auto reconstructed=capture();
    const auto temporalStats=renderer.statistics();
    check(temporalStats.temporalHistoryValid && temporalStats.temporalUpscaling && !temporalStats.spatialUpscaling &&
          reconstructed.width==spatial.width && reconstructed.height==spatial.height,
          "the temporal upscaler resolves motion at display size");
    const auto oldX=static_cast<int>(centroid(old));
    const auto newX=centroid(reconstructed);
    check(oldX>=0 && newX>=0 && std::abs(newX-oldX)>35 &&
          luma(reconstructed,oldX,reconstructed.height/2)<=2,
          "a disoccluded pixel does not retain the prior moving emitter");

    settings.upscaler=Upscaler::Off;
    settings.antiAliasing=AntiAliasing::FXAA;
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
    renderer.resetHistory(false);
    check(!renderer.presentInterpolated(.5f),"a camera cut immediately invalidates interpolated presentation");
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
    auto chart=GraphicsSettings::minimal();
    chart.renderScale=1.f;
    chart.toneMapper=ToneMapper::ACES;
    chart.bloom=Quality::Off;
    chart.saturation=chart.contrast=1.f;
    renderer.setSettings(chart);
    const auto centerChip=[&](Color color) {
        auto chip=lamp;
        chip.emissive=color;
        renderer.begin(camera,env);
        renderer.submit({box,{{0,1,2},{1.4f,1.4f,1.4f},0.f},chip,7});
        renderer.end();
        const auto frame=capture();
        const auto pixel=(std::size_t(frame.height/2)*frame.width+frame.width/2)*4;
        return std::array{frame.rgba[pixel],frame.rgba[pixel+1],frame.rgba[pixel+2]};
    };
    const auto highlight=centerChip({2.8f,2.8f,2.8f,1});
    const auto lampWhite=centerChip({8.f,8.f,8.f,1});
    const auto orange=centerChip({5.5f,.90f,.16f,1});
    check(lampWhite[0]>highlight[0] && lampWhite[0]<255 && lampWhite[0]==lampWhite[1],
          "the display shoulder preserves distinct bright neutral values");
    check(orange[0]>orange[1] && orange[1]>orange[2],
          "a bright warm emitter retains color separation at the display gamut boundary");
    // Measure the resolved image, including the actual user controls. Run
    // without auto exposure so the chart cannot compensate for its own grade.
    const Color shadow{.040f,.040f,.040f,1}, gray{.18f,.18f,.18f,1}, sky{.14f,.22f,.26f,1};
    const auto ungraded=centerChip(shadow);
    const auto passes=renderer.statistics().postPasses;
    env.daylightGrade={1.f,0.f,0.f};
    const auto black=centerChip({0,0,0,1});
    const auto shade=centerChip(shadow),litGray=centerChip(gray),drySky=centerChip(sky);
    check(black[0]==0 && black[1]==0 && black[2]==0 && shade[1]>8 && shade[1]+4<ungraded[1] &&
          litGray[0]>litGray[1] && litGray[1]>litGray[2],"Daylight toe retains detail and separates sunlit midtones");
    int last=-1;
    for (const float v:{.005f,.017f,.04f,.09f,.18f,.30f,.57f,1.0f,1.6f,3.8f,9.f}) {
        const auto level=centerChip({v,v,v,1});
        check(level[1]>last,"Daylight grayscale ramp stays monotonic through the shoulder");
        last=level[1];
    }
    env.daylightGrade.wetness=1.f;
    const auto wetSky=centerChip(sky);
    check(int(wetSky[1])-wetSky[2]>int(drySky[1])-drySky[2]+2,
          "Wet daylight separates the aqua reflection from the dry sky");
    env.daylightGrade={1.f,0.f,1.f};
    const auto gold=centerChip(gray);
    check(int(gold[0])-gold[2]>int(litGray[0])-litGray[2]+5 && renderer.statistics().postPasses==passes,
          "Low sunlight warms neutral material within the existing resolve");
    chart.saturation=0.f;
    renderer.setSettings(chart);
    const auto mono=centerChip(sky);
    check(mono[0]==mono[1] && mono[1]==mono[2],"Monochrome calibration overrides scene tint");
    chart.saturation=1.f;
    renderer.setSettings(chart);
    env.daylightGrade={0.f,1.f,1.f};
    check(centerChip(shadow)==ungraded,"A disabled grade is an exact bypass even on a wet street");
    env.daylightGrade={0.f,1.f,0.f,1.f};
    const auto nightChip=centerChip(shadow);
    const auto nightLamp=centerChip({.9f,.04f,.014f,1.f});
    check(nightChip[2]>nightChip[1]+4 && nightChip[1]>nightChip[0] &&
          nightLamp[0]>nightLamp[1] && nightLamp[0]>nightLamp[2],
          "Night finish separates ambient shadows and warm emitters");
    check(centerChip({0,0,0,1})==black && renderer.statistics().postPasses==passes,
          "The scene finish keeps zero black and reuses the display pass");
    chart.saturation=0.f;
    renderer.setSettings(chart);
    const auto grayFinish=centerChip(sky);
    check(grayFinish[0]==grayFinish[1] && grayFinish[1]==grayFinish[2],"Scene finish respects calibration");
    chart.saturation=1.f;
    renderer.setSettings(chart);
    for(const float strength:{0.f,.5f,1.f}) {
        env.daylightGrade={strength,1.f,0.f,1.f};
        int previous=-1;
        for(const float v:{.005f,.017f,.04f,.09f,.18f,.30f,.57f,1.0f,1.6f,3.8f,9.f}) {
            const auto code=centerChip({v,v,v,1});
            check(code[1]>previous,"Finished gray ramp remains ordered across twilight");
            previous=code[1];
        }
    }
    env.daylightGrade.finish=1.1f;
    check(!env.daylightGrade.valid(),"Reject invalid finish weight");
    env.daylightGrade={};
    chart.textureQuality=TextureQuality::Low;
    chart.bloomThreshold=1.f;
    chart.bloomStrength=.36f;
    const auto bloomFrame=[&](Quality quality,float exposure) {
        chart.bloom=quality;
        chart.exposureCompensation=exposure;
        renderer.setSettings(chart);
        auto chip=lamp;
        chip.emissive={.2f,.012f,.004f,1};
        renderer.begin(camera,env);
        renderer.submit({box,{{0,1,2},{.17f,.17f,.17f},0.f},chip,7});
        renderer.end();
        return capture();
    };
    check(bloomFrame(Quality::High,0.f).rgba==bloomFrame(Quality::Off,0.f).rgba,
          "HDR bloom leaves sub-threshold scene colors untouched");
    const auto highBloom=bloomFrame(Quality::High,4.f),highSharp=bloomFrame(Quality::Off,4.f);
    unsigned coloredHalo=0;
    for (std::size_t channel=0;channel<highBloom.rgba.size();channel+=4)
        coloredHalo+=highBloom.rgba[channel]>highSharp.rgba[channel]+3 &&
            highBloom.rgba[channel]>highBloom.rgba[channel+1]+3;
    check(coloredHalo>10,"Exposed saturated highlights feed a colored bloom halo");
    const auto ultraBloom=bloomFrame(Quality::Ultra,4.f);
    check(renderer.statistics().bloomPasses==2u && ultraBloom.rgba!=highBloom.rgba,
          "Ultra uses the extended scatter footprint without adding a full-screen pass");
    check(bloomFrame(Quality::Ultra,0.f).rgba==bloomFrame(Quality::Off,0.f).rgba,
          "Ultra leaves sub-threshold scene colors unchanged");
    const auto oldChart=chart;
    chart.volumetricFog=Quality::Medium;
    chart.fogDensity=.012f;
    bloomFrame(Quality::High,4.f);
    const auto nativeStats=renderer.statistics();
    check(nativeStats.graphAliases==1 && nativeStats.bloomPasses==2 &&
          nativeStats.graphReusedBytes==std::uint64_t(nativeStats.renderWidth)*nativeStats.renderHeight*2u,
          "fog and bloom reuse a single half-resolution color attachment");
    chart.renderScale=.65f;
    chart.upscaler=Upscaler::Temporal;
    bloomFrame(Quality::High,4.f);
    check(renderer.statistics().graphAliases==0 && renderer.statistics().bloomPasses==2 &&
          renderer.statistics().renderWidth<renderer.statistics().outputWidth,
          "temporal reconstruction separates the lower-resolution fog buffer from bloom");
    chart=oldChart;
    // The solar disc projects left of centre. Measure the opposite half, beyond
    // the local blur footprint. A bright obstruction keeps HDR radiance high so
    // the depth test alone must reject the displaced lens reflection.
    const auto solarFrame=[&](bool blocked,float bloomScale) {
        auto daylight=env;
        daylight.sunDirection=normalized(V3{.36f,.18f,1.f});
        daylight.sunIntensity=2.8f;
        daylight.explicitSunDisc=true;
        daylight.bloomScale=bloomScale;
        auto obstruction=lamp;
        obstruction.emissive={12,12,12,1};
        renderer.begin(camera,daylight);
        if (blocked) renderer.submit({box,{camera.position+daylight.sunDirection*8.f,{1,1,1},0.f},obstruction,7});
        renderer.end();
        return capture();
    };
    chart.bloom=Quality::Ultra;
    chart.exposureCompensation=0.f;
    renderer.setSettings(chart);
    const auto ghostPixels=[&](bool blocked) {
        const auto lit=solarFrame(blocked,1.f),plain=solarFrame(blocked,0.f);
        unsigned changed=0;
        for (int y=0;y<lit.height;++y)
            for (int x=lit.width*11/20;x<lit.width;++x)
                changed+=luma(lit,x,y)>luma(plain,x,y)+3;
        return changed;
    };
    check(ghostPixels(false)>20 && ghostPixels(true)==0,
          "Solar lens reflections appear off-axis and vanish behind a bright opaque obstruction");
    chart.illuminationQuality=Quality::Ultra;
    chart.autoExposure=true;
    chart.exposureCompensation=0.f;
    chart.bloom=Quality::Off;
    chart.localExposure=0.f;
    chart.minExposureEV=-3.f;
    chart.maxExposureEV=3.f;
    renderer.setSettings(chart);
    const auto keyResponse=[&](float key) {
        env.exposureKey=key;
        renderer.resetHistory(false);
        return centerChip({.19f,.19f,.19f,1.f})[0];
    };
    const auto darkKey=keyResponse(.095f);
    const auto brightKey=keyResponse(.22f);
    check(brightKey>darkKey+9,"Ultra exposure follows the scene key after camera cuts");
    env.exposureKey=.17f;
    Capabilities compatibility{};
    compatibility.nativeDirect3D11=true;
    const auto resolved=resolveSettings(GraphicsSettings::max(),compatibility).effective;
    check(resolved.depthOfField==Quality::Low,"D3D11 enables the low-cost lens in its existing display pass");
    check(resolved.bloom==Quality::Ultra && resolved.reflections==Quality::Off,
          "D3D11 exposes its single-pass Ultra glare and retains reflection limits");
    settings.toneMapper=ToneMapper::ACES;
    auto speedSettings=GraphicsSettings::minimal();
    speedSettings.antiAliasing=AntiAliasing::Off;
    speedSettings.bloom=Quality::Off;
    renderer.setSettings(speedSettings);
    // Keep the speed-effect targets within the display's midtones so that
    // small changes in illumination remain measurable after tone mapping.
    lamp.emissive={.45f,.45f,.45f,1};
    const auto speedFrame=[&](SpeedEffects speed) {
        env.speedEffects=speed;
        renderer.begin(camera,env);
        renderer.submit({box,{{0,1,2},{1,1,1},0},lamp,7});
        renderer.submit({box,{{5.8f,1,2},{.28f,2.1f,1.f},0},lamp,8});
        renderer.submit({box,{{0,-2.5f,2},{.8f,.3f,1.f},0},lamp,9});
        renderer.end();
        return capture();
    };
    const auto still=speedFrame({});
    const unsigned stillPasses=renderer.statistics().postPasses;
    const auto zoomed=speedFrame({1.f,0.f});
    check(renderer.statistics().speedEffectsApplied && renderer.statistics().postPasses==stillPasses+1,
          "radial blur adds one scene pass only during boost");
    const auto squashed=speedFrame({0.f,1.f,-1.f,.31f});
    const auto stretched=speedFrame({0.f,1.f,1.f,.31f});
    const auto changed=[&](const jsd::Image& a,const jsd::Image& b) {
        int pixels=0;
        for (int y=0;y<a.height;++y) for (int x=0;x<a.width;++x)
            if (std::abs(luma(a,x,y)-luma(b,x,y))>5) ++pixels;
        return pixels;
    };
    check(changed(still,zoomed)>12 && changed(still,squashed)>12 && changed(squashed,stretched)>12,
          "zoom blur, peripheral streaks and their deformation each affect visible pixels");
    const int centerX=still.width/2,centerY=still.height/2;
    check(luma(still,centerX,centerY)==luma(zoomed,centerX,centerY) &&
          luma(still,centerX,centerY)==luma(stretched,centerX,centerY),
          "speed effects leave the center of the scene clear");
    bool clearForeground=true;
    for (int y=still.height*4/5;y<still.height*19/20;++y)
        for (int x=still.width*9/20;x<still.width*11/20;++x)
            clearForeground&=luma(still,x,y)==luma(zoomed,x,y) && luma(still,x,y)==luma(stretched,x,y);
    check(clearForeground,"speed effects leave the foreground car region sharp");
    const float aspect=float(still.width)/float(still.height);
    const float lampU=.5f-5.8f/(16.f*std::tan(camera.fovDegrees*pi/360.f)*aspect);
    const auto vignetted=speedFrame({0.f,0.f,0.f,0.f,.67f});
    const SpeedEffects subjectBoost{1.f,1.f,.48f,.23f,.67f,{lampU,.50f,.12f,.29f}};
    const auto framed=speedFrame(subjectBoost);
    unsigned brighter=0,sideChanges=0;
    bool sharp=true;
    for (int y=0;y<still.height;++y) for (int x=0;x<still.width;++x) {
        const float u=float(x+.5f)/float(still.width),v=1.f-float(y+.5f)/float(still.height);
        const float a=(u-lampU)/.12f,b=(v-.5f)/.29f;
        if (a*a+b*b>=.88f) continue;
        if (luma(still,x,y)>110) {
            ++brighter;
            sideChanges+=luma(vignetted,x,y)+4<luma(still,x,y);
        }
        sharp&=luma(still,x,y)==luma(framed,x,y);
    }
    check(sideChanges>10 && luma(still,centerX,centerY)==luma(vignetted,centerX,centerY),
          "the boost vignette darkens the edge with a clear centre");
    check(brighter>25 && sharp,"a moving subject mask protects an off-centre object during boost");
    speedSettings.depthOfField=Quality::Medium;
    speedSettings.autoFocus=false;
    speedSettings.focusDistance=36.f;
    speedSettings.aperture=.94f;
    speedSettings.maximumBlur=14.f;
    renderer.setSettings(speedSettings);
    const auto defocused=speedFrame({});
    const auto restored=speedFrame(subjectBoost);
    unsigned defocusedPixels=0,restoredPixels=0;
    for (int y=0;y<still.height;++y) for (int x=0;x<still.width;++x) {
        const float u=float(x+.5f)/float(still.width),v=1.f-float(y+.5f)/float(still.height);
        const float a=(u-lampU)/.12f,b=(v-.5f)/.29f;
        if (a*a+b*b>=.88f || std::abs(luma(still,x,y)-luma(defocused,x,y))<4) continue;
        ++defocusedPixels;
        restoredPixels+=std::abs(luma(still,x,y)-luma(restored,x,y))<=1;
    }
    check(defocusedPixels>20 && restoredPixels>=defocusedPixels*95u/100u,
          "boost restores the resolved HDR subject ahead of lens blur");
    speedFrame({});
    check(!renderer.statistics().speedEffectsApplied,"speed effects stop after the input returns to zero");
    // The lens consumes the shutter output before boost reuses it. The
    // subject and the sharp input must survive the second write.
    speedSettings.motionBlur=Quality::High;
    speedSettings.motionBlurStrength=1.f;
    speedSettings.renderScale=1.f;
    env.motionBlurScale=1.f;
    renderer.setSettings(speedSettings);
    speedFrame(subjectBoost);
    const auto reused=speedFrame(subjectBoost);
    const auto& graphStats=renderer.statistics();
    check(graphStats.graphAliases>=1 && graphStats.graphPasses>=5 &&
          graphStats.graphReusedBytes>=std::uint64_t(reused.width)*reused.height*8u &&
          changed(reused,restored)<8,"HDR scratch alias keeps the sharp subject and lens result intact");
    speedFrame({});
    check(renderer.statistics().graphAliases==0,"removing boost does not alias simultaneously live filters");
    renderer.destroyMesh(box);

    // A single UI region with an image, a shape over it, and a later image over the shape.
    const std::array<unsigned char,4> red{255,0,0,255},green{0,255,0,255};
    const auto backdrop=renderer.createTexture(1,1,red,false);
    const auto foreground=renderer.createTexture(1,1,green,false);
    renderer.beginUi({0,0,0,1});
    renderer.image(backdrop,0,0,1280,720);
    renderer.rect(320,0,640,720,{0,0,1,.75f});
    renderer.image(foreground,640,0,640,720);
    renderer.end();
    const auto layers=renderer.captureRgba();
    const auto pixel=[&](int fraction,int channel) {
        return layers.rgba[(std::size_t(layers.height/2)*layers.width+layers.width*fraction/8)*4+channel];
    };
    check(pixel(1,0)>245 && pixel(3,2)>170 && pixel(3,0)<100 && pixel(6,1)>245,
          "HUD images and shapes retain submission order");
    renderer.end();
    check(renderer.captureRgba().rgba==layers.rgba,"ending a frame again leaves blended overlays intact");
    renderer.destroyTexture(backdrop);
    renderer.destroyTexture(foreground);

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
