/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "expr.h"
#include "value.h"
#include <stdio.h>
#include "lex.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* ============================================================ MODULE
 *
 * parse.c — recursive-descent parser for tea's expression language.
 *
 * Turns a token stream (from lex.h) into an AST.  The grammar follows
 * Stata's operator precedence:
 *
 *   or       :  and ('|' and)*
 *   and      :  rel ('&' rel)*
 *   rel      :  add (('==' | '!=' | '<' | '<=' | '>' | '>=') add)*
 *   add      :  mul (('+' | '-') mul)*
 *   mul      :  pow (('*' | '/') pow)*
 *   pow      :  unary ('^' unary)*
 *   unary    :  ('-' | '!') unary | primary
 *   primary  :  number
 *            |  string
 *            |  variable (with optional TS-op prefix like L. or D2.)
 *            |  variable '[' expr ']'     (subscript)
 *            |  identifier '(' args ')'   (function call)
 *            |  '(' expr ')'
 *
 * The TS-op prefix (parse_ts_prefix) handles tokens like `L.x`, `L2.x`,
 * `D2.x`, `S.x` by stripping the prefix and recording its kind+lag in
 * the AST node, so the evaluator can resolve via the panel index.
 *
 * Error handling: on the first syntax error, p->err is set to a static
 * message and parsing returns NULL.  Callers check the parser's err
 * after node_new and skip evaluation if non-NULL.
 *
 * ==================================================================== */

typedef struct { Lexer L; Frame *f; const char *err; } P;

static Node *p_or(P *p);

static Node *node_new(NodeKind k) {
    Node *n = calloc(1, sizeof *n); n->kind = k; return n;
}
void node_free(Node *n) {
    if (!n) return;
    node_free(n->a); node_free(n->b); node_free(n->next);
    free(n->lstr);
    free(n);
}

/* Parse a possibly-chained TS operator prefix like L2D. or S12.  Returns the
 * remaining identifier (the variable) and fills tskind/tslag. We support a
 * single primary operator with optional numeric order (Stata also allows
 * operator lists; v1 keeps the common single/compound L#/F#/D#/S# forms). */
static int try_tsop(const char *id, char *kind, int *lag) {
    /* id looks like  L  L2  D  F3  S  S2 ; bare letter only if followed by . */
    if (!id[0]) return 0;
    char k = toupper((unsigned char)id[0]);
    if (k!='L' && k!='F' && k!='D' && k!='S') return 0;
    const char *q = id + 1;
    int num = 0, have = 0;
    while (isdigit((unsigned char)*q)) { num = num*10 + (*q-'0'); q++; have=1; }
    if (*q != 0) return 0;            /* trailing junk -> not a TS op */
    if (!have) num = 1;               /* bare 'L' / 'F' / 'D' / 'S' -> 1 */
    *kind = k;
    *lag  = (k=='F') ? +num : -num;   /* D/S also use magnitude; sign by kind */
    return 1;
}

