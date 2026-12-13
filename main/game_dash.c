#include "app.h"
#include "board.h"
#include "esp_attr.h"
#include "gfx.h"

#include <stdio.h>
#include <string.h>

#define DASH_GAME_ID    2
#define GROUND_Y        124
#define CUBE_X          68
#define CUBE_HALF       10
#define OBS_COUNT       5
#define MAX_PARTICLES   64
#define MAX_RINGS       6
#define MAX_POPUPS      6
#define TRAIL_LEN       12
#define STAR_COUNT      26
#define STREAK_COUNT    8

#define Q12_ONE         4096
#define PX_S(v)         ((int32_t)((v) * 4194))

typedef enum {
    OBS_SPIKE = 0,
    OBS_DOUBLE,
    OBS_HOVER,
    OBS_BOOST,
} ObsKind;

typedef struct {
    int32_t x_q12;
    ObsKind kind;
    bool    passed;
    uint8_t phase;
} Obstacle;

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
} Star;

typedef struct {
    int16_t x, y;
    uint8_t len;
    uint8_t spd;
} Streak;

typedef struct {
    uint32_t rng;
    uint32_t time_ms;
    uint32_t scroll_q12;

    /* Cube hero */
    int32_t  y_q12;
    int32_t  vy_q12;
    int32_t  ang_q8;
    int32_t  target_ang_q8;
    bool     on_ground;
    bool     dbl_avail;
    uint16_t jump_hold_ms;
    uint16_t squash_ms;
    uint16_t boost_fx_ms;

    int32_t  trail_wx[TRAIL_LEN];
    int16_t  trail_y[TRAIL_LEN];
    uint8_t  trail_head;
    uint8_t  trail_count;

    /* Obstacles & speed */
    Obstacle obs[OBS_COUNT];
    int32_t  speed_q12;

    /* Score & Game Over */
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
    Star       stars[STAR_COUNT];
    Streak     streaks[STREAK_COUNT];
    Particle   parts[MAX_PARTICLES];
    ShockRing  rings[MAX_RINGS];
    ScorePopup popups[MAX_POPUPS];
} DashState;

_Static_assert(sizeof(DashState) <= APP_ARENA_SIZE, "DashState exceeds 64KB arena");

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
    *state = x ? x : 0x9E3779B9U;
    return *state;
}

