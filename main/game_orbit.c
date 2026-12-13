#include "app.h"
#include "board.h"
#include "esp_attr.h"
#include "gfx.h"

#include <stdio.h>
#include <string.h>

#define ORBIT_GAME_ID   4
#define PLANET_COUNT    5
#define STAR_COUNT      38
#define MAX_PARTICLES   64
#define MAX_RINGS       6
#define MAX_POPUPS      6
#define TRAIL_LEN       18

#define Q12_ONE         4096
#define PX_S(v)         ((int32_t)((v) * 4194))
#define OMEGA_U(u)      ((int32_t)((u) * 262))

typedef enum {
    PROBE_ORBIT = 0,
    PROBE_FLY,
} ProbeMode;

typedef struct {
    int32_t  wx_q12, wy_q12;
    uint8_t  r;
    uint8_t  orbit_r;
    uint8_t  capture_r;
    int8_t   dir;          /* +1 CW, -1 CCW */
    int32_t  omega_q8;     /* angle256-units per 1024ms in Q8 */
    uint8_t  theme;        /* 0..4 */
    bool     has_ring;
    int8_t   ring_tilt;    /* -28..28 in 256-angle space */
    bool     visited;
} Planet;

typedef struct {
    int32_t x_q12, y_q12;
    int32_t vx_q12, vy_q12;
    uint16_t life_ms, max_ms;
    uint16_t color;
    uint8_t size;
} Particle;

typedef struct {
    int32_t wx_q12, wy_q12;
    uint16_t age_ms, max_ms;
    uint16_t color;
} ShockRing;

typedef struct {
    int32_t wx_q12, wy_q12;
    uint16_t age_ms, max_ms;
    char     text[12];
    uint16_t color;
} ScorePopup;

typedef struct {
    int16_t x, y;
    uint8_t layer;
    uint8_t phase;
} Star;

typedef struct {
    uint32_t rng;
    uint32_t time_ms;

    /* Camera */
    int32_t cam_x_q12;
    int32_t cam_target_q12;

    /* Planets */
    Planet  planets[PLANET_COUNT];
    int     cur_idx;

    /* Probe */
    ProbeMode mode;
    int32_t   px_q12, py_q12;
    int32_t   vx_q12, vy_q12;
    int32_t   orbit_ang_q8;
    int32_t   orbit_r_cur_q12;
    int32_t   orbit_swept_q8;
    uint32_t  fly_ms;

    int32_t   trail_wx[TRAIL_LEN];
    int32_t   trail_wy[TRAIL_LEN];
    uint8_t   trail_head;
    uint8_t   trail_count;

    /* Score & Game Over */
    uint32_t score;
    uint32_t best;
    uint8_t  combo;
    uint32_t planets_cleared;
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
    Particle   parts[MAX_PARTICLES];
    ShockRing  rings[MAX_RINGS];
    ScorePopup popups[MAX_POPUPS];
} OrbitState;

_Static_assert(sizeof(OrbitState) <= APP_ARENA_SIZE, "OrbitState exceeds 64KB arena");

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

static const uint8_t s_atan32[33] = {
    0,  1,  3,  4,  5,  6,  8,  9, 10, 11, 12, 14, 15, 16, 17, 18,
   19, 20, 21, 22, 23, 24, 24, 25, 26, 27, 28, 29, 29, 30, 31, 31, 32
};

static uint8_t atan2_256(int32_t dy, int32_t dx) {
    if (dx == 0 && dy == 0) return 0;
    int32_t ax = dx < 0 ? -dx : dx;
    int32_t ay = dy < 0 ? -dy : dy;
    uint8_t a;
    if (ax >= ay) {
        int32_t idx = (ay * 32) / (ax > 0 ? ax : 1);
        if (idx > 32) idx = 32;
        a = s_atan32[idx];
    } else {
        int32_t idx = (ax * 32) / (ay > 0 ? ay : 1);
        if (idx > 32) idx = 32;
        a = (uint8_t)(64 - s_atan32[idx]);
    }
    if (dx < 0) a = (uint8_t)(128 - a);
    if (dy < 0) a = (uint8_t)(256 - a);
    return a;
}

