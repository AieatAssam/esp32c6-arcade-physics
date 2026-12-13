#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "gfx.h"
#include "board.h"

#define SW 160
#define SH 86
#define NCELLS (SW * SH)

enum {
    EL_EMPTY = 0,
    EL_STONE = 1,
    EL_SAND = 2,
    EL_WATER = 3,
    EL_FIRE = 4,
    EL_STEAM = 5,
    EL_LAVA = 6,
    EL_PLANT = 7,
    EL_POWDER = 8,
    EL_EMBER = 9,
    EL_SEED = 10,
};

#define EL_UPDATED 0x80U
#define EL_MASK    0x7FU

typedef struct {
    int32_t x_q8;
    int32_t y_q8;
    int16_t vx_q8;
    int16_t vy_q8;
    uint8_t life;
    uint8_t kind; /* 0 = ember, 1 = meteor */
} Ballistic;

#define MAX_BALLISTIC 24

typedef struct {
    uint8_t type[NCELLS];
    uint8_t meta[NCELLS];
    uint8_t glow[NCELLS];
    Ballistic ball[MAX_BALLISTIC];

    uint32_t rng;
    uint32_t sim_tick;
    uint32_t monsoon_frames;
    uint32_t toast_ms;
    const char *toast_msg;
    uint16_t toast_col;

    uint8_t event_idx;
    uint8_t terrain_style;
    uint8_t shake_frames;
    uint8_t led_flash;
    uint16_t fire_energy;
    uint16_t water_count;
} SandState;

_Static_assert(sizeof(SandState) <= APP_ARENA_SIZE, "SandState exceeds 64KB arena");

static inline uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static inline uint8_t rng_byte(SandState *s) {
    return (uint8_t)(xorshift32(&s->rng) >> 16);
}

static inline int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void set_toast(SandState *s, const char *msg, uint16_t col) {
    s->toast_msg = msg;
    s->toast_col = col;
    s->toast_ms = 1800;
}

static inline void put_cell(SandState *s, int x, int y, uint8_t elem, uint8_t meta) {
    if ((unsigned)x >= SW || (unsigned)y >= SH) return;
    int idx = y * SW + x;
    s->type[idx] = elem;
    s->meta[idx] = meta;
    if (elem == EL_LAVA || elem == EL_FIRE || elem == EL_EMBER) {
        s->glow[idx] = 255;
    }
}

static void add_glow_disc(SandState *s, int cx, int cy, int rad, uint8_t amount) {
    int r2 = rad * rad;
    int y0 = clamp_i(cy - rad, 0, SH - 1);
    int y1 = clamp_i(cy + rad, 0, SH - 1);
    int x0 = clamp_i(cx - rad, 0, SW - 1);
    int x1 = clamp_i(cx + rad, 0, SW - 1);
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy;
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2) {
                int add = ((r2 - d2) * (int)amount) / (r2 + 1);
                int idx = y * SW + x;
                int v = s->glow[idx] + add;
                s->glow[idx] = (uint8_t)(v > 255 ? 255 : v);
            }
        }
    }
}

static void spawn_ballistic(SandState *s, int x, int y, int vx_q8, int vy_q8, uint8_t life, uint8_t kind) {
    for (int i = 0; i < MAX_BALLISTIC; i++) {
        if (s->ball[i].life == 0) {
            s->ball[i].x_q8 = x << 8;
            s->ball[i].y_q8 = y << 8;
            s->ball[i].vx_q8 = (int16_t)vx_q8;
            s->ball[i].vy_q8 = (int16_t)vy_q8;
            s->ball[i].life = life;
            s->ball[i].kind = kind;
            return;
        }
    }
}

static void carve_or_fill_stone_arc(SandState *s, int x0, int x1, int base_y, int amp, int freq, int phase, int thick) {
    for (int x = x0; x <= x1; x++) {
        if ((unsigned)x >= SW) continue;
        int ang = ((x - x0) * freq) / (x1 - x0 + 1) + phase;
        int cy = base_y + ((gfx_sin(ang) * amp) >> 12);
        for (int dy = 0; dy < thick; dy++) {
            int y = cy + dy;
            if ((unsigned)y >= SH) continue;
            uint8_t shade = (uint8_t)(40 + ((x * 5 + y * 13 + (rng_byte(s) & 31)) & 127));
            put_cell(s, x, y, EL_STONE, shade);
        }
    }
}

