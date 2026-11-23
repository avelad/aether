// LR2021 Patch RAM program for the apps that borrow the radio: the sub-GHz app
// (components/board/board_lora_subghz.cpp) and the walkie talkie
// (board_lora_fm.cpp). It runs on the radio's own ARCv2 CPU, so the P4 never
// streams the raw baseband to receive, nor I/Q to transmit FSK.
//
//   entry 3  OOK RECEIVE: the slicer board_subghz.cpp runs on the P4, in the
//            background on the chip. The radio streams raw I/Q (source 2, int16
//            pairs, 125 kS/s with LoRa SF7 at 31.25 kHz) into the RX FIFO, which
//            is placed in free RAM; IRQ 42 hands over each full buffer, and the
//            slicer leaves (level, length) runs in a ring the host reads.
//   entry 4  TRANSMIT: with the radio sending a carrier (SetTxTestMode 2), write
//            the synthesizer word per run of a run list: +deviation for a high
//            run, -deviation for a low one.
//   entry 5  FM RECEIVE: the same stream through the walkie's channel filter and
//            discriminator (fm_rx.h); 15.625 kS/s of demodulated audio in a ring
//            and the in-channel power, for the P4's voice chain and squelch.
//   entry 6  ADS-B: with the OOK packet engine receiving continuously at 1090
//            MHz (board_lora_adsb.cpp), a handler in the ROM's radio state slot
//            takes each packet as it lands and keeps only those the P4's
//            decoder could accept (adsb_chip.h), in a ring the host reads.
//
// How the CPU reads a filling FIFO (moving its base instead of draining it),
// taking over IRQ 42, and writing the synthesizer word come from lr2021-re's
// demod.c and pll.c (Alex Beal, MIT), which measured them on ROM 1.24:
//   0xF30028  FIFO base, as an offset from 0x800000
//   0xF30030  FIFO size: "full" sets when the RAM count reaches size + 4 bytes
//   0xF30038  bytes written to RAM since the last clear
//   0xF3001C  bit 2: restart the FIFO at the base, losing no sample (the ~24
//             bytes in flight land at the new base)
//   0xF30004  flags, write 1 to clear: bit 3 full, bit 4 overflow
//   0xF30008  which flags interrupt the CPU (IRQ 42); 0xF30010 = flags & that
//   0xF40144  synthesizer word = Hz * 2^20 / 1e6; the carrier follows a write
//             within ~2 us, flat FM response to ~100 kHz
//
// Integer only and no library calls: there is no libgcc in the image.
typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef short s16;
typedef unsigned char u8;
struct resp {
    u32 len;
    u8 *buf;
};

#define FIFO_BASE (*(volatile u32 *)0xF30028)
#define FIFO_SIZE (*(volatile u32 *)0xF30030)
#define FIFO_RAM  (*(volatile u32 *)0xF30038)
#define FIFO_CTL  (*(volatile u32 *)0xF3001C)
#define FIFO_FLAG (*(volatile u32 *)0xF30004)
#define FIFO_CPU  (*(volatile u32 *)0xF30008)
#define FIFO_STAT (*(volatile u32 *)0xF30010)
#define FIFO_FULL 0x08u
#define FIFO_OVF  0x10u
#define PLL_FREQ  (*(volatile u32 *)0xF40144)

// RAM above the ROM's stack, 0x807800-0x807FFF, which nothing else uses
// (lr2021-re docs/memory-map.md). One receiver runs at a time; each has its
// own layout of it.
//   OOK  0x807800 / 0x807A00 FIFO buffers (0x200), 0x807C00 state, 0x807D00 runs
//   FM   0x807800 / 0x807910 FIFO buffers (0x110), 0x807A20 state, 0x807B60 audio
//   ADS-B 0x807800 RX FIFO (0x100), 0x807900 state, 0x807A00 packets
//   0x807FF0 transmit state, 0x807FF8 which receiver IRQ 42 serves
#define BUF_A     0x807800u
#define BUF_B     0x807A00u
#define BUF_ROOM  0x200u
#define RING      ((volatile u16 *)0x807D00) // the runs, OOK_RING_N of them
#define FBUF_A    0x807800u
#define FBUF_B    0x807910u
#define FBUF_ROOM 0x110u
#define FRING     ((volatile s16 *)0x807B60) // the audio, FM_RING_N samples
#define MODE      (*(volatile u32 *)0x807FF8)
#define MODE_OOK  1u
#define MODE_FM   2u
#define VEC       ((volatile u32 *)0x101C00) // copy of the vector table (1 KB aligned)
#define NVEC      52

