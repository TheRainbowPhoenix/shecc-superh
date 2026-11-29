"""Host-only tests of packaging contracts; do not require a SH4 toolchain."""
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from sh4cc_package import PackageError, check_pe, package, read_elf


def synthetic_elf(with_edl=True):
    names = b"\0.shstrtab\0.edl.meta\0.edl.cmd\0"
    raw = bytearray(0x400)
    raw[:16] = b"\x7fELF\x01\x02\x01" + bytes(9)
    # EXEC, EM_SH, version, entry, phoff, shoff, flags, sizes, counts
    struct.pack_into(">HHIIIIIHHHHHH", raw, 16, 2, 42, 1,
                     0x8c700000, 52, 0x300, 0, 52, 32, 1,
                     40, 4 if with_edl else 2, 1)
    # Loadable 16-byte instruction payload.
    struct.pack_into(">IIIIIIII", raw, 52, 1, 0x100, 0x8c700000,
                     0x8c700000, 16, 16, 5, 4)
    raw[0x100:0x110] = bytes([0, 9] * 8)
    raw[0x120:0x120 + len(names)] = names
    def section(i, name, kind, flags, offset, size):
        struct.pack_into(">IIIIIIIIII", raw, 0x300 + i * 40,
                         names.index(name), kind, flags, 0, offset,
                         size, 0, 0, 4, 0)
    section(1, b".shstrtab", 3, 0, 0x120, len(names))
    if with_edl:
        struct.pack_into(">II", raw, 0x160, 0x45444c31, 1)
        section(2, b".edl.meta", 1, 0, 0x160, 8)
        struct.pack_into(">III", raw, 0x180, 0x434d4431, 1, 1)
        raw[0x18c:0x18c + 7] = b"sh4test"
        section(3, b".edl.cmd", 1, 0, 0x180, 396)
    return bytes(raw)


class PackageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.elf = self.dir / "test.elf"
        self.elf.write_bytes(synthetic_elf())

    def test_big_endian_elf(self):
        raw, sections = read_elf(self.elf)
        self.assertEqual(raw[:7], b"\x7fELF\x01\x02\x01")
        self.assertIn(".edl.cmd", sections)

    def test_toybox_module(self):
        dest = self.dir / "output.edl"
        package("edl", self.elf, dest)
        self.assertEqual(dest.read_bytes(), self.elf.read_bytes())

    def test_hollyhock(self):
        dest = self.dir / "output.hh3"
        package("hh3", self.elf, dest)
        self.assertEqual(dest.read_bytes(), self.elf.read_bytes())

    def test_reject_little_endian(self):
        blob = bytearray(self.elf.read_bytes())
        blob[5] = 1
        self.elf.write_bytes(blob)
        with self.assertRaisesRegex(PackageError, "big-endian"):
            package("hh3", self.elf, self.dir / "fail.hh3")

    def test_reject_wrong_cpu(self):
        blob = bytearray(self.elf.read_bytes())
        struct.pack_into(">H", blob, 18, 40)
        self.elf.write_bytes(blob)
        with self.assertRaisesRegex(PackageError, "SuperH"):
            package("hh3", self.elf, self.dir / "fail.hh3")

    def test_reject_missing_edl_manifest(self):
        self.elf.write_bytes(synthetic_elf(False))
        with self.assertRaisesRegex(PackageError, "metadata"):
            package("edl", self.elf, self.dir / "fail.edl")

    def test_reject_bad_cmd_count(self):
        blob = bytearray(self.elf.read_bytes())
        struct.pack_into(">I", blob, 0x188, 25)
        self.elf.write_bytes(blob)
        with self.assertRaisesRegex(PackageError, "manifest"):
            package("edl", self.elf, self.dir / "fail.edl")

    def test_reject_invalid_extension(self):
        with self.assertRaisesRegex(PackageError, "Output must use"):
            package("hh3", self.elf, self.dir / "wrong.elf")

    def test_d01_validation(self):
        data = b"CASIODICPLUGIN10" + bytes(256)
        source = self.dir / "fixture.bin"
        source.write_bytes(data)
        package("d01", source, self.dir / "out.d01")
        self.assertEqual((self.dir / "out.d01").read_bytes(), data)
        source.write_bytes(b"NOT_A_D01")
        with self.assertRaisesRegex(PackageError, "Invalid D01"):
            package("d01", source, self.dir / "bad.d01")

    def test_invalid_pe_machine(self):
        data = bytearray(512)
        data[:2] = b"MZ"
        struct.pack_into("<I", data, 0x3c, 128)
        data[128:132] = b"PE\0\0"
        struct.pack_into("<HH", data, 132, 0x14c, 1)
        struct.pack_into("<H", data, 152, 0x10b)
        struct.pack_into("<H", data, 220, 9)
        dest = self.dir / "bad.EXE"
        dest.write_bytes(data)
        with self.assertRaisesRegex(PackageError, "SH4BE"):
            check_pe(dest)


if __name__ == "__main__":
    unittest.main()
