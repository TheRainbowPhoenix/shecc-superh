/*
 * Vendored and adapted from user-supplied SH4CC-SON5H for the experimental
 * sh4cc EDL backend. Original SON5H core is preserved in structure and
 * optimizer algorithms. SH4CC_ADVANCED limits the footprint and integrates with
 * Toybox EDL.
 * SH4CC: self-hosting C-subset compiler for SH4AL-DSP (no FPU).
 * Output: flat, position-independent binary. Entry = offset 0, r15 = stack.
 * ABI: args r4-r7 then stack, result r0, r8-r14 callee saved.
 * Internal: r13 = frame base, r14 = data base, r8-r12 = register locals.
 */
#if !defined(__SH4CC__) && !defined(SH4CC_ADVANCED)
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#elif defined(__SH4CC__)
int open(char *p, int f, int m);
int read(int f, char *b, int n);
int write(int f, char *b, int n);
int close(int f);
void exit(int c);
#endif

#ifdef SH4CC_ADVANCED
/* The original SON5H reserves ~4 MB. The supplied 9-case corpus peaks at only
 * ~1100 nodes and ~4000 output bytes. Keep the on-device worker under the
 * RuK/Toybox resident's 0xf0000-byte arena while retaining headroom.
 */
#define SRCMAX 32768
#define CODEMAX 32768
#define DATAMAX 16384
#define NNODE 3000
#define NTYPE 480
#define NSYM 512
#define POOL 16384
#define NJ 512
#define NCALLS 2048
#define NRELOC 512
#else
#define SRCMAX 400000
#define CODEMAX 600000
#define DATAMAX 200000
#define NNODE 60000
#define NTYPE 3000
#define NSYM 4000
#define POOL 100000
#define NJ 3000
#define NCALLS 8000
#define NRELOC 3000
#endif

/* ========================================================================
 * Compiler data model: a small typed AST with symbols and separate arenas.
 * Type.kind describes scalar, pointer, array and struct types. Symbol.reg is
 * 0 for a stack-resident local or r8..r12 for a selected hot local.
 * Node.op is an N* expression or S* statement kind (see enums below).
 * ======================================================================== */
enum { TVOID, TCHAR, TSHORT, TINT, TPTR, TARR, TSTRUCT };
struct Type {
    int kind;
    int size;
    int align;
    int uns;
    struct Type *base;
    struct Sym *members;
};
struct Sym {
    char *name;
    struct Type *ty;
    struct Sym *next;
    int kind;
    int off;
    int reg;
    int uses;
    int addr;
    int val;
    struct Node *body;
    struct Sym *params;
    struct Sym *locals;
    struct Sym *pnext;
};
enum { SLOCAL, SGLOBAL, SFUNC, SENUM, STYPEDEF, STAG, SMEMBER };
struct Node {
    int op;
    int val;
    struct Type *ty;
    struct Node *a;
    struct Node *b;
    struct Node *c;
    struct Node *d;
    struct Node *next;
    struct Sym *sym;
};
enum {
    NNUM = 1,
    NVAR,
    NSTR,
    NADD,
    NSUB,
    NMUL,
    NDIV,
    NMOD,
    NAND,
    NOR,
    NXOR,
    NSHL,
    NSHR,
    NEQ,
    NNE,
    NLT,
    NLE,
    NLAND,
    NLOR,
    NNOT,
    NBNOT,
    NNEG,
    NASSIGN,
    NOPASSIGN,
    NPOSTINC,
    NADDR,
    NDEREF,
    NMEMBER,
    NCALL,
    NCOND,
    NCOMMA,
    NCAST,
    SEXPR,
    SIF,
    SFOR,
    SDO,
    SRET,
    SBLOCK,
    SBREAK,
    SCONT,
    SSWITCH,
    SCASE,
    SDEFAULT
};
enum { KEOF, KNUM, KID, KSTR, KPUNCT };

/* Fixed-capacity arenas allow the resident Toybox compiler to avoid malloc.
 * The SH4CC_ADVANCED limits cap memory inside the ~960 KiB EDL arena.
 * AST nodes, symbols and types are reset for each independent compilation.
 */
char src[SRCMAX];
char pool[POOL];
int npool;
struct Node nodes[NNODE];
int nnode;
struct Type types[NTYPE];
int ntype;
struct Sym syms[NSYM];
int nsym;
struct Sym *globals;
struct Sym *locals;
struct Sym *tags;
struct Sym *curfn;
struct Type *tvoid;
struct Type *tchar;
struct Type *tint;
struct Type *tuint;
unsigned char code[CODEMAX];
int pc;
char data[DATAMAX];
int ndata;
int nbss;
int relocs[NRELOC];
int nreloc;
#ifdef SH4CC_ADVANCED
int sh4cc_optimization_level =
    2; /* 0: memory locals, 1: register locals, 2: strength reduction */
#endif

int slen(char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}
int seq(char *a, char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
#ifdef SH4CC_ADVANCED
extern void sh4cc_advanced_fail(void);
extern void sh4cc_advanced_log(const char *s);
#endif
void msg(char *s)
{
#ifdef SH4CC_ADVANCED
    sh4cc_advanced_log(s);
#else
    write(2, s, slen(s));
#endif
}
int line = 1;
void error(char *s)
{
    char b[12];
    int i = 11;
    int n = line;
    b[i] = 0;
    do {
        b[--i] = '0' + n % 10;
        n /= 10;
    } while (n);
    msg("sh4cc: line ");
    msg(b + i);
    msg(": ");
    msg(s);
    msg("\n");
#ifdef SH4CC_ADVANCED
    sh4cc_advanced_fail();
#else
    exit(1);
#endif
}
char *intern(char *s, int n)
{
    char *r = pool + npool;
    int i;
    if (npool + n + 1 >= POOL)
        error("string pool full");
    for (i = 0; i < n; i++)
        pool[npool++] = s[i];
    pool[npool++] = 0;
    return r;
}

/* lexer + minimal preprocessor */
char *p;
char *stack[32];
int depth;
int tk;
int tval;
char tstr[4096];
int tlen;
int tuns;
char *mname[500];
char *mbody[500];
int nmac;
int is_identifier_char(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           (c >= '0' && c <= '9');
}
int find_macro(char *s)
{
    int i;
    for (i = nmac - 1; i >= 0; i--)
        if (seq(mname[i], s))
            return i;
    return -1;
}
void read_directive_word(char *out)
{
    int n = 0;
    while (*p == ' ' || *p == '\t')
        p++;
    while (is_identifier_char(*p) && n < 255)
        out[n++] = *p++;
    out[n] = 0;
}
void skip_directive_line(void)
{
    while (*p && *p != '\n')
        p++;
}
void skip_conditional_block(int stopelse)
{
    int lvl = 0;
    char w[256];
    while (*p) {
        if (*p == '\n') {
            line++;
            p++;
            while (*p == ' ')
                p++;
            if (*p == '#') {
                p++;
                read_directive_word(w);
                if (seq(w, "ifdef") || seq(w, "ifndef"))
                    lvl++;
                else if (seq(w, "endif")) {
                    if (!lvl)
                        return;
                    lvl--;
                } else if (seq(w, "else") && !lvl && stopelse)
                    return;
            }
        } else
            p++;
    }
}
void handle_preprocessor_directive(void)
{
    char w[256];
    int n;
    char *s;
    read_directive_word(w);
    if (seq(w, "define")) {
        read_directive_word(w);
        if (*p == '(')
            error("function-like macros unsupported");
        if (nmac >= 500)
            error("too many macros");
        mname[nmac] = intern(w, slen(w));
        s = p;
        while (*p && *p != '\n' && !(*p == '/' && (p[1] == '*' || p[1] == '/')))
            p++;
        mbody[nmac++] = intern(s, p - s);
    } else if (seq(w, "ifdef") || seq(w, "ifndef")) {
        n = w[2] == 'n';
        read_directive_word(w);
        if ((find_macro(w) >= 0) == n)
            skip_conditional_block(1);
    } else if (seq(w, "else"))
        skip_conditional_block(0);
    else if (!seq(w, "endif") && !seq(w, "include"))
        error("unknown directive");
    skip_directive_line();
}
int parse_escape_sequence(void)
{
    int c = *p++;
    if (c != '\\')
        return c;
    c = *p++;
    if (c == 'n')
        return 10;
    if (c == 't')
        return 9;
    if (c == 'r')
        return 13;
    if (c == '0')
        return 0;
    return c;
}
char *puncts[24];
void lex_next_token(void)
{
    int c;
    int i;
    int m;
    char *q;
    for (;;) {
        c = *p;
        if (!c) {
            if (depth) {
                p = stack[--depth];
                continue;
            }
            tk = KEOF;
            tstr[0] = 0;
            return;
        }
        if (c == '\n') {
            if (!depth)
                line++;
            p++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            p++;
            continue;
        }
        if (c == '/' && p[1] == '/') {
            skip_directive_line();
            continue;
        }
        if (c == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(*p == '*' && p[1] == '/')) {
                if (*p == '\n')
                    line++;
                p++;
            }
            if (*p)
                p += 2;
            continue;
        }
        if (c == '#') {
            p++;
            handle_preprocessor_directive();
            continue;
        }
        break;
    }
    tlen = 0;
    if (c >= '0' && c <= '9') {
        int base = 10;
        tval = 0;
        tuns = 0;
        tk = KNUM;
        if (c == '0') {
            base = 8;
            p++;
            if (*p == 'x' || *p == 'X') {
                base = 16;
                p++;
            }
        }
        for (;;) {
            c = *p;
            if (c >= '0' && c <= '9')
                i = c - '0';
            else if (c >= 'a' && c <= 'f')
                i = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                i = c - 'A' + 10;
            else
                break;
            if (i >= base)
                break;
            tval = tval * base + i;
            p++;
        }
        while (*p == 'u' || *p == 'U' || *p == 'l' || *p == 'L') {
            if (*p == 'u' || *p == 'U')
                tuns = 1;
            p++;
        }
        tstr[0] = 0;
        return;
    }
    if (is_identifier_char(c)) {
        while (is_identifier_char(*p) && tlen < 255)
            tstr[tlen++] = *p++;
        tstr[tlen] = 0;
        m = find_macro(tstr);
        if (m >= 0) {
            if (depth >= 31)
                error("macro recursion");
            stack[depth++] = p;
            p = mbody[m];
            lex_next_token();
            return;
        }
        tk = KID;
        return;
    }
    if (c == '\'') {
        p++;
        tval = parse_escape_sequence();
        p++;
        tk = KNUM;
        tuns = 0;
        tstr[0] = 0;
        return;
    }
    if (c == '"') {
        p++;
        while (*p && *p != '"') {
            if (tlen >= 4095)
                error("string too long");
            tstr[tlen++] = parse_escape_sequence();
        }
        p++;
        tstr[tlen] = 0;
        tk = KSTR;
        return;
    }
    tk = KPUNCT;
    for (i = 0; i < 22; i++) {
        q = puncts[i];
        m = 0;
        while (q[m] && p[m] == q[m])
            m++;
        if (!q[m]) {
            for (i = 0; i < m; i++)
                tstr[i] = *p++;
            tstr[m] = 0;
            return;
        }
    }
    tstr[0] = *p++;
    tstr[1] = 0;
}
int token_is(char *s)
{
    return (tk == KPUNCT || tk == KID) && seq(tstr, s);
}
int accept_token(char *s)
{
    if (token_is(s)) {
        lex_next_token();
        return 1;
    }
    return 0;
}
void expect_token(char *s)
{
    if (!accept_token(s)) {
        msg("expected ");
        msg(s);
        msg(" got ");
        msg(tstr);
        msg("\n");
        error("syntax error");
    }
}

