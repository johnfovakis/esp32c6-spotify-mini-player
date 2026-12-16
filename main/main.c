#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_crt_bundle.h"
#include "nvs_flash.h"

#include "cJSON.h"
#include "mbedtls/base64.h"

#include "ssd1327.h"
#include "jpeg_decoder.h"
#include "ws2812_bar.h"

/* ===================== USER CONFIGURATION ===================== */
/* Loaded from .env at build time (see .env.example) */
#ifndef WIFI_SSID
#define WIFI_SSID               ""
#endif
#ifndef WIFI_PASS
#define WIFI_PASS               ""
#endif
#ifndef SPOTIFY_CLIENT_ID
#define SPOTIFY_CLIENT_ID       ""
#endif
#ifndef SPOTIFY_CLIENT_SECRET
#define SPOTIFY_CLIENT_SECRET   ""
#endif
#ifndef SPOTIFY_REFRESH_TOKEN
#define SPOTIFY_REFRESH_TOKEN   ""
#endif
/* ============================================================== */

/* Hardware Pinout (Waveshare ESP32-C6-Zero) */
#define OLED_PIN_CS             0
#define OLED_PIN_SCLK           1
#define OLED_PIN_MOSI           2
#define OLED_PIN_DC             3
#define OLED_PIN_RST            5

#define WS2812_PIN_DIN          14

/* Playback Control Push Buttons (Active-Low with Internal Pull-Up) */
#define BTN_PIN_PREV            18
#define BTN_PIN_PLAY_PAUSE      19
#define BTN_PIN_NEXT            20
#define BTN_DEBOUNCE_MS         250

/* Album Art Display Size (56x56 4-bit grayscale) */
#define ART_SIZE                56

/* Spotify API & Polling Settings */
#define SPOTIFY_TOKEN_URL       "https://accounts.spotify.com/api/token"
#define SPOTIFY_CURRENT_URL     "https://api.spotify.com/v1/me/player/currently-playing"
#define SPOTIFY_PREV_URL        "https://api.spotify.com/v1/me/player/previous"
#define SPOTIFY_NEXT_URL        "https://api.spotify.com/v1/me/player/next"
#define SPOTIFY_PAUSE_URL       "https://api.spotify.com/v1/me/player/pause"
#define SPOTIFY_PLAY_URL        "https://api.spotify.com/v1/me/player/play"

#define SPOTIFY_POLL_MS         3000
#define HTTP_RESP_MAX_SIZE      (32 * 1024)
#define ART_HTTP_MAX_SIZE       (32 * 1024)

static const char *TAG = "spotify_player";

/* Wi-Fi synchronization */
static EventGroupHandle_t s_wifi_event_group;
#define WIFI_CONNECTED_BIT      BIT0

/* Shared Player State */
typedef struct {
    bool wifi_connected;
    bool has_track;
    bool is_playing;
    bool has_art;
    char track_id[64];
    char title[128];
    char artist[128];
    uint32_t progress_ms;
    uint32_t duration_ms;
    int64_t last_sync_us;
    uint8_t art[ART_SIZE * ART_SIZE];
} player_state_t;

static player_state_t s_player = {0};
static SemaphoreHandle_t s_state_mutex = NULL;
static SemaphoreHandle_t s_api_mutex = NULL;
static SemaphoreHandle_t s_poll_wakeup_sem = NULL;

/* Spotify OAuth Token State (protected by s_api_mutex) */
static char s_access_token[512] = {0};
static int64_t s_token_expiry_us = 0;

/* Track ID whose album art is currently cached */
static char s_loaded_art_track_id[64] = {0};

/* Dynamic HTTP Response Buffer */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
    size_t max_size;
} http_buf_t;

/* -------------------- Wi-Fi Event Handler -------------------- */
static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_player.wifi_connected = false;
            xSemaphoreGive(s_state_mutex);
        }
        ESP_LOGW(TAG, "Wi-Fi disconnected, reconnecting...");
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Connected! IP: " IPSTR, IP2STR(&event->ip_info.ip));
        if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_player.wifi_connected = true;
            xSemaphoreGive(s_state_mutex);
        }
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_sta(void)
{
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_config = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    strncpy((char *)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, WIFI_PASS, sizeof(wifi_config.sta.password) - 1);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
}

