# sh4cc: SH73050 SH4AL-DSP native C compilation (experimental)

Development branch: `sh4cc`. CPU: SH4AL-DSP, 32-bit integer/no FPU.
The target design separates CPU, endianness, calling convention, file
container and runtime; SH4 **big-endian** is the validated path so far.

## Two different, working SH4 code-generation paths

**On-device Toybox compiler (GCC-built):**
`examples/targets/edl/sh4cc.c` compiles to `sh4cc.edl` through GNU SH4.
When run inside Toybox, this applet reads C source with `shell_api` and
generates native SH4 instructions itself using
`src/codegen/sh4/bootstrap.c`. It does **not** use GNU GCC to compile
the user's C source. Its small, independent parser is **not** shecc VIR.

**Hosted optimized shecc VIR SH4 emitter:**
`src/codegen/sh4/vir.c` is included by `src/main.c` only when
`SH4CC_VIR_EXPERIMENT` is defined. It consumes the *real shecc frontend,
optimized SSA/VIR graph and phi edges* and emits SH4 instructions using
stack-resident SSA values. It is currently a **host development compiler**,
not yet a cross-compiled on-device version of shecc. No native `ARCH=sh4`
bootstrap or SH4 register allocator exists. The regular ARM, ARM64, RV32
and x64 build paths are unaffected.

Both paths share `src/codegen/sh4/encode.h` instruction primitives and
`src/codegen/sh4/formats.c` binary-format serialization.

## Build and use

### Toybox resident compiler

Download `sh4cc-toybox-compiler-edl` from the sh4cc Actions workflow and
install its `sh4cc.edl` into the Toybox command modules. In the terminal:

    sh4cc source.c program.edl
    sh4cc source.c program.hh3
    sh4cc source.c PROGRAM.EXE

For EDL, the command is the lowercase name of the output file. Input must
currently be `int main(void) { ... }`, with up to 16 scalar int locals.
Supported: integer constants, `volatile int` locals, arithmetic `+`, `-`,
`*`, bitwise `&`, `|`, `^`, comparisons, assignment, `if/else`, `while`,
`for` and `return`. Unsupported: arbitrary functions, pointers, arrays,
32-bit division, C preprocessing, C99 library calls and floating point.
Source limit 16 KiB; machine-code limit 1800 16-bit instructions. This is
intended to provide a usable first on-device compiler, not full C.

The generated `.hh3` contains freestanding ELF32BE SuperH code with a
minimal entry; it is *not yet linked against Hollyhock SDK services*.
The `.EXE` is PE32, SH4BE machine `0x01A8`, Windows CE subsystem 9,
with an integer-only entry and **no imports or base relocations**. Header
validation and raw CPU execution pass in RuK; execution via NTOS's full PE
loader and real hardware is **not yet verified**. These formats must not be
mistaken for arbitrary source-level ABI compatibility.

### Hosted optimizing shecc -> SH4 compiler

    make ARCH=x64 USE_QEMU=0 sh4-vir
    out/shecc-sh4-vir --sh4-out --no-libc -o program.edl source.c
    out/shecc-sh4-vir --sh4-out --no-libc -o program.hh3 source.c
    out/shecc-sh4-vir --sh4-out --no-libc -o PROGRAM.EXE source.c

`--sh4-edl` is a legacy alias of `--sh4-out`. The file extension selects
the target container, but this experimental code generator still accepts
only a subset of SSA operations. It has no general-purpose register
allocator; virtual values use stack slots. Some optimized calls are
inlined by shecc; dynamic arbitrary function calls, aggregate addressing,
and multiple translation units remain unsupported. Integer soft division
exists in the VIR backend, independently of the on-device bootstrap.

### Standalone packaging of external SH4 input

`tools/sh4cc_build.py` and `tools/sh4cc_package.py` remain GNU SH4
cross-toolchain build and format-validation helpers. They do not secretly
swap target ABIs or produce the shecc optimizing backend's machine code.

## RuK execution tests and GCC benchmark

`.github/workflows/sh4cc.yml` pins the `RuK` `ewxord` branch and checks:

- execution of EDL and HH3 source-level smoke fixtures;
- execution of raw original SH4 encoded instructions;
- real O0/O2 optimized shecc VIR EDL executions;
- the GCC-built resident sh4cc applet compiling C source into EDL, HH3,
  and EXE, including byte-identical host/on-device output;
- HH3 through RuK's real HH3 loader, NTOS PE's **raw code only** after
  PE32 structure validation, and expected integer return values;
- a benchmark corpus under `benchmarks/sh4cc/` with seven runtime-dependent
  core cases and advanced integer division, array, and inlined-call cases.

The GCC matrix uses the exact same C source and the pinned SH4AL-NOFPU toolchain
at `-O0`, `-O1`, `-O2` and `-Os`. Benchmarks report **ELF .text section
bytes** (not whole image size) and **RuK `cpu.step()` counts** (not wall-clock
time or actual SH4 CPU cycles). GCC binaries run directly from `main`;
sh4cc-produced EDL binaries run via the EDL loader. Unsupported C remains
visible in the machine-readable JSON; a wrong result or runtime exception
fails CI, not a fictitious optimization win.

The initial dynamic seven-core-case VIR O2 baseline was **7.8x** as large
and executed **10.67x** as many RuK instruction steps as GCC O2 (median).
This is a measured reason to prioritize SSA value register allocation,
immediate instruction selection, frame layout, literal pools and branch
relaxation, not a claim of competitive GCC optimization. The CI artifact
`sh4cc-ruk-gcc-benchmark-results` contains the current per-case tables
and the exact ratios from each run.

The RuK `ewxord` host-services emulator currently returns unsupported for
`file_write`. The CI integration supplies a sandboxed Toybox-compatible
write service so the actual resident compiler can run. This test does
**not** prove physical EX-word flash writes or full NTOS PE process loading.

## Remaining milestones

1. Complete the VIR machine-lowering architecture: allocate SH4 registers
   with R0 special constraints, model T-bit/PR/MACH/MACL, handle delay slots,
   long branches and PC-relative literal pools.
2. Move the full shecc optimizing frontend and VIR SH4 backend into a native
   Toybox EDL compiler, retaining working shell file I/O. Measure device RAM
   and code size and test self-hosting.
3. Implement complete ABI profiles (GNU SH, Renesas, Toybox, HH3, NTOS),
   then the little-endian output mode. No ABI should be assumed identical
   just because the programs use the same SH73050 CPU.
4. Complete large arrays/aggregates, dynamic function calls, soft-float and
   eventually SH4AL-DSP intrinsics. Add hardware and full NTOS loader tests.

Reference contracts: Edelweiss sdk/GenerateEDL.cmake and edl.ld.in;
Exword-toybox include/shell_api.h and shell_format.h;
NTOS_SH4 payload linker and elf2ntx.py;
Hollyhock-3 toolchain ghcr.io/classpaddev/hollyhock-3:v2.2.2.
