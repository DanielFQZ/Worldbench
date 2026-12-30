// Included by EditorSharedLibrary.cpp. A source card is always a portable
// snapshot. Loading the card for editing must not instantiate its ranges.
#include <QUuid>
namespace {
using Ground=wb::TerrainInstance;
QString terrainKey() {return QUuid::createUuid().toString(QUuid::Id128);}
QString terrainSourceKey(const Ground &t) {return t.librarySourceId.isEmpty()?t.id:t.librarySourceId;}
QString cardVersion(const QJsonObject &row) {return row["terrainVersion"].toString(row["record"].toString());}

// Comparing a placed snapshot must be cheap during a drag. Pixel grids are
// immutable. Weak cache keys invalidate on release, even if addresses repeat.
QByteArray gridDigest(const Ground::Image &grid) {
    if(!grid)return {};
    using Weak=std::weak_ptr<const wb::HeightmapData>;
    thread_local std::map<Weak,QByteArray,std::owner_less<Weak>> digests;
    if(auto it=digests.find(grid); it!=digests.end())return it->second;
    if(digests.size()>1024)std::erase_if(digests,[](auto &v){return v.first.expired();});
    auto data=QByteArrayView(reinterpret_cast<const char *>(grid->values.data()),qsizetype(grid->values.size()*2));
    return digests[grid]=QCryptographicHash::hash(data,QCryptographicHash::Sha256);
}
QByteArray brushDigest(const Ground &t) {
    using Weak=std::weak_ptr<const wb::TerrainEdits>;
    thread_local std::map<Weak,QByteArray,std::owner_less<Weak>> digests;
    if(!t.edits)return {};
    if(auto it=digests.find(t.edits);it!=digests.end())return it->second;
    if(digests.size()>128)std::erase_if(digests,[](auto &v){return v.first.expired();});
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if(t.edits) {
        auto addPair=[&](qint64 a,qint64 b) {
            const qint64 words[]{a,b};
            hash.addData(QByteArrayView(reinterpret_cast<const char *>(words),sizeof(words)));
        };
        addPair(t.edits->width,t.edits->depth);
        // Sparse pages iterate in hash order, which can change on disk.
        std::vector<std::pair<qint64,qint64>> pairs;
        for(auto [k,v]:t.edits->heights)pairs.emplace_back(k,v);
        for(auto [k,v]:t.edits->cells)pairs.emplace_back(k,v);
        std::sort(pairs.begin(),pairs.end());
        for(auto [k,v]:pairs)addPair(k,v);
    }
    return digests[t.edits]=hash.result();
}
QString terrainAssetDigest(Ground t,const wb::CreationState *scene=nullptr) {
    const QVector3D origin(t.x,t.y,t.z);
    t.id.clear();t.name.clear();t.librarySourceId.clear();t.libraryOnly=false;
    t.sourceVersion.clear();t.localBaseline.clear();
    t.x=t.y=t.z=0;t.rotationX=t.rotationY=t.rotationZ=0;
    t.enabled=true;
    t.recipe.remove("id");t.draft.remove("id");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    auto add=[&](const QJsonObject &v){hash.addData(QJsonDocument(v).toJson(QJsonDocument::Compact));};
    add(wb::saveTerrain({t},false));
    for(const auto &grid:t.rasters())hash.addData(gridDigest(grid));
    hash.addData(brushDigest(t));
    if(scene && !t.boundVolumes.isEmpty()) {
        QSet<QString> used;
        for(auto v:scene->volumes)if(t.boundVolumes.contains(v.id)) {
            v.min-=origin;v.max-=origin;
            add(v.toJson());
            if(!used.contains(v.graphId)) {
                if(const auto *g=wb::libraryGraph(*scene,v.graphId)) {
                    auto graph=g->toJson();graph.remove("name");
                    add(graph);
                }
                used.insert(v.graphId);
            }
        }
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool nearbyRange(const wb::PcgVolume &v,const Ground &t,const std::vector<Ground> &terrains) {
    // Group ownership is independent of sourceId, which controls sampling.
    // Never claim a neighbouring instance's unbound material or scatter range.
    for(const auto &other:terrains)
        if(!other.libraryOnly && t.id!=other.id && other.boundVolumes.contains(v.id))return false;
    if(v.scope=="scene")return false;
    if(!v.sourceId.isEmpty())return v.sourceId==t.id;
    if(!t.boundVolumes.isEmpty())return t.boundVolumes.contains(v.id);
    const auto p=(v.min+v.max)*.5f;
    return t.bounds().contains(p.x(),p.z());
}
bool packTerrain(Ground &source,Ground &placed,const wb::World &world,QString &error) {
    const auto &state=world.creation;
    wb::CreationState snapshot;
    QStringList graphs,assets;
    const QVector3D origin(placed.x,placed.y,placed.z);
    QStringList ids;
    for(auto v:state.volumes) {
        if(!nearbyRange(v,placed,world.heights.instances))continue;
        ids.append(v.id);
        v.min-=origin;v.max-=origin;
        if(!v.sourceId.isEmpty())v.sourceId=source.id;
        if(v.seedDomain.isEmpty())v.seedDomain=v.id;
        if(!graphs.contains(v.graphId)) {
            auto *g=wb::libraryGraph(state,v.graphId);
            if(!g) {error="组合范围的图不存在";return false;}
            snapshot.graphs.push_back(*g);
            graphs.append(v.graphId);
            assets.append(wb::scatterReferences(*g));
        }
        snapshot.volumes.push_back(v);
    }
    for(const auto &asset:state.assets)if(assets.contains(asset.id))snapshot.assets.push_back(asset);
    for(const auto &m:state.caveMarkers)if(assets.contains(m.assetId))snapshot.caveMarkers.push_back(m);
    if(!wb::validateCreation(snapshot,error))return false;
    placed.boundVolumes=ids;
    if(!ids.isEmpty())source.terrainBundle=wb::saveCreation(snapshot);
    return true;
}
bool unpackTerrain(Ground &placed,wb::CreationState &state,QString &error,
                   const QStringList &prior={}) {
    const auto bundle=std::exchange(placed.terrainBundle,QJsonObject{});
    placed.boundVolumes.clear();
    if(bundle.isEmpty())return true;
    wb::CreationState snapshot;
    if(!wb::loadCreation(bundle,snapshot,error))return false;
    if(snapshot.volumes.empty() || snapshot.volumes.size()>512) {
        error="地形组合的范围数量无效";return false;
    }
    // Keep dependencies outside the artist's main shelf while preserving
    // their individual graph editors, library links and ordinary undo rules.
    const auto folder=QStringLiteral("组合依赖");
    if(!state.folders.contains(folder))state.folders.append(folder);
    QHash<QString,QString> remap;
    auto markers=[](const wb::CreationState &s,const QString &id) {
        std::vector<wb::CaveMarker> result;
        for(auto m:s.caveMarkers)if(m.assetId==id) {
            m.id.clear();m.assetId.clear();result.push_back(m);
        }
        return result;
    };
    QSet<QString> reused;
    for(auto &asset:snapshot.assets) {
        // Structure sources are immutable for the purposes of scatter. Compare
        // both model geometry and cave annotations before sharing a reference.
        for(auto existing:state.assets) {
            const auto key=existing.id;
            existing.id=asset.id;existing.name=asset.name;
            if(existing==asset && markers(state,key)==markers(snapshot,asset.id)) {
                remap[asset.id]=key;
                reused.insert(asset.id);
                break;
            }
        }
        if(reused.contains(asset.id))continue;
        remap[asset.id]=terrainKey();
        asset.id=remap.value(asset.id);
        state.assetFolders[asset.id]=folder;
        state.assets.push_back(std::move(asset));
    }
    for(auto &marker:snapshot.caveMarkers) {
        if(reused.contains(marker.assetId))continue;
        marker.assetId=remap.value(marker.assetId);
        marker.id=terrainKey();
        state.caveMarkers.push_back(std::move(marker));
    }
    for(auto &g:snapshot.graphs) {
        const auto original=g.id;
        remap[g.id]=terrainKey();
        g.id=remap.value(g.id);
        for(auto &n:g.nodes)if(n.type=="output_scatter") {
            auto &p=n.parameters;
            if(!p["assetId"].toString().isEmpty())p["assetId"]=remap.value(p["assetId"].toString());
            if(p.contains("assets")) {
                QJsonArray choices;
                for(auto item:p["assets"].toArray()) {
                    auto a=item.toObject();
                    a["id"]=remap.value(a["id"].toString());
                    choices.append(a);
                }
                p["assets"]=choices;
            }
        }
        // Restore may reuse the existing graph only for the same placement.
        // A new drop always receives an independently editable graph.
        for(const auto &key:prior)if(const auto *old=wb::libraryGraph(state,key)) {
            if(reused.contains(key))continue;
            auto comparison=*old;
            comparison.id=g.id;comparison.name=g.name;
            if(comparison==g){remap[original]=key;reused.insert(key);break;}
        }
        if(remap[original]!=g.id)continue;
        state.assetFolders[g.id]=folder;
        state.graphs.push_back(std::move(g));
    }
    const QVector3D origin(placed.x,placed.y,placed.z);
    for(auto &v:snapshot.volumes) {
        v.id=terrainKey();
        v.graphId=remap.value(v.graphId);
        if(!v.sourceId.isEmpty())v.sourceId=placed.id;
        v.min+=origin;v.max+=origin;
        placed.boundVolumes.append(v.id);
        state.volumes.push_back(std::move(v));
    }
    wb::resolveMappings(state);
    return wb::validateCreation(state,error);
}

bool checkSculptPalette(const Ground &t,const wb::World &from,const wb::World &to,QString &error) {
    if(t.edits)for(auto [key,block]:t.edits->cells) {
        if(block>=to.palette.size() || block>=from.palette.size() || from.palette[block]!=to.palette[block]) {
            error="笔刷方块表不同，不能安全放置。请另存不带雕刻的副本";return false;
        }
    }
    return true;
}
}

QVariantMap Editor::terrainLink(const wb::TerrainInstance &t) const {
    if(t.tiled()) {
        if(t.tile.group!=t.id)
            for(const auto &first:m_world.heights.instances)if(first.id==t.tile.group)return terrainLink(first);
        auto full=t;
        full.width=t.domainWidth();full.depth=t.domainDepth();full.tile={};
        return terrainLink(full);
    }
    const auto id=terrainSourceKey(t);
    const auto row=m_sharedCatalog["entries"].toObject()[id].toObject();
    const bool local=!t.draft.isEmpty() || t.localBaseline.isEmpty() ||
                     t.localBaseline!=terrainAssetDigest(t,&m_world.creation);
    const bool remote=!t.sourceVersion.isEmpty() && cardVersion(row)!=t.sourceVersion;
    QStringList ranges;
    for(const auto &v:m_world.creation.volumes)if(nearbyRange(v,t,m_world.heights.instances))ranges<<v.name;
    const QString status=t.libraryOnly?"source":row.isEmpty()?"missing":
        t.sourceVersion.isEmpty()?"legacy":remote?(local?"conflict":"source_changed"):local?"local":"synced";
    return {{"id",id},{"name",row["name"].toString()},{"status",status},{"ranges",ranges},
            {"edits",bool(t.edits)},{"draft",!t.draft.isEmpty()},{"linked",id!=t.id},
            {"bound",t.boundVolumes},
            // Placement unpacks the source bundle into editable scene volumes.
            {"bundled",!t.terrainBundle.isEmpty() || !t.boundVolumes.isEmpty()}};
}

bool Editor::placeTerrainAsset(Ground t,const wb::World &payload,int x,int z,const QJsonObject &row) {
    QString error;
    if(!checkSculptPalette(t,payload,m_world,error)) {emit failure(error);return false;}
    t.librarySourceId=terrainSourceKey(t);
    t.libraryOnly=false;
    t.draft={};
    t.id="heightmap-"+terrainKey();
    t.x=x-(t.width-1)/2;t.z=z-(t.depth-1)/2;
    // Reuse every immutable plane. Do not merge the edits or the scene graphs.
    auto share=[&](auto &a,const auto &b){if(a && b && a!=b && *a==*b)a=b;};
    for(const auto &i:m_world.heights.instances)if(terrainSourceKey(i)==t.librarySourceId) {
        share(t.image,i.image);share(t.mask,i.mask);share(t.original,i.original);
        share(t.region,i.region);share(t.coverage,i.coverage);
        share(t.snowDepth,i.snowDepth);share(t.snowCover,i.snowCover);
        for(size_t k=0;k<t.channels.size();++k)share(t.channels[k],i.channels[k]);
        for(size_t k=0;k<t.material.size();++k)share(t.material[k],i.material[k]);
        for(auto it=t.namedMasks.begin();it!=t.namedMasks.end();++it)share(it.value(),i.namedMasks.value(it.key()));
        break;
    }
    auto creation=m_world.creation;
    if(!unpackTerrain(t,creation,error)){emit failure(error);return false;}
    t.sourceVersion=cardVersion(row);
    t.localBaseline=terrainAssetDigest(t,&creation);
    auto terrains=m_world.heights.instances;
    terrains.push_back(t);
    if(!commitCreation(std::move(creation),"放置地貌副本",&terrains))return false;
    m_world.heights.activeTarget=t.id;
    setSelectedNode(t.id);
    return true;
}

QString Editor::terrainAsset(const QString &id,const QString &operation,const QString &name,
                             bool includeEdits,bool bundle,bool confirm) {
    auto fail=[&](QString msg)->QString{emit failure(msg);return {};};
    if(commandBusy() || exportBusy() || generatingTerrain() || projectReadOnly() || m_terrainStart)
        return fail("请在可写场景中结束编辑和构建后再操作");
    auto locate=[&](const QString &key) {
        const auto &list=m_world.heights.instances;
        return int(std::find_if(list.begin(),list.end(),[&](const auto &t){return t.id==key;})-list.begin());
    };
    auto index=locate(id);
    if(index>=int(m_world.heights.instances.size()) || m_world.heights.instances[index].libraryOnly)
        return fail("请选择场景中的地形实例");
    const auto current=m_world.heights.instances[index];
    if(operation=="edit_instance") {
        if(current.tiled() && current.tile.group!=id)return fail("请从首片编辑共用地形图");
        return id;
    }
    if(current.tiled())return fail("请先合并同域分片再操作源资产");
    if(!m_projectContentPath.isEmpty() && libraryScope()!="project")return fail("请先切回项目资产库");
    const bool saveAs=operation=="save_as",restore=operation=="restore";
    const QString key=saveAs?terrainKey():terrainSourceKey(current);
    if(operation=="edit_source") {
        if(key==id)return fail("旧地形的实例与原件共用标识，请先另存为新资产");
        return prepareLibraryAsset(key)?key:QString{};
    }
    if(!saveAs && !restore && operation!="apply")return fail("未知地形资产操作");
    if(saveAs && !wb::SharedLibrary::validName(name.trimmed()))return fail("请输入有效的地形资产名称");
    if(!restore && (!current.draft.isEmpty() || current.scalePending(m_world.seaLevel)))
        return fail("请先构建当前地形，完成后再写入资产");
    QString error;
    wb::World disk;
    QJsonObject row;
    if(!saveAs) {
        if(key==id && !restore)return fail("旧地形的实例与原件共用标识，请先另存为新资产");
        wb::SharedLibrary store(m_sharedLibraryPath);
        if(!store.read(error) || !store.load(key,disk,error))return fail(error);
        row=store.entries()[key].toObject();
        if(row["record"]!=m_sharedCatalog["entries"].toObject()[key].toObject()["record"])
            return fail("源资产已变化，请刷新资产库后检查版本");
        if(disk.heights.instances.size()!=1 || disk.heights.instances.front().id!=key)
            return fail("地形源资产内容不完整");
        const auto &src=disk.heights.instances.front();
        if(!checkSculptPalette(src,disk,m_world,error))return fail(error);
        if(!src.draft.isEmpty() || m_savedTerrainDrafts.contains(key))
            return fail("源资产有未构建的草稿，请先完成构建或另存为新资产");
        if(!restore) {
            if(!current.sourceVersion.isEmpty() && cardVersion(row)!=current.sourceVersion)
                return fail("源资产已更新。请另存本地副本或还原后再修改");
            if(current.sourceVersion.isEmpty() && !confirm)return fail("旧工程缺少同步记录，请确认覆盖源资产或另存副本");
            if(!prepareLibraryAsset(key))return {};
            index=locate(id);
        } else if(!confirm && (current.localBaseline.isEmpty() ||
                  current.localBaseline!=terrainAssetDigest(current,&m_world.creation)))
            return fail("还原会替换本地修改，请确认或另存本地副本");
    }
    auto terrains=m_world.heights.instances;
    auto &placed=terrains[index];
    auto state=m_world.creation;
    if(restore) {
        auto src=disk.heights.instances.front();
        src.libraryOnly=false;src.id=id;src.name=current.name;
        src.librarySourceId=current.librarySourceId;
        src.x=current.x;src.y=current.y;src.z=current.z;
        src.rotationX=current.rotationX;src.rotationY=current.rotationY;src.rotationZ=current.rotationZ;
        src.scaleX=current.scaleX;src.scaleY=current.scaleY;src.scaleZ=current.scaleZ;
        src.enabled=current.enabled;
        QStringList prior;
        std::erase_if(state.volumes,[&](const auto &v){
            if(!current.boundVolumes.contains(v.id) || (!v.sourceId.isEmpty() && v.sourceId!=id))return false;
            prior<<v.graphId;
            return true;
        });
        if(!unpackTerrain(src,state,error,prior))return fail(error);
        src.sourceVersion=cardVersion(row);
        src.localBaseline=terrainAssetDigest(src,&state);
        if(!includeEdits)src.edits=current.edits;
        placed=std::move(src);
        return commitCreation(std::move(state),"还原为源资产",&terrains)?key:QString{};
    }
    auto source=current;
    source.id=key;source.name=saveAs?name.trimmed():row["name"].toString();
    source.libraryOnly=true;source.librarySourceId.clear();
    source.boundVolumes.clear();source.terrainBundle={};
    source.sourceVersion.clear();source.localBaseline.clear();
    if(!includeEdits)source.edits.reset();
    if(bundle && !packTerrain(source,placed,m_world,error))return fail(error);
    if(!bundle)placed.boundVolumes.clear();
    placed.librarySourceId=key;
    placed.sourceVersion=terrainAssetDigest(source);
    auto baseline=placed;
    baseline.edits=source.edits;
    placed.localBaseline=terrainAssetDigest(baseline,&state);
    if(saveAs)terrains.push_back(std::move(source));
    else terrains[locate(key)]=std::move(source);
    if(!commitCreation(std::move(state),saveAs?"另存为新地形资产":"应用到地形源资产",
                       &terrains,saveAs?key:QString{}))return {};
    return key;
}
