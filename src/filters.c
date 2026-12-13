/* Picture filters for the 320x224 arcade picture, all to 4x (1280x896):
   Scale4x / Eagle (pixel-art edge rounding), HD art (Scale2x three times to 8x, then averaged to 4x for
   anti-aliased, rounded edges), CRT scanlines. */
#include "filters.h"
#include <string.h>
#include <stdlib.h>

#define SCALE2X_BODY(T)                                                                                   \
    for (int y = 0; y < h; y++) {                                                                         \
        const T *r0 = src + (size_t)(y > 0 ? y - 1 : 0) * w, *r1 = src + (size_t)y * w,                  \
                *r2 = src + (size_t)(y < h - 1 ? y + 1 : h - 1) * w;                                      \
        T *d0 = dst + (size_t)(2 * y) * 2 * w, *d1 = d0 + 2 * w;                                          \
        for (int x = 0; x < w; x++) {                                                                     \
            T B = r0[x], H = r2[x], E = r1[x], D = r1[x > 0 ? x - 1 : 0], F = r1[x < w - 1 ? x + 1 : w - 1]; \
            if (B != H && D != F) {                                                                       \
                d0[2 * x] = D == B ? D : E; d0[2 * x + 1] = B == F ? F : E;                               \
                d1[2 * x] = D == H ? D : E; d1[2 * x + 1] = H == F ? F : E;                               \
            } else d0[2 * x] = d0[2 * x + 1] = d1[2 * x] = d1[2 * x + 1] = E;                             \
        }                                                                                                 \
    }
#define EAGLE_BODY(T)                                                                                     \
    for (int y = 0; y < h; y++) {                                                                         \
        int ym = y > 0 ? y - 1 : 0, yp = y < h - 1 ? y + 1 : h - 1;                                       \
        const T *r0 = src + (size_t)ym * w, *r1 = src + (size_t)y * w, *r2 = src + (size_t)yp * w;        \
        T *d0 = dst + (size_t)(2 * y) * 2 * w, *d1 = d0 + 2 * w;                                          \
        for (int x = 0; x < w; x++) {                                                                     \
            int xm = x > 0 ? x - 1 : 0, xp = x < w - 1 ? x + 1 : w - 1;                                   \
            T A = r0[xm], B = r0[x], C = r0[xp], D = r1[xm], E = r1[x], F = r1[xp], G = r2[xm], H = r2[x], I = r2[xp]; \
            d0[2 * x] = (D == A && A == B) ? A : E;  d0[2 * x + 1] = (B == C && C == F) ? C : E;           \
            d1[2 * x] = (D == G && G == H) ? G : E;  d1[2 * x + 1] = (F == I && I == H) ? I : E;           \
        }                                                                                                 \
    }
static void scale2x(const uint32_t *src, int w, int h, uint32_t *dst) { SCALE2X_BODY(uint32_t) }
static void eagle(const uint32_t *src, int w, int h, uint32_t *dst) { EAGLE_BODY(uint32_t) }

void filter_4x(int mode, const uint8_t *rgb, int w, int h, uint8_t *out) {
    static uint32_t *a, *b, *c, *d; static size_t cap;
    size_t n = (size_t)w * h;
    if (n * 64 > cap) { free(a); free(b); free(c); free(d); cap = n * 64; a = malloc(n * 4); b = malloc(n * 16); c = malloc(n * 64); d = malloc(n * 256); }
    for (size_t i = 0; i < n; i++) a[i] = (uint32_t)rgb[3 * i] << 16 | (uint32_t)rgb[3 * i + 1] << 8 | rgb[3 * i + 2];
    int W = 4 * w, H = 4 * h;
    if (mode == FILTER_SCALE4X || mode == FILTER_EAGLE) {
        if (mode == FILTER_EAGLE) { eagle(a, w, h, b); eagle(b, 2 * w, 2 * h, c); }
        else { scale2x(a, w, h, b); scale2x(b, 2 * w, 2 * h, c); }
        for (size_t i = 0; i < n * 16; i++) { out[3 * i] = (uint8_t)(c[i] >> 16); out[3 * i + 1] = (uint8_t)(c[i] >> 8); out[3 * i + 2] = (uint8_t)c[i]; }
        return;
    }
    if (mode == FILTER_HD) {                       /* 8x pixel art, then each 2x2 block averaged: smooth outlines */
        scale2x(a, w, h, b); scale2x(b, 2 * w, 2 * h, c); scale2x(c, 4 * w, 4 * h, d);
        int W8 = 8 * w;
        for (int y = 0; y < H; y++) {
            const uint32_t *r0 = d + (size_t)(2 * y) * W8, *r1 = r0 + W8;
            uint8_t *o = out + (size_t)y * W * 3;
            for (int x = 0; x < W; x++) {
                uint32_t p0 = r0[2 * x], p1 = r0[2 * x + 1], p2 = r1[2 * x], p3 = r1[2 * x + 1];
                o[3 * x] = (uint8_t)((((p0 >> 16) & 255) + ((p1 >> 16) & 255) + ((p2 >> 16) & 255) + ((p3 >> 16) & 255) + 2) >> 2);
                o[3 * x + 1] = (uint8_t)((((p0 >> 8) & 255) + ((p1 >> 8) & 255) + ((p2 >> 8) & 255) + ((p3 >> 8) & 255) + 2) >> 2);
                o[3 * x + 2] = (uint8_t)(((p0 & 255) + (p1 & 255) + (p2 & 255) + (p3 & 255) + 2) >> 2);
            }
        }
        return;
    }
    /* nearest 4x (+ scanlines) */
    for (int y = 0; y < H; y++) {
        const uint8_t *s = rgb + (size_t)(y / 4) * w * 3; uint8_t *o = out + (size_t)y * W * 3;
        int f = mode == FILTER_SCANLINES ? ((y & 3) == 3 ? 128 : (y & 3) == 2 ? 205 : 256) : 256;
        for (int x = 0; x < W; x++) for (int k = 0; k < 3; k++) o[3 * x + k] = (uint8_t)(s[3 * (x / 4) + k] * f >> 8);
    }
}
