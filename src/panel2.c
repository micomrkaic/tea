/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * panel2.c — the panel depth tier (DESIGN_PANEL.md):
 *   areg    — absorbed fixed effects (within transform, dummy df)
 *   xtivreg — panel IV, fe (within transform + 2SLS)
 *   xtabond — Arellano-Bond difference GMM, lags(1), one/two-step
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>
#include <gsl/gsl_cdf.h>
#include "factor.h"
#include "cmd.h"
#include "dataset.h"
#include "value.h"
#include "estimates.h"
#include "tsop.h"
#include "interp.h"
#include "linalg.h"

extern void store_coef_macros(Estimates *e, MacroKV **tbl);

static void tea_err(const char *fmt, ...){
    va_list ap; va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap);
}

/* OLS b = (X'X)^-1 X'y via Cholesky; XtXinv optional.  col-major X n x K */
static int p2_ols(const double *X, const double *y, long n, int K,
                  double *b, double *XtXinv){
    double *A = malloc((size_t)K*K*sizeof(double));
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K, K, (int)n,
                1.0, X, (int)n, X, (int)n, 0.0, A, K);
    cblas_dgemv(CblasColMajor, CblasTrans, (int)n, K, 1.0, X, (int)n,
                y, 1, 0.0, b, 1);
    if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'U',K,A,K)) { free(A); return 1; }
    if(LAPACKE_dpotrs(LAPACK_COL_MAJOR,'U',K,1,A,K,b,K)) { free(A); return 1; }
    if(XtXinv){
        LAPACKE_dpotri(LAPACK_COL_MAJOR,'U',K,A,K);
        for(int i=0;i<K;i++) for(int j=0;j<K;j++)
            XtXinv[(size_t)j*K+i] = A[(size_t)(i<j?j:i)*K + (i<j?i:j)];
    }
    free(A);
    return 0;
}

/* group demeaning: g[] group codes 0..G-1 */
static void p2_demean(double *v, long n, const int *g, int G){
    double *sum = calloc(G, sizeof(double));
    long *cnt = calloc(G, sizeof(long));
    for(long i=0;i<n;i++){ sum[g[i]] += v[i]; cnt[g[i]]++; }
    for(int j=0;j<G;j++) sum[j] /= cnt[j] > 0 ? cnt[j] : 1;
    for(long i=0;i<n;i++) v[i] -= sum[g[i]];
    free(sum); free(cnt);
}

/* map a variable's values to dense group codes; returns G */
static int p2_groups(const double *vals, long n, int *g){
    double *uniq = malloc((size_t)n*sizeof(double));
    int G = 0;
    for(long i=0;i<n;i++){
        int hit = -1;
        for(int j=0;j<G;j++) if(uniq[j] == vals[i]){ hit = j; break; }
        if(hit < 0){ uniq[G] = vals[i]; hit = G++; }
        g[i] = hit;
    }
    free(uniq);
    return G;
}

/* standard coefficient table */
static void p2_table(const char *dep, char (*names)[33], const double *b,
                     const double *V, int K, int dfr, int use_t){
    printf("------------------------------------------------------------------------------\n");
    printf("%12.12s |   Estimate  Std. error      %s p-value     lower 95%%   upper 95%%\n",
           dep, use_t ? "t" : "z");
    printf("-------------+----------------------------------------------------------------\n");
    double crit = use_t ? gsl_cdf_tdist_Pinv(0.975, dfr)
                        : gsl_cdf_ugaussian_Pinv(0.975);
    for(int k=0;k<K;k++){
        if(b[k] == 0 && V[(size_t)k*K+k] == 0){
            printf("%12.12s |          0  (omitted)\n", names[k]);
            continue;
        }
        double se = V[(size_t)k*K+k] > 0 ? sqrt(V[(size_t)k*K+k]) : 0;
        double z = se > 0 ? b[k]/se : 0;
        double pv = se > 0 ? (use_t ? 2.0*(1.0 - gsl_cdf_tdist_P(fabs(z), dfr))
                                    : 2.0*(1.0 - gsl_cdf_ugaussian_P(fabs(z)))) : 1.0;
        printf("%12.12s | %10.6g  %10.6g %7.2f %6.3f    %10.6g  %10.6g\n",
               names[k], b[k], se, z, pv, b[k]-crit*se, b[k]+crit*se);
    }
    printf("------------------------------------------------------------------------------\n");
}

static void p2_post(Cmd *c, const char *cmd, const char *dep,
                    char (*names)[33], const double *b, const double *V,
                    int K, long N, int dfr, const char *used, size_t Nfull,
                    long Ng){
    Estimates *ee = est_new();
    snprintf(ee->cmd, 16, "%s", cmd);
    snprintf(ee->depvar, 33, "%s", dep);
    ee->K = K;
    ee->xnames = calloc(K, 33);
    /* the names as the table shows them: _b[L.invest], _b[value].
     * (Until v1.6.86 the dots were taken out, so the lagged dependent
     * variable of xtabond was _b[Linvest] and nothing else.) */
    for(int k=0;k<K;k++) snprintf(ee->xnames[k], 33, "%s", names[k]);
    ee->omitted = calloc(K, sizeof(int));
    ee->b = malloc((size_t)K*sizeof(double));
    memcpy(ee->b, b, (size_t)K*sizeof(double));
    ee->V = malloc((size_t)K*K*sizeof(double));
    memcpy(ee->V, V, (size_t)K*K*sizeof(double));
    ee->N = N; ee->df_r = dfr; ee->df_m = K;
    ee->has_cons = 0;
    ee->se_kind = SE_CLASSICAL;
    ee->nobs_at_fit = Nfull;
    ee->used = calloc(Nfull, 1);
    if(used) memcpy(ee->used, used, Nfull);
    snprintf(ee->fitted_frame, 33, "%s", c->f->name);
    est_free(c->ws->last_est);
    c->ws->last_est = ee;
    store_coef_macros(ee, &c->ip->rret);
    {   /* e(N), and e(N_g) for the panel estimators (v1.6.87) */
        char bb[32];
        snprintf(bb, sizeof bb, "%ld", N); mac_set(&c->ip->rret, "e(N)", bb);
        if(Ng > 0){
            ee->n_groups = Ng;
            snprintf(bb, sizeof bb, "%ld", Ng); mac_set(&c->ip->rret, "e(N_g)", bb);
        }
    }
}

/* ================= areg ================= */
int do_areg(Cmd *c);
int do_areg(Cmd *c)
{
    char ab[65] = "";
    if(!opt_value(c->options, "absorb", ab, sizeof ab) || !ab[0]){
        tea_err("areg: absorb(varname) required\n"); return 198;
    }
    int ai = var_find(c->f, ab);
    if(ai < 0){ tea_err("areg: absorb variable %s not found\n", ab); return 111; }
    int *vv = NULL;
    int nv = varlist_expand(c->f, c->varlist, &vv);
    if(nv < 2){ tea_err("areg: depvar + at least one regressor\n"); free(vv); return 198; }
    /* K counts the constant: the model is fitted on the data with the
     * group means taken out and the overall means put back, plus a
     * column of ones.  The slopes are those of the regression on group
     * indicators, and _cons is ybar - xbar'b, the value at which the
     * absorbed effects average zero over the sample. */
    int yi = vv[0], Kx = nv - 1, K = nv;
    /* sample: complete cases, honoring if/in (house idiom) */
    size_t Nfull = c->f->nobs;
    char *used = calloc(Nfull, 1);
    const char *perr;
    Node *ifn = NULL;
    if(c->ifexp[0]){
        ifn = expr_parse(c->ifexp, c->f, &perr);
        if(!ifn){ tea_err("areg: bad if: %s\n", perr); free(used); free(vv); return 198; }
    }
    EvalCtx ec = {0}; ec.f = c->f;
    long n = 0;
    for(size_t i = 0; i < Nfull; i++){
        if(c->in_lo > 0 && (long)i + 1 < c->in_lo) continue;
        if(c->in_hi > 0 && (long)i + 1 > c->in_hi) continue;
        if(ifn){ ec.i = i; ec.n = (long)i + 1; ec.N = (long)Nfull;
                 if(!expr_eval_bool(ifn, &ec)) continue; }
        bool miss = sv_is_miss(c->f->vars[ai].num[i]);
        for(int k = 0; k < nv && !miss; k++)
            if(sv_is_miss(c->f->vars[vv[k]].num[i])) miss = true;
        if(miss) continue;
        used[i] = 1; n++;
    }
    node_free(ifn);
    if(n < Kx + 2){ tea_err("areg: insufficient observations\n");
        free(used); free(vv); return 2000; }
    double *X = malloc((size_t)n*K*sizeof(double));
    double *y = malloc((size_t)n*sizeof(double));
    double *av = malloc((size_t)n*sizeof(double));
    int *g = malloc((size_t)n*sizeof(int));
    long r = 0;
    for(size_t i = 0; i < Nfull; i++){
        if(!used[i]) continue;
        y[r] = c->f->vars[yi].num[i];
        for(int k = 0; k < Kx; k++) X[(size_t)k*n + r] = c->f->vars[vv[k+1]].num[i];
        av[r] = c->f->vars[ai].num[i];
        r++;
    }
    int G = p2_groups(av, n, g);
    double ybar = 0, tss = 0;
    for(long i = 0; i < n; i++) ybar += y[i];
    ybar /= (double)n;
    for(long i = 0; i < n; i++) tss += (y[i]-ybar)*(y[i]-ybar);
    p2_demean(y, n, g, G);
    for(long i = 0; i < n; i++) y[i] += ybar;
    for(int k = 0; k < Kx; k++){
        double *xk = X + (size_t)k*n, xbar = 0;
        for(long i = 0; i < n; i++) xbar += xk[i];
        xbar /= (double)n;
        p2_demean(xk, n, g, G);
        for(long i = 0; i < n; i++) xk[i] += xbar;
    }
    for(long i = 0; i < n; i++) X[(size_t)Kx*n + i] = 1.0;
    /* collinear regressors (after the absorption: a variable that does
     * not vary within the groups is one) are omitted: the later
     * variable in the list, as Stata's areg does (run 6).  The fit runs on the columns that are left; col[] says which
     * variable each of them is. */
    int Kfull = K;
    int *col = malloc((size_t)K*sizeof(int));
    int *om = calloc((size_t)K, sizeof(int));
    {
        int n_om = tea_collinear_omit(X, n, K, Kx, -1, 0, om);
        int w = 0;
        for(int k = 0; k < K; k++){
            if(om[k]) continue;
            if(w != k) memcpy(X + (size_t)w*n, X + (size_t)k*n, (size_t)n*sizeof(double));
            col[w++] = k;
        }
        if(n_om > 0){ K = w; Kx = K - 1; }
        if(om[Kfull-1] || Kx < 1){
            tea_err("areg: nothing left to estimate after absorbing %s\n", ab);
            free(X);free(y);free(av);free(g);free(used);free(vv);free(col);free(om);
            return 2000;
        }
    }
    double *b = malloc((size_t)K*sizeof(double));
    double *XtXinv = malloc((size_t)K*K*sizeof(double));
    if(p2_ols(X, y, n, K, b, XtXinv)){
        free(col); free(om);
        tea_err("areg: X'X singular after absorbing %s\n", ab);
        free(X);free(y);free(av);free(g);free(b);free(XtXinv);free(used);free(vv);
        return 2000;
    }
    long dfr = n - Kx - G;
    double *u = malloc((size_t)n*sizeof(double));
    double ssr = 0;
    for(long i = 0; i < n; i++){
        double f = 0;
        for(int k = 0; k < K; k++) f += X[(size_t)k*n + i]*b[k];
        u[i] = y[i] - f; ssr += u[i]*u[i];
    }
    double *V = malloc((size_t)K*K*sizeof(double));
    /* robust | cluster(v) | vce(robust) | vce(cluster v).  The options
     * are read here, after the fit, so a bad vce() cannot be told apart
     * from a good one until now; nothing has been printed yet. */
    char cl[65] = "";
    bool robust = opt_present(c->options, "robust");
    bool clustered = opt_value(c->options, "cluster", cl, sizeof cl) && cl[0];
    { char vce[96] = "";
      if(opt_value(c->options, "vce", vce, sizeof vce)){
          char *q = vce; while(*q == ' ') q++;
          if(!strcmp(q, "robust") || !strcmp(q, "r") || !strcmp(q, "hc1")) robust = true;
          else if(!strncmp(q, "cluster", 7) || !strncmp(q, "cl ", 3)){
              q += (q[1] == 'l' && q[2] == ' ') ? 2 : 7;
              while(*q == ' ') q++;
              snprintf(cl, sizeof cl, "%s", q);
              for(int z = (int)strlen(cl) - 1; z >= 0 && cl[z] == ' '; z--) cl[z] = 0;
              clustered = cl[0] != 0;
              if(!clustered){ tea_err("areg: vce(cluster varname): the variable is missing\n");
                  free(X);free(y);free(av);free(g);free(b);free(XtXinv);free(u);free(V);free(used);free(vv);free(col);free(om);
                  return 198; }
          } else if(strcmp(q, "ols") && strcmp(q, "classical") && q[0]){
              tea_err("areg: vce(%s) is not available; use vce(robust) or vce(cluster varname)\n", q);
              free(X);free(y);free(av);free(g);free(b);free(XtXinv);free(u);free(V);free(used);free(vv);free(col);free(om);
              return 198;
          }
      } }
    int n_clust = 0;
    if(clustered || robust){
        /* sandwich: meat from scores, HC1-style with the dummy df */
        double *S = calloc((size_t)K*K, sizeof(double));
        if(clustered){
            int ci = var_find(c->f, cl);
            if(ci < 0){ tea_err("areg: cluster var %s not found\n", cl);
                free(X);free(y);free(av);free(g);free(b);free(XtXinv);free(u);free(V);free(used);free(vv);free(col);free(om);
                return 111; }
            double *cvals = malloc((size_t)n*sizeof(double));
            int *cg = malloc((size_t)n*sizeof(int));
            long r2 = 0;
            for(size_t i = 0; i < Nfull; i++) if(used[i]) cvals[r2++] = c->f->vars[ci].num[i];
            int Gc = p2_groups(cvals, n, cg);
            double *sg = calloc((size_t)Gc*K, sizeof(double));
            for(long i = 0; i < n; i++)
                for(int k = 0; k < K; k++)
                    sg[(size_t)k*Gc + cg[i]] += X[(size_t)k*n + i]*u[i];
            cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K, K, Gc,
                        1.0, sg, Gc, sg, Gc, 0.0, S, K);
            double adj = ((double)Gc/(Gc-1))*(((double)n-1)/dfr);
            for(int i2 = 0; i2 < K*K; i2++) S[i2] *= adj;
            n_clust = Gc;
            free(sg); free(cg); free(cvals);
        } else {
            for(long i = 0; i < n; i++)
                for(int k = 0; k < K; k++) for(int k2 = 0; k2 <= k; k2++){
                    double v2 = X[(size_t)k*n+i]*X[(size_t)k2*n+i]*u[i]*u[i];
                    S[(size_t)k2*K+k] += v2;
                    if(k != k2) S[(size_t)k*K+k2] += v2;
                }
            double adj = (double)n/dfr;
            for(int i2 = 0; i2 < K*K; i2++) S[i2] *= adj;
        }
        double *T2 = malloc((size_t)K*K*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K, K, K,
                    1.0, XtXinv, K, S, K, 0.0, T2, K);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K, K, K,
                    1.0, T2, K, XtXinv, K, 0.0, V, K);
        free(T2); free(S);
    } else {
        double s2 = ssr/dfr;
        for(int i2 = 0; i2 < K*K; i2++) V[i2] = XtXinv[i2]*s2;
    }
    char (*names)[33] = calloc(K, 33);
    for(int k = 0; k < Kx; k++) snprintf(names[k], 33, "%s", c->f->vars[vv[col[k]+1]].name);
    snprintf(names[Kx], 33, "_cons");
    if(!c->quiet){
        for(int k = 0; k < Kfull - 1; k++) if(om[k])
            printf("note: %s omitted because of collinearity\n", c->f->vars[vv[k+1]].name);
        printf("Linear regression, one absorbed fixed effect   Observations    = %8ld\n", n);
        printf("Absorbed variable: %s                          Categories      = %8d\n", ab, G);
        printf("%s\n", clustered ? "(cluster-robust standard errors)"
                     : robust ? "(heteroskedasticity-robust standard errors)" : "");
        /* clustered: t tests and intervals on (clusters - 1) df */
        p2_table(c->f->vars[yi].name, names, b, V, K, n_clust > 1 ? n_clust - 1 : (int)dfr, 1);
        printf("Note: coefficients identical to including %d group indicators; df = N - K - G.\n", G);
    }
    {
        /* post every regressor, the omitted ones with coefficient 0 */
        char (*fn)[33] = calloc((size_t)Kfull, 33);
        double *fb = calloc((size_t)Kfull, sizeof(double));
        double *fV = calloc((size_t)Kfull*Kfull, sizeof(double));
        for(int k = 0; k < Kfull - 1; k++) snprintf(fn[k], 33, "%s", c->f->vars[vv[k+1]].name);
        snprintf(fn[Kfull-1], 33, "_cons");
        for(int a2 = 0; a2 < K; a2++){
            fb[col[a2]] = b[a2];
            for(int b3 = 0; b3 < K; b3++)
                fV[(size_t)col[a2]*Kfull + col[b3]] = V[(size_t)a2*K + b3];
        }
        p2_post(c, "areg", c->f->vars[yi].name, fn, fb, fV, Kfull, n,
                n_clust > 1 ? n_clust - 1 : (int)dfr, used, Nfull, 0);
        for(int k = 0; k < Kfull; k++) c->ws->last_est->omitted[k] = om[k];
        free(fn); free(fb); free(fV);
    }
    free(col); free(om);
    {
        Estimates *ee = c->ws->last_est;
        double r2 = tss > 0 ? 1.0 - ssr/tss : 0;
        ee->has_cons = 1; ee->df_m = Kx;
        ee->r2 = r2; ee->rss = ssr; ee->tss = tss; ee->mss = tss - ssr;
        ee->rmse = dfr > 0 ? sqrt(ssr/dfr) : 0;
        ee->r2_a = dfr > 0 ? 1.0 - (1.0 - r2)*((double)n - 1)/(double)dfr : 0;
        char bb[40];
        #define ASET(name, fmt_, val) do{ snprintf(bb, sizeof bb, fmt_, val); mac_set(&c->ip->rret, name, bb); }while(0)
        ASET("e(N)", "%ld", n);
        ASET("e(r2)", "%.17g", r2);
        ASET("e(r2_a)", "%.17g", ee->r2_a);
        ASET("e(rmse)", "%.17g", ee->rmse);
        ASET("e(rss)", "%.17g", ssr);
        ASET("e(tss)", "%.17g", tss);
        ASET("e(df_m)", "%d", Kx);
        ASET("e(df_r)", "%ld", n_clust > 1 ? (long)n_clust - 1 : dfr);
        if(n_clust > 1) ASET("e(N_clust)", "%d", n_clust);
        ASET("e(df_a)", "%d", G - 1);
        ASET("e(k_absorb)", "%d", G);
        #undef ASET
    }
    free(names); free(X); free(y); free(av); free(g); free(b);
    free(XtXinv); free(u); free(V); free(used); free(vv);
    return 0;
}

