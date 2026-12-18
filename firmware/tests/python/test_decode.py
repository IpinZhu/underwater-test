from contextlib import redirect_stderr
import csv
from datetime import datetime, timezone
import importlib.util
import io
import struct
import unittest
import zlib
from pathlib import Path
spec = importlib.util.spec_from_file_location("decoder", Path(__file__).resolve().parents[2] / "tools/decode_log.py")
decoder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(decoder)

def page(kind, session, payload, count=0):
    data = bytearray(b"\xff" * 256)
    struct.pack_into("<IBBHIIHH", data, 0, decoder.MAGIC, 1, kind, count, 0, session, len(payload), 0)
    data[20:20 + len(payload)] = payload
    struct.pack_into("<II", data, 248, zlib.crc32(data[:248]), decoder.MARKER)
    return bytes(data)

class DecodeTests(unittest.TestCase):
    def test_mixed_old_and_new_imu_ranges(self):
        rec = struct.pack("<BBIhhh", 1, 5, 12345, 16384, -16384, 0)
        gyro = struct.pack("<BBIhhh", 2, 5, 12345, 16384, 0, 0)
        old = bytearray(64)
        old[:8] = b"UWCFG001"
        struct.pack_into("<HH", old, 16, 24, 2000)
        new = bytearray(old)
        new[:8] = b"UWCFG002"
        struct.pack_into("<HH", new, 16, 16, 2000)
        log = page(0, 1, old) + page(1, 1, rec + gyro, 2)
        log += page(0, 2, new) + page(1, 2, rec + gyro, 2)
        rows = list(decoder.records(log))
        self.assertEqual([r["x"] for r in rows], [12, 1000, 8, 1000])
        self.assertEqual([r["raw_x"] for r in rows], [16384] * 4)
        self.assertEqual(rows[0]["y"], -12)
        self.assertEqual(rows[0]["time_us"], 12345)
        self.assertEqual(rows[2]["units"], "g")

    def test_missing_invalid_and_conflicting_imu_ranges_stay_raw(self):
        rec = struct.pack("<BBIhhh", 1, 5, 12345, 2048, -2048, 0)
        invalid = b"UWCFG001" + bytes(56)
        other = bytearray(invalid)
        struct.pack_into("<HH", other, 16, 16, 2000)
        log = page(1, 1, rec * 2, 2) + page(0, 2, invalid) + page(1, 2, rec, 1)
        log += page(0, 3, other) + page(1, 3, rec, 1) + page(0, 3, invalid)
        warnings = io.StringIO()
        with redirect_stderr(warnings):
            rows = list(decoder.records(log))
        self.assertEqual(len(rows), 4)
        for row in rows:
            self.assertEqual(row["raw_x"], 2048)
            self.assertNotIn("x", row)
            self.assertNotIn("units", row)
        self.assertEqual(warnings.getvalue().count("unsupported acceleration range"), 3)

    def test_pressure_metadata(self):
        meta = bytearray(64)
        meta[:8] = b"UWCFG001"
        struct.pack_into("<i", meta, 20, 101325)
        c = (0, 46372, 43981, 29059, 27842, 31553, 28165, 0)
        struct.pack_into("<8H", meta, 28, *c)
        rec = struct.pack("<BBI", 4, 1, 100) + (6465444).to_bytes(3, "little") + (8077636).to_bytes(3, "little")
        rows = list(decoder.records(page(0, 1, meta) + page(1, 1, rec, 1)))
        self.assertEqual(rows[0]["pressure_pa"], 110002)
        self.assertEqual(rows[0]["temperature_c"], 20)
        self.assertEqual(decoder.compensate((0, 32768, 16384, 16000, 12000, 30000, 28000, 0), 4194304, 6500000), (63255, -2383))
    def test_crc_rejects_torn_page(self):
        p = bytearray(page(1, 1, b"", 0))
        self.assertTrue(decoder.valid(p))
        p[30] ^= 1
        self.assertFalse(decoder.valid(p))
    def test_pressure_without_metadata_stays_raw(self):
        rec = struct.pack("<BBI", 4, 1, 100) + (1).to_bytes(3, "little") + (2).to_bytes(3, "little")
        row = list(decoder.records(page(1, 7, rec, 1)))[0]
        self.assertEqual(row["d1"], 1)
        self.assertNotIn("pressure_pa", row)

    def test_utc_anchor_and_unsynced_sessions(self):
        epoch_ms = int(datetime(2026, 10, 27, tzinfo=timezone.utc).timestamp() * 1000)
        meta = bytearray(64)
        meta[:8] = b"UWCFG002"
        struct.pack_into("<HH", meta, 16, 16, 2000)
        struct.pack_into("<Q", meta, 52, epoch_ms)
        meta[60] = 1
        rec = struct.pack("<BBIhhh", 1, 5, 1234567, 0, 0, 0)
        first = list(decoder.records(page(0, 1, meta) + page(1, 1, rec, 1)))[0]
        self.assertEqual(first["utc_ms"], epoch_ms + 1234)
        self.assertEqual(first["utc_iso"], "2026-10-27T00:00:01.234Z")
        meta[60] = 0
        unsynced = list(decoder.records(page(0, 2, meta) + page(1, 2, rec, 1)))[0]
        self.assertNotIn("utc_ms", unsynced)
        meta[:8] = b"UWCFG001"
        legacy = list(decoder.records(page(0, 3, meta) + page(1, 3, rec, 1)))[0]
        self.assertNotIn("utc_iso", legacy)
        output = io.StringIO()
        writer = csv.DictWriter(output, decoder.FIELDS)
        writer.writeheader()
        writer.writerow(first)
        self.assertTrue(output.getvalue().startswith("session,type,time_us,flags,"))
        self.assertIn("utc_ms,utc_iso", output.getvalue())

    def test_utc_not_invented_for_wrapped_relative_time(self):
        meta = bytearray(64)
        meta[:8] = b"UWCFG002"
        struct.pack_into("<HH", meta, 16, 16, 2000)
        struct.pack_into("<Q", meta, 52, 1793059200000)
        meta[60] = 1
        rec = struct.pack("<BBIhhh", 1, 5, 4294967200, 0, 0, 0)
        row = list(decoder.records(page(0, 1, meta) + page(1, 1, rec, 1)))[0]
        self.assertEqual(row["time_us"], 4294967200)
        self.assertNotIn("utc_ms", row)

    def test_invalid_utc_anchor_is_not_trusted(self):
        meta = bytearray(64)
        meta[:8] = b"UWCFG002"
        struct.pack_into("<HH", meta, 16, 16, 2000)
        struct.pack_into("<Q", meta, 52, 0)
        meta[60] = 1
        rec = struct.pack("<BBIhhh", 1, 5, 1000, 0, 0, 0)
        row = list(decoder.records(page(0, 1, meta) + page(1, 1, rec, 1)))[0]
        self.assertNotIn("utc_iso", row)

if __name__ == "__main__":
    unittest.main()