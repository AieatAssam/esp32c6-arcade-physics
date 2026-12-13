#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "gfx.h"
#include "board.h"

#define TW 160
#define TH 86
#define TN (TW * TH)

#define NUM_BODIES 220
#define GRID_W 20
#define GRID_H 11
#define GRID_N (GRID_W * GRID_H)
#define NUM_STARS 44

typedef struct {
    int32_t x_q8;
    int32_t y_q8;
    int16_t vx_q8;
    int16_t vy_q8;
    int8_t  charge;
    uint8_t hue;
    uint8_t energy;
    uint8_t size;
} Body;

typedef struct {
    int16_t x;
    int16_t y;
    uint8_t phase;
    uint8_t speed;
} BgStar;

typedef struct {
    uint16_t trail[TN];
    Body     bodies[NUM_BODIES];
    int16_t  cell_head[GRID_N];
    int16_t  next_body[NUM_BODIES];
    BgStar   stars[NUM_STARS];

    uint32_t rng;
    uint32_t sim_tick;
    uint32_t toast_ms;
    const char *toast_msg;
    uint16_t toast_col;

    uint8_t  regime;
    uint8_t  shock_r;
    uint8_t  shock_alpha;
    uint8_t  led_flash;
    uint8_t  bumper_flash[3];
    uint16_t avg_speed;
} SwarmState;

_Static_assert(sizeof(SwarmState) <= APP_ARENA_SIZE, "SwarmState exceeds 64KB arena");

static const char *const s_regime_names[4] = {
    "BINARY SINGULARITY",
    "MURMURATION BOIDS",
    "MAGNETIC DIPOLE",
    "COSMIC PINBALL",
};

static inline uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static inline uint8_t rng_byte(SwarmState *s) {
    return (uint8_t)(xorshift32(&s->rng) >> 16);
}

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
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

static void set_toast(SwarmState *s, const char *msg, uint16_t col) {
    s->toast_msg = msg;
    s->toast_col = col;
    s->toast_ms = 1800;
}

static void plot_trail_seg(SwarmState *s, int x0, int y0, int x1, int y1, uint16_t col) {
    int dx = abs(x1 - x0);
    int dy = abs(y1 - y0);
    int steps = dx > dy ? dx : dy;
    if (steps < 1) steps = 1;
    if (steps > 6) steps = 6;
    for (int k = 0; k <= steps; k++) {
        int tx = x0 + ((x1 - x0) * k) / steps;
        int ty = y0 + ((y1 - y0) * k) / steps;
        if ((unsigned)tx < TW && (unsigned)ty < TH) {
            int idx = ty * TW + tx;
            s->trail[idx] = add565(s->trail[idx], col);
        }
    }
}

static void step_swarm(SwarmState *s, int32_t dt_q8, bool attract_boost);

static void seed_regime(SwarmState *s, uint8_t regime, bool clear_trails) {
    s->regime = regime;
    if (clear_trails) {
        memset(s->trail, 0, sizeof(s->trail));
    }
    for (int i = 0; i < NUM_BODIES; i++) {
        Body *b = &s->bodies[i];
        uint8_t a = (uint8_t)((i * 256) / NUM_BODIES + (rng_byte(s) & 15));
        b->charge = (i & 1) ? 1 : -1;
        b->energy = (uint8_t)(80 + (rng_byte(s) & 127));
        b->size = (uint8_t)(1 + ((i % 7 == 0) ? 1 : 0));

        if (regime == 0) {
            /* Binary Singularity: orbital ring + counter stream */
            int rad = 24 + (rng_byte(s) % 52);
            b->x_q8 = (160 << 8) + ((gfx_cos(a) * rad * 3) >> 5);
            b->y_q8 = (86 << 8) + ((gfx_sin(a) * rad * 2) >> 5);
            int spd = 380 + (2400 / (rad + 8));
            b->vx_q8 = (int16_t)(-(gfx_sin(a) * spd) >> 12);
            b->vy_q8 = (int16_t)((gfx_cos(a) * spd) >> 12);
            b->hue = (uint8_t)(165 + (rng_byte(s) & 63));
        } else if (regime == 1) {
            /* Murmuration Boids: seed directly along two centered figure-8 S-curves */
            int stream = (b->charge > 0) ? 0 : 1;
            int lag = (i / 2) % 64;
            int ph = (int)(s->sim_tick * 2) - lag * 2 + (stream ? 128 : 0);
            int ph_y = (int)(s->sim_tick * 4) - lag * 4 + (stream ? 64 : 0);
            int cx = 160 + ((gfx_sin(ph) * 68) >> 12);
            int cy = 86 + ((gfx_sin(ph_y) * 30) >> 12);
            /* Tangent direction along figure-8 */
            int32_t tx = (gfx_cos(ph) * 136) >> 12;
            int32_t ty = (gfx_cos(ph_y) * 120) >> 12;
            uint32_t tlen = isqrt32((uint32_t)(tx * tx + ty * ty)) + 1U;
            int jitter_x = (int)(rng_byte(s) % 15) - 7;
            int jitter_y = (int)(rng_byte(s) % 13) - 6;
            b->x_q8 = clamp_i32(cx + jitter_x, 45, 275) << 8;
            b->y_q8 = clamp_i32(cy + jitter_y, 34, 138) << 8;
            b->vx_q8 = (int16_t)((tx * 580) / (int32_t)tlen);
            b->vy_q8 = (int16_t)((ty * 580) / (int32_t)tlen);
            b->hue = (uint8_t)(105 + stream * 42);
        } else if (regime == 2) {
            /* Magnetic Dipole: distributed near poles */
            int px = (b->charge > 0) ? 92 : 228;
            int py = 86;
            int rad = 10 + (rng_byte(s) & 31);
            b->x_q8 = (px << 8) + ((gfx_cos(a) * rad) >> 4);
            b->y_q8 = (py << 8) + ((gfx_sin(a) * rad) >> 4);
            b->vx_q8 = (int16_t)((gfx_cos(a) * 420) >> 12);
            b->vy_q8 = (int16_t)((gfx_sin(a) * 420) >> 12);
            b->hue = (b->charge > 0) ? 132 : 215;
        } else {
            /* Cosmic Pinball: lively grid spread */
            int col = i % 20;
            int row = i / 20;
            b->x_q8 = (22 + col * 14 + (rng_byte(s) & 7)) << 8;
            b->y_q8 = (18 + row * 12 + (rng_byte(s) & 7)) << 8;
            b->vx_q8 = (int16_t)((gfx_cos(a) * 620) >> 12);
            b->vy_q8 = (int16_t)((gfx_sin(a) * 620) >> 12);
            b->hue = (uint8_t)(i * 3);
            b->size = (uint8_t)(1 + (i % 3 == 0));
        }
    }
    if (regime == 1) {
        /* Warm up 18 steps so flocks enter in graceful sweeping S-curves */
        for (int k = 0; k < 18; k++) {
            step_swarm(s, 256, false);
        }
    }
}

