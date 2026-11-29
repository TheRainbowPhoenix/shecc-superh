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
int isid(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           (c >= '0' && c <= '9');
}
int findmac(char *s)
{
    int i;
    for (i = nmac - 1; i >= 0; i--)
        if (seq(mname[i], s))
            return i;
    return -1;
}
void word(char *out)
{
    int n = 0;
    while (*p == ' ' || *p == '\t')
        p++;
    while (isid(*p) && n < 255)
        out[n++] = *p++;
    out[n] = 0;
}
void skipline(void)
{
    while (*p && *p != '\n')
        p++;
}
void skipcond(int stopelse)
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
                word(w);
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
void directive(void)
{
    char w[256];
    int n;
    char *s;
    word(w);
    if (seq(w, "define")) {
        word(w);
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
        word(w);
        if ((findmac(w) >= 0) == n)
            skipcond(1);
    } else if (seq(w, "else"))
        skipcond(0);
    else if (!seq(w, "endif") && !seq(w, "include"))
        error("unknown directive");
    skipline();
}
int escape(void)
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
void next(void)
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
            skipline();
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
            directive();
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
    if (isid(c)) {
        while (isid(*p) && tlen < 255)
            tstr[tlen++] = *p++;
        tstr[tlen] = 0;
        m = findmac(tstr);
        if (m >= 0) {
            if (depth >= 31)
                error("macro recursion");
            stack[depth++] = p;
            p = mbody[m];
            next();
            return;
        }
        tk = KID;
        return;
    }
    if (c == '\'') {
        p++;
        tval = escape();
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
            tstr[tlen++] = escape();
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
int is(char *s)
{
    return (tk == KPUNCT || tk == KID) && seq(tstr, s);
}
int eat(char *s)
{
    if (is(s)) {
        next();
        return 1;
    }
    return 0;
}
void expect(char *s)
{
    if (!eat(s)) {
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
    if (is("int") || is("char") || is("void") || is("short") || is("long") ||
        is("unsigned") || is("signed") || is("struct") || is("enum") ||
        is("const") || is("static") || is("extern") || is("volatile") ||
        is("typedef"))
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
    while (eat("const") || eat("static") || eat("extern") || eat("volatile") ||
           eat("signed"))
        ;
    if (eat("struct")) {
        s = 0;
        name[0] = 0;
        if (tk == KID) {
            int i;
            for (i = 0; i <= tlen; i++)
                name[i] = tstr[i];
            s = lookin(tags, name);
            next();
        }
        if (!s) {
            s = newsym(name, STAG, newtype(TSTRUCT, 0, 0));
            s->next = tags;
            tags = s;
        }
        t = s->ty;
        if (eat("{")) {
            struct Sym *last = 0;
            int off = 0;
            t->align = 1;
            while (!eat("}")) {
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
                } while (eat(","));
                expect(";");
            }
            t->size = roundup(off, t->align);
        }
        return t;
    }
    if (eat("enum")) {
        if (tk == KID)
            next();
        if (eat("{")) {
            v = 0;
            while (!eat("}")) {
                s = addglobal(tstr, SENUM, tint);
                next();
                if (eat("="))
                    v = constexpr_();
                s->val = v++;
                eat(",");
            }
        }
        return tint;
    }
    if (tk == KID) {
        s = find(tstr);
        if (s && s->kind == STYPEDEF) {
            next();
            return s->ty;
        }
    }
    for (;;) {
        if (eat("unsigned"))
            uns = 1;
        else if (eat("char"))
            kind = TCHAR;
        else if (eat("short"))
            kind = TSHORT;
        else if (eat("void"))
            kind = TVOID;
        else if (eat("long")) {
            if (is("long"))
                error("long long unsupported");
        } else if (!eat("int") && !eat("const") && !eat("signed"))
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
    if (!eat("["))
        return t;
    n = 0;
    if (!is("]"))
        n = constexpr_();
    expect("]");
    t = arraysuffix(t);
    a = newtype(TARR, n * t->size, t);
    a->align = t->align;
    return a;
}
struct Type *declarator(struct Type *t, char *name)
{
    int i;
    while (eat("*")) {
        t = ptrto(t);
        while (eat("const") || eat("volatile"))
            ;
    }
    name[0] = 0;
    if (tk == KID) {
        for (i = 0; i <= tlen; i++)
            name[i] = tstr[i];
        next();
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
int fold(int op, int a, int b, int u)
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
        n = num(fold(op, a->val, b->val, u));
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
        if (eat("[")) {
            m = expr();
            expect("]");
            n = deref(addsub(NADD, n, m));
        } else if (eat(".")) {
            n = member(n, tstr);
            next();
        } else if (eat("->")) {
            n = member(deref(n), tstr);
            next();
        } else if (is("++") || is("--")) {
            m = node(NPOSTINC, n, 0);
            m->val = is("++") ? 1 : -1;
            if (isptr(n->ty))
                m->val *= n->ty->base->size;
            m->ty = n->ty;
            n = m;
            next();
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
    if (eat("(")) {
        n = expr();
        expect(")");
        return n;
    }
    if (tk == KNUM) {
        n = num(tval);
        if (tuns)
            n->ty = tuint;
        next();
        return n;
    }
    if (tk == KSTR) {
        int start = ndata;
        while (tk == KSTR) {
            if (ndata + tlen + 4 >= DATAMAX)
                error("data full");
            for (i = 0; i < tlen; i++)
                data[ndata++] = tstr[i];
            next();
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
    next();
    s = find(name);
    if (eat("(")) {
        struct Node *last = 0;
        if (!s)
            s = addglobal(name, SFUNC, tint);
        if (s->kind != SFUNC)
            error("function pointers unsupported");
        n = node(NCALL, 0, 0);
        n->sym = s;
        n->ty = s->ty;
        while (!eat(")")) {
            struct Node *a = node(NCAST, assign(), 0);
            a->ty = a->a->ty;
            if (last)
                last->next = a;
            else
                n->a = a;
            last = a;
            n->val++;
            eat(",");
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
    if (eat("-")) {
        a = unary();
        if (a->op == NNUM)
            return num(-a->val);
        n = node(NNEG, a, 0);
        n->ty = a->ty;
        if (a->ty->size < 4)
            n->ty = tint;
        return n;
    }
    if (eat("+"))
        return unary();
    if (eat("!"))
        return node(NNOT, unary(), 0);
    if (eat("~")) {
        a = unary();
        if (a->op == NNUM)
            return num(~a->val);
        n = node(NBNOT, a, 0);
        if (isuns(a->ty))
            n->ty = tuint;
        return n;
    }
    if (eat("*"))
        return deref(unary());
    if (eat("&")) {
        a = unary();
        if (a->op == NVAR)
            a->sym->addr = 1;
        n = node(NADDR, a, 0);
        n->ty = ptrto(a->ty);
        return n;
    }
    if (is("++") || is("--")) {
        int op = is("++") ? NADD : NSUB;
        next();
        a = unary();
        n = node(NOPASSIGN, a, num(isptr(a->ty) ? a->ty->base->size : 1));
        n->val = op;
        n->ty = a->ty;
        return n;
    }
    if (eat("sizeof")) {
        if (eat("(")) {
            if (istype()) {
                t = declarator(basetype(), name);
                expect(")");
                return num(t->size);
            }
            a = expr();
            expect(")");
            a = postfix(a);
            return num(a->ty->size);
        }
        a = unary();
        return num(a->ty->size);
    }
    if (eat("(")) {
        if (istype()) {
            t = declarator(basetype(), name);
            expect(")");
            n = node(NCAST, unary(), 0);
            n->ty = t;
            return n;
        }
        n = expr();
        expect(")");
        return postfix(n);
    }
    return postfix(primary());
}
int level(void)
{
    if (tk != KPUNCT)
        return 0;
    if (is("*") || is("/") || is("%"))
        return 10;
    if (is("+") || is("-"))
        return 9;
    if (is("<<") || is(">>"))
        return 8;
    if (is("<") || is("<=") || is(">") || is(">="))
        return 7;
    if (is("==") || is("!="))
        return 6;
    if (is("&"))
        return 5;
    if (is("^"))
        return 4;
    if (is("|"))
        return 3;
    if (is("&&"))
        return 2;
    if (is("||"))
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
        next();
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
    if (!eat("?"))
        return n;
    c = node(NCOND, n, 0);
    c->b = expr();
    expect(":");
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
    if (eat("=")) {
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
        next();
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
    while (eat(",")) {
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
void localdecl(struct Node **head, struct Node **tail)
{
    struct Type *b;
    struct Type *t;
    struct Sym *s;
    struct Node *v;
    struct Node *e;
    char name[256];
    if (is("static"))
        error("static locals unsupported");
    if (eat("typedef")) {
        b = basetype();
        t = declarator(b, name);
        s = newsym(name, STYPEDEF, t);
        s->next = locals;
        locals = s;
        expect(";");
        return;
    }
    b = basetype();
    while (!eat(";")) {
        t = declarator(b, name);
        s = newsym(name, SLOCAL, t);
        s->next = locals;
        locals = s;
        s->pnext = curfn->locals;
        curfn->locals = s;
        if (eat("=")) {
            if (t->kind == TARR || is("{"))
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
        eat(",");
    }
}
struct Node *block(void)
{
    struct Node *n = node(SBLOCK, 0, 0);
    struct Node *head = 0;
    struct Node *tail = 0;
    struct Node *s;
    struct Sym *mark = locals;
    while (!eat("}")) {
        if (istype())
            localdecl(&head, &tail);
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
    if (eat("{"))
        return block();
    if (eat(";"))
        return node(SBLOCK, 0, 0);
    if (eat("if")) {
        n = node(SIF, 0, 0);
        expect("(");
        n->a = expr();
        expect(")");
        n->b = stmt();
        if (eat("else"))
            n->c = stmt();
        return n;
    }
    if (eat("while")) {
        n = node(SFOR, 0, 0);
        expect("(");
        n->b = expr();
        expect(")");
        n->d = stmt();
        return n;
    }
    if (eat("for")) {
        n = node(SFOR, 0, 0);
        expect("(");
        {
            struct Sym *mark = locals;
            if (istype()) {
                struct Node *head = 0, *tail = 0;
                localdecl(&head, &tail); /* C99 for(int i=0;...) initializer */
                n->a = node(SBLOCK, head, 0);
            } else {
                if (!is(";"))
                    n->a = node(SEXPR, expr(), 0);
                expect(";");
            }
            if (!is(";"))
                n->b = expr();
            expect(";");
            if (!is(")"))
                n->c = node(SEXPR, expr(), 0);
            expect(")");
            n->d = stmt();
            locals = mark; /* for-scope local names do not escape the loop */
        }
        return n;
    }
    if (eat("do")) {
        n = node(SDO, 0, 0);
        n->d = stmt();
        expect("while");
        expect("(");
        n->b = expr();
        expect(")");
        expect(";");
        return n;
    }
    if (eat("return")) {
        n = node(SRET, 0, 0);
        if (!is(";"))
            n->a = expr();
        expect(";");
        return n;
    }
    if (eat("break")) {
        expect(";");
        return node(SBREAK, 0, 0);
    }
    if (eat("continue")) {
        expect(";");
        return node(SCONT, 0, 0);
    }
    if (eat("switch")) {
        n = node(SSWITCH, 0, 0);
        expect("(");
        n->a = expr();
        expect(")");
        old = cursw;
        cursw = n;
        n->d = stmt();
        cursw = old;
        return n;
    }
    if (is("case") || is("default")) {
        if (!cursw)
            error("case outside switch");
        if (eat("case")) {
            n = node(SCASE, 0, 0);
            n->val = constexpr_();
            n->c = cursw->c;
            cursw->c = n;
        } else {
            next();
            n = node(SDEFAULT, 0, 0);
            cursw->b = n;
        }
        expect(":");
        return n;
    }
    n = node(SEXPR, expr(), 0);
    expect(";");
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
        next();
        return;
    }
    if (eat("{")) {
        m = t->members;
        i = 0;
        while (!eat("}")) {
            if (t->kind == TARR)
                ginit(t->base, off + i++ * t->base->size);
            else {
                ginit(m->ty, off + m->off);
                m = m->next;
            }
            eat(",");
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
    next();
    while (tk != KEOF) {
        if (!lvl && is("}"))
            break;
        if (!lvl && is(","))
            item = 0;
        else {
            if (!item) {
                n++;
                item = 1;
            }
            if (is("{") || is("("))
                lvl++;
            if (is("}") || is(")"))
                lvl--;
        }
        next();
    }
    p = sp;
    depth = sd;
    line = sl;
    tk = KPUNCT;
    tstr[0] = '{';
    tstr[1] = 0;
    return n;
}
void toplevel(void)
{
    struct Type *b;
    struct Type *t;
    struct Sym *s;
    struct Sym *last;
    char name[256];
    char pn[256];
    int td;
    int ext;
    td = eat("typedef");
    ext = is("extern");
    b = basetype();
    while (!eat(";")) {
        t = declarator(b, name);
        if (td) {
            addglobal(name, STYPEDEF, t);
            eat(",");
            continue;
        }
        if (eat("(")) {
            s = lookin(globals, name);
            if (!s)
                s = addglobal(name, SFUNC, t);
            s->ty = t;
            locals = 0;
            s->locals = 0;
            s->params = 0;
            last = 0;
            curfn = s;
            while (!eat(")")) {
                struct Type *pt;
                struct Sym *v;
                if (eat("..."))
                    error("varargs unsupported");
                pt = basetype();
                if (pt == tvoid && is(")"))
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
                eat(",");
            }
            if (eat("{")) {
                s->body = block();
                locals = 0;
                return;
            }
            locals = 0;
            eat(",");
            continue;
        }
        s = lookin(globals, name);
        if (!s) {
            s = addglobal(name, SGLOBAL, t);
            s->val = ext;
            if (eat("=")) {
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
        } else if (eat("="))
            error("redefinition");
        eat(",");
    }
}

/* SH4 encoding */
void w16(int at, int v)
{
    code[at] = (v >> 8) & 255;
    code[at + 1] = v & 255;
}
void ins(int v)
{
    if (pc + 2 >= CODEMAX)
        error("code full");
    w16(pc, v);
    pc += 2;
}
void rr(int base, int n, int m)
{
    ins(base | (n << 8) | (m << 4));
}
void mov(int n, int m)
{
    rr(0x6003, n, m);
}
void movi(int n, int v)
{
    ins(0xE000 | (n << 8) | (v & 255));
}
void addi(int n, int v)
{
    ins(0x7000 | (n << 8) | (v & 255));
}
void push(int r)
{
    rr(0x2006, 15, r);
}
void pop(int r)
{
    rr(0x6006, r, 15);
}
void nop(void)
{
    ins(0x0009);
}
void loadc(int r, int v)
{
    int lo;
    if (v >= -128 && v <= 127) {
        movi(r, v);
        return;
    }
    lo = v & 255;
    if (lo > 127)
        lo -= 256;
    loadc(r, (v - lo) >> 8);
    ins(0x4018 | (r << 8));
    if (lo)
        addi(r, lo);
}
void fixed24(int at, int r, int v)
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
    w16(at, 0xE000 | (r << 8) | b2);
    w16(at + 2, 0x4018 | (r << 8));
    w16(at + 4, 0x7000 | (r << 8) | (b1 & 255));
    w16(at + 6, 0x4018 | (r << 8));
    w16(at + 8, 0x7000 | (r << 8) | (b0 & 255));
}
void addconst(int r, int v)
{
    if (!v)
        return;
    if (v >= -128 && v <= 127)
        addi(r, v);
    else {
        loadc(3, v);
        rr(0x300C, r, 3);
    }
}

/* jumps: kind 0 = always, 1 = if T, 2 = if !T. Size grows until it fits. */
int labpos[NJ];
int nlab;
int jlong[NJ];
int jat[NJ];
int jlab[NJ];
int jkind[NJ];
int njmp;
int newlab(void)
{
    if (nlab >= NJ)
        error("function too big");
    return nlab++;
}
void place(int l)
{
    labpos[l] = pc;
}
void jump(int kind, int l)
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
            ins(0);
        else {
            ins(0);
            nop();
        }
        return;
    }
    if (kind)
        ins(0);
    if (jlong[j] == 1) {
        if (kind) {
            ins(0);
            nop();
        }
        return;
    }
    for (i = 0; i < 5; i++)
        ins(0);
    ins(0x0123 & 0xF0FF);
    nop();
}
int fixjumps(void)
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
                    w16(at, (k == 1 ? 0x8900 : 0x8B00) | (d & 255));
            } else {
                if (d < -2048 || d > 2047) {
                    jlong[j] = 1;
                    changed = 1;
                } else
                    w16(at, 0xA000 | (d & 4095));
            }
            continue;
        }
        if (jlong[j] == 1) {
            if (k) {
                w16(at, (k == 1 ? 0x8B00 : 0x8900) | 1);
                at += 2;
            }
            d = (labpos[jlab[j]] - at - 4) >> 1;
            if (d < -2048 || d > 2047) {
                jlong[j] = 2;
                changed = 1;
            } else
                w16(at, 0xA000 | (d & 4095));
            continue;
        }
        if (k) {
            w16(at, (k == 1 ? 0x8B00 : 0x8900) | 6);
            at += 2;
        }
        fixed24(at, 1, labpos[jlab[j]] - (at + 14));
        w16(at + 10, 0x0123); /* braf r1 */
    }
    return changed;
}

/* code generation */
int callat[NCALLS];
struct Sym *callfn[NCALLS];
int ncall;
int brklab;
int cntlab;
int retlab;
struct Sym *fdiv;
int divpos;
int udivpos;
int log2of(int v)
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
void shiftimm(int n)
{
    if (n == 1)
        ins(0x4000);
    else if (n == 2)
        ins(0x4008);
    else if (n == -1)
        ins(0x4001);
    else if (n == -2)
        ins(0x4009);
    else {
        movi(1, n);
        rr(0x400D, 0, 1);
    }
}
void gen(struct Node *n);
void cond(struct Node *n, int when, int lab);
void callsym(struct Sym *s)
{
    if (ncall >= 8000)
        error("too many calls");
    callat[ncall] = pc;
    callfn[ncall++] = s;
    pc += 10;
    ins(0x0103);
    nop(); /* bsrf r1 */
}
void load(struct Type *t, int r, int a)
{
    if (t->kind == TARR || t->kind == TSTRUCT) {
        if (r != a)
            mov(r, a);
        return;
    }
    if (t->size == 1) {
        rr(0x6000, r, a);
        if (t->uns)
            rr(0x600C, r, r);
    } else if (t->size == 2) {
        rr(0x6001, r, a);
        if (t->uns)
            rr(0x600D, r, r);
    } else
        rr(0x6002, r, a);
}
void extend(struct Type *t, int r)
{
    if (t->size == 1 && t->kind == TCHAR)
        rr(t->uns ? 0x600C : 0x600E, r, r);
    else if (t->size == 2 && t->kind == TSHORT)
        rr(t->uns ? 0x600D : 0x600F, r, r);
}
void storemem(struct Type *t, int a, int v)
{
    rr(t->size == 1 ? 0x2000 : t->size == 2 ? 0x2001 : 0x2002, a, v);
}
void localaddr(int r, int off)
{
    mov(r, 13);
    addconst(r, off);
}
int inreg(struct Node *n)
{
    return n->op == NVAR && n->sym->kind == SLOCAL && n->sym->reg;
}
void addr(struct Node *n)
{
    if (n->op == NVAR) {
        if (n->sym->kind == SLOCAL) {
            if (n->sym->reg)
                error("internal: address of register");
            localaddr(0, n->sym->off);
        } else if (n->sym->kind == SGLOBAL) {
            loadc(0, n->sym->off);
            rr(0x300C, 0, 14);
        } else
            error("not an lvalue");
    } else if (n->op == NDEREF)
        gen(n->a);
    else if (n->op == NMEMBER) {
        addr(n->a);
        addconst(0, n->val);
    } else if (n->op == NSTR) {
        loadc(0, n->val);
        rr(0x300C, 0, 14);
    } else
        error("not an lvalue");
}
int scalar(struct Type *t)
{
    return t->kind != TARR && t->kind != TSTRUCT;
}
/* p->field where p lives in a register and the field fits mov.l @(disp,Rm) */
int regfield(struct Node *n)
{
    return n->op == NMEMBER && n->a->op == NDEREF && inreg(n->a->a) &&
           scalar(n->ty) && n->ty->size == 4 && n->val < 64 && !(n->val & 3);
}
/* leaf operands can be loaded into any register without disturbing others */
int leaf(struct Node *n)
{
    if (n->op == NNUM)
        return 1;
    if (n->op == NCAST && n->ty->size == 4)
        return leaf(n->a);
    if (n->op == NDEREF)
        return inreg(n->a) && scalar(n->ty);
    if (regfield(n))
        return 1;
    if (n->op != NVAR)
        return 0;
    if (inreg(n))
        return 1;
    return n->sym->kind == SLOCAL && n->ty->size == 4 &&
           n->ty->kind != TSTRUCT && n->ty->kind != TARR && n->sym->off < 64;
}
void genleaf(struct Node *n, int r)
{
    if (n->op == NNUM)
        loadc(r, n->val);
    else if (n->op == NCAST)
        genleaf(n->a, r);
    else if (n->op == NDEREF)
        load(n->ty, r, n->a->sym->reg);
    else if (n->op == NMEMBER)
        ins(0x5000 | (r << 8) | (n->a->a->sym->reg << 4) | (n->val >> 2));
    else if (n->sym->reg)
        mov(r, n->sym->reg);
    else
        ins(0x5000 | (r << 8) | (13 << 4) | (n->sym->off >> 2));
}
/* a -> r0, b -> r1 */
void operands(struct Node *a, struct Node *b)
{
    if (leaf(b)) {
        gen(a);
        genleaf(b, 1);
    } else if (leaf(a)) {
        gen(b);
        mov(1, 0);
        genleaf(a, 0);
    } else {
        gen(b);
        push(0);
        gen(a);
        pop(1);
    }
}
void arith(int op, int u)
{
    if (op == NADD)
        rr(0x300C, 0, 1);
    else if (op == NSUB)
        rr(0x3008, 0, 1);
    else if (op == NMUL) {
        rr(0x0007, 0, 1);
        ins(0x001A);
    } else if (op == NAND)
        rr(0x2009, 0, 1);
    else if (op == NOR)
        rr(0x200B, 0, 1);
    else if (op == NXOR)
        rr(0x200A, 0, 1);
    else if (op == NSHL)
        rr(0x400D, 0, 1);
    else if (op == NSHR) {
        rr(0x600B, 1, 1);
        rr(u ? 0x400D : 0x400C, 0, 1);
    } else {
        mov(4, 0);
        mov(5, 1);
        callsym(0);
        callfn[ncall - 1] = 0;
        if (u)
            callat[ncall - 1] |= 0x1000000;
        if (op == NMOD)
            mov(0, 2);
    }
}
/* sets T from comparison; returns the T value meaning "true" */
int compare(struct Node *n)
{
    int u = n->val;
    if ((n->op == NEQ || n->op == NNE) && n->b->op == NNUM &&
        n->b->val >= -128 && n->b->val <= 127) {
        gen(n->a);
        ins(0x8800 | (n->b->val & 255));
        return n->op == NEQ;
    }
    operands(n->a, n->b);
    if (n->op == NEQ || n->op == NNE) {
        rr(0x3000, 0, 1);
        return n->op == NEQ;
    }
    if (n->op == NLT) {
        rr(u ? 0x3002 : 0x3003, 0, 1);
        return 0;
    } /* !(a >= b) */
    rr(u ? 0x3006 : 0x3007, 0, 1);
    return 0; /* !(a > b) */
}
void cond(struct Node *n, int when, int lab)
{
    int t;
    int skip;
    if (n->op >= NEQ && n->op <= NLE) {
        t = compare(n);
        jump((t == when) ? 1 : 2, lab);
        return;
    }
    if (n->op == NNOT) {
        cond(n->a, !when, lab);
        return;
    }
    if (n->op == NLAND || n->op == NLOR) {
        if ((n->op == NLOR) == when) {
            cond(n->a, when, lab);
            cond(n->b, when, lab);
        } else {
            skip = newlab();
            cond(n->a, !when, skip);
            cond(n->b, when, lab);
            place(skip);
        }
        return;
    }
    if (n->op == NNUM) {
        if ((n->val != 0) == when)
            jump(0, lab);
        return;
    }
    gen(n);
    rr(0x2008, 0, 0);
    jump(when ? 2 : 1, lab);
}
void gencall(struct Node *n)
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
            if (!leaf(args[i]))
                simple = 0;
        if (simple) {
            for (i = 0; i < c; i++)
                genleaf(args[i], 4 + i);
            callsym(n->sym);
            return;
        }
    }
    for (i = c - 1; i >= 0; i--) {
        gen(args[i]);
        push(0);
    }
    for (i = 0; i < c && i < 4; i++)
        pop(4 + i);
    callsym(n->sym);
    if (c > 4)
        addconst(15, 4 * (c - 4));
}
void gen(struct Node *n)
{
    int l1;
    int l2;
    int t;
    struct Type *ty;
    switch (n->op) {
    case NNUM:
        loadc(0, n->val);
        break;
    case NSTR:
        addr(n);
        break;
    case NVAR:
        if (inreg(n))
            mov(0, n->sym->reg);
        else if (leaf(n))
            genleaf(n, 0);
        else {
            addr(n);
            load(n->ty, 0, 0);
        }
        break;
    case NDEREF:
        if (leaf(n))
            genleaf(n, 0);
        else {
            gen(n->a);
            load(n->ty, 0, 0);
        }
        break;
    case NMEMBER:
        if (regfield(n))
            genleaf(n, 0);
        else {
            addr(n);
            load(n->ty, 0, 0);
        }
        break;
    case NADDR:
        addr(n->a);
        break;
    case NCAST:
        gen(n->a);
        extend(n->ty, 0);
        break;
    case NCOMMA:
        gen(n->a);
        gen(n->b);
        break;
    case NNEG:
        gen(n->a);
        rr(0x600B, 0, 0);
        break;
    case NBNOT:
        gen(n->a);
        rr(0x6007, 0, 0);
        break;
    case NNOT:
        gen(n->a);
        rr(0x2008, 0, 0);
        ins(0x0029);
        break;
    case NASSIGN:
        if (inreg(n->a)) {
            gen(n->b);
            extend(n->ty, 0);
            mov(n->a->sym->reg, 0);
        } else if (leaf(n->b)) {
            addr(n->a);
            genleaf(n->b, 1);
            storemem(n->ty, 0, 1);
            mov(0, 1);
            extend(n->ty, 0);
        } else {
            addr(n->a);
            push(0);
            gen(n->b);
            pop(1);
            storemem(n->ty, 1, 0);
            extend(n->ty, 0);
        }
        break;
    case NOPASSIGN:
    case NPOSTINC:
        ty = n->a->ty;
        if (inreg(n->a)) {
            t = n->a->sym->reg;
            if (n->op == NPOSTINC) {
                mov(0, t);
                addconst(t, n->val);
                extend(ty, t);
            } else {
                if (leaf(n->b)) {
                    mov(0, t);
                    genleaf(n->b, 1);
                } else {
                    gen(n->b);
                    mov(1, 0);
                    mov(0, t);
                }
                arith(n->val, isuns(ty) || (isuns(n->b->ty) && n->val != NSHR));
                extend(ty, 0);
                mov(t, 0);
            }
        } else if (n->op == NPOSTINC) {
            addr(n->a);
            mov(2, 0);
            load(ty, 0, 2);
            mov(1, 0);
            addconst(1, n->val);
            storemem(ty, 2, 1);
        } else {
            addr(n->a);
            push(0);
            gen(n->b);
            mov(1, 0);
            rr(0x6002, 2, 15);
            load(ty, 0, 2);
            arith(n->val, isuns(ty) || (isuns(n->b->ty) && n->val != NSHR));
            pop(1);
            storemem(ty, 1, 0);
            extend(ty, 0);
        }
        break;
    case NCALL:
        gencall(n);
        break;
    case NCOND:
        l1 = newlab();
        l2 = newlab();
        cond(n->a, 0, l1);
        gen(n->b);
        jump(0, l2);
        place(l1);
        gen(n->c);
        place(l2);
        break;
    case NEQ:
    case NNE:
    case NLT:
    case NLE:
        t = compare(n);
        ins(0x0029);
        if (!t)
            ins(0xCA01);
        break;
    case NLAND:
    case NLOR:
        l1 = newlab();
        l2 = newlab();
        cond(n, 0, l1);
        movi(0, 1);
        jump(0, l2);
        place(l1);
        movi(0, 0);
        place(l2);
        break;
    default:
        if (n->b->op == NNUM && (n->op == NADD || n->op == NSUB)) {
            t = n->op == NADD ? n->b->val : -n->b->val;
            if (t >= -128 && t <= 127) {
                gen(n->a);
                if (t)
                    addi(0, t);
                break;
            }
        }
#ifdef SH4CC_ADVANCED
        if (sh4cc_optimization_level >= 2 && n->b->op == NNUM &&
            (t = log2of(n->b->val)) > 0) {
#else
        if (n->b->op == NNUM && (t = log2of(n->b->val)) > 0) {
#endif
            if (n->op == NMUL) {
                gen(n->a);
                shiftimm(t);
                break;
            }
            if (n->op == NDIV && n->val) {
                gen(n->a);
                shiftimm(-t);
                break;
            }
            if (n->op == NMOD && n->val && n->b->val <= 128) {
                gen(n->a);
                loadc(1, n->b->val - 1);
                rr(0x2009, 0, 1);
                break;
            }
        }
        operands(n->a, n->b);
        arith(n->op, n->val || (n->ty->kind == TPTR && n->op == NSHR));
    }
}
void genstmt(struct Node *n)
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
        gen(n->a);
        break;
    case SBLOCK:
        for (s = n->a; s; s = s->next)
            genstmt(s);
        break;
    case SIF:
        l1 = newlab();
        cond(n->a, 0, l1);
        genstmt(n->b);
        if (n->c) {
            l2 = newlab();
            jump(0, l2);
            place(l1);
            genstmt(n->c);
            place(l2);
        } else
            place(l1);
        break;
    case SFOR:
    case SDO:
        ob = brklab;
        oc = cntlab;
        l1 = newlab();
        l2 = newlab();
        l3 = newlab();
        brklab = l2;
        cntlab = l3;
        genstmt(n->a);
        if (n->op == SFOR)
            jump(0, n->b ? newlab() : l1);
        l3 = n->op == SFOR && n->b ? nlab - 1 : -1;
        place(l1);
        genstmt(n->d);
        place(cntlab);
        genstmt(n->c);
        if (l3 >= 0)
            place(l3);
        if (n->op == SFOR && !n->b) {
            jump(0, l1);
        } else
            cond(n->b, 1, l1);
        place(l2);
        brklab = ob;
        cntlab = oc;
        break;
    case SSWITCH:
        ob = brklab;
        brklab = newlab();
        gen(n->a);
        for (s = n->c; s; s = s->c) {
            s->val = s->val;
            s->ty = tint;
            s->sym = 0;
            l1 = newlab();
            s->d = num(l1);
            if (s->val >= -128 && s->val <= 127)
                ins(0x8800 | (s->val & 255));
            else {
                loadc(1, s->val);
                rr(0x3000, 0, 1);
            }
            jump(1, l1);
        }
        if (n->b) {
            l1 = newlab();
            n->b->d = num(l1);
            jump(0, l1);
        } else
            jump(0, brklab);
        genstmt(n->d);
        place(brklab);
        brklab = ob;
        break;
    case SCASE:
    case SDEFAULT:
        place(n->d->val);
        break;
    case SRET:
        if (n->a) {
            gen(n->a);
            extend(curfn->ty, 0);
        }
        jump(0, retlab);
        break;
    case SBREAK:
        jump(0, brklab);
        break;
    case SCONT:
        jump(0, cntlab);
        break;
    }
}
void genfunc(struct Sym *f)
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
        retlab = newlab();
        push(13);
        for (i = 0; i < saved; i++)
            push(8 + i);
        ins(0x4F22); /* sts.l pr,@-r15 */
        addconst(15, -frame);
        mov(13, 15);
        i = 0;
        for (v = f->params; v; v = v->pnext) {
            if (i < 4) {
                if (v->reg) {
                    mov(v->reg, 4 + i);
                    extend(v->ty, v->reg);
                } else {
                    localaddr(0, v->off);
                    storemem(v->ty, 0, 4 + i);
                }
            } else {
                localaddr(0, frame + 4 * (saved + 2) + 4 * (i - 4));
                rr(0x6002, 1, 0);
                if (v->reg) {
                    mov(v->reg, 1);
                    extend(v->ty, v->reg);
                } else {
                    localaddr(0, v->off);
                    storemem(v->ty, 0, 1);
                }
            }
            i++;
        }
        genstmt(f->body);
        place(retlab);
        mov(15, 13);
        addconst(15, frame);
        ins(0x4F26); /* lds.l @r15+,pr */
        for (i = saved - 1; i >= 0; i--)
            pop(8 + i);
        ins(0x000B);
        pop(13); /* delay slot */
    } while (fixjumps());
}
void gendiv(int u)
{
    /* r4 / r5 -> r0 = quotient, r2 = remainder */
    int i;
    if (!u) {
        mov(6, 4);
        rr(0x200A, 6, 5); /* r6 sign of q */
        mov(7, 4);        /* r7 sign of r */
        ins(0x4415);
        ins(0x8900);
        ins(0x644B); /* cmp/pl r4; bt +0; neg r4 */
        ins(0x4515);
        ins(0x8900);
        ins(0x655B);
    }
    mov(0, 4);
    movi(1, 0);
    ins(0x0019); /* div0u */
    for (i = 0; i < 32; i++) {
        ins(0x4024);
        rr(0x3004, 1, 5);
    }
    ins(0x4024);
    rr(0x0007, 0, 5);
    ins(0x021A);
    mov(1, 4);
    rr(0x3008, 1, 2);
    mov(2, 1);
    if (!u) {
        ins(0x4611);
        ins(0x8900);
        ins(0x600B); /* cmp/pz r6; bt; neg r0 */
        ins(0x4711);
        ins(0x8900);
        ins(0x622B);
    }
    ins(0x000B);
    nop();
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
    next();
    while (tk != KEOF)
        toplevel();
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
    push(14);
    push(8);
    push(9);
    ins(0x4F22); /* save R14/R8/R9/PR */
#endif
    mova_at = pc;
    ins(0xC700);
    mov(14, 0); /* mova @(0,pc),r0 -> 4 */
    dpatch = pc;
    pc += 10;
    rr(0x300C, 14, 1);
    mov(8, 4);
    mov(9, 5);
    /* zero bss */
    bssbase = roundup(bssbase, 4);
    loadc(0, ndata);
    rr(0x300C, 0, 14);
    loadc(1, bssbase);
    rr(0x300C, 1, 14);
    movi(2, 0);
    rr(0x3002, 0, 1);
    ins(0x8903);
    rr(0x2002, 0, 2);
    addi(0, 4);
    ins(0xAFFA);
    nop();
    for (i = 0; i < nreloc; i++) {
        loadc(0, relocs[i]);
        rr(0x300C, 0, 14);
        rr(0x6002, 1, 0);
        rr(0x300C, 1, 14);
        rr(0x2002, 0, 1);
    }
#ifdef SH4CC_ADVANCED
    /* An EDL entry is passed a service-table pointer, not argc/argv. */
    movi(4, 0);
    movi(5, 0);
#else
    mov(4, 8);
    mov(5, 9);
#endif
    callsym(m);
#ifdef SH4CC_ADVANCED
    ins(0x4F26);
    pop(9);
    pop(8);
    pop(14); /* restore PR + callee saved */
    ins(0x000B);
    nop(); /* return R0 to Toybox EDL trampoline */
#else
    mov(4, 0);
    movi(3, 1);
    ins(0xC322);
#endif
    for (s = globals; s; s = s->next)
        if (s->kind == SFUNC && s->body)
            genfunc(s);
    for (s = globals; s; s = s->next)
        if (s->kind == SFUNC && !s->body) {
            j = syscallno(s->name);
            s->off = -1;
            if (j) {
                s->off = pc;
                movi(3, j);
                ins(0xC322);
                ins(0x000B);
                nop();
            }
        }
    divpos = pc;
    gendiv(0);
    udivpos = pc;
    gendiv(1);
    while (pc & 15)
        nop();
    codelen = pc;
    fixed24(dpatch, 1, codelen - ((mova_at & ~3) + 4));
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
        fixed24(at, 1, j - (at + 14));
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
