#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VIX_VERSION "0.5.0"
#define ARENA_BLOCK (1 << 16)
#define MAX_DEPTH 5000

#ifdef VIXEN_VIX_EMBEDDED
#include "vixen_vix.h"
#endif

typedef struct VM VM;
typedef struct Env Env;
typedef struct Node Node;
typedef struct Obj Obj;
typedef struct Value Value;
typedef struct Arena Arena;

typedef enum {
    V_NIL, V_BOOL, V_INT, V_FLOAT, V_STR, V_LIST, V_MAP, V_FN, V_BOUND
} VType;

struct Value {
    VType t;
    union { int b; long long i; double d; Obj *o; } as;
};

struct Obj { VType t; };

typedef struct { Obj base; long len; char *chars; } Str;
typedef struct { Obj base; long count, cap; Value *items; } List;
typedef struct { Value k, v; } Entry;
typedef struct { Obj base; long count, cap; Entry *entries; } Map;

typedef Value (*Builtin)(VM *vm, Value *args, int argc);

typedef struct { Obj base; Builtin fn; Value closure; Value self; const char *name; int method; } Bound;

struct Env { Obj base; Env *parent; Map vars; };

struct Node {
    int kind, line, op;
    Value lit;
    const char *name, *name2;
    Node **kids;
    int nkids, kcap;
    char **params;
    int nparams;
};

typedef struct { Obj base; const char *name; char **params; int nparams; Node *body; Env *env; } Fn;

struct VM {
    Arena *arena;
    Env *globals;
    const char *file;
    int line;
    int depth;
    Value ret;
    jmp_buf jb;
    int jb_ok;
    char hint[512];
    int try_depth;
    Map *imports;
    char *istack[32];
    int idepth;
};

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t cap, used;
    char *mem;
} ArenaBlock;

struct Arena { ArenaBlock *head; };

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) { fprintf(stderr, "vixen: out of memory\n"); exit(70); }
    return p;
}

static void *arena_alloc(Arena *a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!a->head || a->head->cap - a->head->used < n) {
        size_t cap = n > ARENA_BLOCK ? n : ARENA_BLOCK;
        ArenaBlock *b = xmalloc(sizeof *b);
        b->mem = xmalloc(cap);
        b->cap = cap;
        b->used = 0;
        b->next = a->head;
        a->head = b;
    }
    void *p = a->head->mem + a->head->used;
    a->head->used += n;
    memset(p, 0, n);
    return p;
}

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("vixen: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(70);
}

static void set_hint(VM *vm, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(vm->hint, sizeof vm->hint, fmt, ap);
    va_end(ap);
}

static _Noreturn void vix_err(VM *vm, int line, const char *fmt, ...) {
    va_list ap;
    if (vm->try_depth > 0) {
        vm->hint[0] = 0;
        if (vm->jb_ok) longjmp(vm->jb, 1);
        exit(1);
    }
    if (line <= 0) line = vm->line;
    fprintf(stderr, "vixen: %s:%d: ", vm->file ? vm->file : "<vixen>", line);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    if (vm->hint[0]) {
        fprintf(stderr, "~^._.^~  %s\n", vm->hint);
        vm->hint[0] = 0;
    }
    if (vm->jb_ok) longjmp(vm->jb, 1);
    exit(1);
}

static Value v_nil(void) { Value v; v.t = V_NIL; v.as.i = 0; return v; }
static Value v_bool(int b) { Value v; v.t = V_BOOL; v.as.b = b ? 1 : 0; return v; }
static Value v_int(long long i) { Value v; v.t = V_INT; v.as.i = i; return v; }
static Value v_float(double d) { Value v; v.t = V_FLOAT; v.as.d = d; return v; }
static Value v_obj(VType t, void *o) { Value v; v.t = t; v.as.o = (Obj*)o; return v; }

static int is_num(Value v) { return v.t == V_INT || v.t == V_FLOAT; }

static double as_double(Value v) {
    return v.t == V_INT ? (double)v.as.i : v.as.d;
}

static Str *str_new(VM *vm, const char *s, long n) {
    if (n < 0) n = 0;
    Str *str = arena_alloc(vm->arena, sizeof(Str));
    str->base.t = V_STR;
    str->len = n;
    str->chars = arena_alloc(vm->arena, (size_t)n + 1);
    if (n > 0 && s) memcpy(str->chars, s, (size_t)n);
    str->chars[n] = 0;
    return str;
}

static Value vstrn(VM *vm, const char *s, long n) { return v_obj(V_STR, str_new(vm, s, n)); }
static Value vstr(VM *vm, const char *s) { return vstrn(vm, s, s ? (long)strlen(s) : 0); }

static Str *as_str(Value v) { return (Str*)v.as.o; }
static List *as_list(Value v) { return (List*)v.as.o; }
static Map *as_map(Value v) { return (Map*)v.as.o; }
static Fn *as_fn(Value v) { return (Fn*)v.as.o; }
static Bound *as_bound(Value v) { return (Bound*)v.as.o; }

static List *list_new(VM *vm) {
    List *l = arena_alloc(vm->arena, sizeof(List));
    l->base.t = V_LIST;
    return l;
}

static void list_push(VM *vm, List *l, Value v) {
    if (l->count >= l->cap) {
        long ncap = l->cap ? l->cap * 2 : 8;
        Value *ni = arena_alloc(vm->arena, (size_t)ncap * sizeof(Value));
        if (l->count) memcpy(ni, l->items, (size_t)l->count * sizeof(Value));
        l->items = ni;
        l->cap = ncap;
    }
    l->items[l->count++] = v;
}

static Value *map_find(Map *m, Value key, int depth);
static int value_eq(Value a, Value b, int depth);

static void map_grow(VM *vm, Map *m) {
    if (m->count >= m->cap) {
        long ncap = m->cap ? m->cap * 2 : 8;
        Entry *ne = arena_alloc(vm->arena, (size_t)ncap * sizeof(Entry));
        if (m->count) memcpy(ne, m->entries, (size_t)m->count * sizeof(Entry));
        m->entries = ne;
        m->cap = ncap;
    }
}

static void map_put(VM *vm, Map *m, Value k, Value v) {
    Value *slot = map_find(m, k, 0);
    if (slot) { *slot = v; return; }
    map_grow(vm, m);
    m->entries[m->count].k = k;
    m->entries[m->count].v = v;
    m->count++;
}

static Map *map_new(VM *vm) {
    Map *m = arena_alloc(vm->arena, sizeof(Map));
    m->base.t = V_MAP;
    return m;
}

static Value *map_find(Map *m, Value key, int depth) {
    if (depth > 100) return NULL;
    for (long i = 0; i < m->count; i++) {
        if (value_eq(m->entries[i].k, key, depth + 1)) return &m->entries[i].v;
    }
    return NULL;
}

static Env *env_new(VM *vm, Env *parent) {
    Env *e = arena_alloc(vm->arena, sizeof(Env));
    e->base.t = V_MAP;
    e->parent = parent;
    return e;
}

static Value *env_find(Env *e, const char *name) {
    for (; e; e = e->parent) {
        Map *m = &e->vars;
        for (long i = 0; i < m->count; i++) {
            if (m->entries[i].k.t == V_STR && strcmp(as_str(m->entries[i].k)->chars, name) == 0)
                return &m->entries[i].v;
        }
    }
    return NULL;
}

static void env_define(VM *vm, Env *e, const char *name, Value v) {
    Map *m = &e->vars;
    for (long i = 0; i < m->count; i++) {
        if (m->entries[i].k.t == V_STR && strcmp(as_str(m->entries[i].k)->chars, name) == 0) {
            m->entries[i].v = v;
            return;
        }
    }
    map_put(vm, m, vstr(vm, name), v);
}

typedef struct { char *b; size_t n, cap; } SB;

static void sb_reserve(SB *sb, size_t extra) {
    if (sb->n + extra + 1 > sb->cap) {
        size_t ncap = sb->cap ? sb->cap : 64;
        while (sb->n + extra + 1 > ncap) ncap *= 2;
        char *nb = realloc(sb->b, ncap);
        if (!nb) die("out of memory");
        sb->b = nb;
        sb->cap = ncap;
    }
}

static void sb_addn(SB *sb, const char *s, size_t n) {
    sb_reserve(sb, n);
    memcpy(sb->b + sb->n, s, n);
    sb->n += n;
    sb->b[sb->n] = 0;
}

static void sb_add(SB *sb, const char *s) { sb_addn(sb, s, strlen(s)); }
static void sb_addc(SB *sb, char c) { sb_reserve(sb, 1); sb->b[sb->n++] = c; sb->b[sb->n] = 0; }

static void sb_fmt(SB *sb, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) { va_end(ap2); return; }
    sb_reserve(sb, (size_t)need);
    vsnprintf(sb->b + sb->n, (size_t)need + 1, fmt, ap2);
    va_end(ap2);
    sb->n += (size_t)need;
}

static void sb_free(SB *sb) { free(sb->b); sb->b = NULL; sb->n = sb->cap = 0; }

static void sb_float(SB *sb, double d) {
    if (isnan(d)) { sb_add(sb, "nan"); return; }
    if (isinf(d)) { sb_add(sb, d < 0 ? "-inf" : "inf"); return; }
    char tmp[64];
    for (int prec = 15; prec <= 17; prec++) {
        snprintf(tmp, sizeof tmp, "%.*g", prec, d);
        if (strtod(tmp, NULL) == d) break;
    }
    if (!strpbrk(tmp, ".eE")) {
        size_t l = strlen(tmp);
        if (l + 2 < sizeof tmp) { tmp[l] = '.'; tmp[l + 1] = '0'; tmp[l + 2] = 0; }
    }
    sb_add(sb, tmp);
}

static void sb_quoted(SB *sb, Str *s) {
    sb_addc(sb, '"');
    for (long i = 0; i < s->len; i++) {
        unsigned char c = (unsigned char)s->chars[i];
        switch (c) {
            case '\n': sb_add(sb, "\\n"); break;
            case '\t': sb_add(sb, "\\t"); break;
            case '\r': sb_add(sb, "\\r"); break;
            case 0: sb_add(sb, "\\0"); break;
            case 27: sb_add(sb, "\\e"); break;
            case '"': sb_add(sb, "\\\""); break;
            case '\\': sb_add(sb, "\\\\"); break;
            default:
                if (c < 0x20 || c == 127) sb_fmt(sb, "\\u%04x", c);
                else sb_addc(sb, (char)c);
        }
    }
    sb_addc(sb, '"');
}

static void value_repr(VM *vm, Value v, SB *sb, int repr, int depth);

static void value_repr(VM *vm, Value v, SB *sb, int repr, int depth) {
    (void)vm;
    if (depth > 50) { sb_add(sb, "..."); return; }
    switch (v.t) {
        case V_NIL: sb_add(sb, "nil"); break;
        case V_BOOL: sb_add(sb, v.as.b ? "true" : "false"); break;
        case V_INT: sb_fmt(sb, "%lld", v.as.i); break;
        case V_FLOAT: sb_float(sb, v.as.d); break;
        case V_STR:
            if (repr) sb_quoted(sb, as_str(v));
            else sb_addn(sb, as_str(v)->chars, (size_t)as_str(v)->len);
            break;
        case V_LIST: {
            List *l = as_list(v);
            sb_addc(sb, '[');
            for (long i = 0; i < l->count; i++) {
                if (i) sb_add(sb, ", ");
                value_repr(vm, l->items[i], sb, 1, depth + 1);
            }
            sb_addc(sb, ']');
            break;
        }
        case V_MAP: {
            Map *m = as_map(v);
            sb_addc(sb, '{');
            for (long i = 0; i < m->count; i++) {
                if (i) sb_add(sb, ", ");
                value_repr(vm, m->entries[i].k, sb, 1, depth + 1);
                sb_add(sb, ": ");
                value_repr(vm, m->entries[i].v, sb, 1, depth + 1);
            }
            sb_addc(sb, '}');
            break;
        }
        case V_FN: {
            Fn *f = as_fn(v);
            if (f->name) sb_fmt(sb, "<fn %s>", f->name);
            else sb_add(sb, "<fn>");
            break;
        }
        case V_BOUND:
            sb_fmt(sb, "<method %s>", as_bound(v)->name);
            break;
    }
}

static Value value_to_strvalue(VM *vm, Value v, int repr) {
    SB sb = {0};
    value_repr(vm, v, &sb, repr, 0);
    Value out = vstrn(vm, sb.b ? sb.b : "", (long)sb.n);
    sb_free(&sb);
    return out;
}

static int value_eq(Value a, Value b, int depth);

static int value_eq(Value a, Value b, int depth) {
    if (depth > 100) return 1;
    if (is_num(a) && is_num(b)) {
        if (a.t == V_INT && b.t == V_INT) return a.as.i == b.as.i;
        return as_double(a) == as_double(b);
    }
    if (a.t != b.t) return 0;
    switch (a.t) {
        case V_NIL: return 1;
        case V_BOOL: return a.as.b == b.as.b;
        case V_INT: return a.as.i == b.as.i;
        case V_FLOAT: return a.as.d == b.as.d;
        case V_STR: {
            Str *x = as_str(a), *y = as_str(b);
            return x->len == y->len && memcmp(x->chars, y->chars, (size_t)x->len) == 0;
        }
        case V_LIST: {
            List *x = as_list(a), *y = as_list(b);
            if (x->count != y->count) return 0;
            for (long i = 0; i < x->count; i++)
                if (!value_eq(x->items[i], y->items[i], depth + 1)) return 0;
            return 1;
        }
        case V_MAP: {
            Map *x = as_map(a), *y = as_map(b);
            if (x->count != y->count) return 0;
            for (long i = 0; i < x->count; i++) {
                Value *slot = map_find(y, x->entries[i].k, depth + 1);
                if (!slot || !value_eq(x->entries[i].v, *slot, depth + 1)) return 0;
            }
            return 1;
        }
        default: return a.as.o == b.as.o;
    }
}

static int truthy(Value v) {
    if (v.t == V_NIL) return 0;
    if (v.t == V_BOOL) return v.as.b;
    return 1;
}

VM *vm_new(void) {
    VM *vm = xmalloc(sizeof(VM));
    memset(vm, 0, sizeof(VM));
    vm->arena = xmalloc(sizeof(Arena));
    vm->arena->head = NULL;
    vm->globals = env_new(vm, NULL);
    vm->imports = map_new(vm);
    return vm;
}

typedef enum {
    T_EOF, T_NEWLINE, T_IDENT, T_INT, T_FLOAT, T_STRING, T_ISTRING,
    T_LET, T_FN, T_IF, T_ELSE, T_WHILE, T_FOR, T_IN, T_RETURN, T_BREAK, T_CONTINUE,
    T_TRUE, T_FALSE, T_NIL, T_AND, T_OR, T_NOT, T_IMPORT, T_AS,
    T_LP, T_RP, T_LB, T_RB, T_LC, T_RC, T_COMMA, T_SEMI, T_DOT, T_DOTDOT, T_COLON,
    T_ASSIGN, T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PERCENT,
    T_PLUSEQ, T_MINUSEQ, T_STAREQ, T_SLASHEQ, T_PERCENTEQ,
    T_EQ, T_NEQ, T_LT, T_LE, T_GT, T_GE, T_BANG, T_ANDAND, T_OROR, T_PIPE
} TokType;

typedef struct { TokType type; int line; long long i; double d; char *s; } Token;

typedef struct { VM *vm; const char *src; size_t pos; int line; Token *toks; int n, cap; } Lexer;

static const struct { const char *w; TokType t; } KW[] = {
    {"let", T_LET}, {"fn", T_FN}, {"if", T_IF}, {"else", T_ELSE},
    {"while", T_WHILE}, {"for", T_FOR}, {"in", T_IN}, {"return", T_RETURN},
    {"break", T_BREAK}, {"continue", T_CONTINUE}, {"true", T_TRUE},
    {"false", T_FALSE}, {"nil", T_NIL}, {"and", T_AND}, {"or", T_OR}, {"not", T_NOT},
    {"import", T_IMPORT}, {"as", T_AS},
    {NULL, T_EOF}
};

static void emit_tok(Lexer *L, TokType type, int line, long long i, double d, char *s) {
    if (L->n >= L->cap) {
        L->cap = L->cap ? L->cap * 2 : 256;
        Token *nt = arena_alloc(L->vm->arena, (size_t)L->cap * sizeof(Token));
        if (L->n) memcpy(nt, L->toks, (size_t)L->n * sizeof(Token));
        L->toks = nt;
    }
    Token *t = &L->toks[L->n++];
    memset(t, 0, sizeof *t);
    t->type = type;
    t->line = line;
    t->i = i;
    t->d = d;
    t->s = s;
}

static TokType ident_type(const char *w) {
    for (int i = 0; KW[i].w; i++)
        if (strcmp(KW[i].w, w) == 0) return KW[i].t;
    return T_IDENT;
}