/* types and symbols */
struct Type *newtype(int kind, int size, struct Type *base)
{
    struct Type *t;
    if (ntype >= NTYPE)
        error("too many types");
    t = &types[ntype++];
    t->kind = kind;
    t->size = size;
    t->align = size ? size : 1;
    t->base = base;
    return t;
}
struct Type *ptrto(struct Type *b)
{
    struct Type *t = newtype(TPTR, 4, b);
    return t;
}
struct Sym *newsym(char *name, int kind, struct Type *ty)
{
    struct Sym *s;
    if (nsym >= NSYM)
        error("too many symbols");
    s = &syms[nsym++];
    s->name = intern(name, slen(name));
    s->kind = kind;
    s->ty = ty;
    return s;
}
struct Sym *lookin(struct Sym *s, char *name)
{
    int c = name[0];
    while (s) {
        if (s->name[0] == c && seq(s->name, name))
            return s;
        s = s->next;
    }
    return 0;
}
struct Sym *find(char *name)
{
    struct Sym *s = lookin(locals, name);
    if (s)
        return s;
    return lookin(globals, name);
}
struct Sym *addglobal(char *name, int kind, struct Type *ty)
{
    struct Sym *s = newsym(name, kind, ty);
    s->next = globals;
    globals = s;
    return s;
}
int roundup(int n, int a)
{
    return (n + a - 1) & ~(a - 1);
}

int istype(void)
{
    struct Sym *s;
    if (tk != KID)
        return 0;
    if (token_is("int") || token_is("char") || token_is("void") || token_is("short") || token_is("long") ||
        token_is("unsigned") || token_is("signed") || token_is("struct") || token_is("enum") ||
        token_is("const") || token_is("static") || token_is("extern") || token_is("volatile") ||
        token_is("typedef"))
        return 1;
    s = find(tstr);
    return s && s->kind == STYPEDEF;
}
struct Node *expr(void);
struct Node *assign(void);
struct Node *ternary(void);
int constexpr_(void);
struct Type *declarator(struct Type *t, char *name);
struct Type *basetype(void)
{
    int uns = 0;
    int kind = TINT;
    int v;
    struct Sym *s;
    struct Type *t;
    char name[256];
    while (accept_token("const") || accept_token("static") || accept_token("extern") || accept_token("volatile") ||
           accept_token("signed"))
        ;
    if (accept_token("struct")) {
        s = 0;
        name[0] = 0;
        if (tk == KID) {
            int i;
            for (i = 0; i <= tlen; i++)
                name[i] = tstr[i];
            s = lookin(tags, name);
            lex_next_token();
        }
        if (!s) {
            s = newsym(name, STAG, newtype(TSTRUCT, 0, 0));
            s->next = tags;
            tags = s;
        }
        t = s->ty;
        if (accept_token("{")) {
            struct Sym *last = 0;
            int off = 0;
            t->align = 1;
            while (!accept_token("}")) {
                struct Type *b = basetype();
                do {
                    char mn[256];
                    struct Type *mt = declarator(b, mn);
                    struct Sym *m = newsym(mn, SMEMBER, mt);
                    off = roundup(off, mt->align);
                    m->off = off;
                    off += mt->size;
                    if (mt->align > t->align)
                        t->align = mt->align;
                    if (last)
                        last->next = m;
                    else
                        t->members = m;
                    last = m;
                } while (accept_token(","));
                expect_token(";");
            }
            t->size = roundup(off, t->align);
        }
        return t;
    }
    if (accept_token("enum")) {
        if (tk == KID)
            lex_next_token();
        if (accept_token("{")) {
            v = 0;
            while (!accept_token("}")) {
                s = addglobal(tstr, SENUM, tint);
                lex_next_token();
                if (accept_token("="))
                    v = constexpr_();
                s->val = v++;
                accept_token(",");
            }
        }
        return tint;
    }
    if (tk == KID) {
        s = find(tstr);
        if (s && s->kind == STYPEDEF) {
            lex_next_token();
            return s->ty;
        }
    }
    for (;;) {
        if (accept_token("unsigned"))
            uns = 1;
        else if (accept_token("char"))
            kind = TCHAR;
        else if (accept_token("short"))
            kind = TSHORT;
        else if (accept_token("void"))
            kind = TVOID;
        else if (accept_token("long")) {
            if (token_is("long"))
                error("long long unsupported");
        } else if (!accept_token("int") && !accept_token("const") && !accept_token("signed"))
            break;
    }
    if (kind == TVOID)
        return tvoid;
    if (kind == TINT)
        return uns ? tuint : tint;
    if (kind == TCHAR && !uns)
        return tchar;
    t = newtype(kind, kind == TCHAR ? 1 : 2, 0);
    t->uns = uns;
    return t;
}
struct Type *arraysuffix(struct Type *t)
{
    int n;
    struct Type *a;
    if (!accept_token("["))
        return t;
    n = 0;
    if (!token_is("]"))
        n = constexpr_();
    expect_token("]");
    t = arraysuffix(t);
    a = newtype(TARR, n * t->size, t);
    a->align = t->align;
    return a;
}
struct Type *declarator(struct Type *t, char *name)
{
    int i;
    while (accept_token("*")) {
        t = ptrto(t);
        while (accept_token("const") || accept_token("volatile"))
            ;
    }
    name[0] = 0;
    if (tk == KID) {
        for (i = 0; i <= tlen; i++)
            name[i] = tstr[i];
        lex_next_token();
    }
    return arraysuffix(t);
}

