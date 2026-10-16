/*
 * os_text — UTF-8 index arithmetic.
 *
 * LVGL reports a text selection as *character* indices, while C string
 * operations need *byte* offsets. Our text is UTF-8 and the custom font exists
 * precisely for á é í ó ú ñ ü ç ß, so treating one as the other slices a
 * multi-byte character in half and corrupts the file — and only for people who
 * type accents, which is five of our six languages.
 *
 * LVGL's own converters live in lv_text_private.h. Rather than reach into a
 * private header, this is ours: pure C, no LVGL, host-tested.
 *
 * Character indices are counted in code points. Out-of-range indices clamp
 * rather than run off the end; a NULL string behaves like an empty one.
 */
#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Number of characters (not bytes) in s. */
uint32_t os_text_char_count(const char *s);

/* Byte offset where character `index` begins. Clamps to strlen(s). */
size_t os_text_byte_offset(const char *s, uint32_t index);

/* Copy characters [from, to) into out as a NUL-terminated string. Returns the
 * bytes written, excluding the terminator. An inverted or empty range yields
 * "". Truncates on a short buffer, never mid-character. */
size_t os_text_slice(const char *s, uint32_t from, uint32_t to, char *out, size_t n);

/* Remove characters [from, to) from s in place. Returns the new byte length. */
size_t os_text_remove(char *s, uint32_t from, uint32_t to);

/* Sentence casing for text typed at a character-indexed cursor. Start of text,
 * a line break, or .!? followed by whitespace starts a sentence. Quotes,
 * brackets and Spanish opening punctuation may precede the first letter.
 * This is a typing heuristic, not an abbreviation or grammar dictionary. */
bool os_text_sentence_start(const char *s, uint32_t cursor);

/* Uppercase one typed letter from the keyboard's Latin repertoire. Returns
 * false for punctuation, emoji, multiple characters and unsupported letters.
 * out needs five bytes (one UTF-8 code point and NUL). */
bool os_text_upper_letter(const char *s, char out[5]);

/* Turn a name the filesystem holds into one a person can read.
 *
 * Two jobs, both of which exist because a card is written elsewhere and read
 * here, and neither of which may touch the bytes used to open a file.
 *
 * It joins a base letter and the combining accent that follows it into the
 * single character they mean: "o" + U+0301 becomes "ó".
 *
 * macOS writes filenames decomposed, so names copied to the card arrive that
 * way, and a lone combining accent has no glyph in any font -- the card's
 * folders read "Po□cimas". Adding the mark to the font would not help: LVGL
 * places glyphs side by side, so the best it could draw is an accent standing
 * next to its vowel rather than on it.
 *
 * Not a Unicode normaliser. The base-plus-mark pairs with a precomposed form in
 * the Latin blocks, which is every accent the six languages this OS speaks can
 * produce; anything else passes through unchanged.
 *
 * And it drops control characters, which no font draws. One card in testing
 * held "Po\x7Fcimas" -- whatever copied the folders had replaced every accent
 * with DEL, so the letter was already lost before the device saw it and the
 * only choice left was between "Pocimas" and a row of boxes. NUL-terminates, truncates on
 * a short buffer but never mid-character, and returns the bytes written. */
size_t os_text_label(const char *in, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
