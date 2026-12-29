// Map operations execute on a private copy. Only the GUI thread installs it.
#include "core/MapMarkers.h"
#include <QtConcurrent>
#include <QUuid>
#include <QJsonArray>
#include <QJsonDocument>

namespace {
QJsonObject mapRectangle(int x,int z,int w,int d,int number) {
    return {{"id",number ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString("legacy")},
            {"name",QString("分区 %1").arg(std::max(1,number))},{"x",x},{"z",z},{"width",w},{"depth",d},
            {"extend",true},{"unloaded",false}};
}
bool shiftCrust(wb::World &world,int level,bool whole,QString &error) {
    auto &h=world.heights;
    const int dy=level-h.baseHeight;
    if (!dy) return true;
    if (world.imported || h.dense) {
        error="导入存档使用固定方块高度，无法整体调整地壳";
        return false;
    }
    auto fail=[&]() {error="调整后存在超出世界高度的内容，请缩小移动距离";return false;};
    if (level < -63 || level>318 || (!h.flat && (level-h.variation<-63 || level+h.variation>318))) return fail();
    if (h.foundation && (level+h.foundation->heights.minimum()<-63 || level+h.foundation->heights.maximum()>318))
        return fail();
    h.baseHeight=level;
    if (whole) {
        for (auto &i:h.instances) if(!i.libraryOnly && i.effectiveBlend()!=1) {
            i.y+=dy;
            if (i.y < -10000 || i.y>10000) return fail();
            if (i.enabled && i.image) {
                const auto transform=i.localToWorld();
                const float low=i.low+(i.edits?i.edits->minimum:0);
                const float high=i.high+(i.edits?i.edits->maximum:0);
                for(float x:{0.f,float(i.width-1)}) for(float z:{0.f,float(i.depth-1)})
                    for(float y:{low,high}) {
                        const auto p=transform.map(QVector3D(x,y,z));
                        if (p.y() < -63.5 || p.y()>=318.5) return fail();
                    }
            }
        }
        auto shiftCells=[&](auto &pages,int width,int depth) {
            std::decay_t<decltype(pages)> shifted(width,depth);
            const auto plane=uint64_t(width)*depth;
            for(const auto &[key,value]:pages) {
                int y=int(key/plane)-64+dy;
                if (y< -63 || y>319) return false;
                shifted[uint64_t(y+64)*plane+key%plane]=value;
            }
            pages=std::move(shifted);
            return true;
        };
        if (!shiftCells(world.overrides,world.width,world.depth) ||
            !shiftCells(world.terrainOverrideKeys,world.width,world.depth)) return fail();
        if(h.foundation && !h.foundation->cells.empty()) {
            auto e=std::make_shared<wb::TerrainEdits>(*h.foundation);
            if(!shiftCells(e->cells,e->width,e->depth)) return fail();
            h.foundation=std::move(e);
        }
        auto &c=world.creation;
        for(auto &v:c.volumes) {v.min.setY(v.min.y()+dy);v.max.setY(v.max.y()+dy);}
        for(auto &p:c.presets) {
            p.position.setY(p.position.y()+dy);
            if (p.position.y() < -64 || p.position.y()>319) return fail();
            const auto it=std::find_if(c.assets.begin(),c.assets.end(),[&](auto &a){return a.id==p.assetId;});
            if(it!=c.assets.end() && p.enabled) {
                const auto transform=wb::placementMatrix(p);
                for(const auto &b:it->blocks) {
                    const auto y=transform.map(QVector3D(b.x,b.y,b.z)-it->pivot).y();
                    if(y< -64.5 || y>=319.5) return fail();
                }
            }
        }
        for(auto &n:c.roadNodes) {
            n.position.setY(n.position.y()+dy);
            if (!n.followTerrain && (n.position.y() < -63 || n.position.y()>319)) return fail();
        }
        for(auto &n:c.waterNodes) {
            n.position.setY(n.position.y()+dy);
            if(n.basin && (n.position.y()< -63 || n.position.y()>319)) return fail();
        }
        for(auto &b:c.bedEdits) {
            b.height+=dy;
            if(b.reference!=-9999) b.reference+=dy;
            if(b.height< -63 || b.height>318 || (b.reference!=-9999 && (b.reference< -63 || b.reference>318)))return fail();
        }
        auto markers=world.layout["markers"].toArray();
        for(int j=0;j<markers.size();++j) {
            auto m=markers[j].toObject();
            if(m["kind"]=="spawn" && m["y"].isDouble()) {
                m["y"]=m["y"].toInt()+dy;
                markers[j]=m;
            }
        }
        if(!markers.isEmpty()) world.layout["markers"]=markers;
        if(!wb::validateMapMarkers(world.layout,error)) return false;
    }
    world.refreshTerrainCells();
    world.generated.reset();
    return world.rebuildCreation(error);
}
}
QVariantMap Editor::mapLayout() const {
    auto obj=m_world.layout;
    if(obj["regions"].toArray().isEmpty())
        obj["regions"]=QJsonArray{mapRectangle(m_world.originX,m_world.originZ,m_world.width,m_world.depth,0)};
    if(!obj.contains("outside"))obj["outside"]="void";
    if(!obj.contains("markers"))obj["markers"]=QJsonArray{};
    if(!obj.contains("seed64"))obj["seed64"]=QString::number(m_world.seed);
    return obj.toVariantMap();
}
bool Editor::initializeSceneLayout(wb::World &w,const QVariantMap &options,QString &error) {
    const int nx=options.value("nx",1).toInt(),nz=options.value("nz",1).toInt();
    if(nx<=0 || nz<=0 || nx>128 || nz>128 || w.width%(nx*16) || w.depth%(nz*16)) {
        error="每个分区的尺寸必须是 16 格的整数倍";
        return false;
    }
    QJsonArray regions;
    for(int z=0;z<nz;++z)for(int x=0;x<nx;++x)
        regions.append(mapRectangle(w.originX+x*(w.width/nx),w.originZ+z*(w.depth/nz),
                                    w.width/nx,w.depth/nz,1+x+z*nx));
    bool ok=false;
    const auto seed=options.value("seed64",QString::number(w.seed)).toString().toLongLong(&ok);
    if(!ok){error="请输入有效的 64 位整数种子";return false;}
    QJsonObject layout{{"regions",regions},{"outside",options.value("outside","ocean").toString()},
                       {"markers",QJsonArray{}},{"seed64",QString::number(seed)}};
    return w.applyLayout(layout,error);
}
bool Editor::createPartitionProject(const QUrl &parent,const QString &name,int width,int depth,
                                    int seed,int baseHeight,int seaLevel,const QVariantMap &options) {
    if(commandBusy() || exportBusy())return false;
    try {
        auto w=wb::World::create(wb::WorldOptions{width,seed,seaLevel,baseHeight,0,true,depth});
        QString error;
        if(!initializeSceneLayout(w,options,error)){emit failure(error);return false;}
        return writeDirectoryProject(parent,name,w,false);
    } catch(const std::exception &e){emit failure(QString::fromUtf8(e.what()));return false;}
}
bool Editor::updateMapLayout(const QVariantMap &next) {
    auto json=QJsonObject::fromVariantMap(next);
    if(json==QJsonObject::fromVariantMap(mapLayout()))return true;
    QString error;
    if(!wb::validateMapMarkers(json,error)){emit failure(error);return false;}
    const bool geometry=json["regions"]!=m_world.layout.value("regions") ||
                        json["outside"]!=m_world.layout.value("outside");
    auto spawn=[](const QJsonObject &layout) {
        for(const auto &marker:layout.value("markers").toArray())
            if(marker.toObject()["kind"]=="spawn")return marker.toObject();
        return QJsonObject{};
    };
    const bool checkSpawn=spawn(json)!=spawn(m_world.layout);
    return runMapChange(geometry?"编辑分区":"编辑场景标记",[json,checkSpawn](wb::World &w,QString &error) {
        return w.applyLayout(json,error) && (!checkSpawn || wb::validateMapSpawn(w,error));
    },geometry);
}
bool Editor::setCrustThickness(int thickness,bool whole) {
    if(thickness<1 || thickness>382 || commandBusy() || exportBusy())return false;
    if(crustThickness()==thickness)return true;
    return runMapChange("调整地壳厚度",[=](wb::World &w,QString &error){
        return shiftCrust(w,thickness-64,whole,error);
    },true);
}
void Editor::swapMapState(Entry &e,bool redo) {
    if(e.swapLayout) {
        m_world.layout.swap(*e.swapLayout);
        // Only a changed, visible biome footprint affects the rendered scene.
        // Keep selection and generated material, vegetation and terrain intact.
        if(m_world.refreshBiomeMarkers()) {
            ++m_revision;
            dirtyAll();
        }
        m_state=redo?e.after:e.before;
        m_status=(redo?"":"撤销 · ")+e.command.label;
        emit mapLayoutChanged();
        emit changed();
        return;
    }
    auto &other=*e.swapWorld;
    other.savedCamera=m_world.savedCamera;
    if(other.assets!=m_world.assets)other.setAssets(m_world.assets);
    other.resourcePaths=m_world.resourcePaths;
    other.resourceVersion=m_world.resourceVersion;
    std::swap(m_world,other);
    m_state=redo?e.after:e.before;
    ++m_epoch;
    ++m_revision;
    m_selection={};
    m_selectionOnly=false;
    m_previewX=std::clamp(m_previewX,m_world.originX,m_world.originX+m_world.width-1);
    m_previewZ=std::clamp(m_previewZ,m_world.originZ,m_world.originZ+m_world.depth-1);
    m_recentGenerations.clear();
    m_colorPages.clear();
    m_colorColumns.clear();
    m_farRegions.clear();
    m_scene=std::make_shared<wb::MeshScene>();
    refreshTerrainSolo();
    m_status=(redo?"":"撤销 · ")+e.command.label;
    dirtyAll();
    emit mapLayoutChanged();
    emit sceneChanged();
}
bool Editor::runMapChange(const QString &title,std::function<bool(wb::World &,QString &)> edit,bool background) {
    if(commandBusy() || exportBusy() || m_inspectionOnly)return false;
    auto next=std::make_shared<wb::World>(m_world);
    const auto rev=m_revision, epoch=m_epoch;
    auto work=[next,edit=std::move(edit)]() {
        QString error;
        try {
            if(!edit(*next,error) && error.isEmpty()) error="场景更新失败";
        } catch(const std::exception &e){error=QString::fromUtf8(e.what());}
        return error;
    };
    auto install=[this,next,title,rev,epoch,background](QString error) {
        m_mapBusy=false;
        if(rev!=m_revision || epoch!=m_epoch)error="场景已变化，已放弃过期的分区计算";
        if(!error.isEmpty()) {
            m_status=error;
            emit changed();emit mapChangeFinished(false);emit failure(error);
            return false;
        }
        Entry e{};
        e.command.label=title;
        e.before=m_state;e.after=m_nextState++;
        auto layoutCost=[](const QJsonObject &layout) {
            return size_t(QJsonDocument(layout).toJson(QJsonDocument::Compact).size());
        };
        e.retainedBytes=std::max(layoutCost(m_world.layout),layoutCost(next->layout));
        if(!background) {
            e.swapLayout=next->layout;
        } else {
            e.swapWorld=next;
            e.retainedBytes+=(m_world.generated!=next->generated?16ull*1024*1024:65536)
                +std::max(m_world.overrides.size(),next->overrides.size())*48;
            for(const auto &l:m_world.heights.layers)e.retainedBytes+=l.deltas->allocatedBytes();
            if(m_world.heights.foundation)e.retainedBytes+=m_world.heights.foundation->heights.allocatedBytes()
                +m_world.heights.foundation->cells.size()*48;
        }
        m_history.erase(m_history.begin()+m_cursor,m_history.end());
        m_history.push_back(std::move(e));
        trimHistory();
        swapMapState(m_history.back(),true);
        emit mapChangeFinished(true);
        return true;
    };
    if(!background)return install(work());
    m_mapBusy=true;m_status=title+"…";
    auto watcher=new QFutureWatcher<QString>(this);
    connect(watcher,&QFutureWatcherBase::finished,this,[watcher,install]{
        watcher->deleteLater();install(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
    emit changed();
    return true;
}
