/*
 * os_filesvc — the microSD as files, over the USB serial port
 * (docs/FILE-SERVICE.md).
 *
 * A computer lists, reads, writes, renames and deletes anything on the card,
 * one framed request at a time, on the same line the console logs go out on.
 * The web store installs apps with it, and any tool can use it for the rest
 * of the card. Nothing but HELLO works until the person allows it on the
 * device, and access ends when the device locks or after ten minutes with no
 * request.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Starts listening on the console's serial port. Call once, after the shell
 * is up (os_core_start): access is asked on the screen. */
void os_filesvc_start(void);

#ifdef __cplusplus
}
#endif