/* -------------------- HTTP Client Helpers -------------------- */
static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    http_buf_t *buf = (http_buf_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && buf && evt->data_len > 0) {
        size_t max_sz = buf->max_size ? buf->max_size : HTTP_RESP_MAX_SIZE;
        size_t needed = buf->len + evt->data_len + 1;
        if (needed > max_sz) {
            ESP_LOGW(TAG, "HTTP response exceeded %u bytes, truncating", (unsigned)max_sz);
            return ESP_OK;
        }
        if (needed > buf->cap) {
            size_t new_cap = buf->cap ? buf->cap * 2 : 2048;
            while (new_cap < needed) {
                new_cap *= 2;
            }
            if (new_cap > max_sz) {
                new_cap = max_sz;
            }
            char *tmp = realloc(buf->data, new_cap);
            if (!tmp) {
                ESP_LOGE(TAG, "Failed to realloc HTTP buffer");
                return ESP_FAIL;
            }
            buf->data = tmp;
            buf->cap = new_cap;
        }
        memcpy(buf->data + buf->len, evt->data, evt->data_len);
        buf->len += evt->data_len;
        buf->data[buf->len] = '\0';
    }
    return ESP_OK;
}

/* Convert UTF-8 string to printable ASCII in-place/dest buffer for 5x7 font */
static void sanitize_ascii(const char *src, char *dst, size_t dst_size)
{
    if (!src || dst_size == 0) {
        return;
    }
    size_t i = 0;
    const unsigned char *p = (const unsigned char *)src;
    while (*p && i < dst_size - 1) {
        if (*p >= 0x20 && *p <= 0x7E) {
            dst[i++] = (char)*p;
            p++;
        } else if (*p >= 0xC0) {
            /* Skip multi-byte UTF-8 sequence and emit '?' once */
            dst[i++] = '?';
            p++;
            while ((*p & 0xC0) == 0x80) {
                p++;
            }
        } else {
            p++;
        }
    }
    dst[i] = '\0';
}

/* -------------------- Album Art JPEG Decode & Resize -------------------- */
static bool decode_jpeg_to_art(const uint8_t *jpg_data, size_t jpg_size, uint8_t *out_art_4bit)
{
    esp_jpeg_image_cfg_t jpeg_cfg = {
        .indata = (uint8_t *)jpg_data,
        .indata_size = (uint32_t)jpg_size,
        .out_format = JPEG_IMAGE_FORMAT_RGB888,
        .out_scale = JPEG_IMAGE_SCALE_0,
    };

    esp_jpeg_image_output_t out_img = {0};
    esp_err_t err = esp_jpeg_get_image_info(&jpeg_cfg, &out_img);
    if (err != ESP_OK || out_img.width == 0 || out_img.height == 0) {
        ESP_LOGE(TAG, "esp_jpeg_get_image_info failed: %s (0x%x), dim=%ux%u",
                 esp_err_to_name(err), err, out_img.width, out_img.height);
        return false;
    }

    if (out_img.width > 256 || out_img.height > 256) {
        jpeg_cfg.out_scale = JPEG_IMAGE_SCALE_1_4;
    } else if (out_img.width > 128 || out_img.height > 128) {
        jpeg_cfg.out_scale = JPEG_IMAGE_SCALE_1_2;
    }

    if (jpeg_cfg.out_scale != JPEG_IMAGE_SCALE_0) {
        err = esp_jpeg_get_image_info(&jpeg_cfg, &out_img);
        if (err != ESP_OK || out_img.output_len == 0) {
            ESP_LOGE(TAG, "esp_jpeg_get_image_info (scaled) failed: %s", esp_err_to_name(err));
            return false;
        }
    }

    uint8_t *rgb_buf = malloc(out_img.output_len);
    if (!rgb_buf) {
        ESP_LOGE(TAG, "Out of memory for RGB888 buffer (%u bytes)", (unsigned)out_img.output_len);
        return false;
    }

    jpeg_cfg.outbuf = rgb_buf;
    jpeg_cfg.outbuf_size = (uint32_t)out_img.output_len;

    err = esp_jpeg_decode(&jpeg_cfg, &out_img);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_jpeg_decode failed: %s (0x%x)", esp_err_to_name(err), err);
        free(rgb_buf);
        return false;
    }

    ESP_LOGI(TAG, "JPEG decoded: %ux%u (%u bytes)",
             out_img.width, out_img.height, (unsigned)out_img.output_len);

    uint16_t src_w = out_img.width;
    uint16_t src_h = out_img.height;

    if (src_w >= ART_SIZE && src_h >= ART_SIZE) {
        for (int dy = 0; dy < ART_SIZE; dy++) {
            int y0 = (dy * src_h) / ART_SIZE;
            int y1 = ((dy + 1) * src_h) / ART_SIZE;
            if (y1 <= y0) y1 = y0 + 1;
            for (int dx = 0; dx < ART_SIZE; dx++) {
                int x0 = (dx * src_w) / ART_SIZE;
                int x1 = ((dx + 1) * src_w) / ART_SIZE;
                if (x1 <= x0) x1 = x0 + 1;

                uint32_t sum = 0;
                uint32_t cnt = 0;
                for (int sy = y0; sy < y1; sy++) {
                    const uint8_t *row = rgb_buf + ((size_t)sy * src_w + x0) * 3;
                    for (int sx = x0; sx < x1; sx++) {
                        uint32_t lum = (77U * row[0] + 150U * row[1] + 29U * row[2]) >> 8;
                        sum += lum;
                        cnt++;
                        row += 3;
                    }
                }
                uint8_t y8 = cnt ? (uint8_t)(sum / cnt) : 0;
                out_art_4bit[dy * ART_SIZE + dx] = y8 >> 4;
            }
        }
    } else {
        for (int dy = 0; dy < ART_SIZE; dy++) {
            int sy = (dy * src_h) / ART_SIZE;
            for (int dx = 0; dx < ART_SIZE; dx++) {
                int sx = (dx * src_w) / ART_SIZE;
                const uint8_t *px = rgb_buf + ((size_t)sy * src_w + sx) * 3;
                uint32_t lum = (77U * px[0] + 150U * px[1] + 29U * px[2]) >> 8;
                out_art_4bit[dy * ART_SIZE + dx] = (uint8_t)(lum >> 4);
            }
        }
    }

    free(rgb_buf);
    return true;
}

