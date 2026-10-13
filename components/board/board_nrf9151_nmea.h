/*
 * board_nrf9151_nmea — the NMEA sentences in the AIR nRF9151's AT stream.
 *
 * The AIR's GNSS has no UART of its own. It is the nRF9151 running LILYGO's
 * build of Nordic's Serial Modem, so its NMEA shares one UART with AT replies
 * and every other unsolicited notification. LILYGO's published fork
 * (Xinyuan-LilyGO/T-Display-K230-nRF9151, serial_modem_k230/patches/0001)
 * writes each sentence as
 *
 *     urc_send_to(gnss_pipe, "\r\n#XGNSSNMEA: %.*s\r\n", len, nmea_str);
 *
 * and svc_gnss's parser only takes lines that begin with '$'. This filter
 * passes whole NMEA lines on and drops everything else. A sentence sent bare
 * also passes, since its line already begins with '$'.
 *
 * Pure C with no ESP-IDF, so test/host can feed it the wire format directly.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One line of the modem's output. The 12-byte URC prefix plus the longest
 * NMEA sentence (82 characters with its terminator) fits with room to spare;
 * svc_gnss's parser uses the same length. */
#define BOARD_NRF9151_NMEA_LINE_MAX 128

typedef struct {
    char   line[BOARD_NRF9151_NMEA_LINE_MAX];
    size_t len;
    bool   overlong;   /* this line outgrew line[]: drop all of it */
} board_nrf9151_nmea_t;

/* Forget any partial line. Call whenever something else has taken bytes from
 * the UART (an AT command reads up to its OK) or the modem has restarted, so
 * the tail of a cut sentence is not glued to the start of the next. */
void board_nrf9151_nmea_reset(board_nrf9151_nmea_t *f);

/* Feed `n` raw bytes. Writes each NMEA sentence they complete to `out` as
 * "<sentence>\n" and returns the bytes written, never more than `cap`; a
 * sentence that would not fit is dropped whole. The output never exceeds the
 * input plus one buffered line (BOARD_NRF9151_NMEA_LINE_MAX - 1 bytes), so a
 * caller feeding at most cap - BOARD_NRF9151_NMEA_LINE_MAX bytes drops none. */
size_t board_nrf9151_nmea_feed(board_nrf9151_nmea_t *f, const char *in,
                               size_t n, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
