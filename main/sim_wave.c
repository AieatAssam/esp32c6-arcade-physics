#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "app.h"
#include "gfx.h"
#include "board.h"

#define WW 160
#define WH 86
#define WN (WW * WH)

typedef struct {
    int16_t h0[WN];
    int16_t h1[WN];
    uint8_t wall_bits[(WN + 7) / 8];

    uint32_t rng;
    uint32_t sim_tick;
    uint32_t toast_ms;
    const char *toast_msg;
    uint16_t toast_col;

    uint8_t  preset;
    uint8_t  pal_idx;
    uint8_t  cur_buf;
    uint8_t  led_flash;
    uint16_t wave_energy;
} WaveState;

_Static_assert(sizeof(WaveState) <= APP_ARENA_SIZE, "WaveState exceeds 64KB arena");

static const char *const s_preset_names[4] = {
    "ZEN RAIN POND",
    "DOUBLE-SLIT",
    "PHASED TWIN",
    "FOCAL ELLIPSE",
};

static const char *const s_pal_names[3] = {
    "OCEAN CAUSTICS",
    "NEON PLASMA",
    "LIQUID MERCURY",
};

static inline uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static inline uint8_t rng_byte(WaveState *s) {
    return (uint8_t)(xorshift32(&s->rng) >> 16);
}

static inline int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline bool is_wall(const WaveState *s, int idx) {
    return ((s->wall_bits[idx >> 3] >> (idx & 7)) & 1U) != 0;
}

static inline void set_wall(WaveState *s, int x, int y) {
    if ((unsigned)x >= WW || (unsigned)y >= WH) return;
    int idx = y * WW + x;
    s->wall_bits[idx >> 3] |= (uint8_t)(1U << (idx & 7));
}

static void set_toast(WaveState *s, const char *msg, uint16_t col) {
    s->toast_msg = msg;
    s->toast_col = col;
    s->toast_ms = 1800;
}

static void drop_splash(WaveState *s, int cx, int cy, int rad, int amp) {
    int16_t *curr = s->cur_buf ? s->h1 : s->h0;
    int r2 = rad * rad;
    int y0 = clamp_i(cy - rad, 1, WH - 2);
    int y1 = clamp_i(cy + rad, 1, WH - 2);
    int x0 = clamp_i(cx - rad, 1, WW - 2);
    int x1 = clamp_i(cx + rad, 1, WW - 2);
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy;
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            int idx = y * WW + x;
            if (d2 <= r2 && !is_wall(s, idx)) {
                int fall = r2 - d2 + 1;
                int w = (fall * fall * 256) / ((r2 + 1) * (r2 + 1));
                int add = (amp * w) >> 8;
                curr[idx] = (int16_t)clamp_i(curr[idx] + add, -14000, 14000);
            }
        }
    }
}

static void step_wave(WaveState *s, bool agitate);

static void setup_preset(WaveState *s, uint8_t preset, bool clear_waves) {
    s->preset = preset;
    memset(s->wall_bits, 0, sizeof(s->wall_bits));
    if (clear_waves) {
        memset(s->h0, 0, sizeof(s->h0));
        memset(s->h1, 0, sizeof(s->h1));
        s->cur_buf = 0;
    }

    if (preset == 1) {
        /* DOUBLE-SLIT: vertical barrier at x=38..40 with two 8-cell slits */
        for (int y = 0; y < WH; y++) {
            if ((y >= 26 && y <= 33) || (y >= 52 && y <= 59)) continue;
            set_wall(s, 38, y);
            set_wall(s, 39, y);
            set_wall(s, 40, y);
        }
    } else if (preset == 3) {
        /* FOCAL ELLIPSE: a=72, b=38 -> foci at (80 +/- 61, 43) = (19, 43) and (141, 43) */
        const int32_t a2 = 72 * 72;
        const int32_t b2 = 38 * 38;
        const int32_t ab2 = a2 * b2;
        for (int y = 0; y < WH; y++) {
            int32_t dy = y - 43;
            int32_t dy2_a2 = dy * dy * a2;
            for (int x = 0; x < WW; x++) {
                int32_t dx = x - 80;
                if (dx * dx * b2 + dy2_a2 >= ab2) {
                    set_wall(s, x, y);
                }
            }
        }
    }

    /* Zero height inside walls */
    for (int i = 0; i < WN; i++) {
        if (is_wall(s, i)) {
            s->h0[i] = 0;
            s->h1[i] = 0;
        }
    }

    if (clear_waves && preset != 0) {
        int steps = (preset == 1) ? 155 : ((preset == 2) ? 150 : 200);
        for (int i = 0; i < steps; i++) {
            step_wave(s, false);
        }
    }
}

