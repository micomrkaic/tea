/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * table: tables of frequencies and of summary statistics, in the
 * syntax Stata has had since its release 17.  v1.6.117: the one-way
 * and two-way forms.
 *
 *   table rowvar [colvar] [if] [in] [, statistic(stat [varlist])...
 *                                      nformat(%fmt [stat...]) nototals missing]
 *   table (rowvar) (colvar) ...       the same, in Stata's parentheses
 *   table () (colvar) ...             columns only
 *
 * Without statistic() the cells are frequencies.  The statistics:
 *   frequency percent
 *   mean sd variance semean cv median min max range total (sum) count
 *   p1 .. p99  q1 q2 q3  iqr
 * frequency is the number of observations of the cell; percent is that
 * over all the observations of the table; the others are of the
 * variables named, over the cell's observations in which the variable
 * is there.
 *
 * Not built, each refused with a message: more than one variable to a
 * dimension, a third dimension, the names result/var/statistic in the
 * dimensions, command(), weights, and the collect system (Stata leaves
 * a collection; tea leaves the table on the screen).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include "cmd.h"
#include "dataset.h"
#include "value.h"
#include "interp.h"
#include "expr.h"

int do_table(Cmd *c);

static void tea_err(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
}

enum { ST_FREQ, ST_PCT, ST_MEAN, ST_SD, ST_VAR, ST_SEMEAN, ST_CV, ST_MEDIAN, ST_MIN, ST_MAX, ST_RANGE,
       ST_TOTAL, ST_COUNT, ST_PCTL, ST_IQR };
typedef struct { int kind; double p; int var; char label[80]; char fmt[24]; } Stat;

static int cmp_d(const void *a, const void *b){ double x = *(const double*)a, y = *(const double*)b; return (x > y) - (x < y); }
static int cmp_s(const void *a, const void *b){ return strcmp(*(char *const *)a, *(char *const *)b); }

/* the p-th percentile as summarize, detail has it: with P = n p/100, the
 * mean of the two around a whole P, else the next one up */
static double pctl(const double *x, long n, double p)
{
    if(n < 1) return NAN;
    double P = (double)n*p/100.0, fl = floor(P);
    long i = (long)fl;
    if(i >= n) return x[n-1];
    if(P == fl) return i == 0 ? x[0] : 0.5*(x[i-1] + x[i]);
    return x[i];
}
/* the statistic over the n values in x (which it sorts) */
static double stat_of(const Stat *s, double *x, long n)
{
    if(s->kind == ST_COUNT) return (double)n;
    if(n < 1) return NAN;
    double sum = 0, mn = x[0], mx = x[0];
    for(long i = 0; i < n; i++){ sum += x[i]; if(x[i] < mn) mn = x[i]; if(x[i] > mx) mx = x[i]; }
    double m = sum/n, ss = 0;
    for(long i = 0; i < n; i++) ss += (x[i] - m)*(x[i] - m);
    double var = n > 1 ? ss/(n - 1) : NAN;
    switch(s->kind){
    case ST_MEAN: return m;
    case ST_SD: return sqrt(var);
    case ST_VAR: return var;
    case ST_SEMEAN: return sqrt(var/n);
    case ST_CV: return sqrt(var)/m;
    case ST_MIN: return mn;
    case ST_MAX: return mx;
    case ST_RANGE: return mx - mn;
    case ST_TOTAL: return sum;
    default: break;
    }
    qsort(x, (size_t)n, sizeof(double), cmp_d);
    if(s->kind == ST_MEDIAN) return pctl(x, n, 50);
    if(s->kind == ST_PCTL) return pctl(x, n, s->p);
    if(s->kind == ST_IQR) return pctl(x, n, 75) - pctl(x, n, 25);
    return NAN;
}

/* One dimension: a variable and its levels.  A level is a number or a
 * string; lev[i] is the level of row i of the data, -1 where the
 * variable is missing (and missing was not asked for). */
