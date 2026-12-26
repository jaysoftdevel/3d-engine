#pragma once

#include <algorithm>
#include <cmath>
#include <iostream>

namespace material_test {
// Supply vector operations so the math shared by GLSL and HLSL is tested
// directly, including on build machines without a GPU.
struct Pair { float x,y; };
struct Color {
    float x,y,z;
    Color(float r,float g,float b):x(r),y(g),z(b){}
    Color(float v):x(v),y(v),z(v){}
    Color& operator*=(float s){ x*=s; y*=s; z*=s; return *this; }
    Color& operator+=(Color b){ x+=b.x; y+=b.y; z+=b.z; return *this; }
    Pair horizontal()const{ return {x,z}; }
};
inline float dot(Color a,Color b){ return a.x*b.x+a.y*b.y+a.z*b.z; }
inline float dot(Pair a,Pair b){ return a.x*b.x+a.y*b.y; }
inline Color operator+(Color a,Color b){ return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline Color operator-(Color a,Color b){ return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline Color operator*(Color a,Color b){ return {a.x*b.x,a.y*b.y,a.z*b.z}; }
inline Color operator/(Color a,Color b){ return {a.x/b.x,a.y/b.y,a.z/b.z}; }
inline Color min(Color a,Color b){ return {std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)}; }
inline Color max(Color a,Color b){ return {std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)}; }
inline float min(float a,float b){ return std::min(a,b); }
inline float max(float a,float b){ return std::max(a,b); }
inline float clamp(float a,float lo,float hi){ return std::clamp(a,lo,hi); }
inline float smoothstep(float lo,float hi,float x){
    const auto f=clamp((x-lo)/(hi-lo),0,1);
    return f*f*(3-2*f);
}
inline Color mix(Color a,Color b,float ratio){ return a+(b-a)*ratio; }
using std::abs;
using std::exp2;
using std::sqrt;

#define xz horizontal()
#define JSD_RESPONSE_VECTOR Color
#define JSD_RESPONSE_PAIR Pair
#define JSD_RESPONSE_MIX mix
#define JSD_RESPONSE_TEXT(...) __VA_ARGS__
#include "../src/dx12/shaders/material_response.inc"
#undef JSD_RESPONSE_TEXT
#undef JSD_RESPONSE_MIX
#undef JSD_RESPONSE_PAIR
#undef JSD_RESPONSE_VECTOR
#undef xz

// Exercise the shared bloom kernel on a constant field and a linear
// radiance ramp. A balanced aperture preserves both around its centre.
inline Pair operator+(Pair a,Pair b){ return {a.x+b.x,a.y+b.y}; }
inline Pair operator-(Pair a,Pair b){ return {a.x-b.x,a.y-b.y}; }
inline Pair operator*(Pair a,Pair b){ return {a.x*b.x,a.y*b.y}; }
inline Pair operator*(Pair a,float b){ return {a.x*b,a.y*b}; }
inline Color sampleRamp(Pair p){ return {p.x,p.y,.91f}; }
#define JSD_LENS_COLOR Color
#define JSD_LENS_UV Pair
#define JSD_LENS_TAP(uv) sampleRamp(uv)
#define JSD_LENS_SOURCE
#define JSD_DIFFUSION_TEXT(...) __VA_ARGS__
#include "../src/dx12/shaders/lens_diffusion.inc"
#undef JSD_DIFFUSION_TEXT
#undef JSD_LENS_SOURCE
#undef JSD_LENS_TAP
#undef JSD_LENS_UV
#undef JSD_LENS_COLOR

// Exercise the actual transfer and bloom source with the same RGB helpers.
inline Color clamp(Color c,float lo,float hi){ return {clamp(c.x,lo,hi),clamp(c.y,lo,hi),clamp(c.z,lo,hi)}; }
inline Color step(float k,Color c){ return {float(c.x>=k),float(c.y>=k),float(c.z>=k)}; }
inline Color pow(Color c,Color p){ return {std::pow(c.x,p.x),std::pow(c.y,p.y),std::pow(c.z,p.z)}; }
#define r x
#define g y
#define b z
#define JSD_DISPLAY_RGB Color
#define JSD_DISPLAY_TEXT(...) __VA_ARGS__
#include "../src/dx12/shaders/display_transfer.inc"
#undef JSD_DISPLAY_TEXT
#undef JSD_DISPLAY_RGB
#define JSD_BLOOM_RGB Color
#define JSD_BLOOM_TEXT(...) __VA_ARGS__
#include "../src/dx12/shaders/bloom_threshold.inc"
#undef JSD_BLOOM_TEXT
#undef JSD_BLOOM_RGB
#undef b
#undef g
#undef r

inline bool checkDisplay(){
    if(!(displayTone(0.f,0)==0.f && abs(displayTone(.18f,0)-.266899f)<1e-5f &&
            abs(displayTone(1.f,0)-.803797f)<1e-5f)){
        std::cerr<<"ACES black, middle grey or diffuse white changed\n";
        return false;
    }
    float previous=0;
    for(int i=-160;i<=160;++i){
        const float input=std::exp2(i*.1f);
        const auto gray=sceneToDisplay(Color(input),0,1,1,1,0,Color(0),0);
        if(!(gray.x>=previous-1e-6f && gray.x<=1.f && abs(gray.z-gray.x)<1e-5f && abs(gray.y-gray.x)<1e-5f)){
            std::cerr<<"Neutral ACES ramp failed at "<<input<<'\n';
            return false;
        }
        previous=gray.x;
        for(float threshold:{0.f,.1f,1.f,2.f}){
            const auto halo=bloomHighlight(Color(input,input*.25f,0),1,threshold);
            if(!(halo.x>=0 && halo.x<=input && abs(halo.y-halo.x*.25f)<1e-6f && halo.z==0)){
                std::cerr<<"Bloom added energy or changed hue at "<<input<<'\n';
                return false;
            }
        }
    }
    const auto lamp=sceneToDisplay(Color(32,0,0),0,1,1,1,0,Color(0),0);
    if(!(lamp.x>lamp.y+.5f && bloomHighlight(Color(.6f,0,0),1,1).x>0 &&
            bloomHighlight(Color(.6f),1,1).x==0)){
        std::cerr<<"LED colour or selective bloom onset lost\n";
        return false;
    }
    return true;
}

inline bool run() {
    if(!checkDisplay())return false;
    for(int q=0;q<5;++q){
        const auto lit=lensDiffusion({.72f,.24f},{1.f/1280,1.f/720},float(q));
        if(!(abs(lit.x-.72f)<1e-6f && abs(lit.y-.24f)<1e-6f && abs(lit.z-.91f)<1e-6f)){
            std::cerr<<"Lens energy or centre shifted\n";
            return false;
        }
    }
    unsigned count=0;
    for(int i=0;i<=200;++i) for(int j=0;j<=200;++j) {
        const float nv=i*.005f,rough=j*.005f;
        const auto dfg=integratedGGX(nv,rough);
        // A white reflector inside a white furnace should stay white. Darker
        // samples cannot reflect more than the white one for the same angles.
        const auto x=reflectedEnergy(Color(0.f,.04f,1.f),dfg);
        if(!(x.x>=0 && x.x<=x.y && x.y<=x.z && x.z<=1 && x.z>.997f)) {
            std::cerr<<"GGX reflectance failed at N.V="<<nv<<" roughness="<<rough<<'\n';
            return false;
        }
        const float pane=glazingTransmission(.28f,nv);
        if(!(pane>0 && pane<1 && glazingTransmission(0.f,nv)==1.f)) {
            std::cerr<<"Invalid glazing transmission at N.V="<<nv<<'\n';
            return false;
        }
        for(float nl:{0.f,.1f,.3f,.6f,.9f,1.f}) {
            const float t=coatTransmission(.85f,nv,nl);
            const float vis=smithProjected(nv,nl,rough*rough);
            const float diffuse=roughDiffuse(nv,nl,.75f,rough);
            if(!(t>=0 && t<=1 && abs(t-coatTransmission(.85f,nl,nv))<1.e-6f
                    && vis>=0 && std::isfinite(vis) && diffuse>0 && std::isfinite(diffuse))) {
                std::cerr<<"Invalid BRDF at N.V="<<nv<<" N.L="<<nl<<" roughness="<<rough<<'\n';
                return false;
            }
            ++count;
        }
    }
    const Color down(0,-1,0),up(0,1,0),ground(.15f,.125f,.11f),sky(.3f,.55f,.72f);
    const auto night=hemisphereLight(down,up,1.f,0.f,ground,sky);
    const auto day=hemisphereLight(down,up,1.f,3.2f,ground,sky);
    const auto below=hemisphereLight(down,down,1.f,3.2f,ground,sky);
    const auto top=hemisphereLight(up,up,1.f,3.2f,ground,sky);
    const auto dome=reflectedHemisphere(up,.2f,up,1.f,3.f,ground,sky);
    const auto floor=reflectedHemisphere(down,.2f,up,1.f,3.f,ground,sky);
    if(!(day.x>night.x && day.z>night.z && night.x==ground.x && below.x==night.x
            && abs(top.x-sky.x)<1.e-6f && dome.z>floor.z && dome.x>floor.x)) {
        std::cerr<<"Ground projection or reflected hemisphere failed\n";
        return false;
    }
    std::cout<<count<<" material response cases passed\n";
    return true;
}
}