static Node *p_primary(P *p) {
    Tok t = lex_next(&p->L);
    if (t.kind == T_NUM) { Node *n=node_new(N_NUM); n->num=t.num; return n; }
    if (t.kind == T_STR) {
        Node *n=node_new(N_STR); strcpy(n->text,t.text);
        if (t.slen > 255 && t.sbeg) {
            n->lstr = malloc(t.slen + 1);
            memcpy(n->lstr, t.sbeg, t.slen); n->lstr[t.slen] = 0;
        }
        return n;
    }
    if (t.kind == T_LP) {
        Node *e = p_or(p);
        Tok r = lex_next(&p->L);
        if (r.kind != T_RP) p->err = "expected )";
        return e;
    }
    if (t.kind == T_MINUS) { Node *n=node_new(N_UNARY); n->op=T_MINUS; n->a=p_primary(p); return n; }
    if (t.kind == T_PLUS)  { return p_primary(p); }
    if (t.kind == T_NOT)   { Node *n=node_new(N_UNARY); n->op=T_NOT; n->a=p_primary(p); return n; }

    if (t.kind == T_DOT) {   /* missing literal: . or .a .. .z */
        Node *n=node_new(N_NUM);
        Tok pk=lex_peek(&p->L);
        if (pk.kind==T_ID && pk.text[0]>='a' && pk.text[0]<='z' && pk.text[1]==0){
            lex_next(&p->L);
            n->num = sv_miss(pk.text[0]-'a'+1);
        } else n->num = sv_miss(0);
        return n;
    }

    if (t.kind == T_ID) {
        /* function call? */
        if (lex_peek(&p->L).kind == T_LP) {
            lex_next(&p->L);
            Node *c = node_new(N_CALL);
            snprintf(c->text, sizeof c->text, "%s", t.text);
            /* date-literal constructors take a raw token, not an expression */
            int tlit = (!strcmp(t.text,"td")||!strcmp(t.text,"tm")||
                        !strcmp(t.text,"tq")||!strcmp(t.text,"tw")||
                        !strcmp(t.text,"th")||!strcmp(t.text,"ty"));
            if (tlit) {
                const char *q = p->L.p;          /* raw source after '(' */
                const char *st = q; int d = 1;
                while (*q && d) { if(*q=='(')d++; else if(*q==')'){d--; if(!d)break;} q++; }
                Node *arg = node_new(N_STR);
                int len = (int)(q-st); if(len>255)len=255;
                snprintf(arg->text, sizeof arg->text, "%.*s", len, st);
                /* trim spaces */
                for(int z=(int)strlen(arg->text)-1;z>=0&&arg->text[z]==' ';z--)arg->text[z]=0;
                c->a = arg;
                p->L.p = (*q==')') ? q+1 : q;    /* consume past ')' */
                p->L.has_peek = 0;
                return c;
            }
            Node **tail = &c->a;
            if (lex_peek(&p->L).kind != T_RP) {
                for (;;) {
                    Node *arg = p_or(p);
                    *tail = arg; tail = &arg->next;
                    if (lex_peek(&p->L).kind == T_COMMA) { lex_next(&p->L); continue; }
                    break;
                }
            }
            Tok r = lex_next(&p->L);
            if (r.kind != T_RP) p->err = "expected ) in call";
            return c;
        }
        /* time-series operator:  L.x  L2.x  D.x  F.x  S2.x */
        char tk; int lag;
        if (lex_peek(&p->L).kind == T_DOT && try_tsop(t.text, &tk, &lag)) {
            lex_next(&p->L);                 /* consume '.' */
            Tok vt = lex_next(&p->L);
            if (vt.kind != T_ID) { p->err = "expected variable after TS operator"; return node_new(N_NUM); }
            Node *n = node_new(N_TSOP);
            n->tskind = tk; n->tslag = lag;
            snprintf(n->text, sizeof n->text, "%s", vt.text);
            return n;
        }
        /* plain variable, with optional [subscript] */
        Node *v = node_new(N_VAR);
        snprintf(v->text, sizeof v->text, "%s", t.text);
        if (lex_peek(&p->L).kind == T_LBRACK) {
            lex_next(&p->L);
            v->a = p_or(p);
            Tok r = lex_next(&p->L);
            if (r.kind != T_RBRACK) p->err = "expected ]";
        }
        return v;
    }
    p->err = "expected expression";
    return node_new(N_NUM);
}

/* ---- Precedence chain ------------------------------------------------
 *
 * Each level handles one rung of the precedence ladder: p_pow at the
 * tightest binding (right-associative), then p_mul, p_add, p_cmp, p_and,
 * p_or at the loosest.  The pattern is uniform: parse a higher-level
 * subexpression on the left, then while the next token is one of the
 * operators for *this* level, consume it and parse another higher-level
 * subexpression on the right.  Left-associative for everything except
 * exponentiation.
 *
 * The whole expression entry point is p_or, the loosest binding.
 * --------------------------------------------------------------------- */

