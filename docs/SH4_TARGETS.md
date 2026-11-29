# sh4cc SuperH target work — staged implementation

Branch: sh4cc. The compiler executable will be named **sh4cc**.
CPU: SH73050 SH4AL-DSP; 32-bit integer/no-FPU. The design will separate
CPU, endianness, ABI, executable format and runtime.

## Actual implementation status

- SH4 16-bit instruction encoders, PC-relative branches and both endian
  serializers are present in src/codegen/sh4/encode.h and have host unit tests.
- tools/sh4cc_package.py checks and packages ALREADY LINKED SH4 big-endian
  ELF/EDL or D01 images. It does not compile C, link binaries, change an ABI,
  generate import tables or swap endian. NTOS packaging delegates to the
  authoritative elf2ntx.py in NTOS_SH4.
- examples/targets/* are GNU SH4 cross-toolchain smoke samples. Their outputs
  prove format/ABI build routes, NOT the existence of a native shecc backend.
- **Working SH4 bootstrap compiler:** `src/codegen/sh4/bootstrap.c`
  implements an independent, integer-only C subset frontend plus SH4A-NOFPU
  machine-code emission and relocatable ELF32 big-endian EDL serialization.
  The GCC-built Toybox applet is `examples/targets/edl/sh4cc.c`, packaged as
  `sh4cc.edl`. Its generated C program is NOT compiled by GNU GCC: SH4
  instructions are emitted by our own backend.
- **Still missing:** the shecc **VIR/SSA optimizer is NOT connected** to this
  bootstrap code generator. The host artifact `sh4cc` from upstream shecc
  remains x86-64 and does not support an `ARCH=sh4` target. This limited
  independent compiler must not be mistaken for a finished shecc SH4 port.

## Existing packaging interface

    python3 tools/sh4cc_package.py --target edl --input linked.edl --output out/foo.edl
    python3 tools/sh4cc_package.py --target hh3 --input linked.elf --output out/foo.hh3
    python3 tools/sh4cc_package.py --target ntos --input linked.elf --output out/FOO.EXE --elf2ntx ../NTOS_SH4/tools/elf2ntx.py
    python3 tools/sh4cc_package.py --target d01 --input generated.d01 --output out/foo.d01

EDL for the Toybox CLI requires a non-ALLOC .edl.cmd manifest in addition to
normal .edl.meta. HH3 needs HH3 SDK startup and memory layout. NTOS requires
NTOS payload linking and --emit-relocs. A .hh3 is an ELF container rather
than a generic binary renamed to another ABI.

## CI jobs

1. Host x86-64 build and tests: baseline upstream compiler with VIR,
   backend encoder tests and packaging contract unit tests.
2. Hollyhock-3 official toolchain: compile a standalone HH3 sample and
   convert a freestanding NTOS payload into a PE32 EXE. Verify output.
3. EX-word fxSDK + pinned Edelweiss + Toybox headers: compile both the EDL
   packaging smoke app and the **GCC-built real sh4cc.edl compiler**.
4. RuK ewxord execution: run the EDL and HH3 smoke programs, run raw original
   SH4 instructions, then execute GCC-built `sh4cc.edl` against
   `tests/sh4cc_bootstrap_input.c`. Read C via Toybox shell_api, write
   `result.edl`, validate that ELF, run it inside a NEW RuK machine, check
   return code 8, and compare the ELF byte-for-byte against the host compiler.

The source that creates the `sh4cc.edl` compiler executable is currently
compiled by GCC; the C input to this compiler is handled by sh4cc itself.
The EDL and HH3 smoke samples are likewise still GCC-built. RuK ewxord
currently lacks the `file_write` host service, so the integration test
supplies a sandboxed implementation matching the Toybox shell ABI.

## Using the working minimal C compiler

Inside Toybox, install the CI `sh4cc.edl` artifact with the other command
applets, then run:

    sh4cc source.c result.edl

The input must currently be one function, `int main(void) { ... }`.
Supported: up to 16 integer locals, decimal/hex constants, unary +/-/!/~,
`+`, `-`, `*`, bitwise `&`, `|`, `^`, signed comparisons, simple assignments,
compound +=/-=, ++/--, blocks, `if/else`, `while`, `for` and `return`.
No other functions, pointers, arrays, aggregates, system calls, floating
point, divisions, preprocessor, or GCC/Windows CE calling conventions.

The output is always a *Toybox EDL command module* using the output file's
basename (lowercase ASCII letters, digits, hyphen or underscore) as the
command name. It is NOT yet an HH3/NTOS converter. Source size is capped
at 16 KiB and machine code at 1800 SH4 16-bit words. The 64-byte frame
reserves 16 local 32-bit integer slots.

On a Linux host, test the bootstrap compiler without SH4 GCC:

    cc -std=c99 -O2 tools/sh4cc_bootstrap_host.c -o sh4cc-bootstrap
    ./sh4cc-bootstrap tests/sh4cc_bootstrap_input.c result.edl result

This host compiler should produce byte-for-byte the same binary as the
GCC-built `sh4cc.edl`; CI checks that property.

## Backend milestones

1. Wire a SH4 target descriptor and 16-bit byte-offset emission into VIR
   machine lowering. Use conservative registers and explicit T-bit effects.
2. Emit SH4AL-NOFPU machine instructions and run basic arithmetic/call/
   pointer/branch tests under RuK (optimizer off/on). Keep RV32 control CI.
3. Add allocatable SH4 registers with R0 special constraints, PR/MACH/MACL,
   frame layouts, ABI descriptors, literal pools and delay slots.
4. Compile and run ASTRA6 integer regression suite. Self-compile sh4cc
   on device and check deterministic bootstrap, peak RAM and binary size.
5. Implement GNU SH ABI, HH3 SDK ABI, Toybox EDL API and NTOS PE ABI
   explicitly. Then make package artifact jobs use actual sh4cc output.
6. Add little-endian target support, DSP intrinsics, advanced peepholes
   and optional resource lifetime analysis.

Reference contracts:
- Edelweiss sdk/GenerateEDL.cmake, sdk/edl.ld.in
- Exword-toybox include/shell_api.h and include/shell_format.h
- NTOS_SH4 payload/payload.ld and tools/elf2ntx.py
- ghcr.io/classpaddev/hollyhock-3:v2.2.2
