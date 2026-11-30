# SON5H-derived SH4 mini-backend: annotated implementation guide

This guide documents `src/codegen/sh4/son5h_core.c`, the on-device C
compiler now used by `examples/targets/edl/sh4cc_advanced.c`.
It is a readable, source-preserving adaptation of the supplied
`SH4CC-SON5H/sh4cc.c`, **not** the existing shecc SSA/VIR optimizer.
The original user-supplied SON5H source remains a separate baseline.
Its licensing/redistribution terms require review before non-private release.

## Source layout, in execution order

| Area | Main functions / data | Purpose |
| --- | --- | --- |
| Bounded compiler workspace | `SRCMAX`, `NNODE`, `NSYM`, `POOL`, `CODEMAX` and `src[]`, `nodes[]`, `syms[]` | Static arenas, with much smaller `SH4CC_ADVANCED` limits than standalone SON5H |
| Tokenization and preprocessor | `lex_next_token`, `handle_preprocessor_directive`, `skip_conditional_block` | Lexes identifiers/literals/operators and supports a limited object-macro/ifdef implementation; **#include does not yet read files** |
| Types, symbols and AST | `Type`, `Sym`, `Node`, `lookin`, `fold_constant_operation` | Typed AST; `N*` are expressions, `S*` are statements, `Sym.reg` may select R8..R12 |
| Parsing declarations | `parse_local_declaration`, `parse_top_level_declaration` | Functions, locals, aggregate types, globals, static initialization |
| SH4 encoding | `emit_instruction_word`, `emit_register_instruction`, `emit_integer_constant` | Writes 16-bit big-endian opcodes directly without assembler or linker |
| Labels and relaxation | `new_branch_label`, `place_branch_label`, `emit_branch`, `relax_branch_displacements` | Retries function codegen as branches grow from 8-bit to 12-bit and then far-branch form |
| Addressing and expression lowering | `emit_lvalue_address`, `is_simple_operand`, `emit_expression`, `emit_function_call` | Fused loads, direct field accesses, R0/R1 operand ordering, function-call marshaling |
| Control flow and registers | `emit_boolean_branch`, `emit_statement`, `emit_function` | Fused compare-and-branch, loop/switch lowering, up to five hot scalar locals in R8..R12 |
| Runtime support | `emit_division_runtime` | SH4 DIV1-based signed/unsigned software division; currently emitted even when unused |
| Translation unit and EDL entry | `compile`, `setup` plus `sh4cc_advanced.c` | Global layout, relocation fixups, BSS clearing, entry and Toybox's shell API |

## Important representation invariants

- The core's C type model is not a complete C99 type system. The limited
  `Type.kind` values are **TVOID, TCHAR, TSHORT, TINT, TPTR, TARR, TSTRUCT**.
  Floats, bitfields, variadic calls, function pointers, and full preprocessing
  are not supported.
- `Node.op` uses `N*` expression and `S*` statement enums, **not shecc VIR
  opcodes**. A real bridge must preserve evaluation order, signedness,
  aliasing, pointer arithmetic, volatile memory effects and control flow.
- The private SON5H calling convention uses **R4-R7** for the first arguments,
  **R0** for return, and preserves **R8-R14**; **R13** is the frame base and
  **R14** the data base. The Toybox EDL wrapper is an adapter, not evidence
  that these conventions equal a GNU or NTOS ABI.
- `-O0` disables allocating local scalars to R8..R12. `-O1` enables the
  greedy use-count allocator. `-O2` additionally enables arithmetic
  strength reduction and instruction selection. **These are local AST
  optimizers and are not SSA, GVN, DCE or LICM.**
- SH4 has 16-bit instructions, small immediate fields, delayed branches,
  a T condition bit and limited PC-relative displacement. Any general VIR
  emitter must explicitly legalize these constraints before final emission.
- The advanced on-device compiler uses bounded static arrays rather than
  `malloc`. Increasing input/AST limits without measuring peak EDL arena
  consumption may make the resident applet fail to load.

## Reading a function from C to SH4

1. `lex_next_token` and the parser produce a `Node` AST and attach symbols.
2. Reference counts on eligible locals inform `emit_function`'s five-register
   greedy allocator; address-taken locals remain stack-resident.
3. `emit_statement` walks control flow and `emit_expression` lowers typed
   arithmetic. `is_simple_operand` avoids a spill where one operand is
   directly loadable; `emit_boolean_branch` consumes SH4 T immediately.
4. `emit_branch` initially chooses a short encoding. If any branch is too
   far, `relax_branch_displacements` increases its size; the function is
   emitted again until displacements stabilize.
5. `compile` arranges global storage, runtime startup, relocations and
   callable procedures. The wrapper serializes ELF/EDL, HH3 or NTOS PE32.

## Readability changes and compatibility guard

The readable branch version gives internal functions descriptive names
(`emit_expression` rather than `gen`, `emit_instruction_word` rather
than `ins`, `relax_branch_displacements` rather than `fixjumps`, etc.)
and documents the invariants above. External integration names
`setup`, `compile`, `globals`, `code`, `pc` and `data` are kept
stable for the EDL adapter. No optimizer or instruction-encoding logic is
intended to change during this refactor.

The nine advanced `observed[16]` tests run through RuK at all three
optimization levels. A readability-only change should preserve not only
behavior but generated EDL bytes; the benchmark harness supports SHA-256
comparison against a pinned before-refactor baseline.

## Source-licensing caution

The version in this repo is explicitly derived from the user's supplied
SON5H compiler. Confirm the source owner's intended license before merging
into a public distribution; C formatting, renaming and comment improvements
do not eliminate the original attribution or license obligations.
