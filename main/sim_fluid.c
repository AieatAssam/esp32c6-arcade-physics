#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "app.h"
#include "gfx.h"
#include "board.h"

#define FW 54
#define FH 29
#define FN (FW * FH)

/* Fixed-point reciprocal LUT: s_recip16[m] = 65536 / m for m in [16..63] */
static const uint16_t s_recip16[64] = {
    4096, 4096, 4096, 4096, 4096, 4096, 4096, 4096,
    4096, 4096, 4096, 4096, 4096, 4096, 4096, 4096,
    4096, 3855, 3640, 3449, 3276, 3120, 2978, 2849,
    2730, 2621, 2520, 2427, 2340, 2259, 2184, 2114,
    2048, 1985, 1927, 1872, 1820, 1771, 1724, 1680,
    1638, 1598, 1560, 1524, 1489, 1456, 1424, 1394,
    1365, 1337, 1310, 1285, 1260, 1236, 1213, 1191,
    1170, 1149, 1129, 1110, 1092, 1074, 1057, 1040,
};

typedef struct {
    int16_t u[FN];
    int16_t v[FN];
    int16_t u0[FN];
    int16_t v0[FN];
    int16_t p[FN];
    int16_t curl[FN];
    int16_t dA[FN];
    int16_t dB[FN];
    int16_t dTmp[FN];
    uint16_t blend_lut[64 * 64];

    uint32_t sim_tick;
    uint32_t toast_ms;
    const char *toast_msg;
    uint16_t toast_col;

    uint8_t palette;
    uint8_t lut_pal;
    uint8_t shock_r;
    uint8_t shock_alpha;
    uint8_t led_flash;
    uint16_t avg_energy;
} FluidState;

_Static_assert(sizeof(FluidState) <= APP_ARENA_SIZE, "FluidState exceeds 64KB arena");

static const char *const s_pal_names[4] = {
    "NEON PLASMA",
    "BIOLUMINESCENT",
    "SOLAR CORONA",
    "AURORA",
};

