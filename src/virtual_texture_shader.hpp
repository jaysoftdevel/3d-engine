#pragma once
namespace rf::gfx::shader {
inline constexpr const char* virtualTextureCode=R"GLSL(
#ifdef JSD_VIRTUAL_MATERIAL
layout(early_fragment_tests) in;
layout(binding=0,r32ui) uniform uimage2D vtFeedback;
uniform int vtOffset,vtSide,vtTail,vtTailMip,vtMinMip,vtFeedbackPhase;
const float vtPage=64.,vtSlot=72.;
const ivec2 vtTailOffsets[6]=ivec2[6](
    ivec2(0),ivec2(36,0),ivec2(56,0),ivec2(36,20),ivec2(44,20),ivec2(50,20));
struct VirtualSample { vec2 fine,coarse; float blend; };
VirtualSample vtCoords[3];
vec3 vtWeights;
ivec2 vtTablePosition(int entry){
    int edge=textureSize(ormMap,0).x;
    return ivec2(entry%edge,entry/edge);
}
vec2 vtSlotOrigin(int slot){
    int cols=textureSize(albedoMap,0).x/72;
    return vec2(slot%cols,slot/cols)*vtSlot;
}
vec2 vtResident(vec2 uv,int mip,bool feedback,out int actualMip){
    for(int level=mip;level<vtTailMip;++level){
        int side=vtSide>>level;
        vec2 point=uv*float(side);
        ivec2 page=ivec2(point);
        int first=(vtSide*vtSide-side*side)*4/3;
        ivec2 entry=vtTablePosition(vtOffset+first+page.y*side+page.x);
        if(feedback&&level==mip){
            uint score=1u+uint(511./(1.+.12*max(0.,linearDepths.y)));
            imageAtomicMax(vtFeedback,entry,score);
        }
        ivec2 resident=ivec2(round(texelFetch(ormMap,entry,0).rg*255.));
        int slot=resident.x+256*resident.y-1;
        if(slot>=0){
            actualMip=level;
            return vtSlotOrigin(slot)+vec2(4)+fract(point)*vtPage;
        }
    }
    int tail=max(0,mip-vtTailMip);
    actualMip=vtTailMip+tail;
    return vtSlotOrigin(vtTail)+vec2(vtTailOffsets[tail])+vec2(2)+uv*float(32>>tail);
}
VirtualSample vtAddress(vec2 uv,vec2 dx,vec2 dy,bool feedback){
    uv=fract(uv);
    vec2 footprint=vec2(length(dx),length(dy))*float(vtSide)*vtPage;
    float span=max(min(footprint.x,footprint.y)*1.3,max(footprint.x,footprint.y)*.68);
    float lod=clamp(log2(max(1.,span)),float(vtMinMip),float(vtTailMip+5));
    int mip=int(lod),actualMip;
    vec2 fine=vtResident(uv,mip,feedback,actualMip);
    // Blend near the mip boundary. If the fine page already fell back, one fetch suffices.
    float blend=smoothstep(.55,1.,fract(lod));
    if(blend>0.&&actualMip==mip){
        vec2 coarse=vtResident(uv,mip+1,false,actualMip);
        return VirtualSample(fine,coarse,blend);
    }
    return VirtualSample(fine,fine,0.);
}
void prepareVirtualSurface(vec3 n){
    ivec2 pixel=ivec2(gl_FragCoord.xy)&ivec2(7);
    bool feedback=vtFeedbackPhase!=0&&pixel.x+pixel.y*8==vtFeedbackPhase-1;
    if(textureProjection!=1){
        vec2 uv=materialUV*textureScale;
        vtWeights=vec3(1,0,0);
        vtCoords[0]=vtAddress(uv,dFdx(uv),dFdy(uv),feedback);
        return;
    }
    vec3 p=P*textureScale,dx=dFdx(p),dy=dFdy(p);
    vtWeights=weights(n);
    // Skip axes that contribute less than one percent on bevels or nearly flat surfaces.
    vtWeights*=step(vec3(.01),vtWeights);
    vtWeights/=dot(vtWeights,vec3(1));
    if(vtWeights.x>0.)vtCoords[0]=vtAddress(p.zy,dx.zy,dy.zy,feedback&&vtWeights.x>.10);
    if(vtWeights.y>0.)vtCoords[1]=vtAddress(p.xz,dx.xz,dy.xz,feedback&&vtWeights.y>.10);
    if(vtWeights.z>0.)vtCoords[2]=vtAddress(p.xy,dx.xy,dy.xy,feedback&&vtWeights.z>.10);
}
vec4 virtualSample(sampler2D source,VirtualSample coords,float yFraction){
    vec2 size=vec2(textureSize(source,0));
    vec2 row=vec2(0,yFraction);
    vec4 fine=textureLod(source,coords.fine/size+row,0.);
    if(coords.blend<=0.)return fine;
    return mix(fine,textureLod(source,coords.coarse/size+row,0.),coords.blend);
}
vec4 virtualBlend(sampler2D source,float yFraction){
    vec4 result=vec4(0);
    for(int axis=0;axis<3;++axis){
        if(vtWeights[axis]>0.)result+=virtualSample(source,vtCoords[axis],yFraction)*vtWeights[axis];
    }
    return result;
}
#endif
)GLSL";
}