#define EV_PENDING (*(volatile u32 *)0x806044) // ROM main loop events (gp + 0x44)
#define STATE_SLOT (*(volatile u32 *)0x806034) // the radio state handler the main loop calls (gp + 0x34)

#include "fm_rx.h"
#include "ook_slicer.h"

// ADS-B's handler (below) runs from the space irq_start() copies the vector table into.
u32 adsb_state(u32 ev);
static int adsb_hooked(void)
{
    return STATE_SLOT == (u32)adsb_state;
}

// What both receivers keep about the FIFO.
struct io {
    u32 cur, oth, room, bufs, maxl, overruns, isr_max, running;
};

struct rx {
    struct io io;
    struct ook_slicer sl;
    struct ook_ring ring;
};
#define ST ((struct rx *)0x807C00)
typedef char rx_fits[sizeof(struct rx) <= 0x100 ? 1 : -1];

struct fm {
    struct io io;
    struct fm_rx dsp;
    struct fm_ring ring;
};
#define FST ((struct fm *)0x807A20)
typedef char fm_fits[0x807A20 + sizeof(struct fm) <= 0x807B60 ? 1 : -1];
typedef char fm_ring_fits[0x807B60 + 2 * FM_RING_N <= 0x807FF0 ? 1 : -1];

struct tx {
    u32 base;
};
#define TX ((struct tx *)0x807FF0)

static void put32(u8 *b, u32 v)
{
    b[0] = v;
    b[1] = v >> 8;
    b[2] = v >> 16;
    b[3] = v >> 24;
}
// The receivers' status: 12 words, little-endian as the CPU holds them.
static __attribute__((noinline)) void answer12(struct resp *r, const u32 *v)
{
    const u8 *b = (const u8 *)v;
    for (u32 i = 0; i < 48; i++) {
        r->buf[i] = b[i];
    }
    r->len = 48;
}
static u32 be16p(const u8 *p)
{
    return ((u32)p[0] << 8) | p[1];
}
static u32 be32p(const u8 *p)
{
    return ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}
static inline u32 lr_aux(u32 a)
{
    u32 v;
    __asm__ volatile("lr %0,[%1]" : "=r"(v) : "r"(a));
    return v;
}
static inline void sr_aux(u32 a, u32 v)
{
    __asm__ volatile("sr %0,[%1]" ::"r"(v), "r"(a) : "memory");
}
#define CLRI(st)                                          \
    do {                                                  \
        u32 _s;                                           \
        __asm__ volatile("clri %0" : "=r"(_s)::"memory"); \
        st = _s;                                          \
    } while (0)
#define SETI(st)                                          \
    do {                                                  \
        u32 _s = st;                                      \
        __asm__ volatile("seti %0" ::"r"(_s) : "memory"); \
    } while (0)

static inline void delay(u32 n)
{
    if (!n) {
        return;
    }
    __asm__ volatile("mov lp_count,%0\n\tlp 1f\n\tnop_s\n1:" ::"r"(n) : "lp_count", "memory");
}

// 2: returns "AER1".
int hello_cmd(u32 len, const u8 *p, struct resp *r)
{
    (void)len;
    (void)p;
    r->buf[0] = 'A';
    r->buf[1] = 'E';
    r->buf[2] = 'R';
    r->buf[3] = '1';
    r->len = 4;
    return 3;
}

/* --- receive ---------------------------------------------------------------- */

