#pragma once

#include <frontier/renderer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace rf::gfx::dx12 {

struct ReflectionAtlas {
    float originX{},originZ{},spacing{},heightBase{},heightRange{};
    unsigned columns{},rows{},width{},height{};
    std::vector<unsigned char> pixels;
};

namespace reflection_bake {

inline constexpr unsigned angularWidth=32,angularHeight=16;
inline constexpr unsigned tileWidth=angularWidth+2,layerHeight=angularHeight+2,tileHeight=layerHeight*4+1;
inline constexpr unsigned maxCells=24;

struct Box {
    ReflectionBox spec;
    float cosine,sine;
};

inline V3 local(V3 direction,const Box& box) {
    return {box.cosine*direction.x-box.sine*direction.z,direction.y,
        box.sine*direction.x+box.cosine*direction.z};
}

inline bool occupies(V3 point,const Box& box) {
    const auto offset=local(point-box.spec.center,box);
    const auto h=box.spec.halfExtent;
    return std::abs(offset.x)<h.x+.4f && std::abs(offset.y)<h.y+.4f && std::abs(offset.z)<h.z+.4f;
}

inline float distanceSquaredXZ(V3 point,const Box& box) {
    const auto offset=local(point-box.spec.center,box);
    const float x=std::max(0.f,std::abs(offset.x)-box.spec.halfExtent.x);
    const float z=std::max(0.f,std::abs(offset.z)-box.spec.halfExtent.z);
    return x*x+z*z;
}

inline float intersection(V3 origin,V3 ray,const Box& box,float limit) {
    const auto start=local(origin-box.spec.center,box);
    const auto dir=local(ray,box);
    const auto h=box.spec.halfExtent;
    float enter=.15f,exit=limit;
    for (const auto axis:{&V3::x,&V3::y,&V3::z}) {
        const float span=h.*axis,startAxis=start.*axis,rayAxis=dir.*axis;
        if (std::abs(rayAxis)<1.e-6f) {
            if (std::abs(startAxis)>span) return limit;
            continue;
        }
        const float a=(-span-startAxis)/rayAxis,b=(span-startAxis)/rayAxis;
        enter=std::max(enter,std::min(a,b));
        exit=std::min(exit,std::max(a,b));
        if (enter>exit) return limit;
    }
    return enter;
}

inline unsigned char byte(float value) {
    return static_cast<unsigned char>(std::lround(255.f*std::clamp(value,0.f,1.f)));
}

using Sample=std::array<float,7>; // premultiplied surface color, coverage, and night emission RGB
using Directions=std::array<Sample,angularWidth*angularHeight>;

inline Directions soften(const Directions& input) {
    Directions horizontal{},filtered{};
    constexpr int kernel[]{1,4,6,4,1};
    for (int y=0;y<int(angularHeight);++y) for (int x=0;x<int(angularWidth);++x) {
        auto& dst=horizontal[unsigned(y)*angularWidth+unsigned(x)];
        for (int tap=-2;tap<=2;++tap) {
            const auto& sample=input[unsigned(y)*angularWidth+unsigned((x+tap+int(angularWidth))%int(angularWidth))];
            for (unsigned channel=0;channel<dst.size();++channel)
                dst[channel]+=sample[channel]*float(kernel[tap+2])/16.f;
        }
    }
    for (int y=0;y<int(angularHeight);++y) for (int x=0;x<int(angularWidth);++x) {
        auto& dst=filtered[unsigned(y)*angularWidth+unsigned(x)];
        for (int tap=-2;tap<=2;++tap) {
            const unsigned row=unsigned(std::clamp(y+tap,0,int(angularHeight)-1));
            const auto& sample=horizontal[row*angularWidth+unsigned(x)];
            for (unsigned channel=0;channel<dst.size();++channel)
                dst[channel]+=sample[channel]*float(kernel[tap+2])/16.f;
        }
    }
    return filtered;
}

struct Probe {
    V3 position;
    std::vector<const Box*> candidates;
};

inline Probe probeAt(V3 center,float spacing,std::span<const Box> boxes) {
    using Candidate=std::pair<float,const Box*>;
    std::vector<Candidate> nearby;
    const float reach=std::max(118.f,spacing*1.35f);
    for (const auto& box:boxes) {
        const float distance=distanceSquaredXZ(center,box);
        if (distance<reach*reach) nearby.emplace_back(distance,&box);
    }
    if (nearby.empty()) return {};

    // Favor the nearest structures and avoid placing a probe inside a building volume.
    constexpr std::size_t maxCandidates=48;
    const auto smaller=[](const Candidate& a,const Candidate& b) { return a.first<b.first; };
    const auto selected=std::min(nearby.size(),maxCandidates);
    std::partial_sort(nearby.begin(),nearby.begin()+selected,nearby.end(),smaller);
    float ground=std::numeric_limits<float>::max();
    for (std::size_t n=0;n<std::min(selected,std::size_t(12));++n) {
        const auto& box=nearby[n].second->spec;
        if (box.halfExtent.y>=.7f && box.halfExtent.z>=.7f)
            ground=std::min(ground,box.center.y-box.halfExtent.y);
    }
    if (ground==std::numeric_limits<float>::max()) ground=center.y;
    center.y=ground+3.f;
    const float offset=spacing*.31f;
    const std::array offsets{V3{},V3{offset,0,0},V3{-offset,0,0},V3{0,0,offset},V3{0,0,-offset},
        V3{offset,0,offset},V3{-offset,0,offset},V3{offset,0,-offset},V3{-offset,0,-offset}};
    const auto position=std::ranges::find_if(offsets,[&](V3 p) {
        return std::ranges::none_of(nearby,[&](const Candidate& candidate) {
            return occupies(center+p,*candidate.second);
        });
    });
    if (position==offsets.end()) return {};
    Probe probe{center+*position,{}};
    probe.candidates.reserve(selected);
    for (std::size_t n=0;n<selected;++n) probe.candidates.push_back(nearby[n].second);
    return probe;
}

inline Directions bakeDirections(const Probe& probe,float reach) {
    Directions result{};
    for (unsigned y=0;y<angularHeight;++y) {
        const float latitude=pi*(.5f-(float(y)+.5f)/float(angularHeight));
        const float height=std::sin(latitude),width=std::cos(latitude);
        for (unsigned x=0;x<angularWidth;++x) {
            const float longitude=pi*(2.f*(float(x)+.5f)/float(angularWidth)-1.f);
            const V3 ray{width*std::cos(longitude),height,width*std::sin(longitude)};
            float closest=reach;
            const Box* object=nullptr;
            for (const auto* box:probe.candidates) {
                const float hit=intersection(probe.position,ray,*box,closest);
                if (hit<closest) {
                    closest=hit;
                    object=box;
                }
            }
            if (!object) continue;
            const float opacity=1.f-std::clamp((closest/reach-.70f)/.30f,0.f,1.f);
            const auto color=object->spec.color;
            const auto emission=object->spec.nightEmission;
            const auto hit=local(probe.position+ray*closest-object->spec.center,*object);
            // Soft vertical floor bands keep large rectilinear shells readably glazed.
            const float floor=.5f+.5f*std::cos(hit.y*1.79f+object->spec.center.y*.11f);
            const float windows=object->spec.litWindows*(.62f+.38f*floor);
            result[y*angularWidth+x]={color.r*opacity,color.g*opacity,color.b*opacity,
                opacity,(emission.r+.64f*windows)*opacity,(emission.g+.46f*windows)*opacity,
                (emission.b+.31f*windows)*opacity};
        }
    }
    return result;
}

inline void writeTile(ReflectionAtlas& atlas,unsigned x,unsigned z,const Probe& probe) {
    const auto write=[&](unsigned px,unsigned py,const std::array<unsigned char,4>& value) {
        auto dst=atlas.pixels.begin()+std::size_t((z*tileHeight+py)*atlas.width+x*tileWidth+px)*4u;
        std::ranges::copy(value,dst);
    };
    const auto offsetX=(probe.position.x-atlas.originX)/atlas.spacing-(float(x)+.5f);
    const auto offsetZ=(probe.position.z-atlas.originZ)/atlas.spacing-(float(z)+.5f);
    const float height=(probe.position.y-atlas.heightBase)/atlas.heightRange;
    const unsigned height16=unsigned(std::lround(65535.f*std::clamp(height,0.f,1.f)));
    write(0,tileHeight-1,{byte(offsetX+.5f),byte(offsetZ+.5f),static_cast<unsigned char>(height16>>8),255u});
    write(1,tileHeight-1,{static_cast<unsigned char>(height16&255u),0u,0u,0u});
    const auto sharp=bakeDirections(probe,std::max(118.f,atlas.spacing*1.35f));
    const auto diffuse=soften(sharp);
    for (unsigned row=0;row<layerHeight;++row) for (unsigned column=0;column<tileWidth;++column) {
        const auto s=(column+angularWidth-1)%angularWidth;
        const auto t=unsigned(std::clamp(int(row)-1,0,int(angularHeight)-1));
        for (unsigned level=0;level<2;++level) {
            const auto& sample=(level==0?sharp:diffuse)[t*angularWidth+s];
            write(column,level*layerHeight+row,{byte(sample[0]),byte(sample[1]),byte(sample[2]),byte(sample[3])});
            write(column,(2u+level)*layerHeight+row,{byte(sample[4]),byte(sample[5]),byte(sample[6]),0u});
        }
    }
}

} // namespace reflection_bake

