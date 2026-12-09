/* JPEG 2000 to RGB565 over OpenJPEG. The colour handling follows ITU-T
 * T.800 Annex G (the decoder already reverses the RCT/ICT) and, for sYCC,
 * IEC 61966-2-1 Annex G's full-range YCbCr to RGB matrix. */
#include "img_j2k.h"
#include "openjpeg.h"
#include <stdlib.h>
#include <string.h>

/* Largest decoded image accepted, after the resolution reduction. */
#define IMG_J2K_MAX_PIXELS (4096u * 4096u)

static const uint8_t jp2_signature[] = {0, 0, 0, 0x0c, 'j', 'P', ' ', ' ', 0x0d, 0x0a, 0x87, 0x0a};
static const uint8_t j2k_signature[] = {0xff, 0x4f, 0xff, 0x51};

bool img_j2k_detect(const uint8_t *data, size_t size)
{
    return data && ((size >= sizeof jp2_signature && !memcmp(data, jp2_signature, sizeof jp2_signature)) ||
                       (size >= sizeof j2k_signature && !memcmp(data, j2k_signature, sizeof j2k_signature)));
}

typedef struct {
    const uint8_t *data;
    size_t size, at;
} memory_t;

static OPJ_SIZE_T memory_read(void *out, OPJ_SIZE_T size, void *context)
{
    memory_t *m = context;
    size_t left = m->size - m->at;
    if (!left) {
        return (OPJ_SIZE_T)-1;
    }
    if (size > left) {
        size = left;
    }
    memcpy(out, m->data + m->at, size);
    m->at += size;
    return size;
}

static OPJ_OFF_T memory_skip(OPJ_OFF_T count, void *context)
{
    memory_t *m = context;
    if (count < 0 || (size_t)count > m->size - m->at) {
        return -1;
    }
    m->at += (size_t)count;
    return count;
}

static OPJ_BOOL memory_seek(OPJ_OFF_T at, void *context)
{
    memory_t *m = context;
    if (at < 0 || (size_t)at > m->size) {
        return OPJ_FALSE;
    }
    m->at = (size_t)at;
    return OPJ_TRUE;
}

static uint8_t clamp8(int v)
{
    if (v < 0) {
        return 0;
    }
    return v > 255 ? 255 : (uint8_t)v;
}

/* A component sample as 0..255, whatever its precision and signedness. */
static int sample8(const opj_image_comp_t *c, uint32_t x, uint32_t y)
{
    if (x >= c->w) {
        x = c->w - 1;
    }
    if (y >= c->h) {
        y = c->h - 1;
    }
    int v = c->data[(size_t)y * c->w + x];
    if (c->sgnd) {
        v += 1 << (c->prec - 1);
    }
    if (c->prec > 8) {
        v >>= c->prec - 8;
    } else if (c->prec < 8) {
        v <<= 8 - c->prec;
    }
    return clamp8(v);
}

