# Full shecc SSA/VIR compiler running on SuperH: RuK prototype

**Status: experimental proof-of-execution, NOT a deployable EX-word applet.**
Date: 30 November 2026. Work is on branch `sh4cc`, not master.

## What is now real

The existing single-translation-unit `src/main.c` was compiled by
`sh4a_nofpueb-elf-gcc` into **SH4A big-endian native instructions**, without
replacing its original C frontend, SSA builder, optimizer or backends.
`tools/sh4cc_rv32_edl_bridge.c` uses Toybox's SHL1 service table for
`open/read/write/lseek` and bounded heap allocation. An experimental EDL
wrapper built by `tools/sh4cc_rv32_native_pack.py` lets pinned RuK load and
run that **complete shecc compiler on the SH4 CPU**.

The developer EDL supports:
- `shecc-rv [ -O0 ] source.c out.elf`: original shecc frontend, VIR,
  RV32 backend and ELF32LE RISC-V file serialization.
- `shecc-rv --sh4-out [ -O0 ] source.c out.edl`: the **same frontend
  and SSA/VIR optimizer**, but select `src/codegen/sh4/vir.c` and write
  SuperH ELF32BE EDL. The extension also supports basic `.hh3` and
  experimental `.exe` through the existing serializer.

These are not the `-O0/-O1/-O2` controls of the SON5H-derived resident
`sh4cc.edl`. In this development wrapper `-O0` maps to original shecc's
`--no-opt`, and omitting it means original shecc's optimized VIR pipeline.

The shipped, previously verified `sh4cc.edl` still runs the SON5H-derived
AST optimizer and has broader C capability. Do not replace it with this
prototype until its includes, memory handling, SH4 calls/arrays/ABIs and
full Toybox loading are validated.

## Original shecc/RV32 differential regression