static inline int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint32_t isqrt32(uint32_t n) {
    uint32_t res = 0;
    uint32_t bit = 1U << 30;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static void set_toast(FluidState *s, const char *msg, uint16_t col) {
    s->toast_msg = msg;
    s->toast_col = col;
    s->toast_ms = 1800;
}

static void IRAM_ATTR set_bnd_vel(int16_t *u, int16_t *v) {
    for (int x = 1; x < FW - 1; x++) {
        u[x] = u[FW + x];
        v[x] = 0;
        u[(FH - 1) * FW + x] = u[(FH - 2) * FW + x];
        v[(FH - 1) * FW + x] = 0;
    }
    for (int y = 1; y < FH - 1; y++) {
        int row = y * FW;
        u[row] = 0;
        v[row] = v[row + 1];
        u[row + FW - 1] = 0;
        v[row + FW - 1] = v[row + FW - 2];
    }
    u[0] = 0; v[0] = 0;
    u[FW - 1] = 0; v[FW - 1] = 0;
    u[(FH - 1) * FW] = 0; v[(FH - 1) * FW] = 0;
    u[FN - 1] = 0; v[FN - 1] = 0;
}

static void IRAM_ATTR set_bnd_scalar(int16_t *f) {
    for (int x = 1; x < FW - 1; x++) {
        f[x] = f[FW + x];
        f[(FH - 1) * FW + x] = f[(FH - 2) * FW + x];
    }
    for (int y = 1; y < FH - 1; y++) {
        int row = y * FW;
        f[row] = f[row + 1];
        f[row + FW - 1] = f[row + FW - 2];
    }
    f[0] = (int16_t)((f[1] + f[FW]) >> 1);
    f[FW - 1] = (int16_t)((f[FW - 2] + f[2 * FW - 1]) >> 1);
    f[(FH - 1) * FW] = (int16_t)((f[(FH - 2) * FW] + f[(FH - 1) * FW + 1]) >> 1);
    f[FN - 1] = (int16_t)((f[FN - 2] + f[FN - 1 - FW]) >> 1);
}

static void IRAM_ATTR add_vorticity(FluidState *s) {
    for (int y = 1; y < FH - 1; y++) {
        int row = y * FW;
        for (int x = 1; x < FW - 1; x++) {
            int i = row + x;
            int32_t dv_dx = s->v[i + 1] - s->v[i - 1];
            int32_t du_dy = s->u[i + FW] - s->u[i - FW];
            s->curl[i] = (int16_t)((dv_dx - du_dy) >> 1);
        }
    }

    for (int y = 2; y < FH - 2; y++) {
        int row = y * FW;
        for (int x = 2; x < FW - 2; x++) {
            int i = row + x;
            int32_t w = s->curl[i];
            if (w == 0) continue;

            int32_t gx = abs(s->curl[i + 1]) - abs(s->curl[i - 1]);
            int32_t gy = abs(s->curl[i + FW]) - abs(s->curl[i - FW]);
            if (gx == 0 && gy == 0) continue;

            int32_t ax = gx < 0 ? -gx : gx;
            int32_t ay = gy < 0 ? -gy : gy;
            int32_t len = (ax > ay ? ax + (ay >> 1) : ay + (ax >> 1)) + 16;
            int32_t shift = 0;
            int32_t m = len;
            while (m >= 64) {
                m >>= 1;
                shift++;
            }
            int32_t recip = (int32_t)s_recip16[m];
            int32_t nx = (gx * recip) >> (8 + shift);
            int32_t ny = (gy * recip) >> (8 + shift);

            int32_t fx = ((ny * w) >> 8);
            int32_t fy = -((nx * w) >> 8);

            /* Confinement factor ~0.42 keeps vortex filaments sharp */
            int32_t nu = s->u[i] + ((fx * 108) >> 8);
            int32_t nv = s->v[i] + ((fy * 108) >> 8);
            s->u[i] = (int16_t)clamp_i(nu, -896, 896);
            s->v[i] = (int16_t)clamp_i(nv, -896, 896);
        }
    }
}

static void IRAM_ATTR project_vel(FluidState *s, int iters) {
    int16_t *div = s->u0;
    int16_t *p = s->p;

    for (int y = 1; y < FH - 1; y++) {
        int row = y * FW;
        for (int x = 1; x < FW - 1; x++) {
            int i = row + x;
            div[i] = (int16_t)(-((s->u[i + 1] - s->u[i - 1] + s->v[i + FW] - s->v[i - FW]) >> 1));
            /* Warm-start pressure from previous frame (damped slightly for stability) */
            p[i] = (int16_t)((p[i] * 7) >> 3);
        }
    }
    set_bnd_scalar(div);
    set_bnd_scalar(p);

    for (int iter = 0; iter < iters; iter++) {
        for (int y = 1; y < FH - 1; y++) {
            int row = y * FW;
            for (int x = 1; x < FW - 1; x++) {
                int i = row + x;
                p[i] = (int16_t)((div[i] + p[i - 1] + p[i + 1] + p[i - FW] + p[i + FW]) >> 2);
            }
        }
        set_bnd_scalar(p);
    }

    for (int y = 1; y < FH - 1; y++) {
        int row = y * FW;
        for (int x = 1; x < FW - 1; x++) {
            int i = row + x;
            int32_t nu = s->u[i] - ((p[i + 1] - p[i - 1]) >> 1);
            int32_t nv = s->v[i] - ((p[i + FW] - p[i - FW]) >> 1);
            s->u[i] = (int16_t)clamp_i(nu, -896, 896);
            s->v[i] = (int16_t)clamp_i(nv, -896, 896);
        }
    }
    set_bnd_vel(s->u, s->v);
}

static void IRAM_ATTR advect_field(int16_t *dst, const int16_t *src, const int16_t *u, const int16_t *v,
                                   int32_t dt_q8, int32_t decay_q8, int32_t min_v, int32_t max_v) {
    const int32_t max_xq8 = (FW - 2) * 256;
    const int32_t max_yq8 = (FH - 2) * 256;

    for (int y = 1; y < FH - 1; y++) {
        int row = y * FW;
        for (int x = 1; x < FW - 1; x++) {
            int i = row + x;
            int32_t sx = (x << 8) - ((u[i] * dt_q8) >> 8);
            int32_t sy = (y << 8) - ((v[i] * dt_q8) >> 8);
            if (sx < 256) sx = 256; else if (sx > max_xq8) sx = max_xq8;
            if (sy < 256) sy = 256; else if (sy > max_yq8) sy = max_yq8;

            int ix = sx >> 8;
            int iy = sy >> 8;
            int fx = sx & 255;
            int fy = sy & 255;

            int sidx = iy * FW + ix;
            int32_t a00 = src[sidx];
            int32_t a10 = src[sidx + 1];
            int32_t a01 = src[sidx + FW];
            int32_t a11 = src[sidx + FW + 1];

            int32_t top = a00 + (((a10 - a00) * fx) >> 8);
            int32_t bot = a01 + (((a11 - a01) * fx) >> 8);
            int32_t val = top + (((bot - top) * fy) >> 8);

            val = (val * decay_q8) >> 8;
            if (val < min_v) val = min_v; else if (val > max_v) val = max_v;
            dst[i] = (int16_t)val;
        }
    }
}

static void inject_jet(FluidState *s, int cx, int cy, int rad, int vx_q8, int vy_q8, int add_a, int add_b) {
    int r2 = rad * rad;
    int r4 = r2 * r2 + 1;
    int y0 = clamp_i(cy - rad, 1, FH - 2);
    int y1 = clamp_i(cy + rad, 1, FH - 2);
    int x0 = clamp_i(cx - rad, 1, FW - 2);
    int x1 = clamp_i(cx + rad, 1, FW - 2);
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy;
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2) {
                int fall = r2 - d2;
                int w = (fall * fall * 256) / r4;
                int i = y * FW + x;
                s->u[i] = (int16_t)clamp_i(s->u[i] + ((vx_q8 * w) >> 8), -896, 896);
                s->v[i] = (int16_t)clamp_i(s->v[i] + ((vy_q8 * w) >> 8), -896, 896);
                if (add_a > 0) {
                    s->dA[i] = (int16_t)clamp_i(s->dA[i] + ((add_a * w) >> 8), 0, 380);
                }
                if (add_b > 0) {
                    s->dB[i] = (int16_t)clamp_i(s->dB[i] + ((add_b * w) >> 8), 0, 380);
                }
            }
        }
    }
}

