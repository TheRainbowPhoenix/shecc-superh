# Engineering plan: full shecc SSA/VIR optimizer **inside** sh4cc.edl

Status: **planned, not implemented**. Branch: `sh4cc`.
Target: SH73050 / SH4AL-DSP, 32-bit big-endian, integer/no FPU.
Execution environment: Toybox/Edelweiss EDL, resident arena about 0xF0000 bytes.
This roadmap is based on the actual source paths listed below and the
SON5H/advanced-sh4cc/GCC differential RuK benchmark.

## Today's two distinct backends

| Component | Currently runs on SH4 device? | Reality |
|---|---|---|
| `src/codegen/sh4/son5h_core.c` | **Yes**, GCC-built into `sh4cc.edl` | Typed AST, use-count-based greedy hot-local register allocation, branch relaxation, strength reduction (-O0/O1/O2) |
| `src/optimizer/ir.c` (shecc VIR) | **No** | ~9.5k lines of SSA core and optimizations, malloc/calloc-backed temporary structures |
| `src/optimizer/builder.c` | **No** | Builds and seals SSA; orchestrates SCCP, GVN, LICM and DCE |
| `src/optimizer/lower.c` | **No** | Generic machine lowering, liveness, register claiming/spills, phi copies |
| `src/codegen/sh4/vir.c` | **Host only** | Experimental SH4 emission consuming optimized VIR, stack-spilling virtually every SSA value, incomplete function/array/ABI support |
| `src/frontend/*`, `src/globals.c`, `src/main.c` | **Host only** | shecc C preprocessing, parsing, source bookkeeping and command line |
| `src/codegen/sh4/advanced_pack.c` | **Yes** | Toybox ELF/EDL and experimental freestanding HH3/NTOS images |

**Never label the resident SON5H-derived -O2 path "full shecc VIR".**
The current optimized-on-device parser and host shecc SSA backend are separate.

## Architecture: keep an on-device fallback while introducing real VIR

```text
Toybox read(source.c) -> shared source manager / include resolver
                                  |
                       typed C frontend (initially SON5H)
                                  |
                         AST -> CFG/VIR builder
                                  |
                  vir_ssa_create / vir_ssa_seal_blocks
                                  |
                 normalize / SCCP / GVN / LICM / DCE
                                  |
              SH4 legalize / phi edge lowering / regalloc
                                  |
                  SH4 16-bit code / branch relax
                                  |
                EDL / HH3 / NTOS image writer
```

Keep the old `--engine=legacy` as a fallback and introduce
`--engine=vir` (default only after parity). A host-side shecc frontend
can build VIR today; it is the differential oracle for the new in-device
AST-to-VIR adapter. **Do not** link two full C frontends into a 960-KiB EDL
until the actual code/BSS/heap/stack budgets have been measured.

### Milestone 0: freeze the benchmarks and observational semantics

- Pin the exact RuK revision, SH4 no-FPU GCC toolchain and Toybox commit.
- Baseline SON5H, resident `sh4cc.edl` -O0/-O1/-O2, hosted shecc VIR
  -O0/-O2 and GCC -O0/-O1/-O2/-Os on identical C input and runtime data.
- Compare integer return and every `observed[16]` word; add no-fold
  volatile and alias-sensitive tests. Return code alone is not a good oracle.
- Report **emitted instruction bytes** separately from executable ELF .text
  **load-image bytes** (the advanced EDL .text includes initialized data,
  BSS padding and an extra relocation cell). Report time as RuK CPU steps,
  not SH4 clock cycles. Record BSS, output size and compiler steps.
- Gate every change with the nine advanced programs (27 resident modes),
  both unmodified Toybox `src/parser.c` and `src/names.c` (with a
  temporary prelude for their includes), and existing VIR/GCC regressions.
- Record before-refactor output hashes for the SON5H readability cleanup.

**Exit:** deterministic, reproducible comparisons with no wrong output;
changes to code size or steps never excuse incorrect results.

### Milestone 1: isolate shecc optimizer dependencies and make them portable

1. Introduce `vir_port.h` with allocator, diagnostics and target-independent
   integer definitions. Avoid copying the entire x64 `src/main.c` into EDL.
