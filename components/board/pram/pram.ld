/* PRAM image: everything packed from 0x101000 (radio_hdr.o first, so its header is at the
   start). .bss isn't uploaded: keep it empty (build.sh checks), put initialised data in .data
   instead. From lr2021-re's firmware/pram/pram.ld (Alex Beal, MIT). */
ENTRY(_start)
SECTIONS
{
  . = 0x101000;
  .text   : { *(.text*) }
  .rodata : { *(.rodata*) }
  .data   : { *(.data*) }
  .bss    : { *(.bss*) *(COMMON) }
  /* The top KB: the receivers' vector table copy (radio.c, irq_start) or the
     ADS-B handler, which never run together; its marker word first. */
  ASSERT(. <= 0x101C00, "the low part reaches the top KB at 0x101C00")
  . = 0x101C00;
  .hitext : { KEEP(*(.hitext.0)) *(.hitext) }
  ASSERT(. <= 0x102000, "past the end of the 4 KB PRAM")
}
