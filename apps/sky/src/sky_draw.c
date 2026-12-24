#include "sky_draw.h"

#include <math.h>

#define PI 3.14159265f

static float clamp01(float x)
{
    if (x < 0) {
        return 0;
    }
    return x > 1 ? 1 : x;
}

uint32_t sky_mix(uint32_t a, uint32_t b, float t)
{
    uint32_t out = 0;
    for (int s = 0; s < 24; s += 8) {
        const float x = (float)((a >> s) & 0xff);
        const float y = (float)((b >> s) & 0xff);
        out |= (uint32_t)(x + (y - x) * clamp01(t) + 0.5f) << s;
    }
    return out;
}

uint32_t sky_colour(float alt)
{
    static const struct {
        float alt;
        uint32_t c;
    } AT[] = {{-90, 0x0a0f22}, {-18, 0x0c1329}, {-12, 0x152149}, {-6, 0x2c3f7a}, {-2, 0x8a5f7c}, {0, 0xd98350},
        {6, 0xc9a36a}, {12, 0x4d86bd}, {90, 0x3b78b8}};
    for (unsigned i = 1; i < sizeof AT / sizeof AT[0]; i++) {
        if (alt <= AT[i].alt) {
            return sky_mix(AT[i - 1].c, AT[i].c, (alt - AT[i - 1].alt) / (AT[i].alt - AT[i - 1].alt));
        }
    }
    return 0x3b78b8;
}

static uint16_t pack(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f));
}

static uint32_t unpack(uint16_t v)
{
    const uint32_t r = v >> 11;
    const uint32_t g = (v >> 5) & 0x3f;
    const uint32_t b = v & 0x1f;
    return ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}

void sky_dot(const sky_pic_t *p, int x, int y, uint32_t c, float cover)
{
    if (x < 0 || y < 0 || x >= p->w || y >= p->h || cover <= 0.004f) {
        return;
    }
    uint16_t *px = &p->px[y * p->w + x];
    *px = cover >= 0.996f ? pack(c) : pack(sky_mix(unpack(*px), c, cover));
}

void sky_fill(const sky_pic_t *p, int x, int y, int w, int h, uint32_t c, float cover)
{
    for (int j = y; j < y + h; j++) {
        for (int i = x; i < x + w; i++) {
            sky_dot(p, i, j, c, cover);
        }
    }
}

/* How much of the pixel at distance d from the centre a disc of radius r fills. */
static float edge(float r, float d)
{
    return clamp01(r - d + 0.5f);
}

typedef struct {
    int x0, y0, x1, y1;
} area_t;

static area_t around(const sky_pic_t *p, float x0, float y0, float x1, float y1, float r)
{
    area_t a = {(int)floorf((x0 < x1 ? x0 : x1) - r - 1), (int)floorf((y0 < y1 ? y0 : y1) - r - 1),
        (int)((x0 > x1 ? x0 : x1) + r + 2), (int)((y0 > y1 ? y0 : y1) + r + 2)};
    a.x0 = a.x0 < 0 ? 0 : a.x0;
    a.y0 = a.y0 < 0 ? 0 : a.y0;
    a.x1 = a.x1 >= p->w ? p->w - 1 : a.x1;
    a.y1 = a.y1 >= p->h ? p->h - 1 : a.y1;
    return a;
}

void sky_disc(const sky_pic_t *p, float x, float y, float r, uint32_t c, float cover)
{
    const area_t a = around(p, x, y, x, y, r);
    for (int j = a.y0; j <= a.y1; j++) {
        for (int i = a.x0; i <= a.x1; i++) {
            const float dx = (float)i - x;
            const float dy = (float)j - y;
            const float d2 = dx * dx + dy * dy;
            if (d2 < (r + 1) * (r + 1)) {
                sky_dot(p, i, j, c, cover * edge(r, sqrtf(d2)));
            }
        }
    }
}

void sky_ring(const sky_pic_t *p, float x, float y, float r, float width, float dash, uint32_t c, float cover)
{
    const float in = r - width / 2;
    const float out = r + width / 2;
    const area_t a = around(p, x, y, x, y, out);
    for (int j = a.y0; j <= a.y1; j++) {
        for (int i = a.x0; i <= a.x1; i++) {
            const float dx = (float)i - x;
            const float dy = (float)j - y;
            const float d = sqrtf(dx * dx + dy * dy);
            if (d > out + 1 || d < in - 1) {
                continue;
            }
            if (dash > 0 && fmodf((atan2f(dy, dx) + PI) * r, dash * 2) > dash) {
                continue;
            }
            sky_dot(p, i, j, c, cover * (edge(out, d) - (in > 0 ? edge(in, d) : 0)));
        }
    }
}

