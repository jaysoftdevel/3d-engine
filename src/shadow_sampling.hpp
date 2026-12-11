#pragma once
namespace rf::gfx::lighting {
inline constexpr char shadowAtlasAddressing[]=R"GLSL(
// The first four atlas tiles hold the sun cascades and the next four hold spotlights.
const vec2 shadowTileExtent=vec2(.5,.25);
vec2 shadowTileOrigin(int tile){return vec2(float(tile%2),float(tile/2))*shadowTileExtent;}
float shadowTileMargin(vec2 uv,vec2 atlasSize){
 vec2 edge=min(uv,1.-uv)*shadowTileExtent*atlasSize;
 return min(edge.x,edge.y);
}
vec2 shadowTileTap(vec2 coordinate,vec2 origin,vec2 texel){
 return clamp(coordinate,origin+texel*1.5,origin+shadowTileExtent-texel*1.5);
}
)GLSL";
}
