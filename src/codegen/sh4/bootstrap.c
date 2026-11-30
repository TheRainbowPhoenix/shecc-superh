/*
 * sh4cc experimental integer-only SH4 backend / bootstrap compiler.
 *
 * This first executable backend is intentionally independent of shecc's VIR
 * machine lowerer. It is NOT a port of the shecc optimizer. It proves the
 * on-device file -> C subset -> SH4BE ELF -> native execution path before
 * adopting VIR machine operations and general-purpose register allocation.
 *
 * Supported: int main(void), up to 16 local ints, integer constants,
 * assignments, + - * & | ^, == != < <= > >=, unary +/-/!/~, if/else, while,
 * for, blocks, volatile int local storage, and return. Not supported: pointers,
 * functions, arrays, calls, printf, division,
 * preprocessing, floats, shifts, short-circuit &&/||, switch or ABI imports.
 *
 * Code uses only integer SH4A-NOFPU instructions and a 64-byte local frame.
 * Public interface:
 *   sh4cc_compile(source, bytes, command_name, output, capacity, &written,
 *                 &error_message)
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "encode.h"

#define SH4CC_IMAGE_BASE 0x8c700000u
#define SH4CC_ARENA_SIZE 0x000f0000u
#define SH4CC_MAX_CODE 1800
#define SH4CC_MAX_SOURCE 16384
#define SH4CC_MAX_LOCALS 16
#define SH4CC_IMAGE_LIMIT 16384

enum {
    T_END = 256,
    T_NAME,
    T_NUMBER,
    T_INT,
    T_VOLATILE,
    T_VOID,
    T_RETURN,
    T_IF,
    T_ELSE,
    T_WHILE,
    T_FOR,
    T_EQ,
    T_NE,
    T_LE,
    T_GE,
    T_PLUS_EQ,
    T_MINUS_EQ,
    T_INCREMENT,
    T_DECREMENT,
    T_AND_AND,
    T_OR_OR
};

typedef struct {
    const char *p;
    const char *end;
    int token;
    uint32_t value;
    char name[48];
    char locals[SH4CC_MAX_LOCALS][48];
    int local_count;
    uint16_t words[SH4CC_MAX_CODE];
    int length;
    const char *error;
    int has_return;
    unsigned int global_bytes;   /* Optional zero-initialized VIR globals. */
    const unsigned char *rodata; /* Frontend's decoded, pooled literals. */
    unsigned int
        rodata_bytes; /* Written after global storage, at 4-byte alignment. */
} sh4cc_compiler;

static int sc_eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return !*a && !*b;
}

static void sc_fail(sh4cc_compiler *c, const char *message)
{
    if (!c->error)
        c->error = message;
}

