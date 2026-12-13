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
/* graph.c — see graph.h.  Layout:
 *   1. geometry + small helpers (a few duplicated from plot.c on purpose:
 *      refactoring plot.c would risk its golden test outputs for ~40 lines)
 *   2. paren-aware option scanner (opt_value stops at the first match;
 *      graph box legitimately has TWO over() options)
 *   3. per-series data collection with per-series `if`
 *   4. lowess (locally weighted regression, Stata defaults)
 *   5. twoway spec + renderer
 *   6. graph box (two-level over(), Stata layout)
 *   7. named-graph registry + graph combine
 *   8. command parsers
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>

#include "graph.h"
#include "dataset.h"
#include "expr.h"
#include "value.h"
#include "interp.h"
#include "tsop.h"

/* ---- geometry ----------------------------------------------------------- */
#define GW      640
#define GH      440
#define GMR      20
#define GMT      40

extern int g_current_line;
#include <stdarg.h>
__attribute__((format(__printf__,1,2)))
static void graph_err(const char *fmt, ...){
    if (g_current_line) fprintf(stderr, "line %d: ", g_current_line);
    va_list ap; va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
#define tea_err graph_err

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
EM_JS(void, tea_wasm_graph_notify, (const char *fname), {
    if (Module.teaPlot) Module.teaPlot(UTF8ToString(fname));
});
#endif

/* ---- axis fitting (mirrors plot.c so both stay byte-stable) ------------ */
typedef struct { double lo, hi, step; int nt; } GAxis;

static double g_nice_step(double range, int target){
    if (range <= 0) range = 1.0;
    double raw = range / target;
    double mag = pow(10.0, floor(log10(raw)));
    double m   = raw / mag;
    double f   = (m < 1.5) ? 1 : (m < 3.5) ? 2 : (m < 7.5) ? 5 : 10;
    return f * mag;
}
static GAxis g_axis_fit(double dmin, double dmax){
    GAxis a;
    if (dmin == dmax) { dmin -= 0.5; dmax += 0.5; }
    a.step = g_nice_step(dmax - dmin, 5);
    a.lo   = floor(dmin / a.step) * a.step;
    a.hi   = ceil (dmax / a.step) * a.step;
    a.nt   = (int)lround((a.hi - a.lo) / a.step) + 1;
    return a;
}
static void g_tick_label(char *buf, size_t n, double v){
    if (fabs(v) < 1e-12) v = 0.0;
    snprintf(buf, n, "%.6g", v);
}
static void g_xml_escape(const char *s, char *out, size_t n){
    size_t o = 0;
    for (; *s && o + 6 < n; s++) {
        switch (*s) {
        case '<': o += (size_t)snprintf(out+o, n-o, "&lt;");  break;
        case '>': o += (size_t)snprintf(out+o, n-o, "&gt;");  break;
        case '&': o += (size_t)snprintf(out+o, n-o, "&amp;"); break;
        case '"': o += (size_t)snprintf(out+o, n-o, "&quot;");break;
        default:  out[o++] = *s;
        }
    }
    out[o] = 0;
}
/* deterministic coordinate: 2 decimals, -0.00 snapped to 0.00 */
static double snap2(double v){
    double r = round(v * 100.0) / 100.0;
    if (r == 0.0) r = 0.0;            /* kill -0 */
    return r;
}

/* ---- paren-aware option scanner ----------------------------------------
 * Iterates (name, argument) pairs over an option string.  `noout` yields
 * arg="".  `over(decade, label(angle(45)))` yields the full nested text.
 * Returns 1 and advances *cursor, or 0 at end. */
static int opt_next(const char **cursor, char *name, size_t nn, char *arg, size_t na){
    const char *p = *cursor;
    while (*p==' ' || *p==',') p++;
    if (!*p) { *cursor = p; return 0; }
    size_t w = 0;
    while (*p && *p!=' ' && *p!='(' && *p!=',' && w+1<nn) name[w++]=*p++;
    name[w]=0; arg[0]=0;
    if (*p=='(') {
        p++; int d=1; size_t a=0; int inq=0;
        while (*p && d) {
            if (*p=='"') inq=!inq;
            else if (!inq && *p=='(') d++;
            else if (!inq && *p==')') { d--; if(!d){p++;break;} }
            if (a+1<na) arg[a++]=*p;
            p++;
        }
        arg[a]=0;
    }
    *cursor = p;
    return name[0] != 0;
}
/* find the Nth (0-based) occurrence of option `want`; 1 on success */
static int opt_find_nth(const char *opts, const char *want, int nth,
                        char *arg, size_t na){
    const char *cur = opts; char nm[64]; int seen = 0;
    while (opt_next(&cur, nm, sizeof nm, arg, na))
        if (!strcmp(nm, want) && seen++ == nth) return 1;
    arg[0]=0; return 0;
}
/* strip surrounding plain quotes from an option argument, in place */
static void unquote(char *s){
    size_t L = strlen(s);
    while (L>0 && s[0]==' ') { memmove(s,s+1,L--); }
    while (L>0 && s[L-1]==' ') s[--L]=0;
    if (L>=2 && s[0]=='"' && s[L-1]=='"') { memmove(s, s+1, L-2); s[L-2]=0; }
}

/* saving(FILE, replace): the file name is what stands before the comma.
 * Until v1.6.98 the whole text was the name, and  saving(g.svg, replace)
 * wrote a file called "g.svg, replace". */
static void saving_name(char *s){
    int q = 0;
    for (char *p = s; *p; p++){
        if (*p == '"') q = !q;
        else if (*p == ',' && !q){ *p = 0; break; }
    }
    unquote(s);
}

/* ---- colors -------------------------------------------------------------
 * Named Stata colors -> hex.  Default multi-series palette is fixed for
 * determinism.
 * A name that is not in the table and cannot be a color SVG knows (it
 * has an underscore or a digit: forest_green, gs10) used to go into the
 * SVG as it stood, where it is no color at all: the line was not drawn,
 * and nothing said so (found in v1.6.99 on a chart of three series that
 * showed two).  Stata's own names of that kind are in the table now,
 * gs0 .. gs16 are computed, and any other gets a warning and the first
 * color of the palette. */
static const char *color_hex(const char *nm){
    static const struct { const char *n, *h; } tab[] = {
        {"blue","#1f4e79"}, {"red","#c0392b"}, {"green","#1e8449"},
        {"black","#000000"}, {"orange","#ca6f1e"}, {"purple","#7d3c98"},
        {"gray","#7f8c8d"}, {"grey","#7f8c8d"}, {"navy","#1a5276"},
        {"maroon","#78281f"}, {"cyan","#148f9f"}, {"magenta","#a03972"},
        {"white","#ffffff"},
        {"forest_green","#55752f"}, {"dkgreen","#006000"}, {"dkorange","#e37e00"},
        {"cranberry","#c10534"}, {"emidblue","#7b92a8"}, {"emerald","#2d6d66"},
        {"erose","#bfa19c"}, {"bluishgray","#d9e6eb"}, {"dknavy","#002b50"},
        {"midblue","#4c87c7"}, {"ltblue","#a9c4e4"}, {"edkblue","#3e647d"},
        {"eltblue","#c6d3df"}, {"eltgreen","#d2e3c8"}, {"midgreen","#5fa55a"},
        {"ltkhaki","#e4dcb2"}, {"olive_teal","#909985"}, {"sandb","#f4a460"},
        {"teal","#6e8e84"}, {"lavender","#938dd2"}, {"khaki","#cac27e"},
        {"sienna","#9c8847"}, {"brown","#9c602e"}, {"gold","#ffd200"},
        {"none","none"}, {NULL,NULL} };
    for (int i=0; tab[i].n; i++) if(!strcmp(nm,tab[i].n)) return tab[i].h;
    if (nm[0]=='g' && nm[1]=='s' && isdigit((unsigned char)nm[2])){
        char *e; long k = strtol(nm+2, &e, 10);
        if (!*e && k >= 0 && k <= 16){
            static char gs[17][8];
            int v = (int)(k*255/16);
            snprintf(gs[k], sizeof gs[k], "#%02x%02x%02x", v, v, v);
            return gs[k];
        }
    }
    if (nm[0] && nm[0] != '#' && strncmp(nm,"rgb",3)){
        int odd = 0;
        for (const char *q = nm; *q; q++) if (!isalpha((unsigned char)*q)) odd = 1;
        if (odd){
            tea_err("warning: graph: %s is not a color tea knows; the first color of the palette is used\n", nm);
            return "#1f4e79";
        }
    }
    return nm;
}
static const char *palette(int i){
    static const char *pal[] = {"#1f4e79","#c0392b","#1e8449","#ca6f1e",
                                "#7d3c98","#148f9f","#a03972","#7f8c8d"};
    return pal[i % 8];
}
static const char *dash_for(const char *pat){
    if(!strcmp(pat,"dot"))       return "2,4";
    if(!strcmp(pat,"dash"))      return "8,4";
    if(!strcmp(pat,"shortdash")) return "4,3";
    if(!strcmp(pat,"longdash"))  return "12,4";
    if(!strcmp(pat,"dash_dot"))  return "8,4,2,4";
    return "";                    /* solid */
}

/* ---- series model ------------------------------------------------------- */
typedef enum { GS_SCATTER, GS_LINE, GS_LOWESS, GS_BAR } GSKind;
enum { MK_CIRCLE, MK_DIAMOND, MK_TRIANGLE, MK_SQUARE, MK_X, MK_PLUS, MK_POINT };

typedef struct {
    GSKind kind;
    double *x, *y; size_t n;
    char **mlab;                  /* marker labels (scatter), or NULL */
    char  color[48];              /* the line's (hex or passthrough)  */
    char  mcol[48];               /* the markers', if given apart     */
    char  lpattern[16];
    double lwidth;                /* px; 0 = the default              */
    int   connected;              /* a line with a marker at each point */
    int   msym_none;              /* msymbol(i): labels only          */
    int   mshape, mhollow, msym_set;
    double msize;                 /* marker radius, px; 0 = default   */
    int   mlabpos;                /* clock position, default 3        */
    char  mlabcolor[48];
    char  legend_label[96];       /* the y variable's label or name   */
    double barw;                  /* GS_BAR: x is the left edge of a bar, y its height */
    double *w;                    /* scatter with weights: a weight for each point, or NULL */
    int   do_sort;                /* line, connected: sort by x first */
    /* lowess parameters (computed into x/y before rendering) */
    double bwidth; int lw_mean, lw_adjust;
} GSeries;

/* an axis's labels: a rule lo(step)hi, a list of values, or a count #n */
typedef struct {
    int    has_rule; double lo, step, hi;
    double v[64]; int nv;
    int    target;                /* #n                               */
    char   fmt[24];               /* format(%9.2f)                    */
    int    nogrid;
} GLab;

enum { GMAXREF = 16 };
typedef struct {
    GSeries s[32]; int ns;
    char title[128], subtitle[160], xtitle[96], ytitle[96], note[128];
    int  xtitle_set, ytitle_set;              /* given, even as "" */
    char xdef[96], ydef[96]; int xdef_n, ydef_n;   /* the x and y variables' labels, and how many different ones */
    char xfmt_def[24];                        /* the x variable's format, when it is a date's */
    int  legend_off;
    int  leg_norder, leg_order[32];           /* legend(order()): the series shown, 0-based */
    char leg_text[32][96]; int leg_has[32];   /* the text of a key, when the legend gives it */
    int  leg_pos;                             /* clock position inside the plot; 0 = top right */
    int    has_yscale; double ysc_lo, ysc_hi;
    int    has_xscale; double xsc_lo, xsc_hi;
    GLab   xl, yl;
    double yline_v[GMAXREF]; char yline_pat[GMAXREF][16]; char yline_col[GMAXREF][48]; double yline_w[GMAXREF]; int nyline;
    double xline_v[GMAXREF]; char xline_pat[GMAXREF][16]; char xline_col[GMAXREF][48]; double xline_w[GMAXREF]; int nxline;
} GSpec;

/* the largest weight of the graph: markers are sized against it */
static double gspec_wmax(const GSpec *g){
    double m = 0;
    for (int s=0; s<g->ns; s++) if (g->s[s].w)
        for (size_t i=0;i<g->s[s].n;i++) if (g->s[s].w[i] > m) m = g->s[s].w[i];
    return m;
}
static void gspec_free(GSpec *g){
    for (int i=0; i<g->ns; i++){
        free(g->s[i].x); free(g->s[i].y); free(g->s[i].w);
        if (g->s[i].mlab){ for(size_t r=0;r<g->s[i].n;r++) free(g->s[i].mlab[r]); free(g->s[i].mlab); }
    }
}

/* ---- per-series data collection -----------------------------------------
 * Evaluate the optional if-expression per row; keep pairwise-complete
 * (x,y) pairs; optionally collect a string label variable alongside. */
static long collect_series(Frame *f, int yi, int xi,
                           const char *ifexp, long in_lo, long in_hi, const char *mlabvar,
                           const char *wexp, double **ow,
                           double **ox, double **oy, char ***omlab){
    int li = -1;
    if (mlabvar && mlabvar[0]){
        li = var_find(f, mlabvar);
        if (li < 0){ tea_err("twoway: mlabel variable %s not found\n", mlabvar); return -1; }
    }
    Node *ifn = NULL;
    if (ifexp && ifexp[0]){
        const char *perr;
        ifn = expr_parse(ifexp, f, &perr);
        if (!ifn){ tea_err("twoway: bad if expression: %s\n", perr?perr:ifexp); return -1; }
    }
    Node *wn = NULL;
    if (wexp && wexp[0] && ow){
        const char *perr;
        wn = expr_parse(wexp, f, &perr);
        if (!wn){ tea_err("twoway: bad weight expression: %s\n", perr?perr:wexp); if (ifn) node_free(ifn); return -1; }
    }
    double *Wt = wn ? malloc((f->nobs?f->nobs:1) * sizeof *Wt) : NULL;
    int wneg = 0;
    double *X = malloc((f->nobs?f->nobs:1) * sizeof *X), *Y = malloc((f->nobs?f->nobs:1) * sizeof *Y);
    char **L = (li>=0) ? calloc(f->nobs?f->nobs:1, sizeof *L) : NULL;
    size_t n = 0;
    EvalCtx ec = {0}; ec.f = f;
    for (size_t r = 0; r < f->nobs; r++){
        if (in_lo > 0 && (long)r+1 < in_lo) continue;
        if (in_hi > 0 && (long)r+1 > in_hi) continue;
        if (ifn){
            ec.i = r; ec.n = (long)r+1; ec.N = (long)f->nobs;
            EVal v = expr_eval(ifn, &ec);
            int keep = !v.is_str && (sv_is_miss(v.num) || v.num != 0);
            eval_free(&v);
            if (!keep) continue;
        }
        double yv2 = f->vars[yi].num[r];
        double xv2 = xi >= 0 ? f->vars[xi].num[r] : 0.0;
        if (sv_is_miss(xv2) || sv_is_miss(yv2)) continue;
        if (wn){
            /* a point with no weight, or a weight of 0, is not in the plot */
            ec.i = r; ec.n = (long)r+1; ec.N = (long)f->nobs;
            EVal v = expr_eval(wn, &ec);
            double wv = v.is_str ? 0.0 : v.num;
            eval_free(&v);
            if (sv_is_miss(wv) || wv == 0) continue;
            if (wv < 0){ wneg = 1; continue; }
            Wt[n] = wv;
        }
        X[n]=xv2; Y[n]=yv2;
        if (L){ const char *t = (f->vars[li].type==VT_STR && f->vars[li].str[r]) ? f->vars[li].str[r] : "";
                L[n]=strdup(t); }
        n++;
    }
    if (ifn) node_free(ifn);
    if (wn) node_free(wn);
    tsidx_free(ec.tsidx); accs_free(&ec.accs);
    *ox = X; *oy = Y; if (omlab) *omlab = L; else if (L) free(L);
    if (ow) *ow = Wt;
    if (wneg){ tea_err("negative weights encountered\n"); return -2; }
    return (long)n;
}
/* a numeric variable of a plot: a name, or a time-series operator (D.x,
 * L2.x), which becomes a temporary variable the caller drops */
static int gvar_num(Cmd *c, const char *name, const char *who){
    int vi = var_find(c->f, name);
    if (vi < 0){
        int *vs = NULL, ntemp = 0; const char *terr = NULL;
        int nv = tsop_expand_varlist(c->f, name, &vs, &ntemp, &terr);
        if (nv == 1){ vi = vs[0]; free(vs); }
        else { free(vs);
               if (terr && strchr(name, '.')) tea_err("%s: %s: %s\n", who, name, terr);
               else tea_err("%s: variable %s not found\n", who, name);
               return -1; }
    }
    if (c->f->vars[vi].type != VT_NUM){ tea_err("%s: %s is a string variable\n", who, name); return -1; }
    return vi;
}
typedef struct { double x, y, w; char *l; size_t i; } SortPt;
static int sortpt_cmp(const void *a, const void *b){
    const SortPt *p = a, *q = b;
    if (p->x < q->x) return -1;
    if (p->x > q->x) return 1;
    return (p->i > q->i) - (p->i < q->i);
}
static void series_sort_x(double *x, double *y, char **lab, double *w, size_t n){
    if (n < 2) return;
    SortPt *t = malloc(n * sizeof *t);
    if (!t) return;
    for (size_t i = 0; i < n; i++){ t[i].x = x[i]; t[i].y = y[i]; t[i].w = w ? w[i] : 0; t[i].l = lab ? lab[i] : NULL; t[i].i = i; }
    qsort(t, n, sizeof *t, sortpt_cmp);
    for (size_t i = 0; i < n; i++){ x[i] = t[i].x; y[i] = t[i].y; if (w) w[i] = t[i].w; if (lab) lab[i] = t[i].l; }
    free(t);
}
static void lowess_smooth(double *x, double *y, size_t n,
                          double bwidth, int use_mean, int adjust){
    if (n < 2) return;
    long k = (long)floor(bwidth * (double)n);
    if (k < 2) k = 2;
    if (k > (long)n) k = (long)n;
    double *ys = malloc(n * sizeof *ys);
    for (size_t i = 0; i < n; i++){
        /* window: the k points nearest x[i] (two-pointer over sorted x) */
        long lo = (long)i, hi = (long)i;
        while (hi - lo + 1 < k){
            if (lo == 0) hi++;
            else if (hi == (long)n-1) lo--;
            else if (x[i]-x[lo-1] <= x[hi+1]-x[i]) lo--;
            else hi++;
        }
        double dmax = fmax(x[i]-x[lo], x[hi]-x[i]);
        if (dmax <= 0) dmax = 1.0;
        double sw=0, swx=0, swy=0, swxx=0, swxy=0;
        for (long j = lo; j <= hi; j++){
            double u = fabs(x[j]-x[i]) / dmax;
            double w = (u >= 1.0) ? 0.0 : pow(1.0 - u*u*u, 3.0);   /* tricube */
            sw += w; swx += w*x[j]; swy += w*y[j];
            swxx += w*x[j]*x[j]; swxy += w*x[j]*y[j];
        }
        if (sw <= 0){ ys[i] = y[i]; continue; }
        if (use_mean){ ys[i] = swy / sw; }
        else {
            double den = sw*swxx - swx*swx;
            if (fabs(den) < 1e-12 * fmax(1.0, sw*swxx)) ys[i] = swy / sw;
            else {
                double b = (sw*swxy - swx*swy) / den;
                double a = (swy - b*swx) / sw;
                ys[i] = a + b*x[i];
            }
        }
    }
    if (adjust){
        double my=0, ms=0;
        for (size_t i=0;i<n;i++){ my += y[i]; ms += ys[i]; }
        if (fabs(ms) > 1e-12){ double f = my/ms; for(size_t i=0;i<n;i++) ys[i]*=f; }
    }
    memcpy(y, ys, n * sizeof *ys);
    free(ys);
}

/* ---- twoway renderer ----------------------------------------------------- */
static void mlab_offset(int pos, double *dx, double *dy, const char **anchor){
    /* clock positions; 3 o'clock default */
    switch (pos){
    case 12: *dx=0;  *dy=-8;  *anchor="middle"; break;
    case  1: case 2: *dx=7; *dy=-6; *anchor="start"; break;
    case  3: *dx=8;  *dy=4;   *anchor="start";  break;
    case  4: case 5: *dx=7; *dy=12; *anchor="start"; break;
    case  6: *dx=0;  *dy=14;  *anchor="middle"; break;
    case  7: case 8: *dx=-7; *dy=12; *anchor="end"; break;
    case  9: *dx=-8; *dy=4;   *anchor="end";    break;
    case 10: case 11: *dx=-7; *dy=-6; *anchor="end"; break;
    default: *dx=8;  *dy=4;   *anchor="start";  break;
    }
}

/* a marker at (X,Y) */
static void draw_marker(FILE *o, int shape, int hollow, double r, double X, double Y, const char *col){
    char fill[96];
    if (hollow) snprintf(fill, sizeof fill, "fill=\"white\" stroke=\"%s\" stroke-width=\"1.2\"", col);
    else        snprintf(fill, sizeof fill, "fill=\"%s\"", col);
    switch (shape){
    case MK_DIAMOND:
        fprintf(o, "<polygon points=\"%.2f,%.2f %.2f,%.2f %.2f,%.2f %.2f,%.2f\" %s/>\n",
                X, snap2(Y-r*1.3), snap2(X+r*1.3), Y, X, snap2(Y+r*1.3), snap2(X-r*1.3), Y, fill); break;
    case MK_TRIANGLE:
        fprintf(o, "<polygon points=\"%.2f,%.2f %.2f,%.2f %.2f,%.2f\" %s/>\n",
                X, snap2(Y-r*1.3), snap2(X+r*1.2), snap2(Y+r*0.9), snap2(X-r*1.2), snap2(Y+r*0.9), fill); break;
    case MK_SQUARE:
        fprintf(o, "<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" %s/>\n",
                snap2(X-r), snap2(Y-r), snap2(2*r), snap2(2*r), fill); break;
    case MK_X:
        fprintf(o, "<path d=\"M%.2f,%.2f L%.2f,%.2f M%.2f,%.2f L%.2f,%.2f\" stroke=\"%s\" stroke-width=\"1.4\" fill=\"none\"/>\n",
                snap2(X-r), snap2(Y-r), snap2(X+r), snap2(Y+r), snap2(X-r), snap2(Y+r), snap2(X+r), snap2(Y-r), col); break;
    case MK_PLUS:
        fprintf(o, "<path d=\"M%.2f,%.2f L%.2f,%.2f M%.2f,%.2f L%.2f,%.2f\" stroke=\"%s\" stroke-width=\"1.4\" fill=\"none\"/>\n",
                snap2(X-r*1.2), Y, snap2(X+r*1.2), Y, X, snap2(Y-r*1.2), X, snap2(Y+r*1.2), col); break;
    case MK_POINT:
        fprintf(o, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"1\" fill=\"%s\"/>\n", X, Y, col); break;
    default:
        fprintf(o, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"%.4g\" %s/>\n", X, Y, r, fill); break;
    }
}

extern void tea_fmt_num(const char *fmt, double x, char *out, size_t n);   /* commands.c: dates */
extern int  tea_display_format(const char *fmt, double x, char *out, size_t n);   /* interp.c: numbers */
/* the text of a tick: the axis's format() if it has one */
static void tick_text(const GLab *L, double v, char *buf, size_t n){
    if (fabs(v) < 1e-12) v = 0.0;
    if (L->fmt[0]){
        char t[64]; t[0] = 0;
        if (!strncmp(L->fmt, "%t", 2)) tea_fmt_num(L->fmt, v, t, sizeof t);
        else if (tea_display_format(L->fmt, v, t, sizeof t) != 0) snprintf(t, sizeof t, "%.6g", v);
        char *q = t; while (*q==' ') q++;
        size_t k = strlen(q); while (k && q[k-1]==' ') q[--k] = 0;
        snprintf(buf, n, "%s", q);
    } else snprintf(buf, n, "%.6g", v);
}
/* the ticks of an axis: its rule, its list, or a fitted scale */
static int axis_ticks(const GLab *L, double dmin, double dmax, double *t, int maxt){
    int nt = 0;
    if (L->nv){
        for (int i=0;i<L->nv && nt<maxt;i++) t[nt++] = L->v[i];
    } else if (L->has_rule){
        int k = (int)lround((L->hi-L->lo)/L->step)+1;
        for (int i=0;i<k && nt<maxt;i++) t[nt++] = L->lo + i*L->step;
    } else {
        GAxis a;
        if (dmin == dmax){ dmin -= 0.5; dmax += 0.5; }
        a.step = g_nice_step(dmax - dmin, L->target > 0 ? L->target : 5);
        a.lo = floor(dmin/a.step)*a.step; a.hi = ceil(dmax/a.step)*a.step;
        a.nt = (int)lround((a.hi-a.lo)/a.step)+1;
        for (int i=0;i<a.nt && nt<maxt;i++) t[nt++] = a.lo + i*a.step;
    }
    return nt;
}

static void render_twoway(const GSpec *g, FILE *o){
    /* margins: the bottom grows if a note is present, the top if a subtitle is */
    int ML = 70, MB = g->note[0] ? 74 : 60;
    int MT = GMT + (g->subtitle[0] ? 16 : 0);
    int PW = GW - ML - GMR, PH = GH - MT - MB;
    double pxlo, pxhi, pylo, pyhi;

    /* data extent over all series */
    double xmin=0, xmax=0, ymin=0, ymax=0; int first=1;
    for (int s=0; s<g->ns; s++) for (size_t i=0;i<g->s[s].n;i++){
        double X=g->s[s].x[i], Y=g->s[s].y[i];
        if (first){ xmin=xmax=X; ymin=ymax=Y; first=0; }
        if (X<xmin)xmin=X; if(X>xmax)xmax=X;
        if (Y<ymin)ymin=Y; if(Y>ymax)ymax=Y;
        if (g->s[s].kind == GS_BAR){            /* a bar reaches to its right edge, and down to 0 */
            if (X + g->s[s].barw > xmax) xmax = X + g->s[s].barw;
            if (0 < ymin) ymin = 0;
            if (0 > ymax) ymax = 0;
        }
    }
    if (first){ xmin=0; xmax=1; ymin=0; ymax=1; }
    for (int i=0;i<g->nyline;i++){ if(g->yline_v[i]<ymin)ymin=g->yline_v[i]; if(g->yline_v[i]>ymax)ymax=g->yline_v[i]; }
    for (int i=0;i<g->nxline;i++){ if(g->xline_v[i]<xmin)xmin=g->xline_v[i]; if(g->xline_v[i]>xmax)xmax=g->xline_v[i]; }

    /* Ticks and plot RANGE are separate concerns (Stata semantics):
     * xlabel/ylabel rules fix where the ticks sit; the range is the
     * union of the tick span, the data, xscale/yscale(range()), and any
     * reference lines — a rule never clips data outside the plot box. */
    double xt[80], yt[80];
    int nxt = axis_ticks(&g->xl, xmin, xmax, xt, 80);
    int nyt = axis_ticks(&g->yl, ymin, ymax, yt, 80);
    pxlo = xmin; pxhi = xmax; pylo = ymin; pyhi = ymax;
    for (int i=0;i<nxt;i++){ if (xt[i]<pxlo) pxlo=xt[i]; if (xt[i]>pxhi) pxhi=xt[i]; }
    for (int i=0;i<nyt;i++){ if (yt[i]<pylo) pylo=yt[i]; if (yt[i]>pyhi) pyhi=yt[i]; }
    if (g->has_yscale){
        if (g->ysc_lo < pylo) pylo = g->ysc_lo;
        if (g->ysc_hi > pyhi) pyhi = g->ysc_hi;
    }
    if (g->has_xscale){
        if (g->xsc_lo < pxlo) pxlo = g->xsc_lo;
        if (g->xsc_hi > pxhi) pxhi = g->xsc_hi;
    }
    if (pxhi <= pxlo) pxhi = pxlo + 1;
    if (pyhi <= pylo) pyhi = pylo + 1;
    #define PX(v) snap2(ML + ((v)-pxlo)/(pxhi-pxlo)*PW)
    #define PY(v) snap2(MT + PH - ((v)-pylo)/(pyhi-pylo)*PH)

    fprintf(o, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" "
               "viewBox=\"0 0 %d %d\" font-family=\"Helvetica,Arial,sans-serif\">\n",
               GW, GH, GW, GH);
    fprintf(o, "<rect width=\"%d\" height=\"%d\" fill=\"white\"/>\n", GW, GH);
    fprintf(o, "<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" "
               "fill=\"none\" stroke=\"black\" stroke-width=\"1\"/>\n", ML, MT, PW, PH);

    char lab[64], esc[512];
    for (int i=0;i<nxt;i++){
        double v = xt[i], X = PX(v);
        if (!g->xl.nogrid)
            fprintf(o, "<line x1=\"%.2f\" y1=\"%d\" x2=\"%.2f\" y2=\"%d\" stroke=\"#dddddd\" stroke-width=\"1\"/>\n", X, MT, X, MT+PH);
        fprintf(o, "<line x1=\"%.2f\" y1=\"%d\" x2=\"%.2f\" y2=\"%d\" stroke=\"black\" stroke-width=\"1\"/>\n", X, MT+PH, X, MT+PH+5);
        tick_text(&g->xl, v, lab, sizeof lab);
        fprintf(o, "<text x=\"%.2f\" y=\"%d\" text-anchor=\"middle\" font-size=\"12\">%s</text>\n", X, MT+PH+20, lab);
    }
    for (int i=0;i<nyt;i++){
        double v = yt[i], Y = PY(v);
        if (!g->yl.nogrid)
            fprintf(o, "<line x1=\"%d\" y1=\"%.2f\" x2=\"%d\" y2=\"%.2f\" stroke=\"#dddddd\" stroke-width=\"1\"/>\n", ML, Y, ML+PW, Y);
        fprintf(o, "<line x1=\"%d\" y1=\"%.2f\" x2=\"%d\" y2=\"%.2f\" stroke=\"black\" stroke-width=\"1\"/>\n", ML-5, Y, ML, Y);
        tick_text(&g->yl, v, lab, sizeof lab);
        fprintf(o, "<text x=\"%d\" y=\"%.2f\" text-anchor=\"end\" dominant-baseline=\"middle\" font-size=\"12\">%s</text>\n", ML-9, Y, lab);
    }

    /* reference lines */
    for (int i=0;i<g->nyline;i++){
        double Y = PY(g->yline_v[i]);
        const char *dash = dash_for(g->yline_pat[i]);
        fprintf(o, "<line x1=\"%d\" y1=\"%.2f\" x2=\"%d\" y2=\"%.2f\" stroke=\"%s\" stroke-width=\"%.4g\"%s%s%s/>\n",
                ML, Y, ML+PW, Y,
                g->yline_col[i][0] ? g->yline_col[i] : "black", g->yline_w[i] > 0 ? g->yline_w[i] : 1.0,
                dash[0]?" stroke-dasharray=\"":"", dash, dash[0]?"\"":"");
    }
    for (int i=0;i<g->nxline;i++){
        double X = PX(g->xline_v[i]);
        const char *dash = dash_for(g->xline_pat[i]);
        fprintf(o, "<line x1=\"%.2f\" y1=\"%d\" x2=\"%.2f\" y2=\"%d\" stroke=\"%s\" stroke-width=\"%.4g\"%s%s%s/>\n",
                X, MT, X, MT+PH,
                g->xline_col[i][0] ? g->xline_col[i] : "black", g->xline_w[i] > 0 ? g->xline_w[i] : 1.0,
                dash[0]?" stroke-dasharray=\"":"", dash, dash[0]?"\"":"");
    }

    /* series */
    for (int s=0; s<g->ns; s++){
        const GSeries *S = &g->s[s];
        const char *col = S->color[0] ? S->color : palette(s);
        const char *mcol = S->mcol[0] ? S->mcol : col;
        if (S->kind == GS_BAR){
            for (size_t i=0;i<S->n;i++){
                double x0 = PX(S->x[i]), x1 = PX(S->x[i] + S->barw);
                double y0 = PY(S->y[i]), y1 = PY(0.0);
                if (y0 > y1){ double t = y0; y0 = y1; y1 = t; }
                fprintf(o, "<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" "
                           "fill=\"%s\" fill-opacity=\"0.8\" stroke=\"%s\" stroke-width=\"0.5\"/>\n",
                        x0, y0, snap2(x1 - x0), snap2(y1 - y0), col, S->mcol[0] ? S->mcol : "white");
            }
        } else if (S->kind == GS_LINE || S->kind == GS_LOWESS){
            if (S->n >= 2){
                const char *dash = dash_for(S->lpattern);
                fprintf(o, "<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"%.4g\"%s%s%s points=\"", col,
                        S->lwidth > 0 ? S->lwidth : 1.5,
                        dash[0]?" stroke-dasharray=\"":"", dash, dash[0]?"\"":"");
                for (size_t i=0;i<S->n;i++)
                    fprintf(o, "%s%.2f,%.2f", i?" ":"", PX(S->x[i]), PY(S->y[i]));
                fprintf(o, "\"/>\n");
            }
            if (S->connected && !S->msym_none){
                double wmax = S->w ? gspec_wmax(g) : 0;
                for (size_t i=0;i<S->n;i++){
                    double r = S->msize > 0 ? S->msize : 3.0;
                    if (S->w && wmax > 0){ r = 14.0 * sqrt(S->w[i] / wmax); if (r < 1) r = 1; }
                    draw_marker(o, S->mshape, S->mhollow, r, PX(S->x[i]), PY(S->y[i]), mcol);
                }
            }
        } else {
            double wmax = S->w ? gspec_wmax(g) : 0;
            for (size_t i=0;i<S->n;i++){
                double X=PX(S->x[i]), Y=PY(S->y[i]);
                if (!S->msym_none){
                    if (S->w && wmax > 0){
                        /* the area of a marker is in proportion to its weight; the
                         * largest of the graph has a radius of 14 */
                        double r = 14.0 * sqrt(S->w[i] / wmax); if (r < 1) r = 1;
                        if (!S->msym_set)
                            fprintf(o, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"%.2f\" fill=\"%s\" fill-opacity=\"0.35\" stroke=\"%s\" stroke-width=\"0.8\"/>\n", X, Y, r, mcol, mcol);
                        else draw_marker(o, S->mshape, S->mhollow, r, X, Y, mcol);
                    }
                    else if (!S->msym_set && S->msize <= 0)
                        fprintf(o, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"3\" fill=\"%s\" fill-opacity=\"0.75\"/>\n", X, Y, mcol);
                    else draw_marker(o, S->mshape, S->mhollow, S->msize > 0 ? S->msize : 3.0, X, Y, mcol);
                }
                if (S->mlab && S->mlab[i] && S->mlab[i][0]){
                    double dx,dy; const char *anch;
                    mlab_offset(S->mlabpos, &dx, &dy, &anch);
                    g_xml_escape(S->mlab[i], esc, sizeof esc);
                    fprintf(o, "<text x=\"%.2f\" y=\"%.2f\" text-anchor=\"%s\" font-size=\"11\" fill=\"%s\">%s</text>\n",
                            snap2(X+dx), snap2(Y+dy), anch,
                            S->mlabcolor[0] ? S->mlabcolor : mcol, esc);
                }
            }
        }
    }

    /* legend: a list of keys inside the plot, top right unless
     * legend(position()) says where; on unless legend(off).  The keys are
     * the series, or those legend(order()) names, in its order. */
    int keys[32], nk = 0;
    if (g->leg_norder){ for (int i=0;i<g->leg_norder;i++) keys[nk++] = g->leg_order[i]; }
    else for (int s=0;s<g->ns;s++) keys[nk++] = s;
    if (!g->legend_off && (g->ns > 1 || g->leg_norder) && nk > 0){
        size_t longest = 0;
        for (int k=0;k<nk;k++){
            const char *t = g->leg_has[keys[k]] ? g->leg_text[keys[k]] : g->s[keys[k]].legend_label;
            if (strlen(t) > longest) longest = strlen(t);
        }
        int lh = 16, lw = 40 + (int)(longest*6.3);
        if (lw < 130) lw = 130;
        if (lw > PW - 12) lw = PW - 12;
        int bh = lh*nk + 8;
        int lx = ML + PW - lw - 6, ly = MT + 6;                       /* top right */
        switch (g->leg_pos){
        case 3:           ly = MT + (PH-bh)/2; break;
        case 4: case 5:   ly = MT + PH - bh - 6; break;
        case 6:           lx = ML + (PW-lw)/2; ly = MT + PH - bh - 6; break;
        case 7: case 8:   lx = ML + 6; ly = MT + PH - bh - 6; break;
        case 9:           lx = ML + 6; ly = MT + (PH-bh)/2; break;
        case 10: case 11: lx = ML + 6; break;
        case 12:          lx = ML + (PW-lw)/2; break;
        default: break;
        }
        fprintf(o, "<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" fill=\"white\" fill-opacity=\"0.85\" stroke=\"#999999\" stroke-width=\"0.5\"/>\n",
                lx, ly, lw, bh);
        for (int k=0;k<nk;k++){
            int s = keys[k];
            const GSeries *S = &g->s[s];
            const char *col = S->color[0] ? S->color : palette(s);
            const char *mcol = S->mcol[0] ? S->mcol : col;
            int yy = ly + 12 + k*lh;
            if (S->kind == GS_BAR)
                fprintf(o, "<rect x=\"%d\" y=\"%d\" width=\"18\" height=\"9\" fill=\"%s\" fill-opacity=\"0.8\"/>\n", lx+6, yy-9, col);
            else if (S->kind != GS_SCATTER){
                const char *kd = dash_for(S->lpattern);
                fprintf(o, "<line x1=\"%d\" y1=\"%d\" x2=\"%d\" y2=\"%d\" stroke=\"%s\" stroke-width=\"2\"%s%s%s/>\n",
                        lx+6, yy-4, lx+24, yy-4, col, kd[0]?" stroke-dasharray=\"":"", kd, kd[0]?"\"":"");
            }
            if ((S->kind == GS_SCATTER || S->connected) && !S->msym_none)
                draw_marker(o, S->mshape, S->mhollow, 3.0, lx+15, yy-4, mcol);
            g_xml_escape(g->leg_has[s] ? g->leg_text[s] : S->legend_label, esc, sizeof esc);
            fprintf(o, "<text x=\"%d\" y=\"%d\" font-size=\"11\">%s</text>\n", lx+30, yy, esc);
        }
    }

    if (g->title[0]){
        g_xml_escape(g->title, esc, sizeof esc);
        fprintf(o, "<text x=\"%d\" y=\"%d\" text-anchor=\"middle\" font-size=\"16\" font-weight=\"bold\">%s</text>\n", GW/2, 24, esc);
    }
    if (g->subtitle[0]){
        g_xml_escape(g->subtitle, esc, sizeof esc);
        fprintf(o, "<text x=\"%d\" y=\"%d\" text-anchor=\"middle\" font-size=\"12\">%s</text>\n", GW/2, g->title[0] ? 42 : 28, esc);
    }
    if (g->xtitle[0]){
        g_xml_escape(g->xtitle, esc, sizeof esc);
        fprintf(o, "<text x=\"%d\" y=\"%d\" text-anchor=\"middle\" font-size=\"13\">%s</text>\n", ML+PW/2, MT+PH+40, esc);
    }
    if (g->ytitle[0]){
        g_xml_escape(g->ytitle, esc, sizeof esc);
        fprintf(o, "<text x=\"%d\" y=\"%.1f\" text-anchor=\"middle\" font-size=\"13\" transform=\"rotate(-90 18 %.1f)\">%s</text>\n",
                18, MT+PH/2.0, MT+PH/2.0, esc);
    }
    if (g->note[0]){
        g_xml_escape(g->note, esc, sizeof esc);
        fprintf(o, "<text x=\"%d\" y=\"%d\" font-size=\"10\" fill=\"#555555\">%s</text>\n", ML, GH-6, esc);
    }
    fprintf(o, "</svg>\n");
    #undef PX
    #undef PY
}

/* ======================================================================== */
/* graph box                                                                */
/* ======================================================================== */
typedef struct {
    double med, q1, q3, wlo, whi;      /* box + adjacent-value whiskers   */
    double *out; size_t nout;          /* outside values                  */
    size_t n;                          /* obs in cell (0 = empty cell)    */
} BoxStat;

static int cmp_dbl(const void *a, const void *b){
    double x = *(const double*)a, y = *(const double*)b;
    return (x>y) - (x<y);
}
/* Stata's pctile: linear interpolation on the order statistics */
static double pct_interp(const double *v, size_t n, double p){
    if (n == 1) return v[0];
    double idx = p * (double)(n + 1) / 100.0;   /* Stata definition */
    if (idx <= 1) return v[0];
    if (idx >= (double)n) return v[n-1];
    size_t lo = (size_t)floor(idx);
    double fr = idx - (double)lo;
    return v[lo-1] + fr * (v[lo] - v[lo-1]);
}
static void box_stats(double *v, size_t n, BoxStat *b){
    memset(b, 0, sizeof *b);
    b->n = n;
    if (!n) return;
    qsort(v, n, sizeof *v, cmp_dbl);
    b->q1  = pct_interp(v, n, 25);
    b->med = pct_interp(v, n, 50);
    b->q3  = pct_interp(v, n, 75);
    double iqr = b->q3 - b->q1;
    double fence_lo = b->q1 - 1.5*iqr, fence_hi = b->q3 + 1.5*iqr;
    /* adjacent values: most extreme observations inside the fences */
    b->wlo = b->q1; b->whi = b->q3;
    for (size_t i=0;i<n;i++)   if (v[i] >= fence_lo){ b->wlo = v[i]; break; }
    for (size_t i=n;i-- > 0;)  if (v[i] <= fence_hi){ b->whi = v[i]; break; }
    b->out = malloc(n * sizeof *b->out); b->nout = 0;
    for (size_t i=0;i<n;i++)
        if (v[i] < fence_lo || v[i] > fence_hi) b->out[b->nout++] = v[i];
}

/* categorical level set of a variable (numeric or string), sorted */
typedef struct { double nval; char *sval; char *label; } GLevel;
static int lev_cmp(const void *a, const void *b){
    const GLevel *x=a, *y=b;
    if (x->sval && y->sval) return strcmp(x->sval, y->sval);
    return (x->nval > y->nval) - (x->nval < y->nval);
}
static const char *vallab_text(Workspace *ws, Variable *v, double val){
    if (!v->vallab[0]) return NULL;
    VLabel *L = vlabel_get(ws, v->vallab);
    if (!L) return NULL;
    for (VLItem *it = L->items; it; it = it->next)
        if (it->val == val) return it->txt;
    return NULL;
}
static int levels_of(Workspace *ws, Frame *f, int vi, const unsigned char *mask,
                     GLevel **out){
    Variable *v = &f->vars[vi];
    GLevel *L = NULL; int nl = 0, cap = 0;
    for (size_t r = 0; r < f->nobs; r++){
        if (mask && !mask[r]) continue;
        double nv = 0; const char *sv = NULL;
        if (v->type == VT_NUM){ nv = v->num[r]; if (sv_is_miss(nv)) continue; }
        else { sv = v->str[r] ? v->str[r] : ""; if(!sv[0]) continue; }
        int found = 0;
        for (int i = 0; i < nl; i++){
            if (v->type == VT_NUM ? (L[i].nval == nv) : !strcmp(L[i].sval, sv)){ found = 1; break; }
        }
        if (found) continue;
        if (nl == cap){ cap = cap ? cap*2 : 16; L = realloc(L, (size_t)cap * sizeof *L); }
        L[nl].nval = nv;
        L[nl].sval = sv ? strdup(sv) : NULL;
        L[nl].label = NULL;
        nl++;
    }
    qsort(L, (size_t)nl, sizeof *L, lev_cmp);
    for (int i = 0; i < nl; i++){
        char buf[64];
        const char *t = NULL;
        if (v->type == VT_NUM) t = vallab_text(ws, v, L[i].nval);
        if (!t){
            if (v->type == VT_STR) t = L[i].sval;
            else { g_tick_label(buf, sizeof buf, L[i].nval); t = buf; }
        }
        L[i].label = strdup(t);
    }
    *out = L;
    return nl;
}
static void levels_free(GLevel *L, int nl){
    for (int i=0;i<nl;i++){ free(L[i].sval); free(L[i].label); }
    free(L);
}
static int level_index(GLevel *L, int nl, Variable *v, size_t r){
    if (v->type == VT_NUM){
        double x = v->num[r]; if (sv_is_miss(x)) return -1;
        for (int i=0;i<nl;i++) if (L[i].nval == x) return i;
    } else {
        const char *s = v->str[r] ? v->str[r] : ""; if(!s[0]) return -1;
        for (int i=0;i<nl;i++) if (!strcmp(L[i].sval, s)) return i;
    }
    return -1;
}

/* over() suboptions: relabel(1 "80s" 2 "90s" ...), label(angle(#) labsize(SZ)) */
typedef struct { int angle; int fontsz; } OverStyle;
static void parse_over_sub(const char *sub, GLevel *L, int nl, OverStyle *st){
    st->angle = 0; st->fontsz = 12;
    const char *cur = sub; char nm[64], arg[512];
    while (opt_next(&cur, nm, sizeof nm, arg, sizeof arg)){
        if (!strcmp(nm, "relabel")){
            const char *p = arg;
            while (*p){
                while (*p==' ') p++;
                char *e; long idx = strtol(p, &e, 10);
                if (e == p) break;
                p = e; while (*p==' ') p++;
                if (*p != '"') break;
                p++;
                char txt[64]; size_t w=0;
                while (*p && *p!='"' && w+1<sizeof txt) txt[w++]=*p++;
                txt[w]=0; if (*p=='"') p++;
                if (idx >= 1 && idx <= nl){ free(L[idx-1].label); L[idx-1].label = strdup(txt); }
            }
        } else if (!strcmp(nm, "label")){
            const char *c2 = arg; char n2[64], a2[256];
            while (opt_next(&c2, n2, sizeof n2, a2, sizeof a2)){
                if (!strcmp(n2, "angle")) st->angle = atoi(a2);
                else if (!strcmp(n2, "labsize")){
                    if (!strcmp(a2,"vsmall")) st->fontsz = 8;
                    else if (!strcmp(a2,"small")) st->fontsz = 10;
                    else if (!strcmp(a2,"medsmall")) st->fontsz = 11;
                    else if (!strcmp(a2,"medium")) st->fontsz = 12;
                    else if (!strcmp(a2,"large")) st->fontsz = 14;
                    else if (!strcmp(a2,"vlarge")) st->fontsz = 16;
                }
                /* other label() suboptions: cosmetic, accepted-and-ignored */
            }
        }
        /* other over() suboptions (sort, gap, ...): accepted-and-ignored */
    }
}

/* render grouped box plot.
 * inner  = FIRST over() (varies fastest), outer = SECOND over() (bands). */
static void render_graph_box(Workspace *ws, Frame *f, int yv,
                             const unsigned char *mask,
                             int in_vi,  GLevel *inL,  int nin,  OverStyle *inSt,
                             int out_vi, GLevel *outL, int nout_, OverStyle *outSt,
                             int hide_outliers,
                             const char *title, const char *note, FILE *o){
    (void)ws;
    int ncell = nin * (nout_ ? nout_ : 1);
    int nband = nout_ ? nout_ : 1;

    /* bottom margin: inner labels (rotated?) + outer band labels */
    int in_h  = inSt->angle ? 34 : 18;
    int MB2   = 24 + in_h + (nout_ ? 20 : 0) + (note && note[0] ? 14 : 0);
    int ML2 = 70;
    int PW2 = GW - ML2 - GMR, PH2 = GH - GMT - MB2;

    /* per-cell stats + y extent */
    BoxStat *bs = calloc((size_t)ncell, sizeof *bs);
    double ymin = 0, ymax = 0; int first = 1;
    Variable *Y = &f->vars[yv];
    double *buf = malloc(f->nobs * sizeof *buf);
    for (int b = 0; b < nband; b++){
        for (int i = 0; i < nin; i++){
            size_t n = 0;
            for (size_t r = 0; r < f->nobs; r++){
                if (mask && !mask[r]) continue;
                if (sv_is_miss(Y->num[r])) continue;
                if (level_index(inL, nin, &f->vars[in_vi], r) != i) continue;
                if (nout_ && level_index(outL, nout_, &f->vars[out_vi], r) != b) continue;
                buf[n++] = Y->num[r];
            }
            BoxStat *B = &bs[b*nin + i];
            box_stats(buf, n, B);
            if (n){
                double lo = hide_outliers ? B->wlo : (B->nout ? fmin(B->wlo, B->out[0]) : B->wlo);
                double hi = hide_outliers ? B->whi : (B->nout ? fmax(B->whi, B->out[B->nout-1]) : B->whi);
                if (first){ ymin=lo; ymax=hi; first=0; }
                if (lo<ymin)ymin=lo; if(hi>ymax)ymax=hi;
            }
        }
    }
    if (first){ ymin=0; ymax=1; }
    GAxis ay = g_axis_fit(ymin, ymax);
    #define BPY(v) snap2(GMT + PH2 - ((v)-ay.lo)/(ay.hi-ay.lo)*PH2)

    fprintf(o, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" "
               "viewBox=\"0 0 %d %d\" font-family=\"Helvetica,Arial,sans-serif\">\n",
               GW, GH, GW, GH);
    fprintf(o, "<rect width=\"%d\" height=\"%d\" fill=\"white\"/>\n", GW, GH);
    fprintf(o, "<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" fill=\"none\" stroke=\"black\" stroke-width=\"1\"/>\n",
            ML2, GMT, PW2, PH2);

    char lab[64], esc[256];
    for (int i=0;i<ay.nt;i++){
        double v = ay.lo + i*ay.step, Yp = BPY(v);
        fprintf(o, "<line x1=\"%d\" y1=\"%.2f\" x2=\"%d\" y2=\"%.2f\" stroke=\"#dddddd\" stroke-width=\"1\"/>\n", ML2, Yp, ML2+PW2, Yp);
        fprintf(o, "<line x1=\"%d\" y1=\"%.2f\" x2=\"%d\" y2=\"%.2f\" stroke=\"black\" stroke-width=\"1\"/>\n", ML2-5, Yp, ML2, Yp);
        g_tick_label(lab, sizeof lab, v);
        fprintf(o, "<text x=\"%d\" y=\"%.2f\" text-anchor=\"end\" dominant-baseline=\"middle\" font-size=\"12\">%s</text>\n", ML2-9, Yp, lab);
    }

    /* horizontal layout: bands of nin slots; box width 60%% of slot */
    double band_w = (double)PW2 / nband;
    double slot_w = band_w / nin;
    double box_w  = slot_w * 0.6;
    for (int b = 0; b < nband; b++){
        for (int i = 0; i < nin; i++){
            BoxStat *B = &bs[b*nin + i];
            double cx = snap2(ML2 + b*band_w + (i + 0.5)*slot_w);
            /* inner tick label */
            double ly = GMT + PH2 + 16;
            g_xml_escape(inL[i].label, esc, sizeof esc);
            if (inSt->angle)
                fprintf(o, "<text x=\"%.2f\" y=\"%.2f\" text-anchor=\"end\" font-size=\"%d\" transform=\"rotate(-%d %.2f %.2f)\">%s</text>\n",
                        cx, ly, inSt->fontsz, inSt->angle, cx, ly, esc);
            else
                fprintf(o, "<text x=\"%.2f\" y=\"%.2f\" text-anchor=\"middle\" font-size=\"%d\">%s</text>\n",
                        cx, ly, inSt->fontsz, esc);
            if (!B->n) continue;
            double yq1=BPY(B->q1), yq3=BPY(B->q3), ymed=BPY(B->med), ywlo=BPY(B->wlo), ywhi=BPY(B->whi);
            double x0 = snap2(cx - box_w/2), x1 = snap2(cx + box_w/2);
            /* whisker stems + caps */
            fprintf(o, "<line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"black\" stroke-width=\"1\"/>\n", cx, ywhi, cx, yq3);
            fprintf(o, "<line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"black\" stroke-width=\"1\"/>\n", cx, yq1, cx, ywlo);
            fprintf(o, "<line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"black\" stroke-width=\"1\"/>\n", snap2(cx-box_w/4), ywhi, snap2(cx+box_w/4), ywhi);
            fprintf(o, "<line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"black\" stroke-width=\"1\"/>\n", snap2(cx-box_w/4), ywlo, snap2(cx+box_w/4), ywlo);
            /* box + median */
            fprintf(o, "<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" fill=\"#1f4e79\" fill-opacity=\"0.55\" stroke=\"black\" stroke-width=\"1\"/>\n",
                    x0, yq3, snap2(x1-x0), snap2(yq1-yq3));
            fprintf(o, "<line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"black\" stroke-width=\"1.5\"/>\n", x0, ymed, x1, ymed);
            /* outside values */
            if (!hide_outliers)
                for (size_t k=0;k<B->nout;k++)
                    fprintf(o, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"2\" fill=\"none\" stroke=\"black\" stroke-width=\"0.8\"/>\n",
                            cx, BPY(B->out[k]));
        }
        /* outer band label + separator */
        if (nout_){
            double bx = snap2(ML2 + (b + 0.5)*band_w);
            g_xml_escape(outL[b].label, esc, sizeof esc);
            fprintf(o, "<text x=\"%.2f\" y=\"%d\" text-anchor=\"middle\" font-size=\"%d\">%s</text>\n",
                    bx, GMT + PH2 + in_h + 18, outSt->fontsz, esc);
            if (b) {
                double sx = snap2(ML2 + b*band_w);
                fprintf(o, "<line x1=\"%.2f\" y1=\"%d\" x2=\"%.2f\" y2=\"%d\" stroke=\"#bbbbbb\" stroke-width=\"0.5\"/>\n",
                        sx, GMT, sx, GMT+PH2);
            }
        }
    }

    if (title && title[0]){
        g_xml_escape(title, esc, sizeof esc);
        fprintf(o, "<text x=\"%d\" y=\"%d\" text-anchor=\"middle\" font-size=\"16\" font-weight=\"bold\">%s</text>\n", GW/2, 24, esc);
    }
    if (note && note[0]){
        g_xml_escape(note, esc, sizeof esc);
        fprintf(o, "<text x=\"%d\" y=\"%d\" font-size=\"10\" fill=\"#555555\">%s</text>\n", ML2, GH-6, esc);
    }
    fprintf(o, "</svg>\n");
    for (int i=0;i<ncell;i++) free(bs[i].out);
    free(bs); free(buf);
    #undef BPY
}

/* ======================================================================== */
/* named-graph registry + combine                                           */
/* ======================================================================== */
typedef struct GEntry { char name[64]; char *svg; struct GEntry *next; } GEntry;
static GEntry *g_registry = NULL;

void graph_registry_clear(void){
    for (GEntry *e = g_registry; e; ){
        GEntry *nx = e->next; free(e->svg); free(e); e = nx;
    }
    g_registry = NULL;
}
static GEntry *registry_find(const char *nm){
    for (GEntry *e = g_registry; e; e = e->next)
        if (!strcmp(e->name, nm)) return e;
    return NULL;
}
static int registry_put(const char *nm, const char *svg, int replace){
    GEntry *e = registry_find(nm);
    if (e && !replace){
        tea_err("graph: %s already exists (use name(%s, replace))\n", nm, nm);
        return 110;
    }
    if (!e){
        static int at_registered = 0;
        if (!at_registered){ atexit(graph_registry_clear); at_registered = 1; }
        e = calloc(1, sizeof *e);
        snprintf(e->name, sizeof e->name, "%s", nm);
        e->next = g_registry; g_registry = e;
    } else free(e->svg);
    e->svg = strdup(svg);
    return 0;
}

/* The graph drawn last, for `graph export'. */
static char *g_current_svg = NULL;
static void graph_current_free(void){ free(g_current_svg); g_current_svg = NULL; }
void graph_set_current(const char *svg){
    static int at_registered = 0;
    if (!at_registered){ atexit(graph_current_free); at_registered = 1; }
    char *cp = strdup(svg);
    free(g_current_svg); g_current_svg = cp;
}

/* parse name(NAME[, replace]) out of an option string */
static int parse_name_opt(const char *opts, char *nm, size_t nn, int *replace){
    char arg[128];
    *replace = 0; nm[0] = 0;
    if (!opt_find_nth(opts, "name", 0, arg, sizeof arg)) return 0;
    char *cm = strchr(arg, ',');
    if (cm){ *cm = 0; if (strstr(cm+1, "replace")) *replace = 1; }
    char *p = arg; while (*p==' ') p++;
    char *e = p + strlen(p); while (e>p && e[-1]==' ') *--e = 0;
    snprintf(nm, nn, "%s", p);
    return nm[0] != 0;
}

/* Common tail for twoway / graph box: render into memory, then route to
 * the registry (name()), a file (saving() or NAME.svg or tea_graph.svg),
 * and the web Plots hook.  Returns 0 or an rc. */
static char g_emit_fname[512]; static int g_emit_explicit;
static int graph_emit(Cmd *c, void (*render)(void*, FILE*), void *ctx, size_t npts){
    char *body = NULL; size_t blen = 0;
    FILE *m = open_memstream(&body, &blen);
    if (!m){ tea_err("graph: out of memory\n"); return 909; }
    render(ctx, m);
    fclose(m);

    char nm[64]; int replace = 0;
    int named = parse_name_opt(c->options, nm, sizeof nm, &replace);
    if (named){
        int rc = registry_put(nm, body, replace);
        if (rc){ free(body); return rc; }
    }
    graph_set_current(body);
    char fname[512] = "";
    int explicit_save = opt_find_nth(c->options, "saving", 0, fname, sizeof fname);
    if (explicit_save) saving_name(fname);
    if (explicit_save) unquote(fname);
    if (!explicit_save){
        if (named) snprintf(fname, sizeof fname, "%s.svg", nm);
        else       snprintf(fname, sizeof fname, "tea_graph.svg");
    }
    FILE *o = fopen(fname, "w");
    if (!o){ tea_err("graph: cannot write %s\n", fname); free(body); return 603; }
    fwrite(body, 1, blen, o);
    fclose(o);
    free(body);
    snprintf(g_emit_fname, sizeof g_emit_fname, "%s", fname); g_emit_explicit = explicit_save || named;
    if (!c->quiet) printf("(graph written to %s, n=%zu)\n", fname, npts);
#ifdef __EMSCRIPTEN__
    tea_wasm_graph_notify(fname);
#endif
    return 0;
}

/* graph combine: nest each stored SVG (which carries its own viewBox) in
 * a cols() grid.  A nested <svg> with x/y/width/height scales cleanly. */
static int do_graph_combine(Cmd *c){
    char names[16][64]; int nn = 0;
    const char *p = c->varlist;
    while (*p && nn < 16){
        while (*p==' ') p++;
        if (!*p) break;
        int w = 0;
        while (*p && *p!=' ' && w+1<64) names[nn][w++] = *p++;
        names[nn][w] = 0; nn++;
    }
    if (nn < 1){ tea_err("graph combine: at least one graph name required\n"); return 198; }
    GEntry *ent[16];
    for (int i=0;i<nn;i++){
        ent[i] = registry_find(names[i]);
        if (!ent[i]){ tea_err("graph combine: graph %s not found (was it made with name(%s)?)\n",
                              names[i], names[i]); return 111; }
    }
    char carg[32];
    int cols = opt_find_nth(c->options, "cols", 0, carg, sizeof carg) ? atoi(carg) : 0;
    if (opt_find_nth(c->options, "rows", 0, carg, sizeof carg)){
        int rows = atoi(carg);
        if (rows > 0) cols = (nn + rows - 1) / rows;
    }
    if (cols <= 0) cols = (nn > 1) ? 2 : 1;
    if (cols > nn) cols = nn;
    int rows = (nn + cols - 1) / cols;

    char title[128]="", note[128]="";
    if (opt_find_nth(c->options,"title",0,title,sizeof title)) unquote(title);
    if (opt_find_nth(c->options,"note", 0,note, sizeof note))  unquote(note);
    int mt = title[0] ? 34 : 0, mb = note[0] ? 18 : 0;
    int CW = cols*GW, CH = rows*GH + mt + mb;

    char *body = NULL; size_t blen = 0;
    FILE *m = open_memstream(&body, &blen);
    if (!m){ tea_err("graph: out of memory\n"); return 909; }
    fprintf(m, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" "
               "viewBox=\"0 0 %d %d\" font-family=\"Helvetica,Arial,sans-serif\">\n",
               CW, CH, CW, CH);
    fprintf(m, "<rect width=\"%d\" height=\"%d\" fill=\"white\"/>\n", CW, CH);
    char esc[256];
    if (title[0]){
        g_xml_escape(title, esc, sizeof esc);
        fprintf(m, "<text x=\"%d\" y=\"22\" text-anchor=\"middle\" font-size=\"17\" font-weight=\"bold\">%s</text>\n", CW/2, esc);
    }
    for (int i=0;i<nn;i++){
        int r2 = i / cols, c2 = i % cols;
        /* the stored document is a complete <svg>; as a child element with
         * x/y it renders scaled into its cell via its own viewBox. */
        const char *doc = ent[i]->svg;
        const char *tagend = strchr(doc, '>');
        if (!tagend){ fclose(m); free(body); tea_err("graph combine: malformed stored SVG\n"); return 499; }
        fprintf(m, "<svg x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\">\n",
                c2*GW, mt + r2*GH, GW, GH, GW, GH);
        fputs(tagend+1, m);            /* body + its own </svg> closes ours? no: */
        /* the stored doc ends with </svg>\n which closes THIS nested element —
         * exactly one open tag was replaced by ours, so nesting balances. */
    }
    if (note[0]){
        g_xml_escape(note, esc, sizeof esc);
        fprintf(m, "<text x=\"12\" y=\"%d\" font-size=\"10\" fill=\"#555555\">%s</text>\n", CH-6, esc);
    }
    fprintf(m, "</svg>\n");
    fclose(m);

    char nm[64]; int replace=0;
    int named = parse_name_opt(c->options, nm, sizeof nm, &replace);
    if (named){
        int rc = registry_put(nm, body, replace);
        if (rc){ free(body); return rc; }
    }
    graph_set_current(body);
    char fname[512]="";
    int explicit_save = opt_find_nth(c->options,"saving",0,fname,sizeof fname);
    if (explicit_save) saving_name(fname);
    if (explicit_save) unquote(fname);
    if (!explicit_save){
        if (named) snprintf(fname,sizeof fname,"%s.svg",nm);
        else       snprintf(fname,sizeof fname,"tea_graph.svg");
    }
    FILE *o = fopen(fname,"w");
    if (!o){ tea_err("graph: cannot write %s\n", fname); free(body); return 603; }
    fwrite(body,1,blen,o); fclose(o); free(body);
    if (!c->quiet) printf("(graph written to %s, %d panels)\n", fname, nn);
#ifdef __EMSCRIPTEN__
    tea_wasm_graph_notify(fname);
#endif
    return 0;
}

/* ======================================================================== */
/* command parsers                                                          */
/* ======================================================================== */

/* trampoline ctx for graph_emit */
typedef struct { const GSpec *g; } TwCtx;
static void tw_render(void *v, FILE *o){ render_twoway(((TwCtx*)v)->g, o); }

/* ---- options tea does not draw ------------------------------------------
 * twoway used to pass over every option it did not know.  Now an option
 * that changes what Stata draws, and that tea does not draw, is named in
 * a warning, once for each graph.  Options that only tune the look of
 * something tea draws in its own way (sizes, margins, regions, schemes)
 * are passed over as before. */
static char g_undrawn[512];
static void graph_note_undrawn(const char *nm){
    char key[80]; snprintf(key, sizeof key, " %s,", nm);
    if (strstr(g_undrawn, key)) return;
    if (strlen(g_undrawn) + strlen(key) + 1 < sizeof g_undrawn) strcat(g_undrawn, key);
}
static const char *g_who = "twoway";          /* the command as it was typed: twoway, scatter, line, histogram */
static void graph_undrawn_report(void){
    if (!g_undrawn[0]) return;
    size_t L = strlen(g_undrawn); if (L && g_undrawn[L-1]==',') g_undrawn[L-1] = 0;
    tea_err("warning: %s: not drawn by tea:%s\n", g_who, g_undrawn);
    g_undrawn[0] = 0;
}
static int name_in(const char *nm, const char *const *list){
    for (int i=0; list[i]; i++) if (!strcmp(nm, list[i])) return 1;
    return 0;
}
/* the options of the whole graph that tea reads, or passes over knowingly */
static int is_global_opt(const char *nm){
    static const char *const read[] = { "title","subtitle","xtitle","ytitle","note","legend","yline","xline",
        "yscale","xscale","ylabel","ylab","xlabel","xlab","saving","name","nodraw","noview", NULL };
    /* the look of the frame, which tea has one of; everything else that
     * is not drawn is named in the warning (caption(), aspectratio(), ...) */
    static const char *const look[] = { "graphregion","plotregion","scheme","xsize","ysize",
        "scale","iscale","imargin","margin", NULL };
    return name_in(nm, read) || name_in(nm, look);
}
static int is_series_opt(const char *nm){
    static const char *const so[] = { "lcolor","clcolor","mcolor","color","lpattern","clpattern","lwidth","clwidth",
        "msymbol","msym","msize","mlabel","mlabcolor","mlabposition","bwidth","mean","adjust","sort",
        "mlabsize","mlabgap", NULL };
    return name_in(nm, so);
}
/* "text", suboptions -> text.  Several quoted pieces are lines; tea
 * writes them as one, with a blank between. */
static void title_text(char *s){
    int q = 0; char *cm = NULL;
    for (char *p = s; *p; p++){ if (*p=='"') q = !q; else if (*p==',' && !q){ cm = p; break; } }
    if (cm && strchr(s,'"')) *cm = 0;            /* a comma outside the quotes begins suboptions */
    char out[512]; size_t k = 0; int inq = 0, any_q = (strchr(s,'"') != NULL);
    if (!any_q){ unquote(s); return; }
    for (char *p = s; *p; p++){
        if (*p=='"'){ if (inq){ inq = 0; } else { inq = 1; if (k && k+1 < sizeof out) out[k++] = ' '; } continue; }
        if (inq && k+1 < sizeof out) out[k++] = *p;
    }
    out[k] = 0;
    memcpy(s, out, k+1);
}
/* lwidth(thin | medium | thick | ... | number) in pixels */
static double line_width(const char *a){
    static const struct { const char *n; double w; } tab[] = {
        {"none",0.01},{"vvvthin",0.4},{"vvthin",0.5},{"vthin",0.75},{"thin",1.0},{"medthin",1.25},{"medium",1.5},
        {"medthick",2.0},{"thick",2.6},{"vthick",3.4},{"vvthick",4.5},{"vvvthick",6.0},{NULL,0} };
    for (int i=0; tab[i].n; i++) if (!strcmp(a, tab[i].n)) return tab[i].w;
    char *e; double v = strtod(a[0]=='*' ? a+1 : a, &e);
    if (e != a && !*e && v > 0) return a[0]=='*' ? 1.5*v : fmax(0.4, v*4.0);
    graph_note_undrawn("lwidth() of that kind");
    return 0;
}
/* msize(small | medium | large | ...) as a radius in pixels */
static double marker_size(const char *a){
    static const struct { const char *n; double r; } tab[] = {
        {"vtiny",1.0},{"tiny",1.3},{"vsmall",1.7},{"small",2.2},{"medsmall",2.6},{"medium",3.0},{"medlarge",3.6},
        {"large",4.4},{"vlarge",5.4},{"huge",6.6},{"vhuge",8.0},{"ehuge",10.0},{NULL,0} };
    for (int i=0; tab[i].n; i++) if (!strcmp(a, tab[i].n)) return tab[i].r;
    char *e; double v = strtod(a[0]=='*' ? a+1 : a, &e);
    if (e != a && !*e && v > 0) return a[0]=='*' ? 3.0*v : fmax(0.8, v*1.5);
    graph_note_undrawn("msize() of that kind");
    return 0;
}
/* msymbol(O D T S X + p i, small in lower case, hollow with h; or the names) */
static void marker_shape(const char *a, GSeries *S){
    static const struct { const char *n; int shape, hollow, small; } tab[] = {
        {"O",MK_CIRCLE,0,0},{"o",MK_CIRCLE,0,1},{"Oh",MK_CIRCLE,1,0},{"oh",MK_CIRCLE,1,1},
        {"circle",MK_CIRCLE,0,0},{"smcircle",MK_CIRCLE,0,1},{"circle_hollow",MK_CIRCLE,1,0},{"smcircle_hollow",MK_CIRCLE,1,1},
        {"D",MK_DIAMOND,0,0},{"d",MK_DIAMOND,0,1},{"Dh",MK_DIAMOND,1,0},{"dh",MK_DIAMOND,1,1},
        {"diamond",MK_DIAMOND,0,0},{"smdiamond",MK_DIAMOND,0,1},{"diamond_hollow",MK_DIAMOND,1,0},{"smdiamond_hollow",MK_DIAMOND,1,1},
        {"T",MK_TRIANGLE,0,0},{"t",MK_TRIANGLE,0,1},{"Th",MK_TRIANGLE,1,0},{"th",MK_TRIANGLE,1,1},
        {"triangle",MK_TRIANGLE,0,0},{"smtriangle",MK_TRIANGLE,0,1},{"triangle_hollow",MK_TRIANGLE,1,0},{"smtriangle_hollow",MK_TRIANGLE,1,1},
        {"S",MK_SQUARE,0,0},{"s",MK_SQUARE,0,1},{"Sh",MK_SQUARE,1,0},{"sh",MK_SQUARE,1,1},
        {"square",MK_SQUARE,0,0},{"smsquare",MK_SQUARE,0,1},{"square_hollow",MK_SQUARE,1,0},{"smsquare_hollow",MK_SQUARE,1,1},
        {"X",MK_X,0,0},{"x",MK_X,0,1},{"smx",MK_X,0,1},
        {"+",MK_PLUS,0,0},{"plus",MK_PLUS,0,0},{"smplus",MK_PLUS,0,1},
        {"p",MK_POINT,0,0},{"point",MK_POINT,0,0},{NULL,0,0,0} };
    if (!strcmp(a,"i") || !strcmp(a,"none")){ S->msym_none = 1; return; }
    for (int i=0; tab[i].n; i++) if (!strcmp(a, tab[i].n)){
        S->mshape = tab[i].shape; S->mhollow = tab[i].hollow; S->msym_set = 1;
        if (tab[i].small && S->msize <= 0) S->msize = 2.2;
        return; }
    graph_note_undrawn("msymbol() of that kind");
}

/* the k-th word of a style option that lists one value for each y
 * variable -- lcolor(navy maroon) -- or the whole text when it is one word */
static const char *kth_word(const char *arg, int k, int nk, char *buf, size_t n){
    if (nk <= 1 || !strchr(arg, ' ') || strchr(arg, '"')) return arg;
    const char *q = arg; int w = 0;
    while (*q){
        while (*q==' ') q++;
        if (!*q) break;
        const char *e = q; while (*e && *e!=' ') e++;
        if (w == k){ snprintf(buf, n, "%.*s", (int)(e-q), q); return buf; }
        w++; q = e;
    }
    return NULL;                       /* the list is shorter: this series keeps the default */
}

/* one series: kind, its y and x, its rows and its options.  k of nk: its
 * place among the y variables of one plot (scatter y1 y2 x). */
static int add_series(Cmd *c, const char *kind, const char *yv, const char *xv,
                      const char *ifexp, long in_lo, long in_hi, const char *wexp, const char *opts,
                      int k, int nk, GSpec *g){
    if (g->ns >= 32){ tea_err("twoway: at most 32 series\n"); return 198; }
    GSeries *S = &g->s[g->ns];
    memset(S, 0, sizeof *S);
    S->mlabpos = 3; S->bwidth = 0.8;
    int fit = 0;
    if      (!strcmp(kind,"scatter") || !strcmp(kind,"sc")) S->kind = GS_SCATTER;
    else if (!strcmp(kind,"line"))      S->kind = GS_LINE;
    else if (!strcmp(kind,"connected")){ S->kind = GS_LINE; S->connected = 1; }
    else if (!strcmp(kind,"lowess"))    S->kind = GS_LOWESS;
    else if (!strcmp(kind,"lfit")){ S->kind = GS_LINE; fit = 1; }
    else if (!strcmp(kind,"qfit")){ S->kind = GS_LINE; fit = 2; }
    else { tea_err("twoway: unknown plot type `%s' (tea has: scatter line connected tsline lowess lfit qfit)\n", kind); return 198; }
    /* weights size the markers of a scatter and enter a fit; a line and
     * a smooth have none, in Stata as here */
    if (wexp && wexp[0] && !(S->kind == GS_SCATTER || S->connected || fit)){
        tea_err("%s: weights are not supported by `%s'\n", g_who, kind); return 101; }
    int yi = gvar_num(c, yv, g_who); if (yi < 0) return 111;
    int xi = gvar_num(c, xv, g_who); if (xi < 0) return 111;

    /* per-series options */
    char mlabvar[64] = "", wb[128];
    const char *cur = opts; char nm[64], arg0[512];
    while (opt_next(&cur, nm, sizeof nm, arg0, sizeof arg0)){
        int style = !strcmp(nm,"lcolor")||!strcmp(nm,"clcolor")||!strcmp(nm,"mcolor")||!strcmp(nm,"color")
                 || !strcmp(nm,"lpattern")||!strcmp(nm,"clpattern")||!strcmp(nm,"lwidth")||!strcmp(nm,"clwidth")
                 || !strcmp(nm,"msymbol")||!strcmp(nm,"msym")||!strcmp(nm,"msize");
        const char *arg = style ? kth_word(arg0, k, nk, wb, sizeof wb) : arg0;
        if (!arg) continue;
        if      (!strcmp(nm,"lcolor")||!strcmp(nm,"clcolor"))
            snprintf(S->color,sizeof S->color,"%s",color_hex(arg));
        else if (!strcmp(nm,"mcolor")){
            const char *hx = color_hex(arg);
            snprintf(S->mcol,sizeof S->mcol,"%s",hx);
            if (S->kind == GS_SCATTER && !S->color[0]) snprintf(S->color,sizeof S->color,"%s",hx);
        }
        else if (!strcmp(nm,"color")){ const char *hx = color_hex(arg); snprintf(S->color,sizeof S->color,"%s",hx); snprintf(S->mcol,sizeof S->mcol,"%s",hx); }
        else if (!strcmp(nm,"lpattern")||!strcmp(nm,"clpattern")) snprintf(S->lpattern,sizeof S->lpattern,"%s",arg);
        else if (!strcmp(nm,"lwidth")||!strcmp(nm,"clwidth")){ S->lwidth = line_width(arg); }
        else if (!strcmp(nm,"msymbol")||!strcmp(nm,"msym")){ marker_shape(arg, S); }
        else if (!strcmp(nm,"msize")){ S->msize = marker_size(arg); }
        else if (!strcmp(nm,"mlabel"))   snprintf(mlabvar,sizeof mlabvar,"%s",arg);
        else if (!strcmp(nm,"mlabcolor"))snprintf(S->mlabcolor,sizeof S->mlabcolor,"%s",color_hex(arg));
        else if (!strcmp(nm,"mlabposition")) S->mlabpos = atoi(arg);
        else if (!strcmp(nm,"bwidth"))   S->bwidth = atof(arg);
        else if (!strcmp(nm,"mean"))     S->lw_mean = 1;
        else if (!strcmp(nm,"adjust"))   S->lw_adjust = 1;
        else if (!strcmp(nm,"sort"))     S->do_sort = 1;
        /* axis-level options are legal inside a series in Stata and apply
         * to the whole graph — merge upward (first one wins) */
        else if (!strcmp(nm,"xtitle")){ if(!g->xtitle_set){ char a[512]; snprintf(a,sizeof a,"%s",arg0); title_text(a); snprintf(g->xtitle,sizeof g->xtitle,"%s",a); g->xtitle_set=1; } }
        else if (!strcmp(nm,"ytitle")){ if(!g->ytitle_set){ char a[512]; snprintf(a,sizeof a,"%s",arg0); title_text(a); snprintf(g->ytitle,sizeof g->ytitle,"%s",a); g->ytitle_set=1; } }
        else if (!strcmp(nm,"title")) { if(!g->title[0]) { char a[512]; snprintf(a,sizeof a,"%s",arg0); title_text(a); snprintf(g->title, sizeof g->title, "%s",a);} }
        else if (!strcmp(nm,"mlabsize") || !strcmp(nm,"mlabgap")) { /* the size of a label: tea has one */ }
        else { /* an option of the graph written inside the plot is read with
                * the others; one that is not drawn is named there too */ }
    }
    long n = collect_series(c->f, yi, xi, ifexp, in_lo, in_hi, mlabvar[0]?mlabvar:NULL,
                            wexp, &S->w, &S->x, &S->y, &S->mlab);
    if (n == -2){ free(S->x); free(S->y); free(S->w); return 402; }
    if (n < 0) return 198;
    S->n = (size_t)n;
    g->ns++;                                   /* from here gspec_free owns the data */
    /* a line joins its points in the order of the data, as in Stata,
     * unless sort is given; a smooth or a fit needs them in x order.
     * (Until v1.6.100 tea's twoway sorted every line.) */
    if (S->kind == GS_LOWESS || fit || (S->kind == GS_LINE && S->do_sort))
        series_sort_x(S->x, S->y, S->mlab, S->w, S->n);
    if (S->kind == GS_LOWESS)
        lowess_smooth(S->x, S->y, S->n, S->bwidth, S->lw_mean, S->lw_adjust);
    if (fit && S->n >= (size_t)(fit+1)){
        /* the least-squares line, or parabola, over the range of x */
        double sx[5]={0}, sy[3]={0}; double x0 = S->x[0], x1 = S->x[S->n-1];
        double sc = fabs(x1) > fabs(x0) ? fabs(x1) : fabs(x0); if (sc == 0) sc = 1;
        for (size_t r=0;r<S->n;r++){ double u = S->x[r]/sc, p = S->w ? S->w[r] : 1;
            for (int q=0;q<5;q++){ sx[q] += p; if (q<3) sy[q] += p*S->y[r]; p *= u; } }
        double b[3] = {0,0,0};
        if (fit == 1){
            double d = sx[0]*sx[2] - sx[1]*sx[1];
            if (d != 0){ b[1] = (sx[0]*sy[1] - sx[1]*sy[0])/d; b[0] = (sy[0] - b[1]*sx[1])/sx[0]; }
        } else {
            double A[3][4] = {{sx[0],sx[1],sx[2],sy[0]},{sx[1],sx[2],sx[3],sy[1]},{sx[2],sx[3],sx[4],sy[2]}};
            for (int p=0;p<3;p++){
                int best=p; for (int r=p+1;r<3;r++) if (fabs(A[r][p])>fabs(A[best][p])) best=r;
                if (best!=p) for (int q=0;q<4;q++){ double t=A[p][q]; A[p][q]=A[best][q]; A[best][q]=t; }
                if (A[p][p]==0) continue;
                for (int r=0;r<3;r++) if (r!=p){ double f=A[r][p]/A[p][p]; for (int q=p;q<4;q++) A[r][q]-=f*A[p][q]; }
            }
            for (int p=0;p<3;p++) b[p] = A[p][p]!=0 ? A[p][3]/A[p][p] : 0;
        }
        int m = fit == 1 ? 2 : 60;
        double *X = malloc((size_t)m*sizeof *X), *Y = malloc((size_t)m*sizeof *Y);
        for (int q=0;q<m;q++){ double xx = x0 + (x1-x0)*q/(m-1), u = xx/sc; X[q]=xx; Y[q]=b[0]+b[1]*u+b[2]*u*u; }
        if (S->mlab){ for (size_t r=0;r<S->n;r++) free(S->mlab[r]); free(S->mlab); S->mlab = NULL; }
        free(S->x); free(S->y); free(S->w); S->w = NULL; S->x = X; S->y = Y; S->n = (size_t)m;
    }
    /* the key of the legend is the variable's label, as in Stata, or its name */
    { const char *yl = c->f->vars[yi].vlabel[0] ? c->f->vars[yi].vlabel : yv;
      const char *xl = c->f->vars[xi].vlabel[0] ? c->f->vars[xi].vlabel : xv;
      if (fit) snprintf(S->legend_label, sizeof S->legend_label, "Fitted values");
      else snprintf(S->legend_label, sizeof S->legend_label, "%.80s%s", yl, S->kind==GS_LOWESS ? " (lowess)" : "");
      /* the titles of the axes, when none is given: the x variable's
       * label, and the y variable's when the graph has one y variable */
      if (!g->xdef_n){
          snprintf(g->xdef, sizeof g->xdef, "%.95s", xl); g->xdef_n = 1;
          /* dates on the axis are written as dates, as in Stata */
          const char *xf = c->f->vars[xi].format;
          if (strncmp(xf, "%t", 2) && xi == c->f->ts_time) xf = c->f->ts_fmt;
          if (!strncmp(xf, "%t", 2) && strlen(xf) < sizeof g->xfmt_def) snprintf(g->xfmt_def, sizeof g->xfmt_def, "%s", xf);
      }
      else if (strcmp(g->xdef, xl)) g->xdef_n = 2;
      if (!fit && S->kind != GS_LOWESS){
          if (!g->ydef_n){ snprintf(g->ydef, sizeof g->ydef, "%.95s", yl); g->ydef_n = 1; }
          else if (strcmp(g->ydef, yl)) g->ydef_n = 2;
      } }
    return 0;
}

/* a plot's text: `kind y1 [y2 ...] x [if EXPR] [in RANGE] [, opts]`.  Each
 * y variable is a series.  (Until v1.6.100 the words after the second were
 * passed over: `line y1 y2 x' drew y1 against y2.) */
static int parse_series(Cmd *c, const char *spec, const char *global_if, long gin_lo, long gin_hi,
                        const char *global_w, GSpec *g){
    char kind[24]; int k = 0;
    const char *p = spec; while (*p==' ') p++;
    while (*p && !isspace((unsigned char)*p) && *p!=',' && k+1<(int)sizeof kind) kind[k++]=*p++;
    kind[k]=0;
    char vars[17][64]; int nvars = 0;
    char ifx[512]=""; char opts[1024]=""; long in_lo = gin_lo, in_hi = gin_hi;
    char wx[256]="";
    if (global_w && global_w[0]) snprintf(wx, sizeof wx, "%s", global_w);
    for (;;){
        while (*p==' ') p++;
        if (!*p) break;
        if (*p==','){ p++; while(*p==' ')p++; snprintf(opts,sizeof opts,"%s",p); break; }
        if (*p=='['){
            /* [aweight=exp], [fw=exp], [pw=exp], [weight=exp] */
            char wt[24]; int tw = 0; p++;
            while (*p==' ') p++;
            while (*p && *p!='=' && *p!=']' && *p!=' ' && tw+1<(int)sizeof wt) wt[tw++] = *p++;
            wt[tw] = 0;
            while (*p==' ') p++;
            if (*p != '='){ tea_err("%s: a weight is written [aweight=exp]\n", g_who); return 198; }
            p++;
            int ww = 0;
            while (*p && *p!=']' && ww+1<(int)sizeof wx) wx[ww++] = *p++;
            wx[ww] = 0;
            if (*p != ']'){ tea_err("%s: a weight is written [aweight=exp]\n", g_who); return 198; }
            p++;
            size_t L = strlen(wt);
            int okw = L >= 1 && (!strncmp(wt, "weight", L) || (L >= 2 && (!strncmp(wt, "aweight", L) || !strncmp(wt, "fweight", L) || !strncmp(wt, "pweight", L))));
            if (!okw){ tea_err("%s: %s is not supported by this command (aweight, fweight, pweight)\n", g_who, wt[0]?wt:"this weight"); return 101; }
            continue;
        }
        if (!strncmp(p,"if ",3) || !strncmp(p,"if(",3)){
            p += 2;
            int d=0, iw=0, inq=0;
            while (*p && iw+1<(int)sizeof ifx){
                if (*p=='"') inq=!inq;
                else if (!inq && *p=='(') d++;
                else if (!inq && *p==')') d--;
                else if (!inq && d==0 && (*p==',' || *p=='[')) break;
                else if (!inq && d==0 && !strncmp(p," in ",4) && (isdigit((unsigned char)p[4]) || p[4]=='f' || p[4]=='l' || p[4]=='-')) break;
                ifx[iw++]=*p++;
            }
            ifx[iw]=0;
            while (iw>0 && ifx[iw-1]==' ') ifx[--iw]=0;
            continue;
        }
        if (!strncmp(p,"in ",3)){
            p += 3; while (*p==' ') p++;
            char rb[64]; int rw=0;
            while (*p && *p!=' ' && *p!=',' && rw+1<(int)sizeof rb) rb[rw++]=*p++;
            rb[rw]=0;
            long N = (long)c->f->nobs, a = 1, b = N;
            char *sl = strchr(rb,'/');
            const char *as = rb, *bs = sl ? sl+1 : rb;
            if (sl) *sl = 0;
            a = (!strcmp(as,"f")||!strcmp(as,"F")) ? 1 : (!strcmp(as,"l")||!strcmp(as,"L")) ? N : atol(as);
            b = (!strcmp(bs,"f")||!strcmp(bs,"F")) ? 1 : (!strcmp(bs,"l")||!strcmp(bs,"L")) ? N : atol(bs);
            if (a < 0) a = N + a + 1;
            if (b < 0) b = N + b + 1;
            if (a < 1 || b < a){ tea_err("twoway: in %s: not a range of observations\n", rb); return 198; }
            in_lo = a; in_hi = b;
            continue;
        }
        if (nvars >= 17){ tea_err("twoway: more than 16 y variables in one plot\n"); return 103; }
        int w=0;
        while (*p && !isspace((unsigned char)*p) && *p!=',' && w+1<64) vars[nvars][w++]=*p++;
        vars[nvars][w]=0; nvars++;
    }
    if (!strcmp(kind, "tsline")){
        /* tsline y1 y2 is line y1 y2 against the time variable of tsset */
        if (c->f->ts_time < 0){ tea_err("tsline: time variable not set; use tsset\n"); return 111; }
        if (nvars < 1){ tea_err("tsline: a plot needs `tsline yvar'\n"); return 198; }
        if (nvars >= 17){ tea_err("twoway: more than 16 y variables in one plot\n"); return 103; }
        snprintf(vars[nvars++], 64, "%s", c->f->vars[c->f->ts_time].name);
        snprintf(kind, sizeof kind, "line");
    }
    if (nvars < 2){ tea_err("%s: a plot needs `%s yvar xvar'\n", g_who, kind[0]?kind:"scatter"); return 198; }

    /* combine a global (top-level) if with the per-series if */
    char combined[1100];
    if (global_if && global_if[0] && ifx[0])
        snprintf(combined,sizeof combined,"(%s) & (%s)", global_if, ifx);
    else if (global_if && global_if[0])
        snprintf(combined,sizeof combined,"%s", global_if);
    else
        snprintf(combined,sizeof combined,"%s", ifx);
    for (int y=0; y<nvars-1; y++){
        int rc = add_series(c, kind, vars[y], vars[nvars-1], combined, in_lo, in_hi, wx, opts, y, nvars-1, g);
        if (rc) return rc;
    }
    return 0;
}

/* 1 2 3, lcolor(gs10) lpattern(dash) lwidth(thin): the values and the look */
static void parse_reflines(const char *arg0, double *v, char pat[][16], char col[][48], double *w, int *n){
    char arg[512]; snprintf(arg, sizeof arg, "%s", arg0);
    char *cm = strchr(arg, ',');
    char sub[256]=""; if (cm){ *cm=0; snprintf(sub,sizeof sub,"%s",cm+1); }
    char p1[16]="", c1[48]=""; double w1 = 0;
    const char *c2=sub; char n2[64], a2[128];
    while (opt_next(&c2,n2,sizeof n2,a2,sizeof a2)){
        if (!strcmp(n2,"lpattern")) snprintf(p1,sizeof p1,"%s",a2);
        else if (!strcmp(n2,"lcolor")) snprintf(c1,sizeof c1,"%s",color_hex(a2));
        else if (!strcmp(n2,"lwidth")) w1 = line_width(a2);
        else if (!strcmp(n2,"lstyle") || !strcmp(n2,"axis") || !strcmp(n2,"extend") || !strcmp(n2,"noextend")) {}
        else graph_note_undrawn(n2);
    }
    const char *q = arg;
    while (*q && *n < GMAXREF){
        char *e; double x = strtod(q, &e);
        if (e == q){ if (*q) q++; continue; }
        v[*n] = x; snprintf(pat[*n],16,"%s",p1); snprintf(col[*n],48,"%s",c1); w[*n] = w1; (*n)++;
        q = e;
    }
}
/* xlabel() or ylabel(): a rule lo(step)hi, a list of values, #n; then
 * , format(%9.2f) nogrid ... */
static void parse_axis_label(const char *arg0, GLab *L){
    char arg[512]; snprintf(arg, sizeof arg, "%s", arg0);
    char *cm = NULL; { int d=0; for (char *q=arg;*q;q++){ if(*q=='(')d++; else if(*q==')')d--; else if(*q==',' && d==0){ cm=q; break; } } }
    char sub[256]=""; if (cm){ *cm=0; snprintf(sub,sizeof sub,"%s",cm+1); }
    const char *c2=sub; char n2[64], a2[128];
    while (opt_next(&c2,n2,sizeof n2,a2,sizeof a2)){
        if (!strcmp(n2,"format")) snprintf(L->fmt,sizeof L->fmt,"%s",a2);
        else if (!strcmp(n2,"nogrid")) L->nogrid = 1;
        else if (!strcmp(n2,"grid")) L->nogrid = 0;
        else if (!strcmp(n2,"angle") || !strcmp(n2,"labsize") || !strcmp(n2,"labcolor") || !strcmp(n2,"labgap")
              || !strcmp(n2,"tlength") || !strcmp(n2,"tlcolor") || !strcmp(n2,"tlwidth") || !strcmp(n2,"tposition")
              || !strcmp(n2,"glcolor") || !strcmp(n2,"glwidth") || !strcmp(n2,"glpattern") || !strcmp(n2,"gmin")
              || !strcmp(n2,"gmax") || !strcmp(n2,"nolabels") || !strcmp(n2,"noticks") || !strcmp(n2,"axis")
              || !strcmp(n2,"alternate") || !strcmp(n2,"norescale") || !strcmp(n2,"add") || !strcmp(n2,"custom")) {}
        else if (!strcmp(n2,"valuelabel") || !strcmp(n2,"valuelabels")) graph_note_undrawn("valuelabel");
        else graph_note_undrawn(n2);
    }
    const char *q = arg; while (*q==' ') q++;
    if (!*q || !strcmp(q,"none")) return;
    if (*q == '#'){ long t = strtol(q+1, NULL, 10); if (t >= 2 && t <= 40) L->target = (int)t; return; }
    double lo, st, hi; char tail[8];
    if (sscanf(q,"%lf(%lf)%lf %7s",&lo,&st,&hi,tail)==3 && st>0 && hi>lo && (hi-lo)/st <= 62){
        L->has_rule=1; L->lo=lo; L->step=st; L->hi=hi; return; }
    /* a list: numbers, and rules among them; a quoted text after a value
     * is that tick's own label, which tea does not draw */
    int told = 0;
    while (*q && L->nv < 64){
        while (*q==' ') q++;
        if (*q=='"'){ q++; while (*q && *q!='"') q++; if (*q) q++; if (!told){ graph_note_undrawn("the text of a tick"); told=1; } continue; }
        char *e; double x = strtod(q, &e);
        if (e == q){ q++; continue; }
        if (*e=='('){
            char *e2; double stp = strtod(e+1, &e2);
            if (*e2==')'){ char *e3; double top = strtod(e2+1, &e3);
                if (e3 != e2+1 && stp > 0 && top >= x){
                    for (double t=x; t <= top + stp*1e-9 && L->nv < 64; t += stp) L->v[L->nv++] = t;
                    q = e3; continue; } }
        }
        L->v[L->nv++] = x; q = e;
    }
}
/* legend(off | order(1 "text" 2 "text") label(2 "text") position(#) ring(0) rows(#) ...) */
static void parse_legend(const char *arg, GSpec *g){
    const char *c2=arg; char n2[64], a2[512];
    while (opt_next(&c2,n2,sizeof n2,a2,sizeof a2)){
        if (!strcmp(n2,"off")) g->legend_off = 1;
        else if (!strcmp(n2,"on")) g->legend_off = 0;
        else if (!strcmp(n2,"position") || !strcmp(n2,"pos")){ int p = atoi(a2); if (p >= 1 && p <= 12) g->leg_pos = p; }
        else if (!strcmp(n2,"order")){
            const char *q = a2; int last = -1;
            while (*q){
                while (*q==' ') q++;
                if (*q=='"'){
                    char t[96]; size_t k=0; q++;
                    while (*q && *q!='"'){ if (k+1<sizeof t) t[k++]=*q; q++; }
                    t[k]=0; if (*q) q++;
                    if (last >= 0){ snprintf(g->leg_text[last],96,"%s",t); g->leg_has[last]=1; }
                } else if (isdigit((unsigned char)*q)){
                    char *e; long s1 = strtol(q,&e,10); q = e;
                    if (s1 >= 1 && s1 <= g->ns && g->leg_norder < 32){ last = (int)s1-1; g->leg_order[g->leg_norder++] = last; }
                    else last = -1;
                } else if (*q=='-'){                      /* - "text": a line of text with no key */
                    q++; last = -1; graph_note_undrawn("legend(order(- \"text\"))");
                    while (*q==' ') q++;
                    if (*q=='"'){ q++; while (*q && *q!='"') q++; if (*q) q++; }
                } else if (*q) q++;
            }
        }
        else if (!strcmp(n2,"label") || !strcmp(n2,"lab")){
            char *e; long s1 = strtol(a2,&e,10);
            while (*e==' ') e++;
            if (s1 >= 1 && s1 <= g->ns){
                char t[512]; snprintf(t,sizeof t,"%s",e); unquote(t);
                snprintf(g->leg_text[s1-1],96,"%.95s",t); g->leg_has[s1-1]=1; }
        }
        else if (!strcmp(n2,"ring") || !strcmp(n2,"rows") || !strcmp(n2,"cols") || !strcmp(n2,"col") || !strcmp(n2,"row")
              || !strcmp(n2,"size") || !strcmp(n2,"region") || !strcmp(n2,"symxsize") || !strcmp(n2,"symysize")
              || !strcmp(n2,"keygap") || !strcmp(n2,"rowgap") || !strcmp(n2,"colgap") || !strcmp(n2,"bmargin")
              || !strcmp(n2,"nobox") || !strcmp(n2,"box") || !strcmp(n2,"span") || !strcmp(n2,"colfirst")
              || !strcmp(n2,"stack") || !strcmp(n2,"textfirst") || !strcmp(n2,"holes") || !strcmp(n2,"margin")
              || !strcmp(n2,"color") || !strcmp(n2,"justification") || !strcmp(n2,"bplacement") || !strcmp(n2,"textwidth")) {}
        else graph_note_undrawn(n2);
    }
}

static int parse_globals(const char *options, GSpec *g, const char *const *also){
    char arg[512];
    struct { const char *options; } cc = { options }, *c = &cc;
    if (opt_find_nth(c->options,"title", 0,arg,sizeof arg)){ title_text(arg); snprintf(g->title, sizeof g->title, "%s",arg); }
    if (opt_find_nth(c->options,"subtitle",0,arg,sizeof arg)){ title_text(arg); snprintf(g->subtitle,sizeof g->subtitle,"%s",arg); }
    if (opt_find_nth(c->options,"xtitle",0,arg,sizeof arg)){ title_text(arg); snprintf(g->xtitle,sizeof g->xtitle,"%s",arg); g->xtitle_set=1; }
    if (opt_find_nth(c->options,"ytitle",0,arg,sizeof arg)){ title_text(arg); snprintf(g->ytitle,sizeof g->ytitle,"%s",arg); g->ytitle_set=1; }
    if (!g->xl.fmt[0] && g->xfmt_def[0]) snprintf(g->xl.fmt, sizeof g->xl.fmt, "%s", g->xfmt_def);
    /* no title given for an axis: the variable's label, as in Stata */
    if (!g->xtitle_set && g->xdef_n == 1) snprintf(g->xtitle, sizeof g->xtitle, "%s", g->xdef);
    if (!g->ytitle_set && g->ydef_n == 1) snprintf(g->ytitle, sizeof g->ytitle, "%s", g->ydef);
    if (opt_find_nth(c->options,"note",  0,arg,sizeof arg)){ title_text(arg); snprintf(g->note,  sizeof g->note,  "%s",arg); }
    for (int i=0; opt_find_nth(c->options,"legend",i,arg,sizeof arg); i++) parse_legend(arg, g);
    for (int i=0; opt_find_nth(c->options,"yline",i,arg,sizeof arg); i++)
        parse_reflines(arg, g->yline_v, g->yline_pat, g->yline_col, g->yline_w, &g->nyline);
    for (int i=0; opt_find_nth(c->options,"xline",i,arg,sizeof arg); i++)
        parse_reflines(arg, g->xline_v, g->xline_pat, g->xline_col, g->xline_w, &g->nxline);
    if (opt_find_nth(c->options,"yscale",0,arg,sizeof arg)){
        char *r = strstr(arg,"range(");
        if (r){ double lo,hi; if (sscanf(r+6,"%lf %lf",&lo,&hi)==2){ g->has_yscale=1; g->ysc_lo=lo; g->ysc_hi=hi; } }
        if (strstr(arg,"log") || strstr(arg,"reverse")) graph_note_undrawn("yscale(log) or yscale(reverse)");
    }
    if (opt_find_nth(c->options,"xscale",0,arg,sizeof arg)){
        char *r = strstr(arg,"range(");
        if (r){ double lo,hi; if (sscanf(r+6,"%lf %lf",&lo,&hi)==2){ g->has_xscale=1; g->xsc_lo=lo; g->xsc_hi=hi; } }
        if (strstr(arg,"log") || strstr(arg,"reverse")) graph_note_undrawn("xscale(log) or xscale(reverse)");
    }
    if (opt_find_nth(c->options,"ylabel",0,arg,sizeof arg) || opt_find_nth(c->options,"ylab",0,arg,sizeof arg)) parse_axis_label(arg, &g->yl);
    if (opt_find_nth(c->options,"xlabel",0,arg,sizeof arg) || opt_find_nth(c->options,"xlab",0,arg,sizeof arg)) parse_axis_label(arg, &g->xl);
    /* an option tea does not draw is named, once: until v1.6.99 it was
     * passed over without a word */
    { const char *cur = c->options; char nm[64];
      while (opt_next(&cur, nm, sizeof nm, arg, sizeof arg))
          if (!is_global_opt(nm) && !is_series_opt(nm) && !(also && name_in(nm, also))) graph_note_undrawn(nm); }
    return 0;
}

/* the file the last graph went to, for the commands that open a viewer */
const char *graph_last_file(int *explicit_save);
const char *graph_last_file(int *explicit_save){ if (explicit_save) *explicit_save = g_emit_explicit; return g_emit_fname; }

/* split at || outside parentheses and quotes: scatter y x || lfit y x, opts */
static int split_bars(const char *text, char parts[][2048], int max){
    int n = 0, d = 0, q = 0; size_t w = 0;
    parts[0][0] = 0;
    for (const char *p = text; *p; p++){
        if (*p=='"') q = !q;
        else if (!q && *p=='(') d++;
        else if (!q && *p==')') d--;
        if (!q && d==0 && p[0]=='|' && p[1]=='|'){
            parts[n][w] = 0; p++;
            if (n+1 >= max) return -1;
            n++; w = 0; parts[n][0] = 0; continue;
        }
        if (w+1 < 2048) parts[n][w++] = *p;
    }
    parts[n][w] = 0;
    return n+1;
}
/* the options of a plot's text: what follows its first comma outside parentheses */
static const char *part_options(const char *part){
    int d = 0, q = 0;
    for (const char *p = part; *p; p++){
        if (*p=='"') q = !q;
        else if (!q && *p=='(') d++;
        else if (!q && *p==')') d--;
        else if (!q && d==0 && *p==',') return p+1;
    }
    return "";
}

/* The command line takes the first [weight=exp] it finds out of the
 * text, wherever it stands (cmd.c).  Where did it stand: outside the
 * parentheses (-1: it is for every plot) or inside the k-th plot? */
static int weight_word(const char *w, size_t L){
    return (L >= 2 && (!strncmp(w,"fweight",L) || !strncmp(w,"aweight",L) || !strncmp(w,"pweight",L) || !strncmp(w,"iweight",L)))
        || (L >= 4 && !strncmp(w,"frequency",L)) || (L >= 1 && !strncmp(w,"weight",L));
}
static int first_weight_plot(const char *args){
    int d = 0, q = 0, k = -1;
    for (const char *p = args; *p; p++){
        if (*p=='"'){ q = !q; continue; }
        if (q) continue;
        if (*p=='('){ if (d==0) k++; d++; }
        else if (*p==')') d--;
        else if (*p==',' && d==0) break;
        else if (*p=='[' && (p==args || p[-1]==' ')){
            const char *rb = strchr(p,']'), *eq = strchr(p,'=');
            if (!rb || !eq || eq > rb) continue;
            const char *w = p+1; while (*w==' ') w++;
            size_t L = 0; while (w+L < eq && w[L] != ' ') L++;
            if (weight_word(w, L)) return d > 0 ? k : -1;
        }
    }
    return -1;
}

/* The plots of a twoway graph into g, and its options into gopts.
 *   (scatter y x) (line y x), options            -- c->varlist, c->options
 *   scatter y x [if] || line y x, options        -- text
 * first: the plot type when the command is scatter or line itself. */
static int twoway_parse(Cmd *c, const char *first, GSpec *g, char *gopts, size_t ngo){
    gopts[0] = 0;
    const char *p = c->varlist; while (*p==' ') p++;
    if (!first && *p == '('){
        /* twoway (..) (..) [aw=w]: for every plot; (scatter y x [aw=w]) (..): for that one */
        int has_w = c->wtype >= 1 && c->wtype <= 4;
        int wplot = has_w ? first_weight_plot(c->args) : -2;
        int kplot = -1;
        while (*p){
            while (*p==' ') p++;
            if (!*p) break;
            if (p[0]=='|' && p[1]=='|'){ p += 2; continue; }         /* (..) || (..) */
            if (*p != '('){ tea_err("twoway: expected `(' starting a series, got `%s'\n", p); return 198; }
            p++;
            char spec[2048]; int w=0, d=1, inq=0;
            while (*p && d && w+1<(int)sizeof spec){
                if (*p=='"') inq=!inq;
                else if (!inq && *p=='(') d++;
                else if (!inq && *p==')'){ d--; if(!d){ p++; break; } }
                spec[w++]=*p++;
            }
            spec[w]=0;
            if (d){ tea_err("twoway: unbalanced parentheses in series\n"); return 198; }
            kplot++;
            int rc = parse_series(c, spec, c->ifexp, c->in_lo, c->in_hi,
                                  (has_w && (wplot == -1 || wplot == kplot)) ? c->wexp : NULL, g);
            if (rc) return rc;
            /* an option of the graph may stand inside a plot: (line y x, xline(5)) */
            const char *po = part_options(spec);
            size_t go = strlen(gopts);
            if (*po && go + strlen(po) + 2 < ngo) snprintf(gopts+go, ngo-go, " %s", po);
        }
        { size_t L = strlen(c->options), G = strlen(gopts);       /* the graph's own options come first */
          if (L + G + 2 < ngo){ memmove(gopts + L + (G?1:0), gopts, G + 1); memcpy(gopts, c->options, L); if (G) gopts[L] = ' '; } }
    } else {
        /* the form without parentheses, from the text as it was typed:
         * each part between || is a plot, with its own if, in and options;
         * the options of the graph may stand in any of them */
        static char parts[16][2048];
        char text[4200];
        const char *a = c->args; while (*a==' ') a++;
        snprintf(text, sizeof text, "%s%s%s", first ? first : "", first ? " " : "", a);
        int np = split_bars(text, parts, 16);
        if (np < 0){ tea_err("twoway: more than 16 plots joined by ||\n"); return 198; }
        size_t go = 0;
        for (int i=0;i<np;i++){
            const char *q = parts[i]; while (*q==' ') q++;
            const char *po = part_options(q);
            if (*po && go + strlen(po) + 2 < ngo) go += (size_t)snprintf(gopts+go, ngo-go, "%s%s", go?" ":"", po);
            if (!*q || *q==',') continue;                              /* || , options of the graph */
            char spec[2048];
            if (*q=='('){                                              /* scatter y x || (line y x) */
                size_t L = strlen(q); while (L && q[L-1]==' ') L--;
                if (L >= 2 && q[L-1]==')') snprintf(spec, sizeof spec, "%.*s", (int)(L-2), q+1);
                else snprintf(spec, sizeof spec, "%s", q);
            } else snprintf(spec, sizeof spec, "%s", q);
            int rc = parse_series(c, spec, NULL, -1, -1, NULL, g);
            if (rc) return rc;
        }
    }
    if (!g->ns){ tea_err("twoway: no series given\n"); return 198; }
    return 0;
}

/* ttitle(), tlabel(), tline(), tscale(): the x axis under its time name */
static void t_synonyms(char *s){
    int d = 0, q = 0;
    for (char *p = s; *p; p++){
        if (*p=='"') q = !q;
        else if (!q && *p=='(') d++;
        else if (!q && *p==')') d--;
        else if (!q && d==0 && *p=='t' && (p==s || p[-1]==' ')
                 && (!strncmp(p,"ttitle(",7) || !strncmp(p,"tlabel(",7) || !strncmp(p,"tline(",6) || !strncmp(p,"tscale(",7)))
            *p = 'x';
    }
}
static int twoway_run(Cmd *c, const char *first){
    GSpec g; memset(&g, 0, sizeof g);
    g_undrawn[0] = 0;
    g_who = first ? first : "twoway";
    int nv0 = c->f->nvar;
    static char gopts[4200];
    int rc = twoway_parse(c, first, &g, gopts, sizeof gopts);
    if (!rc){
        t_synonyms(gopts);
        parse_globals(gopts, &g, NULL);
        graph_undrawn_report();
        size_t npts = 0; for (int s=0;s<g.ns;s++) npts += g.s[s].n;
        TwCtx ctx = { &g };
        /* name() and saving() are read from the options of the graph,
         * wherever they stood */
        char keep[2048]; snprintf(keep, sizeof keep, "%s", c->options);
        snprintf(c->options, sizeof c->options, "%.2047s", gopts);
        rc = graph_emit(c, tw_render, &ctx, npts);
        snprintf(c->options, sizeof c->options, "%s", keep);
    }
    gspec_free(&g);
    tsop_drop_temps(c->f, c->f->nvar - nv0);         /* D.x and the like */
    return rc;
}
int do_twoway(Cmd *c){ return twoway_run(c, NULL); }

/* scatter y1 [y2 ...] x and line y1 [y2 ...] x are twoway graphs of one
 * plot, with all its options (v1.6.101).  Until then they were drawn by
 * a smaller routine that took one y and read title(), xtitle(), ytitle()
 * and saving(); every other option was passed over without a word. */
int graph_single(Cmd *c, const char *kind);
int graph_single(Cmd *c, const char *kind){ return twoway_run(c, kind); }

/* ---- histogram --------------------------------------------------------- *
 * histogram var [if] [in] [, bin(#) | width(#) start(#) | discrete]
 *     [density | fraction | frequency | percent] [normal]
 *     [color() fcolor() lcolor()] and the options of a twoway graph.
 * The bins are Stata's: k = min(sqrt(N), 10 log10(N)) of them unless
 * bin() or width() says otherwise, from the smallest value (or start())
 * in steps of (max - start)/k.  r(N), r(bin), r(width), r(start), r(min),
 * r(max), r(area) tell what was drawn. */
int graph_histogram(Cmd *c);
int graph_histogram(Cmd *c){
    char vn[65]="", rest[8]="";
    if (sscanf(c->varlist, "%64s %7s", vn, rest) != 1){
        tea_err("syntax: histogram var [if] [in] [, bin(#) width(#) start(#) frequency options]\n"); return 198; }
    int nv0 = c->f->nvar;
    int vi = gvar_num(c, vn, "histogram");
    if (vi < 0){ tsop_drop_temps(c->f, c->f->nvar - nv0); return 111; }
    /* (gvar_num names the command itself) */
    GSpec g; memset(&g, 0, sizeof g);
    g_undrawn[0] = 0;
    g_who = "histogram";
    #define HRET(RC) do{ gspec_free(&g); tsop_drop_temps(c->f, c->f->nvar - nv0); return (RC); }while(0)
    double *xs = NULL, *dummy = NULL;
    long n = collect_series(c->f, vi, -1, c->ifexp, c->in_lo, c->in_hi, NULL, NULL, NULL, &dummy, &xs, NULL);
    free(dummy);
    if (n < 0){ free(xs); HRET(198); }
    if (n == 0){ free(xs); tea_err("no observations\n"); HRET(2000); }
    double dmin = xs[0], dmax = xs[0], sum = 0;
    for (long i=0;i<n;i++){ if (xs[i]<dmin) dmin=xs[i]; if (xs[i]>dmax) dmax=xs[i]; sum += xs[i]; }
    char ob[64];
    int nb = 0; double width = 0, start = dmin; int have_bin = 0, have_w = 0;
    if (opt_find_nth(c->options,"bin",0,ob,sizeof ob) || opt_find_nth(c->options,"bins",0,ob,sizeof ob)){
        char *e; long t = strtol(ob,&e,10);
        if (e==ob || *e || t < 1 || t > 10000){ free(xs); tea_err("histogram: bin(#) is a whole number, 1 or more\n"); HRET(198); }
        nb = (int)t; have_bin = 1; }
    if (opt_find_nth(c->options,"width",0,ob,sizeof ob)){
        char *e; width = strtod(ob,&e);
        if (e==ob || *e || !(width > 0)){ free(xs); tea_err("histogram: width(#) is a positive number\n"); HRET(198); }
        have_w = 1; }
    if (opt_find_nth(c->options,"start",0,ob,sizeof ob)){
        char *e; start = strtod(ob,&e);
        if (e==ob || *e){ free(xs); tea_err("histogram: start(#) is a number\n"); HRET(198); }
        if (start > dmin){ free(xs); tea_err("histogram: start(%g) is above the smallest value, %g\n", start, dmin); HRET(198); }
    }
    int discrete = opt_find_nth(c->options,"discrete",0,ob,sizeof ob) || opt_find_nth(c->options,"d",0,ob,sizeof ob);
    if (have_bin && have_w){ free(xs); tea_err("histogram: bin() and width() are two ways to say the same; give one\n"); HRET(198); }
    if (discrete && have_bin){ free(xs); tea_err("histogram: bin() does not go with discrete (the bins are the values; width() sets their step)\n"); HRET(198); }
    if (discrete){
        if (!have_w){
            /* the smallest difference between two different values */
            double *t = malloc((size_t)n * sizeof *t);
            for (long i=0;i<n;i++) t[i] = xs[i];
            qsort(t, (size_t)n, sizeof *t, cmp_dbl);
            width = 0;
            for (long i=1;i<n;i++){ double d = t[i]-t[i-1]; if (d > 0 && (width == 0 || d < width)) width = d; }
            free(t);
            if (!(width > 0)) width = 1;
        }
        nb = (int)floor((dmax - start)/width + 1e-9) + 1;
    } else if (have_w){
        nb = (int)ceil((dmax - start)/width - 1e-9); if (nb < 1) nb = 1;
    } else {
        if (!have_bin){ double k1 = sqrt((double)n), k2 = 10.0*log10((double)n); nb = (int)floor((k1 < k2 ? k1 : k2) + 1e-9); if (nb < 1) nb = 1; }
        width = (dmax - start)/nb;
        if (!(width > 0)) width = 1;
    }
    if (nb > 10000){ free(xs); tea_err("histogram: %d bins is more than tea will draw\n", nb); HRET(198); }
    int scale = 0;                               /* 0 density, 1 fraction, 2 frequency, 3 percent */
    int nsc = 0;
    if (opt_find_nth(c->options,"density",0,ob,sizeof ob) || opt_find_nth(c->options,"den",0,ob,sizeof ob)){ scale = 0; nsc++; }
    if (opt_find_nth(c->options,"fraction",0,ob,sizeof ob) || opt_find_nth(c->options,"frac",0,ob,sizeof ob)){ scale = 1; nsc++; }
    if (opt_find_nth(c->options,"frequency",0,ob,sizeof ob) || opt_find_nth(c->options,"freq",0,ob,sizeof ob)){ scale = 2; nsc++; }
    if (opt_find_nth(c->options,"percent",0,ob,sizeof ob)){ scale = 3; nsc++; }
    if (nsc > 1){ free(xs); tea_err("histogram: one of density, fraction, frequency, percent\n"); HRET(198); }

    GSeries *S = &g.s[0]; memset(S, 0, sizeof *S);
    S->kind = GS_BAR; S->barw = width; S->n = (size_t)nb;
    S->x = malloc((size_t)nb*sizeof(double)); S->y = calloc((size_t)nb, sizeof(double));
    g.ns = 1;
    for (int b=0;b<nb;b++) S->x[b] = start + b*width - (discrete ? width/2 : 0);
    for (long i=0;i<n;i++){
        int b = discrete ? (int)floor((xs[i]-start)/width + 0.5) : (int)floor((xs[i]-start)/width);
        if (b >= nb) b = nb-1;                   /* the largest value belongs to the last bin */
        if (b < 0) b = 0;
        S->y[b] += 1.0;
    }
    double unit = scale==0 ? 1.0/((double)n*width) : scale==1 ? 1.0/(double)n : scale==3 ? 100.0/(double)n : 1.0;
    for (int b=0;b<nb;b++) S->y[b] *= unit;
    snprintf(S->color, sizeof S->color, "#1f4e79");
    if (opt_find_nth(c->options,"color",0,ob,sizeof ob) || opt_find_nth(c->options,"fcolor",0,ob,sizeof ob)) snprintf(S->color,sizeof S->color,"%s",color_hex(ob));
    if (opt_find_nth(c->options,"lcolor",0,ob,sizeof ob)) snprintf(S->mcol,sizeof S->mcol,"%s",color_hex(ob));
    snprintf(S->legend_label, sizeof S->legend_label, "%s",
             scale==0 ? "Density" : scale==1 ? "Fraction" : scale==2 ? "Frequency" : "Percent");
    /* normal: the normal density with the sample's mean and standard
     * deviation, on the scale of the bars */
    if (opt_find_nth(c->options,"normal",0,ob,sizeof ob) || opt_find_nth(c->options,"norm",0,ob,sizeof ob)){
        double mean = sum/(double)n, ss = 0;
        for (long i=0;i<n;i++) ss += (xs[i]-mean)*(xs[i]-mean);
        double sd = n > 1 ? sqrt(ss/(double)(n-1)) : 0;
        if (sd > 0){
            GSeries *Nn = &g.s[1]; memset(Nn, 0, sizeof *Nn);
            Nn->kind = GS_LINE; Nn->n = 101;
            Nn->x = malloc(101*sizeof(double)); Nn->y = malloc(101*sizeof(double));
            double lo = S->x[0], hi = S->x[nb-1] + width;
            double un = scale==0 ? 1.0 : scale==1 ? width : scale==3 ? 100.0*width : (double)n*width;
            for (int q=0;q<=100;q++){ double xx = lo + (hi-lo)*q/100.0, z = (xx-mean)/sd;
                Nn->x[q] = xx; Nn->y[q] = un*exp(-0.5*z*z)/(sd*2.5066282746310002); }   /* sqrt(2 pi) */
            snprintf(Nn->color, sizeof Nn->color, "#c0392b");
            snprintf(Nn->legend_label, sizeof Nn->legend_label, "Normal density");
            g.ns = 2;
        } else graph_note_undrawn("normal (the values do not vary)");
    }
    free(xs);
    g.legend_off = 1;                            /* a histogram has no legend unless legend(on) */
    snprintf(g.xdef, sizeof g.xdef, "%.95s", c->f->vars[vi].vlabel[0] ? c->f->vars[vi].vlabel : vn); g.xdef_n = 1;
    snprintf(g.ydef, sizeof g.ydef, "%s", scale==0 ? "Density" : scale==1 ? "Fraction" : scale==2 ? "Frequency" : "Percent"); g.ydef_n = 1;
    static const char *const hopts[] = { "bin","bins","width","start","discrete","d","density","den","fraction","frac",
        "frequency","freq","percent","normal","norm","color","fcolor","lcolor","gap","barwidth","horizontal","hor", NULL };
    parse_globals(c->options, &g, hopts);
    if (opt_find_nth(c->options,"horizontal",0,ob,sizeof ob) || opt_find_nth(c->options,"hor",0,ob,sizeof ob)) graph_note_undrawn("horizontal");
    if (opt_find_nth(c->options,"gap",0,ob,sizeof ob)) graph_note_undrawn("gap()");
    graph_undrawn_report();
    /* what was drawn, as Stata's histogram stores it */
    { char bb[48];
      #define RSET(NM, FMT, V) do{ snprintf(bb, sizeof bb, FMT, V); mac_set(&c->ip->rret, NM, bb); }while(0)
      RSET("r(N)", "%ld", n);
      RSET("r(bin)", "%d", nb);
      RSET("r(width)", "%.17g", width);
      RSET("r(start)", "%.17g", start);
      RSET("r(min)", "%.17g", dmin);
      RSET("r(max)", "%.17g", dmax);
      RSET("r(area)", "%.17g", scale==0 ? 1.0 : scale==1 ? width : scale==3 ? 100.0*width : (double)n*width);
      #undef RSET
    }
    if (!c->quiet){
        if (discrete) printf("(start=%.8g, width=%.8g)\n", start, width);
        else printf("(bin=%d, start=%.8g, width=%.8g)\n", nb, start, width);
    }
    TwCtx ctx = { &g };
    int rc = graph_emit(c, tw_render, &ctx, (size_t)n);
    HRET(rc);
    #undef HRET
}

/* trampoline ctx for graph box */
typedef struct {
    Workspace *ws; Frame *f; int yv;
    unsigned char *mask;
    int in_vi;  GLevel *inL;  int nin;  OverStyle inSt;
    int out_vi; GLevel *outL; int nout; OverStyle outSt;
    int noout;
    char title[128], note[128];
} BoxCtx;
static void box_render(void *v, FILE *o){
    BoxCtx *b = v;
    render_graph_box(b->ws, b->f, b->yv, b->mask,
                     b->in_vi, b->inL, b->nin, &b->inSt,
                     b->out_vi, b->outL, b->nout, &b->outSt,
                     b->noout, b->title, b->note, o);
}

static int do_graph_box(Cmd *c){
    /* c->varlist = "box YVAR"; c->ifexp/in set; options carry the rest */
    char sub[16], yv[64]="";
    sscanf(c->varlist, "%15s %63s", sub, yv);
    if (!yv[0]){ tea_err("graph box: syntax is `graph box var [if], over(v) [over(v2)] ...'\n"); return 198; }
    int yi = var_find(c->f, yv);
    if (yi < 0){ tea_err("graph box: variable %s not found\n", yv); return 111; }
    if (c->f->vars[yi].type != VT_NUM){ tea_err("graph box: %s must be numeric\n", yv); return 109; }

    /* observation mask from if/in */
    unsigned char *mask = NULL;
    if (c->ifexp[0]){
        const char *perr;
        Node *ifn = expr_parse(c->ifexp, c->f, &perr);
        if (!ifn){ tea_err("graph box: bad if expression: %s\n", perr?perr:c->ifexp); return 198; }
        mask = malloc(c->f->nobs);
        for (size_t r=0;r<c->f->nobs;r++){
            EvalCtx ec={0}; ec.f=c->f; ec.i=(long)r; ec.n=(long)r+1; ec.N=(long)c->f->nobs;
            EVal v = expr_eval(ifn,&ec);
            mask[r] = (unsigned char)(!v.is_str && (sv_is_miss(v.num) || v.num!=0));
            eval_free(&v);
        }
        node_free(ifn);
    }

    BoxCtx b; memset(&b,0,sizeof b);
    b.ws=c->ws; b.f=c->f; b.yv=yi; b.mask=mask;
    char arg[1024];
    { char a2[8]; const char *cur=c->options; char nm[64];
      while (opt_next(&cur,nm,sizeof nm,a2,sizeof a2)) if(!strcmp(nm,"noout")) b.noout=1; }
    if (opt_find_nth(c->options,"title",0,arg,sizeof arg)){ unquote(arg); snprintf(b.title,sizeof b.title,"%s",arg); }
    if (opt_find_nth(c->options,"note", 0,arg,sizeof arg)){ unquote(arg); snprintf(b.note, sizeof b.note, "%s",arg); }

    /* the two over() clauses: first = inner (varies fastest) */
    char ov[2][1024]; int nover = 0;
    for (int i=0;i<2;i++) if (opt_find_nth(c->options,"over",i,ov[i],sizeof ov[i])) nover++;
    if (!nover){ tea_err("graph box: at least one over() is required\n"); free(mask); return 198; }

    int rc = 0;
    char sub2[2][1024]; char vnm[2][64];
    int vi[2] = {-1,-1};
    for (int i=0;i<nover;i++){
        char *cm = strchr(ov[i], ',');
        sub2[i][0]=0;
        if (cm){ *cm=0; snprintf(sub2[i],sizeof sub2[i],"%s",cm+1); }
        char *q=ov[i]; while(*q==' ')q++;
        char *e=q+strlen(q); while(e>q&&e[-1]==' ')*--e=0;
        snprintf(vnm[i],64,"%s",q);
        vi[i]=var_find(c->f,vnm[i]);
        if (vi[i]<0){ tea_err("graph box: over() variable %s not found\n",vnm[i]); rc=111; goto out; }
    }
    b.in_vi = vi[0];
    b.nin = levels_of(c->ws, c->f, vi[0], mask, &b.inL);
    if (b.nin <= 0){ tea_err("graph box: over() variable %s has no levels in sample\n", vnm[0]); rc=2000; goto out; }
    parse_over_sub(sub2[0], b.inL, b.nin, &b.inSt);
    if (nover==2){
        b.out_vi = vi[1];
        b.nout = levels_of(c->ws, c->f, vi[1], mask, &b.outL);
        if (b.nout <= 0){ tea_err("graph box: over() variable %s has no levels in sample\n", vnm[1]); rc=2000; goto out; }
        parse_over_sub(sub2[1], b.outL, b.nout, &b.outSt);
    } else { b.outSt.fontsz = 12; }

    { size_t npts=0; Variable *Y=&c->f->vars[yi];
      for (size_t r=0;r<c->f->nobs;r++){ if(mask&&!mask[r])continue; if(!sv_is_miss(Y->num[r]))npts++; }
      rc = graph_emit(c, box_render, &b, npts); }
out:
    if (b.inL)  levels_free(b.inL,  b.nin);
    if (b.outL) levels_free(b.outL, b.nout);
    free(mask);
    return rc;
}

#ifndef __EMSCRIPTEN__
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <spawn.h>
/* run argv[0] from the PATH, its output discarded.  The exit status, or
 * -1 if there is no such program, -2 if it could not be run.
 * posix_spawnp and not fork: the desktop GUI runs commands in a thread
 * of a program that has others. */
extern char **environ;
static int run_converter(char *const argv[]){
    fflush(stdout); fflush(stderr);
    posix_spawn_file_actions_t fa;
    if (posix_spawn_file_actions_init(&fa)) return -2;
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc == ENOENT) return -1;
    if (rc) return -2;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0){ if (errno != EINTR) return -2; }
    if (!WIFEXITED(st)) return -2;
    if (WEXITSTATUS(st) == 127) return -1;          /* where the failure to find it shows as the exit status */
    return WEXITSTATUS(st);
}
/* A PNG of the graph: the SVG goes to a temporary file, and rsvg-convert
 * or inkscape (the first that is installed) makes the PNG from it. */