// The full buffer: point the FIFO at the other one first. Returns the buffer
// and its pairs; the caller processes it.
static const s16 *take(struct io *s, u32 *pairs)
{
    u32 n = FIFO_RAM;                          // the bytes in flight go to the next buffer
    FIFO_BASE = s->oth - 0x800000;
    FIFO_CTL |= 4;
    if (n > s->maxl) {
        s->maxl = n;
    }
    if (n > s->room) {
        s->overruns++;
        n = s->room;
    }
    s->bufs++;
    const s16 *b = (const s16 *)s->cur;
    u32 x = s->cur;
    s->cur = s->oth;
    s->oth = x;
    *pairs = n >> 2;
    return b;
}

// IRQ 42 (from isr42, radio_hdr.S, which saves the registers).
void rx_isr(void)
{
    u32 f = FIFO_STAT;
    if (f & (FIFO_FULL | FIFO_OVF)) {
        struct io *io;
        u32 n;
        if (MODE == MODE_FM) {
            struct fm *s = FST;
            io = &s->io;
            const s16 *b = take(io, &n);
            fm_block(&s->dsp, &s->ring, b, n);
        } else {
            struct rx *s = ST;
            io = &s->io;
            const s16 *b = take(io, &n);
            ook_slice(&s->sl, &s->ring, b, n);
        }
        FIFO_FLAG = FIFO_FULL | FIFO_OVF;        // after the restart, so they don't come straight back
        if (FIFO_RAM > io->isr_max) {
            io->isr_max = FIFO_RAM;  // bytes into the next buffer when done
        }
    }
    f &= ~(FIFO_FULL | FIFO_OVF);
    if (f) {                                   // what the ROM's own handler (0x78C4) does
        FIFO_FLAG = f;
        if (f & (1u << 24)) {
            *(volatile u32 *)0xF3000C &= ~(1u << 24);
            EV_PENDING |= 1u << 25;
        }
        if (f & (1u << 16)) {
            EV_PENDING |= 1u << 23;
        }
    }
}

extern void isr42(void);

static void rx_status(struct resp *r)
{
    struct rx *s = ST;
    u32 v[12] = {s->ring.head, s->ring.tail, s->ring.drops, s->ring.runs, s->io.bufs, s->io.overruns,
        s->io.isr_max, s->io.maxl, s->sl.f8, s->sl.peak, s->sl.ninit, lr_aux(0x25)};
    answer12(r, v);
}

// Take IRQ 42 for the receiver `mode`: FIFO buffers of `t` bytes at `a`,
// "full" interrupting through a copy of the vector table with isr42 in slot 42
// (priority 1, so it runs on the normal stack). Interrupts are off.
static void irq_start(struct io *io, u32 mode, u32 a, u32 b, u32 room, u32 t)
{
    for (u32 i = 0; i < NVEC; i++) {
        VEC[i] = *(volatile u32 *)(4 * i);
    }
    VEC[42] = (u32)isr42;
    io->cur = a;
    io->oth = b;
    io->room = room;
    MODE = mode;
    FIFO_BASE = a - 0x800000;
    FIFO_CTL |= 4;
    FIFO_SIZE = t;
    FIFO_FLAG = FIFO_FULL | FIFO_OVF;
    sr_aux(0x40B, 42);
    sr_aux(0x206, 1);       // IRQ_SELECT, IRQ_PRIORITY
    sr_aux(0x25, (u32)VEC);                    // INT_VECTOR_BASE
    FIFO_CPU |= FIFO_FULL;
    io->running = 1;
}

// Back to the ROM's vector table.
static void irq_stop(struct io *io)
{
    FIFO_CPU &= ~FIFO_FULL;
    sr_aux(0x25, 0);
    sr_aux(0x40B, 42);
    sr_aux(0x206, 0);
    io->running = 0;
    MODE = 0;
}

static void zero(void *p, u32 bytes)
{
    u32 *w = (u32 *)p;
    for (u32 i = 0; i < bytes / 4; i++) {
        w[i] = 0;
    }
}

