#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct lval lval;
typedef struct lenv lenv;
typedef lval *(*lbuiltin)(lenv *, lval *);

enum lval_type {
    LVAL_ERR,
    LVAL_NUM,
    LVAL_SYM,
    LVAL_STR,
    LVAL_FUN,
    LVAL_SEXPR,
    LVAL_QEXPR
};

struct lval {
    enum lval_type type;
    long num;
    char *text;

    lbuiltin builtin;
    lenv *env;
    lval *formals;
    lval *body;

    size_t count;
    lval **cell;
};

struct lenv {
    lenv *par;
    size_t count;
    char **syms;
    lval **vals;
};

/* ---------- Allocation helpers ---------- */

static void *xmalloc(size_t size) {
    void *p = malloc(size);
    if (!p) {
        fputs("fatal: out of memory\n", stderr);
        exit(EXIT_FAILURE);
    }
    return p;
}

static void *xcalloc(size_t count, size_t size) {
    void *p = calloc(count, size);
    if (!p) {
        fputs("fatal: out of memory\n", stderr);
        exit(EXIT_FAILURE);
    }
    return p;
}

static void *xrealloc(void *ptr, size_t size) {
    void *p = realloc(ptr, size);
    if (!p && size != 0U) {
        fputs("fatal: out of memory\n", stderr);
        exit(EXIT_FAILURE);
    }
    return p;
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1U;
    char *copy = xmalloc(n);
    memcpy(copy, s, n);
    return copy;
}

static char *vformat(const char *fmt, va_list ap) {
    va_list copy;
    va_copy(copy, ap);
    int needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        return xstrdup("formatting error");
    }
    size_t size = (size_t)needed + 1U;
    char *out = xmalloc(size);
    (void)vsnprintf(out, size, fmt, ap);
    return out;
}

/* ---------- Values ---------- */

static lval *lval_new(enum lval_type type) {
    lval *v = xcalloc(1U, sizeof(*v));
    v->type = type;
    return v;
}

static lval *lval_num(long n) {
    lval *v = lval_new(LVAL_NUM);
    v->num = n;
    return v;
}

static lval *lval_text(enum lval_type type, const char *s) {
    lval *v = lval_new(type);
    v->text = xstrdup(s);
    return v;
}

static lval *lval_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    lval *v = lval_new(LVAL_ERR);
    v->text = vformat(fmt, ap);
    va_end(ap);
    return v;
}

static lval *lval_sym(const char *s) { return lval_text(LVAL_SYM, s); }
static lval *lval_str(const char *s) { return lval_text(LVAL_STR, s); }

static lval *lval_builtin(lbuiltin fn) {
    lval *v = lval_new(LVAL_FUN);
    v->builtin = fn;
    return v;
}

static lval *lval_sexpr(void) { return lval_new(LVAL_SEXPR); }
static lval *lval_qexpr(void) { return lval_new(LVAL_QEXPR); }

static lenv *lenv_new(void);
static void lenv_del(lenv *e);
static lenv *lenv_copy(const lenv *e);
static lval *lval_copy(const lval *v);

static lval *lval_lambda(lval *formals, lval *body) {
    lval *v = lval_new(LVAL_FUN);
    v->env = lenv_new();
    v->formals = formals;
    v->body = body;
    return v;
}

static void lval_del(lval *v) {
    if (!v) {
        return;
    }

    switch (v->type) {
        case LVAL_ERR:
        case LVAL_SYM:
        case LVAL_STR:
            free(v->text);
            break;
        case LVAL_FUN:
            if (!v->builtin) {
                lenv_del(v->env);
                lval_del(v->formals);
                lval_del(v->body);
            }
            break;
        case LVAL_SEXPR:
        case LVAL_QEXPR:
            for (size_t i = 0; i < v->count; ++i) {
                lval_del(v->cell[i]);
            }
            free(v->cell);
            break;
        case LVAL_NUM:
            break;
    }
    free(v);
}

static lval *lval_copy(const lval *v) {
    lval *x = lval_new(v->type);
    switch (v->type) {
        case LVAL_NUM:
            x->num = v->num;
            break;
        case LVAL_ERR:
        case LVAL_SYM:
        case LVAL_STR:
            x->text = xstrdup(v->text);
            break;
        case LVAL_FUN:
            if (v->builtin) {
                x->builtin = v->builtin;
            } else {
                x->env = lenv_copy(v->env);
                x->formals = lval_copy(v->formals);
                x->body = lval_copy(v->body);
            }
            break;
        case LVAL_SEXPR:
        case LVAL_QEXPR:
            x->count = v->count;
            if (x->count != 0U) {
                x->cell = xmalloc(sizeof(*x->cell) * x->count);
                for (size_t i = 0; i < x->count; ++i) {
                    x->cell[i] = lval_copy(v->cell[i]);
                }
            }
            break;
    }
    return x;
}

static lval *lval_add(lval *v, lval *x) {
    v->count += 1U;
    v->cell = xrealloc(v->cell, sizeof(*v->cell) * v->count);
    v->cell[v->count - 1U] = x;
    return v;
}

