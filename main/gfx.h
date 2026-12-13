#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "board.h"

/* Precomputed LUTs in rodata */
extern const int16_t  g_sin256[256]; /* Q12: -4096..4096 */
extern const uint8_t  g_bayer4x4[4][4];
extern const uint16_t g_pal_plasma[256];
extern const uint16_t g_pal_ocean[256];
extern const uint16_t g_pal_inferno[256];
extern const uint16_t g_pal_aurora[256];
extern const uint16_t g_pal_mercury[256];

static inline int32_t gfx_sin(int angle256) {
    return g_sin256[(uint8_t)angle256];
}

static inline int32_t gfx_cos(int angle256) {
    return g_sin256[(uint8_t)(angle256 + 64)];
}

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint16_t rgb565_clamp(int r, int g, int b) {
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return rgb565((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

/* Fast bit-parallel RGB565 alpha blend (alpha 0..255) */
static inline uint16_t blend565(uint16_t dst, uint16_t src, uint8_t alpha) {
    if (alpha == 0) return dst;
    if (alpha == 255) return src;
    uint32_t a5 = (alpha + 4) >> 3; /* 0..32 */
    if (a5 == 0) return dst;
    uint32_t d = (dst | ((uint32_t)dst << 16)) & 0x07E0F81FU;
    uint32_t s = (src | ((uint32_t)src << 16)) & 0x07E0F81FU;
    uint32_t res = ((((s - d) * a5) >> 5) + d) & 0x07E0F81FU;
    return (uint16_t)(res | (res >> 16));
}

static inline uint16_t lerp565(uint16_t a, uint16_t b, uint8_t t) {
    return blend565(a, b, t);
}

/* Saturating additive RGB565 blend */
static inline uint16_t add565(uint16_t dst, uint16_t src) {
    uint32_t r = (dst & 0xF800U) + (src & 0xF800U);
    uint32_t g = (dst & 0x07E0U) + (src & 0x07E0U);
    uint32_t b = (dst & 0x001FU) + (src & 0x001FU);
    if (r > 0xF800U) r = 0xF800U;
    if (g > 0x07E0U) g = 0x07E0U;
    if (b > 0x001FU) b = 0x001FU;
    return (uint16_t)(r | g | b);
}

/* Scale RGB565 brightness by factor (0..255) */
static inline uint16_t dim565(uint16_t c, uint8_t factor) {
    uint32_t f5 = (factor + 4) >> 3;
    uint32_t v = (c | ((uint32_t)c << 16)) & 0x07E0F81FU;
    v = ((v * f5) >> 5) & 0x07E0F81FU;
    return (uint16_t)(v | (v >> 16));
}

uint16_t hsv565(uint8_t h, uint8_t s, uint8_t v);

/* Global offset (for screen shake; automatically clipped to 320x172) */
void gfx_set_offset(int ox, int oy);
void gfx_get_offset(int *ox, int *oy);

/* Fast framebuffer operations */
void gfx_clear(uint16_t *fb, uint16_t color);
void gfx_pixel(uint16_t *fb, int x, int y, uint16_t color);
void gfx_pixel_add(uint16_t *fb, int x, int y, uint16_t color);
void gfx_pixel_blend(uint16_t *fb, int x, int y, uint16_t color, uint8_t alpha);

void gfx_hline(uint16_t *fb, int x, int y, int w, uint16_t color);
void gfx_hline_blend(uint16_t *fb, int x, int y, int w, uint16_t color, uint8_t alpha);
void gfx_vline(uint16_t *fb, int x, int y, int h, uint16_t color);

void gfx_fill_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t color);
void gfx_fill_rect_blend(uint16_t *fb, int x, int y, int w, int h, uint16_t color, uint8_t alpha);
void gfx_draw_rect(uint16_t *fb, int x, int y, int w, int h, uint16_t color);

/* 4x4 Bayer ordered dithered gradients (eliminates RGB565 banding) */
void gfx_grad_v_dither(uint16_t *fb, int x, int y, int w, int h, uint16_t c_top, uint16_t c_bot);
void gfx_grad_h_dither(uint16_t *fb, int x, int y, int w, int h, uint16_t c_left, uint16_t c_right);

void gfx_fill_round_rect(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t color);
void gfx_fill_round_rect_blend(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t color, uint8_t alpha);
void gfx_draw_round_rect(uint16_t *fb, int x, int y, int w, int h, int r, uint16_t color);

void gfx_fill_circle(uint16_t *fb, int cx, int cy, int r, uint16_t color);
void gfx_fill_circle_blend(uint16_t *fb, int cx, int cy, int r, uint16_t color, uint8_t alpha);
void gfx_draw_circle(uint16_t *fb, int cx, int cy, int r, uint16_t color);
void gfx_draw_circle_blend(uint16_t *fb, int cx, int cy, int r, uint16_t color, uint8_t alpha);

/* Radial additive bloom glow disc (intensity 0..255) */
void gfx_glow_disc(uint16_t *fb, int cx, int cy, int r, uint16_t color, uint8_t intensity);
void gfx_ring_glow(uint16_t *fb, int cx, int cy, int r, int thickness, uint16_t color, uint8_t intensity);

void gfx_line(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t color);
void gfx_line_blend(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t color, uint8_t alpha);
void gfx_line_thick(uint16_t *fb, int x0, int y0, int x1, int y1, int thickness, uint16_t color);
void gfx_line_glow(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t core, uint16_t glow);

void gfx_fill_tri(uint16_t *fb, int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color);
void gfx_fill_quad(uint16_t *fb, int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, uint16_t color);

/* 1-byte indexed sprite blit (index 0 = transparent) */
void gfx_blit_sprite(uint16_t *fb, int x, int y, int w, int h, const uint8_t *idx, const uint16_t *pal, int scale, bool flip_x);

/* Crisp 5x7 ASCII font & UI helpers */
int  gfx_text_width(const char *s, int scale);
void gfx_text(uint16_t *fb, int x, int y, const char *s, uint16_t color, int scale);
void gfx_text_shadow(uint16_t *fb, int x, int y, const char *s, uint16_t color, uint16_t shadow, int scale);
void gfx_text_outline(uint16_t *fb, int x, int y, const char *s, uint16_t color, uint16_t outline, int scale);
void gfx_text_center(uint16_t *fb, int cx, int y, const char *s, uint16_t color, int scale);
void gfx_text_center_shadow(uint16_t *fb, int cx, int y, const char *s, uint16_t color, uint16_t shadow, int scale);

/* Chunky glowing arcade score digits */
void gfx_big_number(uint16_t *fb, int cx, int y, uint32_t num, uint16_t fg, uint16_t glow);

/* Rounded pill badge, centered top toast, hold-progress bar, and Game Over card */
void gfx_draw_pill(uint16_t *fb, int x, int y, const char *text, uint16_t bg, uint16_t border, uint16_t fg);
void gfx_draw_toast(uint16_t *fb, const char *text, uint16_t accent, uint8_t alpha);
void gfx_draw_hold_bar(uint16_t *fb, uint8_t progress, uint16_t color);
void gfx_draw_gameover_card(uint16_t *fb, const char *title, uint32_t score, uint32_t best,
                            bool is_new_best, uint16_t accent, uint32_t anim_ms);