// 3: the OOK receiver. Params: op (1), then
//   op 1  start: T (2) FIFO bytes per buffer, sh (1). FIFO size T at buffer A,
//         IRQ 42 on "full" through a copy of the vector table with isr42 in
//         slot 42 (priority 1, so it runs on the normal stack), and return
//   op 0  stop: back to the ROM's vector table
//   op 2  status: tail (4), the host's count of runs read; the ring keeps the rest
// The host routes the stream into the FIFO first (0x0290, source 2, FIFO on)
// and starts receiving. Response (LE words): head, tail, runs dropped, runs,
// buffers, overruns, most bytes into the next buffer when the handler ended,
// most bytes in a buffer, floor (Q8), peak sum, samples seen while learning
// the floor, INT_VECTOR_BASE.
int rx_cmd(u32 len, const u8 *p, struct resp *r)
{
    if (len < 1) {
        return 1;
    }
    struct rx *s = ST;
    volatile u32 st;
    u32 op = p[0];
    CLRI(st);
    if (op == 1 && len >= 4) {
        u32 t = be16p(p + 1);
        if (t < 64 || t + 28 > BUF_ROOM || (t & 3) || p[3] > 16 || adsb_hooked()) {
            SETI(st);
            return 1;
        }
        zero(s, sizeof *s);
        s->sl.sh = p[3];
        s->ring.buf = RING;
        irq_start(&s->io, MODE_OOK, BUF_A, BUF_B, BUF_ROOM, t);
    } else if (op == 0) {
        irq_stop(&s->io);
    } else if (op == 2 && len >= 5) {
        u32 t = be32p(p + 1);
        if (t - s->ring.tail <= s->ring.head - s->ring.tail) {
            s->ring.tail = t;   // never past the head
        }
    } else {
        SETI(st);
        return 1;
    }
    SETI(st);
    rx_status(r);
    return 3;
}

static void fm_status(struct resp *r)
{
    struct fm *s = FST;
    u32 v[12] = {s->ring.head, s->ring.tail, s->ring.drops, s->io.bufs, s->io.overruns, s->io.isr_max,
        s->io.maxl, s->dsp.pw_lo, s->dsp.pw_hi, s->dsp.pn, MODE, lr_aux(0x25)};
    answer12(r, v);
}

// 5: the FM receiver. Params: op (1), then
//   op 1  start: T (2) FIFO bytes per buffer
//   op 0  stop: back to the ROM's vector table
//   op 2  status: tail (4), the host's count of samples read
// The host routes the stream into the FIFO first, as for entry 3. Response
// (LE words): head, tail, samples dropped, buffers, overruns, most bytes into
// the next buffer when the handler ended, most bytes in a buffer, power sum
// (low, high word: |z|^2 of the channel-filtered samples, int16 units), its
// sample count, the receiver IRQ 42 serves, INT_VECTOR_BASE.
int fm_cmd(u32 len, const u8 *p, struct resp *r)
{
    if (len < 1) {
        return 1;
    }
    struct fm *s = FST;
    volatile u32 st;
    u32 op = p[0];
    CLRI(st);
    if (op == 1 && len >= 3) {
        u32 t = be16p(p + 1);
        if (t < 64 || t + 28 > FBUF_ROOM || (t & 3) || adsb_hooked()) {
            SETI(st);
            return 1;
        }
        zero(s, sizeof *s);
        s->ring.buf = FRING;
        irq_start(&s->io, MODE_FM, FBUF_A, FBUF_B, FBUF_ROOM, t);
    } else if (op == 0) {
        irq_stop(&s->io);
    } else if (op == 2 && len >= 5) {
        u32 t = be32p(p + 1);
        if (t - s->ring.tail <= s->ring.head - s->ring.tail) {
            s->ring.tail = t;   // never past the head
        }
    } else {
        SETI(st);
        return 1;
    }
    SETI(st);
    fm_status(r);
    return 3;
}

/* --- ADS-B ------------------------------------------------------------------- */

// The handler and its filter live in the top KB of the PRAM (0x101C00, pram.ld),
// the same space the IRQ 42 receivers copy the vector table into: the two never
// run together. A receiver that starts takes the space and its first word, so
// ADS-B refuses to start until the program is loaded again, and the receivers
// refuse to start while the handler is in the state slot.
#define HI      __attribute__((section(".hitext"), noinline))
#define ADSB_FN static HI
#include "adsb_chip.h"
#define HI_MAGIC 0x41445348u                // "HSDA"
__attribute__((section(".hitext.0"), used)) static const u32 hi_magic = HI_MAGIC;