static void spawn_particle(DashState *s, int32_t x_q12, int32_t y_q12,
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

static void spawn_ring(DashState *s, int16_t x, int16_t y, uint16_t max_ms, uint16_t color) {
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

static void spawn_popup(DashState *s, int32_t x_q12, int32_t y_q12, int8_t val, uint16_t color) {
    for (int i = 0; i < MAX_POPUPS; i++) {
        if (s->popups[i].max_ms == 0) {
            s->popups[i].x_q12 = x_q12;
            s->popups[i].y_q12 = y_q12;
            s->popups[i].age_ms = 0;
            s->popups[i].max_ms = 900;
            s->popups[i].val = val;
            s->popups[i].color = color;
            return;
        }
    }
}

static int32_t calc_speed(uint32_t score) {
    int spd = 135 + (int)(score * 3U);
    if (spd > 210) spd = 210;
    return PX_S(spd);
}

static void dash_init(void *arena) {
    DashState *s = (DashState *)arena;
    memset(s, 0, sizeof(*s));

    s->rng = 0xDA54C0DEU;
    s->best = board_highscore_get(DASH_GAME_ID);
    s->y_q12 = (GROUND_Y - CUBE_HALF) * Q12_ONE;
    s->on_ground = true;
    s->dbl_avail = true;
    s->speed_q12 = calc_speed(0);
    s->trail_head = 0;
    s->trail_count = 0;

    for (int i = 0; i < STAR_COUNT; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->stars[i].x = (int16_t)(r % SCREEN_W);
        s->stars[i].y = (int16_t)(5 + ((r >> 10) % 66));
        s->stars[i].phase = (uint8_t)(r >> 18);
    }

    for (int i = 0; i < STREAK_COUNT; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->streaks[i].x = (int16_t)(r % SCREEN_W);
        s->streaks[i].y = (int16_t)(16 + ((r >> 10) % 98));
        s->streaks[i].len = (uint8_t)(14 + ((r >> 18) % 24));
        s->streaks[i].spd = (uint8_t)(2 + ((r >> 24) & 3));
    }

    static const int16_t init_x[OBS_COUNT] = {195, 355, 465, 595, 735};
    static const ObsKind init_k[OBS_COUNT] = {OBS_SPIKE, OBS_DOUBLE, OBS_BOOST, OBS_HOVER, OBS_SPIKE};
    for (int i = 0; i < OBS_COUNT; i++) {
        s->obs[i].x_q12 = init_x[i] * Q12_ONE;
        s->obs[i].kind = init_k[i];
        s->obs[i].passed = false;
        s->obs[i].phase = (uint8_t)(i * 53);
    }

    board_led_set(255, 45, 200);
}

static void trigger_death(DashState *s, const AppInput *in) {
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
        board_highscore_set(DASH_GAME_ID, s->best);
    }

    int16_t cy = (int16_t)(s->y_q12 >> 12);
    spawn_ring(s, CUBE_X, cy, 420, rgb565(255, 65, 210));
    spawn_ring(s, CUBE_X, cy, 300, rgb565(0, 235, 255));
    for (int i = 0; i < 28; i++) {
        uint8_t ang = (uint8_t)(i * 9 + (xorshift32(&s->rng) & 7));
        int32_t spd = 65 + (int32_t)(xorshift32(&s->rng) % 150);
        int32_t vx = mul_q12(gfx_cos(ang), PX_S(spd));
        int32_t vy = mul_q12(gfx_sin(ang), PX_S(spd));
        uint16_t col = (i % 3 == 0) ? rgb565(255, 230, 80) : ((i & 1) ? rgb565(255, 65, 210) : rgb565(0, 235, 255));
        spawn_particle(s, CUBE_X * Q12_ONE, s->y_q12, vx, vy, 380 + (i % 5) * 70, col, (i & 3) ? 2 : 3);
    }
    board_led_set(255, 25, 25);
}

static void IRAM_ATTR draw_retro_sun(uint16_t *fb, int cx, int cy, int r) {
    soft_glow_disc(fb, cx, cy, r + 9, rgb565(255, 55, 145), 88);
    int r4 = 4 * r * r + 2 * r;
    for (int dy = -r; dy <= r; dy++) {
        /* Classic OutRun horizontal cutouts in lower hemisphere */
        if (dy >= 2 && dy <= 3) continue;
        if (dy >= 9 && dy <= 11) continue;
        if (dy >= 17 && dy <= 20) continue;
        if (dy >= 25 && dy <= 29) continue;

        int py = cy + dy;
        if (py < 0 || py >= GROUND_Y) continue;
        int d2y = 4 * dy * dy;
        int dx = 0;
        while (4 * (dx + 1) * (dx + 1) + d2y <= r4) dx++;
        uint8_t t = (uint8_t)(((dy + r) * 255) / (2 * r));
        uint16_t col = (t < 128)
            ? lerp565(rgb565(255, 245, 95), rgb565(255, 125, 38), (uint8_t)(t * 2))
            : lerp565(rgb565(255, 125, 38), rgb565(255, 32, 138), (uint8_t)((t - 128) * 2));
        gfx_hline(fb, cx - dx, py, 2 * dx + 1, col);
    }
}

static void IRAM_ATTR draw_mountains(uint16_t *fb, int32_t scroll_px) {
    static const int8_t peaks[10] = {15, 27, 11, 31, 17, 24, 13, 29, 19, 14};
    static const uint8_t widths[10] = {34, 46, 28, 48, 36, 40, 30, 44, 38, 32};
    int period = 0;
    for (int i = 0; i < 10; i++) period += widths[i] - 4;
    int off = (int)((scroll_px >> 3) % period);
    if (off < 0) off += period;

    for (int pass = 0; pass < 2; pass++) {
        int x = pass * period - off;
        for (int i = 0; i < 10; i++) {
            int seg_w = widths[i];
            int bx = x;
            x += seg_w - 4;
            if (bx + seg_w < -8 || bx >= SCREEN_W + 8) continue;
            int h = peaks[i];
            int px = bx + (seg_w * 4) / 9;
            int py = GROUND_Y - h;
            gfx_fill_tri(fb, bx, GROUND_Y, px, py, px, GROUND_Y, rgb565(24, 14, 54));
            gfx_fill_tri(fb, px, GROUND_Y, px, py, bx + seg_w, GROUND_Y, rgb565(14, 8, 34));
            gfx_line(fb, bx, GROUND_Y, px, py, rgb565(215, 55, 195));
            gfx_line(fb, px, py, bx + seg_w, GROUND_Y, rgb565(125, 32, 145));
        }
    }
}

static void IRAM_ATTR draw_floor_grid(uint16_t *fb, int32_t scroll_px) {
    gfx_grad_v_dither(fb, -8, GROUND_Y, SCREEN_W + 16, SCREEN_H - GROUND_Y + 8,
                      rgb565(24, 6, 44), rgb565(8, 3, 20));

    /* Horizon glow rail */
    gfx_hline_blend(fb, -8, GROUND_Y - 1, SCREEN_W + 16, rgb565(255, 60, 210), 110);
    gfx_hline(fb, -8, GROUND_Y, SCREEN_W + 16, rgb565(255, 205, 255));
    gfx_hline(fb, -8, GROUND_Y + 1, SCREEN_W + 16, rgb565(255, 55, 205));

    /* Perspective receding rays anchored at vanishing point (160, 88) */
    int ray_sp = 56;
    int ray_off = (int)((scroll_px * 2) % ray_sp);
    if (ray_off < 0) ray_off += ray_sp;
    uint16_t ray_col = rgb565(185, 32, 165);
    for (int xb = -168 - ray_off; xb <= SCREEN_W + 168; xb += ray_sp) {
        int xt = 160 + ((xb - 160) * 36) / 83;
        gfx_line(fb, xt, GROUND_Y + 1, xb, SCREEN_H + 2, ray_col);
    }

    /* Horizontal perspective grid lines accelerating toward foreground */
    uint32_t z_phase = (uint32_t)((scroll_px * 3) & 31);
    for (int i = 0; i < 8; i++) {
        int z = i * 32 + (31 - (int)z_phase); /* 0..255 */
        int y = GROUND_Y + 2 + ((z * z * 46) >> 16);
        uint16_t lc = lerp565(rgb565(135, 22, 130), rgb565(255, 75, 225), (uint8_t)z);
        gfx_hline(fb, -8, y, SCREEN_W + 16, lc);
    }
}

static void draw_spike(uint16_t *fb, int x, int w, int h) {
    int apex_x = x + w / 2;
    int apex_y = GROUND_Y - h;
    gfx_fill_tri(fb, x, GROUND_Y, apex_x, apex_y, apex_x, GROUND_Y, rgb565(215, 40, 175));
    gfx_fill_tri(fb, apex_x, GROUND_Y, apex_x, apex_y, x + w, GROUND_Y, rgb565(110, 18, 108));
    gfx_line_glow(fb, x, GROUND_Y, apex_x, apex_y, rgb565(255, 225, 255), rgb565(255, 55, 210));
    gfx_line_glow(fb, apex_x, apex_y, x + w, GROUND_Y, rgb565(255, 145, 235), rgb565(255, 55, 210));
}

static void draw_obstacle(uint16_t *fb, const Obstacle *o, uint32_t t_ms) {
    int x = (o->x_q12 + 2048) >> 12;
    if (x < -44 || x > SCREEN_W + 12) return;

    switch (o->kind) {
        case OBS_SPIKE:
            draw_spike(fb, x, 18, 21);
            break;
        case OBS_DOUBLE:
            draw_spike(fb, x, 17, 20);
            draw_spike(fb, x + 17, 17, 20);
            break;
        case OBS_HOVER: {
            int bob = (gfx_sin((int)((t_ms >> 3) + o->phase)) * 3) >> 12;
            int by = 84 + bob;
            soft_glow_disc(fb, x + 12, by + 8, 12, rgb565(255, 55, 195), 85);
            gfx_fill_rect(fb, x, by, 24, 15, rgb565(32, 16, 64));
            gfx_fill_rect(fb, x + 4, by + 3, 16, 9, rgb565(190, 35, 165));
            gfx_fill_rect(fb, x + 9, by + 5, 6, 5, rgb565(255, 225, 255));
            gfx_line_glow(fb, x, by, x + 24, by, rgb565(255, 210, 255), rgb565(255, 55, 210));
            gfx_line_glow(fb, x, by + 15, x + 24, by + 15, rgb565(255, 210, 255), rgb565(255, 55, 210));
            gfx_vline(fb, x, by, 16, rgb565(255, 170, 245));
            gfx_vline(fb, x + 24, by, 16, rgb565(255, 170, 245));
            break;
        }
        case OBS_BOOST: {
            soft_glow_disc(fb, x + 11, GROUND_Y - 3, 12, rgb565(255, 200, 35), 115);
            gfx_fill_round_rect(fb, x, GROUND_Y - 5, 22, 5, 2, rgb565(255, 185, 25));
            gfx_hline(fb, x + 2, GROUND_Y - 4, 18, rgb565(255, 250, 170));
            int pulse = (int)((t_ms >> 5) & 7);
            gfx_line(fb, x + 6, GROUND_Y - 7 - (pulse >> 1), x + 11, GROUND_Y - 11 - (pulse >> 1), rgb565(255, 235, 90));
            gfx_line(fb, x + 11, GROUND_Y - 11 - (pulse >> 1), x + 16, GROUND_Y - 7 - (pulse >> 1), rgb565(255, 235, 90));
            break;
        }
    }
}

static void draw_cube_hero(uint16_t *fb, const DashState *s) {
    int cx = CUBE_X;
    int cy = (s->y_q12 + 2048) >> 12;

    int hx = CUBE_HALF;
    int hy = CUBE_HALF;
    if (s->squash_ms > 0) {
        int sq = (s->squash_ms * 3) / 130;
        hx += sq;
        hy -= sq;
        if (hy < 6) hy = 6;
        cy += sq;
    }

    uint16_t glow_col = (s->boost_fx_ms > 0) ? rgb565(255, 200, 45) : rgb565(0, 235, 255);
    soft_glow_disc(fb, cx, cy, 14, glow_col, 95);

    int ang = (s->ang_q8 >> 8) & 255;
    int32_t ca = gfx_cos(ang);
    int32_t sa = gfx_sin(ang);

    /* 4 corners of rotated quad */
    int lx[4] = {-hx,  hx,  hx, -hx};
    int ly[4] = {-hy, -hy,  hy,  hy};
    int ox[4], oy[4], ix[4], iy[4];
    for (int i = 0; i < 4; i++) {
        ox[i] = cx + ((lx[i] * ca - ly[i] * sa + 2048) >> 12);
        oy[i] = cy + ((lx[i] * sa + ly[i] * ca + 2048) >> 12);
        ix[i] = cx + ((((lx[i] * 3) / 5) * ca - ((ly[i] * 3) / 5) * sa + 2048) >> 12);
        iy[i] = cy + ((((lx[i] * 3) / 5) * sa + ((ly[i] * 3) / 5) * ca + 2048) >> 12);
    }

    uint16_t body_col = (s->boost_fx_ms > 0) ? rgb565(90, 48, 12) : rgb565(18, 42, 92);
    uint16_t inner_col = (s->boost_fx_ms > 0) ? rgb565(255, 205, 55) : rgb565(25, 205, 255);
    gfx_fill_quad(fb, ox[0], oy[0], ox[1], oy[1], ox[2], oy[2], ox[3], oy[3], body_col);
    gfx_fill_quad(fb, ix[0], iy[0], ix[1], iy[1], ix[2], iy[2], ix[3], iy[3], inner_col);
    gfx_fill_circle(fb, cx, cy, 2, rgb565(250, 254, 255));

    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        gfx_line_glow(fb, ox[i], oy[i], ox[j], oy[j], rgb565(235, 252, 255), glow_col);
    }
}

