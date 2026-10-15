#!/usr/bin/env python3
"""Exercise real paging UI and sealed radio packets on isolated simulator cards."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--binary", type=Path, default=ROOT / "sim/build/aether_sim")
parser.add_argument("--panel", choices=("tft", "amoled", "both"), default="both")
parser.add_argument("--shots", type=Path)
args = parser.parse_args()
for panel in (("tft", "amoled") if args.panel == "both" else (args.panel,)):
    with tempfile.TemporaryDirectory(prefix="aether-mesh-paging-") as directory:
        work = Path(directory)
        (work / "sdcard/Meshtastic").mkdir(parents=True)
        (work / "store").mkdir()
        shutil.copy2(ROOT / "test/ui/maps-nvs.txt", work / "sim_nvs.txt")
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                   AETHER_PANEL=panel, AETHER_SIM_SD=str(work / "sdcard"),
                   AETHER_SIM_STORE=str(work / "store"), AETHER_SCAN_FEED="/nonexistent",
                   AETHER_TEST_MESH_PAGING_ONLY="1")
        if args.shots:
            shots = args.shots.resolve() / panel
            shots.mkdir(parents=True, exist_ok=True)
            env["AETHER_TEST_SHOTS"] = str(shots)
        result = subprocess.run([str(args.binary.resolve()), "--test-meshtastic"],
                                cwd=work, env=env, text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=180)
        print(result.stdout)
        if result.returncode:
            raise SystemExit(f"{panel}: paging failed ({result.returncode})")
