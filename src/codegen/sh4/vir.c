/*
 * Experimental shecc VIR-to-SH4 EDL backend.
 *
 * The stage-0 host compiler supplies fully optimized, verified SSA graphs. This
 * backend assigns SSA values to preserved registers or reusable spill slots
 * using CFG liveness. The supported entry remains int main(void).
 *
 * Unlike the separate sh4cc bootstrap, this path uses shecc's real lexer, C
 * parser, SCCP/GVN/DCE/loop optimizers and verified VIR graph.
 */
#include "bootstrap.c"
#include "formats.c"

#define SH4_VIR_MAX_VALUES 192
#define SH4_VIR_MAX_BLOCKS 128
#define SH4_VIR_MAX_FIXUPS 512
#define SH4_VIR_MAX_FRAME 4096
#define SH4_VIR_MAX_FUNCS 8
#define SH4_VIR_MAX_CALLS 64
#define SH4_VIR_MAX_GLOBAL_FIXUPS 128
#define SH4_VIR_MAX_GLOBAL_BYTES 4096
#define SH4_POOL_VALUES 24
#define SH4_POOL_USES 96
/* MOV.L reaches 510 words past its aligned PC base. Reserve room for
 * the pool and the largest indivisible emitter operation (four argument
 * loads plus a result store, even with a 4096-byte frame).
 */
#define SH4_POOL_SOFT_WORDS 240

/* All code positions fit the existing 1800-word emitter capacity. */
typedef struct {
    int16_t site;
    int16_t target;
    int16_t table_base; /* -1 for BRA, otherwise word index of table */
} sh4_vir_fixup_t;

typedef struct {
    const char *name;
    const vir_function_t *graph;
    const vir_call_signature_t *signature;
    int code_word;
} sh4_vir_function_t;

typedef struct {
    int site;
    const char *callee;
} sh4_vir_callfix_t;

typedef struct {
    int site;
    int byte_offset;
} sh4_vir_globalfix_t;

typedef struct {
    sh4cc_compiler code;
    int value_count;
    int stack_size;
    bool has_division; /* Division lowering clobbers R4-R7. */
    int root_slots[SH4_VIR_MAX_VALUES]; /* Root ID -> sized stack allocation */
    int block_words[SH4_VIR_MAX_BLOCKS];
    bool layout_fallthrough;
    unsigned char switch_kind[SH4_VIR_MAX_BLOCKS]; /* head=1, skipped=2 */
    int switch_selector[SH4_VIR_MAX_BLOCKS];
    sh4_vir_fixup_t fixups[SH4_VIR_MAX_FIXUPS];
    int fixup_count;
    int save_pr;
    int pending_t_block;
    bool pending_t_true;
    const vir_value_t *t_root;
    const vir_value_t *last_emitted_value;
    int last_emitted_word;
    bool t_invert;
    bool t_materialize;
    unsigned char t_skip[SH4_VIR_MAX_VALUES];
    unsigned int saved_regs; /* bit 0..5 = preserved R8..R13 */
    unsigned char fast_value[SH4_VIR_MAX_VALUES]; /* register or zero */
    int spill_slot[SH4_VIR_MAX_VALUES];
    sh4_vir_function_t functions[SH4_VIR_MAX_FUNCS];
    int function_count;
    sh4_vir_callfix_t callfix[SH4_VIR_MAX_CALLS];
    int call_count;
    sh4_vir_globalfix_t globalfix[SH4_VIR_MAX_GLOBAL_FIXUPS];
    int global_count;
    uint32_t pool_values[SH4_POOL_VALUES];
    int pool_sites[SH4_POOL_USES];
    unsigned char pool_indices[SH4_POOL_USES];
    int pool_value_count;
    int pool_use_count;
} sh4_vir_state_t;

static sh4_vir_state_t sh4_vir_state;

static int sh4_vir_supported_type(vir_type_t type)
{
    return type == VIR_TYPE_I1 || type == VIR_TYPE_I8 || type == VIR_TYPE_I16 ||
           type == VIR_TYPE_I32 || type == VIR_TYPE_PTR;
}

static int sh4_vir_add_fixup(sh4_vir_state_t *s, int site, int target)
{
    if (site < 0 || site > 32767 || target < 0 || target >= SH4_VIR_MAX_BLOCKS ||
        s->fixup_count >= SH4_VIR_MAX_FIXUPS) {
        sc_fail(&s->code, "VIR SH4 branch/fixup limit exceeded");
        return -1;
    }
    s->fixups[s->fixup_count].site = site;
    s->fixups[s->fixup_count].table_base = -1;
    s->fixups[s->fixup_count++].target = target;
    return 0;
}

/* R2 is reserved for frame-slot address calculations; r0 and r1 remain live. */
static void sh4_vir_address(sh4_vir_state_t *s, int slot)
{
    sh4cc_compiler *c = &s->code;
    int bytes = slot * 4;

    if (slot < 0 || bytes >= s->stack_size) {
        sc_fail(c, "SH4 VIR stack slot out of range");
        return;
    }
    sc_emit(c, sh4_mov_rr(14, 2));
    while (bytes > 127) {
        sc_emit(c, sh4_add_imm8(2, 127));
        bytes -= 127;
    }
    if (bytes)
        sc_emit(c, sh4_add_imm8(2, bytes));
}

static void sh4_vir_move(sh4cc_compiler *c, int from, int to)
{
    if (from != to)
        sc_emit(c, sh4_mov_rr(from, to));
}

static void sh4_vir_store_reg(sh4_vir_state_t *s, int slot, int reg)
{
    if (slot >= 0 && slot < 16) {
        sc_emit(&s->code, (uint16_t) (0x1e00u | (reg << 4) | slot));
    } else {
        /* R2 is exclusively address scratch; callers use other registers. */
        sh4_vir_address(s, slot);
        sc_emit(&s->code, sh4_movl_store(reg, 2));
    }
}

static void sh4_vir_store_from(sh4_vir_state_t *s, int id, int reg)
{
    if (s->fast_value[id])
        sh4_vir_move(&s->code, reg, s->fast_value[id]);
    else
        sh4_vir_store_reg(s, s->spill_slot[id], reg);
}

static void sh4_vir_store_value(sh4_vir_state_t *s, int id)
{
    sh4_vir_store_from(s, id, 0);
}

/* Signed 8-bit constants can be materialized in one SH4 instruction. */
static bool sh4_vir_inline_constant(const vir_value_t *v)
{
    uint32_t value;

    if (!v || v->opcode != VIR_OP_CONST)
        return false;
    value = (uint32_t) v->constant;
    return value <= 127u || value >= 0xffffff80u;
}

/* Share a forward, aligned pool across values and basic blocks. At a
 * fall-through boundary BRA/NOP skips the data; after a terminating
 * transfer no guard is necessary. Neither form changes T or registers.
 */
static void sh4_vir_flush_pool(sh4_vir_state_t *s, bool fallthrough)
{
    sh4cc_compiler *c = &s->code;
    if (!s->pool_use_count || c->error)
        return;
    int skip = fallthrough ? sc_bra(c, -1) : -1;
    if (c->length & 1)
        sc_emit(c, sh4_nop());
    int pool = c->length;
    for (int i = 0; i < s->pool_value_count; i++) {
        uint32_t value = s->pool_values[i];
        sc_emit(c, (uint16_t) (value >> 16));
        sc_emit(c, (uint16_t) value);
    }
    for (int i = 0; i < s->pool_use_count && !c->error; i++) {
        int site = s->pool_sites[i];
        int target = (pool + 2 * s->pool_indices[i]) * 2;
        int base = (site * 2 + 4) & -4;
        int delta = target - base;
        if (site < 0 || site >= pool || delta < 0 || delta > 1020 ||
            (delta & 3)) {
            sc_fail(c, "SH4 shared literal pool outside MOV.L PC reach");
            break;
        }
        c->words[site] = (uint16_t) (0xd000u | (delta >> 2));
    }
    if (fallthrough && !c->error)
        sc_patch(c, skip, c->length);
    s->pool_use_count = 0;
    s->pool_value_count = 0;
}

static void sh4_vir_pool_boundary(sh4_vir_state_t *s, bool fallthrough)
{
    if (s->pool_use_count &&
        (s->code.length - s->pool_sites[0] >= SH4_POOL_SOFT_WORDS ||
         s->pool_value_count >= SH4_POOL_VALUES - 2 ||
         s->pool_use_count >= SH4_POOL_USES - 2))
        sh4_vir_flush_pool(s, fallthrough);
}

static void sh4_vir_const(sh4_vir_state_t *s, uint32_t value)
{
    sh4cc_compiler *c = &s->code;
    if (value <= 127u || value >= 0xffffff80u) {
        sc_const(c, value);
        return;
    }
    /* Every value/effect begins at a checked boundary. The largest
     * multi-literal operation is reciprocal division (two references).
     */
    if (s->pool_value_count >= SH4_POOL_VALUES ||
        s->pool_use_count >= SH4_POOL_USES) {
        sc_fail(c, "SH4 literal pool capacity exceeded");
        return;
    }
    int index;
    for (index = 0; index < s->pool_value_count; index++)
        if (s->pool_values[index] == value)
            break;
    if (index == s->pool_value_count)
        s->pool_values[s->pool_value_count++] = value;
    int site = sc_emit(c, 0xd000); /* mov.l @(disp8,PC),r0 */
    if (site < 0)
        return;
    s->pool_sites[s->pool_use_count] = site;
    s->pool_indices[s->pool_use_count++] = (unsigned char) index;
}

static void sh4_vir_load_reg(sh4_vir_state_t *s, int slot, int reg)
{
    if (slot >= 0 && slot < 16) {
        sc_emit(&s->code, (uint16_t) (0x50e0u | (reg << 8) | slot));
    } else {
        sh4_vir_address(s, slot);
        sc_emit(&s->code, sh4_movl_load(2, reg));
    }
}

static void sh4_vir_load_to(sh4_vir_state_t *s, const vir_value_t *value,
                            int reg)
{
    if (!value || value->id < 0 || value->id >= s->value_count) {
        sc_fail(&s->code, "invalid VIR SSA operand");
        return;
    }
    if (sh4_vir_inline_constant(value)) {
        sc_emit(&s->code, sh4_mov_imm8(reg, (int) (int32_t) value->constant));
        return;
    }
    if (s->fast_value[value->id]) {
        sh4_vir_move(&s->code, s->fast_value[value->id], reg);
        return;
    }
    sh4_vir_load_reg(s, s->spill_slot[value->id], reg);
}

static void sh4_vir_load(sh4_vir_state_t *s, const vir_value_t *value)
{
    sh4_vir_load_to(s, value, 0);
}

static void sh4_vir_prologue(sh4_vir_state_t *s)
{
    sh4cc_compiler *c = &s->code;
    int size = s->stack_size;

    if (size)
        sc_emit(c, 0x2fe6); /* preserve R14 only with a real frame */
    if (s->save_pr)
        sc_emit(c, 0x4f22);
    for (int reg = 8; reg <= 13; reg++)
        if (s->saved_regs & (1u << (reg - 8)))
            sc_emit(c, (uint16_t) (0x2f06u | (reg << 4)));
    while (size > 0) {
        int part = size > 128 ? 128 : size;
        sc_emit(c, sh4_add_imm8(15, -part));
        size -= part;
    }
    if (s->stack_size)
        sc_emit(c, sh4_mov_rr(15, 14));
}

static void sh4_vir_epilogue(sh4_vir_state_t *s, uint16_t slot)
{
    sh4cc_compiler *c = &s->code;
    int size = s->stack_size;
    if (size)
        sc_emit(c, sh4_mov_rr(14, 15));
    while (size > 0) {
        int part = size > 127 ? 127 : size;
        sc_emit(c, sh4_add_imm8(15, part));
        size -= part;
    }
    for (int reg = 13; reg >= 8; reg--)
        if (s->saved_regs & (1u << (reg - 8))) {
            uint16_t restore = (uint16_t) (0x60f6u | (reg << 8));
            /* With no frame or saved PR, the final pop may fill RTS. */
            if (!s->stack_size && !s->save_pr &&
                !(s->saved_regs & ((1u << (reg - 8)) - 1u)) &&
                slot == sh4_nop())
                slot = restore;
            else
                sc_emit(c, restore);
        }
    if (s->save_pr)
        sc_emit(c, 0x4f26);
    sc_emit(c, sh4_rts());
    sc_emit(c, s->stack_size ? 0x6ef6u : slot);
}

/* Patch one short SH4 conditional branch (BF/BT, PC+4 relative). */
static void sh4_vir_patch8(sh4cc_compiler *c,
                           int site,
                           uint16_t opcode,
                           int target)
{
    int delta = target - site - 2;

    if (site < 0 || site >= c->length || delta < -128 || delta > 127) {
        sc_fail(c, "SH4 conditional branch exceeds 256 byte range");
        return;
    }
    c->words[site] = (uint16_t) (opcode | (delta & 255));
}

