#include "app.h"
#include "board.h"
#include "esp_attr.h"
#include "gfx.h"

#include <stdio.h>
#include <string.h>

#define FLAP_GAME_ID    1
#define GROUND_Y        156
#define BIRD_X          76
#define PIPE_COUNT      4
#define PIPE_W          24
#define PIPE_SPACE      118
#define MAX_PARTICLES   56
#define MAX_RINGS       6
#define MAX_POPUPS      6
#define TRAIL_LEN       12
#define STAR_COUNT      32
#define BLDG_FAR_N      12
#define BLDG_MID_N      12
#define BLDG_NEAR_N     10

/* Q12 fixed-point helpers: 4096 == 1 px; PX_S(v) converts px/sec to Q12 per 1024ms */
#define Q12_ONE         4096
#define PX_S(v)         ((int32_t)((v) * 4194))

typedef struct {
    int32_t x_q12;
    int16_t gap_y;
    int16_t base_gap_y;
    uint8_t gap_h;
    bool    scored;
    bool    magenta;
    uint8_t phase;
} PipeGate;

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
    uint8_t speed;
} Star;

typedef struct {
    uint8_t w;
    uint8_t h;
    uint8_t spire;
    uint8_t win_seed;
    uint8_t accent_idx;
} Bldg;

typedef struct {
    uint32_t rng;
    uint32_t time_ms;
    uint32_t scroll_q12;

    /* Bird physics */
    int32_t bird_y_q12;
    int32_t bird_vy_q12;
    uint16_t flap_anim_ms;
    int32_t trail_wx[TRAIL_LEN];
    int16_t trail_y[TRAIL_LEN];
    uint8_t trail_head;
    uint8_t trail_count;

    /* Gates */
    PipeGate pipes[PIPE_COUNT];
    int32_t speed_q12;

    /* Scoring & state */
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

    /* Background & FX */
    Star       stars[STAR_COUNT];
    Bldg       far_b[BLDG_FAR_N];
    Bldg       mid_b[BLDG_MID_N];
    Bldg       near_b[BLDG_NEAR_N];
    Particle   parts[MAX_PARTICLES];
    ShockRing  rings[MAX_RINGS];
    ScorePopup popups[MAX_POPUPS];
} FlapState;

_Static_assert(sizeof(FlapState) <= APP_ARENA_SIZE, "FlapState exceeds 64KB arena");

/* 18x13 Cyber Bird pixel sprite: 3 animation frames (wings up, mid, down) */
static const uint8_t s_bird_frames[3][13][18] = {
    /* Frame 0: Wing UP */
    {
        {0,0,0,0,0,0,1,1,1,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,1,5,4,3,1,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,1,3,4,3,1,1,1,1,0,0,0,0,0},
        {0,1,1,0,0,0,1,3,3,2,3,4,3,1,0,0,0,0},
        {1,5,5,1,0,1,2,3,3,3,3,1,6,4,1,0,0,0},
        {1,5,3,2,1,2,2,3,3,3,1,6,6,1,1,1,0,0},
        {0,1,3,3,2,2,2,2,3,3,1,6,1,7,6,6,1,0},
        {0,1,5,2,2,2,2,2,2,3,2,1,7,7,7,1,0,0},
        {0,0,1,1,2,2,3,3,3,3,2,2,1,1,1,0,0,0},
        {0,0,0,0,1,2,3,4,4,3,2,1,0,0,0,0,0,0},
        {0,0,0,0,0,1,1,3,3,1,1,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,1,1,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    },
    /* Frame 1: Wing MID */
    {
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,1,1,1,1,1,1,0,0,0,0,0},
        {0,1,1,0,0,0,1,2,3,3,3,4,3,1,0,0,0,0},
        {1,5,5,1,0,1,2,3,3,3,3,1,6,4,1,0,0,0},
        {1,5,3,2,1,1,1,1,1,3,1,6,6,1,1,1,0,0},
        {0,1,3,3,2,5,4,3,3,1,1,6,1,7,6,6,1,0},
        {0,1,5,2,1,3,3,2,1,3,2,1,7,7,7,1,0,0},
        {0,0,1,1,2,1,1,1,3,3,2,2,1,1,1,0,0,0},
        {0,0,0,0,1,2,3,4,4,3,2,1,0,0,0,0,0,0},
        {0,0,0,0,0,1,1,3,3,1,1,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,1,1,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    },
    /* Frame 2: Wing DOWN */
    {
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,1,1,1,1,1,1,0,0,0,0,0},
        {0,1,1,0,0,0,1,2,3,3,3,4,3,1,0,0,0,0},
        {1,5,5,1,0,1,2,3,3,3,3,1,6,4,1,0,0,0},
        {1,5,3,2,1,2,2,3,3,3,1,6,6,1,1,1,0,0},
        {0,1,3,3,2,2,1,1,1,3,1,6,1,7,6,6,1,0},
        {0,1,5,2,2,1,4,3,3,1,2,1,7,7,7,1,0,0},
        {0,0,1,1,2,1,3,3,2,1,2,2,1,1,1,0,0,0},
        {0,0,0,0,1,1,5,3,2,1,2,1,0,0,0,0,0,0},
        {0,0,0,0,0,1,5,3,1,1,1,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,1,1,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    },
};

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
    *state = x ? x : 0x6D2B79F5U;
    return *state;
}