static AppResult dash_tick(void *arena, uint16_t *fb, const AppInput *in) {
    DashState *s = (DashState *)arena;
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
                dash_init(arena);
                return APP_RES_CONTINUE;
            }
            if (in->down && in->hold_ms >= 600) {
                return APP_RES_EXIT_TO_MENU;
            }
        }
    } else {
        /* Jump / Double Jump controls */
        if (in->pressed) {
            if (s->on_ground) {
                s->vy_q12 = -PX_S(235);
                s->on_ground = false;
                s->dbl_avail = true;
                s->jump_hold_ms = 0;
                s->squash_ms = 0;
                s->target_ang_q8 += 64 << 8;
                for (int i = 0; i < 8; i++) {
                    uint32_t r = xorshift32(&s->rng);
                    int32_t vx = -PX_S(40 + (int32_t)(r % 80));
                    int32_t vy = -PX_S(20 + (int32_t)((r >> 8) % 65));
                    spawn_particle(s, CUBE_X * Q12_ONE, GROUND_Y * Q12_ONE,
                                   vx, vy, 260, rgb565(255, 85, 225), 2);
                }
                s->led_flash_ms = 100;
                s->led_fr = 255; s->led_fg = 65; s->led_fb = 225;
            } else if (s->dbl_avail) {
                s->vy_q12 = -PX_S(215);
                s->dbl_avail = false;
                s->jump_hold_ms = 200;
                s->target_ang_q8 += 64 << 8;
                int16_t cy = (int16_t)(s->y_q12 >> 12);
                spawn_ring(s, CUBE_X, cy + 4, 280, rgb565(0, 235, 255));
                for (int i = 0; i < 14; i++) {
                    uint8_t ang = (uint8_t)(i * 18);
                    int32_t vx = (gfx_cos(ang) * PX_S(95)) >> 12;
                    int32_t vy = (gfx_sin(ang) * PX_S(65)) >> 12;
                    uint16_t col = (i & 1) ? rgb565(225, 252, 255) : rgb565(0, 235, 255);
                    spawn_particle(s, CUBE_X * Q12_ONE, s->y_q12 + 4 * Q12_ONE,
                                   vx, vy, 280, col, 2);
                }
                s->led_flash_ms = 140;
                s->led_fr = 0; s->led_fg = 235; s->led_fb = 255;
            }
        }

        if (!s->on_ground) {
            int32_t grav = PX_S(760);
            if (in->down && s->vy_q12 < 0 && s->jump_hold_ms < 140) {
                s->jump_hold_ms += (uint16_t)dt;
                grav = PX_S(580);
            }
            s->vy_q12 += (grav * dt) >> 10;
            if (s->vy_q12 > PX_S(320)) s->vy_q12 = PX_S(320);
            s->y_q12 += (s->vy_q12 * dt) >> 10;

            int32_t floor_y = (GROUND_Y - CUBE_HALF) * Q12_ONE;
            if (s->y_q12 >= floor_y) {
                s->y_q12 = floor_y;
                s->vy_q12 = 0;
                s->on_ground = true;
                s->dbl_avail = true;
                s->squash_ms = 120;
                s->ang_q8 = s->target_ang_q8;
                for (int i = 0; i < 6; i++) {
                    uint32_t r = xorshift32(&s->rng);
                    int32_t vx = -PX_S(30 + (int32_t)(r % 75));
                    int32_t vy = -PX_S(15 + (int32_t)((r >> 8) % 45));
                    spawn_particle(s, CUBE_X * Q12_ONE, GROUND_Y * Q12_ONE,
                                   vx, vy, 210, rgb565(0, 225, 255), 2);
                }
            }
        }

        if (s->squash_ms > 0) {
            s->squash_ms = (s->squash_ms > (uint16_t)dt) ? (s->squash_ms - (uint16_t)dt) : 0;
        }
        if (s->boost_fx_ms > 0) {
            s->boost_fx_ms = (s->boost_fx_ms > (uint16_t)dt) ? (s->boost_fx_ms - (uint16_t)dt) : 0;
        }

        /* Smooth angular interpolation */
        int32_t adiff = s->target_ang_q8 - s->ang_q8;
        if (adiff != 0) {
            int32_t step = (adiff * dt) >> 6;
            if (step == 0) step = (adiff > 0) ? 64 : -64;
            if ((adiff > 0 && step > adiff) || (adiff < 0 && step < adiff)) step = adiff;
            s->ang_q8 += step;
        }

        int32_t eff_spd = s->speed_q12 + ((s->boost_fx_ms > 0) ? PX_S(35) : 0);
        s->scroll_q12 += (eff_spd * dt) >> 10;

        /* World-anchored ribbon trail */
        s->trail_head = (uint8_t)((s->trail_head + 1) % TRAIL_LEN);
        s->trail_wx[s->trail_head] = (int32_t)(s->scroll_q12 >> 12) + CUBE_X - 4;
        s->trail_y[s->trail_head] = (int16_t)(s->y_q12 >> 12);
        if (s->trail_count < TRAIL_LEN) s->trail_count++;

        /* Speed streaks */
        for (int i = 0; i < STREAK_COUNT; i++) {
            s->streaks[i].x -= (int16_t)((s->streaks[i].spd * dt) >> 2);
            if (s->streaks[i].x + s->streaks[i].len < 0) {
                uint32_t r = xorshift32(&s->rng);
                s->streaks[i].x = SCREEN_W + (int16_t)(r % 48);
                s->streaks[i].y = (int16_t)(16 + ((r >> 8) % 98));
            }
        }

        /* Obstacle scroll, spawn & collision */
        int32_t max_ox_q12 = 0;
        for (int i = 0; i < OBS_COUNT; i++) {
            s->obs[i].x_q12 -= (eff_spd * dt) >> 10;
            if (s->obs[i].x_q12 > max_ox_q12) max_ox_q12 = s->obs[i].x_q12;
        }

        int cube_cy = s->y_q12 >> 12;
        int cl = CUBE_X - 7, cr = CUBE_X + 7;
        int ct = cube_cy - 7, cb = cube_cy + 7;

        for (int i = 0; i < OBS_COUNT; i++) {
            Obstacle *o = &s->obs[i];
            if (o->x_q12 < -44 * Q12_ONE) {
                uint32_t r = xorshift32(&s->rng);
                int gap = 116 + (int)(r % 52);
                o->x_q12 = max_ox_q12 + gap * Q12_ONE;
                max_ox_q12 = o->x_q12;
                uint32_t k = (r >> 8) % 10;
                if (k < 4) o->kind = OBS_SPIKE;
                else if (k < 7) o->kind = OBS_DOUBLE;
                else if (k < 9) o->kind = OBS_HOVER;
                else o->kind = OBS_BOOST;
                o->passed = false;
                o->phase = (uint8_t)(r >> 16);
            }

            int ox = o->x_q12 >> 12;
            if (!o->passed && ox + 20 < CUBE_X) {
                o->passed = true;
                if (o->kind != OBS_BOOST) {
                    s->score++;
                    s->speed_q12 = calc_speed(s->score);
                    spawn_popup(s, CUBE_X * Q12_ONE, (cube_cy - 18) * Q12_ONE, 1, rgb565(155, 252, 255));
                }
            }

            /* Forgiving hitboxes */
            if (o->kind == OBS_SPIKE) {
                if (cr > ox + 4 && cl < ox + 14 && cb > GROUND_Y - 17) {
                    trigger_death(s, in);
                }
            } else if (o->kind == OBS_DOUBLE) {
                if (cr > ox + 4 && cl < ox + 30 && cb > GROUND_Y - 16) {
                    trigger_death(s, in);
                }
            } else if (o->kind == OBS_HOVER) {
                int bob = (gfx_sin((int)((s->time_ms >> 3) + o->phase)) * 3) >> 12;
                int by = 84 + bob;
                if (cr > ox + 2 && cl < ox + 22 && cb > by + 2 && ct < by + 13) {
                    trigger_death(s, in);
                }
            } else if (o->kind == OBS_BOOST) {
                if (!o->passed && cr > ox && cl < ox + 22 && cb >= GROUND_Y - 6) {
                    o->passed = true;
                    s->vy_q12 = -PX_S(285);
                    s->on_ground = false;
                    s->dbl_avail = true;
                    s->target_ang_q8 += 128 << 8;
                    s->boost_fx_ms = 900;
                    s->score += 2;
                    s->speed_q12 = calc_speed(s->score);
                    spawn_ring(s, ox + 11, GROUND_Y - 4, 320, rgb565(255, 215, 50));
                    spawn_popup(s, CUBE_X * Q12_ONE, (cube_cy - 20) * Q12_ONE, 2, rgb565(255, 242, 95));
                    for (int p = 0; p < 12; p++) {
                        uint32_t r = xorshift32(&s->rng);
                        spawn_particle(s, (ox + 11) * Q12_ONE, (GROUND_Y - 4) * Q12_ONE,
                                       -PX_S(20 + (int32_t)(r % 90)), -PX_S(60 + (int32_t)((r >> 8) % 120)),
                                       320, rgb565(255, 220, 60), 2);
                    }
                    s->led_flash_ms = 220;
                    s->led_fr = 255; s->led_fg = 200; s->led_fb = 30;
                }
            }
        }
    }

    if (s->hitstop_ms == 0) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            Particle *p = &s->parts[i];
            if (p->life_ms > 0) {
                p->x_q12 += (p->vx_q12 * dt) >> 10;
                p->y_q12 += (p->vy_q12 * dt) >> 10;
                p->vy_q12 += (PX_S(240) * dt) >> 10;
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
                s->popups[i].y_q12 -= (PX_S(28) * dt) >> 10;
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
    } else {
        board_led_set(220, 40, 185);
    }

    int shx = 0, shy = 0;
    if (s->shake_ms > 0) {
        int mag = ((int)s->shake_mag * (int)s->shake_ms) / 300;
        if (mag < 1) mag = 1;
        shx = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
        shy = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
    }
    gfx_set_offset(shx, shy);

    /* 1. OutRun synthwave indigo-to-crimson dithered sky */
    gfx_grad_v_dither(fb, -8, -8, SCREEN_W + 16, GROUND_Y + 12,
                      rgb565(12, 8, 42), rgb565(175, 26, 94));

    /* 2. Twinkling stars */
    int32_t scroll_px = s->scroll_q12 >> 12;
    for (int i = 0; i < STAR_COUNT; i++) {
        int sx = (s->stars[i].x - (scroll_px >> 4)) % SCREEN_W;
        if (sx < 0) sx += SCREEN_W;
        uint8_t tw = (uint8_t)(s->stars[i].phase + (s->time_ms >> 4));
        uint8_t br = (uint8_t)(135 + (gfx_sin(tw) >> 5));
        gfx_pixel(fb, sx, s->stars[i].y, dim565(rgb565(255, 215, 250), br));
    }

    /* 3. Horizontally sliced retro sun & distant mountains */
    draw_retro_sun(fb, 160, 74, 35);
    draw_mountains(fb, scroll_px);

    /* 4. Speed streaks at high velocity or boost */
    if (s->boost_fx_ms > 0 || s->score >= 4) {
        uint16_t st_col = (s->boost_fx_ms > 0) ? rgb565(255, 220, 75) : rgb565(0, 225, 255);
        for (int i = 0; i < STREAK_COUNT; i++) {
            gfx_hline_blend(fb, s->streaks[i].x, s->streaks[i].y, s->streaks[i].len, st_col, 130);
        }
    }

    /* 5. Perspective neon floor grid */
    draw_floor_grid(fb, scroll_px);

    /* 6. Prism ribbon trail */
    for (int i = 0; i < (int)s->trail_count - 1; i++) {
        int idx0 = (s->trail_head - i + TRAIL_LEN) % TRAIL_LEN;
        int idx1 = (s->trail_head - i - 1 + TRAIL_LEN) % TRAIL_LEN;
        int x0 = (int)(s->trail_wx[idx0] - scroll_px);
        int x1 = (int)(s->trail_wx[idx1] - scroll_px);
        uint8_t a = (uint8_t)(210 - i * 16);
        uint16_t tc = hsv565((uint8_t)(135 + i * 11 + (s->time_ms >> 4)), 225, 255);
        int hw0 = (TRAIL_LEN - i) / 2;
        if (hw0 < 1) hw0 = 1;
        for (int dy = -hw0; dy <= hw0; dy++) {
            uint8_t da = (dy == 0) ? a : (uint8_t)((a * 2) / 3);
            gfx_line_blend(fb, x0, s->trail_y[idx0] + dy,
                           x1, s->trail_y[idx1] + dy, tc, da);
        }
    }

    /* 7. Obstacles & Boost Pads */
    for (int i = 0; i < OBS_COUNT; i++) {
        draw_obstacle(fb, &s->obs[i], s->time_ms);
    }

    /* 8. Shockwaves, Cube Hero & Particles */
    for (int i = 0; i < MAX_RINGS; i++) {
        if (s->rings[i].max_ms > 0) {
            uint32_t p = (s->rings[i].age_ms * 255U) / s->rings[i].max_ms;
            int rad = 6 + (int)((p * 20U) >> 8);
            uint8_t inten = (uint8_t)(220 - ((p * 200U) >> 8));
            gfx_ring_glow(fb, s->rings[i].x, s->rings[i].y, rad, 3, s->rings[i].color, inten);
        }
    }

    if (!s->dead || s->death_ms < 180) {
        draw_cube_hero(fb, s);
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
                             pbuf, dim565(s->popups[i].color, fade), dim565(rgb565(6, 6, 22), fade), 1);
        }
    }

    /* 9. Safe-area HUD */
    gfx_set_offset(0, 0);

    if (!s->dead || s->death_ms < 250) {
        gfx_big_number(fb, SCREEN_W / 2, 10, s->score, rgb565(255, 255, 255), rgb565(255, 65, 210));

        if (!s->on_ground && s->dbl_avail) {
            gfx_draw_pill(fb, 20, 10, "2X JUMP", rgb565(16, 22, 46), rgb565(0, 235, 255), rgb565(175, 250, 255));
        }

        char best_buf[20];
        uint32_t show_best = (s->score > s->best) ? s->score : s->best;
        snprintf(best_buf, sizeof(best_buf), "BEST %lu", (unsigned long)show_best);
        int bw = gfx_text_width(best_buf, 1) + 12;
        gfx_draw_pill(fb, SCREEN_W - 20 - bw, 10, best_buf,
                      rgb565(28, 12, 40), rgb565(255, 65, 210), rgb565(255, 220, 250));
    } else {
        gfx_draw_gameover_card(fb, "NEON DASH", s->score, s->best, s->is_new_best,
                               rgb565(255, 65, 210), s->death_ms);
        if (!s->wait_release_on_death && in->down && in->hold_ms >= 150) {
            uint32_t p = ((in->hold_ms - 150U) * 255U) / 450U;
            if (p > 255) p = 255;
            gfx_draw_hold_bar(fb, (uint8_t)p, rgb565(255, 65, 210));
        }
    }

    return APP_RES_CONTINUE;
}

