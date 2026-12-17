#define _GNU_SOURCE
/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * regress, predict, test, lincom.
 *
 * Design:
 *   - All estimators populate the same Estimates struct on the workspace
 *     so postestimation (test/predict/lincom) is uniform.
 *   - build_design() factors out y/X/weight/listwise-deletion construction
 *     so xtreg (which after within-transformation does an OLS on the same
 *     shape of inputs) can reuse it later.
 *   - OLS solve uses LAPACKE_dgels (QR-based least squares).  Rank
 *     deficiency is detected by the singularity of the resulting R; we
 *     fall back to dgelsd (SVD with column-pivoting equivalent) to drop
 *     collinear columns and mark them omitted, Stata-style.
 *   - Robust SE: HC1 sandwich (X'X)^-1 X' diag(e^2) X (X'X)^-1 with
 *     n/(n-k) finite-sample adjustment.
 *   - Cluster SE: CR1 sandwich with (G/(G-1))*((n-1)/(n-k)) adjustment.
 *
 * The variance is stored as the full K×K matrix V; omitted-row/column
 * entries are zero, leaving SE(b)=0 (Stata prints those as "(omitted)").
 */
#include "dataset.h"
#include "value.h"
#include "expr.h"
#include "cmd.h"
#include "tsop.h"
#include "factor.h"
#include "interp.h"
#include "estimates.h"
#include "linalg.h"
#include "vce.h"
#include "stats.h"
#include "mle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include <ctype.h>
#include <fnmatch.h>

/* ---- build the design matrix ------------------------------------------- */
typedef struct {
    double *y;          /* N */
    double *X;          /* N*K column-major (LAPACK convention) */
    double *w;          /* N or NULL.  For aweight, already renormalized
                         * so sum(w)==N (Stata convention).  Otherwise raw. */
    long    N, K;
    int     wtype;      /* 0 none, 1 fw, 2 aw, 3 pw, 4 iw */
    char  (*xnames)[33];
    int     has_cons;
    size_t  nobs_full;
    char   *used;       /* nobs_full bytes: 1 if row was kept */
} Design;

static void design_free(Design *d){
    if(!d) return;
    free(d->y); free(d->X); free(d->w); free(d->xnames); free(d->used);
}

/* Save `_b[name]` and `_se[name]` macros for every coefficient in the
 * supplied estimates.  Stata exposes these alongside the e() macros so
 * users can write things like `gen yhat = _b[_cons] + _b[x]*x` or
 * `display _b[x] / _se[x]`.
 *
 * Macro names follow Stata exactly: `_b[varname]` and `_se[varname]`,
 * including the brackets in the name.  The macro_expand machinery
 * recognises this pattern out of double-quoted strings.  Omitted
 * coefficients are stored too (with the value 0 / SE 0). */
void store_coef_macros(Estimates *e, MacroKV **tbl)
{
    char key[80], val[32];
    for(int j = 0; j < e->K; j++){
        snprintf(key, sizeof key, "_b[%s]", e->xnames[j]);
        if(e->omitted[j]) snprintf(val, sizeof val, "0");
        else              snprintf(val, sizeof val, "%.17g", e->b[j]);
        mac_set(tbl, key, val);

        snprintf(key, sizeof key, "_se[%s]", e->xnames[j]);
        if(e->omitted[j]) snprintf(val, sizeof val, "0");
        else {
            double v = e->V[(size_t)j*e->K + j];
            double se = v > 0 ? sqrt(v) : 0;
            snprintf(val, sizeof val, "%.17g", se);
        }
        mac_set(tbl, key, val);
    }
    /* the base levels of this command's factor variables: _b[1.firm]
     * and _b[1b.firm] are 0 when firm 1 is the base */
    factor_bases_commit();
    for(int i = 0; i < factor_bases_count(); i++){
        const char *nm = factor_base_name(i);
        if(est_idx_of(e, nm) >= 0) continue;
        snprintf(key, sizeof key, "_b[%s]", nm);  mac_set(tbl, key, "0");
        snprintf(key, sizeof key, "_se[%s]", nm); mac_set(tbl, key, "0");
    }
}

/* build_design: depvar + regressors (already resolved to variable indices
 * by the caller — typically via tsop_expand_varlist for TS-op support),
 * with if/in/weight; performs Stata-style listwise deletion (any missing
 * in y or any X drops the row).  For aweight and pweight, weights are
 * renormalized so sum(w)==N (Stata convention). */
/* build_design_req: build_design, plus `req` — variables that are not
 * columns of X but must be observed for a row to enter the sample
 * (instruments, for one).  A row missing any of them is dropped along
 * with the rows missing y or an x. */
static int build_design_req(Frame *f,
                        int yi, const int *xi, int nx,
                        const int *req, int nreq,
                        const char *ifexp, long in_lo, long in_hi,
                        const char *wexp, int wtype,
                        bool add_cons, Design *out, const char **err)
{
    *err = NULL;

    for(int j=0;j<nreq;j++){
        if(f->vars[req[j]].type != VT_NUM){
            static char buf[128]; snprintf(buf, sizeof buf,
                "%s is a string variable (a numeric variable is required)",
                f->vars[req[j]].name);
            *err = buf; return 1;
        }
    }

    if(f->vars[yi].type != VT_NUM){
        static char buf[128]; snprintf(buf, sizeof buf,
            "%s is a string variable (regress requires numeric)",
            f->vars[yi].name);
        *err = buf; return 1;
    }
    for(int j=0;j<nx;j++){
        if(f->vars[xi[j]].type != VT_NUM){
            static char buf[128]; snprintf(buf, sizeof buf,
                "%s is a string variable (use encode to make it numeric, then i.%s)",
                f->vars[xi[j]].name, f->vars[xi[j]].name);
            *err = buf; return 1;
        }
    }

    const char *perr;
    Node *ifn=NULL, *wn=NULL;
    if(ifexp && ifexp[0]){ ifn=expr_parse(ifexp, f, &perr);
        if(!ifn){ *err=perr; return 1; } }
    if(wexp && wexp[0]){ wn=expr_parse(wexp, f, &perr);
        if(!wn){ *err=perr; node_free(ifn); return 1; } }

    int K = nx + (add_cons?1:0);

    /* first pass: figure out N (listwise deletion on y and any X) */
    size_t Nfull = f->nobs;
    char *used = calloc(Nfull, 1);
    long N = 0;
    EvalCtx ec={0}; ec.f=f;
    for(size_t i=0;i<Nfull;i++){
        if(in_lo>0 && (long)i+1 < in_lo) continue;
        if(in_hi>0 && (long)i+1 > in_hi) continue;
        if(ifn){ ec.i=i; ec.n=(long)i+1; ec.N=(long)Nfull; if(!expr_eval_bool(ifn,&ec)) continue; }
        double yy = f->vars[yi].num[i];
        if(sv_is_miss(yy)) continue;
        bool any_miss = false;
        for(int j=0;j<nx;j++){
            if(sv_is_miss(f->vars[xi[j]].num[i])){ any_miss=true; break; }
        }
        for(int j=0;j<nreq && !any_miss;j++)
            if(sv_is_miss(f->vars[req[j]].num[i])) any_miss=true;
        if(any_miss) continue;
        if(wn){ ec.i=i; EVal wv=expr_eval(wn,&ec); double w=wv.is_str?SV_MISS:wv.num; eval_free(&wv);
            if(sv_is_miss(w)) continue;
            if(w == 0.0) continue;
            if(w < 0.0){ *err="weight may not be negative";
                node_free(ifn); node_free(wn); free(used);
                tsidx_free(ec.tsidx); accs_free(&ec.accs); return 1; } }
        used[i]=1; N++;
    }
    if(N <= K){ *err="too few observations after listwise deletion";
        node_free(ifn); node_free(wn); free(used);
        tsidx_free(ec.tsidx); accs_free(&ec.accs); return 1; }

    /* allocate */
    double *y  = malloc(N * sizeof(double));
    double *X  = malloc(N * K * sizeof(double));   /* column-major */
    double *w  = wn? malloc(N*sizeof(double)) : NULL;
    char  (*xnames)[33] = malloc(K * sizeof(*xnames));

    for(int j=0;j<nx;j++) snprintf(xnames[j], 33, "%s", f->vars[xi[j]].name);
    if(add_cons) snprintf(xnames[K-1], 33, "_cons");

    /* second pass: fill arrays */
    long row=0;
    for(size_t i=0;i<Nfull;i++){
        if(!used[i]) continue;
        y[row] = f->vars[yi].num[i];
        for(int j=0;j<nx;j++) X[(size_t)j*N + row] = f->vars[xi[j]].num[i];
        if(add_cons) X[(size_t)(K-1)*N + row] = 1.0;
        if(w){ ec.i=i; EVal wv=expr_eval(wn,&ec); w[row]=wv.is_str?1.0:wv.num; eval_free(&wv); }
        row++;
    }

    /* For aweight and pweight, renormalize weights so they sum to N
     * (Stata convention).  Without this, the variance-of-residuals formula
     * needs ad-hoc rescaling; with renormalization, the standard
     * sum(weighted_resid²)/(N-K) formula gives the right answer. */
    if(w && (wtype == 2 || wtype == 3)){
        double sw = 0.0;
        for(long i=0;i<N;i++) sw += w[i];
        if(sw > 0){
            double scale = (double)N / sw;
            for(long i=0;i<N;i++) w[i] *= scale;
        }
    }

    out->y=y; out->X=X; out->w=w; out->N=N; out->K=K;
    out->wtype = wn ? wtype : 0;
    out->xnames=xnames; out->has_cons=add_cons;
    out->nobs_full=Nfull; out->used=used;

    node_free(ifn); node_free(wn);
    tsidx_free(ec.tsidx); accs_free(&ec.accs);
    return 0;
}

static int build_design(Frame *f,
                        int yi, const int *xi, int nx,
                        const char *ifexp, long in_lo, long in_hi,
                        const char *wexp, int wtype,
                        bool add_cons, Design *out, const char **err)
{
    return build_design_req(f, yi, xi, nx, NULL, 0, ifexp, in_lo, in_hi,
                            wexp, wtype, add_cons, out, err);
}

/* ---- helpers ----------------------------------------------------------- */
/* matrix product C = A' B  with A:m×p, B:m×q  -> C:p×q  (column-major) */
static void at_b(const double *A, long m, long p,
                 const double *B, long q, double *C){
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans,
                p, q, m, 1.0, A, m, B, m, 0.0, C, p);
}
static void mat_inv_sym(double *A, int n){
    /* Cholesky inverse for symmetric positive definite n×n column-major. */
    LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', n, A, n);
    LAPACKE_dpotri(LAPACK_COL_MAJOR, 'U', n, A, n);
    /* symmetrize */
    for(int i=0;i<n;i++) for(int j=i+1;j<n;j++) A[(size_t)i*n+j] = A[(size_t)j*n+i];
}

/* ---- OLS solve with collinearity dropping ------------------------------ */
/* Returns: K-vector beta in b (zeros at omitted indices), N-vector resid,
 * K-flag array omitted[], and effective rank r in *rank.  Uses dgelsd. */
static int ols_solve_drop_p(double *X, double *y, long N, long K,
                          double *b, double *resid, int *omitted, int *rank, int prio, int by_y);
static int ols_solve_drop_pw(double *X, double *y, long N, long K,
                          double *b, double *resid, int *omitted, int *rank, int prio, int by_y,
                          const double *Xraw, const double *w);
/* The last column is the constant in every design built here that has
 * one; ols_solve_drop takes it to be, ols_solve_drop_p is told. */
static int ols_solve_drop(double *X, double *y, long N, long K,
                          double *b, double *resid, int *omitted, int *rank){
    int prio = -1;
    if(K > 0 && N > 0){
        const double *last = X + (size_t)(K-1)*N; int cst = last[0] != 0;
        for(long i=1;i<N && cst;i++) if(last[i] != last[0]) cst = 0;
        if(cst) prio = (int)K-1;
    }
    return ols_solve_drop_p(X, y, N, K, b, resid, omitted, rank, prio, 0);
}
int tea_ols(double *X, double *y, long N, long K, double *b, double *resid, int *omitted, int *rank)
{
    return ols_solve_drop(X, y, N, K, b, resid, omitted, rank);
}
/* by_y (the name is from v1.6.71, when the rule looked at y; it does
 * not): which of several collinear columns goes is decided the way
 * regress decides it, largest first (tea_collinear_omit, mode 1);
 * otherwise the later one in the list. */
static int ols_solve_drop_p(double *X, double *y, long N, long K,
                          double *b, double *resid, int *omitted, int *rank, int prio, int by_y){
    return ols_solve_drop_pw(X, y, N, K, b, resid, omitted, rank, prio, by_y, NULL, NULL);
}
/* Xraw, w: with weights X and y come multiplied by sqrt(w); regress
 * chooses the omitted variable from the design as it stands and the
 * weights (NULL, NULL without weights). */
static int ols_solve_drop_pw(double *X, double *y, long N, long K,
                          double *b, double *resid, int *omitted, int *rank, int prio, int by_y,
                          const double *Xraw, const double *w){
    /* dgelsd solves min ||y-Xb||^2 returning the min-norm solution and rank.
     * We use it to detect rank deficiency, then re-solve dropping collinear
     * columns to match Stata's "omitted" reporting. */
    long lN=N, lK=K, nrhs=1;
    double *Xc = malloc((size_t)N*K*sizeof(double));
    double *yc = malloc((size_t)(N>K?N:K)*sizeof(double));
    memcpy(Xc, X, (size_t)N*K*sizeof(double));
    memcpy(yc, y, (size_t)N*sizeof(double));
    double rcond = 1e-12; int eff_rank=0;
    double *S = malloc(K*sizeof(double));
    int info = LAPACKE_dgelsd(LAPACK_COL_MAJOR, lN, lK, nrhs, Xc, lN, yc, lN>lK?lN:lK,
                              S, rcond, &eff_rank);
    free(Xc); free(yc); free(S);
    *rank = eff_rank;
    for(int j=0;j<K;j++) omitted[j]=0;
    if(info != 0) return info;

    /* If full rank: redo a clean QR solve for stability and exact residuals. */
    if(eff_rank == K){
        double *Xq = malloc((size_t)N*K*sizeof(double));
        double *yq = malloc((size_t)N*sizeof(double));
        memcpy(Xq, X, (size_t)N*K*sizeof(double));
        memcpy(yq, y, (size_t)N*sizeof(double));
        int info2 = LAPACKE_dgels(LAPACK_COL_MAJOR, 'N', N, K, 1, Xq, N, yq, N);
        if(info2){ free(Xq); free(yq); return info2; }
        for(int j=0;j<K;j++) b[j] = yq[j];
        /* residuals = y - X*b */
        for(long i=0;i<N;i++) resid[i] = y[i];
        cblas_dgemv(CblasColMajor, CblasNoTrans, N, K, -1.0, X, N, b, 1, 1.0, resid, 1);
        free(Xq); free(yq);
        return 0;
    }

    /* Rank deficient: tea_collinear_omit says which collinear columns
     * go.  Then re-solve on the rest. */
    {
        int n_om = (by_y && Xraw && w)
            ? tea_collinear_omit_w(Xraw, w, N, (int)K, prio, (int)K - eff_rank, omitted)
            : tea_collinear_omit(X, N, (int)K, prio, (int)K - eff_rank, by_y ? 1 : 0, omitted);
        eff_rank = (int)K - n_om;
        *rank = eff_rank;
    }

    /* Build reduced design and solve via dgels. */
    int Kr = eff_rank;
    double *Xr = calloc((size_t)N*Kr, sizeof(double));
    int col=0;
    for(int j=0;j<K;j++) if(!omitted[j]){
        memcpy(Xr + (size_t)col*N, X + (size_t)j*N, N*sizeof(double));
        col++;
    }
    double *yr = malloc(N*sizeof(double));
    memcpy(yr, y, N*sizeof(double));
    int info3 = LAPACKE_dgels(LAPACK_COL_MAJOR, 'N', N, Kr, 1, Xr, N, yr, N);
    if(info3){ free(Xr); free(yr); return info3; }
    int rj=0;
    for(int j=0;j<K;j++){ b[j] = omitted[j] ? 0.0 : yr[rj++]; }
    free(Xr); free(yr);
    /* residuals from full X * b (zeros at omitted slots make this equivalent) */
    for(long i=0;i<N;i++) resid[i] = y[i];
    cblas_dgemv(CblasColMajor, CblasNoTrans, N, K, -1.0, X, N, b, 1, 1.0, resid, 1);
    return 0;
}

/* ---- variance computations -------------------------------------------- */
/* Compute (X'X)^-1 for the *non-omitted* coefficients and expand back to
 * a K×K matrix with zeros at omitted rows/cols. */
static double *compute_XtXinv(const double *X, long N, int K, const int *omitted){
    int Kr=0; for(int j=0;j<K;j++) if(!omitted[j]) Kr++;
    /* calloc not malloc — silences GCC's "may be uninitialized" false positive
     * (the conditional copy below fully fills Xr, but the analyzer can't tell). */
    double *Xr = calloc((size_t)N*(Kr>0?Kr:1), sizeof(double));
    int col=0;
    for(int j=0;j<K;j++) if(!omitted[j]){
        memcpy(Xr + (size_t)col*N, X + (size_t)j*N, N*sizeof(double));
        col++;
    }
    double *XtX = calloc((size_t)Kr*Kr, sizeof(double));
    at_b(Xr, N, Kr, Xr, Kr, XtX);
    mat_inv_sym(XtX, Kr);
    double *V = calloc((size_t)K*K, sizeof(double));
    int rj=0; int *map = malloc(K*sizeof(int));
    for(int j=0;j<K;j++) map[j] = omitted[j] ? -1 : rj++;
    for(int i=0;i<K;i++) for(int j=0;j<K;j++){
        int ii=map[i], jj=map[j];
        if(ii<0 || jj<0) continue;
        V[(size_t)i*K + j] = XtX[(size_t)ii*Kr + jj];
    }
    free(Xr); free(XtX); free(map);
    return V;
}

static double *robust_V(const double *X, long N, int K, const int *omitted,
                        const double *resid){
    /* HC1 via the shared module (DESIGN_VCE.md): scores s_i = e_i x_i,
     * bread (X'X)^-1, adjustment N/(N-Kr). */
    int Kr=0; for(int j=0;j<K;j++) if(!omitted[j]) Kr++;
    double *Xr = calloc((size_t)N*Kr, sizeof(double));
    int col=0;
    for(int j=0;j<K;j++) if(!omitted[j]){
        memcpy(Xr + (size_t)col*N, X + (size_t)j*N, N*sizeof(double));
        col++;
    }
    double *S = calloc((size_t)N*Kr, sizeof(double));
    for(int j=0;j<Kr;j++) for(long i=0;i<N;i++)
        S[(size_t)j*N+i] = resid[i] * Xr[(size_t)j*N+i];
    double *XtX = calloc((size_t)Kr*Kr, sizeof(double));
    at_b(Xr, N, Kr, Xr, Kr, XtX);
    mat_inv_sym(XtX, Kr);
    double *sand = vce_sandwich(XtX, S, N, Kr, NULL, 0,
                                vce_adj_ls_robust(N, Kr));
    free(S); free(Xr); free(XtX);
    /* expand to K\u00d7K */
    double *V = calloc((size_t)K*K, sizeof(double));
    int rj=0; int *map = malloc(K*sizeof(int));
    for(int j=0;j<K;j++) map[j] = omitted[j] ? -1 : rj++;
    for(int i=0;i<K;i++) for(int j=0;j<K;j++){
        int ii=map[i], jj=map[j]; if(ii<0||jj<0) continue;
        V[(size_t)i*K+j] = sand[(size_t)ii*Kr+jj];
    }
    free(sand); free(map);
    return V;
}

static double *cluster_V(const double *X, long N, int K, const int *omitted,
                         const double *resid, const long *cid, long G){
    /* CR1 via the shared module: same scores, clustered meat,
     * adjustment (G/(G-1))((N-1)/(N-Kr)). */
    int Kr=0; for(int j=0;j<K;j++) if(!omitted[j]) Kr++;
    double *Xr = calloc((size_t)N*Kr, sizeof(double));
    int col=0;
    for(int j=0;j<K;j++) if(!omitted[j]){
        memcpy(Xr + (size_t)col*N, X + (size_t)j*N, N*sizeof(double));
        col++;
    }
    double *S = calloc((size_t)N*Kr, sizeof(double));
    for(int j=0;j<Kr;j++) for(long i=0;i<N;i++)
        S[(size_t)j*N+i] = resid[i] * Xr[(size_t)j*N+i];
    double *XtX = calloc((size_t)Kr*Kr, sizeof(double));
    at_b(Xr, N, Kr, Xr, Kr, XtX);
    mat_inv_sym(XtX, Kr);
    double *sand = vce_sandwich(XtX, S, N, Kr, cid, G,
                                vce_adj_ls_cluster(N, Kr, G));
    free(S); free(Xr); free(XtX);
    double *V = calloc((size_t)K*K, sizeof(double));
    int rj=0; int *map = malloc(K*sizeof(int));
    for(int j=0;j<K;j++) map[j] = omitted[j] ? -1 : rj++;
    for(int i=0;i<K;i++) for(int j=0;j<K;j++){
        int ii=map[i], jj=map[j]; if(ii<0||jj<0) continue;
        V[(size_t)i*K+j] = sand[(size_t)ii*Kr+jj];
    }
    free(sand); free(map);
    return V;
}

/* ---- table printer ----------------------------------------------------- */
static void print_regress_table(const Estimates *e){
    /* header summary */
    printf("\n");
    if(e->se_kind!=SE_CLASSICAL) printf("Linear regression                                   Observations    =  %9ld\n", e->N);
    else printf("      Source |       SS           df       MS      %-15s =  %9ld\n","Observations ",e->N);
    if(e->se_kind==SE_CLASSICAL){
        char flbl[24]; snprintf(flbl,sizeof flbl,"F(%d, %d)",e->df_m,e->df_r);
        printf("-------------+----------------------------------   %-15s =  %9.2f\n",flbl,e->F);
        printf("       Model | %11s %10d %11s  %-15s =  %9.4f\n", gfit(e->mss,10), e->df_m, gfit(e->df_m?e->mss/e->df_m:0.0,10), "p-value (F)", e->F_p);
        printf("    Residual | %11s %10d %11s  %-15s =  %9.4f\n", gfit(e->rss,10), e->df_r, gfit(e->sigma2,10), "R-squared", e->r2);
        printf("-------------+----------------------------------   %-15s =  %9.4f\n","Adjusted R-sq",e->r2_a);
        {
            long dft = e->has_cons ? e->N-1 : e->N;   /* Stata: N w/o constant */
            printf("       Total | %11s %10ld %11s  %-15s =  %9.4g\n\n",
                   gfit(e->tss,10), dft, gfit(e->tss/(dft>0?dft:1),10), "Root MSE", e->rmse);
        }
    } else {
        { char flbl[24]; snprintf(flbl,sizeof flbl,"F(%d, %d)",e->df_m,e->df_r);
          printf("                                                    %-15s =  %9.2f\n",flbl,e->F); }
        printf("                                                    %-15s =  %9.4f\n","p-value (F)",e->F_p);
        printf("                                                    %-15s =  %9.4f\n","R-squared",e->r2);
        printf("                                                    Root MSE        =   %8.4g\n",e->rmse);
        if(e->se_kind==SE_CLUSTER) printf("                              (standard errors clustered on %s: %ld clusters)\n",e->cluster_var,e->n_clusters);
        printf("\n");
    }
    /* coefficient table */
    /* one label for both robust and cluster; the cluster note below says which */
    const char *selab = e->se_kind!=SE_CLASSICAL?"Robust SE":"Std. error";
    printf("------------------------------------------------------------------------------\n");
    printf("%12s |   Estimate  %-10s      t p-value   lower 95%%   upper 95%%\n",e->depvar,selab);
    printf("-------------+----------------------------------------------------------------\n");
    double tcrit = tea_invt(0.975, (double)e->df_r);
    for(int i=0;i<e->K;i++){
        if(e->omitted[i]){
            printf("%12s | %10s  (omitted)\n", e->xnames[i],"0");
            continue;
        }
        double se = sqrt(e->V[(size_t)i*e->K+i]);
        double t  = se>0 ? e->b[i]/se : 0;
        double p  = se>0 ? tea_pval_t(t, (double)e->df_r) : 1.0;
        double lo = e->b[i] - tcrit*se;
        double hi = e->b[i] + tcrit*se;
        printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", e->xnames[i], gfit(e->b[i],9), gfit(se,9), t, p, gfit(lo,9), gfit(hi,9));
    }
    printf("------------------------------------------------------------------------------\n");
}

/* ---- main entry: do_regress ------------------------------------------- */
int do_regress(Cmd *c){
    /* parse: regress y x1 x2 ... [if] [in] [weight] [, noconstant robust cluster(var)] */
    if(!c->varlist[0]){ fprintf(stderr,"regress: depvar and regressors required\n"); return 198; }
    /* split varlist into first token (depvar) and rest (xspec) */
    char vlist[2048]; snprintf(vlist, sizeof vlist, "%s", c->varlist);
    char *sp=NULL; char *dep=strtok_r(vlist," \t",&sp);
    if(!dep){ fprintf(stderr,"regress: depvar required\n"); return 198; }
    char xspec[2048]=""; char *rest=strtok_r(NULL,"",&sp);
    if(rest) snprintf(xspec, sizeof xspec, "%s", rest);

    bool noconst = opt_present(c->options,"noconstant") || opt_present(c->options,"nocons");
    SeKind se_kind = SE_CLASSICAL;
    char clvar[33]="";
    if(opt_value(c->options,"cluster",clvar,sizeof clvar)){ se_kind=SE_CLUSTER; }
    else if(opt_present(c->options,"robust")||opt_present(c->options,"vce")){
        char vce[32]=""; opt_value(c->options,"vce",vce,sizeof vce);
        if(vce[0]==0 || !strcmp(vce,"robust") || !strcmp(vce,"hc1")) se_kind=SE_ROBUST;
        else if(!strncmp(vce,"cluster",7)){ se_kind=SE_CLUSTER;
            /* vce(cluster var) — value is 'cluster var' */
            char *p=vce+7; while(*p==' ')p++; snprintf(clvar,33,"%s",p); }
        else se_kind=SE_ROBUST;
    }
    /* pweight implies robust SE unless the user already specified cluster. */
    if(c->wtype == 3 && se_kind == SE_CLASSICAL){
        se_kind = SE_ROBUST;
    }

    /* Resolve depvar and regressors through the shared TS-op expander so
     * forms like L.y, L(1/2).x, D.(x y) all work uniformly.  Temporary
     * frame columns get appended for the duration of the command and
     * dropped via tsop_drop_temps at the end. */
    int *dep_idx = NULL; int n_temps = 0; const char *vlerr = NULL;
    int n_dep = tsop_expand_varlist(c->f, dep, &dep_idx, &n_temps, &vlerr);
    if(n_dep < 0){
        fprintf(stderr,"regress: %s\n", vlerr ? vlerr : "depvar not found");
        return 198;
    }
    if(n_dep != 1){
        fprintf(stderr,"regress: depvar must resolve to one variable\n");
        free(dep_idx); tsop_drop_temps(c->f, n_temps);
        return 198;
    }
    int yi = dep_idx[0];
    free(dep_idx);

    int *xi = NULL; int nx = 0; int xtemps = 0;
    nx = tsop_expand_varlist(c->f, xspec[0]?xspec:"_all",
                             &xi, &xtemps, &vlerr);
    if(nx < 0){
        fprintf(stderr,"regress: %s\n", vlerr ? vlerr : "regressors not found");
        tsop_drop_temps(c->f, n_temps);
        return 198;
    }
    n_temps += xtemps;

    /* "_all" includes the depvar — drop it from the regressor list so we
     * don't regress y on y plus everything else. */
    if(!xspec[0]){
        int w = 0;
        for(int j=0;j<nx;j++) if(xi[j] != yi) xi[w++] = xi[j];
        nx = w;
    }

    Design D;
    const char *err;
    if(build_design(c->f, yi, xi, nx, c->ifexp[0]?c->ifexp:NULL,
                    c->in_lo, c->in_hi, c->wexp[0]?c->wexp:NULL, c->wtype,
                    !noconst, &D, &err)){
        fprintf(stderr,"regress: %s\n", err?err:"build failed");
        free(xi); tsop_drop_temps(c->f, n_temps);
        return 198;
    }
    free(xi);

    /* WLS transformation: when weights are present, the OLS solve on
     * (sqrt(w)*X, sqrt(w)*y) reproduces the WLS solution.  The resulting
     * residuals are sqrt(w)*e — exactly what classical, robust, and
     * cluster sandwich variance formulas need (since e_w² == w*e²).
     * For aweight, build_design has already renormalized so sum(w)==N. */
    double *Xfit = D.X, *yfit = D.y;
    double *Xw_alloc = NULL, *yw_alloc = NULL;
    double sw = (double)D.N;
    if(D.w){
        sw = 0.0; for(long i=0;i<D.N;i++) sw += D.w[i];
        Xw_alloc = malloc((size_t)D.N * D.K * sizeof(double));
        yw_alloc = malloc((size_t)D.N * sizeof(double));
        for(long i=0;i<D.N;i++){
            double rt = sqrt(D.w[i]);
            yw_alloc[i] = rt * D.y[i];
            for(int j=0;j<D.K;j++) Xw_alloc[(size_t)j*D.N + i] = rt * D.X[(size_t)j*D.N + i];
        }
        Xfit = Xw_alloc;
        yfit = yw_alloc;
    }

    /* solve */
    double *b = calloc(D.K, sizeof(double));
    double *resid = malloc(D.N * sizeof(double));
    int *omitted = calloc(D.K, sizeof(int));
    int rank=0;
    int rc = ols_solve_drop_pw(Xfit, yfit, D.N, D.K, b, resid, omitted, &rank,
                              D.has_cons ? D.K - 1 : -1, 1,
                              Xw_alloc ? D.X : NULL, Xw_alloc ? D.w : NULL);
    if(rc){ fprintf(stderr,"regress: numerical solve failed (LAPACK info=%d)\n",rc);
        design_free(&D); free(b); free(resid); free(omitted);
        free(Xw_alloc); free(yw_alloc);
        tsop_drop_temps(c->f, n_temps);
        return 198; }

    /* variance */
    int Kr=0; for(int j=0;j<D.K;j++) if(!omitted[j]) Kr++;
    long *cid=NULL; long G=0;
    if(se_kind==SE_CLUSTER){
        int cvi = var_find(c->f, clvar);
        if(cvi < 0){ fprintf(stderr,"regress: cluster var %s not found\n",clvar);
            design_free(&D); free(b); free(resid); free(omitted);
            free(Xw_alloc); free(yw_alloc);
            tsop_drop_temps(c->f, n_temps);
            return 111; }
        cid = malloc(D.N*sizeof(long));
        /* assign each kept row a cluster id by enumerating distinct cluster values */
        Variable *cv = &c->f->vars[cvi];
        double *seen_d = NULL; char **seen_s = NULL;
        long row=0;
        for(size_t i=0;i<D.nobs_full;i++){
            if(!D.used[i]) continue;
            long g=-1;
            if(cv->type==VT_NUM){ double v=cv->num[i];
                for(long k=0;k<G;k++) if(seen_d[k]==v){g=k;break;}
                if(g<0){ seen_d=realloc(seen_d,(G+1)*sizeof(double)); seen_d[G]=v; g=G++; }
            } else { const char *v=cv->str[i];
                for(long k=0;k<G;k++) if(!strcmp(seen_s[k],v)){g=k;break;}
                if(g<0){ seen_s=realloc(seen_s,(G+1)*sizeof(char*)); seen_s[G]=strdup(v); g=G++; }
            }
            cid[row++]=g;
        }
        free(seen_d);
        if(seen_s){ for(long k=0;k<G;k++) free(seen_s[k]); free(seen_s); }
    }

    /* statistics — for weighted regression: ȳ_w = sum(wy)/sum(w),
     * TSS_w = sum(w(y-ȳ)²), and resid is already sqrt(w)-scaled so
     * resid² = w*e² and sum(resid²) is the weighted RSS. */
    double ybar=0, tss=0, rss=0;
    if(D.w){
        double swy=0;
        for(long i=0;i<D.N;i++) swy += D.w[i] * D.y[i];
        ybar = swy / sw;
        for(long i=0;i<D.N;i++){ double dy=D.y[i]-ybar; tss += D.w[i] * dy*dy; }
    } else {
        for(long i=0;i<D.N;i++) ybar += D.y[i];
        ybar /= D.N;
        for(long i=0;i<D.N;i++){ double dy=D.y[i]-ybar; tss += dy*dy; }
    }
    /* noconstant: Stata's ANOVA decomposes about ZERO — TSS is the
     * uncentered sum of squares, df_total = N, and R-squared is
     * 1 - RSS/sum(y^2).  With the centered TSS a through-origin fit
     * can have RSS > TSS, printing a negative Model SS and R-squared
     * (Bug 43: R-squared of -28.7 on a perfectly sensible fit). */
    if(!D.has_cons){
        tss = 0;
        if(D.w) for(long i=0;i<D.N;i++) tss += D.w[i] * D.y[i]*D.y[i];
        else    for(long i=0;i<D.N;i++) tss += D.y[i]*D.y[i];
    }
    for(long i=0;i<D.N;i++) rss += resid[i]*resid[i];
    rss = tea_snap_rss(rss, tss);   /* perfect fit: exactly 0 on every backend */
    if(rss == 0){                    /* residuals are mathematically 0 too:  */
        for(long i=0;i<D.N;i++) resid[i]=0;   /* keeps sandwich SEs exact    */
        /* In an exact fit with full-rank X the solution is unique and exact;
         * coefficients tiny relative to the largest are mathematical zeros
         * carrying backend-dependent FP noise.  Snap them for portable output. */
        double bmax=0; for(int j=0;j<D.K;j++){ double a=fabs(b[j]); if(a>bmax) bmax=a; }
        for(int j=0;j<D.K;j++) if(fabs(b[j]) < 1e-8*bmax) b[j]=0;
    }
    double mss = tss - rss;

    /* Effective N for df calculation and "Number of obs" reporting:
     *   fweight, iweight: sum of weights (rows are conceptually replicated)
     *   aweight:         unweighted N (after renormalization sw==N anyway)
     *   pweight:         unweighted N (sampling weights don't multiply rows)
     *   none:            unweighted N */
    double Neff = (D.wtype == 1 || D.wtype == 4) ? sw : (double)D.N;
    long   N_disp = (D.wtype == 1 || D.wtype == 4) ? (long)(sw + 0.5) : D.N;

    int df_r = (int)Neff - Kr;
    int df_m = Kr - (D.has_cons ? 1 : 0);
    if(df_m < 1) df_m = 1;
    double sigma2 = rss / df_r;
    double r2 = tss > 0 ? 1 - rss/tss : 0;
    /* adjusted R2: df_total is N-1 with a constant, N without */
    double r2_a = 1 - (1-r2) * ((Neff - (D.has_cons?1:0)) / (double)df_r);

    double *V = NULL;
    if(se_kind==SE_CLASSICAL){
        V = compute_XtXinv(Xfit, D.N, D.K, omitted);
        for(int i=0;i<D.K*D.K;i++) V[i] *= sigma2;
    } else if(se_kind==SE_ROBUST){
        V = robust_V(Xfit, D.N, D.K, omitted, resid);
    } else {
        V = cluster_V(Xfit, D.N, D.K, omitted, resid, cid, G);
    }

    /* model F: classical = (R²/dfm) / ((1-R²)/dfr).  Wald F otherwise via
     * R b under the null all slopes = 0.  For simplicity classical formula. */
    double F = 0, F_p = 1.0;
    if(rss == 0 && df_m > 0 && df_r > 0){
        /* perfect fit: residual variance is exactly 0, F is infinite.
         * Set it deterministically (prints "inf" / 0.0000, the existing
         * golden convention) instead of computing backend-dependent noise. */
        F = INFINITY; F_p = 0.0;
    } else if(df_m>0 && df_r>0){
        if(se_kind==SE_CLASSICAL && D.has_cons){
            F = (r2/df_m) / ((1-r2)/df_r);
        } else {
            /* Wald F: b_slopes' V_slopes^-1 b_slopes / dfm  */
            int *slope_idx=malloc(D.K*sizeof(int)); int sn=0;
            for(int j=0;j<D.K;j++) if(!omitted[j]){
                if(D.has_cons && !strcmp(D.xnames[j],"_cons")) continue;
                slope_idx[sn++]=j;
            }
            if(sn>0){
                double *bs=malloc(sn*sizeof(double));
                double *Vs=malloc(sn*sn*sizeof(double));
                for(int i=0;i<sn;i++){ bs[i]=b[slope_idx[i]];
                    for(int j=0;j<sn;j++) Vs[(size_t)i*sn+j] = V[(size_t)slope_idx[i]*D.K + slope_idx[j]]; }
                mat_inv_sym(Vs, sn);
                double q=0;
                for(int i=0;i<sn;i++) for(int j=0;j<sn;j++) q += bs[i]*Vs[(size_t)i*sn+j]*bs[j];
                F = q/sn; df_m = sn;
                free(bs); free(Vs);
            }
            free(slope_idx);
        }
        /* with clustered standard errors the reference distributions
         * have (number of clusters - 1) degrees of freedom */
        F_p = tea_pval_f(F, df_m, (se_kind==SE_CLUSTER && G > 1) ? (double)(G - 1) : (double)df_r);
    }
    /* e(df_r), and with it the t tests, confidence intervals, test and
     * lincom: N - K, or clusters - 1.  rmse and sigma2 above keep N - K. */
    if(se_kind==SE_CLUSTER && G > 1) df_r = (int)(G - 1);

    /* populate Estimates on the workspace */
    Estimates *e = est_new();
    snprintf(e->cmd, 16, "regress");
    snprintf(e->depvar, 33, "%s", dep);
    e->K = D.K;
    e->xnames = malloc(D.K * sizeof(*e->xnames));
    memcpy(e->xnames, D.xnames, D.K * sizeof(*e->xnames));
    e->omitted = omitted;       /* take ownership */
    e->b = b; e->V = V;
    e->N = N_disp; e->df_r = df_r; e->df_m = df_m; e->has_cons = D.has_cons;
    e->r2 = r2; e->r2_a = r2_a; e->rmse = sqrt(sigma2);
    e->F = F; e->F_p = F_p;
    e->tss = tss; e->rss = rss; e->mss = mss; e->sigma2 = sigma2;
    e->se_kind = se_kind;
    snprintf(e->cluster_var, 33, "%s", clvar);
    e->n_clusters = G;
    e->nobs_at_fit = D.nobs_full;
    e->used = D.used; D.used = NULL;   /* take ownership */
    snprintf(e->fitted_frame, 33, "%s", c->f->name);

    est_free(c->ws->last_est);
    c->ws->last_est = e;

    if(!c->quiet) print_regress_table(e);

    /* set selected r() macros to mirror Stata's e() for now */
    char bb[32];
    snprintf(bb,sizeof bb,"%ld",e->N); mac_set(&c->ip->rret,"e(N)",bb);
    snprintf(bb,sizeof bb,"%.17g",e->r2); mac_set(&c->ip->rret,"e(r2)",bb);
    snprintf(bb,sizeof bb,"%.17g",e->r2_a); mac_set(&c->ip->rret,"e(r2_a)",bb);
    snprintf(bb,sizeof bb,"%.17g",e->rmse); mac_set(&c->ip->rret,"e(rmse)",bb);
    snprintf(bb,sizeof bb,"%.17g",e->F); mac_set(&c->ip->rret,"e(F)",bb);
    snprintf(bb,sizeof bb,"%.17g",e->F_p); mac_set(&c->ip->rret,"e(p)",bb);
    snprintf(bb,sizeof bb,"%d",e->df_m); mac_set(&c->ip->rret,"e(df_m)",bb);
    snprintf(bb,sizeof bb,"%d",e->df_r); mac_set(&c->ip->rret,"e(df_r)",bb);
    { int rk = 0; for(int j=0;j<e->K;j++) if(!e->omitted[j]) rk++;
      snprintf(bb,sizeof bb,"%d",rk); mac_set(&c->ip->rret,"e(rank)",bb); }
    snprintf(bb,sizeof bb,"%.17g",e->mss); mac_set(&c->ip->rret,"e(mss)",bb);
    snprintf(bb,sizeof bb,"%.17g",e->rss); mac_set(&c->ip->rret,"e(rss)",bb);
    if(e->se_kind == SE_CLUSTER){
        snprintf(bb,sizeof bb,"%ld",e->n_clusters); mac_set(&c->ip->rret,"e(N_clust)",bb); }
    if(c->wexp[0]){
        /* as Stata leaves them (v1.6.113); estat's tests ask */
        char wx[300]; snprintf(wx, sizeof wx, "= %s", c->wexp);
        mac_set(&c->ip->rret, "e(wtype)", c->wtype == 1 ? "fweight" : (c->wtype == 3 ? "pweight" : (c->wtype == 4 ? "iweight" : "aweight")));
        mac_set(&c->ip->rret, "e(wexp)", wx);
    }
    /* Gaussian log likelihoods of the fit and of the constant-only
     * model: -N/2 (1 + ln 2 pi + ln(RSS/N)) */
    if(!c->wexp[0] && e->N > 0){
        double n = (double)e->N;
        if(e->rss > 0){
            snprintf(bb,sizeof bb,"%.17g",-0.5*n*(1.0 + log(2.0*M_PI) + log(e->rss/n)));
            mac_set(&c->ip->rret,"e(ll)",bb); }
        if(e->tss > 0){
            snprintf(bb,sizeof bb,"%.17g",-0.5*n*(1.0 + log(2.0*M_PI) + log(e->tss/n)));
            mac_set(&c->ip->rret,"e(ll_0)",bb); }
    }
    store_coef_macros(e, &c->ip->rret);

    /* clean up D (used was transferred out) */
    free(D.y); free(D.X); free(D.w); free(D.xnames);
    free(resid); free(cid);
    free(Xw_alloc); free(yw_alloc);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}

/* ---- predict ----------------------------------------------------------- */
/* predict newvar [, option]
 *
 * After regress/logit/probit/xtreg, generate a new variable derived from
 * the most recent estimates.  Options depend on the previous command:
 *
 *   regress (OLS):
 *     xb         (default): linear prediction Xβ
 *     residuals  : y - Xβ (only for in-sample rows)
 *     stdp       : SE of the linear prediction (NOT yet implemented for
 *                  weighted regression)
 *
 *   logit / probit:
 *     pr         (default): predicted probability  Λ(Xβ) or Φ(Xβ)
 *     xb         : linear index Xβ
 *
 *   xtreg fe / re:
 *     xb         (default): linear prediction Xβ_hat (does NOT include u_i)
 *     u          : panel effect α̂_i  (= ybar_i - xbar_i' β, in-sample only)
 *     e          : idiosyncratic residual y - Xβ - α̂_i  (in-sample only)
 *     ue         : combined residual α̂_i + e_i  (= y - Xβ; in-sample only)
 *     xbu        : Xβ + α̂_i  (in-sample only — α̂_i unknown out-of-sample)
 *
 * For TS-op coefficient names like `L.growth`, predict materializes
 * the lagged column temporarily via tsop_expand_varlist (same code that
 * estimation used), evaluates Xβ, then drops the temps.
 */

/* Decode option flags by command into a single integer kind */
enum PredKind {
    PK_XB = 0,            /* default for regress, xtreg; also valid for logit/probit */
    PK_RESID,             /* regress only */
    PK_STDP,              /* regress; logit/probit ok in principle but not done */
    PK_PR,                /* logit/probit default */
    PK_U,                 /* xtreg: alpha_i */
    PK_E,                 /* xtreg: idiosyncratic resid */
    PK_UE,                /* xtreg: alpha_i + e_i = y - Xβ */
    PK_XBU,               /* xtreg: Xβ + alpha_i */
};

/* Map command + options to a prediction kind.  Returns -1 on bad option. */
static int predict_resolve_kind(const Estimates *e, const char *options)
{
    bool xb       = opt_present(options, "xb");
    /* residuals, and any beginning of the word: predict e, r (Stata takes
     * it; a do-file of 2014 uses it) */
    bool resid    = false;
    { static const char full[] = "residuals";
      for(size_t L = 1; L <= sizeof full - 1 && !resid; L++){
          char ab[12]; snprintf(ab, sizeof ab, "%.*s", (int)L, full);
          if(opt_present(options, ab)) resid = true;
      } }
    bool stdp     = opt_present(options, "stdp");
    bool pr       = opt_present(options, "pr") || opt_present(options, "p");
    bool u        = opt_present(options, "u");
    bool ec       = opt_present(options, "e");
    bool ue       = opt_present(options, "ue");
    bool xbu      = opt_present(options, "xbu");

    bool is_glm   = (!strcmp(e->cmd,"logit") || !strcmp(e->cmd,"probit"));
    /* u, e, ue, xbu after xtivreg too (v1.6.119) */
    bool is_xtreg = !strcmp(e->cmd, "xtreg") || !strcmp(e->cmd, "xtivreg");

    /* Default depends on estimator. */
    int requested = 0;
    if(xb)    requested++;
    if(resid) requested++;
    if(stdp)  requested++;
    if(pr)    requested++;
    if(u)     requested++;
    if(ec)    requested++;
    if(ue)    requested++;
    if(xbu)   requested++;
    if(requested > 1) return -1;

    if(requested == 0){
        /* defaults */
        if(is_glm) return PK_PR;
        return PK_XB;
    }
    if(xb)    return PK_XB;
    if(resid) return !strcmp(e->cmd, "xtreg") ? -2 : PK_RESID;     /* regress only */
    if(stdp)  return PK_STDP;
    if(pr){
        if(!is_glm) return -3;                      /* pr only for logit/probit */
        return PK_PR;
    }
    if(u)   { if(!is_xtreg) return -4; return PK_U;  }
    if(ec)  { if(!is_xtreg) return -4; return PK_E;  }
    if(ue)  { if(!is_xtreg) return -4; return PK_UE; }
    if(xbu) { if(!is_xtreg) return -4; return PK_XBU;}
    return -1;
}

static int predict_core(Cmd *c);

/* predict newvar [if] [in] [, statistic]
 * The statistic is computed by predict_core for every row it can be;
 * rows outside if/in are then set to missing.  (if and in were accepted
 * and ignored before v1.6.65.) */
int do_predict(Cmd *c)
{
    Node *ifn = NULL; const char *perr = NULL;
    /* `predict double xb': a storage type before the name.  Every number
     * in tea is a double, so the type is read and dropped.  (Before
     * v1.6.72 this made a variable called `double'.) */
    {
        char t1[33] = "", t2[33] = ""; int used = 0;
        if(sscanf(c->varlist, "%32s%n %32s", t1, &used, t2) == 2
           && (!strcmp(t1,"byte") || !strcmp(t1,"int") || !strcmp(t1,"long")
               || !strcmp(t1,"float") || !strcmp(t1,"double"))){
            char *rest = c->varlist + used;
            while(*rest == ' ' || *rest == '\t') rest++;
            memmove(c->varlist, rest, strlen(rest) + 1);
        }
    }
    if(c->ifexp[0]){
        ifn = expr_parse(c->ifexp, c->f, &perr);
        if(!ifn){ fprintf(stderr, "predict: if: %s\n", perr ? perr : "bad expression"); return 198; }
    }
    int rc = predict_core(c);
    if(rc == 0 && (ifn || c->in_lo > 0) && c->f->nvar > 0){
        Variable *v = &c->f->vars[c->f->nvar - 1];      /* the variable just made */
        EvalCtx ec = {0}; ec.f = c->f;
        size_t dropped = 0;
        for(size_t i = 0; i < c->f->nobs; i++){
            bool keep = true;
            if(c->in_lo > 0 && (long)i + 1 < c->in_lo) keep = false;
            if(c->in_hi > 0 && (long)i + 1 > c->in_hi) keep = false;
            if(keep && ifn){ ec.i = i; ec.n = (long)i + 1; ec.N = (long)c->f->nobs;
                             keep = expr_eval_bool(ifn, &ec); }
            if(!keep && v->type == VT_NUM && !sv_is_miss(v->num[i])){ v->num[i] = SV_MISS; dropped++; }
        }
        tsidx_free(ec.tsidx); accs_free(&ec.accs);
        if(!c->quiet && dropped)
            printf("(%zu values outside if/in set to missing)\n", dropped);
    }
    node_free(ifn);
    return rc;
}

static int predict_core(Cmd *c)
{
    Estimates *e = c->ws->last_est;
    if(!e){ fprintf(stderr,"predict: no estimates available\n"); return 301; }
    if(!strcmp(e->cmd, "arima")){ extern int arima_predict(Cmd *c, Estimates *e); return arima_predict(c, e); }
    if(!strcmp(e->cmd, "sspace")){ extern int sspace_predict(Cmd *c, Estimates *e); return sspace_predict(c, e); }
    char newvar[33]=""; sscanf(c->varlist,"%32s",newvar);
    if(!newvar[0]){ fprintf(stderr,"predict: new variable name required\n"); return 198; }
    if(var_find(c->f, newvar) >= 0){
        fprintf(stderr,"predict: %s already exists\n", newvar); return 110;
    }

    int kind = predict_resolve_kind(e, c->options);
    if(kind == -1){ fprintf(stderr,"predict: at most one option may be specified\n"); return 198; }
    if(kind == -2){ fprintf(stderr,"predict: residuals not supported after xtreg; use ,e or ,ue\n"); return 198; }
    if(kind == -3){ fprintf(stderr,"predict: pr is only valid after logit or probit\n"); return 198; }
    if(kind == -4){ fprintf(stderr,"predict: u, e, ue, xbu are only valid after xtreg and xtivreg\n"); return 198; }

    /* Resolve each regressor name to a column index in the *current*
     * frame.  TS-op names like "L.growth" need to be materialized via
     * tsop_expand_varlist.  But we need to drop the temp columns BEFORE
     * adding the new variable (otherwise tsop_drop_temps would drop the
     * new variable instead of the temps).  So we snapshot the data from
     * temp columns into our own buffers, then drop the temps, then add
     * the new variable. */
    int *xi = malloc(e->K * sizeof(int));     /* col index in c->f, or -1 for _cons */
    /* For TS-op resolved columns, we also remember the snapshot. */
    double **snap = calloc(e->K, sizeof(double*));   /* snap[j] = NULL means use xi[j] from c->f directly */
    size_t snap_n = c->f->nobs;
    int n_temps = 0;
    for(int j=0; j<e->K; j++){
        if(!strcmp(e->xnames[j], "_cons")){ xi[j] = -1; continue; }
        int idx = var_find(c->f, e->xnames[j]);
        if(idx >= 0){ xi[j] = idx; continue; }
        int *one = NULL; int these_temps = 0; const char *vlerr = NULL;
        int got = tsop_expand_varlist(c->f, e->xnames[j], &one, &these_temps, &vlerr);
        if(got != 1 || !one){
            fprintf(stderr,"predict: %s not in current data%s%s\n",
                    e->xnames[j], vlerr?" (":"", vlerr?vlerr:"");
            if(vlerr) fprintf(stderr,")");
            tsop_drop_temps(c->f, n_temps + these_temps);
            for(int k=0;k<j;k++) free(snap[k]);
            free(snap); free(xi); free(one);
            return 111;
        }
        /* Snapshot the temp column so we own the data after dropping. */
        snap[j] = malloc(snap_n * sizeof(double));
        memcpy(snap[j], c->f->vars[one[0]].num, snap_n * sizeof(double));
        xi[j] = -2;   /* sentinel: look up in snap[j] not c->f */
        n_temps += these_temps;
        free(one);
    }
    /* Drop all temp columns BEFORE we add the new variable. */
    tsop_drop_temps(c->f, n_temps);
    n_temps = 0;

    Variable *v = var_add(c->f, newvar, VT_NUM);

    /* For predictions that need in-sample info (residuals, u, e, ue, xbu),
     * we need the per-row used[] flag from the estimation, the depvar
     * column (residuals), and panel info (xtreg).  used[] is sized to the
     * frame's nobs at fit; if rows were added since, the new rows are
     * automatically out-of-sample. */
    bool need_y = (kind == PK_RESID || kind == PK_E || kind == PK_UE
                   || kind == PK_XBU || kind == PK_U);   /* PK_U needs y to compute α̂ */
    int yi = need_y ? var_find(c->f, e->depvar) : -1;
    if(need_y && yi < 0){
        fprintf(stderr,"predict: depvar %s not in current data\n", e->depvar);
        tsop_drop_temps(c->f, n_temps); free(xi); return 111;
    }

    /* For xtreg u/e/ue/xbu: need per-panel α̂_i = ȳ_i - x̄_i'β. */
    bool need_alpha = ((!strcmp(e->cmd,"xtreg") || !strcmp(e->cmd,"xtivreg")) &&
                       (kind == PK_U || kind == PK_E || kind == PK_UE || kind == PK_XBU));
    long G = 0;
    double *alpha = NULL;
    long *panel_of_row = NULL;
    if(need_alpha){
        if(c->f->ts_panel < 0){
            fprintf(stderr,"predict: xtset must still be in effect for predict ,u/,e/,ue/,xbu\n");
            tsop_drop_temps(c->f, n_temps); free(xi); return 459;
        }
        /* Compute per-panel α from in-sample rows.  Identify panels by the
         * panel-variable's value at each row; build a sequence of (panel,
         * ybar, xbar' β) tuples. */
        Variable *pv = &c->f->vars[c->f->ts_panel];
        bool pv_str = (pv->type == VT_STR);

        /* In-sample rows only: rely on e->used.  If used[] is missing (some
         * legacy estimates), error. */
        if(!e->used){
            fprintf(stderr,"predict: the data the model was estimated on are no longer in memory\n"
                           "    (they were replaced since: use, clear, restore, merge, reshape or collapse)\n");
            tsop_drop_temps(c->f, n_temps); free(xi); return 198;
        }
        /* Stream over in-sample rows in order; since xtset has sorted the
         * data, panels are contiguous. */
        size_t Nfull = e->nobs_at_fit;
        if(Nfull > c->f->nobs) Nfull = c->f->nobs;   /* defensive */
        /* First pass: count panels */
        long g = -1;
        size_t last_first = 0;
        for(size_t i=0; i<Nfull; i++){
            if(!e->used[i]) continue;
            bool new_panel = (g < 0);
            if(!new_panel){
                if(pv_str) new_panel = (strcmp(pv->str[i], pv->str[last_first]) != 0);
                else       new_panel = (pv->num[i] != pv->num[last_first]);
            }
            if(new_panel){ g++; last_first = i; }
        }
        G = g + 1;
        alpha = malloc((G>0?G:1) * sizeof(double));
        long *first_row = malloc((G>0?G:1) * sizeof(long));
        long *counts    = malloc((G>0?G:1) * sizeof(long));
        for(long k=0; k<G; k++){ counts[k]=0; first_row[k]=-1; alpha[k]=0; }
        /* Build first_row, counts, and accumulate ybar, xbar_β for each panel.
         * α̂_i = ȳ_i - x̄_i' β = (1/T_i) sum_t (y_it - x_it' β).  */
        g = -1; last_first = 0;
        for(size_t i=0; i<Nfull; i++){
            if(!e->used[i]) continue;
            bool new_panel = (g < 0);
            if(!new_panel){
                if(pv_str) new_panel = (strcmp(pv->str[i], pv->str[last_first]) != 0);
                else       new_panel = (pv->num[i] != pv->num[last_first]);
            }
            if(new_panel){ g++; last_first = i; first_row[g] = i; }
            counts[g]++;
            double xb = 0;
            for(int j=0; j<e->K; j++){
                if(e->omitted[j]) continue;
                if(!strcmp(e->xnames[j],"_cons")){ xb += e->b[j]; continue; }
                double xv = (xi[j] == -2) ? snap[j][i] : c->f->vars[xi[j]].num[i];
                if(sv_is_miss(xv)){ xb = SV_MISS; break; }
                xb += e->b[j] * xv;
            }
            double yi_val = c->f->vars[yi].num[i];
            if(sv_is_miss(xb) || sv_is_miss(yi_val)){
                /* row contributed nothing usable; very rare after listwise
                 * deletion in build_design, but possible if user altered
                 * the data after estimation */
                continue;
            }
            alpha[g] += (yi_val - xb);
        }
        for(long k=0; k<G; k++) if(counts[k] > 0) alpha[k] /= counts[k];

        /* Map every row of the current frame to a panel index (for the in-
         * sample rows only — out-of-sample gets panel_of_row = -1). */
        panel_of_row = malloc(c->f->nobs * sizeof(long));
        for(size_t i=0; i<c->f->nobs; i++) panel_of_row[i] = -1;
        g = -1; last_first = 0;
        for(size_t i=0; i<Nfull; i++){
            if(!e->used[i]) continue;
            bool new_panel = (g < 0);
            if(!new_panel){
                if(pv_str) new_panel = (strcmp(pv->str[i], pv->str[last_first]) != 0);
                else       new_panel = (pv->num[i] != pv->num[last_first]);
            }
            if(new_panel){ g++; last_first = i; }
            panel_of_row[i] = g;
        }
        free(first_row); free(counts);
    }

    long n_filled = 0;
    bool is_glm = (!strcmp(e->cmd,"logit") || !strcmp(e->cmd,"probit"));
    for(size_t i=0; i<c->f->nobs; i++){
        /* Compute Xβ for this row, missing if any factor missing. */
        double xb = 0; bool miss = false;
        for(int j=0; j<e->K; j++){
            if(e->omitted[j]) continue;
            double xv;
            if(xi[j] == -1)      xv = 1.0;                  /* _cons */
            else if(xi[j] == -2) xv = snap[j][i];           /* TS-op snapshot */
            else                 xv = c->f->vars[xi[j]].num[i];
            if(sv_is_miss(xv)){ miss = true; break; }
            xb += e->b[j] * xv;
        }
        if(miss){ v->num[i] = SV_MISS; continue; }

        double out = SV_MISS;
        switch(kind){
            case PK_XB:
                out = xb;
                break;
            case PK_PR:
                if(!strcmp(e->cmd,"logit")){
                    /* stable sigmoid */
                    if(xb >= 0){ double t = exp(-xb); out = 1.0/(1.0+t); }
                    else        { double t = exp(xb);  out = t/(1.0+t); }
                } else {  /* probit */
                    out = tea_normal_cdf(xb);
                }
                break;
            case PK_RESID: {
                int yi2 = var_find(c->f, e->depvar);
                if(yi2 < 0){ out = SV_MISS; break; }
                double y_val = c->f->vars[yi2].num[i];
                out = sv_is_miss(y_val) ? SV_MISS : y_val - xb;
                break;
            }
            case PK_STDP: {
                /* stdp = sqrt(x' V x) for this row.  V is K×K. */
                double s = 0;
                for(int a=0; a<e->K; a++){
                    if(e->omitted[a]) continue;
                    double xa = (xi[a]==-1) ? 1.0 :
                                (xi[a]==-2) ? snap[a][i] : c->f->vars[xi[a]].num[i];
                    for(int b=0; b<e->K; b++){
                        if(e->omitted[b]) continue;
                        double xbv = (xi[b]==-1) ? 1.0 :
                                     (xi[b]==-2) ? snap[b][i] : c->f->vars[xi[b]].num[i];
                        s += xa * e->V[(size_t)a*e->K + b] * xbv;
                    }
                }
                out = s > 0 ? sqrt(s) : 0;
                break;
            }
            case PK_U: {
                long g = (i < c->f->nobs) ? panel_of_row[i] : -1;
                out = (g >= 0) ? alpha[g] : SV_MISS;
                break;
            }
            case PK_E: {
                long g = (i < c->f->nobs) ? panel_of_row[i] : -1;
                if(g < 0){ out = SV_MISS; break; }
                double y_val = c->f->vars[yi].num[i];
                if(sv_is_miss(y_val)){ out = SV_MISS; break; }
                out = y_val - xb - alpha[g];
                break;
            }
            case PK_UE: {
                long g = (i < c->f->nobs) ? panel_of_row[i] : -1;
                /* after xtivreg Stata gives y - xb wherever it can be
                 * had, outside the sample too (run 42: 200 values on
                 * the Grunfeld panel, 190 of them in the sample) */
                if(g < 0 && strcmp(e->cmd, "xtivreg")){ out = SV_MISS; break; }
                double y_val = c->f->vars[yi].num[i];
                out = sv_is_miss(y_val) ? SV_MISS : (y_val - xb);
                break;
            }
            case PK_XBU: {
                long g = (i < c->f->nobs) ? panel_of_row[i] : -1;
                out = (g >= 0) ? xb + alpha[g] : SV_MISS;
                break;
            }
        }
        v->num[i] = out;
        if(!sv_is_miss(out)) n_filled++;
    }

    free(xi);
    if(snap){ for(int j=0; j<e->K; j++) free(snap[j]); free(snap); }
    free(alpha);
    free(panel_of_row);
    tsop_drop_temps(c->f, n_temps);

    if(!c->quiet){
        const char *kind_name =
            kind==PK_XB    ? "xb" :
            kind==PK_PR    ? (is_glm ? "Pr(y)" : "pr") :
            kind==PK_RESID ? "residuals" :
            kind==PK_STDP  ? "stdp" :
            kind==PK_U     ? "u_i" :
            kind==PK_E     ? "e_it" :
            kind==PK_UE    ? "u_i + e_it" :
            kind==PK_XBU   ? "xb + u_i" : "?";
        printf("(option %s assumed; %ld observations)\n", kind_name, n_filled);
    }
    return 0;
}

/* ---- test -------------------------------------------------------------- */
/* test ‹hypothesis›
 *
 * Supported forms:
 *   test v1 v2 ...                  H0: each β_i = 0  (Wald F joint test)
 *   test v = 0                      H0: β_v = 0
 *   test v = 0.5                    H0: β_v = 0.5
 *   test v1 = v2                    H0: β_v1 = β_v2
 *   test v1 = 0 v2 = 0              joint of two simple hypotheses
 *
 * Equivalent to constructing R, r such that R β = r under H0; the Wald
 * statistic is (Rβ̂ - r)' (R V R')^{-1} (Rβ̂ - r) / q.
 *
 * We build R one row at a time as we parse tokens, then form q×K R, q×1 r,
 * compute Rb-r, R V R', invert, and the quadratic form. */
/* A coefficient name in a test or lincom: letters, digits, _, and the
 * . # of time-series and factor names (L.x, 2.firm, 1.big#c.value). */
static int coef_name_scan(const char *p, char *nm, size_t sz)
{
    size_t n = 0;
    if(!(isalnum((unsigned char)*p) || *p == '_')) return 0;
    while(p[n] && n + 1 < sz){
        unsigned char ch = (unsigned char)p[n];
        if(isalnum(ch) || ch == '_' || ch == '#') nm[n] = (char)ch;
        else if(ch == '.' && (isalnum((unsigned char)p[n+1]) || p[n+1] == '_')) nm[n] = '.';
        else break;
        n++;
    }
    nm[n] = 0;
    return (int)n;
}

static bool is_base_level(const char *nm)
{
    for(int i = 0; i < factor_bases_count(); i++)
        if(!strcmp(factor_base_name(i), nm)) return true;
    return false;
}

/* Wald test of the q rows R b = r, with the estimator's own reference
 * distribution: F(q, df_r), or chi2(q) when its inference is asymptotic. */
static int wald_report(Cmd *c, Estimates *e, const double *R, const double *r, int q,
                       char (*labels)[128])
{
    int K = e->K;
    double *Rb = malloc((size_t)q*sizeof(double));
    for(int i=0;i<q;i++){
        double s = 0;
        for(int j=0;j<K;j++) s += R[(size_t)i*K + j] * e->b[j];
        Rb[i] = s - r[i];
    }
    double *RV = malloc((size_t)q*K*sizeof(double));   /* q × K */
    for(int i=0;i<q;i++) for(int j=0;j<K;j++){
        double s = 0;
        for(int kk=0;kk<K;kk++) s += R[(size_t)i*K + kk] * e->V[(size_t)kk*K + j];
        RV[(size_t)i*K + j] = s;
    }
    double *RVRt = calloc((size_t)q*q, sizeof(double));
    for(int i=0;i<q;i++) for(int j=0;j<q;j++){
        double s = 0;
        for(int kk=0;kk<K;kk++) s += RV[(size_t)i*K + kk] * R[(size_t)j*K + kk];
        RVRt[(size_t)i*q + j] = s;
    }
    mat_inv_sym(RVRt, q);

    double W = 0;
    for(int i=0;i<q;i++) for(int j=0;j<q;j++) W += Rb[i] * RVRt[(size_t)i*q + j] * Rb[j];

    printf("\n");
    for(int i=0;i<q;i++) printf("  [%d]  %s\n", i+1, labels[i]);
    printf("\n");
    char b32[32];
    if(e->use_z){
        double pv = tea_pval_chi2(W, q);
        printf("       chi2(%d) = %.2f,   p-value = %.4f\n\n", q, W, pv);
        snprintf(b32,sizeof b32,"%.17g",W);  mac_set(&c->ip->rret,"r(chi2)",b32);
        snprintf(b32,sizeof b32,"%.17g",pv); mac_set(&c->ip->rret,"r(p)",b32);
        snprintf(b32,sizeof b32,"%d",q);     mac_set(&c->ip->rret,"r(df)",b32);
    } else {
        double F = W / q;
        double pv = tea_pval_f(F, q, e->df_r);
        printf("       F(%d, %d) = %.2f,   p-value = %.4f\n\n", q, e->df_r, F, pv);
        snprintf(b32,sizeof b32,"%.17g",F);  mac_set(&c->ip->rret,"r(F)",b32);
        snprintf(b32,sizeof b32,"%.17g",pv); mac_set(&c->ip->rret,"r(p)",b32);
        snprintf(b32,sizeof b32,"%d",q);     mac_set(&c->ip->rret,"r(df)",b32);
        snprintf(b32,sizeof b32,"%d",e->df_r); mac_set(&c->ip->rret,"r(df_r)",b32);
    }
    free(Rb); free(RV); free(RVRt);
    return 0;
}

int do_test(Cmd *c){
    Estimates *e = c->ws->last_est;
    if(!e){ fprintf(stderr,"test: no estimates available\n"); return 301; }
    /* Build R (q rows × K cols) and r (q vector) row-by-row. */
    int K = e->K;
    double *R = NULL; double *r = NULL; int q = 0, cap = 0;
    /* Per-row formatted strings for printing. */
    char (*labels)[128] = NULL;

    const char *p = c->varlist;
    while(*p){
        while(*p==' '||*p=='\t') p++;
        if(!*p) break;
        /* read a coefficient name */
        char nm[64];
        int n = coef_name_scan(p, nm, sizeof nm);
        if(n == 0){
            fprintf(stderr,"test: parse error near '%s'\n",p);
            free(R); free(r); free(labels); return 198;
        }
        p += n;
        int k = est_idx_of(e, nm);
        if(k<0){
            if(is_base_level(nm)) fprintf(stderr,"test: %s is a base level (its coefficient is 0 by construction)\n",nm);
            else fprintf(stderr,"test: %s not a coefficient\n",nm);
            free(R); free(r); free(labels); return 111; }
        if(e->omitted[k]){ fprintf(stderr,"test: %s is omitted\n",nm);
            free(R); free(r); free(labels); return 198; }

        /* Optional '= ‹rhs›' where rhs is a number or another coef name. */
        const char *save = p;
        while(*p==' '||*p=='\t') p++;
        double rhs_val = 0;
        int rhs_kind = 0;   /* 0=zero, 1=number, 2=coef k */
        int rhs_kidx = -1;
        char rhs_label[64] = "0";
        if(*p == '='){
            p++;
            while(*p==' '||*p=='\t') p++;
            char rnm[64];
            int rn = coef_name_scan(p, rnm, sizeof rnm);
            int kr = rn > 0 ? est_idx_of(e, rnm) : -1;
            if(kr >= 0){
                p += rn;
                rhs_kind = 2; rhs_kidx = kr;
                snprintf(rhs_label, sizeof rhs_label, "%s", rnm);
            } else {
                char *endp; double v = strtod(p, &endp);
                if(endp == p || isalpha((unsigned char)*endp) || *endp == '_'){
                    if(rn > 0) fprintf(stderr,"test: %s not a coefficient\n",rnm);
                    else fprintf(stderr,"test: expected number or coef name after '='\n");
                    free(R); free(r); free(labels); return rn > 0 ? 111 : 198; }
                p = endp;
                rhs_val = v; rhs_kind = 1;
                snprintf(rhs_label, sizeof rhs_label, "%g", v);
            }
        } else {
            p = save;  /* no '=' here; the next iteration will reparse */
        }

        /* Append a row to R, value to r. */
        if(q == cap){ cap = cap ? cap*2 : 8;
            R = realloc(R, (size_t)cap*K*sizeof(double));
            r = realloc(r, cap*sizeof(double));
            labels = realloc(labels, cap*sizeof *labels);
        }
        for(int j=0;j<K;j++) R[(size_t)q*K + j] = 0;
        R[(size_t)q*K + k] = 1;
        if(rhs_kind == 2){
            R[(size_t)q*K + rhs_kidx] = -1;  /* β_k - β_{rhs} = 0 */
            r[q] = 0;
        } else {
            r[q] = rhs_val;
        }
        snprintf(labels[q], sizeof labels[q], "%s = %s", nm, rhs_label);
        q++;
    }
    if(q < 1){ fprintf(stderr,"test: at least one hypothesis required\n");
        free(R); free(r); free(labels); return 198; }

    int rc = wald_report(c, e, R, r, q, labels);
    free(R); free(r); free(labels);
    return rc;
}

/* ---- testparm ------------------------------------------------------------
 * testparm varlist: are the coefficients on these variables jointly
 * zero?  The varlist may hold factor terms: i.firm stands for every
 * level of firm in the model, i.a#i.b for every cell of the interaction,
 * i.a#c.x for every slope.  Omitted coefficients are left out. */
static bool testparm_atom_match(const char *pat, const char *atom)
{
    /* pat: i.v | ib..v | c.v | v | <n>.v ;  atom: <n>.v | c.v | v */
    const char *pv = pat; bool want_factor = false;
    if(!strncmp(pat, "i.", 2)){ pv = pat + 2; want_factor = true; }
    else if(!strncmp(pat, "ibn.", 4)){ pv = pat + 4; want_factor = true; }
    else if(pat[0] == 'i' && pat[1] == 'b'){
        const char *d = strchr(pat, '.'); if(!d) return false;
        pv = d + 1; want_factor = true;
    }
    if(want_factor){
        const char *a = atom;
        if(!isdigit((unsigned char)*a)) return false;
        while(isdigit((unsigned char)*a)) a++;
        return *a == '.' && !strcmp(a + 1, pv);
    }
    return !strcmp(pat, atom);
}

static bool testparm_match(const char *pat, const char *name)
{
    char pb[128], nb[128];
    snprintf(pb, sizeof pb, "%s", pat); snprintf(nb, sizeof nb, "%s", name);
    char *ps = NULL, *ns = NULL;
    char *pa = strtok_r(pb, "#", &ps), *na = strtok_r(nb, "#", &ns);
    while(pa && na){
        if(!testparm_atom_match(pa, na)) return false;
        pa = strtok_r(NULL, "#", &ps); na = strtok_r(NULL, "#", &ns);
    }
    return !pa && !na;
}

int do_testparm(Cmd *c);
int do_testparm(Cmd *c){
    Estimates *e = c->ws->last_est;
    if(!e){ fprintf(stderr,"testparm: no estimates available\n"); return 301; }
    int K = e->K;
    char *pick = calloc((size_t)K, 1);
    char buf[1024]; snprintf(buf, sizeof buf, "%s", c->varlist);
    char *sv = NULL; int ntok = 0;
    for(char *t = strtok_r(buf, " \t", &sv); t; t = strtok_r(NULL, " \t", &sv)){
        ntok++;
        if(strstr(t, "##")){
            fprintf(stderr,"testparm: write the terms of %s out (testparm takes a#b, not a##b)\n", t);
            free(pick); return 198; }
        int hit = 0;
        for(int j = 0; j < K; j++){
            if(!strcmp(e->xnames[j], "_cons")) continue;
            if(testparm_match(t, e->xnames[j]) || fnmatch(t, e->xnames[j], 0) == 0){ pick[j] = 1; hit++; }
        }
        if(!hit){
            fprintf(stderr,"testparm: no coefficient of the model matches %s\n", t);
            free(pick); return 111; }
    }
    if(!ntok){ fprintf(stderr,"testparm: a variable list is required\n"); free(pick); return 198; }
    int q = 0;
    for(int j = 0; j < K; j++) if(pick[j] && !e->omitted[j]) q++;
    if(q < 1){ fprintf(stderr,"testparm: every matching coefficient is omitted\n"); free(pick); return 198; }
    double *R = calloc((size_t)q*K, sizeof(double));
    double *r = calloc((size_t)q, sizeof(double));
    char (*labels)[128] = malloc((size_t)q * sizeof *labels);
    int row = 0;
    for(int j = 0; j < K; j++) if(pick[j] && !e->omitted[j]){
        R[(size_t)row*K + j] = 1;
        snprintf(labels[row], sizeof labels[row], "%s = 0", e->xnames[j]);
        row++;
    }
    int rc = wald_report(c, e, R, r, q, labels);
    free(R); free(r); free(labels); free(pick);
    return rc;
}

/* ---- lincom ------------------------------------------------------------ */
/* lincom <linear combination of coef names>, e.g.  lincom x1 - x2
 *  parsing: a sum of (signed) terms, each '[coef *] name' or '[coef]' */
int do_lincom(Cmd *c){
    Estimates *e = c->ws->last_est;
    if(!e){ fprintf(stderr,"lincom: no estimates available\n"); return 301; }
    double *L = calloc(e->K, sizeof(double));
    double offset = 0.0;
    const char *p = c->varlist;
    int sign = 1;
    while(*p){
        while(*p==' ') p++;
        if(!*p) break;
        if(*p=='+'){ sign=1; p++; continue; }
        if(*p=='-'){ sign=-1; p++; continue; }
        /* parse number? */
        char *end; double num = strtod(p, &end);
        double coef = 1.0; bool had_num = (end!=p);
        if(had_num){ coef = num; p = end; while(*p==' ')p++;
            if(*p=='*'){ p++; while(*p==' ')p++; } }
        if(isalpha((unsigned char)*p)||*p=='_'){
            /* Coefficient names can include '.' for TS-op forms like
             * "L.growth", "L2.growth", "D.x", "F.y".  Accept '.' inside
             * the name but only when it's followed by another name
             * character — so "L.growth + L2.growth" parses correctly
             * (the '+' and ' ' end the name as expected). */
            char nm[33]; int n=0;
            while(*p && n<32){
                if(isalnum((unsigned char)*p) || *p=='_'){ nm[n++]=*p++; }
                else if(*p == '.' && (isalnum((unsigned char)p[1]) || p[1]=='_')){ nm[n++]=*p++; }
                else break;
            }
            nm[n]=0;
            int k = est_idx_of(e, nm);
            if(k<0){ fprintf(stderr,"lincom: %s not a coefficient\n",nm); free(L); return 111; }
            L[k] += sign * coef;
        } else if(had_num){
            offset += sign * coef;
        } else { fprintf(stderr,"lincom: parse error near '%s'\n",p); free(L); return 198; }
        sign = 1;
    }
    /* point estimate */
    double est = offset;
    for(int j=0;j<e->K;j++) est += L[j] * e->b[j];
    /* variance: L V L' */
    double *VL = calloc(e->K, sizeof(double));
    for(int j=0;j<e->K;j++) for(int k=0;k<e->K;k++) VL[j] += e->V[(size_t)j*e->K+k] * L[k];
    double var=0; for(int j=0;j<e->K;j++) var += L[j]*VL[j];
    double se = var>0 ? sqrt(var) : 0;
    double t = se>0 ? est/se : 0;
    double pv = se>0 ? (e->use_z ? 2.0*(1.0 - tea_normal_cdf(fabs(t))) : tea_pval_t(t, e->df_r)) : 1.0;
    double tcrit = e->use_z ? tea_invnormal(0.975) : tea_invt(0.975, e->df_r);
    /* stored results: r(estimate), r(se), r(t), r(p), r(df) */
    { char bb[40];
      snprintf(bb,sizeof bb,"%.17g",est); mac_set(&c->ip->rret,"r(estimate)",bb);
      snprintf(bb,sizeof bb,"%.17g",se);  mac_set(&c->ip->rret,"r(se)",bb);
      snprintf(bb,sizeof bb,"%.17g",t);   mac_set(&c->ip->rret, e->use_z ? "r(z)" : "r(t)",bb);
      snprintf(bb,sizeof bb,"%.17g",pv);  mac_set(&c->ip->rret,"r(p)",bb);
      if(!e->use_z){ snprintf(bb,sizeof bb,"%d",e->df_r); mac_set(&c->ip->rret,"r(df)",bb); } }
    printf("\n[1]  %s\n\n", c->varlist);
    printf("------------------------------------------------------------------------------\n");
    printf("%12s |   Estimate  Std. error      %c p-value   lower 95%%   upper 95%%\n",e->depvar, e->use_z ? 'z' : 't');
    printf("-------------+----------------------------------------------------------------\n");
    printf("       [1]   | %10s  %10s %7.2f %5.3f   %10s  %10s\n", gfit(est,9), gfit(se,9), t, pv, gfit(est-tcrit*se,9), gfit(est+tcrit*se,9));
    printf("------------------------------------------------------------------------------\n");
    free(L); free(VL);
    return 0;
}

/* ---- xtreg ------------------------------------------------------------- */
/* xtreg y x1 x2 ... [if] [in], fe [vce(robust|cluster var)]
 *
 * Fixed-effects (within) estimator.  Requires xtset to identify the panel
 * variable.  Method:
 *   1. Resolve depvar + regressors via tsop_expand_varlist (TS ops work).
 *   2. Listwise-delete missing y or X.
 *   3. Within-transform: subtract panel mean of y and each X.
 *   4. OLS on the demeaned data, no constant.
 *   5. Effective df: N - n_groups - K (lose one df per panel for FE).
 *   6. Report R-within (this regression), R-between, R-overall, plus the
 *      panel diagnostics Stata users expect.
 *
 * The intercept Stata reports as _cons is the average of the fixed
 * effects, computed as y_bar_overall - x_bar_overall' * beta_hat.  Its
 * SE in the strictly correct LSDV-equivalent sense involves variance
 * propagation through the panel means.  We compute the point estimate
 * but report SE=0 for v1 — to be revisited.  (For inference on _cons,
 * users wanting strict accuracy should run `regress y x i.panel`.)
 *
 * Standard errors:
 *   classical (default): σ²·(X_w' X_w)^{-1}, σ² = RSS/(N - n_groups - K)
 *   vce(robust):         HC1 sandwich on the within-transformed data
 *   vce(cluster v):      cluster-robust on the within-transformed data
 *
 * (Stata defaults `vce(robust)` to cluster-by-panel; we keep HC1 for v1
 * and let users explicitly cluster.) */
int do_xtreg(Cmd *c)
{
    if(!c->varlist[0]){ fprintf(stderr,"xtreg: depvar and regressors required\n"); return 198; }

    /* Require xtset with a panel variable. */
    if(c->f->ts_panel < 0){
        fprintf(stderr,"xtreg: panel variable not set; use xtset first\n");
        return 459;
    }

    /* Estimator selection: fe (within), be (between), re (random
     * effects, FGLS).  With none of them it is re, as in Stata.  (Until
     * v1.6.78 it was fe: `xtreg y x' printed the within estimates where
     * Stata prints the random-effects ones.) */
    bool mode_be = opt_present(c->options,"be");
    bool mode_re = opt_present(c->options,"re");
    bool mode_fe = opt_present(c->options,"fe");
    if((int)mode_be + (int)mode_re + (int)mode_fe > 1){
        fprintf(stderr,"xtreg: choose one of fe, re and be\n");
        return 198;
    }
    if(!mode_be && !mode_fe) mode_re = true;

    SeKind se_kind = SE_CLASSICAL;
    char clvar[33]="";
    if(opt_value(c->options,"cluster",clvar,sizeof clvar)){ se_kind=SE_CLUSTER; }
    else if(opt_present(c->options,"robust")||opt_present(c->options,"vce")){
        char vce[64]=""; opt_value(c->options,"vce",vce,sizeof vce);
        if(vce[0]==0 || !strcmp(vce,"robust") || !strcmp(vce,"hc1")) se_kind=SE_ROBUST;
        else if(!strncmp(vce,"cluster",7)){ se_kind=SE_CLUSTER;
            char *p=vce+7; while(*p==' ')p++; snprintf(clvar,33,"%s",p); }
        else se_kind=SE_ROBUST;
    }
    /* Stata semantics (since Stata 10): on the within estimator plain
     * HC1 is inconsistent (Stock & Watson, Econometrica 2008), so
     * `robust` PROMOTES to vce(cluster panelvar).  Before v1.6.33 tea
     * computed the inconsistent HC1 here — different number than Stata
     * for the same command line (Bug 39). */
    if(se_kind == SE_ROBUST && c->f->ts_panel >= 0){
        se_kind = SE_CLUSTER;
        snprintf(clvar, sizeof clvar, "%s", c->f->vars[c->f->ts_panel].name);
    }

    /* Split varlist into depvar + regressor list (paren-aware first token). */
    char vlist[2048]; snprintf(vlist, sizeof vlist, "%s", c->varlist);
    char *sp=NULL; char *dep=strtok_r(vlist," \t",&sp);
    if(!dep){ fprintf(stderr,"xtreg: depvar required\n"); return 198; }
    char xspec[2048]=""; char *rest=strtok_r(NULL,"",&sp);
    if(rest) snprintf(xspec, sizeof xspec, "%s", rest);

    /* Resolve via the shared TS-op expander (works for L.y, L(1/2).x, etc). */
    int *dep_idx = NULL; int n_temps = 0; const char *vlerr = NULL;
    int n_dep = tsop_expand_varlist(c->f, dep, &dep_idx, &n_temps, &vlerr);
    if(n_dep < 0){
        fprintf(stderr,"xtreg: %s\n", vlerr ? vlerr : "depvar not found");
        return 198;
    }
    if(n_dep != 1){
        fprintf(stderr,"xtreg: depvar must resolve to one variable\n");
        free(dep_idx); tsop_drop_temps(c->f, n_temps);
        return 198;
    }
    int yi = dep_idx[0];
    free(dep_idx);

    int *xi = NULL; int nx = 0; int xtemps = 0;
    if(xspec[0]){
        nx = tsop_expand_varlist(c->f, xspec, &xi, &xtemps, &vlerr);
        if(nx < 0){
            fprintf(stderr,"xtreg: %s\n", vlerr ? vlerr : "regressors not found");
            tsop_drop_temps(c->f, n_temps);
            return 198;
        }
        n_temps += xtemps;
    }
    if(nx < 1){
        fprintf(stderr,"xtreg: at least one regressor required\n");
        free(xi); tsop_drop_temps(c->f, n_temps); return 198;
    }

    /* Build the design (no constant — within transform absorbs it). */
    Design D;
    const char *err = NULL;
    if(build_design(c->f, yi, xi, nx, c->ifexp[0]?c->ifexp:NULL,
                    c->in_lo, c->in_hi, c->wexp[0]?c->wexp:NULL, c->wtype,
                    /*add_cons=*/false, &D, &err)){
        fprintf(stderr,"xtreg: %s\n", err?err:"build failed");
        free(xi); tsop_drop_temps(c->f, n_temps); return 198;
    }
    free(xi);

    /* Identify the panel id of each kept row.  We hash strings into the
     * same double key the eval module uses (so behaviour is consistent
     * across xtset/L.x). */
    Variable *pv = &c->f->vars[c->f->ts_panel];
    bool pv_str = (pv->type == VT_STR);
    double *pid = malloc(D.N * sizeof(double));
    {
        long row = 0;
        for(size_t i=0; i<D.nobs_full; i++){
            if(!D.used[i]) continue;
            if(pv_str){
                const char *s = pv->str[i] ? pv->str[i] : "";
                /* 64 bits on every platform: unsigned long is 32 in the
                 * WebAssembly build, where the hash was cut short */
                unsigned long long h = 1469598103934665603ULL;
                for(; *s; s++){ h ^= (unsigned char)*s; h *= 1099511628211ULL; }
                pid[row] = (double)(h & 0x1fffffffffffffULL);
            } else {
                pid[row] = pv->num[i];
            }
            row++;
        }
    }

    /* Group rows by panel id: each group is a contiguous slice in
     * row-order (xtset has already sorted by panel/time, and the survivors
     * preserve that order via D.used).  Compute panel means of y and each
     * X in one pass. */
    typedef struct { long first, last; long count;
                     double ybar; double *xbar; } Group;
    Group *grps = malloc(D.N * sizeof *grps);  /* upper bound */
    long G = 0;
    {
        long start = 0;
        while(start < D.N){
            long end = start;
            while(end+1 < D.N && pid[end+1] == pid[start]) end++;
            grps[G].first = start;
            grps[G].last  = end;
            grps[G].count = end - start + 1;
            grps[G].xbar  = calloc(D.K, sizeof(double));
            double ys = 0;
            for(long i=start; i<=end; i++) ys += D.y[i];
            grps[G].ybar = ys / grps[G].count;
            for(int j=0; j<D.K; j++){
                double xs = 0;
                for(long i=start; i<=end; i++) xs += D.X[(size_t)j*D.N + i];
                grps[G].xbar[j] = xs / grps[G].count;
            }
            G++;
            start = end + 1;
        }
    }

    if(G < 2){
        fprintf(stderr,"xtreg: need at least 2 panels\n");
        for(long g=0; g<G; g++) free(grps[g].xbar);
        free(grps); free(pid);
        free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
        tsop_drop_temps(c->f, n_temps); return 198;
    }
    long K_slopes = D.K;
    long df_r = D.N - G - K_slopes;     /* set again below, once the omitted regressors are known */
    if(D.N - G <= 0){
        fprintf(stderr,"xtreg: too few obs (%ld) for %ld panels and %ld regressors\n",
                D.N, G, K_slopes);
        for(long g=0; g<G; g++) free(grps[g].xbar);
        free(grps); free(pid);
        free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
        tsop_drop_temps(c->f, n_temps); return 198;
    }

    /* ===== between-effects branch =====
     *
     * Collapse to G panel means and run OLS on those.  Each panel
     * contributes one observation: (ȳ_i, x̄_i,1, ..., x̄_i,K).  The model
     * is:  ȳ_i = α + Σ β_k x̄_i,k + u_i  where var(u_i) = σ²_u + σ²_e/T_i.
     *
     * v1.0 uses simple OLS on the panel means without the T_i correction
     * (which would be WLS using 1/T_i weights or a Swamy-Arora-style
     * variance adjustment).  This matches Stata's xtreg, be default.
     *
     * Output: K_slopes coefficients (incl. _cons) with classical OLS SEs
     * computed on G obs and σ²_be = RSS/(G - K_slopes).
     */
    if(mode_be){
        long G_obs = G;
        int K_orig = (int)D.K;
        int K = K_orig + 1;       /* add _cons column */
        long df_be = G_obs - K;
        if(df_be <= 0){
            fprintf(stderr,"xtreg, be: too few panels (%ld) for %d regressors\n",
                    G_obs, K);
            for(long g=0; g<G; g++) free(grps[g].xbar);
            free(grps); free(pid);
            free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
            tsop_drop_temps(c->f, n_temps); return 198;
        }
        /* Build G_obs × K matrix of panel means (column-major).  Last
         * column is _cons (all 1s). */
        double *Xb = malloc((size_t)G_obs * K * sizeof(double));
        double *yb = malloc(G_obs * sizeof(double));
        for(long g = 0; g < G_obs; g++){
            yb[g] = grps[g].ybar;
            for(int j = 0; j < K_orig; j++)
                Xb[(size_t)j * G_obs + g] = grps[g].xbar[j];
            Xb[(size_t)K_orig * G_obs + g] = 1.0;
        }
        /* OLS solve via dgels. */
        double *Xc = malloc((size_t)G_obs * K * sizeof(double));
        double *yc = malloc(G_obs * sizeof(double));
        memcpy(Xc, Xb, (size_t)G_obs * K * sizeof(double));
        memcpy(yc, yb, G_obs * sizeof(double));
        int info = LAPACKE_dgels(LAPACK_COL_MAJOR, 'N', G_obs, K, 1, Xc, G_obs, yc, G_obs);
        if(info){
            fprintf(stderr,"xtreg, be: solve failed (info=%d)\n", info);
            free(Xb); free(yb); free(Xc); free(yc);
            for(long g=0; g<G; g++) free(grps[g].xbar);
            free(grps); free(pid);
            free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
            tsop_drop_temps(c->f, n_temps); return 198;
        }
        double *bvec = malloc(K * sizeof(double));
        memcpy(bvec, yc, K * sizeof(double));
        free(Xc); free(yc);

        /* RSS and σ²_be = RSS / (G_obs - K). */
        double rss_be = 0;
        for(long g = 0; g < G_obs; g++){
            double xb_g = 0;
            for(int j = 0; j < K; j++) xb_g += Xb[(size_t)j*G_obs + g] * bvec[j];
            double e = yb[g] - xb_g;
            rss_be += e * e;
        }
        double sigma2_be = rss_be / df_be;
        /* TSS for R²_be */
        double ybar_be = 0;
        for(long g = 0; g < G_obs; g++) ybar_be += yb[g];
        ybar_be /= G_obs;
        double tss_be = 0;
        for(long g = 0; g < G_obs; g++){
            double d = yb[g] - ybar_be;
            tss_be += d * d;
        }
        rss_be = tea_snap_rss(rss_be, tss_be);
        double sigma2_be_s = rss_be / df_be; sigma2_be = sigma2_be_s;
        double r2_be = (tss_be > 0) ? 1.0 - rss_be / tss_be : 0;

        /* V = σ²_be (X̄'X̄)^{-1} via Cholesky. */
        double *XtX = malloc((size_t)K*K*sizeof(double));
        for(int i = 0; i < K; i++) for(int jj = 0; jj < K; jj++){
            double s = 0;
            for(long n = 0; n < G_obs; n++) s += Xb[(size_t)i*G_obs + n] * Xb[(size_t)jj*G_obs + n];
            XtX[(size_t)jj*K + i] = s;
        }
        double *V_be = malloc((size_t)K*K*sizeof(double));
        memcpy(V_be, XtX, (size_t)K*K*sizeof(double));
        int inv_rc = LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', K, V_be, K);
        if(inv_rc == 0) inv_rc = LAPACKE_dpotri(LAPACK_COL_MAJOR, 'U', K, V_be, K);
        if(inv_rc){
            fprintf(stderr,"xtreg, be: (X̄'X̄) singular\n");
            free(Xb); free(yb); free(bvec); free(XtX); free(V_be);
            for(long g=0; g<G; g++) free(grps[g].xbar);
            free(grps); free(pid);
            free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
            tsop_drop_temps(c->f, n_temps); return 198;
        }
        for(int i = 0; i < K; i++) for(int jj = i+1; jj < K; jj++)
            V_be[(size_t)i*K + jj] = V_be[(size_t)jj*K + i];
        for(long k = 0; k < (long)K*K; k++) V_be[k] *= sigma2_be;

        /* Stash an Estimates and print. */
        Estimates *e = est_new();
        snprintf(e->cmd, sizeof e->cmd, "xtreg");
        snprintf(e->depvar, sizeof e->depvar, "%s", c->f->vars[yi].name);
        e->K = K;
        e->xnames = malloc(K * sizeof *e->xnames);
        for(int j = 0; j < K_orig; j++)
            memcpy(e->xnames[j], D.xnames[j], 33);
        snprintf(e->xnames[K_orig], 33, "%s", "_cons");
        e->omitted = calloc(K, sizeof(int));
        e->b = bvec;
        e->V = V_be;
        e->N = D.N;
        e->df_r = (int)df_be;
        e->df_m = K - 1;     /* assume intercept */
        e->has_cons = 1;
        e->r2_b = r2_be;     /* between R² */
        e->r2 = r2_be;
        e->rmse = sqrt(sigma2_be);
        e->sigma2 = sigma2_be;
        e->n_groups = G_obs;
        e->se_kind = SE_CLASSICAL;
        e->nobs_at_fit = D.nobs_full;
        e->used = D.used; D.used = NULL;
        snprintf(e->fitted_frame, sizeof e->fitted_frame, "%s", c->f->name);

        est_free(c->ws->last_est);
        c->ws->last_est = e;

        if(!c->quiet){
            printf("\n");
            printf("Panel regression, between (on panel means)      Observations    = %8ld\n", D.N);
            printf("Panel variable: %-32sPanels          = %8ld\n", c->f->vars[c->f->ts_panel].name, G_obs);
            printf("                                                R-sq (between)  = %8.4f\n", r2_be);
            printf("                                                Root MSE        = %8.4f\n", e->rmse);
            printf("\n");
            printf("------------------------------------------------------------------------------\n");
            printf("%12s |   Estimate  Std. error      t p-value   lower 95%%   upper 95%%\n", e->depvar);
            printf("-------------+----------------------------------------------------------------\n");
            double tcrit = tea_invttail(df_be, 0.025);
            for(int k = 0; k < K; k++){
                double v = V_be[(size_t)k*K + k];
                double se = v > 0 ? sqrt(v) : 0;
                double t = se > 0 ? bvec[k]/se : 0;
                double pv_be = se > 0 ? tea_pval_t(t, df_be) : 1.0;
                double lo = bvec[k] - tcrit*se;
                double hi = bvec[k] + tcrit*se;
                printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", e->xnames[k], gfit(bvec[k],9), gfit(se,9), t, pv_be, gfit(lo,9), gfit(hi,9));
            }
            printf("------------------------------------------------------------------------------\n");
        }

        /* macros */
        char bb[32];
        snprintf(bb,sizeof bb,"%ld",D.N); mac_set(&c->ip->rret,"e(N)",bb);
        snprintf(bb,sizeof bb,"%ld",G_obs); mac_set(&c->ip->rret,"e(N_g)",bb);
        snprintf(bb,sizeof bb,"%.17g",r2_be); mac_set(&c->ip->rret,"e(r2_b)",bb);
        snprintf(bb,sizeof bb,"%.17g",r2_be); mac_set(&c->ip->rret,"e(r2)",bb);
        snprintf(bb,sizeof bb,"%.17g",e->rmse); mac_set(&c->ip->rret,"e(rmse)",bb);
        snprintf(bb,sizeof bb,"%d",e->df_m); mac_set(&c->ip->rret,"e(df_m)",bb);
        snprintf(bb,sizeof bb,"%d",e->df_r); mac_set(&c->ip->rret,"e(df_r)",bb);
        if(e->df_m > 0 && e->df_r > 0 && r2_be < 1){
            double Fb = (r2_be / e->df_m) / ((1.0 - r2_be) / e->df_r);
            snprintf(bb,sizeof bb,"%.17g",Fb); mac_set(&c->ip->rret,"e(F)",bb);
        }
        {
            long tmn = 0, tmx = 0, tsum = 0, gg = 0;
            for(long g=0; g<G; g++){ long cnt = grps[g].count; if(cnt <= 0) continue;
                if(!gg || cnt < tmn) tmn = cnt;
                if(!gg || cnt > tmx) tmx = cnt;
                tsum += cnt; gg++; }
            if(gg){
                snprintf(bb,sizeof bb,"%ld",tmn); mac_set(&c->ip->rret,"e(g_min)",bb);
                snprintf(bb,sizeof bb,"%.17g",(double)tsum/gg); mac_set(&c->ip->rret,"e(g_avg)",bb);
                snprintf(bb,sizeof bb,"%ld",tmx); mac_set(&c->ip->rret,"e(g_max)",bb);
            }
        }
        store_coef_macros(e, &c->ip->rret);

        free(Xb); free(yb); free(XtX);
        for(long g=0; g<G; g++) free(grps[g].xbar);
        free(grps); free(pid);
        free(D.y); free(D.X); free(D.w); free(D.xnames);
        tsop_drop_temps(c->f, n_temps);
        return 0;
    }
    /* ===== end between-effects branch ===== */

    /* Within-transform y and X.  Keep originals: we need them later for
     * R-between (regression on panel means) and R-overall (correlation
     * of fitted vs actual on un-transformed data). */
    double *yw = malloc(D.N * sizeof(double));
    double *Xw = malloc((size_t)D.N * D.K * sizeof(double));
    for(long g=0; g<G; g++){
        for(long i=grps[g].first; i<=grps[g].last; i++){
            yw[i] = D.y[i] - grps[g].ybar;
            for(int j=0; j<D.K; j++)
                Xw[(size_t)j*D.N + i] = D.X[(size_t)j*D.N + i] - grps[g].xbar[j];
        }
    }

    /* OLS on the within-transformed data. */
    double *b = calloc(D.K, sizeof(double));
    double *resid = malloc(D.N * sizeof(double));
    int *omitted = calloc(D.K, sizeof(int));
    int rank = 0;
    int rc = ols_solve_drop(Xw, yw, D.N, D.K, b, resid, omitted, &rank);
    if(rc){
        fprintf(stderr,"xtreg: numerical solve failed (LAPACK info=%d)\n", rc);
        free(yw); free(Xw); free(b); free(resid); free(omitted);
        for(long g=0; g<G; g++) free(grps[g].xbar);
        free(grps); free(pid);
        free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
        tsop_drop_temps(c->f, n_temps); return 198;
    }
    int Kr = 0; for(int j=0; j<D.K; j++) if(!omitted[j]) Kr++;
    /* The residual degrees of freedom count the regressors that are in
     * the within regression, not the ones it omitted.  (Until v1.6.79
     * every regressor listed was counted: a variable that does not vary
     * within panels, omitted from xtreg, fe, still took a degree of
     * freedom, so sigma_e, the standard errors and F moved when it was
     * added; and under xtreg, re, where such variables are the point,
     * sigma_e and with it theta and every coefficient were slightly
     * off.) */
    df_r = D.N - G - Kr;
    if(df_r <= 0){
        fprintf(stderr,"xtreg: too few obs (%ld) for %ld panels and %d regressors\n", D.N, G, Kr);
        free(yw); free(Xw); free(b); free(resid); free(omitted);
        for(long g=0; g<G; g++) free(grps[g].xbar);
        free(grps); free(pid);
        free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
        tsop_drop_temps(c->f, n_temps); return 2001;
    }

    /* RSS and TSS on the within-transformed data → R-within. */
    double rss_w = 0; for(long i=0; i<D.N; i++) rss_w += resid[i]*resid[i];
    double tss_w = 0; for(long i=0; i<D.N; i++) tss_w += yw[i]*yw[i];
    rss_w = tea_snap_rss(rss_w, tss_w);   /* backend-independent zero */
    if(rss_w == 0){
        for(long i=0;i<D.N;i++) resid[i]=0;   /* keeps sandwich SEs exact */
        double bmax=0; for(int j=0;j<D.K;j++){ double a=fabs(b[j]); if(a>bmax) bmax=a; }
        for(int j=0;j<D.K;j++) if(fabs(b[j]) < 1e-8*bmax) b[j]=0;
    }
    double r2_w = tss_w > 0 ? 1 - rss_w/tss_w : 0;
    double sigma_e2 = rss_w / df_r;
    double sigma_e = sqrt(sigma_e2);

    /* Variance of beta_hat.  Sandwich variants reuse the existing helpers,
     * with their finite-sample corrections.  For classical, we scale by
     * sigma_e2 — but build's df-correction was based on N-K, not
     * N-G-K, so we recompute. */
    double *V = NULL;
    long n_cluster_groups = 0;
    long *cid = NULL;
    if(se_kind == SE_CLUSTER){
        int cvi = var_find(c->f, clvar);
        if(cvi < 0){
            fprintf(stderr,"xtreg: cluster var %s not found\n", clvar);
            free(yw); free(Xw); free(b); free(resid); free(omitted);
            for(long g=0; g<G; g++) free(grps[g].xbar);
            free(grps); free(pid);
            free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
            tsop_drop_temps(c->f, n_temps); return 111;
        }
        cid = malloc(D.N * sizeof(long));
        Variable *cv = &c->f->vars[cvi];
        double *seen_d = NULL; char **seen_s = NULL;
        long row = 0;
        for(size_t i=0; i<D.nobs_full; i++){
            if(!D.used[i]) continue;
            long g=-1;
            if(cv->type == VT_NUM){ double v=cv->num[i];
                for(long k=0; k<n_cluster_groups; k++) if(seen_d[k]==v){ g=k; break; }
                if(g<0){ seen_d = realloc(seen_d,(n_cluster_groups+1)*sizeof(double));
                         seen_d[n_cluster_groups]=v; g=n_cluster_groups++; }
            } else { const char *v=cv->str[i] ? cv->str[i] : "";
                for(long k=0; k<n_cluster_groups; k++) if(!strcmp(seen_s[k],v)){ g=k; break; }
                if(g<0){ seen_s = realloc(seen_s,(n_cluster_groups+1)*sizeof(char*));
                         seen_s[n_cluster_groups]=strdup(v); g=n_cluster_groups++; }
            }
            cid[row++] = g;
        }
        free(seen_d);
        if(seen_s){ for(long k=0; k<n_cluster_groups; k++) free(seen_s[k]); free(seen_s); }
        /* A panel must lie inside one cluster.  Clustering on the time
         * variable, say, cuts every panel across clusters; that is a
         * different estimator from the one xtreg reports, and areg with
         * absorb() computes it.  (Before v1.6.67 xtreg computed it too,
         * where Stata stops; found on the second comparison run.) */
        for(long g=0; g<G; g++){
            for(long i=grps[g].first; i<=grps[g].last; i++){
                if(cid[i] != cid[grps[g].first]){
                    fprintf(stderr,"xtreg: panels are not nested within clusters (%s varies inside a panel)\n"
                                   "       (for that estimator use  areg y x, absorb(panelvar) vce(cluster %s))\n",
                            clvar, clvar);
                    free(cid);
                    free(yw); free(Xw); free(b); free(resid); free(omitted);
                    for(long g2=0; g2<G; g2++) free(grps[g2].xbar);
                    free(grps); free(pid);
                    free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
                    tsop_drop_temps(c->f, n_temps); return 498;
                }
            }
        }
        V = cluster_V(Xw, D.N, D.K, omitted, resid, cid, n_cluster_groups);
    } else if(se_kind == SE_ROBUST){
        V = robust_V(Xw, D.N, D.K, omitted, resid);
    } else {
        V = compute_XtXinv(Xw, D.N, D.K, omitted);
        for(int k=0; k<D.K*D.K; k++) V[k] *= sigma_e2;
    }

    /* R-between: regress panel means of y on panel means of X.  Simple
     * OLS on G observations.  We add a constant in this auxiliary
     * regression. */
    double r2_b = 0;
    double ss_between = -1;        /* residual sum of squares of that fit */
    int rank_between = 0;          /* and its rank, constant included */
    {
        double *yg = malloc(G * sizeof(double));
        double *Xg = malloc((size_t)G * (D.K+1) * sizeof(double));   /* +1 for constant */
        for(long g=0; g<G; g++){
            yg[g] = grps[g].ybar;
            for(int j=0; j<D.K; j++) Xg[(size_t)j*G + g] = grps[g].xbar[j];
            Xg[(size_t)D.K*G + g] = 1.0;
        }
        if(G > D.K + 1){
            double *bg = calloc(D.K+1, sizeof(double));
            double *eg = malloc(G * sizeof(double));
            int *og = calloc(D.K+1, sizeof(int));
            int rkg=0;
            if(ols_solve_drop(Xg, yg, G, D.K+1, bg, eg, og, &rkg) == 0){
                double ssg=0, tssg=0;
                double ybar_g=0; for(long g=0; g<G; g++) ybar_g += grps[g].ybar; ybar_g /= G;
                for(long g=0; g<G; g++){
                    ssg += eg[g]*eg[g];
                    double d = grps[g].ybar - ybar_g; tssg += d*d;
                }
                r2_b = tssg>0 ? 1 - ssg/tssg : 0;
                /* a between fit that is exact leaves rounding noise in
                 * its residuals; call that zero, so that sigma_u prints
                 * the same on every backend */
                ss_between = (ssg <= 1e-20 * tssg) ? 0.0 : ssg; rank_between = rkg;
            }
            free(bg); free(eg); free(og);
        }
        free(yg); free(Xg);
    }

    /* R-overall and F-test: regress y_actual on Xb_hat (correlation²).
     * Also compute corr(u_i, X_i β) — Stata reports this as
     * "corr(u_i, Xb)". */
    double r2_o = 0, corr_uXb = 0;
    {
        /* fitted xbeta on original (un-transformed) X */
        double *xb = malloc(D.N * sizeof(double));
        for(long i=0; i<D.N; i++){
            double s = 0;
            for(int j=0; j<D.K; j++) if(!omitted[j]) s += D.X[(size_t)j*D.N + i] * b[j];
            xb[i] = s;
        }
        double y_m=0, xb_m=0; for(long i=0;i<D.N;i++){y_m+=D.y[i]; xb_m+=xb[i];}
        y_m/=D.N; xb_m/=D.N;
        double sxy=0, sxx=0, syy=0;
        for(long i=0;i<D.N;i++){
            double dx=xb[i]-xb_m, dy=D.y[i]-y_m;
            sxy+=dx*dy; sxx+=dx*dx; syy+=dy*dy;
        }
        if(sxx>0 && syy>0){ double r = sxy/sqrt(sxx*syy); r2_o = r*r; }
        /* u_i estimate per panel: alpha_i = ybar_i - xbar_i' b */
        double sum_alpha=0;
        double *alpha = malloc(G * sizeof(double));
        for(long g=0; g<G; g++){
            double a = grps[g].ybar;
            for(int j=0; j<D.K; j++) if(!omitted[j]) a -= grps[g].xbar[j] * b[j];
            alpha[g] = a;
            sum_alpha += a;
        }
        double alpha_m = sum_alpha / G;
        /* xbar_i' b averaged at panel level; correlate with alpha_i */
        double xbsum=0;
        double *xbar_b = malloc(G * sizeof(double));
        for(long g=0; g<G; g++){
            double s = 0;
            for(int j=0; j<D.K; j++) if(!omitted[j]) s += grps[g].xbar[j] * b[j];
            xbar_b[g] = s; xbsum += s;
        }
        double xb_m_g = xbsum / G;
        /* corr(u_i, Xb): over the observations — each row carries its
         * panel's effect and its own x_it'b.  (Up to v1.6.67 this was the
         * correlation of the panel effects with the panel means of Xb,
         * one point per panel: -0.1698 on the Grunfeld data where the
         * observation-level figure, the one Stata reports, is -0.1517.) */
        double cvv=0;                 /* panel-level, for R-squared between */
        for(long g=0; g<G; g++){ double dv=xbar_b[g]-xb_m_g; cvv+=dv*dv; }
        (void)alpha_m;
        {
            double su=0, sv=0; long nn=0;
            for(long g=0; g<G; g++)
                for(long i=grps[g].first; i<=grps[g].last; i++){
                    double fit=0;
                    for(int j=0; j<D.K; j++) if(!omitted[j]) fit += D.X[(size_t)j*D.N + i] * b[j];
                    su += alpha[g]; sv += fit; nn++;
                }
            double mu = su/nn, mv = sv/nn, ouv=0, ouu=0, ovv=0;
            for(long g=0; g<G; g++)
                for(long i=grps[g].first; i<=grps[g].last; i++){
                    double fit=0;
                    for(int j=0; j<D.K; j++) if(!omitted[j]) fit += D.X[(size_t)j*D.N + i] * b[j];
                    double du=alpha[g]-mu, dv=fit-mv;
                    ouv+=du*dv; ouu+=du*du; ovv+=dv*dv;
                }
            if(ouu>0 && ovv>0) corr_uXb = ouv / sqrt(ouu*ovv);
        }
        /* R-squared between, for the fixed-effects fit: the squared
         * correlation of the panel means of y with xbar_i'b, b being the
         * within coefficients.  (Before v1.6.67 the R-squared of the
         * between regression was shown here, which belongs to `be`.) */
        {
            double ybg = 0; for(long g=0; g<G; g++) ybg += grps[g].ybar;
            ybg /= G;
            double cyv=0, cyy=0;
            for(long g=0; g<G; g++){
                double dy=grps[g].ybar-ybg, dv=xbar_b[g]-xb_m_g;
                cyv+=dy*dv; cyy+=dy*dy;
            }
            r2_b = (cyy>0 && cvv>0) ? (cyv*cyv)/(cyy*cvv) : 0;
        }
        free(alpha); free(xbar_b); free(xb);
    }

    /* Variance components for the fixed-effects fit: sigma_u is the
     * standard deviation of the fitted panel intercepts (divisor G-1),
     * sigma_e the within residual standard deviation, and rho =
     * sigma_u^2 / (sigma_u^2 + sigma_e^2).  The random-effects branch
     * replaces sigma_u by the Swamy-Arora estimate.  (Before v1.6.67
     * sigma_e^2/T was subtracted from the variance of the intercepts
     * here, which is neither.) */
    double sigma_u = 0, rho = 0;
    {
        double sum_alpha = 0, sumT = 0;
        double *alpha = malloc(G * sizeof(double));
        for(long g=0; g<G; g++){
            double a = grps[g].ybar;
            for(int j=0; j<D.K; j++) if(!omitted[j]) a -= grps[g].xbar[j] * b[j];
            alpha[g] = a;
            sum_alpha += a; sumT += grps[g].count;
        }
        double abar = sum_alpha / G;
        double svar = 0, ascale = 0;
        for(long g=0; g<G; g++){ double d = alpha[g]-abar; svar += d*d;
                                 ascale += alpha[g]*alpha[g]; }
        svar /= (G > 1 ? G - 1 : 1);
        ascale /= G;
        /* identical panel intercepts: variance is FP noise, snap to 0 so
         * sigma_u/rho print identically on every backend */
        if(svar < 1e-24 * ascale + 1e-30) svar = 0;
        (void)sumT;
        sigma_u = svar > 0 ? sqrt(svar) : 0;
        rho = (sigma_u*sigma_u + sigma_e*sigma_e > 0)
              ? sigma_u*sigma_u / (sigma_u*sigma_u + sigma_e*sigma_e) : 0;
        free(alpha);
    }

    /* Model F: classical = (R²_w/dfm) / ((1-R²_w)/df_r) when has_cons-like
     * structure; for the within model the constant is absorbed so use the
     * within R². */
    int df_m = Kr;
    double F=0, F_p=1;
    if(rss_w == 0){
        F = INFINITY; F_p = 0.0;     /* perfect within fit: deterministic inf */
    } else if(se_kind == SE_CLASSICAL){
        F = (r2_w/df_m) / ((1 - r2_w)/(double)df_r);
        F_p = tea_pval_f(F, df_m, df_r);
    } else {
        /* Wald F for sandwich variants: b' V^{-1} b / dfm */
        double *bs = malloc(Kr * sizeof(double));
        double *Vs = malloc((size_t)Kr * Kr * sizeof(double));
        /* one entry a regressor (this was int[64] on the stack, written
         * past its end by a model with more than 64 regressors, country
         * trends for one) */
        int *idx_map = malloc((size_t)(D.K > 0 ? D.K : 1) * sizeof(int)); int sn=0;
        for(int j=0; j<D.K; j++) if(!omitted[j]) idx_map[sn++] = j;
        for(int i=0;i<sn;i++){ bs[i]=b[idx_map[i]];
            for(int j=0;j<sn;j++) Vs[(size_t)i*sn+j] = V[(size_t)idx_map[i]*D.K + idx_map[j]]; }
        mat_inv_sym(Vs, sn);
        double q=0;
        for(int i=0;i<sn;i++) for(int j=0;j<sn;j++) q += bs[i]*Vs[(size_t)i*sn+j]*bs[j];
        F = q/sn; df_m = sn;
        F_p = tea_pval_f(F, df_m, df_r);
        free(bs); free(Vs); free(idx_map);
    }

    /* F-test that all u_i = 0: this compares the FE within model to a
     * pooled model.  Use the standard F = (RSS_p - RSS_w)/((G-1)) /
     * (RSS_w/(N-G-K)).  RSS_p is the pooled-OLS residual sum of squares
     * on the same y,X (with constant). */
    double F_u = 0, F_u_p = 1;
    {
        /* pooled OLS with constant for RSS_p */
        long Kp = D.K + 1;
        double *Xp = malloc((size_t)D.N * Kp * sizeof(double));
        for(int j=0; j<D.K; j++)
            memcpy(Xp + (size_t)j*D.N, D.X + (size_t)j*D.N, D.N*sizeof(double));
        for(long i=0; i<D.N; i++) Xp[(size_t)D.K*D.N + i] = 1.0;
        double *bp = calloc(Kp, sizeof(double));
        double *ep = malloc(D.N * sizeof(double));
        int *op = calloc(Kp, sizeof(int)); int rkp=0;
        if(ols_solve_drop(Xp, D.y, D.N, Kp, bp, ep, op, &rkp) == 0){
            double rss_p=0; for(long i=0;i<D.N;i++) rss_p += ep[i]*ep[i];
            if(rss_w > 0 && G > 1){
                F_u = ((rss_p - rss_w) / (double)(G - 1)) / (rss_w / (double)df_r);
                if(F_u < 0) F_u = 0;
                F_u_p = tea_pval_f(F_u, G-1, df_r);
            }
        }
        free(Xp); free(bp); free(ep); free(op);
    }

    /* T_min, T_max, T_avg */
    long T_min = grps[0].count, T_max = grps[0].count;
    double Tsum = 0;
    for(long g=0; g<G; g++){
        if(grps[g].count < T_min) T_min = grps[g].count;
        if(grps[g].count > T_max) T_max = grps[g].count;
        Tsum += grps[g].count;
    }
    double T_avg = Tsum / G;

    /* --- Output variables: default to FE, overridden by RE branch below. */
    int K_out = D.K;
    double *b_out = b;
    double *V_out = V;
    int *omitted_out = omitted;
    char (*xnames_out)[33] = NULL;
    {
        xnames_out = malloc(D.K * sizeof *xnames_out);
        memcpy(xnames_out, D.xnames, D.K * sizeof *xnames_out);
    }
    int df_r_out = (int)df_r;
    int df_m_out = df_m;
    /* fixed effects with robust or clustered standard errors: tests and
     * intervals use (clusters - 1) degrees of freedom.  vce(robust)
     * clusters on the panel. */
    long infer_clusters = se_kind == SE_CLUSTER ? n_cluster_groups : se_kind == SE_ROBUST ? G : 0;
    if(!mode_re && !mode_be && infer_clusters > 1){
        df_r_out = (int)(infer_clusters - 1);
        /* the model F is the Wald statistic of the variance that is
         * posted, the one whose finite-sample factor counts the constant
         * ((N-1)/(N-K-1)).  F above came from the within regression,
         * whose factor does not ((N-1)/(N-K)); the ratio of the two puts
         * it right, so that e(F) is what `test' of all the slopes gives:
         * 28.3096, not 28.4533, on Grunfeld (run 5; one, two and three
         * slopes). */
        if(isfinite(F) && df_m > 0 && D.N - df_m > 0){
            F *= (double)(D.N - df_m - 1) / (double)(D.N - df_m);
            F_p = tea_pval_f(F, df_m, (double)df_r_out);
        }
    }
    double r2_w_out = r2_w;
    double r2_b_out = r2_b;
    double r2_o_out = r2_o;
    double F_out = F, F_p_out = F_p;
    double sigma2_out = sigma_e2;
    double theta_min = 0, theta_max = 0, theta_avg = 0;
    double theta_p5 = 0, theta_p50 = 0, theta_p95 = 0;
    int has_cons_out = 0;

    /* ===== Random Effects (Swamy-Arora variant) =====
     *
     * Model: y_it = α_i + x_it' β + ε_it, with α_i ~ (0, σ_u²) iid and
     *        α_i ⊥ x_it (the RE assumption).
     *
     * Feasible GLS via quasi-demeaning:
     *   y*_it  = y_it - θ_i · ȳ_i
     *   x*_it  = x_it - θ_i · x̄_i
     *   c*_i   = 1 - θ_i        (the quasi-demeaned constant column)
     *   θ_i    = 1 - σ_e / √(T_i · σ_u² + σ_e²)
     *
     * OLS on (y*, X*, c*) gives β̂_RE.  σ_e² is taken from the within
     * regression (already computed above); σ_u² is computed from the
     * variance components above (max(0, var(α_i) - σ_e²/T̄)).
     *
     * For balanced panels θ is the same across i.  For unbalanced it
     * varies, and we report min/avg/max θ in the header. */
    if(mode_re){
        int K_re = D.K + 1;

        /* Swamy-Arora variance of the panel effect:
         *     sigma_u^2 = max(0, s_b^2 - sigma_e^2 / T),
         * s_b^2 the residual variance of the between regression (panel
         * means on panel means, G - K degrees of freedom) and T the
         * harmonic mean of the panel lengths.  sigma_e^2 is the within
         * estimate.  Before v1.6.66 the variance of the fitted fixed
         * effects stood in for s_b^2, which is a different estimator and
         * put the coefficients off in the fifth digit. */
        if(ss_between >= 0 && G > rank_between){
            double sb2 = ss_between / (double)(G - rank_between);
            double hsum = 0;
            for(long g=0; g<G; g++) hsum += 1.0 / (double)grps[g].count;
            double Th = (double)G / hsum;
            double su2 = sb2 - sigma_e2 / Th;
            sigma_u = su2 > 0 ? sqrt(su2) : 0;
            rho = (sigma_u*sigma_u + sigma_e*sigma_e > 0)
                  ? sigma_u*sigma_u / (sigma_u*sigma_u + sigma_e*sigma_e) : 0;
        }

        /* theta per panel from sigma_u and sigma_e */
        double *theta = malloc(G * sizeof(double));
        theta_min = 1; theta_max = 0; double theta_sum = 0;
        for(long g=0; g<G; g++){
            double denom2 = (double)grps[g].count * sigma_u*sigma_u + sigma_e*sigma_e;
            theta[g] = denom2 > 0 ? 1.0 - sigma_e / sqrt(denom2) : 0.0;
            if(theta[g] < theta_min) theta_min = theta[g];
            if(theta[g] > theta_max) theta_max = theta[g];
            theta_sum += theta[g];
        }
        theta_avg = theta_sum / G;
        {   /* percentiles of theta over the panels, by the one rule every
             * percentile in tea follows (see pctile_sorted in commands.c) */
            double *ts = malloc((size_t)G * sizeof(double));
            memcpy(ts, theta, (size_t)G * sizeof(double));
            for(long a=1; a<G; a++){ double x = ts[a]; long b2 = a;
                while(b2 > 0 && ts[b2-1] > x){ ts[b2] = ts[b2-1]; b2--; } ts[b2] = x; }
            const double pp[3] = {5, 50, 95}; double *out[3] = {&theta_p5, &theta_p50, &theta_p95};
            for(int q=0; q<3; q++){
                double P = (double)G * pp[q] / 100.0;
                long k = (long)floor(P);
                if(k >= G) *out[q] = ts[G-1];
                else if(fabs(P - (double)k) < 1e-9 && k >= 1) *out[q] = 0.5*(ts[k-1] + ts[k]);
                else *out[q] = ts[k];
            }
            free(ts);
        }

        /* Build quasi-demeaned (y*, X*) with an explicit constant column. */
        double *y_re = malloc(D.N * sizeof(double));
        double *X_re = malloc((size_t)D.N * K_re * sizeof(double));
        for(long g=0; g<G; g++){
            double th = theta[g];
            for(long i=grps[g].first; i<=grps[g].last; i++){
                y_re[i] = D.y[i] - th * grps[g].ybar;
                for(int j=0; j<D.K; j++)
                    X_re[(size_t)j*D.N + i] = D.X[(size_t)j*D.N + i] - th * grps[g].xbar[j];
                X_re[(size_t)D.K*D.N + i] = 1.0 - th;
            }
        }

        /* OLS on quasi-demeaned data. */
        double *b_re = calloc(K_re, sizeof(double));
        double *resid_re = malloc(D.N * sizeof(double));
        int *omitted_re = calloc(K_re, sizeof(int));
        int rank_re = 0;
        int rc_re = ols_solve_drop_p(X_re, y_re, D.N, K_re, b_re, resid_re, omitted_re, &rank_re, D.K, 0);
        if(rc_re){
            fprintf(stderr,"xtreg, re: numerical solve failed (LAPACK info=%d)\n", rc_re);
            free(theta); free(y_re); free(X_re); free(b_re); free(resid_re); free(omitted_re);
            free(xnames_out); free(b); free(V); free(omitted);
            for(long g=0; g<G; g++) free(grps[g].xbar);
            free(grps); free(pid); free(yw); free(Xw); free(resid); free(cid);
            free(D.y); free(D.X); free(D.w); free(D.xnames); free(D.used);
            tsop_drop_temps(c->f, n_temps); return 198;
        }

        /* Residual variance for RE (df = N - K - 1, no -G correction). */
        double rss_re = 0, tss_re = 0;
        for(long i=0; i<D.N; i++) rss_re += resid_re[i]*resid_re[i];
        for(long i=0; i<D.N; i++) tss_re += y_re[i]*y_re[i];
        rss_re = tea_snap_rss(rss_re, tss_re);   /* backend-independent zero */
        if(rss_re == 0){
            for(long i=0; i<D.N; i++) resid_re[i]=0;   /* exact sandwich too */
            double bmax=0; for(int j=0;j<K_re;j++){ double a=fabs(b_re[j]); if(a>bmax) bmax=a; }
            for(int j=0;j<K_re;j++) if(fabs(b_re[j]) < 1e-8*bmax) b_re[j]=0;
        }
        int df_r_re = (int)(D.N - K_re);
        double sigma_re2 = df_r_re > 0 ? rss_re / df_r_re : 0;

        /* Variance matrix according to vce selection. */
        double *V_re = NULL;
        if(se_kind == SE_CLUSTER && cid){
            V_re = cluster_V(X_re, D.N, K_re, omitted_re, resid_re, cid, n_cluster_groups);
        } else if(se_kind == SE_ROBUST){
            V_re = robust_V(X_re, D.N, K_re, omitted_re, resid_re);
        } else {
            V_re = compute_XtXinv(X_re, D.N, K_re, omitted_re);
            for(long k=0; k<(long)K_re*K_re; k++) V_re[k] *= sigma_re2;
        }

        /* RE-specific R² values (apply β̂_RE on differently-transformed data). */
        double r2_o_re = 0, r2_w_re = 0, r2_b_re = 0;
        double cons_re = b_re[D.K];
        /* R-overall */
        {
            double *xb = malloc(D.N * sizeof(double));
            for(long i=0; i<D.N; i++){
                double s = cons_re;
                for(int j=0; j<D.K; j++) if(!omitted_re[j]) s += D.X[(size_t)j*D.N + i] * b_re[j];
                xb[i] = s;
            }
            double y_m=0, xb_m=0;
            for(long i=0; i<D.N; i++){ y_m += D.y[i]; xb_m += xb[i]; }
            y_m /= D.N; xb_m /= D.N;
            double sxy=0, sxx=0, syy=0;
            for(long i=0; i<D.N; i++){
                double dx=xb[i]-xb_m, dy=D.y[i]-y_m;
                sxy += dx*dy; sxx += dx*dx; syy += dy*dy;
            }
            if(sxx>0 && syy>0){ double r = sxy/sqrt(sxx*syy); r2_o_re = r*r; }
            free(xb);
        }
        /* R-within: apply β_RE slopes on within-transformed X vs within y */
        {
            double sxy=0, sxx=0, syy=0;
            for(long g=0; g<G; g++){
                for(long i=grps[g].first; i<=grps[g].last; i++){
                    double yw_i = D.y[i] - grps[g].ybar;
                    double xb_w = 0;
                    for(int j=0; j<D.K; j++) if(!omitted_re[j])
                        xb_w += (D.X[(size_t)j*D.N + i] - grps[g].xbar[j]) * b_re[j];
                    sxy += xb_w * yw_i; sxx += xb_w*xb_w; syy += yw_i*yw_i;
                }
            }
            if(sxx>0 && syy>0){ double r = sxy/sqrt(sxx*syy); r2_w_re = r*r; }
        }
        /* R-between: apply β_RE on panel means */
        {
            double yb_m=0, xb_b_m=0;
            for(long g=0; g<G; g++) yb_m += grps[g].ybar;
            yb_m /= G;
            double *xb_b = malloc(G * sizeof(double));
            for(long g=0; g<G; g++){
                double s = cons_re;
                for(int j=0; j<D.K; j++) if(!omitted_re[j]) s += grps[g].xbar[j] * b_re[j];
                xb_b[g] = s; xb_b_m += s;
            }
            xb_b_m /= G;
            double sxy=0, sxx=0, syy=0;
            for(long g=0; g<G; g++){
                double dx = xb_b[g]-xb_b_m, dy = grps[g].ybar - yb_m;
                sxy += dx*dy; sxx += dx*dx; syy += dy*dy;
            }
            if(sxx>0 && syy>0){ double r = sxy/sqrt(sxx*syy); r2_b_re = r*r; }
            free(xb_b);
        }

        /* Wald F for the slopes (excludes _cons). */
        double F_re = 0, F_p_re = 1;
        int Kr_re_slope = 0;
        for(int j=0; j<D.K; j++) if(!omitted_re[j]) Kr_re_slope++;
        if(rss_re == 0 && Kr_re_slope > 0){
            F_re = INFINITY; F_p_re = 0.0;   /* perfect fit: deterministic */
        } else if(Kr_re_slope > 0){
            double *bs = malloc(Kr_re_slope * sizeof(double));
            double *Vs = malloc((size_t)Kr_re_slope*Kr_re_slope * sizeof(double));
            int *idx_map = malloc((size_t)(D.K > 0 ? D.K : 1) * sizeof(int)); int sn=0;
            for(int j=0; j<D.K; j++) if(!omitted_re[j]) idx_map[sn++] = j;
            for(int i=0;i<sn;i++){ bs[i]=b_re[idx_map[i]];
                for(int j=0;j<sn;j++) Vs[(size_t)i*sn+j] = V_re[(size_t)idx_map[i]*K_re + idx_map[j]]; }
            mat_inv_sym(Vs, sn);
            double q = 0;
            for(int i=0;i<sn;i++) for(int j=0;j<sn;j++) q += bs[i]*Vs[(size_t)i*sn+j]*bs[j];
            F_re = q / sn;
            F_p_re = tea_pval_f(F_re, sn, df_r_re);
            free(bs); free(Vs); free(idx_map);
        }

        /* xnames includes _cons at index D.K. */
        char (*xnames_re)[33] = malloc(K_re * sizeof *xnames_re);
        memcpy(xnames_re, D.xnames, D.K * sizeof *xnames_re);
        snprintf(xnames_re[D.K], 33, "_cons");

        /* Free FE-specific outputs; substitute RE-specific ones. */
        free(b); free(V); free(omitted); free(xnames_out);
        b_out = b_re; V_out = V_re; omitted_out = omitted_re;
        xnames_out = xnames_re;
        K_out = K_re;
        df_r_out = df_r_re;
        df_m_out = Kr_re_slope;
        r2_w_out = r2_w_re;
        r2_b_out = r2_b_re;
        r2_o_out = r2_o_re;
        F_out = F_re; F_p_out = F_p_re;
        sigma2_out = sigma_re2;
        has_cons_out = 1;

        free(theta); free(resid_re); free(y_re); free(X_re);
    }

    /* ===== Fixed effects: the constant =====
     * The within fit has no intercept, since every panel has its own.
     * The constant reported with it is the average of those intercepts:
     *     _cons = ybar - xbar' b       (grand means)
     * It is the intercept of the same regression written with the grand
     * means put back:  (y_it - ybar_i + ybar)  on  (x_it - xbar_i + xbar)
     * and a constant.  The slopes, the residuals and sigma_e are those
     * of the within fit; the variance matrix is computed on that design,
     * so it has a row for _cons and its sandwich forms count the constant
     * among the K coefficients.  (tea reported no constant for fe before
     * v1.6.66, and its clustered standard errors used K without it.) */
    if(!mode_re){
        int Kc = D.K + 1;
        double *xbar = calloc((size_t)D.K, sizeof(double)); double ybar_all = 0;
        for(long i=0; i<D.N; i++) ybar_all += D.y[i];
        ybar_all /= (double)D.N;
        for(int j=0; j<D.K; j++){
            double sx = 0; for(long i=0; i<D.N; i++) sx += D.X[(size_t)j*D.N + i];
            xbar[j] = sx / (double)D.N;
        }
        double *Xa = malloc((size_t)D.N * Kc * sizeof(double));
        for(int j=0; j<D.K; j++)
            for(long i=0; i<D.N; i++) Xa[(size_t)j*D.N + i] = Xw[(size_t)j*D.N + i] + xbar[j];
        for(long i=0; i<D.N; i++) Xa[(size_t)D.K*D.N + i] = 1.0;
        int *om_c = calloc((size_t)Kc, sizeof(int));
        memcpy(om_c, omitted, (size_t)D.K * sizeof(int));
        double *b_c = calloc((size_t)Kc, sizeof(double));
        double cons = ybar_all;
        for(int j=0; j<D.K; j++){ b_c[j] = b[j]; if(!omitted[j]) cons -= xbar[j]*b[j]; }
        b_c[D.K] = cons;
        double *V_c;
        if(se_kind == SE_CLUSTER && cid) V_c = cluster_V(Xa, D.N, Kc, om_c, resid, cid, n_cluster_groups);
        else if(se_kind == SE_ROBUST)    V_c = robust_V(Xa, D.N, Kc, om_c, resid);
        else { V_c = compute_XtXinv(Xa, D.N, Kc, om_c);
               for(long k=0; k<(long)Kc*Kc; k++) V_c[k] *= sigma_e2; }
        char (*xn_c)[33] = malloc((size_t)Kc * sizeof *xn_c);
        memcpy(xn_c, D.xnames, (size_t)D.K * sizeof *xn_c);
        snprintf(xn_c[D.K], 33, "_cons");
        free(b); free(V); free(omitted); free(xnames_out); free(Xa); free(xbar);
        b_out = b_c; V_out = V_c; omitted_out = om_c; xnames_out = xn_c;
        K_out = Kc; has_cons_out = 1;
    }

    /* Populate Estimates and print. */
    Estimates *e = est_new();
    snprintf(e->cmd, sizeof e->cmd, "xtreg");
    snprintf(e->depvar, sizeof e->depvar, "%s", c->f->vars[yi].name);
    e->K = K_out;
    e->xnames = xnames_out;       /* ownership transferred */
    e->omitted = omitted_out;
    e->b = b_out; e->V = V_out;
    e->N = D.N; e->df_r = df_r_out; e->df_m = df_m_out; e->has_cons = has_cons_out;
    e->r2 = r2_w_out; e->r2_a = 0; e->rmse = sqrt(sigma2_out);
    e->F = F_out; e->F_p = F_p_out;
    e->tss = tss_w; e->rss = rss_w; e->mss = tss_w - rss_w;
    e->sigma2 = sigma2_out;
    e->se_kind = se_kind;
    snprintf(e->cluster_var, sizeof e->cluster_var, "%s", clvar);
    e->n_clusters = n_cluster_groups;
    e->nobs_at_fit = D.nobs_full;
    e->used = D.used; D.used = NULL;
    snprintf(e->fitted_frame, sizeof e->fitted_frame, "%s", c->f->name);
    /* xtreg-specific */
    e->n_groups = G; e->T_min = T_min; e->T_max = T_max; e->T_avg = T_avg;
    e->r2_w = r2_w_out; e->r2_b = r2_b_out; e->r2_o = r2_o_out;
    e->sigma_u = sigma_u; e->sigma_e = sigma_e; e->rho = rho;
    e->F_u = F_u; e->F_u_p = F_u_p;
    e->corr_u_Xb = mode_re ? 0.0 : corr_uXb;  /* RE assumes corr(u,X)=0 */
    e->use_z = mode_re ? 1 : 0;

    est_free(c->ws->last_est);
    c->ws->last_est = e;

    /* Also save a clone into the FE or RE slot so `hausman` can find both
     * estimates afterward (the user runs xtreg ,fe then xtreg ,re, then
     * just types `hausman`). */
    if(mode_re){
        est_free(c->ws->re_est);
        c->ws->re_est = est_clone(e);
    } else {
        est_free(c->ws->fe_est);
        c->ws->fe_est = est_clone(e);
    }

    /* Print the xtreg fe/re table.  Layout follows Stata closely. */
    if(!c->quiet){
        const char *header = mode_re ? "Panel regression, random effects (GLS)"
                                     : "Panel regression, fixed effects (within)";
        printf("\n");
        /* Stata layout: every right-column '=' sits at the same column;
         * left column is padded to 48. */
        printf("%-48s%-17s = %10ld\n", header, "Observations ", D.N);
        { char gv[64]; snprintf(gv,sizeof gv,"Panel variable: %s", pv->name);
          printf("%-48s%-17s = %10ld\n", gv, "Number of panels", G); }
        printf("\n");
        printf("%-48sObs per panel:\n", "R-squared:");
        printf("     Within  = %.4f%*s%-17s = %10ld\n",   r2_w_out, 27, "", "min", T_min);
        printf("     Between = %.4f%*s%-17s = %10.1f\n",  r2_b_out, 27, "", "avg", T_avg);
        printf("     Overall = %.4f%*s%-17s = %10ld\n",   r2_o_out, 27, "", "max", T_max);
        printf("\n");
        if(mode_re){
            /* For RE, Stata reports a Wald χ² rather than F; we report
             * F (asymptotically equivalent) for consistency. */
            double wald = F_out * df_m_out;
            if(!isfinite(wald) || wald > 1e15){
                char lbl[32]; snprintf(lbl,sizeof lbl,"Wald chi2(%d)",df_m_out);
                printf("%-48s%-17s = %10s\n","",lbl,"inf");
            } else {
                char lbl[32]; snprintf(lbl,sizeof lbl,"Wald chi2(%d)",df_m_out);
                printf("%-48s%-17s = %10.2f\n","",lbl,wald);
            }
            printf("%-48s%-17s = %10.4f\n","corr(u_i, X)   = 0 (assumed)","p-value (chi2)",F_p_out);
        } else {
            if(!isfinite(F_out) || F_out > 1e15){
                char lbl[32]; snprintf(lbl,sizeof lbl,"F(%d, %d)",df_m_out,df_r_out);
                printf("%-48s%-17s = %10s\n","",lbl,"inf");
            } else {
                char lbl[32]; snprintf(lbl,sizeof lbl,"F(%d, %d)",df_m_out,df_r_out);
                printf("%-48s%-17s = %10.2f\n","",lbl,F_out);
            }
            { char cl[48]; snprintf(cl,sizeof cl,"corr(u_i, Xb) = %.4f",corr_uXb);
              printf("%-48s%-17s = %10.4f\n",cl,"p-value (F)",F_p_out); }
        }
        printf("\n");
        const char *selab = se_kind==SE_ROBUST?"Robust SE":
                            se_kind==SE_CLUSTER?"Cluster SE":"Std. error";
        printf("------------------------------------------------------------------------------\n");
        /* random effects: asymptotic inference, so z and the normal */
        printf("%12s |   Estimate  %-10s      %c p-value   lower 95%%   upper 95%%\n",
               e->depvar, selab, mode_re ? 'z' : 't');
        printf("-------------+----------------------------------------------------------------\n");
        double tcrit = mode_re ? tea_invnormal(0.975) : tea_invt(0.975, (double)df_r_out);
        for(int i=0; i<K_out; i++){
            if(omitted_out[i]){
                printf("%12s | %10s  (omitted)\n", xnames_out[i], "0");
                continue;
            }
            double se = sqrt(V_out[(size_t)i*K_out + i]);
            double t = se>0 ? b_out[i]/se : 0;
            double p = se>0 ? (mode_re ? 2.0*(1.0 - tea_normal_cdf(fabs(t)))
                                       : tea_pval_t(t, (double)df_r_out)) : 1.0;
            double lo = b_out[i] - tcrit*se;
            double hi = b_out[i] + tcrit*se;
            printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", xnames_out[i], gfit(b_out[i],9), gfit(se,9), t, p, gfit(lo,9), gfit(hi,9));
        }
        printf("-------------+----------------------------------------------------------------\n");
        printf("%12s | %10s   %s\n", "sigma_u", gfit(sigma_u,9), "");
        printf("%12s | %10s   %s\n", "sigma_e", gfit(sigma_e,9), "");
        printf("%12s | %10s   (share of variance from the panel effects u_i)\n", "rho", gfit(rho,9));
        if(mode_re){
            if(T_min == T_max){
                printf("%12s | %10s   (quasi-demeaning factor)\n", "theta", gfit(theta_avg,9));
            } else {
                printf("%12s | min=%.4f  avg=%.4f  max=%.4f\n",
                       "theta", theta_min, theta_avg, theta_max);
            }
        }
        printf("------------------------------------------------------------------------------\n");
        /* a classical F test: not reported under a robust variance */
        if(!mode_re && F_u > 0 && se_kind == SE_CLASSICAL){
            printf("Test that the panel effects are jointly zero:  F(%ld, %ld) = %.2f,  p = %.4f\n",
                   G-1, (long)df_r_out, F_u, F_u_p);
        }
        if(se_kind == SE_CLUSTER){
            printf("(standard errors clustered on %s: %ld clusters)\n", clvar, n_cluster_groups);
        }
    }

    /* r() macros for downstream commands */
    char bb[32];
    snprintf(bb,sizeof bb,"%ld",e->N); mac_set(&c->ip->rret,"e(N)",bb);
    snprintf(bb,sizeof bb,"%ld",G); mac_set(&c->ip->rret,"e(N_g)",bb);
    snprintf(bb,sizeof bb,"%.17g",r2_w_out); mac_set(&c->ip->rret,"e(r2_w)",bb);
    snprintf(bb,sizeof bb,"%.17g",r2_b_out); mac_set(&c->ip->rret,"e(r2_b)",bb);
    snprintf(bb,sizeof bb,"%.17g",r2_o_out); mac_set(&c->ip->rret,"e(r2_o)",bb);
    snprintf(bb,sizeof bb,"%.17g",sigma_u); mac_set(&c->ip->rret,"e(sigma_u)",bb);
    snprintf(bb,sizeof bb,"%.17g",sigma_e); mac_set(&c->ip->rret,"e(sigma_e)",bb);
    snprintf(bb,sizeof bb,"%.17g",rho); mac_set(&c->ip->rret,"e(rho)",bb);
    snprintf(bb,sizeof bb,"%ld",T_min); mac_set(&c->ip->rret,"e(g_min)",bb);
    snprintf(bb,sizeof bb,"%.17g",T_avg); mac_set(&c->ip->rret,"e(g_avg)",bb);
    snprintf(bb,sizeof bb,"%ld",T_max); mac_set(&c->ip->rret,"e(g_max)",bb);
    snprintf(bb,sizeof bb,"%d",df_m_out); mac_set(&c->ip->rret,"e(df_m)",bb);
    { int rk = 0; for(int j=0;j<K_out;j++) if(!omitted_out[j]) rk++;
      /* fixed effects under a robust variance: Stata's e(rank) leaves the
       * constant out (2 for two slopes; 3 with the classical variance) */
      if(!mode_re && se_kind != SE_CLASSICAL && has_cons_out && rk > 0) rk--;
      snprintf(bb,sizeof bb,"%d",rk); mac_set(&c->ip->rret,"e(rank)",bb); }
    if(se_kind == SE_CLUSTER){
        snprintf(bb,sizeof bb,"%ld",n_cluster_groups); mac_set(&c->ip->rret,"e(N_clust)",bb); }
    if(mode_re){
        /* theta: e(theta) when the panels are balanced (there is one);
         * e(thta_min) .. e(thta_max) when they are not.  For unbalanced
         * panels Stata's e(theta) is a matrix of those five numbers, so
         * tea stores no scalar under that name. */
        if(T_min == T_max){
            snprintf(bb,sizeof bb,"%.17g",theta_avg); mac_set(&c->ip->rret,"e(theta)",bb); }
        if(T_min != T_max){
            snprintf(bb,sizeof bb,"%.17g",theta_min); mac_set(&c->ip->rret,"e(thta_min)",bb);
            snprintf(bb,sizeof bb,"%.17g",theta_p5);  mac_set(&c->ip->rret,"e(thta_5)",bb);
            snprintf(bb,sizeof bb,"%.17g",theta_p50); mac_set(&c->ip->rret,"e(thta_50)",bb);
            snprintf(bb,sizeof bb,"%.17g",theta_p95); mac_set(&c->ip->rret,"e(thta_95)",bb);
            snprintf(bb,sizeof bb,"%.17g",theta_max); mac_set(&c->ip->rret,"e(thta_max)",bb);
        }
        if(isfinite(F_out)){
            snprintf(bb,sizeof bb,"%.17g",F_out * df_m_out); mac_set(&c->ip->rret,"e(chi2)",bb); }
        snprintf(bb,sizeof bb,"%.17g",F_p_out); mac_set(&c->ip->rret,"e(p)",bb);
        {   /* harmonic mean of the panel sizes */
            double hs = 0; for(long g=0; g<G; g++) hs += 1.0 / (double)grps[g].count;
            snprintf(bb,sizeof bb,"%.17g",(double)G / hs); mac_set(&c->ip->rret,"e(Tbar)",bb);
        }
    } else {
        if(isfinite(F_out)){
            snprintf(bb,sizeof bb,"%.17g",F_out); mac_set(&c->ip->rret,"e(F)",bb); }
        snprintf(bb,sizeof bb,"%.17g",F_p_out); mac_set(&c->ip->rret,"e(p)",bb);
        snprintf(bb,sizeof bb,"%d",df_r_out); mac_set(&c->ip->rret,"e(df_r)",bb);
        snprintf(bb,sizeof bb,"%ld",G-1); mac_set(&c->ip->rret,"e(df_a)",bb);
        /* e(df_m) of the fixed-effects fit counts the panel effects too
         * (2 slopes and 10 panels: 11), as Stata's does */
        if(se_kind == SE_CLASSICAL){
            snprintf(bb,sizeof bb,"%ld",(long)df_m_out + G - 1); mac_set(&c->ip->rret,"e(df_m)",bb); }
        else {
            /* Stata stores one less than the number of slopes here: 0, 1
             * and 2 for one, two and three regressors (runs 4 and 5).
             * The header's F keeps the number of slopes. */
            snprintf(bb,sizeof bb,"%d",df_m_out > 0 ? df_m_out - 1 : 0); mac_set(&c->ip->rret,"e(df_m)",bb); }
        snprintf(bb,sizeof bb,"%.17g",corr_uXb); mac_set(&c->ip->rret,"e(corr)",bb);
        if(se_kind == SE_CLASSICAL){
            snprintf(bb,sizeof bb,"%.17g",F_u); mac_set(&c->ip->rret,"e(F_f)",bb); }
        snprintf(bb,sizeof bb,"%.17g",rss_w); mac_set(&c->ip->rret,"e(rss)",bb);
    }
    store_coef_macros(e, &c->ip->rret);

    /* Clean up — ownership of b_out/V_out/omitted_out/xnames_out/D.used transferred
     * to Estimates above. */
    for(long g=0; g<G; g++) free(grps[g].xbar);
    free(grps); free(pid);
    free(yw); free(Xw); free(resid); free(cid);
    free(D.y); free(D.X); free(D.w); free(D.xnames);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}

/* ---- hausman test ------------------------------------------------------ */
/* hausman — Hausman specification test for FE vs RE in panel models.
 *
 * Workflow:
 *     xtreg y x1 x2 ..., fe
 *     xtreg y x1 x2 ..., re
 *     hausman
 *
 * The order doesn't matter; we just need both estimates saved in the
 * workspace (which happens automatically when xtreg runs).  Aborts if
 * either is missing.
 *
 * Statistic:
 *     H = (β_FE - β_RE)' [V_FE - V_RE]^{-1} (β_FE - β_RE)
 *
 * Distributed as χ²(K_common) under H₀: cov(α_i, x_it) = 0.  Under H₀,
 * both FE and RE are consistent (RE more efficient); under H₁, only FE
 * is consistent.
 *
 * Implementation details that matter:
 *   1. Only compare slope coefficients that appear in BOTH estimates.
 *      RE has _cons, FE doesn't, so _cons is dropped from the test.
 *      Other not-in-common names (e.g. a regressor omitted as collinear
 *      in one but not the other) are also dropped.
 *   2. V_FE - V_RE is the difference of variance matrices.  Under H₀ it's
 *      positive semi-definite; the inverse uses Cholesky, which can fail
 *      if the difference is not PD (we report this as a warning and
 *      attempt a pseudo-inverse via SVD, falling back to a regularization
 *      if even that fails). */
int do_hausman(Cmd *c)
{
    Estimates *fe = c->ws->fe_est;
    Estimates *re = c->ws->re_est;
    /* hausman NAME1 NAME2: the two models are the ones stored under those
     * names with `estimates store`, the consistent one first.  Without
     * names, the last fe and the last re fit are used.  (The names were
     * read and ignored before v1.6.66, so a robust fe fit run after
     * `estimates store fe` took the stored model's place.) */
    {
        char n1[64] = "", n2[64] = "", extra[8] = "";
        int nn = sscanf(c->varlist, "%63s %63s %7s", n1, n2, extra);
        if(nn == 1 || nn >= 3){
            fprintf(stderr,"hausman: give two stored models (hausman fe re) or none\n");
            return 198;
        }
        if(nn == 2){
            Estimates *a = NULL, *b = NULL;
            for(StoredEst *st = c->ws->stored_est; st; st = st->next){
                if(!strcmp(st->name, n1)) a = st->est;
                if(!strcmp(st->name, n2)) b = st->est;
            }
            if(!a || !b){
                fprintf(stderr,"hausman: no stored estimates named %s (estimates store %s after the fit)\n",
                        !a ? n1 : n2, !a ? n1 : n2);
                return 111;
            }
            fe = a; re = b;
        }
    }
    if(!fe || !re){
        fprintf(stderr,"hausman: need both xtreg ,fe and xtreg ,re results\n");
        if(!fe) fprintf(stderr,"        (fe estimates not found — run `xtreg y x, fe` first)\n");
        if(!re) fprintf(stderr,"        (re estimates not found — run `xtreg y x, re` first)\n");
        return 301;
    }
    if(strcmp(fe->depvar, re->depvar) != 0){
        fprintf(stderr,"hausman: depvar differs between fe (%s) and re (%s)\n",
                fe->depvar, re->depvar);
        return 198;
    }
    /* Find common, non-omitted slope coefficients (exclude _cons).
     * Build a mapping common-index → (fe_idx, re_idx). */
    int *fe_map = malloc(fe->K * sizeof(int));
    int *re_map = malloc(re->K * sizeof(int));
    int nc = 0;
    for(int i=0; i<fe->K; i++){
        if(fe->omitted[i]) continue;
        if(!strcmp(fe->xnames[i], "_cons")) continue;
        int j = est_idx_of(re, fe->xnames[i]);
        if(j < 0 || re->omitted[j]) continue;
        fe_map[nc] = i;
        re_map[nc] = j;
        nc++;
    }
    if(nc < 1){
        fprintf(stderr,"hausman: no common slope coefficients between fe and re\n");
        free(fe_map); free(re_map);
        return 198;
    }

    /* db = β_FE - β_RE (nc vector); dV = V_FE - V_RE (nc × nc, sym). */
    double *db = malloc(nc * sizeof(double));
    double *dV = malloc((size_t)nc*nc * sizeof(double));
    for(int i=0; i<nc; i++){
        db[i] = fe->b[fe_map[i]] - re->b[re_map[i]];
        for(int j=0; j<nc; j++){
            double vfe = fe->V[(size_t)fe_map[i]*fe->K + fe_map[j]];
            double vre = re->V[(size_t)re_map[i]*re->K + re_map[j]];
            double d = vfe - vre;
            /* When V_FE and V_RE agree to relative machine precision the
             * difference is a mathematical zero; keep it exact so the
             * sqrt(diag) column and the chi2 don't print backend noise. */
            if(fabs(d) < 1e-10 * (fabs(vfe) + fabs(vre))) d = 0;
            dV[(size_t)i*nc + j] = d;
        }
        if(fabs(db[i]) < 1e-8 * (fabs(fe->b[fe_map[i]]) + fabs(re->b[re_map[i]])))
            db[i] = 0;   /* same: identical coefficients differ only in noise */
    }

    /* Try Cholesky inverse first (works when dV is PD).  If it fails,
     * fall back to a pseudo-inverse via SVD.  This handles the common
     * situation where V_FE - V_RE is not strictly PD due to sampling
     * noise (especially with cluster/robust SE). */
    double *dVinv = malloc((size_t)nc*nc * sizeof(double));
    memcpy(dVinv, dV, (size_t)nc*nc * sizeof(double));
    int chol_info = LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', nc, dVinv, nc);
    int used_pseudo = 0;
    if(chol_info == 0){
        LAPACKE_dpotri(LAPACK_COL_MAJOR, 'U', nc, dVinv, nc);
        /* symmetrize */
        for(int i=0;i<nc;i++) for(int j=i+1;j<nc;j++)
            dVinv[(size_t)i*nc + j] = dVinv[(size_t)j*nc + i];
    } else {
        /* SVD-based pseudo-inverse: dV = U S V^T, dV^+ = V S^+ U^T.
         * For symmetric dV, U = V; S is non-negative.  Threshold tiny
         * singular values for numerical stability. */
        used_pseudo = 1;
        memcpy(dVinv, dV, (size_t)nc*nc * sizeof(double));
        double *S  = malloc(nc * sizeof(double));
        double *U  = malloc((size_t)nc*nc * sizeof(double));
        double *VT = malloc((size_t)nc*nc * sizeof(double));
        double *sb = malloc(nc * sizeof(double));
        int svd_info = LAPACKE_dgesdd(LAPACK_COL_MAJOR, 'A',
                                       nc, nc, dVinv, nc, S, U, nc, VT, nc);
        if(svd_info != 0){
            fprintf(stderr,"hausman: SVD failed (LAPACK info=%d); difference matrix may be singular\n",
                    svd_info);
            free(S); free(U); free(VT); free(sb);
            free(db); free(dV); free(dVinv); free(fe_map); free(re_map);
            return 198;
        }
        double smax = S[0]; double tol = smax * 1e-10 * nc;
        for(int i=0; i<nc; i++) sb[i] = (S[i] > tol) ? 1.0/S[i] : 0.0;
        /* dV^+ = V · diag(sb) · U^T.  In column-major LAPACKE_dgesdd,
         * VT holds V^T (so V = VT^T) and U holds U.  Compute as:
         *     M[i,j] = sum_k VT[k,i] * sb[k] * U[j,k]
         * where U is column-major (entry U[j,k] = U[k*nc + j]). */
        for(int i=0;i<nc;i++) for(int j=0;j<nc;j++){
            double s = 0;
            for(int k=0;k<nc;k++){
                s += VT[(size_t)i*nc + k] * sb[k] * U[(size_t)k*nc + j];
            }
            dVinv[(size_t)i*nc + j] = s;
        }
        free(S); free(U); free(VT); free(sb);
    }

    /* H = db' · dVinv · db */
    double H = 0;
    for(int i=0;i<nc;i++) for(int j=0;j<nc;j++)
        H += db[i] * dVinv[(size_t)i*nc + j] * db[j];

    /* Sometimes the difference matrix is not PSD and H comes out
     * slightly negative.  Stata reports the absolute value with a
     * warning; we do the same. */
    bool negative = (H < 0);
    if(negative) H = -H;

    /* p-value: upper-tail chi-square. */
    double pval = tea_pval_chi2(H, (double)nc);

    /* Coefficient comparison table (tea's own layout and wording). */
    printf("\n");
    printf("Hausman specification test: fixed effects against random effects\n");
    printf("\n");
    printf("%12s | %10s    %10s    %12s    %10s\n", "", "fe", "re", "fe - re", "s.e. of");
    printf("%12s | %10s    %10s    %12s    %10s\n", "", "(within)", "(GLS)", "difference", "difference");
    printf("-------------+----------------------------------------------------------------\n");
    for(int i=0; i<nc; i++){
        double vd = dV[(size_t)i*nc + i];
        double sd = vd > 0 ? sqrt(vd) : 0;
        printf("%12s | %10s    %10s    %12s    %10s%s\n", fe->xnames[fe_map[i]], gfit(fe->b[fe_map[i]],9), gfit(re->b[re_map[i]],9), gfit(db[i],11), gfit(sd,9), vd < 0 ? "  (V_b-V_B not PSD)" : "");
    }
    printf("------------------------------------------------------------------------------\n");
    printf("fe stays consistent when the panel effects are correlated with the regressors.\n");
    printf("re is efficient when they are not, and inconsistent when they are.\n");
    printf("\n");
    printf("Null hypothesis: fe and re differ only by sampling error (re is adequate).\n");
    printf("\n");
    printf("    chi2(%d) = d' [V_fe - V_re]^(-1) d,   d = fe - re\n", nc);
    printf("            = %8.2f%s\n", H, negative ? "  (sign flipped: V_fe - V_re is not positive semidefinite)" : "");
    printf("    p-value = %8.4f\n", pval);
    if(used_pseudo){
        printf("    (V_fe - V_re is not positive definite; a pseudoinverse was used)\n");
    }
    printf("\n");

    /* r() macros */
    char b32[32];
    snprintf(b32,sizeof b32,"%.17g",H); mac_set(&c->ip->rret,"r(chi2)",b32);
    snprintf(b32,sizeof b32,"%.17g",pval); mac_set(&c->ip->rret,"r(p)",b32);
    snprintf(b32,sizeof b32,"%d",nc); mac_set(&c->ip->rret,"r(df)",b32);

    free(db); free(dV); free(dVinv); free(fe_map); free(re_map);
    return 0;
}

/* ---- logit / probit (MLE) --------------------------------------------- */
/* Shared driver for logit and probit.  The only difference is the
 * MleFamily pointer, so we route both Stata commands through this. */
static int do_glm_binary(Cmd *c, const MleFamily *fam)
{
    if(!c->varlist[0]){
        fprintf(stderr,"%s: depvar and regressors required\n", fam->name);
        return 198;
    }

    /* Parse the same options regress understands.  fweight & robust/
     * cluster work; iweight not supported by MLE; pweight forces robust
     * (matches Stata's pweight semantics). */
    bool noconst = opt_present(c->options,"noconstant") || opt_present(c->options,"nocons");
    SeKind se_kind = SE_CLASSICAL;
    char clvar[33]="";
    if(opt_value(c->options,"cluster",clvar,sizeof clvar)){ se_kind = SE_CLUSTER; }
    else if(opt_present(c->options,"robust")||opt_present(c->options,"vce")){
        char vce[64]=""; opt_value(c->options,"vce",vce,sizeof vce);
        if(vce[0]==0 || !strcmp(vce,"robust") || !strcmp(vce,"hc1")) se_kind = SE_ROBUST;
        else if(!strncmp(vce,"cluster",7)){ se_kind = SE_CLUSTER;
            char *p=vce+7; while(*p==' ')p++; snprintf(clvar,33,"%s",p); }
        else se_kind = SE_ROBUST;
    }
    if(c->wtype == 3 && se_kind == SE_CLASSICAL) se_kind = SE_ROBUST;
    if(c->wtype == 4){
        fprintf(stderr,"%s: iweight not allowed\n", fam->name);
        return 101;
    }

    /* depvar + regressors via the shared TS-op expander. */
    char vlist[2048]; snprintf(vlist, sizeof vlist, "%s", c->varlist);
    char *sp = NULL; char *dep = strtok_r(vlist, " \t", &sp);
    if(!dep){ fprintf(stderr,"%s: depvar required\n", fam->name); return 198; }
    char xspec[2048] = ""; char *rest = strtok_r(NULL, "", &sp);
    if(rest) snprintf(xspec, sizeof xspec, "%s", rest);

    int *dep_idx = NULL; int n_temps = 0; const char *vlerr = NULL;
    int n_dep = tsop_expand_varlist(c->f, dep, &dep_idx, &n_temps, &vlerr);
    if(n_dep < 0){ fprintf(stderr,"%s: %s\n", fam->name, vlerr?vlerr:"depvar not found");
        return 198; }
    if(n_dep != 1){ fprintf(stderr,"%s: depvar must resolve to one variable\n", fam->name);
        free(dep_idx); tsop_drop_temps(c->f, n_temps); return 198; }
    int yi = dep_idx[0]; free(dep_idx);

    int *xi = NULL; int nx = 0; int xtemps = 0;
    nx = tsop_expand_varlist(c->f, xspec[0]?xspec:"_all", &xi, &xtemps, &vlerr);
    if(nx < 0){ fprintf(stderr,"%s: %s\n", fam->name, vlerr?vlerr:"regressors not found");
        tsop_drop_temps(c->f, n_temps); return 198; }
    n_temps += xtemps;
    if(!xspec[0]){
        int w = 0;
        for(int j=0;j<nx;j++) if(xi[j] != yi) xi[w++] = xi[j];
        nx = w;
    }

    Design D;
    const char *err;
    if(build_design(c->f, yi, xi, nx, c->ifexp[0]?c->ifexp:NULL,
                    c->in_lo, c->in_hi, c->wexp[0]?c->wexp:NULL, c->wtype,
                    !noconst, &D, &err)){
        fprintf(stderr,"%s: %s\n", fam->name, err?err:"build failed");
        free(xi); tsop_drop_temps(c->f, n_temps); return 198;
    }
    free(xi);

    /* Fit via Newton-Raphson MLE. */
    MleFit fit;
    const char *mle_err = NULL;
    int rc = mle_newton(D.X, D.y, D.N, (int)D.K, fam, 50, 1e-7, &fit, &mle_err);
    if(rc){
        fprintf(stderr,"%s: %s\n", fam->name, mle_err?mle_err:"MLE fit failed");
        mle_fit_free(&fit);
        design_free(&D);
        tsop_drop_temps(c->f, n_temps);
        return 198;
    }
    if(!fit.converged && !c->quiet){
        fprintf(stderr,"%s: convergence not achieved in %d iterations\n",
                fam->name, fit.iterations);
    }
    if(fit.perfect_pred && !c->quiet){
        fprintf(stderr,"%s: outcome perfectly predicted; reported coefficients "
                       "and standard errors are not meaningful\n", fam->name);
    }

    /* Variance: classical = (X'WX)^{-1} (already in fit.V_classical).
     * Robust / cluster: sandwich form V = A · B · A, where A = (X'WX)^{-1}
     * and B = X' diag(s_i²) X for robust, or sum of cluster outer products
     * for cluster. */
    long Kr = 0; for(int j=0;j<D.K;j++) if(!fit.omitted[j]) Kr++;
    double *V_final = malloc((size_t)D.K*D.K*sizeof(double));
    memcpy(V_final, fit.V_classical, (size_t)D.K*D.K*sizeof(double));

    /* For robust / cluster, we need the per-observation score vector
     * s_i (the dℓ/dη term) at the converged β. */
    long n_cluster_groups = 0;
    long *cid = NULL;
    if(se_kind != SE_CLASSICAL){
        /* Recompute per-obs score at converged β. */
        double *score = malloc(D.N * sizeof(double));
        for(long i=0; i<D.N; i++){
            double s_i, w_i, l_i;
            fam->per_obs(D.y[i], fit.eta[i], &s_i, &w_i, &l_i);
            score[i] = s_i;
        }
        /* B = X' diag(s²) X  (robust)  or  sum_g (X_g' s_g)(X_g' s_g)'  (cluster) */
        double *B = calloc((size_t)D.K*D.K, sizeof(double));
        if(se_kind == SE_ROBUST){
            for(int i=0;i<D.K;i++) for(int j=0;j<D.K;j++){
                if(fit.omitted[i] || fit.omitted[j]) continue;
                double s = 0;
                for(long n=0; n<D.N; n++){
                    s += D.X[(size_t)i*D.N + n] * score[n]*score[n] * D.X[(size_t)j*D.N + n];
                }
                B[(size_t)i*D.K + j] = s;
            }
            /* Maximum-likelihood sandwich: scale by N/(N-1).  (The
             * linear-regression factor N/(N-K) was used before v1.6.66.) */
            long Nl = D.N;
            double hc1 = (double)Nl / (double)(Nl - 1);
            for(long k=0; k<(long)D.K*D.K; k++) B[k] *= hc1;
        } else {
            /* cluster: build cluster ids */
            int cvi = var_find(c->f, clvar);
            if(cvi < 0){
                fprintf(stderr,"%s: cluster var %s not found\n", fam->name, clvar);
                free(score); free(B); free(V_final);
                mle_fit_free(&fit);
                design_free(&D);
                tsop_drop_temps(c->f, n_temps);
                return 111;
            }
            cid = malloc(D.N * sizeof(long));
            Variable *cv = &c->f->vars[cvi];
            double *seen_d = NULL; char **seen_s = NULL;
            long row = 0;
            for(size_t i=0; i<D.nobs_full; i++){
                if(!D.used[i]) continue;
                long g = -1;
                if(cv->type == VT_NUM){ double v=cv->num[i];
                    for(long k=0; k<n_cluster_groups; k++) if(seen_d[k]==v){ g=k; break; }
                    if(g<0){ seen_d = realloc(seen_d,(n_cluster_groups+1)*sizeof(double));
                             seen_d[n_cluster_groups]=v; g=n_cluster_groups++; }
                } else { const char *v=cv->str[i] ? cv->str[i] : "";
                    for(long k=0; k<n_cluster_groups; k++) if(!strcmp(seen_s[k],v)){ g=k; break; }
                    if(g<0){ seen_s = realloc(seen_s,(n_cluster_groups+1)*sizeof(char*));
                             seen_s[n_cluster_groups]=strdup(v); g=n_cluster_groups++; }
                }
                cid[row++] = g;
            }
            free(seen_d);
            if(seen_s){ for(long k=0;k<n_cluster_groups;k++) free(seen_s[k]); free(seen_s); }
            /* sum of (X_g' s_g)(X_g' s_g)' over clusters */
            double *u = calloc((size_t)n_cluster_groups*D.K, sizeof(double));  /* G × K */
            for(long n=0; n<D.N; n++){
                long g = cid[n];
                for(int j=0; j<D.K; j++) if(!fit.omitted[j])
                    u[(size_t)g*D.K + j] += D.X[(size_t)j*D.N + n] * score[n];
            }
            for(int i=0; i<D.K; i++) for(int j=0; j<D.K; j++){
                if(fit.omitted[i] || fit.omitted[j]) continue;
                double s = 0;
                for(long g=0; g<n_cluster_groups; g++)
                    s += u[(size_t)g*D.K + i] * u[(size_t)g*D.K + j];
                B[(size_t)i*D.K + j] = s;
            }
            free(u);
            /* Maximum-likelihood clustered sandwich: scale by G/(G-1).
             * (The linear-regression factor with (N-1)/(N-K) was used
             * before v1.6.66.) */
            double adj = (double)n_cluster_groups/(n_cluster_groups-1);
            for(long k=0; k<(long)D.K*D.K; k++) B[k] *= adj;
        }
        /* V = A B A,  A = fit.V_classical */
        double *AB = calloc((size_t)D.K*D.K, sizeof(double));
        for(int i=0;i<D.K;i++) for(int j=0;j<D.K;j++){
            double s = 0;
            for(int k=0;k<D.K;k++) s += fit.V_classical[(size_t)i*D.K + k] * B[(size_t)k*D.K + j];
            AB[(size_t)i*D.K + j] = s;
        }
        for(int i=0;i<D.K;i++) for(int j=0;j<D.K;j++){
            double s = 0;
            for(int k=0;k<D.K;k++) s += AB[(size_t)i*D.K + k] * fit.V_classical[(size_t)k*D.K + j];
            V_final[(size_t)i*D.K + j] = s;
        }
        free(AB); free(B); free(score);
    }

    /* Pseudo R² (McFadden): 1 - ll/ll_0.  Likelihood ratio test for joint
     * significance of all slopes: 2(ll - ll_0) ~ χ²(K-1 if has_cons). */
    double pseudo_r2 = (fit.loglik_0 != 0) ? 1.0 - fit.loglik / fit.loglik_0 : 0;
    double LR_chi2 = 2.0 * (fit.loglik - fit.loglik_0);
    int df_m = (int)Kr - (!noconst ? 1 : 0);
    if(df_m < 0) df_m = 0;
    double LR_p = df_m > 0 ? tea_pval_chi2(LR_chi2, df_m) : 1.0;

    /* Populate Estimates. */
    Estimates *e = est_new();
    snprintf(e->cmd, sizeof e->cmd, "%s", fam->name);
    snprintf(e->depvar, sizeof e->depvar, "%s", c->f->vars[yi].name);
    e->K = (int)D.K;
    e->xnames = malloc(D.K * sizeof *e->xnames);
    memcpy(e->xnames, D.xnames, D.K * sizeof *e->xnames);
    e->omitted = malloc(D.K * sizeof(int));
    memcpy(e->omitted, fit.omitted, D.K * sizeof(int));
    e->b = malloc(D.K * sizeof(double));
    memcpy(e->b, fit.beta, D.K * sizeof(double));
    e->V = V_final;
    e->N = D.N;
    e->df_r = (int)(D.N - Kr);          /* informational; Wald uses N for asymptotic */
    e->df_m = df_m;
    e->has_cons = !noconst;
    e->r2 = pseudo_r2; e->r2_a = 0; e->rmse = 0;
    e->F = LR_chi2; e->F_p = LR_p;        /* repurpose F/F_p for LR χ² / p */
    e->use_z = 1;
    e->sigma2 = 0;
    e->se_kind = se_kind;
    snprintf(e->cluster_var, sizeof e->cluster_var, "%s", clvar);
    e->n_clusters = n_cluster_groups;
    e->nobs_at_fit = D.nobs_full;
    e->used = D.used; D.used = NULL;
    snprintf(e->fitted_frame, sizeof e->fitted_frame, "%s", c->f->name);

    est_free(c->ws->last_est);
    c->ws->last_est = e;

    /* Print table. */
    if(!c->quiet){
        const char *header_name =
            !strcmp(fam->name,"logit")   ? "Logistic regression" :
            !strcmp(fam->name,"probit")  ? "Probit regression"   :
            !strcmp(fam->name,"poisson") ? "Poisson regression"  : fam->name;
        printf("\n");
        printf("Log-likelihood at the start       = %12.6f\n", fit.loglik_0);
        printf("Log-likelihood after %2d steps     = %12.6f%s\n",
               fit.iterations, fit.loglik, fit.converged ? "" : "  (not converged)");
        printf("\n");
        printf("%-48sObservations    = %8ld\n", header_name, D.N);
        printf("                                                LR chi2(%d)      = %10.2f\n",
               df_m, LR_chi2);
        printf("                                                p-value (chi2)  = %10.4f\n", LR_p);
        printf("Log-likelihood = %-12.6f                   McFadden R2     = %10.4f\n",
               fit.loglik, pseudo_r2);
        printf("\n");
        const char *selab = se_kind==SE_ROBUST?"Robust SE":
                            se_kind==SE_CLUSTER?"Cluster SE":"Std. error";
        printf("------------------------------------------------------------------------------\n");
        printf("%12s |   Estimate  %-10s      z p-value   lower 95%%   upper 95%%\n",
               e->depvar, selab);
        printf("-------------+----------------------------------------------------------------\n");
        double zcrit = tea_invnormal(0.975);
        for(int j=0; j<D.K; j++){
            if(fit.omitted[j]){
                printf("%12s | %10s  (omitted)\n", D.xnames[j], "0");
                continue;
            }
            double v = V_final[(size_t)j*D.K + j];
            double se = v > 0 ? sqrt(v) : 0;
            double z = se>0 ? fit.beta[j]/se : 0;
            double p = se>0 ? 2.0 * (1.0 - tea_normal_cdf(fabs(z))) : 1.0;
            double lo = fit.beta[j] - zcrit*se;
            double hi = fit.beta[j] + zcrit*se;
            printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", D.xnames[j], gfit(fit.beta[j],9), gfit(se,9), z, p, gfit(lo,9), gfit(hi,9));
        }
        printf("------------------------------------------------------------------------------\n");
        if(se_kind == SE_CLUSTER){
            printf("(standard errors clustered on %s: %ld clusters)\n", clvar, n_cluster_groups);
        }
    }

    /* r() macros */
    char bb[32];
    snprintf(bb,sizeof bb,"%ld",e->N); mac_set(&c->ip->rret,"e(N)",bb);
    snprintf(bb,sizeof bb,"%.17g",fit.loglik); mac_set(&c->ip->rret,"e(ll)",bb);
    snprintf(bb,sizeof bb,"%.17g",fit.loglik_0); mac_set(&c->ip->rret,"e(ll_0)",bb);
    snprintf(bb,sizeof bb,"%.17g",pseudo_r2); mac_set(&c->ip->rret,"e(r2_p)",bb);
    snprintf(bb,sizeof bb,"%.17g",LR_chi2); mac_set(&c->ip->rret,"e(chi2)",bb);
    snprintf(bb,sizeof bb,"%d",df_m); mac_set(&c->ip->rret,"e(df_m)",bb);
    snprintf(bb,sizeof bb,"%d",(int)Kr); mac_set(&c->ip->rret,"e(rank)",bb);
    snprintf(bb,sizeof bb,"%d",(int)Kr); mac_set(&c->ip->rret,"e(k)",bb);
    store_coef_macros(e, &c->ip->rret);

    mle_fit_free(&fit);
    free(cid);
    free(D.y); free(D.X); free(D.w); free(D.xnames);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}

int do_logit(Cmd *c)  { return do_glm_binary(c, &mle_family_logit); }
int do_probit(Cmd *c) { return do_glm_binary(c, &mle_family_probit); }
int do_poisson(Cmd *c) { return do_glm_binary(c, &mle_family_poisson); }

/* ---- margins ----------------------------------------------------------- */
/* margins [varlist] [, dydx(varlist|*) atmeans]
 *
 * Computes marginal effects (or predicted outcomes) after regress, logit,
 * probit, or xtreg.  v1 covers the most useful cases:
 *
 *   margins, dydx(*)             AME of all continuous regressors
 *   margins, dydx(x1 x2)         AME of selected regressors
 *   margins, dydx(*) atmeans     MEM (effects at sample means)
 *   margins                      predicted outcome over the sample (just E[y])
 *
 * For each requested x_k:
 *   AME:  m_k = (1/N) Σ_i ∂E[y|X_i]/∂x_k
 *         where for OLS ∂E/∂x_k = β_k (so AME = β_k exactly, SE = SE(β_k));
 *               for logit  ∂E/∂x_k = Λ(X_iβ)(1-Λ(X_iβ)) β_k;
 *               for probit ∂E/∂x_k = φ(X_iβ) β_k.
 *   MEM:  same but evaluated only at X = mean (X-bar in the sample).
 *
 * Delta-method SE:
 *   m_k = (1/N) Σ_i g(η_i) · β_k       where η_i = X_iβ, g = Λ(1-Λ) or φ
 *   ∂m_k/∂β_j = (1/N) Σ_i [ g'(η_i) X_ij β_k + g(η_i) · 1{j=k} ]
 *   V(m_k) = G_k · V(β) · G_k'
 *
 * Derivatives:
 *   logit:   g(η) = Λ(η)(1-Λ(η));    g'(η) = Λ(η)(1-Λ(η))(1-2Λ(η))
 *   probit:  g(η) = φ(η);             g'(η) = -η · φ(η)
 *   ols:     g(η) = 1;                g'(η) = 0
 */

/* The mean function of the last estimator and its first two derivatives
 * in the linear index: E(y) = m(eta).  Returns 0 when margins has no
 * mean function for the command. */
static int margins_g(const char *cmd, double eta, double *mean, double *g_val, double *g_deriv)
{
    if(!strcmp(cmd, "regress") || !strcmp(cmd, "xtreg") || !strcmp(cmd, "areg")
       || !strcmp(cmd, "ivregress") || !strcmp(cmd, "newey") || !strcmp(cmd, "xtivreg")){
        *mean = eta; *g_val = 1.0; *g_deriv = 0.0;
    } else if(!strcmp(cmd, "logit")){
        double L;
        if(eta >= 0){ double e = exp(-eta); L = 1.0/(1.0+e); }
        else        { double e = exp(eta);  L = e/(1.0+e);    }
        *mean    = L;
        *g_val   = L * (1.0 - L);
        *g_deriv = L * (1.0 - L) * (1.0 - 2.0*L);
    } else if(!strcmp(cmd, "probit")){
        double phi = tea_normal_pdf(eta);
        *mean    = tea_normal_cdf(eta);
        *g_val   = phi;
        *g_deriv = -eta * phi;
    } else if(!strcmp(cmd, "poisson")){
        double m = exp(eta);
        *mean = m; *g_val = m; *g_deriv = m;
    } else return 0;
    return 1;
}

/* ---- margins -------------------------------------------------------------
 * margins, dydx(*|varlist) [atmeans post]
 *
 * A coefficient's column is a product of parts: the indicator of a level
 * of a factor (2.era), a continuous variable (c.value, or a plain
 * regressor), or a column tea cannot take apart (L.x), which is treated
 * as a continuous variable of its own.
 *
 *   continuous x:  the derivative of E(y) with respect to x, through
 *                  every term x is in (x, c.x#c.x, 2.era#c.x), averaged
 *                  over the estimation sample;
 *   factor level:  the change in E(y) when every observation is moved
 *                  from the factor's base level to that level, averaged
 *                  over the estimation sample.
 *
 * Standard errors by the delta method.  post leaves the effects as
 * estimation results (_b[x], _se[x], test, lincom).  atmeans evaluates
 * at the means of the regressors and is for models without factor
 * variables or interactions. */
typedef struct { char kind; int var; long level; } MAtom;   /* 'L' level, 'C' continuous, 'O' opaque */
typedef struct { MAtom a[8]; int n; } MCol;

typedef struct {
    Frame *f; const Estimates *e; const MCol *cols; double **snap;
    const double *means;          /* atmeans: mean of every frame variable, else NULL */
    const double *snapmean;       /* atmeans: mean of every opaque column */
} MCtx;

/* value of atom at row i; *miss set when its variable is missing.
 * fv >= 0 overrides factor variable fv with level flev. */
static double matom_val(const MCtx *m, int j, const MAtom *a, size_t i, int fv, long flev, bool *miss)
{
    if(a->kind == 'O'){
        double v = m->means ? m->snapmean[j] : m->snap[j][i];
        if(sv_is_miss(v)) *miss = true;
        return v;
    }
    double v = m->means ? m->means[a->var] : m->f->vars[a->var].num[i];
    if(sv_is_miss(v)){ *miss = true; return 0; }
    if(a->kind == 'C') return v;
    if(a->var == fv) return flev == a->level ? 1.0 : 0.0;
    return (long)v == a->level && v == floor(v) ? 1.0 : 0.0;
}

static double mcol_val(const MCtx *m, int j, size_t i, int fv, long flev, bool *miss)
{
    double v = 1.0;
    for(int q = 0; q < m->cols[j].n; q++) v *= matom_val(m, j, &m->cols[j].a[q], i, fv, flev, miss);
    return v;
}

/* derivative of column j with respect to a continuous target: frame
 * variable cv (cv >= 0), or the opaque column oc */
static double mcol_deriv(const MCtx *m, int j, size_t i, int cv, int oc, bool *miss)
{
    const MCol *c = &m->cols[j];
    double d = 0;
    for(int q = 0; q < c->n; q++){
        bool hit = (c->a[q].kind == 'C' && cv >= 0 && c->a[q].var == cv)
                || (c->a[q].kind == 'O' && oc == j);
        if(!hit) continue;
        double p = 1.0;
        for(int r = 0; r < c->n; r++) if(r != q) p *= matom_val(m, j, &c->a[r], i, -1, 0, miss);
        d += p;
    }
    return d;
}

typedef struct { char kind; int var; int col; long level; long base; char name[40]; } MTarget;

int do_margins(Cmd *c)
{
    Estimates *e = c->ws->last_est;
    if(!e){ fprintf(stderr,"margins: no estimates available\n"); return 301; }
    bool atmeans = opt_present(c->options, "atmeans");
    bool post = opt_present(c->options, "post");
    { double a1, a2, a3;
      if(!margins_g(e->cmd, 0.0, &a1, &a2, &a3)){
          fprintf(stderr,"margins: not available after %s\n", e->cmd[0] ? e->cmd : "this command");
          return 198; } }

    char dydx_spec[1024] = "";
    bool has_dydx = opt_value(c->options, "dydx", dydx_spec, sizeof dydx_spec);
    if(!has_dydx){
        if(!c->options[0] && !c->varlist[0]){
            fprintf(stderr,"margins: with no dydx() option, would compute "
                           "predicted E[y] over the sample (not yet implemented).\n"
                           "        For v1, please use `margins, dydx(*)`.\n");
            return 198;
        }
        snprintf(dydx_spec, sizeof dydx_spec, "*");
    }
    if(!e->used){ fprintf(stderr,"margins: the data the model was estimated on are no longer in memory\n"
                           "    (they were replaced since: use, clear, restore, merge, reshape or collapse)\n"); return 198; }

    int K = e->K;
    Frame *f = c->f;
    MCol *cols = calloc((size_t)K, sizeof *cols);
    double **snap = calloc((size_t)K, sizeof(double*));
    int rc = 0;
    #define MARG_FREE() do{ for(int k_=0;k_<K;k_++) free(snap[k_]); free(snap); free(cols); }while(0)

    /* take every coefficient's column apart */
    bool structured = false;       /* a factor level or an interaction anywhere */
    for(int j = 0; j < K; j++){
        const char *nm = e->xnames[j];
        if(!strcmp(nm, "_cons")){ cols[j].n = 0; continue; }
        char buf[64]; snprintf(buf, sizeof buf, "%s", nm);
        bool ok = true; int n = 0;
        char *sv = NULL;
        for(char *t = strtok_r(buf, "#", &sv); t && ok; t = strtok_r(NULL, "#", &sv)){
            if(n >= 8){ ok = false; break; }
            MAtom a; memset(&a, 0, sizeof a);
            const char *vn = t;
            if(isdigit((unsigned char)t[0])){
                char *dot = NULL; long lv = strtol(t, &dot, 10);
                if(*dot != '.'){ ok = false; break; }
                a.kind = 'L'; a.level = lv; vn = dot + 1;
            } else {
                a.kind = 'C';
                if(t[0] == 'c' && t[1] == '.') vn = t + 2;
            }
            int vi = var_find(f, vn);
            if(vi < 0 || f->vars[vi].type != VT_NUM){ ok = false; break; }
            a.var = vi;
            cols[j].a[n++] = a;
        }
        if(ok && n > 0){
            cols[j].n = n;
            if(n > 1 || cols[j].a[0].kind == 'L') structured = true;
            continue;
        }
        /* not something to take apart (L.x, D.x): keep the column as it
         * is and treat it as a variable of its own */
        int *one = NULL; int temps = 0; const char *vlerr = NULL;
        int got = tsop_expand_varlist(f, nm, &one, &temps, &vlerr);
        if(got != 1 || !one){
            fprintf(stderr,"margins: %s not in current data\n", nm);
            tsop_drop_temps(f, temps); free(one); MARG_FREE(); return 111;
        }
        snap[j] = malloc((f->nobs ? f->nobs : 1) * sizeof(double));
        memcpy(snap[j], f->vars[one[0]].num, f->nobs * sizeof(double));
        tsop_drop_temps(f, temps); free(one);
        cols[j].n = 1; cols[j].a[0].kind = 'O'; cols[j].a[0].var = -1;
    }
    if(atmeans && structured){
        fprintf(stderr,"margins: atmeans is for models without factor variables or interactions;\n"
                       "         without it the effects are averaged over the sample\n");
        MARG_FREE(); return 198;
    }

    size_t Nfull = e->nobs_at_fit;
    if(Nfull > f->nobs) Nfull = f->nobs;
    MCtx M = { f, e, cols, snap, NULL, NULL };

    /* rows of the estimation sample with every part observed */
    char *rowok = calloc(Nfull ? Nfull : 1, 1);
    long N_used = 0;
    for(size_t i = 0; i < Nfull; i++){
        if(!e->used[i]) continue;
        bool miss = false;
        for(int j = 0; j < K && !miss; j++) if(!e->omitted[j]) (void)mcol_val(&M, j, i, -1, 0, &miss);
        if(!miss){ rowok[i] = 1; N_used++; }
    }
    if(N_used < 1){ fprintf(stderr,"margins: empty estimation sample\n"); free(rowok); MARG_FREE(); return 198; }

    /* the things an effect can be asked for */
    MTarget *tg = NULL; int ntg = 0, tcap = 0;
    #define TG_ADD(t_) do{ if(ntg == tcap){ tcap = tcap ? tcap*2 : 16; tg = realloc(tg, (size_t)tcap * sizeof *tg); } tg[ntg++] = (t_); }while(0)
    /* continuous variables, in the order the model has them */
    for(int j = 0; j < K; j++){
        if(e->omitted[j]) continue;
        for(int q = 0; q < cols[j].n; q++){
            const MAtom *a = &cols[j].a[q];
            if(a->kind == 'L') continue;
            bool seen = false;
            for(int t = 0; t < ntg; t++)
                if(tg[t].kind == 'C' && ((a->kind == 'C' && tg[t].var == a->var && tg[t].col < 0)
                                      || (a->kind == 'O' && tg[t].col == j))) seen = true;
            if(seen) continue;
            MTarget t; memset(&t, 0, sizeof t);
            t.kind = 'C'; t.var = a->kind == 'C' ? a->var : -1; t.col = a->kind == 'O' ? j : -1;
            snprintf(t.name, sizeof t.name, "%s", a->kind == 'C' ? f->vars[a->var].name : e->xnames[j]);
            TG_ADD(t);
        }
    }
    /* factor variables: the levels in the sample, less the base */
    for(int j = 0; j < K; j++){
        for(int q = 0; q < cols[j].n; q++){
            const MAtom *a = &cols[j].a[q];
            if(a->kind != 'L') continue;
            bool seen = false;
            for(int t = 0; t < ntg; t++) if(tg[t].kind == 'F' && tg[t].var == a->var) seen = true;
            if(seen) continue;
            /* levels observed in the sample */
            long *lv = NULL; int nl = 0, lcap = 0;
            for(size_t i = 0; i < Nfull; i++){
                if(!rowok[i]) continue;
                long x = (long)f->vars[a->var].num[i];
                bool have = false;
                for(int z = 0; z < nl; z++) if(lv[z] == x){ have = true; break; }
                if(have) continue;
                if(nl == lcap){ lcap = lcap ? lcap*2 : 16; lv = realloc(lv, (size_t)lcap * sizeof *lv); }
                lv[nl++] = x;
            }
            for(int x = 1; x < nl; x++){ long v = lv[x]; int y = x;
                while(y > 0 && lv[y-1] > v){ lv[y] = lv[y-1]; y--; } lv[y] = v; }
            /* the base: the smallest level with no coefficient of its own */
            long base = nl ? lv[0] : 0; bool found = false;
            for(int z = 0; z < nl && !found; z++){
                bool has_main = false;
                for(int k = 0; k < K; k++)
                    if(cols[k].n == 1 && cols[k].a[0].kind == 'L' && cols[k].a[0].var == a->var
                       && cols[k].a[0].level == lv[z] && !e->omitted[k]) has_main = true;
                if(!has_main){ base = lv[z]; found = true; }
            }
            for(int z = 0; z < nl; z++){
                if(lv[z] == base) continue;
                MTarget t; memset(&t, 0, sizeof t);
                t.kind = 'F'; t.var = a->var; t.col = -1; t.level = lv[z]; t.base = base;
                snprintf(t.name, sizeof t.name, "%ld.%s", lv[z], f->vars[a->var].name);
                TG_ADD(t);
            }
            if(nl < 2){      /* one level in the sample: nothing to compare; remember the variable */
                MTarget t; memset(&t, 0, sizeof t);
                t.kind = 'X'; t.var = a->var; t.col = -1;
                TG_ADD(t);
            }
            free(lv);
        }
    }

    /* which of them were asked for */
    bool *want = calloc((size_t)(ntg ? ntg : 1), sizeof(bool));
    if(!strcmp(dydx_spec, "*") || !strcmp(dydx_spec, "_all")){
        for(int t = 0; t < ntg; t++) want[t] = tg[t].kind != 'X';
    } else {
        char buf[1024]; snprintf(buf, sizeof buf, "%s", dydx_spec);
        char *sp = NULL;
        for(char *t = strtok_r(buf, " ,", &sp); t && !rc; t = strtok_r(NULL, " ,", &sp)){
            if(!strcmp(t, "_cons")){ fprintf(stderr,"margins: dydx(_cons) doesn't make sense\n"); rc = 198; break; }
            const char *nm = t; int hit = 0;
            if(!strncmp(t, "c.", 2) || !strncmp(t, "i.", 2)) nm = t + 2;
            for(int q = 0; q < ntg; q++){
                if(tg[q].kind == 'X') continue;
                bool m1 = !strcmp(tg[q].name, t) || !strcmp(tg[q].name, nm);            /* x, c.x, L.x, 2.era */
                bool m2 = tg[q].kind == 'F' && !strcmp(f->vars[tg[q].var].name, nm);    /* era, i.era: every level */
                if(m1 || m2){ want[q] = true; hit++; }
            }
            if(!hit){
                if(strchr(t, '#'))
                    fprintf(stderr,"margins: %s is an interaction; ask for the effect of a variable in it\n", t);
                else fprintf(stderr,"margins: %s is not a variable of the model\n", t);
                rc = 111;
            }
        }
    }
    int n_want = 0; for(int t = 0; t < ntg; t++) if(want[t]) n_want++;
    if(!rc && n_want < 1){ fprintf(stderr,"margins: no variables to compute effects for\n"); rc = 198; }
    if(rc){ free(want); free(tg); free(rowok); MARG_FREE(); return rc; }

    /* atmeans: one evaluation, at the means */
    double *means = NULL, *snapmean = NULL;
    if(atmeans){
        means = calloc((size_t)(f->nvar ? f->nvar : 1), sizeof(double));
        snapmean = calloc((size_t)K, sizeof(double));
        for(int v = 0; v < f->nvar; v++){
            if(f->vars[v].type != VT_NUM) continue;
            double s = 0;
            for(size_t i = 0; i < Nfull; i++) if(rowok[i]) s += f->vars[v].num[i];
            means[v] = s / (double)N_used;
        }
        for(int j = 0; j < K; j++) if(snap[j]){
            double s = 0;
            for(size_t i = 0; i < Nfull; i++) if(rowok[i]) s += snap[j][i];
            snapmean[j] = s / (double)N_used;
        }
        M.means = means; M.snapmean = snapmean;
    }

    /* effects and their gradients in the coefficients */
    double *mvec = calloc((size_t)ntg, sizeof(double));
    double *G = calloc((size_t)ntg * (size_t)K, sizeof(double));
    double *x = malloc((size_t)K * sizeof(double)), *d = malloc((size_t)K * sizeof(double));
    double *xb = malloc((size_t)K * sizeof(double));
    long n_eval = 0;
    for(size_t i = 0; i < Nfull; i++){
        if(!rowok[i]) continue;
        bool miss = false;
        double eta = 0;
        for(int j = 0; j < K; j++){ x[j] = e->omitted[j] ? 0 : mcol_val(&M, j, i, -1, 0, &miss); eta += e->b[j] * x[j]; }
        double mu, g1, g2; margins_g(e->cmd, eta, &mu, &g1, &g2);
        for(int t = 0; t < ntg; t++){
            if(!want[t]) continue;
            if(tg[t].kind == 'C'){
                double D = 0;
                for(int j = 0; j < K; j++){
                    d[j] = e->omitted[j] ? 0 : mcol_deriv(&M, j, i, tg[t].var, tg[t].col, &miss);
                    D += e->b[j] * d[j];
                }
                mvec[t] += g1 * D;
                for(int j = 0; j < K; j++) if(!e->omitted[j])
                    G[(size_t)t*K + j] += g2 * x[j] * D + g1 * d[j];
            } else {
                double etaL = 0, etaB = 0;
                for(int j = 0; j < K; j++){
                    d[j]  = e->omitted[j] ? 0 : mcol_val(&M, j, i, tg[t].var, tg[t].level, &miss);
                    xb[j] = e->omitted[j] ? 0 : mcol_val(&M, j, i, tg[t].var, tg[t].base, &miss);
                    etaL += e->b[j] * d[j]; etaB += e->b[j] * xb[j];
                }
                double muL, g1L, g2L, muB, g1B, g2B;
                margins_g(e->cmd, etaL, &muL, &g1L, &g2L);
                margins_g(e->cmd, etaB, &muB, &g1B, &g2B);
                mvec[t] += muL - muB;
                for(int j = 0; j < K; j++) if(!e->omitted[j])
                    G[(size_t)t*K + j] += g1L * d[j] - g1B * xb[j];
            }
        }
        n_eval++;
        if(atmeans) break;
    }
    for(int t = 0; t < ntg; t++){
        mvec[t] /= (double)n_eval;
        for(int j = 0; j < K; j++) G[(size_t)t*K + j] /= (double)n_eval;
    }
    free(x); free(d); free(xb);

    /* delta method: Vm = G V G' over the effects asked for */
    double *Vm = calloc((size_t)ntg * (size_t)ntg, sizeof(double));
    double *GV = calloc((size_t)K, sizeof(double));
    for(int t = 0; t < ntg; t++){
        if(!want[t]) continue;
        for(int j = 0; j < K; j++){
            double s = 0;
            for(int a = 0; a < K; a++) s += G[(size_t)t*K + a] * e->V[(size_t)a*K + j];
            GV[j] = s;
        }
        for(int u = 0; u < ntg; u++){
            if(!want[u]) continue;
            double s = 0;
            for(int j = 0; j < K; j++) s += GV[j] * G[(size_t)u*K + j];
            Vm[(size_t)t*ntg + u] = s;
        }
    }
    free(GV);

    if(!c->quiet){
        bool any_f = false;
        for(int t = 0; t < ntg; t++) if(want[t] && tg[t].kind == 'F') any_f = true;
        printf("\n");
        const char *kind_lbl = atmeans ? "evaluated at the sample means" : "averaged over the sample";
        const char *outcome_lbl =
            (!strcmp(e->cmd,"logit") || !strcmp(e->cmd,"probit")) ? "Pr(y)" : "E(y)";
        printf("Marginal effects                                Observations    = %8ld\n", N_used);
        printf("Standard errors: delta method, %s covariance\n", e->se_kind==SE_ROBUST?"robust":
                                   e->se_kind==SE_CLUSTER?"cluster-robust":"observed-information");
        printf("Effect on: %s\n", outcome_lbl);
        printf("With respect to: %s (%s)\n", dydx_spec, kind_lbl);
        printf("\n");
        printf("------------------------------------------------------------------------------\n");
        printf("             |      dy/dx  Std. error      z p-value   lower 95%%   upper 95%%\n");
        printf("-------------+----------------------------------------------------------------\n");
        double zcrit = tea_invnormal(0.975);
        for(int t = 0; t < ntg; t++){
            if(!want[t]) continue;
            double v = Vm[(size_t)t*ntg + t];
            double se = v > 0 ? sqrt(v) : 0;
            double z  = se>0 ? mvec[t]/se : 0;
            double p  = se>0 ? 2.0*(1.0 - tea_normal_cdf(fabs(z))) : 1.0;
            printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", tg[t].name, gfit(mvec[t],9), gfit(se,9), z, p,
                   gfit(mvec[t] - zcrit*se,9), gfit(mvec[t] + zcrit*se,9));
        }
        printf("------------------------------------------------------------------------------\n");
        if(any_f) printf("For a factor level, dy/dx is the change from the base level.\n");
    }

    char bb[32];
    snprintf(bb,sizeof bb,"%ld",N_used); mac_set(&c->ip->rret,"r(N)",bb);

    if(post){
        /* the effects become the estimation results */
        Estimates *pe = est_new();
        snprintf(pe->cmd, sizeof pe->cmd, "margins");
        snprintf(pe->depvar, sizeof pe->depvar, "%s", e->depvar);
        pe->K = n_want;
        pe->xnames = calloc((size_t)n_want, sizeof *pe->xnames);
        pe->omitted = calloc((size_t)n_want, sizeof(int));
        pe->b = calloc((size_t)n_want, sizeof(double));
        pe->V = calloc((size_t)n_want * (size_t)n_want, sizeof(double));
        int a = 0;
        for(int t = 0; t < ntg; t++){
            if(!want[t]) continue;
            snprintf(pe->xnames[a], 33, "%s", tg[t].name);
            pe->b[a] = mvec[t];
            int b2 = 0;
            for(int u = 0; u < ntg; u++){
                if(!want[u]) continue;
                pe->V[(size_t)a*n_want + b2] = Vm[(size_t)t*ntg + u];
                b2++;
            }
            a++;
        }
        pe->N = N_used; pe->use_z = 1; pe->se_kind = e->se_kind;
        pe->nobs_at_fit = e->nobs_at_fit;
        if(e->used){ pe->used = malloc(e->nobs_at_fit ? e->nobs_at_fit : 1); memcpy(pe->used, e->used, e->nobs_at_fit); }
        snprintf(pe->fitted_frame, sizeof pe->fitted_frame, "%s", e->fitted_frame);
        est_free(c->ws->last_est);
        c->ws->last_est = pe;
        snprintf(bb,sizeof bb,"%ld",N_used); mac_set(&c->ip->rret,"e(N)",bb);
        store_coef_macros(pe, &c->ip->rret);
    }

    free(Vm); free(mvec); free(G); free(means); free(snapmean);
    free(want); free(tg); free(rowok);
    MARG_FREE();
    #undef MARG_FREE
    #undef TG_ADD
    return 0;
}

