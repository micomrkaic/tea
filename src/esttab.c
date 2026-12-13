/* tea -- tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * esttab.c -- eststo, estpost, estadd, esttab (v1.6.97).
 *
 * These are the commands of the estout package (not of Stata itself),
 * as far as a table of posted statistics needs them:
 *
 *   estpost tabstat varlist [if] [in], statistics(mean sd count ...)
 *                                      [columns(statistics) listwise]
 *       the statistics, one vector for each (e(mean), e(sd), e(count),
 *       ...), with the variables as its column names
 *   estadd matrix NAME = M [, replace]
 *       M becomes e(NAME) of the current results
 *   eststo [NAME]         keep the current e() results under a name
 *   eststo clear          forget them all
 *   eststo [NAME]: cmd    run cmd, then keep its results
 *   esttab [NAMES] [using FILE] , cells(...) [...]
 *       a table: a row for each variable, and for each set kept the
 *       columns that cells() names
 *
 * esttab without cells(), the table of regression coefficients, is not
 * here: outreg2 and estout make those.
 *
 * Written from the documented behavior of the package.  Its tab- and
 * comma-separated output is meant to be the package's cell for cell;
 * the RTF is tea's own markup around the same cells. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include "value.h"
#include "cmd.h"
#include "interp.h"
#include "matrix.h"
#include "expr.h"

extern int g_current_line;
static void tea_err(const char *fmt, ...){
    va_list ap; va_start(ap, fmt);
    if(g_current_line) fprintf(stderr, "line %d: ", g_current_line);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

/* ---- the sets eststo keeps ------------------------------------------- */
typedef struct ESet {
    char name[33];
    int nm; TeaMat *m;            /* the e() matrices, copies; names without e( ) */
    MacroKV *mac;                 /* the e() scalars and macros, keys e(name) */
    struct ESet *next;
} ESet;
static ESet *g_sets = NULL;
static int g_set_serial = 0;

static void eset_free(ESet *s){
    for(int i=0;i<s->nm;i++){ free(s->m[i].v); free(s->m[i].rn); free(s->m[i].cn); }
    free(s->m); mac_clear(&s->mac); free(s);
}
static ESet *eset_find(const char *nm){ for(ESet *s=g_sets;s;s=s->next) if(!strcmp(s->name,nm)) return s; return NULL; }
static void eset_drop(const char *nm){
    for(ESet **pp=&g_sets; *pp; pp=&(*pp)->next) if(!strcmp((*pp)->name,nm)){ ESet *d=*pp; *pp=d->next; eset_free(d); return; }
}
static TeaMat *eset_mat(ESet *s, const char *nm){ for(int i=0;i<s->nm;i++) if(!strcmp(s->m[i].name,nm)) return &s->m[i]; return NULL; }

static int is_name(const char *s){
    if(!(isalpha((unsigned char)*s) || *s=='_')) return 0;
    for(;*s;s++) if(!(isalnum((unsigned char)*s) || *s=='_')) return 0;
    return 1;
}
static void unq(char *s){
    size_t L=strlen(s);
    while(L && s[L-1]==' ') s[--L]=0;
    char *p=s; while(*p==' ') p++;
    L=strlen(p);
    if(L>=2 && p[0]=='"' && p[L-1]=='"'){ p[L-1]=0; p++; }
    if(p!=s) memmove(s,p,strlen(p)+1);
}

/* keep the current e() results under nm */
static int eset_store(Cmd *c, const char *nm){
    int any=0;
    for(TeaMat *t=tea_mat_first(); t; t=t->next) if(!strncmp(t->name,"e(",2)) any++;
    int anymac=0;
    for(MacroKV *k=c->ip->rret; k; k=k->next) if(!strncmp(k->name,"e(",2)) anymac++;
    if(!any && !anymac){ tea_err("eststo: there are no estimation results to keep (last estimates not found)\n"); return 301; }
    eset_drop(nm);
    ESet *s=calloc(1,sizeof *s); snprintf(s->name,sizeof s->name,"%s",nm);
    s->m=calloc((size_t)(any?any:1),sizeof(TeaMat));
    for(TeaMat *t=tea_mat_first(); t; t=t->next){
        if(strncmp(t->name,"e(",2)) continue;
        TeaMat *d=&s->m[s->nm++];
        snprintf(d->name,sizeof d->name,"%.*s",(int)strlen(t->name)-3,t->name+2);
        d->r=t->r; d->c=t->c;
        size_t nn=(size_t)t->r*t->c; d->v=malloc((nn?nn:1)*sizeof(double)); memcpy(d->v,t->v,nn*sizeof(double));
        if(t->rn){ d->rn=malloc((size_t)t->r*33); memcpy(d->rn,t->rn,(size_t)t->r*33); }
        if(t->cn){ d->cn=malloc((size_t)t->c*33); memcpy(d->cn,t->cn,(size_t)t->c*33); }
    }
    for(MacroKV *k=c->ip->rret; k; k=k->next) if(!strncmp(k->name,"e(",2)) mac_set(&s->mac,k->name,k->val);
    /* at the end of the list: esttab with no names takes them in the order kept */
    ESet **pp=&g_sets; while(*pp) pp=&(*pp)->next; *pp=s;
    return 0;
}

