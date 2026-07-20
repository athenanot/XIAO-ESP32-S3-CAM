/*
 * app_config.h  —  Settings for the web-viewable Wi-Fi camera.
 *
 * Board : Seeed Studio XIAO ESP32-S3 Sense (8 MB flash + 8 MB PSRAM, dual-core
 *         Xtensa LX7, 2.4 GHz Wi-Fi 4 + BLE 5) with the Sense camera add-on
 *         board attached (OV2640 / OV3660 / OV5640 sensor — auto-detected by
 *         the camera driver over SCCB, so any of the three works unmodified).
 *
 * Ported from the XIAO-ESP32-S3 RGBW-LED build of this project: the LED
 * driver is gone, replaced with the onboard camera streamed live over HTTP.
 * The Wi-Fi setup flow is unchanged — no credentials in the firmware, the
 * board boots as a hotspot on first power-up, you pick a router from the web
 * page at http://192.168.4.1/, and it reboots to join it, falling back to
 * the hotspot if the network can't be reached.
 *
 * Everything below is a compile-time default; the live values are stored in
 * NVS flash and edited from the browser. Change a value here, then re-flash
 * with `./flash.sh`.
 *
 *   XIAO ESP32-S3 Sense camera connector -> GPIO map (fixed by the board,
 *   not user-wireable — the ribbon cable only fits one connector):
 *     XCLK=10  SIOD(SDA)=40  SIOC(SCL)=39  VSYNC=38  HREF=47  PCLK=13
 *     Y9=48 Y8=11 Y7=12 Y6=14 Y5=16 Y4=18 Y3=17 Y2=15
 *     PWDN/RESET: not wired (-1) — the Sense board ties them off itself.
 */
#pragma once

#include "sdkconfig.h"
#include "esp_camera.h"

/* =========================================================================
 *  Camera — XIAO ESP32-S3 Sense onboard connector
 * ========================================================================= */
#define CAM_PWDN_GPIO       -1
#define CAM_RESET_GPIO      -1
#define CAM_XCLK_GPIO       10
#define CAM_SIOD_GPIO       40
#define CAM_SIOC_GPIO       39
#define CAM_Y9_GPIO         48
#define CAM_Y8_GPIO         11
#define CAM_Y7_GPIO         12
#define CAM_Y6_GPIO         14
#define CAM_Y5_GPIO         16
#define CAM_Y4_GPIO         18
#define CAM_Y3_GPIO         17
#define CAM_Y2_GPIO         15
#define CAM_VSYNC_GPIO      38
#define CAM_HREF_GPIO       47
#define CAM_PCLK_GPIO       13

/* 20 MHz is the safe common XCLK for OV2640/OV3660/OV5640 alike. */
#define CAM_XCLK_FREQ_HZ    20000000

/* Defaults used on first boot (before anything is saved from the web page).
 * The resolution picker in the web UI (see main.c) only offers sizes up to
 * UXGA (1600x1200) — the largest common to all three supported sensors
 * (it's OV2640's max) — so every option there is safe regardless of which
 * sensor is actually fitted. */
#define DEFAULT_FRAMESIZE   FRAMESIZE_VGA   /* 640x480 — good default latency */
#define DEFAULT_QUALITY     12              /* JPEG quality: 4 (best) .. 63 (worst) */
#define QUALITY_MIN         4
#define QUALITY_MAX         63

/* =========================================================================
 *  Wi-Fi
 * ========================================================================= */
/* --- Hotspot (AP) the board creates when it has no (working) router ------ */
#define AP_SSID             "Origins_ESP32"
#define AP_PASS             "12345678"      /* min 8 chars for WPA2            */
#define AP_CHANNEL          1
#define AP_MAX_CONN         4
/* The board is always reachable at http://192.168.4.1/ in hotspot mode
 * (the ESP-IDF SoftAP default gateway address).                               */

/* --- Station (router) behaviour ------------------------------------------ */
/* Router credentials are entered from the web page and stored in NVS.
 * If the saved network can't be joined, the board retries this many times
 * (within the timeout) and then falls back to hotspot mode automatically.     */
#define WIFI_STA_MAX_RETRY    6
#define WIFI_STA_TIMEOUT_SECS 25

/* =========================================================================
 *  Friendly addresses (instead of the raw IP)
 * ========================================================================= */
/* mDNS host name -> http://originsesp.local/ (works in hotspot AND router
 * mode on any mDNS-capable client: macOS, iOS, Android, Windows 10+, Linux). */
#define MDNS_HOSTNAME       "originsesp"

/* In hotspot mode the board also runs a tiny DNS server that answers every
 * lookup with 192.168.4.1, so http://originsesp.com/ (or any name) opens the
 * page. On your router this can't work — use originsesp.local there.          */
#define AP_DOMAIN           "originsesp.com"

/* =========================================================================
 *  HTTP server / storage
 * ========================================================================= */
#define HTTP_PORT           80   /* control page, status, settings           */
#define HTTP_STREAM_PORT    81   /* MJPEG stream — own server so a long-lived
                                  * viewer connection can't block everything
                                  * else (ESP-IDF's httpd serves one request
                                  * at a time per server instance).           */
#define NVS_NAMESPACE       "camcfg"    /* NVS namespace holding the settings  */
#define SCAN_MAX_AP         20          /* max networks returned by /scan      */