inline ReflectionAtlas bakeReflectionAtlas(std::span<const ReflectionBox> geometry) {
    using namespace reflection_bake;
    if (geometry.empty()) return {};
    if (geometry.size()>4096u) throw std::invalid_argument("Reflection geometry supports up to 4096 boxes");
    std::vector<Box> boxes;
    boxes.reserve(geometry.size());
    float minX=std::numeric_limits<float>::max(),maxX=-minX,minZ=minX,maxZ=maxX;
    for (const auto& spec:geometry) {
        const auto c=spec.center,h=spec.halfExtent;
        const auto color=spec.color;
        const auto emission=spec.nightEmission;
        for (const auto value:{c.x,c.y,c.z,h.x,h.y,h.z,spec.yaw,color.r,color.g,color.b,spec.litWindows,
                              emission.r,emission.g,emission.b})
            if (!std::isfinite(value)) throw std::invalid_argument("Nonfinite reflection proxy");
        if (h.x<=0.f || h.y<=0.f || h.z<=0.f || color.r<0.f || color.g<0.f || color.b<0.f ||
            spec.litWindows<0.f || spec.litWindows>1.f || emission.r<0.f || emission.g<0.f || emission.b<0.f)
            throw std::invalid_argument("Invalid reflection proxy");
        const float cosine=std::cos(spec.yaw),sine=std::sin(spec.yaw);
        const float xExtent=std::abs(cosine)*h.x+std::abs(sine)*h.z;
        const float zExtent=std::abs(sine)*h.x+std::abs(cosine)*h.z;
        minX=std::min(minX,c.x-xExtent);maxX=std::max(maxX,c.x+xExtent);
        minZ=std::min(minZ,c.z-zExtent);maxZ=std::max(maxZ,c.z+zExtent);
        boxes.push_back({spec,cosine,sine});
    }

    ReflectionAtlas atlas;
    constexpr float border=36.f;
    const float extentX=maxX-minX+border*2.f,extentZ=maxZ-minZ+border*2.f;
    if (!std::isfinite(extentX) || !std::isfinite(extentZ))
        throw std::invalid_argument("Reflection atlas bounds overflow");
    atlas.originX=minX-border;
    atlas.originZ=minZ-border;
    atlas.spacing=std::max(58.f,std::max(extentX,extentZ)/float(maxCells));
    const auto dimension=[&](float extent) {
        return unsigned(std::clamp(std::ceil(extent/atlas.spacing),1.f,float(maxCells)));
    };
    atlas.columns=dimension(extentX);
    atlas.rows=dimension(extentZ);
    atlas.width=atlas.columns*tileWidth;
    atlas.height=atlas.rows*tileHeight;
    atlas.pixels.resize(std::size_t(atlas.width)*atlas.height*4u);

    std::vector<Probe> probes;
    probes.reserve(std::size_t(atlas.columns)*atlas.rows);
    float low=std::numeric_limits<float>::max(),high=-low;
    for (unsigned z=0;z<atlas.rows;++z) for (unsigned x=0;x<atlas.columns;++x) {
        auto probe=probeAt({atlas.originX+(float(x)+.5f)*atlas.spacing,0.f,
            atlas.originZ+(float(z)+.5f)*atlas.spacing},atlas.spacing,boxes);
        if (!probe.candidates.empty()) {
            low=std::min(low,probe.position.y);
            high=std::max(high,probe.position.y);
        }
        probes.push_back(std::move(probe));
    }
    if (low>high) return {};
    atlas.heightBase=low;
    atlas.heightRange=std::max(1.f,high-low);
    for (unsigned z=0;z<atlas.rows;++z) for (unsigned x=0;x<atlas.columns;++x) {
        const auto& probe=probes[z*atlas.columns+x];
        if (!probe.candidates.empty()) writeTile(atlas,x,z,probe);
    }
    return atlas;
}

} // namespace rf::gfx::dx12