static void lex(VM *vm, const char *src, Token **out, int *outn) {
    Lexer L = {vm, src, 0, 1, NULL, 0, 0};
    const char *s = src;
    for (;;) {
        char c = s[L.pos];
        if (!c) break;
        if (c == '\n') {
            int ln = L.line;
            while (s[L.pos] == '\n') { L.pos++; L.line++; }
            emit_tok(&L, T_NEWLINE, ln, 0, 0, NULL);
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') { L.pos++; continue; }
        if (c == '#') { while (s[L.pos] && s[L.pos] != '\n') L.pos++; continue; }
        if (c == '/' && s[L.pos + 1] == '/') { while (s[L.pos] && s[L.pos] != '\n') L.pos++; continue; }
        if (isdigit((unsigned char)c) || (c == '.' && isdigit((unsigned char)s[L.pos + 1]))) {
            size_t start = L.pos;
            while (isdigit((unsigned char)s[L.pos])) L.pos++;
            int isfloat = 0;
            if (s[L.pos] == '.' && isdigit((unsigned char)s[L.pos + 1])) {
                isfloat = 1;
                L.pos++;
                while (isdigit((unsigned char)s[L.pos])) L.pos++;
            }
            if (s[L.pos] == 'e' || s[L.pos] == 'E') {
                size_t save = L.pos;
                L.pos++;
                if (s[L.pos] == '+' || s[L.pos] == '-') L.pos++;
                if (isdigit((unsigned char)s[L.pos])) {
                    isfloat = 1;
                    while (isdigit((unsigned char)s[L.pos])) L.pos++;
                } else {
                    L.pos = save;
                }
            }
            char buf[128];
            size_t len = L.pos - start;
            if (len >= sizeof buf) vix_err(vm, L.line, "number literal too long");
            memcpy(buf, s + start, len);
            buf[len] = 0;
            if (isfloat) {
                emit_tok(&L, T_FLOAT, L.line, 0, strtod(buf, NULL), NULL);
            } else {
                emit_tok(&L, T_INT, L.line, strtoll(buf, NULL, 10), 0, NULL);
            }
            continue;
        }
        if (c == '"') {
            int ln = L.line;
            L.pos++;
            SB sb = {0};
            int has_brace = 0;
            while (s[L.pos] && s[L.pos] != '"') {
                char ch = s[L.pos];
                if (ch == '\n') {
                    sb_free(&sb);
                    vix_err(vm, ln, "unterminated string");
                }
                if (ch == '\\') {
                    char e = s[L.pos + 1];
                    if (e == '\n') { L.line++; L.pos += 2; continue; }
                    if (e == 0) {
                        sb_free(&sb);
                        vix_err(vm, ln, "unterminated string");
                    }
                    sb_addc(&sb, '\\');
                    sb_addc(&sb, e);
                    L.pos += 2;
                    continue;
                }
                if (ch == '{') has_brace = 1;
                sb_addc(&sb, ch);
                L.pos++;
            }
            if (s[L.pos] != '"') {
                sb_free(&sb);
                vix_err(vm, ln, "unterminated string");
            }
            L.pos++;
            Str *st = str_new(vm, sb.b, (long)sb.n);
            sb_free(&sb);
            emit_tok(&L, has_brace ? T_ISTRING : T_STRING, ln, 0, 0, st->chars);
            continue;
        }
        /* '$' starts kernel primitives ($len, $run, ...). They are host-level
         * names: stdlib.vix uses them, while the interpreter written in Vixen
         * (vixen.vix) lexes scripts itself and never accepts '$', so user
         * code cannot even spell them. */
        if (isalpha((unsigned char)c) || c == '_' || c == '$') {
            size_t start = L.pos;
            while (isalnum((unsigned char)s[L.pos]) || s[L.pos] == '_' || s[L.pos] == '$') L.pos++;
            size_t len = L.pos - start;
            char *w = arena_alloc(vm->arena, len + 1);
            memcpy(w, s + start, len);
            w[len] = 0;
            emit_tok(&L, ident_type(w), L.line, 0, 0, w);
            continue;
        }
        int ln = L.line;
        char c1 = s[L.pos + 1];
        if (c == '.' && c1 == '.') { L.pos += 2; emit_tok(&L, T_DOTDOT, ln, 0, 0, NULL); continue; }
        if (c == '=' && c1 == '=') { L.pos += 2; emit_tok(&L, T_EQ, ln, 0, 0, NULL); continue; }
        if (c == '!' && c1 == '=') { L.pos += 2; emit_tok(&L, T_NEQ, ln, 0, 0, NULL); continue; }
        if (c == '<' && c1 == '=') { L.pos += 2; emit_tok(&L, T_LE, ln, 0, 0, NULL); continue; }
        if (c == '>' && c1 == '=') { L.pos += 2; emit_tok(&L, T_GE, ln, 0, 0, NULL); continue; }
        if (c == '+' && c1 == '=') { L.pos += 2; emit_tok(&L, T_PLUSEQ, ln, 0, 0, NULL); continue; }
        if (c == '-' && c1 == '=') { L.pos += 2; emit_tok(&L, T_MINUSEQ, ln, 0, 0, NULL); continue; }
        if (c == '*' && c1 == '=') { L.pos += 2; emit_tok(&L, T_STAREQ, ln, 0, 0, NULL); continue; }
        if (c == '/' && c1 == '=') { L.pos += 2; emit_tok(&L, T_SLASHEQ, ln, 0, 0, NULL); continue; }
        if (c == '%' && c1 == '=') { L.pos += 2; emit_tok(&L, T_PERCENTEQ, ln, 0, 0, NULL); continue; }
        if (c == '&' && c1 == '&') { L.pos += 2; emit_tok(&L, T_ANDAND, ln, 0, 0, NULL); continue; }
        if (c == '|' && c1 == '|') { L.pos += 2; emit_tok(&L, T_OROR, ln, 0, 0, NULL); continue; }
        if (c == '|') { L.pos++; emit_tok(&L, T_PIPE, ln, 0, 0, NULL); continue; }
        switch (c) {
            case '(': L.pos++; emit_tok(&L, T_LP, ln, 0, 0, NULL); continue;
            case ')': L.pos++; emit_tok(&L, T_RP, ln, 0, 0, NULL); continue;
            case '[': L.pos++; emit_tok(&L, T_LB, ln, 0, 0, NULL); continue;
            case ']': L.pos++; emit_tok(&L, T_RB, ln, 0, 0, NULL); continue;
            case '{': L.pos++; emit_tok(&L, T_LC, ln, 0, 0, NULL); continue;
            case '}': L.pos++; emit_tok(&L, T_RC, ln, 0, 0, NULL); continue;
            case ',': L.pos++; emit_tok(&L, T_COMMA, ln, 0, 0, NULL); continue;
            case ';': L.pos++; emit_tok(&L, T_SEMI, ln, 0, 0, NULL); continue;
            case '.': L.pos++; emit_tok(&L, T_DOT, ln, 0, 0, NULL); continue;
            case ':': L.pos++; emit_tok(&L, T_COLON, ln, 0, 0, NULL); continue;
            case '=': L.pos++; emit_tok(&L, T_ASSIGN, ln, 0, 0, NULL); continue;
            case '+': L.pos++; emit_tok(&L, T_PLUS, ln, 0, 0, NULL); continue;
            case '-': L.pos++; emit_tok(&L, T_MINUS, ln, 0, 0, NULL); continue;
            case '*': L.pos++; emit_tok(&L, T_STAR, ln, 0, 0, NULL); continue;
            case '/': L.pos++; emit_tok(&L, T_SLASH, ln, 0, 0, NULL); continue;
            case '%': L.pos++; emit_tok(&L, T_PERCENT, ln, 0, 0, NULL); continue;
            case '<': L.pos++; emit_tok(&L, T_LT, ln, 0, 0, NULL); continue;
            case '>': L.pos++; emit_tok(&L, T_GT, ln, 0, 0, NULL); continue;
            case '!': L.pos++; emit_tok(&L, T_BANG, ln, 0, 0, NULL); continue;
        }
        vix_err(vm, ln, "unexpected character '%c' (0x%02x)", isprint((unsigned char)c) ? c : '?', (unsigned char)c);
    }
    emit_tok(&L, T_EOF, L.line, 0, 0, NULL);
    *out = L.toks;
    *outn = L.n;
}

enum {
    N_NOP, N_BLOCK, N_LET, N_FNDECL, N_IF, N_WHILE, N_FOR, N_RETURN, N_BREAK, N_CONTINUE,
    N_EXPRSTMT, N_ASSIGN, N_IMPORT,
    N_LIT, N_IDENT, N_LIST, N_MAP, N_BINOP, N_UNOP, N_CALL, N_INDEX, N_DOT, N_FN, N_RANGE
};

static Node *nd(VM *vm, int kind, int line) {
    Node *n = arena_alloc(vm->arena, sizeof(Node));
    n->kind = kind;
    n->line = line;
    return n;
}

static void kid(VM *vm, Node *n, Node *k) {
    if (n->nkids >= n->kcap) {
        int ncap = n->kcap ? n->kcap * 2 : 4;
        Node **nk = arena_alloc(vm->arena, (size_t)ncap * sizeof(Node*));
        if (n->nkids) memcpy(nk, n->kids, (size_t)n->nkids * sizeof(Node*));
        n->kids = nk;
        n->kcap = ncap;
    }
    n->kids[n->nkids++] = k;
}

#define K(n, i) ((n)->kids[i])

typedef struct { VM *vm; Token *toks; int n, pos; } Parser;

static Node *parse_block(Parser *p);
static Node *parse_stmt(Parser *p);
static Node *parse_interp(Parser *p, Token *tok);
static int try_parse_expr(VM *vm, const char *src, Node **out);

static Str *unescape_string(VM *vm, const char *raw, long len) {
    SB sb = {0};
    for (long i = 0; i < len; i++) {
        char ch = raw[i];
        if (ch == '\\' && i + 1 < len) {
            char e = raw[i + 1];
            switch (e) {
                case 'n': sb_addc(&sb, '\n'); break;
                case 't': sb_addc(&sb, '\t'); break;
                case 'r': sb_addc(&sb, '\r'); break;
                case '0': sb_addc(&sb, '\0'); break;
                case 'e': sb_addc(&sb, '\x1b'); break;
                case '\\': sb_addc(&sb, '\\'); break;
                case '"': sb_addc(&sb, '"'); break;
                case '{': sb_addc(&sb, '{'); break;
                default: sb_addc(&sb, e); break;
            }
            i++;
        } else {
            sb_addc(&sb, ch);
        }
    }
    Str *out = str_new(vm, sb.b, (long)sb.n);
    sb_free(&sb);
    return out;
}

static long match_brace(const char *s, long open) {
    long depth = 0;
    int in_str = 0;
    for (long i = open; s[i]; i++) {
        char c = s[i];
        if (in_str) {
            if (c == '\\') { if (s[i + 1]) i++; }
            else if (c == '"') in_str = 0;
            continue;
        }
        if (c == '"') { in_str = 1; continue; }
        if (c == '{') depth++;
        else if (c == '}') {
            depth--;
            if (depth == 0) return i;
        }
    }
    return -1;
}

static Token *pk(Parser *p) { return &p->toks[p->pos]; }
static Token *pk2(Parser *p) {
    int i = p->pos + 1;
    if (i >= p->n) i = p->n - 1;
    return &p->toks[i];
}
static Token *pk3(Parser *p) {
    int i = p->pos + 2;
    if (i >= p->n) i = p->n - 1;
    return &p->toks[i];
}
static Token *adv(Parser *p) {
    Token *t = pk(p);
    if (t->type != T_EOF) p->pos++;
    return t;
}
static int at(Parser *p, TokType t) { return pk(p)->type == t; }
static int eat(Parser *p, TokType t) {
    if (at(p, t)) { adv(p); return 1; }
    return 0;
}
static void skip_nl(Parser *p) {
    while (at(p, T_NEWLINE) || at(p, T_SEMI)) adv(p);
}

static const char *tok_show(Token *t) {
    switch (t->type) {
        case T_EOF: return "end of file";
        case T_NEWLINE: return "end of line";
        case T_IDENT: return t->s;
        case T_INT: case T_FLOAT: return "number";
        case T_STRING: return "string";
        default: return "token";
    }
}

static Token *expect(Parser *p, TokType t, const char *what) {
    if (!at(p, t)) {
        vix_err(p->vm, pk(p)->line, "expected %s, got %s", what, tok_show(pk(p)));
    }
    return adv(p);
}

static Token *expect_hint(Parser *p, TokType t, const char *what, const char *hint) {
    if (!at(p, t)) {
        if (hint) set_hint(p->vm, "%s", hint);
        vix_err(p->vm, pk(p)->line, "expected %s, got %s", what, tok_show(pk(p)));
    }
    return adv(p);
}

static Node *parse_expr(Parser *p);

static Node *parse_primary(Parser *p) {
    Token *t = pk(p);
    switch (t->type) {
        case T_INT: {
            adv(p);
            Node *n = nd(p->vm, N_LIT, t->line);
            n->lit = v_int(t->i);
            return n;
        }
        case T_FLOAT: {
            adv(p);
            Node *n = nd(p->vm, N_LIT, t->line);
            n->lit = v_float(t->d);
            return n;
        }
        case T_STRING: {
            adv(p);
            Node *n = nd(p->vm, N_LIT, t->line);
            n->lit = v_obj(V_STR, unescape_string(p->vm, t->s, (long)strlen(t->s)));
            return n;
        }
        case T_ISTRING: {
            adv(p);
            return parse_interp(p, t);
        }
        case T_TRUE: case T_FALSE: {
            adv(p);
            Node *n = nd(p->vm, N_LIT, t->line);
            n->lit = v_bool(t->type == T_TRUE);
            return n;
        }
        case T_NIL: {
            adv(p);
            Node *n = nd(p->vm, N_LIT, t->line);
            n->lit = v_nil();
            return n;
        }
        case T_IDENT: {
            adv(p);
            Node *n = nd(p->vm, N_IDENT, t->line);
            n->name = t->s;
            return n;
        }
        case T_LP: {
            adv(p);
            skip_nl(p);
            Node *e = parse_expr(p);
            skip_nl(p);
            expect(p, T_RP, "')'");
            return e;
        }
        case T_LB: {
            adv(p);
            Node *n = nd(p->vm, N_LIST, t->line);
            skip_nl(p);
            if (!at(p, T_RB)) {
                for (;;) {
                    kid(p->vm, n, parse_expr(p));
                    skip_nl(p);
                    if (eat(p, T_COMMA)) {
                        skip_nl(p);
                        if (at(p, T_RB)) break;
                        continue;
                    }
                    break;
                }
            }
            expect(p, T_RB, "']'");
            return n;
        }
        case T_LC: {
            adv(p);
            Node *n = nd(p->vm, N_MAP, t->line);
            skip_nl(p);
            if (!at(p, T_RC)) {
                for (;;) {
                    Token *kt = pk(p);
                    Node *k;
                    if (kt->type == T_IDENT || kt->type == T_STRING) {
                        adv(p);
                        k = nd(p->vm, N_LIT, kt->line);
                        k->lit = v_obj(V_STR, unescape_string(p->vm, kt->s, (long)strlen(kt->s)));
                    } else if (kt->type == T_INT) {
                        adv(p);
                        k = nd(p->vm, N_LIT, kt->line);
                        k->lit = v_int(kt->i);
                    } else {
                        vix_err(p->vm, kt->line, "expected map key, got %s", tok_show(kt));
                        k = NULL;
                    }
                    expect_hint(p, T_COLON, "':'", "map entries look like  key: value");
                    skip_nl(p);
                    Node *v = parse_expr(p);
                    kid(p->vm, n, k);
                    kid(p->vm, n, v);
                    skip_nl(p);
                    if (eat(p, T_COMMA)) {
                        skip_nl(p);
                        if (at(p, T_RC)) break;
                        continue;
                    }
                    break;
                }
            }
            expect(p, T_RC, "'}'");
            return n;
        }
        case T_FN: {
            adv(p);
            Node *n = nd(p->vm, N_FN, t->line);
            expect(p, T_LP, "'('");
            skip_nl(p);
            int nparams = 0;
            int pcap = 8;
            char **params = arena_alloc(p->vm->arena, (size_t)pcap * sizeof(char*));
            if (!at(p, T_RP)) {
                for (;;) {
                    Token *pt = expect(p, T_IDENT, "parameter name");
                    if (nparams >= pcap) {
                        int nncap = pcap * 2;
                        char **np = arena_alloc(p->vm->arena, (size_t)nncap * sizeof(char*));
                        memcpy(np, params, (size_t)nparams * sizeof(char*));
                        params = np;
                        pcap = nncap;
                    }
                    params[nparams++] = pt->s;
                    skip_nl(p);
                    if (eat(p, T_COMMA)) { skip_nl(p); continue; }
                    break;
                }
            }
            expect(p, T_RP, "')'");
            skip_nl(p);
            n->params = params;
            n->nparams = nparams;
            kid(p->vm, n, parse_block(p));
            return n;
        }
        default:
            vix_err(p->vm, t->line, "expected expression, got %s", tok_show(t));
            return NULL;
    }
}

static Node *parse_postfix(Parser *p) {
    Node *e = parse_primary(p);
    for (;;) {
        Token *t = pk(p);
        if (t->type == T_LP) {
            adv(p);
            Node *c = nd(p->vm, N_CALL, t->line);
            kid(p->vm, c, e);
            skip_nl(p);
            if (!at(p, T_RP)) {
                for (;;) {
                    kid(p->vm, c, parse_expr(p));
                    if (c->nkids > 256) vix_err(p->vm, t->line, "too many arguments (max 256)");
                    skip_nl(p);
                    if (eat(p, T_COMMA)) { skip_nl(p); if (at(p, T_RP)) break; continue; }
                    break;
                }
            }
            expect(p, T_RP, "')'");
            e = c;
        } else if (t->type == T_LB) {
            adv(p);
            Node *ix = nd(p->vm, N_INDEX, t->line);
            kid(p->vm, ix, e);
            skip_nl(p);
            kid(p->vm, ix, parse_expr(p));
            skip_nl(p);
            expect(p, T_RB, "']'");
            e = ix;
        } else if (t->type == T_DOT) {
            adv(p);
            Token *ft = expect(p, T_IDENT, "field name after '.'");
            Node *d = nd(p->vm, N_DOT, t->line);
            d->name = ft->s;
            kid(p->vm, d, e);
            e = d;
        } else {
            break;
        }
    }
    return e;
}

static Node *parse_unary(Parser *p);

static Node *parse_mul(Parser *p) {
    Node *e = parse_unary(p);
    while (at(p, T_STAR) || at(p, T_SLASH) || at(p, T_PERCENT)) {
        Token *t = adv(p);
        skip_nl(p);
        Node *b = nd(p->vm, N_BINOP, t->line);
        b->op = t->type;
        kid(p->vm, b, e);
        kid(p->vm, b, parse_unary(p));
        e = b;
    }
    return e;
}

static Node *parse_add(Parser *p) {
    Node *e = parse_mul(p);
    while (at(p, T_PLUS) || at(p, T_MINUS)) {
        Token *t = adv(p);
        skip_nl(p);
        Node *b = nd(p->vm, N_BINOP, t->line);
        b->op = t->type;
        kid(p->vm, b, e);
        kid(p->vm, b, parse_mul(p));
        e = b;
    }
    return e;
}

static Node *parse_unary(Parser *p) {
    Token *t = pk(p);
    if (t->type == T_MINUS) {
        adv(p);
        Node *u = nd(p->vm, N_UNOP, t->line);
        u->op = T_MINUS;
        kid(p->vm, u, parse_unary(p));
        return u;
    }
    return parse_postfix(p);
}

static Node *parse_range(Parser *p) {
    Node *e = parse_add(p);
    while (at(p, T_DOTDOT)) {
        Token *t = adv(p);
        skip_nl(p);
        Node *r = nd(p->vm, N_RANGE, t->line);
        kid(p->vm, r, e);
        kid(p->vm, r, parse_add(p));
        e = r;
    }
    return e;
}

static Node *parse_pipe(Parser *p) {
    Node *e = parse_range(p);
    while (at(p, T_PIPE)) {
        Token *t = adv(p);
        skip_nl(p);
        Node *b = nd(p->vm, N_BINOP, t->line);
        b->op = T_PIPE;
        kid(p->vm, b, e);
        kid(p->vm, b, parse_range(p));
        e = b;
    }
    return e;
}

static int is_cmp_tok(TokType t) {
    return t == T_EQ || t == T_NEQ || t == T_LT || t == T_LE || t == T_GT || t == T_GE || t == T_IN;
}

static Node *parse_cmp(Parser *p) {
    Node *e = parse_pipe(p);
    while (is_cmp_tok(pk(p)->type)) {
        Token *t = adv(p);
        skip_nl(p);
        Node *b = nd(p->vm, N_BINOP, t->line);
        b->op = t->type;
        kid(p->vm, b, e);
        kid(p->vm, b, parse_pipe(p));
        e = b;
    }
    return e;
}

static Node *parse_not(Parser *p) {
    if (at(p, T_NOT) || at(p, T_BANG)) {
        Token *t = adv(p);
        Node *u = nd(p->vm, N_UNOP, t->line);
        u->op = T_NOT;
        kid(p->vm, u, parse_not(p));
        return u;
    }
    return parse_cmp(p);
}

static Node *parse_and(Parser *p) {
    Node *e = parse_not(p);
    while (at(p, T_AND) || at(p, T_ANDAND)) {
        Token *t = adv(p);
        skip_nl(p);
        Node *b = nd(p->vm, N_BINOP, t->line);
        b->op = T_AND;
        kid(p->vm, b, e);
        kid(p->vm, b, parse_not(p));
        e = b;
    }
    return e;
}

static Node *parse_or(Parser *p) {
    Node *e = parse_and(p);
    while (at(p, T_OR) || at(p, T_OROR)) {
        Token *t = adv(p);
        skip_nl(p);
        Node *b = nd(p->vm, N_BINOP, t->line);
        b->op = T_OR;
        kid(p->vm, b, e);
        kid(p->vm, b, parse_and(p));
        e = b;
    }
    return e;
}

static Node *parse_expr(Parser *p) { return parse_or(p); }

static Node *parse_block(Parser *p) {
    Token *t = expect_hint(p, T_LC, "'{'", "a block opens with '{' and closes with '}' — check the line above");
    Node *b = nd(p->vm, N_BLOCK, t->line);
    skip_nl(p);
    while (!at(p, T_RC) && !at(p, T_EOF)) {
        kid(p->vm, b, parse_stmt(p));
        skip_nl(p);
    }
    expect_hint(p, T_RC, "'}'", "a block opens with '{' and closes with '}' — check the line above");
    return b;
}

static Node *parse_fn_rest(Parser *p, const char *name, int line) {
    Node *n = nd(p->vm, N_FNDECL, line);
    n->name = name;
    expect(p, T_LP, "'('");
    skip_nl(p);
    int nparams = 0;
    int pcap = 8;
    char **params = arena_alloc(p->vm->arena, (size_t)pcap * sizeof(char*));
    if (!at(p, T_RP)) {
        for (;;) {
            Token *pt = expect(p, T_IDENT, "parameter name");
            if (nparams >= pcap) {
                int nncap = pcap * 2;
                char **np = arena_alloc(p->vm->arena, (size_t)nncap * sizeof(char*));
                memcpy(np, params, (size_t)nparams * sizeof(char*));
                params = np;
                pcap = nncap;
            }
            params[nparams++] = pt->s;
            skip_nl(p);
            if (eat(p, T_COMMA)) { skip_nl(p); continue; }
            break;
        }
    }
    expect(p, T_RP, "')'");
    skip_nl(p);
    n->params = params;
    n->nparams = nparams;
    kid(p->vm, n, parse_block(p));
    return n;
}

static Node *parse_stmt(Parser *p) {
    skip_nl(p);
    Token *t = pk(p);
    switch (t->type) {
        case T_EOF:
            return nd(p->vm, N_NOP, t->line);
        case T_LET: {
            adv(p);
            Token *id = expect_hint(p, T_IDENT, "variable name", "name the variable: let count = 0");
            Node *n = nd(p->vm, N_LET, id->line);
            n->name = id->s;
            skip_nl(p);
            if (eat(p, T_ASSIGN)) {
                skip_nl(p);
                kid(p->vm, n, parse_expr(p));
            }
            return n;
        }
        case T_FN: {
            if (pk2(p)->type == T_IDENT && pk3(p)->type == T_LP) {
                adv(p);
                Token *id = adv(p);
                return parse_fn_rest(p, id->s, id->line);
            }
            break;
        }
        case T_IF: {
            adv(p);
            Node *n = nd(p->vm, N_IF, t->line);
            kid(p->vm, n, parse_expr(p));
            skip_nl(p);
            kid(p->vm, n, parse_block(p));
            skip_nl(p);
            if (eat(p, T_ELSE)) {
                skip_nl(p);
                if (at(p, T_IF)) kid(p->vm, n, parse_stmt(p));
                else kid(p->vm, n, parse_block(p));
            }
            return n;
        }
        case T_WHILE: {
            adv(p);
            Node *n = nd(p->vm, N_WHILE, t->line);
            kid(p->vm, n, parse_expr(p));
            skip_nl(p);
            kid(p->vm, n, parse_block(p));
            return n;
        }
        case T_FOR: {
            adv(p);
            Node *n = nd(p->vm, N_FOR, t->line);
            Token *v1 = expect_hint(p, T_IDENT, "loop variable", "loops read: for item in things { ... }");
            n->name = v1->s;
            if (eat(p, T_COMMA)) {
                Token *v2 = expect(p, T_IDENT, "second loop variable");
                n->name2 = v2->s;
            }
            expect_hint(p, T_IN, "'in'", "loops read: for item in things { ... }");
            skip_nl(p);
            kid(p->vm, n, parse_expr(p));
            skip_nl(p);
            kid(p->vm, n, parse_block(p));
            return n;
        }
        case T_RETURN: {
            adv(p);
            Node *n = nd(p->vm, N_RETURN, t->line);
            if (!at(p, T_NEWLINE) && !at(p, T_SEMI) && !at(p, T_RC) && !at(p, T_EOF)) {
                kid(p->vm, n, parse_expr(p));
            }
            return n;
        }
        case T_BREAK:
            adv(p);
            return nd(p->vm, N_BREAK, t->line);
        case T_CONTINUE:
            adv(p);
            return nd(p->vm, N_CONTINUE, t->line);
        case T_LC:
            return parse_block(p);
        case T_IMPORT: {
            adv(p);
            Node *n2 = nd(p->vm, N_IMPORT, t->line);
            kid(p->vm, n2, parse_expr(p));
            if (eat(p, T_AS)) {
                Token *an = expect_hint(p, T_IDENT, "module name after 'as'", "import reads: import \"tools.vix\" as tools");
                n2->name = an->s;
            }
            return n2;
        }
        default:
            break;
    }
    Node *e = parse_expr(p);
    TokType tt = pk(p)->type;
    if (tt == T_ASSIGN || tt == T_PLUSEQ || tt == T_MINUSEQ || tt == T_STAREQ ||
        tt == T_SLASHEQ || tt == T_PERCENTEQ) {
        Token *op = adv(p);
        if (e->kind != N_IDENT && e->kind != N_INDEX && e->kind != N_DOT) {
            set_hint(p->vm, "you can assign to a variable (x = 1), a list item (l[0] = 1) or a map field (m.key = 1)");
            vix_err(p->vm, op->line, "invalid assignment target");
        }
        skip_nl(p);
        Node *rhs = parse_expr(p);
        Node *a = nd(p->vm, N_ASSIGN, op->line);
        a->op = op->type;
        kid(p->vm, a, e);
        kid(p->vm, a, rhs);
        e = a;
    }
    Node *s = nd(p->vm, N_EXPRSTMT, t->line);
    kid(p->vm, s, e);
    return s;
}

static Node *parse_program(VM *vm, const char *src) {
    Token *toks;
    int n;
    lex(vm, src, &toks, &n);
    Parser p = {vm, toks, n, 0};
    Node *prog = nd(vm, N_BLOCK, 1);
    skip_nl(&p);
    while (!at(&p, T_EOF)) {
        kid(vm, prog, parse_stmt(&p));
        skip_nl(&p);
    }
    return prog;
}

static int try_parse_expr(VM *vm, const char *src, Node **out) {
    jmp_buf *saved = xmalloc(sizeof(jmp_buf));
    memcpy(saved, vm->jb, sizeof(jmp_buf));
    vm->try_depth++;
    if (setjmp(vm->jb) != 0) {
        memcpy(vm->jb, saved, sizeof(jmp_buf));
        free(saved);
        vm->try_depth--;
        vm->jb_ok = 1;
        return 0;
    }
    vm->jb_ok = 1;
    Token *toks;
    int n;
    lex(vm, src, &toks, &n);
    Parser p = {vm, toks, n, 0};
    skip_nl(&p);
    Node *e = parse_expr(&p);
    skip_nl(&p);
    int ok = at(&p, T_EOF);
    memcpy(vm->jb, saved, sizeof(jmp_buf));
    free(saved);
    vm->try_depth--;
    vm->jb_ok = 1;
    if (ok) *out = e;
    return ok;
}

static Node *parse_interp(Parser *p, Token *tok) {
    VM *vm = p->vm;
    const char *raw = tok->s;
    long len = (long)strlen(raw);
    Node *acc = NULL;
    SB lit = {0};
    long i = 0;
    while (i < len) {
        char c = raw[i];
        if (c == '\\' && i + 1 < len) {
            if (raw[i + 1] == '{') {
                sb_addc(&lit, '{');
                i += 2;
                continue;
            }
            sb_addc(&lit, '\\');
            sb_addc(&lit, raw[i + 1]);
            i += 2;
            continue;
        }
        if (c == '{') {
            long j = match_brace(raw, i);
            int done = 0;
            if (j > i + 1) {
                long a = i + 1, b = j;
                while (a < b && isspace((unsigned char)raw[a])) a++;
                while (b > a && isspace((unsigned char)raw[b - 1])) b--;
                if (b > a) {
                    char *src = arena_alloc(vm->arena, (size_t)(b - a) + 1);
                    memcpy(src, raw + a, (size_t)(b - a));
                    src[b - a] = 0;
                    Node *e = NULL;
                    if (try_parse_expr(vm, src, &e)) {
                        Node *call = nd(vm, N_CALL, tok->line);
                        Node *callee = nd(vm, N_IDENT, tok->line);
                        callee->name = "str";
                        kid(vm, call, callee);
                        kid(vm, call, e);
                        e = call;
                        if (acc == NULL) {
                            Node *lnode = nd(vm, N_LIT, tok->line);
                            lnode->lit = v_obj(V_STR, unescape_string(vm, lit.b ? lit.b : "", (long)lit.n));
                            acc = lnode;
                        } else if (lit.n > 0) {
                            Node *lnode = nd(vm, N_LIT, tok->line);
                            lnode->lit = v_obj(V_STR, unescape_string(vm, lit.b, (long)lit.n));
                            Node *bo = nd(vm, N_BINOP, tok->line);
                            bo->op = T_PLUS;
                            kid(vm, bo, acc);
                            kid(vm, bo, lnode);
                            acc = bo;
                        }
                        lit.n = 0;
                        if (lit.b) lit.b[0] = 0;
                        if (acc == NULL) {
                            acc = e;
                        } else {
                            Node *bo = nd(vm, N_BINOP, tok->line);
                            bo->op = T_PLUS;
                            kid(vm, bo, acc);
                            kid(vm, bo, e);
                            acc = bo;
                        }
                        i = j + 1;
                        done = 1;
                    }
                }
            }
            if (!done) {
                sb_addc(&lit, '{');
                i++;
            }
            continue;
        }
        sb_addc(&lit, c);
        i++;
    }
    if (lit.n > 0 || acc == NULL) {
        Node *lnode = nd(vm, N_LIT, tok->line);
        lnode->lit = v_obj(V_STR, unescape_string(vm, lit.b ? lit.b : "", (long)lit.n));
        if (acc == NULL) {
            acc = lnode;
        } else {
            Node *bo = nd(vm, N_BINOP, tok->line);
            bo->op = T_PLUS;
            kid(vm, bo, acc);
            kid(vm, bo, lnode);
            acc = bo;
        }
    }
    sb_free(&lit);
    return acc;
}

#include <limits.h>

typedef enum { ES_OK, ES_RETURN, ES_BREAK, ES_CONTINUE } ES;

static const char *vtype_name(VType t);
static long find_sub(const char *hay, long hlen, const char *ned, long nlen);

static Value eval_node(VM *vm, Node *n, Env *env);
static ES exec_node(VM *vm, Node *n, Env *env);
static Value call_value(VM *vm, Value callee, Value *args, int argc);
static Value eval_pipe(VM *vm, Value a, Node *right, Env *env);
static Value pipe_input(VM *vm, Value a);
static Value b_run(VM *vm, Value *args, int argc);
static Value b_exec(VM *vm, Value *args, int argc);
static void hint_name(VM *vm, const char *name, Env *env);
static void hint_map_key(VM *vm, Map *m, const char *name);
static int edit_distance(const char *a, const char *b);

static Value binop(VM *vm, int op, Value a, Value b, int line);

static Value assign_combine(VM *vm, int op, Value old, Value rhs, int line) {
    switch (op) {
        case T_ASSIGN: return rhs;
        case T_PLUSEQ: return binop(vm, T_PLUS, old, rhs, line);
        case T_MINUSEQ: return binop(vm, T_MINUS, old, rhs, line);
        case T_STAREQ: return binop(vm, T_STAR, old, rhs, line);
        case T_SLASHEQ: return binop(vm, T_SLASH, old, rhs, line);
        case T_PERCENTEQ: return binop(vm, T_PERCENT, old, rhs, line);
    }
    vix_err(vm, line, "internal: bad assign op");
    return v_nil();
}

static Value binop(VM *vm, int op, Value a, Value b, int line) {
    if (op == T_AND) return v_bool(truthy(a) && truthy(b));
    if (op == T_OR) return v_bool(truthy(a) || truthy(b));
    if (op == T_IN) {
        if (b.t == V_LIST) {
            List *l = as_list(b);
            for (long i = 0; i < l->count; i++)
                if (value_eq(l->items[i], a, 0)) return v_bool(1);
            return v_bool(0);
        }
        if (b.t == V_STR) {
            Str *x = as_str(b);
            if (a.t != V_STR) vix_err(vm, line, "'in' on a string expects a string on the left, got %s", vtype_name(a.t));
            return v_bool(find_sub(x->chars, x->len, as_str(a)->chars, as_str(a)->len) >= 0);
        }
        if (b.t == V_MAP) return v_bool(map_find(as_map(b), a, 0) != NULL);
        vix_err(vm, line, "'in' works with lists, strings and maps on the right, not %s", vtype_name(b.t));
    }
    if (op == T_EQ) return v_bool(value_eq(a, b, 0));
    if (op == T_NEQ) return v_bool(!value_eq(a, b, 0));
    if (op == T_PLUS) {
        if (is_num(a) && is_num(b)) {
            if (a.t == V_INT && b.t == V_INT) {
                if ((b.as.i > 0 && a.as.i > LLONG_MAX - b.as.i) ||
                    (b.as.i < 0 && a.as.i < LLONG_MIN - b.as.i))
                    vix_err(vm, line, "integer overflow");
                return v_int(a.as.i + b.as.i);
            }
            return v_float(as_double(a) + as_double(b));
        }
        if (a.t == V_STR && b.t == V_STR) {
            Str *x = as_str(a), *y = as_str(b);
            long n = x->len + y->len;
            char *buf = arena_alloc(vm->arena, (size_t)n + 1);
            memcpy(buf, x->chars, (size_t)x->len);
            memcpy(buf + x->len, y->chars, (size_t)y->len);
            buf[n] = 0;
            Str *out = arena_alloc(vm->arena, sizeof(Str));
            out->base.t = V_STR;
            out->len = n;
            out->chars = buf;
            return v_obj(V_STR, out);
        }
        if (a.t == V_LIST && b.t == V_LIST) {
            List *x = as_list(a), *y = as_list(b);
            List *l = list_new(vm);
            for (long i = 0; i < x->count; i++) list_push(vm, l, x->items[i]);
            for (long i = 0; i < y->count; i++) list_push(vm, l, y->items[i]);
            return v_obj(V_LIST, l);
        }
        if ((a.t == V_STR && is_num(b)) || (is_num(a) && b.t == V_STR))
            set_hint(vm, "to join text and numbers, convert first: \"n = \" + str(n)");
        vix_err(vm, line, "cannot add %s and %s (use str() to convert)", vtype_name(a.t), vtype_name(b.t));
    }
    if (op == T_LT || op == T_LE || op == T_GT || op == T_GE) {
        if (a.t == V_STR && b.t == V_STR) {
            int c = strcmp(as_str(a)->chars, as_str(b)->chars);
            switch (op) {
                case T_LT: return v_bool(c < 0);
                case T_LE: return v_bool(c <= 0);
                case T_GT: return v_bool(c > 0);
                case T_GE: return v_bool(c >= 0);
            }
        }
        if (is_num(a) && is_num(b)) {
            if (a.t == V_INT && b.t == V_INT) {
                switch (op) {
                    case T_LT: return v_bool(a.as.i < b.as.i);
                    case T_LE: return v_bool(a.as.i <= b.as.i);
                    case T_GT: return v_bool(a.as.i > b.as.i);
                    case T_GE: return v_bool(a.as.i >= b.as.i);
                }
            }
            double x = as_double(a), y = as_double(b);
            switch (op) {
                case T_LT: return v_bool(x < y);
                case T_LE: return v_bool(x <= y);
                case T_GT: return v_bool(x > y);
                case T_GE: return v_bool(x >= y);
            }
        }
        vix_err(vm, line, "cannot compare %s and %s with an ordering operator — compare values of the same type", vtype_name(a.t), vtype_name(b.t));
    }
    if (is_num(a) && is_num(b)) {
        switch (op) {
            case T_MINUS:
                if (a.t == V_INT && b.t == V_INT) return v_int(a.as.i - b.as.i);
                return v_float(as_double(a) - as_double(b));
            case T_STAR:
                if (a.t == V_INT && b.t == V_INT) {
                    long long r;
                    if (__builtin_mul_overflow(a.as.i, b.as.i, &r))
                        vix_err(vm, line, "integer overflow");
                    return v_int(r);
                }
                return v_float(as_double(a) * as_double(b));
            case T_SLASH: {
                double d = as_double(b);
                if (d == 0.0) {
                    set_hint(vm, "check the denominator — foxes never divide by zero");
                    vix_err(vm, line, "division by zero");
                }
                return v_float(as_double(a) / d);
            }
            case T_PERCENT:
                if (a.t == V_INT && b.t == V_INT) {
                    if (b.as.i == 0) {
                        set_hint(vm, "check the denominator — foxes never divide by zero");
                        vix_err(vm, line, "division by zero");
                    }
                    return v_int(a.as.i % b.as.i);
                }
                return v_float(fmod(as_double(a), as_double(b)));
        }
    }
    vix_err(vm, line, "cannot apply operator to %s and %s", vtype_name(a.t), vtype_name(b.t));
    return v_nil();
}

static const char *vtype_name(VType t) {
    switch (t) {
        case V_NIL: return "nil";
        case V_BOOL: return "bool";
        case V_INT: return "int";
        case V_FLOAT: return "float";
        case V_STR: return "str";
        case V_LIST: return "list";
        case V_MAP: return "map";
        case V_FN: return "fn";
        case V_BOUND: return "fn";
    }
    return "?";
}

static long find_sub(const char *hay, long hlen, const char *ned, long nlen) {
    if (nlen == 0) return 0;
    if (nlen > hlen) return -1;
    for (long i = 0; i <= hlen - nlen; i++) {
        if (memcmp(hay + i, ned, (size_t)nlen) == 0) return i;
    }
    return -1;
}

static Value eval_node(VM *vm, Node *n, Env *env) {
    vm->line = n->line;
    switch (n->kind) {
        case N_NOP: return v_nil();
        case N_LIT: return n->lit;
        case N_IDENT: {
            Value *slot = env_find(env, n->name);
            if (!slot) {
                hint_name(vm, n->name, env);
                vix_err(vm, n->line, "undefined variable '%s' (declare it with: let %s = ...)", n->name, n->name);
            }
            return *slot;
        }
        case N_LIST: {
            List *l = list_new(vm);
            for (int i = 0; i < n->nkids; i++) list_push(vm, l, eval_node(vm, K(n, i), env));
            return v_obj(V_LIST, l);
        }
        case N_MAP: {
            Map *m = map_new(vm);
            for (int i = 0; i + 1 < n->nkids; i += 2) {
                Value k = eval_node(vm, K(n, i), env);
                Value v = eval_node(vm, K(n, i + 1), env);
                map_put(vm, m, k, v);
            }
            return v_obj(V_MAP, m);
        }
        case N_FN: {
            Fn *f = arena_alloc(vm->arena, sizeof(Fn));
            f->base.t = V_FN;
            f->name = NULL;
            f->params = n->params;
            f->nparams = n->nparams;
            f->body = K(n, 0);
            f->env = env;
            return v_obj(V_FN, f);
        }
        case N_RANGE: {
            Value a = eval_node(vm, K(n, 0), env);
            Value b = eval_node(vm, K(n, 1), env);
            if (a.t != V_INT || b.t != V_INT)
                vix_err(vm, n->line, "range bounds must be ints");
            long long step = 1;
            if (n->nkids > 2) {
                Value s = eval_node(vm, K(n, 2), env);
                if (s.t != V_INT) vix_err(vm, n->line, "range step must be an int");
                step = s.as.i;
            }
            if (step == 0) vix_err(vm, n->line, "range step cannot be 0");
            List *l = list_new(vm);
            for (long long i = a.as.i; step > 0 ? i < b.as.i : i > b.as.i; i += step)
                list_push(vm, l, v_int(i));
            return v_obj(V_LIST, l);
        }
        case N_UNOP: {
            Value v = eval_node(vm, K(n, 0), env);
            if (n->op == T_NOT) return v_bool(!truthy(v));
            if (v.t == V_INT) {
                if (v.as.i == LLONG_MIN) vix_err(vm, n->line, "integer overflow");
                return v_int(-v.as.i);
            }
            if (v.t == V_FLOAT) return v_float(-v.as.d);
            vix_err(vm, n->line, "cannot negate %s", vtype_name(v.t));
        }
        case N_BINOP: {
            int op = n->op;
            Value a = eval_node(vm, K(n, 0), env);
            if (op == T_AND && !truthy(a)) return v_bool(0);
            if (op == T_OR && truthy(a)) return v_bool(1);
            if (op == T_PIPE) return eval_pipe(vm, a, K(n, 1), env);
            Value b = eval_node(vm, K(n, 1), env);
            return binop(vm, op, a, b, n->line);
        }
        case N_INDEX: {
            Value obj = eval_node(vm, K(n, 0), env);
            Value idx = eval_node(vm, K(n, 1), env);
            if (obj.t == V_LIST) {
                if (idx.t != V_INT) vix_err(vm, n->line, "list index must be an int, got %s", vtype_name(idx.t));
                List *l = as_list(obj);
                long long i = idx.as.i;
                if (i < 0) i += l->count;
                if (i < 0 || i >= l->count) {
                    if (i == l->count) set_hint(vm, "lists start at 0 — the last item is l[-1]");
                    else set_hint(vm, "valid indexes are 0..%ld and -1..-%ld", l->count - 1, l->count);
                    vix_err(vm, n->line, "list index %lld out of range (length %ld)", idx.as.i, l->count);
                }
                return l->items[i];
            }
            if (obj.t == V_STR) {
                if (idx.t != V_INT) vix_err(vm, n->line, "string index must be an int, got %s", vtype_name(idx.t));
                Str *s = as_str(obj);
                long long i = idx.as.i;
                if (i < 0) i += s->len;
                if (i < 0 || i >= s->len) {
                    if (i == s->len) set_hint(vm, "strings start at 0 — the last character is s[-1]");
                    vix_err(vm, n->line, "string index %lld out of range (length %ld)", idx.as.i, s->len);
                }
                return vstrn(vm, s->chars + i, 1);
            }
            if (obj.t == V_MAP) {
                Value *slot = map_find(as_map(obj), idx, 0);
                if (!slot) {
                    SB kb = {0};
                    value_repr(vm, idx, &kb, 1, 0);
                    vix_err(vm, n->line, "map has no key %s", kb.b ? kb.b : "?");
                }
                return *slot;
            }
            vix_err(vm, n->line, "cannot index %s", vtype_name(obj.t));
        }
        case N_DOT: {
            Value obj = eval_node(vm, K(n, 0), env);
            if (obj.t == V_MAP) {
                Value key = vstr(vm, n->name);
                Value *slot = map_find(as_map(obj), key, 0);
                if (slot) return *slot;
            }
            if (obj.t == V_STR || obj.t == V_LIST || obj.t == V_MAP) {
                Value *b = env_find(vm->globals, n->name);
                if (b && (b->t == V_BOUND || b->t == V_FN)) {
                    Bound *nb = arena_alloc(vm->arena, sizeof(Bound));
                    if (b->t == V_BOUND) {
                        *nb = *as_bound(*b);
                    } else {
                        nb->base.t = V_BOUND;
                        nb->fn = NULL;
                        nb->closure = *b;
                        nb->name = n->name;
                        nb->self = v_nil();
                        nb->method = 0;
                    }
                    nb->self = obj;
                    nb->method = 1;
                    return v_obj(V_BOUND, nb);
                }
                if (obj.t == V_MAP) {
                    hint_map_key(vm, as_map(obj), n->name);
                    vix_err(vm, n->line, "map has no field '%s'", n->name);
                }
                hint_name(vm, n->name, vm->globals);
                vix_err(vm, n->line, "value of type %s has no method '%s'", vtype_name(obj.t), n->name);
            }
            vix_err(vm, n->line, "value of type %s has no field or method '%s'", vtype_name(obj.t), n->name);
        }
        case N_CALL: {
            Value callee = eval_node(vm, K(n, 0), env);
            int argc = n->nkids - 1;
            Value *args = NULL;
            if (argc > 0) args = arena_alloc(vm->arena, (size_t)argc * sizeof(Value));
            for (int i = 0; i < argc; i++) args[i] = eval_node(vm, K(n, i + 1), env);
            vm->line = n->line;
            return call_value(vm, callee, args, argc);
        }
        case N_ASSIGN: {
            Node *target = K(n, 0);
            Value rhs = eval_node(vm, K(n, 1), env);
            if (target->kind == N_IDENT) {
                if (n->op != T_ASSIGN) {
                    Value *slot = env_find(env, target->name);
                    if (!slot) vix_err(vm, n->line, "undefined variable '%s'", target->name);
                    rhs = assign_combine(vm, n->op, *slot, rhs, n->line);
                }
                Value *slot = env_find(env, target->name);
                if (!slot) vix_err(vm, n->line, "undefined variable '%s' (declare it with: let %s = ...)", target->name, target->name);
                *slot = rhs;
                return rhs;
            }
            if (target->kind == N_INDEX) {
                Value obj = eval_node(vm, K(target, 0), env);
                Value idx = eval_node(vm, K(target, 1), env);
                if (obj.t == V_LIST) {
                    if (idx.t != V_INT) vix_err(vm, n->line, "list index must be an int");
                    List *l = as_list(obj);
                    long long i = idx.as.i;
                    if (i < 0) i += l->count;
                    if (i < 0 || i > l->count)
                        vix_err(vm, n->line, "list index %lld out of range (length %ld)", idx.as.i, l->count);
                    if (n->op != T_ASSIGN) {
                        if (i == l->count) vix_err(vm, n->line, "list index %lld out of range (length %ld)", idx.as.i, l->count);
                        rhs = assign_combine(vm, n->op, l->items[i], rhs, n->line);
                    }
                    if (i == l->count) list_push(vm, l, rhs);
                    else l->items[i] = rhs;
                    return rhs;
                }
                if (obj.t == V_MAP) {
                    if (n->op != T_ASSIGN) {
                        Value *slot = map_find(as_map(obj), idx, 0);
                        Value old = slot ? *slot : v_nil();
                        rhs = assign_combine(vm, n->op, old, rhs, n->line);
                    }
                    map_put(vm, as_map(obj), idx, rhs);
                    return rhs;
                }
                if (obj.t == V_STR) vix_err(vm, n->line, "strings are immutable; build a new one with + or slice()");
                vix_err(vm, n->line, "cannot assign into %s", vtype_name(obj.t));
            }
            if (target->kind == N_DOT) {
                Value obj = eval_node(vm, K(target, 0), env);
                if (obj.t != V_MAP) vix_err(vm, n->line, "cannot set field '%s' on %s", target->name, vtype_name(obj.t));
                Value key = vstr(vm, target->name);
                if (n->op != T_ASSIGN) {
                    Value *slot = map_find(as_map(obj), key, 0);
                    Value old = slot ? *slot : v_nil();
                    rhs = assign_combine(vm, n->op, old, rhs, n->line);
                }
                map_put(vm, as_map(obj), key, rhs);
                return rhs;
            }
            vix_err(vm, n->line, "invalid assignment target");
        }
        case N_EXPRSTMT:
            return eval_node(vm, K(n, 0), env);
    }
    vix_err(vm, n->line, "internal: unknown expression kind %d", n->kind);
    return v_nil();
}

static Value call_value(VM *vm, Value callee, Value *args, int argc) {
    if (callee.t == V_BOUND) {
        Bound *b = as_bound(callee);
        if (b->method) {
            Value *args2 = arena_alloc(vm->arena, (size_t)(argc + 1) * sizeof(Value));
            args2[0] = b->self;
            for (int i = 0; i < argc; i++) args2[i + 1] = args[i];
            if (b->fn) return b->fn(vm, args2, argc + 1);
            return call_value(vm, b->closure, args2, argc + 1);
        }
        return b->fn(vm, args, argc);
    }
    if (callee.t == V_FN) {
        Fn *f = as_fn(callee);
        if (argc != f->nparams) {
            if (f->name)
                vix_err(vm, vm->line, "%s() expects %d argument%s, got %d",
                        f->name, f->nparams, f->nparams == 1 ? "" : "s", argc);
            else
                vix_err(vm, vm->line, "function expects %d argument%s, got %d",
                        f->nparams, f->nparams == 1 ? "" : "s", argc);
        }
        Env *e = env_new(vm, f->env);
        for (int i = 0; i < argc; i++) env_define(vm, e, f->params[i], args[i]);
        if (vm->depth >= MAX_DEPTH) vix_err(vm, vm->line, "too much recursion");
        vm->depth++;
        ES st = exec_node(vm, f->body, e);
        vm->depth--;
        if (st == ES_RETURN) {
            Value r = vm->ret;
            vm->ret = v_nil();
            return r;
        }
        return v_nil();
    }
    if (callee.t == V_NIL) set_hint(vm, "nil can't be called — maybe the function forgot its return");
    else if (callee.t == V_STR) set_hint(vm, "strings can't be called — for shell commands use run(\"...\")");
    else if (callee.t == V_INT || callee.t == V_FLOAT) set_hint(vm, "numbers can't be called — did you mean to compare with == ?");
    vix_err(vm, vm->line, "%s is not callable", vtype_name(callee.t));
    return v_nil();
}

static Value pipe_input(VM *vm, Value a) {
    if (a.t == V_STR) return a;
    if (a.t == V_MAP) {
        Value *out = map_find(as_map(a), vstr(vm, "out"), 0);
        if (out && out->t == V_STR) return *out;
    }
    vix_err(vm, vm->line, "pipes carry text — pipe r.out from a run() result, not a %s", vtype_name(a.t));
    return v_nil();
}

static Value eval_pipe(VM *vm, Value a, Node *right, Env *env) {
    if (a.t == V_MAP) {
        Value *out = map_find(as_map(a), vstr(vm, "out"), 0);
        if (out) a = *out;
    }
    if (right->kind == N_CALL && K(right, 0)->kind == N_IDENT) {
        const char *nm = K(right, 0)->name;
        Value *cand = env_find(env, nm);
        if (cand && cand->t == V_BOUND) {
            Bound *b = as_bound(*cand);
            if (b->fn == b_run || b->fn == b_exec) {
                int argc = right->nkids - 1;
                Value *args = arena_alloc(vm->arena, (size_t)(argc + 1) * sizeof(Value));
                for (int i = 0; i < argc; i++) args[i] = eval_node(vm, K(right, i + 1), env);
                args[argc] = pipe_input(vm, a);
                vm->line = right->line;
                return b->fn(vm, args, argc + 1);
            }
        }
        if (cand) {
            int argc = right->nkids - 1;
            Value *args = arena_alloc(vm->arena, (size_t)(argc + 1) * sizeof(Value));
            args[0] = a;
            for (int i = 0; i < argc; i++) args[i + 1] = eval_node(vm, K(right, i + 1), env);
            vm->line = right->line;
            return call_value(vm, *cand, args, argc + 1);
        }
        hint_name(vm, nm, env);
        vix_err(vm, right->line, "undefined variable '%s'", nm);
    }
    Value f = eval_node(vm, right, env);
    if (f.t != V_FN && f.t != V_BOUND)
        vix_err(vm, right->line, "the right side of '|' must be a function or command call, got %s", vtype_name(f.t));
    return call_value(vm, f, &a, 1);
}

static int edit_distance(const char *a, const char *b) {
    int la = (int)strlen(a), lb = (int)strlen(b);
    if (la == 0 || lb == 0) return la + lb;
    if (la > 31 || lb > 31) return strcmp(a, b) == 0 ? 0 : 99;
    if (la - lb > 3 || lb - la > 3) return 99;
    int dp[32][32];
    for (int i = 0; i <= la; i++) dp[i][0] = i;
    for (int j = 0; j <= lb; j++) dp[0][j] = j;
    for (int i = 1; i <= la; i++) {
        for (int j = 1; j <= lb; j++) {
            int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int m = dp[i - 1][j] + 1;
            if (dp[i][j - 1] + 1 < m) m = dp[i][j - 1] + 1;
            if (dp[i - 1][j - 1] + cost < m) m = dp[i - 1][j - 1] + cost;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] &&
                dp[i - 2][j - 2] + 1 < m)
                m = dp[i - 2][j - 2] + 1;
            dp[i][j] = m;
        }
    }
    return dp[la][lb];
}