static void build_terrain(SandState *s, uint8_t style) {
    memset(s->type, 0, sizeof(s->type));
    memset(s->meta, 0, sizeof(s->meta));
    memset(s->glow, 0, sizeof(s->glow));
    memset(s->ball, 0, sizeof(s->ball));
    s->monsoon_frames = 0;

    /* Sculpted upper-side catch basin + central terraced bowls + floor caldera */
    if (style == 0) {
        /* Terraced twin waterfall bowls over central magma caldera */
        carve_or_fill_stone_arc(s, 14, 68, 28, 7, 128, 0, 4);
        carve_or_fill_stone_arc(s, 92, 146, 30, 7, 128, 128, 4);
        carve_or_fill_stone_arc(s, 36, 124, 52, 9, 128, 0, 5);
        carve_or_fill_stone_arc(s, 6, 56, 70, 5, 110, 20, 5);
        carve_or_fill_stone_arc(s, 104, 154, 70, 5, 110, 140, 5);
        carve_or_fill_stone_arc(s, 52, 108, 81, 3, 128, 0, 5);
    } else if (style == 1) {
        /* Winding canyon funnel */
        carve_or_fill_stone_arc(s, 8, 92, 24, 8, 96, 16, 4);
        carve_or_fill_stone_arc(s, 68, 152, 42, 8, 96, 144, 4);
        carve_or_fill_stone_arc(s, 16, 104, 60, 7, 112, 0, 5);
        carve_or_fill_stone_arc(s, 54, 152, 76, 6, 128, 64, 5);
    } else {
        /* Floating sanctuary islands & deep basin */
        carve_or_fill_stone_arc(s, 22, 62, 25, 6, 128, 0, 4);
        carve_or_fill_stone_arc(s, 98, 138, 25, 6, 128, 0, 4);
        carve_or_fill_stone_arc(s, 56, 104, 43, 7, 128, 0, 4);
        carve_or_fill_stone_arc(s, 14, 146, 69, 10, 128, 0, 5);
    }

    /* Solid rim ledges at very bottom center (leaving side vents open for continuous flow) */
    for (int x = 14; x < SW - 14; x++) {
        for (int y = SH - 3; y < SH; y++) {
            if ((s->type[y * SW + x] & EL_MASK) == EL_EMPTY) {
                put_cell(s, x, y, EL_STONE, (uint8_t)(50 + ((x * 7 + y * 11) & 95)));
            }
        }
    }

    /* Seed initial water pools, golden sand dunes, powder shelf, vines, and magma pool */
    for (int y = 18; y < 32; y++) {
        for (int x = 28; x < 54; x++) {
            if ((s->type[y * SW + x] & EL_MASK) == EL_EMPTY && y > 23) {
                put_cell(s, x, y, EL_WATER, rng_byte(s));
            }
        }
    }
    for (int y = 38; y < 52; y++) {
        for (int x = 60; x < 100; x++) {
            if ((s->type[y * SW + x] & EL_MASK) == EL_EMPTY && (x - 80) * (x - 80) + (y - 48) * (y - 48) < 200) {
                put_cell(s, x, y, EL_WATER, rng_byte(s));
            }
        }
    }
    for (int y = 14; y < 29; y++) {
        for (int x = 104; x < 134; x++) {
            if ((s->type[y * SW + x] & EL_MASK) == EL_EMPTY && abs(x - 119) + (28 - y) < 15) {
                put_cell(s, x, y, EL_SAND, (uint8_t)((y * 12 + (rng_byte(s) & 31)) & 255));
            }
        }
    }

    /* Small gunpowder cache on a terrace */
    for (int y = 55; y < 65; y++) {
        for (int x = 22; x < 34; x++) {
            if ((s->type[y * SW + x] & EL_MASK) == EL_EMPTY) {
                put_cell(s, x, y, EL_POWDER, rng_byte(s));
            }
        }
    }

    /* Warm molten lava pool at bottom center */
    for (int y = 74; y < 82; y++) {
        for (int x = 68; x < 92; x++) {
            if ((s->type[y * SW + x] & EL_MASK) == EL_EMPTY) {
                put_cell(s, x, y, EL_LAVA, rng_byte(s));
            }
        }
    }

    /* Sprout lush starter vines near water bowl */
    for (int x = 44; x <= 62; x += 4) {
        for (int y = 20; y < 56; y++) {
            if ((s->type[y * SW + x] & EL_MASK) == EL_STONE && y > 2 &&
                (s->type[(y - 1) * SW + x] & EL_MASK) == EL_EMPTY) {
                put_cell(s, x, y - 1, EL_PLANT, (uint8_t)(40 + (rng_byte(s) & 63)));
                put_cell(s, x, y - 2, EL_PLANT, (uint8_t)(60 + (rng_byte(s) & 63)));
                break;
            }
        }
    }
}

static void clear_updated_flags(SandState *s) {
    uint32_t *tp = (uint32_t *)s->type;
    for (int i = 0; i < NCELLS / 4; i++) {
        tp[i] &= 0x7F7F7F7FU;
    }
}

static inline void swap_cells(SandState *s, int a, int b) {
    uint8_t t = s->type[a];
    uint8_t m = s->meta[a];
    s->type[a] = s->type[b];
    s->meta[a] = s->meta[b];
    s->type[b] = t | EL_UPDATED;
    s->meta[b] = m;
    /* Keep moved-into source marked if non-empty */
    if ((s->type[a] & EL_MASK) != EL_EMPTY) {
        s->type[a] |= EL_UPDATED;
    }
}

static void detonate_powder(SandState *s, int cx, int cy) {
    add_glow_disc(s, cx, cy, 9, 240);
    s->led_flash = 255;
    if (s->shake_frames < 5) s->shake_frames = 5;

    for (int dy = -3; dy <= 3; dy++) {
        int y = cy + dy;
        if ((unsigned)y >= SH) continue;
        for (int dx = -3; dx <= 3; dx++) {
            int x = cx + dx;
            if ((unsigned)x >= SW) continue;
            if (dx * dx + dy * dy > 10) continue;
            int idx = y * SW + x;
            uint8_t el = s->type[idx] & EL_MASK;
            if (el == EL_POWDER || el == EL_PLANT || el == EL_EMPTY || el == EL_SAND) {
                if (el == EL_POWDER && (dx != 0 || dy != 0)) {
                    /* Leave nearby powder to chain-react on next tick or turn to fire */
                    if ((rng_byte(s) & 3) == 0) continue;
                }
                if (el == EL_STONE) continue;
                s->type[idx] = EL_FIRE | EL_UPDATED;
                s->meta[idx] = (uint8_t)(22 + (rng_byte(s) & 23));
                s->glow[idx] = 255;
            }
        }
    }

    for (int k = 0; k < 4; k++) {
        int vx = ((int)(rng_byte(s) & 127) - 64) * 8;
        int vy = -180 - (int)(rng_byte(s) & 127) * 3;
        spawn_ballistic(s, cx, cy, vx, vy, (uint8_t)(16 + (rng_byte(s) & 15)), 0);
    }
}

