#!/usr/bin/env python3
"""Validate and package already-linked SH4 big-endian binaries.

This does NOT compile C or change an ABI. Link for the intended target first:
- Toybox/Edelweiss: edl_main + .edl.meta + .edl.cmd; EDL linker script.
- Hollyhock-3: HH3 SDK startup/linking and PT_LOAD memory layout.
- NTOS: payload.ld and --emit-relocs, converted by NTOS elf2ntx.py.
- EX-word resident: fxSDK/gint-generated D01, not an EDL.
"""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ELF_MAGIC = b"\x7fELF"
EM_SH = 42
PE_SH4BE = 0x01A8
CMD_MAGIC = 0x434D4431
META_MAGIC = 0x45444C31


class PackageError(ValueError):
    pass


def read_elf(path):
    data = Path(path).read_bytes()
    if len(data) < 52 or data[:4] != ELF_MAGIC:
        raise PackageError("Expected ELF32 input")
    if data[4:7] != b"\x01\x02\x01":
        raise PackageError("Expected ELF32 big-endian, version 1")
    (kind, machine, version, entry, phoff, shoff, flags, ehsize,
     phentsize, phnum, shentsize, shnum, shstrndx) = struct.unpack_from(
         ">HHIIIIIHHHHHH", data, 16)
    if kind != 2 or machine != EM_SH or version != 1 or ehsize != 52:
        raise PackageError("Expected executable ELF32 for SuperH (EM_SH=42)")
    if not phnum or phentsize != 32 or phoff + phnum * 32 > len(data):
        raise PackageError("Missing or truncated ELF program headers")
    loads = []
    for i in range(phnum):
        t, off, va, pa, size, mem, fl, align = struct.unpack_from(
            ">IIIIIIII", data, phoff + i * 32)
        if size and off + size > len(data):
            raise PackageError("Out-of-bounds program segment")
        if t == 1:
            if mem < size:
                raise PackageError("PT_LOAD filesz exceeds memsz")
            loads.append((va, va + mem))
    if not loads or not any(start <= entry < end for start, end in loads):
        raise PackageError("Entry point is outside all PT_LOAD segments")
    sections = {}
    if shnum:
        if shentsize != 40 or shstrndx >= shnum or shoff + shnum * 40 > len(data):
            raise PackageError("Truncated ELF section table")
        table = [
            struct.unpack_from(">IIIIIIIIII", data, shoff + i * 40)
            for i in range(shnum)
        ]
        strings = table[shstrndx]
        if strings[4] + strings[5] > len(data):
            raise PackageError("Invalid section name table")
        names = data[strings[4]: strings[4] + strings[5]]
        for s in table:
            noff, stype, sflags, va, off, size = s[:6]
            if noff >= len(names):
                continue
            name = names[noff:].split(b"\x00", 1)[0].decode("ascii", "replace")
            if stype != 8 and off + size > len(data):
                raise PackageError("Section outside ELF file: " + name)
            if name in sections:
                raise PackageError("Duplicate ELF section: " + name)
            sections[name] = (stype, sflags, b"" if stype == 8 else data[off:off + size])
    return data, sections


def check_edl(sections):
    meta = sections.get(".edl.meta")
    if not meta or meta[0] != 1 or meta[1] & 2 or len(meta[2]) < 8:
        raise PackageError("EDL requires a non-ALLOC .edl.meta metadata section")
    if struct.unpack_from(">II", meta[2]) != (META_MAGIC, 1):
        raise PackageError("Invalid Edelweiss EDL metadata")
    cmd = sections.get(".edl.cmd")
    if not cmd or cmd[0] != 1 or cmd[1] & 2 or len(cmd[2]) != 396:
        raise PackageError("Toybox EDL requires non-ALLOC .edl.cmd (396 bytes)")
    magic, version, count = struct.unpack_from(">III", cmd[2])
    if magic != CMD_MAGIC or version != 1 or not 1 <= count <= 24:
        raise PackageError("Invalid Toybox command manifest")
    used = set()
    for i in range(count):
        raw = cmd[2][12 + i * 16:12 + (i + 1) * 16]
        name = raw.split(b"\0", 1)[0]
        if (not name or len(name) >= 16 or
                any(c not in b"abcdefghijklmnopqrstuvwxyz0123456789_-" for c in name) or
                name in used):
            raise PackageError("Invalid or duplicate Toybox command name")
        used.add(name)
    return sorted(n.decode("ascii") for n in used)


def check_pe(path):
    data = Path(path).read_bytes()
    if len(data) < 0x100 or data[:2] != b"MZ":
        raise PackageError("NTOS packer did not produce a PE executable")
    ofs = struct.unpack_from("<I", data, 0x3c)[0]
    if ofs + 24 + 70 > len(data) or data[ofs:ofs + 4] != b"PE\x00\x00":
        raise PackageError("Invalid PE signature")
    machine, sections = struct.unpack_from("<HH", data, ofs + 4)
    magic = struct.unpack_from("<H", data, ofs + 24)[0]
    subsystem = struct.unpack_from("<H", data, ofs + 24 + 68)[0]
    if machine != PE_SH4BE or not sections or magic != 0x10b or subsystem != 9:
        raise PackageError("Expected PE32, SH4BE (0x01A8), Windows CE subsystem")


def package(target, source, output, elf2ntx=None):
    source, output = Path(source), Path(output)
    if not source.is_file():
        raise PackageError("Input does not exist: " + str(source))
    suffix = {"edl": ".edl", "hh3": ".hh3", "ntos": ".exe", "d01": ".d01"}[target]
    if output.suffix.lower() != suffix:
        raise PackageError("Output must use " + suffix)
    if source.resolve() == output.resolve():
        raise PackageError("Input and output must differ")
    if target == "d01":
        data = source.read_bytes()
        if data[:16] != b"CASIODICPLUGIN10" or not 128 < len(data) <= 131072:
            raise PackageError("Invalid D01 header or size (maximum 128 KiB)")
    else:
        _, sections = read_elf(source)
        if target == "edl":
            check_edl(sections)
    output.parent.mkdir(parents=True, exist_ok=True)
    if target == "ntos":
        if not elf2ntx or not Path(elf2ntx).is_file():
            raise PackageError("NTOS requires --elf2ntx from NTOS_SH4")
        result = subprocess.run([sys.executable, elf2ntx, str(source), "-o", str(output)],
                                check=False)
        if result.returncode:
            raise PackageError("NTOS elf2ntx converter failed")
        try:
            check_pe(output)
        except Exception:
            output.unlink(missing_ok=True)
            raise
    else:
        shutil.copyfile(source, output)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=("edl", "hh3", "ntos", "d01"), required=True)
    parser.add_argument("--input", required=True, help="Target-linked ELF or original D01")
    parser.add_argument("--output", required=True)
    parser.add_argument("--elf2ntx", help="NTOS_SH4/tools/elf2ntx.py, required for NTOS")
    args = parser.parse_args()
    try:
        output = package(args.target, args.input, args.output, args.elf2ntx)
    except (PackageError, OSError, struct.error) as error:
        parser.exit(1, "sh4cc package: " + str(error) + "\n")
    print("PACKAGED", args.target, output)


if __name__ == "__main__":
    main()
