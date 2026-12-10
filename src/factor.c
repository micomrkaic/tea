/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * factor.c — Stata-style factor-variable expansion.
 *
 * See factor.h for the grammar.  The expansion works on the whole
 * varlist, not on one token, because which cells of an interaction
 * become columns depends on what else is in the model:
 *
 *   1. PLAN.  Every token of the varlist is parsed into terms (a term is
 *      a list of atoms joined by '#'; `##` unrolls into main effects and
 *      all interactions).  Plain variables are registered as continuous
 *      one-atom terms.  The plan is the list of terms in the model.
 *
 *   2. LEVELS.  The levels of an `i.` atom are the values its variable
 *      takes in the estimation sample (the rows the command will use),
 *      and the base level is the smallest of those unless the atom says
 *      otherwise (ib#., ib(first), ib(last), ib(freq), ibn.).
 *
 *   3. CELLS.  A term's cells are all combinations of its atoms' levels,
 *      the last atom varying fastest.  A cell is left out when a subset S
 *      of its atoms sits at base levels and the term without S is itself
 *      in the model (the empty term — the constant — always counts).
 *      So i.a alone drops its base level; i.a#i.b alone drops only the
 *      cell where both are at base; i.a i.a#i.b keeps, for every level
 *      of a, the non-base levels of b; and i.a##i.b keeps only the cells
 *      where neither is at base.  i.a#c.x has a slope for every level of
 *      a unless x is in the model too.
 *
 *   4. COLUMNS.  A cell's value at a row is the product of the level
 *      indicators and the continuous variables; missing propagates.
 */
#define _GNU_SOURCE
#include "factor.h"
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdbool.h>
#include <math.h>

/* ---- token detection -------------------------------------------------- */

static bool is_name_start(int ch){ return isalpha(ch) || ch == '_'; }

bool factor_is_factor_token(const char *tok)
{
    if(!tok || !*tok) return false;
    if(strchr(tok, '#')) return true;
    if(tok[0] == 'i' && tok[1] == '.') return true;
    if(tok[0] == 'c' && tok[1] == '.') return true;
    if(!strncmp(tok, "ibn.", 4)) return true;
    if(!strncmp(tok, "ib(", 3)) return true;
    /* ib<digits>.  b<digits>.  i<digits>. */
    {
        const char *p = NULL;
        if(tok[0] == 'i' && tok[1] == 'b' && isdigit((unsigned char)tok[2])) p = tok + 2;
        else if((tok[0] == 'i' || tok[0] == 'b') && isdigit((unsigned char)tok[1])) p = tok + 1;
        if(p){
            while(isdigit((unsigned char)*p)) p++;
            if(*p == '.' && is_name_start((unsigned char)p[1])) return true;
        }
    }
    /* Coefficient-name form: <integer>[b|o|bn].<varname> — one level's
     * indicator, as it appears in coefficient tables. */
    if(isdigit((unsigned char)tok[0])){
        const char *p = tok;
        while(isdigit((unsigned char)*p)) p++;
        if(*p == 'b' && p[1] == 'n') p += 2;
        else if(*p == 'b' || *p == 'o') p++;
        if(*p == '.' && is_name_start((unsigned char)p[1])) return true;
    }
    return false;
}

/* ---- atoms and terms -------------------------------------------------- */

enum { BASE_FIRST = 0, BASE_LEVEL, BASE_LAST, BASE_FREQ, BASE_NONE };

typedef struct {
    char kind;            /* 'I' factor, 'C' continuous, 'L' one fixed level */
    char varname[33];
    int  base_mode;       /* 'I': how the base level is chosen */
    long level;           /* 'I' with BASE_LEVEL: the base; 'L': the level */
    int  var_idx;
} Atom;

#define MAX_ATOMS_PER_TERM 8
#define MAX_TERMS          64

typedef struct {
    Atom atoms[MAX_ATOMS_PER_TERM];
    int  n_atoms;
} Term;

static int read_long(const char **s, long *out)
{
    const char *p = *s; long b = 0; int n = 0;
    while(isdigit((unsigned char)*p)){ b = b*10 + (*p - '0'); p++; n++; }
    *s = p; *out = b;
    return n;
}

/* Parse one atom.  `in_interaction` says the atom is one of several
 * joined by '#': there a bare name is a factor (a#b is i.a#i.b), which
 * is Stata's rule. */
static int parse_atom(const char **p, Atom *out, bool in_interaction, const char **err)
{
    const char *s = *p;
    memset(out, 0, sizeof *out);
    out->base_mode = BASE_FIRST;

    if(s[0] == 'i' && s[1] == '.'){
        out->kind = 'I'; s += 2;
    } else if(s[0] == 'c' && s[1] == '.'){
        out->kind = 'C'; s += 2;
    } else if(!strncmp(s, "ibn.", 4)){
        out->kind = 'I'; out->base_mode = BASE_NONE; s += 4;
    } else if(!strncmp(s, "ib(", 3)){
        out->kind = 'I'; s += 3;
        if(!strncmp(s, "first)", 6)){ out->base_mode = BASE_FIRST; s += 6; }
        else if(!strncmp(s, "last)", 5)){ out->base_mode = BASE_LAST; s += 5; }
        else if(!strncmp(s, "freq)", 5)){ out->base_mode = BASE_FREQ; s += 5; }
        else if(!strncmp(s, "none)", 5)){ out->base_mode = BASE_NONE; s += 5; }
        else if(isdigit((unsigned char)*s)){
            long b; read_long(&s, &b);
            if(*s != ')'){ *err = "ib(): expected ')'"; return -1; }
            s++; out->base_mode = BASE_LEVEL; out->level = b;
        } else { *err = "ib(): expected first, last, freq, none or a level"; return -1; }
        if(*s != '.'){ *err = "expected '.' after ib()"; return -1; }
        s++;
    } else if((s[0] == 'i' && s[1] == 'b' && isdigit((unsigned char)s[2]))
              || (s[0] == 'b' && isdigit((unsigned char)s[1]))){
        out->kind = 'I'; s += (s[0] == 'i') ? 2 : 1;
        long b; read_long(&s, &b);
        if(*s != '.'){ *err = "expected '.' after ib<n>"; return -1; }
        s++; out->base_mode = BASE_LEVEL; out->level = b;
    } else if(s[0] == 'i' && isdigit((unsigned char)s[1])){
        /* i<n>.var: the indicator of one level */
        s++;
        long b; read_long(&s, &b);
        if(*s != '.'){ *err = "expected '.' after i<n>"; return -1; }
        s++; out->kind = 'L'; out->level = b;
    } else if(isdigit((unsigned char)s[0])){
        /* <n>.var, and the names Stata gives base and omitted levels:
         * <n>b.var, <n>o.var, <n>bn.var */
        long b; read_long(&s, &b);
        if(*s == 'b' && s[1] == 'n') s += 2;
        else if(*s == 'b' || *s == 'o') s++;
        if(*s != '.'){ *err = "expected '.' after the level"; return -1; }
        s++; out->kind = 'L'; out->level = b;
    } else {
        out->kind = in_interaction ? 'I' : 'C';
    }
    int n = 0;
    while(*s && (isalnum((unsigned char)*s) || *s == '_') && n < 32)
        out->varname[n++] = *s++;
    out->varname[n] = 0;
    if(n == 0){ *err = "missing variable name in factor term"; return -1; }
    *p = s;
    return 0;
}

/* The identity of an atom for the "is this term in the model" test.
 * i.a, ib3.a and a bare a inside # are the same factor; c.x and a plain
 * x are the same continuous variable; a fixed level is its own thing. */
static void atom_sig(const Atom *a, char *out, size_t sz)
{
    if(a->kind == 'L') snprintf(out, sz, "L%ld:%s", a->level, a->varname);
    else               snprintf(out, sz, "%c:%s", a->kind, a->varname);
}

static int cmp_str(const void *a, const void *b){ return strcmp((const char *)a, (const char *)b); }

/* Signature of the atoms of t whose bit is set in `mask`: sorted, so
 * a#b and b#a are one term.  The empty set gives "". */
static void term_sig(const Term *t, unsigned mask, char *out, size_t sz)
{
    char parts[MAX_ATOMS_PER_TERM][48]; int n = 0;
    for(int a = 0; a < t->n_atoms; a++)
        if(mask & (1u << a)) atom_sig(&t->atoms[a], parts[n++], sizeof parts[0]);
    qsort(parts, (size_t)n, sizeof parts[0], cmp_str);
    size_t pos = 0; out[0] = 0;
    for(int i = 0; i < n && pos + 1 < sz; i++)
        pos += (size_t)snprintf(out + pos, sz - pos, "%s%s", i ? "|" : "", parts[i]);
}

/* Parse a token into terms.  `##` produces the main effects and every
 * interaction of the atoms; duplicates (c.x##c.x) are kept once. */
static int parse_token(const char *token, Term *terms, int *n_terms, const char **err)
{
    *n_terms = 0;
    Atom flat[MAX_ATOMS_PER_TERM];
    int n_flat = 0;
    bool any_double = false;
    bool multi = strchr(token, '#') != NULL;

    const char *p = token;
    while(*p == ' ' || *p == '\t') p++;
    while(*p){
        if(n_flat >= MAX_ATOMS_PER_TERM){ *err = "too many variables in one factor term"; return -1; }
        if(parse_atom(&p, &flat[n_flat], multi, err) < 0) return -1;
        n_flat++;
        if(!*p) break;
        if(*p == '#'){
            if(p[1] == '#'){ any_double = true; p += 2; } else p++;
            if(!*p){ *err = "factor term ends in '#'"; return -1; }
        } else { *err = "expected '#' between the parts of a factor term"; return -1; }
    }
    if(n_flat < 1){ *err = "empty factor term"; return -1; }

    if(n_flat == 1 || !any_double){
        terms[0].n_atoms = n_flat;
        for(int i = 0; i < n_flat; i++) terms[0].atoms[i] = flat[i];
        *n_terms = 1;
        return 0;
    }

    if(n_flat > 5){ *err = "## of more than five variables is not supported"; return -1; }
    int nt = 0;
    for(int order = 1; order <= n_flat; order++){
        for(unsigned mask = 1; mask < (1u << n_flat); mask++){
            int pop = 0;
            for(int i = 0; i < n_flat; i++) if(mask & (1u << i)) pop++;
            if(pop != order) continue;
            Term t; t.n_atoms = 0;
            for(int i = 0; i < n_flat; i++) if(mask & (1u << i)) t.atoms[t.n_atoms++] = flat[i];
            char sig[400]; term_sig(&t, ~0u, sig, sizeof sig);
            bool dup = false;
            /* c.x##c.x: the main effect once; x#x is kept (it is x squared) */
            for(int k = 0; k < nt && !dup; k++){
                char s2[400]; term_sig(&terms[k], ~0u, s2, sizeof s2);
                if(!strcmp(sig, s2)) dup = true;
            }
            if(dup) continue;
            if(nt >= MAX_TERMS){ *err = "factor expansion too large"; return -1; }
            terms[nt++] = t;
        }
    }
    *n_terms = nt;
    return 0;
}

/* ---- the plan: which terms are in the model --------------------------- */

static char (*g_plan)[400] = NULL;
static int   g_nplan = 0, g_plan_cap = 0;
static char (*g_done)[400] = NULL;      /* terms already turned into columns */
static int   g_ndone = 0, g_done_cap = 0;

void factor_plan_reset(void)
{
    g_nplan = 0; g_ndone = 0;
}

static void plan_add(const char *sig)
{
    for(int i = 0; i < g_nplan; i++) if(!strcmp(g_plan[i], sig)) return;
    if(g_nplan == g_plan_cap){
        g_plan_cap = g_plan_cap ? g_plan_cap*2 : 32;
        g_plan = realloc(g_plan, (size_t)g_plan_cap * sizeof *g_plan);
    }
    snprintf(g_plan[g_nplan++], sizeof g_plan[0], "%s", sig);
}

static bool plan_has(const char *sig)
{
    if(!sig[0]) return true;                 /* the constant */
    for(int i = 0; i < g_nplan; i++) if(!strcmp(g_plan[i], sig)) return true;
    return false;
}

void factor_plan_plain(const char *varname)
{
    char sig[400]; snprintf(sig, sizeof sig, "C:%s", varname);
    plan_add(sig);
}

int factor_plan_token(const char *token, const char **err)
{
    Term terms[MAX_TERMS]; int nt = 0;
    if(parse_token(token, terms, &nt, err) < 0) return -1;
    for(int t = 0; t < nt; t++){
        char sig[400]; term_sig(&terms[t], ~0u, sig, sizeof sig);
        plan_add(sig);
    }
    return 0;
}

int factor_token_vars(Frame *f, const char *token, int *vars, int maxv, const char **err)
{
    Term terms[MAX_TERMS]; int nt = 0;
    if(parse_token(token, terms, &nt, err) < 0) return -1;
    int n = 0;
    for(int t = 0; t < nt; t++) for(int a = 0; a < terms[t].n_atoms; a++){
        int vi = var_find(f, terms[t].atoms[a].varname);
        if(vi < 0){
            static char buf[80];
            snprintf(buf, sizeof buf, "variable %s not found", terms[t].atoms[a].varname);
            *err = buf; return -1;
        }
        bool seen = false;
        for(int k = 0; k < n; k++) if(vars[k] == vi) seen = true;
        if(!seen && n < maxv) vars[n++] = vi;
    }
    return n;
}

/* ---- base cells, for _b[] lookups ------------------------------------- */

static char (*g_bases)[80] = NULL;
static int   g_nbases = 0, g_bases_cap = 0;
static int   g_bases_stale = 0;

/* The list belongs to the last estimation.  A new command marks it
 * stale; it is emptied when that command expands a factor variable, or
 * when it posts coefficients (factor_bases_commit) — so test and lincom
 * after the estimation still see it. */
void factor_bases_reset(void){ g_bases_stale = 1; }
void factor_bases_commit(void){ if(g_bases_stale){ g_nbases = 0; g_bases_stale = 0; } }
int  factor_bases_count(void){ return g_nbases; }
const char *factor_base_name(int i){ return (i >= 0 && i < g_nbases) ? g_bases[i] : NULL; }

static void bases_add(const char *nm)
{
    factor_bases_commit();
    for(int i = 0; i < g_nbases; i++) if(!strcmp(g_bases[i], nm)) return;
    if(g_nbases == g_bases_cap){
        g_bases_cap = g_bases_cap ? g_bases_cap*2 : 16;
        g_bases = realloc(g_bases, (size_t)g_bases_cap * sizeof *g_bases);
    }
    snprintf(g_bases[g_nbases++], sizeof g_bases[0], "%s", nm);
}

/* ---- column materialisation ------------------------------------------- */

static int append_temp_column(Frame *f, const char *name)
{
    if(f->nvar == f->cap_var){
        f->cap_var = f->cap_var ? f->cap_var * 2 : 8;
        f->vars = realloc(f->vars, f->cap_var * sizeof *f->vars);
    }
    Variable *v = &f->vars[f->nvar];
    memset(v, 0, sizeof *v);
    snprintf(v->name, sizeof v->name, "%s", name);
    v->type = VT_NUM;
    snprintf(v->format, sizeof v->format, "%%9.0g");
    v->num = malloc((f->nobs ? f->nobs : 1) * sizeof(double));
    for(size_t i = 0; i < f->nobs; i++) v->num[i] = SV_MISS;
    v->cap = f->nobs;
    f->nvar++;
    return f->nvar - 1;
}

static int cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Levels of one 'I' atom in the sample, and its base. */
static int discover_levels(Frame *f, const Atom *at, const char *sample,
                           double **levels, int *n_levels, int *base_idx,
                           const char **err)
{
    static char buf[160];
    *levels = NULL; *n_levels = 0; *base_idx = -1;
    Variable *v = &f->vars[at->var_idx];
    size_t n = f->nobs;
    double *vals = malloc((n ? n : 1) * sizeof(double));
    size_t nv = 0;
    for(size_t i = 0; i < n; i++){
        if(sample && !sample[i]) continue;
        double x = v->num[i];
        if(sv_is_miss(x)) continue;
        if(x < 0 || x != floor(x)){
            snprintf(buf, sizeof buf,
                "factor variable %s has %s values (factor variables must be non-negative integers)",
                at->varname, x < 0 ? "negative" : "non-integer");
            *err = buf; free(vals); return -1;
        }
        vals[nv++] = x;
    }
    if(nv == 0){
        snprintf(buf, sizeof buf, "factor variable %s has no observations in the sample", at->varname);
        *err = buf; free(vals); return -1;
    }
    qsort(vals, nv, sizeof(double), cmp_dbl);
    /* unique levels and their counts */
    double *lv = malloc(nv * sizeof(double));
    long *cnt = malloc(nv * sizeof(long));
    int nu = 0;
    for(size_t i = 0; i < nv; i++){
        if(nu == 0 || vals[i] != lv[nu-1]){ lv[nu] = vals[i]; cnt[nu] = 1; nu++; }
        else cnt[nu-1]++;
    }
    free(vals);
    switch(at->base_mode){
        case BASE_FIRST: *base_idx = 0; break;
        case BASE_LAST:  *base_idx = nu - 1; break;
        case BASE_NONE:  *base_idx = -1; break;
        case BASE_FREQ: {
            int best = 0;
            for(int k = 1; k < nu; k++) if(cnt[k] > cnt[best]) best = k;
            *base_idx = best; break; }
        case BASE_LEVEL: {
            int found = -1;
            for(int k = 0; k < nu; k++) if((long)lv[k] == at->level){ found = k; break; }
            if(found < 0){
                snprintf(buf, sizeof buf, "factor variable %s: base level %ld is not in the sample",
                         at->varname, at->level);
                *err = buf; free(lv); free(cnt); return -1;
            }
            *base_idx = found; break; }
    }
    free(cnt);
    *levels = lv; *n_levels = nu;
    return 0;
}

/* The name of a cell: "<level>.<var>" for a factor atom, "c.<var>" for a
 * continuous one inside an interaction, atoms joined by '#'.  A term
 * that is one continuous variable is just that variable. */
static void make_cell_name(const Term *t, const long *level_for, const char *mark,
                           char *out, size_t out_sz)
{
    size_t pos = 0; out[0] = 0;
    for(int a = 0; a < t->n_atoms && pos + 1 < out_sz; a++){
        if(a > 0) pos += (size_t)snprintf(out + pos, out_sz - pos, "#");
        if(pos + 1 >= out_sz) break;
        if(t->atoms[a].kind == 'C')
            pos += (size_t)snprintf(out + pos, out_sz - pos, "%s%s",
                                    t->n_atoms > 1 ? "c." : "", t->atoms[a].varname);
        else
            pos += (size_t)snprintf(out + pos, out_sz - pos, "%ld%s.%s",
                                    level_for[a], mark ? mark : "", t->atoms[a].varname);
    }
    out[out_sz - 1] = 0;
}

/* Turn one term into columns.  A term that is a single continuous
 * variable adds no column: its index is the variable's own. */
static int materialize_term(Frame *f, Term *t, const char *sample,
                            int **out_indices, int *n_added, const char **err)
{
    static char buf[160];
    *out_indices = NULL; *n_added = 0;

    for(int a = 0; a < t->n_atoms; a++){
        int vi = var_find(f, t->atoms[a].varname);
        if(vi < 0){
            snprintf(buf, sizeof buf, "variable %s not found", t->atoms[a].varname);
            *err = buf; return -1;
        }
        if(f->vars[vi].type != VT_NUM){
            snprintf(buf, sizeof buf,
                "%s is a string variable (use encode to make it numeric, then i.%s)",
                t->atoms[a].varname, t->atoms[a].varname);
            *err = buf; return -1;
        }
        t->atoms[a].var_idx = vi;
    }

    if(t->n_atoms == 1 && t->atoms[0].kind == 'C'){
        int *idx = malloc(sizeof(int));
        idx[0] = t->atoms[0].var_idx;
        *out_indices = idx; *n_added = 1;
        return 0;
    }

    /* levels of every atom: a factor's sample levels, a fixed level's
     * single value, nothing for a continuous variable */
    double *levels[MAX_ATOMS_PER_TERM] = {0};
    int n_levels[MAX_ATOMS_PER_TERM] = {0};
    int base_idx[MAX_ATOMS_PER_TERM];
    bool any_I = false;
    long cells = 1;
    for(int a = 0; a < t->n_atoms; a++){
        base_idx[a] = -1;
        if(t->atoms[a].kind == 'I'){
            any_I = true;
            if(discover_levels(f, &t->atoms[a], sample, &levels[a], &n_levels[a], &base_idx[a], err) < 0){
                for(int k = 0; k < a; k++) free(levels[k]);
                return -1;
            }
        } else if(t->atoms[a].kind == 'L'){
            levels[a] = malloc(sizeof(double));
            levels[a][0] = (double)t->atoms[a].level;
            n_levels[a] = 1;
        } else {
            n_levels[a] = 1;
        }
        cells *= n_levels[a];
        if(cells > 20000){
            *err = "factor expansion too large (more than 20000 columns)";
            for(int k = 0; k <= a; k++) free(levels[k]);
            return -1;
        }
    }

    int *idx = malloc((size_t)(cells > 0 ? cells : 1) * sizeof(int));
    int emitted = 0;
    int cur[MAX_ATOMS_PER_TERM] = {0};
    int rc = 0;

    for(long cell = 0; cell < cells; cell++){
        /* decode: the last atom varies fastest */
        long rest = cell;
        for(int a = t->n_atoms - 1; a >= 0; a--){
            cur[a] = (int)(rest % n_levels[a]);
            rest /= n_levels[a];
        }
        long level_for[MAX_ATOMS_PER_TERM] = {0};
        unsigned at_base = 0;
        for(int a = 0; a < t->n_atoms; a++){
            if(t->atoms[a].kind == 'C') continue;
            level_for[a] = (long)levels[a][cur[a]];
            if(t->atoms[a].kind == 'I' && cur[a] == base_idx[a]) at_base |= 1u << a;
        }

        /* left out when some of its base-level atoms can be removed and
         * what remains is a term of the model */
        bool drop = false;
        unsigned all = (1u << t->n_atoms) - 1;
        for(unsigned S = at_base; S && !drop; S = (S - 1) & at_base){
            char sig[400]; term_sig(t, all & ~S, sig, sizeof sig);
            if(plan_has(sig)) drop = true;
        }
        char nm[160];
        make_cell_name(t, level_for, NULL, nm, sizeof nm);
        if(drop){
            bases_add(nm);
            if(t->n_atoms == 1){
                char nb[160];
                make_cell_name(t, level_for, "b", nb, sizeof nb);
                bases_add(nb);
            }
            continue;
        }

        /* a cell nobody in the sample is in adds nothing */
        if(any_I){
            bool seen = false;
            for(size_t r = 0; r < f->nobs && !seen; r++){
                if(sample && !sample[r]) continue;
                bool in = true;
                for(int a = 0; a < t->n_atoms && in; a++){
                    double xv = f->vars[t->atoms[a].var_idx].num[r];
                    if(sv_is_miss(xv)) in = false;
                    else if(t->atoms[a].kind != 'C' && (long)xv != level_for[a]) in = false;
                }
                if(in) seen = true;
            }
            if(!seen) continue;
        }

        nm[32] = 0;      /* names are 32 characters; see KNOWN_BUGS */
        int col = append_temp_column(f, nm);
        idx[emitted++] = col;
        Variable *cv = &f->vars[col];
        for(size_t r = 0; r < f->nobs; r++){
            double val = 1.0;
            bool any_miss = false;
            for(int a = 0; a < t->n_atoms; a++){
                double xv = f->vars[t->atoms[a].var_idx].num[r];
                if(sv_is_miss(xv)){ any_miss = true; break; }
                if(t->atoms[a].kind == 'C') val *= xv;
                else if((long)xv != level_for[a] || xv != floor(xv)) val = 0;
            }
            cv->num[r] = any_miss ? SV_MISS : val;
        }
    }

    for(int a = 0; a < t->n_atoms; a++) free(levels[a]);
    if(rc < 0){
        factor_drop_temps(f, emitted);
        free(idx);
        return -1;
    }
    *out_indices = idx;
    *n_added = emitted;
    return 0;
}

/* ---- public API ------------------------------------------------------- */

int factor_expand_token(Frame *f, const char *token, const char *sample,
                        int **out_indices, int *n_temps, const char **err)
{
    *err = NULL;
    *out_indices = NULL;
    *n_temps = 0;

    int initial_nvar = f->nvar;

    Term terms[MAX_TERMS];
    int n_terms = 0;
    if(parse_token(token, terms, &n_terms, err) < 0) return -1;

    int *all_indices = NULL; int total = 0;
    for(int t = 0; t < n_terms; t++){
        /* a term the varlist has already produced is not produced again */
        char sig[400]; term_sig(&terms[t], ~0u, sig, sizeof sig);
        bool done = false;
        if(!(terms[t].n_atoms == 1 && terms[t].atoms[0].kind == 'C'))
            for(int k = 0; k < g_ndone; k++) if(!strcmp(g_done[k], sig)) done = true;
        if(done) continue;
        if(g_ndone == g_done_cap){
            g_done_cap = g_done_cap ? g_done_cap*2 : 32;
            g_done = realloc(g_done, (size_t)g_done_cap * sizeof *g_done);
        }
        snprintf(g_done[g_ndone++], sizeof g_done[0], "%s", sig);

        int *part = NULL; int n_part = 0;
        if(materialize_term(f, &terms[t], sample, &part, &n_part, err) < 0){
            free(all_indices); free(part);
            factor_drop_temps(f, f->nvar - initial_nvar);
            return -1;
        }
        if(n_part > 0){
            all_indices = realloc(all_indices, (size_t)(total + n_part) * sizeof(int));
            for(int k = 0; k < n_part; k++) all_indices[total + k] = part[k];
            total += n_part;
        }
        free(part);
    }

    *out_indices = all_indices;
    *n_temps = f->nvar - initial_nvar;
    return total;
}

void factor_drop_temps(Frame *f, int n_temps)
{
    if(n_temps <= 0) return;
    for(int j = 0; j < n_temps; j++){
        int idx = f->nvar - 1 - j;
        if(idx < 0) break;
        Variable *v = &f->vars[idx];
        if(v->type == VT_NUM){
            free(v->num);
        } else if(v->str){
            for(size_t r = 0; r < f->nobs; r++) free(v->str[r]);
            free(v->str);
        }
        memset(v, 0, sizeof *v);
    }
    f->nvar -= n_temps;
}

/* Which of several collinear columns are left out.
 *
 * mode 0, list order: the columns are taken in the order of the list
 * (the priority column, the constant, first) and one that can be written
 * in terms of those already taken goes.  So the later variable of a
 * collinear set is the one left out.  This is what xtreg, areg,
 * ivregress, logit, probit and poisson do in Stata.
 *
 * mode 1, regress: the columns are taken largest first.  The matrix of
 * cross products is formed in deviations from the priority column (from
 * the means, when that column is the constant), and at every step the
 * column with the most left on the diagonal is swept in; a column with
 * less than 1e-9 of its own sum of squares left is never swept and is
 * the one left out.  With `value', `capital' and their sum in the model
 * the sum goes in first, and then what is left of `value' is exactly
 * minus what is left of `capital': the two diagonals are the same
 * number in exact arithmetic and differ in the last digits in floating
 * point, and that difference decides.  Stata's regress leaves out the
 * same variable whatever the order of the list, which is how one can
 * tell.  To land on the same side the sums below are plain left-to-right
 * double sums, with no fused multiply-add: that arithmetic gives
 * Stata's answer in 59 of the 61 unweighted models compared and in the
 * 4 weighted ones (tools/compare; the two misses are one decision,
 * value, capital and value - capital, where Stata's sums fall the other
 * way).
 *
 * need: the caller's count of columns that must go (from the rank), or
 * -1.  If fewer are found, those with the least left go as well.
 * Returns the number of columns flagged in omitted[]. */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
static int collinear_sweep(const double *X, const double *w, long N, int K, int prio, int need, int *omitted)
{
    int m = 0, n_om = 0;
    int *idx = malloc((size_t)(K > 0 ? K : 1) * sizeof(int));
    for(int j = 0; j < K; j++) if(j != prio) idx[m++] = j;
    if(m == 0){ free(idx); return 0; }
    double *Z = malloc((size_t)N * (size_t)m * sizeof(double));
    double *A = malloc((size_t)m * (size_t)m * sizeof(double));
    double *B = malloc((size_t)m * (size_t)m * sizeof(double));
    double *own = malloc((size_t)m * sizeof(double));
    double *ratio = malloc((size_t)m * sizeof(double));
    int *state = calloc((size_t)m, sizeof(int));      /* 1 = swept in */
    int *seq = malloc((size_t)m * sizeof(int));
    int nseq = 0;
    const double *c = prio >= 0 ? X + (size_t)prio * N : NULL;
    double cc = 0;
    if(c) for(long i = 0; i < N; i++){ double t = c[i] * c[i]; cc = cc + t; }
    /* weights (run 7): X is then the design as it stands, not multiplied
     * by sqrt(w).  The means are the weighted means, the cross products
     * sum w * dev * dev, and aweights have already been scaled to add up
     * to N (design_build), which is the scale Stata works on. */
    double W = 0;
    if(w) for(long i = 0; i < N; i++) W = W + w[i];
    for(int a = 0; a < m; a++){
        const double *x = X + (size_t)idx[a] * N;
        double *z = Z + (size_t)a * N;
        if(w){
            if(c && W > 0){
                double s = 0;
                for(long i = 0; i < N; i++){ double t = w[i] * x[i]; s = s + t; }
                double mean = s / W;
                for(long i = 0; i < N; i++) z[i] = x[i] - mean;
            } else memcpy(z, x, (size_t)N * sizeof(double));
        } else if(c && cc > 0){
            double s = 0;
            for(long i = 0; i < N; i++){ double t = c[i] * x[i]; s = s + t; }
            double coef = s / cc;
            for(long i = 0; i < N; i++){ double t = coef * c[i]; z[i] = x[i] - t; }
        } else memcpy(z, x, (size_t)N * sizeof(double));
    }
    for(int a = 0; a < m; a++)
        for(int b = a; b < m; b++){
            const double *za = Z + (size_t)a * N, *zb = Z + (size_t)b * N;
            double s = 0;
            if(w) for(long i = 0; i < N; i++){ double t = w[i] * za[i]; t = t * zb[i]; s = s + t; }
            else  for(long i = 0; i < N; i++){ double t = za[i] * zb[i]; s = s + t; }
            A[(size_t)a * m + b] = A[(size_t)b * m + a] = s;
        }
    for(int a = 0; a < m; a++){ own[a] = A[(size_t)a * m + a]; ratio[a] = 0; }
    for(;;){
        int best = -1; double bs = 0;
        for(int a = 0; a < m; a++){
            if(state[a]) continue;
            double d = A[(size_t)a * m + a];
            if(!(d > 1e-9 * own[a])) continue;
            if(best < 0 || d > bs){ best = a; bs = d; }
        }
        if(best < 0) break;
        double p = A[(size_t)best * m + best];
        ratio[best] = p / own[best];
        for(int i = 0; i < m; i++)
            for(int j = 0; j < m; j++){
                double v;
                if(i == best && j == best) v = -1.0 / p;
                else if(i == best || j == best) v = A[(size_t)i * m + j] / p;
                else {
                    double t = A[(size_t)i * m + best] * A[(size_t)best * m + j];
                    t = t / p;
                    v = A[(size_t)i * m + j] - t;
                }
                B[(size_t)i * m + j] = v;
            }
        memcpy(A, B, (size_t)m * (size_t)m * sizeof(double));
        state[best] = 1; seq[nseq++] = best;
    }
    for(int a = 0; a < m; a++) if(!state[a]){ omitted[idx[a]] = 1; n_om++; }
    /* the rank says more must go: of those swept in, the ones that had
     * the least left when their turn came, the later-swept first */
    while(need > n_om){
        int worst = -1;
        for(int q = nseq - 1; q >= 0; q--){
            int a = seq[q];
            if(!state[a]) continue;
            if(worst < 0 || ratio[a] < ratio[worst]) worst = a;
        }
        if(worst < 0) break;
        state[worst] = 0; omitted[idx[worst]] = 1; n_om++;
    }
    free(idx); free(Z); free(A); free(B); free(own); free(ratio); free(state); free(seq);
    return n_om;
}
#if defined(__clang__)
#pragma STDC FP_CONTRACT DEFAULT
#endif

int tea_collinear_omit_w(const double *X, const double *w, long N, int K, int prio,
                         int need, int *omitted)
{
    for(int j = 0; j < K; j++) omitted[j] = 0;
    if(K <= 0 || N <= 0) return 0;
    if(prio < 0 || prio >= K) prio = -1;
    return collinear_sweep(X, w, N, K, prio, need, omitted);
}

int tea_collinear_omit(const double *X, long N, int K, int prio, int need,
                       int mode, int *omitted)
{
    for(int j = 0; j < K; j++) omitted[j] = 0;
    if(K <= 0 || N <= 0) return 0;
    if(prio < 0 || prio >= K) prio = -1;
    if(mode == 1) return collinear_sweep(X, NULL, N, K, prio, need, omitted);
    double *Q = malloc((size_t)N * (size_t)K * sizeof(double));
    double *own = malloc((size_t)K * sizeof(double));
    double *left = malloc((size_t)K * sizeof(double));
    int *order = malloc((size_t)K * sizeof(int));
    int *kept = malloc((size_t)K * sizeof(int));
    int nk = 0, no = 0, n_om = 0;

    double maxown = 0;
    for(int j = 0; j < K; j++){
        const double *x = X + (size_t)j * N; double s = 0;
        for(long i = 0; i < N; i++) s += x[i]*x[i];
        own[j] = s; if(s > maxown) maxown = s;
    }
    if(prio >= 0) order[no++] = prio;
    for(int j = 0; j < K; j++) if(j != prio) order[no++] = j;
    for(int oi = 0; oi < K; oi++){
        int j = order[oi];
        double *q = Q + (size_t)j * N;
        memcpy(q, X + (size_t)j * N, (size_t)N * sizeof(double));
        if(own[j] <= 0){ omitted[j] = 1; n_om++; left[j] = 0; continue; }
        for(int pass = 0; pass < 2; pass++)
            for(int kk = 0; kk < nk; kk++){
                const double *qk = Q + (size_t)kept[kk] * N;
                double dot = 0;
                for(long i = 0; i < N; i++) dot += q[i]*qk[i];
                for(long i = 0; i < N; i++) q[i] -= dot*qk[i];
            }
        double nn = 0;
        for(long i = 0; i < N; i++) nn += q[i]*q[i];
        left[j] = nn;
        if(nn <= 1e-18 * own[j]){ omitted[j] = 1; n_om++; continue; }
        double inv = 1.0 / sqrt(nn);
        for(long i = 0; i < N; i++) q[i] *= inv;
        kept[nk++] = j;
    }
    /* the caller's rank says more must go: the columns with the least
     * left in them, the later in the sequence first among equals */
    while(need > n_om){
        int worst = -1; double wscore = 0;
        for(int oi = K - 1; oi >= 0; oi--){
            int j = order[oi];
            if(omitted[j] || j == prio) continue;
            double den = own[j] > 1e-20 * maxown ? own[j] : 1e-20 * maxown;
            double sc = left[j] / den;
            if(worst < 0 || sc < wscore){ worst = j; wscore = sc; }
        }
        if(worst < 0) break;
        omitted[worst] = 1; n_om++;
    }
    free(Q); free(own); free(left); free(order); free(kept);
    return n_om;
}