// From lr2021-re (mesh.c, docs/pram-repeater.md, analysis/opcode_table.txt):
// the ROM's command handlers, called as the dispatcher calls them, and the IRQ
// status register.
typedef int (*handler_t)(u32 len, const u8 *p, struct resp *r);
#define H_CLR_RX     ((handler_t)0x4034)     // 0x011E ClearRxFifo
#define H_OOK_STATUS ((handler_t)0x5868)     // 0x0287 GetOokPacketStatus (6 bytes)
#define H_PKT_LEN    ((handler_t)0x5CA8)     // 0x0212 GetRxPktLength (2 bytes BE)
#define IRQ          (*(volatile u32 *)0xF2A00C)   // write 1 to clear
#define IRQ_RX_DONE  (1u << 18)
#define RXF_BASE     (*(volatile u32 *)0xF30028)
#define RXF_SIZE     (*(volatile u32 *)0xF30030)

#define AFIFO     0x807800u
#define AFIFO_LEN 0x100u
#define ARING_N   24u                        // packets
struct apkt {
    u8 chips[ADSB_CHIP_BYTES];
    s16 rssi_x2;
};
#define ARING ((volatile struct apkt *)0x807A00)
typedef char apkt_size[sizeof(struct apkt) == 32 ? 1 : -1];
typedef char aring_fits[0x807A00 + ARING_N * 32 <= 0x807FF0 ? 1 : -1];

#define ADSB_RUNNING 0x41445342u            // "ADSB": RAM is not cleared at load
struct adsb {
    u32 running, orig;
    u32 head, tail;
    u32 events, rxdone, passed, dropped, short_pkts;   // short: not 30 bytes
    u32 base, size, ram;                      // FIFO base and size, length of the last packet
    u32 hooked, on;                           // filled for the status
};
#define AST ((struct adsb *)0x807900)
typedef char adsb_fits[sizeof(struct adsb) <= 0x100 ? 1 : -1];

static HI void adsb_hook_in(struct adsb *b)
{
    u32 cur = STATE_SLOT;
    if (cur != (u32)adsb_state) {
        b->orig = cur;
        STATE_SLOT = (u32)adsb_state;
    }
}

// Called by the ROM main loop with each radio event. The ROM's own handler
// runs first, so the radio does what it would have done; then a packet that
// landed is copied out, the FIFO emptied for the next one, and the copy judged.
HI u32 adsb_state(u32 ev)
{
    struct adsb *b = AST;
    u32 (*h)(u32) = (u32 (*)(u32))b->orig;
    if (h) {
        ev = h(ev);
    }
    if (b->running != ADSB_RUNNING) {          // stopped: step aside
        if (STATE_SLOT == (u32)adsb_state) {
            STATE_SLOT = b->orig;
        }
        return ev;
    }
    adsb_hook_in(b);                           // the ROM handler may have installed its successor
    b->events++;
    if (!(IRQ & IRQ_RX_DONE)) {
        return ev;
    }
    IRQ = IRQ_RX_DONE;
    b->rxdone++;
  // As lr2021-re's mesh.c reads a packet: its length from the ROM, its bytes
  // from the FIFO's base, where each one starts after the clear below. The
  // RAM byte count (0xF30038) does not follow the packet engine.
    u8 c[ADSB_CHIP_BYTES];
    u8 st[8];
    struct resp r = {0, st};
    H_PKT_LEN(0, 0, &r);
    u32 n = (u32)st[0] << 8 | st[1], base = RXF_BASE;
    b->base = base;
    b->size = RXF_SIZE;
    b->ram = n;
    if (n != ADSB_CHIP_BYTES) {
        b->short_pkts++;
        H_CLR_RX(0, 0, 0);
        return ev;
    }
    const volatile u8 *f = (const volatile u8 *)(0x800000 + (base & 0xFFFF));
    for (u32 i = 0; i < ADSB_CHIP_BYTES; i++) {
        c[i] = f[i];
    }
    H_CLR_RX(0, 0, 0);
    if (!adsb_chip_plausible(c)) {
        return ev;
    }
    b->passed++;
    if (b->head - b->tail >= ARING_N) {
        b->dropped++;
        return ev;
    }
    H_OOK_STATUS(0, 0, &r);
    volatile struct apkt *o = &ARING[b->head % ARING_N];
    for (u32 i = 0; i < ADSB_CHIP_BYTES; i++) {
        o->chips[i] = c[i];
    }
    o->rssi_x2 = (s16) - (s32)(2 * st[3] + (st[4] & 1));   // lr20xx_radio_ook_get_packet_status
    b->head++;
    return ev;
}

