#pragma once
#include "../math.hpp"
#include "../culling.hpp"
#include <algorithm>
#include <array>
#include <utility>
namespace rf::gfx::detail {
// Project the tangent rays of a view-space sphere. Off-axis perspective
// expansion and a rounding margin preserve lighting at viewport/tile edges.
inline bool lightBounds(V3 p,float radius,float nearPlane,float px,float py,
                        std::array<float,4>& bounds,float shiftX=0.f,float shiftY=0.f) {
 float z=-p.z;
 if(z+radius<nearPlane)return false;
 bounds={-1,-1,1,1};
 if(z-radius<=nearPlane)return true;
 auto interval=[&](float c,float scale){
  double denominator=double(z)*z-double(radius)*radius;
  double center=double(c)*z/denominator;
  double extent=radius*std::sqrt(double(c)*c+denominator)/denominator;
  return std::array<float,2>{float((center-extent)*scale)-1e-5f,
                             float((center+extent)*scale)+1e-5f};
 };
 auto x=interval(p.x,px),y=interval(p.y,py);
 for(auto& n:x)n+=shiftX;
 for(auto& n:y)n+=shiftY;
 if(x[1]<-1||x[0]>1||y[1]<-1||y[0]>1)return false;
 bounds={x[0],y[0],x[1],y[1]};return true;
}

// The spherical sector is the actual spotlight influence, including its radial cutoff.
// This encloses the apex and cap and keeps tiles outside a narrow cone out of the light loop.
inline std::pair<V3,float> spotInfluence(V3 position,V3 direction,float range,float angle){
 if(angle>=pi*.5f || length(direction)<.5f)return {position,range};
 const float cosine=std::cos(angle);
 const float offset=angle<=pi*.25f?range/(2.f*cosine):range*cosine;
 const float radius=angle<=pi*.25f?offset:range*std::sin(angle);
 return {position+normalized(direction)*offset,radius+.035f};
}

// Axis extrema of the same spherical sector tested by the lighting shaders.
// This also works in view space, where the minimum depth of a wide downlight
// can be much farther away than the enclosing sphere's near edge.
inline VisibilityBounds spotlightBounds(V3 position,V3 direction,float range,float angle) {
    if (dot(direction,direction)<.25f) return {position,{range,range,range}};
    const auto axis=normalized(direction);
    const float cosine=std::cos(angle), sine=std::sin(angle);
    const auto extent=[&](float alignment) {
        if (alignment>=cosine) return range;
        const float across=std::sqrt(std::max(0.f,1.f-alignment*alignment));
        return range*std::max(0.f,alignment*cosine+across*sine);
    };
    const auto low=position-V3{extent(-axis.x),extent(-axis.y),extent(-axis.z)};
    const auto high=position+V3{extent(axis.x),extent(axis.y),extent(axis.z)};
    constexpr V3 margin{.02f,.02f,.02f};
    return {(low+high)*.5f,(high-low)*.5f+margin};
}
}
