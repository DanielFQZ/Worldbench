#pragma once
#include <QElapsedTimer>
#include <QJsonDocument>

// Opt-in renderer comparison on a copy produced by --road-latency --save-benchmark
// or an unmodified SeamAtlas-12K copy (--seam-atlas).
// An independent process per backend ensures that a previous frame cannot be reused.
template<class Check>
static void rendererBenchmark(Editor &e, Viewport *v, QQuickWindow &window, const QString &source,
                              const QString &folder, Check check) {
    const int mode = qEnvironmentVariableIntValue("WB_DX12_INTEROP");
    const bool present = qEnvironmentVariableIntValue("WB_DX12_PRESENT") == 1 && mode;
    check(QFileInfo(source).isFile() && !folder.isEmpty() && !QFileInfo::exists(folder) &&
          QDir().mkpath(folder), "fresh renderer evidence directory");
    const QDir dir(folder);
    const auto args = QCoreApplication::arguments();
    const bool atlas = args.contains("--seam-atlas");
    check(!atlas || !args.contains("--build-scene"), "the atlas uses its original terrain");
    const int at = args.indexOf("--reference");
    const auto reference = at < 0 ? QString{} : args.value(at+1);
    check(at < 0 || (!reference.isEmpty() && QDir(reference).exists() &&
                      QDir(reference).canonicalPath() != dir.canonicalPath()), "separate reference frames");
    auto path = source;
    if (QCoreApplication::arguments().contains("--build-scene")) {
        wb::World w;
        QString error;
        check(wb::loadProject(path, w, error), "load mixed project");
        check(w.width == 8192 && w.depth == 8192 && !w.creation.roadEdges.empty() &&
              !w.creation.waterEdges.empty() && !w.creation.volumes.empty(), "mixed 8K inputs");
        const auto &a = w.creation.roadNodes.front().position;
        const int x = qRound(a.x()) + 32, z = qRound(a.z()) + 86;
        int h = w.seaLevel+5;
        for (int i=-20; i<=20; ++i) for (int k=-12; k<=18; ++k) {
            const int px=x+i, pz=z+k;
            h = std::max(h, w.columnTop(px,pz,w.height(px,pz)) + 6);
            if (const auto *c=w.channel(w.column(px,pz))) h=std::max(h,c->curtain+6);
        }
        check(h < wb::World::MaxY-32, "gallery height budget");
        const auto snow = w.intern({"minecraft:snow_block",{}});
        const auto ice = w.intern({"minecraft:ice",{}});
        const auto lava = w.intern({"minecraft:lava",{{"level","0"}}});
        const auto lamp = w.intern({"minecraft:sea_lantern",{}});
        const auto glow = w.intern({"minecraft:glowstone",{}});
        const auto leaves = w.intern({"minecraft:oak_leaves",{}});
        auto set = [&](int dx,int dy,int dz,wb::Block b) { w.setBlock(x+dx,h+dy,z+dz,b); };
        for (int i=-20;i<=20;++i) for (int k=-12;k<=18;++k) {
            set(i,-1,k,wb::Stone);
            const bool pool = k>=1 && k<=7 && std::abs(i)>1 && std::abs(i)<10;
            set(i,0,k,pool ? (i < 0 ? lava : wb::Water) : snow);
            if (k==-10 || std::abs(i)==20) for (int j=1;j<=10;++j) set(i,j,k,wb::Stone);
        }
        for (int i=-17;i<=17;++i) for (int j=1;j<=8;++j) {
            set(i,j,-9,(j==5 && i%6==0) ? (i<0 ? glow : lamp) : wb::Stone);
            if (std::abs(i)>=4 && std::abs(i)<=10 && j<6)
                set(i,j,-3,i<0 ? ice : wb::Glass);
            if (std::abs(i)>=14 && j<7) set(i,j,1,leaves);
        }
        // Thin struts behind transparent panes expose depth-ordering errors.
        for (int i=-12;i<=12;i+=3)
            for (int j=1;j<=7;++j) set(i,j,-6,j==7 ? lamp : wb::Stone);
        w.savedCamera = {{"position",QJsonArray{x,h+9,z+17}},{"yaw",0},{"pitch",-20}};
        path = dir.filePath("FourContinents-Renderer-8K.wbench");
        check(wb::saveProject(path,w,error), "write gallery project");
    }
    window.resize(1280,720);
    v->setSize({1280,720});
    v->setShowInstanceIcons(false);
    v->setMotionBlur(false);
    v->setScreenGI(true);
    v->setNavigationScale(false);
    v->setAntialiasing(false);
    v->setBlockGrid(false);
    v->setRenderScale(100);
    const auto metrics = v->renderMetrics();
    auto settle = [&] {
        check(QTest::qWaitFor([&] { return !e.assetBusy() && !e.meshBusy(); },240000), "settle mixed scene");
    };
    settle();
    check(e.open(QUrl::fromLocalFile(path)), "open renderer benchmark");
    settle();
    e.setSelectedNode({});
    const auto &w = e.world();
    const auto &s = w.creation;
    const bool samples = args.contains("--terrain-gallery");
    if (samples) {
        const int plots=int(wb::terrainCatalog().size());
        check(!atlas && w.generated && int(s.volumes.size())==plots && int(w.heights.instances.size())==plots &&
              w.width==2080 && w.depth==208*((plots+9)/10), "complete terrain gallery");
    } else {
        check(w.generated && !s.volumes.empty() && !s.waterNodes.empty(), "benchmark scene intact");
    }
    QJsonObject report{{"mode",mode},{"renderer_mode",v->rendererMode()},{"width",w.width},{"depth",w.depth},
        {"pcg",int(s.volumes.size())},
        {"water_nodes",int(s.waterNodes.size())},{"roads",int(s.roadNodes.size())},
        {"objects",int(w.generated->objects.size())},{"scatter",int(w.generated->scatterPoints.size())}};
    const bool trace = present && qEnvironmentVariableIntValue("WB_DX12_RAYTRACING") == 1;
    check(!trace || v->rendererMode()==2, "DXR must be requested in the viewport");
    report["dxr"] = trace;
    int fallbackCount = 0;
    auto capture = [&](QString name,int x,int y,int z,int yaw,int pitch,bool night=false,bool water=true) {
        check(e.setEnvironment({{"enabled",true},{"night",night},{"cloudSpeed",0},{"waterWaves",false},
                                {"water",water},{"shadows",true},{"waterReflections",true}}), "fixed atmosphere");
        const QJsonObject camera{{"position", QJsonArray{x,y,z}}, {"yaw",yaw}, {"pitch",pitch}};
        const int first = v->frameCounter()->load();
        v->applyCamera(camera);
        v->update();
        QTest::qWait(150);
        settle();
        QElapsedTimer clock;
        clock.start();
        uint64_t peak=0, firstWater=0, settledWater=0;
        int consecutive=0, sampled=-1;
        const auto ready = QTest::qWaitFor([&] {
            v->update();
            peak = std::max(peak,metrics->sharedUploadBytes.load());
            const int frame = v->frameCounter()->load();
            if (frame==sampled) return false;
            sampled=frame;
            const bool current = !e.meshBusy() && !metrics->uploadPending.load() &&
                (!atlas || (!e.scene()->provisional && !v->navigatingRays())) &&
                metrics->renderedMeshRevision.load()==e.scene()->revision && frame>first+1;
            const bool displayed = !present || (metrics->sharedActive.load() &&
                metrics->sharedToken.load()==metrics->sharedOutputToken.load() && metrics->sharedComplete.load() &&
                (!trace || !metrics->rayPending.load()));
            // Water draws accumulate across camera changes. Measure only
            // successive complete frames after this camera has settled.
            const auto waterDraws=metrics->sharedWater.load();
            if (!current || !displayed || !consecutive || waterDraws<firstWater) firstWater=waterDraws;
            settledWater=waterDraws-firstWater;
            consecutive = current && displayed ? consecutive+1 : 0;
            return consecutive>=3 || (current && metrics->sharedFrameDropped.load() && clock.elapsed()>5000);
        }, 45000);
        const bool complete = ready && consecutive>=3;
        if (!complete) ++fallbackCount;
        const auto image = window.grabWindow();
        check(!image.isNull() && image.save(dir.filePath(name+".png")), "save frame");
        int dark=0, light=0, lo=255, hi=0, count=0;
        double luminance=0;
        for (int row=0;row<image.height();row+=4)
            for (int col=0;col<image.width();col+=4) {
                const int l=qGray(image.pixel(col,row));
                lo=std::min(lo,l); hi=std::max(hi,l);
                dark+=l<3; light+=l>252; luminance+=l; ++count;
            }
        QJsonObject result{{"camera",camera},{"night",night},{"complete",complete},{"wait_ms",double(clock.elapsed())},
            {"active",metrics->sharedActive.load()},{"wicked",metrics->sharedWicked.load()},
            {"renderer_status",metrics->rendererStatus.load()},{"dxr_active",metrics->rendererStatus.load()==3},
            {"limit",metrics->sharedLimit.load()},{"geometry_budget_mib",metrics->sharedGeometryBudgetBytes.load()/1048576.},
            {"texture_budget_mib",metrics->sharedTextureBudgetBytes.load()/1048576.},
            {"local_budget_mib",metrics->localBudgetBytes.load()/1048576.},
            {"local_usage_mib",metrics->localUsageBytes.load()/1048576.},
            {"ray_draws",double(metrics->rayDraws.load())},
            {"ray_frames",double(metrics->rayFrames.load())},{"ray_instances",double(metrics->rayInstances.load())},
            {"ray_triangles",double(metrics->rayTriangles.load())},{"ray_mib",metrics->rayBytes.load()/1048576.},
            {"ray_builds",double(metrics->rayBuilt.load())},{"ray_reuses",double(metrics->rayReused.load())},
            {"ray_pending",double(metrics->rayPending.load())},{"ray_skipped",double(metrics->raySkipped.load())},
            {"token",double(metrics->sharedToken.load())},{"copied",double(metrics->sharedOutputToken.load())},
            {"complete_copies",double(metrics->sharedComplete.load())},{"visible",double(metrics->sharedVisible.load())},
            {"effect_meshes",double(metrics->sharedEffectMeshes.load())},
            {"drawn_effect_meshes",double(metrics->sharedDrawnEffects.load())},
            {"drawn",double(metrics->sharedDrawn.load())},{"dropped",double(metrics->sharedFrameDropped.load())},
            {"pending",double(metrics->sharedPending.load())},{"peak_upload",double(peak)},
            {"geometry_mib",metrics->sharedResidentBytes.load()/1048576.},
            {"texture_mib",metrics->sharedTextureBytes.load()/1048576.},
            {"water_draws",double(metrics->sharedWater.load())},{"settled_water_draws",double(settledWater)},
            {"alpha_draws",double(metrics->sharedAlpha.load())},
            {"shadow_draws",double(metrics->sharedShadow.load())},{"mirror_draws",double(metrics->sharedReflections.load())},
            {"sky_draws",double(metrics->sharedSky.load())},{"instance_draws",double(metrics->sharedInstances.load())},
            {"mean_luma",luminance/count},{"range",hi-lo},{"black_fraction",double(dark)/count},
            {"white_fraction",double(light)/count}};
        if (atlas) {
            const auto scene=e.scene();
            result["water_vertices"]=double(scene->waterVertices);
            result["mesh_mib"]=scene->bufferBytes/1048576.;
            result["qt_geometry_mib"]=metrics->residentKiB.load()/1024.;
            result["far_tiles"]=int(scene->farTiles.size());
            result["exact_chunks"]=int(scene->chunks.size());
            if (name.startsWith("overview")) {
                // Check the entire footprint, including tiny edge partitions, rather than
                // accepting a cropped camera or a matching pair of incomplete images.
                QRegion missing;
                const auto vp=v->viewProjection();
                for (const auto &region:w.heights.partitions->regions) {
                    check(!region.unloaded,"expected all atlas partitions to be enabled");
                    const auto r=region.area;
                    missing+=r;
                    for (int px:{r.left(),r.right()+1}) for (int pz:{r.top(),r.bottom()+1})
                        for (int py:{wb::World::MinY,wb::World::MaxY}) {
                            const auto p=vp*QVector4D(px,py,pz,1.f);
                            check(std::abs(p.x())<p.w() && std::abs(p.y())<p.w() && std::abs(p.z())<p.w(),
                                  "atlas partition outside overview");
                        }
                }
                int terrain=0, wet=0;
                for (const auto &tile:scene->farTiles) {
                    if (tile.mesh && !tile.mesh->water.empty()) ++wet;
                    if (!tile.mesh || tile.mesh->opaqueIndices.empty()) continue;
                    ++terrain;
                    // Tile areas describe intervals between column centers. Include
                    // the last column on the outer boundary.
                    const auto r=tile.area;
                    missing-=r.adjusted(0,0,r.right()+1==scene->worldArea.right(),
                                            r.bottom()+1==scene->worldArea.bottom());
                }
                for (size_t i=0;i<scene->chunkIds.size();++i) {
                    if (!scene->chunks[i] || scene->chunks[i]->opaque.empty()) continue;
                    const int id=scene->chunkIds[i];
                    missing-=QRect(w.originX+id%w.chunksX()*16,w.originZ+id/w.chunksX()*16,16,16);
                }
                result["partitions"]=int(w.heights.partitions->regions.size());
                result["terrain_tiles"]=terrain;
                result["water_tiles"]=wet;
                result["coverage_complete"]=missing.isEmpty() && terrain>0;
            }
        }
        if (!reference.isEmpty()) {
            const QImage base(QDir(reference).filePath(name + ".png"));
            check(!base.isNull() && base.size() == image.size(), "reference size");
            const auto a = base.convertToFormat(QImage::Format_RGB32);
            const auto b = image.convertToFormat(QImage::Format_RGB32);
            qint64 deviation=0, different=0, severe=0;
            for (int y=0; y<a.height(); ++y) {
                auto p=reinterpret_cast<const QRgb *>(a.constScanLine(y));
                auto q=reinterpret_cast<const QRgb *>(b.constScanLine(y));
                for (int x=0; x<a.width(); ++x) {
                    int r=std::abs(qRed(p[x])-qRed(q[x])), g=std::abs(qGreen(p[x])-qGreen(q[x])),
                        blue=std::abs(qBlue(p[x])-qBlue(q[x]));
                    deviation+=r+g+blue;
                    const int delta=std::max({r,g,blue});
                    different+=delta>32;
                    severe+=delta>96;
                }
            }
            const double n=double(a.width())*a.height();
            result["rgb_mae"]=deviation/(3.*n);
            result["over32_fraction"]=different/n;
            result["over96_fraction"]=severe/n;
        }
        report[name]=result;
        QFile file(dir.filePath("frames.json"));
        check(file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson())>0, "save frame data");
        std::cout << name.toStdString() << " " << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << std::endl;
        if (!reference.isEmpty())
            check(result["rgb_mae"].toDouble()<6 && result["over32_fraction"].toDouble()<.04 &&
                  result["over96_fraction"].toDouble()<.005, "large deviation from reference");
        check(hi>lo+8 && dark<.99*count && light<.99*count,"nonempty frame");
        check(peak<=8*1024*1024 && !metrics->uploadFailed.load(), "frame upload budget");
        if (trace && (name.startsWith("gallery") || name == "glass-ice" || name == "pool"))
            check(metrics->rendererStatus == 3 && metrics->rayDraws > 0 && metrics->rayInstances > 0 &&
                  !metrics->rayPending, "near scene did not use hardware ray tracing");
        if (present && complete)
            check(metrics->sharedWicked.load()==(mode==2) && metrics->sharedActive.load() &&
                  metrics->sharedToken.load()==metrics->sharedOutputToken.load(), "correct backend and current frame");
    };
    if (samples) {
        capture("plots",0,w.depth*1.12,w.depth*.09,0,-85);
        const auto shift=w.originZ+832;
        capture("landforms",-300,348,shift-217,0,-48);
        capture("weather",624,304,shift+147,0,-42);
        capture("masks",-266,300,shift+490,0,-50);
        // Changing the environment while capturing may replace the world.
        // Retain the original camera targets across all three captures.
        const auto plots=w.heights.instances;
        for(const auto &plot:plots) {
            if(plot.id=="sample-85" || plot.name.startsWith("85 ·"))capture("cliffs",plot.x+96,246,plot.z+245,0,-48);
            if(plot.id=="sample-91" || plot.name.startsWith("91 ·"))capture("river",plot.x+96,246,plot.z+245,0,-48);
            if(plot.id=="sample-99" || plot.name.startsWith("99 ·"))capture("normals",plot.x+96,246,plot.z+245,0,-48);
        }
        check(report.contains("cliffs") && report.contains("river") && report.contains("normals"),
              "gallery close-ups present");
        check(!fallbackCount,"terrain gallery must settle");
        return;
    }
    if (atlas) {
        check(w.width==12288 && w.depth==8192 && w.heights.partitions &&
              w.heights.partitions->regions.size()==7, "expected SeamAtlas-12K");
        const auto overview=[&](QString name) {
            capture(name,w.originX+w.width/2,8300,w.originZ+w.depth/2+145,0,-89);
            const auto frame=report[name].toObject();
            check(frame["coverage_complete"].toBool(),"atlas terrain coverage is incomplete");
            if (present && frame["complete"].toBool())
                check(frame["drawn"].toInt()>=frame["terrain_tiles"].toInt() && frame["drawn"]==frame["visible"] &&
                      frame["water_tiles"].toInt()>0 &&
                      frame["settled_water_draws"].toInt()>=frame["water_tiles"].toInt(),
                      "missing terrain or water in shared overview");
        };
        overview("overview");
        constexpr int x=1154,z=2048;
        auto height=[&](int px) {return std::max(w.seaLevel,w.height(px,z))+20;};
        capture("near-ground",x,height(x),z,90,-25);
        const auto started=v->frameCounter()->load();
        const auto presented=metrics->sharedPresented.load();
        const auto skipped=metrics->sharedSkipped.load();
        for (int i=1;i<=48;++i) {
            const int px=x+2*i;
            v->applyCamera({{"position",QJsonArray{px,height(px),z}},{"yaw",90+i},{"pitch",-25}});
            QTest::qWait(16);
        }
        report["flight"]=QJsonObject{{"frames",v->frameCounter()->load()-started},
            {"presented",double(metrics->sharedPresented.load()-presented)},
            {"skipped",double(metrics->sharedSkipped.load()-skipped)}};
        capture("flight-stop",x+96,height(x+96),z,138,-25);
        overview("overview-return");
        check(!fallbackCount,"all atlas cameras must settle on the requested renderer");
        for (const auto &name:{"overview","near-ground","flight-stop","overview-return"}) {
            const auto frame=report[name].toObject();
            check(!frame["limit"].toInt() && !frame["dropped"].toInt() && !frame["pending"].toInt(),
                  "atlas camera exceeded render budget");
            if (present)
                check(frame["drawn"]==frame["visible"] && frame["effect_meshes"]==frame["drawn_effect_meshes"],
                      "incomplete main or effect pass");
            if (trace && !frame.contains("coverage_complete"))
                check(frame["dxr_active"].toBool() && frame["ray_draws"].toInt()>0 &&
                      frame["ray_instances"].toInt()>0,"atlas near camera did not use DXR");
        }
        std::cout << "atlas renderer benchmark verified" << std::endl;
        return;
    }
    check(w.width == 8192 && w.depth == 8192 && !s.roadEdges.empty() &&
          !w.generated->roadSamples.isEmpty(), "gallery benchmark scene intact");
    const auto gallery = w.savedCamera["position"].toArray();
    check(gallery.size()==3, "gallery anchor");
    const int gx = gallery[0].toInt(), gy = gallery[1].toInt()-9, gz = gallery[2].toInt()-17;
    check(w.block(gx+6,gy,gz+5) == wb::Water &&
          w.palette.at(w.block(gx-6,gy,gz+5)).name == "minecraft:lava" &&
          w.palette.at(w.block(gx,gy,gz+5)).name == "minecraft:snow_block" &&
          w.isAir(w.block(gx+6,gy+1,gz+5)), "water, lava and snow are exposed in the saved test area");
    capture("gallery-day",gx,gy+9,gz+17,0,-20);
    // Project the center of an exposed snow block. Going from the shared
    // frame to the interactive brush must hit exactly the same authoritative cell.
    const auto center = (v->viewProjection()*QVector4D(gx+.5f,gy+1.f,gz+5.5f,1)).toVector3DAffine();
    const QPoint pointer(qRound((1+center.x())*v->width()*.5),qRound((1-center.y())*v->height()*.5));
    // Deliver the hover to this viewport even when a different test window
    // owns the native cursor. No OS movement can race this pick.
    const auto hover = [&](QPoint pt) {
        QHoverEvent move(QEvent::HoverMove, pt, window.mapToGlobal(pt), QPointF(-1,-1));
        QCoreApplication::sendEvent(v, &move);
    };
    hover(pointer);
    const auto hit=v->hit();
    std::cout<<"gallery pick "<<pointer.x()<<","<<pointer.y()<<" valid="<<hit.valid<<" cell="<<hit.x<<","<<hit.y<<","<<hit.z
             <<" expected="<<gx<<","<<gy<<","<<gz+5<<" block="<<int(hit.block)<<std::endl;
    check(hit.valid && hit.x==gx && hit.y==gy && hit.z==gz+5 &&
          w.palette.at(hit.block).name=="minecraft:snow_block","gallery snow pick");
    e.setTool(0);
    const int oldFrame=v->frameCounter()->load();
    hover(pointer);
    check(QTest::qWaitFor([&]{v->update(); return v->frameCounter()->load()>oldFrame &&
          metrics->sharedActive.load()==present && (!trace || metrics->rendererStatus == 3);},3000),
          "active renderer lost while using a brush");
    const auto brush=v->hit();
    check(brush.valid && brush.x==hit.x && brush.y==hit.y && brush.z==hit.z, "brush pick after handoff");
    report["brush_pick"]=QJsonArray{brush.x, brush.y, brush.z};
    e.setTool(-1);
    capture("gallery-night",gx,gy+9,gz+17,0,-20,true);
    capture("glass-ice",gx,gy+4,gz+4,0,0,true);
    // The side walls and the leaf screen are almost entirely outside this frustum.
    capture("gallery-ice-angle",gx-1,gy+3,gz, -69,-4);
    capture("gallery-glass-angle",gx+1,gy+3,gz,69,-4);
    capture("pool",gx+6,gy+3,gz+10,0,-26);
    capture("pool-disabled",gx+6,gy+3,gz+10,0,-26,false,false);
    const auto r = s.roadNodes.front().position;
    const int rx=qRound(r.x())+32, ry=qRound(r.y()), rz=qRound(r.z());
    capture("raised-road",rx,ry+18,rz+32,0,-29);
    capture("road-lod",rx,ry+190,rz+215,0,-43);
    const auto n = s.waterNodes.front().position;
    capture("river",qRound(n.x()),w.height(qRound(n.x()),qRound(n.z()))+34,qRound(n.z())+45,0,-38);
    capture("ocean",0,w.seaLevel+18,64,0,-12);
    capture("ocean-disabled",0,w.seaLevel+18,64,0,-12,false,false);
    capture("continents",0,7500,130,0,-89);
    capture("edge",w.originX+36,200,w.originZ+48,135,-20);
    window.resize(1075,683);
    v->setSize({1075,683});
    capture("gallery-resized",gx,gy+9,gz+17,0,-20);
    window.resize(1280,720);
    v->setSize({1280,720});
    capture("gallery-return",gx,gy+9,gz+17,0,-20);
    auto luma = [&](const QString &name) {return report[name].toObject()["mean_luma"].toDouble();};
    check(std::abs(luma("pool")-luma("pool-disabled"))>.05, "pool visible and toggles");
    check(std::abs(luma("ocean")-luma("ocean-disabled"))>.05, "ocean visible and toggles");
    check(luma("gallery-day")>luma("gallery-night")+5., "night lighting is distinct");
    check(std::abs(luma("gallery-day")-luma("gallery-return"))<1., "static lighting after camera return");
    check(!fallbackCount,"all camera positions delivered on requested path");
    std::cout << "renderer benchmark verified" << std::endl;
}