static void adsb_status(struct resp *r)
{
    struct adsb *b = AST;
    b->hooked = adsb_hooked();
    b->on = b->running == ADSB_RUNNING;
    answer12(r, &b->head);                    // head .. on: the answer, in order
}

// 6: ADS-B. Params: op (1), then
//   op 1  start, with the OOK engine already receiving continuously: the FIFO
//         moved to free RAM and emptied, the handler in the state slot. Refused
//         once a receiver (3, 5) has run since the program was loaded
//   op 0  stop: the slot given back (then the host sends SetStandby)
//   op 2  status: tail (4), the host's count of packets read
// Response (LE words): head, tail, events, packets, packets passed, passed
// packets the full ring dropped, packets shorter than one, the FIFO's base,
// size and byte count at the last packet, handler in the slot, running. The
// packets are ARING_N x 32 bytes at 0x807A00: 30 bytes of chips, RSSI x 2 (s16).
int adsb_cmd(u32 len, const u8 *p, struct resp *r)
{
    if (len < 1) {
        return 1;
    }
    struct adsb *b = AST;
    u32 op = p[0];
    if (op == 1) {
        if (VEC[0] != HI_MAGIC) {
            return 1;      // a receiver took the space: load again
        }
        zero(b, sizeof *b);
        RXF_BASE = AFIFO - 0x800000;
        RXF_SIZE = AFIFO_LEN;
        H_CLR_RX(0, 0, 0);
        IRQ = IRQ_RX_DONE;
        b->running = ADSB_RUNNING;
        adsb_hook_in(b);
    } else if (op == 0) {
        b->running = 0;
        if (STATE_SLOT == (u32)adsb_state) {
            STATE_SLOT = b->orig;
        }
    } else if (op == 2 && len >= 5) {
        u32 t = be32p(p + 1);
        if (t - b->tail <= b->head - b->tail) {
            b->tail = t;   // never past the head
        }
    } else {
        return 1;
    }
    adsb_status(r);
    return 3;
}

/* --- transmit --------------------------------------------------------------- */

// 4: FSK from a run list. Params (BE): n (2), cycles per us (2), cycles of
// overhead per run (2), step (4, signed, synthesizer word units), table (4),
// flags (1): bit 0 first call of a transmission (take the carrier's word as
// the centre), bit 1 last (put the centre back at the end; otherwise the last
// run's frequency holds until the next call).
// The table is n u16 runs: bit 15 set = +step, clear = -step; bits 0-14 the
// length in microseconds. Interrupts are off for the whole call, and the host
// keeps a call under its BUSY limit. Response: centre word (4).
int fsk_cmd(u32 len, const u8 *p, struct resp *r)
{
    if (len < 15) {
        return 1;
    }
    u32 n = be16p(p), k = be16p(p + 2), o = be16p(p + 4);
    s32 step = (s32)be32p(p + 6);
    const volatile u16 *tab = (const volatile u16 *)be32p(p + 10);
    u32 fl = p[14];
    struct tx *t = TX;
    volatile u32 st;
    if (fl & 1) {
        t->base = PLL_FREQ;
    }
    u32 base = t->base, hi = base + (u32)step, lo = base - (u32)step;
    CLRI(st);
    for (u32 i = 0; i < n; i++) {
        u32 v = tab[i];
        PLL_FREQ = (v & 0x8000u) ? hi : lo;
        u32 c = (v & 0x7FFFu) * k;
        delay(c > o ? c - o : 0);
    }
    if (fl & 2) {
        PLL_FREQ = base;
    }
    SETI(st);
    put32(r->buf, base);
    r->len = 4;
    return 3;
}
