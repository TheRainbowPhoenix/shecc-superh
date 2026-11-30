#!/usr/bin/env python3
"""Execute GNU-built SH4BE packaging fixtures on RuK's ewxord interpreter.

The tests prove EDL/HH3 load and actual SH4 instruction execution; they do
NOT test shecc's unfinished SH4 code generator. RuK is supplied by --ruk.
"""
import argparse
import io
import json
from pathlib import Path
import sys


def run_edl_test(root, path):
    sys.path.insert(0, str(root))
    from ruk.exword import EXWord
    from ruk.jcore.edl import EDLImage, run_edl
    from ruk.jcore.edl_hle import EDLServices
    from run_edl import run

    image = EDLImage(path.read_bytes())
    assert image.entry & 1 == 0
    assert image.segments, "No loadable instructions"
    output = io.StringIO()
    machine = EXWord()
    # RuK exposes Toybox's extended shell_api when script is specified;
    # the fixture calls shell_from_edl() and console_write().
    services = EDLServices(machine, path.parent, path, script="sh4test", output=output)
    symbols = run_edl(machine, path, services)
    result, steps, hits = run(machine, services, symbols, max_steps=200000)
    message = output.getvalue()
    assert result == 0, f"edl_main returned {result}"
    assert message == "SH4CC package smoke OK\n", repr(message)
    assert services.calls['console_write'] >= 1, services.calls
    assert steps > 0
    print(json.dumps({"target": "edl", "status": "PASS", "steps": steps,
                      "console": message.strip(), "calls": dict(services.calls)}))


def run_hh3_test(root, path):
    sys.path.insert(0, str(root))
    from ruk.classpad import Classpad
    from ruk.jcore.hh3 import run_hh3, parse_elf

    parsed = parse_elf(path.read_bytes())
    assert parsed["e_entry"] & 1 == 0
    # Synthetic, zero-filled ROM: the test intentionally does not require the
    # user's proprietary CP400 OS image. No ROM routines should be invoked.
    cp = Classpad(bytes(0x2000000), debug=False, with_bsc=False,
                  with_cpg=False, with_adc=False)
    entry = run_hh3(cp, str(path), argv=[path.name], setup_symbols=True)
    assert cp.cpu.pc == entry
    # Volatile accumulator in examples/targets/hh3/smoke.c:
    expected = 7
    for i in range(8):
        expected = ((expected * 33) ^ (i + 1)) & 0xffffffff
    marker = 0x8c0f0000
    assert cp.mem.read32(marker) != expected, "Marker already initialized"
    for step in range(100000):
        if cp.mem.read32(marker) == expected:
            print(json.dumps({"target": "hh3", "status": "PASS",
                              "steps": step, "marker": hex(expected),
                              "entry": hex(entry)}))
            return
        if cp.cpu.ebreak or cp.cpu.pc == 0xffffffff:
            raise AssertionError(f"Guest halted before probe write: "
                                 f"steps={step} PC={cp.cpu.pc:#x} EXPEVT={cp.cpu.expevt:#x}")
        unknown_before = len(getattr(cp.cpu, "_warned_unknown", ()))
        cp.cpu.step()
        if len(getattr(cp.cpu, "_warned_unknown", ())) > unknown_before:
            raise AssertionError(f"Unknown SH4 instruction at step {step}")
        if cp.cpu.expevt:
            raise AssertionError(f"SH4 CPU exception {cp.cpu.expevt:#x} at "
                                 f"PC={cp.cpu.pc:#x}, TEA={cp.cpu.tea:#x}")
    raise AssertionError(f"Execution exceeded instruction limit, "
                         f"PC={cp.cpu.pc:#x}, marker={cp.mem.read32(marker):#x}")



