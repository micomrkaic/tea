/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic.  GPLv3.
 *
 * outreg2 emulation — the community regression-table exporter, as used
 * by ~90% of applied papers.  Supported grammar (the empirically common
 * subset):
 *
 *   outreg2 using FILE [, replace|append ctitle(txt) dec(#) bdec(#) adec(#)
 *            se label symbol(s1, s2, s3) alpha(a1, a2, a3) excel
 *            keep(names) drop(names) nocons noaster nor2 noobs nonotes
 *            addstat("Name", expr, ...) addtext(Key, Val, ...)
 *            addnote(txt, ...) ]
 *
 * Each call appends one column (the current estimates) to an in-memory
 * table keyed by FILE and rewrites it.  Without `excel` FILE is the
 * tab-separated table.  With `excel` the files are the two outreg2
 * itself writes: the tab-separated table as NAME.txt and an XML
 * spreadsheet (FILE when it ends in .xls or .xml, else NAME.xml).  `replace`
 * resets the table; `append` (or nothing) adds a column.  Stars use the
 * t distribution with the model's residual df (the normal distribution
 * for the estimators that report z) against the alpha() levels.
 *
 * The layout follows a table written by outreg2 itself: a row of column
 * numbers, the column titles (a comma in ctitle() starts a new line of
 * the title), VARIABLES [LABELS], the coefficients with the constant
 * last, then Observations, R-squared, Number of <panel variable>, the
 * addtext() rows, the addstat() rows, and the notes.
 *
 * An option that is not in the list above is an error.  (Until v1.6.78
 * anything unknown was accepted and ignored, keep() and drop() among
 * them, so a table asked for with keep() listed every coefficient; and
 * a table of more than 256 rows lost the rest without a message.)
 */
#define _POSIX_C_SOURCE 200809L
#include "dataset.h"
#include "estimates.h"
#include "cmd.h"
#include "expr.h"
#include "value.h"


#include <stdio.h>
#include <stdarg.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <gsl/gsl_cdf.h>

/* local error printer (tea_err is static to commands.c) */
static void tea_err(const char *fmt, ...){
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "outreg2: ");
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

typedef struct {
    char  *ctitle;               /* NULL: the dependent variable */
    char   depvar[33];
    int    K;
    char (*xnames)[33];
    double *b, *se;
    char  *omit, *show;          /* K flags each */
    int    df_r, use_z;
    long   N;
    double r2; int has_r2;
    long   n_groups; char gvar[33];
    int    nstat; char **statname; double *statval;
    int    ntext; char **textkey;  char **textval;
} ORCol;

typedef struct {
    char  *fname;
    int    ncol;  ORCol *col;
    int    nrow;  char (*row)[33];
    int    nnote; char **note;
    int    dec, bdec, adec, use_label;
    int    noaster, nor2, noobs, nonotes;
    int    excel;                /* also write the XML spreadsheet */
    char   sym[3][16];
    double alev[3]; char atxt[3][24];
} ORTable;

static ORTable *g_tabs = NULL;
static int g_ntabs = 0, g_captabs = 0;

static void or_free_cols(ORTable *t){
    for(int c = 0; c < t->ncol; c++){
        ORCol *C = &t->col[c];
        free(C->ctitle); free(C->xnames); free(C->b); free(C->se); free(C->omit); free(C->show);
        for(int i = 0; i < C->nstat; i++) free(C->statname[i]);
        for(int i = 0; i < C->ntext; i++){ free(C->textkey[i]); free(C->textval[i]); }
        free(C->statname); free(C->statval); free(C->textkey); free(C->textval);
    }
    for(int i = 0; i < t->nnote; i++) free(t->note[i]);
    free(t->col); free(t->row); free(t->note);
}

static ORTable *or_get(const char *fname, int replace){
    for(int i = 0; i < g_ntabs; i++)
        if(!strcmp(g_tabs[i].fname, fname)){
            if(replace){
                char *keep = g_tabs[i].fname;
                or_free_cols(&g_tabs[i]);
                memset(&g_tabs[i], 0, sizeof(ORTable));
                g_tabs[i].fname = keep;
            }
            return &g_tabs[i];
        }
    if(g_ntabs == g_captabs){
        g_captabs = g_captabs ? g_captabs*2 : 4;
        g_tabs = realloc(g_tabs, (size_t)g_captabs * sizeof(ORTable));
    }
    ORTable *t = &g_tabs[g_ntabs++];
    memset(t, 0, sizeof *t);
    t->fname = strdup(fname);
    return t;
}

static void or_addrow(ORTable *t, const char *name){
    for(int i = 0; i < t->nrow; i++)
        if(!strcmp(t->row[i], name)) return;
    t->row = realloc(t->row, (size_t)(t->nrow + 1) * 33);
    snprintf(t->row[t->nrow++], 33, "%s", name);
}

/* the value of a key(...) option, a fresh string, or NULL when absent;
 * handles nested parentheses */
