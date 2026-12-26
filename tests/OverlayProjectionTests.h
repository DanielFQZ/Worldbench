#pragma once

// Read the actual QML delegate immediately after moving the camera. Waiting
// for the next event-loop iteration here would mask a one-frame lag.
static void checkOverlayProjection(Viewport *view, bool volume) {
    const auto original=view->cameraState();
    const auto find=[](auto &&self,QQuickItem *item,const QString &name)->QQuickItem* {
        if (item->objectName()==name) return item;
        for (auto child:item->childItems())
            if (auto match=self(self,child,name)) return match;
        return nullptr;
    };
    auto *overlay=find(find,view->window()->contentItem(),volume ? "volumePolygon" : "mapMarkers");
    check(overlay && overlay->isVisible(),"active polygon editor");
    for (int step:{1,-2,2,0}) {
        auto pos=original.value("position").toArray();
        pos[0]=pos.at(0).toDouble()+step;
        view->applyCamera({{"position",pos},{"yaw",original.value("yaw").toDouble()+step}});
        const auto controls=volume ? view->volumePolygonOverlay() : view->mapOverlayControls();
        auto aligned=[&](const QString &name,const QString &kind,int index) {
            const auto *item=find(find,overlay,name);
            if (!item || !item->isVisible()) return false;
            const auto shown=item->mapToScene(item->boundingRect().center());
            for (const auto &row:controls.value(kind).toList()) {
                const auto projected=row.toMap();
                if (projected.value("index").toInt()!=index) continue;
                const auto expected=view->mapToScene({projected.value("x").toDouble(),projected.value("y").toDouble()});
                return QLineF(shown,expected).length()<.1;
            }
            return false;
        };
        check(aligned(volume ? "volumeVertex_0" : "markerVertex_0","handles",0),
              "vertex follows the camera in the current frame");
        check(aligned(volume ? "volumeInsert_0" : "markerInsert_0","inserts",0),
              "insert button follows the camera in the current frame");
        if (volume) check(aligned("volumeUpper","heights",1) && aligned("volumeLower","heights",0),
                          "height buttons follow the camera in the current frame");
    }
}
