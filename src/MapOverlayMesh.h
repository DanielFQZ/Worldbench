#pragma once
#include "core/Mesh.h"

namespace wb {
// Shared read-only data between the UI and the render synchronization step.
// The saved scene batch survives camera motion and editing of a single draft.
struct MapOverlayMesh {
    struct Anchor {
        QString id, kind, name;
        QVector3D point;
        float yaw=0;
    };
    std::vector<Anchor> anchors;
    std::vector<Vertex> lines, fills;
};
} // namespace wb