static void hint_name(VM *vm, const char *name, Env *env) {
    char best[64] = {0};
    int bestd = 99;
    char bestkw[16] = {0};
    int bestkwd = 99;
    for (Env *e = env; e; e = e->parent) {
        Map *m = &e->vars;
        for (long i = 0; i < m->count; i++) {
            if (m->entries[i].k.t != V_STR) continue;
            const char *ks = as_str(m->entries[i].k)->chars;
            int d = edit_distance(name, ks);
            if (d < bestd) {
                bestd = d;
                snprintf(best, sizeof best, "%s", ks);
            }
        }
    }
    for (int i = 0; KW[i].w; i++) {
        int d = edit_distance(name, KW[i].w);
        if (d < bestkwd) {
            bestkwd = d;
            snprintf(bestkw, sizeof bestkw, "%s", KW[i].w);
        }
    }
    if (bestkw[0] && bestkwd <= 2 && bestkwd < bestd) {
        set_hint(vm, "did you mean the keyword '%s'?", bestkw);
    } else if (best[0] && bestd <= 3 && bestd <= 2 + (int)strlen(name) / 4) {
        set_hint(vm, "did you mean '%s'?", best);
    }
}

static void hint_map_key(VM *vm, Map *m, const char *name) {
    char best[64] = {0};
    int bestd = 99;
    SB all = {0};
    int count = 0;
    for (long i = 0; i < m->count && count < 8; i++) {
        if (m->entries[i].k.t != V_STR) continue;
        const char *ks = as_str(m->entries[i].k)->chars;
        int d = edit_distance(name, ks);
        if (d < bestd) {
            bestd = d;
            snprintf(best, sizeof best, "%s", ks);
        }
        if (count) sb_add(&all, ", ");
        sb_add(&all, ks);
        count++;
    }
    if (best[0] && bestd <= 3 && bestd <= 2 + (int)strlen(name) / 4)
        set_hint(vm, "did you mean '%s'?", best);
    else if (count)
        set_hint(vm, "this map has: %s", all.b ? all.b : "");
    sb_free(&all);
}

