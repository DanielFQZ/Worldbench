#include "core/NbtPayload.h"
#include "core/SharedLibrary.h"
#include "core/StructureModel.h"
#include "core/World.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>
#include <limits>
#include <stdexcept>
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    int checks = 0;
    auto check = [&](bool ok, const char *label) {
        ++checks;
        if (!ok)
            throw std::runtime_error(label);
    };
    try {
        check(wb::structureSeals("minecraft:glass") &&
                  wb::structureSeals("minecraft:stone_slab[type=double]") &&
                  !wb::structureSeals("minecraft:oak_stairs") && !wb::structureSeals("minecraft:air"),
              "cap overlay and analysis share containment rules");
        QString error;
        {
            wb::StructureModifier modifier;
            modifier.id = "audit-array";
            auto valid = modifier.toJson();
            wb::StructureModifier parsed;
            check(wb::StructureModifier::fromJson(valid, parsed, error), "valid modifier roundtrip");
            const auto before = parsed.toJson();
            for (auto key : {"enabled", "relative", "constant"}) {
                auto invalid = valid;
                invalid[key] = "false";
                check(!wb::StructureModifier::fromJson(invalid, parsed, error) && parsed.toJson() == before,
                      "mistyped modifier switches rejected atomically");
            }
            wb::StructurePart part;
            part.id = "audit-part";
            valid = part.toJson();
            wb::StructurePart parsedPart;
            check(wb::StructurePart::fromJson(valid, parsedPart, error), "valid empty part roundtrip");
            const auto partBefore = parsedPart.toJson();
            for (auto key : {"visible", "subtract", "shapeHollow", "shapeFrame", "customPivot"}) {
                auto invalid = valid;
                invalid[key] = "false";
                check(!wb::StructurePart::fromJson(invalid, parsedPart, error) && parsedPart.toJson() == partBefore,
                      "mistyped part switches rejected atomically");
                valid.remove(key); // Missing older optional fields keep their historical defaults.
            }
            check(wb::StructurePart::fromJson(valid, parsedPart, error), "old parts without optional switches remain readable");
        }
        wb::StructureAsset a;
        a.id = "building";
        a.name = "Building";
        a.category = "open";
        a.width = a.height = a.depth = 1;
        wb::StructurePart box;
        check(wb::shapePart("cuboid", {5, 5, 5}, "minecraft:stone", true, 1, box, error), "hollow box");
        check(box.blocks.size() == 98, "hollow box exact shell");
        a.parts.push_back(box);
        check(wb::composeParts(a, error) && a.blocks.size() == 98, "compose shell");
        auto cave = wb::analyzeAssetCave(a, {});
        check(cave.valid && cave.interior == 27, "fully sealed room needs no marker");
        auto original = a;
        auto part = box;
        part.id = "overlap";
        part.position = {2, 0, 0};
        a.parts.push_back(part);
        check(wb::composeParts(a, error) && a.width == 7, "overlapping parts deterministic union");
        auto mergedCount = a.blocks.size();
        check(mergedCount < 196, "overlap is deduplicated");
        a.parts.back().visible = false;
        check(wb::composeParts(a, error) && a.blocks == original.blocks,
              "visibility preserves underlying part");
        a.parts.back().visible = true;
        a.parts.back().subtract = true;
        check(wb::composeParts(a, error) && a.blocks.size() < 98, "subtractive part removes prior cells");
        check(!wb::analyzeAssetCave(a, {}).valid, "leaking geometry fails closure");
        a = original;
        wb::StructurePart hole;
        check(wb::shapePart("cuboid", {1, 2, 1}, "minecraft:stone", false, 1, hole, error), "portal cutter");
        hole.position = {2, 1, 0};
        hole.subtract = true;
        a.parts.push_back(hole);
        check(wb::composeParts(a, error), "cut doorway");
        check(!wb::analyzeAssetCave(a, {}).valid, "open doorway leaks");
        wb::CaveMarker opening;
        opening.id = "door";
        opening.assetId = a.id;
        opening.position = {2, 1, 0};
        opening.end = {2, 2, 0};
        auto sealed = wb::analyzeAssetCave(a, {opening});
        check(sealed.valid && sealed.interior == 27, "virtual cap closes doorway without blocks");
        check(a.blocks.size() == 96, "virtual cap does not add actual geometry");
        auto cells = wb::openingCells(a, opening);
        check(cells.size() == 2, "voxel mask matches doorway");
        opening.rotation = {0, 45, 0};
        check(!wb::openingCells(a, opening).empty(), "rotated cap mask intersects integer cells");
        auto json = a.toJson();
        wb::StructureAsset loaded;
        check(wb::StructureAsset::fromJson(json, loaded, error) && loaded == a,
              "parts and flat blocks roundtrip");
        auto originalLoaded = loaded;
        loaded.parts.front().position = {1024, 0, 0};
        check(!wb::composeParts(loaded, error) && loaded.blocks == originalLoaded.blocks,
              "budget rejection keeps published geometry");
        wb::StructurePart stairs;
        check(wb::shapePart("stairs", {3, 4, 4}, "minecraft:stone", false, 1, stairs, error) &&
                  stairs.blocks.size() == 30,
              "stair profile");
        for (auto shape : {"cylinder", "ellipsoid", "slope"}) {
            wb::StructurePart p;
            check(wb::shapePart(shape, {6, 6, 6}, "minecraft:stone", false, 1, p, error) &&
                      !p.blocks.empty() && p.blocks.size() < 216,
                  "shape is bounded and nontrivial");
        }
        wb::StructurePart directional;
        directional.id = "direction";
        directional.name = "direction";
        directional.blocks.push_back(
            {0, 0, 0, "minecraft:oak_stairs[facing=north,half=bottom,shape=straight]"});
        a = original;
        a.parts = {directional};
        a.parts[0].rotation = {0, 90, 0};
        check(wb::composeParts(a, error) && a.blocks[0].state.contains("facing=west"),
              "yaw preserves directional state");
        a.parts[0].rotation = {90, 0, 0};
        auto before = a.blocks;
        check(!wb::composeParts(a, error) && a.blocks == before,
              "unsupported tilted directional blocks rejected atomically");
        wb::StructureAsset legacy;
        legacy.id = "legacy";
        legacy.blocks.push_back({0, 0, 0, "minecraft:stone"});
        auto another = legacy;
        wb::initializeParts(legacy);
        wb::initializeParts(another);
        check(legacy.parts == another.parts, "legacy migration identities deterministic");
        auto bad = original.toJson();
        auto parts = bad["parts"].toArray();
        auto p = parts[0].toObject();
        p["position"] = QJsonArray{0, 0.5, 0};
        parts[0] = p;
        bad["parts"] = parts;
        check(!wb::StructureAsset::fromJson(bad, loaded, error), "fractional part transform rejected");
        check(!wb::shapePart("cuboid", {512, 384, 512}, "minecraft:stone", false, 1, box, error),
              "shape budget checked before allocation");
        check(!wb::shapePart("cuboid", {2, 2, 2}, "minecraft:oak_door[half=lower]", false, 1, box, error),
              "paired block generation rejected");
        wb::StructurePart entityPart;
        entityPart.id = "entities";
        entityPart.name = "entities";
        entityPart.blocks.push_back({0, 0, 0, "minecraft:stone"});
        auto raw = wb::nbtText("id", "minecraft:armor_stand") + QByteArray(1, '\0');
        entityPart.entities.push_back({{0, 1, 0}, raw});
        entityPart.entities.push_back({{1, 1, 0}, raw});
        a = original;
        a.parts = {entityPart};
        check(wb::composeParts(a, error) && a.entities.size() == 2 && a.entities[0].nbt != a.entities[1].nbt,
              "part entities keep independent generated identities");
        for (auto shape : {"cone", "pyramid", "polygon", "verticalSlope", "dome", "wall", "floor"}) {
            wb::StructurePart p;
            check(wb::shapePart(shape, {9, 8, 9}, "minecraft:stone", false, 1, p, error, 5) &&
                      !p.blocks.empty(),
                  "extended shape creates real voxels");
            wb::StructurePart roundtrip;
            check(wb::StructurePart::fromJson(p.toJson(), roundtrip, error) && roundtrip == p,
                  "shape recipe survives serialization");
            auto id = p.id;
            check(wb::resizeModelPart(p, {2, 1, 3}, {11, 10, 11}, error) && p.id == id && !p.shape.isEmpty(),
                  "parametric resize retains component identity");
        }
        a = original;
        wb::StructurePart erase;
        check(wb::shapePart("block", {1, 1, 1}, "minecraft:stone", false, 1, erase, error),
              "single voxel edit mask");
        erase.subtract = true;
        erase.editOperation = true;
        a.parts.push_back(erase);
        check(wb::foldModelEdits(a, original.parts[0].id, error) && a.parts.size() == 1 &&
                  a.blocks.size() == 97 && a.parts[0].id == original.parts[0].id,
              "single voxel deletion folds into original component");
        check(a.parts[0].shape.isEmpty(),
              "hand editing clears procedural recipe instead of resurrecting deleted voxels later");
        auto edited = a;
        auto hidden = original.parts[0];
        hidden.id = "hidden";
        hidden.visible = false;
        a.parts.push_back(hidden);
        erase.subtract = false;
        erase.position = {5, 0, 0};
        a.parts.push_back(erase);
        check(wb::foldModelEdits(a, original.parts[0].id, error) && a.parts.size() == 2 &&
                  a.blocks.size() == 98 && a.parts[1] == hidden,
              "placement preserves hidden independent components and adds no operation row");
        auto resized = edited.parts[0], beforeResize = resized;
        check(!wb::resizeModelPart(resized, {0, 0, 0}, {0, 1, 1}, error) && resized == beforeResize,
              "invalid resize preserves component atomically");
        check(wb::resizeModelPart(resized, {0, 0, 0}, {10, 10, 10}, error),
              "hand-edited geometry supports resampling resize");
        check(std::none_of(resized.blocks.begin(), resized.blocks.end(),
                           [](auto &b) { return b.x < 2 && b.y < 2 && b.z < 2; }),
              "resizing hand-edited geometry preserves removed corner");
        wb::StructurePart frame;
        check(wb::shapePart("cuboid", {5, 5, 5}, "minecraft:stone", false, 1, frame, error), "frame source");
        frame.shapeFrame = true;
        check(wb::regenerateShape(frame, error) && frame.blocks.size() == 44,
              "cube frame contains exactly twelve voxel edges");
        check(std::none_of(frame.blocks.begin(), frame.blocks.end(),
                           [](auto &b) { return b.x == 2 && b.y == 2 && b.z == 0; }),
              "frame does not fill face centers");
        wb::StructurePart pyramid;
        check(wb::shapePart("pyramid", {14, 12, 14}, "minecraft:stone", false, 1, pyramid, error, 3),
              "triangular pyramid");
        check(wb::shapeSurface(pyramid).vertices.size() == 4,
              "three-sided pyramid has three base vertices and apex");
        auto triangleBlocks = pyramid.blocks;
        pyramid.shapeSides = 7;
        check(wb::regenerateShape(pyramid, error) && pyramid.blocks != triangleBlocks &&
                  wb::shapeSurface(pyramid).vertices.size() == 8,
              "pyramid side count changes actual geometry");
        pyramid.shapeVertices = wb::shapeSurface(pyramid).vertices;
        pyramid.shapeVertices.back().setX(23);
        check(wb::regenerateShape(pyramid, error), "off-center pyramid apex voxelizes");
        check(std::any_of(pyramid.blocks.begin(), pyramid.blocks.end(), [](auto &b) { return b.x >= 14; }),
              "shifted apex changes geometry beyond original bounds");
        wb::StructurePart restored;
        check(wb::StructurePart::fromJson(pyramid.toJson(), restored, error) && restored == pyramid,
              "deformed vertices and modes persist exactly");
        auto savedPyramid = pyramid;
        pyramid.shapeVertices[0].setX(std::numeric_limits<float>::infinity());
        auto previousBlocks = pyramid.blocks;
        check(!wb::regenerateShape(pyramid, error) && pyramid.blocks == previousBlocks,
              "invalid deformation cannot partially replace geometry");
        wb::StructurePart cone;
        check(wb::shapePart("cone", {16, 16, 16}, "minecraft:stone", false, 1, cone, error),
              "cone deformation source");
        cone.shapeVertices = wb::shapeSurface(cone).vertices;
        cone.shapeVertices.back().setX(28);
        check(wb::regenerateShape(cone, error) &&
                  std::any_of(cone.blocks.begin(), cone.blocks.end(), [](auto &b) { return b.x >= 20; }),
              "cone supports a strongly eccentric apex");
        wb::StructurePart polygon;
        check(wb::shapePart("polygon", {14, 8, 14}, "minecraft:stone", false, 1, polygon, error, 5),
              "polygon source");
        auto regular = polygon.blocks;
        polygon.shapeVertices = wb::shapeSurface(polygon).vertices;
        polygon.shapeVertices[1] += QVector3D(3, 0, -2);
        polygon.shapeVertices[6] += QVector3D(-2, 3, 4);
        check(wb::regenerateShape(polygon, error) && polygon.blocks != regular,
              "polygon top and bottom vertices deform independently");
        wb::StructurePart treadShape, slope;
        check(wb::shapePart("stairs", {6, 8, 12}, "minecraft:stone", false, 1, treadShape, error) &&
                  wb::shapePart("slope", {6, 8, 12}, "minecraft:stone", false, 1, slope, error),
              "slope and stair sources");
        treadShape.shapeStepDepth = 3;
        check(wb::regenerateShape(treadShape, error) && treadShape.blocks != slope.blocks,
              "stairs have configurable discrete treads distinct from a slope");

        for (auto pair : std::vector<std::pair<QString, int>>{{"cuboid", 6},
                                                              {"cylinder", 3},
                                                              {"ellipsoid", 3},
                                                              {"cone", 3},
                                                              {"pyramid", 7},
                                                              {"polygon", 12},
                                                              {"slope", 3},
                                                              {"verticalSlope", 4},
                                                              {"stairs", 1},
                                                              {"dome", 3},
                                                              {"wall", 3},
                                                              {"floor", 4}}) {
            wb::StructurePart p;
            check(wb::shapePart(pair.first, {12, 12, 12}, "minecraft:stone", false, 1, p, error, 6),
                  "control fixture");
            check(wb::shapeControls(p).size() == size_t(pair.second),
                  "shape exposes only requested semantic controls");
        }
        for (auto name : {"cuboid", "cylinder", "ellipsoid", "cone", "pyramid", "polygon", "slope",
                          "verticalSlope", "stairs", "dome", "wall", "floor"}) {
            wb::StructurePart source;
            check(wb::shapePart(name, {12, 12, 12}, "minecraft:stone", false, 1, source, error, 6),
                  "semantic resize fixture");
            for (const auto &control : wb::shapeControls(source)) {
                QVector3D delta;
                for (int k = 0; k < 3; ++k)
                    if (control.axes & (1 << k))
                        delta[k] = 2;
                auto moved = wb::moveShapeControl(source, control, delta);
                check(wb::regenerateShape(moved, error) && moved.blocks != source.blocks,
                      "semantic handle changes real voxels without invalid geometry");
            }
        }
        auto widerCone = wb::moveShapeControl(cone, wb::shapeControls(cone)[0], {4, 0, 0});
        check(wb::shapeSurface(widerCone).vertices.back() == cone.shapeVertices.back(),
              "changing cone base preserves eccentric apex");
        wb::StructurePart equalStairs;
        check(wb::shapePart("stairs", {4, 7, 11}, "minecraft:stone", false, 1, equalStairs, error),
              "equal stairs fixture");
        equalStairs.shapeStepDepth = 3;
        check(wb::regenerateShape(equalStairs, error), "stairs snap dimensions");
        check(equalStairs.shapeSize == QVector3D(4, 8, 12), "stairs have four equal treads and equal risers");
        for (const auto &shape : {"cuboid", "cylinder", "ellipsoid", "cone", "pyramid", "polygon", "slope",
                                  "verticalSlope", "stairs", "dome", "wall", "floor"}) {
            for (int mode = 0; mode < 3; ++mode) {
                wb::StructurePart up;
                check(wb::shapePart(shape, {9, 7, 9}, "minecraft:stone", mode == 1, 1, up, error),
                      "downward fixture primitive generated");
                up.shapeFrame = mode == 2;
                up.shapeStepDepth = 3;
                check(wb::regenerateShape(up, error), "upright primitive mode generated");
                auto down = up;
                down.shapeVertices = wb::shapeSurface(up).vertices;
                for (auto &v : down.shapeVertices)
                    v.setY(down.shapeSize.y() - v.y());
                check(wb::regenerateShape(down, error), "downward primitive mode generated");
                wb::SharedValues<wb::StructureBlock> expected;
                for (auto block : up.blocks) {
                    block.y = int(up.shapeSize.y()) - 1 - block.y;
                    expected.push_back(block);
                }
                check(down.blocks == expected,
                      "downward shape preserves exact reflected voxels for all modes");
                wb::StructurePart roundtrip;
                check(wb::StructurePart::fromJson(down.toJson(), roundtrip, error) && roundtrip == down &&
                          wb::regenerateShape(roundtrip, error) && roundtrip.blocks == down.blocks,
                      "downward recipe persists and regenerates identically");
            }
        }
        wb::StructurePart arraySource;
        check(wb::shapePart("cuboid", {2, 2, 2}, "minecraft:stone", false, 1, arraySource, error),
              "array source");
        wb::StructureModifier modifier;
        modifier.id = "array";
        modifier.count = 3;
        arraySource.modifiers = {modifier};
        wb::StructurePart evaluated;
        check(wb::evaluateModifiers(arraySource, evaluated, error) && evaluated.blocks.size() == 24 &&
                  arraySource.blocks.size() == 8,
              "array is non-destructive");
        check(wb::partBounds(evaluated).second.x() == 6, "relative array uses source width");
        arraySource.modifiers[0].enabled = false;
        check(wb::evaluateModifiers(arraySource, evaluated, error) && evaluated.blocks == arraySource.blocks,
              "disabled modifier shows source");
        arraySource.modifiers[0].enabled = true;
        arraySource.customPivot = true;
        arraySource.pivot = {1, 1, 1};
        check(wb::StructurePart::fromJson(arraySource.toJson(), restored, error) && restored == arraySource,
              "part pivot and modifier stack roundtrip");
        auto malformed = arraySource.toJson();
        auto mods = malformed["modifiers"].toArray();
        auto badmod = mods[0].toObject();
        badmod["count"] = 999;
        mods[0] = badmod;
        malformed["modifiers"] = mods;
        check(!wb::StructurePart::fromJson(malformed, restored, error), "invalid modifier rejected on load");
        wb::StructurePart outlineBase, outlineCover, outlineCut;
        check(wb::shapePart("cuboid", {4, 2, 2}, "minecraft:stone", false, 1, outlineBase, error),
              "outline base");
        outlineBase.id = "outline-base";
        check(wb::shapePart("cuboid", {2, 2, 2}, "minecraft:dirt", false, 1, outlineCover, error),
              "outline cover");
        outlineCover.id = "outline-cover";
        outlineCover.position = {2, 0, 0};
        outlineCut = outlineCover;
        outlineCut.id = "outline-cut";
        outlineCut.position = {0, 0, 0};
        outlineCut.shapeSize = {1, 2, 2};
        outlineCut.subtract = true;
        check(wb::regenerateShape(outlineCut, error), "outline subtraction");
        wb::StructureAsset outlineAsset;
        outlineAsset.parts = {outlineBase, outlineCover, outlineCut};
        auto outlineFull = outlineAsset;
        check(wb::composeParts(outlineFull, error) && outlineFull.blocks.size() == 12,
              "outline full composition");
        QStringList outlineIds{"outline-base"};
        check(wb::composeParts(outlineAsset, error, &outlineIds) && outlineAsset.blocks.size() == 4,
              "selection ownership excludes later overwrite and subtraction");
        outlineIds << "outline-cover";
        check(wb::composeParts(outlineAsset, error, &outlineIds) && outlineAsset.blocks == outlineFull.blocks,
              "multiselection is the final composed union");
        outlineAsset.parts[1].visible = false;
        outlineIds = {"outline-cover"};
        check(wb::composeParts(outlineAsset, error, &outlineIds) && outlineAsset.blocks.empty(),
              "hidden selection has no silhouette");
        arraySource.id = "outline-array";
        arraySource.position = {7, -3, 5};
        arraySource.rotation = {0, 90, 0};
        outlineAsset.parts = {arraySource};
        outlineIds = {arraySource.id};
        auto outlineArrayFull = outlineAsset;
        check(wb::composeParts(outlineArrayFull, error) &&
                  wb::composeParts(outlineAsset, error, &outlineIds) &&
                  outlineAsset.blocks == outlineArrayFull.blocks &&
                  outlineAsset.modelOrigin == outlineArrayFull.modelOrigin,
              "selection retains array and pivot transform geometry");
        std::cout << "PASS " << checks << " structure model checks\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