static bool fetch_and_decode_album_art(const char *url, uint8_t *out_art_4bit)
{
    if (!url || url[0] == '\0') {
        ESP_LOGW(TAG, "Album art URL is empty");
        return false;
    }

    ESP_LOGI(TAG, "Downloading album art: %s", url);

    char *jpg_buf = malloc(ART_HTTP_MAX_SIZE);
    if (!jpg_buf) {
        ESP_LOGE(TAG, "Failed to allocate %d bytes for album art", ART_HTTP_MAX_SIZE);
        return false;
    }

    http_buf_t resp = {
        .data = jpg_buf,
        .len = 0,
        .cap = ART_HTTP_MAX_SIZE,
        .max_size = ART_HTTP_MAX_SIZE,
    };
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = false,
        .max_redirection_count = 5,
        .buffer_size = 4096,
        .timeout_ms = 10000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGE(TAG, "esp_http_client_init failed for album art");
        free(resp.data);
        return false;
    }

    bool ok = false;
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        int status = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "Album art HTTP %d, downloaded %u bytes", status, (unsigned)resp.len);
        if (status == 200 && resp.data && resp.len > 0) {
            ok = decode_jpeg_to_art((const uint8_t *)resp.data, resp.len, out_art_4bit);
        } else {
            ESP_LOGE(TAG, "Album art download failed: HTTP %d, len=%u", status, (unsigned)resp.len);
        }
    } else {
        ESP_LOGE(TAG, "Album art HTTP GET failed: %s (0x%x)", esp_err_to_name(err), err);
    }

    esp_http_client_cleanup(client);
    free(resp.data);
    return ok;
}

/* -------------------- Spotify Web API -------------------- */
static bool spotify_refresh_access_token(void)
{
    char creds[256];
    snprintf(creds, sizeof(creds), "%s:%s", SPOTIFY_CLIENT_ID, SPOTIFY_CLIENT_SECRET);

    unsigned char b64_creds[384];
    size_t b64_len = 0;
    if (mbedtls_base64_encode(b64_creds, sizeof(b64_creds), &b64_len,
                              (const unsigned char *)creds, strlen(creds)) != 0) {
        ESP_LOGE(TAG, "Base64 encode failed");
        return false;
    }
    b64_creds[b64_len] = '\0';

    char auth_header[420];
    snprintf(auth_header, sizeof(auth_header), "Basic %s", (char *)b64_creds);

    char post_body[512];
    snprintf(post_body, sizeof(post_body),
             "grant_type=refresh_token&refresh_token=%s", SPOTIFY_REFRESH_TOKEN);

    http_buf_t resp = {
        .max_size = HTTP_RESP_MAX_SIZE,
    };
    esp_http_client_config_t config = {
        .url = SPOTIFY_TOKEN_URL,
        .method = HTTP_METHOD_POST,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 10000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return false;
    }

    esp_http_client_set_header(client, "Authorization", auth_header);
    esp_http_client_set_header(client, "Content-Type", "application/x-www-form-urlencoded");
    esp_http_client_set_post_field(client, post_body, (int)strlen(post_body));

    bool ok = false;
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        int status = esp_http_client_get_status_code(client);
        if (status == 200 && resp.data) {
            cJSON *root = cJSON_Parse(resp.data);
            if (root) {
                cJSON *tok = cJSON_GetObjectItem(root, "access_token");
                cJSON *exp = cJSON_GetObjectItem(root, "expires_in");
                if (cJSON_IsString(tok) && tok->valuestring) {
                    strncpy(s_access_token, tok->valuestring, sizeof(s_access_token) - 1);
                    s_access_token[sizeof(s_access_token) - 1] = '\0';
                    int expires_sec = cJSON_IsNumber(exp) ? exp->valueint : 3600;
                    int64_t margin = (expires_sec > 120) ? 60 : 10;
                    s_token_expiry_us = esp_timer_get_time() + (int64_t)(expires_sec - margin) * 1000000LL;
                    ESP_LOGI(TAG, "Refreshed Spotify access token (valid ~%ds)", expires_sec);
                    ok = true;
                }
                cJSON_Delete(root);
            }
        } else {
            ESP_LOGE(TAG, "Token refresh HTTP %d: %s", status, resp.data ? resp.data : "");
        }
    } else {
        ESP_LOGE(TAG, "Token refresh failed: %s", esp_err_to_name(err));
    }

    esp_http_client_cleanup(client);
    free(resp.data);
    return ok;
}

