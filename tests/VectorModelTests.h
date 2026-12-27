#pragma once
#include "core/TerrainVectors.h"
#include <QTemporaryDir>
#include <QFile>
#include <stdexcept>

inline void vectorModelChecks() {
    using namespace wb::terrain;
    auto check=[](bool ok,const char *what){if(!ok)throw std::runtime_error(what);};
    auto nearlyEqual=[](double a,double b){return std::abs(a-b)<1.e-5;};
    constexpr int w=17,h=9,n=w*h,mid=4*w+8;
    Grid height(n),dx(n),dz(n),other(n),u(n),v(n),mask(n,1),out(n);
    for(int k=0;k<n;++k) {
        height[k]=float(2*(k%w)+3*(k/w))/64;
        u[k]=float(k%w)/(w-1);v[k]=float(k/w)/(h-1);
        other[k]=float(k%w);
    }
    const Grid plane=height;
    QString error;
    std::atomic_bool stop=false;
    QJsonObject p;
    auto input=[&](QString name)->const Grid *{
        if(name=="dx")return &dx;
        if(name=="dz")return &dz;
        if(name=="u")return &u;
        if(name=="v")return &v;
        if(name=="sample")return &other;
        if(name=="b")return &plane;
        return nullptr;
    };
    Op op{w,h,stop,p,input,&height,&mask,out,1<<20,error,5,69,16,2,3,64};
    auto run=[&](const char *type,int field=0,QJsonObject params={}) {
        p=params;p["field"]=field;
        check(vectors(type,op)&&error.isEmpty(),"vector solve");
        for(float f:out)check(std::isfinite(f),"finite vector result");
        return out;
    };
    QJsonArray catalog;
    addVectorOps(catalog);
    check(catalog.size()==16,"12 vector and four coordinate operations");
    for(auto entry:catalog) {
        const auto node=entry.toObject();
        auto ports=node["outputs"].toArray();
        check(ports.size()==node["choices"].toObject()["field"].toArray().size()&&
              ports.size()==node["outputTypes"].toArray().size(),"vector catalog port contract");
        for(int i=0;i<int(ports.size());++i)
            run(node["type"].toString().toUtf8().constData(),i,node["parameters"].toObject());
    }
    check(run("uv_remap")==height,"identity UV");
    check(run("coordinate")==u&&run("coordinate",1)==v,"normalized coordinates");
    check(run("distortion")!=u&&run("distortion",1)!=v,"two-axis distortion");
    check(run("curve_generator")!=run("curve_generator",0,{{"period",.8}}),"wavelength");
    check(run("vdm_from_hf")==height&&run("vdm_to_hf")==height,"height roundtrip");
    for(int axis=1;axis<=3;++axis) {
        const double expected=(axis==2?1:-1)/std::sqrt(3.);
        for(auto a:run("vdm_analyze",axis))check(nearlyEqual(a,expected),"plane normals include anisotropic boundary samples");
    }
    check(nearlyEqual(run("vdm_displace",1)[mid],-6/std::sqrt(3.)),"surface normal X displacement");
    check(nearlyEqual(run("vdm_displace",2)[mid],-6/std::sqrt(3.)),"surface normal Z displacement");
    check(nearlyEqual(run("vdm_displace")[mid],height[mid]+6/(64*std::sqrt(3.))),"surface normal Y displacement");
    mask[mid]=0;
    check(run("vdm_noise",1)[mid]==0&&run("vdm_noise")[mid]==height[mid],"vector mask preserves all axes");
    mask[mid]=1;
    check(run("vdm_noise",1)!=run("vdm_noise",2)&&run("vdm_noise")==run("vdm_noise"),"independent deterministic noise channels");
    dx.assign(n,2);
    check(nearlyEqual(run("vdm_compare",1)[mid],2),"physical vector distance");
    check(nearlyEqual(run("vdm_to_hf")[mid],height[mid-1]),"one-cell projection");
    check(run("vdm_remap")[mid]==7&&run("vdm_remap",0,{{"mode",1}})[mid]==9,"opposite attribute transport directions");
    check(run("vdm_to_hf",3)[0]==0&&run("vdm_to_hf",3)[1]==1,"coverage remains distinct from fill");
    check(run("vdm_to_hf",0,{{"fill",1}})[w]==height[w],"nearest valid projected grid sample");
    dx.assign(n,0);
    for(int k=0;k<n;++k)if(k%w==8)dx[k]=-4;
    check(run("vdm_analyze",4)[mid]==1,"inverted triangles");
    check(run("vdm_to_hf",1)[mid-1]==1&&run("vdm_to_hf",4)[mid-1]>0,"cliff overhang");
    check(run("vdm_to_hf")[mid-1]>run("vdm_to_hf",2)[mid-1],"separate upper and lower intersections");
    dx=run("vdm_repair",1);
    for(float f:run("vdm_analyze",4))check(f==0,"repair projected fold");
    dx[mid]=1.7f;
    auto relaxed=run("vdm_optimize",1);
    check(std::abs(relaxed[mid])<dx[mid]&&relaxed[0]==dx[0],"tangent relaxation and locked rim");
    check(run("vdm_detail",1)[mid]<dx[mid],"filter lateral components");
    dx.assign(n,0);
    check(run("vdm_primitive",1)!=dx&&run("vdm_primitive",2)!=dz,"primitive changes horizontal geometry");
    check(nearlyEqual(run("vdm_output",0,{{"offset",4}})[mid],height[mid]+4./64),"output vertical offset");
    op.available=0;
    check(vectors("vdm_to_hf",op)&&!error.isEmpty(),"projection respects memory budget");
    error.clear();op.available=1<<20;
    QTemporaryDir tmp;
    check(tmp.isValid(),"mesh scratch");
    dx.assign(n,2);dz.assign(n,-3);
    auto obj=tmp.filePath("mesh.obj"),pfm=tmp.filePath("field.pfm");
    check(exportVectorSurface(obj,op)&&exportVectorSurface(pfm,op),"mesh and vector export");
    auto bytes=[&](const QString &path) {
        QFile f(path);check(f.open(QIODevice::ReadOnly),"read exported vectors");
        return f.readAll();
    };
    const auto mesh=bytes(obj),raw=bytes(pfm);
    const QByteArray header="PF\n17 9\n-1.0\n";
    check(mesh.startsWith("v 2 5 -3\n")&&mesh.count("\nf ")==2*(w-1)*(h-1)&&mesh.count("\nvn ")==n,"OBJ geometry and normals");
    check(raw.startsWith(header)&&raw.size()==header.size()+n*12,"PFM header and extent");
    auto sample=[&](int i){return std::bit_cast<float>(qFromLittleEndian<quint32>(raw.constData()+header.size()+i*4));};
    check(sample(0)==2&&sample(1)==24&&sample(2)==-3,"PFM bottom row signed XYZ");
    stop=true;
    check(!exportVectorSurface(obj,op)&&bytes(obj)==mesh,"cancellation preserves existing mesh");
}