static Node *p_pow(P *p) {
    Node *l = p_primary(p);
    if (lex_peek(&p->L).kind == T_CARET) {
        lex_next(&p->L);
        Node *n = node_new(N_BINARY); n->op=T_CARET; n->a=l; n->b=p_pow(p);
        return n;
    }
    return l;
}
static Node *p_mul(P *p) {
    Node *l = p_pow(p);
    for (;;) {
        TokKind k = lex_peek(&p->L).kind;
        if (k!=T_STAR && k!=T_SLASH) break;
        lex_next(&p->L);
        Node *n=node_new(N_BINARY); n->op=k; n->a=l; n->b=p_pow(p); l=n;
    }
    return l;
}
static Node *p_add(P *p) {
    Node *l = p_mul(p);
    for (;;) {
        TokKind k = lex_peek(&p->L).kind;
        if (k!=T_PLUS && k!=T_MINUS) break;
        lex_next(&p->L);
        Node *n=node_new(N_BINARY); n->op=k; n->a=l; n->b=p_mul(p); l=n;
    }
    return l;
}
static Node *p_cmp(P *p) {
    Node *l = p_add(p);
    for (;;) {
        TokKind k = lex_peek(&p->L).kind;
        if (k!=T_LT&&k!=T_LE&&k!=T_GT&&k!=T_GE&&k!=T_EQEQ&&k!=T_NE&&k!=T_EQ) break;
        lex_next(&p->L);
        Node *n=node_new(N_BINARY); n->op=(k==T_EQ?T_EQEQ:k); n->a=l; n->b=p_add(p); l=n;
    }
    return l;
}
static Node *p_and(P *p) {
    Node *l = p_cmp(p);
    while (lex_peek(&p->L).kind == T_AND) {
        lex_next(&p->L);
        Node *n=node_new(N_BINARY); n->op=T_AND; n->a=l; n->b=p_cmp(p); l=n;
    }
    return l;
}
static Node *p_or(P *p) {
    Node *l = p_and(p);
    while (lex_peek(&p->L).kind == T_OR) {
        lex_next(&p->L);
        Node *n=node_new(N_BINARY); n->op=T_OR; n->a=l; n->b=p_and(p); l=n;
    }
    return l;
}


/* ---- scalars ---------------------------------------------------------------
 * `scalar name = exp` keeps one number or one string under a name.  In an
 * expression the name stands for the value, either bare or as
 * scalar(name).  A variable of the same name wins over a bare scalar, so
 * scalar(name) is the way to be sure.  (Before v1.6.65 a scalar could be
 * stored but not used: `display s` printed the letter s.) */
typedef struct TeaScalar { char name[33]; int is_str; double num; char *str;
                           struct TeaScalar *next; } TeaScalar;
static TeaScalar *g_scalars = NULL;

static TeaScalar *scalar_find(const char *name){
    for(TeaScalar *t = g_scalars; t; t = t->next) if(!strcmp(t->name, name)) return t;
    return NULL;
}
void tea_scalar_set(const char *name, int is_str, double num, const char *str){
    TeaScalar *t = scalar_find(name);
    if(!t){ t = calloc(1, sizeof *t); snprintf(t->name, sizeof t->name, "%s", name);
            t->next = g_scalars; g_scalars = t; }
    free(t->str); t->str = NULL;
    t->is_str = is_str; t->num = num;
    if(is_str){ const char *src = str ? str : ""; size_t L = strlen(src);
                t->str = malloc(L + 1); memcpy(t->str, src, L + 1); }
}
/* 0: no such scalar, 1: number in *num, 2: string in *str */
int tea_scalar_get(const char *name, double *num, const char **str){
    TeaScalar *t = scalar_find(name);
    if(!t) return 0;
    if(t->is_str){ if(str) *str = t->str; return 2; }
    if(num) *num = t->num;
    return 1;
}
/* drop one scalar (name) or all of them (NULL).  Returns how many went. */
int tea_scalar_drop(const char *name){
    int n = 0;
    for(TeaScalar **pp = &g_scalars; *pp; ){
        TeaScalar *t = *pp;
        if(!name || !strcmp(t->name, name)){ *pp = t->next; free(t->str); free(t); n++; }
        else pp = &t->next;
    }
    return n;
}
/* the k-th scalar's name (for `scalar list`), or NULL past the end */
const char *tea_scalar_name(int k){
    for(TeaScalar *t = g_scalars; t; t = t->next) if(k-- == 0) return t->name;
    return NULL;
}
static void scalar_into_node(Node *n, const TeaScalar *t){
    Node *sub = n->a; n->a = NULL; node_free(sub);
    if(t->is_str){
        n->kind = N_STR; snprintf(n->text, sizeof n->text, "%s", t->str ? t->str : "");
        free(n->lstr); n->lstr = NULL;
        if(t->str && strlen(t->str) > 255){
            size_t ln = strlen(t->str);
            n->lstr = malloc(ln + 1); memcpy(n->lstr, t->str, ln + 1);
        }
    }
    else         { n->kind = N_NUM; n->num = t->num; }
}