/* ---- eststo ----------------------------------------------------------- */
int do_eststo(Cmd *c);
int do_eststo(Cmd *c){
    const char *a=c->args; while(*a==' ') a++;
    char nm[64]=""; const char *colon=NULL;
    { int d=0; int q=0; for(const char *p=a; *p; p++){ if(*p=='"') q=!q; else if(!q && *p=='(') d++; else if(!q && *p==')') d--; else if(!q && d==0 && *p==':'){ colon=p; break; } else if(!q && d==0 && *p==',') break; } }
    { char head[128]; snprintf(head,sizeof head,"%.*s",(int)((colon?colon:a+strcspn(a,","))-a),a); sscanf(head,"%63s",nm); }
    if(!strcmp(nm,"clear") && !colon){
        while(g_sets){ ESet *d=g_sets; g_sets=d->next; eset_free(d); }
        g_set_serial=0;
        return 0;
    }
    if(!strcmp(nm,"dir") && !colon){
        if(!g_sets) printf("(no results kept by eststo)\n");
        for(ESet *s=g_sets;s;s=s->next){ const char *cm=mac_get(s->mac,"e(cmd)"); printf("  %-16s %s\n", s->name, cm?cm:""); }
        return 0;
    }
    if(nm[0] && !is_name(nm)){ tea_err("eststo: %s is not a name\n", nm); return 198; }
    if(colon){
        const char *cmd=colon+1; while(*cmd==' ') cmd++;
        if(!*cmd){ tea_err("eststo: a command after the colon\n"); return 198; }
        int rc=run_line(c->ip,cmd);
        if(rc) return rc;
    }
    if(!nm[0]) snprintf(nm,sizeof nm,"est%d",++g_set_serial);
    int rc=eset_store(c,nm);
    if(rc) return rc;
#ifndef TEA_DECAF
    /* a model is kept for estimates table, estout and outreg2 as well */
    if(c->ws->last_est){
        char line[128]; snprintf(line,sizeof line,"quietly estimates store %s",nm);
        (void)run_line(c->ip,line);
    }
#endif
    if(!c->quiet && colon) printf("(%s stored)\n", nm);
    return 0;
}

/* ---- estpost tabstat --------------------------------------------------- */
static int dcmp(const void *a,const void *b){ double x=*(const double*)a, y=*(const double*)b; return x<y?-1:x>y; }
/* Stata's percentile: with P = n p / 100, the value at ceil(P), or the
 * mean of that at P and the next when P is whole */
static double pctl(const double *x, size_t n, double p){
    if(!n) return SV_MISS;
    double P=(double)n*p/100.0; size_t k=(size_t)floor(P);
    if((double)k==P){ if(k==0) return x[0]; if(k>=n) return x[n-1]; return (x[k-1]+x[k])/2.0; }
    if(k>=n) return x[n-1];
    return x[k];
}
typedef struct { const char *word, *ename; } PStat;
static const PStat g_pstats[] = {
    {"mean","mean"},{"count","count"},{"n","count"},{"sum","sum"},{"max","max"},{"min","min"},
    {"range","range"},{"sd","sd"},{"variance","variance"},{"var","variance"},{"cv","cv"},
    {"semean","semean"},{"skewness","skewness"},{"kurtosis","kurtosis"},
    {"p1","p1"},{"p5","p5"},{"p10","p10"},{"p25","p25"},{"median","p50"},{"p50","p50"},
    {"p75","p75"},{"p90","p90"},{"p95","p95"},{"p99","p99"},{"iqr","iqr"},{"q","q"},{NULL,NULL}
};
static double pstat(const char *e, const double *x, size_t n){
    /* no observation: every statistic is missing, the count too (the
     * package, run 25; tea 1.6.97 gave a count of 0) */
    if(!n) return SV_MISS;
    if(!strcmp(e,"count")) return (double)n;
    double s=0; for(size_t i=0;i<n;i++) s+=x[i];
    double mean=s/(double)n;
    if(!strcmp(e,"mean")) return mean;
    if(!strcmp(e,"sum")) return s;
    if(!strcmp(e,"min")) return x[0];
    if(!strcmp(e,"max")) return x[n-1];
    if(!strcmp(e,"range")) return x[n-1]-x[0];
    double m2=0,m3=0,m4=0; for(size_t i=0;i<n;i++){ double d=x[i]-mean; m2+=d*d; m3+=d*d*d; m4+=d*d*d*d; }
    double var = n>1 ? m2/(double)(n-1) : SV_MISS;
    if(!strcmp(e,"variance")) return var;
    if(!strcmp(e,"sd")) return sv_is_miss(var)?SV_MISS:sqrt(var);
    if(!strcmp(e,"cv")) return (sv_is_miss(var)||mean==0)?SV_MISS:sqrt(var)/mean;
    if(!strcmp(e,"semean")) return sv_is_miss(var)?SV_MISS:sqrt(var/(double)n);
    if(!strcmp(e,"skewness")){ double v=m2/(double)n; return v>0 ? (m3/(double)n)/pow(v,1.5) : SV_MISS; }
    if(!strcmp(e,"kurtosis")){ double v=m2/(double)n; return v>0 ? (m4/(double)n)/(v*v) : SV_MISS; }
    if(!strcmp(e,"iqr")) return pctl(x,n,75)-pctl(x,n,25);
    if(e[0]=='p' && isdigit((unsigned char)e[1])) return pctl(x,n,atof(e+1));
    return SV_MISS;
}

