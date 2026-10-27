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
    def test_native_vector_units(self):
        rec = struct.pack("<BBIhhh", 1, 5, 12345, 16384, -16384, 0)
        rows = list(decoder.records(page(1, 1, rec, 1)))
        self.assertEqual(rows[0]["x"], 12)
        self.assertEqual(rows[0]["y"], -12)
        self.assertEqual(rows[0]["time_us"], 12345)
    def test_pressure_metadata(self):
        meta = bytearray(64)
        meta[:8] = b"UWCFG001"
        struct.pack_into("<i", meta, 20, 101325)
        c = (0, 32768, 16384, 16000, 12000, 30000, 28000, 0)
        struct.pack_into("<8H", meta, 28, *c)
        rec = struct.pack("<BBI", 4, 1, 100) + (4194304).to_bytes(3, "little") + (7680000).to_bytes(3, "little")
        rows = list(decoder.records(page(0, 1, meta) + page(1, 1, rec, 1)))
        self.assertEqual(rows[0]["pressure_pa"], 1310720)
        self.assertEqual(rows[0]["temperature_c"], 20)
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
        struct.pack_into("<Q", meta, 52, 1793059200000)
        meta[60] = 1
        rec = struct.pack("<BBIhhh", 1, 5, 4294967200, 0, 0, 0)
        row = list(decoder.records(page(0, 1, meta) + page(1, 1, rec, 1)))[0]
        self.assertEqual(row["time_us"], 4294967200)
        self.assertNotIn("utc_ms", row)

    def test_invalid_utc_anchor_is_not_trusted(self):
        meta = bytearray(64)
        meta[:8] = b"UWCFG002"
        struct.pack_into("<Q", meta, 52, 0)
        meta[60] = 1
        rec = struct.pack("<BBIhhh", 1, 5, 1000, 0, 0, 0)
        row = list(decoder.records(page(0, 1, meta) + page(1, 1, rec, 1)))[0]
        self.assertNotIn("utc_iso", row)

if __name__ == "__main__":
    unittest.main()