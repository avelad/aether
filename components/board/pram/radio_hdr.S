; LR2021 Patch RAM program (radio.c): the header the ROM
; reads -- magic, entry count, entry table -- and the IRQ 42 entry. Entry 0 runs
; at activation. The format and the interrupt entry follow lr2021-re's
; demod_hdr.S (Alex Beal, MIT).
        .arc_attribute Tag_ARC_ABI_rf16, 1
        .section .text
        .global _start
_start:
        .word   0x600DB002
        .word   0x00000007
        .word   install                 ; 0
        .word   install                 ; 1: (unused)
        .word   hello_cmd               ; 2: returns "AER1"
        .word   rx_cmd                  ; 3: the OOK slicer, in the background
        .word   fsk_cmd                 ; 4: FSK from a run list, through the synthesizer
        .word   fm_cmd                  ; 5: the walkie's FM receiver, in the background
        .word   adsb_cmd                ; 6: ADS-B packets judged as they land
        .word   0
install:
        mov_s   r0, 2
        j_s     [blink]

; IRQ 42 (RX FIFO full): save what a C call may clobber under -mrf16, call
; rx_isr. IRQ_CTRL is 0, so the hardware saves only PC and STATUS32 (the ROM's
; priority 1 handlers save the same set by hand).
        .global isr42
isr42:
        st.aw   blink, [sp, -4]
        st.aw   r0, [sp, -4]
        st.aw   r1, [sp, -4]
        st.aw   r2, [sp, -4]
        st.aw   r3, [sp, -4]
        st.aw   r10, [sp, -4]
        st.aw   r11, [sp, -4]
        st.aw   r12, [sp, -4]
        st.aw   r30, [sp, -4]
        lr      r0, [lp_end]
        st.aw   r0, [sp, -4]
        lr      r0, [lp_start]
        st.aw   r0, [sp, -4]
        st.aw   lp_count, [sp, -4]
        bl      rx_isr
        ld.ab   r0, [sp, 4]
        mov     lp_count, r0
        ld.ab   r0, [sp, 4]
        sr      r0, [lp_start]
        ld.ab   r0, [sp, 4]
        sr      r0, [lp_end]
        ld.ab   r30, [sp, 4]
        ld.ab   r12, [sp, 4]
        ld.ab   r11, [sp, 4]
        ld.ab   r10, [sp, 4]
        ld.ab   r3, [sp, 4]
        ld.ab   r2, [sp, 4]
        ld.ab   r1, [sp, 4]
        ld.ab   r0, [sp, 4]
        ld.ab   blink, [sp, 4]
        rtie
