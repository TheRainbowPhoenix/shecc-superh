#!/usr/bin/env python3
"""Build the same C corpus through host sh4cc bootstrap and shecc SSA VIR SH4.

GCC output is built separately by SH4 cross tools. No failed advanced case is
silently dropped: advanced cases are recorded as supported or unsupported.
The seven 'core' cases must compile in all three sh4cc configurations.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys

def compile_case(command):
    result = subprocess.run(command, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True,
                            check=False)
    return result.returncode, result.stdout.strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default="benchmarks/sh4cc")
    parser.add_argument("--out", required=True)
    parser.add_argument("--vir", required=True)
    parser.add_argument("--bootstrap", required=True)
    args = parser.parse_args()

    root = Path(args.root)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    cases = json.loads((root / "cases.json").read_text())["cases"]
    methods = ("bootstrap", "vir_o0", "vir_o2",
               "vir_debug_o0", "vir_debug_o2")
    results = []
    failures = []

    for case in cases:
        name = case["name"]
        src = root / (name + ".c")
        item = {"name": name, "expected": case["expected"],
                "tier": case["tier"], "methods": {}}
        for method in methods:
            debug = method.startswith("vir_debug")
            dest = out / method / (name + (".elf" if debug else ".edl"))
            dest.parent.mkdir(parents=True, exist_ok=True)
            if method == "bootstrap":
                command = [args.bootstrap, str(src), str(dest), name]
            else:
                command = [args.vir, "--sh4-debug" if debug else "--sh4-edl",
                           "--no-libc", "-o", str(dest)]
                if method.endswith("o0"):
                    command.append("--no-opt")
                command.append(str(src))
            rc, message = compile_case(command)
            success = rc == 0 and dest.is_file() and dest.stat().st_size > 0
            item["methods"][method] = {
                "status": "compiled" if success else "unsupported",
                "diagnostic": message[-900:] if not success else ""}
            required = (case["tier"] == "core" or
                        (case.get("require_vir", False) and method != "bootstrap"))
            if required and not success:
                failures.append(f"{name}/{method}: {message}")
            print(f"{name:14s} {method:10s} "
                  f"{'compiled' if success else 'unsupported'}")
        results.append(item)

    (out / "build-results.json").write_text(
        json.dumps({"cases": results}, indent=2) + "\n")
    if failures:
        print("\nCore compilation failures:\n" + "\n".join(failures),
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
