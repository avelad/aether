#!/usr/bin/env python3
"""Run Meshtastic UI/radio retention checks with an isolated legacy card."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--shots", type=Path)
parser.add_argument("--binary", type=Path, default=ROOT / "sim/build/aether_sim")
parser.add_argument("--panel", choices=("tft", "amoled", "both"), default="both")
parser.add_argument("--retention-only", action="store_true")
args = parser.parse_args()
for panel in (("tft", "amoled") if args.panel == "both" else (args.panel,)):
    with tempfile.TemporaryDirectory(prefix="aether-mesh-retention-") as directory:
        work = Path(directory)
        card = work / "sdcard"
        mesh = card / "Meshtastic"
        mesh.mkdir(parents=True)
        (work / "store").mkdir()
        old = int(time.time()) - 40 * 86400
        # Independent legacy file bytes: no chat marker, both nodes silent.
        (mesh / "nodes.txt").write_text(
            f"61abc000 {old} 1 -75 0 0 0 0 {'51' * 32} @R0 Legacy chat\n"
            f"61abc009 {old} 1 -75 0 0 0 0 - @R0 Legacy stranger\n"
        )
        (mesh / "messages.txt").write_text(
            f"00006101 d61abc000 61abc000 {old} 0 0 1 Legacy direct message\n"
        )
        shutil.copy2(ROOT / "test/ui/maps-nvs.txt", work / "sim_nvs.txt")
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                   AETHER_PANEL=panel, AETHER_SIM_SD=str(card),
                   AETHER_SIM_STORE=str(work / "store"), AETHER_SCAN_FEED="/nonexistent",
                   AETHER_TEST_MESH_MIGRATION="1")
        if args.retention_only:
            env["AETHER_TEST_MESH_RETENTION_ONLY"] = "1"
        if args.shots:
            shots = args.shots.resolve() / panel
            shots.mkdir(parents=True, exist_ok=True)
            env["AETHER_TEST_SHOTS"] = str(shots)
        print(f"{panel}: Meshtastic retention, migration and UI checks", flush=True)
        result = subprocess.run([str(args.binary.resolve()), "--test-meshtastic"],
                                cwd=work, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=360)
        if args.shots:
            (shots / "test.log").write_text(result.stdout)
        if result.returncode:
            print(result.stdout)
            raise SystemExit(result.returncode)
        print(result.stdout.splitlines()[-1], flush=True)
