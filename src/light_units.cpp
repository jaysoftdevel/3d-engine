#include "frontier/renderer.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rf::gfx {
namespace {
Color photometricColor(Color color){
    for(float c:{color.r,color.g,color.b})if(!std::isfinite(c)||c<0)throw std::invalid_argument("Invalid photometric color");
    float y=.2126f*color.r+.7152f*color.g+.0722f*color.b;
    if(y<=0)throw std::invalid_argument("Photometric color must emit light");
    return {color.r/y,color.g/y,color.b/y,color.a};
}
}
Light pointLightLumens(V3 position,float lumens,float range,Color color){
    if(!std::isfinite(range)||range<=0)throw std::invalid_argument("Invalid light range");
    Light l;l.position=position;l.radius=range;l.intensity=float(pointCandela(lumens));
    l.color=photometricColor(color);l.falloff=LightFalloff::InverseSquare;return l;
}
Light spotLightLumens(V3 position,V3 direction,float lumens,float range,float inner,float outer,Color color){
    auto l=pointLightLumens(position,lumens,range,color);l.type=LightType::Spot;l.direction=direction;
    l.innerCone=inner;l.outerCone=outer;l.intensity=float(spotCandela(lumens,inner,outer));return l;
}
Light lowBeamLightCandela(V3 position,V3 direction,float candela,float range,Color color,SpotPattern pattern) {
    if (!std::isfinite(candela) || candela<0.f || !std::isfinite(range) || range<=0.f ||
        (pattern!=SpotPattern::LowBeam && pattern!=SpotPattern::TrafficLowBeam))
        throw std::invalid_argument("Invalid low beam intensity, range or pattern");
    Light light;
    light.type=LightType::Spot;
    light.falloff=LightFalloff::InverseSquare;
    light.position=position;
    light.direction=direction;
    light.radius=range;
    light.color=photometricColor(color);
    light.intensity=candela;
    light.innerCone=.04f;
    // Conservative envelope around the angular profile, used for tile and camera culling.
    light.outerCone=pattern==SpotPattern::TrafficLowBeam?.43f:.55f;
    light.spotPattern=pattern;
    light.contactShadowReach=0.f;
    light.fogScattering=0.f;
    return light;
}
Color lightColorTemperature(float kelvin){
    if(!std::isfinite(kelvin)||kelvin<1000||kelvin>25000)throw std::invalid_argument("Light temperature must be 1000–25000 K");
    // Planck spectrum integrated with Wyman/Sloan/Shirley's piecewise Gaussian
    // CIE 1931 fits (JCGT 2(2), 2013), sampled every 5 nm.
    auto gaussian=[](double w,double center,double left,double right){double t=(w-center)*(w<center?left:right);return std::exp(-.5*t*t);};
    double X=0,Y=0,Z=0;
    for(int w=380;w<=780;w+=5){
        double energy=std::pow(550./w,5)/std::expm1(1.438776877e7/(w*double(kelvin)));
        X+=energy*(.362*gaussian(w,442,.0624,.0374)+1.056*gaussian(w,599.8,.0264,.0323)-.065*gaussian(w,501.1,.049,.0382));
        Y+=energy*(.821*gaussian(w,568.8,.0213,.0247)+.286*gaussian(w,530.9,.0613,.0322));
        Z+=energy*(1.217*gaussian(w,437,.0845,.0278)+.681*gaussian(w,459,.0385,.0725));
    }
    return photometricColor({float(std::max(0.,3.2406*X-1.5372*Y-.4986*Z)),float(std::max(0.,-.9689*X+1.8758*Y+.0415*Z)),float(std::max(0.,.0557*X-.204*Y+1.057*Z)),1});
}
} // namespace rf::gfx