/* Software restoring division, 32 iterations, no FPU or runtime helper.
 *
 * Input: R4 = dividend, R5 = divisor. R0/R1 are free for signs. Work: R2 = 33rd
 * remainder bit, R3 = quotient,
 *        R6 = remainder, R7 = iteration count.
 * Result: R0 = quotient or remainder, as requested.
 *
 * The overflow bit from ROTCL is essential when the divisor has its high bit
 * set: a 33-bit remainder may be >= divisor even if its low 32 bits are not.
 * Both INT_MIN's unsigned magnitude and signed remainder rules are handled
 * without negating a signed C int in the host compiler. Division by zero, like
 * C, is not specified by this backend.
 */
static void sh4_vir_divide(sh4cc_compiler *c, vir_opcode_t op)
{
    bool signed_div = op == VIR_OP_SDIV || op == VIR_OP_SREM;
    bool modulo = op == VIR_OP_SREM || op == VIR_OP_UREM;
    int skip_num = -1, skip_den = -1;
    int loop, compare_pass, overflow_pass, skip_sub, sub_at, end_at;
    int return_positive = -1;

    if (signed_div) {
        sc_emit(c, sh4_mov_imm8(0, 0)); /* R0: dividend negative flag */
        sc_emit(c, 0x4411);             /* cmp/pz R4 */
        skip_num = sc_emit(c, 0x8900);  /* bt positive */
        sc_emit(c, sh4_mov_imm8(0, 1));
        sc_emit(c, 0x644b); /* neg R4,R4 */
        sh4_vir_patch8(c, skip_num, 0x8900, c->length);

        sc_emit(c, sh4_mov_imm8(1, 0)); /* R1: divisor negative flag */
        sc_emit(c, 0x4511);             /* cmp/pz R5 */
        skip_den = sc_emit(c, 0x8900);
        sc_emit(c, sh4_mov_imm8(1, 1));
        sc_emit(c, 0x655b); /* neg R5,R5 */
        sh4_vir_patch8(c, skip_den, 0x8900, c->length);
    }
    sc_emit(c, sh4_mov_imm8(3, 0));  /* unsigned quotient */
    sc_emit(c, sh4_mov_imm8(6, 0));  /* unsigned remainder */
    sc_emit(c, sh4_mov_imm8(7, 32)); /* bit count */

    loop = c->length;
    sc_emit(c, 0x4400); /* shll R4: dividend's next top bit enters T */
    sc_emit(c, 0x4624); /* rotcl R6: rem=(rem<<1)|T; T=overflow */
    sc_emit(c, 0x0229); /* movt R2: overflow of 33-bit remainder */
    sc_emit(c, 0x4300); /* shll R3: prepare next quotient bit */
    sc_emit(c, 0x3652); /* cmp/hs R5,R6: unsigned remainder >= divisor */
    compare_pass = sc_emit(c, 0x8900);  /* bt subtract */
    sc_emit(c, 0x2228);                 /* tst R2,R2 */
    overflow_pass = sc_emit(c, 0x8b00); /* bf subtract if 33rd bit */
    skip_sub = sc_bra(c, -1);
    sub_at = c->length;
    sc_emit(c, 0x3658); /* sub R5,R6 */
    sc_emit(c, 0x7301); /* add #1,R3 */
    end_at = c->length;
    sh4_vir_patch8(c, compare_pass, 0x8900, sub_at);
    sh4_vir_patch8(c, overflow_pass, 0x8b00, sub_at);
    sc_patch(c, skip_sub, end_at);
    sc_emit(c, 0x4710); /* dt R7: T=1 when zero */
    {
        int branch = sc_emit(c, 0x8b00); /* bf loop while count != 0 */
        sh4_vir_patch8(c, branch, 0x8b00, loop);
    }

    if (signed_div) {
        if (modulo) {
            sc_emit(c, 0x2008); /* tst R0,R0 */
            return_positive = sc_emit(c, 0x8900);
            sc_emit(c, 0x666b); /* neg R6,R6 */
        } else {
            sc_emit(c, sh4_mov_rr(0, 2));
            sc_emit(c, 0x221a); /* xor R1,R2 */
            sc_emit(c, 0x2228); /* tst R2,R2 */
            return_positive = sc_emit(c, 0x8900);
            sc_emit(c, 0x633b); /* neg R3,R3 */
        }
        sh4_vir_patch8(c, return_positive, 0x8900, c->length);
    }
    sc_emit(c, sh4_mov_rr(modulo ? 6 : 3, 0));
}

/* Select single-word SH4 immediate forms instead of a spilled second input. No
 * T-bit state crosses operations: every comparison consumes its result
 * immediately with MOVT and stores the boolean SSA value.
 */
static bool sh4_vir_binary_immediate(sh4_vir_state_t *s, const vir_value_t *v)
{
    sh4cc_compiler *c = &s->code;
    uint32_t u;
    int64_t signed_value, delta;

    if (!v->op1 || v->op1->opcode != VIR_OP_CONST)
        return false;
    u = (uint32_t) v->op1->constant;
    signed_value = (int32_t) u;

    /* Signed division truncates toward zero. Use unsigned divisor
     * magnitude (including INT_MIN) and restore the quotient sign.
     */
    uint32_t magnitude = signed_value < 0 ? 0u - u : u;
    if ((v->opcode == VIR_OP_SDIV || v->opcode == VIR_OP_SREM) && magnitude &&
        !(magnitude & (magnitude - 1))) {
        int bits = 0;
        for (uint32_t x = magnitude; x > 1; x >>= 1)
            bits++;
        if (magnitude == 1) {
            if (v->opcode == VIR_OP_SDIV) {
                sh4_vir_load(s, v->op0);
                if (signed_value < 0)
                    sc_emit(c, 0x600b); /* neg r0,r0 */
            } else {
                sc_emit(c, sh4_mov_imm8(0, 0));
            }
            return true;
        }
        sh4_vir_load(s, v->op0);
        if (v->opcode == VIR_OP_SREM)
            sc_emit(c, sh4_mov_rr(0, 3)); /* save original dividend */
        if (magnitude <= 128u) {
            sc_emit(c, 0x4011);                   /* cmp/pz r0 */
            int nonnegative = sc_emit(c, 0x8900); /* bt no-bias */
            sc_emit(c, sh4_add_imm8(0, (int) magnitude - 1));
            sh4_vir_patch8(c, nonnegative, 0x8900, c->length);
        } else {
            /* Bias = sign mask logically shifted right by 32-bits. */
            sc_emit(c, sh4_mov_rr(0, 2));
            sc_emit(c, sh4_mov_imm8(1, -31));
            sc_emit(c, 0x421c); /* shad r1,r2 */
            sc_emit(c, sh4_mov_imm8(1, bits - 32));
            sc_emit(c, 0x421d); /* shld r1,r2 */
            sc_emit(c, sh4_add_rr(2, 0));
        }
        sc_emit(c, sh4_mov_imm8(1, -bits));
        sc_emit(c, 0x401c); /* shad r1,r0 */
        if (v->opcode == VIR_OP_SREM) {
            sc_emit(c, sh4_mov_imm8(1, bits));
            sc_emit(c, 0x401c);          /* quotient << bits */
            sc_emit(c, 0x600b);          /* neg r0,r0 */
            sc_emit(c, sh4_add_rr(3, 0)); /* x - q*|d| */
        } else if (signed_value < 0) {
            sc_emit(c, 0x600b); /* negative divisor */
        }
        return true;
    }

    /* Power-of-two unsigned division and remainder are native SH4 shifts and a
     * single AND immediate, not a 32-iteration software divider. Invariant
     * small powers of two are common in array/index arithmetic.
     */
    if (u && !(u & (u - 1)) && v->opcode == VIR_OP_UDIV) {
        int shift = 0;
        for (uint32_t x = u; x > 1; x >>= 1)
            shift++;
        sh4_vir_load(s, v->op0);
        if (shift >= 16) {
            sc_emit(c, 0x4029); /* shlr16 r0 */
            shift -= 16;
        }
        if (shift >= 8) {
            sc_emit(c, 0x4019); /* shlr8 r0 */
            shift -= 8;
        }
        while (shift >= 2) {
            sc_emit(c, 0x4009); /* shlr2 r0 */
            shift -= 2;
        }
        if (shift)
            sc_emit(c, 0x4001); /* shlr r0 */
        return true;
    }
    if (u && !(u & (u - 1)) && v->opcode == VIR_OP_UREM) {
        sh4_vir_load(s, v->op0);
        if (u <= 256u) {
            sc_emit(c, (uint16_t) (0xc900u | (u - 1))); /* and #mask,r0 */
        } else {
            int bits = 0;
            for (uint32_t x = u; x > 1; x >>= 1)
                bits++;
            sc_emit(c, sh4_mov_imm8(1, 32 - bits));
            sc_emit(c, 0x401d); /* shld r1,r0: discard high bits */
            sc_emit(c, sh4_mov_imm8(1, bits - 32));
            sc_emit(c, 0x401d); /* shld r1,r0: restore low bits */
        }
        return true;
    }

    /* For non-powers of two, floor(2^32 / d) equals UINT32_MAX / d.
     * The high product underestimates the quotient by at most one;
     * a remainder comparison corrects it. All temporaries are
     * caller-clobbered; MACH/MACL and T are dead across VIR values.
     * No 64-bit host division or runtime helper is needed.
     */
    if (v->opcode == VIR_OP_SDIV || v->opcode == VIR_OP_SREM ||
        v->opcode == VIR_OP_UDIV || v->opcode == VIR_OP_UREM) {
        bool is_signed = v->opcode == VIR_OP_SDIV || v->opcode == VIR_OP_SREM;
        bool is_rem = v->opcode == VIR_OP_SREM || v->opcode == VIR_OP_UREM;
        uint32_t divisor = is_signed ? magnitude : u;
        if (divisor <= 1 || !(divisor & (divisor - 1)))
            return false;
        sh4_vir_load(s, v->op0);
        if (is_signed) {
            sc_emit(c, sh4_mov_rr(0, 5)); /* save dividend sign */
            sc_emit(c, 0x4011);           /* cmp/pz r0 */
            int positive = sc_emit(c, 0x8900);
            sc_emit(c, 0x600b); /* magnitude, including INT_MIN */
            sh4_vir_patch8(c, positive, 0x8900, c->length);
        }
        sc_emit(c, sh4_mov_rr(0, 4)); /* numerator magnitude */
        sh4_vir_const(s, 0xffffffffu / divisor);
        sc_emit(c, 0x3405); /* dmulu.l r0,r4 */
        sc_emit(c, 0x030a); /* sts mach,r3: approximate quotient */
        sh4_vir_const(s, divisor);
        sc_emit(c, 0x0307); /* mul.l r0,r3 */
        sc_emit(c, 0x021a); /* sts macl,r2 */
        sc_emit(c, 0x3428); /* sub r2,r4: approximate remainder */
        sc_emit(c, 0x3402); /* cmp/hs r0,r4 */
        int corrected = sc_emit(c, 0x8b00); /* bf already correct */
        if (is_rem)
            sc_emit(c, 0x3408); /* sub r0,r4 */
        else
            sc_emit(c, sh4_add_imm8(3, 1));
        sh4_vir_patch8(c, corrected, 0x8b00, c->length);
        sc_emit(c, sh4_mov_rr(is_rem ? 4 : 3, 0));
        if (is_signed) {
            sc_emit(c, 0x4511); /* cmp/pz r5 */
            uint16_t skip_op = !is_rem && signed_value < 0 ? 0x8b00 : 0x8900;
            int same_sign = sc_emit(c, skip_op);
            sc_emit(c, 0x600b);
            sh4_vir_patch8(c, same_sign, skip_op, c->length);
        }
        return true;
    }
    if (v->opcode == VIR_OP_ADD || v->opcode == VIR_OP_SUB) {
        delta = v->opcode == VIR_OP_ADD ? signed_value : -signed_value;
        if (delta < -128 || delta > 127)
            return false;
        sh4_vir_load(s, v->op0);
        sc_emit(c, sh4_add_imm8(0, (int) delta));
        return true;
    }
    if (u > 255u)
        return false;
    if (v->opcode == VIR_OP_BITAND || v->opcode == VIR_OP_BITOR ||
        v->opcode == VIR_OP_BITXOR) {
        uint16_t opcode = v->opcode == VIR_OP_BITAND  ? 0xc900u
                          : v->opcode == VIR_OP_BITOR ? 0xcb00u
                                                      : 0xca00u;
        sh4_vir_load(s, v->op0);
        sc_emit(c, (uint16_t) (opcode | u));
        return true;
    }
    return false;
}

/* Produce a position-independent address into the image's global/constant
 * region. SH4 MOVA gives the 4-byte-aligned PC base; a relative displacement
 * patched after code generation reaches both globals and read-only literals. No
 * absolute pointer relocation is needed in the generated Toybox module.
 */
