#include "app.h"
#include "board.h"
#include "esp_attr.h"
#include "gfx.h"

#include <stdio.h>
#include <string.h>

#define CAVE_GAME_ID    3
#define SHIP_X          68
#define COL_STEP        8
#define COL_COUNT       44
#define CORE_COUNT      4
#define SPORE_COUNT     22
#define PILLAR_COUNT    7
#define MAX_PARTICLES   72
#define MAX_RINGS       6
#define MAX_POPUPS      6
#define TRAIL_LEN       12

#define Q12_ONE         4096
#define PX_S(v)         ((int32_t)((v) * 4194))

typedef struct {
    int16_t ceil_y;
    int16_t floor_y;
    int8_t  ceil_shard;   /* >0 height of crystal shard jutting down */
    int8_t  floor_shard;  /* >0 height of crystal shard jutting up */
} CaveCol;

typedef struct {
    int32_t x_q12, y_q12;
    int32_t vx_q12, vy_q12;
    bool    active;
    uint8_t phase;
} EnergyCore;

typedef struct {
    int32_t x_q12, y_q12;
    int32_t vx_q12, vy_q12;
    uint16_t life_ms, max_ms;
    uint16_t color;
    uint8_t size;
} Particle;

typedef struct {
    int16_t x, y;
    uint16_t age_ms, max_ms;
    uint16_t color;
} ShockRing;

typedef struct {
    int32_t x_q12, y_q12;
    uint16_t age_ms, max_ms;
    int8_t val;
    uint16_t color;
} ScorePopup;

typedef struct {
    int16_t x, y;
    uint8_t phase;
    uint8_t spd;
} Spore;

typedef struct {
    int16_t x;
    uint8_t w;
    uint8_t gap_y;
    uint8_t gap_h;
} BgPillar;

typedef struct {
    uint32_t rng;
    uint32_t time_ms;
    uint32_t dist_q12;
    uint32_t next_dist_pt_q12;

    /* Ship */
    int32_t  y_q12;
    int32_t  vy_q12;
    uint16_t tap_boost_ms;
    bool     thrusting;
    int32_t  trail_wx[TRAIL_LEN];
    int16_t  trail_y[TRAIL_LEN];
    uint8_t  trail_head;
    uint8_t  trail_count;

    /* Procedural cavern */
    CaveCol  cols[COL_COUNT];
    int32_t  col_off_q12;
    int32_t  speed_q12;
    int16_t  gen_center_y;
    int8_t   gen_slope;
    uint32_t gen_step;

    /* Collectibles & background */
    EnergyCore cores[CORE_COUNT];
    Spore      spores[SPORE_COUNT];
    BgPillar   pillars[PILLAR_COUNT];

    /* Score & state */
    uint32_t score;
    uint32_t best;
    bool     is_new_best;
    bool     dead;
    bool     wait_release_on_death;
    uint32_t death_ms;
    uint16_t hitstop_ms;
    uint16_t shake_ms;
    uint8_t  shake_mag;
    uint16_t led_flash_ms;
    uint8_t  led_fr, led_fg, led_fb;

    /* FX */
    Particle   parts[MAX_PARTICLES];
    ShockRing  rings[MAX_RINGS];
    ScorePopup popups[MAX_POPUPS];
} CaveState;

_Static_assert(sizeof(CaveState) <= APP_ARENA_SIZE, "CaveState exceeds 64KB arena");

static inline int32_t mul_q12(int32_t a_q12, int32_t b) {
    return (int32_t)(((int64_t)a_q12 * (int64_t)b) >> 12);
}

static void IRAM_ATTR soft_glow_disc(uint16_t *fb, int cx, int cy, int r, uint16_t color, uint8_t intensity) {
    if (r <= 0 || intensity == 0) return;
    int ox = 0, oy = 0;
    gfx_get_offset(&ox, &oy);
    cx += ox;
    cy += oy;
    int y0 = cy - r; if (y0 < 0) y0 = 0;
    int y1 = cy + r; if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
    int x0 = cx - r; if (x0 < 0) x0 = 0;
    int x1 = cx + r; if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
    int r2 = r * r;
    uint32_t inv_r2 = (65536U * 255U) / (uint32_t)r2;
    int cr = (int)(((color >> 11) & 0x1F) << 3);
    int cg = (int)(((color >> 5) & 0x3F) << 2);
    int cb = (int)((color & 0x1F) << 3);
    for (int py = y0; py <= y1; py++) {
        int dy = py - cy;
        int dy2 = dy * dy;
        const uint8_t *brow = g_bayer4x4[py & 3];
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = x0; px <= x1; px++) {
            int dx = px - cx;
            int d2 = dx * dx + dy2;
            if (d2 < r2) {
                uint32_t t = ((uint32_t)(r2 - d2) * inv_r2) >> 16;
                uint32_t k = (t * t * (uint32_t)intensity) >> 16;
                if (k > 2) {
                    int d = (int)brow[px & 3] - 8;
                    int ar = ((cr * (int)k) >> 8) + (d >> 1);
                    int ag = ((cg * (int)k) >> 8) + (d >> 2);
                    int ab = ((cb * (int)k) >> 8) + (d >> 1);
                    if (ar > 0 || ag > 0 || ab > 0) {
                        row[px] = add565(row[px], rgb565_clamp(ar, ag, ab));
                    }
                }
            }
        }
    }
}

static uint32_t xorshift32(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x ? x : 0xA5A51234U;
    return *state;
}

static uint32_t isqrt32(uint32_t n) {
    uint32_t c = 0x8000U;
    uint32_t g = 0x8000U;
    for (;;) {
        if (g * g > n) g ^= c;
        c >>= 1;
        if (c == 0) return g;
        g |= c;
    }
}

