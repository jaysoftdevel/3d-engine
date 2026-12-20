#pragma once

#include <frontier/renderer.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>

namespace rf::gfx {

// An isolated planar road cannot occlude itself. Compare to the same scene
// without AO so that varying Fresnel reflection is not counted as noise.
template<class Check>
void ambientPlaneGraphicsTests(Renderer& renderer, Check check) {
    const auto saved = renderer.settings().requested;
    auto settings = GraphicsSettings::legacy();
    settings.globalIllumination = GlobalIllumination::AmbientProbe;
    settings.sharpening = 0.f;
    Environment env;
    env.contactShadows = false;
    env.sunIntensity = env.fogDensity = 0.f;
    env.ambientIntensity = 1.f;
    env.skyColor = env.groundColor = {.5f, .5f, .5f, 1};
    Material road;
    road.albedo = {.5f, .5f, .5f, 1};
    road.roughness = 1.f;

    const auto draw = [&](Quality quality, bool blocker) {
        settings.ambientOcclusion = quality;
        renderer.setSettings(settings);
        renderer.resetHistory();
        renderer.begin({{0, 1.8f, 0}, normalized(V3{0, -.09f, 1}), 60.f, .08f}, env);
        renderer.primitive(Primitive::Box, {{0, -.1f, 50}, {240, .2f, 120}}, road);
        if (blocker)
            renderer.primitive(Primitive::Box, {{0, .6f, 5}, {2, 1.2f, 1}}, road);
        renderer.render();
        const auto image = renderer.captureRgba();
        renderer.end();
        renderer.check();
        return image;
    };

    const auto clear = draw(Quality::Off, false);
    for (auto quality : {Quality::Medium, Quality::Ultra}) {
        const auto ao = draw(quality, false);
        // Include both screen borders, the steep foreground and the distant
        // grazing region where the reconstruction uses just a 2x2 gather.
        double sum = 0., squares = 0.;
        int peak = 0, count = 0;
        for (int y = ao.height * 46 / 100; y < ao.height; ++y) {
            for (int x = 0; x < ao.width; ++x) {
                const auto p = (std::size_t(y) * ao.width + x) * 4u;
                const int delta = int(clear.rgba[p]) - int(ao.rgba[p]);
                sum += delta;
                squares += delta * delta;
                peak = std::max(peak, std::abs(delta));
                ++count;
            }
        }
        const double mean = sum / count;
        const double sigma = std::sqrt(std::max(0., squares / count - mean * mean));
        std::cout << "Open road AO " << name(quality) << " mean=" << mean
                  << " sigma=" << sigma << " peak=" << peak << '\n';
        check(std::abs(mean) < .1 && sigma < .2 && peak <= 1,
              "Grazing surfaces remain free of artificial occlusion on the first frame");
    }

    // Disabling AO entirely must not satisfy the regression.
    const auto baseline = draw(Quality::Off, true);
    const auto contact = draw(Quality::Ultra, true);
    unsigned shaded = 0;
    for (std::size_t p = 0; p < contact.rgba.size(); p += 4)
        if (int(baseline.rgba[p]) - int(contact.rgba[p]) > 3) ++shaded;
    check(shaded > 8, "Actual blockers still cast ambient contact shadows");
    renderer.setSettings(saved);
}

} // namespace rf::gfx