static void sh4_vir_image_address(sh4_vir_state_t *s, int byte_offset)
{
    sh4cc_compiler *c = &s->code;
    if (byte_offset < 0 || s->global_count >= SH4_VIR_MAX_GLOBAL_FIXUPS) {
        sc_fail(c, "SH4 image address fixup capacity exceeded");
        return;
    }
    int site = sc_emit(c, 0xc700); /* mova @(0,PC),r0 */
    sc_emit(c, sh4_mov_rr(0, 1));
    sc_emit(c, sh4_mov_imm8(0, 0));
    for (int i = 0; i < 4; i++) {
        sc_emit(c, 0x4018); /* shll8 r0 */
        sc_emit(c, 0xcb00); /* or #byte,r0; patch after all functions */
    }
    sc_emit(c, sh4_add_rr(1, 0));
    s->globalfix[s->global_count].site = site;
    s->globalfix[s->global_count++].byte_offset = byte_offset;
}

static bool sh4_vir_is_compare(const vir_value_t *v)
{
    return v && (v->opcode == VIR_OP_EQ || v->opcode == VIR_OP_SLT ||
                 v->opcode == VIR_OP_ULT);
}

/* Only explicitly T-neutral emitter operations may appear between a
 * comparison and its consumer. Unknown operations, shifts, division,
 * other comparisons and calls are barriers, even if a particular
 * immediate form happens not to modify T.
 */
static bool sh4_vir_preserves_t(const vir_value_t *v)
{
    if (v->is_block_param || v->opcode == VIR_OP_PARAM ||
        v->opcode == VIR_OP_LOAD || v->opcode == VIR_OP_CALL)
        return true;
    switch (v->opcode) {
    case VIR_OP_CONST:
    case VIR_OP_GLOBAL_ADDR:
    case VIR_OP_RODATA_ADDR:
    case VIR_OP_STACK_ADDR:
    case VIR_OP_NEG:
    case VIR_OP_BITNOT:
    case VIR_OP_ZEXT:
    case VIR_OP_SEXT:
    case VIR_OP_TRUNC:
    case VIR_OP_PTRTOINT:
    case VIR_OP_INTTOPTR:
    case VIR_OP_ADD:
    case VIR_OP_SUB:
    case VIR_OP_MUL:
    case VIR_OP_BITAND:
    case VIR_OP_BITOR:
    case VIR_OP_BITXOR:
    case VIR_OP_PTRADD:
        return true;
    default:
        return false;
    }
}

static bool sh4_vir_boolean(const vir_value_t *v)
{
    return v && (v->type == VIR_TYPE_I1 || sh4_vir_is_compare(v));
}

/* Identify a branch-only chain of boolean inversions/extensions. Keep
 * the original comparison at its SSA definition, so its operands do
 * not need artificially extended register lifetimes. If the root
 * comparison also has data users, materialize it with MOVT as well.
 */
static void sh4_vir_prepare_t(sh4_vir_state_t *s, const vir_block_t *b)
{
    const vir_value_t *v = b->branch_condition;
    unsigned char skipped[SH4_VIR_MAX_VALUES] = {0};
    bool invert = false;

    s->t_root = NULL;
    memset(s->t_skip, 0, sizeof(s->t_skip));
    if (b->terminator != VIR_TERM_BRANCH || !v || v->block != b)
        return;

    while (v->block == b && v->uses && !v->uses->next) {
        const vir_value_t *input = NULL;
        bool flip = false;
        if (v->opcode == VIR_OP_ZEXT && sh4_vir_boolean(v->op0)) {
            input = v->op0;
        } else if (v->opcode == VIR_OP_EQ || v->opcode == VIR_OP_BITXOR) {
            const vir_value_t *constant = v->op1;
            input = v->op0;
            if (v->op0 && v->op0->opcode == VIR_OP_CONST) {
                constant = v->op0;
                input = v->op1;
            }
            if (!constant || constant->opcode != VIR_OP_CONST ||
                constant->constant > 1 || !sh4_vir_boolean(input) ||
                (v->opcode == VIR_OP_BITXOR && constant->constant != 1))
                input = NULL;
            else
                flip = v->opcode == VIR_OP_BITXOR || constant->constant == 0;
        }
        if (!input || input->block != b || input->order >= v->order ||
            v->id < 0 || v->id >= s->value_count)
            break;
        skipped[v->id] = 1;
        invert ^= flip;
        v = input;
    }

    if (!sh4_vir_is_compare(v) || v->block != b)
        return;
    for (const vir_value_t *later = v->next; later; later = later->next)
        if (!skipped[later->id] && !sh4_vir_preserves_t(later))
            return;
    for (const vir_effect_t *e = b->effects; e; e = e->next)
        if (e->order > v->order && !vir_effect_is_load(e->kind) &&
            !vir_effect_is_store(e->kind))
            return;

    s->t_root = v;
    s->t_invert = invert;
    s->t_materialize = v->uses && v->uses->next;
    memcpy(s->t_skip, skipped, sizeof(skipped));
}

static int sh4_vir_value_reg(sh4_vir_state_t *s, const vir_value_t *v)
{
    return s->fast_value[v->id];
}

/* Emit a comparison directly using allocated registers when possible.
 * Return true if T=1 means the SSA comparison is true. CMP/PZ for x<0
 * intentionally has reversed polarity, avoiding a second comparison.
 */
static bool sh4_vir_emit_compare(sh4_vir_state_t *s, const vir_value_t *v)
{
    sh4cc_compiler *c = &s->code;
    const vir_value_t *lhs = v->op0, *rhs = v->op1;
    int left = sh4_vir_value_reg(s, lhs);
    int right = sh4_vir_value_reg(s, rhs);

    if (v->opcode == VIR_OP_SLT) {
        if (rhs->opcode == VIR_OP_CONST && rhs->constant == 0) {
            if (!left)
                sh4_vir_load(s, lhs);
            sc_emit(c, (uint16_t) (0x4011u | (left << 8))); /* cmp/pz */
            return false;
        }
        if (lhs->opcode == VIR_OP_CONST && lhs->constant == 0) {
            if (!right)
                sh4_vir_load(s, rhs);
            sc_emit(c, (uint16_t) (0x4015u | (right << 8))); /* cmp/pl */
            return true;
        }
    }

    if (v->opcode == VIR_OP_EQ) {
        if (sh4_vir_inline_constant(lhs)) {
            const vir_value_t *tmp = lhs;
            lhs = rhs;
            rhs = tmp;
            left = right;
            right = 0;
        }
        if (sh4_vir_inline_constant(rhs)) {
            if (rhs->constant == 0 && left) {
                sc_emit(c, (uint16_t) (0x2008u | (left << 8) | (left << 4)));
            } else {
                sh4_vir_load(s, lhs);
                sc_emit(c, (uint16_t) (0x8800u | (rhs->constant & 255u)));
            }
            return true;
        }
    }

    if (!left && !right) {
        sh4_vir_load(s, lhs);
        sc_emit(c, sh4_mov_rr(0, 1));
        sh4_vir_load(s, rhs);
        left = 1;
    } else if (!left) {
        sh4_vir_load(s, lhs);
    } else if (!right) {
        sh4_vir_load(s, rhs);
    }

    /* CMP/EQ is symmetric. CMP/GT and CMP/HI test Rn > Rm. */
    uint16_t opcode = v->opcode == VIR_OP_EQ    ? 0x3000u
                      : v->opcode == VIR_OP_SLT ? 0x3007u
                                                : 0x3006u;
    sc_emit(c, (uint16_t) (opcode | (right << 8) | (left << 4)));
    return true;
}

static void sh4_vir_compare_value(sh4_vir_state_t *s, const vir_value_t *v)
{
    bool branch_root = s->t_root == v;
    bool t_true;
    /* Fuse a countdown's final ADD #-1 and zero test into DT.
     * Only the immediately preceding emitted SSA definition qualifies;
     * no intervening code, pool data, labels or T consumer is moved.
     */
    const vir_value_t *dec = s->last_emitted_value;
    if (branch_root && v->opcode == VIR_OP_EQ && dec &&
        (dec == v->op0 || dec == v->op1) &&
        (dec->opcode == VIR_OP_SUB || dec->opcode == VIR_OP_ADD) &&
        dec->op1 && dec->op1->opcode == VIR_OP_CONST &&
        (uint32_t) dec->op1->constant ==
            (dec->opcode == VIR_OP_SUB ? 1u : 0xffffffffu) &&
        (dec == v->op0 ? v->op1 : v->op0)->opcode == VIR_OP_CONST &&
        (dec == v->op0 ? v->op1 : v->op0)->constant == 0 &&
        s->fast_value[dec->id] && s->last_emitted_word == s->code.length - 1 &&
        s->code.words[s->last_emitted_word] ==
            sh4_add_imm8(s->fast_value[dec->id], -1)) {
        s->code.words[s->last_emitted_word] =
            (uint16_t) (0x4010u | (s->fast_value[dec->id] << 8));
        t_true = true;
    } else {
        t_true = sh4_vir_emit_compare(s, v);
    }
    if (branch_root) {
        s->pending_t_block = v->block->id;
        s->pending_t_true = t_true != s->t_invert;
    }
    if (!branch_root || s->t_materialize) {
        int reg = t_true ? s->fast_value[v->id] : 0;
        sc_emit(&s->code, (uint16_t) (0x0029u | (reg << 8)));
        if (!t_true)
            sc_emit(&s->code, 0xca01); /* xor #1,r0; T unchanged */
        if (!reg)
            sh4_vir_store_value(s, v->id);
    }
}