/* Strictly clipped miniature preview renderer for launcher carousel */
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

static void pv_line(uint16_t *fb, int ax, int ay, int bx, int by, int x0, int y0, int x1, int y1, uint16_t c) {
    int dx = ax < bx ? (bx - ax) : (ax - bx), sx = ax < bx ? 1 : -1;
    int dy = -(ay < by ? (by - ay) : (ay - by)), sy = ay < by ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        pv_px(fb, ax, ay, x0, y0, x1, y1, c);
        if (ax == bx && ay == by) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; ax += sx; }
        if (e2 <= dx) { err += dx; ay += sy; }
    }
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

static void dash_draw_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = (rx + rw > SCREEN_W) ? SCREEN_W : (rx + rw);
    int y1 = (ry + rh > SCREEN_H) ? SCREEN_H : (ry + rh);
    if (x0 >= x1 || y0 >= y1) return;

    int gy = ry + (rh * 7) / 10;
    int sky_h = (gy - ry) > 1 ? (gy - ry) : 1;
    for (int py = y0; py < (gy < y1 ? gy : y1); py++) {
        uint8_t t = (uint8_t)(((py - ry) * 255) / sky_h);
        pv_hline(fb, x0, py, x1 - x0, x0, y0, x1, y1, lerp565(rgb565(12, 8, 42), rgb565(175, 24, 92), t));
    }

    /* Mini sliced sun */
    int scx = rx + rw / 2, scy = ry + rh / 2 - 4, sr = (rh < 60) ? 13 : 17;
    for (int dy = -sr; dy <= sr; dy++) {
        if (dy == 2 || dy == 6 || dy == 10 || dy == 11) continue;
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= sr * sr) dx++;
        uint8_t t = (uint8_t)(((dy + sr) * 255) / (2 * sr));
        uint16_t c = lerp565(rgb565(255, 240, 85), rgb565(255, 35, 140), t);
        pv_hline(fb, scx - dx, scy + dy, 2 * dx + 1, x0, y0, x1, y1, c);
    }

    /* Perspective floor & horizon */
    for (int py = (gy > y0 ? gy : y0); py < y1; py++) {
        pv_hline(fb, x0, py, x1 - x0, x0, y0, x1, y1, rgb565(18, 6, 36));
    }
    pv_hline(fb, x0, gy, x1 - x0, x0, y0, x1, y1, rgb565(255, 195, 255));

    int sp = 24;
    int off = (int)((t_ms >> 4) % sp);
    for (int xb = rx - sp - off; xb <= rx + rw + sp; xb += sp) {
        int xt = scx + ((xb - scx) * 2) / 5;
        pv_line(fb, xt, gy + 1, xb, ry + rh - 1, x0, y0, x1, y1, rgb565(190, 35, 175));
    }
    int hz = (int)((t_ms >> 5) & 7);
    for (int i = 0; i < 4; i++) {
        int z = i * 8 + (7 - hz);
        int ly = gy + 2 + (z * z * (ry + rh - gy - 3)) / 1024;
        pv_hline(fb, x0, ly, x1 - x0, x0, y0, x1, y1, rgb565(240, 65, 215));
    }

    /* Scrolling crystal spikes */
    int sscroll = (int)((t_ms * 55U) >> 10);
    for (int i = 0; i < 2; i++) {
        int sx = rx + ((i * 75 + 90 - sscroll) % (rw + 30));
        if (sx < rx - 15) sx += rw + 30;
        pv_tri(fb, sx, gy, sx + 6, gy - 12, sx + 12, gy, x0, y0, x1, y1, rgb565(225, 45, 190));
        pv_line(fb, sx, gy, sx + 6, gy - 12, x0, y0, x1, y1, rgb565(255, 225, 255));
        pv_line(fb, sx + 6, gy - 12, sx + 12, gy, x0, y0, x1, y1, rgb565(255, 145, 240));
    }

    /* Rotating jumping cube + trail */
    int cx = rx + rw / 3;
    int jump_s = gfx_sin((int)((t_ms >> 3) & 127)); /* positive bounce */
    int cy = gy - 7 - ((jump_s * 16) >> 12);
    for (int t = 1; t <= 6; t++) {
        int ts = gfx_sin((int)(((t_ms >> 3) - t * 6) & 127));
        int ty = gy - 7 - ((ts * 16) >> 12);
        pv_px(fb, cx - t * 4, ty, x0, y0, x1, y1, hsv565((uint8_t)(140 + t * 14), 220, 255));
        pv_px(fb, cx - t * 4, ty - 1, x0, y0, x1, y1, hsv565((uint8_t)(140 + t * 14), 220, 220));
    }
    int ang = (int)(t_ms >> 3) & 255;
    int32_t ca = gfx_cos(ang), sa = gfx_sin(ang);
    int qx[4], qy[4];
    int lx[4] = {-5, 5, 5, -5}, ly[4] = {-5, -5, 5, 5};
    for (int i = 0; i < 4; i++) {
        qx[i] = cx + ((lx[i] * ca - ly[i] * sa + 2048) >> 12);
        qy[i] = cy + ((lx[i] * sa + ly[i] * ca + 2048) >> 12);
    }
    pv_tri(fb, qx[0], qy[0], qx[1], qy[1], qx[2], qy[2], x0, y0, x1, y1, rgb565(25, 175, 235));
    pv_tri(fb, qx[0], qy[0], qx[2], qy[2], qx[3], qy[3], x0, y0, x1, y1, rgb565(25, 175, 235));
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        pv_line(fb, qx[i], qy[i], qx[j], qy[j], x0, y0, x1, y1, rgb565(235, 252, 255));
    }
}

const AppDesc g_app_dash = {
    .id = DASH_GAME_ID,
    .name = "NEON DASH",
    .tagline = "SYNTHWAVE RUN",
    .is_game = true,
    .accent = 0xFA1A, /* rgb565(255, 65, 210) */
    .led_r = 255,
    .led_g = 45,
    .led_b = 200,
    .init = dash_init,
    .tick = dash_tick,
    .draw_preview = dash_draw_preview,
};
