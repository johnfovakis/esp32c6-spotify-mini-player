#include "ws2812_bar.h"

#include <string.h>
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "ws2812_bar";

#define WS2812_RMT_RESOLUTION_HZ 10000000 /* 10 MHz, 1 tick = 100 ns */

/* Spotify Green (#1DB954) scaled to ~20% brightness */
#define SPOTIFY_GREEN_R 6
#define SPOTIFY_GREEN_G 37
#define SPOTIFY_GREEN_B 17

/* Dimmed (~5% brightness) when paused */
#define SPOTIFY_DIM_R   1
#define SPOTIFY_DIM_G   6
#define SPOTIFY_DIM_B   3

static rmt_channel_handle_t s_rmt_chan = NULL;
static rmt_encoder_handle_t s_bytes_encoder = NULL;
static uint8_t s_grb_buf[WS2812_LED_COUNT * 3];

esp_err_t ws2812_bar_init(int gpio_num)
{
    rmt_tx_channel_config_t tx_chan_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .gpio_num = gpio_num,
        .mem_block_symbols = 64,
        .resolution_hz = WS2812_RMT_RESOLUTION_HZ,
        .trans_queue_depth = 4,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&tx_chan_cfg, &s_rmt_chan));

    rmt_bytes_encoder_config_t bytes_enc_cfg = {
        .bit0 = {
            .level0 = 1,
            .duration0 = 4, /* 400 ns */
            .level1 = 0,
            .duration1 = 8, /* 800 ns */
        },
        .bit1 = {
            .level0 = 1,
            .duration0 = 8, /* 800 ns */
            .level1 = 0,
            .duration1 = 4, /* 400 ns */
        },
        .flags.msb_first = 1,
    };
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&bytes_enc_cfg, &s_bytes_encoder));
    ESP_ERROR_CHECK(rmt_enable(s_rmt_chan));

    memset(s_grb_buf, 0, sizeof(s_grb_buf));
    rmt_transmit_config_t tx_cfg = {
        .loop_count = 0,
    };
    ESP_ERROR_CHECK(rmt_transmit(s_rmt_chan, s_bytes_encoder, s_grb_buf, sizeof(s_grb_buf), &tx_cfg));
    ESP_ERROR_CHECK(rmt_tx_wait_all_done(s_rmt_chan, portMAX_DELAY));

    ESP_LOGI(TAG, "WS2812 8-LED bar initialized on GPIO %d", gpio_num);
    return ESP_OK;
}

esp_err_t ws2812_bar_update_progress(uint32_t progress_ms, uint32_t duration_ms,
                                     bool is_playing, bool has_track)
{
    if (!s_rmt_chan || !s_bytes_encoder) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(s_grb_buf, 0, sizeof(s_grb_buf));

    if (has_track && duration_ms > 0) {
        if (progress_ms > duration_ms) {
            progress_ms = duration_ms;
        }
        /* Map progress to 1..8 LEDs */
        int lit_leds = (int)(((uint64_t)progress_ms * WS2812_LED_COUNT) / duration_ms);
        if (lit_leds < 1) {
            lit_leds = 1;
        }
        if (lit_leds > WS2812_LED_COUNT) {
            lit_leds = WS2812_LED_COUNT;
        }

        uint8_t r = is_playing ? SPOTIFY_GREEN_R : SPOTIFY_DIM_R;
        uint8_t g = is_playing ? SPOTIFY_GREEN_G : SPOTIFY_DIM_G;
        uint8_t b = is_playing ? SPOTIFY_GREEN_B : SPOTIFY_DIM_B;

        for (int i = 0; i < lit_leds; i++) {
            s_grb_buf[i * 3 + 0] = g;
            s_grb_buf[i * 3 + 1] = r;
            s_grb_buf[i * 3 + 2] = b;
        }
    }

    rmt_transmit_config_t tx_cfg = {
        .loop_count = 0,
    };
    esp_err_t err = rmt_transmit(s_rmt_chan, s_bytes_encoder, s_grb_buf, sizeof(s_grb_buf), &tx_cfg);
    if (err == ESP_OK) {
        err = rmt_tx_wait_all_done(s_rmt_chan, pdMS_TO_TICKS(100));
    }
    return err;
}
