/*
 * main.c  —  Web-viewable Wi-Fi camera for the Seeed XIAO ESP32-S3 Sense.
 *
 * Ported from the XIAO-ESP32-S3 RGBW-LED build of this project: the LED
 * driver, animation modes and colour sequence are gone. In their place, the
 * onboard camera (OV2640 / OV3660 / OV5640, whichever is fitted) is streamed
 * live as MJPEG, with the resolution and JPEG quality adjustable from the
 * web page. The Wi-Fi setup flow — hotspot-first, scan/connect from the
 * browser, automatic fallback — is unchanged.
 *
 * Router-like setup flow (no credentials in the firmware):
 *
 *   1. First boot: the board opens the hotspot AP_SSID ("Origins_ESP32",
 *      password "12345678") and is reachable at http://192.168.4.1/
 *      (or http://originsesp.com/ — a tiny DNS server resolves any name while
 *      in hotspot mode; http://originsesp.local/ works everywhere via mDNS).
 *   2. On the web page's Settings tab you scan for nearby Wi-Fi networks,
 *      pick one, type its password and hit Connect. The credentials are saved
 *      to NVS flash and the board reboots to join that network.
 *   3. If the saved network can't be joined after WIFI_STA_MAX_RETRY attempts,
 *      the board automatically falls back to hotspot mode so you can always
 *      reach it again at 192.168.4.1.
 *
 * The same page (mobile friendly) shows the live camera feed and lets you
 * change resolution/quality, all saveable to flash so they survive reboots.
 *
 * HTTP API:
 *
 *   GET /                          -> HTML control page (embedded index.html)
 *   GET /stream                    -> MJPEG live video (port HTTP_STREAM_PORT)
 *   GET /capture                   -> one still JPEG frame (for scripts/clients)
 *   GET /camconfig?framesize=&quality= -> change resolution / JPEG quality
 *   GET /save                      -> persist current camera settings to NVS
 *   GET /scan                      -> JSON list of nearby Wi-Fi networks
 *   GET /connect?ssid=..&pass=..   -> save router credentials + reboot to join
 *   GET /forget                    -> erase router credentials + reboot to hotspot
 *   GET /status                    -> JSON: framesize, quality, cam_ok, net, ip,
 *                                     mdns + hotspot domain names
 *
 * A matching command-line client lives in ../python/cam.py, and a minimal
 * image-transfer sender/receiver pair lives in ../python/send_image.py and
 * ../python/receive_image.py.
 */
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_http_server.h"
#include "lwip/sockets.h"
#include "esp_camera.h"
#include "mdns.h"
#include "app_config.h"

static const char *TAG = "xiao-s3-cam";

/* Browser page embedded by EMBED_TXTFILES in src/CMakeLists.txt. */
extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[]   asm("_binary_index_html_end");

/* =========================================================================
 *  Settings (written by HTTP handlers, read by the camera, saved in NVS)
 * ========================================================================= */
typedef struct {
    char     sta_ssid[33];              /* router credentials ("" = none)      */
    char     sta_pass[65];
    uint8_t  framesize;                 /* framesize_t                         */
    uint8_t  quality;                   /* JPEG quality: 4 (best) .. 63 (worst) */
} settings_t;

#define SETTINGS_VERSION 1
static settings_t s_cfg;
static bool s_cam_ok = false;           /* did esp_camera_init() succeed?      */

static void settings_defaults(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.framesize = DEFAULT_FRAMESIZE;
    s_cfg.quality   = DEFAULT_QUALITY;
}

static void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "NVS open failed, settings not saved");
        return;
    }
    nvs_set_u32(h, "ver", SETTINGS_VERSION);
    nvs_set_blob(h, "cfg", &s_cfg, sizeof(s_cfg));
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "settings saved to NVS");
}