static char *or_opt(const char *opts, const char *key){
    size_t kl = strlen(key);
    const char *p = opts;
    while((p = strstr(p, key)) != NULL){
        if((p == opts || !isalnum((unsigned char)p[-1])) && p[kl] == '('){
            const char *q = p + kl + 1, *st = q; int depth = 1, inq = 0;
            while(*q){
                if(*q == '"') inq = !inq;
                else if(!inq && *q == '(') depth++;
                else if(!inq && *q == ')'){ if(--depth == 0) break; }
                q++;
            }
            size_t L = (size_t)(q - st);
            char *out = malloc(L + 1); memcpy(out, st, L); out[L] = 0;
            return out;
        }
        p += kl;
    }
    return NULL;
}

static int or_flag(const char *opts, const char *key){
    size_t kl = strlen(key);
    const char *p = opts; int depth = 0, inq = 0;
    for(; *p; p++){
        if(*p == '"') inq = !inq;
        else if(!inq && *p == '(') depth++;
        else if(!inq && *p == ')') depth--;
        else if(!inq && depth == 0 && !strncmp(p, key, kl)
                && (p == opts || !(isalnum((unsigned char)p[-1]) || p[-1] == '_'))
                && !(isalnum((unsigned char)p[kl]) || p[kl] == '_' || p[kl] == '(')) return 1;
    }
    return 0;
}

/* split "a, b, c" at the commas outside quotes; strips quotes and blanks.
 * Returns the count; *out is an array of fresh strings. */
static int or_split(const char *s, char ***out){
    int n = 0, cap = 8; char **it = malloc((size_t)cap * sizeof *it);
    const char *p = s;
    while(*p){
        while(*p == ' ') p++;
        size_t bc = strlen(p) + 1; char *buf = malloc(bc); size_t w = 0; int inq = 0;
        while(*p && (inq || *p != ',')){
            if(*p == '"'){ inq = !inq; p++; continue; }
            buf[w++] = *p++;
        }
        while(w && buf[w-1] == ' ') w--;
        buf[w] = 0;
        if(n == cap){ cap *= 2; it = realloc(it, (size_t)cap * sizeof *it); }
        it[n++] = buf;
        if(*p == ',') p++;
    }
    *out = it;
    return n;
}
static void or_split_free(char **it, int n){ for(int i = 0; i < n; i++) free(it[i]); free(it); }

/* Every option outreg2 was given must be one tea acts on. */
static int or_check_options(const char *opts){
    static const char *const ok[] = {"replace","append","ctitle","dec","bdec","adec","se","label",
        "symbol","alpha","excel","keep","drop","nocons","noaster","nor2","noobs","nonotes",
        "addstat","addtext","addnote","noout",NULL};
    const char *p = opts;
    while(*p){
        while(*p == ' ' || *p == ',') p++;
        if(!*p) break;
        char nm[48]; size_t w = 0;
        while(*p && (isalnum((unsigned char)*p) || *p == '_')){ if(w < sizeof nm - 1) nm[w++] = *p; p++; }
        nm[w] = 0;
        if(!w){ tea_err("option not understood near: %.30s\n", p); return 198; }
        int found = 0;
        for(int i = 0; ok[i]; i++) if(!strcmp(ok[i], nm)) found = 1;
        if(!found){
            tea_err("option %s is not one tea's outreg2 has\n"
                    "    (it has: replace append ctitle() dec() bdec() adec() se label symbol() alpha() excel\n"
                    "     keep() drop() nocons noaster nor2 noobs nonotes addstat() addtext() addnote())\n", nm);
            return 198;
        }
        if(*p == '('){
            int depth = 0, inq = 0;
            for(; *p; p++){
                if(*p == '"') inq = !inq;
                else if(!inq && *p == '(') depth++;
                else if(!inq && *p == ')'){ if(--depth == 0){ p++; break; } }
            }
        }
    }
    return 0;
}

static void or_stars(char *dst, size_t sz, double b, double se, int df, int use_z,
                     const ORTable *t){
    dst[0] = 0;
    if(t->noaster || !(se > 0)) return;
    double tt = fabs(b / se), p;
    if(use_z) p = 2.0 * gsl_cdf_ugaussian_Q(tt);
    else { if(df <= 0) return; p = 2.0 * gsl_cdf_tdist_Q(tt, (double)df); }
    if(p < t->alev[0])      snprintf(dst, sz, "%s", t->sym[0]);
    else if(p < t->alev[1]) snprintf(dst, sz, "%s", t->sym[1]);
    else if(p < t->alev[2]) snprintf(dst, sz, "%s", t->sym[2]);
}

/* An interaction is named with its factor parts first and its continuous
 * (c.) parts after them, as Stata names it: 1.post#c.x, whichever way the
 * model was written.  tea's own name keeps the order of the model
 * (c.x#1.post), so names are put in this order for the table and for
 * keep() and drop(). */
static void or_canon(const char *name, char *out, size_t n){
    if(!strchr(name, '#')){ snprintf(out, n, "%s", name); return; }
    char buf[256]; snprintf(buf, sizeof buf, "%s", name);
    char *parts[32]; int np = 0;
    { char *sv = NULL;
      for(char *q = strtok_r(buf, "#", &sv); q && np < 32; q = strtok_r(NULL, "#", &sv)) parts[np++] = q; }
    size_t w = 0; out[0] = 0;
    for(int pass = 0; pass < 2; pass++)
        for(int i = 0; i < np; i++){
            int is_c = !strncmp(parts[i], "c.", 2);
            if(is_c != pass) continue;
            int k = snprintf(out + w, w < n ? n - w : 0, "%s%s", w ? "#" : "", parts[i]);
            if(k > 0) w += (size_t)k;
            if(w >= n){ out[n-1] = 0; return; }
        }
}