static char *arena_strdup(VM *vm, const char *s) {
    size_t n = strlen(s);
    char *out = arena_alloc(vm->arena, n + 1);
    memcpy(out, s, n + 1);
    return out;
}

static char *read_file_into(VM *vm, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        set_hint(vm, "check the path — imports are relative to the importing script's folder");
        vix_err(vm, vm->line, "import: cannot open '%s': %s", path, strerror(errno));
    }
    SB sb = {0};
    char buf[65536];
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, f)) > 0) sb_addn(&sb, buf, k);
    fclose(f);
    char *out = arena_alloc(vm->arena, sb.n + 1);
    if (sb.n) memcpy(out, sb.b, sb.n);
    out[sb.n] = 0;
    sb_free(&sb);
    return out;
}

static char *import_resolve(VM *vm, const char *path) {
    if (path[0] == '/') {
        if (access(path, R_OK) == 0) return arena_strdup(vm, path);
        set_hint(vm, "check the path — imports are relative to the importing script's folder");
        vix_err(vm, vm->line, "import: cannot find '%s'", path);
    }
    const char *f = vm->file;
    if (f && strcmp(f, "<repl>") != 0 && strcmp(f, "-e") != 0) {
        const char *slash = strrchr(f, '/');
        if (slash) {
            size_t dlen = (size_t)(slash - f);
            char *p = arena_alloc(vm->arena, dlen + strlen(path) + 2);
            memcpy(p, f, dlen);
            p[dlen] = '/';
            strcpy(p + dlen + 1, path);
            if (access(p, R_OK) == 0) return p;
        }
    }
    if (access(path, R_OK) == 0) return arena_strdup(vm, path);
    char cwd[4096];
    if (getcwd(cwd, sizeof cwd)) {
        char *p = arena_alloc(vm->arena, strlen(cwd) + strlen(path) + 2);
        strcpy(p, cwd);
        strcat(p, "/");
        strcat(p, path);
        if (access(p, R_OK) == 0) return p;
    }
    set_hint(vm, "check the path — imports are relative to the importing script's folder");
    vix_err(vm, vm->line, "import: cannot find '%s'", path);
}