/* Must be called with s_api_mutex held */
static bool spotify_ensure_token(void)
{
    int64_t now_us = esp_timer_get_time();
    if (s_access_token[0] == '\0' || now_us >= s_token_expiry_us) {
        return spotify_refresh_access_token();
    }
    return true;
}

static bool spotify_send_player_command(const char *url, esp_http_client_method_t method)
{
    if (xSemaphoreTake(s_api_mutex, pdMS_TO_TICKS(5000)) != pdTRUE) {
        return false;
    }

    bool ok = false;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!spotify_ensure_token()) {
            break;
        }

        char auth_header[560];
        snprintf(auth_header, sizeof(auth_header), "Bearer %s", s_access_token);

        http_buf_t resp = {
            .max_size = HTTP_RESP_MAX_SIZE,
        };
        esp_http_client_config_t config = {
            .url = url,
            .method = method,
            .event_handler = http_event_handler,
            .user_data = &resp,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 10000,
        };

        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) {
            break;
        }

        esp_http_client_set_header(client, "Authorization", auth_header);
        esp_http_client_set_header(client, "Content-Length", "0");

        esp_err_t err = esp_http_client_perform(client);
        int status = (err == ESP_OK) ? esp_http_client_get_status_code(client) : -1;

        esp_http_client_cleanup(client);
        free(resp.data);

        if (status == 401) {
            ESP_LOGW(TAG, "Playback cmd 401 Unauthorized, refreshing token");
            s_access_token[0] = '\0';
            continue;
        }

        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Spotify API %s -> HTTP %d", url, status);
            if (status >= 200 && status < 300) {
                ok = true;
            }
        } else {
            ESP_LOGE(TAG, "Spotify API %s failed: %s (HTTP %d)",
                     url, esp_err_to_name(err), status);
        }
        break;
    }

    xSemaphoreGive(s_api_mutex);
    return ok;
}

static void extract_smallest_album_art_url(cJSON *item_j, char *out_url, size_t out_size)
{
    out_url[0] = '\0';
    cJSON *album_j = cJSON_GetObjectItem(item_j, "album");
    cJSON *images_j = cJSON_IsObject(album_j) ? cJSON_GetObjectItem(album_j, "images") : NULL;
    if (!cJSON_IsArray(images_j)) {
        return;
    }

    int best_w = 0x7FFFFFFF;
    const char *best_url = NULL;
    int count = cJSON_GetArraySize(images_j);
    for (int i = 0; i < count; i++) {
        cJSON *img = cJSON_GetArrayItem(images_j, i);
        cJSON *url_j = cJSON_GetObjectItem(img, "url");
        cJSON *w_j = cJSON_GetObjectItem(img, "width");
        if (!cJSON_IsString(url_j) || !url_j->valuestring) {
            continue;
        }
        int w = cJSON_IsNumber(w_j) ? w_j->valueint : 0;
        if (w <= 0) {
            if (!best_url) {
                best_url = url_j->valuestring;
            }
        } else if (w < best_w) {
            best_w = w;
            best_url = url_j->valuestring;
        }
    }

    if (best_url) {
        strncpy(out_url, best_url, out_size - 1);
        out_url[out_size - 1] = '\0';
    }
}

