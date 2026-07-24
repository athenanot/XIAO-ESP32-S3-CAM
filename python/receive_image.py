#!/usr/bin/env python3
"""
receive_image.py — receive live video (or single snapshots) sent by
send_image.py and show it in a live window (and optionally save every
frame to disk). Run this on the destination machine (the IP you pass to
send_image.py's --dest).

The network/protocol part is standard library only; live display uses
OpenCV (`pip install opencv-python`) purely to decode a JPEG and put it on
screen — swap `show_frame()` for any other viewer if you'd rather not take
that dependency. See send_image.py for the sender side of the same protocol.

Wire protocol (must match send_image.py)
------------------------------------------
One TCP connection carries an unbounded sequence of frames (or just one,
if the sender used send_image.py --once). Each frame is:
    1. 4 bytes: image size in bytes, big-endian unsigned int
    2. that many bytes: the raw JPEG data
The connection stays open for as long as the sender has frames to send.

Usage
-----
    python receive_image.py                     # live window on 0.0.0.0:5001
    python receive_image.py --out ./received     # also save every frame
    python receive_image.py --no-show            # headless: save/log only
    python receive_image.py --port 6000

Press 'q' in the live window (or Ctrl-C in the terminal) to quit.
"""
import argparse
import datetime
import os
import socket
import struct
import sys

try:
    import cv2
    import numpy as np
    HAVE_CV2 = True
except ImportError:
    HAVE_CV2 = False

DEFAULT_PORT = 5001
WINDOW_NAME = "XIAO ESP32-S3 — live feed (press q to quit)"


def recv_exact(conn, n):
    """Read exactly n bytes from conn, or None if the peer hangs up first."""
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            return None
        buf.extend(chunk)
    return bytes(buf)


def recv_one_frame(conn):
    """Read one length-prefixed JPEG off the wire. None means the sender
    closed the connection (end of this sequence, not necessarily an error)."""
    header = recv_exact(conn, 4)
    if header is None:
        return None
    (size,) = struct.unpack(">I", header)
    return recv_exact(conn, size)


def show_frame(jpeg_bytes):
    """Decode a JPEG and put it in the live window. Returns False if the
    user pressed 'q' (caller should stop)."""
    frame = cv2.imdecode(np.frombuffer(jpeg_bytes, dtype=np.uint8), cv2.IMREAD_COLOR)
    if frame is None:
        print("warning: received data that isn't a valid JPEG, skipping", file=sys.stderr)
        return True
    cv2.imshow(WINDOW_NAME, frame)
    return (cv2.waitKey(1) & 0xFF) != ord('q')


def save_frame(jpeg_bytes, out_dir):
    ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S_%f")[:-3]
    path = os.path.join(out_dir, f"img_{ts}.jpg")
    with open(path, "wb") as f:
        f.write(jpeg_bytes)
    return path


def parse_args(argv):
    p = argparse.ArgumentParser(
        description="Receive live video from send_image.py; show it live and/or save frames to disk.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    p.add_argument("--port", type=int, default=DEFAULT_PORT,
                    help="port to listen on (default: %(default)s)")
    p.add_argument("--out", default=None,
                    help="directory to save every received frame in (default: don't save)")
    p.add_argument("--no-show", action="store_true",
                    help="don't open a live window, just save/log (useful on a headless machine)")
    return p.parse_args(argv)


def handle_connection(conn, addr, show, out_dir):
    """Read frames from one connection until it closes or 'q' is pressed.
    Returns False if the caller should stop entirely (user pressed 'q')."""
    print(f"{addr[0]}: connected")
    frame_count = 0
    while True:
        data = recv_one_frame(conn)
        if data is None:
            break
        frame_count += 1
        if out_dir:
            path = save_frame(data, out_dir)
            print(f"{addr[0]}: saved {len(data)} bytes -> {path}")
        elif frame_count == 1 or frame_count % 30 == 0:
            print(f"{addr[0]}: frame {frame_count} ({len(data)} bytes)")
        if show and not show_frame(data):
            print("'q' pressed, stopping.")
            return False
    print(f"{addr[0]}: disconnected after {frame_count} frame(s)")
    return True


def main(argv=None):
    a = parse_args(argv)
    show = not a.no_show

    if show and not HAVE_CV2:
        print("OpenCV isn't installed (pip install opencv-python) — "
              "continuing without the live window.", file=sys.stderr)
        show = False

    if a.out:
        os.makedirs(a.out, exist_ok=True)

    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as srv:
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("0.0.0.0", a.port))
        srv.listen(1)
        print(f"listening on 0.0.0.0:{a.port}"
              + (f", saving to {a.out}/" if a.out else "")
              + (" — live window on" if show else " — no live window")
              + " (Ctrl-C to stop)")

        try:
            while True:
                conn, addr = srv.accept()
                with conn:
                    keep_going = handle_connection(conn, addr, show, a.out)
                if not keep_going:
                    break
        finally:
            if HAVE_CV2:
                cv2.destroyAllWindows()
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        print()