/* ---- parse-time variable validation -------------------------------------
 * Stata errors r(111) the moment an expression names a variable that does
 * not exist; it never evaluates.  tea used to resolve unknown names to
 * missing at eval time (with the error flag set but ignored by callers),
 * which meant a typo in `keep if` could silently destroy the dataset.
 * Validate the whole AST here so every expression consumer is protected. */
static const char *g_valerr_buf(void){
    static char buf[200]; return buf;
}
static int validate_vars(Node *n, Frame *f, const char **err){
    if(!n) return 1;
    if(n->kind == N_CALL && !strcmp(n->text,"e"))
        return validate_vars(n->next, f, err);   /* skip the result-name arg */
    if(n->kind == N_CALL && !strcmp(n->text,"c")){
        /* c(name) with a name tea does not have (the ones it has were
         * replaced by their values before the expression was parsed; see
         * c_value in interp.c).  Say so, instead of
         * "variable name not found". */
        Node *arg = n->a;
        char *buf = (char*)g_valerr_buf();
        snprintf(buf, 200, "tea has no c() value called %.32s (it has N, k, pi,"
                 " current_date, current_time, pwd, os, dirsep, tea_version)",
                 (arg && arg->kind == N_VAR) ? arg->text : "...");
        *err = buf; return 0;
    }
    if(n->kind == N_CALL && !strcmp(n->text,"scalar")){
        /* scalar(name): the value, whatever variables are called */
        Node *arg = n->a;
        TeaScalar *t = (arg && arg->kind == N_VAR && !arg->a && !arg->next)
                     ? scalar_find(arg->text) : NULL;
        if(!t){
            char *buf = (char*)g_valerr_buf();
            snprintf(buf, 128, "scalar %s not found",
                     (arg && arg->kind == N_VAR) ? arg->text : "(name)");
            *err = buf; return 0;
        }
        scalar_into_node(n, t);
        return validate_vars(n->next, f, err);
    }
    if(n->kind == N_VAR || n->kind == N_TSOP){
        if(strcmp(n->text,"_n") && strcmp(n->text,"_N") &&
           strcmp(n->text,"_pi") && strcmp(n->text,"_rc")){
            int vi = var_find_abbrev(f, n->text);
            char *buf = (char*)g_valerr_buf();
            if(vi == -2){
                snprintf(buf, 128, "%s is an ambiguous abbreviation", n->text);
                *err = buf; return 0;
            }
            if(vi < 0 && n->kind == N_VAR && !n->a){
                /* not a variable: a scalar of that name stands in */
                TeaScalar *t = scalar_find(n->text);
                if(t){ scalar_into_node(n, t);
                       return validate_vars(n->next, f, err); }
            }
            if(vi < 0){
                snprintf(buf, 128, "variable %s not found", n->text);
                *err = buf; return 0;
            }
            /* canonicalize: rewrite the abbreviation to the full name so the
             * evaluator and all downstream consumers see the real variable */
            if(strcmp(n->text, f->vars[vi].name))
                snprintf(n->text, sizeof n->text, "%s", f->vars[vi].name);
        }
    }
    return validate_vars(n->a, f, err)
        && validate_vars(n->b, f, err)
        && validate_vars(n->next, f, err);
}