static lval *lval_pop(lval *v, size_t index) {
    lval *x = v->cell[index];
    if (index + 1U < v->count) {
        memmove(&v->cell[index], &v->cell[index + 1U],
                sizeof(*v->cell) * (v->count - index - 1U));
    }
    v->count -= 1U;
    if (v->count == 0U) {
        free(v->cell);
        v->cell = NULL;
    } else {
        v->cell = xrealloc(v->cell, sizeof(*v->cell) * v->count);
    }
    return x;
}

static lval *lval_take(lval *v, size_t index) {
    lval *x = lval_pop(v, index);
    lval_del(v);
    return x;
}

static lval *lval_join(lval *x, lval *y) {
    while (y->count != 0U) {
        x = lval_add(x, lval_pop(y, 0U));
    }
    lval_del(y);
    return x;
}

static const char *ltype_name(enum lval_type type) {
    switch (type) {
        case LVAL_ERR: return "Error";
        case LVAL_NUM: return "Number";
        case LVAL_SYM: return "Symbol";
        case LVAL_STR: return "String";
        case LVAL_FUN: return "Function";
        case LVAL_SEXPR: return "S-Expression";
        case LVAL_QEXPR: return "Q-Expression";
    }
    return "Unknown";
}

/* ---------- Printing ---------- */

static void lval_print(const lval *v);

static void print_escaped_string(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
        switch (*p) {
            case '\\': fputs("\\\\", stdout); break;
            case '"':  fputs("\\\"", stdout); break;
            case '\n': fputs("\\n", stdout); break;
            case '\r': fputs("\\r", stdout); break;
            case '\t': fputs("\\t", stdout); break;
            default:
                if (isprint(*p)) {
                    putchar((int)*p);
                } else {
                    (void)printf("\\x%02x", (unsigned int)*p);
                }
                break;
        }
    }
    putchar('"');
}

static void lval_expr_print(const lval *v, char open, char close) {
    putchar(open);
    for (size_t i = 0; i < v->count; ++i) {
        lval_print(v->cell[i]);
        if (i + 1U < v->count) {
            putchar(' ');
        }
    }
    putchar(close);
}

static void lval_print(const lval *v) {
    switch (v->type) {
        case LVAL_NUM:
            (void)printf("%ld", v->num);
            break;
        case LVAL_ERR:
            (void)printf("Error: %s", v->text);
            break;
        case LVAL_SYM:
            fputs(v->text, stdout);
            break;
        case LVAL_STR:
            print_escaped_string(v->text);
            break;
        case LVAL_FUN:
            if (v->builtin) {
                fputs("<builtin>", stdout);
            } else {
                fputs("(\\ ", stdout);
                lval_print(v->formals);
                putchar(' ');
                lval_print(v->body);
                putchar(')');
            }
            break;
        case LVAL_SEXPR:
            lval_expr_print(v, '(', ')');
            break;
        case LVAL_QEXPR:
            lval_expr_print(v, '{', '}');
            break;
    }
}

static void lval_println(const lval *v) {
    lval_print(v);
    putchar('\n');
}

/* ---------- Environment ---------- */

static lenv *lenv_new(void) {
    return xcalloc(1U, sizeof(lenv));
}

static void lenv_del(lenv *e) {
    if (!e) {
        return;
    }
    for (size_t i = 0; i < e->count; ++i) {
        free(e->syms[i]);
        lval_del(e->vals[i]);
    }
    free(e->syms);
    free(e->vals);
    free(e);
}

static lenv *lenv_copy(const lenv *e) {
    lenv *n = lenv_new();
    n->par = e->par;
    n->count = e->count;
    if (n->count != 0U) {
        n->syms = xmalloc(sizeof(*n->syms) * n->count);
        n->vals = xmalloc(sizeof(*n->vals) * n->count);
        for (size_t i = 0; i < n->count; ++i) {
            n->syms[i] = xstrdup(e->syms[i]);
            n->vals[i] = lval_copy(e->vals[i]);
        }
    }
    return n;
}

static lval *lenv_get(lenv *e, const lval *key) {
    for (size_t i = 0; i < e->count; ++i) {
        if (strcmp(e->syms[i], key->text) == 0) {
            return lval_copy(e->vals[i]);
        }
    }
    if (e->par) {
        return lenv_get(e->par, key);
    }
    return lval_err("unbound symbol '%s'", key->text);
}

static void lenv_put(lenv *e, const lval *key, const lval *value) {
    for (size_t i = 0; i < e->count; ++i) {
        if (strcmp(e->syms[i], key->text) == 0) {
            lval_del(e->vals[i]);
            e->vals[i] = lval_copy(value);
            return;
        }
    }

    e->count += 1U;
    e->syms = xrealloc(e->syms, sizeof(*e->syms) * e->count);
    e->vals = xrealloc(e->vals, sizeof(*e->vals) * e->count);
    e->syms[e->count - 1U] = xstrdup(key->text);
    e->vals[e->count - 1U] = lval_copy(value);
}

static void lenv_def(lenv *e, const lval *key, const lval *value) {
    while (e->par) {
        e = e->par;
    }
    lenv_put(e, key, value);
}

