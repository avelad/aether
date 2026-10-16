#!/usr/bin/env python3
"""Check the app-owned Meshtastic identity and channel flows on both panels."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--shots", type=Path)
parser.add_argument("--panel", choices=("tft", "amoled", "both"), default="both")
parser.add_argument("--full", action="store_true", help="also run the existing message/channel UI suite")
args = parser.parse_args()
for panel in (("tft", "amoled") if args.panel == "both" else (args.panel,)):
    for suite in (("config", "ui") if args.full else ("config",)):
        with tempfile.TemporaryDirectory(prefix="aether-mesh-config-") as directory:
            work = Path(directory)
            (work / "sdcard").mkdir()
            (work / "store").mkdir()
            shutil.copyfile(ROOT / "test/ui/maps-nvs.txt", work / "sim_nvs.txt")
            env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                       AETHER_PANEL=panel, AETHER_SIM_SD=str(work / "sdcard"),
                       AETHER_SIM_STORE=str(work / "store"), AETHER_SCAN_FEED="/nonexistent")
            if suite == "config":
                env["AETHER_MESH_UI_CONFIG_ONLY"] = "1"
            if args.shots:
                shots = args.shots.resolve() / panel
                shots.mkdir(parents=True, exist_ok=True)
                env["AETHER_MESH_UI_SHOTS"] = str(shots)
            result = subprocess.run([str(ROOT / "sim/build/aether_sim"), "--test-mesh-ui"],
                                    cwd=work, env=env, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True, timeout=1800 if suite == "ui" else 600)
            if args.shots:
                (shots / f"{suite}.log").write_text(result.stdout)
            print(f"{panel} {suite}: {result.stdout.splitlines()[-1]}", flush=True)
            if result.returncode:
                print(result.stdout)
                raise SystemExit(result.returncode)
