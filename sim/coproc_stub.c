/*
 * coproc, on a machine with no co-processor.
 *
 * The link is SDIO to another chip, so the host has nothing to stand in for it
 * the way it stands in for the camera or the network. What Settings › Co-
 * processor needs from this component is not the transport, though: it is a
 * sequence of states -- connecting, a version, a transfer with a percentage,
 * and a slot that changes when the transfer took. All of those are reproducible
 * here, and they are the part of the screen a person sees.
 *
 * What this CANNOT check is the thing that actually broke on hardware twice:
 * frame sizes, alignment and who acknowledges what. That is measured on the
 * board, and the register side-channel exists because it has to be.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <stdlib.h>

#include "coproc.h"

static bool s_up;

/* AETHER_SIM_COPROC=foreign stands in for a V1 whose C6 still runs LILYGO's
 * ESP-AT slave: the link comes up and nothing on it answers. */
static bool foreign(void)
{
    const char *v = getenv("AETHER_SIM_COPROC");
    return v && strcmp(v, "foreign") == 0;
}

coproc_fw_t coproc_identify(char *hint, size_t cap)
{
    if (hint && cap) {
        snprintf(hint, cap, "%s", foreign() ? "ready" : "");
    }
    if (!s_up) {
        return COPROC_FW_UNKNOWN;
    }
    return foreign() ? COPROC_FW_FOREIGN : COPROC_FW_OURS;
}

bool coproc_foreign(void)
{
    return s_up && foreign();
}
static int s_slot = 0;

bool coproc_start(void)
{
    /* Short of the ~1.6 s the real power cycle takes: long enough that the
     * "connecting" state is a state a screenshot can catch, short enough that
     * --shot does not spend its frame budget waiting. */
    usleep(300 * 1000);
    s_up = true;
    return true;
}

void coproc_stop(void)
{
    s_up = false;
}

bool coproc_is_up(void)
{
    return s_up;
}

bool coproc_version(char *out, size_t cap)
{
    if (!s_up || out == NULL || cap == 0 || foreign()) {
        return false;
    }
    snprintf(out, cap, "sim-1a2b3c@ota_%d", s_slot);
    return true;
}

void coproc_report(void)
{
}

bool coproc_update(const char *path, void (*progress)(int pct))
{
    if (!s_up) {
        return false;
    }

    /* Read from the card like the real one, so a missing file fails here
     * rather than being papered over -- that is a state the screen draws. */
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    fclose(f);

    /* PACED LIKE A TRANSFER, NOT LIKE A LOOP. This ran the whole hundred per
     * cent in half a second, under a comment about not spending --shot's frame
     * budget -- which made every state between "start" and "done" impossible
     * to photograph, and the install curtain is a screen whose whole content
     * is those states. The real thing writes about a megabyte over SDIO in
     * chunks and takes minutes; four seconds is the smallest number that is
     * still a sequence a person (or a screenshot) can see happening. */
    for (int pct = 0; pct <= 100; pct += 4) {
        if (progress) {
            progress(pct);
        }
        usleep(150 * 1000);
    }

    /* The slot flips, because that is what tells the screen the image booted
     * rather than merely arriving. */
    s_slot ^= 1;
    return true;
}

/* The rest of the update API os_update calls. The image the simulator
 * "carries" is none (os_update_init is never given one), so the boot sync has
 * nothing to push; these answer for the Updates app's co-processor line. */
bool coproc_update_image(const uint8_t *img, size_t len, void (*progress)(int pct))
{
    (void)img;
    (void)len;
    if (!s_up) {
        return false;
    }
    for (int pct = 0; pct <= 100; pct += 4) {
        if (progress) {
            progress(pct);
        }
        usleep(150 * 1000);
    }
    s_slot ^= 1;
    return true;
}

bool coproc_image_version(const uint8_t *img, size_t len, char *out, size_t cap)
{
    (void)img;
    (void)len;
    (void)out;
    (void)cap;
    return false;
}

bool coproc_image_elf_sha(const uint8_t *img, size_t len, uint8_t out[32])
{
    (void)img;
    (void)len;
    (void)out;
    return false;
}

/* A far chip too old to report its hash -- the case the app must not call
 * "different" on a guess. */
bool coproc_app_sha(uint8_t out[32])
{
    (void)out;
    return false;
}
