#!/usr/bin/env python3
"""Execute the REAL GCC-built optimizing sh4cc.edl in RuK for 9 complex C cases.

Every C compilation runs on RuK's SH4A interpreter, not the host. Then the
generated EDL runs in a fresh SH4 machine. Compare return code and every
observed[] word to the independently verified GCC O2 / SON5H golden data.

RuK ewxord currently lacks writable filesystem HLE: this test adds precisely
Toybox's existing sandboxed file_write ABI, never substitutes host compilation.
"""
import argparse
import io
import hashlib
import json
import shutil
import struct
import sys
import tempfile
from pathlib import Path


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--ruk", type=Path, required=True)
    cli.add_argument("--compiler", type=Path, required=True)
    cli.add_argument("--cases", type=Path,
                     default=Path("tests/sh4cc_advanced"))
    cli.add_argument("--report", type=Path)
    cli.add_argument("--levels", default="0,1,2")
    cli.add_argument("--case-names", default="")
    cli.add_argument("--code-reference", type=Path,
                     help="optional SHA256 reference for O2 compiler output")
    args = cli.parse_args()

    sys.path.insert(0, str(args.ruk.resolve()))
    from ruk.exword import EXWord
    from ruk.jcore.edl import EDLImage, run_edl
    from ruk.jcore.edl_hle import EDLServices
    from run_edl import run

    class WritableToyboxEDL(EDLServices):
        def invoke(self, name):
            if name != "file_write":
                return super().invoke(name)
            addr, offset, buf, length, flags = (
                self.arg(0), self.arg(1), self.arg(2),
                self.arg(3), self.arg(4))
            if length > 65536 or flags & ~3:
                return -1
            try:
                file_path = self.native_path(self.cstring(addr))
                if not file_path.parent.is_dir():
                    return -1
                if not file_path.exists() and not flags & 1:
                    return -1
                mode = "wb" if flags & 2 else (
                    "r+b" if file_path.exists() else "wb")
                with file_path.open(mode) as writer:
                    writer.seek(offset)
                    writer.write(self.read(buf, length))
                return length
            except (OSError, ValueError):
                return -1

    cases = json.loads((args.cases / "golden.json").read_text())["cases"]
    only = set(args.case_names.split(",")) if args.case_names else None
    baseline = None
    if args.code_reference:
        baseline = json.loads(args.code_reference.read_text())["digests"]
    results = []
    compiler = args.compiler.resolve()
    if not compiler.is_file():
        raise FileNotFoundError(compiler)
    for testcase in cases:
        name = testcase["name"]
        if only is not None and name not in only:
            continue
        source = args.cases / (name + ".c")
        if not source.is_file():
            raise FileNotFoundError(source)
        for level in args.levels.split(","):
            if level not in ("0", "1", "2"):
                raise ValueError("Optimizer level must be 0, 1 or 2")
            with tempfile.TemporaryDirectory(prefix="sh4cc-ruk-") as tmp:
                directory = Path(tmp)
                shutil.copyfile(source, directory / "source.c")
                output = directory / "result.edl"
                log = io.StringIO()
                machine = EXWord()
                services = WritableToyboxEDL(
                    machine, directory, compiler, script="-O" + level,
                    args=("source.c", "result.edl"), output=log)
                symbols = run_edl(machine, compiler, services)
                rc, compile_steps, _ = run(
                    machine, services, symbols, max_steps=3500000)
                if rc != 0 or not output.is_file():
                    raise AssertionError(
                        f"{name} O{level}: compiler rc={rc}, "
                        f"stdout={log.getvalue()!r}")
                raw = output.read_bytes()
                if baseline is not None and level == "2":
                    expected_hash = baseline.get(name)
                    actual_hash = hashlib.sha256(raw).hexdigest()
                    if not expected_hash or expected_hash != actual_hash:
                        raise AssertionError(
                            f"{name}/O2: machine-code image changed during "
                            f"SON5H readability-only refactor: "
                            f"{actual_hash} != {expected_hash}")
                image = EDLImage(raw)
                symtab = image.section(".symtab")
                assert symtab is not None
                # The second non-null symbol is the global observed[].
                _, value, size, _, _, _ = struct.unpack_from(
                    ">IIIBBH", raw, symtab[4] + 32)
                if size != 64:
                    raise AssertionError(f"{name}: missing observed[16] symbol")
                run_machine = EXWord()
                run_services = EDLServices(
                    run_machine, directory, output, output=io.StringIO())
                run_symbols = run_edl(run_machine, output, run_services)
                program_rc, runtime_steps, _ = run(
                    run_machine, run_services, run_symbols, max_steps=600000)
                load_bias = run_machine.arena_start - 0x8c700000
                observed = [
                    run_machine.mem.read32(value + load_bias + i * 4)
                    for i in range(16)
                ]
                expect = testcase["expected"]
                if program_rc != expect["return"] or observed != expect["observed"]:
                    raise AssertionError(
                        f"{name} O{level}: got return {program_rc}, "
                        f"observed {observed}; expected {expect}")
                section = image.section(".text")
                record = {
                    "case": name, "optimization": "O" + level,
                    "status": "PASS", "compile_steps": compile_steps,
                    "runtime_steps": runtime_steps,
                    "edl_bytes": len(raw),
                    "text_bytes": section[5] if section else None
                }
                print(json.dumps(record), flush=True)
                results.append(record)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(results, indent=2) + "\n")
    assert results
    print("PASS:", len(results), "SH4 on-device C compilations with",
          "full observed[16] results", flush=True)


if __name__ == "__main__":
    main()
