#!/usr/bin/env python3
"""Strict SH4BE ELF32 ET_EXEC -> relocatable Toybox .edl translator.

Requires a static GNU SH4 link with --emit-relocs. The ELF linker has
already resolved R_SH_DIR32 addends into 32-bit *in-image* words.
Convert these allocated SHT_RELA sections to SHT_REL, preserving the
resolved words. The EDL loader then adjusts EVERY absolute pointer
by the runtime load-address delta, rather than a single fake anchor.
No dynamic imports/TLS. Neither this tool nor RuK verifies real firmware.
"""
import argparse
import json
import struct
from pathlib import Path

BASE = 0x8c800000  # VMA for the linker, NOT the runtime load address
ARENA = 0xF0000
ARENA_PROFILES = {"compat": ARENA, "extended": 0x200000,
                  "development": 0x400000}
R_SH_DIR32 = 1
R_SH_REL32 = 2
SHT_REL = 9
SHT_RELA = 4
SHF_ALLOC = 2


def unpack(data, fmt, pos):
    size = struct.calcsize(">" + fmt)
    if pos < 0 or pos + size > len(data):
        raise ValueError("ELF table outside input")
    return struct.unpack_from(">" + fmt, data, pos)


def sliced(data, off, size):
    if off < 0 or size < 0 or off + size > len(data):
        raise ValueError("ELF section outside input")
    return data[off:off + size]


def align(data):
    data.extend(bytes((-len(data)) % 4))