void sky_line(const sky_pic_t *p, float x0, float y0, float x1, float y1, float width, uint32_t c, float cover)
{
    const float vx = x1 - x0;
    const float vy = y1 - y0;
    const float len2 = vx * vx + vy * vy;
    const area_t a = around(p, x0, y0, x1, y1, width / 2);
    for (int j = a.y0; j <= a.y1; j++) {
        for (int i = a.x0; i <= a.x1; i++) {
            const float px = (float)i - x0;
            const float py = (float)j - y0;
            const float t = len2 > 0 ? clamp01((px * vx + py * vy) / len2) : 0;
            const float dx = px - t * vx;
            const float dy = py - t * vy;
            sky_dot(p, i, j, c, cover * edge(width / 2, sqrtf(dx * dx + dy * dy)));
        }
    }
}

void sky_round(const sky_pic_t *p, float r, uint32_t behind)
{
    const int n = (int)(r + 0.999f);
    for (int j = 0; j < n; j++) {
        for (int i = 0; i < n; i++) {
            const float dx = r - (float)i - 0.5f;
            const float dy = r - (float)j - 0.5f;
            const float a = 1 - edge(r, sqrtf(dx * dx + dy * dy));
            sky_dot(p, i, j, behind, a);
            sky_dot(p, p->w - 1 - i, j, behind, a);
            sky_dot(p, i, p->h - 1 - j, behind, a);
            sky_dot(p, p->w - 1 - i, p->h - 1 - j, behind, a);
        }
    }
}

/* The seas and the brightest craters of the near side, north up: centre and
 * radius in radii of the moon, and how much each darkens or lightens. */
static const struct {
    float x, y, r, shade;
} FACE[] = {
    {-.28f, -.34f, .40f, .55f}, {-.40f, .10f, .34f, .50f}, {.16f, -.40f, .28f, .50f}, {.36f, -.16f, .24f, .55f},
    {.40f, .14f, .20f, .50f}, {.66f, -.24f, .13f, .55f}, {-.06f, -.16f, .20f, .35f}, {-.24f, .44f, .22f, .45f},
    {-.10f, .70f, .06f, -.8f}, {-.28f, -.10f, .05f, -.8f}, {-.52f, -.20f, .04f, -.7f},
};

static uint32_t face(float x, float y)
{
    float dark = 0;
    float light = 0;
    for (unsigned i = 0; i < sizeof FACE / sizeof FACE[0]; i++) {
        const float dx = x - FACE[i].x;
        const float dy = y - FACE[i].y;
        const float in = clamp01((FACE[i].r - sqrtf(dx * dx + dy * dy)) / (FACE[i].r * 0.35f));
        if (FACE[i].shade > 0) {
            dark = in * FACE[i].shade > dark ? in * FACE[i].shade : dark;
        } else {
            light = in * -FACE[i].shade > light ? in * -FACE[i].shade : light;
        }
    }
    return sky_mix(sky_mix(0xe9e6dc, 0x8d8c88, dark), 0xfffdf4, light);
}

void sky_moon(const sky_pic_t *p, float x, float y, float r, float elong, bool south)
{
    const area_t a = around(p, x, y, x, y, r);
    const float k = cosf(elong * PI / 180);
    const bool waxing = elong < 180;
    for (int j = a.y0; j <= a.y1; j++) {
        for (int i = a.x0; i <= a.x1; i++) {
            float dx = (float)i - x;
            float dy = (float)j - y;
            const float d = sqrtf(dx * dx + dy * dy);
            if (d > r + 1) {
                continue;
            }
            if (south) {
                dx = -dx;
                dy = -dy;
            }
            const float h2 = r * r - dy * dy;
            const float half = h2 > 0 ? sqrtf(h2) : 0;
            const float lit = clamp01((waxing ? dx - k * half : -dx - k * half) + 0.5f);
            const uint32_t light = r > 40 ? face(dx / r, dy / r) : 0xe9e6dc;
            sky_dot(p, i, j, sky_mix(0x1b212b, light, lit), edge(r, d));
        }
    }
}

