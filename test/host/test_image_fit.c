/* Independent solid-color coverage vectors. The PPA stub models ESP-IDF
 * 5.5.5 ppa_srm.c's four fractional bits, which the SDL board never exercises. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image_decode.h"
#include "board.h"
#include "driver/ppa.h"
#include "freertos/task.h"

static unsigned hardware_calls;
static bool reject_hardware;
size_t board_ppa_align(void)
{
    return 128;
}
void vTaskDelay(TickType_t ticks)
{
    (void)ticks;
}
void image_bitmap_free(image_bitmap_t *b)
{
    free(b->pixels);
    memset(b, 0, sizeof *b);
}
bool image_decode_png(const void *p, size_t n, image_decode_format_t f, uint32_t bg, image_bitmap_t *b)
{
    (void)p;
    (void)n;
    (void)f;
    (void)bg;
    (void)b;
    return false;
}
bool image_decode_jpeg_progressive(const void *p, size_t n, image_bitmap_t *b)
{
    (void)p;
    (void)n;
    (void)b;
    return false;
}
bool board_jpeg_decode_rgb565(const void *p, size_t n, uint8_t **out, size_t *bytes, uint32_t *w, uint32_t *h)
{
    (void)p;
    (void)n;
    (void)out;
    (void)bytes;
    (void)w;
    (void)h;
    return false;
}
esp_err_t ppa_register_client(const ppa_client_config_t *cfg, ppa_client_handle_t *client)
{
    (void)cfg;
    *client = (void *)1;
    return ESP_OK;
}
esp_err_t ppa_do_scale_rotate_mirror(ppa_client_handle_t client, const ppa_srm_oper_config_t *op)
{
    assert(client);
    hardware_calls++;
    if (reject_hardware) {
        return ESP_FAIL;
    }
    assert((uintptr_t)op->out.buffer % 128 == 0 && op->out.buffer_size % 128 == 0);
    /* The driver's cast truncates the fractional scale before deriving the
     * output block. A successful operation can leave part of the picture blank. */
    unsigned sx = (unsigned)(op->scale_x * 16), sy = (unsigned)(op->scale_y * 16);
    if (!sx || !sy || sx >= 256 || sy >= 256) {
        return ESP_FAIL;
    }
    unsigned w = op->in.block_w * sx / 16, h = op->in.block_h * sy / 16;
    if (w > op->out.pic_w || h > op->out.pic_h) {
        return ESP_FAIL;
    }
    unsigned bpp = op->in.srm_cm == PPA_SRM_COLOR_MODE_RGB565 ? 2 : 4;
    for (unsigned y = 0; y < h; y++) {
        for (unsigned x = 0; x < w; x++) {
            memcpy((uint8_t *)op->out.buffer + ((size_t)y * op->out.pic_w + x) * bpp,
                (const uint8_t *)op->in.buffer + ((size_t)(y * 16 / sy) * op->in.pic_w + x * 16 / sx) * bpp,
                bpp);
        }
    }
    return ESP_OK;
}
static void coverage(
    unsigned sw, unsigned sh, unsigned dw, unsigned dh, image_decode_format_t format, bool hardware)
{
    unsigned bpp = format == IMAGE_DECODE_RGB565 ? 2 : 4;
    uint32_t red = format == IMAGE_DECODE_RGB565 ? 0xf800 : 0xffff0000;
    image_bitmap_t b = {.pixels = malloc((size_t)sw * sh * bpp),
        .width = sw,
        .height = sh,
        .stride = sw * bpp,
        .bytes = (size_t)sw * sh * bpp,
        .format = format};
    assert(b.pixels);
    for (size_t i = 0; i < (size_t)sw * sh; i++) {
        memcpy(b.pixels + i * bpp, &red, bpp);
    }
    unsigned before = hardware_calls;
    assert(image_bitmap_fit(&b, dw, dh, true));
    assert(b.width == dw && b.height == dh && b.stride == dw * bpp && b.bytes == (size_t)dw * dh * bpp);
    for (size_t i = 0; i < (size_t)dw * dh; i++) {
        uint32_t pixel = 0;
        memcpy(&pixel, b.pixels + i * bpp, bpp);
        if (pixel != red) {
            fprintf(stderr, "unpainted pixel %zu: %ux%u -> %ux%u, format %d\n", i, sw, sh, dw, dh, format);
            abort();
        }
    }
    if (hardware) {
        assert(hardware_calls > before);
    }
    image_bitmap_free(&b);
}
int main(void)
{
    for (int f = IMAGE_DECODE_RGB565; f <= IMAGE_DECODE_ARGB8888; f++) {
        coverage(500, 500, 80, 80, f, false);
        coverage(500, 500, 112, 112, f, false);
        coverage(500, 435, 112, 97, f, false);
        coverage(128, 128, 80, 80, f, true);
        coverage(128, 128, 112, 112, f, true);
        coverage(1280, 720, 400, 225, f, true);
        coverage(4096, 2048, 80, 40, f, false);
        reject_hardware = true;
        coverage(128, 128, 80, 80, f, true);
        reject_hardware = false;
    }
    puts("Image fitting: known RGB565/ARGB8888 coverage and PPA fallback passed");
}