static void lenv_add_builtin(lenv *e, const char *name, lbuiltin fn) {
    lval *key = lval_sym(name);
    lval *value = lval_builtin(fn);
    lenv_put(e, key, value);
    lval_del(key);
    lval_del(value);
}

/* ---------- Hand-written parser ---------- */

typedef struct parser {
    const char *src;
    const char *name;
    size_t pos;
    size_t len;
    size_t line;
    size_t column;
    char *error;
} parser;

static char parser_peek(const parser *p) {
    return p->pos < p->len ? p->src[p->pos] : '\0';
}

static char parser_next(parser *p) {
    char c = parser_peek(p);
    if (c == '\0') {
        return c;
    }
    p->pos += 1U;
    if (c == '\n') {
        p->line += 1U;
        p->column = 1U;
    } else {
        p->column += 1U;
    }
    return c;
}

static void parser_fail(parser *p, const char *fmt, ...) {
    if (p->error) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    char *detail = vformat(fmt, ap);
    va_end(ap);

    int needed = snprintf(NULL, 0, "%s:%zu:%zu: %s", p->name, p->line, p->column, detail);
    if (needed < 0) {
        p->error = xstrdup(detail);
    } else {
        p->error = xmalloc((size_t)needed + 1U);
        (void)snprintf(p->error, (size_t)needed + 1U, "%s:%zu:%zu: %s",
                       p->name, p->line, p->column, detail);
    }
    free(detail);
}

static void parser_skip(parser *p) {
    for (;;) {
        while (isspace((unsigned char)parser_peek(p))) {
            (void)parser_next(p);
        }
        if (parser_peek(p) == ';') {
            while (parser_peek(p) != '\0' && parser_peek(p) != '\n') {
                (void)parser_next(p);
            }
            continue;
        }
        break;
    }
}

static lval *parse_expr(parser *p);

static lval *parse_list(parser *p, char open, char close, enum lval_type type) {
    if (parser_next(p) != open) {
        parser_fail(p, "internal parser error");
        return NULL;
    }
    lval *v = type == LVAL_SEXPR ? lval_sexpr() : lval_qexpr();
    parser_skip(p);

    while (parser_peek(p) != close) {
        if (parser_peek(p) == '\0') {
            parser_fail(p, "expected '%c' before end of input", close);
            lval_del(v);
            return NULL;
        }
        lval *child = parse_expr(p);
        if (!child) {
            lval_del(v);
            return NULL;
        }
        lval_add(v, child);
        parser_skip(p);
    }
    (void)parser_next(p);
    return v;
}