static void spawn_particle(FlapState *s, int32_t x_q12, int32_t y_q12,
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

static void spawn_ring(FlapState *s, int16_t x, int16_t y, uint16_t max_ms, uint16_t color) {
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

static void spawn_popup(FlapState *s, int32_t x_q12, int32_t y_q12, int8_t val, uint16_t color) {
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

static uint8_t calc_gap_h(uint32_t score) {
    int g = 64 - (int)(score / 3U);
    if (g < 48) g = 48;
    return (uint8_t)g;
}

static int32_t calc_speed(uint32_t score) {
    int spd = 88 + (int)(score * 2U);
    if (spd > 136) spd = 136;
    return PX_S(spd);
}

static void flap_init(void *arena) {
    FlapState *s = (FlapState *)arena;
    memset(s, 0, sizeof(*s));

    s->rng = 0xCAFE5179U;
    s->best = board_highscore_get(FLAP_GAME_ID);
    s->bird_y_q12 = 80 * Q12_ONE;
    s->bird_vy_q12 = -PX_S(75);
    s->speed_q12 = calc_speed(0);
    s->trail_head = 0;
    s->trail_count = 0;

    for (int i = 0; i < STAR_COUNT; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->stars[i].x = (int16_t)(r % SCREEN_W);
        s->stars[i].y = (int16_t)(6 + ((r >> 10) % 94));
        s->stars[i].phase = (uint8_t)(r >> 18);
        s->stars[i].speed = (uint8_t)(1 + ((r >> 26) & 3));
    }

    for (int i = 0; i < BLDG_FAR_N; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->far_b[i].w = (uint8_t)(22 + (r % 12));
        s->far_b[i].h = (uint8_t)(38 + ((r >> 8) % 44));
        s->far_b[i].spire = (uint8_t)(((r >> 16) % 3 == 0) ? (8 + ((r >> 20) % 12)) : 0);
    }
    for (int i = 0; i < BLDG_MID_N; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->mid_b[i].w = (uint8_t)(22 + (r % 14));
        s->mid_b[i].h = (uint8_t)(28 + ((r >> 8) % 34));
        s->mid_b[i].win_seed = (uint8_t)(r >> 16);
        s->mid_b[i].accent_idx = (uint8_t)((r >> 24) & 3);
    }
    for (int i = 0; i < BLDG_NEAR_N; i++) {
        uint32_t r = xorshift32(&s->rng);
        s->near_b[i].w = (uint8_t)(26 + (r % 16));
        s->near_b[i].h = (uint8_t)(16 + ((r >> 8) % 28));
        s->near_b[i].win_seed = (uint8_t)(r >> 16);
        s->near_b[i].accent_idx = (uint8_t)((r >> 24) & 3);
    }

    static const int16_t init_gaps[PIPE_COUNT] = {82, 68, 96, 74};
    for (int i = 0; i < PIPE_COUNT; i++) {
        s->pipes[i].x_q12 = (166 + i * PIPE_SPACE) * Q12_ONE;
        s->pipes[i].gap_y = init_gaps[i];
        s->pipes[i].base_gap_y = init_gaps[i];
        s->pipes[i].gap_h = 64;
        s->pipes[i].scored = false;
        s->pipes[i].magenta = (i == 2);
        s->pipes[i].phase = (uint8_t)(i * 64);
    }

    board_led_set(0, 200, 255);
}

static void trigger_death(FlapState *s, const AppInput *in) {
    if (s->dead) return;
    s->dead = true;
    s->death_ms = 0;
    s->hitstop_ms = 100;
    s->shake_ms = 280;
    s->shake_mag = 6;
    s->wait_release_on_death = in->down;

    if (s->score > s->best) {
        s->best = s->score;
        s->is_new_best = true;
        board_highscore_set(FLAP_GAME_ID, s->best);
    }

    int32_t by = s->bird_y_q12;
    spawn_ring(s, BIRD_X, (int16_t)(by >> 12), 420, rgb565(255, 70, 120));
    spawn_ring(s, BIRD_X, (int16_t)(by >> 12), 280, rgb565(0, 245, 255));
    for (int i = 0; i < 24; i++) {
        uint8_t ang = (uint8_t)(i * 11 + (xorshift32(&s->rng) & 7));
        int32_t spd = 55 + (int32_t)(xorshift32(&s->rng) % 130);
        int32_t vx = mul_q12(gfx_cos(ang), PX_S(spd));
        int32_t vy = mul_q12(gfx_sin(ang), PX_S(spd));
        uint16_t col = (i & 1) ? rgb565(255, 75, 195) : rgb565(45, 245, 255);
        if ((i % 4) == 0) col = rgb565(255, 230, 90);
        spawn_particle(s, BIRD_X * Q12_ONE, by, vx, vy, 380 + (i % 4) * 90, col, (i & 3) ? 2 : 3);
    }
    board_led_set(255, 25, 25);
}

static void draw_crescent_moon(uint16_t *fb, int cx, int cy) {
    soft_glow_disc(fb, cx, cy, 18, rgb565(75, 165, 255), 75);
    uint16_t bright = rgb565(225, 246, 255);
    uint16_t rim = rgb565(135, 210, 255);
    for (int dy = -12; dy <= 12; dy++) {
        for (int dx = -12; dx <= 12; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= 132) {
                int cut = (dx - 5) * (dx - 5) + (dy + 3) * (dy + 3);
                if (cut > 98) {
                    uint16_t c = (d2 > 105 || cut < 120) ? rim : bright;
                    gfx_pixel(fb, cx + dx, cy + dy, c);
                }
            }
        }
    }
}

static void IRAM_ATTR draw_skyline_layer(uint16_t *fb, const Bldg *b, int count, int32_t scroll_px,
                               int base_y, uint16_t fill_col, uint16_t rim_col,
                               bool draw_windows, uint32_t t_ms) {
    int period = 0;
    for (int i = 0; i < count; i++) period += b[i].w + 3;
    int off = (int)(scroll_px % period);
    if (off < 0) off += period;

    int x = -off;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < count; i++) {
            int bw = b[i].w;
            int bh = b[i].h;
            int bx = x;
            int by = base_y - bh;
            x += bw + 3;
            if (bx + bw < -8 || bx >= SCREEN_W + 8) continue;

            gfx_fill_rect(fb, bx, by, bw, bh, fill_col);
            gfx_hline(fb, bx, by, bw, rim_col);
            if (b[i].spire > 0) {
                gfx_vline(fb, bx + bw / 2, by - b[i].spire, b[i].spire, rim_col);
                if (((t_ms >> 8) + (uint32_t)i) & 1U) {
                    gfx_pixel_add(fb, bx + bw / 2, by - b[i].spire - 1, rgb565(255, 65, 195));
                }
            }
            if (draw_windows) {
                uint16_t wc1 = (b[i].accent_idx & 1) ? rgb565(0, 155, 210) : rgb565(180, 65, 200);
                uint16_t wc2 = rgb565(25, 95, 145);
                for (int wy = by + 4; wy < base_y - 4; wy += 5) {
                    for (int wx = bx + 3; wx < bx + bw - 3; wx += 4) {
                        uint8_t h = (uint8_t)(b[i].win_seed ^ (wx * 13 + wy * 7));
                        if ((h & 3) != 0) {
                            gfx_fill_rect(fb, wx, wy, 2, 2, (h & 8) ? wc1 : wc2);
                        }
                    }
                }
            }
        }
    }
}

