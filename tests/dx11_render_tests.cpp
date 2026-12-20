#include <frontier/platform.hpp>
#include "camera_depth_tests.hpp"
#include <frontier/renderer.hpp>
#include "../src/dx11/overlay.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
}

int main(int argc,char** argv) try {
    using namespace rf;
    using namespace gfx;
    if (argc==2 && std::string_view(argv[1])=="--shaders-only") {
        for (auto entry:{"overlayVs","sceneVs","shadowVs","screenVs","resolveVs"})
            require(!dx11::shaderCode(entry,"vs_5_0").empty(),"Vertex shader bytecode is missing");
        for (auto entry:{"overlayPs","scenePs","shadowPs","skyPs","resolvePs"})
            require(!dx11::shaderCode(entry,"ps_5_0").empty(),"Pixel shader bytecode is missing");
        std::cout<<"All Direct3D 11 shaders verified\n";
        return 0;
    }
    Platform platform(true,320,180);
    require(platform.graphicsDriver().path==GraphicsPath::Direct3D11 && !platform.graphicsDriver().isSoftware(),
        "Expected native hardware Direct3D 11");
    auto settings=GraphicsSettings::high();
    settings.gpuProfiling=true;
    settings.renderScale=.80f;
    Renderer renderer(platform,settings);
    require(renderer.capabilities().nativeDirect3D11 && renderer.capabilities().shaderModel==0x50u &&
        renderer.capabilities().major>=11 && renderer.settings().effective.antiAliasing==AntiAliasing::FXAA &&
        renderer.settings().effective.reflections==Quality::Off,"Unexpected Direct3D 11 feature resolution");

    std::vector<unsigned char> texture(128u*128u*4u,255u);
    const auto streamed=renderer.stageTexture(128,128,texture,true,true,32);
    require(!renderer.textureMipReady(streamed,128),"Staged texture did not start coarse");
    renderer.requestTexture(streamed,128);
    renderer.preloadSceneResources();
    require(renderer.textureMipReady(streamed,128),"Visible staged texture was not uploaded");

    const Camera camera{{0,1.3f,-4.f},{0,-.16f,1},48.f,.08f};
    const auto draw=[&](bool reverse) {
        renderer.begin(camera);
        Material surface{{.62f,.70f,.75f,1}};
        surface.albedoTexture=streamed;
        Material paint{{.47f,.025f,.019f,1}};
        paint.castShadow=false;
        paint.depthBias=2.f;
        const auto lane=[&] { renderer.primitive(Primitive::Box,{{0,0,.7f},{.44f,.14f,3.8f},0.f},paint); };
        if (reverse) lane();
        renderer.primitive(Primitive::Box,{{0,0,.7f},{5.f,.14f,3.8f},0.f},surface);
        if (!reverse) lane();
        renderer.primitive(Primitive::Box,{{-.88f,.43f,1},{.45f,.68f,.6f},0.f},surface);
        renderer.light(spotLightLumens({0,1.2f,-1.7f},{0,-.35f,1},430.f,12.f,.31f,1.02f));
        renderer.render();
        const auto pixels=renderer.captureRgba();
        renderer.rect(0,0,180,120,{0,1,1,1});
        renderer.end();
        const auto withHud=renderer.captureRgba();
        require(pixels.rgba!=withHud.rgba,"HUD did not composite after the resolved scene");
        require(pixels.width==320 && pixels.height==180 && renderer.statistics().renderWidth==256 &&
            renderer.statistics().shadowCascades==1u && renderer.statistics().localLights>0u,
            "Expected scaled rendering with sun shadow and tiled lights");
        return pixels;
    };
    const auto first=draw(false),second=draw(true);
    require(first.rgba==second.rgba,"Opaque submission order changed the stationary road and marking");
    renderer.waitForGpu();
    const auto& stats=renderer.statistics();
    require(stats.gpuTimingFrameId && stats.gpuMilliseconds>0.0,"Direct3D 11 timestamps did not resolve");
    renderer.check();
    cameraDepthGraphicsTests(renderer,require);
    std::cout<<"Native Direct3D 11 hardware, uploads, depth stability, lighting, HUD and timestamps passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
