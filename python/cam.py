#!/usr/bin/env python3
"""
cam.py — control the XIAO ESP32-S3 camera web server over Wi-Fi.

Talks to the board's HTTP API (see ../src/main.c). Pure standard library —
no `pip install` needed. The live video itself is best viewed in a browser
at http://<host>/ (or http://originsesp.local/) — this tool is for the
settings/status side of the API.

Examples
--------
    # First boot: connect your PC/phone to the board's hotspot
    # "Origins_ESP32" (password 12345678); the board is at 192.168.4.1
    # (the default host, so --host can be omitted).
    python cam.py status
    python cam.py scan                              # list nearby networks
    python cam.py connect "MyRouter" "secret123"    # join a router + reboot

    # Board joined your router (STA mode): use its IP on that network
    python cam.py --host 192.168.1.42 framesize svga
    python cam.py --host 192.168.1.42 quality 10
    python cam.py --host 192.168.1.42 save          # persist to flash
    python cam.py --host 192.168.1.42 status

Set a default host once with the ESP_CAM_HOST environment variable.
"""
import argparse
import os
import sys
import urllib.parse
import urllib.request

FRAMESIZES = ("qqvga", "qvga", "cif", "vga", "svga", "xga", "sxga", "uxga")


def call(host, port, path, timeout=8.0):
    url = f"http://{host}:{port}{path}"
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return r.read().decode(errors="replace").strip()


def main(argv=None):
    p = argparse.ArgumentParser(
        description="Control the XIAO ESP32-S3 camera web server over Wi-Fi.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    p.add_argument("--host", default=os.environ.get("ESP_CAM_HOST", "192.168.4.1"),
                   help="board IP/hostname (default: %(default)s, the hotspot gateway)")
    p.add_argument("--port", type=int, default=80, help="HTTP port (default: 80)")
    p.add_argument("args", nargs=argparse.REMAINDER,
                   help="command: 'framesize <name>', 'quality N', 'scan', "
                        "'connect SSID [PASS]', 'forget', 'save', 'status'")
    a = p.parse_args(argv)

    args = a.args
    try:
        if not args or args[0] == "status":
            print(call(a.host, a.port, "/status"))
            return 0

        cmd = args[0].lower()

        if cmd == "framesize" and len(args) >= 2 and args[1].lower() in FRAMESIZES:
            print(call(a.host, a.port, f"/camconfig?framesize={args[1].lower()}"))
        elif cmd == "quality" and len(args) >= 2:
            print(call(a.host, a.port, f"/camconfig?quality={int(args[1])}"))
        elif cmd == "save":
            print(call(a.host, a.port, "/save"))
        elif cmd == "scan":
            import json
            nets = json.loads(call(a.host, a.port, "/scan", timeout=15))
            for n in sorted(nets, key=lambda x: -x["rssi"]):
                lock = "locked" if n["sec"] else "open  "
                print(f"  {n['rssi']:4d} dBm  {lock}  {n['ssid']}")
            if not nets:
                print("  (no networks found)")
        elif cmd == "connect" and len(args) >= 2:
            ssid = args[1]
            pw = args[2] if len(args) >= 3 else ""
            q = urllib.parse.urlencode({"ssid": ssid, "pass": pw})
            print(call(a.host, a.port, f"/connect?{q}"))
            print("The board reboots now. If it joins, find its new IP on that "
                  "network; if not, it returns as hotspot 'Origins_ESP32' "
                  "at 192.168.4.1.")
        elif cmd == "forget":
            print(call(a.host, a.port, "/forget"))
        else:
            p.error(f"unknown command: {' '.join(args)!r}\n"
                    f"try 'framesize <{'|'.join(FRAMESIZES)}>', 'quality N', "
                    f"scan, connect, forget, save, status")
    except KeyboardInterrupt:
        print()
    except urllib.error.URLError as e:
        print(f"error: could not reach the board at {a.host}:{a.port} ({e.reason})",
              file=sys.stderr)
        print("  • Is the board powered and on the network?", file=sys.stderr)
        print("  • STA mode: use the board's IP on your router.", file=sys.stderr)
        print("  • Hotspot mode: join Wi-Fi 'Origins_ESP32' (pwd 12345678), "
              "host is 192.168.4.1.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