static char *import_stem(const char *path) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    size_t n = dot && dot != base ? (size_t)(dot - base) : strlen(base);
    char *out = xmalloc(n + 3);
    size_t j = 0;
    if (isdigit((unsigned char)base[0])) out[j++] = '_';
    for (size_t i = 0; i < n; i++) {
        char c = base[i];
        out[j++] = (isalnum((unsigned char)c) || c == '_') ? c : '_';
    }
    out[j] = 0;
    if (j == 0) { out[0] = 'm'; out[1] = '_'; out[2] = 0; }
    return out;
}

static ES exec_node(VM *vm, Node *n, Env *env) {
    vm->line = n->line;
    switch (n->kind) {
        case N_NOP:
            return ES_OK;
        case N_BLOCK: {
            Env *benv = env_new(vm, env);
            for (int i = 0; i < n->nkids; i++) {
                ES st = exec_node(vm, K(n, i), benv);
                if (st != ES_OK) return st;
            }
            return ES_OK;
        }
        case N_LET: {
            Value v = v_nil();
            if (n->nkids > 0) v = eval_node(vm, K(n, 0), env);
            env_define(vm, env, n->name, v);
            return ES_OK;
        }
        case N_FNDECL: {
            Fn *f = arena_alloc(vm->arena, sizeof(Fn));
            f->base.t = V_FN;
            f->name = n->name;
            f->params = n->params;
            f->nparams = n->nparams;
            f->body = K(n, 0);
            f->env = env;
            env_define(vm, env, n->name, v_obj(V_FN, f));
            return ES_OK;
        }
        case N_IF: {
            Value c = eval_node(vm, K(n, 0), env);
            if (truthy(c)) return exec_node(vm, K(n, 1), env);
            if (n->nkids > 2) return exec_node(vm, K(n, 2), env);
            return ES_OK;
        }
        case N_WHILE: {
            for (;;) {
                Value c = eval_node(vm, K(n, 0), env);
                if (!truthy(c)) break;
                ES st = exec_node(vm, K(n, 1), env);
                if (st == ES_RETURN) return ES_RETURN;
                if (st == ES_BREAK) break;
            }
            return ES_OK;
        }
        case N_FOR: {
            Node *iter = K(n, 0);
            Node *body = K(n, 1);
            if (iter->kind == N_RANGE) {
                Value a = eval_node(vm, K(iter, 0), env);
                Value b = eval_node(vm, K(iter, 1), env);
                if (a.t != V_INT || b.t != V_INT) vix_err(vm, n->line, "range bounds must be ints");
                long long step = 1;
                if (iter->nkids > 2) {
                    Value s = eval_node(vm, K(iter, 2), env);
                    if (s.t != V_INT) vix_err(vm, n->line, "range step must be an int");
                    step = s.as.i;
                }
                if (step == 0) vix_err(vm, n->line, "range step cannot be 0");
                for (long long i = a.as.i; step > 0 ? i < b.as.i : i > b.as.i; i += step) {
                    Env *fe = env_new(vm, env);
                    env_define(vm, fe, n->name, v_int(i));
                    ES st = exec_node(vm, body, fe);
                    if (st == ES_RETURN) return ES_RETURN;
                    if (st == ES_BREAK) break;
                }
                return ES_OK;
            }
            Value coll = eval_node(vm, iter, env);
            if (coll.t == V_LIST) {
                List *l = as_list(coll);
                long count = l->count;
                for (long i = 0; i < count; i++) {
                    Env *fe = env_new(vm, env);
                    env_define(vm, fe, n->name, l->items[i]);
                    if (n->name2) env_define(vm, fe, n->name2, v_int(i));
                    ES st = exec_node(vm, body, fe);
                    if (st == ES_RETURN) return ES_RETURN;
                    if (st == ES_BREAK) break;
                }
                return ES_OK;
            }
            if (coll.t == V_STR) {
                Str *s = as_str(coll);
                for (long i = 0; i < s->len; i++) {
                    Env *fe = env_new(vm, env);
                    env_define(vm, fe, n->name, vstrn(vm, s->chars + i, 1));
                    if (n->name2) env_define(vm, fe, n->name2, v_int(i));
                    ES st = exec_node(vm, body, fe);
                    if (st == ES_RETURN) return ES_RETURN;
                    if (st == ES_BREAK) break;
                }
                return ES_OK;
            }
            if (coll.t == V_MAP) {
                Map *m = as_map(coll);
                long count = m->count;
                for (long i = 0; i < count; i++) {
                    Env *fe = env_new(vm, env);
                    env_define(vm, fe, n->name, m->entries[i].k);
                    if (n->name2) env_define(vm, fe, n->name2, m->entries[i].v);
                    ES st = exec_node(vm, body, fe);
                    if (st == ES_RETURN) return ES_RETURN;
                    if (st == ES_BREAK) break;
                }
                return ES_OK;
            }
            vix_err(vm, n->line, "cannot iterate over %s", vtype_name(coll.t));
        }
        case N_RETURN:
            vm->ret = n->nkids > 0 ? eval_node(vm, K(n, 0), env) : v_nil();
            return ES_RETURN;
        case N_BREAK:
            return ES_BREAK;
        case N_CONTINUE:
            return ES_CONTINUE;
        case N_IMPORT: {
            Value pv = eval_node(vm, K(n, 0), env);
            if (pv.t != V_STR) {
                set_hint(vm, "import reads: import \"tools.vix\" as tools");
                vix_err(vm, n->line, "import expects a string path, got %s", vtype_name(pv.t));
            }
            char *resolved = import_resolve(vm, as_str(pv)->chars);
            Value *cached = map_find(vm->imports, vstr(vm, resolved), 0);
            Value exports;
            if (cached) {
                exports = *cached;
            } else {
                for (int i = 0; i < vm->idepth; i++) {
                    if (strcmp(vm->istack[i], resolved) == 0)
                        vix_err(vm, n->line, "circular import of '%s'", resolved);
                }
                if (vm->idepth >= 32) vix_err(vm, n->line, "imports nested too deeply");
                char *src = read_file_into(vm, resolved);
                vm->istack[vm->idepth++] = resolved;
                const char *savefile = vm->file;
                int saveline = vm->line;
                vm->file = resolved;
                Node *prog = parse_program(vm, src);
                Env *menv = env_new(vm, vm->globals);
                for (int i = 0; i < prog->nkids; i++) {
                    ES st = exec_node(vm, K(prog, i), menv);
                    if (st != ES_OK) break;
                }
                vm->file = savefile;
                vm->line = saveline;
                vm->idepth--;
                exports = v_obj(V_MAP, &menv->vars);
                map_put(vm, vm->imports, vstr(vm, resolved), exports);
            }
            const char *name = n->name ? n->name : import_stem(resolved);
            env_define(vm, env, name, exports);
            return ES_OK;
        }
        case N_EXPRSTMT:
        case N_ASSIGN:
            eval_node(vm, n, env);
            return ES_OK;
    }
    vix_err(vm, n->line, "internal: unknown statement kind %d", n->kind);
    return ES_OK;
}

static Str *arg_str(VM *vm, Value *args, const char *who, int i) {
    if (args[i].t != V_STR) vix_err(vm, vm->line, "%s() expects a string for argument %d, got %s", who, i + 1, vtype_name(args[i].t));
    return as_str(args[i]);
}

static long long arg_int(VM *vm, Value *args, const char *who, int i) {
    if (args[i].t != V_INT) vix_err(vm, vm->line, "%s() expects an int for argument %d, got %s", who, i + 1, vtype_name(args[i].t));
    return args[i].as.i;
}

static double arg_num(VM *vm, Value *args, const char *who, int i) {
    if (!is_num(args[i])) vix_err(vm, vm->line, "%s() expects a number for argument %d, got %s", who, i + 1, vtype_name(args[i].t));
    return as_double(args[i]);
}

static List *arg_list(VM *vm, Value *args, const char *who, int i) {
    if (args[i].t != V_LIST) vix_err(vm, vm->line, "%s() expects a list for argument %d, got %s", who, i + 1, vtype_name(args[i].t));
    return as_list(args[i]);
}

static Map *arg_map(VM *vm, Value *args, const char *who, int i) {
    if (args[i].t != V_MAP) vix_err(vm, vm->line, "%s() expects a map for argument %d, got %s", who, i + 1, vtype_name(args[i].t));
    return as_map(args[i]);
}

static void need_args(VM *vm, int argc, int lo, int hi, const char *who) {
    if (argc >= lo && (hi < 0 || argc <= hi)) return;
    if (lo == hi)
        vix_err(vm, vm->line, "%s() expects %d argument%s, got %d", who, lo, lo == 1 ? "" : "s", argc);
    else if (hi < 0)
        vix_err(vm, vm->line, "%s() expects at least %d argument%s, got %d", who, lo, lo == 1 ? "" : "s", argc);
    else
        vix_err(vm, vm->line, "%s() expects %d to %d arguments, got %d", who, lo, hi, argc);
}

