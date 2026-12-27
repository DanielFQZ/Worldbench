#include "Heightmap.h"
#include "TerrainOps.h"
#include "Snow.h"
#include "Drainage.h"
#include "TerrainColor.h"
#include <QColorSpace>
#include "Perlin.h"
#include "GpuPerlin.h"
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
double smooth(double t) {
    t = std::clamp(t, 0., 1.);
    return t*t*(3-2*t);
}
double lattice(int x, int z, unsigned seed) {
    unsigned h = unsigned(x)*0x8da6b343u ^ unsigned(z)*0xd8163841u ^ seed;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return double(h)/4294967295.;
}
double noise(double x, double z, unsigned seed) {
    int i = int(std::floor(x)), j = int(std::floor(z));
    double u = smooth(x-i), v = smooth(z-j);
    return std::lerp(std::lerp(lattice(i,j,seed),lattice(i+1,j,seed),u),
                     std::lerp(lattice(i,j+1,seed),lattice(i+1,j+1,seed),u),v);
}
using terrain::bands;
const QStringList channelNames{"output_wetness","output_erosion","output_sediment","output_rockiness","output_riverbank","output_snow_depth","output_snow_cover"};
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
        "把连续坡面切成多级台地。级数决定平台数量，柔和度控制台阶边缘。",
        {"value","mask"},{{"steps",9},{"softness",.25},{"plateau",0},{"stepHeight",0},{"variation",0},{"seed",42}});
    add("displace","位移扭曲","塑形",
        "按引导图的明暗沿指定方向扭曲输入。接入分形噪声可打破笔直边缘。",
        {"value","guide","dx","dz","angle","amount","mask"},{{"distance",32},{"direction",30},
            {"vectorMode",0},{"boundary",0},{"bipolar",1}});
    add("blur","平滑","塑形",
        "平滑周围像素，减弱毛刺，也能柔化蒙版边缘。半径以像素计。",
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
        "按局部坡度选择陡坡或平地。以归一化地形计算，水平为 0，45° 为 0.5，垂直为 1。",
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
        {"a","b","mask"},{{"mode",0},{"strength",1},{"softness",.08}});
    add("mix","混合","合成",
        "按权重在 A 和 B 之间过渡。权重为 0 使用 A，为 1 使用 B。",
        {"a","b","t"},{{"a",0},{"b",1},{"t",.5}});
    add("multiply","相乘","合成",
        "将 A 与 B 逐点相乘。两张蒙版相乘只保留它们重叠的区域。",
        {"a","b"},{{"a",1},{"b",1}});
    add("subtract","相减","合成",
        "从 A 扣除 B。可挖低地形，或从已有选区中排除一块区域。",
        {"a","b"},{{"a",1},{"b",0}});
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
    add("output_riverbank","河岸权重输出","输出",
        "保存河岸权重，供材质和散点图沿河岸铺设泥沙或植被。",
        {"value"});
    terrain::addTerrainOps(result);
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
    std::array<QString,7> channels{};
    // Lower secondary ports into graph-local, collision-free identities so
    // dependency counts, preview targets and cache signatures stay per port.
    QHash<QString,QHash<QString,QString>> projections;
    terrain::SnowScale scale{1,1,128,0};
    void setScale(const TerrainInstance &i) {
        scale={std::max(1,i.width-1)*i.scaleX/(100.*std::max(1,w-1)),
               std::max(1,i.depth-1)*i.scaleZ/(100.*std::max(1,h-1)),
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
        auto ns=g["nodes"].toArray(), cs=g["connections"].toArray();
        if (ns.isEmpty() || ns.size()>64 || cs.size()>192) return fail("地形图支持 1–64 个节点");
        for (auto v:terrainCatalog()) specs.insert(v.toObject()["type"].toString(),v.toObject());
        for (auto v:ns) {
            auto n=v.toObject();
            auto id=n["id"].toString(), t=n["type"].toString();
            if (id.isEmpty() || nodes.contains(id) || !specs.contains(t)) return fail("地形节点无效");
            if(n.contains("parameters")&&!n["parameters"].isObject())return fail("地形节点参数必须为对象");
            auto params=n["parameters"].toObject();
            if(!terrain::validateParams(t,params,error))return false;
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
        for (auto v:cs) {
            auto c=v.toObject();
            auto a=c["fromNode"].toString(), b=c["toNode"].toString(), p=c["toPort"].toString();
            const auto port=c["fromPort"].toString();
            const auto src=nodes.value(a)["type"].toString(), dst=nodes.value(b)["type"].toString();
            const bool snow=src=="snow_world_v1";
            if(!specs.contains(src) || !specs.contains(dst) ||
               (port=="cover" && dst=="snow_world_v1" && p=="value") ||
               (port!="value" && !(snow && (port=="depth" || port=="cover"))) ||
               ((port=="depth")!=(dst=="output_snow_depth")) ||
               (dst=="output_snow_cover" && port!="cover") ||
               (port=="cover" && dst=="output_height") ||
               (dst=="snow_world_v1" && terrain::isRgb(src,nodes.value(a)["parameters"].toObject())))
                return fail("地形端口类型不匹配，请检查雪厚、覆盖率和高度");
            if (!nodes.contains(a) || !nodes.contains(b) ||
                nodes.value(a)["type"].toString().startsWith("output_") || inputs[b].contains(p) ||
                !specs.value(nodes.value(b)["type"].toString())["inputs"].toArray().contains(p))
                return fail("地形连线无效");
            if(port!="value") {
                auto &projection=projections[a][port];
                if(projection.isEmpty()) {
                    projection=QString("$%1").arg(nodes.size());
                    while(nodes.contains(projection))projection+="_";
                    nodes[projection]=QJsonObject{{"type","$"+port}};
                    inputs[projection]["value"]=a;
                }
                a=projection;
            }
            inputs[b][p]=a;
            ++uses[a];
        }
        for (const auto &id:nodes.keys()) if (!visit(id)) return false;
        if (height.isEmpty()) return fail("请保留一个高度输出");
        return true;
    }
    bool run(const QString &target, const QString &second={},bool build=false) {
        if(!nodes.contains(target)||(!second.isEmpty()&&!nodes.contains(second)))
            return fail("所选地形节点不存在");
        QSet<QString> needed{target};
        if(!second.isEmpty())needed.insert(second);
        if(build && !coverage.isEmpty()) needed.insert(coverage);
        if(build) for(auto &c:channels) if(!c.isEmpty()) needed.insert(c);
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
                if(op=="snow_world_v1")
                    params["$scale"]=QJsonArray{scale.dx,scale.dz,scale.rise,scale.yaw};
                const QJsonArray signature{w,h,low,high,sea,op,params,parents,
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
        const auto keep=[&](const QString &key){return key==target || key==second || (build && key==coverage) ||
            (build && std::find(channels.begin(),channels.end(),key)!=channels.end());};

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
            auto a=get("a"), b=get("b"), t=get("t"), v=get("value");
            // Output nodes are identity references. Keep the input shared instead of
            // copying a GiB for every terminal at 16K.
            if(op.startsWith("output_") && v) {
                publish(fields.value(inputs.value(id).value("value")));
                continue;
            }
            QSet<const Field*> live;
            for(const auto &f:std::as_const(fields))live.insert(f.get());
            if(bytes*(live.size()+1)>budget)return fail("地形工作内存不足，请减少并行分支或降低构建分辨率");
            const bool hydro=isHydro(op);
            const auto valueId=inputs.value(id).value("value"),preserveId=inputs.value(id).value("preserve");
            // Drop a speculative reuse before any other operation could run
            // out of scratch space. Retained topology occupies four fields.
            const auto available=budget-bytes*(live.size()+1);
            if(!topology.order.empty() && (hydro ?
                valueId!=topoHeight || preserveId!=topoPreserve : available<bytes*10))
                topology={};
            auto result=std::make_shared<Field>(w*h);
            auto guide=get("guide"), mask=get("mask");
            const terrain::Op operation{w,h,stop,p,get,v,mask,*result,
                available-(!hydro && !topology.order.empty()?bytes*4:0),error,low,high,sea};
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
                if(!terrain::drainage(op,operation,topology)||stop.load()||!error.isEmpty())return false;
                topoPreserve=preserveId;
                --pending[valueId];
                // Re-flooding the filled surface gives the same discovery
                // order. The outlet heights and the FIFO comparisons agree.
                topoHeight=op=="drainage" && int(num("field"))==0 && pending.value(id)>0?id:valueId;
                if(!pending.value(topoHeight))topology={};
                publish(result);
                continue;
            }
            if(terrain::colorFields(op,operation,bitmapGeneration)||terrain::landforms(op,operation)||terrain::filters(op,operation)) {
                if(stop.load() || !error.isEmpty())return false;
                publish(result);
                continue;
            }
            if ((op=="erode" || op=="weather") && v) {
                const bool erosion=op=="erode";
                auto rain=get("rain"),resistance=get("hardness"),channelsIn=get("water"),deposits=get("deposit");
                const double transport=std::clamp(num("transport"),0.,1.);
                const double rate=std::clamp(num("depositRate"),0.,1.);
                const int field=int(num("field"));
                if (bytes*(live.size()+(erosion?4:2))>budget) return fail("自然化缓存超出预算");
                *result=*v;
                Field delta(w*h), water(erosion?w*h:0), flow(water.size());
                const double strength=std::clamp(num("strength"),0.,1.);
                const double threshold=std::max(0.,num("talus"))*512/std::max(w,h);
                for(int pass=0;pass<std::clamp(int(num("iterations")),1,32);++pass) {
                    if (stop.load()) return false;
                    std::fill(delta.begin(),delta.end(),0.f);
                    std::fill(water.begin(),water.end(),1.f);
                    if(erosion && (rain||channelsIn))
                        for(size_t k=0;k<water.size();++k)water[k]=float(terrain::unit(terrain::readAt(rain,int(k),channelsIn?0:1))+
                            4*terrain::unit(terrain::readAt(channelsIn,int(k))));
                    for(int step=0;step<(erosion?6:1);++step) {
                        // Read the two adjacent rows as well. Keep only deposits in
                        // this band, in raster order, so borders match serial builds.
                        bands(w,h,[&](int first,int end) {
                            const int lo=first*w, hi=end*w;
                            if(erosion) std::fill(flow.begin()+lo,flow.begin()+hi,0.f);
                            for(int z=std::max(0,first-1);z<std::min(h,end+1);++z) {
                                if(stop.load())return;
                                for(int x=0;x<w;++x) {
                                    int k=z*w+x, down=k;
                                    if(erosion && !water[k]) continue;
                                    for(int j:{x?k-1:k,x+1<w?k+1:k,z?k-w:k,z+1<h?k+w:k})
                                        if((*result)[j]<(*result)[down]) down=j;
                                    if(down==k) continue;
                                    double slope=(*result)[k]-(*result)[down];
                                    double amount=erosion?std::min(.09*slope,.008*std::sqrt(water[k])*slope):
                                        .24*std::max(0.,slope-threshold);
                                    if(mask) amount*=std::clamp((*mask)[k],0.f,1.f);
                                    if(resistance)amount*=1-terrain::unit((*resistance)[k]);
                                    amount*=strength;
                                    if(k>=lo && k<hi) delta[k]-=float(amount);
                                    if(down>=lo && down<hi) {
                                        delta[down]+=float(amount*rate*terrain::unit(terrain::readAt(deposits,down,1)));
                                        if(erosion) flow[down]+=float(transport*water[k]);
                                    }
                                }
                            }
                        });
                        if(stop.load())return false;
                        water.swap(flow);
                    }
                    for(size_t k=0;k<delta.size();++k) (*result)[k]+=delta[k];
                }
                if(erosion && field) {
                    operation.map([&](int k,int,int,double,double,double r) {
                        if(field==1)return terrain::unit(std::log1p(water[k])/std::log(2.+w*h));
                        return std::max(0.,field==2?r-(*result)[k]:(*result)[k]-r);
                    },false);
                }
                if(stop.load())return false;
                publish(result);
                continue;
            }
            if(op=="flow" && v) {
                // D8 drainage, from sources to sinks in topological order.
                if(bytes*(live.size()+4)>budget)return fail("汇流缓存超出预算");
                std::vector<int> down(w*h,-1),queue;
                std::vector<unsigned char> incoming(w*h);
                queue.reserve(w*h);
                std::fill(result->begin(),result->end(),1.f);
                const double flowStrength=num("strength"), logSize=std::log(double(std::max(2,w*h)));
                for(int z=0;z<h;++z) {
                    if(stop.load())return false;
                    for(int x=0;x<w;++x) {
                        const int k=z*w+x;
                        float best=0;
                        for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx) {
                            if(x+dx<0||x+dx>=w||z+dz<0||z+dz>=h)continue;
                            int j=k+dz*w+dx;
                            float fall=((*v)[k]-(*v)[j])*(dx&&dz?.707107f:1.f);
                            if(fall>best){best=fall;down[k]=j;}
                        }
                        if(down[k]>=0)++incoming[down[k]];
                    }
                }
                for(int k=0;k<w*h;++k)if(!incoming[k])queue.push_back(k);
                for(size_t j=0;j<queue.size();++j) {
                    if((j&16383)==0 && stop.load())return false;
                    int k=queue[j],d=down[k];
                    if(d>=0){(*result)[d]+=(*result)[k];if(!--incoming[d])queue.push_back(d);}
                    (*result)[k]=float(std::clamp(std::log((*result)[k])*flowStrength/logSize,0.,1.));
                }
                publish(result);
                continue;
            }
            if(op=="spline") {
                // Catmull-Rom polyline rasterized only within its feather radius.
                auto pts=p["points"].toArray();
                auto point=[&](int k){
                    auto pair=pts.at(std::clamp(k,0,int(pts.size())-1)).toArray();
                    return QPointF(pair.at(0).toDouble(),pair.at(1).toDouble());
                };
                double radius=std::clamp(num("radius"),.001,1.);
                double soft=std::clamp(num("softness"),.001,1.);
                auto last=point(0);
                for(int j=0;j+1<pts.size();++j) {
                    auto a=point(j-1),b=point(j),c=point(j+1),d=point(j+2);
                    for(int k=1;k<=16;++k) {
                        double t=k/16.;
                        auto end=b+.5*t*(c-a+t*(2*a-5*b+4*c-d+t*(3*(b-c)+d-a)));
                        auto vec=end-last;
                        double denom=std::max(1e-15,QPointF::dotProduct(vec,vec));
                        int x0=std::max(0,int((std::min(last.x(),end.x())-radius)*(w-1)));
                        int x1=std::min(w-1,int((std::max(last.x(),end.x())+radius)*(w-1))+1);
                        int z0=std::max(0,int((std::min(last.y(),end.y())-radius)*(h-1)));
                        int z1=std::min(h-1,int((std::max(last.y(),end.y())+radius)*(h-1))+1);
                        for(int z=z0;z<=z1;++z) {
                            if(stop.load())return false;
                            for(int x=x0;x<=x1;++x) {
                                auto offset=QPointF(x/double(std::max(1,w-1)),z/double(std::max(1,h-1)))-last;
                                offset-=std::clamp(QPointF::dotProduct(offset,vec)/denom,0.,1.)*vec;
                                double dist=std::sqrt(QPointF::dotProduct(offset,offset));
                                auto &r=(*result)[z*w+x];
                                r=std::max(r,float(smooth((1-dist/radius)/soft)));
                            }
                        }
                        last=end;
                    }
                }
                publish(result);
                continue;
            }
            const double strength=num("strength");
            unsigned seed=unsigned(int(num("seed")));
            double scale=std::max(1.,num("scale")), warp=std::clamp(num("warp"),-4096.,4096.);
            int layers=std::clamp(int(num("octaves")),1,10);
            double radius=std::max(.0001,num("radius")), cx=num("centerX"), cz=num("centerZ");
            double steps=std::clamp(num("steps"),1.,256.), softness=std::clamp(num("softness"),.001,1.);
            double av=num("a"),bv=num("b"),tv=num("t"),def=num("value"),lo=num("min"),hi=num("max");
            double exponent=std::clamp(num("exponent"),.01,100.), feather=std::max(.0001,num("feather"));
            auto sample=[&](int x,int z){return v?double((*v)[std::clamp(z,0,h-1)*w+std::clamp(x,0,w-1)]):def;};
            const double amp=num("amplitude");
            const bool isSource=op=="grayscale",isFractal=op=="fractal",isRidge=op=="ridge";
            const bool isPerlin=op=="perlin", isIsolate=op=="isolate";
            const double rx=std::max(.0001,num("radiusX")),rz=std::max(.0001,num("radiusZ"));
            const double fadeWidth=std::clamp(num("feather"),0.,1.);
            const bool isRadial=op=="radial",isDivide=op=="divide",isDisplace=op=="displace";
            const bool isInvert=op=="invert",isTerrace=op=="terrace",isBlur=op=="blur";
            const bool isSubtract=op=="subtract",isMultiply=op=="multiply",isMix=op=="mix",isCurve=op=="curve";
            const bool exactSource=isSource && source && source->width==w && source->depth==h;
            const bool isSlope=op=="slope",isAltitude=op=="altitude",isFootprint=op=="footprint";
            const bool isCombine=op=="combine",isLevels=op=="levels";
            const bool extend=num("extend")!=0,linear=num("linear")!=0,rawGradient=num("rawGradient")!=0;
            const int blendMode=std::clamp(int(num("mode")),0,7);
            const double blendWidth=std::clamp(num("softness"),0.,1.), inset=num("inset");
            const double mixAmount=std::clamp(strength,0.,1.),direction=num("direction")*.01745329252;
            const double dirX=std::cos(direction),dirZ=std::sin(direction);
            const double distance=std::clamp(num("distance"),-4096.,4096.);
            const double inMin=num("inMin"),inSpan=num("inMax")-inMin,outMin=num("outMin"),outMax=num("outMax");
            const double gainFactor=isPerlin?terrain::unit(num("persistence")):.51;
            const double frequencyFactor=isPerlin?std::clamp(num("lacunarity"),1.,3.5):2.07;
            const double midpoint=num("midpoint");
            if (isPerlin && !warp && amp==1 && midpoint==.5 && int64_t(w)*h >= 65536) {
                bool ok = true;
                const int strip = std::max(1,1048576/w);
                for (int z=0;z<h && ok;z+=strip) {
                    if (stop.load()) return false;
                    ok = computePerlin({0,z,w,std::min(strip,h-z),512.f/std::max(1,w-1),
                        512.f/std::max(1,h-1),float(1/scale),float(frequencyFactor),float(gainFactor),seed,uint32_t(layers)},
                        result->data()+size_t(z)*w);
                }
                if (ok) {
                    if (mask && v)
                        for (size_t k=0;k<result->size();++k)
                            (*result)[k]=std::lerp((*v)[k],(*result)[k],std::clamp((*mask)[k],0.f,1.f));
                    publish(result);
                    continue;
                }
            }
            // Each row writes a disjoint slice. Sample neighbouring rows from the
            // full upstream field, including across project chunk boundaries.
            bands(w,h,[&](int first,int end) {
              for(int z=first;z<end;++z) {
                if(stop.load())return;
                for (int x=0;x<w;++x) {
                    int k=z*w+x;
                    double u=double(x)/std::max(1,w-1), q=double(z)/std::max(1,h-1);
                    double X=u*512, Z=q*512, r=v?(*v)[k]:def, A=a?(*a)[k]:av,B=b?(*b)[k]:bv;
                    if(isSource) r=exactSource?source->values[k]/65535.:(source?source->sample(u,q):0);
                    else if(isIsolate) {
                        const double du=(u-cx)/rx, dv=(q-cz)/rz;
                        const double dist=std::sqrt(du*du+dv*dv);
                        r=(v ? r : 1.) * (fadeWidth>0 ? smooth((1.-dist)/fadeWidth) : double(dist<=1.));
                    }
                    else if(isFootprint) r=smooth((std::min({u,1-u,q,1-q})-inset)/feather);
                    else if(isSlope && rawGradient) {
                        r=std::hypot(sample(x+1,z)-sample(x-1,z),sample(x,z+1)-sample(x,z-1))*.5*amp;
                    } else if(isAltitude && linear) {
                        r=std::clamp(std::min(r-lo,hi-r)/feather,0.,1.);
                    } else if(isSlope || isAltitude) {
                        if(isSlope) {
                            // Derivatives in local normalized coordinates, not pixels.
                            const double dx=(sample(x+1,z)-sample(x-1,z))*(w-1)/(x==0||x==w-1?1.:2.);
                            const double dz=(sample(x,z+1)-sample(x,z-1))*(h-1)/(z==0||z==h-1?1.:2.);
                            r=std::atan(std::sqrt(dx*dx+dz*dz)*std::max(0.,amp))*.63661977236758134;
                        }
                        const double lower=lo<=0?1.:smooth((r-lo)/feather+.5);
                        const double upper=hi>=1?1.:smooth((hi-r)/feather+.5);
                        r=lo>hi?0.:lower*upper;
                    } else if(isCombine) {
                        double blended=B;
                        switch(blendMode) {
                        case 0: case 1: {
                            const double d=std::max(0.,blendWidth-std::abs(A-B));
                            const double rounding=blendWidth>0?d*d/(4*blendWidth):0.;
                            blended=blendMode==0?std::max(A,B)+rounding:std::min(A,B)-rounding;
                            break;
                        }
                        case 2: blended=A+B; break;
                        case 3: blended=A-B; break;
                        case 4: blended=A*B; break;
                        case 5: blended=1-(1-A)*(1-B); break;
                        case 6: blended=A+B-.5; break;
                        }
                        r=std::lerp(A,blended,mixAmount*(mask?std::clamp(double((*mask)[k]),0.,1.):1.));
                    }
                    else if (isFractal || isRidge || isPerlin) {
                        double dx=X+warp*(noise(X/94,Z/94,seed+9)-.5)*2;
                        double dz=Z+warp*(noise(X/94,Z/94,seed+11)-.5)*2;
                        double gain=1,total=0,f=1/scale,prev=1;
                        r=0;
                        for (int i=0;i<layers;++i) {
                            double y=isPerlin?perlin2D(dx*f,dz*f,seed+i*7919u):noise(dx*f,dz*f,seed+i*7919u);
                            if (isRidge) {
                                y=1-std::abs(2*y-1);
                                y=y*y*prev;
                                prev=std::clamp(y*2.2,.25,1.);
                            }
                            r+=gain*y; total+=gain; gain*=gainFactor; f*=frequencyFactor;
                        }
                        r/=total;
                        if(isPerlin && (amp!=1||midpoint!=.5))r=midpoint+(r-.5)*amp;
                    } else if (isRadial) r=1-smooth(std::hypot(u-cx,q-cz)/radius);
                    else if (isDivide) {
                        double d=u-cx+warp/512*(noise(0,Z/140,seed)*2-1+.25*(noise(1,Z/42,seed)-.5));
                        r=smooth(.5+d/feather);
                    } else if (isDisplace && guide) {
                        double offset=(std::clamp(double((*guide)[k]),0.,1.)-.5)*distance/256.;
                        double px=x+offset*w*dirX, pz=z+offset*h*dirZ;
                        int i=int(std::floor(px)),j=int(std::floor(pz));
                        r=std::lerp(std::lerp(sample(i,j),sample(i+1,j),px-i),
                                    std::lerp(sample(i,j+1),sample(i+1,j+1),px-i),pz-j);
                    }
                    else if (isInvert) r=1-r;
                    else if (isTerrace) {
                        double level=std::floor(r*steps);
                        r=(level+smooth((r*steps-level-.5)/softness+.5))/steps;
                    }
                    else if (isBlur) {
                        int d=std::clamp(int(radius),1,8);
                        r=0;
                        for(int i=-d;i<=d;++i) r+=sample(x+i,z)+sample(x,z+i);
                        r/=2*(2*d+1);
                    }
                    else if (isSubtract) r=A-B;
                    else if (isMultiply) r=A*B;
                    else if (isMix) r=std::lerp(A,B,std::clamp(t?double((*t)[k]):tv,0.,1.));
                    else if (isCurve) r=std::pow(std::clamp(r,0.,1.),exponent);
                    else if (isLevels) {
                        const double factor=std::abs(inSpan)<1e-9?0.:(r-inMin)/inSpan;
                        r=std::lerp(outMin,outMax,extend?factor:std::clamp(factor,0.,1.));
                    }
                    if(mask && v) r=std::lerp(double((*v)[k]),r,std::clamp(double((*mask)[k]),0.,1.));
                    (*result)[k]=float(std::clamp(r,-1e8,1e8));
                }
              }
            });
            if(stop.load())return false;
            publish(result);
        }
        if(stop.load()||!fields.contains(target))return false;
        if(build) {
            QSet<const Field*> live;
            for(const auto &f:std::as_const(fields))live.insert(f.get());
            if(bytes*live.size()+bytes/2*fields.size()>budget)return fail("输出通道超过地形内存预算，请减少通道或降低分辨率");
        }
        return true;
    }
    Image image(const QString &id,bool depth=false) const {
        auto field=fields.value(id);
        if (!field || stop.load()) return {};
        auto result=std::make_shared<HeightmapData>();
        result->width=w; result->depth=h;
        result->values.resize(field->size());
        bands(w,h,[&](int first,int end) {
            for(int z=first;z<end;++z) {
                if(stop.load())return;
                for(int k=z*w;k<(z+1)*w;++k)
                    result->values[k]=uint16_t(std::clamp(double((*field)[k])*(depth?1024.:65535.),0.,65535.)+.5);
            }
        });
        if(stop.load())return {};
        result->buildBounds();
        return result;
    }
};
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
    static const QSet<QString> retired{"valley","river","crest","basin","deposit",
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
            if(retired.contains(op))return true;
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
    int w=i.image?i.image->width:512,h=i.image?i.image->depth:512;
    if(edge>0) {
        double scale=double(std::clamp(edge,2,MaxHeightmapEdge))/std::max(w,h);
        w=std::max(1,int(std::round(w*scale)));h=std::max(1,int(std::round(h*scale)));
    }
    Raster r{source,w,h,stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    if(progress)progress(1,QString("准备 %1 × %2 高度与通道").arg(w).arg(h));
    if (!r.prepare(g)) {error=r.error;return false;}
    if(memoryLimit)r.budget=std::min(memoryLimit,r.budget);
    r.progress=progress;
    r.audit=audit;
    bool extra=false;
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
        const auto outputs=1+!r.region.isEmpty()+!r.coverage.isEmpty()+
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
    auto snowDepth=r.image(r.channels[5],true);
    auto snowCover=r.image(r.channels[6]);
    if(source && image && *source==*image) image=source;
    if(stop.load() || !image)return false;
    i.snowDepth=std::move(snowDepth);
    i.snowCover=std::move(snowCover);
    i.channels=std::move(channels);
    i.recipe=g;
    i.draft={};
    i.original=source;
    i.image=image; i.region=region; i.coverage=coverage;
    return true;
}
Image previewHeight(const TerrainInstance &i,const QJsonObject &g,const QString &node,
                    double split,const std::atomic_bool &stop,int edge,int sea) {
    edge=std::clamp(edge,32,512);
    Raster r{i.original?i.original:i.image,edge,edge,stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    if(!r.prepare(g)) return {};
    const auto target=node.isEmpty()?r.height:node;
    if(!r.nodes.contains(target)) return {};
    const auto compare=split>=0?r.inputs.value(target).value("value"):QString();
    if(!r.run(target,compare) || stop.load()) return {};
    if(!compare.isEmpty()) {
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
    const int w=i.image->width,h=i.image->depth;
    if(qint64(w)*h>67108864) {error="位图导出最多支持 8192² 像素";return {};}
    Raster r{i.original?i.original:i.image,w,h,stop,i.low+i.y,i.high+i.y,sea};
    r.setScale(i);
    if(!r.prepare(graph)){error=r.error;return {};}
    auto id=node.isEmpty()?r.height:node;
    const auto n=r.nodes.value(id);
    if(mode!=2 && (n.isEmpty() || !r.run(id))) {error=r.error;return {};}
    const bool color=mode==0&&terrain::isRgb(n.value("type").toString(),n.value("parameters").toObject());
    QImage result(w,h,color||mode==2?QImage::Format_RGB32:QImage::Format_Grayscale16);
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
            } else if(color) reinterpret_cast<QRgb*>(line)[x]=terrain::rgb((*field)[k]);
            else reinterpret_cast<quint16*>(line)[x]=quint16(terrain::unit((*field)[k])*65535+.5);
        }
    }
    return result;
}
QString terrainPreview(const TerrainInstance &i,const QString &id,const std::atomic_bool &stop,int sea) {
    Raster r{i.original?i.original:i.image,192,192,stop,i.low+i.y,i.high+i.y,sea};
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
std::array<double,9> terrainChannelsAt(const std::vector<TerrainInstance> &instances,int x,int z,const QString &source) {
    std::array<double,9> values{};
    for(auto &i:instances) {
        if(i.libraryOnly || !i.enabled || (!source.isEmpty() && i.id!=source))continue;
        double y,u,v,alpha;
        if(i.surface(x,z,y,u,v,alpha) && alpha>0) {
            for(size_t k=0;k<i.channels.size();++k)
                if(i.channels[k])values[k]=std::lerp(values[k],i.channels[k]->sample(u,v),alpha);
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
        if (i.libraryOnly || !i.region || (!source.isEmpty() && i.id!=source)) continue;
        double y,u,v,alpha;
        if (i.surface(x,z,y,u,v,alpha)) result=std::lerp(result,i.region->sample(u,v),alpha);
    }
    return result;
}
} // namespace wb
