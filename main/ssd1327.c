#include "ssd1327.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ssd1327";

#define SSD1327_FB_SIZE ((SSD1327_WIDTH * SSD1327_HEIGHT) / 2)

static spi_device_handle_t s_spi = NULL;
static int s_pin_dc = -1;
static int s_pin_rst = -1;
static uint8_t s_fb[SSD1327_FB_SIZE];

/* Standard 5x7 ASCII font (0x20..0x7E) */
static const uint8_t s_font5x7[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* ''' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7F, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7F}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7E, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, /* 'g' */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3D, 0x00}, /* 'j' */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* 'l' */
    {0x7C, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7C, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7C}, /* 'q' */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3F, 0x44, 0x40, 0x20}, /* 't' */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* 'u' */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* 'v' */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7F, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}, /* '~' */
};

static esp_err_t write_cmd(uint8_t cmd)
{
    gpio_set_level(s_pin_dc, 0);
    spi_transaction_t t = {
        .length = 8,
        .tx_buffer = &cmd,
    };
    return spi_device_polling_transmit(s_spi, &t);
}

static esp_err_t write_data(const uint8_t *data, size_t len)
{
    if (len == 0) {
        return ESP_OK;
    }
    gpio_set_level(s_pin_dc, 1);
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
    };
    return spi_device_polling_transmit(s_spi, &t);
}

esp_err_t ssd1327_init(const ssd1327_config_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    s_pin_dc = cfg->pin_dc;
    s_pin_rst = cfg->pin_rst;

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << s_pin_dc) | (1ULL << s_pin_rst),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    spi_bus_config_t buscfg = {
        .mosi_io_num = cfg->pin_mosi,
        .miso_io_num = -1,
        .sclk_io_num = cfg->pin_sclk,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SSD1327_FB_SIZE + 64,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 10 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = cfg->pin_cs,
        .queue_size = 4,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &devcfg, &s_spi));

    /* Hardware reset */
    gpio_set_level(s_pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(s_pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(s_pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Waveshare 1.5" OLED (SSD1327) initialization sequence */
    static const uint8_t init_cmds[] = {
        0xAE,       /* Display OFF */
        0x15, 0x00, 0x3F, /* Set Column Address: 0..63 (128px) */
        0x75, 0x00, 0x7F, /* Set Row Address: 0..127 */
        0x81, 0x80, /* Set Contrast Control */
        0xA0, 0x51, /* Set Re-map */
        0xA1, 0x00, /* Set Display Start Line */
        0xA2, 0x00, /* Set Display Offset */
        0xA4,       /* Normal Display */
        0xA8, 0x7F, /* Set Multiplex Ratio: 128MUX */
        0xB1, 0xF1, /* Set Phase Length */
        0xB3, 0x00, /* Set Front Clock Divider */
        0xAB, 0x01, /* Enable Internal VDD Regulator */
        0xB6, 0x0F, /* Set Second Pre-charge Period */
        0xBE, 0x0F, /* Set VCOMH */
        0xBC, 0x08, /* Set Pre-charge Voltage */
        0xD5, 0x62, /* Function Selection B */
        0xFD, 0x12, /* Unlock Commands */
    };

    for (size_t i = 0; i < sizeof(init_cmds); i++) {
        ESP_ERROR_CHECK(write_cmd(init_cmds[i]));
    }

    ssd1327_clear(0);
    ESP_ERROR_CHECK(ssd1327_flush());
    ESP_ERROR_CHECK(write_cmd(0xAF)); /* Display ON */

    ESP_LOGI(TAG, "SSD1327 initialized (CS=%d, SCLK=%d, MOSI=%d, DC=%d, RST=%d)",
             cfg->pin_cs, cfg->pin_sclk, cfg->pin_mosi, cfg->pin_dc, cfg->pin_rst);
    return ESP_OK;
}

void ssd1327_clear(uint8_t gray)
{
    uint8_t g = gray & 0x0F;
    memset(s_fb, (uint8_t)((g << 4) | g), sizeof(s_fb));
}

void ssd1327_draw_pixel(int x, int y, uint8_t gray)
{
    if (x < 0 || x >= SSD1327_WIDTH || y < 0 || y >= SSD1327_HEIGHT) {
        return;
    }
    uint8_t g = gray & 0x0F;
    size_t idx = (size_t)y * (SSD1327_WIDTH / 2) + (size_t)(x >> 1);
    if ((x & 1) == 0) {
        s_fb[idx] = (s_fb[idx] & 0x0F) | (uint8_t)(g << 4);
    } else {
        s_fb[idx] = (s_fb[idx] & 0xF0) | g;
    }
}

void ssd1327_fill_rect(int x, int y, int w, int h, uint8_t gray)
{
    for (int row = y; row < y + h; row++) {
        for (int col = x; col < x + w; col++) {
            ssd1327_draw_pixel(col, row, gray);
        }
    }
}

void ssd1327_draw_rect(int x, int y, int w, int h, uint8_t gray)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    ssd1327_draw_hline(x, y, w, gray);
    ssd1327_draw_hline(x, y + h - 1, w, gray);
    for (int row = y; row < y + h; row++) {
        ssd1327_draw_pixel(x, row, gray);
        ssd1327_draw_pixel(x + w - 1, row, gray);
    }
}

void ssd1327_draw_hline(int x, int y, int w, uint8_t gray)
{
    for (int col = x; col < x + w; col++) {
        ssd1327_draw_pixel(col, y, gray);
    }
}

void ssd1327_draw_char(int x, int y, char c, uint8_t gray, uint8_t scale)
{
    if (scale == 0) {
        scale = 1;
    }
    uint8_t uc = (uint8_t)c;
    if (uc < 0x20 || uc > 0x7E) {
        uc = '?';
    }
    const uint8_t *glyph = s_font5x7[uc - 0x20];
    for (int col = 0; col < 5; col++) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; row++) {
            if (bits & (1 << row)) {
                if (scale == 1) {
                    ssd1327_draw_pixel(x + col, y + row, gray);
                } else {
                    ssd1327_fill_rect(x + col * scale, y + row * scale, scale, scale, gray);
                }
            }
        }
    }
}

void ssd1327_draw_text(int x, int y, const char *str, uint8_t gray, uint8_t scale)
{
    if (!str) {
        return;
    }
    if (scale == 0) {
        scale = 1;
    }
    int step = 6 * scale;
    int cx = x;
    while (*str) {
        if (cx + 5 * scale > 0 && cx < SSD1327_WIDTH) {
            ssd1327_draw_char(cx, y, *str, gray, scale);
        }
        cx += step;
        str++;
    }
}

int ssd1327_text_width(const char *str, uint8_t scale)
{
    if (!str || !*str) {
        return 0;
    }
    if (scale == 0) {
        scale = 1;
    }
    size_t len = strlen(str);
    return (int)(len * 6 * scale - scale);
}

void ssd1327_draw_text_centered(int y, const char *str, uint8_t gray, uint8_t scale)
{
    int w = ssd1327_text_width(str, scale);
    int x = (SSD1327_WIDTH - w) / 2;
    ssd1327_draw_text(x, y, str, gray, scale);
}

void ssd1327_draw_text_clipped(int x, int y, const char *str, uint8_t gray, uint8_t scale,
                               int clip_x0, int clip_x1)
{
    if (!str || clip_x0 >= clip_x1) {
        return;
    }
    if (scale == 0) {
        scale = 1;
    }
    int step = 6 * scale;
    int cx = x;
    while (*str) {
        if (cx + 5 * scale > clip_x0 && cx < clip_x1) {
            uint8_t uc = (uint8_t)*str;
            if (uc < 0x20 || uc > 0x7E) {
                uc = '?';
            }
            const uint8_t *glyph = s_font5x7[uc - 0x20];
            for (int col = 0; col < 5; col++) {
                uint8_t bits = glyph[col];
                for (int row = 0; row < 7; row++) {
                    if (bits & (1 << row)) {
                        for (int sy = 0; sy < scale; sy++) {
                            for (int sx = 0; sx < scale; sx++) {
                                int px = cx + col * scale + sx;
                                int py = y + row * scale + sy;
                                if (px >= clip_x0 && px < clip_x1) {
                                    ssd1327_draw_pixel(px, py, gray);
                                }
                            }
                        }
                    }
                }
            }
        }
        cx += step;
        str++;
    }
}

void ssd1327_draw_bitmap_4bit(int x, int y, int w, int h, const uint8_t *pixels)
{
    if (!pixels || w <= 0 || h <= 0) {
        return;
    }
    for (int row = 0; row < h; row++) {
        for (int col = 0; col < w; col++) {
            ssd1327_draw_pixel(x + col, y + row, pixels[row * w + col]);
        }
    }
}

esp_err_t ssd1327_flush(void)
{
    ESP_ERROR_CHECK(write_cmd(0x15));
    ESP_ERROR_CHECK(write_cmd(0x00));
    ESP_ERROR_CHECK(write_cmd(0x3F));
    ESP_ERROR_CHECK(write_cmd(0x75));
    ESP_ERROR_CHECK(write_cmd(0x00));
    ESP_ERROR_CHECK(write_cmd(0x7F));
    return write_data(s_fb, sizeof(s_fb));
}