static int sc_identifier(int ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

static int sc_digit(int ch)
{
    return ch >= '0' && ch <= '9';
}

static int sc_hex_digit(int ch)
{
    if (sc_digit(ch))
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

static void sc_next(sh4cc_compiler *c)
{
    const char *p = c->p;
    int n = 0;
    int ch;

    if (c->error)
        return;

    while (p < c->end) {
        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            p++;
            continue;
        }
        if (p + 1 < c->end && p[0] == '/' && p[1] == '/') {
            p += 2;
            while (p < c->end && *p != '\n')
                p++;
            continue;
        }
        if (p + 1 < c->end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < c->end && !(p[0] == '*' && p[1] == '/'))
                p++;
            if (p + 1 == c->end) {
                sc_fail(c, "unterminated comment");
                return;
            }
            p += 2;
            continue;
        }
        break;
    }
    if (p == c->end) {
        c->token = T_END;
        c->p = p;
        return;
    }
    ch = (unsigned char) *p++;
    if (sc_identifier(ch)) {
        c->name[n++] = (char) ch;
        while (p < c->end && (sc_identifier((unsigned char) *p) ||
                              sc_digit((unsigned char) *p))) {
            if (n >= (int) sizeof(c->name) - 1) {
                sc_fail(c, "identifier too long");
                return;
            }
            c->name[n++] = *p++;
        }
        c->name[n] = 0;
        c->token = T_NAME;
        if (sc_eq(c->name, "int"))
            c->token = T_INT;
        if (sc_eq(c->name, "volatile"))
            c->token = T_VOLATILE;
        if (sc_eq(c->name, "void"))
            c->token = T_VOID;
        if (sc_eq(c->name, "return"))
            c->token = T_RETURN;
        if (sc_eq(c->name, "if"))
            c->token = T_IF;
        if (sc_eq(c->name, "else"))
            c->token = T_ELSE;
        if (sc_eq(c->name, "while"))
            c->token = T_WHILE;
        if (sc_eq(c->name, "for"))
            c->token = T_FOR;
    } else if (sc_digit(ch)) {
        int base = 10, digit;
        uint32_t number = (uint32_t) (ch - '0');
        if (ch == '0' && p < c->end && (*p == 'x' || *p == 'X')) {
            p++;
            base = 16;
            number = 0;
        }
        while (p < c->end && (digit = sc_hex_digit((unsigned char) *p)) >= 0 &&
               digit < base) {
            number = number * (uint32_t) base + (uint32_t) digit;
            p++;
        }
        c->value = number;
        c->token = T_NUMBER;
    } else {
        c->token = ch;
        if (p < c->end) {
            int next = (unsigned char) *p;
            int tok = 0;
            if (ch == '=' && next == '=')
                tok = T_EQ;
            if (ch == '!' && next == '=')
                tok = T_NE;
            if (ch == '<' && next == '=')
                tok = T_LE;
            if (ch == '>' && next == '=')
                tok = T_GE;
            if (ch == '+' && next == '=')
                tok = T_PLUS_EQ;
            if (ch == '-' && next == '=')
                tok = T_MINUS_EQ;
            if (ch == '+' && next == '+')
                tok = T_INCREMENT;
            if (ch == '-' && next == '-')
                tok = T_DECREMENT;
            if (ch == '&' && next == '&')
                tok = T_AND_AND;
            if (ch == '|' && next == '|')
                tok = T_OR_OR;
            if (tok) {
                c->token = tok;
                p++;
            }
        }
    }
    c->p = p;
}

static int sc_accept(sh4cc_compiler *c, int token)
{
    if (c->token != token)
        return 0;
    sc_next(c);
    return 1;
}

static void sc_expect(sh4cc_compiler *c, int token)
{
    if (!sc_accept(c, token))
        sc_fail(c, "unexpected token");
}

static int sc_emit(sh4cc_compiler *c, uint16_t word)
{
    int at = c->length;
    if (at >= SH4CC_MAX_CODE) {
        sc_fail(c, "SH4 code exceeds instruction budget");
        return -1;
    }
    c->words[at] = word;
    c->length++;
    return at;
}

/* Big constants avoid a literal pool at this bootstrap stage. */
static void sc_const(sh4cc_compiler *c, uint32_t val)
{
    if (val <= 127u || val >= 0xffffff80u) {
        sc_emit(c, sh4_mov_imm8(0, (int) val));
        return;
    }
    sc_emit(c, 0xe000); /* mov #0, r0 */
    for (int shift = 24; shift >= 0; shift -= 8) {
        sc_emit(c, 0x4018); /* shll8 r0 */
        sc_emit(
            c, (uint16_t) (0xcb00u | ((val >> shift) & 255u))); /* or #imm,r0 */
    }
}

static int sc_find(sh4cc_compiler *c, const char *name)
{
    for (int i = 0; i < c->local_count; i++)
        if (sc_eq(c->locals[i], name))
            return i;
    sc_fail(c, "undeclared local variable or unsupported function");
    return 0;
}

