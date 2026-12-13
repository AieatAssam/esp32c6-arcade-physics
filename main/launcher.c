#include "launcher.h"

#include <stdio.h>
#include "gfx.h"

static const AppDesc *const *s_apps = NULL;
static int      s_count = 0;
static int      s_sel = 0;
static int32_t  s_scroll_q8 = 0;
static uint32_t s_hold_start = 0;
static bool     s_holding = false;
static uint32_t s_launch_anim_ms = 0;
static int      s_launching_idx = -1;

#define HOLD_TO_LAUNCH_MS 550U
#define LAUNCH_BURST_MS   180U

typedef struct {
    int16_t x;
    int16_t y;
    uint8_t phase;
    uint8_t speed;
} Star;

static Star s_stars[42];

static int wrap_idx(int i) {
    if (s_count <= 0) return 0;
    while (i < 0) i += s_count;
    while (i >= s_count) i -= s_count;
    return i;
}

void launcher_init(const AppDesc *const *apps, int count) {
    s_apps = apps;
    s_count = count;
    s_sel = 0;
    s_scroll_q8 = 0;
    s_holding = false;
    s_launching_idx = -1;

    uint32_t seed = 0x13579BDFU;
    for (int i = 0; i < 42; i++) {
        seed = seed * 1664525U + 1013904223U;
        s_stars[i].x = (int16_t)((seed >> 16) % SCREEN_W);
        seed = seed * 1664525U + 1013904223U;
        s_stars[i].y = (int16_t)((seed >> 16) % SCREEN_H);
        s_stars[i].phase = (uint8_t)(seed & 0xFF);
        s_stars[i].speed = (uint8_t)(1 + ((seed >> 8) & 3));
    }
}

void launcher_set_selected(int idx, bool snap) {
    s_sel = wrap_idx(idx);
    if (snap) {
        s_scroll_q8 = s_sel * 256;
    }
    s_holding = false;
    s_launching_idx = -1;
}

int launcher_get_selected(void) {
    return s_sel;
}

static void draw_card(uint16_t *fb, int idx, int cx, int cy, int cw, int ch,
                      bool is_hero, uint32_t now_ms, uint8_t hold_prog) {
    const AppDesc *app = s_apps[idx];
    int x = cx - cw / 2;
    int y = cy - ch / 2;

    if (x + cw < 0 || x >= SCREEN_W) return;

    if (is_hero) {
        /* Fast card drop shadow & sleek dark card body */
        gfx_fill_round_rect_blend(fb, x + 2, y + 4, cw, ch, 10, rgb565(0, 0, 0), 140);
        gfx_fill_round_rect(fb, x, y, cw, ch, 10, rgb565(12, 16, 30));

        /* Live animated app miniature preview inside upper region */
        int px = x + 4;
        int py = y + 4;
        int pw = cw - 8;
        int ph = ch - 30;
        gfx_fill_round_rect(fb, px, py, pw, ph, 6, rgb565(6, 8, 16));
        if (app->draw_preview) {
            app->draw_preview(fb, px, py, pw, ph, now_ms);
        }
        gfx_draw_round_rect(fb, px, py, pw, ph, 6, dim565(app->accent, 120));

        /* Lower title & tagline strip */
        gfx_fill_rect(fb, x + 4, y + ch - 24, cw - 8, 20, rgb565(10, 14, 26));
        gfx_text_center_shadow(fb, cx, y + ch - 23, app->name, rgb565(250, 252, 255), rgb565(4, 6, 12), 1);
        gfx_text_center(fb, cx, y + ch - 12, app->tagline, lerp565(app->accent, rgb565(215, 225, 245), 90), 1);

        /* Crisp glowing double border + pulsing outer glow halo when holding */
        uint16_t border_col = lerp565(app->accent, rgb565(255, 255, 255), hold_prog >> 1);
        gfx_draw_round_rect(fb, x - 1, y - 1, cw + 2, ch + 2, 11, dim565(border_col, (uint8_t)(70 + (hold_prog >> 1))));
        gfx_draw_round_rect(fb, x, y, cw, ch, 10, border_col);
        gfx_draw_round_rect(fb, x + 1, y + 1, cw - 2, ch - 2, 9, dim565(border_col, 110));
    } else {
        /* Dimmed neighbor peeking card */
        gfx_fill_round_rect(fb, x, y, cw, ch, 8, rgb565(10, 14, 24));
        int px = x + 4;
        int py = y + 4;
        int pw = cw - 8;
        int ph = ch - 22;
        gfx_fill_round_rect(fb, px, py, pw, ph, 5, rgb565(6, 8, 16));
        if (app->draw_preview) {
            app->draw_preview(fb, px, py, pw, ph, now_ms);
        }
        gfx_fill_round_rect_blend(fb, x, y, cw, ch, 8, rgb565(6, 8, 18), 115);
        gfx_draw_round_rect(fb, x, y, cw, ch, 8, dim565(app->accent, 90));
        gfx_text_center(fb, cx, y + ch - 13, app->name, rgb565(165, 180, 205), 1);
    }
}