static void build_spatial_grid(SwarmState *s) {
    for (int i = 0; i < GRID_N; i++) s->cell_head[i] = -1;
    for (int i = 0; i < NUM_BODIES; i++) {
        int gx = clamp_i32(s->bodies[i].x_q8 >> 12, 0, GRID_W - 1);
        int gy = clamp_i32(s->bodies[i].y_q8 >> 12, 0, GRID_H - 1);
        int c = gy * GRID_W + gx;
        s->next_body[i] = s->cell_head[c];
        s->cell_head[c] = (int16_t)i;
    }
}

static void get_stars_pos(uint32_t t, int *sx1, int *sy1, int *sx2, int *sy2) {
    int ang = (int)(t * 3);
    int rx = 56 + ((gfx_sin((int)(t * 2)) * 16) >> 12);
    int ry = 28 + ((gfx_cos((int)(t * 2)) * 10) >> 12);
    int ox = (gfx_cos(ang) * rx) >> 12;
    int oy = (gfx_sin(ang) * ry) >> 12;
    *sx1 = 160 + ox;
    *sy1 = 86 + oy;
    *sx2 = 160 - ox;
    *sy2 = 86 - oy;
}

static void get_dipole_pos(uint32_t t, int *px1, int *py1, int *px2, int *py2) {
    int ang = (int)(t);
    int ox = (gfx_cos(ang) * 74) >> 12;
    int oy = (gfx_sin(ang) * 32) >> 12;
    *px1 = 160 - ox;
    *py1 = 86 - oy;
    *px2 = 160 + ox;
    *py2 = 86 + oy;
}

static void get_bumpers_pos(uint32_t t, int bx[3], int by[3]) {
    int base = (int)(t * 2);
    for (int k = 0; k < 3; k++) {
        int a = base + k * 85;
        bx[k] = 160 + ((gfx_cos(a) * 68) >> 12);
        by[k] = 86 + ((gfx_sin(a) * 38) >> 12);
    }
}

static uint16_t body_color(const SwarmState *s, const Body *b) {
    int spd = abs(b->vx_q8) + abs(b->vy_q8);
    if (s->regime == 0) {
        /* Vivid neon violet-magenta-gold & electric cyan comet streams */
        uint8_t idx = (uint8_t)clamp_i32(75 + (spd >> 2), 70, 250);
        uint16_t c = (b->charge > 0) ? g_pal_plasma[idx] : g_pal_ocean[idx];
        if (b->energy > 165) c = lerp565(c, rgb565(255, 255, 255), (uint8_t)(b->energy - 145));
        return c;
    } else if (s->regime == 1) {
        /* Iridescent starling murmuration */
        uint8_t h = (uint8_t)(105 + ((b->vx_q8 + b->vy_q8) >> 5));
        return hsv565(h, 220, (uint8_t)clamp_i32(175 + (spd >> 3), 175, 255));
    } else if (s->regime == 2) {
        /* Electric Cyan (+) & Neon Magenta (-) auroral flux lines */
        uint8_t idx = (uint8_t)clamp_i32(110 + (spd >> 2), 100, 245);
        return (b->charge > 0) ? g_pal_ocean[idx] : g_pal_plasma[idx];
    } else {
        uint16_t base = hsv565(b->hue, 230, 245);
        if (b->energy > 40) base = lerp565(base, rgb565(255, 255, 255), b->energy);
        return base;
    }
}