static void spawn_particle(CaveState *s, int32_t x_q12, int32_t y_q12,
                           int32_t vx_q12, int32_t vy_q12,
                           uint16_t max_ms, uint16_t color, uint8_t size) {
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (s->parts[i].life_ms == 0) {
            s->parts[i].x_q12 = x_q12;
            s->parts[i].y_q12 = y_q12;
            s->parts[i].vx_q12 = vx_q12;
            s->parts[i].vy_q12 = vy_q12;
            s->parts[i].life_ms = max_ms;
            s->parts[i].max_ms = max_ms;
            s->parts[i].color = color;
            s->parts[i].size = size;
            return;
        }
    }
}

static void spawn_ring(CaveState *s, int16_t x, int16_t y, uint16_t max_ms, uint16_t color) {
    for (int i = 0; i < MAX_RINGS; i++) {
        if (s->rings[i].max_ms == 0) {
            s->rings[i].x = x;
            s->rings[i].y = y;
            s->rings[i].age_ms = 0;
            s->rings[i].max_ms = max_ms;
            s->rings[i].color = color;
            return;
        }
    }
}

static void spawn_popup(CaveState *s, int32_t x_q12, int32_t y_q12, int8_t val, uint16_t color) {
    for (int i = 0; i < MAX_POPUPS; i++) {
        if (s->popups[i].max_ms == 0) {
            s->popups[i].x_q12 = x_q12;
            s->popups[i].y_q12 = y_q12;
            s->popups[i].age_ms = 0;
            s->popups[i].max_ms = 950;
            s->popups[i].val = val;
            s->popups[i].color = color;
            return;
        }
    }
}

static void gen_next_col(CaveState *s, CaveCol *out, bool gentle_intro) {
    uint32_t r = xorshift32(&s->rng);
    if (gentle_intro) {
        int wave = (gfx_sin((int)(s->gen_step * 18U)) * 6) >> 12;
        out->ceil_y = (int16_t)(37 + wave / 2);
        out->floor_y = (int16_t)(144 + wave / 2);
        out->ceil_shard = ((s->gen_step % 5U) == 2U) ? 8 : 0;
        out->floor_shard = ((s->gen_step % 6U) == 4U) ? 9 : 0;
        s->gen_step++;
        return;
    }

    if ((s->gen_step % 6U) == 0U) {
        s->gen_slope = (int8_t)((int)(r % 9U) - 4);
    }
    s->gen_center_y += s->gen_slope;
    if (s->gen_center_y < 70) {
        s->gen_center_y = 70;
        if (s->gen_slope < 0) s->gen_slope = (int8_t)(-s->gen_slope);
    } else if (s->gen_center_y > 118) {
        s->gen_center_y = 118;
        if (s->gen_slope > 0) s->gen_slope = (int8_t)(-s->gen_slope);
    }

    int gap = 94 - (int)(s->gen_step / 14U);
    if (gap < 62) gap = 62;
    int jitter_c = ((gfx_sin((int)(s->gen_step * 27U)) * 6) >> 12) + (int)((r >> 8) & 5U) - 2;
    int jitter_f = ((gfx_cos((int)(s->gen_step * 21U)) * 6) >> 12) + (int)((r >> 12) & 5U) - 2;

    int cy = s->gen_center_y - gap / 2 + jitter_c;
    int fy = s->gen_center_y + gap / 2 + jitter_f;
    if (cy < 34) cy = 34;
    if (fy > SCREEN_H - 12) fy = SCREEN_H - 12;
    if (fy - cy < 58) {
        int mid = (cy + fy) / 2;
        cy = mid - 29;
        if (cy < 34) cy = 34;
        fy = cy + 58;
    }

    out->ceil_y = (int16_t)cy;
    out->floor_y = (int16_t)fy;
    out->ceil_shard = (((r >> 16) % 5U) == 0U) ? (int8_t)(7 + ((r >> 20) % 7U)) : 0;
    out->floor_shard = (((r >> 22) % 5U) == 0U) ? (int8_t)(7 + ((r >> 26) % 7U)) : 0;
    s->gen_step++;
}

static void cave_init(void *arena) {
    CaveState *s = (CaveState *)arena;
    memset(s, 0, sizeof(*s));

    s->rng = 0xC47E7311U;
    s->best = board_highscore_get(CAVE_GAME_ID);
    s->y_q12 = 84 * Q12_ONE;
    s->vy_q12 = -PX_S(20);
    s->speed_q12 = PX_S(96);
    s->next_dist_pt_q12 = 96 * Q12_ONE;
    s->gen_center_y = 90;
    s->trail_head = 0;
    s->trail_count = 0;

    for (int i = 0; i < COL_COUNT; i++) {
        gen_next_col(s, &s->cols[i], i < 24);
    }

    for (int i = 0; i < SPORE_COUNT; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->spores[i].x = (int16_t)(r % SCREEN_W);
        s->spores[i].y = (int16_t)(30 + ((r >> 10) % 112));
        s->spores[i].phase = (uint8_t)(r >> 18);
        s->spores[i].spd = (uint8_t)(1 + ((r >> 24) & 1));
    }

    for (int i = 0; i < PILLAR_COUNT; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->pillars[i].x = (int16_t)(i * 58 + (int)(r % 18));
        s->pillars[i].w = (uint8_t)(14 + ((r >> 8) % 12));
        s->pillars[i].gap_y = (uint8_t)(70 + ((r >> 16) % 34));
        s->pillars[i].gap_h = (uint8_t)(48 + ((r >> 24) % 18));
    }

    static const int16_t core_x[CORE_COUNT] = {184, 305, 435, 570};
    static const int16_t core_y[CORE_COUNT] = {80, 74, 92, 76};
    for (int i = 0; i < CORE_COUNT; i++) {
        s->cores[i].x_q12 = core_x[i] * Q12_ONE;
        s->cores[i].y_q12 = core_y[i] * Q12_ONE;
        s->cores[i].active = true;
        s->cores[i].phase = (uint8_t)(i * 64);
    }

    board_led_set(35, 240, 165);
}