static uint32_t xorshift32(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x ? x : 0x51A7E21BU;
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

typedef struct {
    uint16_t dark;
    uint16_t mid;
    uint16_t bright;
    uint16_t rim;
    uint16_t ring;
} PlanetPal;

static const PlanetPal s_pals[5] = {
    /* 0: Amber Gas Giant */
    { 0x38C1, 0xCA43, 0xFEA8, 0xFFD2, 0xFE8B },
    /* 1: Cyan Ice World */
    { 0x08E5, 0x049B, 0x4F7F, 0xBFFF, 0x7FBF },
    /* 2: Emerald Exoplanet */
    { 0x0964, 0x154A, 0x3F94, 0xBFFD, 0x6FF7 },
    /* 3: Violet Nebula World */
    { 0x2088, 0x81B8, 0xEB7F, 0xFDFF, 0xF5FF },
    /* 4: Crimson Magma World */
    { 0x3022, 0xC144, 0xFA66, 0xFED0, 0xFBE9 },
};

static void spawn_particle(OrbitState *s, int32_t wx_q12, int32_t wy_q12,
                           int32_t vx_q12, int32_t vy_q12,
                           uint16_t max_ms, uint16_t color, uint8_t size) {
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (s->parts[i].life_ms == 0) {
            s->parts[i].x_q12 = wx_q12;
            s->parts[i].y_q12 = wy_q12;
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

static void spawn_ring(OrbitState *s, int32_t wx_q12, int32_t wy_q12, uint16_t max_ms, uint16_t color) {
    for (int i = 0; i < MAX_RINGS; i++) {
        if (s->rings[i].max_ms == 0) {
            s->rings[i].wx_q12 = wx_q12;
            s->rings[i].wy_q12 = wy_q12;
            s->rings[i].age_ms = 0;
            s->rings[i].max_ms = max_ms;
            s->rings[i].color = color;
            return;
        }
    }
}

static void spawn_popup(OrbitState *s, int32_t wx_q12, int32_t wy_q12, const char *txt, uint16_t color) {
    for (int i = 0; i < MAX_POPUPS; i++) {
        if (s->popups[i].max_ms == 0) {
            s->popups[i].wx_q12 = wx_q12;
            s->popups[i].wy_q12 = wy_q12;
            s->popups[i].age_ms = 0;
            s->popups[i].max_ms = 920;
            snprintf(s->popups[i].text, sizeof(s->popups[i].text), "%s", txt);
            s->popups[i].color = color;
            return;
        }
    }
}

static void gen_planet_after(OrbitState *s, int dst_idx, int prev_idx) {
    uint32_t r = xorshift32(&s->rng);
    const Planet *prev = &s->planets[prev_idx];
    Planet *p = &s->planets[dst_idx];

    int spacing = 114 + (int)(r % 36U);
    p->wx_q12 = prev->wx_q12 + spacing * Q12_ONE;
    int wy = 48 + (int)((r >> 8) % 76U);
    if (wy < 42) wy = 42;
    if (wy > 130) wy = 130;
    p->wy_q12 = wy * Q12_ONE;
    p->r = (uint8_t)(13 + ((r >> 14) % 5U));
    p->orbit_r = (uint8_t)(p->r + 11);
    int cap = 44 - (int)(s->planets_cleared / 2U);
    if (cap < 34) cap = 34;
    p->capture_r = (uint8_t)cap;
    p->dir = ((r >> 18) & 1U) ? 1 : -1;
    int spd_u = 165 + (int)(s->planets_cleared * 4U) + (int)((r >> 20) % 24U);
    if (spd_u > 255) spd_u = 255;
    p->omega_q8 = OMEGA_U(spd_u);
    p->theme = (uint8_t)((prev->theme + 1 + ((r >> 24) & 1U)) % 5U);
    p->has_ring = ((r >> 26) % 3U) == 0U;
    p->ring_tilt = (int8_t)(((int)((r >> 28) & 15U) - 8) * 3);
    p->visited = false;
}

static void orbit_init(void *arena) {
    OrbitState *s = (OrbitState *)arena;
    memset(s, 0, sizeof(*s));

    s->rng = 0x0B175119U;
    s->best = board_highscore_get(ORBIT_GAME_ID);
    s->combo = 1;

    for (int i = 0; i < STAR_COUNT; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->stars[i].x = (int16_t)(r % SCREEN_W);
        s->stars[i].y = (int16_t)(4 + ((r >> 10) % (SCREEN_H - 8)));
        s->stars[i].layer = (uint8_t)((r >> 18) & 1U);
        s->stars[i].phase = (uint8_t)(r >> 20);
    }

    static const int16_t px[PLANET_COUNT] = {74, 204, 332, 464, 594};
    static const int16_t py[PLANET_COUNT] = {92, 76, 104, 68, 96};
    static const uint8_t pr[PLANET_COUNT] = {15, 16, 14, 17, 15};
    static const int8_t  pd[PLANET_COUNT] = {1, -1, 1, -1, 1};
    static const uint8_t pt[PLANET_COUNT] = {0, 1, 2, 3, 4};
    static const bool    pg[PLANET_COUNT] = {false, true, false, true, false};

    for (int i = 0; i < PLANET_COUNT; i++) {
        s->planets[i].wx_q12 = px[i] * Q12_ONE;
        s->planets[i].wy_q12 = py[i] * Q12_ONE;
        s->planets[i].r = pr[i];
        s->planets[i].orbit_r = (uint8_t)(pr[i] + 12);
        s->planets[i].capture_r = (i == 1) ? 44 : 42;
        s->planets[i].dir = pd[i];
        s->planets[i].omega_q8 = OMEGA_U(160 + i * 6);
        s->planets[i].theme = pt[i];
        s->planets[i].has_ring = pg[i];
        s->planets[i].ring_tilt = (i & 1) ? -14 : 14;
        s->planets[i].visited = (i == 0);
    }

    s->cur_idx = 0;
    s->mode = PROBE_ORBIT;
    s->orbit_ang_q8 = 120 << 8; /* Sweeps smoothly to top (192) at t=0.45s */
    s->orbit_r_cur_q12 = s->planets[0].orbit_r * Q12_ONE;
    s->px_q12 = s->planets[0].wx_q12 + s->planets[0].orbit_r * gfx_cos(120);
    s->py_q12 = s->planets[0].wy_q12 + s->planets[0].orbit_r * gfx_sin(120);

    for (int i = 0; i < TRAIL_LEN; i++) {
        s->trail_wx[i] = s->px_q12;
        s->trail_wy[i] = s->py_q12;
    }
    s->trail_count = 1;

    board_led_set(255, 175, 45);
}

static void trigger_death(OrbitState *s, const AppInput *in) {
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
        board_highscore_set(ORBIT_GAME_ID, s->best);
    }

    spawn_ring(s, s->px_q12, s->py_q12, 420, rgb565(255, 110, 45));
    spawn_ring(s, s->px_q12, s->py_q12, 300, rgb565(255, 225, 90));
    for (int i = 0; i < 28; i++) {
        uint8_t ang = (uint8_t)(i * 9 + (xorshift32(&s->rng) & 7));
        int32_t spd = 55 + (int32_t)(xorshift32(&s->rng) % 140);
        int32_t vx = mul_q12(gfx_cos(ang), PX_S(spd));
        int32_t vy = mul_q12(gfx_sin(ang), PX_S(spd));
        uint16_t col = (i % 3 == 0) ? rgb565(255, 240, 120) : ((i & 1) ? rgb565(255, 95, 45) : rgb565(180, 110, 255));
        spawn_particle(s, s->px_q12, s->py_q12, vx, vy, 400 + (i % 4) * 80, col, (i & 3) ? 2 : 3);
    }
    board_led_set(255, 25, 25);
}

static void IRAM_ATTR draw_planet_ring_half(uint16_t *fb, int sx, int sy, const Planet *p, bool front_half) {
    if (!p->has_ring) return;
    const PlanetPal *pal = &s_pals[p->theme];
    int32_t ct = gfx_cos(p->ring_tilt);
    int32_t st = gfx_sin(p->ring_tilt);
    int rx0 = p->r + 5;
    int rx1 = p->r + 12;

    for (int rad = rx0; rad <= rx1; rad += 2) {
        uint16_t col = (rad == rx0 + 2) ? rgb565(245, 248, 255) : pal->ring;
        for (int a = 0; a < 256; a += 4) {
            int32_t sa = gfx_sin(a);
            if (front_half && sa < 0) continue;
            if (!front_half && sa >= 0) continue;
            int32_t lx = (rad * gfx_cos(a)) >> 12;
            int32_t ly = ((rad * sa) / 3) >> 12;
            int px = sx + ((lx * ct - ly * st + 2048) >> 12);
            int py = sy + ((lx * st + ly * ct + 2048) >> 12);
            gfx_pixel_blend(fb, px, py, col, (rad == rx0 + 2) ? 220 : 165);
        }
    }
}

static void IRAM_ATTR draw_planet_3d(uint16_t *fb, int sx, int sy, const Planet *p, bool is_target, uint32_t t_ms) {
    if (sx < -60 || sx > SCREEN_W + 60) return;

    const PlanetPal *pal = &s_pals[p->theme];

    /* Animated dashed rotating gravity capture circle with smooth uniform arc spacing */
    if (is_target) {
        int spin = (int)((t_ms >> 4) * (uint32_t)(p->dir > 0 ? 1 : 255)) & 255;
        int cr = p->capture_r;
        uint16_t cap_col = rgb565(0, 230, 255);
        for (int seg = 0; seg < 16; seg++) {
            int a0 = (seg * 16 + spin) & 255;
            uint16_t col = (seg & 1) ? cap_col : pal->rim;
            for (int step = 0; step < 7; step++) {
                int a = (a0 + step) & 255;
                int px = sx + ((cr * gfx_cos(a) + 2048) >> 12);
                int py = sy + ((cr * gfx_sin(a) + 2048) >> 12);
                gfx_pixel_blend(fb, px, py, col, 175);
            }
        }
    } else {
        gfx_draw_circle_blend(fb, sx, sy, p->orbit_r, pal->rim, 65);
    }

    /* Soft dithered planetary atmospheric glow */
    soft_glow_disc(fb, sx, sy, p->r + 8, pal->mid, 72);

    /* Back half of Saturn ring */
    draw_planet_ring_half(fb, sx, sy, p, false);

    /* Procedural 3D directional sphere lighting */
    int r = p->r;
    int r2 = r * r;
    int32_t inv_r_q8 = 256 / (r > 0 ? r : 1);
    for (int dy = -r; dy <= r; dy++) {
        int py = sy + dy;
        if (py < 0 || py >= SCREEN_H) continue;
        int band = (gfx_sin((dy * 14 + p->theme * 45) & 255) >> 9); /* -8..8 */
        for (int dx = -r; dx <= r; dx++) {
            int px = sx + dx;
            if ((unsigned)px >= SCREEN_W) continue;
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2) {
                int dz = (int)isqrt32((uint32_t)(r2 - d2));
                int ndotl = ((dx * (-145) + dy * (-155) + dz * 120) * inv_r_q8) >> 8; /* ~ -230..+230 */
                int lit = ndotl + band * 3;
                uint16_t c;
                if (lit < -35) {
                    int t = (-lit - 35) * 2;
                    if (t > 255) t = 255;
                    c = lerp565(pal->dark, rgb565(6, 8, 18), (uint8_t)t);
                } else if (lit < 75) {
                    uint8_t t = (uint8_t)(((lit + 35) * 255) / 110);
                    c = lerp565(pal->dark, pal->mid, t);
                } else if (lit < 168) {
                    uint8_t t = (uint8_t)(((lit - 75) * 255) / 93);
                    c = lerp565(pal->mid, pal->bright, t);
                } else {
                    uint8_t t = (uint8_t)(((lit - 168) * 255) / 70);
                    if (lit > 215) t = 255;
                    c = lerp565(pal->bright, pal->rim, t);
                }
                fb[py * SCREEN_W + px] = c;
            }
        }
    }

    /* Crisp atmospheric rim glow */
    gfx_draw_circle_blend(fb, sx, sy, r, pal->rim, 120);

    /* Front half of Saturn ring */
    draw_planet_ring_half(fb, sx, sy, p, true);
}

static AppResult orbit_tick(void *arena, uint16_t *fb, const AppInput *in) {
    OrbitState *s = (OrbitState *)arena;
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
                orbit_init(arena);
                return APP_RES_CONTINUE;
            }
            if (in->down && in->hold_ms >= 600) {
                return APP_RES_EXIT_TO_MENU;
            }
        }
    } else {
        const Planet *cur_p = &s->planets[s->cur_idx];

        if (s->mode == PROBE_ORBIT) {
            int32_t dang = (cur_p->dir * cur_p->omega_q8 * dt) >> 10;
            s->orbit_ang_q8 += dang;
            s->orbit_swept_q8 += (dang < 0 ? -dang : dang);

            int32_t target_r_q12 = (int32_t)cur_p->orbit_r * Q12_ONE;
            s->orbit_r_cur_q12 += ((target_r_q12 - s->orbit_r_cur_q12) * dt) >> 7;

            int a = (s->orbit_ang_q8 >> 8) & 255;
            int32_t r_px = s->orbit_r_cur_q12 >> 12;
            s->px_q12 = cur_p->wx_q12 + r_px * gfx_cos(a);
            s->py_q12 = cur_p->wy_q12 + r_px * gfx_sin(a);

            if (in->pressed) {
                int32_t tx_q12 = -cur_p->dir * gfx_sin(a);
                int32_t ty_q12 =  cur_p->dir * gfx_cos(a);
                int32_t launch_spd = PX_S(172);
                s->vx_q12 = mul_q12(tx_q12, launch_spd);
                s->vy_q12 = mul_q12(ty_q12, launch_spd);
                s->mode = PROBE_FLY;
                s->fly_ms = 0;

                spawn_ring(s, s->px_q12, s->py_q12, 260, rgb565(255, 220, 85));
                for (int i = 0; i < 10; i++) {
                    uint32_t r = xorshift32(&s->rng);
                    int32_t pvx = -mul_q12(tx_q12, PX_S(40 + (int32_t)(r % 50))) + PX_S((int32_t)((r >> 8) % 40) - 20);
                    int32_t pvy = -mul_q12(ty_q12, PX_S(40 + (int32_t)(r % 50))) + PX_S((int32_t)((r >> 16) % 40) - 20);
                    spawn_particle(s, s->px_q12, s->py_q12, pvx, pvy, 250, rgb565(255, 215, 70), 2);
                }
                s->led_flash_ms = 140;
                s->led_fr = 255; s->led_fg = 220; s->led_fb = 85;
            }
        } else {
            /* Free flight + gentle gravity pull + planet capture/collision */
            s->fly_ms += (uint32_t)dt;
            s->px_q12 += (s->vx_q12 * dt) >> 10;
            s->py_q12 += (s->vy_q12 * dt) >> 10;

            for (int j = 0; j < PLANET_COUNT; j++) {
                Planet *p = &s->planets[j];
                int32_t dx_px = (p->wx_q12 - s->px_q12) >> 12;
                int32_t dy_px = (p->wy_q12 - s->py_q12) >> 12;
                int32_t d2 = dx_px * dx_px + dy_px * dy_px;

                /* Solid surface collision */
                int hit_r = (int)p->r + 2;
                if (d2 <= hit_r * hit_r && (j != s->cur_idx || s->fly_ms > 200)) {
                    trigger_death(s, in);
                    break;
                }

                /* Target planet gravity pull & orbit capture */
                if (!p->visited && j != s->cur_idx) {
                    int outer_r = (int)p->capture_r + 16;
                    if (d2 < outer_r * outer_r && d2 > 4) {
                        uint32_t dist = isqrt32((uint32_t)d2);
                        if (dist <= p->capture_r) {
                            /* Captured into orbit! */
                            p->visited = true;
                            s->cur_idx = j;
                            s->mode = PROBE_ORBIT;
                            uint8_t hit_a = atan2_256((s->py_q12 - p->wy_q12) >> 12,
                                                      (s->px_q12 - p->wx_q12) >> 12);
                            s->orbit_ang_q8 = ((int32_t)hit_a) << 8;
                            s->orbit_r_cur_q12 = (int32_t)dist * Q12_ONE;

                            bool fast_sling = (s->orbit_swept_q8 <= (310 << 8));
                            s->orbit_swept_q8 = 0;
                            if (fast_sling && s->planets_cleared > 0) {
                                if (s->combo < 8) s->combo++;
                            } else {
                                s->combo = 1;
                            }
                            s->planets_cleared++;

                            uint32_t pts = (uint32_t)s->combo;
                            if (dist <= (uint32_t)p->orbit_r + 6U) pts++;
                            s->score += pts;

                            char ptxt[12];
                            if (s->combo > 1) {
                                snprintf(ptxt, sizeof(ptxt), "+%lu %uX", (unsigned long)pts, (unsigned)s->combo);
                            } else {
                                snprintf(ptxt, sizeof(ptxt), "+%lu", (unsigned long)pts);
                            }
                            spawn_popup(s, p->wx_q12, p->wy_q12 - ((int32_t)p->r + 14) * Q12_ONE,
                                        ptxt, rgb565(255, 240, 105));
                            spawn_ring(s, s->px_q12, s->py_q12, 340, s_pals[p->theme].rim);
                            spawn_ring(s, p->wx_q12, p->wy_q12, 360, rgb565(0, 235, 255));
                            for (int k = 0; k < 18; k++) {
                                uint8_t ka = (uint8_t)(k * 14);
                                int32_t kvx = mul_q12(gfx_cos(ka), PX_S(95));
                                int32_t kvy = mul_q12(gfx_sin(ka), PX_S(95));
                                spawn_particle(s, s->px_q12, s->py_q12, kvx, kvy, 320,
                                               (k & 1) ? s_pals[p->theme].rim : rgb565(255, 225, 80), 2);
                            }

                            /* Pan camera cleanly & generate new ahead planet */
                            s->cam_target_q12 = p->wx_q12 - 74 * Q12_ONE;

                            int prev_slot = (j + PLANET_COUNT - 2) % PLANET_COUNT;
                            int ahead_slot = (j + PLANET_COUNT - 1) % PLANET_COUNT;
                            /* Find furthest planet to place newly recycled behind slot after */
                            int max_i = j;
                            for (int m = 0; m < PLANET_COUNT; m++) {
                                if (s->planets[m].wx_q12 > s->planets[max_i].wx_q12) max_i = m;
                            }
                            if (s->planets[prev_slot].wx_q12 < p->wx_q12 - 120 * Q12_ONE) {
                                gen_planet_after(s, prev_slot, max_i);
                            } else if (s->planets[ahead_slot].wx_q12 < p->wx_q12 - 120 * Q12_ONE) {
                                gen_planet_after(s, ahead_slot, max_i);
                            }

                            s->led_flash_ms = 240;
                            s->led_fr = 55; s->led_fg = 255; s->led_fb = 175;
                            break;
                        } else if (dist > 4) {
                            /* Gentle gravitational attraction inside outer halo */
                            int32_t pull = PX_S(145) / (int32_t)dist;
                            s->vx_q12 += ((dx_px * pull) * dt) >> 10;
                            s->vy_q12 += ((dy_px * pull) * dt) >> 10;
                        }
                    }
                }
            }

            /* Screen bounds check */
            if (!s->dead && s->mode == PROBE_FLY) {
                int sx = (s->px_q12 - s->cam_x_q12) >> 12;
                int sy = s->py_q12 >> 12;
                if (sx < -16 || sx > SCREEN_W + 16 || sy < -16 || sy > SCREEN_H + 16) {
                    trigger_death(s, in);
                }
            }
        }

        /* Smooth camera pan */
        int32_t cdiff = s->cam_target_q12 - s->cam_x_q12;
        if (cdiff != 0) {
            int32_t cstep = (cdiff * dt) >> 7;
            if (cstep == 0) cstep = (cdiff > 0) ? 128 : -128;
            if ((cdiff > 0 && cstep > cdiff) || (cdiff < 0 && cstep < cdiff)) cstep = cdiff;
            s->cam_x_q12 += cstep;
        }

        /* Comet ribbon trail */
        s->trail_head = (uint8_t)((s->trail_head + 1) % TRAIL_LEN);
        s->trail_wx[s->trail_head] = s->px_q12;
        s->trail_wy[s->trail_head] = s->py_q12;
        if (s->trail_count < TRAIL_LEN) s->trail_count++;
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
                s->popups[i].wy_q12 -= (PX_S(24) * dt) >> 10;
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
    } else if (s->mode == PROBE_FLY) {
        board_led_set(0, 225, 255);
    } else {
        board_led_set(255, 175, 45);
    }

    int shx = 0, shy = 0;
    if (s->shake_ms > 0) {
        int mag = ((int)s->shake_mag * (int)s->shake_ms) / 300;
        if (mag < 1) mag = 1;
        shx = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
        shy = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
    }
    gfx_set_offset(shx, shy);

    /* 1. Deep-space Bayer-dithered cosmos */
    gfx_grad_v_dither(fb, -8, -8, SCREEN_W + 16, SCREEN_H + 16,
                      rgb565(4, 6, 18), rgb565(16, 8, 36));

    int32_t cam_px = s->cam_x_q12 >> 12;

    /* 2. 2-layer parallax twinkling starfield */
    for (int i = 0; i < STAR_COUNT; i++) {
        int shift = (s->stars[i].layer == 0) ? (cam_px >> 3) : (cam_px >> 2);
        int sx = (s->stars[i].x - shift) % SCREEN_W;
        if (sx < 0) sx += SCREEN_W;
        uint8_t tw = (uint8_t)(s->stars[i].phase + (s->time_ms >> (4 + s->stars[i].layer)));
        int b = 120 + (gfx_sin(tw) >> 5);
        if (b < 45) b = 45;
        if (b > 255) b = 255;
        uint16_t sc = dim565(s->stars[i].layer ? rgb565(210, 235, 255) : rgb565(155, 175, 235), (uint8_t)b);
        gfx_pixel(fb, sx, s->stars[i].y, sc);
    }

    /* 3. Shaded 3D-lit planets */
    for (int i = 0; i < PLANET_COUNT; i++) {
        int sx = (s->planets[i].wx_q12 - s->cam_x_q12) >> 12;
        int sy = s->planets[i].wy_q12 >> 12;
        bool is_target = (!s->planets[i].visited && i != s->cur_idx);
        draw_planet_3d(fb, sx, sy, &s->planets[i], is_target, s->time_ms);
    }

    /* 4. Comet ribbon trail */
    for (int i = 0; i < (int)s->trail_count - 1; i++) {
        int idx0 = (s->trail_head - i + TRAIL_LEN) % TRAIL_LEN;
        int idx1 = (s->trail_head - i - 1 + TRAIL_LEN) % TRAIL_LEN;
        int x0 = (s->trail_wx[idx0] - s->cam_x_q12) >> 12;
        int y0 = s->trail_wy[idx0] >> 12;
        int x1 = (s->trail_wx[idx1] - s->cam_x_q12) >> 12;
        int y1 = s->trail_wy[idx1] >> 12;
        uint8_t a = (uint8_t)(220 - i * 11);
        uint16_t tc = (s->mode == PROBE_FLY) ? rgb565(0, 235, 255) : rgb565(255, 200, 65);
        gfx_line_blend(fb, x0, y0, x1, y1, tc, a);
        if (i < 7) {
            gfx_line_blend(fb, x0, y0 - 1, x1, y1 - 1, tc, (uint8_t)(a >> 1));
            gfx_line_blend(fb, x0, y0 + 1, x1, y1 + 1, tc, (uint8_t)(a >> 1));
        }
    }

    /* 5. Shockwaves, Tangent Launch Vector, Probe & Particles */
    for (int i = 0; i < MAX_RINGS; i++) {
        if (s->rings[i].max_ms > 0) {
            uint32_t p = (s->rings[i].age_ms * 255U) / s->rings[i].max_ms;
            int rad = 6 + (int)((p * 24U) >> 8);
            uint8_t inten = (uint8_t)(220 - ((p * 200U) >> 8));
            int rx = (s->rings[i].wx_q12 - s->cam_x_q12) >> 12;
            int ry = s->rings[i].wy_q12 >> 12;
            gfx_ring_glow(fb, rx, ry, rad, 3, s->rings[i].color, inten);
        }
    }

    int pr_sx = (s->px_q12 - s->cam_x_q12 + 2048) >> 12;
    int pr_sy = (s->py_q12 + 2048) >> 12;

    if (!s->dead || s->death_ms < 180) {
        if (s->mode == PROBE_ORBIT) {
            const Planet *cp = &s->planets[s->cur_idx];
            int a = (s->orbit_ang_q8 >> 8) & 255;
            int32_t tx_q12 = -cp->dir * gfx_sin(a);
            int32_t ty_q12 =  cp->dir * gfx_cos(a);
            int pulse_len = 24 + ((gfx_sin((int)(s->time_ms >> 3)) * 4) >> 12);
            int ax = pr_sx + ((tx_q12 * pulse_len) >> 12);
            int ay = pr_sy + ((ty_q12 * pulse_len) >> 12);
            int sx_start = pr_sx + ((tx_q12 * 5) >> 12);
            int sy_start = pr_sy + ((ty_q12 * 5) >> 12);
            gfx_line_glow(fb, sx_start, sy_start, ax, ay, rgb565(255, 245, 185), rgb565(255, 185, 55));

            /* Crisp arrowhead */
            int32_t nx_q12 = -ty_q12;
            int32_t ny_q12 = tx_q12;
            int bx = ax - ((tx_q12 * 6) >> 12);
            int by = ay - ((ty_q12 * 6) >> 12);
            gfx_line(fb, ax, ay, bx + ((nx_q12 * 4) >> 12), by + ((ny_q12 * 4) >> 12), rgb565(255, 250, 210));
            gfx_line(fb, ax, ay, bx - ((nx_q12 * 4) >> 12), by - ((ny_q12 * 4) >> 12), rgb565(255, 250, 210));
        }

        soft_glow_disc(fb, pr_sx, pr_sy, 11, rgb565(255, 210, 80), 130);
        gfx_fill_circle(fb, pr_sx, pr_sy, 3, rgb565(255, 248, 220));
        gfx_pixel(fb, pr_sx, pr_sy, rgb565(255, 255, 255));
    }

    for (int i = 0; i < MAX_PARTICLES; i++) {
        const Particle *p = &s->parts[i];
        if (p->life_ms > 0) {
            uint8_t fade = (uint8_t)(((uint32_t)p->life_ms * 255U) / p->max_ms);
            uint16_t col = dim565(p->color, fade);
            int px = (p->x_q12 - s->cam_x_q12) >> 12;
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
            int px = (s->popups[i].wx_q12 - s->cam_x_q12) >> 12;
            int py = s->popups[i].wy_q12 >> 12;
            int tw = gfx_text_width(s->popups[i].text, 1);
            gfx_text_outline(fb, px - tw / 2, py, s->popups[i].text,
                             dim565(s->popups[i].color, fade), dim565(rgb565(6, 6, 18), fade), 1);
        }
    }

    /* 6. Safe-area HUD */
    gfx_set_offset(0, 0);

    if (!s->dead || s->death_ms < 250) {
        gfx_big_number(fb, SCREEN_W / 2, 10, s->score, rgb565(255, 255, 255), rgb565(255, 185, 55));

        if (s->combo > 1) {
            char cbuf[12];
            snprintf(cbuf, sizeof(cbuf), "%uX COMBO", (unsigned)s->combo);
            gfx_draw_pill(fb, 20, 10, cbuf, rgb565(34, 22, 10), rgb565(255, 195, 55), rgb565(255, 235, 130));
        }

        char best_buf[20];
        uint32_t show_best = (s->score > s->best) ? s->score : s->best;
        snprintf(best_buf, sizeof(best_buf), "BEST %lu", (unsigned long)show_best);
        int bw = gfx_text_width(best_buf, 1) + 12;
        gfx_draw_pill(fb, SCREEN_W - 20 - bw, 10, best_buf,
                      rgb565(24, 16, 36), rgb565(255, 185, 55), rgb565(255, 230, 165));
    } else {
        gfx_draw_gameover_card(fb, "ORBIT SLING", s->score, s->best, s->is_new_best,
                               rgb565(255, 185, 55), s->death_ms);
        if (!s->wait_release_on_death && in->down && in->hold_ms >= 150) {
            uint32_t p = ((in->hold_ms - 150U) * 255U) / 450U;
            if (p > 255) p = 255;
            gfx_draw_hold_bar(fb, (uint8_t)p, rgb565(255, 185, 55));
        }
    }

    return APP_RES_CONTINUE;
}

