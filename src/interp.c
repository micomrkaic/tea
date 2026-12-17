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
#include "interp.h"
#include "matrix.h"
#include "cmd.h"
#include "expr.h"
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>

Interp *g_tea_interp = NULL;   /* bridge for commands needing the interp (history) */
#include "estimates.h"
#include "tea_embed.h"
Estimates *tea_last_estimates(void){
    return g_tea_interp ? g_tea_interp->ws->last_est : NULL;
}
#include <ctype.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/wait.h>
#include <math.h>
#include <stdarg.h>
#include <time.h>

Interp *interp_new(Workspace *ws){
    Interp *ip=calloc(1,sizeof*ip);
    ip->ws=ws;
    ip->strict_stata = true;  /* tea is strict-Stata by default */
    g_tea_interp = ip;
    return ip;
}

/* `set echo on`: echo each do-file line Stata-style (". <line>") before
 * execution.  Default OFF — Stata echoes `do` by default, but tea's
 * batch-output contract (and every golden test) predates the feature;
 * documented deviation.  Applies only to non-interactive streams: typed
 * input is already visible on the terminal. */
int g_tea_echo = 0;

/* set by 'exit' command, polled by run_stream and main.  In a do-file
 * run by `do`, exit ends that do-file and the caller goes on (do_dofile
 * clears the request); `exit, STATA` leaves tea from any depth. */
int g_exit_requested = 0;
int g_exit_code      = 0;
int g_exit_all       = 0;
int g_current_line   = 0;     /* do-file line number, 0 = REPL/unknown */

/* defined in commands.c — echo a command to the open log, if any */
extern void tea_log_command(const char *line);
static void free_tbl(MacroKV *m){ while(m){ MacroKV*n=m->next; free(m->name);free(m->val);free(m); m=n; } }
void interp_free(Interp *ip){ if(!ip)return; free_tbl(ip->locals);free_tbl(ip->globals);free_tbl(ip->rret); free(ip); }

/* ---- stored results do not outlive the command that replaces them -------
 * r(), e(), _b[] and _se[] live in one table.  The first time a command
 * stores an r() result, every r() result of earlier commands is dropped
 * first; the first time it stores an e(), _b[] or _se[] result, the whole
 * earlier estimation set is dropped.  So after `regress y x1`, _b[x2]
 * from an earlier `regress y x1 x2` is gone (it used to linger, and
 * `display _b[x2]` printed the old model's coefficient), and after
 * `summarize y`, r(p50) from an earlier `summarize x, detail` is gone.
 * A command that stores nothing of a kind leaves that kind alone, so
 * predict, test and display do not disturb e().
 * The dispatcher bumps g_tea_result_gen before each command. */
int g_tea_result_gen = 0;
static int g_r_cleared = -1, g_e_cleared = -1;
static int res_family(const char *name){
    if(name[0]=='r' && name[1]=='(') return 1;
    if(name[0]=='e' && name[1]=='(') return 2;
    if(!strncmp(name,"_b[",3) || !strncmp(name,"_se[",4)) return 2;
    return 0;
}
static void res_drop_family(MacroKV **tbl,int fam){
    for(MacroKV **pp=tbl; *pp; ){
        MacroKV *m=*pp;
        if(res_family(m->name)==fam){ *pp=m->next; free(m->name); free(m->val); free(m); }
        else pp=&m->next;
    }
}

/* did the command now running replace the e() results? */
int tea_e_cleared_now(void);
int tea_e_cleared_now(void){ return g_e_cleared==g_tea_result_gen; }

void mac_set(MacroKV **tbl,const char *name,const char *val){
    /* A stored result that is not a number is missing: `.', which is
     * what an expression can read.  A hundred places write a result
     * with printf, and printf writes a missing value as `nan': the sd
     * of one observation, the mean of none.  `display r(sd)' then
     * stopped with "variable nan not found" (until v1.6.87). */
    if(res_family(name) && val &&
       (!strcmp(val,"nan") || !strcmp(val,"-nan") || !strcmp(val,"inf") || !strcmp(val,"-inf")))
        val = ".";
    { int fam=res_family(name);
      if(fam==1 && g_r_cleared!=g_tea_result_gen){ g_r_cleared=g_tea_result_gen; res_drop_family(tbl,1); tea_mat_drop_family('r'); }
      if(fam==2 && g_e_cleared!=g_tea_result_gen){ g_e_cleared=g_tea_result_gen; res_drop_family(tbl,2); tea_mat_drop_family('e'); } }
    for(MacroKV*m=*tbl;m;m=m->next) if(!strcmp(m->name,name)){ free(m->val); m->val=strdup(val); return; }
    MacroKV*m=calloc(1,sizeof*m); m->name=strdup(name); m->val=strdup(val); m->next=*tbl; *tbl=m;
}
const char *mac_get(MacroKV *tbl,const char *name){
    for(MacroKV*m=tbl;m;m=m->next) if(!strcmp(m->name,name)) return m->val;
    return NULL;
}
void mac_clear(MacroKV **tbl){ free_tbl(*tbl); *tbl=NULL; }

/* A number under Stata's %w.0g, without padding: as many digits as w
 * characters have room for.  The rule, from what Stata printed in run 12
 * and run 13 of the comparison (blocks o1, o2 and o5: %10.0g, the
 * format of display with none given, and %18.0g, the format of a number
 * written into a macro):
 *   - w - 1 characters at most, the minus sign apart;
 *   - plain notation when the decimal exponent X is from -5 to w - 3,
 *     with w - 2 significant digits, fewer when zeros after the point
 *     take the room (.00033333, .00003333), no zero before the point,
 *     and no zeros at the end;
 *   - otherwise d.ddde+XX with as many digits as fit: 4 under %10.0g
 *     (3.333e-06, 1.235e+08), 12 under %18.0g.
 * The lower end is where plain notation would show fewer digits than
 * the other.  A whole number has no rule of its own: 123456789 is
 * 1.235e+08 under %10.0g, 100000000 is 1.000e+08.  (v1.6.82 wrote whole
 * numbers out when they fitted and switched at 1e-4.  C's %g, used
 * until v1.6.81, keeps w - 2 digits everywhere and writes 0.5.) */
static void stata_g0(double x, int w, char *out, size_t n){
    if(w < 4) w = 4;
    if(w > 19) w = 19;
    int avail = w - 1;
    double a = fabs(x);
    const char *sg = x < 0 ? "-" : "";
    if(a == 0){ snprintf(out, n, "0"); return; }
    int X = (int)floor(log10(a));
    for(int pass = 0; pass < 2; pass++){
        int fixed = X >= -5 && X <= w - 3;
        int sig = fixed ? (X < 0 ? avail + X : w - 2) : avail - 1 - ((X <= -100 || X >= 100) ? 5 : 4);
        if(sig < 1) sig = 1;
        if(sig > 17) sig = 17;
        char e[48]; snprintf(e, sizeof e, "%.*e", sig - 1, a);      /* rounded to sig digits */
        int X2 = atoi(strchr(e, 'e') + 1);
        if(X2 != X && pass == 0){ X = X2; continue; }               /* 9.9999999 became 10 */
        if(!fixed){ snprintf(out, n, "%s%s", sg, e); return; }
        int dec = sig - 1 - X; if(dec < 0) dec = 0;
        char f[64]; snprintf(f, sizeof f, "%.*f", dec, a);
        if(strchr(f, '.')){
            char *t = f + strlen(f) - 1;
            while(*t == '0') *t-- = 0;
            if(*t == '.') *t = 0;
        }
        const char *body = (f[0] == '0' && f[1] == '.') ? f + 1 : f;
        snprintf(out, n, "%s%s", sg, body);
        return;
    }
}

/* A number as it goes into a macro: Stata's %18.0g (`local x = 1/3' is
 * .3333333333333333).  It was 10 digits until v1.6.80. */
static void macro_num_text(double x, char *out, size_t n);
/* the text a number has in a macro (%18.0g), for commands that fill one */
void tea_macro_num_text(double x, char *out, size_t n){ macro_num_text(x, out, n); }
static void macro_num_text(double x, char *out, size_t n){
    if(sv_is_miss(x)){ int c = sv_miss_code(x);
        if(c <= 0) snprintf(out, n, "."); else snprintf(out, n, ".%c", 'a' + c - 1); return; }
    stata_g0(x, 18, out, n);
}

/* evaluate a constant/scalar expression (may reference r() via pre-expand). */
static int eval_scalar(Interp *ip,const char *e,char *out,size_t n){
    /* Use the active frame so expressions can reference _N, _n, and
     * variables.  Fall back to an empty scratch frame only when there's
     * no workspace (shouldn't happen in practice, but defensive). */
    Frame scratch; Frame *f;
    if(ip && ip->ws && ip->ws->cur){
        f = ip->ws->cur;
    } else {
        memset(&scratch,0,sizeof scratch); scratch.ts_panel=scratch.ts_time=-1;
        f = &scratch;
    }
    const char *perr; Node *a=expr_parse(e,f,&perr);
    if(!a){ snprintf(out,n,"%s",e); return -1; }
    EvalCtx ec={0}; ec.f=f;
    /* In display/macro context there is no current row; set _n=1 (Stata
     * convention) and _N to the actual frame size. */
    ec.n = 1;
    ec.N = (long)f->nobs;
    ec.i = 0;
    EVal v=expr_eval(a,&ec); node_free(a);
    if(v.is_str) snprintf(out,n,"%s",v.str);
    else macro_num_text(v.num, out, n);
    eval_free(&v); return 0;
}

/* an error from one of the interpreter's own statements, with the
 * do-file line in front when there is one */