[RuK job on branch sh4cc](https://github.com/TheRainbowPhoenix/shecc-superh/actions/workflows/sh4cc-rv32-on-sh4.yml)
cross-builds original shecc for SH4 and executes it as a Toybox-like EDL.
It then compares the **entire** generated RV32 ELF against `out/shecc` on
a native host with the identical RISC-V configuration.

| Source | VIR optimizer | SH4 compiler steps (RuK) | Generated RISC-V ELF | Full byte equality |
|---|---|---:|---:|---|
| Arithmetic constant | O0 | 510,768 | 4,492 B | Yes |
| Arithmetic constant | O2 | 529,115 | 4,492 B | Yes |
| Runtime-dependent loop | O0 | 755,256 | 4,492 B | Yes |
| Runtime-dependent loop | O2 | 784,454 | 4,492 B | Yes |

The generated ELF has valid ELF32 little-endian program/section headers,
RV32 machine type 243 and complete target program bytes.

**Critical bug fixed:** original `src/elf.c` copied ELF32 section/program
header structs directly into the output. That worked on x64 for RV32 output,
but emitted byte-swapped headers on big-endian SH4. Both writes now serialize
all fields explicitly in the *target* byte order. This is the most important
cross-endian regression discovered in the first stage.

## Original shecc/VIR/SH4 on-device execution regression

The SH4 native build also enables `SH4CC_VIR_EXPERIMENT` and compiles the
host-only SH4 emitter in the *same* resident image. Each generated SuperH EDL
is compared byte-for-byte against a hosted shecc `--sh4-out` compiler built
with the same RISC-V target configuration. The emitted programs then execute
inside a **second**, clean RuK instance, checking their integer results.

| Source | O0 run steps | O2 run steps | Expected return |
|---|---:|---:|---:|
| Arithmetic | 19 | 8 | 12 |
| Branch and loop | 657 | 452 | 40 |
| Negative division/remainder | 796 | 784 | 23 |
| Nested loops | 1,173 | 854 | 90 |

These tests demonstrate that `vir_frontend_optimize` is active **inside
the SH4-resident process** and its results reach the SH4 emitter correctly.
They are not evidence that this emitter handles all C or all possible VIR ops.
Additional unsigned power-of-two and SH4 variable-shift cases are in CI.

## SH4 register-bank instruction selection

The original VIR SH4 prototype stored almost every SSA value on the stack.
Accesses after slot 15 required multi-instruction frame address arithmetic.
The improved emitter uses R8-R12 as **callee-saved banks of 16 consecutive
32-bit frame slots**. Each bank allows a single `mov.l @(disp,Rm),Rn`
or `mov.l Rm,@(disp,Rn)`; it saves/restores the used bank registers and
initializes bank pointers from R14 at function entry.

The branch-loop test fell from about 1,067 instructions in the older
spill-based backend to **452** with banking and existing SSA optimizations.
It is a **frame-address optimization**, not yet proper liveness-based
register allocation of SSA values. Native SH4 integer shifts now use
SHAD/SHLD and power-of-two unsigned divisions use SHLR/AND patterns.
These require dedicated correctness tests for high unsigned values and
arithmetic right shifts.

## Current resident RAM budget

Measured prototype, pinned toolchain:

| Component | Byte count |
|---|---:|
| SH4 `.text` | 387,316 |
| `.data` | 636 |
| `.bss` | 525,728 |
| Total linked sections | 913,680 |
| Highest PT_LOAD byte offset | 913,696 |
| Test EDL arena size | 983,040 (0xF0000) |
| Unallocated arena headroom before stack | 69,344 |

This is **very tight**. The experimental resident compiler uses
`SH4CC_EDL_SMALL_ARENAS`: default arena 8 KiB, small arena 4 KiB, large
arena 16 KiB, MAX_CODE 16 KiB and constrained ELF output tables.
The SHL1 adapter also has a 380,000-byte fixed heap with reclamation.
Large C files will run out of memory; no OOM/stack margin guarantee yet.
Compiler step counts are RuK interpreter steps, not physical SH4 cycles.

## Safety, ABI and deployment limitations

1. `tools/sh4cc_rv32_native_pack.py` targets **exactly** 0x8c800000 and
   uses a minimal relocation anchor. The package is **not truly relocatable**
   and must not be installed on an actual EX-word until all R_SH relocations,
   imports and physical memory requirements are handled correctly.
2. The proof-of-concept adapter still uses `--allow-multiple-definition`
   to resolve its allocator symbols against newlib. The allocator, heap/stack
   coexistence and syscall stubs must be audited or replaced.
3. The ToolBox `file_write` host service is absent from RuK ewxord; the
   test emulates only that specific sandboxed host-service ABI. Real flash
   writes, file paths, and persistence are **not verified** on hardware.
4. The `src/main.c` build uses `ARCH=riscv` as a 32-bit frontend layout,
   and `--sh4-out` as the output selector. A proper `ARCH=sh4` target
   definition, preprocessor macros and distinct ELF/ABI target profile
   remain necessary.
5. The VIR SH4 compiler still supports only a subset: primarily one
   `int main(void)`, scalar arithmetic, branches and returns. Dynamic
   arbitrary function calls, aggregate/array addressing, globals, full
   relocation, little-endian SH4 and complex C remain to be added.

## Next optimization and completion work

1. **Make the EDL portable and safe**: real relocation processing, ABI
   validation, remove the newlib malloc collision, add heap/stack guards
   and reliable OOM errors. Make absolute arena-base independence a RuK
   test by deliberately changing the relocation base.
2. **Increase native shecc source capacity** without exceeding the SH4
   resident arena: reclaim per-function VIR scratch, stream output,
   bound optimizer tables, reduce duplicate C/ELF buffers. Report peak
   memory and compile steps for each C source.
3. **Complete SH4 VIR lowering**: typed memory loads/stores, globals,
   arrays, soft-div, function calls/ABI, T-bit dependencies and branch
   delay slots. Require full nine advanced `observed[16]` oracles before
   retiring the legacy SON5H-derived compiler.
4. **Allocate actual SSA values to registers** using shecc liveness/live
   intervals, constrained SH4 addressing and phi-copy resolution. Current
   banked frames are an efficient interim strategy but still spill every
   SSA intermediate.
5. **Target-specific optimizations**: load/store base+disp folding,
   constant materialization and literal pooling; SHAD/SHLD for variable
   signed/unsigned shifts; unsigned power-of-two quotient/remainder;
   signed constant division using bias corrections; efficient compare and
   T-bit fusion; local delay-slot scheduling with proven dependencies;
   optimized function prologue and caller/callee preservation.
6. **Benchmark against GCC and SON5H in RuK** on volatile integer loops,
   pointers, arrays, recursion, RC4/CRC/MD5/SHA-256 and two unchanged
   Toybox C modules. Report correctness, code bytes, main steps, compiler
   steps and peak resident memory separately. Do not claim hardware
   cycle-level speed or full ABI portability from emulator-only tests.

The eventual desired deployment is an optimized `sh4cc.edl` using the
complete shecc frontend and SSA/VIR pipeline, with the SON5H-derived
compiler available as a compatibility fallback until parity.
