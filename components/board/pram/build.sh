#!/bin/sh
# Build subghz.bin, the LR2021 Patch RAM program for the sub-GHz app, from
# subghz_hdr.S and subghz.c. Needs an ARC cross compiler: ARC_PREFIX names it
# (default arc-elf32-, e.g. GNU binutils 2.43 + GCC 13.3 configured with
# --target=arc-elf32; only the compiler proper is needed, no libc or libgcc).
# The checked-in subghz.bin is what this produces; rebuild after editing.
set -e
cd "$(dirname "$0")"
P=${ARC_PREFIX:-arc-elf32-}
CF="-mcpu=em4_dmips -mrf16 -mno-sdata -Os -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-pic -Wall -Wextra -Werror"
${P}gcc -mcpu=em4_dmips -mrf16 -c -o subghz_hdr.o subghz_hdr.S
${P}gcc $CF -c subghz.c -o subghz.o
${P}ld -EL -T pram.ld -o subghz.elf subghz_hdr.o subghz.o
${P}objcopy -O binary subghz.elf subghz.bin
${P}size -A subghz.elf | awk '/^.bss/ { if ($2 != 0) { print ".bss is not empty"; exit 1 } }'
${P}nm subghz.elf | awk '$2 == "U" { print "undefined: " $3; bad = 1 } END { exit bad }'
rm -f subghz_hdr.o subghz.o subghz.elf
n=$(wc -c < subghz.bin | tr -d ' ')
# The vector table copy sits at 0x101C00.
[ "$n" -le 3072 ] || { echo "subghz.bin is $n bytes: overlaps the vector table copy at 0x101C00"; exit 1; }
echo "subghz.bin: $n bytes"