static uint32_t band(float v)
{
    static const struct {
        float from, to;
        uint32_t c;
    } BANDS[] = {{-.62f, -.48f, 0xc99b6d}, {-.34f, -.12f, 0xa96d47}, {.12f, .36f, 0xb87b52}, {.52f, .64f, 0xcda37a}};
    for (unsigned i = 0; i < sizeof BANDS / sizeof BANDS[0]; i++) {
        if (v > BANDS[i].from && v < BANDS[i].to) {
            return BANDS[i].c;
        }
    }
    return 0xecd3ab;
}

void sky_planet(const sky_pic_t *p, float x, float y, float r, int i)
{
    static const uint32_t C[] = {0xb9b2a8, 0xfff1c9, 0xe0764a, 0xecd3ab, 0xe3c878};
    const area_t a = around(p, x, y, x, y, r);
    const float body = i == 4 ? r * 0.55f : r; /* Saturn leaves room for its rings */
    for (int n = a.y0; n <= a.y1; n++) {
        for (int m = a.x0; m <= a.x1; m++) {
            const float dx = (float)m - x;
            const float dy = (float)n - y;
            const float d = sqrtf(dx * dx + dy * dy);
            const uint32_t c = sky_mix(i == 3 ? band(dy / r) : C[i], 0x000000, 0.45f * clamp01((dx + dy) / (2 * body)));
            sky_dot(p, m, n, c, edge(body, d));
            if (i == 4) { /* in front below, behind above */
                const float ring = sqrtf(dx * dx + dy * dy * 9);
                const bool behind = dy < 0 && d < body;
                if (ring > r * 0.68f && ring < r * 0.98f && !behind) {
                    sky_dot(p, m, n, 0xcbb27a, 0.9f);
                }
            }
        }
    }
    if (i == 3) { /* the Great Red Spot */
        sky_disc(p, x + r * 0.36f, y + r * 0.24f, r * 0.13f, 0xc4553a, 0.9f);
    } else if (i == 2) { /* a polar cap */
        sky_disc(p, x, y - r * 0.86f, r * 0.12f, 0xf4ece4, 0.9f);
    }
}

void sky_icon(const sky_pic_t *p, float x, float y, float s, sky_icon_t i, uint32_t c, float elong)
{
    const float u = s / 24;
    switch (i) {
    case SKY_IC_METEOR:
        sky_disc(p, x + 6 * u, y - 6 * u, 3.4f * u, c, 1);
        for (int k = -1; k <= 1; k++) {
            sky_line(p, x + (2.5f + 1.5f * (float)k) * u, y + (-2.5f + 1.5f * (float)k) * u,
                x + (-8 + 4 * (float)k) * u, y + (8 + 4 * (float)k) * u, 1.8f * u, c, 1);
        }
        break;
    case SKY_IC_SUN:
        sky_disc(p, x, y, 4.6f * u, c, 1);
        for (int k = 0; k < 8; k++) {
            const float a = (float)k * PI / 4;
            sky_line(p, x + cosf(a) * 7.6f * u, y + sinf(a) * 7.6f * u, x + cosf(a) * 10 * u, y + sinf(a) * 10 * u,
                1.8f * u, c, 1);
        }
        break;
    case SKY_IC_ECLIPSE:
        sky_ring(p, x, y, 8 * u, 1.8f * u, 0, c, 1);
        sky_disc(p, x + 2.4f * u, y, 6.4f * u, c, 1);
        break;
    case SKY_IC_MOON: sky_moon(p, x, y, 9 * u, elong, false); break;
    case SKY_IC_SAT: /* two panels, the body between them and its dish */
        for (int k = -1; k <= 1; k += 2) {
            const float d = (float)k * 6.6f * u;
            sky_line(p, x + d - 2.1f * u, y + d - 2.1f * u, x + d + 2.1f * u, y + d + 2.1f * u, 5.2f * u, c, 1);
            sky_line(p, x + d * 0.3f, y + d * 0.3f, x + d, y + d, 1.6f * u, c, 1);
        }
        sky_line(p, x - 2.2f * u, y + 2.2f * u, x + 2.2f * u, y - 2.2f * u, 4.6f * u, c, 1);
        sky_line(p, x - 6 * u, y + 6 * u, x, y, 1.6f * u, c, 1);
        sky_disc(p, x - 6 * u, y + 6 * u, 2 * u, c, 1);
        break;
    }
}