static void buffer_push(char **buf, size_t *len, size_t *cap, char c) {
    if (*len + 1U >= *cap) {
        *cap = *cap == 0U ? 32U : *cap * 2U;
        *buf = xrealloc(*buf, *cap);
    }
    (*buf)[*len] = c;
    *len += 1U;
    (*buf)[*len] = '\0';
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static lval *parse_string(parser *p) {
    (void)parser_next(p); /* opening quote */
    char *buf = NULL;
    size_t len = 0U;
    size_t cap = 0U;

    while (parser_peek(p) != '"') {
        char c = parser_next(p);
        if (c == '\0') {
            free(buf);
            parser_fail(p, "unterminated string");
            return NULL;
        }
        if (c == '\n' || c == '\r') {
            free(buf);
            parser_fail(p, "newline inside string; use \\n or \\r");
            return NULL;
        }
        if (c != '\\') {
            buffer_push(&buf, &len, &cap, c);
            continue;
        }

        char esc = parser_next(p);
        if (esc == '\0') {
            free(buf);
            parser_fail(p, "unterminated escape sequence");
            return NULL;
        }
        switch (esc) {
            case 'n': buffer_push(&buf, &len, &cap, '\n'); break;
            case 'r': buffer_push(&buf, &len, &cap, '\r'); break;
            case 't': buffer_push(&buf, &len, &cap, '\t'); break;
            case '\\': buffer_push(&buf, &len, &cap, '\\'); break;
            case '"': buffer_push(&buf, &len, &cap, '"'); break;
            case 'x': {
                char h1 = parser_next(p);
                char h2 = parser_next(p);
                int a = hex_value(h1);
                int b = hex_value(h2);
                if (a < 0 || b < 0) {
                    free(buf);
                    parser_fail(p, "invalid hexadecimal escape");
                    return NULL;
                }
                buffer_push(&buf, &len, &cap, (char)((a << 4) | b));
                break;
            }
            default:
                free(buf);
                parser_fail(p, "unknown escape sequence \\%c", esc);
                return NULL;
        }
    }
    (void)parser_next(p); /* closing quote */
    if (!buf) {
        buf = xstrdup("");
    }
    lval *v = lval_str(buf);
    free(buf);
    return v;
}

static bool is_delimiter(char c) {
    return c == '\0' || isspace((unsigned char)c) || c == '(' || c == ')' ||
           c == '{' || c == '}' || c == '"' || c == ';';
}

static lval *parse_atom(parser *p) {
    size_t start = p->pos;
    while (!is_delimiter(parser_peek(p))) {
        (void)parser_next(p);
    }
    size_t n = p->pos - start;
    if (n == 0U) {
        parser_fail(p, "unexpected character '%c'", parser_peek(p));
        return NULL;
    }

    char *token = xmalloc(n + 1U);
    memcpy(token, p->src + start, n);
    token[n] = '\0';

    errno = 0;
    char *end = NULL;
    long number = strtol(token, &end, 10);
    if (end != token && *end == '\0') {
        if (errno == ERANGE) {
            parser_fail(p, "integer literal out of range: %s", token);
            free(token);
            return NULL;
        }
        free(token);
        return lval_num(number);
    }

    lval *v = lval_sym(token);
    free(token);
    return v;
}

static lval *parse_expr(parser *p) {
    parser_skip(p);
    char c = parser_peek(p);
    if (c == '(') return parse_list(p, '(', ')', LVAL_SEXPR);
    if (c == '{') return parse_list(p, '{', '}', LVAL_QEXPR);
    if (c == '"') return parse_string(p);
    if (c == ')' || c == '}') {
        parser_fail(p, "unexpected closing delimiter '%c'", c);
        return NULL;
    }
    return parse_atom(p);
}

static lval *parse_source(const char *source, const char *name, char **error_out) {
    parser p = {
        .src = source,
        .name = name,
        .pos = 0U,
        .len = strlen(source),
        .line = 1U,
        .column = 1U,
        .error = NULL,
    };

    lval *program = lval_sexpr();
    parser_skip(&p);
    while (parser_peek(&p) != '\0') {
        lval *expr = parse_expr(&p);
        if (!expr) {
            lval_del(program);
            *error_out = p.error;
            return NULL;
        }
        lval_add(program, expr);
        parser_skip(&p);
    }
    *error_out = NULL;
    return program;
}

/* ---------- Evaluation ---------- */

static lval *lval_eval(lenv *e, lval *v);
static lval *lval_call(lenv *e, lval *f, lval *args);
static lval *builtin_eval(lenv *e, lval *args);
static lval *builtin_list(lenv *e, lval *args);
static lval *builtin_load(lenv *e, lval *args);

static lval *lval_eval_sexpr(lenv *e, lval *v) {
    for (size_t i = 0; i < v->count; ++i) {
        v->cell[i] = lval_eval(e, v->cell[i]);
    }

    for (size_t i = 0; i < v->count; ++i) {
        if (v->cell[i]->type == LVAL_ERR) {
            return lval_take(v, i);
        }
    }

    if (v->count == 0U) {
        return v;
    }
    if (v->count == 1U) {
        return lval_take(v, 0U);
    }

    lval *f = lval_pop(v, 0U);
    if (f->type != LVAL_FUN) {
        lval *err = lval_err("S-expression starts with %s, expected Function",
                             ltype_name(f->type));
        lval_del(f);
        lval_del(v);
        return err;
    }

    lval *result = lval_call(e, f, v);
    lval_del(f);
    return result;
}

static lval *lval_eval(lenv *e, lval *v) {
    if (v->type == LVAL_SYM) {
        lval *x = lenv_get(e, v);
        lval_del(v);
        return x;
    }
    if (v->type == LVAL_SEXPR) {
        return lval_eval_sexpr(e, v);
    }
    return v;
}

#define LASSERT(args, condition, ...)                    \
    do {                                                 \
        if (!(condition)) {                              \
            lval *assert_error = lval_err(__VA_ARGS__);  \
            lval_del(args);                              \
            return assert_error;                         \
        }                                                \
    } while (0)

#define LASSERT_NUM(name, args, expected)                                      \
    LASSERT(args, (args)->count == (expected),                                 \
            "function '%s' got %zu arguments, expected %zu",                  \
            name, (args)->count, (size_t)(expected))

#define LASSERT_TYPE(name, args, index, expected)                              \
    LASSERT(args, (args)->cell[(index)]->type == (expected),                   \
            "function '%s' argument %zu has type %s, expected %s",            \
            name, (size_t)(index) + 1U,                                        \
            ltype_name((args)->cell[(index)]->type), ltype_name(expected))

#define LASSERT_NOT_EMPTY(name, args, index)                                   \
    LASSERT(args, (args)->cell[(index)]->count != 0U,                          \
            "function '%s' argument %zu must not be empty",                   \
            name, (size_t)(index) + 1U)

/* ---------- Builtins: lists ---------- */

static lval *builtin_list(lenv *e, lval *args) {
    (void)e;
    args->type = LVAL_QEXPR;
    return args;
}

static lval *builtin_head(lenv *e, lval *args) {
    (void)e;
    LASSERT_NUM("head", args, 1U);
    LASSERT_TYPE("head", args, 0U, LVAL_QEXPR);
    LASSERT_NOT_EMPTY("head", args, 0U);

    lval *v = lval_take(args, 0U);
    while (v->count > 1U) {
        lval_del(lval_pop(v, 1U));
    }
    return v;
}

static lval *builtin_tail(lenv *e, lval *args) {
    (void)e;
    LASSERT_NUM("tail", args, 1U);
    LASSERT_TYPE("tail", args, 0U, LVAL_QEXPR);
    LASSERT_NOT_EMPTY("tail", args, 0U);

    lval *v = lval_take(args, 0U);
    lval_del(lval_pop(v, 0U));
    return v;
}

static lval *builtin_join(lenv *e, lval *args) {
    (void)e;
    for (size_t i = 0; i < args->count; ++i) {
        LASSERT_TYPE("join", args, i, LVAL_QEXPR);
    }
    lval *result = lval_qexpr();
    while (args->count != 0U) {
        result = lval_join(result, lval_pop(args, 0U));
    }
    lval_del(args);
    return result;
}

static lval *builtin_eval(lenv *e, lval *args) {
    LASSERT_NUM("eval", args, 1U);
    LASSERT_TYPE("eval", args, 0U, LVAL_QEXPR);
    lval *v = lval_take(args, 0U);
    v->type = LVAL_SEXPR;
    return lval_eval(e, v);
}

/* ---------- Builtins: arithmetic ---------- */

static lval *builtin_op(lenv *e, lval *args, const char *op) {
    (void)e;
    for (size_t i = 0; i < args->count; ++i) {
        LASSERT_TYPE(op, args, i, LVAL_NUM);
    }
    LASSERT(args, args->count != 0U, "function '%s' expects at least one argument", op);

    lval *x = lval_pop(args, 0U);
    if (strcmp(op, "-") == 0 && args->count == 0U) {
        x->num = -x->num;
    }

    while (args->count != 0U) {
        lval *y = lval_pop(args, 0U);
        if (strcmp(op, "+") == 0) {
            x->num += y->num;
        } else if (strcmp(op, "-") == 0) {
            x->num -= y->num;
        } else if (strcmp(op, "*") == 0) {
            x->num *= y->num;
        } else if (strcmp(op, "/") == 0) {
            if (y->num == 0L) {
                lval_del(x);
                lval_del(y);
                lval_del(args);
                return lval_err("division by zero");
            }
            x->num /= y->num;
        } else if (strcmp(op, "%") == 0) {
            if (y->num == 0L) {
                lval_del(x);
                lval_del(y);
                lval_del(args);
                return lval_err("remainder by zero");
            }
            x->num %= y->num;
        } else if (strcmp(op, "^") == 0) {
            if (y->num < 0L) {
                lval_del(x);
                lval_del(y);
                lval_del(args);
                return lval_err("negative integer exponent is unsupported");
            }
            long base = x->num;
            long exponent = y->num;
            long result = 1L;
            while (exponent > 0L) {
                if ((exponent & 1L) != 0L) result *= base;
                exponent >>= 1;
                if (exponent != 0L) base *= base;
            }
            x->num = result;
        }
        lval_del(y);
    }
    lval_del(args);
    return x;
}

static lval *builtin_add(lenv *e, lval *a) { return builtin_op(e, a, "+"); }
static lval *builtin_sub(lenv *e, lval *a) { return builtin_op(e, a, "-"); }
static lval *builtin_mul(lenv *e, lval *a) { return builtin_op(e, a, "*"); }
static lval *builtin_div(lenv *e, lval *a) { return builtin_op(e, a, "/"); }
static lval *builtin_mod(lenv *e, lval *a) { return builtin_op(e, a, "%"); }
static lval *builtin_pow(lenv *e, lval *a) { return builtin_op(e, a, "^"); }

/* ---------- Builtins: variables and functions ---------- */

static lval *builtin_var(lenv *e, lval *args, const char *name) {
    LASSERT(args, args->count >= 1U, "function '%s' expects a symbol list", name);
    LASSERT_TYPE(name, args, 0U, LVAL_QEXPR);

    lval *syms = args->cell[0];
    for (size_t i = 0; i < syms->count; ++i) {
        LASSERT(args, syms->cell[i]->type == LVAL_SYM,
                "function '%s' cannot bind %s; expected Symbol",
                name, ltype_name(syms->cell[i]->type));
    }
    LASSERT(args, syms->count == args->count - 1U,
            "function '%s' got %zu names and %zu values",
            name, syms->count, args->count - 1U);

    for (size_t i = 0; i < syms->count; ++i) {
        if (strcmp(name, "def") == 0) {
            lenv_def(e, syms->cell[i], args->cell[i + 1U]);
        } else {
            lenv_put(e, syms->cell[i], args->cell[i + 1U]);
        }
    }
    lval_del(args);
    return lval_sexpr();
}

static lval *builtin_def(lenv *e, lval *a) { return builtin_var(e, a, "def"); }
static lval *builtin_put(lenv *e, lval *a) { return builtin_var(e, a, "="); }

static lval *builtin_lambda(lenv *e, lval *args) {
    (void)e;
    LASSERT_NUM("\\", args, 2U);
    LASSERT_TYPE("\\", args, 0U, LVAL_QEXPR);
    LASSERT_TYPE("\\", args, 1U, LVAL_QEXPR);

    lval *formals = args->cell[0];
    for (size_t i = 0; i < formals->count; ++i) {
        LASSERT(args, formals->cell[i]->type == LVAL_SYM,
                "lambda formal %zu has type %s, expected Symbol",
                i + 1U, ltype_name(formals->cell[i]->type));
    }
    for (size_t i = 0; i < formals->count; ++i) {
        if (strcmp(formals->cell[i]->text, "&") == 0) {
            LASSERT(args, i + 2U == formals->count,
                    "lambda '&' must be followed by exactly one final symbol");
        }
    }

    lval *fs = lval_pop(args, 0U);
    lval *body = lval_pop(args, 0U);
    lval_del(args);
    return lval_lambda(fs, body);
}

static lval *lval_call(lenv *e, lval *f, lval *args) {
    if (f->builtin) {
        return f->builtin(e, args);
    }

    size_t given = args->count;
    size_t total = f->formals->count;

    while (args->count != 0U) {
        if (f->formals->count == 0U) {
            lval_del(args);
            return lval_err("function got %zu arguments, expected %zu", given, total);
        }

        lval *sym = lval_pop(f->formals, 0U);
        if (strcmp(sym->text, "&") == 0) {
            if (f->formals->count != 1U) {
                lval_del(sym);
                lval_del(args);
                return lval_err("invalid lambda: '&' must precede one final symbol");
            }
            lval *rest_name = lval_pop(f->formals, 0U);
            args->type = LVAL_QEXPR;
            lenv_put(f->env, rest_name, args);
            lval_del(rest_name);
            lval_del(sym);
            lval_del(args);
            args = lval_sexpr();
            break;
        }

        lval *value = lval_pop(args, 0U);
        lenv_put(f->env, sym, value);
        lval_del(sym);
        lval_del(value);
    }
    lval_del(args);

    if (f->formals->count > 0U && strcmp(f->formals->cell[0]->text, "&") == 0) {
        if (f->formals->count != 2U) {
            return lval_err("invalid lambda: '&' must precede one final symbol");
        }
        lval_del(lval_pop(f->formals, 0U));
        lval *rest_name = lval_pop(f->formals, 0U);
        lval *empty = lval_qexpr();
        lenv_put(f->env, rest_name, empty);
        lval_del(rest_name);
        lval_del(empty);
    }

    if (f->formals->count == 0U) {
        f->env->par = e;
        lval *body = lval_copy(f->body);
        body->type = LVAL_SEXPR;
        return lval_eval(f->env, body);
    }
    return lval_copy(f);
}

/* ---------- Builtins: comparison and control ---------- */

static bool lval_equal(const lval *x, const lval *y) {
    if (x->type != y->type) return false;
    switch (x->type) {
        case LVAL_NUM:
            return x->num == y->num;
        case LVAL_ERR:
        case LVAL_SYM:
        case LVAL_STR:
            return strcmp(x->text, y->text) == 0;
        case LVAL_FUN:
            if (x->builtin || y->builtin) return x->builtin == y->builtin;
            return lval_equal(x->formals, y->formals) && lval_equal(x->body, y->body);
        case LVAL_SEXPR:
        case LVAL_QEXPR:
            if (x->count != y->count) return false;
            for (size_t i = 0; i < x->count; ++i) {
                if (!lval_equal(x->cell[i], y->cell[i])) return false;
            }
            return true;
    }
    return false;
}

static lval *builtin_cmp(lenv *e, lval *args, const char *op) {
    (void)e;
    LASSERT_NUM(op, args, 2U);
    int result = 0;
    if (strcmp(op, "==") == 0) {
        result = lval_equal(args->cell[0], args->cell[1]);
    } else if (strcmp(op, "!=") == 0) {
        result = !lval_equal(args->cell[0], args->cell[1]);
    } else {
        LASSERT_TYPE(op, args, 0U, LVAL_NUM);
        LASSERT_TYPE(op, args, 1U, LVAL_NUM);
        long x = args->cell[0]->num;
        long y = args->cell[1]->num;
        if (strcmp(op, ">") == 0) result = x > y;
        if (strcmp(op, "<") == 0) result = x < y;
        if (strcmp(op, ">=") == 0) result = x >= y;
        if (strcmp(op, "<=") == 0) result = x <= y;
    }
    lval_del(args);
    return lval_num(result);
}

static lval *builtin_eq(lenv *e, lval *a) { return builtin_cmp(e, a, "=="); }
static lval *builtin_ne(lenv *e, lval *a) { return builtin_cmp(e, a, "!="); }
static lval *builtin_gt(lenv *e, lval *a) { return builtin_cmp(e, a, ">"); }
static lval *builtin_lt(lenv *e, lval *a) { return builtin_cmp(e, a, "<"); }
static lval *builtin_ge(lenv *e, lval *a) { return builtin_cmp(e, a, ">="); }
static lval *builtin_le(lenv *e, lval *a) { return builtin_cmp(e, a, "<="); }

static lval *builtin_if(lenv *e, lval *args) {
    LASSERT_NUM("if", args, 3U);
    LASSERT_TYPE("if", args, 0U, LVAL_NUM);
    LASSERT_TYPE("if", args, 1U, LVAL_QEXPR);
    LASSERT_TYPE("if", args, 2U, LVAL_QEXPR);

    size_t branch = args->cell[0]->num != 0L ? 1U : 2U;
    lval *expr = lval_copy(args->cell[branch]);
    expr->type = LVAL_SEXPR;
    lval_del(args);
    return lval_eval(e, expr);
}

/* ---------- Builtins: I/O ---------- */

static char *read_entire_file(const char *path, char **error_out) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        int saved = errno;
        int needed = snprintf(NULL, 0, "%s: %s", path, strerror(saved));
        *error_out = xmalloc((size_t)needed + 1U);
        (void)snprintf(*error_out, (size_t)needed + 1U, "%s: %s", path, strerror(saved));
        return NULL;
    }

    size_t len = 0U;
    size_t cap = 4096U;
    char *buf = xmalloc(cap);
    for (;;) {
        if (len + 2048U + 1U > cap) {
            cap *= 2U;
            buf = xrealloc(buf, cap);
        }
        size_t n = fread(buf + len, 1U, cap - len - 1U, fp);
        len += n;
        if (n == 0U) {
            if (ferror(fp)) {
                int saved = errno;
                fclose(fp);
                free(buf);
                int needed = snprintf(NULL, 0, "%s: %s", path, strerror(saved));
                *error_out = xmalloc((size_t)needed + 1U);
                (void)snprintf(*error_out, (size_t)needed + 1U,
                               "%s: %s", path, strerror(saved));
                return NULL;
            }
            break;
        }
    }
    fclose(fp);
    buf[len] = '\0';
    *error_out = NULL;
    return buf;
}