static void IRAM_ATTR draw_laser_gate(uint16_t *fb, const PipeGate *g, uint32_t t_ms) {
    int gx = (g->x_q12 + 2048) >> 12;
    if (gx + PIPE_W + 4 < -8 || gx - 4 >= SCREEN_W + 8) return;

    int gap_top = g->gap_y - (g->gap_h / 2);
    int gap_bot = g->gap_y + (g->gap_h / 2);

    uint16_t neon = g->magenta ? rgb565(255, 60, 210) : rgb565(0, 235, 255);
    uint16_t dark_edge = g->magenta ? rgb565(58, 12, 56) : rgb565(10, 42, 68);
    uint16_t body_mid = g->magenta ? rgb565(115, 22, 108) : rgb565(16, 84, 126);
    uint16_t hi_strip = g->magenta ? rgb565(255, 155, 235) : rgb565(135, 248, 255);
    uint16_t white_c = rgb565(245, 252, 255);

    /* Top & Bottom segments */
    int seg_y[2] = {-8, gap_bot + 8};
    int seg_h[2] = {gap_top - 8 - (-8), GROUND_Y - (gap_bot + 8)};
    int cap_y[2] = {gap_top - 8, gap_bot};

    for (int s = 0; s < 2; s++) {
        int sy = seg_y[s];
        int sh = seg_h[s];
        if (sh > 0) {
            /* Horizontal 3D beveled cylinder columns */
            gfx_fill_rect(fb, gx, sy, 2, sh, neon);
            gfx_fill_rect(fb, gx + 2, sy, 3, sh, dark_edge);
            gfx_fill_rect(fb, gx + 5, sy, 4, sh, body_mid);
            gfx_fill_rect(fb, gx + 9, sy, 3, sh, hi_strip);
            gfx_fill_rect(fb, gx + 12, sy, 6, sh, body_mid);
            gfx_fill_rect(fb, gx + 18, sy, 4, sh, dark_edge);
            gfx_fill_rect(fb, gx + 22, sy, 2, sh, neon);

            /* Animated laser core pulse chevrons */
            int phase = (int)((t_ms >> 4) + (uint32_t)s * 16U) & 15;
            for (int py = sy + 4 + ((s == 0) ? (15 - phase) : phase); py < sy + sh - 3; py += 16) {
                gfx_hline(fb, gx + 9, py, 3, white_c);
                gfx_hline(fb, gx + 8, py + 1, 5, neon);
            }
        }

        /* Flared glowing rim cap */
        int cy = cap_y[s];
        gfx_fill_rect(fb, gx - 3, cy, PIPE_W + 6, 8, dark_edge);
        gfx_fill_rect(fb, gx - 2, cy + 1, PIPE_W + 4, 6, body_mid);
        gfx_fill_rect(fb, gx + 6, cy + 1, 5, 6, hi_strip);
        gfx_draw_rect(fb, gx - 3, cy, PIPE_W + 6, 8, neon);
        int lip_y = (s == 0) ? (cy + 6) : (cy + 1);
        gfx_hline(fb, gx - 1, lip_y, PIPE_W + 2, white_c);
    }

    /* Mouth glow accent */
    soft_glow_disc(fb, gx + PIPE_W / 2, gap_top, 10, neon, 68);
    soft_glow_disc(fb, gx + PIPE_W / 2, gap_bot, 10, neon, 68);
}