static int graph_png_via_converter(Cmd *c, const char *svg, const char *out, long w, long h){
    char tmp[64]; snprintf(tmp, sizeof tmp, "/tmp/tea-graph-XXXXXX");
    int fd = mkstemp(tmp);
    if (fd < 0){ tea_err("graph export: cannot make a temporary file in /tmp\n"); return 603; }
    FILE *t = fdopen(fd, "w");
    if (!t){ close(fd); unlink(tmp); tea_err("graph export: cannot write a temporary file in /tmp\n"); return 603; }
    fputs(svg, t); fclose(t);
    char wb[32], hb[32], ow[1200], oh[64], of[1200];
    snprintf(wb, sizeof wb, "%ld", w); snprintf(hb, sizeof hb, "%ld", h);
    /* the name may begin with a dash: give it a directory */
    char outp[1104]; snprintf(outp, sizeof outp, "%s%s", (out[0]=='/' || out[0]=='.') ? "" : "./", out);
    const char *used = NULL; int st = -1;
    {   /* rsvg-convert [-w W] [-h H] -f png -o OUT TMP */
        char *av[12]; int n = 0;
        av[n++] = (char*)"rsvg-convert";
        if (w > 0){ av[n++] = (char*)"-w"; av[n++] = wb; }
        if (h > 0){ av[n++] = (char*)"-h"; av[n++] = hb; }
        if (w > 0 && h > 0) { /* both given: the picture is stretched to them, as Stata does */ }
        av[n++] = (char*)"-f"; av[n++] = (char*)"png";
        av[n++] = (char*)"-o"; av[n++] = outp; av[n++] = tmp; av[n] = NULL;
        st = run_converter(av);
        if (st != -1) used = "rsvg-convert";
    }
    if (st == -1){
        /* inkscape TMP --export-type=png --export-filename=OUT [--export-width=W] [--export-height=H] */
        char *av[10]; int n = 0;
        snprintf(of, sizeof of, "--export-filename=%s", outp);
        snprintf(ow, sizeof ow, "--export-width=%ld", w); snprintf(oh, sizeof oh, "--export-height=%ld", h);
        av[n++] = (char*)"inkscape"; av[n++] = tmp;
        av[n++] = (char*)"--export-type=png"; av[n++] = of;
        if (w > 0) av[n++] = ow;
        if (h > 0) av[n++] = oh;
        av[n] = NULL;
        st = run_converter(av);
        if (st != -1) used = "inkscape";
    }
    unlink(tmp);
    if (st == -1) return -1;                 /* neither is installed: the caller writes the SVG */
    if (st != 0){
        tea_err("graph export: %s could not make %s (%s)\n", used, out,
                st == -2 ? "it could not be run" : "it ended with an error");
        return 603;
    }
    { FILE *chk = fopen(out, "rb"); unsigned char sig[4] = {0};
      size_t got = chk ? fread(sig, 1, 4, chk) : 0; if (chk) fclose(chk);
      if (got != 4 || sig[0] != 0x89 || sig[1] != 'P' || sig[2] != 'N' || sig[3] != 'G'){
          tea_err("graph export: %s ran, and %s is not a PNG file\n", used, out); return 603; } }
    if (!c->quiet) printf("(file %s written in PNG format, by %s)\n", out, used);
    return 0;
}
#endif