int do_estpost(Cmd *c);
int do_estpost(Cmd *c){
    char sub[32]=""; const char *a=c->varlist; while(*a==' ') a++;
    sscanf(a,"%31s",sub);
    if(strcmp(sub,"tabstat")){
        tea_err("estpost: tea has  estpost tabstat varlist [if] [in], statistics(...)\n"
                "         (estpost %s is not there)\n", sub[0]?sub:"with no subcommand");
        return 198; }
    a+=strlen(sub);
    int *vv=NULL, nv=varlist_expand(c->f,a,&vv);
    if(nv<1){ tea_err("estpost tabstat: the variables\n"); free(vv); return nv<0?111:100; }
    for(int k=0;k<nv;k++) if(c->f->vars[vv[k]].type!=VT_NUM){ tea_err("estpost tabstat: %s is a string variable\n", c->f->vars[vv[k]].name); free(vv); return 109; }
    if(c->wexp[0]){ tea_err("estpost tabstat: tea's has no weights\n"); free(vv); return 101; }
    { char bb[64]=""; if(opt_value(c->options,"by",bb,sizeof bb)){
        tea_err("estpost tabstat: tea's has no by(); post each group with if and keep it with eststo\n"); free(vv); return 198; } }
    char cb[32]="";
    if(opt_value(c->options,"columns",cb,sizeof cb) || opt_value(c->options,"c",cb,sizeof cb)){
        if(!strncmp(cb,"v",1)){ tea_err("estpost tabstat: tea posts columns(statistics), a vector for each statistic\n"); free(vv); return 198; } }
    bool listwise = opt_present(c->options,"listwise") || opt_present(c->options,"casewise");
    char sb[512]="mean";
    if(!opt_value(c->options,"statistics",sb,sizeof sb) && !opt_value(c->options,"stats",sb,sizeof sb)) (void)opt_value(c->options,"s",sb,sizeof sb);
    const char *en[32]; int ns=0; char words[512]; snprintf(words,sizeof words,"%s",sb);
    char *sv=NULL;
    for(char *t=strtok_r(words," ,",&sv); t; t=strtok_r(NULL," ,",&sv)){
        const char *e=NULL;
        for(int i=0;g_pstats[i].word;i++) if(!strcmp(g_pstats[i].word,t)) e=g_pstats[i].ename;
        if(!e){ tea_err("estpost tabstat: unknown statistic %s\n", t); free(vv); return 198; }
        if(!strcmp(e,"q")){ const char *q3[3]={"p25","p50","p75"}; for(int j=0;j<3 && ns<32;j++) en[ns++]=q3[j]; continue; }
        int dup=0; for(int j=0;j<ns;j++) if(!strcmp(en[j],e)) dup=1;
        if(!dup && ns<32) en[ns++]=e;
    }
    /* the rows of if and in */
    Node *ifn=NULL; const char *pe=NULL;
    if(c->ifexp[0]){ ifn=expr_parse(c->ifexp,c->f,&pe); if(!ifn){ tea_err("estpost tabstat: if: %s\n", pe?pe:"error"); free(vv); return 111; } }
    size_t n=c->f->nobs; unsigned char *sel=malloc(n?n:1); size_t N=0;
    EvalCtx ec={0}; ec.f=c->f;
    for(size_t i=0;i<n;i++){
        int ok=1;
        if(c->in_lo>0&&(long)i+1<c->in_lo) ok=0;
        if(c->in_hi>0&&(long)i+1>c->in_hi) ok=0;
        if(ok && ifn){ ec.i=i; ec.n=(long)i+1; ec.N=(long)n; ok=expr_eval_bool(ifn,&ec); }
        if(ok && listwise) for(int k=0;k<nv;k++){ double x=c->f->vars[vv[k]].num[i]; if(sv_is_miss(x)||isnan(x)){ ok=0; break; } }
        sel[i]=(unsigned char)ok; if(ok) N++;
    }
    node_free(ifn); tsidx_free(ec.tsidx); accs_free(&ec.accs);
    double *res=malloc((size_t)ns*nv*sizeof(double)), *buf=malloc((n?n:1)*sizeof(double));
    for(int k=0;k<nv;k++){
        size_t m=0; const double *x=c->f->vars[vv[k]].num;
        for(size_t i=0;i<n;i++) if(sel[i] && !sv_is_miss(x[i]) && !isnan(x[i])) buf[m++]=x[i];
        qsort(buf,m,sizeof(double),dcmp);
        for(int j=0;j<ns;j++) res[(size_t)j*nv+k]=pstat(en[j],buf,m);
    }
    free(buf); free(sel);
    /* the table */
    if(!c->quiet){
        printf("\n%12s |", "");
        for(int j=0;j<ns;j++) printf(" e(%s)%*s", en[j], (int)(9-strlen(en[j])>0?9-strlen(en[j]):0), "");
        printf("\n-------------+"); for(int j=0;j<ns;j++) printf("-------------"); printf("\n");
        for(int k=0;k<nv;k++){
            printf("%12.12s |", c->f->vars[vv[k]].name);
            for(int j=0;j<ns;j++){ double x=res[(size_t)j*nv+k]; if(sv_is_miss(x)) printf(" %11s ","."); else printf(" %11.7g ",x); }
            printf("\n");
        }
    }
    /* the results: the scalars first (they begin a new set of e()), then the vectors */
    char bb[48]; snprintf(bb,sizeof bb,"%zu",N);
    mac_set(&c->ip->rret,"e(cmd)","estpost");
    mac_set(&c->ip->rret,"e(subcmd)","tabstat");
    mac_set(&c->ip->rret,"e(N)",bb);
    { char st[512]=""; size_t L=0; for(int j=0;j<ns;j++) L+=(size_t)snprintf(st+L,sizeof st-L,"%s%s",j?" ":"",en[j]); mac_set(&c->ip->rret,"e(stats)",st); }
    { char vl[2048]=""; size_t L=0; for(int k=0;k<nv && L+34<sizeof vl;k++) L+=(size_t)snprintf(vl+L,sizeof vl-L,"%s%s",k?" ":"",c->f->vars[vv[k]].name); mac_set(&c->ip->rret,"e(vars)",vl); }
    char (*cn)[33]=calloc((size_t)nv,33);
    for(int k=0;k<nv;k++) snprintf(cn[k],33,"%.32s",c->f->vars[vv[k]].name);
    for(int j=0;j<ns;j++){
        char nm[48]; snprintf(nm,sizeof nm,"e(%s)",en[j]);
        char rn[1][33]; snprintf(rn[0],33,"%s",en[j]);
        tea_mat_set(nm,1,nv,res+(size_t)j*nv,(const char(*)[33])rn,(const char(*)[33])cn);
    }
    free(cn); free(res); free(vv);
    return 0;
}

