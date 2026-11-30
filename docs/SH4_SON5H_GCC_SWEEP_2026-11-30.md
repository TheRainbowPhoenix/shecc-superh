# SH4CC vs SON5H vs GCC: RuK benchmark sweep (30 November 2026)

**Baseline:** user-supplied SON5H + nine test cases; actual GNU-built on-device
`sh4cc.edl` from commit `a482de26`; SH4A no-FPU GCC 15.2.0; pinned RuK
`64994e99`. Correctness uses every `observed[16]` value and return value,
not merely whether a machine program returns. This is instruction-dispatch
counting in RuK, **not** real SH73050 hardware timing.

## Findings

- **72/72 algorithm executions pass**: SON5H, sh4cc EDL O0/O1/O2, GCC O0/O1/O2/Os each compile the nine advanced sources correctly.
- **Same core algorithm speed:** sh4cc EDL O2 and original SON5H have **identical active-main RuK step counts for all nine**. sh4cc's extra total-execution steps come from the ELF entry and BSS initialization, not different optimizer output.
- **Relative to GCC O2:** median sh4cc O2/GCC O2 **3.86x** main-entry instructions and **3.63x** emitted code bytes, across the nine advanced programs.
- **Against sh4cc O0:** O2 saves **21.91% median active-main instructions**; these gains are from SON5H-derived AST optimizations, greedy hot-local register placement and strength reduction, *not full shecc VIR*.
- **Resident compiler performance:** sh4cc EDL O2 compilation median 317,825 RuK instruction dispatches across nine sources; this includes interpreter/HLE and compiler setup. BSS about 348 KiB; ELF file about 42 KiB. Main compiler payload remains bounded by the Toybox EDL arena.

## Advanced algorithms: active main instructions

| Program | SON5H | sh4cc O0 | sh4cc O1 | sh4cc O2 | GCC O0 | GCC O1 | GCC O2 | GCC Os |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| RC4 | 26302 | 35679 | 30102 | 26302 | 28872 | 7245 | 7231 | 7062 |
| CRC-32 | 2204 | 2910 | 2204 | 2204 | 2530 | 441 | 569 | 645 |
| Division | 2187 | 2341 | 2315 | 2187 | 1166 | 377 | 377 | 379 |
| Matrix | 29552 | 38974 | 33488 | 29552 | 35579 | 5566 | 5596 | 5333 |
| MD5 | 19241 | 22315 | 19849 | 19241 | 23293 | 5747 | 5706 | 6143 |
| PRNG | 57175 | 71642 | 57207 | 57175 | 75804 | 18654 | 16507 | 19758 |
| Quicksort | 101662 | 130187 | 114264 | 101662 | 123382 | 30342 | 32372 | 30481 |
| SHA-256 | 37259 | 40579 | 38507 | 37259 | 38961 | 6510 | 6656 | 6764 |
| Sieve | 9170 | 12185 | 10058 | 9170 | 11198 | 2376 | 2376 | 2373 |

## Unmodified Toybox source bodies

Pinned upstream: `TheRainbowPhoenix/Exword-toybox` commit
`68c235692f02372df48ced50374a12b9a0a958b7`.
Exact source bodies of `src/parser.c` and `src/names.c` are compiled,
not edited; a test-only compatibility prelude supplies macros and types
normally loaded via `#include`, and a harness asserts behavior.

| Toybox source | sh4cc O0 | sh4cc O1 | sh4cc O2 | GCC O0 | GCC O1 | GCC O2 | GCC Os |
|---|---:|---:|---:|---:|---:|---:|---:|
| parser.c | 2963 | 1812 | **1798** | 3037 | 768 | **713** | 814 |
| names.c | 18736 | 14672 | **14672** | 21642 | 4602 | **4202** | 4841 |

sh4cc figures above include EDL startup; GCC starts at `main`. The
original SON5H compiles the parser probe (1,602 main-only steps) but
rejects the **unmodified** `names.c` C99 loop declaration. New sh4cc
accepts both. Tests confirm exact return value and `observed[16]`;
the two probes passed six O0/O1/O2 executions in
[CI #46342937334](https://github.com/TheRainbowPhoenix/shecc-superh/actions/runs/46342937334).

## What these results mean

The on-device `sh4cc.edl` is an effective, compact SON5H-derived
optimizing AST compiler, **not shecc SSA/VIR on-device**.
The separately hosted `src/codegen/sh4/vir.c` is a functional first
SH4 emitter but spills every SSA value and is not yet capable of
compiling the full advanced corpus. The next large gains must come from
real SSA optimizations, memory aliasing/effects, and SH4-aware register
allocation, while retaining the working SON5H path for correctness
and compiler-memory fallback.

**Detailed staged implementation plan:** [`docs/SH4_ONDEVICE_SSA_VIR_PLAN.md`](SH4_ONDEVICE_SSA_VIR_PLAN.md).
**Readable internal backend guide:** [`docs/SON5H_BACKEND_GUIDE.md`](SON5H_BACKEND_GUIDE.md).

Do not compare SON5H flat binary bytes directly with EDL ELF file bytes;
report SH4 instruction bytes separately from container and initialized
data/BSS. RuK `cpu.step()` counts do not model cache, pipelines,
memory bus stalls or DSP execution timing.