int launcher_tick(uint16_t *fb, const BtnState *btn, uint32_t now_ms, uint32_t dt_ms) {
    if (!s_apps || s_count <= 0) return -1;

    /* Handle radial burst transition if launch already triggered */
    if (s_launching_idx >= 0) {
        s_launch_anim_ms += dt_ms;
        const AppDesc *app = s_apps[s_launching_idx];
        uint32_t p = (s_launch_anim_ms * 255U) / LAUNCH_BURST_MS;
        if (p > 255) p = 255;

        gfx_grad_v_dither(fb, 0, 0, SCREEN_W, SCREEN_H,
                          dim565(app->accent, 45), rgb565(4, 6, 14));
        gfx_ring_glow(fb, SCREEN_W / 2, SCREEN_H / 2, 18 + (int)((p * 170) / 255), 12, app->accent, 230);
        gfx_glow_disc(fb, SCREEN_W / 2, SCREEN_H / 2, 24 + (int)((p * 110) / 255), rgb565(255, 255, 255), (uint8_t)(220 - (p >> 1)));
        gfx_text_center_shadow(fb, SCREEN_W / 2, SCREEN_H / 2 - 4, app->name, rgb565(255, 255, 255), rgb565(0, 0, 0), 2);
        board_led_set(app->led_r, app->led_g, app->led_b);

        if (s_launch_anim_ms >= LAUNCH_BURST_MS) {
            int res = s_launching_idx;
            s_launching_idx = -1;
            s_holding = false;
            return res;
        }
        return -1;
    }

    /* Input: short tap advances carousel, hold launches selected card */
    if (btn->pressed) {
        s_holding = true;
        s_hold_start = now_ms;
    }
    if (btn->tap) {
        s_sel = (s_sel + 1) % s_count;
        s_holding = false;
    }
    if (btn->released) {
        s_holding = false;
    }

    uint8_t hold_prog = 0;
    if (s_holding && btn->down) {
        uint32_t held = now_ms - s_hold_start;
        if (held > 110) {
            uint32_t p = ((held - 110U) * 255U) / (HOLD_TO_LAUNCH_MS - 110U);
            if (p >= 255) {
                s_launching_idx = s_sel;
                s_launch_anim_ms = 0;
                return -1;
            }
            hold_prog = (uint8_t)p;
        }
    }

    /* Shortest modular wrap spring scroll toward s_sel * 256 */
    int32_t target_q8 = s_sel * 256;
    int32_t period_q8 = s_count * 256;
    int32_t diff = target_q8 - s_scroll_q8;
    while (diff > period_q8 / 2)  diff -= period_q8;
    while (diff < -period_q8 / 2) diff += period_q8;
    s_scroll_q8 += (diff * 7) / 20;
    if (diff > -4 && diff < 4) s_scroll_q8 = target_q8;
    while (s_scroll_q8 < 0) s_scroll_q8 += period_q8;
    while (s_scroll_q8 >= period_q8) s_scroll_q8 -= period_q8;

    const AppDesc *cur = s_apps[s_sel];

    /* 1. Dithered aurora night sky tinted by active accent */
    uint16_t sky_top = lerp565(rgb565(6, 10, 24), dim565(cur->accent, 55), 110);
    uint16_t sky_bot = lerp565(rgb565(10, 6, 22), dim565(cur->accent, 30), 80);
    gfx_grad_v_dither(fb, 0, 0, SCREEN_W, SCREEN_H, sky_top, sky_bot);

    /* 2. Twinkling multi-depth starfield */
    for (int i = 0; i < 42; i++) {
        uint8_t tw = (uint8_t)(s_stars[i].phase + (now_ms >> 4) * s_stars[i].speed);
        int b = 110 + (gfx_sin(tw) >> 5);
        if (b < 40) b = 40;
        if (b > 255) b = 255;
        uint16_t sc = dim565(lerp565(rgb565(180, 210, 255), cur->accent, 75), (uint8_t)b);
        int sx = (s_stars[i].x - (s_scroll_q8 >> 4)) % SCREEN_W;
        if (sx < 0) sx += SCREEN_W;
        gfx_pixel(fb, sx, s_stars[i].y, sc);
        if ((i & 7) == 0) {
            gfx_pixel_add(fb, sx + 1, s_stars[i].y, dim565(sc, 100));
            gfx_pixel_add(fb, sx - 1, s_stars[i].y, dim565(sc, 100));
        }
    }

    /* 3. Draw neighbor cards behind, then active hero card on top */
    int32_t base_idx_f = s_scroll_q8 >> 8;
    int32_t frac_q8 = s_scroll_q8 & 0xFF;
    int shift_px = (frac_q8 * 176) >> 8;
    int center_i = wrap_idx(base_idx_f);
    int left_i = wrap_idx(center_i - 1);
    int right_i = wrap_idx(center_i + 1);
    int far_right_i = wrap_idx(center_i + 2);

    /* Draw side peeking cards first */
    draw_card(fb, left_i, 160 - 176 - shift_px, 87, 134, 76, false, now_ms, 0);
    draw_card(fb, right_i, 160 + 176 - shift_px, 87, 134, 76, false, now_ms, 0);
    if (shift_px > 40) {
        draw_card(fb, far_right_i, 160 + 352 - shift_px, 87, 134, 76, false, now_ms, 0);
    }

    /* Draw active center hero card */
    int hero_idx = (frac_q8 > 128) ? right_i : center_i;
    int hero_cx = (frac_q8 > 128) ? (160 + 176 - shift_px) : (160 - shift_px);
    draw_card(fb, hero_idx, hero_cx, 85, 182, 104, true, now_ms, hold_prog);

    /* 4. Top safe header (inside rounded screen corners x in [22, 298]) */
    char badge[24];
    snprintf(badge, sizeof(badge), "%s %d/%d", cur->is_game ? "GAME" : "PHYSICS", s_sel + 1, s_count);
    uint16_t badge_col = cur->is_game ? rgb565(0, 225, 255) : rgb565(75, 245, 155);
    gfx_draw_pill(fb, 22, 10, badge, rgb565(12, 18, 32), badge_col, rgb565(240, 250, 255));

    if (cur->is_game) {
        uint32_t best = board_highscore_get(cur->id);
        char hibuf[24];
        snprintf(hibuf, sizeof(hibuf), "BEST %lu", (unsigned long)best);
        int bw = gfx_text_width(hibuf, 1) + 12;
        gfx_draw_pill(fb, SCREEN_W - 22 - bw, 10, hibuf, rgb565(26, 20, 10), rgb565(255, 205, 55), rgb565(255, 225, 110));
    } else {
        const char *tag = "LIVE SIM";
        int bw = gfx_text_width(tag, 1) + 12;
        gfx_draw_pill(fb, SCREEN_W - 22 - bw, 10, tag, rgb565(12, 26, 24), rgb565(75, 245, 155), rgb565(180, 255, 215));
    }

    /* 5. Bottom safe pagination dots & control prompt */
    int dots_w = (s_count - 1) * 12 + 16;
    int dx = (SCREEN_W - dots_w) / 2;
    for (int i = 0; i < s_count; i++) {
        if (i == s_sel) {
            gfx_fill_round_rect(fb, dx, 145, 14, 5, 2, cur->accent);
            dx += 18;
        } else {
            gfx_fill_circle(fb, dx + 2, 147, 2, rgb565(70, 82, 110));
            dx += 12;
        }
    }
    gfx_text_center(fb, SCREEN_W / 2, 155, "TAP: NEXT   HOLD: PLAY", rgb565(190, 205, 230), 1);

    /* 6. Hold-to-launch progress bar at top safe center */
    if (hold_prog > 0) {
        gfx_draw_hold_bar(fb, hold_prog, cur->accent);
    }

    /* 7. Sync ambient WS2812 RGB LED breathing with selected mode */
    int pulse = 180 + (gfx_sin((int)(now_ms >> 4)) >> 6);
    if (pulse > 255) pulse = 255;
    board_led_set((uint8_t)(((uint16_t)cur->led_r * (uint16_t)pulse) >> 8),
                  (uint8_t)(((uint16_t)cur->led_g * (uint16_t)pulse) >> 8),
                  (uint8_t)(((uint16_t)cur->led_b * (uint16_t)pulse) >> 8));

    return -1;
}
