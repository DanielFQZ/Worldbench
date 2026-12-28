#pragma once
#include <QColor>
#include <algorithm>
#include <array>
#include <cmath>

// Scalar operators shared by the terrain raster and scene material evaluators.
// All angles here are fractions of a right angle. Signed relief is positive
// on ridges. Colour processing works in normalized channel values and leaves
// lighting and colour management to the caller.
namespace wbcolor {
inline double saturate(double v) { return std::clamp(v,0.,1.); }
inline double smooth(double x) { x=saturate(x);return x*x*(3-2*x); }

// Local fallback for a point query that has no upstream catchment raster.
inline double wetness(double slope01,double curvatureSigned,double process01) {
    const double shade=saturate(.5-.5*curvatureSigned);
    return saturate((1-smooth(slope01*1.7))*(.1+.32*shade)+.68*saturate(process01));
}
inline double saturation(double water,double grade) {
    return -std::expm1(-std::max(0.,water)/std::max(.0000125,grade));
}
inline double precipitation(double amount) {
    const double f=saturate(amount);
    return f*std::exp(2*(f-1));
}
inline double coordinate(double wet01,double slope01,double influence=.38,double rain=1.) {
    const double ground=-std::expm1(-std::max(0.,43.-90*saturate(slope01))/16.);
    return saturate(wet01)+ground*saturate(influence)*saturate(rain);
}
struct Weights { double grass, scree, rock; };
inline Weights weights(double wet,double slope,double rank) {
    const double cliff=smooth((slope-.19)/.31);
    const double soil=(1-cliff)*(.8+.2*saturate(wet));
    const double loose=saturate(rank)*(.8-.45*cliff);
    const double turf=soil*(1-loose);
    return {turf,loose,1.-loose-turf};
}
// Symmetric rational contrast shapes each segment in encoded colour space.
// The centre and both endpoints remain fixed, even for extreme contrast.
inline double rampFraction(double t,double contrast) {
    if(!contrast || t<=0 || t>=1)return saturate(t);
    const double u=std::min(t,1-t);
    const double b=std::clamp((1-contrast)*.5,.01,.99);
    const double biased=u*b/std::lerp(1-b,b,2*u);
    return t<.5?biased:1-biased;
}
struct Color { double r,g,b; };
inline Color normalized(QRgb c) {
    return {qRed(c)/255.,qGreen(c)/255.,qBlue(c)/255.};
}
inline Color interpolate(Color a,Color b,double f) {
    return {std::lerp(a.r,b.r,f),std::lerp(a.g,b.g,f),std::lerp(a.b,b.b,f)};
}
inline QRgb encode(Color c) {
    auto byte=[](double s){return int(255*saturate(s)+1.e-8);};
    return qRgb(byte(c.r),byte(c.g),byte(c.b));
}
inline Color blend(Color a,Color b,Color c,Weights w) {
    const auto sample=[&](double x,double y,double z){return x*w.grass+y*w.scree+z*w.rock;};
    return {sample(a.r,b.r,c.r),sample(a.g,b.g,c.g),sample(a.b,b.b,c.b)};
}
// A continuous rock / earth / meadow ramp. Each swatch or input texture
// drives several tonal stops, so replacement colours stay editable.
inline Color terrainRamp(double t,Color grass,Color scree,Color rock) {
    const auto tint=[](Color c,double r,double g,double b) {
        return Color{c.r*r,c.g*g,c.b*b};
    };
    const auto loam=interpolate(rock,scree,.38);
    const auto damp=interpolate(rock,grass,.36);
    constexpr std::array<double,7> keys{0.,.17,.34,.5,.69,.8,.94};
    const std::array<Color,7> colors{
        tint(rock,.84,.87,.87),tint(rock,.63,.60,.56),
        tint(loam,.54,.52,.46),tint(damp,.53,.48,.52),
        tint(scree,.72,.76,.87),tint(interpolate(grass,scree,.44),.9,.89,.94),
        tint(grass,.94,.98,.96)};
    for(size_t i=1;i<keys.size();++i)
        if(t<=keys[i])return interpolate(colors[i-1],colors[i],saturate((t-keys[i-1])/(keys[i]-keys[i-1])));
    return colors.back();
}
inline Color finish(Color base,Color pigment,double rank,double bend,double strength,double emphasis) {
    const double amount=saturate(rank)*saturate(strength);
    const double gamma=std::exp2(-2*std::clamp(bend,-1.,1.)*emphasis);
    auto apply=[&](double value,double dye) {
        const double stained=saturate(value+(1-value)*amount*dye);
        return gamma==1.?stained:std::pow(stained,gamma);
    };
    return {apply(base.r,pigment.r),apply(base.g,pigment.g),apply(base.b,pigment.b)};
}
inline bool pure(QRgb a,QRgb b,QRgb c) {
    auto endpoint=[](QRgb x){return x==0 || x==255;};
    auto binary=[&](QRgb x){return endpoint(qRed(x)) && endpoint(qGreen(x)) && endpoint(qBlue(x));};
    return binary(a) && binary(b) && binary(c);
}
inline Color shade(double wet,double slope,double rank,double bend,QRgb grass,QRgb scree,QRgb rock,
                   double influence=.38,double rain=1.,double strength=.68,double emphasis=.24,
                   double variation=1.,const Color *customRamp=nullptr,const Color *pigment=nullptr) {
    const Color a=normalized(grass),b=normalized(scree),c=normalized(rock);
    const auto w=weights(wet,slope,rank);
    const auto swatches=blend(a,b,c,w);
    const auto foundation=customRamp?*customRamp:terrainRamp(coordinate(wet,slope,influence,rain),a,b,c);
    const Color stain{b.r,b.g,.9*b.b};
    const auto color=finish(foundation,pigment?*pigment:stain,rank,bend,strength,emphasis);
    // Fully saturated primary colours are also useful as a weight diagnostic.
    return !customRamp && pure(grass,scree,rock)?swatches:interpolate(swatches,color,variation);
}
inline QRgb quick(double wet01,double slope01,double rank01,double curvatureSigned,
                  QRgb low,QRgb middle,QRgb high,double influence=.38,double rain=1.,
                  double strength=.68,double emphasis=.24) {
    return encode(shade(wet01,slope01,rank01,curvatureSigned,low,middle,high,influence,rain,strength,emphasis));
}
}
