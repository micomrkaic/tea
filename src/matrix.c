/* matrix.c -- tea's matrices: read-only copies of stored results.
 *
 * What there is (v1.6.92):
 *   matrix [define] NAME = e(b) | e(V) | r(name) | e(name) | OTHER
 *   matrix [define] NAME = (1, 2 \ 3, 4)        numbers, rows after \
 *   matrix list NAME | e(b) | r(name) ...
 *   matrix dir
 *   matrix drop NAME [NAME ...] | _all
 *   NAME[i,j], rowsof(NAME), colsof(NAME)       in an expression
 *
 * What there is not: a matrix language.  No products, inverses, row or
 * column names set by hand, no subscripts that are expressions.  The
 * purpose is to read what a command stored, under Stata's own names,
 * so that a do-file written for Stata that does
 *     matrix b = e(b)
 *     display b[1,2]
 * runs, and so that results Stata keeps in matrices can be compared.
 *
 * e(b) and e(V) are made from the last estimation when they are asked
 * for.  The other stored matrices are set by the commands themselves
 * (tea_mat_set) and go when a new set of r() or e() results begins,
 * as the scalars do (mac_set in interp.c). */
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
/* an error message, with the do-file line in front when one is running */
static void tea_err(const char *fmt, ...){
    va_list ap; va_start(ap, fmt);
    if(g_current_line) fprintf(stderr, "line %d: ", g_current_line);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
#ifndef TEA_DECAF
#include "estimates.h"
#endif

static TeaMat *g_mats = NULL;

static void mat_free(TeaMat *m){ free(m->v); free(m->rn); free(m->cn); free(m); }

TeaMat *tea_mat_get(const char *name){
    for(TeaMat *m=g_mats;m;m=m->next) if(!strcmp(m->name,name)) return m;
    return NULL;
}
void tea_mat_drop(const char *name){
    for(TeaMat **pp=&g_mats;*pp;pp=&(*pp)->next) if(!strcmp((*pp)->name,name)){
        TeaMat *m=*pp; *pp=m->next; mat_free(m); return; }
}
void tea_mat_drop_family(char fam){
    TeaMat **pp=&g_mats;
    while(*pp){
        if((*pp)->name[0]==fam && (*pp)->name[1]=='('){ TeaMat *m=*pp; *pp=m->next; mat_free(m); }
        else pp=&(*pp)->next;
    }
}
void tea_mat_drop_all(void){ while(g_mats){ TeaMat *m=g_mats; g_mats=m->next; mat_free(m); } }

void tea_mat_set(const char *name, int r, int c, const double *v,
                 const char (*rn)[33], const char (*cn)[33]){
    TeaMat *m=calloc(1,sizeof *m);
    snprintf(m->name,sizeof m->name,"%s",name);
    m->r=r; m->c=c;
    m->v=malloc((size_t)(r*c>0?r*c:1)*sizeof(double));
    if(v) memcpy(m->v,v,(size_t)r*c*sizeof(double));
    if(rn){ m->rn=calloc((size_t)(r>0?r:1),33); memcpy(m->rn,rn,(size_t)r*33); }
    if(cn){ m->cn=calloc((size_t)(c>0?c:1),33); memcpy(m->cn,cn,(size_t)c*33); }
    tea_mat_drop(name);
    m->next=g_mats; g_mats=m;
}

/* The matrix a source names: a stored one, or e(b) / e(V) made from the
 * last estimation.  *made is set when the caller must free it. */
static TeaMat *mat_source(Cmd *c, const char *src, int *made){
    *made=0;
    TeaMat *m=tea_mat_get(src);
    if(m) return m;
#ifndef TEA_DECAF
    if(!strcmp(src,"e(b)") || !strcmp(src,"e(V)")){
        struct Estimates *E=c->ws->last_est;
        if(!E || E->K<1 || !E->b) return NULL;
        int K=E->K;
        TeaMat *t=calloc(1,sizeof *t);
        snprintf(t->name,sizeof t->name,"%s",src);
        t->cn=calloc((size_t)K,33);
        for(int k=0;k<K;k++) snprintf(t->cn[k],33,"%s",E->xnames[k]);
        if(src[2]=='b'){
            t->r=1; t->c=K; t->v=malloc((size_t)K*sizeof(double));
            memcpy(t->v,E->b,(size_t)K*sizeof(double));
            t->rn=calloc(1,33); snprintf(t->rn[0],33,"y1");
        } else {
            t->r=K; t->c=K; t->v=malloc((size_t)K*K*sizeof(double));
            if(E->V) memcpy(t->v,E->V,(size_t)K*K*sizeof(double));
            else for(int k=0;k<K*K;k++) t->v[k]=NAN;
            t->rn=calloc((size_t)K,33); memcpy(t->rn,t->cn,(size_t)K*33);
        }
        *made=1; return t;
    }
#else
    (void)c;
#endif
    return NULL;
}

static void mat_print(const TeaMat *m, const char *title){
    printf("\n%s[%d,%d]\n", title, m->r, m->c);
    int w=12;
    for(int j0=0;j0<m->c;j0+=5){
        int j1=j0+5<m->c?j0+5:m->c;
        printf("%12s","");
        for(int j=j0;j<j1;j++){
            char nm[33]; if(m->cn) snprintf(nm,sizeof nm,"%.11s",m->cn[j]); else snprintf(nm,sizeof nm,"c%d",j+1);
            printf(" %*s",w,nm);
        }
        printf("\n");
        for(int i=0;i<m->r;i++){
            char nm[33]; if(m->rn) snprintf(nm,sizeof nm,"%.12s",m->rn[i]); else snprintf(nm,sizeof nm,"r%d",i+1);
            printf("%12s",nm);
            for(int j=j0;j<j1;j++){
                double x=m->v[(size_t)i*m->c+j];
                if(isnan(x) || sv_is_miss(x)) printf(" %*s",w,".");
                else printf(" %*.*g",w,7,x);
            }
            printf("\n");
        }
        if(j1<m->c) printf("\n");
    }
}

static int is_name(const char *s){
    if(!(isalpha((unsigned char)*s)||*s=='_')) return 0;
    for(;*s;s++) if(!(isalnum((unsigned char)*s)||*s=='_')) return 0;
    return 1;
}

/* the first stored matrix; follow ->next for the others */
TeaMat *tea_mat_first(void){ return g_mats; }

int do_matrix(Cmd *c);
int do_matrix(Cmd *c){
    const char *s=c->args; while(*s==' ')s++;
    char w[64]="";
    sscanf(s,"%63s",w);
    if(!strcmp(w,"list") || !strcmp(w,"l") || !strcmp(w,"li")){
        s+=strlen(w); while(*s==' ')s++;
        char nm[64]=""; sscanf(s,"%63[^, ]",nm);
        if(!nm[0]){ tea_err("matrix list: name the matrix\n"); return 198; }
        int made; TeaMat *m=mat_source(c,nm,&made);
        if(!m){ tea_err("matrix %s not found\n", nm); return 111; }
        mat_print(m,nm);
        if(made) mat_free(m);
        return 0;
    }
    if(!strcmp(w,"dir")){
        for(TeaMat *m=g_mats;m;m=m->next) printf("  %16s[%d,%d]\n",m->name,m->r,m->c);
        return 0;
    }
    if(!strcmp(w,"drop")){
        s+=4; char nm[64]; int n;
        int any=0;
        while(sscanf(s," %63s%n",nm,&n)==1){
            s+=n; any=1;
            if(!strcmp(nm,"_all")){
                TeaMat **pp=&g_mats;         /* the user's; stored results stay */
                while(*pp){ if((*pp)->name[1]!='('){ TeaMat *m=*pp; *pp=m->next; mat_free(m); } else pp=&(*pp)->next; }
                continue;
            }
            if(!tea_mat_get(nm)){ tea_err("matrix %s not found\n", nm); return 111; }
            tea_mat_drop(nm);
        }
        if(!any){ tea_err("matrix drop: name the matrix, or _all\n"); return 198; }
        return 0;
    }
    if(!strcmp(w,"define") || !strcmp(w,"def")){ s+=strlen(w); while(*s==' ')s++; }
    /* NAME = source */
    const char *eq=strchr(s,'=');
    if(!eq){
        tea_err("matrix: tea has  matrix NAME = e(b)|e(V)|r(name)|e(name)|OTHER|(1,2\\3,4),\n"
                "        matrix list, matrix dir and matrix drop\n");
        return 198;
    }
    char name[64]; snprintf(name,sizeof name,"%.*s",(int)(eq-s)<63?(int)(eq-s):63,s);
    { size_t L=strlen(name); while(L && name[L-1]==' ') name[--L]=0; }
    if(!is_name(name) || strlen(name)>32){ tea_err("matrix: %s is not a name\n", name); return 198; }
    const char *src=eq+1; while(*src==' ')src++;
    char srcb[4096]; snprintf(srcb,sizeof srcb,"%s",src);
    { size_t L=strlen(srcb); while(L && (srcb[L-1]==' '||srcb[L-1]=='\n')) srcb[--L]=0; }
    if(srcb[0]=='('){
        /* a literal: numbers, columns after commas, rows after backslashes */
        size_t L=strlen(srcb);
        if(L<2 || srcb[L-1]!=')'){ tea_err("matrix: a literal is written (1, 2 \\ 3, 4)\n"); return 198; }
        srcb[L-1]=0;
        double *v=NULL; int n=0, cap=0, rows=1, cols=-1, cur=0;
        char *p=srcb+1;
        for(;;){
            while(*p==' ')p++;
            char *e; double x;
            if(*p=='.' && !isdigit((unsigned char)p[1])){ x=SV_MISS; e=p+1; }
            else x=strtod(p,&e);
            if(e==p){ tea_err("matrix: a literal holds numbers: (1, 2 \\ 3, 4)\n"
                              "        (tea's matrices are copies of stored results; it has no matrix expressions)\n");
                      free(v); return 198; }
            if(n==cap){ cap=cap?cap*2:16; v=realloc(v,(size_t)cap*sizeof(double)); }
            v[n++]=x; cur++;
            p=e; while(*p==' ')p++;
            if(*p==','){ p++; continue; }
            if(*p=='\\'){ if(cols<0) cols=cur; else if(cur!=cols){ tea_err("matrix: the rows of the literal differ in length\n"); free(v); return 503; }
                          cur=0; rows++; p++; continue; }
            if(!*p){ if(cols<0) cols=cur; else if(cur!=cols){ tea_err("matrix: the rows of the literal differ in length\n"); free(v); return 503; }
                     break; }
            tea_err("matrix: a literal holds numbers: (1, 2 \\ 3, 4)\n"); free(v); return 198;
        }
        tea_mat_set(name,rows,cols,v,NULL,NULL);
        free(v);
        return 0;
    }
    /* a matrix times or divided by a number (v1.6.97): M * 2, 2 * M,
     * M / 4.  That much arithmetic and no more: a do-file that rescales
     * what a command stored (matrix C = e(count) / 4) runs. */
    {
        int d=0; char *op=NULL;
        for(char *q=srcb; *q; q++){
            if(*q=='(') d++; else if(*q==')') d--;
            else if(d==0 && (*q=='*' || *q=='/')) op=q;          /* the last one */
        }
        if(op && op>srcb && op[1]){
            char L[512], R[512]; snprintf(L,sizeof L,"%.*s",(int)(op-srcb),srcb); snprintf(R,sizeof R,"%s",op+1);
            for(char *t=L+strlen(L); t>L && t[-1]==' '; ) *--t=0;
            const char *Rs=R; while(*Rs==' ') Rs++;
            int mk=0; TeaMat *mm=mat_source(c,L,&mk); const char *num=Rs; int right_scalar=1;
            if(!mm && *op=='*'){ mm=mat_source(c,Rs,&mk); num=L; right_scalar=0; }
            if(mm){
                const char *pe=NULL; Node *nd=expr_parse(num,c->f,&pe);
                if(!nd){ tea_err("matrix: %s: %s\n        (tea multiplies or divides a matrix by a number; it has no other matrix arithmetic)\n", num, pe?pe:"not a number"); if(mk) mat_free(mm); return 198; }
                EvalCtx ec={0}; ec.f=c->f; EVal ev=expr_eval(nd,&ec);
                double k = ev.is_str ? SV_MISS : ev.num;
                eval_free(&ev); node_free(nd); tsidx_free(ec.tsidx); accs_free(&ec.accs);
                (void)right_scalar;
                size_t nn=(size_t)mm->r*mm->c; double *v=malloc((nn?nn:1)*sizeof(double));
                for(size_t i=0;i<nn;i++){
                    double x=mm->v[i];
                    if(sv_is_miss(x) || isnan(x) || sv_is_miss(k) || isnan(k)) v[i]=SV_MISS;
                    else if(*op=='/') v[i] = k==0 ? SV_MISS : x/k;
                    else v[i]=x*k;
                }
                tea_mat_set(name,mm->r,mm->c,v,(const char(*)[33])mm->rn,(const char(*)[33])mm->cn);
                free(v); if(mk) mat_free(mm);
                return 0;
            }
        }
    }
    int made; TeaMat *m=mat_source(c,srcb,&made);
    if(!m){
        if(is_name(srcb) || strchr(srcb,'(')==srcb+1){
            tea_err("matrix %s not found\n", srcb);
            return 111;
        }
        /* r(name) or e(name) that is no stored matrix has been replaced
         * by its value by now: a number, or . when there is none */
        { char *e; (void)strtod(srcb,&e);
          if(!strcmp(srcb,".") || (e!=srcb && !*e)){
              tea_err("matrix: no stored matrix of that name (the command line now reads  %s = %s)\n", name, srcb);
              return 111; } }
        tea_err("matrix: %s is not something tea can make.  It has\n"
                "            matrix NAME = e(b) | e(V) | r(name) | e(name) | another matrix | (1,2\\3,4)\n"
                "            matrix NAME = M * number | number * M | M / number\n"
                "        and no other matrix expressions\n", srcb);
        return 198;
    }
    tea_mat_set(name,m->r,m->c,m->v,(const char(*)[33])m->rn,(const char(*)[33])m->cn);
    if(made) mat_free(m);
    return 0;
}