static lval *eval_file(lenv *e, const char *path) {
    char *io_error = NULL;
    char *source = read_entire_file(path, &io_error);
    if (!source) {
        lval *err = lval_err("could not load file: %s", io_error);
        free(io_error);
        return err;
    }

    char *parse_error = NULL;
    lval *program = parse_source(source, path, &parse_error);
    free(source);
    if (!program) {
        lval *err = lval_err("parse failure: %s", parse_error);
        free(parse_error);
        return err;
    }

    while (program->count != 0U) {
        lval *result = lval_eval(e, lval_pop(program, 0U));
        if (result->type == LVAL_ERR) {
            lval_println(result);
        }
        lval_del(result);
    }
    lval_del(program);
    return lval_sexpr();
}

static lval *builtin_load(lenv *e, lval *args) {
    LASSERT_NUM("load", args, 1U);
    LASSERT_TYPE("load", args, 0U, LVAL_STR);
    char *path = xstrdup(args->cell[0]->text);
    lval_del(args);
    lval *result = eval_file(e, path);
    free(path);
    return result;
}

static lval *builtin_print(lenv *e, lval *args) {
    (void)e;
    for (size_t i = 0; i < args->count; ++i) {
        lval_print(args->cell[i]);
        if (i + 1U < args->count) putchar(' ');
    }
    putchar('\n');
    lval_del(args);
    return lval_sexpr();
}

