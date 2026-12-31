#include "TerrainWater.h"
#include "Heightmap.h"
#include "TerrainOps.h"
#include "TerrainRelief.h"
#include "Snow.h"
#include "Drainage.h"
#include "TerrainColor.h"
#include <QColorSpace>
#include "TerrainGenerators.h"
#include "TerrainErosion.h"
#include "TerrainRivers.h"
#include "TerrainVectors.h"
#include "VectorBlocks.h"
#include "TerrainStudio.h"
#include "WorldCreation.h"
#include <QBuffer>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <list>
#include <mutex>
#include <QImage>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <QPointF>
#include <numeric>
#include "MemoryBudget.h"
#include <thread>

namespace wb {
namespace {
using Image = std::shared_ptr<const HeightmapData>;
using Field = std::vector<float>;
using terrain::bands;
const QStringList channelNames{"output_wetness","output_erosion","output_sediment","output_rockiness","output_riverbank","output_snow_depth","output_snow_cover",
    "output_grass_weight","output_scree_weight","output_rock_weight","output_wear_mask","output_deposit_mask","output_talus_mask","output_albedo"};
QJsonArray catalog() {
    QJsonArray result;
    const QJsonArray points{QJsonArray{.18,.05},QJsonArray{.65,.38},QJsonArray{.34,.68},QJsonArray{.7,.95}};
    auto add = [&](const char *type, const char *name, const char *category,
                   const char *description, QJsonArray inputs, QJsonObject parameters = {}) {
        result.append(QJsonObject{{"type",type},{"name",name},{"category",category},
            {"description",description},{"inputs",inputs},{"parameters",parameters}});
    };
    add("grayscale","原始灰度图","生成",
        "读取导入时的原始灰度。黑色为低地，白色为高地，可接塑形节点或直接输出。",
        {});
    add("ridge","山脊噪声","生成",
        "生成连续山脊。增大尺度可拉宽山体，增加噪声层数可补充细节。",
        {},{{"seed",42},{"scale",140},{"octaves",6},{"warp",32}});
    add("perlin","柏林噪波","生成",
        "用连续的方向梯度生成起伏。尺度越大，山丘越宽。层数增加会叠加细节，种子改变分布。",
        {},{{"seed",42},{"scale",112},{"octaves",4},{"warp",0},{"lacunarity",2.07},{"persistence",.51},{"amplitude",1},{"midpoint",.5}});
    add("fractal","分形噪声","生成",
        "叠加不同尺度的噪声，适合生成丘陵，也可接入位移的引导端口。",
        {},{{"seed",17},{"scale",90},{"octaves",5},{"warp",16}});
    add("constant","常量","生成",
        "整片输出相同的数值。可制作平台，或作为合成器的固定高度。",
        {},{{"value",1}});
    add("radial","圆形衰减","生成",
        "从圆心的白色渐变到边缘的黑色。可直接做山包，也可限定一座山的影响范围。",
        {},{{"radius",.46},{"centerX",.5},{"centerZ",.5}});
    add("spline","样条范围","生成",
        "沿控制点绘制白色带状范围。在节点预览中拖动路径，可用于限定河道或山脊。",
        {},{{"points",points},{"radius",.075},{"softness",.8}});
    add("terrace","阶地","塑形",
        "平顶阶地形成平台。单侧坡台保留缓坡与陡坎，柔和度 0.5 为原坡，频率倍率控制相邻两层的级数比。",
        {"value","mask"},{{"steps",9},{"softness",.25},{"plateau",0},{"stepHeight",0},{"variation",0},{"seed",42}});
    add("displace","位移扭曲","塑形",
        "按引导图的明暗沿指定方向扭曲输入。接入分形噪声可打破笔直边缘。",
        {"value","guide","dx","dz","angle","amount","mask"},{{"distance",32},{"direction",30},
            {"vectorMode",0},{"boundary",0},{"bipolar",1}});
    add("blur","平滑","塑形",
        "按选定距离单位平滑高程或蒙版，可选二维高斯、方向性和保边模式。",
        {"value","mask"},{{"radius",2},{"blurMode",0},{"direction",0},{"range",.05}});
    add("levels","高度映射","塑形",
        "把输入区间拉到目标高度，区间外截断。可抬高谷底，或把一片丘陵压成缓坡。",
        {"value"},{{"inMin",.15},{"inMax",.85},{"outMin",0},{"outMax",1}});
    add("curve","幂曲线","塑形",
        "按幂曲线重分配高度。指数大于 1 压低中间高度，小于 1 抬高。",
        {"value"},{{"exponent",2}});
    add("invert","反相","塑形",
        "将数值变为 1 减去原值。交换高低地，或反选蒙版。",
        {"value"});
    add("weather","热力风化","侵蚀",
        "把超过滑坡阈值的陡坡材料移到低处。降低阈值或增加迭代次数可软化山坡。",
        {"value","mask","hardness","deposit"},{{"iterations",6},{"talus",.012},{"strength",.55},{"depositRate",1}});
    add("erode","流水侵蚀","侵蚀",
        "沿低处汇集水流并冲刷坡面，形成沟槽。增加迭代次数会延长构建时间。",
        {"value","mask","rain","hardness","water"},{{"iterations",4},{"strength",.45},{"depositRate",.25},{"transport",1},{"field",0}});
    add("flow","汇流分析","选区",
        "沿八个方向寻找汇水路径。越亮代表上游来水越多，可用于湿度或河床蒙版。",
        {"value"},{{"strength",1}});
    add("altitude","高度选区","选区",
        "选择 0 到 1 之间的一段高度。可提取山顶或谷底，过渡宽度控制边缘。",
        {"value"},{{"min",.45},{"max",1.},{"feather",.08}});
    add("slope","坡度选区","选区",
        "按世界格距和垂直高度计算坡角，水平为 0，45° 为 0.5，垂直为 1。",
        {"value"},{{"min",.32},{"max",1.},{"feather",.1},{"amplitude",1}});
    add("isolate","局部保留","选区",
        "只让椭圆内的地形影响场景。拖动预览定位中心，调节半径和羽化。可叠加已有蒙版，接到实例蒙版输出。",
        {"value"},{{"centerX",.5},{"centerZ",.5},{"radiusX",.34},{"radiusZ",.34},{"feather",.2}});
    add("footprint","边缘过渡","选区",
        "生成边缘黑、中心白的矩形蒙版。接到实例蒙版输出，让相邻地形平滑衔接。",
        {},{{"inset",.03},{"feather",.18}});
    add("divide","区域分界","选区",
        "沿 X 方向划分两侧区域。调整中心、过渡宽度和扰动，可做不规则分界。",
        {},{{"centerX",.5},{"feather",.25},{"warp",24},{"seed",42}});
    add("combine","合成器","合成",
        "以 A 为底，将 B 混入。可选平滑取高、平滑取低、叠加等方式。蒙版越白，B 的影响越大。",
        {"a","b","mask"},{{"mode",0},{"strength",1},{"softness",.08},{"rgb",0},{"invertA",0},{"invertB",0}});
    add("mix","混合","合成",
        "按权重在 A 和 B 之间过渡。权重为 0 使用 A，为 1 使用 B。",
        {"a","b","t"},{{"a",0},{"b",1},{"t",.5},{"bias",.5},{"rgb",0}});
    add("multiply","相乘","合成",
        "将 A 与 B 逐点相乘。两张蒙版相乘只保留它们重叠的区域。",
        {"a","b"},{{"a",1},{"b",1},{"rgb",0}});
    add("subtract","相减","合成",
        "从 A 扣除 B。可挖低地形，或从已有选区中排除一块区域。",
        {"a","b"},{{"a",1},{"b",0},{"absolute",0},{"rgb",0}});
    add("output_height","高度输出","输出",
        "每张图保留一个高度输出。构建后按左侧黑白映射高度放入场景。",
        {"value"});
    add("output_coverage","实例蒙版输出","输出",
        "控制整个实例如何覆盖下层地形。黑色保留下层，白色完全应用本层，灰色平滑衔接。",
        {"value"});
    add("output_region","区域权重输出","输出",
        "把区域权重交给材质和散点图，控制群落分界。地形拼接请使用实例蒙版输出。",
        {"value"});
    add("output_wetness","湿度输出","输出",
        "保存湿度权重，供材质和散点图读取。可接汇流分析，让湿地沿沟谷分布。",
        {"value"});
    add("output_erosion","侵蚀量输出","输出",
        "把输入保存为侵蚀量。可用侵蚀前的高度减去侵蚀后的高度，选出冲刷区。",
        {"value"});
    add("output_sediment","沉积量输出","输出",
        "把输入保存为沉积量。可用侵蚀后的高度减去侵蚀前的高度，选出堆积区。",
        {"value"});
    add("output_rockiness","裸岩输出","输出",
        "保存裸岩权重，供地表着色或植被排除使用。可接坡度选区。",
        {"value"});
    add("output_water_depth","河流水深输出","输出",
        "将河流或创建水系的水深保存为 RiverDepth 蒙版。需要水面时，请使用水体工具绘制河道或湖泊。",
        {"value"});
    add("output_riverbank","河岸权重输出","输出",
        "保存河岸权重，供材质和散点图沿河岸铺设泥沙或植被。",
        {"value"});
    add("quick_texture","快速地表材质","合成","湿度和坡度决定色带位置。冲刷与碎石均衡后叠色，局部凸度增强细节。可直接连接自定义色带和湿度。",
        {"value","wear","talus","grassColor","screeColor","rockColor","wetness","rain","gradientColor","erosionColor","mask"},
        {{"colorA",0x626d43},{"colorB",0xc4ae6c},{"colorC",0xb3c0b8},{"stainStrength",.68},{"metersPerBlock",0},{"detailRadius",0},
        {"moisture",.22},{"slopeInfluence",.38},{"emphasis",.24},{"talusMix",.4},{"reliefDetail",1},{"pigmentVariation",1}});
    auto texture=result.last().toObject();
    texture["labels"]=QJsonObject{{"wetness","湿度覆盖"},{"rain","降水"},{"gradientColor","色带颜色"},{"erosionColor","侵蚀颜色"},
        {"mask","合成蒙版覆盖"},{"stainStrength","冲刷叠色强度"},{"metersPerBlock","每格米数（0 自动）"},{"detailRadius","起伏半径（格，0 自动）"}};
    texture["outputs"]=QJsonArray{"value","field1","field2","field3","field4","field5","field6","field7","field8"};
    texture["outputTypes"]=QJsonArray{"color","weight","weight","weight","weight","weight","weight","weight","weight"};
    texture["outputLabels"]=QJsonArray{"地表底色","草地权重","碎石权重","岩石权重","合成蒙版","湿度","均衡蒙版","色带坐标","局部凸度"};
    result.replace(result.size()-1,texture);
    add("output_named_mask","命名蒙版输出","输出","保存自定义蒙版。在材质或散布图中用同名的命名蒙版读取。",{"value"},{{"maskName","Mask 1"}});
    add("output_albedo","地表底色输出","输出","保存连续 RGB 底色并在地形编辑器预览。场景与导出使用实际方块。",{"value"});
    add("output_grass_weight","草地权重输出","输出","保存草地权重，供地表和散布读取。",{"value"});
    add("output_scree_weight","碎石权重输出","输出","保存碎石权重，供地表和散布读取。",{"value"});
    add("output_rock_weight","岩石权重输出","输出","保存岩石权重，供地表和散布读取。",{"value"});
    add("output_wear_mask","冲刷蒙版输出","输出","保存冲刷蒙版，供地表和散布读取。",{"value"});
    add("output_deposit_mask","沉积蒙版输出","输出","保存沉积蒙版，供地表和散布读取。",{"value"});
    add("output_talus_mask","碎石覆盖输出","输出","保存碎石覆盖，供地表和散布读取。",{"value"});
    terrain::addTerrainOps(result);
    // All entry points receive the same defaults, input sockets and choices.
    auto extend=[&](QStringList ids,QJsonObject defaults,QJsonArray sockets={},QJsonObject options={}) {
        for(int index=0;index<result.size();++index) {
            auto spec=result.at(index).toObject();
            if(!ids.contains(spec["type"].toString()))continue;
            auto params=spec["parameters"].toObject();
            auto inputs=spec["inputs"].toArray();
            auto choices=spec["choices"].toObject();
            for(auto i=defaults.begin();i!=defaults.end();++i)if(!params.contains(i.key()))params[i.key()]=i.value();
            for(auto i=options.begin();i!=options.end();++i)choices[i.key()]=i.value();
            for(auto port:sockets)if(!inputs.contains(port))inputs.append(port);
            spec["parameters"]=params;spec["inputs"]=inputs;spec["choices"]=choices;
            result.replace(index,spec);
        }
    };
    extend({"ridge","perlin","fractal"},{{"lacunarity",2.07},{"persistence",.51},{"amplitude",1},{"midpoint",.5}},{"roughness","guide"});
    QJsonArray styles{"基础","山脊","云团","柔和山脊","柔和云团","锐利山脊","中段平缓","阶梯","窄峰","圆顶山脊","圆顶云团"};
    auto firstStyles=styles;
    firstStyles.prepend("跟随全局");
    extend({"perlin"},{{"anchorX",0},{"anchorZ",0},{"noiseStyle",0},{"firstStyle",0},{"firstStyleCount",1},{"firstAmplitude",1},{"steepness",.5},{"elevation",.5},
                       {"octaveBands",QJsonArray{}},{"direction",0},{"detailPower",0},{"detailGain",.5},{"detailOffset",.5},{"leadIn",0}},{},
                      {{"noiseStyle",styles},{"firstStyle",firstStyles}});
    extend({"ridge"},{{"sharpness",2},{"continuity",.75}});
    extend({"radial"},{{"profile",0}},{},{{"profile",QJsonArray{"平滑","球面","高斯","圆锥","菱形","方形"}}});
    extend({"spline"},{{"closed",0},{"endWidth",1},{"endHeight",1}});
    extend({"voronoi"},{},{},{{"field",QJsonArray{"最近距离 F1","次近距离 F2","边界 F2 − F1","单元编号","F3","F4","F1 / F2"}}});
    extend({"crystallize"},{{"statistic",1},{"percentile",.9},{"showOffsets",0}},{"dx","dz"},
           {{"statistic",QJsonArray{"中心","平均","最小","最大","中位数","分位数"}}});
    extend({"shapes"},{{"background",0},{"invert",0},{"softClip",0},{"profile",0}},{"value"},
           {{"profile",QJsonArray{"平滑","线性","加速","减速","球面"}}});
    extend({"linear_gradient"},{},{"width","guide"});
    extend({"ring"},{{"repeat",1},{"innerPower",1}});
    extend({"flow"},{{"convergence",1.5},{"rawArea",0}},{"rain"});
    // The two moisture models use different concentration scales. Keep their defaults in the operator catalog.
    extend({"weather"},{{"debris",0},{"production",1},{"field",0}},{},{{"field",QJsonArray{"地形","碎石厚度","露岩","碎石覆盖"}}});
    extend({"drainage"},{{"breach",0}});
    extend({"curvature"},{{"field",0}},{},{{"field",QJsonArray{"平均","顺坡","等高线","高斯"}}});
    extend({"roughness"},{{"field",0}},{},{{"field",QJsonArray{"去坡残差","法线离散"}}});
    extend({"aspect"},{{"field",0}},{},{{"field",QJsonArray{"坡向匹配","有效坡面","下坡 X","下坡 Z"}}});
    extend({"morph"},{{"morphKernel",0}},{},{{"morphKernel",QJsonArray{"方形","线性衰减","高斯衰减","方形（整格）"}}});
    extend({"morph"},{{"operation",0},{"units",0}},{},{{"operation",QJsonArray{"按符号","开运算","闭运算"}},
           {"units",QJsonArray{"标准图幅","世界格","像素"}}});
    extend({"blur"},{{"units",1}},{},{{"blurMode",QJsonArray{"二维高斯","方向性","保边","多尺度"}},
           {"units",QJsonArray{"标准图幅","世界格","像素"}}});
    extend({"terrace"},{{"layers",1},{"profile",0},{"lacunarity",2}},{"density"},
           {{"profile",QJsonArray{"平顶阶地","单侧坡台"}}});
    extend({"strata"},{{"layers",3},{"uplift",0}},{},{{"uplift",QJsonArray{"起伏条纹","沿坡上挤"}},
        {"field",QJsonArray{"地层高度","硬岩权重","坡面露出"}}});
    extend({"coast"},{{"beachWidth",.05},{"landWidth",.09},{"shoreMode",0},{"shoreHeight",1},{"fillRadius",2}},
           {},{{"shoreMode",QJsonArray{"沿岸距离","高程带"}}});
    extend({"erode"},{{"alluvial",0}},{},{{"alluvial",QJsonArray{"常规","多尺度冲积","多尺度冲积（保护边界）"}}});
    extend({"addnoise"},{{"noiseMode",0},{"positive",0}},{},{{"noiseMode",QJsonArray{"柏林","白噪声"}}});
    extend({"slope","altitude","worldheight"},{{"invert",0},{"fadeDirection",.5}});
    extend({"limit_height"},{{"softClip",0},{"stretch",0}});
    extend({"levels"},{{"midpoint",.5},{"softClip",0}});
    extend({"curve"},{{"inverse",0}});
    extend({"biasgain"},{{"order",0}},{"bias","gain"});
    extend({"ramp"},{{"repeat",1}},{"offset","period"});
    extend({"switch"},{{"cycle",0}});
    extend({"image_input"},{{"nearest",0}},{},{{"nearest",QJsonArray{"双线性","最近邻"}}});
    extend({"palette"},{{"contrast",0},{"linearLight",0},{"alphaA",1},{"alphaB",1}});
    extend({"select_color"},{{"space",0}},{},{{"space",QJsonArray{"RGB","色相","饱和度","明度"}}});
    extend({"mix"},{{"method",0},{"reverse",0}},{},{{"method",QJsonArray{"线性","高度匹配","预乘"}}});
    extend({"erode"},{},{},{{"field",QJsonArray{"冲刷后高度","流量","侵蚀量","沉积量"}}});
    extend({"perlin","fractal","ridge","radial","shapes"},{},{"u","v"});
    extend({"erode"},{{"featureScale",24},{"soilScour",.75},{"maskStrength",1}});
    extend({"weather"},{{"massBalance",0},{"talusScour",0},{"talusSize",0},{"applyDisplacement",1}},{},
                       {{"applyDisplacement",QJsonArray{"关闭","开启"}}});
    extend({"snow_world_v1"},{{"removeDepth",0},{"softCover",0}},{},{{"softCover",QJsonArray{"线性","平滑"}}});
    terrain::addRiverOps(result);
    terrain::addVectorOps(result);
    terrain::addStudioOps(result);
    for(int i=0;i<result.size();++i) {
        auto spec=result.at(i).toObject();
        auto names=spec["choices"].toObject()["field"].toArray();
        auto ports=spec["outputs"].toArray();
        if(names.size()<2 && ports.size()<2)continue;
        if(ports.isEmpty()) {
            ports.append("value");
            for(int j=1;j<names.size();++j)ports.append(QString("field%1").arg(j));
        }
        if(spec["type"]=="snow_world_v1")names={"雪面高度","雪厚（格）","覆盖率"};
        spec["outputs"]=ports;
        if(!spec.contains("outputLabels"))spec["outputLabels"]=names;
        result.replace(i,spec);
    }
    return result;
}
// A graph may be evaluated concurrently at several preview resolutions.
// Published fields are immutable. No cache entry keeps an imported image alive.
using ReadyField = std::shared_ptr<const Field>;
struct FieldCache {
    struct Entry {
        QByteArray key;
        std::weak_ptr<const HeightmapData> source;
        bool usesSource;
        ReadyField field;
    };
    std::mutex mutex;
    std::list<Entry> entries;
    std::atomic_uint64_t epoch = 0;
    size_t size = 0;
    const size_t limit = size_t(std::min<uint64_t>(256ull<<20,terrainMemoryBudget(physicalMemoryBytes(),5)/4));
    ReadyField find(const QByteArray &key, const Image &source) {
        std::lock_guard lock(mutex);
        for (auto it=entries.begin(); it!=entries.end(); ++it) {
            if (it->key!=key || (it->usesSource && (!source || it->source.lock()!=source))) continue;
            entries.splice(entries.begin(),entries,it);
            return entries.front().field;
        }
        return {};
    }
    void save(const QByteArray &key, const Image &source, const ReadyField &field, uint64_t expectedEpoch) {
        const size_t bytes=field->capacity()*sizeof(float);
        if (bytes>limit/2 || key.isEmpty()) return;
        std::lock_guard lock(mutex);
        if (epoch.load(std::memory_order_relaxed)!=expectedEpoch) return;
        for (auto it=entries.begin();it!=entries.end();) {
            if (it->key==key || (it->usesSource && it->source.expired())) {
                size-=it->field->capacity()*sizeof(float);
                it=entries.erase(it);
            } else ++it;
        }
        while (!entries.empty() && (entries.size()>=128 || size+bytes>limit)) {
            size-=entries.back().field->capacity()*sizeof(float);
            entries.pop_back();
        }
        entries.push_front({key,source,bool(source),field});
        size+=bytes;
    }
};
FieldCache &fieldCache() {
    static FieldCache cache;
    return cache;
}
bool validImage(const Image &image) {
    return !image || (image->width>0 && image->width<=MaxHeightmapEdge &&
           image->depth>0 && image->depth<=MaxHeightmapEdge &&
           image->values.size()==size_t(image->width)*image->depth);
}
// Evaluate one raster at a time, discarding intermediate fields after their last consumer.
struct Raster {
    Image source;
    int w,h;
    const std::atomic_bool &stop;
    int low=0,high=128,sea=12;
    QString error;
    QHash<QString,QJsonObject> specs, nodes;
    QHash<QString,QHash<QString,QString>> inputs;
    QHash<QString,int> uses, marks;
    QHash<QString,ReadyField> fields;
    QString height, region, coverage;
    QStringList order;
    std::array<QString,14> channels{};
    QMap<QString,QString> namedMasks;
    // Lower secondary ports into graph-local, collision-free identities so
    // dependency counts, preview targets and cache signatures stay per port.
    QHash<QString,QHash<QString,QString>> projections;
    QHash<QString,QHash<QString,QString>> selections;
    QString outlet(const QString &id,const QString &port) {
        if(port=="value")return id;
        const auto node=nodes.value(id);
        const auto type=node["type"].toString();
        bool snow=type=="snow_world_v1";
        auto &key=(snow?projections:selections)[id][port];
        if(!key.isEmpty())return key;
        key=QString("$%1").arg(nodes.size());
        while(nodes.contains(key))key+="_";
        if(snow) {
            nodes[key]=QJsonObject{{"type","$"+port}};
            inputs[key]["value"]=id;
        } else {
            auto params=node["parameters"].toObject();
            const auto ports=specs.value(type)["outputs"].toArray();
            int field=0;
            while(field<ports.size() && ports.at(field)!=port)++field;
            params["field"]=field;
            nodes[key]=QJsonObject{{"type",type},{"parameters",params}};
        }
        return key;
    }
    terrain::SnowScale scale{1,1,128,0};
    QJsonObject geometry;
    void setScale(const TerrainInstance &i) {
        geometry=i.sampling(sea);
        geometry["nx"]=w;
        geometry["nz"]=h;
        scale={std::max(1,i.domainWidth()-1)*i.scaleX/(100.*std::max(1,w-1)),
               std::max(1,i.domainDepth()-1)*i.scaleZ/(100.*std::max(1,h-1)),
               (i.high-i.low)*i.scaleY/100.,double(i.rotationY)};
    }
    TerrainProgress progress;
    TerrainAudit audit;
    uint64_t budget=std::min<uint64_t>(12ull<<30,terrainMemoryBudget(physicalMemoryBytes(),45));
    // Capture both before the first progress callback. A project switch can
    // retire this evaluation before it has even reached an image input.
    const uint64_t bitmapGeneration=terrain::bitmapCacheGeneration();
    const uint64_t fieldGeneration=fieldCache().epoch.load(std::memory_order_relaxed);
    bool fail(QString reason) { error=reason; return false; }
    bool visit(const QString &id) {
        if (marks.value(id)==2) return true;
        if (marks.value(id)==1) return fail("地形图存在循环");
        marks[id]=1;
        for (const auto &key:inputs.value(id)) if (!visit(key)) return false;
        marks[id]=2;
        order.append(id);
        return true;
    }
    bool prepare(QJsonObject g) {
        if(stop.load())return false;
        if(!validImage(source)||w<1||h<1||w>MaxHeightmapEdge||h>MaxHeightmapEdge)
            return fail("高度图尺寸或数据无效");
        if(!expandMacros(g,true,error))return false;
        if(g.contains("terrainAlgorithm") && g["terrainAlgorithm"]!=1)
            return fail("未知的地形算法版本");
        auto ns=g["nodes"].toArray(), cs=g["connections"].toArray();
        // expandMacros validates the node and connection budgets, including plain graphs.
        if (ns.isEmpty()) return fail("地形图至少需要一个节点");
        for (auto v:terrainCatalog()) specs.insert(v.toObject()["type"].toString(),v.toObject());
        for (auto v:ns) {
            auto n=v.toObject();
            auto id=n["id"].toString(), t=n["type"].toString();
            if (id.isEmpty() || nodes.contains(id) || !specs.contains(t)) return fail("地形节点无效");
            if(n.contains("parameters")&&!n["parameters"].isObject())return fail("地形节点参数必须为对象");
            auto params=n["parameters"].toObject();
            if(!terrain::validateParams(t,params,error))return false;
            if(t=="output_named_mask" || t=="output_water_depth") {
                const auto name=t=="output_water_depth" ? riverDepthName : n["parameters"].toObject().value("maskName").toString();
                if(namedMasks.contains(name))return fail("同一张地形图的蒙版名称不能重复");
                if(namedMasks.size()>=MaxNamedMasks)return fail("每张地形图最多支持 16 个命名蒙版");
                namedMasks.insert(name,id);
            }
            if(auto k=channelNames.indexOf(t);k>=0) {
                if(!channels[k].isEmpty())return fail("同一地形通道只能有一个输出");
                channels[k]=id;
            }
            nodes[id]=n;
            if (t=="output_height" || t=="output_region" || t=="output_coverage") {
                auto &slot=t=="output_height"?height:(t=="output_region"?region:coverage);
                if (!slot.isEmpty()) return fail("每种输出只能保留一个");
                slot=id;
            }
        }
        const auto original=nodes.keys();
        for (auto v:cs) {
            auto c=v.toObject();
            auto a=c["fromNode"].toString(), b=c["toNode"].toString(), p=c["toPort"].toString();
            const auto port=c["fromPort"].toString();
            const auto src=nodes.value(a)["type"].toString(), dst=nodes.value(b)["type"].toString();
            const auto ports=specs.value(src)["outputs"].toArray();
            if(!original.contains(a)||!original.contains(b))return fail("地形节点不存在");
            auto params=nodes.value(a)["parameters"].toObject();
            if(port!="value") {
                int field=0;
                while(field<ports.size() && ports.at(field)!=port)++field;
                params["field"]=field;
            }
            const bool rgb=terrain::isRgb(src,params);
            if(dst=="output_water_depth" && !((src=="river" && params["field"].toInt()==3) ||
                                             (src=="waterways" && params["field"].toInt()==5)))
                return fail("河流水深输出需要连接河流或创建水系的水深端口");
            const bool paint=p=="grassColor" || p=="screeColor" || p=="rockColor" || p=="gradientColor" || p=="erosionColor";
            if((dst=="output_albedo" && !rgb) ||
               (dst=="quick_texture" && rgb!=paint) ||
               (rgb && (dst=="output_named_mask" || (channelNames.indexOf(dst)>=7 && dst!="output_albedo"))) ||
               (src=="quick_texture" && rgb && dst.startsWith("output_") && dst!="output_albedo"))
                return fail("地表底色需要 RGB 颜色，权重和过程蒙版需要数值");
            if(!specs.contains(src) || !specs.contains(dst) ||
               (port=="cover" && dst=="snow_world_v1" && p=="value") ||
               (port!="value" && !ports.contains(port)) ||
               ((port=="depth")!=(dst=="output_snow_depth")) ||
               (dst=="output_snow_cover" && port!="cover") ||
               (port=="cover" && dst=="output_height") ||
               (dst=="snow_world_v1" && terrain::isRgb(src,params)))
                return fail("地形端口类型不匹配，请检查雪厚、覆盖率和高度");
            if (!nodes.contains(a) || !nodes.contains(b) ||
                nodes.value(a)["type"].toString().startsWith("output_") || inputs[b].contains(p) ||
                !specs.value(nodes.value(b)["type"].toString())["inputs"].toArray().contains(p))
                return fail("地形连线无效");
            inputs[b][p]=outlet(a,port);
        }
        // A primary vector connection carries all three components. A user
        // may replace either axis explicitly, independent of wire order.
        for(const auto &id:original) {
            auto type=nodes.value(id)["type"].toString();
            if(!type.startsWith("vdm_"))continue;
            const auto sockets=specs.value(type)["inputs"].toArray();
            auto attach=[&](QString main,QString x,QString z) {
                const auto src=inputs.value(id).value(main);
                if(!original.contains(src)||!sockets.contains(x)||!sockets.contains(z))return;
                const auto op=nodes.value(src)["type"].toString();
                const auto ports=specs.value(op)["outputs"].toArray();
                if(!ports.contains("dx")||!ports.contains("dz"))return;
                if(!inputs.value(id).contains(x))inputs[id][x]=outlet(src,"dx");
                if(!inputs.value(id).contains(z))inputs[id][z]=outlet(src,"dz");
            };
            attach("value","dx","dz");
            attach("b","bx","bz");
        }
        // Resolve outlets after collecting incoming edges. Wetness, rank
        // and relief do not need a colour ramp. Cache their scalar fields
        // independently and reuse the same analysis across weight outputs.
        for(auto it=selections.cbegin();it!=selections.cend();++it)
            for(const auto &id:it.value()) inputs[id]=inputs.value(it.key());
        // Check cycles on the complete user graph before pruning fields.
        for(const auto &id:nodes.keys()) if(!visit(id))return false;
        order.clear();
        marks.clear();
        for(const auto &id:original) {
            if(nodes.value(id)["type"]!="quick_texture")continue;
            const auto ports=selections.value(id);
            const auto links=inputs.value(id);
            auto reduction=[&](const QString &port,QStringList sources,QStringList controls) {
                QString key=ports.value(port);
                if(key.isEmpty()) {
                    key=outlet(id,port);
                    inputs[key]=links;
                }
                auto &in=inputs[key];
                for(const auto &name:in.keys())if(!sources.contains(name))in.remove(name);
                auto params=nodes[key]["parameters"].toObject();
                for(const auto &name:params.keys())
                    if(name!="field" && !controls.contains(name))params.remove(name);
                nodes[key]["parameters"]=params;
                return key;
            };
            const auto damp=reduction("field5",{"value","rain","wetness"},{"moisture","convergence","metersPerBlock"});
            const auto rank=reduction("field6",{"value","wear","talus","mask"},{"talusMix"});
            const auto relief=reduction("field8",{"value"},{"detailRadius","metersPerBlock"});
            if(ports.contains("field4"))reduction("field4",{"value","wear","talus","mask"},{"talusMix"});
            auto apply=[&](const QString &key,int plane) {
                auto &in=inputs[key];
                in["wetness"]=damp;
                if(plane!=7)in["$rank"]=rank;
                const auto values=nodes[key]["parameters"].toObject();
                if(!plane && values.value("emphasis").toDouble(.24)>0 && values.value("reliefDetail").toDouble(1)>0)
                    in["$relief"]=relief;
                for(auto s:{"wear","talus","mask"})in.remove(s);
            };
            apply(id,0);
            for(int i:{1,2,3,7}) {
                const QString port=QString("field%1").arg(i);
                if(!ports.contains(port))continue;
                apply(reduction(port,{"value","rain","wetness"},{"slopeInfluence"}),i);
            }
        }
        for (const auto &id:nodes.keys()) if (!visit(id)) return false;
        if (height.isEmpty()) return fail("请保留一个高度输出");
        return true;
    }
    bool run(const QString &target, const QString &second={},bool build=false,const QString &third={}) {
        if(!nodes.contains(target)||(!second.isEmpty()&&!nodes.contains(second)))
            return fail("所选地形节点不存在");
        QSet<QString> needed{target};
        if(!second.isEmpty())needed.insert(second);
        if(!third.isEmpty())needed.insert(third);
        if(build && !coverage.isEmpty()) needed.insert(coverage);
        if(build) {
            for(const auto &c:channels)if(!c.isEmpty())needed.insert(c);
            for(const auto &c:std::as_const(namedMasks))needed.insert(c);
        }
        QHash<QString,QByteArray> keys;
        QSet<QString> usesSource;
        const auto bytes=uint64_t(w)*h*sizeof(float);
        auto &cache=fieldCache();
        if (!audit && bytes<=cache.limit/2 && w*h>=4096) {
            // Only reachable nodes need signatures. In particular, a preview
            // must not stat PNGs on idle branches (possibly network drives).
            auto reachable=needed;
            for (auto it=order.crbegin();it!=order.crend();++it)
                if (reachable.contains(*it))
                    for (const auto &dep:inputs.value(*it)) reachable.insert(dep);
            // Hash by operation and upstream content, never by graph/node ID or
            // layout. Moving a card, adding an idle branch or editing a different
            // instance leaves all unaffected computations reusable.
            for (const auto &id:order) {
                if (stop.load(std::memory_order_relaxed)) return false;
                if (!reachable.contains(id)) continue;
                const auto n=nodes.value(id);
                const auto op=n["type"].toString();
                auto params=n["parameters"].toObject();
                params.remove("uiX"); params.remove("uiY");
                // A locally bound PNG can be replaced or removed without an
                // edit to the graph. Its consumers inherit this revision key.
                if (op=="image_input")
                    params["bitmapRevision"]=terrain::bitmapRevision(params.value("bitmap").toString());
                QJsonObject parents;
                const auto links=inputs.value(id);
                bool depends=op=="grayscale" && bool(source);
                for(auto it=links.begin();it!=links.end();++it) {
                    parents.insert(it.key(),QString::fromLatin1(keys.value(it.value()).toHex()));
                    depends |= usesSource.contains(it.value());
                }
                if(depends)usesSource.insert(id);
                const QJsonArray signature{terrainDependencies(op,params,geometry),op,params,parents,
                    depends?QString::number(quintptr(source.get()),16):QString{}};
                keys[id]=QCryptographicHash::hash(QJsonDocument(signature).toJson(QJsonDocument::Compact),
                                                   QCryptographicHash::Sha256);
            }
        }
        uses.clear();
        for (auto it=order.crbegin();it!=order.crend();++it) {
            if(!needed.contains(*it))continue;
            // A cached surface alone cannot satisfy a secondary outlet.
            if (!keys.isEmpty() && !projections.contains(*it)) {
                auto cached=cache.find(keys.value(*it),source);
                if(cached) {
                    fields.insert(*it,std::move(cached));
                    continue;
                }
            }
            for(const auto &dep:inputs.value(*it)) {
                needed.insert(dep);
                ++uses[dep];
            }
        }
        const auto keep=[&](const QString &key){return key==target || key==second || key==third || (build && key==coverage) ||
            (build && (std::find(channels.begin(),channels.end(),key)!=channels.end() || !namedMasks.key(key).isEmpty()));};

        // Only keep one topology inside this evaluation. IDs refer to immutable
        // fields within the graph, even when a field allocation gets recycled.
        terrain::Drainage topology;
        QString topoHeight,topoPreserve;
        auto isHydro=[](const QString &type) {
            return type=="drainage" || type=="waterways" || type=="moisture";
        };
        QHash<QString,int> pending;
        for(const auto &key:order)if(needed.contains(key)&&!fields.contains(key)&&
                isHydro(nodes.value(key)["type"].toString()))
            ++pending[inputs.value(key).value("value")];
        int done=0;
        for (const auto &id:order) {
            if (!needed.contains(id)) continue;
            if (stop.load()) return false;
            auto n=nodes.value(id);
            auto op=n["type"].toString();
            if(op.startsWith("$")) {
                if(!fields.contains(id))return fail("积雪输出缺失");
                const auto parent=inputs.value(id).value("value");
                if(--uses[parent]==0 && !keep(parent)) fields.remove(parent);
                continue;
            }
            const bool reused=fields.contains(id);
            if(progress)progress(3+88*done++/std::max(1,int(needed.size())),
                (reused?QString("复用 · "):QString{})+specs.value(op)["name"].toString());
            if (stop.load(std::memory_order_relaxed)) return false;
            if(reused) continue;
            QElapsedTimer elapsed;
            if(audit)elapsed.start();
            auto publish=[&](const ReadyField &result) {
                if(audit) {
                    const auto links=inputs.value(id);
                    auto primary=fields.value(links.value("value",links.value("a")));
                    audit(id,op,*result,primary.get(),elapsed.nsecsElapsed()/1.e6);
                }
                fields.insert(id,result);
                if(!keys.isEmpty() && !op.startsWith("output_") && !projections.contains(id) && !stop.load())
                    cache.save(keys.value(id),usesSource.contains(id)?source:Image{},result,fieldGeneration);
                for(const auto &dep:inputs.value(id)) if(--uses[dep]==0 && !keep(dep)) fields.remove(dep);
            };
            auto p=specs.value(op)["parameters"].toObject(), values=n["parameters"].toObject();
            for (auto it=values.begin();it!=values.end();++it) p[it.key()]=it.value();
            auto num=[&](const char *k){return p.value(k).toDouble();};
            auto get=[&](const char *k){return fields.value(inputs.value(id).value(k)).get();};
            auto v=get("value");
            // Output nodes are identity references. Keep the input shared instead of
            // copying a GiB for every terminal at 16K.
            if(op.startsWith("output_") && v) {
                publish(fields.value(inputs.value(id).value("value")));
                continue;
            }
            QSet<const Field*> live;
            for(const auto &f:std::as_const(fields))live.insert(f.get());
            if(bytes*(live.size()+1)>budget)return fail("地形工作内存不足，请减少并行分支或降低构建分辨率");
            const bool hydro=isHydro(op) && !(op=="moisture" && num("wetModel")>=1);
            const auto valueId=inputs.value(id).value("value"),preserveId=inputs.value(id).value("preserve");
            // Drop a speculative reuse before any other operation could run
            // out of scratch space. Retained topology occupies four fields.
            const auto available=budget-bytes*(live.size()+1);
            if(!topology.order.empty() && (hydro ?
                valueId!=topoHeight || preserveId!=topoPreserve : available<bytes*10))
                topology={};
            auto result=std::make_shared<Field>(w*h);
            auto mask=get("mask");
            const terrain::Op operation{w,h,stop,p,get,v,mask,*result,
                available-(!hydro && !topology.order.empty()?bytes*4:0),error,low,high,sea,scale.dx,scale.dz,scale.rise,scale.yaw,
                geometry["sampleX"].toDouble(),geometry["sampleZ"].toDouble()};
            if(op=="snowpack") {
                // Old graphs store normalized controls. Convert units once at
                // evaluation and send them through the same transport solver.
                if(!v) return fail("积雪需要连接高度输入");
                const double range=scale.rise;
                p["lineY"]=low+num("snowLine")*range;
                p["fallDepth"]=terrain::unit(num("thickness"))*range;
                p["transition"]=.1*range;
                p["windDirection"]=num("direction");
                p["angleLimit"]=std::atan(std::max(0.,num("talus"))*range)*360/terrain::turn;
                p["travel"]=std::clamp(num("iterations"),0.,256.)*std::max(scale.dx*std::max(1,w-1),scale.dz*std::max(1,h-1))/512.;
                p["adhesion"]=.25;
                p["fullCover"]=1.;
                if(!terrain::solveSnow(operation,scale,nullptr,nullptr,num("field")==0))return false;
                if(num("field")!=0) operation.map([&](int k,int,int,double,double,double y){
                    return std::max(0.,double((*result)[k])-y);
                },false);
                if(stop.load())return false;
                publish(result);
                continue;
            }
            if(op=="snow_world_v1") {
                const auto ports=projections.value(id);
                auto output=[&](const char *port)->std::shared_ptr<Field> {
                    return needed.contains(ports.value(port))?std::make_shared<Field>():nullptr;
                };
                auto depth=output("depth"),cover=output("cover");
                if(!terrain::solveSnow(operation,scale,depth.get(),cover.get()))return false;
                if(depth)fields.insert(ports.value("depth"),depth);
                if(cover)fields.insert(ports.value("cover"),cover);
                publish(result);
                continue;
            }
            if(hydro) {
                if(!terrain::drainageWorld(op,operation,topology,scale)||stop.load()||!error.isEmpty())return false;
                topoPreserve=preserveId;
                --pending[valueId];
                // Re-flooding the filled surface gives the same discovery
                // order. The outlet heights and the FIFO comparisons agree.
                topoHeight=op=="drainage" && int(num("field"))==0 && pending.value(id)>0?id:valueId;
                if(!pending.value(topoHeight))topology={};
                publish(result);
                continue;
            }
            if(op=="grayscale") {
                const bool exact=source && source->width==w && source->depth==h;
                operation.map([&](int k,int,int,double u,double z,double){
                    if(!source)return 0.;
                    return exact?source->values[k]/65535.:source->sample(u,z);
                },false);
            } else if(op=="constant") {
                const float value=float(num("value"));
                operation.map([&](int,int,int,double,double,double){return value;},false);
            } else if(!terrain::relief::evaluate(op,operation) && !terrain::rivers(op,operation) && !terrain::vectors(op,operation)
                      && !terrain::studio(op,operation) && !terrain::generateWorld(op,operation) && !terrain::erodeWorld(op,operation,scale)
                      && !terrain::colorFields(op,operation,bitmapGeneration)
                      && !terrain::landforms(op,operation) && !terrain::filters(op,operation)
                      && !terrain::composite(op,operation) && !op.startsWith("output_")) {
                return fail("地形节点求值未实现："+op);
            }
            if(stop.load() || !error.isEmpty())return false;
            publish(result);
        }
        if(stop.load()||!fields.contains(target))return false;
        if(build) {
            QSet<const Field*> live;
            for(const auto &f:std::as_const(fields))live.insert(f.get());
            if(bytes*live.size()+bytes/2*(fields.size()+2*!channels.back().isEmpty()+2*!third.isEmpty())>budget)return fail("输出通道超过地形内存预算，请减少通道或降低分辨率");
        }
        return true;
    }
    void writeMaterial(TerrainInstance &dst, const QString &rgb={}) const {
        dst.namedMasks.clear();
        for(auto it=namedMasks.cbegin();it!=namedMasks.cend();++it)
            if(auto data=image(it.value()))dst.namedMasks.insert(it.key(),std::move(data));
        for(int k=0;k<6;++k)dst.material[k]=image(channels[7+k]);
        const auto &color=rgb.isEmpty()?channels.back():rgb;
        for(int k=0;k<3;++k)dst.material[6+k]=image(color,false,k);
    }
    Image image(const QString &id,bool depth=false,int component=-1) const {
        auto field=fields.value(id);
        if (!field || stop.load()) return {};
        auto result=std::make_shared<HeightmapData>();
        result->width=w; result->depth=h;
        result->values.resize(field->size());
        bands(w,h,[&](int first,int end) {
            for(int z=first;z<end;++z) {
                if(stop.load())return;
                for(int k=z*w;k<(z+1)*w;++k)
                    if(component>=0)
                        result->values[k]=uint16_t(((terrain::rgb((*field)[k])>>(8*(2-component)))&255)*257);
                    else result->values[k]=uint16_t(std::clamp(double((*field)[k])*(depth?1024.:65535.),0.,65535.)+.5);
            }
        });
        if(stop.load())return {};
        result->buildBounds();
        return result;
    }
};
}
int TerrainInstance::targetEdge() const {
    return buildEdge ? buildEdge : image ? std::max(2,std::max(image->width,image->depth)) : 512;
}

QSize TerrainInstance::gridSize(int edge) const {
    // Preserve unconfigured imports exactly. Once configured, always derive
    // both dimensions from the footprint, never a rounded previous bake.
    if(!edge && !buildEdge && image) return {image->width,image->depth};
    if(!edge)edge=targetEdge();
    edge=std::clamp(edge,2,MaxHeightmapEdge);
    const double x=(domainWidth()-1)*double(scaleX), z=(domainDepth()-1)*double(scaleZ);
    const double longest=std::max({1.,x,z});
    auto count=[&](double length){
        return length<=0?1:1+std::max(1,int(std::round((edge-1)*length/longest)));
    };
    return {count(x),count(z)};
}

QJsonObject TerrainInstance::sampling(int sea,int edge) const {
    auto grid=gridSize(edge);
    // Integer hundredths of a block keep a saved signature lossless.
    return {{"nx",grid.width()},{"nz",grid.height()},{"lx",(domainWidth()-1)*scaleX},{"lz",(domainDepth()-1)*scaleZ},
            {"rise",(high-low)*scaleY},{"base",low+y},{"sea",sea},{"yaw",rotationY},
            {"sampleX",sampleX},{"sampleZ",sampleZ}};
}

QJsonObject terrainDependencies(const QString &type,const QJsonObject &p,const QJsonObject &s) {
    QJsonObject key{{"nx",s.value("nx")},{"nz",s.value("nz")}};
    if(type.startsWith("output_") || type.startsWith('$'))return key;
    static const QSet<QString> scalar{"grayscale","image_input","constant","altitude","levels","limit_height",
        "curve","point_curve","biasgain","invert","combine","mix","multiply","subtract","switch","equalize",
        "isolate","flip"};
    if(scalar.contains(type) || (type=="terrace" && p.value("variation").toDouble()==0.))return key;
    auto add=[&](const char *k){key[k]=s.value(k);};
    if(type!="worldheight"){add("lx");add("lz");}
    if(type=="terrace" && p.value("profile").toInt()==1) {
        add("sampleX");add("sampleZ");add("rise");
        return key;
    }
    if(type=="perlin" || type=="fractal" || type=="ridge" || type=="voronoi" || type=="radial") {
        add("sampleX");add("sampleZ");
        return key;
    }
    if(type=="spline" || type=="footprint" || type=="divide" || type=="blur" || type=="morph" ||
       type=="chance" || type=="addnoise" || type=="transform" || type=="displace")return key;
    if(type=="macro")return s;
    add("rise");
    if(type=="worldheight" || type=="shelf" || type=="coast" || type.startsWith("snow")) {
        add("base");
        if(type=="shelf" || type=="coast" || (type=="worldheight" && p.value("relative").toDouble(1)!=0))add("sea");
    }
    if(type=="coordinate" || type=="drainage" || type=="waterways" || type=="moisture" || type=="aspect" || type=="coast" || type.startsWith("snow") ||
       type.contains("normal") || type.contains("light") || type.contains("vector") || type.contains("shadow"))
        add("yaw");
    return key;
}

bool TerrainInstance::scalePending(int sea) const {
    const auto now=sampling(sea);
    if(!image || now["nx"]!=image->width || now["nz"]!=image->depth)return true;
    if(now==builtScale || recipe.isEmpty())return false;
    // Older graphs have no reliable record of the last solver inputs.
    if(builtScale.isEmpty())return true;
    const auto nodes=recipe["nodes"].toArray();
    QSet<QString> live;
    QMultiHash<QString,QString> parents;
    for(const QJsonValue link:recipe["connections"].toArray())
        parents.insert(link["toNode"].toString(),link["fromNode"].toString());
    QStringList queue;
    for(const QJsonValue node:nodes)if(node["type"].toString().startsWith("output_"))queue.append(node["id"].toString());
    while(!queue.isEmpty()) {
        const auto id=queue.takeLast();
        if(live.contains(id))continue;
        live.insert(id);
        queue.append(parents.values(id));
    }
    for(const QJsonValue node:nodes)if(live.contains(node["id"].toString())) {
        auto type=node["type"].toString();
        auto p=node["parameters"].toObject();
        if(terrainDependencies(type,p,now)!=terrainDependencies(type,p,builtScale))return true;
    }
    return false;
}

uint64_t terrainCacheBytes() {
    auto &cache=fieldCache();
    std::lock_guard lock(cache.mutex);
    return cache.size;
}
static bool releaseTerrainCaches(bool wait) {
    const bool bitmapCleared=terrain::clearBitmapCache(wait);
    auto &cache=fieldCache();
    std::list<FieldCache::Entry> released;
    std::unique_lock lock(cache.mutex,std::defer_lock);
    if (wait) lock.lock();
    else if (!lock.try_lock()) return false;
    cache.epoch.fetch_add(1,std::memory_order_relaxed);
    released.swap(cache.entries);
    cache.size=0;
    return bitmapCleared;
}
void clearTerrainCache() { releaseTerrainCaches(true); }
bool tryClearTerrainCache() { return releaseTerrainCaches(false); }
QJsonArray terrainCatalog() { static const auto entries=catalog(); return entries; }

QJsonObject terrainRecipe(const TerrainInstance &i,int style) {
    if (!style && !i.recipe.isEmpty()) {
        auto copy=i.recipe;
        copy["id"]=i.id;
        return copy;
    }
    PcgGraph g;
    g.id=i.id;
    g.name=i.name;
    auto node=[&](QString id,QString op,int x,int y,QJsonObject p={}) {
        p["uiX"]=x; p["uiY"]=y;
        g.nodes.push_back({id,op,p});
    };
    auto link=[&](QString a, QString b, QString port="value"){g.connections.push_back({a,"value",b,port});};
    if (!style) {
        node("source","grayscale",40,60);
        node("height","output_height",330,60);
        link("source","height");
    } else if(style>=7 && style<=10) {
        if(style==7||style==8) {
            QJsonObject args{{"field",3}};
            if(style==8) {
                QJsonArray shapes;
                for(auto a:{QPointF(.22,.59),QPointF(.48,.44),QPointF(.68,.62),QPointF(.79,.31)}) {
                    double r=a.x()==.48?.18:.102;
                    shapes.append(QJsonObject{{"kind",3},{"height",1},{"rough",.019},
                        {"points",QJsonArray{QJsonArray{a.x()-r,a.y()-r},QJsonArray{a.x()+r,a.y()+r}}}});
                }
                args["shapes"]=shapes;
            }
            node("shore","shapes",24,28,args);
            node("profile","shelf",282,28,{{"shelfWidth",style==7?.075:.048},{"landWidth",style==7?.16:.12}});
            link("shore","profile");
            if(style==8) {
                for(int i=0;i<2;++i) {
                    QString id=QString("warp%1").arg(i),map=QString("map%1").arg(i);
                    node(map,"perlin",282+258*i,206,{{"scale",i?24:98},{"seed",i?13:42}});
                    node(id,"displace",540+258*i,28,{{"distance",i?16:54},{"direction",i?110:20},{"vectorMode",1}});
                    link(map,id,"guide");link(i?"warp0":"profile",id);
                }
            }
            node("height","output_height",style==7?540:1056,28);
            link(style==7?"profile":"warp1","height");
        } else if(style==9) {
            node("base","ridge",24,28);
            node("extent","radial",24,204);
            node("columns","crystallize",282,28,{{"steps",15},{"cellSize",18}});
            node("height","output_height",540,28);
            link("base","columns");link("extent","columns","mask");link("columns","height");
        } else {
            node("cells","voronoi",24,28,{{"field",2},{"scale",115}});
            node("bends","fractal",24,206,{{"scale",43}});
            node("breaks","displace",282,28,{{"distance",22}});
            node("walls","levels",540,28,{{"inMin",.025},{"inMax",.19},{"outMin",.12},{"outMax",.74}});
            node("height","output_height",798,28);
            link("cells","breaks");link("bends","breaks","guide");link("breaks","walls");link("walls","height");
        }
    } else if (style>=4 && style<=6) {
        // A starter represents one reusable landform. Blending happens on
        // placement, independently of the optional material/biome outputs.
        if (style==4) {
            node("base","fractal",24,30,{{"scale",165},{"octaves",4},{"warp",26}});
            node("height","output_height",282,30);
            link("base","height");
        } else if (style==5) {
            node("base","ridge",24,30,{{"scale",184},{"octaves",5},{"warp",22}});
            node("shape","curve",282,30,{{"exponent",1.32}});
            node("height","output_height",540,30);
            link("base","shape");link("shape","height");
        } else {
            node("base","constant",24,30,{{"value",.8}});
            node("height","output_height",282,30);
            link("base","height");
        }
        node("extent",style==4?"footprint":style==5?"radial":"spline",24,176);
        node("weight","output_coverage",282,176);
        link("extent","weight");
    } else {
        // The examples use the same primitives as the instance starters.
        if (style!=2) node("mountains","ridge",24,32);
        if (style!=1) {
            node("strata","fractal",24,170);
            node("steps","terrace",282,170);
            link("strata","steps");
        }
        if (style==3) {
            node("border","divide",282,320);
            node("blend","mix",540,80);
            node("region","output_region",540,320);
            link("steps","blend","a");link("mountains","blend","b");link("border","blend","t");
            link("border","region");
        }
        node("height","output_height",style==3?798:540,62);
        link(style==3?"blend":style==2?"steps":"mountains","height");
    }
    return g.toJson();
}
void upgradeTerrainGraph(TerrainInstance &terrain) {
    // The old thematic examples are retired. Migrate ordinary math nodes
    // in place, retaining user wiring, constants, names and layout.
    static const QSet<QString> retired{"valley","crest","basin","deposit",
        "escarpment","sharpen","scree"};
    auto migrate=[](QJsonObject &graph) {
        // A non-const [] on an empty draft would create a null "nodes"
        // member, making a clean asset look like a pending graph.
        auto nodes=graph.value("nodes").toArray();
        bool changed=false;
        for(int i=0;i<nodes.size();++i) {
            auto n=nodes[i].toObject();
            auto p=n["parameters"].toObject();
            const auto op=n["type"].toString();
            // The retired spline-river stored a level and path. Modern
            // contour rivers use a guide and width/depth inputs instead.
            if(retired.contains(op) || (op=="river" && (p.contains("points")||p.contains("level"))))return true;
            if(op=="max" || op=="min" || op=="add" || op=="screen") {
                n["type"]="combine";
                p["mode"]=op=="max"?0:op=="min"?1:op=="add"?2:5;
                p["softness"]=0;
                if(op!="screen")p["strength"]=1;
            } else if(op=="clamp") {
                n["type"]="levels";
                const double low=p.take("min").toDouble();
                const double high=std::max(low,p.take("max").toDouble(1));
                p["inMin"]=low;p["outMin"]=low;
                p["inMax"]=high;p["outMax"]=high;
            } else if(op=="remap") {
                n["type"]="levels";
                if(!p.contains("inMin"))p["inMin"]=0;
                if(!p.contains("inMax"))p["inMax"]=100;
                p["extend"]=1;
            } else if(op=="range") {
                n["type"]="altitude";
                if(!p.contains("min"))p["min"]=0;
                if(!p.contains("max"))p["max"]=90;
                if(!p.contains("feather"))p["feather"]=5;
                p["linear"]=1;
            } else if(op=="gradient") {
                n["type"]="slope";
                if(!p.contains("amplitude"))p["amplitude"]=25;
                p["rawGradient"]=1;
            } else continue;
            n["parameters"]=p;
            nodes[i]=n;
            changed=true;
        }
        if(changed)graph["nodes"]=nodes;
        return false;
    };
    const bool resetRecipe=migrate(terrain.recipe);
    const bool resetDraft=migrate(terrain.draft);
    if(!resetRecipe && !resetDraft)return;
    PcgGraph g;
    g.id=terrain.librarySourceId.isEmpty()?terrain.id:terrain.librarySourceId;
    g.name=terrain.recipe.value("name").toString(terrain.name);
    g.nodes={{"source","grayscale",{{"uiX",28},{"uiY",38}}},
             {"height","output_height",{{"uiX",300},{"uiY",38}}}};
    g.connections={{"source","value","height","value"}};
    if(terrain.channels[3]) {
        g.nodes.push_back({"slope","slope",{{"uiX",300},{"uiY",168},{"min",.48},{"max",1},{"feather",.18}}});
        g.nodes.push_back({"rock","output_rockiness",{{"uiX",566},{"uiY",168}}});
        g.connections.push_back({"source","value","slope","value"});
        g.connections.push_back({"slope","value","rock","value"});
    }
    if(resetRecipe)terrain.recipe=g.toJson();
    if(resetDraft) {
        g.id=terrain.id;
        terrain.draft=g.toJson();
    }
}
bool validateDraft(const QJsonObject &g,QString &error) {
    std::atomic_bool stop{false};
    Raster r{{},1,1,stop};
    if(r.prepare(g))return true;
    error=r.error; return false;
}
bool bakeTerrain(TerrainInstance &i,const QJsonObject &g, QString &error,const std::atomic_bool &stop,
                 int edge,const TerrainProgress &progress,int sea,uint64_t memoryLimit,const TerrainAudit &audit) {
    error.clear();
    if(stop.load())return false;
    if(!validImage(i.image)||!validImage(i.original)) {error="高度图尺寸或数据无效";return false;}
    auto source=i.original?i.original:i.image;
    if(edge<0 || edge==1 || edge>MaxHeightmapEdge) {error="构建分辨率超出范围";return false;}
    const auto size=i.gridSize(edge);
    const int w=size.width(), h=size.height();
    Raster r{source,w,h,stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    if(progress)progress(1,QString("准备 %1 × %2 高度与通道").arg(w).arg(h));
    if (!r.prepare(g)) {error=r.error;return false;}
    if(memoryLimit)r.budget=std::min(memoryLimit,r.budget);
    r.progress=progress;
    r.audit=audit;
    bool extra=!r.namedMasks.isEmpty();
    for(const auto &ch:std::as_const(r.namedMasks))if(!r.inputs.value(ch).contains("value")) {
        error="请连接所有命名蒙版输出";return false;
    }
    for(auto &ch:r.channels)if(!ch.isEmpty()) {
        extra=true;
        if(!r.inputs.value(ch).contains("value")) {error="请连接所有地形通道输出";return false;}
    }
    if (!r.coverage.isEmpty() && !r.inputs.value(r.coverage).contains("value")) {
        error="请连接实例蒙版输出，或移除此输出以保留完整范围";
        return false;
    }
    auto input=r.inputs.value(r.height).value("value");
    if (input.isEmpty() || (!r.region.isEmpty() && !r.inputs.value(r.region).contains("value"))) {
        error="请连接高度及区域输出";return false;
    }
    if (stop.load()) return false;
    Image image,region,coverage;
    if (!audit && !extra && source && w==source->width && h==source->depth && r.nodes.value(input)["type"]=="grayscale" && r.region.isEmpty() && r.coverage.isEmpty()) image=source;
    else {
        const auto outputs=1+r.namedMasks.size()+!r.region.isEmpty()+!r.coverage.isEmpty()+2*!r.channels.back().isEmpty()+
            std::count_if(r.channels.begin(),r.channels.end(),[](const auto &id){return !id.isEmpty();});
        const uint64_t pixels=uint64_t(w)*h;
        if(pixels*outputs>MaxTerrainPixels || pixels*(sizeof(float)+sizeof(uint16_t)*outputs)>r.budget) {
            error="输出通道超过像素或内存预算，请减少通道或降低分辨率";return false;
        }
        if (!r.run(r.height,r.region,true)) {error=r.error;return false;}
        if(progress)progress(93,"写入高度与区域通道");
        image=r.image(r.height);region=r.image(r.region);coverage=r.image(r.coverage);
    }
    if (stop.load()) return false;
    decltype(i.channels) channels{};
    for(size_t k=0;k<channels.size();++k) {
        if(!r.channels[k].isEmpty())channels[k]=r.image(r.channels[k]);
        if(stop.load())return false;
    }
    TerrainInstance surface;
    r.writeMaterial(surface);
    auto snowDepth=r.image(r.channels[5],true);
    auto snowCover=r.image(r.channels[6]);
    // A rebuild may only change one output. Share byte-identical immutable
    // planes with the prior bake before the editor accounts for undo history.
    const auto reuse = [&](Image &next, const Image &prior) {
        if (next && prior && next != prior && !stop.load() && *next == *prior)
            next = prior;
    };
    reuse(image, source);
    if (image != source) reuse(image, i.image);
    reuse(region, i.region);
    reuse(coverage, i.coverage);
    reuse(snowDepth, i.snowDepth);
    reuse(snowCover, i.snowCover);
    for (size_t k = 0; k < channels.size(); ++k) reuse(channels[k], i.channels[k]);
    for (size_t k = 0; k < surface.material.size(); ++k) reuse(surface.material[k], i.material[k]);
    for (auto it = surface.namedMasks.begin(); it != surface.namedMasks.end(); ++it)
        reuse(it.value(), i.namedMasks.value(it.key()));
    if(stop.load() || !image)return false;
    i.snowDepth=std::move(snowDepth);
    i.snowCover=std::move(snowCover);
    i.material=std::move(surface.material);
    i.namedMasks=std::move(surface.namedMasks);
    i.channels=std::move(channels);
    if(edge)i.buildEdge=edge;
    i.builtScale=i.sampling(sea);
    i.recipe=g;
    i.draft={};
    i.original=source;
    i.image=image; i.region=region; i.coverage=coverage;
    return true;
}
Image previewHeight(const TerrainInstance &i,const QJsonObject &g,const QString &node,
                    double split,const std::atomic_bool &stop,int edge,int sea,TerrainInstance *view) {
    if(stop.load() || !validImage(i.image) || !validImage(i.original))return {};
    const auto size=i.gridSize(edge?std::clamp(edge,32,2049):i.previewEdge);
    Raster r{i.original?i.original:i.image,size.width(),size.height(),stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    if(!r.prepare(g)) return {};
    auto target=node.isEmpty()?r.height:node;
    if(!r.nodes.contains(target)) return {};
    const auto selected=r.nodes.value(target);
    const bool color=terrain::isRgb(selected["type"].toString(),selected["parameters"].toObject());
    const auto selectedColor=color?target:QString();
    if(color)target=r.height;
    const auto compare=color?(view?selectedColor:QString()):split>=0?r.inputs.value(target).value("value"):QString();
    if(!r.run(target,compare,view!=nullptr,view?r.region:QString{}) || stop.load()) return {};
    if(view) {
        r.writeMaterial(*view,selectedColor);
        // Only the final surface and RGB nodes share the baked albedo.
        if(!color && (target!=r.height || !compare.isEmpty()))
            for(int k=6;k<9;++k)view->material[k].reset();
        view->coverage=r.image(r.coverage);
        view->region=r.image(r.region);
        for(size_t k=0;k<view->channels.size();++k)view->channels[k]=r.image(r.channels[k]);
        view->snowDepth=r.image(r.channels[5],true);
        view->snowCover=r.image(r.channels[6]);
        if(stop.load())return {};
    }
    if(!color && !compare.isEmpty()) {
        // The comparison overlay belongs to this view alone.
        auto copy=std::make_shared<Field>(*r.fields.value(target));
        r.fields[target]=copy;
        auto &dst=*copy;
        const auto &src=*r.fields.value(compare);
        for(int z=0;z<r.h;++z)
            for(int x=0;x<std::clamp(split,0.,1.)*r.w;++x) dst[z*r.w+x]=src[z*r.w+x];
    }
    return r.image(target);
}
QImage terrainBitmap(const TerrainInstance &i,const QJsonObject &graph,const QString &node,int sea,
                     const std::atomic_bool &stop,QString &error,int mode) {
    if(!i.image||!validImage(i.image)||stop.load())return {};
    if(mode==2)for(const auto &channel:i.channels)if(!validImage(channel)){error="地形通道数据无效";return {};}
    const auto grid=i.gridSize();
    const int w=grid.width(),h=grid.height();
    if(qint64(w)*h>67108864) {error="位图导出最多支持 8192² 像素";return {};}
    Raster r{i.original?i.original:i.image,w,h,stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    if(!r.prepare(graph)){error=r.error;return {};}
    auto id=node.isEmpty()?r.height:node;
    const auto n=r.nodes.value(id);
    const bool weights=mode==7;
    if(weights) {
        if(n["type"]!="weightmap"){error="四层权重导出需要选择材质权重节点";return {};}
        // Evaluate one normalized RGB projection without mutating the graph
        // or allocating a separate raster for every weight.
        auto p=n.value("parameters").toObject();
        p["field"]=5;
        r.nodes[id]["parameters"]=p;
    }
    if(mode!=2 && (n.isEmpty() || !r.run(id))) {error=r.error;return {};}
    const bool color=mode==0&&terrain::isRgb(n.value("type").toString(),n.value("parameters").toObject());
    QImage result(w,h,weights?QImage::Format_ARGB32:
                  color||mode==2?QImage::Format_RGB32:QImage::Format_Grayscale16);
    if(result.isNull())return {};
    if(color)result.setColorSpace(QColorSpace::SRgb);
    auto field=r.fields.value(id);
    for(int z=0;z<h;++z) {
        if(stop.load())return {};
        auto line=result.scanLine(z);
        for(int x=0;x<w;++x) {
            int k=z*w+x;
            if(mode==2) {
                auto sample=[&](int j){
                    const auto &image=i.channels[j];
                    return image?qRound(255*image->sample(double(x)/std::max(1,w-1),double(z)/std::max(1,h-1))):0;
                };
                reinterpret_cast<QRgb*>(line)[x]=qRgb(sample(0),sample(1),sample(2));
            } else if(weights) {
                const auto c=terrain::rgb((*field)[k]);
                const int a=255-qRed(c)-qGreen(c)-qBlue(c);
                reinterpret_cast<QRgb*>(line)[x]=qRgba(qRed(c),qGreen(c),qBlue(c),a);
            } else if(color) reinterpret_cast<QRgb*>(line)[x]=terrain::rgb((*field)[k]);
            else reinterpret_cast<quint16*>(line)[x]=quint16(terrain::unit((*field)[k])*65535+.5);
        }
    }
    return result;
}
QString exportTerrainVector(const TerrainInstance &i,const QJsonObject &graph,const QString &node,int sea,
                            const std::atomic_bool &stop,const QString &path) {
    if(!i.image||!validImage(i.image))return "地形数据无效";
    const auto grid=i.gridSize();
    const int w=grid.width(),h=grid.height();
    Raster r{i.original?i.original:i.image,w,h,stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    if(!r.prepare(graph))return stop.load()?"已取消导出":r.error;
    const auto type=r.nodes.value(node)["type"].toString();
    if(type!="vdm_output")return "请选择三维位移输出节点";
    const auto ports=r.specs.value(type)["outputs"].toArray();
    if(!ports.contains("dx")||!ports.contains("dz"))return "缺少水平位移输出";
    auto output=r.nodes.value(node);
    auto settings=output["parameters"].toObject();
    settings["field"]=0;
    output["parameters"]=settings;
    r.nodes[node]=output;
    const auto x=r.outlet(node,"dx"),z=r.outlet(node,"dz");
    for(auto &id:{x,z}) {
        r.inputs[id]=r.inputs.value(node);
        if(!r.visit(id))return r.error;
    }
    if(!r.run(node,x,false,z))return stop.load()?"已取消导出":r.error;
    const auto get=[&](const char *p)->const Field * {
        const QLatin1StringView key(p);
        if(key=="dx")return r.fields.value(x).get();
        if(key=="dz")return r.fields.value(z).get();
        return key=="value"?r.fields.value(node).get():nullptr;
    };
    Field scratch;
    const auto params=r.nodes.value(node)["parameters"].toObject();
    const terrain::Op op{w,h,stop,params,get,get("value"),nullptr,scratch,r.budget-std::min<uint64_t>(r.budget,uint64_t(w)*h*12),
                         r.error,r.low,r.high,sea,r.scale.dx,r.scale.dz,r.scale.rise,r.scale.yaw};
    if(path.endsWith(".schem",Qt::CaseInsensitive))terrain::exportVectorBlocks(path,op);
    else terrain::exportVectorSurface(path,op);
    return stop.load()?"已取消导出":r.error;
}
QString terrainPreview(const TerrainInstance &i,const QString &id,const std::atomic_bool &stop,int sea) {
    const auto size=i.gridSize(i.previewEdge);
    Raster r{i.original?i.original:i.image,size.width(),size.height(),stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    const auto graph=i.draft.isEmpty()?terrainRecipe(i):i.draft;
    if (!r.prepare(graph)) return {};
    bool locate=r.nodes.value(id)["type"]=="isolate";
    for (const QJsonValue n:graph["nodes"].toArray()) {
        if (n["id"]!=id || n["type"]!="macro") continue;
        const auto def=n["parameters"]["definition"].toObject();
        for (const QJsonValue member:def["nodes"].toArray()) {
            if (member["type"]!="isolate") continue;
            bool x=false,z=false;
            for (const QJsonValue field:def["fields"].toArray()) if (field["node"]==member["id"]) {
                x |= field["param"]=="centerX";
                z |= field["param"]=="centerZ";
            }
            locate |= x && z;
        }
    }
    locate &= !r.height.isEmpty();
    if (!r.run(id,locate?r.height:QString{})) return {};
    const auto relief=locate?r.fields.value(r.height):nullptr;
    const auto active=r.nodes.value(id);
    const bool color=terrain::isRgb(active.value("type").toString(),active.value("parameters").toObject());
    QImage preview(r.w,r.h,color?QImage::Format_RGB32:QImage::Format_Grayscale8);
    if(preview.isNull())return {};
    auto field=r.fields.value(id);
    const bool signedDistance=r.nodes.value(id)["type"]=="shapes" && r.nodes.value(id).value("parameters").toObject().value("field").toInt()==3;
    for (int z=0;z<r.h;++z) for (int x=0;x<r.w;++x)
    {
        const int k=z*r.w+x;
        const float mask=std::clamp(signedDistance?.5f+(*field)[k]:(*field)[k],0.f,1.f);
        const float ink=relief ? (.18f+.82f*std::clamp((*relief)[k],0.f,1.f))*(.36f+.64f*mask) : mask;
        if(color)reinterpret_cast<QRgb*>(preview.scanLine(z))[x]=terrain::rgb(mask);
        else preview.scanLine(z)[x]=uchar(255*ink);
    }
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    preview.save(&buffer,"PNG");
    return "data:image/png;base64,"+QString::fromLatin1(buffer.data().toBase64());
}
std::array<double,15> terrainChannelsAt(const std::vector<TerrainInstance> &instances,int x,int z,const QString &source) {
    std::array<double,15> values{};
    for(auto &i:instances) {
        if(i.libraryOnly || !i.enabled || (!source.isEmpty() && !i.matchesSource(source)))continue;
        double y,u,v,alpha;
        if(i.surface(x,z,y,u,v,alpha) && alpha>0) {
            for(size_t k=0;k<i.channels.size();++k)
                if(i.channels[k])values[k]=std::lerp(values[k],i.channels[k]->sample(u,v),alpha);
            for(size_t k=0;k<6;++k)
                if(i.material[k])values[9+k]=std::lerp(values[9+k],i.material[k]->sample(u,v),alpha);
            if(i.snowDepth) {
                values[5]=std::lerp(values[5],i.snowDepth->sample(u,v)*(65535./1024.),alpha);
                values[7]=1;
            }
            if(i.snowCover) {
                values[6]=std::lerp(values[6],i.snowCover->sample(u,v),alpha);
                values[8]=1;
            }
        }
    }
    return values;
}
double regionAt(const std::vector<TerrainInstance> &instances,int x,int z,const QString &source) {
    double result=0;
    for (const auto &i:instances) {
        if (i.libraryOnly || !i.region || (!source.isEmpty() && !i.matchesSource(source))) continue;
        double y,u,v,alpha;
        if (i.surface(x,z,y,u,v,alpha)) result=std::lerp(result,i.region->sample(u,v),alpha);
    }
    return result;
}
} // namespace wb
