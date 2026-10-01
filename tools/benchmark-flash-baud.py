#!/usr/bin/env python3
"""Measure P4 CLI transfers against a backed-up flash region (esptool 4.12).

Activate ESP-IDF first. Reads are the default. --write also rewrites the original
bytes, never a generated pattern. Use a fresh output directory outside the repo.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--write", action="store_true", help="Also rewrite the backed-up region")
    parser.add_argument("--offset", type=lambda n: int(n, 0), default=0x30000)
    parser.add_argument("--size", type=lambda n: int(n, 0), default=0x40000)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--rates", type=int, nargs="+", default=[115200, 230400, 460800, 921600, 1500000, 2000000, 3000000])
    args = parser.parse_args()
    if (args.offset < 0 or args.size <= 0 or args.offset % 4096 or args.size % 4096
            or args.offset + args.size > 16 * 1024 * 1024 or args.repeats < 1
            or any(rate <= 0 for rate in args.rates)):
        parser.error("Use a sector-aligned range within 16 MiB and positive rates/repeats")
    args.output.mkdir(parents=True, exist_ok=False)
    base = [sys.executable, "-m", "esptool", "--chip", "esp32p4", "--port", args.port]
    original = args.output / "original.bin"
    report = {"offset": args.offset, "size": args.size, "write_enabled": args.write, "results": []}
    dirty = False

    def run(label, baud, operation, after="no_reset"):
        command = base + ["--baud", str(baud), "--after", after] + operation
        started = time.monotonic()
        with (args.output / f"{label}.log").open("w") as log:
            try:
                result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT,
                                        timeout=max(60, args.size * 10 / 115200 * 3))
                code = result.returncode
            except subprocess.TimeoutExpired:
                code = 124
        text = (args.output / f"{label}.log").read_text()
        return code, text, round(time.monotonic() - started, 3)

    def write_operation():
        return ["write_flash", "--flash_mode", "keep", "--flash_freq", "keep",
                "--flash_size", "keep", "--no-compress", hex(args.offset), str(original)]

    def restore():
        code, text, _ = run("restore", 115200, write_operation())
        if code or "Hash of data verified." not in text:
            raise RuntimeError(f"RESTORATION FAILED. Keep {original}; see restore.log")

    try:
        code, _, _ = run("baseline-read", 115200,
                         ["read_flash", hex(args.offset), hex(args.size), str(original)])
        if code or original.stat().st_size != args.size:
            raise RuntimeError("Baseline read failed; no writes attempted")
        code, _, _ = run("baseline-verify", 115200, ["verify_flash", hex(args.offset), str(original)])
        if code:
            raise RuntimeError("Baseline digest verification failed; no writes attempted")
        expected = hashlib.sha256(original.read_bytes()).hexdigest()
        report["reference_sha256"] = expected
        for repetition in range(1, args.repeats + 1):
            for rate in args.rates:
                for operation in (["write", "read"] if args.write else ["read"]):
                    label = f"{operation}-{rate}-{repetition}"
                    destination = args.output / f"{label}.bin"
                    if operation == "write":
                        dirty = True
                        command = write_operation()
                    else:
                        command = ["read_flash", hex(args.offset), hex(args.size), str(destination)]
                    code, text, seconds = run(label, rate, command)
                    if operation == "write":
                        passed = code == 0 and "Hash of data verified." in text
                        if not passed:
                            restore()
                        dirty = False
                    else:
                        passed = code == 0 and hashlib.sha256(destination.read_bytes()).hexdigest() == expected
                    row = dict(operation=operation, baud=rate, repetition=repetition,
                               passed=passed, exit_code=code, seconds=seconds)
                    report["results"].append(row)
                    (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n")
                    print(json.dumps(row), flush=True)
    finally:
        try:
            if dirty:
                restore()
        finally:
            code, _, _ = run("final-reset", 115200, ["flash_id"], after="hard_reset")
            if code:
                print("Final reset failed; see final-reset.log", file=sys.stderr)

    if any(not row["passed"] for row in report["results"]):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
