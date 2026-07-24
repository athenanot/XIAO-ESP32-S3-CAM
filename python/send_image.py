#!/usr/bin/env python3
"""
send_image.py — capture live video from the XIAO ESP32-S3 camera and relay
it, frame by frame, to another machine over the network by IP address.

Written to be read and modified: standard library only (no pip installs),
one job per function, and the wire format documented below rather than
buried in a library — so it's easy to port to another language or bolt onto
a different project. Run receive_image.py on the destination machine to
watch what this sends, live.

How it works
------------
The camera's /stream endpoint is an MJPEG feed (multipart/x-mixed-replace):
one JPEG frame after another over a single long-lived HTTP connection, as
fast as the camera can produce them. This script reads that stream and
re-sends each frame, unmodified, over a single TCP connection to --dest —
so the destination sees the same live video, just relayed over a plain
socket instead of HTTP.

Wire protocol (see also receive_image.py)
------------------------------------------
One TCP connection carries an unbounded sequence of frames. Each frame is:
    1. a 4-byte big-endian unsigned integer: the JPEG size in bytes
    2. that many bytes of raw JPEG data
No other framing — no extra headers, no handshake. The connection stays
open for as long as frames are being sent; closing it (Ctrl-C, or the
camera going away) ends the sequence.

Usage
-----
    # live video: relay the camera's stream to 10.0.0.5 until Ctrl-C
    python send_image.py --dest 10.0.0.5

    # just one still frame instead of continuous video
    python send_image.py --dest 10.0.0.5 --once

    # camera has joined a router instead of running its default hotspot
    python send_image.py --cam-host 192.168.1.42 --dest 10.0.0.5

Set ESP_CAM_HOST to avoid typing --cam-host every time.
"""
import argparse
import os
import socket
import struct
import sys
import urllib.error
import urllib.request

DEFAULT_CAM_PORT = 80          # /capture lives on the board's main HTTP server
DEFAULT_CAM_STREAM_PORT = 81   # /stream has its own server — see the firmware's README
DEFAULT_DEST_PORT = 5001
CHUNK_SIZE = 4096


def grab_one_frame(cam_host, cam_port, timeout=8.0):
    """Fetch a single JPEG snapshot from the camera's /capture endpoint."""
    url = f"http://{cam_host}:{cam_port}/capture"
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return r.read()


def iter_stream_frames(cam_host, cam_port, timeout=10.0):
    """Yield successive JPEG frames from the camera's /stream (MJPEG) endpoint.

    MJPEG (multipart/x-mixed-replace) is just repeated
    "Content-Length: N\\r\\n\\r\\n" + N bytes of JPEG, over one HTTP
    connection. This reads and reassembles that into whole frames, one at a
    time, regardless of how the underlying TCP packets happen to be chopped up.
    """
    url = f"http://{cam_host}:{cam_port}/stream"
    with urllib.request.urlopen(url, timeout=timeout) as resp:
        buf = b""
        while True:
            chunk = resp.read(CHUNK_SIZE)
            if not chunk:
                return  # camera closed the stream
            buf += chunk
            while True:
                marker = b"Content-Length:"
                i = buf.find(marker)
                if i == -1:
                    break
                line_end = buf.find(b"\r\n", i)
                headers_end = buf.find(b"\r\n\r\n", i)
                if line_end == -1 or headers_end == -1:
                    break  # haven't received the full header yet
                try:
                    length = int(buf[i + len(marker):line_end].strip())
                except ValueError:
                    buf = buf[headers_end + 4:]
                    continue
                data_start = headers_end + 4
                data_end = data_start + length
                if len(buf) < data_end:
                    break  # haven't received the full frame yet
                yield buf[data_start:data_end]
                buf = buf[data_end:]


def send_frame(sock, jpeg_bytes):
    """Send one JPEG on an already-open socket, length-prefixed."""
    sock.sendall(struct.pack(">I", len(jpeg_bytes)))
    sock.sendall(jpeg_bytes)


def parse_args(argv):
    p = argparse.ArgumentParser(
        description="Relay live video from the XIAO ESP32-S3 camera to a destination IP.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    p.add_argument("--cam-host", default=os.environ.get("ESP_CAM_HOST", "192.168.4.1"),
                    help="camera's IP/hostname (default: %(default)s, the hotspot gateway)")
    p.add_argument("--cam-port", type=int, default=DEFAULT_CAM_PORT,
                    help="camera's HTTP port, for /capture (default: %(default)s)")
    p.add_argument("--cam-stream-port", type=int, default=DEFAULT_CAM_STREAM_PORT,
                    help="camera's MJPEG stream port, for /stream (default: %(default)s)")
    p.add_argument("--dest", required=True,
                    help="destination IP/hostname to send video to")
    p.add_argument("--dest-port", type=int, default=DEFAULT_DEST_PORT,
                    help="destination port (default: %(default)s)")
    p.add_argument("--once", action="store_true",
                    help="send a single still frame (via /capture) and exit, "
                         "instead of relaying the live stream")
    return p.parse_args(argv)


def main(argv=None):
    a = parse_args(argv)

    if a.once:
        jpeg = grab_one_frame(a.cam_host, a.cam_port)
        with socket.create_connection((a.dest, a.dest_port), timeout=8.0) as s:
            send_frame(s, jpeg)
        print(f"sent 1 frame ({len(jpeg)} bytes) to {a.dest}:{a.dest_port}")
        return 0

    print(f"relaying live video from {a.cam_host}:{a.cam_stream_port} "
          f"to {a.dest}:{a.dest_port} (Ctrl-C to stop)")
    count = 0
    try:
        with socket.create_connection((a.dest, a.dest_port), timeout=8.0) as dest_sock:
            for frame in iter_stream_frames(a.cam_host, a.cam_stream_port):
                send_frame(dest_sock, frame)
                count += 1
                if count % 10 == 1:
                    print(f"sent {count} frame(s) so far (latest {len(frame)} bytes)")
    except KeyboardInterrupt:
        print()
    except (urllib.error.URLError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    print(f"done — sent {count} frame(s) total")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
