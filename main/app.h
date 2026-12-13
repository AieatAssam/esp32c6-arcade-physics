#pragma once

#include <stdbool.h>
#include <stdint.h>

#define APP_ARENA_SIZE (64 * 1024)

typedef struct {
    bool     down;        /* button currently held (or momentary serial trigger) */
    bool     pressed;     /* rising edge (press started) */
    bool     released;    /* falling edge */
    bool     tap;         /* clean short tap completed (or serial 'b' trigger) */
    bool     double_tap;  /* double-tap completed (or serial 'd' trigger) */
    uint32_t hold_ms;     /* continuous hold duration in ms */
    uint32_t dt_ms;       /* frame delta in ms */
    uint32_t frame;       /* monotonic frame counter inside active app */
} AppInput;

typedef enum {
    APP_RES_CONTINUE = 0,
    APP_RES_EXIT_TO_MENU = 1,
} AppResult;

typedef struct {
    uint8_t     id;
    const char *name;
    const char *tagline;
    bool        is_game;
    uint16_t    accent;
    uint8_t     led_r;
    uint8_t     led_g;
    uint8_t     led_b;
    void      (*init)(void *arena);
    AppResult (*tick)(void *arena, uint16_t *fb, const AppInput *in);
    void      (*draw_preview)(uint16_t *fb, int rx, int ry, int rw, int rh, uint32_t t_ms);
} AppDesc;

extern uint8_t g_app_arena[APP_ARENA_SIZE];

/* Games */
extern const AppDesc g_app_flap;
extern const AppDesc g_app_dash;
extern const AppDesc g_app_cave;
extern const AppDesc g_app_orbit;

/* Physics Simulations */
extern const AppDesc g_app_sand;
extern const AppDesc g_app_fluid;
extern const AppDesc g_app_swarm;
extern const AppDesc g_app_wave;
