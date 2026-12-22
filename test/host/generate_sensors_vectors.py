#!/usr/bin/env python3
"""Known-answer vectors for the Sensors app's decoders (test_sensors.c).

The pulses are real transmissions recorded by the rtl_433 project
(github.com/merbanan/rtl_433_tests); the expected values are what rtl_433,
an independent decoder, reads from the same pulses. For each model this keeps
every burst of the first recording of it, and every distinct frame
rtl_433 read there; the bursts as rtl_433 writes them in its pulse format (-w file.ook): the radio's level runs in
microseconds. A 0 separates two bursts.

    test/host/generate_sensors_vectors.py <rtl_433_tests checkout> \
        > test/host/sensors_vectors.inc

Needs rtl_433 on the PATH (vectors made with 25.12).
"""

import glob
import json
import os
import subprocess
import sys
import tempfile

# rtl_433's model -> the Flipper protocol that reads it, and whether both
# number the sensor the same way (Oregon's protocols keep a different field).
MODELS = {
    "Abarth-124Spider": ("VDO TG1C", True),
    "Acurite-606TX": ("Acurite-606TX", True),
    "Acurite-609TXC": ("Acurite-609TXC", True),
    "Acurite-Tower": ("Acurite 592TXR", True),
    "AmbientWeather-TX8300": ("TX8300", True),
    "Ambientweather-F007TH": ("Ambient_Weather", True),
    "Bresser-3CH": ("Bresser-3CH", True),
    "Citroen": ("Citroen/PSA", True),
    "Elantra2012": ("Elantra 2012", True),
    "Ford": ("Ford", True),
    "GM-Aftermarket": ("GM Aftermarket", True),
    "GT-WT02": ("GT-WT02", True),
    "GT-WT03": ("GT-WT03", True),
    "Jansite-Solar": ("Jansite Solar", True),
    "Kedsum-TH": ("Kedsum-TH", True),
    "LaCrosse-TX": ("LaCrosse_TX", True),
    "Nexus-T": ("Nexus-TH", True),
    "Nexus-TH": ("Nexus-TH", True),
    "Oregon-RTHN129": ("Oregon2", False),
    "Oregon-THGR122N": ("Oregon2", False),
    "Oregon-THN132N": ("Oregon2", False),
    "PMV-107J": ("PMV-107J", True),
    "Prologue-TH": ("ThermoPRO-TX4", True),
    "Renault": ("Renault", True),
    "Rubicson-Temperature": ("Solight TE44", True),
    "Schrader": ("Schrader GG4", True),
    "Schrader-EG53MA4": ("Schrader EG53", True),
    "Schrader-SMD3MA4": ("Schrader SMD3", True),
    "Thermopro-TX2": ("ThermoPRO-TX4", True),
    "Toyota": ("Toyota", True),
    "Truck": ("Truck Solar", True),
    "TyreGuard400": ("TyreGuard 400", True),
    "inFactory-TH": ("inFactory-TH", True),
}

# Recordings chosen by hand where the first of a model is a unit Flipper's
# decoder does not read (its timing tolerances are narrower than rtl_433's)
# or a frame rtl_433 misreads (an "Abarth" at 205 C among Renault ones).
PINNED = {
    "Abarth-124Spider": "abarth124_tpms/01/01_FR_1_433.92M_250k.cu8",
    "Bresser-3CH": "bresser_3ch/gfile001.cu8",
    "GT-WT02": "Globaltronics/GT-WT-02/02/g170_433.92M_250k.cu8",
    "GT-WT03": "Globaltronics/GT-WT-03/02/g001_434.101M_250k.cu8",
    "Schrader": "Schrader/01/gfile002.cu8",
    "Truck": "truck_tpms/01/g010_433.92M_250k.cu8",
    "TyreGuard400": "tyreguard_400/01/g002_433.92M_1000k.cs16",
}

# What must agree between all of a recording's frames for it to be a vector.
KEYS = ("id", "channel", "temperature_C", "temperature_F", "humidity",
        "pressure_kPa", "pressure_PSI", "pressure_bar", "battery_ok")

# rtl_433's Prologue and ThermoPro-TX2 decoders read the same frames with
# the battery bit the opposite way round, so neither settles it.
BATTERY_UNSETTLED = {"Prologue-TH", "Thermopro-TX2"}

# Decoders rtl_433 leaves off unless asked (Thermopro-TX2 is one).
EXTRA = ["-R", "123", "-R", "162", "-R", "245", "-R", "248"]


def rtl(path, extra=(), write=None):
    out = []
    for e in ([], list(extra)) if extra else ([],):
        cmd = ["rtl_433"] + e + ["-r", path, "-F", "json"]
        if write and not e:
            cmd += ["-w", write]
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        out += [json.loads(l) for l in p.stdout.splitlines() if l.startswith("{")]
    return out