/* 0b.ae#c.x -> 0.ae#c.x: a name without the b (base) and o (omitted)
 * marks Stata puts after a level, so that either spelling matches */
static void or_strip_marks(const char *name, char *out, size_t n){
    size_t w = 0; int at_start = 1;
    for(const char *p = name; *p && w + 1 < n; ){
        if(at_start && isdigit((unsigned char)*p)){
            while(isdigit((unsigned char)*p) && w + 1 < n) out[w++] = *p++;
            const char *q = p; while(*q == 'b' || *q == 'o' || *q == 'n') q++;
            if(*q == '.') p = q;
            at_start = 0; continue;
        }
        at_start = (*p == '#');
        out[w++] = *p++;
    }
    out[w] = 0;
}

/* In an interaction whose factor part appears at every level (ae#c.x
 * with no c.x of its own), Stata marks the lowest level as the base:
 * 0b.ae#c.x.  Done here for the names of one model: xn[k] gets the b
 * when another coefficient differs from it only by a higher level of
 * the same factor part. */
static void or_mark_base(char (*xn)[33], int K){
    for(int k = 0; k < K; k++){
        if(!strchr(xn[k], '#') || !isdigit((unsigned char)xn[k][0])) continue;
        const char *dot = strchr(xn[k], '.');
        if(!dot) continue;
        long lev = strtol(xn[k], NULL, 10); int lowest = 1, others = 0;
        for(int j = 0; j < K; j++){
            if(j == k || !isdigit((unsigned char)xn[j][0])) continue;
            const char *d2 = strchr(xn[j], '.');
            if(!d2 || strcmp(d2, dot)) continue;      /* same but for the level */
            others++;
            if(strtol(xn[j], NULL, 10) < lev) lowest = 0;
        }
        if(lowest && others){
            char tmp[80]; snprintf(tmp, sizeof tmp, "%ldb%s", lev, dot);
            snprintf(xn[k], 33, "%s", tmp);
        }
    }
}

/* does a keep()/drop() word name this coefficient?  The name itself, a
 * name with * or ?, or i.var for every level of var. */
static int or_glob(const char *pat, const char *s){
    if(!*pat) return !*s;
    if(*pat == '*') return or_glob(pat + 1, s) || (*s && or_glob(pat, s + 1));
    if(*s && (*pat == '?' || *pat == *s)) return or_glob(pat + 1, s + 1);
    return 0;
}
static int or_word_matches(const char *w0, const char *xname0){
    char w1[256], w[256], xname[64];
    or_canon(w0, w1, sizeof w1); or_strip_marks(w1, w, sizeof w);
    or_strip_marks(xname0, xname, sizeof xname);
    if(!strcmp(w, xname) || or_glob(w, xname)) return 1;
    if(!strncmp(w, "i.", 2) && !strchr(xname, '#')){
        const char *dot = strchr(xname, '.');
        if(dot && !strcmp(dot + 1, w + 2) && isdigit((unsigned char)xname[0])) return 1;
    }
    return 0;
}

/* the LABELS cell: the variable label; "var = level" for a level of a
 * factor variable; nothing for an interaction */
static void or_label_for(Frame *f, const char *xname, char *out, size_t n){
    out[0] = 0;
    if(!strcmp(xname, "_cons")){ snprintf(out, n, "Constant"); return; }
    if(strchr(xname, '#')) return;
    const char *dot = strchr(xname, '.');
    if(dot && isdigit((unsigned char)xname[0])){
        snprintf(out, n, "%s = %ld", dot + 1, strtol(xname, NULL, 10));
        return;
    }
    if(f){
        int vi = var_find(f, xname);
        if(vi >= 0 && f->vars[vi].vlabel[0]){ snprintf(out, n, "%s", f->vars[vi].vlabel); return; }
    }
    snprintf(out, n, "%s", xname);
}

/* 1234567 -> 1,234,567 */
static void or_commas(char *out, size_t n, long v){
    char raw[32]; snprintf(raw, sizeof raw, "%ld", v < 0 ? -v : v);
    size_t L = strlen(raw), w = 0;
    if(v < 0 && w < n - 1) out[w++] = '-';
    for(size_t i = 0; i < L && w < n - 2; i++){
        out[w++] = raw[i];
        if((L - 1 - i) % 3 == 0 && i != L - 1) out[w++] = ',';
    }
    out[w] = 0;
}

/* an addstat() number: adec() decimals when given; otherwise a whole
 * number as it is and anything else to three significant digits */
static void or_statfmt(char *out, size_t n, double v, int adec){
    if(adec >= 0){ snprintf(out, n, "%.*f", adec, v); return; }
    if(v == floor(v) && fabs(v) < 1e15){ snprintf(out, n, "%.0f", v); return; }
    double a = fabs(v); int d = 3 - 1 - (int)floor(log10(a));
    if(d < 0) d = 0;
    if(d > 15) d = 15;
    snprintf(out, n, "%.*f", d, v);
}