static int sc_define(sh4cc_compiler *c, const char *name)
{
    if (c->local_count >= SH4CC_MAX_LOCALS) {
        sc_fail(c, "too many locals (maximum 16)");
        return 0;
    }
    for (int i = 0; i < c->local_count; i++)
        if (sc_eq(c->locals[i], name)) {
            sc_fail(c, "duplicate local variable");
            return 0;
        }
    int id = c->local_count++;
    unsigned i = 0;
    while (name[i]) {
        c->locals[id][i] = name[i];
        i++;
    }
    c->locals[id][i] = 0;
    return id;
}

static void sc_load_local(sh4cc_compiler *c, int slot)
{
    sc_emit(c, (uint16_t) (0x50e0u | slot)); /* mov.l @(disp,r14),r0 */
}

static void sc_store_local(sh4cc_compiler *c, int slot)
{
    sc_emit(c, (uint16_t) (0x1e00u | slot)); /* mov.l r0,@(disp,r14) */
}

static void sc_push(sh4cc_compiler *c)
{
    sc_emit(c, 0x2f06); /* mov.l r0,@-r15 */
}
static void sc_pop_r1(sh4cc_compiler *c)
{
    sc_emit(c, 0x61f6); /* mov.l @r15+,r1 */
}

static int sc_prec(int op)
{
    if (op == '*')
        return 60;
    if (op == '+' || op == '-')
        return 50;
    if (op == '<' || op == '>' || op == T_LE || op == T_GE)
        return 40;
    if (op == T_EQ || op == T_NE)
        return 35;
    if (op == '&')
        return 30;
    if (op == '^')
        return 25;
    if (op == '|')
        return 20;
    return 0;
}

static void sc_expr(sh4cc_compiler *c);
static void sc_statement(sh4cc_compiler *c, int depth);

static void sc_atom(sh4cc_compiler *c)
{
    if (c->token == T_NUMBER) {
        sc_const(c, c->value);
        sc_next(c);
    } else if (c->token == T_NAME) {
        int slot = sc_find(c, c->name);
        sc_next(c);
        sc_load_local(c, slot);
    } else if (sc_accept(c, '(')) {
        sc_expr(c);
        sc_expect(c, ')');
    } else if (sc_accept(c, '-')) {
        sc_atom(c);
        sc_emit(c, 0x600b); /* neg r0,r0 */
    } else if (sc_accept(c, '+')) {
        sc_atom(c);
    } else if (sc_accept(c, '!')) {
        sc_atom(c);
        sc_emit(c, 0x2008); /* tst r0,r0 */
        sc_emit(c, 0x0029); /* movt r0 */
    } else if (sc_accept(c, '~')) {
        sc_atom(c);
        sc_emit(c, 0x6007); /* not r0,r0 */
    } else {
        sc_fail(c, "expected integer expression");
    }
}

static void sc_binary(sh4cc_compiler *c, int op)
{
    switch (op) {
    case '+':
        sc_emit(c, 0x301c); /* add r1,r0 */
        break;
    case '-':
        sc_emit(c, 0x3108); /* sub r0,r1 */
        sc_emit(c, 0x6013); /* mov r1,r0 */
        break;
    case '*':
        sc_emit(c, 0x310d); /* dmuls.l r0,r1 */
        sc_emit(c, 0x001a); /* sts MACL,r0 */
        break;
    case '&':
        sc_emit(c, 0x2019);
        break;
    case '|':
        sc_emit(c, 0x201b);
        break;
    case '^':
        sc_emit(c, 0x201a);
        break;
    case T_EQ:
        sc_emit(c, 0x3100); /* cmp/eq r0,r1 */
        sc_emit(c, 0x0029);
        break;
    case T_NE:
        sc_emit(c, 0x3100);
        sc_emit(c, 0x0029);
        sc_emit(c, 0x2008); /* tst r0,r0 */
        sc_emit(c, 0x0029);
        break;
    case '>':
        sc_emit(c, 0x3107); /* cmp/gt r0,r1 (lhs > rhs) */
        sc_emit(c, 0x0029);
        break;
    case '<':
        sc_emit(c, 0x3017); /* cmp/gt r1,r0 (rhs > lhs) */
        sc_emit(c, 0x0029);
        break;
    case T_LE:
        sc_emit(c, 0x3107);
        sc_emit(c, 0x0029);
        sc_emit(c, 0x2008);
        sc_emit(c, 0x0029);
        break;
    case T_GE:
        sc_emit(c, 0x3017);
        sc_emit(c, 0x0029);
        sc_emit(c, 0x2008);
        sc_emit(c, 0x0029);
        break;
    default:
        sc_fail(c, "unsupported binary operator");
    }
}