static void inject_swirl_burst(FluidState *s, int cx, int cy, int rad, int spin_dir) {
    int r2 = rad * rad;
    int y0 = clamp_i(cy - rad, 1, FH - 2);
    int y1 = clamp_i(cy + rad, 1, FH - 2);
    int x0 = clamp_i(cx - rad, 1, FW - 2);
    int x1 = clamp_i(cx + rad, 1, FW - 2);
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy;
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2 && d2 > 0) {
                int fall = ((r2 - d2) * 256) / r2;
                int i = y * FW + x;
                int32_t tx = (-dy * spin_dir * 42 * fall) >> 8;
                int32_t ty = (dx * spin_dir * 42 * fall) >> 8;
                s->u[i] = (int16_t)clamp_i(s->u[i] + tx, -896, 896);
                s->v[i] = (int16_t)clamp_i(s->v[i] + ty, -896, 896);
                s->dA[i] = (int16_t)clamp_i(s->dA[i] + ((fall * 90) >> 8), 0, 380);
                s->dB[i] = (int16_t)clamp_i(s->dB[i] + ((fall * 90) >> 8), 0, 380);
            }
        }
    }
}

static void inject_shockwave(FluidState *s, int cx, int cy) {
    for (int y = 2; y < FH - 2; y++) {
        int dy = y - cy;
        for (int x = 2; x < FW - 2; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 > 1 && d2 < 130) {
                uint32_t d = isqrt32((uint32_t)d2) + 1U;
                int32_t fall = (130 - d2) * 4;
                int i = y * FW + x;
                int32_t push_u = ((dx * fall) / (int32_t)d) >> 1;
                int32_t push_v = ((dy * fall) / (int32_t)d) >> 1;
                /* Add subtle tangential twist so shockwave blooms into curls */
                s->u[i] = (int16_t)clamp_i(s->u[i] + push_u - (dy * 16), -896, 896);
                s->v[i] = (int16_t)clamp_i(s->v[i] + push_v + (dx * 16), -896, 896);
                if (d2 < 42) {
                    s->dA[i] = (int16_t)clamp_i(s->dA[i] + 95, 0, 380);
                    s->dB[i] = (int16_t)clamp_i(s->dB[i] + 115, 0, 380);
                }
            }
        }
    }
    s->shock_r = 6;
    s->shock_alpha = 240;
    s->led_flash = 255;
}