2. Split `src/optimizer/ir.c` into coherent link units: IR primitives,
   use-def chains/SSA, normalization, SCCP, GVN/CSE, LICM, DCE, verifier.
   Keep native-host behavior bit-for-bit consistent throughout.
3. Replace optimizer-scattered `malloc/calloc/free` with function-scope
   arenas and scratch blocks; release pass scratch after each pass.
   Consider a fixed-capacity fallback only for small test functions.
4. Implement a budget-aware `--stats` route that prints peak live IR nodes,
   optimizer scratch bytes, peak heap, stack, total resident image size and
   compilation RuK steps. Include a deterministic OOM diagnostic.

**Resource gate:** `EDL code + .data + .bss + heap + stack <= 0xF0000`;
set a conservative measured operating target below 850 KiB initially.
Do not infer SH4 memory use from the x64 executable's file size.

### Milestone 2: build *real* VIR from the resident C frontend

- First use existing `src/frontend/*` + `src/optimizer/builder.c` on the
  host to produce reference VIR for the nine advanced cases, with
  `vir_verify` between construction/optimization/lowering.
- Add `src/codegen/sh4/son5h_ast_to_vir.c`: map SON5H types, globals,
  function parameters, arrays, pointer arithmetic, casts, signedness,
  return, if/for/while/do/switch, recursion and calls into VIR blocks.
- Preserve left-to-right sequencing where C requires it, short-circuit
  boolean edges, actual mutable memory effects, alias classes and
  `volatile`. **Do not** treat every AST expression as a pure SSA value.
- Build `vir_ssa_*` block parameters/phi edges and seal the CFG only after
  all predecessors are known. Add an annotated `--dump-vir` debug mode on
  the host; keep resident diagnostics concise.
- Adopt true `#include` loading using Toybox `shell_api.edl.read`, an
  include search path and object/function-like macro expansion. The current
  SON5H preprocessor ignores `#include`, a primary barrier to compiling
  real Toybox translation units without a prelude.

**Exit:** hosted original shecc frontend and resident SON5H frontend build
semantically equivalent verified VIR for arithmetic, arrays, pointers,
switches, calls and all nine advanced cases.

### Milestone 3: complete and optimize the SH4 VIR backend

Current `src/codegen/sh4/vir.c` is useful as a correctness baseline, but
its stack-resident SSA strategy costs too many loads/stores.

1. Add missing address/aggregate/call/global load-store lowering, SH4 byte
   and halfword operations, sign/zero extension, signed/unsigned comparisons,
   shifts, division/modulo and ABI-safe PR/MACH/MACL usage.
2. Legalize 16-bit SH4 encodings, explicit T-bit dependencies, PC-relative
   literal pools, delay-slot safety, branch relaxation and far call stubs.
3. Reuse or adapt `src/optimizer/lower.c` liveness, interval construction
   and phi-copy scheduling. Allocate caller/callee saved registers under
   explicit target profiles; R0 special cases, R4-R7 arguments, R8-R12
   callee-saved locals and R13/R14 frame/data conventions need tests.
4. Preserve existing optimized codegen as a second back end while the new
   selector matures. Remove conservative spill-only code only after
   differential tests pass. Compare ELF/EDL, HH3 and NTOS ABI rules
   independently; image formats do not imply interchangeable calling
   conventions.
5. Add immediate folding, copy propagation after register allocation,
   base+offset load/store folding, strength reduction (especially division
   by invariant/power-of-two values), function inlining budget and safe
   delay-slot filling.

**Exit:** all nine advanced cases pass with real VIR-produced SH4BE code
in RuK; no regression to external code; reduction in median code bytes
and main-entry RuK steps versus the old spill backend.

### Milestone 4: cross-build the optimizer into `sh4cc.edl`

- Compile the full *portable optimizer core*, AST->VIR bridge, legalizer
  and SH4 encoder with the pinned SH4A no-FPU GCC toolchain.
- Provide `ToyboxFileIO`: streaming `edl.read`, `file_size`,
  `resolve_path`, `file_write`, `console_write`; avoid libc FILE*
  handles, unprovided POSIX syscalls, and unbounded file buffering.
- Separate lifetime allocations: read source -> build one function's VIR ->
  run passes -> emit -> reclaim arena. Keep function summaries for global
  symbols and bounded cross-function inlining as a separate memory tier.