static lval *builtin_error(lenv *e, lval *args) {
    (void)e;
    LASSERT_NUM("error", args, 1U);
    LASSERT_TYPE("error", args, 0U, LVAL_STR);
    lval *err = lval_err("%s", args->cell[0]->text);
    lval_del(args);
    return err;
}

static lval *builtin_type(lenv *e, lval *args) {
    (void)e;
    LASSERT_NUM("type", args, 1U);
    lval *result = lval_str(ltype_name(args->cell[0]->type));
    lval_del(args);
    return result;
}

static void lenv_add_builtins(lenv *e) {
    lenv_add_builtin(e, "list", builtin_list);
    lenv_add_builtin(e, "head", builtin_head);
    lenv_add_builtin(e, "tail", builtin_tail);
    lenv_add_builtin(e, "join", builtin_join);
    lenv_add_builtin(e, "eval", builtin_eval);

    lenv_add_builtin(e, "+", builtin_add);
    lenv_add_builtin(e, "-", builtin_sub);
    lenv_add_builtin(e, "*", builtin_mul);
    lenv_add_builtin(e, "/", builtin_div);
    lenv_add_builtin(e, "%", builtin_mod);
    lenv_add_builtin(e, "^", builtin_pow);

    lenv_add_builtin(e, "def", builtin_def);
    lenv_add_builtin(e, "=", builtin_put);
    lenv_add_builtin(e, "\\", builtin_lambda);

    lenv_add_builtin(e, "==", builtin_eq);
    lenv_add_builtin(e, "!=", builtin_ne);
    lenv_add_builtin(e, ">", builtin_gt);
    lenv_add_builtin(e, "<", builtin_lt);
    lenv_add_builtin(e, ">=", builtin_ge);
    lenv_add_builtin(e, "<=", builtin_le);
    lenv_add_builtin(e, "if", builtin_if);

    lenv_add_builtin(e, "load", builtin_load);
    lenv_add_builtin(e, "print", builtin_print);
    lenv_add_builtin(e, "error", builtin_error);
    lenv_add_builtin(e, "type", builtin_type);
}