static void IRAM_ATTR step_fluid(FluidState *s, bool boost) {
    s->sim_tick++;
    uint32_t t = s->sim_tick;

    /* Opposing full-height orbiting swirl jets covering both upper and lower halves */
    int a1 = (int)(t * 3);
    int a2 = (int)(t * 3 + 128);
    int j1x = 27 + ((gfx_cos(a1) * 16) >> 12);
    int j1y = 14 + ((gfx_sin(a1) * 8) >> 12);
    int j1vx = (-(gfx_sin(a1) * 280) + (gfx_cos(a1 * 2) * 80)) >> 12;
    int j1vy = ((gfx_cos(a1) * 150) + (gfx_sin(a1 * 3) * 70)) >> 12;

    int j2x = 27 + ((gfx_cos(a2) * 16) >> 12);
    int j2y = 14 + ((gfx_sin(a2) * 8) >> 12);
    int j2vx = (-(gfx_sin(a2) * 280) + (gfx_cos(a2 * 2 + 64) * 80)) >> 12;
    int j2vy = ((gfx_cos(a2) * 150) + (gfx_sin(a2 * 3 + 64) * 70)) >> 12;

    int gain = boost ? 190 : 128;
    inject_jet(s, j1x, j1y, 3, (j1vx * gain) >> 7, (j1vy * gain) >> 7, 52, 4);
    inject_jet(s, j2x, j2y, 3, (j2vx * gain) >> 7, (j2vy * gain) >> 7, 4, 52);

    if ((t % 36U) == 0) {
        int sx = 27 + ((gfx_sin((int)(t * 5)) * 12) >> 12);
        int sy = ((t / 36U) & 1U) ? 19 : 9;
        inject_swirl_burst(s, sx, sy, 4, (t & 1U) ? 1 : -1);
    }

    add_vorticity(s);

    memcpy(s->u0, s->u, sizeof(s->u));
    memcpy(s->v0, s->v, sizeof(s->v));
    advect_field(s->u, s->u0, s->u0, s->v0, 240, 253, -896, 896);
    advect_field(s->v, s->v0, s->u0, s->v0, 240, 253, -896, 896);
    set_bnd_vel(s->u, s->v);

    project_vel(s, 2);

    memcpy(s->dTmp, s->dA, sizeof(s->dA));
    advect_field(s->dA, s->dTmp, s->u, s->v, 245, 250, 0, 380);
    set_bnd_scalar(s->dA);

    memcpy(s->dTmp, s->dB, sizeof(s->dB));
    advect_field(s->dB, s->dTmp, s->u, s->v, 245, 250, 0, 380);
    set_bnd_scalar(s->dB);

    /* Sample kinetic energy for dynamic LED pulse */
    uint32_t sum_e = 0;
    for (int i = 0; i < FN; i += 8) {
        sum_e += (uint32_t)(abs(s->u[i]) + abs(s->v[i]));
    }
    s->avg_energy = (uint16_t)(sum_e / (FN / 8));
}

