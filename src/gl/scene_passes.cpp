#include "../internal.hpp"
#include "../render_graph.hpp"
#include "../shaders.hpp"
#include "../scatter_shader.hpp"

namespace rf::gfx {

using namespace vl;

unsigned Renderer::Impl::inspectionProgram(unsigned geometry) {
    const auto stage=environment.inspectionStage;
    const unsigned mode=stage<InspectionStage::Vertex?0u:stage==InspectionStage::Vertex?1u:2u;
    auto& pass=inspectionPrograms[geometry][mode];
    if (!pass.linked()) pass.prepare(gl,[this,geometry,mode] {
        std::string fragment=mode==0?shader::inspectionFlat:mode==1?shader::inspectionNormals:shader::sceneFragment;
        if (mode==2) fragment.insert(fragment.find('\n')+1,"#define JSD_INSPECTION_SURFACE\n");
        if (geometry==1) return program(shader::tessVertex,fragment,shader::tessControl,shader::tessEvaluation);
        if (geometry==2) return program(lighting::scatterVertex,fragment);
        return program(mode==0?shader::inspectionVertex:shader::meshVertex,fragment);
    });
    return pass;
}

unsigned Renderer::Impl::drawTransparency(unsigned source) {
    if (transparentOrder.empty() && particleCommands.empty()) return source;
    prepareParticles();
    if (transparentOrder.empty() && particleOrder.empty()) return source;

    const bool colorChanged=transparentColor!=source;
    if (colorChanged) {
        gl.BindFramebuffer(GL_FRAMEBUFFER,transparentFbo);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,source,0);
        transparentColor=source;
    }
    if (particleColorFbo || !particleOrder.empty()) {
        const bool create=particleColorFbo==0;
        if (create) gl.GenFramebuffers(1,&particleColorFbo);
        if (create || colorChanged) {
            gl.BindFramebuffer(GL_FRAMEBUFFER,particleColorFbo);
            gl.FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,source,0);
            if (create && !compactScene)
                gl.FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0+1,GL_TEXTURE_2D,sceneSurface,0);
            if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
                throw std::runtime_error("Particle color framebuffer incomplete");
        }
    }
    gl.DepthMask(0);
    gl.Enable(GL_BLEND);

    // Write the reactive channel while shading transparent triangles.
    // Custom shader replacements may omit this output, so keep the
    // compatibility draw for them. Particles already write their own mask.
    const bool maskNeeded=!transparentOrder.empty() &&
        (settings().antiAliasing==AntiAliasing::TAA || settings().motionBlur!=Quality::Off);
    const bool inlineMask=maskNeeded && !customMaterialShader && caps.perAttachmentBlend;
    const auto outputs=[&](bool oit) {
        const unsigned targets[]{GL_COLOR_ATTACHMENT0,oit?GL_COLOR_ATTACHMENT0+1u:0u,
                                 GL_COLOR_ATTACHMENT0+(oit?2u:1u)};
        gl.DrawBuffers(inlineMask?3:oit?2:1,targets);
        if (inlineMask) gl.BlendFunci(2,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    };
    if (inlineMask) gl.ColorMaski(2,0,0,0,1);
    const bool weighted=orderIndependent();
    const bool refracting=refractionActive();
    const std::span<const std::size_t> meshes=transparentOrder;
    const auto meshDepth=[&](std::size_t i) { return prepared[meshes[i]].sortDepth; };
    const auto weightedAt=[&](std::size_t i) {
        const auto& draw=*prepared[meshes[i]].source;
        const auto& material=draw.material;
        return weighted && !draw.contactOcclusion && material.alphaMode==AlphaMode::Blend &&
            !(refracting && refractsGlass(material));
    };
    const auto drawWeighted=[&](std::span<const std::size_t> group) {
        float left=1.f,right=-1.f,bottom=1.f,top=-1.f;
        bool clipped=false;
        for (const auto i:group) {
            const auto& box=prepared[i].bounds;
            const auto& h=box.halfExtent;
            for (float x:{-h.x,h.x}) for (float y:{-h.y,h.y}) for (float z:{-h.z,h.z}) {
                const V3 p=box.center+V3{x,y,z};
                if (dot(p-camera.position,camera.direction)<=camera.nearPlane) {
                    clipped=true;
                    continue;
                }
                const V3 v=transformPoint(vp,p);
                left=std::min(left,v.x);
                right=std::max(right,v.x);
                bottom=std::min(bottom,v.y);
                top=std::max(top,v.y);
            }
            if (clipped) break;
        }
        const auto pixel=[](float ndc,int size) { return (.5f+.5f*std::clamp(ndc,-1.f,1.f))*float(size); };
        const int x0=clipped?0:std::max(0,int(std::floor(pixel(left,width)))-1);
        const int y0=clipped?0:std::max(0,int(std::floor(pixel(bottom,height)))-1);
        const int x1=clipped?width:std::min(width,int(std::ceil(pixel(right,width)))+1);
        const int y1=clipped?height:std::min(height,int(std::ceil(pixel(top,height)))+1);
        if (x1<=x0 || y1<=y0) return;
        gl.Enable(0x0C11); // GL_SCISSOR_TEST
        gl.Scissor(x0,y0,x1-x0,y1-y0);
        gl.BindFramebuffer(GL_FRAMEBUFFER,oitFbo);
        outputs(true);
        const float cleared[4]{0,0,0,0}, uncovered[4]{1,1,1,1};
        gl.ClearBufferfv(0x1800,0,cleared);
        gl.ClearBufferfv(0x1800,1,uncovered);
        gl.BlendFunci(0,GL_ONE,GL_ONE);
        gl.BlendFunci(1,0,0x0301);
        drawCommands(oitSceneProgram,vp,false,true,false,group);

        gl.BindFramebuffer(GL_FRAMEBUFFER,transparentFbo);
        gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
        gl.Disable(0x0B71);
        gl.BlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
        gl.UseProgram(oitCompositeProgram);
        sampler(oitCompositeProgram,"accum",oitAccum,0);
        sampler(oitCompositeProgram,"reveal",oitReveal,1);
        fullscreen(oitCompositeProgram,transparentFbo);
        gl.Disable(0x0C11);
        stats.orderIndependentTransparency=true;
    };
    // Composite each weighted group at its position among the ordered glass, glow and spray layers.
    std::size_t mesh=0,particle=0;
    while (mesh<meshes.size() || particle<particleOrder.size()) {
        const auto meshFirst=[&] {
            return mesh<meshes.size() && (particle==particleOrder.size() || meshDepth(mesh)>=particleOrder[particle].first);
        };
        if (meshFirst()) {
            const auto first=mesh++;
            const bool groupWeighted=weightedAt(first);
            while (meshFirst() && weightedAt(mesh)==groupWeighted) ++mesh;
            const auto group=meshes.subspan(first,mesh-first);
            gl.Enable(0x0B71);
            if (groupWeighted) drawWeighted(group);
            else {
                gl.BindFramebuffer(GL_FRAMEBUFFER,transparentFbo);
                outputs(false);
                drawCommands(surfaceProgram(),vp,false,true,false,group);
            }
        } else {
            const auto first=particle++;
            while (particle<particleOrder.size() && !meshFirst()) ++particle;
            drawParticles(first,particle-first);
        }
    }

    gl.Disable(GL_BLEND);
    if (inlineMask) gl.ColorMaski(2,1,1,1,1);
    if (maskNeeded && !inlineMask) {
        gl.BindFramebuffer(GL_FRAMEBUFFER,sceneFbo);
        const unsigned reactiveOutputs[]{0,0,GL_COLOR_ATTACHMENT0+2};
        gl.DrawBuffers(3,reactiveOutputs);
        gl.ColorMask(0,0,0,1);
        gl.Enable(GL_BLEND);
        gl.BlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
        drawCommands(reactiveProgram,vp,false,true);
        gl.Disable(GL_BLEND);
        gl.ColorMask(1,1,1,1);
    }
    gl.DepthMask(1);
    gl.Disable(0x0B71);
    return source;
}

