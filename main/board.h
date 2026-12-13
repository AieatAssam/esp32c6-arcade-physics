#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define SCREEN_W 320
#define SCREEN_H 172
#define SAFE_X   18
#define SAFE_Y   8

typedef struct {
    bool     down;
    bool     pressed;
    bool     released;
    bool     tap;
    bool     double_tap;
    uint32_t hold_ms;
} BtnState;

/**
 * Initialize DMA framebuffers, SPI2 ST7789 IPS LCD, LEDC backlight,
 * BOOT button, RMT WS2812 RGB LED, NVS flash, USB Serial JTAG, and temp sensor.
 */
esp_err_t board_init(void);

/** Returns true if ping-pong double buffering is active. */
bool board_is_double_buffered(void);

/** Returns pointer to the writable 320x172 native little-endian RGB565 backbuffer. */
uint16_t *board_backbuffer(void);

/** Returns pointer to the most recently presented 320x172 framebuffer. */
const uint16_t *board_last_presented_fb(void);

/** Wait for previous DMA frame if needed, present backbuffer, and swap buffers. */
void board_present(void);

/** Wait until any active LCD SPI DMA transfer has completed. */
void board_wait_dma_idle(void);

/** Set LCD backlight brightness percentage (5..100). */
void board_set_backlight(uint8_t pct);

/** Get current LCD backlight brightness percentage. */
uint8_t board_get_backlight(void);

/** Set onboard WS2812 RGB LED color (automatically scaled for pleasant ambient glow). */
void board_led_set(uint8_t r, uint8_t g, uint8_t b);

/** Poll debounced BOOT button (GPIO 9) and optional serial byte command (-1 if none). */
BtnState board_poll_input(uint32_t now_ms, int *serial_cmd);

/** Read on-die chip temperature in Celsius (returns NAN on failure). */
float board_read_temp_c(void);

/** Read persistent best score from NVS namespace "arcade" for given game_id (0..15). */
uint32_t board_highscore_get(uint8_t game_id);

/** Write persistent best score to NVS namespace "arcade" for given game_id (0..15). */
void board_highscore_set(uint8_t game_id, uint32_t score);

/** Write raw bytes cleanly to USB Serial/JTAG (flushing stdout first if needed). */
void board_serial_write_raw(const void *data, size_t len);