/* Soft-knee tone curve prevents flat 255 rectangular clipping at vortex cores */
static inline int32_t scale_dye(int16_t d) {
    if (d <= 0) return 0;
    if (d < 110) return ((int32_t)d * 5) >> 2;             /* 0..136 */
    if (d < 230) return 136 + (((int32_t)d - 110) >> 1);  /* 136..196 */
    int32_t v = 196 + (((int32_t)d - 230) >> 2);
    return (v > 228) ? 228 : v;                           /* 196..228 */
}

static void rebuild_blend_lut(FluidState *s) {
    const uint16_t *palA;
    const uint16_t *palB;
    switch (s->palette) {
        case 0:  palA = g_pal_ocean;   palB = g_pal_plasma;  break;
        case 1:  palA = g_pal_aurora;  palB = g_pal_ocean;   break;
        case 2:  palA = g_pal_inferno; palB = g_pal_plasma;  break;
        default: palA = g_pal_aurora;  palB = g_pal_mercury; break;
    }
    for (int ia = 0; ia < 64; ia++) {
        int pa = (ia == 0) ? 0 : (ia * 4 + 2);
        if (pa > 255) pa = 255;
        uint16_t ca = palA[pa];
        int row_off = ia << 6;
        for (int ib = 0; ib < 64; ib++) {
            int pb = (ib == 0) ? 0 : (ib * 4 + 2);
            if (pb > 255) pb = 255;
            s->blend_lut[row_off + ib] = add565(ca, palB[pb]);
        }
    }
    s->lut_pal = s->palette;
}

static void IRAM_ATTR render_fluid(FluidState *s, uint16_t *fb) {
    if (s->lut_pal != s->palette) {
        rebuild_blend_lut(s);
    }
    const uint16_t *lut = s->blend_lut;
    const uint16_t bg = lut[0];

    for (int cy = 0; cy < FH; cy++) {
        int cy1 = (cy + 1 < FH) ? (cy + 1) : cy;
        const int16_t *rowA0 = s->dA + cy * FW;
        const int16_t *rowA1 = s->dA + cy1 * FW;
        const int16_t *rowB0 = s->dB + cy * FW;
        const int16_t *rowB1 = s->dB + cy1 * FW;

        int base_py = cy * 6;
        int max_sy = SCREEN_H - base_py;
        if (max_sy > 6) max_sy = 6;

        for (int cx = 0; cx < FW; cx++) {
            int cx1 = (cx + 1 < FW) ? (cx + 1) : cx;

            int32_t a00 = scale_dye(rowA0[cx]), a10 = scale_dye(rowA0[cx1]);
            int32_t a01 = scale_dye(rowA1[cx]), a11 = scale_dye(rowA1[cx1]);
            int32_t b00 = scale_dye(rowB0[cx]), b10 = scale_dye(rowB0[cx1]);
            int32_t b01 = scale_dye(rowB1[cx]), b11 = scale_dye(rowB1[cx1]);

            int base_px = cx * 6;
            int max_sx = SCREEN_W - base_px;
            if (max_sx > 6) max_sx = 6;

            /* Fast-skip completely dark cells */
            if ((a00 | a10 | a01 | a11 | b00 | b10 | b01 | b11) == 0) {
                for (int sy = 0; sy < max_sy; sy++) {
                    uint16_t *out = fb + (base_py + sy) * SCREEN_W + base_px;
                    if (max_sx == 6) {
                        out[0] = bg; out[1] = bg; out[2] = bg;
                        out[3] = bg; out[4] = bg; out[5] = bg;
                    } else {
                        for (int sx = 0; sx < max_sx; sx++) out[sx] = bg;
                    }
                }
                continue;
            }

            for (int sy = 0; sy < max_sy; sy++) {
                int32_t aL = a00 * (6 - sy) + a01 * sy;
                int32_t aR = a10 * (6 - sy) + a11 * sy;
                int32_t bL = b00 * (6 - sy) + b01 * sy;
                int32_t bR = b10 * (6 - sy) + b11 * sy;

                /* Scale by 1821/65536 (~1/36) once per 6px row -> zero muls/divs per pixel */
                int32_t accA = aL * 6 * 1821;
                int32_t stepA = (aR - aL) * 1821;
                int32_t accB = bL * 6 * 1821;
                int32_t stepB = (bR - bL) * 1821;

                uint16_t *out = fb + (base_py + sy) * SCREEN_W + base_px;
                if (max_sx == 6) {
                    out[0] = lut[((accA >> 12) & 0xFC0) | (accB >> 18)]; accA += stepA; accB += stepB;
                    out[1] = lut[((accA >> 12) & 0xFC0) | (accB >> 18)]; accA += stepA; accB += stepB;
                    out[2] = lut[((accA >> 12) & 0xFC0) | (accB >> 18)]; accA += stepA; accB += stepB;
                    out[3] = lut[((accA >> 12) & 0xFC0) | (accB >> 18)]; accA += stepA; accB += stepB;
                    out[4] = lut[((accA >> 12) & 0xFC0) | (accB >> 18)]; accA += stepA; accB += stepB;
                    out[5] = lut[((accA >> 12) & 0xFC0) | (accB >> 18)];
                } else {
                    for (int sx = 0; sx < max_sx; sx++) {
                        out[sx] = lut[((accA >> 12) & 0xFC0) | (accB >> 18)];
                        accA += stepA;
                        accB += stepB;
                    }
                }
            }
        }
    }

    if (s->shock_alpha > 6) {
        gfx_ring_glow(fb, SCREEN_W / 2, SCREEN_H / 2, s->shock_r, 8, rgb565(225, 245, 255), s->shock_alpha);
        s->shock_r = (uint8_t)(s->shock_r + 8);
        s->shock_alpha = (uint8_t)(s->shock_alpha > 18 ? s->shock_alpha - 18 : 0);
    }
}