/* ================= xtivreg, fe ================= */
int do_xtivreg(Cmd *c);
static int xtivreg_core(Cmd *c, int *ntemps);
static int xtiv_re(Cmd *c, const char *dep, const char *pname, const char *endl,
                   char (*names)[33], const double *y, const double *X, const double *Z,
                   const int *g, int Ng, long n, int K, int L, const char *used,
                   size_t Nfull, bool ec2sls, bool nosa, bool robust, bool small);
/* One name of a list of xtivreg, which may carry time-series operators
 * (v1.6.116: L.value as an instrument was "not found").  The lags are
 * made as temporary variables, counted in *ntemps and dropped by the
 * caller when the command is done. */
static int xtiv_var(Cmd *c, const char *tok, int *ntemps)
{
    int *idx = NULL, nt = 0; const char *err = NULL;
    int n = tsop_expand_varlist(c->f, tok, &idx, &nt, &err);
    if(n < 0){ tea_err("xtivreg: %s: %s\n", tok, err ? err : "not found"); return -1; }
    *ntemps += nt;
    if(n != 1){ tea_err("xtivreg: %s: one variable to a name\n", tok); free(idx); return -1; }
    int vi = idx[0];
    free(idx);
    if(c->f->vars[vi].type != VT_NUM){ tea_err("xtivreg: %s is a string variable\n", tok); return -1; }
    return vi;
}
/* b_s' V_ss^-1 b_s over the m coefficients idx[] of a K x K variance */
static double xtiv_wald(const double *V, const double *b, int K, const int *idx, int m)
{
    if(m < 1) return 0;
    double *S = malloc((size_t)m*m*sizeof(double)), *rhs = malloc((size_t)m*sizeof(double)), w = NAN;
    int *ip = malloc((size_t)m*sizeof(int));
    for(int a = 0; a < m; a++){
        rhs[a] = b[idx[a]];
        for(int d = 0; d < m; d++) S[(size_t)d*m + a] = V[(size_t)idx[d]*K + idx[a]];
    }
    if(!LAPACKE_dgesv(LAPACK_COL_MAJOR, m, 1, S, m, ip, rhs, m)){
        w = 0;
        for(int a = 0; a < m; a++) w += b[idx[a]]*rhs[a];
    }
    free(S); free(rhs); free(ip);
    return w;
}
/* The coefficients a Wald test of all of them keeps when the variance
 * is singular: taken from the last to the first, one is left out when
 * its variance given those already kept is nil.  (Stata's chi2 after
 * xtivreg, fe vce(robust), where the variance is singular over the
 * constant: of value, capital and _cons it keeps the last two, run 43.) */
static int xtiv_wald_keep(const double *V, int K, int *idx)
{
    int m = 0, *tmp = malloc((size_t)K*sizeof(int));
    double *S = malloc((size_t)K*K*sizeof(double)), *rhs = malloc((size_t)K*sizeof(double));
    int *ip = malloc((size_t)K*sizeof(int));
    for(int k = K - 1; k >= 0; k--){
        double vkk = V[(size_t)k*K + k], sc = vkk;
        if(!(vkk > 0)) continue;
        if(m > 0){
            for(int a = 0; a < m; a++){
                rhs[a] = V[(size_t)k*K + tmp[a]];
                for(int d = 0; d < m; d++) S[(size_t)d*m + a] = V[(size_t)tmp[d]*K + tmp[a]];
            }
            if(LAPACKE_dgesv(LAPACK_COL_MAJOR, m, 1, S, m, ip, rhs, m)) continue;
            for(int a = 0; a < m; a++) sc -= V[(size_t)k*K + tmp[a]]*rhs[a];
        }
        if(sc > 1e-9*vkk) tmp[m++] = k;
    }
    for(int a = 0; a < m; a++) idx[a] = tmp[m - 1 - a];
    free(tmp); free(S); free(rhs); free(ip);
    return m;
}
/* ---------------- xtivreg, re (v1.6.118) ----------------
 * The random-effects instrumental-variables estimator, G2SLS (Balestra
 * and Varadharajan-Krishnakumar) by default and EC2SLS (Baltagi) with
 * ec2sls.  Worked out against the example in Stata's manual, which this
 * reproduces to the printed digits (see COMPATIBILITY.md):
 *
 *   sigma_e   from the within 2SLS residuals, over N - n - K + 1 (K
 *             counts the constant), or over N - n with nosa;
 *   sigma_u   from the between 2SLS residuals, the between regression
 *             being the unweighted one on the n panel means and the sum
 *             of squares weighted by T_i:
 *               [ssb - (n - K) s2e] / (N - r),   r = tr{(Z'PZ)^-1 Z'PPZ},
 *             Z the panel means of the regressors, weights T_i and T_i^2;
 *             with nosa  [ssb - n s2e] / N;
 *   theta_i   1 - sqrt(s2e / (T_i s2u + s2e)), and v* = v - theta_i vbar_i;
 *   G2SLS     2SLS of y* on X* with the instruments transformed the same
 *             way (the constant too: 1 - theta_i);
 *   EC2SLS    the instruments are the within-transformed ones, their
 *             panel means, the constant and 1 - theta_i;
 *   variance  (Xhat'Xhat)^-1 times the residual mean square of the
 *             transformed equation, over N - K.
 */
/* fitted values of the nc columns of M on the columns of A, whatever
 * the rank of A */
static int xtiv_fit(double *A, long n, int na, const double *M, int nc, double *F)
{
    double *b = malloc((size_t)(na > 0 ? na : 1)*sizeof(double));
    double *res = malloc((size_t)n*sizeof(double)), *col = malloc((size_t)n*sizeof(double));
    int *om = malloc((size_t)(na > 0 ? na : 1)*sizeof(int)), rk = 0, bad = 0;
    for(int k = 0; k < nc && !bad; k++){
        memcpy(col, M + (size_t)k*n, (size_t)n*sizeof(double));
        if(tea_ols(A, col, n, na, b, res, om, &rk)) bad = 1;
        else for(long i = 0; i < n; i++) F[(size_t)k*n + i] = col[i] - res[i];
    }
    free(b); free(res); free(col); free(om);
    return bad;
}
/* 2SLS of y on X (n x K) with instruments A (n x na): the coefficients
 * (0 where a regressor is omitted), which are omitted, the residuals
 * y - X b, and if wanted (Xhat'Xhat)^-1 over the regressors kept, K x K
 * with zeros in the rows and columns of the omitted ones.  Returns the
 * number of regressors kept, or -1. */