/* Strictly clipped miniature preview renderer */
static inline void pv_px(uint16_t *fb, int x, int y, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x >= x0 && x < x1 && y >= y0 && y < y1) fb[y * SCREEN_W + x] = c;
}

static inline void pv_px_add(uint16_t *fb, int x, int y, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x >= x0 && x < x1 && y >= y0 && y < y1) {
        int idx = y * SCREEN_W + x;
        fb[idx] = add565(fb[idx], c);
    }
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

static void pv_planet(uint16_t *fb, int cx, int cy, int r, const PlanetPal *pal,
                      bool ring, int x0, int y0, int x1, int y1) {
    if (ring) {
        for (int a = 128; a < 256; a += 4) {
            int px = cx + (((r + 8) * gfx_cos(a)) >> 12);
            int py = cy + (((r + 8) * gfx_sin(a) / 3) >> 12);
            pv_px(fb, px, py, x0, y0, x1, y1, pal->ring);
        }
    }
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2) {
                int dz = (int)isqrt32((uint32_t)(r2 - d2));
                int lit = (dx * (-145) + dy * (-155) + dz * 120) / r;
                uint16_t c = (lit < -20) ? pal->dark : (lit < 90 ? pal->mid : (lit < 165 ? pal->bright : pal->rim));
                pv_px(fb, cx + dx, cy + dy, x0, y0, x1, y1, c);
            }
        }
    }
    if (ring) {
        for (int a = 0; a < 128; a += 4) {
            int px = cx + (((r + 8) * gfx_cos(a)) >> 12);
            int py = cy + (((r + 8) * gfx_sin(a) / 3) >> 12);
            pv_px(fb, px, py, x0, y0, x1, y1, pal->ring);
        }
    }
}