/* ---------- REPL ---------- */

static bool input_complete(const char *s) {
    long round = 0L;
    long curly = 0L;
    bool in_string = false;
    bool escaped = false;
    bool comment = false;

    for (const char *p = s; *p != '\0'; ++p) {
        char c = *p;
        if (comment) {
            if (c == '\n') comment = false;
            continue;
        }
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == ';') {
            comment = true;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '(') {
            round += 1L;
        } else if (c == ')') {
            round -= 1L;
        } else if (c == '{') {
            curly += 1L;
        } else if (c == '}') {
            curly -= 1L;
        }
    }
    return !in_string && round <= 0L && curly <= 0L;
}

static char *append_text(char *dst, size_t *dst_len, const char *src, size_t src_len) {
    dst = xrealloc(dst, *dst_len + src_len + 1U);
    memcpy(dst + *dst_len, src, src_len);
    *dst_len += src_len;
    dst[*dst_len] = '\0';
    return dst;
}

static void repl(lenv *e) {
    puts("Lispy 1.0 — Build Your Own Lisp compatible interpreter");
    puts("Type :quit to exit. Files use parenthesized top-level forms.");

    char *line = NULL;
    size_t line_cap = 0U;
    for (;;) {
        char *input = NULL;
        size_t input_len = 0U;
        bool first = true;

        do {
            fputs(first ? "lispy> " : "....> ", stdout);
            fflush(stdout);
            ssize_t nread = getline(&line, &line_cap, stdin);
            if (nread < 0) {
                free(input);
                free(line);
                putchar('\n');
                return;
            }
            input = append_text(input, &input_len, line, (size_t)nread);
            first = false;
        } while (!input_complete(input));

        char *trim = input;
        while (isspace((unsigned char)*trim)) ++trim;
        if (strcmp(trim, ":quit\n") == 0 || strcmp(trim, ":quit") == 0 ||
            strcmp(trim, ":q\n") == 0 || strcmp(trim, ":q") == 0) {
            free(input);
            break;
        }
        if (*trim == '\0' || *trim == '\n' || *trim == ';') {
            free(input);
            continue;
        }

        char *parse_error = NULL;
        lval *program = parse_source(input, "<stdin>", &parse_error);
        free(input);
        if (!program) {
            (void)fprintf(stderr, "Parse error: %s\n", parse_error);
            free(parse_error);
            continue;
        }

        lval *result = lval_eval(e, program);
        lval_println(result);
        lval_del(result);
    }
    free(line);
}