/* ---- ivregress 2sls --------------------------------------------------- */
/*
 * Syntax: ivregress 2sls y [exog_vars] (endog_vars = instruments) [exog_vars]
 *                       [if] [in] [, vce(robust|cluster v)]
 *
 * Exogenous regressors may be written before the parenthesis, after
 * it, or both; the table lists them in the order they were written.
 * Sample: rows with y, every regressor and every instrument observed.
 * Weights are refused by the dispatcher (they are not implemented).
 *
 * Two-stage least squares.  Let:
 *   y       : dependent variable
 *   X_1     : included exogenous regressors (+ _cons unless noconstant)
 *   X_2     : endogenous regressors (inside the paren on the LHS of =)
 *   Z       : excluded instruments (inside the paren on the RHS of =)
 *   W = [X_1, Z]   the "instrument matrix" used in the first stage
 *
 * First stage: for each column of X_2, regress on W → X̂_2 = P_W X_2
 *   where P_W = W(W'W)^{-1}W'.
 * Second stage: β = (X̂'X̂)^{-1} X̂'y, where X̂ = [X_1, X̂_2].
 *   Equivalent to:  β = (X' P_W X)^{-1} X' P_W y.
 *
 * Residuals for SE: ε̂ = y - X β  (using *original* X, not X̂).
 * Classical SE: σ̂² (X̂'X̂)^{-1} with σ̂² = ε̂'ε̂ / (N - K).
 * Robust SE:    HC1 sandwich (X̂'X̂)^{-1} · (X̂' diag(ε̂²) X̂) · (X̂'X̂)^{-1}.
 *
 * First-stage diagnostic: for each endog var, regress on W and report
 * the joint F-statistic for the excluded instruments Z (test that
 * Z has explanatory power conditional on X_1).  We report the
 * minimum across endog vars — the weak-instrument worry case.
 */