/* ---- estadd ------------------------------------------------------------ */
int do_estadd(Cmd *c);
int do_estadd(Cmd *c){
    const char *a=c->args; while(*a==' ') a++;
    char sub[32]=""; sscanf(a,"%31s",sub);
    if(strcmp(sub,"matrix") && strcmp(sub,"mat")){
        tea_err("estadd: tea has  estadd matrix NAME = M [, replace]\n"
                "        (estadd %s is not there)\n", sub[0]?sub:"with no subcommand");
        return 198; }
    a+=strlen(sub); while(*a==' ') a++;
    char body[512]; snprintf(body,sizeof body,"%s",a);
    { int d=0; for(char *p=body;*p;p++){ if(*p=='(') d++; else if(*p==')') d--; else if(*p==',' && d==0){ *p=0; break; } } }
    if(strchr(body,':')){ tea_err("estadd: tea's adds to the current results; add before eststo keeps them\n"); return 198; }
    char *eq=strchr(body,'=');
    char nm[64]="", src[256]="";
    if(eq){ *eq=0; sscanf(body,"%63s",nm); snprintf(src,sizeof src,"%s",eq+1); unq(src); }
    else { sscanf(body,"%63s",nm); snprintf(src,sizeof src,"%s",nm); }
    if(!is_name(nm) || strlen(nm)>28){ tea_err("estadd matrix: a name, then = and the matrix:  estadd matrix count = C\n"); return 198; }
    TeaMat *m=tea_mat_get(src);
    if(!m){ tea_err("estadd matrix: matrix %s not found\n", src); return 111; }
    int anye=0;
    for(TeaMat *t=tea_mat_first(); t; t=t->next) if(!strncmp(t->name,"e(",2)) anye=1;
    if(!anye && !mac_get(c->ip->rret,"e(cmd)")){ tea_err("estadd: there are no estimation results to add to (last estimates not found)\n"); return 301; }
    char en[48]; snprintf(en,sizeof en,"e(%s)",nm);
    if(tea_mat_get(en) && !opt_present(c->options,"replace")){
        tea_err("estadd matrix: e(%s) already defined (the option replace replaces it)\n", nm); return 110; }
    /* m may be e(nm) itself: copy before it is replaced */
    size_t nn=(size_t)m->r*m->c; double *v=malloc((nn?nn:1)*sizeof(double)); memcpy(v,m->v,nn*sizeof(double));
    int r=m->r, cc=m->c;
    char (*rn)[33]=NULL, (*cn)[33]=NULL;
    if(m->rn){ rn=malloc((size_t)r*33); memcpy(rn,m->rn,(size_t)r*33); }
    if(m->cn){ cn=malloc((size_t)cc*33); memcpy(cn,m->cn,(size_t)cc*33); }
    tea_mat_set(en,r,cc,v,(const char(*)[33])rn,(const char(*)[33])cn);
    free(v); free(rn); free(cn);
    if(!c->quiet) printf("\nadded matrix:\n%15s e(%s) :  %d x %d\n","",nm,r,cc);
    return 0;
}

/* ---- esttab ------------------------------------------------------------ */
typedef struct { char stat[33]; char fmt[24]; char label[81]; int has_label; } Cell;
enum { F_FIXED, F_TAB, F_CSV, F_RTF };

/* the quoted or bare words of an option's text, one after another */
static int words_of(const char *s, char out[][256], int max){
    int n=0;
    while(*s && n<max){
        while(*s==' ') s++;
        if(!*s) break;
        size_t L=0;
        if(s[0]=='`' && s[1]=='"'){ s+=2; while(*s && !(s[0]=='"' && s[1]=='\'') && L<255) out[n][L++]=*s++; if(*s) s+=2; }
        else if(*s=='"'){ s++; while(*s && *s!='"' && L<255) out[n][L++]=*s++; if(*s=='"') s++; }
        else { int d=0; while(*s && (d>0 || *s!=' ') && L<255){ if(*s=='(') d++; else if(*s==')') d--; out[n][L++]=*s++; } }
        out[n][L]=0; n++;
    }
    return n;
}
/* fmt(2) -> %.2f; fmt(%9.3f) as given.  0 if it is neither. */
static int cell_fmt(const char *f, char *out, size_t n){
    while(*f==' ') f++;
    if(isdigit((unsigned char)*f)){ char *e; long d=strtol(f,&e,10); while(*e==' ') e++; if(*e || d>20) return 0; snprintf(out,n,"%%.%ldf",d); return 1; }
    if(*f=='%'){
        size_t L=strlen(f); while(L && f[L-1]==' ') L--;
        if(L<3 || L>=n || !strchr("fge",f[L-1])) return 0;
        for(size_t i=1;i+1<L;i++) if(!isdigit((unsigned char)f[i]) && f[i]!='.' && f[i]!='-') return 0;
        snprintf(out,n,"%.*s",(int)L,f); return 1;
    }
    return 0;
}
static void fmt_num(double x, const char *fmt, char *out, size_t n){
    if(sv_is_miss(x) || isnan(x)){ snprintf(out,n,"."); return; }
    char t[64]; snprintf(t,sizeof t,fmt,x);
    char *p=t; while(*p==' ') p++;
    snprintf(out,n,"%s",p);
}

