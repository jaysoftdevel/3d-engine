// Included by renderer.hpp inside rf::gfx. Diagnostic state belongs to this
// renderer only. It never changes the saved preset or screen-space UI commands.
struct RenderInspection {
    using Stage=InspectionStage;
    Stage stage=Stage::Full;
    bool reflectionExtent=false;

    GraphicsSettings settings(GraphicsSettings s) const {
        if (stage==Stage::Full) return s;
        s.wireframe=stage==Stage::Wireframe;
        s.motionBlur=s.depthOfField=s.edgeFusion=Quality::Off;
        s.sharpening=0;
        s.frameInterpolation=false;
        s.autoFocus=false;
        if (stage<Stage::Surface) s.bindlessTextures=false;
        if (stage<Stage::Screen) s.visibilityBuffer=false;
        if (stage<Stage::Grade) {
            s.toneMapper=ToneMapper::Neutral;
            s.autoExposure=false;
            s.bloom=Quality::Off;
            s.exposureCompensation=s.localExposure=s.temperature=s.vignette=0;
            s.contrast=s.saturation=1;
        }
        if (stage<Stage::Screen) {
            s.upscaler=Upscaler::Off;
            s.antiAliasing=AntiAliasing::Off;
            s.ambientOcclusion=s.reflections=s.subsurfaceScattering=Quality::Off;
            s.worldRayReflections=s.multiBounceIllumination=s.worldIllumination=false;
            s.screenSpaceRefraction=s.reservoirLighting=s.stochasticLighting=false;
            if (s.globalIllumination==GlobalIllumination::ScreenSpace ||
                s.globalIllumination==GlobalIllumination::Hybrid)
                s.globalIllumination=GlobalIllumination::AmbientProbe;
        }
        if (stage<Stage::Effects) {
            s.volumetricFog=Quality::Off;
            s.orderIndependentTransparency=false;
        }
        if (stage<Stage::Lighting) {
            s.shadows=s.illuminationQuality=Quality::Off;
            s.globalIllumination=GlobalIllumination::Off;
            s.pagedShadows=s.worldRayShadows=false;
        }
        if (stage<Stage::Vertex) s.terrainTessellation=Quality::Off;
        return s;
    }

    Environment environment(Environment e) const {
        if (stage==Stage::Full) return e;
        e.speedEffects={};
        e.motionBlurScale=0;
        if (stage<Stage::Grade) {
            e.daylightGrade={};
            e.exposureBiasEV=e.bloomScale=0;
        }
        if (stage<Stage::Screen) {
            e.useReflectionGeometry=e.contactShadows=false;
            e.reflectionPlaneHeight.reset();
        }
        if (stage<Stage::Effects) {
            e.fogDensity=e.rainIntensity=e.storm=0;
            e.aerial={};
            e.atmosphere.clouds=Quality::Off;
        }
        if (stage<Stage::Lighting) {
            // Keep simulation phase for displacement. Unlit shaders need no lights.
            const float time=e.atmosphere.time,delta=e.deltaSeconds;
            e={};
            e.atmosphere.time=time;
            e.deltaSeconds=delta;
            e.contactShadows=false;
            e.fogDensity=e.bloomScale=0;
            e.sunIntensity=0.f;
            e.sunColor={1,1,1,1};
            const float grey=stage==Stage::Wireframe?.013f:stage==Stage::Surface?.7f:.24f;
            e.skyColor=e.groundColor={grey,grey,grey,1};
            e.ambientIntensity=0.f;
        }
        e.inspectionStage=stage;
        e.inspectionReflectionExtent=reflectionExtent;
        return e;
    }

    // Even wireframe requires a vertex transform. Vertex adds authored wind,
    // wave, contact and damage deformation. Show the resulting normals directly.
    bool material(Material& m) const {
        if (stage<Stage::Effects && (m.alphaMode==AlphaMode::Blend || m.alphaMode==AlphaMode::Additive))
            return false;
        if (stage<Stage::Surface) {
            Material neutral{};
            neutral.doubleSided=m.doubleSided;
            neutral.depthBias=m.depthBias;
            if (stage==Stage::Vertex) {
                neutral.windStrength=m.windStrength;
                neutral.windWeightFromAlpha=m.windWeightFromAlpha;
                neutral.waveStrength=m.waveStrength;
                neutral.waterMotion=m.waterMotion;
                neutral.albedo={.68f,.71f,.73f,1};
            } else {
                neutral.albedo={0,0,0,1};
                neutral.emissive=stage==Stage::Wireframe?Color{.34f,.93f,1,1}:Color{.48f,.52f,.56f,1};
            }
            m=neutral;
        }
        if (stage<Stage::Lighting) {
            m.castShadow=m.receiveShadow=m.castLocalShadow=false;
            m.indirectSpecular=0;
            if (stage==Stage::Surface) {
                m.emissive={0,0,0,1};
                m.emissiveTexture={};
            }
        }
        if (stage<Stage::Screen) {
            m.temporalReactive=m.planarReflection=false;
            m.glassIOR=0;
        }
        if (stage<Stage::Effects) m.receivesTireDecals=false;
        return true;
    }

    bool filter(Draw& d,MeshId surface={}) const {
        if (stage==Stage::Full) return true;
        if (!d.drawInCamera && (stage<Stage::Lighting ||
            (stage<Stage::Screen && !d.material.castShadow))) return false;
        if (!material(d.material)) return false;
        if (stage==Stage::Solid) {
            // Distinguish logical surfaces, never the triangle ordering or the
            // upload budget used to split one surface into smaller chunks.
            const auto key=surface.value ? surface.value : d.mesh.value;
            const float value=.18f+.53f*float((key*2654435761u)>>24)/255.f;
            d.material.emissive={value*.92f,value*.96f,value,1};
        }
        if (stage<Stage::Vertex) {
            d.tireContact={};
            d.surfaceDamage={};
        }
        if (stage<Stage::Screen) d.contactOcclusion=d.captureInReflections=false;
        if (stage<Stage::Lighting) d.captureInProbes=false;
        return true;
    }
};
