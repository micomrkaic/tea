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
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <fnmatch.h>

/* ---- varlist expansion -------------------------------------------------- */
static void push(int **a,int *n,int *cap,int v){
    if(*n==*cap){ *cap=*cap?*cap*2:8; *a=realloc(*a,*cap*sizeof(int)); }
    (*a)[(*n)++]=v;
}
int varlist_expand(Frame *f,const char *spec,int **out){
    int *a=NULL,n=0,cap=0; char buf[2048]; snprintf(buf,sizeof buf,"%s",spec);
    char *save=NULL;
    for(char *tok=strtok_r(buf," \t",&save);tok;tok=strtok_r(NULL," \t",&save)){
        /* __tea_in is the row marker a panel command works with (commands.c):
         * not a variable of the user's, so not in _all or a wildcard */
        if(!strcmp(tok,"_all")){ for(int i=0;i<f->nvar;i++) if(strcmp(f->vars[i].name,"__tea_in")) push(&a,&n,&cap,i); continue; }
        char *dash=strchr(tok,'-');
        if(dash && dash!=tok && dash[1]){            /* range a-b by position */
            *dash=0; int lo=var_find_abbrev(f,tok), hi=var_find_abbrev(f,dash+1);
            if(lo>=0&&hi>=0){ if(lo>hi){int t=lo;lo=hi;hi=t;} for(int i=lo;i<=hi;i++)push(&a,&n,&cap,i); continue; }
            *dash='-';
        }
        /* wildcard: '*' (any) or '?' (one char) anywhere in the token.  Use
         * fnmatch for full glob semantics — Stata supports z*, *z, z?, z?x. */
        if(strpbrk(tok,"*?")){
            int matched=0;
            for(int i=0;i<f->nvar;i++)
                if(fnmatch(tok, f->vars[i].name, 0)==0 && strcmp(f->vars[i].name,"__tea_in")){ push(&a,&n,&cap,i); matched=1; }
            if(!matched){ /* Stata: no match is OK (silently empty), not an error */ }
            continue;
        }
        int vi=var_find_abbrev(f,tok);
        if(vi>=0) push(&a,&n,&cap,vi);
        else { free(a); *out=NULL; return -1; }      /* unknown var */
    }
    *out=a; return n;
}

/* ---- split args into varlist / if / in / , options ---------------------- */
/* set by cmd_split when a piece does not fit its field: 1 the list
 * before if/in/comma, 2 the if condition, 3 the options; 0 otherwise */