static void IRAM_ATTR drive_sources(WaveState *s) {
    int16_t *curr = s->cur_buf ? s->h1 : s->h0;
    uint32_t t = s->sim_tick;

    if (s->preset == 0) {
        /* ZEN RAIN POND */
        if ((t % 8U) == 0) {
            int rx = 10 + (xorshift32(&s->rng) % (WW - 20));
            int ry = 8 + (xorshift32(&s->rng) % (WH - 16));
            int amp = ((rng_byte(s) & 7) == 0) ? -3200 : -1800;
            int rad = (amp < -2500) ? 3 : 2;
            drop_splash(s, rx, ry, rad, amp);
        }
    } else if (s->preset == 1) {
        /* DOUBLE-SLIT: gentle oscillating plane-wave bar on left */
        int16_t amp = (int16_t)((gfx_sin((int)(t * 16)) * 1250) >> 12);
        for (int y = 6; y < WH - 6; y++) {
            curr[y * WW + 11] = amp;
            curr[y * WW + 12] = amp;
        }
    } else if (s->preset == 2) {
        /* PHASED TWIN: two orbiting coherent sources */
        int ang = (int)(t * 2);
        int sep_x = 18 + ((gfx_sin((int)(t * 3)) * 10) >> 12);
        int x1 = 80 + ((gfx_cos(ang) * sep_x) >> 12);
        int y1 = 43 + ((gfx_sin(ang) * 14) >> 12);
        int x2 = 80 - ((gfx_cos(ang) * sep_x) >> 12);
        int y2 = 43 - ((gfx_sin(ang) * 14) >> 12);
        int16_t a1 = (int16_t)((gfx_sin((int)(t * 18)) * 2800) >> 12);
        int16_t a2 = (int16_t)((gfx_sin((int)(t * 18 + 32)) * 2800) >> 12);
        curr[y1 * WW + x1] = a1;
        curr[y1 * WW + x1 + 1] = a1;
        curr[y2 * WW + x2] = a2;
        curr[y2 * WW + x2 + 1] = a2;
    } else {
        /* FOCAL ELLIPSE: periodic crisp ripple pulses emitted at Focus 1 (19, 43) */
        uint32_t cyc = t % 42U;
        if (cyc < 10U) {
            int16_t amp = (int16_t)((gfx_sin((int)(cyc * 25)) * 3400) >> 12);
            drop_splash(s, 19, 43, 2, amp);
        }
    }
}

static void IRAM_ATTR step_wave(WaveState *s, bool agitate) {
    s->sim_tick++;
    drive_sources(s);

    if (agitate && (s->sim_tick & 3U) == 0) {
        int rx = 25 + (xorshift32(&s->rng) % (WW - 50));
        int ry = 14 + (xorshift32(&s->rng) % (WH - 28));
        drop_splash(s, rx, ry, 3, -2600);
    }

    int16_t *curr = s->cur_buf ? s->h1 : s->h0;
    int16_t *prev = s->cur_buf ? s->h0 : s->h1;

    bool neumann_walls = (s->preset == 3);
    bool absorb_edges = (s->preset == 1 || s->preset == 2);
    int damp_shift = (s->preset == 0) ? 6 : ((s->preset == 1) ? 8 : 7);

    uint32_t peak = 0;

    for (int y = 1; y < WH - 1; y++) {
        int row = y * WW;
        for (int x = 1; x < WW - 1; x++) {
            int i = row + x;
            if (is_wall(s, i)) {
                prev[i] = 0;
                continue;
            }

            int32_t c = curr[i];
            int32_t nL, nR, nU, nD;
            if (neumann_walls) {
                nL = is_wall(s, i - 1) ? c : curr[i - 1];
                nR = is_wall(s, i + 1) ? c : curr[i + 1];
                nU = is_wall(s, i - WW) ? c : curr[i - WW];
                nD = is_wall(s, i + WW) ? c : curr[i + WW];
            } else {
                nL = curr[i - 1];
                nR = curr[i + 1];
                nU = curr[i - WW];
                nD = curr[i + WW];
            }

            int32_t next = ((nL + nR + nU + nD) >> 1) - prev[i];
            next -= (next >> damp_shift);

            if (absorb_edges && (x < 3 || x >= WW - 3 || y < 3 || y >= WH - 3)) {
                next -= (next >> 3);
            }

            if (next > 14000) next = 14000;
            else if (next < -14000) next = -14000;

            prev[i] = (int16_t)next;
            uint32_t mag = (uint32_t)abs(next);
            if (mag > peak) peak = mag;
        }
    }

    /* Outer border boundary condition */
    if (s->preset == 0) {
        /* Reflective pond rim */
        for (int x = 0; x < WW; x++) {
            prev[x] = prev[WW + x];
            prev[(WH - 1) * WW + x] = prev[(WH - 2) * WW + x];
        }
        for (int y = 0; y < WH; y++) {
            prev[y * WW] = prev[y * WW + 1];
            prev[y * WW + WW - 1] = prev[y * WW + WW - 2];
        }
    } else {
        for (int x = 0; x < WW; x++) {
            prev[x] = 0;
            prev[(WH - 1) * WW + x] = 0;
        }
        for (int y = 0; y < WH; y++) {
            prev[y * WW] = 0;
            prev[y * WW + WW - 1] = 0;
        }
    }

    s->cur_buf ^= 1U;
    s->wave_energy = (uint16_t)(peak > 4000 ? 255 : (peak * 255U) / 4000U);
}

