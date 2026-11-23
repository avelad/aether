/* What is still absent, now that the file format itself is real.
 *
 * flipper_format and its stream layer are vendored and built in flipper_core,
 * so `.sub` files read and write for real. What remains missing is the
 * manufacturer KEYSTORE: an AES-encrypted file of Keeloq maker keys this build
 * does not carry and could not ship. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- the keystore, absent on purpose ---------------------------------------
 *
 * Nice FloR-S is a ROLLING code, and it is registered anyway: its feed() needs
 * nothing but the timing stream, so we can recognise the frame and tell the
 * person what they are pointing at. Only the pretty-printed serial number goes
 * through the rainbow table, and only from get_string().
 *
 * These two make that safe rather than merely linkable. The file name is NULL,
 * which the protocol checks before every lookup, so the serial it prints is
 * not meaningful -- the protocol NAME and the raw key are, and those are what
 * the app shows. Decrypting a rolling code would need the manufacturer
 * keystore (an AES file and the storage stack behind it) and would still not
 * let us replay one: the receiver rejects a counter it has already seen. */
const char *subghz_environment_get_nice_flor_s_rainbow_table_file_name(void *environment)
{
    (void)environment;
    return NULL;
}

bool subghz_keystore_raw_get_data(const char *file_name, size_t offset, uint8_t *data, size_t len)
{
    (void)file_name;
    (void)offset;
    (void)data;
    (void)len;
    return false;
}
