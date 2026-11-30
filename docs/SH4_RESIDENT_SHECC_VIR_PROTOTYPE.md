# Unified relocatable shecc SSA/VIR compiler running as SH4 EDL

**Status: emulator-validated development build, NOT hardware-certified.**
Date: 30 November 2026. Development branch: `sh4cc`.
The output is **one** `sh4cc-full-vir.edl`, applet command `sh4cc-vir`,
containing the *original shecc C frontend, SSA/VIR optimizer, RV32 output
backend and experimental SH4 codegen*. It is distinct from the existing
smaller SON5H-derived `sh4cc.edl` compatibility compiler.

## How to use the single EDL

Toybox SHL1 arguments (the file path is resolved through the Toybox host):

    sh4cc-vir source.c out-rv32.elf             # RV32 little-endian
    sh4cc-vir -O0 source.c out-rv32.elf
    sh4cc-vir --sh4-out source.c program.edl    # SH4BE / optimized VIR
    sh4cc-vir -O0 --sh4-out source.c program.edl
    sh4cc-vir --memory-stats --sh4-out source.c program.edl

The original shecc frontend performs preprocessing, parsing, SSA
construction, SCCP/GVN/LICM/DCE and other optimization passes **inside
the SH4 code running in RuK**. RISC-V or SH4 is selected *only after*
the frontend and optimizer. `-O0` disables the shecc optimizer;
omitting it enables the original shecc optimized path. A `--no-libc`
linking mode is used internally until native standard library support
and SH4 ABI profiling are complete.