static void settings_load(void)
{
    settings_defaults();
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;
    uint32_t ver = 0;
    size_t len = sizeof(s_cfg);
    if (nvs_get_u32(h, "ver", &ver) == ESP_OK && ver == SETTINGS_VERSION) {
        settings_t tmp;
        if (nvs_get_blob(h, "cfg", &tmp, &len) == ESP_OK && len == sizeof(tmp)) {
            s_cfg = tmp;
            if (s_cfg.quality < QUALITY_MIN) s_cfg.quality = QUALITY_MIN;
            if (s_cfg.quality > QUALITY_MAX) s_cfg.quality = QUALITY_MAX;
            ESP_LOGI(TAG, "settings loaded from NVS (saved Wi-Fi: '%s')",
                     s_cfg.sta_ssid[0] ? s_cfg.sta_ssid : "<none>");
        }
    }
    nvs_close(h);
}

/* =========================================================================
 *  Camera — XIAO ESP32-S3 Sense onboard connector
 * ========================================================================= */
typedef struct { const char *name; framesize_t fs; } framesize_entry_t;

static const framesize_entry_t FRAMESIZES[] = {
    { "qqvga", FRAMESIZE_QQVGA },   /* 160x120  */
    { "qvga",  FRAMESIZE_QVGA  },   /* 320x240  */
    { "cif",   FRAMESIZE_CIF   },   /* 400x296  */
    { "vga",   FRAMESIZE_VGA   },   /* 640x480  */
    { "svga",  FRAMESIZE_SVGA  },   /* 800x600  */
    { "xga",   FRAMESIZE_XGA   },   /* 1024x768 */
    { "sxga",  FRAMESIZE_SXGA  },   /* 1280x1024*/
    { "uxga",  FRAMESIZE_UXGA  },   /* 1600x1200*/
};
#define NUM_FRAMESIZES (sizeof(FRAMESIZES) / sizeof(FRAMESIZES[0]))

static const char *framesize_name(framesize_t fs)
{
    for (size_t i = 0; i < NUM_FRAMESIZES; i++)
        if (FRAMESIZES[i].fs == fs) return FRAMESIZES[i].name;
    return "vga";
}

static void cam_init(void)
{
    camera_config_t config = {
        .pin_pwdn     = CAM_PWDN_GPIO,
        .pin_reset    = CAM_RESET_GPIO,
        .pin_xclk     = CAM_XCLK_GPIO,
        .pin_sccb_sda = CAM_SIOD_GPIO,
        .pin_sccb_scl = CAM_SIOC_GPIO,
        .pin_d7       = CAM_Y9_GPIO,
        .pin_d6       = CAM_Y8_GPIO,
        .pin_d5       = CAM_Y7_GPIO,
        .pin_d4       = CAM_Y6_GPIO,
        .pin_d3       = CAM_Y5_GPIO,
        .pin_d2       = CAM_Y4_GPIO,
        .pin_d1       = CAM_Y3_GPIO,
        .pin_d0       = CAM_Y2_GPIO,
        .pin_vsync    = CAM_VSYNC_GPIO,
        .pin_href     = CAM_HREF_GPIO,
        .pin_pclk     = CAM_PCLK_GPIO,
        .xclk_freq_hz = CAM_XCLK_FREQ_HZ,
        .ledc_timer   = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_JPEG,
        .frame_size   = (framesize_t)s_cfg.framesize,
        .jpeg_quality = s_cfg.quality,
        .fb_count     = 2,                     /* needs the PSRAM enabled above */
        .fb_location  = CAMERA_FB_IN_PSRAM,
        .grab_mode    = CAMERA_GRAB_LATEST,     /* always show the newest frame */
    };

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "camera init failed (0x%x) — check the ribbon cable", err);
        s_cam_ok = false;
        return;
    }
    sensor_t *s = esp_camera_sensor_get();
    if (s) {
        s->set_framesize(s, (framesize_t)s_cfg.framesize);
        s->set_quality(s, s_cfg.quality);
    }
    s_cam_ok = true;
    ESP_LOGI(TAG, "camera ready: %s, quality=%d",
             framesize_name((framesize_t)s_cfg.framesize), s_cfg.quality);
}