int g_cmd_split_overflow = 0;
void cmd_split(Cmd *c){
    g_cmd_split_overflow = 0;
    c->varlist[0]=c->ifexp[0]=c->options[0]=c->wexp[0]=0;
    c->wtype=0;
    c->in_lo=c->in_hi=-1; c->in_bad=false;
    const char *s=c->args;
    /* options: everything after first top-level comma.  Must skip over
     * parens AND quoted strings — a comma inside "2,500.00" is part of the
     * literal, not an options separator. */
    const char *comma=NULL; int depth=0; int inq=0;
    for(const char *p=s;*p;p++){
        if(inq){ if(*p=='"') inq=0; continue; }
        if(*p=='"'){ inq=1; continue; }
        if(*p=='(')depth++;
        else if(*p==')')depth--;
        else if(*p==','&&depth==0){ comma=p; break; }
    }
    char head[4096];
    if(comma){ snprintf(head,sizeof head,"%.*s",(int)(comma-s),s);
               if(strlen(comma+1) >= sizeof c->options) g_cmd_split_overflow = 3;
               snprintf(c->options,sizeof c->options,"%s",comma+1); }
    else snprintf(head,sizeof head,"%s",s);

    /* weight clause:  [fweight=exp] | [aweight=exp] | [pweight=exp] |
     * [iweight=exp], each abbreviable to two letters, or [weight=exp].
     * It must stand on its own (start of text or after a space) and
     * open with one of those words; anything else in brackets is a
     * subscript and stays in the expression.  Before v1.6.65 any
     * bracket holding an `=` was taken for a weight, so
     * `generate z = x[_n==1]` lost its subscript without a word. */
    for(char *lb=strchr(head,'['); lb; lb=strchr(lb+1,'[')){
        if(lb!=head && lb[-1]!=' ') continue;
        char *rb=strchr(lb,']'); char *eq=strchr(lb,'=');
        if(!rb||!eq||eq>rb) continue;
        char wt[16]; snprintf(wt,sizeof wt,"%.*s",(int)(eq-lb-1),lb+1);
        { char *q=wt; while(*q==' ')q++; memmove(wt,q,strlen(q)+1);
          for(q=wt;*q;q++) if(*q==' '){ *q=0; break; } }
        size_t wl=strlen(wt);
        int ty=0;
        if(wl>=2 && !strncmp(wt,"fweight",wl)) ty=1;
        else if(wl>=4 && !strncmp(wt,"frequency",wl)) ty=1;
        else if(wl>=2 && !strncmp(wt,"aweight",wl)) ty=2;
        else if(wl>=2 && !strncmp(wt,"pweight",wl)) ty=3;
        else if(wl>=2 && !strncmp(wt,"iweight",wl)) ty=4;
        else if(wl>=1 && !strncmp(wt,"weight",wl)) ty=2;
        if(!ty) continue;
        c->wtype=ty;
        snprintf(c->wexp,sizeof c->wexp,"%.*s",(int)(rb-eq-1),eq+1);
        char *we=c->wexp; while(*we==' ')we++; if(we!=c->wexp)memmove(c->wexp,we,strlen(we)+1);
        for(int z=(int)strlen(c->wexp)-1;z>=0&&c->wexp[z]==' ';z--)c->wexp[z]=0;
        /* excise the [ ... ] from head */
        memmove(lb,rb+1,strlen(rb+1)+1);
        break;
    }

    /* find ' if ' and ' in ' at depth 0, skipping over quoted strings. */
    char *ifp=NULL,*inp=NULL; depth=0; int inq2=0;
    for(char *p=head;*p;p++){
        if(inq2){ if(*p=='"') inq2=0; continue; }
        if(*p=='"'){ inq2=1; continue; }
        if(*p=='(')depth++; else if(*p==')')depth--;
        if(depth==0 && (p==head||p[-1]==' ')){
            if(!strncmp(p,"if ",3)&&!ifp) ifp=p;
            if(!strncmp(p,"in ",3)&&!inp) inp=p;
        }
    }
    char *cut=head+strlen(head);
    if(ifp&&ifp<cut)cut=ifp;
    if(inp&&inp<cut)cut=inp;
    char save=*cut; *cut=0;
    if(strlen(head) >= sizeof c->varlist) g_cmd_split_overflow = 1;
    snprintf(c->varlist,sizeof c->varlist,"%s",head);
    *cut=save;
    /* trim trailing spaces on varlist */
    for(int i=(int)strlen(c->varlist)-1;i>=0&&c->varlist[i]==' ';i--)c->varlist[i]=0;

    if(ifp){ char *end=head+strlen(head); if(inp&&inp>ifp)end=inp;
        char sv=*end;*end=0;
        if(strlen(ifp+3) >= sizeof c->ifexp) g_cmd_split_overflow = 2;
        snprintf(c->ifexp,sizeof c->ifexp,"%s",ifp+3); *end=sv; }
    if(inp){ long a=1,b=-1; char *q=inp+3; while(*q==' ')q++;
        long N=(long)c->f->nobs;
        /* f and l are the first and the last row; a negative number counts
         * from the end: in -5/l is the last five.  (Until v1.6.101 a
         * negative number was no bound at all: in -5/l was every row.) */
        if(*q=='f'||*q=='F'){ a=1; q++; }
        else if(*q=='l'||*q=='L'){ a=N; q++; }
        else a=strtol(q,&q,10);
        int range = 0;
        while(*q==' '||*q=='/'){ if(*q=='/') range=1; q++; }
        if(*q=='l'||*q=='L') b=N;
        else if(*q=='f'||*q=='F') b=1;
        else if(*q && range) b=strtol(q,&q,10);
        else b=a;
        if(a<0) a=N+a+1;
        if(b<0) b=N+b+1;
        /* A range that is not within the data is an error in Stata (198,
         * run 28): in 250/260 on 200 rows, in 0/5, in 10/5.  The command
         * table raises it for the commands that take in (v1.6.103; until
         * then such a range selected no row, or was read as another, and
         * the command went on). */
        if(a<1 || b>N || b<a) c->in_bad=true;
        if(a<1) a=1;                 /* in_lo <= 0 means no bound to the code that reads it */
        if(b<1){ a=N+1; b=N+1; }     /* an end before the first row: no row */
        c->in_lo=a; c->in_hi=b; }
}

/* Option-consumption tracking (Bug 42): the dispatcher registers the
 * current command; every opt_present/opt_value call against that
 * command's option string records the queried name.  After a handler
 * succeeds, any option token nobody asked about is an error — Stata's
 * r(198) — instead of a silent no-op.  Before this, a misspelled
 * option (robusst, _nocons) silently produced default behavior; the
 * underscore case even MATCHED, because the old left-boundary test
 * was !isalnum and '_' is not alnum. */
static const Cmd *g_opt_cmd = NULL;
static char g_opt_names[64][33];
static int  g_opt_n = 0;

