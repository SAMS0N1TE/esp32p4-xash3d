"""Run with python tools/test_install_tdisplay.py. No serial ports are opened."""
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

import install_tdisplay as installer
from stage_tdisplay import prepare_card, REQUIRED


class Card(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.src = Path(tmp.name) / "steam/valve"
        self.dst = Path(tmp.name) / "card"
        for name in REQUIRED | {"config.cfg", "save/test.sav", "models/test.dll", "maps/t0a0.bsp"}:
            file = self.src / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(name.encode())
        self.save = self.dst / "lakeshark-half-life/valve/save/lakeshark.sav"
        self.save.parent.mkdir(parents=True)
        self.save.write_bytes(b"saved game")

    def test_resume(self):
        n = len(REQUIRED) + 1
        self.assertEqual(prepare_card(self.src, self.dst), (n, n))
        self.assertEqual(prepare_card(self.src, self.dst), (n, 0))
        (self.dst / "valve/maps/t0a0.bsp").unlink()
        self.assertEqual(prepare_card(self.src, self.dst), (n, 1))
        self.assertEqual(self.save.read_bytes(), b"saved game")
        for name in ("config.cfg", "models/test.dll", "save/test.sav"):
            self.assertFalse((self.dst / "valve" / name).exists())

    def test_conflict_precedes_copy(self):
        other = self.dst / "valve/valve.rc"
        other.parent.mkdir()
        other.write_bytes(b"custom")
        with self.assertRaises(ValueError):
            prepare_card(self.src, self.dst)
        self.assertEqual([other], list(other.parent.iterdir()))
        self.assertEqual(other.read_bytes(), b"custom")

    def test_missing_map(self):
        (self.src / "maps/c0a0.bsp").unlink()
        with self.assertRaises(ValueError):
            prepare_card(self.src, self.dst)
        self.assertFalse((self.dst / "valve").exists())


class Layout(unittest.TestCase):
    def test_only_kept_home_and_inactive_slot(self):
        boot, table, home = bytes(0x6000), bytes(4096), b"launcher"
        ota = bytearray(b"\xff" * 8192)
        struct.pack_into("<I20xII", ota, 0, 1, 2, 0x4743989a)
        self.assertEqual(zlib.crc32(ota[:4], 0xffffffff), 0x4743989a)
        with patch.multiple(installer, BOOT={installer.sha(boot)}, TABLE=installer.sha(table),
                            HOME=installer.sha(home)):
            installer.check_home(boot+table, ota, home)
            with self.assertRaises(ValueError):
                installer.check_home(boot+table, ota, b"other")
            with self.assertRaises(ValueError):
                installer.check_home(boot+table[:-1], ota, home)
            for state in (0, 1, 2):
                struct.pack_into("<I", ota, 4096+24, state)
                with self.assertRaises(ValueError):
                    installer.check_home(boot+table, ota, home)
            struct.pack_into("<I", ota, 4096+24, 4)
            installer.check_home(boot+table, ota, home)
            ota[28] ^= 1
            with self.assertRaises(ValueError):
                installer.check_home(boot+table, ota, home)


if __name__ == "__main__":
    unittest.main()
