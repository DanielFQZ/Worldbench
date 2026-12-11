"""Verify a real Worldbench executable through its real stdio bridge in isolation."""
import argparse
import base64
import json
from pathlib import Path
import queue
import shutil
import subprocess
import tempfile
import threading
import time

parser = argparse.ArgumentParser()
parser.add_argument("executable", type=Path)
parser.add_argument("--output", type=Path)
args = parser.parse_args()
checks = []
calls = {}

def check(condition, message):
    if not condition: raise AssertionError(message)
    checks.append(message)

class Bridge:
    def __init__(self, configuration):
        self.process = subprocess.Popen([configuration["command"], *configuration["args"]],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                        text=True, encoding="utf-8", bufsize=1)
        self.incoming = queue.Queue()
        self.serial = 0
        def read():
            for line in self.process.stdout:
                self.incoming.put(json.loads(line))
        threading.Thread(target=read, daemon=True).start()
        initialized = self.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
            "clientInfo": {"name": "Worldbench release verification", "version": "1"}})
        check(initialized["result"]["protocolVersion"] == "2025-06-18", "protocol negotiation")
        self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})

    def send(self, message):
        self.process.stdin.write(json.dumps(message, ensure_ascii=False) + "\n")
        self.process.stdin.flush()

    def request(self, method, params):
        self.serial += 1
        self.send({"jsonrpc": "2.0", "id": self.serial, "method": method, "params": params})
        reply = self.incoming.get(timeout=45)
        check(reply.get("id") == self.serial and "error" not in reply, "JSON-RPC response identity")
        return reply

    def call(self, name, arguments=None, error=False):
        calls[name] = calls.get(name, 0) + 1
        result = self.request("tools/call", {"name": name, "arguments": arguments or {}})["result"]
        check(bool(result.get("isError")) == error, f"{name}: expected {'rejection' if error else 'success'}: {str(result)[:240] if result.get('isError') != error else ''}")
        content = result["content"][0]
        if error or content["type"] == "image": return content
        return json.loads(content["text"])

    def stop(self):
        if self.process.poll() is None:
            self.process.terminate()
            self.process.wait(timeout=5)