The tested EDL can be downloaded from the
[unified GitHub Actions workflow](https://github.com/TheRainbowPhoenix/shecc-superh/actions/workflows/sh4cc-rv32-on-sh4.yml).
It is experimental and should **not yet be installed on physical hardware**.

## Real relocation, not fixed-address emulation

`tools/sh4cc_rv32_native_pack.py` requires GNU SH4
`-Wl,--emit-relocs`, validates every allocated ELF32BE relocation and
converts allocated GNU `SHT_RELA` records to EDL `SHT_REL` records
after GNU ld has resolved the in-image addends. Unsupported relocations,
out-of-range sites, undefined targets and ELF dynamic imports are rejected.

The current unified compiler ELF uses a reference link VMA
`0x8c800000`, which is **not** a required runtime load address. Its
relocation records are applied by RuK's actual EDL loader:

| Item | Verified unified EDL |
| --- | ---: |
| EDL file | 635,640 bytes |
| Linked memory image | 920,408 bytes |
| EDL arena size | 983,040 bytes (`0xF0000`) |
| Static image headroom | 62,632 bytes |
| `R_SH_DIR32` sites | 9,369 |
| `R_SH_REL32` sites | 4 |
| Allocated relocation sections | 6 |

The **same input EDL** compiled the same C to byte-identical RV32 ELF
when loaded at `0x8c800000` and at `0x8c700000`. The exact same EDL
also compiled optimized SH4 EDL at both bases, with host-byte-identical
output. Furthermore, three generated SH4 programs (recursive call,
global array/pointer and initialized global pointer) executed correctly
after loading at a second output-program arena. No relinking or patching
was needed between these tests.

**This does not verify the physical EX-word firmware's EDL loader.** It
must be checked whether firmware uses the same section/relocation rules
and exposes sufficient image arena and separate stack space.

## Bounded heap and stack guard

`tools/sh4cc_rv32_edl_bridge.c` supplies an EDL1/SHL1-compatible file
and memory adapter. It validates ABI magic/version/`api.size`, the
`0xF0000` arena, image end, and a **separate native stack range**.
The runtime refuses entry when the image leaves under 32 KiB headroom
or the host stack is under 16 KiB; a configured 8 KiB reserve is
sampled whenever the allocator is entered.

The allocator uses a bounded, 380,000-byte 8-byte-aligned static heap,
a 16-byte free-list header with validity marker, validated frees,
coalescing, checked multiplication/size overflow, and controlled OOM
errors. `_sbrk` explicitly rejects requests, avoiding a second
newlib allocator overlapping the same heap. `--memory-stats` prints:

    sh4cc-memory: heap_peak_bytes=N
    sh4cc-memory: heap_alloc_failures=N
    sh4cc-memory: stack_used_sampled_bytes=N
    sh4cc-memory: loaded_image_bytes=N
    sh4cc-memory: image_headroom_bytes=N

The RuK test verifies these numbers, source-output parity and
fail-closed refusal of a **4 KiB** advertised Toybox stack. Stack use is
*sampled*, not continuously hardware-protected: deep recursion without
allocation can bypass sampling. Thus real-device stack-safety
certification, out-of-memory fuzzing and heap fragmentation stress
tests remain future work.

## SH4 VIR machine-code subset that executes correctly

The SH4 compiler selects integer SH4A/no-FPU instructions with 16-bit
big-endian encoding and correct branch delay slots.

- **Integer SSA:** signed/unsigned arithmetic, multiply, 32-iteration
  software signed/unsigned DIV/MOD, short-circuit CFG phi arguments,
  comparisons and native SHAD/SHLD shifts. Constant power-of-two
  unsigned division/modulo use SHLR/AND.
- **Frame layout:** each sized stack allocation/array has aligned,
  non-overlapping storage. R8-R12 are saved callee-preserved base
  registers for 16-slot frame banks, reducing address calculations
  although SSA values still spill.
- **Pointers:** byte, halfword and word load/store, sign/zero extension,
  runtime array indexing, pointer aliases and byte-offset pointer
  arithmetic.
- **Direct calls:** collect reachable functions into one code image,
  pass up to four scalar/pointer arguments in R4-R7, return in R0,
  save/restore PR when required, fix up PC-relative BSR calls, support
  nested calls and recursion. The code-size/BSR range is deliberately
  bounded and unsupported indirect/external calls produce an error.
- **Globals:** sized zero-initialized mutable scalar/array data,
  position-independent `MOVA + PC-relative delta` pointer
  materialization, and actual **startup initialization from the original
  global VIR graph**, including initialized scalar/array and pointers to
  another global. The startup preserves the external Toybox PR before
  transferring into main.

Current generated code uses writable data appended to a loadable
executable section for simplicity. A proper split RX `.text` and RW
`.data`/`.bss` layout is still needed for full ABI and firmware
compatibility. General imports, varargs, indirect calls, more than
four scalar arguments, aggregate returns, C library calls, floating
point, general string literal/RODATA handling and a full liveness-based
SH4 register allocator remain unsupported.

## RuK regression criteria

[Unified full-shecc workflow](https://github.com/TheRainbowPhoenix/shecc-superh/actions/workflows/sh4cc-rv32-on-sh4.yml)
builds the **one** unified EDL, then executes both original shecc RV32
and SH4 paths from exactly that same file:

- RV32: two input programs × O0/O2, **complete ELF byte equality** with
  hosted original shecc, a relocated run, and a deliberately undersized
  stack rejected without writing output (**6 regression records**).
- SH4: 19 input cases × O0/O2, generated EDL byte equality with
  hosted shecc VIR, execution in new RuK instances with exact expected
  result, and a relocated compiler EDL (**39 regression records**).
  Includes arrays/typed pointers, direct/nested/recursive calls,
  global scalars/arrays, initialized globals and initialized pointers.
- Independent generated-program load bases additionally check
  initialized global pointer, global array and factorial code.
- An array-index probe rejects or correctly executes unsupported
  combinations, but cannot hang the simulator indefinitely.

**All 45 logged records passed** in the first unified build, before
adding numerical memory-telemetry assertions. This is correctness
and byte parity under RuK; it is not a physical SH4 cache/pipeline
cycle measurement, an ABI-compliant C99 implementation or a guarantee
of real hardware compatibility.

## Next milestones before physical deployment

1. Validate the **actual firmware** relocations, loader, SHL1 ABI,
   file-write behavior, arena size, stack mapping and EDL call/return
   contract on a spare/test device. Fail closed on unsupported API
   fields and never test writes to valuable user files first.
2. Split RX code from RW global data/BSS, implement proper ELF sections
   and compatible initializers, target-specific ELF/ABI definitions,
   and exact external symbol relocation rules.
3. Add C front-end/string/struct/library coverage and make the full
   resident compiler pass the original **nine SON5H advanced** programs
   and pinned Toybox sources. Keep SON5H as fallback until parity.
4. Add SH4-constrained liveness register allocation, ABI stack args
   and long calls, T-bit effects and delay-slot scheduling; track
   RuK instructions vs GCC -O0/-O1/-O2/-Os and SON5H.
5. Fuzz allocator failures, ensure OOM never corrupts host RAM,
   verify actual stack bounds beyond sampled high-water, and add
   a two-stage self-hosting benchmark under the resource cap.

Related planning:
[`docs/SH4_ONDEVICE_SSA_VIR_PLAN.md`](SH4_ONDEVICE_SSA_VIR_PLAN.md).