/* Materialize SSA integer values and spill at each definition. */
static void sh4_vir_value(sh4_vir_state_t *s, const vir_value_t *v)
{
    sh4cc_compiler *c = &s->code;
    if (!v || c->error)
        return;
    if (v->id < 0 || v->id >= s->value_count ||
        !sh4_vir_supported_type(v->type)) {
        sc_fail(c, "unsupported VIR integer width or value id");
        return;
    }

    if (v->is_block_param || v->opcode == VIR_OP_PARAM ||
        v->opcode == VIR_OP_LOAD || v->opcode == VIR_OP_CALL)
        return;
    if (sh4_vir_inline_constant(v))
        return;
    if (s->t_skip[v->id])
        return;
    if (sh4_vir_is_compare(v)) {
        sh4_vir_compare_value(s, v);
        return;
    }

    /* Direct destination for immediate addition and unary register forms.
     * Closed liveness intervals forbid overwriting a distinct live operand.
     */
    int dest = s->fast_value[v->id];
    if (dest && (v->opcode == VIR_OP_ADD || v->opcode == VIR_OP_SUB ||
                 v->opcode == VIR_OP_PTRADD) &&
        v->op1->opcode == VIR_OP_CONST) {
        int64_t delta = (int32_t) (uint32_t) v->op1->constant;
        if (v->opcode == VIR_OP_SUB)
            delta = -delta;
        if (delta >= -128 && delta <= 127) {
            sh4_vir_load_to(s, v->op0, dest);
            if (delta)
                sc_emit(c, sh4_add_imm8(dest, (int) delta));
            return;
        }
    }
    if (dest && (v->opcode == VIR_OP_NEG || v->opcode == VIR_OP_BITNOT ||
                 v->opcode == VIR_OP_PTRTOINT || v->opcode == VIR_OP_INTTOPTR)) {
        int source = s->fast_value[v->op0->id];
        if (!source) {
            sh4_vir_load_to(s, v->op0, dest);
            source = dest;
        }
        if (v->opcode == VIR_OP_NEG || v->opcode == VIR_OP_BITNOT)
            sc_emit(c, (uint16_t) ((v->opcode == VIR_OP_NEG ? 0x600bu : 0x6007u) |
                                  (dest << 8) | (source << 4)));
        else
            sh4_vir_move(c, source, dest);
        return;
    }

    if (dest && (v->opcode == VIR_OP_SEXT || v->opcode == VIR_OP_ZEXT ||
                 v->opcode == VIR_OP_TRUNC)) {
        vir_type_t narrow = v->opcode == VIR_OP_TRUNC ? v->type : v->op0->type;
        int bits = vir_integer_type_width(narrow);
        if (bits == 8 || bits == 16 || bits == 32 || bits == 0) {
            int source = s->fast_value[v->op0->id];
            if (!source) {
                sh4_vir_load_to(s, v->op0, dest);
                source = dest;
            }
            if (bits == 8 || bits == 16) {
                uint16_t op = v->opcode == VIR_OP_SEXT ? 0x600eu : 0x600cu;
                sc_emit(c, (uint16_t) (op | (bits == 16) |
                                      (dest << 8) | (source << 4)));
            } else {
                sh4_vir_move(c, source, dest);
            }
            return;
        }
    }

    switch (v->opcode) {
    case VIR_OP_CONST:
        sh4_vir_const(s, (uint32_t) v->constant);
        break;
    case VIR_OP_GLOBAL_ADDR: {
        if (!v->addr || v->addr->kind != VIR_ADDRESS_GLOBAL || !v->addr->name ||
            s->global_count >= SH4_VIR_MAX_GLOBAL_FIXUPS) {
            sc_fail(c, "SH4 global address lacks metadata or fixup capacity");
            return;
        }
        int offset = vir_frontend_global_offset(v->addr->name, NULL);
        if (offset < 0 || (unsigned) offset + v->addr->size > c->global_bytes) {
            sc_fail(c, "SH4 global address outside allocated image");
            return;
        }

        sh4_vir_image_address(s, offset);
        break;
    }
    case VIR_OP_RODATA_ADDR:
        /* VIR_RODATA_ADDR.constant is a byte offset into the original
         * frontend-owned elf_rodata pool, not a pointer in the host.
         */
        if (v->constant >= c->rodata_bytes) {
            sc_fail(c, "SH4 string/constant-table offset is out of range");
            return;
        }
        sh4_vir_image_address(
            s, (int) (c->global_bytes + (unsigned int) v->constant));
        break;
    case VIR_OP_STACK_ADDR:
        if (!v->addr || v->addr->kind != VIR_ADDRESS_STACK ||
            v->addr->slot >= SH4_VIR_MAX_VALUES) {
            sc_fail(c, "invalid stack address root");
            return;
        }
        int slot = (int) v->addr->slot;
        if (slot < 0 || slot >= SH4_VIR_MAX_VALUES || s->root_slots[slot] < 0) {
            sc_fail(c, "missing allocated SH4 stack object");
            return;
        }
        sh4_vir_address(s, s->root_slots[slot]);
        sc_emit(c, sh4_mov_rr(2, 0));
        break;
    case VIR_OP_NEG:
    case VIR_OP_BITNOT:
    case VIR_OP_ZEXT:
    case VIR_OP_SEXT:
    case VIR_OP_TRUNC:
    case VIR_OP_PTRTOINT:
    case VIR_OP_INTTOPTR:
        sh4_vir_load(s, v->op0);
        if (v->opcode == VIR_OP_NEG)
            sc_emit(c, 0x600b);
        else if (v->opcode == VIR_OP_BITNOT)
            sc_emit(c, 0x6007);
        else if (v->opcode == VIR_OP_SEXT) {
            int bits = vir_integer_type_width(v->op0->type);

            if (bits == 8)
                sc_emit(c, 0x600e); /* exts.b r0,r0 */
            else if (bits == 16)
                sc_emit(c, 0x600f); /* exts.w r0,r0 */
            else if (bits != 32 && bits != 0)
                sc_fail(c, "unsupported VIR sign extension");
        } else if (v->opcode == VIR_OP_ZEXT || v->opcode == VIR_OP_TRUNC) {
            vir_type_t narrow =
                v->opcode == VIR_OP_ZEXT ? v->op0->type : v->type;

            if (narrow == VIR_TYPE_I1)
                sc_emit(c, 0xc901); /* and #1,r0 */
            else if (narrow == VIR_TYPE_I8)
                sc_emit(c, 0x600c); /* extu.b r0,r0 */
            else if (narrow == VIR_TYPE_I16)
                sc_emit(c, 0x600d); /* extu.w r0,r0 */
        }
        break;
    case VIR_OP_ADD:
    case VIR_OP_SUB:
    case VIR_OP_MUL:
    case VIR_OP_SDIV:
    case VIR_OP_UDIV:
    case VIR_OP_SREM:
    case VIR_OP_UREM:
    case VIR_OP_BITAND:
    case VIR_OP_BITOR:
    case VIR_OP_BITXOR:
    case VIR_OP_SHL:
    case VIR_OP_ASHR:
    case VIR_OP_LSHR:
    case VIR_OP_PTRADD:
        if (sh4_vir_binary_immediate(s, v))
            break;
        if (v->opcode == VIR_OP_SDIV || v->opcode == VIR_OP_UDIV ||
            v->opcode == VIR_OP_SREM || v->opcode == VIR_OP_UREM) {
            sh4_vir_load_to(s, v->op0, 4);
            sh4_vir_load_to(s, v->op1, 5);
            sh4_vir_divide(c, v->opcode);
            break;
        }

        /* SH4 integer ALU instructions operate on arbitrary GPRs. The
         * closed interference intervals guarantee that an allocated
         * result cannot clobber either live input; spills use R0/R1.
         */
        {
            int lhs = s->fast_value[v->op0->id];
            int rhs = s->fast_value[v->op1->id];
            int result = dest;
            if (v->opcode == VIR_OP_MUL) {
                if (!lhs) {
                    sh4_vir_load_to(s, v->op0, 0);
                    lhs = 0;
                }
                if (!rhs) {
                    sh4_vir_load_to(s, v->op1, 1);
                    rhs = 1;
                }
                /* Low 32 bits are identical for signed/unsigned multiply. */
                sc_emit(c, (uint16_t) (0x0007u | (lhs << 8) | (rhs << 4)));
                sc_emit(c, (uint16_t) (0x001au | (result << 8)));
            } else {
                /* Commutative forms can consume a dying RHS in place.
                 * Never overwrite it with the left input first.
                 */
                const vir_value_t *left = v->op0, *right = v->op1;
                if (result && result == rhs && result != lhs &&
                    (v->opcode == VIR_OP_ADD || v->opcode == VIR_OP_BITAND ||
                     v->opcode == VIR_OP_BITOR || v->opcode == VIR_OP_BITXOR)) {
                    left = v->op1;
                    right = v->op0;
                    rhs = lhs;
                }
                sh4_vir_load_to(s, left, result);
                uint16_t op;
                if (v->opcode == VIR_OP_SHL || v->opcode == VIR_OP_ASHR ||
                    v->opcode == VIR_OP_LSHR) {
                    /* Counts of 1, 2, 8 and 16 have native immediate
                     * logical shifts. Other counts use SHAD/SHLD.
                     */
                    uint32_t count = v->op1->opcode == VIR_OP_CONST ?
                                     (uint32_t) v->op1->constant : 32u;
                    uint16_t fixed = 0;
                    if (v->opcode == VIR_OP_ASHR && count == 1)
                        fixed = 0x4021u;
                    else if (v->opcode != VIR_OP_ASHR) {
                        bool right = v->opcode == VIR_OP_LSHR;
                        if (count == 1) fixed = 0x4000u;
                        if (count == 2) fixed = 0x4008u;
                        if (count == 8) fixed = 0x4018u;
                        if (count == 16) fixed = 0x4028u;
                        if (fixed && right) fixed |= 1u;
                    }
                    if (fixed) {
                        sc_emit(c, (uint16_t) (fixed | (result << 8)));
                    } else if (count != 0) {
                        if (v->opcode == VIR_OP_SHL) {
                            if (!rhs) {
                                sh4_vir_load_to(s, v->op1, 1);
                                rhs = 1;
                            }
                        } else {
                            if (count <= 31u)
                                sc_emit(c, sh4_mov_imm8(1, -(int) count));
                            else if (rhs)
                                sc_emit(c, (uint16_t) (0x610bu | (rhs << 4)));
                            else {
                                sh4_vir_load_to(s, v->op1, 1);
                                sc_emit(c, 0x611b); /* neg r1,r1 */
                            }
                            rhs = 1;
                        }
                        op = v->opcode == VIR_OP_ASHR ? 0x400cu : 0x400du;
                        sc_emit(c, (uint16_t) (op | (result << 8) | (rhs << 4)));
                    }
                } else {
                    if (!rhs) {
                        sh4_vir_load_to(s, right, 1);
                        rhs = 1;
                    }
                    switch (v->opcode) {
                    case VIR_OP_SUB: op = 0x3008u; break;
                    case VIR_OP_BITAND: op = 0x2009u; break;
                    case VIR_OP_BITOR: op = 0x200bu; break;
                    case VIR_OP_BITXOR: op = 0x200au; break;
                    default: op = 0x300cu; break; /* ADD/PTRADD */
                    }
                    sc_emit(c, (uint16_t) (op | (result << 8) | (rhs << 4)));
                }
            }
            if (dest)
                return;
        }
        break;
    default:
        sc_fail(c, "VIR operation not implemented for SH4");
        return;
    }
    sh4_vir_store_value(s, v->id);
}

/* Move only the last instruction of a known straight-line emission.
 * The branch reads neither its GPR inputs nor outputs. PC-relative
 * loads, T writers, PR/SP operations and arbitrary memory are excluded.
 * A private frame store is safe only on the already-selected phi edge.
 * Replacing the candidate in place leaves all earlier labels/fixups
 * intact; the caller must not provide a candidate across a pool guard.
 */
static uint16_t sh4_vir_take_slot(sh4_vir_state_t *s, int floor,
                                 bool frame_store)
{
    sh4cc_compiler *c = &s->code;
    if (c->error || c->length <= floor)
        return sh4_nop();
    uint16_t w = c->words[c->length - 1];
    bool move = (w & 0xf00fu) == 0x6003u &&
                ((w >> 8) & 15u) < 15u && ((w >> 4) & 15u) < 15u;
    bool immediate = (w & 0xf000u) == 0xe000u &&
                     ((w >> 8) & 15u) < 15u;
    bool spill = frame_store && ((w & 0xff00u) == 0x1e00u ||
                                (w & 0xff0fu) == 0x2202u);
    if (!move && !immediate && !spill)
        return sh4_nop();
    c->length--;
    return w;
}

/* Physical locations 0..15 are registers; 16+ are frame spill slots.
 * Only signed-byte constants are rematerialized. R3 is reserved for
 * breaking a parallel-copy cycle; R0 and R2 handle memory transfers.
 */
#define SH4_COPY_CONST (-1)
#define SH4_COPY_TEMP 3
#define SH4_COPY_STACK 16

static int sh4_vir_location(sh4_vir_state_t *s, const vir_value_t *v)
{
    if (sh4_vir_inline_constant(v))
        return SH4_COPY_CONST;
    if (s->fast_value[v->id])
        return s->fast_value[v->id];
    return SH4_COPY_STACK + s->spill_slot[v->id];
}

static void sh4_vir_copy_location(sh4_vir_state_t *s, int source, int dest,
                                  const vir_value_t *constant)
{
    if (source == dest)
        return;
    if (dest < SH4_COPY_STACK) {
        if (source == SH4_COPY_CONST)
            sh4_vir_load_to(s, constant, dest);
        else if (source < SH4_COPY_STACK)
            sh4_vir_move(&s->code, source, dest);
        else
            sh4_vir_load_reg(s, source - SH4_COPY_STACK, dest);
    } else {
        if (source == SH4_COPY_CONST) {
            sh4_vir_load_to(s, constant, 0);
            source = 0;
        } else if (source >= SH4_COPY_STACK) {
            sh4_vir_load_reg(s, source - SH4_COPY_STACK, 0);
            source = 0;
        }
        sh4_vir_store_reg(s, dest - SH4_COPY_STACK, source);
    }
}

typedef struct {
    int source;
    int dest;
    const vir_value_t *constant;
} sh4_vir_copy_t;

/* Resolve a simultaneous assignment without staging slots. An assignment
 * is ready when its destination is no longer needed as another source.
 * If none is ready, save one destination in R3 and rewrite every reference
 * to its old contents. This breaks a cycle, including mixed register/spill
 * cycles, and guarantees progress before R3 can be reused.
 */
static void sh4_vir_resolve_copies(sh4_vir_state_t *s,
                                   sh4_vir_copy_t *copies, int count)
{
    while (count && !s->code.error) {
        int ready = -1;
        for (int i = 0; i < count; i++) {
            bool needed = false;
            for (int j = 0; j < count; j++)
                if (copies[j].source == copies[i].dest) {
                    needed = true;
                    break;
                }
            if (!needed) {
                ready = i;
                break;
            }
        }
        if (ready >= 0) {
            sh4_vir_copy_location(s, copies[ready].source,
                                  copies[ready].dest, copies[ready].constant);
            copies[ready] = copies[--count];
            continue;
        }

        for (int i = 0; i < count; i++)
            if (copies[i].source == SH4_COPY_TEMP) {
                sc_fail(&s->code, "VIR parallel copy cycle did not progress");
                return;
            }
        int saved = copies[0].dest;
        sh4_vir_copy_location(s, saved, SH4_COPY_TEMP, NULL);
        for (int i = 0; i < count; i++)
            if (copies[i].source == saved)
                copies[i].source = SH4_COPY_TEMP;
    }
}