static void step_swarm(SwarmState *s, int32_t dt_q8, bool attract_boost) {
    s->sim_tick++;
    uint32_t t = s->sim_tick;

    /* Fast decay of persistent trail buffer */
    for (int i = 0; i < TN; i++) {
        uint16_t c = s->trail[i];
        if (c) s->trail[i] = dim565(c, 212);
    }

    int sx1, sy1, sx2, sy2;
    get_stars_pos(t, &sx1, &sy1, &sx2, &sy2);

    int px1, py1, px2, py2;
    get_dipole_pos(t, &px1, &py1, &px2, &py2);

    int bx[3], by[3];
    get_bumpers_pos(t, bx, by);
    for (int k = 0; k < 3; k++) {
        if (s->bumper_flash[k] > 14) s->bumper_flash[k] -= 14;
        else s->bumper_flash[k] = 0;
    }

    if (s->regime == 1 || s->regime == 3) {
        build_spatial_grid(s);
    }

    uint32_t spd_acc = 0;

    if (s->regime == 0) {
        /* 1. BINARY SINGULARITY */
        int32_t gm = attract_boost ? 24000 : 16500;
        for (int i = 0; i < NUM_BODIES; i++) {
            Body *b = &s->bodies[i];
            int px = b->x_q8 >> 8;
            int py = b->y_q8 >> 8;

            int32_t ax = 0, ay = 0;
            for (int st = 0; st < 2; st++) {
                int stx = (st == 0) ? sx1 : sx2;
                int sty = (st == 0) ? sy1 : sy2;
                int32_t dx = stx - px;
                int32_t dy = sty - py;
                int32_t r2 = dx * dx + dy * dy;
                if (r2 < 42) {
                    /* Slingshot kick near singularity */
                    ax += (-dy * 24) - (dx * 14);
                    ay += (dx * 24) - (dy * 14);
                    b->energy = 255;
                } else {
                    int32_t f = gm / (r2 + 85);
                    ax += (dx * f) >> 3;
                    ay += (dy * f) >> 3;
                }
            }
            /* Gentle restoring tether if far offscreen */
            if (px < 10) ax += 32; else if (px > SCREEN_W - 10) ax -= 32;
            if (py < 8) ay += 32; else if (py > SCREEN_H - 8) ay -= 32;

            b->vx_q8 = (int16_t)clamp_i32(((int32_t)b->vx_q8 * 255 >> 8) + ((ax * dt_q8) >> 8), -1450, 1450);
            b->vy_q8 = (int16_t)clamp_i32(((int32_t)b->vy_q8 * 255 >> 8) + ((ay * dt_q8) >> 8), -1450, 1450);
        }
    } else if (s->regime == 1) {
        /* 2. MURMURATION BOIDS: 2 centered weaving figure-8 streams */
        int lx0 = 160 + ((gfx_sin((int)(t * 2)) * 68) >> 12);
        int ly0 = 86 + ((gfx_sin((int)(t * 4)) * 30) >> 12);
        int lx1 = 160 + ((gfx_sin((int)(t * 2 + 128)) * 68) >> 12);
        int ly1 = 86 + ((gfx_sin((int)(t * 4 + 64)) * 30) >> 12);

        for (int i = 0; i < NUM_BODIES; i++) {
            Body *b = &s->bodies[i];
            int px = b->x_q8 >> 8;
            int py = b->y_q8 >> 8;
            int gx = clamp_i32(b->x_q8 >> 12, 0, GRID_W - 1);
            int gy = clamp_i32(b->y_q8 >> 12, 0, GRID_H - 1);

            int32_t sep_x = 0, sep_y = 0;
            int32_t ali_x = 0, ali_y = 0;
            int32_t coh_x = 0, coh_y = 0;
            int cnt = 0;

            for (int oy = -1; oy <= 1; oy++) {
                int ny = gy + oy;
                if ((unsigned)ny >= GRID_H) continue;
                for (int ox = -1; ox <= 1; ox++) {
                    int nx = gx + ox;
                    if ((unsigned)nx >= GRID_W) continue;
                    int j = s->cell_head[ny * GRID_W + nx];
                    while (j >= 0 && cnt < 12) {
                        if (j != i) {
                            const Body *o = &s->bodies[j];
                            int32_t dx = (o->x_q8 - b->x_q8) >> 8;
                            int32_t dy = (o->y_q8 - b->y_q8) >> 8;
                            int32_t d2 = dx * dx + dy * dy;
                            if (d2 < 360) {
                                cnt++;
                                ali_x += o->vx_q8;
                                ali_y += o->vy_q8;
                                coh_x += dx;
                                coh_y += dy;
                                if (d2 < 36 && d2 > 0) {
                                    sep_x -= (dx * 24) / (d2 + 8);
                                    sep_y -= (dy * 24) / (d2 + 8);
                                }
                            }
                        }
                        j = s->next_body[j];
                    }
                }
            }

            int32_t ax = sep_x * 2;
            int32_t ay = sep_y * 2;
            if (cnt > 0) {
                ax += ((ali_x / cnt - b->vx_q8) >> 2) + ((coh_x / cnt) * 2);
                ay += ((ali_y / cnt - b->vy_q8) >> 2) + ((coh_y / cnt) * 2);
            }
            /* Two weaving figure-8 wind targets + soft border steer */
            int lead_x = (b->charge > 0) ? lx0 : lx1;
            int lead_y = (b->charge > 0) ? ly0 : ly1;
            int32_t tx = lead_x - px;
            int32_t ty = lead_y - py;
            ax += (tx * (attract_boost ? 3 : 2)) >> 1;
            ay += (ty * (attract_boost ? 3 : 2)) >> 1;

            if (px < 38) ax += (38 - px) * 6; else if (px > 282) ax -= (px - 282) * 6;
            if (py < 30) ay += (30 - py) * 6; else if (py > 142) ay -= (py - 142) * 6;

            int32_t des_vx = b->vx_q8 + ((ax * dt_q8) >> 10);
            int32_t des_vy = b->vy_q8 + ((ay * dt_q8) >> 10);

            /* Normalize desired velocity to smooth cruise speed (~600 Q8.8) & low-pass turn */
            uint32_t sp = isqrt32((uint32_t)(des_vx * des_vx + des_vy * des_vy)) + 1U;
            int32_t target_vx = (des_vx * 600) / (int32_t)sp;
            int32_t target_vy = (des_vy * 600) / (int32_t)sp;
            int32_t nvx = (b->vx_q8 * 7 + target_vx) >> 3;
            int32_t nvy = (b->vy_q8 * 7 + target_vy) >> 3;

            b->vx_q8 = (int16_t)clamp_i32(nvx, -950, 950);
            b->vy_q8 = (int16_t)clamp_i32(nvy, -950, 950);
        }
    } else if (s->regime == 2) {
        /* 3. MAGNETIC DIPOLE: sweeping pole-to-pole field arcs */
        for (int i = 0; i < NUM_BODIES; i++) {
            Body *b = &s->bodies[i];
            int px = b->x_q8 >> 8;
            int py = b->y_q8 >> 8;

            int32_t dx1 = px1 - px, dy1 = py1 - py;
            int32_t dx2 = px2 - px, dy2 = py2 - py;
            int32_t r2_1 = dx1 * dx1 + dy1 * dy1;
            int32_t r2_2 = dx2 * dx2 + dy2 * dy2;

            /* Recycle captured particle from sink pole out of source pole in sweeping fan */
            int32_t sink_r2 = (b->charge > 0) ? r2_2 : r2_1;
            if (sink_r2 < 72 || px <= 2 || px >= SCREEN_W - 3 || py <= 2 || py >= SCREEN_H - 3) {
                int src_x = (b->charge > 0) ? px1 : px2;
                int src_y = (b->charge > 0) ? py1 : py2;
                /* Emit into symmetric upper/lower lobes perpendicular & backward to arch smoothly */
                int base_ang = (b->charge > 0) ? 0 : 128;
                int fan = (int)(rng_byte(s) % 180) - 90;
                uint8_t ang = (uint8_t)(base_ang + fan + (int)(s->sim_tick));
                b->x_q8 = (src_x << 8) + ((gfx_cos(ang) * 9) >> 4);
                b->y_q8 = (src_y << 8) + ((gfx_sin(ang) * 9) >> 4);
                b->vx_q8 = (int16_t)((gfx_cos(ang) * 680) >> 12);
                b->vy_q8 = (int16_t)((gfx_sin(ang) * 680) >> 12);
                b->energy = 240;
                continue;
            }

            /* Pure dipole field: source repels strongly up close, sink attracts steadily */
            int32_t q = b->charge;
            int32_t f_src = -24000 / ((q > 0 ? r2_1 : r2_2) + 180);
            int32_t f_snk = +28000 / ((q > 0 ? r2_2 : r2_1) + 220);
            int32_t fx_src = (q > 0 ? dx1 : dx2) * f_src;
            int32_t fy_src = (q > 0 ? dy1 : dy2) * f_src;
            int32_t fx_snk = (q > 0 ? dx2 : dx1) * f_snk;
            int32_t fy_snk = (q > 0 ? dy2 : dy1) * f_snk;

            int32_t ax = (fx_src + fx_snk) >> 3;
            int32_t ay = (fy_src + fy_snk) >> 3;

            /* Gentle arch boost away from center axis so upper/lower lobes bloom wide */
            int32_t arch = (py < 86) ? -14 : 14;
            ay += arch;

            /* Subtle helical shimmer */
            int32_t swirl = (attract_boost ? 12 : 6) * q;
            ax += (-b->vy_q8 * swirl) >> 8;
            ay += (b->vx_q8 * swirl) >> 8;

            b->vx_q8 = (int16_t)clamp_i32(((int32_t)b->vx_q8 * 244 >> 8) + ((ax * dt_q8) >> 8), -1250, 1250);
            b->vy_q8 = (int16_t)clamp_i32(((int32_t)b->vy_q8 * 244 >> 8) + ((ay * dt_q8) >> 8), -1250, 1250);
        }
    } else {
        /* 4. COSMIC PINBALL */
        int grav_ang = (int)(t * 2);
        int32_t gx_acc = (gfx_cos(grav_ang) * (attract_boost ? 34 : 18)) >> 12;
        int32_t gy_acc = (gfx_sin(grav_ang) * (attract_boost ? 34 : 18)) >> 12;

        /* Pairwise elastic collisions via spatial grid */
        for (int i = 0; i < NUM_BODIES; i++) {
            Body *b = &s->bodies[i];
            int gx = clamp_i32(b->x_q8 >> 12, 0, GRID_W - 1);
            int gy = clamp_i32(b->y_q8 >> 12, 0, GRID_H - 1);

            for (int oy = -1; oy <= 1; oy++) {
                int ny = gy + oy;
                if ((unsigned)ny >= GRID_H) continue;
                for (int ox = -1; ox <= 1; ox++) {
                    int nx = gx + ox;
                    if ((unsigned)nx >= GRID_W) continue;
                    int j = s->cell_head[ny * GRID_W + nx];
                    while (j >= 0) {
                        if (j > i) {
                            Body *o = &s->bodies[j];
                            int32_t dx = o->x_q8 - b->x_q8;
                            int32_t dy = o->y_q8 - b->y_q8;
                            int32_t px_dx = dx >> 8;
                            int32_t px_dy = dy >> 8;
                            int32_t min_d = b->size + o->size + 2;
                            int32_t d2 = px_dx * px_dx + px_dy * px_dy;
                            if (d2 > 0 && d2 < min_d * min_d) {
                                int32_t rvx = o->vx_q8 - b->vx_q8;
                                int32_t rvy = o->vy_q8 - b->vy_q8;
                                int32_t vn = rvx * px_dx + rvy * px_dy;
                                if (vn < 0) {
                                    int32_t imp = vn / (d2 + 1);
                                    b->vx_q8 = (int16_t)clamp_i32(b->vx_q8 + imp * px_dx, -1300, 1300);
                                    b->vy_q8 = (int16_t)clamp_i32(b->vy_q8 + imp * px_dy, -1300, 1300);
                                    o->vx_q8 = (int16_t)clamp_i32(o->vx_q8 - imp * px_dx, -1300, 1300);
                                    o->vy_q8 = (int16_t)clamp_i32(o->vy_q8 - imp * px_dy, -1300, 1300);
                                    b->energy = 210;
                                    o->energy = 210;
                                }
                            }
                        }
                        j = s->next_body[j];
                    }
                }
            }

            /* Elastic bounce off 3 glowing bumper orbs */
            int px = b->x_q8 >> 8;
            int py = b->y_q8 >> 8;
            for (int k = 0; k < 3; k++) {
                int32_t dx = px - bx[k];
                int32_t dy = py - by[k];
                int32_t d2 = dx * dx + dy * dy;
                int32_t rad = 11 + b->size;
                if (d2 > 0 && d2 < rad * rad) {
                    uint32_t d = isqrt32((uint32_t)d2) + 1U;
                    int32_t nx = (dx * 256) / (int32_t)d;
                    int32_t ny = (dy * 256) / (int32_t)d;
                    int32_t vn = ((int32_t)b->vx_q8 * nx + (int32_t)b->vy_q8 * ny) >> 8;
                    if (vn < 0) {
                        b->vx_q8 = (int16_t)clamp_i32(b->vx_q8 - ((vn * nx * 9) >> 10), -1350, 1350);
                        b->vy_q8 = (int16_t)clamp_i32(b->vy_q8 - ((vn * ny * 9) >> 10), -1350, 1350);
                    }
                    b->x_q8 = (bx[k] << 8) + ((nx * (rad + 1)));
                    b->y_q8 = (by[k] << 8) + ((ny * (rad + 1)));
                    b->energy = 255;
                    s->bumper_flash[k] = 255;
                }
            }

            b->vx_q8 = (int16_t)clamp_i32(((int32_t)b->vx_q8 * 255 >> 8) + ((gx_acc * dt_q8) >> 8), -1350, 1350);
            b->vy_q8 = (int16_t)clamp_i32(((int32_t)b->vy_q8 * 255 >> 8) + ((gy_acc * dt_q8) >> 8), -1350, 1350);
        }
    }

    /* Integrate positions + plot into 160x86 trail buffer */
    for (int i = 0; i < NUM_BODIES; i++) {
        Body *b = &s->bodies[i];
        int tx0 = b->x_q8 >> 9;
        int ty0 = b->y_q8 >> 9;

        b->x_q8 += (b->vx_q8 * dt_q8) >> 8;
        b->y_q8 += (b->vy_q8 * dt_q8) >> 8;

        /* Elastic wall bounce for Pinball, soft wrap/bounce otherwise */
        if (s->regime == 3) {
            if (b->x_q8 < (4 << 8)) {
                b->x_q8 = (4 << 8);
                b->vx_q8 = (int16_t)abs(b->vx_q8);
                b->energy = 200;
            } else if (b->x_q8 > ((SCREEN_W - 5) << 8)) {
                b->x_q8 = ((SCREEN_W - 5) << 8);
                b->vx_q8 = (int16_t)(-abs(b->vx_q8));
                b->energy = 200;
            }
            if (b->y_q8 < (4 << 8)) {
                b->y_q8 = (4 << 8);
                b->vy_q8 = (int16_t)abs(b->vy_q8);
                b->energy = 200;
            } else if (b->y_q8 > ((SCREEN_H - 5) << 8)) {
                b->y_q8 = ((SCREEN_H - 5) << 8);
                b->vy_q8 = (int16_t)(-abs(b->vy_q8));
                b->energy = 200;
            }
        } else {
            if (b->x_q8 < 0) { b->x_q8 = 0; b->vx_q8 = (int16_t)(abs(b->vx_q8) >> 1); }
            else if (b->x_q8 >= (SCREEN_W << 8)) { b->x_q8 = ((SCREEN_W - 1) << 8); b->vx_q8 = (int16_t)(-(abs(b->vx_q8) >> 1)); }
            if (b->y_q8 < 0) { b->y_q8 = 0; b->vy_q8 = (int16_t)(abs(b->vy_q8) >> 1); }
            else if (b->y_q8 >= (SCREEN_H << 8)) { b->y_q8 = ((SCREEN_H - 1) << 8); b->vy_q8 = (int16_t)(-(abs(b->vy_q8) >> 1)); }
        }

        int tx1 = b->x_q8 >> 9;
        int ty1 = b->y_q8 >> 9;
        uint16_t col = body_color(s, b);
        plot_trail_seg(s, tx0, ty0, tx1, ty1, dim565(col, 130));

        if (b->energy > 12) b->energy -= 12;
        else b->energy = 0;

        spd_acc += (uint32_t)(abs(b->vx_q8) + abs(b->vy_q8));
    }

    s->avg_speed = (uint16_t)(spd_acc / NUM_BODIES);
}

