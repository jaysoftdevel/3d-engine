// Run on the build host. Reuse the renderer's actual strings, including
// the common HLSL/GLSL fragments expanded by the C++ preprocessor.
#include "../src/shaders.hpp"
#include "../src/advanced_shaders.hpp"
#include "../src/focus_shaders.hpp"
#include "../src/overlay_shaders.hpp"
#include "../src/stable_light_shaders.hpp"
#include "../src/smaa_stages.hpp"
#include "../src/atrous_shader.hpp"
#include "../src/cinematic_shaders.hpp"
#include "../src/direct_denoise_shader.hpp"
#include "../src/gpu_driven_shader.hpp"
#include "../src/hair_shader.hpp"
#include "../src/meshlet_shader.hpp"
#include "../src/oit_shader.hpp"
#include "../src/reflection_shader.hpp"
#include "../src/rt_shadow_shader.hpp"
#include "../src/scatter_shader.hpp"
#include "../src/sss_shader.hpp"
#include "../src/upscale_shader.hpp"
#include "../src/visibility_shader.hpp"
#include "../src/world_gi_shader.hpp"

#include <iostream>
#include <string_view>

namespace {
void emit(std::string_view vertex, std::string_view fragment) {
    std::cout << vertex << '\0' << fragment << '\0' << '\0' << '\0';
}
std::string variant(std::string source, std::string_view define) {
    source.insert(source.find('\n') + 1, define);
    return source;
}
}
int main() {
    using namespace rf::gfx;
    using namespace shader;
    for (std::string_view fs: {std::string_view(sceneFragment),std::string_view("#version 460 core\nvoid main(){}")})
        std::cout << tessVertex << '\0' << fs << '\0' << tessControl << '\0' << tessEvaluation << '\0';
    emit(meshVertex, sceneFragment);
    emit(meshVertex, reactiveFragment);
    emit(lineVertex, lineFragment);
    emit(previewVertex, previewFragment);
    smaaStages(emit);
    emit(meshVertex, variant(sceneFragment,"#define JSD_VIRTUAL_MATERIAL\n"));
    emit(meshVertex, variant(sceneFragment,"#define JSD_OIT\n"));
    emit(meshVertex, minimalFragment);
    emit(meshVertex, variant(minimalFragment,"#define JSD_COMPACT_OPAQUE\n"));
    emit(shadowVertex, shadowFragment);
    emit(shadowVertex, lighting::visibilityFragment);
    emit(lighting::scatterVertex, sceneFragment);
    emit(lighting::scatterVertex, minimalFragment);
    emit(lighting::scatterVertex, shadowFragment);
    emit(tonemapVertex, tonemapFragment);
    emit(uiVertex, uiFragment);
    emit(cinematic::skyVertex, cinematic::sky);
    emit(cinematic::particleVertex, cinematic::particleFragment);
    emit(cinematic::imageVertex, cinematic::imageFragment);
    emit(lighting::giInjectVertex, lighting::giInjectFragment);
    emit(hairVertex, hairFragment);
    emit({}, gpuCull);
    emit({}, meshletCull);
    for (int units : {16,18,19}) emit(fullscreen, hybridLighting(units>=18,units>=19));
    const std::string_view effects[]{
        focusFragment, geometryFragment, resolveFragment, addFragment,
        aoFragment, aoBlur, dofFragment, fxaaFragment, oitComposite, compactUpscale, spatialUpscale,
        contrastSharpen, interpolateFrame, lighting::atrousTemporal, lighting::atrousFilter,
        lighting::directDenoise, lighting::aerialFragment, lighting::distanceHaze, lighting::volumeFog,
        lighting::fogComposite, lighting::rtShadow, lighting::refractionCopy, lighting::subsurfaceBlur,
        lighting::giResolve, lighting::probeSky, lighting::probeFilter, advanced::motionBlur,
        advanced::speedEffects, advanced::taa, advanced::upscale, advanced::bloom, advanced::bloomBlur,
        advanced::luminance, advanced::exposure, advanced::environment, advanced::brdf
    };
    for (auto fragment : effects) emit(fullscreen, fragment);
}