int do_graph(Cmd *c){
    /* graph twoway ... is twoway ... */
    { const char *a = c->args; while (*a==' ') a++;
      if (!strncmp(a, "twoway", 6) && (a[6]==' ' || a[6]=='(')){
          const char *v = c->varlist; while (*v==' ') v++;
          if (!strncmp(v, "twoway", 6)) v += 6;
          char t[4096]; snprintf(t, sizeof t, "%s", a+6); snprintf(c->args, sizeof c->args, "%s", t);
          snprintf(t, sizeof t, "%s", v); snprintf(c->varlist, sizeof c->varlist, "%.2047s", t);
          return do_twoway(c);
      } }
    char sub[24]="";
    sscanf(c->varlist, "%23s", sub);
    if (!strcmp(sub,"box"))     return do_graph_box(c);
    if (!strcmp(sub,"combine")){
        /* shift the subword off the varlist for the name list */
        char *p = c->varlist + 7; while(*p==' ')p++;
        memmove(c->varlist, p, strlen(p)+1);
        return do_graph_combine(c);
    }
    if (!strcmp(sub,"dir")){
        int n=0;
        for (GEntry *e=g_registry; e; e=e->next){ printf("%s%s", n++?"  ":"", e->name); }
        printf(n ? "\n" : "(no graphs in memory)\n");
        return 0;
    }
    if (!strcmp(sub,"drop")){
        char nm[64]=""; sscanf(c->varlist+5,"%63s",nm);
        if (!strcmp(nm,"_all")){ graph_registry_clear(); return 0; }
        GEntry **pp=&g_registry;
        while (*pp && strcmp((*pp)->name,nm)) pp=&(*pp)->next;
        if (!*pp){ tea_err("graph drop: %s not found\n", nm); return 111; }
        GEntry *e=*pp; *pp=e->next; free(e->svg); free(e);
        return 0;
    }
    if (!strcmp(sub,"export")){
        /* graph export FILE.svg | FILE.png [, replace name(NAME) as(svg|png) width() height()]
         * tea draws SVG.  A PNG is made from the SVG by a program outside
         * tea, rsvg-convert or inkscape, when one of them is installed
         * (v1.6.99).  With neither, and in the browser edition, which can
         * run no program, the graph is written as FILE.svg and a warning
         * says so (v1.6.100; v1.6.99 gave an error on the desktop and
         * wrote nothing in the browser).  Any other format (pdf, eps ...)
         * is an error.  (v1.6.79 and v1.6.80 wrote the .svg with a note;
         * v1.6.81 to v1.6.98 refused PNG.) */
        const char *p = c->varlist + 6; while (*p==' ') p++;
        char fname[1024]; snprintf(fname, sizeof fname, "%s", p);
        { char *e = fname + strlen(fname); while (e>fname && e[-1]==' ') *--e = 0; }
        unquote(fname);
        if (!fname[0]){ tea_err("graph export: a file name is needed\n"); return 198; }
        int replace = opt_present(c->options, "replace");
        char nm[64]="", scratch[64];
        opt_value(c->options, "name", nm, sizeof nm);
        scratch[0] = 0;
        int as_png = 0, as_given = 0;
        if (opt_value(c->options, "as", scratch, sizeof scratch) && scratch[0]){
            as_given = 1;
            if (!strcmp(scratch, "png")) as_png = 1;
            else if (strcmp(scratch, "svg")){
                tea_err("graph export: tea writes SVG, and PNG through rsvg-convert or inkscape; not as(%s)\n", scratch); return 198; }
        }
        long png_w = 0, png_h = 0;
        scratch[0] = 0;
        if (opt_value(c->options, "width", scratch, sizeof scratch) && scratch[0]){
            char *e; png_w = strtol(scratch, &e, 10);
            if (e == scratch || *e || png_w < 1 || png_w > 32000){ tea_err("graph export: width(#) is a number of pixels\n"); return 198; } }
        scratch[0] = 0;
        if (opt_value(c->options, "height", scratch, sizeof scratch) && scratch[0]){
            char *e; png_h = strtol(scratch, &e, 10);
            if (e == scratch || *e || png_h < 1 || png_h > 32000){ tea_err("graph export: height(#) is a number of pixels\n"); return 198; } }
        const char *svg = g_current_svg;
        if (nm[0]){
            char *q = nm; while (*q==' ') q++;
            GEntry *e = registry_find(q);
            if (!e){ tea_err("graph export: graph %s not found\n", q); return 111; }
            svg = e->svg;
        }
        if (!svg){ tea_err("graph export: no graph has been drawn yet\n"); return 198; }
        char out[1100]; snprintf(out, sizeof out, "%s", fname);
        const char *slash = strrchr(fname, '/');
        const char *dot = strrchr(fname, '.');
        if (dot && slash && dot < slash) dot = NULL;
        int is_svg = dot && (!strcmp(dot, ".svg") || !strcmp(dot, ".SVG"));
        int is_png = dot && (!strcmp(dot, ".png") || !strcmp(dot, ".PNG"));
        if (!dot){ tea_err("graph export: %s has no extension; write %s.svg\n", fname, fname); return 198; }
        /* as() decides when it is given; the extension otherwise */
        if (as_given){ is_png = as_png; is_svg = !as_png; }
        if (!is_svg && !is_png){
            tea_err("graph export: tea writes SVG, and PNG through rsvg-convert or inkscape; not %s\n"
                    "    (use  graph export %.*s.svg, replace  and convert the file outside tea)\n",
                    dot, (int)(dot - fname), fname);
            return 198;
        }
        if (!replace){
            FILE *t = fopen(out, "r");
            if (t){ fclose(t); tea_err("graph export: file %s already exists (use the replace option)\n", out); return 602; }
        }
        if (is_png){
            /* Ruling of 2026-12-13 (third): when the PNG cannot be made --
             * no converter installed, or the browser edition, which can
             * run none -- the graph is written as SVG under the same name
             * with .svg, and a warning says so.  The do-file goes on. */
            int fallback = 0;
#ifdef __EMSCRIPTEN__
            fallback = 1;
#else
            int prc = graph_png_via_converter(c, svg, out, png_w, png_h);
            if (prc != -1) return prc;
            fallback = 1;
#endif
            if (fallback){
                char base[1100]; snprintf(base, sizeof base, "%s", out);
                char *bd = strrchr(base, '.'); const char *bs = strrchr(base, '/');
                if (bd && (!bs || bd > bs)) *bd = 0;
                snprintf(out, sizeof out, "%.1090s.svg", base);
                if (!replace){
                    FILE *t = fopen(out, "r");
                    if (t){ fclose(t); tea_err("graph export: no PNG can be made here, and the SVG that would be written instead, %s, already exists (use the replace option)\n", out); return 602; }
                }
#ifdef __EMSCRIPTEN__
                tea_err("warning: graph export: the browser edition of tea cannot make a PNG file.\n"
                        "    The graph is written as SVG instead: %s\n", out);
#else
                tea_err("warning: graph export: a PNG file is made by rsvg-convert or by inkscape, and neither is installed\n"
                        "    (Debian, Ubuntu:  sudo apt install librsvg2-bin ;  macOS:  brew install librsvg).\n"
                        "    The graph is written as SVG instead: %s\n", out);
#endif
            }
        }
        FILE *o = fopen(out, "w");
        if (!o){ tea_err("graph export: cannot write %s\n", out); return 603; }
        fputs(svg, o); fclose(o);
        if (!c->quiet) printf("(file %s written in SVG format)\n", out);
#ifdef __EMSCRIPTEN__
        tea_wasm_graph_notify(out);
#endif
        return 0;
    }
    tea_err("graph: unknown subcommand `%s' (tea has: box combine dir drop export)\n", sub);
    return 199;
}
