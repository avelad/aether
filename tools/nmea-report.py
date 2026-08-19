#!/usr/bin/env python3
"""Read a capture from /sdcard/gnss and answer the questions we keep asking.

    tools/nmea-report.py 20260819-141233.nmea

Every GNSS question so far was argued from a screen two layers above the wire,
and every one of those arguments was settled -- usually against me -- the first
time somebody looked at the actual sentences. This looks at the sentences.

What it is built to decide, in the order the questions came up:

  * IS THERE AN ALMANAC?  GSV carries elevation and azimuth per satellite, and
    a receiver can only fill those in once it knows where the satellites are.
    Empty means it has never held a signal long enough to demodulate, which is
    a different fault from a weak antenna and has a different fix.
  * HOW STRONG IS THE SIGNAL, REALLY?  C/N0 in dB-Hz, per constellation. Above
    ~35 the RF chain is fine and the problem is elsewhere; around 30 nothing
    downstream can be blamed for the lack of a fix.
  * IS THE LIST ACTUALLY OSCILLATING, AND WHOSE FAULT IS IT?  Counts how often
    each satellite appears and disappears. Ours would look like a satellite
    vanishing while its neighbours in the same sentence stay put; the sky's
    looks like whole constellations fading together.

Reports what the file says and nothing more. Where the data cannot support a
conclusion it says so rather than picking the likely one.
"""
import sys, os, statistics
from collections import defaultdict, Counter

# PRN blocks, per the NMEA 0183 allocation. The receiver also uses per-talker
# GSV, so this is a cross-check rather than the only source.
def cons_of_prn(prn):
    if   1   <= prn <= 32:  return "GPS"
    elif 33  <= prn <= 64:  return "SBAS"
    elif 65  <= prn <= 96:  return "GLONASS"
    elif 193 <= prn <= 199: return "QZSS"
    elif 201 <= prn <= 237: return "BeiDou"
    elif 301 <= prn <= 336: return "Galileo"
    elif 401 <= prn <= 437: return "BeiDou"
    return "?"

TALKER = {"GP": "GPS", "GL": "GLONASS", "GA": "Galileo", "GB": "BeiDou",
          "BD": "BeiDou", "GQ": "QZSS", "GN": None}   # GN: decide by PRN
SYSID  = {1: "GPS", 2: "GLONASS", 3: "Galileo", 4: "BeiDou", 5: "QZSS"}