static int xtiv_2sls(double *A, int na, const double *X, int K, const double *y, long n,
                     double *b, int *om, double *u, double *Vi, double *Xh_out)
{
    double *Xh = malloc((size_t)n*K*sizeof(double)), *yc = malloc((size_t)n*sizeof(double));
    double *res = malloc((size_t)n*sizeof(double));
    int rk = 0, kept = -1;
    memcpy(yc, y, (size_t)n*sizeof(double));
    if(!xtiv_fit(A, n, na, X, K, Xh) && !tea_ols(Xh, yc, n, K, b, res, om, &rk)){
        kept = 0;
        for(int k = 0; k < K; k++){ if(om[k]) b[k] = 0; else kept++; }
        for(long i = 0; i < n; i++){
            double f = 0;
            for(int k = 0; k < K; k++) f += X[(size_t)k*n + i]*b[k];
            u[i] = y[i] - f;
        }
        if(Vi && kept > 0){
            double *Xk = malloc((size_t)n*kept*sizeof(double));
            double *bk = malloc((size_t)kept*sizeof(double)), *Ai = malloc((size_t)kept*kept*sizeof(double));
            int j = 0;
            for(int k = 0; k < K; k++) if(!om[k])
                memcpy(Xk + (size_t)(j++)*n, Xh + (size_t)k*n, (size_t)n*sizeof(double));
            memset(Vi, 0, (size_t)K*K*sizeof(double));
            if(p2_ols(Xk, yc, n, kept, bk, Ai)) kept = -1;
            else {
                int a = 0;
                for(int k = 0; k < K; k++){
                    if(om[k]) continue;
                    int b2 = 0;
                    for(int l = 0; l < K; l++){
                        if(om[l]) continue;
                        Vi[(size_t)l*K + k] = Ai[(size_t)b2*kept + a];
                        b2++;
                    }
                    a++;
                }
            }
            free(Xk); free(bk); free(Ai);
        }
        if(Xh_out) memcpy(Xh_out, Xh, (size_t)n*K*sizeof(double));
    }
    free(Xh); free(yc); free(res);
    return kept;
}
static double xtiv_corr2(const double *a, const double *b, long n)
{
    double ma = 0, mb = 0, saa = 0, sbb = 0, sab = 0;
    for(long i = 0; i < n; i++){ ma += a[i]; mb += b[i]; }
    ma /= (double)n; mb /= (double)n;
    for(long i = 0; i < n; i++){
        saa += (a[i]-ma)*(a[i]-ma); sbb += (b[i]-mb)*(b[i]-mb); sab += (a[i]-ma)*(b[i]-mb); }
    return saa > 0 && sbb > 0 ? sab*sab/(saa*sbb) : 0.0;
}
static int xtiv_re(Cmd *c, const char *dep, const char *pname, const char *endl,
                   char (*names)[33], const double *y, const double *X, const double *Z,
                   const int *g, int Ng, long n, int K, int L, const char *used,
                   size_t Nfull, bool ec2sls, bool nosa, bool robust, bool small)
{
    int K1 = K + 1, L1 = L + 1, rc = 0;
    /* panel sizes and panel means */
    double *Tn = calloc((size_t)Ng, sizeof(double));
    for(long i = 0; i < n; i++) Tn[g[i]] += 1.0;
    double *ym = calloc((size_t)Ng, sizeof(double));
    double *Xm = calloc((size_t)Ng*K1, sizeof(double)), *Zm = calloc((size_t)Ng*L1, sizeof(double));
    for(long i = 0; i < n; i++){
        ym[g[i]] += y[i];
        for(int k = 0; k < K; k++) Xm[(size_t)k*Ng + g[i]] += X[(size_t)k*n + i];
        for(int k = 0; k < L; k++) Zm[(size_t)k*Ng + g[i]] += Z[(size_t)k*n + i];
    }
    for(int j = 0; j < Ng; j++){
        ym[j] /= Tn[j];
        for(int k = 0; k < K; k++) Xm[(size_t)k*Ng + j] /= Tn[j];
        for(int k = 0; k < L; k++) Zm[(size_t)k*Ng + j] /= Tn[j];
        Xm[(size_t)K*Ng + j] = 1.0; Zm[(size_t)L*Ng + j] = 1.0;
    }
    double *yw = malloc((size_t)n*sizeof(double)), *u = malloc((size_t)n*sizeof(double));
    double *Xw = malloc((size_t)n*K1*sizeof(double));
    double *Zw = malloc((size_t)n*(2*(size_t)L + 2)*sizeof(double));
    double *b = calloc((size_t)K1, sizeof(double)), *Vi = calloc((size_t)K1*K1, sizeof(double));
    double *V = calloc((size_t)K1*K1, sizeof(double));
    double *ub = malloc((size_t)Ng*sizeof(double)), *theta = malloc((size_t)Ng*sizeof(double));
    int *om = calloc((size_t)K1, sizeof(int));
    /* 1. the within 2SLS residuals.  A variable that does not vary
     * within the panels leaves a column of zeros, which is left out. */
    int nzw = 0;
    for(int k = 0; k < L; k++){
        double ss = 0, sr = 0; double *col = Zw + (size_t)nzw*n;
        for(long i = 0; i < n; i++){
            double v = Z[(size_t)k*n + i];
            col[i] = v - Zm[(size_t)k*Ng + g[i]]; ss += col[i]*col[i]; sr += v*v; }
        if(ss > 1e-18*(sr + 1.0)) nzw++;
    }
    for(long i = 0; i < n; i++){
        yw[i] = y[i] - ym[g[i]];
        for(int k = 0; k < K; k++) Xw[(size_t)k*n + i] = X[(size_t)k*n + i] - Xm[(size_t)k*Ng + g[i]];
    }
    double ssw = 0; int kw;
    {   kw = nzw > 0 ? xtiv_2sls(Zw, nzw, Xw, K, yw, n, b, om, u, NULL, NULL) : -1;
        if(kw < 0){ tea_err("xtivreg, re: the within regression cannot be computed\n"); rc = 2000; goto done; }
        for(long i = 0; i < n; i++) ssw += u[i]*u[i];
    }
    /* 2. the between 2SLS residuals: the panel means, one row a panel */
    double ssb = 0;
    {   double *bb = calloc((size_t)K1, sizeof(double)); int *ob = calloc((size_t)K1, sizeof(int));
        int kb = Ng > K1 ? xtiv_2sls(Zm, L1, Xm, K1, ym, Ng, bb, ob, ub, NULL, NULL) : -1;
        free(bb); free(ob);
        if(kb < 0){
            tea_err("xtivreg, re: the between regression needs more panels (%d) than regressors (%d)\n", Ng, K1);
            rc = 2001; goto done; }
        for(int j = 0; j < Ng; j++) ssb += Tn[j]*ub[j]*ub[j];
    }
    /* 3. the variance components */
    double s2e, s2u;
    double Tmin = 1e300, Tmax = 0;
    for(int j = 0; j < Ng; j++){ if(Tn[j] < Tmin) Tmin = Tn[j]; if(Tn[j] > Tmax) Tmax = Tn[j]; }
    /* The divisor of sigma_e^2.  Stata's manual gives N - n - K + 1, K
     * counting every regressor and the constant, and its example (panels
     * of different lengths, one regressor that does not vary within
     * them) is reproduced with that.  On the balanced Grunfeld panel
     * with such a regressor Stata's sigma_e is the one with N - n less
     * the regressors the within regression keeps (run 42), which is the
     * same number when every regressor varies.  So: that divisor when
     * the panels are balanced, the manual's when they are not. */
    long dfw = Tmin == Tmax ? n - Ng - kw : n - Ng - K1 + 1;
    if(nosa){
        s2e = ssw/(double)(n - Ng);
        s2u = (ssb - (double)Ng*s2e)/(double)n;
    } else {
        if(dfw <= 0){ tea_err("xtivreg, re: insufficient observations\n"); rc = 2001; goto done; }
        s2e = ssw/(double)dfw;
        double *A = calloc((size_t)K1*K1, sizeof(double)), *B = calloc((size_t)K1*K1, sizeof(double));
        int *ipiv = malloc((size_t)K1*sizeof(int));
        for(int j = 0; j < Ng; j++)
            for(int k = 0; k < K1; k++) for(int l = 0; l < K1; l++){
                double p = Xm[(size_t)k*Ng + j]*Xm[(size_t)l*Ng + j];
                A[(size_t)l*K1 + k] += Tn[j]*p; B[(size_t)l*K1 + k] += Tn[j]*Tn[j]*p; }
        int info = LAPACKE_dgesv(LAPACK_COL_MAJOR, K1, K1, A, K1, ipiv, B, K1);
        double r = 0;
        for(int k = 0; k < K1; k++) r += B[(size_t)k*K1 + k];
        free(A); free(B); free(ipiv);
        if(info || !((double)n - r > 0)){
            tea_err("xtivreg, re: the panel means of the regressors are collinear; the variance components cannot be computed\n");
            rc = 2000; goto done; }
        s2u = (ssb - (double)(Ng - K1)*s2e)/((double)n - r);
    }
    if(!(s2u > 0)) s2u = 0;
    if(!(s2e > 0)){ tea_err("xtivreg, re: no residual variance within the panels\n"); rc = 2000; goto done; }
    /* 4. the transformed equation */
    double tmin = 1e300, tmax = -1e300;
    for(int j = 0; j < Ng; j++){
        theta[j] = 1.0 - sqrt(s2e/(Tn[j]*s2u + s2e));
        if(theta[j] < tmin) tmin = theta[j];
        if(theta[j] > tmax) tmax = theta[j];
    }
    int na;
    for(long i = 0; i < n; i++){
        double t = theta[g[i]];
        yw[i] = y[i] - t*ym[g[i]];
        for(int k = 0; k < K; k++) Xw[(size_t)k*n + i] = X[(size_t)k*n + i] - t*Xm[(size_t)k*Ng + g[i]];
        Xw[(size_t)K*n + i] = 1.0 - t;
    }
    if(ec2sls){
        /* Each instrument within-transformed with its mean over the
         * sample put back (the within transform as Stata has it), the
         * panel means, and the transformed constant.  A plain constant
         * is among them only through an instrument that does not vary
         * within the panels, whose first form is one: the manual's
         * example has two such and v1.6.118, built to it, put the
         * constant in always; Stata's EC2SLS on panels of different
         * lengths without such an instrument (run 42) is this. */
        na = 0;
        for(int k = 0; k < L; k++, na++){
            double gmean = 0;
            for(long i = 0; i < n; i++) gmean += Z[(size_t)k*n + i];
            gmean /= (double)n;
            for(long i = 0; i < n; i++)
                Zw[(size_t)na*n + i] = Z[(size_t)k*n + i] - Zm[(size_t)k*Ng + g[i]] + gmean;
        }
        for(int k = 0; k < L; k++, na++)
            for(long i = 0; i < n; i++) Zw[(size_t)na*n + i] = Zm[(size_t)k*Ng + g[i]];
        for(long i = 0; i < n; i++) Zw[(size_t)na*n + i] = 1.0 - theta[g[i]];
        na += 1;
    } else {
        for(long i = 0; i < n; i++){
            double t = theta[g[i]];
            for(int k = 0; k < L; k++) Zw[(size_t)k*n + i] = Z[(size_t)k*n + i] - t*Zm[(size_t)k*Ng + g[i]];
            Zw[(size_t)L*n + i] = 1.0 - t;
        }
        na = L1;
    }
    double *Xh = robust ? malloc((size_t)n*K1*sizeof(double)) : NULL;
    int kept = xtiv_2sls(Zw, na, Xw, K1, yw, n, b, om, u, Vi, Xh);
    if(kept < 1 || n - kept <= 0){ free(Xh); tea_err("xtivreg, re: the regression cannot be computed\n"); rc = 2000; goto done; }
    double ssr = 0;
    for(long i = 0; i < n; i++) ssr += u[i]*u[i];
    double s2 = ssr/(double)(n - kept);
    if(robust){
        /* vce(robust): clusters on the panels, the sandwich of the
         * transformed equation times G/(G-1) (N-1)/(N-K) (Stata's
         * standard errors of run 42 to their eight digits) */
        if(Ng < 2){ free(Xh); tea_err("xtivreg, re: vce(robust) needs more than one panel\n"); rc = 2001; goto done; }
        double *sg = calloc((size_t)Ng*K1, sizeof(double)), *S = malloc((size_t)K1*K1*sizeof(double));
        double *T2 = malloc((size_t)K1*K1*sizeof(double));
        for(long i = 0; i < n; i++)
            for(int k = 0; k < K1; k++) if(!om[k]) sg[(size_t)k*Ng + g[i]] += Xh[(size_t)k*n + i]*u[i];
        cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K1, K1, Ng, 1.0, sg, Ng, sg, Ng, 0.0, S, K1);
        double adj = ((double)Ng/(Ng - 1))*(((double)n - 1)/(double)(n - kept));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K1, K1, K1, 1.0, Vi, K1, S, K1, 0.0, T2, K1);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K1, K1, K1, adj, T2, K1, Vi, K1, 0.0, V, K1);
        free(sg); free(S); free(T2); free(Xh);
    } else
        for(int k = 0; k < K1*K1; k++) V[k] = s2*Vi[k];
    /* 5. the Wald test of the slopes */
    int dfm = 0; double chi2 = 0;
    {   int idx[80], m = 0;
        for(int k = 0; k < K; k++) if(!om[k]) idx[m++] = k;
        dfm = m;
        if(m > 0){
            double *S = malloc((size_t)m*m*sizeof(double)), *rhs = malloc((size_t)m*sizeof(double));
            int *ipiv = malloc((size_t)m*sizeof(int));
            for(int a = 0; a < m; a++){
                rhs[a] = b[idx[a]];
                for(int d = 0; d < m; d++) S[(size_t)d*m + a] = V[(size_t)idx[d]*K1 + idx[a]];
            }
            if(!LAPACKE_dgesv(LAPACK_COL_MAJOR, m, 1, S, m, ipiv, rhs, m))
                for(int a = 0; a < m; a++) chi2 += b[idx[a]]*rhs[a];
            free(S); free(rhs); free(ipiv);
        }
    }
    /* small: the same variance, t with N less the slopes and F = chi2/df
     * (Stata's e(F) 257.856352 and e(df_r) 188 of run 42) */
    /* with small and vce(robust) together Stata's e(df_r) is the number
     * of panels (10 on the Grunfeld panel, run 43) */
    /* e(df_rz) is the number of panels under vce(robust) with small or
     * without it (runs 44 and 45) */
    long dfr = small && robust ? Ng : n - dfm, dfrz = robust ? Ng : n - dfm;
    double Fst = dfm > 0 ? chi2/dfm : 0;
    double pchi = dfm > 0 ? (small ? gsl_cdf_fdist_Q(Fst, (double)dfm, (double)dfr)
                                   : gsl_cdf_chisq_Q(chi2, (double)dfm)) : 1.0;
    /* 6. the three R-squared: squared correlations of the prediction
     * with the outcome, both within-transformed, both as panel means
     * (one row a panel), and both as they stand */
    double r2w, r2b, r2o;
    {   double *xb = malloc((size_t)n*sizeof(double)), *xm = calloc((size_t)Ng, sizeof(double));
        double *a1 = malloc((size_t)n*sizeof(double)), *a2 = malloc((size_t)n*sizeof(double));
        for(long i = 0; i < n; i++){
            double f = b[K];
            for(int k = 0; k < K; k++) f += X[(size_t)k*n + i]*b[k];
            xb[i] = f; xm[g[i]] += f;
        }
        for(int j = 0; j < Ng; j++) xm[j] /= Tn[j];
        for(long i = 0; i < n; i++){ a1[i] = xb[i] - xm[g[i]]; a2[i] = y[i] - ym[g[i]]; }
        r2w = xtiv_corr2(a1, a2, n); r2b = xtiv_corr2(xm, ym, Ng); r2o = xtiv_corr2(xb, y, n);
        free(xb); free(xm); free(a1); free(a2);
    }
    /* theta over the observations' panels: the percentiles by tea's one
     * rule, over the panels as xtreg, re has them */
    double tp[3] = {tmin, tmin, tmin};
    {   double *ts = malloc((size_t)Ng*sizeof(double));
        memcpy(ts, theta, (size_t)Ng*sizeof(double));
        for(int a = 1; a < Ng; a++){ double x = ts[a]; int b2 = a;
            while(b2 > 0 && ts[b2-1] > x){ ts[b2] = ts[b2-1]; b2--; } ts[b2] = x; }
        const double pp[3] = {5, 50, 95};
        for(int q = 0; q < 3; q++){
            double P = (double)Ng*pp[q]/100.0; long k = (long)floor(P);
            if(k >= Ng) tp[q] = ts[Ng-1];
            else if(fabs(P - (double)k) < 1e-9 && k >= 1) tp[q] = 0.5*(ts[k-1] + ts[k]);
            else tp[q] = ts[k];
        }
        free(ts);
    }
    double su = sqrt(s2u), se = sqrt(s2e), rho = s2u/(s2u + s2e);
    if(!c->quiet){
        char h1[64], h2[64];
        snprintf(h1, sizeof h1, "Panel IV regression, random effects (%s)", ec2sls ? "EC2SLS" : "G2SLS");
        printf("%-47s Observations     = %8ld\n", h1, n);
        snprintf(h1, sizeof h1, "Panel variable: %s", pname);
        printf("%-47s Number of panels = %8d\n", h1, Ng);
        snprintf(h1, sizeof h1, "R-squared:  within  = %.4f", r2w);
        printf("%-47s Obs per panel: min = %8g\n", h1, Tmin);
        snprintf(h1, sizeof h1, "            between = %.4f", r2b);
        printf("%-47s                avg = %8.1f\n", h1, (double)n/Ng);
        snprintf(h1, sizeof h1, "            overall = %.4f", r2o);
        printf("%-47s                max = %8g\n", h1, Tmax);
        if(small){
            snprintf(h2, sizeof h2, "F(%d, %ld) = %.2f", dfm, dfr, Fst);
            printf("%-47s Prob > F         = %8.4f\n", h2, pchi);
        } else {
            snprintf(h2, sizeof h2, "Wald chi2(%d) = %.2f", dfm, chi2);
            printf("%-47s Prob > chi2      = %8.4f\n", h2, pchi);
        }
        p2_table(dep, names, b, V, K1, (int)dfr, small ? 1 : 0);
        printf("     sigma_u | %10.8g\n     sigma_e | %10.8g\n         rho | %10.8g   (fraction of variance due to u_i)\n",
               su, se, rho);
        if(Tmin == Tmax) printf("       theta | %10.8g\n", tmin);
        else printf("       theta | min %.4f   5%% %.4f   median %.4f   95%% %.4f   max %.4f\n",
                    tmin, tp[0], tp[1], tp[2], tmax);
        for(int k = 0; k < K1; k++) if(om[k]) printf("note: %s omitted because of collinearity\n", names[k]);
        printf("Endogenous: %s\n", endl);
        printf("Variance components: %s\n", nosa ? "Baltagi-Chang (nosa)" : "Swamy-Arora");
        if(robust) printf("Standard errors: robust, clustered on %s\n", pname);
    }
    p2_post(c, "xtivreg", dep, names, b, V, K1, n, small ? (int)dfr : 0, used, Nfull, Ng);
    {
        Estimates *ee = c->ws->last_est;
        for(int k = 0; k < K1; k++) ee->omitted[k] = om[k];
        ee->use_z = small ? 0 : 1; ee->df_m = dfm;
        if(robust){ ee->se_kind = SE_CLUSTER; snprintf(ee->cluster_var, sizeof ee->cluster_var, "%s", pname); ee->n_clusters = Ng; }
        ee->r2_w = r2w; ee->r2_b = r2b; ee->r2_o = r2o; ee->r2 = r2o;
        ee->sigma_u = su; ee->sigma_e = se; ee->rho = rho;
        ee->T_min = (long)Tmin; ee->T_max = (long)Tmax; ee->T_avg = (double)n/Ng;
        char bb[40];
        #define RSET(nm, fmt, v) do{ snprintf(bb, sizeof bb, fmt, v); mac_set(&c->ip->rret, nm, bb); }while(0)
        RSET("e(df_m)", "%d", dfm);
        RSET("e(rank)", "%d", kept);
        RSET("e(g_min)", "%g", Tmin);
        RSET("e(g_avg)", "%.17g", (double)n/Ng);
        RSET("e(g_max)", "%g", Tmax);
        RSET("e(sigma_u)", "%.17g", su);
        RSET("e(sigma_e)", "%.17g", se);
        RSET("e(sigma)", "%.17g", sqrt(s2u + s2e));
        RSET("e(rho)", "%.17g", rho);
        RSET("e(r2_w)", "%.17g", r2w);
        RSET("e(r2_b)", "%.17g", r2b);
        RSET("e(r2_o)", "%.17g", r2o);
        if(small){ RSET("e(F)", "%.17g", Fst); RSET("e(df_r)", "%ld", dfr); }
        else RSET("e(chi2)", "%.17g", chi2);
        RSET("e(m_p)", "%.17g", pchi);
        RSET("e(df_rz)", "%ld", dfrz);
        RSET("e(N_clust)", "%d", Ng);
        RSET("e(Tcon)", "%d", Tmin == Tmax ? 1 : 0);
        /* theta: one number when the panels are balanced, e(theta); its
         * distribution over the panels when they are not, e(thta_min) ..
         * e(thta_max) -- as xtreg, re and as Stata (run 42) */
        if(Tmin == Tmax) RSET("e(theta)", "%.17g", tmin);
        else {
            RSET("e(thta_min)", "%.17g", tmin);
            RSET("e(thta_5)", "%.17g", tp[0]);
            RSET("e(thta_50)", "%.17g", tp[1]);
            RSET("e(thta_95)", "%.17g", tp[2]);
            RSET("e(thta_max)", "%.17g", tmax);
        }
        #undef RSET
        mac_set(&c->ip->rret, "e(model)", ec2sls ? "ec2sls" : "g2sls");
        if(!small) mac_set(&c->ip->rret, "e(chi2type)", "Wald");
        mac_set(&c->ip->rret, "e(vce)", robust ? "robust" : "conventional");
        if(robust) mac_set(&c->ip->rret, "e(vcetype)", "Robust");
    }