static void IRAM_ATTR render_wave(const WaveState *s, uint16_t *fb) {
    const int16_t *curr = s->cur_buf ? s->h1 : s->h0;
    const uint16_t *pal = (s->pal_idx == 0) ? g_pal_ocean :
                          ((s->pal_idx == 1) ? g_pal_plasma : g_pal_mercury);
    uint16_t spec_tint = (s->pal_idx == 1) ? rgb565(255, 225, 245) :
                         ((s->pal_idx == 2) ? rgb565(255, 255, 255) : rgb565(205, 250, 255));

    for (int y = 0; y < WH; y++) {
        int y_up = (y > 0) ? (y - 1) : 0;
        int y_dn = (y + 1 < WH) ? (y + 1) : (WH - 1);
        int row = y * WW;

        uint32_t *fb0 = (uint32_t *)(fb + (y * 2) * SCREEN_W);
        uint32_t *fb1 = (uint32_t *)(fb + (y * 2 + 1) * SCREEN_W);

        uint16_t prev_col = 0;
        bool prev_wall = true;

        for (int x = 0; x < WW; x++) {
            int i = row + x;
            uint16_t col;
            bool wall_here = is_wall(s, i);

            if (wall_here) {
                /* Sculpted 3D metallic/stone wall shading */
                bool top_edge = (y > 0 && !is_wall(s, i - WW)) || (x > 0 && !is_wall(s, i - 1));
                bool bot_edge = (y + 1 < WH && !is_wall(s, i + WW)) || (x + 1 < WW && !is_wall(s, i + 1));
                if (top_edge) {
                    col = rgb565(132, 152, 182);
                } else if (bot_edge) {
                    col = rgb565(28, 34, 48);
                } else {
                    int tex = ((x * 5 + y * 9) & 7);
                    col = rgb565((uint8_t)(52 + tex), (uint8_t)(62 + tex), (uint8_t)(82 + tex));
                }
            } else {
                int x_l = (x > 0) ? (x - 1) : 0;
                int x_r = (x + 1 < WW) ? (x + 1) : (WW - 1);

                int32_t dx = curr[row + x_r] - curr[row + x_l];
                int32_t dy = curr[y_dn * WW + x] - curr[y_up * WW + x];
                int32_t h = curr[i];

                int idx = clamp_i(96 + (h >> 5) + ((dx + dy) >> 5), 0, 255);
                col = pal[idx];

                /* Real-time normal-mapped caustic specular crest highlight */
                int spec = (dx + dy) >> 4;
                if (spec > 34) {
                    int glint = clamp_i((spec - 34) * 3, 0, 225);
                    col = add565(col, dim565(spec_tint, (uint8_t)glint));
                }
            }

            uint16_t col_l = (!wall_here && !prev_wall) ? blend565(prev_col, col, 128) : col;
            uint32_t pair = (uint32_t)col_l | ((uint32_t)col << 16);
            fb0[x] = pair;
            fb1[x] = pair;

            prev_col = col;
            prev_wall = wall_here;
        }
    }

    /* Subtle marker for Focus 1 & Focus 2 in Focal Ellipse mode */
    if (s->preset == 3) {
        gfx_draw_circle_blend(fb, 19 * 2, 43 * 2, 4, rgb565(180, 255, 255), 140);
        gfx_draw_circle_blend(fb, 141 * 2, 43 * 2, 5, rgb565(255, 235, 160), 175);
    }
}

static void wave_init(void *arena) {
    WaveState *s = (WaveState *)arena;
    memset(s, 0, sizeof(*s));
    s->rng = 0x9E3779B9U;
    s->pal_idx = 0;
    setup_preset(s, 0, true);

    /* Seed overlapping raindrops and pre-step 32 frames so frame 1 shimmers */
    drop_splash(s, 48, 36, 3, -3200);
    drop_splash(s, 112, 52, 3, -2800);
    drop_splash(s, 82, 24, 2, -2400);
    for (int i = 0; i < 32; i++) {
        step_wave(s, false);
    }
    set_toast(s, s_preset_names[0], rgb565(40, 240, 225));
}

