#!/usr/bin/env python3
"""Compare executable SH4 output from sh4cc and GCC in the same RuK CPU core.

Measures .text bytes and RuK cpu.step() calls; these are not hardware cycles.
VIR debug ELF and GCC ELF start at main() in the same CPU harness.
EDL measurements are retained separately for end-to-end comparisons.
"""
import argparse
import io
import json
from pathlib import Path
import statistics
import struct
import sys

MAX_STEPS = 400000
GCC_LEVELS = ("O0", "O1", "O2", "Os")
OUR_MODES = ("bootstrap", "vir_o0", "vir_o2",
             "vir_debug_o0", "vir_debug_o2")

def elf_info(path):
    blob = path.read_bytes()
    if blob[:7] != b"\x7fELF\x01\x02\x01":
        raise ValueError("Expected ELF32 big endian")
    if struct.unpack_from(">H", blob, 18)[0] != 42:
        raise ValueError("Expected SuperH machine")
    entry, phoff, shoff = struct.unpack_from(">III", blob, 24)
    phentsize, phnum, shentsize, shnum, shstr = struct.unpack_from(
        ">HHHHH", blob, 42)
    if phentsize != 32 or shentsize != 40 or shstr >= shnum:
        raise ValueError("Invalid ELF table headers")
    segments = []
    for i in range(phnum):
        typ, off, va, pa, filesz, memsz, flags, align = struct.unpack_from(
            ">IIIIIIII", blob, phoff+i*32)
        if typ == 1:
            if off + filesz > len(blob) or filesz > memsz:
                raise ValueError("Invalid PT_LOAD")
            segments.append((va, blob[off:off+filesz], memsz))
    sections = [struct.unpack_from(">IIIIIIIIII", blob, shoff+i*40)
                for i in range(shnum)]
    names_sec = sections[shstr]
    names = blob[names_sec[4]:names_sec[4]+names_sec[5]]
    size = None
    for section in sections:
        if names[section[0]:].split(b"\0",1)[0] == b".text":
            size = section[5]
            break
    if size is None or not segments:
        raise ValueError("Missing .text or PT_LOAD")
    return entry, segments, size

def execute_edl(path):
    from ruk.exword import EXWord
    from ruk.jcore.edl import run_edl
    from ruk.jcore.edl_hle import EDLServices
    from run_edl import run

    _, segments, size = elf_info(path)
    machine = EXWord()
    service = EDLServices(machine, path.parent, path, output=io.StringIO())
    symbols = run_edl(machine, path, service)
    value, steps, _ = run(machine, service, symbols, max_steps=MAX_STEPS)
    return value, steps, size - 4

def execute_direct(path):
    from ruk.exword import EXWord
    entry, segments, size = elf_info(path)
    machine = EXWord()
    cpu = machine.cpu
    base = machine.arena_start
    for addr, data, memsz in segments:
        # GNU ld puts a PT_LOAD for ELF headers slightly below .text's
        # requested 0x8c700000 VMA. It is still valid EX-word RAM.
        # Reject P0, MMIO and addresses outside the SDRAM window.
        if addr < 0x8c000000 or addr + memsz > 0x8d000000:
            raise ValueError(
                f"Direct ELF PT_LOAD outside Exword SDRAM: {addr:#x}"
                f" + {memsz:#x}, expected P1 RAM")
        machine.ram.write_bin(addr-0x8c000000, data)
        if memsz > len(data):
            machine.ram.write_bin(addr-0x8c000000+len(data),
                                  bytes(memsz-len(data)))
    sentinel = base + 0xe0000
    cpu.regs[15] = base + 0xd0000
    cpu.regs["pr"] = sentinel
    cpu.pc = entry
    for step in range(MAX_STEPS):
        if cpu.pc == sentinel:
            result = cpu.regs[0] & 0xffffffff
            if result & 0x80000000:
                result -= 0x100000000
            return result, step, size
        unknown = len(getattr(cpu, "_warned_unknown", ()))
        cpu.step()
        if len(getattr(cpu, "_warned_unknown", ())) > unknown:
            raise ValueError("RuK unsupported SH4 opcode")
        if cpu.expevt:
            raise ValueError(f"RuK exception {cpu.expevt:#x}")
    raise ValueError("Direct ELF program did not return before instruction limit")

