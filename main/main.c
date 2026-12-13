#include <math.h>
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "board.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx.h"
#include "launcher.h"

static const char *TAG = "arcade";

/* Single shared 64 KB static arena for whichever app is currently active */
__attribute__((aligned(16))) uint8_t g_app_arena[APP_ARENA_SIZE];

static const AppDesc *const s_apps[] = {
    &g_app_flap,
    &g_app_dash,
    &g_app_cave,
    &g_app_orbit,
    &g_app_sand,
    &g_app_fluid,
    &g_app_swarm,
    &g_app_wave,
};

#define NUM_APPS ((int)(sizeof(s_apps) / sizeof(s_apps[0])))

static uint32_t fnv1a_fb(const uint16_t *fb) {
    uint32_t h = 2166136261U;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i += 4) {
        h ^= fb[i];
        h *= 16777619U;
    }
    return h;
}

static void dump_frame_serial(void) {
    board_wait_dma_idle();
    const uint16_t *fb = board_last_presented_fb();
    const char hdr[] = "FRAME_BEGIN 320 172\n";
    const char ftr[] = "\nFRAME_END\n";
    board_serial_write_raw(hdr, sizeof(hdr) - 1);
    board_serial_write_raw(fb, SCREEN_W * SCREEN_H * sizeof(uint16_t));
    board_serial_write_raw(ftr, sizeof(ftr) - 1);
}

void app_main(void) {
    ESP_ERROR_CHECK(board_init());

    launcher_init(s_apps, NUM_APPS);
    int active_idx = -1; /* -1 = launcher */
    uint32_t app_frame = 0;

    uint32_t last_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    uint32_t fps_win_ms = last_ms;
    uint32_t fps_frames = 0;
    uint32_t cur_fps = 0;

    ESP_LOGI(TAG, "Arcade+Physics ready (IDF %s, %d modes). Serial: 0=menu 1..8=mode b=tap d=double h=menu r=reset s=status f=frame",
             esp_get_idf_version(), NUM_APPS);

    while (1) {
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
        uint32_t dt_ms = now_ms - last_ms;
        if (dt_ms == 0) dt_ms = 1;
        if (dt_ms > 100) dt_ms = 100;
        last_ms = now_ms;

        int serial_cmd = -1;
        BtnState btn = board_poll_input(now_ms, &serial_cmd);

        /* Handle serial remote control commands */
        if (serial_cmd >= '1' && serial_cmd <= '8') {
            int idx = serial_cmd - '1';
            if (idx < NUM_APPS) {
                active_idx = idx;
                app_frame = 0;
                launcher_set_selected(idx, true);
                memset(g_app_arena, 0, sizeof(g_app_arena));
                s_apps[active_idx]->init(g_app_arena);
                board_led_set(s_apps[active_idx]->led_r, s_apps[active_idx]->led_g, s_apps[active_idx]->led_b);
            }
        } else if (serial_cmd == '0' || serial_cmd == 'h') {
            active_idx = -1;
        } else if (serial_cmd == 'n') {
            if (active_idx < 0) {
                launcher_set_selected((launcher_get_selected() + 1) % NUM_APPS, false);
            } else {
                active_idx = (active_idx + 1) % NUM_APPS;
                app_frame = 0;
                launcher_set_selected(active_idx, true);
                memset(g_app_arena, 0, sizeof(g_app_arena));
                s_apps[active_idx]->init(g_app_arena);
            }
        } else if (serial_cmd == 'p') {
            if (active_idx < 0) {
                launcher_set_selected((launcher_get_selected() + NUM_APPS - 1) % NUM_APPS, false);
            } else {
                active_idx = (active_idx + NUM_APPS - 1) % NUM_APPS;
                app_frame = 0;
                launcher_set_selected(active_idx, true);
                memset(g_app_arena, 0, sizeof(g_app_arena));
                s_apps[active_idx]->init(g_app_arena);
            }
        } else if (serial_cmd == 'r' && active_idx >= 0) {
            app_frame = 0;
            memset(g_app_arena, 0, sizeof(g_app_arena));
            s_apps[active_idx]->init(g_app_arena);
        } else if (serial_cmd == '+') {
            board_set_backlight((uint8_t)(board_get_backlight() + 10));
        } else if (serial_cmd == '-') {
            board_set_backlight((uint8_t)(board_get_backlight() > 15 ? board_get_backlight() - 10 : 5));
        }

        uint16_t *fb = board_backbuffer();
        gfx_set_offset(0, 0);

        if (active_idx < 0) {
            int chosen = launcher_tick(fb, &btn, now_ms, dt_ms);
            if (chosen >= 0 && chosen < NUM_APPS) {
                active_idx = chosen;
                app_frame = 0;
                memset(g_app_arena, 0, sizeof(g_app_arena));
                s_apps[active_idx]->init(g_app_arena);
            }
        } else {
            const AppDesc *app = s_apps[active_idx];
            AppInput ain = {
                .down = btn.down,
                .pressed = btn.pressed,
                .released = btn.released,
                .tap = btn.tap,
                .double_tap = btn.double_tap,
                .hold_ms = btn.hold_ms,
                .dt_ms = dt_ms,
                .frame = app_frame++,
            };

            AppResult res = app->tick(g_app_arena, fb, &ain);

            /* Universal hold-to-exit for physics sims and active games */
            gfx_set_offset(0, 0);
            uint32_t exit_thresh = app->is_game ? 3000U : 1500U;
            uint32_t warn_thresh = app->is_game ? 1800U : 600U;
            if (btn.down && btn.hold_ms >= warn_thresh) {
                uint32_t p = ((btn.hold_ms - warn_thresh) * 255U) / (exit_thresh - warn_thresh);
                if (p >= 255U) {
                    res = APP_RES_EXIT_TO_MENU;
                } else {
                    gfx_draw_hold_bar(fb, (uint8_t)p, app->accent);
                    gfx_text_center(fb, SCREEN_W / 2, 12, "HOLD FOR MENU", rgb565(235, 245, 255), 1);
                }
            }

            if (res == APP_RES_EXIT_TO_MENU) {
                active_idx = -1;
            }
        }

        board_present();

        fps_frames++;
        if (now_ms - fps_win_ms >= 500) {
            cur_fps = (fps_frames * 1000U) / (now_ms - fps_win_ms);
            fps_frames = 0;
            fps_win_ms = now_ms;
        }

        if (serial_cmd == 's') {
            float tc = board_read_temp_c();
            uint32_t csum = fnv1a_fb(board_last_presented_fb());
            const char *mname = (active_idx >= 0) ? s_apps[active_idx]->name : "LAUNCHER";
            printf("STATUS mode=%d name=\"%s\" fps=%lu heap=%lu min=%lu temp=%.1f csum=0x%08lx bl=%u dbl=%d\n",
                   active_idx + 1, mname, (unsigned long)cur_fps,
                   (unsigned long)esp_get_free_heap_size(),
                   (unsigned long)esp_get_minimum_free_heap_size(),
                   isnan(tc) ? 0.0f : tc,
                   (unsigned long)csum,
                   (unsigned)board_get_backlight(),
                   board_is_double_buffered() ? 1 : 0);
            fflush(stdout);
        } else if (serial_cmd == 'f') {
            dump_frame_serial();
        }
    }
}