int do_ivregress(Cmd *c)
{
    if(!c->varlist[0]){
        fprintf(stderr,"ivregress: depvar + spec required\n");
        return 198;
    }

    /* Stata syntax requires "2sls" as the first token */
    char vbuf[2048]; snprintf(vbuf, sizeof vbuf, "%s", c->varlist);
    char *p = vbuf;
    while(*p == ' ') p++;
    char first[16] = "";
    int j = 0;
    while(*p && *p != ' ' && j < 15) first[j++] = *p++;
    first[j] = 0;
    if(strcmp(first, "2sls") != 0){
        fprintf(stderr,"ivregress: only '2sls' estimator supported in v1.0\n");
        return 198;
    }
    while(*p == ' ') p++;

    /* depvar */
    char depvar[64] = "";
    j = 0;
    while(*p && *p != ' ' && j < 63) depvar[j++] = *p++;
    depvar[j] = 0;
    while(*p == ' ') p++;
    if(!depvar[0]){
        fprintf(stderr,"ivregress: depvar required\n");
        return 198;
    }

    /* The rest contains exogenous regressors and a (endog = instruments)
     * group.  Walk forward collecting exog tokens until we hit '(';
     * then split inside the paren at '='. */
    char exog[1024] = "";
    char endog[512] = "";
    char instr[512] = "";
    size_t exog_n = 0;
    while(*p && *p != '('){
        if(exog_n + 1 < sizeof exog) exog[exog_n++] = *p;
        p++;
    }
    exog[exog_n] = 0;
    if(*p != '('){
        fprintf(stderr,"ivregress: missing (endog = instruments) group\n");
        return 198;
    }
    p++; /* past '(' */
    /* split at '=' */
    const char *eq = strchr(p, '=');
    const char *rp = strchr(p, ')');
    if(!eq || !rp || eq > rp){
        fprintf(stderr,"ivregress: malformed (endog = instruments) syntax\n");
        return 198;
    }
    /* endog spec is p..eq-1 */
    int len_endog = (int)(eq - p);
    if(len_endog >= (int)sizeof endog) len_endog = (int)sizeof endog - 1;
    memcpy(endog, p, len_endog); endog[len_endog] = 0;
    /* instr spec is eq+1..rp-1 */
    int len_instr = (int)(rp - eq - 1);
    if(len_instr >= (int)sizeof instr) len_instr = (int)sizeof instr - 1;
    memcpy(instr, eq + 1, len_instr); instr[len_instr] = 0;

    /* whatever follows the group is more exogenous regressors:
     *     ivregress 2sls y (x = z1 z2) w1 w2
     * (these were dropped without a word before v1.6.65) */
    {
        const char *rest = rp + 1;
        if(strchr(rest, '(')){
            fprintf(stderr,"ivregress: only one (endog = instruments) group is allowed\n");
            return 198;
        }
        while(*rest == ' ') rest++;
        if(*rest){
            size_t L = strlen(exog);
            snprintf(exog + L, sizeof exog - L, " %s", rest);
        }
    }

    bool noconst = opt_present(c->options,"noconstant") || opt_present(c->options,"nocons");
    SeKind se_kind = SE_CLASSICAL;
    char clvar[33] = "";
    if(opt_value(c->options,"cluster",clvar,sizeof clvar)){ se_kind = SE_CLUSTER; }
    else if(opt_present(c->options,"robust")||opt_present(c->options,"vce")){
        char vce[64]=""; opt_value(c->options,"vce",vce,sizeof vce);
        if(vce[0]==0 || !strcmp(vce,"robust") || !strcmp(vce,"hc1")) se_kind = SE_ROBUST;
        else if(!strncmp(vce,"cluster",7)){ se_kind = SE_CLUSTER;
            char *p2=vce+7; while(*p2==' ')p2++; snprintf(clvar,33,"%s",p2); }
        else se_kind = SE_ROBUST;
    }

    /* Resolve the four lists into variable indices.  Expand TS-ops /
     * factor-vars in each. */
    int n_temps = 0;
    int *yi = NULL, *exi = NULL, *eni = NULL, *zi = NULL;
    int n_y, n_ex = 0, n_en, n_z;
    const char *vlerr = NULL;
    n_y = tsop_expand_varlist(c->f, depvar, &yi, &n_temps, &vlerr);
    if(n_y != 1){
        fprintf(stderr,"ivregress: depvar must resolve to one variable%s%s\n",
                vlerr ? " (" : "", vlerr ? vlerr : "");
        if(vlerr) fprintf(stderr,")\n");
        free(yi); tsop_drop_temps(c->f, n_temps); return 198;
    }
    int t2 = 0;
    if(exog[0]){
        n_ex = tsop_expand_varlist(c->f, exog, &exi, &t2, &vlerr);
        if(n_ex < 0){
            fprintf(stderr,"ivregress: bad exog %s\n", vlerr?vlerr:"");
            free(yi); free(exi); tsop_drop_temps(c->f, n_temps + t2); return 198;
        }
        n_temps += t2;
    }
    n_en = tsop_expand_varlist(c->f, endog, &eni, &t2, &vlerr);
    if(n_en < 1){
        fprintf(stderr,"ivregress: at least one endog variable required\n");
        free(yi); free(exi); free(eni); tsop_drop_temps(c->f, n_temps + t2); return 198;
    }
    n_temps += t2;
    n_z = tsop_expand_varlist(c->f, instr, &zi, &t2, &vlerr);
    if(n_z < 1){
        fprintf(stderr,"ivregress: at least one instrument required\n");
        free(yi); free(exi); free(eni); free(zi);
        tsop_drop_temps(c->f, n_temps + t2); return 198;
    }
    n_temps += t2;

    /* Order condition: need at least as many instruments as endog vars. */
    if(n_z < n_en){
        fprintf(stderr,"ivregress: order condition fails — need >= %d instruments, have %d\n",
                n_en, n_z);
        free(yi); free(exi); free(eni); free(zi);
        tsop_drop_temps(c->f, n_temps); return 198;
    }

    /* Build a combined "X" matrix [exog | endog | _cons?] for the main
     * regression.  We use build_design as the workhorse; it handles
     * missing-row dropping uniformly and gives us a clean N×K matrix. */
    int *all_x = malloc((n_ex + n_en) * sizeof(int));
    for(int k = 0; k < n_ex; k++) all_x[k] = exi[k];
    for(int k = 0; k < n_en; k++) all_x[n_ex + k] = eni[k];

    Design D;
    const char *err = NULL;
    /* the instruments are not columns of X, but a row with a missing
     * instrument cannot enter the first stage, so they take part in
     * the listwise deletion */
    if(build_design_req(c->f, yi[0], all_x, n_ex + n_en, zi, n_z,
                    c->ifexp[0]?c->ifexp:NULL, c->in_lo, c->in_hi,
                    NULL, 0,
                    !noconst, &D, &err)){
        fprintf(stderr,"ivregress: %s\n", err?err:"build failed");
        free(all_x); free(yi); free(exi); free(eni); free(zi);
        tsop_drop_temps(c->f, n_temps); return 198;
    }
    free(all_x); free(yi);
    /* collinear regressors: one of each collinear set is left out, as
     * Stata does (the sixth comparison; before v1.6.72 tea stopped with
     * an error).  The endogenous variables are taken first, then the
     * exogenous ones in the order written, and a variable that can be
     * written in terms of those before it goes: of `capital vc (value =
     * ...)' with vc = value + capital it is vc.  The variable took part
     * in the listwise deletion, so the sample is the one Stata uses; it
     * leaves the model and the instrument list, and comes back at the
     * end with a coefficient of 0. */
    int Kfull_iv = (int)D.K;
    int *om_iv = calloc((size_t)(Kfull_iv > 0 ? Kfull_iv : 1), sizeof(int));
    char (*names_iv)[33] = malloc((size_t)(Kfull_iv > 0 ? Kfull_iv : 1) * sizeof *names_iv);
    memcpy(names_iv, D.xnames, (size_t)Kfull_iv * sizeof *names_iv);
    int n_om_iv = 0;
    {
        int Kc = Kfull_iv, *perm = malloc((size_t)(Kc > 0 ? Kc : 1) * sizeof(int)), np = 0;
        for(int k = 0; k < n_en; k++) perm[np++] = n_ex + k;
        for(int k = 0; k < n_ex; k++) perm[np++] = k;
        if(D.has_cons) perm[np++] = Kc - 1;
        double *Xp = malloc((size_t)D.N * (size_t)(Kc > 0 ? Kc : 1) * sizeof(double));
        int *omp = calloc((size_t)(Kc > 0 ? Kc : 1), sizeof(int));
        for(int q = 0; q < np; q++)
            memcpy(Xp + (size_t)q * D.N, D.X + (size_t)perm[q] * D.N, (size_t)D.N * sizeof(double));
        n_om_iv = tea_collinear_omit(Xp, D.N, np, D.has_cons ? np - 1 : -1, -1, 0, omp);
        for(int q = 0; q < np; q++) if(omp[q]) om_iv[perm[q]] = 1;
        free(Xp); free(omp); free(perm);
    }
    if(n_om_iv > 0){
        int w = 0, ne2 = 0, nn2 = 0;
        for(int k = 0; k < Kfull_iv; k++){
            if(om_iv[k]){
                if(!c->quiet) printf("note: %s omitted because of collinearity\n", names_iv[k]);
                continue;
            }
            if(w != k){
                memcpy(D.X + (size_t)w * D.N, D.X + (size_t)k * D.N, (size_t)D.N * sizeof(double));
                memcpy(D.xnames[w], D.xnames[k], sizeof D.xnames[w]);
            }
            if(k < n_ex) exi[ne2++] = exi[k];
            else if(k < n_ex + n_en) eni[nn2++] = eni[k - n_ex];
            w++;
        }
        D.K = w; n_ex = ne2; n_en = nn2;
        if(n_en < 1){
            fprintf(stderr,"ivregress: no endogenous regressor is left after the collinear ones are omitted\n");
            free(om_iv); free(names_iv); free(exi); free(eni); free(zi);
            design_free(&D);
            tsop_drop_temps(c->f, n_temps); return 198;
        }
    }
    if(D.N <= (long)(n_ex + n_z + (noconst ? 0 : 1))){
        fprintf(stderr,"ivregress: too few observations for the first stage "
                       "(%ld rows, %d instruments)\n",
                D.N, n_ex + n_z + (noconst ? 0 : 1));
        free(exi); free(eni); free(zi); free(om_iv); free(names_iv);
        design_free(&D); tsop_drop_temps(c->f, n_temps); return 2001;
    }

    /* D.X is N×K column-major:
     *   cols [0,        n_ex)         = exog
     *   cols [n_ex,     n_ex+n_en)    = endog (we'll replace these with fitted)
     *   col   K-1 if has_cons         = ones
     * D.K = n_ex + n_en + (has_cons ? 1 : 0).
     * D.xnames has the correct labels already. */
    long N = D.N;
    int K = (int)D.K;
    int K_inst = n_ex + n_z + (noconst ? 0 : 1);   /* W = [exog, Z, _cons] */

    /* Build W = [exog | Z | _cons].  Same rows as D (via D.used). */
    double *W = malloc((size_t)N * K_inst * sizeof(double));
    long row = 0;
    for(size_t i = 0; i < D.nobs_full; i++){
        if(!D.used[i]) continue;
        int col = 0;
        for(int k = 0; k < n_ex; k++) W[(size_t)col * N + row] = c->f->vars[exi[k]].num[i], col++;
        for(int k = 0; k < n_z;  k++) W[(size_t)col * N + row] = c->f->vars[zi[k]].num[i],  col++;
        if(!noconst) W[(size_t)col * N + row] = 1.0;
        row++;
    }

    /* First stage: for each endog column j (which is D.X col n_ex+j),
     * regress on W and replace it with fitted values.  Also compute
     * the first-stage F-stat for the excluded instruments Z. */
    double *X_orig = malloc((size_t)N * K * sizeof(double));
    memcpy(X_orig, D.X, (size_t)N * K * sizeof(double));

    /* Solve W' W β_w = W' x_endog  via dgels */
    double min_fstat = INFINITY;
    int min_fstat_endog = -1;
    for(int jx = 0; jx < n_en; jx++){
        int col_in_X = n_ex + jx;
        double *xj = malloc(N * sizeof(double));
        memcpy(xj, &X_orig[(size_t)col_in_X * N], N * sizeof(double));
        double *Wc = malloc((size_t)N * K_inst * sizeof(double));
        memcpy(Wc, W, (size_t)N * K_inst * sizeof(double));
        double *yc = malloc(N * sizeof(double));
        memcpy(yc, xj, N * sizeof(double));
        int info = LAPACKE_dgels(LAPACK_COL_MAJOR, 'N',
                                 N, K_inst, 1, Wc, N, yc, N);
        if(info){
            fprintf(stderr,"ivregress: first-stage solve failed (info=%d)\n", info);
            free(xj); free(Wc); free(yc); free(X_orig); free(W);
            free(exi); free(eni); free(zi); free(om_iv); free(names_iv);
            design_free(&D); tsop_drop_temps(c->f, n_temps); return 198;
        }
        /* yc[0..K_inst-1] is β; compute fitted x_hat = W·β and replace */
        double *x_hat = D.X + (size_t)col_in_X * N;
        for(long i = 0; i < N; i++){
            double sum = 0;
            for(int k = 0; k < K_inst; k++) sum += W[(size_t)k*N + i] * yc[k];
            x_hat[i] = sum;
        }
        /* First-stage F-stat for excluded instruments Z (cols n_ex..n_ex+n_z-1):
         * Restricted RSS = RSS when those coefficients are zero (i.e., regress
         *   x_endog on [exog, _cons] only).
         * Unrestricted RSS = RSS using full W.
         * F = ((R - U) / q) / (U / (N - K_inst)) with q = n_z. */
        double rss_u = 0;
        for(long i = 0; i < N; i++){
            double e = xj[i] - x_hat[i];
            rss_u += e * e;
        }
        /* Restricted: regress xj on [exog, _cons].  Just do another dgels. */
        int K_restr = n_ex + (noconst ? 0 : 1);
        double rss_r;
        if(K_restr == 0){
            /* No constant either: restricted model has no regressors, RSS = sum xj². */
            rss_r = 0;
            for(long i = 0; i < N; i++) rss_r += xj[i] * xj[i];
        } else {
            double *Wr = malloc((size_t)N * K_restr * sizeof(double));
            int rcol = 0;
            for(int k = 0; k < n_ex; k++){ memcpy(Wr + (size_t)rcol*N, W + (size_t)k*N, N*sizeof(double)); rcol++; }
            if(!noconst) for(long i = 0; i < N; i++) Wr[(size_t)rcol*N + i] = 1.0;
            double *yr = malloc(N * sizeof(double));
            memcpy(yr, xj, N * sizeof(double));
            int info_r = LAPACKE_dgels(LAPACK_COL_MAJOR, 'N',
                                       N, K_restr, 1, Wr, N, yr, N);
            if(info_r){
                rss_r = rss_u;  /* defensive */
            } else {
                /* Re-evaluate residuals using Wr × yr (only first K_restr) */
                /* Need original Wr columns for the multiplication; dgels destroyed them.
                 * Use the columns of W directly. */
                rss_r = 0;
                for(long i = 0; i < N; i++){
                    double pred = 0;
                    int rc2 = 0;
                    for(int k = 0; k < n_ex; k++){ pred += W[(size_t)k*N + i] * yr[rc2]; rc2++; }
                    if(!noconst){ pred += yr[rc2]; }
                    double e = xj[i] - pred;
                    rss_r += e * e;
                }
            }
            free(Wr); free(yr);
        }
        double q = (double)n_z;
        double df_resid = (double)(N - K_inst);
        double fstat = 0;
        if(df_resid > 0 && rss_u > 0)
            fstat = ((rss_r - rss_u) / q) / (rss_u / df_resid);
        if(fstat < min_fstat){ min_fstat = fstat; min_fstat_endog = jx; }
        free(xj); free(Wc); free(yc);
    }

    /* Second stage: β = (X̂'X̂)^{-1} X̂'y.  Use dgels. */
    double *Xfit_c = malloc((size_t)N * K * sizeof(double));
    memcpy(Xfit_c, D.X, (size_t)N * K * sizeof(double));
    double *yfit_c = malloc(N * sizeof(double));
    memcpy(yfit_c, D.y, N * sizeof(double));
    int info2 = LAPACKE_dgels(LAPACK_COL_MAJOR, 'N', N, K, 1, Xfit_c, N, yfit_c, N);
    if(info2){
        fprintf(stderr,"ivregress: second-stage solve failed (info=%d)\n", info2);
        free(Xfit_c); free(yfit_c); free(X_orig); free(W);
        free(exi); free(eni); free(zi); free(om_iv); free(names_iv);
        design_free(&D); tsop_drop_temps(c->f, n_temps); return 198;
    }
    double *b = malloc(K * sizeof(double));
    memcpy(b, yfit_c, K * sizeof(double));
    free(Xfit_c); free(yfit_c);

    /* Residuals using ORIGINAL X (not fitted). */
    double *resid = malloc(N * sizeof(double));
    double rss = 0;
    for(long i = 0; i < N; i++){
        double xb = 0;
        for(int k = 0; k < K; k++) xb += X_orig[(size_t)k*N + i] * b[k];
        resid[i] = D.y[i] - xb;
        rss += resid[i] * resid[i];
    }
    /* Finite-sample corrections.  By default there are none: the residual
     * variance is RSS/N, the robust and clustered sandwiches carry no
     * factor, and the table reports z.  With the option `small` the
     * variance is RSS/(N-K), the robust form is scaled by N/(N-K), the
     * clustered form by G/(G-1) * (N-1)/(N-K), and the table reports t.
     * (Before v1.6.66 tea always applied the small-sample factors while
     * reporting z; the first comparison with Stata showed its default is
     * the uncorrected form.) */
    bool small = opt_present(c->options, "small");
    long df_r = N - K;
    double sigma2 = small ? (df_r > 0 ? rss / df_r : 0) : rss / (double)N;

    /* SE: classical, robust, or cluster.  All use X̂ (fitted) in the
     * outer (X̂'X̂)^{-1} part, and residuals from original X in the
     * meat.  This is the standard 2SLS variance formula. */
    /* (X̂'X̂)^{-1} */
    double *XtX = malloc((size_t)K*K*sizeof(double));
    for(int i = 0; i < K; i++) for(int jj = 0; jj < K; jj++){
        double s = 0;
        for(long n = 0; n < N; n++) s += D.X[(size_t)i*N + n] * D.X[(size_t)jj*N + n];
        XtX[(size_t)jj*K + i] = s;
    }
    double *A = malloc((size_t)K*K*sizeof(double));   /* (X̂'X̂)^{-1} */
    memcpy(A, XtX, (size_t)K*K*sizeof(double));
    int inv_info = LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', K, A, K);
    if(inv_info == 0) inv_info = LAPACKE_dpotri(LAPACK_COL_MAJOR, 'U', K, A, K);
    if(inv_info){
        fprintf(stderr,"ivregress: (X'X) singular — likely collinearity or weak instruments\n");
        free(b); free(resid); free(XtX); free(A); free(X_orig); free(W);
        free(exi); free(eni); free(zi); free(om_iv); free(names_iv);
        design_free(&D); tsop_drop_temps(c->f, n_temps); return 198;
    }
    for(int i = 0; i < K; i++) for(int jj = i+1; jj < K; jj++)
        A[(size_t)i*K + jj] = A[(size_t)jj*K + i];

    double *V = malloc((size_t)K*K*sizeof(double));
    long n_cluster_groups = 0;
    if(se_kind == SE_CLASSICAL){
        for(long k = 0; k < (long)K*K; k++) V[k] = A[k] * sigma2;
    } else {
        /* Sandwich: V = A · B · A where B depends on robust/cluster */
        double *B = calloc((size_t)K*K, sizeof(double));
        if(se_kind == SE_ROBUST){
            for(int i = 0; i < K; i++) for(int jj = 0; jj < K; jj++){
                double s = 0;
                for(long n = 0; n < N; n++)
                    s += D.X[(size_t)i*N + n] * resid[n] * resid[n] * D.X[(size_t)jj*N + n];
                B[(size_t)i*K + jj] = s;
            }
            double hc1 = small ? (double)N / (double)(N - K) : 1.0;
            for(long k = 0; k < (long)K*K; k++) B[k] *= hc1;
        } else {
            /* cluster */
            int cvi = var_find(c->f, clvar);
            if(cvi < 0){
                fprintf(stderr,"ivregress: cluster var %s not found\n", clvar);
                free(B); free(V); free(b); free(resid); free(XtX); free(A);
                free(X_orig); free(W); free(exi); free(eni); free(zi); free(om_iv); free(names_iv);
                design_free(&D); tsop_drop_temps(c->f, n_temps); return 111;
            }
            /* Build cluster id per row */
            long *cid = malloc(N * sizeof(long));
            Variable *cv = &c->f->vars[cvi];
            double *seen_d = NULL; char **seen_s = NULL;
            long row2 = 0;
            for(size_t i = 0; i < D.nobs_full; i++){
                if(!D.used[i]) continue;
                long g = -1;
                if(cv->type == VT_NUM){
                    double v = cv->num[i];
                    for(long k = 0; k < n_cluster_groups; k++)
                        if(seen_d[k] == v){ g = k; break; }
                    if(g < 0){
                        seen_d = realloc(seen_d, (n_cluster_groups+1)*sizeof(double));
                        seen_d[n_cluster_groups] = v;
                        g = n_cluster_groups++;
                    }
                } else {
                    const char *v = cv->str[i] ? cv->str[i] : "";
                    for(long k = 0; k < n_cluster_groups; k++)
                        if(!strcmp(seen_s[k], v)){ g = k; break; }
                    if(g < 0){
                        seen_s = realloc(seen_s, (n_cluster_groups+1)*sizeof(char*));
                        seen_s[n_cluster_groups] = strdup(v);
                        g = n_cluster_groups++;
                    }
                }
                cid[row2++] = g;
            }
            free(seen_d);
            if(seen_s){ for(long k=0;k<n_cluster_groups;k++) free(seen_s[k]); free(seen_s); }

            double *u = calloc((size_t)n_cluster_groups*K, sizeof(double));
            for(long n = 0; n < N; n++){
                long g = cid[n];
                for(int k = 0; k < K; k++)
                    u[(size_t)g*K + k] += D.X[(size_t)k*N + n] * resid[n];
            }
            for(int i = 0; i < K; i++) for(int jj = 0; jj < K; jj++){
                double s = 0;
                for(long g = 0; g < n_cluster_groups; g++)
                    s += u[(size_t)g*K + i] * u[(size_t)g*K + jj];
                B[(size_t)i*K + jj] = s;
            }
            free(u);
            double adj = small ? (double)n_cluster_groups / (n_cluster_groups - 1)
                                 * (double)(N - 1) / (N - K)
                               : 1.0;
            for(long k = 0; k < (long)K*K; k++) B[k] *= adj;
            free(cid);
        }
        /* V = A B A */
        double *AB = calloc((size_t)K*K, sizeof(double));
        for(int i = 0; i < K; i++) for(int jj = 0; jj < K; jj++){
            double s = 0;
            for(int k = 0; k < K; k++) s += A[(size_t)i*K + k] * B[(size_t)k*K + jj];
            AB[(size_t)i*K + jj] = s;
        }
        for(int i = 0; i < K; i++) for(int jj = 0; jj < K; jj++){
            double s = 0;
            for(int k = 0; k < K; k++) s += AB[(size_t)i*K + k] * A[(size_t)k*K + jj];
            V[(size_t)i*K + jj] = s;
        }
        free(AB); free(B);
    }

    /* Pseudo-R² for 2SLS (since the classical R² doesn't really work
     * with endogenous regressors).  Use 1 - RSS/TSS with TSS centered
     * around y-bar.  Stata reports this — call it "uncentered" only if
     * no constant. */
    double ybar = 0;
    for(long i = 0; i < N; i++) ybar += D.y[i];
    ybar /= N;
    double tss = 0;
    for(long i = 0; i < N; i++){ double d = D.y[i] - ybar; tss += d * d; }
    double r2 = (tss > 0) ? 1.0 - rss / tss : 0;
    double rmse = sqrt(sigma2);

    /* Populate Estimates. */
    Estimates *e = est_new();
    snprintf(e->cmd, sizeof e->cmd, "ivregress");
    snprintf(e->depvar, sizeof e->depvar, "%s", depvar);
    /* back to the full list: an omitted variable has coefficient and
     * variance 0 */
    if(n_om_iv > 0){
        double *bF = calloc((size_t)Kfull_iv, sizeof(double));
        double *VF = calloc((size_t)Kfull_iv * Kfull_iv, sizeof(double));
        int *pos = malloc((size_t)Kfull_iv * sizeof(int)), w = 0;
        for(int k = 0; k < Kfull_iv; k++) pos[k] = om_iv[k] ? -1 : w++;
        for(int i = 0; i < Kfull_iv; i++){
            if(pos[i] < 0) continue;
            bF[i] = b[pos[i]];
            for(int jj = 0; jj < Kfull_iv; jj++)
                if(pos[jj] >= 0) VF[(size_t)jj*Kfull_iv + i] = V[(size_t)pos[jj]*K + pos[i]];
        }
        free(pos); free(b); free(V);
        b = bF; V = VF;
    }
    e->K = Kfull_iv;
    e->xnames = malloc((size_t)Kfull_iv * sizeof *e->xnames);
    memcpy(e->xnames, names_iv, (size_t)Kfull_iv * sizeof *e->xnames);
    e->omitted = calloc((size_t)Kfull_iv, sizeof(int));
    memcpy(e->omitted, om_iv, (size_t)Kfull_iv * sizeof(int));
    e->b = malloc((size_t)Kfull_iv * sizeof(double));
    memcpy(e->b, b, (size_t)Kfull_iv * sizeof(double));
    e->V = V;
    e->N = N;
    /* with `small' and clustered errors the t and F statistics have
     * clusters - 1 degrees of freedom, as after regress, xtreg and areg
     * (the residual variance keeps N - K) */
    if(small && se_kind == SE_CLUSTER && n_cluster_groups > 1) df_r = n_cluster_groups - 1;
    e->df_r = (int)df_r;
    e->df_m = K - (!noconst ? 1 : 0);
    e->has_cons = !noconst;
    e->r2 = r2; e->r2_a = 0; e->rmse = rmse;
    e->use_z = small ? 0 : 1;
    e->F = 0; e->F_p = 0;
    e->sigma2 = sigma2;
    e->se_kind = se_kind;
    snprintf(e->cluster_var, sizeof e->cluster_var, "%s", clvar);
    e->n_clusters = n_cluster_groups;
    e->nobs_at_fit = D.nobs_full;
    e->used = D.used; D.used = NULL;
    snprintf(e->fitted_frame, sizeof e->fitted_frame, "%s", c->f->name);

    est_free(c->ws->last_est);
    c->ws->last_est = e;

    /* Output */
    if(!c->quiet){
        printf("\n");
        printf("IV regression, two-stage least squares           Observations    = %8ld\n", N);
        printf("                                                 R-squared       = %10.4f\n", r2);
        printf("                                                 Root MSE        = %10.4f\n", rmse);
        printf("\n");
        const char *selab = se_kind==SE_ROBUST?"Robust SE":
                            se_kind==SE_CLUSTER?"Cluster SE":"Std. error";
        printf("------------------------------------------------------------------------------\n");
        printf("%12s |   Estimate  %-10s      %c p-value   lower 95%%   upper 95%%\n",
               e->depvar, selab, small ? 't' : 'z');
        printf("-------------+----------------------------------------------------------------\n");
        extern double tea_ttail(double, double);
        double zcrit = (small && df_r > 0) ? tea_invt(0.975, (double)df_r)
                                           : tea_invnormal(0.975);
        for(int k = 0; k < Kfull_iv; k++){
            if(om_iv[k]){ printf("%12s | %10s  (omitted)\n", names_iv[k], "0"); continue; }
            double v = V[(size_t)k*Kfull_iv + k];
            double se = v > 0 ? sqrt(v) : 0;
            double z = se > 0 ? b[k]/se : 0;
            double pv = se <= 0 ? 1.0
                      : (small && df_r > 0) ? 2.0*tea_ttail((double)df_r, fabs(z))
                                            : 2.0*(1.0 - tea_normal_cdf(fabs(z)));
            double lo = b[k] - zcrit*se;
            double hi = b[k] + zcrit*se;
            printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", names_iv[k], gfit(b[k],9), gfit(se,9), z, pv, gfit(lo,9), gfit(hi,9));
        }
        printf("------------------------------------------------------------------------------\n");
        printf("Endogenous regressors: ");
        for(int k = 0; k < n_en; k++) printf("%s ", c->f->vars[eni[k]].name);
        printf("\n");
        printf("Instruments used:      ");
        for(int k = 0; k < n_ex; k++) printf("%s ", c->f->vars[exi[k]].name);
        for(int k = 0; k < n_z;  k++) printf("%s ", c->f->vars[zi[k]].name);
        if(!noconst) printf("_cons ");
        printf("\n");
        if(min_fstat_endog >= 0 && isfinite(min_fstat)){
            printf("\nFirst-stage diagnostic (weakest endog regressor):\n");
            printf("    %s: F(%d, %ld) = %.2f%s\n",
                   c->f->vars[eni[min_fstat_endog]].name,
                   n_z, (long)(N - K_inst), min_fstat,
                   min_fstat < 10 ? "   ← below conventional 10 threshold" : "");
        }
        if(se_kind == SE_CLUSTER)
            printf("(standard errors clustered on %s: %ld clusters)\n", clvar, n_cluster_groups);
    }

    /* r() macros + _b[]/_se[] */
    char bb[32];
    snprintf(bb,sizeof bb,"%ld",N); mac_set(&c->ip->rret,"e(N)",bb);
    snprintf(bb,sizeof bb,"%.17g",r2); mac_set(&c->ip->rret,"e(r2)",bb);
    snprintf(bb,sizeof bb,"%.17g",rmse); mac_set(&c->ip->rret,"e(rmse)",bb);
    if(isfinite(min_fstat)){
        snprintf(bb,sizeof bb,"%.17g",min_fstat); mac_set(&c->ip->rret,"e(F_first)",bb);
    }
    if(small){ snprintf(bb,sizeof bb,"%ld",df_r); mac_set(&c->ip->rret,"e(df_r)",bb); }
    {
        /* as Stata leaves them (v1.6.115; estat asks): the instrumented
         * variables, the exogenous regressors, and all the instruments
         * (the excluded ones, then the exogenous regressors) */
        char l1[2000] = "", l2[2000] = "", l3[4000] = "";
        for(int k = 0; k < n_en; k++) snprintf(l1 + strlen(l1), sizeof l1 - strlen(l1), "%s%s", k ? " " : "", c->f->vars[eni[k]].name);
        for(int k = 0; k < n_ex; k++) snprintf(l2 + strlen(l2), sizeof l2 - strlen(l2), "%s%s", k ? " " : "", c->f->vars[exi[k]].name);
        for(int k = 0; k < n_z;  k++) snprintf(l3 + strlen(l3), sizeof l3 - strlen(l3), "%s%s", k ? " " : "", c->f->vars[zi[k]].name);
        mac_set(&c->ip->rret, "e(exclinst)", l3);              /* tea's: the excluded instruments alone */
        if(l2[0]) snprintf(l3 + strlen(l3), sizeof l3 - strlen(l3), " %s", l2);
        mac_set(&c->ip->rret, "e(instd)", l1);
        mac_set(&c->ip->rret, "e(exogr)", l2);
        mac_set(&c->ip->rret, "e(insts)", l3);
        mac_set(&c->ip->rret, "e(estimator)", "2sls");
        if(c->wexp[0]){
            char wx[300]; snprintf(wx, sizeof wx, "= %s", c->wexp);
            mac_set(&c->ip->rret, "e(wtype)", c->wtype == 1 ? "fweight" : (c->wtype == 3 ? "pweight" : (c->wtype == 4 ? "iweight" : "aweight")));
            mac_set(&c->ip->rret, "e(wexp)", wx);
        }
    }
    store_coef_macros(e, &c->ip->rret);

    free(X_orig); free(W); free(XtX); free(A); free(b); free(resid);
    free(exi); free(eni); free(zi); free(om_iv); free(names_iv);
    free(D.y); free(D.X); free(D.w); free(D.xnames);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}