static void draw_ground_rail(uint16_t *fb, int32_t scroll_px) {
    gfx_fill_rect(fb, -8, GROUND_Y, SCREEN_W + 16, SCREEN_H - GROUND_Y + 8, rgb565(12, 14, 30));
    gfx_hline(fb, -8, GROUND_Y, SCREEN_W + 16, rgb565(220, 252, 255));
    gfx_hline(fb, -8, GROUND_Y + 1, SCREEN_W + 16, rgb565(0, 225, 255));
    gfx_hline_blend(fb, -8, GROUND_Y - 1, SCREEN_W + 16, rgb565(0, 210, 255), 110);

    int off = (int)(scroll_px % 20);
    if (off < 0) off += 20;
    for (int x = -20 - off; x < SCREEN_W + 24; x += 20) {
        for (int r = 0; r < 10; r++) {
            gfx_hline(fb, x + r, GROUND_Y + 4 + r, 7, rgb565(18, 65, 105));
            gfx_hline(fb, x + r + 1, GROUND_Y + 4 + r, 2, rgb565(0, 180, 225));
        }
    }
}

static AppResult flap_tick(void *arena, uint16_t *fb, const AppInput *in) {
    FlapState *s = (FlapState *)arena;
    int32_t dt = (int32_t)in->dt_ms;
    if (dt < 1) dt = 1;
    if (dt > 40) dt = 40;
    s->time_ms += (uint32_t)dt;

    /* Game Over state handling */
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
                flap_init(arena);
                return APP_RES_CONTINUE;
            }
            if (in->down && in->hold_ms >= 600) {
                return APP_RES_EXIT_TO_MENU;
            }
        }
    } else {
        /* Active gameplay physics */
        if (in->pressed) {
            s->bird_vy_q12 = -PX_S(115);
            s->flap_anim_ms = 240;
            spawn_ring(s, BIRD_X - 2, (int16_t)(s->bird_y_q12 >> 12), 260, rgb565(0, 235, 255));
            for (int i = 0; i < 7; i++) {
                uint32_t r = xorshift32(&s->rng);
                int32_t vx = -PX_S(45 + (int32_t)(r % 65));
                int32_t vy = PX_S((int32_t)(25 + ((r >> 8) % 60)));
                uint16_t col = (i & 1) ? rgb565(45, 245, 255) : rgb565(255, 65, 210);
                spawn_particle(s, (BIRD_X - 6) * Q12_ONE, s->bird_y_q12 + 2 * Q12_ONE,
                               vx, vy, 240 + (r % 140), col, (i & 2) ? 2 : 1);
            }
            s->led_flash_ms = 110;
            s->led_fr = 80; s->led_fg = 250; s->led_fb = 255;
        }

        s->bird_vy_q12 += (PX_S(620) * dt) >> 10;
        if (s->bird_vy_q12 > PX_S(220)) s->bird_vy_q12 = PX_S(220);
        s->bird_y_q12 += (s->bird_vy_q12 * dt) >> 10;

        if (s->bird_y_q12 < 8 * Q12_ONE) {
            s->bird_y_q12 = 8 * Q12_ONE;
            if (s->bird_vy_q12 < 0) s->bird_vy_q12 = 0;
        }

        s->scroll_q12 += (s->speed_q12 * dt) >> 10;
        if (s->flap_anim_ms > 0) {
            s->flap_anim_ms = (s->flap_anim_ms > (uint16_t)dt) ? (s->flap_anim_ms - (uint16_t)dt) : 0;
        }

        /* Ribbon trail anchored in world-scroll space so curve tracks real bird Y oscillation */
        if ((in->frame & 1U) == 0U || s->trail_count == 0) {
            s->trail_head = (uint8_t)((s->trail_head + 1) % TRAIL_LEN);
            s->trail_wx[s->trail_head] = (int32_t)(s->scroll_q12 >> 12) + BIRD_X - 7;
            s->trail_y[s->trail_head] = (int16_t)(s->bird_y_q12 >> 12);
            if (s->trail_count < TRAIL_LEN) s->trail_count++;
        }

        /* Pipes update & collision */
        int32_t max_px_q12 = 0;
        for (int i = 0; i < PIPE_COUNT; i++) {
            s->pipes[i].x_q12 -= (s->speed_q12 * dt) >> 10;
            if (s->pipes[i].magenta) {
                int osc = (gfx_sin((int)((s->time_ms >> 4) + s->pipes[i].phase)) * 10) >> 12;
                s->pipes[i].gap_y = (int16_t)(s->pipes[i].base_gap_y + osc);
            }
            if (s->pipes[i].x_q12 > max_px_q12) max_px_q12 = s->pipes[i].x_q12;
        }

        for (int i = 0; i < PIPE_COUNT; i++) {
            if (s->pipes[i].x_q12 < -36 * Q12_ONE) {
                s->pipes[i].x_q12 = max_px_q12 + PIPE_SPACE * Q12_ONE;
                max_px_q12 = s->pipes[i].x_q12;
                uint32_t r = xorshift32(&s->rng);
                int16_t gy = (int16_t)(48 + (r % 64));
                s->pipes[i].base_gap_y = gy;
                s->pipes[i].gap_y = gy;
                s->pipes[i].gap_h = calc_gap_h(s->score);
                s->pipes[i].scored = false;
                s->pipes[i].magenta = (s->score >= 5) && ((r & 3) == 0);
                s->pipes[i].phase = (uint8_t)(r >> 8);
            }

            int px = s->pipes[i].x_q12 >> 12;
            int center_x = px + PIPE_W / 2;
            if (!s->pipes[i].scored && center_x < BIRD_X) {
                s->pipes[i].scored = true;
                s->score++;
                s->speed_q12 = calc_speed(s->score);
                spawn_popup(s, BIRD_X * Q12_ONE, s->bird_y_q12 - 14 * Q12_ONE, 1, rgb565(170, 255, 255));
                s->led_flash_ms = 180;
                s->led_fr = 50; s->led_fg = 255; s->led_fb = 140;
            }

            /* Forgiving hitbox against pipe */
            int by = s->bird_y_q12 >> 12;
            if (BIRD_X + 5 > px && BIRD_X - 5 < px + PIPE_W) {
                int gtop = s->pipes[i].gap_y - (s->pipes[i].gap_h / 2);
                int gbot = s->pipes[i].gap_y + (s->pipes[i].gap_h / 2);
                if (by - 4 < gtop || by + 4 > gbot) {
                    trigger_death(s, in);
                }
            }
        }

        if ((s->bird_y_q12 >> 12) + 5 >= GROUND_Y) {
            s->bird_y_q12 = (GROUND_Y - 5) * Q12_ONE;
            trigger_death(s, in);
        }
    }

    /* Update particles, shockwave rings, popups (frozen only during brief hitstop) */
    if (s->hitstop_ms == 0) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            Particle *p = &s->parts[i];
            if (p->life_ms > 0) {
                p->x_q12 += (p->vx_q12 * dt) >> 10;
                p->y_q12 += (p->vy_q12 * dt) >> 10;
                p->vy_q12 += (PX_S(180) * dt) >> 10;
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
    } else {
        board_led_set(0, 175, 240);
    }

    /* Screen shake offset */
    int shx = 0, shy = 0;
    if (s->shake_ms > 0) {
        int mag = ((int)s->shake_mag * (int)s->shake_ms) / 280;
        if (mag < 1) mag = 1;
        shx = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
        shy = ((int)(xorshift32(&s->rng) % (uint32_t)(mag * 2 + 1))) - mag;
    }
    gfx_set_offset(shx, shy);

    /* 1. Bayer-dithered twilight-to-midnight sky (oversized slightly for shake coverage) */
    gfx_grad_v_dither(fb, -8, -8, SCREEN_W + 16, GROUND_Y + 12,
                      rgb565(8, 12, 38), rgb565(34, 14, 64));

    /* 2. Twinkling stars */
    int32_t scroll_px = s->scroll_q12 >> 12;
    for (int i = 0; i < STAR_COUNT; i++) {
        int sx = (s->stars[i].x - (scroll_px >> 4)) % SCREEN_W;
        if (sx < 0) sx += SCREEN_W;
        uint8_t tw = (uint8_t)(s->stars[i].phase + (s->time_ms >> 4) * s->stars[i].speed);
        int b = 120 + (gfx_sin(tw) >> 5);
        if (b < 45) b = 45;
        if (b > 255) b = 255;
        uint16_t sc = dim565(rgb565(180, 225, 255), (uint8_t)b);
        gfx_pixel(fb, sx, s->stars[i].y, sc);
        if ((i & 7) == 0 && b > 175) {
            uint16_t dim_s = dim565(sc, 110);
            gfx_pixel_add(fb, sx - 1, s->stars[i].y, dim_s);
            gfx_pixel_add(fb, sx + 1, s->stars[i].y, dim_s);
            gfx_pixel_add(fb, sx, s->stars[i].y - 1, dim_s);
            gfx_pixel_add(fb, sx, s->stars[i].y + 1, dim_s);
        }
    }

    /* 3. Glowing crescent moon */
    draw_crescent_moon(fb, 254, 34);

    /* 4. Three parallax cyberpunk skyline layers */
    draw_skyline_layer(fb, s->far_b, BLDG_FAR_N, scroll_px >> 3, GROUND_Y,
                       rgb565(16, 15, 42), rgb565(42, 30, 88), false, s->time_ms);
    draw_skyline_layer(fb, s->mid_b, BLDG_MID_N, scroll_px >> 2, GROUND_Y,
                       rgb565(18, 22, 52), rgb565(0, 125, 175), true, s->time_ms);
    draw_skyline_layer(fb, s->near_b, BLDG_NEAR_N, scroll_px >> 1, GROUND_Y,
                       rgb565(12, 16, 36), rgb565(165, 45, 165), true, s->time_ms);

    /* 5. Glowing laser gates */
    for (int i = 0; i < PIPE_COUNT; i++) {
        draw_laser_gate(fb, &s->pipes[i], s->time_ms);
    }

    /* 6. Ground energy rail */
    draw_ground_rail(fb, scroll_px);

    /* 7. Shockwave rings & wing ribbon trail */
    for (int i = 0; i < MAX_RINGS; i++) {
        if (s->rings[i].max_ms > 0) {
            uint32_t p = (s->rings[i].age_ms * 255U) / s->rings[i].max_ms;
            int rad = 5 + (int)((p * 18U) >> 8);
            uint8_t inten = (uint8_t)(210 - ((p * 190U) >> 8));
            gfx_ring_glow(fb, s->rings[i].x, s->rings[i].y, rad, 3, s->rings[i].color, inten);
        }
    }

    for (int i = 0; i < (int)s->trail_count - 1; i++) {
        int idx0 = (s->trail_head - i + TRAIL_LEN) % TRAIL_LEN;
        int idx1 = (s->trail_head - i - 1 + TRAIL_LEN) % TRAIL_LEN;
        int x0 = (int)(s->trail_wx[idx0] - scroll_px);
        int x1 = (int)(s->trail_wx[idx1] - scroll_px);
        uint8_t a = (uint8_t)(210 - i * 16);
        uint16_t tc = (i & 1) ? rgb565(45, 245, 255) : rgb565(255, 75, 215);
        gfx_line_blend(fb, x0, s->trail_y[idx0], x1, s->trail_y[idx1], tc, a);
        if (i < 5) {
            gfx_line_blend(fb, x0, s->trail_y[idx0] - 1, x1, s->trail_y[idx1] - 1, tc, (uint8_t)(a >> 1));
            gfx_line_blend(fb, x0, s->trail_y[idx0] + 1, x1, s->trail_y[idx1] + 1, tc, (uint8_t)(a >> 1));
        }
        gfx_pixel_add(fb, x0, s->trail_y[idx0], dim565(tc, (uint8_t)(a >> 1)));
    }

    /* 8. Neon bird sprite & particles */
    int by = (s->bird_y_q12 + 2048) >> 12;
    if (!s->dead || (s->death_ms < 180)) {
        soft_glow_disc(fb, BIRD_X, by, 13, rgb565(0, 225, 255), 88);
        int frame = 1;
        if (s->flap_anim_ms > 120) frame = 2;
        else if (s->flap_anim_ms > 0) frame = 0;
        else if (((s->time_ms >> 7) & 1U) == 0) frame = 0;

        static const uint16_t bird_pal[8] = {
            0x0000,
            0x0844, /* dark outline */
            0x049B, /* deep cyan-blue */
            0x2FB5, /* neon teal-cyan */
            0xE7FF, /* bright white-cyan */
            0xFA1A, /* magenta accent */
            0xFE45, /* gold visor/beak */
            0xFB83, /* orange beak tip */
        };
        gfx_blit_sprite(fb, BIRD_X - 9, by - 6, 18, 13, &s_bird_frames[frame][0][0], bird_pal, 1, false);
    }

    for (int i = 0; i < MAX_PARTICLES; i++) {
        const Particle *p = &s->parts[i];
        if (p->life_ms > 0) {
            uint8_t fade = (uint8_t)(((uint32_t)p->life_ms * 255U) / p->max_ms);
            uint16_t col = dim565(p->color, fade);
            int px = p->x_q12 >> 12;
            int py = p->y_q12 >> 12;
            if (p->size <= 1) {
                gfx_pixel_add(fb, px, py, col);
            } else {
                gfx_fill_rect(fb, px, py, p->size, p->size, col);
            }
        }
    }

    /* Floating +1 score popups */
    for (int i = 0; i < MAX_POPUPS; i++) {
        if (s->popups[i].max_ms > 0) {
            uint16_t age = s->popups[i].age_ms;
            uint16_t half = s->popups[i].max_ms / 2;
            uint8_t fade = (age <= half) ? 255
                : (uint8_t)(255 - (((age - half) * 240U) / (s->popups[i].max_ms - half)));
            char pbuf[8];
            snprintf(pbuf, sizeof(pbuf), "+%d", (int)s->popups[i].val);
            gfx_text_outline(fb, s->popups[i].x_q12 >> 12, s->popups[i].y_q12 >> 12,
                             pbuf, dim565(s->popups[i].color, fade), dim565(rgb565(6, 10, 24), fade), 1);
        }
    }

    /* 9. Safe-area HUD (fixed, unshaken) */
    gfx_set_offset(0, 0);

    if (!s->dead || s->death_ms < 250) {
        gfx_big_number(fb, SCREEN_W / 2, 10, s->score, rgb565(255, 255, 255), rgb565(0, 235, 255));

        char best_buf[20];
        uint32_t show_best = (s->score > s->best) ? s->score : s->best;
        snprintf(best_buf, sizeof(best_buf), "BEST %lu", (unsigned long)show_best);
        int bw = gfx_text_width(best_buf, 1) + 12;
        gfx_draw_pill(fb, SCREEN_W - 20 - bw, 10, best_buf,
                      rgb565(14, 18, 36), rgb565(0, 220, 255), rgb565(215, 248, 255));
    } else {
        gfx_draw_gameover_card(fb, "CYBER FLAP", s->score, s->best, s->is_new_best,
                               rgb565(0, 235, 255), s->death_ms);
        if (!s->wait_release_on_death && in->down && in->hold_ms >= 150) {
            uint32_t p = ((in->hold_ms - 150U) * 255U) / 450U;
            if (p > 255) p = 255;
            gfx_draw_hold_bar(fb, (uint8_t)p, rgb565(0, 235, 255));
        }
    }

    return APP_RES_CONTINUE;
}