static void fluid_init(void *arena) {
    FluidState *s = (FluidState *)arena;
    memset(s, 0, sizeof(*s));
    s->palette = 0;
    s->lut_pal = 0xFF;
    rebuild_blend_lut(s);

    /* Seed balanced upper + lower swirls across 54x29 so frame 1 fills the full canvas */
    inject_swirl_burst(s, 15, 9, 5, 1);
    inject_swirl_burst(s, 39, 10, 5, -1);
    inject_swirl_burst(s, 15, 20, 5, -1);
    inject_swirl_burst(s, 39, 19, 5, 1);
    inject_swirl_burst(s, 27, 14, 5, 1);
    for (int i = 0; i < 32; i++) {
        step_fluid(s, false);
    }
    set_toast(s, s_pal_names[0], rgb565(90, 210, 255));
}

static AppResult fluid_tick(void *arena, uint16_t *fb, const AppInput *in) {
    FluidState *s = (FluidState *)arena;

    if (in->tap) {
        s->palette = (uint8_t)((s->palette + 1) & 3U);
        int cx = 27 + ((gfx_sin((int)(s->sim_tick * 7)) * 12) >> 12);
        int cy = 14 + ((gfx_cos((int)(s->sim_tick * 5)) * 6) >> 12);
        inject_swirl_burst(s, cx, cy, 5, (s->palette & 1U) ? 1 : -1);
        s->led_flash = 210;
        static const uint16_t toast_cols[4] = {0x5EBF, 0x3F76, 0xFDE8, 0x7FF5};
        set_toast(s, s_pal_names[s->palette], toast_cols[s->palette]);
    }
    if (in->double_tap) {
        inject_shockwave(s, FW / 2, FH / 2);
        set_toast(s, "RADIAL SHOCKWAVE", rgb565(255, 235, 140));
    }

    bool boost = (in->down && in->hold_ms > 100 && in->hold_ms < 550);
    step_fluid(s, boost);
    render_fluid(s, fb);

    if (s->toast_ms > 0) {
        uint8_t alpha = (s->toast_ms > 700) ? 255 : (uint8_t)((s->toast_ms * 255U) / 700U);
        gfx_draw_toast(fb, s->toast_msg, s->toast_col, alpha);
        s->toast_ms = (s->toast_ms > in->dt_ms) ? (s->toast_ms - in->dt_ms) : 0;
    }

    /* Dynamic RGB LED synced to energy & active palette */
    if (s->led_flash > 15) {
        board_led_set(s->led_flash, s->led_flash, 255);
        s->led_flash = (uint8_t)(s->led_flash - 15);
    } else {
        uint8_t e = (uint8_t)clamp_i(s->avg_energy / 2 + 40, 35, 255);
        switch (s->palette) {
            case 0:  board_led_set((uint8_t)(e * 3 / 4), (uint8_t)(e / 2), e); break;
            case 1:  board_led_set(20, e, (uint8_t)(e * 4 / 5)); break;
            case 2:  board_led_set(e, (uint8_t)(e / 2), 25); break;
            default: board_led_set((uint8_t)(e / 2), e, (uint8_t)(e * 3 / 4)); break;
        }
    }

    return APP_RES_CONTINUE;
}

