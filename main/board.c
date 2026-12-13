#include "board.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/rmt_tx.h"
#include "driver/spi_master.h"
#include "driver/temperature_sensor.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "board";

/* Waveshare ESP32-C6-LCD-1.47 verified pinout */
#define PIN_SD_CS    4
#define PIN_LCD_MOSI 6
#define PIN_LCD_SCLK 7
#define PIN_WS2812   8
#define PIN_BOOT_BTN 9
#define PIN_LCD_CS   14
#define PIN_LCD_DC   15
#define PIN_LCD_RST  21
#define PIN_LCD_BL   22

#define LCD_PIXEL_CLK_HZ (40 * 1000 * 1000)
#define FB_BYTES         (SCREEN_W * SCREEN_H * sizeof(uint16_t))

static uint16_t *s_fb[2] = {NULL, NULL};
static int       s_back_idx = 0;
static int       s_last_idx = 0;
static bool      s_dma_busy = false;

static esp_lcd_panel_io_handle_t s_io = NULL;
static esp_lcd_panel_handle_t    s_panel = NULL;
static SemaphoreHandle_t         s_dma_done = NULL;

static rmt_channel_handle_t s_led_chan = NULL;
static rmt_encoder_handle_t s_led_enc = NULL;
static uint8_t              s_led_grb[3] = {0, 0, 0};
static uint8_t              s_last_r = 255, s_last_g = 255, s_last_b = 255;

static temperature_sensor_handle_t s_tsens = NULL;
static uint8_t                     s_bl_pct = 65;

static bool IRAM_ATTR on_color_trans_done(esp_lcd_panel_io_handle_t io,
                                          esp_lcd_panel_io_event_data_t *edata,
                                          void *user_ctx) {
    (void)io;
    (void)edata;
    (void)user_ctx;
    BaseType_t hpw = pdFALSE;
    if (s_dma_done) {
        xSemaphoreGiveFromISR(s_dma_done, &hpw);
    }
    return hpw == pdTRUE;
}

esp_err_t board_init(void) {
    /* 1. Allocate ping-pong DMA framebuffers BEFORE any drivers/NVS fragment SRAM */
    s_fb[0] = (uint16_t *)heap_caps_calloc(SCREEN_W * SCREEN_H, sizeof(uint16_t),
                                           MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_fb[0]) {
        ESP_LOGE(TAG, "Failed to allocate primary framebuffer");
        return ESP_ERR_NO_MEM;
    }
    s_fb[1] = (uint16_t *)heap_caps_calloc(SCREEN_W * SCREEN_H, sizeof(uint16_t),
                                           MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    /* 2. Pre-init GPIOs: keep backlight off and deselect microSD on shared SPI2 */
    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << PIN_LCD_BL) | (1ULL << PIN_SD_CS),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&out_cfg));
    gpio_set_level(PIN_LCD_BL, 0);
    gpio_set_level(PIN_SD_CS, 1);

    /* 3. BOOT button (GPIO 9, pull-up, active-LOW) */
    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << PIN_BOOT_BTN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn_cfg));

    /* 4. SPI2 + ST7789 IPS panel */
    s_dma_done = xSemaphoreCreateBinary();
    if (!s_dma_done) {
        return ESP_ERR_NO_MEM;
    }

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = FB_BYTES,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_LCD_CS,
        .dc_gpio_num = PIN_LCD_DC,
        .spi_mode = 0,
        .pclk_hz = LCD_PIXEL_CLK_HZ,
        .trans_queue_depth = 1,
        .on_color_trans_done = on_color_trans_done,
        .user_ctx = NULL,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &s_io));

    esp_lcd_panel_dev_config_t dev_cfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(s_io, &dev_cfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(s_panel, 0, 34));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(s_panel, true, false));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    /* Clear screen before turning backlight on */
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, SCREEN_W, SCREEN_H, s_fb[0]));
    xSemaphoreTake(s_dma_done, pdMS_TO_TICKS(1000));

    /* 5. Backlight PWM (LEDC) */
    gpio_reset_pin(PIN_LCD_BL);
    ledc_timer_config_t bl_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&bl_timer));

    ledc_channel_config_t bl_chan = {
        .gpio_num = PIN_LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&bl_chan));
    board_set_backlight(65);

    /* 6. WS2812 RGB LED via RMT */
    rmt_tx_channel_config_t led_cfg = {
        .gpio_num = PIN_WS2812,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10000000, /* 10 MHz: 1 tick = 100 ns */
        .mem_block_symbols = 48,
        .trans_queue_depth = 1,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&led_cfg, &s_led_chan));

    rmt_bytes_encoder_config_t enc_cfg = {
        .bit0 = {.duration0 = 3, .level0 = 1, .duration1 = 9, .level1 = 0},
        .bit1 = {.duration0 = 9, .level0 = 1, .duration1 = 3, .level1 = 0},
        .flags = {.msb_first = 1},
    };
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&enc_cfg, &s_led_enc));
    ESP_ERROR_CHECK(rmt_enable(s_led_chan));
    board_led_set(0, 200, 255);

    /* 7. NVS flash for persistent high scores */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    /* 8. On-die temperature sensor */
    temperature_sensor_config_t tsens_cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&tsens_cfg, &s_tsens) == ESP_OK) {
        temperature_sensor_enable(s_tsens);
    }

    /* 9. USB Serial JTAG interrupt-driven driver + route VFS through driver */
    usb_serial_jtag_driver_config_t usj_cfg = {
        .tx_buffer_size = 2048,
        .rx_buffer_size = 256,
    };
    if (usb_serial_jtag_driver_install(&usj_cfg) == ESP_OK) {
        usb_serial_jtag_vfs_use_driver();
    }

    ESP_LOGI(TAG, "Display 320x172 ST7789 ready (%s), free heap=%lu min=%lu",
             s_fb[1] ? "double-buffered" : "single-buffered",
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size());

    return ESP_OK;
}