static void step_ballistics(SandState *s) {
    for (int i = 0; i < MAX_BALLISTIC; i++) {
        Ballistic *b = &s->ball[i];
        if (b->life == 0) continue;
        b->life--;
        b->vy_q8 += (b->kind == 1) ? 16 : 22;
        b->x_q8 += b->vx_q8;
        b->y_q8 += b->vy_q8;

        int gx = b->x_q8 >> 8;
        int gy = b->y_q8 >> 8;
        if ((unsigned)gx >= SW || gy >= SH) {
            b->life = 0;
            continue;
        }
        if (gy < 0) continue;

        int idx = gy * SW + gx;
        uint8_t hit = s->type[idx] & EL_MASK;
        add_glow_disc(s, gx, gy, b->kind ? 5 : 2, b->kind ? 230 : 160);

        if (b->kind == 1) {
            /* Blazing meteor leaves fire trail and explodes on impact */
            if (hit == EL_EMPTY) {
                s->type[idx] = EL_FIRE | EL_UPDATED;
                s->meta[idx] = 28;
            } else {
                /* Meteor impact crater */
                s->shake_frames = 12;
                s->led_flash = 255;
                add_glow_disc(s, gx, gy, 13, 255);
                for (int dy = -6; dy <= 6; dy++) {
                    int y = gy + dy;
                    if ((unsigned)y >= SH - 1) continue;
                    for (int dx = -6; dx <= 6; dx++) {
                        int x = gx + dx;
                        if ((unsigned)x >= SW) continue;
                        int d2 = dx * dx + dy * dy;
                        int cidx = y * SW + x;
                        if (d2 <= 18) {
                            s->type[cidx] = (d2 > 10 && (rng_byte(s) & 1)) ? (EL_LAVA | EL_UPDATED) : (EL_FIRE | EL_UPDATED);
                            s->meta[cidx] = (uint8_t)(28 + (rng_byte(s) & 31));
                            s->glow[cidx] = 255;
                        } else if (d2 <= 36 && (s->type[cidx] & EL_MASK) == EL_STONE && (rng_byte(s) & 1)) {
                            s->type[cidx] = EL_LAVA | EL_UPDATED;
                            s->meta[cidx] = rng_byte(s);
                            s->glow[cidx] = 255;
                        }
                    }
                }
                for (int k = 0; k < 8; k++) {
                    int vx = ((int)(rng_byte(s) & 127) - 64) * 10;
                    int vy = -220 - (int)(rng_byte(s) & 127) * 3;
                    spawn_ballistic(s, gx, gy - 1, vx, vy, (uint8_t)(18 + (rng_byte(s) & 15)), 0);
                }
                b->life = 0;
            }
        } else {
            /* Hot ember spark */
            if (hit == EL_POWDER) {
                detonate_powder(s, gx, gy);
                b->life = 0;
            } else if (hit == EL_WATER) {
                s->type[idx] = EL_STEAM | EL_UPDATED;
                s->meta[idx] = 35;
                b->life = 0;
            } else if (hit == EL_PLANT) {
                s->type[idx] = EL_FIRE | EL_UPDATED;
                s->meta[idx] = 32;
                b->life = 0;
            } else if (hit == EL_STONE || hit == EL_SAND) {
                b->vy_q8 = (int16_t)(-(b->vy_q8 >> 1));
                b->vx_q8 = (int16_t)((b->vx_q8 * 3) >> 2);
                if (b->life > 6) b->life -= 4;
            } else if (hit == EL_EMPTY && (rng_byte(s) & 3) == 0) {
                s->type[idx] = EL_EMBER | EL_UPDATED;
                s->meta[idx] = (uint8_t)(14 + (rng_byte(s) & 15));
            }
        }
    }
}

static void step_nozzles(SandState *s) {
    uint32_t t = s->sim_tick;

    /* Graceful sweeping golden sand nozzle */
    int sx = 80 + ((gfx_sin((int)(t * 2)) * 56) >> 12);
    if ((t & 1U) == 0 || (t % 29U) < 22U) {
        uint8_t strata = (uint8_t)((t * 3) & 255);
        for (int dx = -1; dx <= 1; dx++) {
            int x = clamp_i(sx + dx, 2, SW - 3);
            if ((s->type[3 * SW + x] & EL_MASK) == EL_EMPTY && (rng_byte(s) & 3) != 0) {
                put_cell(s, x, 3, EL_SAND, (uint8_t)(strata + (rng_byte(s) & 15)));
            }
        }
    }

    /* Counter-sweeping shimmering water fountain in periodic arcs */
    int wx = 80 + ((gfx_sin((int)(t * 3 + 96)) * 52) >> 12);
    if ((t % 40U) < 26U) {
        for (int dx = -1; dx <= 1; dx++) {
            int x = clamp_i(wx + dx, 2, SW - 3);
            if ((s->type[4 * SW + x] & EL_MASK) == EL_EMPTY) {
                put_cell(s, x, 4, EL_WATER, rng_byte(s));
            }
        }
    }

    /* Occasional organic seed or molten drop so ecosystem keeps evolving */
    if ((t % 67U) == 0) {
        int seed_x = 18 + (rng_byte(s) % (SW - 36));
        if ((s->type[3 * SW + seed_x] & EL_MASK) == EL_EMPTY) {
            put_cell(s, seed_x, 3, EL_SEED, rng_byte(s));
        }
    }
    if ((t % 140U) == 50U) {
        int lx = 68 + (rng_byte(s) % 24);
        put_cell(s, lx, 3, EL_LAVA, rng_byte(s));
        put_cell(s, lx + 1, 3, EL_LAVA, rng_byte(s));
    }

    /* Monsoon rainstorm overlay when triggered */
    if (s->monsoon_frames > 0) {
        s->monsoon_frames--;
        for (int k = 0; k < 10; k++) {
            int rx = 4 + (xorshift32(&s->rng) % (SW - 8));
            if ((s->type[2 * SW + rx] & EL_MASK) == EL_EMPTY) {
                put_cell(s, rx, 2, EL_WATER, rng_byte(s));
            }
        }
    }
}