static void trigger_supernova(SwarmState *s) {
    for (int i = 0; i < NUM_BODIES; i++) {
        Body *b = &s->bodies[i];
        int32_t dx = (b->x_q8 >> 8) - (SCREEN_W / 2);
        int32_t dy = (b->y_q8 >> 8) - (SCREEN_H / 2);
        int32_t d2 = dx * dx + dy * dy;
        uint32_t d = isqrt32((uint32_t)(d2 + 16)) + 1U;
        int32_t rx = (dx * 950) / (int32_t)d;
        int32_t ry = (dy * 950) / (int32_t)d;
        /* Radial explosion + swirling tangential kick */
        b->vx_q8 = (int16_t)clamp_i32(rx - (dy * 3), -1450, 1450);
        b->vy_q8 = (int16_t)clamp_i32(ry + (dx * 3), -1450, 1450);
        b->energy = 255;
    }
    s->shock_r = 6;
    s->shock_alpha = 245;
    s->led_flash = 255;
}

static void draw_soft_glow(uint16_t *fb, int cx, int cy, int rad, uint16_t col, uint8_t intensity) {
    int y0 = clamp_i32(cy - rad, 0, SCREEN_H - 1);
    int y1 = clamp_i32(cy + rad, 0, SCREEN_H - 1);
    int x0 = clamp_i32(cx - rad, 0, SCREEN_W - 1);
    int x1 = clamp_i32(cx + rad, 0, SCREEN_W - 1);
    int r2 = rad * rad;
    for (int py = y0; py <= y1; py++) {
        int dy = py - cy;
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = x0; px <= x1; px++) {
            int dx = px - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 < r2) {
                uint32_t u = ((uint32_t)(r2 - d2) * 255U) / (uint32_t)r2;
                uint32_t k = (u * u * intensity) >> 16;
                if (k > 2) {
                    row[px] = add565(row[px], dim565(col, (uint8_t)k));
                }
            }
        }
    }
}