/* expressions */
struct Node *node(int op, struct Node *a, struct Node *b)
{
    struct Node *n;
    if (nnode >= NNODE)
        error("too many nodes");
    n = &nodes[nnode++];
    n->op = op;
    n->a = a;
    n->b = b;
    n->ty = tint;
    return n;
}
struct Node *num(int v)
{
    struct Node *n = node(NNUM, 0, 0);
    n->val = v;
    return n;
}
int isptr(struct Type *t)
{
    return t->kind == TPTR || t->kind == TARR;
}
int isuns(struct Type *t)
{
    return isptr(t) || (t->uns && t->size == 4);
}
int fold_constant_operation(int op, int a, int b, int u)
{
    unsigned x = a;
    unsigned y = b;
    if (op == NADD)
        return a + b;
    if (op == NSUB)
        return a - b;
    if (op == NMUL)
        return a * b;
    if (op == NDIV) {
        if (u)
            return x / y;
        return a / b;
    }
    if (op == NMOD) {
        if (u)
            return x % y;
        return a % b;
    }
    if (op == NAND)
        return a & b;
    if (op == NOR)
        return a | b;
    if (op == NXOR)
        return a ^ b;
    if (op == NSHL)
        return a << b;
    if (op == NSHR) {
        if (u)
            return x >> b;
        return a >> b;
    }
    if (op == NEQ)
        return a == b;
    if (op == NNE)
        return a != b;
    if (op == NLT) {
        if (u)
            return x < y;
        return a < b;
    }
    if (u)
        return x <= y;
    return a <= b;
}
struct Node *binary(int op, struct Node *a, struct Node *b)
{
    struct Node *n;
    int u = isuns(a->ty) || isuns(b->ty);
    if (op == NSHL || op == NSHR)
        u = isuns(a->ty);
    if (a->op == NNUM && b->op == NNUM &&
        !((op == NDIV || op == NMOD) && !b->val)) {
        n = num(fold_constant_operation(op, a->val, b->val, u));
        if (u && op < NEQ)
            n->ty = tuint;
        return n;
    }
    n = node(op, a, b);
    n->val = u;
    if (u && op < NEQ)
        n->ty = tuint;
    return n;
}
struct Node *scaled(struct Node *n, int size)
{
    if (size == 1)
        return n;
    return binary(NMUL, n, num(size));
}
struct Node *addsub(int op, struct Node *a, struct Node *b)
{
    struct Node *n;
    if (op == NADD && !isptr(a->ty) && isptr(b->ty)) {
        n = a;
        a = b;
        b = n;
    }
    if (isptr(a->ty)) {
        if (isptr(b->ty)) {
            n = binary(NSUB, a, b);
            n->ty = tint;
            n->val = 0;
            if (a->ty->base->size > 1) {
                n = binary(NDIV, n, num(a->ty->base->size));
                n->val = 0;
                n->ty = tint;
            }
            return n;
        }
        n = node(op, a, scaled(b, a->ty->base->size));
        n->ty = ptrto(a->ty->base);
        return n;
    }
    return binary(op, a, b);
}
struct Node *deref(struct Node *a)
{
    struct Node *n;
    if (!isptr(a->ty))
        error("deref of non-pointer");
    n = node(NDEREF, a, 0);
    n->ty = a->ty->base;
    return n;
}
struct Node *member(struct Node *a, char *name)
{
    struct Sym *m;
    struct Node *n;
    if (a->ty->kind != TSTRUCT)
        error("not a struct");
    m = lookin(a->ty->members, name);
    if (!m)
        error("no such member");
    n = node(NMEMBER, a, 0);
    n->val = m->off;
    n->ty = m->ty;
    return n;
}
struct Node *unary(void);
struct Node *postfix(struct Node *n)
{
    struct Node *m;
    for (;;) {
        if (accept_token("[")) {
            m = expr();
            expect_token("]");
            n = deref(addsub(NADD, n, m));
        } else if (accept_token(".")) {
            n = member(n, tstr);
            lex_next_token();
        } else if (accept_token("->")) {
            n = member(deref(n), tstr);
            lex_next_token();
        } else if (token_is("++") || token_is("--")) {
            m = node(NPOSTINC, n, 0);
            m->val = token_is("++") ? 1 : -1;
            if (isptr(n->ty))
                m->val *= n->ty->base->size;
            m->ty = n->ty;
            n = m;
            lex_next_token();
        } else
            return n;
    }
}
struct Node *primary(void)
{
    struct Node *n;
    struct Sym *s;
    int i;
    char name[256];
    if (accept_token("(")) {
        n = expr();
        expect_token(")");
        return n;
    }
    if (tk == KNUM) {
        n = num(tval);
        if (tuns)
            n->ty = tuint;
        lex_next_token();
        return n;
    }
    if (tk == KSTR) {
        int start = ndata;
        while (tk == KSTR) {
            if (ndata + tlen + 4 >= DATAMAX)
                error("data full");
            for (i = 0; i < tlen; i++)
                data[ndata++] = tstr[i];
            lex_next_token();
        }
        data[ndata++] = 0;
        n = node(NSTR, 0, 0);
        n->val = start;
        n->ty = newtype(TARR, ndata - start, tchar);
        ndata = roundup(ndata, 4);
        return n;
    }
    if (tk != KID)
        error("expression expected");
    for (i = 0; i <= tlen; i++)
        name[i] = tstr[i];
    lex_next_token();
    s = find(name);
    if (accept_token("(")) {
        struct Node *last = 0;
        if (!s)
            s = addglobal(name, SFUNC, tint);
        if (s->kind != SFUNC)
            error("function pointers unsupported");
        n = node(NCALL, 0, 0);
        n->sym = s;
        n->ty = s->ty;
        while (!accept_token(")")) {
            struct Node *a = node(NCAST, assign(), 0);
            a->ty = a->a->ty;
            if (last)
                last->next = a;
            else
                n->a = a;
            last = a;
            n->val++;
            accept_token(",");
        }
        return n;
    }
    if (!s) {
        msg(name);
        error(": undeclared");
    }
    if (s->kind == SENUM)
        return num(s->val);
    n = node(NVAR, 0, 0);
    n->sym = s;
    n->ty = s->ty;
    s->uses += 1;
    return n;
}
struct Node *unary(void)
{
    struct Node *n;
    struct Node *a;
    struct Type *t;
    char name[256];
    if (accept_token("-")) {
        a = unary();
        if (a->op == NNUM)
            return num(-a->val);
        n = node(NNEG, a, 0);
        n->ty = a->ty;
        if (a->ty->size < 4)
            n->ty = tint;
        return n;
    }
    if (accept_token("+"))
        return unary();
    if (accept_token("!"))
        return node(NNOT, unary(), 0);
    if (accept_token("~")) {
        a = unary();
        if (a->op == NNUM)
            return num(~a->val);
        n = node(NBNOT, a, 0);
        if (isuns(a->ty))
            n->ty = tuint;
        return n;
    }
    if (accept_token("*"))
        return deref(unary());
    if (accept_token("&")) {
        a = unary();
        if (a->op == NVAR)
            a->sym->addr = 1;
        n = node(NADDR, a, 0);
        n->ty = ptrto(a->ty);
        return n;
    }
    if (token_is("++") || token_is("--")) {
        int op = token_is("++") ? NADD : NSUB;
        lex_next_token();
        a = unary();
        n = node(NOPASSIGN, a, num(isptr(a->ty) ? a->ty->base->size : 1));
        n->val = op;
        n->ty = a->ty;
        return n;
    }
    if (accept_token("sizeof")) {
        if (accept_token("(")) {
            if (istype()) {
                t = declarator(basetype(), name);
                expect_token(")");
                return num(t->size);
            }
            a = expr();
            expect_token(")");
            a = postfix(a);
            return num(a->ty->size);
        }
        a = unary();
        return num(a->ty->size);
    }
    if (accept_token("(")) {
        if (istype()) {
            t = declarator(basetype(), name);
            expect_token(")");
            n = node(NCAST, unary(), 0);
            n->ty = t;
            return n;
        }
        n = expr();
        expect_token(")");
        return postfix(n);
    }
    return postfix(primary());
}
int level(void)
{
    if (tk != KPUNCT)
        return 0;
    if (token_is("*") || token_is("/") || token_is("%"))
        return 10;
    if (token_is("+") || token_is("-"))
        return 9;
    if (token_is("<<") || token_is(">>"))
        return 8;
    if (token_is("<") || token_is("<=") || token_is(">") || token_is(">="))
        return 7;
    if (token_is("==") || token_is("!="))
        return 6;
    if (token_is("&"))
        return 5;
    if (token_is("^"))
        return 4;
    if (token_is("|"))
        return 3;
    if (token_is("&&"))
        return 2;
    if (token_is("||"))
        return 1;
    return 0;
}
int binop(char *s)
{
    int c = s[0];
    if (c == '*')
        return NMUL;
    if (c == '/')
        return NDIV;
    if (c == '%')
        return NMOD;
    if (c == '+')
        return NADD;
    if (c == '-')
        return NSUB;
    if (c == '^')
        return NXOR;
    if (c == '&')
        return s[1] == '&' ? NLAND : NAND;
    if (c == '|')
        return s[1] == '|' ? NLOR : NOR;
    if (c == '=')
        return NEQ;
    if (c == '!')
        return NNE;
    if (s[1] == c)
        return c == '<' ? NSHL : NSHR;
    return s[1] == '=' ? NLE : NLT;
}
struct Node *climb(int min)
{
    struct Node *n = unary();
    struct Node *r;
    int l;
    int op;
    int gt;
    for (;;) {
        l = level();
        if (!l || l < min)
            return n;
        op = binop(tstr);
        gt = tstr[0] == '>' && tstr[1] != '>';
        lex_next_token();
        r = climb(l + 1);
        if (op == NLAND || op == NLOR)
            n = node(op, n, r);
        else if (op == NADD || op == NSUB)
            n = addsub(op, n, r);
        else if (gt)
            n = binary(op, r, n);
        else
            n = binary(op, n, r);
    }
}
struct Node *ternary(void)
{
    struct Node *n = climb(1);
    struct Node *c;
    if (!accept_token("?"))
        return n;
    c = node(NCOND, n, 0);
    c->b = expr();
    expect_token(":");
    c->c = ternary();
    c->ty = c->b->ty;
    if (c->ty->kind == TARR)
        c->ty = ptrto(c->ty->base);
    return c;
}
struct Node *assign(void)
{
    struct Node *n = ternary();
    struct Node *r;
    int op;
    int c;
    if (accept_token("=")) {
        r = node(NASSIGN, n, assign());
        r->ty = n->ty;
        if (n->ty->kind == TSTRUCT)
            error("struct copy unsupported");
        return r;
    }
    c = tstr[0];
    if (tk == KPUNCT && tlen == 0 && tstr[1] &&
        ((tstr[1] == '=' && c != '=' && c != '!' && c != '<' && c != '>') ||
         tstr[2] == '=')) {
        op = c == '<'   ? NSHL
             : c == '>' ? NSHR
             : c == '&' ? NAND
             : c == '|' ? NOR
                        : binop(tstr);
        lex_next_token();
        r = assign();
        if (isptr(n->ty))
            r = scaled(r, n->ty->base->size);
        r = node(NOPASSIGN, n, r);
        r->val = op;
        r->ty = n->ty;
        return r;
    }
    return n;
}
struct Node *expr(void)
{
    struct Node *n = assign();
    while (accept_token(",")) {
        n = node(NCOMMA, n, assign());
        n->ty = n->b->ty;
    }
    return n;
}
int constexpr_(void)
{
    struct Node *n = ternary();
    if (n->op == NCAST)
        n = n->a;
    if (n->op != NNUM)
        error("constant expected");
    return n->val;
}

