#!/usr/bin/env python3
"""EXPERIMENTAL pinned-arena SH4 ET_EXEC ELF -> RuK Toybox EDL.

This is a RuK test harness, NOT an EX-word hardware installer. The ELF is
linked at 0x8c800000, and must be loaded at that exact address. A relocation
section exists to satisfy RuK's EDL loader, but this script does not relocate
all the absolute code/data references; ASLR and physical-device portability
are therefore NOT supported. Do not deploy this format as a production EDL.
"""
import argparse
import struct
from pathlib import Path

BASE = 0x8c800000
LIMIT = 0x8c8f0000


def align(buf, boundary=4):
    buf.extend(bytes((-len(buf)) % boundary))
    return len(buf)


def build(image):
    raw = bytearray(image)
    if raw[:7] != b"\x7fELF\x01\x02\x01" or struct.unpack_from(
            ">HH", raw, 16) != (2, 42):
        raise ValueError("Expected SH4 ELF32BE ET_EXEC input")
    entry, phoff, shoff = struct.unpack_from(">III", raw, 24)
    _, phent, phnum, shent, shnum, shstr = struct.unpack_from(
        ">HHHHHH", raw, 40)
    if phent != 32 or shent != 40 or shnum > 500:
        raise ValueError("Unsupported ELF table dimensions")
    segments = [struct.unpack_from(">IIIIIIII", raw, phoff+i*32)
                for i in range(phnum)]
    if any(p[0] in (2, 3, 7) for p in segments):
        raise ValueError("Dynamic ELF not supported")
    loads = [p for p in segments if p[0] == 1]
    if (not loads or min(p[2] for p in loads) != BASE or
            max(p[2] + p[5] for p in loads) > LIMIT):
        raise ValueError("ELF not linked within the pinned RuK arena")
    sections = [list(struct.unpack_from(">10I", raw, shoff+i*40))
                for i in range(shnum)]
    name_section = sections[shstr]
    names = bytearray(raw[name_section[4]:
                          name_section[4] + name_section[5]])

    def section_name(s):
        return names[s[0]:].split(b"\x00", 1)[0].decode("ascii")

    indices = {section_name(s): i for i, s in enumerate(sections)}
    for key in (".data", ".text", ".symtab", ".strtab", ".shstrtab"):
        if key not in indices:
            raise ValueError("Missing " + key)
    data = sections[indices[".data"]]
    syms = sections[indices[".symtab"]]
    strings_section = sections[indices[".strtab"]]
    if syms[9] != 16:
        raise ValueError("Invalid ELF32 symbol entries")
    strings = raw[strings_section[4]:
                  strings_section[4] + strings_section[5]]
    entry_symbol = None
    for i in range(syms[5] // 16):
        name, value, size, info, other, sec = struct.unpack_from(
            ">IIIBBH", raw, syms[4] + i*16)
        if (strings[name:].split(b"\x00", 1)[0] == b"_edl_main" and
                sec == indices[".text"]):
            entry_symbol = i
            break
    if entry_symbol is None:
        raise ValueError("EDL entry symbol missing")
    anchor = None
    for off in range(0, data[5]-3, 4):
        pointer = struct.unpack_from(">I", raw, data[4] + off)[0]
        if BASE <= pointer < LIMIT:
            anchor = data[3] + off
            break
    if anchor is None:
        raise ValueError("Missing existing .data code pointer")
    align(raw)
    marker_at = len(raw)
    raw.extend(struct.pack(">III", 0x45445231, BASE, LIMIT-BASE))
    align(raw)
    rel_at = len(raw)
    raw.extend(struct.pack(">II", anchor, (entry_symbol << 8) | 1))
    align(raw)
    command_at = len(raw)
    raw.extend(struct.pack(">III", 0x434d4431, 1, 1) +
               b"shecc-rv".ljust(16, b"\x00") + bytes((24-1)*16))
    for name in (b".edl.reloc", b".rel.data", b".edl.cmd"):
        names.extend(name + b"\x00")
    align(raw)
    names_at = len(raw)
    raw.extend(names)
    sections[shstr][4] = names_at
    sections[shstr][5] = len(names)

    def name_index(name):
        return names.index(name.encode("ascii") + b"\x00")

    sections.extend((
        [name_index(".edl.reloc"), 1, 0, 0, marker_at, 12, 0, 0, 4, 0],
        [name_index(".rel.data"), 9, 0, 0, rel_at, 8,
         indices[".symtab"], indices[".data"], 4, 8],
        [name_index(".edl.cmd"), 1, 0, 0, command_at, 12+24*16, 0, 0, 4, 0],
    ))
    align(raw)
    updated_section_off = len(raw)
    for section in sections:
        raw.extend(struct.pack(">10I", *section))
    struct.pack_into(">I", raw, 32, updated_section_off)
    struct.pack_into(">H", raw, 48, len(sections))
    return bytes(raw), {
        "entry": hex(entry),
        "linked_ram_bytes": max(p[2]+p[5] for p in loads)-BASE,
        "edl_bytes": len(raw),
    }


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("output", type=Path)
    args = cli.parse_args()
    output, report = build(args.source.read_bytes())
    args.output.write_bytes(output)
    print(report)


if __name__ == "__main__":
    main()