void cmd_opt_track_begin(const Cmd *c){ g_opt_cmd = c; g_opt_n = 0; }

static void opt_record(const char *opts, const char *name){
    if(!g_opt_cmd || opts != g_opt_cmd->options) return;
    for(int i = 0; i < g_opt_n; i++)
        if(!strcmp(g_opt_names[i], name)) return;
    if(g_opt_n < 64) snprintf(g_opt_names[g_opt_n++], 33, "%s", name);
}

/* boundaries: an option token starts at the string start or after a
 * space/comma, and ends at end/space/comma/'(' — '_' and other
 * punctuation are part of the token, never a boundary */
bool opt_present(const char *opts,const char *name){
    opt_record(opts, name);
    size_t nl=strlen(name); const char *p=opts;
    while((p=strstr(p,name))){
        bool lb=(p==opts||p[-1]==' '||p[-1]==',');
        char a=p[nl]; bool rb=(a==0||a==' '||a=='('||a==',');
        if(lb&&rb) return true; p+=nl;
    }
    return false;
}
bool opt_value(const char *opts,const char *name,char *buf,size_t n){
    opt_record(opts, name);
    size_t nl=strlen(name); const char *p=opts;
    while((p=strstr(p,name))){
        bool lb=(p==opts||p[-1]==' '||p[-1]==',');
        if(lb&&p[nl]=='('){ const char *q=p+nl+1; int d=1; const char *st=q;
            while(*q&&d){ if(*q=='(')d++; else if(*q==')')d--; if(d)q++; }
            snprintf(buf,n,"%.*s",(int)(q-st),st); return true; }
        p+=nl;
    }
    return false;
}

/* first option token the handler never queried, or NULL.  Tokens split
 * on spaces/commas at paren depth 0; the name is the part before '('. */
const char *cmd_opt_unknown(const Cmd *c){
    static char tok[33];
    if(g_opt_cmd != c) return NULL;
    const char *p = c->options;
    while(*p){
        while(*p==' '||*p==',') p++;
        if(!*p) break;
        const char *st = p; int d = 0;
        while(*p && (d>0 || (*p!=' ' && *p!=','))){
            if(*p=='(') d++;
            else if(*p==')') d--;
            p++;
        }
        size_t nl = 0;
        while(st+nl < p && st[nl] != '(' && nl < 32) nl++;
        snprintf(tok, sizeof tok, "%.*s", (int)nl, st);
        bool seen = false;
        for(int i = 0; i < g_opt_n && !seen; i++)
            if(!strcmp(g_opt_names[i], tok)) seen = true;
        if(!seen) return tok;
    }
    return NULL;
}

/* ---- physical stable multi-key sort ------------------------------------ */
typedef struct { Frame *f; int *keys; int nkeys; const int *desc; } SortCtx;
static SortCtx *g_sc;
static int cmp_rows(const void *pa,const void *pb){
    size_t ra=*(const size_t*)pa, rb=*(const size_t*)pb;
    for(int k=0;k<g_sc->nkeys;k++){
        Variable *v=&g_sc->f->vars[g_sc->keys[k]];
        int c;
        if(v->type==VT_NUM) c=sv_cmp(v->num[ra],v->num[rb]);
        else c=strcmp(v->str[ra],v->str[rb]);
        if(g_sc->desc&&g_sc->desc[k]) c=-c;
        if(c) return c;
    }
    return (ra>rb)-(ra<rb);   /* stable */
}
/* e(sample) is kept row by row.  When the rows of a frame are put in
 * another order, or some are deleted, whoever holds such row flags is
 * told here: new row i was row from[i] (n rows remain); from == NULL
 * means the rows were replaced altogether.  Set by commands.c. */
void (*g_frame_rows_hook)(Frame *f, const size_t *from, size_t n) = NULL;

/* Sorting puts every column into new storage of exactly N cells, and the
 * column's capacity must say so (v->cap=N below).  Until v1.6.94 it kept
 * the old, larger capacity: rows added after a sort (set obs, append,
 * input) were then written past the end of the column's memory. */
void frame_physical_sort(Frame *f,int *keys,int nkeys,const int *desc){
    size_t N=f->nobs; if(N<2){ frame_set_sort(f,keys,nkeys); return; }
    size_t *idx=malloc(N*sizeof(size_t));
    for(size_t i=0;i<N;i++)idx[i]=i;
    SortCtx sc={f,keys,nkeys,desc}; g_sc=&sc;
    qsort(idx,N,sizeof(size_t),cmp_rows);
    if(g_frame_rows_hook) g_frame_rows_hook(f,idx,N);
    for(int vi=0;vi<f->nvar;vi++){
        Variable *v=&f->vars[vi];
        if(v->type==VT_NUM){ double *t=malloc(N*sizeof(double));
            for(size_t i=0;i<N;i++)t[i]=v->num[idx[i]]; free(v->num); v->num=t; v->cap=N; }
        else { char **t=malloc(N*sizeof(char*));
            for(size_t i=0;i<N;i++)t[i]=v->str[idx[i]]; free(v->str); v->str=t; v->cap=N; }
    }
    free(idx);
    if(!desc) frame_set_sort(f,keys,nkeys); else { free(f->sortvars); f->sortvars=NULL; f->nsort=0; }
}

