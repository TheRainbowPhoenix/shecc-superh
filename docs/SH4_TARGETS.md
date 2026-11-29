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
- The host artifact currently copies upstream x86-64 shecc to the requested
  name sh4cc. It is a frontend/optimizer development binary: it does NOT
  emit SH4 yet.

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
3. EX-word fxSDK + pinned Edelweiss + Toybox headers: compile a valid
   sh4test command applet EDL and check its manifest, ELF class and endian.

Every current target smoke sample is compiled with GNU SH4. It must be
replaced with sh4cc-generated code when the backend passes execution tests.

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