static void sc_precedence(sh4cc_compiler *c, int min_prec)
{
    sc_atom(c);
    while (!c->error && sc_prec(c->token) >= min_prec) {
        int op = c->token;
        int prec = sc_prec(op);
        sc_next(c);
        sc_push(c);
        sc_precedence(c, prec + 1);
        sc_pop_r1(c);
        sc_binary(c, op);
    }
}

static void sc_expr(sh4cc_compiler *c)
{
    if (c->token == T_NAME) {
        const char *saved_cursor = c->p;
        uint32_t saved_val = c->value;
        char saved_name[48];
        int op;
        memcpy(saved_name, c->name, sizeof(saved_name));
        sc_next(c);
        op = c->token;
        if (op == '=' || op == T_PLUS_EQ || op == T_MINUS_EQ ||
            op == T_INCREMENT || op == T_DECREMENT) {
            int slot = sc_find(c, saved_name);
            sc_next(c);
            if (op == T_INCREMENT || op == T_DECREMENT) {
                sc_load_local(c, slot);
                sc_emit(c, op == T_INCREMENT ? 0x7001 : 0x70ff);
            } else if (op == T_PLUS_EQ || op == T_MINUS_EQ) {
                sc_load_local(c, slot);
                sc_push(c);
                sc_expr(c);
                sc_pop_r1(c);
                sc_binary(c, op == T_PLUS_EQ ? '+' : '-');
            } else {
                sc_expr(c);
            }
            sc_store_local(c, slot);
            return;
        }
        if (!c->error) {
            c->p = saved_cursor;
            c->token = T_NAME;
            c->value = saved_val;
            memcpy(c->name, saved_name, sizeof(saved_name));
        }
    }
    sc_precedence(c, 1);
}

static int sc_bra(sh4cc_compiler *c, int target)
{
    int pos = sc_emit(c, 0xa000);
    sc_emit(c, 0x0009); /* delay slot */
    if (target >= 0 && pos >= 0) {
        int distance = target - pos - 2; /* PC+4, in halfwords */
        if (distance < -2048 || distance > 2047)
            sc_fail(c, "SH4 branch exceeds 4 KiB");
        c->words[pos] = (uint16_t) (0xa000u | (distance & 0xfff));
    }
    return pos;
}

static void sc_patch(sh4cc_compiler *c, int pos, int target)
{
    int distance = target - pos - 2;
    if (distance < -2048 || distance > 2047)
        sc_fail(c, "SH4 branch exceeds 4 KiB");
    if (pos >= 0 && pos < c->length)
        c->words[pos] = (uint16_t) (0xa000u | (distance & 0xfff));
}

static int sc_if_false(sh4cc_compiler *c)
{
    sc_emit(c, 0x2008);   /* tst r0,r0: T=1 when zero */
    sc_emit(c, 0x8b01);   /* bf +1: skip BRA+NOP when nonzero */
    return sc_bra(c, -1); /* branched on false, patch later */
}

static void sc_prologue(sh4cc_compiler *c)
{
    sc_emit(c, 0x2fe6); /* mov.l r14,@-r15 */
    sc_emit(c, 0x7fc0); /* add #-64,r15 */
    sc_emit(c, 0x6ef3); /* mov r15,r14 */
}

