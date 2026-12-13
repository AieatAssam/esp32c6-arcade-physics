#!/usr/bin/env python3
"""Capture live 320x172 RGB565 frames from the ESP32-C6 over USB Serial/JTAG and save PNGs."""

import os
import re
import struct
import sys
import time
import zlib
import serial

PORT = os.environ.get("ESPPORT", "/dev/cu.usbmodem101")
BAUD = 115200
W, H = 320, 172
OUT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "captures"))

MODES = [
    ("0", "00_launcher",     1.4, []),
    ("1", "01_cyber_flap",   1.2, [0.35, 0.70, 1.05]),
    ("2", "02_neon_dash",    1.3, [0.40, 0.85]),
    ("3", "03_cave_thruster",1.3, [0.30, 0.75]),
    ("4", "04_orbit_sling",  1.3, [0.45]),
    ("5", "05_falling_sand", 2.0, [0.50, 1.20]),
    ("6", "06_fluid_vortex", 2.2, [0.60, 1.35]),
    ("7", "07_gravity_swarm",1.8, [0.70]),
    ("8", "08_wave_tank",    2.8, [0.50]),
]


def rgb565_to_rgb888_rows(raw: bytes):
    rows = []
    stride = W * 2
    for y in range(H):
        row = bytearray(1 + W * 3)
        row[0] = 0  # PNG filter type None
        line = raw[y * stride : (y + 1) * stride]
        for x in range(W):
            px = line[2 * x] | (line[2 * x + 1] << 8)
            r5 = (px >> 11) & 0x1F
            g6 = (px >> 5) & 0x3F
            b5 = px & 0x1F
            row[1 + 3 * x]     = (r5 << 3) | (r5 >> 2)
            row[1 + 3 * x + 1] = (g6 << 2) | (g6 >> 4)
            row[1 + 3 * x + 2] = (b5 << 3) | (b5 >> 2)
        rows.append(bytes(row))
    return rows


def write_png(path: str, width: int, height: int, rgb_rows):
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    raw = b"".join(rgb_rows)
    idat = zlib.compress(raw, level=6)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def make_contact_sheet(images_rgb_rows, out_path: str):
    cols, rows_n = 3, 3
    pad = 8
    cw = cols * W + (cols + 1) * pad
    ch = rows_n * H + (rows_n + 1) * pad
    sheet = [bytearray([0] + [12, 16, 28] * cw) for _ in range(ch)]
    for idx, img_rows in enumerate(images_rgb_rows[:9]):
        gx = idx % cols
        gy = idx // cols
        ox = pad + gx * (W + pad)
        oy = pad + gy * (H + pad)
        for y in range(H):
            dst = sheet[oy + y]
            src = img_rows[y]
            dst[1 + ox * 3 : 1 + (ox + W) * 3] = src[1 : 1 + W * 3]
    write_png(out_path, cw, ch, [bytes(r) for r in sheet])


def read_status(ser: serial.Serial) -> str:
    ser.reset_input_buffer()
    ser.write(b"s")
    ser.flush()
    deadline = time.time() + 1.5
    buf = b""
    while time.time() < deadline:
        chunk = ser.read(512)
        if chunk:
            buf += chunk
            m = re.search(rb"STATUS [^\r\n]+", buf)
            if m:
                return m.group(0).decode("utf-8", errors="replace")
    return f"TIMEOUT ({buf!r})"


def capture_frame(ser: serial.Serial) -> bytes:
    ser.reset_input_buffer()
    ser.write(b"f")
    ser.flush()
    deadline = time.time() + 6.0
    buf = bytearray()
    marker = b"FRAME_BEGIN 320 172\n"
    end_marker = b"\nFRAME_END"
    expected_payload = W * H * 2

    while time.time() < deadline:
        chunk = ser.read(4096)
        if chunk:
            buf.extend(chunk)
            idx = buf.find(marker)
            if idx != -1:
                start = idx + len(marker)
                if len(buf) >= start + expected_payload + len(end_marker):
                    payload = bytes(buf[start : start + expected_payload])
                    tail = bytes(buf[start + expected_payload : start + expected_payload + 32])
                    if b"FRAME_END" not in tail:
                        raise RuntimeError(f"Missing FRAME_END marker, got tail={tail!r}")
                    return payload
    raise RuntimeError(f"Timed out capturing frame (got {len(buf)} bytes, head={bytes(buf[:120])!r})")


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    ser = serial.Serial(PORT, BAUD, timeout=0.15)
    # Trigger clean reset and read boot banner
    ser.dtr = False
    ser.rts = True
    time.sleep(0.1)
    ser.rts = False
    boot_end = time.time() + 2.5
    boot_buf = b""
    while time.time() < boot_end:
        c = ser.read(2048)
        if c:
            boot_buf += c
    boot_txt = boot_buf.decode("utf-8", errors="replace")
    print("=== BOOT LOG ===")
    print(boot_txt.strip())

    sheet_rows = []
    for cmd, name, wait_s, taps in MODES:
        ser.write(cmd.encode("ascii"))
        ser.flush()
        t0 = time.time()
        tap_idx = 0
        while True:
            elapsed = time.time() - t0
            if tap_idx < len(taps) and elapsed >= taps[tap_idx]:
                ser.write(b"b")
                ser.flush()
                tap_idx += 1
            if elapsed >= wait_s:
                break
            time.sleep(0.02)

        status = read_status(ser)
        print(f"[{name}] {status}")
        raw = capture_frame(ser)
        rows = rgb565_to_rgb888_rows(raw)
        out_png = os.path.join(OUT_DIR, f"{name}.png")
        write_png(out_png, W, H, rows)
        sheet_rows.append(rows)
        print(f"  saved {out_png} ({len(raw)} bytes)")

    # Return device to animated launcher
    ser.write(b"0")
    ser.flush()
    ser.close()

    sheet_path = os.path.join(OUT_DIR, "contact_sheet.png")
    make_contact_sheet(sheet_rows, sheet_path)
    print(f"Saved contact sheet: {sheet_path}")


if __name__ == "__main__":
    main()