/* Strictly clipped miniature preview renderer for launcher carousel */
static inline void pv_px(uint16_t *fb, int x, int y, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x >= x0 && x < x1 && y >= y0 && y < y1) {
        fb[y * SCREEN_W + x] = c;
    }
}

static inline void pv_px_add(uint16_t *fb, int x, int y, int x0, int y0, int x1, int y1, uint16_t c) {
    if (x >= x0 && x < x1 && y >= y0 && y < y1) {
        int idx = y * SCREEN_W + x;
        fb[idx] = add565(fb[idx], c);
    }
}

static void pv_rect(uint16_t *fb, int x, int y, int w, int h, int x0, int y0, int x1, int y1, uint16_t c) {
    int rx0 = x < x0 ? x0 : x;
    int ry0 = y < y0 ? y0 : y;
    int rx1 = (x + w > x1) ? x1 : (x + w);
    int ry1 = (y + h > y1) ? y1 : (y + h);
    for (int py = ry0; py < ry1; py++) {
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = rx0; px < rx1; px++) row[px] = c;
    }
}

static void flap_draw_preview(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms) {
    int x0 = rx < 0 ? 0 : rx;
    int y0 = ry < 0 ? 0 : ry;
    int x1 = (rx + rw > SCREEN_W) ? SCREEN_W : (rx + rw);
    int y1 = (ry + rh > SCREEN_H) ? SCREEN_H : (ry + rh);
    if (x0 >= x1 || y0 >= y1) return;

    int ground_y = ry + rh - 8;
    /* Clipped vertical dithered sky */
    int sky_h = (ground_y - ry) > 1 ? (ground_y - ry) : 1;
    for (int py = y0; py < (ground_y < y1 ? ground_y : y1); py++) {
        int t = ((py - ry) * 255) / sky_h;
        uint16_t c = lerp565(rgb565(8, 12, 38), rgb565(36, 14, 66), (uint8_t)t);
        uint16_t *row = fb + py * SCREEN_W;
        for (int px = x0; px < x1; px++) row[px] = c;
    }

    /* Stars & mini moon */
    for (int i = 0; i < 12; i++) {
        int sx = rx + ((i * 29 + 11 - (int)(t_ms >> 7)) % rw);
        if (sx < rx) sx += rw;
        int sy = ry + 4 + ((i * 17) % (rh / 2));
        uint8_t tw = (uint8_t)(i * 37 + (t_ms >> 4));
        uint8_t br = (uint8_t)(130 + (gfx_sin(tw) >> 5));
        pv_px(fb, sx, sy, x0, y0, x1, y1, dim565(rgb565(190, 230, 255), br));
    }
    int mx = rx + rw - 24, my = ry + 14;
    for (int dy = -6; dy <= 6; dy++) {
        for (int dx = -6; dx <= 6; dx++) {
            if (dx * dx + dy * dy <= 36 && (dx - 3) * (dx - 3) + (dy + 1) * (dy + 1) > 25) {
                pv_px(fb, mx + dx, my + dy, x0, y0, x1, y1, rgb565(220, 245, 255));
            }
        }
    }

    /* Mini skyline silhouette */
    int bscroll = (int)(t_ms >> 5);
    for (int i = 0; i < 12; i++) {
        int bx = rx + ((i * 18 - bscroll) % (rw + 24));
        if (bx < rx - 18) bx += rw + 24;
        int bh = 12 + ((i * 11) % 18);
        pv_rect(fb, bx, ground_y - bh, 14, bh, x0, y0, x1, y1, rgb565(18, 22, 52));
        pv_rect(fb, bx, ground_y - bh, 14, 1, x0, y0, x1, y1, rgb565(0, 140, 195));
        pv_rect(fb, bx + 3, ground_y - bh + 4, 2, 2, x0, y0, x1, y1,
                (i & 1) ? rgb565(0, 190, 235) : rgb565(215, 55, 190));
    }

    /* Mini glowing pipes */
    int pscroll = (int)((t_ms * 45U) >> 10);
    for (int p = 0; p < 2; p++) {
        int px = rx + ((p * 88 + 90 - pscroll) % (rw + 32));
        if (px < rx - 16) px += rw + 32;
        int gap_y = ry + rh / 2 + ((p == 0) ? -4 : 6);
        int gap_h = 26;
        uint16_t neon = (p == 0) ? rgb565(0, 235, 255) : rgb565(255, 65, 210);
        uint16_t body = (p == 0) ? rgb565(16, 86, 130) : rgb565(115, 24, 110);
        int top_h = (gap_y - gap_h / 2) - ry;
        if (top_h > 0) {
            pv_rect(fb, px, ry, 12, top_h, x0, y0, x1, y1, body);
            pv_rect(fb, px, ry, 1, top_h, x0, y0, x1, y1, neon);
            pv_rect(fb, px + 11, ry, 1, top_h, x0, y0, x1, y1, neon);
            pv_rect(fb, px - 1, gap_y - gap_h / 2 - 4, 14, 4, x0, y0, x1, y1, neon);
        }
        int bot_y = gap_y + gap_h / 2;
        int bot_h = ground_y - bot_y;
        if (bot_h > 0) {
            pv_rect(fb, px, bot_y, 12, bot_h, x0, y0, x1, y1, body);
            pv_rect(fb, px, bot_y, 1, bot_h, x0, y0, x1, y1, neon);
            pv_rect(fb, px + 11, bot_y, 1, bot_h, x0, y0, x1, y1, neon);
            pv_rect(fb, px - 1, bot_y, 14, 4, x0, y0, x1, y1, neon);
        }
    }

    /* Ground energy rail */
    pv_rect(fb, rx, ground_y, rw, ry + rh - ground_y, x0, y0, x1, y1, rgb565(12, 14, 30));
    pv_rect(fb, rx, ground_y, rw, 1, x0, y0, x1, y1, rgb565(0, 235, 255));

    /* Mini flapping neon bird + trail */
    int bx = rx + rw / 3;
    int by = ry + rh / 2 - 4 + ((gfx_sin((int)(t_ms >> 3)) * 7) >> 12);
    for (int t = 1; t <= 6; t++) {
        int ty = by + ((gfx_sin((int)((t_ms >> 3) - t * 14)) * 5) >> 12);
        pv_px_add(fb, bx - 5 - t * 3, ty, x0, y0, x1, y1,
                  (t & 1) ? rgb565(0, 180, 220) : rgb565(200, 45, 175));
    }
    int frame = ((t_ms / 110U) % 3U);
    static const uint16_t pbird_pal[8] = {
        0x0000, 0x0844, 0x049B, 0x2FB5, 0xE7FF, 0xFA1A, 0xFE45, 0xFB83
    };
    for (int sy = 0; sy < 13; sy++) {
        for (int sx = 0; sx < 18; sx++) {
            uint8_t ci = s_bird_frames[frame][sy][sx];
            if (ci) pv_px(fb, bx - 9 + sx, by - 6 + sy, x0, y0, x1, y1, pbird_pal[ci]);
        }
    }
}

const AppDesc g_app_flap = {
    .id = FLAP_GAME_ID,
    .name = "CYBER FLAP",
    .tagline = "NEON SKYLINE",
    .is_game = true,
    .accent = 0x075F, /* rgb565(0, 235, 255) */
    .led_r = 0,
    .led_g = 225,
    .led_b = 255,
    .init = flap_init,
    .tick = flap_tick,
    .draw_preview = flap_draw_preview,
};
