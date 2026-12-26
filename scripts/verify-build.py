"""Reject stale, untested or mismatched distributable builds before packaging."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET

REQUIRED_TESTS = {
    "worldbench_map_workflow", "worldbench_ui_kit", "worldbench_polygons",
    "worldbench_builder_ui", "worldbench_structure_model", "worldbench_window_frame",
    "worldbench_sea_level", "worldbench_library_filesystem", "worldbench_project_library",
    "worldbench_core", "worldbench_storage", "worldbench_creation", "worldbench_ui",
    "worldbench_creation_ui", "worldbench_render", "worldbench_pool_optics", "worldbench_updates", "worldbench_update_ui",
    "worldbench_startup", "worldbench_zip_install", "worldbench_silent_install",
    "worldbench_export_decoder", "worldbench_project_session", "worldbench_stability_core",
    "worldbench_stability_ui", "worldbench_release_gate", "worldbench_executable_mcp",
    "worldbench_surface", "worldbench_region", "worldbench_preferences", "worldbench_assets",
    "worldbench_terrain_design_ui", "worldbench_terrain_stress", "worldbench_continents",
    "worldbench_terrain", "worldbench_theme", "worldbench_smart_blend", "worldbench_far_scene",
    "worldbench_display_options", "worldbench_water", "worldbench_surface_preview",
    "worldbench_instance_gestures", "worldbench_pcg_preview", "worldbench_placement_feedback", "worldbench_terrain_library",
    "worldbench_terrain_editing", "worldbench_terrain_editing_ui", "worldbench_structure_road_ui", "worldbench_structure_roads", "worldbench_marker_ui", "worldbench_water_macros",
}

def digest(path):
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def executable_version(executable):
    # The startup probe exits before loading user settings or opening the editor.
    with tempfile.TemporaryDirectory(prefix="Worldbench-version-") as directory:
        report = Path(directory) / "startup.json"
        try:
            subprocess.run([str(executable.resolve()), "--startup-check", str(report)],
                           timeout=15, check=True)
        except subprocess.SubprocessError as error:
            raise ValueError(f"Worldbench startup check failed: {error}") from error
        result = json.loads(report.read_text(encoding="utf-8"))
        return result.get("version") if isinstance(result, dict) else None

def validate(dist, version, source_commit, source_clean):
    dist = Path(dist)
    if (dist / "WorldbenchLibrary").exists() or any(dist.rglob("*.wblib")) or any(
        p.relative_to(dist).parts[:2] != ("examples", "creation") for p in dist.rglob("*.wbasset")
    ):
        raise ValueError("Release payload contains user asset library data")
    keymaps = Path(__file__).resolve().parents[1] / "keymaps"
    for preset in keymaps.glob("*.json"):
        installed = dist / "keymaps" / preset.name
        if not installed.is_file() or installed.read_bytes() != preset.read_bytes():
            raise ValueError("Missing or modified keymap preset")
    source = Path(__file__).resolve().parents[1] / "languages"
    bundled = dist / "languages"
    packs = {p.name: digest(p) for p in source.glob("*.json")}
    if "en.json" not in packs or packs != {p.name: digest(p) for p in bundled.glob("*.json")}:
        raise ValueError("Language packs missing, stale or unexpected")
    info = json.loads((dist / "build-info.json").read_text(encoding="utf-8-sig"))
    if not source_clean or info.get("source_clean") is not True:
        raise ValueError("Release requires a clean committed source tree")
    if info.get("version") != version or info.get("source_commit") != source_commit:
        raise ValueError("Build version/source commit differs from release source")
    for name, key in (("Worldbench.exe", "executable_sha256"), ("WorldbenchMcp.exe", "mcp_sha256")):
        if digest(dist / name) != info.get(key):
            raise ValueError(f"Binary digest mismatch: {name}")
    module = dist / "WorldbenchWicked.dll"
    if module.exists() or info.get("wicked_sha256") is not None:
        if not module.is_file() or digest(module) != info.get("wicked_sha256"):
            raise ValueError("Wicked module missing or changed")
        notice = Path(__file__).resolve().parents[1] / "licenses" / "WickedEngine-MIT.txt"
        installed = dist / "licenses" / notice.name
        if not installed.is_file() or digest(installed) != digest(notice):
            raise ValueError("Wicked Engine license missing or changed")
    report = dist / "release-tests.xml"
    if digest(report) != info.get("test_report_sha256") or info.get("tests_passed") is not True:
        raise ValueError("Missing or changed successful test report")
    root = ET.parse(report).getroot()
    cases = list(root.iter("testcase"))
    names = [case.get("name") for case in cases]
    if not REQUIRED_TESTS.issubset(names) or len(set(names)) != len(names):
        raise ValueError("Release test coverage is incomplete or duplicated")
    if len(cases) != info.get("test_count") or any(
        case.get("status") in ("notrun", "fail", "disabled") or
        any(case.find(tag) is not None for tag in ("failure", "error", "skipped")) for case in cases
    ):
        raise ValueError("A release test failed, was skipped or was not run")
    actual = executable_version(dist / "Worldbench.exe")
    if actual != version:
        raise ValueError(f"Worldbench.exe reports {actual!r}, expected {version!r}. Reconfigure with scripts/build.ps1.")
    return info

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("version")
    args = parser.parse_args()
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=args.root, text=True).strip()
    clean = not subprocess.check_output(["git", "status", "--porcelain", "--untracked-files=all"], cwd=args.root, text=True).strip()
    try:
        info = validate(args.root / "dist" / f"Worldbench-{args.version}", args.version, commit, clean)
    except (OSError, ValueError, ET.ParseError) as error:
        raise SystemExit(f"Release validation failed: {error}")
    print(f"Release build verified: {args.version}, {commit}, {info['test_count']} tests")