bool board_is_double_buffered(void) {
    return s_fb[1] != NULL;
}

uint16_t *board_backbuffer(void) {
    return s_fb[s_back_idx];
}

const uint16_t *board_last_presented_fb(void) {
    return s_fb[s_last_idx];
}

void board_wait_dma_idle(void) {
    if (s_dma_busy) {
        xSemaphoreTake(s_dma_done, pdMS_TO_TICKS(1000));
        s_dma_busy = false;
    }
}

void board_present(void) {
    board_wait_dma_idle();
    s_last_idx = s_back_idx;
    s_dma_busy = true;
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, SCREEN_W, SCREEN_H, s_fb[s_back_idx]);
    if (s_fb[1]) {
        s_back_idx ^= 1;
    } else {
        board_wait_dma_idle();
    }
}

void board_set_backlight(uint8_t pct) {
    if (pct < 5) pct = 5;
    if (pct > 100) pct = 100;
    s_bl_pct = pct;
    uint32_t duty = ((uint32_t)pct * 1023U) / 100U;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

uint8_t board_get_backlight(void) {
    return s_bl_pct;
}

void board_led_set(uint8_t r, uint8_t g, uint8_t b) {
    if (!s_led_chan || !s_led_enc) return;
    /* Scale down max brightness (~14%) for a refined ambient glow */
    uint8_t sr = (uint8_t)(((uint16_t)r * 36U) >> 8);
    uint8_t sg = (uint8_t)(((uint16_t)g * 36U) >> 8);
    uint8_t sb = (uint8_t)(((uint16_t)b * 36U) >> 8);
    if (sr == s_last_r && sg == s_last_g && sb == s_last_b) {
        return;
    }
    rmt_tx_wait_all_done(s_led_chan, 20);
    s_last_r = sr;
    s_last_g = sg;
    s_last_b = sb;
    s_led_grb[0] = sg;
    s_led_grb[1] = sr;
    s_led_grb[2] = sb;
    rmt_transmit_config_t tx_cfg = {.loop_count = 0, .flags = {.eot_level = 0}};
    rmt_transmit(s_led_chan, s_led_enc, s_led_grb, sizeof(s_led_grb), &tx_cfg);
}

BtnState board_poll_input(uint32_t now_ms, int *serial_cmd) {
    static bool     s_debounced_down = false;
    static bool     s_raw_last = false;
    static uint32_t s_raw_change_ms = 0;
    static uint32_t s_press_start_ms = 0;
    static uint32_t s_last_tap_ms = 0;

    BtnState out = {0};

    /* Read non-blocking serial command if available */
    int cmd = -1;
    uint8_t ch = 0;
    if (usb_serial_jtag_read_bytes(&ch, 1, 0) > 0) {
        cmd = (int)ch;
    }
    if (serial_cmd) {
        *serial_cmd = cmd;
    }

    /* Debounce GPIO 9 (active LOW) */
    bool raw_down = (gpio_get_level(PIN_BOOT_BTN) == 0);
    if (raw_down != s_raw_last) {
        s_raw_last = raw_down;
        s_raw_change_ms = now_ms;
    }
    if ((now_ms - s_raw_change_ms) >= 20 && raw_down != s_debounced_down) {
        s_debounced_down = raw_down;
        if (s_debounced_down) {
            out.pressed = true;
            s_press_start_ms = now_ms;
        } else {
            out.released = true;
            uint32_t held = now_ms - s_press_start_ms;
            if (held < 420) {
                out.tap = true;
                if (s_last_tap_ms != 0 && (now_ms - s_last_tap_ms) <= 360) {
                    out.double_tap = true;
                    s_last_tap_ms = 0;
                } else {
                    s_last_tap_ms = now_ms;
                }
            }
        }
    }

    out.down = s_debounced_down;
    if (s_debounced_down) {
        out.hold_ms = now_ms - s_press_start_ms;
    }

    /* Inject virtual button triggers from serial for automated/keyboard control */
    if (cmd == 'b' || cmd == ' ') {
        out.pressed = true;
        out.down = true;
        out.tap = true;
    } else if (cmd == 'd') {
        out.double_tap = true;
    }

    return out;
}

float board_read_temp_c(void) {
    float t = NAN;
    if (s_tsens) {
        temperature_sensor_get_celsius(s_tsens, &t);
    }
    return t;
}

uint32_t board_highscore_get(uint8_t game_id) {
    nvs_handle_t h;
    uint32_t val = 0;
    char key[12];
    snprintf(key, sizeof(key), "hi_%u", (unsigned)game_id);
    if (nvs_open("arcade", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, key, &val);
        nvs_close(h);
    }
    return val;
}

void board_highscore_set(uint8_t game_id, uint32_t score) {
    nvs_handle_t h;
    char key[12];
    snprintf(key, sizeof(key), "hi_%u", (unsigned)game_id);
    if (nvs_open("arcade", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u32(h, key, score);
        nvs_commit(h);
        nvs_close(h);
    }
}

void board_serial_write_raw(const void *data, size_t len) {
    fflush(stdout);
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));
    const uint8_t *p = (const uint8_t *)data;
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 1024) chunk = 1024;
        int n = usb_serial_jtag_write_bytes(p + sent, chunk, pdMS_TO_TICKS(200));
        if (n > 0) {
            sent += (size_t)n;
        } else {
            vTaskDelay(1);
        }
    }
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(200));
}