static void render_swarm(SwarmState *s, uint16_t *fb) {
    /* 1. Fast 2x2 upscale of persistent 160x86 trail buffer to 320x172 */
    for (int y = 0; y < TH; y++) {
        const uint16_t *src = s->trail + y * TW;
        uint32_t *fb0 = (uint32_t *)(fb + (y * 2) * SCREEN_W);
        uint32_t *fb1 = (uint32_t *)(fb + (y * 2 + 1) * SCREEN_W);
        for (int x = 0; x < TW; x++) {
            uint16_t c = src[x];
            /* Subtle deep-space backdrop floor */
            if (c == 0) c = 0x0823; /* rgb565(6, 4, 24) */
            uint32_t pair = (uint32_t)c | ((uint32_t)c << 16);
            fb0[x] = pair;
            fb1[x] = pair;
        }
    }

    /* 2. Twinkling deep-space stars */
    for (int i = 0; i < NUM_STARS; i++) {
        uint8_t tw = (uint8_t)(s->stars[i].phase + s->sim_tick * s->stars[i].speed);
        int b = 55 + ((gfx_sin(tw) + 4096) >> 6);
        uint16_t sc = dim565(rgb565(175, 200, 255), (uint8_t)clamp_i32(b, 35, 195));
        gfx_pixel_add(fb, s->stars[i].x, s->stars[i].y, sc);
    }

    /* 3. Luminous attractors / poles / bumpers with smooth radial bloom */
    uint32_t t = s->sim_tick;
    if (s->regime == 0) {
        int sx1, sy1, sx2, sy2;
        get_stars_pos(t, &sx1, &sy1, &sx2, &sy2);
        draw_soft_glow(fb, sx1, sy1, 24, rgb565(255, 165, 40), 235);
        gfx_fill_circle(fb, sx1, sy1, 3, rgb565(255, 248, 220));
        draw_soft_glow(fb, sx2, sy2, 24, rgb565(75, 205, 255), 235);
        gfx_fill_circle(fb, sx2, sy2, 3, rgb565(225, 250, 255));
    } else if (s->regime == 2) {
        int px1, py1, px2, py2;
        get_dipole_pos(t, &px1, &py1, &px2, &py2);
        draw_soft_glow(fb, px1, py1, 24, rgb565(45, 235, 255), 230);
        gfx_fill_circle(fb, px1, py1, 4, rgb565(220, 252, 255));
        draw_soft_glow(fb, px2, py2, 24, rgb565(255, 70, 215), 230);
        gfx_fill_circle(fb, px2, py2, 4, rgb565(255, 220, 250));
    } else if (s->regime == 3) {
        int bx[3], by[3];
        get_bumpers_pos(t, bx, by);
        for (int k = 0; k < 3; k++) {
            uint8_t fl = s->bumper_flash[k];
            uint16_t bcol = (k == 0) ? rgb565(255, 170, 50) : ((k == 1) ? rgb565(170, 95, 255) : rgb565(50, 235, 220));
            draw_soft_glow(fb, bx[k], by[k], 20, bcol, (uint8_t)(145 + (fl >> 1)));
            gfx_fill_circle(fb, bx[k], by[k], 8, lerp565(bcol, rgb565(255, 255, 255), fl >> 1));
            gfx_draw_circle(fb, bx[k], by[k], 9, rgb565(240, 245, 255));
        }
    }

    /* 4. Crisp 320x172 glowing particle heads */
    for (int i = 0; i < NUM_BODIES; i++) {
        const Body *b = &s->bodies[i];
        int sx = b->x_q8 >> 8;
        int sy = b->y_q8 >> 8;
        uint16_t col = body_color(s, b);
        uint16_t halo = dim565(col, 110);
        uint16_t core = lerp565(col, rgb565(255, 255, 255), 140);

        gfx_pixel_add(fb, sx - 1, sy, halo);
        gfx_pixel_add(fb, sx + 1, sy, halo);
        gfx_pixel_add(fb, sx, sy - 1, halo);
        gfx_pixel_add(fb, sx, sy + 1, halo);
        gfx_pixel(fb, sx, sy, core);
        if (b->size > 1 || s->regime == 1) {
            gfx_pixel(fb, sx + 1, sy, col);
            gfx_pixel(fb, sx, sy + 1, col);
            gfx_pixel_add(fb, sx + 1, sy + 1, halo);
        }
    }

    if (s->shock_alpha > 6) {
        gfx_ring_glow(fb, SCREEN_W / 2, SCREEN_H / 2, s->shock_r, 9, rgb565(220, 185, 255), s->shock_alpha);
        s->shock_r = (uint8_t)(s->shock_r + 9);
        s->shock_alpha = (uint8_t)(s->shock_alpha > 16 ? s->shock_alpha - 16 : 0);
    }
}