static void sh4_vir_effect(sh4_vir_state_t *s, const vir_effect_t *effect)
{
    sh4cc_compiler *c = &s->code;

    if (vir_effect_is_load(effect->kind)) {
        if (!effect->result || !effect->address) {
            sc_fail(c, "malformed VIR load effect");
            return;
        }
        int addr = s->fast_value[effect->address->id];
        int dest = s->fast_value[effect->result->id];
        if (!addr)
            sh4_vir_load(s, effect->address);
        switch (effect->result->type) {
        case VIR_TYPE_I1:
        case VIR_TYPE_I8:
            sc_emit(c, (uint16_t) (0x6000u | (dest << 8) | (addr << 4)));
            break;
        case VIR_TYPE_I16:
            sc_emit(c, (uint16_t) (0x6001u | (dest << 8) | (addr << 4)));
            break;
        case VIR_TYPE_I32:
        case VIR_TYPE_PTR:
            sc_emit(c, sh4_movl_load(addr, dest));
            break;
        default:
            sc_fail(c, "unsupported SH4 typed load");
            return;
        }
        if (!dest)
            sh4_vir_store_value(s, effect->result->id);
    } else if (vir_effect_is_store(effect->kind)) {
        if (!effect->address || !effect->stored_value) {
            sc_fail(c, "malformed VIR store effect");
            return;
        }
        int src = s->fast_value[effect->stored_value->id];
        int addr = s->fast_value[effect->address->id];
        if (!src) {
            sh4_vir_load_to(s, effect->stored_value, 1);
            src = 1;
        }
        if (!addr)
            sh4_vir_load(s, effect->address);
        switch (effect->stored_value->type) {
        case VIR_TYPE_I1:
        case VIR_TYPE_I8:
            sc_emit(c, (uint16_t) (0x2000u | (addr << 8) | (src << 4)));
            break;
        case VIR_TYPE_I16:
            sc_emit(c, (uint16_t) (0x2001u | (addr << 8) | (src << 4)));
            break;
        case VIR_TYPE_I32:
        case VIR_TYPE_PTR:
            sc_emit(c, sh4_movl_store(src, addr));
            break;
        default:
            sc_fail(c, "unsupported SH4 typed store");
            return;
        }
    } else if (effect->kind == VIR_EFFECT_CALL) {
        if (!effect->callee || effect->callee_value || effect->arg_count < 0 ||
            effect->arg_count > 4 || s->call_count >= SH4_VIR_MAX_CALLS ||
            (effect->signature && effect->signature->is_variadic)) {
            sc_fail(c, "SH4 needs direct calls with <=4 scalar arguments");
            return;
        }
        sh4_vir_copy_t args[4];
        int count = 0;
        for (int i = 0; i < effect->arg_count; i++) {
            if (!effect->args[i] ||
                !sh4_vir_supported_type(effect->args[i]->type)) {
                sc_fail(c, "unsupported SH4 argument type");
                return;
            }
            int source = sh4_vir_location(s, effect->args[i]);
            if (source != 4 + i) {
                args[count].source = source;
                args[count].dest = 4 + i;
                args[count++].constant = effect->args[i];
            }
        }
        int start = c->length;
        sh4_vir_resolve_copies(s, args, count);
        /* The final actual argument move, if any, can fill the BSR slot.
         * Identity-only arguments must not move a preceding instruction.
         */
        uint16_t slot = sh4_vir_take_slot(s, start, false);
        int site = sc_emit(c, 0xb000); /* bsr callee */
        sc_emit(c, slot);
        s->callfix[s->call_count].site = site;
        s->callfix[s->call_count++].callee = effect->callee;
        if (effect->result)
            sh4_vir_store_value(s, effect->result->id);
    } else {
        sc_fail(c, "unsupported VIR memory effect or indirect SH4 call");
    }
}

static void sh4_vir_edge_copies(sh4_vir_state_t *s, const vir_edge_t *edge)
{
    sh4_vir_copy_t copies[SH4_VIR_MAX_VALUES];
    const vir_value_t *param;
    int count = 0;

    if (!edge || edge->arg_count < 0 ||
        edge->arg_count > SH4_VIR_MAX_VALUES) {
        sc_fail(&s->code, "invalid VIR parallel edge arguments");
        return;
    }
    param = edge->to->params;
    for (int i = 0; i < edge->arg_count; i++) {
        if (!param || !edge->args[i]) {
            sc_fail(&s->code, "VIR edge and block argument count mismatch");
            return;
        }
        const vir_value_t *arg = edge->args[i];
        int source = sh4_vir_location(s, arg);
        int dest = sh4_vir_location(s, param);
        if (dest == SH4_COPY_CONST ||
            (dest < SH4_COPY_STACK && (dest < 4 || dest > 13)) ||
            (source != SH4_COPY_CONST && source < SH4_COPY_STACK &&
             (source < 4 || source > 13))) {
            sc_fail(&s->code, "invalid allocated VIR phi location");
            return;
        }
        if (source != dest) {
            copies[count].source = source;
            copies[count].dest = dest;
            copies[count++].constant = arg;
        }
        param = param->param_next;
    }
    if (param) {
        sc_fail(&s->code, "missing VIR phi arguments");
        return;
    }

    sh4_vir_resolve_copies(s, copies, count);
}

static void sh4_vir_jump(sh4_vir_state_t *s, const vir_edge_t *edge,
                         int floor)
{
    int site;

    if (!edge) {
        sc_fail(&s->code, "missing VIR jump target");
        return;
    }
    int edge_start = s->code.length;
    sh4_vir_edge_copies(s, edge);
    uint16_t slot = sh4_vir_take_slot(s, edge->arg_count ? edge_start : floor,
                                     edge->arg_count != 0);
    site = sc_emit(&s->code, 0xa000); /* bra target */
    sc_emit(&s->code, slot);
    sh4_vir_add_fixup(s, site, edge->to->id);
}

/* Dense equality chains arise from the shared C switch lowering.
 * Recognize only tests of the exact same SSA selector. Intermediate
 * blocks must have one predecessor, no effects or parameters, and no
 * values escaping the test. This also handles equivalent if/else chains.
 */
#define SH4_SWITCH_CASES 32
#define SH4_SWITCH_SPAN 64
typedef struct {
    const vir_value_t *selector;
    const vir_block_t *blocks[SH4_SWITCH_CASES];
    const vir_edge_t *matches[SH4_SWITCH_CASES];
    const vir_edge_t *otherwise;
    int32_t keys[SH4_SWITCH_CASES];
    int32_t low;
    int span;
    int count;
} sh4_vir_switch_t;

static bool sh4_vir_switch_test(const vir_block_t *b,
                               const vir_value_t **selector,
                               int32_t *key,
                               const vir_edge_t **match,
                               const vir_edge_t **miss)
{
    if (b->terminator != VIR_TERM_BRANCH || !b->true_edge ||
        !b->false_edge)
        return false;
    const vir_value_t *v = b->branch_condition;
    bool invert = false;
    while (v && v->block == b) {
        if (v->opcode == VIR_OP_ZEXT && sh4_vir_boolean(v->op0)) {
            v = v->op0;
            continue;
        }
        if (v->opcode != VIR_OP_EQ && v->opcode != VIR_OP_BITXOR)
            return false;
        const vir_value_t *lhs = v->op0, *rhs = v->op1;
        if (!lhs || !rhs)
            return false;
        if (lhs->opcode == VIR_OP_CONST) {
            const vir_value_t *tmp = lhs;
            lhs = rhs;
            rhs = tmp;
        }
        if (rhs->opcode != VIR_OP_CONST || lhs->opcode == VIR_OP_CONST)
            return false;
        if (rhs->constant <= 1 && sh4_vir_boolean(lhs) &&
            (v->opcode == VIR_OP_EQ || rhs->constant == 1)) {
            invert ^= v->opcode == VIR_OP_BITXOR || rhs->constant == 0;
            v = lhs;
            continue;
        }
        if (v->opcode != VIR_OP_EQ || lhs->type != VIR_TYPE_I32)
            return false;
        *selector = lhs;
        *key = (int32_t) (uint32_t) rhs->constant;
        *match = invert ? b->false_edge : b->true_edge;
        *miss = invert ? b->true_edge : b->false_edge;
        return true;
    }
    return false;
}

static bool sh4_vir_switch_pure(const vir_block_t *b,
                                const vir_edge_t *incoming)
{
    if (b->params || b->effects || b->incoming != incoming ||
        incoming->next_incoming || incoming->arg_count)
        return false;
    for (const vir_value_t *v = b->head; v; v = v->next) {
        if (v->opcode != VIR_OP_CONST && v->opcode != VIR_OP_EQ &&
            v->opcode != VIR_OP_ZEXT && v->opcode != VIR_OP_BITXOR)
            return false;
        for (const vir_use_t *u = v->uses; u; u = u->next)
            if (vir_use_block(u) != b || u->kind == VIR_USE_EDGE)
                return false;
    }
    return true;
}

static bool sh4_vir_switch_plan(sh4_vir_state_t *s,
                                const vir_block_t *head,
                                sh4_vir_switch_t *plan,
                                bool planning)
{
    const vir_block_t *b = head;
    const vir_edge_t *previous = NULL;
    int32_t low = 0, high = 0;
    memset(plan, 0, sizeof(*plan));
    while (b && plan->count < SH4_SWITCH_CASES) {
        const vir_value_t *selector;
        const vir_edge_t *match, *miss;
        int32_t key;
        if (b != head &&
            ((planning ? s->switch_kind[b->id] != 0 :
                         s->switch_kind[b->id] != 2) ||
             !sh4_vir_switch_pure(b, previous)))
            break;
        if (!sh4_vir_switch_test(b, &selector, &key, &match, &miss) ||
            (plan->count && selector != plan->selector))
            break;
        /* Duplicate labels or a cycle are not a dense dispatch chain. */
        for (int i = 0; i < plan->count; i++)
            if (plan->keys[i] == key || plan->blocks[i] == b)
                return false;
        int i = plan->count++;
        plan->blocks[i] = b;
        plan->matches[i] = match;
        plan->keys[i] = key;
        plan->selector = selector;
        plan->otherwise = miss;
        if (!i || key < low)
            low = key;
        if (!i || key > high)
            high = key;
        previous = miss;
        b = miss->to;
    }
    int64_t span = (int64_t) high - low + 1;
    if (plan->count < 4 || span > SH4_SWITCH_SPAN ||
        span > 2 * plan->count)
        return false;
    /* No table destination may bypass a skipped test's entry. A normal
     * case target can be the head itself (loop) but not a skipped block.
     */
    for (int i = 1; i < plan->count; i++) {
        if (plan->otherwise->to == plan->blocks[i])
            return false;
        for (int j = 0; j < plan->count; j++)
            if (plan->matches[j]->to == plan->blocks[i])
                return false;
    }
    plan->low = low;
    plan->span = (int) span;
    return true;
}

static void sh4_vir_plan_switches(sh4_vir_state_t *s,
                                  const vir_function_t *graph)
{
    memset(s->switch_kind, 0, sizeof(s->switch_kind));
    for (const vir_block_t *b = graph->blocks; b; b = b->next) {
        sh4_vir_switch_t plan;
        if (s->switch_kind[b->id] ||
            !sh4_vir_switch_plan(s, b, &plan, true))
            continue;
        s->switch_kind[b->id] = 1;
        s->switch_selector[b->id] = plan.selector->id;
        for (int i = 1; i < plan.count; i++)
            s->switch_kind[plan.blocks[i]->id] = 2;
    }
}

static void sh4_vir_patch_table(sh4cc_compiler *c, int site,
                                int base, int target)
{
    int delta = (target - base) * 2;
    if (site < 0 || site >= c->length || delta < -32768 || delta > 32767)
        sc_fail(c, "SH4 switch table offset exceeds signed word reach");
    else
        c->words[site] = (uint16_t) delta;
}

static void sh4_vir_switch_emit(sh4_vir_state_t *s,
                                 const sh4_vir_switch_t *plan)
{
    sh4cc_compiler *c = &s->code;
    const vir_edge_t *entries[SH4_SWITCH_SPAN];
    sh4_vir_flush_pool(s, true);
    for (int i = 0; i < plan->span; i++)
        entries[i] = plan->otherwise;
    for (int i = 0; i < plan->count; i++)
        entries[(int) ((int64_t) plan->keys[i] - plan->low)] =
            plan->matches[i];

    /* Unsigned bounds check after modular subtraction handles negative
     * minima, signed extremes, and out-of-range unsigned selectors.
     */
    sh4_vir_load(s, plan->selector);
    if (plan->low >= -127 && plan->low <= 128) {
        if (plan->low)
            sc_emit(c, sh4_add_imm8(0, -(int) plan->low));
    } else {
        sc_emit(c, sh4_mov_rr(0, 1));
        sc_const(c, (uint32_t) plan->low);
        sc_emit(c, sh4_sub_rr(0, 1));
        sc_emit(c, sh4_mov_rr(1, 0));
    }
    sc_emit(c, sh4_mov_imm8(1, plan->span - 1));
    sc_emit(c, 0x3016); /* cmp/hi r1,r0: index > last */
    sc_emit(c, 0x8b01); /* bf +1: in range, skip BRA + slot */
    int default_jump = sc_bra(c, -1);

    sc_emit(c, 0x4000); /* shll r0: word table byte index */
    sc_emit(c, sh4_mov_rr(0, 1));
    int mova = sc_emit(c, 0xc700); /* aligned table base */
    sc_emit(c, sh4_mov_rr(0, 2));
    sc_emit(c, sh4_mov_rr(1, 0));
    sc_emit(c, 0x002d); /* mov.w @(r0,r2),r0 (signed offset) */
    sc_emit(c, sh4_add_rr(2, 0));
    sc_emit(c, 0x402b); /* jmp @r0 */
    sc_emit(c, sh4_nop());
    if (c->length & 1)
        sc_emit(c, sh4_nop());
    int table = c->length;
    int disp = (table * 2 - ((mova * 2 + 4) & -4)) / 4;
    if (mova < 0 || disp < 0 || disp > 255) {
        sc_fail(c, "SH4 switch MOVA table outside reach");
        return;
    }
    c->words[mova] = (uint16_t) (0xc700u | disp);
    for (int i = 0; i < plan->span; i++)
        sc_emit(c, 0);

    /* The default path and holes share a stub. Direct case entries can
     * target blocks; edges with phi arguments run their own copy stub.
     */
    int default_stub = c->length;
    sc_patch(c, default_jump, default_stub);
    sh4_vir_jump(s, plan->otherwise, c->length);
    for (int i = 0; i < plan->span && !c->error; i++) {
        const vir_edge_t *edge = entries[i];
        if (edge == plan->otherwise) {
            sh4_vir_patch_table(c, table + i, table, default_stub);
        } else if (edge->arg_count) {
            sh4_vir_patch_table(c, table + i, table, c->length);
            sh4_vir_jump(s, edge, c->length);
        } else if (!sh4_vir_add_fixup(s, table + i, edge->to->id)) {
            s->fixups[s->fixup_count - 1].table_base = table;
        }
    }
}