/* =========================================================================
 *  Wi-Fi  —  STA (saved router) with automatic fallback to the AP hotspot
 * ========================================================================= */
#define WIFI_CONNECTED_BIT  BIT0
#define WIFI_FAIL_BIT       BIT1

static EventGroupHandle_t s_wifi_events;
static int  s_sta_retries = 0;
static bool s_want_sta    = false;   /* actively trying to be on the router?   */
static bool s_boot_done   = false;   /* past the boot-time connect phase?      */
static char s_ip[16]      = "0.0.0.0";
static char s_netmode[8]  = "?";

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1200));     /* let the HTTP response go out first */
    esp_restart();
}

static void schedule_reboot(void)
{
    xTaskCreate(reboot_task, "reboot", 2048, NULL, 5, NULL);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_want_sta) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (!s_want_sta) return;
        if (s_sta_retries < WIFI_STA_MAX_RETRY) {
            s_sta_retries++;
            ESP_LOGW(TAG, "STA disconnected, retry %d/%d", s_sta_retries, WIFI_STA_MAX_RETRY);
            esp_wifi_connect();
        } else if (!s_boot_done) {
            xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
        } else {
            /* Lost the router while running and retries are exhausted:
             * reboot — the boot logic retries once more, then falls back to
             * hotspot mode so the board stays reachable. */
            ESP_LOGW(TAG, "Wi-Fi lost, rebooting to reconnect / fall back to hotspot");
            schedule_reboot();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        s_sta_retries = 0;
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = (wifi_event_ap_staconnected_t *)data;
        ESP_LOGI(TAG, "Client joined hotspot: " MACSTR, MAC2STR(e->mac));
    }
}

static void wifi_common_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_wifi_events = xEventGroupCreate();

    /* Create both interfaces up front: STA is needed even in hotspot mode so
     * the web page's network scan works (SoftAP+STA). */
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &on_wifi_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &on_wifi_event, NULL, NULL));
}

/* Hotspot mode. APSTA (not pure AP) so /scan keeps working. */
static void wifi_start_ap(void)
{
    wifi_config_t wc = { 0 };
    strncpy((char *)wc.ap.ssid, AP_SSID, sizeof(wc.ap.ssid));
    wc.ap.ssid_len = strlen(AP_SSID);
    strncpy((char *)wc.ap.password, AP_PASS, sizeof(wc.ap.password));
    wc.ap.channel = AP_CHANNEL;
    wc.ap.max_connection = AP_MAX_CONN;
    wc.ap.authmode = (strlen(AP_PASS) >= 8) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    /* No modem power save: costs a little current, cuts HTTP latency from
     * ~100-300 ms (DTIM sleep) to a few ms — matters even more here since a
     * slow socket stalls the whole MJPEG stream. */
    esp_wifi_set_ps(WIFI_PS_NONE);

    strncpy(s_netmode, "AP", sizeof(s_netmode));
    strncpy(s_ip, "192.168.4.1", sizeof(s_ip));   /* default SoftAP gateway */
    ESP_LOGI(TAG, "Hotspot up: SSID='%s'  pass='%s'  ->  http://%s/",
             AP_SSID, AP_PASS, s_ip);
}

/* Returns true if it obtained an IP on the saved router within the timeout. */
static bool wifi_start_sta(int timeout_secs)
{
    wifi_config_t wc = { 0 };
    strncpy((char *)wc.sta.ssid, s_cfg.sta_ssid, sizeof(wc.sta.ssid));
    strncpy((char *)wc.sta.password, s_cfg.sta_pass, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = s_cfg.sta_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;

    s_want_sta = true;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);   /* low latency > battery, see wifi_start_ap */
    ESP_LOGI(TAG, "Joining Wi-Fi '%s' …", s_cfg.sta_ssid);

    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_secs * 1000));

    if (bits & WIFI_CONNECTED_BIT) {
        strncpy(s_netmode, "STA", sizeof(s_netmode));
        ESP_LOGI(TAG, "Connected. Board is at  ->  http://%s/", s_ip);
        return true;
    }
    ESP_LOGW(TAG, "Could not join '%s' after %d attempts", s_cfg.sta_ssid, s_sta_retries);
    return false;
}

