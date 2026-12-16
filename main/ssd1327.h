#pragma once

#include <stdint.h>
#include "esp_err.h"

#define SSD1327_WIDTH   128
#define SSD1327_HEIGHT  128

typedef struct {
    int pin_cs;
    int pin_sclk;
    int pin_mosi;
    int pin_dc;
    int pin_rst;
} ssd1327_config_t;

/**
 * @brief Initialize the SSD1327 128x128 4-bit grayscale OLED over 4-wire SPI.
 */
esp_err_t ssd1327_init(const ssd1327_config_t *cfg);

/**
 * @brief Fill the entire framebuffer with a 4-bit grayscale level (0..15).
 */
void ssd1327_clear(uint8_t gray);

/**
 * @brief Set a single pixel in the framebuffer (gray: 0..15).
 */
void ssd1327_draw_pixel(int x, int y, uint8_t gray);

/**
 * @brief Draw a filled rectangle.
 */
void ssd1327_fill_rect(int x, int y, int w, int h, uint8_t gray);

/**
 * @brief Draw an outlined rectangle.
 */
void ssd1327_draw_rect(int x, int y, int w, int h, uint8_t gray);

/**
 * @brief Draw a horizontal line.
 */
void ssd1327_draw_hline(int x, int y, int w, uint8_t gray);

/**
 * @brief Draw a single ASCII character using the built-in 5x7 font.
 */
void ssd1327_draw_char(int x, int y, char c, uint8_t gray, uint8_t scale);

/**
 * @brief Draw a null-terminated ASCII string.
 */
void ssd1327_draw_text(int x, int y, const char *str, uint8_t gray, uint8_t scale);

/**
 * @brief Draw a null-terminated ASCII string horizontally centered on the 128px screen.
 */
void ssd1327_draw_text_centered(int y, const char *str, uint8_t gray, uint8_t scale);

/**
 * @brief Return the pixel width of a string for a given scale.
 */
int ssd1327_text_width(const char *str, uint8_t scale);

/**
 * @brief Draw a null-terminated ASCII string clipped horizontally to [clip_x0, clip_x1).
 */
void ssd1327_draw_text_clipped(int x, int y, const char *str, uint8_t gray, uint8_t scale,
                               int clip_x0, int clip_x1);

/**
 * @brief Draw a 4-bit grayscale bitmap (one byte per pixel, 0..15).
 */
void ssd1327_draw_bitmap_4bit(int x, int y, int w, int h, const uint8_t *pixels);

/**
 * @brief Flush the framebuffer to the SSD1327 display over SPI.
 */
esp_err_t ssd1327_flush(void);