/* statements and declarations */
struct Node *stmt(void);
void parse_local_declaration(struct Node **head, struct Node **tail)
{
    struct Type *b;
    struct Type *t;
    struct Sym *s;
    struct Node *v;
    struct Node *e;
    char name[256];
    if (token_is("static"))
        error("static locals unsupported");
    if (accept_token("typedef")) {
        b = basetype();
        t = declarator(b, name);
        s = newsym(name, STYPEDEF, t);
        s->next = locals;
        locals = s;
        expect_token(";");
        return;
    }
    b = basetype();
    while (!accept_token(";")) {
        t = declarator(b, name);
        s = newsym(name, SLOCAL, t);
        s->next = locals;
        locals = s;
        s->pnext = curfn->locals;
        curfn->locals = s;
        if (accept_token("=")) {
            if (t->kind == TARR || token_is("{"))
                error("local aggregate initializer unsupported");
            v = node(NVAR, 0, 0);
            v->sym = s;
            v->ty = t;
            s->uses += 1;
            e = node(NASSIGN, v, assign());
            e->ty = t;
            v = node(SEXPR, e, 0);
            if (*tail)
                (*tail)->next = v;
            else
                *head = v;
            *tail = v;
        }
        accept_token(",");
    }
}
struct Node *block(void)
{
    struct Node *n = node(SBLOCK, 0, 0);
    struct Node *head = 0;
    struct Node *tail = 0;
    struct Node *s;
    struct Sym *mark = locals;
    while (!accept_token("}")) {
        if (istype())
            parse_local_declaration(&head, &tail);
        else {
            s = stmt();
            if (tail)
                tail->next = s;
            else
                head = s;
            tail = s;
        }
    }
    locals = mark;
    n->a = head;
    return n;
}
int loopdepth;
struct Node *cursw;
struct Node *stmt(void)
{
    struct Node *n;
    struct Node *old;
    if (accept_token("{"))
        return block();
    if (accept_token(";"))
        return node(SBLOCK, 0, 0);
    if (accept_token("if")) {
        n = node(SIF, 0, 0);
        expect_token("(");
        n->a = expr();
        expect_token(")");
        n->b = stmt();
        if (accept_token("else"))
            n->c = stmt();
        return n;
    }
    if (accept_token("while")) {
        n = node(SFOR, 0, 0);
        expect_token("(");
        n->b = expr();
        expect_token(")");
        n->d = stmt();
        return n;
    }
    if (accept_token("for")) {
        n = node(SFOR, 0, 0);
        expect_token("(");
        {
            struct Sym *mark = locals;
            if (istype()) {
                struct Node *head = 0, *tail = 0;
                parse_local_declaration(&head, &tail); /* C99 for(int i=0;...) initializer */
                n->a = node(SBLOCK, head, 0);
            } else {
                if (!token_is(";"))
                    n->a = node(SEXPR, expr(), 0);
                expect_token(";");
            }
            if (!token_is(";"))
                n->b = expr();
            expect_token(";");
            if (!token_is(")"))
                n->c = node(SEXPR, expr(), 0);
            expect_token(")");
            n->d = stmt();
            locals = mark; /* for-scope local names do not escape the loop */
        }
        return n;
    }
    if (accept_token("do")) {
        n = node(SDO, 0, 0);
        n->d = stmt();
        expect_token("while");
        expect_token("(");
        n->b = expr();
        expect_token(")");
        expect_token(";");
        return n;
    }
    if (accept_token("return")) {
        n = node(SRET, 0, 0);
        if (!token_is(";"))
            n->a = expr();
        expect_token(";");
        return n;
    }
    if (accept_token("break")) {
        expect_token(";");
        return node(SBREAK, 0, 0);
    }
    if (accept_token("continue")) {
        expect_token(";");
        return node(SCONT, 0, 0);
    }
    if (accept_token("switch")) {
        n = node(SSWITCH, 0, 0);
        expect_token("(");
        n->a = expr();
        expect_token(")");
        old = cursw;
        cursw = n;
        n->d = stmt();
        cursw = old;
        return n;
    }
    if (token_is("case") || token_is("default")) {
        if (!cursw)
            error("case outside switch");
        if (accept_token("case")) {
            n = node(SCASE, 0, 0);
            n->val = constexpr_();
            n->c = cursw->c;
            cursw->c = n;
        } else {
            lex_next_token();
            n = node(SDEFAULT, 0, 0);
            cursw->b = n;
        }
        expect_token(":");
        return n;
    }
    n = node(SEXPR, expr(), 0);
    expect_token(";");
    return n;
}
void store(int off, int v, int size)
{
    int i;
    for (i = 0; i < size; i++)
        data[off + (size == 4 ? 3 - i : size - 1 - i)] = (v >> (8 * i)) & 255;
}
void ginit(struct Type *t, int off)
{
    struct Node *n;
    int i;
    struct Sym *m;
    if (t->kind == TARR && tk == KSTR && t->base->size == 1) {
        for (i = 0; i <= tlen && i < t->size; i++)
            data[off + i] = tstr[i];
        lex_next_token();
        return;
    }
    if (accept_token("{")) {
        m = t->members;
        i = 0;
        while (!accept_token("}")) {
            if (t->kind == TARR)
                ginit(t->base, off + i++ * t->base->size);
            else {
                ginit(m->ty, off + m->off);
                m = m->next;
            }
            accept_token(",");
        }
        return;
    }
    n = ternary();
    if (n->op == NCAST)
        n = n->a;
    if (n->op == NNUM)
        store(off, n->val, t->size);
    else if (n->op == NSTR) {
        store(off, n->val, 4);
        if (nreloc >= 3000)
            error("too many relocs");
        relocs[nreloc++] = off;
    } else
        error("bad global initializer");
}
int countinit(void)
{
    /* number of elements in a brace or string initializer, by look-ahead */
    char *sp = p;
    int sd = depth;
    int sl = line;
    int n = 0;
    int lvl = 0;
    int item = 0;
    if (tk == KSTR)
        return tlen + 1;
    lex_next_token();
    while (tk != KEOF) {
        if (!lvl && token_is("}"))
            break;
        if (!lvl && token_is(","))
            item = 0;
        else {
            if (!item) {
                n++;
                item = 1;
            }
            if (token_is("{") || token_is("("))
                lvl++;
            if (token_is("}") || token_is(")"))
                lvl--;
        }
        lex_next_token();
    }
    p = sp;
    depth = sd;
    line = sl;
    tk = KPUNCT;
    tstr[0] = '{';
    tstr[1] = 0;
    return n;
}
void parse_top_level_declaration(void)
{
    struct Type *b;
    struct Type *t;
    struct Sym *s;
    struct Sym *last;
    char name[256];
    char pn[256];
    int td;
    int ext;
    td = accept_token("typedef");
    ext = token_is("extern");
    b = basetype();
    while (!accept_token(";")) {
        t = declarator(b, name);
        if (td) {
            addglobal(name, STYPEDEF, t);
            accept_token(",");
            continue;
        }
        if (accept_token("(")) {
            s = lookin(globals, name);
            if (!s)
                s = addglobal(name, SFUNC, t);
            s->ty = t;
            locals = 0;
            s->locals = 0;
            s->params = 0;
            last = 0;
            curfn = s;
            while (!accept_token(")")) {
                struct Type *pt;
                struct Sym *v;
                if (accept_token("..."))
                    error("varargs unsupported");
                pt = basetype();
                if (pt == tvoid && token_is(")"))
                    continue;
                pt = declarator(pt, pn);
                if (pt->kind == TARR)
                    pt = ptrto(pt->base);
                v = newsym(pn, SLOCAL, pt);
                v->next = locals;
                locals = v;
                if (last)
                    last->pnext = v;
                else
                    s->params = v;
                last = v;
                accept_token(",");
            }
            if (accept_token("{")) {
                s->body = block();
                locals = 0;
                return;
            }
            locals = 0;
            accept_token(",");
            continue;
        }
        s = lookin(globals, name);
        if (!s) {
            s = addglobal(name, SGLOBAL, t);
            s->val = ext;
            if (accept_token("=")) {
                if (t->kind == TARR && !t->size) {
                    t->size = countinit() * t->base->size;
                }
                ndata = roundup(ndata, 4);
                s->off = ndata;
                ndata += t->size;
                if (ndata >= DATAMAX)
                    error("data full");
                s->val = 2;
                ginit(t, s->off);
            }
        } else if (accept_token("="))
            error("redefinition");
        accept_token(",");
    }
}