def trial(path, expected, gcc=False):
    if not path.is_file():
        return {"status": "UNSUPPORTED"}
    try:
        actual, steps, size = (execute_direct(path) if gcc
                               else execute_edl(path))
        return {"status": "PASS" if actual == expected else "WRONG",
                "actual": actual, "expected": expected,
                "steps": steps, "text_bytes": size}
    except Exception as error:
        return {"status": "ERROR", "error": str(error)}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ruk", type=Path, required=True)
    parser.add_argument("--gcc", type=Path, required=True)
    parser.add_argument("--our", type=Path, required=True)
    parser.add_argument("--cases", type=Path,
                        default=Path("benchmarks/sh4cc/cases.json"))
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    sys.path.insert(0, str(args.ruk.resolve()))
    cases = json.loads(args.cases.read_text())["cases"]
    results, failures, ratios_bytes, ratios_steps = [], [], [], []
    for case in cases:
        name, expected, tier = case["name"], case["expected"], case["tier"]
        methods = {}
        for mode in OUR_MODES:
            debug = mode.startswith("vir_debug")
            methods[mode] = trial(args.our/mode/(name+(".elf" if debug else ".edl")),
                                  expected, gcc=debug)
        for level in GCC_LEVELS:
            methods["gcc_"+level] = trial(
                args.gcc/(name+"-"+level+".elf"), expected, gcc=True)
        for method, result in methods.items():
            status = result["status"]
            if status in ("WRONG", "ERROR") or (
                    status == "UNSUPPORTED" and
                    (tier == "core" or method.startswith("gcc_") or
                     (case.get("require_vir", False) and method != "bootstrap"))):
                failures.append(f"{name} {method}: {result}")
        ours, gcc = methods["vir_debug_o2"], methods["gcc_O2"]
        if tier == "core" and ours["status"] == gcc["status"] == "PASS":
            ratios_bytes.append(ours["text_bytes"]/max(gcc["text_bytes"],1))
            ratios_steps.append(ours["steps"]/max(gcc["steps"],1))
        results.append({"name": name, "expected": expected,
                        "tier": tier, "methods": methods})
        print(name, " ".join(k+"="+v["status"] for k,v in methods.items()),
              flush=True)
    summary = {
        "case_count": len(results),
        "core_cases": sum(r["tier"]=="core" for r in results),
        "advanced_cases": sum(r["tier"]=="advanced" for r in results),
        "vir_debug_o2_over_gcc_o2_median_text_ratio":
            statistics.median(ratios_bytes) if ratios_bytes else None,
        "vir_debug_o2_over_gcc_o2_median_step_ratio":
            statistics.median(ratios_steps) if ratios_steps else None,
        "failure_count": len(failures)
    }
    args.report.mkdir(parents=True, exist_ok=True)
    (args.report/"results.json").write_text(
        json.dumps({"summary":summary,"cases":results}, indent=2)+"\n")
    methods = list(OUR_MODES)+["gcc_"+x for x in GCC_LEVELS]
    lines = ["# SH4CC vs GCC: RuK results", "",
             "B = ELF .text bytes; steps = RuK interpreted CPU steps, not "
             "hardware timing. GCC and VIR debug start at main using identical "
             "harnesses; other VIR and bootstrap columns include EDL entry/data.",
             "", "| Case | Expected | "+" | ".join(methods)+" |",
             "|---|---|"+"|".join(["---"]*len(methods))+"|"]
    for r in results:
        cols = [r["name"],str(r["expected"])]
        for method in methods:
            value = r["methods"][method]
            cols.append((str(value["text_bytes"])+" B / "+
                         str(value["steps"])+" steps")
                        if value["status"]=="PASS" else value["status"])
        lines.append("| "+" | ".join(cols)+" |")
    lines.extend(["","Median VIR debug O2 / GCC O2 text ratio: "+
                  str(summary["vir_debug_o2_over_gcc_o2_median_text_ratio"]),
                  "Median VIR debug O2 / GCC O2 instruction ratio: "+
                  str(summary["vir_debug_o2_over_gcc_o2_median_step_ratio"]), ""])
    (args.report/"REPORT.md").write_text("\n".join(lines))
    print(json.dumps(summary,indent=2))
    if failures:
        print("FAILURES:\n"+"\n".join(failures), file=sys.stderr)
    return int(bool(failures))

if __name__ == "__main__":
    sys.exit(main())