static void sh4_vir_block(sh4_vir_state_t *s, const vir_block_t *block,
                          const vir_block_t *next)
{
    sh4cc_compiler *c = &s->code;
    const vir_value_t *v = block->head;
    const vir_effect_t *e = block->effects;

    if (block->id < 0 || block->id >= SH4_VIR_MAX_BLOCKS) {
        sc_fail(c, "VIR block id outside SH4 range");
        return;
    }
    /* A preceding fallthrough may execute a pool guard; every branch
     * target is recorded after that guard and its data.
     */
    sh4_vir_pool_boundary(s, s->layout_fallthrough);
    s->layout_fallthrough = false;
    s->block_words[block->id] = c->length;
    s->pending_t_block = -1;
    s->last_emitted_value = NULL;
    s->last_emitted_word = -1;
    sh4_vir_prepare_t(s, block);
    int slot_floor = c->length, slot_end = c->length;

    /* VIR values and side-effect records share order within one block. */
    while (v || e) {
        sh4_vir_pool_boundary(s, true);
        int start = c->length;
        bool straight;
        if (v && (!e || v->order <= e->order)) {
            straight = sh4_vir_preserves_t(v) || sh4_vir_is_compare(v);
            const vir_value_t *emitted = v;
            sh4_vir_value(s, v);
            if (c->length != start) {
                s->last_emitted_value = emitted;
                s->last_emitted_word = c->length - 1;
            }
            v = v->next;
        } else {
            straight = vir_effect_is_load(e->kind) ||
                       vir_effect_is_store(e->kind);
            sh4_vir_effect(s, e);
            if (c->length != start)
                s->last_emitted_value = NULL;
            e = e->next;
        }
        if (c->length != start) {
            slot_floor = straight ? start : c->length;
            slot_end = c->length;
        }
        if (c->error)
            return;
    }

    /* Edge copies can be much longer than one SSA operation. Drain
     * before them, and before any terminator near the range limit.
     * This guard preserves a fused compare's pending T bit.
     */
    sh4_vir_pool_boundary(s, true);
    for (const vir_edge_t *edge = block->outgoing; edge;
         edge = edge->next_outgoing)
        if (edge->arg_count)
            sh4_vir_flush_pool(s, true);

    if (c->length != slot_end)
        slot_floor = c->length;
    if (s->switch_kind[block->id] == 1) {
        sh4_vir_switch_t plan;
        if (!sh4_vir_switch_plan(s, block, &plan, false)) {
            sc_fail(c, "SH4 switch plan changed during emission");
            return;
        }
        sh4_vir_switch_emit(s, &plan);
        return;
    }
    switch (block->terminator) {
    case VIR_TERM_RETURN: {
        const vir_value_t *ret = block->return_value;
        uint16_t slot = sh4_nop();
        /* With no frame and no saved registers, a return value move
         * can execute in RTS's delay slot. PR is already valid.
         */
        if (!s->stack_size && !s->saved_regs && !s->save_pr) {
            if (!ret || sh4_vir_inline_constant(ret))
                slot = sh4_mov_imm8(0, ret ? (int) (int32_t) ret->constant : 0);
            else if (s->fast_value[ret->id])
                slot = sh4_mov_rr(s->fast_value[ret->id], 0);
        }
        if (slot == sh4_nop()) {
            if (ret)
                sh4_vir_load(s, ret);
            else
                sc_const(c, 0);
        }
        sh4_vir_epilogue(s, slot);
        break;
    }
    case VIR_TERM_JUMP:
        if (next && block->outgoing->to == next) {
            sh4_vir_edge_copies(s, block->outgoing);
            s->layout_fallthrough = true;
        } else {
            sh4_vir_jump(s, block->outgoing, slot_floor);
        }
        break;
    case VIR_TERM_BRANCH: {
        int false_here;
        if (!block->branch_condition || !block->true_edge ||
            !block->false_edge) {
            sc_fail(c, "VIR branch lacks condition or successors");
            return;
        }
        bool t_true;
        if (s->pending_t_block == block->id) {
            t_true = s->pending_t_true;
        } else {
            int reg = sh4_vir_value_reg(s, block->branch_condition);
            if (!reg)
                sh4_vir_load(s, block->branch_condition);
            sc_emit(c, (uint16_t) (0x2008u | (reg << 8) | (reg << 4)));
            t_true = false;
            slot_floor = c->length;
        }
        uint16_t true_op = t_true ? 0x8900u : 0x8b00u;
        uint16_t false_op = t_true ? 0x8b00u : 0x8900u;
        /* A known, argument-free short edge needs no long BRA stub.
         * All other edges keep the general branch/fixup path.
         */
        const vir_edge_t *edges[2] = {block->true_edge, block->false_edge};

        /* Lay out one successor directly after the selected edge copies.
         * A single opposite phi copy has a bounded emitter length even
         * for a maximum-sized frame; larger edges use the old stubs.
         */
        for (int i = 0; next && i < 2; i++) {
            const vir_edge_t *fall = edges[i];
            const vir_edge_t *other = edges[1 - i];
            if (fall->to != next || other->arg_count > 1)
                continue;
            uint16_t op = i ? true_op : false_op;
            int target = s->block_words[other->to->id];
            int delta = target - c->length - 2;
            if (!other->arg_count && target >= 0 &&
                delta >= -128 && delta <= 127) {
                uint16_t slot = delta < 127 ?
                    sh4_vir_take_slot(s, slot_floor, false) : sh4_nop();
                if (slot != sh4_nop())
                    op = (uint16_t) (op + 0x0400u);
                int site = sc_emit(c, op);
                if (slot != sh4_nop())
                    sc_emit(c, slot);
                sh4_vir_patch8(c, site, op, target);
            } else {
                op = i ? false_op : true_op;
                uint16_t slot = sh4_vir_take_slot(s, slot_floor, false);
                if (slot != sh4_nop())
                    op = (uint16_t) (op + 0x0400u);
                int site = sc_emit(c, op);
                if (slot != sh4_nop())
                    sc_emit(c, slot);
                sh4_vir_jump(s, other, c->length);
                sh4_vir_patch8(c, site, op, c->length);
            }
            sh4_vir_edge_copies(s, fall);
            s->layout_fallthrough = true;
            return;
        }

        for (int i = 0; i < 2; i++) {
            const vir_edge_t *edge = edges[i];
            int target = s->block_words[edge->to->id];
            int delta = target - c->length - 2;
            if (!edge->arg_count && target >= 0 && delta >= -128 &&
                delta <= 127) {
                uint16_t op = i ? false_op : true_op;
                /* Moving a word back changes the branch PC by two.
                 * At the upper displacement limit keep the plain form.
                 */
                uint16_t slot = delta < 127 ?
                    sh4_vir_take_slot(s, slot_floor, false) : sh4_nop();
                if (slot != sh4_nop())
                    op = (uint16_t) (op + 0x0400u); /* BT/S or BF/S */
                int site = sc_emit(c, op);
                if (slot != sh4_nop())
                    sc_emit(c, slot);
                sh4_vir_patch8(c, site, op, target);
                sh4_vir_jump(s, edges[1 - i], c->length);
                return;
            }
        }
        uint16_t slot = sh4_vir_take_slot(s, slot_floor, false);
        if (slot != sh4_nop()) {
            sc_emit(c, (uint16_t) ((true_op + 0x0400u) | 2u));
            sc_emit(c, slot);
        } else {
            sc_emit(c, (uint16_t) (true_op | 1u));
        }
        false_here = sc_bra(c, -1);
        sh4_vir_jump(s, block->true_edge, c->length);
        sc_patch(c, false_here, c->length);
        sh4_vir_jump(s, block->false_edge, c->length);
        break;
    }
    default:
        sc_fail(c, "unterminated VIR basic block");
    }
}

/* SSA liveness: walk backward from every use to its dominating definition.
 * Edge uses belong to the predecessor; block parameters are defined at entry.
 * Each value visits a block at most once, including loop backedges. Build
 * interference from overlapping closed intervals inside each block.
 * R8-R13 survive calls; R0-R7, T, PR and MACH/MACL remain emitter scratch.
 * Spill colors reuse stack slots only for noninterfering SSA values.
 */
#define SH4_LIVE_WORDS ((SH4_VIR_MAX_VALUES + 31) / 32)
#define SH4_CONFLICT_WORDS \
    ((SH4_VIR_MAX_VALUES * (SH4_VIR_MAX_VALUES - 1) / 2 + 31) / 32)
typedef struct {
    const vir_value_t *values[SH4_VIR_MAX_VALUES];
    union {
        struct {
            uint32_t in[SH4_VIR_MAX_BLOCKS][SH4_LIVE_WORDS];
            uint32_t out[SH4_VIR_MAX_BLOCKS][SH4_LIVE_WORDS];
        } flow;
        uint32_t affinity[SH4_VIR_MAX_VALUES][SH4_LIVE_WORDS];
    } work;
    uint32_t conflicts[SH4_CONFLICT_WORDS];
    unsigned char has_affinity[SH4_VIR_MAX_VALUES];
    uint32_t preserved[SH4_LIVE_WORDS];
    int color[SH4_VIR_MAX_VALUES];
} sh4_vir_liveness_t;

static sh4_vir_liveness_t sh4_vir_live;

static bool sh4_live_test(const uint32_t *bits, int id)
{
    return (bits[id >> 5] & (1u << (id & 31))) != 0;
}

static void sh4_live_set(uint32_t *bits, int id)
{
    bits[id >> 5] |= 1u << (id & 31);
}

/* The conflict matrix is strictly triangular: only one bit per pair. */
static int sh4_conflict_bit(int high, int low)
{
    return high * (high - 1) / 2 + low;
}

static void sh4_live_record(sh4_vir_liveness_t *l, const vir_value_t *v)
{
    if (v && v->id >= 0 && v->id < SH4_VIR_MAX_VALUES &&
        !sh4_vir_inline_constant(v))
        l->values[v->id] = v;
}

/* The result can reuse a dying input only if the selected instruction
 * consumes it before writing the result. Noncommutative two-address
 * operations may reuse the left operand, never the shift count or RHS.
 * Phi inputs, effects, and unrelated same-order values stay conservative.
 */
static bool sh4_vir_reuse_input(const vir_value_t *result,
                                const vir_value_t *input)
{
    if (!result || !input || result->is_block_param || result->def_effect)
        return false;
    switch (result->opcode) {
    case VIR_OP_ADD:
    case VIR_OP_MUL:
    case VIR_OP_BITAND:
    case VIR_OP_BITOR:
    case VIR_OP_BITXOR:
        return result->op0 == input || result->op1 == input;
    case VIR_OP_SUB:
    case VIR_OP_PTRADD:
    case VIR_OP_SHL:
    case VIR_OP_ASHR:
    case VIR_OP_LSHR:
    case VIR_OP_NEG:
    case VIR_OP_BITNOT:
    case VIR_OP_SEXT:
    case VIR_OP_ZEXT:
    case VIR_OP_TRUNC:
    case VIR_OP_PTRTOINT:
    case VIR_OP_INTTOPTR:
        return result->op0 == input;
    default:
        return false;
    }
}

