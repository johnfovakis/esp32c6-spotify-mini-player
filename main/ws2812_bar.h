#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define WS2812_LED_COUNT 8

/**
 * @brief Initialize the 8-LED WS2812 bar on the given GPIO using RMT.
 */
esp_err_t ws2812_bar_init(int gpio_num);

/**
 * @brief Update the 8-LED Spotify progress bar.
 *
 * @param progress_ms Current playback position in ms
 * @param duration_ms Total track duration in ms
 * @param is_playing  True if actively playing, false if paused
 * @param has_track   True if a track is loaded, false if nothing is playing
 */
esp_err_t ws2812_bar_update_progress(uint32_t progress_ms, uint32_t duration_ms,
                                     bool is_playing, bool has_track);