static void or_blank_row(FILE *o, int cells){
    for(int i = 1; i < cells; i++) fputc('\t', o);
    fputc('\n', o);
}
static void or_text_row(FILE *o, const char *txt, int cells){
    fputs(txt, o);
    or_blank_row(o, cells);
}

/* The files of a table.  Without `excel': the tab-separated table under
 * the name given.  With it, what outreg2 itself writes: the
 * tab-separated table as NAME.txt and an XML spreadsheet beside it,
 * under the name given when that ends in .xls or .xml, else NAME.xml. */
static void or_names(const ORTable *t, char *txt, char *xml, size_t n){
    const char *slash = strrchr(t->fname, '/'), *dot = strrchr(t->fname, '.');
    if(dot && slash && dot < slash) dot = NULL;
    int stem = dot ? (int)(dot - t->fname) : (int)strlen(t->fname);
    xml[0] = 0;
    if(!t->excel){ snprintf(txt, n, "%s", t->fname); return; }
    snprintf(txt, n, "%.*s.txt", stem, t->fname);
    if(dot && (!strcmp(dot, ".xls") || !strcmp(dot, ".xml"))) snprintf(xml, n, "%s", t->fname);
    else snprintf(xml, n, "%.*s.xml", stem, t->fname);
}

static void or_xml_text(FILE *o, const char *s, size_t len){
    for(size_t i = 0; i < len; i++){
        if(s[i] == '&') fputs("&amp;", o);
        else if(s[i] == '<') fputs("&lt;", o);
        else if(s[i] == '>') fputs("&gt;", o);
        else fputc(s[i], o);
    }
}

/* The XML spreadsheet (SpreadsheetML), from the finished tab-separated
 * table: the same cells, as text, in the layout of a file outreg2 wrote.
 * One column before the models: the label where the table has labels and
 * the row has one, else the name.  A line above the first row and under
 * the title rows, a line under the last row of the body, the notes below
 * it in one cell each.  hdr: rows up to and including VARIABLES; nnote:
 * rows of notes at the end. */
static void or_render_xml(const ORTable *t, const char *path, const char *tsv, int hdr, int nnote){
    FILE *o = fopen(path, "w");
    if(!o){ tea_err("cannot write %s\n", path); return; }
    int nrows = 0; for(const char *p = tsv; *p; p++) if(*p == '\n') nrows++;
    fputs("<?xml version=\"1.0\" encoding=\"US-ASCII\" standalone=\"yes\"?><?mso-application progid=\"Excel.Sheet\"?>"
          "<Workbook xmlns=\"urn:schemas-microsoft-com:office:spreadsheet\" xmlns:o=\"urn:schemas-microsoft-com:office:office\" "
          "xmlns:x=\"urn:schemas-microsoft-com:office:excel\" xmlns:ss=\"urn:schemas-microsoft-com:office:spreadsheet\" "
          "xmlns:html=\"http://www.w3.org/TR/REC-html40\">"
          "<DocumentProperties xmlns=\"urn:schemas-microsoft-com:office:office\"><Author></Author><LastAuthor></LastAuthor>"
          "<Created></Created><LastSaved></LastSaved><Company></Company><Version></Version></DocumentProperties>"
          "<ExcelWorkbook  xmlns=\"urn:schemas-microsoft-com:office:excel\"><ProtectStructure>False</ProtectStructure>"
          "<ProtectWindows>False</ProtectWindows></ExcelWorkbook><Styles>"
          "<Style ss:ID=\"Default\" ss:Name=\"Normal\"><Alignment ss:Vertical=\"Bottom\"/><Borders/>"
          "<Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><Interior/><NumberFormat/><Protection/></Style>"
          "<Style ss:ID=\"s1\"><Font ss:FontName=\"Calibri\" ss:Bold=\"1\" ss:Size=\"12\"/><NumberFormat/></Style>"
          "<Style ss:ID=\"s21\"><Alignment ss:Horizontal=\"Center\" ss:Vertical=\"Bottom\"/><NumberFormat/>"
          "<Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><Borders><Border ss:Position=\"Top\" ss:LineStyle=\"Continuous\" ss:Weight=\"1\"/></Borders></Style>"
          "<Style ss:ID=\"s22\"><Alignment ss:Horizontal=\"Center\" ss:Vertical=\"Bottom\"/>"
          "<Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><NumberFormat/></Style>"
          "<Style ss:ID=\"s23\"><Alignment ss:Horizontal=\"Center\" ss:Vertical=\"Bottom\"/><NumberFormat/>"
          "<Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><Borders><Border ss:Position=\"Bottom\" ss:LineStyle=\"Continuous\" ss:Weight=\"1\"/></Borders></Style>"
          "<Style ss:ID=\"s24\"><Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><NumberFormat/></Style>"
          "<Style ss:ID=\"s31\"><Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><Borders>"
          "<Border ss:Position=\"Top\" ss:LineStyle=\"Continuous\" ss:Weight=\"1\"/></Borders></Style>"
          "<Style ss:ID=\"s32\"><Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><Borders/></Style>"
          "<Style ss:ID=\"s33\"><Font ss:FontName=\"Calibri\" ss:Size=\"10\"/><Borders>"
          "<Border ss:Position=\"Bottom\" ss:LineStyle=\"Continuous\" ss:Weight=\"1\"/></Borders></Style>"
          "</Styles><Names></Names><Worksheet ss:Name=\"Sheet1\">", o);
    fprintf(o, "<Table ss:ExpandedColumnCount=\"%d\" ss:ExpandedRowCount=\"%d\" x:FullColumns=\"1\" x:FullRows=\"1\">",
            t->ncol + 1, nrows + 1);
    fputs("<Column ss:AutoFitWidth=\"0\" ss:Width=\"150\"/>", o);
    for(int c = 0; c < t->ncol; c++) fputs("<Column ss:AutoFitWidth=\"0\" ss:Width=\"58\"/>", o);
    fputs("<Row></Row>", o);
    int lead = t->use_label ? 2 : 1, r = 0, body_last = nrows - nnote - 1;
    for(const char *line = tsv; *line; r++){
        const char *eol = strchr(line, '\n'); if(!eol) eol = line + strlen(line);
        fputs("<Row>", o);
        if(r > body_last){
            const char *tab = memchr(line, '\t', (size_t)(eol - line));
            fputs("<Cell ss:StyleID=\"s24\"><Data ss:Type=\"String\">", o);
            or_xml_text(o, line, (size_t)((tab ? tab : eol) - line));
            fputs("</Data></Cell>", o);
        } else {
            const char *first = (r == 0 || r == hdr) ? "s31" : r == body_last ? "s33" : "s32";
            const char *rest  = (r == 0 || r == hdr) ? "s21" : r == body_last ? "s23" : "s22";
            /* the cells of the line */
            const char *cell = line; int ci = 0;
            const char *name = NULL, *label = NULL; size_t nl = 0, ll = 0;
            while(cell <= eol){
                const char *tab = memchr(cell, '\t', (size_t)(eol - cell));
                const char *ce = tab ? tab : eol;
                if(ci == 0){ name = cell; nl = (size_t)(ce - cell); }
                else if(ci == 1 && lead == 2){ label = cell; ll = (size_t)(ce - cell); }
                if(ci == lead - 1){
                    /* the one leading column */
                    const char *tx = name; size_t tl = nl;
                    if(lead == 2 && ll && r != hdr - 1){ tx = label; tl = ll; }
                    fprintf(o, "<Cell ss:StyleID=\"%s\"><Data ss:Type=\"String\">", first);
                    or_xml_text(o, tx, tl);
                    fputs("</Data></Cell>", o);
                } else if(ci >= lead){
                    fprintf(o, "<Cell ss:StyleID=\"%s\"><Data ss:Type=\"String\">", rest);
                    or_xml_text(o, cell, (size_t)(ce - cell));
                    fputs("</Data></Cell>", o);
                }
                ci++;
                if(!tab) break;
                cell = tab + 1;
            }
        }
        fputs("</Row>", o);
        line = *eol ? eol + 1 : eol;
    }
    fputs("</Table><WorksheetOptions xmlns=\"urn:schemas-microsoft-com:office:excel\"><ProtectedObjects>False</ProtectedObjects>"
          "<ProtectedScenarios>False</ProtectedScenarios></WorksheetOptions></Worksheet></Workbook>", o);
    fclose(o);
}