static void swarm_init(void *arena) {
    SwarmState *s = (SwarmState *)arena;
    memset(s, 0, sizeof(*s));
    s->rng = 0x51A2B3C4U;

    for (int i = 0; i < NUM_STARS; i++) {
        s->stars[i].x = (int16_t)(xorshift32(&s->rng) % SCREEN_W);
        s->stars[i].y = (int16_t)(xorshift32(&s->rng) % SCREEN_H);
        s->stars[i].phase = rng_byte(s);
        s->stars[i].speed = (uint8_t)(1 + (rng_byte(s) & 3));
    }

    seed_regime(s, 0, true);
    for (int i = 0; i < 36; i++) {
        step_swarm(s, 256, false);
    }
    set_toast(s, s_regime_names[0], rgb565(175, 110, 255));
}

static AppResult swarm_tick(void *arena, uint16_t *fb, const AppInput *in) {
    SwarmState *s = (SwarmState *)arena;

    if (in->tap) {
        uint8_t next = (uint8_t)((s->regime + 1) & 3U);
        seed_regime(s, next, true);
        int extra = (next == 1) ? 0 : 28;
        for (int i = 0; i < extra; i++) step_swarm(s, 256, false);
        static const uint16_t cols[4] = {0xAF7F, 0x3F7F, 0xFBB7, 0xFD69};
        set_toast(s, s_regime_names[next], cols[next]);
    }
    if (in->double_tap) {
        trigger_supernova(s);
        set_toast(s, "SUPERNOVA BURST", rgb565(255, 225, 120));
    }

    uint32_t dt_c = clamp_i32((int32_t)in->dt_ms, 12, 36);
    int32_t dt_q8 = (int32_t)((dt_c * 256U) / 25U);
    bool boost = (in->down && in->hold_ms > 100 && in->hold_ms < 550);

    step_swarm(s, dt_q8, boost);
    render_swarm(s, fb);

    if (s->toast_ms > 0) {
        uint8_t alpha = (s->toast_ms > 700) ? 255 : (uint8_t)((s->toast_ms * 255U) / 700U);
        gfx_draw_toast(fb, s->toast_msg, s->toast_col, alpha);
        s->toast_ms = (s->toast_ms > in->dt_ms) ? (s->toast_ms - in->dt_ms) : 0;
    }

    if (s->led_flash > 15) {
        board_led_set(255, s->led_flash, 255);
        s->led_flash = (uint8_t)(s->led_flash - 15);
    } else {
        uint8_t sp = (uint8_t)clamp_i32((int32_t)s->avg_speed / 3, 45, 255);
        switch (s->regime) {
            case 0:  board_led_set(sp, (uint8_t)(sp / 2), 255); break;
            case 1:  board_led_set(45, sp, (uint8_t)(sp * 3 / 4)); break;
            case 2:  board_led_set(sp, 65, 220); break;
            default: board_led_set(255, sp, 70); break;
        }
    }

    return APP_RES_CONTINUE;
}