typedef struct { int var; int n; char (*lab)[80]; int *lev; int isstr; } Dim;
static void dim_free(Dim *d){ free(d->lab); free(d->lev); }
static int dim_build(Cmd *c, Dim *d, const char *name, const char *use, int incl_missing)
{
    Frame *f = c->f; size_t N = f->nobs;
    memset(d, 0, sizeof *d);
    d->var = var_find(f, name);
    if(d->var < 0){ tea_err("table: variable %s not found\n", name); return 111; }
    Variable *v = &f->vars[d->var];
    d->lev = malloc((N ? N : 1)*sizeof(int));
    d->isstr = v->type != VT_NUM;
    long m = 0;
    if(!d->isstr){
        double *u = malloc((N ? N : 1)*sizeof(double)); int anymiss = 0;
        for(size_t i = 0; i < N; i++) if(use[i]){ if(sv_is_miss(v->num[i])) anymiss = 1; else u[m++] = v->num[i]; }
        qsort(u, (size_t)m, sizeof(double), cmp_d);
        long k = 0;
        for(long i = 0; i < m; i++) if(i == 0 || u[i] != u[i-1]) u[k++] = u[i];
        d->n = (int)k + (incl_missing && anymiss ? 1 : 0);
        d->lab = calloc((size_t)(d->n > 0 ? d->n : 1), 80);
        for(long i = 0; i < k; i++){
            const char *vl = v->vallab[0] ? vlabel_lookup(c->ws, v->vallab, u[i]) : NULL;
            if(vl) snprintf(d->lab[i], 80, "%.79s", vl); else snprintf(d->lab[i], 80, "%.10g", u[i]);
        }
        if(incl_missing && anymiss) snprintf(d->lab[k], 80, ".");
        for(size_t i = 0; i < N; i++){
            d->lev[i] = -1;
            if(!use[i]) continue;
            if(sv_is_miss(v->num[i])){ if(incl_missing) d->lev[i] = (int)k; continue; }
            long lo = 0, hi = k - 1;
            while(lo < hi){ long mid = (lo + hi)/2; if(u[mid] < v->num[i]) lo = mid + 1; else hi = mid; }
            d->lev[i] = (int)lo;
        }
        free(u);
    } else {
        char **u = malloc((N ? N : 1)*sizeof(char *));
        for(size_t i = 0; i < N; i++) if(use[i] && (incl_missing || (v->str[i] && v->str[i][0]))) u[m++] = v->str[i] ? v->str[i] : (char *)"";
        qsort(u, (size_t)m, sizeof(char *), cmp_s);
        long k = 0;
        for(long i = 0; i < m; i++) if(i == 0 || strcmp(u[i], u[k-1])) u[k++] = u[i];
        d->n = (int)k;
        d->lab = calloc((size_t)(d->n > 0 ? d->n : 1), 80);
        for(long i = 0; i < k; i++) snprintf(d->lab[i], 80, "%.79s", u[i]);
        for(size_t i = 0; i < N; i++){
            d->lev[i] = -1;
            if(!use[i]) continue;
            const char *sv = v->str[i] ? v->str[i] : "";
            if(!sv[0] && !incl_missing) continue;
            for(long j = 0; j < k; j++) if(!strcmp(u[j], sv)){ d->lev[i] = (int)j; break; }
        }
        free(u);
    }
    if(d->n < 1){ tea_err("table: %s has no values in the sample\n", name); return 2000; }
    if(d->n > 2000){ tea_err("table: %s has %d levels; too many for a table\n", name, d->n); return 134; }
    return 0;
}

/* the specification of the dimensions: names, or names in parentheses */
static int parse_dims(const char *spec, char names[3][64], int *present, int *nd)
{
    const char *p = spec; *nd = 0;
    while(*p){
        while(isspace((unsigned char)*p)) p++;
        if(!*p) break;
        if(*nd >= 3){ tea_err("table: at most a row and a column dimension are built (and Stata has three)\n"); return 198; }
        char buf[256] = "";
        if(*p == '('){
            const char *q = strchr(p, ')');
            if(!q){ tea_err("table: a parenthesis is not closed\n"); return 198; }
            snprintf(buf, sizeof buf, "%.*s", (int)(q - p - 1), p + 1);
            p = q + 1;
        } else {
            const char *q = p;
            while(*q && !isspace((unsigned char)*q) && *q != '(') q++;
            snprintf(buf, sizeof buf, "%.*s", (int)(q - p), p);
            p = q;
        }
        char a[64] = "", b[64] = "";
        int k = sscanf(buf, "%63s %63s", a, b);
        if(k >= 2){ tea_err("table: (%s): more than one variable to a dimension is not built in tea\n", buf); return 198; }
        if(!strcmp(a, "result") || !strcmp(a, "var") || !strcmp(a, "statistic") || !strcmp(a, "command") || !strcmp(a, "colname") || !strcmp(a, "statcmd")){
            tea_err("table: %s in a dimension is not built in tea (the statistics are laid out by tea)\n", a); return 198; }
        present[*nd] = k >= 1;
        snprintf(names[*nd], 64, "%s", a);
        (*nd)++;
    }
    return 0;
}

