#include "core/NbtPayload.h"
#include "core/SharedLibrary.h"
#include "core/StructureModel.h"
#include "core/World.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>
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
        std::cout << "PASS " << checks << " structure model checks\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
