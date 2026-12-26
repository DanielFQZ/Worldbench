"""Bake inline ray queries against exactly the same material ABI as the Qt renderer."""
from pathlib import Path
import re
import subprocess
import sys


def bake(qsb: str, dxc: str, output: Path) -> None:
    shaders = Path(__file__).resolve().parents[1] / "shaders"
    directory = output.parent
    directory.mkdir(parents=True, exist_ok=True)
    header = ["#pragma once", "namespace wb::dxil {"]
    for name in ("vertex", "voxel", "transparent", "water", "irradiance"):
        vertex = name == "vertex"
        material = "voxel" if name == "irradiance" else name
        intermediate = directory / (name + ".qsb")
        source = directory / (name + ".generated.hlsl")
        binary = directory / (name + ".dxil")
        subprocess.run([qsb, "--hlsl", "50", "-D", "WB_DXR=1", "-o", intermediate,
                        shaders / ("voxel.vert" if vertex else material + ".frag")], check=True)
        subprocess.run([qsb, "-x", "hlsl,50", "-o", source, intermediate], check=True)
        if not vertex:
            # QSB cannot express RayQuery in portable GLSL. Only replace the explicit
            # stubs. Pin the ABI, and fail the build if the translator changes it.
            hlsl = source.read_text(encoding="utf-8")
            for index, texture in enumerate(("drySea", "shadowFar", "shadowNear",
                                             "reflectionColor" if name == "water" else "atlas", "mapTint")):
                if f"{texture} : register(t{index})" not in hlsl:
                    raise ValueError(f"{name} texture ABI changed: {texture}")
            # Ray queries own t4..t9 and s4. Marker tables use Load, with no sampler.
            hlsl = hlsl.replace("mapTint : register(t4)", "mapTint : register(t10)")
            hlsl = re.sub(r"^SamplerState _mapTint_sampler : register\(s4\);", "", hlsl, flags=re.MULTILINE)
            hooks = ["wbSun"]
            if material == "voxel":
                hooks.append("wbBounce")
            else:
                hooks.append("wbReflect")
            for hook in hooks:
                pattern = rf"^float[34]? {hook}\([^)]*\)\s*\{{[^{{}}]*\}}"
                hlsl, count = re.subn(pattern, "", hlsl, flags=re.MULTILINE)
                if count != 1 or not re.search(rf"\b{hook}\(", hlsl):
                    raise ValueError(f"{name} missing shader hook {hook}")
            # All resources and interpolants precede the first SPIRV-Cross function.
            at = hlsl.index("struct SPIRV_Cross_Input")
            if name == "irradiance":
                # Consume the same scene block, texture bindings and vertex ABI.
                hlsl = hlsl[:hlsl.index("struct SPIRV_Cross_Output")] + (shaders / "irradiance.hlsl").read_text(encoding="utf-8")
            hlsl = hlsl.replace("(1 << (column.x & 7))", "(1u << (column.x & 7))")
            define = "#define WB_WATER_PASS 1\n" if name == "water" else ""
            source.write_text(hlsl[:at] + define + '#include "rayquery.hlsl"\n' + hlsl[at:], encoding="utf-8")
        subprocess.run([dxc, "-T", "vs_6_5" if vertex else "ps_6_5", "-E", "main", "-I", shaders, "-HV", "2021",
                        "-O3", "-Qstrip_debug", "-Qstrip_reflect", "-Fo", binary, source], check=True)
        data = binary.read_bytes()
        if data[:4] != b"DXBC":
            raise ValueError("Missing DXIL container")
        header.append(f"inline constexpr unsigned char {name}[] = {{")
        header.extend(",".join(map(str, data[i:i+32])) + "," for i in range(0, len(data), 32))
        header.append("};")
    header.append("}")
    output.write_text("\n".join(header) + "\n", encoding="utf-8")


if __name__ == "__main__":
    bake(sys.argv[1], sys.argv[2], Path(sys.argv[3]))
