// LR2021 Patch RAM program for the sub-GHz app (components/board/board_lora_subghz.cpp).
// It runs on the radio's own ARCv2 CPU, so the app neither streams the raw
// baseband to the P4 to receive nor streams I/Q to it to transmit FSK.
//
//   entry 3  RECEIVE: the OOK slicer board_subghz.cpp runs on the P4, in the
//            background on the chip. The radio streams raw I/Q (source 2, int16
//            pairs, 125 kS/s with LoRa SF7 at 31.25 kHz) into the RX FIFO, which
//            is placed in free RAM; IRQ 42 hands over each full buffer, and the
//            slicer leaves (level, length) runs in a ring the host reads.
//   entry 4  TRANSMIT: with the radio sending a carrier (SetTxTestMode 2), write
//            the synthesizer word per run of a run list: +deviation for a high
//            run, -deviation for a low one.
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
struct resp { u32 len; u8 *buf; };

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

#define BUF_A     0x807800u                  // free RAM: two FIFO buffers
#define BUF_B     0x807A00u
#define BUF_ROOM  0x200u
#define RING      ((volatile u16 *)0x807D00) // the runs, OOK_RING_N of them
#define VEC       ((volatile u32 *)0x101C00) // copy of the vector table (1 KB aligned)
#define NVEC      52

#define EV_PENDING (*(volatile u32 *)0x806044) // ROM main loop events (gp + 0x44)

#include "ook_slicer.h"

struct rx {
  u32 cur, oth, bufs, maxl, overruns, isr_max, running;
  struct ook_slicer sl;
  struct ook_ring ring;
};
#define ST ((struct rx *)0x807C00)
typedef char rx_fits[sizeof(struct rx) <= 0x100 ? 1 : -1];

struct tx { u32 base; };
#define TX ((struct tx *)0x807F00)