def build(image, command="shecc-rv", min_headroom=32768, arena=ARENA):
    if arena not in ARENA_PROFILES.values() or min_headroom < 32768:
        raise ValueError("Unsupported arena profile or headroom")
    raw = bytearray(image)
    if (raw[:7] != b"\x7fELF\x01\x02\x01" or
            unpack(raw, "HH", 16) != (2, 42)):
        raise ValueError("Expected SH4 ELF32BE ET_EXEC")
    entry, phoff, shoff = unpack(raw, "III", 24)
    ehsize, phsize, phnum, shsize, shnum, shstr = unpack(raw, "6H", 40)
    if ((ehsize, phsize, shsize) != (52, 32, 40) or
            not 1 <= phnum <= 128 or not 1 <= shnum <= 500 or shstr >= shnum):
        raise ValueError("Bad ELF32 table dimensions")
    segments = [unpack(raw, "8I", phoff + i*phsize)
                for i in range(phnum)]
    if any(p[0] in (2, 3, 7) for p in segments):
        raise ValueError("Dynamic ELF/interpreter/TLS unsupported")
    loads = [p for p in segments if p[0] == 1 and p[5]]
    if not loads or min(p[2] for p in loads) != BASE:
        raise ValueError("ELF link base mismatch")
    if any(p[4] > p[5] or p[2] < BASE or p[2]+p[5] > BASE+arena
           for p in loads):
        raise ValueError("PT_LOAD exceeds EDL memory arena")
    high = max(p[2] + p[5] for p in loads)
    headroom = BASE + arena - high
    if headroom < min_headroom:
        raise ValueError("EDL image leaves insufficient arena headroom")
    if not any(p[2] <= entry < p[2]+p[4] and p[6] & 1 for p in loads):
        raise ValueError("Entry outside file-backed executable section")

    sections = [list(unpack(raw, "10I", shoff + i*shsize))
                for i in range(shnum)]
    string_section = sections[shstr]
    if string_section[1] != 3:
        raise ValueError("Missing section name table")
    names = bytearray(sliced(raw, string_section[4], string_section[5]))

    def section_name(sec):
        if sec[0] >= len(names):
            raise ValueError("Bad section name offset")
        return names[sec[0]:].split(b"\0", 1)[0].decode("ascii")

    present = {section_name(sec) for sec in sections}
    if present.intersection((".edl.reloc", ".edl.cmd")):
        raise ValueError("ELF already has EDL manifest")
    for required in (".text", ".symtab", ".strtab", ".shstrtab"):
        if required not in present:
            raise ValueError("Missing " + required)
    if (not 1 <= len(command) <= 15 or not command.isascii() or
            not all(ch.isalnum() or ch in "-_" for ch in command)):
        raise ValueError("Invalid Toybox command name")

    sites = set()
    absolute_count = 0
    relative_count = 0
    table_count = 0
    reused_bytes = 0
    # In-place REL conversion is legal only in an isolated file region,
    # never inside a PT_LOAD or overlapping other section/header bytes.
    protected = [(0, ehsize), (phoff, phoff + phnum * phsize),
                 (shoff, shoff + shnum * shsize)]
    protected += [(p[1], p[1] + p[4]) for p in loads]
    original_ranges = [(s[4], s[4] + s[5], s) for s in sections
                       if s[1] != 8 and s[5]]
    for sec in sections:
        if sec[1] not in (SHT_REL, SHT_RELA):
            continue
        if sec[6] >= shnum or sec[7] >= shnum:
            raise ValueError("Invalid relocation table links")
        target = sections[sec[7]]
        if not target[2] & SHF_ALLOC:
            continue  # debug information is not loaded
        symtab = sections[sec[6]]
        if symtab[1] != 2 or symtab[9] != 16 or symtab[5] % 16:
            raise ValueError("Invalid relocation symbol table")
        size = 12 if sec[1] == SHT_RELA else 8
        if sec[9] != size or sec[5] % size:
            raise ValueError("Malformed relocations")
        records = bytearray()
        for off in range(sec[4], sec[4]+sec[5], size):
            address, info = unpack(raw, "2I", off)
            kind = info & 255
            if kind == 0:
                continue
            if kind not in (R_SH_DIR32, R_SH_REL32):
                raise ValueError("Unsupported allocated R_SH relocation " +
                                 str(kind))
            symbol = info >> 8
            if symbol >= symtab[5] // 16:
                raise ValueError("Invalid relocation symbol index")
            *_, shndx = unpack(raw, "IIIBBH",
                               symtab[4] + 16*symbol)
            if (not 0 < shndx < shnum or
                    not sections[shndx][2] & SHF_ALLOC):
                raise ValueError("Relocation symbol not allocated")
            if (address & 3 or address in sites or
                    not target[3] <= address <= target[3]+target[5]-4):
                raise ValueError("Bad/duplicate relocation site")
            sites.add(address)
            fileoff = next((p[1] + address - p[2] for p in loads
                            if p[2] <= address and address+4 <= p[2]+p[4]),
                           None)
            if fileoff is None:
                raise ValueError("Relocation site not file-backed")
            word, = unpack(raw, "I", fileoff)
            if kind == R_SH_DIR32:
                if not BASE <= word <= high:
                    raise ValueError("DIR32 pointer escapes linked image")
                absolute_count += 1
            else:
                if not BASE <= ((word+address) & 0xffffffff) <= high:
                    raise ValueError("REL32 target escapes linked image")
                relative_count += 1
            records.extend(struct.pack(">II", address, info))
        if not records:
            raise ValueError("Empty allocated relocation section")
        lo, hi = sec[4], sec[4] + sec[5]
        isolated = (all(hi <= a or b <= lo for a, b in protected) and
                    all(other is sec or hi <= a or b <= lo
                        for a, b, other in original_ranges))
        if isolated and len(records) <= hi - lo:
            raw[lo:lo + len(records)] = records
            raw[lo + len(records):hi] = bytes(hi - lo - len(records))
            reused_bytes += len(records)
        else:
            align(raw)
            sec[4] = len(raw)
            raw.extend(records)
        sec[5] = len(records)
        sec[1] = SHT_REL
        sec[9] = 8
        name = section_name(sec)
        if name.startswith(".rela."):
            sec[0] = len(names)
            names.extend(b".rel." + name[6:].encode("ascii") + b"\0")
        table_count += 1
    if absolute_count < 100 or len(sites) > 65536:
        raise ValueError("Missing/incomplete --emit-relocs or too many relocs")
    align(raw)
    marker_offset = len(raw)
    raw.extend(struct.pack(">III", 0x45445231, BASE, arena))
    align(raw)
    cmd_offset = len(raw)
    raw.extend(struct.pack(">III", 0x434d4431, 1, 1) +
               command.encode("ascii").ljust(16, b"\0") +
               bytes(23*16))
    for name in (".edl.reloc", ".edl.cmd"):
        names.extend(name.encode("ascii") + b"\0")
    align(raw)
    strings_offset = len(raw)
    raw.extend(names)
    sections[shstr][4:6] = strings_offset, len(names)
    for name, offset, size in ((".edl.reloc", marker_offset, 12),
                               (".edl.cmd", cmd_offset, 12+24*16)):
        sections.append([names.index(name.encode()+b"\0"), 1, 0, 0,
                         offset, size, 0, 0, 4, 0])
    align(raw)
    section_offset = len(raw)
    for sec in sections:
        raw.extend(struct.pack(">10I", *sec))
    struct.pack_into(">I", raw, 32, section_offset)
    struct.pack_into(">H", raw, 48, len(sections))
    return bytes(raw), {
        "relocatable": True,
        "code_entry_linked": hex(entry),
        "edl_bytes": len(raw),
        "loaded_bytes": high-BASE,
        "arena_bytes": arena,
        "original_elf_bytes": len(image),
        "relocation_bytes_reused": reused_bytes,
        "arena_headroom": headroom,
        "dir32_relocations": absolute_count,
        "rel32_relocations": relative_count,
        "relocation_sections": table_count,
    }


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--command", default="shecc-rv")
    cli.add_argument("--report", type=Path)
    cli.add_argument("--arena-profile", choices=ARENA_PROFILES,
                     default="compat")
    args = cli.parse_args()
    payload, report = build(args.source.read_bytes(), command=args.command,
                            arena=ARENA_PROFILES[args.arena_profile])
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(payload)
    if args.report:
        args.report.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, sort_keys=True))


if __name__ == "__main__":
    main()
