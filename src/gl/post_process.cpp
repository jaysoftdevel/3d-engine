#include <frontier/detail/driving_shutter.hpp>
#include "../internal.hpp"
#include "../render_graph.hpp"

namespace rf::gfx {

using namespace vl;

void Renderer::Impl::projectionTerms(unsigned p, bool xy) {
    // Perspective depth reconstruction needs only these projection entries, not a full inverse matrix multiply.
    if (xy)
        gl.Uniform4f(uniform(p, "projectionXY"), projection.m[0], projection.m[5], projection.m[8],
                     projection.m[9]);
    gl.Uniform2f(uniform(p, "depthTerms"), projection.m[10], projection.m[14]);
}
void Renderer::Impl::fullscreen(unsigned p, unsigned fbo,int targetWidth,int targetHeight) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl.Viewport(0, 0, targetWidth?targetWidth:width, targetHeight?targetHeight:height);
    gl.UseProgram(p);
    gl.BindVertexArray(fullscreenVao);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    stats.drawCalls++;
    stats.postPasses++;
}
unsigned Renderer::Impl::antialias(unsigned source) {
    const bool spatial=spatialUpscaling();
    if (settings().antiAliasing == AntiAliasing::TAA) {
        if (spatial) spatialUpscale(source);
        else presentTemporal(source);
        return source;
    }

    auto metrics = [&](unsigned p) {
        gl.UseProgram(p);
        gl.Uniform4f(uniform(p, "rtMetrics"), 1.f / width, 1.f / height, width, height);
    };
    if (settings().antiAliasing == AntiAliasing::SMAA) {
        gl.ClearColor(0, 0, 0, 0);
        gl.BindFramebuffer(GL_FRAMEBUFFER, edges.fbo);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        metrics(smaaEdgeProgram);
        sampler(smaaEdgeProgram, "source", source, 0);
        fullscreen(smaaEdgeProgram, edges.fbo);
        gl.BindFramebuffer(GL_FRAMEBUFFER, weights.fbo);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        metrics(smaaWeightProgram);
        sampler(smaaWeightProgram, "edgesTex", edges.texture, 0);
        sampler(smaaWeightProgram, "areaTex", smaaArea, 1);
        sampler(smaaWeightProgram, "searchTex", smaaSearch, 2);
        fullscreen(smaaWeightProgram, weights.fbo);
        metrics(smaaBlendProgram);
        sampler(smaaBlendProgram, "source", source, 0);
        sampler(smaaBlendProgram, "blendTex", weights.texture, 1);
        gl.BindFramebuffer(GL_FRAMEBUFFER, spatial ? upscaleSource.fbo : outputFramebuffer());
        gl.Viewport(0, 0, spatial ? width : outputWidth, spatial ? height : outputHeight);
        gl.UseProgram(smaaBlendProgram);
        gl.BindVertexArray(fullscreenVao);
        gl.DrawArrays(GL_TRIANGLES, 0, 3);
        stats.drawCalls++;
        stats.postPasses++;
        if (spatial)
            spatialUpscale(upscaleSource.texture);
        return source;
    }
    unsigned p = settings().antiAliasing == AntiAliasing::FXAA ? fxaaProgram : upscaleProgram;
    if (spatial && p == upscaleProgram) {
        spatialUpscale(source);
        return source;
    }
    // Spatial upscaling filters at render resolution first so edge detection sees the unscaled image.
    const int targetWidth = spatial ? width : outputWidth, targetHeight = spatial ? height : outputHeight;
    gl.UseProgram(p);
    sampler(p, "source", source, 0);
    gl.Uniform2f(uniform(p, "pixel"), 1.f / width, 1.f / height);
    scalar(p, "sharpening", settings().sharpening);
    scalar(p, "edgeStrength", 0.f);
    integer(p, "sameSize", width == targetWidth && height == targetHeight);
    gl.BindFramebuffer(GL_FRAMEBUFFER, spatial ? upscaleSource.fbo : outputFramebuffer());
    gl.Viewport(0, 0, targetWidth, targetHeight);
    gl.UseProgram(p);
    gl.BindVertexArray(fullscreenVao);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    stats.drawCalls++;
    stats.postPasses++;
    if (spatial)
        spatialUpscale(upscaleSource.texture);
    return source;
}
void Renderer::Impl::uploadLensFlares(unsigned program) {
    constexpr unsigned maxFlares = 6;
    struct Candidate {
        std::array<float,4> sample, appearance;
    };
    std::array<Candidate,maxFlares> chosen{};
    unsigned count=0;
    const auto smooth=[](float x) {
        const float t=std::clamp(x,0.f,1.f);
        return t*t*(3.f-2.f*t);
    };
    const float aspect=float(outputWidth)/outputHeight;
    for (const auto& light:lights) {
        if (light.type!=LightType::Spot || light.lensFlare<=0.f || light.intensity<=0.f) continue;
        const V3 toEye=camera.position-light.position;
        const float range=length(toEye);
        const float viewDepth=-transformPoint(view,light.position).z;
        if (range<.20f || range>=light.radius || viewDepth<=camera.nearPlane*1.1f) continue;
        const V3 direction=toEye/range;
        const float edge=std::cos(light.outerCone), core=std::cos(light.innerCone);
        const float cone=smooth((dot(normalized(light.direction),direction)-edge)/std::max(.0001f,core-edge));
        if (cone<=0.f) continue;
        const auto clip=transformPoint(vp,light.position);
        const float u=clip.x*.5f+.5f-jitter[0], v=clip.y*.5f+.5f-jitter[1];
        const float screen=smooth(std::min({u,v,1.f-u,1.f-v})/.055f);
        const float distanceFade=smooth((light.radius-range)/(light.radius*.32f));
        const float strength=light.lensFlare*cone*screen*distanceFade/(1.f+.012f*range*range);
        if (strength<.001f || clip.z < -1.f || clip.z>=1.f) continue;
        const float radius=std::clamp(projection.m[5]*light.sourceRadiusMetres/(2.f*viewDepth),.003f,.040f);
        // Keep the occlusion sample in the jittered depth space and the flare
        // origin in display space. Bias by the physical emitter radius.
        const V3 closer=light.position+direction*std::clamp(light.sourceRadiusMetres*.60f,.015f,.075f);
        const float depth=transformPoint(vp,closer).z*.5f+.5f;
        const Candidate c{{u,v,depth,radius},{light.color.r,light.color.g,light.color.b,strength}};
        auto it=chosen.begin();
        while (it!=chosen.begin()+count && it->appearance[3]>=strength) ++it;
        if (it==chosen.end()) continue;
        if (count<maxFlares) ++count;
        std::move_backward(it,chosen.begin()+count-1,chosen.begin()+count);
        *it=c;
    }
    integer(program,"lensFlareCount",int(count));
    stats.lensFlareSources=count;
    if (!count) return;
    std::array<float,maxFlares*4> samples{},appearance{};
    for (unsigned i=0;i<count;++i) {
        std::copy(chosen[i].sample.begin(),chosen[i].sample.end(),samples.begin()+4*i);
        std::copy(chosen[i].appearance.begin(),chosen[i].appearance.end(),appearance.begin()+4*i);
    }
    gl.Uniform4fv(uniform(program,"flareSamples[0]"),count,samples.data());
    gl.Uniform4fv(uniform(program,"flareColor[0]"),count,appearance.data());
    gl.Uniform2f(uniform(program,"flareJitter"),jitter[0],jitter[1]);
    scalar(program,"flareAspect",aspect);
}