static Value b_print(VM *vm, Value *args, int argc) {
    SB sb = {0};
    for (int i = 0; i < argc; i++) {
        if (i) sb_addc(&sb, ' ');
        value_repr(vm, args[i], &sb, 0, 0);
    }
    sb_addc(&sb, '\n');
    fwrite(sb.b, 1, sb.n, stdout);
    fflush(stdout);
    sb_free(&sb);
    return v_nil();
}

static Value b_write(VM *vm, Value *args, int argc) {
    SB sb = {0};
    for (int i = 0; i < argc; i++) value_repr(vm, args[i], &sb, 0, 0);
    fwrite(sb.b, 1, sb.n, stdout);
    fflush(stdout);
    sb_free(&sb);
    return v_nil();
}

static Value b_eprint(VM *vm, Value *args, int argc) {
    SB sb = {0};
    for (int i = 0; i < argc; i++) {
        if (i) sb_addc(&sb, ' ');
        value_repr(vm, args[i], &sb, 0, 0);
    }
    sb_addc(&sb, '\n');
    fwrite(sb.b, 1, sb.n, stderr);
    sb_free(&sb);
    return v_nil();
}

static Value b_ewrite(VM *vm, Value *args, int argc) {
    SB sb = {0};
    for (int i = 0; i < argc; i++) value_repr(vm, args[i], &sb, 0, 0);
    fwrite(sb.b, 1, sb.n, stderr);
    sb_free(&sb);
    return v_nil();
}

static Value b_len(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "len");
    Value v = args[0];
    if (v.t == V_STR) return v_int(as_str(v)->len);
    if (v.t == V_LIST) return v_int(as_list(v)->count);
    if (v.t == V_MAP) return v_int(as_map(v)->count);
    vix_err(vm, vm->line, "len() expects a string, list or map, got %s", vtype_name(v.t));
    return v_nil();
}

static Value b_type(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "type");
    return vstr(vm, vtype_name(args[0].t));
}

static Value b_str(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "str");
    return value_to_strvalue(vm, args[0], 0);
}

static Value b_repr(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "repr");
    return value_to_strvalue(vm, args[0], 1);
}

static Value b_int(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "int");
    Value v = args[0];
    if (v.t == V_INT) return v;
    if (v.t == V_FLOAT) {
        double d = v.as.d;
        if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0))
            vix_err(vm, vm->line, "int() cannot convert %g — it does not fit a 64-bit integer", d);
        return v_int((long long)d);
    }
    if (v.t == V_BOOL) return v_int(v.as.b);
    if (v.t == V_STR) {
        Str *s = as_str(v);
        char *end;
        errno = 0;
        long long r = strtoll(s->chars, &end, 10);
        while (*end && isspace((unsigned char)*end)) end++;
        if (end == s->chars || errno == ERANGE || *end)
            vix_err(vm, vm->line, "int() cannot parse '%s'", s->chars);
        return v_int(r);
    }
    vix_err(vm, vm->line, "int() cannot convert %s", vtype_name(v.t));
    return v_nil();
}

static Value b_float(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "float");
    Value v = args[0];
    if (is_num(v)) return v_float(as_double(v));
    if (v.t == V_BOOL) return v_float(v.as.b);
    if (v.t == V_STR) {
        Str *s = as_str(v);
        char *end;
        errno = 0;
        double r = strtod(s->chars, &end);
        while (*end && isspace((unsigned char)*end)) end++;
        if (end == s->chars || *end)
            vix_err(vm, vm->line, "float() cannot parse '%s'", s->chars);
        return v_float(r);
    }
    vix_err(vm, vm->line, "float() cannot convert %s", vtype_name(v.t));
    return v_nil();
}

static Value b_chr(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "chr");
    long long c = arg_int(vm, args, "chr", 0);
    if (c < 0 || c > 0x10FFFF) vix_err(vm, vm->line, "chr() out of range");
    char buf[8];
    long n = 0;
    if (c < 0x80) buf[n++] = (char)c;
    else if (c < 0x800) {
        buf[n++] = (char)(0xC0 | (c >> 6));
        buf[n++] = (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        buf[n++] = (char)(0xE0 | (c >> 12));
        buf[n++] = (char)(0x80 | ((c >> 6) & 0x3F));
        buf[n++] = (char)(0x80 | (c & 0x3F));
    } else {
        buf[n++] = (char)(0xF0 | (c >> 18));
        buf[n++] = (char)(0x80 | ((c >> 12) & 0x3F));
        buf[n++] = (char)(0x80 | ((c >> 6) & 0x3F));
        buf[n++] = (char)(0x80 | (c & 0x3F));
    }
    return vstrn(vm, buf, n);
}

/* byte(n) — one raw byte 0..255 (chr() produces UTF-8 text, not bytes) */
static Value b_byte(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "byte");
    long long c = arg_int(vm, args, "byte", 0);
    if (c < 0 || c > 255) vix_err(vm, vm->line, "byte() out of range (0..255)");
    char buf[1] = { (char)c };
    return vstrn(vm, buf, 1);
}

static Value b_ord(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "ord");
    Str *s = arg_str(vm, args, "ord", 0);
    if (s->len == 0) vix_err(vm, vm->line, "ord() of empty string");
    unsigned char c = (unsigned char)s->chars[0];
    if (c < 0x80) return v_int(c);
    long long r = 0;
    long n = s->len;
    if ((c & 0xE0) == 0xC0 && n >= 2)
        r = ((c & 0x1F) << 6) | (s->chars[1] & 0x3F);
    else if ((c & 0xF0) == 0xE0 && n >= 3)
        r = ((c & 0x0F) << 12) | ((s->chars[1] & 0x3F) << 6) | (s->chars[2] & 0x3F);
    else if ((c & 0xF8) == 0xF0 && n >= 4)
        r = ((c & 0x07) << 18) | ((s->chars[1] & 0x3F) << 12) | ((s->chars[2] & 0x3F) << 6) | (s->chars[3] & 0x3F);
    else
        vix_err(vm, vm->line, "ord() of invalid utf-8");
    return v_int(r);
}

static Value b_sqrt(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "sqrt");
    return v_float(sqrt(arg_num(vm, args, "sqrt", 0)));
}

static Value b_pow(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "pow");
    return v_float(pow(arg_num(vm, args, "pow", 0), arg_num(vm, args, "pow", 1)));
}

static int sort_cmp(const void *pa, const void *pb) {
    Value a = *(const Value*)pa, b = *(const Value*)pb;
    if (is_num(a) && is_num(b)) {
        if (a.t == V_INT && b.t == V_INT)
            return a.as.i < b.as.i ? -1 : a.as.i > b.as.i ? 1 : 0;
        double x = as_double(a), y = as_double(b);
        return x < y ? -1 : x > y ? 1 : 0;
    }
    if (a.t == V_STR && b.t == V_STR)
        return strcmp(as_str(a)->chars, as_str(b)->chars);
    if (a.t == V_LIST && b.t == V_LIST) {
        List *x = as_list(a), *y = as_list(b);
        long n = x->count < y->count ? x->count : y->count;
        for (long i = 0; i < n; i++) {
            int c = sort_cmp(&x->items[i], &y->items[i]);
            if (c != 0) return c;
        }
        return x->count < y->count ? -1 : x->count > y->count ? 1 : 0;
    }
    return a.t < b.t ? -1 : a.t > b.t ? 1 : 0;
}

static Value b_min(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, -1, "min");
    Value *items = args;
    int count = argc;
    List *tmp = NULL;
    if (argc == 1 && args[0].t == V_LIST) {
        tmp = as_list(args[0]);
        items = tmp->items;
        count = (int)tmp->count;
        if (count == 0) vix_err(vm, vm->line, "min() of empty list");
    }
    Value best = items[0];
    for (int i = 1; i < count; i++)
        if (sort_cmp(&items[i], &best) < 0) best = items[i];
    return best;
}

static Value b_max(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, -1, "max");
    Value *items = args;
    int count = argc;
    List *tmp = NULL;
    if (argc == 1 && args[0].t == V_LIST) {
        tmp = as_list(args[0]);
        items = tmp->items;
        count = (int)tmp->count;
        if (count == 0) vix_err(vm, vm->line, "max() of empty list");
    }
    Value best = items[0];
    for (int i = 1; i < count; i++)
        if (sort_cmp(&items[i], &best) > 0) best = items[i];
    return best;
}

static Value b_range(VM *vm, Value *args, int argc) {
    if (argc < 1 || argc > 3) vix_err(vm, vm->line, "range() expects 1 to 3 arguments, got %d", argc);
    long long a = 0, b, step = 1;
    if (argc == 1) {
        b = arg_int(vm, args, "range", 0);
    } else {
        a = arg_int(vm, args, "range", 0);
        b = arg_int(vm, args, "range", 1);
        if (argc == 3) step = arg_int(vm, args, "range", 2);
    }
    if (step == 0) vix_err(vm, vm->line, "range() step cannot be 0");
    List *l = list_new(vm);
    for (long long i = a; step > 0 ? i < b : i > b; i += step) list_push(vm, l, v_int(i));
    return v_obj(V_LIST, l);
}

static Value b_push(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, -1, "push");
    List *l = arg_list(vm, args, "push", 0);
    for (int i = 1; i < argc; i++) list_push(vm, l, args[i]);
    return args[0];
}

static Value b_pop(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 2, "pop");
    List *l = arg_list(vm, args, "pop", 0);
    if (l->count == 0) vix_err(vm, vm->line, "pop() of empty list");
    long long i = l->count - 1;
    if (argc == 2) {
        i = arg_int(vm, args, "pop", 1);
        if (i < 0) i += l->count;
        if (i < 0 || i >= l->count) vix_err(vm, vm->line, "pop() index out of range");
    }
    Value v = l->items[i];
    for (long j = i; j < l->count - 1; j++) l->items[j] = l->items[j + 1];
    l->count--;
    return v;
}

static Value b_insert(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 3, 3, "insert");
    List *l = arg_list(vm, args, "insert", 0);
    long long i = arg_int(vm, args, "insert", 1);
    if (i < 0) i += l->count + 1;
    if (i < 0 || i > l->count) vix_err(vm, vm->line, "insert() index out of range");
    list_push(vm, l, v_nil());
    for (long j = l->count - 1; j > i; j--) l->items[j] = l->items[j - 1];
    l->items[i] = args[2];
    return args[0];
}

static Value b_trim(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 2, "trim");
    Str *s = arg_str(vm, args, "trim", 0);
    const char *set = NULL;
    long setlen = 0;
    if (argc == 2) {
        Str *cs = arg_str(vm, args, "trim", 1);
        set = cs->chars;
        setlen = cs->len;
    }
    long a = 0, b = s->len;
    while (a < b) {
        char c = s->chars[a];
        if (set) {
            int found = 0;
            for (long i = 0; i < setlen; i++)
                if (set[i] == c) { found = 1; break; }
            if (!found) break;
        } else if (!isspace((unsigned char)c)) break;
        a++;
    }
    while (b > a) {
        char c = s->chars[b - 1];
        if (set) {
            int found = 0;
            for (long i = 0; i < setlen; i++)
                if (set[i] == c) { found = 1; break; }
            if (!found) break;
        } else if (!isspace((unsigned char)c)) break;
        b--;
    }
    return vstrn(vm, s->chars + a, b - a);
}

static Value b_slice(VM *vm, Value *args, int argc) {
    if (argc < 2 || argc > 3) vix_err(vm, vm->line, "slice() expects 2 or 3 arguments, got %d", argc);
    Value v = args[0];
    long len;
    if (v.t == V_STR) len = as_str(v)->len;
    else if (v.t == V_LIST) len = as_list(v)->count;
    else vix_err(vm, vm->line, "slice() expects a string or list, got %s", vtype_name(v.t));
    long long start = arg_int(vm, args, "slice", 1);
    long long end = len;
    if (argc == 3) end = arg_int(vm, args, "slice", 2);
    if (start < 0) start += len;
    if (end < 0) end += len;
    if (start < 0) start = 0;
    if (end > len) end = len;
    if (end < start) end = start;
    if (v.t == V_STR) {
        Str *s = as_str(v);
        return vstrn(vm, s->chars + start, end - start);
    }
    List *src = as_list(v);
    List *out = list_new(vm);
    for (long long i = start; i < end; i++) list_push(vm, out, src->items[i]);
    return v_obj(V_LIST, out);
}

static Value b_del(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "del");
    Map *m = arg_map(vm, args, "del", 0);
    for (long i = 0; i < m->count; i++) {
        if (value_eq(m->entries[i].k, args[1], 0)) {
            for (long j = i; j < m->count - 1; j++) m->entries[j] = m->entries[j + 1];
            m->count--;
            return args[0];
        }
    }
    return args[0];
}

static Value b_read(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "read");
    Str *path = arg_str(vm, args, "read", 0);
    FILE *f = fopen(path->chars, "rb");
    if (!f) vix_err(vm, vm->line, "read: cannot open '%s': %s", path->chars, strerror(errno));
    SB sb = {0};
    char buf[65536];
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, f)) > 0) sb_addn(&sb, buf, k);
    int bad = ferror(f);
    fclose(f);
    if (bad) {
        sb_free(&sb);
        vix_err(vm, vm->line, "read: error reading '%s'", path->chars);
    }
    Value out = vstrn(vm, sb.b ? sb.b : "", (long)sb.n);
    sb_free(&sb);
    return out;
}

static Value b_write_file(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "write_file");
    Str *path = arg_str(vm, args, "write_file", 0);
    Str *data = arg_str(vm, args, "write_file", 1);
    FILE *f = fopen(path->chars, "wb");
    if (!f) vix_err(vm, vm->line, "write_file: cannot open '%s': %s", path->chars, strerror(errno));
    if (data->len && fwrite(data->chars, 1, (size_t)data->len, f) != (size_t)data->len) {
        fclose(f);
        vix_err(vm, vm->line, "write_file: error writing '%s'", path->chars);
    }
    fclose(f);
    return v_nil();
}

static Value b_append_file(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "append_file");
    Str *path = arg_str(vm, args, "append_file", 0);
    Str *data = arg_str(vm, args, "append_file", 1);
    FILE *f = fopen(path->chars, "ab");
    if (!f) vix_err(vm, vm->line, "append_file: cannot open '%s': %s", path->chars, strerror(errno));
    if (data->len && fwrite(data->chars, 1, (size_t)data->len, f) != (size_t)data->len) {
        fclose(f);
        vix_err(vm, vm->line, "append_file: error writing '%s'", path->chars);
    }
    fclose(f);
    return v_nil();
}

static Value b_exists(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "exists");
    Str *path = arg_str(vm, args, "exists", 0);
    struct stat st;
    return v_bool(stat(path->chars, &st) == 0);
}

static Value b_is_file(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "is_file");
    Str *path = arg_str(vm, args, "is_file", 0);
    struct stat st;
    return v_bool(stat(path->chars, &st) == 0 && S_ISREG(st.st_mode));
}

static Value b_is_dir(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "is_dir");
    Str *path = arg_str(vm, args, "is_dir", 0);
    struct stat st;
    return v_bool(stat(path->chars, &st) == 0 && S_ISDIR(st.st_mode));
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static Value b_ls(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "ls");
    Str *path = arg_str(vm, args, "ls", 0);
    DIR *d = opendir(path->chars);
    if (!d) vix_err(vm, vm->line, "ls: cannot open '%s': %s", path->chars, strerror(errno));
    List *l = list_new(vm);
    char **names = NULL;
    long n = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (n >= cap) {
            cap = cap ? cap * 2 : 16;
            char **nn = arena_alloc(vm->arena, (size_t)cap * sizeof(char*));
            if (n) memcpy(nn, names, (size_t)n * sizeof(char*));
            names = nn;
        }
        size_t len = strlen(de->d_name);
        char *cpy = arena_alloc(vm->arena, len + 1);
        memcpy(cpy, de->d_name, len + 1);
        names[n++] = cpy;
    }
    closedir(d);
    if (n > 1) qsort(names, (size_t)n, sizeof(char*), name_cmp);
    for (long i = 0; i < n; i++) list_push(vm, l, vstr(vm, names[i]));
    return v_obj(V_LIST, l);
}

static Value b_mkdir(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "mkdir");
    Str *path = arg_str(vm, args, "mkdir", 0);
    if (mkdir(path->chars, 0755) != 0 && errno != EEXIST)
        vix_err(vm, vm->line, "mkdir: cannot create '%s': %s", path->chars, strerror(errno));
    return v_nil();
}

static Value b_chmod(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "chmod");
    Str *path = arg_str(vm, args, "chmod", 0);
    long long mode = arg_int(vm, args, "chmod", 1);
    if (chmod(path->chars, (mode_t)mode) != 0)
        vix_err(vm, vm->line, "chmod: cannot change '%s': %s", path->chars, strerror(errno));
    return v_nil();
}