int do_esttab(Cmd *c);
int do_esttab(Cmd *c){
    /* names and using: the part before the comma */
    char head[2048]; snprintf(head,sizeof head,"%s",c->args);
    { int d=0,q=0; for(char *p=head;*p;p++){ if(*p=='"') q=!q; else if(!q&&*p=='(') d++; else if(!q&&*p==')') d--; else if(!q&&d==0&&*p==','){ *p=0; break; } } }
    char fn[1024]=""; 
    { char *u=strstr(head," using "); if(!u && !strncmp(head,"using ",6)) u=head-1;
      if(u){ snprintf(fn,sizeof fn,"%s",u+7); unq(fn); if(u>=head) *u=0; else head[0]=0; } }
    ESet *S[64]; int nS=0;
    { char hw[2048]; snprintf(hw,sizeof hw,"%s",head); char *sv=NULL;
      for(char *t=strtok_r(hw," ",&sv); t; t=strtok_r(NULL," ",&sv)){
          if(!strcmp(t,"*") || !strcmp(t,"_all")){ for(ESet *s=g_sets;s && nS<64;s=s->next) S[nS++]=s; continue; }
          ESet *s=eset_find(t);
          if(!s){ tea_err("esttab: %s is not a set of results kept by eststo\n", t); return 111; }
          if(nS<64) S[nS++]=s;
      } }
    if(!nS) for(ESet *s=g_sets;s && nS<64;s=s->next) S[nS++]=s;
    if(!nS){ tea_err("esttab: no results kept (eststo NAME after estpost or an estimation)\n"); return 301; }
    /* cells() */
    static char cb[1024]; cb[0]=0;
    if(!opt_value(c->options,"cells",cb,sizeof cb) && !opt_value(c->options,"cell",cb,sizeof cb)){
        tea_err("esttab: tea's esttab makes tables of posted statistics and needs cells():\n"
                "            esttab a b, cells(\"mean(fmt(2)) sd(fmt(2)) count(fmt(0))\")\n"
                "        The table of regression coefficients is made by outreg2 or estout.\n");
        return 198; }
    /* rows of cells: each quoted group is one row of cells side by side;
     * bare words are a row each */
    static char grp[16][256]; int ng=words_of(cb,grp,16);
    Cell cell[16][16]; int ncell[16]; int rows_of_cells=0;
    for(int g=0;g<ng;g++){
        static char w[16][256]; int nw;
        /* a bare word is one cell with its suboptions; a quoted group may hold several */
        nw=words_of(grp[g],w,16);
        ncell[rows_of_cells]=0;
        for(int k=0;k<nw;k++){
            Cell *ce=&cell[rows_of_cells][ncell[rows_of_cells]];
            memset(ce,0,sizeof *ce); snprintf(ce->fmt,sizeof ce->fmt,"%%.7g");
            char *lp=strchr(w[k],'(');
            snprintf(ce->stat,sizeof ce->stat,"%.*s",(int)(lp?(size_t)(lp-w[k]):strlen(w[k]))<32?(int)(lp?(size_t)(lp-w[k]):strlen(w[k])):32,w[k]);
            if(!is_name(ce->stat)){ tea_err("esttab: cells(): %s is not the name of a result\n", w[k]); return 198; }
            if(lp){
                char sub[256]; snprintf(sub,sizeof sub,"%s",lp+1);
                size_t L=strlen(sub); if(L && sub[L-1]==')') sub[L-1]=0;
                char v[128];
                if(opt_value(sub,"fmt",v,sizeof v)){ if(!cell_fmt(v,ce->fmt,sizeof ce->fmt)){ tea_err("esttab: cells(): fmt(%s): a number of decimals, or a format like %%9.2f\n", v); return 198; } }
                if(opt_value(sub,"label",v,sizeof v)){ unq(v); snprintf(ce->label,sizeof ce->label,"%s",v); ce->has_label=1; }
                /* anything else in there is not tea's */
                char sc[256]; snprintf(sc,sizeof sc,"%s",sub); char *sv2=NULL;
                for(char *t=strtok_r(sc," ",&sv2); t; t=strtok_r(NULL," ",&sv2)){
                    if(!strncmp(t,"fmt(",4) || !strncmp(t,"label(",6)) continue;
                    if(strchr(t,')') && !strchr(t,'(')) continue;      /* the tail of a label with blanks */
                    if(ce->has_label && !strchr(t,'(')) continue;
                    tea_err("esttab: cells(): %s(%s): tea's cells take fmt() and label()\n", ce->stat, t); return 198;
                }
            }
            ncell[rows_of_cells]++;
        }
        if(ncell[rows_of_cells]) rows_of_cells++;
    }
    if(!rows_of_cells){ tea_err("esttab: cells() names no result\n"); return 198; }
    int ncol=0; for(int g=0;g<rows_of_cells;g++) if(ncell[g]>ncol) ncol=ncell[g];
    /* the options */
    bool o_label=opt_present(c->options,"label"), o_nonum=opt_present(c->options,"nonumbers")||opt_present(c->options,"nonumber");
    bool o_noobs=opt_present(c->options,"noobs"), o_nomt=opt_present(c->options,"nomtitles")||opt_present(c->options,"nomtitle");
    bool o_replace=opt_present(c->options,"replace"), o_append=opt_present(c->options,"append");
    (void)opt_present(c->options,"nostar"); (void)opt_present(c->options,"nonotes"); (void)opt_present(c->options,"nogaps"); (void)opt_present(c->options,"plain");
    int format=F_FIXED;
    if(fn[0]){ const char *dot=strrchr(fn,'.');
        if(dot && !strcmp(dot,".rtf")) format=F_RTF; else if(dot && !strcmp(dot,".csv")) format=F_CSV;
        else if(dot && (!strcmp(dot,".tex") || !strcmp(dot,".html") || !strcmp(dot,".htm") || !strcmp(dot,".md"))){
            if(!opt_present(c->options,"tab") && !opt_present(c->options,"csv") && !opt_present(c->options,"fixed")){
                tea_err("esttab: tea's esttab writes tab-separated (tab), comma-separated (csv), fixed (fixed) and RTF (rtf) tables, not %s\n", dot); return 198; } }
    }
    if(opt_present(c->options,"tab")) format=F_TAB;
    if(opt_present(c->options,"csv")) format=F_CSV;
    if(opt_present(c->options,"rtf")) format=F_RTF;
    if(opt_present(c->options,"fixed")) format=F_FIXED;
    { static const char *no[]={"tex","booktabs","html","smcl","md","mmd","wide","scsv","scalars","stats","keep","drop","order","rename","unstack",NULL};
      for(int i=0;no[i];i++){ char v[8]; if(opt_present(c->options,no[i]) || opt_value(c->options,no[i],v,sizeof v)){
          tea_err("esttab: the option %s is not in tea's esttab\n", no[i]); return 198; } } }
    static char mt[64][256]; int nmt=0;
    { static char v[2048]; if(opt_value(c->options,"mtitles",v,sizeof v) || opt_value(c->options,"mtitle",v,sizeof v)) nmt=words_of(v,mt,64); }
    static char cl[16][256]; int ncl=-1;
    { static char v[1024]; if(opt_value(c->options,"collabels",v,sizeof v)){ ncl=words_of(v,cl,16); if(ncl==1 && !strcmp(cl[0],"none")) ncl=0; }
      else if(opt_present(c->options,"nocollabels")) ncl=0; }
    static char title[512]; title[0]=0; if(opt_value(c->options,"title",title,sizeof title)) unq(title);
    /* notes: note() and addnotes(); several quoted pieces of note() are one text */
    static char note[4096]; note[0]=0;
    { static char v[4096]; if(opt_value(c->options,"note",v,sizeof v)){ static char pcs[64][256]; int np=words_of(v,pcs,64); size_t L=0;
          int quoted=(strchr(v,'"')!=NULL);
          for(int i=0;i<np && L+260<sizeof note;i++) L+=(size_t)snprintf(note+L,sizeof note-L,"%s%s",(i && !quoted)?" ":"",pcs[i]); } }
    static char addn[16][256]; int naddn=0;
    { static char v[4096]; if(opt_value(c->options,"addnotes",v,sizeof v) || opt_value(c->options,"addnote",v,sizeof v)) naddn=words_of(v,addn,16); }
    /* refcat(var "Title" ..., nolabel) */
    static char rcv[32][256]; int nrc=0; char rclabel[81]="Ref.";
    { static char v[4096]; if(opt_value(c->options,"refcat",v,sizeof v)){
          int d=0,q=0; char *comma=NULL;
          for(char *p=v;*p;p++){ if(*p=='"') q=!q; else if(!q&&*p=='(') d++; else if(!q&&*p==')') d--; else if(!q&&d==0&&*p==',') comma=p; }
          if(comma){ *comma=0; char lv[81]; if(strstr(comma+1,"nolabel")) rclabel[0]=0; else if(opt_value(comma+1,"label",lv,sizeof lv)){ unq(lv); snprintf(rclabel,sizeof rclabel,"%s",lv); } }
          nrc=words_of(v,rcv,32);
          if(nrc%2){ tea_err("esttab: refcat(): a variable and a title for each:  refcat(x \"Group one\" z \"Group two\")\n"); return 198; }
      } }
    /* the rows: the column names of the first cell's vector, set by set */
    static char rname[512][33]; int nr=0;
    for(int s=0;s<nS;s++){
        for(int g=0;g<rows_of_cells;g++) for(int k=0;k<ncell[g];k++){
            TeaMat *m=eset_mat(S[s],cell[g][k].stat);
            if(!m || !m->cn) continue;
            for(int j=0;j<m->c;j++){
                int have=0; for(int i=0;i<nr;i++) if(!strcmp(rname[i],m->cn[j])){ have=1; break; }
                if(!have && nr<512) snprintf(rname[nr++],33,"%s",m->cn[j]);
            }
        }
    }
    { int found=0; for(int s=0;s<nS;s++) for(int g=0;g<rows_of_cells;g++) for(int k=0;k<ncell[g];k++) if(eset_mat(S[s],cell[g][k].stat)) found=1;
      if(!found){ tea_err("esttab: none of the results kept has e(%s)%s\n", cell[0][0].stat, ncell[0]>1||rows_of_cells>1?" or the others of cells()":""); return 111; } }
    /* the table as cells of text: lines of 1 + nS*ncol cells */
    int W=1+nS*ncol;
    size_t capL=(size_t)nr*(size_t)(rows_of_cells+1)+8; char ***L=calloc(capL,sizeof(char**)); int nL=0; int *kind=calloc(capL,sizeof(int));
    #define NEWLINE(K) do{ L[nL]=calloc((size_t)W,sizeof(char*)); for(int _i=0;_i<W;_i++) L[nL][_i]=strdup(""); kind[nL]=(K); nL++; }while(0)
    #define SETC(I,TXT) do{ free(L[nL-1][(I)]); L[nL-1][(I)]=strdup(TXT); }while(0)
    int nhead=0;
    if(!o_nonum){ NEWLINE(1); for(int s=0;s<nS;s++){ char t[16]; snprintf(t,sizeof t,"(%d)",s+1); SETC(1+s*ncol,t); } nhead++; }
    /* the title of a model, unless mtitles() gives it, is its dependent
     * variable: nothing for posted statistics (the package, run 25; tea
     * 1.6.97 wrote the name the results were kept under) */
    if(!o_nomt){ NEWLINE(1);
        for(int s=0;s<nS;s++){ const char *dv=mac_get(S[s]->mac,"e(depvar)"); SETC(1+s*ncol, s<nmt ? mt[s] : (dv?dv:"")); }
        nhead++; }
    /* the label of a column: the cells that stand in it, one below the
     * other, joined by a slash (mean/sd) */
    if(ncl!=0){ NEWLINE(1);
        for(int s=0;s<nS;s++) for(int k=0;k<ncol;k++){
            char t[256]=""; size_t tl=0;
            if(ncl>0){ if(k<ncl) snprintf(t,sizeof t,"%s",cl[k]); }
            else for(int g=0;g<rows_of_cells;g++){
                if(k>=ncell[g]) continue;
                const char *one = cell[g][k].has_label ? cell[g][k].label : cell[g][k].stat;
                if(tl+strlen(one)+2<sizeof t) tl+=(size_t)snprintf(t+tl,sizeof t-tl,"%s%s",tl?"/":"",one);
            }
            SETC(1+s*ncol+k,t); }
        nhead++; }
    for(int i=0;i<nr;i++){
        for(int q=0;q+1<nrc;q+=2) if(!strcmp(rcv[q],rname[i])){
            NEWLINE(3); SETC(0,rcv[q+1]);
            if(rclabel[0]) for(int s=0;s<nS;s++) SETC(1+s*ncol,rclabel);
        }
        for(int g=0;g<rows_of_cells;g++){
            NEWLINE(2);
            if(g==0){
                const char *lab=rname[i];
                if(o_label){ int vi=var_find(c->f,rname[i]); if(vi>=0 && c->f->vars[vi].vlabel[0]) lab=c->f->vars[vi].vlabel; }
                SETC(0,lab);
            }
            for(int s=0;s<nS;s++) for(int k=0;k<ncell[g];k++){
                TeaMat *m=eset_mat(S[s],cell[g][k].stat); if(!m || !m->cn) continue;
                int col=-1; for(int j=0;j<m->c;j++) if(!strcmp(m->cn[j],rname[i])){ col=j; break; }
                if(col<0) continue;
                char t[64]; fmt_num(m->v[col],cell[g][k].fmt,t,sizeof t); SETC(1+s*ncol+k,t);
            }
        }
    }
    int nbody=nL-nhead;
    if(!o_noobs){
        int any=0; for(int s=0;s<nS;s++) if(mac_get(S[s]->mac,"e(N)")) any=1;
        if(any){ NEWLINE(4); SETC(0,o_label?"Observations":"N");
            for(int s=0;s<nS;s++){ const char *v=mac_get(S[s]->mac,"e(N)"); if(v) SETC(1+s*ncol,v); } }
    }
    /* write */
    FILE *fp=stdout;
    if(fn[0]){
        FILE *t=fopen(fn,"r");
        if(t){ fclose(t); if(!o_replace && !o_append){ tea_err("esttab: file %s already exists (the option replace writes over it)\n", fn);
               for(int i=0;i<nL;i++){ for(int j=0;j<W;j++) free(L[i][j]); free(L[i]); } free(L); free(kind); return 602; } }
        fp=fopen(fn,o_append?"a":"w");
        if(!fp){ tea_err("esttab: cannot write %s\n", fn); for(int i=0;i<nL;i++){ for(int j=0;j<W;j++) free(L[i][j]); free(L[i]); } free(L); free(kind); return 603; }
    } else if(c->quiet){ fp=NULL; }
    if(fp && (format==F_TAB || format==F_CSV)){
        char sep = format==F_TAB ? '\t' : ',';
        /* the package writes a comma-separated cell as ="text", which a
         * spreadsheet reads as text (seen in a file it wrote) */
        if(title[0]){ if(format==F_CSV) fprintf(fp,"=\"%s\"\n",title); else fprintf(fp,"%s\n",title); }
        for(int i=0;i<nL;i++){
            for(int j=0;j<W;j++){
                if(j) fputc(sep,fp);
                if(format==F_CSV){ fputs("=\"",fp); for(const char *p=L[i][j];*p;p++){ if(*p=='"') fputc('"',fp); fputc(*p,fp); } fputc('"',fp); }
                else fputs(L[i][j],fp);
            }
            fputc('\n',fp);
        }
        if(note[0]){ if(format==F_CSV) fprintf(fp,"=\"%s\"\n",note); else fprintf(fp,"%s\n",note); }
        for(int i=0;i<naddn;i++){ if(format==F_CSV) fprintf(fp,"=\"%s\"\n",addn[i]); else fprintf(fp,"%s\n",addn[i]); }
    } else if(fp && format==F_FIXED){
        int w0=o_label?20:12, w=12;
        for(int i=0;i<nL;i++){ int l=(int)strlen(L[i][0]); if(l>w0) w0=l; for(int j=1;j<W;j++){ l=(int)strlen(L[i][j]); if(l>w) w=l; } }
        if(w0>40) w0=40;
        int tot=w0+(W-1)*(w+1);
        if(title[0]) fprintf(fp,"\n%s\n",title); else if(fp==stdout) fprintf(fp,"\n");
        for(int j=0;j<tot;j++) fputc('-',fp); fputc('\n',fp);
        for(int i=0;i<nL;i++){
            if(i==nhead || (kind[i]==4 && i==nhead+nbody)){ for(int j=0;j<tot;j++) fputc('-',fp); fputc('\n',fp); }
            fprintf(fp,"%-*.*s",w0,w0,L[i][0]);
            for(int j=1;j<W;j++) fprintf(fp," %*s",w,L[i][j]);
            fputc('\n',fp);
        }
        for(int j=0;j<tot;j++) fputc('-',fp); fputc('\n',fp);
        if(note[0]) fprintf(fp,"%s\n",note);
        for(int i=0;i<naddn;i++) fprintf(fp,"%s\n",addn[i]);
    } else if(fp && format==F_RTF){
        #define RTF_TEXT(S_) do{ for(const unsigned char *_p=(const unsigned char*)(S_);*_p;_p++){ \
            if(*_p=='\\'||*_p=='{'||*_p=='}'){ fputc('\\',fp); fputc(*_p,fp); } \
            else if(*_p<128) fputc(*_p,fp); \
            else { unsigned cp=0; int extra=0; \
                   if((*_p&0xE0)==0xC0){ cp=*_p&0x1F; extra=1; } else if((*_p&0xF0)==0xE0){ cp=*_p&0x0F; extra=2; } else if((*_p&0xF8)==0xF0){ cp=*_p&0x07; extra=3; } else cp='?'; \
                   while(extra-- && _p[1]){ _p++; cp=(cp<<6)|(*_p&0x3F); } \
                   fprintf(fp,"\\u%d?",(int)(cp>32767?(int)cp-65536:(int)cp)); } } }while(0)
        int w0=2600, w=1100; { int longest=0; for(int i=0;i<nL;i++){ int l=(int)strlen(L[i][0]); if(l>longest) longest=l; } w0=600+longest*110; if(w0<1800) w0=1800; if(w0>5200) w0=5200; }
        fprintf(fp,"{\\rtf1\\ansi\\deff0 {\\fonttbl{\\f0\\fnil Times New Roman;}}\n{\\info {\\author .}{\\company .}{\\title .}}\n\\paperw12240\\paperh15840\\margl1440\\margr1440\\margt1440\\margb1440\n\\fs24\n");
        if(title[0]){ fprintf(fp,"\\pard\\keepn\\ql "); RTF_TEXT(title); fprintf(fp,"\\par\n"); }
        for(int i=0;i<nL;i++){
            int top = (i==0), bot = (i==nhead-1 || i==nL-1), topn = (kind[i]==4);
            fprintf(fp,"{\\trowd\\trgaph108\\trleft-108");
            int x=-108+w0;
            for(int j=0;j<W;j++){
                if(top || topn) fprintf(fp,"\\clbrdrt\\brdrw10\\brdrs");
                if(bot) fprintf(fp,"\\clbrdrb\\brdrw10\\brdrs");
                fprintf(fp,"\\cellx%d",x); x+=w;
            }
            fprintf(fp,"\n");
            for(int j=0;j<W;j++){
                fprintf(fp,"\\pard\\intbl\\%s {",j==0?"ql":"qc");
                if(kind[i]==3 && j==0) fprintf(fp,"\\i ");
                RTF_TEXT(L[i][j]);
                fprintf(fp,"}\\cell\n");
            }
            fprintf(fp,"\\row}\n");
        }
        if(note[0]){ fprintf(fp,"{\\pard\\ql\\fs20 "); RTF_TEXT(note); fprintf(fp,"\\par}\n"); }
        for(int i=0;i<naddn;i++){ fprintf(fp,"{\\pard\\ql\\fs20 "); RTF_TEXT(addn[i]); fprintf(fp,"\\par}\n"); }
        fprintf(fp,"}\n");
        #undef RTF_TEXT
    }
    if(fp && fp!=stdout){ fclose(fp); if(!c->quiet) printf("(output written to %s)\n", fn); }
    for(int i=0;i<nL;i++){ for(int j=0;j<W;j++) free(L[i][j]); free(L[i]); }
    free(L); free(kind);
    #undef NEWLINE
    #undef SETC
    return 0;
}