def checksum_ok(line):
    if "*" not in line:
        return False
    body, _, ck = line[1:].partition("*")
    try:
        want = int(ck[:2], 16)
    except ValueError:
        return False
    got = 0
    for ch in body:
        got ^= ord(ch)
    return got == want


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    path = sys.argv[1]

    lines = bad = 0
    kinds = Counter()
    started = None                      # from the '#' header, if present

    # Per satellite, keyed (constellation, prn)
    seen_cycles = defaultdict(set)      # which GSV cycles it appeared in
    cn0         = defaultdict(list)
    had_elev    = defaultdict(int)
    no_elev     = defaultdict(int)

    fix_hist  = Counter()               # GSA fix type -> sentences
    hdops     = []
    used_prns = set()
    rmc_valid = rmc_total = 0
    first_valid = None
    gga_sats  = []

    # WHAT COUNTS AS ONE CYCLE.
    #
    # First attempt keyed this on a GSV group repeating for the same
    # constellation, and it collapsed the whole file into a single cycle: the
    # receiver interleaves constellations and the sat total changes as they come
    # and go, so the key almost never repeated back to back. Every satellite
    # then read "seen 1 of 1" -- which is the row that is supposed to answer
    # whether the list oscillates.
    #
    # RMC is emitted exactly once per navigation cycle, so it is the tick. The
    # GSV-repeat rule stays as the fallback for a capture with no RMC in it.
    cycle = 0
    seen_this_cycle = set()

    raw_lines = open(path, "r", errors="replace").read().splitlines()
    use_rmc = any(l[3:6] == "RMC" for l in raw_lines if l.startswith("$"))

    if True:
        for raw in raw_lines:
            raw = raw.strip()
            if not raw:
                continue
            if raw.startswith("#"):
                started = raw.lstrip("# ").strip()
                continue
            if not raw.startswith("$"):
                continue
            lines += 1
            if not checksum_ok(raw):
                bad += 1
                continue

            body = raw[1:].split("*")[0]
            f_ = body.split(",")
            tag = f_[0]
            talker, kind = tag[:2], tag[2:]
            kinds[kind] += 1

            if kind == "GSV":
                try:
                    total, num = int(f_[1]), int(f_[2])
                except (ValueError, IndexError):
                    continue
                base = TALKER.get(talker)
                if num == 1 and not use_rmc:
                    tk = base or talker
                    if tk in seen_this_cycle:
                        cycle += 1
                        seen_this_cycle.clear()
                    seen_this_cycle.add(tk)
                for i in range(4, len(f_) - 3, 4):
                    try:
                        prn = int(f_[i])
                    except ValueError:
                        continue
                    cons = base or cons_of_prn(prn)
                    k = (cons, prn)
                    seen_cycles[k].add(cycle)
                    ev, az, sn = f_[i + 1], f_[i + 2], f_[i + 3]
                    if ev.strip() and az.strip():
                        had_elev[k] += 1
                    else:
                        no_elev[k] += 1
                    if sn.strip():
                        try:
                            cn0[k].append(int(sn))
                        except ValueError:
                            pass

            elif kind == "GSA":
                try:
                    fix_hist[int(f_[2])] += 1
                except (ValueError, IndexError):
                    pass
                for p in f_[3:15]:
                    if p.strip():
                        try:
                            used_prns.add(int(p))
                        except ValueError:
                            pass
                try:
                    if f_[16].strip():
                        hdops.append(float(f_[16]))
                except (ValueError, IndexError):
                    pass

            elif kind == "RMC":
                if use_rmc:
                    cycle += 1                  # one per navigation cycle
                rmc_total += 1
                if len(f_) > 2 and f_[2] == "A":
                    rmc_valid += 1
                    if first_valid is None:
                        first_valid = f_[1]

            elif kind == "GGA":
                try:
                    gga_sats.append(int(f_[7]))
                except (ValueError, IndexError):
                    pass

    cycles = cycle + 1
    print(f"\n=== {os.path.basename(path)} ===")
    if started:
        print(f"header      {started}")
    print(f"sentences   {lines}  ({bad} failed checksum"
          f"{'  <-- UART trouble' if bad > lines * 0.01 else ''})")
    print(f"types       {'  '.join(f'{k}:{v}' for k, v in kinds.most_common())}")
    print(f"GSV cycles  ~{cycles}")

    # --- fix ---------------------------------------------------------------
    print("\n--- fix ---")
    if fix_hist:
        names = {1: "none", 2: "2D", 3: "3D"}
        for t, n in sorted(fix_hist.items()):
            print(f"  GSA fix {names.get(t, t):5} {n:6}  "
                  f"({100.0 * n / sum(fix_hist.values()):.0f}%)")
    print(f"  RMC valid   {rmc_valid}/{rmc_total}" +
          (f"   first at {first_valid} UTC" if first_valid else "   never"))
    if hdops:
        print(f"  HDOP        best {min(hdops):.1f}   median {statistics.median(hdops):.1f}")
        if min(hdops) >= 25.0:
            print("              (25.5 is the placeholder for 'no solution')")
    if gga_sats:
        print(f"  GGA sats used  max {max(gga_sats)}   median {statistics.median(gga_sats):.0f}")
    if used_prns:
        print(f"  PRNs ever used in a solution: {sorted(used_prns)}")
    else:
        print("  PRNs ever used in a solution: NONE — the receiver never "
              "attempted a fix")

    # --- almanac -----------------------------------------------------------
    tot_e, tot_n = sum(had_elev.values()), sum(no_elev.values())
    print("\n--- almanac (elevation/azimuth in GSV) ---")
    if tot_e + tot_n == 0:
        print("  no GSV data")
    else:
        pct = 100.0 * tot_e / (tot_e + tot_n)
        print(f"  {tot_e} of {tot_e + tot_n} reports carry elev+azim ({pct:.0f}%)")
        if pct == 0:
            print("  VERDICT: no almanac at all. The receiver has never held a "
                  "signal long\n           enough to demodulate one. This is "
                  "the thing to fix.")
        elif pct < 50:
            print("  VERDICT: partial — it is building one, slowly.")
        else:
            print("  VERDICT: almanac present.")

    # --- per constellation -------------------------------------------------
    print("\n--- per constellation ---")
    by_cons = defaultdict(list)
    for (cons, prn) in seen_cycles:
        by_cons[cons].append(prn)
    if not by_cons:
        print("  nothing in view")
    for cons in sorted(by_cons):
        prns = by_cons[cons]
        vals = [v for p in prns for v in cn0[(cons, p)]]
        line = f"  {cons:8} {len(prns):3} sats"
        if vals:
            strong = sum(1 for v in vals if v >= 35)
            line += (f"   C/N0 min {min(vals):2}  median "
                     f"{statistics.median(vals):4.1f}  max {max(vals):2}"
                     f"   {100.0 * strong / len(vals):3.0f}% >= 35 dB-Hz")
        else:
            line += "   no C/N0 reported"
        print(line)
    if by_cons:
        allv = [v for vs in cn0.values() for v in vs]
        if allv:
            print(f"\n  Median C/N0 overall {statistics.median(allv):.1f} dB-Hz.  "
                  "Above ~35 the RF chain is\n  fine and the fault is "
                  "elsewhere; around 30 the signal itself is too weak.")

    # --- oscillation -------------------------------------------------------
    print("\n--- presence (is the list oscillating?) ---")
    print(f"  {'sat':>12}  {'seen':>5}  {'of':>5}   {'%':>4}  {'drops':>5}   C/N0")
    rows = []
    for k, cyc in seen_cycles.items():
        first, last = min(cyc), max(cyc)
        span = last - first + 1
        drops = sum(1 for c in range(first, last) if c in cyc and c + 1 not in cyc)
        vals = cn0[k]
        rows.append((k, len(cyc), span, drops, vals))
    rows.sort(key=lambda r: (-r[1], r[0]))
    for (cons, prn), n, span, drops, vals in rows:
        cn = (f"{min(vals):2}-{max(vals):2} med {statistics.median(vals):4.1f}"
              if vals else "-")
        print(f"  {cons:>7} {prn:<4} {n:5}  {span:5}  {100.0 * n / span:4.0f}  "
              f"{drops:5}   {cn}")
    if rows:
        churn = sum(r[3] for r in rows)
        print(f"\n  {churn} disappearances across {len(rows)} satellites.")
        print("  A satellite dropping while others in the same sentence stay is "
              "ours;\n  whole constellations fading together is the sky.")
    print()


if __name__ == "__main__":
    main()
