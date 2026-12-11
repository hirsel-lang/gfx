#!/usr/bin/env python3
"""Compile hgfx Slang entry points to WGSL plus a reflection manifest.

The browser backend (web/hgfx_webgpu.js) consumes the output directory:
one `<name>.wgsl` per entry and `manifest.json` describing each entry's
stage, immediate (push constant) size, compute workgroup size and the
heap bindings it reads. The native resource model is specialized by
defining HGFX_WGSL, which makes common.slang import shaders/web/
hgfx_web_heap.slang (docs/webgpu.md#shaders).

Consumers pass their own shader directories with --source and their
entries with --entry NAME=FILE:STAGE:ENTRY; `import common;` always
resolves to this checkout's shaders/common.slang. With no --entry the
upstream Gfx entries are built.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

DIR = Path(__file__).resolve().parent

GFX_ENTRIES = {
    "voxel_cull": ("voxel_cull.slang", "compute", "cs_voxel_cull"),
    "voxel_vs": ("voxel_forward.slang", "vertex", "vs_voxel"),
    "voxel_fs_opaque": ("voxel_forward.slang", "fragment", "fs_voxel_opaque"),
    "voxel_fs_cutout": ("voxel_forward.slang", "fragment", "fs_voxel_cutout"),
    "ui_vs": ("ui_im.slang", "vertex", "vs_ui"),
    "ui_fs": ("ui_im.slang", "fragment", "fs_ui"),
    "sdf_decal_vs": ("sdf_decal.slang", "vertex", "vs_sdf_decal"),
    "sdf_decal_fs": ("sdf_decal.slang", "fragment", "fs_sdf_decal"),
    "mesh_vs": ("mesh_instanced.slang", "vertex", "vs_mesh"),
    "mesh_fs": ("mesh_instanced.slang", "fragment", "fs_mesh"),
}

# Native shaders call ddx/ddy/fwidth/Sample under per-pixel branches and
# behind the texture-slot switch. Vulkan and Metal define those results
# per quad; WGSL rejects them statically unless this diagnostic is off.
# Slang 2026.23 does not emit it for -target wgsl, so ensure_wgsl_prelude
# inserts it idempotently only when absent (never duplicating an existing
# directive emitted by a newer Slang or explicit shader prelude).
WGSL_PRELUDE = "diagnostic(off, derivative_uniformity);\n"
DERIVATIVE_UNIFORMITY_RE = re.compile(
    r"^\s*diagnostic\s*\([^)]*\bderivative_uniformity\b[^)]*\)\s*;",
    re.MULTILINE,
)


def ensure_wgsl_prelude(text: str) -> str:
    """Ensure `diagnostic(off, derivative_uniformity);` is present once."""
    if DERIVATIVE_UNIFORMITY_RE.search(text):
        return text
    return WGSL_PRELUDE + text

HEAP_BINDINGS = {
    "hgfx_arena": 0,
    "hgfx_buf_base": 1,
    "hgfx_tex_slot": 2,
    **{f"hgfx_t{i}": 3 + i for i in range(8)},
    "hgfx_s0": 11,
    "hgfx_s1": 12,
    "hgfx_arena_atomic": 13,
}


def parse_entry(spec: str) -> tuple[str, tuple[str, str, str]]:
    name, sep, rest = spec.partition("=")
    parts = rest.split(":")
    if not sep or len(parts) != 3 or parts[1] not in ("vertex", "fragment", "compute"):
        raise SystemExit(f"error: bad --entry {spec!r}; want NAME=FILE:vertex|fragment|compute:ENTRY")
    return name, (parts[0], parts[1], parts[2])


def find_source(name: str, sources: list[Path]) -> Path:
    for d in [*sources, DIR]:
        if (d / name).is_file():
            return d / name
    raise SystemExit(f"error: {name} not found in {[str(s) for s in sources] + [str(DIR)]}")


def reflect(path: Path, entry: str, stage: str) -> dict:
    r = json.loads(path.read_text())
    eps = [e for e in r["entryPoints"] if e["name"] == entry]
    if len(eps) != 1:
        raise SystemExit(f"error: reflection for {entry} has {len(eps)} entry points")
    ep = eps[0]
    push_bytes = 0
    for p in r["parameters"]:
        if (p.get("binding") or {}).get("kind") == "pushConstantBuffer":
            for s in p["type"]["elementType"].get("sizes", []):
                if s.get("kind") == "uniform":
                    push_bytes = s["value"]
    used = []
    for b in ep.get("bindings", []):
        idx = HEAP_BINDINGS.get(b["name"])
        binding = b.get("binding") or {}
        if b["name"].startswith("hgfx_") and idx is None:
            raise SystemExit(f"error: {entry} reflects unknown heap binding {b['name']}")
        if idx is not None and binding.get("used", 1):
            if binding.get("index") != idx:
                raise SystemExit(f"error: {entry} places {b['name']} at {binding.get('index')}, contract says {idx}")
            used.append(idx)
    out = {"stage": stage, "entry": entry, "push_bytes": push_bytes, "bindings": sorted(used)}
    if stage == "compute":
        out["workgroup_size"] = ep.get("threadGroupSize")
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--slangc", default=os.environ.get("SLANGC") or shutil.which("slangc"))
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--source", action="append", default=[], type=Path)
    ap.add_argument("--entry", action="append", default=[])
    args = ap.parse_args()
    if not args.slangc:
        raise SystemExit("error: slangc not found (pass --slangc or set SLANGC)")
    entries = dict(parse_entry(e) for e in args.entry) if args.entry else GFX_ENTRIES
    sources = [s.resolve() for s in args.source]
    args.out.mkdir(parents=True, exist_ok=True)
    version = subprocess.check_output([args.slangc, "-v"], stderr=subprocess.STDOUT, text=True).strip()
    manifest = {"slangc": version, "entries": {}}
    failed = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, (src, stage, entry) in entries.items():
            src_path = find_source(src, sources)
            raw = Path(tmp) / f"{name}.wgsl"
            refl = Path(tmp) / f"{name}.json"
            cmd = [args.slangc, str(src_path)]
            for d in [*sources, DIR, DIR / "web"]:
                cmd += ["-I", str(d)]
            cmd += ["-D", "HGFX_WGSL"]
            if stage == "compute":
                cmd += ["-D", "HGFX_WGSL_COMPUTE"]
            cmd += [
                "-stage", stage, "-entry", entry, "-target", "wgsl",
                "-matrix-layout-column-major", "-O3", "-line-directive-mode", "none",
                "-reflection-json", str(refl), "-o", str(raw),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                failed.append(name)
                sys.stderr.write(f"== {name} ({src}:{entry}) failed ==\n{res.stderr}\n")
                continue
            text = ensure_wgsl_prelude(raw.read_text())
            (args.out / f"{name}.wgsl").write_text(text)
            info = reflect(refl, entry, stage)
            info["file"] = f"{name}.wgsl"
            info["sha256"] = hashlib.sha256(text.encode()).hexdigest()
            manifest["entries"][name] = info
    (args.out / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    if failed:
        sys.stderr.write(f"error: {len(failed)} entries failed: {', '.join(failed)}\n")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
