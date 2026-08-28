/* The P4's half of the co-processor link.
 *
 * The other half is `coproc/firmware`, and the protocol between them is
 * `rid_link` — one component, included by both, so a frame is built and
 * checked identically at each end.
 *
 * WHY THE UPDATE PATH EXISTS BEFORE THE RADIO. The P4 cannot put the
 * co-processor into download mode: only EN and WakeUp reach it and neither is
 * the GPIO9 boot strap. After the single manual flash documented in
 * coproc/README.md, `coproc_update()` is the ONLY way that firmware ever
 * changes again — including while it is being written. Building the sniffer
 * first would have made every iteration of it cost a USB-TTL adapter and two
 * button presses.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Power-cycles the co-processor, brings the SDIO link up and waits for it to
 * answer. False leaves nothing running.
 *
 * The power cycle is not optional: esp-hosted or our own firmware, whatever
 * was on the other side was mid-conversation with somebody, and the link has
 * no way to ask it to start again. */
bool coproc_start(void);
void coproc_stop(void);

bool coproc_is_up(void);

/* The firmware string the co-processor reports. False if it does not answer. */
bool coproc_version(char *out, size_t cap);

/* Logs how far the co-processor's firmware got, read from registers rather
 * than from the packet path -- it has no console, because its SDIO slave holds
 * UART0's pins. */
void coproc_report(void);

/* Where Settings looks for an image, and what coproc/README.md tells a person
 * to copy onto the card. One definition so the two cannot drift. */
#define COPROC_IMAGE_PATH "/sdcard/aether-coproc.bin"

/* Push an image at `path` into the co-processor's inactive slot and tell it to
 * boot that next. `progress` is called with 0..100 and may be NULL.
 *
 * The co-processor verifies a SHA-256 of the whole image before accepting it,
 * and confirms itself only once its own link is up — so a bad image is undone
 * by its bootloader rather than needing a screwdriver. This call returns after
 * the co-processor has accepted the image, not after it has booted it. */
bool coproc_update(const char *path, void (*progress)(int pct));

#ifdef __cplusplus
}
#endif