void Renderer::Impl::postProcessScene(unsigned source,float farDistance) {
    using I=graph::Image;
    const auto [postWidth,postHeight]=postDimensions();
    const auto aa=settings().antiAliasing;
    // MSAA has already been resolved. At native size the unsharpened
    // non-temporal presentation shader would simply copy the tone map.
    const bool direct=postWidth==outputWidth && postHeight==outputHeight &&
        aa!=AntiAliasing::TAA && aa!=AntiAliasing::FXAA && aa!=AntiAliasing::SMAA &&
        settings().sharpening<=0.f;
    const auto& effect=environment.speedEffects;
    const float shutter=camera.optics?camera.optics->shutterSeconds:settings().motionBlurStrength/60.f;
    const float fraction=std::clamp(shutter*environment.motionBlurScale /
        std::max(1.f/360.f,environment.deltaSeconds),0.f,detail::shutterFractionLimit(environment.speedEffects.travel));
    bool shutterActive=settings().motionBlur!=Quality::Off && historyValid && fraction>0.f;
    // A speed streak can recover the sharp pre-shutter subject even when
    // motion vectors vanish. Keep the full lens chain during those shots.
    const bool speedActive=effect.radialBlur>.001f || effect.peripheralStreaks>.001f || effect.vignette>.001f;
    if (shutterActive && !speedActive && !customMaterialShader && !terrainRequested && scatterCommands.empty() &&
        hairCommands.empty() && jitter==previousJitter && vp.m==previousVP.m) {
        // Only opaque geometry writes motion. Do not elide the blur while
        // a tire compresses, plants sway, water ripples or a model moves.
        shutterActive=std::any_of(cameraOpaqueOrder.begin(),cameraOpaqueOrder.end(),[&](std::size_t i) {
            const auto& draw=prepared[i];
            const auto& m=draw.source->material;
            const auto& instance=draw.instance;
            return m.windStrength!=0.f || (m.waterMotion!=WaterMotion::Still && m.waveStrength>0.f) ||
                (instance.normal[3]>0.f && instance.normal[7]!=instance.normal[11]) ||
                instance.model.m!=instance.previous.m;
        });
    }
    const float limit=settings().maximumBlur*float(postHeight)/float(outputHeight)*
        (camera.optics?camera.optics->defocusScale:1.f);
    const bool lens=settings().depthOfField!=Quality::Off && limit>.52f &&
        (camera.optics || settings().aperture>0.f);
    // With a known focus and no intervening filter we can gather just
    // out-of-focus pixels in the final resolve. The original source stays
    // available for bloom. Keep the dedicated chain for animated GPU focus
    // and boost effects. Fusion reads sharp neighbours before the lens.
    const bool inlineLens=lens && !speedActive &&
        camera.optics && camera.optics->focusDistanceMetres.has_value();
    const auto plan=graph::postPlan({
        .temporal=aa==AntiAliasing::TAA,
        .exposure=true, // Also invalidates adaptation on a change to manual exposure.
        .bloom=bloomHalo.fbo && settings().bloomStrength>0.f && environment.bloomScale>0.f,
        .motion=shutterActive,
        .lens=lens && !inlineLens,
        .speed=speedActive,
        .present=!direct,.postWidth=unsigned(postWidth),.postHeight=unsigned(postHeight)});
    // At most two full-sized scratch targets: each filter reads the
    // previous filter, and the sharp input and temporal histories stay pinned.
    std::array<I,2> owners{I::Count,I::Count};
    auto buffer=[&](I stage)->const TargetBuffer& {
        const auto physical=plan.storage(stage);
        for (unsigned i=0;i<owners.size();++i) {
            if (owners[i]!=I::Count && owners[i]!=physical) continue;
            owners[i]=physical;
            auto& out=postScratch[i];
            if (!out.fbo) out=target(GL_RGBA16F,GL_RGBA,postWidth,postHeight);
            if (physical!=stage) {
                ++stats.graphAliases;
                stats.graphReusedBytes+=std::uint64_t(postWidth)*postHeight*8u;
            }
            return out;
        }
        throw std::logic_error("Post graph exceeded the HDR target budget");
    };
    unsigned current=source,sharp=source,bloom=0;
    plan.execute([&](I stage) {
        switch (stage) {
        case I::Temporal: sharp=current=temporalResolve(source); break;
        case I::Exposure: measureExposure(sharp); break;
        case I::Motion: current=shutterBlur(current,fraction,buffer(stage)); break;
        case I::Lens: current=lensBlur(current,farDistance,buffer(stage)); break;
        case I::Speed: current=applySpeedEffects(current,sharp,buffer(stage)); break;
        case I::Bloom: bloom=drawBloom(sharp); break;
        case I::Display: mapDisplay(current,bloom,direct,inlineLens); break;
        case I::Present: antialias(display.texture); break;
        default: throw std::logic_error("Invalid OpenGL post pass");
        }
    });
    stats.graphPasses+=plan.size();
}
unsigned Renderer::Impl::lensBlur(unsigned current,float farDistance,const TargetBuffer& output) {
    const auto [postWidth,postHeight]=postDimensions();
    const bool fixedFocus=camera.optics && camera.optics->focusDistanceMetres.has_value();
    const float focusDistance=fixedFocus?*camera.optics->focusDistanceMetres:settings().focusDistance;
    const bool autofocus=settings().autoFocus && !fixedFocus;
    if (autofocus) {
        unsigned next = 1 - focusIndex;
        gl.UseProgram(focusProgram);
        sampler(focusProgram, "depthMap", sceneDepth, 0);
        sampler(focusProgram, "previous", focus[focusIndex].texture, 1);
        projectionTerms(focusProgram, false);
        gl.Uniform2f(uniform(focusProgram, "pixel"), 1.f / width, 1.f / height);
        scalar(focusProgram, "farDistance", farDistance);
        scalar(focusProgram, "dt", std::clamp(environment.deltaSeconds, 0.f, .25f));
        scalar(focusProgram, "speed", settings().focusAdaptation);
        integer(focusProgram, "valid", focusValid);
        gl.BindFramebuffer(GL_FRAMEBUFFER, focus[next].fbo);
        gl.Viewport(0, 0, 1, 1);
        gl.BindVertexArray(fullscreenVao);
        gl.DrawArrays(GL_TRIANGLES, 0, 3);
        ++stats.drawCalls;
        ++stats.postPasses;
        focusIndex = next;
        focusValid = true;
    }
    gl.UseProgram(dofProgram);
    sampler(dofProgram, "source", current, 0);
    sampler(dofProgram, "depthMap", sceneDepth, 1);
    projectionTerms(dofProgram, false);
    sampler(dofProgram, "focusMap", focus[focusIndex].texture, 2);
    integer(dofProgram, "autoFocus", autofocus);
    scalar(dofProgram, "focusDistance", focusDistance);
    integer(dofProgram, "physicalLens", camera.optics.has_value());
    if (camera.optics) {
        scalar(dofProgram, "lensFocalLength", camera.optics->focalLengthMetres);
        scalar(dofProgram, "lensFNumber", camera.optics->fNumber);
        scalar(dofProgram, "lensSensorHeight", camera.optics->sensorHeightMetres);
        scalar(dofProgram, "imageHeight",float(postHeight)*camera.optics->defocusScale);
    }
    scalar(dofProgram, "aperture", settings().aperture);
    const float radiusScale=camera.optics?camera.optics->defocusScale:1.f;
    scalar(dofProgram,"distantBlur",camera.optics?camera.optics->distanceBlurPixels*radiusScale*float(postHeight)/1080.f:0.f);
    scalar(dofProgram,"maxBlur",settings().maximumBlur*radiusScale*float(postHeight)/float(outputHeight));
    integer(dofProgram,"samples",effectSamples(std::array{0,8,16,24,32}[int(settings().depthOfField)],8));
    gl.Uniform2f(uniform(dofProgram,"pixel"),1.f/postWidth,1.f/postHeight);
    gl.Uniform2f(uniform(dofProgram,"sceneJitter"),jitter[0],jitter[1]);
    fullscreen(dofProgram,output.fbo,postWidth,postHeight);
    return output.texture;
}
void Renderer::Impl::mapDisplay(unsigned current,unsigned bloom,bool direct,bool inlineLens) {
    const auto [postWidth,postHeight]=postDimensions();
    gl.UseProgram(tonemapProgram);
    if (inlineLens) {
        const auto& optics=*camera.optics;
        const float subject=std::max(.08f,*optics.focusDistanceMetres);
        const float f=optics.focalLengthMetres;
        const float scale=.5f*f*f*float(postHeight)/std::max(1.e-7f,
            optics.fNumber*(subject-f)*optics.sensorHeightMetres);
        gl.Uniform2f(uniform(tonemapProgram,"fixedLens"),subject,scale*optics.defocusScale);
        projectionTerms(tonemapProgram,false);
        scalar(tonemapProgram,"distantBlur",optics.distanceBlurPixels*optics.defocusScale*float(postHeight)/1080.f);
        scalar(tonemapProgram,"maxBlur",settings().maximumBlur*optics.defocusScale*float(postHeight)/float(outputHeight));
        integer(tonemapProgram,"samples",effectSamples(std::array{0,8,16,24,32}[int(settings().depthOfField)],8));
    } else gl.Uniform2f(uniform(tonemapProgram,"fixedLens"),0.f,0.f);
    const auto& rain=camera.windshield;
    gl.Uniform4f(uniform(tonemapProgram,"windshieldOptions"),rain.coverage,rain.flowPhase,rain.crosswind,rain.airSpeed);
    scalar(tonemapProgram,"windshieldWiper",rain.wiperPhase);
    if (rain.coverage>.001f || rain.wiperPhase>=0.f) {
        gl.Uniform4fv(uniform(tonemapProgram,"windshieldUpper"),1,rain.upper.data());
        gl.Uniform4fv(uniform(tonemapProgram,"windshieldLower"),1,rain.lower.data());
    }
    sampler(tonemapProgram, "source", current, 0);
    sampler(tonemapProgram, "depthMap", sceneDepth, 1);
    sampler(tonemapProgram, "normalMap", sceneNormal, 2);
    sampler(tonemapProgram, "bloomMap", bloom, 3);
    sampler(tonemapProgram, "exposureMap", exposure[exposureIndex].texture, 4);
    sampler(tonemapProgram,"luminanceMap",luminance.texture,5);scalar(tonemapProgram,"localExposure",settings().localExposure);
    scalar(tonemapProgram, "bloomTier", float(settings().bloom));
    scalar(tonemapProgram, "bloomStrength", bloom?settings().bloomStrength*environment.bloomScale:0.f);
    scalar(tonemapProgram, "exposureEV", settings().exposureCompensation+environment.exposureBiasEV +
        (camera.optics && camera.optics->physicalExposure ? float(std::log2(camera.optics->exposureMultiplier())) : 0));
    integer(tonemapProgram, "autoExposure", exposureValid);
    integer(tonemapProgram, "refinedMeter",settings().illuminationQuality==Quality::Ultra);
    integer(tonemapProgram, "toneMapper", int(settings().toneMapper));
    scalar(tonemapProgram, "contrast", settings().contrast);
    scalar(tonemapProgram, "saturation", settings().saturation);
    scalar(tonemapProgram, "temperature", settings().temperature);
    const auto& grade=environment.daylightGrade;
    gl.Uniform4f(uniform(tonemapProgram,"daylightGrade"),grade.strength,grade.wetness,grade.lowSun,grade.finish);
    scalar(tonemapProgram, "vignette", settings().vignette);
    scalar(tonemapProgram, "fusion", std::array{0.f, .15f, .3f, .5f, .7f}[int(settings().edgeFusion)]);
    gl.Uniform2f(uniform(tonemapProgram,"pixel"),1.f/postWidth,1.f/postHeight);
    gl.Uniform2f(uniform(tonemapProgram,"sceneJitter"),jitter[0],jitter[1]);
    uploadLensFlares(tonemapProgram);
    fullscreen(tonemapProgram,direct?outputFramebuffer():display.fbo,postWidth,postHeight);
}

} // namespace rf::gfx
