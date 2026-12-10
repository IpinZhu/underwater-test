"""Decode UWPG Flash pages to CSV. Standard library only; sensor axes remain native."""
from __future__ import annotations
import argparse
import csv
from datetime import datetime, timedelta, timezone
import struct
import sys
import zlib
from pathlib import Path
from typing import NamedTuple

PAGE = 256
MAGIC = 0x47505755
MARKER = 0xC0DEC0DE
TYPES = {1: "acceleration", 2: "gyro", 3: "magnetic", 4: "pressure", 5: "voltage", 6: "diagnostics"}

ACCEL_RANGES = (2, 3, 4, 6, 8, 12, 16, 24)
GYRO_RANGES = (125, 250, 500, 1000, 2000)

class Metadata(NamedTuple):
    coefficients: tuple[int, ...]
    surface: int
    utc_start_ms: int | None
    accel_range: int
    gyro_range: int


def div(a: int, b: int) -> int:
    """C++ signed division truncates toward zero."""
    return (abs(a) // abs(b)) * (-1 if (a < 0) != (b < 0) else 1)

def compensate(c: tuple[int, ...], d1: int, d2: int) -> tuple[int, int]:
    dt = d2 - c[5] * 256
    temp = 2000 + div(dt * c[6], 8388608)
    sens = c[1] * 32768 + div(c[3] * dt, 256)
    off = c[2] * 65536 + div(c[4] * dt, 128)
    delta = temp - 2000
    if temp < 2000:
        ti, oi, si = div(3 * dt * dt, 8589934592), div(3 * delta * delta, 2), div(5 * delta * delta, 8)
        if temp < -1500:
            oi += 7 * (temp + 1500) ** 2
            si += 4 * (temp + 1500) ** 2
    else:
        ti, oi, si = div(2 * dt * dt, 137438953472), div(delta * delta, 16), 0
    return div(div(d1 * (sens - si), 2097152) - (off - oi), 8192) * 10, temp - ti

def valid(page: bytes) -> bool:
    if len(page) != PAGE or struct.unpack_from("<I", page)[0] != MAGIC or page[4] != 1 or page[5] > 2:
        return False
    count, = struct.unpack_from("<H", page, 6)
    size, = struct.unpack_from("<H", page, 16)
    crc, marker = struct.unpack_from("<II", page, 248)
    return (count <= 19 and size <= 228 and (page[5] != 1 or size == count * 12)
            and marker == MARKER and zlib.crc32(page[:248]) == crc)

def records(data: bytes, density: float = 997.0):
    metadata: dict[int, Metadata | None] = {}
    bad_ranges: set[tuple[int, int]] = set()
    bad_time_sessions: set[int] = set()
    pages = []
    for offset in range(0, len(data), PAGE):
        p = data[offset:offset + PAGE]
        if not valid(p):
            if p and p != b"\xff" * len(p):
                print(f"warning: rejected incomplete/corrupt page at dump offset 0x{offset:x}", file=sys.stderr)
            continue
        session, = struct.unpack_from("<I", p, 12)
        if p[5] == 0:
            size, = struct.unpack_from("<H", p, 16)
            meta = None
            if size >= 44 and (p[20:28] == b"UWCFG001" or (p[20:28] == b"UWCFG002" and size >= 61)):
                surface, = struct.unpack_from("<i", p, 40)
                utc_start_ms = None
                if p[20:28] == b"UWCFG002" and p[80] == 1:
                    utc_start_ms, = struct.unpack_from("<Q", p, 72)
                    if not 1577836800000 <= utc_start_ms < 4102444800000:
                        print(f"warning: invalid UTC anchor in session {session}", file=sys.stderr)
                        utc_start_ms = None
                accel_range, gyro_range = struct.unpack_from("<HH", p, 36)
                meta = Metadata(struct.unpack_from("<8H", p, 48), surface, utc_start_ms, accel_range, gyro_range)
            if session in metadata and metadata[session] != meta:
                print(f"warning: conflicting metadata in session {session}", file=sys.stderr)
                meta = None
            metadata[session] = meta
        elif p[5] == 1:
            pages.append(offset)
    for offset in pages:
        p = data[offset:offset + PAGE]
        session, = struct.unpack_from("<I", p, 12)
        meta = metadata.get(session)
        count, = struct.unpack_from("<H", p, 6)
        for i in range(count):
            r = p[20 + i * 12:32 + i * 12]
            kind, flags, time_us = struct.unpack_from("<BBI", r)
            row = {"session": session, "type": TYPES.get(kind, f"unknown_{kind}"), "time_us": time_us, "flags": flags}
            utc_anchor = meta.utc_start_ms if meta else None
            if utc_anchor is not None and time_us > 600000000 and session not in bad_time_sessions:
                print(f"warning: session {session} has relative time beyond 600s; retain time_us without UTC conversion", file=sys.stderr)
                bad_time_sessions.add(session)
            if utc_anchor is not None and time_us <= 600000000:
                utc_ms = utc_anchor + time_us // 1000
                seconds, milliseconds = divmod(utc_ms, 1000)
                row["utc_ms"] = utc_ms
                row["utc_iso"] = (datetime.fromtimestamp(seconds, timezone.utc) + timedelta(milliseconds=milliseconds)).isoformat(timespec="milliseconds").replace("+00:00", "Z")
            if kind == 4:
                d1, d2 = int.from_bytes(r[6:9], "little"), int.from_bytes(r[9:12], "little")
                row.update(d1=d1, d2=d2)
                if meta:
                    pa, temp = compensate(meta.coefficients, d1, d2)
                    row.update(pressure_pa=pa, temperature_c=temp / 100, depth_m=(pa - meta.surface) / (density * 9.80665))
            else:
                xyz = struct.unpack_from("<3h", r, 6)
                row.update(zip(("raw_x", "raw_y", "raw_z"), xyz))
                if kind in (1, 2):
                    supported, units = (ACCEL_RANGES, "g") if kind == 1 else (GYRO_RANGES, "deg/s")
                    full_scale = (meta.accel_range if kind == 1 else meta.gyro_range) if meta else None
                    if full_scale not in supported:
                        if (session, kind) not in bad_ranges:
                            print(f"warning: missing or unsupported {TYPES[kind]} range in session {session}; retaining raw values", file=sys.stderr)
                            bad_ranges.add((session, kind))
                        yield row
                        continue
                    scale = full_scale / 32768
                else:
                    scale, units = {3: (0.15, "uT"), 5: (1, "mV"), 6: (1, "count")}.get(kind, (1, "raw"))
                row.update(zip(("x", "y", "z"), (v * scale for v in xyz)))
                row["units"] = units
            yield row

FIELDS = ["session", "type", "time_us", "flags", "raw_x", "raw_y", "raw_z",
          "x", "y", "z", "units", "d1", "d2", "pressure_pa", "temperature_c", "depth_m", "utc_ms", "utc_iso"]
def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("input", type=Path)
    ap.add_argument("output", type=Path)
    ap.add_argument("--density", type=float, default=997.0)
    args = ap.parse_args()
    if args.density <= 0:
        ap.error("--density must be positive")
    with args.output.open("w", newline="", encoding="utf-8-sig") as stream:
        writer = csv.DictWriter(stream, FIELDS)
        writer.writeheader()
        for row in records(args.input.read_bytes(), args.density):
            writer.writerow(row)
if __name__ == "__main__":
    main()