done:
    free(Tn); free(ym); free(Xm); free(Zm); free(yw); free(u); free(Xw); free(Zw);
    free(b); free(Vi); free(V); free(ub); free(theta); free(om);
    return rc;
}
int do_xtivreg(Cmd *c)
{
    int ntemps = 0;
    int rc = xtivreg_core(c, &ntemps);
    tsop_drop_temps(c->f, ntemps);
    return rc;
}
static int xtivreg_core(Cmd *c, int *ntemps)
{
    /* The estimator: fe, or re, which is the default as in Stata (until
     * v1.6.117 only fe was built and a bare xtivreg was refused).  With
     * re go ec2sls (Baltagi's instruments) and nosa (the Baltagi-Chang
     * variance components). */
    bool o_fe = opt_present(c->options, "fe"), o_re = opt_present(c->options, "re");
    bool o_ec = opt_present(c->options, "ec2sls"), o_nosa = opt_present(c->options, "nosa");
    bool o_small = opt_present(c->options, "small"), o_robust = opt_present(c->options, "robust");
    if(opt_present(c->options, "be") || opt_present(c->options, "fd")){
        tea_err("xtivreg: the be and fd estimators are not built; fe and re are\n");
        return 198;
    }
    if(o_fe && o_re){ tea_err("xtivreg: choose one of fe and re\n"); return 198; }
    if(o_fe && (o_ec || o_nosa)){
        tea_err("xtivreg: %s goes with re, not fe\n", o_ec ? "ec2sls" : "nosa"); return 198; }
    bool mode_re = !o_fe;
    if(mode_re && o_robust){
        /* Stata takes vce(robust) and refuses the bare word (198, run 42) */
        tea_err("xtivreg, re: option robust not allowed; write vce(robust)\n");
        return 198;
    }
    {   char vv[64];
        if(opt_value(c->options, "vce", vv, sizeof vv)){
            char w[32] = ""; sscanf(vv, "%31s", w);
            if(!strcmp(w, "conventional")) ;
            else if(!strcmp(w, "robust") || !strcmp(w, "r")) o_robust = true;
            else { tea_err("xtivreg: vce(%s) is not built; vce(conventional) and vce(robust) are\n", vv);
                   return 198; }
        }
    }
    if(c->f->ts_panel < 0){ tea_err("xtivreg: xtset panelvar timevar first\n"); return 459; }
    /* parse: dep [exog...] (endo... = inst...) */
    char vb[1024]; snprintf(vb, sizeof vb, "%s", c->varlist);
    char *lp = strchr(vb, '('), *rp = lp ? strchr(lp, ')') : NULL;
    if(!lp || !rp){ tea_err("xtivreg: syntax depvar [exog] (endog = instruments), fe\n"); return 198; }
    *lp = 0; *rp = 0;
    char *inside = lp + 1;
    char *eq = strchr(inside, '=');
    if(!eq){ tea_err("xtivreg: need = inside parentheses\n"); return 198; }
    *eq = 0;
    if(strchr(rp + 1, '(')){ tea_err("xtivreg: one (endog = instruments) group\n"); return 198; }
    int vy_exog[64]; int n_head = 0;
    /* the dependent variable and the exogenous regressors: before the
     * parentheses and after them.  (Until 1.6.115 what stood after the
     * parentheses was not read: xtivreg y (x = z) w fitted the model
     * without w, and said nothing.) */
    for(int part = 0; part < 2; part++){
        for(char *t = strtok(part ? rp + 1 : vb, " \t"); t; t = strtok(NULL, " \t")){
            int vi = xtiv_var(c, t, ntemps);
            if(vi < 0) return 111;
            if(n_head >= 64){ tea_err("xtivreg: more than 63 exogenous regressors\n"); return 198; }
            vy_exog[n_head++] = vi;
        }
        if(part == 0 && n_head < 1){ tea_err("xtivreg: depvar required\n"); return 198; }
    }
    int yi = vy_exog[0], Kx = n_head - 1;
    int endo[16], nend = 0, inst[32], nin = 0;
    for(char *t = strtok(inside, " \t"); t; t = strtok(NULL, " \t")){
        int vi = xtiv_var(c, t, ntemps);
        if(vi < 0) return 111;
        if(nend >= 16){ tea_err("xtivreg: more than 16 endogenous regressors\n"); return 198; }
        endo[nend++] = vi;
    }
    for(char *t = strtok(eq+1, " \t"); t; t = strtok(NULL, " \t")){
        int vi = xtiv_var(c, t, ntemps);
        if(vi < 0) return 111;
        if(nin >= 32){ tea_err("xtivreg: more than 32 instruments\n"); return 198; }
        inst[nin++] = vi;
    }
    if(!nend || nin < nend){ tea_err("xtivreg: need instruments >= endogenous vars\n"); return 198; }
    int K = Kx + nend;              /* regressors: exog + endo (demeaned; no cons) */
    int L = Kx + nin;               /* instruments: exog + excluded */
    /* complete cases */
    size_t Nfull = c->f->nobs;
    char *used = calloc(Nfull, 1);
    long n = 0;
    int pi = c->f->ts_panel;
    Node *ifn = NULL;
    if(c->ifexp[0]){
        const char *perr = NULL;
        ifn = expr_parse(c->ifexp, c->f, &perr);
        if(!ifn){ tea_err("xtivreg: bad if: %s\n", perr ? perr : ""); free(used); return 198; }
    }
    EvalCtx ec = {0}; ec.f = c->f;
    for(size_t i = 0; i < Nfull; i++){
        if(c->in_lo > 0 && (long)i + 1 < c->in_lo) continue;
        if(c->in_hi > 0 && (long)i + 1 > c->in_hi) continue;
        if(ifn){ ec.i = i; ec.n = (long)i + 1; ec.N = (long)Nfull;
                 if(!expr_eval_bool(ifn, &ec)) continue; }
        bool miss = sv_is_miss(c->f->vars[pi].num[i]) ||
                    sv_is_miss(c->f->vars[yi].num[i]);
        for(int k = 1; k < n_head && !miss; k++) miss = sv_is_miss(c->f->vars[vy_exog[k]].num[i]);
        for(int k = 0; k < nend && !miss; k++) miss = sv_is_miss(c->f->vars[endo[k]].num[i]);
        for(int k = 0; k < nin && !miss; k++) miss = sv_is_miss(c->f->vars[inst[k]].num[i]);
        if(miss) continue;
        used[i] = 1; n++;
    }
    node_free(ifn);
    tsidx_free(ec.tsidx); accs_free(&ec.accs);
    if(n < K + 2){ tea_err("xtivreg: insufficient observations\n"); free(used); return 2000; }
    double *y = malloc((size_t)n*sizeof(double));
    double *X = malloc((size_t)n*K*sizeof(double));
    double *Z = malloc((size_t)n*L*sizeof(double));
    double *pv = malloc((size_t)n*sizeof(double));
    int *g = malloc((size_t)n*sizeof(int));
    long r = 0;
    for(size_t i = 0; i < Nfull; i++){
        if(!used[i]) continue;
        y[r] = c->f->vars[yi].num[i];
        /* the regressors: the endogenous ones first and the exogenous
         * after them, which is the order of Stata's table and of its
         * e(b) (until v1.6.117 the exogenous came first) */
        for(int k = 0; k < nend; k++) X[(size_t)k*n + r] = c->f->vars[endo[k]].num[i];
        for(int k = 0; k < Kx; k++){
            X[(size_t)(nend+k)*n + r] = c->f->vars[vy_exog[k+1]].num[i];
            Z[(size_t)k*n + r] = c->f->vars[vy_exog[k+1]].num[i];
        }
        for(int k = 0; k < nin; k++)  Z[(size_t)(Kx+k)*n + r] = c->f->vars[inst[k]].num[i];
        pv[r] = c->f->vars[pi].num[i];
        r++;
    }
    int Ng = p2_groups(pv, n, g);
    char (*names)[33] = calloc((size_t)K + 1, 33);
    snprintf(names[K], 33, "_cons");
    for(int k = 0; k < nend; k++) snprintf(names[k], 33, "%s", c->f->vars[endo[k]].name);
    for(int k = 0; k < Kx; k++) snprintf(names[nend+k], 33, "%s", c->f->vars[vy_exog[k+1]].name);
    if(mode_re){
        char endl[256] = ""; size_t el = 0;
        for(int k = 0; k < nend && el < sizeof endl - 34; k++)
            el += (size_t)snprintf(endl + el, sizeof endl - el, "%s%s", k ? " " : "", c->f->vars[endo[k]].name);
        int rc = xtiv_re(c, c->f->vars[yi].name, c->f->vars[pi].name, endl, names,
                         y, X, Z, g, Ng, n, K, L, used, Nfull, o_ec, o_nosa, o_robust, o_small);
        free(names); free(y); free(X); free(Z); free(pv); free(g); free(used);
        return rc;
    }
    /* A regressor or an instrument that does not vary within the panels
     * is nothing after the within transform.  Stata omits it and goes
     * on, the regressor staying in e(b) as o.name with a zero (run 43);
     * until v1.6.119 tea stopped ("Z'Z singular").  They are taken out
     * here and the regressors put back, with zeros, for the table and
     * e(b). */
    int Kfull = K, *omx = calloc((size_t)K + 1, sizeof(int));
    char (*names_full)[33] = names;
    {
        double *gmn = malloc((size_t)Ng*sizeof(double)), *gct = calloc((size_t)Ng, sizeof(double));
        for(long i2 = 0; i2 < n; i2++) gct[g[i2]] += 1.0;
        int kk = 0, lk = 0;
        for(int pass = 0; pass < 2; pass++){
            double *M = pass ? Z : X; int nc = pass ? L : K;
            for(int k = 0; k < nc; k++){
                double *col = M + (size_t)k*n, ss = 0, sr = 0;
                for(int j = 0; j < Ng; j++) gmn[j] = 0;
                for(long i2 = 0; i2 < n; i2++) gmn[g[i2]] += col[i2];
                for(long i2 = 0; i2 < n; i2++){
                    double w = col[i2] - gmn[g[i2]]/gct[g[i2]]; ss += w*w; sr += col[i2]*col[i2]; }
                int flat = !(ss > 1e-18*(sr + 1.0));
                if(pass){ if(!flat){ if(lk != k) memmove(Z + (size_t)lk*n, col, (size_t)n*sizeof(double)); lk++; } }
                else { omx[k] = flat; if(!flat){ if(kk != k) memmove(X + (size_t)kk*n, col, (size_t)n*sizeof(double)); kk++; } }
            }
        }
        free(gmn); free(gct);
        if(kk != K){
            names = calloc((size_t)kk + 1, 33);
            int j = 0;
            for(int k = 0; k < K; k++) if(!omx[k]) snprintf(names[j++], 33, "%s", names_full[k]);
            snprintf(names[kk], 33, "_cons");
        }
        K = kk; L = lk;
        if(K < 1 || L < K){
            tea_err("xtivreg, fe: %s\n", K < 1 ? "no regressor varies within the panels"
                    : "fewer instruments than regressors vary within the panels: the equation is not identified");
            if(names != names_full) free(names);
            free(names_full); free(omx); free(y); free(X); free(Z); free(pv); free(g); free(used);
            return K < 1 ? 2000 : 481;
        }
    }
    /* the data as they stand, for the results beside the coefficients */
    double *yraw = malloc((size_t)n*sizeof(double)), *Xraw = malloc((size_t)n*K*sizeof(double));
    memcpy(yraw, y, (size_t)n*sizeof(double)); memcpy(Xraw, X, (size_t)n*K*sizeof(double));
    /* the means over the whole sample, for the constant (below) */
    double ybar = 0, *xbar = calloc((size_t)K, sizeof(double));
    for(long i2 = 0; i2 < n; i2++) ybar += y[i2];
    ybar /= (double)n;
    for(int k = 0; k < K; k++){
        for(long i2 = 0; i2 < n; i2++) xbar[k] += X[(size_t)k*n + i2];
        xbar[k] /= (double)n;
    }
    p2_demean(y, n, g, Ng);
    for(int k = 0; k < K; k++) p2_demean(X + (size_t)k*n, n, g, Ng);
    for(int k = 0; k < L; k++) p2_demean(Z + (size_t)k*n, n, g, Ng);
    /* 2SLS: Xhat = Z (Z'Z)^-1 Z'X ; b = (Xhat'X)^-1 Xhat'y */
    double *bz = malloc((size_t)L*sizeof(double));
    double *Xhat = malloc((size_t)n*(K+1)*sizeof(double));
    for(int k = 0; k < K; k++){
        if(p2_ols(Z, X + (size_t)k*n, n, L, bz, NULL)){
            tea_err("xtivreg, fe: the instruments are collinear within the panels (Z'Z singular)\n");
            if(names != names_full) free(names_full);
            free(omx);
            free(names); free(y); free(X); free(Z); free(pv); free(g); free(bz); free(Xhat);
            free(yraw); free(Xraw); free(xbar); free(used);
            return 2000; }
        cblas_dgemv(CblasColMajor, CblasNoTrans, (int)n, L, 1.0, Z, (int)n,
                    bz, 1, 0.0, Xhat + (size_t)k*n, 1);
    }
    /* The constant, as Stata reports it for the fe estimator: each
     * variable has its panel mean taken out and the mean over the whole
     * sample put back, and a column of ones joins the regressors and the
     * instruments.  The slopes are those of the within regression; the
     * constant is ybar - xbar'b.  (No constant was reported until
     * v1.6.87; run 15 of the comparison.) */
    int K1 = K + 1;
    X = realloc(X, (size_t)n*K1*sizeof(double));
    for(long i2 = 0; i2 < n; i2++){
        y[i2] += ybar;
        for(int k = 0; k < K; k++){
            X[(size_t)k*n + i2]    += xbar[k];
            Xhat[(size_t)k*n + i2] += xbar[k];
        }
        X[(size_t)K*n + i2] = 1.0;
        Xhat[(size_t)K*n + i2] = 1.0;
    }
    free(xbar);
    double *b = malloc((size_t)K1*sizeof(double));
    double *A = malloc((size_t)K1*K1*sizeof(double));
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K1, K1, (int)n,
                1.0, Xhat, (int)n, X, (int)n, 0.0, A, K1);
    cblas_dgemv(CblasColMajor, CblasTrans, (int)n, K1, 1.0, Xhat, (int)n,
                y, 1, 0.0, b, 1);
    int *ipiv = malloc((size_t)K1*sizeof(int));
    double *Ainv = malloc((size_t)K1*K1*sizeof(double));
    memcpy(Ainv, A, (size_t)K1*K1*sizeof(double));
    LAPACKE_dgesv(LAPACK_COL_MAJOR, K1, 1, A, K1, ipiv, b, K1);
    LAPACKE_dgetrf(LAPACK_COL_MAJOR, K1, K1, Ainv, K1, ipiv);
    LAPACKE_dgetri(LAPACK_COL_MAJOR, K1, Ainv, K1, ipiv);
    long dfr = n - K - Ng;
    double ssr = 0;
    double *u = malloc((size_t)n*sizeof(double));
    for(long i2 = 0; i2 < n; i2++){
        double f = 0;
        for(int k = 0; k < K1; k++) f += X[(size_t)k*n + i2]*b[k];
        u[i2] = y[i2] - f; ssr += u[i2]*u[i2];
    }
    double *V = malloc((size_t)K1*K1*sizeof(double));
    double *XhX = malloc((size_t)K1*K1*sizeof(double));
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K1, K1, (int)n,
                1.0, Xhat, (int)n, Xhat, (int)n, 0.0, XhX, K1);
    /* V = s2 * (Xhat'X)^-1 Xhat'Xhat (X'Xhat)^-1 = s2 * (Xhat'Xhat)^-1
     * since Xhat'X = Xhat'Xhat for 2SLS projections */
    if(o_robust){
        /* panel-clustered sandwich (Stata's xtivreg,fe robust clusters on panel) */
        double *sg = calloc((size_t)Ng*K1, sizeof(double));
        for(long i2 = 0; i2 < n; i2++)
            for(int k = 0; k < K1; k++)
                sg[(size_t)k*Ng + g[i2]] += Xhat[(size_t)k*n + i2]*u[i2];
        double *S = malloc((size_t)K1*K1*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K1, K1, Ng,
                    1.0, sg, Ng, sg, Ng, 0.0, S, K1);
        /* G/(G-1) (N-1)/(N-K), K the slopes and the constant: the panel
         * means are not counted, since the clusters are the panels
         * (Stata's standard errors of run 42; until v1.6.118 the second
         * factor had N-K-G below, and the standard errors were too
         * large by its root, 2.8 per cent on the Grunfeld panel) */
        double adj = ((double)Ng/(Ng-1))*(((double)n-1)/(double)(n - K1));
        for(int i3 = 0; i3 < K1*K1; i3++) S[i3] *= adj;
        double *T2 = malloc((size_t)K1*K1*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K1, K1, K1,
                    1.0, Ainv, K1, S, K1, 0.0, T2, K1);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, K1, K1, K1,
                    1.0, T2, K1, Ainv, K1, 0.0, V, K1);
        free(T2); free(S); free(sg);
    } else {
        double s2 = ssr/dfr;
        double *T2 = malloc((size_t)K1*K1*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K1, K1, K1,
                    1.0, Ainv, K1, XhX, K1, 0.0, T2, K1);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, K1, K1, K1,
                    s2, T2, K1, Ainv, K1, 0.0, V, K1);
        free(T2);
    }
    /* What Stata leaves beside the coefficients, each worked out from
     * its numbers of run 42:
     *   sigma_e   root of rss/(N - n - K);
     *   sigma_u   the standard deviation over the panels of u_i, the
     *             panel mean of y - xb;  rho from the two;
     *   corr      of u_i and xb over the observations;
     *   R-squared within 1 - rss/tss of the within regression (it can be
     *             negative, and is then missing); between and overall
     *             the squared correlations, as for re;
     *   chi2      b'V^-1 b over all the coefficients, the constant too,
     *             with the slopes as its degrees of freedom;
     *   F_f       the test that the panel effects are equal, F(n-1,
     *             N-n-K): the Wald test in the 2SLS regression with a
     *             dummy for each panel, computed here as the fall in
     *             u'Pu between the fit with one constant and the fit
     *             with the dummies, P projecting on the instruments and
     *             the dummies. */
    double tssw = 0, r2w, r2b, r2o, sig_u = 0, sig_e = sqrt(ssr/(double)dfr), corr_uxb = 0;
    double chi2 = 0, Fsm = NAN, F_f = NAN, F_fp = NAN, Tmin = 1e300, Tmax = 0;
    int vrank = K1;
    {
        for(long i2 = 0; i2 < n; i2++) tssw += (y[i2] - ybar)*(y[i2] - ybar);
        r2w = tssw > 0 ? 1.0 - ssr/tssw : NAN;
        double *xb = malloc((size_t)n*sizeof(double)), *Tn = calloc((size_t)Ng, sizeof(double));
        double *um = calloc((size_t)Ng, sizeof(double)), *xm = calloc((size_t)Ng, sizeof(double));
        double *ymn = calloc((size_t)Ng, sizeof(double)), *ue = malloc((size_t)n*sizeof(double));
        for(long i2 = 0; i2 < n; i2++){
            double f = b[K];
            for(int k = 0; k < K; k++) f += Xraw[(size_t)k*n + i2]*b[k];
            xb[i2] = f; Tn[g[i2]] += 1.0; um[g[i2]] += yraw[i2] - f; xm[g[i2]] += f; ymn[g[i2]] += yraw[i2];
        }
        double ubar = 0;
        for(int j = 0; j < Ng; j++){
            um[j] /= Tn[j]; xm[j] /= Tn[j]; ymn[j] /= Tn[j]; ubar += um[j];
            if(Tn[j] < Tmin) Tmin = Tn[j];
            if(Tn[j] > Tmax) Tmax = Tn[j];
        }
        ubar /= Ng;
        for(int j = 0; j < Ng; j++) sig_u += (um[j] - ubar)*(um[j] - ubar);
        sig_u = Ng > 1 ? sqrt(sig_u/(Ng - 1)) : 0;
        for(long i2 = 0; i2 < n; i2++) ue[i2] = um[g[i2]];
        {   double c2 = xtiv_corr2(ue, xb, n), sxy = 0, mu = 0, mx = 0;
            for(long i2 = 0; i2 < n; i2++){ mu += ue[i2]; mx += xb[i2]; }
            mu /= (double)n; mx /= (double)n;
            for(long i2 = 0; i2 < n; i2++) sxy += (ue[i2] - mu)*(xb[i2] - mx);
            corr_uxb = sxy < 0 ? -sqrt(c2) : sqrt(c2);
        }
        r2b = xtiv_corr2(xm, ymn, Ng); r2o = xtiv_corr2(xb, yraw, n);
        /* chi2 over the coefficients the variance allows: all of them
         * with the conventional one; the robust one, clustered on the
         * panels, is singular over the constant (the within residuals
         * sum to zero in every panel) and one coefficient is left out,
         * as Stata leaves it (85.717976 and e(rank) 2 in run 43).  With
         * small, F: the Wald statistic of the slopes over their number
         * (228.83851, F(2, 154)). */
        {   int *idx = malloc((size_t)K1*sizeof(int));
            vrank = xtiv_wald_keep(V, K1, idx);
            chi2 = xtiv_wald(V, b, K1, idx, vrank);
            for(int k = 0; k < K; k++) idx[k] = k;
            Fsm = xtiv_wald(V, b, K1, idx, K)/(double)K;
            free(idx);
        }
        /* F_f */
        if(Ng > 1 && dfr > 0){
            double *H = malloc((size_t)n*K1*sizeof(double)), *R = malloc((size_t)n*K1*sizeof(double));
            double *A2 = malloc((size_t)K1*K1*sizeof(double)), *br = malloc((size_t)K1*sizeof(double));
            double *er = malloc((size_t)n*sizeof(double)), *fit = malloc((size_t)n*sizeof(double));
            double *em = calloc((size_t)Ng, sizeof(double));
            int *ip2 = malloc((size_t)K1*sizeof(int));
            for(long i2 = 0; i2 < n; i2++){
                for(int k = 0; k < K; k++){
                    R[(size_t)k*n + i2] = Xraw[(size_t)k*n + i2];
                    /* the panel mean and the within fit: X and Xhat carry the same mean */
                    H[(size_t)k*n + i2] = Xraw[(size_t)k*n + i2] - X[(size_t)k*n + i2] + Xhat[(size_t)k*n + i2];
                }
                R[(size_t)K*n + i2] = 1.0; H[(size_t)K*n + i2] = 1.0;
            }
            cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K1, K1, (int)n, 1.0, H, (int)n, R, (int)n, 0.0, A2, K1);
            cblas_dgemv(CblasColMajor, CblasTrans, (int)n, K1, 1.0, H, (int)n, yraw, 1, 0.0, br, 1);
            if(!LAPACKE_dgesv(LAPACK_COL_MAJOR, K1, 1, A2, K1, ip2, br, K1)){
                double Jr = 0, Ju = 0;
                for(long i2 = 0; i2 < n; i2++){
                    double f = 0;
                    for(int k = 0; k < K1; k++) f += R[(size_t)k*n + i2]*br[k];
                    er[i2] = yraw[i2] - f; em[g[i2]] += er[i2];
                }
                for(int j = 0; j < Ng; j++){ em[j] /= Tn[j]; Jr += Tn[j]*em[j]*em[j]; }
                for(long i2 = 0; i2 < n; i2++) er[i2] -= em[g[i2]];
                if(!p2_ols(Z, er, n, L, bz, NULL)){
                    cblas_dgemv(CblasColMajor, CblasNoTrans, (int)n, L, 1.0, Z, (int)n, bz, 1, 0.0, fit, 1);
                    for(long i2 = 0; i2 < n; i2++) Jr += fit[i2]*fit[i2];
                    if(!p2_ols(Z, u, n, L, bz, NULL)){
                        cblas_dgemv(CblasColMajor, CblasNoTrans, (int)n, L, 1.0, Z, (int)n, bz, 1, 0.0, fit, 1);
                        for(long i2 = 0; i2 < n; i2++) Ju += fit[i2]*fit[i2];
                        F_f = ((Jr - Ju)/(double)(Ng - 1))/(ssr/(double)dfr);
                        F_fp = F_f > 0 ? gsl_cdf_fdist_Q(F_f, (double)(Ng - 1), (double)dfr) : 1.0;
                    }
                }
            }
            free(H); free(R); free(A2); free(br); free(er); free(fit); free(em); free(ip2);
        }
        free(xb); free(Tn); free(um); free(xm); free(ymn); free(ue);
    }
    double rho = sig_u*sig_u + sig_e*sig_e > 0 ? sig_u*sig_u/(sig_u*sig_u + sig_e*sig_e) : 0;
    double chi2p = isfinite(chi2) ? gsl_cdf_chisq_Q(chi2, (double)K) : NAN;
    double Fsmp = isfinite(Fsm) ? gsl_cdf_fdist_Q(Fsm, (double)K, (double)dfr) : NAN;
    /* the omitted regressors back in their places */
    int K1T = Kfull + 1;
    double *bT = b, *VT = V;
    if(Kfull != K){
        bT = calloc((size_t)K1T, sizeof(double)); VT = calloc((size_t)K1T*K1T, sizeof(double));
        int *pos = malloc((size_t)K1*sizeof(int)), j = 0;
        for(int k = 0; k < Kfull; k++) if(!omx[k]) pos[j++] = k;
        pos[K] = Kfull;
        for(int a = 0; a < K1; a++){
            bT[pos[a]] = b[a];
            for(int d = 0; d < K1; d++) VT[(size_t)pos[d]*K1T + pos[a]] = V[(size_t)d*K1 + a];
        }
        free(pos);
    }
    /* z statistics, as Stata reports for every xtivreg estimator; t
     * with the residual degrees of freedom when small is given (until
     * v1.6.117 the table was always the t one) */
    if(!c->quiet){
        char h1[80], h2[64];
        printf("%-47s Observations     = %8ld\n", "Panel IV regression, fixed effects (within)", n);
        snprintf(h1, sizeof h1, "Panel variable: %s", c->f->vars[pi].name);
        printf("%-47s Number of panels = %8d\n", h1, Ng);
        if(isfinite(r2w) && r2w >= 0) snprintf(h1, sizeof h1, "R-squared:  within  = %.4f", r2w);
        else snprintf(h1, sizeof h1, "R-squared:  within  = .");
        printf("%-47s Obs per panel: min = %8g\n", h1, Tmin);
        snprintf(h1, sizeof h1, "            between = %.4f", r2b);
        printf("%-47s                avg = %8.1f\n", h1, (double)n/Ng);
        snprintf(h1, sizeof h1, "            overall = %.4f", r2o);
        printf("%-47s                max = %8g\n", h1, Tmax);
        if(o_small && isfinite(Fsm)){
            snprintf(h2, sizeof h2, "F(%d, %ld) = %.2f", K, dfr, Fsm);
            printf("%-47s Prob > F         = %8.4f\n", h2, Fsmp);
        } else if(isfinite(chi2)){
            snprintf(h2, sizeof h2, "Wald chi2(%d) = %.2f", K, chi2);
            printf("%-47s Prob > chi2      = %8.4f\n", h2, chi2p);
        }
        snprintf(h2, sizeof h2, "corr(u_i, Xb) = %.4f", corr_uxb);
        printf("%s\n", h2);
        p2_table(c->f->vars[yi].name, names_full, bT, VT, K1T, (int)dfr, o_small ? 1 : 0);
        for(int k = 0; k < Kfull; k++) if(omx[k])
            printf("note: %s omitted: it does not vary within the panels\n", names_full[k]);
        printf("     sigma_u | %10.8g\n     sigma_e | %10.8g\n         rho | %10.8g   (fraction of variance due to u_i)\n",
               sig_u, sig_e, rho);
        if(isfinite(F_f)) printf("F test that all u_i = 0:  F(%d, %ld) = %.2f   Prob > F = %.4f\n", Ng - 1, dfr, F_f, F_fp);
        if(o_robust) printf("Standard errors: robust, clustered on %s\n", c->f->vars[pi].name);
        printf("Endogenous: %s...   Instruments: within-demeaned exogenous regressors plus the excluded ones\n",
               c->f->vars[endo[0]].name);
    }
    p2_post(c, "xtivreg", c->f->vars[yi].name, names_full, bT, VT, K1T, n, (int)dfr, used, Nfull, Ng);
    {
        Estimates *ee = c->ws->last_est;
        for(int k = 0; k < Kfull; k++) ee->omitted[k] = omx[k];
        ee->use_z = o_small ? 0 : 1;
        if(o_robust){ ee->se_kind = SE_CLUSTER; snprintf(ee->cluster_var, sizeof ee->cluster_var, "%s", c->f->vars[pi].name); ee->n_clusters = Ng; }
        ee->r2_w = isfinite(r2w) && r2w >= 0 ? r2w : NAN; ee->r2_b = r2b; ee->r2_o = r2o;
        ee->sigma_u = sig_u; ee->sigma_e = sig_e; ee->rho = rho;
        ee->T_min = (long)Tmin; ee->T_max = (long)Tmax; ee->T_avg = (double)n/Ng;
        char bb[40];
        #define RSET(nm, fmt, v) do{ snprintf(bb, sizeof bb, fmt, v); mac_set(&c->ip->rret, nm, bb); }while(0)
        RSET("e(rank)", "%d", vrank);
        RSET("e(df_b)", "%d", K);
        RSET("e(df_m)", "%d", K + Ng);
        RSET("e(df_a)", "%d", Ng - 1);
        RSET("e(df_rz)", "%ld", dfr);
        if(o_small) RSET("e(df_r)", "%ld", dfr);
        RSET("e(N_clust)", "%d", Ng);
        RSET("e(g_min)", "%g", Tmin);
        RSET("e(g_avg)", "%.17g", (double)n/Ng);
        RSET("e(g_max)", "%g", Tmax);
        RSET("e(rss)", "%.17g", ssr);
        RSET("e(sigma_u)", "%.17g", sig_u);
        RSET("e(sigma_e)", "%.17g", sig_e);
        RSET("e(sigma)", "%.17g", sqrt(sig_u*sig_u + sig_e*sig_e));
        RSET("e(rho)", "%.17g", rho);
        RSET("e(corr)", "%.17g", corr_uxb);
        if(isfinite(r2w) && r2w >= 0) RSET("e(r2_w)", "%.17g", r2w); else mac_set(&c->ip->rret, "e(r2_w)", ".");
        RSET("e(r2_b)", "%.17g", r2b);
        RSET("e(r2_o)", "%.17g", r2o);
        if(o_small){ if(isfinite(Fsm)){ RSET("e(F)", "%.17g", Fsm); RSET("e(F_p)", "%.17g", Fsmp); } }
        else if(isfinite(chi2)){ RSET("e(chi2)", "%.17g", chi2); RSET("e(chi2_p)", "%.17g", chi2p); }
        if(isfinite(F_f)){ RSET("e(F_f)", "%.17g", F_f); RSET("e(F_fp)", "%.17g", F_fp); }
        #undef RSET
        mac_set(&c->ip->rret, "e(model)", "fe");
        mac_set(&c->ip->rret, "e(vce)", o_robust ? "robust" : "conventional");
        if(o_robust) mac_set(&c->ip->rret, "e(vcetype)", "Robust");
    }
    free(yraw); free(Xraw);
    if(bT != b){ free(bT); free(VT); }
    if(names != names_full) free(names_full);
    free(omx);
    free(names); free(y); free(X); free(Z); free(pv); free(g); free(bz);
    free(Xhat); free(b); free(A); free(Ainv); free(ipiv); free(u); free(V);
    free(XhX); free(used);
    return 0;
}

