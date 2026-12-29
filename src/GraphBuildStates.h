#pragma once
#include "core/TerrainWater.h"
#include "core/Heightmap.h"
#include "core/WorldCreation.h"
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QVariantMap>

namespace wb::graphbuild {
// Compare the dependency graph, never the pixels. Node and link ordering, the
// editor layout and the presence of a separate draft don't change a field.
struct Node {
    QString type;
    QJsonObject parameters;
    QHash<QString, QString> inputs, sourcePorts;
    bool operator==(const Node &) const = default;
};
using Nodes = QHash<QString, Node>;

inline Nodes indexGraph(const QJsonObject &graph) {
    Nodes nodes;
    for (const QJsonValue n : graph["nodes"].toArray()) {
        auto p = n["parameters"].toObject();
        p.remove("uiX");
        p.remove("uiY");
        nodes.insert(n["id"].toString(), Node{n["type"].toString(), p, {}});
    }
    for (const QJsonValue c : graph["connections"].toArray()) {
        auto &node=nodes[c["toNode"].toString()];
        node.inputs.insert(c["toPort"].toString(), c["fromNode"].toString());
        node.sourcePorts.insert(c["toPort"].toString(),c["fromPort"].toString());
    }
    return nodes;
}

inline bool hasRaster(const TerrainInstance &t, const QString &type,const QJsonObject &params={}) {
    const auto populated = [](const auto &raster) {
        return raster && raster->width > 0 && raster->depth > 0 &&
               raster->values.size() == size_t(raster->width) * raster->depth;
    };
    if (!populated(t.image)) return false;
    if (type == "output_height") return true;
    if (type == "output_snow_depth") return populated(t.snowDepth);
    if (type == "output_snow_cover") return populated(t.snowCover);
    if (type == "output_albedo") return populated(t.material[6]) && populated(t.material[7]) && populated(t.material[8]);
    static const QStringList material{"output_grass_weight","output_scree_weight","output_rock_weight","output_wear_mask","output_deposit_mask","output_talus_mask"};
    if (auto k=material.indexOf(type); k>=0) return populated(t.material[size_t(k)]);
    if (type == "output_water_depth") return populated(t.namedMasks.value(riverDepthName));
    if (type == "output_named_mask") return populated(t.namedMasks.value(params["maskName"].toString("Mask 1")));
    if (type == "output_region") return populated(t.region);
    if (type == "output_coverage") return populated(t.coverage);
    static const QStringList channels{"output_wetness", "output_erosion", "output_sediment",
                                      "output_rockiness", "output_riverbank"};
    const auto i = channels.indexOf(type);
    return i >= 0 && populated(t.channels[size_t(i)]);
}

// A branch can be present in a saved recipe without ever having been run.
inline QSet<QString> contributingNodes(const Nodes &nodes, const TerrainInstance *baked = nullptr) {
    QSet<QString> used;
    QStringList work;
    for (auto it = nodes.cbegin(); it != nodes.cend(); ++it)
        if (it->type.startsWith("output_") && (!baked || hasRaster(*baked, it->type,it->parameters)))
            work.append(it.key());
    while (!work.isEmpty()) {
        const auto id = work.takeLast();
        if (used.contains(id)) continue;
        used.insert(id);
        for (const auto &source : nodes.value(id).inputs) work.append(source);
    }
    return used;
}

inline bool missingBitmap(const QString &type, const QJsonObject &parameters) {
    if (type == "image_input") return parameters["bitmap"].toString().isEmpty();
    if (type == "macro") {
        for (const QJsonValue n : parameters["definition"].toObject()["nodes"].toArray())
            if (missingBitmap(n["type"].toString(), n["parameters"].toObject())) return true;
    }
    return false;
}

inline QVariantMap invalidGraph(const QJsonObject &graph) {
    QVariantMap result;
    for (const QJsonValue n : graph["nodes"].toArray())
        result.insert(n["id"].toString(), QStringLiteral("error"));
    return result;
}

inline QVariantMap terrainStates(const TerrainInstance &t, bool failed = false,int sea=12) {
    const auto now=t.sampling(sea);
    const bool dirtyScale=t.scalePending(sea);
    const auto recipe = terrainRecipe(t);
    const auto &current = t.draft.isEmpty() ? recipe : t.draft;
    QString error;
    // Validate legacy or externally loaded graphs too. Among other things this
    // guarantees an acyclic graph and bounded macro depth before traversal.
    if (!validateDraft(current, error)) return invalidGraph(current);
    const auto nodes = indexGraph(current);
    Nodes baked;
    if (t.draft.isEmpty()) baked = nodes;
    else if (validateDraft(recipe, error)) baked = indexGraph(recipe);
    const auto active = contributingNodes(nodes);
    const auto available = contributingNodes(baked, &t);
    QVariantMap result;
    std::function<QString(const QString &)> visit = [&](const QString &id) -> QString {
        if (result.contains(id)) return result.value(id).toString();
        const auto it = nodes.constFind(id);
        if (it == nodes.cend()) return QStringLiteral("error");
        const auto &node = *it;
        const bool output = node.type.startsWith("output_");
        bool invalid = (output && !node.inputs.contains("value")) || missingBitmap(node.type, node.parameters);
        bool dirty = !active.contains(id) || !available.contains(id) || node != baked.value(id);
        if(dirtyScale && terrainDependencies(node.type,node.parameters,now)!=
                        terrainDependencies(node.type,node.parameters,t.builtScale))dirty=true;
        for (const auto &source : node.inputs) {
            const auto state = visit(source);
            invalid |= state == "error";
            dirty |= state != "built";
        }
        if (output && failed && dirty) invalid = true;
        const QString state = invalid ? "error" : dirty ? "pending" : "built";
        result.insert(id, state);
        return state;
    };
    for (auto it = nodes.cbegin(); it != nodes.cend(); ++it) visit(it.key());
    return result;
}

inline QVariantMap pcgStates(const PcgGraph &graph) {
    // Committing a scatter or material graph compiles it. Inputs, including
    // unconnected output sockets, have legal defaults in compileGraph().
    QString error;
    if (!graph.validate(error)) return invalidGraph(graph.toJson());
    const auto active = contributingNodes(indexGraph(graph.toJson()));
    QVariantMap result;
    for (const auto &node : graph.nodes)
        result.insert(node.id, active.contains(node.id) ? QStringLiteral("built") : QStringLiteral("pending"));
    return result;
}
} // namespace wb::graphbuild