def run_encoder_test(root, path):
    sys.path.insert(0, str(root))
    from ruk.exword import EXWord

    code = path.read_bytes()
    assert len(code) == 22, f"Unexpected SH4 probe size: {len(code)}"
    machine = EXWord()
    base = machine.arena_start
    machine.ram.write_bin(base - 0x8c000000, code)
    cpu = machine.cpu
    end = base + len(code)
    cpu.pc = base
    cpu.regs["pr"] = end

    for i in range(32):
        if cpu.pc == end:
            assert cpu.regs[0] == 5, f"Incorrect SH4 arithmetic: R0={cpu.regs[0]}"
            assert cpu.regs[1] == 7 and cpu.regs[2] == 12
            assert cpu.regs['sr'] & 1, "CMP/EQ should have set the T bit"
            print(json.dumps({"target": "sh4cc-encoder", "status": "PASS",
                              "steps": i, "result": cpu.regs[0],
                              "branch": "taken", "rts": "returned"}))
            return
        unknown = len(getattr(cpu, "_warned_unknown", ()))
        cpu.step()
        assert len(getattr(cpu, "_warned_unknown", ())) == unknown, "Unknown opcode"
        assert not cpu.expevt, f"SH4 exception {cpu.expevt:#x}"
    raise AssertionError(f"Native SH4 encoder probe did not return: PC={cpu.pc:#x}")



def run_bootstrap_compiler(root, compiler_edl, source_file, reference=None,
                           host_hh3=None, host_exe=None):
    """GCC-built sh4cc.edl must compile C INSIDE the RuK SH4 machine.

    The stock RuK ewxord HLE has read and console services but returns -1 for
    file_write. This test supplies only that sandboxed host operation, matching
    Toybox's documented shell_api. No host-side C compilation is substituted.
    """
    import tempfile
    from ruk.exword import EXWord
    from ruk.jcore.edl import EDLImage, run_edl
    from ruk.jcore.edl_hle import EDLServices
    from run_edl import run

    class WritableToyboxEDL(EDLServices):
        def invoke(self, name):
            if name == "file_write":
                addr, offset, buf, length, flags = (
                    self.arg(0), self.arg(1), self.arg(2),
                    self.arg(3), self.arg(4))
                if length > 16384 or flags & ~3:
                    return -1
                try:
                    file_path = self.native_path(self.cstring(addr))
                    if not file_path.parent.is_dir():
                        return -1
                    if not file_path.exists() and not (flags & 1):
                        return -1
                    mode = "wb" if flags & 2 else ("r+b" if file_path.exists() else "wb")
                    with file_path.open(mode) as f:
                        f.seek(offset)
                        f.write(self.read(buf, length))
                    return length
                except (OSError, ValueError):
                    return -1
            return super().invoke(name)

    with tempfile.TemporaryDirectory(prefix="sh4cc-ruk-") as temp:
        directory = Path(temp)
        path = directory / "source.c"
        path.write_bytes(source_file.read_bytes())
        output = directory / "result.edl"
        outlog = io.StringIO()
        machine = EXWord()
        services = WritableToyboxEDL(
            machine, directory, compiler_edl,
            script="source.c", args=("result.edl",), output=outlog)
        symbols = run_edl(machine, compiler_edl, services)
        rc, steps, _ = run(machine, services, symbols, 2500000)
        assert rc == 0, (
            f"sh4cc.edl failed, rc={rc}; console={outlog.getvalue()!r}")
        assert output.is_file(), "C compiler did not create output EDL"
        assert "compiled successfully" in outlog.getvalue(), outlog.getvalue()
        data = output.read_bytes()
        EDLImage(data)  # independently validate runtime relocation structures
        if reference:
            assert data == reference.read_bytes(), (
                "Host and GCC-built on-device compiler produced different ELF bytes")
        # Run the freshly generated SH4 instructions in a different RuK machine.
        run_machine = EXWord()
        run_services = EDLServices(run_machine, directory, output, output=io.StringIO())
        run_symbols = run_edl(run_machine, output, run_services)
        result, guest_steps, _ = run(run_machine, run_services, run_symbols, 100000)
        assert result == 8, (
            f"generated main() returned {result}, expected 8; "
            f"guest steps={guest_steps}")
        print(json.dumps({
            "target": "gcc-sh4cc-edl-to-generated-edl",
            "status": "PASS", "compiler_instructions": steps,
            "program_instructions": guest_steps, "output_bytes": len(data),
            "program_return": result,
            "matches_host_compiler": bool(reference),
            "console": outlog.getvalue().strip()}))
        # Prove the same GCC-built on-device sh4cc.edl can write native HH3
        # and NTOS PE, not merely that the host compiler can transcode them.
        for name, reference_file, execute in (
                ("result.hh3", host_hh3, run_generated_hh3),
                ("RESULT.EXE", host_exe, run_generated_ntos_raw)):
            log = io.StringIO()
            another = EXWord()
            services = WritableToyboxEDL(
                another, directory, compiler_edl, script="source.c",
                args=(name,), output=log)
            symbols = run_edl(another, compiler_edl, services)
            rc, steps, _ = run(another, services, symbols, 2500000)
            target_file = directory / name
            assert rc == 0 and target_file.is_file(), (
                f"sh4cc.edl failed producing {name}: "
                f"{rc} {log.getvalue()!r}")
            if reference_file:
                assert target_file.read_bytes() == reference_file.read_bytes(), (
                    f"On-device generated {name} differs from host compiler")
            execute(root, target_file, 8)
            print(json.dumps({
                "target": "ondevice-compiler-output", "file": name,
                "status": "PASS", "compiler_steps": steps,
                "bytes": target_file.stat().st_size,
                "matches_host": bool(reference_file)}))