static int sh4_vir_allocate_values(sh4_vir_state_t *s,
                                  const vir_function_t *graph)
{
    sh4_vir_liveness_t *l = &sh4_vir_live;
    int spills = 0;
    const int regs = 10;
    memset(l, 0, sizeof(*l));
    memset(s->fast_value, 0, sizeof(s->fast_value));
    s->saved_regs = 0;
    for (const vir_block_t *b = graph->blocks; b; b = b->next) {
        for (const vir_value_t *p = b->params; p; p = p->param_next)
            sh4_live_record(l, p);
        for (const vir_value_t *v = b->head; v; v = v->next)
            sh4_live_record(l, v);
        for (const vir_effect_t *e = b->effects; e; e = e->next)
            sh4_live_record(l, e->result);
    }

    for (int id = 0; id < s->value_count; id++) {
        const vir_value_t *v = l->values[id];
        const vir_block_t *queue[SH4_VIR_MAX_BLOCKS];
        int head = 0, tail = 0;
        l->color[id] = -1;
        s->spill_slot[id] = -1;
        if (!v)
            continue;
        for (const vir_use_t *use = v->uses; use; use = use->next) {
            const vir_block_t *b = vir_use_block(use);
            if (b && b != v->block && !sh4_live_test(l->work.flow.in[b->id], id)) {
                sh4_live_set(l->work.flow.in[b->id], id);
                queue[tail++] = b;
            }
        }
        while (head < tail) {
            const vir_block_t *b = queue[head++];
            for (const vir_edge_t *e = b->incoming; e; e = e->next_incoming) {
                const vir_block_t *pred = e->from;
                sh4_live_set(l->work.flow.out[pred->id], id);
                if (pred != v->block && !sh4_live_test(l->work.flow.in[pred->id], id)) {
                    sh4_live_set(l->work.flow.in[pred->id], id);
                    queue[tail++] = pred;
                }
            }
        }
    }

    for (const vir_block_t *b = graph->blocks; b; b = b->next) {
        int ids[SH4_VIR_MAX_VALUES], first[SH4_VIR_MAX_VALUES];
        int last[SH4_VIR_MAX_VALUES], count = 0;
        for (int id = 0; id < s->value_count; id++) {
            const vir_value_t *v = l->values[id];
            if (!v)
                continue;
            int begin;
            if (v->block == b)
                begin = v->is_block_param ? -1 :
                        v->def_effect ? v->def_effect->order : v->order;
            else if (sh4_live_test(l->work.flow.in[b->id], id))
                begin = -1;
            else
                continue;
            int end = begin;
            if (sh4_live_test(l->work.flow.out[b->id], id) ||
                (s->switch_kind[b->id] == 1 &&
                 s->switch_selector[b->id] == id))
                end = b->next_order;
            for (const vir_use_t *u = v->uses; u; u = u->next)
                if (vir_use_block(u) == b && vir_use_order(u) > end)
                    end = vir_use_order(u);
            /* Calls consume arguments before clobbering R4-R7 and
             * define their result afterwards. Division sequences use
             * these registers internally, so reserve them at both
             * endpoints as well as across the operation.
             */
            if (!sh4_live_test(l->preserved, id)) {
                if (s->save_pr)
                    for (const vir_effect_t *e = b->effects; e; e = e->next)
                        if (e->kind == VIR_EFFECT_CALL &&
                            begin < e->order && end > e->order) {
                            sh4_live_set(l->preserved, id);
                            break;
                        }
                if (s->has_division && !sh4_live_test(l->preserved, id))
                    for (const vir_value_t *op = b->head; op; op = op->next)
                        if (begin <= op->order && op->order <= end &&
                            (op->opcode == VIR_OP_SDIV || op->opcode == VIR_OP_UDIV ||
                             op->opcode == VIR_OP_SREM || op->opcode == VIR_OP_UREM)) {
                            sh4_live_set(l->preserved, id);
                            break;
                        }
            }
            for (int i = 0; i < count; i++)
                if (begin <= last[i] && first[i] <= end) {
                    const vir_value_t *other = l->values[ids[i]];
                    bool reuse =
                        (begin == last[i] && v->block == b &&
                         sh4_vir_reuse_input(v, other)) ||
                        (first[i] == end && other->block == b &&
                         sh4_vir_reuse_input(other, v));
                    if (!reuse)
                        sh4_live_set(l->conflicts, sh4_conflict_bit(id, ids[i]));
                }
            ids[count] = id;
            first[count] = begin;
            last[count++] = end;
        }
    }

    /* Flow bitsets are dead after interference construction. Reuse
     * their storage for affinity to stay inside the resident EDL arena.
     */
    memset(l->work.affinity, 0, sizeof(l->work.affinity));
    /* Phi arguments and parameters want the same color. Interference
     * remains authoritative: never merge two simultaneously live values.
     */
    for (const vir_block_t *b = graph->blocks; b; b = b->next)
        for (const vir_edge_t *e = b->outgoing; e; e = e->next_outgoing) {
            const vir_value_t *p = e->to->params;
            for (int i = 0; i < e->arg_count && p; i++, p = p->param_next) {
                int a = e->args[i]->id, d = p->id;
                if (a != d && l->values[a] && l->values[d]) {
                    sh4_live_set(l->work.affinity[a], d);
                    sh4_live_set(l->work.affinity[d], a);
                    l->has_affinity[a] = l->has_affinity[d] = 1;
                }
            }
        }

    for (int id = 0; id < s->value_count; id++) {
        const vir_value_t *v = l->values[id];
        if (!v || v->is_block_param || v->def_effect)
            continue;
        const vir_value_t *inputs[2] = {v->op0, v->op1};
        for (int i = 0; i < 2; i++) {
            const vir_value_t *a = inputs[i];
            if (a && l->values[a->id] && sh4_vir_reuse_input(v, a)) {
                sh4_live_set(l->work.affinity[id], a->id);
                sh4_live_set(l->work.affinity[a->id], id);
                l->has_affinity[id] = l->has_affinity[a->id] = 1;
            }
        }
    }

    for (int id = 0; id < s->value_count; id++) {
        uint32_t unavailable[(SH4_VIR_MAX_VALUES + 10 + 31) / 32] = {0};
        if (!l->values[id])
            continue;
        if (sh4_live_test(l->preserved, id))
            unavailable[0] |= 0x0fu; /* R4-R7 cannot survive this range */
        for (int prev = 0; prev < id; prev++)
            if (l->color[prev] >= 0 && sh4_live_test(l->conflicts, sh4_conflict_bit(id, prev)))
                sh4_live_set(unavailable, l->color[prev]);
        int color = 0;
        while (sh4_live_test(unavailable, color))
            color++;
        for (int prev = 0; l->has_affinity[id] && prev < id; prev++)
            if (l->color[prev] >= 0 && l->color[prev] < regs &&
                sh4_live_test(l->work.affinity[id], prev) &&
                !sh4_live_test(unavailable, l->color[prev])) {
                color = l->color[prev];
                break;
            }
        l->color[id] = color;
    }

    /* Revisit already-colored phi partners. Only change a color when
     * it improves the number of eliminated copies, and check both
     * halves of the triangular interference graph.
     */
    for (int id = 0; id < s->value_count; id++) {
        if (!l->has_affinity[id] || l->color[id] < 0 || l->color[id] >= regs)
            continue;
        int score[10] = {0};
        unsigned int blocked = sh4_live_test(l->preserved, id) ? 0x0fu : 0;
        for (int other = 0; other < s->value_count; other++) {
            int color = l->color[other];
            if (other == id || color < 0 || color >= regs)
                continue;
            if (sh4_live_test(l->work.affinity[id], other))
                score[color]++;
            if (sh4_live_test(l->conflicts,
                              other < id ? sh4_conflict_bit(id, other) :
                                           sh4_conflict_bit(other, id)))
                blocked |= 1u << color;
        }
        int best = l->color[id];
        for (int color = 0; color < regs; color++)
            if (!(blocked & (1u << color)) && score[color] > score[best])
                best = color;
        l->color[id] = best;
    }
    for (int id = 0; id < s->value_count; id++) {
        int color = l->color[id];
        if (color < 0)
            continue;
        if (color < regs) {
            int reg = 4 + color;
            s->fast_value[id] = (unsigned char) reg;
            if (reg >= 8)
                s->saved_regs |= 1u << (reg - 8);
        } else {
            s->spill_slot[id] = color - regs;
            if (color - regs + 1 > spills)
                spills = color - regs + 1;
        }
    }
    return spills;
}

/* Build deterministic successor traces, starting at the true entry.
 * Prefer an existing source-order neighbor when it permits fallthrough,
 * then an unplaced successor. Never schedule a switch test that was
 * removed by table lowering, and retain every other block exactly once.
 */
static int sh4_vir_layout(sh4_vir_state_t *s, const vir_function_t *graph,
                          const vir_block_t **order)
{
    unsigned char placed[SH4_VIR_MAX_BLOCKS] = {0};
    const vir_block_t *b = graph->blocks;
    int count = 0;
    while (b) {
        placed[b->id] = 1;
        order[count++] = b;
        const vir_block_t *next = NULL;
        if (s->switch_kind[b->id] != 1) {
            if (b->terminator == VIR_TERM_JUMP) {
                const vir_block_t *to = b->outgoing->to;
                if (!placed[to->id] && s->switch_kind[to->id] != 2)
                    next = to;
            } else if (b->terminator == VIR_TERM_BRANCH) {
                const vir_edge_t *edges[2] = {b->true_edge, b->false_edge};
                for (int i = 0; i < 2; i++) {
                    const vir_block_t *to = edges[i]->to;
                    if (placed[to->id] || s->switch_kind[to->id] == 2 ||
                        edges[1 - i]->arg_count > 1)
                        continue;
                    if (!next || to == b->next)
                        next = to;
                }
            }
        }
        if (!next)
            for (const vir_block_t *p = graph->blocks; p; p = p->next)
                if (!placed[p->id] && s->switch_kind[p->id] != 2) {
                    next = p;
                    break;
                }
        b = next;
    }
    return count;
}

/* Each function owns its frame, phi-copies, and local branch fixups, while
 * sharing the final SH4 word stream with the other direct callees.
 */
static int sh4_vir_emit_one(sh4_vir_state_t *s,
                            const vir_function_t *graph,
                            const vir_call_signature_t *signature,
                            const char **error)
{
    int next_local_slot;
    if (!graph || !signature || signature->param_count < 0 ||
        signature->param_count > 4 || graph->next_value_id <= 0 ||
        graph->next_value_id >= SH4_VIR_MAX_VALUES ||
        (signature->result.type != VIR_TYPE_I32 &&
         signature->result.type != VIR_TYPE_VOID)) {
        *error = "unsupported SH4 VIR function signature";
        return -1;
    }
    s->fixup_count = 0;
    s->save_pr = 0;
    s->has_division = false;
    for (const vir_block_t *b = graph->blocks; b; b = b->next) {
        for (const vir_effect_t *e = b->effects; e; e = e->next)
            if (e->kind == VIR_EFFECT_CALL)
                s->save_pr = 1;
        for (const vir_value_t *v = b->head; v; v = v->next)
            if (v->opcode == VIR_OP_SDIV || v->opcode == VIR_OP_UDIV ||
                v->opcode == VIR_OP_SREM || v->opcode == VIR_OP_UREM)
                s->has_division = true;
    }
    s->value_count = graph->next_value_id;
    for (int i = 0; i < SH4_VIR_MAX_VALUES; i++)
        s->root_slots[i] = -1;
    for (int i = 0; i < SH4_VIR_MAX_BLOCKS; i++)
        s->block_words[i] = -1;
    for (const vir_block_t *b = graph->blocks; b; b = b->next)
        if (b->id < 0 || b->id >= SH4_VIR_MAX_BLOCKS) {
            *error = "too many VIR blocks";
            return -1;
        }
    /* A synthesized table consumes its selector at the terminator,
     * later than the original first equality test. Protect that range.
     */
    sh4_vir_plan_switches(s, graph);
    next_local_slot = sh4_vir_allocate_values(s, graph);

    for (const vir_block_t *b = graph->blocks; b; b = b->next) {
        if (b->id < 0 || b->id >= SH4_VIR_MAX_BLOCKS) {
            *error = "too many VIR blocks";
            return -1;
        }
        for (const vir_value_t *v = b->head; v; v = v->next) {
            if (v->opcode != VIR_OP_STACK_ADDR)
                continue;
            if (!v->addr || v->addr->kind != VIR_ADDRESS_STACK ||
                v->addr->slot >= SH4_VIR_MAX_VALUES) {
                *error = "SH4 VIR invalid local stack object";
                return -1;
            }
            int slot = (int) v->addr->slot;
            if (s->root_slots[slot] >= 0)
                continue;

            /* VIR root size is in bytes. Stack storage must not alias the next
             * local: a one-word-per-array-root slot is incorrect.
             */
            unsigned int bytes = v->addr->size;
            unsigned int alignment = v->addr->alignment;
            if (!bytes)
                bytes = 4;
            if (alignment < 4)
                alignment = 4;
            if (alignment > 16 || alignment & (alignment - 1) ||
                bytes > SH4_VIR_MAX_FRAME) {
                *error = "unsupported SH4 local size/alignment";
                return -1;
            }
            int align_slots = (int) alignment / 4;
            next_local_slot =
                (next_local_slot + align_slots - 1) & -align_slots;
            s->root_slots[slot] = next_local_slot;
            next_local_slot += (int) ((bytes + 3) / 4);
            if (next_local_slot * 4 > SH4_VIR_MAX_FRAME) {
                *error = "SH4 local arrays exceed stack frame budget";
                return -1;
            }
        }
    }

    s->stack_size = next_local_slot * 4;
    s->stack_size = (s->stack_size + 15) & -16;
    if (s->stack_size < 0 || s->stack_size > SH4_VIR_MAX_FRAME) {
        *error = "SH4 VIR stack frame too large";
        return -1;
    }


    sh4_vir_prologue(s);
    sh4_vir_copy_t incoming[4];
    int k = 0, copies = 0;
    for (const vir_value_t *p = graph->blocks->params; p; p = p->param_next) {
        if (k >= signature->param_count || p->id >= s->value_count) {
            *error = "SH4 malformed entry function argument";
            return -1;
        }
        int dest = sh4_vir_location(s, p);
        if (dest != 4 + k) {
            incoming[copies].source = 4 + k;
            incoming[copies].dest = dest;
            incoming[copies++].constant = NULL;
        }
        k++;
    }
    if (k != signature->param_count) {
        *error = "SH4 entry parameter count mismatch";
        return -1;
    }
    sh4_vir_resolve_copies(s, incoming, copies);
    const vir_block_t *order[SH4_VIR_MAX_BLOCKS];
    int count = sh4_vir_layout(s, graph, order);
    s->layout_fallthrough = false;
    for (int i = 0; i < count; i++) {
        const vir_block_t *next = i + 1 < count ? order[i + 1] : NULL;
        sh4_vir_block(s, order[i], next);
        if (s->code.error)
            break;
    }

    /* The last block has no next block and must transfer explicitly. */
    
    sh4_vir_flush_pool(s, false);
    for (int i = 0; i < s->fixup_count && !s->code.error; i++) {
        sh4_vir_fixup_t *fix = &s->fixups[i];

        if (s->block_words[fix->target] < 0) {
            sc_fail(&s->code, "SH4 VIR branch to nonexistent block");
            break;
        }
        if (fix->table_base < 0)
            sc_patch(&s->code, fix->site, s->block_words[fix->target]);
        else
            sh4_vir_patch_table(&s->code, fix->site, fix->table_base,
                                s->block_words[fix->target]);
    }
    if (s->code.error) {
        *error = s->code.error;
        return -1;
    }

    return 0;
}

