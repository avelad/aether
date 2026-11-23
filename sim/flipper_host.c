/* Host-only seams. The decoders, format and strings are the firmware's. */
#include <stdio.h>
#include <stdlib.h>

void *flipper_core_alloc(size_t size)
{
    return calloc(1, size);
}
void furi_crash_impl(const char *message)
{
    fprintf(stderr, "flipper: %s\n", message ? message : "assertion failed");
    abort();
}