/* ================= xtabond ================= */
int do_xtabond(Cmd *c);
int do_xtabond(Cmd *c)
{
    /* tea's model has no constant.  Stata's default reports one, so
     * the command is refused without noconstant (ruling of 2026-12-12)
     * and nobody reads tea's table as the answer to Stata's default. */
    if(!opt_present(c->options, "noconstant")){
        fprintf(stderr, "xtabond: tea estimates this model without a constant, and Stata's default\n"
                        "         reports one.  Add the option noconstant:\n"
                        "             xtabond y x, lags(1) noconstant\n"
                        "         (the other coefficients are the same either way)\n");
        return 198;
    }
    if(c->f->ts_panel < 0 || c->f->ts_time < 0){
        tea_err("xtabond: xtset panelvar timevar first\n"); return 459;
    }
    int *vv = NULL;
    int nv = varlist_expand(c->f, c->varlist, &vv);
    if(nv < 1){ tea_err("xtabond: depvar required\n"); free(vv); return 198; }
    int yi = vv[0], Kx = nv - 1;
    char lb[16] = "";
    int lags = opt_value(c->options, "lags", lb, sizeof lb) ? atoi(lb) : 1;
    if(lags != 1){ tea_err("xtabond: lags(1) only in this release\n"); free(vv); return 198; }
    char mb[16] = "";
    int maxldep = opt_value(c->options, "maxldep", mb, sizeof mb) ? atoi(mb) : 99;
    bool twostep = opt_present(c->options, "twostep");
    bool robust = opt_present(c->options, "robust");
    /* vce(robust), as Stata writes it; vce(gmm) is the conventional one */
    { char vb[64] = "";
      if(opt_value(c->options, "vce", vb, sizeof vb)){
          char *q = vb; while(*q == ' ') q++;
          size_t ql = strlen(q); while(ql && q[ql-1] == ' ') q[--ql] = 0;
          if(ql >= 1 && !strncmp(q, "robust", ql)) robust = true;
          else if(!strcmp(q, "gmm")) { /* the default */ }
          else { tea_err("xtabond: vce(%s) is not available; use vce(robust) or vce(gmm)\n", q); free(vv); return 198; }
      } }
    int pi = c->f->ts_panel;
    /* collect panel layout: assume xtset-sorted (panel, time) */
    size_t Nf = c->f->nobs;
    /* per panel: contiguous run */
    int K = 1 + Kx;                     /* L.dy + dX */
    /* First pass: build per-panel index lists */
    long *pstart = malloc((size_t)(Nf+1)*sizeof(long));
    int NP = 0;
    double curp = SV_MISS;
    for(size_t i = 0; i < Nf; i++){
        double p = c->f->vars[pi].num[i];
        if(sv_is_miss(p)) continue;
        if(NP == 0 || p != curp){ pstart[NP++] = (long)i; curp = p; }
    }
    pstart[NP] = (long)Nf;
    /* instrument count: max Ti determines columns.  GMM cols for y:
     * for diff eq at time index t (>=2 within panel, 0-based),
     * instruments y_{s}, s=0..t-2 (capped maxldep) -> column id keyed
     * by (t, s).  Plus Kx standard columns (dX self-instruments). */
    int maxT = 0;
    for(int pnl = 0; pnl < NP; pnl++){
        int Ti = (int)(pstart[pnl+1] - pstart[pnl]);
        if(Ti > maxT) maxT = Ti;
    }
    if(maxT < 3){ tea_err("xtabond: need T >= 3\n"); free(pstart); free(vv); return 2000; }
    /* enumerate GMM columns */
    int nzcol = 0;
    int *colt = malloc((size_t)maxT*maxT*sizeof(int));
    int *cols = malloc((size_t)maxT*maxT*sizeof(int));
    for(int t = 2; t < maxT; t++)
        for(int s0 = (t-1-maxldep > 0 ? t-1-maxldep : 0); s0 <= t-2; s0++){
            colt[nzcol] = t; cols[nzcol] = s0; nzcol++;
        }
    int L = nzcol + Kx;
    /* build stacked arrays: rows = usable diff observations */
    long nrow = 0;
    for(int pnl = 0; pnl < NP; pnl++)
        nrow += (pstart[pnl+1]-pstart[pnl]) >= 3 ? (pstart[pnl+1]-pstart[pnl]) - 2 : 0;
    double *DY = malloc((size_t)nrow*sizeof(double));     /* dy_t */
    double *DX = calloc((size_t)nrow*K, sizeof(double));  /* [dy_{t-1}, dx_t] */
    double *ZM = calloc((size_t)nrow*L, sizeof(double));
    int *rowg = malloc((size_t)nrow*sizeof(int));         /* panel of row */
    long rr = 0;
    int npan_used = 0;
    for(int pnl = 0; pnl < NP; pnl++){
        long a0 = pstart[pnl], a1 = pstart[pnl+1];
        int Ti = (int)(a1 - a0);
        if(Ti < 3) continue;
        int any = 0;
        for(int t = 2; t < Ti; t++){
            double yt = c->f->vars[yi].num[a0+t], y1 = c->f->vars[yi].num[a0+t-1],
                   y2v = c->f->vars[yi].num[a0+t-2];
            if(sv_is_miss(yt)||sv_is_miss(y1)||sv_is_miss(y2v)) continue;
            bool xmiss = false;
            for(int k = 0; k < Kx; k++){
                if(sv_is_miss(c->f->vars[vv[k+1]].num[a0+t]) ||
                   sv_is_miss(c->f->vars[vv[k+1]].num[a0+t-1])) { xmiss = true; break; }
            }
            if(xmiss) continue;
            DY[rr] = yt - y1;
            DX[rr] = y1 - y2v;                         /* col 0: L.dy */
            for(int k = 0; k < Kx; k++)
                DX[(size_t)(1+k)*nrow + rr] =
                    c->f->vars[vv[k+1]].num[a0+t] - c->f->vars[vv[k+1]].num[a0+t-1];
            /* GMM instrument row: y levels s=0..t-2 in the (t,s) columns */
            for(int cc = 0; cc < nzcol; cc++){
                if(colt[cc] != t) continue;
                double ys = c->f->vars[yi].num[a0+cols[cc]];
                if(!sv_is_miss(ys)) ZM[(size_t)cc*nrow + rr] = ys;
            }
            for(int k = 0; k < Kx; k++)
                ZM[(size_t)(nzcol+k)*nrow + rr] = DX[(size_t)(1+k)*nrow + rr];
            rowg[rr] = pnl;
            rr++; any = 1;
        }
        if(any) npan_used++;
    }
    nrow = rr;
    if(nrow < K + 1){ tea_err("xtabond: insufficient usable observations\n");
        free(pstart);free(colt);free(cols);free(DY);free(DX);free(ZM);free(rowg);free(vv);
        return 2000; }
    /* one-step GMM: W1 = (sum_i Z_i' H Z_i)^-1, H tridiag(2,-1).
     * Implement via rows: Z'HZ = sum over panels of Zi' H Zi.  For rows
     * of the same panel at consecutive t, H couples them.  Build A = Z'HZ. */
    double *Aw = calloc((size_t)L*L, sizeof(double));
    {
        /* per panel, rows are consecutive in rr order with t increasing */
        long i0 = 0;
        while(i0 < nrow){
            long i1 = i0;
            while(i1 < nrow && rowg[i1] == rowg[i0]) i1++;
            long Tn2 = i1 - i0;
            /* Zi' H Zi with H = 2I - offdiag(1) of size Tn2 */
            for(long a = 0; a < Tn2; a++){
                for(int l1 = 0; l1 < L; l1++){
                    double z1 = ZM[(size_t)l1*nrow + i0 + a];
                    if(z1 == 0) continue;
                    for(int l2 = 0; l2 < L; l2++){
                        double acc = 2.0*z1*ZM[(size_t)l2*nrow + i0 + a];
                        if(a > 0)     acc -= z1*ZM[(size_t)l2*nrow + i0 + a - 1];
                        if(a < Tn2-1) acc -= z1*ZM[(size_t)l2*nrow + i0 + a + 1];
                        Aw[(size_t)l2*L + l1] += acc;
                    }
                }
            }
            i0 = i1;
        }
    }
    /* invert Aw (may be singular if too many instruments: use pinv via dgelsd? keep dgesv with ridge) */
    double *W = malloc((size_t)L*L*sizeof(double));
    {
        double *Ac = malloc((size_t)L*L*sizeof(double));
        memcpy(Ac, Aw, (size_t)L*L*sizeof(double));
        for(int i3 = 0; i3 < L; i3++) Ac[(size_t)i3*L + i3] += 1e-9*(1.0 + Ac[(size_t)i3*L+i3]);
        memset(W, 0, (size_t)L*L*sizeof(double));
        for(int i3 = 0; i3 < L; i3++) W[(size_t)i3*L + i3] = 1.0;
        int *ip2 = malloc((size_t)L*sizeof(int));
        if(LAPACKE_dgesv(LAPACK_COL_MAJOR, L, L, Ac, L, ip2, W, L)){
            tea_err("xtabond: instrument weight matrix singular\n");
            free(ip2); free(Ac);
            free(pstart);free(colt);free(cols);free(DY);free(DX);free(ZM);free(rowg);free(vv);
            free(Aw); free(W);
            return 2000;
        }
        free(ip2); free(Ac);
    }
    /* b = (X'Z W Z'X)^-1 X'Z W Z'y */
    double *ZX = malloc((size_t)L*K*sizeof(double));
    double *Zy = malloc((size_t)L*sizeof(double));
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, L, K, (int)nrow,
                1.0, ZM, (int)nrow, DX, (int)nrow, 0.0, ZX, L);
    cblas_dgemv(CblasColMajor, CblasTrans, (int)nrow, L, 1.0, ZM, (int)nrow,
                DY, 1, 0.0, Zy, 1);
    double *WZX = malloc((size_t)L*K*sizeof(double));
    cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, L, K, L,
                1.0, W, L, ZX, L, 0.0, WZX, L);
    double *M = malloc((size_t)K*K*sizeof(double));      /* X'Z W Z'X */
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K, K, L,
                1.0, ZX, L, WZX, L, 0.0, M, K);
    double *b = malloc((size_t)K*sizeof(double));
    cblas_dgemv(CblasColMajor, CblasTrans, L, K, 1.0, WZX, L, Zy, 1, 0.0, b, 1);
    double *Minv = malloc((size_t)K*K*sizeof(double));
    {
        memcpy(Minv, M, (size_t)K*K*sizeof(double));
        int *ip3 = malloc((size_t)K*sizeof(int));
        LAPACKE_dgesv(LAPACK_COL_MAJOR, K, 1, M, K, ip3, b, K);
        LAPACKE_dgetrf(LAPACK_COL_MAJOR, K, K, Minv, K, ip3);
        LAPACKE_dgetri(LAPACK_COL_MAJOR, K, Minv, K, ip3);
        free(ip3);
    }
    /* residuals; two-step and/or robust need Z_i' u_i per panel */
    double *u = malloc((size_t)nrow*sizeof(double));
    for(long i3 = 0; i3 < nrow; i3++){
        double f = 0;
        for(int k = 0; k < K; k++) f += DX[(size_t)k*nrow + i3]*b[k];
        u[i3] = DY[i3] - f;
    }
    double *sg = calloc((size_t)npan_used*L, sizeof(double));  /* per-panel Z'u */
    {
        long i0 = 0; int gp = 0;
        while(i0 < nrow){
            long i1 = i0;
            while(i1 < nrow && rowg[i1] == rowg[i0]) i1++;
            for(long a = i0; a < i1; a++)
                for(int l1 = 0; l1 < L; l1++)
                    sg[(size_t)l1*npan_used + gp] += ZM[(size_t)l1*nrow + a]*u[a];
            gp++; i0 = i1;
        }
    }
    double *S = malloc((size_t)L*L*sizeof(double));     /* sum Z'u u'Z */
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, L, L, npan_used,
                1.0, sg, npan_used, sg, npan_used, 0.0, S, L);
    /* what Windmeijer's correction needs of the first step */
    double *wm_u1 = NULL, *wm_W1 = NULL, *wm_M1inv = NULL, *wm_S1 = NULL, *wm_sg1 = NULL;
    bool wm_ok = false;
    if(twostep && robust){
        wm_u1 = malloc((size_t)nrow*sizeof(double));       memcpy(wm_u1, u, (size_t)nrow*sizeof(double));
        wm_W1 = malloc((size_t)L*L*sizeof(double));        memcpy(wm_W1, W, (size_t)L*L*sizeof(double));
        wm_M1inv = malloc((size_t)K*K*sizeof(double));     memcpy(wm_M1inv, Minv, (size_t)K*K*sizeof(double));
        wm_S1 = malloc((size_t)L*L*sizeof(double));        memcpy(wm_S1, S, (size_t)L*L*sizeof(double));
        wm_sg1 = malloc((size_t)npan_used*L*sizeof(double)); memcpy(wm_sg1, sg, (size_t)npan_used*L*sizeof(double));
    }
    if(twostep){
        /* W2 = S^-1; re-estimate */
        double *W2 = malloc((size_t)L*L*sizeof(double));
        double *Sc = malloc((size_t)L*L*sizeof(double));
        memcpy(Sc, S, (size_t)L*L*sizeof(double));
        for(int i3 = 0; i3 < L; i3++) Sc[(size_t)i3*L+i3] += 1e-9*(1.0 + Sc[(size_t)i3*L+i3]);
        memset(W2, 0, (size_t)L*L*sizeof(double));
        for(int i3 = 0; i3 < L; i3++) W2[(size_t)i3*L+i3] = 1.0;
        int *ip4 = malloc((size_t)L*sizeof(int));
        if(!LAPACKE_dgesv(LAPACK_COL_MAJOR, L, L, Sc, L, ip4, W2, L)){
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, L, K, L,
                        1.0, W2, L, ZX, L, 0.0, WZX, L);
            cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K, K, L,
                        1.0, ZX, L, WZX, L, 0.0, M, K);
            cblas_dgemv(CblasColMajor, CblasTrans, L, K, 1.0, WZX, L, Zy, 1, 0.0, b, 1);
            memcpy(Minv, M, (size_t)K*K*sizeof(double));
            LAPACKE_dgesv(LAPACK_COL_MAJOR, K, 1, M, K, ip4, b, K);
            LAPACKE_dgetrf(LAPACK_COL_MAJOR, K, K, Minv, K, ip4);
            LAPACKE_dgetri(LAPACK_COL_MAJOR, K, Minv, K, ip4);
            memcpy(W, W2, (size_t)L*L*sizeof(double));
            /* refresh residual moments at the two-step b */
            for(long i3 = 0; i3 < nrow; i3++){
                double f = 0;
                for(int k = 0; k < K; k++) f += DX[(size_t)k*nrow + i3]*b[k];
                u[i3] = DY[i3] - f;
            }
            memset(sg, 0, (size_t)npan_used*L*sizeof(double));
            long i0b = 0; int gp = 0;
            while(i0b < nrow){
                long i1 = i0b;
                while(i1 < nrow && rowg[i1] == rowg[i0b]) i1++;
                for(long a = i0b; a < i1; a++)
                    for(int l1 = 0; l1 < L; l1++)
                        sg[(size_t)l1*npan_used + gp] += ZM[(size_t)l1*nrow + a]*u[a];
                gp++; i0b = i1;
            }
            cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, L, L, npan_used,
                        1.0, sg, npan_used, sg, npan_used, 0.0, S, L);
            wm_ok = true;
        }
        free(ip4); free(Sc); free(W2);
    }
    /* VCE: robust sandwich Minv (X'Z W S W Z'X) Minv ; one-step
     * conventional uses sigma2 * Minv with the H-weight (already the
     * AB one-step formula since W = (Z'HZ)^-1 up to sigma2). */
    double *V = malloc((size_t)K*K*sizeof(double));
    if(twostep && !robust){
        /* two-step, conventional: (X'Z S1^-1 Z'X)^-1, S1 from the
         * one-step residuals.  That is Minv as it stands after the
         * second step.  (Until v1.6.87 the sandwich below was used here
         * too, with S at the two-step residuals: standard errors about
         * half a percent off Stata's; run 15 of the comparison.) */
        memcpy(V, Minv, (size_t)K*K*sizeof(double));
    } else if(twostep && robust && wm_ok){
        /* Two-step, robust: Windmeijer's (2005) finite-sample correction,
         * as Stata reports it.  The second-step weight S(b1)^-1 depends
         * on the first-step estimate b1, and the conventional variance
         * V2 = (X'Z S(b1)^-1 Z'X)^-1 ignores that.  With D = d b2 / d b1,
         *
         *     V = V2 + D V2 + V2 D' + D V1 D'
         *
         * V1 the robust variance of the first step, and column k of D
         *
         *     D_k = -V2 X'Z S^-1 (dS/db_k) S^-1 Z'u2,
         *     dS/db_k = -sum_i [ (Z_i'x_ik)(Z_i'u1_i)' + (Z_i'u1_i)(Z_i'x_ik)' ]
         *
         * (Until v1.6.104 the standard errors here were the uncorrected
         * sandwich at the second-step residuals, with a note saying that
         * Stata's were not those.) */
        double *V2 = Minv;
        /* V1 = M1^-1 X'Z W1 S1 W1 Z'X M1^-1 */
        double *V1 = malloc((size_t)K*K*sizeof(double));
        {
            double *A = malloc((size_t)L*K*sizeof(double)), *B = malloc((size_t)L*K*sizeof(double));
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, L, K, L, 1.0, wm_W1, L, ZX, L, 0.0, A, L);   /* W1 Z'X */
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, L, K, L, 1.0, wm_S1, L, A, L, 0.0, B, L);    /* S1 W1 Z'X */
            double *mid = malloc((size_t)K*K*sizeof(double)), *T1 = malloc((size_t)K*K*sizeof(double));
            cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K, K, L, 1.0, A, L, B, L, 0.0, mid, K);
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K, K, K, 1.0, wm_M1inv, K, mid, K, 0.0, T1, K);
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, K, K, K, 1.0, T1, K, wm_M1inv, K, 0.0, V1, K);
            free(A); free(B); free(mid); free(T1);
        }
        /* q = S^-1 Z'u2 */
        double *Zu2 = calloc((size_t)L, sizeof(double)), *q = malloc((size_t)L*sizeof(double));
        for(int l1 = 0; l1 < L; l1++)
            for(int gp = 0; gp < npan_used; gp++) Zu2[l1] += sg[(size_t)l1*npan_used + gp];
        cblas_dgemv(CblasColMajor, CblasNoTrans, L, L, 1.0, W, L, Zu2, 1, 0.0, q, 1);
        double *D = calloc((size_t)K*K, sizeof(double));
        double *dq = malloc((size_t)L*sizeof(double)), *r = malloc((size_t)L*sizeof(double));
        double *zx = malloc((size_t)L*sizeof(double)), *col = malloc((size_t)K*sizeof(double));
        for(int k = 0; k < K; k++){
            memset(dq, 0, (size_t)L*sizeof(double));         /* (dS/db_k) q */
            long i0 = 0; int gp = 0;
            while(i0 < nrow){
                long i1 = i0;
                while(i1 < nrow && rowg[i1] == rowg[i0]) i1++;
                memset(zx, 0, (size_t)L*sizeof(double));     /* Z_i'x_ik */
                for(long a = i0; a < i1; a++){
                    double xv = DX[(size_t)k*nrow + a];
                    if(xv == 0) continue;
                    for(int l1 = 0; l1 < L; l1++) zx[l1] += ZM[(size_t)l1*nrow + a]*xv;
                }
                double uq = 0, xq = 0;
                for(int l1 = 0; l1 < L; l1++){ uq += wm_sg1[(size_t)l1*npan_used + gp]*q[l1]; xq += zx[l1]*q[l1]; }
                for(int l1 = 0; l1 < L; l1++) dq[l1] -= zx[l1]*uq + wm_sg1[(size_t)l1*npan_used + gp]*xq;
                gp++; i0 = i1;
            }
            cblas_dgemv(CblasColMajor, CblasNoTrans, L, L, 1.0, W, L, dq, 1, 0.0, r, 1);       /* S^-1 dS q */
            cblas_dgemv(CblasColMajor, CblasTrans, L, K, 1.0, ZX, L, r, 1, 0.0, col, 1);        /* X'Z ... */
            for(int j = 0; j < K; j++){
                double acc = 0;
                for(int m = 0; m < K; m++) acc += V2[(size_t)m*K + j]*col[m];
                D[(size_t)k*K + j] = -acc;
            }
        }
        double *DV2 = malloc((size_t)K*K*sizeof(double)), *DV1 = malloc((size_t)K*K*sizeof(double));
        double *DVD = malloc((size_t)K*K*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K, K, K, 1.0, D, K, V2, K, 0.0, DV2, K);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K, K, K, 1.0, D, K, V1, K, 0.0, DV1, K);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, K, K, K, 1.0, DV1, K, D, K, 0.0, DVD, K);
        for(int j = 0; j < K; j++)
            for(int m = 0; m < K; m++)
                V[(size_t)m*K + j] = V2[(size_t)m*K + j] + DV2[(size_t)m*K + j] + DV2[(size_t)j*K + m] + DVD[(size_t)m*K + j];
        if(getenv("TEA_XTABOND_D")){                       /* for the referee of test 112: D itself */
            for(int j = 0; j < K; j++){ for(int m = 0; m < K; m++) fprintf(stderr, " %.12g", D[(size_t)m*K + j]); fprintf(stderr, "\n"); }
        }
        free(V1); free(Zu2); free(q); free(D); free(dq); free(r); free(zx); free(col); free(DV2); free(DV1); free(DVD);
    } else if(robust){
        double *WS = malloc((size_t)L*L*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, L, L, L,
                    1.0, W, L, S, L, 0.0, WS, L);
        double *WSW = malloc((size_t)L*L*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, L, L, L,
                    1.0, WS, L, W, L, 0.0, WSW, L);
        double *ZXW = malloc((size_t)L*K*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, L, K, L,
                    1.0, WSW, L, ZX, L, 0.0, ZXW, L);
        double *mid = malloc((size_t)K*K*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K, K, L,
                    1.0, ZX, L, ZXW, L, 0.0, mid, K);
        double *T2 = malloc((size_t)K*K*sizeof(double));
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K, K, K,
                    1.0, Minv, K, mid, K, 0.0, T2, K);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, K, K, K,
                    1.0, T2, K, Minv, K, 0.0, V, K);
        free(WS); free(WSW); free(ZXW); free(mid); free(T2);
    } else {
        double ssr = 0;
        for(long i3 = 0; i3 < nrow; i3++) ssr += u[i3]*u[i3];
        /* V = s2 (X'Z (Z'HZ)^-1 Z'X)^-1, s2 the variance of the error
         * in levels: H already carries the 2 of var(du) = 2 s2.  (Until
         * v1.6.87 the 2 was applied a second time, so every one-step
         * standard error was too large by the square root of 2.  The
         * referee of v1.6.42 had been written from the same formula;
         * Stata, in run 15 of the comparison, had not.) */
        double s2 = ssr/(2.0*(nrow - K));
        for(int i3 = 0; i3 < K*K; i3++) V[i3] = s2*Minv[i3];
    }
    /* Sargan J at the current weight */
    double sargan = 0;
    {
        double *Zu = calloc((size_t)L, sizeof(double));
        for(int l1 = 0; l1 < L; l1++)
            for(int gp = 0; gp < npan_used; gp++) Zu[l1] += sg[(size_t)l1*npan_used + gp];
        double *WZu = malloc((size_t)L*sizeof(double));
        cblas_dgemv(CblasColMajor, CblasNoTrans, L, L, 1.0, W, L, Zu, 1, 0.0, WZu, 1);
        for(int l1 = 0; l1 < L; l1++) sargan += Zu[l1]*WZu[l1];
        if(!twostep){
            double ssr2 = 0;
            for(long i3 = 0; i3 < nrow; i3++) ssr2 += u[i3]*u[i3];
            double s2 = ssr2/(2.0*(nrow - K));
            sargan /= s2;
        }
        free(Zu); free(WZu);
    }
    int jdf = L - K;
    char (*names)[33] = calloc(K, 33);
    snprintf(names[0], 33, "L.%s", c->f->vars[yi].name);
    /* the regressors under their own names, as Stata shows them: the
     * equation is in first differences, the coefficients are those of
     * the model in levels.  (D.value until v1.6.86.) */
    for(int k = 0; k < Kx; k++)
        snprintf(names[1+k], 33, "%s", c->f->vars[vv[k+1]].name);
    if(!c->quiet){
        printf("Arellano-Bond dynamic panel GMM                Observations    = %8ld\n", nrow);
        printf("Panel variable: %s                             Number of panels= %8d\n",
               c->f->vars[pi].name, npan_used);
        printf("Number of instruments = %d                     %s GMM\n", L,
               twostep ? "Two-step" : "One-step");
        if(twostep && !robust)
            printf("Note: two-step standard errors are biased downward; with robust they carry Windmeijer's correction.\n");
        if(twostep && robust && wm_ok)
            printf("Standard errors: robust, with Windmeijer's finite-sample correction\n");
        p2_table(c->f->vars[yi].name, names, b, V, K, (int)(nrow-K), 0);
        printf("Sargan overidentification test: chi2(%d) = %.4f,  p = %.4f\n",
               jdf, sargan, jdf > 0 ? 1.0 - gsl_cdf_chisq_P(sargan, jdf) : 1.0);
    }
    p2_post(c, "xtabond", c->f->vars[yi].name, names, b, V, K, nrow,
            (int)(nrow-K), NULL, Nf, npan_used);
    {
        char bb[32];
        snprintf(bb, sizeof bb, "%.17g", sargan);
        mac_set(&c->ip->rret, "e(sargan)", bb);
    }
    free(names); free(pstart); free(colt); free(cols); free(DY); free(DX);
    free(ZM); free(rowg); free(Aw); free(W); free(ZX); free(Zy); free(WZX);
    free(M); free(b); free(Minv); free(u); free(sg); free(S); free(V); free(vv);
    free(wm_u1); free(wm_W1); free(wm_M1inv); free(wm_S1); free(wm_sg1);
    return 0;
}
