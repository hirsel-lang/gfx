#!/usr/bin/env python3
"""Unit tests for shaders/build_wgsl.py."""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "shaders"))
import build_wgsl  # noqa: E402


class TestBuildWgsl(unittest.TestCase):
    def test_prepends_prelude_when_absent(self) -> None:
        raw = "requires immediate_address_space;\n@fragment fn main() {}\n"
        out = build_wgsl.ensure_wgsl_prelude(raw)
        self.assertEqual(out, build_wgsl.WGSL_PRELUDE + raw)

    def test_does_not_duplicate_existing_prelude(self) -> None:
        raw = "diagnostic(off, derivative_uniformity);\nrequires immediate_address_space;\n"
        self.assertEqual(build_wgsl.ensure_wgsl_prelude(raw), raw)

    def test_does_not_duplicate_directive_after_requires(self) -> None:
        raw = (
            "requires immediate_address_space;\n"
            "  diagnostic ( off , derivative_uniformity ) ;\n"
            "@fragment fn main() {}\n"
        )
        self.assertEqual(build_wgsl.ensure_wgsl_prelude(raw), raw)

    def test_commented_directive_still_gets_prelude(self) -> None:
        raw = "// diagnostic(off, derivative_uniformity);\n@fragment fn main() {}\n"
        out = build_wgsl.ensure_wgsl_prelude(raw)
        self.assertTrue(out.startswith(build_wgsl.WGSL_PRELUDE))
        self.assertEqual(out, build_wgsl.WGSL_PRELUDE + raw)

    def test_idempotent_double_application(self) -> None:
        raw = "@compute @workgroup_size(1) fn cs() {}\n"
        once = build_wgsl.ensure_wgsl_prelude(raw)
        twice = build_wgsl.ensure_wgsl_prelude(once)
        self.assertEqual(once, twice)
        self.assertEqual(twice.count("derivative_uniformity"), 1)

    def test_slangc_build_reproduces_committed_wgsl(self) -> None:
        slangc = os.environ.get("SLANGC") or shutil.which("slangc")
        if not slangc:
            self.skipTest("slangc not available")
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "wgsl"
            subprocess.check_call(
                [sys.executable, str(ROOT / "shaders" / "build_wgsl.py"), "--slangc", slangc, "--out", str(out)]
            )
            committed = ROOT / "shaders" / "out" / "wgsl"
            for ref in sorted(committed.glob("*.wgsl")):
                got = (out / ref.name).read_text()
                self.assertEqual(got.count("diagnostic(off, derivative_uniformity);"), 1, ref.name)
                self.assertEqual(got, ref.read_text(), ref.name)


if __name__ == "__main__":
    unittest.main()
