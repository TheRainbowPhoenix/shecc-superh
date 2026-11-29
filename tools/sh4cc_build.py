#!/usr/bin/env python3
"""Build SH4BE C applications with an EXTERNAL GNU backend, then package.

This is a transitional target-contract driver while sh4cc's native SuperH
backend is being implemented. The output is GNU-generated SH4 machine code,
not shecc-generated code. All three profiles accept a target-specific C
source, not an arbitrary portable C program: each requires its own entrypoint
and host services.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

from sh4cc_package import PackageError, package


def run(argv):
    print("+", " ".join(str(x) for x in argv), flush=True)
    subprocess.run([str(x) for x in argv], check=True)


def build(args):
    source = Path(args.source).resolve()
    output = Path(args.output).resolve()
    if not source.is_file():
        raise PackageError("Missing C source: " + str(source))
    project = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="sh4cc-target-") as tmp:
        work = Path(tmp)
        if args.target == "edl":
            if not args.edelweiss_sdk or not args.toybox_include or not args.fxsdk:
                raise PackageError("EDL needs --edelweiss-sdk, --toybox-include and --fxsdk")
            toolchain = Path(args.fxsdk) / "lib/cmake/fxsdk/EXWORD.cmake"
            if not toolchain.is_file():
                raise PackageError("EXWORD.cmake not found in --fxsdk prefix")
            cmake_build = work / "edl"
            run(["cmake", "-S", project / "examples/targets/edl", "-B", cmake_build,
                 "-DCMAKE_TOOLCHAIN_FILE=" + str(toolchain),
                 "-DEDELWEISS_SDK_DIR=" + str(Path(args.edelweiss_sdk).resolve()),
                 "-DTOYBOX_INCLUDE_DIR=" + str(Path(args.toybox_include).resolve()),
                 "-DSH4CC_SOURCE=" + str(source)])
            run(["cmake", "--build", cmake_build, "--parallel", "2"])
            elf = cmake_build / "sh4cc_target_smoke.edl"
            if args.compiler_output:
                # A genuine SH4 executable that reads C and produces EDLs,
                # but still uses a deliberately restricted bootstrap frontend.
                package("edl", cmake_build / "sh4cc.edl",
                        args.compiler_output)
        else:
            prefix = args.toolchain_prefix
            gcc = prefix + "gcc"
            if args.target == "hh3":
                elf = work / "hh3.elf"
                stripped = work / "stripped.elf"
                sdk = Path(args.hh3_sdk)
                run([gcc, "-O2", "-ffreestanding", "-fno-builtin",
                     "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
                     "-I" + str(sdk / "include"), source,
                     "-L" + str(sdk), "-lsdk", "-o", elf])
                run([prefix + "strip", "-o", stripped, elf])
                elf = stripped
            elif args.target == "ntos":
                if not args.elf2ntx:
                    raise PackageError("NTOS requires --elf2ntx from NTOS_SH4")
                obj = work / "payload.o"
                elf = work / "payload.elf"
                script = project / "examples/targets/ntos/payload.ld"
                run([gcc, "-O2", "-ffreestanding", "-fno-builtin",
                     "-fno-stack-protector", "-c", source, "-o", obj])
                run([gcc, "-nostdlib", "-Wl,--emit-relocs", "-Wl,-e,_main",
                     "-T", script, "-o", elf, obj])
            else:
                raise PackageError("Unsupported target: " + args.target)
        package(args.target, elf, output, args.elf2ntx)
    print("BUILT", args.target, output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=["edl", "hh3", "ntos"], required=True)
    parser.add_argument("--source", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--toolchain-prefix", default="sh4a_nofpueb-elf-")
    parser.add_argument("--hh3-sdk", default="/sdk")
    parser.add_argument("--compiler-output", type=Path,
                        help="With --target edl also package GCC-built sh4cc.edl")
    parser.add_argument("--edelweiss-sdk")
    parser.add_argument("--toybox-include")
    parser.add_argument("--fxsdk")
    parser.add_argument("--elf2ntx", help="NTOS_SH4/tools/elf2ntx.py")
    args = parser.parse_args()
    try:
        build(args)
    except (PackageError, OSError, subprocess.CalledProcessError) as exc:
        parser.exit(1, "sh4cc build: " + str(exc) + "\n")


if __name__ == "__main__":
    main()