static void or_render(ORTable *t, Frame *f){
    char txtname[1100], xmlname[1100];
    or_names(t, txtname, xmlname, sizeof txtname);
    char *tsv = NULL; size_t tsvlen = 0;
    FILE *o = open_memstream(&tsv, &tsvlen);
    if(!o){ tea_err("outreg2: out of memory\n"); return; }
    int hdr_rows = 0, note_rows = 0;
    int lead = t->use_label ? 2 : 1;          /* cells before the columns */
    int cells = lead + t->ncol;
    /* (1) (2) ... */
    for(int i = 0; i < lead; i++) fputc('\t', o);
    for(int c = 0; c < t->ncol; c++) fprintf(o, "%s(%d)", c ? "\t" : "", c + 1);
    fputc('\n', o);
    /* the titles: a comma starts a new line; the last line of each sits
     * on the VARIABLES row */
    char ***pieces = malloc((size_t)t->ncol * sizeof *pieces);
    int *np = malloc((size_t)t->ncol * sizeof *np), H = 1;
    for(int c = 0; c < t->ncol; c++){
        np[c] = or_split(t->col[c].ctitle ? t->col[c].ctitle : t->col[c].depvar, &pieces[c]);
        if(np[c] > H) H = np[c];
    }
    for(int h = 0; h < H; h++){
        if(h == H - 1) fputs(t->use_label ? "VARIABLES\tLABELS" : "VARIABLES", o);
        else for(int i = 1; i < lead; i++) fputc('\t', o);
        for(int c = 0; c < t->ncol; c++){
            int k = h - (H - np[c]);
            fprintf(o, "\t%s", k >= 0 && k < np[c] ? pieces[c][k] : "");
        }
        fputc('\n', o);
    }
    for(int c = 0; c < t->ncol; c++) or_split_free(pieces[c], np[c]);
    free(pieces); free(np);
    hdr_rows = 1 + H;
    or_blank_row(o, cells);
    /* the coefficients, the constant last */
    char stars[16], lab[128];
    for(int pass = 0; pass < 2; pass++)
    for(int r = 0; r < t->nrow; r++){
        int is_cons = !strcmp(t->row[r], "_cons");
        if(is_cons != pass) continue;
        int any = 0;
        for(int c = 0; c < t->ncol && !any; c++){
            ORCol *C = &t->col[c];
            for(int j = 0; j < C->K; j++) if(C->show[j] && !strcmp(C->xnames[j], t->row[r])){ any = 1; break; }
        }
        if(!any) continue;
        fputs(is_cons ? "Constant" : t->row[r], o);
        if(t->use_label){ or_label_for(f, t->row[r], lab, sizeof lab); fprintf(o, "\t%s", lab); }
        for(int c = 0; c < t->ncol; c++){
            ORCol *C = &t->col[c]; int k = -1;
            for(int j = 0; j < C->K; j++) if(C->show[j] && !strcmp(C->xnames[j], t->row[r])){ k = j; break; }
            if(k < 0){ fputc('\t', o); continue; }
            if(C->omit[k]){ fputs("\t-", o); continue; }
            or_stars(stars, sizeof stars, C->b[k], C->se[k], C->df_r, C->use_z, t);
            fprintf(o, "\t%.*f%s", t->bdec, C->b[k], stars);
        }
        fputc('\n', o);
        for(int i = 1; i < lead; i++) fputc('\t', o);
        for(int c = 0; c < t->ncol; c++){
            ORCol *C = &t->col[c]; int k = -1;
            for(int j = 0; j < C->K; j++) if(C->show[j] && !strcmp(C->xnames[j], t->row[r])){ k = j; break; }
            if(k < 0 || C->omit[k]) fputc('\t', o);
            else fprintf(o, "\t(%.*f)", t->dec, C->se[k]);
        }
        fputc('\n', o);
    }
    or_blank_row(o, cells);
    if(!t->noobs){
        fputs("Observations", o);
        for(int i = 1; i < lead; i++) fputc('\t', o);
        for(int c = 0; c < t->ncol; c++){ char b[40]; or_commas(b, sizeof b, t->col[c].N); fprintf(o, "\t%s", b); }
        fputc('\n', o);
    }
    { int any = 0; for(int c = 0; c < t->ncol; c++) if(t->col[c].has_r2) any = 1;
      if(any && !t->nor2){
          fputs("R-squared", o);
          for(int i = 1; i < lead; i++) fputc('\t', o);
          for(int c = 0; c < t->ncol; c++){
              if(t->col[c].has_r2) fprintf(o, "\t%.*f", t->dec, t->col[c].r2); else fputc('\t', o); }
          fputc('\n', o);
      } }
    { const char *gv = NULL; for(int c = 0; c < t->ncol; c++) if(t->col[c].n_groups > 0 && !gv) gv = t->col[c].gvar;
      if(gv){
          fprintf(o, "Number of %s", gv[0] ? gv : "groups");
          for(int i = 1; i < lead; i++) fputc('\t', o);
          for(int c = 0; c < t->ncol; c++){
              if(t->col[c].n_groups > 0){ char b[40]; or_commas(b, sizeof b, t->col[c].n_groups); fprintf(o, "\t%s", b); }
              else fputc('\t', o); }
          fputc('\n', o);
      } }
    /* addtext rows, then addstat rows: the union over the columns, in
     * the order first seen */
    for(int kind = 0; kind < 2; kind++){
        char **seen = NULL; int nseen = 0;
        for(int c = 0; c < t->ncol; c++){
            ORCol *C = &t->col[c]; int cnt = kind ? C->nstat : C->ntext;
            for(int s2 = 0; s2 < cnt; s2++){
                const char *key = kind ? C->statname[s2] : C->textkey[s2]; int dup = 0;
                for(int m = 0; m < nseen; m++) if(!strcmp(seen[m], key)) dup = 1;
                if(!dup){ seen = realloc(seen, (size_t)(nseen + 1) * sizeof *seen); seen[nseen++] = (char*)key; }
            }
        }
        for(int m = 0; m < nseen; m++){
            fputs(seen[m], o);
            for(int i = 1; i < lead; i++) fputc('\t', o);
            for(int c = 0; c < t->ncol; c++){
                ORCol *C = &t->col[c]; int cnt = kind ? C->nstat : C->ntext, hit = -1;
                for(int s2 = 0; s2 < cnt; s2++) if(!strcmp(kind ? C->statname[s2] : C->textkey[s2], seen[m])) hit = s2;
                if(hit < 0) fputc('\t', o);
                else if(!kind) fprintf(o, "\t%s", C->textval[hit]);
                else if(sv_is_miss(C->statval[hit])) fputs("\t.", o);
                else { char b[64]; or_statfmt(b, sizeof b, C->statval[hit], t->adec); fprintf(o, "\t%s", b); }
            }
            fputc('\n', o);
        }
        free(seen);
    }
    if(!t->nonotes){
        or_text_row(o, "Standard errors in parentheses", cells); note_rows++;
        if(!t->noaster){
            note_rows++;
            char leg[160];
            snprintf(leg, sizeof leg, "%s p<%s, %s p<%s, %s p<%s",
                     t->sym[0], t->atxt[0], t->sym[1], t->atxt[1], t->sym[2], t->atxt[2]);
            or_text_row(o, leg, cells);
        }
    }
    for(int i = 0; i < t->nnote; i++){ or_text_row(o, t->note[i], cells); note_rows++; }
    fclose(o);
    FILE *out = fopen(txtname, "w");
    if(!out) tea_err("cannot write %s\n", txtname);
    else { fwrite(tsv, 1, tsvlen, out); fclose(out); }
    if(xmlname[0]) or_render_xml(t, xmlname, tsv, hdr_rows, note_rows);
    free(tsv);
}

