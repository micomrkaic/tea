#define _GNU_SOURCE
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
#include "cmd.h"
#include "tea_version.h"
#include "interp.h"
#include "value.h"
#include "expr.h"
#include "dta.h"
#include "tsop.h"
#include "plot.h"
#include "graph.h"
#include <gsl/gsl_cdf.h>
#include "sysdata.h"
#include "xlsx.h"
#include "progress.h"
#include "stats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include <dirent.h>
#include <fnmatch.h>
#include <errno.h>
#include <stdarg.h>

/* ============================================================ MODULE
 *
 * commands.c — implementations of most tea commands + the dispatch
 * table that maps command names to functions.
 *
 * Layout (top to bottom):
 *
 *   1. Output infrastructure: g_logfp tee for `log using`, tea_printf
 *      and tea_err that route to both stdout/stderr AND the log file.
 *   2. Small parsing helpers: filename scanning, glob matching,
 *      option-list manipulation.
 *   3. Per-command implementations.  Each looks like:
 *         static int do_NAME(Cmd *c) { ... }
 *      They read c->varlist, c->options, c->ifexp, etc., do their work,
 *      and return a Stata-style return code (0 = success, others = error).
 *   4. The dispatch table at the bottom: an array of {name, fn, needs_data,
 *      help} structs that the interp.c command loop searches.
 *
 * When adding a new command:
 *   - Write the do_NAME function here (or in its own file if it's big,
 *     like ivregress / arima / estout)
 *   - Declare its prototype in cmd.h
 *   - Add it to the dispatch table near the bottom of this file
 *   - Add a regression test in tests/regression/
 *
 * Larger commands have been moved to their own files:
 *   regress.c   — regress, xtreg, hausman, logit, probit, poisson,
 *                 ivregress, predict, margins, test, lincom
 *   arima.c     — arima
 *   estcmd.c    — estimates store/restore/dir/drop/table
 *   estout.c    — estout
 *   factor.c    — factor-variable expansion (used internally by tsop.c)
 *   tsop.c      — TS-op + factor-var-aware varlist expander
 *   mle.c       — Newton-Raphson driver shared by logit/probit/poisson
 *
 * ==================================================================== */

/* ---- output capture: 'log using FILE' tees printf output to FILE -------- */
FILE *g_logfp = NULL;

/* Called from run_stream when a command is about to be executed.
 * In Stata, the log captures both commands (with '. ' prefix) and output. */
void tea_log_command(const char *line){
    if(!g_logfp) return;
    fprintf(g_logfp, ". %s\n", line);
    fflush(g_logfp);
}

/* pager plumbing — defined with the more machinery further down, but
 * consulted by the tee functions here */
static int more_gate(int *count);
static int g_more_count;
static int g_more_quit;

__attribute__((format(__printf__,1,2)))
static int tea_printf(const char *fmt, ...){
    va_list ap;
    /* render once into a buffer; write to stdout and log */
    char small[2048]; char *buf = small; size_t sz = sizeof small;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sz, fmt, ap);
    va_end(ap);
    if(n >= (int)sz){
        sz = (size_t)n + 1; buf = malloc(sz);
        va_start(ap, fmt);
        vsnprintf(buf, sz, fmt, ap);
        va_end(ap);
    }
    if(g_more_quit){
        /* user pressed q at --more--: screen output of this command is
         * done, but the log remains complete */
        if(g_logfp){ fputs(buf, g_logfp); fflush(g_logfp); }
        if(buf != small) free(buf);
        return n;
    }
    fputs(buf, stdout);
    if(g_logfp){ fputs(buf, g_logfp); fflush(g_logfp); }
    for(const char *p = buf; *p; p++)
        if(*p == '\n' && more_gate(&g_more_count)){ g_more_quit = 1; break; }
    if(buf != small) free(buf);
    return n;
}
__attribute__((format(__printf__,2,3)))
static int tea_fprintf(FILE *fp, const char *fmt, ...){
    /* fprintf to non-stdout streams (e.g. stderr) is NOT teed */
    va_list ap;
    if(fp == stdout){
        char buf[4096];
        va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        if(g_more_quit){
            if(g_logfp){ fputs(buf, g_logfp); fflush(g_logfp); }
            return n;
        }
        fputs(buf, stdout);
        if(g_logfp){ fputs(buf, g_logfp); fflush(g_logfp); }
        for(const char *p = buf; *p; p++)
            if(*p == '\n' && more_gate(&g_more_count)){ g_more_quit = 1; break; }
        return n;
    }
    va_start(ap, fmt);
    int n = vfprintf(fp, fmt, ap);
    va_end(ap);
    return n;
}

/* Route every printf/fprintf(stdout,...) in this TU through the tee.
 * Defined AFTER stdio.h so the system prototypes are intact.  The
 * #undef matters: under -D_FORTIFY_SOURCE with optimization, glibc
 * itself defines printf/fprintf as macros, and clang's
 * -Wmacro-redefined (an error under -Werror on Apple clang) rejects a
 * silent redefinition. */
#undef  printf
#undef  fprintf
#define printf  tea_printf
#define fprintf tea_fprintf

/* forward decl: load_csv_into is defined further down; used by import excel */
/* load_csv_into modes */
#define CSV_DELIM        0   /* import delimited: Stata naming (case + strip) */
#define CSV_XL_FIRSTROW  1   /* import excel, firstrow: row 1 = names        */
#define CSV_XL_NOHEADER  2   /* import excel w/o firstrow: A,B,C + row1=data */
/* casemode (CSV_DELIM only) */
#define CSVCASE_LOWER    0
#define CSVCASE_PRESERVE 1
#define CSVCASE_UPPER    2
static int load_csv_into(Frame *f,const char *fn,char delim,int mode,int casemode);
/* import delimited, varnames(nonames) and stringcols(_all): set around
 * the call (v1.6.97) */
static int g_csv_noheader = 0, g_csv_alltext = 0;
static int pst_write(Frame *f, const char *fn);

/* Display width of a UTF-8 string = number of codepoints (continuation
 * bytes 10xxxxxx don't advance the column).  Used to pad table columns
 * correctly for names like "C\u00f4te d'Ivoire"; printf's %*s pads by
 * BYTES, so we widen the field by (bytes - codepoints) to compensate. */
static int u8width(const char *s){
    int w = 0;
    for(const unsigned char *p=(const unsigned char*)s; *p; p++)
        if((*p & 0xC0) != 0x80) w++;
    return w;
}
static int u8pad(const char *s, int want){   /* field width for %*s */
    return want + (int)strlen(s) - u8width(s);
}


/* scan_filename: extract a filename from `*ps` into `out`, handling
 * Stata-style quoted paths.  Advances `*ps` past the filename and any
 * trailing whitespace.  Returns the number of chars consumed; 0 if no
 * filename was found.
 *
 *  - "foo bar.csv"     -> foo bar.csv          (quoted: spaces allowed)
 *  - 'foo bar.csv'     -> foo bar.csv          (single-quoted, Stata supports)
 *  - foo.csv           -> foo.csv              (bare: terminates on space/comma)
 *
 * The quote characters are NOT included in the output. */
static int scan_filename(const char **ps, char *out, size_t outsz){
    const char *s = *ps;
    while(*s == ' ' || *s == '\t') s++;
    if(!*s){ out[0] = 0; return 0; }
    size_t w = 0;
    if(*s == '"' || *s == '\''){
        char q = *s++;
        while(*s && *s != q && w < outsz-1) out[w++] = *s++;
        if(*s == q) s++;
    } else {
        while(*s && *s != ' ' && *s != '\t' && *s != ',' && *s != '\n' && w < outsz-1)
            out[w++] = *s++;
    }
    out[w] = 0;
    while(*s == ' ' || *s == '\t') s++;
    *ps = s;
    return (int)w;
}

#ifndef TEA_DECAF
/* estimation/postestimation handlers live in regress.c */
extern int do_regress(Cmd *c);
extern int do_predict(Cmd *c);
extern int do_test(Cmd *c);
extern int do_testparm(Cmd *c);
extern int do_lincom(Cmd *c);
#endif /* !TEA_DECAF */

/* error helper: prefixes 'line N: ' in do-file mode, plain in REPL. */
static void unquote_str(char *s);   /* strip surrounding double quotes */
static int check_new_varname(const char *nm, const char *cmdname);

/* Stata's abbrev(): names longer than n display as the first n-2
 * characters + '~' + the last character (abbrev("displacement",8) ->
 * "displa~t").  Keeps sum/tabstat columns aligned for the UN WPP-style
 * 26-character names. */
static void stata_abbrev(const char *in, int n, char *out, size_t outsz){
    int L = (int)strlen(in);
    if(L <= n || n < 4){ snprintf(out, outsz, "%s", in); return; }
    snprintf(out, outsz, "%.*s~%c", n-2, in, in[L-1]);
}
extern int g_current_line;
#include <stdarg.h>
__attribute__((format(__printf__,1,2)))
static void tea_err(const char *fmt, ...){
    if(g_current_line) fprintf(stderr,"line %d: ", g_current_line);
    va_list ap; va_start(ap,fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* validate_wtype: returns 0 if the command's weight clause is OK, or a
 * Stata-style return code if the weight type isn't allowed here.
 *
 *   mask — bitmask of accepted weight types.  Bit (1<<wtype) is set for
 *          each accepted type.  Use the WTM_* macros below.
 *   cmdname — used only in the error message.
 *
 * No clause (c->wtype==0) is always OK. */
#define WTM_FW  (1u<<1)
#define WTM_AW  (1u<<2)
#define WTM_PW  (1u<<3)
#define WTM_IW  (1u<<4)
static int validate_wtype(Cmd *c, unsigned mask, const char *cmdname){
    if(c->wtype == 0) return 0;
    static const char *names[] = {NULL, "fweight", "aweight", "pweight", "iweight"};
    if(c->wtype < 1 || c->wtype > 4) return 0;  /* unknown — shouldn't happen */
    if(!(mask & (1u << c->wtype))){
        tea_err("%s: %s not allowed\n", cmdname, names[c->wtype]);
        return 101;
    }
    return 0;
}

/* ---- value formatting (honours %t* date formats) ----------------------- */
static const char *MON[]={"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
extern long  tea_civ_from(long sd,long*y,unsigned*m,unsigned*d); /* in eval.c? */
/* local copies of civil conversion (kept self-contained) */
static void civ_from(long sd,long*y,unsigned*m,unsigned*d){ long z=sd-3653+719468; long e=(z>=0?z:z-146096)/146097; unsigned doe=(unsigned)(z-e*146097); unsigned yoe=(doe-doe/1460+doe/36524-doe/146096)/365; long yy=(long)yoe+e*400; unsigned doy=doe-(365*yoe+yoe/4-yoe/100); unsigned mp=(5*doy+2)/153; *d=doy-(153*mp+2)/5+1; *m=mp+(mp<10?3:-9); *y=yy+(*m<=2); }

static Workspace *g_ws;   /* set by run_command, used for value-label lookup */
static void frame_rows_replaced(Frame *f);   /* the rows of f are new: see est_rows_hook */

static void fmt_cell(Variable *v,size_t i,char *out,size_t n){
    if(v->type==VT_STR){ snprintf(out,n,"%s",v->str[i]); return; }
    double x=v->num[i];
    if(sv_is_miss(x)){ int c=sv_miss_code(x); if(c==0)snprintf(out,n,"."); else snprintf(out,n,".%c",'a'+c-1); return; }
    if(v->vallab[0] && g_ws){
        const char *t=vlabel_lookup(g_ws,v->vallab,x);
        if(t){ snprintf(out,n,"%s",t); return; }
    }
    const char *f=v->format;
    if(!strncmp(f,"%td",3)){ long y;unsigned m,d;civ_from((long)x,&y,&m,&d); snprintf(out,n,"%02u%s%ld",d,MON[m-1],y); return; }
    if(!strncmp(f,"%tm",3)){ long mm=(long)x; long y=1960+mm/12; long m=mm%12; if(m<0){m+=12;y--;} snprintf(out,n,"%ldm%ld",y,m+1); return; }
    if(!strncmp(f,"%tq",3)){ long qq=(long)x; long y=1960+qq/4; long q=qq%4; if(q<0){q+=4;y--;} snprintf(out,n,"%ldq%ld",y,q+1); return; }
    if(!strncmp(f,"%tw",3)){ long ww=(long)x; long y=1960+ww/52; long w=ww%52; if(w<0){w+=52;y--;} snprintf(out,n,"%ldw%ld",y,w+1); return; }
    if(!strncmp(f,"%th",3)){ long hh=(long)x; long y=1960+hh/2; long h=hh%2; if(h<0){h+=2;y--;} snprintf(out,n,"%ldh%ld",y,h+1); return; }
    if(!strncmp(f,"%ty",3)){ snprintf(out,n,"%ld",(long)x); return; }
    /* Custom Stata-compatible numeric formats (%w.dF / %w.dG / %w.de etc.)
     * are printf-compatible.  If the variable has an explicit format and
     * it's not the default "%9.0g", use it directly.  Otherwise fall
     * back to the default heuristic (integers as %.0f, others as %.4g). */
    if(f[0] == '%' && strcmp(f, "%9.0g") != 0
       && (strchr(f,'f') || strchr(f,'g') || strchr(f,'e') || strchr(f,'G') || strchr(f,'E') || strchr(f,'F'))){
        /* %w.0g (Stata's format for long and double: %12.0g, %10.0g) and
         * the comma formats (%12.0fc) are not printf formats: printf gave
         * 2e+03 for 2000 under the first and 1234567c under the second.
         * They go through display's formatter, without its padding. */
        size_t fl = strlen(f);
        const char *dot = strchr(f, '.');
        int zero_g = dot && dot[1] == '0' && (dot[2] == 'g' || dot[2] == 'G');
        if(zero_g || (fl > 2 && f[fl-1] == 'c')){
            extern int tea_display_format(const char *fmt, double x, char *out, size_t n);
            char tmp[320];
            if(tea_display_format(f, x, tmp, sizeof tmp) == 0){
                const char *t = tmp; while(*t == ' ') t++;
                snprintf(out, n, "%s", t);
                size_t L = strlen(out); while(L > 0 && out[L-1] == ' ') out[--L] = 0;
                return;
            }
        } else {
            snprintf(out, n, f, x);
            return;
        }
    }
    if(x==floor(x)&&fabs(x)<1e15) snprintf(out,n,"%.0f",x);
    else {
        /* %9.0g, as display writes it: 1970.75, 75.1427, 10040.12.  Until
         * v1.6.104 list and tabulate wrote four digits: 1971, 75.14,
         * 1.004e+04. */
        extern int tea_display_format(const char *fmt, double x, char *out, size_t n);
        char tmp[320];
        if(tea_display_format("%9.0g", x, tmp, sizeof tmp) == 0){
            const char *t = tmp; while(*t == ' ') t++;
            snprintf(out, n, "%s", t);
            size_t L = strlen(out); while(L > 0 && out[L-1] == ' ') out[--L] = 0;
        } else snprintf(out,n,"%.4g",x);
    }
}

/* ---- `more` pager -------------------------------------------------------
 * Stata's output paging: with `set more on`, long interactive output
 * pauses at a screenful with --more--; any key continues (Enter = one
 * line, q = stop).  Engages ONLY in the interactive REPL with stdout a
 * TTY — do-files, pipes, capture, and the test suite never see it, so
 * golden output is untouched.  Default off, like modern Stata. */
int g_more_enabled = 0;
/* centralized pager state: every line printed through the tee counts
 * against the screen budget, so ALL of this TU's commands page (help,
 * tabulate, summarize, ...) — not just the two that were hand-wired.
 * q swallows the remaining screen output of the current command (the
 * log still gets everything). */
/* (tentatively declared above the tee; defined here) */
static int g_more_count;
static int g_more_quit;
void tea_more_reset(void){ g_more_count = 0; g_more_quit = 0; }
#ifndef __EMSCRIPTEN__
#include <sys/ioctl.h>
#include <termios.h>
static int more_screen_rows(void){
    struct winsize w;
    if (ioctl(1, TIOCGWINSZ, &w) == 0 && w.ws_row > 4) return w.ws_row - 1;
    return 23;
}
/* count a printed line; returns 1 if the user pressed q (caller stops) */
static int more_gate(int *count){
    extern int g_current_line;
    if (!g_more_enabled || g_current_line || !isatty(1)) return 0;
    if (++*count < more_screen_rows()) return 0;
    fflush(stdout);
    fprintf(stderr, "--more--"); fflush(stderr);
    struct termios old_t, raw_t; int have_t = (tcgetattr(0, &old_t) == 0);
    if (have_t){ raw_t = old_t; raw_t.c_lflag &= (tcflag_t)~(ICANON|ECHO);
                 raw_t.c_cc[VMIN]=1; raw_t.c_cc[VTIME]=0; tcsetattr(0, TCSANOW, &raw_t); }
    int ch = getchar();
    if (have_t) tcsetattr(0, TCSANOW, &old_t);
    fprintf(stderr, "\r        \r"); fflush(stderr);
    if (ch == 'q' || ch == 'Q'){
        /* bypass the tee: this printf is tee'd in this TU, and counting
         * our own --Break-- line at a full-screen counter re-pauses the
         * pager recursively, eating the next command's first keystroke
         * (found by the pty gate) */
        fputs("--Break--\n", stdout);
        *count = 0;
        return 1;
    }
    if (ch == '\n' || ch == '\r') *count = more_screen_rows() - 1;  /* one line */
    else *count = 0;                                                  /* full page */
    return 0;
}
#else
static int more_gate(int *count){ (void)count; return 0; }
#endif

/* ---- selection predicate ----------------------------------------------- */
typedef struct { Node *ifn; long lo,hi; } Sel;
static bool sel_ok(Sel *s,EvalCtx *ec,size_t row,size_t pos1){
    if(s->lo>0 && (long)pos1<s->lo) return false;
    if(s->hi>0 && (long)pos1>s->hi) return false;
    if(s->ifn){ ec->i=row; ec->n=(long)pos1; ec->N=(long)ec->f->nobs;
        if(!expr_eval_bool(s->ifn,ec)) return false; }
    return true;
}

/* rows_selected: which rows the command's [if] and [in] keep.
 * *used receives a malloc'd array of nobs flags (all 1 when there is no
 * qualifier).  Returns 0, or 198 for an `if` that does not parse. */
static int rows_selected(Cmd *c, char **used){
    size_t N = c->f->nobs;
    char *u = malloc(N ? N : 1);
    Node *ifn = NULL; const char *perr = NULL;
    if(c->ifexp[0]){
        ifn = expr_parse(c->ifexp, c->f, &perr);
        if(!ifn){ tea_err("%s: if: %s\n", c->cmd, perr ? perr : "bad expression");
                  free(u); return 198; }
    }
    EvalCtx ec = {0}; ec.f = c->f;
    Sel sel = { ifn, c->in_lo, c->in_hi };
    for(size_t i = 0; i < N; i++) u[i] = sel_ok(&sel, &ec, i, i + 1) ? 1 : 0;
    node_free(ifn);
    tsidx_free(ec.tsidx); accs_free(&ec.accs);
    *used = u;
    return 0;
}

/* ---- percentiles ---------------------------------------------------------
 * One definition for every command that reports a percentile (summarize
 * detail, tabstat, egen, collapse).  With the values sorted ascending and
 * W the total weight (W = n when unweighted), let P = W*p/100 and walk
 * the running total of the weights:
 *     - the percentile is the first value whose running total exceeds P;
 *     - unless the running total just before it equals P exactly, in
 *       which case it is the mean of that value and the one before.
 * So a percentile is always a data value or the midpoint of two
 * neighbours, and the median of an even count is the usual midpoint.
 * (Before v1.6.65 three commands used three different interpolation
 * rules, none of them this one.)
 *
 * x: n values sorted ascending.  w: matching weights, or NULL for 1. */
static int cmp_double_asc(const void *p, const void *q);
static double pctile_sorted(const double *x, const double *w, size_t n, double p){
    if(n == 0) return SV_MISS;
    if(!w){
        double P = (double)n * p / 100.0;
        double fl = floor(P);
        size_t i = (size_t)fl;
        if(i >= n) return x[n-1];
        if(P == fl) return i == 0 ? x[0] : 0.5*(x[i-1] + x[i]);
        return x[i];
    }
    double W = 0;
    for(size_t i = 0; i < n; i++) W += w[i];
    double P = W * p / 100.0, tol = 1e-12 * (W > 1 ? W : 1), run = 0;
    for(size_t i = 0; i < n; i++){
        double before = run;
        run += w[i];
        if(run > P + tol){
            if(i > 0 && fabs(before - P) <= tol) return 0.5*(x[i-1] + x[i]);
            return x[i];
        }
    }
    return x[n-1];
}

/* sort values and their weights together, by value */
typedef struct { double x, w; } XW;
static int cmp_xw(const void *p, const void *q){
    double a = ((const XW *)p)->x, b = ((const XW *)q)->x;
    return (a > b) - (a < b);
}
static void sort_xw(double *x, double *w, size_t n){
    if(!w){ if(n) qsort(x, n, sizeof *x, cmp_double_asc); return; }
    XW *t = malloc((n ? n : 1) * sizeof *t);
    for(size_t i = 0; i < n; i++){ t[i].x = x[i]; t[i].w = w[i]; }
    qsort(t, n, sizeof *t, cmp_xw);
    for(size_t i = 0; i < n; i++){ x[i] = t[i].x; w[i] = t[i].w; }
    free(t);
}

/* a number through one of the %t date formats, for display */
void tea_fmt_num(const char *fmt, double x, char *out, size_t n);
void tea_fmt_num(const char *fmt, double x, char *out, size_t n){
    Variable v; memset(&v, 0, sizeof v);
    v.type = VT_NUM; v.num = &x;
    snprintf(v.format, sizeof v.format, "%s", fmt);
    if(strncmp(fmt, "%t", 2)){ snprintf(out, n, "%.10g", x); return; }
    fmt_cell(&v, 0, out, n);
}

/* ---- generate / replace ------------------------------------------------ */
static int do_genrep(Cmd *c,int is_replace){
    char *eq=strchr(c->varlist,'=');
    /* careful: '=' may be inside varlist only (no ifexp here) */
    if(!eq){ tea_err("%s: '=' required\n",c->cmd); return 198; }
    *eq=0; char lhs[256]; snprintf(lhs,sizeof lhs,"%s",c->varlist);
    char rhs[2048]; snprintf(rhs,sizeof rhs,"%s",eq+1);
    /* trim */
    char *p=lhs; while(*p==' ')p++; char nm[64];
    /* optional type token in generate */
    char typ[16]=""; if(!is_replace){
        char a[64],b[64]; if(sscanf(p,"%63s %63s",a,b)==2 && var_find(c->f,a)<0
            && (!strcmp(a,"double")||!strcmp(a,"float")||!strcmp(a,"long")
              ||!strcmp(a,"int")||!strcmp(a,"byte")||!strncmp(a,"str",3))){
            snprintf(typ,sizeof typ,"%s",a); snprintf(nm,sizeof nm,"%s",b);
        } else sscanf(p,"%63s",nm);
    } else sscanf(p,"%63s",nm);
    for(char *q=rhs;*q;q++){} char *r=rhs; while(*r==' ')r++;
    for(int i=(int)strlen(r)-1;i>=0&&(r[i]==' ');i--)r[i]=0;

    if(!is_replace){                       /* new name must be legal */
        int nrc = check_new_varname(nm, c->cmd);
        if(nrc) return nrc;
    }
    const char *perr;
    Node *ast=expr_parse(r,c->f,&perr);
    if(!ast){ tea_err("expression error: %s\n",perr); return 198; }
    Node *ifn=NULL;
    if(c->ifexp[0]){ ifn=expr_parse(c->ifexp,c->f,&perr);
        if(!ifn){ tea_err("if error: %s\n",perr); node_free(ast); return 198; } }

    EvalCtx ec={0}; ec.f=c->f;
    int vi=var_find(c->f,nm);
    if(is_replace){ if(vi<0){ tea_err("replace: %s not found\n",nm); node_free(ast);node_free(ifn);return 111; } }
    else if(vi>=0){ tea_err("generate: %s already defined\n",nm); node_free(ast);node_free(ifn);return 110; }

    /* the type of the expression against the type it is stored as:
     * replace x = "a" with x a number, replace s = 1 with s a string,
     * gen str5 s = 1, gen byte x = "a".  Stata: type mismatch.  tea stored
     * missing values, or the text of the number, and said nothing. */
    { char et = expr_type(ast, c->f);
      char want = is_replace ? (c->f->vars[vi].type == VT_STR ? 's' : 'n')
                : typ[0] ? (!strncmp(typ,"str",3) ? 's' : 'n') : '?';
      if(et != '?' && want != '?' && et != want){
          tea_err("%s: type mismatch: %s is %s and the expression is %s\n", c->cmd, nm,
                  want == 's' ? "a string" : "a number", et == 's' ? "a string" : "a number");
          node_free(ast); node_free(ifn); return 109;
      } }
    /* decide type by probing first obs */
    VarType vt=VT_NUM;
    if(typ[0]&&!strncmp(typ,"str",3)) vt=VT_STR;
    else if(!typ[0]||!is_replace){
        if(c->f->nobs){ ec.i=0; ec.n=1; ec.N=(long)c->f->nobs;
            EVal pv=expr_eval(ast,&ec); if(pv.is_str)vt=VT_STR; eval_free(&pv);
            if(ec.err){
                /* e.g. an unknown function: fail LOUDLY here, before the
                 * variable exists — the do-file aborts instead of marching
                 * into collapse/merge with an all-missing column */
                tea_err("%s: %s\n",c->cmd,ec.err);
                node_free(ast); node_free(ifn);
                return 133;
            } }
    }
    Variable *v;
    if(is_replace) v=&c->f->vars[vi];
    else { v=var_add(c->f,nm,vt); }

    /* replace: snapshot the column so a mid-loop eval error can roll back
     * completely — an aborted replace must leave the data untouched, not
     * half-rewritten (silent partial writes are the data-destruction class) */
    double *snap_num=NULL; char **snap_str=NULL;
    if(is_replace && c->f->nobs){
        if(v->type==VT_NUM){
            snap_num=malloc(c->f->nobs*sizeof *snap_num);
            if(snap_num) memcpy(snap_num,v->num,c->f->nobs*sizeof *snap_num);
        } else {
            snap_str=calloc(c->f->nobs,sizeof *snap_str);
            if(snap_str) for(size_t r2=0;r2<c->f->nobs;r2++)
                snap_str[r2]=strdup(v->str[r2]?v->str[r2]:"");
        }
    }

    Sel sel={ifn,c->in_lo,c->in_hi};
    size_t nch=0;
    /* group iteration for by: */
    size_t *lo=NULL,*hi=NULL; int ng=1; bool by=(c->nby>0);
    if(by){ ng=by_groups(c->f,c->byvars,c->nby,&lo,&hi); }
    for(int g=0; g<ng; g++){
        size_t a = by? lo[g]:0, b = by? hi[g]:(c->f->nobs?c->f->nobs-1:0);
        long gN = by? (long)(b-a+1) : (long)c->f->nobs;
        accs_free(&ec.accs);
        /* under by:, x[1], x[_n-1] and x[_N] count within the group.
         * (These bounds were never set before v1.6.65, so a subscript
         * reached into the first rows of the dataset instead.) */
        ec.grouped = by; ec.grp_lo = a; ec.grp_hi = b;
        for(size_t row=a; c->f->nobs && row<=b; row++){
            long pos1 = by? (long)(row-a+1) : (long)(row+1);
            ec.i=row; ec.n=pos1; ec.N=gN;
            if(!sel_ok(&sel,&ec,row, (size_t)(row+1))){ continue; }
            ec.i=row; ec.n=pos1; ec.N=gN;
            EVal val=expr_eval(ast,&ec);
            if(ec.err){
                /* runtime eval error: ABORT and roll back.  The old code
                 * printed the error once per row, stored missing anyway,
                 * counted it as a "real change", and returned 0. */
                tea_err("%s: %s\n",c->cmd,ec.err);
                eval_free(&val);
                if(is_replace){
                    if(v->type==VT_NUM && snap_num)
                        memcpy(v->num,snap_num,c->f->nobs*sizeof *snap_num);
                    else if(v->type==VT_STR && snap_str)
                        for(size_t r2=0;r2<c->f->nobs;r2++){
                            free(v->str[r2]); v->str[r2]=snap_str[r2]; snap_str[r2]=NULL; }
                } else {
                    tsop_drop_temps(c->f,1);   /* var_add appended it last */
                }
                free(snap_num);
                if(snap_str){ for(size_t r2=0;r2<c->f->nobs;r2++) free(snap_str[r2]); free(snap_str); }
                free(lo);free(hi);
                tsidx_free(ec.tsidx); accs_free(&ec.accs);
                node_free(ast); node_free(ifn);
                return 133;
            }
            if(v->type==VT_STR){ str_set(v,row,val.is_str?val.str:""); }
            else v->num[row]= val.is_str? SV_MISS : val.num;
            eval_free(&val); nch++;
        }
        if(c->f->nobs==0) break;
    }
    /* What Stata says (ruled 2026-12-15; until v1.6.104 both commands
     * said "(N values changed)", N being the rows assigned):
     *   generate: nothing, or "(n missing values generated)";
     *   replace:  "(n real changes made)", n the rows whose value is now
     *             another, and ", m to missing" when some became missing. */
    (void)nch;
    if(!c->quiet){
        if(!is_replace){
            size_t nmis=0;
            for(size_t r2=0;r2<c->f->nobs;r2++)
                if(v->type==VT_STR ? !(v->str[r2] && v->str[r2][0]) : sv_is_miss(v->num[r2])) nmis++;
            if(nmis) printf("(%zu missing value%s generated)\n",nmis,nmis==1?"":"s");
        } else {
            size_t real=0, tomiss=0;
            for(size_t r2=0;r2<c->f->nobs;r2++){
                if(v->type==VT_STR){
                    const char *o=snap_str&&snap_str[r2]?snap_str[r2]:"", *n2=v->str[r2]?v->str[r2]:"";
                    if(strcmp(o,n2)){ real++; if(!n2[0]) tomiss++; }
                } else if(snap_num){
                    double o=snap_num[r2], n2=v->num[r2];
                    int om=sv_is_miss(o), nm2=sv_is_miss(n2);
                    if(om!=nm2 || (!om && o!=n2) || (om && nm2 && sv_miss_code(o)!=sv_miss_code(n2))){ real++; if(nm2) tomiss++; }
                }
            }
            if(tomiss) printf("(%zu real change%s made, %zu to missing)\n",real,real==1?"":"s",tomiss);
            else printf("(%zu real change%s made)\n",real,real==1?"":"s");
        }
    }
    free(snap_num);
    if(snap_str){ for(size_t r2=0;r2<c->f->nobs;r2++) free(snap_str[r2]); free(snap_str); }
    free(lo);free(hi);
    tsidx_free(ec.tsidx); accs_free(&ec.accs);
    node_free(ast); node_free(ifn);
    /* a destructive replace on a sort key invalidates the sort */
    if(is_replace) for(int k=0;k<c->f->nsort;k++) if(c->f->sortvars[k]==vi){ frame_unsort(c->f); break; }
    return 0;
}

/* ---- egen -------------------------------------------------------------- */
static int do_egen(Cmd *c){
    char *eq=strchr(c->varlist,'='); if(!eq){tea_err("egen: '=' required\n");return 198;}
    *eq=0; char nm[64]; sscanf(c->varlist,"%63s",nm);
    { /* egen [type] newvar = ...: a storage type before the name, as in
       * generate (every number in tea is a double; the word was taken
       * for the name, and refused, until v1.6.80) */
      char a[64], b[64];
      if(sscanf(c->varlist,"%63s %63s",a,b)==2
         && (!strcmp(a,"double")||!strcmp(a,"float")||!strcmp(a,"long")||!strcmp(a,"int")||!strcmp(a,"byte")))
          snprintf(nm,sizeof nm,"%s",b);
    }
    char *rhs=eq+1; while(*rhs==' ')rhs++;
    char fn[32]; char inside[1024]; 
    if(sscanf(rhs,"%31[^ (](%1023[^)])",fn,inside)!=2){ tea_err("egen: bad syntax\n"); return 198; }
    if(!strcmp(fn,"pctile")) snprintf(fn,sizeof fn,"pc");
    if(!strcmp(fn,"sum"))    snprintf(fn,sizeof fn,"total");
    { /* an egen function tea does not have is an error, not a column of
       * missing values (which is what it used to produce) */
      static const char *const known[] = {"total","mean","count","min","max","sd","median",
          "p25","p50","p75","pc","iqr","rank","group","tag","rowtotal","rowmean","rowmin",
          "rowmax","rowsd","rowmiss","rownonmiss",NULL};
      int ok=0; for(int k=0;known[k];k++) if(!strcmp(fn,known[k])) ok=1;
      if(!ok){
          tea_err("egen: unknown function %s()\n"
                  "      available: total mean count min max sd median pctile iqr rank group tag\n"
                  "                 rowtotal rowmean rowmin rowmax rowsd rowmiss rownonmiss\n", fn);
          return 133;
      } }
    { int nrc = check_new_varname(nm, "egen"); if(nrc) return nrc; }

    /* Trim trailing whitespace from inside */
    {char *q=inside+strlen(inside);while(q>inside&&(q[-1]==' '||q[-1]=='\t'))*--q=0;}

    /* Detect aggregator family: row* operate over multiple variables of
     * the same row; the rest operate over rows within (optional) by(). */
    bool is_row = !strncmp(fn,"row",3);
    bool is_group = !strcmp(fn,"group");
    bool is_tag   = !strcmp(fn,"tag");
    bool is_rank  = !strcmp(fn,"rank");

    int *bv=NULL,nbv=0; char byspec[256]="";
    if(opt_value(c->options,"by",byspec,sizeof byspec)){
        nbv=varlist_expand(c->f,byspec,&bv);
        /* SILENT NO-OP GUARD: an unknown by() var must not degrade into
         * ungrouped computation over the whole dataset */
        if(nbv<0){ tea_err("%s: by(): variable not found\n", c->cmd); return 111; }
    } else if(c->nby>0 && (is_group || is_tag)){
        tea_err("egen: %s() defines its own groups and may not be combined with by:\n", fn);
        return 190;
    } else if(c->nby>0){
        /* by g: egen ...  is the same request as  egen ..., by(g)
         * (the prefix was ignored before v1.6.65: every group got the
         * statistic of the whole dataset) */
        nbv=c->nby; bv=malloc((size_t)nbv*sizeof *bv);
        memcpy(bv,c->byvars,(size_t)nbv*sizeof *bv);
    }

    /* `group(v1 v2)` and `tag(v1 v2)` use the inside-paren list as their
     * group definition; `by()` is not used (and shouldn't be). */
    if((is_group || is_tag) && nbv == 0){
        nbv = varlist_expand(c->f, inside, &bv);
    }

    /* For row* functions, expand the inside as a varlist of multiple cols. */
    int *rv = NULL; int nrv = 0;
    if(is_row){
        nrv = varlist_expand(c->f, inside, &rv);
        if(nrv < 1){ tea_err("egen: %s() needs a varlist\n", fn); free(bv); return 198; }
    }

    /* Determine if we need an expression node (for non-row, non-group/tag) */
    Node *arg = NULL; const char *perr;
    if(!is_row && !is_group && !is_tag){
        arg = expr_parse(inside, c->f, &perr);
        if(!arg){ tea_err("egen: %s\n", perr); free(bv); free(rv); return 198; }
    }
    Node *ifn=NULL; if(c->ifexp[0]) ifn=expr_parse(c->ifexp,c->f,&perr);

    /* Probe type at row 0 to catch string-arg-to-numeric-fn errors early.  */
    if(arg && c->f->nobs > 0){
        EvalCtx pec={0}; pec.f=c->f; pec.i=0; pec.n=1; pec.N=(long)c->f->nobs;
        EVal pv = expr_eval(arg, &pec);
        bool is_string = pv.is_str;
        eval_free(&pv);
        if(is_string){
            tea_err("egen: type mismatch — %s() requires a numeric argument, but '%s' is a string\n",
                    fn, inside);
            node_free(arg); node_free(ifn); free(bv); free(rv); return 109;
        }
    }

    if(var_find(c->f,nm)>=0){ tea_err("egen: %s exists\n",nm); node_free(arg);node_free(ifn);free(bv);free(rv);return 110; }
    Variable *v=var_add(c->f,nm,VT_NUM);
    struct SortMemo *memo=NULL;     /* set when by() had to sort the rows */

    EvalCtx ec={0}; ec.f=c->f; Sel sel={ifn,c->in_lo,c->in_hi};

    /* --- row* functions: per-row aggregation across columns --- */
    if(is_row){
        for(size_t row=0; row<c->f->nobs; row++){
            ec.i=row; ec.n=(long)row+1; ec.N=(long)c->f->nobs;
            if(!sel_ok(&sel,&ec,row,row+1)){ v->num[row]=SV_MISS; continue; }
            double sm=0, ssq=0; double mn=INFINITY, mx=-INFINITY; long cnt=0;
            for(int j=0; j<nrv; j++){
                if(c->f->vars[rv[j]].type != VT_NUM) continue;
                double x = c->f->vars[rv[j]].num[row];
                if(sv_is_miss(x)) continue;
                sm += x; ssq += x*x;
                if(x < mn) mn = x;
                if(x > mx) mx = x;
                cnt++;
            }
            double res;
            if(!strcmp(fn,"rowtotal")) res = sm;
            else if(!strcmp(fn,"rowmean")) res = cnt>0 ? sm/cnt : SV_MISS;
            else if(!strcmp(fn,"rowmin"))  res = cnt>0 ? mn : SV_MISS;
            else if(!strcmp(fn,"rowmax"))  res = cnt>0 ? mx : SV_MISS;
            else if(!strcmp(fn,"rowsd"))   res = cnt>1 ? sqrt((ssq - sm*sm/cnt)/(cnt-1)) : SV_MISS;
            else if(!strcmp(fn,"rowmiss")) res = (double)(nrv - cnt);
            else if(!strcmp(fn,"rownonmiss")) res = (double)cnt;
            else { tea_err("egen: unknown row function %s\n", fn);
                   node_free(arg); node_free(ifn); free(bv); free(rv); return 198; }
            v->num[row] = res;
        }
        goto done;
    }

    /* For non-row functions, we may sort+group by `by(...)`. */
    size_t *lo=NULL,*hi=NULL; int ng=1; bool by=(nbv>0);
    if(by){ memo=frame_sort_remember(c->f,bv,nbv); ng=by_groups(c->f,bv,nbv,&lo,&hi);
            v=&c->f->vars[c->f->nvar-1]; }

    /* --- group/tag: assign group ID or first-in-group marker --- */
    if(is_group){
        long gid = 0;
        for(int g=0; g<ng && c->f->nobs; g++){
            size_t a=by?lo[g]:0, b=by?hi[g]:c->f->nobs-1;
            gid++;
            for(size_t row=a; row<=b; row++) v->num[row] = (double)gid;
        }
        free(lo); free(hi);
        goto done;
    }
    if(is_tag){
        for(int g=0; g<ng && c->f->nobs; g++){
            size_t a=by?lo[g]:0, b=by?hi[g]:c->f->nobs-1;
            for(size_t row=a; row<=b; row++) v->num[row] = (row==a) ? 1 : 0;
        }
        free(lo); free(hi);
        goto done;
    }

    /* --- standard aggregators (sum, mean, sd, min, max, count, median, iqr, pc, rank) --- */
    /* Decide if we need the sorted values per group (median, iqr, pc, rank) */
    bool need_sort = !strcmp(fn,"median") || !strcmp(fn,"iqr") || !strcmp(fn,"p50")
                   || !strcmp(fn,"p25") || !strcmp(fn,"p75") || !strcmp(fn,"pc")
                   || is_rank;

    /* Optional second arg for pc(varname, N): not standard Stata syntax,
     * but Stata uses option p(N).  We support p(N) via options. */
    double pc_pct = 50;  /* default percentile */
    char pc_opt[16]="";
    if(opt_value(c->options,"p",pc_opt,sizeof pc_opt)){
        char *pend = NULL; pc_pct = strtod(pc_opt, &pend);
        if(pend == pc_opt || *pend || !(pc_pct > 0 && pc_pct < 100)){
            tea_err("egen: p(%s): a percentile is a number above 0 and below 100\n", pc_opt);
            return 198;
        }
    }

    for(int g=0; g<ng && c->f->nobs; g++){
        size_t a=by?lo[g]:0, b=by?hi[g]:c->f->nobs-1;
        double mn=INFINITY, mx=-INFINITY, sm=0, ssq=0; long cnt=0;
        /* Collect values for this group (with selection mask) */
        size_t cap = b - a + 1;
        double *vals = need_sort ? malloc(cap*sizeof(double)) : NULL;
        for(size_t row=a; row<=b; row++){
            ec.i=row; ec.n=(long)row+1; ec.N=(long)c->f->nobs;
            if(!sel_ok(&sel,&ec,row,row+1)) continue;
            EVal e = expr_eval(arg,&ec);
            double x = e.is_str ? SV_MISS : e.num;
            eval_free(&e);
            if(sv_is_miss(x)) continue;
            sm += x; ssq += x*x;
            if(x < mn) mn = x;
            if(x > mx) mx = x;
            if(vals) vals[cnt] = x;
            cnt++;
        }
        if(vals && cnt > 1) qsort(vals, (size_t)cnt, sizeof *vals, cmp_double_asc);

        double res = SV_MISS;
        if(!strcmp(fn,"sum")||!strcmp(fn,"total"))    res = sm;
        else if(!strcmp(fn,"mean"))                    res = cnt ? sm/cnt : SV_MISS;
        else if(!strcmp(fn,"count"))                   res = (double)cnt;
        else if(!strcmp(fn,"min"))                     res = cnt ? mn : SV_MISS;
        else if(!strcmp(fn,"max"))                     res = cnt ? mx : SV_MISS;
        else if(!strcmp(fn,"sd"))                      res = cnt>1 ? sqrt((ssq - sm*sm/cnt)/(cnt-1)) : SV_MISS;
        else if(!strcmp(fn,"median")||!strcmp(fn,"p50")) res = pctile_sorted(vals, NULL, (size_t)cnt, 50);
        else if(!strcmp(fn,"p25")) res = pctile_sorted(vals, NULL, (size_t)cnt, 25);
        else if(!strcmp(fn,"p75")) res = pctile_sorted(vals, NULL, (size_t)cnt, 75);
        else if(!strcmp(fn,"pc"))  res = pctile_sorted(vals, NULL, (size_t)cnt, pc_pct);
        else if(!strcmp(fn,"iqr")){
            if(cnt > 0) res = pctile_sorted(vals, NULL, (size_t)cnt, 75)
                            - pctile_sorted(vals, NULL, (size_t)cnt, 25);
        }
        /* fall-through: rank handled in the second pass below */

        if(!is_rank){
            /* rows left out by if/in get missing, not the group's value */
            for(size_t row=a; row<=b; row++){
                ec.i=row; ec.n=(long)row+1; ec.N=(long)c->f->nobs;
                v->num[row] = sel_ok(&sel,&ec,row,row+1) ? res : SV_MISS;
            }
        } else {
            /* rank within group: average rank for ties.  Walk sorted values
             * and tag each row's rank by lookup. */
            for(size_t row=a; row<=b; row++){
                ec.i=row;
                if(!sel_ok(&sel,&ec,row,row+1)){ v->num[row]=SV_MISS; continue; }
                EVal e = expr_eval(arg,&ec);
                double x = e.is_str ? SV_MISS : e.num;
                eval_free(&e);
                if(sv_is_miss(x)){ v->num[row]=SV_MISS; continue; }
                /* Find first and last index in vals[] where value == x;
                 * rank = average of (i+1) over that range. */
                long lo_i = 0, hi_i = cnt - 1;
                /* binary search lower bound */
                while(lo_i < hi_i){ long m=(lo_i+hi_i)/2;
                    if(vals[m] < x) lo_i = m+1; else hi_i = m; }
                long first_i = lo_i;
                /* linear walk for upper bound (groups are small) */
                long last_i = first_i;
                while(last_i+1 < cnt && vals[last_i+1] == x) last_i++;
                v->num[row] = 0.5 * (first_i + 1 + last_i + 1);
            }
        }
        free(vals);
    }
    free(lo); free(hi);

done:
    frame_sort_restore(c->f, memo);     /* egen does not reorder the data */
    free(bv); free(rv);
    tsidx_free(ec.tsidx); node_free(arg); node_free(ifn);
    return 0;
}

/* ---- list -------------------------------------------------------------- */
static int do_list(Cmd *c){
    /* noobs: no observation numbers.  clean: no lines or bars.
     * noheader: no row of names.  separator(#), sepby(), abbreviate(#),
     * table, divider: accepted; tea draws no separator lines and never
     * shortens a name, so they change nothing. */
    int noobs, clean, nohead;
    { char sepb[256];
      static const char *const valued[] = {"separator","separato","separat","separa","separ","sepa","sep",
          "sepby","abbreviate","abbreviat","abbrevia","abbrevi","abbrev","abbre","abbr","abb","ab",NULL};
      for(int k = 0; valued[k]; k++) (void)opt_value(c->options, valued[k], sepb, sizeof sepb);
      noobs  = opt_present(c->options,"noobs") | opt_present(c->options,"noo") | opt_present(c->options,"noob");
      clean  = opt_present(c->options,"clean");
      nohead = opt_present(c->options,"noheader") | opt_present(c->options,"noh") | opt_present(c->options,"nohe")
             | opt_present(c->options,"nohea") | opt_present(c->options,"nohead") | opt_present(c->options,"noheade");
      (void)opt_present(c->options,"table"); (void)opt_present(c->options,"divider"); }
    int *vs=NULL,nv;
    int n_temps = 0;
    const char *vlerr = NULL;
    if(c->varlist[0]) nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    else { nv=c->f->nvar; vs=malloc(nv*sizeof(int)); for(int i=0;i<nv;i++)vs[i]=i; }
    if(nv<0){
        tea_err("list: %s\n", vlerr ? vlerr : "variable not found");
        free(vs); return 111;
    }
    Node *ifn=NULL; const char *pe;
    if(c->ifexp[0]) ifn=expr_parse(c->ifexp,c->f,&pe);
    if(c->ifexp[0]&&!ifn){ tea_err("if error: %s\n", pe); free(vs); tsop_drop_temps(c->f, n_temps); return 111; }
    /* Compute column width per variable as max(header_len, max(cell_len))
     * over rows in the selection.  This is what Stata does.
     * Heap-allocated to accommodate any number of variables. */
    int *w = malloc((size_t)nv * sizeof(int));
    for(int j=0;j<nv;j++){
        w[j] = u8width(c->f->vars[vs[j]].name);
        if(w[j]<8) w[j]=8;
        for(size_t i=0;i<c->f->nobs;i++){
            if(c->in_lo>0&&(long)i+1<c->in_lo)continue;
            if(c->in_hi>0&&(long)i+1>c->in_hi)continue;
            if(ifn){ EvalCtx ec={0}; ec.f=c->f; ec.i=i; ec.n=(long)i+1; ec.N=(long)c->f->nobs;
                if(!expr_eval_bool(ifn,&ec)) continue; }
            char b[128]; fmt_cell(&c->f->vars[vs[j]],i,b,sizeof b);
            int L=u8width(b); if(L>w[j]) w[j]=L;
        }
    }
    const char *bar = clean ? "" : "|", *lead = noobs ? "" : "     ";
    if(!clean){ printf("%s+", lead); for(int j=0;j<nv;j++)printf("%-*s+",w[j]+2,""); printf("\n"); }
    if(!nohead){
        printf("%s%s", lead, bar);
        for(int j=0;j<nv;j++)printf(" %-*s %s",u8pad(c->f->vars[vs[j]].name,w[j]),c->f->vars[vs[j]].name,bar);
        printf("\n");
    }
    EvalCtx ec={0}; ec.f=c->f;
    for(size_t i=0;i<c->f->nobs;i++){
        if(c->in_lo>0&&(long)i+1<c->in_lo)continue;
        if(c->in_hi>0&&(long)i+1>c->in_hi)continue;
        if(ifn){ ec.i=i;ec.n=(long)i+1;ec.N=(long)c->f->nobs; if(!expr_eval_bool(ifn,&ec))continue; }
        if(!noobs) printf("%4zu.",i+1);
        printf("%s", bar);
        for(int j=0;j<nv;j++){ char b[128]; fmt_cell(&c->f->vars[vs[j]],i,b,sizeof b);
            printf(" %-*s %s",u8pad(b,w[j]),b,bar); }
        printf("\n");
        if(g_more_quit) break;   /* q at --more--: stop generating rows */
    }
    free(w); free(vs); node_free(ifn);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}

/* public wrapper so the embed layer (tea_embed.c) can render cells the
 * way list does; fmt_cell itself stays static to this TU */
void tea_cell_text(const Variable *v, size_t i, char *out, size_t n);
void tea_cell_text(const Variable *v, size_t i, char *out, size_t n){
    fmt_cell((Variable*)v, i, out, n);   /* fmt_cell doesn't mutate */
}

/* ---- summarize --------------------------------------------------------- */
static int cmp_double_asc(const void *p, const void *q){
    double a = *(const double*)p, b = *(const double*)q;
    return (a > b) - (a < b);
}

/* A sum carried in two doubles, h + l: l collects what each addition
 * to h rounded away, so the total is good to about twice the digits of
 * a double before it is rounded once at the end. */
typedef struct { double h, l; } DD;
static inline void dd_add(DD *a, double b){
    double s = a->h + b;
    double bb = s - a->h;
    a->l += (a->h - (s - bb)) + (b - bb);
    a->h = s;
}
/* add the product x*y, its rounding error included (fma gives it) */
static inline void dd_addprod(DD *a, double x, double y){
    double p = x*y;
    double e = fma(x, y, -p);
    dd_add(a, p);
    a->l += e;
}

/* ---- summarize --------------------------------------------------------- *
 *
 * Stata: `summarize [varlist] [if] [in] [weight] [, detail]`
 *
 * Default output: variable, N, mean, sd, min, max.
 * With ,detail: adds percentiles (1,5,10,25,50,75,90,95,99), skewness,
 *               kurtosis, sum of weights, variance.
 *
 * Stores r(N), r(mean), r(sd), r(min), r(max), r(sum), r(Var); plus
 * r(p1)..r(p99), r(skewness), r(kurtosis) when ,detail is given.
 * Stata note: pweight is NOT accepted by summarize (different from
 * regress); aweight/fweight/iweight are.
 *
 * `bysort g: summarize x` produces one block per group.
 */
static int do_summarize(Cmd *c){
    /* Stata: summarize accepts fweight, aweight, iweight; not pweight. */
    int wrc = validate_wtype(c, WTM_FW|WTM_AW|WTM_IW, "summarize");
    if(wrc) return wrc;
    int *vs=NULL,nv;
    int n_temps = 0;
    const char *vlerr = NULL;
    if(c->varlist[0]) nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    else { nv=0; vs=malloc(c->f->nvar*sizeof(int)); for(int i=0;i<c->f->nvar;i++)if(c->f->vars[i].type==VT_NUM)vs[nv++]=i; }
    if(nv<0){
        tea_err("summarize: %s\n", vlerr ? vlerr : "variable not found");
        free(vs); return 111;
    }
    /* If the user gave specific names or a range (no wildcards), error on
     * string variables — they explicitly asked for them.  With wildcards,
     * silently filter strings (Stata's behavior for `summarize z*`). */
    bool has_wildcard = c->varlist[0] && strpbrk(c->varlist, "*?") != NULL;
    if(c->varlist[0] && !has_wildcard){
        for(int j=0;j<nv;j++){
            Variable *v = &c->f->vars[vs[j]];
            if(v->type != VT_NUM){
                tea_err("summarize: %s is a string variable (cannot summarize)\n", v->name);
                free(vs); tsop_drop_temps(c->f, n_temps); return 109;
            }
        }
    }
    Node *ifn=NULL; const char *pe; if(c->ifexp[0]) ifn=expr_parse(c->ifexp,c->f,&pe);
    if(c->ifexp[0]&&!ifn){ tea_err("if error: %s\n", pe); free(vs); tsop_drop_temps(c->f, n_temps); return 111; }
    Node *wn=NULL; if(c->wexp[0]) wn=expr_parse(c->wexp,c->f,&pe);
    if(c->wexp[0]&&!wn){ node_free(ifn); tea_err("weight error: %s\n", pe); free(vs); tsop_drop_temps(c->f, n_temps); return 111; }
    EvalCtx ec={0}; ec.f=c->f;

    /* by-group setup: 'by[sort] g1 g2: summarize ...' iterates per group */
    int by = c->nby>0;
    size_t *gLo=NULL,*gHi=NULL; int ng=1;
    if(by){
        if(c->bysort) frame_physical_sort(c->f,c->byvars,c->nby,NULL);
        ng = by_groups(c->f,c->byvars,c->nby,&gLo,&gHi);
    }

    for(int g=0; g<ng; g++){
        size_t r_a = by ? gLo[g] : 0;
        size_t r_b = by ? gHi[g] : (c->f->nobs? c->f->nobs-1 : 0);

        if(by && !c->quiet){
            /* per-group header: "-> g1=val [g2=val]" */
            printf("\n-> ");
            for(int k=0;k<c->nby;k++){
                Variable *bv=&c->f->vars[c->byvars[k]];
                if(k) printf(", ");
                if(bv->type==VT_NUM){ double dv=bv->num[r_a];
                    if(sv_is_miss(dv)) printf("%s=.",bv->name);
                    else printf("%s=%g",bv->name,dv);
                } else printf("%s=%s",bv->name,bv->str[r_a]);
            }
            printf("\n");
        }
        if(!c->quiet) printf("\n    Variable |          N        Mean    Std. dev.         Min         Max\n-------------+--------------------------------------------------------------\n");
        bool detail = opt_present(c->options,"detail") || opt_present(c->options,"d");
        for(int j=0;j<nv;j++){
            Variable *v=&c->f->vars[vs[j]]; if(v->type!=VT_NUM)continue;

            /* The values in the sample are kept: the sums go over them
             * twice (below), and detail needs them for the percentiles. */
            double *xs = NULL, *ws = NULL; size_t nx = 0, xcap = 0;

            double sw=0,swx=0,mn=INFINITY,mx=-INFINITY; long n=0;
            for(size_t i=r_a;i<=r_b;i++){
                if(c->in_lo>0&&(long)i+1<c->in_lo)continue;
                if(c->in_hi>0&&(long)i+1>c->in_hi)continue;
                if(ifn){ec.i=i;ec.n=(long)i+1;ec.N=(long)c->f->nobs;if(!expr_eval_bool(ifn,&ec))continue;}
                double x=v->num[i]; if(sv_is_miss(x))continue;
                double w=1.0;
                if(wn){ ec.i=i;ec.n=(long)i+1;ec.N=(long)c->f->nobs; EVal wv=expr_eval(wn,&ec);
                    w=wv.is_str?SV_MISS:wv.num; eval_free(&wv); if(sv_is_miss(w)||w<=0)continue; }
                n++; if(x<mn)mn=x; if(x>mx)mx=x;
                if(nx==xcap){ xcap = xcap? xcap*2 : 256; xs = realloc(xs, xcap*sizeof(double));
                              if(wn) ws = realloc(ws, xcap*sizeof(double)); }
                if(wn) ws[nx] = w;
                xs[nx++] = x;
            }
            /* The sum, the mean and the variance, each correct to the
             * last digit of a double (v1.6.88).  The values are kept and
             * gone over twice: sums are carried in two doubles, the mean
             * is taken out before squaring.  Until v1.6.87 one pass added
             * x and x*x in plain doubles and took the variance as
             * (sum x*x - (sum x)^2/n)/(n-1): a sum could be off in its
             * last digit or two (29191.64999999998 for 29191.65; run 15
             * of the comparison, block o6), and a variable with a large
             * mean and a small spread, such as a year, lost digits of
             * its variance to cancellation. */
            DD a_w = {0,0}, a_wx = {0,0};
            for(size_t i=0;i<nx;i++){
                double wi = ws ? ws[i] : 1.0;
                dd_add(&a_w, wi);
                if(ws) dd_addprod(&a_wx, wi, xs[i]); else dd_add(&a_wx, xs[i]);
            }
            sw = a_w.h + a_w.l; swx = a_wx.h + a_wx.l;
            double mean = SV_MISS, mean_lo = 0;
            DD a_dd = {0,0};                 /* sum of w (x - mean)^2 */
            if(sw > 0){
                /* the mean in two doubles, mean + mean_lo */
                double m1 = swx/sw;
                double lo = (fma(-m1, sw, a_wx.h) + a_wx.l)/sw;
                mean = m1 + lo;
                mean_lo = lo - (mean - m1);
                DD a_d = {0,0};
                for(size_t i=0;i<nx;i++){
                    double wi = ws ? ws[i] : 1.0;
                    /* x - mean, exactly, as s + e; then the rest of the mean */
                    double x = xs[i];
                    double s = x - mean, bb = s - x;
                    double e = (x - (s - bb)) + (-mean - bb);
                    double dl = e - mean_lo;
                    if(ws){
                        double pw = wi*s, pwe = fma(wi, s, -pw);
                        dd_addprod(&a_dd, pw, s);
                        a_dd.l += pwe*s + wi*(2.0*s*dl + dl*dl);
                        dd_addprod(&a_d, wi, s); a_d.l += wi*dl;
                    } else {
                        dd_addprod(&a_dd, s, s);
                        a_dd.l += 2.0*s*dl + dl*dl;
                        dd_add(&a_d, s); a_d.l += dl;
                    }
                }
                double sd1 = a_d.h + a_d.l;
                a_dd.l -= sd1*sd1/sw;
            }
            /* the variance: the sum over its divisor, the division done
             * on both doubles and rounded once */
            double sd=SV_MISS, var=SV_MISS, dispObs, div = 0, mul = 1;
            if(c->wtype==1){ dispObs=sw; if(sw>1) div = sw-1; }
            else if(c->wtype>=2){ dispObs=n; if(n>1 && sw>0){ div = (double)(n-1); mul = n/sw; } }
            else { dispObs=n; if(n>1) div = (double)(n-1); }
            if(div > 0){
                double q1 = a_dd.h/div;
                var = q1 + (fma(-q1, div, a_dd.h) + a_dd.l)/div;
                if(var < 0) var = 0;
                var *= mul;
                sd = sqrt(var);
            }

            if(detail){
                /* sort the collected values (weights travel with them) */
                sort_xw(xs, ws, nx);
                #define PCTL(P) pctile_sorted(xs, ws, nx, (P))
                double p1 = PCTL(1), p5 = PCTL(5), p10 = PCTL(10), p25 = PCTL(25),
                       p50 = PCTL(50), p75 = PCTL(75), p90 = PCTL(90), p95 = PCTL(95), p99 = PCTL(99);
                /* skewness and kurtosis from the central moments
                 *     m_r = sum w (x - mean)^r / sum w
                 *     skewness = m3 / m2^(3/2),   kurtosis = m4 / m2^2
                 * Note m2 divides by the total weight, not by n-1: it is
                 * not the variance printed above.  (Before v1.6.65 the
                 * sample variance was used here, which shrank both.) */
                double skew = SV_MISS, kurt = SV_MISS;
                if(n > 1 && !sv_is_miss(sd)){
                    double m2=0, m3=0, m4=0, wt=0;
                    for(size_t i=0;i<nx;i++){
                        double d = xs[i] - mean, wi = ws ? ws[i] : 1.0;
                        m2 += wi*d*d; m3 += wi*d*d*d; m4 += wi*d*d*d*d; wt += wi;
                    }
                    if(wt > 0){ m2 /= wt; m3 /= wt; m4 /= wt; }
                    if(m2 > 0){ skew = m3 / (m2*sqrt(m2)); kurt = m4 / (m2*m2); }
                }
                /* four smallest, four largest */
                double sm1 = nx>=1? xs[0] : SV_MISS,
                       sm2 = nx>=2? xs[1] : SV_MISS,
                       sm3 = nx>=3? xs[2] : SV_MISS,
                       sm4 = nx>=4? xs[3] : SV_MISS;
                double lg1 = nx>=1? xs[nx-1] : SV_MISS,
                       lg2 = nx>=2? xs[nx-2] : SV_MISS,
                       lg3 = nx>=3? xs[nx-3] : SV_MISS,
                       lg4 = nx>=4? xs[nx-4] : SV_MISS;
                /* detail block: quantiles on the left, moments on the right */
                if(!c->quiet){
                    /* on detail, suppress the brief header for this var so it
                     * doesn't compete with the detail block */
                    printf("\n%s\n", v->name);
                    printf("-------------------------------------------------------------\n");
                    printf("        Quantiles        Lowest\n");
                    printf(" 1%%    %10.6g   %10.6g\n", p1,  sm1);
                    printf(" 5%%    %10.6g   %10.6g\n", p5,  sm2);
                    printf("10%%    %10.6g   %10.6g       N          %ld\n", p10, sm3, n);
                    printf("25%%    %10.6g   %10.6g       Sum weights %.0f\n", p25, sm4, sw);
                    printf("\n");
                    printf("50%%    %10.6g                       Mean        %10.6g\n", p50, mean);
                    printf("                          Highest    Std. dev.   %10.6g\n", sv_is_miss(sd)?0.0:sd);
                    printf("75%%    %10.6g   %10.6g\n", p75, lg4);
                    printf("90%%    %10.6g   %10.6g       Variance    %10.6g\n", p90, lg3, sv_is_miss(var)?0.0:var);
                    printf("95%%    %10.6g   %10.6g       Skewness    %10.6g\n", p95, lg2, sv_is_miss(skew)?0.0:skew);
                    printf("99%%    %10.6g   %10.6g       Kurtosis    %10.6g\n", p99, lg1, sv_is_miss(kurt)?0.0:kurt);
                }
                #undef PCTL
                { static const char *const pk[9] = {"r(p1)","r(p5)","r(p10)","r(p25)","r(p50)",
                                                     "r(p75)","r(p90)","r(p95)","r(p99)"};
                  const double pvv[9] = {p1,p5,p10,p25,p50,p75,p90,p95,p99};
                  char b[32];
                  for(int q=0;q<9;q++){ snprintf(b,sizeof b,"%.17g",pvv[q]); mac_set(&c->ip->rret,pk[q],b); }
                  snprintf(b,sizeof b,"%.17g",skew); mac_set(&c->ip->rret,"r(skewness)",b);
                  snprintf(b,sizeof b,"%.17g",kurt); mac_set(&c->ip->rret,"r(kurtosis)",b); }
            } else {
                if(!c->quiet){ char an[16]; stata_abbrev(v->name,12,an,sizeof an);
                    printf("%12s |%11.0f %11.4g %12.4g %11.4g %11.4g\n",
                    an,dispObs,n?mean:0.0,(!sv_is_miss(sd))?sd:0.0,n?mn:0.0,n?mx:0.0); }
            }
            /* r(): the results of the last variable summarized (and, under
             * by:, of the last group).  They used to be stored only for a
             * single variable, so `summarize x y` left the r() of whatever
             * ran before. */
            { char b[32];
                snprintf(b,sizeof b,"%.17g",var); mac_set(&c->ip->rret,"r(Var)",b);
                snprintf(b,sizeof b,"%.17g",sw); mac_set(&c->ip->rret,"r(sum_w)",b);
                snprintf(b,sizeof b,"%.0f",dispObs); mac_set(&c->ip->rret,"r(N)",b);
                snprintf(b,sizeof b,"%.17g",mean); mac_set(&c->ip->rret,"r(mean)",b);
                snprintf(b,sizeof b,"%.17g",sd);   mac_set(&c->ip->rret,"r(sd)",b);
                snprintf(b,sizeof b,"%.17g",n?mn:SV_MISS); mac_set(&c->ip->rret,"r(min)",b);
                snprintf(b,sizeof b,"%.17g",n?mx:SV_MISS); mac_set(&c->ip->rret,"r(max)",b);
                snprintf(b,sizeof b,"%.17g",swx); mac_set(&c->ip->rret,"r(sum)",b);
            }
            free(xs); free(ws);
        }
    }
    free(gLo); free(gHi);
    free(vs); node_free(ifn); node_free(wn);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}

/* ---- count ------------------------------------------------------------- */
static int do_count(Cmd *c){
    /* Stata: count accepts only fweight. */
    int wrc = validate_wtype(c, WTM_FW, "count");
    if(wrc) return wrc;
    Node *ifn=NULL; const char *pe; if(c->ifexp[0]) ifn=expr_parse(c->ifexp,c->f,&pe);
    if(c->ifexp[0]&&!ifn){ tea_err("if error: %s\n", pe); return 111; }
    Node *wn=NULL; if(c->wexp[0]&&c->wtype==1) wn=expr_parse(c->wexp,c->f,&pe);
    if(c->wexp[0]&&c->wtype==1&&!wn){ node_free(ifn); tea_err("weight error: %s\n", pe); return 111; }
    EvalCtx ec={0}; ec.f=c->f; double n=0;
    for(size_t i=0;i<c->f->nobs;i++){
        if(c->in_lo>0&&(long)i+1<c->in_lo)continue;
        if(c->in_hi>0&&(long)i+1>c->in_hi)continue;
        if(ifn){ec.i=i;ec.n=(long)i+1;ec.N=(long)c->f->nobs;if(!expr_eval_bool(ifn,&ec))continue;}
        if(wn){ ec.i=i;ec.n=(long)i+1;ec.N=(long)c->f->nobs; EVal w=expr_eval(wn,&ec);
            double wv=w.is_str?SV_MISS:w.num; eval_free(&w); if(sv_is_miss(wv))continue; n+=wv; }
        else n+=1;
    }
    char b[32]; snprintf(b,sizeof b,"%.0f",n); mac_set(&c->ip->rret,"r(N)",b);
    if(!c->quiet) printf("  %.0f\n",n);
    node_free(ifn); node_free(wn); return 0;
}

/* rename, then give the xtset declaration the new names: a renamed
 * panel or time variable is still the panel or time variable */
static int do_rename(Cmd *c);
static int do_rename_ts(Cmd *c){
    int pv = c->f->ts_panel, tv = c->f->ts_time;
    int rc = do_rename(c);
    if((pv >= 0 || tv >= 0) && pv < c->f->nvar && tv < c->f->nvar) frame_ts_declare(c->f, pv, tv);
    return rc;
}

/* ---- describe ---------------------------------------------------------- */
static int do_describe(Cmd *c){
    int *vs=NULL; int nv=0;
    if(c->varlist[0]){
        nv = varlist_expand(c->f, c->varlist, &vs);
        if(nv < 0){ tea_err("describe: variable not found\n"); return 111; }
    }
    int ndisp = c->varlist[0] ? nv : c->f->nvar;
    printf("\nDataset in memory\n");
    if(c->f->data_label[0]) printf("  data label: %s\n", c->f->data_label);
    printf("  observations: %zu\n  variables:    %d%s\n",
           c->f->nobs, ndisp, c->varlist[0] ? " (filtered)" : "");
    /* describe, short: the header alone, no table of the variables */
    if(opt_present(c->options, "short") || opt_present(c->options, "s")){
        free(vs);
        char bb[32];
        snprintf(bb,sizeof bb,"%zu",c->f->nobs); mac_set(&c->ip->rret,"r(N)",bb);
        snprintf(bb,sizeof bb,"%d",c->f->nvar);  mac_set(&c->ip->rret,"r(k)",bb);
        return 0;
    }
    printf("-------------------------------------------------------------\n");
    /* name column: pad to the longest name in view (16..32) so 26-char
     * WPP names don't shove the type/format columns out of line */
    int namew = 16;
    if(c->varlist[0]){ for(int k=0;k<nv;k++){ int L=(int)strlen(c->f->vars[vs[k]].name); if(L>namew)namew=L; } }
    else { for(int i=0;i<c->f->nvar;i++){ int L=(int)strlen(c->f->vars[i].name); if(L>namew)namew=L; } }
    if(namew>32)namew=32;
    printf("%-*s %-8s %-10s %s\n",namew,"variable","type","format","label");
    if(c->varlist[0]){
        for(int k=0;k<nv;k++){ Variable*v=&c->f->vars[vs[k]];
            printf("%-*s %-8s %-10s %s\n",namew,v->name,v->type==VT_STR?"str":"double",v->format,v->vlabel);
            if(g_more_quit) break; }
    } else {
        for(int i=0;i<c->f->nvar;i++){ Variable*v=&c->f->vars[i];
            printf("%-*s %-8s %-10s %s\n",namew,v->name,v->type==VT_STR?"str":"double",v->format,v->vlabel);
            if(g_more_quit) break; }
    }
    printf("-------------------------------------------------------------\n");
    free(vs);
    { char bb[32];
      snprintf(bb,sizeof bb,"%zu",c->f->nobs); mac_set(&c->ip->rret,"r(N)",bb);
      snprintf(bb,sizeof bb,"%d",c->f->nvar);  mac_set(&c->ip->rret,"r(k)",bb); }
    return 0;
}

/* ---- drop / keep ------------------------------------------------------- */
static int do_dropkeep(Cmd *c,int keep){
    if(c->nby>0 && !(c->ifexp[0]||c->in_lo>0)){
        tea_err("%s: by: needs a condition, as in  by id: %s if _n == 1\n", c->cmd, c->cmd);
        return 198;
    }
    if(c->nby>0 && c->in_lo>0){
        tea_err("%s: in may not be combined with by\n", c->cmd);
        return 190;
    }
    if(c->ifexp[0]||c->in_lo>0){           /* observation filter */
        Node *ifn=NULL; const char *pe;
        if(c->ifexp[0]){
            ifn=expr_parse(c->ifexp,c->f,&pe);
            if(!ifn){ tea_err("if error: %s\n", pe); return 111; }
        }
        /* Decide every row first, then move rows: under by:, _n, _N and
         * subscripts count within the group, and x[_n-1] must still see
         * the row above while the condition is being evaluated.
         * (by: was ignored here before v1.6.65:  by id: keep if _n == 1
         * kept the first row of the dataset and dropped the rest.) */
        size_t N0=c->f->nobs;
        char *selv=malloc(N0?N0:1);
        { EvalCtx ec={0}; ec.f=c->f;
          size_t *glo=NULL,*ghi=NULL; int ng=1; bool by=(c->nby>0);
          if(by) ng=by_groups(c->f,c->byvars,c->nby,&glo,&ghi);
          for(int g=0; g<ng && N0; g++){
              size_t a=by?glo[g]:0, b=by?ghi[g]:N0-1;
              ec.grouped=by; ec.grp_lo=a; ec.grp_hi=b;
              accs_free(&ec.accs);
              for(size_t i=a;i<=b;i++){
                  int sel=1;
                  if(c->in_lo>0&&(long)i+1<c->in_lo)sel=0;
                  if(c->in_hi>0&&(long)i+1>c->in_hi)sel=0;
                  if(sel&&ifn){ ec.i=i; ec.n=by?(long)(i-a+1):(long)i+1;
                                ec.N=by?(long)(b-a+1):(long)N0;
                                sel=expr_eval_bool(ifn,&ec); }
                  selv[i]=(char)sel;
              }
          }
          free(glo); free(ghi);
          tsidx_free(ec.tsidx); accs_free(&ec.accs); }
        size_t w=0;
        size_t *from=malloc((N0?N0:1)*sizeof(size_t));
        for(size_t i=0;i<c->f->nobs;i++){
            int sel=selv[i];
            int survive = keep? sel : !sel;
            if(survive) from[w]=i;
            if(survive){
                if(w!=i) for(int v=0;v<c->f->nvar;v++){ Variable*V=&c->f->vars[v];
                    if(V->type==VT_NUM)V->num[w]=V->num[i]; else {free(V->str[w]);V->str[w]=V->str[i];V->str[i]=NULL;} }
                w++;
            }
            else { for(int v=0;v<c->f->nvar;v++){ Variable*V=&c->f->vars[v]; if(V->type==VT_STR){free(V->str[i]);V->str[i]=NULL;} } }
        }
        /* compact survivors. Sort order and panel/time bookkeeping survive
         * row deletion: we only removed rows in-place, so any pre-existing
         * sort is still sorted, and tsset/xtset still names valid columns.
         * (Gaps in the time variable are fine — tea's TS-op machinery is
         * gap-aware via tsidx_lookup.) */
        c->f->nobs=w; node_free(ifn); free(selv);
        if(g_frame_rows_hook) g_frame_rows_hook(c->f,from,w);
        free(from);
        if(!c->quiet)printf("(observations now %zu)\n",c->f->nobs);
        return 0;
    }
    /* variable list */
    int *vs=NULL,nv=varlist_expand(c->f,c->varlist,&vs);
    if(nv<0){tea_err("%s: variable not found\n",c->cmd);return 111;}
    /* one flag per variable (this was a 4,096-byte array on the stack,
     * written past its end by a dataset with more variables than that) */
    char *dropmask=calloc((size_t)c->f->nvar+1,1);
    for(int j=0;j<nv;j++) dropmask[vs[j]]=1;
    if(keep) for(int i=0;i<c->f->nvar;i++) dropmask[i]=!dropmask[i];
    int w=0;
    for(int i=0;i<c->f->nvar;i++){ Variable*v=&c->f->vars[i];
        if(dropmask[i]){ if(v->type==VT_STR){for(size_t r=0;r<c->f->nobs;r++)free(v->str[r]);free(v->str);} else free(v->num); }
        else c->f->vars[w++]=*v; }
    c->f->nvar=w; free(vs); free(dropmask); frame_unsort(c->f);
    return 0;
}

/* ---- rename / order / label ------------------------------------------- */
/* rename: supports several forms
 *   rename oldname newname              -- single rename
 *   rename oldpat   newpat              -- wildcard rename: each * in oldpat
 *                                          captures, replaces same-position *
 *                                          in newpat.  E.g. `rename _C* C*`
 *                                          renames _COUNTRY → COUNTRY,
 *                                          _COUNTRY_ID → COUNTRY_ID, etc.
 *
 * Wildcard rule: oldpat and newpat must contain the same number of *
 * wildcards.  Each * in oldpat is matched against zero or more chars in the
 * variable name; the captured chunks substitute the *s in newpat in order. */
static int wildcard_match_capture(const char *pat, const char *str, char caps[8][64], int *ncap){
    /* Greedy left-to-right matcher for patterns containing '*' wildcards.
     * Returns 1 on match (capturing each '*' segment), 0 otherwise.
     * Limitations: at most 8 wildcards; no '?' support (Stata's rename uses
     * '*' only).  This isn't full regex — but it's what Stata's rename does. */
    *ncap = 0;
    /* Split pattern into literal segments by '*' */
    const char *parts[16]; int part_lens[16]; int np=0;
    const char *seg = pat;
    for(const char *p=pat; ; p++){
        if(*p == '*' || *p == 0){
            if(np >= 16) return 0;
            parts[np] = seg; part_lens[np++] = (int)(p - seg);
            if(*p == 0) break;
            seg = p + 1;
        }
    }
    int n_stars = np - 1;
    if(n_stars > 8) return 0;
    /* First segment must be a prefix of str */
    if(strncmp(str, parts[0], part_lens[0]) != 0) return 0;
    const char *s_pos = str + part_lens[0];
    /* For each remaining segment, find it in str (greedy left match) and
     * capture everything between the previous position and the segment start. */
    for(int i=1; i<np; i++){
        if(part_lens[i] == 0){
            /* trailing * — captures the rest */
            if(i != np-1) return 0;     /* only allowed at the end */
            int cn = (int)strlen(s_pos);
            if(cn >= 64) return 0;
            memcpy(caps[*ncap], s_pos, cn); caps[*ncap][cn] = 0;
            (*ncap)++;
            return 1;
        }
        /* find parts[i] in s_pos */
        const char *found = strstr(s_pos, parts[i]);
        if(!found) return 0;
        /* but for the LAST segment, the match must be at the end of str */
        if(i == np-1){
            const char *last = strstr(s_pos, parts[i]);
            const char *p = last;
            while(p){ const char *q = strstr(p+1, parts[i]); if(!q) break; p = q; }
            if(!p) return 0;
            found = p;
            if(found + part_lens[i] != str + strlen(str)) return 0;
        }
        int cn = (int)(found - s_pos);
        if(cn >= 64) return 0;
        memcpy(caps[*ncap], s_pos, cn); caps[*ncap][cn] = 0;
        (*ncap)++;
        s_pos = found + part_lens[i];
    }
    return 1;
}

static int do_rename(Cmd *c){
    /* group form:  rename (a b c) (x y z)  — pairwise, all-or-nothing */
    {
        const char *p = c->varlist; while(*p==' ')p++;
        if(*p=='('){
            const char *c1 = strchr(p,')');
            const char *o2 = c1 ? strchr(c1+1,'(') : NULL;
            const char *c2 = o2 ? strchr(o2,')') : NULL;
            if(!c1 || !o2 || !c2){
                tea_err("rename: group form is rename (old...) (new...)\n"); return 198;
            }
            char olds[512], news[512];
            snprintf(olds,sizeof olds,"%.*s",(int)(c1-p-1),p+1);
            snprintf(news,sizeof news,"%.*s",(int)(c2-o2-1),o2+1);
            char *ov[64], *nv[64]; int no=0, nn=0;
            for(char *t=strtok(olds," "); t && no<64; t=strtok(NULL," ")) ov[no++]=t;
            for(char *t=strtok(news," "); t && nn<64; t=strtok(NULL," ")) nv[nn++]=t;
            if(no==0 || no!=nn){
                tea_err("rename: group lists differ in length (%d vs %d)\n",no,nn); return 198;
            }
            int idx[64];
            /* validate everything before touching anything */
            for(int k=0;k<no;k++){
                /* an old name may be abbreviated, as anywhere a variable
                 * is read: rename (totalfertilityratelivebirth) (TFR) for
                 * totalfertilityratelivebirthsperw.  (The group form took
                 * exact names only until v1.6.78.) */
                idx[k]=var_find_abbrev(c->f,ov[k]);
                if(idx[k]==-2){ tea_err("rename: %s is an ambiguous abbreviation\n",ov[k]); return 111; }
                if(idx[k]<0){ tea_err("rename: %s not found\n",ov[k]); return 111; }
            }
            for(int k=0;k<no;k++){
                int e=var_find(c->f,nv[k]);
                /* a new name may equal an old name being vacated in the same
                 * group (swap); only names surviving the rename collide */
                if(e>=0){
                    int vacated=0;
                    for(int m=0;m<no;m++) if(e==idx[m]){ vacated=1; break; }
                    if(!vacated){ tea_err("rename: %s already exists\n",nv[k]); return 110; }
                }
                for(int m=0;m<k;m++) if(!strcmp(nv[k],nv[m])){
                    tea_err("rename: duplicate new name %s\n",nv[k]); return 198; }
                { int nrc = check_new_varname(nv[k], "rename"); if(nrc) return nrc; }
            }
            for(int k=0;k<no;k++) snprintf(c->f->vars[idx[k]].name,33,"%s",nv[k]);
            frame_unsort(c->f);
            return 0;
        }
    }
    char a[128], b[128];
    if(sscanf(c->varlist, "%127s %127s", a, b) != 2){
        tea_err("rename: need old new\n"); return 198;
    }
    /* Simple case: no wildcards. */
    if(!strchr(a, '*') && !strchr(b, '*')){
        int vi = var_find_abbrev(c->f, a);
        if(vi == -2){ tea_err("rename: %s is an ambiguous abbreviation\n", a); return 111; }
        if(vi < 0){ tea_err("rename: %s not found\n", a); return 111; }
        { int nrc = check_new_varname(b, "rename"); if(nrc) return nrc; }
        if(strcmp(a, b) != 0 && var_find(c->f, b) >= 0){
            tea_err("rename: %s already exists\n", b); return 110;
        }
        snprintf(c->f->vars[vi].name, 33, "%s", b);
        return 0;
    }
    /* Wildcard case: counts of * must match. */
    int na=0, nb=0;
    for(const char *p=a; *p; p++) if(*p=='*') na++;
    for(const char *p=b; *p; p++) if(*p=='*') nb++;
    if(na != nb){
        tea_err("rename: '%s' and '%s' must have the same number of * wildcards\n", a, b);
        return 198;
    }
    /* Walk all variables; rename ones matching pattern. */
    long renamed = 0;
    for(int i=0; i<c->f->nvar; i++){
        char caps[8][64]; int ncap=0;
        if(!wildcard_match_capture(a, c->f->vars[i].name, caps, &ncap)) continue;
        /* Build new name by substituting *s in b with captures in order. */
        char newname[128]; int wo=0; int ci=0;
        for(const char *p=b; *p && wo<127; p++){
            if(*p == '*' && ci < ncap){
                int cl = (int)strlen(caps[ci++]);
                if(wo + cl > 127) cl = 127 - wo;
                memcpy(newname+wo, caps[ci-1], cl); wo += cl;
            } else {
                newname[wo++] = *p;
            }
        }
        newname[wo] = 0;
        if(!newname[0]){ tea_err("rename: '%s' would produce empty name\n", c->f->vars[i].name); return 198; }
        { int nrc = check_new_varname(newname, "rename"); if(nrc) return nrc; }
        /* Check for collision with another existing variable (other than self) */
        if(strcmp(c->f->vars[i].name, newname) != 0){
            int existing = var_find(c->f, newname);
            if(existing >= 0 && existing != i){
                tea_err("rename: target name '%s' (from '%s') already exists\n",
                        newname, c->f->vars[i].name);
                return 110;
            }
        }
        snprintf(c->f->vars[i].name, 33, "%s", newname);
        renamed++;
    }
    if(!c->quiet) printf("(renamed %ld variable%s)\n", renamed, renamed==1?"":"s");
    return 0;
}
static int do_order(Cmd *c){ int *vs=NULL,nv=varlist_expand(c->f,c->varlist,&vs);
    if(nv<0){tea_err("order: var not found\n");return 111;}
    Variable *nw=malloc(c->f->cap_var*sizeof(Variable)); int w=0;
    char *seen = calloc((size_t)c->f->nvar, 1);
    for(int j=0;j<nv;j++){ nw[w++]=c->f->vars[vs[j]]; seen[vs[j]]=1; }
    for(int i=0;i<c->f->nvar;i++) if(!seen[i]) nw[w++]=c->f->vars[i];
    free(seen); free(c->f->vars); c->f->vars=nw; free(vs); return 0; }

/* aorder [varlist] — reorder columns alphabetically.  With no varlist,
 * alphabetizes all columns.  With a varlist, alphabetizes just those and
 * leaves the rest in their existing positions.  Stata-compatible. */
static int do_aorder(Cmd *c){
    int *vs=NULL, nv;
    if(c->varlist[0]){
        nv = varlist_expand(c->f, c->varlist, &vs);
        if(nv<0){ tea_err("aorder: var not found\n"); return 111; }
    } else {
        nv = c->f->nvar;
        vs = malloc(nv*sizeof(int));
        for(int i=0;i<nv;i++) vs[i]=i;
    }
    /* sort the selected indices by variable name (case-insensitive, Stata-style) */
    for(int i=0;i<nv;i++) for(int j=i+1;j<nv;j++)
        if(strcasecmp(c->f->vars[vs[i]].name, c->f->vars[vs[j]].name) > 0){
            int t=vs[i]; vs[i]=vs[j]; vs[j]=t; }
    /* build new layout: for each existing slot, if it was in the selection,
     * fill with the next alphabetized name; otherwise keep what was there. */
    char *in_selection = calloc((size_t)c->f->nvar, 1);
    for(int j=0;j<nv;j++) in_selection[vs[j]]=1;
    Variable *nw = malloc(c->f->cap_var * sizeof(Variable));
    int next_alpha = 0;
    for(int i=0;i<c->f->nvar;i++){
        if(in_selection[i]){
            nw[i] = c->f->vars[vs[next_alpha++]];
        } else {
            nw[i] = c->f->vars[i];
        }
    }
    free(in_selection); free(c->f->vars); c->f->vars = nw;
    free(vs);
    return 0;
}

static int do_label(Cmd *c){
    char sub[16]; const char *s=c->args; while(*s==' ')s++;
    sscanf(s,"%15s",sub); s+=strlen(sub); while(*s==' ')s++;
    if(!strcmp(sub,"variable")||!strcmp(sub,"var")){ char vn[64]; sscanf(s,"%63s",vn); s+=strlen(vn);
        while(*s==' ')s++;
        /* label text: compound-quoted `"..."' (contents verbatim), plain
         * "..." with Stata's doubled-quote escape ("" = one literal "),
         * or bare text.  The old strip-trailing-quotes hack mangled
         * labels containing quotes, e.g. the escaped labels a WEO-style
         * label-generation loop writes. */
        char lbl[81]; size_t w=0;
        if(s[0]=='`' && s[1]=='"'){
            s+=2; int d=1;
            while(*s && d && w<80){
                if(s[0]=='`' && s[1]=='"'){ d++; lbl[w++]='`'; if(w<80)lbl[w++]='"'; s+=2; continue; }
                if(s[0]=='"' && s[1]=='\''){ d--; if(d){ lbl[w++]='"'; if(w<80)lbl[w++]='\''; } s+=2; continue; }
                lbl[w++]=*s++;
            }
        } else if(s[0]=='"'){
            s++;
            while(*s && w<80){
                if(s[0]=='"' && s[1]=='"'){ lbl[w++]='"'; s+=2; continue; }
                if(s[0]=='"') break;
                lbl[w++]=*s++;
            }
        } else {
            while(*s && w<80) lbl[w++]=*s++;
            while(w>0 && lbl[w-1]==' ') w--;
        }
        lbl[w]=0;
        int vi=var_find(c->f,vn); if(vi<0){tea_err("label: %s not found\n",vn);return 111;}
        snprintf(c->f->vars[vi].vlabel,81,"%s",lbl); return 0; }
    if(!strcmp(sub,"define")){           /* label define name # "txt" # "txt" ... [, replace|modify|add] */
        char nm[33]; sscanf(s,"%32s",nm); s+=strlen(nm); while(*s==' ')s++;
        /* replace: start the set afresh; modify, add: keep what is there.
         * Without one of them a set that exists is an error, as in Stata
         * (tea merged into it, and refused the options, until v1.6.78). */
        int o_rep = opt_present(c->options,"replace"), o_mod = opt_present(c->options,"modify"),
            o_add = opt_present(c->options,"add");
        VLabel *L=vlabel_get(c->ws,nm);
        if(L && L->items && !o_rep && !o_mod && !o_add){
            tea_err("label define: %s already defined (use the replace, modify or add option)\n", nm);
            return 110;
        }
        if(L && o_rep){
            for(VLItem *it=L->items; it; ){ VLItem *nx=it->next; free(it->txt); free(it); it=nx; }
            L->items=NULL;
        }
        if(!L) L=vlabel_ensure(c->ws,nm);
        while(*s){ while(*s==' ')s++; if(!*s)break;
            char *e; double v=strtod(s,&e); if(e==s)break; s=e; while(*s==' ')s++;
            if(*s=='"'){ s++; char txt[256]; int n=0;
                while(*s&&*s!='"'&&n<255)txt[n++]=*s++; txt[n]=0; if(*s=='"')s++;
                vlabel_put(L,v,txt); }
        }
        return 0; }
    if(!strcmp(sub,"values")){           /* label values varlist lblname */
        char rest[1024]; snprintf(rest,sizeof rest,"%s",s);
        /* last token is the label name (or . to clear) */
        char *sp=NULL; char *toks[64]; int nt=0;
        for(char *t=strtok_r(rest," ",&sp);t&&nt<64;t=strtok_r(NULL," ",&sp))toks[nt++]=t;
        if(nt<2){ tea_err("label values: need varlist and label name\n"); return 198; }
        const char *lname=toks[nt-1];
        for(int k=0;k<nt-1;k++){ int vi=var_find(c->f,toks[k]);
            if(vi<0){ tea_err("label values: %s not found\n",toks[k]); return 111; }
            if(!strcmp(lname,".")) c->f->vars[vi].vallab[0]=0;
            else snprintf(c->f->vars[vi].vallab,33,"%s",lname); }
        return 0; }
    if(!strcmp(sub,"list")){             /* label list [name] */
        char nm[33]=""; sscanf(s,"%32s",nm);
        for(VLabel *L=c->ws->vlabels;L;L=L->next){ if(nm[0]&&strcmp(L->name,nm))continue;
            printf("%s:\n",L->name);
            for(VLItem *it=L->items;it;it=it->next) printf("%11g %s\n",it->val,it->txt); }
        return 0; }
    if(!strcmp(sub,"data")){             /* label data "text" — frame dataset label */
        /* skip optional opening quote and trailing whitespace/quote */
        while(*s==' '||*s=='"')s++;
        char lbl[81]; snprintf(lbl,sizeof lbl,"%s",s);
        for(int i=(int)strlen(lbl)-1;i>=0&&(lbl[i]=='"'||lbl[i]==' '||lbl[i]=='\n');i--)lbl[i]=0;
        snprintf(c->f->data_label, sizeof c->f->data_label, "%s", lbl);
        return 0;
    }
    if(!strcmp(sub,"drop")||!strcmp(sub,"dir")) return 0;
    return 0;
}
/* format varlist %fmt  |  format %fmt varlist
 * The format is the word that begins with %: the last one, or the
 * first.  (Until v1.6.106 the command read two words: `format x y %9.2f'
 * gave x the "format" y, without a word, and left y alone.) */
static int do_format(Cmd *c){
    char buf[2048]; snprintf(buf, sizeof buf, "%s", c->varlist);
    char *tok[256]; int nt = 0;
    for(char *t = strtok(buf, " \t"); t && nt < 256; t = strtok(NULL, " \t")) tok[nt++] = t;
    if(nt < 2){ tea_err("format: a list of variables and a format:  format x y %%9.2f\n"); return 198; }
    int fi = tok[nt-1][0] == '%' ? nt-1 : (tok[0][0] == '%' ? 0 : -1);
    if(fi < 0){ tea_err("format: no format given (it begins with %%):  format x y %%9.2f\n"); return 198; }
    const char *fmt = tok[fi];
    for(int i = 0; i < nt; i++) if(i != fi && tok[i][0] == '%'){
        tea_err("format: two formats given (%s and %s)\n", fmt, tok[i]); return 198; }
    if(strlen(fmt) > 32 || strlen(fmt) < 2){ tea_err("format: %s: invalid format\n", fmt); return 120; }
    char vl[2048] = ""; size_t w = 0;
    for(int i = 0; i < nt; i++) if(i != fi){
        int nw = snprintf(vl + w, sizeof vl - w, "%s%s", w ? " " : "", tok[i]);
        if(nw < 0 || (size_t)nw >= sizeof vl - w) break;
        w += (size_t)nw;
    }
    int *vs=NULL,nv=varlist_expand(c->f,vl,&vs);
    /* SILENT NO-OP GUARD: nv=-1 must not fall through the loop unnoticed */
    if(nv<0){ tea_err("format: variable not found\n"); return 111; }
    for(int i=0;i<nv;i++) snprintf(c->f->vars[vs[i]].format,33,"%s",fmt);
    free(vs); return 0; }

/* ---- sort / gsort ------------------------------------------------------ */
static int do_sort(Cmd *c){ int *vs=NULL,nv=varlist_expand(c->f,c->varlist,&vs);
    if(nv<0){tea_err("sort: var not found\n");return 111;}
    frame_physical_sort(c->f,vs,nv,NULL); free(vs); return 0; }
static int do_gsort(Cmd *c){
    int keys[64],desc[64],nk=0; char buf[512]; snprintf(buf,sizeof buf,"%s",c->varlist);
    char *sv=NULL;
    for(char *t=strtok_r(buf," ",&sv);t&&nk<64;t=strtok_r(NULL," ",&sv)){
        int d=0; if(*t=='-'){d=1;t++;} else if(*t=='+')t++;
        int vi=var_find(c->f,t); if(vi<0){tea_err("gsort: %s?\n",t);free(NULL);return 111;}
        keys[nk]=vi; desc[nk]=d; nk++; }
    frame_physical_sort(c->f,keys,nk,desc); return 0; }

/* ---- tabulate (one-way and two-way) ------------------------------------
 * tabulate v1 [v2] [if] [in] [weight] [, options]
 *
 * One variable: its values with frequency, percent and cumulative
 * percent.  Two: the table of counts with row and column totals.
 *
 *   missing          treat missing values as a category
 *   nolabel          show numeric codes, not value labels
 *   sort             one-way: most frequent first
 *   generate(stub)   one-way: indicator variables stub1, stub2, ...
 *   chi2 lrchi2 V    two-way: Pearson and likelihood-ratio chi-squared,
 *                    Cramer's V
 *   row column cell  two-way: percentages of the row, column or table
 *   nofreq           two-way: leave the counts out
 *
 * Values are ordered as numbers (1, 2, 10) or as strings; missing
 * values come last.  Stored: r(N), r(r), and for two variables r(c),
 * r(chi2), r(p), r(chi2_lr), r(p_lr), r(CramersV).
 * fweights are counts; aweights are scaled to add up to the number of
 * observations. */
typedef struct { int miss; double num; const char *str; size_t row; } TabKey;

static int tabkey_cmp(const void *pa, const void *pb){
    const TabKey *a = pa, *b = pb;
    if(a->str || b->str) return strcmp(a->str ? a->str : "", b->str ? b->str : "");
    if(a->miss != b->miss) return a->miss - b->miss;
    return (a->num > b->num) - (a->num < b->num);
}

/* the level of row i of v; returns 0 when the value is missing */
static int tabkey_of(const Variable *v, size_t i, TabKey *k){
    k->row = i; k->str = NULL; k->num = 0; k->miss = 0;
    if(v->type == VT_STR){
        k->str = v->str[i] ? v->str[i] : "";
        return k->str[0] != 0;
    }
    k->num = v->num[i];
    if(sv_is_miss(k->num)){ k->miss = 1 + sv_miss_code(k->num); k->num = 0; return 0; }
    return 1;
}

/* sorted distinct levels of keys[0..n) -> malloc'd array, count in *nl */
static TabKey *tab_levels(const TabKey *keys, size_t n, int *nl){
    TabKey *s = malloc((n ? n : 1) * sizeof *s);
    memcpy(s, keys, n * sizeof *s);
    qsort(s, n, sizeof *s, tabkey_cmp);
    size_t u = 0;
    for(size_t i = 0; i < n; i++)
        if(u == 0 || tabkey_cmp(&s[u-1], &s[i]) != 0) s[u++] = s[i];
    *nl = (int)u;
    return s;
}

static int tab_find(const TabKey *lv, int nl, const TabKey *k){
    int lo = 0, hi = nl - 1;
    while(lo <= hi){
        int mid = (lo + hi) / 2;
        int cmpv = tabkey_cmp(&lv[mid], k);
        if(cmpv == 0) return mid;
        if(cmpv < 0) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

static void tab_label(Variable *v, const TabKey *k, int nolabel, char *out, size_t n){
    if(v->type == VT_STR){ snprintf(out, n, "%s", k->str ? k->str : ""); return; }
    if(nolabel && !k->miss){
        char save[33]; memcpy(save, v->vallab, sizeof save);
        v->vallab[0] = 0;
        fmt_cell(v, k->row, out, n);
        memcpy(v->vallab, save, sizeof save);
        return;
    }
    fmt_cell(v, k->row, out, n);
}

/* a label cut to w display columns, "..." marking the cut */
static void tab_fit(const char *key, int w, char *buf, size_t sz){
    if(u8width(key) <= w){ snprintf(buf, sz, "%s", key); return; }
    int bytes = 0, cols = 0;
    for(const unsigned char *p = (const unsigned char *)key; *p; p++){
        if((*p & 0xC0) != 0x80){ if(cols == w - 3) break; cols++; }
        bytes++;
    }
    snprintf(buf, sz, "%.*s...", bytes, key);
}

static void tab_count(double x, int whole, char *out, size_t n){
    if(whole) snprintf(out, n, "%.0f", x);
    else      snprintf(out, n, "%.4f", x);
}

static void tab_setr(Cmd *c, const char *name, double x){
    char b[40];
    if(x == floor(x) && fabs(x) < 1e15) snprintf(b, sizeof b, "%.0f", x);
    else snprintf(b, sizeof b, "%.17g", x);
    mac_set(&c->ip->rret, name, b);
}

static int do_tabulate(Cmd *c){
    /* fweights and aweights; iweights and pweights are refused */
    int wrc = validate_wtype(c, WTM_FW|WTM_AW, "tabulate");
    if(wrc) return wrc;
    int *vs = NULL, nv;
    int n_temps = 0;
    const char *vlerr = NULL;
    nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    if(nv < 1){ tea_err("tabulate: %s\n", vlerr ? vlerr : "need a variable"); free(vs);
                tsop_drop_temps(c->f, n_temps); return nv < 0 ? 111 : 198; }
    if(nv > 2){
        tea_err("tabulate: one or two variables (got %d); for a table of each variable use tab1\n", nv);
        free(vs); tsop_drop_temps(c->f, n_temps); return 103; }
    int two = nv == 2;
    int o_missing = opt_present(c->options, "missing");
    int o_nolabel = opt_present(c->options, "nolabel");
    int o_sort    = opt_present(c->options, "sort");
    int o_chi2    = opt_present(c->options, "chi2");
    int o_lr      = opt_present(c->options, "lrchi2");
    int o_V       = opt_present(c->options, "V");
    int o_row     = opt_present(c->options, "row");
    int o_col     = opt_present(c->options, "column") || opt_present(c->options, "col");
    int o_cell    = opt_present(c->options, "cell");
    int o_nofreq  = opt_present(c->options, "nofreq");
    char gstub[33] = ""; int o_gen = opt_value(c->options, "generate", gstub, sizeof gstub)
                                  || opt_value(c->options, "gen", gstub, sizeof gstub);
    #define TAB_FAIL(rc_) do{ free(vs); tsop_drop_temps(c->f, n_temps); return (rc_); }while(0)
    if(!two && (o_chi2 || o_lr || o_V || o_row || o_col || o_cell || o_nofreq)){
        tea_err("tabulate: chi2, lrchi2, V, row, column, cell and nofreq need two variables\n");
        TAB_FAIL(198); }
    if(two && (o_sort || o_gen)){
        tea_err("tabulate: sort and generate() go with one variable\n");
        TAB_FAIL(198); }
    if(o_gen && n_temps){
        tea_err("tabulate: generate() needs a plain variable\n");
        TAB_FAIL(198); }

    char *used = NULL;
    { int src = rows_selected(c, &used); if(src) TAB_FAIL(src); }
    const char *pe = NULL;
    Node *wn = NULL; if(c->wexp[0]) wn = expr_parse(c->wexp, c->f, &pe);
    if(c->wexp[0] && !wn){ tea_err("weight error: %s\n", pe); free(used); TAB_FAIL(111); }

    size_t N = c->f->nobs;
    Variable *v1 = &c->f->vars[vs[0]], *v2 = two ? &c->f->vars[vs[1]] : NULL;
    TabKey *k1 = malloc((N ? N : 1) * sizeof *k1);
    TabKey *k2 = two ? malloc((N ? N : 1) * sizeof *k2) : NULL;
    double *wt = malloc((N ? N : 1) * sizeof *wt);
    size_t n = 0; double sumw = 0; int whole = 1;
    EvalCtx ec = {0}; ec.f = c->f;
    for(size_t i = 0; i < N; i++){
        if(!used[i]) continue;
        double w = 1.0;
        if(wn){ ec.i = i; ec.n = (long)i + 1; ec.N = (long)N; EVal wv = expr_eval(wn, &ec);
            w = wv.is_str ? SV_MISS : wv.num; eval_free(&wv);
            if(sv_is_miss(w) || w <= 0) continue; }
        TabKey a, b;
        int ok = tabkey_of(v1, i, &a);
        if(!ok && !o_missing) continue;
        if(two){ ok = tabkey_of(v2, i, &b); if(!ok && !o_missing) continue; k2[n] = b; }
        k1[n] = a; wt[n] = w; sumw += w; n++;
    }
    node_free(wn); tsidx_free(ec.tsidx); accs_free(&ec.accs);
    free(used);
    if(c->wtype == 2 && sumw > 0){            /* aweights add up to the number of rows */
        double sc = (double)n / sumw;
        for(size_t i = 0; i < n; i++) wt[i] *= sc;
    }
    for(size_t i = 0; i < n; i++) if(wt[i] != floor(wt[i])){ whole = 0; break; }
    if(n == 0){
        printf("no observations\n");
        tab_setr(c, "r(N)", 0); tab_setr(c, "r(r)", 0); if(two) tab_setr(c, "r(c)", 0);
        free(k1); free(k2); free(wt); TAB_FAIL(0);
    }

    int R = 0, C = 1;
    TabKey *lv1 = tab_levels(k1, n, &R);
    TabKey *lv2 = two ? tab_levels(k2, n, &C) : NULL;
    double *cnt = calloc((size_t)R * (size_t)C, sizeof *cnt);
    double *rtot = calloc((size_t)R, sizeof *rtot), *ctot = calloc((size_t)C, sizeof *ctot);
    double tot = 0;
    for(size_t i = 0; i < n; i++){
        int r = tab_find(lv1, R, &k1[i]);
        int q = two ? tab_find(lv2, C, &k2[i]) : 0;
        cnt[(size_t)r * C + q] += wt[i];
        rtot[r] += wt[i]; ctot[q] += wt[i]; tot += wt[i];
    }

    if(!two){
        /* generate(): the new names must be free, before anything is shown */
        if(o_gen){
            for(int r = 0; r < R; r++){
                char nm[64]; snprintf(nm, sizeof nm, "%s%d", gstub, r + 1);
                if(strlen(nm) > 32 || var_find(c->f, nm) >= 0){
                    tea_err("tabulate: %s %s\n", nm, strlen(nm) > 32 ? "is too long a name" : "already defined");
                    free(lv1); free(cnt); free(rtot); free(ctot); free(k1); free(wt);
                    TAB_FAIL(110); }
            }
        }
        int *ord = malloc((size_t)R * sizeof *ord);
        for(int r = 0; r < R; r++) ord[r] = r;
        if(o_sort)                         /* most frequent first; ties keep value order */
            for(int a = 1; a < R; a++){ int x = ord[a], b = a;
                while(b > 0 && rtot[ord[b-1]] < rtot[x]){ ord[b] = ord[b-1]; b--; } ord[b] = x; }
        int w = u8width(v1->name);
        if(w < 12) w = 12;
        for(int r = 0; r < R; r++){ char lb[300]; tab_label(v1, &lv1[r], o_nolabel, lb, sizeof lb);
            int kw = u8width(lb); if(kw > w) w = kw; }
        if(w > 60) w = 60;
        if(!c->quiet){
            printf("\n%*s |      Freq.     Percent        Cum.\n", u8pad(v1->name, w), v1->name);
            for(int i = 0; i < w + 1; i++) putchar('-'); printf("+-----------------------------------\n");
            double cum = 0;
            for(int a = 0; a < R; a++){
                int r = ord[a];
                char lb[300], shown[320], cb[40];
                tab_label(v1, &lv1[r], o_nolabel, lb, sizeof lb); tab_fit(lb, w, shown, sizeof shown);
                tab_count(rtot[r], whole, cb, sizeof cb);
                cum += rtot[r];
                printf("%*s | %10s  %10.2f  %10.2f\n", u8pad(shown, w), shown, cb,
                       100.0 * rtot[r] / tot, 100.0 * cum / tot);
            }
            for(int i = 0; i < w + 1; i++) putchar('-'); printf("+-----------------------------------\n");
            char cb[40]; tab_count(tot, whole, cb, sizeof cb);
            printf("%*s | %10s  %10.2f\n", w, "Total", cb, 100.0);
        }
        free(ord);
        tab_setr(c, "r(N)", tot); tab_setr(c, "r(r)", R);

        if(o_gen){
            /* stub1.. in value order; missing where the variable is,
             * unless missing values are a category */
            int vi0 = vs[0];
            for(int r = 0; r < R; r++){
                char nm[64]; snprintf(nm, sizeof nm, "%s%d", gstub, r + 1);
                Variable *g = var_add(c->f, nm, VT_NUM);
                Variable *src = &c->f->vars[vi0];
                char lb[300]; tab_label(src, &lv1[r], 1, lb, sizeof lb);
                snprintf(g->vlabel, sizeof g->vlabel, "%s==%s", src->name, lb);
                for(size_t i = 0; i < N; i++){
                    TabKey a; int ok = tabkey_of(src, i, &a);
                    if(!ok && !o_missing){ g->num[i] = SV_MISS; continue; }
                    g->num[i] = tabkey_cmp(&a, &lv1[r]) == 0 ? 1.0 : 0.0;
                }
            }
        }
        free(lv1); free(cnt); free(rtot); free(ctot); free(k1); free(wt);
        TAB_FAIL(0);
    }

    /* ---- two-way ---- */
    double chi2 = 0, lr = 0;
    for(int r = 0; r < R; r++) for(int q = 0; q < C; q++){
        double E = rtot[r] * ctot[q] / tot, O = cnt[(size_t)r * C + q];
        if(E > 0){ chi2 += (O - E) * (O - E) / E; if(O > 0) lr += 2.0 * O * log(O / E); }
    }
    int df = (R - 1) * (C - 1);
    int mn = (R < C ? R : C) - 1;
    double V = SV_MISS;
    if(mn > 0 && tot > 0){
        if(R == 2 && C == 2){          /* signed for a 2 x 2 table */
            double den = sqrt(rtot[0] * rtot[1] * ctot[0] * ctot[1]);
            V = den > 0 ? (cnt[0] * cnt[3] - cnt[1] * cnt[2]) / den : SV_MISS;
        } else V = sqrt(chi2 / (tot * mn));
    }

    if(!c->quiet){
        int w = u8width(v1->name);
        if(w < 10) w = 10;
        for(int r = 0; r < R; r++){ char lb[300]; tab_label(v1, &lv1[r], o_nolabel, lb, sizeof lb);
            int kw = u8width(lb); if(kw > w) w = kw; }
        if(w > 30) w = 30;
        int cw = 9;
        for(int q = 0; q < C; q++){ char lb[300]; tab_label(v2, &lv2[q], o_nolabel, lb, sizeof lb);
            int kw = u8width(lb); if(kw > cw) cw = kw; }
        { char cb[40]; tab_count(tot, whole, cb, sizeof cb); if((int)strlen(cb) > cw) cw = (int)strlen(cb); }
        if(cw > 16) cw = 16;
        int nstat = (o_nofreq ? 0 : 1) + (o_row ? 1 : 0) + (o_col ? 1 : 0) + (o_cell ? 1 : 0);
        if(nstat == 0){
            tea_err("tabulate: nofreq leaves nothing to show; add row, column or cell\n");
            free(lv1); free(lv2); free(cnt); free(rtot); free(ctot); free(k1); free(k2); free(wt);
            TAB_FAIL(198);
        }
        if(nstat > 1 || o_nofreq){
            printf("\nEach cell:");
            const char *sep = " ";
            if(!o_nofreq){ printf("%sfrequency", sep); sep = ", "; }
            if(o_row){ printf("%srow percentage", sep); sep = ", "; }
            if(o_col){ printf("%scolumn percentage", sep); sep = ", "; }
            if(o_cell){ printf("%scell percentage", sep); }
            printf("\n");
        }
        #define TAB_RULE() do{ for(int i_ = 0; i_ < w + 1; i_++) putchar('-'); putchar('+'); \
            for(int i_ = 0; i_ < C * (cw + 1) + 1; i_++) putchar('-'); putchar('+'); \
            for(int i_ = 0; i_ < cw + 2; i_++) putchar('-'); putchar('\n'); }while(0)
        printf("\n%*s | %s\n", w, "", v2->name);
        printf("%*s |", u8pad(v1->name, w), v1->name);
        for(int q = 0; q < C; q++){ char lb[300], shown[320];
            tab_label(v2, &lv2[q], o_nolabel, lb, sizeof lb); tab_fit(lb, cw, shown, sizeof shown);
            printf(" %*s", u8pad(shown, cw), shown); }
        printf(" | %*s\n", cw, "Total");
        TAB_RULE();
        for(int r = 0; r <= R; r++){
            /* r == R is the Total row */
            char lb[300], shown[320];
            if(r < R){ tab_label(v1, &lv1[r], o_nolabel, lb, sizeof lb); tab_fit(lb, w, shown, sizeof shown); }
            else snprintf(shown, sizeof shown, "Total");
            if(r == R) TAB_RULE();
            int line = 0;
            for(int st = 0; st < 4; st++){
                if(st == 0 && o_nofreq) continue;
                if(st == 1 && !o_row) continue;
                if(st == 2 && !o_col) continue;
                if(st == 3 && !o_cell) continue;
                printf("%*s |", u8pad(line ? "" : shown, w), line ? "" : shown);
                for(int q = 0; q <= C; q++){
                    double O = r < R ? (q < C ? cnt[(size_t)r * C + q] : rtot[r])
                                     : (q < C ? ctot[q] : tot);
                    double rt = r < R ? rtot[r] : tot, ct = q < C ? ctot[q] : tot;
                    char cb[40];
                    if(st == 0) tab_count(O, whole, cb, sizeof cb);
                    else snprintf(cb, sizeof cb, "%.2f",
                                  st == 1 ? (rt > 0 ? 100.0 * O / rt : 0)
                                : st == 2 ? (ct > 0 ? 100.0 * O / ct : 0)
                                :           100.0 * O / tot);
                    if(q == C) printf(" |");
                    printf(" %*s", cw, cb);
                }
                printf("\n");
                line++;
            }
            if(nstat > 1 && r < R - 1) TAB_RULE();
        }
        #undef TAB_RULE
        if(o_chi2 || o_lr || o_V) printf("\n");
        if(o_chi2) printf("%26s chi2(%d) = %10.4f   Pr = %.3f\n", "Pearson", df, chi2,
                          df > 0 ? tea_pval_chi2(chi2, df) : 1.0);
        if(o_lr)   printf("%26s chi2(%d) = %10.4f   Pr = %.3f\n", "Likelihood-ratio", df, lr,
                          df > 0 ? tea_pval_chi2(lr, df) : 1.0);
        if(o_V && !sv_is_miss(V)) printf("%26s        = %10.4f\n", "Cramer's V", V);
    }
    tab_setr(c, "r(N)", tot); tab_setr(c, "r(r)", R); tab_setr(c, "r(c)", C);
    if(o_chi2 && df > 0){ tab_setr(c, "r(chi2)", chi2); tab_setr(c, "r(p)", tea_pval_chi2(chi2, df)); }
    if(o_lr && df > 0){ tab_setr(c, "r(chi2_lr)", lr); tab_setr(c, "r(p_lr)", tea_pval_chi2(lr, df)); }
    if(o_V && !sv_is_miss(V)) tab_setr(c, "r(CramersV)", V);

    free(lv1); free(lv2); free(cnt); free(rtot); free(ctot); free(k1); free(k2); free(wt);
    TAB_FAIL(0);
    #undef TAB_FAIL
}

/* tab1 v1 v2 ...: a one-way table of each variable */
static int do_tab1(Cmd *c){
    int *vs = NULL, n_temps = 0; const char *vlerr = NULL;
    int nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    if(nv < 1){ tea_err("tab1: %s\n", vlerr ? vlerr : "need a variable"); free(vs);
                tsop_drop_temps(c->f, n_temps); return nv < 0 ? 111 : 198; }
    if(n_temps){ tea_err("tab1: plain variables only\n"); free(vs);
                 tsop_drop_temps(c->f, n_temps); return 198; }
    int rc = 0;
    for(int j = 0; j < nv && !rc; j++){
        Cmd cc = *c;
        snprintf(cc.varlist, sizeof cc.varlist, "%s", c->f->vars[vs[j]].name);
        printf("\n-> tabulation of %s\n", cc.varlist);
        rc = do_tabulate(&cc);
    }
    free(vs);
    return rc;
}

/* ---- tabstat ----------------------------------------------------------- */
/* tabstat varlist [if] [in], statistics(stat1 stat2 ...) [by(groupvar)]
 *                            [columns(statistics|variables)]
 *
 * A compact stat-by-variable (or variable-by-stat) table.  Heavily used by
 * Stata users — much more compact than `summarize` for many vars.
 *
 * Stats supported: mean, sd, var, cv, min, max, range, sum, count, n,
 * median, p1, p5, p10, p25, p50, p75, p90, p95, p99, iqr.
 */
typedef struct { const char *name; const char *header; } TabstatStat;
static const TabstatStat g_tabstat_stats[] = {
    {"mean",   "mean"},
    {"sd",     "sd"},
    {"var",    "variance"},
    {"cv",     "cv"},
    {"min",    "min"},
    {"max",    "max"},
    {"range",  "range"},
    {"sum",    "sum"},
    {"count",  "N"},
    {"n",      "N"},
    {"median", "p50"},
    {"p1",     "p1"},
    {"p5",     "p5"},
    {"p10",    "p10"},
    {"p25",    "p25"},
    {"p50",    "p50"},
    {"p75",    "p75"},
    {"p90",    "p90"},
    {"p95",    "p95"},
    {"p99",    "p99"},
    {"iqr",    "iqr"},
    {NULL, NULL}
};
/* Compute a single statistic over an already-collected, sorted value buffer.
 * Returns SV_MISS if the stat is undefined for the data. */
static double tabstat_compute(const char *stat, const double *xs, size_t nx, double mean, double sd){
    /* no observations: the count and the sum are 0, the rest missing
     * (the count was shown as missing until v1.6.79) */
    if(nx == 0) return (!strcmp(stat,"count") || !strcmp(stat,"n") || !strcmp(stat,"sum")) ? 0.0 : SV_MISS;
    if(!strcmp(stat,"mean"))   return mean;
    if(!strcmp(stat,"sd"))     return sd;
    if(!strcmp(stat,"var"))    return sv_is_miss(sd) ? SV_MISS : sd*sd;
    if(!strcmp(stat,"cv"))     return (sv_is_miss(sd) || mean==0) ? SV_MISS : sd/mean;
    if(!strcmp(stat,"min"))    return xs[0];
    if(!strcmp(stat,"max"))    return xs[nx-1];
    if(!strcmp(stat,"range"))  return xs[nx-1] - xs[0];
    if(!strcmp(stat,"sum"))    return mean * (double)nx;
    if(!strcmp(stat,"count") || !strcmp(stat,"n")) return (double)nx;
    /* percentile group */
    double pct = -1;
    if(!strcmp(stat,"median") || !strcmp(stat,"p50")) pct = 50;
    else if(!strcmp(stat,"p1"))  pct = 1;
    else if(!strcmp(stat,"p5"))  pct = 5;
    else if(!strcmp(stat,"p10")) pct = 10;
    else if(!strcmp(stat,"p25")) pct = 25;
    else if(!strcmp(stat,"p75")) pct = 75;
    else if(!strcmp(stat,"p90")) pct = 90;
    else if(!strcmp(stat,"p95")) pct = 95;
    else if(!strcmp(stat,"p99")) pct = 99;
    if(pct > 0) return pctile_sorted(xs, NULL, nx, pct);
    if(!strcmp(stat,"iqr"))
        return pctile_sorted(xs, NULL, nx, 75) - pctile_sorted(xs, NULL, nx, 25);
    return SV_MISS;
}

/* ---- tabstat ----------------------------------------------------------- *
 *
 * Stata: `tabstat varlist [if] [in] [weight] [, statistics(stat ...) by(g) columns(stats|variables)]`
 *
 * Compact statistics tables, more flexible than `summarize` for
 * producing one's preferred set of stats per variable (means, percentiles,
 * counts, etc.).  Stat keywords: n, mean, sum, sd, variance, min, max,
 * range, p1..p99, median, iqr.
 *
 * by(group) produces a row per group; columns(variables) transposes
 * so variables are columns instead of rows.
 */
static int do_tabstat(Cmd *c){
    int *vs=NULL,nv;
    int n_temps = 0;
    const char *vlerr = NULL;
    if(c->varlist[0]) nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    else { tea_err("tabstat: varlist required\n"); return 198; }
    if(nv<0){ tea_err("tabstat: %s\n", vlerr ? vlerr : "variable not found"); free(vs); return 111; }
    /* explicit-string check, matching summarize's contract */
    bool has_wildcard = strpbrk(c->varlist, "*?") != NULL;
    if(!has_wildcard){
        for(int j=0;j<nv;j++){
            Variable *v = &c->f->vars[vs[j]];
            if(v->type != VT_NUM){
                tea_err("tabstat: %s is a string variable (cannot compute statistics)\n", v->name);
                free(vs); tsop_drop_temps(c->f, n_temps); return 109;
            }
        }
    }
    /* parse statistics() option; default = mean */
    char statsopt[512]=""; opt_value(c->options,"statistics",statsopt,sizeof statsopt);
    if(!statsopt[0]) opt_value(c->options,"stats",statsopt,sizeof statsopt);
    if(!statsopt[0]) snprintf(statsopt,sizeof statsopt,"mean");
    /* strip any surrounding parens left over */
    if(statsopt[0]=='(' || statsopt[0]=='"'){
        char *e = strrchr(statsopt, statsopt[0]=='('?')':'"');
        if(e>statsopt) *e = 0;
        memmove(statsopt, statsopt+1, strlen(statsopt+1)+1);
    }
    /* tokenize */
    char statnames[16][32]; int nstats=0;
    { char buf[512]; snprintf(buf,sizeof buf,"%s",statsopt);
      char *sv=NULL;
      for(char *t=strtok_r(buf," ,",&sv); t && nstats<16; t=strtok_r(NULL," ,",&sv)){
        /* validate */
        int ok=0;
        for(int i=0; g_tabstat_stats[i].name; i++)
            if(!strcmp(g_tabstat_stats[i].name, t)){ ok=1; break; }
        if(!ok){ tea_err("tabstat: unknown statistic '%s'\n", t); free(vs); tsop_drop_temps(c->f, n_temps); return 198; }
        snprintf(statnames[nstats++],32,"%s",t);
      }
    }
    /* format(%5.2f): Stata's cell format override.  Validate it is a
     * printf-safe numeric format — an arbitrary string reaching snprintf
     * as a format is undefined behavior. */
    char cellfmt[16]="";
    { char fb[24]=""; if(opt_value(c->options,"format",fb,sizeof fb)){
        unquote_str(fb);
        size_t L=strlen(fb); char last = L? fb[L-1] : 0;
        int body_ok = (fb[0]=='%');
        for(size_t q=1; body_ok && q+1<L; q++)
            if(!isdigit((unsigned char)fb[q]) && fb[q]!='.') body_ok=0;
        if(!body_ok || !strchr("fgeFGE", last) || L>=sizeof cellfmt){
            tea_err("tabstat: format() must be a numeric display format like %%9.2f or %%10.4g\n");
            free(vs); tsop_drop_temps(c->f, n_temps); return 198;
        }
        snprintf(cellfmt,sizeof cellfmt,"%s",fb);
    } }
    /* parse by() option */
    char byopt[64]=""; opt_value(c->options,"by",byopt,sizeof byopt);
    int byvar = -1;
    if(byopt[0]){ byvar = var_find(c->f, byopt);
        if(byvar < 0){ tea_err("tabstat: by() variable %s not found\n",byopt); free(vs); tsop_drop_temps(c->f, n_temps); return 111; }
    }
    /* columns(statistics|variables) controls table orientation.
     *
     * Per the Stata manual: 'columns(variables) is the default when more
     * than one variable is specified'.  With a single variable, the
     * statistics-as-columns layout reads more naturally; with multiple,
     * variables-as-columns is more compact. */
    char colopt[32]=""; opt_value(c->options,"columns",colopt,sizeof colopt);
    int cols_are_stats = (nv == 1);
    if(colopt[0]){
        if(!strncmp(colopt,"var",3)) cols_are_stats = 0;
        else if(!strncmp(colopt,"stat",4)) cols_are_stats = 1;
        else { tea_err("tabstat: columns() must be 'statistics' or 'variables'\n"); free(vs); tsop_drop_temps(c->f, n_temps); return 198; }
    }
    Node *ifn=NULL; const char *pe; if(c->ifexp[0]) ifn=expr_parse(c->ifexp,c->f,&pe);
    if(c->ifexp[0]&&!ifn){ tea_err("if error: %s\n", pe); free(vs); tsop_drop_temps(c->f, n_temps); return 111; }
    EvalCtx ec={0}; ec.f=c->f;
    /* set up by-groups (if by() given, sort first then walk groups) */
    int gcnt = 1;
    size_t *gLo=NULL, *gHi=NULL;
    int saved_byvars[1] = {byvar};
    if(byvar >= 0){
        frame_physical_sort(c->f, saved_byvars, 1, NULL);
        gcnt = by_groups(c->f, saved_byvars, 1, &gLo, &gHi);
    }
    /* For each group, compute all (stat × var) cells, then render.
     * `header_printed` tracks whether we've emitted the "Summary statistics:"
     * banner + table column-header yet.  We can't gate that on g==0 because
     * the first few groups may get skipped via the if/in filter. */
    bool header_printed = false;
    for(int g=0; g<gcnt; g++){
        size_t r_a = byvar>=0 ? gLo[g] : 0;
        size_t r_b = byvar>=0 ? gHi[g] : (c->f->nobs? c->f->nobs-1 : 0);
        /* Count how many rows in this group pass if/in filters.  If none do,
         * skip the entire group — otherwise the user gets a row of dots for
         * every excluded by-value, which is unhelpful.  Stata's tabstat
         * silently omits empty groups. */
        long group_n = 0;
        for(size_t i=r_a; i<=r_b; i++){
            if(c->in_lo>0 && (long)i+1<c->in_lo) continue;
            if(c->in_hi>0 && (long)i+1>c->in_hi) continue;
            if(ifn){ ec.i=i; ec.n=(long)i+1; ec.N=(long)c->f->nobs;
                if(!expr_eval_bool(ifn,&ec)) continue; }
            group_n++;
        }
        if(group_n == 0 && byvar >= 0) continue;
        /* Per-variable: compute mean, sd, and sorted value buffer once;
         * then derive each requested stat from those. */
        double *table = malloc((size_t)nv * (size_t)nstats * sizeof(double));
        for(int j=0;j<nv;j++){
            Variable *v = &c->f->vars[vs[j]];
            if(v->type != VT_NUM){
                for(int s=0;s<nstats;s++) table[j*nstats + s] = SV_MISS;
                continue;
            }
            double *xs = NULL; size_t nx=0, xcap=0;
            double sum=0, sumsq=0;
            for(size_t i=r_a;i<=r_b;i++){
                if(c->in_lo>0&&(long)i+1<c->in_lo)continue;
                if(c->in_hi>0&&(long)i+1>c->in_hi)continue;
                if(ifn){ ec.i=i; ec.n=(long)i+1; ec.N=(long)c->f->nobs;
                    if(!expr_eval_bool(ifn,&ec)) continue; }
                double x = v->num[i]; if(sv_is_miss(x)) continue;
                if(nx==xcap){ xcap = xcap? xcap*2 : 256; xs = realloc(xs, xcap*sizeof(double)); }
                xs[nx++] = x; sum += x; sumsq += x*x;
            }
            if(nx > 0) qsort(xs, nx, sizeof(double), cmp_double_asc);
            double mean = nx ? sum/(double)nx : SV_MISS;
            double sd = (nx > 1) ? sqrt((sumsq - sum*sum/(double)nx)/(double)(nx-1)) : SV_MISS;
            for(int s=0;s<nstats;s++)
                table[j*nstats + s] = tabstat_compute(statnames[s], xs, nx, mean, sd);
            free(xs);
        }
        /* ---- render Stata-style ------------------------------------- */
        /* Stata's number format inside tabstat: roughly %9.0g, which gives
         * full significant digits without trailing zeros and falls back to
         * scientific only when the number doesn't fit.  We keep right-
         * justification in a fixed-width column.  format(%5.2f) overrides
         * per Stata; only printf-safe numeric formats are accepted. */
        #define CELLW 10
        #define FMT_NUM(buf, x) do { \
            if(sv_is_miss(x)) snprintf((buf), sizeof(buf), "%*s", CELLW, "."); \
            else if(cellfmt[0]){ char _t[32]; snprintf(_t, sizeof _t, cellfmt, (x)); \
                snprintf((buf), sizeof(buf), "%*s", CELLW, _t); } \
            else snprintf((buf), sizeof(buf), "%*.*g", CELLW, 7, (x)); \
        } while(0)

        /* Helper: render the Stata-style header once per group (or just
         * once if no by).  Print on the first group that survives the
         * if/in filter, not necessarily g==0. */
        if(!header_printed){
            printf("\nStatistics: ");
            for(int s=0;s<nstats;s++) printf("%s%s", s? ", ":"", statnames[s]);
            printf("\n  variables:  ");
            for(int j=0;j<nv;j++) printf("%s%s", j? " ":"", c->f->vars[vs[j]].name);
            printf("\n");
            if(byvar >= 0){
                printf("  grouped by: %s\n", c->f->vars[byvar].name);
            }
            /* Don't mark header_printed yet — the by-table column header
             * below also needs to fire once, and it's keyed off the same
             * "first surviving group" condition.  The flag gets set after
             * both headers have run. */
        }

        if(byvar < 0){
            /* ---- no by(): single table ---- */
            if(cols_are_stats){
                /* rows = vars, cols = stats */
                int namew = 12;
                for(int j=0;j<nv;j++){ int L=(int)strlen(c->f->vars[vs[j]].name); if(L>namew)namew=L; }
                printf("\n    variable |");
                for(int s=0;s<nstats;s++){
                    const char *hdr = statnames[s];
                    for(int i=0; g_tabstat_stats[i].name; i++)
                        if(!strcmp(g_tabstat_stats[i].name, statnames[s])){ hdr = g_tabstat_stats[i].header; break; }
                    printf(" %*s", CELLW, hdr);
                }
                printf("\n-------------+");
                for(int s=0;s<nstats;s++) printf("-----------");
                printf("\n");
                for(int j=0;j<nv;j++){
                    { char an[16]; stata_abbrev(c->f->vars[vs[j]].name,12,an,sizeof an); printf("%12s |", an); }
                    for(int s=0;s<nstats;s++){
                        char b[32]; FMT_NUM(b, table[j*nstats+s]);
                        printf(" %s", b);
                    }
                    printf("\n");
                }
            } else {
                /* rows = stats, cols = vars */
                printf("\n       stats |");
                for(int j=0;j<nv;j++) { char an[16]; stata_abbrev(c->f->vars[vs[j]].name,CELLW,an,sizeof an); printf(" %*s", CELLW, an); }
                printf("\n-------------+");
                for(int j=0;j<nv;j++) printf("-----------");
                printf("\n");
                for(int s=0;s<nstats;s++){
                    const char *hdr = statnames[s];
                    for(int i=0; g_tabstat_stats[i].name; i++)
                        if(!strcmp(g_tabstat_stats[i].name, statnames[s])){ hdr = g_tabstat_stats[i].header; break; }
                    printf("%12s |", hdr);
                    for(int j=0;j<nv;j++){
                        char b[32]; FMT_NUM(b, table[j*nstats+s]);
                        printf(" %s", b);
                    }
                    printf("\n");
                }
            }
            header_printed = true;
        } else {
            /* ---- with by(): one block per group ----
             *
             * Two layouts (per `columns()`):
             *
             *  - columns(variables): stats stack inside the group, variable
             *      names across the top.  Compact for multi-variable cases.
             *
             *  - columns(statistics): stat names across the top.  With one
             *      variable, each group is one row.  With multiple variables,
             *      each group is a sub-block where rows are variables.
             */
            char by_lbl[64];
            Variable *bv = &c->f->vars[byvar];
            if(bv->type==VT_STR) snprintf(by_lbl, sizeof by_lbl, "%s", bv->str[r_a] ? bv->str[r_a] : "");
            else if(sv_is_miss(bv->num[r_a])) snprintf(by_lbl, sizeof by_lbl, ".");
            else {
                /* value labels name the groups, exactly as in the list/
                 * graph box renderers (encoded ctr_group -> "Advanced") */
                const char *t = (bv->vallab[0] && g_ws)
                              ? vlabel_lookup(g_ws, bv->vallab, bv->num[r_a]) : NULL;
                if(t) snprintf(by_lbl, sizeof by_lbl, "%s", t);
                else  snprintf(by_lbl, sizeof by_lbl, "%g", bv->num[r_a]);
            }

            if(cols_are_stats){
                /* ---- columns(statistics) ---- */
                if(!header_printed){
                    /* Header: group-name column then stat names */
                    { char an[16]; stata_abbrev(bv->name,12,an,sizeof an); printf("\n%12s |", an); }
                    for(int s=0;s<nstats;s++){
                        const char *hdr = statnames[s];
                        for(int i=0; g_tabstat_stats[i].name; i++)
                            if(!strcmp(g_tabstat_stats[i].name, statnames[s])){ hdr = g_tabstat_stats[i].header; break; }
                        printf(" %*s", CELLW, hdr);
                    }
                    printf("\n-------------+");
                    for(int s=0;s<nstats;s++) printf("-----------");
                    printf("\n");
                    header_printed = true;
                }
                if(nv == 1){
                    /* Single var: one row per group, stat-columns. */
                    { char an[16]; stata_abbrev(by_lbl,12,an,sizeof an); printf("%12s |", an); }
                    for(int s=0;s<nstats;s++){
                        char b[32]; FMT_NUM(b, table[0*nstats+s]);
                        printf(" %s", b);
                    }
                    printf("\n");
                } else {
                    /* Multi-var: group label on its own row, then variable
                     * rows underneath.  Mirrors estpost tabstat output. */
                    { char an[16]; stata_abbrev(by_lbl,12,an,sizeof an); printf("%12s |\n", an); }
                    for(int j=0;j<nv;j++){
                        { char an[16]; stata_abbrev(c->f->vars[vs[j]].name,12,an,sizeof an); printf("%12s |", an); }
                        for(int s=0;s<nstats;s++){
                            char b[32]; FMT_NUM(b, table[j*nstats+s]);
                            printf(" %s", b);
                        }
                        printf("\n");
                    }
                    /* separator between groups */
                    printf("-------------+");
                    for(int s=0;s<nstats;s++) printf("-----------");
                    printf("\n");
                }
            } else {
                /* ---- columns(variables) ---- */
                if(!header_printed){
                    /* Header: group-name column then variable names */
                    { char an[16]; stata_abbrev(bv->name,12,an,sizeof an); printf("\n%12s |", an); }
                    for(int j=0;j<nv;j++) { char an[16]; stata_abbrev(c->f->vars[vs[j]].name,CELLW,an,sizeof an); printf(" %*s", CELLW, an); }
                    printf("\n-------------+");
                    for(int j=0;j<nv;j++) printf("-----------");
                    printf("\n");
                    header_printed = true;
                }
                /* Single-stat: one row per group, var-columns. */
                if(nstats == 1){
                    { char an[16]; stata_abbrev(by_lbl,12,an,sizeof an); printf("%12s |", an); }
                    for(int j=0;j<nv;j++){
                        char b[32]; FMT_NUM(b, table[j*nstats+0]);
                        printf(" %s", b);
                    }
                    printf("\n");
                } else {
                    /* Multi-stat: stack stats inside the group; first row has
                     * the group label, subsequent rows blank in the label slot.
                     * A trailing "(stat)" hint appears at the right end so the
                     * reader doesn't lose track. */
                    for(int s=0;s<nstats;s++){
                        const char *hdr = statnames[s];
                        for(int i=0; g_tabstat_stats[i].name; i++)
                            if(!strcmp(g_tabstat_stats[i].name, statnames[s])){ hdr = g_tabstat_stats[i].header; break; }
                        if(s == 0) { char an[16]; stata_abbrev(by_lbl,12,an,sizeof an); printf("%12s |", an); }
                        else       printf("%12s |", "");
                        for(int j=0;j<nv;j++){
                            char b[32]; FMT_NUM(b, table[j*nstats+s]);
                            printf(" %s", b);
                        }
                        printf("    (%s)\n", hdr);
                    }
                    /* separator between groups (and before Total) */
                    printf("-------------+");
                    for(int j=0;j<nv;j++) printf("-----------");
                    printf("\n");
                }
            }
        }
        #undef FMT_NUM
        #undef CELLW
        free(table);
    }
    /* Total row: re-run the computation on the full sample with no by(). */
    if(byvar >= 0){
        /* count rows passing if/in across the whole frame; if none, suppress
         * the Total row entirely (otherwise we'd print a stray header with
         * a row of dots — unhelpful). */
        long total_n = 0;
        for(size_t i=0; i<c->f->nobs; i++){
            if(c->in_lo>0 && (long)i+1<c->in_lo) continue;
            if(c->in_hi>0 && (long)i+1>c->in_hi) continue;
            if(ifn){ ec.i=i; ec.n=(long)i+1; ec.N=(long)c->f->nobs;
                if(!expr_eval_bool(ifn,&ec)) continue; }
            total_n++;
        }
        if(total_n == 0){
            free(gLo); free(gHi); free(vs); node_free(ifn);
            if(!header_printed) printf("\nno observations\n");
            return 0;
        }
        double *table = malloc((size_t)nv * (size_t)nstats * sizeof(double));
        for(int j=0;j<nv;j++){
            Variable *v = &c->f->vars[vs[j]];
            if(v->type != VT_NUM){ for(int s=0;s<nstats;s++) table[j*nstats+s] = SV_MISS; continue; }
            double *xs = NULL; size_t nx=0, xcap=0;
            double sum=0, sumsq=0;
            for(size_t i=0; i<c->f->nobs; i++){
                if(c->in_lo>0 && (long)i+1<c->in_lo) continue;
                if(c->in_hi>0 && (long)i+1>c->in_hi) continue;
                if(ifn){ ec.i=i; ec.n=(long)i+1; ec.N=(long)c->f->nobs;
                    if(!expr_eval_bool(ifn,&ec)) continue; }
                double x = v->num[i]; if(sv_is_miss(x)) continue;
                if(nx==xcap){ xcap = xcap? xcap*2 : 256; xs = realloc(xs, xcap*sizeof(double)); }
                xs[nx++] = x; sum += x; sumsq += x*x;
            }
            if(nx > 0) qsort(xs, nx, sizeof(double), cmp_double_asc);
            double mean = nx ? sum/(double)nx : SV_MISS;
            double sd = (nx > 1) ? sqrt((sumsq - sum*sum/(double)nx)/(double)(nx-1)) : SV_MISS;
            for(int s=0;s<nstats;s++)
                table[j*nstats + s] = tabstat_compute(statnames[s], xs, nx, mean, sd);
            free(xs);
        }
        #define CELLW 10
        #define FMT_NUM(buf, x) do { \
            if(sv_is_miss(x)) snprintf((buf), sizeof(buf), "%*s", CELLW, "."); \
            else if(cellfmt[0]){ char _t[32]; snprintf(_t, sizeof _t, cellfmt, (x)); \
                snprintf((buf), sizeof(buf), "%*s", CELLW, _t); } \
            else snprintf((buf), sizeof(buf), "%*.*g", CELLW, 7, (x)); \
        } while(0)
        /* If no group ever rendered (every group was filtered out), the
         * banner+column-header haven't been emitted yet — do it now so the
         * Total row has context.  The header layout has to match the body
         * layout chosen by columns(). */
        if(!header_printed){
            printf("\nStatistics: ");
            for(int s=0;s<nstats;s++) printf("%s%s", s? ", ":"", statnames[s]);
            printf("\n  variables:  ");
            for(int j=0;j<nv;j++) printf("%s%s", j? " ":"", c->f->vars[vs[j]].name);
            printf("\n  grouped by: %s\n", c->f->vars[byvar].name);
            if(cols_are_stats){
                printf("\n%12s |", c->f->vars[byvar].name);
                for(int s=0;s<nstats;s++){
                    const char *hdr = statnames[s];
                    for(int i=0; g_tabstat_stats[i].name; i++)
                        if(!strcmp(g_tabstat_stats[i].name, statnames[s])){ hdr = g_tabstat_stats[i].header; break; }
                    printf(" %*s", CELLW, hdr);
                }
                printf("\n-------------+");
                for(int s=0;s<nstats;s++) printf("-----------");
            } else {
                printf("\n%12s |", c->f->vars[byvar].name);
                for(int j=0;j<nv;j++) { char an[16]; stata_abbrev(c->f->vars[vs[j]].name,CELLW,an,sizeof an); printf(" %*s", CELLW, an); }
                printf("\n-------------+");
                for(int j=0;j<nv;j++) printf("-----------");
            }
            printf("\n");
        }
        /* Render Total in the layout chosen by columns(). */
        if(cols_are_stats){
            if(nv == 1){
                printf("%12s |", "Total");
                for(int s=0;s<nstats;s++){ char b[32]; FMT_NUM(b, table[0*nstats+s]); printf(" %s", b); }
                printf("\n");
            } else {
                printf("%12s |\n", "Total");
                for(int j=0;j<nv;j++){
                    { char an[16]; stata_abbrev(c->f->vars[vs[j]].name,12,an,sizeof an); printf("%12s |", an); }
                    for(int s=0;s<nstats;s++){ char b[32]; FMT_NUM(b, table[j*nstats+s]); printf(" %s", b); }
                    printf("\n");
                }
            }
        } else {
            if(nstats == 1){
                printf("%12s |", "Total");
                for(int j=0;j<nv;j++){ char b[32]; FMT_NUM(b, table[j*nstats+0]); printf(" %s", b); }
                printf("\n");
            } else {
                for(int s=0;s<nstats;s++){
                    const char *hdr = statnames[s];
                    for(int i=0; g_tabstat_stats[i].name; i++)
                        if(!strcmp(g_tabstat_stats[i].name, statnames[s])){ hdr = g_tabstat_stats[i].header; break; }
                    if(s == 0) printf("%12s |", "Total");
                    else       printf("%12s |", "");
                    for(int j=0;j<nv;j++){ char b[32]; FMT_NUM(b, table[j*nstats+s]); printf(" %s", b); }
                    printf("    (%s)\n", hdr);
                }
            }
        }
        #undef FMT_NUM
        #undef CELLW
        free(table);
    }
    free(gLo); free(gHi);
    free(vs); node_free(ifn);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}

/* ---- tsset / xtset ----------------------------------------------------- */
static int do_tsset(Cmd *c,int xt){
    char a[64]="",b[64]=""; int k=sscanf(c->varlist,"%63s %63s",a,b);
    if(k<1){
        /* the bare command reports the settings; with nothing set it is an
         * error (before v1.6.76 it printed nothing and returned 0, so a
         * do-file could not ask whether the panel was declared) */
        if(xt && c->f->ts_panel<0){ tea_err("xtset: panel variable not set; use xtset panelvar [timevar]\n"); return 459; }
        if(!xt && c->f->ts_time<0){ tea_err("tsset: time variable not set; use tsset timevar\n"); return 111; }
        if(c->f->ts_panel>=0 && !c->quiet) printf("panel id: %s\n",c->f->vars[c->f->ts_panel].name);
        if(c->f->ts_time>=0 && !c->quiet)  printf("    time: %s\n",c->f->vars[c->f->ts_time].name);
        mac_set(&c->ip->rret,"r(panelvar)",c->f->ts_panel>=0?c->f->vars[c->f->ts_panel].name:"");
        mac_set(&c->ip->rret,"r(timevar)",c->f->ts_time>=0?c->f->vars[c->f->ts_time].name:"");
        return 0;
    }
    int pv=-1,tv=-1;
    /* tsset panelvar timevar declares a panel, as xtset does.  Until
     * v1.6.94 tsset took the first name for the time variable and
     * dropped the second without a word. */
    if(xt || k>1){ pv=var_find(c->f,a); tv=k>1?var_find(c->f,b):-1; }
    else  { tv=var_find(c->f,a); }
    if((xt||k>1)&&pv<0){tea_err("%sset: panel variable %s not found\n",xt?"xt":"ts",a);return 111;}
    if(tv<0&&!(xt&&k==1)){tea_err("tsset: time var not found\n");return 111;}
    /* sort by panel,time so groups are contiguous */
    int keys[2],nk=0; if(pv>=0)keys[nk++]=pv; if(tv>=0)keys[nk++]=tv;
    if(nk)frame_physical_sort(c->f,keys,nk,NULL);
    frame_ts_declare(c->f, pv, tv); c->f->ts_delta=1;
    mac_set(&c->ip->rret,"r(panelvar)",pv>=0?c->f->vars[pv].name:"");
    mac_set(&c->ip->rret,"r(timevar)",tv>=0?c->f->vars[tv].name:"");
    /* infer display format from option or var format */
    char fb[16]; if(opt_value(c->options,"format",fb,sizeof fb)&&tv>=0)snprintf(c->f->vars[tv].format,33,"%s",fb);
    if(!c->quiet){ if(pv>=0)printf("panel id: %s\n",c->f->vars[pv].name);
        if(tv>=0)printf("    time: %s\n",c->f->vars[tv].name);
        printf("    step: 1 unit\n"); }
    return 0;
}

/* ---- xtsum ------------------------------------------------------------- */
/* xtsum [varlist] [if] [in]
 * For each variable: the overall mean, standard deviation, minimum and
 * maximum; the same for the panel means (between); and for the
 * deviations from the panel mean, with the overall mean added back
 * (within).  The standard deviations are
 *     overall  sqrt( sum (x - xbar)^2      / (N - 1) )
 *     between  the standard deviation of the n panel means: deviations
 *              from the mean of the panel means, over n - 1
 *     within   sqrt( sum (x - xbar_i)^2    / (N - 1) )
 * with xbar the mean of all N observations.  On a panel with holes the
 * mean of the panel means is not xbar; Stata's between figure is the
 * one above (run 11 of the comparison; v1.6.79 took deviations from
 * xbar).  r() holds the last variable's numbers. */
static void xtsum_num(char *b, size_t n, double x){
    if(sv_is_miss(x) || isnan(x)){ snprintf(b, n, "."); return; }
    snprintf(b, n, "%.7g", x);
}
static int do_xtsum(Cmd *c){
    Frame *f = c->f;
    if(f->ts_panel < 0){ tea_err("xtsum: panel variable not set; use xtset panelvar [timevar]\n"); return 459; }
    int *vs = NULL, nv; int n_temps = 0; const char *vlerr = NULL;
    if(c->varlist[0]) nv = tsop_expand_varlist(f, c->varlist, &vs, &n_temps, &vlerr);
    else {
        vs = malloc((size_t)(f->nvar + 1) * sizeof(int)); nv = 0;
        for(int i = 0; i < f->nvar; i++) if(f->vars[i].type == VT_NUM && strcmp(f->vars[i].name, "__tea_in")) vs[nv++] = i;
    }
    if(nv < 0){ tea_err("xtsum: %s\n", vlerr ? vlerr : "variable not found"); free(vs); return 111; }
    f = c->f;
    for(int j = 0; j < nv; j++) if(f->vars[vs[j]].type != VT_NUM){
        tea_err("xtsum: %s is a string variable\n", f->vars[vs[j]].name);
        free(vs); tsop_drop_temps(c->f, n_temps); return 109;
    }
    Node *ifn = NULL; const char *pe;
    if(c->ifexp[0]){ ifn = expr_parse(c->ifexp, f, &pe);
        if(!ifn){ tea_err("if error: %s\n", pe); free(vs); tsop_drop_temps(c->f, n_temps); return 111; } }
    size_t n = f->nobs;
    char *use = calloc(n ? n : 1, 1);
    EvalCtx ec = {0}; ec.f = f;
    Variable *pv = &f->vars[f->ts_panel];
    for(size_t i = 0; i < n; i++){
        if(c->in_lo > 0 && (long)i+1 < c->in_lo) continue;
        if(c->in_hi > 0 && (long)i+1 > c->in_hi) continue;
        if(pv->type == VT_NUM ? sv_is_miss(pv->num[i]) : !pv->str[i][0]) continue;
        if(ifn){ ec.i = i; ec.n = (long)i+1; ec.N = (long)n; if(!expr_eval_bool(ifn, &ec)) continue; }
        use[i] = 1;
    }
    node_free(ifn); tsidx_free(ec.tsidx); accs_free(&ec.accs);
    if(!c->quiet){
        printf("\nVariable         |      Mean   Std. dev.       Min        Max |    Observations\n");
        printf("-----------------+--------------------------------------------+----------------\n");
    }
    for(int j = 0; j < nv; j++){
        const double *X = f->vars[vs[j]].num;
        double N = 0, sum = 0, mn = INFINITY, mx = -INFINITY;
        for(size_t i = 0; i < n; i++) if(use[i] && !sv_is_miss(X[i])){
            N++; sum += X[i]; if(X[i] < mn) mn = X[i]; if(X[i] > mx) mx = X[i]; }
        double mean = N > 0 ? sum / N : SV_MISS;
        double sso = 0, ssb = 0, ssw = 0, np = 0, gmsum = 0;
        double bmn = INFINITY, bmx = -INFINITY, wmn = INFINITY, wmx = -INFINITY;
        for(size_t i = 0; i < n && N > 0; ){
            size_t k = i;       /* rows i..k-1: one panel (the rows are in panel order) */
            while(k < n && (pv->type == VT_NUM ? pv->num[k] == pv->num[i]
                                               : !strcmp(pv->str[k], pv->str[i]))) k++;
            double gs = 0, gn = 0;
            for(size_t r = i; r < k; r++) if(use[r] && !sv_is_miss(X[r])){ gs += X[r]; gn++; }
            if(gn > 0){
                double gm = gs / gn; np++;
                gmsum += gm;
                if(gm < bmn) bmn = gm; if(gm > bmx) bmx = gm;
                for(size_t r = i; r < k; r++) if(use[r] && !sv_is_miss(X[r])){
                    double d = X[r] - gm, w = d + mean;
                    ssw += d * d; sso += (X[r] - mean) * (X[r] - mean);
                    if(w < wmn) wmn = w; if(w > wmx) wmx = w;
                }
            }
            i = k;
        }
        if(np > 1){             /* second pass: the panel means about their own mean */
            double gmbar = gmsum / np;
            for(size_t i = 0; i < n; ){
                size_t k = i;
                while(k < n && (pv->type == VT_NUM ? pv->num[k] == pv->num[i]
                                                   : !strcmp(pv->str[k], pv->str[i]))) k++;
                double gs = 0, gn = 0;
                for(size_t r = i; r < k; r++) if(use[r] && !sv_is_miss(X[r])){ gs += X[r]; gn++; }
                if(gn > 0){ double gm = gs / gn; ssb += (gm - gmbar) * (gm - gmbar); }
                i = k;
            }
        }
        double sd  = N > 1 ? sqrt(sso / (N - 1)) : SV_MISS;
        double sdb = np > 1 ? sqrt(ssb / (np - 1)) : SV_MISS;
        double sdw = N > 1 ? sqrt(ssw / (N - 1)) : SV_MISS;
        double tbar = np > 0 ? N / np : SV_MISS;
        if(N == 0){ mn = mx = bmn = bmx = wmn = wmx = SV_MISS; }
        if(!c->quiet){
            char a[32], b[32], d[32], e[32]; char nm[13];
            snprintf(nm, sizeof nm, "%s", f->vars[vs[j]].name);
            if(strlen(f->vars[vs[j]].name) > 8){ nm[7] = '~'; nm[8] = 0; }
            xtsum_num(a, sizeof a, mean); xtsum_num(b, sizeof b, sd); xtsum_num(d, sizeof d, mn); xtsum_num(e, sizeof e, mx);
            printf("%-8s overall | %9s  %9s  %9s  %9s |     N = %7.0f\n", nm, a, b, d, e, N);
            xtsum_num(b, sizeof b, sdb); xtsum_num(d, sizeof d, bmn); xtsum_num(e, sizeof e, bmx);
            printf("%-8s between | %9s  %9s  %9s  %9s |     n = %7.0f\n", "", "", b, d, e, np);
            xtsum_num(b, sizeof b, sdw); xtsum_num(d, sizeof d, wmn); xtsum_num(e, sizeof e, wmx);
            xtsum_num(a, sizeof a, tbar);
            int balanced = np > 0 && tbar == floor(tbar);
            printf("%-8s within  | %9s  %9s  %9s  %9s | %s = %7s\n", "", "", b, d, e, balanced ? "    T" : "T-bar", a);
            if(j + 1 < nv) printf("                 |                                            |\n");
        }
        #define XR(name, v) do{ char _b[40]; if(sv_is_miss(v)) snprintf(_b, sizeof _b, "."); else snprintf(_b, sizeof _b, "%.17g", (double)(v)); \
                                mac_set(&c->ip->rret, name, _b); }while(0)
        XR("r(N)", N); XR("r(n)", np); XR("r(Tbar)", tbar); XR("r(mean)", mean); XR("r(sd)", sd);
        XR("r(min)", mn); XR("r(max)", mx); XR("r(sd_b)", sdb); XR("r(min_b)", bmn); XR("r(max_b)", bmx);
        XR("r(sd_w)", sdw); XR("r(min_w)", wmn); XR("r(max_w)", wmx);
        #undef XR
    }
    if(!c->quiet) printf("\n");
    free(use); free(vs);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}

/* ---- xtdescribe -------------------------------------------------------- */
/* xtdescribe — summarize the panel structure declared by xtset.  Shows:
 *   - number of panels (n) and time periods (T)
 *   - time variable range and delta
 *   - distribution of obs-per-panel (min, p25, p50, p75, max)
 *   - whether the panel is balanced (every panel has the same number of obs).
 *
 * Stata's xtdescribe also prints a pattern frequency table; we omit that
 * for v1 — the balanced/unbalanced summary + distribution is usually
 * enough. */
static int do_xtdescribe(Cmd *c)
{
    Frame *f = c->f;
    if(f->ts_panel < 0 || f->ts_time < 0){
        tea_err("xtdescribe: data not xtset\n");
        return 459;
    }
    Variable *pv = &f->vars[f->ts_panel];
    Variable *tv = &f->vars[f->ts_time];
    bool pv_str = (pv->type == VT_STR);

    /* Per-panel aggregation.  Since xtset sorted by (panel,time), panels
     * are contiguous; we can stream rows and start a new group when the
     * panel id changes. */
    typedef struct {
        size_t first_row;
        long   count;
        double tmin, tmax;
    } PanelInfo;
    PanelInfo *panels = NULL;
    int n_panels = 0, cap_panels = 0;
    double t_min_all = INFINITY, t_max_all = -INFINITY;

    for(size_t i = 0; i < f->nobs; i++){
        double t = tv->num[i];
        if(sv_is_miss(t)) continue;
        if(t < t_min_all) t_min_all = t;
        if(t > t_max_all) t_max_all = t;

        bool new_panel = (n_panels == 0);
        if(!new_panel){
            size_t prev = panels[n_panels-1].first_row;
            if(pv_str) new_panel = (strcmp(pv->str[i], pv->str[prev]) != 0);
            else       new_panel = (pv->num[i] != pv->num[prev]);
        }
        if(new_panel){
            if(n_panels == cap_panels){
                cap_panels = cap_panels ? cap_panels*2 : 32;
                panels = realloc(panels, cap_panels * sizeof *panels);
            }
            panels[n_panels].first_row = i;
            panels[n_panels].count = 0;
            panels[n_panels].tmin = INFINITY;
            panels[n_panels].tmax = -INFINITY;
            n_panels++;
        }
        PanelInfo *p = &panels[n_panels-1];
        p->count++;
        if(t < p->tmin) p->tmin = t;
        if(t > p->tmax) p->tmax = t;
    }

    if(n_panels == 0){
        printf("(no observations with non-missing time variable)\n");
        free(panels);
        return 0;
    }

    long total_obs = 0;
    long min_count = panels[0].count, max_count = panels[0].count;
    for(int j = 0; j < n_panels; j++){
        total_obs += panels[j].count;
        if(panels[j].count < min_count) min_count = panels[j].count;
        if(panels[j].count > max_count) max_count = panels[j].count;
    }
    bool balanced = (min_count == max_count);

    /* Header lines */
    char buf_first[64], buf_last[64];
    if(pv_str){
        snprintf(buf_first, sizeof buf_first, "%s", pv->str[panels[0].first_row]);
        snprintf(buf_last,  sizeof buf_last,  "%s", pv->str[panels[n_panels-1].first_row]);
    } else {
        snprintf(buf_first, sizeof buf_first, "%g", pv->num[panels[0].first_row]);
        snprintf(buf_last,  sizeof buf_last,  "%g", pv->num[panels[n_panels-1].first_row]);
    }

    printf("\n");
    if(n_panels >= 2){
        printf("       %s:  %s, ..., %s%*sn = %8d\n",
               pv->name, buf_first, buf_last,
               (int)(40 - strlen(pv->name) - strlen(buf_first) - strlen(buf_last)), "",
               n_panels);
    } else {
        printf("       %s:  %s%*sn = %8d\n",
               pv->name, buf_first,
               (int)(45 - strlen(pv->name) - strlen(buf_first)), "",
               n_panels);
    }
    printf("       %s:  %g, ..., %g%*sT = %8ld\n",
           tv->name, t_min_all, t_max_all,
           (int)(30 - strlen(tv->name)), "",
           max_count);
    printf("              step(%s)  = %g unit%s\n",
           tv->name, (double)f->ts_delta, f->ts_delta == 1 ? "" : "s");
    printf("              span(%s)  = %ld periods\n",
           tv->name, (long)(t_max_all - t_min_all + 1));
    printf("              (each %s-%s pair occurs once)\n",
           pv->name, tv->name);
    printf("\n");

    /* Sort counts to compute quartiles. */
    long *cs = malloc(n_panels * sizeof(long));
    for(int j = 0; j < n_panels; j++) cs[j] = panels[j].count;
    /* simple insertion sort — n_panels is typically small */
    for(int i = 1; i < n_panels; i++){
        long v = cs[i]; int j = i-1;
        while(j >= 0 && cs[j] > v){ cs[j+1] = cs[j]; j--; }
        cs[j+1] = v;
    }
    long p5  = cs[(n_panels-1) *  5 / 100];
    long p25 = cs[(n_panels-1) * 25 / 100];
    long p50 = cs[(n_panels-1) * 50 / 100];
    long p75 = cs[(n_panels-1) * 75 / 100];
    long p95 = cs[(n_panels-1) * 95 / 100];

    printf("     Periods per panel:     min      5%%     25%%     50%%     75%%     95%%     max\n");
    printf("                          %5ld %7ld %7ld %7ld %7ld %7ld %7ld\n",
           min_count, p5, p25, p50, p75, p95, max_count);
    free(cs);

    printf("\n");
    if(balanced){
        printf("     %d panels x %ld periods = %ld observations (balanced)\n",
               n_panels, max_count, total_obs);
    } else {
        printf("     %d panels, %ld total observations (unbalanced)\n",
               n_panels, total_obs);
    }
    printf("\n");

    free(panels);
    return 0;
}


/* collapse: one statistic over one group's values.
 * x: the group's non-missing values sorted ascending, w: matching weights
 * (NULL when unweighted), n: how many.  wtype as in Cmd (0 none, 1 fweight,
 * 2 aweight, 4 iweight).  first/last are handled by the caller. */
enum { CS_MEAN, CS_SUM, CS_COUNT, CS_MAX, CS_MIN, CS_SD, CS_PCT, CS_IQR,
       CS_FIRST, CS_LAST, CS_FIRSTNM, CS_LASTNM };
static double collapse_stat(int stat, double pct, const double *x, const double *w,
                            size_t n, int wtype){
    if(stat == CS_COUNT){
        if(wtype == 1){ double sw = 0; for(size_t i = 0; i < n; i++) sw += w[i]; return sw; }
        return (double)n;
    }
    if(n == 0) return SV_MISS;
    double sw = 0, swx = 0;
    for(size_t i = 0; i < n; i++){ double wi = w ? w[i] : 1.0; sw += wi; swx += wi*x[i]; }
    double mean = sw > 0 ? swx/sw : SV_MISS;
    switch(stat){
    case CS_MEAN: return mean;
    case CS_SUM:
        /* aweights are rescaled to add up to the number of observations,
         * so a weighted sum is the weighted mean times n */
        return wtype == 2 ? mean * (double)n : swx;
    case CS_MAX: return x[n-1];
    case CS_MIN: return x[0];
    case CS_SD: {
        if(sv_is_miss(mean)) return SV_MISS;
        double ss = 0;
        for(size_t i = 0; i < n; i++){ double d = x[i] - mean; ss += (w ? w[i] : 1.0)*d*d; }
        if(wtype == 1) return sw > 1 ? sqrt(ss/(sw - 1)) : SV_MISS;        /* n = sum of weights */
        if(wtype == 2 || wtype == 4)
            return n > 1 ? sqrt((ss/sw) * (double)n/(double)(n - 1)) : SV_MISS;
        return n > 1 ? sqrt(ss/(double)(n - 1)) : SV_MISS;
    }
    case CS_PCT: return pctile_sorted(x, w, n, pct);
    case CS_IQR: return pctile_sorted(x, w, n, 75) - pctile_sorted(x, w, n, 25);
    }
    return SV_MISS;
}

/* (stat) keyword -> code.  Returns 0 for a word that is not a statistic. */
static int collapse_stat_code(const char *kw, int *stat, double *pct){
    static const struct { const char *kw; int stat; } T[] = {
        {"mean",CS_MEAN},{"sum",CS_SUM},{"count",CS_COUNT},{"max",CS_MAX},{"min",CS_MIN},
        {"sd",CS_SD},{"iqr",CS_IQR},{"first",CS_FIRST},{"last",CS_LAST},
        {"firstnm",CS_FIRSTNM},{"lastnm",CS_LASTNM},{NULL,0} };
    for(int i = 0; T[i].kw; i++) if(!strcmp(kw, T[i].kw)){ *stat = T[i].stat; return 1; }
    if(!strcmp(kw, "median")){ *stat = CS_PCT; *pct = 50; return 1; }
    if(kw[0] == 'p' && isdigit((unsigned char)kw[1])){
        char *end = NULL; long p = strtol(kw + 1, &end, 10);
        if(*end == 0 && p >= 1 && p <= 99){ *stat = CS_PCT; *pct = (double)p; return 1; }
    }
    return 0;
}

static int do_collapse(Cmd *c){
    /* ---- collapse ----------------------------------------------------- *
     *
     * collapse (stat) v1 v2 (stat) v3 ... [if] [in] [weight] [, by(g1 g2)]
     *
     * Replaces the dataset by one row per by-group (one row in all without
     * by), each variable holding stat() of its values in the group.
     *
     * Statistics: mean (the default), median, p1 ... p99, sd, sum, count,
     *   min, max, iqr, first, last, firstnm, lastnm.  A word in
     *   parentheses that is not one of these is an error.  (Before
     *   v1.6.65 an unknown word, and median, quietly produced the mean.)
     * if / in:  only the selected rows enter.  A group left with no rows
     *   does not appear in the result.
     * Weights:  fweight, aweight, iweight; the weight may be any
     *   expression.  Rows whose weight is missing or zero are left out.
     *
     * Everything is checked before the data is touched, so a collapse
     * that fails leaves the dataset as it was.
     * ------------------------------------------------------------------ */
    char byspec[256]=""; int *bv=NULL,nbv=0;
    if(opt_value(c->options,"by",byspec,sizeof byspec)){
        nbv=varlist_expand(c->f,byspec,&bv);
        /* SILENT NO-OP GUARD: an unknown by() var must not degrade into
         * ungrouped computation over the whole dataset */
        if(nbv<0){ tea_err("%s: by(): variable not found\n", c->cmd); return 111; }
    }
    /* parse stat/var groups.  A '(' at the start of a token opens a
     * statistic; parentheses inside a token belong to a time-series
     * operator such as L(1/2).x and are read through. */
    typedef struct{int vi;int stat;double pct;char name[33];}Agg; Agg ag[128]; int nag=0;
    int n_temps=0;
    char sp[2048];
    { /* copy the list, closing up the spaces around `=' so that
       * `sd_x = x' is one token */
      const char *q=c->varlist; size_t w=0;
      while(*q && w+1<sizeof sp){
          if(*q==' '){ const char *r=q; while(*r==' ')r++;
              if(*r=='='){ q=r; continue; } }
          sp[w++]=*q;
          if(*q=='='){ q++; while(*q==' ')q++; continue; }
          q++;
      }
      sp[w]=0; }
    int cur=CS_MEAN; double curp=0; char *p=sp;
    #define COLLAPSE_FAIL(rc_) do{ tsop_drop_temps(c->f,n_temps); free(bv); return (rc_); }while(0)
    while(*p){
        while(*p==' ')p++;
        if(!*p) break;
        if(*p=='('){ char *e=strchr(p,')');
            if(!e){ tea_err("collapse: unclosed parenthesis\n"); COLLAPSE_FAIL(198); }
            *e=0; char kw[32]; snprintf(kw,sizeof kw,"%s",p+1);
            { char *q=kw; while(*q==' ')q++; memmove(kw,q,strlen(q)+1);
              for(int z=(int)strlen(kw)-1;z>=0&&kw[z]==' ';z--)kw[z]=0; }
            if(!collapse_stat_code(kw,&cur,&curp)){
                tea_err("collapse: (%s) is not a statistic tea computes\n"
                        "          available: mean median p1..p99 sd sum count min max iqr first last firstnm lastnm\n", kw);
                COLLAPSE_FAIL(198);
            }
            p=e+1; continue; }
        char tok[256]; int n=0; int depth=0;
        while(*p && (depth>0 || (*p!=' '))){
            if(n < (int)sizeof tok - 1) tok[n++] = *p;
            if(*p == '(') depth++;
            else if(*p == ')' && depth > 0) depth--;
            p++;
        }
        tok[n] = 0;
        if(n){
            /* newname = var: the result takes the new name */
            char newname[33]=""; char *src_tok=tok;
            { char *eqp=strchr(tok,'=');
              if(eqp){
                  *eqp=0; src_tok=eqp+1;
                  int okn = tok[0] && strlen(tok)<=32 && (isalpha((unsigned char)tok[0])||tok[0]=='_');
                  for(const char *q=tok;*q&&okn;q++) if(!(isalnum((unsigned char)*q)||*q=='_')) okn=0;
                  if(!okn || !*src_tok){
                      tea_err("collapse: write a renamed result as  newname = var\n");
                      COLLAPSE_FAIL(198);
                  }
                  snprintf(newname,sizeof newname,"%s",tok);
              } }
            int *xs=NULL; int xtemps = 0; const char *vlerr = NULL;
            int nx = tsop_expand_varlist(c->f, src_tok, &xs, &xtemps, &vlerr);
            if(newname[0] && nx > 1){
                tea_err("collapse: %s = ... names one result, but the right side is %d variables\n", newname, nx);
                free(xs); n_temps += xtemps > 0 ? xtemps : 0; COLLAPSE_FAIL(198);
            }
            n_temps += xtemps > 0 ? xtemps : 0;
            if(nx < 0){
                tea_err("collapse: %s\n", vlerr ? vlerr : "variable not found");
                free(xs); COLLAPSE_FAIL(111);
            }
            for(int i=0;i<nx;i++){
                if(c->f->vars[xs[i]].type != VT_NUM){
                    tea_err("collapse: %s is a string variable\n", c->f->vars[xs[i]].name);
                    free(xs); COLLAPSE_FAIL(109);
                }
                if(nag >= 128){ tea_err("collapse: at most 128 variables\n"); free(xs); COLLAPSE_FAIL(198); }
                ag[nag].vi=xs[i]; ag[nag].stat=cur; ag[nag].pct=curp;
                snprintf(ag[nag].name,sizeof ag[nag].name,"%s",
                         newname[0] ? newname : c->f->vars[xs[i]].name);
                nag++; }
            free(xs);
        }
    }
    if(!nag){ tea_err("collapse: nothing to collapse: collapse (mean) x y, by(g)\n"); COLLAPSE_FAIL(198); }
    for(int j=0;j<nag;j++){
        for(int k=0;k<j;k++) if(!strcmp(ag[j].name,ag[k].name)){
            tea_err("collapse: two results are both named %s; give one a name of its own:"
                    "  (sd) sd_%s = %s\n", ag[j].name, ag[j].name, ag[j].name);
            COLLAPSE_FAIL(110);
        }
        for(int k=0;k<nbv;k++) if(!strcmp(ag[j].name,c->f->vars[bv[k]].name)){
            tea_err("collapse: %s is a by() variable and cannot also be a result\n", ag[j].name);
            COLLAPSE_FAIL(110);
        }
    }

    /* row selection and weights, worked out before anything moves.  They
     * ride along as two temporary columns so they stay with their rows
     * when the frame is sorted by the by-variables. */
    char *used=NULL;
    { int src=rows_selected(c,&used); if(src) COLLAPSE_FAIL(src); }
    size_t N0=c->f->nobs;
    double *wv=NULL;
    if(c->wexp[0]){
        const char *pe=NULL; Node *wn=expr_parse(c->wexp,c->f,&pe);
        if(!wn){ tea_err("collapse: weight: %s\n", pe?pe:"bad expression"); free(used); COLLAPSE_FAIL(198); }
        wv=malloc((N0?N0:1)*sizeof *wv);
        EvalCtx ec={0}; ec.f=c->f; int neg=0;
        for(size_t i=0;i<N0;i++){ ec.i=i; ec.n=(long)i+1; ec.N=(long)N0;
            EVal e=expr_eval(wn,&ec); wv[i]=e.is_str?SV_MISS:e.num; eval_free(&e);
            if(!sv_is_miss(wv[i]) && wv[i]<0) neg=1; }
        node_free(wn); tsidx_free(ec.tsidx); accs_free(&ec.accs);
        if(neg){ tea_err("collapse: negative weights encountered\n"); free(used); free(wv); COLLAPSE_FAIL(402); }
    }
    int base_nvar=c->f->nvar;
    Variable *selc=var_add(c->f,"__tea_sel",VT_NUM);
    for(size_t i=0;i<N0;i++) selc->num[i]=used[i]?1.0:0.0;
    free(used);
    int wcol=-1;
    if(wv){ Variable *wc=var_add(c->f,"__tea_w",VT_NUM); wcol=c->f->nvar-1;
            for(size_t i=0;i<N0;i++) wc->num[i]=wv[i];
            free(wv); }
    int scol=base_nvar;
    #undef COLLAPSE_FAIL

    if(nbv>0) frame_physical_sort(c->f,bv,nbv,NULL);
    size_t *lo=NULL,*hi=NULL; int ng = nbv>0? by_groups(c->f,bv,nbv,&lo,&hi) : 1;
    /* build new frame */
    Frame *nf=frame_create(c->ws,"__collapse_tmp");
    for(int k=0;k<nbv;k++){ Variable *src=&c->f->vars[bv[k]]; Variable *d=var_add(nf,src->name,src->type);
        snprintf(d->format,sizeof d->format,"%s",src->format);
        snprintf(d->vlabel,sizeof d->vlabel,"%s",src->vlabel);
        snprintf(d->vallab,sizeof d->vallab,"%s",src->vallab); }
    for(int j=0;j<nag;j++){ Variable *src=&c->f->vars[ag[j].vi]; Variable *d=var_add(nf,ag[j].name,VT_NUM);
        if(ag[j].stat!=CS_COUNT) snprintf(d->format,sizeof d->format,"%s",src->format); }
    frame_set_nobs(nf,(size_t)(nbv>0?ng:1));
    size_t outn=0, maxg=1;
    for(int g=0; g<(nbv>0?ng:1) && N0; g++){
        size_t a=nbv>0?lo[g]:0, b=nbv>0?hi[g]:N0-1; if(b-a+1>maxg) maxg=b-a+1; }
    double *xs=malloc(maxg*sizeof *xs), *ws=wcol>=0?malloc(maxg*sizeof *ws):NULL;
    for(int g=0; g<(nbv>0?ng:1); g++){
        size_t a=nbv>0?lo[g]:0, b=nbv>0?hi[g]:(N0?N0-1:0);
        /* a group none of whose rows was selected leaves no row behind */
        size_t nsel=0;
        for(size_t r=a;r<=b&&N0;r++) if(c->f->vars[scol].num[r]!=0) nsel++;
        if(nsel==0 && (nbv>0 || N0>0)) { if(nbv>0) continue; }
        int col=0;
        for(int k=0;k<nbv;k++){ Variable *src=&c->f->vars[bv[k]],*dst=&nf->vars[col++];
            if(src->type==VT_NUM)dst->num[outn]=src->num[a]; else str_set(dst,outn,src->str[a]); }
        for(int j=0;j<nag;j++){ Variable *src=&c->f->vars[ag[j].vi];
            size_t n=0; double first=SV_MISS,last=SV_MISS,firstnm=SV_MISS,lastnm=SV_MISS; int seen=0;
            for(size_t r=a;r<=b&&N0;r++){
                if(c->f->vars[scol].num[r]==0) continue;
                double w=1.0;
                if(wcol>=0){ w=c->f->vars[wcol].num[r]; if(sv_is_miss(w)||w==0) continue; }
                double x=src->num[r];
                if(!seen){ first=x; seen=1; }
                last=x;
                if(sv_is_miss(x)) continue;
                if(n==0) firstnm=x;
                lastnm=x;
                xs[n]=x; if(ws) ws[n]=w; n++;
            }
            double res;
            switch(ag[j].stat){
            case CS_FIRST:   res=first;   break;
            case CS_LAST:    res=last;    break;
            case CS_FIRSTNM: res=firstnm; break;
            case CS_LASTNM:  res=lastnm;  break;
            default:
                sort_xw(xs,ws,n);
                res=collapse_stat(ag[j].stat,ag[j].pct,xs,ws,n,c->wtype);
            }
            nf->vars[col++].num[outn]=res; }
        outn++;
    }
    free(xs); free(ws);
    nf->nobs=outn;
    free(lo);free(hi);free(bv);
    /* swap collapsed data into the active frame, drop temp */
    char keep[33]; snprintf(keep,sizeof keep,"%s",c->f->name);
    frame_clear(c->f);
    c->f->vars=nf->vars; c->f->nvar=nf->nvar; c->f->cap_var=nf->cap_var; c->f->nobs=nf->nobs;
    nf->vars=NULL; nf->nvar=nf->cap_var=0; nf->nobs=0;
    /* unlink temp frame */
    for(Frame **pp=&c->ws->frames; *pp; pp=&(*pp)->next) if(*pp==nf){ *pp=nf->next; free(nf->sortvars); free(nf); break; }
    frame_unsort(c->f);
    frame_rows_replaced(c->f);
    frame_ts_declare(c->f, -1, -1);     /* a new dataset: xtset it again */
    if(!c->quiet) printf("(collapsed to %zu observations)\n",c->f->nobs);
    return 0;
}

/* ---- import / export delimited ---------------------------------------- */
/* strip surrounding double quotes in place (option args like case("lower")) */
static void unquote_str(char *s){
    size_t L=strlen(s);
    if(L>=2 && s[0]=='"' && s[L-1]=='"'){ memmove(s,s+1,L-2); s[L-2]=0; }
}
static void csv_quote_write(FILE *fp, const char *s, char delim);
void csv_quote_write_text(FILE *fp, const char *s);
static int  parse_a1(const char *s, long *col, long *row);
static int  csv_slice_range(const char *path, long r1, long c1, long r2, long c2);

/* Run a shell command like system(), but with the progress activity
 * indicator (spinner + elapsed) while the child works.  Big-workbook
 * conversions run for a minute or more; a silent blocking system() made
 * import excel look hung until the CSV-parse phase finally showed its
 * percentage.  Returns 0 iff the child exited 0.  Degrades to plain
 * system() when fork fails; EMSCRIPTEN keeps plain system(). */
#ifndef __EMSCRIPTEN__
#include <sys/wait.h>
#endif
static int run_with_activity(const char *cmd, const char *label){
#ifdef __EMSCRIPTEN__
    (void)label;
    return system(cmd) == 0 ? 0 : 1;
#else
    pid_t pid = fork();
    if(pid < 0) return system(cmd) == 0 ? 0 : 1;
    if(pid == 0){
        execl("/bin/sh", "sh", "-c", cmd, (char*)NULL);
        _exit(127);
    }
    progress_begin_activity(label);
    int st = 0, ok = 0;
    for(;;){
        int r = (int)waitpid(pid, &st, WNOHANG);
        if(r == (int)pid){ ok = WIFEXITED(st) && WEXITSTATUS(st) == 0; break; }
        if(r < 0){ ok = 0; break; }
        struct timespec ts = {0, 100*1000*1000};   /* 100ms poll */
        nanosleep(&ts, NULL);
        progress_tick();
    }
    progress_end();
    return ok ? 0 : 1;
#endif
}

/* Turn a spreadsheet into CSV at a temp path.  For .xlsx the NATIVE
 * reader (src/xlsx.c: zip + inflate + sheet XML) is used — no external
 * tools, identical on native and WASM/browser builds.  ssconvert or
 * libreoffice remain as the path for .ods and as a fallback should the
 * native reader fail on an exotic file.
 * Returns 0 on success and writes the temp .csv path into out_path. */
static int convert_spreadsheet(const char *src, const char *sheet, char *out_path, size_t op_sz){
    if(access(src,R_OK)!=0){
        tea_err("import: file %s not found\n", src);
        if(strchr(src,'\\'))
            tea_err("(note: the path contains backslashes \u2014 on Linux/macOS use forward slashes)\n");
        return 601;
    }
    /* NATIVE path for .xlsx: no external tools, works in the browser.
     * Cached formula values, shared strings, rich runs, sheet() by name
     * all handled; ssconvert stays as the .ods path / exotic fallback. */
    { size_t sl = strlen(src);
      if(sl > 5 && !strcasecmp(src + sl - 5, ".xlsx")){
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
        unsigned long tok=(unsigned long)getpid() ^ (unsigned long)ts.tv_nsec ^ ((unsigned long)ts.tv_sec<<20);
        snprintf(out_path, op_sz, "/tmp/tea-xlsx-%lx.csv", tok);
        int nrc = xlsx_to_csv(src, sheet, out_path);
        if(nrc == 0) return 0;
        /* no such sheet is a USER error — report it rather than letting a
         * fallback converter silently pick a different sheet */
        if(sheet && sheet[0]){
            tea_err("import excel: sheet '%s' not found in %s\n", sheet, src);
            return 601;
        }
        /* otherwise fall through to the external converters */
    } }
    /* try ssconvert first (gnumeric — fast, scriptable) */
    int have_ss = (system("command -v ssconvert >/dev/null 2>&1")==0);

    /* libreoffice can be named 'libreoffice' (Linux), 'soffice' (some installs,
     * and macOS Homebrew), or live inside the macOS app bundle at
     * /Applications/LibreOffice.app/Contents/MacOS/soffice (default macOS install). */
    const char *lo_path = NULL;
    if(system("command -v libreoffice >/dev/null 2>&1")==0) lo_path = "libreoffice";
    else if(system("command -v soffice >/dev/null 2>&1")==0) lo_path = "soffice";
    else if(access("/Applications/LibreOffice.app/Contents/MacOS/soffice", X_OK)==0)
        lo_path = "/Applications/LibreOffice.app/Contents/MacOS/soffice";

    if(!have_ss && !lo_path){
        tea_err(
            "import: excel/ods support requires ssconvert (gnumeric) or libreoffice.\n"
            "        neither was found on $PATH.\n");
        return 198;
    }
    char tmpdir[64]; snprintf(tmpdir,sizeof tmpdir,"/tmp/tea-xlsx-%d",(int)getpid());
    mkdir(tmpdir,0700);
    char cmd[4096];
    if(have_ss){
        if(sheet && sheet[0]){
            /* sheet names may contain spaces ("All codes"): gnumeric's -O
             * parser splits options on spaces, so the value must be
             * inner-quoted.  Single quotes inside the name can't be
             * expressed this way — error clearly rather than guess. */
            if(strchr(sheet,'\'')){
                tea_err("import: sheet names containing a single quote are not supported\n");
                return 198;
            }
            snprintf(cmd,sizeof cmd,
                "ssconvert -O \"sheet='%s'\" %s '%s' '%s/out.csv' >/dev/null 2>&1",
                sheet,"--export-type=Gnumeric_stf:stf_csv",src,tmpdir);
        } else
            snprintf(cmd,sizeof cmd,"ssconvert %s '%s' '%s/out.csv' >/dev/null 2>&1",
                     "--export-type=Gnumeric_stf:stf_csv",src,tmpdir);
        char label[300];
        { const char *b = strrchr(src,'/'); b = b? b+1 : src;
          snprintf(label,sizeof label,"converting %s", b); }
        if(run_with_activity(cmd, label)==0){
            /* trust but verify: an unmatched sheet or a quiet failure can
             * exit 0 with no/empty output */
            char probe[600]; snprintf(probe,sizeof probe,"%s/out.csv",tmpdir);
            struct stat st;
            if(stat(probe,&st)==0 && st.st_size>0){
                snprintf(out_path,op_sz,"%s",probe); return 0;
            }
        }
        if(sheet && sheet[0]){
            tea_err("import: ssconvert could not export sheet \"%s\" \u2014 check the name with the workbook open\n", sheet);
            return 603;
        }
        /* whole-file ssconvert failed; fall through to libreoffice */
    }
    if(lo_path){
        if(sheet && sheet[0]){
            /* importing the WRONG sheet silently is a data-correctness
             * hazard; refuse rather than substitute the first sheet */
            tea_err("import: sheet() requires ssconvert (gnumeric); libreoffice cannot select sheets\n");
            return 198;
        }
        snprintf(cmd,sizeof cmd,
            "'%s' --headless --convert-to csv --outdir '%s' '%s' >/dev/null 2>&1",
            lo_path, tmpdir, src);
        char label[300];
        { const char *b = strrchr(src,'/'); b = b? b+1 : src;
          snprintf(label,sizeof label,"converting %s", b); }
        if(run_with_activity(cmd, label)==0){
            const char *base = strrchr(src,'/'); base = base? base+1 : src;
            char tmp[512]; snprintf(tmp,sizeof tmp,"%s",base);
            char *dot=strrchr(tmp,'.'); if(dot)*dot=0;
            snprintf(out_path,op_sz,"%s/%s.csv",tmpdir,tmp);
            return 0;
        }
    }
    tea_err("import: spreadsheet conversion failed\n");
    return 601;
}

static int do_import(Cmd *c){
    /* ---- import ------------------------------------------------------- *
     *
     * Stata: `import delimited|excel|ods FILE [, clear options]`
     *
     * Reads CSV/TSV (delimited), Excel (.xlsx), or OpenDocument (.ods).
     * Subcommand is the first token after `import`:
     *   delimited    auto-detects ',' vs '\t' by extension or content
     *   excel        requires LibreOffice headless (soffice on $PATH);
     *                option `firstrow` uses row 1 as variable names,
     *                option `sheet("Name")` picks the sheet
     *   ods          ditto, OpenDocument spreadsheet
     *
     * delimited options:
     *   clear              clears any data in memory first (required if
     *                      data already loaded)
     *   delimiter(",")     explicit delimiter (defaults to auto-detect)
     *   varnames(N)        use row N as header (default 1)
     *
     * CSV handling: RFC 4180 quoting is honored — fields containing the
     * delimiter or newlines can be wrapped in double quotes, with "" as
     * an internal quote.  Trailing newlines optional.  Numeric columns
     * are auto-detected; non-numeric values force the column to string.
     * ------------------------------------------------------------------ */
    char fn[1024]=""; const char *s=c->args;
    /* dispatch by subcommand */
    char w1[32]; sscanf(s,"%31s",w1); s+=strlen(w1); while(*s==' ')s++;
    int is_xls = !strcmp(w1,"excel");
    int is_ods = !strcmp(w1,"ods");
    /* Stata: import requires ',clear' if data are in memory */
    bool has_clear = opt_present(c->options,"clear");
    if(c->f->nvar > 0 && !has_clear){
        tea_err("import: no; data in memory would be lost (use ',clear' to discard it)\n");
        return 4;
    }
    if(is_xls || is_ods){
        if(!strncmp(s,"using",5)){s+=5;while(*s==' ')s++;}
        scan_filename(&s, fn, sizeof fn);
        char sheet[128]=""; opt_value(c->options,"sheet",sheet,sizeof sheet);
        /* strip surrounding quotes from sheet */
        if(sheet[0]=='"'){ char *e=strrchr(sheet,'"'); if(e>sheet)*e=0; memmove(sheet,sheet+1,strlen(sheet+1)+1); }
        /* cellrange(A17:AF22000) — restrict to a sheet rectangle.  With
         * firstrow, the range's FIRST row is the header row (that is the
         * whole point: real workbooks carry title junk above the table). */
        long cr_r1=0, cr_c1=0, cr_r2=0, cr_c2=0; int have_range=0;
        { char rb[64]="";
          if(opt_value(c->options,"cellrange",rb,sizeof rb)){
            unquote_str(rb);
            char *colon = strchr(rb, ':');
            if(colon) *colon = 0;
            if(!parse_a1(rb, &cr_c1, &cr_r1) ||
               (colon && !parse_a1(colon+1, &cr_c2, &cr_r2)) ||
               (colon && (cr_c2 < cr_c1 || cr_r2 < cr_r1))){
                tea_err("import excel: cannot parse cellrange(%s%s%s) — want e.g. cellrange(A17:AF22000)\n",
                        rb, colon?":":"", colon?colon+1:"");
                return 198;
            }
            have_range=1;
        } }
        int csvcase = CSVCASE_PRESERVE;         /* import excel default: names as-is */
        { char cb[24]=""; if(opt_value(c->options,"case",cb,sizeof cb)){
            unquote_str(cb);                    /* Stata allows case("lower") */
            if(!strcmp(cb,"lower")) csvcase=CSVCASE_LOWER;
            else if(!strcmp(cb,"upper")) csvcase=CSVCASE_UPPER;
            else if(strcmp(cb,"preserve")){ tea_err("import excel: case() must be preserve, lower, or upper\n"); return 198; } } }
        char tmpcsv[512];
        int rc=convert_spreadsheet(fn,sheet,tmpcsv,sizeof tmpcsv);
        if(rc) return rc;
        char rngcsv[600]; rngcsv[0]=0;
        if(have_range){
            rc = csv_slice_range(tmpcsv, cr_r1, cr_c1, cr_r2, cr_c2);
            if(rc){ unlink(tmpcsv); tea_err("import excel: cellrange slicing failed\n"); return rc; }
            snprintf(rngcsv,sizeof rngcsv,"%s.rng",tmpcsv);
        }
        /* now load the temp CSV using the same code path as 'import delimited' */
        frame_clear(c->f);
        ws_clear_labels(c->ws);     /* the value labels go with the data they belonged to, as for use (v1.6.102) */
        rc = load_csv_into(c->f, rngcsv[0] ? rngcsv : tmpcsv, ',',
                           opt_present(c->options,"firstrow") ? CSV_XL_FIRSTROW : CSV_XL_NOHEADER,
                           csvcase);
        if(rngcsv[0]) unlink(rngcsv);
        unlink(tmpcsv);
        /* try to remove the temp dir; ignore failure */
        /* remove the per-import directory the ssconvert path creates —
         * and ONLY that: the native xlsx path writes straight into /tmp,
         * and rmdir("/tmp") silently no-ops on Linux (non-empty) but
         * SUCCEEDED on the browser's MEMFS once our unlinks emptied it,
         * deleting /tmp itself and breaking every later temp file. */
        char *slash=strrchr(tmpcsv,'/');
        if(slash){ *slash=0;
            const char *base=strrchr(tmpcsv,'/'); base = base? base+1 : tmpcsv;
            if(!strncmp(base,"tea-xlsx",8)) rmdir(tmpcsv);
        }
        if(rc){ tea_err("import %s: conversion produced no usable CSV\n",w1); return rc; }
        snprintf(c->f->source,sizeof c->f->source,"%s",fn);
        if(!c->quiet) printf("(%d vars, %zu obs)\n",c->f->nvar,c->f->nobs);
        return 0;
    }
    /* default: import delimited (uses the shared load_csv_into) */
    if(!strncmp(s,"using",5)){s+=5;while(*s==' ')s++;}
    scan_filename(&s, fn, sizeof fn);
    char delim=','; char db[16]="";
    if(strstr(fn,".tsv"))delim='\t';
    /* delimiter(tab), delimiter(","), delimiters("\t"), ... */
    if(opt_value(c->options,"delimiters",db,sizeof db) || opt_value(c->options,"delimiter",db,sizeof db) || opt_value(c->options,"delim",db,sizeof db)){
        unquote_str(db);
        if(!strcmp(db,"tab") || !strcmp(db,"\\t")) delim='\t';
        else if(strlen(db)==1) delim=db[0];
        else { tea_err("import delimited: delimiter() takes one character or the word tab\n"); return 198; }
    }
    /* varnames(nonames): the first row is data and the variables are
     * v1, v2, ...; stringcols(_all): every column a string */
    int o_nohdr=0, o_alltext=0;
    { char vb[32]="";
      if(opt_value(c->options,"varnames",vb,sizeof vb) || opt_value(c->options,"varn",vb,sizeof vb)){
          unquote_str(vb);
          if(!strcmp(vb,"nonames")) o_nohdr=1;
          else if(strcmp(vb,"1")){ tea_err("import delimited: varnames() is varnames(1) or varnames(nonames) in tea\n"
                                           "        (for names in a later row, begin there with rowrange())\n"); return 198; } }
      vb[0]=0;
      if(opt_value(c->options,"stringcols",vb,sizeof vb)){
          unquote_str(vb);
          if(!strcmp(vb,"_all")) o_alltext=1;
          else { tea_err("import delimited: stringcols() is stringcols(_all) in tea\n"); return 198; } } }
    frame_clear(c->f);
    ws_clear_labels(c->ws);     /* the value labels go with the data they belonged to, as for use (v1.6.102) */
    int csvcase = CSVCASE_LOWER;                 /* Stata default: lowercase */
    { char cb[24]=""; if(opt_value(c->options,"case",cb,sizeof cb)){
        unquote_str(cb);                        /* Stata allows case("lower") */
        if(!strcmp(cb,"preserve")) csvcase=CSVCASE_PRESERVE;
        else if(!strcmp(cb,"upper")) csvcase=CSVCASE_UPPER;
        else if(strcmp(cb,"lower")){ tea_err("import delimited: case() must be preserve, lower, or upper\n"); return 198; } } }
    /* rowrange(r1[:r2]) / colrange(c1[:c2]) — Stata's import delimited
     * rectangle restriction; same slicer as import excel's cellrange().
     * The user's file is never modified: slice into a temp copy. */
    long dr1=0,dr2=0,dc1=0,dc2=0; int have_rr=0;
    { char rb[48]="";
      if(opt_value(c->options,"rowrange",rb,sizeof rb)){
        unquote_str(rb); char *co=strchr(rb,':'); if(co)*co=0;
        char *e; dr1=strtol(rb,&e,10);
        if(e==rb||*e||dr1<1||(co&&((dr2=strtol(co+1,&e,10))<dr1||*e))){
            tea_err("import delimited: cannot parse rowrange() — want rowrange(17) or rowrange(17:22000)\n"); return 198; }
        have_rr=1; }
      rb[0]=0;
      if(opt_value(c->options,"colrange",rb,sizeof rb)){
        unquote_str(rb); char *co=strchr(rb,':'); if(co)*co=0;
        char *e; dc1=strtol(rb,&e,10);
        if(e==rb||*e||dc1<1||(co&&((dc2=strtol(co+1,&e,10))<dc1||*e))){
            tea_err("import delimited: cannot parse colrange() — want colrange(2) or colrange(2:32)\n"); return 198; }
        have_rr=1; } }
    char sliced[600]; sliced[0]=0;
    if(have_rr){
        if(delim!=','){ tea_err("import delimited: rowrange()/colrange() currently require comma-delimited files\n"); return 198; }
        /* per-CALL unique temp name (pid alone is constant on WASM, and
         * recreating a just-unlinked NODEFS path trips a stale-node cache
         * — the Bug 17 lesson, again) */
        { struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
          unsigned long tok=(unsigned long)getpid() ^ (unsigned long)ts.tv_nsec ^ ((unsigned long)ts.tv_sec<<20);
          snprintf(sliced,sizeof sliced,"/tmp/tea-slice-%lx.csv",tok); }
        FILE *in=fopen(fn,"rb");
        if(!in){ tea_err("import: cannot read %s\n",fn); return 601; }
        FILE *out=fopen(sliced,"wb");
        if(!out){ fclose(in); tea_err("import: cannot create temp slice file %s\n",sliced); return 603; }
        char cbuf[1<<16]; size_t nrd;
        while((nrd=fread(cbuf,1,sizeof cbuf,in))>0) fwrite(cbuf,1,nrd,out);
        fclose(in); fclose(out);
        int src_rc = csv_slice_range(sliced, dr1?dr1:1, dc1?dc1:1, dr2, dc2);
        if(src_rc){ unlink(sliced); tea_err("import delimited: range slicing failed\n"); return src_rc; }
    }
    char slicedrng[608]; slicedrng[0]=0;
    if(sliced[0]) snprintf(slicedrng,sizeof slicedrng,"%s.rng",sliced);
    const char *load_fn = sliced[0] ? slicedrng : fn;
    g_csv_noheader=o_nohdr; g_csv_alltext=o_alltext;
    int rc2 = load_csv_into(c->f, load_fn, delim, CSV_DELIM, csvcase);
    g_csv_noheader=0; g_csv_alltext=0;
    if(sliced[0]){ unlink(slicedrng); unlink(sliced); }
    if(rc2){ tea_err("import: cannot read %s (rc=%d)\n", fn, rc2); return rc2; }
    snprintf(c->f->source,sizeof c->f->source,"%s",fn);
    if(!c->quiet) printf("(%d vars, %zu obs)\n",c->f->nvar,c->f->nobs);
    return 0;
}
/* parse an A1-style cell reference ("A17", "af22000") into 1-based
 * column/row.  Returns 0 on malformed input. */
static int parse_a1(const char *s, long *col, long *row){
    long cc=0, rr=0; int nl=0;
    while(*s && isalpha((unsigned char)*s)){ cc = cc*26 + (toupper((unsigned char)*s)-'A'+1); s++; nl++; }
    if(!nl || !isdigit((unsigned char)*s)) return 0;
    while(isdigit((unsigned char)*s)) rr = rr*10 + (*s++ - '0');
    if(*s || cc<1 || rr<1) return 0;
    *col=cc; *row=rr; return 1;
}

/* Slice a converted CSV to a cellrange() rectangle, CSV-aware: quoted
 * fields may contain the delimiter, doubled quotes, and embedded
 * newlines, so a plain line/field count would mis-slice.  Rows/cols are
 * 1-based; r2/c2 == 0 means unbounded.  Rewrites src in place (via a
 * sibling temp file). */
static int csv_slice_range(const char *path, long r1, long c1, long r2, long c2){
    FILE *in = fopen(path, "r");
    if(!in) return 601;
    char tmp[600]; snprintf(tmp,sizeof tmp,"%s.rng",path);
    FILE *out = fopen(tmp, "w");
    if(!out){ fclose(in); return 603; }
    long row = 1, col = 1;
    int inq = 0, out_started = 0, row_kept_any = 0;
    int fquoted = 0;      /* the field was in quotes: keep it so (a text cell) */
    int keep_row = (r1 <= 1) && (r2 == 0 || 1 <= r2);
    int keep_col = (c1 <= 1) && (c2 == 0 || 1 <= c2);
    int ch;
    /* field buffer: cells can be long (WPP notes columns) */
    size_t fcap = 4096, flen = 0;
    char *fbuf = malloc(fcap);
    #define FPUT(C) do{ if(flen+1>=fcap){ fcap*=2; fbuf=realloc(fbuf,fcap);} fbuf[flen++]=(char)(C); }while(0)
    #define FLUSH_FIELD() do{ \
        if(keep_row && keep_col){ \
            if(out_started) fputc(',', out); \
            fbuf[flen]=0; \
            if(fquoted) csv_quote_write_text(out, fbuf); \
            else csv_quote_write(out, fbuf, ','); \
            out_started = 1; row_kept_any = 1; \
        } \
        flen = 0; fquoted = 0; \
    }while(0)
    while((ch = fgetc(in)) != EOF){
        if(inq){
            if(ch=='"'){
                int nx = fgetc(in);
                if(nx=='"'){ FPUT('"'); continue; }
                inq = 0;
                if(nx==EOF) break;
                ungetc(nx, in);
                continue;
            }
            FPUT(ch);
            continue;
        }
        if(ch=='"'){ inq = 1; fquoted = 1; continue; }
        if(ch==','){
            FLUSH_FIELD();
            col++;
            keep_col = (col >= c1) && (c2 == 0 || col <= c2);
            continue;
        }
        if(ch=='\r') continue;
        if(ch=='\n'){
            FLUSH_FIELD();
            if(keep_row && row_kept_any) fputc('\n', out);
            row++; col = 1;
            out_started = 0; row_kept_any = 0;
            keep_row = (row >= r1) && (r2 == 0 || row <= r2);
            keep_col = (col >= c1) && (c2 == 0 || col <= c2);
            if(r2 && row > r2) break;              /* nothing more to keep */
            continue;
        }
        FPUT(ch);
    }
    if(flen || out_started){                       /* file without final newline */
        FLUSH_FIELD();
        if(keep_row && row_kept_any) fputc('\n', out);
    }
    #undef FPUT
    #undef FLUSH_FIELD
    free(fbuf);
    fclose(in); fclose(out);
    /* NO rename(): emscripten NODEFS invalidates directory cache state on
     * rename and subsequent opens in the same dir can fail (observed on
     * the WASM rig).  The sliced content stays at path.rng; callers load
     * from there and unlink it. */
    return 0;
}

/* Write a single cell to CSV output, quoting only when needed (RFC 4180):
 * if the cell contains the delimiter, a double-quote, a newline, or
 * carriage return, wrap in double quotes and double any embedded quotes. */
static void csv_quote_write(FILE *fp, const char *s, char delim)
{
    bool need = false;
    for(const char *p = s; *p; p++){
        if(*p == delim || *p == '"' || *p == '\n' || *p == '\r'){ need = true; break; }
    }
    if(!need){ fputs(s, fp); return; }
    fputc('"', fp);
    for(const char *p = s; *p; p++){
        if(*p == '"') fputc('"', fp);   /* "" escaping */
        fputc(*p, fp);
    }
    fputc('"', fp);
}

void csv_quote_write_pub(FILE *fp, const char *s, char delim);
void csv_quote_write_pub(FILE *fp, const char *s, char delim){ csv_quote_write(fp, s, delim); }
/* A text cell of a workbook: always in quotes, so that the reader knows
 * the cell is text even when it looks like a number ("004"). */
void csv_quote_write_text(FILE *fp, const char *s);
void csv_quote_write_text(FILE *fp, const char *s){
    if(!*s) return;
    fputc('"', fp);
    for(; *s; s++){ if(*s == '"') fputc('"', fp); fputc(*s, fp); }
    fputc('"', fp);
}

/* shortest decimal text that reads back as exactly the same double */
static void num_roundtrip(double x, char *out, size_t n){
    for(int prec = 15; prec <= 17; prec++){
        snprintf(out, n, "%.*g", prec, x);
        if(strtod(out, NULL) == x) return;
    }
}

/* What one cell looks like in an exported file.
 *   returns 0: empty (system missing)
 *           1: a plain number, in *num
 *           2: text, in buf  (strings; value labels unless nolabel;
 *              dates in their display format; .a ... .z)
 * A plain number is never passed through a display format: the file
 * gets the value, not a rounded picture of it. */
static int export_cell(Variable *v, size_t i, bool nolabel,
                       double *num, char *buf, size_t n, const char **text){
    /* *text: where the cell's text is when 2 is returned.  A string
     * variable's value is handed over as it is, whatever its length:
     * copied into buf it was cut at the size of buf, and a string longer
     * than 2099 characters lost its tail in the exported file with no
     * message (found 2026-12-10, fixed in v1.6.76). */
    *text = buf;
    if(v->type == VT_STR){ *text = v->str[i] ? v->str[i] : ""; return 2; }
    double x = v->num[i];
    if(sv_is_miss(x)){
        int code = sv_miss_code(x);
        if(code == 0) return 0;
        snprintf(buf, n, ".%c", 'a' + code - 1);
        return 2;
    }
    if(!nolabel && v->vallab[0] && g_ws && vlabel_lookup(g_ws, v->vallab, x)){
        fmt_cell(v, i, buf, n);
        return 2;
    }
    if(!strncmp(v->format, "%t", 2) && strncmp(v->format, "%ty", 3)){
        fmt_cell(v, i, buf, n);
        return 2;
    }
    *num = x;
    return 1;
}

typedef struct {
    Frame *f; const int *vv; int nv;
    const size_t *rows;          /* selected data rows, in order */
    int header;                  /* 0 none, 1 variable names, 2 variable labels */
    bool nolabel;
    char buf[2100];
} ExportGrid;

static int export_xlsx_cell(void *ctx, long row, int col,
                            double *num, const char **str){
    ExportGrid *g = ctx;
    Variable *v = &g->f->vars[g->vv[col]];
    if(g->header){
        if(row == 0){
            const char *t = (g->header == 2 && v->vlabel[0]) ? v->vlabel : v->name;
            snprintf(g->buf, sizeof g->buf, "%s", t);
            *str = g->buf;
            return XLSX_STR;
        }
        row -= 1;
    }
    const char *text = g->buf;
    int kind = export_cell(v, g->rows[row], g->nolabel, num, g->buf, sizeof g->buf, &text);
    if(kind == 2){ *str = text; return XLSX_STR; }
    return kind == 1 ? XLSX_NUM : XLSX_EMPTY;
}

/* export delimited [varlist] using FILE [if] [in] [, replace nolabel delimiter("c")]
 * export excel     [varlist] using FILE [if] [in] [, replace nolabel
 *                                        firstrow(variables|varlabels) sheet("name")]
 *
 * delimited: a header row of variable names, then the data.  Comma by
 *   default, tab for a .tsv name or delimiter(tab).
 * excel:     a real .xlsx workbook (src/xlsx.c), data only unless
 *   firstrow() asks for a header row.
 * Both refuse to overwrite an existing file without replace. */
static int do_export(Cmd *c){
    char head[2048]; snprintf(head, sizeof head, "%s", c->varlist);
    char *p = head; while(*p == ' ') p++;
    char sub[32] = ""; int sn = 0;
    while(*p && *p != ' ' && sn < 31) sub[sn++] = *p++;
    sub[sn] = 0;
    bool excel;
    if(sn >= 5 && !strncmp(sub, "delimited", (size_t)sn)) excel = false;
    else if(!strcmp(sub, "excel")) excel = true;
    else {
        tea_err("export: say which kind of file:  export delimited using FILE  or  export excel using FILE\n");
        return 198;
    }
    while(*p == ' ') p++;

    /* [varlist] using FILE   (using is optional when there is no varlist) */
    char vars[2048] = ""; char fn[1024] = "";
    char *us = NULL;
    { int inq = 0;
      for(char *q = p; *q; q++){
          if(*q == '"') inq = !inq;
          if(!inq && (q == p || q[-1] == ' ') && !strncmp(q, "using ", 6)){ us = q; break; }
      } }
    const char *fs;
    if(us){ snprintf(vars, sizeof vars, "%.*s", (int)(us - p), p); fs = us + 6; }
    else fs = p;
    scan_filename(&fs, fn, sizeof fn);
    if(!fn[0]){ tea_err("export %s: file name required  (export %s using FILE)\n", sub, sub); return 198; }
    if(*fs){ tea_err("export %s: unexpected text after the file name: %s\n", sub, fs); return 198; }

    bool nolabel = opt_present(c->options, "nolabel");
    bool replace = opt_present(c->options, "replace");
    char delim = ','; if(strstr(fn, ".tsv")) delim = '\t';
    char dv[32] = "";
    if(opt_value(c->options, "delimiter", dv, sizeof dv)){
        if(excel){ tea_err("export excel: option delimiter not allowed\n"); return 198; }
        unquote_str(dv);
        if(!strcmp(dv, "tab") || !strcmp(dv, "\\t")) delim = '\t';
        else if(strlen(dv) == 1) delim = dv[0];
        else { tea_err("export delimited: delimiter() takes one character or the word tab\n"); return 198; }
    }
    int header = excel ? 0 : 1;
    char fr[32] = "", sheet[64] = "";
    if(opt_value(c->options, "firstrow", fr, sizeof fr)){
        if(!excel){ tea_err("export delimited: option firstrow not allowed (the header row is always written)\n"); return 198; }
        if(!strncmp(fr, "variables", strlen(fr)) && strlen(fr) >= 3) header = 1;
        else if(!strncmp(fr, "varlabels", strlen(fr)) && strlen(fr) >= 4) header = 2;
        else { tea_err("export excel: firstrow(variables) or firstrow(varlabels)\n"); return 198; }
    }
    if(opt_value(c->options, "sheet", sheet, sizeof sheet)){
        if(!excel){ tea_err("export delimited: option sheet not allowed\n"); return 198; }
        unquote_str(sheet);
    }

    int *vv = NULL; int nv;
    { char *t = vars; while(*t == ' ') t++;
      if(*t){
          nv = varlist_expand(c->f, t, &vv);
          if(nv < 0){ tea_err("export %s: variable not found in: %s\n", sub, t); free(vv); return 111; }
      } else {
          nv = c->f->nvar;
          vv = malloc((size_t)(nv ? nv : 1) * sizeof *vv);
          for(int j = 0; j < nv; j++) vv[j] = j;
      } }
    if(nv == 0){ tea_err("export %s: no variables to write\n", sub); free(vv); return 102; }

    char *used = NULL;
    int rc = rows_selected(c, &used);
    if(rc){ free(vv); return rc; }
    size_t nsel = 0;
    for(size_t i = 0; i < c->f->nobs; i++) nsel += used[i] ? 1 : 0;
    size_t *rows = malloc((nsel ? nsel : 1) * sizeof *rows);
    { size_t k = 0; for(size_t i = 0; i < c->f->nobs; i++) if(used[i]) rows[k++] = i; }
    free(used);

    if(!replace && access(fn, F_OK) == 0){
        tea_err("file %s already exists (use ,replace)\n", fn);
        free(vv); free(rows); return 602;
    }

    if(excel){
        ExportGrid g = { c->f, vv, nv, rows, header, nolabel, "" };
        rc = xlsx_write(fn, sheet, (long)nsel + (header ? 1 : 0), nv, export_xlsx_cell, &g);
        if(rc == 198) tea_err("export excel: %zu rows by %d columns is more than a worksheet holds "
                              "(1,048,576 by 16,384); use export delimited\n", nsel, nv);
        else if(rc) tea_err("export excel: cannot write %s\n", fn);
    } else {
        FILE *fp = fopen(fn, "w");
        if(!fp){ tea_err("export delimited: cannot write %s\n", fn); free(vv); free(rows); return 603; }
        for(int j = 0; j < nv; j++){
            csv_quote_write(fp, c->f->vars[vv[j]].name, delim);
            fputc(j + 1 < nv ? delim : '\n', fp);
        }
        char b[2100];
        for(size_t k = 0; k < nsel; k++) for(int j = 0; j < nv; j++){
            double x = 0;
            const char *text = b;
            int kind = export_cell(&c->f->vars[vv[j]], rows[k], nolabel, &x, b, sizeof b, &text);
            if(kind == 1){ num_roundtrip(x, b, sizeof b); text = b; }
            if(kind != 0) csv_quote_write(fp, text, delim);
            fputc(j + 1 < nv ? delim : '\n', fp);
        }
        if(ferror(fp)) rc = 603;
        if(fclose(fp) != 0) rc = 603;
        if(rc) tea_err("export delimited: write to %s failed\n", fn);
    }
    free(vv); free(rows);
    if(rc) return rc;
    /* export excel FILE.xls: Stata writes the old binary format there;
     * tea has the one writer, of the .xlsx format, and says so.  (Until
     * v1.6.104 it wrote that format under the .xls name without a word,
     * and Excel then complains that format and name do not agree.) */
    { size_t fl = strlen(fn);
      if(fl > 4 && !strcmp(fn + fl - 4, ".xls") && !strcmp(sub, "excel"))
          tea_err("warning: export excel: %s is written in the .xlsx format; tea does not write the old .xls format\n", fn); }
    if(!c->quiet) printf("(saved %s: %zu observations, %d variables)\n", fn, nsel, nv);
    return 0;
}

/* ---- native save / use ------------------------------------------------- */
/* Workspace conduit for the native format's value-label block: pst_write
 * and load_pst_into keep their frame-only signatures (many call sites);
 * the save/use/preserve/restore entry points set this before calling. */
static Workspace *g_pst_ws = NULL;

/* write a frame in the native .tea binary format.  Shared by `save` and
 * `preserve`.  NULL string cells are written as empty (defensive: the
 * reader always materializes strings, but gen paths could leave NULLs). */
static int pst_write(Frame *f, const char *fn){
    FILE *fp=fopen(fn,"wb"); if(!fp)return 603;
    fwrite("TEA2",1,4,fp);
    fwrite(&f->nobs,sizeof(size_t),1,fp); fwrite(&f->nvar,sizeof(int),1,fp);
    for(int j=0;j<f->nvar;j++){ Variable*v=&f->vars[j];
        fwrite(v->name,1,33,fp); fwrite(&v->type,sizeof(VarType),1,fp);
        fwrite(v->format,1,33,fp); fwrite(v->vlabel,1,81,fp);
        fwrite(v->vallab,1,33,fp); }
    for(int j=0;j<f->nvar;j++){ Variable*v=&f->vars[j];
        if(v->type==VT_NUM)fwrite(v->num,sizeof(double),f->nobs,fp);
        else for(size_t i=0;i<f->nobs;i++){ const char *s2=v->str[i]?v->str[i]:"";
            int L=(int)strlen(s2); fwrite(&L,4,1,fp); fwrite(s2,1,L,fp);} }
    /* value-label SETS: like Stata's .dta, definitions travel with the
     * dataset (the header stores only the attachment name per variable).
     * Serialize every set referenced by an attached variable.  Needs the
     * workspace; pst_write callers all have one via g_pst_ws (set by the
     * save/preserve entry points). */
    {
        int nsets = 0;
        VLabel *sets[256];
        if (g_pst_ws){
            for (int j=0;j<f->nvar;j++){
                const char *nm = f->vars[j].vallab;
                if (!nm[0]) continue;
                int seen = 0;
                for (int k=0;k<nsets;k++) if(!strcmp(sets[k]->name,nm)){ seen=1; break; }
                if (seen) continue;
                VLabel *L = vlabel_get(g_pst_ws, nm);
                if (L && nsets < 256) sets[nsets++] = L;
            }
        }
        fwrite(&nsets,4,1,fp);
        for (int k=0;k<nsets;k++){
            fwrite(sets[k]->name,1,33,fp);
            int ni = 0; for (VLItem *it=sets[k]->items; it; it=it->next) ni++;
            fwrite(&ni,4,1,fp);
            for (VLItem *it=sets[k]->items; it; it=it->next){
                fwrite(&it->val,8,1,fp);
                int L2=(int)strlen(it->txt); fwrite(&L2,4,1,fp); fwrite(it->txt,1,L2,fp);
            }
        }
    }
    fclose(fp); return 0;
}
/* load a .tea (or .csv/.tsv) file into an already-cleared frame. */
static int load_pst_into(Frame *f,const char *fn){
    FILE *fp=fopen(fn,"rb"); if(!fp)return 601;
    char mg[4]; if(fread(mg,1,4,fp)!=4||(memcmp(mg,"TEA1",4)&&memcmp(mg,"TEA2",4))){fclose(fp);return 610;}
    int has_vallab = !memcmp(mg,"TEA2",4);   /* TEA1: legacy, no value-label attachments */
    size_t nobs; int nvar;
    if(fread(&nobs,sizeof(size_t),1,fp)!=1||fread(&nvar,sizeof(int),1,fp)!=1){fclose(fp);return 610;}
    for(int j=0;j<nvar;j++){ char nm[33];VarType t;char fmt[33],lbl[81];
        if(fread(nm,1,33,fp)!=33||fread(&t,sizeof t,1,fp)!=1||fread(fmt,1,33,fp)!=33||fread(lbl,1,81,fp)!=81){fclose(fp);return 610;}
        Variable*v=var_add(f,nm,t); snprintf(v->format,33,"%s",fmt); snprintf(v->vlabel,81,"%s",lbl);
        if(has_vallab){ char vl[33]; if(fread(vl,1,33,fp)!=33){fclose(fp);return 610;} snprintf(v->vallab,33,"%s",vl); } }
    frame_set_nobs(f,nobs);
    for(int j=0;j<nvar;j++){ Variable*v=&f->vars[j];
        if(v->type==VT_NUM){ if(fread(v->num,sizeof(double),nobs,fp)!=nobs){fclose(fp);return 610;} }
        else for(size_t i=0;i<nobs;i++){ int L; if(fread(&L,4,1,fp)!=1){fclose(fp);return 610;} char *b=malloc(L+1); if(L&&fread(b,1,L,fp)!=(size_t)L){free(b);fclose(fp);return 610;} b[L]=0; free(v->str[i]); v->str[i]=b; } }
    /* TEA2 value-label sets (optional trailing block) */
    if (g_pst_ws){
        int nsets;
        if (fread(&nsets,4,1,fp)==1 && nsets>=0 && nsets<=256){
            for (int k=0;k<nsets;k++){
                char snm[33]; int ni;
                if (fread(snm,1,33,fp)!=33 || fread(&ni,4,1,fp)!=1 || ni<0) break;
                snm[32]=0;
                VLabel *L = vlabel_ensure(g_pst_ws, snm);
                for (int q=0;q<ni;q++){
                    double val; int L2;
                    if (fread(&val,8,1,fp)!=1 || fread(&L2,4,1,fp)!=1 || L2<0 || L2>4096) { q=ni; k=nsets; break; }
                    char *txt = malloc((size_t)L2+1);
                    if (L2 && fread(txt,1,(size_t)L2,fp)!=(size_t)L2){ free(txt); q=ni; k=nsets; break; }
                    txt[L2]=0;
                    if (L) vlabel_put(L, val, txt);
                    free(txt);
                }
            }
        }
    }
    fclose(fp); frame_unsort(f);
    return 0;
}
/* csv_unquote: in-place strip surrounding double quotes from a CSV field.
 * Handles "" -> " escaping (CSV standard).  Does nothing if not quoted. */
static void csv_unquote(char *s){
    size_t L = strlen(s);
    if(L < 2 || s[0] != '"' || s[L-1] != '"') return;
    /* shift body left by one, removing leading "; then handle "" -> " in the
     * body and clip the trailing ". */
    size_t r = 1, w = 0;
    while(r < L-1){
        if(s[r] == '"' && s[r+1] == '"'){ s[w++] = '"'; r += 2; }
        else s[w++] = s[r++];
    }
    s[w] = 0;
}

/* sanitize_colname_delim: Stata `import delimited` naming rule.
 *   - invalid characters are REMOVED (not underscored): "Country Code" ->
 *     CountryCode; existing underscores are kept
 *   - case folded per casemode (Stata default: lower -> countrycode)
 *   - empty after cleaning, or starting with a digit: fall back to v<col+1>
 *     (Stata's position-based names, 1-based)
 * Duplicate resolution happens at the call site (also v<col+1>). */
static void sanitize_colname_delim(const char *in, int col, int casemode,
                                   char *out, size_t outsz){
    const char *p = in;
    if((unsigned char)p[0]==0xEF && (unsigned char)p[1]==0xBB && (unsigned char)p[2]==0xBF) p+=3; /* BOM */
    char buf[256]; size_t w=0;
    for(; *p && w<sizeof(buf)-1; p++){
        unsigned char ch=(unsigned char)*p;
        if(!(isalnum(ch) || ch=='_')) continue;          /* strip, don't underscore */
        if(casemode==CSVCASE_LOWER)      buf[w++]=(char)tolower(ch);
        else if(casemode==CSVCASE_UPPER) buf[w++]=(char)toupper(ch);
        else                             buf[w++]=(char)ch;
    }
    buf[w]=0;
    if(!buf[0] || isdigit((unsigned char)buf[0])){ snprintf(out,outsz,"v%d",col+1); return; }
    if(w>32) buf[32]=0;                                   /* Stata name cap */
    snprintf(out,outsz,"%s",buf);
}

/* excel_colletter: 0-based column index -> Excel column letters
 * (0->A, 25->Z, 26->AA, 68->BQ).  Bijective base-26. */
static void excel_colletter(int idx, char *out, size_t outsz){
    char tmp[8]; int n=0; int x=idx+1;
    while(x>0 && n<(int)sizeof tmp){ x--; tmp[n++]=(char)('A'+x%26); x/=26; }
    size_t w=0; while(n>0 && w+1<outsz) out[w++]=tmp[--n];
    out[w]=0;
}

/* sanitize_colname_excel: Stata `import excel, firstrow` naming rule,
 * which differs from the CSV rule above:
 *   - invalid characters are REMOVED, not underscored
 *     ("Country Code" -> CountryCode, where the CSV rule gives Country_Code)
 *   - if the result is still not a valid name (empty, or starts with a
 *     digit — e.g. a year header "1960"), the Excel COLUMN LETTER is used
 *     instead (F, G, ..., BQ), matching Stata exactly
 *   - case preserved by default; case(lower|upper) folds it, as in Stata;
 *     truncated to 32 chars like Stata identifiers
 * Do-files written against Stata (`duplicates report CountryCode ...`,
 * `foreach v of varlist F-BQ`) depend on this rule. */
static void sanitize_colname_excel(const char *in, int col, int casemode, char *out, size_t outsz){
    const char *p = in;
    /* skip BOM */
    if((unsigned char)p[0]==0xEF && (unsigned char)p[1]==0xBB && (unsigned char)p[2]==0xBF) p+=3;
    char buf[33]; size_t w=0;
    for(; *p && w<32; p++){
        char ch = *p;
        if(casemode==CSVCASE_LOWER)      ch=(char)tolower((unsigned char)ch);
        else if(casemode==CSVCASE_UPPER) ch=(char)toupper((unsigned char)ch);
        if(isalnum((unsigned char)ch) || ch=='_') buf[w++]=ch;
    }
    buf[w]=0;
    if(!buf[0] || isdigit((unsigned char)buf[0])){ excel_colletter(col,out,outsz); return; }
    snprintf(out,outsz,"%s",buf);
}

/* A cell of a delimited file as a number: an optional sign, digits with
 * an optional decimal point, an optional exponent, blanks around it, and
 * nothing else.  strtod alone also takes "inf", "nan", hexadecimal and
 * numbers too large for a double; a column holding one of those is text. */
static int csv_cell_number(const char *s, double *x){
    const char *p = s;
    while(*p == ' ' || *p == '\t') p++;
    const char *start = p;
    /* a period by itself is a missing value, and the column stays
     * numeric (Stata, run 10; tea 1.6.76-77 made such a column text) */
    if(*p == '.'){
        const char *q = p + 1;
        while(*q == ' ' || *q == '\t') q++;
        if(!*q){ *x = SV_MISS; return 1; }
    }
    if(*p == '+' || *p == '-') p++;
    int digits = 0;
    while(isdigit((unsigned char)*p)){ p++; digits++; }
    if(*p == '.'){ p++; while(isdigit((unsigned char)*p)){ p++; digits++; } }
    if(!digits) return 0;
    if(*p == 'e' || *p == 'E'){
        const char *q = p + 1;
        if(*q == '+' || *q == '-') q++;
        if(!isdigit((unsigned char)*q)) return 0;
        while(isdigit((unsigned char)*q)) q++;
        p = q;
    }
    const char *end = p;
    while(*p == ' ' || *p == '\t') p++;
    if(*p) return 0;
    char *e; double v = strtod(start, &e);
    if(e != end || !isfinite(v)) return 0;
    *x = v; return 1;
}

/* The reader behind import delimited and import excel.
 *
 * A column is numeric if every cell that is not empty is a number, and a
 * string otherwise, holding the text of each cell exactly as it stands in
 * the file.  Until v1.6.76 a column was read as numbers until the first
 * cell that was not one, and the cells already read were then written
 * back from the numbers: codes "001", "002", "A01" came out as "1", "2",
 * "A01", a zip code "02138" as "2138", a nine-digit identifier as
 * "1.23457e+08".  No message.  Now the file is read a second time when a
 * column turns out to be text after numbers have been read into it, with
 * that column a string from the first row.  (When the cells before the
 * first text are all empty nothing is lost and one reading is enough.)
 *
 * import excel: the native .xlsx reader writes a text cell in quotes, and
 * a quoted cell makes its column a string whatever it looks like, since
 * that is what the workbook says it is ("004" typed as text stays "004").
 *
 * A row with more fields than the header gets extra variables (v<col>),
 * as in Stata, unless the extra fields are empty; they used to be dropped.
 * There is no limit on the number of columns (it was 512, silently). */
static int load_csv_into(Frame *f,const char *fn,char delim,int mode,int casemode){
    FILE *fp=fopen(fn,"r"); if(!fp)return 601;
    struct stat st; size_t fsz = fstat(fileno(fp),&st)==0 ? (size_t)st.st_size : 0;
    /* Buffer for one logical record (may span multiple physical lines if a
     * quoted field contains embedded newlines). */
    size_t bufcap = 1<<16;
    char *line = malloc(bufcap);
    char chunk[1<<16];
    int rc = 0;
    int fcap = 64; char **flds = malloc((size_t)fcap * sizeof *flds);
    unsigned char *is_text = NULL;   /* columns known to be text (second reading) */
    int ntext = 0;
    long *nnum = NULL; int nnumcap = 0;   /* numbers read into each column so far */
    #define COLFLAG(arr, cap, j, type) do{ \
        if((j) >= (cap)){ int nc_ = (cap) ? (cap) : 64; while(nc_ <= (j)) nc_ *= 2; \
            (arr) = realloc((arr), (size_t)nc_ * sizeof(type)); \
            memset((arr) + (cap), 0, (size_t)(nc_ - (cap)) * sizeof(type)); (cap) = nc_; } }while(0)
    for(int pass = 0; pass < 2; pass++){
        int row=0, ncol=0, again=0;
        if(nnum) memset(nnum, 0, (size_t)nnumcap * sizeof(long));
        progress_begin("importing", fsz);
        while(1){
            /* Read until quotes balance — that completes a logical CSV record. */
            size_t len = 0; int inq = 0;
            line[0] = 0;
            int got_anything = 0;
            while(fgets(chunk, sizeof chunk, fp)){
                got_anything = 1;
                size_t clen = strlen(chunk);
                /* grow line buffer if needed */
                while(len + clen + 1 > bufcap){
                    bufcap *= 2;
                    line = realloc(line, bufcap);
                }
                memcpy(line + len, chunk, clen + 1);
                len += clen;
                /* update quote state across the newly appended chunk */
                for(size_t i = len - clen; i < len; i++){
                    if(line[i] == '"') inq = !inq;
                }
                if(!inq) break;     /* record complete */
                /* else: quoted field continues on next physical line; keep reading */
            }
            if(!got_anything) break;
            progress_step(len + 1);            /* +1: the stripped newline */
            /* strip trailing CR/LF from the assembled record (but only at the very end —
             * newlines inside quotes must stay as part of the field value) */
            while(len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')){
                line[--len] = 0;
            }
            /* split, respecting quotes: don't break on delim inside "..." */
            int nf=0; char *p=line; inq=0;
            flds[nf++]=p;
            for(char *d=p; *d; d++){
                if(*d=='"') inq=!inq;
                else if(*d==delim && !inq){
                    *d=0;
                    if(nf == fcap){ fcap *= 2; flds = realloc(flds, (size_t)fcap * sizeof *flds); }
                    flds[nf++]=d+1;
                }
            }
            if(row==0){
                ncol=nf;
                if(mode==CSV_XL_NOHEADER || (mode==CSV_DELIM && g_csv_noheader)){
                    /* Stata `import excel` WITHOUT firstrow: columns are named
                     * by their Excel letter and row 1 is DATA — fall through
                     * to the data path below with this same record.
                     * import delimited, varnames(nonames): v1, v2, ... */
                    for(int j=0;j<nf;j++){
                        char nm[16]; if(mode==CSV_DELIM) snprintf(nm,sizeof nm,"v%d",j+1); else excel_colletter(j,nm,sizeof nm);
                        var_add(f,nm,(j < ntext && is_text[j]) ? VT_STR : VT_NUM);
                    }
                    row++;   /* row 1 = first data row; no continue */
                } else {
                    for(int j=0;j<nf;j++){
                        csv_unquote(flds[j]);
                        char nm[64];
                        if(mode==CSV_XL_FIRSTROW) sanitize_colname_excel(flds[j], j, casemode, nm, sizeof nm);
                        else sanitize_colname_delim(flds[j], j, casemode, nm, sizeof nm);
                        char unique[64]; snprintf(unique, sizeof unique, "%s", nm);
                        /* duplicate header: excel mode falls back to the column
                         * letter, delimited mode to v<col+1> (both Stata's rule);
                         * the _2/_3 suffix loop below remains as a backstop
                         * (e.g. a header that literally spells another column's
                         * fallback name). */
                        if(var_find(f, unique) >= 0){
                            if(mode==CSV_XL_FIRSTROW) excel_colletter(j, unique, sizeof unique);
                            else snprintf(unique, sizeof unique, "v%d", j+1);
                        }
                        char base[64]; snprintf(base, sizeof base, "%s", unique);
                        int suffix = 2;
                        while(var_find(f, unique) >= 0){
                            snprintf(unique, sizeof unique, "%s_%d", base, suffix++);
                        }
                        var_add(f, unique, (j < ntext && is_text[j]) ? VT_STR : VT_NUM);
                    }
                    row++; continue;
                }
            }
            /* more fields than columns: new variables, unless the extra
             * fields are all empty (a trailing delimiter) */
            if(nf > ncol){
                int last = nf;
                while(last > ncol && (flds[last-1][0]==0 || !strcmp(flds[last-1],"\"\""))) last--;
                for(int j = ncol; j < last; j++){
                    char nm[64];
                    if(mode==CSV_DELIM) snprintf(nm, sizeof nm, "v%d", j+1);
                    else excel_colletter(j, nm, sizeof nm);
                    char unique[64]; snprintf(unique, sizeof unique, "%s", nm);
                    int suffix = 2;
                    while(var_find(f, unique) >= 0) snprintf(unique, sizeof unique, "%s_%d", nm, suffix++);
                    var_add(f, unique, (j < ntext && is_text[j]) ? VT_STR : VT_NUM);
                }
                if(last > ncol) ncol = last;
            }
            frame_set_nobs(f,(size_t)row);
            for(int j=0;j<ncol&&j<nf;j++){
                int quoted = (flds[j][0] == '"');
                csv_unquote(flds[j]);
                Variable *v=&f->vars[j]; double x=0;
                int empty=(flds[j][0]==0);
                /* a quoted cell of a workbook is a text cell */
                int text = (mode==CSV_DELIM && g_csv_alltext) || (!empty && ((mode!=CSV_DELIM && quoted) || !csv_cell_number(flds[j], &x)));
                if(v->type==VT_STR){ str_set(v,row-1,flds[j]); continue; }
                if(empty){ v->num[row-1]=SV_MISS; continue; }
                if(!text){ v->num[row-1]=x; COLFLAG(nnum, nnumcap, j, long); nnum[j]++; continue; }
                /* text in a column read as numbers so far */
                COLFLAG(nnum, nnumcap, j, long);
                if(nnum[j] > 0){
                    /* numbers have been read into it: their text is gone.
                     * Read the file again with this column a string. */
                    COLFLAG(is_text, ntext, j, unsigned char);
                    is_text[j] = 1; again = 1;
                    continue;
                }
                /* nothing but empty cells before: nothing to lose */
                char **ns=malloc((size_t)row*sizeof(char*));
                for(int r=0;r<row;r++) ns[r]=calloc(1,1);
                free(v->num);v->num=NULL;v->str=ns;v->type=VT_STR;
                v->cap=(size_t)row;  /* swapped storage: capacity is the new alloc */
                strcpy(v->format, "%9s");
                str_set(v,row-1,flds[j]);
            }
            row++;
        }
        progress_end();
        if(!again) break;
        if(pass == 1){ rc = 198; break; }   /* cannot happen: the second reading knows every text column */
        frame_clear(f);
        rewind(fp);
    }
    #undef COLFLAG
    free(line); free(flds); free(is_text); free(nnum);
    fclose(fp); frame_unsort(f); return rc;
}
/* Case-insensitive end-of-string match.  Used for file extension dispatch
 * so 'foo.DTA' and 'foo.dta' route the same way. */
static bool ends_with_ci(const char *s, const char *suf) {
    size_t ls = strlen(s), lf = strlen(suf);
    if (lf > ls) return false;
    return strcasecmp(s + ls - lf, suf) == 0;
}

/* Dispatch a load by file extension.
 *   err_out — optional; if non-NULL and the route returns a rich error
 *             message, it lands here so the caller can print a single
 *             clear "use: ..." or "merge: ..." line.  Set to NULL on
 *             success, or for routes that don't yet supply one. */
static int load_into(Frame *f, Workspace *ws, const char *fn, const char **err_out){
    const char *sink = NULL;
    const char **err = err_out ? err_out : &sink;
    *err = NULL;
    /* an irf file is a Stata dataset under another extension */
    if(ends_with_ci(fn, ".dta") || ends_with_ci(fn, ".irf")){
        return dta_read(f, ws, fn, err);
    }
    if(strstr(fn,".csv")) return load_csv_into(f,fn,',',CSV_DELIM,CSVCASE_LOWER);
    if(strstr(fn,".tsv")) return load_csv_into(f,fn,'\t',CSV_DELIM,CSVCASE_LOWER);
    g_pst_ws = ws;
    return load_pst_into(f,fn);
}

/* ---- merge ------------------------------------------------------------- */
static void keystr(Frame *f,int *k,int nk,size_t r,char *out,size_t n){
    size_t o=0; out[0]=0;
    for(int j=0;j<nk;j++){ Variable *v=&f->vars[k[j]]; char b[64];
        if(v->type==VT_NUM){ double x=v->num[r];
            if(sv_is_miss(x)) snprintf(b,sizeof b,"#m%d",sv_miss_code(x));
            else snprintf(b,sizeof b,"%.17g",x); }
        else snprintf(b,sizeof b,"%s",v->str[r]);
        int w=snprintf(out+o,n-o,"%s\x1f",b); if(w>0)o+=(size_t)w; }
}
typedef struct KMap { char **keys; long *row; size_t cap,used; } KMap;
static unsigned long long kh(const char*s){ unsigned long long h=1469598103934665603ULL; for(;*s;s++){h^=(unsigned char)*s;h*=1099511628211ULL;} return h; }
static void kmap_init(KMap*m,size_t hint){ m->cap=16; while(m->cap<hint*2+16)m->cap<<=1; m->keys=calloc(m->cap,sizeof(char*)); m->row=malloc(m->cap*sizeof(long)); m->used=0; }
static int  kmap_put(KMap*m,const char*k,long r){ size_t h=kh(k)&(m->cap-1); int dup=0;
    while(m->keys[h]){ if(!strcmp(m->keys[h],k)){ m->row[h]=r; return 1; } h=(h+1)&(m->cap-1); }
    m->keys[h]=strdup(k); m->row[h]=r; m->used++; return dup; }
static long kmap_get(KMap*m,const char*k){ size_t h=kh(k)&(m->cap-1);
    while(m->keys[h]){ if(!strcmp(m->keys[h],k))return m->row[h]; h=(h+1)&(m->cap-1);} return -1; }
static void kmap_free(KMap*m){ for(size_t i=0;i<m->cap;i++)free(m->keys[i]); free(m->keys); free(m->row); }

static int do_merge(Cmd *c){
    /* ---- merge -------------------------------------------------------- *
     *
     * Stata: `merge 1:1 | m:1 | 1:m keyvars using FILE [, options]`
     *
     * Joins the in-memory dataset (the "master") with a dataset on disk
     * (the "using" file), matching rows by keyvars.  After the merge, a
     * new variable `_merge` is created:
     *   1 = observation only in master
     *   2 = observation only in using
     *   3 = matched
     *
     * Multiplicity:
     *   1:1 — both sides have unique key combinations
     *   m:1 — master has duplicates, using is unique
     *   1:m — master is unique, using has duplicates
     *   m:m — DELIBERATELY REJECTED with an explanatory error.  m:m
     *         is almost always either a confusion with joinby (which
     *         is a cross-product) or a sign that the keys aren't
     *         actually identifying the relationship the user thinks.
     *
     * Options:
     *   nogenerate       suppress the _merge variable
     *   generate(name)   use a different name than _merge
     *   keep(...)        restrict result to a subset of merge codes
     *                    accepts master|match|using|1|2|3 keywords
     *   assert(...)      verify all observations fall into the given
     *                    merge codes; abort if not (sanity check)
     *   keepusing(vl)    only bring in selected columns from using
     *   update           bring in non-missing using values when master
     *                    has missing; option `replace` overrides even
     *                    non-missing master values
     *
     * The using file may be a .tea, .dta, or .csv/.tsv.
     *
     * Implementation: builds a hash map of (concat-of-key-columns) →
     * row-id from the using file, then iterates master rows and looks
     * each up.  Multiplicity check happens during the hash build (1:1
     * and m:1 require unique keys on the using side).
     * ------------------------------------------------------------------ */
    /* syntax: merge n1:n2 keyvars using FILE [, options]   (args, post word) */
    const char *s=c->args; while(*s==' ')s++;
    char spec[16]=""; sscanf(s,"%15[^ ]",spec); s+=strlen(spec); while(*s==' ')s++;
    if(strchr(spec,':')==NULL){ tea_err("merge: spec must be 1:1, m:1, or 1:m\n"); return 198; }
    if(!strcmp(spec,"m:m")){ tea_err("merge: m:m is not supported (deliberately — it is a footgun; reshape or restructure instead)\n"); return 198; }
    int mside = (spec[0]=='m'); int uside = (spec[2]=='m');
    if(mside&&uside){ tea_err("merge: m:m is not supported\n"); return 198; }
    /* key varlist up to 'using' */
    const char *up=strstr(s," using "); const char *up2=strstr(s,"using ");
    const char *u = up? up+7 : (up2==s? s+6 : NULL);
    if(!u){ tea_err("merge: 'using' required\n"); return 198; }
    char kspec[1024];
    if(up) snprintf(kspec,sizeof kspec,"%.*s",(int)(up-s),s);
    else   snprintf(kspec,sizeof kspec,"%.*s",(int)(up2-s),s);
    char fn[1024]=""; const char *up_local = u; scan_filename(&up_local, fn, sizeof fn);
    /* default extension is .dta, same rule as use/save (and Stata);
     * the old default of .tea broke `merge ... using \`tempfile'' after
     * `save \`tempfile'' had written tempfile.dta */
    if(!strstr(fn,"."))strcat(fn,".dta");

    int *km=NULL,nk=varlist_expand(c->f,kspec,&km);
    if(nk<1){ tea_err("merge: key variables not found\n"); free(km); return 111; }

    Frame *U=frame_create(c->ws,"__merge_using");
    const char *load_err = NULL;
    int rc=load_into(U,c->ws,fn,&load_err);
    if(rc){
        if(load_err) tea_err("merge: %s\n", load_err);
        else         tea_err("merge: cannot read %s (rc=%d)\n",fn,rc);
        for(Frame**pp=&c->ws->frames;*pp;pp=&(*pp)->next)if(*pp==U){*pp=U->next;break;} free(U);free(km);return rc; }

    /* map master keys to using key indices by name */
    int ku[64]; for(int j=0;j<nk;j++){ ku[j]=var_find(U,c->f->vars[km[j]].name);
        if(ku[j]<0){ tea_err("merge: key %s not in using\n",c->f->vars[km[j]].name);
            for(Frame**pp=&c->ws->frames;*pp;pp=&(*pp)->next)if(*pp==U){*pp=U->next;break;} frame_clear(U);free(U);free(km);return 111; } }

    #define MERGE_DROP_U() do{ for(Frame**pp_=&c->ws->frames;*pp_;pp_=&(*pp_)->next) \
        if(*pp_==U){*pp_=U->next;break;} frame_clear(U); free(U); }while(0)

    /* a key is a number on both sides or a string on both */
    for(int j=0;j<nk;j++) if(c->f->vars[km[j]].type != U->vars[ku[j]].type){
        tea_err("merge: key variable %s is %s in the master data and %s in the using data\n",
                c->f->vars[km[j]].name,
                c->f->vars[km[j]].type==VT_STR?"a string":"numeric",
                U->vars[ku[j]].type==VT_STR?"a string":"numeric");
        MERGE_DROP_U(); free(km); return 106; }

    /* the _merge variable must be new */
    {
        char g[33]="_merge"; opt_value(c->options,"generate",g,sizeof g);
        int nogen = opt_present(c->options,"nogenerate") || opt_present(c->options,"nogen");
        if(!nogen && var_find(c->f,g)>=0){
            tea_err("merge: variable %s already defined (drop it, or use generate() or nogenerate)\n", g);
            MERGE_DROP_U(); free(km); return 110; }
    }

    /* 1: on a side means the keys identify its rows */
    {
        char kb0[2048];
        for(int side=0; side<2; side++){
            int want_unique = side==0 ? !mside : !uside;
            if(!want_unique) continue;
            Frame *F = side==0 ? c->f : U; const int *kk = side==0 ? km : ku;
            KMap seen; kmap_init(&seen, F->nobs);
            int dup = 0;
            for(size_t r=0; r<F->nobs && !dup; r++){
                keystr(F,(int*)kk,nk,r,kb0,sizeof kb0);
                if(kmap_get(&seen,kb0) >= 0) dup = 1; else kmap_put(&seen,kb0,(long)r);
            }
            kmap_free(&seen);
            if(dup){
                tea_err("merge: the key variable%s %s not uniquely identify observations in the %s data\n",
                        nk>1?"s":"", nk>1?"do":"does", side==0?"master":"using");
                MERGE_DROP_U(); free(km); return 459; }
        }
    }

    /* keepusing() restricts which using vars are pulled in */
    char kuopt[512]; int *kuv=NULL,nkuv=-1;
    if(opt_value(c->options,"keepusing",kuopt,sizeof kuopt)){
        nkuv=varlist_expand(U,kuopt,&kuv);
        if(nkuv<0){
            tea_err("merge: keepusing(): variable not found in the using data\n");
            MERGE_DROP_U(); free(km); free(kuv); return 111; }
    }

    /* classify using vars: key / common-with-master / using-only */
    int uonly[512],nuo=0, ucommon[512],mcommon[512],ncom=0;
    for(int j=0;j<U->nvar;j++){
        int isk=0; for(int q=0;q<nk;q++)if(ku[q]==j)isk=1; if(isk)continue;
        if(nkuv>=0){ int inkeep=0; for(int q=0;q<nkuv;q++)if(kuv[q]==j)inkeep=1; if(!inkeep)continue; }
        int mi=var_find(c->f,U->vars[j].name);
        if(mi>=0){ ucommon[ncom]=j; mcommon[ncom]=mi; ncom++; }
        else uonly[nuo++]=j;
    }
    int do_update=opt_present(c->options,"update");
    int do_repl  =opt_present(c->options,"replace");

    /* build the lookup map on the unique side */
    int iter_master = !uside;            /* 1:1,m:1 iterate master; 1:m iterate using */
    KMap map; char kb[2048];
    if(iter_master){ kmap_init(&map,U->nobs);
        for(size_t r=0;r<U->nobs;r++){ keystr(U,ku,nk,r,kb,sizeof kb); kmap_put(&map,kb,(long)r); } }
    else { kmap_init(&map,c->f->nobs);
        for(size_t r=0;r<c->f->nobs;r++){ keystr(c->f,km,nk,r,kb,sizeof kb); kmap_put(&map,kb,(long)r); } }

    /* result frame: master columns + using-only columns + _merge */
    Frame *R=frame_create(c->ws,"__merge_res");
    for(int j=0;j<c->f->nvar;j++){ Variable*sv=&c->f->vars[j]; Variable*d=var_add(R,sv->name,sv->type); snprintf(d->format,33,"%s",sv->format); snprintf(d->vlabel,81,"%s",sv->vlabel); snprintf(d->vallab,33,"%s",sv->vallab); }
    for(int j=0;j<nuo;j++){ Variable*sv=&U->vars[uonly[j]]; Variable*d=var_add(R,sv->name,sv->type); snprintf(d->format,33,"%s",sv->format); snprintf(d->vlabel,81,"%s",sv->vlabel); snprintf(d->vallab,33,"%s",sv->vallab); }
    char mgname[33]="_merge"; { char g[33]; if(opt_value(c->options,"generate",g,sizeof g)) snprintf(mgname,33,"%s",g); }
    int wantmg = !opt_present(c->options,"nogenerate") && !opt_present(c->options,"nogen");
    var_add(R,mgname,VT_NUM); int mgvar=R->nvar-1;   /* always built; dropped at end if nogen */

    char *useu = U->nobs? calloc(U->nobs,1):NULL;
    char *usem = c->f->nobs? calloc(c->f->nobs,1):NULL;
    size_t outn=0;

    #define GROW() do{ frame_set_nobs(R,outn+1); }while(0)
    #define COPYMASTER(rr) do{ for(int j=0;j<c->f->nvar;j++){ Variable*S=&c->f->vars[j],*D=&R->vars[j]; \
        if(S->type==VT_NUM)D->num[outn]=S->num[rr]; else str_set(D,outn,S->str[rr]); } }while(0)
    #define MKEYFROMU(ur) do{ for(int q=0;q<nk;q++){ Variable*S=&U->vars[ku[q]],*D=&R->vars[km[q]]; \
        if(S->type==VT_NUM)D->num[outn]=S->num[ur]; else str_set(D,outn,S->str[ur]); } }while(0)
    #define COPYUONLY(ur) do{ for(int j=0;j<nuo;j++){ Variable*S=&U->vars[uonly[j]]; Variable*D=&R->vars[c->f->nvar+j]; \
        if(S->type==VT_NUM)D->num[outn]=S->num[ur]; else str_set(D,outn,S->str[ur]); } }while(0)
    /* update: a missing master value takes the using value (_merge 4);
     * where both are present and differ the master value stays unless
     * replace is given (_merge 5 either way) */
    int upd_code = 3;
    #define APPLYUPDATE(ur) do{ upd_code = 3; if(do_update) for(int q=0;q<ncom;q++){ Variable*S=&U->vars[ucommon[q]],*D=&R->vars[mcommon[q]]; \
        if(D->type!=S->type) continue; \
        if(D->type==VT_NUM){ double mv_=D->num[outn], uv_=S->num[ur]; \
            if(sv_is_miss(uv_)) continue; \
            if(sv_is_miss(mv_)){ D->num[outn]=uv_; if(upd_code<4) upd_code=4; } \
            else if(mv_!=uv_){ upd_code=5; if(do_repl) D->num[outn]=uv_; } } \
        else { const char *ms_=D->str[outn]?D->str[outn]:"", *us_=S->str[ur]?S->str[ur]:""; \
            if(!us_[0]) continue; \
            if(!ms_[0]){ str_set(D,outn,us_); if(upd_code<4) upd_code=4; } \
            else if(strcmp(ms_,us_)){ upd_code=5; if(do_repl) str_set(D,outn,us_); } } } }while(0)

    progress_begin("merge", c->f->nobs + U->nobs);
    if(iter_master){
        for(size_t i=0;i<c->f->nobs;i++){
            progress_step(1);
            keystr(c->f,km,nk,i,kb,sizeof kb); long ur=kmap_get(&map,kb);
            GROW(); COPYMASTER(i);
            if(ur>=0){ useu[ur]=1; COPYUONLY((size_t)ur); APPLYUPDATE((size_t)ur);
                if(mgvar>=0)R->vars[mgvar].num[outn]=upd_code; }
            else { if(mgvar>=0)R->vars[mgvar].num[outn]=1; }
            outn++;
        }
        for(size_t r=0;r<U->nobs;r++) if(!useu[r]){
            GROW(); MKEYFROMU(r); COPYUONLY(r);
            if(mgvar>=0)R->vars[mgvar].num[outn]=2; outn++;
        }
    } else {  /* 1:m : iterate using, map on master */
        for(size_t r=0;r<U->nobs;r++){
            progress_step(1);
            keystr(U,ku,nk,r,kb,sizeof kb); long mr=kmap_get(&map,kb);
            GROW();
            if(mr>=0){ usem[mr]=1; COPYMASTER((size_t)mr); COPYUONLY(r); APPLYUPDATE(r);
                if(mgvar>=0)R->vars[mgvar].num[outn]=upd_code; }
            else { MKEYFROMU(r); COPYUONLY(r); if(mgvar>=0)R->vars[mgvar].num[outn]=2; }
            outn++;
        }
        for(size_t i=0;i<c->f->nobs;i++) if(!usem[i]){
            GROW(); COPYMASTER(i); if(mgvar>=0)R->vars[mgvar].num[outn]=1; outn++;
        }
    }
    free(useu);free(usem); kmap_free(&map);

    /* keep(...) and assert(...) name merge results: master (1), using
     * (2), match (3), match_update (4), match_conflict (5), or the
     * numbers; "match" covers 4 and 5 as well, which only exist under
     * update */
    #define MERGE_CODES(optname, allow, bad) do{ char ob_[256]; bad = 0; \
        for(int z_=0;z_<6;z_++) allow[z_]=0; \
        if(opt_value(c->options,optname,ob_,sizeof ob_)){ char *sv_=NULL; \
            for(char *t_=strtok_r(ob_," ,",&sv_); t_; t_=strtok_r(NULL," ,",&sv_)){ \
                if(!strcmp(t_,"master")||!strcmp(t_,"mas")||!strcmp(t_,"1")) allow[1]=1; \
                else if(!strcmp(t_,"using")||!strcmp(t_,"us")||!strcmp(t_,"2")) allow[2]=1; \
                else if(!strcmp(t_,"match")||!strcmp(t_,"mat")||!strcmp(t_,"matched")||!strcmp(t_,"3")){ allow[3]=1; \
                    if(strcmp(t_,"3")){ allow[4]=1; allow[5]=1; } } \
                else if(!strcmp(t_,"match_update")||!strcmp(t_,"4")) allow[4]=1; \
                else if(!strcmp(t_,"match_conflict")||!strcmp(t_,"5")) allow[5]=1; \
                else bad = 1; } \
            allow[0]=1; } }while(0)
    int keep_allow[6], as_allow[6], bad_kw = 0, assert_fail = 0;
    MERGE_CODES("keep", keep_allow, bad_kw);
    if(!bad_kw) MERGE_CODES("assert", as_allow, bad_kw);
    #undef MERGE_CODES
    if(bad_kw){
        tea_err("merge: keep() and assert() take master, using, match, match_update, match_conflict or 1 to 5\n");
        progress_end();
        for(Frame**pp=&c->ws->frames;*pp;){ if(*pp==R||*pp==U){ Frame*g=*pp; *pp=g->next; frame_clear(g); free(g->sortvars); free(g);} else pp=&(*pp)->next; }
        free(km); free(kuv); return 198;
    }
    /* assert(...) looks at every row, before keep() drops any */
    if(as_allow[0]){
        for(size_t i=0;i<outn;i++){ int m=(int)R->vars[mgvar].num[i];
            if(m<1||m>5||!as_allow[m]){ assert_fail = m; break; } }
        /* the merged data stay in memory, _merge and all, so that the
         * failure can be looked at; keep() is not applied */
        if(assert_fail)
            tea_err("merge: assert() failed: found observations with _merge==%d\n", assert_fail);
    }
    if(keep_allow[0] && !assert_fail){
        size_t w=0;
        for(size_t i=0;i<outn;i++){ int m=(int)R->vars[mgvar].num[i];
            if(m>=1&&m<=5&&keep_allow[m]){ if(w!=i)for(int j=0;j<R->nvar;j++){Variable*V=&R->vars[j];
                if(V->type==VT_NUM)V->num[w]=V->num[i]; else {free(V->str[w]);V->str[w]=V->str[i];V->str[i]=NULL;}}
                w++; } }
        for(size_t i=w;i<outn;i++)for(int j=0;j<R->nvar;j++){Variable*V=&R->vars[j];if(V->type==VT_STR){free(V->str[i]);V->str[i]=NULL;}}
        outn=w; R->nobs=w;
    }
    progress_end();

    long n1=0,n2=0,n3=0,n4=0,n5=0;
    if(mgvar>=0) for(size_t i=0;i<outn;i++){ int m=(int)R->vars[mgvar].num[i];
        if(m==1)n1++;else if(m==2)n2++;else if(m==4)n4++;else if(m==5)n5++;else n3++; }

    if(!wantmg && mgvar>=0 && !assert_fail){   /* nogenerate: discard the _merge column */
        Variable *mv=&R->vars[mgvar];
        if(mv->type==VT_STR){ for(size_t i=0;i<R->nobs;i++)free(mv->str[i]); free(mv->str); } else free(mv->num);
        R->nvar--;             /* it was the last column */
        mgvar=-1;
    }

    /* swap result into active frame; drop temps */
    frame_clear(c->f);
    c->f->vars=R->vars; c->f->nvar=R->nvar; c->f->cap_var=R->cap_var; c->f->nobs=R->nobs;
    R->vars=NULL;R->nvar=R->cap_var=0;R->nobs=0;
    for(Frame**pp=&c->ws->frames;*pp;){ if(*pp==R||*pp==U){ Frame*g=*pp; *pp=g->next; if(g==U)frame_clear(g); free(g->sortvars); free(g);} else pp=&(*pp)->next; }
    frame_unsort(c->f);
    frame_rows_replaced(c->f);
    free(km); free(kuv);
    if(assert_fail) return 9;
    if(!c->quiet){
        printf("\n    Merge result                 Observations\n");
        printf("    -----------------------------------------\n");
        printf("    Unmatched  %30ld\n",n1+n2);
        printf("        master only (_merge==1)%14ld\n",n1);
        printf("        using only  (_merge==2)%14ld\n",n2);
        if(do_update){
            printf("    In both    %30ld\n",n3+n4+n5);
            printf("        not updated      (_merge==3)%9ld\n",n3);
            printf("        missing updated  (_merge==4)%9ld\n",n4);
            printf("        nonmissing conflict (_merge==5)%6ld\n",n5);
        } else
        printf("    In both     (_merge==3)%18ld\n",n3);
        printf("    -----------------------------------------\n");
    }
    return 0;
    #undef MERGE_DROP_U
    #undef GROW
    #undef COPYMASTER
    #undef MKEYFROMU
    #undef COPYUONLY
    #undef APPLYUPDATE
}

/* ---- joinby ---------------------------------------------------------- *
 * joinby [varlist] using FILE [, unmatched(none|both|master|using)
 *                               _merge(newvar) nolabel]
 * Every row of the data in memory with every row of the file that has
 * the same values of varlist (the variables the two have in common when
 * none is given): the pairs within each group.  A variable that both
 * have and that is no key keeps the value of the data in memory.  Rows
 * of a group that only one side has are dropped, unless unmatched() says
 * to keep them; then _merge tells 1 master, 2 using, 3 both.  The result
 * is sorted by varlist.                                                  */
typedef struct { char *k; size_t r; } JbKey;
static int jbkey_cmp(const void *a,const void *b){
    const JbKey *x=a,*y=b; int q=strcmp(x->k,y->k);
    return q ? q : (x->r>y->r)-(x->r<y->r);
}
static int do_joinby(Cmd *c){
    const char *s=c->args; while(*s==' ')s++;
    const char *up=strstr(s," using ");
    const char *u = up ? up+7 : (!strncmp(s,"using ",6) ? s+6 : NULL);
    if(!u){ tea_err("joinby: `using FILE' is required:  joinby id using other\n"); return 198; }
    char kspec[1024]="";
    if(up) snprintf(kspec,sizeof kspec,"%.*s",(int)(up-s),s);
    char fn[1024]=""; const char *ul=u; scan_filename(&ul,fn,sizeof fn);
    if(!fn[0]){ tea_err("joinby: a file name after using\n"); return 198; }
    if(!strstr(fn,".")) strcat(fn,".dta");
    if(opt_present(c->options,"update") || opt_present(c->options,"replace")){
        tea_err("joinby: update and replace are not available\n"); return 198; }
    int keep_m=0, keep_u=0; char ub[32]="";
    if(opt_value(c->options,"unmatched",ub,sizeof ub) || opt_value(c->options,"unm",ub,sizeof ub)){
        if(!strcmp(ub,"none")){}
        else if(!strcmp(ub,"both")){ keep_m=keep_u=1; }
        else if(!strcmp(ub,"master")){ keep_m=1; }
        else if(!strcmp(ub,"using")){ keep_u=1; }
        else { tea_err("joinby: unmatched(none|both|master|using)\n"); return 198; }
    }
    char mgname[33]="_merge"; int mg_named = opt_value(c->options,"_merge",mgname,sizeof mgname);
    int wantmg = keep_m || keep_u || mg_named;
    if(wantmg){ int nrc=check_new_varname(mgname,"joinby"); if(nrc) return nrc;
        if(var_find(c->f,mgname)>=0){ tea_err("joinby: variable %s already defined\n", mgname); return 110; } }
    Frame *U=frame_create(c->ws,"__joinby_using");
    const char *lerr=NULL;
    int rc=load_into(U,c->ws,fn,&lerr);
    #define JB_DROP(F) do{ for(Frame**pp_=&c->ws->frames;*pp_;pp_=&(*pp_)->next) if(*pp_==(F)){*pp_=(F)->next;break;} \
                           frame_clear(F); free((F)->sortvars); free(F); }while(0)
    if(rc){ if(lerr) tea_err("joinby: %s\n",lerr); else tea_err("joinby: cannot read %s (rc=%d)\n",fn,rc);
            JB_DROP(U); return rc; }
    /* the keys */
    int *km=NULL, nk=0, ku[64];
    { const char *t=kspec; while(*t==' ')t++;
      if(*t){ nk=varlist_expand(c->f,kspec,&km);
              if(nk<1){ tea_err("joinby: key variables not found\n"); free(km); JB_DROP(U); return 111; } }
      else {  /* none given: the variables the two have in common */
          km=malloc((size_t)(c->f->nvar?c->f->nvar:1)*sizeof(int));
          for(int j=0;j<c->f->nvar;j++) if(var_find(U,c->f->vars[j].name)>=0) km[nk++]=j;
          if(!nk){ tea_err("joinby: the two data sets have no variable in common\n"); free(km); JB_DROP(U); return 198; } } }
    if(nk>64){ tea_err("joinby: at most 64 key variables\n"); free(km); JB_DROP(U); return 103; }
    for(int j=0;j<nk;j++){
        ku[j]=var_find(U,c->f->vars[km[j]].name);
        if(ku[j]<0){ tea_err("joinby: variable %s not found in the using data\n",c->f->vars[km[j]].name); free(km); JB_DROP(U); return 111; }
        if(c->f->vars[km[j]].type != U->vars[ku[j]].type){
            tea_err("joinby: key variable %s is %s in the master data and %s in the using data\n", c->f->vars[km[j]].name,
                    c->f->vars[km[j]].type==VT_STR?"a string":"numeric", U->vars[ku[j]].type==VT_STR?"a string":"numeric");
            free(km); JB_DROP(U); return 106; }
    }
    /* the using variables the master does not have */
    int *uonly=malloc((size_t)(U->nvar?U->nvar:1)*sizeof(int)), nuo=0;
    for(int j=0;j<U->nvar;j++){
        int isk=0; for(int q=0;q<nk;q++) if(ku[q]==j) isk=1;
        if(isk || var_find(c->f,U->vars[j].name)>=0) continue;
        uonly[nuo++]=j;
    }
    /* the rows of the file, by key */
    char kb[2048];
    JbKey *uk=malloc((U->nobs?U->nobs:1)*sizeof *uk);
    for(size_t r=0;r<U->nobs;r++){ keystr(U,ku,nk,r,kb,sizeof kb); uk[r].k=strdup(kb); uk[r].r=r; }
    qsort(uk,U->nobs,sizeof *uk,jbkey_cmp);
    char *usedu = calloc(U->nobs?U->nobs:1,1);
    Frame *R=frame_create(c->ws,"__joinby_res");
    for(int j=0;j<c->f->nvar;j++){ Variable*sv=&c->f->vars[j]; Variable*d=var_add(R,sv->name,sv->type);
        snprintf(d->format,sizeof d->format,"%s",sv->format); snprintf(d->vlabel,sizeof d->vlabel,"%s",sv->vlabel); snprintf(d->vallab,sizeof d->vallab,"%s",sv->vallab); }
    for(int j=0;j<nuo;j++){ Variable*sv=&U->vars[uonly[j]]; Variable*d=var_add(R,sv->name,sv->type);
        snprintf(d->format,sizeof d->format,"%s",sv->format); snprintf(d->vlabel,sizeof d->vlabel,"%s",sv->vlabel); snprintf(d->vallab,sizeof d->vallab,"%s",sv->vallab); }
    int mgvar=-1;
    if(wantmg){ var_add(R,mgname,VT_NUM); mgvar=R->nvar-1; }
    int nmv=c->f->nvar;
    size_t outn=0, cap=0;
    #define JB_ROW() do{ if(outn==cap){ cap = cap ? cap*2 : 256; frame_set_nobs(R,cap); } }while(0)
    #define JB_MASTER(rr) do{ for(int j_=0;j_<nmv;j_++){ Variable*S=&c->f->vars[j_],*D=&R->vars[j_]; \
        if(S->type==VT_NUM) D->num[outn]=S->num[rr]; else str_set(D,outn,S->str[rr]?S->str[rr]:""); } }while(0)
    #define JB_UONLY(ur) do{ for(int j_=0;j_<nuo;j_++){ Variable*S=&U->vars[uonly[j_]],*D=&R->vars[nmv+j_]; \
        if(S->type==VT_NUM) D->num[outn]=S->num[ur]; else str_set(D,outn,S->str[ur]?S->str[ur]:""); } }while(0)
    progress_begin("joinby", c->f->nobs);
    for(size_t i=0;i<c->f->nobs;i++){
        progress_step(1);
        keystr(c->f,km,nk,i,kb,sizeof kb);
        size_t lo=0, hi=U->nobs;                 /* the first row of the file with this key */
        while(lo<hi){ size_t mid=(lo+hi)/2; if(strcmp(uk[mid].k,kb)<0) lo=mid+1; else hi=mid; }
        if(lo<U->nobs && !strcmp(uk[lo].k,kb)){
            for(size_t z=lo; z<U->nobs && !strcmp(uk[z].k,kb); z++){
                JB_ROW(); JB_MASTER(i); JB_UONLY(uk[z].r);
                if(mgvar>=0) R->vars[mgvar].num[outn]=3;
                usedu[uk[z].r]=1; outn++;
            }
        } else if(keep_m){
            JB_ROW(); JB_MASTER(i);
            for(int j=0;j<nuo;j++){ Variable*D=&R->vars[nmv+j]; if(D->type==VT_NUM) D->num[outn]=SV_MISS; else str_set(D,outn,""); }
            if(mgvar>=0) R->vars[mgvar].num[outn]=1;
            outn++;
        }
    }
    if(keep_u) for(size_t r=0;r<U->nobs;r++) if(!usedu[r]){
        JB_ROW();
        for(int j=0;j<nmv;j++){ Variable*D=&R->vars[j]; if(D->type==VT_NUM) D->num[outn]=SV_MISS; else str_set(D,outn,""); }
        for(int q=0;q<nk;q++){ Variable*S=&U->vars[ku[q]],*D=&R->vars[km[q]];
            if(S->type==VT_NUM) D->num[outn]=S->num[r]; else str_set(D,outn,S->str[r]?S->str[r]:""); }
        JB_UONLY(r);
        if(mgvar>=0) R->vars[mgvar].num[outn]=2;
        outn++;
    }
    progress_end();
    #undef JB_ROW
    #undef JB_MASTER
    #undef JB_UONLY
    frame_set_nobs(R,outn);
    for(size_t r=0;r<U->nobs;r++) free(uk[r].k);
    free(uk); free(usedu); free(uonly);
    /* the result takes the place of the data, sorted by the keys */
    frame_clear(c->f);
    c->f->vars=R->vars; c->f->nvar=R->nvar; c->f->cap_var=R->cap_var; c->f->nobs=R->nobs;
    R->vars=NULL; R->nvar=R->cap_var=0; R->nobs=0;
    for(Frame**pp=&c->ws->frames;*pp;){ if(*pp==R||*pp==U){ Frame*g=*pp; *pp=g->next; if(g==U)frame_clear(g); free(g->sortvars); free(g);} else pp=&(*pp)->next; }
    frame_unsort(c->f);
    frame_rows_replaced(c->f);
    frame_physical_sort(c->f,km,nk,NULL);
    free(km);
    return 0;
    #undef JB_DROP
}

static int dc_rows_selected(Cmd *c, const char *who, unsigned char **out);
/* ---- cross, stack, xpose (v1.6.120) ------------------------------------ *
 * Three commands that replace the data with a rearrangement of it, each
 * as Stata's manual describes it.                                        */
/* the frame R takes the place of the data; R and U (if any) are let go */
static void dm_swap_in(Cmd *c, Frame *R, Frame *U){
    frame_clear(c->f);
    c->f->vars=R->vars; c->f->nvar=R->nvar; c->f->cap_var=R->cap_var; c->f->nobs=R->nobs;
    R->vars=NULL; R->nvar=R->cap_var=0; R->nobs=0;
    for(Frame**pp=&c->ws->frames;*pp;){
        if(*pp==R||(U && *pp==U)){ Frame*g=*pp; *pp=g->next; if(g==U)frame_clear(g); free(g->sortvars); free(g); }
        else pp=&(*pp)->next;
    }
    frame_unsort(c->f);
    frame_rows_replaced(c->f);
}
static void dm_drop_frame(Cmd *c, Frame *F){
    for(Frame**pp=&c->ws->frames;*pp;pp=&(*pp)->next) if(*pp==F){ *pp=F->next; break; }
    frame_clear(F); free(F->sortvars); free(F);
}
static void dm_copy_meta(Variable *d, const Variable *sv){
    snprintf(d->format,sizeof d->format,"%s",sv->format); snprintf(d->vlabel,sizeof d->vlabel,"%s",sv->vlabel);
    snprintf(d->vallab,sizeof d->vallab,"%s",sv->vallab);
}
/* cross using FILE
 *     every row of the data with every row of the file: N1 x N2 rows,
 *     the rows of the data running through within each row of the file
 *     (the order of the listing in Stata's manual).  A variable the two
 *     have in common keeps the values of the data in memory.            */
static int do_cross(Cmd *c){
    const char *s=c->args; while(*s==' ')s++;
    if(strncmp(s,"using ",6)){ tea_err("cross: `using FILE' is required:  cross using other\n"); return 198; }
    if(c->options[0]){ tea_err("cross: no options are allowed\n"); return 198; }
    if(c->ifexp[0] || c->in_lo != -1){ tea_err("cross: if and in are not allowed\n"); return 101; }
    const char *ul=s+6; char fn[1024]=""; scan_filename(&ul,fn,sizeof fn);
    if(!fn[0]){ tea_err("cross: a file name after using\n"); return 198; }
    while(*ul==' ')ul++;
    if(*ul){ tea_err("cross: nothing may follow the file name\n"); return 198; }
    if(!strstr(fn,".")) strcat(fn,".dta");
    Frame *U=frame_create(c->ws,"__cross_using");
    const char *lerr=NULL;
    int rc=load_into(U,c->ws,fn,&lerr);
    if(rc){ if(lerr) tea_err("cross: %s\n",lerr); else tea_err("cross: cannot read %s (rc=%d)\n",fn,rc);
            dm_drop_frame(c,U); return rc; }
    size_t n1=c->f->nobs, n2=U->nobs;
    if(n1 && n2 > (size_t)2000000000/n1){
        tea_err("cross: %zu x %zu rows are too many\n", n1, n2); dm_drop_frame(c,U); return 901; }
    int nmv=c->f->nvar, nuo=0, *uonly=malloc((size_t)(U->nvar?U->nvar:1)*sizeof(int));
    for(int j=0;j<U->nvar;j++) if(var_find(c->f,U->vars[j].name)<0) uonly[nuo++]=j;
    Frame *R=frame_create(c->ws,"__cross_res");
    for(int j=0;j<nmv;j++){ Variable*sv=&c->f->vars[j]; dm_copy_meta(var_add(R,sv->name,sv->type),sv); }
    for(int j=0;j<nuo;j++){ Variable*sv=&U->vars[uonly[j]]; dm_copy_meta(var_add(R,sv->name,sv->type),sv); }
    frame_set_nobs(R,n1*n2);
    progress_begin("cross", n2);
    for(size_t r2=0;r2<n2;r2++){
        progress_step(1);
        for(size_t r1=0;r1<n1;r1++){
            size_t o=r2*n1+r1;
            for(int j=0;j<nmv;j++){ Variable*S=&c->f->vars[j],*D=&R->vars[j];
                if(S->type==VT_NUM) D->num[o]=S->num[r1]; else str_set(D,o,S->str[r1]?S->str[r1]:""); }
            for(int j=0;j<nuo;j++){ Variable*S=&U->vars[uonly[j]],*D=&R->vars[nmv+j];
                if(S->type==VT_NUM) D->num[o]=S->num[r2]; else str_set(D,o,S->str[r2]?S->str[r2]:""); }
        }
    }
    progress_end();
    free(uonly);
    dm_swap_in(c,R,U);
    return 0;
}
/* stack varlist [if] [in], {into(newvars) | group(#)} [clear wide]
 *     the variables of varlist, taken in groups of as many as there are
 *     new variables, one group under the other; _stack numbers the
 *     groups.  A variable may be named more than once.  wide keeps the
 *     variables of varlist that are not among the new ones, each with
 *     its values in the rows of its own group and missing elsewhere.   */
static int do_stack(Cmd *c){
    char into[1024]="", grp[32]="";
    bool h_into=opt_value(c->options,"into",into,sizeof into), h_grp=opt_value(c->options,"group",grp,sizeof grp);
    bool wide=opt_present(c->options,"wide"), clr=opt_present(c->options,"clear");
    if(h_into == h_grp){ tea_err("stack: give one of into(newvars) and group(#)\n"); return 198; }
    /* the variables, repeats kept */
    int cap=64, nv=0, *vv=malloc((size_t)cap*sizeof(int));
    { char buf[2048]; snprintf(buf,sizeof buf,"%s",c->varlist[0]?c->varlist:c->args);
      for(char *t=strtok(buf," \t");t;t=strtok(NULL," \t")){
          int *one=NULL, k=varlist_expand(c->f,t,&one);
          if(k<1){ tea_err("stack: variable %s not found\n",t); free(one); free(vv); return 111; }
          for(int j=0;j<k;j++){ if(nv==cap){ cap*=2; vv=realloc(vv,(size_t)cap*sizeof(int)); } vv[nv++]=one[j]; }
          free(one);
      } }
    if(nv<1){ tea_err("stack: a list of variables is required\n"); free(vv); return 100; }
    /* the new names */
    char (*nn)[33]=calloc((size_t)nv+1,33); int nnew=0;
    if(h_grp){
        char *e; long G=strtol(grp,&e,10); while(*e==' ')e++;
        if(*e || G<1){ tea_err("stack: group(#) takes a positive whole number\n"); free(vv); free(nn); return 198; }
        if(nv % G){ tea_err("stack: %d variables do not make %ld groups of equal size\n",nv,G); free(vv); free(nn); return 198; }
        nnew=(int)(nv/G);
        for(int j=0;j<nnew;j++) snprintf(nn[j],33,"%s",c->f->vars[vv[j]].name);
    } else {
        for(char *t=strtok(into," \t");t;t=strtok(NULL," \t")){
            if(nnew>=nv){ nnew++; break; }
            int nrc=check_new_varname(t,"stack"); if(nrc){ free(vv); free(nn); return nrc; }
            for(int j=0;j<nnew;j++) if(!strcmp(nn[j],t)){ tea_err("stack: %s is named twice in into()\n",t); free(vv); free(nn); return 110; }
            snprintf(nn[nnew++],33,"%s",t);
        }
        if(nnew<1 || nv % nnew){
            tea_err("stack: %d variables and %d new ones: the first is not a multiple of the second\n",nv,nnew);
            free(vv); free(nn); return 198; }
    }
    for(int j=0;j<nnew;j++) if(!strcmp(nn[j],"_stack")){ tea_err("stack: _stack is the variable stack itself makes\n"); free(vv); free(nn); return 110; }
    int G=nv/nnew;
    for(int p=0;p<nnew;p++) for(int q=1;q<G;q++)
        if(c->f->vars[vv[q*nnew+p]].type != c->f->vars[vv[p]].type){
            tea_err("stack: %s is %s and %s is not; the two cannot go in one variable\n", c->f->vars[vv[p]].name,
                    c->f->vars[vv[p]].type==VT_STR?"a string":"numeric", c->f->vars[vv[q*nnew+p]].name);
            free(vv); free(nn); return 109; }
    /* clear is taken and not needed: Stata asks before it replaces the
     * data when the command is typed, and in a do-file run in batch it
     * goes ahead without the option (run 44: return code 0).  tea has no
     * way to ask, and until v1.6.120 returned 4. */
    (void)clr;
    unsigned char *sel=NULL;
    int rc=dc_rows_selected(c,"stack",&sel); if(rc){ free(vv); free(nn); return rc; }
    size_t n=c->f->nobs, m=0;
    for(size_t i=0;i<n;i++) if(sel[i]) m++;
    Frame *R=frame_create(c->ws,"__stack_res");
    var_add(R,"_stack",VT_NUM);
    for(int p=0;p<nnew;p++){ Variable *sv=&c->f->vars[vv[p]], *d=var_add(R,nn[p],sv->type);
        snprintf(d->format,sizeof d->format,"%s",sv->format); snprintf(d->vallab,sizeof d->vallab,"%s",sv->vallab); }
    /* wide: the variables of varlist not among the new names, once each */
    int nw=0, *wv=malloc((size_t)nv*sizeof(int));
    if(wide) for(int j=0;j<nv;j++){
        int dup=0; const char *nm=c->f->vars[vv[j]].name;
        for(int p=0;p<nnew;p++) if(!strcmp(nn[p],nm)) dup=1;
        for(int q=0;q<nw;q++) if(wv[q]==vv[j]) dup=1;
        if(dup) continue;
        wv[nw++]=vv[j]; dm_copy_meta(var_add(R,nm,c->f->vars[vv[j]].type),&c->f->vars[vv[j]]);
    }
    frame_set_nobs(R,m*(size_t)G);
    size_t o=0;
    for(int q=0;q<G;q++) for(size_t i=0;i<n;i++){
        if(!sel[i]) continue;
        R->vars[0].num[o]=q+1;
        for(int p=0;p<nnew;p++){ Variable*S=&c->f->vars[vv[q*nnew+p]],*D=&R->vars[1+p];
            if(S->type==VT_NUM) D->num[o]=S->num[i]; else str_set(D,o,S->str[i]?S->str[i]:""); }
        for(int w=0;w<nw;w++){
            int mine=0; for(int p=0;p<nnew;p++) if(vv[q*nnew+p]==wv[w]) mine=1;
            Variable*S=&c->f->vars[wv[w]],*D=&R->vars[1+nnew+w];
            if(S->type==VT_NUM) D->num[o]=mine?S->num[i]:SV_MISS; else str_set(D,o,mine&&S->str[i]?S->str[i]:"");
        }
        o++;
    }
    free(sel); free(vv); free(nn); free(wv);
    dm_swap_in(c,R,NULL);
    return 0;
}
/* xpose, clear [varname promote format format(%fmt)]
 *     observations become variables and variables observations.  The
 *     new variables are v1, v2, ...; a string variable becomes a row of
 *     missing values.  varname adds _varname, the names the variables
 *     had; a string variable _varname in the data to be transposed gives
 *     the new variables their names instead (and is not itself a row),
 *     so that xpose twice gives the data back.  tea has one numeric
 *     type, so promote changes nothing: every value is kept in full,
 *     where Stata's default is float.                                   */
static int do_xpose(Cmd *c){
    const char *s=c->args; while(*s==' ')s++;
    if(*s && *s!=','){ tea_err("xpose: no variable list; xpose, clear transposes all the data\n"); return 101; }
    if(c->ifexp[0] || c->in_lo != -1){ tea_err("xpose: if and in are not allowed\n"); return 101; }
    char fmt[64]="";
    bool h_fmtv=opt_value(c->options,"format",fmt,sizeof fmt), h_fmt=opt_present(c->options,"format");
    bool vn=opt_present(c->options,"varname"), clr=opt_present(c->options,"clear");
    (void)opt_present(c->options,"promote");
    if(!clr){ tea_err("xpose: the data in memory would be lost; the option clear is required\n"); return 198; }
    if(h_fmtv && (fmt[0]!='%' || strchr(fmt,'s'))){ tea_err("xpose: format(%s) is not a numeric format\n",fmt); return 120; }
    Frame *f=c->f; size_t n=f->nobs; int K=f->nvar;
    if(n > 32767){ tea_err("xpose: %zu observations would make %zu variables; at most 32,767\n", n, n); return 900; }
    int nmv=var_find(f,"_varname");
    if(nmv>=0 && f->vars[nmv].type!=VT_STR) nmv=-1;
    /* the names of the new variables */
    char (*nn)[33]=calloc(n?n:1,33);
    for(size_t i=0;i<n;i++){
        const char *t = nmv>=0 ? f->vars[nmv].str[i] : NULL;
        int ok = t && t[0] && strlen(t)<=32 && (isalpha((unsigned char)t[0]) || t[0]=='_');
        for(const char *q=t; ok && *q; q++) if(!(isalnum((unsigned char)*q) || *q=='_')) ok=0;
        for(size_t j=0; ok && j<i; j++) if(!strcmp(nn[j],t)) ok=0;
        if(ok) snprintf(nn[i],33,"%s",t); else snprintf(nn[i],33,"v%zu",i+1);
    }
    for(size_t i=0;i<n;i++) for(size_t j=0;j<i;j++) if(!strcmp(nn[j],nn[i])){
        tea_err("xpose: the names in _varname and v1, v2, ... collide (%s)\n",nn[i]); free(nn); return 110; }
    if(vn) for(size_t i=0;i<n;i++) if(!strcmp(nn[i],"_varname")){ tea_err("xpose: _varname would be made twice\n"); free(nn); return 110; }
    /* format: the widest numeric format of the data, or the one given */
    char usefmt[33]="";
    if(h_fmtv) snprintf(usefmt,sizeof usefmt,"%.32s",fmt);
    else if(h_fmt){
        int best=-1;
        for(int k=0;k<K;k++){ if(f->vars[k].type!=VT_NUM || k==nmv) continue;
            int w=atoi(f->vars[k].format[0]=='%' ? f->vars[k].format+1+(f->vars[k].format[1]=='-') : "0");
            if(w>best){ best=w; snprintf(usefmt,sizeof usefmt,"%s",f->vars[k].format); } }
    }
    int rows = K - (nmv>=0 ? 1 : 0);
    Frame *R=frame_create(c->ws,"__xpose_res");
    for(size_t i=0;i<n;i++){ Variable *d=var_add(R,nn[i],VT_NUM); if(usefmt[0]) snprintf(d->format,sizeof d->format,"%s",usefmt); }
    if(vn) var_add(R,"_varname",VT_STR);
    frame_set_nobs(R,(size_t)rows);
    int r=0;
    for(int k=0;k<K;k++){
        if(k==nmv) continue;
        Variable *S=&f->vars[k];
        for(size_t i=0;i<n;i++) R->vars[i].num[r] = S->type==VT_NUM ? S->num[i] : SV_MISS;
        if(vn) str_set(&R->vars[n],(size_t)r,S->name);
        r++;
    }
    free(nn);
    dm_swap_in(c,R,NULL);
    return 0;
}

/* ---- pctile, _pctile -------------------------------------------------- *
 * pctile newvar = exp [if] [in] [weight] [, nquantiles(#) genp(newvar)]
 *     the nquantiles()-1 quantiles of the expression in the first rows of
 *     a new variable (the median when nquantiles() is not given), and
 *     with genp() the percents they stand at.
 * _pctile exp [if] [in] [weight] [, nquantiles(#) | percentiles(numlist)]
 *     the same numbers in r(r1), r(r2), ...
 * A quantile is that of summarize, detail and of xtile: with P the
 * share of the weight, the first value whose cumulated weight is above
 * P, or its mean with the value before it when that one's is P.        */
typedef struct { double x, w; } XtW;
static int xtw_cmp(const void *a,const void *b);
static int dc_rows_selected(Cmd *c, const char *who, unsigned char **out);
static int dc_rows_eval(Cmd *c, const char *who, const char *src, double **out);
static int pct_sample(Cmd *c, const char *who, const char *src, XtW **out, size_t *mo, double *Wo){
    double *x=NULL, *w=NULL; unsigned char *sel=NULL;
    int rc=dc_rows_eval(c,who,src,&x); if(rc) return rc;
    rc=dc_rows_selected(c,who,&sel); if(rc){ free(x); return rc; }
    if(c->wexp[0]){
        if(c->wtype==4){ tea_err("%s: iweights are not allowed\n",who); free(x); free(sel); return 101; }
        rc=dc_rows_eval(c,who,c->wexp,&w); if(rc){ free(x); free(sel); return rc; }
    }
    size_t n=c->f->nobs, m=0; double W=0;
    XtW *s=malloc((n?n:1)*sizeof(XtW));
    for(size_t i=0;i<n;i++){
        if(!sel[i] || sv_is_miss(x[i]) || isnan(x[i])) continue;
        double wi=1;
        if(w){ wi=w[i]; if(sv_is_miss(wi) || isnan(wi) || wi<=0) continue; }
        s[m].x=x[i]; s[m].w=wi; m++; W+=wi;
    }
    qsort(s,m,sizeof(XtW),xtw_cmp);
    free(x); free(w); free(sel);
    *out=s; *mo=m; *Wo=W;
    return 0;
}
static double pct_quantile(const XtW *s, size_t m, double W, double frac){
    double P=W*frac, cw=0;
    for(size_t i=0;i<m;i++){
        double before=cw; cw+=s[i].w;
        if(cw>P*(1+1e-12)) return (i>0 && fabs(before-P)<=1e-12*W) ? (s[i-1].x+s[i].x)/2.0 : s[i].x;
    }
    return m ? s[m-1].x : SV_MISS;
}
static int pct_nq(Cmd *c, const char *who, int *nq){
    char nb[32]="";
    *nq=2;
    if(opt_present(c->options,"altdef")){ tea_err("%s: tea does not have altdef (the other definition of a quantile)\n",who); return 198; }
    if(opt_value(c->options,"nquantiles",nb,sizeof nb) || opt_value(c->options,"nq",nb,sizeof nb) || opt_value(c->options,"n",nb,sizeof nb)){
        char *e=NULL; long t=strtol(nb,&e,10);
        if(e==nb || *e || t<2 || t>100000){ tea_err("%s: nquantiles(#) is a whole number, 2 or more\n",who); return 198; }
        *nq=(int)t;
    }
    return 0;
}
static int do_pctile(Cmd *c){
    char *eq=strchr(c->varlist,'=');
    if(!eq){ tea_err("pctile: newvar = expression is required:  pctile p = income, nquantiles(10)\n"); return 198; }
    char lhs[128]; snprintf(lhs,sizeof lhs,"%.*s",(int)(eq-c->varlist),c->varlist);
    char nm[64]="", a2[64]="";
    int nw=sscanf(lhs,"%63s %63s",nm,a2);
    if(nw==2 && (!strcmp(nm,"double")||!strcmp(nm,"float")||!strcmp(nm,"long")||!strcmp(nm,"int")||!strcmp(nm,"byte")))
        snprintf(nm,sizeof nm,"%s",a2);
    else if(nw!=1){ tea_err("pctile: one new variable before the = sign\n"); return 198; }
    { int nrc=check_new_varname(nm,"pctile"); if(nrc) return nrc; }
    if(var_find(c->f,nm)>=0){ tea_err("pctile: variable %s already defined\n", nm); return 110; }
    const char *rhs=eq+1; while(*rhs==' ')rhs++;
    if(!*rhs){ tea_err("pctile: an expression after the = sign\n"); return 198; }
    int nq; int rc=pct_nq(c,"pctile",&nq); if(rc) return rc;
    char gp[64]="";
    if(opt_value(c->options,"genp",gp,sizeof gp)){
        int nrc=check_new_varname(gp,"pctile"); if(nrc) return nrc;
        if(var_find(c->f,gp)>=0 || !strcmp(gp,nm)){ tea_err("pctile: variable %s already defined\n", gp); return 110; }
    }
    if((size_t)(nq-1) > c->f->nobs){
        tea_err("pctile: nquantiles(%d) needs %d rows for the quantiles, and the data has %zu\n", nq, nq-1, c->f->nobs); return 198; }
    XtW *s=NULL; size_t m=0; double W=0;
    rc=pct_sample(c,"pctile",rhs,&s,&m,&W); if(rc) return rc;
    Variable *nv=var_add(c->f,nm,VT_NUM);
    for(size_t i=0;i<c->f->nobs;i++) nv->num[i]=SV_MISS;
    if(m) for(int k=1;k<nq;k++) nv->num[k-1]=pct_quantile(s,m,W,(double)k/(double)nq);
    if(gp[0]){
        Variable *pv=var_add(c->f,gp,VT_NUM);
        for(size_t i=0;i<c->f->nobs;i++) pv->num[i]=SV_MISS;
        for(int k=1;k<nq;k++) pv->num[k-1]=100.0*(double)k/(double)nq;
    }
    free(s);
    return 0;
}
static int do__pctile(Cmd *c){
    const char *src=c->varlist; while(*src==' ')src++;
    if(!*src){ tea_err("_pctile: a variable or an expression:  _pctile income, percentiles(10 50 90)\n"); return 100; }
    int nq; int rc=pct_nq(c,"_pctile",&nq); if(rc) return rc;
    double pl[1000]; int np=0; char pb[2048]="";
    if(opt_value(c->options,"percentiles",pb,sizeof pb) || opt_value(c->options,"p",pb,sizeof pb)){
        /* numbers, and a(b)c for a, a+b, ..., c */
        char *sp=NULL;
        for(char *t=strtok_r(pb," ,",&sp); t; t=strtok_r(NULL," ,",&sp)){
            double a,b,d;
            if(sscanf(t,"%lf(%lf)%lf",&a,&b,&d)==3 && b>0){ for(double v=a; v<=d+1e-9 && np<1000; v+=b) pl[np++]=v; }
            else { char *e=NULL; a=strtod(t,&e); if(e==t || *e){ tea_err("_pctile: percentiles(): %s is no number\n",t); return 198; } if(np<1000) pl[np++]=a; }
        }
        for(int k=0;k<np;k++) if(!(pl[k]>0 && pl[k]<100)){ tea_err("_pctile: percentiles() are above 0 and below 100\n"); return 198; }
        if(!np){ tea_err("_pctile: percentiles() is a list of numbers\n"); return 198; }
    } else { for(int k=1;k<nq && np<1000;k++) pl[np++]=100.0*(double)k/(double)nq; }
    XtW *s=NULL; size_t m=0; double W=0;
    rc=pct_sample(c,"_pctile",src,&s,&m,&W); if(rc) return rc;
    if(!m){ free(s); tea_err("no observations\n"); return 2000; }
    for(int k=0;k<np;k++){
        char key[24], val[40];
        snprintf(key,sizeof key,"r(r%d)",k+1);
        snprintf(val,sizeof val,"%.17g",pct_quantile(s,m,W,pl[k]/100.0));
        mac_set(&c->ip->rret,key,val);
    }
    free(s);
    return 0;
}

/* drop a temporary workspace frame (e.g. the reshape result buffer) on
 * error paths: unlink from the frame list and free it. */
static void ws_drop_frame(Workspace *ws, Frame *R){
    for(Frame **pp=&ws->frames; *pp; pp=&(*pp)->next)
        if(*pp==R){ *pp=R->next; frame_clear(R); free(R->sortvars); free(R); break; }
}

/* Stata's reserved words — invalid as variable names (help naming):
 * _all _b byte _coef _cons double float if in int long _n _N _pi
 * _pred _rc _skip str# strL using with.  Note _merge is NOT reserved
 * (merge creates it as an ordinary variable). */
static bool tea_name_reserved(const char *s){
    static const char *R[] = {"_all","_b","byte","_coef","_cons","double",
        "float","if","in","int","long","_n","_N","_pi","_pred","_rc",
        "_skip","using","with",NULL};
    for(int i=0;R[i];i++) if(!strcmp(s,R[i])) return true;
    if(!strcmp(s,"strL")) return true;
    if(!strncmp(s,"str",3) && s[3]){          /* str1 .. str2045 */
        const char *p=s+3;
        while(isdigit((unsigned char)*p)) p++;
        if(!*p) return true;
    }
    return false;
}

/* validate a USER-chosen new variable name: identifier syntax + not
 * reserved.  Prints the error and returns Stata's r(198) on failure;
 * 0 when the name is acceptable.  Internal temporaries (__ prefix)
 * never come through here — this guards the user-facing creation
 * surfaces (generate, egen, rename, encode/decode, destring/tostring,
 * recode gen(), reshape). */
/* valid Stata identifier: [A-Za-z_][A-Za-z0-9_]*, at most 32 chars */
static bool valid_varname(const char *s){
    if(!s[0]) return false;
    if(!(isalpha((unsigned char)s[0]) || s[0]=='_')) return false;
    size_t L=0;
    for(const char *p=s; *p; p++,L++)
        if(!(isalnum((unsigned char)*p) || *p=='_')) return false;
    return L<=32;
}

static int check_new_varname(const char *nm, const char *cmdname){
    if(!valid_varname(nm)){
        tea_err("%s: %s invalid name\n", cmdname, nm);
        return 198;
    }
    if(tea_name_reserved(nm)){
        tea_err("%s: %s invalid name — %s is a reserved word\n", cmdname, nm, nm);
        return 198;
    }
    return 0;
}

/* ---- reshape (in-place; user must `frame copy` first if they want a copy) */
static int do_reshape(Cmd *c){
    const char *s=c->args; while(*s==' ')s++;
    char dir[8]=""; sscanf(s,"%7s",dir); s+=strlen(dir); while(*s==' ')s++;
    int islong = !strcmp(dir,"long");
    if(!islong && strcmp(dir,"wide")){ tea_err("reshape: specify long or wide\n"); return 198; }
    /* stubs are everything up to options; i()/j() are options */
    char head[1024]; const char *cm=strchr(s,',');
    snprintf(head,sizeof head,"%.*s",(int)(cm?cm-s:(long)strlen(s)),s);
    /* Trim trailing whitespace from head so we can tell empty-stubs from
     * stub-list-with-trailing-space. */
    for(int q=(int)strlen(head)-1; q>=0 && (head[q]==' '||head[q]=='\t'); q--) head[q]=0;

    char iopt[512]="",jopt[64]="";
    opt_value(c->options,"i",iopt,sizeof iopt);
    opt_value(c->options,"j",jopt,sizeof jopt);

    /* Diagnostic for the most common mistakes: no stubs, no options, or
     * options written before the comma (as if Stata took options inline). */
    if(!head[0] && !iopt[0] && !jopt[0]){
        tea_err("reshape: stub list and options missing.  Syntax is:\n"
                "          reshape long  stub [stub ...] , i(idvars) j(jvar)\n"
                "          reshape wide  stub [stub ...] , i(idvars) j(jvar)\n"
                "        Example:  reshape long v, i(country_id) j(year)\n");
        return 198;
    }
    if(!head[0]){
        tea_err("reshape: no stub list before the comma.\n"
                "        Syntax: reshape %s  stub [stub ...] , i(...) j(...)\n"
                "        (the stub is the prefix of variables like v1980, v1981, ... — pass just 'v')\n",
                dir);
        return 198;
    }
    if(!iopt[0] && !jopt[0]){
        /* Common cause: user put i()/j() before the comma, where they look
         * like stubs.  Detect that and say so. */
        if(strstr(head,"i(") || strstr(head,"j(")){
            tea_err("reshape: i() and j() are options — they go AFTER the comma.\n"
                    "        Got:    reshape %s %s\n"
                    "        Try:    reshape %s STUB, i(...) j(...)\n", dir, head, dir);
        } else {
            tea_err("reshape: i() and j() required.\n"
                    "        Try:  reshape %s %s, i(idvars) j(jvar)\n", dir, head);
        }
        return 198;
    }
    if(!iopt[0]){ tea_err("reshape: i() option required (the id variable(s) per row in long form)\n"); return 198; }
    if(!jopt[0]){ tea_err("reshape: j() option required (the variable holding the level, e.g. 'year')\n"); return 198; }

    char jname[64]; sscanf(jopt,"%63s",jname);
    /* stub names: tokens in head.  In Stata, 'reshape long stub' takes the
     * literal stub, not a wildcard pattern.  Resolve wildcards by stripping
     * trailing '*' or '?' from each token (treat the prefix as the stub). */
    char stubs[32][33]; int ns=0;
    { char hb[1024]; snprintf(hb,sizeof hb,"%s",head);
        char *sv=NULL;
        for(char *t=strtok_r(hb," \t",&sv); t && ns<32; t=strtok_r(NULL," \t",&sv)){
            /* strip trailing wildcards to recover the stub */
            size_t L=strlen(t);
            while(L && (t[L-1]=='*'||t[L-1]=='?')) t[--L]=0;
            if(L) snprintf(stubs[ns++],33,"%s",t);
        }
    }
    if(ns==0){ tea_err("reshape: at least one stub required\n"); return 198; }
    bool jstr = opt_present(c->options,"string");
    int *iv=NULL,niv=varlist_expand(c->f,iopt,&iv);
    if(niv<1){ tea_err("reshape: i() vars not found\n"); free(iv); return 111; }

    /* result built in a separate frame, then swapped into the current frame. */
    Frame *Rsrc = c->f;
    Frame *R=frame_create(c->ws,"__reshape_res");

    if(islong){
        { int nrc = check_new_varname(jname, "reshape long: j()");
          if(nrc){ ws_drop_frame(c->ws,R); free(iv); return nrc; } }
        /* the new j column must not collide with an existing variable */
        if(var_find(Rsrc,jname)>=0){
            tea_err("reshape long: variable %s already exists — choose another j() name\n",jname);
            ws_drop_frame(c->ws,R); free(iv); return 110;
        }
        /* Discover j levels from columns named stub<level>.
         *   numeric j (default): the suffix must parse fully as a number
         *   string  j (,string): any non-empty suffix is a level
         * Levels are kept SORTED in dynamically grown arrays.  (The old
         * fixed levels[512] with `nl<512` silently DROPPED level 513
         * onward — a data-loss hazard: real WB pulls have ~1900 codes.) */
        int nl=0,lcap=0; double *nlev=NULL; char **slev=NULL;
        unsigned char *isstub=calloc((size_t)Rsrc->nvar,1);
        int *cv=NULL;                              /* carried column indices */
        #define LONG_BAIL(rc_) do{ ws_drop_frame(c->ws,R); free(iv); free(isstub); free(cv); \
            if(slev){for(int q_=0;q_<nl;q_++)free(slev[q_]);} free(slev); free(nlev); return rc_; }while(0)
        for(int j=0;j<Rsrc->nvar;j++){ const char *nm=Rsrc->vars[j].name;
            for(int sIdx=0;sIdx<ns;sIdx++){ size_t L=strlen(stubs[sIdx]);
                if(strncmp(nm,stubs[sIdx],L)||!nm[L]) continue;
                if(jstr){
                    const char *lv=nm+L;
                    int l2=0,h2=nl-1,found=0;
                    while(l2<=h2){ int m=(l2+h2)/2; int cc=strcmp(slev[m],lv);
                        if(cc==0){found=1;break;} if(cc<0)l2=m+1; else h2=m-1; }
                    if(!found){
                        if(nl==lcap){ lcap=lcap?lcap*2:64; slev=realloc(slev,(size_t)lcap*sizeof(char*)); }
                        memmove(slev+l2+1,slev+l2,(size_t)(nl-l2)*sizeof(char*));
                        slev[l2]=strdup(lv); nl++;
                    }
                } else {
                    char *e; double lv=strtod(nm+L,&e);
                    if(*e) continue;              /* suffix not numeric: not a match */
                    int l2=0,h2=nl-1,found=0;
                    while(l2<=h2){ int m=(l2+h2)/2;
                        if(nlev[m]==lv){found=1;break;} if(nlev[m]<lv)l2=m+1; else h2=m-1; }
                    if(!found){
                        if(nl==lcap){ lcap=lcap?lcap*2:64; nlev=realloc(nlev,(size_t)lcap*sizeof(double)); }
                        memmove(nlev+l2+1,nlev+l2,(size_t)(nl-l2)*sizeof(double));
                        nlev[l2]=lv; nl++;
                    }
                }
                isstub[j]=1; break;
            }
        }
        if(nl==0){ tea_err("reshape long: no variables matching stub(s) found\n"); LONG_BAIL(111); }

        /* Validate: per stub, all matched variables must share ONE type.
         * Also error if an i() var is itself matched by a stub. */
        for(int sIdx=0;sIdx<ns;sIdx++){
            char numvars[32][64]; int n_num=0;
            char strvars[32][64]; int n_str=0;
            for(int a=0;a<nl;a++){
                char probe[80];
                if(jstr) snprintf(probe,sizeof probe,"%s%s",stubs[sIdx],slev[a]);
                else     snprintf(probe,sizeof probe,"%s%g",stubs[sIdx],nlev[a]);
                int pv=var_find(Rsrc,probe); if(pv<0) continue;
                if(Rsrc->vars[pv].type==VT_NUM && n_num<32) snprintf(numvars[n_num++],64,"%s",probe);
                else if(Rsrc->vars[pv].type==VT_STR && n_str<32) snprintf(strvars[n_str++],64,"%s",probe);
                for(int q=0;q<niv;q++){
                    if(pv == iv[q]){
                        tea_err("reshape long: variable %s appears in both i() and the stub list\n", probe);
                        LONG_BAIL(198);
                    }
                }
            }
            if(n_num > 0 && n_str > 0){
                char num_list[512]={0}, str_list[512]={0};
                for(int q=0;q<n_num;q++){
                    if(q) strncat(num_list, " ", sizeof num_list-strlen(num_list)-1);
                    strncat(num_list, numvars[q], sizeof num_list-strlen(num_list)-1);
                }
                for(int q=0;q<n_str;q++){
                    if(q) strncat(str_list, " ", sizeof str_list-strlen(str_list)-1);
                    strncat(str_list, strvars[q], sizeof str_list-strlen(str_list)-1);
                }
                tea_err(
                  "reshape long: stub '%s' matches variables of different types:\n"
                  "    numeric: %s\n"
                  "    string:  %s\n"
                  "  All variables collapsing into a single stub must have the same type.\n"
                  "  Drop the variables you don't want before reshape, e.g.:\n"
                  "      drop %s\n"
                  "      reshape long %s, i(...) j(...)\n",
                  stubs[sIdx], num_list, str_list,
                  n_str <= n_num ? str_list : num_list,
                  stubs[sIdx]);
                LONG_BAIL(109);
            }
        }

        /* Carried variables: everything that is not an i() var and not a
         * stub-matched column comes along, replicated across the j-rows of
         * its wide observation.  (Stata semantics — the old code silently
         * DROPPED them, e.g. IndicatorName vanished after reshape long.) */
        int ncv=0,ccap=0;
        for(int j=0;j<Rsrc->nvar;j++){
            if(isstub[j]) continue;
            int isI=0; for(int q=0;q<niv;q++) if(iv[q]==j){isI=1;break;}
            if(isI) continue;
            for(int sIdx=0;sIdx<ns;sIdx++) if(!strcmp(Rsrc->vars[j].name,stubs[sIdx])){
                tea_err("reshape long: variable %s conflicts with the stub output name\n",stubs[sIdx]);
                LONG_BAIL(110);
            }
            if(ncv==ccap){ ccap=ccap?ccap*2:16; cv=realloc(cv,(size_t)ccap*sizeof(int)); }
            cv[ncv++]=j;
        }

        /* result columns: i vars, j var, one per stub, then carried vars.
         * Formats and variable labels survive on i and carried columns. */
        for(int q=0;q<niv;q++){ Variable*sv=&Rsrc->vars[iv[q]]; Variable*d=var_add(R,sv->name,sv->type);
            snprintf(d->format,33,"%s",sv->format); snprintf(d->vlabel,81,"%s",sv->vlabel); snprintf(d->vallab,33,"%s",sv->vallab); }
        var_add(R,jname,jstr?VT_STR:VT_NUM);
        int stubcol[32];
        for(int sIdx=0;sIdx<ns;sIdx++){ VarType t=VT_NUM; char probe[80];
            for(int a=0;a<nl;a++){
                if(jstr) snprintf(probe,sizeof probe,"%s%s",stubs[sIdx],slev[a]);
                else     snprintf(probe,sizeof probe,"%s%g",stubs[sIdx],nlev[a]);
                int pv=var_find(Rsrc,probe); if(pv>=0){t=Rsrc->vars[pv].type;break;} }
            var_add(R,stubs[sIdx],t); stubcol[sIdx]=R->nvar-1; }
        int carrybase=R->nvar;
        for(int q=0;q<ncv;q++){ Variable*sv=&Rsrc->vars[cv[q]]; Variable*d=var_add(R,sv->name,sv->type);
            snprintf(d->format,33,"%s",sv->format); snprintf(d->vlabel,81,"%s",sv->vlabel); snprintf(d->vallab,33,"%s",sv->vallab); }

        /* precompute the source column of each (stub, level) once — the old
         * per-cell var_find was an O(rows x levels x vars) name scan */
        int *pvmat=malloc((size_t)ns*(size_t)nl*sizeof(int));
        for(int sIdx=0;sIdx<ns;sIdx++)for(int a=0;a<nl;a++){ char nm2[80];
            if(jstr) snprintf(nm2,sizeof nm2,"%s%s",stubs[sIdx],slev[a]);
            else     snprintf(nm2,sizeof nm2,"%s%g",stubs[sIdx],nlev[a]);
            pvmat[sIdx*nl+a]=var_find(Rsrc,nm2); }

        frame_set_nobs(R,Rsrc->nobs*(size_t)nl);
        progress_begin("reshape long", Rsrc->nobs*(size_t)nl);
        size_t on=0;
        for(size_t r=0;r<Rsrc->nobs;r++) for(int a=0;a<nl;a++){
            progress_step(1);
            for(int q=0;q<niv;q++){ Variable*S=&Rsrc->vars[iv[q]],*D=&R->vars[q];
                if(S->type==VT_NUM)D->num[on]=S->num[r]; else str_set(D,on,S->str[r]); }
            if(jstr) str_set(&R->vars[niv],on,slev[a]); else R->vars[niv].num[on]=nlev[a];
            for(int sIdx=0;sIdx<ns;sIdx++){ int pv=pvmat[sIdx*nl+a]; Variable*D=&R->vars[stubcol[sIdx]];
                if(pv<0){ if(D->type==VT_NUM)D->num[on]=SV_MISS; else str_set(D,on,""); }
                else { Variable*S=&Rsrc->vars[pv]; if(S->type==VT_NUM)D->num[on]=S->num[r]; else str_set(D,on,S->str[r]); } }
            for(int q=0;q<ncv;q++){ Variable*S=&Rsrc->vars[cv[q]],*D=&R->vars[carrybase+q];
                if(S->type==VT_NUM)D->num[on]=S->num[r]; else str_set(D,on,S->str[r]); }
            on++;
        }
        progress_end();
        free(pvmat); free(cv); free(isstub);
        if(slev){for(int q=0;q<nl;q++)free(slev[q]);} free(slev); free(nlev);
        #undef LONG_BAIL
    } else {
        /* ---- reshape wide ------------------------------------------------ */
        int jv=var_find(Rsrc,jname);
        if(jv<0){ tea_err("reshape: j var %s not found\n",jname);
            ws_drop_frame(c->ws,R); free(iv); return 111; }
        bool jv_is_str=(Rsrc->vars[jv].type==VT_STR);
        if(jv_is_str && !jstr){
            tea_err("reshape wide: j variable %s is a string — add the string option:\n"
                    "        reshape wide %s, i(%s) j(%s) string\n", jname, head, iopt, jname);
            ws_drop_frame(c->ws,R); free(iv); return 109;
        }
        if(!jv_is_str && jstr){
            tea_err("reshape wide: string option given but j variable %s is numeric\n",jname);
            ws_drop_frame(c->ws,R); free(iv); return 109;
        }
        frame_physical_sort(Rsrc,iv,niv,NULL);
        size_t *lo=NULL,*hi=NULL; int ng=by_groups(Rsrc,iv,niv,&lo,&hi);
        int nl=0,lcap=0; double *nlev=NULL; char **slev=NULL;
        int *srccol=NULL; int *carr=NULL; unsigned char *seen=NULL;
        #define WIDE_BAIL(rc_) do{ ws_drop_frame(c->ws,R); free(iv); free(lo); free(hi); \
            if(slev){for(int q_=0;q_<nl;q_++)free(slev[q_]);} free(slev); free(nlev); \
            free(srccol); free(carr); free(seen); return rc_; }while(0)

        /* distinct j levels, kept sorted (binary-search insert).  A missing
         * or empty j value cannot name a column — Stata errors, so do we. */
        progress_begin("reshape wide (scan)", Rsrc->nobs);
        for(size_t r=0;r<Rsrc->nobs;r++){
            progress_step(1);
            if(jstr){
                const char *x=Rsrc->vars[jv].str[r]; if(!x) x="";
                if(!x[0]){ tea_err("reshape wide: j variable %s has empty values\n",jname); WIDE_BAIL(498); }
                int l2=0,h2=nl-1,found=0;
                while(l2<=h2){ int m=(l2+h2)/2; int cc=strcmp(slev[m],x);
                    if(cc==0){found=1;break;} if(cc<0)l2=m+1; else h2=m-1; }
                if(!found){
                    if(nl==lcap){ lcap=lcap?lcap*2:64; slev=realloc(slev,(size_t)lcap*sizeof(char*)); }
                    memmove(slev+l2+1,slev+l2,(size_t)(nl-l2)*sizeof(char*));
                    slev[l2]=strdup(x); nl++;
                }
            } else {
                double x=Rsrc->vars[jv].num[r];
                if(sv_is_miss(x)){ tea_err("reshape wide: j variable %s has missing values\n",jname); WIDE_BAIL(498); }
                int l2=0,h2=nl-1,found=0;
                while(l2<=h2){ int m=(l2+h2)/2;
                    if(nlev[m]==x){found=1;break;} if(nlev[m]<x)l2=m+1; else h2=m-1; }
                if(!found){
                    if(nl==lcap){ lcap=lcap?lcap*2:64; nlev=realloc(nlev,(size_t)lcap*sizeof(double)); }
                    memmove(nlev+l2+1,nlev+l2,(size_t)(nl-l2)*sizeof(double));
                    nlev[l2]=x; nl++;
                }
            }
        }

        progress_end();
        /* stub source columns must exist in the long data */
        srccol=malloc((size_t)ns*sizeof(int));
        for(int sIdx=0;sIdx<ns;sIdx++){
            srccol[sIdx]=var_find(Rsrc,stubs[sIdx]);
            if(srccol[sIdx]<0){ tea_err("reshape wide: variable %s not found\n",stubs[sIdx]); WIDE_BAIL(111); }
        }

        /* i vars first (formats and labels survive) */
        for(int q=0;q<niv;q++){ Variable*sv=&Rsrc->vars[iv[q]]; Variable*d=var_add(R,sv->name,sv->type);
            snprintf(d->format,33,"%s",sv->format); snprintf(d->vlabel,81,"%s",sv->vlabel); snprintf(d->vallab,33,"%s",sv->vallab); }
        /* stub x level columns; every generated name must be a valid
         * identifier and unique — fail loud, never mangle silently */
        int base[32];
        for(int sIdx=0;sIdx<ns;sIdx++){ VarType t=Rsrc->vars[srccol[sIdx]].type;
            base[sIdx]=R->nvar;
            for(int a=0;a<nl;a++){ char nm2[128];
                if(jstr) snprintf(nm2,sizeof nm2,"%s%s",stubs[sIdx],slev[a]);
                else     snprintf(nm2,sizeof nm2,"%s%g",stubs[sIdx],nlev[a]);
                if(valid_varname(nm2) && tea_name_reserved(nm2)){
                    tea_err("reshape wide: generated name %s is a reserved word\n", nm2);
                    WIDE_BAIL(198);
                }
                if(!valid_varname(nm2)){
                    tea_err("reshape wide: generated name %s is not a valid variable name (%s).\n"
                            "        j values must form valid identifiers when appended to the stub —\n"
                            "        clean them first, e.g.:  gen %s_safe = strtoname(%s)\n",
                            nm2, strlen(nm2)>32?"longer than 32 chars":"invalid characters",
                            jname, jname);
                    WIDE_BAIL(198);
                }
                if(var_find(R,nm2)>=0){
                    tea_err("reshape wide: generated column %s collides with an existing name\n",nm2);
                    WIDE_BAIL(110);
                }
                var_add(R,nm2,t);
            }
        }
        /* carried variables: not i, not j, not a stub column.  They must be
         * constant within each i() group (Stata r(9)) — checked below. */
        int ncarr=0; carr=malloc((size_t)Rsrc->nvar*sizeof(int));
        for(int j2=0;j2<Rsrc->nvar;j2++){
            if(j2==jv) continue;
            int skip=0;
            for(int q=0;q<niv;q++) if(iv[q]==j2){skip=1;break;}
            for(int sIdx=0;sIdx<ns && !skip;sIdx++) if(srccol[sIdx]==j2) skip=1;
            if(skip) continue;
            if(var_find(R,Rsrc->vars[j2].name)>=0){
                tea_err("reshape wide: variable %s collides with a generated column name\n",Rsrc->vars[j2].name);
                WIDE_BAIL(110);
            }
            carr[ncarr++]=j2;
        }
        int carrybase=R->nvar;
        for(int q=0;q<ncarr;q++){ Variable*sv=&Rsrc->vars[carr[q]]; Variable*d=var_add(R,sv->name,sv->type);
            snprintf(d->format,33,"%s",sv->format); snprintf(d->vlabel,81,"%s",sv->vlabel); snprintf(d->vallab,33,"%s",sv->vallab); }

        frame_set_nobs(R,(size_t)ng);
        progress_begin("reshape wide", (size_t)ng);
        seen=malloc((size_t)(nl>0?nl:1));
        for(int g=0;g<ng;g++){
            progress_step(1);
            for(int q=0;q<niv;q++){ Variable*S=&Rsrc->vars[iv[q]],*D=&R->vars[q];
                if(S->type==VT_NUM)D->num[g]=S->num[lo[g]]; else str_set(D,g,S->str[lo[g]]); }
            /* carried: copy from the first row of the group; verify constancy */
            for(int q=0;q<ncarr;q++){
                Variable*S=&Rsrc->vars[carr[q]],*D=&R->vars[carrybase+q];
                if(S->type==VT_NUM){ double v0=S->num[lo[g]];
                    for(size_t r=lo[g]+1;r<=hi[g];r++){ double v=S->num[r];
                        if(!(v==v0 || (sv_is_miss(v)&&sv_is_miss(v0)))){
                            tea_err("reshape wide: variable %s is not constant within i() groups —\n"
                                    "        drop it, or add it to i() if it identifies rows\n",S->name);
                            WIDE_BAIL(9); } }
                    D->num[g]=v0;
                } else { const char *v0=S->str[lo[g]]?S->str[lo[g]]:"";
                    for(size_t r=lo[g]+1;r<=hi[g];r++){ const char *v=S->str[r]?S->str[r]:"";
                        if(strcmp(v,v0)){
                            tea_err("reshape wide: variable %s is not constant within i() groups —\n"
                                    "        drop it, or add it to i() if it identifies rows\n",S->name);
                            WIDE_BAIL(9); } }
                    str_set(D,g,v0);
                }
            }
            /* spread stubs by j level (binary search into the sorted levels);
             * a j value repeating within a group is a data error (Stata r(9)),
             * not a last-write-wins overwrite */
            memset(seen,0,(size_t)(nl>0?nl:1));
            for(size_t r=lo[g];r<=hi[g];r++){
                int idx=-1;
                if(jstr){ const char *x=Rsrc->vars[jv].str[r]; if(!x)x="";
                    int l2=0,h2=nl-1;
                    while(l2<=h2){ int m=(l2+h2)/2; int cc=strcmp(slev[m],x);
                        if(cc==0){idx=m;break;} if(cc<0)l2=m+1; else h2=m-1; } }
                else { double x=Rsrc->vars[jv].num[r];
                    int l2=0,h2=nl-1;
                    while(l2<=h2){ int m=(l2+h2)/2;
                        if(nlev[m]==x){idx=m;break;} if(nlev[m]<x)l2=m+1; else h2=m-1; } }
                if(idx<0){ tea_err("reshape wide: internal error: j level lookup failed\n"); WIDE_BAIL(499); }
                if(seen[idx]){
                    tea_err("reshape wide: values of %s are not unique within i() groups\n",jname);
                    WIDE_BAIL(9);
                }
                seen[idx]=1;
                for(int sIdx=0;sIdx<ns;sIdx++){ Variable*S=&Rsrc->vars[srccol[sIdx]]; Variable*D=&R->vars[base[sIdx]+idx];
                    if(S->type==VT_NUM)D->num[g]=S->num[r]; else str_set(D,g,S->str[r]); }
            }
        }
        progress_end();
        /* column order: the i variables, then for each j value the stubs
         * in the order given (inc80 ue80 inc81 ue81 ...), then the
         * variables carried along */
        if(ns > 1 && nl > 1){
            int nmid = ns * nl;
            Variable *tmp = malloc((size_t)nmid * sizeof *tmp);
            for(int a=0;a<nl;a++) for(int sIdx=0;sIdx<ns;sIdx++)
                tmp[a*ns + sIdx] = R->vars[base[sIdx] + a];
            memcpy(&R->vars[niv], tmp, (size_t)nmid * sizeof *tmp);
            free(tmp);
        }
        if(slev){for(int q=0;q<nl;q++)free(slev[q]);} free(slev); free(nlev);
        free(srccol); free(carr); free(seen);
        free(lo); free(hi);
        #undef WIDE_BAIL
    }

    /* swap R's contents into the active frame, then drop R from the workspace. */
    frame_clear(c->f);
    c->f->vars=R->vars; c->f->nvar=R->nvar; c->f->cap_var=R->cap_var; c->f->nobs=R->nobs;
    R->vars=NULL; R->nvar=R->cap_var=0; R->nobs=0;
    for(Frame**pp=&c->ws->frames;*pp;pp=&(*pp)->next)
        if(*pp==R){ *pp=R->next; free(R->sortvars); free(R); break; }
    frame_unsort(c->f);
    frame_rows_replaced(c->f);
    frame_ts_declare(c->f, -1, -1);     /* a new layout: xtset it again */

    if(!c->quiet) printf("(reshaped %s; now %d vars, %zu obs)\n",
                         islong?"long":"wide", c->f->nvar, c->f->nobs);
    free(iv);
    return 0;
}

/* ---- recode ------------------------------------------------------------ */
typedef struct { int kind; double a,b,to; int has_to; } RRule;
/* kind: 0=value/range, 1=missing, 2=nonmissing, 3=else */
/* ---- encode / decode --------------------------------------------------- */
/* encode oldstrvar, generate(newvar) [label(lblname)]
 *   Map a string variable's distinct values to integers 1..K, attach a value
 *   label so list/describe show the original strings.  Missing/empty strings
 *   map to system missing.  Order: alphabetical.  Matches Stata's behavior. */
static int do_encode(Cmd *c){
    char src[64]=""; sscanf(c->varlist,"%63s",src);
    if(!src[0]){ tea_err("encode: source variable required\n"); return 198; }
    char newvar[64]=""; opt_value(c->options,"generate",newvar,sizeof newvar);
    if(!newvar[0]) opt_value(c->options,"gen",newvar,sizeof newvar);
    if(!newvar[0]){ tea_err("encode: generate(newvar) required\n"); return 198; }
    { int nrc = check_new_varname(newvar, "encode"); if(nrc) return nrc; }
    char lbl[64]=""; opt_value(c->options,"label",lbl,sizeof lbl);
    if(!lbl[0]) snprintf(lbl, sizeof lbl, "%s", newvar);

    int si = var_find(c->f, src);
    if(si < 0){ tea_err("encode: %s not found\n",src); return 111; }
    Variable *sv = &c->f->vars[si];
    if(sv->type != VT_STR){ tea_err("encode: %s must be string\n",src); return 109; }
    if(var_find(c->f, newvar) >= 0){ tea_err("encode: %s already exists\n",newvar); return 110; }

    /* collect distinct non-empty values */
    char **uniq = NULL; int K = 0;
    for(size_t i=0;i<c->f->nobs;i++){
        const char *s = sv->str[i]; if(!s || !s[0]) continue;
        int found = 0;
        for(int k=0;k<K;k++) if(!strcmp(uniq[k], s)){ found=1; break; }
        if(!found){ uniq = realloc(uniq, (K+1)*sizeof(char*)); uniq[K++] = strdup(s); }
    }
    /* sort uniq ascending so encoding is deterministic */
    for(int i=0;i<K;i++) for(int j=i+1;j<K;j++)
        if(strcmp(uniq[i], uniq[j]) > 0){ char *t=uniq[i]; uniq[i]=uniq[j]; uniq[j]=t; }

    /* create the new numeric variable */
    Variable *nv = var_add(c->f, newvar, VT_NUM);
    snprintf(nv->vlabel, sizeof nv->vlabel, "%s", lbl);

    /* register value label set */
    VLabel *L = vlabel_ensure(c->ws, lbl);
    for(int k=0;k<K;k++) vlabel_put(L, (double)(k+1), uniq[k]);

    /* fill the new variable */
    long mapped = 0;
    for(size_t i=0;i<c->f->nobs;i++){
        const char *s = sv->str[i];
        if(!s || !s[0]){ nv->num[i] = SV_MISS; continue; }
        int code = -1;
        for(int k=0;k<K;k++) if(!strcmp(uniq[k], s)){ code = k+1; break; }
        nv->num[i] = code>0 ? (double)code : SV_MISS;
        if(code>0) mapped++;
    }
    if(!c->quiet) printf("(%d distinct values encoded; %ld obs mapped)\n", K, mapped);

    for(int k=0;k<K;k++) free(uniq[k]); free(uniq);
    return 0;
}

/* decode encvar, generate(newstrvar)
 *   Inverse of encode: numeric+vlabel -> string variable. */
static int do_decode(Cmd *c){
    char src[64]=""; sscanf(c->varlist,"%63s",src);
    if(!src[0]){ tea_err("decode: source variable required\n"); return 198; }
    char newvar[64]=""; opt_value(c->options,"generate",newvar,sizeof newvar);
    if(!newvar[0]) opt_value(c->options,"gen",newvar,sizeof newvar);
    if(!newvar[0]){ tea_err("decode: generate(newvar) required\n"); return 198; }
    { int nrc = check_new_varname(newvar, "decode"); if(nrc) return nrc; }

    int si = var_find(c->f, src);
    if(si < 0){ tea_err("decode: %s not found\n",src); return 111; }
    Variable *sv = &c->f->vars[si];
    if(sv->type != VT_NUM){ tea_err("decode: %s must be numeric\n",src); return 109; }
    if(var_find(c->f, newvar) >= 0){ tea_err("decode: %s already exists\n",newvar); return 110; }
    VLabel *L = sv->vlabel[0] ? vlabel_get(c->ws, sv->vlabel) : NULL;
    if(!L){ tea_err("decode: %s has no value label attached\n",src); return 198; }

    Variable *nv = var_add(c->f, newvar, VT_STR);
    long mapped = 0;
    for(size_t i=0;i<c->f->nobs;i++){
        free(nv->str[i]);            /* free the empty placeholder from var_add */
        double x = sv->num[i];
        if(sv_is_miss(x)){ nv->str[i] = strdup(""); continue; }
        const char *txt = NULL;
        for(VLItem *it=L->items; it; it=it->next) if(it->val == x){ txt = it->txt; break; }
        nv->str[i] = strdup(txt ? txt : "");
        if(txt) mapped++;
    }
    if(!c->quiet) printf("(%ld obs decoded)\n", mapped);
    return 0;
}

/* ---- destring / tostring ----------------------------------------------- */

/* parse_destring: try to interpret a string as a number.
 *   Returns 1 on success (out = the parsed value), 0 on failure.
 *   Empty strings and the literal "." return success with missing.
 *   `ignore` is an optional set of characters to strip first (e.g. "$,"). */
static int parse_destring(const char *s, const char *ignore, double *out){
    if(!s || !s[0]){ *out = SV_MISS; return 1; }
    /* "." or ".a"–".z" are missing values */
    if(s[0]=='.' && (s[1]==0 || (s[1]>='a'&&s[1]<='z'&&s[2]==0))){ *out = SV_MISS; return 1; }
    char buf[128]; int bi=0;
    for(int i=0; s[i] && bi<127; i++){
        if(ignore && strchr(ignore, s[i])) continue;
        /* also strip whitespace (Stata behavior) */
        if(isspace((unsigned char)s[i])) continue;
        buf[bi++] = s[i];
    }
    buf[bi] = 0;
    if(bi == 0){ *out = SV_MISS; return 1; }
    char *end;
    double v = strtod(buf, &end);
    if(*end != 0) return 0;        /* leftover non-numeric content */
    *out = v;
    return 1;
}

/* destring varlist, {replace | generate(stub)} [force] [ignore("chars")]
 *   Convert string variables to numeric.  Without 'force', refuses if any
 *   value can't be parsed (Stata behavior).  With 'force', non-parseable
 *   values become missing. */
static int do_destring(Cmd *c){
    int *vs=NULL,nv=varlist_expand(c->f,c->varlist,&vs);
    if(nv<0){ tea_err("destring: variable not found\n"); return 111; }
    bool do_replace = opt_present(c->options,"replace");
    bool do_force   = opt_present(c->options,"force");
    char gen_stub[64]="";
    opt_value(c->options,"generate",gen_stub,sizeof gen_stub);
    if(!gen_stub[0]) opt_value(c->options,"gen",gen_stub,sizeof gen_stub);
    char ignore[64]="";
    opt_value(c->options,"ignore",ignore,sizeof ignore);
    /* strip surrounding quotes from ignore */
    if(ignore[0]=='"'){ char *e=strrchr(ignore,'"'); if(e>ignore)*e=0; memmove(ignore,ignore+1,strlen(ignore+1)+1); }

    if(!do_replace && !gen_stub[0]){
        tea_err("destring: must specify ',replace' or ',generate(stub)'\n");
        free(vs); return 198;
    }
    if(do_replace && gen_stub[0]){
        tea_err("destring: cannot specify both ',replace' and ',generate()'\n");
        free(vs); return 198;
    }

    /* First pass: validate that everything parses (unless ,force). */
    if(!do_force){
        for(int k=0;k<nv;k++){
            Variable *v = &c->f->vars[vs[k]];
            if(v->type != VT_STR) continue;
            for(size_t i=0;i<c->f->nobs;i++){
                double tmp;
                if(!parse_destring(v->str[i], ignore[0]?ignore:NULL, &tmp)){
                    tea_err("destring: %s contains non-numeric value at obs %zu: %s\n"
                            "         (use ',force' to convert anyway, replacing with missing)\n",
                            v->name, i+1, v->str[i]);
                    free(vs); return 109;
                }
            }
        }
    }

    /* Second pass: do the conversion. */
    long changed=0, bad=0;
    for(int k=0;k<nv;k++){
        Variable *src = &c->f->vars[vs[k]];
        if(src->type != VT_STR){
            /* already numeric — skip silently (Stata behavior) */
            continue;
        }
        /* gather the numeric values into a buffer */
        double *vals = malloc(c->f->nobs * sizeof(double));
        for(size_t i=0;i<c->f->nobs;i++){
            double tmp;
            if(parse_destring(src->str[i], ignore[0]?ignore:NULL, &tmp)){
                vals[i] = tmp;
            } else {
                /* must be ,force path here since pass 1 would have rejected */
                vals[i] = SV_MISS;
                bad++;
            }
        }
        if(do_replace){
            /* in-place: free the string storage, switch type, install nums */
            for(size_t i=0;i<c->f->nobs;i++) free(src->str[i]);
            free(src->str); src->str = NULL;
            src->type = VT_NUM;
            src->num = vals;            /* take ownership */
            src->cap = c->f->nobs;      /* swapped storage: cap = new alloc */
            snprintf(src->format, sizeof src->format, "%%9.0g");
        } else {
            /* gen(stub): create stub<varname> or use stub directly if 1 var */
            char newname[64];
            if(nv == 1) snprintf(newname, sizeof newname, "%s", gen_stub);
            else snprintf(newname, sizeof newname, "%s%s", gen_stub, src->name);
            { int nrc = check_new_varname(newname, "destring");
              if(nrc){ free(vals); free(vs); return nrc; } }
            if(var_find(c->f, newname) >= 0){
                tea_err("destring: %s already exists\n", newname);
                free(vals); free(vs); return 110;
            }
            Variable *dst = var_add(c->f, newname, VT_NUM);
            memcpy(dst->num, vals, c->f->nobs * sizeof(double));
            free(vals);
        }
        changed++;
    }
    if(!c->quiet){
        if(do_force && bad)
            printf("(%ld var%s converted; %ld value%s set to missing)\n",
                   changed, changed==1?"":"s", bad, bad==1?"":"s");
        else
            printf("(%ld var%s converted)\n", changed, changed==1?"":"s");
    }
    free(vs);
    return 0;
}

/* tostring varlist, {replace | generate(stub)} [force] [format(%fmt)]
 *   Convert numeric variables to string.  Without 'force', refuses if the
 *   conversion would lose information (a non-integer when default format
 *   produces an integer).  With 'force', always converts using format(). */
static int do_tostring(Cmd *c){
    int *vs=NULL,nv=varlist_expand(c->f,c->varlist,&vs);
    if(nv<0){ tea_err("tostring: variable not found\n"); return 111; }
    bool do_replace = opt_present(c->options,"replace");
    bool do_force   = opt_present(c->options,"force");
    char gen_stub[64]="";
    opt_value(c->options,"generate",gen_stub,sizeof gen_stub);
    if(!gen_stub[0]) opt_value(c->options,"gen",gen_stub,sizeof gen_stub);
    char fmt[32]="%.10g";
    char fmt_user[32]="";
    if(opt_value(c->options,"format",fmt_user,sizeof fmt_user) && fmt_user[0])
        snprintf(fmt, sizeof fmt, "%s", fmt_user);

    if(!do_replace && !gen_stub[0]){
        tea_err("tostring: must specify ',replace' or ',generate(stub)'\n");
        free(vs); return 198;
    }
    long changed = 0;
    for(int k=0;k<nv;k++){
        Variable *src = &c->f->vars[vs[k]];
        if(src->type != VT_NUM){ continue; }  /* already string */
        /* Allocate string storage */
        char **strs = malloc(c->f->nobs * sizeof(char*));
        bool lossy = false;
        for(size_t i=0;i<c->f->nobs;i++){
            double x = src->num[i];
            char buf[64];
            if(sv_is_miss(x)){ buf[0]='.'; buf[1]=0; }
            else snprintf(buf, sizeof buf, fmt, x);
            strs[i] = strdup(buf);
            /* lossy check (not in ,force): does buf round-trip back to x? */
            if(!do_force && !sv_is_miss(x)){
                char *e; double back = strtod(buf, &e);
                if(*e != 0 || back != x) lossy = true;
            }
        }
        if(!do_force && lossy){
            for(size_t i=0;i<c->f->nobs;i++) free(strs[i]);
            free(strs);
            tea_err("tostring: %s cannot be converted reversibly under format '%s'\n"
                    "          (use ',force' to convert anyway, or pass ',format(...)')\n",
                    src->name, fmt);
            free(vs); return 109;
        }
        if(do_replace){
            free(src->num); src->num = NULL;
            src->type = VT_STR;
            src->str = strs;
            src->cap = c->f->nobs;   /* swapped storage: cap = new alloc */
            snprintf(src->format, sizeof src->format, "%%9s");
        } else {
            char newname[64];
            if(nv == 1) snprintf(newname, sizeof newname, "%s", gen_stub);
            else snprintf(newname, sizeof newname, "%s%s", gen_stub, src->name);
            { int nrc = check_new_varname(newname, "tostring");
              if(nrc){ for(size_t i=0;i<c->f->nobs;i++) free(strs[i]);
                       free(strs); free(vs); return nrc; } }
            if(var_find(c->f, newname) >= 0){
                for(size_t i=0;i<c->f->nobs;i++) free(strs[i]);
                free(strs);
                tea_err("tostring: %s already exists\n", newname);
                free(vs); return 110;
            }
            Variable *dst = var_add(c->f, newname, VT_STR);
            /* var_add allocated empty strings; swap in ours */
            for(size_t i=0;i<c->f->nobs;i++){ free(dst->str[i]); dst->str[i] = strs[i]; }
            free(strs);   /* string contents transferred, array container freed */
        }
        changed++;
    }
    if(!c->quiet) printf("(%ld var%s converted)\n", changed, changed==1?"":"s");
    free(vs);
    return 0;
}

/* recode: the value on the right of `=': a number or a missing code */
static int recode_value(const char *t, double *out){
    if(!t[0]) return 0;
    if(t[0]=='.' && t[1]==0){ *out=SV_MISS; return 1; }
    if(t[0]=='.' && t[1]>='a' && t[1]<='z' && t[2]==0){ *out=sv_miss(t[1]-'a'+1); return 1; }
    char *end=NULL; double v=strtod(t,&end);
    if(end==t || *end) return 0;
    *out=v; return 1;
}
/* recode: one end of a range on the left: a number, min or max */
static int recode_bound(const char *t, double *out){
    if(!strcmp(t,"min")){ *out=-INFINITY; return 1; }
    if(!strcmp(t,"max")){ *out= INFINITY; return 1; }
    char *end=NULL; double v=strtod(t,&end);
    if(end==t || *end) return 0;
    *out=v; return 1;
}

static int do_recode(Cmd *c){
    /* ---- recode ------------------------------------------------------- *
     *
     * recode varlist (rule) (rule) ... [if] [in] [, gen(stub) copyrest]
     *
     * Applies value-recoding rules in order to each variable in varlist.
     * Rules have the form `(lhs = rhs)` or `(lhs = rhs "label")`.
     *
     * lhs forms:
     *   single value   (7 = 9)
     *   range          (1/3 = 1)            inclusive
     *   open-low       (min/0 = .)
     *   open-high      (65/max = 1)
     *   list           (1 3 5 = 1)
     *   missing        (missing = 9)        any missing code
     *   nonmissing     (nonmissing = 1)
     *   else / *       (else = .)           catch-all (must be last)
     *
     * rhs is a single numeric value or `.` for system missing.
     *
     * If `gen(stub)` is given, the recoded values go to NEW variables
     * named stub_OLDNAME (one per input variable).  Without gen, the
     * original variables are modified in place.
     *
     * Rules are evaluated in order; the first matching rule wins, so
     * put more specific rules before broader ones.  Missing values
     * pass through unless an explicit `(missing = ...)` rule catches them.
     *
     * With if/in only the selected rows are recoded.  In place, the other
     * rows keep their values.  With gen(), the other rows of the new
     * variable are missing, or copies of the original with copyrest.
     *
     * A rule that cannot be read is an error, never a zero: before
     * v1.6.65 `min`, `max` and `.a` were read with strtod and became 0.
     * ------------------------------------------------------------------ */
    /* recode varlist (rule) (rule) ... [, gen(stub)] */
    char gen[33]=""; int hasgen=opt_value(c->options,"generate",gen,sizeof gen)
                          || opt_value(c->options,"gen",gen,sizeof gen);
    const char *s=c->varlist;
    /* varlist is up to first '(' */
    const char *lp=strchr(s,'(');
    char vlspec[512]; snprintf(vlspec,sizeof vlspec,"%.*s",(int)(lp?lp-s:(long)strlen(s)),s);
    int *vv=NULL,nv=varlist_expand(c->f,vlspec,&vv);
    if(nv<1){ tea_err("recode: variables not found\n"); free(vv); return 111; }
    RRule rules[64]; int nr=0;
    const char *p=lp;
    while(p&&*p){
        p=strchr(p,'('); if(!p)break; p++;
        const char *e=strchr(p,')'); if(!e)break;
        char body[256]; snprintf(body,sizeof body,"%.*s",(int)(e-p),p);
        char *eq=strchr(body,'='); double to=SV_MISS; int has_to=0;
        if(!eq){ tea_err("recode: rule (%s) has no `=': write (old = new)\n", body); free(vv); return 198; }
        { *eq=0; char *tp=eq+1; while(*tp==' ')tp++;
            /* the new value: a number or a missing code; a label in
             * quotes may follow and is ignored */
            char tv[64]; int tn=0;
            while(tp[tn] && tp[tn]!=' ' && tn<63){ tv[tn]=tp[tn]; tn++; }
            tv[tn]=0;
            if(!recode_value(tv,&to)){
                for(int z=(int)strlen(body)-1;z>=0&&body[z]==' ';z--)body[z]=0;
                tea_err("recode: cannot read the new value `%s' in rule (%s = %s)\n", tv, body, tp);
                free(vv); return 198; }
            has_to=1; }
        char *sp=NULL; int ntok=0;
        for(char *t=strtok_r(body," ",&sp);t;t=strtok_r(NULL," ",&sp)){
            RRule r; memset(&r,0,sizeof r); r.to=to; r.has_to=has_to; ntok++;
            if(!strcmp(t,"missing")||!strcmp(t,"miss")) r.kind=1;
            else if(!strcmp(t,"nonmissing")||!strcmp(t,"nonmiss")) r.kind=2;
            else if(!strcmp(t,"else")||!strcmp(t,"*")) r.kind=3;
            else { char *sl=strchr(t,'/'); int okk;
                if(sl){ *sl=0; okk = recode_bound(t,&r.a) && recode_bound(sl+1,&r.b); *sl='/'; }
                else { okk = recode_bound(t,&r.a); r.b=r.a; }
                if(!okk || sv_is_miss(r.a) || sv_is_miss(r.b)){
                    tea_err("recode: cannot read `%s' on the left of a rule "
                            "(a number, a/b, min/b, a/max, missing, nonmissing or else)\n", t);
                    free(vv); return 198; }
                r.kind=0; }
            if(nr>=64){ tea_err("recode: at most 64 rule values\n"); free(vv); return 198; }
            rules[nr++]=r;
        }
        if(!ntok){ tea_err("recode: a rule has nothing on the left of `='\n"); free(vv); return 198; }
        p=e+1;
    }
    if(!nr){ tea_err("recode: no rules given: recode x (1 2 = 1) (3/5 = 2)\n"); free(vv); return 198; }
    for(int k=0;k<nv;k++) if(c->f->vars[vv[k]].type!=VT_NUM){
        tea_err("recode: %s is a string variable (recode works on numeric variables)\n",
                c->f->vars[vv[k]].name);
        free(vv); return 109; }
    bool copyrest = opt_present(c->options,"copyrest");
    char *used=NULL;
    { int src_rc = rows_selected(c,&used); if(src_rc){ free(vv); return src_rc; } }
    for(int k=0;k<nv;k++){
        Variable *src=&c->f->vars[vv[k]]; if(src->type!=VT_NUM)continue;
        Variable *dst=src;
        if(hasgen){ char nm[33]; snprintf(nm,33,"%s%s",gen, nv>1?src->name:"");
            if(nv==1) snprintf(nm,33,"%s",gen);
            { int nrc = check_new_varname(nm, "recode");
              if(nrc){ free(vv); free(used); return nrc; } }
            dst=var_add(c->f,nm,VT_NUM); src=&c->f->vars[vv[k]]; }
        for(size_t i=0;i<c->f->nobs;i++){
            if(!used[i]){
                /* outside if/in: untouched in place; in a new variable,
                 * missing unless copyrest */
                if(hasgen) dst->num[i] = copyrest ? src->num[i] : SV_MISS;
                continue;
            }
            double x=src->num[i], outv=x; int done=0;
            for(int rI=0;rI<nr&&!done;rI++){ RRule *r=&rules[rI];
                int match=0;
                if(r->kind==1) match=sv_is_miss(x);
                else if(r->kind==2) match=!sv_is_miss(x);
                else if(r->kind==3) match=1;
                else match=!sv_is_miss(x)&&x>=r->a&&x<=r->b;
                if(match){ if(r->has_to)outv=r->to; done=1; }
            }
            dst->num[i]=outv;
        }
    }
    free(vv); free(used);
    /* a new variable leaves the row order as it was; recoding in place
     * may have changed a variable the data are sorted by (this test was
     * the wrong way round before v1.6.65) */
    if(!hasgen) frame_unsort(c->f);
    return 0;
}

/* ---- codebook ---------------------------------------------------------- */
static int do_codebook(Cmd *c){
    int *vs=NULL,nv;
    if(c->varlist[0]) nv=varlist_expand(c->f,c->varlist,&vs);
    else { nv=c->f->nvar; vs=malloc(nv*sizeof(int)); for(int i=0;i<nv;i++)vs[i]=i; }
    if(nv<0){ tea_err("codebook: variable not found\n"); return 111; }
    for(int j=0;j<nv;j++){ Variable*v=&c->f->vars[vs[j]];
        printf("\n%-20s %s\n",v->name,v->vlabel);
        printf("------------------------------------------------------------\n");
        if(v->type==VT_STR){
            long miss=0; size_t uniq=0; char **seen=calloc(c->f->nobs+1,sizeof(char*));
            for(size_t i=0;i<c->f->nobs;i++){ if(!v->str[i][0]){miss++;continue;}
                int dup=0; for(size_t u=0;u<uniq;u++)if(!strcmp(seen[u],v->str[i])){dup=1;break;}
                if(!dup)seen[uniq++]=v->str[i]; }
            printf("                  kind:  text\n");
            printf("       distinct values:  %zu\n",uniq);
            printf("           missing \"\":  %ld/%zu\n",miss,c->f->nobs);
            free(seen);
        } else {
            double mn=INFINITY,mx=-INFINITY,sm=0; long n=0,miss=0; size_t uniq=0;
            double *seen=calloc(c->f->nobs+1,sizeof(double));
            for(size_t i=0;i<c->f->nobs;i++){ double x=v->num[i];
                if(sv_is_miss(x)){miss++;continue;}
                sm+=x;n++; if(x<mn)mn=x; if(x>mx)mx=x;
                int dup=0; for(size_t u=0;u<uniq;u++)if(seen[u]==x){dup=1;break;}
                if(!dup&&uniq<(size_t)c->f->nobs)seen[uniq++]=x; }
            printf("                  kind:  number%s\n",v->vallab[0]?" (labeled)":"");
            printf("       distinct values:  %zu\n",uniq);
            printf("           missing .:  %ld/%zu\n",miss,c->f->nobs);
            if(n) printf("              min, max:  %g, %g\n                  mean:  %g\n",mn,mx,sm/n);
            free(seen);
        }
    }
    free(vs); return 0;
}

static int do_save(Cmd *c){
    /* ---- save --------------------------------------------------------- *
     *
     * Stata: `save FILENAME [, replace]`
     *
     * Writes the in-memory dataset to disk.  Format is selected by
     * extension:
     *   .dta   Stata format, via readstat.  Per-column type compression
     *          mirroring Stata's `compress` command — float/int columns
     *          stored as the smallest fitting Stata type.  Round-trips
     *          variable names, formats, variable labels, value labels.
     *          NOT preserved: xtset state (use re-runs xtset).
     *   .tea   Native tea binary.  Faster than .dta for round-trips
     *          between tea sessions.  No external library dependency.
     *
     * If no extension is given, defaults to .dta (Stata-compatible).
     *
     * The `replace` option is REQUIRED if the target file already exists,
     * to prevent accidental data loss (matches Stata).
     * ------------------------------------------------------------------ */
    char fn[1024]=""; const char *sv = c->varlist; scan_filename(&sv, fn, sizeof fn);
    /* default extension is .dta (Stata-compatible); .tea is opt-in */
    if(!strstr(fn,"."))strcat(fn,".dta");
    /* Stata refuses to overwrite without ,replace.  tea DOCUMENTED the
     * option but never read it and always overwrote — exposed by the
     * option-consumption audit (Bug 42's checker), fixed as a real
     * safety feature rather than consumed as a no-op. */
    if(!opt_present(c->options,"replace") && access(fn,F_OK)==0){
        tea_err("file %s already exists (use ,replace)\n",fn);
        return 602;
    }

    /* .dta -> readstat-backed writer with per-column compression */
    if(ends_with_ci(fn, ".dta") || ends_with_ci(fn, ".irf")){   /* an irf file is a Stata dataset */
        /* optional `version(NUM)' to pick a DTA format (104-119) */
        int version = 0;
        char vb[16]; if(opt_value(c->options,"version",vb,sizeof vb)){
            version = atoi(vb);
        }
        const char *err = NULL;
        int rc = dta_write(c->f, c->ws, fn, version, &err);
        if(rc){ tea_err("save: %s\n", err ? err : "write failed"); return rc; }
        snprintf(c->f->source,sizeof c->f->source,"%s",fn);
        if(!c->quiet) printf("(saved %s)\n", fn);
        return 0;
    }

    /* native .tea binary format (fast internal exchange) */
    g_pst_ws = c->ws;
    int wrc = pst_write(c->f, fn);
    if(wrc) return wrc;
    snprintf(c->f->source,sizeof c->f->source,"%s",fn);
    if(!c->quiet)printf("(saved %s)\n",fn);
    return 0;
}
/* ---- sysuse: load a bundled practice dataset ---------------------------
 * The datasets are embedded in the binary (src/sysdata.c, generated from
 * the CSVs in data/ by tools/gen_sysdata.py — provenance in data/SOURCES.md), so
 * `sysuse grunfeld` works identically on native and WASM builds with no
 * files installed.  Loading rides the existing CSV parser: the bytes are
 * written to a temp file and fed to load_csv_into, then unlinked.
 *
 *   sysuse dir             list bundled datasets
 *   sysuse NAME [, clear]  load one (clear required if data in memory)
 * ---------------------------------------------------------------------- */
/* ---- history: list / save / clear the interactive command history ------ */
/* ---- confirm: assert existence/type; the capture-confirm idiom --------- */
/* ---- paper-kit commands: which, ssc, version, duplicates, isid,
 *      tempfile/tempname, pwcorr, file --------------------------------- */
#ifndef TEA_DECAF
int do_outreg2(Cmd *c);   /* src/outreg.c */
#endif

/* file-scope comparators (nested functions are a GCC-only extension and
 * crash under ASan's non-executable stack; clang rejects them outright) */
static int strp_cmp(const void *a, const void *b){
    return strcmp(*(char* const*)a, *(char* const*)b);
}
static char **g_dupkeys;
static int dupidx_cmp(const void *a, const void *b){
    size_t x = *(const size_t*)a, y = *(const size_t*)b;
    int r = strcmp(g_dupkeys[x], g_dupkeys[y]);
    if(r) return r;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static int tea_cmd_exists(const char *nm);   /* defined after TABLE */
static int do_which(Cmd *c){
    char nm[64]=""; sscanf(c->args,"%63s",nm);
    if(tea_cmd_exists(nm)){ printf("built-in command: %s\n",nm); return 0; }
    tea_err("command %s not found\n", nm);
    return 111;
}

static int do_ssc(Cmd *c){
    char sub[32]="", pkg[64]="";
    sscanf(c->args,"%31s %63s",sub,pkg);
    pkg[strcspn(pkg,",")]=0;
    printf("(%s %s %s skipped \u2014 tea has no package system; "
           "outreg2-style tables are built in)\n", c->cmd, sub, pkg);
    return 0;
}

static char *row_key(Frame *f, const int *vs, int nv, size_t i);
static int do_isid(Cmd *c){
    int *vs=NULL, nv, n_temps=0; const char *vlerr=NULL;
    nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    if(nv <= 0){ tea_err("isid: %s\n", vlerr?vlerr:"varlist required"); free(vs); return 111; }
    size_t n = c->f->nobs;
    /* sort-free O(n^2/2) is too slow for big data; hash rows via strings */
    char **keys = malloc(n * sizeof(char*));
    for(size_t i=0;i<n;i++) keys[i]=row_key(c->f, vs, nv, i);
    int dup=0;
    qsort(keys,n,sizeof(char*),strp_cmp);
    for(size_t i=1;i<n && !dup;i++) if(!strcmp(keys[i],keys[i-1])) dup=1;
    for(size_t i=0;i<n;i++) free(keys[i]);
    free(keys); free(vs); tsop_drop_temps(c->f,n_temps);
    if(dup){ tea_err("variables do not uniquely identify the observations\n"); return 459; }
    return 0;
}

/* ---- ipolate ----------------------------------------------------------- */
/* generate(), spelled with as many letters as the do-file used */
static bool opt_generate(const char *opts, char *buf, size_t n){
    static const char *const sp[] = {"generate","generat","genera","gener","gene","gen","ge","g",NULL};
    bool got = false;
    for(int i = 0; sp[i]; i++){
        char tmp[64];
        if(opt_value(opts, sp[i], tmp, sizeof tmp) && !got){ snprintf(buf, n, "%s", tmp); got = true; }
    }
    return got;
}
typedef struct { double x, y; } IpPt;
static int ippt_cmp(const void *a, const void *b){
    double p = ((const IpPt*)a)->x, q = ((const IpPt*)b)->x;
    return (p > q) - (p < q);
}
/* ipolate yvar xvar [if] [in], generate(newvar) [epolate]   (by: allowed)
 *
 * newvar is yvar interpolated linearly on xvar.  The points are the
 * selected rows where both are present; rows with the same x count as
 * one point at the mean of their y.  A row whose x lies outside the
 * points is left missing unless epolate is given, which continues the
 * line through the two nearest points.  A row with no x, or not
 * selected, is missing.  Under by: each group has its own points. */
static int do_ipolate(Cmd *c){
    char yn[64]="", xn[64]="", more[8]="";
    int k = sscanf(c->varlist, "%63s %63s %7s", yn, xn, more);
    if(k < 2){ tea_err("ipolate: two variables are needed, as in  ipolate y x, generate(newvar)\n"); return 102; }
    if(k > 2){ tea_err("ipolate: too many variables (it takes exactly two: yvar xvar)\n"); return 103; }
    int yi = var_find_abbrev(c->f, yn), xi = var_find_abbrev(c->f, xn);
    if(yi == -2 || xi == -2){ tea_err("ipolate: %s is an ambiguous abbreviation\n", yi == -2 ? yn : xn); return 111; }
    if(yi < 0 || xi < 0){ tea_err("ipolate: variable %s not found\n", yi < 0 ? yn : xn); return 111; }
    if(c->f->vars[yi].type != VT_NUM || c->f->vars[xi].type != VT_NUM){
        tea_err("ipolate: %s is a string variable\n", c->f->vars[yi].type != VT_NUM ? yn : xn); return 109;
    }
    char g[64]="";
    bool epol = opt_present(c->options, "epolate");
    if(!opt_generate(c->options, g, sizeof g) || !g[0]){
        tea_err("ipolate: generate(newvar) is required\n"); return 198;
    }
    { char *e = g + strlen(g); while(e > g && e[-1] == ' ') *--e = 0; }
    if(var_find(c->f, g) >= 0){ tea_err("ipolate: %s already exists\n", g); return 110; }
    { int nrc = check_new_varname(g, "ipolate"); if(nrc) return nrc; }
    Node *ifn = NULL; const char *pe;
    if(c->ifexp[0]){ ifn = expr_parse(c->ifexp, c->f, &pe);
        if(!ifn){ tea_err("if error: %s\n", pe); return 111; } }
    size_t n = c->f->nobs;
    char *use = calloc(n ? n : 1, 1);
    double *out = malloc((n ? n : 1) * sizeof(double));
    IpPt *pt = malloc((n ? n : 1) * sizeof(IpPt));
    EvalCtx ec = {0}; ec.f = c->f;
    for(size_t i = 0; i < n; i++){
        out[i] = SV_MISS;
        if(c->in_lo > 0 && (long)i+1 < c->in_lo) continue;
        if(c->in_hi > 0 && (long)i+1 > c->in_hi) continue;
        if(ifn){ ec.i = i; ec.n = (long)i+1; ec.N = (long)n; if(!expr_eval_bool(ifn, &ec)) continue; }
        use[i] = 1;
    }
    node_free(ifn);
    size_t *lo = NULL, *hi = NULL; int ng = 1; bool by = c->nby > 0;
    if(by) ng = by_groups(c->f, c->byvars, c->nby, &lo, &hi);
    const double *Y = c->f->vars[yi].num, *X = c->f->vars[xi].num;
    for(int gi = 0; gi < ng && n; gi++){
        size_t a = by ? lo[gi] : 0, b = by ? hi[gi] : n - 1;
        size_t np = 0;
        for(size_t i = a; i <= b; i++)
            if(use[i] && !sv_is_miss(X[i]) && !sv_is_miss(Y[i])){ pt[np].x = X[i]; pt[np].y = Y[i]; np++; }
        if(!np) continue;
        qsort(pt, np, sizeof *pt, ippt_cmp);
        size_t m = 0;                       /* equal x: one point, mean y */
        for(size_t i = 0; i < np; ){
            size_t j = i; double sum = 0;
            while(j < np && pt[j].x == pt[i].x){ sum += pt[j].y; j++; }
            pt[m].x = pt[i].x; pt[m].y = sum / (double)(j - i); m++;
            i = j;
        }
        for(size_t i = a; i <= b; i++){
            if(!use[i] || sv_is_miss(X[i])) continue;
            double x = X[i];
            size_t l = 0, r = m;            /* first point with x >= this x */
            while(l < r){ size_t mid = (l + r) / 2; if(pt[mid].x < x) l = mid + 1; else r = mid; }
            if(l < m && pt[l].x == x){ out[i] = pt[l].y; continue; }
            size_t p0, p1;
            if(l > 0 && l < m){ p0 = l - 1; p1 = l; }
            else if(epol && m >= 2){ if(l == 0){ p0 = 0; p1 = 1; } else { p0 = m - 2; p1 = m - 1; } }
            else continue;
            out[i] = pt[p0].y + (x - pt[p0].x) * (pt[p1].y - pt[p0].y) / (pt[p1].x - pt[p0].x);
        }
    }
    free(lo); free(hi); free(pt); free(use);
    Variable *nv = var_add(c->f, g, VT_NUM);
    size_t nmiss = 0;
    for(size_t i = 0; i < n; i++){ nv->num[i] = out[i]; if(sv_is_miss(out[i])) nmiss++; }
    free(out);
    if(nmiss && !c->quiet) printf("(%zu missing value%s generated)\n", nmiss, nmiss == 1 ? "" : "s");
    return 0;
}

/* The values of row i in the listed variables as one string, of whatever
 * length, a unit separator after each.  (duplicates and isid built this
 * in fixed buffers, cutting a string at 159 or 127 characters: two long
 * strings with the same beginning counted as the same value, so
 * `duplicates drop' could drop rows that were not duplicates and `isid'
 * could refuse a list that did identify the rows.) */
static char *row_key(Frame *f, const int *vs, int nv, size_t i){
    size_t cap = 256, w = 0; char *buf = malloc(cap);
    for(int j = 0; j < nv; j++){
        Variable *V = &f->vars[vs[j]];
        char num[40]; const char *cell;
        if(V->type == VT_NUM){ snprintf(num, sizeof num, "%.17g", V->num[i]); cell = num; }
        else cell = V->str[i] ? V->str[i] : "";
        size_t L = strlen(cell);
        if(w + L + 2 > cap){ while(cap < w + L + 2) cap *= 2; buf = realloc(buf, cap); }
        memcpy(buf + w, cell, L); w += L; buf[w++] = '\x1f';
    }
    buf[w] = 0;
    return buf;
}

static int do_duplicates(Cmd *c){
    char sub[32]=""; sscanf(c->args,"%31s",sub);
    const char *vl = c->args + strlen(sub); while(*vl==' ')vl++;
    int *vs=NULL, nv=0, n_temps=0; const char *vlerr=NULL;
    if(*vl && *vl != ','){
        char vbuf[4096]; snprintf(vbuf,sizeof vbuf,"%s",vl);
        vbuf[strcspn(vbuf,",")]=0;
        nv = tsop_expand_varlist(c->f, vbuf, &vs, &n_temps, &vlerr);
        if(nv<0){ tea_err("duplicates: %s\n",vlerr?vlerr:"bad varlist"); free(vs); return 111; }
    }
    if(nv==0){ nv=c->f->nvar; vs=malloc((size_t)nv*sizeof(int)); for(int i=0;i<nv;i++)vs[i]=i; }
    size_t n=c->f->nobs;
    char **keys=malloc(n*sizeof(char*));
    for(size_t i=0;i<n;i++) keys[i]=row_key(c->f, vs, nv, i);
    /* index-sort by key so drop can keep first occurrences */
    size_t *idx=malloc(n*sizeof(size_t));
    for(size_t i=0;i<n;i++)idx[i]=i;
    g_dupkeys = keys;
    qsort(idx,n,sizeof(size_t),dupidx_cmp);
    size_t surplus=0;
    char *dropmask=calloc(n,1);
    for(size_t i=1;i<n;i++)
        if(!strcmp(keys[idx[i]],keys[idx[i-1]])){ surplus++; dropmask[idx[i]]=1; }
    if(!strcmp(sub,"report")){
        printf("Duplicate check on %s\n", nv==c->f->nvar?"all variables":"the varlist");
        printf("  total observations: %zu\n  surplus (would drop): %zu\n", n, surplus);
    } else if(!strcmp(sub,"drop")){
        /* with a list of variables the rows dropped differ in the other
         * variables, so Stata asks for the force option; so does tea
         * (it dropped them without, and refused force, until v1.6.78) */
        int force = opt_present(c->options,"force");
        if(*vl && *vl != ',' && !force){
            tea_err("duplicates drop: with a list of variables the force option is required\n"
                    "    (the rows dropped may differ in the other variables)\n");
            for(size_t i=0;i<n;i++)free(keys[i]);
            free(keys);free(idx);free(dropmask);free(vs);tsop_drop_temps(c->f,n_temps);
            return 198;
        }
        if(surplus){
            size_t w=0;
            size_t *from=malloc((n?n:1)*sizeof(size_t));
            for(size_t i=0;i<n;i++)
                if(!dropmask[i]){ from[w]=i; if(w!=i) frame_move_row(c->f,i,w); w++; }
            frame_set_nobs(c->f,w);
            if(g_frame_rows_hook) g_frame_rows_hook(c->f,from,w);
            free(from);
        }
        printf("(%zu duplicate observation%s removed)\n", surplus, surplus==1?"":"s");
    } else if(!strcmp(sub,"tag")){
        /* duplicates tag varlist, generate(newvar): for each row, how many
         * OTHER rows have the same values (0 for a row that is unique) */
        char g[64]="";
        if(!opt_value(c->options,"generate",g,sizeof g)) opt_value(c->options,"gen",g,sizeof g);
        int trc = 0;
        if(!g[0]){ tea_err("duplicates tag: generate(newvar) is required\n"); trc = 198; }
        else if(var_find(c->f,g) >= 0){ tea_err("duplicates tag: %s already exists\n", g); trc = 110; }
        else trc = check_new_varname(g, "duplicates tag");
        if(trc){
            for(size_t i=0;i<n;i++)free(keys[i]);
            free(keys);free(idx);free(dropmask);free(vs);tsop_drop_temps(c->f,n_temps);
            return trc;
        }
        double *tag = malloc((n ? n : 1) * sizeof(double));
        for(size_t i=0;i<n;){
            size_t j=i+1;
            while(j<n && !strcmp(keys[idx[j]],keys[idx[i]])) j++;
            for(size_t q=i;q<j;q++) tag[idx[q]] = (double)(j-i-1);
            i=j;
        }
        tsop_drop_temps(c->f,n_temps); n_temps = 0;
        Variable *nv2 = var_add(c->f, g, VT_NUM);
        for(size_t i=0;i<n;i++) nv2->num[i] = tag[i];
        free(tag);
        size_t ndup = 0; for(size_t i=0;i<n;i++) if(nv2->num[i] > 0) ndup++;
        if(!c->quiet) printf("(%zu observation%s with duplicates)\n", ndup, ndup==1?"":"s");
    } else {
        tea_err("duplicates: use `duplicates report [varlist]', `duplicates drop [varlist]' or `duplicates tag [varlist], generate(newvar)'\n");
        surplus=0; /* fallthrough cleanup */
        for(size_t i=0;i<n;i++)free(keys[i]);
        free(keys);free(idx);free(dropmask);free(vs);tsop_drop_temps(c->f,n_temps);
        return 198;
    }
    for(size_t i=0;i<n;i++)free(keys[i]);
    free(keys);free(idx);free(dropmask);free(vs);tsop_drop_temps(c->f,n_temps);
    return 0;
}

static int g_tmpseq = 0;
/* Session tempfiles (Stata parity): names must be unique per SESSION — a
 * do-file rerun must never collide with its own leftovers.  pid alone is
 * not enough: under emscripten getpid() is a constant and the node test
 * harness mounts the HOST /tmp, so consecutive module runs would collide.
 * The token is pid ^ nanosecond startup time, fixed at first use.
 * Every tempfile handed out is deleted when tea exits (native; the wasm
 * runtime never exits under NO_EXIT_RUNTIME, hence the unique names). */
static char **g_tmpfiles = NULL; static int g_ntmp = 0, g_tmpcap = 0;
static unsigned long long tmp_token(void){
    static unsigned long long tok = 0;
    if(!tok){
        struct timespec ts; clock_gettime(CLOCK_REALTIME,&ts);
        tok = ((unsigned long long)ts.tv_sec*1000000000ULL + (unsigned long long)ts.tv_nsec)
              ^ ((unsigned long long)getpid() << 48);
        if(!tok) tok = 1;
    }
    return tok;
}
static void tempfiles_cleanup(void){
    for(int i=0;i<g_ntmp;i++){
        unlink(g_tmpfiles[i]);
        /* `save \`f'` on an extensionless tempfile writes f.dta (Stata's
         * default-extension rule) — clean that sibling up too */
        char with_ext[300]; snprintf(with_ext,sizeof with_ext,"%s.dta",g_tmpfiles[i]);
        unlink(with_ext);
        free(g_tmpfiles[i]);
    }
    free(g_tmpfiles); g_tmpfiles=NULL; g_ntmp=g_tmpcap=0;
}
static void tempfile_register(const char *path){
    if(!g_tmpfiles) atexit(tempfiles_cleanup);
    if(g_ntmp==g_tmpcap){ g_tmpcap=g_tmpcap?g_tmpcap*2:16;
        g_tmpfiles=realloc(g_tmpfiles,(size_t)g_tmpcap*sizeof(char*)); }
    g_tmpfiles[g_ntmp++]=strdup(path);
}
static int do_tempfile(Cmd *c){
    extern Interp *g_tea_interp;
    const char *q=c->args; char t[64]; int consumed;
    while(sscanf(q,"%63s%n",t,&consumed)==1){
        char path[256];
        snprintf(path,sizeof path,"/tmp/tea_tmp%llx_%d_%s",tmp_token(),++g_tmpseq,t);
        mac_set(&g_tea_interp->locals, t, path);
        tempfile_register(path);
        q+=consumed; while(*q==' ')q++;
        if(!*q)break;
    }
    return 0;
}
static int do_tempname(Cmd *c){
    extern Interp *g_tea_interp;
    const char *q=c->args; char t[64]; int consumed;
    while(sscanf(q,"%63s%n",t,&consumed)==1){
        char val[96];
        snprintf(val,sizeof val,"__tmp%d_%s", ++g_tmpseq, t);
        mac_set(&g_tea_interp->locals, t, val);
        q+=consumed; while(*q==' ')q++;
        if(!*q)break;
    }
    return 0;
}




/* ---- append ---------------------------------------------------------- *
 * append using FILE [FILE ...] [, generate(newvar) keep(varlist) force]
 * The rows of each file go under the data in memory.  Variables are
 * matched by name; one that only a file has is added (missing above),
 * one that only the data in memory have is missing below.  A variable
 * that is a string on one side and a number on the other is an error
 * (106) unless force is given, and then the file's values are dropped.
 * Everything is checked before anything is changed.  nolabel and
 * nonotes are read and change nothing.                                  */
static void append_drop_frame(Workspace *ws, Frame *U){
    for(Frame **pp=&ws->frames; *pp; pp=&(*pp)->next) if(*pp==U){ *pp=U->next; break; }
    frame_clear(U); free(U);
}
int do_matrix(Cmd *c);                /* matrix.c */
int do_eststo(Cmd *c);                /* esttab.c */
int do_estpost(Cmd *c);
int do_estadd(Cmd *c);
int do_esttab(Cmd *c);
/* for the commands of other files: read a data file into a frame, and
 * take a frame made for the purpose away again */
int  tea_load_file(Frame *f, Workspace *ws, const char *fn, const char **err){ return load_into(f,ws,fn,err); }
void tea_drop_frame(Workspace *ws, Frame *U){ append_drop_frame(ws,U); }
static int do_append(Cmd *c){
    const char *s=c->args; while(*s==' ')s++;
    if(strncmp(s,"using",5) || (s[5] && s[5]!=' ' && s[5]!='"')){
        tea_err("append: the files follow the word using:\n"
                "            append using FILE [FILE ...] [, generate(newvar) keep(varlist) force]\n");
        return 198;
    }
    s+=5;
    char gen[64]="";
    int have_gen = opt_value(c->options,"generate",gen,sizeof gen) || opt_value(c->options,"gen",gen,sizeof gen);
    bool force = opt_present(c->options,"force");
    (void)opt_present(c->options,"nolabel"); (void)opt_present(c->options,"nonotes");
    char keep[2048]=""; int have_keep = opt_value(c->options,"keep",keep,sizeof keep);
    if(have_gen && var_find(c->f,gen)>=0){
        tea_err("append: variable %s already defined\n", gen); return 110; }

    /* load every file first; nothing in memory changes if one fails */
    enum { MAXF = 64 };
    Frame *U[MAXF]; char names[MAXF][256]; int nf=0, rc=0;
    for(;;){
        char fn[1024]=""; scan_filename(&s, fn, sizeof fn);
        if(!fn[0]) break;
        if(nf==MAXF){ tea_err("append: more than %d files\n", MAXF); rc=198; break; }
        if(!strchr(fn,'.')) strcat(fn,".dta");
        char fname[48]; snprintf(fname,sizeof fname,"__append_using%d",nf);
        Frame *u=frame_create(c->ws,fname);
        const char *load_err=NULL;
        int lrc=load_into(u,c->ws,fn,&load_err);
        if(lrc){
            if(load_err) tea_err("append: %s\n", load_err);
            else         tea_err("append: cannot read %s (rc=%d)\n",fn,lrc);
            append_drop_frame(c->ws,u); rc=lrc; break;
        }
        /* keep(): only these variables of the file */
        if(have_keep){
            int *ki=NULL, nk=varlist_expand(u,keep,&ki);
            if(nk<1){ tea_err("append: keep(%s): no such variable in %s\n", keep, fn);
                      free(ki); append_drop_frame(c->ws,u); rc=111; break; }
            for(int j=u->nvar-1;j>=0;j--){
                int in=0; for(int k=0;k<nk;k++) if(ki[k]==j){ in=1; break; }
                if(!in){
                    Variable *v=&u->vars[j];
                    if(v->type==VT_STR && v->str){ for(size_t r=0;r<u->nobs;r++) free(v->str[r]); }
                    free(v->num); free(v->str);
                    memmove(&u->vars[j],&u->vars[j+1],(size_t)(u->nvar-j-1)*sizeof(Variable));
                    u->nvar--;
                }
            }
            free(ki);
        }
        /* a string here and a number there */
        for(int j=0;j<u->nvar && !rc;j++){
            int m=var_find(c->f,u->vars[j].name);
            if(m>=0 && c->f->vars[m].type!=u->vars[j].type && !force){
                tea_err("append: variable %s is %s in memory and %s in %s\n"
                        "        (force appends the file and leaves its values of %s missing)\n",
                        u->vars[j].name,
                        c->f->vars[m].type==VT_STR?"a string":"numeric",
                        u->vars[j].type==VT_STR?"a string":"numeric", fn, u->vars[j].name);
                rc=106;
            }
        }
        /* the same check between the files, for a variable new to memory */
        for(int j=0;j<u->nvar && !rc;j++) for(int g=0;g<nf && !rc;g++){
            int m=var_find(U[g],u->vars[j].name);
            if(m>=0 && var_find(c->f,u->vars[j].name)<0 && U[g]->vars[m].type!=u->vars[j].type && !force){
                tea_err("append: variable %s is %s in %s and %s in %s\n", u->vars[j].name,
                        U[g]->vars[m].type==VT_STR?"a string":"numeric", names[g],
                        u->vars[j].type==VT_STR?"a string":"numeric", fn);
                rc=106;
            }
        }
        if(rc){ append_drop_frame(c->ws,u); break; }
        snprintf(names[nf],sizeof names[nf],"%.255s",fn);
        U[nf++]=u;
    }
    if(!rc && nf==0){ tea_err("append: no file given after using\n"); rc=198; }
    if(rc){ for(int g=0;g<nf;g++) append_drop_frame(c->ws,U[g]); return rc; }

    size_t n0=c->f->nobs; int nv0=c->f->nvar; size_t added=0;
    /* generate(): the new variable stands after those in memory and
     * before those the files bring (Stata, run 20; tea 1.6.92 put it last) */
    if(have_gen) (void)var_add(c->f,gen,VT_NUM);
    for(int g=0;g<nf;g++){
        Frame *u=U[g];
        size_t nm=c->f->nobs, nu=u->nobs;
        for(int j=0;j<u->nvar;j++){
            if(var_find(c->f,u->vars[j].name)<0){
                Variable *nv=var_add(c->f,u->vars[j].name,u->vars[j].type);
                snprintf(nv->vlabel,sizeof nv->vlabel,"%s",u->vars[j].vlabel);
                snprintf(nv->format,sizeof nv->format,"%s",u->vars[j].format);
                snprintf(nv->vallab,sizeof nv->vallab,"%s",u->vars[j].vallab);
            }
        }
        frame_set_nobs(c->f,nm+nu);
        for(int j=0;j<u->nvar;j++){
            Variable *src=&u->vars[j];
            Variable *dst=&c->f->vars[var_find(c->f,src->name)];
            if(dst->type!=src->type) continue;          /* force: left missing */
            if(src->type==VT_NUM){ for(size_t r=0;r<nu;r++) dst->num[nm+r]=src->num[r]; }
            else { for(size_t r=0;r<nu;r++) str_set(dst,nm+r,str_get(src,r)); }
        }
        added+=nu;
    }
    if(have_gen){
        Variable *gv=&c->f->vars[var_find(c->f,gen)];
        size_t r=0;
        for(;r<n0;r++) gv->num[r]=0;
        for(int g=0;g<nf;g++) for(size_t k=0;k<U[g]->nobs;k++) gv->num[r++]=g+1;
    }
    int newvars=c->f->nvar-nv0-(have_gen?1:0);
    for(int g=0;g<nf;g++) append_drop_frame(c->ws,U[g]);
    frame_unsort(c->f);
    if(!c->quiet){
        printf("(%zu observation%s appended from %d file%s", added, added==1?"":"s", nf, nf==1?"":"s");
        if(newvars>0) printf("; %d variable%s new to the data in memory", newvars, newvars==1?"":"s");
        printf(")\n");
    }
    return 0;
}

/* ---- levelsof -------------------------------------------------------- *
 * levelsof var [if] [in] [, local(name) clean separate(text) missing]
 * The distinct values of a variable, in order: numbers ascending,
 * strings in byte order.  Shown, left in r(levels), counted in r(r),
 * and put into a local macro when local() names one.  Strings go in
 * compound quotes unless clean is given.  Missing values are left out
 * unless missing is given.                                              */
static int lv_cmp_num(const void *a,const void *b){
    double x=*(const double*)a,y=*(const double*)b;
    int mx=sv_is_miss(x), my=sv_is_miss(y);          /* missing goes last */
    if(mx||my) return mx-my;
    return x<y?-1:x>y;
}
static int lv_cmp_str(const void *a,const void *b){ return strcmp(*(char*const*)a,*(char*const*)b); }
static int do_levelsof(Cmd *c){
    int *vv=NULL, nv=varlist_expand(c->f,c->varlist,&vv);
    if(nv!=1){ tea_err("levelsof: one variable\n"); free(vv); return nv<1?111:103; }
    Variable *v=&c->f->vars[vv[0]]; free(vv);
    Node *ifn=NULL; const char *pe;
    if(c->ifexp[0]){ ifn=expr_parse(c->ifexp,c->f,&pe); if(!ifn){ tea_err("if error: %s\n", pe); return 111; } }
    char mac[64]=""; int have_mac=opt_value(c->options,"local",mac,sizeof mac);
    bool clean=opt_present(c->options,"clean"), wantmiss=opt_present(c->options,"missing");
    char sep[64]=" "; if(opt_value(c->options,"separate",sep,sizeof sep)) unquote_str(sep);
    EvalCtx ec={0}; ec.f=c->f;
    size_t n=0, cap=c->f->nobs?c->f->nobs:1;
    double *xs=NULL; char **ss=NULL;
    if(v->type==VT_NUM) xs=malloc(cap*sizeof(double)); else ss=malloc(cap*sizeof(char*));
    for(size_t i=0;i<c->f->nobs;i++){
        if(c->in_lo>0&&(long)i+1<c->in_lo)continue;
        if(c->in_hi>0&&(long)i+1>c->in_hi)continue;
        if(ifn){ec.i=i;ec.n=(long)i+1;ec.N=(long)c->f->nobs;if(!expr_eval_bool(ifn,&ec))continue;}
        if(v->type==VT_NUM){ if(sv_is_miss(v->num[i]) && !wantmiss) continue; xs[n++]=v->num[i]; }
        else { const char *t=str_get(v,i); if(!t[0] && !wantmiss) continue; ss[n++]=(char*)t; }
    }
    node_free(ifn);
    size_t L=0, blen=256; char *buf=malloc(blen); buf[0]=0; long nlev=0;
    #define LV_PUT(txt) do{ size_t k_=strlen(txt); if(L+k_+2>blen){ blen=(L+k_+2)*2; buf=realloc(buf,blen);} memcpy(buf+L,txt,k_+1); L+=k_; }while(0)
    if(v->type==VT_NUM){
        qsort(xs,n,sizeof(double),lv_cmp_num);
        for(size_t i=0;i<n;i++){
            if(i && xs[i]==xs[i-1]) continue;
            if(i && sv_is_miss(xs[i]) && sv_is_miss(xs[i-1])) continue;
            char nb[48];
            if(sv_is_miss(xs[i])) snprintf(nb,sizeof nb,"."); else tea_macro_num_text(xs[i],nb,sizeof nb);
            if(nlev) LV_PUT(sep);
            LV_PUT(nb); nlev++;
        }
    } else {
        qsort(ss,n,sizeof(char*),lv_cmp_str);
        for(size_t i=0;i<n;i++){
            if(i && !strcmp(ss[i],ss[i-1])) continue;
            if(nlev) LV_PUT(sep);
            if(clean) LV_PUT(ss[i]);
            else { LV_PUT("`\""); LV_PUT(ss[i]); LV_PUT("\"'"); }
            nlev++;
        }
    }
    #undef LV_PUT
    if(!c->quiet) printf("%s\n", buf);
    mac_set(&c->ip->rret,"r(levels)",buf);
    { char nb[32]; snprintf(nb,sizeof nb,"%ld",nlev); mac_set(&c->ip->rret,"r(r)",nb); }
    if(have_mac) mac_set(&c->ip->locals,mac,buf);
    free(buf); free(xs); free(ss);
    return 0;
}

/* ====================================================================
 * expand, fillin, tsfill, xtile, split (v1.6.95)
 * ==================================================================== */

/* the rows a command's if and in select: 1 or 0 for each.  rc, 0 if fine. */
static int dc_rows_selected(Cmd *c, const char *who, unsigned char **out){
    Node *ifn=NULL; const char *pe=NULL;
    if(c->ifexp[0]){ ifn=expr_parse(c->ifexp,c->f,&pe); if(!ifn){ tea_err("%s: if: %s\n", who, pe?pe:"error"); return 111; } }
    size_t n=c->f->nobs;
    unsigned char *sel=malloc(n?n:1);
    EvalCtx ec={0}; ec.f=c->f;
    for(size_t i=0;i<n;i++){
        int ok=1;
        if(c->in_lo>0&&(long)i+1<c->in_lo) ok=0;
        if(c->in_hi>0&&(long)i+1>c->in_hi) ok=0;
        if(ok && ifn){ ec.i=i; ec.n=(long)i+1; ec.N=(long)n; ok=expr_eval_bool(ifn,&ec); }
        sel[i]=(unsigned char)ok;
    }
    node_free(ifn); tsidx_free(ec.tsidx); accs_free(&ec.accs);
    *out=sel; return 0;
}

/* a numeric expression on every row (missing where it is a string) */
static int dc_rows_eval(Cmd *c, const char *who, const char *src, double **out){
    const char *pe=NULL; Node *nd=expr_parse(src,c->f,&pe);
    if(!nd){ tea_err("%s: %s: %s\n", who, src, pe?pe:"error"); return 111; }
    if(expr_type(nd,c->f)=='s'){ node_free(nd); tea_err("%s: %s is a string; a number is needed\n", who, src); return 109; }
    size_t n=c->f->nobs; double *x=malloc((n?n:1)*sizeof(double));
    EvalCtx ec={0}; ec.f=c->f;
    for(size_t i=0;i<n;i++){
        ec.i=i; ec.n=(long)i+1; ec.N=(long)n;
        EVal v=expr_eval(nd,&ec);
        x[i]= v.is_str ? SV_MISS : v.num;
        eval_free(&v);
    }
    node_free(nd); tsidx_free(ec.tsidx); accs_free(&ec.accs);
    *out=x; return 0;
}

/* copy row src of every variable into row dst (dst is a new row) */
static void dc_row_copy(Frame *f, size_t src, size_t dst){
    for(int j=0;j<f->nvar;j++){
        Variable *v=&f->vars[j];
        if(v->type==VT_NUM) v->num[dst]=v->num[src];
        else { char *t=strdup(str_get(v,src)); str_set(v,dst,t); free(t); }
    }
}

/* ---- expand ---------------------------------------------------------- *
 * expand [=]exp [if] [in] [, generate(newvar)]
 * Each row becomes n copies of itself, n the expression rounded to the
 * nearest whole number.  The copies are added below the data, those of
 * the first row first.  A count below 1, or missing, leaves the row as
 * it is.  generate(): 0 for the rows that were there, 1 for the copies. */
static int do_expand(Cmd *c){
    const char *s=c->varlist; while(*s==' ')s++;
    if(*s=='='){ s++; while(*s==' ')s++; }
    if(!*s){ tea_err("expand: how many copies?   expand 2     expand =n     expand n if x > 0\n"); return 198; }
    char gen[64]="";
    int have_gen = opt_value(c->options,"generate",gen,sizeof gen) || opt_value(c->options,"gen",gen,sizeof gen);
    if(have_gen){
        int nrc=check_new_varname(gen,"expand"); if(nrc) return nrc;
        if(var_find(c->f,gen)>=0){ tea_err("expand: variable %s already defined\n", gen); return 110; }
    }
    double *x=NULL; int rc=dc_rows_eval(c,"expand",s,&x); if(rc) return rc;
    unsigned char *sel=NULL; rc=dc_rows_selected(c,"expand",&sel); if(rc){ free(x); return rc; }
    size_t n0=c->f->nobs, add=0; long nneg=0, nzero=0, nmiss=0;
    long *cnt=malloc((n0?n0:1)*sizeof(long));
    for(size_t i=0;i<n0;i++){
        cnt[i]=1;
        if(!sel[i]) continue;
        if(sv_is_miss(x[i]) || isnan(x[i])){ nmiss++; continue; }
        double r=floor(x[i]+0.5);
        if(r<0){ nneg++; continue; }
        if(r<1){ nzero++; continue; }
        if(r>1e9){ tea_err("expand: %g copies of observation %zu\n", r, i+1); free(x); free(sel); free(cnt); return 198; }
        cnt[i]=(long)r; add+=(size_t)(cnt[i]-1);
    }
    if(add > 500000000u){ tea_err("expand: %zu new observations is more than tea will make\n", add); free(x); free(sel); free(cnt); return 901; }
    if(have_gen){ Variable *gv=var_add(c->f,gen,VT_NUM); for(size_t i=0;i<n0;i++) gv->num[i]=0; }
    if(add){
        frame_set_nobs(c->f,n0+add);
        size_t r=n0;
        for(size_t i=0;i<n0;i++) for(long k=1;k<cnt[i];k++){
            dc_row_copy(c->f,i,r);
            if(have_gen) c->f->vars[var_find(c->f,gen)].num[r]=1;
            r++;
        }
        frame_unsort(c->f);
    }
    if(!c->quiet){
        if(nneg)  printf("(%ld negative count%s: the observation%s left as %s)\n", nneg, nneg==1?"":"s", nneg==1?" is":"s are", nneg==1?"it is":"they are");
        if(nzero) printf("(%ld zero count%s: the observation%s left as %s)\n", nzero, nzero==1?"":"s", nzero==1?" is":"s are", nzero==1?"it is":"they are");
        if(nmiss) printf("(%ld missing count%s: the observation%s left as %s)\n", nmiss, nmiss==1?"":"s", nmiss==1?" is":"s are", nmiss==1?"it is":"they are");
        printf("(%zu observation%s created)\n", add, add==1?"":"s");
    }
    free(x); free(sel); free(cnt);
    return 0;
}

/* ---- fillin ---------------------------------------------------------- *
 * fillin varlist
 * Adds a row for every combination of the values of the variables that
 * the data do not have; the other variables are missing there.  _fillin
 * is 1 on the rows added and 0 on the others.  The data are left sorted
 * by the variables.                                                     */
static int fillin_cmp_num(const void *a,const void *b){ return lv_cmp_num(a,b); }
static int do_fillin(Cmd *c){
    int *vv=NULL, nv=varlist_expand(c->f,c->varlist,&vv);
    if(nv<1){ tea_err("fillin: the variables whose combinations are to be completed:  fillin id year\n"); free(vv); return nv<0?111:100; }
    if(c->ifexp[0] || c->in_lo>0 || c->in_hi>0){ tea_err("fillin: if and in are not allowed\n"); free(vv); return 101; }
    if(var_find(c->f,"_fillin")>=0){ tea_err("fillin: variable _fillin already defined\n"); free(vv); return 110; }
    if(nv>16){ tea_err("fillin: more than 16 variables\n"); free(vv); return 103; }
    Frame *f=c->f; size_t n0=f->nobs;
    /* the levels of each variable, in order */
    double **xl=calloc((size_t)nv,sizeof(double*)); char ***sl=calloc((size_t)nv,sizeof(char**));
    size_t *nl=calloc((size_t)nv,sizeof(size_t));
    double total=1;
    for(int k=0;k<nv;k++){
        Variable *v=&f->vars[vv[k]];
        if(v->type==VT_NUM){
            double *t=malloc((n0?n0:1)*sizeof(double)); memcpy(t,v->num,n0*sizeof(double));
            qsort(t,n0,sizeof(double),fillin_cmp_num);
            size_t m=0;
            for(size_t i=0;i<n0;i++){
                if(m && (t[i]==t[m-1] || (sv_is_miss(t[i]) && sv_is_miss(t[m-1]) && sv_miss_code(t[i])==sv_miss_code(t[m-1])))) continue;
                t[m++]=t[i];
            }
            xl[k]=t; nl[k]=m;
        } else {
            char **t=malloc((n0?n0:1)*sizeof(char*));
            for(size_t i=0;i<n0;i++) t[i]=(char*)str_get(v,i);
            qsort(t,n0,sizeof(char*),lv_cmp_str);
            size_t m=0;
            for(size_t i=0;i<n0;i++){ if(m && !strcmp(t[i],t[m-1])) continue; t[m++]=t[i]; }
            /* the cells may move when rows are added: keep copies */
            for(size_t i=0;i<m;i++) t[i]=strdup(t[i]);
            sl[k]=t; nl[k]=m;
        }
        total*=(double)nl[k];
    }
    int rc=0; size_t added=0;
    if(total > 2e8){ tea_err("fillin: %.0f combinations is more than tea will make\n", total); rc=901; }
    if(!rc){
        KMap have; kmap_init(&have,n0);
        char key[4096];
        for(size_t i=0;i<n0;i++){ keystr(f,vv,nv,i,key,sizeof key); kmap_put(&have,key,(long)i); }
        Variable *fv=var_add(f,"_fillin",VT_NUM);
        for(size_t i=0;i<n0;i++) fv->num[i]=0;
        size_t ntot=(size_t)total;
        size_t *idx=calloc((size_t)nv,sizeof(size_t));
        size_t r=n0; frame_set_nobs(f,n0+1);            /* a scratch row for the key */
        for(size_t q=0;q<ntot;q++){
            /* the combination idx, written into row r */
            for(int k=0;k<nv;k++){
                Variable *v=&f->vars[vv[k]];
                if(v->type==VT_NUM) v->num[r]=xl[k][idx[k]]; else str_set(v,r,sl[k][idx[k]]);
            }
            keystr(f,vv,nv,r,key,sizeof key);
            if(kmap_get(&have,key)<0){
                f->vars[var_find(f,"_fillin")].num[r]=1;
                r++; added++; frame_set_nobs(f,r+1);
            }
            for(int k=nv-1;k>=0;k--){ if(++idx[k]<nl[k]) break; idx[k]=0; }
        }
        frame_set_nobs(f,r);                             /* the scratch row goes */
        free(idx); kmap_free(&have);
        frame_unsort(f);
        frame_physical_sort(f,vv,nv,NULL);
        if(!c->quiet) printf("(%zu observation%s added)\n", added, added==1?"":"s");
    }
    for(int k=0;k<nv;k++){ free(xl[k]); if(sl[k]){ for(size_t i=0;i<nl[k];i++) free(sl[k][i]); free(sl[k]); } }
    free(xl); free(sl); free(nl); free(vv);
    return rc;
}

/* ---- tsfill ---------------------------------------------------------- *
 * tsfill [, full]
 * Adds a row for every time between the first and the last that the data
 * skip; the other variables are missing there.  With panels each panel
 * is filled between its own first and last time, and full fills every
 * panel from the first time of any to the last.  The data are left in
 * panel and time order.                                                 */
static int do_tsfill(Cmd *c){
    Frame *f=c->f;
    { const char *a=c->varlist; while(*a==' ')a++; if(*a){ tea_err("tsfill: takes no variables (it fills the time variable of tsset or xtset)\n"); return 198; } }
    if(c->ifexp[0] || c->in_lo>0 || c->in_hi>0){ tea_err("tsfill: if and in are not allowed\n"); return 101; }
    if(f->ts_time<0){ tea_err("tsfill: time variable not set (tsset or xtset the data first)\n"); return 111; }
    bool full=opt_present(c->options,"full");
    int pv=f->ts_panel, tv=f->ts_time;
    if(full && pv<0){ tea_err("tsfill: full is for panel data\n"); return 198; }
    if(f->vars[tv].type!=VT_NUM || (pv>=0 && f->vars[pv].type!=VT_NUM)){ tea_err("tsfill: the panel and time variables are numbers\n"); return 109; }
    double delta = f->ts_delta>0 ? (double)f->ts_delta : 1.0;
    char pname[33]="", tname[33];
    if(pv>=0) snprintf(pname,sizeof pname,"%s",f->vars[pv].name);
    snprintf(tname,sizeof tname,"%s",f->vars[tv].name);
    int keys[2], nk=0; if(pv>=0) keys[nk++]=pv; keys[nk++]=tv;
    frame_physical_sort(f,keys,nk,NULL);
    size_t n0=f->nobs;
    double gmin=0, gmax=0; int gany=0;
    for(size_t i=0;i<n0;i++){
        double t=f->vars[tv].num[i]; if(sv_is_miss(t)) continue;
        if(!gany || t<gmin) gmin=t;
        if(!gany || t>gmax) gmax=t;
        gany=1;
    }
    /* the rows to add: (panel, time) pairs */
    size_t cap=64, na=0; double *ap=malloc(cap*sizeof(double)), *at=malloc(cap*sizeof(double));
    int rc=0;
    #define TSF_ADD(P,T) do{ if(na==cap){ cap*=2; ap=realloc(ap,cap*sizeof(double)); at=realloc(at,cap*sizeof(double)); } \
                             if(na>200000000u){ rc=901; } else { ap[na]=(P); at[na]=(T); na++; } }while(0)
    size_t i=0;
    while(i<n0 && !rc){
        size_t j=i;                                       /* the panel is rows i .. j-1 */
        if(pv>=0){ double p=f->vars[pv].num[i];
            while(j<n0 && (f->vars[pv].num[j]==p || (sv_is_miss(p) && sv_is_miss(f->vars[pv].num[j])))) j++; }
        else j=n0;
        double p = pv>=0 ? f->vars[pv].num[i] : 0;
        /* rows with a time, in order (a missing time sorts last) */
        size_t e=i; while(e<j && !sv_is_miss(f->vars[tv].num[e])) e++;
        for(size_t r=i;r+1<e && !rc;r++){
            double t0=f->vars[tv].num[r], t1=f->vars[tv].num[r+1];
            if(t1==t0){ tea_err("tsfill: repeated time values%s\n", pv>=0?" within panel":""); rc=451; break; }
            for(double t=t0+delta; t<t1-delta*1e-9 && !rc; t+=delta) TSF_ADD(p,t);
        }
        if(full && e>i && !rc){
            double first=f->vars[tv].num[i], last=f->vars[tv].num[e-1];
            for(double t=first-delta; t>gmin-delta*1e-9 && !rc; t-=delta) TSF_ADD(p,t);
            for(double t=last+delta;  t<gmax+delta*1e-9 && !rc; t+=delta) TSF_ADD(p,t);
        }
        i=j;
    }
    #undef TSF_ADD
    if(rc==901) tea_err("tsfill: more rows to add than tea will make\n");
    if(!rc && na){
        frame_set_nobs(f,n0+na);
        for(size_t k=0;k<na;k++){
            if(pv>=0) f->vars[var_find(f,pname)].num[n0+k]=ap[k];
            f->vars[var_find(f,tname)].num[n0+k]=at[k];
        }
        frame_unsort(f);
        nk=0; if(pv>=0) keys[nk++]=var_find(f,pname); keys[nk++]=var_find(f,tname);
        frame_physical_sort(f,keys,nk,NULL);
        frame_ts_sync(f);
    }
    if(!rc && !c->quiet) printf("(%zu observation%s added)\n", na, na==1?"":"s");
    free(ap); free(at);
    return rc;
}

/* ---- tsappend -------------------------------------------------------- *
 * tsappend, add(#)
 * # periods after the last one, for the time series or for each panel:
 * the time variable goes on, every other variable is missing.           */
static int do_tsappend(Cmd *c){
    Frame *f=c->f;
    { const char *a=c->varlist; while(*a==' ')a++; if(*a){ tea_err("tsappend: takes no variables\n"); return 198; } }
    if(f->ts_time<0){ tea_err("tsappend: time variable not set (tsset or xtset the data first)\n"); return 111; }
    char ab[32]="";
    if(opt_value(c->options,"last",ab,sizeof ab)){ tea_err("tsappend: last() is not available; give the number of periods in add(#)\n"); return 198; }
    if(!opt_value(c->options,"add",ab,sizeof ab)){ tea_err("tsappend: add(#) is required\n"); return 198; }
    char *e2; long add=strtol(ab,&e2,10);
    if(e2==ab || *e2 || add<1 || add>10000000){ tea_err("tsappend: add(#) is a whole number, 1 or more\n"); return 198; }
    int pv=f->ts_panel, tv=f->ts_time;
    if(f->vars[tv].type!=VT_NUM || (pv>=0 && f->vars[pv].type!=VT_NUM)){ tea_err("tsappend: the panel and time variables are numbers\n"); return 109; }
    double delta = f->ts_delta>0 ? (double)f->ts_delta : 1.0;
    char pname[33]="", tname[33];
    if(pv>=0) snprintf(pname,sizeof pname,"%s",f->vars[pv].name);
    snprintf(tname,sizeof tname,"%s",f->vars[tv].name);
    int keys[2], nk=0; if(pv>=0) keys[nk++]=pv; keys[nk++]=tv;
    frame_physical_sort(f,keys,nk,NULL);
    size_t n0=f->nobs;
    size_t cap=64, na=0; double *ap=malloc(cap*sizeof(double)), *at=malloc(cap*sizeof(double));
    size_t i=0;
    while(i<n0){
        size_t j=i;
        if(pv>=0){ double p=f->vars[pv].num[i];
            while(j<n0 && (f->vars[pv].num[j]==p || (sv_is_miss(p) && sv_is_miss(f->vars[pv].num[j])))) j++; }
        else j=n0;
        double p = pv>=0 ? f->vars[pv].num[i] : 0;
        size_t e=i; while(e<j && !sv_is_miss(f->vars[tv].num[e])) e++;       /* a missing time sorts last */
        if(e>i && !(pv>=0 && sv_is_miss(p))){
            double last=f->vars[tv].num[e-1];
            for(long k=1;k<=add;k++){
                if(na==cap){ cap*=2; ap=realloc(ap,cap*sizeof(double)); at=realloc(at,cap*sizeof(double)); }
                ap[na]=p; at[na]=last+delta*(double)k; na++;
            }
        }
        i=j;
    }
    if(na){
        frame_set_nobs(f,n0+na);
        for(size_t k=0;k<na;k++){
            if(pv>=0) f->vars[var_find(f,pname)].num[n0+k]=ap[k];
            f->vars[var_find(f,tname)].num[n0+k]=at[k];
        }
        frame_unsort(f);
        nk=0; if(pv>=0) keys[nk++]=var_find(f,pname); keys[nk++]=var_find(f,tname);
        frame_physical_sort(f,keys,nk,NULL);
        frame_ts_sync(f);
    }
    free(ap); free(at);
    return 0;
}

/* ---- xtile ----------------------------------------------------------- *
 * xtile newvar = exp [if] [in] [weight] [, nquantiles(#) cutpoints(var)]
 * The quantile group of each row: 1 below or at the first cut point, 2
 * above it and below or at the second, ...  The cut points are the
 * quantiles of the expression (Stata's rule: with P = W k / nq, the
 * first value whose cumulated weight is above P, or its mean with the
 * value before it when that one's cumulated weight is P), or, with
 * cutpoints(), the values of a variable.                                */
static int xtw_cmp(const void *a,const void *b){ double x=((const XtW*)a)->x, y=((const XtW*)b)->x; return x<y?-1:x>y; }
static int xt_dcmp(const void *a,const void *b){ double x=*(const double*)a, y=*(const double*)b; return x<y?-1:x>y; }
static int do_xtile(Cmd *c){
    char *eq=strchr(c->varlist,'=');
    if(!eq){ tea_err("xtile: newvar = expression is required:  xtile q = income, nquantiles(4)\n"); return 198; }
    char lhs[128]; snprintf(lhs,sizeof lhs,"%.*s",(int)(eq-c->varlist),c->varlist);
    char nm[64]="", a2[64]="";
    int nw=sscanf(lhs,"%63s %63s",nm,a2);
    if(nw==2 && (!strcmp(nm,"double")||!strcmp(nm,"float")||!strcmp(nm,"long")||!strcmp(nm,"int")||!strcmp(nm,"byte")))
        snprintf(nm,sizeof nm,"%s",a2);
    else if(nw!=1){ tea_err("xtile: one new variable before the = sign\n"); return 198; }
    { int nrc=check_new_varname(nm,"xtile"); if(nrc) return nrc; }
    if(var_find(c->f,nm)>=0){ tea_err("xtile: variable %s already defined\n", nm); return 110; }
    const char *rhs=eq+1; while(*rhs==' ')rhs++;
    if(!*rhs){ tea_err("xtile: an expression after the = sign\n"); return 198; }
    if(opt_present(c->options,"altdef")){ tea_err("xtile: tea does not have altdef (the other definition of a quantile)\n"); return 198; }
    char nb[32]="", cutv[64]="";
    int nq=2;
    if(opt_value(c->options,"nquantiles",nb,sizeof nb) || opt_value(c->options,"nq",nb,sizeof nb) || opt_value(c->options,"n",nb,sizeof nb)){
        char *e=NULL; long t=strtol(nb,&e,10);
        if(e==nb || *e || t<2){ tea_err("xtile: nquantiles(#) is a whole number, 2 or more\n"); return 198; }
        nq=(int)t;
    }
    int have_cut = opt_value(c->options,"cutpoints",cutv,sizeof cutv) || opt_value(c->options,"c",cutv,sizeof cutv);
    if(have_cut && nb[0]){ tea_err("xtile: nquantiles() and cutpoints() are two ways to give the cut points; give one\n"); return 198; }
    int cvi=-1;
    if(have_cut){ cvi=var_find_abbrev(c->f,cutv);
        if(cvi<0 || c->f->vars[cvi].type!=VT_NUM){ tea_err("xtile: cutpoints(%s): a numeric variable\n", cutv); return 111; } }
    double *x=NULL, *w=NULL; unsigned char *sel=NULL;
    int rc=dc_rows_eval(c,"xtile",rhs,&x); if(rc) return rc;
    rc=dc_rows_selected(c,"xtile",&sel); if(rc){ free(x); return rc; }
    if(c->wexp[0]){
        if(c->wtype==4){ tea_err("xtile: iweights are not allowed\n"); free(x); free(sel); return 101; }
        rc=dc_rows_eval(c,"xtile",c->wexp,&w); if(rc){ free(x); free(sel); return rc; }
    }
    size_t n=c->f->nobs, m=0;
    double *cut=NULL; int ncut=0;
    if(have_cut){
        cut=malloc((n?n:1)*sizeof(double));
        for(size_t i=0;i<n;i++){ double t=c->f->vars[cvi].num[i]; if(!sv_is_miss(t)) cut[ncut++]=t; }
        qsort(cut,(size_t)ncut,sizeof(double),xt_dcmp);
    } else {
        XtW *s=malloc((n?n:1)*sizeof(XtW)); double W=0;
        for(size_t i=0;i<n;i++){
            if(!sel[i] || sv_is_miss(x[i]) || isnan(x[i])) continue;
            double wi=1;
            if(w){ wi=w[i]; if(sv_is_miss(wi) || isnan(wi) || wi<=0) continue; }
            s[m].x=x[i]; s[m].w=wi; m++; W+=wi;
        }
        qsort(s,m,sizeof(XtW),xtw_cmp);
        ncut=nq-1; cut=malloc((size_t)(ncut?ncut:1)*sizeof(double));
        for(int k=1;k<nq;k++){
            double P=W*(double)k/(double)nq, cw=0, q=SV_MISS;
            for(size_t i=0;i<m;i++){
                double before=cw; cw+=s[i].w;
                if(cw>P){ q = (i>0 && before==P) ? (s[i-1].x+s[i].x)/2.0 : s[i].x; break; }
            }
            if(sv_is_miss(q) && m) q=s[m-1].x;
            cut[k-1]=q;
        }
        free(s);
    }
    Variable *nv=var_add(c->f,nm,VT_NUM);
    for(size_t i=0;i<n;i++){
        nv->num[i]=SV_MISS;
        if(!sel[i] || sv_is_miss(x[i]) || isnan(x[i])) continue;
        if(!have_cut && m==0) continue;
        int g=1; for(int k=0;k<ncut;k++) if(!sv_is_miss(cut[k]) && cut[k]<x[i]) g=k+2;
        nv->num[i]=g;
    }
    free(x); free(w); free(sel); free(cut);
    return 0;
}

/* ---- split ----------------------------------------------------------- *
 * split strvar [if] [in] [, generate(stub) parse(strings) limit(#)
 *                           notrim destring ignore("chars") force]
 * The parts of a string between the parse strings (a blank, unless
 * parse() gives others) become new variables stub1, stub2, ...; stub is
 * the variable's own name unless generate() gives another.  The string
 * is trimmed of blanks at its ends first, unless notrim.  destring makes
 * a new variable numeric when all its parts are numbers.  r(nvars) and
 * r(varlist) tell what was made.
 * With no parse(), splitting takes the words: any run of blanks is one
 * break, and there is no empty part (Stata, run 23: "d  e" is d and e).
 * With parse(), two parse strings in a row have an empty part between
 * them -- also when the string is a blank, parse(" ") (run 24; tea
 * 1.6.96 treated that as it treats no parse()).                        */
static int do_split(Cmd *c){
    int *vv=NULL, nv=varlist_expand(c->f,c->varlist,&vv);
    if(nv!=1){ tea_err("split: one string variable\n"); free(vv); return nv<0?111:(nv==0?100:103); }
    int vi=vv[0]; free(vv);
    if(c->f->vars[vi].type!=VT_STR){ tea_err("split: %s is not a string variable\n", c->f->vars[vi].name); return 109; }
    char stub[64]; snprintf(stub,sizeof stub,"%.60s",c->f->vars[vi].name);
    { char g[64]=""; if(opt_value(c->options,"generate",g,sizeof g) || opt_value(c->options,"gen",g,sizeof g)) snprintf(stub,sizeof stub,"%.60s",g); }
    bool notrim=opt_present(c->options,"notrim"), destr=opt_present(c->options,"destring"), force=opt_present(c->options,"force");
    char ignore[64]=""; if(opt_value(c->options,"ignore",ignore,sizeof ignore)) unquote_str(ignore);
    if((force || ignore[0]) && !destr){ tea_err("split: force and ignore() go with destring\n"); return 198; }
    long limit=0; { char lb[32]="";
        if(opt_value(c->options,"limit",lb,sizeof lb)){ char *e=NULL; limit=strtol(lb,&e,10);
            if(e==lb || *e || limit<1){ tea_err("split: limit(#) is a whole number, 1 or more\n"); return 198; } } }
    /* the parse strings */
    enum { MAXP=32 }; char ps[MAXP][64]; int np=0; bool words=false;
    { char pb[512]="";
      if(opt_value(c->options,"parse",pb,sizeof pb) || opt_value(c->options,"p",pb,sizeof pb)){
          const char *s=pb;
          while(*s && np<MAXP){
              while(*s==' ') s++;
              if(!*s) break;
              size_t L=0;
              if(*s=='"'){ s++; while(*s && *s!='"' && L<63) ps[np][L++]=*s++; if(*s=='"') s++; }
              else { while(*s && *s!=' ' && L<63) ps[np][L++]=*s++; }
              ps[np][L]=0; if(L) np++;
          }
          if(!np){ tea_err("split: parse() names no string to split at\n"); return 198; }
      } else { strcpy(ps[0]," "); np=1; words=true; }
    }
    if(words && notrim){
        tea_err("split: notrim does not go with splitting at blanks, which leaves the blanks out;\n"
                "       give parse() another string\n");
        return 198; }
    unsigned char *sel=NULL; int rc=dc_rows_selected(c,"split",&sel); if(rc) return rc;
    Frame *f=c->f; size_t n=f->nobs;
    /* the parts of each row */
    char ***parts=calloc(n?n:1,sizeof(char**)); int *npart=calloc(n?n:1,sizeof(int)); int maxp=0;
    for(size_t i=0;i<n;i++){
        if(!sel[i]) continue;
        const char *src=str_get(&f->vars[vi],i);
        char *buf=strdup(src), *s=buf;
        if(!notrim){ while(*s==' ') s++; size_t L=strlen(s); while(L && s[L-1]==' ') s[--L]=0; }
        if(!*s){ free(buf); continue; }
        int cap=4; parts[i]=malloc((size_t)cap*sizeof(char*));
        for(;;){
            /* the nearest parse string; of two at one place, the one named first */
            char *best=NULL; size_t blen=0;
            for(int k=0;k<np;k++){ char *h=strstr(s,ps[k]); if(h && (!best || h<best)){ best=h; blen=strlen(ps[k]); } }
            if(npart[i]==cap){ cap*=2; parts[i]=realloc(parts[i],(size_t)cap*sizeof(char*)); }
            if(!best || (limit && npart[i]+1==limit)){
                /* the last part: what is left, up to the next parse string */
                if(best) *best=0;
                parts[i][npart[i]++]=strdup(s); break; }
            *best=0; parts[i][npart[i]++]=strdup(s); s=best+blen;
            if(words) while(*s==' ') s++;
            /* a parse string at the very end has no part after it
             * (Stata, run 25: "  d  e " at blanks, notrim, is five parts,
             * not six) */
            if(!*s) break;
        }
        if(npart[i]>maxp) maxp=npart[i];
        free(buf);
    }
    /* the names must be free */
    for(int k=1;k<=maxp && !rc;k++){
        char nm[80]; snprintf(nm,sizeof nm,"%s%d",stub,k);
        rc=check_new_varname(nm,"split");
        if(!rc && var_find(f,nm)>=0){ tea_err("split: variable %s already defined\n", nm); rc=110; }
    }
    char made[2048]=""; size_t mp=0; int nstr=0, nnum=0;
    for(int k=1;k<=maxp && !rc;k++){
        char nm[80]; snprintf(nm,sizeof nm,"%s%d",stub,k);
        int numeric=0;
        if(destr){
            numeric=1; int any=0;
            for(size_t i=0;i<n && numeric;i++){
                if(npart[i]<k || !parts[i][k-1][0]) continue;
                double t; any=1;
                if(!parse_destring(parts[i][k-1], ignore[0]?ignore:NULL, &t) && !force) numeric=0;
            }
            if(!any) numeric=0;
        }
        Variable *v=var_add(f,nm,numeric?VT_NUM:VT_STR);
        for(size_t i=0;i<n;i++){
            const char *t = npart[i]>=k ? parts[i][k-1] : "";
            if(numeric){ double d=SV_MISS; if(t[0] && !parse_destring(t, ignore[0]?ignore:NULL, &d)) d=SV_MISS; v->num[i]=d; }
            else str_set(v,i,t);
        }
        if(numeric) nnum++; else nstr++;
        if(mp+strlen(nm)+2<sizeof made) mp+=(size_t)snprintf(made+mp,sizeof made-mp,"%s%s",mp?" ":"",nm);
    }
    for(size_t i=0;i<n;i++){ for(int k=0;k<npart[i];k++) free(parts[i][k]); free(parts[i]); }
    free(parts); free(npart); free(sel);
    if(rc) return rc;
    { char nb[32]; snprintf(nb,sizeof nb,"%d",maxp); mac_set(&c->ip->rret,"r(nvars)",nb); }
    /* r(varlist) ends in a blank in Stata (run 23), and so here: a
     * do-file may compare the macro with a string */
    { char mv[2052]; snprintf(mv,sizeof mv,"%s%s",made,maxp?" ":""); mac_set(&c->ip->rret,"r(varlist)",mv); }
    if(!c->quiet){
        if(!maxp) printf("(no variable created: %s is empty on the rows chosen)\n", f->vars[vi].name);
        else if(destr) printf("(%d variable%s created, %d as number%s: %s)\n", maxp, maxp==1?"":"s", nnum, nnum==1?"":"s", made);
        else printf("(%d variable%s created as string: %s)\n", maxp, maxp==1?"":"s", made);
    }
    return 0;
}

/* ---- ds -------------------------------------------------------------- *
 * ds [varlist] [, has(type numeric|string) not(type numeric|string)]
 * The names of the variables, in the order of the data, shown and left
 * in r(varlist).                                                        */
static int do_ds(Cmd *c){
    int *vv=NULL, nv;
    const char *a=c->varlist; while(*a==' ')a++;
    if(*a) nv=varlist_expand(c->f,a,&vv);
    else { nv=c->f->nvar; vv=malloc((size_t)(nv?nv:1)*sizeof(int)); for(int j=0;j<nv;j++) vv[j]=j; }
    if(nv<0){ free(vv); return 111; }
    char has[64]="", not_[64]="";
    int h=opt_value(c->options,"has",has,sizeof has), nt=opt_value(c->options,"not",not_,sizeof not_);
    int want=-1;     /* -1 any, VT_NUM, VT_STR */
    const char *spec = h ? has : nt ? not_ : NULL;
    if(spec){
        char kw[32]="", ty[32]="";
        if(sscanf(spec,"%31s %31s",kw,ty)!=2 || strcmp(kw,"type") ||
           (strcmp(ty,"numeric") && strcmp(ty,"string"))){
            tea_err("ds: has() and not() take  type numeric  or  type string\n");
            free(vv); return 198;
        }
        want = !strcmp(ty,"numeric") ? VT_NUM : VT_STR;
        if(nt && !h) want = (want==VT_NUM) ? VT_STR : VT_NUM;
    }
    size_t L=0, blen=256; char *buf=malloc(blen); buf[0]=0; int shown=0, col=0;
    for(int j=0;j<nv;j++){
        Variable *v=&c->f->vars[vv[j]];
        if(!strcmp(v->name,"__tea_in")) continue;
        if(want>=0 && (int)v->type!=want) continue;
        size_t k=strlen(v->name);
        if(L+k+2>blen){ blen=(L+k+2)*2; buf=realloc(buf,blen); }
        if(L) buf[L++]=' ';
        memcpy(buf+L,v->name,k+1); L+=k;
        if(!c->quiet){
            int w=(int)k<12?12:(int)k+1;
            if(col+w>78 && col){ printf("\n"); col=0; }
            printf("%-*s",w,v->name); col+=w;
        }
        shown++;
    }
    if(!c->quiet && shown) printf("\n");
    mac_set(&c->ip->rret,"r(varlist)",buf);
    free(buf); free(vv);
    return 0;
}

/* ---- tempvar --------------------------------------------------------- *
 * tempvar name [name ...]
 * Each name becomes a local macro holding a variable name that is not
 * in use.  The variable is made by whoever generates it; when the
 * do-file that asked for the name ends, the variable is dropped.        */
int g_do_depth = 0;                 /* do-files running inside do-files */
static struct TmpVar { char name[33]; int depth; struct TmpVar *next; } *g_tmpvars = NULL;
static int g_tmpvar_seq = 0;
static void drop_var_named(Frame *f, const char *name);
/* drop the variables whose temporary names were asked for at this
 * do-file depth or deeper, and forget the names */
static void tempvars_drop(Frame *f, int depth){
    struct TmpVar **pp=&g_tmpvars;
    while(*pp){
        if((*pp)->depth>=depth){
            struct TmpVar *t=*pp; *pp=t->next;
            if(f) drop_var_named(f,t->name);
            free(t);
        } else pp=&(*pp)->next;
    }
}
static int do_tempvar(Cmd *c){
    const char *q=c->args; char t[64]; int consumed, any=0;
    while(sscanf(q,"%63s%n",t,&consumed)==1){
        char val[33];
        do { snprintf(val,sizeof val,"__%06d", g_tmpvar_seq++); } while(var_find(c->f,val)>=0);
        mac_set(&c->ip->locals, t, val);
        struct TmpVar *tv=malloc(sizeof *tv);
        snprintf(tv->name,sizeof tv->name,"%s",val); tv->depth=g_do_depth; tv->next=g_tmpvars; g_tmpvars=tv;
        any=1;
        q+=consumed; while(*q==' ')q++;
        if(!*q)break;
    }
    if(!any){ tea_err("tempvar: give the name of a macro:  tempvar touse\n"); return 198; }
    return 0;
}


/* ---- input ----------------------------------------------------------- *
 * input [type] var [[type] var ...]
 *   row of values
 *   ...
 * end
 * A type (byte int long float double, str or str#) goes with the
 * variable after it; a variable with none is a number.  Values are
 * separated by blanks or commas; a string with a blank in it goes in
 * double quotes; . is missing.
 *   - the variables are new and there are no data: they are made
 *   - they are new and there are data: they are added to the rows there
 *     are, one row of values for each; input then ends by itself and
 *     no `end' is written (an `end' before that leaves the rest missing)
 *   - no variable is named: the rows are added below, a value for every
 *     variable of the data
 *   - a variable named exists already: an error (110)
 * The session collects the rows (tea_session_feed) and calls this at
 * `end'.  Nothing is changed unless every row reads.                     */
int tea_input_finish(Interp *ip, const char *header, char **rows, int n, int first_line);
static int input_field(const char **ps, char *out, size_t outsz, int *quoted){
    const char *s=*ps; while(*s==' '||*s=='\t'||*s==',') s++;
    *quoted=0;
    if(!*s || *s=='\r' || *s=='\n'){ *ps=s; return 0; }
    size_t w=0;
    if(*s=='"'){ s++; *quoted=1;
        while(*s && *s!='"' && w<outsz-1) out[w++]=*s++;
        if(*s=='"') s++;
    } else {
        while(*s && *s!=' ' && *s!='\t' && *s!=',' && *s!='\r' && *s!='\n' && w<outsz-1) out[w++]=*s++;
    }
    out[w]=0; *ps=s; return 1;
}
/* The input line: the variables it names, their types, and what the
 * rows are for.  mode 1: new variables; 2: rows below (no name given).
 * Returns the return code; messages are printed here. */
enum { INPUT_MAXV = 512 };
static int input_header(Frame *f, const char *header, char (*names)[33], int *isstr, int *nv_out, int *mode_out){
    int nv=0, rc=0;
    const char *s=header+5;
    int pend_str=-1;                       /* type word waiting for its variable */
    char tok[128];
    while(sscanf(s," %127s",tok)==1 && !rc){
        s=strstr(s,tok)+strlen(tok);
        if(tok[0]==',') break;             /* options: none are taken */
        int is_type=0, tstr=0;
        if(!strcmp(tok,"byte")||!strcmp(tok,"int")||!strcmp(tok,"long")||!strcmp(tok,"float")||!strcmp(tok,"double")){ is_type=1; tstr=0; }
        else if(!strncmp(tok,"str",3)){
            const char *d=tok+3; int alld=1; for(;*d;d++) if(!isdigit((unsigned char)*d)) alld=0;
            if(alld || !strcmp(tok,"strL")){ is_type=1; tstr=1; }
        }
        if(is_type){
            if(pend_str>=0){ tea_err("input: two types in a row before %s\n", tok); rc=198; }
            pend_str=tstr; continue;
        }
        if(nv==INPUT_MAXV){ tea_err("input: more than %d variables\n", INPUT_MAXV); rc=198; break; }
        if(!(isalpha((unsigned char)tok[0])||tok[0]=='_') || strlen(tok)>32){
            tea_err("input: %s is not a variable name\n", tok); rc=198; break; }
        snprintf(names[nv],33,"%s",tok);
        isstr[nv]= pend_str>0; pend_str=-1; nv++;
    }
    if(!rc && pend_str>=0){ tea_err("input: a type with no variable after it\n"); rc=198; }
    int mode=0;
    if(!rc){
        if(nv==0){
            if(f->nvar==0){ tea_err("input: name the variables:  input x y\n"); rc=198; }
            else { mode=2; nv=f->nvar<INPUT_MAXV?f->nvar:INPUT_MAXV;
                   for(int j=0;j<nv;j++){ snprintf(names[j],33,"%s",f->vars[j].name); isstr[j]=f->vars[j].type==VT_STR; } }
        } else {
            mode=1;
            for(int j=0;j<nv && !rc;j++) if(var_find(f,names[j])>=0){
                tea_err("input: variable %s already defined\n"
                        "       (to add rows to the data, give input with no variable names)\n", names[j]);
                rc=110; }
        }
    }
    *nv_out=nv; *mode_out=mode;
    return rc;
}
/* Called at the input line.  A faulty line is reported here, and the
 * rows are then not read (Stata: the lines after it are commands).
 * *rows_wanted: when new variables go beside rows that are there, input
 * reads one row for each and ends by itself, with no `end' (Stata, run
 * 19 of the comparison); 0 means the rows run up to `end'. */
int tea_input_begin(Interp *ip, const char *header, long *rows_wanted);
int tea_input_begin(Interp *ip, const char *header, long *rows_wanted){
    Frame *f=ip->ws->cur;
    char (*names)[33]=calloc(INPUT_MAXV,33); int *isstr=calloc(INPUT_MAXV,sizeof(int)); int nv=0, mode=0;
    int rc=input_header(f,header,names,isstr,&nv,&mode);
    *rows_wanted = (!rc && mode==1 && f->nobs>0) ? (long)f->nobs : 0;
    free(names); free(isstr);
    return rc;
}
int tea_input_finish(Interp *ip, const char *header, char **rows, int n, int first_line){
    Frame *f=ip->ws->cur;
    enum { MAXV = INPUT_MAXV };
    char (*names)[33]=calloc(MAXV,33); int *isstr=calloc(MAXV,sizeof(int)); int nv=0, mode=0;
    int rc=input_header(f,header,names,isstr,&nv,&mode);
    /* read every row before touching the data */
    double *num=NULL; char **str=NULL; int nr=0;
    if(!rc){
        num=malloc((size_t)(n?n:1)*nv*sizeof(double)); str=calloc((size_t)(n?n:1)*nv,sizeof(char*));
        for(int r=0;r<n && !rc;r++){
            const char *p=rows[r]; char fld[2048]; int q;
            /* a blank row is skipped */
            const char *t=p; while(*t==' '||*t=='\t'||*t=='\r'||*t=='\n') t++;
            if(!*t) continue;
            for(int j=0;j<nv && !rc;j++){
                if(!input_field(&p,fld,sizeof fld,&q)){
                    tea_err("input: row %d (line %d) has %d value%s, and there are %d variables\n",
                            nr+1, first_line+1+r, j, j==1?"":"s", nv); rc=198; break; }
                if(isstr[j]) str[(size_t)nr*nv+j]=strdup(fld);
                else {
                    if(!q && (!strcmp(fld,".") )) num[(size_t)nr*nv+j]=SV_MISS;
                    else { char *e; double x=strtod(fld,&e);
                        if(q || e==fld || *e){
                            tea_err("input: row %d (line %d): %s is not a number, and %s is a numeric variable\n"
                                    "       (give the variable a string type:  input str20 %s)\n",
                                    nr+1, first_line+1+r, fld, names[j], names[j]); rc=198; break; }
                        num[(size_t)nr*nv+j]=x; }
                }
            }
            if(!rc){ if(input_field(&p,fld,sizeof fld,&q)){
                tea_err("input: row %d (line %d) has more values than the %d variables\n", nr+1, first_line+1+r, nv); rc=198; }
                else nr++; }
        }
    }
    if(!rc){
        size_t base;
        if(mode==1){
            base=0;
            for(int j=0;j<nv;j++){ Variable *v=var_add(f,names[j],isstr[j]?VT_STR:VT_NUM); (void)v; }
            if((size_t)nr>f->nobs) frame_set_nobs(f,(size_t)nr);
        } else {
            base=f->nobs; frame_set_nobs(f,f->nobs+(size_t)nr);
        }
        for(int j=0;j<nv;j++){
            Variable *v=&f->vars[var_find(f,names[j])];
            for(int r=0;r<nr;r++){
                if(isstr[j]) str_set(v,base+r,str[(size_t)r*nv+j]);
                else v->num[base+r]=num[(size_t)r*nv+j];
            }
        }
        frame_unsort(f);
    }
    if(str){ for(size_t k=0;k<(size_t)(n?n:1)*nv;k++) free(str[k]); }
    free(str); free(num); free(names); free(isstr);
    return rc;
}
/* input reached as a command: it stands in a block, where the rows
 * after it are the block's statements and cannot be read as data */
static int do_input_misplaced(Cmd *c){
    (void)c;
    tea_err("input: the rows of data follow the command up to a line that says end,\n"
            "       at the top level of a do-file or at the prompt (not inside a loop or block)\n");
    return 198;
}

/* ---- ttest ----------------------------------------------------------- *
 * Stata [R] ttest, the three everyday forms:
 *   ttest var == #                 one-sample
 *   ttest var1 == var2             paired (obs with both nonmissing)
 *   ttest var [if] [in], by(g) [unequal]   two-sample; unequal = Welch
 * Output follows Stata's table layout; probabilities via the t CDF. */
#ifndef TEA_DECAF
static void ttest_row(const char *lab, long n, double mean, double sd){
    double se = sd / sqrt((double)n);
    double tcrit = gsl_cdf_tdist_Pinv(0.975, (double)(n-1));
    printf("%8.8s |%9ld  %10.6g  %10.6g  %10.6g  %10.6g  %10.6g\n",
           lab, n, mean, se, sd, mean - tcrit*se, mean + tcrit*se);
}
/* Footer shared by every ttest variant: what is being tested, the
 * statistic, and the p-value under each of the three alternatives.
 * `param` is "diff" or "mean"; `defn` says how it is computed; `null`
 * is the hypothesised value as text. */
static void ttest_r(Cmd *c, const char *key, double v){
    char b[40]; snprintf(b, sizeof b, "%.17g", v);
    mac_set(&c->ip->rret, key, b);
}
/* one sample's N, mean and sd, stored as r(N_k), r(mu_k), r(sd_k) */
static void ttest_r_sample(Cmd *c, int k, long n, double mean, double sd){
    char key[16];
    snprintf(key, sizeof key, "r(N_%d)", k);  ttest_r(c, key, (double)n);
    snprintf(key, sizeof key, "r(mu_%d)", k); ttest_r(c, key, mean);
    snprintf(key, sizeof key, "r(sd_%d)", k); ttest_r(c, key, sd);
}
/* Also stores the test itself: r(t), r(df_t), r(se), and the three
 * p-values r(p_l), r(p) and r(p_u). */
static void ttest_tail(Cmd *c, const char *param, const char *defn, const char *null,
                       double t, double df, double se){
    double p_lt = gsl_cdf_tdist_P(t, df);
    double p_gt = 1.0 - p_lt;
    double p_2  = 2.0 * (t < 0 ? p_lt : p_gt);
    ttest_r(c, "r(t)", t);     ttest_r(c, "r(df_t)", df);  ttest_r(c, "r(se)", se);
    ttest_r(c, "r(p_l)", p_lt); ttest_r(c, "r(p)", p_2);   ttest_r(c, "r(p_u)", p_gt);
    printf("%s = %s\n", param, defn);
    printf("Null hypothesis: %s = %s        t = %.4f,  df = %.4g\n", param, null, t, df);
    printf("p-value against each alternative:\n");
    printf("    %s < %s: %6.4f        %s != %s: %6.4f        %s > %s: %6.4f\n",
           param, null, p_lt, param, null, p_2, param, null, p_gt);
}
static int do_ttest(Cmd *c){
    /* parse "a == b" | "a == #" | "a" (+by) from varlist/args */
    char lhs[65]="", rhs[65]="";
    const char *eq = strstr(c->varlist, "==");
    if(!eq) eq = strchr(c->varlist, '=');
    if(eq){
        size_t ll = (size_t)(eq - c->varlist);
        while(ll && (c->varlist[ll-1]==' ')) ll--;
        if(ll >= sizeof lhs) ll = sizeof lhs - 1;
        memcpy(lhs, c->varlist, ll); lhs[ll]=0;
        const char *r = eq; while(*r=='=' ) r++; while(*r==' ') r++;
        snprintf(rhs, sizeof rhs, "%s", r);
        size_t rl=strlen(rhs); while(rl && rhs[rl-1]==' ') rhs[--rl]=0;
    } else {
        sscanf(c->varlist, "%64s", lhs);
    }
    int vi = var_find(c->f, lhs);
    if(vi < 0 || c->f->vars[vi].type != VT_NUM){
        tea_err("ttest: numeric variable required\n"); return 111; }
    Node *ifn=NULL; const char *pe;
    if(c->ifexp[0]){ ifn=expr_parse(c->ifexp,c->f,&pe);
        if(!ifn){ tea_err("if error: %s\n",pe); return 111; } }
    EvalCtx ec={0}; ec.f=c->f;
    Sel sel={ifn,c->in_lo,c->in_hi};
    char byv[33]="";
    int has_by = opt_value(c->options,"by",byv,sizeof byv);
    /* unequal: Satterthwaite's degrees of freedom.  welch: Welch's, which
     * is a different formula (it was an alias of unequal before v1.6.66). */
    int welch = opt_present(c->options,"welch");
    int unequal = opt_present(c->options,"unequal") || welch;
    int rc = 0;

    if(has_by){
        int bi = var_find(c->f, byv);
        if(bi < 0){ tea_err("ttest: by() variable %s not found\n", byv); node_free(ifn); return 111; }
        Variable *bv=&c->f->vars[bi], *xv=&c->f->vars[vi];
        double g1v=0,g2v=0; char g1s[65]="",g2s[65]=""; int ng=0;
        long n1=0,n2=0; double s1=0,s2=0,ss1=0,ss2=0;
        for(size_t r=0;r<c->f->nobs;r++){
            if(!sel_ok(&sel,&ec,r,r+1)) continue;
            double x=xv->num[r]; if(sv_is_miss(x)) continue;
            int g=-1;
            if(bv->type==VT_NUM){ double b=bv->num[r]; if(sv_is_miss(b)) continue;
                if(ng>0 && b==g1v) g=0; else if(ng>1 && b==g2v) g=1;
                else if(ng<2){ if(ng==0)g1v=b; else g2v=b; g=ng++; }
            } else { const char *b=bv->str[r]?bv->str[r]:"";
                if(ng>0 && !strcmp(b,g1s)) g=0; else if(ng>1 && !strcmp(b,g2s)) g=1;
                else if(ng<2){ snprintf(ng==0?g1s:g2s,65,"%s",b); g=ng++; }
            }
            if(g<0){ tea_err("ttest: by() has more than 2 groups\n");
                node_free(ifn); return 420; }
            if(g==0){ n1++; s1+=x; ss1+=x*x; } else { n2++; s2+=x; ss2+=x*x; }
        }
        /* Group 1 is the smaller value of the by() variable, group 2 the
         * larger, whichever comes first in the data.  diff = mean(1) -
         * mean(2), so the order sets the sign of t.  (The first value met
         * was group 1 before v1.6.66.) */
        if(ng==2 && (bv->type==VT_NUM ? g1v>g2v : strcmp(g1s,g2s)>0)){
            long tn=n1; n1=n2; n2=tn;
            double td=s1; s1=s2; s2=td;  td=ss1; ss1=ss2; ss2=td;  td=g1v; g1v=g2v; g2v=td;
            char ts[65]; snprintf(ts,65,"%s",g1s); snprintf(g1s,65,"%s",g2s); snprintf(g2s,65,"%s",ts);
        }
        if(n1<2||n2<2){ tea_err("ttest: insufficient observations\n"); node_free(ifn); return 2000; }
        double m1=s1/n1, m2=s2/n2;
        double v1=(ss1-s1*s1/n1)/(n1-1), v2=(ss2-s2*s2/n2)/(n2-1);
        double d1=sqrt(v1), d2=sqrt(v2);
        char l1[65],l2[65];
        if(bv->type==VT_NUM){ snprintf(l1,65,"%g",g1v); snprintf(l2,65,"%g",g2v); }
        else { snprintf(l1,65,"%s",g1s); snprintf(l2,65,"%s",g2s); }
        printf("Two-sample t test, %s variances\n", unequal?"unequal":"equal");
        printf("------------------------------------------------------------------------------\n");
        printf("   Group |        N        Mean  Std. error   Std. dev.   lower 95%%   upper 95%%\n");
        printf("---------+--------------------------------------------------------------------\n");
        ttest_row(l1,n1,m1,d1);
        ttest_row(l2,n2,m2,d2);
        printf("---------+--------------------------------------------------------------------\n");
        long N=n1+n2; double mC=(s1+s2)/N;
        double vC=((ss1+ss2)-(s1+s2)*(s1+s2)/N)/(N-1);
        ttest_row("Combined",N,mC,sqrt(vC));
        printf("---------+--------------------------------------------------------------------\n");
        double diff=m1-m2, sed, df;
        if(unequal){
            sed=sqrt(v1/n1+v2/n2);
            double a=v1/n1,b=v2/n2;
            if(welch) df=-2.0+(a+b)*(a+b)/(a*a/(n1+1)+b*b/(n2+1));
            else      df=(a+b)*(a+b)/(a*a/(n1-1)+b*b/(n2-1));   /* Satterthwaite */
        } else {
            double sp2=((n1-1)*v1+(n2-1)*v2)/(N-2);
            sed=sqrt(sp2*(1.0/n1+1.0/n2));
            df=(double)(N-2);
        }
        double tcrit=gsl_cdf_tdist_Pinv(0.975,df);
        printf("%8.8s |%9s  %10.6g  %10.6g  %10s  %10.6g  %10.6g\n",
               "diff","",diff,sed,"",diff-tcrit*sed,diff+tcrit*sed);
        printf("------------------------------------------------------------------------------\n");
        char what[160]; snprintf(what,sizeof what,"mean(%s) - mean(%s)",l1,l2);
        ttest_r_sample(c, 1, n1, m1, d1);
        ttest_r_sample(c, 2, n2, m2, d2);
        ttest_tail(c, "diff", what, "0", diff/sed, df, sed);
    } else if(rhs[0] && var_find(c->f,rhs) >= 0){
        /* paired */
        int wi = var_find(c->f, rhs);
        if(c->f->vars[wi].type != VT_NUM){ tea_err("ttest: numeric variable required\n"); node_free(ifn); return 111; }
        Variable *a=&c->f->vars[vi], *b=&c->f->vars[wi];
        long n=0; double sa=0,sb=0,ssa=0,ssb=0,sd_=0,ssd=0;
        for(size_t r=0;r<c->f->nobs;r++){
            if(!sel_ok(&sel,&ec,r,r+1)) continue;
            double x=a->num[r], y=b->num[r];
            if(sv_is_miss(x)||sv_is_miss(y)) continue;
            n++; sa+=x; sb+=y; ssa+=x*x; ssb+=y*y;
            double d=x-y; sd_+=d; ssd+=d*d;
        }
        if(n<2){ tea_err("ttest: insufficient observations\n"); node_free(ifn); return 2000; }
        double ma=sa/n, mb=sb/n, md=sd_/n;
        double va=(ssa-sa*sa/n)/(n-1), vb=(ssb-sb*sb/n)/(n-1), vd=(ssd-sd_*sd_/n)/(n-1);
        printf("Paired t test\n");
        printf("------------------------------------------------------------------------------\n");
        printf("Variable |        N        Mean  Std. error   Std. dev.   lower 95%%   upper 95%%\n");
        printf("---------+--------------------------------------------------------------------\n");
        ttest_row(lhs,n,ma,sqrt(va));
        ttest_row(rhs,n,mb,sqrt(vb));
        printf("---------+--------------------------------------------------------------------\n");
        ttest_row("diff",n,md,sqrt(vd));
        printf("------------------------------------------------------------------------------\n");
        char what[160]; snprintf(what,sizeof what,"mean(%s - %s)",lhs,rhs);
        ttest_r_sample(c, 1, n, ma, sqrt(va));
        ttest_r_sample(c, 2, n, mb, sqrt(vb));
        ttest_tail(c, "diff", what, "0", md/(sqrt(vd)/sqrt((double)n)), (double)(n-1),
                   sqrt(vd)/sqrt((double)n));
    } else if(rhs[0]){
        /* one-sample against a constant */
        char *endp=NULL; double mu=strtod(rhs,&endp);
        if(endp==rhs){ tea_err("ttest: %s is neither a variable nor a number\n",rhs); node_free(ifn); return 111; }
        Variable *a=&c->f->vars[vi];
        long n=0; double sx=0,ssx=0;
        for(size_t r=0;r<c->f->nobs;r++){
            if(!sel_ok(&sel,&ec,r,r+1)) continue;
            double x=a->num[r]; if(sv_is_miss(x)) continue;
            n++; sx+=x; ssx+=x*x;
        }
        if(n<2){ tea_err("ttest: insufficient observations\n"); node_free(ifn); return 2000; }
        double m=sx/n, v=(ssx-sx*sx/n)/(n-1);
        printf("One-sample t test\n");
        printf("------------------------------------------------------------------------------\n");
        printf("Variable |        N        Mean  Std. error   Std. dev.   lower 95%%   upper 95%%\n");
        printf("---------+--------------------------------------------------------------------\n");
        ttest_row(lhs,n,m,sqrt(v));
        printf("------------------------------------------------------------------------------\n");
        double t=(m-mu)/(sqrt(v)/sqrt((double)n)), df=(double)(n-1);
        char what[160], nullv[40];
        snprintf(what,sizeof what,"mean(%s)",lhs);
        snprintf(nullv,sizeof nullv,"%g",mu);
        ttest_r_sample(c, 1, n, m, sqrt(v));
        ttest_tail(c, "mean", what, nullv, t, df, sqrt(v)/sqrt((double)n));
    } else {
        tea_err("ttest: syntax is  ttest var == #  |  ttest var1 == var2  |  ttest var, by(group)\n");
        rc = 198;
    }
    node_free(ifn);
    return rc;
}

#endif /* !TEA_DECAF */
/* ---- correlate ------------------------------------------------------- *
 * Stata: correlate [varlist] [if] [in] [, means covariance]
 * LISTWISE deletion (pwcorr is the pairwise sibling).  Output: the
 * observation count, an optional means table, then the lower-triangular
 * matrix with the variable-name column stub. */
static int do_correlate(Cmd *c){
    int *vs=NULL, nv, n_temps=0; const char *vlerr=NULL;
    const char *vl = c->varlist[0] ? c->varlist : "_all";
    nv = tsop_expand_varlist(c->f, vl, &vs, &n_temps, &vlerr);
    if(nv<=0){ tea_err("correlate: %s\n",vlerr?vlerr:"no variables"); free(vs); return 111; }
    /* numeric only */
    int w=0;
    for(int j=0;j<nv;j++) if(c->f->vars[vs[j]].type==VT_NUM) vs[w++]=vs[j];
    nv=w;
    if(nv<1){ tea_err("correlate: no numeric variables\n"); free(vs); tsop_drop_temps(c->f,n_temps); return 111; }
    Node *ifn=NULL; const char *pe;
    if(c->ifexp[0]){ ifn=expr_parse(c->ifexp,c->f,&pe);
        if(!ifn){ tea_err("if error: %s\n",pe); free(vs); tsop_drop_temps(c->f,n_temps); return 111; } }
    EvalCtx ec={0}; ec.f=c->f;
    Sel sel={ifn,c->in_lo,c->in_hi};
    /* listwise sample */
    unsigned char *use = calloc(c->f->nobs,1);
    long N=0;
    for(size_t r=0;r<c->f->nobs;r++){
        if(!sel_ok(&sel,&ec,r,r+1)) continue;
        {
        int ok=1;
        for(int j=0;j<nv;j++) if(sv_is_miss(c->f->vars[vs[j]].num[r])){ ok=0; break; }
        if(ok){ use[r]=1; N++; }
        }
    }
    node_free(ifn);
    if(N<2){ tea_err("correlate: insufficient observations\n");
        free(use); free(vs); tsop_drop_temps(c->f,n_temps); return 2000; }
    /* moments on the common sample */
    double *mean=calloc(nv,sizeof(double)), *sd=calloc(nv,sizeof(double));
    double *cov=calloc((size_t)nv*nv,sizeof(double));
    double *mn=calloc(nv,sizeof(double)), *mx=calloc(nv,sizeof(double));
    for(int j=0;j<nv;j++){ mn[j]=1e308; mx[j]=-1e308; }
    for(size_t r=0;r<c->f->nobs;r++){ if(!use[r]) continue;
        for(int j=0;j<nv;j++){ double x=c->f->vars[vs[j]].num[r];
            mean[j]+=x; if(x<mn[j])mn[j]=x; if(x>mx[j])mx[j]=x; } }
    for(int j=0;j<nv;j++) mean[j]/=N;
    for(size_t r=0;r<c->f->nobs;r++){ if(!use[r]) continue;
        for(int j=0;j<nv;j++){ double dj=c->f->vars[vs[j]].num[r]-mean[j];
            for(int k=0;k<=j;k++){ double dk=c->f->vars[vs[k]].num[r]-mean[k];
                cov[(size_t)j*nv+k]+=dj*dk; } } }
    for(int j=0;j<nv;j++){ for(int k=0;k<=j;k++) cov[(size_t)j*nv+k]/=(N-1);
        sd[j]=sqrt(cov[(size_t)j*nv+j]); }
    /* stored results: r(N), and for the first two variables r(rho) and
     * r(cov_12) */
    { char bb[40];
      snprintf(bb,sizeof bb,"%ld",N); mac_set(&c->ip->rret,"r(N)",bb);
      if(nv>=2){
          double c12=cov[(size_t)1*nv+0];
          double rho=(sd[0]>0&&sd[1]>0)? c12/(sd[0]*sd[1]) : SV_MISS;
          if(sv_is_miss(rho)) snprintf(bb,sizeof bb,"."); else snprintf(bb,sizeof bb,"%.17g",rho);
          mac_set(&c->ip->rret,"r(rho)",bb);
          snprintf(bb,sizeof bb,"%.17g",c12); mac_set(&c->ip->rret,"r(cov_12)",bb);
      } }
    printf("(%ld observations)\n", N);
    if(opt_present(c->options,"means")){
        printf("\n%12s |%11s%11s%11s%11s\n","Variable","Mean","Std. dev.","Min","Max");
        printf("-------------+--------------------------------------------\n");
        for(int j=0;j<nv;j++)
            printf("%12.12s |%11.7g%11.7g%11.7g%11.7g\n",
                   c->f->vars[vs[j]].name, mean[j], sd[j], mn[j], mx[j]);
    }
    int docov = opt_present(c->options,"covariance");
    int cw = docov ? 10 : 9;      /* covariance needs the wider cell */
    printf("\n%13s|","");
    for(int j=0;j<nv;j++) printf("%*.8s", cw, c->f->vars[vs[j]].name);
    printf("\n-------------+");
    for(int j=0;j<nv;j++) for(int d=0;d<cw;d++) putchar('-');
    printf("\n");
    for(int i=0;i<nv;i++){
        printf("%12.12s |", c->f->vars[vs[i]].name);
        for(int j=0;j<=i;j++){
            if(docov) printf("%10.4g", cov[(size_t)i*nv+j]);
            else{
                double rho=(sd[i]>0&&sd[j]>0)? cov[(size_t)i*nv+j]/(sd[i]*sd[j]) : SV_MISS;
                if(sv_is_miss(rho)) printf("%9s",".");
                else printf("%9.4f",rho);
            }
        }
        printf("\n");
    }
    free(mean);free(sd);free(cov);free(mn);free(mx);free(use);
    free(vs); tsop_drop_temps(c->f,n_temps);
    return 0;
}

#ifndef TEA_DECAF
int do_constraint(Cmd *c);
int do_dfactor(Cmd *c);
int do_sspace(Cmd *c);
int do_areg(Cmd *c);
int do_xtivreg(Cmd *c);
int do_xtabond(Cmd *c);
int do_ucm(Cmd *c);
int do_var(Cmd *c);
int do_vargranger(Cmd *c);
int do_irf(Cmd *c);
int do_lpirf(Cmd *c);
int do_vecrank(Cmd *c);
int do_newey(Cmd *c);
int do_dfuller(Cmd *c);
int do_pperron(Cmd *c);
int do_tsfilter(Cmd *c);
#endif /* !TEA_DECAF */

/* pwcorr varlist [if] [in] [, obs sig star(#) print(#)]
 * Each correlation is over the rows where both variables are present.
 * sig: the two-sided p-value under it, from t = r sqrt((n-2)/(1-r^2))
 * with n-2 degrees of freedom.  obs: the number of rows under it.
 * star(#): an asterisk after a correlation whose p-value is at most #.
 * print(#): only the correlations whose p-value is at most #. */
static int do_pwcorr(Cmd *c){
    extern double tea_ttail(double, double);
    int *vs=NULL, nv, n_temps=0; const char *vlerr=NULL;
    nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    if(nv<=0){ tea_err("pwcorr: %s\n",vlerr?vlerr:"varlist required"); free(vs); return 111; }
    for(int j=0;j<nv;j++) if(c->f->vars[vs[j]].type != VT_NUM){
        tea_err("pwcorr: %s is a string variable\n", c->f->vars[vs[j]].name);
        free(vs); tsop_drop_temps(c->f,n_temps); return 109;
    }
    int o_sig = opt_present(c->options,"sig"), o_obs = opt_present(c->options,"obs");
    double star = -1, prt = -1; char ob[32];
    if(opt_value(c->options,"star",ob,sizeof ob)) star = atof(ob);
    else if(opt_present(c->options,"star")) star = 0.05;
    if(opt_value(c->options,"print",ob,sizeof ob)) prt = atof(ob);
    else if(opt_present(c->options,"print")) prt = 0.05;
    if(opt_present(c->options,"bonferroni") || opt_present(c->options,"sidak")){
        tea_err("pwcorr: the bonferroni and sidak adjustments are not in tea\n");
        free(vs); tsop_drop_temps(c->f,n_temps); return 198;
    }
    Node *ifn=NULL; const char *pe;
    if(c->ifexp[0]){ ifn=expr_parse(c->ifexp,c->f,&pe);
        if(!ifn){ tea_err("if error: %s\n", pe); free(vs); tsop_drop_temps(c->f,n_temps); return 111; } }
    size_t N=c->f->nobs;
    char *use=malloc(N?N:1);
    { EvalCtx ec={0}; ec.f=c->f;
      for(size_t r=0;r<N;r++){
          use[r]=1;
          if(c->in_lo>0&&(long)r+1<c->in_lo) use[r]=0;
          if(c->in_hi>0&&(long)r+1>c->in_hi) use[r]=0;
          if(use[r]&&ifn){ ec.i=r; ec.n=(long)r+1; ec.N=(long)N; if(!expr_eval_bool(ifn,&ec)) use[r]=0; }
      }
      tsidx_free(ec.tsidx); accs_free(&ec.accs); }
    node_free(ifn);
    printf("%12s |","");
    for(int j=0;j<nv;j++) printf(" %9.9s", c->f->vars[vs[j]].name);
    printf("\n-------------+");
    for(int j=0;j<nv;j++) printf("----------");
    printf("\n");
    double *rr=malloc((size_t)nv*sizeof(double)), *pp=malloc((size_t)nv*sizeof(double));
    long *nn=malloc((size_t)nv*sizeof(long));
    double last_rho=SV_MISS; long last_n=0;
    for(int i=0;i<nv;i++){
        for(int j=0;j<=i;j++){
            double sx=0,sy=0,sxx=0,syy=0,sxy=0; long n=0;
            const double *X=c->f->vars[vs[i]].num, *Y=c->f->vars[vs[j]].num;
            for(size_t r=0;r<N;r++){
                if(!use[r]) continue;
                double x=X[r], y=Y[r];
                if(sv_is_miss(x)||sv_is_miss(y))continue;
                n++; sx+=x; sy+=y;
            }
            double mx=n?sx/n:0, my=n?sy/n:0;
            for(size_t r=0;r<N;r++){
                if(!use[r]) continue;
                double x=X[r], y=Y[r];
                if(sv_is_miss(x)||sv_is_miss(y))continue;
                sxx+=(x-mx)*(x-mx); syy+=(y-my)*(y-my); sxy+=(x-mx)*(y-my);
            }
            double rho=(n>1&&sxx>0&&syy>0)?sxy/sqrt(sxx*syy):SV_MISS;
            if(i==j && !sv_is_miss(rho)) rho=1.0;
            double pv=SV_MISS;
            if(!sv_is_miss(rho) && n>2){
                if(fabs(rho)>=1.0) pv=0.0;
                else { double t=rho*sqrt((double)(n-2)/(1.0-rho*rho)); pv=2.0*tea_ttail((double)(n-2),fabs(t)); }
            }
            rr[j]=rho; pp[j]=pv; nn[j]=n;
            /* r(rho), r(N): the first pair (the second variable with the
             * first), which is the only pair when there are two */
            if((i==1 && j==0) || nv==1){ last_rho=rho; last_n=n; }
        }
        printf("%12.12s |", c->f->vars[vs[i]].name);
        for(int j=0;j<=i;j++){
            int show = !(prt>=0 && i!=j && (sv_is_miss(pp[j]) || pp[j]>prt));
            if(!show) printf(" %9s","");
            else if(sv_is_miss(rr[j])) printf(" %9s",".");
            else if(star>=0 && i!=j && !sv_is_miss(pp[j]) && pp[j]<=star) printf(" %8.4f*",rr[j]);
            else printf(" %9.4f",rr[j]);
        }
        printf("\n");
        if(o_sig){
            printf("%12s |","");
            for(int j=0;j<=i;j++){
                int show = !(prt>=0 && (sv_is_miss(pp[j]) || pp[j]>prt));
                if(i==j || sv_is_miss(pp[j]) || !show) printf(" %9s","");
                else printf(" %9.4f",pp[j]);
            }
            printf("\n");
        }
        if(o_obs){
            printf("%12s |","");
            for(int j=0;j<=i;j++) printf(" %9ld",nn[j]);
            printf("\n");
        }
        if((o_sig||o_obs) && i+1<nv) printf("%12s |\n","");
    }
    { char b2[40];
      snprintf(b2,sizeof b2,"%ld",last_n); mac_set(&c->ip->rret,"r(N)",b2);
      if(sv_is_miss(last_rho)) snprintf(b2,sizeof b2,"."); else snprintf(b2,sizeof b2,"%.17g",last_rho);
      mac_set(&c->ip->rret,"r(rho)",b2); }
    free(rr); free(pp); free(nn); free(use);
    free(vs); tsop_drop_temps(c->f,n_temps);
    return 0;
}

/* type FILE: print a text file */
static int do_type(Cmd *c){
    char fn[1024]; snprintf(fn, sizeof fn, "%s", c->args);
    char *cm = NULL; int inq = 0;
    for(char *q = fn; *q; q++){ if(*q == '"') inq = !inq; else if(*q == ',' && !inq){ cm = q; break; } }
    if(cm) *cm = 0;
    { char *e = fn + strlen(fn); while(e > fn && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0; }
    char *st = fn; while(*st == ' ') st++;
    { size_t L = strlen(st); if(L >= 2 && st[0] == '"' && st[L-1] == '"'){ st[L-1] = 0; st++; } }
    if(!*st){ tea_err("type: a file name is needed\n"); return 198; }
    FILE *fp = fopen(st, "r");
    if(!fp){ tea_err("type: file %s not found\n", st); return 601; }
    char buf[4096]; size_t k;
    while((k = fread(buf, 1, sizeof buf, fp)) > 0) fwrite(buf, 1, k, stdout);
    fclose(fp);
    return 0;
}

/* ---- file open/write/close (text mode; compound quotes supported) ----- */
#define FH_MAX 8
static struct { char name[33]; FILE *fp; } g_fh[FH_MAX];
static int do_file(Cmd *c){
    char sub[16]=""; sscanf(c->args,"%15s",sub);
    const char *p = c->args + strlen(sub); while(*p==' ')p++;
    if(!strcmp(sub,"open")){
        char h[33]=""; sscanf(p,"%32s",h);
        /* Stata's file open takes a mode option; tea is text-write only.
         * Consume the words so the option audit accepts them; reject read. */
        (void)opt_present(c->options,"write");
        (void)opt_present(c->options,"text");
        if(opt_present(c->options,"read")){
            tea_err("file open: read mode not implemented (write only)\n");
            return 198;
        }
        const char *u = strstr(p,"using");
        if(!u){ tea_err("file open: using FILE required\n"); return 198; }
        u+=5; while(*u==' ')u++;
        char fn[512]; size_t w=0; int inq=(*u=='"'); if(inq)u++;
        while(*u && w<sizeof fn-1 && (inq?*u!='"':(*u!=' '&&*u!=','))) fn[w++]=*u++;
        fn[w]=0;
        int repl = opt_present(c->options,"replace");
        int app  = opt_present(c->options,"append");
        if(!repl && !app && access(fn,F_OK)==0){
            tea_err("file %s already exists (use ,replace)\n",fn); return 602; }
        int slot=-1;
        for(int i=0;i<FH_MAX;i++) if(!g_fh[i].fp){slot=i;break;}
        if(slot<0){ tea_err("file open: too many open handles\n"); return 198; }
        g_fh[slot].fp=fopen(fn, app?"a":"w");
        if(!g_fh[slot].fp){ tea_err("file open: cannot write %s\n",fn); return 603; }
        snprintf(g_fh[slot].name,33,"%s",h);
        return 0;
    }
    if(!strcmp(sub,"close")){
        char h[33]=""; sscanf(p,"%32s",h);
        for(int i=0;i<FH_MAX;i++)
            if(g_fh[i].fp && !strcmp(g_fh[i].name,h)){
                fclose(g_fh[i].fp); g_fh[i].fp=NULL; g_fh[i].name[0]=0; return 0; }
        tea_err("file close: handle %s not open\n",h); return 198;
    }
    if(!strcmp(sub,"write")){
        char h[33]=""; int consumed=0; sscanf(p,"%32s%n",h,&consumed);
        FILE *fp=NULL;
        for(int i=0;i<FH_MAX;i++)
            if(g_fh[i].fp && !strcmp(g_fh[i].name,h)) fp=g_fh[i].fp;
        if(!fp){ tea_err("file write: handle %s not open\n",h); return 198; }
        const char *q=p+consumed;
        while(*q){
            while(*q==' ')q++;
            if(!*q)break;
            if(q[0]=='_'&&q[1]=='n'&&(q[2]==0||q[2]==' ')){ fputc('\n',fp); q+=2; continue; }
            if(q[0]=='`'&&q[1]=='"'){                     /* compound `"..."' */
                q+=2; const char *e=strstr(q,"\"'");
                if(!e){ tea_err("file write: unterminated compound quote\n"); return 198; }
                fwrite(q,1,(size_t)(e-q),fp); q=e+2; continue;
            }
            if(q[0]=='"'){
                q++; const char *e=strchr(q,'"');
                if(!e){ tea_err("file write: unterminated quote\n"); return 198; }
                fwrite(q,1,(size_t)(e-q),fp); q=e+1; continue;
            }
            /* bare token: write literally up to whitespace */
            const char *e=q; while(*e&&*e!=' ')e++;
            fwrite(q,1,(size_t)(e-q),fp); q=e;
        }
        return 0;
    }
    tea_err("file: use file open|write|close\n");
    return 198;
}

static int do_confirm(Cmd *c){
    char t1[32]="", t2[32]="", rest[512]="";
    sscanf(c->args, "%31s %31s", t1, t2);
    int isnew = !strcmp(t1,"new");
    const char *kind = isnew ? t2 : t1;
    /* the object name = remainder after the keywords, unquoted */
    const char *p = c->args;
    for(int k = 0; k < (isnew?2:1); k++){ while(*p==' ')p++; while(*p&&*p!=' ')p++; }
    while(*p==' ')p++;
    snprintf(rest,sizeof rest,"%s",p);
    size_t L=strlen(rest); while(L&&(rest[L-1]==' '))rest[--L]=0;
    if(L>=2 && rest[0]=='"' && rest[L-1]=='"'){ rest[L-1]=0; memmove(rest,rest+1,L-1); }
    if(!kind[0]||!rest[0]){ tea_err("confirm: syntax is confirm [new] file|variable NAME\n"); return 198; }

    if(!strcmp(kind,"file")){
        int exists = (access(rest,F_OK)==0);
        if(isnew){ if(exists){ tea_err("file %s already exists\n",rest); return 602; } return 0; }
        if(!exists){
            tea_err("file %s not found\n",rest);
            if(strchr(rest,'\\'))
                tea_err("(note: the path contains backslashes \u2014 on Linux/macOS use forward slashes)\n");
            return 601;
        }
        return 0;
    }
    if(!strcmp(kind,"variable")||!strcmp(kind,"numeric")||!strcmp(kind,"string")){
        const char *vn = rest;
        if(!strcmp(kind,"numeric")||!strcmp(kind,"string")){
            /* confirm numeric variable X / confirm string variable X */
            if(!strncmp(rest,"variable ",9)) vn = rest+9;
        }
        int vi = var_find(c->f, vn);
        if(isnew){ if(vi>=0){ tea_err("variable %s already defined\n",vn); return 110; } return 0; }
        if(vi<0){ tea_err("variable %s not found\n",vn); return 111; }
        if(!strcmp(kind,"numeric") && c->f->vars[vi].type!=VT_NUM){ tea_err("%s is a string variable\n",vn); return 7; }
        if(!strcmp(kind,"string") && c->f->vars[vi].type==VT_NUM){ tea_err("%s is a numeric variable\n",vn); return 7; }
        return 0;
    }
    tea_err("confirm: unknown kind '%s' (file|variable)\n", kind);
    return 198;
}

static int do_history(Cmd *c){
    extern Interp *g_tea_interp;
    Interp *ip = g_tea_interp;
    if(!ip){ tea_err("history: no session\n"); return 198; }
    char sub[64]=""; sscanf(c->args,"%63s",sub);
    if(!strcmp(sub,"clear")){
        for(int i=0;i<ip->nhist;i++) free(ip->hist[i]);
        ip->nhist = 0;
        printf("(history cleared)\n");
        return 0;
    }
    if(!strcmp(sub,"save")){
        char fn[512]="";
        { char buf[600]; snprintf(buf,sizeof buf,"%s",c->args);
          buf[strcspn(buf,",")]=0; sscanf(buf,"%*s %511s",fn); }
        if(!fn[0]){ tea_err("history save: filename required\n"); return 198; }
        if(access(fn,F_OK)==0 && !opt_present(c->options,"replace")){
            tea_err("history save: file exists (use ,replace)\n"); return 602; }
        FILE *o=fopen(fn,"w");
        if(!o){ tea_err("history save: cannot write %s\n",fn); return 603; }
        for(int i=0;i<ip->nhist;i++) fprintf(o,"%s\n",ip->hist[i]);
        fclose(o);
        printf("(%d lines saved to %s)\n", ip->nhist, fn);
        return 0;
    }
    int n = ip->nhist;                       /* history [N]: last N lines */
    if(sub[0]){ int k=atoi(sub); if(k>0 && k<n) n=k; }
    for(int i=ip->nhist-n; i<ip->nhist; i++)
        printf("%5d  %s\n", i+1, ip->hist[i]);
    return 0;
}

static int do_sysuse(Cmd *c){
    char name[64]="";
    {   /* c->args still carries the ', options' tail — cut at the comma */
        char buf[128]; snprintf(buf,sizeof buf,"%s",c->args);
        buf[strcspn(buf,",")]=0;
        sscanf(buf,"%63s",name);
    }
    if(!name[0] || !strcmp(name,"dir")){
        printf("bundled practice datasets (load with: sysuse NAME):\n");
        for(int i=0;i<SYSDATA_N;i++)
            printf("  %-9s %s\n", SYSDATA[i].name, SYSDATA[i].desc);
        printf("provenance & citations: data/SOURCES.md in the source tree\n");
        return 0;
    }
    const SysDataset *d=NULL;
    for(int i=0;i<SYSDATA_N;i++) if(!strcmp(name,SYSDATA[i].name)){ d=&SYSDATA[i]; break; }
    if(!d){
        if(!strcmp(name,"auto"))
            tea_err("sysuse: no auto in this garage; tea brings its own data (try: sysuse dir)\n");
        else
            tea_err("sysuse: no bundled dataset '%s' (try: sysuse dir)\n", name);
        return 601;
    }
    bool sys_clear = opt_present(c->options,"clear");   /* query unconditionally */
    if(c->f->nvar > 0 && !sys_clear){
        tea_err("sysuse: no; data in memory would be lost (use ',clear' to discard it)\n");
        return 4;
    }
    char tmp[] = "/tmp/tea_sysuse_XXXXXX";
    int fd = mkstemp(tmp);
    if(fd < 0){ tea_err("sysuse: cannot create temp file\n"); return 693; }
    FILE *o = fdopen(fd, "wb");
    if(!o){ close(fd); unlink(tmp); tea_err("sysuse: cannot open temp file\n"); return 693; }
    fwrite(d->csv, 1, d->len, o);
    fclose(o);
    frame_clear(c->f);
    ws_clear_labels(c->ws);     /* the value labels go with the data they belonged to, as for use (v1.6.102) */
    int rc = load_csv_into(c->f, tmp, ',', CSV_DELIM, CSVCASE_LOWER);
    unlink(tmp);
    if(rc==0){        /* braces matter: the loaded-message printed even on failure */
        snprintf(c->f->source,sizeof c->f->source,"%s (sysuse)",d->name);
        /* apply the embedded variable labels ("var\tlabel" lines) */
        if(d->lbl){
            const char *p=(const char*)d->lbl, *end=p+d->lbl_len;
            while(p<end){
                const char *nl=memchr(p,'\n',(size_t)(end-p)); if(!nl)nl=end;
                const char *tab=memchr(p,'\t',(size_t)(nl-p));
                if(tab){
                    char vn[33]; size_t vl=(size_t)(tab-p); if(vl>32)vl=32;
                    memcpy(vn,p,vl); vn[vl]=0;
                    for(int v=0; v<c->f->nvar; v++)
                        if(!strcmp(c->f->vars[v].name,vn)){
                            size_t ll=(size_t)(nl-tab-1); if(ll>80)ll=80;
                            memcpy(c->f->vars[v].vlabel,tab+1,ll);
                            c->f->vars[v].vlabel[ll]=0;
                            break;
                        }
                }
                p = nl<end ? nl+1 : end;
            }
        }
        printf("(%s: %zu obs loaded \u2014 %s)\n", d->name, c->f->nobs, d->desc);
    }
    return rc;
}

static int do_use(Cmd *c){
    /* ---- use ---------------------------------------------------------- *
     *
     * Stata: `use [varlist] [if] [in] using FILENAME [, clear]`
     *
     * Loads a dataset from disk into the current frame.  Extension
     * selects format (.dta via readstat, .tea native).  If no extension,
     * defaults to .dta.
     *
     * `clear` is REQUIRED if data is already in memory (Stata-compat
     * footgun protection).  Without `clear` and with data present,
     * returns rc=4 with no action.
     *
     * Selective load: a leading varlist restricts which columns to read
     * (efficient for wide .dta files); `if` / `in` clauses filter rows.
     *
     * `use foo` reads `foo.dta`; `use "foo.tea"` reads native format.
     *
     * After use, xtset/tsset state is NOT restored (see KNOWN_BUGS).
     * Re-run xtset or tsset before time-series / panel commands.
     * ------------------------------------------------------------------ */
    char fn[1024]=""; const char *s=c->varlist; if(!strncmp(s,"using",5))s+=5; while(*s==' ')s++;
    scan_filename(&s, fn, sizeof fn);
    /* default extension is .dta (Stata-compatible); .tea is opt-in */
    if(!strstr(fn,"."))strcat(fn,".dta");
    bool has_clear = opt_present(c->options,"clear");
    if(c->f->nvar > 0 && !has_clear){
        tea_err("use: no; data in memory would be lost (use ',clear' to discard it)\n");
        return 4;
    }
    frame_clear(c->f);
    /* Stata semantics: `use, clear` resets data AND value labels.
     * Otherwise stale labels from a prior session would leak through. */
    ws_clear_labels(c->ws);
    c->f->data_label[0] = 0;
    c->f->fweight_var[0] = 0;
    const char *load_err = NULL;
    int rc=load_into(c->f,c->ws,fn,&load_err);
    if(rc){
        if(load_err) tea_err("use: %s\n", load_err);
        else         tea_err("use: cannot read %s (rc=%d)\n",fn,rc);
        return rc;
    }
    snprintf(c->f->source,sizeof c->f->source,"%s",fn);
    if(!c->quiet)printf("(%d vars, %zu obs)\n",c->f->nvar,c->f->nobs);
    return 0;
}

/* ---- set obs / clear / frame ------------------------------------------- */
/* ---- status: one-line dataset summary (tea extension, not in Stata) ----
 * Source (tracked via Frame.source), obs, vars, exact in-memory data size,
 * plus sort and panel state when set.  Memory is the logical data: 8 bytes
 * per numeric cell; pointer + strlen+1 per string cell.  Walking the
 * string cells is O(N) but this is an explicit command — fine. */
static void human_bytes(size_t b, char *out, size_t outsz){
    if(b < 1024) snprintf(out,outsz,"%zu B",b);
    else if(b < 1024ULL*1024) snprintf(out,outsz,"%.1f KB",(double)b/1024.0);
    else if(b < 1024ULL*1024*1024) snprintf(out,outsz,"%.1f MB",(double)b/(1024.0*1024));
    else snprintf(out,outsz,"%.1f GB",(double)b/(1024.0*1024*1024));
}
static void comma_zu(size_t v, char *buf){
    char raw[32]; int rl=snprintf(raw,sizeof raw,"%zu",v); int w=0;
    for(int i=0;i<rl;i++){ if(i && (rl-i)%3==0) buf[w++]=','; buf[w++]=raw[i]; }
    buf[w]=0;
}
/* ---- error: abort with a given return code (Stata's `error #`) --------
 * Used in do-file assertions: `if (bad) { ... error 459 }`.  Stata prints
 * the standard message text for the code; tea returns the code and lets
 * the abort line report it — no invented message text. */
static int do_error(Cmd *c){
    char *e; long n = strtol(c->args, &e, 10);
    while(*e==' ')e++;
    if(n < 0 || *e){ tea_err("error: usage is `error #' (a nonnegative return code)\n"); return 198; }
    return (int)n;
}

/* ---- compress: accepted for do-file compatibility ----------------------
 * Stata shrinks storage types (double->byte etc.).  tea stores numerics
 * as double and strings variable-length, so there is nothing to shrink;
 * the command is accepted and reports honestly. */
static int do_compress(Cmd *c){
    if(!c->quiet) printf("(0 bytes saved)\n");
    return 0;
}

static int do_status(Cmd *c){
    if(c->f->nvar==0){ printf("(no data in memory)\n"); return 0; }
    size_t bytes=0;
    for(int j=0;j<c->f->nvar;j++){ Variable*v=&c->f->vars[j];
        if(v->type==VT_NUM) bytes += c->f->nobs*sizeof(double);
        else { bytes += c->f->nobs*sizeof(char*);
            for(size_t r=0;r<c->f->nobs;r++) if(v->str[r]) bytes += strlen(v->str[r])+1; } }
    char nb[32],mb[32]; comma_zu(c->f->nobs,nb); human_bytes(bytes,mb,sizeof mb);
    printf("%s \u2014 %s obs, %d vars, %s",
           c->f->source[0]?c->f->source:"(unnamed)", nb, c->f->nvar, mb);
    int open_paren=0;
    if(c->f->nsort>0){
        printf("  (sorted: "); open_paren=1;
        for(int q=0;q<c->f->nsort;q++) printf("%s%s",q?" ":"",c->f->vars[c->f->sortvars[q]].name);
    }
    if(c->f->ts_panel>=0 || c->f->ts_time>=0){
        printf(open_paren? "; " : "  ("); open_paren=1;
        if(c->f->ts_panel>=0 && c->f->ts_time>=0)
            printf("xtset: %s %s", c->f->vars[c->f->ts_panel].name, c->f->vars[c->f->ts_time].name);
        else if(c->f->ts_panel>=0)
            printf("xtset: %s", c->f->vars[c->f->ts_panel].name);
        else
            printf("tsset: %s", c->f->vars[c->f->ts_time].name);
    }
    if(open_paren) printf(")");
    printf("\n");
    return 0;
}
static int do_clear(Cmd *c){
    frame_clear(c->f);
    ws_clear_labels(c->ws);
    c->f->data_label[0] = 0;
    c->f->fweight_var[0] = 0;
    c->f->source[0] = 0;
    return 0;
}
static int do_setobs(Cmd *c){ long n=strtol(c->args,NULL,10);
    if(n<(long)c->f->nobs){tea_err("set obs: cannot shrink\n");return 198;}
    frame_set_nobs(c->f,(size_t)n); if(!c->quiet)printf("number of observations set to %ld\n",n); return 0; }
/* deep-copy src's data into dst (dst must be empty). */
static void clone_frame(Frame *dst,Frame *src){
    for(int j=0;j<src->nvar;j++){ Variable*s=&src->vars[j];
        Variable*d=var_add(dst,s->name,s->type);
        snprintf(d->format,33,"%s",s->format); snprintf(d->vlabel,81,"%s",s->vlabel); snprintf(d->vallab,33,"%s",s->vallab); }
    frame_set_nobs(dst,src->nobs);
    for(int j=0;j<src->nvar;j++){ Variable*s=&src->vars[j],*d=&dst->vars[j];
        if(s->type==VT_NUM) memcpy(d->num,s->num,src->nobs*sizeof(double));
        else for(size_t i=0;i<src->nobs;i++) str_set(d,i,s->str[i]); }
}
static void frame_unlink_free(Workspace *ws,Frame *f){
    for(Frame**pp=&ws->frames;*pp;pp=&(*pp)->next) if(*pp==f){ *pp=f->next; break; }
    frame_clear(f); free(f->sortvars); free(f);
}

static int do_frame(Cmd *c){
    /* ---- frame -------------------------------------------------------- *
     *
     * Stata: `frame create | change | copy | drop | rename ...`
     *
     * Multiple named datasets can be in memory simultaneously, each in
     * its own frame.  Per-frame state includes: variables/observations,
     * sort state, xtset/tsset declaration.  Only one frame is "current"
     * at a time; commands operate on the current frame.
     *
     * Subcommands:
     *   create NEW            make an empty frame named NEW
     *   change NAME           switch to frame NAME (becomes current)
     *   copy SRC DST [, repl] duplicate SRC into a new frame DST
     *                         (essential before reshape/collapse if
     *                         you want to keep the original)
     *   drop NAME             remove frame NAME (errors if it's current)
     *   rename OLD NEW        rename a frame
     *   dir                   list all frames with their sizes
     *
     * The default frame is named "default" and exists at startup.
     * ------------------------------------------------------------------ */
    char sub[32]="",a2[64]="",a3[64]=""; sscanf(c->args,"%31s %63s %63s",sub,a2,a3);
    if(!strcmp(sub,"create")){
        if(frame_get(c->ws,a2)){ tea_err("frame %s already exists\n",a2); return 110; }
        frame_create(c->ws,a2);
    }
    else if(!strcmp(sub,"copy")){            /* frame copy old new [, replace] */
        Frame*src=frame_get(c->ws,a2); if(!src){ tea_err("frame %s not found\n",a2); return 111; }
        Frame*dst=frame_get(c->ws,a3);
        if(dst){ if(!opt_present(c->options,"replace")){ tea_err("frame %s exists (use , replace)\n",a3); return 110; } frame_clear(dst); }
        else dst=frame_create(c->ws,a3);
        clone_frame(dst,src);
        if(!c->quiet) printf("(%d vars, %zu obs copied to frame %s)\n",dst->nvar,dst->nobs,a3);
    }
    else if(!strcmp(sub,"rename")){          /* frame rename old new */
        Frame*src=frame_get(c->ws,a2); if(!src){ tea_err("frame %s not found\n",a2); return 111; }
        if(frame_get(c->ws,a3)){ tea_err("frame %s already exists\n",a3); return 110; }
        snprintf(src->name,33,"%s",a3);
    }
    else if(!strcmp(sub,"put")){             /* frame put varlist , into(name) */
        char into[33]=""; if(!opt_value(c->options,"into",into,sizeof into)){ tea_err("frame put: into() required\n"); return 198; }
        char into2[33]; sscanf(into,"%32s",into2);
        char vl[1024]; const char *cm=strchr(c->args,',');
        const char *vs=c->args+strlen("put"); while(*vs==' ')vs++;
        snprintf(vl,sizeof vl,"%.*s",(int)(cm?cm-vs:(long)strlen(vs)),vs);
        int *vv=NULL,nv=varlist_expand(c->f,vl,&vv);
        if(nv<1){ tea_err("frame put: variables not found\n"); free(vv); return 111; }
        if(frame_get(c->ws,into2)){ tea_err("frame %s exists\n",into2); free(vv); return 110; }
        Frame*dst=frame_create(c->ws,into2);
        for(int k=0;k<nv;k++){ Variable*s=&c->f->vars[vv[k]]; Variable*d=var_add(dst,s->name,s->type);
            snprintf(d->format,33,"%s",s->format); snprintf(d->vlabel,81,"%s",s->vlabel); snprintf(d->vallab,33,"%s",s->vallab); }
        frame_set_nobs(dst,c->f->nobs);
        for(int k=0;k<nv;k++){ Variable*s=&c->f->vars[vv[k]],*d=&dst->vars[k];
            if(s->type==VT_NUM) memcpy(d->num,s->num,c->f->nobs*sizeof(double));
            else for(size_t i=0;i<c->f->nobs;i++) str_set(d,i,s->str[i]); }
        free(vv);
        if(!c->quiet) printf("(%d vars, %zu obs put into frame %s)\n",dst->nvar,dst->nobs,into2);
    }
    else if(!strcmp(sub,"change")||!strcmp(sub,"")){
        const char *target = a2[0]?a2:sub;
        Frame*f=frame_get(c->ws,target);
        if(a2[0]){ if(f) c->ws->cur=f; else { tea_err("frame %s not found\n",a2); return 111; } }
    }
    else if(!strcmp(sub,"drop")){
        Frame*f=frame_get(c->ws,a2);
        if(!f){ tea_err("frame %s not found\n",a2); return 111; }
        if(f==c->ws->cur){ tea_err("cannot drop the current frame\n"); return 198; }
        frame_unlink_free(c->ws,f);
    }
    else if(!strcmp(sub,"dir")||!strcmp(sub,"list")){
        for(Frame*f=c->ws->frames;f;f=f->next)
            printf("  %-16s %d vars, %zu obs%s\n",f->name,f->nvar,f->nobs,f==c->ws->cur?"  *":"");
    }
    else { tea_err("frame: unknown subcommand %s\n",sub); return 198; }
    return 0;
}

/* ---- dispatch table ---------------------------------------------------- */
/* ---- help / version / pwd / cd / log / exit ---------------------------- */

typedef struct { const char *name; int (*fn)(Cmd*); int needs_data; const char *help;
                 int rawopts;   /* 1: handler parses options itself; skip
                                   the unknown-option check (graph family
                                   forwards, outreg2 custom-parses) */ } Disp;
extern Disp TABLE[];

/* -1: decide from environment (native isatty; wasm off).
 * The browser page sets 1 via tea_web_set_style once xterm.js is up. */
int g_tea_style = -1;

static int do_help(Cmd *c){
    extern Disp TABLE[];
    /* native statements (handled in run_line, not dispatch) — listed here
     * so 'help X' still works.  Matched against `what` below. */
    static const struct { const char *name; const char *help; } NATIVE[] = {
        {"assert",  "assert exp [if]                              fail with rc=9 if exp is false anywhere"},
        {"shell",   "shell cmd      |  ! cmd                       run a shell command"},
        {"!",       "! cmd          |  shell cmd                   run a shell command"},
        {"#delimit","#delimit ;  |  #delimit cr                   switch statement terminator (; or newline)"},
        {"display", "display \"str\" exp \"str\" ...                   print mixed strings and expressions"},
        {"di",      "di \"str\" exp ...                              short for display"},
        {"local",   "local name = exp  |  local name text          set a local macro `name'"},
        {"global",  "global name = exp |  global name text         set a global macro $name"},
        {"foreach", "foreach x in|of varlist LIST { ... }          loop over a list"},
        {"forvalues","forvalues i = a/b { ... }  |  a(step)b       loop over a numeric range"},
        {"if",      "if (cond) { ... } [else { ... }]              conditional"},
        {"capture", "capture CMD                                   swallow error, expose rc"},
        {"quietly", "quietly CMD  |  qui CMD                       suppress output of one command"},
        {NULL,NULL}
    };
    /* SGR styling for headings: bold only (SGR 1/0 — the VT100-vintage
     * subset that renders identically everywhere).  Native: only when
     * stdout is a real terminal, TERM is not dumb, and NO_COLOR is
     * unset (no-color.org), so pipes, logs, and test goldens stay
     * byte-clean.  WASM: emscripten reports stdout as a tty even under
     * the node test harness, so the default there is OFF and the
     * browser page — the one layer that knows xterm.js is attached —
     * flips it on through tea_web_set_style(). */
    extern int g_tea_style;   /* -1 = decide from environment */
    int sty;
    if(g_tea_style >= 0) sty = g_tea_style;
    else {
#ifdef __EMSCRIPTEN__
        sty = 0;
#else
        const char *tm = getenv("TERM");
        sty = isatty(1) && (!tm || strcmp(tm,"dumb")) && !getenv("NO_COLOR");
#endif
    }
    /* SGR 4 (underline) — same ECMA-48/VT100 vintage as bold, same
     * rendering path in xterm.js; chosen over bold per Mico's call.
     * Only stragglers are the bare Linux fbcon (may render underline
     * as a color shift) and pre-1809 conhost, neither in the release
     * matrix. */
    const char *B = sty ? "\x1b[4m" : "";
    const char *E = sty ? "\x1b[0m" : "";
    /* thematic organization: every with-help command lives in exactly
     * one category; anything left over prints loudly under
     * "uncategorized" so the grid cannot silently rot as commands are
     * added (and test 77 asserts the leftover set is empty). */
    static const struct { const char *key, *title, *names; } CATS[] = {
        {"data",       "Data in & out",
         "use save sysuse import export input clear preserve restore frame compress"},
        {"create",     "Create & modify variables",
         "generate replace egen drop keep rename order aorder recode encode "
         "decode destring tostring split xtile label format ipolate"},
        {"explore",    "Explore & summarize",
         "describe ds list summarize tabstat tabulate tab1 table levelsof codebook count correlate "
#ifndef TEA_DECAF
         "corr pwcorr ttest isid duplicates"},
#else
         "corr pwcorr isid duplicates"},
#endif
        {"reshape",    "Sort, reshape & combine",
         "sort gsort reshape merge joinby cross append stack xpose expand fillin tsfill tsappend collapse"},
        {"graphics",   "Graphics",
         "twoway graph scatter line tsline histogram kdensity twoway__histogram_gen"},
#ifndef TEA_DECAF
        {"estimation", "Regression & ML estimators",
         "regress ivregress logit probit poisson areg"},
        {"panel",      "Panel data",
         "xtset xtdescribe xtsum xtreg xtivreg xtabond hausman"},
        {"timeseries", "Time series",
         "tsset arima newey dfuller pperron tsfilter var vargranger irf "
         "lpirf vecrank"},
        {"statespace", "State-space models",
         "ucm sspace dfactor constraint"},
        {"postest",    "Post-estimation",
         "predict margins test testparm lincom estat estimates est estout eststo estpost estadd esttab outreg2"},
#else
        {"declare",    "Panel & time declarations",
         "xtset xtdescribe xtsum tsset"},
#endif
        {"files",      "Session, files & programming",
         "help pwd cd mkdir dir ls rmdir erase copy do args log history version "
         "exit which ssc net file type confirm tempfile tempname tempvar matrix error status"},
        {NULL,NULL,NULL}
    };
    /* does a space-separated names string contain nm? */
    #define CAT_HAS(str,nm) ({ int hit=0; const char *p=(str); size_t L=strlen(nm); \
        while((p=strstr(p,(nm)))){ \
            if((p==(str)||p[-1]==' ') && (p[L]==0||p[L]==' ')){ hit=1; break; } p++; } hit; })
    char what[64]=""; sscanf(c->args,"%63s",what);
    if(!strcmp(what,"_list")){
        /* machine-readable: one with-help command per line (consumed by
         * tools/gen_cmdref.sh so the manual reference cannot drift) */
        for(Disp *d=TABLE;d->name;d++){
            if(!d->help) continue;
            int dup=0;
            for(Disp *e=TABLE;e<d;e++) if(!strcmp(e->name,d->name)){ dup=1; break; }
            if(!dup) printf("%s\n",d->name);
        }
        return 0;
    }
    if(!strcmp(what,"_names")){
        /* machine-readable: EVERY dispatch name, aliases included —
         * the tier-aware test harness asks the binary what it can run
         * (help _list stays documented-commands-only for gen_cmdref) */
        for(Disp *d=TABLE;d->name;d++) printf("%s\n",d->name);
        return 0;
    }
    if(!strcmp(what,"_check")){
        int stray=0;
        for(Disp *d=TABLE;d->name;d++){
            if(!d->help) continue;
            int found=0;
            for(int t=0;CATS[t].key;t++) if(CAT_HAS(CATS[t].names,d->name)){ found=1; break; }
            if(!found){ printf("uncategorized: %s\n",d->name); stray++; }
        }
        if(!stray) printf("ok: all commands categorized\n");
        return stray? 9 : 0;
    }
    if(!what[0]){
        printf("\n%s%s %s \u2014 %s%s\n",B,TEA_PRODUCT,TEA_VERSION,TEA_TAGLINE,E);
        printf("Commands by theme.  'help TOPIC' lists one theme with descriptions\n");
        printf("(e.g. help timeseries); 'help CMD' shows one command's syntax.\n");
        for(int t=0;CATS[t].key;t++){
            printf("\n%s%s%s   (help %s)\n",B,CATS[t].title,E,CATS[t].key);
            char buf[512]; snprintf(buf,sizeof buf,"%s",CATS[t].names);
            int col=0;
            for(char *tok=strtok(buf," ");tok;tok=strtok(NULL," ")){
                printf("  %-12s",tok);
                if(++col==5){ putchar('\n'); col=0; }
            }
            if(col) putchar('\n');
        }
        /* loud drift guard: with-help commands missing from every theme */
        int strayhdr=0;
        for(Disp *d=TABLE;d->name;d++){
            if(!d->help) continue;
            int found=0;
            for(int t=0;CATS[t].key;t++) if(CAT_HAS(CATS[t].names,d->name)){ found=1; break; }
            if(!found){
                if(!strayhdr){ printf("\nUncategorized (fix HELP CATS):\n"); strayhdr=1; }
                printf("  %-12s\n",d->name);
            }
        }
        printf("\n%sNative statements:%s assert shell ! #delimit display local global\n",B,E);
        printf("                   foreach forvalues while if capture quietly\n");
        printf("%sQualifiers usable on most commands:%s\n",B,E);
        printf("  [by[sort] g (s):]  if exp   in range   [weight=exp]   , options\n");
        return 0;
    }
    for(int t=0;CATS[t].key;t++) if(!strcmp(what,CATS[t].key)){
        printf("\n%s%s%s\n",B,CATS[t].title,E);
        char buf[512]; snprintf(buf,sizeof buf,"%s",CATS[t].names);
        for(char *tok=strtok(buf," ");tok;tok=strtok(NULL," ")){
            const char *h=NULL;
            for(Disp *d=TABLE;d->name;d++)
                if(!strcmp(d->name,tok) && d->help){ h=d->help; break; }
            if(!h) continue;
            const char *nl=strchr(h,'\n');
            printf("  %.*s\n",nl?(int)(nl-h):(int)strlen(h),h);
        }
        printf("\n'help CMD' shows a command's full syntax line(s).\n");
        return 0;
    }
    for(int i=0;NATIVE[i].name;i++) if(!strcmp(NATIVE[i].name,what)){
        printf("\n  %s\n\n",NATIVE[i].help); return 0; }
    for(Disp *d=TABLE;d->name;d++) if(!strcmp(d->name,what)){
        if(d->help) printf("\n  %s\n\n",d->help);
        else for(Disp *p=TABLE;p->name;p++) if(p->fn==d->fn && p->help){ printf("\n  %s\n  (alias for '%s')\n\n",p->help,p->name); break; }
        return 0;
    }
    if(!strcmp(what,"tea")){
        /* not a command, so still rc 111, but worth an answer */
        printf("\n  tea: brewing notes\n"
               "    leaves   2 g per 100 ml\n"
               "    water    95 C (80 C for green)\n"
               "    steep    3 minutes; the regression will keep\n"
               "  For the program rather than the drink: help\n\n");
        return 111;
    }
    tea_err("help: unknown command '%s'\n",what); return 111;
}

static int do_version(Cmd *c){
    /* Stata do-files start with `version 16` etc.: accept silently */
    char a[32]=""; sscanf(c->args,"%31s",a);
    if(a[0] && (isdigit((unsigned char)a[0]))) return 0;
    printf("%s %s \u2014 %s\n",TEA_PRODUCT,TEA_VERSION,TEA_TAGLINE);
#ifdef TEA_DECAF
    printf("This is the decaf build: estimation commands are not included.\n");
    printf("Data prepared here saves to .dta for estimation in any full package.\n");
#endif
    /* no __DATE__/__TIME__: a compile timestamp makes builds
     * non-reproducible byte-for-byte — the version string carries the
     * release identity */
    printf("Copyright (C) 2026 Mico Mrkaic.  License GPLv3+: GNU GPL v3 or later.\n");
    printf("This is free software: you are free to change and redistribute it.\n");
    printf("There is NO WARRANTY, to the extent permitted by law.\n");
    printf("\n");
    printf("tea is an independent project.  It is not affiliated with, endorsed by,\n");
    printf("or sponsored by StataCorp LLC.  Stata is a trademark of StataCorp LLC.\n");
    return 0;
}

static int do_pwd(Cmd *c){ (void)c;
    char buf[4096];
    if(getcwd(buf,sizeof buf)) printf("%s\n",buf);
    else { perror("pwd"); return 1; }
    return 0;
}

static int do_cd(Cmd *c){
    char dir[1024]=""; const char *s=c->args; scan_filename(&s, dir, sizeof dir);
    if(!dir[0]){ const char *h=getenv("HOME"); if(h) snprintf(dir,sizeof dir,"%s",h); else return 0; }
    if(chdir(dir)){ perror("cd"); return 1; }
    if(!c->quiet){ char buf[4096]; if(getcwd(buf,sizeof buf)) printf("%s\n",buf); }
    return 0;
}

/* mkdir DIR [, recursive] — create a directory.  With 'recursive', creates
 * intermediate parents (equivalent to 'mkdir -p'). */
/* dir [pattern] — list files in current directory.  Stata's syntax. */
static int dir_name_cmp(const void *a, const void *b){
    return strcmp(*(char *const*)a, *(char *const*)b);
}
static int do_dir(Cmd *c){
    char pat[1024]=""; const char *s=c->varlist; scan_filename(&s, pat, sizeof pat);
    DIR *d = opendir(".");
    if(!d){ perror("dir"); return 601; }
    /* collect, then SORT: readdir order is filesystem-dependent (ext4
     * hash order vs others), which broke the golden the first time the
     * suite ran on a second filesystem.  Deterministic output is the
     * whole point of this test suite. */
    char **names=NULL; long count=0, cap=0;
    struct dirent *e;
    while((e = readdir(d))){
        if(e->d_name[0]=='.') continue;       /* skip hidden + . / .. */
        if(pat[0] && fnmatch(pat, e->d_name, 0) != 0) continue;
        if(count==cap){ cap = cap? cap*2 : 16;
            char **nn = realloc(names, (size_t)cap*sizeof(char*));
            if(!nn){ free(names); closedir(d); return 693; }
            names = nn; }
        names[count++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)count, sizeof(char*), dir_name_cmp);
    for(long i=0;i<count;i++){
        struct stat st;
        if(stat(names[i], &st) == 0){
            char kind = S_ISDIR(st.st_mode) ? 'd' : '-';
            printf("  %c  %10lld  %s\n", kind, (long long)st.st_size, names[i]);
        } else {
            printf("  ?  %10s  %s\n", "?", names[i]);
        }
        free(names[i]);
    }
    free(names);
    if(!count && pat[0]) printf("  (no files matching %s)\n", pat);
    return 0;
}

static int do_mkdir(Cmd *c){
    char dir[1024]=""; const char *s=c->varlist; scan_filename(&s, dir, sizeof dir);
    if(!dir[0]){ tea_err("mkdir: directory name required\n"); return 198; }
    bool recursive = opt_present(c->options,"recursive") || opt_present(c->options,"p");
    if(recursive && c->ip->strict_stata){
        tea_err("mkdir: 'recursive' is a tea extension (Stata's mkdir creates only one level).\n"
                "       Rerun with --tea-extensions to enable, or call mkdir once per level.\n");
        return 198;
    }
    if(!recursive){
        if(mkdir(dir, 0755) && errno != EEXIST){ perror("mkdir"); return 693; }
    } else {
        char tmp[1024]; snprintf(tmp,sizeof tmp,"%s",dir);
        size_t L = strlen(tmp);
        if(L && tmp[L-1]=='/') tmp[--L] = 0;
        for(size_t i=1;i<L;i++){
            if(tmp[i]=='/'){ tmp[i]=0;
                if(mkdir(tmp, 0755) && errno != EEXIST){ perror("mkdir"); return 693; }
                tmp[i]='/'; }
        }
        if(mkdir(tmp, 0755) && errno != EEXIST){ perror("mkdir"); return 693; }
    }
    return 0;
}

/* rmdir DIR — remove an empty directory. */
static int do_rmdir(Cmd *c){
    char dir[1024]=""; const char *s=c->varlist; scan_filename(&s, dir, sizeof dir);
    if(!dir[0]){ tea_err("rmdir: directory required\n"); return 198; }
    if(rmdir(dir)){ perror("rmdir"); return 693; }
    return 0;
}

/* erase FILE  (alias: rm) — delete a file. */
static int do_erase(Cmd *c){
    char fn[1024]=""; const char *s=c->varlist; scan_filename(&s, fn, sizeof fn);
    if(!fn[0]){ tea_err("erase: filename required\n"); return 198; }
    if(unlink(fn)){ perror("erase"); return 602; }
    return 0;
}

/* copy SRC DST [, replace] — copy a file. */
static int do_copy(Cmd *c){
    char src[1024]="", dst[1024]="";
    const char *s = c->varlist;
    scan_filename(&s, src, sizeof src);
    scan_filename(&s, dst, sizeof dst);
    if(!src[0] || !dst[0]){ tea_err("copy: source and destination required\n"); return 198; }
    bool replace = opt_present(c->options,"replace");
    FILE *fi = fopen(src,"rb"); if(!fi){ perror("copy: source"); return 601; }
    if(!replace){ FILE *t = fopen(dst,"rb"); if(t){ fclose(t); fclose(fi);
        tea_err("copy: destination exists (use ,replace)\n"); return 602; } }
    FILE *fo = fopen(dst,"wb"); if(!fo){ perror("copy: destination"); fclose(fi); return 603; }
    char buf[65536]; size_t n;
    while((n = fread(buf,1,sizeof buf,fi)) > 0){
        if(fwrite(buf,1,n,fo) != n){ perror("copy: write"); fclose(fi); fclose(fo); return 603; }
    }
    fclose(fi); fclose(fo);
    return 0;
}

/* do FILENAME [args] — source another do-file from inside a session. */
/* ---- preserve / restore -------------------------------------------------
 * Stata semantics: `preserve` snapshots the data in memory; `restore`
 * brings the snapshot back.  One level deep (preserve while preserved is
 * an error, as in Stata).  The snapshot lives on disk as a native .tea
 * tempfile, so 25M-row frames don't double peak memory.
 *   restore            reload snapshot, discard it
 *   restore, preserve  reload snapshot, KEEP it for another restore
 *   restore, not       discard snapshot without reloading
 * A preserve issued inside a do-file that is still pending when the
 * do-file concludes (normally or via abort) is restored automatically —
 * see do_dofile. */
/* What a snapshot file does not carry: how the data were sorted and the
 * tsset/xtset declaration.  The snapshot holds the same variables in the
 * same order, so the indices are still good when it comes back.  (Before
 * v1.6.65 a restore handed back unsorted, un-xtset data.) */
static struct { int *sortvars; int nsort; int ts_panel, ts_time, ts_delta; char ts_fmt[33]; } g_psnap;

static int do_preserve(Cmd *c){
    if(c->ws->preserve_path){
        tea_err("preserve: data already preserved (restore or `restore, not` first)\n");
        return 621;
    }
    char path[] = "/tmp/tea_preserve_XXXXXX";
    int fd = mkstemp(path);
    if(fd < 0){ tea_err("preserve: cannot create snapshot file\n"); return 603; }
    close(fd);
    g_pst_ws = c->ws;
    int rc = pst_write(c->f, path);
    if(rc){ unlink(path); tea_err("preserve: cannot write snapshot\n"); return rc; }
    c->ws->preserve_path = strdup(path);
    tempfile_register(path);   /* atexit safety net: never litter /tmp with
                                  snapshots, even on paths that skip restore */
    free(g_psnap.sortvars); g_psnap.sortvars = NULL;
    g_psnap.nsort = c->f->nsort;
    if(c->f->nsort > 0){
        g_psnap.sortvars = malloc((size_t)c->f->nsort * sizeof(int));
        memcpy(g_psnap.sortvars, c->f->sortvars, (size_t)c->f->nsort * sizeof(int));
    }
    g_psnap.ts_panel = c->f->ts_panel; g_psnap.ts_time = c->f->ts_time;
    g_psnap.ts_delta = c->f->ts_delta;
    snprintf(g_psnap.ts_fmt, sizeof g_psnap.ts_fmt, "%s", c->f->ts_fmt);
    return 0;
}
/* reload the snapshot into frame f.  keep_snapshot: leave the file and
 * state in place (restore, preserve).  Returns 0 or an error rc. */
static int preserve_reload(Workspace *ws, Frame *f, int keep_snapshot){
    frame_clear(f);
    g_pst_ws = ws;
    int rc = load_pst_into(f, ws->preserve_path);
    if(rc){ tea_err("restore: snapshot unreadable (rc=%d) — data NOT restored\n", rc); return rc; }
    { int okk = g_psnap.ts_panel < f->nvar && g_psnap.ts_time < f->nvar;
      for(int k = 0; k < g_psnap.nsort; k++) if(g_psnap.sortvars[k] >= f->nvar) okk = 0;
      if(okk){
          free(f->sortvars); f->sortvars = NULL; f->nsort = g_psnap.nsort;
          if(g_psnap.nsort > 0){
              f->sortvars = malloc((size_t)g_psnap.nsort * sizeof(int));
              memcpy(f->sortvars, g_psnap.sortvars, (size_t)g_psnap.nsort * sizeof(int));
          }
          frame_ts_declare(f, g_psnap.ts_panel, g_psnap.ts_time);
          f->ts_delta = g_psnap.ts_delta;
          snprintf(f->ts_fmt, sizeof f->ts_fmt, "%s", g_psnap.ts_fmt);
      } }
    if(!keep_snapshot){
        unlink(ws->preserve_path);
        free(ws->preserve_path); ws->preserve_path=NULL;
    }
    return 0;
}
/* auto-restore a pending preserve — shared by do_dofile (a preserve issued
 * inside a do-file, still pending at its conclusion) and main.c (the same
 * rule for a do-file run from the command line: `tea script.do`). */
int tea_preserve_autorestore(Workspace *ws){
    if(!ws || !ws->preserve_path) return 0;
    int rc = preserve_reload(ws, ws->cur, 0);
    if(rc==0) printf("(preserved data restored at end of do-file)\n");
    return rc;
}
static int do_restore(Cmd *c){
    if(!c->ws->preserve_path){
        tea_err("restore: nothing preserved\n");
        return 622;
    }
    if(opt_present(c->options,"not")){
        unlink(c->ws->preserve_path);
        free(c->ws->preserve_path); c->ws->preserve_path=NULL;
        return 0;
    }
    return preserve_reload(c->ws, c->f, opt_present(c->options,"preserve"));
}

extern int g_exit_requested;        /* defined in interp.c */
extern int g_exit_code;
extern int g_exit_all;
extern int g_do_depth;
static void tempvars_drop(Frame *f, int depth);
/* args NAME1 NAME2 ...: the arguments of the do-file, `1' `2' ..., under
 * names of their own.  A name with no argument is an empty macro. */
static int do_args(Cmd *c){
    const char *p = c->args;
    int k = 0;
    for(;;){
        while(*p == ' ' || *p == '\t') p++;
        if(!*p) break;
        char nm[64]; size_t w = 0;
        while(*p && *p != ' ' && *p != '\t' && w < sizeof nm - 1) nm[w++] = *p++;
        nm[w] = 0;
        if(!(isalpha((unsigned char)nm[0]) || nm[0] == '_') || strlen(nm) > 31){
            tea_err("args: %s: invalid name\n", nm); return 198; }
        for(const char *q = nm; *q; q++) if(!(isalnum((unsigned char)*q) || *q == '_')){
            tea_err("args: %s: invalid name\n", nm); return 198; }
        char num[16]; snprintf(num, sizeof num, "%d", ++k);
        const char *v = mac_get(c->ip->locals, num);
        char *copy = strdup(v ? v : "");
        mac_set(&c->ip->locals, nm, copy);
        free(copy);
    }
    return 0;
}
/* do FILE [arguments]: the do-file has locals of its own, as in Stata:
 * it does not see those of whoever ran it, and leaves none behind.  Its
 * arguments are `1', `2', ... and `0' is all of them as typed; an
 * argument in double quotes, or in compound quotes, is one argument,
 * given without them.  (Until v1.6.104 arguments were not read, and
 * the locals of a do-file were those of its caller.) */
static int do_dofile(Cmd *c){
    char fn[1024]=""; const char *s=c->args; scan_filename(&s, fn, sizeof fn);
    if(!fn[0]){ tea_err("do: filename required\n"); return 198; }
    FILE *fp = fopen(fn,"r");
    if(!fp && !strchr(fn, '.')){                 /* do NAME is do NAME.do */
        char fn2[1040]; snprintf(fn2, sizeof fn2, "%s.do", fn);
        fp = fopen(fn2, "r");
    }
    if(!fp){ tea_err("do: cannot open %s\n",fn); return 601; }
    MacroKV *saved_locals = c->ip->locals;
    c->ip->locals = NULL;
    {
        mac_set(&c->ip->locals, "0", s);
        int k = 0;
        const char *p = s;
        char *tok = malloc(strlen(s) + 1);
        for(;;){
            while(*p == ' ' || *p == '\t') p++;
            if(!*p) break;
            size_t w = 0;
            if(p[0] == '`' && p[1] == '"'){
                p += 2;
                int d = 1;
                while(*p){
                    if(p[0] == '`' && p[1] == '"'){ d++; tok[w++] = *p++; tok[w++] = *p++; continue; }
                    if(p[0] == '"' && p[1] == '\''){ if(--d == 0){ p += 2; break; } tok[w++] = *p++; tok[w++] = *p++; continue; }
                    tok[w++] = *p++;
                }
            } else if(*p == '"'){
                p++;
                while(*p && *p != '"') tok[w++] = *p++;
                if(*p == '"') p++;
            } else {
                while(*p && *p != ' ' && *p != '\t') tok[w++] = *p++;
            }
            tok[w] = 0;
            char num[16]; snprintf(num, sizeof num, "%d", ++k);
            mac_set(&c->ip->locals, num, tok);
        }
        free(tok);
    }
    extern int g_current_line;
    int saved = g_current_line; g_current_line = 0;
    bool had_preserve = (c->ws->preserve_path != NULL);
    /* a do-file counts its own loops: an exit in one of its loops ends
     * that nest, not a loop of the do-file that ran it */
    extern int g_loop_depth;
    int saved_depth = g_loop_depth;
    g_loop_depth = 0;
    g_do_depth++;
    int rc = run_stream(c->ip, fp, false);
    mac_clear(&c->ip->locals);
    c->ip->locals = saved_locals;
    tempvars_drop(c->ws->cur, g_do_depth);   /* the do-file's tempvars go with it */
    g_do_depth--;
    g_loop_depth = saved_depth;
    g_current_line = saved;
    fclose(fp);
    /* `exit' in a do-file ends that do-file, and whoever ran it goes on:
     * the prompt, the GUI, or the do-file that called it.  `exit #' with
     * a code other than 0 ends it with that return code.  `exit, STATA'
     * is the one that leaves tea.  (Until v1.6.85 any exit, at any
     * depth, ended the whole session; in the GUI and the browser, which
     * do not end, it left every later `do' running nothing.) */
    if(g_exit_requested && !g_exit_all){
        g_exit_requested = 0;
        if(g_exit_code && !rc) rc = g_exit_code;
        g_exit_code = 0;
    }
    /* Stata: a preserve issued inside this do-file that is still pending
     * when it concludes — normally or via abort — is restored now. */
    if(!had_preserve && c->ws->preserve_path) tea_preserve_autorestore(c->ws);
    return rc;
}

#ifndef TEA_DECAF
#include "estimates.h"
#include "matrix.h"
/* estat ic: Akaike's and Schwarz's criteria of the last estimates, from
 * their log likelihood, the number of parameters estimated, e(rank),
 * and the number of observations:
 *     AIC = -2 ll + 2 k        BIC = -2 ll + k ln N
 * Left in r(): the matrix r(S), 1 by 6 (N, ll0, ll, df, AIC, BIC), as
 * in Stata, and beside it the scalars r(N), r(ll), r(df), r(aic),
 * r(bic), and r(ll0) when the estimates have a log likelihood of the
 * model without regressors.  The other subcommands of estat are not
 * there. */
int estat_more(Cmd *c, const char *sub);
int do_table(Cmd *c);
static int do_estat(Cmd *c){
    char sub[32] = ""; sscanf(c->args, "%31s", sub);
    { char *cm = strchr(sub, ','); if(cm) *cm = 0; }
    if(strcmp(sub, "ic")) return estat_more(c, sub);        /* src/estat.c (v1.6.113) */
    Estimates *e = c->ws->last_est;
    if(!e){ tea_err("estat ic: no estimates available\n"); return 301; }
    const char *sll = mac_get(c->ip->rret, "e(ll)");
    const char *srk = mac_get(c->ip->rret, "e(rank)");
    const char *sn  = mac_get(c->ip->rret, "e(N)");
    const char *sl0 = mac_get(c->ip->rret, "e(ll_0)");
    if(!sll || !sll[0] || !strcmp(sll, ".")){
        tea_err("estat ic: the last estimates (%s) leave no log likelihood in e(ll)\n", e->cmd); return 321; }
    if(!srk || !srk[0] || !strcmp(srk, ".")){
        tea_err("estat ic: the last estimates (%s) do not say how many parameters were estimated, e(rank)\n", e->cmd); return 321; }
    double ll = atof(sll), k = atof(srk), n = sn && sn[0] ? atof(sn) : (double)e->N;
    double aic = -2.0*ll + 2.0*k, bic = -2.0*ll + k*log(n);
    int has0 = sl0 && sl0[0] && strcmp(sl0, ".");
    if(!c->quiet){
        printf("\nInformation criteria (%s)\n", e->cmd);
        printf("-----------------------------------------------------------------------------\n");
        printf("           N   ll(null)  ll(model)      df         AIC         BIC\n");
        printf("-----------------------------------------------------------------------------\n");
        char l0[24]; if(has0) snprintf(l0, sizeof l0, "%10.9g", atof(sl0)); else snprintf(l0, sizeof l0, "%10s", ".");
        printf("  %10.0f %s %10.9g %7.0f  %10.9g  %10.9g\n", n, l0, ll, k, aic, bic);
        printf("-----------------------------------------------------------------------------\n");
        printf("N is the number of observations used; BIC = -2 ll + df ln(N).\n");
    }
    char bb[40];
    snprintf(bb, sizeof bb, "%.17g", n);   mac_set(&c->ip->rret, "r(N)", bb);
    snprintf(bb, sizeof bb, "%.17g", ll);  mac_set(&c->ip->rret, "r(ll)", bb);
    snprintf(bb, sizeof bb, "%.17g", k);   mac_set(&c->ip->rret, "r(df)", bb);
    snprintf(bb, sizeof bb, "%.17g", aic); mac_set(&c->ip->rret, "r(aic)", bb);
    snprintf(bb, sizeof bb, "%.17g", bic); mac_set(&c->ip->rret, "r(bic)", bb);
    if(has0) mac_set(&c->ip->rret, "r(ll0)", sl0);
    {   /* r(S), as Stata leaves it: N, ll0, ll, df, AIC, BIC */
        double sv[6] = { n, has0 ? atof(sl0) : SV_MISS, ll, k, aic, bic };
        char rn[1][33] = { "." };
        char cn[6][33] = { "N", "ll0", "ll", "df", "AIC", "BIC" };
        tea_mat_set("r(S)", 1, 6, sv, (const char (*)[33])rn, (const char (*)[33])cn);
    }
    return 0;
}
#endif

static int do_log(Cmd *c){
    char sub[16]="",fn[1024]=""; sscanf(c->args,"%15s %1023[^,\n ]",sub,fn);
    if(!strcmp(sub,"close")){
        if(!g_logfp){ if(!c->quiet) printf("(no log open)\n"); return 0; }
        fclose(g_logfp); g_logfp=NULL;
        if(!c->quiet) printf("(log closed)\n");
        return 0;
    }
    if(!strcmp(sub,"using")){
        if(!fn[0]){ tea_err("log: filename required\n"); return 198; }
        if(g_logfp){ tea_err("log: a log is already open (log close first)\n"); return 604; }
        const char *mode = opt_present(c->options,"append")? "a" : "w";
        g_logfp = fopen(fn,mode);
        if(!g_logfp){ perror("log"); return 603; }
        if(!c->quiet) printf("(log to %s, mode=%s)\n",fn,mode);
        return 0;
    }
    tea_err("log: use 'log using FILE' or 'log close'\n"); return 198;
}

/* exit: signal main() to leave the loop.  We do this via a flag on the
 * workspace pointer hack — set ws->cur=NULL?  cleaner: use a static flag
 * checked by run_stream after each command. */
static int do_exit(Cmd *c){
    if(opt_present(c->options,"clear")) frame_clear(c->f);
    g_exit_requested = 1;
    g_exit_all = opt_present(c->options,"STATA") || opt_present(c->options,"stata");
    char code[16]=""; sscanf(c->args,"%15s",code);
    g_exit_code = code[0]&&isdigit((unsigned char)code[0])? atoi(code) : 0;
    return 0;
}

static int wrap_gen(Cmd*c){return do_genrep(c,0);}
static int wrap_rep(Cmd*c){return do_genrep(c,1);}
static int wrap_drop(Cmd*c){return do_dropkeep(c,0);}
static int wrap_keep(Cmd*c){return do_dropkeep(c,1);}
static int wrap_ts(Cmd*c){return do_tsset(c,0);}
static int wrap_xt(Cmd*c){return do_tsset(c,1);} 


/* ---- completion oracle (web front-end) ---------------------------------
 * Newline-joined candidates for the word ending at `point` in `line`:
 * first word -> command names; after `sysuse`/`help` -> dataset/command
 * names; otherwise -> variable names of the current frame.  Returns the
 * number of candidates written.  Native builds use GNU readline instead;
 * this exists so the browser terminal completes like the real REPL. */
int tea_complete(Frame *f, const char *line, int point, char *out, size_t outsz)
{
    if(point < 0 || point > (int)strlen(line)) point = (int)strlen(line);
    int ws = point;                       /* start of the word being completed */
    while(ws > 0 && line[ws-1] != ' ' && line[ws-1] != ',' && line[ws-1] != '(')
        ws--;
    const char *word = line + ws;
    int wlen = point - ws;

    /* which context? first token decides */
    char first[64] = ""; sscanf(line, "%63s", first);
    int first_word = 1;
    for(int i = 0; i < ws; i++) if(line[i] != ' ') { first_word = 0; break; }

    size_t o = 0; int n = 0;
    #define EMIT(s) do{ size_t L=strlen(s); if(o+L+2<outsz){ memcpy(out+o,(s),L); out[o+L]='\n'; o+=L+1; n++; } }while(0)

    if(first_word){
        extern Disp TABLE[];
        for(int i = 0; TABLE[i].name; i++)
            if(!strncmp(TABLE[i].name, word, wlen)) EMIT(TABLE[i].name);
    } else if(!strcmp(first, "sysuse")){
        for(int i = 0; i < SYSDATA_N; i++)
            if(!strncmp(SYSDATA[i].name, word, wlen)) EMIT(SYSDATA[i].name);
        if(!strncmp("dir", word, wlen)) EMIT("dir");
    } else if(!strcmp(first, "help")){
        extern Disp TABLE[];
        for(int i = 0; TABLE[i].name; i++)
            if(!strncmp(TABLE[i].name, word, wlen)) EMIT(TABLE[i].name);
    } else if(f){
        for(int i = 0; i < f->nvar; i++)
            if(!strncmp(f->vars[i].name, word, wlen)) EMIT(f->vars[i].name);
    }
    #undef EMIT
    if(o < outsz) out[o] = 0;
    return n;
}

/* command-name oracle for the native readline completer.  interp.c used
 * to redeclare TABLE with its own shadow struct ("DispCompat"); when
 * Disp grew the rawopts field the shadow's stride went stale and every
 * command-position TAB walked the table misaligned — dereferencing an
 * int as a pointer (segfault in the wild, v1.6.57).  An accessor cannot
 * drift: the only Disp layout it knows is the real one in this TU. */
const char *tea_cmd_name(int i){
    for(Disp *d = TABLE; d->name; d++, i--)
        if(i == 0) return d->name;
    return NULL;
}

/* trailing rawopts is deliberately omitted on ~120 entries: C zero-fills
 * missing trailing initializers (well-defined), and only the two custom
 * option parsers set it.  Silence -Wextra's style objection locally. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
Disp TABLE[]={
    {"twoway",do_twoway,1,
        "twoway (TYPE y [y2 ..] x [if] [in], opts) ... [if] [in] [, gopts]  overlay plot\n"
        "      TYPE: scatter line connected area bar lowess lfit qfit; of one variable: (histogram x) (kdensity x);\n"
        "            a range, (TYPE lower upper x): rarea rline rcap rspike rbar\n"
        "      also  twoway TYPE y x || TYPE y x, gopts  and  graph twoway ...\n"
        "      by(vars[, total rows(#) cols(#) title() note() rescale]): a panel for each group, on the axes of all\n"
        "      several y variables are several series; line and connected join points in data order unless sort\n"
        "      per-series: sort lcolor() mcolor() lpattern() lwidth() msymbol() msize() mlabel(var) mlabposition(#) bwidth() mean adjust\n"
        "                  yaxis(2): on a second y axis, at the right\n"
        "      global: title() subtitle() xtitle() ytitle() note()\n"
        "              legend(off | order(1 \"text\" ..) label(# \"text\") position(#) ring(0) cols(#) rows(#)): under the plot unless\n"
        "                  position() says where by the clock; ring(0) puts it inside the plot\n"
        "              yline(#..,..) xline(#..,..) yscale(range()) xscale(range()) ylabel(a(s)b | list | #n, format() nogrid) xlabel(..)\n"
        "              ytitle(\"text\", axis(2)) ylabel(.., axis(2)) yscale(range() axis(2)): the second y axis\n"
        "              name(N[,replace]) saving(FILE[,replace]);  an option tea does not draw is named in a warning\n"
        "      names of options may be shortened as in Stata: lw() lp() lc() mc() ms() ysc() xsc() yli() xli() yti() xti() ti() leg()",1},
    {"graph",do_graph,1,
        "graph bar|hbar [(stat)] yvars [if], over(v[,sub]) [over(v2)] [asyvars stack percentages blabel(bar) bar(#,color())]\n"
        "            bars of a statistic by category; stat: mean median p# sd sum count min max iqr; no yvars: percent of rows\n"
        "      graph box y [if], over(v[,sub]) [over(v2)] [noout] ...   grouped box plots\n"
        "      graph twoway ...                                            the same as twoway\n"
        "      graph combine N1 N2 ... [, cols(#) title() note() name()]   compose named graphs\n"
        "      graph save FILE [, replace]                                 keep the graph under the name FILE and write FILE.svg\n"
        "            (tea has no .gph format; graph combine FILE.gph finds the graph kept under FILE)\n"
        "      graph dir | graph drop NAME|_all                            registry\n"
        "      graph export FILE.svg|FILE.png [, replace name(NAME) width(#) height(#)]   write the last graph (or NAME);\n"
        "            a PNG is made by rsvg-convert or inkscape; with neither installed, FILE.svg is written and a warning says so;\n"
        "            for another format (emf, pdf, eps) FILE.svg is written and a warning says so",1},
    {"scatter",do_scatter,1,
        "scatter yvar [yvar2 ...] xvar [if] [in] [, the options of twoway, noview]\n"
        "      a twoway graph of one plot (see: help twoway), each y variable a series;\n"
        "      style options take one value for each: mcolor(navy maroon) msymbol(O D)\n"
        "      more plots follow after ||:  scatter y x || lfit y x || qfit y x, lpattern(dash)\n"
        "      [aweight=w] sizes the markers (also fweight, pweight), on tea's own scale: the area in proportion\n"
        "      to the weight, the largest a radius of 14; lfit and qfit with weights are the weighted fits\n"
        "      by(vars): a panel for each group (see: help twoway)\n"
        "      an option tea does not draw (text(), caption(), ...) is named in a warning\n"
        "      e.g.  scatter gdp_growth inflation if year>2000, title(\"Growth vs inflation\")",1},
    {"line",do_lineplot,1,
        "line yvar [yvar2 ...] xvar [if] [in] [, sort, the options of twoway, noview]\n"
        "      a twoway graph of lines (see: help twoway), each y variable a line;\n"
        "      the points are joined in the order of the data (sort orders them by x)\n"
        "      lcolor(navy maroon) lpattern(solid dash) lwidth(thick): one value for each line\n"
        "      time-series operators: line D.gdp year\n"
        "      e.g.  line gdp year if country==\"US\", sort",1},
    {"tsline",do_tsline,1,
        "tsline yvar [yvar2 ...] [if] [in] [, the options of twoway, noview]\n"
        "      line against the time variable declared by tsset; dates on the axis are written as dates\n"
        "      e.g.  tsline gdp consumption, lpattern(solid dash) ttitle(\"\")",1},
    {"histogram",do_histogram,1,
        "histogram var [if] [in] [fweight] [, bin(#) | width(#) start(#) | discrete]\n"
        "          [density | fraction | frequency | percent] [normal] [kdensity] [addlabels] [gap(#)]\n"
        "          [color() lcolor()] [by(vars)] [the options of twoway]\n"
        "      the bins are Stata's: min(sqrt(N), 10*log10(N)) of them, rounded down, from the smallest value;\n"
        "      discrete: one bar for each value; normal: the normal density over the bars\n"
        "      r(N) r(bin) r(width) r(start) r(min) r(max) r(area); an option not drawn (horizontal) is named\n"
        "      no time-series operator, as in Stata; the bins as numbers: twoway__histogram_gen\n"
        "      e.g.  histogram wage, bin(30) frequency normal",1},
    {"hist",do_histogram,1,NULL,1},
    {"twoway__histogram_gen",do_histogram_gen,1,
        "twoway__histogram_gen var [if] [in] [fweight] [, bin(#) | width(#) start(#) | discrete]\n"
        "          [density | fraction | frequency | percent] [gen(heightvar xvar[, replace])] [display]\n"
        "      the bins of a histogram as numbers (Stata's command of this name): the heights and the centers of the bins\n"
        "      in two new variables; r(N) r(bin) r(width) r(start) r(min) r(max) r(area); display prints (bin=, start=, width=)\n"
        "      e.g.  twoway__histogram_gen wage, bin(20) frequency gen(h x)",1},
    {"kdensity",do_kdensity,1,
        "kdensity var [if] [in] [fweight | aweight] [, kernel(name) bwidth(#) n(#) normal\n"
        "          generate(newx newd) at(var) nograph] [the options of twoway]\n"
        "      kernel density; kernels: epanechnikov (default) epan2 biweight cosine gaussian parzen rectangle triangle\n"
        "      the width, when not given, is 0.9*min(sd, IQR/1.349)/n^(1/5); n(50) points\n"
        "      generate(x d) keeps the points and the density; at(var) gives the points, generate(d) their density\n"
        "      r(bwidth) r(n) r(kernel) r(scale): one over the sum of the densities at the points\n"
        "      e.g.  kdensity wage, kernel(gaussian) normal",1},
    {"generate",wrap_gen,1,
        "generate [type] newvar = exp [if] [in]      create a new variable\n"
        "      e.g.  gen logy = log(income) if year >= 2000"},
    {"gen",wrap_gen,1,NULL},{"g",wrap_gen,1,NULL},
    {"replace",wrap_rep,1,
        "replace var = exp [if] [in]                  modify existing variable\n"
        "      e.g.  replace income = . if income < 0"},
    {"egen",do_egen,1,
        "egen newvar = fn(args) [if] [in] [, by(varlist)]   extended generate (mean/total/median/pctile/group/...)\n"
        "      e.g.  egen meanY = mean(y), by(country)"},
    {"list",do_list,1,
        "list [varlist] [if] [in] [, noobs clean noheader]   print observations\n"
        "      e.g.  list country year gdp if year>2020 in 1/10\n"
        "            (separator(#), sepby(), abbreviate(#), table, divider: accepted, change nothing)"},
    {"l",do_list,1,NULL},
    {"summarize",do_summarize,1,
        "summarize [varlist] [if] [in] [weight] [, detail]      N/mean/sd/min/max; sets r()\n"
        "      e.g.  summarize gdp_growth, detail"},
    {"sum",do_summarize,1,NULL},{"su",do_summarize,1,NULL},
    {"tabstat",do_tabstat,1,
        "tabstat varlist [if] [in], statistics(stat ...) [by(var)] [columns(stat|var)] [format(%9.2f)]\n"
        "      by() groups show value labels when attached; format() styles every cell incl. Total\n"
        "      stats: mean sd var cv min max range sum count median p1-p99 iqr\n"
        "      e.g.  tabstat gdp pop, stats(mean sd p25 p50 p75) by(region)"},
    {"count",do_count,1,"count [if] [in] [fw=]                        count matching observations"},
    {"ipolate",do_ipolate,1,
        "ipolate YVAR XVAR [if] [in], generate(NEW) [epolate]\n"
        "      linear interpolation of YVAR on XVAR into NEW; epolate also extrapolates;\n"
        "      by GROUP: ipolate ... interpolates within each group"},
    {"describe",do_describe,1,"describe [varlist] [, short]                 show variables, types, formats"},
    {"desc",do_describe,1,NULL},{"des",do_describe,1,NULL},{"d",do_describe,1,NULL},
    {"drop",wrap_drop,1,
        "drop varlist | if exp | in range             remove vars or observations\n"
        "      e.g.  drop if gdp == .   |   drop tempvar1 tempvar2"},
    {"keep",wrap_keep,1,
        "keep varlist | if exp | in range             complement of drop\n"
        "      e.g.  keep country year gdp"},
    {"rename",do_rename_ts,1,
        "rename oldname newname                       rename a variable\n"
        "      e.g.  rename _C* C*   (wildcard rename: strip leading underscore)"},
    {"ren",do_rename_ts,1,NULL},
    {"order",do_order,1,
        "order varlist                                reorder variables (listed ones go first)\n"
        "      e.g.  order country year"},
    {"aorder",do_aorder,1,"aorder [varlist]                             alphabetize variable order"},
    {"label",do_label,1,
        "label variable v \"text\"                      attach a description to a variable\n"
        "    label define lblname # \"text\" # \"text\" [, add|modify|replace]   define a value-label set\n"
        "          (a set that exists needs one of the three options)\n"
        "    label values varlist lblname             attach value labels to variables"},
    {"format",do_format,1,
        "format varlist %fmt | format %fmt varlist    set display format\n"
        "      e.g.  format date %td   |   format gdp pop* %12.2f"},
    {"sort",do_sort,1,
        "sort varlist                                 ascending stable sort\n"
        "      e.g.  sort country year"},
    {"gsort",do_gsort,1,
        "gsort [+-]var [+-]var ...                    sort with per-key direction\n"
        "      e.g.  gsort -gdp +country  (gdp desc, then country asc)"},
    {"tabulate",do_tabulate,1,
        "tabulate var [if] [in] [weight] [, missing sort nolabel generate(stub)]   one-way table\n"
        "tabulate row col [if] [in] [weight] [, chi2 lrchi2 V row column cell nofreq missing]   two-way table\n"
        "      e.g.  tabulate region if year == 2020\n"
        "            tabulate region urban, chi2 row"},
    {"tab",do_tabulate,1,NULL},
    {"tab1",do_tab1,1,
        "tab1 varlist [if] [in] [weight] [, missing sort nolabel]   a one-way table of each variable"},
    {"tsset",wrap_ts,1,
        "tsset timevar [, format(%fmt)]               declare time series\n"
        "      e.g.  tsset year"},
    {"xtset",wrap_xt,1,
        "xtset panelvar timevar                       declare panel (gap-aware L./F./D./S.)\n"
        "      e.g.  xtset country year"},
    {"xtdescribe",do_xtdescribe,1,
        "xtdescribe                                   summarize panel structure\n"
        "      e.g.  xtdescribe   (requires xtset first; shows n, T, balance)"},
    {"xtdes",do_xtdescribe,1,NULL},
    {"xtsum",do_xtsum,1,
        "xtsum [VARLIST] [if] [in]                    overall, between and within summary of panel data"},
#ifndef TEA_DECAF
    {"xtreg",do_xtreg,1,
        "xtreg y x1 x2 ... [if] [in], fe|re|be [vce(robust|cluster v)]   panel regression\n"
        "      e.g.  xtreg growth L.growth pop, fe\n"
        "            (requires xtset; fe: within, re: random effects, be: between;\n"
        "             with none of the three it is re, as in Stata)"},
    {"hausman",do_hausman,1,
        "hausman                                       FE vs RE specification test\n"
        "      e.g.  xtreg y x, fe\n"
        "            xtreg y x, re\n"
        "            hausman   (Ho: cov(u_i, x) = 0; rejection means use FE)"},
    {"logit",do_logit,1,
        "logit y x1 x2 ... [if] [in] [, vce(robust|cluster v)]   logistic regression (no weights yet)\n"
        "      e.g.  logit voted income education, vce(cluster county)"},
    {"probit",do_probit,1,
        "probit y x1 x2 ... [if] [in] [, vce(robust|cluster v)]   probit regression (no weights yet)\n"
        "      e.g.  probit voted income education, vce(robust)"},
    {"ivregress",do_ivregress,1,
        "ivregress 2sls y [exog] (endog = instruments) [exog] [if] [in] [, vce(robust|cluster v) small]\n"
        "      Two-stage least squares with first-stage F diagnostic.\n"
        "      e.g.  ivregress 2sls wage educ (exper = age momeduc daddyEduc)"},
    {"poisson",do_poisson,1,
        "poisson y x1 x2 ... [if] [in] [, vce(robust|cluster v)]   poisson regression (no weights yet)\n"
        "      e.g.  poisson accidents speed_limit population, vce(cluster state)"},
    {"arima",do_arima,1,
        "arima y [exog], arima(p d q) | ar(numlist) ma(numlist) [sarima(P D Q s) noconstant vce(opg|oim)]\n"
        "      ar(1/2) is arima(2 0 0); a list may have a gap: ar(1 4) has the lags 1 and 4\n"
        "      exact-ML ARIMA/ARMAX; sarima() = multiplicative seasonal terms\n"
        "      then: predict v [, xb | y | residuals | yresiduals]; after tsappend the rows beyond the data hold forecasts\n"
        "      e.g.  arima gdp, arima(1 1 1)   arima lp, arima(0 1 1) sarima(0 1 1 12)\n"
        "            arima cpi unemp, arima(2 0 1)        ARMAX(2,1) with exog regressor"},
    {"margins",do_margins,1,
        "margins , dydx(*|varlist) [atmeans]            average marginal effects\n"
        "      e.g.  logit y x1 x2\n"
        "            margins, dydx(*)              AME for all regressors\n"
        "            margins, dydx(x1) atmeans     MEM for x1 at sample means"},
    {"estimates",do_estimates,1,
        "estimates store|restore|dir|drop|table          named estimates ledger\n"
        "      e.g.  regress y x1 x2\n"
        "            estimates store m1\n"
        "            regress y x1 x2 x3\n"
        "            estimates store m2\n"
        "            estimates table m1 m2, se star  stats(N r2 rmse)"},
    {"est",do_estimates,1,
        "est = estimates  (short form)                   see `help estimates`"},
    {"estout",do_estout,1,
        "estout [names] [, format(latex|markdown|plain) se|t|p stars stats(...)]\n"
        "      Side-by-side LaTeX/markdown/plain table of stored estimates.\n"
        "      e.g.  estout m1 m2, stats(N r2 rmse) using table.tex"},
#endif /* !TEA_DECAF */
    {"collapse",do_collapse,1,
        "collapse (stat) v1 [new = v2] ... [if] [in] [weight] [, by(g)]   aggregate to groups\n"
        "      e.g.  collapse (mean) gdp pop, by(region year)"},
    {"eststo",do_eststo,0,"eststo [NAME]   keep the current e() results under a name;   eststo clear;   eststo [NAME]: command"},
    {"estpost",do_estpost,1,"estpost tabstat varlist [if] [in], statistics(mean sd count ...) [listwise]   post the statistics as e(mean), e(sd), ..."},
    {"estadd",do_estadd,0,"estadd matrix NAME = M [, replace]   add a matrix to the current e() results"},
    {"esttab",do_esttab,0,"esttab [NAMES] [using FILE], cells(\"mean(fmt(2)) sd(fmt(2))\") [label nonumbers mtitles() collabels() refcat() title() note() noobs replace tab csv rtf]\n"
        "      a table of the statistics kept by eststo (tab-separated, comma-separated, fixed or RTF)"},
    {"matrix",do_matrix,0,"matrix NAME = e(b)|e(V)|r(name)|e(name)|OTHER|(1,2\\3,4);  matrix list NAME;  matrix dir;  matrix drop NAME|_all\n"
        "      a copy of a stored matrix; NAME[i,j], rowsof(NAME), colsof(NAME) in an expression (no matrix expressions)",1},
    {"mat",do_matrix,0,NULL,1},      /* matrix, as Stata shortens it */
    {"append",do_append,0,"append using FILE [FILE ...] [, generate(newvar) keep(varlist) force]   add the rows of other files below"},
    {"levelsof",do_levelsof,1,"levelsof var [if] [in] [, local(name) clean separate(text) missing]   the distinct values, in r(levels)"},
    {"ds",do_ds,0,"ds [varlist] [, has(type numeric|string) not(type ...)]   variable names, in r(varlist)"},
    {"expand",do_expand,1,"expand [=]exp [if] [in] [, generate(newvar)]   each row becomes exp copies of itself"},
    {"fillin",do_fillin,1,"fillin varlist                                a row for every combination of the values; _fillin marks the rows added"},
    {"tsappend",do_tsappend,1,"tsappend, add(#)                              # periods after the last one (for each panel), every variable but time missing\n"
        "      e.g.  tsappend, add(8)   then   predict f, xb   after arima: the rows added hold the forecasts",0},
    {"tsfill",do_tsfill,1,"tsfill [, full]                               a row for every time the data skip (after tsset or xtset)"},
    {"xtile",do_xtile,1,"xtile newvar = exp [if] [in] [weight] [, nquantiles(#) cutpoints(var)]   quantile groups"},
    {"pctile",do_pctile,1,"pctile newvar = exp [if] [in] [weight] [, nquantiles(#) genp(newvar)]   the quantiles themselves, in the first rows of newvar\n"
        "      e.g.  pctile dec = income, nquantiles(10) genp(pct)"},
    {"_pctile",do__pctile,1,"_pctile exp [if] [in] [weight] [, nquantiles(#) | percentiles(numlist)]   quantiles in r(r1), r(r2), ...\n"
        "      e.g.  _pctile income, percentiles(10 50 90)   then   display r(r2)"},
    {"joinby",do_joinby,0,"joinby [varlist] using FILE [, unmatched(none|both|master|using) _merge(newvar)]\n"
        "      every row of the data with every row of the file that has the same values of varlist (all pairs within a group);\n"
        "      unmatched() keeps the rows only one side has, and _merge then tells 1 master, 2 using, 3 both"},
    {"cross",do_cross,0,"cross using FILE\n"
        "      every row of the data with every row of the file (N1 x N2 rows); a variable both have keeps the values in memory"},
    {"stack",do_stack,1,"stack varlist [if] [in], {into(newvars) | group(#)} [clear wide]\n"
        "      the variables of varlist in groups, one group under the other; _stack numbers the groups;\n"
        "      wide keeps the variables of varlist that are not among the new ones"},
    {"xpose",do_xpose,1,"xpose, clear [varname format format(%fmt) promote]\n"
        "      observations become variables (v1, v2, ...) and variables observations; varname adds _varname, the old names"},
    {"split",do_split,1,"split strvar [if] [in] [, generate(stub) parse(strings) limit(#) notrim destring ignore(\"chars\") force]\n"
        "      the parts of a string as new variables stub1, stub2, ...; r(nvars), r(varlist)"},
    {"tempvar",do_tempvar,0,"tempvar name [name ...]                       local macros holding unused variable names; dropped when the do-file ends"},
    {"input",do_input_misplaced,0,"input [type] var [[type] var ...] / rows / end   type in rows of data"},
    {"merge",do_merge,1,
        "merge 1:1|m:1|1:m keyvars using FILE [, ...] join master with using file\n"
        "      e.g.  merge 1:1 country year using gdp.tea   (m:m is rejected by design)"},
    {"reshape",do_reshape,1,
        "reshape long|wide stubs , i(idvars) j(jvar)  pivot wide<->long (in-place)\n"
        "      e.g.  reshape long v, i(country) j(year)\n"
        "            takes v1980 v1981 ... v2031 -> rows of (country, year, v)"},
    {"recode",do_recode,1,
        "recode varlist (rules) [if] [in] [, gen(stub) copyrest]   map values\n"
        "      e.g.  recode score (1/3=1)(4/6=2)(7/10=3) (missing=.), gen(score_g)"},
    {"encode",do_encode,1,
        "encode strvar, generate(newvar) [label(name)]  map strings to integers + value label"},
    {"decode",do_decode,1,
        "decode intvar, generate(newvar)              inverse of encode (codes back to strings)"},
    {"destring",do_destring,1,
        "destring varlist, {replace|generate(stub)} [force] [ignore(\"chars\")]   str -> num\n"
        "      e.g.  destring z4, replace force   (junk values become missing)"},
    {"tostring",do_tostring,1,
        "tostring varlist, {replace|generate(stub)} [force] [format(%fmt)]      num -> str"},
    {"codebook",do_codebook,1,"codebook [varlist]                           type, uniques, missing, range"},
    {"import",do_import,0,
        "import excel FILE [, sheet(name) cellrange(A17[:AF22000]) firstrow case(preserve|lower|upper) clear]\n"
        "      cellrange restricts to a sheet rectangle; with firstrow its first row is the header row\n"
        "import delimited FILE [, delimiters(...) rowrange(r1[:r2]) colrange(c1[:c2]) case(lower|preserve|upper) clear]\n"
        "      e.g.  import excel \"WPP2024.xlsx\", sheet(\"Estimates\") cellrange(A17:AF22000) firstrow case(lower) clear"},
    {"export",do_export,1,
        "export delimited [vars] using FILE [if] [in] [, replace nolabel delimiter(tab)]   write CSV/TSV\n"
        "export excel     [vars] using FILE [if] [in] [, replace nolabel firstrow(variables) sheet(\"S\")]   write .xlsx\n"
        "      e.g.  export delimited country year gdp using out.csv if year>=2000, replace"},
    {"save",do_save,1,
        "save FILE [, replace]                        write Stata .dta (default) or .tea\n"
        "      e.g.  save mydata.dta, replace        — emits Stata-compatible .dta\n"
        "      e.g.  save mydata.tea, replace        — native tea binary"},
#ifndef TEA_DECAF
    {"outreg2",do_outreg2,1,
        "outreg2 using FILE [, replace|append ctitle() dec() bdec() adec() se label\n"
        "      symbol() alpha() keep() drop() nocons noaster nor2 noobs nonotes\n"
        "      addstat(\"Name\", expr, ...) addtext() addnote()]\n"
        "      regression-table exporter: FILE is a tab-separated table;\n"
        "      with excel: NAME.txt and an XML spreadsheet (FILE if it ends in .xls or .xml,\n"
        "      else NAME.xml), as outreg2 writes them.  An option not in this list is an error",1},
#endif /* !TEA_DECAF */
    {"which",do_which,0,
        "which CMD  \u2014 report whether CMD is a built-in tea command"},
    {"type",do_type,0,
        "type FILE                                    print a text file",1},
    {"ssc",do_ssc,0,
        "ssc install PKG [, replace]  \u2014 accepted and skipped (no package system)",1},
    {"net",do_ssc,0,
        "net install PKG [, from() replace]  \u2014 accepted and skipped (no package system)",1},
    {"isid",do_isid,1,
        "isid varlist  \u2014 error 459 unless varlist uniquely identifies obs"},
    {"duplicates",do_duplicates,1,
        "duplicates report [varlist] | duplicates drop [varlist, force] |\n"
        "      duplicates tag [varlist], generate(NEW)     NEW = number of other rows with the same values"},
    {"tempfile",do_tempfile,0,
        "tempfile NAME...  \u2014 set local macros to fresh temp-file paths"},
    {"tempname",do_tempname,0,
        "tempname NAME...  \u2014 set local macros to fresh scratch names"},
#ifndef TEA_DECAF
    {"constraint",do_constraint,0,
        "constraint [define] # expr = expr | list | drop #|_all      linear constraints\n"
        "      a term: a parameter ([eq]name), a number, or a parameter times a number, a scalar or (an expression of them),\n"
        "      read when the model is fitted:  constraint 7 [y]e.y = [s1]e.s1*40*k*(1-rho)"},
    {"dfactor",do_dfactor,1,
        "dfactor (y1 y2 ... [= exog][, noconstant ar(1)]) (f1 [f2..] = , ar(#))\n      dynamic factors; obs-eq ar(1) = idiosyncratic AR errors; smfactor(stub)"},
    {"areg",do_areg,1,
        "areg y x.. [if] [in], absorb(v) [robust cluster(v) vce(..)]   absorbed fixed effects"},
    {"xtabond",do_xtabond,1,
        "xtabond y [x..], lags(1) noconstant [twostep robust|vce(robust) maxldep(#)] Arellano-Bond GMM; twostep robust: Windmeijer-corrected standard errors"},
    {"xtivreg",do_xtivreg,1,
        "xtivreg y [x..] (endo = inst..) [if] [in] [, re ec2sls nosa | fe] [vce(robust) small]   panel IV: random effects (G2SLS, the default; EC2SLS) or fixed effects"},
    {"table",do_table,0,"table rowvar [colvar] [if] [in] [, statistic(stat [varlist]).. nformat(%fmt [stat..]) nototals missing]\n"
        "      frequencies, or the statistics asked for, by the levels of one or two variables (Stata 17's table)\n"
        "      stats: frequency percent mean sd variance semean cv median min max range total count p1-p99 q1 q2 q3 iqr\n"
        "      table (rowvar) (colvar) and table () (colvar) too; one variable to a dimension",1},
    {"estat",do_estat,0,"estat ic                                     AIC and BIC of the last estimates (needs e(ll) and e(rank))\n"
        "  after regress:  estat vif [, uncentered]   estat hettest [varlist] [, rhs iid fstat]   estat ovtest [, rhs]\n"
        "                  estat imtest [, white]   estat durbinalt [, lags(numlist) small]\n"
        "  after ivregress 2sls:  estat firststage   estat endogenous   estat overid\n"
        "                  estat dwatson   estat bgodfrey [, lags(numlist) nomiss0]   estat archlm [, lags(numlist)]\n"
        "  after any fit:  estat summarize   estat vce [, correlation]",1},
    {"sspace",do_sspace,1,
        "sspace (s L.s.., state [noerror noconstant]).. (y s.. [, noerror noconstant])..\n"
        "      constraints may name the variances: [/state]var(s) = 0.25, [/state]var(s) = 0.1*[/observable]var(y)\n"
        "      , constraints(#) covstate(identity|diagonal) [diffuse smstates(stub)]\n"
        "      linear state-space models; diffuse = nonstationary initialization\n"
        "      the error form:  sspace (s L.s.. x.. e.s, state [noconstant]).. (y s.. x.. L.y e.y [, noconstant]).. [if] [in], constraints(#)\n"
        "            e.NAME is the error of an equation, with a coefficient (a standard deviation) that constraints can tie;\n"
        "            regressors and lags of the dependent variable in the observation equations\n"
        "            states start stationary where the transition's roots are inside the unit circle, diffuse where they are on it\n"
        "      then: predict v, states [smethod(onestep|filter|smooth) equation(state) rmse(se)]   and   estat ic"},
    {"ucm",do_ucm,1,
        "ucm Y, model(llevel|lltrend|rwalk|rwdrift|ntrend) [seasonal(#) cycle smstate(NEW)]\n"
        "      unobserved components; cycle = damped stochastic cycle (damping+frequency)"},
    {"var",do_var,1,
        "var Y1 Y2 ...[, lags(1/p)]                  reduced-form VAR"},
    {"vargranger",do_vargranger,0,
        "vargranger                                   Granger Wald tests after var"},
    {"irf",do_irf,0,
        "irf create NAME, set(FILE[, replace]) [step(#) replace]   impulse responses after var, to an irf file\n"
        "  irf set FILE[, replace];  irf create[, step(#)] | irf table [irf|oirf]   (in memory, for irf table)"},
    {"lpirf",do_lpirf,1,
        "lpirf VAR[, step(#) lags(1/#) newey]        local-projection IRFs of one variable; e(b), e(V)"},
    {"vecrank",do_vecrank,1,
        "vecrank Y1 Y2 ...[, lags(#)]                Johansen trace test; e(trace), e(max), e(lambda), e(ll), e(k_ce95)"},
    {"newey",do_newey,1,
        "newey Y XS, lag(#)                           OLS with Newey-West (HAC) SEs"},
    {"dfuller",do_dfuller,1,
        "dfuller VAR[, lags(#) trend drift noconstant regress]  augmented Dickey-Fuller"},
    {"pperron",do_pperron,1,
        "pperron VAR[, lags(#) trend noconstant regress]        Phillips-Perron unit-root test"},
    {"tsfilter",do_tsfilter,1,
        "tsfilter hp|bk|hamilton NEW = VAR[, opts]    business-cycle filters"},
    {"ttest",do_ttest,1,
        "ttest VAR == # | VAR1 == VAR2 | VAR, by(G)  [if] [in]   t tests (one-sample, paired, two-sample)"},
#endif /* !TEA_DECAF */
    {"correlate",do_correlate,1,
        "correlate [varlist] [if] [in][, means covariance]  correlation (listwise)"},
    {"corr",do_correlate,1,
        "corr ...                                     abbreviation of correlate"},
    {"pwcorr",do_pwcorr,1,
        "pwcorr varlist [if] [in] [, sig obs star(#) print(#)]  \u2014 pairwise correlation matrix"},
    {"file",do_file,0,
        "file open H using F, write [replace|append] | file write H \"...\" _n | file close H",1},
    {"confirm",do_confirm,0,
        "confirm [new] file FILENAME | confirm [new|numeric|string] variable NAME\n"
        "      error (601/602/111/110/7) unless the condition holds; use with\n"
        "      capture:  capture confirm file f.dta\n"
        "                if _rc { <create it> }"},
    {"history",do_history,0,
        "history [N] | history save FILE [, replace] | history clear\n"
        "      list, export, or clear this session's interactive commands\n"
        "      (native REPL arrow-key history persists in ~/.tea_history;\n"
        "       the browser edition persists history in the browser)"},
    {"sysuse",do_sysuse,0,
        "sysuse dir | sysuse NAME [, clear]\n"
        "      load a practice dataset bundled inside the tea binary\n"
        "      e.g.  sysuse grunfeld, clear\n"
        "            xtset firm year\n"
        "            xtreg invest value capital, fe"},
    {"use",do_use,0,
        "use FILE [, clear]                           read Stata .dta, .tea, .csv, or .tsv\n"
        "      e.g.  use mydata.dta, clear            — extension dispatch decides format\n"
        "      'use foo' with no extension looks for foo.dta (Stata default)."},
    {"clear",do_clear,0,"clear                                        drop all data in current frame"},
    {"error",do_error,0,"error #                                      abort with return code # (Stata do-file assertions)"},
    {"compress",do_compress,1,"compress                                     accepted for compatibility; tea storage is already minimal"},
    {"status",do_status,0,"status                                       one-line summary: source, obs, vars, memory, sort/xtset state"},
    {"frame",do_frame,0,
        "frame create|change|copy|rename|put|drop|dir  multiple datasets\n"
        "      e.g.  frame create alt   |   frame change alt   |   frame put x y, into(alt)"},
    {"frames",do_frame,0,NULL},
#ifndef TEA_DECAF
    {"regress",do_regress,1,
        "regress y x1 x2 ... [if] [in] [weight] [, noconstant robust cluster(var)]   OLS\n"
        "      e.g.  regress gdp_growth investment trade if year>=2000, cluster(country)"},
    {"reg",do_regress,1,NULL},
    {"predict",do_predict,1,"predict [type] newvar [if] [in] [, xb residuals]                        predict from last fit\n"
        "      after arima: xb y residuals yresiduals\n"
        "      after sspace in the error form: xb|states|residuals|rstandard [smethod(onestep|filter|smooth) equation() rmse()]"},
    {"test",do_test,1,"test v1 v2 ...                                                           Wald F-test (joint zero)"},
    {"testparm",do_testparm,1,"testparm varlist                                                         Wald test that the listed coefficients (i.x: all levels) are zero"},
    {"lincom",do_lincom,1,"lincom <linear combo of coefs>                                          point estimate + SE of L'b"},
#endif /* !TEA_DECAF */
    {"help",do_help,0,"help [cmd]                                   list commands or show one's syntax"},
    {"pwd",do_pwd,0,"pwd                                          print working directory"},
    {"cd",do_cd,0,"cd DIR                                       change working directory"},
    {"mkdir",do_mkdir,0,"mkdir DIR [, recursive]                      create directory (recursive = mkdir -p)"},
    {"dir",do_dir,0,"dir [pattern]                                list files in current directory"},
    {"ls",do_dir,0,NULL},
    {"dir",do_dir,0,"dir                                          list files in the working directory"},
    {"ls",do_dir,0,"ls                                           synonym for dir"},
    {"rmdir",do_rmdir,0,"rmdir DIR                                    remove empty directory"},
    {"erase",do_erase,0,"erase FILE  |  rm FILE                       delete a file"},
    {"rm",do_erase,0,NULL},
    {"copy",do_copy,0,"copy SRC DST [, replace]                     copy a file"},
    {"do",do_dofile,0,"do FILENAME [arguments]                      run another do-file; it has locals of its own, and its arguments are `1' `2' ...",1},
    {"args",do_args,0,"args NAME1 [NAME2 ...]                       the do-file's arguments under names: local NAME1 is `1', NAME2 is `2' ...",1},
    {"preserve",do_preserve,1,"preserve                                     snapshot the data in memory"},
    {"restore",do_restore,0,"restore [, not preserve]                     bring the preserve snapshot back"},
    {"version",do_version,0,"version                                      tea version & build info"},
    {"about",do_version,0,NULL},
    {"log",do_log,0,"log using FILE [, replace append] | log close   tee output to a file"},
    {"exit",do_exit,0,"exit [#] [, clear STATA]                      leave tea; in a do-file, end that do-file (STATA: leave tea)"},
    {"quit",do_exit,0,NULL},
    {NULL,NULL,0,NULL}
};

#pragma GCC diagnostic pop

static int tea_cmd_exists(const char *nm){
    for(int i = 0; TABLE[i].name; i++)
        if(!strcmp(TABLE[i].name, nm)) return 1;
    return 0;
}


/* ---- qualifier guard ----------------------------------------------------
 * A command line may carry three qualifiers: `if exp`, `in range` and a
 * `[weight=exp]`.  The parser accepts them on every command, but only
 * some handlers act on them.  A handler that never looks would run on
 * the whole dataset, unweighted, and print an answer to a question
 * nobody asked.  So each command below states what it honours, and the
 * dispatcher refuses the rest before the handler runs: return code 101,
 * and a line saying what to do instead.
 *
 * tools/audit_qualifiers.py checks this table against behaviour: for
 * every command and qualifier it tries, the output must either change
 * or the command must refuse.  `make qual-test` runs it.
 *
 * Commands that read their arguments as free text (label, file, log,
 * cd, do, graph ...) are not listed and are left alone. */
#define Q_IF  1u
#define Q_IN  2u
#define Q_FW  4u
#define Q_AW  8u
#define Q_PW 16u
#define Q_IW 32u
#define Q_W   (Q_FW|Q_AW|Q_PW|Q_IW)
#define Q_ROWS (Q_IF|Q_IN)
static const struct { const char *name; unsigned ok; } QUAL[] = {
    /* data: rows selectable, weights mean nothing */
    {"generate",Q_ROWS},{"gen",Q_ROWS},{"g",Q_ROWS},{"replace",Q_ROWS},
    {"egen",Q_ROWS},{"list",Q_ROWS},{"l",Q_ROWS},{"drop",Q_ROWS},{"keep",Q_ROWS},
    {"recode",Q_ROWS},{"export",Q_ROWS},
    {"count",Q_ROWS|Q_FW},{"ipolate",Q_ROWS},
    {"summarize",Q_ROWS|Q_W},{"sum",Q_ROWS|Q_W},{"su",Q_ROWS|Q_W},
    {"tabulate",Q_ROWS|Q_W},{"tab",Q_ROWS|Q_W},{"tab1",Q_ROWS|Q_W},
    {"collapse",Q_ROWS|Q_FW|Q_AW|Q_IW},
    {"table",Q_ROWS},
    {"tabstat",Q_ROWS},{"ttest",Q_ROWS},{"correlate",Q_ROWS},{"corr",Q_ROWS},
    /* scatter, twoway: the weights size the markers and enter lfit and
     * qfit.  A line has none, and graph.c refuses them plot by plot: the
     * weight of `line y x || scatter y x [aw=w]' is the scatter's. */
    {"scatter",Q_ROWS|Q_FW|Q_AW|Q_PW},{"line",Q_ROWS|Q_FW|Q_AW|Q_PW},{"tsline",Q_ROWS|Q_FW|Q_AW|Q_PW},{"histogram",Q_ROWS|Q_FW},{"hist",Q_ROWS|Q_FW},{"kdensity",Q_ROWS|Q_FW|Q_AW},{"twoway__histogram_gen",Q_ROWS|Q_FW},
    {"twoway",Q_ROWS|Q_FW|Q_AW|Q_PW},{"graph",Q_IF},
    /* data: whole-dataset commands */
    {"describe",0},{"desc",0},{"des",0},{"d",0},{"rename",0},{"ren",0},
    {"order",0},{"aorder",0},{"format",0},{"sort",0},{"gsort",0},
    {"encode",0},{"decode",0},{"destring",0},{"tostring",0},{"codebook",0},
    {"isid",0},{"compress",0},{"save",0},{"use",0},{"sysuse",0},
    {"xtset",0},{"tsset",0},{"xtdescribe",0},{"xtdes",0},{"pwcorr",Q_ROWS},{"xtsum",Q_ROWS},
    {"reshape",0},{"merge",0},{"append",0},{"ds",0},{"levelsof",Q_ROWS},
    {"expand",Q_ROWS},{"fillin",0},{"tsfill",0},{"tsappend",0},{"xtile",Q_ROWS|Q_FW|Q_AW|Q_PW},{"pctile",Q_ROWS|Q_FW|Q_AW|Q_PW},{"_pctile",Q_ROWS|Q_FW|Q_AW|Q_PW},{"joinby",0},{"cross",0},{"stack",Q_ROWS},{"xpose",0},{"split",Q_ROWS},
#ifndef TEA_DECAF
    /* estimation */
    {"regress",Q_ROWS|Q_W},{"reg",Q_ROWS|Q_W},
    {"logit",Q_ROWS},{"probit",Q_ROWS},{"poisson",Q_ROWS},
    {"ivregress",Q_ROWS},{"areg",Q_ROWS},{"xtreg",Q_ROWS},{"xtivreg",Q_ROWS},
    {"predict",Q_ROWS},
    {"xtabond",0},{"hausman",0},{"margins",0},{"test",0},{"testparm",0},{"lincom",0},
    {"estimates",0},{"est",0},{"estout",0},{"outreg2",0},
    {"eststo",0},{"estpost",Q_ROWS},{"estadd",0},{"esttab",0},
    {"arima",0},{"newey",0},{"dfuller",0},{"pperron",0},{"var",0},
    {"vargranger",0},{"irf",0},{"lpirf",0},{"vecrank",0},{"tsfilter",0},
    {"ucm",0},{"sspace",Q_ROWS},{"dfactor",0},
#endif
    {NULL,0}
};

/* by: — the commands that work group by group.  Everywhere else the
 * prefix used to be dropped without a word, so `by firm: regress y x`
 * printed one regression of the whole dataset and `bysort id: egen`
 * gave every group the same number. */
static int by_honoured(const char *cmd){
    static const char *const ok[] = {"generate","gen","g","replace","egen",
        "summarize","sum","su","drop","keep","ipolate",NULL};
    for(int i = 0; ok[i]; i++) if(!strcmp(ok[i], cmd)) return 1;
    return 0;
}
/* for the interpreter's own statements (display, local, assert ...) */
int tea_by_refused(const char *cmd);
int tea_by_refused(const char *cmd){
    tea_err("by: %s cannot be run group by group\n"
            "    (by: works with generate, replace, egen, ipolate, summarize, drop and keep;\n"
            "     for one group at a time use  if,  as in  %s ... if group == 1)\n", cmd, cmd);
    return 190;
}

static int qual_guard(const Cmd *c){
    if(c->nby > 0 && !by_honoured(c->cmd)) return tea_by_refused(c->cmd);
    unsigned ok = ~0u;
    int listed = 0;
    const char *qn = c->cmd;
    if(!strcmp(qn, "graph")){                 /* graph twoway ... is twoway ... */
        const char *a = c->args; while(*a == ' ') a++;
        if(!strncmp(a, "twoway", 6) && (a[6] == ' ' || a[6] == '(')) qn = "twoway";
    }
    for(int i = 0; QUAL[i].name; i++)
        if(!strcmp(QUAL[i].name, qn)){ ok = QUAL[i].ok; listed = 1; break; }
    if(!listed) return 0;
    static const char *const how =
        "        (to run it on part of the data:  preserve / keep if ... / the command / restore)\n";
    if(c->ifexp[0] && !(ok & Q_IF)){
        tea_err("%s: if is not supported by this command\n%s", c->cmd, how);
        return 101;
    }
    if(c->in_lo > 0 && !(ok & Q_IN)){
        tea_err("%s: in is not supported by this command\n%s", c->cmd, how);
        return 101;
    }
    if(c->in_bad){
        tea_err("observation numbers out of range\n");
        return 198;
    }
    if(c->wtype >= 1 && c->wtype <= 4){
        static const unsigned bit[5] = {0, Q_FW, Q_AW, Q_PW, Q_IW};
        static const char *const nm[5] = {"", "fweight", "aweight", "pweight", "iweight"};
        if(!(ok & bit[c->wtype])){
            if(ok & Q_W) tea_err("%s: %s is not supported by this command\n", c->cmd, nm[c->wtype]);
            else         tea_err("%s: weights are not supported by this command\n", c->cmd);
            return 101;
        }
    }
    return 0;
}

/* e(cmd) and e(depvar) for whichever estimator just posted results */
static void post_est_names(Cmd *c){
#ifndef TEA_DECAF
    extern void est_names(const struct Estimates *e, const char **cmd, const char **depvar);
    const char *cmd = NULL, *dep = NULL;
    est_names(c->ws->last_est, &cmd, &dep);
    if(cmd && cmd[0]) mac_set(&c->ip->rret, "e(cmd)", cmd);
    if(dep && dep[0]) mac_set(&c->ip->rret, "e(depvar)", dep);
#else
    (void)c;
#endif
}

/* e(sample) follows the rows.  The estimates of this workspace that were
 * fitted on frame f get their row flags moved the way the rows moved;
 * when the rows were replaced (from == NULL) the flags are dropped, so
 * e(sample) is 0 everywhere and predict's own checks speak up.
 * (Until v1.6.78 the flags stayed where they were: after `sort' or
 * `drop if', e(sample) was true for whatever rows had moved into the
 * places of the estimation sample.) */
#ifndef TEA_DECAF
#include "estimates.h"
static void est_rows_one(Estimates *e, Frame *f, const size_t *from, size_t n){
    if(!e || !e->used || strcmp(e->fitted_frame, f->name)) return;
    if(!from){ free(e->used); e->used = NULL; e->nobs_at_fit = 0; return; }
    char *nu = calloc(n ? n : 1, 1);
    for(size_t i = 0; i < n; i++) if(from[i] < e->nobs_at_fit) nu[i] = e->used[from[i]];
    free(e->used); e->used = nu; e->nobs_at_fit = n;
}
static void est_rows_hook(Frame *f, const size_t *from, size_t n){
    Workspace *w = g_ws;
    if(!w || !f) return;
    Estimates *seen[3] = { w->last_est, w->fe_est, w->re_est };
    est_rows_one(seen[0], f, from, n);
    if(seen[1] != seen[0]) est_rows_one(seen[1], f, from, n);
    if(seen[2] != seen[0] && seen[2] != seen[1]) est_rows_one(seen[2], f, from, n);
    for(StoredEst *s2 = w->stored_est; s2; s2 = s2->next)
        if(s2->est != seen[0] && s2->est != seen[1] && s2->est != seen[2]) est_rows_one(s2->est, f, from, n);
}
#endif
static void frame_rows_replaced(Frame *f){
    if(g_frame_rows_hook) g_frame_rows_hook(f, NULL, 0);
}

/* The commands that walk the panels, or the time series, row after row.
 * They need the rows in the order xtset put them in.  If a sort or a
 * merge has changed it since, the rows are put in that order for the
 * command and put back as they were when it is done, so the order the
 * user left the data in is the order they stay in, as in Stata.
 * e(sample) follows the rows both ways (est_rows_hook).
 * (Until v1.6.78 xtreg after `sort x' took every run of rows with the
 * same panel value for a panel of its own, and printed the result;
 * v1.6.79 and v1.6.80 sorted the data for good and said so.) */
/* take one variable out of the frame, wherever it stands */
static void drop_var_named(Frame *f, const char *name){
    int vi = var_find(f, name);
    if(vi < 0) return;
    Variable *v = &f->vars[vi];
    if(v->type == VT_NUM) free(v->num);
    else if(v->str){ for(size_t r = 0; r < f->nobs; r++) free(v->str[r]); free(v->str); }
    memmove(&f->vars[vi], &f->vars[vi + 1], (size_t)(f->nvar - vi - 1) * sizeof(Variable));
    f->nvar--;
    memset(&f->vars[f->nvar], 0, sizeof(Variable));
    for(int k = 0; k < f->nsort; k++) if(f->sortvars[k] > vi) f->sortvars[k]--;
    frame_ts_sync(f);
}
static int mentions_n(const char *e){
    for(const char *p = e; (p = strstr(p, "_n")) != NULL; p += 2){
        int lead = (p == e) || !(isalnum((unsigned char)p[-1]) || p[-1] == '_');
        int tail = !(isalnum((unsigned char)p[2]) || p[2] == '_');
        if(lead && tail) return 1;
    }
    return 0;
}
static int needs_ts_order(const Cmd *c){
    static const char *const L[] = {"xtreg","xtivreg","xtabond","xtdescribe","xtdes","xtsum",
        "arima","newey","dfuller","pperron","var","lpirf","vecrank","tsfilter","ucm","sspace","dfactor",NULL};
    const char *cmd = c->cmd;
    for(int i = 0; L[i]; i++) if(!strcmp(L[i], cmd)) return 1;
#ifndef TEA_DECAF
    /* predict after one of them walks the panels (u_i) or the series
     * (dynamic forecasts, states) too */
    if(!strcmp(cmd, "predict") && c->ws && c->ws->last_est){
        const char *ec = ((Estimates*)c->ws->last_est)->cmd;
        for(int i = 0; L[i]; i++) if(!strcmp(L[i], ec)) return 1;
    }
#endif
    return 0;
}

int run_command(Cmd *c){
    g_ws=c->ws;
#ifndef TEA_DECAF
    g_frame_rows_hook = est_rows_hook;
#endif
    for(Disp *d=TABLE;d->name;d++) if(!strcmp(c->cmd,d->name)){
        if(d->needs_data && c->f->nvar==0 && strcmp(c->cmd,"set")){ }
        { int qrc = qual_guard(c); if(qrc) return qrc; }
        frame_ts_sync(c->f);
        struct SortMemo *ts_memo = NULL; int ts_marker = 0;
        if(needs_ts_order(c) && (c->f->ts_panel >= 0 || c->f->ts_time >= 0) && !frame_ts_sorted(c->f)){
            /* `in' and _n count rows in the order the user sees, not in
             * the order the command works in.  The rows they pick are
             * marked now, before the sort, and the command is given the
             * marker in their place.  (v1.6.81 refused them, code 5;
             * Stata takes them: run 12, pin o3.in.rc.) */
            if(c->in_lo > 0 || c->in_hi > 0 || mentions_n(c->ifexp)){
                int with_if = mentions_n(c->ifexp);
                Node *ifn = NULL; const char *pe = NULL;
                if(with_if){ ifn = expr_parse(c->ifexp, c->f, &pe);
                    if(!ifn){ tea_err("if error: %s\n", pe); return 111; } }
                if(var_find(c->f, "__tea_in") >= 0){ node_free(ifn);
                    tea_err("%s: a variable named __tea_in is in the way; drop it\n", c->cmd); return 110; }
                size_t extra = strlen(c->ifexp) + 16;
                if(!with_if && c->ifexp[0] && extra > sizeof c->ifexp){ node_free(ifn);
                    tea_err("%s: the if condition is too long to combine with `in' here; sort by the panel variables first\n", c->cmd);
                    return 198; }
                Variable *mk = var_add(c->f, "__tea_in", VT_NUM);
                EvalCtx ec = {0}; ec.f = c->f;
                size_t n0 = c->f->nobs;
                for(size_t i = 0; i < n0; i++){
                    int ok = 1;
                    if(c->in_lo > 0 && (long)i + 1 < c->in_lo) ok = 0;
                    if(c->in_hi > 0 && (long)i + 1 > c->in_hi) ok = 0;
                    if(ok && ifn){ ec.i = i; ec.n = (long)i + 1; ec.N = (long)n0; ok = expr_eval_bool(ifn, &ec); }
                    mk->num[i] = ok ? 1.0 : 0.0;
                }
                node_free(ifn); tsidx_free(ec.tsidx); accs_free(&ec.accs);
                c->in_lo = c->in_hi = 0;
                if(with_if || !c->ifexp[0]) snprintf(c->ifexp, sizeof c->ifexp, "__tea_in");
                else { char *old = strdup(c->ifexp);
                       snprintf(c->ifexp, sizeof c->ifexp, "(%s) & __tea_in", old); free(old); }
                ts_marker = 1;
            }
            int keys[2], nk = 0;
            if(c->f->ts_panel >= 0) keys[nk++] = c->f->ts_panel;
            if(c->f->ts_time  >= 0) keys[nk++] = c->f->ts_time;
            ts_memo = frame_sort_remember(c->f, keys, nk);
        }
        { extern int g_tea_result_gen; g_tea_result_gen++; }
        cmd_opt_track_begin(c);
        const void *est_before = c->ws->last_est;
#ifndef TEA_DECAF
        extern long g_est_serial;
        long est_serial_before = g_est_serial;
#endif
        TsopCmd tsave;
        tsop_cmd_begin(c->ifexp, c->in_lo, c->in_hi, &tsave);
        /* `if' with a string for a condition (keep if name): Stata says
         * type mismatch; tea took a string that is not empty for true */
        if(c->ifexp[0] && c->f){
            const char *pe = NULL; Node *in = expr_parse(c->ifexp, c->f, &pe);
            if(in){
                char ty = expr_type(in, c->f); node_free(in);
                if(ty == 's'){
                    tea_err("%s: type mismatch: the if condition is a string\n", c->cmd);
                    tsop_cmd_end(&tsave);
                    if(ts_memo) frame_sort_restore(c->f, ts_memo);
                    if(ts_marker) drop_var_named(c->f, "__tea_in");
                    return 109;
                }
            }
        }
        { extern int g_expr_type_mismatch; g_expr_type_mismatch = 0; }
        int rc = d->fn(c);
        tsop_cmd_end(&tsave);
        if(ts_memo) frame_sort_restore(c->f, ts_memo);   /* the rows as the user had them */
        if(ts_marker) drop_var_named(c->f, "__tea_in");
        /* an expression of the command held a type mismatch: Stata's code
         * for that is 109, whatever the command made of the parse error */
        { extern int g_expr_type_mismatch;
          if(rc && g_expr_type_mismatch) rc = 109;
          g_expr_type_mismatch = 0; }
        /* A command that left e() results of its own and no estimate
         * (var, vecrank, ...): the estimate of an earlier command is not
         * the current one any more.  Until v1.6.93 it stayed, and predict,
         * test, estimates store and e(b) went on using it: after
         *     regress y x / var y z / predict yhat
         * the fitted values were those of the regression. */
#ifndef TEA_DECAF
        { extern int tea_e_cleared_now(void);
          if(tea_e_cleared_now() && c->ws->last_est && c->ws->last_est->serial <= est_serial_before){
              est_free(c->ws->last_est); c->ws->last_est = NULL; } }
#endif
        /* (not after do: the estimation command in the do-file has posted
         * its own, and posting again here began a new set of e() results,
         * which dropped what that command had left beside the names --
         * e(ll), e(N), e(rank) of sspace or arima were gone once the
         * do-file returned.  Until v1.6.105.) */
        if(rc == 0 && c->ws->last_est && (const void *)c->ws->last_est != est_before && d->fn != do_dofile)
            post_est_names(c);
        if(rc == 0 && !d->rawopts && c->options[0]){
            const char *bad = cmd_opt_unknown(c);
            if(bad){
                fprintf(stderr, "%s: option %s not allowed\n", c->cmd, bad);
                return 198;
            }
        }
        return rc;
    }
    if(!strcmp(c->cmd,"set")){ char w[16]; sscanf(c->args,"%15s",w);
        if(!strcmp(w,"obs")){ Cmd cc=*c; snprintf(cc.args,sizeof cc.args,"%s",c->args+3); return do_setobs(&cc);}
        if(!strcmp(w,"progress")){
            char v[16]=""; sscanf(c->args+8," %15s",v);
            if(!strcmp(v,"on"))  { g_progress_enabled=1; return 0; }
            if(!strcmp(v,"off")) { g_progress_enabled=0; return 0; }
            tea_err("set progress: on or off\n"); return 198;
        }
        if(!strcmp(w,"echo")){
            char v[16]=""; sscanf(c->args+5," %15s",v);
            extern int g_tea_echo;
            if(!strcmp(v,"on"))  { g_tea_echo=1; return 0; }
            if(!strcmp(v,"off")) { g_tea_echo=0; return 0; }
            tea_err("set echo: on or off\n"); return 198;
        }
        if(!strcmp(w,"more")){
            char v[16]=""; sscanf(c->args+5," %15s",v);
            extern int g_more_enabled;
            if(!strcmp(v,"on"))  {
                g_more_enabled=1;
                /* honesty where the pager cannot function: the flag is
                 * accepted (harmless), but say so once instead of the
                 * silent no-op users read as a bug */
#ifdef __EMSCRIPTEN__
                tea_printf("(note: more paging is unavailable in the browser)\n");
#else
                if(!isatty(1))
                    tea_printf("(note: output is not a terminal; more paging will have no effect)\n");
#endif
                return 0;
            }
            if(!strcmp(v,"off")) { g_more_enabled=0; return 0; }
            tea_err("set more: on or off\n"); return 198;
        }
        if(!strcmp(w,"seed")){
            const char *p = c->args + 4; while(*p == ' ') p++;
            unsigned long seed = strtoul(p, NULL, 10);
            tea_srand(seed);
            return 0;
        }
        return 0; }
    /* A few words that are not commands get their own reply.  Each is
     * still an error with a nonzero return code, so a do-file that uses
     * one stops exactly as it would on any unknown command. */
    static const struct { const char *word, *reply; int rc; } EGGS[] = {
        { "coffee", "coffee: I'm a teapot.",                                          418 },
        { "tea",    "tea: already steeping.  Type help to see what is on the menu.",  199 },
        { "sudo",   "sudo: tea runs unprivileged, and that is how it likes it.",      199 },
        { NULL, NULL, 0 }
    };
    for(int i=0; EGGS[i].word; i++) if(!strcmp(c->cmd, EGGS[i].word)){
        tea_err("%s\n", EGGS[i].reply);
        return EGGS[i].rc;
    }
    /* a while that reached here has no block: its { is not on the line,
     * or it stands behind a prefix (capture while ...) */
    if(!strcmp(c->cmd, "while")){
        tea_err("while: the condition is followed by { on the same line, and the loop\n"
                "       takes no prefix:\n"
                "           while `i' < 10 {\n");
        return 198;
    }
    /* tea_err adds the "line N:" prefix itself when a do-file is running */
    tea_err("unrecognized command: %s\n",c->cmd);
    return 199;
}