static bool to_rgb565(const opj_image_t *image, uint8_t **pixels, size_t *bytes, uint32_t *width,
    uint32_t *height)
{
    const opj_image_comp_t *c = image->comps;
    const uint32_t w = c[0].w;
    const uint32_t h = c[0].h;
    if (!w || !h || (size_t)w * h > IMG_J2K_MAX_PIXELS || image->numcomps == 0 || image->numcomps > 4 ||
        (image->numcomps == 4 && image->color_space != OPJ_CLRSPC_SRGB)) {
        return false;
    }
    for (unsigned i = 0; i < image->numcomps && i < 3; i++) {
        if (!c[i].data || !c[i].w || !c[i].h || !c[i].dx || !c[i].dy || c[i].prec < 1 || c[i].prec > 31) {
            return false;
        }
    }
    const bool colour = image->numcomps >= 3;
    /* An unspecified space with subsampled chroma is YCbCr in practice. */
    const bool ycc = colour && (image->color_space == OPJ_CLRSPC_SYCC ||
                                   ((image->color_space == OPJ_CLRSPC_UNSPECIFIED ||
                                        image->color_space == OPJ_CLRSPC_UNKNOWN) &&
                                       (c[1].dx > c[0].dx || c[1].dy > c[0].dy)));
    const size_t size = (size_t)w * h * 2;
    uint16_t *out = malloc(size);
    if (!out) {
        return false;
    }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            int r;
            int g;
            int b;
            r = g = b = sample8(&c[0], x, y);
            if (colour) {
                const int u = sample8(&c[1], x * c[0].dx / c[1].dx, y * c[0].dy / c[1].dy);
                const int v = sample8(&c[2], x * c[0].dx / c[2].dx, y * c[0].dy / c[2].dy);
                if (ycc) {
                    /* Fixed point, 16 fractional bits: 1.402, 0.344136, 0.714136, 1.772. */
                    const int cb = u - 128;
                    const int cr = v - 128;
                    r = clamp8(r + ((91881 * cr + 32768) >> 16));
                    g = clamp8(g - ((22554 * cb + 46802 * cr + 32768) >> 16));
                    b = clamp8(b + ((116130 * cb + 32768) >> 16));
                } else {
                    g = u;
                    b = v;
                }
            }
            out[(size_t)y * w + x] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
        }
    }
    *pixels = (uint8_t *)out;
    *bytes = size;
    *width = w;
    *height = h;
    return true;
}

static void quiet(const char *message, void *context)
{
    (void)message;
    (void)context;
}

bool img_j2k_decode_rgb565(const uint8_t *data, size_t size, uint32_t min_width, uint32_t min_height,
    uint8_t **pixels, size_t *bytes, uint32_t *width, uint32_t *height)
{
    if (!img_j2k_detect(data, size) || !pixels || !bytes || !width || !height) {
        return false;
    }
    *pixels = NULL;
    *bytes = 0;
    memory_t memory = {.data = data, .size = size};
    opj_codec_t *codec = opj_create_decompress(data[0] == 0xff ? OPJ_CODEC_J2K : OPJ_CODEC_JP2);
    opj_stream_t *stream = opj_stream_create(OPJ_J2K_STREAM_CHUNK_SIZE, OPJ_TRUE);
    opj_image_t *image = NULL;
    opj_dparameters_t parameters;
    opj_set_default_decoder_parameters(&parameters);
    bool ok = codec && stream;
    if (ok) {
        opj_set_error_handler(codec, quiet, NULL);
        opj_set_warning_handler(codec, quiet, NULL);
        opj_set_info_handler(codec, quiet, NULL);
        opj_stream_set_user_data(stream, &memory, NULL);
        opj_stream_set_user_data_length(stream, size);
        opj_stream_set_read_function(stream, memory_read);
        opj_stream_set_skip_function(stream, memory_skip);
        opj_stream_set_seek_function(stream, memory_seek);
        ok = opj_setup_decoder(codec, &parameters) && opj_read_header(stream, codec, &image) && image &&
             image->x1 > image->x0 && image->y1 > image->y0;
    }
    if (ok) {
        /* Each skipped level halves both dimensions (T.800 B.5). The decoder
         * refuses a factor at or above the coded number of resolutions. */
        opj_codestream_info_v2_t *info = opj_get_cstr_info(codec);
        unsigned levels = info && info->m_default_tile_info.tccp_info ?
                              info->m_default_tile_info.tccp_info[0].numresolutions :
                              1;
        opj_destroy_cstr_info(&info);
        const uint32_t w = image->x1 - image->x0;
        const uint32_t h = image->y1 - image->y0;
        unsigned reduce = 0;
        while (reduce + 1 < levels && reduce < 31 && ((w + (2u << reduce) - 1) >> (reduce + 1)) >= min_width &&
               ((h + (2u << reduce) - 1) >> (reduce + 1)) >= min_height) {
            reduce++;
        }
        ok = (!reduce || opj_set_decoded_resolution_factor(codec, reduce)) &&
             opj_decode(codec, stream, image) && opj_end_decompress(codec, stream) &&
             to_rgb565(image, pixels, bytes, width, height);
    }
    opj_image_destroy(image);
    opj_stream_destroy(stream);
    opj_destroy_codec(codec);
    return ok;
}