/* ---- sort for the length of one command, then put the rows back --------
 * egen ..., by(g) needs the groups contiguous while it works, but the
 * data must come back in the order the user left them: an egen does not
 * sort.  frame_sort_remember sorts and returns what is needed to undo
 * it; frame_sort_restore undoes it (and frees the memo). */
typedef struct SortMemo { size_t *perm; size_t n; int *sortvars; int nsort; } SortMemo;
SortMemo *frame_sort_remember(Frame *f,int *keys,int nkeys){
    SortMemo *m=calloc(1,sizeof *m);
    size_t N=f->nobs;
    m->n=N; m->nsort=f->nsort;
    if(f->nsort>0){ m->sortvars=malloc((size_t)f->nsort*sizeof(int));
                    memcpy(m->sortvars,f->sortvars,(size_t)f->nsort*sizeof(int)); }
    m->perm=malloc((N?N:1)*sizeof(size_t));
    for(size_t i=0;i<N;i++)m->perm[i]=i;
    if(N>=2){
        SortCtx sc={f,keys,nkeys,NULL}; g_sc=&sc;
        qsort(m->perm,N,sizeof(size_t),cmp_rows);
        if(g_frame_rows_hook) g_frame_rows_hook(f,m->perm,N);
        for(int vi=0;vi<f->nvar;vi++){
            Variable *v=&f->vars[vi];
            if(v->type==VT_NUM){ double *t=malloc(N*sizeof(double));
                for(size_t i=0;i<N;i++)t[i]=v->num[m->perm[i]]; free(v->num); v->num=t; v->cap=N; }
            else { char **t=malloc(N*sizeof(char*));
                for(size_t i=0;i<N;i++)t[i]=v->str[m->perm[i]]; free(v->str); v->str=t; v->cap=N; }
        }
    }
    frame_set_sort(f,keys,nkeys);
    return m;
}
void frame_sort_restore(Frame *f,SortMemo *m){
    if(!m) return;
    size_t N=m->n;
    if(N>=2 && N==f->nobs){
        if(g_frame_rows_hook){
            size_t *inv=malloc(N*sizeof(size_t));
            for(size_t i=0;i<N;i++) inv[m->perm[i]]=i;
            g_frame_rows_hook(f,inv,N);
            free(inv);
        }
        for(int vi=0;vi<f->nvar;vi++){
            Variable *v=&f->vars[vi];
            if(v->type==VT_NUM){ double *t=malloc(N*sizeof(double));
                for(size_t i=0;i<N;i++)t[m->perm[i]]=v->num[i]; free(v->num); v->num=t; v->cap=N; }
            else { char **t=malloc(N*sizeof(char*));
                for(size_t i=0;i<N;i++)t[m->perm[i]]=v->str[i]; free(v->str); v->str=t; v->cap=N; }
        }
    }
    if(m->nsort>0) frame_set_sort(f,m->sortvars,m->nsort);
    else { free(f->sortvars); f->sortvars=NULL; f->nsort=0; }
    free(m->perm); free(m->sortvars); free(m);
}

/* ---- contiguous by-groups (requires sorted by byvars) ------------------- */
int by_groups(Frame *f,int *bv,int nby,size_t **los,size_t **his){
    size_t N=f->nobs;
    size_t *lo=malloc((N+1)*sizeof(size_t)),*hi=malloc((N+1)*sizeof(size_t));
    int g=0; if(N==0){*los=lo;*his=hi;return 0;}
    size_t start=0;
    for(size_t i=1;i<=N;i++){
        int brk=(i==N);
        if(!brk) for(int k=0;k<nby;k++){
            Variable *v=&f->vars[bv[k]];
            if(v->type==VT_NUM){ if(sv_cmp(v->num[i],v->num[i-1])) {brk=1;break;} }
            else if(strcmp(v->str[i],v->str[i-1])){ brk=1; break; }
        }
        if(brk){ lo[g]=start; hi[g]=i-1; g++; start=i; }
    }
    *los=lo;*his=hi;return g;
}

/* dispatch lives in commands.c */
extern int run_command(Cmd *c);
int cmd_dispatch(Cmd *c){ return run_command(c); }