static void spotify_fetch_currently_playing(void)
{
    char pending_art_url[256] = {0};
    char pending_track_id[64] = {0};

    if (xSemaphoreTake(s_api_mutex, pdMS_TO_TICKS(5000)) != pdTRUE) {
        return;
    }

    if (!spotify_ensure_token()) {
        xSemaphoreGive(s_api_mutex);
        return;
    }

    char auth_header[560];
    snprintf(auth_header, sizeof(auth_header), "Bearer %s", s_access_token);

    http_buf_t resp = {
        .max_size = HTTP_RESP_MAX_SIZE,
    };
    esp_http_client_config_t config = {
        .url = SPOTIFY_CURRENT_URL,
        .method = HTTP_METHOD_GET,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 10000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        xSemaphoreGive(s_api_mutex);
        return;
    }

    esp_http_client_set_header(client, "Authorization", auth_header);
    esp_http_client_set_header(client, "Accept", "application/json");

    esp_err_t err = esp_http_client_perform(client);
    int status = (err == ESP_OK) ? esp_http_client_get_status_code(client) : -1;

    esp_http_client_cleanup(client);
    xSemaphoreGive(s_api_mutex);

    if (err == ESP_OK) {
        if (status == 204) {
            /* Nothing currently playing */
            if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                s_player.has_track = false;
                s_player.is_playing = false;
                s_player.has_art = false;
                s_player.track_id[0] = '\0';
                s_player.progress_ms = 0;
                s_player.duration_ms = 0;
                s_player.title[0] = '\0';
                s_player.artist[0] = '\0';
                s_player.last_sync_us = esp_timer_get_time();
                xSemaphoreGive(s_state_mutex);
            }
            s_loaded_art_track_id[0] = '\0';
        } else if (status == 401) {
            ESP_LOGW(TAG, "Spotify 401 Unauthorized, invalidating token");
            if (xSemaphoreTake(s_api_mutex, pdMS_TO_TICKS(1000)) == pdTRUE) {
                s_access_token[0] = '\0';
                xSemaphoreGive(s_api_mutex);
            }
        } else if (status == 200 && resp.data) {
            cJSON *root = cJSON_Parse(resp.data);
            if (root) {
                cJSON *is_playing_j = cJSON_GetObjectItem(root, "is_playing");
                cJSON *progress_j = cJSON_GetObjectItem(root, "progress_ms");
                cJSON *item_j = cJSON_GetObjectItem(root, "item");

                bool is_playing = cJSON_IsBool(is_playing_j) && cJSON_IsTrue(is_playing_j);
                uint32_t progress_ms = cJSON_IsNumber(progress_j) ? (uint32_t)progress_j->valuedouble : 0;

                if (cJSON_IsObject(item_j)) {
                    cJSON *id_j = cJSON_GetObjectItem(item_j, "id");
                    cJSON *name_j = cJSON_GetObjectItem(item_j, "name");
                    cJSON *dur_j = cJSON_GetObjectItem(item_j, "duration_ms");
                    cJSON *artists_j = cJSON_GetObjectItem(item_j, "artists");

                    char title_buf[128] = "Unknown Track";
                    if (cJSON_IsString(name_j) && name_j->valuestring) {
                        sanitize_ascii(name_j->valuestring, title_buf, sizeof(title_buf));
                    }

                    char track_id_buf[64] = "";
                    if (cJSON_IsString(id_j) && id_j->valuestring) {
                        strncpy(track_id_buf, id_j->valuestring, sizeof(track_id_buf) - 1);
                    } else {
                        strncpy(track_id_buf, title_buf, sizeof(track_id_buf) - 1);
                    }

                    char artist_raw[128] = "";
                    if (cJSON_IsArray(artists_j)) {
                        int count = cJSON_GetArraySize(artists_j);
                        for (int i = 0; i < count; i++) {
                            cJSON *art = cJSON_GetArrayItem(artists_j, i);
                            cJSON *aname = cJSON_GetObjectItem(art, "name");
                            if (cJSON_IsString(aname) && aname->valuestring) {
                                if (artist_raw[0] != '\0') {
                                    strncat(artist_raw, ", ", sizeof(artist_raw) - strlen(artist_raw) - 1);
                                }
                                strncat(artist_raw, aname->valuestring, sizeof(artist_raw) - strlen(artist_raw) - 1);
                            }
                        }
                    }
                    if (artist_raw[0] == '\0') {
                        strncpy(artist_raw, "Unknown Artist", sizeof(artist_raw) - 1);
                    }
                    char artist_buf[128];
                    sanitize_ascii(artist_raw, artist_buf, sizeof(artist_buf));

                    uint32_t duration_ms = cJSON_IsNumber(dur_j) ? (uint32_t)dur_j->valuedouble : 0;

                    bool track_changed = (strcmp(track_id_buf, s_loaded_art_track_id) != 0);
                    if (track_changed) {
                        extract_smallest_album_art_url(item_j, pending_art_url, sizeof(pending_art_url));
                        strncpy(pending_track_id, track_id_buf, sizeof(pending_track_id) - 1);
                    }

                    if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                        s_player.has_track = true;
                        s_player.is_playing = is_playing;
                        s_player.progress_ms = progress_ms;
                        s_player.duration_ms = duration_ms;
                        if (track_changed) {
                            s_player.has_art = false;
                        }
                        strncpy(s_player.track_id, track_id_buf, sizeof(s_player.track_id) - 1);
                        strncpy(s_player.title, title_buf, sizeof(s_player.title) - 1);
                        strncpy(s_player.artist, artist_buf, sizeof(s_player.artist) - 1);
                        s_player.last_sync_us = esp_timer_get_time();
                        xSemaphoreGive(s_state_mutex);
                    }
                } else {
                    if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                        s_player.has_track = false;
                        s_player.is_playing = false;
                        s_player.has_art = false;
                        s_player.track_id[0] = '\0';
                        xSemaphoreGive(s_state_mutex);
                    }
                    s_loaded_art_track_id[0] = '\0';
                }
                cJSON_Delete(root);
            }
        } else {
            ESP_LOGW(TAG, "Currently-playing HTTP %d", status);
        }
    } else {
        ESP_LOGE(TAG, "HTTP GET failed: %s", esp_err_to_name(err));
    }

    free(resp.data);

    /* Download and decode album art after freeing JSON response buffer */
    if (pending_track_id[0] != '\0') {
        strncpy(s_loaded_art_track_id, pending_track_id, sizeof(s_loaded_art_track_id) - 1);
        s_loaded_art_track_id[sizeof(s_loaded_art_track_id) - 1] = '\0';

        if (pending_art_url[0] != '\0') {
            uint8_t *art_tmp = malloc(ART_SIZE * ART_SIZE);
            if (art_tmp) {
                if (fetch_and_decode_album_art(pending_art_url, art_tmp)) {
                    if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                        if (strcmp(s_player.track_id, pending_track_id) == 0) {
                            memcpy(s_player.art, art_tmp, ART_SIZE * ART_SIZE);
                            s_player.has_art = true;
                        }
                        xSemaphoreGive(s_state_mutex);
                    }
                }
                free(art_tmp);
            }
        }
    }
}