static void sc_epilogue(sh4cc_compiler *c)
{
    sc_emit(c, 0x6fe3); /* mov r14,r15 */
    sc_emit(c, 0x7f40); /* add #64,r15 */
    sc_emit(c, 0x6ef6); /* mov.l @r15+,r14 */
    sc_emit(c, 0x000b); /* rts */
    sc_emit(c, 0x0009); /* nop */
    c->has_return = 1;
}

static void sc_declare(sh4cc_compiler *c)
{
    char name[48];
    if (c->token != T_NAME) {
        sc_fail(c, "expected local name");
        return;
    }
    memcpy(name, c->name, sizeof(name));
    int slot = sc_define(c, name);
    sc_next(c);
    if (sc_accept(c, '='))
        sc_expr(c);
    else
        sc_const(c, 0);
    sc_store_local(c, slot);
}

static void sc_statement(sh4cc_compiler *c, int depth)
{
    if (depth > 32) {
        sc_fail(c, "nested statements limit reached");
        return;
    }
    if (c->error)
        return;
    if (sc_accept(c, '{')) {
        while (!c->error && c->token != '}' && c->token != T_END)
            sc_statement(c, depth + 1);
        sc_expect(c, '}');
    } else if (c->token == T_INT || c->token == T_VOLATILE) {
        if (sc_accept(c, T_VOLATILE))
            sc_expect(c, T_INT);
        else
            sc_next(c);
        sc_declare(c);
        sc_expect(c, ';');
    } else if (sc_accept(c, T_RETURN)) {
        sc_expr(c);
        sc_expect(c, ';');
        sc_epilogue(c);
    } else if (sc_accept(c, T_IF)) {
        sc_expect(c, '(');
        sc_expr(c);
        sc_expect(c, ')');
        int false_branch = sc_if_false(c);
        sc_statement(c, depth + 1);
        if (sc_accept(c, T_ELSE)) {
            int after_then = sc_bra(c, -1);
            sc_patch(c, false_branch, c->length);
            sc_statement(c, depth + 1);
            sc_patch(c, after_then, c->length);
        } else {
            sc_patch(c, false_branch, c->length);
        }
    } else if (sc_accept(c, T_WHILE)) {
        int loop = c->length;
        sc_expect(c, '(');
        sc_expr(c);
        sc_expect(c, ')');
        int exit_branch = sc_if_false(c);
        sc_statement(c, depth + 1);
        sc_bra(c, loop);
        sc_patch(c, exit_branch, c->length);
    } else if (sc_accept(c, T_FOR)) {
        sc_expect(c, '(');
        if (c->token == T_INT || c->token == T_VOLATILE) {
            if (sc_accept(c, T_VOLATILE))
                sc_expect(c, T_INT);
            else
                sc_next(c);
            sc_declare(c);
        } else if (c->token != ';') {
            sc_expr(c);
        }
        sc_expect(c, ';');
        int cond_start = c->length;
        int exit_branch = -1;
        if (c->token != ';') {
            sc_expr(c);
            exit_branch = sc_if_false(c);
        }
        sc_expect(c, ';');
        int skip_increment = sc_bra(c, -1);
        int incr_start = c->length;
        if (c->token != ')')
            sc_expr(c);
        sc_expect(c, ')');
        sc_bra(c, cond_start);
        sc_patch(c, skip_increment, c->length);
        sc_statement(c, depth + 1);
        sc_bra(c, incr_start);
        if (exit_branch >= 0)
            sc_patch(c, exit_branch, c->length);
    } else if (sc_accept(c, ';')) {
        /* empty statement */
    } else {
        sc_expr(c);
        sc_expect(c, ';');
    }
}

/* Image writer; all fields are explicitly BE (host byte order is irrelevant).
 */
