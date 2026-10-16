#!/usr/bin/env python3
"""Check Meshtastic GPS requests on both panels with isolated preferences."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--binary", type=Path, default=ROOT / "sim/build/aether_sim")
parser.add_argument("--shots", type=Path)
parser.add_argument("--panel", choices=("amoled", "tft", "both"), default="both")
args = parser.parse_args()
for panel in (("amoled", "tft") if args.panel == "both" else (args.panel,)):
    with tempfile.TemporaryDirectory(prefix="aether-mesh-gnss-") as directory:
        work = Path(directory)
        card = work / "sdcard"
        card.mkdir()
        (work / "store").mkdir()
        shutil.copy2(ROOT / "test/ui/maps-nvs.txt", work / "sim_nvs.txt")
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                   AETHER_PANEL=panel, AETHER_SIM_SD=str(card),
                   AETHER_SIM_STORE=str(work / "store"), AETHER_SCAN_FEED="/nonexistent",
                   AETHER_TEST_MESH_GNSS_ONLY="1")
        if args.shots:
            shots = args.shots.resolve() / panel
            shots.mkdir(parents=True, exist_ok=True)
            env["AETHER_TEST_SHOTS"] = str(shots)
        print(f"{panel}: Meshtastic GNSS navigation and preference checks", flush=True)
        result = subprocess.run([str(args.binary.resolve()), "--test-meshtastic"],
                                cwd=work, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=300)
        if args.shots:
            (shots / "test.log").write_text(result.stdout)
        if result.returncode:
            print(result.stdout)
            raise SystemExit(result.returncode)
        print(result.stdout.splitlines()[-1], flush=True)
