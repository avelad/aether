/*
 * board_nrf9151_nmea — see board_nrf9151_nmea.h for where the format comes
 * from. Built into the AIR image only; test/host compiles it on its own.
 */
#include "board_nrf9151_nmea.h"

#include <string.h>

/* The notification's name, as LILYGO's urc_send_to() format writes it. */
static const char URC[] = "#XGNSSNMEA:";

void board_nrf9151_nmea_reset(board_nrf9151_nmea_t *f)
{
    if (!f) {
        return;
    }
    f->len = 0;
    f->overlong = false;
}

/* The sentence a finished line carries, or NULL if it carries none: AT
 * replies, command echoes, #XGNSS status and #XGNSSPOS all end up here. */
static const char *sentence_of(const char *line, size_t len, size_t *out_len)
{
    const char *s = line;
    size_t n = len;
    if (n >= sizeof URC - 1 && memcmp(s, URC, sizeof URC - 1) == 0) {
        s += sizeof URC - 1;
        n -= sizeof URC - 1;
        while (n > 0 && *s == ' ') {
            s++;
            n--;
        }
    }
    if (n == 0 || *s != '$') {
        return NULL;
    }
    *out_len = n;
    return s;
}

size_t board_nrf9151_nmea_feed(board_nrf9151_nmea_t *f, const char *in, size_t n, char *out, size_t cap)
{
    size_t w = 0;
    if (!f || !in || !out) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        const char c = in[i];
        if (c == '\r') {
            continue;
        }
        if (c != '\n') {
            if (f->len < sizeof f->line - 1) {
                f->line[f->len++] = c;
            } else {
                f->overlong = true;
            }
            continue;
        }
        size_t sl = 0;
        const char *s = f->overlong ? NULL : sentence_of(f->line, f->len, &sl);
        if (s && sl + 1 <= cap - w) {
            memcpy(out + w, s, sl);
            w += sl;
            out[w++] = '\n';
        }
        f->len = 0;
        f->overlong = false;
    }
    return w;
}
