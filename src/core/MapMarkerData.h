#pragma once
#include "MapMarkers.h"
#include "World.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <vector>

namespace wb::mapdata {
enum class Exterior { Void, Ocean, Vanilla };
inline Exterior exterior(const QString &name) {
    return name == "ocean" ? Exterior::Ocean : name == "vanilla" ? Exterior::Vanilla : Exterior::Void;
}

inline qint64 turn(QPoint a, QPoint b, QPoint p) {
    return qint64(b.x()-a.x())*(p.y()-a.y()) - qint64(b.y()-a.y())*(p.x()-a.x());
}
inline bool between(QPoint a, QPoint b, QPoint p) {
    return p.x() >= std::min(a.x(), b.x()) && p.x() <= std::max(a.x(), b.x()) &&
           p.y() >= std::min(a.y(), b.y()) && p.y() <= std::max(a.y(), b.y());
}
inline bool intersects(QPoint a, QPoint b, QPoint c, QPoint d) {
    const auto ac=turn(a,b,c), ad=turn(a,b,d), ca=turn(c,d,a), cb=turn(c,d,b);
    if (!ac && between(a,b,c)) return true;
    if (!ad && between(a,b,d)) return true;
    if (!ca && between(c,d,a)) return true;
    if (!cb && between(c,d,b)) return true;
    return ((ac>0 && ad<0) || (ac<0 && ad>0)) && ((ca>0 && cb<0) || (ca<0 && cb>0));
}
inline bool simplePolygon(const std::vector<QPoint> &points) {
    const int count=int(points.size());
    if (count < 3) return false;
    qint64 area=0;
    for (int i=0; i<count; ++i) {
        const auto a=points[i], b=points[(i+1)%count], c=points[(i+2)%count];
        if (a==b || (turn(a,b,c)==0 && !between(a,c,b))) return false;
        area+=turn({},a,b);
        for (int j=i+2; j<count; ++j) {
            if (!i && j==count-1) continue;
            if (intersects(a,b,points[j],points[(j+1)%count])) return false;
        }
    }
    return area!=0;
}

struct Shape {
    QJsonObject data;
    std::vector<QPoint> points;
    QRect bounds;
    int priority=0, biome=0;
    bool contains(int x, int z) const {
        const QPoint p(x,z);
        if (!bounds.contains(p)) return false;
        if (points.size()<=2) return true;
        bool hit=false;
        auto a=points.back();
        for (const auto b:points) {
            const auto cross=turn(a,b,p);
            if (!cross && between(a,b,p)) return true;
            if ((a.y()>z)!=(b.y()>z) && (cross>0)==(b.y()>a.y())) hit=!hit;
            a=b;
        }
        return hit;
    }
};

struct Markers {
    std::optional<Shape> spawn;
    std::vector<Shape> biomes, guards, fills;
    Exterior outside=Exterior::Void;
    qint64 seed=0;
    bool parse(const QJsonObject &layout, QString &error) {
        auto fail=[&](const QString &message){error=message; return false;};
        if (layout.contains("outside") && layout["outside"]!="ocean" && layout["outside"]!="void" && layout["outside"]!="vanilla")
            return fail("外围生成模式无效");
        outside=exterior(layout["outside"].toString());
        if (layout.contains("seed64")) {
            bool ok=false;
            seed=layout["seed64"].toString().toLongLong(&ok);
            if (!ok) return fail("世界种子必须是有符号 64 位整数");
        }
        const auto values=layout["markers"].toArray();
        if ((layout.contains("markers") && !layout["markers"].isArray()) || values.size()>4096)
            return fail("场景标记格式无效或超过 4096 个");
        QSet<QString> ids, guardIds;
        static const QRegularExpression idPattern(QStringLiteral("\\A[A-Za-z0-9_-]{1,64}\\z"));
        int vertices=0;
        for (const auto value : values) {
            const auto m=value.toObject();
            const QString id=m["id"].toString(), name=m["name"].toString(), kind=m["kind"].toString();
            if (id.isEmpty() || id.size()>96 || ids.contains(id) || name.trimmed().isEmpty() || name.size()>128)
                return fail("标记需要有效名称和唯一编号");
            ids.insert(id);
            for (const auto key:{"name","greeting","subtitle","farewell","note"}) {
                if (!m.contains(key)) continue;
                const auto text=m[key].toString();
                if (!m[key].isString() || text.size()>512 || std::any_of(text.cbegin(),text.cend(),[](QChar c) {
                    return c.category()==QChar::Other_Control || c.isNonCharacter() || c.unicode()==0x2028 || c.unicode()==0x2029;
                })) return fail("标记文本包含控制字符或长度超过 512 个字符");
            }
            Shape shape;
            shape.data=m;
            const auto points=m["points"].toArray();
            const bool point=kind=="spawn" || kind=="note";
            if (points.size()<(point?1:2) || points.size()>(point?1:256) || (vertices+=int(points.size()))>32768)
                return fail("点标记需要一个坐标，区域需要 2 至 256 个顶点。场景最多 32768 个顶点");
            for (const auto v:points) {
                const auto pair=v.toArray();
                if (pair.size()!=2) return fail("标记坐标需要 X 和 Z");
                const auto x=pair[0].toInt(30000000), z=pair[1].toInt(30000000);
                if (x<-29999984 || z<-29999984 || x>29999984 || z>29999984)
                    return fail("标记坐标必须为世界范围内的整数");
                const QPoint p(x,z);
                shape.bounds|=QRect(p,QSize(1,1));
                shape.points.push_back(p);
            }
            if (points.size()>2 && !simplePolygon(shape.points)) return fail("多边形不得自交、重复顶点或缺少面积");
            auto field=[&](const char *key,int fallback) { return m.contains(key)?m[key].toInt(1000000000):fallback; };
            if (kind=="note") {
                const int offset=field("iconHeight",0);
                if (offset<0 || offset>1024) return fail("图标离地高度须为 0 到 1024 格之间的整数");
            }
            shape.priority=field("priority",0);
            if (shape.priority < -1000000 || shape.priority > 1000000) return fail("标记优先级超出范围");
            if (kind=="spawn") {
                if (spawn) return fail("每个场景只能设置一个出生点");
                if (field("yaw",0)<-180 || field("yaw",0)>180 ||
                    (m.contains("y") && (field("y",0)<=World::MinY || field("y",0)>World::MaxY-2)))
                    return fail("出生点高度或朝向无效");
                spawn=std::move(shape);
            } else if (kind=="biome") {
                const auto biome=m["biome"].toString();
                const auto it=std::find_if(std::begin(World::Biomes),std::end(World::Biomes),
                                           [&](const char *s){return biome==QLatin1String(s);});
                if (it==std::end(World::Biomes)) return fail("标记的生物群系不受支持");
                shape.biome=int(it-std::begin(World::Biomes));
                biomes.push_back(std::move(shape));
            } else if (kind=="region" || kind=="place") {
                const auto region=m["regionId"].toString().toLower();
                if (!idPattern.match(region).hasMatch() || region=="__global__" || guardIds.contains(region))
                    return fail("WorldGuard 区域 ID 必须唯一，只能使用 1 至 64 个英文字母、数字、下划线或短横线");
                guardIds.insert(region);
                const int lo=field("minY",World::MinY), hi=field("maxY",World::MaxY-1);
                if (lo<World::MinY || hi>=World::MaxY || lo>hi || (m.contains("protect") && !m["protect"].isBool()))
                    return fail("区域高度或建筑保护选项无效");
                guards.push_back(std::move(shape));
            } else if (kind=="fill") {
                if (points.size()!=2 || (m["mode"]!="ocean" && m["mode"]!="void" && m["mode"]!="vanilla"))
                    return fail("生成区域需要矩形范围和有效模式");
                if (m["mode"]=="vanilla" && outside!=Exterior::Vanilla)
                    return fail("原版种子生成只能在外围使用原版生成器时启用");
                if (shape.bounds.width()>16384 || shape.bounds.height()>16384)
                    return fail("单个生成区域长宽不能超过 16384 格");
                fills.push_back(std::move(shape));
            } else if (kind!="note") {
                return fail("标记类型无效");
            }
        }
        // Resolve ties in favour of the last item in the scene's marker list.
        auto sort=[](auto &items) {
            std::stable_sort(items.begin(),items.end(),[](const Shape &a,const Shape &b){return a.priority<b.priority;});
        };
        sort(biomes);
        sort(fills);
        return true;
    }
};

inline bool spawnLocation(const World &world, const Shape &shape, int &y, QString &error) {
    const auto p=shape.points.front();
    const int x=p.x(), z=p.y();
    if (!world.contains(x,0,z) || !world.hasPartition(x,z)) {
        error="出生点须放在已创建的分区内";
        return false;
    }
    if (shape.data.contains("y")) {
        y=shape.data["y"].toInt();
    } else {
        y=World::MaxY;
        while (y>World::MinY && world.isAir(world.block(x,y-1,z))) --y;
    }
    if (y<=World::MinY || y>World::MaxY-2 || !world.isAir(world.block(x,y,z)) || !world.isAir(world.block(x,y+1,z))) {
        error="出生点需要脚下支撑和两格净空，请移动出生点或调整高度";
        return false;
    }
    const Block floor=world.block(x,y-1,z);
    const QString block=floor<world.palette.size()?world.palette[floor].name:QString();
    const bool solid=floor<BlockCount ? (info(floor).full || floor==Glass) :
        (floor<world.models.size() && world.models[floor] && world.models[floor]->full && !world.models[floor]->fallback);
    if (!solid || floor==Water || block.isEmpty() || block=="minecraft:magma_block" ||
        block=="minecraft:powder_snow" || block=="minecraft:cactus" || block=="minecraft:lava" ||
        block=="minecraft:water" || block=="minecraft:campfire" || block=="minecraft:soul_campfire") {
        error="出生点下方需要可安全站立的完整方块，请避开液体、危险方块和半砖";
        return false;
    }
    return true;
}

// Quote every untrusted value, including YAML 1.1 keywords such as "on" and "no".
inline QByteArray quoted(const QString &v) { return "'" + v.toUtf8().replace("'","''") + "'"; }
inline QByteArray regionFile(const std::vector<Shape> &guards, QRect area, bool selection) {
    QByteArray out;
    for (const auto &g:guards) {
        if (selection && !area.contains(g.bounds)) continue;
        const auto &m=g.data;
        const auto value=[&](const char *key,int fallback){return QByteArray::number(m[key].toInt(fallback));};
        out+="  "+quoted(m["regionId"].toString().toLower())+":\n";
        const auto lo=value("minY",World::MinY), hi=value("maxY",World::MaxY-1);
        auto pair=[](QPoint p,const QByteArray &y=QByteArray()) {
            return "{x: "+QByteArray::number(p.x())+(y.isEmpty()?QByteArray():", y: "+y)+", z: "+QByteArray::number(p.y())+"}";
        };
        if (g.points.size()==2) {
            out+="    type: cuboid\n    min: "+pair(g.bounds.topLeft(),lo)+"\n    max: "+pair(g.bounds.bottomRight(),hi)+"\n";
        } else {
            out+="    type: poly2d\n    min-y: "+lo+"\n    max-y: "+hi+"\n    points:\n";
            for (auto p:g.points) out+="      - "+pair(p)+"\n";
        }
        out+="    priority: "+QByteArray::number(g.priority)+"\n    owners: {}\n    members: {}\n";
        QByteArray flags;
        if (!m["protect"].toBool(m["kind"]=="region")) flags+="      passthrough: allow\n";
        auto greet=m["greeting"].toString();
        if (greet.isEmpty() && m["kind"]=="place") greet=m["name"].toString();
        if (!greet.isEmpty()) {
            if (!m["subtitle"].toString().isEmpty()) greet+="\\n"+m["subtitle"].toString();
            flags+="      greeting-title: "+quoted(greet)+"\n";
        }
        if (!m["farewell"].toString().isEmpty()) flags+="      farewell-title: "+quoted(m["farewell"].toString())+"\n";
        out+=flags.isEmpty()?QByteArray("    flags: {}\n"):"    flags:\n"+flags;
    }
    return out.isEmpty()?QByteArray():"regions:\n"+out;
}
} // namespace wb::mapdata