/* =========================================================================
 *  Friendly names: mDNS (originsesp.local) + hotspot catch-all DNS
 * ========================================================================= */
static void mdns_start(void)
{
    if (mdns_init() != ESP_OK) { ESP_LOGW(TAG, "mDNS init failed"); return; }
    mdns_hostname_set(MDNS_HOSTNAME);
    mdns_instance_name_set("XIAO ESP32-S3 Camera");
    mdns_service_add(NULL, "_http", "_tcp", HTTP_PORT, NULL, 0);
    ESP_LOGI(TAG, "mDNS up: http://%s.local/", MDNS_HOSTNAME);
}

/* Minimal DNS server for hotspot mode: answers every A query with
 * 192.168.4.1, so http://originsesp.com/ (or anything) reaches the board. */
static void dns_task(void *arg)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (s < 0) vTaskDelete(NULL);
    struct sockaddr_in a = {
        .sin_family = AF_INET,
        .sin_port   = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(s);
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "hotspot DNS up: http://%s/ -> 192.168.4.1", AP_DOMAIN);

    uint8_t buf[512];
    while (1) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int len = recvfrom(s, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &fl);
        if (len < 12) continue;

        /* Walk the query name, then qtype/qclass follow. */
        int q = 12;
        while (q < len && buf[q]) q += buf[q] + 1;
        q += 5;                            /* NUL + qtype(2) + qclass(2) */
        if (q > len) continue;
        const uint16_t qtype = ((uint16_t)buf[q - 4] << 8) | buf[q - 3];

        buf[2] = 0x84; buf[3] = 0x00;      /* response, authoritative, no error */
        buf[4] = 0; buf[5] = 1;            /* 1 question                        */
        buf[6] = 0; buf[7] = (qtype == 1) ? 1 : 0;   /* 1 answer for A queries  */
        memset(buf + 8, 0, 4);             /* no authority/additional records   */
        int rlen = q;
        if (qtype == 1) {                  /* A record -> 192.168.4.1           */
            static const uint8_t ans[] = { 0xC0, 0x0C, 0, 1, 0, 1,
                                           0, 0, 0, 60, 0, 4, 192, 168, 4, 1 };
            memcpy(buf + rlen, ans, sizeof(ans));
            rlen += sizeof(ans);
        }
        sendto(s, buf, rlen, 0, (struct sockaddr *)&from, fl);
    }
}

/* =========================================================================
 *  HTTP helpers
 * ========================================================================= */
static void set_common_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
}

/* %XX / '+' decoding — httpd_query_key_value() leaves values URL-encoded. */
static void url_decode(char *s)
{
    char *o = s;
    while (*s) {
        if (*s == '+') {
            *o++ = ' '; s++;
        } else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = { s[1], s[2], 0 };
            *o++ = (char)strtoul(hex, NULL, 16);
            s += 3;
        } else {
            *o++ = *s++;
        }
    }
    *o = 0;
}

/* Fetch + decode one query parameter. Returns true if present. */
static bool qget(const char *query, const char *key, char *val, size_t len)
{
    if (httpd_query_key_value(query, key, val, len) != ESP_OK) return false;
    url_decode(val);
    return true;
}

/* Minimal JSON string escaping (quotes and backslashes in SSIDs). */
static void json_escape(char *dst, const char *src, size_t dstlen)
{
    size_t o = 0;
    for (; *src && o + 2 < dstlen; src++) {
        if (*src == '"' || *src == '\\') dst[o++] = '\\';
        if ((unsigned char)*src < 0x20) continue;   /* drop control chars */
        dst[o++] = *src;
    }
    dst[o] = 0;
}

