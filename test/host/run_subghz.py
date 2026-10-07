#!/usr/bin/env python3
"""Build the offline decoder against the same source lists as firmware."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
lib = root / "libraries/flipper-subghz/lib"
sources = []
for relative, variable in [
    ("components/flipper_subghz/protocol_sources.cmake", "FLIPPER_SUBGHZ"),
    ("components/flipper_core/format_sources.cmake", "FLIPPER_LIB"),
]:
    text = (root / relative).read_text()
    sources += [str(lib / p) for p in re.findall(r'"\$\{' + variable + r'\}/([^"\n]+\.c)"', text)]
sources += [str(root / p) for p in [
    "components/flipper_subghz/flipper_subghz_decode.c",
    "components/flipper_subghz/flipper_subghz_file.c",
    "components/flipper_subghz/flipper_subghz_protocol_defs.c",
    "components/flipper_subghz/flipper_subghz_stubs.c",
    "components/flipper_core/flipper_furi_string.c",
    "components/flipper_core/flipper_storage.c",
    "sim/flipper_host.c", "test/host/test_subghz_decode.c",
]]
command = [os.environ.get("CC", "cc"), "-std=gnu2x", "-w", "-O1",
           "-D_ATTRIBUTE(x)=__attribute__(x)", "-Dmalloc=flipper_core_alloc",
           "-include", str(root / "components/flipper_core/shim/furi.h"),
           "-include", "string.h", "-include", "stdio.h"]
for include in ["test/host/flipper_host", "components/flipper_subghz/include",
                "components/flipper_subghz/shim", "components/flipper_core/shim",
                "libraries/flipper-subghz", "libraries/flipper-subghz/lib",
                "libraries/flipper-subghz/lib/subghz",
                "libraries/flipper-subghz/lib/mlib"]:
    command += ["-I", str(root / include)]
with tempfile.TemporaryDirectory(prefix="aether-subghz-test-") as scratch:
    executable = str(Path(scratch) / "decode")
    compiled = subprocess.run(command + sources + ["-lm", "-o", executable])
    if compiled.returncode:
        raise SystemExit(compiled.returncode)
    subprocess.run([executable], check=True)