static void trigger_death(CaveState *s, const AppInput *in) {
    if (s->dead) return;
    s->dead = true;
    s->death_ms = 0;
    s->hitstop_ms = 110;
    s->shake_ms = 300;
    s->shake_mag = 7;
    s->wait_release_on_death = in->down;

    if (s->score > s->best) {
        s->best = s->score;
        s->is_new_best = true;
        board_highscore_set(CAVE_GAME_ID, s->best);
    }

    int16_t sy = (int16_t)(s->y_q12 >> 12);
    spawn_ring(s, SHIP_X, sy, 420, rgb565(255, 130, 35));
    spawn_ring(s, SHIP_X, sy, 300, rgb565(45, 245, 175));
    for (int i = 0; i < 28; i++) {
        uint8_t ang = (uint8_t)(i * 9 + (xorshift32(&s->rng) & 7));
        int32_t spd = 55 + (int32_t)(xorshift32(&s->rng) % 140);
        int32_t vx = mul_q12(gfx_cos(ang), PX_S(spd));
        int32_t vy = mul_q12(gfx_sin(ang), PX_S(spd));
        uint16_t col = (i % 3 == 0) ? rgb565(255, 225, 80) : ((i & 1) ? rgb565(255, 110, 35) : rgb565(45, 245, 175));
        spawn_particle(s, SHIP_X * Q12_ONE, s->y_q12, vx, vy, 400 + (i % 4) * 80, col, (i & 3) ? 2 : 3);
    }
    board_led_set(255, 25, 25);
}

static void IRAM_ATTR draw_cavern_walls(uint16_t *fb, const CaveState *s) {
    int off = s->col_off_q12 >> 12;
    int ox = 0, oy = 0;
    gfx_get_offset(&ox, &oy);
    uint16_t rock_deep = rgb565(13, 17, 34);
    uint16_t rock_ridge = rgb565(24, 48, 66);
    uint16_t vein_glow = rgb565(45, 245, 175);
    uint16_t vein_hi = rgb565(180, 255, 232);

    for (int i = 0; i < COL_COUNT - 1; i++) {
        int x0 = i * COL_STEP - off;
        int x1 = x0 + COL_STEP;
        if (x1 < -8 || x0 >= SCREEN_W + 8) continue;

        int c0 = s->cols[i].ceil_y;
        int c1 = s->cols[i + 1].ceil_y;
        int f0 = s->cols[i].floor_y;
        int f1 = s->cols[i + 1].floor_y;

        /* Fast direct clipped column fill in IRAM (zero inner calls/divs) */
        for (int x = x0; x < x1; x++) {
            int sx = x + ox;
            if ((unsigned)sx >= SCREEN_W) continue;
            int dx = x - x0;
            int cy = c0 + (((c1 - c0) * dx) >> 3) + oy;
            int fy = f0 + (((f1 - f0) * dx) >> 3) + oy;
            int top_end = cy - 6;
            if (top_end > SCREEN_H) top_end = SCREEN_H;
            for (int py = 0; py < top_end; py++) fb[py * SCREEN_W + sx] = rock_deep;
            int tr0 = top_end < 0 ? 0 : top_end;
            int tr1 = cy > SCREEN_H ? SCREEN_H : cy;
            for (int py = tr0; py < tr1; py++) fb[py * SCREEN_W + sx] = rock_ridge;

            int fr0 = fy < 0 ? 0 : fy;
            int fr1 = (fy + 6) > SCREEN_H ? SCREEN_H : (fy + 6);
            for (int py = fr0; py < fr1; py++) fb[py * SCREEN_W + sx] = rock_ridge;
            int bot_start = (fy + 6) < 0 ? 0 : (fy + 6);
            for (int py = bot_start; py < SCREEN_H; py++) fb[py * SCREEN_W + sx] = rock_deep;
        }

        /* Protruding bioluminescent crystal shards */
        if (s->cols[i].ceil_shard > 0) {
            int sh = s->cols[i].ceil_shard;
            int mx = x0 + COL_STEP / 2;
            int my = (c0 + c1) / 2;
            gfx_fill_tri(fb, x0 + 1, my - 1, mx, my + sh, mx, my - 1, rgb565(25, 165, 145));
            gfx_fill_tri(fb, mx, my - 1, mx, my + sh, x1 - 1, my - 1, rgb565(70, 248, 200));
            gfx_line(fb, mx, my + sh, x1 - 1, my - 1, vein_hi);
        }
        if (s->cols[i].floor_shard > 0) {
            int sh = s->cols[i].floor_shard;
            int mx = x0 + COL_STEP / 2;
            int my = (f0 + f1) / 2;
            gfx_fill_tri(fb, x0 + 1, my + 1, mx, my - sh, mx, my + 1, rgb565(70, 248, 200));
            gfx_fill_tri(fb, mx, my + 1, mx, my - sh, x1 - 1, my + 1, rgb565(25, 165, 145));
            gfx_line(fb, x0 + 1, my + 1, mx, my - sh, vein_hi);
        }

        /* Glowing emerald crystal vein edge */
        gfx_line_glow(fb, x0, c0, x1, c1, vein_hi, vein_glow);
        gfx_line_glow(fb, x0, f0, x1, f1, vein_hi, vein_glow);
    }
}

