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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ruk", type=Path, required=True)
    parser.add_argument("--edl", type=Path)
    parser.add_argument("--hh3", type=Path)
    args = parser.parse_args()
    if not args.edl and not args.hh3:
        parser.error("Specify --edl or --hh3")
    if args.edl:
        run_edl_test(args.ruk.resolve(), args.edl.resolve())
    if args.hh3:
        run_hh3_test(args.ruk.resolve(), args.hh3.resolve())


if __name__ == "__main__":
    main()
