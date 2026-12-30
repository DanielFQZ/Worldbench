#include "Heightmap.h"
#include <QJsonArray>
#include <QMap>
#include <QtEndian>
#include <climits>
namespace wb {
QJsonObject saveTerrain(const std::vector<TerrainInstance> &instances, bool inlinePixels) {
    QJsonArray images, entries;
    QMap<const HeightmapData *, int> indices;
    auto index = [&](const auto &image) {
        if (!image)
            return -1;
        auto it = indices.find(image.get());
        if (it != indices.end())
            return it.value();
        const int id = int(images.size());
        indices.insert(image.get(), id);
        QJsonObject entry{{"width", image->width}, {"depth", image->depth}};
        if (inlinePixels) {
            QByteArray bytes(qsizetype(image->values.size() * 2), Qt::Uninitialized);
            for (size_t i = 0; i < image->values.size(); ++i)
                qToLittleEndian(image->values[i], bytes.data() + i * 2);
            entry["pixels"] = QString::fromLatin1(bytes.toBase64());
        }
        images.append(entry);
        return id;
    };
    for (const auto &i : instances)
        entries.append(QJsonObject{{"id", i.id},
                                   {"librarySourceId", i.librarySourceId},
                                   {"libraryOnly", i.libraryOnly},
                                   {"name", i.name},
                                   {"sourceName", i.sourceName},
                                   {"maskName", i.maskName},
                                   {"image", index(i.image)},
                                   {"mask", index(i.mask)},
                                   {"original", index(i.original)},
                                   {"region", index(i.region)},
                                   {"channels", QJsonArray{index(i.channels[0]),index(i.channels[1]),index(i.channels[2]),
                                                          index(i.channels[3]),index(i.channels[4])}},
                                   {"coverage", index(i.coverage)},
                                   {"snow", i.snowDepth || i.snowCover ? QJsonValue(QJsonObject{
                                       {"version",1},{"depth1024",index(i.snowDepth)},{"coverage",index(i.snowCover)}})
                                       : QJsonValue(QJsonValue::Undefined)},
                                   {"material", [&]() -> QJsonValue {
                                       QJsonArray fields;
                                       bool any=false;
                                       for(const auto &field:i.material) {
                                           fields.append(index(field));
                                           any |= bool(field);
                                       }
                                       if(!any)return QJsonValue::Undefined;
                                       return QJsonObject{{"version",1},{"fields",fields}};
                                   }()},
                                   {"namedMasks", [&]() -> QJsonValue {
                                       if(i.namedMasks.isEmpty())return QJsonValue::Undefined;
                                       QJsonObject fields;
                                       for(auto it=i.namedMasks.cbegin();it!=i.namedMasks.cend();++it)
                                           fields[it.key()]=index(it.value());
                                       return fields;
                                   }()},
                                   {"sourceVersion",i.sourceVersion},
                                   {"localBaseline",i.localBaseline},
                                   {"boundVolumes",QJsonArray::fromStringList(i.boundVolumes)},
                                   {"terrainBundle",i.terrainBundle},
                                   {"draft", i.draft},
                                   {"recipe", i.tiled() && i.id!=i.tile.group ? QJsonObject{} : i.recipe},
                                   {"previewEdge", i.previewEdge}, {"buildEdge", i.buildEdge},
                                   {"sampleX", i.sampleX}, {"sampleZ", i.sampleZ},
                                   // Older readers require an exact sampling signature. They
                                   // must reject a cut instead of stretching it to a whole map.
                                   {"builtScale", [&]() {
                                       auto scale=i.builtScale;
                                       const auto &t=i.tile;
                                       if(i.tiled())scale["domainTile"]=QJsonObject{
                                           {"version",1},{"group",t.group},{"width",t.width},
                                           {"depth",t.depth},{"columns",t.columns},{"rows",t.rows},
                                           {"column",t.column},{"row",t.row}};
                                       return scale;
                                   }()},
                                   {"x", i.x},
                                   {"z", i.z},
                                   {"y", i.y},
                                   {"rotationX", i.rotationX},
                                   {"rotationY", i.rotationY},
                                   {"rotationZ", i.rotationZ},
                                   {"scaleX", i.scaleX},
                                   {"scaleY", i.scaleY},
                                   {"scaleZ", i.scaleZ},
                                   {"inverted", i.inverted},
                                   {"width", i.width},
                                   {"depth", i.depth},
                                   {"low", i.low},
                                   {"high", i.high},
                                   {"blend", i.blend},
                                   {"opacity", i.opacity},
                                   {"feather", i.feather},
                                   {"blendSmoothness", i.blendSmoothness},
                                   {"blendEdge", i.blendEdge},
                                   {"enabled", i.enabled}});
    return {{"images", images}, {"instances", entries}};
}
bool loadTerrain(const QJsonObject &o, std::vector<TerrainInstance> &out, QString &error,
                 const std::vector<std::shared_ptr<const HeightmapData>> *externalImages) {
    auto fail = [&] {
        error = "工程地貌实例或高度图数据无效";
        return false;
    };
    auto integer = [](QJsonValue v, int lo, int hi) {
        return v.isDouble() && v.toDouble() == v.toInt(INT_MIN) && v.toInt() >= lo && v.toInt() <= hi;
    };
    if (!o["images"].isArray() || !o["instances"].isArray() || o["images"].toArray().size() > 1024 ||
        o["instances"].toArray().size() > 512)
        return fail();
    std::vector<std::shared_ptr<const HeightmapData>> images;
    size_t totalPixels = 0;
    for (auto value : o["images"].toArray()) {
        const auto a = value.toObject();
        if (!integer(a["width"], 1, MaxHeightmapEdge) || !integer(a["depth"], 1, MaxHeightmapEdge) ||
            (!externalImages && !a["pixels"].isString()))
            return fail();
        const size_t count = size_t(a["width"].toInt()) * a["depth"].toInt();
        totalPixels += count;
        if (totalPixels > MaxTerrainPixels)
            return fail();
        if (externalImages) {
            if (a.contains("pixels"))
                return fail();
            if (images.size() >= externalImages->size())
                return fail();
            const auto &image = (*externalImages)[images.size()];
            if (!image || image->width != a["width"].toInt() || image->depth != a["depth"].toInt() ||
                image->values.size() != count)
                return fail();
            images.push_back(image);
            continue;
        }
        if (size_t(a["pixels"].toString().size()) != (count * 2 + 2) / 3 * 4)
            return fail();
        const auto bytes = QByteArray::fromBase64Encoding(a["pixels"].toString().toLatin1(),
                                                          QByteArray::AbortOnBase64DecodingErrors);
        if (!bytes || size_t(bytes.decoded.size()) != count * 2)
            return fail();
        auto image = std::make_shared<HeightmapData>();
        image->width = a["width"].toInt();
        image->depth = a["depth"].toInt();
        image->values.resize(count);
        for (size_t i = 0; i < count; ++i)
            image->values[i] = qFromLittleEndian<uint16_t>(bytes.decoded.constData() + i * 2);
        image->buildBounds();
        images.push_back(std::move(image));
    }
    if (externalImages && images.size() != externalImages->size())
        return fail();
    std::vector<TerrainInstance> next;
    for (auto value : o["instances"].toArray()) {
        const auto a = value.toObject();
        if (!integer(a["image"], 0, int(images.size()) - 1) ||
            !integer(a["mask"], -1, int(images.size()) - 1) || !integer(a["x"], -2000000, 2000000) ||
            !integer(a["z"], -2000000, 2000000) || !integer(a["width"], 1, 16384) ||
            !integer(a["depth"], 1, 16384) || !integer(a["low"], -63, 318) || !integer(a["high"], -63, 318) ||
            !integer(a["blend"], 0, 4) || !integer(a["opacity"], 0, 100) || !integer(a["feather"], 0, 50) ||
            ((a.contains("blendSmoothness") || a["blend"].toInt() == 4) &&
             !integer(a["blendSmoothness"], 0, 128)) ||
            ((a.contains("blendEdge") || a["blend"].toInt() == 4) && !integer(a["blendEdge"], 0, 1024)) ||
            !a["enabled"].isBool() || !a["id"].isString() || !a["name"].isString() ||
            !a["sourceName"].isString() || !a["maskName"].isString() ||
            (a.contains("librarySourceId") && !a["librarySourceId"].isString()) ||
            (a.contains("libraryOnly") && !a["libraryOnly"].isBool()))
            return fail();
        TerrainInstance i;
        i.id = a["id"].toString();
        if(a.contains("builtScale") && !a["builtScale"].isObject()) return fail();
        i.builtScale=a["builtScale"].toObject();
        if(i.builtScale.contains("domainTile")) {
            const auto t=i.builtScale.take("domainTile").toObject();
            const auto group=t["group"].toString();
            if(t.size()!=8 || t["version"]!=1 || group.isEmpty() || group.size()>80 ||
               !integer(t["width"],2,16384) || !integer(t["depth"],2,16384) ||
               !integer(t["columns"],1,2) || !integer(t["rows"],1,2) ||
               !integer(t["column"],0,1) || !integer(t["row"],0,1)) return fail();
            i.tile={group,t["width"].toInt(),t["depth"].toInt(),t["columns"].toInt(),
                    t["rows"].toInt(),t["column"].toInt(),t["row"].toInt()};
        }
        i.librarySourceId = a["librarySourceId"].toString();
        i.libraryOnly = a["libraryOnly"].toBool(false);
        for(auto key:{"sourceVersion","localBaseline"})
            if(a.contains(key) && !a[key].isString())return fail();
        i.sourceVersion=a["sourceVersion"].toString();
        i.localBaseline=a["localBaseline"].toString();
        if(a.contains("boundVolumes") && !a["boundVolumes"].isArray())return fail();
        for(auto id:a["boundVolumes"].toArray()) {
            const auto key=id.toString();
            if(key.isEmpty() || key.size()>80 || i.boundVolumes.size()>=512 || i.boundVolumes.contains(key))return fail();
            i.boundVolumes.append(key);
        }
        if(a.contains("terrainBundle") && !a["terrainBundle"].isObject())return fail();
        i.terrainBundle=a["terrainBundle"].toObject();
        i.name = a["name"].toString();
        i.sourceName = a["sourceName"].toString();
        i.maskName = a["maskName"].toString();
        i.image = images[a["image"].toInt()];
        if (a["mask"].toInt() >= 0)
            i.mask = images[a["mask"].toInt()];
        for (auto key : {"original", "region", "coverage"}) {
            if (a.contains(key) && !integer(a[key], -1, int(images.size())-1)) return fail();
            int n = a[key].toInt(-1);
            if (n >= 0) {
                if (QString(key) == "original") i.original = images[n];
                else if (QString(key) == "region") i.region = images[n];
                else i.coverage = images[n];
            }
        }
        if (a.contains("channels")) {
            auto values=a["channels"].toArray();
            if (values.size()!=int(i.channels.size())) return fail();
            for (int k=0;k<values.size();++k) {
                if (!integer(values[k],-1,int(images.size())-1)) return fail();
                int n=values[k].toInt();
                if (n>=0) i.channels[k]=images[n];
            }
        }
        if (a.contains("snow")) {
            const auto snow=a["snow"].toObject();
            if (snow.size()!=3 || snow["version"]!=1) return fail();
            auto field=[&](const char *key,TerrainInstance::Image &dst) {
                if (!integer(snow[key],-1,int(images.size())-1)) return false;
                int idx=snow[key].toInt();
                if(idx<0) return true;
                dst=images[idx];
                return dst && dst->width==i.image->width && dst->depth==i.image->depth;
            };
            if(!field("depth1024",i.snowDepth) || !field("coverage",i.snowCover)) return fail();
        }
        if (a.contains("namedMasks")) {
            const auto fields=a["namedMasks"].toObject();
            if (!a["namedMasks"].isObject() || fields.size()>MaxNamedMasks) return fail();
            for (auto it=fields.begin();it!=fields.end();++it) {
                if (!validMaskName(it.key()) || !integer(it.value(),0,int(images.size())-1)) return fail();
                i.namedMasks[it.key()]=images[it.value().toInt()];
            }
        }
        if (a.contains("material")) {
            const auto data=a["material"].toObject();
            const auto fields=data["fields"].toArray();
            if(data.size()!=2 || data["version"]!=1 || fields.size()!=int(i.material.size()))return fail();
            for(int k=0;k<fields.size();++k) {
                if(!integer(fields[k],-1,int(images.size())-1))return fail();
                if(fields[k].toInt()<0)continue;
                const auto &field=images[fields[k].toInt()];
                if(!field || field->width!=i.image->width || field->depth!=i.image->depth)return fail();
                i.material[k]=field;
            }
            if((i.material[6] || i.material[7] || i.material[8]) && !i.hasAlbedo())return fail();
        }
        if (a.contains("draft") && !a["draft"].isObject()) return fail();
        i.draft=a["draft"].toObject();
        i.recipe = a["recipe"].toObject();
        if (a.contains("recipe") && !a["recipe"].isObject()) return fail();
        if(i.tiled() && i.id!=i.tile.group) {
            const auto offset=size_t(i.tile.row*i.tile.columns+i.tile.column);
            if(!i.recipe.isEmpty() || !offset || next.size()<offset ||
               next[next.size()-offset].id!=i.tile.group)return fail();
            i.recipe=next[next.size()-offset].recipe;
        }
        i.x = a["x"].toInt();
        i.z = a["z"].toInt();
        i.width = a["width"].toInt();
        i.depth = a["depth"].toInt();
        i.low = a["low"].toInt();
        i.high = a["high"].toInt();
        i.blend = a["blend"].toInt();
        i.opacity = a["opacity"].toInt();
        i.feather = a["feather"].toInt();
        i.blendSmoothness = a["blendSmoothness"].toInt(16);
        i.blendEdge = a["blendEdge"].toInt(16);
        i.enabled = a["enabled"].toBool();
        if (a.contains("inverted") && !a["inverted"].isBool())
            return fail();
        i.inverted = a["inverted"].toBool(false);
        for (const auto &key : {"y", "rotationX", "rotationY", "rotationZ", "scaleX", "scaleY", "scaleZ"})
            if (a.contains(key) && !integer(a[key], -10000, 10000))
                return fail();
        i.y = a["y"].toInt();
        i.rotationX = a["rotationX"].toInt();
        i.rotationY = a["rotationY"].toInt();
        i.rotationZ = a["rotationZ"].toInt();
        i.scaleX = a["scaleX"].toInt(100);
        i.scaleY = a["scaleY"].toInt(100);
        i.scaleZ = a["scaleZ"].toInt(100);
        for (auto key : {"previewEdge","buildEdge","sampleX","sampleZ"})
            if (a.contains(key) && !integer(a[key],-2000000,2000000)) return fail();
        i.previewEdge=a["previewEdge"].toInt(192);
        i.buildEdge=a["buildEdge"].toInt();
        i.sampleX=a["sampleX"].toInt();
        i.sampleZ=a["sampleZ"].toInt();
        if(!i.builtScale.isEmpty()) {
            if(i.width<1 || i.width>16384 || i.depth<1 || i.depth>16384 ||
               i.low < -63 || i.high>318 || i.low>i.high)return fail();
            const auto geometry=i.sampling(0);
            if(i.builtScale.size()!=geometry.size()) return fail();
            for(auto it=geometry.begin();it!=geometry.end();++it)
                if(!integer(i.builtScale[it.key()],-30000000,30000000))return fail();
            if (!i.image || i.builtScale["nx"]!=i.image->width || i.builtScale["nz"]!=i.image->depth) return fail();
        }
        upgradeTerrainGraph(i);
        next.push_back(std::move(i));
    }
    if (!validateTerrain(next, error))
        return false;
    out = std::move(next);
    return true;
}
} // namespace wb
