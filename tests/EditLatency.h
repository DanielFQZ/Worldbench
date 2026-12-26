#pragma once
// Opt-in benchmark. Use only a disposable copy of an existing project.
static void editLatency(Editor &e,QQuickWindow *win,const QString &path,const QString &output) {
    auto *view=win->findChild<Viewport *>("voxelViewport");
    check(view && !QFile::exists(output),"viewport and new evidence path");
    auto metrics=view->renderMetrics();
    auto settle=[&]{
        check(QTest::qWaitFor([&]{return !e.commandBusy() && !e.meshBusy() &&
            metrics->renderedMeshRevision.load()==e.scene()->revision;},240000),"edit settled");
    };
    settle();
    check(e.open(QUrl::fromLocalFile(path)),"load benchmark copy");
    settle();
    const auto &w=e.world();
    const auto &state=w.creation;
    std::cout<<"loaded "<<w.width<<" PCG "<<state.volumes.size()<<" water "<<state.waterNodes.size()<<" roads "<<state.roadNodes.size()<<std::endl;
    auto it=std::find_if(w.heights.instances.begin(),w.heights.instances.end(),[](const auto &i){
        return i.enabled && !i.libraryOnly && i.width>=3000;
    });
    check(it!=w.heights.instances.end(),"4K instance");
    const auto terrain=*it;
    int x=terrain.x+terrain.width/2,z=terrain.z+terrain.depth/2;
    if(state.roadNodes.empty()){
        for(int i:{0,1}){
            QVariantMap changes{{"id",i?"edit-b":"edit-a"},{"position",QVariantList{x-20+40*i,64,z}}};
            check(e.creationEdit("add",{{"kind","structureRoadNodes"},{"changes",changes}}),"benchmark road");
            settle();
        }
        check(e.creationEdit("connectRoad",{{"from","edit-a"},{"to","edit-b"}}),"benchmark connection");
        settle();
        if(!state.assets.empty()){
            QVariantMap changes{{"blend","normal"},{"density",.1},{"assets",QVariantList{QVariantMap{{"assetId",state.assets.front().id},{"weight",1}}}}};
            check(e.creationEdit("roadSettings",{{"id","edit-a"},{"changes",changes}}),"road settings");
            settle();
        }
    }
    e.setSelectedNode(terrain.id);
    view->applyCamera({{"position",QJsonArray{x-100,w.height(x,z)+100,z}},{"yaw",90},{"pitch",-45}});
    settle();
    QElapsedTimer clock;
    clock.start();
    auto now=[&]{return clock.nsecsElapsed()/1e6;};
    QJsonObject report{{"pcg",int(state.volumes.size())},{"water",int(state.waterNodes.size())},{"roads",int(state.roadNodes.size())},{"width",terrain.width}};
    auto stats=[](std::vector<double> v){
        if(v.empty())return QJsonObject{};
        std::sort(v.begin(),v.end());
        return QJsonObject{{"n",int(v.size())},{"p95",v[size_t(.95*(v.size()-1))]},{"p99",v[size_t(.99*(v.size()-1))]},{"max",v.back()}};
    };
    for(int pass:{0,1}){
        std::vector<double> gaps,inputs,latency,feedback,activeGaps;
        size_t pendingPreview=0;
        bool interacting=true;
        std::vector<std::pair<uint64_t,double>> waiting;
        double last=now(),release=0,peak=0;
        int frames=view->frameCounter()->load(),queued=0,upload=0;
        QTimer timer;
        timer.setInterval(2);
        auto sample=[&]{
            const int next=view->frameCounter()->load();
            if(next!=frames){
                const auto t=now();
                if (interacting) activeGaps.push_back(t-last);
                gaps.push_back(t-last);last=t;frames=next;
                peak=std::max(peak,(metrics->residentKiB.load()+metrics->effectKiB.load())/1024.);
                upload=std::max(upload,metrics->uploadKiB.load());
                while (pendingPreview<waiting.size() && metrics->previewSourceRevision.load()>=waiting[pendingPreview].first)
                    feedback.push_back(t-waiting[pendingPreview++].second);
                while(!waiting.empty() && metrics->renderedSourceRevision.load()>=waiting.front().first){
                    if (pendingPreview) --pendingPreview;
                    latency.push_back(t-waiting.front().second);
                    waiting.erase(waiting.begin());
                }
            }
            queued=std::max(queued,int(waiting.size()));
        };
        QObject::connect(&timer,&QTimer::timeout,sample);
        timer.start();
        if(!pass){
            e.beginTerrainEdit();
            for(int i=1;i<=30;++i){
                const double start=now();
                e.setTerrainOption("x",terrain.x+i);
                inputs.push_back(now()-start);
                waiting.emplace_back(e.revision(),start);
                QTest::qWait(16);
            }
            const double start=now();
            e.endTerrainEdit();
            release=now()-start;
        }else{
            e.setTool(0); e.setRadius(12); e.setStrength(1);
            for(int i=0;i<10;++i){
                const double start=now();
                int px=x-15+3*i;
                const int py=w.brushHeight(px,z);
                e.beginStroke();
                e.stamp({true,px,py,z,{float(px),float(py),float(z)},{0,1,0},wb::Grass},false);
                e.endStroke(true);
                inputs.push_back(now()-start);
                waiting.emplace_back(e.revision(),start);
                check(!e.paintBlocked(),"next stroke unblocked");
                if(i<9)QTest::qWait(16);
            }
        }
        const double end=now();
        interacting=false;
        settle();
        sample();timer.stop();
        QJsonObject row{{"input",stats(inputs)},{"frame",stats(gaps)},{"revision_latency",stats(latency)},
            {"active_frame",stats(activeGaps)},{"feedback_latency",stats(feedback)},
            {"release_ms",release},{"settle_ms",now()-end},{"pending_revisions",queued},{"geometry_effects_mib",peak},{"max_frame_upload_kib",upload}};
        report[pass?"brush":"drag"]=row;
        std::cout<<QJsonDocument(row).toJson(QJsonDocument::Compact).constData()<<std::endl;
        QFile file(output);
        check(file.open(QIODevice::WriteOnly),"write metrics");
        file.write(QJsonDocument(report).toJson());
        if(!pass)check(std::any_of(w.heights.instances.begin(),w.heights.instances.end(),[&](const auto &v){return v.id==terrain.id && v.x==terrain.x+30;}),"drag committed");
    }
    const auto final=w.heights;
    e.undo();settle();
    check(!(w.heights==final),"undo one stroke");
    e.redo();settle();
    check(w.heights==final,"redo restores final state");
    if (QCoreApplication::arguments().contains("--check-edit-roundtrip")) {
        e.setTool(-1);
        e.setSelectedNode(terrain.id);
        for (int shift:{31,32}) {
            e.beginTerrainEdit();
            check(e.terrainEditing(),"immediate next drag");
            e.setTerrainOption("x",terrain.x+shift);
            e.endTerrainEdit();
        }
        check(!e.paintBlocked() && e.assetBusy(),"brush available during terrain generation");
        e.setTool(0);
        const int h=w.brushHeight(x,z);
        e.beginStroke();
        e.stamp({true,x,h,z,{float(x),float(h),float(z)},{0,1,0},wb::Grass},false);
        e.endStroke(true);
        const auto latest=w.heights;
        settle();
        check(w.heights==latest && !(latest==final),"fresh brush and transform survive late results");
        e.undo();settle();
        check(!(w.heights==latest),"last brush has independent history");
        e.redo();settle();
        check(w.heights==latest,"redo latest brush");
        const int savedY=w.brushHeight(x,z);
        const auto copy=QUrl::fromLocalFile(output+".wbench");
        check(e.save(copy),"save edited map");
        settle();
        check(e.open(copy),"reopen edited map");
        settle();
        check(w.brushHeight(x,z)==savedY && w.creation.roadNodes.size()>=2 &&
              std::any_of(w.heights.instances.begin(),w.heights.instances.end(),[&](const auto &i){
                  return i.id==terrain.id && i.x==terrain.x+32;
              }),"saved terrain and connected roads survive reopen");
    }
    std::cout<<"edit latency verified"<<std::endl;
}