static char *path_beside_executable(const char *argv0, const char *filename) {
    const char *slash = strrchr(argv0, '/');
    if (!slash) return xstrdup(filename);
    size_t dir_len = (size_t)(slash - argv0) + 1U;
    size_t file_len = strlen(filename);
    char *path = xmalloc(dir_len + file_len + 1U);
    memcpy(path, argv0, dir_len);
    memcpy(path + dir_len, filename, file_len + 1U);
    return path;
}

static void try_load_prelude(lenv *e, const char *argv0) {
    const char *env_path = getenv("LISPY_PRELUDE");
    char *owned_path = NULL;
    const char *path = env_path;

    if (!path || *path == '\0') {
        if (access("prelude.lspy", R_OK) == 0) {
            path = "prelude.lspy";
        } else {
            owned_path = path_beside_executable(argv0, "prelude.lspy");
            if (access(owned_path, R_OK) == 0) {
                path = owned_path;
            } else {
                free(owned_path);
                return;
            }
        }
    }

    lval *result = eval_file(e, path);
    if (result->type == LVAL_ERR) {
        (void)fprintf(stderr, "Prelude: ");
        lval_println(result);
    }
    lval_del(result);
    free(owned_path);
}

static void print_help(const char *program) {
    (void)printf("Usage: %s [--no-prelude] [FILE ...]\n", program);
    puts("Run FILEs, or start an interactive REPL when no FILE is supplied.");
    puts("Environment: LISPY_PRELUDE=/path/to/prelude.lspy");
}

int main(int argc, char **argv) {
    bool use_prelude = true;
    int first_file = 1;

    while (first_file < argc && argv[first_file][0] == '-') {
        if (strcmp(argv[first_file], "--no-prelude") == 0) {
            use_prelude = false;
        } else if (strcmp(argv[first_file], "--help") == 0 ||
                   strcmp(argv[first_file], "-h") == 0) {
            print_help(argv[0]);
            return EXIT_SUCCESS;
        } else if (strcmp(argv[first_file], "--") == 0) {
            first_file += 1;
            break;
        } else {
            (void)fprintf(stderr, "unknown option: %s\n", argv[first_file]);
            print_help(argv[0]);
            return EXIT_FAILURE;
        }
        first_file += 1;
    }

    lenv *env = lenv_new();
    lenv_add_builtins(env);
    if (use_prelude) {
        try_load_prelude(env, argv[0]);
    }

    int status = EXIT_SUCCESS;
    if (first_file < argc) {
        for (int i = first_file; i < argc; ++i) {
            lval *result = eval_file(env, argv[i]);
            if (result->type == LVAL_ERR) {
                lval_println(result);
                status = EXIT_FAILURE;
            }
            lval_del(result);
        }
    } else {
        repl(env);
    }

    lenv_del(env);
    return status;
}