static void orbit_draw_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = (rx + rw > SCREEN_W) ? SCREEN_W : (rx + rw);
    int y1 = (ry + rh > SCREEN_H) ? SCREEN_H : (ry + rh);
    if (x0 >= x1 || y0 >= y1) return;

    int den = rh > 1 ? rh : 1;
    for (int py = y0; py < y1; py++) {
        uint8_t t = (uint8_t)(((py - ry) * 255) / den);
        pv_hline(fb, x0, py, x1 - x0, x0, y0, x1, y1, lerp565(rgb565(4, 6, 18), rgb565(16, 8, 36), t));
    }

    for (int i = 0; i < 14; i++) {
        int sx = rx + ((i * 31 + 9) % rw);
        int sy = ry + ((i * 19 + 5) % rh);
        uint8_t br = (uint8_t)(120 + (gfx_sin((int)(i * 37 + (t_ms >> 4))) >> 5));
        pv_px(fb, sx, sy, x0, y0, x1, y1, dim565(rgb565(190, 220, 255), br));
    }

    /* Main ringed planet & target capture planet */
    int p0x = rx + rw / 3, p0y = ry + rh / 2 + 2;
    int p1x = rx + (rw * 3) / 4, p1y = ry + rh / 2 - 4;
    int cap_r = (rh < 60) ? 17 : 22;
    int spin = (int)(t_ms >> 4) & 255;
    for (int seg = 0; seg < 12; seg++) {
        int a0 = (seg * 21 + spin) & 255;
        for (int st = 0; st < 10; st += 3) {
            int a = (a0 + st) & 255;
            pv_px(fb, p1x + ((cap_r * gfx_cos(a)) >> 12), p1y + ((cap_r * gfx_sin(a)) >> 12),
                  x0, y0, x1, y1, rgb565(0, 225, 255));
        }
    }

    pv_planet(fb, p0x, p0y, 10, &s_pals[0], true, x0, y0, x1, y1);
    pv_planet(fb, p1x, p1y, 8, &s_pals[1], false, x0, y0, x1, y1);

    /* Orbiting luminous probe + comet tail + tangent arrow */
    int orb_r = 16;
    int ang = (int)(t_ms >> 3) & 255;
    for (int t = 1; t <= 8; t++) {
        int ta = (ang - t * 6) & 255;
        int tx = p0x + ((orb_r * gfx_cos(ta)) >> 12);
        int ty = p0y + ((orb_r * gfx_sin(ta)) >> 12);
        pv_px_add(fb, tx, ty, x0, y0, x1, y1, dim565(rgb565(255, 200, 65), (uint8_t)(210 - t * 22)));
    }
    int prx = p0x + ((orb_r * gfx_cos(ang)) >> 12);
    int pry = p0y + ((orb_r * gfx_sin(ang)) >> 12);
    int ax = prx + ((-gfx_sin(ang) * 14) >> 12);
    int ay = pry + ((gfx_cos(ang) * 14) >> 12);
    pv_line(fb, prx, pry, ax, ay, x0, y0, x1, y1, rgb565(255, 235, 130));
    pv_px(fb, prx, pry, x0, y0, x1, y1, rgb565(255, 255, 255));
    pv_px(fb, prx + 1, pry, x0, y0, x1, y1, rgb565(255, 225, 110));
    pv_px(fb, prx - 1, pry, x0, y0, x1, y1, rgb565(255, 225, 110));
    pv_px(fb, prx, pry + 1, x0, y0, x1, y1, rgb565(255, 225, 110));
    pv_px(fb, prx, pry - 1, x0, y0, x1, y1, rgb565(255, 225, 110));
}

const AppDesc g_app_orbit = {
    .id = ORBIT_GAME_ID,
    .name = "ORBIT SLING",
    .tagline = "GRAVITY SLING",
    .is_game = true,
    .accent = 0xFDCA, /* rgb565(255, 185, 55) */
    .led_r = 255,
    .led_g = 175,
    .led_b = 45,
    .init = orbit_init,
    .tick = orbit_tick,
    .draw_preview = orbit_draw_preview,
};