static void draw_starship(uint16_t *fb, const CaveState *s) {
    int cx = SHIP_X;
    int cy = (s->y_q12 + 2048) >> 12;

    /* Bank pitch angle from vertical velocity (-22..22 in 256-angle space) */
    int ang = (int)(s->vy_q12 / PX_S(9));
    if (ang < -22) ang = -22;
    if (ang > 22) ang = 22;
    int32_t ca = gfx_cos(ang);
    int32_t sa = gfx_sin(ang);

    #define ROTX(lx, ly) (cx + (((lx) * ca - (ly) * sa + 2048) >> 12))
    #define ROTY(lx, ly) (cy + (((lx) * sa + (ly) * ca + 2048) >> 12))

    int tx = ROTX(-9, 0);
    int ty = ROTY(-9, 0);

    /* Thruster plasma flame */
    if (s->thrusting) {
        soft_glow_disc(fb, tx - 3, ty + 1, 14, rgb565(255, 120, 20), 130);
        int flick = (int)((s->time_ms >> 4) & 3U);
        int flen = 17 + flick * 2;
        int fx_tip = ROTX(-9 - flen, 1);
        int fy_tip = ROTY(-9 - flen, 1);
        int ft_x = ROTX(-8, -4), ft_y = ROTY(-8, -4);
        int fb_x = ROTX(-8,  4), fb_y = ROTY(-8,  4);
        gfx_fill_tri(fb, ft_x, ft_y, fx_tip, fy_tip, fb_x, fb_y, rgb565(255, 95, 18));

        int mx_tip = ROTX(-9 - (flen * 2) / 3, 1);
        int my_tip = ROTY(-9 - (flen * 2) / 3, 1);
        int mt_x = ROTX(-8, -2), mt_y = ROTY(-8, -2);
        int mb_x = ROTX(-8,  2), mb_y = ROTY(-8,  2);
        gfx_fill_tri(fb, mt_x, mt_y, mx_tip, my_tip, mb_x, mb_y, rgb565(255, 210, 45));

        int wx_tip = ROTX(-14, 0);
        int wy_tip = ROTY(-14, 0);
        gfx_fill_tri(fb, mt_x, mt_y, wx_tip, wy_tip, mb_x, mb_y, rgb565(255, 252, 225));
    } else {
        soft_glow_disc(fb, tx - 1, ty, 10, rgb565(45, 245, 175), 85);
        int ft_x = ROTX(-8, -2), ft_y = ROTY(-8, -2);
        int fb_x = ROTX(-8,  2), fb_y = ROTY(-8,  2);
        int ix = ROTX(-13, 0), iy = ROTY(-13, 0);
        gfx_fill_tri(fb, ft_x, ft_y, ix, iy, fb_x, fb_y, rgb565(45, 245, 210));
    }

    /* Delta hull geometry */
    int nose_x = ROTX(11, 0), nose_y = ROTY(11, 0);
    int top_x  = ROTX(-8, -7), top_y  = ROTY(-8, -7);
    int mid_x  = ROTX(-5, 0),  mid_y  = ROTY(-5, 0);
    int bot_x  = ROTX(-8,  7), bot_y  = ROTY(-8,  7);

    /* Upper sunlit delta wing & lower shaded delta wing */
    gfx_fill_tri(fb, top_x, top_y, nose_x, nose_y, mid_x, mid_y, rgb565(190, 225, 248));
    gfx_fill_tri(fb, mid_x, mid_y, nose_x, nose_y, bot_x, bot_y, rgb565(72, 118, 165));

    /* Emerald wingtip accent */
    int wt_x = ROTX(-4, -5), wt_y = ROTY(-4, -5);
    int wb_x = ROTX(-4,  5), wb_y = ROTY(-4,  5);
    gfx_line_glow(fb, top_x, top_y, wt_x, wt_y, rgb565(180, 255, 230), rgb565(45, 245, 175));
    gfx_line(fb, bot_x, bot_y, wb_x, wb_y, rgb565(45, 245, 175));

    /* Glowing cockpit canopy */
    int c0x = ROTX(4, 0),  c0y = ROTY(4, 0);
    int c1x = ROTX(-1, -3), c1y = ROTY(-1, -3);
    int c2x = ROTX(-2, 1),  c2y = ROTY(-2, 1);
    gfx_fill_tri(fb, c1x, c1y, c0x, c0y, c2x, c2y, rgb565(45, 245, 255));
    gfx_pixel(fb, ROTX(1, -1), ROTY(1, -1), rgb565(250, 255, 255));

    /* Crisp fuselage nose highlight */
    gfx_line(fb, top_x, top_y, nose_x, nose_y, rgb565(235, 250, 255));
    gfx_line(fb, nose_x, nose_y, bot_x, bot_y, rgb565(110, 170, 215));

    #undef ROTX
    #undef ROTY
}

static void draw_energy_core(uint16_t *fb, const EnergyCore *c, uint32_t t_ms) {
    if (!c->active) return;
    int cx = (c->x_q12 + 2048) >> 12;
    int cy = (c->y_q12 + 2048) >> 12;
    if (cx < -16 || cx > SCREEN_W + 16) return;

    soft_glow_disc(fb, cx, cy, 13, rgb565(255, 195, 40), 115);
    int ang = (int)((t_ms >> 3) + c->phase) & 255;
    int32_t ca = gfx_cos(ang), sa = gfx_sin(ang);
    int lx[4] = {0, 6, 0, -6}, ly[4] = {-6, 0, 6, 0};
    int qx[4], qy[4];
    for (int i = 0; i < 4; i++) {
        qx[i] = cx + ((lx[i] * ca - ly[i] * sa + 2048) >> 12);
        qy[i] = cy + ((lx[i] * sa + ly[i] * ca + 2048) >> 12);
    }
    gfx_fill_quad(fb, qx[0], qy[0], qx[1], qy[1], qx[2], qy[2], qx[3], qy[3], rgb565(255, 190, 30));
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        gfx_line(fb, qx[i], qy[i], qx[j], qy[j], rgb565(255, 245, 155));
    }
    gfx_fill_circle(fb, cx, cy, 2, rgb565(255, 255, 235));
}