typedef struct {
    unsigned char *out;
    size_t capacity;
    size_t length;
    const char *error;
} sc_image;

static size_t sc_align4(size_t n)
{
    return (n + 3u) & ~(size_t) 3u;
}

static size_t sc_allocate(sc_image *w, size_t amount)
{
    size_t off = sc_align4(w->length);
    if (off > w->capacity || amount > w->capacity - off) {
        w->error = "ELF output buffer too small";
        return 0;
    }
    w->length = off + amount;
    return off;
}

static void sc_u16(unsigned char *out, size_t at, uint16_t v)
{
    out[at] = (unsigned char) (v >> 8);
    out[at + 1] = (unsigned char) v;
}
static void sc_u32(unsigned char *out, size_t at, uint32_t v)
{
    out[at] = (unsigned char) (v >> 24);
    out[at + 1] = (unsigned char) (v >> 16);
    out[at + 2] = (unsigned char) (v >> 8);
    out[at + 3] = (unsigned char) v;
}
static size_t sc_strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}
static int sc_name_offset(const char *table,
                          size_t table_size,
                          const char *name)
{
    size_t k = 1;
    while (k < table_size && table[k]) {
        if (sc_eq(table + k, name))
            return (int) k;
        k += sc_strlen(table + k) + 1;
    }
    return 0;
}
static void sc_section(sc_image *w,
                       int at,
                       int name,
                       int typ,
                       int flags,
                       uint32_t addr,
                       uint32_t off,
                       uint32_t size,
                       int link,
                       int info,
                       int align,
                       int entsize)
{
    size_t p = (size_t) at;
    sc_u32(w->out, p + 0, (uint32_t) name);
    sc_u32(w->out, p + 4, (uint32_t) typ);
    sc_u32(w->out, p + 8, (uint32_t) flags);
    sc_u32(w->out, p + 12, addr);
    sc_u32(w->out, p + 16, off);
    sc_u32(w->out, p + 20, size);
    sc_u32(w->out, p + 24, (uint32_t) link);
    sc_u32(w->out, p + 28, (uint32_t) info);
    sc_u32(w->out, p + 32, (uint32_t) align);
    sc_u32(w->out, p + 36, (uint32_t) entsize);
}

