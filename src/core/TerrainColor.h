#pragma once
#include <QImage>
#include "TerrainOps.h"
namespace wb::terrain {
inline double packed(int r,int g,int b) {return double((r<<16)|(g<<8)|b)/16777215.;}
inline QRgb rgb(double s) {return QRgb(std::round(unit(s)*16777215.))|0xff000000;}
inline double channel(QRgb c,int field) {
    if(field==1)return packed(qRed(c),qGreen(c),qBlue(c));
    if(field==2)return qRed(c)/255.;
    if(field==3)return qGreen(c)/255.;
    if(field==4)return qBlue(c)/255.;
    if(field==5)return qAlpha(c)/255.;
    return qGray(c)/255.;
}
inline bool isRgb(const QString &id,const QJsonObject &p) {
    const int field=p.value("field").toInt(0);
    if(id=="output_albedo" || id=="quick_texture")return field==0;
    if(id=="normal_map")return field==0;
    if(id=="bake_light"||id=="id_convert")return field==1;
    if(id=="weightmap")return field==5;
    if(id=="normal_combine"||id=="layers"||id=="pack_color"||id=="adjust_color"||id=="tint")return true;
    if(id=="gamma")return p.value("rgb").toInt(1)!=0;
    return ((id=="palette"||id=="image_input")&&p.value("component").toInt(id=="palette"?1:0)==1) ||
        ((id=="switch"||id=="combine"||id=="mix"||id=="multiply"||id=="subtract") && p.value("rgb").toInt()==1);
}
constexpr int MaxEmbeddedPng=512*1024;
bool validBitmap(const QString &token);
QString bitmapRevision(const QString &token);
uint64_t bitmapCacheGeneration();
uint64_t bitmapCacheBytes();
bool clearBitmapCache(bool wait);
QString bindBitmap(const QString &path,QString &error,bool embed=false);
bool composite(const QString &type,const Op &o);
bool colorFields(const QString &type,const Op &o,uint64_t bitmapGeneration);
}
