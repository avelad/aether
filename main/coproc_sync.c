/* Keeping the co-processor's firmware in step with the P4's, without asking.
 *
 * THE CARD ROUTE IS NOT A ROUTE FOR A DEVICE IN SOMEBODY'S HAND. coproc/README
 * documents an update as: eject the card, copy aether-coproc.bin onto it from a
 * laptop, put it back, open Settings > Co-processor, press Install. That is
 * fine for the person writing the co-processor firmware and it is not an update
 * mechanism -- it means a P4 release can never carry a matching C6 release, and
 * a device in the field runs whatever pair of versions it happens to have.
 *
 * So the image ships INSIDE the P4 application (EMBED_FILES in main's
 * CMakeLists), and this compares the version it carries with the version the
 * co-processor reports. They agree on almost every boot and this costs one
 * request; when they do not, the P4 pushes the image over the link it already
 * has and power-cycles the far chip into it.
 *
 * WHY THE IMAGE'S OWN HEADER AND NOT A CONSTANT. esp_app_desc_t is written into
 * the binary by the C6's build, so the string this compares against is the
 * string that build produced. A #define would be a second place to remember to
 * change, which is a place to forget.
 *
 * ON A WORKER, AND IT BORROWS THE LINK. The push is a megabyte of flash writes
 * on the far side; the LVGL task cannot wait for it, and svc_scan may already
 * own the bus. Both are the same problems Settings' co-processor screen solved,
 * and this uses the same two answers.
 */
#include "coproc_sync.h"

#include <string.h>

#include "coproc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "svc_scan.h"

static const char *TAG = "coproc_sync";

/* The blob EMBED_FILES linked in. The names are the ones the build generates
 * from the file name, and there is nothing else in the file. */
extern const uint8_t coproc_image_start[] asm("_binary_coproc_image_bin_start");
extern const uint8_t coproc_image_end[]   asm("_binary_coproc_image_bin_end");

#define BORROW_MS 3000

static void on_progress(int pct)
{
    /* Every ten, because this runs for a minute or two and a line per percent
     * is a log nobody can read past. */
    static int last = -1;
    if (pct / 10 == last) return;
    last = pct / 10;
    ESP_LOGI(TAG, "pushing the image: %d%%", pct);
}

static void sync_task(void *arg)
{
    (void)arg;

    const size_t len = (size_t)(coproc_image_end - coproc_image_start);
    char ours[64] = {0};
    if (!coproc_image_version(coproc_image_start, len, ours, sizeof ours)) {
        ESP_LOGE(TAG, "the image built into this app is not an application image");
        goto done;
    }

    bool borrowed = svc_scan_link_borrow(BORROW_MS);
    if (!borrowed) {
        /* Not a failure worth a retry loop: the receiver is busy, the versions
         * will still disagree at the next boot, and a co-processor running the
         * previous firmware is a working co-processor. */
        ESP_LOGW(TAG, "the receiver would not lend the link; leaving it alone");
        goto done;
    }
    if (!coproc_is_up() && !coproc_start()) {
        ESP_LOGW(TAG, "no co-processor to sync with");
        goto give_back;
    }

    char theirs[64] = {0};
    if (!coproc_version(theirs, sizeof theirs)) {
        ESP_LOGW(TAG, "the co-processor will not say what it is running");
        goto give_back;
    }

    /* THE HASH IF IT CAN, THE VERSION IF IT CANNOT.
     *
     * app_elf_sha256 changes with every build, which is what makes this usable
     * while the co-processor firmware is being written: a version string is a
     * git describe, so two different builds of one dirty tree answer the same
     * thing and the update this exists to perform would never fire.
     *
     * A co-processor older than RID_LINK_REQ_APP_SHA cannot answer it. That is
     * exactly the co-processor that most needs replacing, so the fallback is
     * the version string -- coarser, but enough to get one new image across,
     * after which the exact check works. */
    uint8_t ours_sha[32], theirs_sha[32];
    const bool exact = coproc_image_elf_sha(coproc_image_start, len, ours_sha)
                       && coproc_app_sha(theirs_sha);

    const bool same = exact
        ? memcmp(ours_sha, theirs_sha, sizeof ours_sha) == 0
        /* PREFIX, NOT EQUALITY: the version reply carries the slot it booted
         * from ("...@ota_0"), which says where it is running rather than what. */
        : strncmp(theirs, ours, strlen(ours)) == 0;

    if (same) {
        /* WHICH COMPARISON, not just the answer. A silent fall back to the
         * version string is a check that will stop firing the next time the
         * co-processor is rebuilt without a commit, and "nothing to do" reads
         * identically either way. */
        ESP_LOGI(TAG, "co-processor is on %s; nothing to do (%s)", theirs,
                 exact ? "image hash" : "version only");
        goto give_back;
    }

    ESP_LOGW(TAG, "co-processor runs %s, this app carries %s (%s) -- updating",
             theirs, ours, exact ? "by image hash" : "by version");
    if (!coproc_update_image(coproc_image_start, len, on_progress)) {
        ESP_LOGE(TAG, "the update did not take; the co-processor keeps %s", theirs);
        goto give_back;
    }

    /* It has accepted the image and marked the other slot; only a boot makes it
     * the running one. The borrow is held across the power cycle so nothing
     * else touches the bus while the far chip is away. */
    coproc_stop();
    if (coproc_start() && coproc_version(theirs, sizeof theirs))
        ESP_LOGW(TAG, "co-processor now runs %s", theirs);
    else
        ESP_LOGE(TAG, "the co-processor did not come back from the update");

give_back:
    svc_scan_link_return();
    /* And put the bus down if nobody wanted it in the first place. Every radio
     * toggle can be off at boot -- then this task is the only thing that ever
     * asked for the co-processor, and leaving it powered would be this check
     * costing a running chip. */
    if (!svc_scan_running()) coproc_stop();
done:
    vTaskDelete(NULL);
}

void coproc_sync_start(void)
{
    /* 6 KB: the push itself holds one 240-byte chunk and a SHA-256 context, and
     * the depth here is coproc_update_image -> request -> pump. */
    xTaskCreate(sync_task, "coproc_sync", 6144, NULL, 4, NULL);
}