/* =========================================================================
 *  HTTP handlers — control page / status / camera settings
 * ========================================================================= */
static esp_err_t root_handler(httpd_req_t *req)
{
    set_common_headers(req);
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

/* One still JPEG frame — for scripts/clients that just want a single image
 * rather than the continuous /stream (see python/send_image.py). */
static esp_err_t capture_handler(httpd_req_t *req)
{
    set_common_headers(req);
    if (!s_cam_ok) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, "camera not initialised — check the ribbon cable",
                                HTTPD_RESP_USE_STRLEN);
    }
    camera_fb_t *fb = esp_camera_fb_get();
    if (!fb) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_send(req, "capture failed", HTTPD_RESP_USE_STRLEN);
    }
    httpd_resp_set_type(req, "image/jpeg");
    esp_err_t res = httpd_resp_send(req, (const char *)fb->buf, fb->len);
    esp_camera_fb_return(fb);
    return res;
}

static esp_err_t status_handler(httpd_req_t *req)
{
    char essid[68];
    json_escape(essid, s_cfg.sta_ssid, sizeof(essid));

    char body[512];
    int n = snprintf(body, sizeof(body),
        "{\"cam_ok\":%s,\"framesize\":\"%s\",\"quality\":%d,"
        "\"net\":\"%s\",\"ip\":\"%s\",\"ssid\":\"%s\",\"ap\":\"%s\","
        "\"mdns\":\"%s.local\",\"domain\":\"%s\"}",
        s_cam_ok ? "true" : "false",
        framesize_name((framesize_t)s_cfg.framesize), s_cfg.quality,
        s_netmode, s_ip, essid, AP_SSID,
        MDNS_HOSTNAME, AP_DOMAIN);
    set_common_headers(req);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, n);
}

static esp_err_t camconfig_handler(httpd_req_t *req)
{
    char query[96], val[16];
    bool any = false;

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        if (qget(query, "framesize", val, sizeof(val))) {
            for (size_t i = 0; i < NUM_FRAMESIZES; i++) {
                if (strcmp(val, FRAMESIZES[i].name) == 0) {
                    s_cfg.framesize = FRAMESIZES[i].fs;
                    if (s_cam_ok) {
                        sensor_t *s = esp_camera_sensor_get();
                        if (s) s->set_framesize(s, FRAMESIZES[i].fs);
                    }
                    any = true;
                    break;
                }
            }
        }
        if (qget(query, "quality", val, sizeof(val))) {
            int v = atoi(val);
            s_cfg.quality = (uint8_t)(v < QUALITY_MIN ? QUALITY_MIN :
                                      v > QUALITY_MAX ? QUALITY_MAX : v);
            if (s_cam_ok) {
                sensor_t *s = esp_camera_sensor_get();
                if (s) s->set_quality(s, s_cfg.quality);
            }
            any = true;
        }
    }
    set_common_headers(req);
    if (!any) {
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_send(req,
            "usage: /camconfig?framesize=qqvga|qvga|cif|vga|svga|xga|sxga|uxga&quality=4-63",
            HTTPD_RESP_USE_STRLEN);
    }
    char msg[64];
    int n = snprintf(msg, sizeof(msg), "framesize=%s quality=%d",
                     framesize_name((framesize_t)s_cfg.framesize), s_cfg.quality);
    return httpd_resp_send(req, msg, n);
}

static esp_err_t save_handler(httpd_req_t *req)
{
    settings_save();
    set_common_headers(req);
    return httpd_resp_send(req, "settings saved to flash", HTTPD_RESP_USE_STRLEN);
}

/* =========================================================================
 *  HTTP handlers — Wi-Fi settings (scan / connect / forget)
 * ========================================================================= */
