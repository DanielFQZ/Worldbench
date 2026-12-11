#pragma once
#include "Assets.h"
#include "WorldCreation.h"
#include <optional>
namespace wb {
inline constexpr size_t ModelBlockLimit = 2000000;
BlockState transformStructureState(BlockState state, int turn, bool mirrorX, bool mirrorZ);
QVector3D partPivot(const StructurePart &part);
bool evaluateModifiers(const StructurePart &source, StructurePart &result, QString &error);
QMatrix4x4 partMatrix(const StructurePart &part);
void initializeParts(StructureAsset &asset);
// Atomic: no observable change to asset on invalid geometry or resource limits.
bool composeParts(StructureAsset &asset, QString &error, const QStringList *selectedParts = nullptr);
bool shapePart(const QString &shape, QVector3D size, const QString &state, bool hollow, int thickness,
               StructurePart &out, QString &error, int sides = 6);
std::pair<QVector3D, QVector3D> partBounds(const StructurePart &part);
bool foldModelEdits(StructureAsset &asset, const QString &preferredPart, QString &error);
bool resizeModelPart(StructurePart &part, QVector3D position, QVector3D size, QString &error);
struct ShapeSurface {
    std::vector<QVector3D> vertices;
    std::vector<std::vector<int>> faces;
};
struct ShapeControl {
    QString key, action;
    QVector3D point;
    int axis = -1, axes = 7;
    std::vector<int> indices;
};
std::vector<ShapeControl> shapeControls(const StructurePart &part);
StructurePart moveShapeControl(const StructurePart &part, const ShapeControl &control, QVector3D delta);
void snapShapeDimensions(StructurePart &part);
ShapeSurface shapeSurface(const StructurePart &part);
std::vector<std::pair<int, int>> shapeEdges(const ShapeSurface &surface);
bool regenerateShape(StructurePart &part, QString &error);
bool validModel(const StructureAsset &asset, QString &error);
QMatrix4x4 openingMatrix(const CaveMarker &marker);
std::vector<QVector3D> openingCells(const StructureAsset &asset, const CaveMarker &marker);
std::optional<QVector3D> pairedOffset(const BlockState &state);
bool structureSeals(const QString &state);
} // namespace wb