static AppResult cave_tick(void *arena, uint16_t *fb, const AppInput *in) {
    CaveState *s = (CaveState *)arena;
    int32_t dt = (int32_t)in->dt_ms;
    if (dt < 1) dt = 1;
    if (dt > 40) dt = 40;
    s->time_ms += (uint32_t)dt;

    if (s->dead) {
        s->death_ms += (uint32_t)dt;
        if (s->hitstop_ms > 0) {
            s->hitstop_ms = (s->hitstop_ms > (uint16_t)dt) ? (s->hitstop_ms - (uint16_t)dt) : 0;
        }
        if (s->shake_ms > 0) {
            s->shake_ms = (s->shake_ms > (uint16_t)dt) ? (s->shake_ms - (uint16_t)dt) : 0;
        }
        if (s->wait_release_on_death && !in->down) {
            s->wait_release_on_death = false;
        }
        if (s->death_ms >= 350 && !s->wait_release_on_death) {
            if (in->tap) {
                cave_init(arena);
                return APP_RES_CONTINUE;
            }
            if (in->down && in->hold_ms >= 600) {
                return APP_RES_EXIT_TO_MENU;
            }
        }
    } else {
        /* Input: continuous hold thrusts upward; single tap triggers crisp 155ms burn */
        if (in->pressed) {
            if (s->vy_q12 > PX_S(35)) s->vy_q12 = PX_S(35);
            s->vy_q12 -= PX_S(38);
            s->tap_boost_ms = 155;
        }
        if (in->released) {
            s->tap_boost_ms = 0;
        }
        if (s->tap_boost_ms > 0) {
            s->tap_boost_ms = (s->tap_boost_ms > (uint16_t)dt) ? (s->tap_boost_ms - (uint16_t)dt) : 0;
        }
        s->thrusting = in->down || (s->tap_boost_ms > 0);

        /* Ship vertical physics */
        int32_t acc = PX_S(340);
        if (s->thrusting) acc -= PX_S(720);
        s->vy_q12 += (acc * dt) >> 10;
        if (s->vy_q12 < -PX_S(165)) s->vy_q12 = -PX_S(165);
        if (s->vy_q12 >  PX_S(175)) s->vy_q12 =  PX_S(175);
        s->y_q12 += (s->vy_q12 * dt) >> 10;

        /* Thruster ember particles */
        if (s->thrusting) {
            for (int k = 0; k < 2; k++) {
                uint32_t r = xorshift32(&s->rng);
                int32_t vx = -PX_S(85 + (int32_t)(r % 65));
                int32_t vy = PX_S(20 + (int32_t)((r >> 8) % 55));
                uint16_t col = ((r >> 16) % 3U == 0U) ? rgb565(255, 245, 165)
                             : (((r >> 16) & 1U) ? rgb565(255, 195, 45) : rgb565(255, 90, 20));
                spawn_particle(s, (SHIP_X - 10) * Q12_ONE, s->y_q12 + 2 * Q12_ONE,
                               vx, vy, 180 + (r % 140), col, (r & 1U) ? 2 : 1);
            }
        }

        /* Tunnel scroll & speed scaling */
        int spd = 96 + (int)(s->score / 3U);
        if (spd > 148) spd = 148;
        s->speed_q12 = PX_S(spd);

        int32_t dx_q12 = (s->speed_q12 * dt) >> 10;
        s->dist_q12 += (uint32_t)dx_q12;
        while (s->dist_q12 >= s->next_dist_pt_q12) {
            s->score++;
            s->next_dist_pt_q12 += 96 * Q12_ONE;
        }

        s->col_off_q12 += dx_q12;
        while (s->col_off_q12 >= COL_STEP * Q12_ONE) {
            s->col_off_q12 -= COL_STEP * Q12_ONE;
            memmove(&s->cols[0], &s->cols[1], sizeof(CaveCol) * (COL_COUNT - 1));
            gen_next_col(s, &s->cols[COL_COUNT - 1], false);
        }

        /* Parallax pillars & cave spores */
        for (int i = 0; i < PILLAR_COUNT; i++) {
            s->pillars[i].x -= (int16_t)((dx_q12 * 35) / (100 * Q12_ONE) + 1);
            if (s->pillars[i].x + s->pillars[i].w < -8) {
                uint32_t r = xorshift32(&s->rng);
                s->pillars[i].x = SCREEN_W + 24 + (int16_t)(r % 45);
                s->pillars[i].gap_y = (uint8_t)(66 + ((r >> 8) % 38));
            }
        }
        for (int i = 0; i < SPORE_COUNT; i++) {
            s->spores[i].x -= (int16_t)s->spores[i].spd;
            if (s->spores[i].x < 0) {
                s->spores[i].x = SCREEN_W - 1;
                s->spores[i].y = (int16_t)(30 + (xorshift32(&s->rng) % 112));
            }
        }

        /* World-anchored trail */
        s->trail_head = (uint8_t)((s->trail_head + 1) % TRAIL_LEN);
        s->trail_wx[s->trail_head] = (int32_t)(s->dist_q12 >> 12) + SHIP_X - 8;
        s->trail_y[s->trail_head] = (int16_t)(s->y_q12 >> 12);
        if (s->trail_count < TRAIL_LEN) s->trail_count++;

        /* Collectible Golden Energy Cores (magnetic pull + pickup) */
        int32_t max_cx = 0;
        for (int i = 0; i < CORE_COUNT; i++) {
            s->cores[i].x_q12 -= dx_q12;
            if (s->cores[i].x_q12 > max_cx) max_cx = s->cores[i].x_q12;
        }
        int sy_px = s->y_q12 >> 12;
        for (int i = 0; i < CORE_COUNT; i++) {
            EnergyCore *c = &s->cores[i];
            if (c->x_q12 < -20 * Q12_ONE) {
                uint32_t r = xorshift32(&s->rng);
                c->x_q12 = max_cx + (132 + (int32_t)(r % 64)) * Q12_ONE;
                max_cx = c->x_q12;
                int col_idx = (c->x_q12 >> 12) / COL_STEP;
                if (col_idx >= COL_COUNT) col_idx = COL_COUNT - 1;
                if (col_idx < 0) col_idx = 0;
                int ctop = s->cols[col_idx].ceil_y + 20;
                int cbot = s->cols[col_idx].floor_y - 20;
                if (cbot <= ctop) { ctop = 72; cbot = 100; }
                c->y_q12 = (ctop + (int32_t)((r >> 8) % (uint32_t)(cbot - ctop))) * Q12_ONE;
                c->vx_q12 = 0;
                c->vy_q12 = 0;
                c->active = true;
            }
            if (!c->active) continue;

            int cx_px = c->x_q12 >> 12;
            int cy_px = c->y_q12 >> 12;
            int ddx = SHIP_X - cx_px;
            int ddy = sy_px - cy_px;
            int dist2 = ddx * ddx + ddy * ddy;

            if (dist2 < 14 * 14) {
                c->active = false;
                s->score += 5;
                spawn_ring(s, cx_px, cy_px, 300, rgb565(255, 215, 55));
                spawn_popup(s, SHIP_X * Q12_ONE, (sy_px - 16) * Q12_ONE, 5, rgb565(255, 242, 95));
                for (int p = 0; p < 16; p++) {
                    uint8_t ang = (uint8_t)(p * 16);
                    int32_t vx = (gfx_cos(ang) * PX_S(95)) >> 12;
                    int32_t vy = (gfx_sin(ang) * PX_S(95)) >> 12;
                    spawn_particle(s, c->x_q12, c->y_q12, vx, vy, 300,
                                   (p & 1) ? rgb565(255, 225, 65) : rgb565(45, 245, 175), 2);
                }
                s->led_flash_ms = 220;
                s->led_fr = 50; s->led_fg = 255; s->led_fb = 90;
            } else if (dist2 < 38 * 38) {
                uint32_t d = isqrt32((uint32_t)dist2);
                if (d < 1) d = 1;
                c->x_q12 += ((ddx * PX_S(140) / (int32_t)d) * dt) >> 10;
                c->y_q12 += ((ddy * PX_S(140) / (int32_t)d) * dt) >> 10;
            }
        }

        /* Cavern collision check around SHIP_X */
        int col_i = (SHIP_X + (s->col_off_q12 >> 12)) / COL_STEP;
        if (col_i < 0) col_i = 0;
        if (col_i >= COL_COUNT - 1) col_i = COL_COUNT - 2;
        int c_top = (s->cols[col_i].ceil_y + s->cols[col_i + 1].ceil_y) / 2;
        int c_bot = (s->cols[col_i].floor_y + s->cols[col_i + 1].floor_y) / 2;
        c_top += s->cols[col_i].ceil_shard / 2;
        c_bot -= s->cols[col_i].floor_shard / 2;
        if (sy_px - 5 <= c_top || sy_px + 5 >= c_bot) {
            trigger_death(s, in);
        }
    }

    if (s->hitstop_ms == 0) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            Particle *p = &s->parts[i];
            if (p->life_ms > 0) {
                p->x_q12 += (p->vx_q12 * dt) >> 10;
                p->y_q12 += (p->vy_q12 * dt) >> 10;
                p->life_ms = (p->life_ms > (uint16_t)dt) ? (p->life_ms - (uint16_t)dt) : 0;
            }
        }
        for (int i = 0; i < MAX_RINGS; i++) {
            if (s->rings[i].max_ms > 0) {
                s->rings[i].age_ms += (uint16_t)dt;
                if (s->rings[i].age_ms >= s->rings[i].max_ms) s->rings[i].max_ms = 0;
            }
        }
        for (int i = 0; i < MAX_POPUPS; i++) {
            if (s->popups[i].max_ms > 0) {
                s->popups[i].y_q12 -= (PX_S(26) * dt) >> 10;
                s->popups[i].age_ms += (uint16_t)dt;
                if (s->popups[i].age_ms >= s->popups[i].max_ms) s->popups[i].max_ms = 0;
            }
        }
    }

    /* LED sync */
    if (s->dead) {
        uint8_t pulse = (uint8_t)(120 + (gfx_sin((int)(s->time_ms >> 3)) >> 6));
        board_led_set(pulse, 15, 25);
    } else if (s->led_flash_ms > 0) {
        s->led_flash_ms = (s->led_flash_ms > (uint16_t)dt) ? (s->led_flash_ms - (uint16_t)dt) : 0;
        board_led_set(s->led_fr, s->led_fg, s->led_fb);
    } else if (s->thrusting) {
        board_led_set(255, 145, 25);
    } else {
        board_led_set(35, 225, 165);
    }

    int shx = 0, shy = 0;
    if (s->shake_ms > 0) {
        int mag = ((int)s->shake_mag * (int)s->shake_ms) / 300;
        if (mag < 1) mag = 1;
        shx = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
        shy = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
    }
    gfx_set_offset(shx, shy);

    /* 1. Subterranean bioluminescent dithered cavern gradient */
    gfx_grad_v_dither(fb, -8, -8, SCREEN_W + 16, SCREEN_H + 16,
                      rgb565(8, 12, 26), rgb565(6, 28, 34));

    /* 2. Parallax background rock stalactites & stalagmites */
    for (int i = 0; i < PILLAR_COUNT; i++) {
        const BgPillar *p = &s->pillars[i];
        int top_h = p->gap_y - p->gap_h / 2;
        int bot_y = p->gap_y + p->gap_h / 2;
        int pw = p->w;
        gfx_fill_quad(fb, p->x, 0, p->x + pw, 0, p->x + pw - 3, top_h, p->x + 3, top_h, rgb565(12, 22, 38));
        gfx_fill_tri(fb, p->x + 3, top_h, p->x + pw - 3, top_h, p->x + pw / 2, top_h + 10, rgb565(12, 22, 38));
        gfx_line(fb, p->x + 3, top_h, p->x + pw / 2, top_h + 10, rgb565(22, 66, 80));

        gfx_fill_quad(fb, p->x + 3, bot_y, p->x + pw - 3, bot_y, p->x + pw, SCREEN_H, p->x, SCREEN_H, rgb565(12, 22, 38));
        gfx_fill_tri(fb, p->x + 3, bot_y, p->x + pw / 2, bot_y - 10, p->x + pw - 3, bot_y, rgb565(12, 22, 38));
        gfx_line(fb, p->x + 3, bot_y, p->x + pw / 2, bot_y - 10, rgb565(22, 66, 80));
    }

    /* 3. Drifting bioluminescent spores */
    for (int i = 0; i < SPORE_COUNT; i++) {
        uint8_t br = (uint8_t)(110 + (gfx_sin((int)(s->spores[i].phase + (s->time_ms >> 4))) >> 5));
        int dy = (gfx_sin((int)(s->spores[i].phase + (s->time_ms >> 5))) * 3) >> 12;
        uint16_t sc = dim565((i & 1) ? rgb565(45, 245, 175) : rgb565(90, 225, 255), br);
        gfx_pixel_add(fb, s->spores[i].x, s->spores[i].y + dy, sc);
    }

    /* 4. Multi-layer rocky ceiling & floor with glowing emerald crystal veins */
    draw_cavern_walls(fb, s);

    /* 5. Golden energy cores */
    for (int i = 0; i < CORE_COUNT; i++) {
        draw_energy_core(fb, &s->cores[i], s->time_ms);
    }

    /* 6. Engine trail */
    int32_t dist_px = (int32_t)(s->dist_q12 >> 12);
    for (int i = 0; i < (int)s->trail_count - 1; i++) {
        int idx0 = (s->trail_head - i + TRAIL_LEN) % TRAIL_LEN;
        int idx1 = (s->trail_head - i - 1 + TRAIL_LEN) % TRAIL_LEN;
        int x0 = (int)(s->trail_wx[idx0] - dist_px);
        int x1 = (int)(s->trail_wx[idx1] - dist_px);
        uint8_t a = (uint8_t)(180 - i * 14);
        uint16_t tc = s->thrusting ? rgb565(255, 170, 45) : rgb565(45, 245, 175);
        gfx_line_blend(fb, x0, s->trail_y[idx0], x1, s->trail_y[idx1], tc, a);
    }

    /* 7. Shockwaves, Starship & Particles */
    for (int i = 0; i < MAX_RINGS; i++) {
        if (s->rings[i].max_ms > 0) {
            uint32_t p = (s->rings[i].age_ms * 255U) / s->rings[i].max_ms;
            int rad = 6 + (int)((p * 18U) >> 8);
            uint8_t inten = (uint8_t)(210 - ((p * 190U) >> 8));
            gfx_ring_glow(fb, s->rings[i].x, s->rings[i].y, rad, 3, s->rings[i].color, inten);
        }
    }

    if (!s->dead || s->death_ms < 180) {
        draw_starship(fb, s);
    }

    for (int i = 0; i < MAX_PARTICLES; i++) {
        const Particle *p = &s->parts[i];
        if (p->life_ms > 0) {
            uint8_t fade = (uint8_t)(((uint32_t)p->life_ms * 255U) / p->max_ms);
            uint16_t col = dim565(p->color, fade);
            int px = p->x_q12 >> 12;
            int py = p->y_q12 >> 12;
            if (p->size <= 1) gfx_pixel_add(fb, px, py, col);
            else gfx_fill_rect(fb, px, py, p->size, p->size, col);
        }
    }

    for (int i = 0; i < MAX_POPUPS; i++) {
        if (s->popups[i].max_ms > 0) {
            uint16_t age = s->popups[i].age_ms;
            uint16_t half = s->popups[i].max_ms / 2;
            uint8_t fade = (age <= half) ? 255
                : (uint8_t)(255 - (((age - half) * 240U) / (s->popups[i].max_ms - half)));
            char pbuf[8];
            snprintf(pbuf, sizeof(pbuf), "+%d", (int)s->popups[i].val);
            gfx_text_outline(fb, s->popups[i].x_q12 >> 12, s->popups[i].y_q12 >> 12,
                             pbuf, dim565(s->popups[i].color, fade), dim565(rgb565(6, 12, 20), fade), 1);
        }
    }

    /* 8. Safe-area HUD */
    gfx_set_offset(0, 0);

    if (!s->dead || s->death_ms < 250) {
        gfx_big_number(fb, SCREEN_W / 2, 10, s->score, rgb565(255, 255, 255), rgb565(45, 245, 175));

        char best_buf[20];
        uint32_t show_best = (s->score > s->best) ? s->score : s->best;
        snprintf(best_buf, sizeof(best_buf), "BEST %lu", (unsigned long)show_best);
        int bw = gfx_text_width(best_buf, 1) + 12;
        gfx_draw_pill(fb, SCREEN_W - 20 - bw, 10, best_buf,
                      rgb565(10, 26, 30), rgb565(45, 245, 175), rgb565(195, 255, 232));
    } else {
        gfx_draw_gameover_card(fb, "CAVE THRUSTER", s->score, s->best, s->is_new_best,
                               rgb565(45, 245, 175), s->death_ms);
        if (!s->wait_release_on_death && in->down && in->hold_ms >= 150) {
            uint32_t p = ((in->hold_ms - 150U) * 255U) / 450U;
            if (p > 255) p = 255;
            gfx_draw_hold_bar(fb, (uint8_t)p, rgb565(45, 245, 175));
        }
    }

    return APP_RES_CONTINUE;
}