def run_vir_edl(root, path, expected):
    """Exercise machine code lowered from optimized shecc SSA, not GCC."""
    sys.path.insert(0, str(root))
    from ruk.exword import EXWord
    from ruk.jcore.edl import EDLImage, run_edl
    from ruk.jcore.edl_hle import EDLServices
    from run_edl import run

    image = EDLImage(path.read_bytes())
    assert image.segments
    machine = EXWord()
    services = EDLServices(machine, path.parent, path, output=io.StringIO())
    symbols = run_edl(machine, path, services)
    rc, steps, _ = run(machine, services, symbols, 250000)
    assert rc == expected, (
        f"shecc VIR SH4 result {rc}, expected {expected}, "
        f"steps {steps}, file {path.name}")
    print(json.dumps({"target": "shecc-vir-sh4", "status": "PASS",
                      "file": path.name, "instructions": steps,
                      "code_result": rc, "file_bytes": path.stat().st_size}))



def run_generated_hh3(root, path, expected):
    """Execute actual sh4cc-generated HH3 instructions with RuK's HH3 loader."""
    sys.path.insert(0, str(root))
    from ruk.classpad import Classpad
    from ruk.jcore.hh3 import run_hh3

    cp = Classpad(bytes(0x2000000), debug=False, with_bsc=False,
                  with_cpg=False, with_adc=False)
    entry = run_hh3(cp, str(path), argv=[path.name], setup_symbols=True)
    cpu = cp.cpu
    sentinel = 0x8cffc000
    cpu.regs["pr"] = sentinel
    for step in range(100000):
        if cpu.pc == sentinel:
            assert cpu.regs[0] == expected, (
                f"SH4CC HH3 returned {cpu.regs[0]}, expected {expected}")
            print(json.dumps({"target": "generated-hh3", "status": "PASS",
                              "file": path.name, "steps": step,
                              "entry": hex(entry), "result": expected}))
            return
        unknown = len(getattr(cpu, "_warned_unknown", ()))
        cpu.step()
        assert len(getattr(cpu, "_warned_unknown", ())) == unknown, "Unknown HH3 opcode"
        assert not cpu.expevt, f"HH3 exception {cpu.expevt:#x}"
    raise AssertionError("sh4cc HH3 did not return")


