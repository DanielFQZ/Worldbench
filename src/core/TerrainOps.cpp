#include "TerrainOps.h"
#include "TerrainColor.h"
#include "Heightmap.h"
#include <QSet>

namespace wb::terrain {
void addTerrainOps(QJsonArray &catalog) {
    auto add=[&](const char *id,const char *name,const char *category,const char *help,
                 QJsonArray inputs,QJsonObject p,QJsonObject choices={}) {
        catalog.append(QJsonObject{{"type",id},{"name",name},{"category",category},
            {"description",help},{"inputs",inputs},{"parameters",p},{"choices",choices}});
    };
    const QJsonArray components{"灰度","RGB 颜色","红通道","绿通道","蓝通道","透明度"};
    add("image_input","图像输入","生成","每个节点单独选择 PNG。共享到其他电脑后可在此重新定位。灰度模式保留 16 位灰度。",
        {},{{"component",0}},{{"component",components}});
    add("palette","调色板与常量色","生成","把灰度映射到颜色，RGB 输出可接颜色选择或导出位图。",
        {"value"},{{"component",1},{"colors",0},{"colorA",1055064},{"colorB",15195861}},
        {{"component",components},{"colors",QJsonArray{"双色渐变","常量色","海岸与高山","熔岩","自定义色带"}}});
    add("select_color","颜色选择","选区","接 RGB 颜色，按目标颜色、容差和羽化生成蒙版。",
        {"value"},{{"colorA",1055064},{"tolerance",.12},{"feather",.08}});
    const QJsonArray boundary{"钳制","镜像","循环"};
    const QJsonArray section{QJsonArray{.21,.27},QJsonArray{.5,.15},QJsonArray{.8,.33},
        QJsonArray{.7,.69},QJsonArray{.45,.82},QJsonArray{.14,.57}};
    const QJsonArray figures{QJsonObject{{"kind",1},{"points",section},{"inside",.04},
        {"outside",.02},{"height",.8},{"opacity",1},{"operation",0},{"rough",.012},{"group",0}}};
    add("shapes","形状","生成","在预览上拖动轮廓。距离以图幅为单位，内部为正，接大陆架可塑造海岸。",
        {},{{"shapes",figures},{"field",0},{"seed",42},{"scale",48}},
        {{"field",QJsonArray{"形状高度","内部蒙版","外部蒙版","有符号距离","轮廓线"}}});
    add("shelf","大陆架","塑形","接形状的有符号距离。宽度以图幅为单位，水深与陆高按方块数。海平面跟随地形映射，可加偏移。",
        {"value","mask"},{{"seaOffset",0},{"shelfWidth",.075},{"shelfDepth",8},
        {"slopeWidth",.12},{"oceanDepth",40},{"landWidth",.16},{"landRise",72}});
    add("voronoi","细胞噪声","生成","尺度按世界格距计算。距离差低处为裂缝，单元编号用于分区。",
        {},{{"scale",68},{"seed",42},{"jitter",1},{"octaves",1},{"metric",0},{"field",2},{"persistence",.5}},
        {{"field",QJsonArray{"最近距离 F1","次近距离 F2","边界 F2 − F1","单元编号"}},
         {"metric",QJsonArray{"欧氏距离","曼哈顿距离","切比雪夫距离"}}});
    add("crystallize","晶格化","塑形","按单元统计方式取样。可接独立采样图。间隙与倒角为格宽比例，量化为零时保留原高度。",
        {"value","sample","mask"},{{"cellSize",26},{"grid",0},{"direction",0},{"steps",0},
        {"variation",.055},{"gap",.025},{"bevel",.09},{"cut",.18},{"seed",42},{"field",0}},
        {{"grid",QJsonArray{"正六边形","方格"}},{"field",QJsonArray{"高度","单元编号","边缘蒙版","顶部蒙版"}}});
    add("linear_gradient","线性渐变","生成","在预览上拖动起点和终点，控制方向与跨度。",{},
        {{"points",QJsonArray{QJsonArray{.1,.5},QJsonArray{.9,.5}}},{"repeat",1},{"boundary",0},{"profile",0}},
        {{"boundary",boundary},{"profile",QJsonArray{"线性","平滑","加速","减速"}}});
    add("ring","椭圆与环带","生成","可旋转的椭圆或环形渐变。环心比为零时生成实心椭圆。",{},
        {{"centerX",.5},{"centerZ",.5},{"radiusX",.42},{"radiusZ",.32},{"direction",0},{"ring",0},{"exponent",1}});
    for(int i=0;i<6;++i) {
        const char *ids[]={"volcano","craters","dunes","fault","ranges","islands"};
        const char *names[]={"火山锥","陨石坑群","定向沙丘","断层与裂谷","分支山脉","岛链"};
        const char *help[]={"调整锥体半径、火山口和口沿。","用种子控制撞击点，尺度控制坑间距。",
            "方向控制沙脊走向，偏斜控制迎风坡。","正断层与双侧裂谷可切换。",
            "沿主脊分布两侧的支脉。","沿起伏的中心线排列大小不一的岛屿。"};
        QJsonObject p{{"seed",42},{"warp",14},{"amplitude",.85}};
        if(i==0||i==3||i==4||i==5) {p["centerX"]=.5;p["centerZ"]=.5;}
        if(i==0) {p["radius"]=.4;p["mouth"]=.24;p["rim"]=.1;}
        if(i==1) {p["scale"]=74;p["rim"]=.14;}
        if(i>=2) {p["direction"]=25;p["scale"]=i==2?42:96;}
        if(i==2) p["skew"]=.72;
        if(i==3) {p["rift"]=1;p["softness"]=.16;}
        if(i>=4) p["radius"]=i==4?.22:.115;
        add(ids[i],names[i],"生成",help[i],{"mask"},p);
    }
    add("addnoise","添加噪声","塑形","可接外部噪声图，未连接时生成柏林噪声。",{"value","noise","mask"},
        {{"strength",.13},{"scale",32},{"seed",42}});
    add("occlusion","环境光遮蔽","选区","从多个方向与距离估计地形遮蔽，凹处偏暗。",{"value"},
        {{"radius",24},{"strength",1}});
    add("biasgain","偏置与增益","塑形","偏置调整中值，增益调整对比。两者为 0.5 时保留输入。",{"value","mask"},
        {{"bias",.5},{"gain",.5}});
    add("limit_height","钳制","塑形","限制输入的上下界，保留区间内的原值。",{"value","mask"},{{"min",.2},{"max",.8}});
    add("point_curve","多点曲线","塑形","拖动控制点调整输入与输出。右键删点，可切换分段线性与平滑贝塞尔。",{"value","mask"},
        {{"points",QJsonArray{QJsonArray{0,0},QJsonArray{.32,.18},QJsonArray{.72,.85},QJsonArray{1,1}}},{"interpolation",1}},
        {{"interpolation",QJsonArray{"线性","贝塞尔"}}});
    add("equalize","均衡化","塑形","使用整张图的累计直方图重排高度。",{"value","mask"},{{"strength",1},{"equalizationMode",0}},
        {{"equalizationMode",QJsonArray{"中秩","固定区间","区间归一","自适应"}}});
    auto equal=catalog.last().toObject();
    equal["labels"]=QJsonObject{{"equalizationMode","均衡模式"}};
    catalog.replace(catalog.size()-1,equal);
    add("morph","扩张与收缩","塑形","正半径扩张，负半径收缩。高斯半径为标准差，整格方形仅包含半径内的采样点。",{"value","mask"},{{"radius",6}});
    add("flip","翻转","塑形","镜像或交换两个坐标轴。",{"value","mask"},{{"axis",0}},
        {{"axis",QJsonArray{"水平镜像","垂直镜像","交换 X / Z","双轴镜像"}}});
    add("chance","概率蒙版","选区","按输入权重与固定种子散布，尺度决定散点大小。",{"value"},{{"seed",42},{"density",.7},{"scale",2}});
    add("ramp","高度折返","塑形","沿高度重复折返，制作层纹。",{"value","mask"},{{"period",.22},{"offset",0},{"skew",.5}});
    add("transform","简单变换","塑形","绕锚点旋转、缩放与平移。位移为图幅比例。",{"value","mask"},
        {{"centerX",.5},{"centerZ",.5},{"direction",0},{"translateX",.1},{"translateZ",0},{"zoomX",1},{"zoomZ",1},{"boundary",0}},
        {{"boundary",boundary}});
    add("switch","多路选择","合成","按权重依次选择 A、B、C、D。接两到四路数据，羽化控制交界。",{"a","b","c","d","t"},
        {{"feather",.14},{"t",.5},{"rgb",0}});
    add("aspect","坡向","选区","按法线方位角与仰角筛选坡面，0° 朝正 X，90° 朝正 Z。",{"value"},
        {{"direction",35},{"elevation",40},{"tolerance",45},{"feather",.25}});
    add("curvature","曲率","选区","中灰为平地，暗部为凹谷，亮部为凸脊。",{"value"},{{"radius",6},{"strength",8}});
    add("roughness","粗糙度","选区","分析邻域高差。起伏越大，选区越亮。",{"value"},{{"radius",6},{"strength",4}});
    add("worldheight","世界高度","选区","把黑白高度映射到方块高度后选择，可切换为相对海面。",{"value"},
        {{"min",0},{"max",48},{"feather",4},{"relative",1}});
    add("strata","地层","侵蚀","按倾斜岩层与硬度差调整地形，或输出地层权重。",{"value","guide","mask"},
        {{"period",.08},{"direction",20},{"tilt",.14},{"warp",.08},{"strength",.025},{"field",0}},
        {{"field",QJsonArray{"地层高度","硬岩权重"}}});
    add("snow_world_v1","积雪与滑移 · 世界尺度","侵蚀",
        "按资产格距模拟。供给控制降雪，范围限制搬运，蒙版控制最终混合。雪厚只接雪厚输出。",
        {"value","supply","domain","sun","mask"},
        {{"lineY",48},{"transition",8},{"fallDepth",1},{"angleLimit",35},{"adhesion",.25},{"travel",4},
         {"windDirection",0},{"drift",0},{"thaw",0},{"sunMelt",0},{"fullCover",.5}});
    auto snow=catalog.last().toObject();
    snow["outputs"]=QJsonArray{"value","depth","cover"};
    snow["outputTypes"]=QJsonArray{"height","blocks","weight"};
    catalog.replace(catalog.size()-1,snow);
    add("output_snow_depth","雪厚输出","输出","保存雪厚，单位为格，供地表和散布读取。",{"value"},{});
    add("output_snow_cover","积雪覆盖输出","输出","保存 0–1 的积雪覆盖率。",{"value"},{});
    add("snowpack","积雪与滑移","侵蚀","按雪线、坡度与风向重新分配积雪。",{"value","mask"},
        {{"snowLine",.56},{"thickness",.06},{"direction",30},{"drift",.6},{"talus",.02},{"iterations",3},{"field",0}},
        {{"field",QJsonArray{"积雪后高度","积雪厚度"}}});
    add("coast","海岸侵蚀","侵蚀","沿岸距离模式按迎浪面塑形。高程带模式按水位上下的相对高差塑形，填平水下洼地。",{"value","distance","hardness","mask"},
        {{"seaOffset",0},{"width",.09},{"direction",45},{"strength",.6},{"depositRate",.5}});
    auto coast=catalog.last().toObject();
    coast["outputs"]=QJsonArray{"value","water","beach","waterDepth"};
    coast["outputTypes"]=QJsonArray{"height","weight","weight","scalar"};
    coast["outputLabels"]=QJsonArray{"海岸高度","水域","海滩","相对水深"};
    catalog.replace(catalog.size()-1,coast);
    add("drainage","排水重构","侵蚀","填洼并按溢流顺序疏通平坦地。保留区可作为内流汇点。",{"value","preserve"},
        {{"field",0}},{{"field",QJsonArray{"排水地形","洼地深度","溢出口","分水岭编号"}}});
    add("waterways","创建水系","侵蚀","按汇水面积提取河网。阈值以图幅面积比例计。可输出水系蒙版、流向和冲淤等字段。",
        {"value","rain","preserve","hardness","sources"},{{"area",.006},{"cut",.04},{"field",0},{"radius",12}},
        {{"field",QJsonArray{"河网蒙版","下切地形","汇水量","流向","流速","水深","水位","岸距","湿度","冲刷","沉积","湖盆"}}});
    add("moisture","湿度","选区","按汇水、坡度与距水距离估算湿度。可另接水域蒙版。",{"value","rain","water"},
        {{"area",.006},{"radius",24},{"wetModel",0},{"metersPerBlock",0},{"moisture",.22},{"convergence",0}},
        {{"wetModel",QJsonArray{"河岸与汇水","地形材质湿度","坡面汇水（域内）"}}});
    auto wet=catalog.last().toObject();
    wet["labels"]=QJsonObject{{"metersPerBlock","每格米数（0 自动）"},{"wetModel","湿度模型"},{"moisture","湿润度"},{"convergence","汇流集中度"}};
    catalog.replace(catalog.size()-1,wet);
}

bool validateParams(const QString &type,QJsonObject &p,QString &error) {
    auto reject=[&](QString why){error=why;return false;};
    auto numeric=[](QJsonValue v){return v.isDouble() && std::isfinite(v.toDouble()) && std::abs(v.toDouble())<=1e7;};
    auto range=[&](const char *key,double lo,double hi,bool integer=false) {
        if(!p.contains(key))return true;
        const auto value=p.value(key);
        return numeric(value) && value.toDouble()>=lo && value.toDouble()<=hi &&
               (!integer || value.toDouble()==value.toInt());
    };
    if(type=="perlin")for(const auto key:{"anchorX","anchorZ"}) {
        if(!p.contains(key))continue;
        const auto value=p.take(key);
        if(!value.isDouble() || !std::isfinite(value.toDouble()) || std::abs(value.toDouble())>30000000)
            return reject("柏林噪波锚点须在正负 30000000 格以内");
    }
    if(type=="perlin" && (!range("noiseStyle",0,10,true) || !range("firstStyle",0,11,true) || !range("firstStyleCount",1,10,true) ||
       !range("firstAmplitude",0,4) || !range("steepness",0,1) || !range("elevation",0,1) ||
       !range("detailPower",0,1) || !range("detailGain",0,1) || !range("detailOffset",0,1) ||
       !range("leadIn",0,10,true)))return reject("柏林噪波的风格、首层或细节参数超出范围");
    if(type=="perlin" && p.contains("octaveBands")) {
        const auto value=p.take("octaveBands");
        if(!value.isArray() || value.toArray().size()>16)return reject("分层风格最多支持 16 层");
        for(auto item:value.toArray()) {
            const auto band=item.toArray();
            if(band.size()!=2 || band[0].toInt(-1)<0 || band[0].toInt()>10 ||
               !numeric(band[1]) || band[1].toDouble()<0 || band[1].toDouble()>4)
                return reject("分层风格或振幅无效");
        }
    }
    if(type=="morph" && !range("morphKernel",0,3,true))return reject("扩缩轮廓无效");
    if(type=="strata" && (!range("uplift",0,1,true) || !range("field",0,2,true)))
        return reject("地层塑形方式或输出无效");
    if(type=="coast" && (!range("shoreMode",0,1,true) || !range("shoreHeight",.001,4096) ||
                         !range("fillRadius",0,4096) || !range("field",0,3,true)))
        return reject("海岸高程带或填洼半径无效");
    if(type=="terrace" && (!range("profile",0,1,true) || !range("lacunarity",1,4)))
        return reject("阶地剖面或频率倍率无效");
    if(type=="erode" && (!range("alluvial",0,2,true) || !range("featureScale",0,4096) || !range("soilScour",-1,1) ||
       !range("maskStrength",0,16) || !range("field",0,7,true)))return reject("侵蚀尺度、冲刷或蒙版参数超出范围");
    if(type=="weather" && (!range("massBalance",-1,1) || !range("talusScour",0,256) ||
       !range("talusSize",0,256) || !range("applyDisplacement",0,1,true) ||
       !range("iterations",0,64,true) || !range("field",0,3,true)))return reject("热力风化参数超出范围");
    if(type=="output_named_mask" && !validMaskName(p.take("maskName").toString()))
        return reject("蒙版名称须为 1 至 32 个可见字符，不能含首尾空格或路径分隔符");
    if(type=="layers" && (!range("method",0,7,true) || !range("strength",0,1)))
        return reject("图层混合模式或不透明度无效");
    if(type=="palette" && (p.contains("stops") || p.value("colors").toInt()==4)) {
        const auto stops=p.take("stops").toArray();
        if(stops.size()<2 || stops.size()>16)return reject("自定义色带需要 2 至 16 个色点");
        double last=-1;
        for(const auto &point:stops) {
            const auto pair=point.toArray();
            if(pair.size()!=2 || !numeric(pair[0]) || pair[0].toDouble()<0 || pair[0].toDouble()>1 ||
               pair[0].toDouble()<=last || pair[1].toInt(-1)<0 || pair[1].toInt()>0xffffff)
                return reject("色点应按位置递增，范围为 0 至 1，颜色须为 RGB 色值");
            last=pair[0].toDouble();
        }
    }
    if(type=="equalize" && (!range("equalizationMode",0,3,true) || !range("strength",0,1)))
        return reject("均衡模式或强度无效");
    if(type=="blur" && !range("blurMode",0,3,true))
        return reject("平滑模式无效");
    if((type=="moisture" || type=="quick_texture") && !range("metersPerBlock",0,100000))
        return reject("每格米数范围为 0 至 100000");
    if(type=="moisture" && (!range("wetModel",0,2,true)||
       (p.value("wetModel").toInt()>=1 && (!range("moisture",0,1)||!range("convergence",0,1)))))
        return reject("湿度模型、湿度或汇流集中度无效");
    if(type=="quick_texture" && (!range("stainStrength",0,1) || !range("detailRadius",0,4096) ||
       !range("reliefDetail",0,2) || !range("pigmentVariation",0,1) ||
       !range("moisture",0,1) || !range("slopeInfluence",0,1) ||
       !range("emphasis",0,1) || !range("talusMix",0,1) || !range("field",0,0,true)))
        return reject("起伏半径范围为 0 至 4096，起伏细节为 0 至 2，其余材质参数为 0 至 1");
    if(type=="snow_world_v1") {
        if(!range("removeDepth",0,64) || !range("softCover",0,1,true))return reject("移除雪厚或覆盖方式无效");
        if(!range("lineY",-4096,4096)||!range("transition",0,4096)||!range("fallDepth",0,32)||
           !range("angleLimit",0,89.9)||!range("adhesion",0,1)||!range("travel",0,256)||
           !range("drift",0,1)||!range("thaw",0,64)||!range("sunMelt",0,64)||!range("fullCover",.001,64))
            return reject("世界尺度积雪参数超出范围");
    }
    auto points=[&](QJsonArray a,int min,int max,bool sorted=false) {
        if(a.size()<min||a.size()>max) return false;
        double last=-1;
        for(auto v:a) {
            auto pair=v.toArray();
            if(pair.size()!=2)return false;
            for(auto x:pair) if(!numeric(x)||x.toDouble()<0||x.toDouble()>1)return false;
            if(sorted && pair[0].toDouble()<=last)return false;
            last=pair[0].toDouble();
        }
        return true;
    };
    if(p.contains("points") && !points(p.take("points").toArray(),2,type=="linear_gradient"?2:64,type=="point_curve"))
        return reject("控制点须在 0 至 1 之间，曲线横坐标须递增");
    if(type=="shapes" && p.contains("shapes")) {
        auto shapes=p.take("shapes").toArray();
        if(shapes.isEmpty()||shapes.size()>32)return reject("每个节点支持 1 至 32 个形状");
        int total=0;
        for(auto v:shapes) {
            auto s=v.toObject();
            auto pts=s.take("points").toArray();
            const int kind=s.value("kind").toInt(0);
            if(kind<0||kind>4||!points(pts,kind<2?3:2,kind<3?64:2)||(total+=pts.size())>256)
                return reject("形状不完整或控制点过多，每组最多 256 点");
            for(auto q:s)if(!numeric(q))return reject("形状参数无效");
        }
    }
    if(type=="image_input" && p.contains("bitmap")) {
        const auto id=p.take("bitmap").toString();
        if(!validBitmap(id))
            return reject("图像引用无效，请重新选择 PNG");
    }
    for(auto key:{"colorA","colorB","colorC"})if(p.contains(key)) {
        if(p.value(key).toInt(-1)<0 || p.value(key).toInt()>16777215)return reject("颜色值无效");
        p.remove(key);
    }
    for(auto q:p) if(!numeric(q)) return reject("地形参数超出范围");
    return true;
}
}