with tempfile.TemporaryDirectory(prefix="Worldbench-executable-mcp-") as temporary:
    base = Path(temporary)
    profile = base / "profile"
    profile.mkdir()
    bridge = None
    with (base / "process.log").open("wb") as log:
        application = subprocess.Popen([str(args.executable.resolve()), "--automation-test", str(profile)], stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 45
            while not (profile / "mcp.json").exists():
                check(application.poll() is None, "executable remains running during startup")
                if time.monotonic() > deadline: raise TimeoutError("MCP configuration not produced")
                time.sleep(.1)
            configuration = json.loads((profile / "mcp.json").read_text(encoding="utf-8"))["mcpServers"]["worldbench"]
            bridge = Bridge(configuration)
            tools = bridge.request("tools/list", {})["result"]["tools"]
            check(len(tools) == 18, "all 18 MCP tools discoverable")
            environment_description = next(t["description"] for t in tools if t["name"] == "environment")
            check("DDS and KTX2 are not supported" in environment_description, "sky format description matches implementation")
            creation_description = next(t["description"] for t in tools if t["name"] == "creation")
            check("each part's own pivot" in creation_description and "asset pivot controls scene placement" in creation_description,
                  "building pivot description distinguishes part transforms from asset placement")
            def ready(mesh=False):
                end = time.monotonic() + 45
                while True:
                    info = bridge.call("world_info")
                    if not info["busy"] and (not mesh or not info["mesh_busy"]): return info
                    if time.monotonic() > end: raise TimeoutError("Editor did not settle")
                    time.sleep(.1)
            def mutate(name, values=None, error=False):
                return bridge.call(name, {**(values or {}), "expected_revision": ready()["revision"]}, error)
            initial_info = ready(mesh=True)
            sea_before = initial_info["sea_level"]
            mutate("creation", {"action": "set_sea_level", "y": 65})
            check(ready(mesh=True)["sea_level"] == 65, "sea level commits through real stdio")
            water = bridge.call("read_region", {"min": [0, 65, 0], "max": [0, 66, 0]})
            check([water["palette"][v] for v in water["blocks"]] == ["minecraft:water[level=0]", "minecraft:air"], "authoritative sea top and air above")
            mutate("undo")
            check(ready()["sea_level"] == sea_before, "one undo restores sea")
            mutate("redo")
            check(ready()["sea_level"] == 65, "redo restores sea")
            sea_revision = ready()["revision"]
            for invalid in (-65, 320, 1.5, "20"):
                mutate("creation", {"action": "set_sea_level", "y": invalid}, error=True)
            check(ready()["revision"] == sea_revision, "invalid sea values are atomic")
            mutate("undo")
            budget_info = initial_info["preview"]
            check(budget_info["physical_memory_bytes"] > 0 and budget_info["terrain_memory_percent"] == 50 and
                  abs(budget_info["terrain_memory_budget_bytes"] * 2 - budget_info["physical_memory_bytes"]) <= 1,
                  "installed executable detects physical RAM and applies fifty-percent work budget")
            check(bridge.call("catalog", {"query": "stone", "limit": 10})["matches"] > 0, "block catalog query")
            before = ready()["revision"]
            mutate("set_blocks", {"blocks": [{"position": [0, 100, 0], "block": "minecraft:glass"}]})
            region = bridge.call("read_region", {"min": [0, 100, 0], "max": [0, 100, 0]})
            check(region["palette"][region["blocks"][0]] == "minecraft:glass", "MCP write/read round trip")
            bridge.call("undo", {"expected_revision": before}, error=True)
            mutate("fill_box", {"min": [1, 100, 1], "max": [2, 100, 2], "block": "minecraft:stone"})
            mutate("undo")
            empty = bridge.call("read_region", {"min": [1, 100, 1], "max": [2, 100, 2]})
            check(all(empty["palette"][i] == "minecraft:air" for i in empty["blocks"]), "one undo removes fill")
            mutate("redo")
            filled = bridge.call("read_region", {"min": [1, 100, 1], "max": [2, 100, 2]})
            check(all(filled["palette"][i] == "minecraft:stone" for i in filled["blocks"]), "redo restores fill")
            mutate("sculpt_layer", {"action": "add"})
            mutate("sculpt", {"position": [4, 30, 4], "tool": 0, "radius": 1, "strength": 1})
            revision_before_retired = ready()["revision"]
            for retired in (2, 3):
                mutate("sculpt", {"position": [4, 30, 4], "tool": retired, "radius": 1, "strength": 1}, error=True)
            check(ready()["revision"] == revision_before_retired, "retired volume brushes reject without mutation")
            job = mutate("height_region", {"min": [-2, -2], "max": [2, 2], "offset": 1})
            deadline = time.monotonic() + 30
            while job["state"] not in ("completed", "failed", "cancelled"):
                if time.monotonic() > deadline: raise TimeoutError("region job")
                time.sleep(.05)
                job = bridge.call("region_job", {"job_id": job["job_id"], "action": "status"})
            check(job["state"] == "completed", "asynchronous height job completes")
            mutate("environment", {"changes": {"skyIntensity": 110}})
            mutate("terrain_instance", {"id": "missing-instance", "changes": {"x": 1}}, error=True)
            created = mutate("creation", {"action": "new_graph", "name": "MCP release test", "surface_material": True})
            graph_id = created["creation"]["graphs"][-1]["id"]
            mutate("creation", {"action": "new_volume", "graph_id": graph_id})
            asset = {"id": "mcp-test-asset", "name": "MCP asset", "width": 4, "height": 4, "depth": 4,
                     "pivot": [0, 0, 0], "category": "open", "blocks": [{"x": 0, "y": 0, "z": 0, "state": "minecraft:stone"}]}
            mutate("creation", {"action": "edit", "operation": "add", "data": {"kind": "assets", "changes": asset}})
            saved_revision = ready()["revision"]
            mutate("creation", {"action": "edit", "operation": "patch", "data": {"kind": "assets", "id": asset["id"],
                    "changes": {"blocks": [{"x": "bad", "y": 0, "z": 0, "state": "minecraft:stone"}]}}}, error=True)
            check(ready()["revision"] == saved_revision, "invalid asset input is atomic")
            mutate("creation", {"action": "cave_analysis", "asset_id": asset["id"]})
            mutate("creation", {"action": "place_asset", "asset_id": asset["id"], "x": 8, "y": 100, "z": 8})
            mutate("unknown_tool", error=True)
            building = mutate("creation", {"action": "model_new", "name": "MCP modular building", "kind": "open"})
            building_id = building["asset_id"]
            def model(operation, data=None, error=False):
                draft = bridge.call("creation", {"action": "model_inspect"})
                return mutate("creation", {"action": "model", "operation": operation,
                    "data": {**(data or {}), "draft_revision": draft["draft_revision"]}}, error=error)
            model("shape", {"shape": "cuboid", "size": [5, 5, 5], "position": [0, 0, 0], "hollow": True})
            draft = bridge.call("creation", {"action": "model_inspect"})
            check(draft["blocks"] == 98 and draft["modified"], "executable builds editable modular draft")
            part_id = draft["parts"][-1]["id"]
            model("modifier", {"operation": "add", "id": part_id})
            array_draft = bridge.call("creation", {"action": "model_inspect"})
            array_id = array_draft["parts"][-1]["modifiers"][0]["id"]
            check(array_draft["blocks"] == 196 and len(array_draft["parts"]) == len(draft["parts"]), "array retains one component over executable MCP")
            model("modifier", {"operation": "update", "id": part_id, "modifierId": array_id, "count": 3})
            check(bridge.call("creation", {"action": "model_inspect"})["blocks"] == 294, "executable MCP updates array")
            model("modifier", {"operation": "apply", "id": part_id, "modifierId": array_id})
            baked = bridge.call("creation", {"action": "model_inspect"})
            check(baked["blocks"] == 294 and baked["parts"][-1]["modifiers"] == [], "executable MCP bakes array")
            model("undo")
            check(len(bridge.call("creation", {"action": "model_inspect"})["parts"][-1]["modifiers"]) == 1, "undo restores modifier recipe")
            model("modifier", {"operation": "remove", "id": part_id, "modifierId": array_id})
            model("select", {"id": part_id})
            model("pivot", {"position": [1, 2, 3]})
            part_pivot = bridge.call("creation", {"action": "model_inspect"})
            check(part_pivot["parts"][-1]["partPivot"] == [1, 2, 3] and part_pivot["pivot"] == draft["pivot"] and part_pivot["blocks"] == 98, "selected-part pivot preserves asset pivot and geometry")
            model("undo")
            model("selectionBox", {"action": "add", "position": [0, 0, 0], "size": [2, 5, 5]})
            first_selection = bridge.call("creation", {"action": "model_inspect"})
            check(len(first_selection["selectionBoxes"]) == 1, "MCP creates persistent volume selection")
            model("selectionBox", {"action": "add", "position": [0, 0, 0], "size": [2, 5, 5]})
            duplicate_selection = bridge.call("creation", {"action": "model_inspect"})
            check(duplicate_selection["selectedCells"] == first_selection["selectedCells"], "MCP overlapping boxes deduplicate selected cells")
            model("selectionBox", {"action": "update", "field": "size", "axis": 0, "value": 0}, error=True)
            check(bridge.call("creation", {"action": "model_inspect"})["selectionBoxes"] == duplicate_selection["selectionBoxes"], "MCP invalid box update is atomic")
            model("undo")
            check(len(bridge.call("creation", {"action": "model_inspect"})["selectionBoxes"]) == 1, "MCP undo removes only latest selection box")
            model("redo")
            check(len(bridge.call("creation", {"action": "model_inspect"})["selectionBoxes"]) == 2, "MCP redo restores selection-only history")
            model("clearSelection")
            cleared = bridge.call("creation", {"action": "model_inspect"})
            check(cleared["selectionBoxes"] == [] and cleared["blocks"] == 98, "MCP clearing boxes preserves geometry")
            model("visible", {"id": part_id, "visible": False})
            check(bridge.call("creation", {"action": "model_inspect"})["blocks"] == 0, "hidden part excluded from composition")
            model("undo")
            baseline = bridge.call("creation", {"action": "model_inspect"})
            model("blockShape", {"shape": "cuboid", "size": [2, 2, 2], "position": [8, 0, 8], "subtract": False, "replace": False, "hollow": False})
            block_edit = bridge.call("creation", {"action": "model_inspect"})
            check(block_edit["blocks"] == baseline["blocks"] + 8 and len(block_edit["parts"]) == len(baseline["parts"]), "MCP block shape adds geometry without an outliner part")
            model("undo")
            check(bridge.call("creation", {"action": "model_inspect"})["blocks"] == baseline["blocks"], "MCP block shape undo is atomic")
            model("blockShape", {"shape": "cuboid", "size": [2, 5, 5], "position": [0, 0, 0], "subtract": True, "replace": False})
            check(bridge.call("creation", {"action": "model_inspect"})["blocks"] < baseline["blocks"], "MCP block shape subtracts existing geometry")
            model("undo")
            down_vertices = [[0,4,0],[0,4,2],[0,0,2],[0,0,0],[2,4,0],[2,4,2],[2,0,2],[2,0,0]]
            for operation in ("shape", "blockShape"):
                model(operation, {"shape": "cuboid", "size": [2,4,2], "position": [8,-3,8],
                    "vertices": down_vertices, "subtract": False, "replace": False, "hollow": False})
                down_draft = bridge.call("creation", {"action": "model_inspect"})
                check(down_draft["blocks"] == baseline["blocks"] + 16 and
                    len(down_draft["parts"]) == len(baseline["parts"]) + (operation == "shape"),
                    "executable MCP accepts the downward GUI recipe with correct part ownership")
                model("undo")
                check(bridge.call("creation", {"action": "model_inspect"})["blocks"] == baseline["blocks"],
                    "downward executable MCP edit undoes as one transaction")
            model("save")
            check(not bridge.call("creation", {"action": "model_inspect"})["modified"], "building saved to native asset")
            mutate("creation", {"action": "place_asset", "asset_id": building_id, "x": 12, "y": 90, "z": 12})
            model("pivot", {"position": [2, 0, 2], "target": "asset"})
            model("save")
            placed = next(p for p in bridge.call("creation", {"action": "inspect"})["creation"]["presets"] if p["assetId"] == building_id)
            check(placed["position"] == [14, 90, 14], "saved pivot compensates existing placement")
            mutate("creation", {"action": "model", "operation": "remove", "data": {"id": part_id, "draft_revision": -1}}, error=True)
            model("save_as", {"name": "MCP building variant"})
            check(bridge.call("creation", {"action": "model_inspect"})["name"] == "MCP building variant", "MCP save as uses data name and selects independent asset")
            bridge.call("camera", {"position": [26, 119, 30], "yaw": -35, "pitch": -28})
            ready(mesh=True)
            time.sleep(.3)
            capture = bridge.call("screenshot")
            png = base64.b64decode(capture["data"], validate=True)
            check(png.startswith(b"\x89PNG\r\n\x1a\n") and len(png) > 1000, "real executable viewport screenshot")
            render_path = base / "full-map.png"
            render_revision = ready()["revision"]
            render_job = mutate("render_full_map", {"action": "start", "path": str(render_path), "width": 256, "height": 192, "samples": 4})
            deadline = time.monotonic() + 60
            while render_job["busy"]:
                if time.monotonic() > deadline: raise TimeoutError("full-map render")
                time.sleep(.1)
                render_job = bridge.call("render_full_map", {"action": "status", "job_id": render_job["job_id"]})
            full_png = render_path.read_bytes()
            check(render_job["state"] == "completed" and full_png.startswith(b"\x89PNG\r\n\x1a\n"), "real executable full-map PNG")
            check(ready()["revision"] == render_revision, "render snapshot does not edit world")
            mutate("render_full_map", {"action": "start", "path": str(render_path)}, error=True)
            check(render_path.read_bytes() == full_png, "existing full-map image is protected")
            cancelled_path = base / "cancelled-full-map.png"
            render_job = mutate("render_full_map", {"action": "start", "path": str(cancelled_path), "width": 4096, "height": 4096})
            bridge.call("render_full_map", {"action": "cancel", "job_id": render_job["job_id"]})
            deadline = time.monotonic() + 15
            while render_job["busy"]:
                if time.monotonic() > deadline: raise TimeoutError("full-map cancellation")
                time.sleep(.05)
                render_job = bridge.call("render_full_map", {"action": "status", "job_id": render_job["job_id"]})
            check(render_job["state"] == "cancelled" and not cancelled_path.exists(), "real executable cancels without partial output")
            bridge.stop()
            check(application.poll() is None, "disconnect does not terminate executable")
            bridge = Bridge(configuration)
            check(bridge.call("world_info")["revision"] >= saved_revision, "reconnect reads preserved world")
            # Exercise project/library commands through the packaged stdio executable.
            mutate("creation", {"action": "project_copy", "path": str(base), "name": "目录项目 A"})
            project_info = ready(mesh=True)
            content = Path(project_info["project_content_path"])
            project_path = Path(project_info["project_path"])
            check(project_info["library_scope"] == "project" and content.is_dir() and project_path.is_file(),
                  "MCP creates an independent directory project")
            check((content / "MCP asset.wbasset").read_bytes().startswith(b"WBASSET2"), "project contains native named wbasset")
            mutate("creation", {"action": "library_folder", "path": "建筑"})
            mutate("creation", {"action": "library_move", "id": asset["id"], "path": "建筑"})
            mutate("creation", {"action": "library_rename", "id": asset["id"], "name": "石建筑"})
            named = content / "建筑" / "石建筑.wbasset"
            check(named.is_file(), "MCP rename and move use actual files")
            renamed = named.with_name("外部重命名.wbasset")
            named.rename(renamed)
            mutate("creation", {"action": "library_refresh"})
            check(any(row["id"] == asset["id"] and row["name"] == "外部重命名"
                      for row in ready()["creation"]["library"]), "MCP refresh recognizes external rename")
            mutate("creation", {"action": "library_delete", "id": asset["id"]}, error=True)
            check(renamed.is_file(), "referenced project asset deletion is blocked")
            mutate("creation", {"action": "project_save"})
            mutate("creation", {"action": "project_copy", "path": str(base), "name": "目录项目 B"})
            copied_content = Path(ready(mesh=True)["project_content_path"])
            check((copied_content / "建筑" / "外部重命名.wbasset").is_file(), "project copy carries native Content")
            mutate("creation", {"action": "library_scope", "kind": "shared"})
            mutate("creation", {"action": "library_delete", "id": asset["id"]})
            mutate("creation", {"action": "project_open", "path": str(project_path)})
            check(ready(mesh=True)["library_scope"] == "project" and renamed.is_file(),
                  "project survives shared source deletion and reopen")
            report = {"executable": str(args.executable.resolve()), "passed": True, "checks": len(checks),
                      "discovered_tools": [t["name"] for t in tools], "tool_calls": calls,
                      "read_only_error_cases": ["terrain_instance: missing id", "unknown_tool"],
                      "profile_isolated": True, "screenshot_bytes": len(png)}
            if args.output:
                args.output.parent.mkdir(parents=True, exist_ok=True)
                args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
                args.output.with_suffix(".png").write_bytes(png)
                args.output.with_suffix(".full-map.png").write_bytes(full_png)
            print(json.dumps(report, ensure_ascii=False))
        except Exception:
            log.flush()
            print((base / "process.log").read_text(encoding="utf-8", errors="replace")[-5000:])
            raise
        finally:
            if bridge: bridge.stop()
            if application.poll() is None:
                application.terminate()
                application.wait(timeout=10)