/* ========================================================================
 * SH4 machine encoder: every emit_instruction_word writes exactly one
 * 16-bit big-endian instruction. Constants use PC-relative materialization
 * when they cannot fit an 8-bit immediate. R0 is the expression accumulator;
 * R1 is the secondary operand. PR and R8-R14 follow the private SON5H ABI.
 * ======================================================================== */
void patch_instruction_word(int at, int v)
{
    code[at] = (v >> 8) & 255;
    code[at + 1] = v & 255;
}
void emit_instruction_word(int v)
{
    if (pc + 2 >= CODEMAX)
        error("code full");
    patch_instruction_word(pc, v);
    pc += 2;
}
void emit_register_instruction(int base, int n, int m)
{
    emit_instruction_word(base | (n << 8) | (m << 4));
}
void emit_move_register(int n, int m)
{
    emit_register_instruction(0x6003, n, m);
}
void emit_move_immediate(int n, int v)
{
    emit_instruction_word(0xE000 | (n << 8) | (v & 255));
}
void emit_add_immediate(int n, int v)
{
    emit_instruction_word(0x7000 | (n << 8) | (v & 255));
}
void emit_push_register(int r)
{
    emit_register_instruction(0x2006, 15, r);
}
void emit_pop_register(int r)
{
    emit_register_instruction(0x6006, r, 15);
}
void emit_nop(void)
{
    emit_instruction_word(0x0009);
}
void emit_integer_constant(int r, int v)
{
    int lo;
    if (v >= -128 && v <= 127) {
        emit_move_immediate(r, v);
        return;
    }
    lo = v & 255;
    if (lo > 127)
        lo -= 256;
    emit_integer_constant(r, (v - lo) >> 8);
    emit_instruction_word(0x4018 | (r << 8));
    if (lo)
        emit_add_immediate(r, lo);
}
void emit_24bit_displacement(int at, int r, int v)
{
    /* always 5 instructions, patchable */
    int b0 = v & 255;
    int b1;
    int b2;
    if (b0 > 127)
        b0 -= 256;
    v = (v - b0) >> 8;
    b1 = v & 255;
    if (b1 > 127)
        b1 -= 256;
    v = (v - b1) >> 8;
    b2 = v & 255;
    patch_instruction_word(at, 0xE000 | (r << 8) | b2);
    patch_instruction_word(at + 2, 0x4018 | (r << 8));
    patch_instruction_word(at + 4, 0x7000 | (r << 8) | (b1 & 255));
    patch_instruction_word(at + 6, 0x4018 | (r << 8));
    patch_instruction_word(at + 8, 0x7000 | (r << 8) | (b0 & 255));
}
void emit_add_constant(int r, int v)
{
    if (!v)
        return;
    if (v >= -128 && v <= 127)
        emit_add_immediate(r, v);
    else {
        emit_integer_constant(3, v);
        emit_register_instruction(0x300C, r, 3);
    }
}

/* Branch relaxation is iterative because extending one branch changes the
 * offset of later labels. Each function is re-emitted until short/medium/far
 * branch encodings stabilize. kind=0 unconditional; 1 on T; 2 on !T.
 * A SH4 conditional branch has an 8-bit displacement; BRA has 12 bits;
 * farther transfers materialize an offset and use BRAF with a delay slot.
 */
int labpos[NJ];
int nlab;
int jlong[NJ];
int jat[NJ];
int jlab[NJ];
int jkind[NJ];
int njmp;
int new_branch_label(void)
{
    if (nlab >= NJ)
        error("function too big");
    return nlab++;
}
void place_branch_label(int l)
{
    labpos[l] = pc;
}
void emit_branch(int kind, int l)
{
    int j = njmp++;
    int i;
    if (j >= NJ)
        error("function too big");
    jat[j] = pc;
    jlab[j] = l;
    jkind[j] = kind;
    if (!jlong[j]) {
        if (kind)
            emit_instruction_word(0);
        else {
            emit_instruction_word(0);
            emit_nop();
        }
        return;
    }
    if (kind)
        emit_instruction_word(0);
    if (jlong[j] == 1) {
        if (kind) {
            emit_instruction_word(0);
            emit_nop();
        }
        return;
    }
    for (i = 0; i < 5; i++)
        emit_instruction_word(0);
    emit_instruction_word(0x0123 & 0xF0FF);
    emit_nop();
}
int relax_branch_displacements(void)
{
    int j;
    int d;
    int at;
    int k;
    int changed = 0;
    for (j = 0; j < njmp; j++) {
        at = jat[j];
        k = jkind[j];
        if (!jlong[j]) {
            d = (labpos[jlab[j]] - at - 4) >> 1;
            if (k) {
                if (d < -128 || d > 127) {
                    jlong[j] = 1;
                    changed = 1;
                } else
                    patch_instruction_word(at, (k == 1 ? 0x8900 : 0x8B00) | (d & 255));
            } else {
                if (d < -2048 || d > 2047) {
                    jlong[j] = 1;
                    changed = 1;
                } else
                    patch_instruction_word(at, 0xA000 | (d & 4095));
            }
            continue;
        }
        if (jlong[j] == 1) {
            if (k) {
                patch_instruction_word(at, (k == 1 ? 0x8B00 : 0x8900) | 1);
                at += 2;
            }
            d = (labpos[jlab[j]] - at - 4) >> 1;
            if (d < -2048 || d > 2047) {
                jlong[j] = 2;
                changed = 1;
            } else
                patch_instruction_word(at, 0xA000 | (d & 4095));
            continue;
        }
        if (k) {
            patch_instruction_word(at, (k == 1 ? 0x8B00 : 0x8900) | 6);
            at += 2;
        }
        emit_24bit_displacement(at, 1, labpos[jlab[j]] - (at + 14));
        patch_instruction_word(at + 10, 0x0123); /* braf r1 */
    }
    return changed;
}

/* ========================================================================
 * AST-to-SH4 lowering. Leaf detection and R0/R1 operand ordering avoid
 * unnecessary spills; direct register-based field access and comparison/
 * branch fusion are intentional code-size/runtime optimizations.
 * The full shecc SSA/VIR optimizer is NOT called from this core.
 * ======================================================================== */
int callat[NCALLS];
struct Sym *callfn[NCALLS];
int ncall;
int brklab;
int cntlab;
int retlab;
struct Sym *fdiv;
int divpos;
int udivpos;
int log2_if_power_of_two(int v)
{
    int i;
    for (i = 1; i < 31; i++)
        if (v == 1 << i)
            return i;
    return 0;
}

/* shift r0 left (n > 0) or logically right (n < 0) by a constant; shld handles
 * any amount
 */