static Value b_rm(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "rm");
    Str *path = arg_str(vm, args, "rm", 0);
    struct stat st;
    if (stat(path->chars, &st) != 0) return v_bool(0);
    if (remove(path->chars) != 0)
        vix_err(vm, vm->line, "rm: cannot remove '%s': %s", path->chars, strerror(errno));
    return v_bool(1);
}

static Value b_move(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "move");
    Str *a = arg_str(vm, args, "move", 0);
    Str *b = arg_str(vm, args, "move", 1);
    if (rename(a->chars, b->chars) != 0)
        vix_err(vm, vm->line, "move: cannot move '%s' to '%s': %s", a->chars, b->chars, strerror(errno));
    return v_nil();
}

static Value b_copy(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "copy");
    Str *a = arg_str(vm, args, "copy", 0);
    Str *b = arg_str(vm, args, "copy", 1);
    FILE *in = fopen(a->chars, "rb");
    if (!in) vix_err(vm, vm->line, "copy: cannot open '%s': %s", a->chars, strerror(errno));
    FILE *out = fopen(b->chars, "wb");
    if (!out) {
        fclose(in);
        vix_err(vm, vm->line, "copy: cannot open '%s': %s", b->chars, strerror(errno));
    }
    char buf[65536];
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, k, out) != k) {
            fclose(in);
            fclose(out);
            vix_err(vm, vm->line, "copy: error writing '%s'", b->chars);
        }
    }
    fclose(in);
    fclose(out);
    return v_nil();
}

static FILE *make_input_file(VM *vm, Value *args, const char *who) {
    Str *inp = arg_str(vm, args, who, 1);
    FILE *tf = tmpfile();
    if (!tf) vix_err(vm, vm->line, "%s: cannot create temp file: %s", who, strerror(errno));
    if (inp->len) fwrite(inp->chars, 1, (size_t)inp->len, tf);
    fflush(tf);
    rewind(tf);
    return tf;
}

static Value b_run(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 2, "run");
    Str *cmd = arg_str(vm, args, "run", 0);
    FILE *tf = argc == 2 ? make_input_file(vm, args, "run") : NULL;
    int po[2], pe[2];
    if (pipe(po) != 0 || pipe(pe) != 0)
        vix_err(vm, vm->line, "run: pipe failed: %s", strerror(errno));
    pid_t pid = fork();
    if (pid < 0) vix_err(vm, vm->line, "run: fork failed: %s", strerror(errno));
    if (pid == 0) {
        if (tf) {
            dup2(fileno(tf), 0);
            fclose(tf);
        }
        dup2(po[1], 1);
        dup2(pe[1], 2);
        close(po[0]); close(po[1]);
        close(pe[0]); close(pe[1]);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        execl("/bin/sh", "sh", "-c", cmd->chars, (char*)NULL);
        _exit(127);
    }
    if (tf) fclose(tf);
    close(po[1]);
    close(pe[1]);
    SB out = {0}, err = {0};
    struct pollfd fds[2];
    fds[0].fd = po[0];
    fds[1].fd = pe[0];
    fds[0].events = fds[1].events = POLLIN;
    int open_fds = 2;
    int child_done = 0;
    int child_st = 0;
    int hinted = 0;
    while (open_fds > 0) {
        int r = poll(fds, 2, 200);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) {
            /* Quiet pipes: check whether the command itself already exited.
             * If it has while an output end is still open, something it
             * backgrounded holds the pipe — run() would wait for it forever,
             * so tell the fox user why. */
            if (!child_done) {
                pid_t w = waitpid(pid, &child_st, WNOHANG);
                if (w == pid) child_done = 1;
            }
            if (child_done && !hinted) {
                hinted = 1;
                fprintf(stderr,
                    "~^._.^~  the command exited, but a process it backgrounded still holds its output pipe\n"
                    "~^._.^~  run() waits until every writer exits — send background jobs elsewhere:\n"
                    "~^._.^~  cmd > /dev/null &   or, for fifos, open them read-write first: exec 3<>fifo\n");
            }
            continue;
        }
        for (int i = 0; i < 2; i++) {
            if (fds[i].fd < 0) continue;
            if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                char buf[8192];
                ssize_t k = read(fds[i].fd, buf, sizeof buf);
                if (k > 0) {
                    sb_addn(i == 0 ? &out : &err, buf, (size_t)k);
                } else if (k == 0 || (k < 0 && errno != EINTR)) {
                    close(fds[i].fd);
                    fds[i].fd = -1;
                    open_fds--;
                }
            }
        }
    }
    if (po[0] >= 0) close(po[0]);
    if (pe[0] >= 0) close(pe[0]);
    int st = 0;
    if (child_done) {
        st = child_st;
    } else {
        waitpid(pid, &st, 0);
    }
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    Map *m = map_new(vm);
    map_put(vm, m, vstr(vm, "code"), v_int(code));
    map_put(vm, m, vstr(vm, "out"), vstrn(vm, out.b ? out.b : "", (long)out.n));
    map_put(vm, m, vstr(vm, "err"), vstrn(vm, err.b ? err.b : "", (long)err.n));
    map_put(vm, m, vstr(vm, "ok"), v_bool(code == 0));
    sb_free(&out);
    sb_free(&err);
    return v_obj(V_MAP, m);
}

static Value b_exec(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 2, "exec");
    Str *cmd = arg_str(vm, args, "exec", 0);
    FILE *tf = argc == 2 ? make_input_file(vm, args, "exec") : NULL;
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        if (tf) fclose(tf);
        vix_err(vm, vm->line, "exec: fork failed: %s", strerror(errno));
    }
    if (pid == 0) {
        if (tf) {
            dup2(fileno(tf), 0);
            fclose(tf);
        }
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        execl("/bin/sh", "sh", "-c", cmd->chars, (char*)NULL);
        _exit(127);
    }
    if (tf) fclose(tf);
    int st = 0;
    waitpid(pid, &st, 0);
    if (WIFEXITED(st)) return v_int(WEXITSTATUS(st));
    if (WIFSIGNALED(st)) return v_int(128 + WTERMSIG(st));
    return v_int(-1);
}

static Value b_cd(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "cd");
    Str *path = arg_str(vm, args, "cd", 0);
    if (chdir(path->chars) != 0)
        vix_err(vm, vm->line, "cd: cannot change to '%s': %s", path->chars, strerror(errno));
    return v_nil();
}

static Value b_pwd(VM *vm, Value *args, int argc) {
    (void)args;
    need_args(vm, argc, 0, 0, "pwd");
    char buf[4096];
    if (!getcwd(buf, sizeof buf)) vix_err(vm, vm->line, "pwd: %s", strerror(errno));
    return vstr(vm, buf);
}

static Value b_env(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 2, "env");
    Str *name = arg_str(vm, args, "env", 0);
    const char *v = getenv(name->chars);
    if (v) return vstr(vm, v);
    if (argc == 2) return args[1];
    return v_nil();
}

static Value b_setenv(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "setenv");
    Str *name = arg_str(vm, args, "setenv", 0);
    Str *val = arg_str(vm, args, "setenv", 1);
    setenv(name->chars, val->chars, 1);
    return v_nil();
}

static Value b_sleep(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "sleep");
    double sec = arg_num(vm, args, "sleep", 0);
    if (sec < 0) sec = 0;
    double ipart = floor(sec);
    double fpart = sec - ipart;
    if (ipart > 0) {
        time_t secs = (time_t)ipart;
        while (secs > 0) {
            time_t left = sleep(secs);
            if (left == 0) break;
            secs = left;
        }
    }
    if (fpart > 0) {
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = (long)(fpart * 1e9);
        while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
    }
    return v_nil();
}

static Value b_time(VM *vm, Value *args, int argc) {
    (void)args;
    need_args(vm, argc, 0, 0, "time");
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return v_float((double)tv.tv_sec + (double)tv.tv_usec / 1e6);
}

static Value b_date(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 0, 1, "date");
    const char *fmt = "%Y-%m-%d %H:%M:%S";
    if (argc == 1) fmt = arg_str(vm, args, "date", 0)->chars;
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char buf[512];
    size_t n = strftime(buf, sizeof buf, fmt, &tmv);
    return vstrn(vm, buf, (long)n);
}

static Value b_rand(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "rand");
    long long n = arg_int(vm, args, "rand", 0);
    if (n <= 0) vix_err(vm, vm->line, "rand() expects a positive int");
    return v_int((long long)(rand() % n));
}

static Value b_input(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 0, 1, "input");
    if (argc == 1) {
        Str *p = arg_str(vm, args, "input", 0);
        fwrite(p->chars, 1, (size_t)p->len, stdout);
        fflush(stdout);
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t k = getline(&line, &cap, stdin);
    if (k < 0) {
        free(line);
        clearerr(stdin);
        return v_nil();
    }
    while (k > 0 && (line[k - 1] == '\n' || line[k - 1] == '\r')) k--;
    Value out = vstrn(vm, line, (long)k);
    free(line);
    return out;
}

static Value b_assert(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 2, "assert");
    if (!truthy(args[0])) {
        if (argc == 2) {
            Str *msg = arg_str(vm, args, "assert", 1);
            vix_err(vm, vm->line, "assertion failed: %s", msg->chars);
        }
        vix_err(vm, vm->line, "assertion failed");
    }
    return v_nil();
}

static Value b_exit(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 0, 1, "exit");
    int code = 0;
    if (argc == 1) {
        if (args[0].t != V_INT) vix_err(vm, vm->line, "exit() expects an int");
        code = (int)args[0].as.i;
    }
    fflush(stdout);
    exit(code);
    return v_nil();
}

static Value b_apply(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 2, 2, "apply");
    List *l = arg_list(vm, args, "apply", 1);
    if (vm->depth >= MAX_DEPTH) vix_err(vm, vm->line, "too much recursion");
    Value *tmp = NULL;
    if (l->count) {
        tmp = arena_alloc(vm->arena, (size_t)l->count * sizeof(Value));
        memcpy(tmp, l->items, (size_t)l->count * sizeof(Value));
    }
    int n = (int)l->count;
    vm->depth++;
    Value out = call_value(vm, args[0], tmp, n);
    vm->depth--;
    return out;
}

static Value b_globals(VM *vm, Value *args, int argc) {
    (void)args;
    if (argc != 0) vix_err(vm, vm->line, "globals() expects 0 arguments, got %d", argc);
    Map *m = map_new(vm);
    for (long i = 0; i < vm->globals->vars.count; i++)
        map_put(vm, m, vm->globals->vars.entries[i].k, vm->globals->vars.entries[i].v);
    return v_obj(V_MAP, m);
}

/* $err(msg) — raise a proper Vixen error from the library written in Vixen.
 * Never returns: it unwinds through the host error path, so the REPL survives
 * and the hint system keeps working. */
static Value b_err(VM *vm, Value *args, int argc) {
    need_args(vm, argc, 1, 1, "err");
    Str *s = arg_str(vm, args, "err", 0);
    vix_err(vm, vm->line, "%s", s->chars);
    return v_nil();
}

/* The $-kernel. Primitives live at the syscall boundary: value ops, the
 * filesystem, processes, time. Multi-arity and variadic functions keep their
 * plain names (Vixen has no optional parameters or varargs yet); the rest are
 * registered under '$'-prefixed names that stdlib.vix wraps into the public
 * API. User scripts never see either form: vixen.vix lexes scripts itself and
 * rejects '$', and its run_script filters '$'-names out of the globals copy. */
static const struct { const char *name; Builtin fn; } BUILTINS[] = {
    {"print", b_print}, {"write", b_write}, {"eprint", b_eprint}, {"ewrite", b_ewrite},
    {"min", b_min}, {"max", b_max},
    {"range", b_range}, {"push", b_push}, {"pop", b_pop}, {"trim", b_trim},
    {"slice", b_slice},
    {"run", b_run}, {"exec", b_exec}, {"env", b_env}, {"input", b_input},
    {"assert", b_assert}, {"exit", b_exit},
    {"$len", b_len}, {"$type", b_type}, {"$str", b_str}, {"$repr", b_repr},
    {"$int", b_int}, {"$float", b_float}, {"$chr", b_chr}, {"$ord", b_ord}, {"$byte", b_byte},
    {"$sqrt", b_sqrt}, {"$pow", b_pow},
    {"$insert", b_insert}, {"$del", b_del},
    {"$read", b_read}, {"$write_file", b_write_file}, {"$append_file", b_append_file},
    {"$exists", b_exists}, {"$is_file", b_is_file}, {"$is_dir", b_is_dir},
    {"$ls", b_ls}, {"$mkdir", b_mkdir}, {"$chmod", b_chmod}, {"$rm", b_rm}, {"$move", b_move}, {"$copy", b_copy},
    {"$cd", b_cd}, {"$pwd", b_pwd}, {"$setenv", b_setenv}, {"$sleep", b_sleep},
    {"$time", b_time}, {"$date", b_date}, {"$rand", b_rand},
    {"$apply", b_apply}, {"$globals", b_globals},
    {"$err", b_err},
    {NULL, NULL}
};

static void register_builtins(VM *vm) {
    for (int i = 0; BUILTINS[i].name; i++) {
        Bound *b = arena_alloc(vm->arena, sizeof(Bound));
        b->base.t = V_BOUND;
        b->fn = BUILTINS[i].fn;
        b->closure = v_nil();
        b->self = v_nil();
        b->name = BUILTINS[i].name;
        b->method = 0;
        env_define(vm, vm->globals, BUILTINS[i].name, v_obj(V_BOUND, b));
    }
}

static void set_args_globals(VM *vm, const char *program, char **argv, int argc) {
    List *l = list_new(vm);
    for (int i = 0; i < argc; i++) list_push(vm, l, vstr(vm, argv[i]));
    env_define(vm, vm->globals, "args", v_obj(V_LIST, l));
    env_define(vm, vm->globals, "program", vstr(vm, program));
}

static int run_source(VM *vm, const char *file, const char *src) {
    vm->file = file;
    vm->line = 1;
    vm->jb_ok = 0;
    if (setjmp(vm->jb) != 0) {
        vm->jb_ok = 0;
        return 1;
    }
    vm->jb_ok = 1;
    Node *prog = parse_program(vm, src);
    for (int i = 0; i < prog->nkids; i++) {
        ES st = exec_node(vm, K(prog, i), vm->globals);
        if (st != ES_OK) break;
    }
    vm->jb_ok = 0;
    return 0;
}

static int balanced(const char *s) {
    int depth = 0, in_str = 0;
    for (; *s; s++) {
        if (in_str) {
            if (*s == '\\') { if (s[1]) s++; }
            else if (*s == '"') in_str = 0;
            continue;
        }
        if (*s == '#') { while (*s && *s != '\n') s++; if (!*s) break; continue; }
        if (*s == '/' && s[1] == '/') { while (*s && *s != '\n') s++; if (!*s) break; continue; }
        if (*s == '"') { in_str = 1; continue; }
        if (*s == '(' || *s == '[' || *s == '{') depth++;
        else if (*s == ')' || *s == ']' || *s == '}') depth--;
    }
    return depth <= 0 && !in_str;
}

/* ---- the shell half of the REPL ---- *
 * Every line is Vixen code, except when it plainly wants to be a command:
 * `cd /tmp`, `export FOO=1`, `NAME=value`, bare `exit`/`help`, and anything
 * whose first word is not Vixen code at all. Words Vixen owns (keywords,
 * variables, calls with parentheses, core functions) always stay Vixen, so
 * typos still get the fox hints. */

static volatile sig_atomic_t repl_intr = 0;

static void repl_on_intr(int sig) { (void)sig; repl_intr = 1; }

static const char *REPL_KEYWORDS[] = {
    "let", "fn", "if", "else", "for", "while", "return", "break", "continue",
    "in", "not", "and", "or", "true", "false", "nil", "import", NULL
};

/* Words where `word args...` is almost certainly a Vixen typo, not a command:
 * keep them on the Vixen path so the hint system can talk. */
static const char *REPL_CORE[] = {
    "print", "eprint", "write", "assert", "input", "len", "str", "int",
    "float", "type", "range", "push", "pop", "repr", "bool", "chr", "ord",
    "globals", "apply", "env", "run", "exec", NULL
};

static int repl_in_words(const char *w, const char *words[]) {
    for (int i = 0; words[i]; i++)
        if (strcmp(w, words[i]) == 0) return 1;
    return 0;
}

/* First word of a command line: [A-Za-z_./] then [A-Za-z0-9_/%~-]*.
 * Returns its length, or 0 when the line cannot start a command. */
static int repl_first_word(const char *s, char *out, size_t cap) {
    if (!(isalpha((unsigned char)s[0]) || s[0] == '_' || s[0] == '.' || s[0] == '/'))
        return 0;
    size_t n = 0;
    while (s[n] && (isalnum((unsigned char)s[n]) || strchr("_/%~-", s[n]) ||
                    (s[n] == '/' && n > 0))) {
        if (n + 1 < cap) out[n] = s[n];
        n++;
    }
    if (n + 1 >= cap) return 0;
    out[n] = 0;
    return (int)n;
}