static void ierr(const char *fmt, ...){
    va_list ap; va_start(ap, fmt);
    if(g_current_line) fprintf(stderr, "line %d: ", g_current_line);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* Evaluate an expression to a value (number or string) rather than to
 * text.  Returns 0 and fills *out (free with eval_free), or an error
 * code with *err set: 111 for a name that is not there, 198 otherwise. */
static int eval_value(Interp *ip, const char *e, EVal *out, const char **err){
    Frame scratch; Frame *f;
    if(ip && ip->ws && ip->ws->cur) f = ip->ws->cur;
    else { memset(&scratch,0,sizeof scratch); scratch.ts_panel=scratch.ts_time=-1; f=&scratch; }
    const char *perr = NULL;
    Node *a = expr_parse(e, f, &perr);
    if(!a){ *err = perr ? perr : "cannot be read as an expression";
            return (perr && strstr(perr, "not found")) ? 111
                 : (perr && !strncmp(perr, "type mismatch", 13)) ? 109 : 198; }
    EvalCtx ec = {0}; ec.f = f; ec.n = 1; ec.N = (long)f->nobs; ec.i = 0;
    *out = expr_eval(a, &ec);
    node_free(a);
    tsidx_free(ec.tsidx); accs_free(&ec.accs);
    if(ec.err){ *err = ec.err; eval_free(out); return 198; }
    *err = NULL;
    return 0;
}

/* a value as display prints it when no format is given */
static void value_text(const EVal *v, char *out, size_t n){
    if(v->is_str) snprintf(out, n, "%s", v->str ? v->str : "");
    else if(sv_is_miss(v->num)){ int c = sv_miss_code(v->num);
        if(c <= 0) snprintf(out, n, "."); else snprintf(out, n, ".%c", 'a' + c - 1); }
    else stata_g0(v->num, 10, out, n);     /* %10.0g, as display in Stata */
}

/* ---- display ---------------------------------------------------------------
 * display [element ...]
 *
 * Elements are separated by spaces and written one after another:
 *   "text"  `"text"'     literal text
 *   expression            its value; several words may form one expression
 *                         (display 2 + 2), and the longest run of words
 *                         that reads as an expression is taken
 *   %fmt                  format for the next value:  %9.2f  %12.0g  %10.3e
 *                         %12.2fc (commas)  %-20s  %td %tm %tq %ty
 *   _newline  _n          start a new line      (_newline(3): three)
 *   _column(#) _col(#)    move to column #
 *   _skip(#)              # spaces
 *   _dup(#)               write the next element # times
 *   _char(#)              the character with that code
 *   _continue             do not end the line
 *   as text|result|error|input,  in smcl|red|...      accepted, no effect
 *
 * An element that is none of these is an error (111 for an unknown name,
 * 198 otherwise).  Before v1.6.65 it was printed as typed, so a
 * misspelled variable or an unset result showed up as its own name. */
typedef struct { char *s; size_t n, cap; } DBuf;
static void db_put(DBuf *b, const char *t, size_t len){
    if(b->n + len + 1 > b->cap){ size_t nc = b->cap ? b->cap * 2 : 512;
        while(nc < b->n + len + 1) nc *= 2;
        b->s = realloc(b->s, nc); b->cap = nc; }
    memcpy(b->s + b->n, t, len); b->n += len; b->s[b->n] = 0;
}
/* 1-based column the next character will land in */
static long db_column(const DBuf *b){
    long col = 1;
    for(size_t i = b->n; i > 0 && b->s[i-1] != '\n'; i--)
        if(((unsigned char)b->s[i-1] & 0xC0) != 0x80) col++;      /* count UTF-8 lead bytes */
    return col;
}

extern void tea_fmt_num(const char *fmt, double x, char *out, size_t n);   /* commands.c */

/* Format one value with a %fmt.  Returns 0, or 120 for a format tea does
 * not have (the message is written to msg). */
static int display_format(const char *fmt, const EVal *v, char *out, size_t n,
                          char *msg, size_t msgn){
    const char *p = fmt + 1;
    char flags[4] = ""; int nf = 0;
    while((*p == '-' || *p == '0' || *p == '+') && nf < 3){ flags[nf++] = *p++; flags[nf] = 0; }
    int width = -1, prec = -1;
    if(isdigit((unsigned char)*p)){ width = 0; while(isdigit((unsigned char)*p)) width = width*10 + (*p++ - '0'); }
    if(*p == '.'){ p++; prec = 0; while(isdigit((unsigned char)*p)) prec = prec*10 + (*p++ - '0'); }
    if(width > 200) width = 200;
    if(prec > 30) prec = 30;
    char type = *p;
    if(type == 's' && p[1] == 0){
        /* A string format on a number is an error in tea, on purpose.
         * Stata sets the format aside and prints the number (run 11 of
         * the comparison), which hides the mistake; tea did the same in
         * v1.6.80 only.  COMPATIBILITY.md, "Stricter than Stata". */
        if(!v->is_str){ snprintf(msg, msgn, "%s is a string format, and the value is a number", fmt); return 120; }
        int left = strchr(flags, '-') != NULL;
        if(width < 0) snprintf(out, n, "%s", v->str ? v->str : "");
        else if(left) snprintf(out, n, "%-*s", width, v->str ? v->str : "");
        else snprintf(out, n, "%*s", width, v->str ? v->str : "");
        return 0;
    }
    /* a numeric format on a string: an error, on purpose (see above) */
    if(v->is_str){ snprintf(msg, msgn, "%s is a numeric format, and the value is a string", fmt); return 120; }
    if(type == 't'){ tea_fmt_num(fmt, v->num, out, n); return 0; }
    if(sv_is_miss(v->num)){
        char mt[4]; value_text(v, mt, sizeof mt);
        if(width > 0) snprintf(out, n, strchr(flags,'-') ? "%-*s" : "%*s", width, mt);
        else snprintf(out, n, "%s", mt);
        return 0;
    }
    int commas = 0;
    char lt = (char)tolower((unsigned char)type);
    if((lt == 'f' || lt == 'g' || lt == 'e') && (p[1] == 0 || (p[1] == 'c' && p[2] == 0))){
        commas = (p[1] == 'c');
    } else {
        snprintf(msg, msgn, "%s is not a format tea has (use %%w.df, %%w.dg, %%w.de, %%ws, or a %%t date format)", fmt);
        return 120;
    }
    /* %w.0g: as many significant digits as the width has room for */
    int g0 = (lt == 'g' && prec <= 0);
    if(lt == 'g' && prec <= 0) prec = width > 2 ? (width - 2 > 17 ? 17 : width - 2) : 7;
    if(prec < 0) prec = lt == 'g' ? 7 : 6;
    char pf[24], body[320];
    snprintf(pf, sizeof pf, "%%%s.%d%c", strchr(flags,'+') ? "+" : "", prec, lt);
    snprintf(body, sizeof body, pf, v->num);
    if(g0 && width > 0 && !strchr(flags,'+')) stata_g0(v->num, width, body, sizeof body);
    else if(lt == 'g'){
        /* under %g Stata writes .5 and -.5, not 0.5 and -0.5 */
        char *z = body; if(*z == '-' || *z == '+') z++;
        if(z[0] == '0' && z[1] == '.') memmove(z, z + 1, strlen(z));
    }
    if(commas && lt == 'f'){
        /* thousands separators in the integer part */
        char t[420]; int w = 0;
        const char *b = body; if(*b == '-' || *b == '+') t[w++] = *b++;
        const char *dot = strchr(b, '.'); int il = dot ? (int)(dot - b) : (int)strlen(b);
        for(int i = 0; i < il; i++){ t[w++] = b[i]; if((il - 1 - i) % 3 == 0 && i != il - 1) t[w++] = ','; }
        snprintf(t + w, sizeof t - (size_t)w, "%s", b + il);
        snprintf(body, sizeof body, "%s", t);
    }
    int blen = (int)strlen(body);
    if(width > blen){
        if(strchr(flags, '-')) snprintf(out, n, "%-*s", width, body);
        else if(strchr(flags, '0') && lt == 'f'){
            /* zero padding goes after the sign */
            int neg = (body[0] == '-' || body[0] == '+');
            char t[420]; int w = 0;
            if(neg) t[w++] = body[0];
            for(int i = 0; i < width - blen; i++) t[w++] = '0';
            snprintf(t + w, sizeof t - (size_t)w, "%s", body + neg);
            snprintf(out, n, "%s", t);
        }
        else snprintf(out, n, "%*s", width, body);
    } else snprintf(out, n, "%s", body);
    return 0;
}

/* Split display's arguments into elements.  An element ends at a space
 * outside quotes, parentheses and brackets; a quoted string is an element
 * of its own even when it touches its neighbours ("a"_n"b").  kind: 0 a
 * bare word, 1 "string", 2 `"compound string"' (text holds the inside). */
typedef struct { char *text; int kind; } DTok;
static int display_split(const char *p, DTok **out){
    int n = 0, cap = 16; DTok *T = malloc((size_t)cap * sizeof *T);
    while(*p){
        while(*p == ' ' || *p == '\t') p++;
        if(!*p) break;
        DBuf b = {0}; int kind = 0;
        if(p[0] == '`' && p[1] == '"'){
            kind = 2; p += 2; int d = 1;
            while(*p && d){
                if(p[0] == '`' && p[1] == '"'){ d++; db_put(&b, "`\"", 2); p += 2; continue; }
                if(p[0] == '"' && p[1] == '\''){ d--; if(d) db_put(&b, "\"'", 2); p += 2; continue; }
                db_put(&b, p, 1); p++;
            }
        } else if(*p == '"'){
            kind = 1; db_put(&b, p, 1); p++;
            while(*p){
                if(p[0] == '"' && p[1] == '"'){ db_put(&b, "\"\"", 2); p += 2; continue; }
                if(*p == '"'){ db_put(&b, p, 1); p++; break; }
                db_put(&b, p, 1); p++;
            }
        } else {
            int paren = 0, brack = 0, inq = 0;
            while(*p){
                if(inq){ if(*p == '"') inq = 0; db_put(&b, p, 1); p++; continue; }
                if(*p == '"'){ if(paren == 0 && brack == 0) break; inq = 1; db_put(&b, p, 1); p++; continue; }
                if(p[0] == '`' && p[1] == '"' && paren == 0 && brack == 0) break;
                if(*p == '(') paren++; else if(*p == ')'){ if(paren > 0) paren--; }
                else if(*p == '[') brack++; else if(*p == ']'){ if(brack > 0) brack--; }
                else if((*p == ' ' || *p == '\t') && paren == 0 && brack == 0) break;
                db_put(&b, p, 1); p++;
            }
        }
        if(!b.s){ b.s = malloc(1); b.s[0] = 0; }
        if(n == cap){ cap *= 2; T = realloc(T, (size_t)cap * sizeof *T); }
        T[n].text = b.s; T[n].kind = kind; n++;
    }
    *out = T;
    return n;
}

/* `_name' or `_name(arg)': is tok this directive?  arg gets the text
 * inside the parentheses ("" when there are none). */
static int display_directive(const char *tok, const char *name, char *arg, size_t argn){
    size_t L = strlen(name);
    if(strncmp(tok, name, L)) return 0;
    arg[0] = 0;
    if(tok[L] == 0) return 1;
    if(tok[L] != '(') return 0;
    size_t tl = strlen(tok);
    if(tok[tl-1] != ')') return 0;
    snprintf(arg, argn, "%.*s", (int)(tl - L - 2), tok + L + 1);
    return 1;
}

/* a number through a %w.dg / %w.df[c] format, for list (commands.c).
 * Returns 0, or nonzero when the format is not one of these. */
int tea_display_format(const char *fmt, double x, char *out, size_t n);
int tea_display_format(const char *fmt, double x, char *out, size_t n){
    EVal v; memset(&v, 0, sizeof v); v.num = x;
    char msg[160];
    return display_format(fmt, &v, out, n, msg, sizeof msg);
}

static int do_display_x(Interp *ip, const char *args, bool quiet, char **capture){
    DTok *T = NULL; int nt = display_split(args, &T);
    DBuf out = {0}; db_put(&out, "", 0);
    int rc = 0, no_newline = 0; long dup = 1;
    char fmt[48] = "";
    char msg[256] = "";
    #define DISP_FAIL(code, ...) do{ snprintf(msg, sizeof msg, __VA_ARGS__); rc = (code); goto disp_done; }while(0)
    for(int i = 0; i < nt && !rc; ){
        const char *tk = T[i].text; int kind = T[i].kind;
        char arg[256];
        if(kind == 0){
            /* styles and colours: nothing to draw */
            if(!strcmp(tk, "as") && i + 1 < nt && T[i+1].kind == 0){
                static const char *const sty[] = {"error","err","text","txt","result","res","input","inp",NULL};
                int hit = 0; for(int k = 0; sty[k]; k++) if(!strcmp(T[i+1].text, sty[k])) hit = 1;
                if(hit){ i += 2; continue; }
            }
            if(!strcmp(tk, "in") && i + 1 < nt && T[i+1].kind == 0){
                static const char *const col[] = {"red","green","yellow","blue","white","smcl",NULL};
                int hit = 0; for(int k = 0; col[k]; k++) if(!strcmp(T[i+1].text, col[k])) hit = 1;
                if(hit){ i += 2; continue; }
            }
            if(tk[0] == '%' && tk[1]){
                if(fmt[0]) DISP_FAIL(198, "two formats in a row (%s %s): a format applies to the value after it", fmt, tk);
                snprintf(fmt, sizeof fmt, "%s", tk); i++; continue;
            }
            /* directives.  A following operator means _n is being used
             * in arithmetic (_n + 1), which is an expression. */
            int next_is_op = i + 1 < nt && T[i+1].kind == 0 && strchr("+*/^=<>!&|", T[i+1].text[0]) != NULL;
            if(!next_is_op && (display_directive(tk, "_newline", arg, sizeof arg) ||
                               display_directive(tk, "_n", arg, sizeof arg))){
                long k = 1;
                if(arg[0]){ EVal v; const char *e; int erc = eval_value(ip, arg, &v, &e);
                    if(erc || v.is_str || sv_is_miss(v.num)){ if(!erc) eval_free(&v);
                        DISP_FAIL(198, "%s: the number of lines must be a number", tk); }
                    k = (long)v.num; eval_free(&v); }
                for(long q = 0; q < k && q < 1000; q++) db_put(&out, "\n", 1);
                i++; continue;
            }
            if(display_directive(tk, "_column", arg, sizeof arg) || display_directive(tk, "_col", arg, sizeof arg) ||
               display_directive(tk, "_skip", arg, sizeof arg)  || display_directive(tk, "_dup", arg, sizeof arg) ||
               display_directive(tk, "_char", arg, sizeof arg)){
                if(!arg[0]) DISP_FAIL(198, "%s needs a number in parentheses, as in %s(10)", tk, tk);
                EVal v; const char *e; int erc = eval_value(ip, arg, &v, &e);
                if(erc || v.is_str || sv_is_miss(v.num) || v.num < 0 || v.num > 100000){
                    if(!erc) eval_free(&v);
                    DISP_FAIL(198, "%s: expected a number from 0 to 100000 in the parentheses", tk); }
                long k = (long)v.num; eval_free(&v);
                if(!strncmp(tk, "_col", 4)){ long col = db_column(&out); for(; col < k; col++) db_put(&out, " ", 1); }
                else if(!strncmp(tk, "_skip", 5)){ for(long q = 0; q < k; q++) db_put(&out, " ", 1); }
                else if(!strncmp(tk, "_dup", 4)) dup = k;
                else { char ch = (char)k; if(k > 0 && k < 256) db_put(&out, &ch, 1); }
                i++; continue;
            }
            if(!strcmp(tk, "_continue") || !strcmp(tk, "_c")){ no_newline = 1; i++; continue; }
            if(!strncmp(tk, "_request", 8)) DISP_FAIL(198, "_request is not available (tea does not read input in display)");
        }
        /* text or a value */
        char piece[4200]; int have = 0;
        if(kind == 2){
            if(fmt[0]){ EVal v; v.is_str = true; v.str = T[i].text; v.num = 0;
                int frc = display_format(fmt, &v, piece, sizeof piece, msg, sizeof msg);
                if(frc){ rc = frc; goto disp_done; } }
            else snprintf(piece, sizeof piece, "%s", T[i].text);
            have = 1; i++;
        } else {
            int next_op = i + 1 < nt && T[i+1].kind == 0 && strchr("+*/^=<>!&|", T[i+1].text[0]) != NULL;
            if(kind == 1 && !next_op && !fmt[0]){
                /* a plain "string": its text, with "" standing for one quote */
                const char *q = tk + 1; int w = 0;
                while(*q && w < (int)sizeof piece - 1){
                    if(q[0] == '"' && q[1] == '"'){ piece[w++] = '"'; q += 2; continue; }
                    if(q[0] == '"') break;
                    piece[w++] = *q++;
                }
                piece[w] = 0; have = 1; i++;
            } else {
                /* the longest run of elements that reads as one expression */
                int last = nt; if(last > i + 48) last = i + 48;
                const char *first_err = NULL; int first_rc = 198;
                for(int j = last; j > i && !have; j--){
                    DBuf e = {0};
                    for(int k = i; k < j; k++){
                        if(k > i) db_put(&e, " ", 1);
                        if(T[k].kind == 2){ db_put(&e, "\"", 1); db_put(&e, T[k].text, strlen(T[k].text)); db_put(&e, "\"", 1); }
                        else db_put(&e, T[k].text, strlen(T[k].text));
                    }
                    EVal v; const char *perr = NULL;
                    int erc = eval_value(ip, e.s, &v, &perr);
                    free(e.s);
                    if(erc){ if(j == i + 1){ first_err = perr; first_rc = erc; } continue; }
                    if(fmt[0]){ int frc = display_format(fmt, &v, piece, sizeof piece, msg, sizeof msg);
                        if(frc){ eval_free(&v); rc = frc; goto disp_done; } }
                    else value_text(&v, piece, sizeof piece);
                    eval_free(&v);
                    have = 1; i = j;
                }
                if(!have) DISP_FAIL(first_rc, "%s: %s", tk, first_err ? first_err : "cannot be read as an expression");
            }
        }
        fmt[0] = 0;
        for(long q = 0; q < dup; q++) db_put(&out, piece, strlen(piece));
        dup = 1;
    }
    if(fmt[0]) DISP_FAIL(198, "the format %s has no value after it", fmt);
disp_done:
    #undef DISP_FAIL
    if(rc) ierr("display: %s\n", msg);
    else if(capture){ *capture = out.s; out.s = NULL; }
    else if(!quiet){
        printf(no_newline ? "%s" : "%s\n", out.s);
        fflush(stdout);
        extern FILE *g_logfp;
        if(g_logfp){ fprintf(g_logfp, no_newline ? "%s" : "%s\n", out.s); fflush(g_logfp); }
    }
    for(int i = 0; i < nt; i++) free(T[i].text);
    free(T); free(out.s);
    return rc;
}
static int do_display(Interp *ip, const char *args, bool quiet){
    return do_display_x(ip, args, quiet, NULL);
}

/* ---- extended macro functions ---------------------------------------- */
/* The functions that read something and give text back, shared by
 *     local name : fcn ...      global name : fcn ...      `: fcn ...'
 * (subinstr, which names a macro to work on, is handled by `local').
 * Returns 1 with *out set (caller frees), 0 when fcn is not one of these,
 * -1 with a message in err. */
static int ext_word(const char **pp, char *w, size_t n){
    const char *p = *pp; size_t k = 0;
    while(*p == ' ' || *p == '\t') p++;
    while(*p && *p != ' ' && *p != '\t'){ if(k + 1 < n) w[k++] = *p; p++; }
    w[k] = 0; *pp = p;
    return k > 0;
}
static int ext_var(Interp *ip, const char *nm, const char *what, char *err, size_t nerr){
    Frame *f = ip->ws->cur;
    int vi = f ? var_find_abbrev(f, nm) : -1;
    if(vi == -2){ snprintf(err, nerr, ": %s: %s is an ambiguous abbreviation", what, nm); return -1; }
    if(vi < 0){ snprintf(err, nerr, ": %s: variable %s not found", what, nm[0] ? nm : "(none given)"); return -1; }
    return vi;
}
static int ext_simple(Interp *ip, const char *spec, char **out, char *err, size_t nerr){
    const char *p = spec; char fcn[32], w2[64];
    *out = NULL;
    if(!ext_word(&p, fcn, sizeof fcn)) return 0;
    Frame *f = ip->ws->cur;
    size_t fl = strlen(fcn);
    /* variable label VAR   (variable may be shortened to var) */
    int is_variable = fl >= 3 && !strncmp(fcn, "variable", fl);
    if(is_variable || !strcmp(fcn, "value")){
        const char *q = p;
        if(!ext_word(&q, w2, sizeof w2) || strncmp(w2, "label", strlen(w2)) || strlen(w2) < 1){
            snprintf(err, nerr, ": %s must be followed by `label', as in  : %s label varname", fcn, fcn); return -1; }
        char vn[64]; if(!ext_word(&q, vn, sizeof vn)) vn[0] = 0;
        int vi = ext_var(ip, vn, is_variable ? "variable label" : "value label", err, nerr);
        if(vi < 0) return -1;
        *out = strdup(is_variable ? f->vars[vi].vlabel : f->vars[vi].vallab);
        return 1;
    }
    if(!strcmp(fcn, "type") || !strcmp(fcn, "format")){
        char vn[64]; if(!ext_word(&p, vn, sizeof vn)) vn[0] = 0;
        int vi = ext_var(ip, vn, fcn, err, nerr);
        if(vi < 0) return -1;
        Variable *v = &f->vars[vi];
        if(!strcmp(fcn, "format")){ *out = strdup(v->format); return 1; }
        if(v->type == VT_NUM){ *out = strdup("double"); return 1; }
        size_t mx = 1;
        for(size_t i = 0; i < f->nobs; i++){ size_t L = v->str[i] ? strlen(v->str[i]) : 0; if(L > mx) mx = L; }
        char b[32]; snprintf(b, sizeof b, "str%zu", mx); *out = strdup(b);
        return 1;
    }
    if(!strcmp(fcn, "label")){
        /* : label LABELNAME #     : label (VARNAME) #
         * the text for the value; the number itself when it has no text */
        char ln[64]; if(!ext_word(&p, ln, sizeof ln)){ snprintf(err, nerr, ": label needs a label name and a value"); return -1; }
        char lname[64];
        if(ln[0] == '('){
            size_t L = strlen(ln);
            if(L < 3 || ln[L-1] != ')'){ snprintf(err, nerr, ": label (varname) #: write the variable name in parentheses"); return -1; }
            ln[L-1] = 0;
            int vi = ext_var(ip, ln + 1, "label", err, nerr);
            if(vi < 0) return -1;
            snprintf(lname, sizeof lname, "%s", f->vars[vi].vallab);
        } else snprintf(lname, sizeof lname, "%s", ln);
        while(*p == ' ') p++;
        char *e = NULL; double val = strtod(p, &e);
        if(e == p){ snprintf(err, nerr, ": label %s: a number is needed after the label name", ln); return -1; }
        const char *txt = lname[0] ? vlabel_lookup(ip->ws, lname, val) : NULL;
        if(txt) *out = strdup(txt);
        else { char b[40]; snprintf(b, sizeof b, "%.12g", val); *out = strdup(b); }
        return 1;
    }
    if(!strcmp(fcn, "colnames") || !strcmp(fcn, "rownames") ||
       !strcmp(fcn, "colfullnames") || !strcmp(fcn, "rowfullnames")){
        /* : colnames M   : rownames M   (v1.6.118) the names of a matrix,
         * one of tea's own or e(b), e(V); the fullnames keep the equation
         * (lev:_cons), the plain ones leave it out, as Stata's do */
        char mn[64]; int cols = fcn[0] == 'c', full = strstr(fcn, "full") != NULL;
        if(!ext_word(&p, mn, sizeof mn)){ snprintf(err, nerr, ": %s must be followed by a matrix name", fcn); return -1; }
        const char (*nmv)[33] = NULL; int nn = 0; const int *omv = NULL;
        static const char one[1][33] = {"y1"};
        (void)one;
        TeaMat *m = tea_mat_get(mn);
        if(m){ nmv = (const char (*)[33])(cols ? m->cn : m->rn); nn = cols ? m->c : m->r; }
#ifndef TEA_DECAF
        else if(!strcmp(mn, "e(b)") || !strcmp(mn, "e(V)")){
            Estimates *E = ip->ws->last_est;
            if(E && E->K >= 1 && E->b){
                if(cols || mn[2] == 'V'){ nmv = (const char (*)[33])E->xnames; nn = E->K; omv = E->omitted; }
                else { nmv = one; nn = 1; }
            }
        }
#endif
        if(!nn){ snprintf(err, nerr, ": %s: matrix %s not found", fcn, mn); return -1; }
        size_t cap2 = (size_t)nn*36 + 8, w = 0; char *b = malloc(cap2); b[0] = 0;
        for(int k = 0; k < nn; k++){
            char gen[16]; const char *nm = nmv ? nmv[k] : NULL;
            if(!nm || !nm[0]){ snprintf(gen, sizeof gen, "%c%d", cols ? 'c' : 'r', k + 1); nm = gen; }
            if(!full){ const char *cl = strchr(nm, ':'); if(cl) nm = cl + 1; }
            size_t L = strlen(nm);
            if(w) b[w++] = ' ';
            /* an omitted coefficient is o.name, as in Stata */
            if(omv && omv[k]){ b[w++] = 'o'; b[w++] = '.'; }
            memcpy(b + w, nm, L); w += L; b[w] = 0;
        }
        *out = b; return 1;
    }
    if(!strcmp(fcn, "sortedby")){
        size_t cap2 = 64, w = 0; char *b = malloc(cap2); b[0] = 0;
        for(int k = 0; f && k < f->nsort; k++){
            const char *nm = f->vars[f->sortvars[k]].name; size_t L = strlen(nm);
            if(w + L + 2 > cap2){ cap2 = (w + L + 2) * 2; b = realloc(b, cap2); }
            if(w) b[w++] = ' ';
            memcpy(b + w, nm, L); w += L; b[w] = 0;
        }
        *out = b; return 1;
    }
    if(!strcmp(fcn, "length")){
        /* : length local NAME    : length global NAME */
        char scope[16], nm[128];
        if(!ext_word(&p, scope, sizeof scope) || (strcmp(scope, "local") && strcmp(scope, "global")) || !ext_word(&p, nm, sizeof nm)){
            snprintf(err, nerr, ": length must be followed by local NAME or global NAME"); return -1; }
        const char *v = !strcmp(scope, "local") ? mac_get(ip->locals, nm) : mac_get(ip->globals, nm);
        char b[32]; snprintf(b, sizeof b, "%zu", v ? strlen(v) : (size_t)0); *out = strdup(b);
        return 1;
    }
    if(!strcmp(fcn, "display") || !strcmp(fcn, "di")){
        char *txt = NULL;
        int rc = do_display_x(ip, p, true, &txt);
        if(rc || !txt){ free(txt); snprintf(err, nerr, ": display: the expression could not be displayed"); return -1; }
        *out = txt; return 1;
    }
    if(!strcmp(fcn, "word")){
        /* : word count STRING      the number of words
         * : word # of STRING       the #th word (empty past the end)
         * A word is a run of non-blanks, or a "quoted string". */
        long want = -1;          /* -1: count */
        while(*p == ' ') p++;
        if(!strncmp(p, "count", 5) && (p[5] == ' ' || p[5] == 0)) p += 5;
        else {
            char *e2 = NULL; want = strtol(p, &e2, 10);
            if(e2 == p || want < 1){
                snprintf(err, nerr, ": word needs `count' or a word number, as in  : word 2 of `list'"); return -1; }
            p = e2; while(*p == ' ') p++;
            if(strncmp(p, "of", 2) || (p[2] != ' ' && p[2] != 0)){
                snprintf(err, nerr, ": word %ld must be followed by `of'", want); return -1; }
            p += 2;
        }
        long nw = 0; char *found = NULL;
        while(*p){
            while(*p == ' ' || *p == '\t') p++;
            if(!*p) break;
            const char *st; size_t wl;
            if(*p == '"'){ p++; st = p; while(*p && *p != '"') p++; wl = (size_t)(p - st); if(*p == '"') p++; }
            else { st = p; while(*p && *p != ' ' && *p != '\t') p++; wl = (size_t)(p - st); }
            nw++;
            if(nw == want && !found){ found = malloc(wl + 1); memcpy(found, st, wl); found[wl] = 0; }
        }
        if(want < 0){ char b[32]; snprintf(b, sizeof b, "%ld", nw); found = strdup(b); }
        *out = found ? found : strdup("");
        return 1;
    }
    return 0;
}

/* macro expansion: `local' , $glob/${glob}, r(name)/e(name), `=expr'
 *
 * Stata's rules for what gets substituted inside double-quoted strings:
 *   - `local'   : YES (macro reference is always substituted)
 *   - $global   : YES
 *   - e(name)   : NO  — Stata treats this as a stored-result *function*,
 *                 not a macro.  Inside quotes it's literal text.
 *                 To embed e(N) in a string, write "...`=e(N)'..."
 *   - r(name)   : NO (same logic)
 * So we track whether we're inside a double-quoted string and skip
 * the e()/r() form there.  */
/* ---- c() values -----------------------------------------------------
 * The ones tea has.  Any other name is an error (v1.6.74), in a macro
 * (`c(name)') and in an expression (c(name)).
 *
 *   c(N), c(k)        observations and variables in memory
 *   c(pi)
 *   c(current_date)   "10 Dec 2026": day in two columns, so " 5 Dec 2026"
 *                     with a leading blank before the 10th, as in Stata;
 *                     English month names whatever the locale
 *   c(current_time)   "14:03:22", local time
 *   c(pwd)            the working directory
 *   c(os)             "Unix", "MacOSX" or "Windows" (the browser build
 *                     says "Unix")
 *   c(dirsep)         "/"
 *   c(tea_version)    not in Stata: which tea is running
 *
 * name, len: the text between the parentheses.  Returns 1 and the value
 * in out if tea has it; *is_str says whether it is a string. */
#define C_VALUE_NAMES "N, k, pi, current_date, current_time, pwd, os, dirsep, tea_version"
static int c_value(Interp *ip, const char *name, size_t len, char *out, size_t n, int *is_str){
    #define CV_IS(lit) (len == sizeof(lit) - 1 && !strncmp(name, lit, len))
    *is_str = 0;
    if(CV_IS("N") || CV_IS("k")){
        Frame *cf = (ip && ip->ws) ? ip->ws->cur : NULL;
        if(name[0] == 'N') snprintf(out, n, "%zu", cf ? cf->nobs : (size_t)0);
        else               snprintf(out, n, "%d",  cf ? cf->nvar : 0);
        return 1;
    }
    if(CV_IS("pi")){ snprintf(out, n, "%.17g", 3.14159265358979323846); return 1; }
    *is_str = 1;
    if(CV_IS("tea_version")){ snprintf(out, n, "%s", tea_embed_version()); return 1; }
    if(CV_IS("current_date") || CV_IS("current_time")){
        static const char *const mon[12] = {"Jan","Feb","Mar","Apr","May","Jun",
                                            "Jul","Aug","Sep","Oct","Nov","Dec"};
        time_t now = time(NULL);
        struct tm *lt = localtime(&now);
        if(!lt){ out[0] = 0; return 1; }
        if(name[8] == 'd')
            snprintf(out, n, "%2d %s %04d", lt->tm_mday, mon[lt->tm_mon % 12], lt->tm_year + 1900);
        else
            snprintf(out, n, "%02d:%02d:%02d", lt->tm_hour, lt->tm_min, lt->tm_sec);
        return 1;
    }
    if(CV_IS("pwd")){ if(!getcwd(out, n)) out[0] = 0; return 1; }
    if(CV_IS("os")){
#if defined(_WIN32)
        snprintf(out, n, "Windows");
#elif defined(__APPLE__)
        snprintf(out, n, "MacOSX");
#else
        snprintf(out, n, "Unix");
#endif
        return 1;
    }
    if(CV_IS("dirsep")){ snprintf(out, n, "/"); return 1; }
    *is_str = 0;
    return 0;
    #undef CV_IS
}
/* s is "c(" + a name + ")" and nothing else: the name's start and length */
static int c_whole(const char *s, const char **name, size_t *len){
    size_t L = strlen(s);
    if(L < 4 || s[0] != 'c' || s[1] != '(' || s[L-1] != ')') return 0;
    if(strspn(s + 2, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != L - 3) return 0;
    *name = s + 2; *len = L - 3; return 1;
}
/* c(name) at p inside an expression, for a name tea has: writes the value
 * as it should stand in the expression (a string in double quotes) and
 * returns the number of characters of the source it replaces; 0 if p is
 * not such a place.  A name tea does not have is left alone: the parser
 * reports it, and an option that happens to be called c() is untouched. */
static size_t c_expr_at(Interp *ip, const char *p, const char *start, char *out, size_t n){
    if(p[0] != 'c' || p[1] != '(') return 0;
    if(p != start && (isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '.')) return 0;
    const char *q = p + 2;
    while(isalnum((unsigned char)*q) || *q == '_') q++;
    if(q == p + 2 || *q != ')') return 0;
    char val[4096]; int is_str = 0;
    if(!c_value(ip, p + 2, (size_t)(q - (p + 2)), val, sizeof val, &is_str)) return 0;
    if(is_str) snprintf(out, n, "\"%s\"", val);
    else       snprintf(out, n, "%s", val);
    return (size_t)(q - p) + 1;
}
/* the same over a whole expression (the text of a `=exp' macro), outside
 * double quotes; the result is malloc'd */
static char *c_subst(Interp *ip, const char *expr){
    size_t cap = strlen(expr) + 64, len = 0; char *o = malloc(cap); int inq = 0;
    for(const char *p = expr; *p; ){
        char buf[4200]; size_t used = 0;
        if(*p == '"') inq = !inq;
        if(!inq) used = c_expr_at(ip, p, expr, buf, sizeof buf);
        if(!used){ buf[0] = *p; buf[1] = 0; used = 1; }
        size_t bl = strlen(buf);
        if(len + bl + 1 > cap){ cap = (len + bl + 1) * 2; o = realloc(o, cap); }
        memcpy(o + len, buf, bl); len += bl; p += used;
    }
    o[len] = 0; return o;
}
/* > 0 inside the expansion of the text between ` and ': c(name) is then
 * left as it is, so that the macro form can see it whole */
static int g_expand_depth = 0;

/* An error met while expanding macros.  macro_expand returns text and
 * has no way to fail, so the error waits here until the caller, which
 * knows the command and whether it is under capture, picks it up with
 * expand_error().  The one case so far: `c(name)' for a c() value tea
 * does not have.  Stata expands an undefined `c(name)' to nothing; so
 * did tea until v1.6.73, and a do-file written for Stata that reads
 * `c(current_date)' or `c(pwd)' went on with an empty string in its
 * place.  tea stops instead (Mico's decision, 2026-12-10: an error even
 * though Stata gives none). */
static char g_expand_err[200];
static int  g_expand_rc = 0;         /* its return code; 198 when 0 */
extern int g_tea_last_rc;
static int expand_error(Interp *ip){
    if(!g_expand_err[0]) return 0;
    int rc = g_expand_rc ? g_expand_rc : 198;
    if(g_current_line) fprintf(stderr, "line %d: ", g_current_line);
    fprintf(stderr, "%s\n", g_expand_err);
    g_expand_err[0] = 0; g_expand_rc = 0;
    g_tea_last_rc = ip->rc = rc;
    return rc;
}

/* r(name), e(name) or s(name), nothing else */
static int stored_result_name(const char *t){
    size_t L = strlen(t);
    if(L < 4 || t[L-1] != ')') return 0;
    for(size_t i = 2; i + 1 < L; i++) if(!(isalnum((unsigned char)t[i]) || t[i] == '_')) return 0;
    return 1;
}

/* [eq]name at p, where the last estimation stored _b[eq:name]: returns
 * the length of the text and, if out is given, the value.  0 when it is
 * not that: no such coefficient, or the line defines a constraint. */
static int eqcoef_at(Interp *ip, const char *p, const char *line, char *out, size_t outsz)
{
    {
        const char *w = line;
        for(int k = 0; k < 4; k++){
            while(*w == ' ' || *w == '\t') w++;
            size_t n = 0;
            while(isalpha((unsigned char)w[n])) n++;
            if(n >= 4 && n <= 10 && !strncmp(w, "constraint", n)) return 0;
            if(!((n == 7 && !strncmp(w, "capture", 7)) || (n == 3 && !strncmp(w, "cap", 3))
                 || (n == 7 && !strncmp(w, "quietly", 7)) || (n == 3 && !strncmp(w, "qui", 3))
                 || (n == 7 && !strncmp(w, "noisily", 7)) || (n == 1 && w[0] == 'n'))) break;
            w += n;
        }
    }
    const char *rb = strchr(p, ']');
    if(!rb || rb - p < 2 || rb - p > 40) return 0;
    for(const char *q = p + 1; q < rb; q++)
        if(!(isalnum((unsigned char)*q) || *q == '_' || *q == '/')) return 0;
    const char *t = rb + 1; size_t n = 0;
    while(isalnum((unsigned char)t[n]) || t[n] == '_' || t[n] == '.' || t[n] == '#') n++;
    if(!n || n > 60) return 0;
    /* var(lev) after [/state] */
    if(t[n] == '(' && n == 3 && !strncmp(t, "var", 3)){
        const char *cl = strchr(t, ')');
        if(cl && cl - t < 60) n = (size_t)(cl - t) + 1;
    }
    char key[160];
    snprintf(key, sizeof key, "_b[%.*s:%.*s]", (int)(rb - p - 1), p + 1, (int)n, t);
    const char *v = mac_get(ip->rret, key);
    if(!v) return 0;
    if(out) snprintf(out, outsz, "%s", v);
    return (int)(t + n - p);
}
char *macro_expand(Interp *ip,const char *line){
    size_t cap=strlen(line)*2+64,len=0; char *out=malloc(cap);
    #define PUT(s) do{ const char*_s=(s); size_t _l=strlen(_s); \
        while(len+_l+1>cap){cap*=2;out=realloc(out,cap);} memcpy(out+len,_s,_l); len+=_l; out[len]=0; }while(0)
    bool in_dquote = false;
    int cq = 0;   /* compound-quote `"..."' nesting depth */
    for(const char *p=line;*p;){
        /* \` and \$ are the character itself, with no macro looked up:
         * how a do-file writes a line that has a macro in it into
         * another file (file write "generate \`v' = 1").  As in Stata;
         * until v1.6.91 the backslash stayed and the macro was expanded. */
        if(*p=='\\' && (p[1]=='`' || p[1]=='$')){ char c2[2]={p[1],0}; PUT(c2); p+=2; continue; }
        /* Stata compound quotes: `" opens, "' closes, nesting tracked.
         * Macros still expand inside; a lone " inside is literal (does
         * not toggle the double-quote state).  The delimiters themselves
         * pass through so downstream parsers (display, file write, the
         * subinstr extended fcn) can see them. */
        if(*p=='`' && p[1]=='"'){ cq++; PUT("`\""); p+=2; continue; }
        if(cq>0 && *p=='"' && p[1]=='\''){ cq--; PUT("\"'"); p+=2; continue; }
        if(*p == '"'){ if(!cq) in_dquote = !in_dquote; char c2[2]={*p,0}; PUT(c2); p++; continue; }
        if(*p=='`'){
            const char *q=p+1; int d=1; while(*q&&d){ if(*q=='`')d++; else if(*q=='\'')d--; if(d)q++; }
            /* the text between the quotes, of whatever length (it was
             * cut at 1,023 characters until v1.6.78) */
            size_t il=(size_t)(q-p-1); char *inner=malloc(il+1); memcpy(inner,p+1,il); inner[il]=0;
            /* `r(mean)' is looked up under that name: expanding the
             * inside first would turn it into its own value */
            int is_res = (inner[0]=='r' || inner[0]=='e' || inner[0]=='s') && inner[1]=='(' && stored_result_name(inner);
            g_expand_depth++;
            char *ix = is_res ? strdup(inner) : macro_expand(ip,inner);   /* nested */
            g_expand_depth--;
            free(inner);
            const char *cname; size_t clen;
            if(ix[0] == ':'){
                /* `: fcn ...' written inside a line: an extended macro
                 * function, replaced by its result.  (Until v1.6.76 this
                 * expanded to nothing, as an undefined macro does; from
                 * v1.6.77 it was an error; the functions that only read
                 * something work here from v1.6.79.) */
                char *res = NULL; char xerr[300] = "";
                int xr = ext_simple(ip, ix + 1, &res, xerr, sizeof xerr);
                if(xr == 1){ PUT(res); free(res); }
                else if(!g_expand_err[0]){
                    if(xr < 0) snprintf(g_expand_err, sizeof g_expand_err, "`%.60s'%s", ix, xerr);
                    else snprintf(g_expand_err, sizeof g_expand_err,
                        "`%.60s': not an extended macro function tea has inside a line "
                        "(it has: variable label, value label, label, type, format, sortedby, "
                        "word, length, display, colnames, rownames)", ix);
                }
            }
            else if(c_whole(ix, &cname, &clen)){
                /* `c(name)': the value itself, a string without quotes.
                 * (`c(N)' expanded to nothing before v1.6.73.)  A name tea
                 * does not have is an error, picked up by the caller (see
                 * g_expand_err). */
                char val[4096]; int is_str;
                if(c_value(ip, cname, clen, val, sizeof val, &is_str)) PUT(val);
                else if(!g_expand_err[0])
                    snprintf(g_expand_err, sizeof g_expand_err,
                        "`%.40s': tea has no c() value of that name (it has "
                        C_VALUE_NAMES ")", ix);
            }
            else if(ix[0]=='='){
                char vb[256]; char *cx = c_subst(ip, ix+1);
                eval_scalar(ip,cx,vb,sizeof vb); free(cx); PUT(vb);
            }
            else if(is_res){
                /* `r(mean)', `e(cmd)': a stored result, as text.  (These
                 * expanded to nothing until v1.6.78, as an undefined
                 * macro does: display "`e(cmd)'" printed an empty line.)
                 * A result nobody stored is empty, as in Stata. */
                const char *v = mac_get(ip->rret, ix);
                if(v){
                    size_t L = strlen(v);
                    if(L >= 2 && v[0] == '"' && v[L-1] == '"'){ char *t = malloc(L); memcpy(t, v+1, L-2); t[L-2] = 0; PUT(t); free(t); }
                    else {
                        /* a number is kept with 17 digits, enough to give
                         * the double back; a macro shows 16, as in Stata */
                        char *endp = NULL; double xv = strtod(v, &endp);
                        if(L && endp && *endp == 0 && (isdigit((unsigned char)v[0]) || v[0]=='-' || v[0]=='.') && strcmp(v, ".")){
                            char nb[48]; macro_num_text(xv, nb, sizeof nb); PUT(nb); }
                        else PUT(v);
                    }
                } else if(ix[0] == 'e' && strcmp(ix, "e(sample)")){
                    /* the results kept with the estimates themselves */
                    EVal ev; const char *perr = NULL;
                    if(eval_value(ip, ix, &ev, &perr) == 0){
                        if(ev.is_str || !sv_is_miss(ev.num)){
                            char vb[512];
                            if(ev.is_str) value_text(&ev, vb, sizeof vb); else macro_num_text(ev.num, vb, sizeof vb);
                            PUT(vb); }
                        eval_free(&ev);
                    }
                }
            }
            else { const char *v=mac_get(ip->locals,ix); PUT(v?v:""); }
            free(ix); p=(*q?q+1:q);
        } else if(*p=='$'){
            /* Stata global syntax: $name or ${name}, where name is a Stata
             * identifier (letter or underscore first, then alphanumerics/
             * underscores).  $1, $2, etc are NOT macro references — the $
             * stays literal (this matters for currency strings like
             * "$1,234.56"). */
            const char *save=p; p++;
            int brace=0; if(*p=='{'){brace=1;p++;}
            char nm[128]; int n=0;
            if(*p=='_' || isalpha((unsigned char)*p)){
                while(*p && (isalnum((unsigned char)*p)||*p=='_') && n<127) nm[n++]=*p++;
            }
            nm[n]=0;
            if(n == 0){
                p = save + 1;
                char c2[2]={'$',0}; PUT(c2);
            } else {
                if(brace && *p=='}') p++;
                const char *v=mac_get(ip->globals,nm); PUT(v?v:"");
            }
        } else if(!in_dquote && !g_expand_depth && p[0]=='c' && p[1]=='('
                  && c_expr_at(ip, p, line, (char[8]){0}, 8)){
            /* c(name) in an expression, for a name tea has (see c_value) */
            char cb[4200];
            p += c_expr_at(ip, p, line, cb, sizeof cb);
            PUT(cb);
        } else if(!in_dquote && (p[0]=='r'||p[0]=='e')&&p[1]=='('&&strchr(p,')')
                  && (p==line || !(isalnum((unsigned char)p[-1])||p[-1]=='_'||p[-1]=='.'))){
            /* r(name) / e(name): a stored result.  It must be a word of
             * its own: without the test above, the tail of floor(mean) or
             * upper(N) was read as r(mean) / r(N) and replaced by a number.
             * A result nobody stored is missing, as a number would be. */
            const char *e=strchr(p,')'); char key[96];
            snprintf(key,sizeof key,"%.*s",(int)(e-p+1),p);
            if(memchr(p,'`',(size_t)(e-p)) || memchr(p,'$',(size_t)(e-p))){
                /* r(`name'): the macro inside is expanded first */
                char inner[64]; snprintf(inner,sizeof inner,"%.*s",(int)(e-p-2),p+2);
                char *ix=macro_expand(ip,inner);
                snprintf(key,sizeof key,"%c(%s)",p[0],ix);
                free(ix);
            }
            /* a stored matrix keeps its name: matrix b = e(b) */
            if(!mac_get(ip->rret,key) &&
               (tea_mat_get(key) || !strcmp(key,"e(b)") || !strcmp(key,"e(V)"))){
                PUT(key); p=e+1; continue;
            }
            const char *v=mac_get(ip->rret,key);
            size_t kl=strlen(key);
            int ident = kl > 3;
            for(size_t q=2; q+1<kl && ident; q++)
                if(!(isalnum((unsigned char)key[q])||key[q]=='_')) ident=0;
            if(v){
                /* a number goes in as typed; anything else is a string
                 * result (e(cmd), e(depvar)) and goes in quoted, so that
                 * display e(cmd) and "..." == e(cmd) see a string */
                char *vend=NULL; (void)strtod(v,&vend);
                int numeric = (vend!=v && *vend==0) || (v[0]=='.' && (v[1]==0 || (v[2]==0 && v[1]>='a' && v[1]<='z')));
                if(numeric || v[0]=='"') PUT(v);
                else { PUT("\""); PUT(v); PUT("\""); }
                p=e+1; }
            else if(ident && strcmp(key,"e(sample)")){ PUT("."); p=e+1; }
            else { char c2[2]={*p,0}; PUT(c2); p++; }
        } else if(!in_dquote && p[0]=='[' && (isalpha((unsigned char)p[1]) || p[1]=='_' || p[1]=='/')
                  && (p==line || !(isalnum((unsigned char)p[-1]) || p[-1]=='_' || p[-1]==']' || p[-1]==')' || p[-1]=='.'))
                  && eqcoef_at(ip, p, line, NULL, 0)){
            /* [eq]name is _b[eq:name] (v1.6.110): [lev]_cons, [ARMA]L.ar.
             * Only where the last estimation has that coefficient, and
             * not in a constraint, where [eq]name names a parameter. */
            char vb[64];
            p += eqcoef_at(ip, p, line, vb, sizeof vb);
            PUT(vb);
        } else if(!in_dquote && p[0]=='_'
                  && (p[1]=='b' || (p[1]=='s' && p[2]=='e'))
                  && (p[1]=='b' ? p[2]=='[' : p[3]=='[')){
            /* _b[name] or _se[name]: post-estimation coefficient/SE access.
             * The estimators store these in c->ip->rret keyed by exactly
             * "_b[varname]" / "_se[varname]" so we just look them up.
             * The bracketed name can contain dots (e.g. L.growth) and
             * crosses (factor-variable interactions). */
            const char *lb = strchr(p, '[');
            const char *rb = lb ? strchr(lb, ']') : NULL;
            if(lb && rb){
                char key[160];
                snprintf(key, sizeof key, "%.*s", (int)(rb - p + 1), p);
                if(memchr(lb, '`', (size_t)(rb - lb)) || memchr(lb, '$', (size_t)(rb - lb))){
                    /* _b[`v']: the macro inside is expanded first */
                    char inner[96]; snprintf(inner, sizeof inner, "%.*s", (int)(rb - lb - 1), lb + 1);
                    char *ix = macro_expand(ip, inner);
                    snprintf(key, sizeof key, "%.*s[%s]", (int)(lb - p), p, ix);
                    free(ix);
                }
                const char *v = mac_get(ip->rret, key);
                if(!v){
                    /* _b[c.x] is _b[x]: a continuous variable on its own
                     * is named without the c. */
                    const char *kb = strchr(key, '[');
                    if(kb && kb[1] == 'c' && kb[2] == '.' && !strchr(kb, '#')){
                        char k2[160];
                        snprintf(k2, sizeof k2, "%.*s%s", (int)(kb - key + 1), key, kb + 3);
                        v = mac_get(ip->rret, k2);
                    }
                }
                if(v){ PUT(v); p = rb + 1; }
                else {
                    /* a name the last estimation does not have is an
                     * error (111), as in Stata, and 301 when nothing
                     * has been estimated.  (Until v1.6.86 it was a
                     * missing value, without a word: a misspelt
                     * coefficient made every figure computed from it
                     * missing.) */
                    PUT("."); p = rb + 1;
                    if(!g_expand_err[0]){
                        int any = 0;
                        for(MacroKV *m = ip->rret; m; m = m->next)
                            if(!strncmp(m->name, "_b[", 3)){ any = 1; break; }
                        if(any){
                            snprintf(g_expand_err, sizeof g_expand_err,
                                     "%.*s not found among the coefficients of the last estimation",
                                     (int)(strlen(key) > 120 ? 120 : strlen(key)), key);
                            g_expand_rc = 111;
                        } else {
                            snprintf(g_expand_err, sizeof g_expand_err,
                                     "%.60s: no estimation results", key);
                            g_expand_rc = 301;
                        }
                    }
                }
            } else { char c2[2]={*p,0}; PUT(c2); p++; }
        } else if(!in_dquote && !cq && (isalpha((unsigned char)*p) || *p=='_') &&
                  (len==0 || !(isalnum((unsigned char)out[len-1]) || out[len-1]=='_' || out[len-1]=='.'))){
            /* NAME[i,j] of a matrix, rowsof(NAME), colsof(NAME): the
             * number is written in place (matrix.c).  The subscripts are
             * whole numbers once their macros are expanded. */
            const char *q=p; while(isalnum((unsigned char)*q) || *q=='_') q++;
            size_t nl=(size_t)(q-p); char id[64]; int done=0;
            if(nl<sizeof id){
                memcpy(id,p,nl); id[nl]=0;
                if(*q=='[' ){
                    TeaMat *M=tea_mat_get(id);
                    const char *rb=M?strchr(q,']'):NULL;
                    if(M && rb && memchr(q,',',(size_t)(rb-q))){
                        char raw[256]; snprintf(raw,sizeof raw,"%.*s",(int)(rb-q-1)<255?(int)(rb-q-1):255,q+1);
                        char *ix=macro_expand(ip,raw);
                        char *e1,*e2; long i1=strtol(ix,&e1,10);
                        while(*e1==' ')e1++;
                        long i2=0; int ok=(*e1==',');
                        if(ok){ i2=strtol(e1+1,&e2,10); while(*e2==' ')e2++; ok=(e2!=e1+1 && *e2==0 && e1!=ix); }
                        if(!ok){
                            if(!g_expand_err[0]){ snprintf(g_expand_err,sizeof g_expand_err,
                                "%s[%.40s]: the subscripts of a matrix are two whole numbers", id, ix); g_expand_rc=198; }
                            PUT(".");
                        } else if(i1<1 || i1>M->r || i2<1 || i2>M->c){
                            if(!g_expand_err[0]){ snprintf(g_expand_err,sizeof g_expand_err,
                                "%s[%ld,%ld]: the matrix is %d by %d", id, i1, i2, M->r, M->c); g_expand_rc=503; }
                            PUT(".");
                        } else {
                            double x=M->v[(size_t)(i1-1)*M->c+(i2-1)];
                            if(x!=x || sv_is_miss(x)) PUT(".");
                            else { char nb[48]; snprintf(nb,sizeof nb,"%.17g",x); PUT(nb); }
                        }
                        free(ix); p=rb+1; done=1;
                    }
                } else if(*q=='(' && (!strcmp(id,"rowsof") || !strcmp(id,"colsof"))){
                    const char *rp=strchr(q,')');
                    if(rp){
                        char nm0[64]; snprintf(nm0,sizeof nm0,"%.*s",(int)(rp-q-1)<63?(int)(rp-q-1):63,q+1);
                        /* the name may be a macro: rowsof(`C') after tempname C */
                        char *nx=macro_expand(ip,nm0); char nm[64]; snprintf(nm,sizeof nm,"%.63s",nx); free(nx);
                        char *t=nm; while(*t==' ')t++; size_t tl=strlen(t); while(tl && t[tl-1]==' ') t[--tl]=0;
                        TeaMat *M=tea_mat_get(t);
                        if(M){ char nb[24]; snprintf(nb,sizeof nb,"%d", id[0]=='r'?M->r:M->c); PUT(nb); }
                        else { if(!g_expand_err[0]){ snprintf(g_expand_err,sizeof g_expand_err,"matrix %.40s not found", t); g_expand_rc=111; } PUT("."); }
                        p=rp+1; done=1;
                    }
                }
            }
            if(!done){ while(p<q){ char c2[2]={*p,0}; PUT(c2); p++; } }
        } else if(!in_dquote && !cq && *p=='[' && len>0 && (isalnum((unsigned char)out[len-1]) || out[len-1]=='_')){
            /* [i,j] after a name that a macro wrote: `C'[1,2] after
             * tempname C (v1.6.97).  The name is at the end of what has
             * been written; the number takes its place. */
            size_t st=len; while(st>0 && (isalnum((unsigned char)out[st-1]) || out[st-1]=='_')) st--;
            int done=0;
            if(len-st<64 && (st==0 || out[st-1]!='.') && !isdigit((unsigned char)out[st])){
                char id[64]; memcpy(id,out+st,len-st); id[len-st]=0;
                TeaMat *M=tea_mat_get(id);
                const char *rb=M?strchr(p,']'):NULL;
                if(M && rb && memchr(p,',',(size_t)(rb-p))){
                    char raw[256]; snprintf(raw,sizeof raw,"%.*s",(int)(rb-p-1)<255?(int)(rb-p-1):255,p+1);
                    char *ix=macro_expand(ip,raw);
                    char *e1,*e2; long i1=strtol(ix,&e1,10);
                    while(*e1==' ')e1++;
                    long i2=0; int ok=(*e1==',');
                    if(ok){ i2=strtol(e1+1,&e2,10); while(*e2==' ')e2++; ok=(e2!=e1+1 && *e2==0 && e1!=ix); }
                    len=st; out[len]=0;
                    if(!ok){
                        if(!g_expand_err[0]){ snprintf(g_expand_err,sizeof g_expand_err,
                            "%s[%.40s]: the subscripts of a matrix are two whole numbers", id, ix); g_expand_rc=198; }
                        PUT(".");
                    } else if(i1<1 || i1>M->r || i2<1 || i2>M->c){
                        if(!g_expand_err[0]){ snprintf(g_expand_err,sizeof g_expand_err,
                            "%s[%ld,%ld]: the matrix is %d by %d", id, i1, i2, M->r, M->c); g_expand_rc=503; }
                        PUT(".");
                    } else {
                        double x=M->v[(size_t)(i1-1)*M->c+(i2-1)];
                        if(x!=x || sv_is_miss(x)) PUT(".");
                        else { char nb[48]; snprintf(nb,sizeof nb,"%.17g",x); PUT(nb); }
                    }
                    free(ix); p=rb+1; done=1;
                }
            }
            if(!done){ char c2[2]={*p,0}; PUT(c2); p++; }
        } else { char c2[2]={*p,0}; PUT(c2); p++; }
    }
    #undef PUT
    return out;
}

/* ---- single line execution -------------------------------------------- */
/* ---- capture support ----------------------------------------------------
 * Stata's capture suppresses ALL output of the captured command (stdout
 * and stderr) and records the return code in _rc.  We mute at the file-
 * descriptor level so every printf/fprintf in every command is covered,
 * and mirror ip->rc into g_tea_last_rc for the expression evaluator. */
int g_tea_last_rc = 0;
static void mute_begin(int sv[2]){
    fflush(stdout); fflush(stderr);
    sv[0]=dup(1); sv[1]=dup(2);
    int nul=open("/dev/null",O_WRONLY);
    if(nul>=0){ dup2(nul,1); dup2(nul,2); close(nul); }
}
static void mute_end(int sv[2]){
    fflush(stdout); fflush(stderr);
    if(sv[0]>=0){ dup2(sv[0],1); close(sv[0]); }
    if(sv[1]>=0){ dup2(sv[1],2); close(sv[1]); }
}

static int quiet_begin(void){
    fflush(stdout);
    int sv = dup(1);
    int nul = open("/dev/null", O_WRONLY);
    if(nul >= 0){ dup2(nul, 1); close(nul); }
    return sv;
}
static void quiet_end(int sv){
    fflush(stdout);
    if(sv >= 0){ dup2(sv, 1); close(sv); }
}

/* cooperative interrupt for embedding frontends (GUI Break button):
 * polled at every command boundary — each do-file line, each loop
 * iteration — so a runaway foreach stops at the next line without
 * corrupting the frame mid-command. */
volatile int g_tea_interrupt = 0;
void tea_interrupt_request(void){ g_tea_interrupt = 1; }

int run_line(Interp *ip,const char *raw){
    if(g_tea_interrupt){
        g_tea_interrupt = 0;
        fprintf(stderr,"--Break--\n");
        g_tea_last_rc = ip->rc = 1;   /* mirror for the _rc evaluator */
        return 1;
    }
    frame_ts_sync(ip->ws->cur);   /* xtset's variables, looked up by name */
    tea_more_reset();   /* every input line starts a fresh pager budget —
                         * native statements included (they never reach
                         * run_command, which the pty gate caught) */
    char line[8192]; snprintf(line,sizeof line,"%s",raw);
    char *s=line; while(*s==' '||*s=='\t')s++;
    if(!*s) return 0;

    /* '!' at start of line is the shell escape — handle before everything else */
    if(*s=='!'){
        const char *cmd=s+1; while(*cmd==' ')cmd++;
        if(!*cmd) return 0;
        const char *sh=getenv("SHELL"); if(!sh||!sh[0]) sh="/bin/sh";
        fflush(stdout);
#ifdef __EMSCRIPTEN__
        /* no fork() in WASM; Emscripten implements system() (node: spawnSync,
         * browser: fails cleanly with ENOSYS) */
        { int st = system(cmd); ip->rc = st < 0 ? 128 : ((st >> 8) & 0xff); }
#else
        pid_t pid=fork();
        if(pid==0){ execl(sh,sh,"-c",cmd,(char*)NULL); _exit(127); }
        int st=0; waitpid(pid,&st,0);
        ip->rc = WIFEXITED(st)? WEXITSTATUS(st) : 128;
#endif
        return 0;
    }

    int cap=0, mute=0; bool quiet=false, noisy=false;
    /* prefixes: capture / quietly / noisily (repeatable).  They apply
     * left to right and the later one wins where they disagree:
     *   capture CMD            run silently, keep the return code in _rc
     *   capture noisily CMD    keep the return code AND show the output
     *   quietly CMD            hide the output
     *   noisily CMD            show it, even inside a quietly { } block */
    for(;;){
        if(!strncmp(s,"capture ",8)||!strncmp(s,"cap ",4)){ cap=1; mute=1; s+=(s[3]==' '?4:8); }
        else if(!strncmp(s,"quietly ",8)||!strncmp(s,"qui ",4)){ quiet=true; noisy=false; s+=(s[3]==' '?4:8); }
        else if(!strncmp(s,"noisily ",8)||!strncmp(s,"noi ",4)){ noisy=true; quiet=false; mute=0; s+=(s[3]==' '?4:8); }
        else break;
        while(*s==' ')s++;
    }
    /* eststo: command  -- the colon stands against the word; the command
     * is looked up as eststo */
    char es_local[8192];
    if(!strncmp(s,"eststo:",7) && strlen(s)<sizeof es_local-4){
        snprintf(es_local,sizeof es_local,"eststo :%s",s+7); s=es_local; }
    /* a line-level noisily overrides an enclosing quietly { } block */
    quiet = quiet || (ip->quiet && !noisy);
    int _mfd[2] = {-1,-1};
    if(cap) g_tea_last_rc = 0;                       /* success leaves _rc==0 */
    if(mute) mute_begin(_mfd);
    /* quietly: standard output is closed off for the length of the
     * command, so a handler that forgets to look at its quiet flag is
     * quiet all the same (ttest was not).  Errors still come through. */
    int _qfd = -1;
    if(quiet && !mute) _qfd = quiet_begin();
    #define RL_DONE() do{ if(_qfd>=0) quiet_end(_qfd); if(mute) mute_end(_mfd); }while(0)

    /* by / bysort prefix:  by[sort] groupvars [(sortvars)] : cmd */
    int *byv=NULL,nby=0; int *sortk=NULL,nsk=0; bool bysort=false;
    if(!strncmp(s,"by ",3)||!strncmp(s,"bysort ",7)||!strncmp(s,"bys ",4)){
        bysort = (s[2]!=' ');
        char *colon=strchr(s,':');
        if(colon){
            char *vp=strchr(s,' ')+1; char vspec[512];
            snprintf(vspec,sizeof vspec,"%.*s",(int)(colon-vp),vp);
            char *xp=macro_expand(ip,vspec);
            { int xrc = expand_error(ip);
              if(xrc){ free(xp); RL_DONE(); return cap?0:xrc; } }
            char grp[512]={0},srt[512]={0};
            char *lp=strchr(xp,'(');
            if(lp){ char *rp=strchr(lp,')');
                snprintf(grp,sizeof grp,"%.*s",(int)(lp-xp),xp);
                if(rp) snprintf(srt,sizeof srt,"%.*s",(int)(rp-lp-1),lp+1);
            } else snprintf(grp,sizeof grp,"%s",xp);
            free(xp);
            nby=varlist_expand(ip->ws->cur,grp,&byv);
            /* sort keys = group vars then within-sort vars */
            char allk[1024]; snprintf(allk,sizeof allk,"%s %s",grp,srt);
            nsk=varlist_expand(ip->ws->cur,allk,&sortk);
            /* SILENT NO-OP GUARD: -1 (unknown var) must not degrade into
             * "no by-groups" — the command would run UNGROUPED over the
             * full data and produce silently wrong results. */
            if(nby<0 || nsk<0){
                fprintf(stderr,"by: variable not found\n");
                free(byv); free(sortk); RL_DONE();
                g_tea_last_rc=ip->rc=111;
                return cap?0:111;
            }
            s=colon+1; while(*s==' ')s++;
        }
    }

    char *ex=macro_expand(ip,s);
    { int xrc = expand_error(ip);
      if(xrc){ free(ex); free(byv); free(sortk); RL_DONE(); return cap?0:xrc; } }
    char *t=ex; while(*t==' ')t++;
    if(!*t){ free(ex); free(byv); free(sortk); RL_DONE(); return 0; }

    /* by: in front of one of the interpreter's own statements.  None of
     * them works group by group.  assert is let through when its
     * condition does not look at position (_n, _N, a subscript), because
     * then "true in every group" and "true everywhere" are the same
     * thing; anything else is refused instead of being run once on the
     * whole dataset. */
    if(nby>0){
        static const char *const own[]={"assert","display","di","local","global","scalar",
            "tempvar","foreach","forvalues","while","if","else","macro","matrix",NULL};
        char w0[32]; int wn=0;
        while(t[wn] && !isspace((unsigned char)t[wn]) && wn<31){ w0[wn]=t[wn]; wn++; }
        w0[wn]=0;
        int is_own=0; for(int k=0;own[k];k++) if(!strcmp(own[k],w0)) is_own=1;
        if(is_own && !(!strcmp(w0,"assert") && !strstr(t,"_n") && !strstr(t,"_N") && !strchr(t,'['))){
            extern int tea_by_refused(const char *cmd);
            int brc=tea_by_refused(w0);
            free(ex); free(byv); free(sortk); RL_DONE();
            g_tea_last_rc=ip->rc=brc;
            return cap?0:brc;
        }
    }

    /* interpreter-native statements */

    /* 'assert exp [if] [in]' — fail loud if exp is false anywhere selected */
    if(!strncmp(t,"assert ",7) || !strcmp(t,"assert")){
        const char *e = t+6; while(*e==' ') e++;
        if(!*e){ fprintf(stderr,"assert: expression required\n"); free(ex);free(byv);free(sortk); RL_DONE(); g_tea_last_rc=ip->rc=198; return cap?0:198; }
        /* split out optional 'if'/'in' so they constrain assertion scope */
        char esep[2048]; snprintf(esep,sizeof esep,"%s",e);
        Frame *f = ip->ws->cur;
        Node *ifn=NULL; const char *perr;
        char *ifp = strstr(esep," if ");
        if(ifp){ *ifp=0; ifn = expr_parse(ifp+4, f, &perr); }
        Node *en = expr_parse(esep, f, &perr);
        if(!en){ fprintf(stderr,"assert: %s\n", perr?perr:"parse error"); free(ex);free(byv);free(sortk); RL_DONE(); g_tea_last_rc=ip->rc=198; return cap?0:198; }
        EvalCtx ec={0}; ec.f=f;
        long bad=0, ok=0, miss=0;
        size_t N = f->nobs ? f->nobs : 1;
        for(size_t i=0;i<N;i++){
            if(ifn){ ec.i=i;ec.n=(long)i+1;ec.N=(long)N; if(!expr_eval_bool(ifn,&ec)){ continue; } }
            ec.i=i; ec.n=(long)i+1; ec.N=(long)N;
            EVal v=expr_eval(en,&ec);
            if(v.is_str){ if(v.str[0]) ok++; else bad++; }
            else if(sv_is_miss(v.num)) miss++;
            else if(v.num!=0) ok++;
            else bad++;
            eval_free(&v);
        }
        node_free(en); node_free(ifn);
        if(bad){
            fprintf(stderr,"assertion is false (%ld failed, %ld true, %ld missing)\n",bad,ok,miss);
            g_tea_last_rc=ip->rc=9; free(ex);free(byv);free(sortk); RL_DONE(); return cap?0:9;
        }
        if(!ip->quiet) printf("assertion is true\n");
        free(ex);free(byv);free(sortk); RL_DONE(); return 0;
    }

    /* 'shell cmd' — run via $SHELL -c, return code in rc.  '!' handled earlier. */
    if(!strncmp(t,"shell ",6) || !strcmp(t,"shell")){
        const char *cmd = t+5; while(*cmd==' ') cmd++;
        if(!*cmd){ free(ex); free(byv); free(sortk); RL_DONE(); return 0; }
        const char *sh = getenv("SHELL"); if(!sh||!sh[0]) sh="/bin/sh";
        fflush(stdout);
#ifdef __EMSCRIPTEN__
        { int st = system(cmd); ip->rc = st < 0 ? 128 : ((st >> 8) & 0xff); }
#else
        pid_t pid=fork();
        if(pid==0){ execl(sh,sh,"-c",cmd,(char*)NULL); _exit(127); }
        int st=0; waitpid(pid,&st,0);
        ip->rc = WIFEXITED(st)? WEXITSTATUS(st) : 128;
#endif
        free(ex);free(byv);free(sortk); RL_DONE(); return 0;
    }

    if(!strncmp(t,"local ",6)||!strncmp(t,"loc ",4)){
        char *p=t+(t[3]==' '?4:6); while(*p==' ')p++;
        /* Stata: `local ++x` / `local --x` increment/decrement macro x by 1.
         * SILENT NO-OP GUARD: previously "++yr" was parsed as the macro NAME,
         * silently defining a macro literally called "++yr" while `yr' never
         * changed — every loop iteration reused the same value. */
        if((p[0]=='+'&&p[1]=='+') || (p[0]=='-'&&p[1]=='-')){
            int delta = p[0]=='+' ? 1 : -1;
            p+=2; while(*p==' ')p++;
            char inm[128]; int in_=0;
            while(*p&&!isspace((unsigned char)*p)&&in_<127)inm[in_++]=*p++; inm[in_]=0;
            const char *cur = inm[0]? mac_get(ip->locals,inm) : NULL;
            char *endp=NULL; long v = cur&&*cur ? strtol(cur,&endp,10) : 0;
            if(!inm[0] || !cur || !*cur || (endp&&*endp)){
                fprintf(stderr,"local %s%s: macro is not defined as a number\n",
                        delta>0?"++":"--", inm[0]?inm:"?");
                free(ex);free(byv);free(sortk); RL_DONE();
                g_tea_last_rc=ip->rc=198; return cap?0:198;
            }
            char val[64]; snprintf(val,sizeof val,"%ld",v+delta);
            mac_set(&ip->locals,inm,val);
            free(ex);free(byv);free(sortk); RL_DONE(); return 0;
        }
        char nm[128]; int n=0; while(*p&&!isspace((unsigned char)*p)&&*p!='='&&n<127)nm[n++]=*p++; nm[n]=0;
        while(*p==' ')p++;
        /* extended macro function: `local name : fcn ...` */
        if(*p==':'){
            p++; while(*p==' ')p++;
            char fcn[32]; int fn2=0; while(*p&&!isspace((unsigned char)*p)&&fn2<31)fcn[fn2++]=*p++; fcn[fn2]=0;
            while(*p==' ')p++;
            if(!strcmp(fcn,"subinstr")){
                /* : subinstr local|global SRC FROM TO [, all]
                 * FROM/TO are "..." or compound `"..."' (the way to say
                 * a literal double quote).  Default replaces the FIRST
                 * occurrence; `, all` replaces every one — Stata rules. */
                char scope[16]; int sn=0; while(*p&&!isspace((unsigned char)*p)&&sn<15)scope[sn++]=*p++; scope[sn]=0;
                while(*p==' ')p++;
                char srcnm[128]; int qn=0; while(*p&&!isspace((unsigned char)*p)&&qn<127)srcnm[qn++]=*p++; srcnm[qn]=0;
                while(*p==' ')p++;
                if(strcmp(scope,"local") && strcmp(scope,"global")){
                    fprintf(stderr,"local %s: subinstr requires `local' or `global'\n",nm);
                    free(ex);free(byv);free(sortk); RL_DONE(); g_tea_last_rc=ip->rc=198; return cap?0:198;
                }
                char from[512], to[512]; int ok=1;
                for(int a2=0;a2<2 && ok;a2++){
                    char *dst = a2? to : from; size_t w=0, dcap=511;
                    while(*p==' ')p++;
                    if(p[0]=='`' && p[1]=='"'){          /* compound-quoted */
                        p+=2; int d=1;
                        while(*p && d){
                            if(p[0]=='`' && p[1]=='"'){ d++; if(w+1<dcap){dst[w++]='`';dst[w++]='"';} p+=2; continue; }
                            if(p[0]=='"' && p[1]=='\''){ d--; if(d && w+1<dcap){dst[w++]='"';dst[w++]='\'';} p+=2; continue; }
                            if(w<dcap) dst[w++]=*p; p++;
                        }
                    } else if(p[0]=='"'){
                        p++; while(*p && *p!='"'){ if(w<dcap)dst[w++]=*p; p++; }
                        if(*p=='"')p++;
                    } else ok=0;
                    dst[w]=0;
                }
                if(!ok || !from[0]){
                    fprintf(stderr,"local %s: subinstr needs quoted from/to strings (from must be non-empty)\n",nm);
                    free(ex);free(byv);free(sortk); RL_DONE(); g_tea_last_rc=ip->rc=198; return cap?0:198;
                }
                while(*p==' ')p++;
                int all = 0;
                if(*p==','){ p++; while(*p==' ')p++; char w2[16]; sscanf(p,"%15s",w2); if(!strcmp(w2,"all")) all=1; }
                const char *sv = !strcmp(scope,"local") ? mac_get(ip->locals,srcnm)
                                                        : mac_get(ip->globals,srcnm);
                if(!sv) sv="";
                /* replace */
                size_t flen=strlen(from), tlen=strlen(to);
                size_t vcap=strlen(sv)+ (tlen>flen? (strlen(sv)/(flen?flen:1)+1)*(tlen-flen) : 0) + 64;
                char *out2=malloc(vcap); size_t w=0; int done_one=0;
                for(const char *s2=sv; *s2; ){
                    if((!done_one || all) && !strncmp(s2,from,flen)){
                        memcpy(out2+w,to,tlen); w+=tlen; s2+=flen; done_one=1;
                    } else out2[w++]=*s2++;
                }
                out2[w]=0;
                mac_set(&ip->locals,nm,out2);
                free(out2);
                free(ex);free(byv);free(sortk); RL_DONE(); return 0;
            }
            {
                /* every other function: the ones that read something */
                char *res = NULL; char xerr[300] = "";
                char *spec = malloc(strlen(fcn) + strlen(p) + 2);
                sprintf(spec, "%s %s", fcn, p);
                int xr = ext_simple(ip, spec, &res, xerr, sizeof xerr);
                free(spec);
                if(xr == 1){
                    mac_set(&ip->locals, nm, res); free(res);
                    free(ex);free(byv);free(sortk); RL_DONE(); return 0;
                }
                if(xr < 0){
                    ierr("local %s %s\n", nm, xerr);
                    free(ex);free(byv);free(sortk); RL_DONE(); g_tea_last_rc=ip->rc=198; return cap?0:198;
                }
            }
            fprintf(stderr,"local %s: extended macro function `%s' not supported (tea has: subinstr, word, variable label,\n"
                    "    value label, label, type, format, sortedby, length, display, colnames, rownames)\n",nm,fcn);
            free(ex);free(byv);free(sortk); RL_DONE(); g_tea_last_rc=ip->rc=198; return cap?0:198;
        }
        int isexp=0; if(*p=='='){isexp=1;p++;while(*p==' ')p++;}
        /* the value has no fixed length (it was cut at 2,047 characters,
         * without a message, until v1.6.76) */
        size_t vcap = strlen(p) + 64; char *val = malloc(vcap);
        if(isexp){
            /* a macro set from an expression that cannot be evaluated is
             * an error; it used to receive the text of the expression */
            EVal ev; const char *perr=NULL; int erc=eval_value(ip,p,&ev,&perr);
            if(erc){ ierr("local %s: %s\n",nm,perr?perr:"bad expression");
                free(val);free(ex);free(byv);free(sortk); RL_DONE();
                g_tea_last_rc=ip->rc=erc; return cap?0:erc; }
            if(ev.is_str && ev.str && strlen(ev.str) + 1 > vcap){ vcap = strlen(ev.str) + 1; val = realloc(val, vcap); }
            if(ev.is_str) value_text(&ev,val,vcap); else macro_num_text(ev.num,val,vcap);
            eval_free(&ev);
        }
        else { snprintf(val,vcap,"%s",p);
            for(int i=(int)strlen(val)-1;i>=0&&val[i]==' ';i--)val[i]=0;
            /* strip surrounding double quotes: `local v "x y"` -> v = `x y`;
             * likewise compound quotes: `local v \`"x"y"'` -> v = x"y */
            size_t L=strlen(val);
            if(L>=4 && val[0]=='`' && val[1]=='"' && val[L-2]=='"' && val[L-1]=='\''){
                memmove(val, val+2, L-4); val[L-4]=0; }
            else if(L>=2 && val[0]=='"' && val[L-1]=='"'){
                memmove(val, val+1, L-2); val[L-2]=0; }
        }
        mac_set(&ip->locals,nm,val); free(val); free(ex);free(byv);free(sortk); RL_DONE(); return 0;
    }
    if(!strncmp(t,"global ",7)){
        char *p=t+7; while(*p==' ')p++; char nm[128]; int n=0;
        while(*p&&!isspace((unsigned char)*p)&&*p!='='&&n<127)nm[n++]=*p++; nm[n]=0;
        while(*p==' ')p++;
        if(*p==':'){
            /* global name : fcn ...   (the text ": fcn ..." itself was
             * stored, without a message, until v1.6.78) */
            char *res = NULL; char xerr[300] = "";
            int xr = ext_simple(ip, p + 1, &res, xerr, sizeof xerr);
            if(xr == 1){
                mac_set(&ip->globals, nm, res); free(res);
                free(ex);free(byv);free(sortk); RL_DONE(); return 0;
            }
            if(xr < 0) ierr("global %s %s\n", nm, xerr);
            else ierr("global %s: that extended macro function is not one tea has for globals\n"
                      "    (it has: word, variable label, value label, label, type, format, sortedby, length, display, colnames, rownames)\n", nm);
            free(ex);free(byv);free(sortk); RL_DONE(); g_tea_last_rc=ip->rc=198; return cap?0:198;
        }
        int isexp=0; if(*p=='='){isexp=1;p++;while(*p==' ')p++;}
        size_t vcap = strlen(p) + 64; char *val = malloc(vcap);
        if(isexp){
            EVal ev; const char *perr=NULL; int erc=eval_value(ip,p,&ev,&perr);
            if(erc){ ierr("global %s: %s\n",nm,perr?perr:"bad expression");
                free(val);free(ex);free(byv);free(sortk); RL_DONE();
                g_tea_last_rc=ip->rc=erc; return cap?0:erc; }
            if(ev.is_str && ev.str && strlen(ev.str) + 1 > vcap){ vcap = strlen(ev.str) + 1; val = realloc(val, vcap); }
            if(ev.is_str) value_text(&ev,val,vcap); else macro_num_text(ev.num,val,vcap);
            eval_free(&ev);
        }
        else { snprintf(val,vcap,"%s",p); for(int i=(int)strlen(val)-1;i>=0&&val[i]==' ';i--)val[i]=0;
            size_t L=strlen(val);
            if(L>=2 && val[0]=='"' && val[L-1]=='"'){ memmove(val, val+1, L-2); val[L-2]=0; } }
        mac_set(&ip->globals,nm,val); free(val); free(ex);free(byv);free(sortk); RL_DONE(); return 0;
    }
    if(!strncmp(t,"display ",8)||!strncmp(t,"di ",3)||!strcmp(t,"display")||!strcmp(t,"di")){
        const char *p = (t[2]==' ') ? t+3 : (t[2]==0 ? t+2 : (t[7]==' ' ? t+8 : t+7));
        int drc = do_display(ip, p, quiet);
        free(ex);free(byv);free(sortk); RL_DONE();
        g_tea_last_rc=ip->rc=drc;
        return cap?0:drc;
    }
    if((!strncmp(t,"return list",11) && (t[11]==0||t[11]==' ')) ||
       (!strncmp(t,"ereturn list",12) && (t[12]==0||t[12]==' '))){
        /* return list / ereturn list: the stored results, numbers first.
         * A number is kept with all its digits and shown under %18.0g,
         * sixteen digits, as a number written into a macro is (ruling
         * of 2026-12-10).  Until v1.6.83 it was shown as display shows
         * one, ten characters. */
        char pre = t[0];   /* 'r' or 'e' */
        int cnt = 0; for(MacroKV *m = ip->rret; m; m = m->next) cnt++;
        MacroKV **all = malloc((size_t)(cnt ? cnt : 1) * sizeof *all);
        { int k = cnt; for(MacroKV *m = ip->rret; m; m = m->next) all[--k] = m; }   /* oldest first */
        for(int pass = 0; pass < 2 && !quiet; pass++){
            int shown = 0;
            for(int k = 0; k < cnt; k++){
                const char *nm = all[k]->name, *v = all[k]->val;
                if(nm[0] != pre || nm[1] != '(') continue;
                char *endp = NULL; (void)strtod(v, &endp);
                int isnum = (v[0] && endp && *endp == 0) || !strcmp(v, ".");
                if(isnum != (pass == 0)) continue;
                if(!shown++) printf("\n%s:\n", pass == 0 ? "scalars" : "macros");
                if(isnum){
                    EVal ev; ev.is_str = false; ev.num = strtod(v, NULL); ev.str = NULL;
                    if(!strcmp(v, ".")) ev.num = SV_MISS;
                    char b[64];
                    if(sv_is_miss(ev.num)) value_text(&ev, b, sizeof b);
                    else stata_g0(ev.num, 18, b, sizeof b);
                    printf("%22s =  %s\n", nm, b);
                } else {
                    size_t L = strlen(v);
                    if(L >= 2 && v[0] == '"' && v[L-1] == '"') printf("%22s : %s\n", nm, v);
                    else printf("%22s : \"%s\"\n", nm, v);
                }
            }
        }
        free(all);
        free(ex);free(byv);free(sortk); RL_DONE();
        g_tea_last_rc=ip->rc=0;
        return 0;
    }
    if(!strncmp(t,"scalar ",7)){
        /* scalar [define] name = exp | scalar list | scalar drop name ...|_all */
        char *p=t+7; while(*p==' ')p++;
        int src=0;
        if(!strncmp(p,"list",4) && (p[4]==0||p[4]==' ')){
            const char *nm;
            for(int k=0; !quiet && (nm=tea_scalar_name(k))!=NULL; k++){
                double v=0; const char *sv=NULL; int kind=tea_scalar_get(nm,&v,&sv);
                if(kind==2) printf("%12s = %s\n", nm, sv);
                else { EVal ev; ev.is_str=false; ev.num=v; ev.str=NULL; char b[64]; value_text(&ev,b,sizeof b);
                       printf("%12s = %s\n", nm, b); }
            }
        } else if(!strncmp(p,"drop ",5)){
            char *q=p+5; char *sp=NULL;
            for(char *w=strtok_r(q," ",&sp); w && !src; w=strtok_r(NULL," ",&sp)){
                if(!strcmp(w,"_all")) tea_scalar_drop(NULL);
                else if(!tea_scalar_drop(w)){ ierr("scalar %s not found\n",w); src=111; }
            }
        } else {
            if(!strncmp(p,"define ",7)){ p+=7; while(*p==' ')p++; }
            char nm[128]; int n=0;
            while(*p&&*p!='='&&!isspace((unsigned char)*p)&&n<127)nm[n++]=*p++;
            nm[n]=0;
            while(*p==' ')p++;
            int okn = n>0 && n<=32 && (isalpha((unsigned char)nm[0])||nm[0]=='_');
            for(int k=0;k<n&&okn;k++) if(!(isalnum((unsigned char)nm[k])||nm[k]=='_')) okn=0;
            if(!okn || *p!='='){
                ierr("scalar: write  scalar name = expression\n"); src=198;
            } else {
                p++; while(*p==' ')p++;
                EVal v; const char *perr=NULL;
                src=eval_value(ip,p,&v,&perr);
                if(src) ierr("scalar %s: %s\n",nm,perr?perr:"bad expression");
                else {
                    tea_scalar_set(nm, v.is_str, v.is_str?0:v.num, v.is_str?v.str:NULL);
                    /* the value is also reachable as $name, as before */
                    char txt[2100];
                    if(v.is_str) value_text(&v,txt,sizeof txt); else macro_num_text(v.num,txt,sizeof txt);
                    mac_set(&ip->globals,nm,txt);
                    eval_free(&v);
                }
            }
        }
        free(ex);free(byv);free(sortk); RL_DONE();
        g_tea_last_rc=ip->rc=src;
        return cap?0:src;
    }
    if(!strcmp(t,"describe")||!strncmp(t,"describe ",9)){}

    /* build a Cmd and dispatch */
    Cmd c; memset(&c,0,sizeof c);
    c.ip=ip; c.ws=ip->ws; c.f=ip->ws->cur;
    c.byvars=byv; c.nby=nby; c.bysort=bysort;
    c.quiet = quiet;
    /* command word: alphanumerics + underscore only — stop at space OR comma */
    int ci=0; const char *cp=t;
    while(*cp&&!isspace((unsigned char)*cp)&&*cp!=','&&ci<31) c.cmd[ci++]=*cp++;
    c.cmd[ci]=0;
    while(*cp==' ')cp++;
    /* A command longer than tea can hold is an error.  It used to be cut
     * to fit without a message: `keep' with a long list of names kept
     * fewer variables than were named, and a name cut in the middle could
     * match another variable as an abbreviation. */
    if(strlen(cp) >= sizeof c.args){
        ierr("%s: the command is too long (%zu characters after the command word; tea takes %zu)\n",
             c.cmd, strlen(cp), sizeof c.args - 1);
        free(ex);free(byv);free(sortk); RL_DONE();
        g_tea_last_rc=ip->rc=198; return cap?0:198;
    }
    snprintf(c.args,sizeof c.args,"%s",cp);

    /* by: requires sorted; bysort sorts first (by all sort keys) */
    if(nby>0){
        if(bysort) frame_physical_sort(c.f,sortk,nsk,NULL);
        else {
            bool ok = c.f->nsort>=nby; if(ok)for(int k=0;k<nby;k++)if(c.f->sortvars[k]!=byv[k])ok=false;
            if(!ok){ ierr("not sorted: by needs the data sorted by its variables (sort them first, or write bysort)\n");
                free(ex);free(byv);free(sortk); RL_DONE();
                g_tea_last_rc=ip->rc=5; return cap?0:5; }
        }
    }
    cmd_split(&c);
    { extern int g_cmd_split_overflow;
      if(g_cmd_split_overflow){
        ierr("%s: the %s is too long (tea takes %zu characters)\n", c.cmd,
             g_cmd_split_overflow == 1 ? "list before `if', `in' and the comma"
             : g_cmd_split_overflow == 2 ? "if condition" : "list of options",
             sizeof c.varlist - 1);
        free(ex);free(byv);free(sortk); RL_DONE();
        g_tea_last_rc=ip->rc=198; return cap?0:198;
      } }
    int rc=cmd_dispatch(&c);
    free(ex); free(byv); free(sortk); RL_DONE();
    g_tea_last_rc=ip->rc=rc;
    if(cap){ /* capture: swallow the error, expose it via _rc only */ return 0; }
    return rc;
}

/* ---- block-aware execution over a vector of logical lines ------------- */
typedef struct { char **v; int n; } Lines;

static int exec_range(Interp *ip,Lines *L,int from,int to);

/* `exit' inside a loop ends the loop, and the line after the loop is
 * the next to run: what Stata does (run 16 of the comparison: with the
 * exit in the body, or in an `if' block in the body, the pass is not
 * finished, no further pass is begun, and the do-file goes on).  In an
 * `if' block that is in no loop, exit ends the do-file, there as here.
 * When loops are nested, exit ends them all, the outermost included,
 * and the line after the outermost runs (run 17; tea 1.6.89 had ended
 * the innermost only).  So the request is taken up by the outermost
 * loop: g_loop_depth counts the loops the current do-file is inside,
 * and a do-file run from within a loop starts its own count.
 * `exit #' with a code other than 0 ends the loops with that return
 * code, which is an error to whatever runs them.  `exit, STATA' is not
 * taken up: it leaves tea.  (Until v1.6.88 an exit in a loop ended the
 * do-file.) */
int g_loop_depth = 0;
static int loop_exit(int brc){
    if(g_loop_depth > 0) g_loop_depth--;
    if(g_loop_depth == 0 && g_exit_requested && !g_exit_all){
        int code = g_exit_code;
        g_exit_requested = 0; g_exit_code = 0;
        if(!brc && code) brc = code;
    }
    return brc;
}

/* Opening braces minus closing ones in a line, those inside "..." not
 * counted: they are text.  (Until v1.6.85 they were counted, so that
 *   display "{"
 * opened a block that nothing closed, and the rest of the do-file was
 * taken into it and not run.) */
static int brace_delta(const char *s){
    int d=0, inq=0;
    for(const char *p=s;*p;p++){
        if(*p=='"'){ inq=!inq; continue; }
        if(inq) continue;
        if(*p=='{') d++; else if(*p=='}') d--;
    }
    return d;
}

/* find matching close brace for an open at line `open` (brace count). */
static int match_brace(Lines *L,int open){
    int d=0;
    for(int i=open;i<L->n;i++){
        int inq=0;       /* a brace inside "..." is text, not a block */
        for(char *p=L->v[i];*p;p++){
            if(*p=='"'){ inq=!inq; continue; }
            if(inq) continue;
            if(*p=='{')d++; else if(*p=='}'){ d--; if(d==0)return i; } }
    }
    return -1;
}

/* evaluate an if/else-if condition (macro-expanded, variable-free scratch
 * frame).  Returns 1/0; on parse error prints and sets *err_rc. */
static const char *g_cond_kw = "if";     /* "while" when a loop asks */
static int eval_if_cond(Interp *ip, const char *cond, int *err_rc){
    /* BUG FIX: this used to evaluate against an empty scratch frame with
     * ec.N hardwired to 1 — so `if _N > 0 {` was ALWAYS true and
     * `if _N == 0 {` ALWAYS false, independent of the data.  Wrong control
     * flow, silently.  Evaluate against the active frame (like display and
     * `=expr` do), with _n=1 and _N = the real observation count, so
     * conditions like `if _N > 0` and `if x[1] == 5` mean what they say. */
    char *xc = macro_expand(ip, cond);
    { int xrc = expand_error(ip); if(xrc){ free(xc); *err_rc = xrc; return 0; } }
    Frame scratch, *f;
    if(ip && ip->ws && ip->ws->cur){ f = ip->ws->cur; }
    else { memset(&scratch,0,sizeof scratch); scratch.ts_panel=scratch.ts_time=-1; f = &scratch; }
    const char *pe; Node *a = expr_parse(xc, f, &pe); free(xc);
    if(!a){ ierr("%s: %s\n", g_cond_kw, pe);
        *err_rc = !strncmp(pe, "type mismatch", 13) ? 109 : 111; return 0; }
    EvalCtx ec={0}; ec.f=f; ec.n=1; ec.N=(long)f->nobs;
    EVal v = expr_eval(a,&ec);
    if(v.is_str){
        /* `if "abc" {': a string is not a condition (it counted as false) */
        ierr("%s: type mismatch: the condition is a string\n", g_cond_kw);
        eval_free(&v); node_free(a); *err_rc = 109; return 0;
    }
    /* true is "not 0"; a missing value is not 0 */
    int truth = sv_is_miss(v.num) || v.num!=0;
    eval_free(&v); node_free(a);
    return truth;
}

static int exec_one(Interp *ip,Lines *L,int *i){
    char *ln=L->v[*i];
    char *s=ln; while(*s==' ')s++;

    /* foreach X in/of LIST { ... } */
    if(!strncmp(s,"foreach ",8)){
        char var[64]={0}; char kind[16]={0};
        const char *r=s+8; while(*r==' ')r++;
        int n=0; while(*r&&!isspace((unsigned char)*r)&&n<63)var[n++]=*r++; var[n]=0;
        while(*r==' ')r++;
        n=0; while(*r&&!isspace((unsigned char)*r)&&n<15)kind[n++]=*r++; kind[n]=0;
        while(*r==' ')r++;
        char list[2048]; snprintf(list,sizeof list,"%s",r);
        char *brace=strchr(list,'{'); if(brace)*brace=0;
        char *xl=macro_expand(ip,list);
        { int xrc = expand_error(ip); if(xrc){ free(xl); return xrc; } }
        char **items=NULL; int ni=0;
        char *words=NULL;      /* a list to split into words: of local / global / newlist */
        if(!strcmp(kind,"of")){
            char w0[32]=""; sscanf(xl,"%31s",w0);
            const char *rest=xl+strlen(w0); while(*rest==' ')rest++;
            if(!strcmp(w0,"local") || !strcmp(w0,"loc") || !strcmp(w0,"global") || !strcmp(w0,"glo")){
                /* foreach x of local NAME: the words of the macro */
                char mn[128]=""; sscanf(rest,"%127s",mn);
                const char *mv = w0[0]=='l' ? mac_get(ip->locals,mn) : mac_get(ip->globals,mn);
                words=strdup(mv?mv:"");
            } else if(!strcmp(w0,"newlist")){
                words=strdup(rest);
            } else if(!strcmp(w0,"numlist")){
                /* 1 2 5, 1/4, 10(5)30, 4/1 */
                int bad=0; char *cp=strdup(rest), *sv3=NULL;
                for(char *tk=strtok_r(cp," ,\t",&sv3); tk && !bad; tk=strtok_r(NULL," ,\t",&sv3)){
                    double a=0,b=0,st=1; char tail=0;
                    if(sscanf(tk,"%lf(%lf)%lf%c",&a,&st,&b,&tail)==3 && st!=0){ }
                    else if(sscanf(tk,"%lf/%lf%c",&a,&b,&tail)==2){ st = b>=a ? 1 : -1; }
                    else if(sscanf(tk,"%lf%c",&a,&tail)==1){ b=a; st=1; }
                    else { bad=1; break; }
                    for(double x=a; (st>0 ? x<=b+1e-9 : x>=b-1e-9) && ni<1000000; x+=st){
                        char nb[40]; snprintf(nb,sizeof nb,"%.10g",x);
                        items=realloc(items,(ni+1)*sizeof(char*)); items[ni++]=strdup(nb); }
                }
                free(cp);
                if(bad){
                    fprintf(stderr,"foreach: numlist %s: use numbers, a/b or a(step)b\n",rest);
                    for(int k=0;k<ni;k++)free(items[k]); free(items); free(xl);
                    g_tea_last_rc=ip->rc=121; return 121; }
            } else if(strcmp(w0,"varlist") && strcmp(w0,"var")){
                /* SILENT NO-OP GUARD: `of local', `of numlist' used to fall
                 * into the varlist branch below, find no variables and run
                 * the body zero times without a word */
                fprintf(stderr,"foreach: `of %s' is not one of local, global, varlist, newlist, numlist\n",w0);
                free(xl); g_tea_last_rc=ip->rc=198; return 198;
            }
        }
        if(words){
            for(const char *q=words; *q; ){
                while(*q==' '||*q=='\t') q++;
                if(!*q) break;
                const char *b0, *e0;
                if(*q=='"'){ b0=++q; while(*q && *q!='"') q++; e0=q; if(*q=='"') q++; }
                else { b0=q; while(*q && *q!=' ' && *q!='\t') q++; e0=q; }
                items=realloc(items,(ni+1)*sizeof(char*));
                items[ni]=malloc((size_t)(e0-b0)+1);
                memcpy(items[ni],b0,(size_t)(e0-b0)); items[ni][e0-b0]=0; ni++;
            }
            free(words);
        } else if(!strcmp(kind,"of") && !strncmp(xl,"numlist",7)){
            /* done above */
        } else if(!strcmp(kind,"of")){
            char *sp=xl; char w[32]; sscanf(sp,"%31s",w); sp+=strlen(w); while(*sp==' ')sp++;
            int *vs=NULL,nv=varlist_expand(ip->ws->cur,sp,&vs);
            /* SILENT NO-OP GUARD: an unknown variable makes varlist_expand
             * return -1; treating that as an empty list executes the loop
             * body ZERO times with no error — renames etc. silently don't
             * happen and the script fails much later with a misleading
             * message.  Fail loud, here, with the offending varlist. */
            if(nv<0){
                for(char *tz=sp+strlen(sp); tz>sp && tz[-1]==' '; ) *--tz=0;
                fprintf(stderr,"foreach: varlist %s: variable not found\n",sp);
                free(xl);
                g_tea_last_rc=ip->rc=111;
                return 111;
            }
            for(int k=0;k<nv;k++){ items=realloc(items,(ni+1)*sizeof(char*)); items[ni++]=strdup(ip->ws->cur->vars[vs[k]].name); }
            free(vs);
        } else if(strcmp(kind,"in")){
            fprintf(stderr,"foreach: expected `in' or `of' after the loop variable, not `%s'\n",kind);
            free(xl); g_tea_last_rc=ip->rc=198; return 198;
        } else { /* in: literal list; a "quoted string" is one element */
            for(const char *q=xl; *q; ){
                while(*q==' '||*q=='\t') q++;
                if(!*q) break;
                const char *b0, *e0;
                if(*q=='"'){ b0=++q; while(*q && *q!='"') q++; e0=q; if(*q=='"') q++; }
                else { b0=q; while(*q && *q!=' ' && *q!='\t') q++; e0=q; }
                items=realloc(items,(ni+1)*sizeof(char*));
                items[ni]=malloc((size_t)(e0-b0)+1);
                memcpy(items[ni],b0,(size_t)(e0-b0)); items[ni][e0-b0]=0; ni++;
            }
        }
        free(xl);
        int open=*i; int close=match_brace(L,open); if(close<0){fprintf(stderr,"unbalanced {\n");return 199;}
        int brc=0;
        g_loop_depth++;
        for(int it=0;it<ni && brc==0 && !g_exit_requested;it++){
            mac_set(&ip->locals,var,items[it]);
            brc=exec_range(ip,L,open+1,close-1);
        }
        for(int k=0;k<ni;k++)free(items[k]); free(items);
        *i=close; return loop_exit(brc);
    }
    /* forvalues i = a/b  or  a(step)b { } */
    if(!strncmp(s,"forvalues ",10)||!strncmp(s,"forv ",5)){
        char *p=s+(s[4]==' '?5:10); while(*p==' ')p++;
        char var[64]; int n=0; while(*p&&*p!='='&&!isspace((unsigned char)*p))var[n++]=*p++; var[n]=0;
        while(*p==' '||*p=='=')p++;
        /* the range may contain macros — `forvalues i = 1/\`=_N''` is the
         * standard Stata idiom — so expand before parsing.  Strip the
         * opening brace first (it isn't part of the range). */
        char rng[256]; snprintf(rng,sizeof rng,"%.*s",(int)(strchr(p,'{')?strchr(p,'{')-p:(long)strlen(p)),p);
        char *xr = macro_expand(ip,rng);
        { int xrc = expand_error(ip); if(xrc){ free(xr); return xrc; } }
        double a=0,b=0,step=1; int nparsed;
        if(strchr(xr,'(')) nparsed = (sscanf(xr,"%lf(%lf)%lf",&a,&step,&b)==3);
        else               nparsed = (sscanf(xr,"%lf/%lf",&a,&b)==2);
        if(!nparsed || step==0){
            /* SILENT NO-OP GUARD: an unparseable range used to run the
             * body ZERO times with no error.  Fail loud. */
            for(char *tz=xr+strlen(xr); tz>xr && (tz[-1]==' '||tz[-1]=='\t'); ) *--tz=0;
            fprintf(stderr,"forvalues: cannot parse range `%s' (want a/b or a(step)b)\n",xr);
            free(xr); g_tea_last_rc=ip->rc=198; return 198;
        }
        free(xr);
        int open=*i,close=match_brace(L,open); if(close<0){fprintf(stderr,"unbalanced {\n");return 199;}
        int brc=0;
        g_loop_depth++;
        for(double x=a;((step>0)?x<=b+1e-9:x>=b-1e-9) && brc==0 && !g_exit_requested;x+=step){
            char vb[32]; if(x==(long long)x)snprintf(vb,sizeof vb,"%lld",(long long)x);else snprintf(vb,sizeof vb,"%g",x);
            mac_set(&ip->locals,var,vb);
            brc=exec_range(ip,L,open+1,close-1);
        }
        *i=close; return loop_exit(brc);
    }
    /* while exp { ... }: the condition is expanded and evaluated before
     * every pass, as an `if' block's is (v1.6.88; help had listed the
     * statement while tea did not have it). */
    if(!strncmp(s,"while ",6)){
        char *brace=strchr(s,'{');
        if(!brace){
            fprintf(stderr,"while: the condition is followed by { on the same line:\n"
                           "           while `i' < 10 {\n");
            g_tea_last_rc=ip->rc=198; return 198;
        }
        char cond[1024]; snprintf(cond,sizeof cond,"%.*s",(int)(brace-(s+6)),s+6);
        int open=*i,close=match_brace(L,open); if(close<0){fprintf(stderr,"unbalanced {\n");return 199;}
        int brc=0;
        g_loop_depth++;
        while(brc==0 && !g_exit_requested){
            /* Break (the GUI's button, Ctrl-C): a loop whose body is
             * empty or never errs would otherwise have no way out */
            if(g_tea_interrupt){
                g_tea_interrupt=0;
                fprintf(stderr,"--Break--\n");
                g_tea_last_rc=ip->rc=1; brc=1; break;
            }
            int erc=0;
            g_cond_kw="while";
            int truth=eval_if_cond(ip,cond,&erc);
            g_cond_kw="if";
            if(erc){ brc=erc; break; }
            if(!truth) break;
            brc=exec_range(ip,L,open+1,close-1);
        }
        *i=close; return loop_exit(brc);
    }
    /* if (cond) { } [else if (cond) { }]* [else { }] — also single-line */
    /* quietly { ... } / capture { ... } / noisily { ... } block forms.
     * The prefix machinery in run_line handles `quietly CMD`; a prefix
     * chain ending in a bare `{` is a BLOCK and must be handled here,
     * where the brace-matched line range is visible.  Prefixes chain:
     * `capture quietly { ... }` works. */
    {
        const char *r=s; int bcap=0,bmute=0,bquiet=0,bnoisy=0,any=0;
        for(;;){
            if(!strncmp(r,"capture ",8)||!strncmp(r,"cap ",4)){ bcap=1; bmute=1; r+=(r[3]==' '?4:8); any=1; }
            else if(!strncmp(r,"quietly ",8)||!strncmp(r,"qui ",4)){ bquiet=1; bnoisy=0; r+=(r[3]==' '?4:8); any=1; }
            else if(!strncmp(r,"noisily ",8)||!strncmp(r,"noi ",4)){ bnoisy=1; bquiet=0; bmute=0; r+=(r[3]==' '?4:8); any=1; }
            else break;
            while(*r==' ')r++;
        }
        if(any && r[0]=='{'){
            const char *r2=r+1; while(*r2==' ')r2++;
            if(!*r2){
                int open=*i, close=match_brace(L,open); if(close<0) return 199;
                int savq = ip->quiet;
                if(bquiet) ip->quiet=1;
                if(bnoisy) ip->quiet=0;
                int mfd[2]={-1,-1};
                if(bcap) g_tea_last_rc=0;
                if(bmute) mute_begin(mfd);
                int brc = exec_range(ip,L,open+1,close-1);
                if(bmute) mute_end(mfd);
                if(bcap && brc>0){ g_tea_last_rc=ip->rc=brc; brc=0; }
                ip->quiet = savq;
                *i=close; return brc;
            }
        }
    }
    if(!strncmp(s,"if ",3) && (strchr(s,'{')||1)){
        char *brace=strchr(s,'{');
        char cond[1024];
        if(brace){ snprintf(cond,sizeof cond,"%.*s",(int)(brace-(s+3)),s+3); }
        else { snprintf(cond,sizeof cond,"%s",s+3); }
        if(brace){
            int erc=0;
            int truth = eval_if_cond(ip, cond, &erc); if(erc) return erc;
            int open=*i, close=match_brace(L,open); if(close<0) return 199;
            int last=close, brc=0, done=0;
            if(truth){ brc=exec_range(ip,L,open+1,close-1); done=1; }
            /* walk the chain: } else if (c) { ... } else { ... } */
            while(close+1 < L->n){
                char *e=L->v[close+1]; while(*e==' ')e++;
                if(strncmp(e,"else",4) || (e[4] && e[4]!=' ' && e[4]!='{')) break;
                int eo=close+1, ec2=match_brace(L,eo); if(ec2<0) return 199;
                last=ec2;
                e+=4; while(*e==' ')e++;
                if(!strncmp(e,"if ",3)){
                    char *b2=strchr(e,'{'); if(!b2) break;
                    char c2[1024]; snprintf(c2,sizeof c2,"%.*s",(int)(b2-(e+3)),e+3);
                    if(!done){
                        int t2 = eval_if_cond(ip, c2, &erc); if(erc) return erc;
                        if(t2){ brc=exec_range(ip,L,eo+1,ec2-1); done=1; }
                    }
                } else {
                    if(!done){ brc=exec_range(ip,L,eo+1,ec2-1); done=1; }
                }
                close=ec2;
            }
            *i=last; return brc;
        } else {
            int erc=0;
            /* single-line form: `if EXPR COMMAND ...`.  Stata finds the
             * boundary itself; we take the LONGEST token prefix that parses
             * as an expression — `if x > 1 drop ...` splits after `1`,
             * `if _rc ssc install ...` splits after `_rc`. */
            char work[1024]; snprintf(work,sizeof work,"%s",cond);
            char *tok[64]; int nt=0;
            for(char *t=strtok(work," "); t && nt<64; t=strtok(NULL," ")) tok[nt++]=t;
            int split = nt;               /* default: whole thing is the expr */
            char trycond[1024];
            for(int k=nt; k>=1; k--){
                size_t w=0; trycond[0]=0;
                for(int j=0;j<k;j++) w+=(size_t)snprintf(trycond+w,sizeof trycond-w,"%s%s",j?" ":"",tok[j]);
                char *xc2 = macro_expand(ip,trycond);
                g_expand_err[0] = 0;      /* a trial reading: the real one reports */
                Frame sc2; memset(&sc2,0,sizeof sc2); sc2.ts_panel=sc2.ts_time=-1;
                const char *pe2; Node *a2 = expr_parse(xc2,&sc2,&pe2); free(xc2);
                if(a2){ node_free(a2); split=k; break; }
            }
            if(split==nt && nt>0){
                int truth = eval_if_cond(ip, cond, &erc); if(erc) return erc;
                (void)truth;              /* condition with no command: no-op */
                return 0;
            }
            { size_t w=0; trycond[0]=0;
              for(int j=0;j<split;j++) w+=(size_t)snprintf(trycond+w,sizeof trycond-w,"%s%s",j?" ":"",tok[j]); }
            int truth = eval_if_cond(ip, trycond, &erc); if(erc) return erc;
            if(truth){
                /* command = original text after the split tokens */
                const char *body = cond;
                for(int j=0;j<split;j++){ while(*body==' ')body++; while(*body&&*body!=' ')body++; }
                while(*body==' ')body++;
                char cmdline[1024]; snprintf(cmdline,sizeof cmdline,"%s",body);
                return run_line(ip, cmdline);
            }
            return 0;
        }
    }
    if(!strcmp(s,"}")||!strcmp(s,"{")) return 0;
    return run_line(ip,s);
}

static int exec_range(Interp *ip,Lines *L,int from,int to){
    for(int i=from;i<=to && i<L->n;i++){
        int rc=exec_one(ip,L,&i);
        if(rc>0) return rc;   /* abort the do-file on any error */
        /* `exit' inside a block: nothing after it runs.  (Until v1.6.85
         * the rest of the block ran, a loop went on to its end, and the
         * line after the block ran too.) */
        if(g_exit_requested) return 0;
    }
    return 0;
}

/* split a raw stream into logical lines: strip comments, join /// */
static void add_line(Lines *L,const char *s){
    while(*s==' '||*s=='\t')s++;
    L->v=realloc(L->v,(L->n+1)*sizeof(char*)); L->v[L->n++]=strdup(s);
}
/* --------------- readline-backed interactive line reader -------------- */
#ifdef __EMSCRIPTEN__
/* No terminal, no readline in the browser build: the xterm.js front-end
 * drives tea_session_feed() directly.  Keep run_stream() linkable with a
 * plain-fgets reader and no-op setup/teardown. */
static void rl_setup(Workspace *ws){ (void)ws; }
static void rl_teardown(void){}
static char *read_one_line(FILE *in, bool interactive, const char *prompt){
    (void)interactive; (void)prompt;
    char buf[8192];
    if(!fgets(buf,sizeof buf,in)) return NULL;
    size_t n=strlen(buf); while(n&&(buf[n-1]=='\n'||buf[n-1]=='\r'))buf[--n]=0;
    return strdup(buf);
}
#else
#include <readline/readline.h>
#include <readline/history.h>

/* command names come from the real dispatch table via tea_cmd_name()
 * (interp.h): no local redeclaration of TABLE, so this file cannot hold
 * a stale copy of Disp's layout — redeclaring it with a 4-field shadow
 * struct is exactly what segfaulted every command-position TAB after
 * Disp grew its 5th field. */

/* completion needs access to the workspace for variable names */
static Workspace *g_compl_ws = NULL;

static char *cmd_generator(const char *text, int state){
    static int i; static size_t len;
    if(!state){ i=0; len=strlen(text); }
    const char *n;
    while((n = tea_cmd_name(i)) != NULL){
        i++;
        if(!strncmp(n,text,len)) return strdup(n);
    }
    return NULL;
}
static char *var_generator(const char *text, int state){
    static int i; static size_t len;
    if(!state){ i=0; len=strlen(text); }
    if(!g_compl_ws || !g_compl_ws->cur) return NULL;
    Frame *f=g_compl_ws->cur;
    while(i<f->nvar){
        const char *n=f->vars[i++].name;
        if(!strncmp(n,text,len)) return strdup(n);
    }
    return NULL;
}
static char **tea_completer(const char *text, int start, int end){
    (void)end;
    rl_attempted_completion_over = 1;
    const char *L = rl_line_buffer;

    /* leftmost non-blank index of the line */
    int lhs = 0; while(L[lhs]==' '||L[lhs]=='\t') lhs++;

    /* shell escape: !cmd ... → defer to readline's filename completion */
    if(L[lhs]=='!'){
        /* the first word after ! is the command name; everything after is args.
         * For both, filename completion is the right default. */
        rl_attempted_completion_over = 0;
        return NULL;
    }

    /* find the first word of the line */
    int w1s=lhs, w1e=lhs;
    while(L[w1e] && !isspace((unsigned char)L[w1e])) w1e++;
    char w1[32]={0};
    int wl = w1e-w1s; if(wl>31) wl=31;
    memcpy(w1, L+w1s, wl);

    /* command position: nothing before us (start at lhs) */
    if(start==lhs)
        return rl_completion_matches(text,cmd_generator);

    /* second word of 'help' / 'shell' completes commands / filenames */
    if(!strcmp(w1,"help"))  return rl_completion_matches(text,cmd_generator);
    if(!strcmp(w1,"shell")){ rl_attempted_completion_over=0; return NULL; }

    /* filename positions: anywhere following 'using', or as 1st arg of cd/
     * save/use/log, or after 'log using'. */
    /* scan tokens up to 'start' to see what immediately precedes us */
    char prev[64]={0}, prev2[64]={0};
    int p=lhs;
    while(p<start){
        while(p<start && isspace((unsigned char)L[p])) p++;
        int ws=p; while(p<start && !isspace((unsigned char)L[p])) p++;
        if(ws<p){ snprintf(prev2,sizeof prev2,"%s",prev);
                  int n=p-ws; if(n>63)n=63;
                  memcpy(prev,L+ws,n); prev[n]=0; }
    }
    int is_filename_pos = 0;
    if(!strcmp(prev,"using"))             is_filename_pos = 1;
    if(!strcmp(prev2,"log") && !strcmp(prev,"using")) is_filename_pos=1;
    if(!strcmp(w1,"cd"))                  is_filename_pos = 1;
    if((!strcmp(w1,"save")||!strcmp(w1,"use")) && start==w1e+1) is_filename_pos=1;
    /* import excel|delimited|ods using FILE — 'using' check above covers it */

    if(is_filename_pos){
        rl_attempted_completion_over = 0;          /* let readline do filenames */
        return NULL;
    }

    /* default: variable names of the current frame */
    return rl_completion_matches(text,var_generator);
}

static char *history_path(void){
    static char p[1024]; const char *h=getenv("HOME");
    snprintf(p,sizeof p,"%s/.tea_history", h?h:".");
    return p;
}

static void rl_setup(Workspace *ws){
    rl_readline_name = "tea";
    rl_attempted_completion_function = tea_completer;
    rl_basic_word_break_characters = " \t\n\"\\'`@$><=;|&{(,";
    g_compl_ws = ws;
    using_history();
    read_history(history_path());
    stifle_history(2000);
}
static void rl_teardown(void){
    write_history(history_path());
    history_truncate_file(history_path(),2000);
}

/* read one logical input line.  In interactive mode uses readline with the
 * given prompt; otherwise fgets.  Returns malloc'd string (caller frees)
 * or NULL on EOF. */
static char *read_one_line(FILE *in, bool interactive, const char *prompt){
    if(interactive){
        char *s = readline(prompt);
        if(!s) return NULL;
        if(*s) add_history(s);
        return s;
    }
    char buf[8192];
    if(!fgets(buf,sizeof buf,in)) return NULL;
    size_t n=strlen(buf); while(n&&(buf[n-1]=='\n'||buf[n-1]=='\r'))buf[--n]=0;
    return strdup(buf);
}
#endif /* !__EMSCRIPTEN__ */

/* ---- push-mode session --------------------------------------------------
 * The old run_stream() loop body, inverted into a state machine so that a
 * non-blocking front-end (browser/WASM, or any embedding) can feed lines
 * one at a time.  Behavior is a faithful port:
 *   - `#delimit ;` owns its physical line and resets the accumulator
 *   - `//` comments strip, `///` continues, leading `*` skips the line
 *   - `{`-blocks accumulate physical lines verbatim until braces balance
 *   - block execution results never abort a do-file (historical behavior)
 *   - at EOF an unterminated block executes as-is; partial statements drop
 */
struct TeaSession {
    Interp *ip;
    bool    interactive;
    char    acc[16384];
    int     inblk;
    bool    in_block;    /* accumulating a {...} block into L */
    char    delim;       /* '\n' or ';' under #delimit */
    bool    pending;     /* block balanced; held in case `else` follows */
    int     cdepth;      /* block-comment nesting depth */
    char    cjoin[16384];/* pre-comment fragment awaiting the closing */
    int     star_cont;   /* a * comment line ended in ///: the next line belongs to it */
    char    bcont[16384];/* inside a block: a line that ended in ///, waiting
                          * for the line that continues it */
    char    bdel[16384]; /* inside a block under #delimit ; : text waiting for its ; */
    Lines   L;
    /* input: the lines up to `end' are data, not commands */
    bool    input_mode;
    char   *input_hdr;   /* the input line, macros expanded */
    bool    input_cap;   /* capture input ...: no message, _rc set, the do-file goes on */
    bool    input_noisy; /* capture noisily: the message is shown */
    long    input_want;  /* rows after which input ends by itself; 0: at `end' */
    Lines   input_rows;
    int     input_line;  /* do-file line of the input command */
};

void interp_hist_add(Interp *ip, const char *line){
    if(!line || !*line) return;
    if(ip->nhist && !strcmp(ip->hist[ip->nhist-1], line)) return; /* dedupe runs */
    if(ip->nhist == ip->histcap){
        ip->histcap = ip->histcap ? ip->histcap*2 : 64;
        ip->hist = realloc(ip->hist, (size_t)ip->histcap * sizeof(char*));
    }
    ip->hist[ip->nhist++] = strdup(line);
}

TeaSession *tea_session_new(Interp *ip, bool interactive){
    TeaSession *s = calloc(1, sizeof *s);
    if(!s) return NULL;
    s->ip = ip; s->interactive = interactive; s->delim = '\n';
    return s;
}

static int session_run_block_rc(TeaSession *s){
    /* echo every line of the block to log (Stata's behavior) */
    for(int z=0;z<s->L.n;z++) tea_log_command(s->L.v[z]);
    if(s->interactive)
        for(int z=0;z<s->L.n;z++) interp_hist_add(s->ip, s->L.v[z]);
    int idx=0; int rc=exec_one(s->ip,&s->L,&idx);
    for(int z=0;z<s->L.n;z++)free(s->L.v[z]); free(s->L.v);
    s->L.v=NULL; s->L.n=0;
    s->in_block=false; s->inblk=0;
    return rc;
}

/* does the line carry a /// (a blank before it, or at the very start)? */
static int line_has_cont(const char *raw){
    for(int k = 0; raw[k]; k++)
        if(raw[k]=='/' && raw[k+1]=='/' && raw[k+2]=='/' && (k==0 || raw[k-1]==' ' || raw[k-1]=='\t')) return 1;
    return 0;
}

/* A statement written over several lines under #delimit ; is one line
 * to the command that reads it: the tabs and line ends within it, when
 * not in a string, become spaces.  (Until v1.6.105 they stayed, and an
 * option that began a continuation line after a tab was not seen:
 * sspace ..., <newline><tab>constraints(1/7) ran without its constraints
 * and was then refused for an option it did not know.) */
static void delimit_one_line(char *z){
    int q = 0;
    for(; *z; z++){
        if(*z == '"') q = !q;
        else if(!q && (*z == '\t' || *z == '\n' || *z == '\r')) *z = ' ';
    }
}

int tea_session_feed(TeaSession *s, const char *raw, bool *need_more){
    /* a line that begins outside any block is outside any loop of this
     * do-file: start the count again, in case an abort left it raised */
    if(!s->in_block && !s->pending) g_loop_depth = 0;
    /* input: every line is a row of data until one says end */
    if(s->input_mode){
        const char *t=raw; while(*t==' '||*t=='\t')t++;
        size_t tl=strlen(t); while(tl && (t[tl-1]==' '||t[tl-1]=='\t'||t[tl-1]=='\r'||t[tl-1]=='\n')) tl--;
        bool is_end = (tl==3 && !strncmp(t,"end",3));
        if(!is_end && tl>0) add_line(&s->input_rows, raw);
        /* the rows run to `end', or, when new variables go beside the
         * rows there are, to one row for each of them */
        if(is_end || (s->input_want>0 && s->input_rows.n>=s->input_want)){
            extern int tea_input_finish(Interp *ip, const char *header, char **rows, int n, int first_line);
            int mfd[2]; bool mute = s->input_cap && !s->input_noisy;
            if(mute) mute_begin(mfd);
            int rc=tea_input_finish(s->ip, s->input_hdr, s->input_rows.v, s->input_rows.n, s->input_line);
            if(mute) mute_end(mfd);
            for(int z=0;z<s->input_rows.n;z++) free(s->input_rows.v[z]);
            free(s->input_rows.v); s->input_rows.v=NULL; s->input_rows.n=0;
            free(s->input_hdr); s->input_hdr=NULL; s->input_mode=false;
            g_tea_last_rc = s->ip->rc = rc;
            if(need_more)*need_more=false;
            return (rc>0 && !s->interactive && !s->input_cap) ? rc : 0;
        }
        if(need_more)*need_more=true;
        return 0;
    }
    /* ---- block comments (slash-star ... star-slash; nesting) --------------
     * Text inside is removed; a comment spanning lines JOINS the code
     * before the opener with the code after the closer (Stata's old-style
     * line continuation).  Runs first so every later stage — blocks,
     * #delimit, history — sees comment-free input. */
    char _cstrip[16384]; size_t _cw = 0;
    {
        const char *p = raw;
        while(*p && _cw < sizeof _cstrip - 1){
            if(s->cdepth == 0){
                if(p[0]=='/' && p[1]=='*'){ s->cdepth = 1; p += 2; continue; }
                _cstrip[_cw++] = *p++;
            } else {
                if(p[0]=='/' && p[1]=='*'){ s->cdepth++; p += 2; continue; }
                if(p[0]=='*' && p[1]=='/'){ s->cdepth--; p += 2; continue; }
                p++;
            }
        }
        _cstrip[_cw] = 0;
        if(s->cdepth > 0){
            /* unterminated on this line: stash any code fragment, ask for more */
            size_t have = strlen(s->cjoin);
            snprintf(s->cjoin + have, sizeof s->cjoin - have, "%s", _cstrip);
            if(need_more) *need_more = true;
            return 0;
        }
        if(s->cjoin[0]){
            char joined[16384];
            snprintf(joined, sizeof joined, "%s%s", s->cjoin, _cstrip);
            s->cjoin[0] = 0;
            snprintf(_cstrip, sizeof _cstrip, "%s", joined);
        }
        raw = _cstrip;
    }

    if(need_more) *need_more = false;

    /* A comment line (first character *) that has /// on it runs on into
     * the next line, as any line does: the next line is comment too.
     * Stata reads it so (run 11 of the comparison: a comment with /// in
     * it took the `foreach' line after it); until v1.6.79 tea ended the
     * comment at the end of its line. */
    if(s->star_cont){
        /* Say so, unless the line taken is blank or a comment itself: a
         * command lost this way gives no other sign (the mark in a
         * comment of compare.do cost run 11 its last two blocks). */
        { const char *cs = raw; while(*cs==' '||*cs=='\t') cs++;
          if(*cs && *cs != '*' && !(cs[0]=='/' && cs[1]=='/')){
              char shown[64]; snprintf(shown, sizeof shown, "%.60s", cs);
              { char *e = shown + strlen(shown); while(e > shown && (e[-1]==' '||e[-1]=='\t'||e[-1]=='\r')) *--e = 0; }
              if(g_current_line) fprintf(stderr, "line %d: ", g_current_line);
              fprintf(stderr, "warning: this line is part of the comment before it, which has /// on it,\n"
                              "    and is not run:  %s%s\n", shown, strlen(cs) > 60 ? "..." : "");
          } }
        s->star_cont = line_has_cont(raw);
        if(need_more) *need_more = (s->in_block || s->pending || s->acc[0] != 0);
        return 0;
    }

    /* block-accumulation mode: lines are taken verbatim (no // stripping,
     * no continuation), exactly as the old nested read loop did */
    /* a balanced block is HELD one line: if the next line begins with
     * `else`, it belongs to the same if-statement and accumulation
     * continues (covers else-if chains); anything else flushes the held
     * block first, then the new line is processed normally */
    if(s->pending){
        const char *cs=raw; while(*cs==' ')cs++;
        if(!strncmp(cs,"else",4) && (cs[4]==0||cs[4]==' '||cs[4]=='{')){
            s->pending=false;
            s->inblk += brace_delta(raw);
            add_line(&s->L,raw);
            if(s->inblk>0){ s->in_block=true; if(need_more)*need_more=true; return 0; }
            s->pending=true;       /* balanced again: another else may follow */
            if(need_more)*need_more=true;
            return 0;
        }
        s->pending=false; s->in_block=false;
        int hrc=session_run_block_rc(s);
        if(hrc>0 && !s->interactive) return hrc;
        if(g_exit_requested) return 0;      /* the block said exit */
        /* fall through: process `raw` as a fresh line */
    }

    if(s->in_block){
        const char *cs=raw; while(*cs==' ')cs++;
        if(*cs=='*' && !s->bcont[0]){
            s->star_cont = line_has_cont(raw);
            if(need_more)*need_more=true; return 0; }
        /* A line ending in /// continues on the next one, inside a block as
         * outside.  Until v1.6.78 the lines of a block were taken as they
         * stood, so
         *     if _rc {
         *       import excel "f.xlsx", ///
         *         sheet("Data") firstrow clear
         *     }
         * ran `import excel "f.xlsx", ///' and then a line of options.
         * The // comment goes here too, so that a brace in a comment is
         * not counted. */
        char bl[16384]; int bi=0, binq=0, bcontd=0;
        for(int k=0; raw[k] && bi<(int)sizeof bl-1; k++){
            if(raw[k]=='"') binq=!binq;
            if(!binq && raw[k]=='/' && raw[k+1]=='/' && (k==0 || raw[k-1]==' ' || raw[k-1]=='\t')){
                if(raw[k+2]=='/') bcontd=1;
                break;
            }
            bl[bi++]=raw[k];
        }
        bl[bi]=0;
        if(bcontd){
            size_t have=strlen(s->bcont);
            snprintf(s->bcont+have, sizeof s->bcont-have, "%s%s", have?" ":"", bl);
            if(need_more)*need_more=true;
            return 0;
        }
        if(s->bcont[0]){
            char joined[16384];
            snprintf(joined, sizeof joined, "%s %s", s->bcont, bl);
            s->bcont[0]=0;
            snprintf(bl, sizeof bl, "%s", joined);
        }
        raw = bl;
        /* #delimit inside a block (a loop that holds a long command
         * written over several lines and ended by ;).  Until v1.6.104 the
         * directive was only read outside blocks; inside one it was run
         * as a command and stopped the do-file. */
        { const char *ds=raw; while(*ds==' '||*ds=='\t')ds++;
          if(!strncmp(ds,"#delimit",8)){
              while(*ds&&!isspace((unsigned char)*ds))ds++;
              while(*ds==' '||*ds=='\t')ds++;
              s->delim = (*ds==';') ? ';' : '\n';
              /* text left without its ; when the mode ends is a statement */
              if(s->delim=='\n' && s->bdel[0]){
                  const char *lt=s->bdel; while(*lt==' '||*lt=='\t')lt++;
                  if(*lt){ s->inblk += brace_delta(lt); add_line(&s->L,lt); }
                  s->bdel[0]=0;
              }
              if(need_more)*need_more=true;
              return 0;
          } }
        if(s->delim==';'){
            size_t have=strlen(s->bdel);
            snprintf(s->bdel+have, sizeof s->bdel-have, "%s%s", have?" ":"", raw);
            for(;;){
                char *semi=NULL; int q2=0;
                for(char *z=s->bdel; *z; z++){ if(*z=='"') q2=!q2; else if(*z==';' && !q2){ semi=z; break; } }
                if(!semi) break;
                *semi=0;
                delimit_one_line(s->bdel);
                const char *st=s->bdel; while(*st==' '||*st=='\t')st++;
                if(*st){ s->inblk += brace_delta(st); add_line(&s->L,st); }
                memmove(s->bdel, semi+1, strlen(semi+1)+1);
            }
            /* a closing brace needs no ; */
            { const char *lt=s->bdel; while(*lt==' '||*lt=='\t')lt++;
              if(lt[0]=='}' ){ s->inblk += brace_delta(lt); add_line(&s->L,lt); s->bdel[0]=0; } }
            if(s->inblk>0){ if(need_more)*need_more=true; return 0; }
            s->in_block=false; s->pending=true;
            if(need_more)*need_more=true;
            return 0;
        }
        s->inblk += brace_delta(raw);
        add_line(&s->L,raw);
        if(s->inblk>0){ if(need_more)*need_more=true; return 0; }
        s->in_block=false; s->pending=true;   /* hold for possible else */
        if(need_more)*need_more=true;
        return 0;
    }

    /* #delimit directive — owns the whole physical line */
    { const char *cs=raw; while(*cs==' '||*cs=='\t')cs++;
      if(!strncmp(cs,"#delimit",8)){
          while(*cs&&!isspace((unsigned char)*cs))cs++;
          while(*cs==' '||*cs=='\t')cs++;
          s->delim = (*cs==';') ? ';' : '\n';
          s->acc[0]=0;
          return 0;
      } }

    /* strip // and * comments (not inside quotes) */
    char clean[8192]; int ci=0,inq=0; int saw_cont=0;
    for(int k=0;raw[k] && ci<(int)sizeof clean-1;k++){
        if(raw[k]=='"')inq=!inq;
        if(!inq&&raw[k]=='/'&&raw[k+1]=='/'){
            if(raw[k+2]=='/'){ saw_cont=1; break; }
            break;
        }
        clean[ci++]=raw[k];
    }
    clean[ci]=0;
    /* a line that starts with * is a comment, unless it continues the
     * line before (`gen y = a ///' then `* b' is a product; that second
     * line used to be dropped as a comment) */
    { const char *cs=clean; while(*cs==' '||*cs=='\t')cs++;
      if(*cs=='*' && !s->acc[0]){
          s->star_cont = saw_cont;
          if(need_more)*need_more=false; return 0; } }
    if(saw_cont){
        if(s->acc[0]) strncat(s->acc,clean,sizeof s->acc-strlen(s->acc)-1);
        else snprintf(s->acc,sizeof s->acc,"%s",clean);
        if(need_more)*need_more=true;
        return 0;
    }
    if(s->acc[0]){ strncat(s->acc," ",sizeof s->acc-strlen(s->acc)-1);
                   strncat(s->acc,clean,sizeof s->acc-strlen(s->acc)-1); }
    else snprintf(s->acc,sizeof s->acc,"%s",clean);
    s->inblk += brace_delta(s->acc);

    /* Under '#delimit ;' a statement ends at ';', not at newline. */
    if(s->delim==';' && s->inblk<=0 && !strchr(s->acc,';')){
        if(need_more)*need_more=true;
        return 0;
    }

    if(s->inblk>0){
        char buf[16384]; snprintf(buf,sizeof buf,"%s",s->acc); s->acc[0]=0;
        add_line(&s->L,buf);
        s->in_block=true;
        if(need_more)*need_more=true;
        return 0;
    }

    /* In ';' mode, split acc on ';' and execute each segment */
    if(s->delim==';'){
        char *p = s->acc;
        while(p && *p){
            char *semi = strchr(p,';');
            if(!semi) break;
            *semi = 0;
            delimit_one_line(p);
            char *seg = p; while(*seg==' '||*seg=='\t')seg++;
            if(*seg){ tea_log_command(seg); add_line(&s->L,seg);
                if(s->interactive) interp_hist_add(s->ip, s->L.v[s->L.n-1]);
                int idx=s->L.n-1; int rc=exec_one(s->ip,&s->L,&idx);
                for(int z=0;z<s->L.n;z++)free(s->L.v[z]); free(s->L.v);
                s->L.v=NULL; s->L.n=0;
                if(rc>0 && !s->interactive){ s->acc[0]=0; return rc; }
            }
            p = semi+1;
        }
        /* leftover after last ';' becomes next statement's prefix */
        if(p && *p){ memmove(s->acc,p,strlen(p)+1); } else s->acc[0]=0;
        if(need_more)*need_more=(s->acc[0]!=0);
        return 0;
    }

    /* input [type] var ...: the rows that follow are read as data */
    { const char *t=s->acc; while(*t==' '||*t=='\t')t++;
      bool icap=false, inoisy=false;
      for(;;){                         /* capture, noisily, quietly in front */
          static const char *const pre[]={"capture","cap","noisily","noi","n","quietly","qui",NULL};
          int hit=0;
          for(int k=0;pre[k];k++){
              size_t pl=strlen(pre[k]);
              if(!strncmp(t,pre[k],pl) && (t[pl]==' '||t[pl]=='\t')){
                  if(pre[k][0]=='c') icap=true;
                  if(pre[k][0]=='n') inoisy=true;
                  t+=pl; while(*t==' '||*t=='\t')t++; hit=1; break;
              }
          }
          if(!hit) break;
      }
      if(!strncmp(t,"input",5) && (t[5]==0 || t[5]==' ' || t[5]=='\t')){
          tea_log_command(s->acc);
          extern int tea_input_begin(Interp *ip, const char *header, long *rows_wanted);
          char *hdr = macro_expand(s->ip, t);
          long want = 0;
          int mfd[2]; bool mute = icap && !inoisy;
          if(mute) mute_begin(mfd);
          int hrc = tea_input_begin(s->ip, hdr, &want);
          if(mute) mute_end(mfd);
          s->acc[0]=0;
          if(hrc){                      /* a faulty line: no rows are read */
              free(hdr);
              g_tea_last_rc = s->ip->rc = hrc;
              if(need_more)*need_more=false;
              return (!s->interactive && !icap) ? hrc : 0;
          }
          s->input_hdr = hdr;
          s->input_cap = icap; s->input_noisy = inoisy;
          s->input_want = want;
          s->input_mode = true;
          s->input_line = g_current_line;
          if(need_more)*need_more=true;
          return 0;
      } }
    if(s->acc[0]){
        tea_log_command(s->acc);
        add_line(&s->L,s->acc); s->acc[0]=0;
        if(s->interactive) interp_hist_add(s->ip, s->L.v[s->L.n-1]);
        int idx=s->L.n-1; int rc=exec_one(s->ip,&s->L,&idx);
        for(int z=0;z<s->L.n;z++)free(s->L.v[z]); free(s->L.v);
        s->L.v=NULL; s->L.n=0;
        if(rc>0 && !s->interactive) return rc;
    }
    return 0;
}

void tea_session_flush(TeaSession *s){
    if((s->in_block || s->pending) && s->L.n) (void)session_run_block_rc(s);
}

void tea_session_free(TeaSession *s){
    if(!s) return;
    for(int z=0;z<s->L.n;z++)free(s->L.v[z]); free(s->L.v);
    for(int z=0;z<s->input_rows.n;z++)free(s->input_rows.v[z]); free(s->input_rows.v);
    free(s->input_hdr);
    free(s);
}

int run_stream(Interp *ip,FILE *in,bool interactive){
    if(interactive) rl_setup(ip->ws);
    TeaSession *s = tea_session_new(ip, interactive);
    if(!s){ if(interactive) rl_teardown(); return 1; }
    int rc_final = 0;
    bool need_more = false;
    while(!g_exit_requested){
        char *raw = read_one_line(in, interactive, need_more?"> ":". ");
        if(!raw) break;
        if(!interactive) g_current_line++;
        if(g_tea_echo && !interactive){
            /* raw keeps its newline; print Stata's ". " prefix */
            size_t rl2 = strlen(raw);
            printf(". %.*s\n", (int)(rl2 && raw[rl2-1]=='\n' ? rl2-1 : rl2), raw);
        }
        int rc = tea_session_feed(s, raw, &need_more);
        free(raw);
        if(rc>0 && !interactive){
            fprintf(stderr,"do-file aborted at line %d (rc=%d)\n",g_current_line,rc);
            rc_final = rc;
            break;
        }
    }
    if(!rc_final) tea_session_flush(s);   /* EOF mid-block: run it (historical) */
    tea_session_free(s);
    if(interactive) rl_teardown();
    return rc_final;
}