/* take back the column being added (an option of it was wrong) */
static void or_drop_last(ORTable *t){
    ORCol *C = &t->col[--t->ncol];
    free(C->ctitle); free(C->xnames); free(C->b); free(C->se); free(C->omit); free(C->show);
    for(int i = 0; i < C->nstat; i++) free(C->statname[i]);
    for(int i = 0; i < C->ntext; i++){ free(C->textkey[i]); free(C->textval[i]); }
    free(C->statname); free(C->statval); free(C->textkey); free(C->textval);
}

int do_outreg2(Cmd *c);
int do_outreg2(Cmd *c){
    Estimates *E = tea_last_estimates();
    if(!E){ tea_err("no estimation results\n"); return 301; }

    /* `using FILE` from the varlist part */
    char fname[1024] = "";
    { const char *u = strstr(c->varlist, "using");
      if(!u){ tea_err("using FILE required\n"); return 198; }
      u += 5; while(*u==' ')u++;
      size_t w = 0; int inq = (*u=='"'); if(inq)u++;
      while(*u && w < sizeof fname - 1 && (inq ? *u!='"' : *u!=' ')) fname[w++]=*u++;
      fname[w]=0;
    }
    if(!fname[0]){ tea_err("using FILE required\n"); return 198; }

    const char *opts = c->options;
    { int orc = or_check_options(opts); if(orc) return orc; }

    /* keep() and drop(): which coefficients of this column are shown */
    char *keepv = or_opt(opts, "keep"), *dropv = or_opt(opts, "drop");
    if(keepv && dropv){ tea_err("keep() and drop() may not be combined\n"); free(keepv); free(dropv); return 198; }
    char (*xn)[33] = malloc((size_t)(E->K > 0 ? E->K : 1) * 33);
    for(int k = 0; k < E->K; k++) or_canon(E->xnames[k], xn[k], 33);
    or_mark_base(xn, E->K);
    char *show = malloc((size_t)(E->K > 0 ? E->K : 1));
    for(int k = 0; k < E->K; k++) show[k] = keepv ? 0 : 1;
    if(keepv || dropv){
        char *list = strdup(keepv ? keepv : dropv);
        char *svw = NULL;
        for(char *w = strtok_r(list, " \t", &svw); w; w = strtok_r(NULL, " \t", &svw)){
            int hit = 0;
            for(int k = 0; k < E->K; k++)
                if(or_word_matches(w, xn[k])){ show[k] = keepv ? 1 : 0; hit = 1; }
            if(!hit){
                /* a variable of the data that is not in this model is
                 * fine; anything else is a misspelling */
                const char *base = w; const char *dot = strrchr(w, '.');
                if(dot && !strchr(w, '#')) base = dot + 1;
                int known = !strchr(w, '*') && !strchr(w, '?');
                if(known && strchr(w, '#')){
                    /* every part of an interaction must be a variable */
                    char tmp[256]; snprintf(tmp, sizeof tmp, "%s", w);
                    for(char *q = tmp; q && *q; ){
                        char *nx = strchr(q, '#'); if(nx) *nx++ = 0;
                        const char *d2 = strrchr(q, '.'); const char *b2 = d2 ? d2 + 1 : q;
                        if(var_find_abbrev(c->f, b2) < 0) known = 0;
                        q = nx;
                    }
                } else if(known && var_find_abbrev(c->f, base) < 0) known = 0;
                if(!known){
                    tea_err("%s(): %s is neither a coefficient of this model nor a variable\n",
                            keepv ? "keep" : "drop", w);
                    free(list); free(keepv); free(dropv); free(show); free(xn); return 111;
                }
            }
        }
        free(list);
        if(keepv) for(int k = 0; k < E->K; k++) if(!strcmp(xn[k], "_cons")) show[k] = 1;
    }
    free(keepv); free(dropv);
    if(or_flag(opts, "nocons")) for(int k = 0; k < E->K; k++) if(!strcmp(xn[k], "_cons")) show[k] = 0;

    int replace = or_flag(opts, "replace");
    ORTable *t = or_get(fname, replace);

    /* table-level presentation options (the last call wins) */
    char *v;
    t->dec = 3;
    if((v = or_opt(opts, "dec")))  { t->dec = atoi(v); free(v); }
    t->bdec = t->dec;
    if((v = or_opt(opts, "bdec"))) { t->bdec = atoi(v); free(v); }
    t->adec = -1;
    if((v = or_opt(opts, "adec"))) { t->adec = atoi(v); free(v); }
    if(or_flag(opts, "label")) t->use_label = 1;
    t->noaster = or_flag(opts, "noaster"); t->nor2 = or_flag(opts, "nor2");
    t->noobs = or_flag(opts, "noobs");     t->nonotes = or_flag(opts, "nonotes");
    if(or_flag(opts, "excel")) t->excel = 1;
    snprintf(t->sym[0],16,"***"); snprintf(t->sym[1],16,"**"); snprintf(t->sym[2],16,"*");
    if((v = or_opt(opts, "symbol"))){
        char **it; int n = or_split(v, &it);
        for(int i = 0; i < n && i < 3; i++) snprintf(t->sym[i], 16, "%s", it[i]);
        or_split_free(it, n); free(v);
    }
    t->alev[0]=0.01; t->alev[1]=0.05; t->alev[2]=0.10;
    snprintf(t->atxt[0],24,"0.01"); snprintf(t->atxt[1],24,"0.05"); snprintf(t->atxt[2],24,"0.1");
    if((v = or_opt(opts, "alpha"))){
        char **it; int n = or_split(v, &it);
        for(int i = 0; i < n && i < 3; i++){ t->alev[i] = atof(it[i]); snprintf(t->atxt[i], 24, "%s", it[i]); }
        or_split_free(it, n); free(v);
    }
    if((v = or_opt(opts, "addnote"))){
        for(int i = 0; i < t->nnote; i++) free(t->note[i]);
        free(t->note);
        t->nnote = or_split(v, &t->note);
        free(v);
    }

    /* the new column, from the current estimates */
    t->col = realloc(t->col, (size_t)(t->ncol + 1) * sizeof(ORCol));
    ORCol *C = &t->col[t->ncol++];
    memset(C, 0, sizeof *C);
    if((v = or_opt(opts, "ctitle"))){
        /* the text between the quotes, commas kept: they break the title */
        size_t L = strlen(v); char *q = v;
        while(*q == ' ') q++;
        if(L >= 2 && *q == '"' && v[L-1] == '"'){ v[L-1] = 0; q++; }
        C->ctitle = strdup(q); free(v);
    }
    snprintf(C->depvar,33,"%s",E->depvar);
    C->K = E->K; C->df_r = E->df_r; C->N = E->N; C->use_z = E->use_z;
    /* R-squared: the model's own (within, for xtreg fe); none for the
     * estimators that have none */
    C->r2 = E->r2; C->has_r2 = isfinite(E->r2) && !sv_is_miss(E->r2) && E->r2 > 0 && !E->use_z;
    C->n_groups = E->n_groups;
    if(E->n_groups > 0 && c->f) snprintf(C->gvar, sizeof C->gvar, "%s", c->f->xt_panel);
    C->xnames = xn;
    C->b  = malloc((size_t)(E->K > 0 ? E->K : 1) * sizeof(double));
    C->se = malloc((size_t)(E->K > 0 ? E->K : 1) * sizeof(double));
    C->omit = calloc((size_t)(E->K > 0 ? E->K : 1), 1);
    C->show = show;
    for(int k = 0; k < E->K; k++){
        C->b[k]  = E->b[k];
        C->se[k] = sqrt(E->V[k*E->K + k]);
        C->omit[k] = E->omitted ? (char)E->omitted[k] : 0;
        if(show[k]) or_addrow(t, xn[k]);             /* register row order */
    }

    /* addstat("Name", expr, ...): the values are expressions (e() works) */
    if((v = or_opt(opts, "addstat"))){
        char **it; int n = or_split(v, &it);
        if(n % 2){ tea_err("addstat() needs a name and a value for each statistic\n");
                   or_split_free(it, n); free(v); or_drop_last(t); return 198; }
        C->statname = malloc((size_t)(n/2 + 1) * sizeof(char*));
        C->statval  = malloc((size_t)(n/2 + 1) * sizeof(double));
        for(int i = 0; i + 1 < n; i += 2){
            const char *pe; Node *a = expr_parse(it[i+1], c->f, &pe);
            double val = SV_MISS;
            if(a){ EvalCtx ec={0}; ec.f=c->f; ec.n=1; ec.N=(int)c->f->nobs;
                   EVal r = expr_eval(a,&ec);
                   if(!r.is_str) val = r.num;
                   eval_free(&r); node_free(a); }
            else { tea_err("addstat(): %s: %s\n", it[i+1], pe ? pe : "not an expression");
                   or_split_free(it, n); free(v); or_drop_last(t); return 198; }
            C->statname[C->nstat] = strdup(it[i]);
            C->statval[C->nstat++] = val;
        }
        or_split_free(it, n); free(v);
    }
    if((v = or_opt(opts, "addtext"))){
        char **it; int n = or_split(v, &it);
        C->textkey = malloc((size_t)(n/2 + 1) * sizeof(char*));
        C->textval = malloc((size_t)(n/2 + 1) * sizeof(char*));
        for(int i = 0; i + 1 < n; i += 2){
            C->textkey[C->ntext] = strdup(it[i]);
            C->textval[C->ntext] = strdup(it[i+1]);
            C->ntext++;
        }
        or_split_free(it, n); free(v);
    }

    or_render(t, c->f);
    if(!or_flag(opts,"noout") && !c->quiet){
        char txtname[1100], xmlname[1100];
        or_names(t, txtname, xmlname, sizeof txtname);
        if(xmlname[0]) printf("(outreg2: column %d written to %s and %s)\n", t->ncol, txtname, xmlname);
        else printf("(outreg2: column %d written to %s)\n", t->ncol, txtname);
    }
    return 0;
}