static int sc_build_elf(sh4cc_compiler *c,
                        const char *command,
                        unsigned char *output,
                        size_t capacity,
                        size_t *written,
                        const char **error)
{
    static const char names[] =
        "\0.text\0.edl.reloc\0.edl.meta\0.edl.cmd\0.rel.text\0"
        ".symtab\0.strtab\0.shstrtab\0";
    static const char symbols[] = "\0_edl_entry\0";
    sc_image w = {output, capacity, 256, NULL};
    size_t code_bytes = (size_t) c->length * 2;
    size_t text_size = sc_align4(code_bytes) + c->global_bytes +
                       sc_align4(c->rodata_bytes) + 4;
    if (c->global_bytes > SH4CC_IMAGE_LIMIT ||
        c->rodata_bytes > SH4CC_IMAGE_LIMIT ||
        (c->rodata_bytes && !c->rodata) || c->global_bytes % 4 != 0 ||
        (size_t) c->global_bytes + sc_align4(c->rodata_bytes) >
            SH4CC_IMAGE_LIMIT) {
        *error = "SH4 global data region exceeds capacity/alignment";
        return -1;
    }
    size_t text = sc_allocate(&w, text_size);
    size_t reloc = sc_allocate(&w, 12);
    size_t meta = sc_allocate(&w, 8 + 32 + 64 + 2048);
    size_t cmd = sc_allocate(&w, 396);
    size_t rel_text = sc_allocate(&w, 8);
    size_t symtab = sc_allocate(&w, 32);
    size_t strtab = sc_allocate(&w, sizeof(symbols));
    size_t shstrtab = sc_allocate(&w, sizeof(names));
    size_t sht = sc_allocate(&w, 9 * 40);
    if (w.error || w.length > SH4CC_IMAGE_LIMIT) {
        *error = w.error ? w.error : "compiled program too large";
        return -1;
    }
    memset(output, 0, w.length);
    for (int i = 0; i < c->length; i++)
        sh4_write16(output + text + (size_t) i * 2, c->words[i],
                    SH4CC_BIG_ENDIAN);

    /* Read-only literals are immutable source bytes from shecc's interned
     * string/constant table. They are included in the loadable image, not
     * merely assigned a virtual address. This is required for string indexing
     * and const tables to work in the on-device ELF/EDL loader. The single
     * PT_LOAD is presently RWX when mutable globals exist; true read-only
     * memory protection requires a separate load segment.
     */
    if (c->rodata_bytes)
        memcpy(output + text + sc_align4(code_bytes) + c->global_bytes,
               c->rodata, c->rodata_bytes);

    /* Unused private pointer gives the ELF loader a legitimate DIR32
     * relocation, so the Toybox EDL can be rebased in the resident arena.
     */
    sc_u32(output, text + text_size - 4, SH4CC_IMAGE_BASE);
    sc_u32(output, reloc, 0x45445231u); /* EDR1 */
    sc_u32(output, reloc + 4, SH4CC_IMAGE_BASE);
    sc_u32(output, reloc + 8, SH4CC_ARENA_SIZE);
    sc_u32(output, meta, 0x45444c31u); /* EDL1 */
    sc_u32(output, meta + 4, 1);
    memcpy(output + meta + 8, "sh4cc compiled C", 16);
    memcpy(output + meta + 40, "Experimental integer-only C output", 34);
    sc_u32(output, cmd, 0x434d4431u); /* CMD1 */
    sc_u32(output, cmd + 4, 1);
    sc_u32(output, cmd + 8, 1);
    {
        size_t n = sc_strlen(command);
        if (n == 0 || n >= 16) {
            *error = "command name must be 1 to 15 characters";
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            char ch = command[i];
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                  ch == '_' || ch == '-')) {
                *error = "command name must be lowercase alphanumeric, _ or -";
                return -1;
            }
        }
        memcpy(output + cmd + 12, command, n);
    }
    sc_u32(output, rel_text, SH4CC_IMAGE_BASE + (uint32_t) text_size - 4);
    sc_u32(output, rel_text + 4, 0x00000101u);
    /* symtab[1]: _edl_entry in .text, global function. */
    sc_u32(output, symtab + 16, 1);
    sc_u32(output, symtab + 20, SH4CC_IMAGE_BASE);
    sc_u32(output, symtab + 24, (uint32_t) code_bytes);
    output[symtab + 28] = 0x12;
    sc_u16(output, symtab + 30, 1);
    memcpy(output + strtab, symbols, sizeof(symbols));
    memcpy(output + shstrtab, names, sizeof(names));
    /* ELF32 header */
    memcpy(output, "\177ELF", 4);
    output[4] = 1;          /* ELFCLASS32 */
    output[5] = 2;          /* ELFDATA2MSB */
    output[6] = 1;          /* EV_CURRENT */
    sc_u16(output, 16, 2);  /* ET_EXEC */
    sc_u16(output, 18, 42); /* EM_SH */
    sc_u32(output, 20, 1);
    sc_u32(output, 24, SH4CC_IMAGE_BASE);
    sc_u32(output, 28, 52);
    sc_u32(output, 32, (uint32_t) sht);
    sc_u32(output, 36, 0x11); /* SH4A no-FPU flags */
    sc_u16(output, 40, 52);
    sc_u16(output, 42, 32);
    sc_u16(output, 44, 1);
    sc_u16(output, 46, 40);
    sc_u16(output, 48, 9);
    sc_u16(output, 50, 8);
    /* PT_LOAD, code with relocation-backed fixed data */
    sc_u32(output, 52, 1);
    sc_u32(output, 56, (uint32_t) text);
    sc_u32(output, 60, SH4CC_IMAGE_BASE);
    sc_u32(output, 64, SH4CC_IMAGE_BASE);
    sc_u32(output, 68, (uint32_t) text_size);
    sc_u32(output, 72, (uint32_t) text_size);
    sc_u32(output, 76, c->global_bytes ? 7 : 5);
    sc_u32(output, 80, 0x100);
