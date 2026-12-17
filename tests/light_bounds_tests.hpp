#pragma once
#include <frontier/detail/light_bounds.hpp>
#include <frontier/detail/light_clusters.hpp>
#include <cmath>
template<class Check> void lightBoundsTests(Check check){
 using namespace rf;using namespace rf::gfx::detail;
 std::array<float,4> bounds;
 check(!lightBounds({40,0,-10},1,.08f,1.2f,1.8f,bounds),"offscreen lights do not occupy edge tiles");
 check(!lightBounds({0,0,3},1,.08f,1.2f,1.8f,bounds),"lights behind the near plane are rejected");
 check(lightBounds({.2f,0,-.5f},1,.08f,1.2f,1.8f,bounds)&&bounds[0]==-1&&bounds[2]==1,
       "near-plane light intersections conservatively cover the viewport");
 bool conservative=true;
 for(V3 p:{V3{4,1,-6},V3{-4,-1,-6},V3{0,0,-10}}){
  bool intersects=lightBounds(p,2,.08f,1.2f,1.8f,bounds);
  for(int i=0;i<=32;i++)for(int j=0;j<64;j++){
   float a=i*pi/32,b=j*2*pi/64;
   auto v=p+V3{2*std::sin(a)*std::cos(b),2*std::cos(a),2*std::sin(a)*std::sin(b)};
   float x=v.x/-v.z*1.2f,y=v.y/-v.z*1.8f;
   if(x>=-1&&x<=1&&y>=-1&&y<=1)
    conservative&=intersects&&x>=bounds[0]-1e-5f&&x<=bounds[2]+1e-5f&&y>=bounds[1]-1e-5f&&y<=bounds[3]+1e-5f;
  }
 }
 check(conservative,"off-axis sphere samples remain inside light tile bounds");
 bool coversCone=true;
 for (float angle:{.21f,.55f,.82f,1.15f}) {
  const V3 origin{3,-1,-6},direction{0,0,-1};
  const auto [center,radius]=spotInfluence(origin,direction,20.f,angle);
  for (int step=0;step<=16;++step)
   for (int rotation=0;rotation<32;++rotation) {
    const float a=angle*float(step)/16.f,yaw=2*pi*float(rotation)/32.f;
    auto end=origin+V3{std::sin(a)*std::cos(yaw),std::sin(a)*std::sin(yaw),-std::cos(a)}*20.f;
    coversCone&=distance(center,end)<=radius && distance(center,origin)<=radius && radius<20.f;
   }
 }
 check(coversCone,"spotlight tile bounds contain the complete spherical sector at narrow and wide angles");

 const auto projection=perspective(65.f*pi/180.f,16.f/9.f,.08f,1200.f);
 const V3 origin{1.f,4.7f,-3.f},axis=normalized(V3{.48f,-.79f,-.41f});
 const auto side=normalized(cross(axis,{0,1,0})),up=cross(side,axis);
 for (float angle:{.21f,.55f,1.486f}) {
    const auto volume=spotlightBounds(origin,axis,109.f,angle);
    const auto bounds=projectLightVolume(0u,volume,projection,.08f,1200.f);
    bool covers=true;
    for (unsigned tilt=0;tilt<=16u;++tilt) for (unsigned around=0;around<32u;++around) {
        const float cone=angle*float(tilt)/16.f,turn=2.f*pi*float(around)/32.f;
        const auto ray=axis*std::cos(cone)+(side*std::cos(turn)+up*std::sin(turn))*std::sin(cone);
        for (float distance:{0.f,7.f,109.f}) {
            const auto v=origin+ray*distance;
            if (-v.z<.08f) continue;
            const float x=v.x*projection.m[0]/-v.z,y=v.y*projection.m[5]/-v.z;
            if (std::abs(x)>1.f || std::abs(y)>1.f) continue;
            covers&=bounds && x>=bounds->screen[0] && x<=bounds->screen[2] && y>=bounds->screen[1] &&
                y<=bounds->screen[3] && -v.z>=bounds->nearDepth && -v.z<=bounds->farDepth;
        }
    }
    check(covers,"near-plane clipping preserves the complete tilted light volume on screen");
 }
 std::vector<ProjectedLight> overlap;
 for (unsigned i=0;i<80u;++i) overlap.push_back({i,{-1.f,-1.f,1.f,1.f},57.f,61.f});
 overlap.push_back({80u,{-1.f,-1.f,1.f,1.f},2.1f,3.8f});
 std::vector<std::array<unsigned,2>> ranges;
 std::vector<unsigned> indices;
 for (bool topDown:{false,true}) {
    const auto grid=buildLightGrid(overlap,128,64,5,12,topDown,320,ranges,indices);
    const auto cells=grid.columns*grid.rows;
    const auto atFar=ranges[lightDepthSlice(58.f,grid.slices)*cells];
    const auto atNear=ranges[lightDepthSlice(2.8f,grid.slices)*cells];
    check(grid.shift>5u && grid.references<=320u && grid.peakLights==80u &&
        atFar[1]==80u && atNear[1]==1u && indices[atNear[0]]==80u,
        "bounded light-grid uploads widen cells and keep all near and far lights at their own depths");
    check(indices[atFar[0]]==0u && indices[atFar[0]+79u]==79u,
        "dense light bins preserve the full and stable list of emitters");
 }

 constexpr unsigned width=640,height=360;
 const auto tapered=projectLightVolume(0u,{{0,0,-13.f},{1.4f,1.4f,11.f}},projection,.08f,1200.f);
 check(bool(tapered),"the test light intersects the camera");
 if (!tapered) return;
 const std::array lights{*tapered};
 for (bool topDown:{false,true}) {
    const auto coarse=buildLightGrid(lights,width,height,5u,10u,topDown,10000u,ranges,indices);
    const auto narrow=buildLightGrid(lights,width,height,5u,10u,topDown,10000u,ranges,indices,&projection);
    check(narrow.shift==coarse.shift && narrow.references<coarse.references/2u,
        "light cluster references contract as a perspective volume moves away");
    const auto present=[&](float x,float y,float depth) {
        const auto tile=[&](float pos,unsigned size,unsigned count) {
            return std::min(count-1u,unsigned((pos*.5f+.5f)*float(size))>>narrow.shift);
        };
        const auto slice=lightDepthSlice(depth,narrow.slices);
        return ranges[(slice*narrow.rows+tile(topDown?-y:y,height,narrow.rows))*narrow.columns+
            tile(x,width,narrow.columns)][1]!=0u;
    };
    bool covers=true;
    for (float depth:{2.f,3.99999f,4.f,4.00001f,7.99f,8.f,16.f,24.f})
        for (float x:{-1.4f,0.f,1.4f})
            for (float y:{-1.4f,0.f,1.4f}) {
                const float nx=x*projection.m[0]/depth,ny=y*projection.m[5]/depth;
                if (std::abs(nx)<=1.f && std::abs(ny)<=1.f) covers&=present(nx,ny,depth);
            }
    check(covers && !present(.42f,0.f,20.f),"per-slice projection preserves lit samples and rejects a distant empty tile");
 }
}
