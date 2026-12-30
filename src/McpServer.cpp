#include "McpServer.h"
#include "Editor.h"
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QPointer>
#include <QUuid>
#include <stdexcept>

namespace {
QJsonArray toolList() {
    const QJsonObject integer{{"type", "integer"}}, str{{"type", "string"}}, boolean{{"type", "boolean"}};
    const QJsonObject position{{"type", "array"}, {"items", integer}, {"minItems", 3}, {"maxItems", 3}};
    const QJsonObject revision{{"type", "integer"},
                               {"minimum", 1},
                               {"description", "Current world_info.revision; stale writes are rejected. Read "
                                               "again before deciding whether to retry."}};
    QJsonArray tools;
    auto add = [&](QString name, QString description, QJsonObject properties, QJsonArray required,
                   bool readOnly) {
        tools << QJsonObject{{"name", name},
                             {"description", description},
                             {"inputSchema", QJsonObject{{"type", "object"},
                                                         {"properties", properties},
                                                         {"required", required},
                                                         {"additionalProperties", false}}},
                             {"annotations", QJsonObject{{"readOnlyHint", readOnly},
                                                         {"destructiveHint", !readOnly},
                                                         {"openWorldHint", false}}}};
    };
    add("world_info",
        "Inspect editable bounds, protected bedrock, busy state, scene nodes and monotonic revision. "
        "rendering.active_renderer and dxr_active report presentation. shared_limit (none/geometry/texture/draw), "
        "shared_pending, shared_frame_dropped and DXGI budgets diagnose Wicked independently of Qt uploads. "
        "Coordinates are Minecraft XYZ; Y is up.",
        {}, {}, true);
    add("creation",
        "Inspect or edit the shared PCG/asset/water/cave creation state. For water, add/patch/remove waterNodes (name, position [x,y,z], rivers ignore y and cut into terrain, width, depth, bed, bedLayers 1-16, side, sideWidth 0-32, bank, shore, bedGraph, shoreGraph, basin=true fills an enclosed depression to position Y, excludeSea=true instead removes automatic sea water in a closed depression below sea level while preserving rivers and lakes, no edges allowed) and waterEdges (from, to, mode auto/river/falls/natural, fallAt, meander, maxCut). Auto routes between the supplied nodes using local runoff and slope. Use falls for a deliberate drop. River profiles use riverProfiles, profileId and useProfile. For an entire system use edit operation fluid with data.id and changes.kind water/lava, speed, viscosity, cooling, crust, accretion, glow and contact. For shared style use edit operation waterStyle with data.id water-system:<first node id>, basin and changes. For local settings use node id with changes.individual=true first. Use edit operation splitWater with data.id of a reach to insert a bend node. "
        "For a surface material or PCG range use action=edit, operation=patch, data.kind=volumes, data.id and "
        "data.changes with min/max [x,y,z] before rotation. Y has an inclusive lower and exclusive upper bound. "
        "Optional polygon is an ordered ring of 3..256 unique [u,v] points, normalized to the local XZ box "
        "(span 0..1 on both axes). Do not repeat the first point. Use [] to restore a rectangle. "
        "For structure roads use action=edit with operation=add, data.kind=structureRoadNodes, changes={id, name, position:[x,y,z], followTerrain:true}. "
        "Join two nodes with operation=connectRoad and data={from,to}. Use operation=roadSettings with data={id,changes} "
        "for density (0.001..1 per block), bend (0..100), seed, widthOverflow (0..32 blocks, default 4), blend (normal/intersect/difference, default intersect), assets:[{assetId,weight}]. "
        "The id may be road-network:<network> or a node id. Set individual=true on a linked node first for local settings. "
        "For manual height use operation=patch with kind=structureRoadNodes, id and changes={position:[x,y,z], followTerrain:false}. "
        "Use operation=remove with kind=structureRoadEdges and id to disconnect. "
        "action=inspect/new_graph/split_graph/new_volume/store_pcg_asset/import_asset/place_asset/"
        "edit/file/"
        "cave_analysis. set_sea_level(y=integer -64..319) changes actual sea level with one undo. Filesystem "
        "actions: library_refresh; library_scope(kind=project/shared); "
        "library_folder(path); library_move_folder(path=old,name=new); library_delete_folder(path); "
        "library_rename(id,name); library_move(id,path=folder); library_copy(id,kind=project/shared); "
        "library_delete(id); project_copy(path=parent,name); project_open(path); project_save. "
        "scene_new(name) or scene_switch(id) require a saved directory project. Wait for world_info.busy=false "
        "and verify scene_id. terrain_asset(id=instance,operation=edit_source/edit_instance/save_as/apply/restore, "
        "name for save_as, bundle=true captures the instance ranges, include_edits=true includes source brush data "
        "or false keeps local edits on restore, confirm=true for legacy publish or discarding local changes). "
        "Inspect world_info.terrain_instances[].asset for status and ranges. "
        "color_blocks metric=0 uses OKLab, 1 RGB, 2 current resource top colours including weighted mixture "
        "means and internal contrast. Metric 2 ignores but retains manual colours and excludes biome markers. "
        "A candidate with weighted mixture entries accepts mixtureSize in world blocks (integer 0..65536, "
        "0 or 1 keeps per-block draws). Project color mapping assets live in creation.mappings. edit(operation=createMapping,data={name,folder?,"
        "parameters?,graphId?,nodeId?,script?,world?}) creates a native mapping, optionally extracting and binding a "
        "color_blocks node or converting a supported table. edit(operation=editMapping,data={id,parameters}) updates "
        "shared rules. edit(operation=bindMapping,data={graphId,nodeId,id}) links the asset or detaches with id empty. "
        "edit(operation=importWpPalette,data={graphId,nodeId,script,world}) imports a supported local table without executing it. "
        "edit(operation=applyPalette,data={graphId,nodeId,sourceGraphId,sourceNodeId}) copies only the palette and preserves all wiring. "
        "edit(operation=saveMapping,data={id:volumeId,name}) saves the entire connected color-to-block graph as a reusable project material. "
        "edit(operation=applyMapping,data={id:volumeId,graphId}) applies an independent copy while retaining the selected area. "
        "edit(operation=surfacePreset,data={preset:direct/recolor/mixed/brick/gravel/pine/foundation, "
        "scope:scene/terrain/polygon, sourceId for terrain, or id for an existing volume}). "
        "Volume patch supports strength 0..1, priority -10000..10000, falloff 0.1..10, scope, foundation and excludeVegetation. "
        "import_minecraft(path=Java save folder,name=new project name,data={parent:destination directory, "
        "optional substituteUnknown:true maps unavailable blocks to stone, optional crop:true,x,z,width,depth in chunks}) converts the Overworld into a NEW project and opens it. "
        "Wait for world_info.busy=false and verify project_path and minecraft_import. No entities or inventories. "
        "Filesystem operations are not scene undo commands; removed files remain in the library .trash "
        "directory. Building draft actions: model_new(name,kind=open/closed), model_open(asset_id), "
        "model_inspect, model(operation,data). "
        "Model mutations require data.draft_revision from model_inspect. Operations: "
        "shape(position,size,shape,state,hollow,frame,thickness,subtract,replace,sides,stepDepth,vertices), "
        "resize(id,position,size), "
        "shapeParameters(id,sides,stepDepth) rebuilds the regular contour; shapeVertices(id,vertices) edits "
        "local shape control points. Hollow/frame and subtract/replace are mutually exclusive. Replacement "
        "changes existing intersecting voxels only. "
        "selectionBox(action=add/update/remove/select/clear,id,position,size or "
        "field=position/size,axis=0/1/2,value), clearSelection, "
        "select(id,toggle), transform(id,position,rotation,scale), visible(id,visible), rename(id,name), "
        "copy, array(count,offset), "
        "modifier(id,operation=add/duplicate/update/remove/move/"
        "apply,type=array|mirror|hollow|frame|subtract|replace,thickness,axis=x|z,modifierId,count,enabled,relative,constant,relativeOffset,constantOffset,direction), "
        "mirror(axis=0/2), merge, material(state), "
        "sculpt(points:[[x,y,z]],mode:standard/clay/inflate/move/pinch/twist/crease/polish/add/carve/smooth/paint/flatten/trim/fill/erode,"
        "normal:[x,y,z] outward (default +Y),anchor:[x,y,z] plane origin (default first point),plane:optional integer on dominant axis,"
        "delta:[x,y,z] for move only (one point,max length 32),invert:bool for standard/clay/inflate/crease/pinch/twist,"
        "symmetry:optional x/y/z/xy/xz/yz/xyz around asset pivot,brush:round/box/soft,radius:1..16,"
        "strength:1..100,decay:0..100 percent,falloff:0 linear/1 constant/2 smooth,state): integer model coordinates, commits one undoable stroke. "
        "blockShape(shape,position,size,subtract,replace): voxel edit folded into initial part, no new "
        "outliner part. "
        "pivot(target=asset or selected part,position or mode=bottom/center/selection), opening(position), "
        "openingTransform(id,position,size,rotation), remove, undo, redo, save, save_as(name), "
        "settings(category,placement,groundBlend). "
        "Building drafts do not affect scene/library until save. Part rotation/scaling uses each part's own pivot; "
        "the asset pivot controls scene placement. "
        "Transform integer voxels in 90-degree steps; opening rotations are arbitrary. "
        "Mutations require expected_revision. edit operation=add/patch/remove/graph/replace; data uses the "
        "inspect schema. file operation=save_graph/load_graph/save_asset/load_asset. Scene edits are one "
        "undo "
        "command and use the same revision as GUI.",
        {{"action", str},
         {"name", str},
         {"graph_id", str},
         {"surface_material", boolean},
         {"include_edits",boolean},{"bundle",boolean},{"confirm",boolean},
         {"path", str},
         {"asset_id", str},
         {"kind", str},
         {"x", integer},
         {"y", integer},
         {"z", integer},
         {"id", str},
         {"operation", str},
         {"data", QJsonObject{{"type", "object"}}},
         {"expected_revision", revision}},
        {"action"}, false);
    add("catalog",
        "Search loaded version's block names, visual properties and suggested states. JAR assets do not "
        "define all gameplay defaults. Even without resources, use minecraft:snow_block for a full snow block "
        "or minecraft:snow[layers=1] for ground snow (layers 1-8, default 1).",
        {{"query", str}, {"limit", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 200}}}}, {},
        true);
    add("read_region",
        "Read up to 16384 blocks in inclusive bounds, with a state palette. Flat array ordering is y,z,x (x "
        "fastest).",
        {{"min", position}, {"max", position}}, {"min", "max"}, true);
    const QJsonObject entry{{"type", "object"},
                            {"properties", QJsonObject{{"position", position}, {"block", str}}},
                            {"required", QJsonArray{"position", "block"}},
                            {"additionalProperties", false}};
    add("set_blocks",
        "Atomically set 1..65536 unique cells. One undo step. block syntax: "
        "minecraft:oak_door[half=lower,facing=north]. Place paired blocks and connections explicitly; no "
        "game physics.",
        {{"blocks", QJsonObject{{"type", "array"}, {"items", entry}, {"minItems", 1}, {"maxItems", 65536}}},
         {"expected_revision", revision}},
        {"blocks", "expected_revision"}, false);
    add("fill_box",
        "Fill an inclusive cuboid of up to 65536 cells as one undo step. hollow=true writes only boundary "
        "cells and preserves the interior.",
        {{"min", position},
         {"max", position},
         {"block", str},
         {"hollow", boolean},
         {"expected_revision", revision}},
        {"min", "max", "block", "expected_revision"}, false);
    add("sculpt",
        "Apply one terrain brush stamp. Tools: 0 raise/lower, 1 flatten, 4 paint, 5 smooth. "
        "radius "
        "1..16, strength 1..4. material_id is a read_region palette index (default stone). reverse flips the "
        "tool. Flatten preserves cavities and caps the surface; fill_holes optionally fills air to "
        "fill_depth below it. target_id selects a terrain instance or terrain-foundation; omitted uses "
        "world_info.active_terrain_target. Brush radius is in target-local blocks; edits follow transforms. "
        "Legacy sculpt-layer IDs remain valid explicit targets.",
        {{"position", position},
         {"target_id", str},
         {"tool", QJsonObject{{"type", "integer"}, {"enum", QJsonArray{0, 1, 4, 5}}}},
         {"radius", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 16}}},
         {"strength", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 4}}},
         {"material_id", integer},
         {"reverse", boolean},
         {"fill_holes", boolean},
         {"decay", QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
         {"fill_depth", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 383}}},
         {"shape", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 1}}},
         {"falloff", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 2}}},
         {"flatten_mode", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 2}}},
         {"expected_revision", revision}},
        {"position", "tool", "radius", "strength", "expected_revision"}, false);
    add("terrain_target",
        "Select a scene terrain instance, terrain-foundation, or a legacy sculpt layer as the brush/region "
        "target. "
        "Optional solo isolates it for viewport inspection only; save and export always retain the complete "
        "project. "
        "Inspect world_info.active_terrain_target. One stroke keeps its captured target.",
        {{"id", str}, {"solo", boolean}, {"expected_revision", revision}}, {"id", "expected_revision"},
        false);
    add("terrain_graph",
        "Inspect loaded terrain assets and node_types or pass id to read its editable graph. "
        "Use expected_revision with stage (id and graph), build (id, uses latest draft) or create "
        "(preset 1-10, including 7 shelf, 8 islands, 9 basalt, 10 lava rift). Optional edge 2-16384, defaults to stored buildEdge. Inspect reports scale, pending and states. "
        "Use split with id, columns and rows (2x1, 1x2 or 2x2) for built upright placed terrain without local brush edits. "
        "Linked tiles share the full domain and graph. Use scale.tileGroup (first id) to inspect, stage and build for all. "
        "Use merge with any tile id before moving, resizing or editing the source. Both require expected_revision. "
        "Build/create return job_id. Use status/cancel with that job_id for terrain builds. "
        "Check state=completed and re-read revision before editing. Cancel preserves the last successful build.",
        {{"action",str},{"id",str},{"job_id",str},{"preset",integer},{"edge",integer},{"columns",integer},{"rows",integer},
         {"graph",QJsonObject{{"type","object"}}},{"expected_revision",revision}},{"action"},false);
    add("terrain_instance",
        "Atomically adjust an existing heightmap instance. Inspect world_info.terrain_instances first. "
        "Loaded terrain assets also accept edits by terrain_graph id. Set previewEdge (32..2049), "
        "buildEdge (2..16384), sampleX/sampleZ (integer block offsets +/-2000000, independent of placement). "
        "Rebuild when pending. One transaction rejects invalid fields together. "
        "Set changes.inverted to a boolean to reflect relief around low + y. "
        "changes may contain x,y,z,rotationX/Y/Z (-180..180),scaleX/Y/Z (1..1600 "
        "percent),width,depth,low,high,blend (0 replace,1 add,2 max,3 min,4 smart maximum or smart minimum when inverted),opacity (0..100),"
        "feather (0..50, modes 0-3),blendSmoothness (0..128 vertical blocks),blendEdge (0..1024 local "
        "surface blocks, clamped to half extent). Smart mode uses absolute height, adds at most "
        "blendSmoothness/4 near crossings and fades inside edges; both zero means hard max. "
        "enabled,name. Embedded image data is unchanged. One shared undo step.",
        {{"id", str}, {"changes", QJsonObject{{"type", "object"}}}, {"expected_revision", revision}},
        {"id", "changes", "expected_revision"}, false);
    add("sculpt_layer",
        "Manage additive sculpt layers. action: add/select/visible/rename/remove. Existing layers need id. "
        "visible needs enabled, rename needs name. Base cannot be removed. Inspect world_info.sculpt_layers. "
        "Sculpt changes relative height on active layer.",
        {{"action", str}, {"id", str}, {"name", str}, {"enabled", boolean}, {"expected_revision", revision}},
        {"action", "expected_revision"}, false);
    add("environment",
        "Change viewport environment only (water, waterWaves, waterReflections, shadows, clouds, night: bool; "
        "waveStrength/waveDensity/waveSpeed/waterFoamStrength/cloudDensity/cloudSpeed: "
        "integer 0..100; "
        "waterFogDensity: 0..200 (percent extinction per metre), waterFogStart: 0..128 metres; "
        "waterFogColor/waterSurfaceColor/waterReflectionColor/waterFoamColor: #RRGGBB; waterFoamWidth: "
        "integer 1..32); shared undo and project persistence. Changes: "
        "enabled,sky,sun,atmosphere "
        "(bool); skyIntensity 0..200, sunIntensity 0..300 percent; azimuth -180..180, elevation 0..90 "
        "degrees; "
        "haze 0..100, exposure -30..30 tenths EV; skyColor,horizonColor,groundColor,sunColor #RRGGBB; "
        "skyTexturePath is an optional local 2:1 equirectangular HDR/EXR/PNG/JPG/TGA/BMP image. "
        "HDR/EXR retain linear high-dynamic-range values; DDS and KTX2 are not supported. "
        "Clouds use a low-cost spherical noise layer; "
        "volumetric clouds and GI are not included.",
        {{"changes", QJsonObject{{"type", "object"}}}, {"expected_revision", revision}},
        {"changes", "expected_revision"}, false);
    add("undo", "Undo the latest shared GUI/MCP command. Check the revision first.",
        {{"expected_revision", revision}}, {"expected_revision"}, false);
    const QJsonObject column{{"type", "array"}, {"items", integer}, {"minItems", 2}, {"maxItems", 2}};
    add("height_region",
        "Start asynchronous height offset on the active sculpt layer. Inclusive min/max [x,z], up to "
        "1048576 columns and a 256 MiB workspace estimate. Offset -381..381 excluding zero. Returns "
        "job_id immediately; poll/cancel with region_job. Atomic commit with one undo; leaves selection "
        "unchanged.",
        {{"min", column}, {"max", column}, {"offset", integer}, {"expected_revision", revision}},
        {"min", "max", "offset", "expected_revision"}, false);
    add("region_job",
        "Inspect or cancel the latest height-region job by exact job_id, even while busy. "
        "action=status/cancel. "
        "Cancel is a request, not confirmation: poll until cancelled/completed/failed. Completed jobs cannot "
        "be cancelled. IDs expire on new/open project or a newer job; stale IDs never cancel newer work.",
        {{"job_id", str},
         {"action", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"status", "cancel"}}}}},
        {"job_id", "action"}, false);
    add("redo", "Redo the latest undone shared command.", {{"expected_revision", revision}},
        {"expected_revision"}, false);
    add("camera",
        "Inspect or set preview camera. position is [x,y,z], yaw/pitch in degrees. reset=true frames the "
        "world. The default renderer combines error-bounded terrain with ready local voxel chunks. "
        "world_info.preview reports scope/error/readiness. Does not alter world "
        "data.",
        {{"position", QJsonObject{{"type", "array"},
                                  {"items", QJsonObject{{"type", "number"}}},
                                  {"minItems", 3},
                                  {"maxItems", 3}}},
         {"surface_view", QJsonObject{{"type","integer"},{"minimum",0},{"maximum",2},
              {"description","0 actual scene, 1 continuous albedo, 2 mapped blocks. Viewport only."}}},
         {"yaw", QJsonObject{{"type", "number"}}},
         {"pitch", QJsonObject{{"type", "number"}}},
         {"reset", boolean}},
        {}, false);
    add("screenshot",
        "Capture the editor window as PNG for visual feedback. Wait until world_info.mesh_busy=false and "
        "world_info.rendering.upload_pending=false; upload_failed must also be false. No "
        "files are written.",
        {}, {}, true);
    add("render_full_map",
        "Render a frozen full scene from the current camera using native block/model geometry, independent "
        "of viewport LOD. "
        "action=start requires expected_revision and a new absolute local PNG path (existing files are "
        "refused). "
        "width/height=64..4096, samples=1 or 4. Returns asynchronous job_id; poll status or cancel with that "
        "ID. "
        "Lighting/water are an offline approximation, not Minecraft shader-pack output. Solo preview is "
        "ignored.",
        {{"action", str},
         {"job_id", str},
         {"path", str},
         {"width", integer},
         {"height", integer},
         {"samples", integer},
         {"expected_revision", revision}},
        {"action"}, false);
    return tools;
}
} // namespace
McpServer::McpServer(Editor *editor) : QObject(editor), m_editor(editor) {
    connect(&m_discovery, &QLocalServer::newConnection, this, [this] {
        while (auto *socket=m_discovery.nextPendingConnection()) {
            connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
            // The separate discovery pipe has the same current-user ACL as
            // the editor pipe. Tokens remain confined to the local user.
            const auto config=QJsonDocument::fromJson(configuration().toUtf8()).object();
            QJsonObject info{{"pid",double(QCoreApplication::applicationPid())},
                             {"directory",QCoreApplication::applicationDirPath()},
                             {"configuration",config}};
            socket->write(QJsonDocument(info).toJson(QJsonDocument::Compact)+'\n');
            socket->disconnectFromServer();
        }
    });
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (auto *socket = m_server.nextPendingConnection()) {
            m_clients.insert(socket);
            socket->setReadBufferSize(8 * 1024 * 1024 + 1);
            auto buffer = std::make_shared<QByteArray>();
            auto initialized = std::make_shared<int>(0);
            connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
                m_clients.remove(socket);
                socket->deleteLater();
            });
            // executeTool may enter a nested event loop for generation. Disabling
            // MCP there can delete the socket before this callback resumes.
            const QPointer<QLocalSocket> guardedSocket(socket);
            connect(socket, &QLocalSocket::readyRead, this, [this, guardedSocket, buffer, initialized] {
                auto *socket = guardedSocket.data();
                if (!socket)
                    return;
                buffer->append(socket->readAll());
                if (buffer->size() > 8 * 1024 * 1024) {
                    socket->abort();
                    return;
                }
                int newline;
                while ((newline = buffer->indexOf('\n')) >= 0) {
                    auto line = buffer->left(newline);
                    buffer->remove(0, newline + 1);
                    auto envelope = QJsonDocument::fromJson(line).object();
                    if (envelope["token"].toString() != m_token) {
                        socket->abort();
                        return;
                    }
                    const QJsonObject request = envelope["request"].toObject();
                    auto id = request["id"];
                    bool hasId = request.contains("id");
                    QString method = request["method"].toString();
                    QJsonObject response{{"jsonrpc", "2.0"}, {"id", id}}, result;
                    auto protocolError = [&](int code, QString message) {
                        response["error"] = QJsonObject{{"code", code}, {"message", message}};
                    };
                    if (request["jsonrpc"].toString() != "2.0" || method.isEmpty())
                        protocolError(-32600, "Invalid Request");
                    else if (method == "initialize") {
                        *initialized = 1;
                        result = {
                            {"protocolVersion", "2025-06-18"},
                            {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", false}}}}},
                            {"serverInfo", QJsonObject{{"name", "Worldbench"},
                                                       {"version", QCoreApplication::applicationVersion()}}},
                            {"instructions",
                             "Local editor session. Read world_info and catalog before editing. Writes "
                             "require expected_revision and are undoable. The user can edit concurrently. "
                             "Assets are not game physics: place door halves and fence connection states "
                             "explicitly. Do not save/export unless the user handles it in the UI."}};
                    } else if (method == "notifications/initialized" && *initialized == 1) {
                        *initialized = 2;
                    } else if (method == "ping")
                        result = {};
                    else if (method.startsWith("notifications/")) {
                    } else if (*initialized != 2)
                        protocolError(-32002, "Initialize the MCP session first");
                    else if (method == "tools/list")
                        result = {{"tools", toolList()}};
                    else if (method == "tools/call") {
                        const auto params = request["params"].toObject();
                        const auto name = params["name"].toString();
                        try {
                            QJsonObject output = m_editor->executeTool(name, params["arguments"].toObject());
                            QJsonArray content;
                            if (output.contains("png"))
                                content << QJsonObject{
                                    {"type", "image"}, {"mimeType", "image/png"}, {"data", output["png"]}};
                            else
                                content
                                    << QJsonObject{{"type", "text"},
                                                   {"text", QString::fromUtf8(QJsonDocument(output).toJson(
                                                                QJsonDocument::Compact))}};
                            result = {{"content", content}, {"isError", false}};
                            m_activity =
                                "已执行 " + name + " · revision " + QString::number(m_editor->revision());
                        } catch (const std::exception &e) {
                            result = {
                                {"content", QJsonArray{QJsonObject{{"type", "text"},
                                                                   {"text", QString::fromUtf8(e.what())}}}},
                                {"isError", true}};
                            m_activity = "已拒绝 " + name + "：" + QString::fromUtf8(e.what());
                        }
                        emit m_editor->mcpActivityChanged();
                    } else
                        protocolError(-32601, "Method not found");
                    if (!guardedSocket || guardedSocket->state() != QLocalSocket::ConnectedState)
                        return;
                    if (hasId) {
                        if (!response.contains("error"))
                            response["result"] = result;
                        socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
                    }
                }
            });
        }
    });
}
void McpServer::setEnabled(bool enable) {
    if (enable == enabled())
        return;
    if (!enable) {
        m_discovery.close();
        m_server.close();
        const auto clients = m_clients;
        for (auto *c : clients)
            c->abort();
        m_token.clear();
        m_activity = "MCP 已关闭，客户端已断开";
        return;
    }
    m_name = "Worldbench-" + QUuid::createUuid().toString(QUuid::Id128);
    m_token = QUuid::createUuid().toString(QUuid::Id128) + QUuid::createUuid().toString(QUuid::Id128);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(m_name)) {
        emit m_editor->failure(m_server.errorString());
        return;
    }
    m_discovery.setSocketOptions(QLocalServer::UserAccessOption);
    const auto discovery="Worldbench-discovery-"+QString::number(QCoreApplication::applicationPid());
    if (!m_discovery.listen(discovery)) {
        m_server.close();
        m_token.clear();
        emit m_editor->failure("MCP 自动发现启动失败："+m_discovery.errorString());
        return;
    }
    m_activity = "MCP 已开启 · 本地当前用户 · 支持自动连接";
}
McpServer::~McpServer() {
    m_discovery.close();
    m_server.disconnect(this);
    const auto clients = m_clients;
    for (auto *client : clients) {
        client->disconnect(this);
        client->abort();
        delete client;
    }
    m_clients.clear();
    m_server.close();
}
QString McpServer::configuration() const {
    if (!enabled())
        return "请先启用 MCP，再复制客户端配置。";
    QJsonObject server{
        {"command", QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/WorldbenchMcp.exe")},
        {"args", QJsonArray{"--pipe", m_name, "--token", m_token}}};
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"mcpServers", QJsonObject{{"worldbench", server}}}})
                                 .toJson(QJsonDocument::Indented));
}
