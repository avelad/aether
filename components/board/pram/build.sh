#!/bin/sh
# Build radio.bin, the LR2021 Patch RAM program the apps that borrow the radio load, from
# radio_hdr.S and radio.c. Needs an ARC cross compiler: ARC_PREFIX names it
# (default arc-elf32-, e.g. GNU binutils 2.43 + GCC 13.3 configured with
# --target=arc-elf32; only the compiler proper is needed, no libc or libgcc).
# The checked-in radio.bin is what this produces; rebuild after editing.
set -e
cd "$(dirname "$0")"
P=${ARC_PREFIX:-arc-elf32-}
CF="-mcpu=em4_dmips -mrf16 -mno-sdata -Os -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-pic -Wall -Wextra -Werror"
${P}gcc -mcpu=em4_dmips -mrf16 -c -o radio_hdr.o radio_hdr.S
${P}gcc $CF -c radio.c -o radio.o
${P}ld -EL -T pram.ld -o radio.elf radio_hdr.o radio.o
${P}objcopy -O binary radio.elf radio.bin
${P}size -A radio.elf | awk '/^.bss/ { if ($2 != 0) { print ".bss is not empty"; exit 1 } }'
${P}nm radio.elf | awk '$2 == "U" { print "undefined: " $3; bad = 1 } END { exit bad }'
rm -f radio_hdr.o radio.o radio.elf
n=$(wc -c < radio.bin | tr -d ' ')
# pram.ld keeps the code off the vector table copy at 0x101C00 and inside the 4 KB.
[ "$n" -le 4096 ] || { echo "radio.bin is $n bytes: past the 4 KB PRAM"; exit 1; }
echo "radio.bin: $n bytes"