/* ---- parse-time type checking ---------------------------------------------
 * Stata stops with "type mismatch", r(109), when a string stands where a
 * number is needed or the other way round.  tea's evaluator instead read
 * a string as missing wherever a number was expected, and said nothing:
 *
 *     keep if code > 0        code a string: every row kept
 *     gen z = name * 2        all missing
 *     gen k = strlen(year)    year a number: all missing
 *     drop if id == "A1"      id a number: nothing dropped
 *
 * (Found 2026-12-10; checked here since v1.6.77.)  The types are known
 * before anything is evaluated: literals, variables, and what each
 * operator and function returns.  So the check is made on the parsed
 * expression, and a mismatch stops the command before it touches the
 * data.  A function that is not in the table below is left alone. */
int g_expr_type_mismatch = 0;

typedef struct { const char *name; char ret; const char *args; int min; } FnSig;
/* ret and args: n number, s string, a either.  A trailing * repeats the
 * letter before it.  min: fewest arguments. */
static const FnSig g_fnsig[] = {
    {"abs",'n',"n",1},{"int",'n',"n",1},{"round",'n',"nn",1},{"floor",'n',"n",1},
    {"ceil",'n',"n",1},{"sqrt",'n',"n",1},{"exp",'n',"n",1},{"ln",'n',"n",1},
    {"log",'n',"n",1},{"log10",'n',"n",1},{"sin",'n',"n",1},{"cos",'n',"n",1},
    {"tan",'n',"n",1},{"asin",'n',"n",1},{"acos",'n',"n",1},{"atan",'n',"n",1},
    {"atan2",'n',"nn",2},{"sinh",'n',"n",1},{"cosh",'n',"n",1},{"tanh",'n',"n",1},
    {"normal",'n',"n",1},{"normalden",'n',"nnn",1},{"lnnormal",'n',"n",1},
    {"lnnormalden",'n',"nnn",1},{"invnormal",'n',"n",1},{"ttail",'n',"nn",2},
    {"invttail",'n',"nn",2},{"Ftail",'n',"nnn",3},{"F",'n',"nnn",3},
    {"chi2tail",'n',"nn",2},{"chi2",'n',"nn",2},{"sign",'n',"n",1},
    {"mod",'n',"nn",2},{"max",'n',"n*",1},{"min",'n',"n*",1},{"sum",'n',"n",1},
    {"runiform",'n',"",0},{"rnormal",'n',"nn",0},
    {"missing",'n',"a*",1},
    {"length",'n',"s",1},{"strlen",'n',"s",1},
    {"upper",'s',"s",1},{"toupper",'s',"s",1},{"strupper",'s',"s",1},
    {"lower",'s',"s",1},{"tolower",'s',"s",1},{"strlower",'s',"s",1},
    {"proper",'s',"s",1},{"strproper",'s',"s",1},
    {"trim",'s',"s",1},{"strtrim",'s',"s",1},{"ltrim",'s',"s",1},{"rtrim",'s',"s",1},
    {"fileread",'s',"s",1},{"fileexists",'n',"s",1},
    {"itrim",'s',"s",1},{"strtoname",'s',"sn",1},{"strreverse",'s',"s",1},
    {"strpos",'n',"ss",2},{"strrpos",'n',"ss",2},{"substr",'s',"snn",3},
    {"subinstr",'s',"sssn",3},{"subinword",'s',"sssn",3},{"word",'s',"sn",2},
    {"wordcount",'n',"s",1},{"abbrev",'s',"sn",2},{"char",'s',"n",1},
    {"string",'s',"ns",1},{"strofreal",'s',"ns",1},{"real",'n',"s",1},
    {"strmatch",'n',"ss",2},{"regexm",'n',"ss",2},{"regexs",'s',"n",1},
    {"regexr",'s',"sss",3},
    {"mdy",'n',"nnn",3},{"ym",'n',"nn",2},{"yq",'n',"nn",2},{"yh",'n',"nn",2},
    {"yw",'n',"nn",2},{"yofd",'n',"n",1},{"year",'n',"n",1},{"month",'n',"n",1},
    {"day",'n',"n",1},{"dow",'n',"n",1},{"quarter",'n',"n",1},{"halfyear",'n',"n",1},
    {"doy",'n',"n",1},{"week",'n',"n",1},{"mofd",'n',"n",1},{"qofd",'n',"n",1},
    {"hofd",'n',"n",1},{"wofd",'n',"n",1},{"dofm",'n',"n",1},{"dofq",'n',"n",1},
    {"dofh",'n',"n",1},{"dofy",'n',"n",1},
    {"quarterly",'n',"ssn",2},{"monthly",'n',"ssn",2},{"halfyearly",'n',"ssn",2},
    {"weekly",'n',"ssn",2},{"yearly",'n',"ssn",2},{"date",'n',"ssn",2},{"daily",'n',"ssn",2},
    {NULL,0,NULL,0}
};