void Renderer::Impl::drawOpaqueScene(float farDistance) {
    const int colorCount=sceneColorCount();
    const bool timeGeometry=beginProfile(ProfilePass::Geometry);
    gl.Disable(GL_BLEND);gl.Enable(0x0B71);gl.DepthFunc(0x0201);gl.DepthMask(1);
    gl.PolygonMode(0x0408,settings().wireframe?0x1B01:0x1B02);
    gl.BindFramebuffer(GL_FRAMEBUFFER, msaaFbo ? msaaFbo : sceneFbo);
    gl.Viewport(0, 0, width, height);
    unsigned outputs[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1, GL_COLOR_ATTACHMENT0 + 2,
                          GL_COLOR_ATTACHMENT0 + 3,GL_COLOR_ATTACHMENT0 + 4,GL_COLOR_ATTACHMENT0 + 5,
                          GL_COLOR_ATTACHMENT0 + 6};
    gl.DrawBuffers(colorCount, outputs);
    gl.ClearColor(0,0,0,0);
    gl.Clear(GL_COLOR_BUFFER_BIT | 0x100);
    if (msaaFbo)
        gl.Enable(0x809D);
    else
        gl.Disable(0x809D);
    if (environment.inspectionStage<InspectionStage::Lighting) {
        depthPrepassed=visibilityValid=contactDepthValid=false;
        drawCommands(inspectionProgram(),vp,false);
        if (terrainRequested) drawTerrain(false);
        drawScatter(false);
        gl.PolygonMode(0x0408,0x1B02);
        gl.Disable(0x0B71);
        finishProfile(ProfilePass::Geometry,timeGeometry);
        return;
    }
    const bool rays=rtShadowsActive();
    const bool contacts=environment.contactShadows && shadowFbo && ((settings().shadows==Quality::Medium && environment.sunIntensity>0.f) ||
        std::ranges::any_of(lights,[](const Light& light) { return light.intensity>0.f && light.contactShadowReach>=.08f; }));
    const bool sampleDepth=contactDepthFbo && (rays || visibilityFbo || contacts);
    depthPrepassed = !compactScene && !settings().wireframe && !customMaterialShader &&
        (sampleDepth || adaptiveCameraDepth || terrainRequested || !scatterCommands.empty());
    if (depthPrepassed) {
        gl.DrawBuffer(0);
        countDraws = false;
        drawCommands(shadowProgram, vp, false, false, true);
        if (terrainRequested) drawTerrain(false,true);
        drawScatter(false,true);
        countDraws = true;
        stats.opaqueDepthPrepass=true;
        gl.DrawBuffers(colorCount,outputs);
        if (sampleDepth) {
            // These passes read an immutable copy. The final depth stays attached to the main scene.
            gl.BindFramebuffer(0x8CA8,msaaFbo?msaaFbo:sceneFbo);
            gl.BindFramebuffer(0x8CA9,contactDepthFbo);
            gl.BlitFramebuffer(0,0,width,height,0,0,width,height,0x100,0x2600);
            gl.BindFramebuffer(GL_FRAMEBUFFER,msaaFbo?msaaFbo:sceneFbo);
            contactDepthValid=contacts;
            ++stats.opaqueDepthCopies;
        }
    }
    if (visibilityActive()) {
        drawVisibility();
        gl.BindFramebuffer(GL_FRAMEBUFFER,msaaFbo?msaaFbo:sceneFbo);
        gl.Viewport(0, 0, width, height);
        gl.DrawBuffers(colorCount, outputs);
        gl.DepthFunc(0x0201);
        gl.DepthMask(1);
    } else
        visibilityValid = false;
    if (depthPrepassed && rays) {
        traceRtShadows();
        gl.BindFramebuffer(GL_FRAMEBUFFER,msaaFbo?msaaFbo:sceneFbo);
        gl.Viewport(0, 0, width, height);
        gl.DrawBuffers(colorCount, outputs);
    }
    stats.stochasticLightSamples=samplesDirectLights()?settings().directLightSamples:0;
    beginVirtualFeedback();
    drawCommands(surfaceProgram(), vp, false);
    endVirtualFeedback();
    if (terrainRequested)
        drawTerrain(false);
    drawScatter(false);
    if (environment.inspectionStage>=InspectionStage::Effects) drawHair();
    gl.PolygonMode(0x0408, 0x1B02);
    gl.Enable(0x0B71);
    gl.DepthFunc(0x0203);
    gl.DepthMask(0);
    gl.UseProgram(skyProgram);
    matrix(skyProgram, "invProjection", invProjection);
    matrix(skyProgram, "invView", cameraInverseView);
    matrix(skyProgram, "previousVP", previousVP);
    scalar(skyProgram, "farDistance", farDistance);
    matrix(skyProgram,"starOrientation",environment.stars.orientation);
    const float daylight=std::clamp((normalized(environment.sunDirection).y+.10f)/.22f,0.f,1.f);
    const float visibility=environment.atmosphere.enabled?1.f-daylight*daylight*(3.f-2.f*daylight):1.f;
    scalar(skyProgram,"starIntensity",environment.stars.enabled?std::clamp(environment.stars.intensity,0.f,20.f)*visibility:0.f);
    integer(skyProgram,"starSeed",int(environment.stars.seed&0x7fffffffu));
    integer(skyProgram,"airlessSky",environment.stars.enabled&&!environment.atmosphere.enabled);
    const V3 moon=normalized(environment.moon.direction);
    vector(skyProgram,"moonDirection",moon);
    scalar(skyProgram,"moonAngularRadius",std::clamp(environment.moon.angularRadius,.00025f,.2f));
    scalar(skyProgram,"moonIntensity",moon.y>0.f?std::clamp(environment.moon.intensity,0.f,20.f):0.f);
    bindSky(skyProgram);
    integer(skyProgram, "cloudSteps", effectSamples(std::array{0,8,12,20,32}[int(environment.atmosphere.clouds)],8));
    vector(skyProgram, "eye", camera.position);
    vector(skyProgram, "wind", environment.atmosphere.wind);
    scalar(skyProgram, "skyTime", environment.atmosphere.time);
    scalar(skyProgram, "cloudDensity", environment.atmosphere.cloudDensity);
    scalar(skyProgram, "cloudBase", environment.atmosphere.cloudBase);
    scalar(skyProgram, "cloudThickness", environment.atmosphere.cloudThickness);
    // The sky shader only writes color, normal, surface and motion. Leave the other targets at their clear values.
    gl.DrawBuffers(std::min(colorCount,4),outputs);
    fullscreen(skyProgram, msaaFbo ? msaaFbo : sceneFbo);
    gl.DrawBuffers(colorCount,outputs);
    gl.DepthMask(1);
    gl.DepthFunc(0x0201);
    gl.PolygonMode(0x0408, 0x1B02);
    gl.Disable(0x0B71);
    gl.Disable(0x809D);
    if (msaaFbo) {
        gl.BindFramebuffer(0x8CA8, msaaFbo);
        gl.BindFramebuffer(0x8CA9, sceneFbo);
        for (int n = 0; n < colorCount; n++) {
            gl.ReadBuffer(outputs[n]);
            gl.DrawBuffer(outputs[n]);
            gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, 0x2600);
        }
        gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, 0x100, 0x2600);
    }
    if (restirActive() && samplesDirectLights()) {
        // This frame's reservoirs become next frame's reuse candidates.
        gl.BindFramebuffer(0x8CA8, sceneFbo);
        gl.ReadBuffer(GL_COLOR_ATTACHMENT0 + 6);
        gl.BindFramebuffer(0x8CA9, reservoirHistory.fbo);
        gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, 0x2600);
        gl.BindFramebuffer(0x8CA8, sceneFbo);
        gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
        stats.reservoirLighting = true;
    }
    finishProfile(ProfilePass::Geometry,timeGeometry);
}

