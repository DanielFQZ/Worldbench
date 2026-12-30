#include "WorldCreation.h"
#include "Heightmap.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <cmath>

namespace wb {
namespace {
constexpr int terrainNodeLimit=128;
constexpr int terrainLinkLimit=384;
bool isId(const QString &s) {
    static const QRegularExpression id("^[A-Za-z0-9_.-]{1,96}$");
    return id.match(s).hasMatch();
}
bool validBody(const QJsonObject &d,bool terrain,QString &error,int depth=1) {
    auto fail=[&](const QString &message){error=message;return false;};
    if (depth>8) return fail("最多支持 8 层宏，请先展开较深的组合");
    const auto name=d["name"].toString().trimmed();
    const auto nodes=d["nodes"].toArray(), links=d["connections"].toArray();
    if(d["version"].toInt()!=1 || !isId(d["id"].toString()) || name.isEmpty() || name.size()>64 ||
       !d["terrain"].isBool() || d["terrain"].toBool()!=terrain || nodes.isEmpty() ||
       nodes.size()>(terrain?terrainNodeLimit:256) || links.size()>(terrain?terrainLinkLimit:1024) ||
       !d["inputs"].isArray() || d["inputs"].toArray().size()>32 ||
       !d["fields"].isArray() || d["fields"].toArray().size()>128 ||
       !d["connections"].isArray())return fail("宏的名称、类型、格式或大小不正确");
    QHash<QString,QJsonObject> members;
    QHash<QString,QJsonArray> catalog, sockets, outputs;
    const auto catalogEntries=terrain?terrainCatalog():pcgNodeCatalog();
    for(const QJsonValue v:catalogEntries) {
        catalog.insert(v["type"].toString(),v["inputs"].toArray());
        outputs.insert(v["type"].toString(),v["outputs"].toArray());
    }
    for(const QJsonValue v:nodes) {
        const auto n=v.toObject();
        const auto id=n["id"].toString(),type=n["type"].toString();
        if(!isId(id) || members.contains(id) || (!catalog.contains(type) && type!="macro") || type.startsWith("output_") ||
            !n["parameters"].isObject())return fail("宏内只能使用同类图的字段节点或宏");
        if (type=="macro") {
            const auto child=n["parameters"].toObject()["definition"].toObject();
            if (!validBody(child,terrain,error,depth+1)) return false;
            QJsonArray ports;
            for (const QJsonValue p:child["inputs"].toArray()) ports.append(p["key"]);
            sockets.insert(id,ports);
        } else sockets.insert(id,catalog.value(type));
        members.insert(id,n);
    }
    if(!members.contains(d["result"].toString()))return fail("请选择宏的输出节点");
    QSet<QString> occupied,keys;
    QHash<QString,QStringList> incoming;
    QSet<QString> outgoing;
    auto port=[&](const QString &id,const QString &socket) {
        const auto key=id+":"+socket;
        if(!members.contains(id) || !sockets.value(id).contains(socket) ||
           occupied.contains(key))return false;
        occupied.insert(key);return true;
    };
    for(const QJsonValue c:links) {
        const auto from=c["fromNode"].toString(),to=c["toNode"].toString();
        if(!members.contains(from) || (c["fromPort"]!="value" &&
           !(terrain && c["fromPort"]!="depth" && outputs.value(members.value(from)["type"].toString()).contains(c["fromPort"]))) ||
           !port(to,c["toPort"].toString()))return fail("宏内连线无效或端口重复");
        incoming[to].append(from);
        outgoing.insert(from);
    }
    QSet<QString> visiting,visited;
    std::function<bool(const QString &)> visit=[&](const QString &id) {
        if(visiting.contains(id))return false;
        if(visited.contains(id))return true;
        visiting.insert(id);
        for(const auto &from:incoming.value(id))if(!visit(from))return false;
        visiting.remove(id);
        visited.insert(id);
        return true;
    };
    const auto result=d["result"].toString();
    if(outgoing.contains(result) || !visit(result) || visited.size()!=members.size())
        return fail("宏内节点必须汇入同一个结果，不能有循环或孤立分支");
    for(const QJsonValue p:d["inputs"].toArray()) {
        const auto key=p["key"].toString();
        if(!isId(key) || keys.contains(key) || !port(p["node"].toString(),p["port"].toString()))
            return fail("宏的输入端口无效");
        keys.insert(key);
    }
    keys.clear();
    QSet<QString> bindings;
    for(const QJsonValue p:d["fields"].toArray()) {
        const auto key=p["key"].toString(),id=p["node"].toString(),param=p["param"].toString();
        if(!isId(key) || !key.startsWith("m") || keys.contains(key) || !members.contains(id) ||
            bindings.contains(id+":"+param) || param=="uiX" || param=="uiY" || !members.value(id)["parameters"].toObject()[param].isDouble())
            return fail("宏的公开参数无效");
        bindings.insert(id+":"+param);
        keys.insert(key);
    }
    return true;
}
} // namespace

bool expandMacros(QJsonObject &graph,bool terrain,QString &error,const QString &only) {
    const auto nodes=graph["nodes"].toArray(),links=graph["connections"].toArray();
    if(nodes.size()>(terrain?terrainNodeLimit:256) || links.size()>(terrain?terrainLinkLimit:1024)) {
        error="节点图超过容量";return false;
    }
    QSet<QString> ids;
    for(const QJsonValue n:nodes) {
        auto id=n["id"].toString();
        if(ids.contains(id) || id.isEmpty()) {error="节点标识重复或为空";return false;}
        ids.insert(id);
    }
    QJsonArray expanded,connections;
    QHash<QString,QPair<QString,QString>> inputs;
    QSet<QString> macros;
    int serial=0;
    for(const QJsonValue item:nodes) {
        const QString id=item["id"].toString();
        if(item["type"]!="macro" || (!only.isEmpty() && only!=id)) {expanded.append(item);continue;}
        const auto params=item["parameters"].toObject();
        const auto def=params["definition"].toObject();
        if(!validBody(def,terrain,error))return false;
        macros.insert(id);
        QHash<QString,QString> rename;
        for(const QJsonValue m:def["nodes"].toArray()) {
            auto n=m.toObject();
            const auto old=n["id"].toString();
            QString next=id;
            if(old!=def["result"].toString()) {
                do { next=QString("member-%1-%2").arg(++serial).arg(id.left(64)); }while(ids.contains(next));
                ids.insert(next);
            }
            rename.insert(old,next);
            auto args=n["parameters"].toObject();
            for(const QJsonValue field:def["fields"].toArray())if(field["node"]==old) {
                const auto key=field["key"].toString();
                if(params.contains(key)) {
                    if(!params[key].isDouble()) {error="公开参数必须为数字";return false;}
                    args[field["param"].toString()]=params[key];
                }
            }
            for(auto axis:{"uiX","uiY"})args[axis]=args[axis].toDouble()+params[axis].toDouble();
            n["parameters"]=args;n["id"]=next;
            expanded.append(n);
        }
        for(const QJsonValue c:def["connections"].toArray()) {
            auto link=c.toObject();
            link["fromNode"]=rename.value(c["fromNode"].toString());
            link["toNode"]=rename.value(c["toNode"].toString());
            connections.append(link);
        }
        for(const QJsonValue p:def["inputs"].toArray())
            inputs.insert(id+":"+p["key"].toString(),{rename.value(p["node"].toString()),p["port"].toString()});
        if(expanded.size()>(terrain?terrainNodeLimit:256) || connections.size()>(terrain?terrainLinkLimit:1024)) {
            error="宏展开后超过节点图容量";return false;
        }
    }
    if(!only.isEmpty() && macros.isEmpty()) {error="未选中宏";return false;}
    if(macros.isEmpty())return true;
    for(const QJsonValue c:links) {
        auto link=c.toObject();
        const auto to=c["toNode"].toString();
        if(macros.contains(to)) {
            auto target=inputs.value(to+":"+c["toPort"].toString());
            if(target.first.isEmpty()){error="宏输入端口不存在";return false;}
            link["toNode"]=target.first;link["toPort"]=target.second;
        }
        connections.append(link);
    }
    if(expanded.size()>(terrain?terrainNodeLimit:256) || connections.size()>(terrain?terrainLinkLimit:1024)) {
        error="宏展开后超过节点图容量";return false;
    }
    graph["nodes"]=expanded;graph["connections"]=connections;
    // The editor exposes one layer at a time. Compilers consume a flat graph
    // and enforce the same node budget after each substitution.
    if (only.isEmpty() && std::any_of(expanded.begin(),expanded.end(),[](const QJsonValue &node) {
            return node["type"]=="macro";
        })) return expandMacros(graph,terrain,error);
    return true;
}
bool checkMacro(const QJsonObject &d,QString &error) {
    if(QJsonDocument(d).toJson(QJsonDocument::Compact).size()>1024*1024) {
        error="单个宏不能超过 1 MiB";return false;
    }
    const bool terrain=d["terrain"].toBool();
    if(!validBody(d,terrain,error))return false;
    QJsonObject graph{{"id","macro-check"},{"name","macro"},{"nodes",d["nodes"]},{"connections",d["connections"]}};
    if(terrain) {
        auto nodes=graph["nodes"].toArray();
        auto links=graph["connections"].toArray();
        QString dest="height";
        while(std::any_of(nodes.begin(),nodes.end(),[&](auto v){return v.toObject()["id"]==dest;}))dest+="-";
        nodes.append(QJsonObject{{"id",dest},{"type","output_height"},{"parameters",QJsonObject{}}});
        links.append(QJsonObject{{"fromNode",d["result"]},{"fromPort","value"},{"toNode",dest},{"toPort","value"}});
        graph["nodes"]=nodes;graph["connections"]=links;
        return validateDraft(graph,error);
    }
    PcgGraph result;
    return PcgGraph::fromJson(graph,result,error);
}
} // namespace wb