static void pv_add_glow(uint16_t *fb, int x0, int y0, int x1, int y1, int cx, int cy, int rad, uint16_t col, uint8_t intensity) {
    int r2 = rad * rad;
    int gy0 = (cy - rad < y0) ? y0 : cy - rad;
    int gy1 = (cy + rad >= y1) ? y1 - 1 : cy + rad;
    int gx0 = (cx - rad < x0) ? x0 : cx - rad;
    int gx1 = (cx + rad >= x1) ? x1 - 1 : cx + rad;
    for (int py = gy0; py <= gy1; py++) {
        int dy = py - cy;
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = gx0; px <= gx1; px++) {
            int dx = px - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 < r2) {
                int fall = r2 - d2;
                int k = (fall * fall * intensity) / (r2 * r2 + 1);
                if (k > 255) k = 255;
                if (k > 3) row[px] = add565(row[px], dim565(col, (uint8_t)k));
            }
        }
    }
}

static void swarm_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > SCREEN_W ? SCREEN_W : rx + rw;
    int y1 = ry + rh > SCREEN_H ? SCREEN_H : ry + rh;
    if (x0 >= x1 || y0 >= y1 || rw <= 4 || rh <= 4) return;

    /* Deep cosmic indigo background */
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
            row[px] = rgb565((uint8_t)(6 + (ly >> 4)), 4, (uint8_t)(22 + (ly >> 3)));
        }
    }

    int ph = (int)(t_ms / 16U);
    int mcx = rx + rw / 2;
    int mcy = ry + rh / 2;
    int ox = (gfx_cos(ph * 2) * (rw / 5)) >> 12;
    int oy = (gfx_sin(ph * 2) * (rh / 5)) >> 12;

    /* Twin orbiting stars clipped strictly inside [x0, x1) x [y0, y1) */
    pv_add_glow(fb, x0, y0, x1, y1, mcx + ox, mcy + oy, 14, rgb565(255, 180, 50), 210);
    pv_add_glow(fb, x0, y0, x1, y1, mcx - ox, mcy - oy, 14, rgb565(80, 220, 255), 210);

    /* Spiraling continuous comet ribbons & bright heads */
    for (int p = 0; p < 22; p++) {
        int base_a = p * 11 + ph * 3;
        int rad_x = (rw * (16 + (p % 6) * 5)) / 100;
        int rad_y = (rh * (16 + (p % 6) * 5)) / 100;
        uint16_t col = (p & 1) ? rgb565(255, 165, 65) : rgb565(115, 225, 255);
        for (int tr = 12; tr >= 0; tr--) {
            int ta = base_a - tr * 2;
            int px = mcx + ((gfx_cos(ta) * rad_x) >> 12);
            int py = mcy + ((gfx_sin(ta) * rad_y) >> 12);
            if (px >= x0 + 1 && px < x1 - 1 && py >= y0 + 1 && py < y1 - 1) {
                uint8_t fade = (uint8_t)(240 - tr * 17);
                fb[py * SCREEN_W + px] = add565(fb[py * SCREEN_W + px], dim565(col, fade));
                if (tr == 0) {
                    fb[py * SCREEN_W + px] = rgb565(255, 252, 245);
                }
            }
        }
    }
}

const AppDesc g_app_swarm = {
    .id = 7,
    .name = "GRAVITY COSMOS",
    .tagline = "220-BODY SWARM",
    .is_game = false,
    .accent = 0xB39F, /* rgb565(175, 110, 255) */
    .led_r = 175,
    .led_g = 90,
    .led_b = 255,
    .init = swarm_init,
    .tick = swarm_tick,
    .draw_preview = swarm_preview,
};