static void fmt_num(char *out, size_t n, const char *fmt, double v)
{
    if(isnan(v)){ snprintf(out, n, "."); return; }
    int isint = 0;
    for(const char *q = fmt; *q; q++) if(*q == 'd') isint = 1;
    if(isint) snprintf(out, n, "%ld", (long)llround(v));
    else {
        /* %9.0g: seven significant digits, as Stata's general format */
        if(!strcmp(fmt, "%9.0g")) snprintf(out, n, "%.7g", v);
        else snprintf(out, n, fmt, v);
    }
    char *s = out; while(*s == ' ') s++;
    if(s != out) memmove(out, s, strlen(s) + 1);
}

int do_table(Cmd *c)
{
    Frame *f = c->f; size_t N = f->nobs;
    if(c->wexp[0]){ tea_err("table: weights are not built in tea\n"); return 198; }
    char names[3][64]; int present[3] = {0,0,0}, nd = 0;
    int rc = parse_dims(c->varlist, names, present, &nd);
    if(rc) return rc;
    if(nd == 3 && present[2]){ tea_err("table: a third dimension is not built in tea\n"); return 198; }
    int hasrow = nd >= 1 && present[0], hascol = nd >= 2 && present[1];
    if(!hasrow && !hascol){ tea_err("table: a row or a column variable is needed\n"); return 198; }
    /* ---- options: statistic() as often as given, nformat(), nototals, missing ---- */
    Stat st[64]; int ns = 0;
    char nfmt[24] = ""; char nfmt_for[200] = "";
    int nototals = 0, incl_missing = 0;
    {
        const char *p = c->options;
        while(*p){
            while(isspace((unsigned char)*p) || *p == ',') p++;
            if(!*p) break;
            const char *w = p;
            while(*p && !isspace((unsigned char)*p) && *p != '(') p++;
            char name[40]; snprintf(name, sizeof name, "%.*s", (int)(p - w > 39 ? 39 : p - w), w);
            char arg[400] = "";
            if(*p == '('){
                int depth = 1; const char *a = ++p;
                while(*p && depth){ if(*p == '(') depth++; else if(*p == ')') depth--; if(depth) p++; }
                snprintf(arg, sizeof arg, "%.*s", (int)(p - a > 399 ? 399 : p - a), a);
                if(*p == ')') p++;
            }
            size_t ln = strlen(name);
            if(ln >= 4 && !strncmp(name, "statistic", ln)){
                char sn[40] = ""; int off = 0;
                if(sscanf(arg, "%39s%n", sn, &off) < 1){ tea_err("table: statistic(): a statistic is needed\n"); return 198; }
                Stat proto; memset(&proto, 0, sizeof proto); proto.var = -1; snprintf(proto.fmt, sizeof proto.fmt, "%%9.0g");
                int needvar = 1;
                if(!strcmp(sn, "frequency") || !strcmp(sn, "freq")){ proto.kind = ST_FREQ; needvar = 0; snprintf(proto.fmt, sizeof proto.fmt, "%%d"); }
                else if(!strcmp(sn, "percent")){ proto.kind = ST_PCT; needvar = 0; snprintf(proto.fmt, sizeof proto.fmt, "%%.2f"); }
                else if(!strcmp(sn, "mean")) proto.kind = ST_MEAN;
                else if(!strcmp(sn, "sd")) proto.kind = ST_SD;
                else if(!strcmp(sn, "variance") || !strcmp(sn, "var")) proto.kind = ST_VAR;
                else if(!strcmp(sn, "semean")) proto.kind = ST_SEMEAN;
                else if(!strcmp(sn, "cv")) proto.kind = ST_CV;
                else if(!strcmp(sn, "median")) proto.kind = ST_MEDIAN;
                else if(!strcmp(sn, "min")) proto.kind = ST_MIN;
                else if(!strcmp(sn, "max")) proto.kind = ST_MAX;
                else if(!strcmp(sn, "range")) proto.kind = ST_RANGE;
                else if(!strcmp(sn, "total") || !strcmp(sn, "sum")) proto.kind = ST_TOTAL;
                else if(!strcmp(sn, "count") || !strcmp(sn, "n")){ proto.kind = ST_COUNT; snprintf(proto.fmt, sizeof proto.fmt, "%%d"); }
                else if(!strcmp(sn, "iqr")) proto.kind = ST_IQR;
                else if(!strcmp(sn, "q1")){ proto.kind = ST_PCTL; proto.p = 25; }
                else if(!strcmp(sn, "q2")){ proto.kind = ST_PCTL; proto.p = 50; }
                else if(!strcmp(sn, "q3")){ proto.kind = ST_PCTL; proto.p = 75; }
                else if(sn[0] == 'p' && isdigit((unsigned char)sn[1]) && atoi(sn + 1) >= 1 && atoi(sn + 1) <= 99 && strlen(sn) <= 3){
                    proto.kind = ST_PCTL; proto.p = atoi(sn + 1); }
                else { tea_err("table: statistic(%s): not a statistic tea has (frequency percent mean sd variance semean cv median min max range total count p1-p99 q1 q2 q3 iqr)\n", sn); return 198; }
                if(!needvar){
                    char rest[40] = "";
                    if(sscanf(arg + off, "%39s", rest) == 1){ tea_err("table: statistic(%s) takes no variables\n", sn); return 198; }
                    if(ns >= 64){ tea_err("table: too many statistics\n"); return 198; }
                    st[ns] = proto; snprintf(st[ns].label, 80, "%s", proto.kind == ST_FREQ ? "Frequency" : "Percent"); ns++;
                } else {
                    char vl[400]; snprintf(vl, sizeof vl, "%s", arg + off);
                    int any = 0;
                    for(char *t = strtok(vl, " \t"); t; t = strtok(NULL, " \t")){
                        int vi = var_find(f, t);
                        if(vi < 0){ tea_err("table: statistic(%s %s): variable %s not found\n", sn, t, t); return 111; }
                        if(f->vars[vi].type != VT_NUM){ tea_err("table: statistic(%s %s): %s is a string variable\n", sn, t, t); return 109; }
                        if(ns >= 64){ tea_err("table: too many statistics\n"); return 198; }
                        st[ns] = proto; st[ns].var = vi; snprintf(st[ns].label, 80, "%s(%s)", sn, t); ns++; any = 1;
                    }
                    if(!any){ tea_err("table: statistic(%s): a variable is needed\n", sn); return 198; }
                }
            } else if(ln >= 2 && !strncmp(name, "nformat", ln)){
                char fm[24] = ""; int off = 0;
                if(sscanf(arg, "%23s%n", fm, &off) < 1 || fm[0] != '%'){ tea_err("table: nformat(): a numeric format is needed, as %%9.2f\n"); return 198; }
                size_t L = strlen(fm);
                if(L < 2 || !strchr("fge", fm[L-1]) || strchr(fm, 'c')){ tea_err("table: nformat(%s): a format ending in f, g or e (the comma formats are not built)\n", fm); return 198; }
                snprintf(nfmt, sizeof nfmt, "%s", fm); snprintf(nfmt_for, sizeof nfmt_for, " %s ", arg + off);
            } else if(!strcmp(name, "nototals") || !strcmp(name, "nototal")) nototals = 1;
            else if(!strcmp(name, "missing")) incl_missing = 1;
            else { tea_err("table: option %s is not built in tea (it has statistic(), nformat(), nototals, missing)\n", name); return 198; }
        }
    }
    if(ns == 0){ memset(&st[0], 0, sizeof st[0]); st[0].kind = ST_FREQ; st[0].var = -1; snprintf(st[0].label, 80, "Frequency"); snprintf(st[0].fmt, 24, "%%d"); ns = 1; }
    if(nfmt[0]){
        int targeted = 0;
        for(const char *q = nfmt_for; *q; q++) if(!isspace((unsigned char)*q)) targeted = 1;
        for(int k = 0; k < ns; k++){
            if(st[k].kind == ST_FREQ || st[k].kind == ST_COUNT) { if(!targeted) continue; }
            char key[48]; snprintf(key, sizeof key, "%s", st[k].label);
            char *par = strchr(key, '('); if(par) *par = 0;
            for(char *q = key; *q; q++) *q = (char)tolower((unsigned char)*q);
            char pat[52]; snprintf(pat, sizeof pat, " %s ", key);
            if(!targeted || strstr(nfmt_for, pat)) snprintf(st[k].fmt, sizeof st[k].fmt, "%s", nfmt);
        }
    }
    /* ---- the sample ---- */
    char *use = calloc(N ? N : 1, 1);
    {
        Node *ifn = NULL;
        if(c->ifexp[0]){
            const char *perr = NULL;
            ifn = expr_parse(c->ifexp, f, &perr);
            if(!ifn){ tea_err("table: bad if: %s\n", perr ? perr : ""); free(use); return 198; }
        }
        EvalCtx ec = {0}; ec.f = f;
        for(size_t i = 0; i < N; i++){
            if(c->in_lo > 0 && (long)i + 1 < c->in_lo) continue;
            if(c->in_hi > 0 && (long)i + 1 > c->in_hi) continue;
            if(ifn){ ec.i = i; ec.n = (long)i + 1; ec.N = (long)N; if(!expr_eval_bool(ifn, &ec)) continue; }
            use[i] = 1;
        }
        node_free(ifn);
        tsidx_free(ec.tsidx); accs_free(&ec.accs);
    }
    Dim R, C; memset(&R, 0, sizeof R); memset(&C, 0, sizeof C);
    if(hasrow) rc = dim_build(c, &R, names[0], use, incl_missing);
    if(!rc && hascol) rc = dim_build(c, &C, names[1], use, incl_missing);
    if(rc){ dim_free(&R); dim_free(&C); free(use); return rc; }
    int nr = hasrow ? R.n : 1, nc = hascol ? C.n : 1;
    int NR = nr + 1, NC = nc + 1;              /* the last of each is the total */
    /* a row of the data is in the table where its row and column variables are there */
    long ntot = 0;
    for(size_t i = 0; i < N; i++){
        if(use[i] && ((hasrow && R.lev[i] < 0) || (hascol && C.lev[i] < 0))) use[i] = 0;
        if(use[i]) ntot++;
    }
    if(ntot < 1){ tea_err("table: no observations\n"); dim_free(&R); dim_free(&C); free(use); return 2000; }
    /* ---- the cells: cell[(r*NC + cc)*ns + k] ---- */
    double *cell = malloc((size_t)NR*NC*ns*sizeof(double));
    long *freq = calloc((size_t)NR*NC, sizeof(long));
    for(size_t i = 0; i < N; i++){
        if(!use[i]) continue;
        int r = hasrow ? R.lev[i] : 0, cc = hascol ? C.lev[i] : 0;
        freq[(size_t)r*NC + cc]++; freq[(size_t)r*NC + nc]++; freq[(size_t)nr*NC + cc]++; freq[(size_t)nr*NC + nc]++;
    }
    double *buf = malloc((ntot > 0 ? (size_t)ntot : 1)*sizeof(double));
    for(int r = 0; r < NR; r++) for(int cc = 0; cc < NC; cc++) for(int k = 0; k < ns; k++){
        double *out = &cell[((size_t)r*NC + cc)*ns + k];
        long fr = freq[(size_t)r*NC + cc];
        if(st[k].kind == ST_FREQ){ *out = (double)fr; continue; }
        if(st[k].kind == ST_PCT){ *out = 100.0*fr/(double)ntot; continue; }
        long m = 0; const double *x = f->vars[st[k].var].num;
        for(size_t i = 0; i < N; i++){
            if(!use[i] || sv_is_miss(x[i])) continue;
            if(r < nr && (hasrow ? R.lev[i] : 0) != r) continue;
            if(cc < nc && (hascol ? C.lev[i] : 0) != cc) continue;
            buf[m++] = x[i];
        }
        *out = stat_of(&st[k], buf, m);
    }
    free(buf);
    /* ---- the layout ----
     * without a column variable: a row to a level, a column to a statistic;
     * with one and a single statistic: a row to a level, a column to a level;
     * with one and several statistics: under each row level a line to a statistic. */
    if(!c->quiet){
        int showR = nototals ? nr : NR, showC = nototals ? nc : NC;
        if(!hasrow) showR = 1;                 /* only columns: the single row is all the rows */
        int lines_per = (hascol && ns > 1) ? ns : 1;
        int ncols = hascol ? showC : ns;
        /* the cells as text */
        int nlines = showR*lines_per + ((hascol && ns > 1) ? showR : 0);
        char (*stub)[84] = calloc((size_t)nlines + 2, 84);
        char (*txt)[40] = calloc((size_t)(nlines + 2)*(ncols > 0 ? ncols : 1), 40);
        char (*head)[84] = calloc((size_t)ncols + 1, 84);
        int line = 0;
        for(int r = 0; r < showR; r++){
            int rr = hasrow ? (r < nr ? r : nr) : (nototals ? 0 : nr);
            if(!hasrow) rr = nr;               /* totals over the (absent) rows */
            if(!hasrow && nototals) rr = 0;
            const char *rl = !hasrow ? "" : (r < nr ? R.lab[r] : "Total");
            if(hascol && ns > 1){
                if(hasrow){ snprintf(stub[line], 84, "%s", rl); line++; }      /* a heading line, cells empty */
                for(int k = 0; k < ns; k++){
                    snprintf(stub[line], 84, "  %s", st[k].label);
                    for(int cc = 0; cc < showC; cc++)
                        fmt_num(txt[(size_t)line*ncols + cc], 40, st[k].fmt, cell[((size_t)rr*NC + (cc < nc ? cc : nc))*ns + k]);
                    line++;
                }
            } else if(hascol){
                snprintf(stub[line], 84, "%s", rl);
                for(int cc = 0; cc < showC; cc++)
                    fmt_num(txt[(size_t)line*ncols + cc], 40, st[0].fmt, cell[((size_t)rr*NC + (cc < nc ? cc : nc))*ns]);
                line++;
            } else {
                snprintf(stub[line], 84, "%s", rl);
                for(int k = 0; k < ns; k++) fmt_num(txt[(size_t)line*ncols + k], 40, st[k].fmt, cell[((size_t)rr*NC + nc)*ns + k]);
                line++;
            }
        }
        for(int j = 0; j < ncols; j++){
            if(hascol) snprintf(head[j], 84, "%s", j < nc ? C.lab[j] : "Total");
            else snprintf(head[j], 84, "%s", st[j].label);
        }
        int w0 = hasrow ? (int)strlen(f->vars[R.var].name) : 0;
        for(int l = 0; l < line; l++) if((int)strlen(stub[l]) > w0) w0 = (int)strlen(stub[l]);
        if(w0 > 40) w0 = 40;
        int *w = malloc((size_t)(ncols > 0 ? ncols : 1)*sizeof(int)); int total_w = w0 + 2;
        for(int j = 0; j < ncols; j++){
            w[j] = (int)strlen(head[j]);
            for(int l = 0; l < line; l++) if((int)strlen(txt[(size_t)l*ncols + j]) > w[j]) w[j] = (int)strlen(txt[(size_t)l*ncols + j]);
            if(w[j] > 32) w[j] = 32;
            total_w += w[j] + 2;
        }
        #define RULE() do { for(int q = 0; q < w0 + 1; q++) putchar('-'); putchar('+'); for(int q = 0; q < total_w - w0 - 2; q++) putchar('-'); putchar('\n'); } while(0)
        printf("\n");
        if(hascol){
            printf("%*s | %s", w0, "", f->vars[C.var].name);
            if(ns == 1 && st[0].kind != ST_FREQ) printf("  (%s)", st[0].label);
            printf("\n");
        }
        printf("%*.*s |", w0, w0, hasrow ? f->vars[R.var].name : "");
        for(int j = 0; j < ncols; j++) printf("  %*.*s", w[j], w[j], head[j]);
        printf("\n");
        RULE();
        for(int l = 0; l < line; l++){
            /* a rule before the total; the heading lines of the nested form are flush left */
            int is_total = hasrow && !nototals && ((lines_per == 1 && l == line - 1) || (lines_per > 1 && l == line - 1 - ns));
            if(is_total) RULE();
            if(stub[l][0] && stub[l][0] != ' ') printf("%*.*s |", w0, w0, stub[l]);
            else printf("%-*.*s |", w0, w0, stub[l]);
            for(int j = 0; j < ncols; j++) printf("  %*.*s", w[j], w[j], txt[(size_t)l*ncols + j]);
            printf("\n");
        }
        RULE();
        #undef RULE
        free(stub); free(txt); free(head); free(w);
    }
    {
        char bb[40];
        snprintf(bb, sizeof bb, "%ld", ntot); mac_set(&c->ip->rret, "r(N)", bb);
        snprintf(bb, sizeof bb, "%d", hasrow ? nr : 0); mac_set(&c->ip->rret, "r(r)", bb);
        snprintf(bb, sizeof bb, "%d", hascol ? nc : 0); mac_set(&c->ip->rret, "r(c)", bb);
    }
    free(cell); free(freq); dim_free(&R); dim_free(&C); free(use);
    return 0;
}