- CI runs **the compiler EDL itself** in RuK; for each generated EDL, load
  it in a fresh RuK machine and compare full observable results.
- Compare hosted and on-device VIR results, machine-code bytes and pass
  statistics, testing optimization levels separately. One-file and
  include-driven/multi-file examples require distinct linkability tests.

**Exit:** GCC-built `sh4cc.edl --engine=vir -O2` compiles the nine advanced
examples on RuK, correct `observed[16]`, no emulator exceptions, within
measured EDL memory budget.

### Milestone 5: real Toybox sources and additional C compatibility

Use the **unchanged upstream source** as a pinned test input, and generate
a separate small `main` harness rather than changing its implementation.

- Tier A (already feasible with prelude): `src/parser.c`,
  `src/names.c`; remove the prelude once includes/size_t are supported.
- Tier B: `src/history.c`, then `src/utils_io.c` and their headers.
  These require correct `memcpy/memmove/memset/strlen` lowering or resident
  libc shims, precise signedness and byte operations, and robust typedefs.
- Tier C: applets in `src/utils_text.c`, `src/utils_misc.c`, and eventually
  the command multiplexer. Requires manifests, external imports and
  multiple translation units. Only call the result "unmodified Toybox"
  when the compiled source body is byte-identical to a pinned upstream file.
- Add SH4 target-specific `stddef.h`, `stdint.h`, `limits.h`, `stdbool.h`
  and minimal `string.h` compatibility; then robust include guards and
  diagnostics for unsupported C99 features. Do not silently ignore
  unknown headers, pragmas or function prototypes.

**Exit:** tier A/B code compiles directly with real Toybox includes, passes
upstream host tests and RuK behavior tests, without preprocessor concatenation
or source changes.

### Milestone 6: self-host and evaluate optimization quality

- Use GCC to build initial resident `sh4cc.edl`; compile the portable
  compiler's own source with that EDL; bootstrap stage1 -> stage2, compare
  code/output determinism (allow controlled debug section differences).
- Keep cross-compiled GCC output as an independent correctness oracle;
  bootstrapping itself does **not** prove compiled C semantics correct.
- Report at least three dimensions: emitted code bytes, runtime RuK steps
  (from `main` and full startup), and compile RuK steps/peak resident RAM.
- Track medians *and worst cases* rather than cherry-picking a constant-folded
  loop. Add random signed/unsigned division, pointer aliasing, arrays,
  recursive calls, strings, and BSS initialization cases.
- Use benchmark deltas to determine whether GVN, SCCP, LICM, DCE and
  register allocation actually improve the output; disable harmful passes
  by target and report tests rather than assuming O2 is always fastest.
- End-to-end HH3/NTOS tests must eventually use their full SDK/OS loaders,
  then physical hardware. RuK raw PE-code execution is only a partial ABI
  validation.

## Release acceptance gates

- **Correctness:** no silent miscompiles on nine advanced, Toybox A/B and
  stress/differential tests; full `observed[]`, not just exit code.
- **Performance:** each optimization feature has RuK before/after code size,
  main-entry steps, compiler steps and memory. Initial performance target is
  consistent superiority to the SON5H -O2 legacy path; approach GCC -O2
  cautiously without sacrificing footprint or correctness.
- **Memory:** measured resident memory remains under the EDL arena with
  headroom for Toybox and compiler stack, under both successful and failing
  inputs. No allocation overruns.
- **Deployment:** real on-device `--engine=vir` process, functional
  includes and file I/O; HH3/NTOS explicitly validated for ABI, not only
  container headers.
- **Provenance:** resolve the SON5H-derived source's license/attribution
  before distributing compiled binaries publicly.

## First three engineering tickets

1. **IR portability audit:** inventory all allocations and global state in
   `src/optimizer/ir.c`, `builder.c`, and `lower.c`; extract allocator
   interface, build standalone host optimizer unit tests.
2. **AST/IR correctness bridge:** translate pure scalar arithmetic and
   branch/loop subsets from the SON5H AST into VIR, use hosted shecc VIR as
   oracle, then extend typed memory and calls.
3. **Target backend quality:** replace spill-only `sh4/vir.c` lowering
   with liveness and SH4-constrained allocation; use the pinned RuK test
   matrix to prove exact code correctness, speed and size before making it
   the default resident backend.