static void step_grid(SandState *s) {
    s->sim_tick++;
    step_nozzles(s);
    step_ballistics(s);

    uint16_t fire_e = 0;
    uint16_t water_c = 0;
    static const int8_t dx8[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
    static const int8_t dy8[8] = {-1, -1, -1, 0, 0, 1, 1, 1};

    for (int y = SH - 1; y >= 0; y--) {
        int flip = (int)((y + s->sim_tick) & 1U);
        int x_start = flip ? (SW - 1) : 0;
        int x_end = flip ? -1 : SW;
        int x_step = flip ? -1 : 1;

        for (int x = x_start; x != x_end; x += x_step) {
            int idx = y * SW + x;
            uint8_t raw = s->type[idx];
            if (raw & EL_UPDATED) continue;
            uint8_t el = raw & EL_MASK;
            if (el == EL_EMPTY || el == EL_STONE) continue;

            uint8_t meta = s->meta[idx];
            int dir = (rng_byte(s) & 1) ? 1 : -1;

            /* Side edge drains at very bottom keep basin from overflowing forever */
            if (y >= SH - 2 && (x < 7 || x >= SW - 7) && el != EL_PLANT) {
                s->type[idx] = EL_EMPTY;
                continue;
            }

            if (el == EL_SAND || el == EL_POWDER || el == EL_SEED) {
                if (el == EL_POWDER) {
                    /* Check ignition from neighbors */
                    bool ignite = false;
                    for (int k = 0; k < 8; k++) {
                        int nx = x + dx8[k], ny = y + dy8[k];
                        if ((unsigned)nx >= SW || (unsigned)ny >= SH) continue;
                        uint8_t nel = s->type[ny * SW + nx] & EL_MASK;
                        if (nel == EL_FIRE || nel == EL_LAVA || nel == EL_EMBER) {
                            ignite = true;
                            break;
                        }
                    }
                    if (ignite) {
                        detonate_powder(s, x, y);
                        continue;
                    }
                }

                if (y + 1 < SH) {
                    int below = (y + 1) * SW + x;
                    uint8_t bel = s->type[below] & EL_MASK;
                    if (bel == EL_EMPTY || bel == EL_WATER || bel == EL_STEAM || bel == EL_FIRE) {
                        if (bel == EL_FIRE && el == EL_POWDER) {
                            detonate_powder(s, x, y);
                            continue;
                        }
                        if (bel == EL_STEAM || bel == EL_FIRE) s->type[below] = EL_EMPTY;
                        swap_cells(s, idx, below);
                        continue;
                    }
                    int nx1 = x + dir;
                    int nx2 = x - dir;
                    if ((unsigned)nx1 < SW) {
                        int d1 = (y + 1) * SW + nx1;
                        uint8_t d1el = s->type[d1] & EL_MASK;
                        if (d1el == EL_EMPTY || d1el == EL_WATER) {
                            swap_cells(s, idx, d1);
                            continue;
                        }
                    }
                    if ((unsigned)nx2 < SW) {
                        int d2 = (y + 1) * SW + nx2;
                        uint8_t d2el = s->type[d2] & EL_MASK;
                        if (d2el == EL_EMPTY || d2el == EL_WATER) {
                            swap_cells(s, idx, d2);
                            continue;
                        }
                    }
                }

                /* Seed sprouts once resting on stone/sand or near water */
                if (el == EL_SEED) {
                    if ((rng_byte(s) & 7) == 0) {
                        s->type[idx] = EL_PLANT | EL_UPDATED;
                        s->meta[idx] = (uint8_t)(48 + (rng_byte(s) & 63));
                    }
                }
            } else if (el == EL_WATER) {
                water_c++;
                if (y + 1 < SH) {
                    int below = (y + 1) * SW + x;
                    uint8_t bel = s->type[below] & EL_MASK;
                    if (bel == EL_EMPTY || bel == EL_STEAM) {
                        if (bel == EL_STEAM) s->type[below] = EL_EMPTY;
                        swap_cells(s, idx, below);
                        continue;
                    }
                    if (bel == EL_LAVA) {
                        /* Quench lava into basalt stone + steam + hot spark! */
                        s->type[below] = EL_STONE | EL_UPDATED;
                        s->meta[below] = (uint8_t)(30 + (rng_byte(s) & 45));
                        s->type[idx] = EL_STEAM | EL_UPDATED;
                        s->meta[idx] = (uint8_t)(34 + (rng_byte(s) & 31));
                        add_glow_disc(s, x, y, 4, 210);
                        if ((rng_byte(s) & 3) == 0) {
                            spawn_ballistic(s, x, y - 1, ((int)(rng_byte(s) & 63) - 32) * 5, -160, 14, 0);
                        }
                        continue;
                    }
                    int nx = x + dir;
                    if ((unsigned)nx < SW) {
                        int diag = (y + 1) * SW + nx;
                        if ((s->type[diag] & EL_MASK) == EL_EMPTY) {
                            swap_cells(s, idx, diag);
                            continue;
                        }
                    }
                    nx = x - dir;
                    if ((unsigned)nx < SW) {
                        int diag = (y + 1) * SW + nx;
                        if ((s->type[diag] & EL_MASK) == EL_EMPTY) {
                            swap_cells(s, idx, diag);
                            continue;
                        }
                    }
                }
                /* Horizontal dispersion up to 3 cells */
                int best_x = x;
                for (int step = 1; step <= 3; step++) {
                    int nx = x + dir * step;
                    if ((unsigned)nx >= SW) break;
                    uint8_t nel = s->type[y * SW + nx] & EL_MASK;
                    if (nel == EL_EMPTY) best_x = nx;
                    else break;
                }
                if (best_x == x) {
                    for (int step = 1; step <= 3; step++) {
                        int nx = x - dir * step;
                        if ((unsigned)nx >= SW) break;
                        uint8_t nel = s->type[y * SW + nx] & EL_MASK;
                        if (nel == EL_EMPTY) best_x = nx;
                        else break;
                    }
                }
                if (best_x != x) {
                    swap_cells(s, idx, y * SW + best_x);
                }
            } else if (el == EL_LAVA) {
                fire_e += 2;
                s->glow[idx] = 255;

                /* React with adjacent water/plant/powder */
                bool reacted = false;
                for (int k = 0; k < 8; k++) {
                    int nx = x + dx8[k], ny = y + dy8[k];
                    if ((unsigned)nx >= SW || (unsigned)ny >= SH) continue;
                    int nidx = ny * SW + nx;
                    uint8_t nel = s->type[nidx] & EL_MASK;
                    if (nel == EL_WATER) {
                        s->type[idx] = EL_STONE | EL_UPDATED;
                        s->meta[idx] = (uint8_t)(28 + (rng_byte(s) & 45));
                        s->type[nidx] = EL_STEAM | EL_UPDATED;
                        s->meta[nidx] = 40;
                        add_glow_disc(s, x, y, 4, 220);
                        reacted = true;
                        break;
                    } else if (nel == EL_PLANT) {
                        s->type[nidx] = EL_FIRE | EL_UPDATED;
                        s->meta[nidx] = 35;
                    } else if (nel == EL_POWDER) {
                        detonate_powder(s, nx, ny);
                    }
                }
                if (reacted) continue;

                /* Emit occasional flickering flame above */
                if (y > 0 && (s->type[(y - 1) * SW + x] & EL_MASK) == EL_EMPTY && (rng_byte(s) & 31) == 0) {
                    s->type[(y - 1) * SW + x] = EL_FIRE | EL_UPDATED;
                    s->meta[(y - 1) * SW + x] = (uint8_t)(12 + (rng_byte(s) & 15));
                }

                /* Viscous flow every 2nd tick */
                if (((s->sim_tick + x + y) & 1U) == 0) {
                    if (y + 1 < SH) {
                        int below = (y + 1) * SW + x;
                        uint8_t bel = s->type[below] & EL_MASK;
                        if (bel == EL_EMPTY || bel == EL_FIRE || bel == EL_STEAM) {
                            if (bel != EL_EMPTY) s->type[below] = EL_EMPTY;
                            swap_cells(s, idx, below);
                            continue;
                        }
                        int nx = x + dir;
                        if ((unsigned)nx < SW && (s->type[(y + 1) * SW + nx] & EL_MASK) == EL_EMPTY) {
                            swap_cells(s, idx, (y + 1) * SW + nx);
                            continue;
                        }
                    }
                    int nx = x + dir;
                    if ((unsigned)nx < SW && (s->type[y * SW + nx] & EL_MASK) == EL_EMPTY) {
                        swap_cells(s, idx, y * SW + nx);
                    }
                }
            } else if (el == EL_FIRE) {
                fire_e += 2;
                if (meta <= 1) {
                    if ((rng_byte(s) & 3) == 0) {
                        s->type[idx] = EL_STEAM | EL_UPDATED;
                        s->meta[idx] = 20;
                    } else {
                        s->type[idx] = EL_EMPTY;
                    }
                    continue;
                }
                s->meta[idx] = (uint8_t)(meta - 1);
                s->glow[idx] = (uint8_t)(160 + (meta > 24 ? 95 : meta * 3));

                /* Ignite neighbors */
                for (int k = 0; k < 8; k++) {
                    int nx = x + dx8[k], ny = y + dy8[k];
                    if ((unsigned)nx >= SW || (unsigned)ny >= SH) continue;
                    int nidx = ny * SW + nx;
                    uint8_t nel = s->type[nidx] & EL_MASK;
                    if (nel == EL_PLANT && (rng_byte(s) & 7) == 0) {
                        s->type[nidx] = EL_FIRE | EL_UPDATED;
                        s->meta[nidx] = 30;
                    } else if (nel == EL_WATER && (rng_byte(s) & 3) == 0) {
                        s->type[nidx] = EL_STEAM | EL_UPDATED;
                        s->meta[nidx] = 28;
                        s->type[idx] = EL_EMPTY;
                        goto next_cell;
                    } else if (nel == EL_POWDER) {
                        detonate_powder(s, nx, ny);
                    }
                }

                if (y > 0) {
                    int drift = (int)(rng_byte(s) % 3) - 1;
                    int nx = clamp_i(x + drift, 0, SW - 1);
                    int above = (y - 1) * SW + nx;
                    if ((s->type[above] & EL_MASK) == EL_EMPTY) {
                        swap_cells(s, idx, above);
                    }
                }
            } else if (el == EL_EMBER) {
                fire_e++;
                if (meta <= 1) {
                    s->type[idx] = EL_EMPTY;
                    continue;
                }
                s->meta[idx] = (uint8_t)(meta - 1);
                s->glow[idx] = 240;
                if (y > 0 && (rng_byte(s) & 1)) {
                    int nx = clamp_i(x + ((rng_byte(s) & 1) ? 1 : -1), 0, SW - 1);
                    int above = (y - 1) * SW + nx;
                    if ((s->type[above] & EL_MASK) == EL_EMPTY) {
                        swap_cells(s, idx, above);
                    }
                }
            } else if (el == EL_STEAM) {
                if (meta <= 1) {
                    if (y < 14 && (rng_byte(s) & 3) == 0) {
                        s->type[idx] = EL_WATER | EL_UPDATED;
                        s->meta[idx] = rng_byte(s);
                    } else {
                        s->type[idx] = EL_EMPTY;
                    }
                    continue;
                }
                if ((rng_byte(s) & 1) == 0) s->meta[idx] = (uint8_t)(meta - 1);
                if (y > 1) {
                    int drift = (int)(rng_byte(s) % 3) - 1;
                    int nx = clamp_i(x + drift, 0, SW - 1);
                    int above = (y - 1) * SW + nx;
                    uint8_t ael = s->type[above] & EL_MASK;
                    if (ael == EL_EMPTY) {
                        swap_cells(s, idx, above);
                    } else if (ael == EL_WATER) {
                        swap_cells(s, idx, above);
                    }
                } else {
                    s->type[idx] = EL_EMPTY;
                }
            } else if (el == EL_PLANT) {
                /* Absorb adjacent water to grow lush vines & sprout blossoms! */
                if ((rng_byte(s) & 3) == 0) {
                    for (int k = 0; k < 8; k++) {
                        int nx = x + dx8[k], ny = y + dy8[k];
                        if ((unsigned)nx >= SW || (unsigned)ny >= SH) continue;
                        int nidx = ny * SW + nx;
                        if ((s->type[nidx] & EL_MASK) == EL_WATER) {
                            /* Turn water or adjacent empty sky into vine growth */
                            int gy = y - 1;
                            int gx = clamp_i(x + ((int)(rng_byte(s) % 3) - 1), 1, SW - 2);
                            if (gy >= 6 && (s->type[gy * SW + gx] & EL_MASK) == EL_EMPTY) {
                                uint8_t new_m = ((rng_byte(s) & 7) == 0)
                                    ? (uint8_t)(165 + (rng_byte(s) % 90))
                                    : (uint8_t)(30 + (rng_byte(s) & 110));
                                s->type[gy * SW + gx] = EL_PLANT | EL_UPDATED;
                                s->meta[gy * SW + gx] = new_m;
                            }
                            if ((rng_byte(s) & 1) == 0) {
                                s->type[nidx] = EL_PLANT | EL_UPDATED;
                                s->meta[nidx] = (uint8_t)(20 + (rng_byte(s) & 95));
                            }
                            break;
                        }
                    }
                }
            }

            next_cell:;
        }
    }

    clear_updated_flags(s);

    /* Fast glow diffusion + cooling (skips 0x00000000 32-bit chunks) */
    for (int y = 1; y < SH - 1; y++) {
        uint8_t *row = s->glow + y * SW;
        for (int x = 1; x < SW - 1; x++) {
            if ((x & 3) == 0 && x + 4 < SW - 1) {
                if (*(const uint32_t *)(row + x) == 0 &&
                    *(const uint32_t *)(row + x - SW) == 0 &&
                    *(const uint32_t *)(row + x + SW) == 0) {
                    x += 3;
                    continue;
                }
            }
            int i = y * SW + x;
            int sum = row[x] * 4 + row[x - 1] + row[x + 1] + s->glow[i - SW] + s->glow[i + SW];
            int nv = (sum >> 3) - 7;
            row[x] = (uint8_t)(nv > 0 ? nv : 0);
        }
    }

    s->fire_energy = fire_e;
    s->water_count = water_c;
}

static void draw_soft_glow(uint16_t *fb, int cx, int cy, int rad, uint16_t col, uint8_t intensity) {
    int y0 = clamp_i(cy - rad, 0, SCREEN_H - 1);
    int y1 = clamp_i(cy + rad, 0, SCREEN_H - 1);
    int x0 = clamp_i(cx - rad, 0, SCREEN_W - 1);
    int x1 = clamp_i(cx + rad, 0, SCREEN_W - 1);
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

static void render_sand(SandState *s, uint16_t *fb) {
    uint32_t tick = s->sim_tick;

    for (int y = 0; y < SH; y++) {
        /* Smooth nocturnal cavern gradient for empty cells */
        uint8_t bg_r = (uint8_t)(5 + (y * 6) / SH);
        uint8_t bg_g = (uint8_t)(7 + (y * 9) / SH);
        uint8_t bg_b = (uint8_t)(16 + (y * 14) / SH);
        uint16_t bg_col = rgb565(bg_r, bg_g, bg_b);

        uint32_t *fb0 = (uint32_t *)(fb + (y * 2) * SCREEN_W);
        uint32_t *fb1 = (uint32_t *)(fb + (y * 2 + 1) * SCREEN_W);
        int row_off = y * SW;

        for (int x = 0; x < SW; x++) {
            int idx = row_off + x;
            uint8_t el = s->type[idx] & EL_MASK;
            uint8_t meta = s->meta[idx];
            uint8_t g = s->glow[idx];
            uint16_t c_top = bg_col;
            uint16_t c_bot = bg_col;

            switch (el) {
                case EL_EMPTY:
                    break;
                case EL_STONE: {
                    int strata = ((y * 3 + (x >> 1)) & 15) < 4 ? 14 : 0;
                    int v = 42 + (meta & 31) + strata;
                    c_top = rgb565((uint8_t)v, (uint8_t)(v + 6), (uint8_t)(v + 16));
                    if (y > 0 && (s->type[idx - SW] & EL_MASK) != EL_STONE) {
                        /* Crisp mineral rim highlight on top of stone ledges */
                        c_top = rgb565((uint8_t)(v + 38), (uint8_t)(v + 42), (uint8_t)(v + 56));
                    }
                    c_bot = dim565(c_top, 224);
                    break;
                }
                case EL_SAND: {
                    /* Stratified golden-amber-coral palette */
                    int band = (gfx_sin(meta) >> 8) + 16; /* 0..32 */
                    int r = 215 + (band > 16 ? 35 : band);
                    int gr = 140 + band * 2;
                    int b = 48 + (band > 20 ? 32 : 0);
                    c_top = rgb565_clamp(r, gr, b);
                    c_bot = dim565(c_top, 232);
                    break;
                }
                case EL_WATER: {
                    int shimmer = ((x * 7 + y * 13 + (int)tick * 3) & 31);
                    bool surf = (y > 0 && (s->type[idx - SW] & EL_MASK) == EL_EMPTY);
                    if (surf) {
                        c_top = rgb565(175, 245, 255);
                        c_bot = rgb565(40, 175, 240);
                    } else {
                        int b_boost = shimmer < 6 ? 45 : 0;
                        c_top = rgb565_clamp(18 + b_boost, 115 + b_boost, 215 + (meta & 31));
                        c_bot = rgb565_clamp(12, 95 + (meta & 31), 195 + (meta & 31));
                    }
                    break;
                }
                case EL_FIRE: {
                    uint8_t p_idx = (uint8_t)clamp_i(130 + meta * 3 + (rng_byte(s) & 15), 110, 255);
                    c_top = g_pal_inferno[p_idx];
                    c_bot = g_pal_inferno[p_idx > 20 ? p_idx - 20 : p_idx];
                    break;
                }
                case EL_STEAM: {
                    c_top = blend565(bg_col, rgb565(180, 220, 240), (uint8_t)clamp_i(meta * 3 + 45, 30, 190));
                    c_bot = c_top;
                    break;
                }
                case EL_LAVA: {
                    uint8_t pulse = (uint8_t)(155 + ((gfx_sin((int)(meta * 3 + tick * 6)) >> 6)));
                    c_top = g_pal_inferno[clamp_i(pulse + 20, 130, 255)];
                    c_bot = g_pal_inferno[clamp_i(pulse - 15, 110, 240)];
                    break;
                }
                case EL_PLANT: {
                    if (meta >= 160) {
                        /* Tiny colorful blossoms */
                        uint8_t bh = (uint8_t)((meta - 160) * 3);
                        c_top = hsv565(bh < 80 ? (uint8_t)(210 + bh) : (uint8_t)(bh - 40), 210, 255);
                        c_bot = rgb565(40, 175, 85);
                    } else {
                        int gr = 125 + (meta & 95);
                        c_top = rgb565((uint8_t)(24 + (meta & 31)), (uint8_t)gr, (uint8_t)(48 + (meta & 31)));
                        c_bot = dim565(c_top, 220);
                    }
                    break;
                }
                case EL_POWDER: {
                    int glint = ((meta + x + y) & 15) == 0 ? 45 : 0;
                    c_top = rgb565((uint8_t)(82 + glint), (uint8_t)(54 + glint), (uint8_t)(98 + glint));
                    c_bot = dim565(c_top, 215);
                    break;
                }
                case EL_EMBER: {
                    c_top = rgb565(255, 240, 150);
                    c_bot = rgb565(255, 150, 40);
                    break;
                }
                case EL_SEED: {
                    c_top = rgb565(190, 255, 95);
                    c_bot = rgb565(120, 210, 55);
                    break;
                }
            }

            if (g > 6) {
                uint16_t warm = dim565(rgb565(255, 115, 24), g);
                c_top = add565(c_top, warm);
                c_bot = add565(c_bot, warm);
            }

            uint32_t pair_top = (uint32_t)c_top | ((uint32_t)c_top << 16);
            uint32_t pair_bot = (uint32_t)c_bot | ((uint32_t)c_bot << 16);
            fb0[x] = pair_top;
            fb1[x] = pair_bot;
        }
    }

    /* Render blazing meteors & airborne ballistic sparks at full 320x172 */
    for (int i = 0; i < MAX_BALLISTIC; i++) {
        Ballistic *b = &s->ball[i];
        if (b->life == 0) continue;
        int sx = (b->x_q8 * 2) >> 8;
        int sy = (b->y_q8 * 2) >> 8;
        if (b->kind == 1) {
            draw_soft_glow(fb, sx, sy, 14, rgb565(255, 130, 30), 220);
            gfx_fill_circle(fb, sx, sy, 3, rgb565(255, 240, 170));
        } else {
            gfx_pixel_add(fb, sx, sy, rgb565(255, 235, 140));
            gfx_pixel_add(fb, sx + 1, sy, rgb565(255, 135, 35));
            gfx_pixel_add(fb, sx, sy + 1, rgb565(255, 135, 35));
        }
    }
}

static void trigger_event(SandState *s, uint8_t ev) {
    switch (ev) {
        case 0:
            /* METEOR STRIKE */
            if (rng_byte(s) & 1) {
                spawn_ballistic(s, 14 + (rng_byte(s) & 31), 2, 230, 140, 90, 1);
            } else {
                spawn_ballistic(s, SW - 14 - (rng_byte(s) & 31), 2, -230, 140, 90, 1);
            }
            set_toast(s, "METEOR STRIKE", rgb565(255, 130, 40));
            break;
        case 1:
            /* VOLCANO ERUPT */
            s->shake_frames = 9;
            s->led_flash = 230;
            for (int k = 0; k < 14; k++) {
                int vx = ((int)(rng_byte(s) & 127) - 64) * 5;
                int vy = -340 - (int)(rng_byte(s) & 127) * 3;
                spawn_ballistic(s, 76 + (rng_byte(s) & 7), SH - 10, vx, vy, 26, 0);
            }
            for (int x = 72; x <= 88; x++) {
                put_cell(s, x, SH - 9, EL_LAVA, rng_byte(s));
                put_cell(s, x, SH - 10, EL_FIRE, 38);
            }
            add_glow_disc(s, 80, SH - 10, 14, 255);
            set_toast(s, "VOLCANO ERUPT", rgb565(255, 85, 30));
            break;
        case 2:
            /* MONSOON RAIN */
            s->monsoon_frames = 55;
            set_toast(s, "MONSOON RAIN", rgb565(75, 220, 255));
            break;
        case 3:
            /* VINE BLOOM */
            for (int k = 0; k < 20; k++) {
                int sx = 12 + (rng_byte(s) % (SW - 24));
                put_cell(s, sx, 4 + (k & 3), EL_SEED, rng_byte(s));
            }
            for (int i = 0; i < NCELLS; i++) {
                if ((s->type[i] & EL_MASK) == EL_PLANT && i >= SW &&
                    (s->type[i - SW] & EL_MASK) == EL_EMPTY && (rng_byte(s) & 3) == 0) {
                    s->meta[i] = (uint8_t)(165 + (rng_byte(s) % 85));
                }
            }
            set_toast(s, "VINE BLOOM", rgb565(110, 255, 130));
            break;
        case 4:
            /* POWDER BLAST */
            for (int bx = 40; bx <= 120; bx += 40) {
                for (int dy = -2; dy <= 2; dy++) {
                    for (int dx = -3; dx <= 3; dx++) {
                        put_cell(s, bx + dx, 14 + dy, EL_POWDER, rng_byte(s));
                    }
                }
                spawn_ballistic(s, bx, 6, 0, 220, 25, 0);
            }
            set_toast(s, "POWDER BLAST", rgb565(240, 120, 255));
            break;
        default:
            /* NEW TERRAIN */
            s->terrain_style = (uint8_t)((s->terrain_style + 1) % 3);
            build_terrain(s, s->terrain_style);
            for (int i = 0; i < 24; i++) step_grid(s);
            set_toast(s, "NEW TERRAIN", rgb565(255, 195, 70));
            break;
    }
}

static void sand_init(void *arena) {
    SandState *s = (SandState *)arena;
    memset(s, 0, sizeof(*s));
    s->rng = 0xCAFEBABEU;
    s->terrain_style = 0;
    s->event_idx = 0;

    build_terrain(s, 0);
    for (int i = 0; i < 64; i++) {
        step_grid(s);
    }
    /* Ensure lush blossom tips on starter vines */
    for (int i = SW; i < NCELLS; i++) {
        if ((s->type[i] & EL_MASK) == EL_PLANT && (s->type[i - SW] & EL_MASK) == EL_EMPTY && (rng_byte(s) & 1)) {
            s->meta[i] = (uint8_t)(165 + (rng_byte(s) % 85));
        }
    }
    set_toast(s, "ELEMENTAL LAB", rgb565(255, 175, 45));
}

static AppResult sand_tick(void *arena, uint16_t *fb, const AppInput *in) {
    SandState *s = (SandState *)arena;

    if (in->tap) {
        trigger_event(s, s->event_idx);
        s->event_idx = (uint8_t)((s->event_idx + 1) % 6);
    }
    if (in->double_tap) {
        s->terrain_style = (uint8_t)((s->terrain_style + 1) % 3);
        build_terrain(s, s->terrain_style);
        for (int i = 0; i < 24; i++) step_grid(s);
        spawn_ballistic(s, 28, 2, 210, 130, 80, 1);
        set_toast(s, "NEW CAVERN", rgb565(255, 175, 45));
    }

    /* Gentle fountain intensification while holding before menu threshold */
    if (in->down && in->hold_ms > 120 && in->hold_ms < 550) {
        int x = 80 + ((gfx_sin((int)(s->sim_tick * 5)) * 45) >> 12);
        put_cell(s, x, 3, EL_WATER, rng_byte(s));
        put_cell(s, x + 2, 3, EL_SAND, (uint8_t)(s->sim_tick * 4));
    }

    step_grid(s);

    if (s->shake_frames > 0) {
        s->shake_frames--;
        int ox = ((int)(rng_byte(s) % 5) - 2);
        int oy = ((int)(rng_byte(s) % 5) - 2);
        gfx_set_offset(ox, oy);
    } else {
        gfx_set_offset(0, 0);
    }

    render_sand(s, fb);
    gfx_set_offset(0, 0);

    if (s->toast_ms > 0) {
        uint8_t alpha = (s->toast_ms > 700) ? 255 : (uint8_t)((s->toast_ms * 255U) / 700U);
        gfx_draw_toast(fb, s->toast_msg, s->toast_col, alpha);
        s->toast_ms = (s->toast_ms > in->dt_ms) ? (s->toast_ms - in->dt_ms) : 0;
    }

    /* Sync WS2812 LED to magma/monsoon energy */
    if (s->led_flash > 10) {
        board_led_set(255, s->led_flash, 70);
        s->led_flash = (uint8_t)(s->led_flash - 12);
    } else if (s->monsoon_frames > 0) {
        board_led_set(40, 190, 255);
    } else {
        uint8_t f = (uint8_t)clamp_i(s->fire_energy / 3, 25, 220);
        uint8_t w = (uint8_t)clamp_i(s->water_count / 6, 30, 180);
        board_led_set((uint8_t)(120 + (f >> 1)), (uint8_t)(95 + (w >> 2)), (uint8_t)(25 + (w >> 1)));
    }

    return APP_RES_CONTINUE;
}

static void sand_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > SCREEN_W ? SCREEN_W : rx + rw;
    int y1 = ry + rh > SCREEN_H ? SCREEN_H : ry + rh;
    if (x0 >= x1 || y0 >= y1 || rw <= 4 || rh <= 4) return;

    int phase = (int)(t_ms / 18U);
    int stream_x = (rw * 32) / 100 + ((gfx_sin(phase * 3) * (rw / 7)) >> 12);
    int water_x = (rw * 68) / 100 + ((gfx_sin(phase * 4 + 90) * (rw / 8)) >> 12);

    for (int py = y0; py < y1; py++) {
        int ly = py - ry;
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = x0; px < x1; px++) {
            int lx = px - rx;
            /* Keep outer 2px corners clean for rounded preview frame */
            if ((lx < 2 && ly < 2 && lx + ly < 2) ||
                (lx >= rw - 2 && ly < 2 && (rw - 1 - lx) + ly < 2) ||
                (lx < 2 && ly >= rh - 2 && lx + (rh - 1 - ly) < 2) ||
                (lx >= rw - 2 && ly >= rh - 2 && (rw - 1 - lx) + (rh - 1 - ly) < 2)) {
                continue;
            }

            uint16_t col = rgb565((uint8_t)(6 + (ly * 6) / rh), (uint8_t)(8 + (ly * 9) / rh), (uint8_t)(17 + (ly * 14) / rh));

            /* Curved basalt stone ledge */
            int ledge_y = (rh * 58) / 100 + ((gfx_sin((lx * 140) / rw) * (rh / 8)) >> 12);
            int bot_y = rh - 6;
            if ((ly >= ledge_y && ly < ledge_y + 4 && lx > rw / 8 && lx < (rw * 7) / 8) || ly >= bot_y) {
                col = (ly == ledge_y || ly == bot_y) ? rgb565(105, 118, 140) : rgb565(56, 64, 82);
            } else {
                /* Falling golden sand stream + mound */
                int mound_h = 10 - abs(lx - (rw * 34) / 100) / 2;
                if (mound_h > 0 && ly < ledge_y && ly >= ledge_y - mound_h) {
                    col = ((ly + lx) & 2) ? rgb565(250, 195, 70) : rgb565(225, 155, 50);
                } else if (abs(lx - stream_x) <= 1 && ly > 4 && ly < ledge_y) {
                    col = ((ly - phase) & 2) ? rgb565(255, 205, 80) : rgb565(235, 165, 50);
                }

                /* Lush mini vine sprout on left ledge edge */
                int vine_x = (rw * 21) / 100;
                if (abs(lx - vine_x) <= 2 && ly < ledge_y && ly >= ledge_y - 9) {
                    col = (ly <= ledge_y - 7 && abs(lx - vine_x) <= 1) ? rgb565(255, 110, 195) : rgb565(45, 205, 95);
                }

                /* Falling water stream + shimmering pool at bottom */
                if (ly >= bot_y - 6 && ly < bot_y && lx > (rw * 46) / 100 && lx < (rw * 88) / 100) {
                    col = (ly == bot_y - 6) ? rgb565(175, 245, 255) : rgb565(30, 155, 235);
                } else if (abs(lx - water_x) <= 1 && ly > 4 && ly < bot_y - 5) {
                    col = ((ly - phase * 2) & 2) ? rgb565(120, 235, 255) : rgb565(45, 175, 245);
                }

                /* Warm glowing lava pocket + rising embers on lower-left */
                if (ly >= bot_y - 4 && ly < bot_y && lx >= (rw * 12) / 100 && lx <= (rw * 38) / 100) {
                    int pulse = 175 + (gfx_sin(phase * 6 + lx * 5) >> 6);
                    col = g_pal_inferno[clamp_i(pulse, 145, 250)];
                } else if (lx >= (rw * 14) / 100 && lx <= (rw * 36) / 100 && ly < bot_y - 4 && ly > bot_y - 16) {
                    if (((lx * 7 + ly * 3 + phase) & 31) == 0) col = rgb565(255, 195, 70);
                }
            }

            row[px] = col;
        }
    }
}

const AppDesc g_app_sand = {
    .id = 5,
    .name = "FALLING SAND",
    .tagline = "ELEMENTAL LAB",
    .is_game = false,
    .accent = 0xFD65, /* rgb565(255, 175, 45) */
    .led_r = 255,
    .led_g = 155,
    .led_b = 30,
    .init = sand_init,
    .tick = sand_tick,
    .draw_preview = sand_preview,
};
