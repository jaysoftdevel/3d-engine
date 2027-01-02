#include "../internal.hpp"
#include "../surface_damage.hpp"
#include "../tire_decals.hpp"
#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace rf::gfx {

using namespace vl;

SurfaceDamageId Renderer::surfaceDamage(std::span<const SurfaceMark> marks) {
    if (inspection_.stage<InspectionStage::Vertex) return {};
    if (marks.empty()) return {};
    auto& ranges=impl->surfaceDamageRanges;
    auto& texels=impl->surfaceDamageTexels;
    if (marks.size()>8 || ranges.size()>=2048 || impl->rendered)
        throw std::invalid_argument("Invalid surface damage registration for this frame");
    const auto bounds=detail::surfaceMarkBounds(marks);
    ranges.push_back({unsigned(texels.size()),bounds.padding,bounds.stamp});
    texels.push_back({float(marks.size()),0.f,0.f,0.f});
    for (const auto& m:marks) {
        const auto travel=normalized(m.travel);
        texels.push_back({m.center.x,m.center.y,m.center.z,m.radius});
        texels.push_back({m.offset.x,m.offset.y,m.offset.z,m.abrasion});
        texels.push_back({travel.x,travel.y,travel.z,m.crumple});
    }
    return {unsigned(ranges.size())};
}
void Renderer::tireDecals(std::span<const TireDecal> marks) {
    if (inspection_.stage<InspectionStage::Effects) return;
    auto& i=*impl;
    if (marks.size()>2048 || i.rendered)
        throw std::invalid_argument("Invalid tire decal submission");
    i.tireDecalOffset=-1;
    if (i.settings().textureQuality==TextureQuality::Lowest || marks.empty()) return;
    std::vector<detail::TireDecalRecord> packed;
    detail::binTireDecals(i.camera.position,marks,packed);
    if (packed.empty()) return;
    i.tireDecalOffset=static_cast<int>(i.surfaceDamageTexels.size());
    i.surfaceDamageTexels.reserve(i.surfaceDamageTexels.size()+packed.size()*3u);
    for (const auto& words:packed)
        i.surfaceDamageTexels.insert(i.surfaceDamageTexels.end(),words.begin(),words.end());
}
void Renderer::submitScene(const Draw &draw) {
    auto &i = *impl;
    const auto staged=i.stagedMeshes.find(draw.mesh.value);
    if (!i.meshes.contains(draw.mesh.value) && staged==i.stagedMeshes.end())
        throw std::invalid_argument("Unknown mesh handle");
    if (staged!=i.stagedMeshes.end()) {
        staged->second.requestedFrame=i.streamingFrame;
        staged->second.drawFrame=i.streamingFrame;
        auto& mesh=staged->second;
        if (mesh.residency.cursor)
            i.residentStreamedMeshes.use(mesh.residency,draw.mesh.value,i.streamingFrame,mesh.residentBytes);
    }
    if (draw.material.albedoTexture.value && !i.textures.contains(draw.material.albedoTexture.value))
        throw std::invalid_argument("Unknown texture handle");
    if (draw.material.virtualTexture.value && (!i.vt.sources.contains(draw.material.virtualTexture.value) ||
            draw.material.alphaMode!=AlphaMode::Opaque || draw.material.surface!=SurfaceKind::Textured))
        throw std::invalid_argument("Invalid opaque virtual material");
    auto &t = draw.transform;
    for (float f : {t.position.x,
                    t.position.y,
                    t.position.z,
                    t.scale.x,
                    t.scale.y,
                    t.scale.z,
                    t.yaw,
                    draw.material.roughness,
                    draw.material.metallic,
                    draw.material.albedo.r,
                    draw.material.albedo.g,
                    draw.material.albedo.b,
                    draw.material.albedo.a,
                    draw.material.emissive.r,
                    draw.material.emissive.g,
                    draw.material.emissive.b,
                    t.pitch,
                    t.roll,
                    draw.material.textureScale,
                    draw.material.macroVariation,
                    draw.material.clearcoat,
                    draw.material.clearcoatRoughness,
                    draw.material.windStrength,
                    draw.material.occlusionStrength})
        if (!std::isfinite(f))
            throw std::invalid_argument("Nonfinite draw state");
    if (draw.material.refinish[3]!=0.f)
        for (float value:draw.material.refinish)
            if (!(value>=0.f && value<=16777215.f))
                throw std::invalid_argument("Invalid refinish payload");
    for(float f:{draw.material.wetness,draw.material.dust,draw.material.sheen,draw.material.wetnessVariation,
                 draw.material.grazingOpacity,draw.material.glassReflectance,draw.material.indirectSpecular,draw.material.diffuseWrap})
        if(!std::isfinite(f)||f<0||f>1)throw std::invalid_argument("Invalid material layer weight");
    if (unsigned(draw.material.waterMotion)>unsigned(WaterMotion::Ripple) ||
        !std::isfinite(draw.material.waveStrength) || draw.material.waveStrength<0.f || draw.material.waveStrength>4.f)
        throw std::invalid_argument("Invalid water displacement");
    if (!std::isfinite(draw.material.interiorDepthMetres) || draw.material.interiorDepthMetres<0.f)
        throw std::invalid_argument("Invalid interior depth");
    if (!(draw.material.depthBias>=0.f && draw.material.depthBias<=16.f))
        throw std::invalid_argument("Surface depth bias must be between 0 and 16 units");
    const auto [tireRadius,tireCompression]=draw.tireContact;
    if (!std::isfinite(tireRadius) || !std::isfinite(tireCompression) || tireRadius<0.f ||
        tireCompression<0.f || tireCompression>tireRadius*.25f)
        throw std::invalid_argument("Invalid tire contact dimensions");
    if (draw.surfaceDamage.marks.value>i.surfaceDamageRanges.size() ||
        (draw.surfaceDamage.marks.value && tireRadius>0.f))
        throw std::invalid_argument("Invalid frame-local surface damage handle or conflicting tire deformation");
    const float ior=draw.material.glassIOR;
    if (!std::isfinite(ior) || (ior!=0.f && (ior<1.f || ior>2.6f || draw.material.alphaMode!=AlphaMode::Blend)))
        throw std::invalid_argument("Glass IOR requires a blended material and a value between 1 and 2.6");
    if (!std::isfinite(draw.material.glassThickness) || draw.material.glassThickness<0.f || draw.material.glassThickness>10.f)
        throw std::invalid_argument("Glass thickness must be between 0 and 10 metres");
    const auto& detail=draw.material.detail;
    if (!std::isfinite(detail.cellsPerMetre) || detail.cellsPerMetre<0 || detail.cellsPerMetre>1024)
        throw std::invalid_argument("Invalid material detail scale");
    for (float strength:{detail.color,detail.relief,detail.roughness})
        if (!std::isfinite(strength) || strength<0.f || strength>1.f)
            throw std::invalid_argument("Invalid material detail strength");
    if(!std::isfinite(draw.material.anisotropy)||std::abs(draw.material.anisotropy)>.95f)
        throw std::invalid_argument("Invalid material anisotropy");
    if (!(draw.material.parallaxDepthMetres>=0.f && draw.material.parallaxDepthMetres<=.08f) ||
        !(draw.material.thinTransmission>=0.f && draw.material.thinTransmission<=1.f))
        throw std::invalid_argument("Invalid material relief or transmission");
    if (int(draw.material.surface)<0||int(draw.material.surface)>int(SurfaceKind::CorridorDeck)||draw.material.surfaceSeed>2147483647u)
        throw std::invalid_argument("Invalid procedural surface");
    if (draw.material.occlusionStrength < 0 || draw.material.occlusionStrength > 1 ||
        draw.material.textureScale <= 0 || draw.material.macroVariation < 0 ||
        draw.material.macroVariation > 1 || draw.material.clearcoat < 0 || draw.material.clearcoat > 1 ||
        draw.material.clearcoatRoughness < 0 || draw.material.clearcoatRoughness > 1 ||
        int(draw.material.projection) < 0 || int(draw.material.projection) > int(TextureProjection::WeatheredUV))
        throw std::invalid_argument("Invalid material mapping/coating");
    {
        const auto &m = draw.material;
        const auto invalidChannel = [](float v) { return !std::isfinite(v) || v < 0; };
        if (!std::isfinite(m.subsurface) || m.subsurface < 0 || m.subsurface > 1 ||
            !std::isfinite(m.subsurfaceRadius) || m.subsurfaceRadius <= 0 || m.subsurfaceRadius > .25f ||
            invalidChannel(m.subsurfaceColor.r) || invalidChannel(m.subsurfaceColor.g) ||
            invalidChannel(m.subsurfaceColor.b))
            throw std::invalid_argument("Invalid subsurface scattering");
    }
    if (t.scale.x <= 0 || t.scale.y <= 0 || t.scale.z <= 0)
        throw std::invalid_argument("Scale must be positive");
    for (auto id : {draw.material.normalTexture, draw.material.ormTexture, draw.material.emissiveTexture})
        if (id.value && !i.textures.contains(id.value))
            throw std::invalid_argument("Unknown PBR texture");
    if (draw.modelMatrix)
        for (float value : draw.modelMatrix->m)
            if (!std::isfinite(value))
                throw std::invalid_argument("Nonfinite model matrix");
    if(i.observer)i.observer->submitted(draw);
    i.commands.push_back(draw);
    i.rendered = false;
}
void Renderer::primitive(Primitive primitive, const Transform &t, const Material &m) {
    int index = int(primitive);
    if (index < 0 || index > 2)
        throw std::invalid_argument("Unknown primitive");
    Draw draw;
    draw.mesh = impl->primitives[index];
    draw.transform = t;
    draw.material = m;
    submit(draw);
}
void Renderer::terrainScene(const Terrain &t) {
    impl->terrainSpec = t;
    impl->terrainRequested = t.enabled;
    impl->rendered = false;
}

} // namespace rf::gfx