static AppResult wave_tick(void *arena, uint16_t *fb, const AppInput *in) {
    WaveState *s = (WaveState *)arena;

    if (in->tap) {
        uint8_t next = (uint8_t)((s->preset + 1) & 3U);
        setup_preset(s, next, true);
        if (next == 0) {
            drop_splash(s, 80, 43, 6, -3200);
            for (int i = 0; i < 20; i++) step_wave(s, false);
        } else if (next == 1) {
            drop_splash(s, 26, 43, 4, -1800);
        } else if (next == 2) {
            drop_splash(s, 80, 43, 5, -2200);
        } else {
            drop_splash(s, 19, 43, 4, -2400);
        }
        s->led_flash = 220;
        static const uint16_t pcols[4] = {0x2F7C, 0x5EBF, 0xAF7F, 0xFEEA};
        set_toast(s, s_preset_names[next], pcols[next]);
    }
    if (in->double_tap) {
        s->pal_idx = (uint8_t)((s->pal_idx + 1) % 3);
        int sx = (s->preset == 3) ? 19 : 80;
        drop_splash(s, sx, 43, 5, -3000);
        s->led_flash = 240;
        static const uint16_t palcols[3] = {0x2F7C, 0xE39F, 0xD71E};
        set_toast(s, s_pal_names[s->pal_idx], palcols[s->pal_idx]);
    }

    bool agitate = (in->down && in->hold_ms > 100 && in->hold_ms < 550);
    step_wave(s, agitate);
    render_wave(s, fb);

    if (s->toast_ms > 0) {
        uint8_t alpha = (s->toast_ms > 700) ? 255 : (uint8_t)((s->toast_ms * 255U) / 700U);
        gfx_draw_toast(fb, s->toast_msg, s->toast_col, alpha);
        s->toast_ms = (s->toast_ms > in->dt_ms) ? (s->toast_ms - in->dt_ms) : 0;
    }

    if (s->led_flash > 15) {
        board_led_set(s->led_flash, 255, 255);
        s->led_flash = (uint8_t)(s->led_flash - 15);
    } else {
        uint8_t e = (uint8_t)clamp_i(s->wave_energy + 40, 35, 255);
        if (s->pal_idx == 0) {
            board_led_set(20, e, (uint8_t)(e * 7 / 8));
        } else if (s->pal_idx == 1) {
            board_led_set(e, (uint8_t)(e / 3), (uint8_t)(e * 4 / 5));
        } else {
            board_led_set((uint8_t)(e * 3 / 4), (uint8_t)(e * 7 / 8), e);
        }
    }

    return APP_RES_CONTINUE;
}

static void wave_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > SCREEN_W ? SCREEN_W : rx + rw;
    int y1 = ry + rh > SCREEN_H ? SCREEN_H : ry + rh;
    if (x0 >= x1 || y0 >= y1 || rw <= 4 || rh <= 4) return;

    int ph = (int)(t_ms / 12U);
    int c1x = (rw * 36) / 100;
    int c1y = (rh * 46) / 100;
    int c2x = (rw * 68) / 100;
    int c2y = (rh * 56) / 100;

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

            int dx1 = lx - c1x, dy1 = ly - c1y;
            int dx2 = lx - c2x, dy2 = ly - c2y;
            int d1 = dx1 * dx1 + dy1 * dy1;
            int d2 = dx2 * dx2 + dy2 * dy2;

            /* Approximated concentric caustic interference rings in pure integer Q12 */
            int r1 = d1 >> 3;
            int r2 = d2 >> 3;
            int w1 = (gfx_sin(r1 * 4 - ph * 5) * 320) / (d1 / 12 + 24);
            int w2 = (gfx_sin(r2 * 4 - ph * 5 + 64) * 280) / (d2 / 12 + 24);
            int sum = w1 + w2;

            int idx = clamp_i(104 + (sum >> 9), 20, 232);
            uint16_t col = g_pal_ocean[idx];

            /* Crisp specular caustic crest highlight */
            int crest = (sum - 16000) >> 8;
            if (crest > 0) {
                col = add565(col, dim565(rgb565(200, 250, 255), (uint8_t)clamp_i(crest * 2, 0, 190)));
            }
            row[px] = col;
        }
    }
}

const AppDesc g_app_wave = {
    .id = 8,
    .name = "WAVE TANK",
    .tagline = "CAUSTIC RIPPLES",
    .is_game = false,
    .accent = 0x2F7C, /* rgb565(40, 240, 225) */
    .led_r = 35,
    .led_g = 230,
    .led_b = 215,
    .init = wave_init,
    .tick = wave_tick,
    .draw_preview = wave_preview,
};
