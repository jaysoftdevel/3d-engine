#include "frontier/renderer.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

#include "dx12/dxr_layout.hpp"

namespace rf::gfx {
const char *name(GraphicsPreset preset) {
    static const char *names[] = {"minimal", "low", "medium", "high", "max"};
    return names[std::clamp(int(preset), 0, 4)];
}
bool parseGraphicsPreset(std::string_view text, GraphicsPreset &preset) {
    if (text == "legacy") text = "minimal";
    if (text == "balanced") text = "medium";
    if (text == "ultra") text = "max";
    for (int i = 0; i < 5; ++i)
        if (text == name(GraphicsPreset(i))) {
            preset = GraphicsPreset(i);
            return true;
        }
    return false;
}
GraphicsSettings GraphicsSettings::minimal() {
    auto s = legacy();
    s.textureQuality = TextureQuality::Lowest;
    s.anisotropy = 1;
    s.viewDistance = 320;
    return s;
}
GraphicsSettings GraphicsSettings::medium() { return balanced(); }
GraphicsSettings GraphicsSettings::max() {
    auto s = ultra();
    s.depthOfField = s.motionBlur = s.volumetricFog = s.edgeFusion = s.bloom = Quality::Ultra;
    s.terrainTessellation = Quality::Ultra;
    s.reflections = s.ambientOcclusion = s.illuminationQuality = Quality::Ultra;
    return s;
}
GraphicsSettings graphicsPreset(GraphicsPreset preset) {
    switch (preset) {
    case GraphicsPreset::Minimal: return GraphicsSettings::minimal();
    case GraphicsPreset::Low: return GraphicsSettings::low();
    case GraphicsPreset::Medium: return GraphicsSettings::medium();
    case GraphicsPreset::High: return GraphicsSettings::high();
    case GraphicsPreset::Max: return GraphicsSettings::max();
    }
    return GraphicsSettings::medium();
}

const char *name(AntiAliasing q) {
    static const char *n[] = {"off", "fxaa", "smaa", "msaa", "taa"};
    return n[std::clamp(int(q), 0, 4)];
}
const char *name(Quality q) {
    static const char *n[] = {"off", "low", "medium", "high", "ultra"};
    return n[std::clamp(int(q), 0, 4)];
}
const char *name(TextureQuality q) {
    static const char *n[] = {"low", "medium", "high", "ultra", "lowest"};
    return n[std::clamp(int(q), 0, 4)];
}
const char *name(GlobalIllumination q) {
    static const char *n[] = {"off", "ambient-probe", "screen-space", "hybrid-probes", "probe-lite"};
    return n[std::clamp(int(q), 0, 4)];
}
const char *name(TessellationBackend q) {
    static const char *n[] = {"automatic", "mesh", "hardware"};
    return n[std::clamp(int(q), 0, 2)];
}
const char *name(ToneMapper q) {
    static const char *n[] = {"aces", "reinhard", "neutral", "filmic"};
    return n[std::clamp(int(q), 0, 3)];
}
const char *name(Upscaler q) {
    static const char *n[] = {"off", "spatial", "temporal"};
    return n[std::clamp(int(q), 0, 2)];
}
const char *name(Denoiser q) {
    static const char *n[] = {"basic", "a-trous"};
    return n[std::clamp(int(q), 0, 1)];
}
int textureEdgeLimit(TextureQuality q){return std::array{512,1024,2048,4096,256}[std::clamp(int(q),0,4)];}
GraphicsSettings GraphicsSettings::legacy() {
    GraphicsSettings s;
    s.antiAliasing = AntiAliasing::Off;
    s.shadows = Quality::Off;
    s.ambientOcclusion = Quality::Off;
    s.globalIllumination = GlobalIllumination::Off;
    s.edgeFusion = Quality::Off;
    s.terrainTessellation = Quality::Off;
    s.viewDistance = 230;
    s.tessellationBackend = TessellationBackend::Mesh;
    return s;
}
GraphicsSettings GraphicsSettings::low() {
    auto s = legacy();
    s.antiAliasing = AntiAliasing::FXAA;
    s.textureQuality = TextureQuality::Low;
    s.anisotropy = 2;
    s.viewDistance = 100;
    s.shadows = Quality::Low;
    s.globalIllumination = GlobalIllumination::AmbientProbe;
    s.terrainTessellation = Quality::Low;
    return s;
}
GraphicsSettings GraphicsSettings::balanced() {
    return {};
}
GraphicsSettings GraphicsSettings::high() {
    auto s = balanced();
    s.antiAliasing = AntiAliasing::TAA;
    s.bloom = Quality::High;
    s.autoExposure = true;
    s.volumetricFog = Quality::Medium;
    s.textureQuality = TextureQuality::High;
    s.anisotropy = 16;
    s.shadows = Quality::High;
    s.ambientOcclusion = Quality::High;
    s.globalIllumination = GlobalIllumination::Hybrid;
    s.stochasticLighting = true;
    s.illuminationQuality = Quality::High;
    s.reflections = Quality::High;
    s.edgeFusion = Quality::Medium;
    s.terrainTessellation = Quality::High;
    s.viewDistance = 300;
    return s;
}
GraphicsSettings GraphicsSettings::ultra() {
    auto s = high();
    s.textureQuality = TextureQuality::Ultra;
    s.shadows = Quality::Ultra;
    s.ambientOcclusion = Quality::Ultra;
    s.illuminationQuality = Quality::Ultra;
    s.reflections = Quality::Ultra;
    s.edgeFusion = Quality::High;
    s.terrainTessellation = Quality::Ultra;
    s.viewDistance = 500;
    return s;
}
SettingsReport resolveSettings(GraphicsSettings requested, const Capabilities &c) {
    SettingsReport r{requested, requested, {}};
    auto &s = r.effective;
    auto note = [&](std::string n) { r.adjustments.push_back(std::move(n)); };
    auto quality = [&](Quality &q) {
        int v = std::clamp(int(q), 0, 4);
        if (v != int(q))
            note("Invalid quality value clamped");
        q = Quality(v);
    };
    for (auto *q : {&s.shadows, &s.ambientOcclusion, &s.depthOfField, &s.illuminationQuality, &s.reflections,
                    &s.edgeFusion, &s.terrainTessellation, &s.bloom, &s.motionBlur, &s.volumetricFog,
                    &s.subsurfaceScattering})
        quality(*q);
    s.antiAliasing = AntiAliasing(std::clamp(int(s.antiAliasing), 0, 4));
    const bool temporalUpscaling=s.upscaler==Upscaler::Temporal && std::isfinite(s.renderScale) &&
        s.renderScale<1.f && (c.temporalAA || c.nativeDirect3D12);
    if (temporalUpscaling) s.antiAliasing=AntiAliasing::TAA;
    const int askedSamples=s.msaaSamples;
    s.msaaSamples=1;
    for (int n : {2,4,8})
        if (n<=askedSamples && n<=c.maxSamples)
            s.msaaSamples=n;
    if (s.msaaSamples!=askedSamples)
        note("MSAA sample count limited to supported 1/2/4/8 values");
    if (s.antiAliasing==AntiAliasing::MSAA && s.msaaSamples<2) {
        s.antiAliasing=AntiAliasing::FXAA;
        note("MSAA unavailable. FXAA selected");
    }
    if (s.antiAliasing==AntiAliasing::TAA && !c.temporalAA && !temporalUpscaling) {
        s.antiAliasing=AntiAliasing::FXAA;
        note("Temporal anti-aliasing unavailable. FXAA selected");
    }
    if (c.nativeDirect3D12) {
        const auto unavailable = [&](auto &value, auto fallback, const char* feature) {
            if (value != fallback) {
                value = fallback;
                note(std::string(feature) + " is unavailable in the Direct3D 12 renderer");
            }
        };
        if (s.antiAliasing==AntiAliasing::SMAA) {
            s.antiAliasing=AntiAliasing::FXAA;
            note("SMAA unavailable in the Direct3D 12 renderer. FXAA selected");
        }
        if (s.globalIllumination==GlobalIllumination::ScreenSpace ||
            s.globalIllumination==GlobalIllumination::Hybrid ||
            s.globalIllumination==GlobalIllumination::ProbeLite) {
            s.globalIllumination=GlobalIllumination::AmbientProbe;
            note("Environment lighting selected for Direct3D 12");
        }
        unavailable(s.edgeFusion,Quality::Off,"Edge fusion");
        unavailable(s.subsurfaceScattering,Quality::Off,"Subsurface blur");
        unavailable(s.stochasticLighting,false,"Stochastic lighting");
        unavailable(s.reservoirLighting,false,"Reservoir lighting");
        if (!dx12::ray_layout::supportsQueries(c) || s.wireframe) {
            unavailable(s.worldRayShadows,false,"World-ray shadows");
            unavailable(s.worldRayReflections,false,"World-ray reflections");
        }
        unavailable(s.multiBounceIllumination,false,"Multi-bounce illumination");
        unavailable(s.worldIllumination,false,"World radiance volumes");
        unavailable(s.screenSpaceRefraction,false,"Screen-space refraction");
        unavailable(s.visibilityBuffer,false,"Visibility buffer and picking");
        unavailable(s.pagedShadows,false,"Paged shadows");
        unavailable(s.frameInterpolation,false,"Frame interpolation");
        unavailable(s.orderIndependentTransparency,false,"Order-independent transparency");
        unavailable(s.gpuDrivenRendering,false,"Indirect GPU draw generation");
        unavailable(s.meshletCulling,false,"GPU meshlet culling");
        unavailable(s.denoiser,Denoiser::Basic,"À-trous denoising");
        s.bindlessTextures=true;
    }
    s.textureQuality = TextureQuality(std::clamp(int(s.textureQuality), 0, 4));
    s.globalIllumination = GlobalIllumination(std::clamp(int(s.globalIllumination), 0, 4));
    s.tessellationBackend = TessellationBackend(std::clamp(int(s.tessellationBackend), 0, 2));
    auto originalTexture = s.textureQuality;
    if(textureEdgeLimit(s.textureQuality)>c.maxTextureSize){auto chosen=TextureQuality::Lowest;for(auto tier:{TextureQuality::Lowest,TextureQuality::Low,TextureQuality::Medium,TextureQuality::High,TextureQuality::Ultra})if(textureEdgeLimit(tier)<=c.maxTextureSize&&textureEdgeLimit(tier)<=textureEdgeLimit(originalTexture))chosen=tier;s.textureQuality=chosen;}
    if (s.textureQuality != originalTexture)
        note("Texture quality reduced to maximum driver texture size");
    auto originalShadow = s.shadows;
    while (int(s.shadows) > 0 && std::array{0, 512, 1024, 2048, 4096}[int(s.shadows)] > c.maxTextureSize/2)
        s.shadows = Quality(int(s.shadows) - 1);
    if (s.shadows != originalShadow)
        note("Shadow quality reduced to fit the shared sun/local atlas in the driver texture limit");
    auto number = [&](float &v, float lo, float hi, float fallback) {
        if (!std::isfinite(v)) {
            v = fallback;
            note("Nonfinite setting replaced");
        }
        float n = std::clamp(v, lo, hi);
        if (n != v)
            note("Numeric setting clamped");
        v = n;
    };
    s.directLightSamples = std::clamp(s.directLightSamples, 1, 32);
    number(s.motionBlurStrength, 0, 2, .5f);
    number(s.fogDensity, 0, .2f, .015f);
    number(s.fogHeightFalloff, 0, 2, .12f);
    // A fixed-resolution trace intentionally disables GPU feedback. Keep
    // the same low-end viewport range as the interactive 30 Hz budget.
    const bool adaptiveLow=s.textureQuality==TextureQuality::Lowest &&
        (s.gpuTargetHz==30 || (s.gpuTargetHz==0 && s.gpuProfiling));
    number(s.renderScale,adaptiveLow?.20f:.50f,2,1);
    number(s.sharpening, 0, 1, .15f);
    number(s.temporalWeight, 0, .97f, .9f);
    number(s.bloomThreshold, 0, 20, 1);
    number(s.bloomStrength, 0, 3, .12f);
    number(s.exposureCompensation, -10, 10, 0);
    number(s.exposureAdaptation, .1f, 20, 3);
    number(s.minExposureEV,-12,12,-4);number(s.maxExposureEV,-12,12,4);
    if(s.minExposureEV>s.maxExposureEV){std::swap(s.minExposureEV,s.maxExposureEV);note("Exposure range endpoints swapped");}
    number(s.localExposure,0,1,0);
    s.gpuTargetHz=s.gpuTargetHz<=0?0:std::clamp(s.gpuTargetHz,20,240);
    if (c.nativeDirect3D12 && s.worldRayShadows && s.shadows==Quality::Off) {
        s.worldRayShadows=false;
        note("World-ray shadows require sun shadows");
    }
    if (s.worldRayReflections && s.reflections==Quality::Off) {
        s.worldRayReflections=false;
        note("World rays use the reflection pass and require reflections to be enabled");
    }
    if (s.orderIndependentTransparency && !c.perAttachmentBlend) {
        s.orderIndependentTransparency=false;
        note("Order-independent transparency needs per-attachment blending; sorted blending selected");
    }
    if (s.worldRayShadows && !c.nativeDirect3D12 && c.maxFragmentTextureUnits < 19) {
        s.worldRayShadows = false;
        note("Ray-traced sun shadows need nineteen fragment texture units; shadow maps only");
    }
    if (s.multiBounceIllumination) {
        const bool gather = s.globalIllumination == GlobalIllumination::ScreenSpace ||
                            s.globalIllumination == GlobalIllumination::Hybrid;
        const char *reason = !gather ? "Multi-bounce feedback needs the screen-space gather (ScreenSpace or Hybrid)"
                             : s.illuminationQuality == Quality::Off ? "Multi-bounce feedback needs a nonzero illumination quality"
                             : c.maxFragmentTextureUnits < 18 ? "Multi-bounce feedback needs eighteen fragment texture units"
                                                              : nullptr;
        if (reason) {
            s.multiBounceIllumination = false;
            note(std::string(reason) + "; single-bounce gather selected");
        }
    }
    if (s.worldIllumination) {
        const bool gather = s.globalIllumination == GlobalIllumination::ScreenSpace ||
                            s.globalIllumination == GlobalIllumination::Hybrid;
        const char *reason = !gather ? "The world radiance volume replaces the screen-space gather (ScreenSpace or Hybrid)"
                             : s.illuminationQuality == Quality::Off ? "The world radiance volume needs a nonzero illumination quality"
                             : !c.volumeTargets ? "The world radiance volume needs 3D texture slices as render targets"
                             : c.maxFragmentTextureUnits < 18 ? "The world radiance volume needs eighteen fragment texture units"
                                                              : nullptr;
        if (reason) {
            s.worldIllumination = false;
            note(std::string(reason) + "; the screen-space gather is used");
        }
    }
    if (s.worldIllumination && s.multiBounceIllumination) {
        s.multiBounceIllumination=false;
        note("The world radiance volume supplies its own multi-bounce feedback");
    }
    if (s.denoiser==Denoiser::ATrous && !s.stochasticLighting) {
        s.denoiser=Denoiser::Basic;
        note("The à-trous denoiser requires stochastic direct lighting");
    }
    if (s.screenSpaceRefraction && c.maxFragmentTextureUnits < 20) {
        s.screenSpaceRefraction = false;
        note("Refraction needs twenty fragment texture units; glass keeps plain blending");
    }
    if (s.visibilityBuffer && s.antiAliasing == AntiAliasing::MSAA) {
        s.visibilityBuffer = false;
        note("Identifier textures cannot be resolved per MSAA sample; no visibility buffer is written");
    }
    if (s.bindlessTextures && !c.bindlessTextures) {
        s.bindlessTextures = false;
        note("Bindless textures need ARB_bindless_texture; bound texture units selected");
    }
    if (s.gpuDrivenRendering && !(c.computeShaders && c.shaderStorage && c.indirectDraw && c.instanceStreaming)) {
        s.gpuDrivenRendering = false;
        note("GPU-driven rendering requires storage buffers, indirect draws, and base instances. CPU culling selected.");
    }
    if (s.meshletCulling && !s.gpuDrivenRendering) {
        s.meshletCulling = false;
        note("Meshlet culling runs inside GPU-driven rendering, which is off; whole-mesh culling selected");
    }
    if (s.reservoirLighting) {
        const char *reason = !s.stochasticLighting ? "Reservoir lighting resamples the stochastic light selection"
                             : s.antiAliasing == AntiAliasing::MSAA ? "Reservoir records cannot be stored per MSAA sample"
                             : c.maxFragmentTextureUnits < 18 ? "Reservoir reuse needs eighteen fragment texture units"
                                                              : nullptr;
        if (reason) {
            s.reservoirLighting = false;
            note(std::string(reason) + "; per-pixel light sampling selected");
        }
    }
    number(s.contrast, .1f, 3, 1);
    number(s.saturation, 0, 3, 1);
    number(s.temperature, -1, 1, 0);
    number(s.vignette, 0, 1, 0);
    s.toneMapper = ToneMapper(std::clamp(int(s.toneMapper), 0, 3));
    s.upscaler = Upscaler(std::clamp(int(s.upscaler), 0, 2));
    if (s.upscaler==Upscaler::Temporal) {
        if (!c.temporalAA && !c.nativeDirect3D12) {
            s.upscaler=Upscaler::Spatial;
            note("Temporal upscaling unavailable. Spatial upscaling selected");
        }
    }
    s.denoiser = Denoiser(std::clamp(int(s.denoiser), 0, 1));
    number(s.viewDistance, minimumViewDistance, maximumViewDistance, 200);
    number(s.focusDistance, .2f, 800, 12);
    number(s.focusAdaptation, .1f, 30, 6);
    number(s.aperture, .1f, 16, 2);
    number(s.maximumBlur, 0, 24, 8);
    int aniso = 1;
    for (int n : {2, 4, 8, 16})
        if (n <= s.anisotropy && n <= c.maxAnisotropy && c.anisotropicFiltering)
            aniso = n;
    if (aniso != s.anisotropy)
        note("Anisotropy limited by driver capability");
    s.anisotropy = aniso;
    if (s.tessellationBackend == TessellationBackend::Hardware && !c.hardwareTessellation) {
        s.tessellationBackend = TessellationBackend::Mesh;
        note("Hardware tessellation unavailable; subdivided mesh selected");
    }
    if (s.tessellationBackend == TessellationBackend::Automatic)
        s.tessellationBackend =
            c.hardwareTessellation ? TessellationBackend::Hardware : TessellationBackend::Mesh;
    if (c.nativeDirect3D11) {
        const auto limit = [&](auto& value, auto fallback, const char* feature) {
            if (value==fallback) return;
            value=fallback;
            note(std::string(feature)+" adjusted for the Direct3D 11 renderer");
        };
        if (s.antiAliasing!=AntiAliasing::Off) limit(s.antiAliasing,AntiAliasing::FXAA,"Anti-aliasing");
        if (s.upscaler!=Upscaler::Off) limit(s.upscaler,Upscaler::Off,"Temporal and spatial reconstruction");
        if (s.renderScale>1.f) limit(s.renderScale,1.f,"Render scale");
        if (s.textureQuality==TextureQuality::Ultra) limit(s.textureQuality,TextureQuality::High,"Texture quality");
        if (s.shadows>Quality::Medium) limit(s.shadows,Quality::Medium,"Sun shadow range and resolution");
        // The compatibility resolve has a single-pass Ultra glare kernel.
        // Keep the cheaper existing fallback on the lower game presets.
        if (s.bloom>Quality::Low && s.bloom!=Quality::Ultra)
            limit(s.bloom,Quality::Low,"Bloom quality");
        if (s.globalIllumination!=GlobalIllumination::Off)
            limit(s.globalIllumination,GlobalIllumination::Off,"Global illumination");
        limit(s.reflections,Quality::Off,"Screen-space reflections");
        limit(s.ambientOcclusion,Quality::Off,"Ambient occlusion");
        limit(s.volumetricFog,Quality::Off,"Volumetric fog");
        if (s.depthOfField>Quality::Low) limit(s.depthOfField,Quality::Low,"Four-tap depth of field");
        limit(s.motionBlur,Quality::Off,"Velocity-buffer motion blur");
        limit(s.edgeFusion,Quality::Off,"Edge fusion");
        limit(s.subsurfaceScattering,Quality::Off,"Subsurface blur");
        limit(s.autoExposure,false,"Auto exposure");
        limit(s.localExposure,0.f,"Local exposure");
        limit(s.stochasticLighting,false,"Stochastic lighting");
        limit(s.reservoirLighting,false,"Reservoir lighting");
        limit(s.denoiser,Denoiser::Basic,"Lighting denoiser");
        limit(s.visibilityBuffer,false,"Visibility buffer");
        limit(s.pagedShadows,false,"Paged shadows");
        limit(s.worldRayReflections,false,"World-ray reflections");
        limit(s.worldRayShadows,false,"World-ray shadows");
        limit(s.screenSpaceRefraction,false,"Screen-space refraction");
    }
    return r;
}
namespace {
// Settings added after version 1 share one table so a new key needs a single line here.
struct Toggle { const char *key; bool GraphicsSettings::*member; };
struct Level { const char *key; Quality GraphicsSettings::*member; };
constexpr std::array toggles{
    Toggle{"order_independent_transparency", &GraphicsSettings::orderIndependentTransparency},
    Toggle{"frame_interpolation", &GraphicsSettings::frameInterpolation},
    Toggle{"reservoir_lighting", &GraphicsSettings::reservoirLighting},
    Toggle{"gpu_driven_rendering", &GraphicsSettings::gpuDrivenRendering},
    Toggle{"meshlet_culling", &GraphicsSettings::meshletCulling},
    Toggle{"bindless_textures", &GraphicsSettings::bindlessTextures},
    Toggle{"world_ray_shadows", &GraphicsSettings::worldRayShadows},
    Toggle{"multi_bounce_illumination", &GraphicsSettings::multiBounceIllumination},
    Toggle{"world_illumination", &GraphicsSettings::worldIllumination},
    Toggle{"screen_space_refraction", &GraphicsSettings::screenSpaceRefraction},
    Toggle{"visibility_buffer", &GraphicsSettings::visibilityBuffer},
    Toggle{"paged_shadows", &GraphicsSettings::pagedShadows},
};
constexpr std::array levels{
    Level{"subsurface_scattering", &GraphicsSettings::subsurfaceScattering},
};
template <class E> bool readChoice(const std::string &value, E &out, int last) {
    for (int n = 0; n <= last; n++)
        if (value == name(E(n))) {
            out = E(n);
            return true;
        }
    throw std::runtime_error("Unknown setting enum: " + value);
}
void writeExtended(std::ostream &o, const GraphicsSettings &s) {
    for (const auto &t : toggles)
        o << t.key << '=' << (s.*t.member ? 1 : 0) << '\n';
    for (const auto &l : levels)
        o << l.key << '=' << name(s.*l.member) << '\n';
    o << "upscaler=" << name(s.upscaler) << "\ndenoiser=" << name(s.denoiser) << '\n';
}
bool readExtended(const std::string &key, const std::string &value, GraphicsSettings &s) {
    if (key == "upscaler")
        return readChoice(value, s.upscaler, 2);
    if (key == "denoiser")
        return readChoice(value, s.denoiser, 1);
    for (const auto &t : toggles)
        if (key == t.key) {
            if (value != "0" && value != "1")
                throw std::runtime_error(std::string("Invalid boolean setting: ") + t.key);
            s.*t.member = value == "1";
            return true;
        }
    for (const auto &l : levels)
        if (key == l.key) {
            for (int n = 0; n <= 4; n++)
                if (value == name(Quality(n))) {
                    s.*l.member = Quality(n);
                    return true;
                }
            throw std::runtime_error("Unknown setting enum: " + value);
        }
    return false;
}
} // namespace
void writeSettings(std::ostream &o, const GraphicsSettings &s) {
    o << std::setprecision(9) << "version=1\nanti_aliasing=" << name(s.antiAliasing)
      << "\nmsaa_samples=" << s.msaaSamples << "\ntexture_quality=" << name(s.textureQuality)
      << "\nanisotropy=" << s.anisotropy << "\nshadows=" << name(s.shadows)
      << "\nview_distance=" << s.viewDistance << "\nambient_occlusion=" << name(s.ambientOcclusion)
      << "\ndepth_of_field=" << name(s.depthOfField) << "\nfocus_distance=" << s.focusDistance
      << "\naperture=" << s.aperture << "\nmaximum_blur=" << s.maximumBlur
      << "\nglobal_illumination=" << name(s.globalIllumination)
      << "\nillumination_quality=" << name(s.illuminationQuality)
      << "\nreflections=" << name(s.reflections) << "\nedge_fusion=" << name(s.edgeFusion)
      << "\nterrain_tessellation=" << name(s.terrainTessellation)
      << "\ntessellation_backend=" << name(s.tessellationBackend) << "\nwireframe=" << s.wireframe
      << '\n';
    o << "render_scale=" << s.renderScale << "\nsharpening=" << s.sharpening
      << "\ntemporal_weight=" << s.temporalWeight << "\nbloom=" << name(s.bloom)
      << "\nbloom_threshold=" << s.bloomThreshold << "\nbloom_strength=" << s.bloomStrength
      << "\nauto_exposure=" << s.autoExposure << "\nexposure_compensation=" << s.exposureCompensation
      << "\nexposure_adaptation=" << s.exposureAdaptation << "\nmin_exposure_ev=" << s.minExposureEV << "\nmax_exposure_ev=" << s.maxExposureEV << "\nlocal_exposure=" << s.localExposure << "\ntone_mapper=" << name(s.toneMapper)
      << "\ncontrast=" << s.contrast << "\nsaturation=" << s.saturation
      << "\ntemperature=" << s.temperature << "\nvignette=" << s.vignette
      << "\ngpu_profiling=" << s.gpuProfiling << '\n';
    o << "gpu_target_hz=" << s.gpuTargetHz << "\nworld_ray_reflections=" << s.worldRayReflections << '\n';
    o << "motion_blur=" << name(s.motionBlur) << "\nmotion_blur_strength=" << s.motionBlurStrength
      << "\nvolumetric_fog=" << name(s.volumetricFog) << "\nfog_density=" << s.fogDensity
      << "\nfog_height_falloff=" << s.fogHeightFalloff << '\n';
    o << "stochastic_lighting=" << s.stochasticLighting << "\ndirect_light_samples=" << s.directLightSamples << '\n';
    o << "auto_focus=" << s.autoFocus << "\nfocus_adaptation=" << s.focusAdaptation << '\n';
    writeExtended(o, s);
}
bool saveSettings(const std::filesystem::path &p, const GraphicsSettings &s, std::string &error) {
    try {
        if (p.has_parent_path())
            std::filesystem::create_directories(p.parent_path());
        auto temp = p;
        temp += ".tmp";
        std::ofstream o(temp);
        if (!o)
            throw std::runtime_error("Cannot open settings file");
        writeSettings(o, s);
        o.close();
        if (!o)
            throw std::runtime_error("Settings write failed");
        std::filesystem::rename(temp, p);
        return true;
    } catch (const std::exception &e) {
        error = e.what();
        return false;
    }
}
bool loadSettings(const std::filesystem::path &p, GraphicsSettings &result, std::string &error) {
    std::ifstream in(p);
    if (!in) {
        error = "Cannot read settings";
        return false;
    }
    return readSettings(in, result, error);
}
bool readSettings(std::istream &in, GraphicsSettings &result, std::string &error) {
    try {
        GraphicsSettings s = result;
        std::string line;
        bool version = false;
        size_t size = 0;
        auto parseEnum = []<class E>(const std::string &v, E &out, int max) {
            for (int n = 0; n <= max; n++)
                if (v == name(E(n))) {
                    out = E(n);
                    return;
                }
            throw std::runtime_error("Unknown setting enum: " + v);
        };
        auto integer = [](const std::string &v) {
            size_t n = 0;
            int x = std::stoi(v, &n);
            if (n != v.size())
                throw std::runtime_error("Invalid integer setting");
            return x;
        };
        auto real = [](const std::string &v) {
            size_t n = 0;
            float x = std::stof(v, &n);
            if (n != v.size() || !std::isfinite(x))
                throw std::runtime_error("Invalid float setting");
            return x;
        };
        while (std::getline(in, line)) {
            size += line.size();
            if (size > 65536)
                throw std::runtime_error("Settings file too large");
            if (line.empty() || line[0] == '#')
                continue;
            auto equal = line.find('=');
            if (equal == std::string::npos)
                throw std::runtime_error("Expected key=value");
            auto key = line.substr(0, equal), v = line.substr(equal + 1);
            if (!v.empty() && v.back() == '\r')
                v.pop_back();
            if (key == "version") {
                if (integer(v) != 1)
                    throw std::runtime_error("Unsupported settings version");
                version = true;
            } else if (key == "anti_aliasing")
                parseEnum(v, s.antiAliasing, 4);
            else if (key == "msaa_samples")
                s.msaaSamples = integer(v);
            else if (key == "texture_quality")
                parseEnum(v, s.textureQuality, 4);
            else if (key == "anisotropy")
                s.anisotropy = integer(v);
            else if (key == "view_distance")
                s.viewDistance = real(v);
            else if (key == "auto_focus") {
                int value = integer(v);
                if (value != 0 && value != 1) throw std::runtime_error("invalid autofocus boolean");
                s.autoFocus = value;
            } else if (key == "focus_adaptation")
                s.focusAdaptation = real(v);
            else if (key == "focus_distance")
                s.focusDistance = real(v);
            else if (key == "aperture")
                s.aperture = real(v);
            else if (key == "maximum_blur")
                s.maximumBlur = real(v);
            else if (key == "shadows")
                parseEnum(v, s.shadows, 4);
            else if (key == "ambient_occlusion")
                parseEnum(v, s.ambientOcclusion, 4);
            else if (key == "depth_of_field")
                parseEnum(v, s.depthOfField, 4);
            else if (key == "global_illumination")
                parseEnum(v, s.globalIllumination, 4);
            else if (key == "illumination_quality")
                parseEnum(v, s.illuminationQuality, 4);
            else if (key == "stochastic_lighting")
                { int b=integer(v); if(b!=0&&b!=1)throw std::runtime_error("Invalid lighting boolean"); s.stochasticLighting=b!=0; }
            else if (key == "direct_light_samples")
                s.directLightSamples = integer(v);
            else if (key == "gpu_target_hz")
                s.gpuTargetHz = integer(v);
            else if (key == "world_ray_reflections") {
                const int b=integer(v);
                if (b!=0 && b!=1) throw std::runtime_error("Invalid world reflection boolean");
                s.worldRayReflections=b!=0;
            }
            else if (key == "reflections")
                parseEnum(v, s.reflections, 4);
            else if (key == "edge_fusion")
                parseEnum(v, s.edgeFusion, 4);
            else if (key == "terrain_tessellation")
                parseEnum(v, s.terrainTessellation, 4);
            else if (key == "tessellation_backend")
                parseEnum(v, s.tessellationBackend, 2);
            else if (key == "render_scale")
                s.renderScale = real(v);
            else if (key == "sharpening")
                s.sharpening = real(v);
            else if (key == "temporal_weight")
                s.temporalWeight = real(v);
            else if (key == "bloom")
                parseEnum(v, s.bloom, 4);
            else if (key == "bloom_threshold")
                s.bloomThreshold = real(v);
            else if (key == "bloom_strength")
                s.bloomStrength = real(v);
            else if (key == "auto_exposure" || key == "gpu_profiling") {
                int value = integer(v);
                if (value != 0 && value != 1)
                    throw std::runtime_error("invalid boolean");
                if (key == "auto_exposure")
                    s.autoExposure = value;
                else
                    s.gpuProfiling = value;
            } else if (key == "exposure_compensation")
                s.exposureCompensation = real(v);
            else if (key == "exposure_adaptation")
                s.exposureAdaptation = real(v);
            else if(key=="min_exposure_ev")s.minExposureEV=real(v);
            else if(key=="max_exposure_ev")s.maxExposureEV=real(v);
            else if(key=="local_exposure")s.localExposure=real(v);
            else if (key == "tone_mapper")
                parseEnum(v, s.toneMapper, 3);
            else if (key == "contrast")
                s.contrast = real(v);
            else if (key == "saturation")
                s.saturation = real(v);
            else if (key == "temperature")
                s.temperature = real(v);
            else if (key == "vignette")
                s.vignette = real(v);
            else if (key == "motion_blur")
                parseEnum(v, s.motionBlur, 4);
            else if (key == "motion_blur_strength")
                s.motionBlurStrength = real(v);
            else if (key == "volumetric_fog")
                parseEnum(v, s.volumetricFog, 4);
            else if (key == "fog_density")
                s.fogDensity = real(v);
            else if (key == "fog_height_falloff")
                s.fogHeightFalloff = real(v);
            else if (key == "wireframe") {
                int b = integer(v);
                if (b != 0 && b != 1)
                    throw std::runtime_error("Invalid boolean setting");
                s.wireframe = b;
            } else
                readExtended(key, v, s);
        }
        if (in.bad())
            throw std::runtime_error("Settings read failed");
        if (!version)
            throw std::runtime_error("Missing settings version");
        result = s;
        return true;
    } catch (const std::exception &e) {
        error = e.what();
        return false;
    }
}
} // namespace rf::gfx

extern "C" const char *frontier_engine_version() {
    return rf::gfx::Version;
}