static void put32(u8 *b, u32 v) { b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }
static u32 be16p(const u8 *p) { return ((u32)p[0] << 8) | p[1]; }
static u32 be32p(const u8 *p) { return ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static inline u32 lr_aux(u32 a) { u32 v; __asm__ volatile("lr %0,[%1]" : "=r"(v) : "r"(a)); return v; }
static inline void sr_aux(u32 a, u32 v) { __asm__ volatile("sr %0,[%1]" :: "r"(v), "r"(a) : "memory"); }
#define CLRI(st) do { u32 _s; __asm__ volatile("clri %0" : "=r"(_s) :: "memory"); st = _s; } while (0)
#define SETI(st) do { u32 _s = st; __asm__ volatile("seti %0" :: "r"(_s) : "memory"); } while (0)

static inline void delay(u32 n) {
  if (!n) return;
  __asm__ volatile("mov lp_count,%0\n\tlp 1f\n\tnop_s\n1:" :: "r"(n) : "lp_count", "memory");
}

// 2: returns "SGZ1".
int hello_cmd(u32 len, const u8 *p, struct resp *r) {
  (void)len; (void)p;
  r->buf[0] = 'S'; r->buf[1] = 'G'; r->buf[2] = 'Z'; r->buf[3] = '1';
  r->len = 4;
  return 3;
}

/* --- receive ---------------------------------------------------------------- */

// The full buffer: point the FIFO at the other one first, then slice.
static void take(struct rx *s) {
  u32 n = FIFO_RAM;                          // the bytes in flight go to the next buffer
  FIFO_BASE = s->oth - 0x800000; FIFO_CTL |= 4;
  if (n > s->maxl) s->maxl = n;
  if (n > BUF_ROOM) { s->overruns++; n = BUF_ROOM; }
  s->bufs++;
  ook_slice(&s->sl, &s->ring, (const s16 *)s->cur, n >> 2);
  u32 x = s->cur; s->cur = s->oth; s->oth = x;
}

// IRQ 42 (from isr42, subghz_hdr.S, which saves the registers).
void rx_isr(void) {
  u32 f = FIFO_STAT;
  if (f & (FIFO_FULL | FIFO_OVF)) {
    struct rx *s = ST;
    take(s);
    FIFO_FLAG = FIFO_FULL | FIFO_OVF;        // after the restart, so they don't come straight back
    if (FIFO_RAM > s->isr_max) s->isr_max = FIFO_RAM;  // bytes into the next buffer when done
  }
  f &= ~(FIFO_FULL | FIFO_OVF);
  if (f) {                                   // what the ROM's own handler (0x78C4) does
    FIFO_FLAG = f;
    if (f & (1u << 24)) { *(volatile u32 *)0xF3000C &= ~(1u << 24); EV_PENDING |= 1u << 25; }
    if (f & (1u << 16)) EV_PENDING |= 1u << 23;
  }
}

extern void isr42(void);

static void rx_status(struct resp *r) {
  struct rx *s = ST;
  u32 v[12] = { s->ring.head, s->ring.tail, s->ring.drops, s->ring.runs, s->bufs, s->overruns,
                s->isr_max, s->maxl, s->sl.f8, s->sl.peak, s->sl.ninit, lr_aux(0x25) };
  for (u32 i = 0; i < 12; i++) put32(r->buf + 4 * i, v[i]);
  r->len = 48;
}

// 3: the receiver. Params: op (1), then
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
int rx_cmd(u32 len, const u8 *p, struct resp *r) {
  if (len < 1) return 1;
  struct rx *s = ST;
  volatile u32 st;
  u32 op = p[0];
  CLRI(st);
  if (op == 1 && len >= 4) {
    u32 t = be16p(p + 1);
    if (t < 64 || t + 28 > BUF_ROOM || (t & 3) || p[3] > 16) { SETI(st); return 1; }
    for (u32 i = 0; i < NVEC; i++) VEC[i] = *(volatile u32 *)(4 * i);
    VEC[42] = (u32)isr42;
    u32 *w = (u32 *)s;
    for (u32 i = 0; i < sizeof(struct rx) / 4; i++) w[i] = 0;
    s->cur = BUF_A; s->oth = BUF_B; s->sl.sh = p[3]; s->ring.buf = RING;
    FIFO_BASE = BUF_A - 0x800000; FIFO_CTL |= 4;
    FIFO_SIZE = t;
    FIFO_FLAG = FIFO_FULL | FIFO_OVF;
    sr_aux(0x40B, 42); sr_aux(0x206, 1);     // IRQ_SELECT, IRQ_PRIORITY
    sr_aux(0x25, (u32)VEC);                  // INT_VECTOR_BASE
    FIFO_CPU |= FIFO_FULL;
    s->running = 1;
  } else if (op == 0) {
    FIFO_CPU &= ~FIFO_FULL;
    sr_aux(0x25, 0);
    sr_aux(0x40B, 42); sr_aux(0x206, 0);
    s->running = 0;
  } else if (op == 2 && len >= 5) {
    u32 t = be32p(p + 1);
    if (t - s->ring.tail <= s->ring.head - s->ring.tail) s->ring.tail = t;   // never past the head
  } else {
    SETI(st);
    return 1;
  }
  SETI(st);
  rx_status(r);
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
int fsk_cmd(u32 len, const u8 *p, struct resp *r) {
  if (len < 15) return 1;
  u32 n = be16p(p), k = be16p(p + 2), o = be16p(p + 4);
  s32 step = (s32)be32p(p + 6);
  const volatile u16 *tab = (const volatile u16 *)be32p(p + 10);
  u32 fl = p[14];
  struct tx *t = TX;
  volatile u32 st;
  if (fl & 1) t->base = PLL_FREQ;
  u32 base = t->base, hi = base + (u32)step, lo = base - (u32)step;
  CLRI(st);
  for (u32 i = 0; i < n; i++) {
    u32 v = tab[i];
    PLL_FREQ = (v & 0x8000u) ? hi : lo;
    u32 c = (v & 0x7FFFu) * k;
    delay(c > o ? c - o : 0);
  }
  if (fl & 2) PLL_FREQ = base;
  SETI(st);
  put32(r->buf, base);
  r->len = 4;
  return 3;
}
