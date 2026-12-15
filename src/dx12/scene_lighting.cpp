#include "scene_state.hpp"
#include "frontier/detail/light_bounds.hpp"
#include "frontier/detail/light_shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace rf::gfx::dx12 {

namespace {
// A conservative view-space bound is sufficient here. The pixel shader still tests each light's
// exact world-space range and cone, including the portion of a lamp just outside the image edge.
std::array<float,4> projectedLight(V3 position,float radius,const Mat4& projection,float nearPlane) {
    if (projection.m[11]!=0.f && -position.z-radius<=nearPlane) return {-1.f,-1.f,1.f,1.f};
    const auto axis=[&](float coordinate,float scale,float translation) {
        std::array<float,2> result{std::numeric_limits<float>::max(),std::numeric_limits<float>::lowest()};
        for (const float v:{coordinate-radius,coordinate+radius}) for (const float z:{position.z-radius,position.z+radius}) {
            const float edge=(v*scale+translation)/(projection.m[11]*z+projection.m[15]);
            result[0]=std::min(result[0],edge);
            result[1]=std::max(result[1],edge);
        }
        return result;
    };
    const auto x=axis(position.x,projection.m[0],projection.m[12]);
    const auto y=axis(position.y,projection.m[5],projection.m[13]);
    return {x[0],y[0],x[1],y[1]};
}
}

void tileLights(FrameScratch& scratch,Frame& frame,std::span<const Light> lights,const Mat4& view,
    const Mat4& projection,float nearPlane,float farPlane,const SceneTargets& targets,Statistics* stats) {
    auto& queue=scratch.queue;
    const unsigned columns=(targets.width+lightTilePixels-1)/lightTilePixels;
    const unsigned rows=(targets.height+lightTilePixels-1)/lightTilePixels;
    frame.lightGrid={columns,rows,lightTilePixels,0u};
    if (lights.empty()) return;
    auto& tiles=scratch.lightTiles;
    tiles.resize(std::size_t(columns)*rows);
    for (auto& tile:tiles) {
        tile.count=0;
        tile.weakest=0;
        tile.overflow=false;
    }
    queue.lights.reserve(lights.size());
    const CullingFrustum frustum(projection*view);
    for (const auto& light:lights) {
        const auto direction=normalized(light.direction);
        const auto [center,radius]=light.type==LightType::Spot?
            detail::spotInfluence(light.position,direction,light.radius,light.outerCone):std::pair{light.position,light.radius};
        const auto position=transformPoint(view,center);
        if (light.intensity<=0.f || -position.z+radius<nearPlane || -position.z-radius>farPlane ||
            !frustum.intersects({center,{radius,radius,radius}})) continue;
        const auto [left,bottom,right,top]=projectedLight(position,radius,projection,nearPlane);
        if (left>1.f || right<-1.f || bottom>1.f || top<-1.f) continue;
        const auto tile=[](float ndc,unsigned resolution,unsigned count) {
            const float pixel=std::clamp(ndc*.5f+.5f,0.f,1.f)*float(resolution);
            return std::min(count-1,static_cast<unsigned>(pixel)/lightTilePixels);
        };
        const unsigned beginX=tile(left,targets.width,columns),endX=tile(right,targets.width,columns);
        const unsigned beginY=tile(-top,targets.height,rows),endY=tile(-bottom,targets.height,rows);
        const auto lightIndex=static_cast<unsigned>(queue.lights.size());
        const float emitterRadius=std::min(light.radius,std::max(.015f,light.sourceRadiusMetres));
        queue.lights.push_back({vector4(light.position,light.radius),color4(light.color,light.intensity),
            vector4(direction,std::cos(light.outerCone)),
            {std::cos(light.innerCone),float(detail::packedLightShape(light)),
                float(light.falloff==LightFalloff::InverseSquare),emitterRadius},
            vector4(light.sourceSpan,light.contactShadowReach),vector4(light.sourceCrossSpan,light.fogScattering)});
        const float spanX=std::max(1.f,float(endX-beginX)*.5f);
        const float spanY=std::max(1.f,float(endY-beginY)*.5f);
        for (unsigned y=beginY;y<=endY;++y) for (unsigned x=beginX;x<=endX;++x) {
            auto& current=tiles[std::size_t(y)*columns+x];
            const float dx=(float(x)-.5f*float(beginX+endX))/spanX;
            const float dy=(float(y)-.5f*float(beginY+endY))/spanY;
            const float score=light.intensity/(1.f+dx*dx+dy*dy);
            if (current.count<localLightLimit) {
                current.ids[current.count]=lightIndex;
                current.weights[current.count]=score;
                if (score<current.weights[current.weakest]) current.weakest=current.count;
                ++current.count;
            } else {
                current.overflow=true;
                if (score<=current.weights[current.weakest]) continue;
                current.ids[current.weakest]=lightIndex;
                current.weights[current.weakest]=score;
                current.weakest=static_cast<unsigned>(std::min_element(current.weights.begin(),current.weights.end())-
                    current.weights.begin());
            }
        }
    }
    if (queue.lights.empty()) return;
    frame.lightGrid[3]=1;
    queue.tileRanges.reserve(tiles.size());
    queue.tileLights.reserve(2u*tiles.size());
    for (const auto& current:tiles) {
        queue.tileRanges.push_back({static_cast<unsigned>(queue.tileLights.size()),current.count});
        queue.tileLights.insert(queue.tileLights.end(),current.ids.begin(),current.ids.begin()+current.count);
        if (stats) {
            stats->lightTileOverflows+=current.overflow?1u:0u;
            stats->maxLightsPerCluster=std::max(stats->maxLightsPerCluster,current.count);
        }
    }
    if (stats) {
        stats->lightTileReferences=static_cast<unsigned>(queue.tileLights.size());
        stats->lightClusters=static_cast<unsigned>(queue.tileRanges.size());
    }
}

Mat4 shadowMatrix(const Camera& camera,const Environment& env,float range,unsigned edge,
    Float4& filter) {
    const auto sun=normalized(env.sunDirection);
    auto center=camera.position+camera.direction*(range*.25f);
    const auto axes=lookAt(sun,{});
    const auto right=matrixRow(axes,0),up=matrixRow(axes,1);
    const float texelSize=2.f*range/float(edge);
    constexpr float nearPlane=.1f;
    const float farPlane=range*3.f+64.f;
    filter={1.f/float(edge),.9f,texelSize/(farPlane-nearPlane),texelSize};
    for (const auto axis:{right,up}) {
        const float coordinate=dot(center,axis);
        center+=axis*(std::round(coordinate/texelSize)*texelSize-coordinate);
    }
    const auto view=lookAt(center+sun*(range+32.f),center);
    return orthographic(-range,range,-range,range,nearPlane,farPlane)*view;
}

} // namespace rf::gfx::dx12