unsigned Renderer::Impl::lightOpaqueScene() {
    if (compactScene) return sceneColor;
    const bool timeBase=beginProfile(ProfilePass::BaseLighting);
    if (aoRaw.fbo) {
        const int w=std::max(1,width/2),h=std::max(1,height/2);
        using I=graph::Image;
        constexpr auto& plan=graph::occlusion;
        auto buffer=[&](I slot)->TargetBuffer& {
            return slot==I::Horizontal?aoA:aoRaw;
        };
        plan.execute([&](I stage) {
            const auto& out=buffer(plan.storage(stage));
            if (stage==I::Ao) {
                gl.UseProgram(aoProgram);
                sampler(aoProgram, "depthMap", sceneDepth, 0);
                sampler(aoProgram, "normalMap", sceneNormal, 1);
                projectionTerms(aoProgram);
                matrix(aoProgram, "view", view);
                integer(aoProgram, "directions",effectSamples(settings().ambientOcclusion>=Quality::High?8:6,4));
                integer(aoProgram, "steps",settings().ambientOcclusion>=Quality::High?5:3);
                scalar(aoProgram, "radius", 1.55f);
                fullscreen(aoProgram,out.fbo,w,h);
                return;
            }
            const bool horizontal=stage==I::Horizontal;
            if (horizontal) {
                gl.UseProgram(aoBlurProgram);
                sampler(aoBlurProgram, "depthMap", sceneDepth, 1);
                sampler(aoBlurProgram, "normalMap", sceneNormal, 2);
                projectionTerms(aoBlurProgram, false);
            }
            const auto input=plan.storage(horizontal?I::Ao:I::Horizontal);
            sampler(aoBlurProgram,"source",buffer(input).texture,0);
            gl.Uniform2f(uniform(aoBlurProgram,"direction"),horizontal?1.f/w:0.f,horizontal?0.f:1.f/h);
            fullscreen(aoBlurProgram,out.fbo,w,h);
        });
        stats.graphPasses+=plan.size();
        ++stats.graphAliases;
        stats.graphReusedBytes+=std::uint64_t(w)*h*2u;
    }
    if (samplesDirectLights()) {
        denoiseDirectLight();
        stats.directLightFiltered=true;
    } else directHistoryValid=false;
    gl.UseProgram(lightingProgram);
    sampler(lightingProgram, "source", sceneColor, 0);
    sampler(lightingProgram, "depthMap", sceneDepth, 1);
    sampler(lightingProgram, "normalMap", sceneNormal, 2);
    sampler(lightingProgram, "surfaceMap", sceneSurface, 3);
    sampler(lightingProgram, "aoMap", aoRaw.texture, 4);
    sampler(lightingProgram,"directRaw",sceneDirect,7);
    sampler(lightingProgram,"directFiltered",directHistory[directIndex].texture,8);
    integer(lightingProgram,"denoiseDirect",stats.directLightFiltered);
    projectionTerms(lightingProgram);
    matrix(lightingProgram, "view", view);matrix(lightingProgram,"invView",cameraInverseView);
    sampler(lightingProgram,"albedoMap",sceneAlbedo,6);
    bindAdvanced(lightingProgram);bindProbe(lightingProgram);
    // The world radiance volume's sampler needs a unit of its own even while unused; unit 17 is beyond the sixteen above.
    if (caps.maxFragmentTextureUnits >= 18) bind(lightingProgram, "giVolume", 0, 17, 0x806F);
    if (caps.maxFragmentTextureUnits>=19) {
        const auto& volume=environment.diffuseIrradiance;
        const auto texture=textures.find(volume.image.value);
        const bool active=volume.active() && texture!=textures.end();
        sampler(lightingProgram,"bakedIrradiance",active?texture->second.object:0,18);
        scalar(lightingProgram,"irradianceStrength",active?volume.strength:0.f);
        if (active) {
            scalar(lightingProgram,"irradianceWidth",volume.packedWidth());
            vector(lightingProgram,"irradianceOrigin",volume.origin);
            vector(lightingProgram,"irradianceInvSpacing",
                {1.f/volume.spacing.x,1.f/volume.spacing.y,1.f/volume.spacing.z});
            vector(lightingProgram,"irradianceCells",{float(volume.cells[0]),float(volume.cells[1]),float(volume.cells[2])});
        }
    }
    scalar(lightingProgram,"ambientIntensity",environment.ambientIntensity);
    integer(lightingProgram,"hybridReflection",settings().reflections!=Quality::Off);integer(lightingProgram,"physicalLighting",physicalLighting);integer(lightingProgram,"customLighting",customMaterialShader);
    vector(lightingProgram,"groundColor",{environment.groundColor.r,environment.groundColor.g,environment.groundColor.b});
    integer(lightingProgram,"giMode",int(settings().globalIllumination));
    const int occlusionMode=aoRaw.fbo?1:settings().ambientOcclusion==Quality::Low?2:0;
    integer(lightingProgram, "occlusionMode", occlusionMode);
    integer(lightingProgram, "giSamples",
            (settings().globalIllumination == GlobalIllumination::ScreenSpace||settings().globalIllumination==GlobalIllumination::Hybrid)
                ? effectSamples(std::array{0,8,12,24,32}[int(settings().illuminationQuality)],7)
                : 0);
    integer(lightingProgram, "reflectionSteps",effectSamples(std::array{0,16,32,64,96}[int(settings().reflections)],12));
    stats.worldReflectionTracing=environment.useReflectionGeometry && settings().worldRayReflections && rayGeometryNodes>0;
    integer(lightingProgram,"rayGeometryWords",stats.worldReflectionTracing?int(rayGeometryNodes):0);
    integer(lightingProgram,"worldRayVisits",effectSamples(64,34));
    bind(lightingProgram,"rayGeometry",stats.worldReflectionTracing?rayGeometryTexture:0,13,0x8C2A);
    vector(lightingProgram,"worldSun",normalized(environment.sunDirection));
    vector(lightingProgram,"worldSunColor",{environment.sunColor.r,environment.sunColor.g,environment.sunColor.b});
    scalar(lightingProgram,"worldSunIntensity",environment.sunIntensity);
    scalar(lightingProgram,"wetGround",environment.daylightGrade.wetness);
    vector(lightingProgram, "skyColor",
           {environment.skyColor.r, environment.skyColor.g, environment.skyColor.b});
    integer(lightingProgram,"lightingPass",0);
    fullscreen(lightingProgram, lit.fbo);
    if (subsurfaceActive() &&
        ((terrainRequested && terrainSpec.material.subsurface>0.f) ||
         std::any_of(scatterCommands.begin(),scatterCommands.end(),[](const auto& scatter){return scatter.material.subsurface>0.f;}) ||
         std::any_of(cameraOpaqueOrder.begin(),cameraOpaqueOrder.end(),[&](size_t index){
             return prepared[index].source->material.subsurface>0.f;
         })))
        subsurfaceBlur();
    if (reflectionHistory.raw.fbo || indirectHistory.raw.fbo) {
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindTexture(GL_TEXTURE_2D,lit.texture);
        gl.GenerateMipmap(GL_TEXTURE_2D);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,0x2703);
    }
    finishProfile(ProfilePass::BaseLighting,timeBase);
    const bool hasLighting=reflectionHistory.raw.fbo || indirectHistory.raw.fbo;
    if (hasLighting) {
        resolveLighting();
        // The pyramid belongs to opaque lighting. Later layers write only mip zero.
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindTexture(GL_TEXTURE_2D,lit.texture);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    }
    if (worldGiActive())
        updateWorldGi();
    return lit.texture;
}

} // namespace rf::gfx
