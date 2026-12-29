#pragma once
#include "core/Project.h"
#include "core/TerrainOps.h"
#include "core/TerrainErosion.h"
#include <QSaveFile>
#include <QElapsedTimer>
#include <QSettings>
#include <QTemporaryDir>
#include <iostream>

namespace continents {
using namespace wb;
using Params=QJsonObject;
using Wire=std::pair<const char*,QString>;
struct Graph {
    PcgGraph g;
    QHash<QString,int> layers;
    QHash<int,int> rows;
    QString node(QString type,Params params={},std::initializer_list<Wire> inputs={}) {
        QString id=type+QString::number(g.nodes.size());
        int layer=0;
        for(const auto &[port,source]:inputs) {
            g.connections.push_back({source,"value",id,port});
            layer=std::max(layer,layers.value(source)+1);
        }
        layers.insert(id,layer);
        params["uiX"]=layer*260;
        params["uiY"]=rows[layer]++*256;
        g.nodes.push_back({id,type,params});
        return id;
    }
    QString op(QString type,QString input,Params params={}) {
        return node(type,params,{{"value",input}});
    }
    QString pair(QString type,QString a,QString b,Params params={}) {
        return node(type,params,{{"a",a},{"b",b}});
    }
    QString blend(QString a,QString b,double amount,QString mask={},int mode=2) {
        Params p{{"strength",amount},{"mode",mode}};
        if(mask.isEmpty())return pair("combine",a,b,p);
        return node("combine",p,{{"a",a},{"b",b},{"mask",mask}});
    }
};

inline bool extraPlot(const QString &type) {
    return type.startsWith("vdm_")||QStringList{
        "quick_texture","output_albedo","output_grass_weight","output_scree_weight","output_rock_weight",
        "output_wear_mask","output_deposit_mask","output_talus_mask","output_named_mask",
        "output_water_depth","river","river_params","coordinate","distortion","uv_remap","curve_generator","mimic","weightmap",
        "bake_light","normal_map","normal_combine","split_height","select_id","select_compare","id_convert",
        "layers","split_color","pack_color","adjust_color","tint","gamma"}.contains(type);
}

// Every recipe connects the highlighted operation to a visible height or an
// actual paint channel. Vector operations retain both horizontal components up
// to triangulation. Colour operations feed a scalar channel before painting.
inline void extraRecipe(Graph &r,const QString &type,const QString &source,const QString &guide,
                        QString &height,QString &highlight,int variant=0) {
    if(type=="output_water_depth") {
        if(variant) {
            const auto network=r.op("waterways",source,{{"area",.0006},{"width",12}});
            r.op(type,network);
            r.g.connections.back().fromPort="field5";
            height=r.op("levels",network);
            r.g.connections.back().fromPort="field1";
            highlight=network;
        } else {
            height=r.op("river",source,{{"depth",4},{"width",12}});
            r.op(type,height);
            r.g.connections.back().fromPort="field3";
            highlight=height;
        }
        return;
    } else if(type=="quick_texture" || type.startsWith("output_")) {
        const auto erosion=r.op("erode",source,{{"iterations",2},{"strength",.6}});
        const auto scree=r.op("weather",erosion,{{"iterations",4},{"repose",25},{"production",.6}});
        height=scree;
        const auto paint=r.node("quick_texture",{{"moisture",variant?.5:.2}},{{"value",scree},{"wear",erosion},{"talus",scree}});
        r.g.connections[r.g.connections.size()-2].fromPort="field6";
        r.g.connections.back().fromPort="field3";
        r.op("output_albedo",paint);
        auto out=[&](QString id,QString input,int index) {
            r.op(id,input);
            r.g.connections.back().fromPort=QString("field%1").arg(index);
        };
        out("output_grass_weight",paint,1);
        out("output_scree_weight",paint,2);
        out("output_rock_weight",paint,3);
        out("output_wear_mask",erosion,6);
        out("output_deposit_mask",erosion,7);
        out("output_talus_mask",scree,3);
        r.op("output_named_mask",scree,{{"maskName","Talus"}});
        r.g.connections.back().fromPort="field3";
        highlight=r.op("split_color",paint,{{"field",variant?1:2}});
        return;
    }
    const int seed=71+variant*53;
    auto uv=[&](const QString &coords) {
        const auto id=r.node("uv_remap",{{"boundary",1}},{{"value",source},{"u",coords},{"v",coords}});
        r.g.connections.back().fromPort="v";
        return id;
    };
    auto mark=[&](QString id){height=highlight=id;};
    auto palette=[&](){return r.op("palette",source,{{"colors",2}});};
    auto ridges=[&](){return r.node("ridge",{{"seed",seed},{"scale",37}});};
    if(type=="coordinate") {
        auto coords=r.node(type,{{"direction",30+variant*10},{"zoomX",1.4},{"zoomZ",.7}});
        height=uv(coords);
        highlight=coords;
    } else if(type=="distortion"||type=="uv_remap") {
        auto coords=r.node("distortion",{{"strength",type=="distortion"?.72:.45},{"mode",type=="distortion"?0:2},
                                          {"repeat",3+variant},{"radius",.65}});
        mark(uv(coords));
    } else if(type=="curve_generator") {
        mark(r.node(type,{{"period",.29},{"direction",35+variant*10},{"amplitude",.74}}));
    } else if(type.startsWith("vdm_")) {
        auto project=[&](const QString &node) {
            return r.op("vdm_to_hf",node,{{"fill",1},{"cliffAngle",48}});
        };
        auto mesh=r.op("vdm_from_hf",source,{{"amplitude",.76},{"offset",6}});
        if(type=="vdm_primitive"||type=="vdm_to_hf"||type=="vdm_repair") {
            mesh=r.op("vdm_primitive",mesh,{{"kind",type=="vdm_primitive"?1:3},
                {"pinch",.5},{"direction",25+variant*15},{"amplitude",.32}});
        } else if(type=="vdm_displace"||type=="vdm_analyze"||type=="vdm_compare"||type=="vdm_remap") {
            mesh=r.node("vdm_displace",{{"distance",16+variant*4}},{{"value",mesh},{"guide",guide}});
        } else if(type!="vdm_from_hf") {
            mesh=r.op("vdm_noise",mesh,{{"strength",8+variant},{"seed",seed},{"scale",22}});
        }
        if(type=="vdm_detail")mesh=r.op(type,mesh,{{"strength",.82},{"radius",7}});
        if(type=="vdm_optimize"||type=="vdm_repair")mesh=r.op(type,mesh,{{"iterations",10}});
        if(type=="vdm_output")mesh=r.op(type,mesh,{{"horizontal",1.9},{"amplitude",1.12}});
        mark(project(mesh));
        if(type=="vdm_analyze")highlight=r.op(type,mesh);
        if(type=="vdm_compare")highlight=r.node(type,{{"scale",16}},{{"value",mesh},{"b",source}});
        if(type=="vdm_remap")highlight=r.node(type,{},{{"value",mesh},{"sample",guide}});
        if(type=="vdm_to_hf") {
            r.op("output_rockiness",height);
            r.g.connections.back().fromPort="cliff";
        }
    } else if(type=="river"||type=="river_params") {
        auto curve=r.op("river_params",guide,{{"start",.18},{"middle",1.},{"end",.38}});
        height=r.node("river",{{"width",20+variant*2},{"depth",13},{"bankWidth",6}},{{"value",source},{"widthMap",curve}});
        if(type=="river_params")highlight=curve;
        else {
            r.op("output_region",height);
            r.g.connections.back().fromPort="field1";
            highlight.clear();
        }
    } else if(type=="mimic") {
        mark(r.node(type,{},{{"value",source},{"reference",ridges()}}));
    } else if(type=="weightmap") {
        highlight=r.node(type,{{"favor",1},{"field",1}},{{"value",guide},{"b",source},{"c",ridges()}});
    } else if(type=="normal_map"||type=="normal_combine") {
        auto normal=r.op("normal_map",source);
        if(type=="normal_combine") {
            auto detail=r.op("normal_map",ridges());
            normal=r.node(type,{{"strength",.87}},{{"value",normal},{"b",detail}});
        }
        highlight=r.op("split_color",normal,{{"field",0}});
    } else if(type=="split_height") {
        highlight=r.op(type,source,{{"field",1},{"clipping",2}});
    } else if(type=="select_id"||type=="id_convert") {
        auto ids=r.op("id_convert",source,{{"count",5}});
        if(type=="select_id")highlight=r.op(type,ids,{{"count",5},{"firstId",1}});
        else mark(ids);
    } else if(type=="select_compare") {
        highlight=r.node(type,{{"comparison",1}},{{"value",source},{"b",guide}});
    } else if(type=="bake_light") {
        highlight=r.op(type,source,{{"direction",120+variant*30}});
    } else if(type=="split_color")highlight=r.op(type,palette(),{{"field",1}});
    else {
        QString colors;
        if(type=="pack_color")colors=r.node(type,{},{{"value",source},{"green",guide},{"blue",ridges()}});
        else if(type=="layers") {
            auto lava=r.op("palette",guide,{{"colors",3}});
            colors=r.node(type,{},{{"value",palette()},{"b",lava},{"mask",guide}});
        } else colors=r.op(type,palette());
        highlight=r.op("split_color",colors,{{"field",3}});
    }
}

inline void supplementalChecks(const QJsonArray &catalog,const std::shared_ptr<HeightmapData> &original,const std::atomic_bool &stop,
                               QMap<QString,int> &counts,QJsonArray &records) {
    for(auto spec:catalog) {
        const auto type=spec.toObject()["type"].toString();
        if(!extraPlot(type))continue;
        for(int variant=0;variant<2;++variant) {
            TerrainInstance t;
            t.id=type+QString::number(variant);t.name=type;
            t.image=t.original=original;t.width=t.depth=192;t.low=8;t.high=104;
            Graph r;r.g.id=t.id;r.g.name=t.name;
            auto source=r.node("grayscale");
            auto guide=r.node("linear_gradient",{{"profile",variant}});
            QString height=source,highlight;
            extraRecipe(r,type,source,guide,height,highlight,variant);
            r.op("output_height",height);
            if(!highlight.isEmpty())r.op("output_region",highlight);
            bool reached=false;
            auto inspect=[&](const QString &id,const QString &kind,const terrain::Grid &v,const terrain::Grid *before,double ms) {
                if(type!=kind)return;
                auto [lo,hi]=std::minmax_element(v.begin(),v.end());
                int changed=0;
                for(size_t k=0;k<v.size();++k) {
                    if(!std::isfinite(v[k]))throw std::runtime_error("nonfinite "+type.toStdString());
                    changed+=before&&v[k]!=(*before)[k];
                }
                if(*hi>*lo && (!before || changed || kind.startsWith("output_")))reached=true;
                records.append(Params{{"tile",4+variant},{"id",id},{"type",kind},{"min",*lo},{"max",*hi},
                    {"changed",changed},{"ms",ms},{"ok",std::isfinite(*lo)&&std::isfinite(*hi)}});
            };
            QString error;
            if(!bakeTerrain(t,r.g.toJson(),error,stop,variant?192:160,{},16,0,inspect))
                throw std::runtime_error((type+" "+error).toStdString());
            if(!reached)throw std::runtime_error("supplemental graph produced no variation "+type.toStdString());
            ++counts[type];
        }
    }
}

// Keep the baseline continents intact. Each snow graph consumes a completed
// continent, including the original coast, at its actual vertical scale.
inline PcgGraph snowGraph(const TerrainInstance &t) {
    Graph r;
    r.g.id=t.id;r.g.name=t.name;
    auto src=r.node("grayscale");
    auto snow=r.op("snow_world_v1",src,{{"lineY",t.low+.35*(t.high-t.low)},{"travel",1.},
                                        {"fullCover",2.},{"transition",20.}});
    r.op("output_snow_depth",snow);
    r.g.connections.back().fromPort="depth";
    r.op("output_snow_cover",snow);
    r.g.connections.back().fromPort="cover";
    r.op("output_height",snow);
    return r.g;
}

// Four independent coasts with overlapping, separately editable subregions.
// Interleave two families of postprocessing so every operation can reach a
// terminal at least twice without exceeding the editor's 64-node limit.
PcgGraph province(int tile,const TerrainInstance &t,QString bitmap) {
    Graph r;
    r.g.id=t.id;r.g.name=t.name;
    const int seed=937+tile*391,angle=tile*67-15;
    const bool east=tile%2;
    // Distinct dominant features: caldera, prism highlands, wind-carved
    // terraces and a fault cutting across a folded range.
    const double cones[]={.235,.154,.171,.142},peaks[]={.92,.72,.64,.65};
    const double ranges[]={.061,.076,.046,.105},spurs[]={.51,.52,.54,.68};
    const double domes[]={.89,.62,.66,.64},crystals[]={.59,.99,.67,.64};
    const double dunes[]={.19,.21,.32,.155},faults[]={.38,.27,.51,.58};
    const double scales[]={38,23,29,49},softness[]={.56,.38,.9,.36};
    const double sign=east?-1.:1.,north=tile<2?-1.:1.;
    QJsonArray outline;
    for(int j=0;j<24;++j) {
        double a=terrain::turn*j/24,rad=.387+.036*std::cos(3*a+tile*2)+
            .048*std::sin(5*a+tile)+.028*std::sin(8*a-tile);
        outline.append(QJsonArray{.5+rad*std::cos(a),.5+rad*std::sin(a)});
    }
    QJsonArray shapes{Params{{"kind",0},{"points",outline},{"rough",.016},{"inside",.03},{"outside",.01},{"height",1}}};
    auto coast=r.node("shapes",{{"seed",seed},{"field",3},{"scale",24},{"shapes",shapes}});
    auto floor=r.op("shelf",coast,{{"shelfWidth",.045},{"slopeWidth",.054},{"shelfDepth",15},{"oceanDepth",52},
                                     {"landWidth",.1},{"landRise",26+tile*4}});
    floor=r.node("coast",{{"direction",angle}},{{"value",floor},{"distance",coast}});
    auto inland=r.op("levels",coast,{{"inMin",.008},{"inMax",.075},{"outMin",0},{"outMax",1}});
    auto source=east?r.node("grayscale"):r.node("image_input",{{"bitmap",bitmap}});
    auto perlin=r.node("perlin",{{"seed",seed},{"scale",49}});
    auto cell=r.node("voronoi",{{"field",2},{"seed",seed+2},{"scale",29+tile*3}});
    auto detail=east?source:r.node("fractal",{{"seed",seed+7},{"scale",41},{"octaves",5}});
    auto ridges=east?r.node("ridge",{{"seed",seed},{"warp",25},{"scale",51}}):perlin;
    auto cone=r.node("volcano",{{"seed",seed},{"radius",cones[tile]},{"amplitude",peaks[tile]},{"mouth",.32+.028*tile},
                       {"centerX",.5-.131*sign},{"centerZ",.5+.142*north},{"warp",tile?9:5}});
    auto ribbon=r.node("ranges",{{"direction",angle},{"seed",seed},{"radius",ranges[tile]},{"scale",scales[tile]},{"warp",tile==3?24:12},{"amplitude",spurs[tile]}});
    auto spines=r.node("islands",{{"direction",angle+68},{"seed",seed},{"radius",.05},{"scale",39},{"amplitude",domes[tile]},
                                  {"centerX",.5+.15*sign},{"centerZ",.5+.079*north}});
    auto mesas=r.op("crystallize",cell,{{"grid",int(east)},{"seed",seed},{"steps",6},{"cellSize",tile==1?15:10+3*tile},{"cut",.26},{"bevel",.17},{"variation",.28}});
    auto arc=r.node("ring",{{"radiusX",tile==1?.266:.19},{"radiusZ",tile==1?.206:.154},{"ring",tile==1?.24:.51},{"direction",angle},
                       {"centerX",.5+.15*sign},{"centerZ",.5+.14*north}});
    auto sand=r.node("dunes",{{"seed",seed},{"direction",angle+40},{"scale",11+tile*2},{"warp",16},{"amplitude",dunes[tile]}});
    auto impacts=r.node("craters",{{"seed",seed},{"scale",scales[tile]},{"rim",.166},{"amplitude",.63}});
    auto zone=r.node("divide",{{"seed",seed},{"centerX",tile<2?.44:.62},{"warp",41},{"feather",.17}});
    auto relief=r.node("mix",{},{{"a",east?impacts:sand},{"b",east?sand:impacts},{"t",zone}});
    auto pocket=r.node("radial",{{"centerX",.5+.12*sign},{"centerZ",.5-.156*north},{"radius",tile==3?.35:.262}});
    auto rift=r.node("fault",{{"seed",seed},{"scale",123},{"direction",angle-45},{"softness",softness[tile]},{"warp",18},{"centerX",.5+.12*sign},{"centerZ",.5-.156*north},{"amplitude",faults[tile]}});
    auto plate=r.op("terrace",rift,{{"steps",tile==2?13:9},{"variation",.203},{"plateau",.12}});
    auto gradient=r.node("linear_gradient",{{"profile",1},{"points",QJsonArray{
        QJsonArray{.5,.5+.32*north},QJsonArray{.5,.5-.31*north}}}});
    auto spine=r.blend(ribbon,spines,.67);
    spine=r.blend(spine,cone,1.,{},0);
    spine=r.blend(spine,mesas,crystals[tile],arc);
    spine=r.node("displace",{{"vectorMode",2},{"distance",8+tile*2}},
                 {{"value",spine},{"dx",perlin},{"dz",detail}});
    auto base=r.op("levels",relief,{{"inMin",0},{"inMax",1},{"outMin",.032},{"outMax",.50}});
    base=r.blend(base,plate,1.,pocket);
    base=r.node("addnoise",{{"strength",east?.115:.14}},{{"value",base},{"noise",ridges},{"mask",gradient}});
    auto rock=r.blend(base,spine,.85);
    auto band=east?r.node("spline",{{"radius",.033},{"points",QJsonArray{QJsonArray{.15,.77},
        QJsonArray{.48,.58},QJsonArray{.57,.31},QJsonArray{.79,.21}}}}):arc;
    rock=r.blend(rock,band,tile==3?.172:.074,{},3);
    auto control=source;
    rock=r.node("strata",{{"direction",angle},{"strength",.026}},{{"value",rock},{"guide",control}});
    auto peakMask=east?r.node("isolate",{{"radiusX",.49},{"radiusZ",.49},{"feather",.12}}):QString{};
    auto extent=east?peakMask:r.node("footprint",{{"inset",.005},{"feather",.048}});
    auto coverage=east?extent:r.pair("multiply",extent,r.node("constant",{{"value",.96}}));
    auto rockWeight=east?r.op("slope",rock,{{"min",.43}}):QString{};
    auto colors=east?control:r.op("palette",control,{{"colors",2}});
    auto patches=east?control:r.op("select_color",colors,{{"colorA",0x558955},{"tolerance",.07},{"feather",.14}});
    QString region,wear,sediment,bank,wet;
    if(east) {
        rock=r.op("transform",rock,{{"direction",tile==1?-18:19},{"zoomX",.92},{"zoomZ",.97}});
        // Leave headroom before bias and curve operators clamp to [0,1].
        rock=r.op("levels",rock,{{"inMin",.043},{"inMax",tile==3?1.58:1.33},{"outMin",0},{"outMax",1.}});
        rock=r.op("biasgain",rock,{{"bias",.487},{"gain",.48}});
        rock=r.op("limit_height",rock,{{"min",.018},{"max",.972}});
        rock=r.op("point_curve",rock,{{"interpolation",1}});
        auto smooth=r.op("blur",rock,{{"radius",4},{"blurMode",2}});
        auto erosion=r.op("erode",smooth,{{"iterations",2},{"strength",.91}});
        wear=r.pair("subtract",smooth,erosion);
        rock=r.op("weather",erosion,{{"iterations",3},{"talus",.002}});
        sediment=r.pair("subtract",rock,erosion);
        auto rough=r.op("roughness",rock);
        auto light=r.op("aspect",rock,{{"direction",angle}});
        auto curve=r.op("curvature",rock);
        auto highlights=r.op("occlusion",rock);
        region=r.node("switch",{{"feather",.16}},{{"a",light},{"b",curve},{"c",highlights},
                           {"d",rough},{"t",patches}});
        auto flow=r.op("flow",rock);
        auto drainage=r.op("drainage",rock);
        bank=r.op("waterways",drainage,{{"area",.0006},{"field",0}});
        wet=r.node("moisture",{{"area",.001}},{{"value",drainage},{"rain",flow},{"water",bank}});
    } else {
        auto wave=r.op("ramp",rock,{{"period",.27},{"skew",.8}});
        rock=r.blend(rock,wave,.064,patches);
        rock=r.op("equalize",rock,{{"strength",.29}});
        rock=r.op("curve",rock,{{"exponent",1.31}});
        rock=r.op("snowpack",rock,{{"snowLine",.55},{"drift",.82},{"thickness",.076}});
        auto ridged=r.op("flip",rock,{{"axis",tile}});
        auto ridgeMask=r.op("invert",gradient);
        rock=r.blend(rock,ridged,tile==2?.37:.18,ridgeMask,7);
        auto scar=r.op("altitude",rock,{{"min",.24},{"max",.57}});
        auto exposed=r.op("morph",scar,{{"radius",3}});
        region=r.op("chance",exposed,{{"density",.84},{"seed",seed}});
        auto high=r.op("worldheight",rock,{{"relative",0},{"min",105},{"max",265}});
        auto smooth=r.op("blur",rock,{{"radius",4},{"blurMode",1},{"direction",angle}});
        rock=r.op("erode",smooth,{{"strength",.85},{"iterations",2}});
        wear=r.pair("subtract",smooth,rock);
        sediment=r.pair("subtract",rock,smooth);
        bank=r.node("waterways",{{"field",0},{"area",.0008}},{{"value",rock},{"rain",high}});
        wet=r.node("moisture",{{"area",.0009}},{{"value",rock},{"water",bank}});
    }
    auto carved=r.op("levels",rock,{{"inMin",0},{"inMax",east?1.01:1.09},{"outMin",.012},{"outMax",.68}});
    auto land=r.blend(floor,carved,1.,inland);
    r.op("output_height",land);
    r.op("output_coverage",coverage);
    r.op("output_region",region);
    r.op("output_wetness",wet);
    r.op("output_erosion",wear);
    r.op("output_sediment",sediment);
    if(east)r.op("output_rockiness",rockWeight);
    r.op("output_riverbank",bank);
    return r.g;
}

// Alter one branch at a time and measure the *terminal* relief on land.
// Nonconstant intermediate values alone do not catch a disconnected mask,
// an overwritten branch, or a filter that is clipped by later operations.
void checkInfluence(const TerrainInstance &t,const PcgGraph &g,int tile) {
    constexpr int side=224;
    std::atomic_bool stop{false};
    const auto baseline=previewHeight(t,g.toJson(),{},-1,stop,side,62);
    check(bool(baseline),"landform reference preview");
    int checked=0;
    for(auto &node:g.nodes) {
        const auto &type=node.type;
        const bool generator=QStringList{"volcano","ranges","islands","craters","dunes","fault"}.contains(type);
        if(!generator && !QStringList{"terrace","displace","crystallize"}.contains(type))continue;
        auto alternate=g;
        for(auto &n:alternate.nodes)if(n.id==node.id) {
            if(generator) {
                n.parameters["amplitude"]=0;
                if(type=="volcano"||type=="craters")n.parameters["rim"]=0;
            } else {
                QString input;
                for(auto &c:g.connections)if(c.toNode==node.id&&c.toPort=="value")input=c.fromNode;
                check(!input.isEmpty(),"filter has primary input");
                for(auto &c:alternate.connections)if(c.fromNode==n.id)c.fromNode=input;
            }
        }
        auto changed=previewHeight(t,alternate.toJson(),{},-1,stop,side,62);
        check(bool(changed),"landform ablation preview");
        int cells=0,largest=0;
        for(size_t k=0;k<baseline->values.size();++k) {
            const int y=baseline->values[k],delta=std::abs(y-int(changed->values[k]));
            if(y*300<65*65535)continue;
            cells+=delta*300>=65535;
            largest=std::max(largest,delta);
        }
        std::cout<<"impact "<<tile<<" "<<type.toStdString()<<" changed "<<cells
                 <<" max blocks "<<largest*300./65535<<std::endl;
        if(cells<32||largest*300<2*65535)
            throw std::runtime_error("inactive final landform: "+type.toStdString());
        ++checked;
    }
    check(checked==9,"all nine creative branches affect every continent");
}

// Hypsometric relief from measured world columns, independent of the GPU
// viewport and of the terrain graph preview resolution.
void reliefMap(const QImage &data,QString path) {
    const int n=data.width(),stride=std::max(1,n/2048),m=n/stride;
    std::vector<float> elevation(m*m);
    for(int z=0;z<m;++z)for(int x=0;x<m;++x) {
        int sum=0;
        for(int dz=0;dz<stride;++dz) {
            auto row=reinterpret_cast<const quint16*>(data.constScanLine(z*stride+dz));
            for(int dx=0;dx<stride;++dx)sum+=row[x*stride+dx];
        }
        elevation[z*m+x]=sum/(218.f*stride*stride);
    }
    auto at=[&](int x,int z){return elevation[std::clamp(z,0,m-1)*m+std::clamp(x,0,m-1)];};
    struct Tint {double y,r,g,b;};
    constexpr Tint ramp[]={{0,13,30,56},{15,19,51,83},{40,31,91,119},{53,53,143,157},
        {61.9,119,203,192},{62,239,219,169},{71,170,193,130},{91,93,151,107},
        {124,68,113,88},{162,167,168,105},{198,188,146,101},{236,131,118,120},
        {270,209,209,213},{301,251,251,248}};
    QImage color(m,m,QImage::Format_RGB32);
    for(int z=0;z<m;++z) {
        auto row=reinterpret_cast<QRgb*>(color.scanLine(z));
        for(int x=0;x<m;++x) {
            const double y=at(x,z);
            int i=0;
            while(ramp[i+1].y<y)++i;
            const auto &a=ramp[i],&b=ramp[i+1];
            const double fraction=(y-a.y)/(b.y-a.y);
            const double dx=(at(x+1,z)-at(x-1,z))*.19,dz=(at(x,z+1)-at(x,z-1))*.19;
            const double light=(.48*dx+.57*dz+.67)/std::sqrt(1+dx*dx+dz*dz);
            const double scale=1+(y<62?.18:.64)*(light-.59);
            auto shade=[&](double l,double h) {return std::clamp(qRound(scale*std::lerp(l,h,fraction)),0,255);};
            row[x]=qRgb(shade(a.r,b.r),shade(a.g,b.g),shade(a.b,b.b));
        }
    }
    check(color.save(path+"/relief.png"),"save hypsometric evidence");
    if(m>1024)check(color.scaledToWidth(1024,Qt::SmoothTransformation).save(path+"/overview.png"),"save overview");
}

void checkMap(const World &w,QString folder) {
    const int n=w.width,h=n/2;
    // Classify all actual world columns. Four-connected land must remain
    // separated by unbroken sea at the borders and in both central straits.
    std::vector<uint8_t> land(n*n);
    QImage map(n,n,QImage::Format_Grayscale16);
    int low[4][16],high[4][16]{},wet[4]{},count[4]{},large[4]{};
    for(auto &row:low)std::fill_n(row,16,320);
    bool open=true;
    for(int z=0;z<n;++z) {
        auto pixels=reinterpret_cast<quint16 *>(map.scanLine(z));
        for(int x=0;x<n;++x) {
            int tile=(x>=h)+2*(z>=h);
            const int y=w.heights[z*n+x];
            pixels[x]=quint16(std::clamp(y,0,300)*218);
            if(y<w.seaLevel) {++wet[tile];continue;}
            if(x==0||z==0||x==n-1||z==n-1||x==h||z==h)open=false;
            const int cell=(x%h)*4/h+4*((z%h)*4/h);
            low[tile][cell]=std::min(low[tile][cell],y);
            high[tile][cell]=std::max(high[tile][cell],y);
            land[z*n+x]=1;
        }
    }
    check(open,"each coast separated by open ocean");
    std::vector<int> queue;
    for(int k=0;k<n*n;++k)if(land[k]) {
        queue.clear();queue.push_back(k);land[k]=0;
        for(size_t i=0;i<queue.size();++i) {
            int j=queue[i];
            for(int v:{j-1,j+1,j-n,j+n})if(land[v]) {land[v]=0;queue.push_back(v);}
        }
        const int tile=(k%n>=h)+2*(k/n>=h);
        if(queue.size()>size_t(h)*h/1000)++large[tile];
        count[tile]=std::max(count[tile],int(queue.size()));
    }
    for(int tile=0;tile<4;++tile) {
        int varied=0;
        for(int k=0;k<16;++k)varied+=high[tile][k]-low[tile][k]>35;
        std::cout<<"land "<<tile<<" main "<<count[tile]<<" total "<<h*h-wet[tile]
            <<" large "<<large[tile]<<" varied "<<varied<<std::endl;
        check(large[tile]==1 && count[tile]>h*h/4 && count[tile]>.995*(h*h-wet[tile]) &&
              wet[tile]>h*h/4 && varied>=10,"one complex continent per quadrant");
    }
    reliefMap(map,folder);
    check(map.save(folder+"/height.png"),"save height evidence");
}

// A closed hollow is not a level drain. With particles disabled the
// deposition field should respect the same symmetry as the basin.
inline void basinChecks() {
    using namespace wb::terrain;
    constexpr int n=67,c=n/2;
    Grid bed(n*n),out(n*n);
    for(int z=0;z<n;++z)for(int x=0;x<n;++x) {
        const int u=x-c,v=z-c;
        bed[z*n+x]=float(.15+.65*(u*u+v*v)/(2.*c*c));
    }
    std::atomic_bool stop=false;
    QString error;
    QJsonObject settings{{"iterations",3},{"particleShare",0},{"strength",.5},
                         {"featureScale",10},{"bedStrength",.3},{"transport",.4},
                         {"depositRate",.3},{"pathLength",8}};
    const SnowScale scale{1,1,80,0};
    Op op{n,n,stop,settings,[](const char*)->const Grid*{return nullptr;},&bed,nullptr,
          out,1ull<<24,error,0,80,0,1,1,80};
    auto solve=[&](int field) {
        settings["field"]=field;
        check(erodeWorld("erode",op,scale) && error.isEmpty(),"closed hollow erosion");
        return out;
    };
    const auto surface=solve(0),cut=solve(2),fill=solve(3);
    check(fill[c*n+c]>0 && surface[c*n+c]>bed[c*n+c],"sediment reaches the closed low point");
    double deviation=0,total=0;
    for(int z=0;z<n;++z)for(int x=0;x<n;++x) {
        const int k=z*n+x;
        check(std::abs(surface[k]-bed[k]+cut[k]-fill[k])<1.e-6,"bed and sediment exchange disagree");
        deviation+=std::abs(fill[k]-fill[z*n+n-1-x]);
        total+=fill[k];
    }
    check(total>0 && deviation<total*.005,"a symmetric basin acquired directional streaks");
    // Compare volumes, not sample sums. Endpoints have half the area
    // on each axis. The dividing wall seals two independent catchments.
    Grid mask(n*n,1.f);
    for(int z=0;z<n;++z)mask[z*n+c]=0;
    op.mask=&mask;
    const auto split=solve(0),donors=solve(2),deposits=solve(3);
    const natural::GridMetric metric(n,n,scale);
    for(int side:{-1,1}) {
        double removed=0,received=0;
        for(int z=0;z<n;++z) {
            const int wall=z*n+c;
            check(split[wall]==bed[wall] && !donors[wall] && !deposits[wall],"masked bed changed");
            for(int x=c+side;x>=0 && x<n;x+=side) {
                const int k=z*n+x;
                removed+=donors[k]*metric.weight(k);
                received+=deposits[k]*metric.weight(k);
                check(std::abs(split[k]-bed[k]+donors[k]-deposits[k])<1.e-6,"masked exchange accounting");
            }
        }
        check(received>0 && received<=removed+1.e-6,"a pocket received more sediment than its catchment supplied");
    }
    settings["depositRate"]=0.;
    for(float amount:solve(3))check(amount==0,"sediment settled despite zero deposition");
}

void run(const QString &folder,int side) {
    basinChecks();
    QTemporaryDir settings;
    check(settings.isValid()&&QDir().mkpath(folder),"isolated scratch directory");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    QImage input(512,512,QImage::Format_Grayscale16);
    auto original=std::make_shared<HeightmapData>();
    original->width=original->depth=512;
    for(int z=0;z<512;++z)for(int x=0;x<512;++x) {
        const auto value=quint16(32767+16380*std::sin(x*.025+std::sin(z*.033))+14900*std::cos((x+z)*.036));
        original->values.push_back(value);
        reinterpret_cast<quint16*>(input.scanLine(z))[x]=value;
    }
    original->buildBounds();
    QString error;
    const auto png=folder+"/stripes.png";
    check(input.save(png),"16-bit image fixture");
    auto token=terrain::bindBitmap(png,error,true);
    check(!token.isEmpty(),"bind generated PNG");
    std::atomic_bool stop{false};
    World w=World::create(WorldOptions{side*2,3199,62,9,0,true,side*2});
    w.environment.enabled=true;
    QMap<QString,int> counts;
    QJsonArray records;
    QElapsedTimer all;all.start();
    for(int i=0;i<4;++i) {
        TerrainInstance t;
        t.name=QStringList{"西北 · 星环火原","东北 · 晶脊高地","西南 · 风蚀阶海","东南 · 断谷山国"}.at(i);
        t.id="terrain-continent-"+QString::number(i+1);
        t.x=(i%2-1)*side;t.z=(i/2-1)*side;t.width=t.depth=side;
        t.low=0;t.high=300;t.feather=0;t.image=t.original=original;
        const auto g=province(i,t,token);
        std::cout<<"province "<<i<<" nodes "<<g.nodes.size()<<" wires "<<g.connections.size()<<std::endl;
        const auto recipe=g.toJson();
        if(!validateDraft(recipe,error))throw std::runtime_error(error.toStdString());
        if(side<4096) checkInfluence(t,g,i);
        clearTerrainCache();
        QElapsedTimer timer;timer.start();
        int seen=0;
        auto inspect=[&](const QString &id,const QString &type,const terrain::Grid &field,const terrain::Grid *before,double ms) {
            ++counts[type];++seen;
            float lo=1.e20f,hi=-1.e20f;
            int differs=0;
            for(size_t k=0;k<field.size();++k) {
                float v=field[k];
                if(!std::isfinite(v))throw std::runtime_error("non-finite "+id.toStdString());
                lo=std::min(lo,v);hi=std::max(hi,v);
                if(before && v!=(*before)[k])++differs;
            }
            const bool terminal=type.startsWith("output_");
            const bool effective=(type=="constant"||hi>lo)&&(!before || terminal || differs);
            records.append(Params{{"tile",i},{"id",id},{"type",type},{"ms",ms},{"min",lo},{"max",hi},
                                  {"changed",differs},{"ok",effective}});
            if(!effective||ms>350)std::cout<<id.toStdString()<<" "<<ms<<" ms range "<<lo<<" "<<hi
                                <<" changed "<<differs<<" ok "<<effective<<std::endl;
        };
        if(!bakeTerrain(t,recipe,error,stop,side,{},w.seaLevel,0,inspect))
            throw std::runtime_error(error.toStdString());
        std::cout<<"built "<<i<<" in "<<timer.elapsed()<<" ms incl audit"<<std::endl;
        check(seen==g.nodes.size(),"every authored node evaluated");
        for(const auto &field:t.rasters())if(field) {
            auto [a,b]=std::minmax_element(field->values.begin(),field->values.end());
            check(*a!=*b,"quantized output must not collapse to a constant");
        }
        if(i%2==0) {
            auto snow=t;
            snow.original=t.image;
            const auto graph=snowGraph(snow);
            seen=0;
            if(!bakeTerrain(snow,graph.toJson(),error,stop,std::min(side,1024),{},w.seaLevel,0,inspect))
                throw std::runtime_error(error.toStdString());
            check(seen==graph.nodes.size() && snow.snowDepth && snow.snowCover,"snow on completed continent");
        }
        w.heights.instances.push_back(t);
    }
    supplementalChecks(terrainCatalog(),original,stop,counts,records);
    for(auto entry:terrainCatalog()) {
        const QString type=entry.toObject()["type"].toString();
        if(counts.value(type)<2)throw std::runtime_error("missing repeated evaluation of "+type.toStdString());
    }
    std::cout<<"evaluations "<<records.size()<<", types "<<counts.size()<<" time "<<all.elapsed()<<std::endl;
    QFile report(folder+"/nodes.json");
    check(report.open(QIODevice::WriteOnly)&&report.write(QJsonDocument(records).toJson())>0,"node evidence");
    report.close();
    for(auto row:records)check(row.toObject()["ok"].toBool(),"constant field or inactive operation");
    checkMap(w,folder);
    clearTerrainCache();
    const auto path=folder+"/FourContinents.wbench";
    if(!saveProject(path,w,error))throw std::runtime_error(error.toStdString());
    World restored;
    if(!loadProject(path,restored,error))throw std::runtime_error(error.toStdString());
    check(w.heights.instances==restored.heights.instances && restored.width==2*side &&
          restored.depth==2*side,"all graphs and height fields survive save/reopen");
    std::cout<<"project bytes "<<QFileInfo(path).size()<<", total time "<<all.elapsed()<<" ms"<<std::endl;
    for(const auto &t:restored.heights.instances) {
        clearTerrainCache();
        check(bool(previewHeight(t,t.recipe,{},-1,stop,128,62)),"rebuild restored graph with its packed inputs");
    }
    if(side==4096) {
        Graph r;
        r.g.id="large";
        auto source=r.node("perlin",{{"seed",213}});
        auto cells=r.node("voronoi",{{"seed",241}});
        auto a=r.node("displace",{{"distance",12},{"vectorMode",2}},{{"value",cells},{"dx",cells},{"dz",source}});
        auto b=r.op("crystallize",a);
        r.op("output_height",b);
        r.op("output_wetness",r.op("waterways",b,{{"area",.0001},{"field",2}}));
        TerrainInstance full;
        full.id=r.g.id;full.name="Full";
        QElapsedTimer timer;timer.start();
        if(!bakeTerrain(full,r.g.toJson(),error,stop,8192,{},62,0,
            [](const QString &,const QString &type,const terrain::Grid &,const terrain::Grid *,double ms) {
                std::cout<<"8192 "<<type.toStdString()<<" "<<ms<<" ms"<<std::endl;
            }))throw std::runtime_error(error.toStdString());
        check(full.image->width==8192 && full.channels[0] && full.channels[0]->depth==8192,
              "single native 8K graph with drainage");
        std::cout<<"8192 total "<<timer.elapsed()<<" ms"<<std::endl;
    }
}
}