/* Strictly clipped miniature preview renderer */
static inline void pv_px(uint16_t *fb, int x, int y, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x >= x0 && x < x1 && y >= y0 && y < y1) fb[y * SCREEN_W + x] = c;
}

static void pv_hline(uint16_t *fb, int x, int y, int w, int x0, int y0, int x1, int y1, uint16_t c) {
    if (y < y0 || y >= y1 || w <= 0) return;
    int lx = x < x0 ? x0 : x;
    int rx = (x + w > x1) ? x1 : (x + w);
    uint16_t *row = fb + y * SCREEN_W;
    for (int px = lx; px < rx; px++) row[px] = c;
}

static void pv_vline(uint16_t *fb, int x, int y, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x < x0 || x >= x1 || h <= 0) return;
    int ty = y < y0 ? y0 : y;
    int by = (y + h > y1) ? y1 : (y + h);
    for (int py = ty; py < by; py++) fb[py * SCREEN_W + x] = c;
}

static void pv_tri(uint16_t *fb, int ax, int ay, int bx, int by, int cx, int cy,
                   int x0, int y0, int x1, int y1, uint16_t c) {
    if (ay > by) { int t = ay; ay = by; by = t; t = ax; ax = bx; bx = t; }
    if (by > cy) { int t = by; by = cy; cy = t; t = bx; bx = cx; cx = t; }
    if (ay > by) { int t = ay; ay = by; by = t; t = ax; ax = bx; bx = t; }
    if (ay == cy) return;
    int th = cy - ay;
    for (int i = 0; i <= th; i++) {
        bool sec = (i > by - ay) || (by == ay);
        int sh = sec ? (cy - by) : (by - ay);
        if (sh == 0) sh = 1;
        int lx = ax + ((cx - ax) * i) / th;
        int rx = sec ? (bx + ((cx - bx) * (i - (by - ay))) / sh) : (ax + ((bx - ax) * i) / sh);
        if (lx > rx) { int t = lx; lx = rx; rx = t; }
        pv_hline(fb, lx, ay + i, rx - lx + 1, x0, y0, x1, y1, c);
    }
}

