#!/usr/bin/env python3
"""Run full shecc SSA/VIR + RV32 backend *as a SH4 Toybox EDL in RuK*.

Check complete generated RISC-V ELF bytes against the native x64 host
compiler, not just machine code or ELF magic. The SH4 native image is linked
to a fixed RuK arena: this remains an emulator development proof, not a
relocatable EX-word application.
"""
import argparse
import hashlib
import io
import json
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

CASES = {
    "constant": "int main(void) { int x=7; return x+5; }\n",
    "loop": ("int main(void) { volatile int limit=9; int sum=0;"
             " for(int i=0;i<limit;i=i+1) sum=sum+i*3;"
             " return sum; }\n"),
}
MODES = ("O0", "O2")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ruk", type=Path, required=True)
    parser.add_argument("--edl", type=Path, required=True)
    parser.add_argument("--host", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    sys.path.insert(0, str(args.ruk.resolve()))
    from ruk.exword import EXWord
    from ruk.jcore.edl import EDLImage, run_edl
    from ruk.jcore.edl_hle import EDLServices
    from run_edl import run

    class Shifted(EXWord):
        """Relocate the SAME EDL to a different SH4 arena in the same RAM."""
        arena_start = 0x8c700000
        arena_end = 0x8c7f0000

    class TinyStack(EXWord):
        """A 4 KiB stack must fail before compiling, not corrupt memory."""
        stack_start = 0x8c8f8000
        stack_end = 0x8c8f9000

    class Writable(EDLServices):
        """Only the missing Toybox file_write HLE service, sandboxed."""
        def invoke(self, name):
            if name != "file_write":
                return super().invoke(name)
            addr, offset, buf, length, flags = (
                self.arg(0), self.arg(1), self.arg(2),
                self.arg(3), self.arg(4))
            if length > 65536 or flags & ~3:
                return -1
            try:
                path = self.native_path(self.cstring(addr))
                if not path.parent.is_dir():
                    return -1
                if not path.exists() and not flags & 1:
                    return -1
                mode = ("wb" if flags & 2 else
                        "r+b" if path.exists() else "wb")
                with path.open(mode) as writer:
                    writer.seek(offset)
                    writer.write(self.read(buf, length))
                return length
            except (OSError, ValueError):
                return -1

    compiler = args.edl.resolve(strict=True)
    host = args.host.resolve(strict=True)
    EDLImage(compiler.read_bytes())
    results = []
    with tempfile.TemporaryDirectory(prefix="shecc-on-sh4-rv32-") as tmp:
        directory = Path(tmp)
        for name, source in CASES.items():
            src = directory / (name + ".c")
            src.write_text(source)
            for mode in MODES:
                guest_file = directory / (name + "-" + mode + "-rv32.elf")
                host_file = directory / (name + "-" + mode + "-host.elf")
                command = [str(host), "--no-libc"]
                if mode == "O0":
                    command.append("--no-opt")
                command += ["-o", str(host_file), str(src)]
                subprocess.run(command, check=True, capture_output=True)
                machine = EXWord()
                output = io.StringIO()
                commands = (("-O0", src.name, guest_file.name)
                            if mode == "O0" else (src.name, guest_file.name))
                services = Writable(machine, directory, compiler,
                                    script="sh4cc-vir", args=commands,
                                    output=output)
                symbols = run_edl(machine, compiler, services)
                rc, steps, _ = run(
                    machine, services, symbols, max_steps=3200000)
                if rc != 0 or not guest_file.is_file():
                    raise AssertionError(
                        f"{name}/{mode}: native SH4 shecc failed: "
                        f"rc={rc}, log={output.getvalue()!r}")
                actual = guest_file.read_bytes()
                expected = host_file.read_bytes()
                if actual != expected:
                    raise AssertionError(
                        f"{name}/{mode}: native SH4 compiled RV32 ELF "
                        f"differs from x64-host compiled ELF: "
                        f"got {len(actual)}, expected {len(expected)} bytes")
                if (actual[:7] != b"\x7fELF\x01\x01\x01" or
                        struct.unpack_from("<H", actual, 18)[0] != 243):
                    raise AssertionError("Not a valid RV32 little-endian ELF")
                record = {
                    "case": name, "optimizer": mode, "status": "PASS",
                    "sh4_compile_steps": steps, "elf_bytes": len(actual),
                    "sha256": hashlib.sha256(actual).hexdigest(),
                    "equal_to_host": True,
                }
                results.append(record)
                print(json.dumps(record), flush=True)
                if name == "constant" and mode == "O2":
                    # A second real CPU execution must work WITHOUT
                    # recompiling, relinking or modifying the compiler EDL.
                    moved_file = directory / "relocated-output-rv32.elf"
                    relocated = Shifted()
                    relocated_output = io.StringIO()
                    alt = Writable(relocated, directory, compiler,
                                   script="sh4cc-vir",
                                   args=("--memory-stats", src.name, moved_file.name),
                                   output=relocated_output)
                    alt_symbols = run_edl(relocated, compiler, alt)
                    alt_rc, alt_steps, _ = run(
                        relocated, alt, alt_symbols, max_steps=3200000)
                    if alt_rc != 0 or not moved_file.is_file() or (
                            moved_file.read_bytes() != expected):
                        raise AssertionError(
                            "Same compiler EDL failed at 0x8c700000: " +
                            relocated_output.getvalue())
                    stat_log = relocated_output.getvalue()
                    memory = {}
                    for field in ("heap_peak_bytes", "heap_alloc_failures",
                                  "stack_used_sampled_bytes",
                                  "loaded_image_bytes",
                                  "image_headroom_bytes"):
                        match = re.search(
                            r"sh4cc-memory:\\s*" + field + r"=(\\d+)",
                            stat_log)
                        if not match:
                            raise AssertionError(
                                "Native SH4 EDL omitted memory telemetry: " +
                                stat_log)
                        memory[field] = int(match.group(1))
                    if (memory["heap_peak_bytes"] > 380000 or
                            memory["heap_alloc_failures"] != 0 or
                            memory["stack_used_sampled_bytes"] >= 65536 or
                            memory["image_headroom_bytes"] < 32768):
                        raise AssertionError(
                            f"Unsafe SH4 resident memory use: {memory}")
                    results.append({
                        "case": name, "optimizer": mode,
                        "status": "PASS-RELOCATED",
                        "load_base": "0x8c700000",
                        "sh4_compile_steps": alt_steps,
                        "elf_bytes": len(expected),
                        "equal_to_host": True,
                        "memory": memory,
                    })
                    print("PASS relocatable same RV32 compiler EDL "
                          "at default and 0x8c700000", flush=True)
    # Loader ABI advertises a separate stack; undersized stacks must
    # return EDL error 3 before the compiler starts or writes output.
    with tempfile.TemporaryDirectory(prefix="shecc-small-stack-") as tmp:
        root = Path(tmp)
        path = root / "tiny.c"
        path.write_text("int main(void){return 1;}\n")
        output_path = root / "unexpected.elf"
        small = TinyStack()
        log = io.StringIO()
        tiny_service = Writable(small, root, compiler,
                                script="sh4cc-vir",
                                args=(path.name, output_path.name),
                                output=log)
        syms = run_edl(small, compiler, tiny_service)
        status, steps, _ = run(
            small, tiny_service, syms, max_steps=20000)
        if status != 3 or output_path.exists():
            raise AssertionError(
                f"Undersized stack was not rejected safely: {status}")
        results.append({
            "case": "undersized_host_stack",
            "status": "PASS-REJECTED",
            "exit_code": status,
            "compiler_steps": steps,
        })
        print("PASS 4 KiB Toybox stack fails closed", flush=True)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(results, indent=2) + "\n")
    if len(results) != len(CASES)*len(MODES)+2:
        raise AssertionError("Missing mode or relocated-base test")
    print("PASS full original shecc VIR+RV32 pipeline on native SH4 RuK",
          len(results), "byte-identical ELF output checks", flush=True)


if __name__ == "__main__":
    main()