def packages(ook):
    """Each burst of a pulse file: (fsk, header lines, [(pulse, gap)])."""
    pk, head, runs, fsk = [], [], [], False
    for line in open(ook):
        if line.startswith(";fsk"):
            fsk = True
        elif line.startswith(";ook"):
            fsk = False
        if line.startswith(";"):
            if line.startswith(";end"):
                if runs:
                    pk.append((fsk, head, runs))
                head, runs = [], []
            else:
                head.append(line)
            continue
        v = [int(x) for x in line.split()]
        runs.append((v[0], v[1] if len(v) > 1 else 0))
    return pk


def idnum(v):
    if isinstance(v, str):
        return int(v, 16)
    return v


def kpa(m):
    for k, f in (("pressure_kPa", 1.0), ("pressure_bar", 100.0), ("pressure_PSI", 6.894757)):
        if k in m:
            return m[k] * f
    return None


def temp_c(m):
    if "temperature_C" in m:
        return m["temperature_C"]
    if "temperature_F" in m:
        return (m["temperature_F"] - 32.0) / 1.8
    return None


def frames(ms):
    """rtl_433's distinct readings of a recording, in order."""
    seen, out = set(), []
    for m in ms:
        key = json.dumps({k: m.get(k) for k in KEYS}, sort_keys=True)
        if key not in seen:
            seen.add(key)
            out.append(m)
    return out


def expect(model, m):
    flipper, same_id = MODELS[model]
    t = temp_c(m)
    p = kpa(m)
    hum = m.get("humidity")
    bat = None if model in BATTERY_UNSETTLED else m.get("battery_ok")
    if isinstance(bat, float) and bat not in (0.0, 1.0):
        bat = None  # a battery level, not a flag
    fields = [
        f".check_id = {'true' if same_id and 'id' in m else 'false'}",
        f".id = {idnum(m.get('id', 0)) if same_id and 'id' in m else 0}u",
        f".has_temp = {'true' if t is not None else 'false'}",
        f".temp_c = {t if t is not None else 0:.3f}f",
        f".humidity = {hum if hum is not None else -1}",
        f".has_kpa = {'true' if p is not None else 'false'}",
        f".kpa = {p if p is not None else 0:.3f}f",
        f".battery_ok = {int(bat) if bat is not None else -1}",
    ]
    return "{" + ", ".join(fields) + "}"


def main():
    root = os.path.join(sys.argv[1], "tests")
    files = sorted(g for e in ("cu8", "cs16", "cf32", "cs8")
                   for g in glob.glob(f"{root}/**/*.{e}", recursive=True))
    found = {}
    with tempfile.TemporaryDirectory() as tmp:
        for f in files:
            ook = os.path.join(tmp, "all.ook")
            if os.path.exists(ook):
                os.remove(ook)
            ms = rtl(f, EXTRA, write=ook)
            rel = os.path.relpath(f, root)
            want = {m["model"] for m in ms if m["model"] in MODELS and m["model"] not in found
                    and PINNED.get(m["model"], rel) == rel}
            if not want or not os.path.exists(ook):
                continue
            # Flipper's decoders want a frame's repetitions, which rtl_433
            # splits into bursts of their own: keep every burst.
            pk = packages(ook)
            bursts = [runs for _, _, runs in pk if len(runs) >= 8]
            fsk = any(f for f, _, runs in pk if len(runs) >= 20)
            for model in sorted(want):
                mine = frames([m for m in ms if m["model"] == model])
                if bursts and len(mine) <= 4:
                    found[model] = (rel, fsk, bursts, mine)
    missing = sorted(set(MODELS) - set(found))
    if missing:
        sys.exit(f"no recording for: {', '.join(missing)}")

    print("/* Generated by test/host/generate_sensors_vectors.py: do not edit. */")
    print("/* Pulses: rtl_433_tests recordings; expected values: rtl_433 25.12. */")
    print()
    for i, model in enumerate(sorted(found)):
        rel, fsk, bursts, mine = found[model]
        flat = []
        for runs in bursts:
            if flat:
                flat.append(0)  # the next burst
            for p, g in runs:
                flat += [p] + ([-g] if g else [])
        print(f"/* {model}: tests/{rel}, {len(bursts)} burst(s) */")
        print(f"static const int32_t v{i}_runs[] = {{")
        for k in range(0, len(flat), 12):
            print("    " + ", ".join(str(x) for x in flat[k:k + 12]) + ",")
        print("};")
        print(f"static const sensors_expect_t v{i}_expect[] = {{")
        for m in mine:
            print("    " + expect(model, m) + ",")
        print("};")
    print()
    print("static const sensors_vector_t VECTORS[] = {")
    for i, model in enumerate(sorted(found)):
        rel, fsk, bursts, mine = found[model]
        print(f'    {{.rtl_model = "{model}", .model = "{MODELS[model][0]}", '
              f".fsk = {'true' if fsk else 'false'}, .runs = v{i}_runs, "
              f".n = sizeof v{i}_runs / sizeof v{i}_runs[0], .expect = v{i}_expect, "
              f".n_expect = sizeof v{i}_expect / sizeof v{i}_expect[0]}},")
    print("};")


if __name__ == "__main__":
    main()
