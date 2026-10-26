import importlib.util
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

if __name__ == "__main__":
    unittest.main()