static char tm_fail(const char **err, const char *fmt, const char *a, const char *b, int k){
    char *buf = (char*)g_valerr_buf();
    char msg[160]; snprintf(msg, sizeof msg, fmt, a, b, k);
    snprintf(buf, 200, "type mismatch: %s", msg);
    *err = buf; g_expr_type_mismatch = 1; return 0;
}
static const char *tm_word(char t){ return t == 's' ? "a string" : "a number"; }

static const char *tm_opname(int op){
    switch(op){
        case T_PLUS: return "+"; case T_MINUS: return "-"; case T_STAR: return "*";
        case T_SLASH: return "/"; case T_CARET: return "^"; case T_EQEQ: return "==";
        case T_NE: return "!="; case T_LT: return "<"; case T_LE: return "<=";
        case T_GT: return ">"; case T_GE: return ">="; case T_AND: return "&";
        case T_OR: return "|"; case T_NOT: return "!"; default: return "?";
    }
}

/* The type of an expression: 'n', 's', '?' (cannot be told), or 0 with
 * *err set when it holds a mismatch. */
static char type_of(Node *n, Frame *f, const char **err){
    if(!n) return '?';
    switch(n->kind){
    case N_NUM: return 'n';
    case N_STR: return 's';
    case N_VAR: {
        if(n->a){
            char t = type_of(n->a, f, err);
            if(!t) return 0;
            if(t == 's') return tm_fail(err, "%s[...]: the subscript is a string", n->text, "", 0);
        }
        if(!strcmp(n->text,"_n") || !strcmp(n->text,"_N") ||
           !strcmp(n->text,"_pi") || !strcmp(n->text,"_rc")) return 'n';
        int vi = var_find(f, n->text);
        if(vi < 0) return '?';
        return f->vars[vi].type == VT_STR ? 's' : 'n';
    }
    case N_TSOP: {
        int vi = var_find(f, n->text);
        if(vi >= 0 && f->vars[vi].type == VT_STR)
            return tm_fail(err, "a time-series operator on %s, which is a string", n->text, "", 0);
        return 'n';
    }
    case N_UNARY: {
        char t = type_of(n->a, f, err);
        if(!t) return 0;
        if(t == 's') return tm_fail(err, "%s applied to a string", tm_opname(n->op), "", 0);
        return 'n';
    }
    case N_BINARY: {
        char l = type_of(n->a, f, err); if(!l) return 0;
        char r = type_of(n->b, f, err); if(!r) return 0;
        int op = n->op;
        if(op == T_PLUS){
            if(l != '?' && r != '?' && l != r)
                return tm_fail(err, "%s + %s", tm_word(l), tm_word(r), 0);
            return l != '?' ? l : r;
        }
        if(op == T_STAR){
            /* "ab" * 3 is "ababab" */
            if(l == 's' && r == 's') return tm_fail(err, "a string * a string", "", "", 0);
            if(l == 's' || r == 's') return 's';
            return (l == '?' || r == '?') ? '?' : 'n';
        }
        if(op == T_EQEQ || op == T_NE || op == T_LT || op == T_LE || op == T_GT || op == T_GE){
            if(l != '?' && r != '?' && l != r){
                char w[40]; snprintf(w, sizeof w, "%s %s", tm_word(l), tm_opname(op));
                return tm_fail(err, "%s %s", w, tm_word(r), 0);
            }
            return 'n';
        }
        /* - / ^ & | : numbers only */
        if(l == 's' || r == 's')
            return tm_fail(err, "%s with a string", tm_opname(op), "", 0);
        return 'n';
    }
    case N_CALL: {
        const char *fn = n->text;
        if(!strcmp(fn,"cond")){
            Node *a1 = n->a, *a2 = a1 ? a1->next : NULL, *a3 = a2 ? a2->next : NULL;
            char t1 = type_of(a1, f, err); if(a1 && !t1) return 0;
            char t2 = type_of(a2, f, err); if(a2 && !t2) return 0;
            char t3 = type_of(a3, f, err); if(a3 && !t3) return 0;
            if(t1 == 's') return tm_fail(err, "cond(): the condition is a string", "", "", 0);
            if(t2 != '?' && t3 != '?' && t2 != t3)
                return tm_fail(err, "cond(): one result is %s and the other %s", tm_word(t2), tm_word(t3), 0);
            return t2 != '?' ? t2 : t3;
        }
        if(!strcmp(fn,"inlist") || !strcmp(fn,"inrange")){
            char first = '?';
            for(Node *p = n->a; p; p = p->next){
                char t = type_of(p, f, err); if(!t) return 0;
                if(t == '?') continue;
                if(first == '?') first = t;
                else if(t != first)
                    return tm_fail(err, "%s(): numbers and strings together", fn, "", 0);
            }
            return 'n';
        }
        const FnSig *sg = NULL;
        for(const FnSig *q = g_fnsig; q->name; q++) if(!strcmp(q->name, fn)){ sg = q; break; }
        if(!sg) return '?';          /* e(), r(), date literals, anything not listed */
        size_t L = strlen(sg->args);
        int star = L > 0 && sg->args[L-1] == '*';
        int k = 0;
        for(Node *p = n->a; p; p = p->next, k++){
            char want;
            if(star) want = sg->args[(size_t)k < L - 1 ? (size_t)k : L - 2];
            else if((size_t)k < L) want = sg->args[k];
            else break;                              /* too many: the evaluator's business */
            char t = type_of(p, f, err); if(!t) return 0;
            if(want != 'a' && t != '?' && t != want)
                return tm_fail(err, "%s() needs %s as argument %d", fn, tm_word(want), k + 1);
        }
        return sg->ret;
    }
    }
    return '?';
}

/* 'n', 's', or '?' when it cannot be told: the type of a parsed expression */
char expr_type(Node *n, Frame *f){
    const char *e = NULL;
    if(!n || !f) return '?';
    char t = type_of(n, f, &e);
    return t ? t : '?';
}

Node *expr_parse(const char *src, Frame *f, const char **err) {
    P p; lex_init(&p.L, src); p.f=f; p.err=NULL;
    Node *n = p_or(&p);
    if (!p.err && lex_peek(&p.L).kind != T_EOF) p.err = "trailing tokens in expression";
    if (!p.err && p.L.err) p.err = p.L.err;
    if (p.err) { *err = p.err; node_free(n); return NULL; }
    if (f && !validate_vars(n, f, err)) { node_free(n); return NULL; }
    if (f && !type_of(n, f, err)) { node_free(n); return NULL; }
    *err = NULL;
    return n;
}