#define SC_SNAME(value) sc_name_offset(names, sizeof(names), (value))
    sc_section(&w, (int) sht + 40 * 1, SC_SNAME(".text"), 1,
               c->global_bytes ? 7 : 6, SH4CC_IMAGE_BASE, (uint32_t) text,
               (uint32_t) text_size, 0, 0, 2, 0);
    sc_section(&w, (int) sht + 40 * 2, SC_SNAME(".edl.reloc"), 1, 0, 0,
               (uint32_t) reloc, 12, 0, 0, 4, 0);
    sc_section(&w, (int) sht + 40 * 3, SC_SNAME(".edl.meta"), 1, 0, 0,
               (uint32_t) meta, 2152, 0, 0, 4, 0);
    sc_section(&w, (int) sht + 40 * 4, SC_SNAME(".edl.cmd"), 1, 0, 0,
               (uint32_t) cmd, 396, 0, 0, 4, 0);
    sc_section(&w, (int) sht + 40 * 5, SC_SNAME(".rel.text"), 9, 0, 0,
               (uint32_t) rel_text, 8, 6, 1, 4, 8);
    sc_section(&w, (int) sht + 40 * 6, SC_SNAME(".symtab"), 2, 0, 0,
               (uint32_t) symtab, 32, 7, 1, 4, 16);
    sc_section(&w, (int) sht + 40 * 7, SC_SNAME(".strtab"), 3, 0, 0,
               (uint32_t) strtab, (uint32_t) sizeof(symbols), 0, 0, 1, 0);
    sc_section(&w, (int) sht + 40 * 8, SC_SNAME(".shstrtab"), 3, 0, 0,
               (uint32_t) shstrtab, (uint32_t) sizeof(names), 0, 0, 1, 0);
#undef SC_SNAME
    *written = w.length;
    return 0;
}

int sh4cc_compile(const char *source,
                  size_t length,
                  const char *command,
                  unsigned char *output,
                  size_t capacity,
                  size_t *written,
                  const char **message)
{
    static sh4cc_compiler c;
    if (!source || !command || !output || !written || !message || !length ||
        length > SH4CC_MAX_SOURCE) {
        if (message)
            *message = "invalid compilation arguments or source size";
        return -1;
    }
    memset(&c, 0, sizeof(c));
    c.p = source;
    c.end = source + length;
    /* Tail-branch from _edl_entry to main, preserving the host PR. */
    sc_emit(&c, 0xa000); /* bra +0 -> main immediately after delay slot */
    sc_emit(&c, 0x0009); /* nop */
    sc_next(&c);
    sc_expect(&c, T_INT);
    if (c.token != T_NAME || !sc_eq(c.name, "main"))
        sc_fail(&c, "bootstrap supports only int main(void)");
    sc_next(&c);
    sc_expect(&c, '(');
    if (c.token == T_VOID)
        sc_next(&c);
    sc_expect(&c, ')');
    sc_prologue(&c);
    sc_statement(&c, 0);
    if (c.token != T_END)
        sc_fail(&c, "unexpected tokens after main()");

    /* There may be a path that bypasses a source-level return. Always end with
     * a defined zero return; unreachable tails are harmless.
     */
    sc_const(&c, 0);
    sc_epilogue(&c);
    if (c.error) {
        *message = c.error;
        return -1;
    }
    return sc_build_elf(&c, command, output, capacity, written, message);
}