static void cave_draw_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = (rx + rw > SCREEN_W) ? SCREEN_W : (rx + rw);
    int y1 = (ry + rh > SCREEN_H) ? SCREEN_H : (ry + rh);
    if (x0 >= x1 || y0 >= y1) return;

    int den = rh > 1 ? rh : 1;
    for (int py = y0; py < y1; py++) {
        uint8_t t = (uint8_t)(((py - ry) * 255) / den);
        pv_hline(fb, x0, py, x1 - x0, x0, y0, x1, y1, lerp565(rgb565(8, 12, 26), rgb565(6, 28, 34), t));
    }

    int scroll = (int)((t_ms * 48U) >> 10);
    for (int x = rx; x < rx + rw; x++) {
        int wx = x - rx + scroll;
        int wave = (gfx_sin((wx * 5) & 255) * 6) >> 12;
        int c_y = ry + 11 + wave;
        int f_y = ry + rh - 11 + ((gfx_cos((wx * 4) & 255) * 5) >> 12);
        pv_vline(fb, x, ry, c_y - ry, x0, y0, x1, y1, rgb565(14, 18, 34));
        pv_vline(fb, x, c_y - 4, 3, x0, y0, x1, y1, rgb565(24, 48, 66));
        pv_vline(fb, x, c_y - 1, 2, x0, y0, x1, y1, rgb565(45, 245, 175));
        pv_px(fb, x, c_y + 1, x0, y0, x1, y1, rgb565(180, 255, 230));
        pv_vline(fb, x, f_y, ry + rh - f_y, x0, y0, x1, y1, rgb565(14, 18, 34));
        pv_vline(fb, x, f_y + 1, 3, x0, y0, x1, y1, rgb565(24, 48, 66));
        pv_vline(fb, x, f_y, 2, x0, y0, x1, y1, rgb565(45, 245, 175));
        pv_px(fb, x, f_y - 1, x0, y0, x1, y1, rgb565(180, 255, 230));
        if ((wx % 26) == 8) {
            pv_tri(fb, x - 2, c_y + 1, x, c_y + 6, x + 2, c_y + 1, x0, y0, x1, y1, rgb565(70, 248, 200));
        }
        if ((wx % 31) == 15) {
            pv_tri(fb, x - 2, f_y - 1, x, f_y - 6, x + 2, f_y - 1, x0, y0, x1, y1, rgb565(70, 248, 200));
        }
    }

    /* Glowing golden energy core ahead */
    int gx = rx + ((rw * 3) / 4);
    int gy = ry + rh / 2 + ((gfx_sin((int)(t_ms >> 4)) * 4) >> 12);
    pv_tri(fb, gx, gy - 4, gx + 4, gy, gx, gy + 4, x0, y0, x1, y1, rgb565(255, 200, 40));
    pv_tri(fb, gx, gy - 4, gx - 4, gy, gx, gy + 4, x0, y0, x1, y1, rgb565(255, 235, 120));

    /* Delta starship & orange thruster flame */
    int sx = rx + rw / 3;
    int sy = ry + rh / 2 + ((gfx_sin((int)(t_ms >> 3)) * 5) >> 12);
    int fl = 9 + (int)((t_ms >> 4) & 3);
    pv_tri(fb, sx - 6, sy - 3, sx - 6 - fl, sy, sx - 6, sy + 3, x0, y0, x1, y1, rgb565(255, 110, 20));
    pv_tri(fb, sx - 6, sy - 2, sx - 4 - fl / 2, sy, sx - 6, sy + 2, x0, y0, x1, y1, rgb565(255, 230, 80));
    pv_tri(fb, sx - 6, sy - 5, sx + 8, sy, sx - 4, sy, x0, y0, x1, y1, rgb565(195, 228, 250));
    pv_tri(fb, sx - 4, sy, sx + 8, sy, sx - 6, sy + 5, x0, y0, x1, y1, rgb565(80, 125, 175));
    pv_px(fb, sx + 1, sy - 1, x0, y0, x1, y1, rgb565(45, 245, 255));
}

const AppDesc g_app_cave = {
    .id = CAVE_GAME_ID,
    .name = "CAVE THRUSTER",
    .tagline = "CRYSTAL CAVERN",
    .is_game = true,
    .accent = 0x2FB5, /* rgb565(45, 245, 175) */
    .led_r = 35,
    .led_g = 245,
    .led_b = 165,
    .init = cave_init,
    .tick = cave_tick,
    .draw_preview = cave_draw_preview,
};