static esp_err_t scan_handler(httpd_req_t *req)
{
    wifi_scan_config_t sc = { 0 };
    esp_err_t err = esp_wifi_scan_start(&sc, true);   /* blocking, ~2 s */
    set_common_headers(req);
    if (err != ESP_OK) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, "scan failed (Wi-Fi busy, try again)", HTTPD_RESP_USE_STRLEN);
    }

    uint16_t n = SCAN_MAX_AP;
    wifi_ap_record_t *recs = calloc(SCAN_MAX_AP, sizeof(*recs));
    if (!recs) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_send(req, "out of memory", HTTPD_RESP_USE_STRLEN);
    }
    esp_wifi_scan_get_ap_records(&n, recs);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    char line[128], essid[68];
    bool first = true;
    for (int i = 0; i < n; i++) {
        if (!recs[i].ssid[0]) continue;               /* skip hidden networks */
        bool dup = false;                             /* results are sorted by
                                                         RSSI — keep strongest */
        for (int j = 0; j < i && !dup; j++)
            dup = strcmp((char *)recs[i].ssid, (char *)recs[j].ssid) == 0;
        if (dup) continue;
        json_escape(essid, (char *)recs[i].ssid, sizeof(essid));
        snprintf(line, sizeof(line), "%s{\"ssid\":\"%s\",\"rssi\":%d,\"sec\":%d}",
                 first ? "" : ",", essid, recs[i].rssi,
                 recs[i].authmode != WIFI_AUTH_OPEN);
        httpd_resp_sendstr_chunk(req, line);
        first = false;
    }
    free(recs);
    httpd_resp_sendstr_chunk(req, "]");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t connect_handler(httpd_req_t *req)
{
    char query[512], ssid[33], pass[65] = "";

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        !qget(query, "ssid", ssid, sizeof(ssid)) || !ssid[0]) {
        set_common_headers(req);
        httpd_resp_set_status(req, "400 Bad Request");
        return httpd_resp_send(req, "usage: /connect?ssid=..&pass=..", HTTPD_RESP_USE_STRLEN);
    }
    qget(query, "pass", pass, sizeof(pass));

    strncpy(s_cfg.sta_ssid, ssid, sizeof(s_cfg.sta_ssid) - 1);
    s_cfg.sta_ssid[sizeof(s_cfg.sta_ssid) - 1] = 0;
    strncpy(s_cfg.sta_pass, pass, sizeof(s_cfg.sta_pass) - 1);
    s_cfg.sta_pass[sizeof(s_cfg.sta_pass) - 1] = 0;
    settings_save();

    ESP_LOGI(TAG, "Wi-Fi credentials saved (SSID '%s'), rebooting to connect…", ssid);
    char msg[96];
    int n = snprintf(msg, sizeof(msg), "saved — rebooting to join \"%s\"", ssid);
    set_common_headers(req);
    esp_err_t ret = httpd_resp_send(req, msg, n);
    schedule_reboot();
    return ret;
}

static esp_err_t forget_handler(httpd_req_t *req)
{
    s_cfg.sta_ssid[0] = 0;
    s_cfg.sta_pass[0] = 0;
    settings_save();
    ESP_LOGI(TAG, "Wi-Fi credentials erased, rebooting to hotspot mode…");
    set_common_headers(req);
    esp_err_t ret = httpd_resp_send(req, "forgotten — rebooting to hotspot mode",
                                    HTTPD_RESP_USE_STRLEN);
    schedule_reboot();
    return ret;
}

/* =========================================================================
 *  HTTP handler — MJPEG live stream (its own server, see start_stream_server)
 * ========================================================================= */
#define STREAM_BOUNDARY      "frameboundary"
#define STREAM_CONTENT_TYPE  "multipart/x-mixed-replace;boundary=" STREAM_BOUNDARY
#define STREAM_PART_FMT      "--" STREAM_BOUNDARY "\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n"

