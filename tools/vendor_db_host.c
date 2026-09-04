/* The device's own table builder, driven from a host.
 *
 * NOT A SECOND IMPLEMENTATION -- that is the entire point. There used to be a
 * Python tool that parsed the same two registries and wrote the same format,
 * and keeping two parsers honest about IEEE's quoting rules is a job nobody
 * signed up for. It compiles components/vendor_db/vendor_build.c, which is the
 * file the firmware runs, so a table built here and a table the device
 * downloads for itself are the same bytes by construction rather than by
 * agreement.
 *
 * It exists for the simulator, which has the scanners and the screens but no
 * network stack to fetch four megabytes with. tools/build-vendor-db.sh does the
 * downloading; this does the building.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vendor_build.h"

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s oui|company <input> <output.vdb>\n", argv[0]);
        return 2;
    }
    const bool company = (strcmp(argv[1], "company") == 0);
    const vendor_build_kind_t kind = company ? VENDOR_BUILD_COMPANY : VENDOR_BUILD_OUI;

    FILE *in = fopen(argv[2], "rb");
    if (!in) { perror(argv[2]); return 1; }

    /* The same bounds the firmware uses (svc_vendor.c), so "it fits here" and
     * "it fits there" are the same statement. */
    vendor_build_t *b = vendor_build_begin(kind,
                                           company ? 16000u : 70000u,
                                           company ? 384u * 1024u : 1536u * 1024u,
                                           NULL, NULL);
    if (!b) { fprintf(stderr, "out of memory\n"); fclose(in); return 1; }

    unsigned char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) vendor_build_feed(b, buf, n);
    fclose(in);
    vendor_build_end(b);

    const uint32_t count = vendor_build_count(b);
    if (count == 0) {
        /* The upstream format moved. An empty table installed over a good one
         * is the update making things worse, so this is fatal here too. */
        fprintf(stderr, "  %s: nothing parsed -- the upstream format moved\n", argv[2]);
        vendor_build_free(b);
        return 1;
    }

    const size_t size = vendor_build_size(b);
    unsigned char *img = malloc(size);
    const size_t wrote = img ? vendor_build_finish(b, img, size) : 0;
    int rc = 1;
    if (wrote) {
        FILE *out = fopen(argv[3], "wb");
        if (out) {
            rc = (fwrite(img, 1, wrote, out) == wrote) ? 0 : 1;
            fclose(out);
        } else {
            perror(argv[3]);
        }
    }
    printf("  %-22s %6u entries, %u refused, %.0f KB\n",
           argv[3], (unsigned)count, (unsigned)vendor_build_skipped(b), wrote / 1024.0);
    free(img);
    vendor_build_free(b);
    return rc;
}