static void repl_unquote(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') ||
                   (s[0] == '\'' && s[n - 1] == '\''))) {
        s[n - 1] = 0;
        memmove(s, s + 1, n - 1);
    }
}

static int repl_env_name(const char *s, size_t n) {
    if (n == 0 || !(isalpha((unsigned char)s[0]) || s[0] == '_')) return 0;
    for (size_t i = 1; i < n; i++)
        if (!(isalnum((unsigned char)s[i]) || s[i] == '_')) return 0;
    return 1;
}

static void repl_shell_run(VM *vm, const char *cmd, const char *word) {
    Value cv = vstr(vm, cmd);
    Value r = b_run(vm, &cv, 1);
    Map *m = as_map(r);
    Value *out = map_find(m, vstr(vm, "out"), 0);
    Value *err = map_find(m, vstr(vm, "err"), 0);
    Value *code = map_find(m, vstr(vm, "code"), 0);
    if (out && out->t == V_STR && as_str(*out)->len > 0)
        fwrite(as_str(*out)->chars, 1, (size_t)as_str(*out)->len, stdout);
    fflush(stdout);
    const char *eb = "";
    if (err && err->t == V_STR && as_str(*err)->len > 0) {
        eb = as_str(*err)->chars;
        fwrite(eb, 1, strlen(eb), stderr);
    }
    long long c = (code && code->t == V_INT) ? code->as.i : 0;
    if (c != 0) {
        if (c == 127 && strstr(eb, "not found"))
            fprintf(stderr,
                    "~^._.^~  the fox sniffed every hole — '%s' is not in $PATH\n",
                    word);
        else
            fprintf(stderr, "[exit %lld]\n", c);
    }
}

static void repl_help(void) {
    fputs(
        "vixen shell — every line is Vixen; anything that isn't runs as a command.\n"
        "\n"
        "  1 + 2                  Vixen: prints  = 3\n"
        "  let r = run(\"ls\")      capture a command as {code, out, err, ok}\n"
        "  ls -la /tmp            a command: runs it, streams its output\n"
        "  cd /tmp                changes this shell's folder\n"
        "  export NAME=value      sets it for this shell and its children\n"
        "  NAME=value             the same, bash style\n"
        "  exit [code]            leave the shell\n"
        "\n"
        "Vixen keeps the line when the first word is code: a keyword, a variable,\n"
        "or a call with parentheses. Ctrl-C cancels the line, Ctrl-D leaves.\n",
        stdout);
}

/* Decide what a line wants to be. Returns 0 = hand it to Vixen, 1 = handled,
 * 2 = leave the shell. Runs inside the REPL's error net, so vix_err unwinds
 * safely. */
static int repl_shell_line(VM *vm, const char *cmd) {
    char word[128];
    int wl = repl_first_word(cmd, word, sizeof word);
    if (wl <= 0) return 0;
    const char *rest = cmd + wl;
    while (*rest == ' ' || *rest == '\t') rest++;

    if (strcmp(word, "exit") == 0 || strcmp(word, "quit") == 0) {
        if (!*rest) return 2;
        for (const char *p = rest; *p; p++)
            if (!isdigit((unsigned char)*p) && *p != ' ' && *p != '\t') return 0;
        Value a = v_int(strtoll(rest, NULL, 10));
        b_exit(vm, &a, 1);
        return 1;
    }
    if (strcmp(word, "help") == 0 && !*rest) {
        repl_help();
        return 1;
    }
    if (strcmp(word, "cd") == 0) {
        if (!*rest) {
            const char *home = getenv("HOME");
            if (!home || !*home)
                vix_err(vm, vm->line, "cd: no argument and $HOME is not set");
            Value a = vstr(vm, home);
            b_cd(vm, &a, 1);
        } else {
            char path[4096];
            snprintf(path, sizeof path, "%s", rest);
            repl_unquote(path);
            if (strcmp(path, "~") == 0) {
                const char *home = getenv("HOME");
                if (!home || !*home)
                    vix_err(vm, vm->line, "cd: $HOME is not set");
                snprintf(path, sizeof path, "%s", home);
            } else if (strncmp(path, "~/", 2) == 0) {
                const char *home = getenv("HOME");
                if (home && *home) {
                    size_t hl = strlen(home), tl = strlen(path + 2);
                    if (hl + tl + 1 >= sizeof path)
                        vix_err(vm, vm->line, "cd: path too long");
                    memmove(path + hl + 1, path + 2, tl + 1);
                    memcpy(path, home, hl);
                    path[hl] = '/';
                }
            }
            Value a = vstr(vm, path);
            b_cd(vm, &a, 1);
        }
        return 1;
    }
    if (strcmp(word, "export") == 0 && *rest) {
        const char *eq = strchr(rest, '=');
        if (!eq || eq == rest || !repl_env_name(rest, (size_t)(eq - rest)))
            vix_err(vm, vm->line, "export wants NAME=value");
        char name[256], val[3584];
        snprintf(name, sizeof name, "%.*s", (int)(eq - rest), rest);
        snprintf(val, sizeof val, "%s", eq + 1);
        repl_unquote(val);
        Value a[2] = {vstr(vm, name), vstr(vm, val)};
        b_setenv(vm, a, 2);
        return 1;
    }
    if (repl_env_name(word, (size_t)wl) && cmd[wl] == '=' &&
        cmd[wl + 1] && cmd[wl + 1] != '=') {
        char val[3584];
        snprintf(val, sizeof val, "%s", cmd + wl + 1);
        repl_unquote(val);
        Value a[2] = {vstr(vm, word), vstr(vm, val)};
        b_setenv(vm, a, 2);
        return 1;
    }
    if (repl_in_words(word, REPL_KEYWORDS)) return 0;
    Value *gv = env_find(vm->globals, word);
    if (!*rest) {
        if (!gv) {
            repl_shell_run(vm, cmd, word);
            return 1;
        }
        if ((gv->t == V_BOUND || gv->t == V_FN) &&
            !repl_in_words(word, REPL_CORE)) {
            repl_shell_run(vm, cmd, word);
            return 1;
        }
        return 0;
    }
    if (strchr(cmd, '=')) return 0;
    if (gv) {
        if ((gv->t == V_BOUND || gv->t == V_FN) && !strchr(cmd, '(') &&
            !repl_in_words(word, REPL_CORE)) {
            repl_shell_run(vm, cmd, word);
            return 1;
        }
        return 0;
    }
    if (strchr(cmd, '(')) return 0;
    repl_shell_run(vm, cmd, word);
    return 1;
}

static void repl(VM *vm) {
    vm->file = "<repl>";
    printf("Vixen %s — a scripting language that doubles as a shell.\n", VIX_VERSION);
    printf("Type code, or just a command. `help` for the tour, Ctrl-D to leave.\n");
    signal(SIGINT, repl_on_intr);
    static char *line = NULL;
    static size_t cap = 0;
    static SB buf;
    memset(&buf, 0, sizeof buf);
    for (;;) {
        printf(buf.n ? "... " : "vix> ");
        fflush(stdout);
        ssize_t k = getline(&line, &cap, stdin);
        if (k < 0) {
            if (repl_intr) {
                repl_intr = 0;
                clearerr(stdin);
                buf.n = 0;
                if (buf.b) buf.b[0] = 0;
                printf("\n");
                continue;
            }
            printf("\n");
            break;
        }
        repl_intr = 0;
        sb_addn(&buf, line, (size_t)k);
        while (buf.n > 0 && (buf.b[buf.n - 1] == '\n' || buf.b[buf.n - 1] == '\r')) buf.n--;
        if (buf.b) buf.b[buf.n] = 0;
        if (buf.n > 0 && buf.b[buf.n - 1] == '\\') {
            buf.n--;
            continue;
        }
        if (!balanced(buf.b ? buf.b : "")) {
            sb_addc(&buf, '\n');
            continue;
        }
        if (buf.n == 0) {
            buf.n = 0;
            if (buf.b) buf.b[0] = 0;
            continue;
        }
        vm->jb_ok = 0;
        if (setjmp(vm->jb) != 0) {
            vm->jb_ok = 0;
            buf.n = 0;
            if (buf.b) buf.b[0] = 0;
            continue;
        }
        vm->jb_ok = 1;
        vm->file = "<repl>";
        vm->line = 1;
        int sh = repl_shell_line(vm, buf.b);
        if (sh == 2) {
            buf.n = 0;
            if (buf.b) buf.b[0] = 0;
            break;
        }
        if (sh == 1) {
            buf.n = 0;
            if (buf.b) buf.b[0] = 0;
            continue;
        }
        Node *prog = parse_program(vm, buf.b);
        if (prog->nkids == 1 && K(prog, 0)->kind == N_EXPRSTMT &&
            K(prog, 0)->kids[0]->kind != N_ASSIGN) {
            Value v = eval_node(vm, K(prog, 0)->kids[0], vm->globals);
            if (v.t != V_NIL) {
                SB sb = {0};
                value_repr(vm, v, &sb, 1, 0);
                printf("= %s\n", sb.b ? sb.b : "");
                sb_free(&sb);
            }
        } else {
            for (int i = 0; i < prog->nkids; i++) {
                ES st = exec_node(vm, K(prog, i), vm->globals);
                if (st != ES_OK) break;
            }
        }
        vm->jb_ok = 0;
        buf.n = 0;
        if (buf.b) buf.b[0] = 0;
    }
    sb_free(&buf);
    free(line);
}

static char *read_file_or_die(const char *path, long *outlen) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "vixen: cannot open '%s': %s\n", path, strerror(errno));
        fprintf(stderr, "~^._.^~  check the path — scripts usually end in .vix\n");
        exit(2);
    }
    SB sb = {0};
    char buf[65536];
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, f)) > 0) sb_addn(&sb, buf, k);
    fclose(f);
    *outlen = (long)sb.n;
    return sb.b;
}

static void usage(FILE *out, int friendly) {
    if (friendly) {
        fputs(
            "   /\\_/\\\n"
            "  ( o.o )  Vixen got lost — here's what it knows:\n"
            "\n",
            out);
    }
    fputs(
        "Vixen " VIX_VERSION " — a friendly fox of a scripting language\n"
        "\n"
        "usage:\n"
        "  vixen <script.vix> [args...]     run a script (on vixen.vix, the interpreter written in Vixen)\n"
        "  vixen --native <script.vix>      run it on the built-in fast interpreter\n"
        "  vixen -e '<code>'                run a line of code\n"
        "  vixen                            start the interactive shell: code in, commands too\n"
        "\n"
        "options:\n"
        "  -h, --help    show this help\n"
        "  --version     show the version\n",
        out);
}

/* Locate the boot ROM: vixen.vix, the interpreter written in Vixen.
 * Search order: next to the executable, the working directory, then the copy
 * embedded at build time. Returns a malloc'd source buffer or NULL. */
static char *boot_rom(const char *argv0, const char **rom_name) {
    char path[4096];
    const char *slash = strrchr(argv0, '/');
    if (slash) {
        size_t dlen = (size_t)(slash - argv0);
        if (dlen + sizeof("/vixen.vix") < sizeof path) {
            memcpy(path, argv0, dlen);
            memcpy(path + dlen, "/vixen.vix", sizeof("/vixen.vix"));
            if (access(path, R_OK) == 0) {
                long len;
                *rom_name = "vixen.vix";
                return read_file_or_die(path, &len);
            }
        }
    }
    if (access("vixen.vix", R_OK) == 0) {
        long len;
        *rom_name = "vixen.vix";
        return read_file_or_die("vixen.vix", &len);
    }
#ifdef VIXEN_VIX_EMBEDDED
    {
        size_t n = sizeof VIXEN_ROM;
        char *buf = malloc(n);
        if (buf) {
            memcpy(buf, VIXEN_ROM, n);
            *rom_name = "<vixen.vix>";
            return buf;
        }
    }
#endif
    return NULL;
}

/* Run the boot ROM with a prepared argument list; returns the exit code. */
static int boot_and_run(VM *vm, const char *rom_name, char **argv, int argc,
                        char *rom) {
    set_args_globals(vm, rom_name, argv, argc);
    int rc = run_source(vm, rom_name, rom);
    free(rom);
    return rc;
}

/* Locate the standard library: stdlib.vix, the library written in Vixen.
 * Same search as the boot ROM: next to the executable, the working directory,
 * then the copy embedded at build time. Returns a malloc'd buffer or NULL. */
static char *find_stdlib(const char *argv0) {
    char path[4096];
    const char *slash = strrchr(argv0, '/');
    if (slash) {
        size_t dlen = (size_t)(slash - argv0);
        if (dlen + sizeof("/stdlib.vix") < sizeof path) {
            memcpy(path, argv0, dlen);
            memcpy(path + dlen, "/stdlib.vix", sizeof("/stdlib.vix"));
            if (access(path, R_OK) == 0) {
                long len;
                return read_file_or_die(path, &len);
            }
        }
    }
    if (access("stdlib.vix", R_OK) == 0) {
        long len;
        return read_file_or_die("stdlib.vix", &len);
    }
#ifdef VIXEN_VIX_EMBEDDED
    {
        size_t n = sizeof STDLIB_ROM;
        char *buf = malloc(n);
        if (buf) {
            memcpy(buf, STDLIB_ROM, n);
            return buf;
        }
    }
#endif
    return NULL;
}

/* The standard library runs as a prelude on the $-kernel before anything
 * else, so native scripts, the interpreter boot and the REPL all inherit it.
 * Returns 0 on success. */
static int load_stdlib(VM *vm, const char *argv0) {
    char *stdlib = find_stdlib(argv0);
    if (!stdlib) {
        fprintf(stderr,
                "vixen: stdlib.vix not found — the standard library is part of the source tree\n");
        fprintf(stderr, "~^._.^~  run from the Vixen checkout, or rebuild with `make`\n");
        return 1;
    }
    int rc = run_source(vm, "<stdlib.vix>", stdlib);
    free(stdlib);
    if (rc != 0) {
        fprintf(stderr, "vixen: the standard library failed to load\n");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    srand((unsigned)(time(NULL) ^ getpid()));
    VM *vm = vm_new();
    register_builtins(vm);
    if (load_stdlib(vm, argv[0]) != 0) return 1;

    const char *eval_code = NULL;
    const char *file = NULL;
    const char *unknown_opt = NULL;
    int file_idx = -1;
    int native = 0;

    for (int i = 1; i < argc; i++) {
        if (!file && !eval_code) {
            if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
                usage(stdout, 0);
                return 0;
            }
            if (strcmp(argv[i], "--version") == 0) {
                printf("Vixen %s\n", VIX_VERSION);
                return 0;
            }
            if (strcmp(argv[i], "--native") == 0) {
                native = 1;
                continue;
            }
            if (strcmp(argv[i], "-e") == 0) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "vixen: -e needs a piece of code\n");
                    usage(stderr, 1);
                    return 2;
                }
                eval_code = argv[++i];
                continue;
            }
            if (argv[i][0] == '-' && argv[i][1]) {
                unknown_opt = argv[i];
                break;
            }
        }
        if (!file) {
            file = argv[i];
            file_idx = i;
        }
    }

    /* Everything else — including unknown options like --lex/--ast — belongs
     * to the ROM's CLI, so it hands the whole command line to vixen.vix. */
    if (unknown_opt && !native) {
        const char *rom_name = NULL;
        char *rom = boot_rom(argv[0], &rom_name);
        if (rom) return boot_and_run(vm, rom_name, argv + 1, argc - 1, rom);
    }
    if (unknown_opt) {
        fprintf(stderr, "vixen: unknown option '%s'\n", unknown_opt);
        usage(stderr, 1);
        return 2;
    }
    if (file && !native) {
        const char *rom_name = NULL;
        char *rom = boot_rom(argv[0], &rom_name);
        if (rom)
            return boot_and_run(vm, rom_name, argv + file_idx,
                                argc - file_idx, rom);
        fprintf(stderr,
                "~^._.^~  vixen.vix not found — using the built-in fast interpreter\n");
    }
    if (eval_code && !native) {
        const char *rom_name = NULL;
        char *rom = boot_rom(argv[0], &rom_name);
        if (rom) {
            char *bootargs[2];
            bootargs[0] = (char *)"-e";
            bootargs[1] = (char *)eval_code;
            return boot_and_run(vm, rom_name, bootargs, 2, rom);
        }
        fprintf(stderr,
                "~^._.^~  vixen.vix not found — using the built-in fast interpreter\n");
    }

    if (file) {
        long len;
        char *src = read_file_or_die(file, &len);
        set_args_globals(vm, file, argv + file_idx + 1, argc - file_idx - 1);
        return run_source(vm, file, src);
    }
    if (eval_code) {
        set_args_globals(vm, "-e", argv + argc, 0);
        return run_source(vm, "-e", eval_code);
    }
    set_args_globals(vm, "<repl>", argv + argc, 0);
    repl(vm);
    return 0;
}
