#!/usr/bin/env python3
"""
CI verifier for the 4 Slang-on-Metal portability rules (PROSPECT-DIRECT-METAL-VULKAN §5)
plus A5 no-discard rule in opaque voxel shaders.

Rules enforced:
  1. No RWTexture2D (use WTexture2D; zero access::read_write / tex.fence() in MSL).
  2. No SV_InstanceID (must use SV_VulkanInstanceID).
  3. No Metal-unsupported wave intrinsics: WaveMulti*, WaveMask*, WaveShuffle*.
  4. No 64-bit buffer atomic fetch-add (atomic_fetch_add on 64-bit / InterlockedAdd on uint64_t).
  5. A5: No `discard` / `discard_fragment` in opaque voxel shaders.
"""

import pathlib
import re
import sys


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def check_slang(path: pathlib.Path) -> list[str]:
    errors: list[str] = []
    raw = strip_comments(path.read_text(encoding="utf-8"))

    # Rule 1: No RWTexture2D
    if re.search(r"\bRWTexture2D\b", raw):
        errors.append(f"{path}: Rule 1 violation: RWTexture2D emits Metal fence(); use WTexture2D")

    # Rule 2: No SV_InstanceID
    if re.search(r"\bSV_InstanceID\b", raw):
        errors.append(f"{path}: Rule 2 violation: SV_InstanceID subtracts base_instance on Metal; use SV_VulkanInstanceID")

    # Rule 3: No unsupported Metal wave intrinsics
    for pat in (r"\bWaveMulti[A-Za-z0-9_]*\b", r"\bWaveMask[A-Za-z0-9_]*\b", r"\bWaveShuffle[A-Za-z0-9_]*\b"):
        m = re.search(pat, raw)
        if m:
            errors.append(f"{path}: Rule 3 violation: {m.group(0)} is unsupported on Metal")

    # Rule 4: No 64-bit buffer atomics
    if re.search(r"\bInterlockedAdd64\b|\bInterlocked(?:Min|Max|And|Or|Xor|Exchange)64\b", raw):
        errors.append(f"{path}: Rule 4 violation: 64-bit buffer atomic is unsupported on Metal")
    if re.search(r"\bInterlockedAdd\s*\([^;]*\buint64_t\b", raw):
        errors.append(f"{path}: Rule 4 violation: 64-bit InterlockedAdd is unsupported on Metal")

    # Rule 5: No discard in voxel or SDF decal shaders (use alpha-to-coverage)
    if ("voxel" in path.name or "sdf_decal" in path.name) and re.search(r"\bdiscard\b", raw):
        errors.append(f"{path}: no-discard violation: `discard` forbidden in voxel/decal shaders (use alpha-to-coverage)")

    return errors


def check_metal(path: pathlib.Path) -> list[str]:
    errors: list[str] = []
    raw = strip_comments(path.read_text(encoding="utf-8"))

    # Rule 1: No access::read_write textures or tex.fence()
    if re.search(r"texture2d\s*<[^>]*access::read_write", raw) or ".fence()" in raw:
        errors.append(f"{path}: Rule 1 violation in generated MSL: read_write texture / fence() detected")

    # Rule 4: No 64-bit atomic_fetch_add in MSL
    if re.search(r"atomic_ulong|atomic_long", raw):
        errors.append(f"{path}: Rule 4 violation in generated MSL: 64-bit atomic detected")

    # Rule 5: No discard_fragment in voxel or SDF decal MSL
    if ("voxel" in path.name or "sdf_decal" in path.name) and re.search(r"\bdiscard_fragment\b", raw):
        errors.append(f"{path}: no-discard violation in generated MSL: discard_fragment in voxel/decal shader")

    return errors


def check_metal_unique_symbols(metal_files: list[pathlib.Path]) -> list[str]:
    """Ensure no two generated .metal units define the same non-static top-level function.

    All .metal units are linked together into one hgfx_shaders.metallib, so duplicate
    external helper definitions (e.g. non-inlined Slang helpers) fail metallib linking.
    """
    errors: list[str] = []
    seen: dict[str, pathlib.Path] = {}
    fn_re = re.compile(
        r"^(?!static\b)(?:(?:vertex|fragment|kernel)\s+)?[A-Za-z_][A-Za-z0-9_<>, *]*\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(",
        re.MULTILINE,
    )
    for mf in metal_files:
        raw = strip_comments(mf.read_text(encoding="utf-8"))
        for m in fn_re.finditer(raw):
            sym = m.group(1)
            prev = seen.get(sym)
            if prev is not None and prev != mf:
                errors.append(
                    f"{mf}: duplicate top-level Metal symbol `{sym}` (already defined in {prev}); "
                    "annotate shared Slang helpers with [ForceInline]"
                )
            else:
                seen[sym] = mf
    return errors


def main() -> int:
    root = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path(".")
    errors: list[str] = []
    slang_files = sorted(root.glob("*.slang"))
    metal_files = sorted((root / "out").glob("*.metal")) if (root / "out").is_dir() else []

    if not slang_files:
        print(f"error: no .slang files found in {root}", file=sys.stderr)
        return 1

    for sf in slang_files:
        errors.extend(check_slang(sf))
    for mf in metal_files:
        errors.extend(check_metal(mf))
    errors.extend(check_metal_unique_symbols(metal_files))

    if errors:
        for e in errors:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1

    print(
        f"OK: checked {len(slang_files)} Slang sources and {len(metal_files)} generated MSL files "
        "(all 4 Metal portability rules + A5 no-discard passed)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