static void fluid_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > SCREEN_W ? SCREEN_W : rx + rw;
    int y1 = ry + rh > SCREEN_H ? SCREEN_H : ry + rh;
    if (x0 >= x1 || y0 >= y1 || rw <= 4 || rh <= 4) return;

    int ph = (int)(t_ms / 14U);
    int cx1 = (rw * 34) / 100 + ((gfx_cos(ph * 2) * (rw / 8)) >> 12);
    int cy1 = (rh * 50) / 100 + ((gfx_sin(ph * 3) * (rh / 5)) >> 12);
    int cx2 = (rw * 66) / 100 + ((gfx_cos(ph * 2 + 128) * (rw / 8)) >> 12);
    int cy2 = (rh * 50) / 100 + ((gfx_sin(ph * 3 + 110) * (rh / 5)) >> 12);

    for (int py = y0; py < y1; py++) {
        int ly = py - ry;
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = x0; px < x1; px++) {
            int lx = px - rx;
            if ((lx < 2 && ly < 2 && lx + ly < 2) ||
                (lx >= rw - 2 && ly < 2 && (rw - 1 - lx) + ly < 2) ||
                (lx < 2 && ly >= rh - 2 && lx + (rh - 1 - ly) < 2) ||
                (lx >= rw - 2 && ly >= rh - 2 && (rw - 1 - lx) + (rh - 1 - ly) < 2)) {
                continue;
            }

            /* Domain-warped dual-vortex fluid curl approximation in pure integer Q12 */
            int wx = lx + ((gfx_sin(ly * 5 + ph * 2) * 9) >> 12);
            int wy = ly + ((gfx_cos(lx * 4 - ph * 2) * 7) >> 12);

            int dx1 = wx - cx1, dy1 = wy - cy1;
            int dx2 = wx - cx2, dy2 = wy - cy2;
            int d1 = dx1 * dx1 + dy1 * dy1;
            int d2 = dx2 * dx2 + dy2 * dy2;

            int s1 = gfx_sin(d1 / 3 - ph * 5 + (dx1 - dy1) * 3) + 4096;
            int s2 = gfx_sin(d2 / 3 + ph * 5 + (dx2 + dy2) * 3) + 4096;

            int fall1 = 2200 / (d1 / 14 + 24);
            int fall2 = 2200 / (d2 / 14 + 24);

            int ia = clamp_i(((s1 * fall1) >> 12) + ((gfx_sin(wx * 3 + wy * 4 - ph * 3) + 4096) >> 7), 0, 180);
            int ib = clamp_i(((s2 * fall2) >> 12) + ((gfx_cos(wx * 4 - wy * 3 + ph * 3) + 4096) >> 7), 0, 180);

            row[px] = add565(g_pal_ocean[ia], g_pal_plasma[ib]);
        }
    }
}

const AppDesc g_app_fluid = {
    .id = 6,
    .name = "FLUID VORTEX",
    .tagline = "2D NAVIER-STOKES",
    .is_game = false,
    .accent = 0x5EBF, /* rgb565(90, 210, 255) */
    .led_r = 60,
    .led_g = 195,
    .led_b = 255,
    .init = fluid_init,
    .tick = fluid_tick,
    .draw_preview = fluid_preview,
};
