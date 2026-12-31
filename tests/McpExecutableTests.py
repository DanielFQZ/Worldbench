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
import sys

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
            # The GUI starts MCP itself. A persistent client config contains
            # only the helper path and --pid, no copied one-session token.
            selected={"command":configuration["command"],"args":["--pid",str(application.pid)]}
            listing=subprocess.run([configuration["command"],"--list"],capture_output=True,text=True,timeout=10)
            check(listing.returncode==0,"automatic MCP session listing succeeds")
            listed=json.loads(listing.stdout)
            check(any(s["pid"]==application.pid for s in listed) and "token" not in listing.stdout,
                  "automatic discovery lists live PID without exposing tokens")
            invalid=subprocess.run([configuration["command"],"--pipe","missing"],capture_output=True,timeout=10)
            check(invalid.returncode==2,"incomplete explicit configuration is rejected")
            automatic=Bridge({"command":configuration["command"],"args":[]})
            check("result" in automatic.request("ping",{}),"no-argument helper connects to the sole matching session")
            automatic.stop()
            second_profile=base/"second-profile"
            second_profile.mkdir()
            second=subprocess.Popen([str(args.executable.resolve()),"--automation-test",str(second_profile)],stdout=log,stderr=log)
            try:
                deadline=time.monotonic()+45
                while not (second_profile/"mcp.json").exists():
                    check(second.poll() is None,"second editor remains running")
                    if time.monotonic()>deadline: raise TimeoutError("Second editor did not start")
                    time.sleep(.1)
                ambiguous=subprocess.run([configuration["command"]],input="",text=True,capture_output=True,timeout=10)
                check(ambiguous.returncode==3 and "Multiple" in ambiguous.stderr,
                      "multiple editors require explicit PID instead of choosing one")
                other=Bridge({"command":configuration["command"],"args":["--pid",str(second.pid)]})
                check("result" in other.request("ping",{}),"explicit PID connects with two editors open")
                # Hold the client's stdin open with an incomplete request during a normal close.
                if sys.platform == "win32":
                    import ctypes
                    from ctypes import wintypes
                    api = ctypes.windll.user32
                    windows = []
                    @ctypes.WINFUNCTYPE(wintypes.BOOL,wintypes.HWND,wintypes.LPARAM)
                    def collect(handle, unused):
                        pid = wintypes.DWORD()
                        api.GetWindowThreadProcessId(handle,ctypes.byref(pid))
                        if pid.value==second.pid and api.IsWindowVisible(handle):
                            title = ctypes.create_unicode_buffer(400)
                            api.GetWindowTextW(handle,title,400)
                            if "Worldbench" in title.value: windows.append(handle)
                        return True
                    api.EnumWindows(collect,0)
                    check(len(windows)==1,"isolated editor has a main window")
                    other.process.stdin.write('{"jsonrpc":')
                    other.process.stdin.flush()
                    check(api.PostMessageW(windows[0],16,0,0),"request window close")
                    check(second.wait(timeout=15)==0,"clean editor shutdown")
                    check(other.process.wait(timeout=6)==0,"idle MCP exits after editor close")
                other.stop()
                explicit=Bridge(configuration)
                check("result" in explicit.request("ping",{}),"legacy manual configuration stays compatible")
                explicit.stop()
            finally:
                # Termination can outlast startup while D3D releases resources.
                # Keep the log alive until the child actually exits.
                if second.poll() is None: second.terminate()
                second.wait(timeout=45)
            bridge = Bridge(selected)
            tools = bridge.request("tools/list", {})["result"]["tools"]
            check(len(tools) == 19, "all 19 MCP tools discoverable")
            check(all("createWater" not in t["description"] for t in tools), "no removed scene watershed command advertised")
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
            render = initial_info["rendering"]
            check(render["active_renderer"] == "qt" and not render["dxr_active"] and
                  render["shared_limit"] == "none" and not render["shared_frame_dropped"] and
                  all(k in render for k in ("shared_pending", "shared_geometry_budget_mib",
                                            "shared_texture_budget_mib", "dxgi_process_usage_mib")),
                  "renderer diagnostics distinguish default Qt from a blocked Wicked frame")
            catalog = bridge.call("terrain_graph", {"action": "inspect"})
            check({"shapes", "shelf", "crystallize", "displace", "voronoi", "waterways"} <=
                  {node["type"] for node in catalog["node_types"]}, "terrain catalog over stdio")
            def wait_job(job):
                end = time.monotonic() + 45
                while time.monotonic() < end:
                    status = bridge.call("terrain_graph", {"action": "status", "job_id": job["job_id"]})
                    if not status["busy"]:
                        return status
                    time.sleep(.02)
                raise TimeoutError("terrain job did not settle")
            mutate("terrain_graph", {"action":"create","preset":7,"edge":32768}, error=True)
            created = mutate("terrain_graph", {"action":"create","preset":7,"edge":192})
            check(wait_job(created)["state"] == "completed", "shelf preset builds asynchronously")
            terrain_id = created["id"]
            def inspect_graph():
                return bridge.call("terrain_graph", {"action":"inspect", "id":terrain_id})
            original_scale = inspect_graph()["scale"]
            change = {"id":terrain_id,"changes":{"width":1023,"depth":512,"sampleX":-93,"buildEdge":257}}
            for key,value in (("sampleX", True), ("sampleZ", "2"), ("previewEdge", 31),
                              ("buildEdge", 1), ("width", 33.5), ("depth", 0), ("low", 318)):
                mutate("terrain_instance", {**change,"changes":{**change["changes"],key:value}},error=True)
                check(inspect_graph()["scale"]==original_scale,"invalid scale patch is atomic")
            mutate("terrain_instance",{"id":terrain_id,"changes":{"previewEdge":137}})
            check(not inspect_graph()["pending"] and inspect_graph()["scale"]["previewWidth"]==137,
                  "preview setting leaves the production grid current")
            mutate("terrain_instance",change)
            scale=inspect_graph()["scale"]
            check(scale["pending"] and scale["buildDepth"]==129 and scale["spacingX"]==scale["spacingZ"] and
                  scale["sampleX"]==-93, "scale alone invalidates a clean terrain recipe")
            mutate("undo")
            check(not inspect_graph()["pending"], "undo restores scale signature")
            mutate("redo")
            check(inspect_graph()["pending"],"redo invalidates scale again")
            check(wait_job(mutate("terrain_graph",{"action":"build","id":terrain_id}))["state"]=="completed" and
                  not inspect_graph()["pending"],"build uses stored long edge")
            built=next(t for t in bridge.call("terrain_graph",{"action":"inspect"})["assets"] if t["id"]==terrain_id)
            check((built["width"],built["depth"])==(257,129),"rectangular output reported over stdio")
            for _ in range(3):mutate("undo")
            check(inspect_graph()["scale"]==original_scale,"undo settings and bake together")
            mutate("creation",{"action":"place_asset","asset_id":terrain_id,"x":0,"y":0,"z":0})
            placed=bridge.call("world_info")["terrain_instances"][-1]["id"]
            mutate("terrain_instance",{"id":placed,"changes":{"width":343,"sampleX":15}})
            check(wait_job(mutate("terrain_graph",{"action":"build","id":placed,"edge":129}))["state"]=="completed",
                  "build a different footprint of the same asset")
            inspect_placed=lambda:bridge.call("terrain_graph",{"action":"inspect","id":placed})
            snapshot=inspect_placed()
            halves={"action":"split","id":placed,"columns":2,"rows":2}
            for change in ({"rows":True},{"columns":3},{"rows":1,"columns":1},{"id":terrain_id},{"edge":65}):
                mutate("terrain_graph",{**halves,**change},error=True)
            check(inspect_placed()["scale"]==snapshot["scale"],"invalid splits keep the original footprint")
            linked=mutate("terrain_graph",halves)
            tiles=[item for item in linked["terrain_instances"] if item["scale"]["tileGroup"]==placed]
            check(len(tiles)==4 and sum(v["width"]*v["depth"] for v in tiles)==343*512 and
                  all(v["scale"]["domainWidth"]==343 and not v["pending"] for v in tiles),
                  "non-divisible extent is partitioned without losing columns")
            child=next(i["id"] for i in tiles if i["id"]!=placed)
            mutate("terrain_graph",{"action":"build","id":child},error=True)
            mutate("terrain_instance",{"id":child,"changes":{"x":30}},error=True)
            mutate("terrain_graph",{"action":"merge","id":child,"rows":1},error=True)
            check(wait_job(mutate("terrain_graph",{"action":"build","id":placed,"edge":151}))["state"]=="completed",
                  "single shared rebuild")
            check(sum(1 for t in ready()["terrain_instances"] if t["scale"]["tileGroup"]==placed and
                      t["scale"]["buildEdge"]==151 and not t["pending"])==4,"all four tiles publish together")
            mutate("undo")
            mutate("terrain_graph",{"action":"merge","id":child})
            check(inspect_placed()["scale"]==snapshot["scale"],"merged terrain restores its original scale")
            mutate("undo")
            mutate("undo")
            check(inspect_placed()["scale"]==snapshot["scale"],"undo removes all four tiles together")
            check(wait_job(mutate("terrain_graph",{"action":"build","id":terrain_id,"edge":161}))["state"]=="completed",
                  "rebuild library source independently")
            after_copy=inspect_placed()
            check(after_copy["scale"]==snapshot["scale"] and after_copy["graph"]==snapshot["graph"] and
                  not after_copy["pending"] and after_copy["scale"]["buildEdge"]==129,
                  "independent placement retains its channels and resolution")
            for _ in range(4):mutate("undo")
            graph = inspect_graph()["graph"]
            next(node for node in graph["nodes"] if node["type"]=="shelf")["parameters"]["shelfWidth"] = .15
            stage = {"action":"stage","id":terrain_id,"graph":graph}
            bridge.call("terrain_graph", {**stage, "expected_revision":initial_info["revision"]}, error=True)
            check(mutate("terrain_graph", stage)["pending"], "stage shelf width without replacing raster")
            mutate("undo")
            check(not inspect_graph()["pending"], "terrain draft undo over stdio")
            mutate("redo")
            check(inspect_graph()["pending"], "terrain draft redo over stdio")
            job = mutate("terrain_graph", {"action":"build","id":terrain_id,"edge":4096})
            bridge.call("terrain_graph", {"action":"cancel","job_id":created["job_id"]}, error=True)
            bridge.call("terrain_graph", {"action":"cancel","job_id":job["job_id"]})
            check(wait_job(job)["state"]=="cancelled" and inspect_graph()["pending"],
                  "cancel only the current build and retain draft")
            job = mutate("terrain_graph", {"action":"build","id":terrain_id,"edge":256})
            check(wait_job(job)["state"]=="completed" and not inspect_graph()["pending"],
                  "apply draft to raster over stdio")
            assets = bridge.call("terrain_graph", {"action":"inspect"})["assets"]
            check(next(t["width"] for t in assets if t["id"]==terrain_id)==256, "built dimension reported")
            river = {"id":terrain_id,"name":"River","nodes":[
                {"id":"base","type":"perlin","parameters":{}},
                {"id":"river","type":"river","parameters":{"width":16}},
                {"id":"bed","type":"output_height","parameters":{}},
                {"id":"bank","type":"output_riverbank","parameters":{}}],
                "connections":[{"fromNode":src,"fromPort":port,"toNode":dst,"toPort":"value"}
                    for src,port,dst in [("river","field20","bank"),("river","value","bed"),("base","value","river")]]}
            mutate("terrain_graph",{**stage,"graph":river},error=True)
            river["connections"][0]["fromPort"]="field2"
            river["nodes"].append(dict(id="water",type="output_water_depth",parameters={}))
            river["connections"].append(dict(fromNode="river",fromPort="field1",toNode="water",toPort="value"))
            mutate("terrain_graph",{**stage,"graph":river},error=True)
            river["connections"][-1]["fromPort"]="field3"
            check(mutate("terrain_graph",{**stage,"graph":river})["pending"],"stage river bank and bed")
            river_job=mutate("terrain_graph",{"action":"build","id":terrain_id,"edge":128})
            check(wait_job(river_job)["state"]=="completed" and
                  inspect_graph()["graph"]["connections"]==river["connections"],"river outlets over stdio")
            mutate("creation",{"action":"place_asset","asset_id":terrain_id,"x":0,"y":0,"z":0})
            brook=ready()["terrain_instances"][-1]["id"]
            mutate("terrain_instance",{"id":brook,"changes":{"x":-32,"z":-32,"y":0,"low":-48,"high":-16,
                   "width":65,"depth":65,"blend":0,"feather":0}})
            def dry_depth():
                state=bridge.call("creation",{"action":"inspect"})["creation"]
                check(not state["waterNodes"] and not state["waterEdges"],"graph depth creates no water objects")
                region=bridge.call("read_region",{"min":[-3,-48,-3],"max":[3,-12,3]})
                check(all(not region["palette"][i].startswith("minecraft:water") for i in region["blocks"]),
                      "legacy RiverDepth never places water blocks")
            dry_depth()
            mutate("undo")
            mutate("redo")
            dry_depth()
            mutate("undo")
            mutate("undo")
            mutate("undo")
            mutate("undo")
            texture = {"id":terrain_id,"name":"Surface","nodes":[
                {"id":"base","type":"perlin","parameters":{"noiseStyle":6,"firstStyle":1,"leadIn":11}},
                {"id":"erosion","type":"erode","parameters":{"featureScale":24}},
                {"id":"weather","type":"weather","parameters":{"iterations":2,"talusScour":.1}},
                {"id":"ink","type":"quick_texture","parameters":{"colorC":0xededed}},
                {"id":"height","type":"output_height","parameters":{}},
                {"id":"color","type":"output_albedo","parameters":{}},
                {"id":"grass","type":"output_grass_weight","parameters":{}}],
                "connections":[{"fromNode":a,"fromPort":port,"toNode":b,"toPort":socket}
                    for a,port,b,socket in [("base","value","erosion","value"),("erosion","value","weather","value"),
                    ("weather","value","height","value"),("weather","value","ink","value"),
                    ("weather","field3","ink","talus"),("erosion","field6","ink","wear"),
                    ("ink","value","color","value"),("ink","value","grass","value")]]}
            mutate("terrain_graph",{**stage,"graph":texture},error=True)
            texture["nodes"][0]["parameters"]["leadIn"]=1
            mutate("terrain_graph",{**stage,"graph":texture},error=True)
            texture["connections"][-1]["fromPort"]="field1"
            texture["nodes"][0]["parameters"]["firstStyleCount"]=1.5
            mutate("terrain_graph",{**stage,"graph":texture},error=True)
            texture["nodes"][0]["parameters"]["firstStyleCount"]=2
            perlin=texture["nodes"][0]["parameters"]
            perlin["octaveBands"]=[[1.5,1]]
            mutate("terrain_graph",{**stage,"graph":texture},error=True)
            perlin["octaveBands"]=[[2,1],[10,.75]]
            perlin["direction"]=37
            erosion=next(n["parameters"] for n in texture["nodes"] if n["id"]=="erosion")
            erosion["alluvial"]=3
            mutate("terrain_graph",{**stage,"graph":texture},error=True)
            erosion["alluvial"]=2
            check(mutate("terrain_graph",{**stage,"graph":texture})["pending"],"stage named material outputs")
            tex_job=mutate("terrain_graph",{"action":"build","id":terrain_id,"edge":128})
            check(wait_job(tex_job)["state"]=="completed" and
                  inspect_graph()["graph"]["connections"]==texture["connections"],"surface graph built via stdio")
            check(next(n for n in inspect_graph()["graph"]["nodes"] if n["id"]=="base")["parameters"]["firstStyleCount"]==2,
                  "leading Perlin octave count retained by the built graph")
            check(next(n for n in inspect_graph()["graph"]["nodes"] if n["id"]=="base")["parameters"]["octaveBands"]==perlin["octaveBands"],
                  "individual styles and amplitudes retained by the built graph")
            mutate("undo")
            mutate("undo")
            snow = {"id":terrain_id,"name":"Snow","nodes":[
                {"id":"base","type":"constant","parameters":{"value":.5}},
                {"id":"snow","type":"snow_world_v1","parameters":{"lineY":0}},
                {"id":"height","type":"output_height","parameters":{}},
                {"id":"depth","type":"output_snow_depth","parameters":{}},
                {"id":"cover","type":"output_snow_cover","parameters":{}}],
                "connections":[{"fromNode":src,"fromPort":port,"toNode":dst,"toPort":"value"}
                    for src,port,dst in [("base","value","snow"),("snow","value","height"),
                                         ("snow","value","depth"),("snow","cover","cover")]]}
            mutate("terrain_graph",{**stage,"graph":snow},error=True)
            snow["connections"][2]["fromPort"]="depth"
            check(mutate("terrain_graph",{**stage,"graph":snow})["pending"],"stage snow ports")
            snow_job=mutate("terrain_graph",{"action":"build","id":terrain_id,"edge":128})
            check(wait_job(snow_job)["state"]=="completed" and
                  inspect_graph()["graph"]["connections"]==snow["connections"],"snow outlets over stdio")
            mutate("undo")
            mutate("undo")
            for _ in range(3): mutate("undo")
            check(bridge.call("terrain_graph", {"action":"inspect"})["assets"]==catalog["assets"],
                  "undo returns to original terrain library")
            mutate("redo")
            check(not inspect_graph()["pending"], "redo creation restores original graph without stale draft")
            mutate("undo")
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
            def water_edit(kind, changes):
                return mutate("creation", {"action":"edit", "operation":"add",
                              "data":{"kind":kind, "changes":changes}})
            water_edit("waterNodes", {"id":"dry","name":"Dry basin","position":[0,20,0],"excludeSea":True})
            marker=bridge.call("creation",{"action":"inspect"})["creation"]["waterNodes"][-1]
            check(marker["excludeSea"] and not marker["basin"],"MCP creates independent sea exclusion")
            mutate("creation", {"action":"edit","operation":"patch",
                                "data":{"kind":"waterNodes","id":"dry","changes":{"excludeSea":False}}}, error=True)
            mutate("undo")
            check(not bridge.call("creation",{"action":"inspect"})["creation"]["waterNodes"],
                  "undo removes sea exclusion over stdio")
            mutate("creation", {"action":"set_sea_level","y":-60})
            column=bridge.call("read_region", {"min":[-5,-63,0],"max":[-5,319,0]})
            top=max(y-63 for y,i in enumerate(column["blocks"]) if column["palette"][i]!="minecraft:air")
            for key, x, level in (("spring", -10, 82), ("pool", 10, 70)):
                water_edit("waterNodes", {"id":key, "name":key, "position":[x,level,0],
                           "width":7, "depth":4, "bank":4, "bed":"minecraft:stone", "followGround":False})
            water_edit("waterEdges", {"id":"falls", "from":"pool", "to":"spring",
                       "mode":"auto", "fallAt":50, "meander":0})
            water = bridge.call("read_region", {"min":[-5,top-4,0], "max":[-5,top+1,0]})
            check([water["palette"][i] for i in water["blocks"]] ==
                  ["minecraft:stone"]+["minecraft:water[level=0]"]*4+["minecraft:air"],
                  "river ignores elevated node Y and cuts four source layers into the terrain")
            mutate("creation", {"action":"edit","operation":"fluid",
                                "data":{"id":"spring","changes":{"kind":"lava","glow":80}}})
            ready()
            lava = bridge.call("read_region", {"min":[-5,top,0], "max":[-5,top,0]})
            check(lava["palette"][lava["blocks"][0]]=="minecraft:lava[level=0]", "lava river writes real blocks")
            mutate("undo")
            mutate("creation", {"action":"edit","operation":"patch",
                                "data":{"kind":"waterEdges","id":"falls","changes":{"mode":"falls"}}})
            mutate("creation", {"action":"edit","operation":"splitWater","data":{"id":"falls"}})
            network=bridge.call("creation",{"action":"inspect"})["creation"]
            check(len(network["waterNodes"])==3 and len(network["waterEdges"])==2 and
                  sum(e["mode"]=="falls" for e in network["waterEdges"])==1,"MCP split keeps one waterfall")
            for _ in range(6): mutate("undo")
            for key in ("roadNodes","roadEdges","roadStyles"):
                check(key not in network, "retired collection omitted from inspection")
                mutate("creation", {"action":"edit","operation":"add","data":{"kind":key,
                    "changes":{"id":"retired"}}},True)
            for node_id, x in (("west",0),("east",12)):
                water_edit("structureRoadNodes", {"id":node_id,"position":[x,64,0],"followTerrain":True})
            def road_edit(operation, data):
                mutate("creation", {"action":"edit","operation":operation,"data":data})
            road_edit("connectRoad", {"from":"west","to":"east"})
            road_edit("roadSettings", {"id":"west","changes":{"density":.25,"seed":73}})
            road_edit("roadSettings", {"id":"east","changes":{"individual":True}})
            road_edit("roadSettings", {"id":"east","changes":{"blend":"difference"}})
            ready()
            roads=bridge.call("creation",{"action":"inspect"})["creation"]
            nodes={n["id"]:n for n in roads["structureRoadNodes"]}
            check(len(roads["structureRoadEdges"])==1 and nodes["west"]["network"] and
                  nodes["west"]["network"]==nodes["east"]["network"] and
                  nodes["east"]["common"]["seed"]==73 and nodes["east"]["settings"]["blend"]=="difference"
                  and nodes["west"]["common"]["blend"]=="intersect" and nodes["west"]["common"]["widthOverflow"]==4, "MCP road network and individual override")
            for _ in range(6): mutate("undo")
            ready()
            check(not bridge.call("creation",{"action":"inspect"})["creation"]["structureRoadNodes"], "road edits undo")
            budget_info = initial_info["preview"]
            check(budget_info["physical_memory_bytes"] > 0 and budget_info["terrain_memory_percent"] == 50 and
                  abs(budget_info["terrain_memory_budget_bytes"] * 2 - budget_info["physical_memory_bytes"]) <= 1,
                  "installed executable detects physical RAM and applies fifty-percent work budget")
            check(bridge.call("catalog", {"query": "stone", "limit": 10})["matches"] > 0, "block catalog query")
            snow = "minecraft:snow"
            layer = snow+"[layers=1]"
            for query, expected in (("雪块",snow+"_block"),("snow_block",snow+"_block"),
                                    ("积雪",layer),("落雪",layer),("雪层",layer),("snow layer",layer),
                                    (snow,layer),(snow+"[layers=3]",snow+"[layers=3]")):
                match = bridge.call("catalog", {"query":query,"limit":1})["blocks"][0]
                check(match["block"]==expected, "snow lookup "+query)
                if expected==layer:
                    check(match["properties"]["layers"]==list("12345678"), "snow layers available")
            for state in (snow+"_block",snow+"[layers=3]",snow+"[layers=8]",snow):
                pos = [2,110,1]
                mutate("set_blocks", {"blocks":[{"position":pos,"block":state}]})
                sample = bridge.call("read_region", {"min":pos,"max":pos})
                check(sample["palette"][sample["blocks"][0]]==(layer if state==snow else state),
                      "snow round trip "+state)
            for bad in ("[layers=0]","[layers=9]","[layers=01]","[layers=1,x=0]","_block[layers=2]"):
                bridge.call("set_blocks", {"expected_revision":ready()["revision"],
                            "blocks":[{"position":pos,"block":snow+bad}]}, error=True)
            for _ in range(4): mutate("undo")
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
            mutate("environment", {"changes": {"night": True}})
            check(ready()["environment"]["night"], "night mode available over stdio")
            mutate("undo")
            check(not ready()["environment"]["night"], "undo restores daylight")
            mutate("terrain_instance", {"id": "missing-instance", "changes": {"x": 1}}, error=True)
            created = mutate("creation", {"action": "new_graph", "name": "MCP release test", "surface_material": True})
            graph_id = created["creation"]["graphs"][-1]["id"]
            mutate("creation", {"action": "new_volume", "graph_id": graph_id})
            def surface_edit(operation, data, fail=False):
                return mutate("creation", {"action":"edit","operation":operation,"data":data},error=fail)
            before_layers = ready()["creation"]["volumes"]
            original_layer = before_layers[-1]
            vid = original_layer["id"]
            for mode in ["brick","gravel","pine","mixed"]:
                surface_edit("surfacePreset",{"id":vid,"preset":mode})
                after = ready()["creation"]["volumes"][-1]
                check(after["id"] == vid and after["min"] == original_layer["min"] and
                      after["max"] == original_layer["max"],"retain volume when swapping preset "+mode)
            surface_edit("patch",{"kind":"volumes","id":vid,"changes":{"strength":.45,"priority":12,"scope":"scene"}})
            original_mapping=ready()["creation"]["volumes"][-1]["graphId"]
            palette_graph=next(g for g in ready()["creation"]["graphs"] if g["id"]==original_mapping)
            mapper=next(n for n in palette_graph["nodes"] if n["type"]=="color_blocks")
            target=dict(graphId=original_mapping,nodeId=mapper["id"])
            initial_rev=ready()["revision"]
            surface_edit("importWpPalette",dict(target,script="missing.js",world="missing.world"),True)
            check(ready()["revision"]==initial_rev,"invalid table leaves the graph intact")
            surface_edit("applyPalette",dict(target,sourceGraphId="missing",sourceNodeId="match"),True)
            check(ready()["revision"]==initial_rev,"unavailable palette is atomic")
            mapper["parameters"].update(paletteGroup=6,habitatRule=4,metric=1,smoothRadius=1,preserveSlope=26,
                candidates=[dict(block="minecraft:stone",color=0x907655),dict(block="minecraft:grass_block")])
            surface_edit("graph",palette_graph)
            palette_rev=ready()["revision"]
            for invalid_rule in [-2,1,3,6,4.2,"4",True,None]:
                mapper["parameters"]["habitatRule"]=invalid_rule
                surface_edit("graph",palette_graph,True)
                check(ready()["revision"]==palette_rev,"invalid terrain rule is atomic")
            mapper["parameters"]["habitatRule"]=4
            for key,value in [("inheritedRule",0),("legacyNatural","yes"),("legacyNatural",None)]:
                mapper["parameters"][key]=value
                surface_edit("graph",palette_graph,True)
                check(ready()["revision"]==palette_rev,"invalid palette filter rejected atomically")
                del mapper["parameters"][key]
            mapper["parameters"]["candidates"][0]["weight"]=-1
            surface_edit("graph",palette_graph,True)
            check(ready()["revision"]==palette_rev,"negative candidate weight rejected atomically")
            del mapper["parameters"]["candidates"][0]["weight"]
            mapper["parameters"]["candidates"][0]["color"]=0x1000000
            surface_edit("graph",palette_graph,True)
            check(ready()["revision"]==palette_rev,"invalid palette rejected atomically")
            mutate("undo")
            surface_edit("saveMapping",{"id":vid,"name":"   "},True)
            surface_edit("saveMapping",{"id":vid,"name":"MCP cliff"})
            saved_map=ready()["creation"]["graphs"][-1]
            check(saved_map["id"]!=original_mapping,"saved mapping is independent")
            saved_mapper=next(n for n in saved_map["nodes"] if n["type"]=="color_blocks")
            mapper["parameters"]["candidates"][0]["color"]=0x907655
            surface_edit("graph",palette_graph)
            surface_edit("applyPalette",dict(target,sourceGraphId=saved_map["id"],sourceNodeId=saved_mapper["id"]))
            restored=next(g for g in ready()["creation"]["graphs"] if g["id"]==original_mapping)
            restored_map=next(n for n in restored["nodes"] if n["id"]==target["nodeId"])
            check(ready()["creation"]["volumes"][-1]["graphId"]==original_mapping and
                  restored.get("connections")==palette_graph.get("connections") and
                  restored_map["parameters"].get("paletteGroup")==saved_mapper["parameters"].get("paletteGroup"),
                  "palette copy keeps graph and connections and restores the saved palette")
            mutate("undo")
            undone=next(g for g in ready()["creation"]["graphs"] if g["id"]==original_mapping)
            check(next(n for n in undone["nodes"] if n["id"]==target["nodeId"])["parameters"]["paletteGroup"]==6,
                  "undo restores the custom palette")
            mutate("redo")
            surface_edit("applyMapping",{"id":vid,"graphId":"missing"},True)
            surface_edit("applyMapping",{"id":vid,"graphId":saved_map["id"]})
            new_id=ready()["creation"]["volumes"][-1]["graphId"]
            check(new_id not in (original_mapping,saved_map["id"]),"mapping copied on apply")
            for view in [1,2,0]:
                check(bridge.call("camera",{"surface_view":view})["surface_view"]==view,"switch viewport mode")
                ready()
            mutate("undo")
            check(ready()["creation"]["volumes"][-1]["graphId"]==original_mapping,"mapping undo")
            mutate("undo")  # Apply palette
            mutate("undo")  # Edit target
            check(any(g["id"]==saved_map["id"] for g in ready()["creation"]["graphs"]),"undo palette edits retains the source")
            mutate("undo")  # Save mapping
            snapshot=ready()
            check(all(g["id"]!=saved_map["id"] for g in snapshot["creation"]["graphs"]),"undo preset creation removes only the copy")
            check(snapshot["creation"]["volumes"][-1]["scope"]=="scene","saved scene scope")
            for invalid in [{"strength":2},{"priority":.5},{"scope":"terrain"},{"falloff":0}]:
                surface_edit("patch",{"kind":"volumes","id":vid,"changes":invalid},True)
                check(ready()["revision"]==snapshot["revision"],"failed surface patch is atomic")
            for _ in range(5):
                mutate("undo")
            check(ready()["creation"]["volumes"]==before_layers,"layer edits undo together with generated graphs")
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
            model("sculpt", {"points":[[0,0,0]],"radius":1,"strength":100,"mode":"carve","brush":"round"})
            check(bridge.call("creation", {"action":"model_inspect"})["blocks"] == 97, "one cell carve")
            model("undo")
            check(bridge.call("creation", {"action":"model_inspect"})["blocks"] == 98, "undo sculpt stroke")
            def stroke(mode, point, radius=1, **options):
                model("sculpt", {"points":[point], "radius":radius, "strength":100,
                                 "mode":mode, "brush":"box", **options})
                return bridge.call("creation", {"action":"model_inspect"})["blocks"]
            check(stroke("add", [2,7,2]) == 99, "suspended debris above roof")
            check(stroke("erode", [2,7,2]) == 99, "erosion deposits debris on support")
            check(stroke("carve", [2,5,2]) == 98, "debris landed directly on roof")
            for _ in range(3): model("undo")
            model("shape", {"shape":"cuboid", "size":[5,2,5], "position":[0,8,0]})
            check(stroke("erode", [2,8,2], 3) == 148, "two floating layers keep their mass on the roof")
            check(stroke("carve", [2,5,2]) == 147, "interior falls despite four side neighbours")
            check(stroke("carve", [2,6,2]) == 146, "second layer stacks on first deposit")
            for _ in range(4): model("undo")
            model("shape", {"shape":"cuboid", "size":[5,2,5], "position":[8,8,0]})
            check(stroke("erode", [10,8,2], 3) == 98, "detached slab dissolves over empty space")
            model("undo")
            check(bridge.call("creation", {"action":"model_inspect"})["blocks"] == 148, "undo whole erosion")
            model("undo")
            model("shape", {"shape":"cuboid", "size":[4,1,1], "position":[5,4,2]})
            check(stroke("erode", [7,4,2], 3) == 99, "anchored lip remains while long unsupported end falls")
            check(stroke("carve", [5,4,2]) == 98, "first cell stays anchored to the wall")
            for _ in range(3): model("undo")
            check(stroke("flatten", [2,4,2], 2, plane=3) == 89, "flatten clips roof to plane")
            model("undo")
            check(stroke("fill", [2,4,2], 2, plane=5) == 107, "raise supported columns")
            model("undo")
            check(stroke("trim", [2,4,2], 2, plane=3) == 89, "trim roof")
            model("undo")
            for axis in range(3):
                for sign in [-1, 1]:
                    p, normal = [2,2,2], [0,0,0]
                    p[axis], normal[axis] = 2 + 2*sign, sign
                    for op in ("trim", "flatten"):
                        check(stroke(op, p, 2, plane=2+sign, normal=normal)==89, f"{op} facing {normal}")
                        model("undo")
                    check(stroke("fill", p, 2, plane=2+3*sign, normal=normal)==107, f"fill facing {normal}")
                    model("undo")
            check(stroke("standard", [0,2,2], normal=[-1,0,0])==99, "standard extrudes left wall")
            check(stroke("carve", [-1,2,2])==98, "wall displacement lands outside")
            model("undo")
            model("undo")
            check(stroke("clay", [2,0,2], normal=[0,-1,0])==99, "clay builds under ceiling")
            model("undo")
            check(stroke("inflate", [0,0,0])==101, "inflate extends three exposed faces")
            model("undo")
            check(stroke("crease", [2,4,2])==97, "crease cuts along normal")
            model("undo")
            check(stroke("move", [2,4,2], delta=[0,1,0])==98, "move resamples original wall")
            check(stroke("carve", [2,5,2])==97, "moved cell reaches intended target")
            model("undo")
            model("undo")
            check(stroke("trim", [2,4,2], 2, normal=[1,1,0])<98, "oblique trim cuts one side")
            model("undo")
            model("sculpt", {"points":[[0,0,0]], "mode":"trim", "normal":[0,0,0]}, error=True)
            model("sculpt", {"points":[[2,4,2]],"mode":"carve","radius":2,"decay":101},error=True)
            check(stroke("carve",[2,4,2],2,decay=100,falloff=2)==97, "smooth edge preserves outer cells")
            model("undo")
            check(bridge.call("creation", {"action":"model_inspect"})["blocks"]==98, "invalid normal atomic")
            model("pivot", {"target":"asset","position":[2,2,2]})
            check(stroke("carve", [0,0,0], symmetry="xyz")==90, "eight symmetric corners")
            model("undo")
            model("undo")
            check(stroke("add", [2,5,2])==99, "single raised detail")
            check(stroke("polish", [2,5,2])==98, "polish isolated bump")
            model("undo")
            check(stroke("smooth", [2,5,2])==98, "smooth isolated bump")
            model("undo")
            model("undo")
            check(stroke("add", [4,5,2])==99, "off-axis detail")
            stroke("pinch", [2,5,2], 4)
            model("undo")
            check(bridge.call("creation", {"action":"model_inspect"})["blocks"]==99, "undo local pinch")
            stroke("twist", [2,5,2], 5)
            check(bridge.call("creation", {"action":"model_inspect"})["modified"], "rotate local volume")
            model("undo")
            model("undo")
            check(bridge.call("creation", {"action":"model_inspect"})["blocks"]==98, "twist undo")

            model("modifier", {"operation":"add", "id":part_id, "type":"frame"})
            framed = bridge.call("creation", {"action":"model_inspect"})
            check(framed["blocks"] == 44, "frame edges on hollow source")
            model("modifier", {"operation":"update", "id":part_id,
                               "modifierId":framed["parts"][-1]["modifiers"][0]["id"], "enabled":False})
            check(bridge.call("creation", {"action":"model_inspect"})["blocks"] == 98, "disable frame")
            model("undo")
            model("undo")
            model("material", {"id":part_id, "state":"minecraft:gold_block"})
            check(bridge.call("creation", {"action":"model_inspect"})["parts"][-1]["material"] == "minecraft:gold_block",
                  "change selected material")
            model("undo")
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
            model("modifier", {"operation":"add","id":part_id,"type":"mirror","axis":"z"})
            mirrored = bridge.call("creation", {"action":"model_inspect"})
            mirror_id = mirrored["parts"][-1]["modifiers"][0]["id"]
            check(mirrored["blocks"] == 196, "real bridge mirror")
            model("modifier", {"operation":"duplicate","id":part_id,"modifierId":mirror_id})
            second = bridge.call("creation", {"action":"model_inspect"})["parts"][-1]["modifiers"][1]["id"]
            model("modifier", {"operation":"update","id":part_id,"modifierId":second,"axis":"x"})
            model("modifier", {"operation":"move","id":part_id,"modifierId":second,"direction":-1})
            reordered = bridge.call("creation", {"action":"model_inspect"})
            check(reordered["blocks"] == 392 and reordered["parts"][-1]["modifiers"][0]["id"] == second,
                  "duplicate and reorder mirror")
            for key in [second, mirror_id]:
                model("modifier", {"operation":"remove","id":part_id,"modifierId":key})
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
            def command(action, failure=False, **args):
                return mutate("creation", {"action":action,**args},error=failure)
            def place(asset_id, x=0):
                command("place_asset",asset_id=asset_id,x=x,y=0,z=0)
                return ready()["terrain_instances"][-1]
            def revise(terrain_id,**changes):
                mutate("terrain_instance", {"id":terrain_id,"changes":changes})
            command("project_save")
            original_scene=ready()["scene_id"]
            def mapping_info(key):
                return next(m for m in ready()["creation"]["mappings"] if m["id"]==key)
            def linked(key):
                return [n["parameters"] for g in ready()["creation"]["graphs"] for n in g["nodes"]
                        if n["parameters"].get("mappingId")==key]
            def new_target(label):
                command("new_graph",name=label,surface_material=True)
                g=ready()["creation"]["graphs"][-1]
                g.update(nodes=[dict(id="shade",type="scene_color",parameters={}),
                                dict(id="match",type="color_blocks",parameters=dict(paletteGroup=5,uiX=214)),
                                dict(id="top",type="output_surface",parameters=dict(block="minecraft:stone"))],
                         connections=[dict(fromNode="shade",fromPort="value",toNode="match",toPort="value"),
                                      dict(fromNode="match",fromPort="value",toNode="top",toPort="t")])
                surface_edit("graph",g)
                return dict(graphId=g["id"],nodeId="match")
            first_target=new_target("映射甲")
            second_target=new_target("映射乙")
            surface_edit("createMapping",dict(name="测试色样",folder="建筑"))
            key=ready()["creation"]["mappings"][-1]["id"]
            check((content/"建筑"/"测试色样.wbasset").is_file(),"native palette in the selected folder")
            for target in [first_target,second_target]:surface_edit("bindMapping",dict(target,id=key))
            check(len(linked(key))==2 and all(p["uiX"]==214 for p in linked(key)),"two shared colour nodes keep layout")
            original_rules=mapping_info(key)["parameters"]
            edit=dict(original_rules,metric=2,blend=.375,patchSize=32,candidates=[dict(block="minecraft:oak_log[axis=x]",color=0x9c602e),
                dict(block="minecraft:stone",color=0x91a2ab,mixtureSize=14,mixture=[dict(block="minecraft:tuff",weight=2),
                     dict(block="minecraft:stone",weight=3)])])
            surface_edit("editMapping",dict(id=key,parameters=edit))
            check(all(p["metric"]==2 and p["candidates"]==edit["candidates"] and p["blend"]==.375 and p["patchSize"]==32
                      for p in linked(key)),"shared candidates, mixture size, independent transitions and axis")
            surface_edit("editMapping",dict(id=key,parameters=dict(edit,blend=0)))
            check(all(p["blend"]==0 and p["patchSize"]==32 and p["candidates"][1]["mixtureSize"]==14
                      for p in linked(key)),"zero blend preserves both independent patch sizes")
            mutate("undo")
            check(mapping_info(key)["parameters"]==edit,"undo only the change to swatch blending")
            mutate("undo")
            check(mapping_info(key)["parameters"]==original_rules,"undo entire asset transaction")
            mutate("redo")
            # An empty or unfinished palette must round-trip through both linked nodes.
            for candidates in ([], [{"block":"","color":0x927354}],
                               [{"block":"minecraft:stone","color":0x303030,"autoMapped":True},
                                {"block":"minecraft:stone","color":0x707070},{"block":"","color":0x102030}]):
                draft=dict(edit,candidates=candidates,preserveManual=True)
                surface_edit("editMapping",dict(id=key,parameters=draft))
                check(mapping_info(key)["parameters"]==draft and
                      all(p["candidates"]==candidates for p in linked(key)), "shared pending swatches")
                mutate("undo")
                check(mapping_info(key)["parameters"]==edit,"one undo restores every linked row")
                mutate("redo")
                check(mapping_info(key)["parameters"]==draft,"redo pending swatches")
                mutate("undo")
            revision=ready()["revision"]
            for invalid_rows in ([{"block":""}], [{"block":"","color":0xff0100,"mixture":[{"block":"minecraft:stone","weight":1}]}],
                                 [{"block":"","color":i} for i in range(257)]):
                surface_edit("editMapping",dict(id=key,parameters=dict(edit,candidates=invalid_rows)),True)
            surface_edit("editMapping",dict(id=key,parameters=dict(edit,metric=3)),True)
            invalid=dict(edit["candidates"][1],mixtureSize=-7)
            surface_edit("editMapping",dict(id=key,parameters=dict(edit,candidates=[invalid])),True)
            surface_edit("bindMapping",dict(first_target,id="missing-palette"),True)
            command("library_delete",True,id=key)
            check(ready()["revision"]==revision and len(linked(key))==2,"invalid edits and referenced deletion are atomic")
            surface_edit("createMapping",dict(second_target,name="独立色样"))
            other=ready()["creation"]["mappings"][-1]["id"]
            check(other!=key and len(linked(key))==len(linked(other))==1,"extract and rebind independent copy")
            surface_edit("bindMapping",dict(second_target,id=""))
            check(not linked(other),"detach keeps independent candidate table")
            command("library_delete",id=other)
            def has_copy():
                i=ready()["creation"]
                return (any(m["id"]==other for m in i["mappings"]),any(m["id"]==other for m in i["library"]))
            check(has_copy()==(False,False),"deleting an unused copy removes both cache and library card")
            mutate("undo")
            check(has_copy()==(True,True) and mapping_info(other)["parameters"]==edit,"undo restores the exact table")
            mutate("redo")
            check(has_copy()==(False,False),"redo removes the detached asset")
            command("library_rename",id=key,name="共用映射")
            command("project_save")
            source_scene=command("scene_new", name="地形复用")["scene_id"]
            third_target=new_target("异场景映射")
            surface_edit("bindMapping",dict(third_target,id=key))
            check(mapping_info(key)["name"]=="共用映射" and linked(key)[0]["candidates"]==edit["candidates"],
                  "fresh scene reuses the renamed native asset")
            surface_edit("editMapping",dict(id=key,parameters=original_rules))
            command("project_save")
            command("scene_switch",id=original_scene)
            check(linked(key)[0]["candidates"]==original_rules["candidates"],"reopening resolves the latest project mapping")
            check(has_copy()==(False,False),"scene reopen does not resurrect a deleted palette")
            command("scene_switch",id=source_scene)
            check(ready()["scene_id"]==source_scene and not ready()["terrain_instances"],"blank scene through stdio")
            card=mutate("terrain_graph",{"action":"create","preset":5,"edge":128})
            check(wait_job(card)["state"]=="completed","create isolated terrain library source")
            terrain=place(card["id"])
            tid=terrain["id"]
            check(terrain["asset"]["status"]=="synced","placed terrain inherits source base")
            texture["id"]=tid
            texture["nodes"].append({"id":"slope","type":"output_named_mask","parameters":{"maskName":"草坡"}})
            texture["connections"].append({"fromNode":"ink","fromPort":"field1","toNode":"slope","toPort":"value"})
            mutate("terrain_graph",{"action":"stage","id":tid,"graph":texture})
            command("terrain_asset",True,id=tid,operation="save_as",name="应拒绝草稿")
            check(wait_job(mutate("terrain_graph",{"action":"build","id":tid,"edge":128}))["state"]=="completed",
                  "build independent instance with named mask")
            command("new_graph",name="草坡着色",surface_material=True)
            graph_state=ready()["creation"]["graphs"][-1]
            graph_state.update(nodes=[{"id":"in","type":"named_mask","parameters":{"maskName":"草坡"}},
                {"id":"surface","type":"output_surface","parameters":{"block":"minecraft:grass_block"}}],
                connections=[{"fromNode":"in","fromPort":"value","toNode":"surface","toPort":"value"}])
            command("edit", operation="graph",data=graph_state)
            command("new_volume",graph_id=graph_state["id"])
            mutate("sculpt",{"target_id":tid,"position":[0,77,0],"tool":0,"radius":3,"strength":2})
            sculpted=ready()["terrain_instances"][0]["edited_columns"]
            check(sculpted>0,"local sculpt before making terrain card")
            clean=command("terrain_asset",id=tid,operation="save_as",name="不含雕刻",include_edits=False,bundle=False)["asset_id"]
            check(ready()["terrain_instances"][0]["edited_columns"]==sculpted and
                  ready()["terrain_instances"][0]["asset"]["status"]=="local","omitting sculpt keeps the original edits")
            check(place(clean)["edited_columns"]==0,"clean copy omits sculpt")
            mutate("undo")
            saved=command("terrain_asset",id=tid,operation="save_as",name="带蒙版山体",include_edits=True,bundle=True)["asset_id"]
            saved_info=ready()["terrain_instances"][0]
            check(saved_info["asset"]["status"]=="synced" and saved_info["asset"]["bundled"] and saved_info["asset"]["bound"] and
                  saved_info["named_masks"]==["草坡"],"asset records named mask and range")
            nearby=place(clean)
            check(not nearby["asset"]["ranges"] and not nearby["asset"]["bundled"],"an overlapping terrain cannot claim another instance's group")
            mutate("undo")
            command("scene_new",True,name="不能丢失修改")
            command("project_save")
            receive=command("scene_new", name="跨场景接收")["scene_id"]
            check(ready()["scene_id"]==receive,"switch to second scene")
            first=place(saved)
            second=place(saved,6)
            check(first["asset"]["bundled"] and second["asset"]["bundled"] and
                  first["named_masks"]==["草坡"] and first["asset"]["bound"] and
                  first["asset"]["bound"]!=second["asset"]["bound"] and first["width"]==saved_info["width"],
                  "two independent material ranges and named mask in destination")
            check(first["edited_columns"]==sculpted and second["edited_columns"]==sculpted,
                  "both fresh placements include the portable brush layer")
            def range_at(t):
                return next(v for v in ready()["creation"]["volumes"] if v["id"]==t["asset"]["bound"][0])["min"]
            before=range_at(first)
            revise(first["id"],x=first["x"]+3,z=first["z"]-2)
            check(range_at(first)==[before[0]+3,before[1],before[2]-2] and
                  ready()["terrain_instances"][0]["asset"]["status"]=="synced","move terrain with relative material bounds")
            mutate("undo")
            check(range_at(first)==before,"undo moves the ranges back in the same transaction")
            revise(second["id"],opacity=54)
            revise(first["id"],opacity=72)
            command("terrain_asset",id=first["id"],operation="apply")
            one,two=ready()["terrain_instances"]
            check(one["asset"]["status"]=="synced" and two["asset"]["status"]=="conflict" and two["opacity"]==54,
                  "source publication keeps other local override")
            mutate("undo")
            check(ready()["terrain_instances"][1]["asset"]["status"]=="local","undo publish restores the card and baseline")
            mutate("redo")
            check(ready()["terrain_instances"][1]["asset"]["status"]=="conflict","redo publish detects conflict")
            command("terrain_asset",True,id=second["id"],operation="apply")
            command("terrain_asset",True,id=second["id"],operation="restore")
            command("terrain_asset",id=second["id"],operation="restore",confirm=True)
            restored=ready()["terrain_instances"][1]
            check(restored["opacity"]==72 and restored["x"]==second["x"],"explicit restore keeps pose")
            registered=len(ready()["creation"]["library"])
            command("terrain_asset",id=second["id"],operation="restore",confirm=True)
            check(len(ready()["creation"]["library"])==registered,"restoring the same graph reuses its existing dependencies")
            mutate("undo")
            mutate("undo")
            check(ready()["terrain_instances"][1]["opacity"]==54,"undo restore recovers local override")
            command("project_save")
            command("scene_switch",id=source_scene)
            current=ready()["terrain_instances"][0]
            check(current["asset"]["status"]=="source_changed" and current["opacity"]==saved_info["opacity"],
                  "source changes never replace another scene implicitly")
            command("scene_switch",id=receive)
            check(ready()["terrain_instances"][1]["asset"]["status"]=="conflict",
                  "reopening retains conflicting local version")
            command("scene_switch",id=original_scene)
            check(ready()["scene_id"]==original_scene,"return to original scene")
            sys.dont_write_bytecode = True
            from minecraft_fixture import write_map
            for kind in ("legacy", "packed", "padded", "modern"):
                folder = base / ("java-" + kind)
                write_map(folder, kind)
                mutate("creation", {"action": "import_minecraft", "path": str(folder),
                                    "name": "Converted-" + kind, "data": {"parent": str(base)}})
                imported = ready(mesh=True)
                summary = imported["minecraft_import"]
                key = "flattened" if kind in ("packed", "padded") else kind
                check(summary[key] == 1 and summary["chunks"] == 1 and summary["sourceX"] == -16 and
                      Path(imported["project_path"]).is_file(), "isolated Java world import " + kind)
                check((folder / "level.dat").exists() and not list(folder.glob("*.wbench")), "source preserved")
                y = -16 if kind == "modern" else 0
                at = lambda i: [-16 + i % 16, y, i // 16]
                for i in (1, 12, 16):
                    cell = bridge.call("read_region", {"min": at(i), "max": at(i)})
                    name = cell["palette"][cell["blocks"][0]].split("[")[0]
                    expected = ("granite" if i % 2 else "stone") if kind == "legacy" else {
                        1: "granite", 12: "glass", 16: "grass" if kind == "modern" else "snow_block"}[i]
                    check(name == "minecraft:" + expected, "decoded block at packing boundary " + kind)
                mutate("creation", {"action":"project_open", "path":imported["project_path"]})
                check(ready(mesh=True)["minecraft_import"]==summary, "import survives reopen " + kind)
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
                application.wait(timeout=45)