def run_generated_ntos_raw(root, path, expected):
    """Validate PE and execute its SH4 instructions; NOT a full NTOS loader test."""
    import struct
    sys.path.insert(0, str(root))
    from ruk.exword import EXWord
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
    from sh4cc_package import check_pe
    check_pe(path)
    blob = path.read_bytes()
    pe = struct.unpack_from("<I", blob, 0x3c)[0]
    opt = struct.unpack_from("<H", blob, pe+20)[0]
    section = pe + 24 + opt
    size, offset = struct.unpack_from("<II", blob, section+16)
    virtual = struct.unpack_from("<I", blob, section+8)[0]
    code = blob[offset:offset+min(size,virtual)]
    assert 0 < len(code) <= 16384
    machine = EXWord()
    base = machine.arena_start
    machine.ram.write_bin(base-0x8c000000, code)
    cpu = machine.cpu
    end = base + 0xe0000
    cpu.regs[15] = base + 0xd0000
    cpu.regs["pr"] = end
    cpu.pc = base
    for step in range(100000):
        if cpu.pc == end:
            assert cpu.regs[0] == expected, (
                f"SH4CC NTOS code returned {cpu.regs[0]}, expected {expected}")
            print(json.dumps({"target": "generated-ntos-code", "status": "PASS",
                              "file": path.name, "steps": step,
                              "result": expected,
                              "note": "PE headers checked; raw code only, no NTOS loader"}))
            return
        unknown = len(getattr(cpu, "_warned_unknown", ()))
        cpu.step()
        assert len(getattr(cpu, "_warned_unknown", ())) == unknown, "Unknown NTOS opcode"
        assert not cpu.expevt, f"NTOS code exception {cpu.expevt:#x}"
    raise AssertionError("sh4cc NTOS payload did not return")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ruk", type=Path, required=True)
    parser.add_argument("--edl", type=Path)
    parser.add_argument("--hh3", type=Path)
    parser.add_argument("--raw", type=Path, help="Raw code emitted by sh4cc SH4 encoder")
    parser.add_argument("--generated-hh3", type=Path, action="append")
    parser.add_argument("--generated-exe", type=Path, action="append")
    parser.add_argument("--vir-o0", type=Path)
    parser.add_argument("--vir-o2", type=Path)
    parser.add_argument("--compiler-edl", type=Path,
                        help="GCC-built Toybox sh4cc.edl")
    parser.add_argument("--source-file", type=Path,
                        help="C test input, compiled inside RuK")
    parser.add_argument("--host-hh3", type=Path)
    parser.add_argument("--host-exe", type=Path)
    parser.add_argument("--host-reference", type=Path,
                        help="Optional byte-identical output from host bootstrap")
    args = parser.parse_args()
    if not args.edl and not args.hh3 and not args.raw and not args.compiler_edl and not args.vir_o0 and not args.vir_o2:
        parser.error("Specify --edl, --hh3, --raw or --compiler-edl")
    if args.edl:
        run_edl_test(args.ruk.resolve(), args.edl.resolve())
    if args.hh3:
        run_hh3_test(args.ruk.resolve(), args.hh3.resolve())
    if args.raw:
        run_encoder_test(args.ruk.resolve(), args.raw.resolve())
    for path in args.generated_hh3 or ():
        run_generated_hh3(args.ruk.resolve(), path.resolve(),
                          40 if "virtest" in path.name else 8)
    for path in args.generated_exe or ():
        run_generated_ntos_raw(args.ruk.resolve(), path.resolve(),
                               40 if "VIRTEST" in path.name else 8)
    if args.vir_o0:
        run_vir_edl(args.ruk.resolve(), args.vir_o0.resolve(), 40)
    if args.vir_o2:
        run_vir_edl(args.ruk.resolve(), args.vir_o2.resolve(), 40)
    if args.compiler_edl:
        if not args.source_file:
            parser.error("--compiler-edl requires --source-file")
        run_bootstrap_compiler(args.ruk.resolve(), args.compiler_edl.resolve(),
                               args.source_file.resolve(),
                               args.host_reference.resolve() if args.host_reference else None,
                               args.host_hh3.resolve() if args.host_hh3 else None,
                               args.host_exe.resolve() if args.host_exe else None)


if __name__ == "__main__":
    main()