static void spotify_poll_task(void *arg)
{
    xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);

    while (1) {
        if (xEventGroupGetBits(s_wifi_event_group) & WIFI_CONNECTED_BIT) {
            spotify_fetch_currently_playing();
        }
        xSemaphoreTake(s_poll_wakeup_sem, pdMS_TO_TICKS(SPOTIFY_POLL_MS));
    }
}

/* -------------------- Push Buttons Task -------------------- */
static void buttons_init(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BTN_PIN_PREV) |
                        (1ULL << BTN_PIN_PLAY_PAUSE) |
                        (1ULL << BTN_PIN_NEXT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_conf));
}

static void button_task(void *arg)
{
    const int pins[3] = {BTN_PIN_PREV, BTN_PIN_PLAY_PAUSE, BTN_PIN_NEXT};
    const char *names[3] = {"PREV", "PLAY/PAUSE", "NEXT"};
    int prev_level[3] = {1, 1, 1};
    int64_t last_press_ms[3] = {0, 0, 0};

    while (1) {
        int64_t now_ms = esp_timer_get_time() / 1000;

        for (int i = 0; i < 3; i++) {
            int level = gpio_get_level(pins[i]);
            if (prev_level[i] == 1 && level == 0 &&
                (now_ms - last_press_ms[i]) >= BTN_DEBOUNCE_MS) {
                last_press_ms[i] = now_ms;
                ESP_LOGI(TAG, "Button pressed: GPIO %d (%s)", pins[i], names[i]);

                if (xEventGroupGetBits(s_wifi_event_group) & WIFI_CONNECTED_BIT) {
                    const char *url = NULL;
                    esp_http_client_method_t method = HTTP_METHOD_POST;

                    if (pins[i] == BTN_PIN_PREV) {
                        url = SPOTIFY_PREV_URL;
                        method = HTTP_METHOD_POST;
                    } else if (pins[i] == BTN_PIN_NEXT) {
                        url = SPOTIFY_NEXT_URL;
                        method = HTTP_METHOD_POST;
                    } else {
                        bool is_playing = false;
                        if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
                            is_playing = s_player.is_playing;
                            xSemaphoreGive(s_state_mutex);
                        }
                        url = is_playing ? SPOTIFY_PAUSE_URL : SPOTIFY_PLAY_URL;
                        method = HTTP_METHOD_PUT;
                    }

                    if (spotify_send_player_command(url, method)) {
                        vTaskDelay(pdMS_TO_TICKS(500));
                        xSemaphoreGive(s_poll_wakeup_sem);
                    }
                }
            }
            prev_level[i] = level;
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* -------------------- OLED & LED UI Rendering -------------------- */
static void format_time_ms(uint32_t ms, char *out, size_t out_size)
{
    uint32_t total_sec = ms / 1000;
    uint32_t min = total_sec / 60;
    uint32_t sec = total_sec % 60;
    snprintf(out, out_size, "%lu:%02lu", (unsigned long)min, (unsigned long)sec);
}

static void draw_scrolling_text_box(int x, int y, int box_w, const char *text,
                                    uint8_t gray, uint8_t scale, int scroll_px)
{
    int w = ssd1327_text_width(text, scale);
    int clip_x0 = x;
    int clip_x1 = x + box_w;

    if (w <= box_w) {
        ssd1327_draw_text_clipped(x, y, text, gray, scale, clip_x0, clip_x1);
    } else {
        int gap = 24;
        int cycle = w + gap;
        int offset = scroll_px % cycle;
        int x1 = x - offset;
        ssd1327_draw_text_clipped(x1, y, text, gray, scale, clip_x0, clip_x1);
        if (x1 + cycle < clip_x1) {
            ssd1327_draw_text_clipped(x1 + cycle, y, text, gray, scale, clip_x0, clip_x1);
        }
    }
}

static void draw_equalizer(int x, int y, bool active, uint32_t frame)
{
    static const uint8_t heights_tbl[6][4] = {
        {3, 8, 5, 10},
        {7, 4, 9, 6},
        {10, 6, 3, 8},
        {5, 9, 7, 4},
        {8, 3, 10, 5},
        {4, 7, 6, 9},
    };
    const uint8_t max_h = 10;
    const uint8_t *bars = heights_tbl[(frame / 2) % 6];

    for (int i = 0; i < 4; i++) {
        int h = active ? bars[i] : 2;
        uint8_t g = active ? 14 : 5;
        ssd1327_fill_rect(x + i * 5, y + (max_h - h), 3, h, g);
    }
}

static void ui_render_task(void *arg)
{
    static uint8_t s_render_art[ART_SIZE * ART_SIZE];
    uint32_t frame = 0;
    uint32_t title_scroll = 0;
    uint32_t artist_scroll = 0;
    char last_track_id[64] = {0};
    int64_t last_led_update_us = 0;

    while (1) {
        bool wifi_connected = false;
        bool has_track = false;
        bool is_playing = false;
        bool has_art = false;
        char track_id[64] = {0};
        char title[128] = {0};
        char artist[128] = {0};
        uint32_t progress_ms = 0;
        uint32_t duration_ms = 0;
        int64_t last_sync_us = 0;

        if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            wifi_connected = s_player.wifi_connected;
            has_track = s_player.has_track;
            is_playing = s_player.is_playing;
            has_art = s_player.has_art;
            strncpy(track_id, s_player.track_id, sizeof(track_id) - 1);
            strncpy(title, s_player.title, sizeof(title) - 1);
            strncpy(artist, s_player.artist, sizeof(artist) - 1);
            progress_ms = s_player.progress_ms;
            duration_ms = s_player.duration_ms;
            last_sync_us = s_player.last_sync_us;
            if (has_art) {
                memcpy(s_render_art, s_player.art, sizeof(s_render_art));
            }
            xSemaphoreGive(s_state_mutex);
        } else {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        if (strcmp(last_track_id, track_id) != 0) {
            strncpy(last_track_id, track_id, sizeof(last_track_id) - 1);
            title_scroll = 0;
            artist_scroll = 0;
        }

        /* Local 1s-smooth progress interpolation while playing */
        uint32_t cur_progress_ms = progress_ms;
        if (has_track && is_playing && last_sync_us > 0) {
            int64_t elapsed_ms = (esp_timer_get_time() - last_sync_us) / 1000;
            if (elapsed_ms > 0) {
                cur_progress_ms += (uint32_t)elapsed_ms;
            }
            if (duration_ms > 0 && cur_progress_ms > duration_ms) {
                cur_progress_ms = duration_ms;
            }
        }

        /* Draw OLED Mini Player */
        ssd1327_clear(0);

        /* Top Bar: "SPOTIFY" + animated equalizer */
        ssd1327_draw_text(6, 5, "SPOTIFY", 15, 1);
        draw_equalizer(100, 4, has_track && is_playing, frame);
        ssd1327_draw_hline(4, 17, 120, 4);

        /* Middle Area: Album Art (56x56 left) + Title & Artist (right) */
        if (!wifi_connected) {
            ssd1327_draw_text_centered(50, "Connecting Wi-Fi...", 10, 1);
        } else if (!has_track) {
            ssd1327_draw_text_centered(50, "Nothing Playing", 10, 1);
        } else {
            const int art_x = 4;
            const int art_y = 24;
            ssd1327_draw_rect(art_x - 1, art_y - 1, ART_SIZE + 2, ART_SIZE + 2, 4);
            if (has_art) {
                ssd1327_draw_bitmap_4bit(art_x, art_y, ART_SIZE, ART_SIZE, s_render_art);
            } else {
                ssd1327_draw_text(art_x + 16, art_y + 24, "...", 6, 1);
            }

            const int text_x = 64;
            const int text_w = 60;
            int t_scroll = (frame > 10) ? (int)title_scroll : 0;
            int a_scroll = (frame > 10) ? (int)artist_scroll : 0;
            draw_scrolling_text_box(text_x, 36, text_w, title, 15, 1, t_scroll);
            draw_scrolling_text_box(text_x, 52, text_w, artist, 10, 1, a_scroll);
        }

        /* Bottom Area: Progress Bar + Time + Status */
        ssd1327_draw_hline(4, 88, 120, 4);

        int bar_x = 6;
        int bar_y = 94;
        int bar_w = 116;
        int bar_h = 7;
        ssd1327_draw_rect(bar_x, bar_y, bar_w, bar_h, 6);

        if (has_track && duration_ms > 0) {
            int fill_w = (int)(((uint64_t)cur_progress_ms * (bar_w - 2)) / duration_ms);
            if (fill_w > bar_w - 2) {
                fill_w = bar_w - 2;
            }
            if (fill_w > 0) {
                ssd1327_fill_rect(bar_x + 1, bar_y + 1, fill_w, bar_h - 2,
                                  is_playing ? 15 : 8);
            }
        }

        if (has_track) {
            char cur_str[16], dur_str[16], time_line[40];
            format_time_ms(cur_progress_ms, cur_str, sizeof(cur_str));
            format_time_ms(duration_ms, dur_str, sizeof(dur_str));
            snprintf(time_line, sizeof(time_line), "%s / %s", cur_str, dur_str);
            ssd1327_draw_text_centered(105, time_line, 11, 1);
            ssd1327_draw_text_centered(117, is_playing ? "PLAYING" : "PAUSED",
                                       is_playing ? 15 : 7, 1);
        } else {
            ssd1327_draw_text_centered(105, "0:00 / 0:00", 6, 1);
            ssd1327_draw_text_centered(117, "Nothing Playing", 6, 1);
        }

        ssd1327_flush();

        /* Update WS2812 LED bar every 1 second */
        int64_t now_us = esp_timer_get_time();
        if (now_us - last_led_update_us >= 1000000LL) {
            ws2812_bar_update_progress(cur_progress_ms, duration_ms,
                                       is_playing, has_track);
            last_led_update_us = now_us;
        }

        frame++;
        title_scroll += 2;
        artist_scroll += 1;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    s_state_mutex = xSemaphoreCreateMutex();
    s_api_mutex = xSemaphoreCreateMutex();
    s_poll_wakeup_sem = xSemaphoreCreateBinary();
    configASSERT(s_state_mutex != NULL && s_api_mutex != NULL && s_poll_wakeup_sem != NULL);

    ssd1327_config_t oled_cfg = {
        .pin_cs = OLED_PIN_CS,
        .pin_sclk = OLED_PIN_SCLK,
        .pin_mosi = OLED_PIN_MOSI,
        .pin_dc = OLED_PIN_DC,
        .pin_rst = OLED_PIN_RST,
    };
    ESP_ERROR_CHECK(ssd1327_init(&oled_cfg));
    ESP_ERROR_CHECK(ws2812_bar_init(WS2812_PIN_DIN));
    buttons_init();

    wifi_init_sta();

    xTaskCreate(ui_render_task, "ui_render", 6144, NULL, 4, NULL);
    xTaskCreate(spotify_poll_task, "spotify_poll", 10240, NULL, 5, NULL);
    xTaskCreate(button_task, "btn_task", 8192, NULL, 5, NULL);
}
