#pragma once
#include <QScopeGuard>
#include <algorithm>
#include <cmath>
#include <iostream>

// Replay the real editor's icon projection with and without terrain rejection.
// Keep the live mesh, object pages, partitions and visibility options identical.
class IconNavigationTests {
  public:
    static void compare(Editor &editor, Viewport &view) {
        const auto initialCamera=view.cameraState();
        const int initialTool=editor.tool();
        const auto restore=qScopeGuard([&] {
            view.m_iconHeights.clear();
            view.m_iconTerrainCeilings.clear();
            editor.setTool(initialTool);
            view.applyCamera(initialCamera);
            view.refreshIcons(true);
        });
        editor.setTool(-1);
        const auto &world=editor.world();
        const auto pages=size_t(world.chunksX())*world.chunksZ();
        constexpr int steps=166;
        std::vector<QVariantList> expected;
        qint64 skipped=0, visible=0;
        for (bool accelerate : {false,true}) {
            // Reset previously hit blockers and column queries between passes.
            view.applyCamera(initialCamera);
            view.m_iconHeights.clear();
            view.refreshIcons(true);
            auto &ceilings=view.m_iconTerrainCeilings;
            check(ceilings.size()==pages,"published chunk bounds cover Atlas");
            if (!accelerate)
                std::fill(ceilings.begin(),ceilings.end(),wb::World::MaxY);
            for (int i=0; i<steps*2; ++i) {
                const int frame=i%steps;
                const bool fly=i>=steps;
                const double angle=std::sin(frame*.071);
                const int x=fly ? 1154+frame*2-140 : 1154;
                const int z=fly ? 2048+int(28*angle) : 2048;
                view.applyCamera({{"position",QJsonArray{x,world.height(x,z)+20,z}},
                                  {"yaw",fly ? 80.+angle*6 : frame*4.},{"pitch",-18}});
                const auto icons=view.creationOverlay();
                const auto bypassed=view.renderMetrics()->iconTerrainSkips.load();
                if (accelerate) {
                    skipped+=bypassed;
                    check(icons==expected[i],"terrain bounds preserve every projected icon");
                } else {
                    check(!bypassed,"reference path traverses all voxel columns");
                    visible+=icons.size();
                    expected.push_back(icons);
                }
            }
        }
        check(visible>0 && skipped>0,"Atlas uses conservative terrain rejection on visible icons");
        std::cout<<"Atlas icon comparison: "<<expected.size()<<" views, "<<visible
                 <<" visible icons, "<<skipped<<" empty cells skipped"<<std::endl;
    }
};
