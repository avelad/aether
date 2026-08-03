#!/usr/bin/env bash
#
# Encode a sweep of symbols and have macOS read them back.
#
# The host suite can only compare our output to numbers we wrote down. This asks
# a different question -- would a scanner read it -- of an implementation that
# shares nothing with ours: Vision.framework, the detector behind the Camera app
# on every Mac and iPhone. If Vision reads it, a phone reads it.
#
# It is not in test/host/run.sh because it is macOS-only and needs Objective-C
# and Python's PIL. Run it when the encoder changes, and when it passes, refresh
# the checksums in test/host/test_codes.c from the same symbols -- those lock
# this result in somewhere portable.
#
#   test/codes/vision-sweep.sh
#
# Exits non-zero if any symbol fails to read back byte for byte.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${TMPDIR:-/tmp}/aether-codes-sweep"
rm -rf "$OUT"; mkdir -p "$OUT"

cat > "$OUT/dump.c" <<'EOF'
#include "codes.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv)
{
    codes_qr_t q;
    int ecc = argc > 3 ? atoi(argv[3]) : 1;
    if (!codes_qr_encode(argv[1], (codes_ecc_t)ecc, &q)) return 1;
    const int Q = 4, S = 8;                    /* quiet zone, module scale */
    int n = q.size, px = (n + 2 * Q) * S;
    FILE *f = fopen(argv[2], "wb");
    fprintf(f, "P1\n%d %d\n", px, px);
    for (int y = 0; y < px; y++) {
        for (int x = 0; x < px; x++)
            fprintf(f, "%d ", codes_qr_get(&q, x / S - Q, y / S - Q) ? 1 : 0);
        fputc('\n', f);
    }
    fclose(f);
    fprintf(stderr, "v%d\n", q.version);
    return 0;
}
EOF

cat > "$OUT/vision.m" <<'EOF'
#import <Foundation/Foundation.h>
#import <Vision/Vision.h>
#import <AppKit/AppKit.h>
#include <stdio.h>
int main(int argc, char **argv) {
    @autoreleasepool {
      for (int a = 1; a < argc; a++) {
        NSImage *img = [[NSImage alloc] initWithContentsOfFile:
                            [NSString stringWithUTF8String:argv[a]]];
        if (!img) { printf("ERR\n"); continue; }
        VNDetectBarcodesRequest *req = [[VNDetectBarcodesRequest alloc] init];
        req.symbologies = @[VNBarcodeSymbologyQR];
        VNImageRequestHandler *h = [[VNImageRequestHandler alloc]
            initWithCGImage:[img CGImageForProposedRect:NULL context:nil hints:nil]
                    options:@{}];
        NSError *e = nil;
        [h performRequests:@[req] error:&e];
        if (e || req.results.count == 0) { printf("NONE\n"); continue; }
        VNBarcodeObservation *o = req.results.firstObject;
        printf("OK %s\n", o.payloadStringValue.UTF8String ?: "(nil)");
      }
      return 0;
    }
}
EOF

clang -std=c11 -O1 -I "$ROOT/components/codes/include" -I "$ROOT/components/codes" \
    -o "$OUT/dump" "$OUT/dump.c" "$ROOT/components/codes/qr_encode.c" \
    "$ROOT/components/codes/gf256.c"
clang -fobjc-arc -o "$OUT/vision" "$OUT/vision.m" \
    -framework Foundation -framework Vision -framework AppKit

python3 - "$OUT" <<'PY'
import os, subprocess, sys
from PIL import Image
OUT = sys.argv[1]

# Sizes chosen to walk up through the versions in all three modes, so a wrong
# entry in either of the encoder's two tables shows up as a symbol nobody reads.
cases = []
acc = "Señales de prueba — acentos y ñ, para el modo byte. "
for n in (10, 40, 90, 180, 350, 640):
    cases.append(("byte%d" % n, (acc * 20)[:n]))
for n in (12, 60, 200, 700):
    cases.append(("aln%d" % n, ("HELLO WORLD 1234 $%*+-./: " * 40)[:n]))
for n in (7, 100, 500, 1200):
    cases.append(("num%d" % n, ("8675309" * 300)[:n]))
cases += [("wifi",   "WIFI:T:WPA;S:MiFibra-A3F2;P:contraseña larga;;"),
          ("geo",    "geo:40.416800,-3.703800"),
          ("mecard", "MECARD:N:Herrero,Ana;TEL:+34600123456;EMAIL:ana@meridiano.es;;")]

pngs, live, refused = [], [], 0
for ecc in range(4):
    for name, text in cases:
        pbm = os.path.join(OUT, "%s_e%d.pbm" % (name, ecc))
        r = subprocess.run([os.path.join(OUT, "dump"), text, pbm, str(ecc)],
                           capture_output=True, text=True)
        if r.returncode != 0:          # over capacity: a refusal, not a failure
            refused += 1
            continue
        png = pbm[:-4] + ".png"
        Image.open(pbm).convert("L").save(png)
        pngs.append(png)
        live.append((name, ecc, text, r.stderr.strip()))

out = subprocess.run([os.path.join(OUT, "vision")] + pngs,
                     capture_output=True, text=True).stdout.splitlines()
bad = 0
vers = set()
for (name, ecc, text, ver), line in zip(live, out):
    vers.add(ver)
    if not (line.startswith("OK ") and line[3:] == text):
        bad += 1
        print("  FAIL %s ecc%d %s -> %r" % (name, ecc, ver, line[:60]))

print("%d symbols read back exactly, %d wrong, %d refused as over capacity"
      % (len(live) - bad, bad, refused))
print("versions exercised: %s" % " ".join(sorted(vers, key=lambda v: int(v[1:]))))
sys.exit(1 if bad else 0)
PY
