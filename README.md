# XIAO ESP32-S3 Sense — Web-viewable Wi-Fi camera

Firmware for the **Seeed Studio XIAO ESP32-S3** with the **Sense** camera
add-on board attached (OV2640 / OV3660 / OV5640 — auto-detected, so whichever
sensor is fitted just works). It streams live video to a phone-friendly web
page with adjustable resolution and JPEG quality, using the same
router-like Wi-Fi setup flow as the sibling projects. No Wi-Fi credentials
are baked into the firmware.

This is a port of the sibling [`XIAO-ESP32-S3`](../XIAO-ESP32-S3) RGBW-LED
project: the LED driver is removed entirely and replaced with the onboard
camera. The Wi-Fi/Settings side (scan, connect, forget, hotspot fallback,
mDNS) is unchanged.

## Wiring

The camera ribbon cable plugs into the connector on the back of the XIAO
ESP32-S3 (the Sense expansion board) — there's only one connector it fits,
so there's nothing to wire by hand. The pin map below is fixed by the board,
listed here only for reference:

| Signal | GPIO | Signal | GPIO |
| ------ | ---- | ------ | ---- |
| XCLK   | 10   | Y6     | 14   |
| SIOD (SDA) | 40 | Y5   | 16   |
| SIOC (SCL) | 39 | Y4   | 18   |
| VSYNC  | 38   | Y3     | 17   |
| HREF   | 47   | Y2     | 15   |
| PCLK   | 13   | PWDN/RESET | not wired |
| Y9     | 48   | Y8     | 11   |
| Y7     | 12   |        |      |

Set in [`include/app_config.h`](include/app_config.h) via the `CAM_*_GPIO` macros.

## Quick start

```bash
./install.sh     # one-time: ESP-IDF + ESP32-S3 (Xtensa) toolchain (multi-GB)
./flash.sh       # build, flash over USB-C, then open the serial monitor
```

If a sibling project (e.g. `../XIAO-ESP32-S3`) already has ESP-IDF under its
`./packages`, you can skip `install.sh` — `./build.sh` / `./flash.sh` reuse
that install and add the ESP32-S3 toolchain automatically.

Other helpers:

```bash
./build.sh       # compile only, no flashing
./monitor.sh     # watch serial output (Ctrl-] to exit)
```

## Using it

1. **First boot** — the board has no saved Wi-Fi, so it opens a hotspot:
   - SSID **`Origins_ESP32`**, password **`12345678`**
   - Join it, then browse to **http://192.168.4.1/** (or
     **http://originsesp.com/**, or **http://originsesp.local/**).
2. On the **Settings** tab, tap **Scan**, pick your router, enter its password
   and **Connect**. Credentials are saved to flash and the board reboots to join.
3. If it can't join the saved network it falls back to the hotspot, so it's
   always reachable again at 192.168.4.1.
4. On the **Control** tab: the live feed starts automatically. Pick a
   resolution and drag the **JPEG quality** slider — both apply immediately.
   Head to Settings → **Save** to persist them across reboots.

### Live view

The video is MJPEG (`multipart/x-mixed-replace`), served from a **second**
HTTP server on port 81 (`http://<board>:81/stream`) — the control page's
`<img>` tag points there directly. It's kept on its own server because
ESP-IDF's `esp_http_server` handles one request at a time per instance; a
stream that runs forever would otherwise block `/status`, `/scan`,
`/connect`, and everything else on port 80.

Only one viewer can watch the stream at a time — a second browser tab
opening the page will just wait its turn. That's a limitation of this simple
single-instance server, fine for personal/hobby use.

### If the picture doesn't show up

The Control tab's live-view card shows **"camera not detected — check the
ribbon cable"** if `esp_camera_init()` failed at boot (wrong/loose ribbon
cable is the most common cause). Wi-Fi and the rest of the page keep working
either way — only the stream is affected.

## HTTP API

| Route | Purpose |
| ----- | ------- |
| `/` | HTML control page |
| `/stream` | MJPEG live video (port 81, not 80 — see above) |
| `/capture` | one still JPEG frame (for scripts — see Image transfer below) |
| `/camconfig?framesize=&quality=` | change resolution (`qqvga`..`uxga`) / JPEG quality (4-63) |
| `/save` | persist current camera settings to NVS |
| `/scan` | JSON list of nearby Wi-Fi networks |
| `/connect?ssid=&pass=` | save router credentials + reboot to join |
| `/forget` | erase router credentials + reboot to hotspot |
| `/status` | JSON: cam_ok, framesize, quality, net, ip, names |

## Command-line client

[`python/cam.py`](python/cam.py) is a pure-stdlib client for the settings
side of the API (the video itself is easiest to view in a browser):

```bash
python python/cam.py status
python python/cam.py --host 192.168.1.42 framesize svga
python python/cam.py --host 192.168.1.42 quality 10
python python/cam.py --host 192.168.1.42 scan
python python/cam.py --host 192.168.1.42 save
```

Set `ESP_CAM_HOST` to avoid typing `--host` each time.

## Image transfer

[`python/send_image.py`](python/send_image.py) and
[`python/receive_image.py`](python/receive_image.py) are a minimal pair for
relaying the camera's **live video** to another machine by IP address —
handy for a pipeline that wants a plain socket feed rather than a
browser-viewable stream. The receiver shows the video in a live window as
it arrives.

Install OpenCV once, on the receiving machine (the only third-party
dependency in either script — everything else is standard library):

```bash
pip install opencv-python
```

Run the receiver on the destination machine first, and leave it running:

```bash
python python/receive_image.py                      # live window, 0.0.0.0:5001
python python/receive_image.py --out ./received      # also save every frame
python python/receive_image.py --no-show             # headless: save/log only
```

Then, anywhere that can reach the camera, start relaying:

```bash
python python/send_image.py --dest 10.0.0.5                       # live video, Ctrl-C to stop
python python/send_image.py --cam-host 192.168.1.42 --dest 10.0.0.5
python python/send_image.py --dest 10.0.0.5 --once                # just one still frame
```

Press **q** in the live window (or Ctrl-C in either terminal) to stop.

`send_image.py` reads the board's `/stream` endpoint (the same MJPEG feed
the web page's `<img>` tag uses) and relays each JPEG frame, unmodified,
over a single TCP socket to `--dest`: a 4-byte big-endian length prefix
followed by that many bytes of JPEG, repeated once per frame for as long as
the connection stays open. That's the entire wire format — no framework, no
serialization library — so it's easy to read, modify, or reimplement in
another language, with or without OpenCV. Both scripts document the
protocol again in their own docstrings.

## Configuration

Compile-time defaults live in [`include/app_config.h`](include/app_config.h):
camera pins, default resolution/quality, hotspot SSID/password, and
mDNS/hotspot names.

## Board notes

- **Target:** `esp32s3` (Xtensa LX7, dual-core), 8 MB flash — see
  `sdkconfig.defaults`.
- **PSRAM required:** the ESP32-S3R8's 8 MB Octal PSRAM holds the camera's
  frame buffers (`sdkconfig.defaults` enables `CONFIG_SPIRAM` in Octal mode).
  Frames above QVGA don't fit in internal RAM alone.
- **Console:** routed to the native USB-Serial/JTAG port, so flashing and
  monitoring share the one USB-C cable.
- **Partitions:** custom 6 MB app partition (`partitions.csv`).
- **No antenna switch:** like the plain XIAO ESP32-S3, this board has no RF
  switch to power on at boot — Wi-Fi works without any extra GPIO setup.