/* A fixed-address freestanding executable for direct-main benchmarking.
 * No EDL metadata, relocation sentinel, CRT or startup instructions.
 * Preserve the same code/data offsets as the EDL backend; only section
 * boundaries differ. Literal islands are deliberately counted in .text.
 */
static int sh4_vir_debug_elf(sh4cc_compiler *c,
                             unsigned char *output,
                             size_t capacity,
                             size_t *written,
                             const char **error)
{
    static const char names[] =
        "\0.text\0.data\0.rodata\0.symtab\0.strtab\0.shstrtab\0";
    static const char symbols[] = "\0_main\0";
    sc_image w = {output, capacity, 256, NULL};
    size_t code_bytes = (size_t) c->length * 2;
    size_t data_offset = sc_align4(code_bytes);
    size_t ro_offset = data_offset + c->global_bytes;
    size_t load_bytes = ro_offset + c->rodata_bytes;
    size_t text = sc_allocate(&w, load_bytes);
    size_t symtab = sc_allocate(&w, 32);
    size_t strtab = sc_allocate(&w, sizeof(symbols));
    size_t shstrtab = sc_allocate(&w, sizeof(names));
    size_t sht = sc_allocate(&w, 7 * 40);
    if (w.error || w.length > SH4CC_IMAGE_LIMIT) {
        *error = w.error ? w.error : "SH4 debug ELF too large";
        return -1;
    }
    memset(output, 0, w.length);
    for (int i = 0; i < c->length; i++)
        sh4_write16(output + text + (size_t) i * 2, c->words[i],
                    SH4CC_BIG_ENDIAN);
    if (c->rodata_bytes)
        memcpy(output + text + ro_offset, c->rodata, c->rodata_bytes);
    memcpy(output, "\177ELF", 4);
    output[4] = 1;
    output[5] = 2;
    output[6] = 1;
    sc_u16(output, 16, 2);
    sc_u16(output, 18, 42);
    sc_u32(output, 20, 1);
    sc_u32(output, 24, SH4CC_IMAGE_BASE);
    sc_u32(output, 28, 52);
    sc_u32(output, 32, (uint32_t) sht);
    sc_u32(output, 36, 0x11);
    sc_u16(output, 40, 52);
    sc_u16(output, 42, 32);
    sc_u16(output, 44, 1);
    sc_u16(output, 46, 40);
    sc_u16(output, 48, 7);
    sc_u16(output, 50, 6);
    sc_u32(output, 52, 1);
    sc_u32(output, 56, (uint32_t) text);
    sc_u32(output, 60, SH4CC_IMAGE_BASE);
    sc_u32(output, 64, SH4CC_IMAGE_BASE);
    sc_u32(output, 68, (uint32_t) load_bytes);
    sc_u32(output, 72, (uint32_t) load_bytes);
    sc_u32(output, 76, c->global_bytes ? 7 : 5);
    sc_u32(output, 80, 0x100);
    sc_u32(output, symtab + 16, 1);
    sc_u32(output, symtab + 20, SH4CC_IMAGE_BASE);
    output[symtab + 28] = 0x12;
    sc_u16(output, symtab + 30, 1);
    memcpy(output + strtab, symbols, sizeof(symbols));
    memcpy(output + shstrtab, names, sizeof(names));
#define SH4_DEBUG_NAME(n) sc_name_offset(names, sizeof(names), (n))
    sc_section(&w, (int) sht + 40, SH4_DEBUG_NAME(".text"), 1, 6,
               SH4CC_IMAGE_BASE, (uint32_t) text, (uint32_t) code_bytes,
               0, 0, 2, 0);
    sc_section(&w, (int) sht + 80, SH4_DEBUG_NAME(".data"), 1, 3,
               SH4CC_IMAGE_BASE + (uint32_t) data_offset,
               (uint32_t) (text + data_offset), c->global_bytes, 0, 0, 4, 0);
    sc_section(&w, (int) sht + 120, SH4_DEBUG_NAME(".rodata"), 1, 2,
               SH4CC_IMAGE_BASE + (uint32_t) ro_offset,
               (uint32_t) (text + ro_offset), c->rodata_bytes, 0, 0, 4, 0);
    sc_section(&w, (int) sht + 160, SH4_DEBUG_NAME(".symtab"), 2, 0, 0,
               (uint32_t) symtab, 32, 5, 1, 4, 16);
    sc_section(&w, (int) sht + 200, SH4_DEBUG_NAME(".strtab"), 3, 0, 0,
               (uint32_t) strtab, sizeof(symbols), 0, 0, 1, 0);
    sc_section(&w, (int) sht + 240, SH4_DEBUG_NAME(".shstrtab"), 3, 0, 0,
               (uint32_t) shstrtab, sizeof(names), 0, 0, 1, 0);
#undef SH4_DEBUG_NAME
    *written = w.length;
    return 0;
}

/* Enumerate the entire directly-reachable call graph, then emit functions into
 * the same position-independent .text. No runtime dynamic linker and no
 * absolute function pointers are necessary for these direct calls.
 */
static int sh4_vir_compile(const vir_function_t *graph,
                           const vir_call_signature_t *signature,
                           const char *command,
                           bool debug_elf,
                           unsigned char *output,
                           size_t capacity,
                           size_t *written,
                           const char **error)
{
    sh4_vir_state_t *s = &sh4_vir_state;
    if (!graph || !signature || signature->param_count != 0 ||
        signature->result.type != VIR_TYPE_I32) {
        *error = "SH4 entry requires int main(void)";
        return -1;
    }
    memset(s, 0, sizeof(*s));

    /* The source's decoded literals already live in elf_rodata. Preserve their
     * exact bytes (including embedded NUL and wide-character units) in the
     * generated EDL instead of leaving unresolved RO addresses.
     */
    if (elf_rodata && elf_rodata->size > 0) {
        if (elf_rodata->size > SH4_VIR_MAX_GLOBAL_BYTES) {
            *error = "SH4 read-only literal table exceeds image capacity";
            return -1;
        }
        s->code.rodata = (const unsigned char *) elf_rodata->elements;
        s->code.rodata_bytes = (unsigned int) elf_rodata->size;
    }
    if (GLOBAL_FUNC && GLOBAL_FUNC->stack_size > 0) {
        if (GLOBAL_FUNC->stack_size > SH4_VIR_MAX_GLOBAL_BYTES) {
            *error = "SH4 global data exceeds output image capacity";
            return -1;
        }
        s->code.global_bytes =
            (unsigned int) ((GLOBAL_FUNC->stack_size + 3) & -4);
    }
    if (s->code.global_bytes + sc_align4(s->code.rodata_bytes) >
        SH4_VIR_MAX_GLOBAL_BYTES) {
        *error = "SH4 combined global/constant table exceeds image capacity";
        return -1;
    }
    s->functions[0].name = "main";
    s->functions[0].graph = graph;
    s->functions[0].signature = signature;
    s->function_count = 1;
    int init_call = -1, init_jump = -1;
    const vir_function_t *init_graph =
        GLOBAL_FUNC ? vir_frontend_function(GLOBAL_FUNC) : NULL;
    bool needs_init = false;
    for (const vir_block_t *b = init_graph ? init_graph->blocks : NULL; b;
         b = b->next)
        if (b->effects)
            needs_init = true;
    if (needs_init && debug_elf) {
        *error = "SH4 debug ELF requires globals without runtime initialization";
        return -1;
    }
    if (needs_init) {
        const vir_call_signature_t *init_signature =
            vir_frontend_signature(GLOBAL_FUNC);
        if (!init_signature) {
            *error = "SH4 global initializer signature missing";
            return -1;
        }
        s->functions[s->function_count].name = ".sh4cc.global.init";
        s->functions[s->function_count].graph = init_graph;
        s->functions[s->function_count].signature = init_signature;
        s->function_count++;

        /* Entry must initialize .data before entering main, without overwriting
         * Toybox's external return PR. Every function has its own PR-preserving
         * prologue if it makes nested calls.
         */
        sc_emit(&s->code, 0x4f22);             /* sts.l pr,@-r15 */
        init_call = sc_emit(&s->code, 0xb000); /* bsr init */
        sc_emit(&s->code, sh4_nop());          /* delay slot */
        init_jump = sc_emit(&s->code, 0xa000); /* bra main */
        sc_emit(&s->code, 0x4f26);             /* restore PR in BRA slot */
    }
    for (int i = 0; i < s->function_count; i++) {
        for (const vir_block_t *b = s->functions[i].graph->blocks; b;
             b = b->next) {
            for (const vir_effect_t *e = b->effects; e; e = e->next) {
                if (e->kind != VIR_EFFECT_CALL)
                    continue;
                if (!e->callee || e->callee_value) {
                    *error = "indirect SH4 calls not supported";
                    return -1;
                }
                int k;
                for (k = 0; k < s->function_count; k++)
                    if (!strcmp(s->functions[k].name, e->callee))
                        break;
                if (k < s->function_count)
                    continue;
                if (s->function_count >= SH4_VIR_MAX_FUNCS) {
                    *error = "too many SH4 functions";
                    return -1;
                }
                func_t *func = find_func((char *) e->callee);
                if (!func || !func->bbs) {
                    *error = "SH4 external function has no definition";
                    return -1;
                }
                sh4_vir_function_t *callee = &s->functions[s->function_count++];
                callee->name = e->callee;
                callee->graph = vir_frontend_function(func);
                callee->signature = vir_frontend_signature(func);
                if (!callee->graph || !callee->signature) {
                    *error = "missing called SH4 function VIR";
                    return -1;
                }
            }
        }
    }
    for (int i = 0; i < s->function_count; i++) {
        s->functions[i].code_word = s->code.length;
        if (sh4_vir_emit_one(s, s->functions[i].graph,
                             s->functions[i].signature, error))
            return -1;
    }
    if (needs_init) {
        int init_dest = s->functions[1].code_word;
        int delta = init_dest - init_call - 2;
        if (delta < -2048 || delta > 2047) {
            *error = "SH4 global initializer branch exceeds BSR reach";
            return -1;
        }
        s->code.words[init_call] = (uint16_t) (0xb000 | (delta & 4095));
        sc_patch(&s->code, init_jump, s->functions[0].code_word);
    }
    for (int i = 0; i < s->call_count; i++) {
        int dest = -1;
        for (int j = 0; j < s->function_count; j++)
            if (!strcmp(s->functions[j].name, s->callfix[i].callee)) {
                dest = s->functions[j].code_word;
                break;
            }
        int delta = dest - s->callfix[i].site - 2;
        if (dest < 0 || delta < -2048 || delta > 2047) {
            *error = "SH4 BSR target outside 4KB branch range";
            return -1;
        }
        s->code.words[s->callfix[i].site] =
            (uint16_t) (0xb000 | (delta & 4095));
    }

    /* The zero-initialized global region immediately follows the aligned code
     * stream. Resolve each MOVA-relative delta after all callees have been
     * emitted, preserving independent EDL runtime rebasing.
     */
    for (int i = 0; i < s->global_count; i++) {
        int site = s->globalfix[i].site;
        int target = (int) sc_align4((size_t) s->code.length * 2) +
                     s->globalfix[i].byte_offset;
        int base = ((site * 2 + 4) & -4);
        uint32_t delta = (uint32_t) (target - base);
        if (site < 0 || site + 12 > s->code.length) {
            *error = "SH4 global PC materialization fixup out of range";
            return -1;
        }
        for (int j = 0; j < 4; j++)
            s->code.words[site + 4 + j * 2] =
                (uint16_t) (0xcb00u | ((delta >> (24 - 8 * j)) & 255u));
    }
    if (s->code.error) {
        *error = s->code.error;
        return -1;
    }
    if (debug_elf)
        return sh4_vir_debug_elf(&s->code, output, capacity, written, error);
    return sc_build_elf(&s->code, command, output, capacity, written, error);
}
