#pragma once

#include <frontier/renderer.hpp>

namespace rf::gfx {

template<class Check>
void lowBeamGraphicsTests(Renderer& renderer,Check check) {
    const auto previous=renderer.settings().requested;
    auto settings=GraphicsSettings::minimal();
    settings.viewDistance=200.f;
    settings.renderScale=1.f;
    renderer.setSettings(settings);

    Environment dark;
    dark.skyColor=dark.groundColor={0.f,0.f,0.f,1.f};
    dark.sunIntensity=dark.ambientIntensity=dark.fogDensity=0.f;
    Camera camera{{0.f,10.f,-15.f},rf::normalized(V3{0.f,-10.f,54.f}),47.f,.08f,std::nullopt};
    Material surface{{.57f,.57f,.57f,1.f}};
    surface.roughness=.83f;
    const auto render=[&](SpotPattern pattern,bool wall,bool enabled) {
        renderer.resetHistory();
        renderer.begin(camera,dark);
        renderer.primitive(Primitive::Box,{{0.f,-.10f,55.f},{70.f,.20f,104.f},0.f},surface);
        if (wall) renderer.primitive(Primitive::Box,{{0.f,1.3f,31.f},{11.f,2.6f,.2f},0.f},surface);
        if (enabled) {
            const bool traffic=pattern==SpotPattern::TrafficLowBeam;
            renderer.light(lowBeamLightCandela({0.f,.76f,0.f},{0.f,-.0025f,1.f},
                traffic?2250.f:19200.f,traffic?118.f:156.f,{1.f,.92f,.77f,1.f},pattern));
        }
        renderer.end();
        return renderer.captureRgba();
    };
    const auto sample=[&](const FramePixels& frame,V3 position) {
        const auto matrix=rf::perspective(camera.fovDegrees*pi/180.f,float(frame.width)/float(frame.height),
            camera.nearPlane,settings.viewDistance)*rf::lookAt(camera.position,camera.position+camera.direction);
        const auto ndc=rf::transformPoint(matrix,position);
        const auto x=std::clamp(int((ndc.x*.5f+.5f)*float(frame.width)),1,frame.width-2);
        const auto y=std::clamp(int((.5f-ndc.y*.5f)*float(frame.height)),1,frame.height-2);
        unsigned value=0;
        for (int j=y-1;j<=y+1;++j) for (int i=x-1;i<=x+1;++i)
            value+=frame.rgba[(std::size_t(j)*frame.width+i)*4u+1u];
        return float(value)/9.f;
    };

    const auto cutoff=render(SpotPattern::LowBeam,true,true);
    check(sample(cutoff,{0.f,.23f,30.9f})>25.f && sample(cutoff,{0.f,1.65f,30.9f})<5.f,
        "Low beams light the pavement and stop below the eye line");
    const auto off=render(SpotPattern::LowBeam,false,false);
    const auto player=render(SpotPattern::LowBeam,false,true);
    const auto traffic=render(SpotPattern::TrafficLowBeam,false,true);
    const V3 lane{0.f,0.f,23.f},distance{0.f,0.f,69.f},outside{20.f,0.f,36.f};
    check(sample(player,distance)>sample(off,distance)+3.f && sample(player,outside)<sample(player,distance)*.55f,
        "The low-beam hotspot reaches the lane ahead with minimal spill outside the road");
    check(sample(traffic,lane)>sample(off,lane)+7.f && sample(traffic,lane)<sample(player,lane)*.78f,
        "The cheaper traffic projector keeps its ground beam with reduced illumination");

    // A perpendicular target resolves the vertical profile without the
    // subpixel footprint of distant pavement. The 50% ray from a 76 cm
    // mount meets level ground near 52 m, up from 41.6 m.
    camera={{0.f,.45f,47.f},{0.f,0.f,1.f},45.f,.08f,std::nullopt};
    renderer.resetHistory();
    renderer.begin(camera,dark);
    renderer.primitive(Primitive::Box,{{0.f,.7f,52.1f},{8.f,3.8f,.2f},0.f},surface);
    renderer.light(lowBeamLightCandela({0.f,.76f,0.f},{0.f,-.0088f,1.f},11600.f,195.f,{1.f,.92f,.77f,1.f}));
    renderer.end();
    const auto target=renderer.captureRgba();
    const auto level=[&](float height) { return sample(target,{0.f,height,52.f}); };
    check(level(-.18f)>level(0.f)+3.f && level(0.f)>level(.16f)+3.f && level(.16f)>level(.45f)+2.f &&
        level(1.65f)<5.f,"The extended low beam rolls off progressively at 52 metres and stays below eye level");
    renderer.setSettings(previous);
}

} // namespace rf::gfx