static esp_err_t stream_handler(httpd_req_t *req)
{
    if (!s_cam_ok) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_send(req, "camera not initialised — check the ribbon cable",
                                HTTPD_RESP_USE_STRLEN);
    }

    esp_err_t res = httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
    if (res != ESP_OK) return res;
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");

    char part_buf[128];
    while (true) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) { res = ESP_FAIL; break; }
        if (fb->format != PIXFORMAT_JPEG) {
            esp_camera_fb_return(fb);
            res = ESP_FAIL;
            break;
        }
        size_t hlen = snprintf(part_buf, sizeof(part_buf), STREAM_PART_FMT, (unsigned)fb->len);
        res = httpd_resp_send_chunk(req, part_buf, hlen);
        if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char *)fb->buf, fb->len);
        if (res == ESP_OK) res = httpd_resp_send_chunk(req, "\r\n", 2);
        esp_camera_fb_return(fb);
        if (res != ESP_OK) break;   /* client went away */
    }
    return res;
}

/* =========================================================================
 *  HTTP servers
 * ========================================================================= */
static void start_http_server(void)
{
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = HTTP_PORT;
    config.max_uri_handlers = 10;
    config.stack_size = 8192;            /* /scan builds JSON on this stack */
    config.lru_purge_enable = true;      /* drop idle sockets, never stall  */

    ESP_ERROR_CHECK(httpd_start(&server, &config));

    const httpd_uri_t routes[] = {
        { .uri = "/",          .method = HTTP_GET, .handler = root_handler },
        { .uri = "/capture",   .method = HTTP_GET, .handler = capture_handler },
        { .uri = "/status",    .method = HTTP_GET, .handler = status_handler },
        { .uri = "/camconfig", .method = HTTP_GET, .handler = camconfig_handler },
        { .uri = "/save",      .method = HTTP_GET, .handler = save_handler },
        { .uri = "/scan",      .method = HTTP_GET, .handler = scan_handler },
        { .uri = "/connect",   .method = HTTP_GET, .handler = connect_handler },
        { .uri = "/forget",    .method = HTTP_GET, .handler = forget_handler },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &routes[i]));
    }
    ESP_LOGI(TAG, "HTTP server listening on port %d", HTTP_PORT);
}

/* Separate server for /stream: its handler blocks for as long as a viewer is
 * connected, and ESP-IDF's httpd serves one request at a time per instance —
 * sharing a server with it would freeze /status, /scan, /connect, etc. */
static void start_stream_server(void)
{
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = HTTP_STREAM_PORT;
    config.ctrl_port    = config.ctrl_port + 1;   /* must differ from the other server */
    config.max_uri_handlers = 2;
    config.stack_size = 8192;

    ESP_ERROR_CHECK(httpd_start(&server, &config));
    const httpd_uri_t stream_uri = { .uri = "/stream", .method = HTTP_GET, .handler = stream_handler };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &stream_uri));
    ESP_LOGI(TAG, "Stream server listening on port %d", HTTP_STREAM_PORT);
}

/* =========================================================================
 *  Entry point
 * ========================================================================= */
void app_main(void)
{
    /* NVS is required by the Wi-Fi driver and holds our settings. */
    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    settings_load();
    cam_init();

    wifi_common_init();
    bool ap_mode = true;
    if (s_cfg.sta_ssid[0]) {
        /* Saved router credentials: try to join, fall back to hotspot. */
        if (wifi_start_sta(WIFI_STA_TIMEOUT_SECS)) {
            ap_mode = false;
        } else {
            ESP_LOGW(TAG, "Falling back to hotspot mode.");
            s_want_sta = false;
            esp_wifi_stop();
            wifi_start_ap();
        }
    } else {
        /* No credentials yet: hotspot so the user can set things up. */
        wifi_start_ap();
    }
    s_boot_done = true;

    mdns_start();
    if (ap_mode) xTaskCreate(dns_task, "dns", 3072, NULL, 4, NULL);

    start_http_server();
    start_stream_server();

    ESP_LOGI(TAG, "Ready. mode=%s  url=http://%s/  (http://%s.local/)",
             s_netmode, s_ip, MDNS_HOSTNAME);
}
