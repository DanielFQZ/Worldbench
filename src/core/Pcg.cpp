#include "StructureModel.h"
#include "NbtPayload.h"
#include "World.h"
#include "WorldCreation.h"
#include "Perlin.h"
#include "SurfaceColorOps.h"
#include "BlockPalette.h"
#include <QColor>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
namespace wb {
namespace {
struct NodeSpec {
    const char *type;
    const char *name;
    const char *ports;
    QJsonObject defaults;
};
const std::vector<NodeSpec> specs{
    {"constant", "常量", "", {{"value", 1.0}}},
    {"parameter", "暴露参数", "", {{"name", "density"}, {"default", 0.5}}},
    {"input", "子图输入", "", {}},
    {"subgraph", "子图", "value", {{"value", 1}, {"graph", QJsonObject{}}}},
    {"world_x", "世界 X", "", {}},
    {"world_z", "世界 Z", "", {}},
    {"local_x", "局部 X", "", {}},
    {"local_z", "局部 Z", "", {}},
    {"world_height", "最终高度", "", {}},
    {"base_height", "生成前高度", "", {}},
    {"community","植被群落斑块","",{{"scale",90},{"seed",27},{"threshold",.43},{"feather",.15}}},
    {"wetness","地形 · 湿度","",{}},
    {"erosion","地形 · 侵蚀量","",{}},
    {"sediment","地形 · 沉积量","",{}},
    {"rockiness","地形 · 裸岩","",{}},
    {"riverbank","地形 · 河岸权重","",{}},
    {"snow_depth","地形 · 雪厚（格）","",{}},
    {"snow_cover","地形 · 积雪覆盖率","",{}},
    {"has_snow_depth","地形 · 有雪厚数据","",{}},
    {"has_snow_cover","地形 · 有积雪覆盖数据","",{}},
    {"grass_weight","地形 · 草地权重","",{}},
    {"scree_weight","地形 · 碎石权重","",{}},
    {"rock_weight","地形 · 岩石权重","",{}},
    {"wear_mask","地形 · 冲刷蒙版","",{}},
    {"deposit_mask","地形 · 沉积蒙版","",{}},
    {"talus_mask","地形 · 碎石覆盖","",{}},
    {"named_mask","地形 · 命名蒙版","",{{"maskName","Mask 1"}}},
    {"scene_color","实例与场景底色","",{}},
    {"has_color","有底色","",{}},
    {"contribution","地形覆盖","",{}},
    {"scene_quick","快速地表材质","value,a,b,t",{{"low","#789151"},{"middle","#aba077"},{"high","#776e67"}}},
    {"color_ramp","多色渐变","value",{{"stops",QJsonArray{QJsonArray{0,0x405336},QJsonArray{.5,0x998355},QJsonArray{1,0xddd9c9}}}}},
    {"color_layers","颜色图层","a,b,t",{{"t",.5},{"mode",0}}},
    {"select_color","选色","value",{{"target","#779151"},{"tolerance",.2}}},
    {"rgb_split","拆分颜色","value",{{"channel",0}}},
    {"rgb_join","合并颜色","a,b,t",{{"a",0},{"b",0},{"t",0}}},
    {"color_blocks","颜色转方块","value,t",{{"naturalOnly",true},{"blend",.18},{"patchSize",6},{"seed",37},
        {"paletteGroup",0},{"habitatRule",-1},{"metric",0},{"landformAware",false},{"smoothRadius",0},{"preserveSlope",32},
        {"preserveManual",true},{"candidates",QJsonArray{}}}},
    {"scene_convexity","场景 · 凸度","",{}},
    {"scene_roughness","场景 · 粗糙度","",{}},
    {"scene_drainage","场景 · 邻域汇流","",{}},
    {"scene_wetness","场景 · 湿度","",{}},
    {"road_mask","道路","",{}},
    {"shoulder_mask","路肩","",{}},
    {"bridge_mask","桥面","",{}},
    {"tunnel_mask","隧道","",{}},
    {"foundation_mask","建筑地基","",{}},
    {"edit_mask","升降与平整","",{}},
    {"river_bed","河床","",{}},
    {"water_surface","水面","",{}},
    {"shore_distance","岸距（格）","",{}},
    {"final_weight","地表最终权重","",{}},
    {"excluded","排除植被","",{}},
    {"region", "地形区域权重", "", {}},
    {"invert", "反相", "value", {{"value",0}}},
    {"subtract", "相减", "a,b", {{"a",1},{"b",0}}},
    {"snowline", "雪线蒙版", "", {{"altitude",128},{"feather",18},{"maxSlope",55},{"warp",10},{"windDirection",0},{"windDrift",0},{"lee",0.25}}},
    {"cliff", "陡坡裸岩", "", {{"minSlope",28},{"feather",18}}},
    {"meadow", "谷地植被", "", {{"min",63},{"max",118},{"feather",12},{"maxSlope",36}}},
    {"slope", "坡度（度）", "", {}},
    {"normal_y", "法线 Y", "", {}},
    {"mask", "范围 / 贡献蒙版", "", {}},
    {"seed", "实例种子", "", {}},
    {"perlin", "柏林噪波", "", {{"scale", 64.0}, {"octaves", 4}, {"seed", 42}, {"amplitude", 1.0}, {"offset", 0.0}}},
    {"noise", "分形噪声", "", {{"scale", 32.0}, {"octaves", 3}, {"amplitude", 1.0}, {"offset", 0.0}}},
    {"paint_mask", "手绘圆盘蒙版", "", {{"radius", 8.0}, {"points", QJsonArray{}}}},
    {"add", "相加", "a,b", {{"a", 0}, {"b", 0}}},
    {"multiply", "相乘", "a,b", {{"a", 1}, {"b", 1}}},
    {"min", "较小", "a,b", {}},
    {"max", "较大", "a,b", {}},
    {"mix", "混合", "a,b,t", {{"a", 0}, {"b", 1}, {"t", 0.5}}},
    {"compare", "大于阈值", "value", {{"threshold", 0.5}}},
    {"range", "区间 / 过渡", "value", {{"min", 0}, {"max", 90}, {"feather", 5}}},
    {"remap", "重映射", "value", {{"inMin", 0}, {"inMax", 100}, {"outMin", 0}, {"outMax", 1}}},
    {"curve", "幂曲线", "value", {{"exponent", 2}}},
    {"clamp", "限制", "value", {{"min", 0}, {"max", 1}}},
    {"output_surface",
     "地表输出",
     "value,t,b",
     {{"value", 1},
      {"threshold", 0.5},
      {"probability", false},
      {"snowLayers", false},
      {"block", "minecraft:stone"},
      {"under", "minecraft:dirt"},
      {"depth", 3},
      {"baseWeight", 0.0},
      {"patchSize", 0.0},
      {"seed", 0},
      {"alternatives", QJsonArray{}}}},
    {"output_scatter",
     "植被 / 结构输出",
     "value,t",
     {{"value", 1},
      {"density", 0.5},
      {"spacing", 12},
      {"jitter", .5},
      {"seed", 0},
      {"patchSize", 0.0},
      {"patchStrength", .75},
      {"assetId", ""},
      {"assets", QJsonArray{}},
      {"rotation", true},
      {"minScale", 1},
      {"maxScale", 1},
      {"embed", 0}}}};
const NodeSpec *spec(const QString &type) {
    for (auto &s : specs)
        if (type == s.type)
            return &s;
    return nullptr;
}
bool validId(const QString &s) {
    static QRegularExpression re("^[A-Za-z0-9_.-]{1,96}$");
    return re.match(s).hasMatch();
}
double hash(int64_t x, int64_t z, uint32_t seed) {
    uint64_t n = uint64_t(x) * 0x9e3779b185ebca87ull ^ uint64_t(z) * 0xc2b2ae3d27d4eb4full ^ seed;
    n ^= n >> 30;
    n *= 0xbf58476d1ce4e5b9ull;
    n ^= n >> 27;
    n *= 0x94d049bb133111ebull;
    n ^= n >> 31;
    return (n >> 11) * 0x1.0p-53;
}
double noise(double x, double z, uint32_t seed) {
    auto ix = int64_t(std::floor(x)), iz = int64_t(std::floor(z));
    double u = x - ix, v = z - iz;
    u = u * u * (3 - 2 * u);
    v = v * v * (3 - 2 * v);
    return std::lerp(std::lerp(hash(ix, iz, seed), hash(ix + 1, iz, seed), u),
                     std::lerp(hash(ix, iz + 1, seed), hash(ix + 1, iz + 1, seed), u), v);
}
} // namespace
static const QStringList sceneFeatures{"scene_convexity","scene_roughness","scene_drainage","scene_wetness",
    "road_mask","shoulder_mask","bridge_mask","tunnel_mask","foundation_mask","edit_mask","river_bed","water_surface",
    "shore_distance","final_weight","excluded"};
static bool colorOutput(const QString &type) {
    return type=="scene_color" || type=="scene_quick" || type=="color_ramp" ||
           type=="color_layers" || type=="rgb_join" || type=="color_blocks";
}
static bool colorInput(const QString &type,const QString &socket) {
    return (type=="color_layers" && (socket=="a" || socket=="b")) ||
           (socket=="value" && (type=="select_color" || type=="rgb_split" || type=="color_blocks"));
}
QJsonArray pcgNodeCatalog() {
    QJsonArray a;
    for (auto &s : specs) {
        QJsonArray ports;
        for (auto &p : QString(s.ports).split(',', Qt::SkipEmptyParts))
            ports.append(p);
        const QString type=s.type;
        const auto category=[&]() -> QString {
            if(colorOutput(type) || type=="select_color" || type=="rgb_split") return "颜色";
            if(sceneFeatures.contains(type)) return "选区";
            if(type.startsWith("output_")) return "输出";
            if(QStringList{"constant","parameter","input","subgraph","seed"}.contains(type)) return "输入";
            if(QStringList{"world_x","world_z","local_x","local_z","world_height","base_height","slope","normal_y"}.contains(type)) return "空间";
            if(QStringList{"wetness","erosion","sediment","rockiness","riverbank","snow_depth","snow_cover","has_snow_depth","has_snow_cover","grass_weight","scree_weight","rock_weight","wear_mask","deposit_mask","talus_mask","named_mask","region"}.contains(type)) return "地形";
            if(QStringList{"community","noise","perlin"}.contains(type)) return "噪声";
            if(QStringList{"mask","paint_mask","snowline","cliff","meadow","range","compare"}.contains(type)) return "选区";
            return "运算";
        }();
        a.append(QJsonObject{{"type", s.type},{"category",category},
                             {"description",type=="snowline"?"风向为来风方向，0° 从西吹来，90° 从北吹来。风积深度控制迎风坡雪线向下延伸的格数，背风系数控制另一侧。0 格保持原雪线。":
                                type=="output_surface"?"T 按累计权重选择方块，B 控制层厚比例。未接 T 时，斑块大小控制混色范围。":
                                type=="output_scatter"?"T 按累计权重选择资产。抖动为 0 时位于格心，为 1 时覆盖整格。斑块大小以世界格为单位，0 关闭聚集。":
                                type=="perlin"?"使用世界坐标生成连续的梯度噪波，适合打散材质边界或控制植被密度。":""},
                             {"name", s.name},
                             {"inputs", ports},
                             {"output", "value"},
                             {"valueType", type=="color_blocks"?"blocks":colorOutput(type)?"color":"scalar"},
                             {"outputTypes",QJsonArray{colorOutput(type)?"color":"scalar"}},
                             {"parameters", s.defaults}});
        if(type=="color_blocks") {
            QJsonArray groups;
            for(int j=0;j<=lastPaletteGroup;++j)groups.append(paletteEntries({{"paletteGroup",j}}));
            auto item=a.last().toObject();
            item["palettes"]=groups;
            item["labels"]=QJsonObject{{"blend","色样间混合比例"},{"patchSize","过渡斑块（格）"}};
            a.replace(a.size()-1,item);
        }
        if(type=="output_surface" || type=="output_scatter") {
            auto item=a.last().toObject();
            QJsonObject labels{{"patchSize","斑块大小（格）"},{"seed","随机种子"}};
            if(type=="output_surface")labels["baseWeight"]="基础方块权重";
            else {labels["jitter"]="格内抖动";labels["patchStrength"]="聚集强度";}
            item["labels"]=labels;
            a.replace(a.size()-1,item);
        }
    }
    return a;
}
static bool compileGraphDepth(const PcgGraph &g, PcgPlan &plan, QString &error, int depth) {
    error.clear();
    plan = {};
    auto fail = [&](QString e) {
        error = e;
        return false;
    };
    if (depth > 8)
        return fail("子图嵌套不能超过8层");
    if (!validId(g.id) || (g.version != 1 && g.version != 2) || g.nodes.size() > 256 ||
        g.connections.size() > 1024)
        return fail("PCG 图版本、ID或预算无效（最多256节点/1024连线）");
    if(std::any_of(g.nodes.begin(),g.nodes.end(),[](const auto &n){return n.type=="macro";})) {
        auto expanded=g.toJson();
        if(!expandMacros(expanded,false,error))return false;
        PcgGraph flat=g;
        flat.nodes.clear();flat.connections.clear();
        for(const QJsonValue v:expanded["nodes"].toArray())
            flat.nodes.push_back({v["id"].toString(),v["type"].toString(),v["parameters"].toObject()});
        for(const QJsonValue v:expanded["connections"].toArray())
            flat.connections.push_back({v["fromNode"].toString(),v["fromPort"].toString(),
                                        v["toNode"].toString(),v["toPort"].toString()});
        return compileGraphDepth(flat,plan,error,depth);
    }
    QHash<QString, int> ids;
    std::vector<std::vector<int>> incoming(g.nodes.size());
    for (int i = 0; i < int(g.nodes.size()); ++i) {
        auto &n = g.nodes[i];
        if (n.type=="named_mask" && n.parameters.contains("maskName") &&
            !validMaskName(n.parameters["maskName"].toString())) return fail("地形蒙版名称无效");
        if (!validId(n.id) || ids.contains(n.id) || !spec(n.type))
            return fail("未知节点类型或重复节点ID：" + n.id + " / " + n.type);
        if (g.version == 2 && ((g.surfaceMaterial && n.type == "output_scatter") ||
                               (!g.surfaceMaterial && n.type == "output_surface")))
            return fail("地表材质和实例 PCG 使用各自的输出节点");
        ids[n.id] = i;
        for (auto v : n.parameters)
            if (v.isDouble() && (!std::isfinite(v.toDouble()) || std::abs(v.toDouble()) > 1e9))
                return fail("节点参数不是有限数值");
        if(n.type=="color_ramp" && n.parameters.contains("stops")) {
            const auto stops=n.parameters["stops"].toArray();
            if(stops.size()<2 || stops.size()>16)return fail("渐变需要 2 到 16 个颜色点");
            double prev=-1;
            for(const auto &entry:stops) {
                auto pt=entry.toArray();
                const double x=pt.at(0).toDouble(-1);
                const int rgb=pt.at(1).toInt(-1);
                if(pt.size()!=2 || x<=prev || x>1 || x<0 || rgb<0 || rgb>0xffffff)
                    return fail("渐变颜色或位置无效");
                prev=x;
            }
        }
        if(n.type=="scene_quick" || n.type=="select_color")
            for(auto key:{"low","middle","high","target"})
                if(n.parameters.contains(key) && !QColor::isValidColorName(n.parameters[key].toString()))
                    return fail("无效颜色");
        if(n.type=="color_blocks") {
            const auto &p=n.parameters;
            auto integer=[&](const char *key,int max) {
                return !p.contains(key) || (p[key].toInt(-1)>=0 && p[key].toInt()<=max);
            };
            const int rule=p["habitatRule"].toInt(-1'000);
            if(p.contains("habitatRule") && rule!=-1 && rule!=0 && rule!=2 && rule!=4 && !terrainPalette(rule))
                return fail("地貌规则无效");
            if((p.contains("wpOrder") && !p["wpOrder"].isBool()) ||
               (p.contains("wpStrength") && (p["wpStrength"].toDouble(-1)<0 || p["wpStrength"].toDouble()>1)))
                return fail("色表顺序或平滑强度无效");
            if((p.contains("legacyNatural") && !p["legacyNatural"].isBool()) ||
               (p.contains("inheritedRule") && !p["inheritedRule"].isBool()) ||
               (p["inheritedRule"].toBool() && rule!=2 && rule!=4 && !terrainPalette(rule)))
                return fail("地貌规则无效");
            if(!integer("paletteGroup",lastPaletteGroup) || !integer("metric",2) || !integer("smoothRadius",3) ||
                (p.contains("landformAware") && !p["landformAware"].isBool()) ||
                (p.contains("preserveSlope") && (p["preserveSlope"].toDouble(-1)<0 || p["preserveSlope"].toDouble()>90)))
                return fail("方块候选组、距离算法或保边参数无效");
            for(auto key:{"blend","seed","patchSize"})
                if(p.contains(key) && !p[key].isDouble())return fail("方块映射参数需要数值");
            const auto custom=p["candidates"].toArray();
            if(p.contains("preserveManual") && !p["preserveManual"].isBool())
                return fail("保留手动映射需要布尔值");
            if(((p.contains("candidates") || p["paletteGroup"].toInt()==6) && !p["candidates"].isArray()) ||
               custom.size()>MaxMappingCandidates)return fail("自定义候选组应为至多 256 个色样的列表");
            QSet<QString> manualSamples;
            bool mapped=false,usable=false;
            for(const auto &entry:custom) {
                const auto row=entry.toObject();
                if(!row["block"].isString() || (row.contains("autoMapped") && !row["autoMapped"].isBool()))
                    return fail("色样需要方块名称和有效的自动映射标记");
                const auto name=row["block"].toString();
                const int color=row["color"].toInt(-1);
                if((name.isEmpty() || row.contains("color")) && (color<0 || color>0xffffff))
                    return fail("色样的目标色无效");
                const auto weight=row.value("weight");
                if(!weight.isUndefined() && (!weight.isDouble() || !std::isfinite(weight.toDouble()) ||
                   weight.toDouble()<0 || weight.toDouble()>1e9))
                    return fail("输出候选权重须为非负有限数值");
                const auto mix=row.value("mixture");
                const bool automatic=row["autoMapped"].toBool();
                if(name.isEmpty()) {
                    if(automatic || !mix.isUndefined() || row.contains("mixtureSize"))
                        return fail("待映射色样不能含有自动映射标记或混合材质");
                    continue;
                }
                BlockState state;
                if(!parseCreationBlock(name,state,error))return false;
                mapped=true;
                // Separate swatches can converge on one block during batch matching.
                // Detect duplicate manual rows independently of the automatic rows' order.
                if(!automatic && !p["wpOrder"].toBool()) {
                    const auto sampleKey=state.label()+"/"+QString::number(color);
                    if(manualSamples.contains(sampleKey))return fail("候选方块与代表色重复");
                    manualSamples.insert(sampleKey);
                }
                const bool naturalOnly=p["naturalOnly"].toBool(true) && !automatic;
                if(row.contains("mixtureSize") && (!mix.isArray() || row["mixtureSize"].toInt(-1)<0 ||
                   row["mixtureSize"].toInt()>65536))
                    return fail("混合材质的成片大小应为 0 至 65536 格的整数");
                if(!mix.isUndefined()) {
                    if(!mix.isArray() || mix.toArray().isEmpty() || mix.toArray().size()>32)
                        return fail("混合材质需要 1 至 32 个方块");
                    for(const auto part:mix.toArray()) {
                        auto component=part.toObject();
                        const auto id=component["block"].toString();
                        const double share=component["weight"].toDouble(-1);
                        BlockState member;
                        if(!parseCreationBlock(id,member,error))return false;
                        if(!(share>0 && share<=1e9) ||
                           (naturalOnly && !naturalSurface(id,legacyNaturalList(p),paletteRule(p))))
                            return fail("混合材质包含不允许的方块或权重");
                    }
                }
                if(weight.toDouble(1)>0 && (!naturalOnly ||
                   naturalSurface(name,legacyNaturalList(p),paletteRule(p))))usable=true;
            }
            if(p["paletteGroup"].toInt()==6 && mapped && !usable)return fail("当前候选组中没有可用的自然方块");
        }
        if(n.type=="color_blocks" && ((n.parameters.contains("naturalOnly") && !n.parameters["naturalOnly"].isBool()) ||
           n.parameters["blend"].toDouble()<0 || n.parameters["blend"].toDouble()>1 ||
           n.parameters["patchSize"].toDouble()<0 || n.parameters["patchSize"].toDouble()>65536))
            return fail("方块混色或斑块大小超出范围");
        if(n.type=="output_surface" || n.type=="output_scatter") {
            const auto &p=n.parameters;
            auto within=[&](const char *key,double lo,double hi) {
                return !p.contains(key) || (p[key].isDouble()&&p[key].toDouble()>=lo&&p[key].toDouble()<=hi);
            };
            if(!within("patchSize",0,65536) || (p.contains("seed") && !p["seed"].isDouble()) ||
               (n.type=="output_surface" && (!within("baseWeight",0,1e9) ||
                   (p.contains("snowLayers")&&!p["snowLayers"].isBool()))) ||
               (n.type=="output_scatter" && (!within("jitter",0,1)||!within("patchStrength",0,1))))
                return fail("输出权重、斑块大小、抖动或种子超出范围");
            for(auto entry:p[n.type=="output_surface"?"alternatives":"assets"].toArray()) {
                const auto weight=entry.toObject().value("weight");
                if(!weight.isUndefined() && (!weight.isDouble() || !std::isfinite(weight.toDouble()) ||
                    weight.toDouble()<0 || weight.toDouble()>1e9))return fail("输出候选权重须为非负有限数值");
            }
        }
    }
    QSet<QString> sockets;
    for (int i = 0; i < int(g.connections.size()); ++i) {
        auto &c = g.connections[i];
        if (!ids.contains(c.fromNode) || !ids.contains(c.toNode) || c.fromPort != "value")
            return fail("连线引用不存在的节点或输出端口");
        auto &n = g.nodes[ids[c.toNode]];
        if (!QString(spec(n.type)->ports).split(',').contains(c.toPort) ||
            sockets.contains(c.toNode + ":" + c.toPort))
            return fail("输入端口无效或已有连线");
        if (g.nodes[ids[c.fromNode]].type.startsWith("output_"))
            return fail("输出节点不能作为上游输入");
        const auto &src=g.nodes[ids[c.fromNode]].type;
        if(src=="color_blocks" ? (n.type!="output_surface" || c.toPort!="t")
                              : colorOutput(src)!=colorInput(n.type,c.toPort))
            return fail("颜色、标量和方块映射端口不匹配。颜色转方块请连接地表输出的选材端口");
        sockets.insert(c.toNode + ":" + c.toPort);
        incoming[ids[c.toNode]].push_back(i);
    }
    std::vector<int> mark(g.nodes.size()), mapped(g.nodes.size(), -1);
    std::function<bool(int)> visit = [&](int i) {
        if (mark[i] == 2)
            return true;
        if (mark[i] == 1)
            return fail("PCG 图包含循环");
        mark[i] = 1;
        PcgInstruction ins;
        ins.id = g.nodes[i].id;
        ins.type = g.nodes[i].type;
        ins.parameters = spec(ins.type)->defaults;
        for (auto it = g.nodes[i].parameters.begin(); it != g.nodes[i].parameters.end(); ++it)
            ins.parameters[it.key()] = it.value();
        for (int ci : incoming[i]) {
            auto &c = g.connections[ci];
            int from = ids[c.fromNode];
            if (!visit(from))
                return false;
            int *slot = c.toPort == "a"   ? &ins.a
                        : c.toPort == "b" ? &ins.b
                        : c.toPort == "t" ? &ins.t
                                          : &ins.value;
            *slot = mapped[from];
        }
        if (ins.type == "subgraph" && !ins.parameters["graph"].toObject().isEmpty()) {
            auto json = ins.parameters["graph"].toObject();
            PcgGraph child;
            child.id = json["id"].toString("embedded");
            child.version = json["version"].toInt(1);
            for (auto v : json["nodes"].toArray()) {
                auto n = v.toObject();
                if (n["type"].toString().startsWith("output_"))
                    return fail("子图应输出字段，不能包含地表或散布输出节点");
                child.nodes.push_back({n["id"].toString(), n["type"].toString(), n["parameters"].toObject()});
            }
            for (auto v : json["connections"].toArray()) {
                auto c = v.toObject();
                child.connections.push_back({c["fromNode"].toString(), c["fromPort"].toString(),
                                             c["toNode"].toString(), c["toPort"].toString()});
            }
            auto nested = std::make_shared<PcgPlan>();
            if (!compileGraphDepth(child, *nested, error, depth + 1))
                return false;
            ins.subgraph = nested;
        }
        mapped[i] = int(plan.instructions.size());
        if (ins.type.startsWith("output_"))
            plan.output = mapped[i];
        plan.instructions.push_back(std::move(ins));
        mark[i] = 2;
        return true;
    };
    for (int i = 0; i < int(g.nodes.size()); ++i)
        if (!visit(i))
            return false;
    // Fold constant-only expression chains once, preserving node IDs and ports.
    const QSet<QString> operators{"add",     "multiply", "min",   "max",   "mix",
                                  "compare", "range",    "remap", "curve", "clamp"};
    for (size_t i = 0; i < plan.instructions.size(); ++i) {
        auto &n = plan.instructions[i];
        if (!operators.contains(n.type))
            continue;
        bool constant = true;
        for (int k : {n.a, n.b, n.t, n.value})
            if (k >= 0 && plan.instructions[k].type != "constant")
                constant = false;
        if (constant) {
            PcgPlan single;
            auto copy = n;
            auto replace = [&](int &slot, const char *name) {
                if (slot >= 0) {
                    copy.parameters[name] = plan.instructions[slot].parameters["value"];
                    slot = -1;
                }
            };
            replace(copy.a, "a");
            replace(copy.b, "b");
            replace(copy.t, "t");
            replace(copy.value, "value");
            copy.decode();
            single.instructions.push_back(copy);
            double value = single.evaluate({});
            n.type = "constant";
            n.parameters = {{"value", value}};
            n.a = n.b = n.t = n.value = -1;
        }
    }
    for (auto &instruction : plan.instructions) instruction.decode();
    return true; // Incomplete graphs are editable; unconnected outputs use visible defaults.
}
bool compileGraph(const PcgGraph &g, PcgPlan &p, QString &e) {
    return compileGraphDepth(g, p, e, 0);
}
void PcgInstruction::decode() {
    static const QHash<QString, Op> types{
        {"parameter", Op::Parameter},
        {"input", Op::Input},
        {"subgraph", Op::Subgraph},
        {"constant", Op::Constant},
        {"world_x", Op::WorldX},
        {"world_z", Op::WorldZ},
        {"local_x", Op::LocalX},
        {"local_z", Op::LocalZ},
        {"world_height", Op::WorldHeight},
        {"base_height", Op::BaseHeight},
        {"community", Op::Community},
        {"wetness", Op::Wetness},
        {"erosion", Op::Erosion},
        {"sediment", Op::Sediment},
        {"rockiness", Op::Rockiness},
        {"riverbank", Op::Riverbank},
        {"snow_depth",Op::SnowDepth},{"snow_cover",Op::SnowCover},
        {"has_snow_depth",Op::HasSnowDepth},{"has_snow_cover",Op::HasSnowCover},
        {"grass_weight",Op::GrassWeight},
        {"scree_weight",Op::ScreeWeight},
        {"rock_weight",Op::RockWeight},
        {"wear_mask",Op::WearMask},
        {"deposit_mask",Op::DepositMask},
        {"talus_mask",Op::TalusMask},{"named_mask",Op::NamedMask},
        {"region", Op::Region},
        {"invert", Op::Invert},
        {"subtract", Op::Subtract},
        {"snowline", Op::Snowline},
        {"cliff", Op::Cliff},
        {"meadow", Op::Meadow},
        {"slope", Op::Slope},
        {"normal_y", Op::NormalY},
        {"mask", Op::Mask},
        {"seed", Op::Seed},
        {"noise", Op::Noise},
        {"perlin", Op::Perlin},
        {"paint_mask", Op::PaintMask},
        {"add", Op::Add},
        {"multiply", Op::Multiply},
        {"min", Op::Min},
        {"max", Op::Max},
        {"mix", Op::Mix},
        {"compare", Op::Compare},
        {"range", Op::Range},
        {"remap", Op::Remap},
        {"curve", Op::Curve},
        {"clamp", Op::Clamp}
    };
    static const QHash<QString,Op> colorTypes{{"scene_color",Op::SceneColor},{"has_color",Op::HasColor},
        {"contribution",Op::Coverage},{"scene_quick",Op::SceneQuick},{"color_ramp",Op::Gradient},
        {"color_layers",Op::BlendColor},{"select_color",Op::SelectColor},{"rgb_split",Op::SplitColor},
        {"rgb_join",Op::CombineColor},{"color_blocks",Op::ColorBlocks}};
    op = types.value(type,colorTypes.value(type,Op::Output));
    if(sceneFeatures.contains(type))op=Op::SceneFeature;
    auto p = [&](const char *key, double fallback = 0.) { return parameters.value(key).toDouble(fallback); };
    aDefault = p("a");
    bDefault = p("b");
    valueDefault = p("value", 1);
    switch (op) {
    case Op::ColorBlocks:
        if(parameters["paletteGroup"].toInt()==6) {
            // Filter only the compiled copy. The authoring graph (including a
            // portable snapshot) must retain every pending row in its position.
            const auto entries=parameters["candidates"].toArray();
            QJsonArray mapped;
            for(const auto &row:entries)if(!row.toObject()["block"].toString().isEmpty())mapped.append(row);
            if(entries.size()!=mapped.size())parameters["candidates"]=mapped;
            args[0]=mapped.isEmpty();
        }
        break;
    case Op::SceneFeature:args[0]=double(sceneFeatures.indexOf(type));break;
    case Op::SceneQuick:
        tones={QColor(parameters["low"].toString()).rgb(),QColor(parameters["middle"].toString()).rgb(),QColor(parameters["high"].toString()).rgb()};
        break;
    case Op::SelectColor:
        tones[0]=QColor(parameters["target"].toString()).rgb();
        args[0]=std::max(.001,p("tolerance",.2));break;
    case Op::Gradient:
        for(const auto &entry:parameters["stops"].toArray()) {
            const auto pt=entry.toArray();
            ramp.push_back(unsigned(pt.at(1).toInt())|0xff000000u);
            points.push_back({pt.at(0).toDouble(),0});
        }
        break;
    case Op::BlendColor:
    case Op::CombineColor:args[0]=p("t");args[1]=p("mode");break;
    case Op::SplitColor:args[0]=p("channel");break;
    case Op::NamedMask: parameterName=parameters["maskName"].toString(); break;
    case Op::Parameter:
        parameterName = parameters.value("name").toString();
        args[0] = p("default", .5);
        break;
    case Op::Community:
        args = {std::max(1.,p("scale",90)), double(parameters.value("seed").toInt(27)),
                p("threshold",.43), std::max(.001,p("feather",.15))};
        break;
    case Op::Cliff: args = {p("minSlope"), std::max(.01,p("feather"))}; break;
    case Op::Snowline:
    case Op::Meadow:
        args = {p("maxSlope"), std::max(.01,p("feather")), p("min"), p("max"), p("altitude")};
        if (op == Op::Snowline) {
            args[2] = p("warp");
            const double angle = std::remainder(p("windDirection"),360.) * 3.141592653589793 / 180.;
            const double drift = std::clamp(p("windDrift"),0.,384.);
            args[5] = std::cos(angle)*drift;
            args[6] = std::sin(angle)*drift;
            args[7] = std::clamp(p("lee",.25),0.,1.);
        }
        break;
    case Op::Perlin:
    case Op::Noise:
        args = {std::max(.01,p("scale",32)), double(std::clamp(int(p("octaves",3)),1,8)),
                p("amplitude",1), p("offset"), p("seed",42)};
        break;
    case Op::PaintMask:
        args[0] = std::max(.01,p("radius",8));
        points.clear();
        for (const auto &point : parameters.value("points").toArray()) {
            const auto q = point.toArray();
            if (q.size() == 2) points.push_back({q[0].toDouble(),q[1].toDouble()});
        }
        break;
    case Op::Mix: args[0] = p("t",.5); break;
    case Op::Compare: args[0] = p("threshold",.5); break;
    case Op::Range: args = {p("min"), p("max",90), std::max(0.,p("feather",5))}; break;
    case Op::Remap: args = {p("inMin"), p("inMax",100)-p("inMin"), p("outMin"), p("outMax",1)}; break;
    case Op::Curve: args[0] = std::clamp(p("exponent",2),.01,100.); break;
    case Op::Clamp: args = {p("min"), std::max(p("min"),p("max",1))}; break;
    default: break;
    }
}
std::vector<double> PcgPlan::evaluateValues(const PcgSample &s) const {
    std::vector<double> values;
    evaluateValues(s, values);
    return values;
}
void PcgPlan::evaluateValues(const PcgSample &s, std::vector<double> &values,
                             const std::vector<std::vector<float>> *fields, size_t column) const {
    using Op = PcgInstruction::Op;
    values.resize(instructions.size());
    size_t index = 0;
    for (const auto &n : instructions) {
        const auto &p = n.args;
        const double a = n.a < 0 ? n.aDefault : values[n.a], b = n.b < 0 ? n.bDefault : values[n.b];
        const double v = n.value < 0 ? n.valueDefault : values[n.value];
        auto ease=[](double x) {x=std::clamp(x,0.,1.); return x*x*(3-2*x);};
        double r = 0;
        switch (n.op) {
        case Op::Parameter: r = s.parameters ? s.parameters->value(n.parameterName).toDouble(p[0]) : p[0]; break;
        case Op::Input: r = s.input; break;
        case Op::Subgraph: {
            auto sub = s;
            sub.input = v;
            r = n.subgraph ? n.subgraph->evaluate(sub) : v;
            break;
        }
        case Op::Constant: r = n.valueDefault; break;
        case Op::SceneColor:r=s.albedo;break;
        case Op::HasColor:r=s.albedo>=0;break;
        case Op::Coverage:r=s.contribution;break;
        case Op::SceneFeature:{
            const double f[]={s.curvature,s.roughness,s.drainage,
                s.sceneMoisture>=0?s.sceneMoisture:wbcolor::wetness(s.slope/90,s.curvature,s.drainage),
                s.road,s.shoulder,s.bridge,s.tunnel,s.foundation,s.edited,s.bed,s.water,s.shoreDistance,s.finalWeight,s.excluded};
            r=f[int(p[0])];break;
        }
        case Op::SceneQuick:{
            const double slope=n.a<0?s.slope/90:std::clamp(a,0.,1.);
            const double wet=n.value>=0?v:s.quickMoisture>=0?s.quickMoisture:wbcolor::wetness(slope,s.curvature,s.drainage);
            const double process=n.b>=0?b:s.processRank>=0?s.processRank:std::max(s.channels[12],s.channels[14]);
            r=wbcolor::quick(wet,slope,process,n.t<0?s.curvature:values[n.t],n.tones[0],n.tones[1],n.tones[2]);
            break;
        }
        case Op::ColorBlocks:r=n.emptyMapping()?-1:(n.value<0?s.albedo:v);break;
        case Op::SplitColor:r=v<0?0:(int(p[0])==1?qGreen(QRgb(v)):int(p[0])==2?qBlue(QRgb(v)):qRed(QRgb(v)))/255.;break;
        case Op::CombineColor:{
            auto byte=[](double k){return qRound(255*std::clamp(k,0.,1.));};
            r=qRgb(byte(a),byte(b),byte(n.t<0?p[0]:values[n.t]));break;
        }
        case Op::SelectColor:{
            auto sq=[](int d){return double(d*d);};
            const QRgb x=QRgb(std::max(v,0.)),y=n.tones[0];
            r=v<0?0:std::clamp(1-std::sqrt((sq(qRed(x)-qRed(y))+sq(qGreen(x)-qGreen(y))+sq(qBlue(x)-qBlue(y)))/3)/(255*p[0]),0.,1.);
            break;
        }
        case Op::Gradient:
        case Op::BlendColor:{
            double left=a,right=b,k=std::clamp(n.t<0?p[0]:values[n.t],0.,1.);
            if(n.op==Op::Gradient) {
                size_t j=0;
                while(j+2<n.ramp.size() && v>n.points[j+1][0])++j;
                left=n.ramp[j];right=n.ramp[j+1];
                k=std::clamp((v-n.points[j][0])/(n.points[j+1][0]-n.points[j][0]),0.,1.);
            }
            if(left<0 || right<0){r=std::max(left,right);break;}
            auto channel=[&](int u,int w){
                double dst=p[1]==1?u*w/255.:p[1]==2?255-(255-u)*(255-w)/255.:double(w);
                return qRound(std::lerp(double(u),dst,k));
            };
            QRgb l=QRgb(left),h=QRgb(right);
            r=qRgb(channel(qRed(l),qRed(h)),channel(qGreen(l),qGreen(h)),channel(qBlue(l),qBlue(h)));break;
        }
        case Op::WorldX: r = s.x; break;
        case Op::WorldZ: r = s.z; break;
        case Op::LocalX: r = s.localX; break;
        case Op::LocalZ: r = s.localZ; break;
        case Op::WorldHeight: r = s.height; break;
        case Op::BaseHeight: r = s.baseHeight; break;
        case Op::Community: {
            auto seed = s.seed + uint32_t(int(p[1]));
            double field = .72*noise(s.x/p[0],s.z/p[0],seed)+.28*noise(3*s.x/p[0],3*s.z/p[0],seed+1);
            r = ease(.5+(field-p[2])/p[3]);
            break;
        }
        case Op::Wetness: r = s.channels[0]; break;
        case Op::Erosion: r = s.channels[1]; break;
        case Op::Sediment: r = s.channels[2]; break;
        case Op::Rockiness: r = s.channels[3]; break;
        case Op::Riverbank: r = s.channels[4]; break;
        case Op::SnowDepth: r = s.channels[5]; break;
        case Op::SnowCover: r = s.channels[6]; break;
        case Op::HasSnowDepth: r = s.channels[7]; break;
        case Op::HasSnowCover: r = s.channels[8]; break;
        case Op::GrassWeight: r = s.channels[9]; break;
        case Op::ScreeWeight: r = s.channels[10]; break;
        case Op::RockWeight: r = s.channels[11]; break;
        case Op::WearMask: r = s.channels[12]; break;
        case Op::DepositMask: r = s.channels[13]; break;
        case Op::TalusMask: r = s.channels[14]; break;
        case Op::NamedMask:
            r=0;
            if(s.terrain)for(const auto &i:*s.terrain) {
                if(!i.enabled || i.libraryOnly || (s.sourceId && !s.sourceId->isEmpty() && !i.matchesSource(*s.sourceId)))continue;
                const auto field=i.namedMasks.constFind(n.parameterName);
                if(field==i.namedMasks.cend())continue;
                double y,u,v,alpha;
                if(i.surface(int(s.x),int(s.z),y,u,v,alpha) && alpha>0)
                    r=std::lerp(r,field.value()->sample(u,v),alpha);
            }
            break;
        case Op::Region: r = s.region; break;
        case Op::Invert: r = 1-v; break;
        case Op::Subtract: r = a-b; break;
        case Op::Cliff: r = ease((s.slope-p[0])/p[1]); break;
        case Op::Meadow: r = ease((p[0]-s.slope)/12.)*ease((s.height-p[2])/p[1])*ease((p[3]-s.height)/p[1]); break;
        case Op::Snowline: {
            // Dot the uphill gradient with the wind. Normalize smoothly at flat summits.
            double deposit = 0;
            if (p[5] || p[6]) {
                const double along = (s.gradientX*p[5] + s.gradientZ*p[6]) /
                    std::sqrt(.36+s.gradientX*s.gradientX+s.gradientZ*s.gradientZ);
                deposit = along >= 0 ? along : along*p[7];
            }
            r = ease((p[0]-s.slope)/12.)*ease(.5+(s.height-p[4]+p[2]*(2*noise(s.x/24,s.z/24,s.seed)-1)+deposit)/p[1]);
            break;
        }
        case Op::Slope: r = s.slope; break;
        case Op::NormalY: r = std::cos(s.slope * 3.141592653589793 / 180); break;
        case Op::Mask: r = s.mask; break;
        case Op::Seed: r = s.seed; break;
        case Op::Perlin:
        case Op::Noise: {
            if (fields && !(*fields)[index].empty()) {
                r = (*fields)[index][column] * p[2] + p[3];
                break;
            }
            double weight = 1, total = 0, scale = p[0];
            for (int i = 0; i < int(p[1]); ++i) {
                const auto seed = s.seed + uint32_t(i) * 7919;
                r += (n.op==Op::Perlin ? perlin2D(s.x/scale,s.z/scale,seed+uint32_t(int64_t(p[4])))
                                      : noise(s.x/scale,s.z/scale,seed)) * weight;
                total += weight;
                weight *= .5;
                scale *= .5;
            }
            r = r / total * p[2] + p[3];
            break;
        }
        case Op::PaintMask:
            for (const auto &point : n.points)
                r = std::max(r, std::clamp(1 - std::hypot(s.x-point[0],s.z-point[1])/p[0],0.,1.));
            break;
        case Op::Add: r = a+b; break;
        case Op::Multiply: r = a*b; break;
        case Op::Min: r = std::min(a,b); break;
        case Op::Max: r = std::max(a,b); break;
        case Op::Mix: r = std::lerp(a,b,std::clamp(n.t < 0 ? p[0] : values[n.t],0.,1.)); break;
        case Op::Compare: r = v >= p[0]; break;
        case Op::Range:
            r = v < p[0] || v > p[1] ? 0 : p[2] > 0 ? std::clamp(std::min(v-p[0],p[1]-v)/p[2],0.,1.) : 1;
            break;
        case Op::Remap: r = std::lerp(p[2],p[3],std::abs(p[1]) > 1e-12 ? (v-p[0])/p[1] : 0); break;
        case Op::Curve: r = std::pow(std::clamp(v,0.,1.),p[0]); break;
        case Op::Clamp: r = std::clamp(v,p[0],p[1]); break;
        case Op::Output: r = v; break;
        }
        values[index++] = std::isfinite(r) ? r : 0;
    }
}
double PcgPlan::evaluate(const PcgSample &s) const {
    auto values = evaluateValues(s);
    return output >= 0 ? values[output] : values.empty() ? 0 : values.back();
}
bool parseCreationBlock(const QString &text, BlockState &state, QString &error) {
    static QRegularExpression re("^([a-z0-9_.-]+:[a-z0-9_./-]+)(?:\\[([a-z0-9_=,]+)\\])?$");
    auto m = re.match(text);
    if (!m.hasMatch()) {
        error = "非法方块状态：" + text;
        return false;
    }
    state = {m.captured(1), {}};
    for (auto item : m.captured(2).split(',', Qt::SkipEmptyParts)) {
        auto pair = item.split('=');
        if (pair.size() != 2 || state.properties.contains(pair[0])) {
            error = "重复或非法方块属性";
            return false;
        }
        state.properties[pair[0]] = pair[1];
    }
    if (state.name == "minecraft:snow" || state.name == "minecraft:snow_block") {
        if (state.name == "minecraft:snow" && m.captured(2).isEmpty()) state.properties["layers"] = "1";
        if (!validSnow(state)) {
            error = "无效雪方块状态：" + text;
            return false;
        }
    }
    return true;
}
bool validAssetTransform(const AssetPreset &p) {
    auto finite = [](QVector3D v) {
        return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z()) && v.length() < 1e7;
    };
    return finite(p.position) && finite(p.rotation) && finite(p.scale) &&
           p.scale.x() != 0 && p.scale.y() > 0 && p.scale.z() != 0 &&
           std::round(p.scale.x()) == p.scale.x() && std::round(p.scale.y()) == p.scale.y() &&
           std::round(p.scale.z()) == p.scale.z() && std::abs(p.scale.x()) <= 8 &&
           std::abs(p.scale.y()) <= 8 && std::abs(p.scale.z()) <= 8 &&
           p.rotation.x() == 0 && p.rotation.z() == 0 && std::fmod(p.rotation.y(), 90) == 0;
}
bool validateCreation(const CreationState &s, QString &error) {
    error.clear();
    QSet<QString> ids, graphs, assets;
    auto fail = [&](QString e) {
        error = e;
        return false;
    };
    auto unique = [&](const auto &list) {
        if (list.size() > 4096)
            return false;
        for (auto &v : list) {
            if (!validId(v.id) || ids.contains(v.id))
                return false;
            ids.insert(v.id);
        }
        return true;
    };
    QSet<QString> paths;
    for (const auto &path : s.folders) {
        if (path.trimmed().isEmpty() || path.size() > 256 || paths.contains(path.toCaseFolded()) ||
            s.folders.size() > 4096)
            return fail("资产文件夹名称无效或重复");
        paths.insert(path.toCaseFolded());
    }
    for (const auto &path : s.assetFolders)
        if (!s.folders.contains(path))
            return fail("资产引用了不存在的文件夹");
    if (!unique(s.mappings) || !unique(s.graphs) || !unique(s.volumes) || !unique(s.assets) || !unique(s.presets) ||
        !unique(s.roadNodes) || !unique(s.roadEdges) || !unique(s.riverProfiles) || !unique(s.waterNodes) || !unique(s.waterEdges) || !unique(s.caveMarkers) || !unique(s.pcgAssets))
        return fail("创作对象ID必须唯一，单类最多4096项");
    for(const auto &m:s.mappings)if(!m.validate(error))return false;
    for (auto &g : s.graphs) {
        for(const auto &n:g.nodes)if(n.type=="color_blocks" && n.parameters.contains("mappingId")) {
            const auto id=n.parameters["mappingId"].toString();
            if(!validId(id))return fail("颜色映射引用无效");
            if(const auto *m=colorMapping(s,id);m && mappingSnapshot(m->parameters,n.parameters,id)!=n.parameters)
                return fail("此节点共用颜色映射，请编辑资产或先解除引用");
        }
        if (!g.validate(error))
            return false;
        graphs.insert(g.id);
    }
    size_t cells = 0, nbtBytes = 0;
    auto validTransform = [](QVector3D rotation, QVector3D scale) {
        return rotation.x() == 0 && rotation.z() == 0 && std::isfinite(rotation.y()) &&
               std::abs(rotation.y()) <= 360000 && std::fmod(rotation.y(), 90) == 0 && scale.y() > 0 &&
               std::all_of(&scale[0], &scale[0] + 3, [](float s) {
                   return std::isfinite(s) && s != 0 && std::abs(s) <= 8 && std::round(s) == s;
               });
    };
    for (auto &a : s.assets) {
        assets.insert(a.id);
        if (!validModel(a,error)) return false;
        if (!a.category.isEmpty() && a.category != "plant" && a.category != "building" &&
            a.category != "cave" && a.category != "open" && a.category != "closed")
            return fail("结构资产分类无效");
        if (!validTransform(a.defaultRotation, a.defaultScale) || a.groundBlend < 0 || a.groundBlend > 2)
            return fail("资产默认变换或地基模式无效");
        for (int axis = 0; axis < 3; ++axis)
            if (!std::isfinite(a.pivot[axis]) || std::abs(a.pivot[axis]) > 4096 ||
                std::round(a.pivot[axis]) != a.pivot[axis])
                return fail("资产枢轴必须为±4096范围内的整数坐标");
        if (a.entities.size() > 16384)
            return fail("单资产最多16384实体");
        try {
            for (auto &e : a.entities) {
                for (int axis = 0; axis < 3; ++axis)
                    if (!std::isfinite(e.position[axis]) || std::abs(e.position[axis]) > 4096)
                        return fail("资产实体坐标无效");
                nbtBytes += e.nbt.size();
                patchNbtPayload(e.nbt, {});
            }
        } catch (const std::exception &e) {
            return fail(QString::fromUtf8(e.what()));
        }
        if (a.width < 1 || a.height < 1 || a.depth < 1 || a.width > 512 || a.height > 384 || a.depth > 512 ||
            int64_t(a.width) * a.height * a.depth > 16000000)
            return fail("资产包围盒超出预算（最大512×384×512，1600万体素）");
        cells += a.blocks.size();
        if (cells > 2000000)
            return fail("工程结构数据超过200万方块预算");
        if (!QStringList{"place", "carve", "ignore", "cave"}.contains(a.placement))
            return fail("未知资产写入类别");
        const int volume = a.width * a.height * a.depth;
        const bool dense = volume <= 32 * a.blocks.size();
        std::vector<bool> occupied(dense ? volume : 0);
        QSet<quint64> seen;
        QString previous;
        for (auto &b : a.blocks) {
            if (b.x < 0 || b.y < 0 || b.z < 0 || b.x >= a.width || b.y >= a.height || b.z >= a.depth)
                return fail("结构方块超出包围盒");
            quint64 k = (quint64(b.y) * a.depth + b.z) * a.width + b.x;
            if (dense ? occupied[k] : seen.contains(k))
                return fail("结构含重复坐标");
            if (dense)
                occupied[k] = true;
            else
                seen.insert(k);
            if (previous.isEmpty() || previous != b.state) {
                BlockState block;
                if (!parseCreationBlock(b.state, block, error))
                    return false;
                previous = b.state;
            }
            if (!b.nbt.isEmpty()) {
                nbtBytes += b.nbt.size();
                try {
                    patchNbtPayload(b.nbt, {});
                } catch (const std::exception &e) {
                    return fail(QString::fromUtf8(e.what()));
                }
            }
        }
        if (nbtBytes > 32 * 1024 * 1024)
            return fail("工程实体NBT超过32MiB预算");
    }
    auto finite = [](const QVector3D &v) {
        return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z()) && v.length() < 1e7;
    };
    auto validVolume = [&](const PcgVolume &v) {
        for (auto val : v.overrides)
            if (!val.isDouble() || !std::isfinite(val.toDouble()) || std::abs(val.toDouble()) > 1e9)
                return fail("实例参数覆盖必须为有限标量");
        if (!v.validScope() || !graphs.contains(v.graphId) || !finite(v.min) || !finite(v.max) || !finite(v.rotation) ||
            v.min.x() >= v.max.x() || v.min.y() >= v.max.y() || v.min.z() >= v.max.z() ||
            !std::isfinite(v.transition) || v.transition < 0)
            return fail("PCG范围或图引用无效");
        return v.validPolygon(error);
    };
    for (const auto &v : s.volumes)
        if (!validVolume(v))
            return false;
    for (const auto &a : s.pcgAssets)
        if (!validVolume(a.volume))
            return false;
    for (auto &p : s.presets)
        if (!assets.contains(p.assetId) || !validAssetTransform(p))
            return fail("结构需90°步进的Y旋转，比例范围非零±8；引用或坐标无效");
    if (!validateWater(s,error) || !validateRoads(s,error)) return false;
    for (auto &m : s.caveMarkers) {
        if (!assets.contains(m.assetId) || !finite(m.position) || !finite(m.end) || !finite(m.rotation) ||
            !QStringList{"portal", "exit", "seal", "interior"}.contains(m.kind))
            return fail("洞穴标记或引用无效");
    }
    for (auto &g : s.graphs)
        for (auto &n : g.nodes) {
            if (n.type == "output_scatter") {
                QString id = n.parameters["assetId"].toString();
                if (!id.isEmpty() && !assets.contains(id))
                    return fail("散布节点引用缺失资产：" + id);
                for (auto a : n.parameters["assets"].toArray())
                    if (!assets.contains(a.toObject()["id"].toString()))
                        return fail("散布权重列表含缺失资产");
            }
            if (n.type == "output_surface") {
                for (auto k : {"block", "under"})
                    if (n.parameters.contains(k)) {
                        BlockState state;
                        if (!parseCreationBlock(n.parameters[k].toString(), state, error))
                            return false;
                    }
                for(auto a:n.parameters["alternatives"].toArray()) {
                    BlockState state;
                    if(!parseCreationBlock(a.toObject()["block"].toString(),state,error))return false;
                }
            }
        }
    return true;
}
} // namespace wb