void emit_constant_shift(int n)
{
    if (n == 1)
        emit_instruction_word(0x4000);
    else if (n == 2)
        emit_instruction_word(0x4008);
    else if (n == -1)
        emit_instruction_word(0x4001);
    else if (n == -2)
        emit_instruction_word(0x4009);
    else {
        emit_move_immediate(1, n);
        emit_register_instruction(0x400D, 0, 1);
    }
}
void emit_expression(struct Node *n);
void emit_boolean_branch(struct Node *n, int when, int lab);
void emit_symbol_call(struct Sym *s)
{
    if (ncall >= 8000)
        error("too many calls");
    callat[ncall] = pc;
    callfn[ncall++] = s;
    pc += 10;
    emit_instruction_word(0x0103);
    emit_nop(); /* bsrf r1 */
}
void emit_typed_load(struct Type *t, int r, int a)
{
    if (t->kind == TARR || t->kind == TSTRUCT) {
        if (r != a)
            emit_move_register(r, a);
        return;
    }
    if (t->size == 1) {
        emit_register_instruction(0x6000, r, a);
        if (t->uns)
            emit_register_instruction(0x600C, r, r);
    } else if (t->size == 2) {
        emit_register_instruction(0x6001, r, a);
        if (t->uns)
            emit_register_instruction(0x600D, r, r);
    } else
        emit_register_instruction(0x6002, r, a);
}
void emit_integer_extension(struct Type *t, int r)
{
    if (t->size == 1 && t->kind == TCHAR)
        emit_register_instruction(t->uns ? 0x600C : 0x600E, r, r);
    else if (t->size == 2 && t->kind == TSHORT)
        emit_register_instruction(t->uns ? 0x600D : 0x600F, r, r);
}
void emit_typed_store(struct Type *t, int a, int v)
{
    emit_register_instruction(t->size == 1 ? 0x2000 : t->size == 2 ? 0x2001 : 0x2002, a, v);
}
void emit_stack_address(int r, int off)
{
    emit_move_register(r, 13);
    emit_add_constant(r, off);
}
int has_register_local(struct Node *n)
{
    return n->op == NVAR && n->sym->kind == SLOCAL && n->sym->reg;
}
void emit_lvalue_address(struct Node *n)
{
    if (n->op == NVAR) {
        if (n->sym->kind == SLOCAL) {
            if (n->sym->reg)
                error("internal: address of register");
            emit_stack_address(0, n->sym->off);
        } else if (n->sym->kind == SGLOBAL) {
            emit_integer_constant(0, n->sym->off);
            emit_register_instruction(0x300C, 0, 14);
        } else
            error("not an lvalue");
    } else if (n->op == NDEREF)
        emit_expression(n->a);
    else if (n->op == NMEMBER) {
        emit_lvalue_address(n->a);
        emit_add_constant(0, n->val);
    } else if (n->op == NSTR) {
        emit_integer_constant(0, n->val);
        emit_register_instruction(0x300C, 0, 14);
    } else
        error("not an lvalue");
}
int is_scalar_type(struct Type *t)
{
    return t->kind != TARR && t->kind != TSTRUCT;
}
/* p->field where p lives in a register and the field fits mov.l @(disp,Rm) */
int has_fast_register_field(struct Node *n)
{
    return n->op == NMEMBER && n->a->op == NDEREF && has_register_local(n->a->a) &&
           is_scalar_type(n->ty) && n->ty->size == 4 && n->val < 64 && !(n->val & 3);
}
/* leaf operands can be loaded into any register without disturbing others */
int is_simple_operand(struct Node *n)
{
    if (n->op == NNUM)
        return 1;
    if (n->op == NCAST && n->ty->size == 4)
        return is_simple_operand(n->a);
    if (n->op == NDEREF)
        return has_register_local(n->a) && is_scalar_type(n->ty);
    if (has_fast_register_field(n))
        return 1;
    if (n->op != NVAR)
        return 0;
    if (has_register_local(n))
        return 1;
    return n->sym->kind == SLOCAL && n->ty->size == 4 &&
           n->ty->kind != TSTRUCT && n->ty->kind != TARR && n->sym->off < 64;
}
void emit_simple_operand(struct Node *n, int r)
{
    if (n->op == NNUM)
        emit_integer_constant(r, n->val);
    else if (n->op == NCAST)
        emit_simple_operand(n->a, r);
    else if (n->op == NDEREF)
        emit_typed_load(n->ty, r, n->a->sym->reg);
    else if (n->op == NMEMBER)
        emit_instruction_word(0x5000 | (r << 8) | (n->a->a->sym->reg << 4) | (n->val >> 2));
    else if (n->sym->reg)
        emit_move_register(r, n->sym->reg);
    else
        emit_instruction_word(0x5000 | (r << 8) | (13 << 4) | (n->sym->off >> 2));
}
/* a -> r0, b -> r1 */
void emit_binary_operands(struct Node *a, struct Node *b)
{
    if (is_simple_operand(b)) {
        emit_expression(a);
        emit_simple_operand(b, 1);
    } else if (is_simple_operand(a)) {
        emit_expression(b);
        emit_move_register(1, 0);
        emit_simple_operand(a, 0);
    } else {
        emit_expression(b);
        emit_push_register(0);
        emit_expression(a);
        emit_pop_register(1);
    }
}
void emit_binary_arithmetic(int op, int u)
{
    if (op == NADD)
        emit_register_instruction(0x300C, 0, 1);
    else if (op == NSUB)
        emit_register_instruction(0x3008, 0, 1);
    else if (op == NMUL) {
        emit_register_instruction(0x0007, 0, 1);
        emit_instruction_word(0x001A);
    } else if (op == NAND)
        emit_register_instruction(0x2009, 0, 1);
    else if (op == NOR)
        emit_register_instruction(0x200B, 0, 1);
    else if (op == NXOR)
        emit_register_instruction(0x200A, 0, 1);
    else if (op == NSHL)
        emit_register_instruction(0x400D, 0, 1);
    else if (op == NSHR) {
        emit_register_instruction(0x600B, 1, 1);
        emit_register_instruction(u ? 0x400D : 0x400C, 0, 1);
    } else {
        emit_move_register(4, 0);
        emit_move_register(5, 1);
        emit_symbol_call(0);
        callfn[ncall - 1] = 0;
        if (u)
            callat[ncall - 1] |= 0x1000000;
        if (op == NMOD)
            emit_move_register(0, 2);
    }
}
/* sets T from comparison; returns the T value meaning "true" */
int emit_comparison_flags(struct Node *n)
{
    int u = n->val;
    if ((n->op == NEQ || n->op == NNE) && n->b->op == NNUM &&
        n->b->val >= -128 && n->b->val <= 127) {
        emit_expression(n->a);
        emit_instruction_word(0x8800 | (n->b->val & 255));
        return n->op == NEQ;
    }
    emit_binary_operands(n->a, n->b);
    if (n->op == NEQ || n->op == NNE) {
        emit_register_instruction(0x3000, 0, 1);
        return n->op == NEQ;
    }
    if (n->op == NLT) {
        emit_register_instruction(u ? 0x3002 : 0x3003, 0, 1);
        return 0;
    } /* !(a >= b) */
    emit_register_instruction(u ? 0x3006 : 0x3007, 0, 1);
    return 0; /* !(a > b) */
}
void emit_boolean_branch(struct Node *n, int when, int lab)
{
    int t;
    int skip;
    if (n->op >= NEQ && n->op <= NLE) {
        t = emit_comparison_flags(n);
        emit_branch((t == when) ? 1 : 2, lab);
        return;
    }
    if (n->op == NNOT) {
        emit_boolean_branch(n->a, !when, lab);
        return;
    }
    if (n->op == NLAND || n->op == NLOR) {
        if ((n->op == NLOR) == when) {
            emit_boolean_branch(n->a, when, lab);
            emit_boolean_branch(n->b, when, lab);
        } else {
            skip = new_branch_label();
            emit_boolean_branch(n->a, !when, skip);
            emit_boolean_branch(n->b, when, lab);
            place_branch_label(skip);
        }
        return;
    }
    if (n->op == NNUM) {
        if ((n->val != 0) == when)
            emit_branch(0, lab);
        return;
    }
    emit_expression(n);
    emit_register_instruction(0x2008, 0, 0);
    emit_branch(when ? 2 : 1, lab);
}
void emit_function_call(struct Node *n)
{
    struct Node *args[16];
    struct Node *a;
    int i;
    int c = 0;
    for (a = n->a; a; a = a->next) {
        if (c >= 16)
            error("too many args");
        args[c++] = a->a;
    }
    if (c <= 4) {
        int simple = 1;
        for (i = 0; i < c; i++)
            if (!is_simple_operand(args[i]))
                simple = 0;
        if (simple) {
            for (i = 0; i < c; i++)
                emit_simple_operand(args[i], 4 + i);
            emit_symbol_call(n->sym);
            return;
        }
    }
    for (i = c - 1; i >= 0; i--) {
        emit_expression(args[i]);
        emit_push_register(0);
    }
    for (i = 0; i < c && i < 4; i++)
        emit_pop_register(4 + i);
    emit_symbol_call(n->sym);
    if (c > 4)
        emit_add_constant(15, 4 * (c - 4));
}
void emit_expression(struct Node *n)
{
    int l1;
    int l2;
    int t;
    struct Type *ty;
    switch (n->op) {
    case NNUM:
        emit_integer_constant(0, n->val);
        break;
    case NSTR:
        emit_lvalue_address(n);
        break;
    case NVAR:
        if (has_register_local(n))
            emit_move_register(0, n->sym->reg);
        else if (is_simple_operand(n))
            emit_simple_operand(n, 0);
        else {
            emit_lvalue_address(n);
            emit_typed_load(n->ty, 0, 0);
        }
        break;
    case NDEREF:
        if (is_simple_operand(n))
            emit_simple_operand(n, 0);
        else {
            emit_expression(n->a);
            emit_typed_load(n->ty, 0, 0);
        }
        break;
    case NMEMBER:
        if (has_fast_register_field(n))
            emit_simple_operand(n, 0);
        else {
            emit_lvalue_address(n);
            emit_typed_load(n->ty, 0, 0);
        }
        break;
    case NADDR:
        emit_lvalue_address(n->a);
        break;
    case NCAST:
        emit_expression(n->a);
        emit_integer_extension(n->ty, 0);
        break;
    case NCOMMA:
        emit_expression(n->a);
        emit_expression(n->b);
        break;
    case NNEG:
        emit_expression(n->a);
        emit_register_instruction(0x600B, 0, 0);
        break;
    case NBNOT:
        emit_expression(n->a);
        emit_register_instruction(0x6007, 0, 0);
        break;
    case NNOT:
        emit_expression(n->a);
        emit_register_instruction(0x2008, 0, 0);
        emit_instruction_word(0x0029);
        break;
    case NASSIGN:
        if (has_register_local(n->a)) {
            emit_expression(n->b);
            emit_integer_extension(n->ty, 0);
            emit_move_register(n->a->sym->reg, 0);
        } else if (is_simple_operand(n->b)) {
            emit_lvalue_address(n->a);
            emit_simple_operand(n->b, 1);
            emit_typed_store(n->ty, 0, 1);
            emit_move_register(0, 1);
            emit_integer_extension(n->ty, 0);
        } else {
            emit_lvalue_address(n->a);
            emit_push_register(0);
            emit_expression(n->b);
            emit_pop_register(1);
            emit_typed_store(n->ty, 1, 0);
            emit_integer_extension(n->ty, 0);
        }
        break;
    case NOPASSIGN:
    case NPOSTINC:
        ty = n->a->ty;
        if (has_register_local(n->a)) {
            t = n->a->sym->reg;
            if (n->op == NPOSTINC) {
                emit_move_register(0, t);
                emit_add_constant(t, n->val);
                emit_integer_extension(ty, t);
            } else {
                if (is_simple_operand(n->b)) {
                    emit_move_register(0, t);
                    emit_simple_operand(n->b, 1);
                } else {
                    emit_expression(n->b);
                    emit_move_register(1, 0);
                    emit_move_register(0, t);
                }
                emit_binary_arithmetic(n->val, isuns(ty) || (isuns(n->b->ty) && n->val != NSHR));
                emit_integer_extension(ty, 0);
                emit_move_register(t, 0);
            }
        } else if (n->op == NPOSTINC) {
            emit_lvalue_address(n->a);
            emit_move_register(2, 0);
            emit_typed_load(ty, 0, 2);
            emit_move_register(1, 0);
            emit_add_constant(1, n->val);
            emit_typed_store(ty, 2, 1);
        } else {
            emit_lvalue_address(n->a);
            emit_push_register(0);
            emit_expression(n->b);
            emit_move_register(1, 0);
            emit_register_instruction(0x6002, 2, 15);
            emit_typed_load(ty, 0, 2);
            emit_binary_arithmetic(n->val, isuns(ty) || (isuns(n->b->ty) && n->val != NSHR));
            emit_pop_register(1);
            emit_typed_store(ty, 1, 0);
            emit_integer_extension(ty, 0);
        }
        break;
    case NCALL:
        emit_function_call(n);
        break;
    case NCOND:
        l1 = new_branch_label();
        l2 = new_branch_label();
        emit_boolean_branch(n->a, 0, l1);
        emit_expression(n->b);
        emit_branch(0, l2);
        place_branch_label(l1);
        emit_expression(n->c);
        place_branch_label(l2);
        break;
    case NEQ:
    case NNE:
    case NLT:
    case NLE:
        t = emit_comparison_flags(n);
        emit_instruction_word(0x0029);
        if (!t)
            emit_instruction_word(0xCA01);
        break;
    case NLAND:
    case NLOR:
        l1 = new_branch_label();
        l2 = new_branch_label();
        emit_boolean_branch(n, 0, l1);
        emit_move_immediate(0, 1);
        emit_branch(0, l2);
        place_branch_label(l1);
        emit_move_immediate(0, 0);
        place_branch_label(l2);
        break;
    default:
        if (n->b->op == NNUM && (n->op == NADD || n->op == NSUB)) {
            t = n->op == NADD ? n->b->val : -n->b->val;
            if (t >= -128 && t <= 127) {
                emit_expression(n->a);
                if (t)
                    emit_add_immediate(0, t);
                break;
            }
        }
#ifdef SH4CC_ADVANCED
        if (sh4cc_optimization_level >= 2 && n->b->op == NNUM &&
            (t = log2_if_power_of_two(n->b->val)) > 0) {
#else
        if (n->b->op == NNUM && (t = log2_if_power_of_two(n->b->val)) > 0) {
#endif
            if (n->op == NMUL) {
                emit_expression(n->a);
                emit_constant_shift(t);
                break;
            }
            if (n->op == NDIV && n->val) {
                emit_expression(n->a);
                emit_constant_shift(-t);
                break;
            }
            if (n->op == NMOD && n->val && n->b->val <= 128) {
                emit_expression(n->a);
                emit_integer_constant(1, n->b->val - 1);
                emit_register_instruction(0x2009, 0, 1);
                break;
            }
        }
        emit_binary_operands(n->a, n->b);
        emit_binary_arithmetic(n->op, n->val || (n->ty->kind == TPTR && n->op == NSHR));
    }
}
void emit_statement(struct Node *n)
{
    int l1;
    int l2;
    int l3;
    int ob;
    int oc;
    struct Node *s;
    if (!n)
        return;
    switch (n->op) {
    case SEXPR:
        emit_expression(n->a);
        break;
    case SBLOCK:
        for (s = n->a; s; s = s->next)
            emit_statement(s);
        break;
    case SIF:
        l1 = new_branch_label();
        emit_boolean_branch(n->a, 0, l1);
        emit_statement(n->b);
        if (n->c) {
            l2 = new_branch_label();
            emit_branch(0, l2);
            place_branch_label(l1);
            emit_statement(n->c);
            place_branch_label(l2);
        } else
            place_branch_label(l1);
        break;
    case SFOR:
    case SDO:
        ob = brklab;
        oc = cntlab;
        l1 = new_branch_label();
        l2 = new_branch_label();
        l3 = new_branch_label();
        brklab = l2;
        cntlab = l3;
        emit_statement(n->a);
        if (n->op == SFOR)
            emit_branch(0, n->b ? new_branch_label() : l1);
        l3 = n->op == SFOR && n->b ? nlab - 1 : -1;
        place_branch_label(l1);
        emit_statement(n->d);
        place_branch_label(cntlab);
        emit_statement(n->c);
        if (l3 >= 0)
            place_branch_label(l3);
        if (n->op == SFOR && !n->b) {
            emit_branch(0, l1);
        } else
            emit_boolean_branch(n->b, 1, l1);
        place_branch_label(l2);
        brklab = ob;
        cntlab = oc;
        break;
    case SSWITCH:
        ob = brklab;
        brklab = new_branch_label();
        emit_expression(n->a);
        for (s = n->c; s; s = s->c) {
            s->val = s->val;
            s->ty = tint;
            s->sym = 0;
            l1 = new_branch_label();
            s->d = num(l1);
            if (s->val >= -128 && s->val <= 127)
                emit_instruction_word(0x8800 | (s->val & 255));
            else {
                emit_integer_constant(1, s->val);
                emit_register_instruction(0x3000, 0, 1);
            }
            emit_branch(1, l1);
        }
        if (n->b) {
            l1 = new_branch_label();
            n->b->d = num(l1);
            emit_branch(0, l1);
        } else
            emit_branch(0, brklab);
        emit_statement(n->d);
        place_branch_label(brklab);
        brklab = ob;
        break;
    case SCASE:
    case SDEFAULT:
        place_branch_label(n->d->val);
        break;
    case SRET:
        if (n->a) {
            emit_expression(n->a);
            emit_integer_extension(curfn->ty, 0);
        }
        emit_branch(0, retlab);
        break;
    case SBREAK:
        emit_branch(0, brklab);
        break;
    case SCONT:
        emit_branch(0, cntlab);
        break;
    }
}
/* Per-function greedy local register allocation:
 * choose up to five most-referenced, address-not-taken scalar locals for
 * callee-saved R8..R12 (O1/O2 only). Remaining locals are in the R13 frame.
 * Calling conventions, PR preservation and the delay slot are explicit.
 */
void emit_function(struct Sym *f)
{
    struct Sym *v;
    struct Sym *best;
    int r;
    int frame = 0;
    int i;
    int start;
    int cs;
    int saved;
    int np = 0;
    curfn = f;
    f->off = pc;
    for (v = f->params; v; v = v->pnext)
        np++;
    /* register allocation: most used scalar, non-address-taken variables */
    for (r = 8; r <= 12; r++) {
#ifdef SH4CC_ADVANCED
        if (sh4cc_optimization_level == 0)
            break;
#endif
        best = 0;
        for (i = 0; i < 2; i++)
            for (v = i ? f->locals : f->params; v; v = v->pnext)
                if (!v->reg && !v->addr && v->uses > 1 && v->ty->kind != TARR &&
                    v->ty->kind != TSTRUCT && (!best || v->uses > best->uses))
                    best = v;
        if (!best)
            break;
        best->reg = r;
    }
    saved = r - 8;
    for (i = 0; i < 2; i++)
        for (v = i ? f->locals : f->params; v; v = v->pnext)
            if (!v->reg) {
                int sz = roundup(v->ty->size, 4);
                v->off = frame;
                frame += sz;
            }
    start = pc;
    cs = ncall;
    for (i = 0; i < NJ; i++)
        jlong[i] = 0;
    do {
        pc = start;
        ncall = cs;
        nlab = 0;
        njmp = 0;
        retlab = new_branch_label();
        emit_push_register(13);
        for (i = 0; i < saved; i++)
            emit_push_register(8 + i);
        emit_instruction_word(0x4F22); /* sts.l pr,@-r15 */
        emit_add_constant(15, -frame);
        emit_move_register(13, 15);
        i = 0;
        for (v = f->params; v; v = v->pnext) {
            if (i < 4) {
                if (v->reg) {
                    emit_move_register(v->reg, 4 + i);
                    emit_integer_extension(v->ty, v->reg);
                } else {
                    emit_stack_address(0, v->off);
                    emit_typed_store(v->ty, 0, 4 + i);
                }
            } else {
                emit_stack_address(0, frame + 4 * (saved + 2) + 4 * (i - 4));
                emit_register_instruction(0x6002, 1, 0);
                if (v->reg) {
                    emit_move_register(v->reg, 1);
                    emit_integer_extension(v->ty, v->reg);
                } else {
                    emit_stack_address(0, v->off);
                    emit_typed_store(v->ty, 0, 1);
                }
            }
            i++;
        }
        emit_statement(f->body);
        place_branch_label(retlab);
        emit_move_register(15, 13);
        emit_add_constant(15, frame);
        emit_instruction_word(0x4F26); /* lds.l @r15+,pr */
        for (i = saved - 1; i >= 0; i--)
            emit_pop_register(8 + i);
        emit_instruction_word(0x000B);
        emit_pop_register(13); /* delay slot */
    } while (relax_branch_displacements());
}
/* SH4 has no full-width integer DIV instruction. Emit a 32-step DIV1-based
 * signed or unsigned helper that returns quotient R0 and remainder R2.
 * Both helpers are currently emitted unconditionally; demand-driven helper
 * emission is a worthwhile next code-size optimization.
 */
void emit_division_runtime(int u)
{
    /* r4 / r5 -> r0 = quotient, r2 = remainder */
    int i;
    if (!u) {
        emit_move_register(6, 4);
        emit_register_instruction(0x200A, 6, 5); /* r6 sign of q */
        emit_move_register(7, 4);        /* r7 sign of r */
        emit_instruction_word(0x4415);
        emit_instruction_word(0x8900);
        emit_instruction_word(0x644B); /* cmp/pl r4; bt +0; neg r4 */
        emit_instruction_word(0x4515);
        emit_instruction_word(0x8900);
        emit_instruction_word(0x655B);
    }
    emit_move_register(0, 4);
    emit_move_immediate(1, 0);
    emit_instruction_word(0x0019); /* div0u */
    for (i = 0; i < 32; i++) {
        emit_instruction_word(0x4024);
        emit_register_instruction(0x3004, 1, 5);
    }
    emit_instruction_word(0x4024);
    emit_register_instruction(0x0007, 0, 5);
    emit_instruction_word(0x021A);
    emit_move_register(1, 4);
    emit_register_instruction(0x3008, 1, 2);
    emit_move_register(2, 1);
    if (!u) {
        emit_instruction_word(0x4611);
        emit_instruction_word(0x8900);
        emit_instruction_word(0x600B); /* cmp/pz r6; bt; neg r0 */
        emit_instruction_word(0x4711);
        emit_instruction_word(0x8900);
        emit_instruction_word(0x622B);
    }
    emit_instruction_word(0x000B);
    emit_nop();
}
int syscallno(char *s)
{
#ifdef SH4CC_ADVANCED
    /* Toybox services require EDL API imports, not SON5H simulator TRAPA. */
    return 0;
#else
    if (seq(s, "exit"))
        return 1;
    if (seq(s, "read"))
        return 3;
    if (seq(s, "write"))
        return 4;
    if (seq(s, "open"))
        return 5;
    if (seq(s, "close"))
        return 6;
    return 0;
#endif
}
/* Compilation driver: lex and parse declarations, lay out global data/BSS,
 * emit startup and the main entry, emit functions, then division helpers.
 * Finally resolve all function calls and fix up the data-base address.
 * Errors are delivered to the EDL shell by the integration adapter.
 */
void compile(void)
{
    struct Sym *s;
    struct Sym *m;
    int entry;
    int i;
    int at;
    int dpatch;
    int bssbase;
    int codelen;
    int j;
    int mova_at;
    lex_next_token();
    while (tk != KEOF)
        parse_top_level_declaration();
    ndata = roundup(ndata, 4);
    bssbase = ndata;
    for (s = globals; s; s = s->next)
        if (s->kind == SGLOBAL && s->val != 2) {
            bssbase = roundup(bssbase, 4);
            s->off = bssbase;
            bssbase += s->ty->size;
        }
    m = lookin(globals, "main");
    if (!m || !m->body)
        error("no main");
    /* startup: r14 = data base, apply relocations, exit(main(argc, argv)) */
    entry = pc;
#ifdef SH4CC_ADVANCED
    emit_push_register(14);
    emit_push_register(8);
    emit_push_register(9);
    emit_instruction_word(0x4F22); /* save R14/R8/R9/PR */
#endif
    mova_at = pc;
    emit_instruction_word(0xC700);
    emit_move_register(14, 0); /* mova @(0,pc),r0 -> 4 */
    dpatch = pc;
    pc += 10;
    emit_register_instruction(0x300C, 14, 1);
    emit_move_register(8, 4);
    emit_move_register(9, 5);
    /* zero bss */
    bssbase = roundup(bssbase, 4);
    emit_integer_constant(0, ndata);
    emit_register_instruction(0x300C, 0, 14);
    emit_integer_constant(1, bssbase);
    emit_register_instruction(0x300C, 1, 14);
    emit_move_immediate(2, 0);
    emit_register_instruction(0x3002, 0, 1);
    emit_instruction_word(0x8903);
    emit_register_instruction(0x2002, 0, 2);
    emit_add_immediate(0, 4);
    emit_instruction_word(0xAFFA);
    emit_nop();
    for (i = 0; i < nreloc; i++) {
        emit_integer_constant(0, relocs[i]);
        emit_register_instruction(0x300C, 0, 14);
        emit_register_instruction(0x6002, 1, 0);
        emit_register_instruction(0x300C, 1, 14);
        emit_register_instruction(0x2002, 0, 1);
    }
#ifdef SH4CC_ADVANCED
    /* An EDL entry is passed a service-table pointer, not argc/argv. */
    emit_move_immediate(4, 0);
    emit_move_immediate(5, 0);
#else
    emit_move_register(4, 8);
    emit_move_register(5, 9);
#endif
    emit_symbol_call(m);
#ifdef SH4CC_ADVANCED
    emit_instruction_word(0x4F26);
    emit_pop_register(9);
    emit_pop_register(8);
    emit_pop_register(14); /* restore PR + callee saved */
    emit_instruction_word(0x000B);
    emit_nop(); /* return R0 to Toybox EDL trampoline */
#else
    emit_move_register(4, 0);
    emit_move_immediate(3, 1);
    emit_instruction_word(0xC322);
#endif
    for (s = globals; s; s = s->next)
        if (s->kind == SFUNC && s->body)
            emit_function(s);
    for (s = globals; s; s = s->next)
        if (s->kind == SFUNC && !s->body) {
            j = syscallno(s->name);
            s->off = -1;
            if (j) {
                s->off = pc;
                emit_move_immediate(3, j);
                emit_instruction_word(0xC322);
                emit_instruction_word(0x000B);
                emit_nop();
            }
        }
    divpos = pc;
    emit_division_runtime(0);
    udivpos = pc;
    emit_division_runtime(1);
    while (pc & 15)
        emit_nop();
    codelen = pc;
    emit_24bit_displacement(dpatch, 1, codelen - ((mova_at & ~3) + 4));
    for (i = 0; i < ncall; i++) {
        at = callat[i] & 0xFFFFFF;
        s = callfn[i];
        if (s) {
            if (s->off < 0 || (!s->body && !syscallno(s->name))) {
                msg(s->name);
                error(": undefined function");
            }
            j = s->off;
        } else
            j = (callat[i] & 0x1000000) ? udivpos : divpos;
        emit_24bit_displacement(at, 1, j - (at + 14));
    }
}
void setup(void)
{
    int i = 0;
    puncts[i++] = "<<=";
    puncts[i++] = ">>=";
    puncts[i++] = "...";
    puncts[i++] = "->";
    puncts[i++] = "++";
    puncts[i++] = "--";
    puncts[i++] = "<<";
    puncts[i++] = ">>";
    puncts[i++] = "<=";
    puncts[i++] = ">=";
    puncts[i++] = "==";
    puncts[i++] = "!=";
    puncts[i++] = "&&";
    puncts[i++] = "||";
    puncts[i++] = "+=";
    puncts[i++] = "-=";
    puncts[i++] = "*=";
    puncts[i++] = "/=";
    puncts[i++] = "%=";
    puncts[i++] = "&=";
    puncts[i++] = "|=";
    puncts[i++] = "^=";
    tvoid = newtype(TVOID, 0, 0);
    tchar = newtype(TCHAR, 1, 0);
    tint = newtype(TINT, 4, 0);
    tuint = newtype(TINT, 4, 0);
    tuint->uns = 1;
    mname[0] = "__SH4CC__";
    mbody[0] = "1";
    nmac = 1;
}
#ifndef SH4CC_ADVANCED
int main(int argc, char **argv)
{
    int f;
    int n;
    int total = 0;
    if (argc != 4 || !seq(argv[2], "-o")) {
        msg("usage: sh4cc in.c -o out.bin\n");
        return 2;
    }
    setup();
    f = open(argv[1], 0, 0);
    if (f < 0) {
        msg("cannot open input\n");
        return 1;
    }
    while ((n = read(f, src + total, SRCMAX - 1 - total)) > 0)
        total += n;
    close(f);
    src[total] = 0;
    p = src;
    compile();
    f = open(argv[3], 577, 420);
    if (f < 0) {
        msg("cannot open output\n");
        return 1;
    }
    write(f, (char *) code, pc);
    write(f, data, ndata);
    close(f);
    return 0;
}

#endif /* !SH4CC_ADVANCED: on-device wrapper calls setup/compile */
