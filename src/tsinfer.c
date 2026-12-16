/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The macro time-series inference tier (DESIGN_TSINFER.md):
 * newey, dfuller, pperron, tsfilter (hp/bk/hamilton), var, vargranger,
 * irf (in-memory subset), lpirf, vecrank.
 *
 * Numerical notes:
 *  - HAC meat and scalar long-run variance live in src/vce.c.
 *  - Unit-root critical values: MacKinnon (2010) response surfaces.
 *  - Unit-root p-values: probit-space interpolation through the
 *    finite-T 1/5/10%% response-surface quantiles (documented
 *    approximation; COMPATIBILITY.md).
 *  - vecrank critical values: Osterwald-Lenum (1992), 5%%.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <gsl/gsl_cdf.h>
#include "cmd.h"
#include "dataset.h"
#include "vce.h"
#include "linalg.h"
#include "tsop.h"
#include "estimates.h"
#include "interp.h"
#include "matrix.h"
#include "dta.h"
extern void store_coef_macros(Estimates *e, MacroKV **tbl);

#include "value.h"
#define _USE_MATH_DEFINES
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <stdarg.h>
static void tea_err(const char *fmt, ...){
    va_list ap; va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap);
}

/* ---------- small dense OLS via Cholesky (X full rank by construction) - */
/* X: N x K col-major.  Returns 0; fills b (K), resid (N), and if XtXinv
 * non-NULL the K x K inverse of X'X. */
static int ts_ols(const double *X, const double *y, long N, int K,
                  double *b, double *resid, double *XtXinv){
    double *A = calloc((size_t)K*K, sizeof(double));
    double *g = calloc((size_t)K,   sizeof(double));
    cblas_dgemm(CblasColMajor, CblasTrans, CblasNoTrans, K, K, (int)N,
                1.0, X, (int)N, X, (int)N, 0.0, A, K);
    cblas_dgemv(CblasColMajor, CblasTrans, (int)N, K, 1.0, X, (int)N,
                y, 1, 0.0, g, 1);
    if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'U',K,A,K) != 0){ free(A); free(g); return 1; }
    memcpy(b, g, (size_t)K*sizeof(double));
    LAPACKE_dpotrs(LAPACK_COL_MAJOR,'U',K,1,A,K,b,K);
    if(XtXinv){
        LAPACKE_dpotri(LAPACK_COL_MAJOR,'U',K,A,K);
        for(int i=0;i<K;i++) for(int j=0;j<K;j++)
            XtXinv[(size_t)i*K+j] = A[(size_t)(i<j?j:i)*K + (i<j?i:j)];
    }
    if(resid){
        memcpy(resid, y, (size_t)N*sizeof(double));
        cblas_dgemv(CblasColMajor, CblasNoTrans, (int)N, K, -1.0, X, (int)N,
                    b, 1, 1.0, resid, 1);
    }
    free(A); free(g);
    return 0;
}

/* ---------- tsset guard: numeric time, no panel, contiguous ---------- */
/* Builds the time-ordered row map of nonmissing rows of the given vars.
 * Returns count or -1 with message.  rows must hold f->nobs entries. */
static long ts_sample(Frame *f, const int *vidx, int nv, size_t *rows){
    if(f->ts_time < 0){ tea_err("time-series command: data not tsset\n"); return -1; }
    if(f->ts_panel >= 0){ tea_err("time-series command: panel data not supported here (use the panel tier)\n"); return -1; }
    /* frame is kept sorted by tsset; walk in order, require contiguity */
    Variable *tv = &f->vars[f->ts_time];
    long n = 0; double prev = 0; int have_prev = 0, ended = 0;
    for(size_t r = 0; r < f->nobs; r++){
        int ok = !sv_is_miss(tv->num[r]);
        for(int j = 0; ok && j < nv; j++)
            if(sv_is_miss(f->vars[vidx[j]].num[r])) ok = 0;
        if(!ok){
            /* Missing values after the last observation end the sample;
             * they are no gap.  (Until v1.6.104 a series followed by
             * missing values, or by rows with no time, was refused.) */
            if(have_prev) ended = 1;
            continue;
        }
        if(ended){ tea_err("time-series command: sample contains gaps (missing values inside the range)\n"); return -1; }
        if(have_prev && tv->num[r] != prev + f->ts_delta){
            tea_err("time-series command: time variable has gaps\n"); return -1;
        }
        prev = tv->num[r]; have_prev = 1;
        rows[n++] = r;
    }
    return n;
}

/* ================= newey ============================================= */
int do_newey(Cmd *c);
int do_newey(Cmd *c){
    char lagbuf[16]="";
    if(!opt_value(c->options,"lag",lagbuf,sizeof lagbuf) || !lagbuf[0]){
        tea_err("newey: lag(#) required\n"); return 198;
    }
    int L = atoi(lagbuf);
    if(L < 0){ tea_err("newey: lag(#) must be >= 0\n"); return 198; }
    int *vs=NULL, nv, n_temps=0; const char *vlerr=NULL;
    nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    if(nv < 2){ tea_err("newey: depvar and regressors required\n"); free(vs); return 111; }
    size_t *rows = malloc(c->f->nobs * sizeof(size_t));
    long N = ts_sample(c->f, vs, nv, rows);
    if(N < 0){ free(vs); free(rows); tsop_drop_temps(c->f,n_temps); return 111; }
    int K = nv;                       /* regressors + constant */
    if(N <= K){ tea_err("newey: insufficient observations\n");
        free(vs); free(rows); tsop_drop_temps(c->f,n_temps); return 2000; }
    double *X = malloc((size_t)N*K*sizeof(double));
    double *y = malloc((size_t)N*sizeof(double));
    for(long t=0;t<N;t++){
        y[t] = c->f->vars[vs[0]].num[rows[t]];
        for(int j=1;j<nv;j++) X[(size_t)(j-1)*N + t] = c->f->vars[vs[j]].num[rows[t]];
        X[(size_t)(K-1)*N + t] = 1.0;
    }
    double *b = calloc(K,sizeof(double)), *e = malloc((size_t)N*sizeof(double));
    double *Binv = calloc((size_t)K*K,sizeof(double));
    if(ts_ols(X,y,N,K,b,e,Binv)){ tea_err("newey: X'X not positive definite (collinearity?)\n");
        free(X);free(y);free(b);free(e);free(Binv);free(vs);free(rows);
        tsop_drop_temps(c->f,n_temps); return 2000; }
    double *S = malloc((size_t)N*K*sizeof(double));
    for(int j=0;j<K;j++) for(long t=0;t<N;t++)
        S[(size_t)j*N+t] = e[t]*X[(size_t)j*N+t];
    double *V = vce_hac(Binv,S,N,K,L, vce_adj_ls_robust(N,K));
    /* joint F on slopes via V */
    double F = 0.0, Fp = 1.0; int q = K-1;
    if(q > 0){
        double *Vss = malloc((size_t)q*q*sizeof(double));
        for(int i=0;i<q;i++) for(int j=0;j<q;j++) Vss[(size_t)i*q+j]=V[(size_t)i*K+j];
        double *bb = malloc((size_t)q*sizeof(double));
        memcpy(bb,b,(size_t)q*sizeof(double));
        if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'U',q,Vss,q)==0){
            LAPACKE_dpotrs(LAPACK_COL_MAJOR,'U',q,1,Vss,q,bb,q);
            double W=0; for(int i=0;i<q;i++) W += b[i]*bb[i];
            F = W/q;
            Fp = 1.0 - gsl_cdf_fdist_P(F,q,(double)(N-K));
        }
        free(Vss); free(bb);
    }
    printf("OLS with Newey-West (HAC) standard errors       Observations   = %10ld\n", N);
    printf("Maximum lag = %-4d                              F(%3d,%7ld)  = %10.2f\n",
           L, q, N-(long)K, F);
    printf("%48s p-value (F)    = %10.4f\n","",Fp);
    printf("------------------------------------------------------------------------------\n");
    printf("             |             Newey-West\n");
    printf("%12s |   Estimate  std. error      t p-value     lower 95%%   upper 95%%\n",
           c->f->vars[vs[0]].name);
    printf("-------------+----------------------------------------------------------------\n");
    double tcrit = gsl_cdf_tdist_Pinv(0.975,(double)(N-K));
    for(int j=0;j<K;j++){
        const char *nm = j<K-1 ? c->f->vars[vs[j+1]].name : "_cons";
        double se = sqrt(V[(size_t)j*K+j]);
        double tt = b[j]/se;
        double p  = 2.0*(1.0 - gsl_cdf_tdist_P(fabs(tt),(double)(N-K)));
        printf("%12.12s | %10.6g  %10.6g %7.2f %6.3f    %10.6g  %10.6g\n",
               nm, b[j], se, tt, p, b[j]-tcrit*se, b[j]+tcrit*se);
    }
    printf("------------------------------------------------------------------------------\n");
    {
        Estimates *ee = est_new();
        snprintf(ee->cmd,16,"newey");
        snprintf(ee->depvar,33,"%s",c->f->vars[vs[0]].name);
        ee->K = K;
        ee->xnames = calloc(K, 33);
        for(int j=0;j<K-1;j++) snprintf(ee->xnames[j],33,"%s",c->f->vars[vs[j+1]].name);
        snprintf(ee->xnames[K-1],33,"_cons");
        ee->omitted = calloc(K,sizeof(int));
        ee->b = malloc((size_t)K*sizeof(double)); memcpy(ee->b,b,(size_t)K*sizeof(double));
        ee->V = malloc((size_t)K*K*sizeof(double));
        for(int i=0;i<K;i++) for(int j=0;j<K;j++)
            ee->V[(size_t)i*K+j] = V[(size_t)j*K+i];
        ee->N = N; ee->df_r = (int)(N-K); ee->df_m = q; ee->has_cons = 1;
        ee->F = F; ee->F_p = Fp; ee->se_kind = SE_ROBUST;
        ee->nobs_at_fit = c->f->nobs;
        ee->used = calloc(c->f->nobs,1);
        for(long t=0;t<N;t++) ee->used[rows[t]] = 1;
        snprintf(ee->fitted_frame,33,"%s",c->f->name);
        est_free(c->ws->last_est);
        c->ws->last_est = ee;
        store_coef_macros(ee, &c->ip->rret);
    }
    free(X);free(y);free(b);free(e);free(Binv);free(S);free(V);
    free(vs); free(rows); tsop_drop_temps(c->f,n_temps);
    return 0;
}

/* ============ MacKinnon (2010) response-surface critical values ======= */
/* variant: 0=noconstant, 1=constant, 2=trend.  Level: 0=1%%,1=5%%,2=10%%. */
static double mackinnon_cv(int variant, int level, long T){
    static const double b[3][3][4] = {
        { /* nc */
          {-2.56574, -2.2358,  -3.627,    0.0   },
          {-1.94100, -0.2686,  -3.365,   31.223 },
          {-1.61682,  0.2656,  -2.714,   25.364 } },
        { /* c */
          {-3.43035, -6.5393, -16.786,  -79.433 },
          {-2.86154, -2.8903,  -4.234,  -40.040 },
          {-2.56677, -1.5384,  -2.809,    0.0   } },
        { /* ct */
          {-3.95877, -9.0531, -28.428, -134.155 },
          {-3.41049, -4.3904,  -9.036,  -45.374 },
          {-3.12705, -2.5856,  -3.925,  -22.380 } },
    };
    const double *q = b[variant][level];
    double Ti = 1.0/(double)T;
    return q[0] + q[1]*Ti + q[2]*Ti*Ti + q[3]*Ti*Ti*Ti;
}
/* Approximate p-value of a Dickey-Fuller tau statistic: MacKinnon's (1994)
 * response surfaces for one series.  The p-value is the standard normal
 * distribution function of a polynomial in tau, with one set of
 * coefficients for the left of the distribution (tau <= tau*) and one
 * for the right:
 *     tau <= tau*:  Phi(b0 + b1 tau + b2 tau^2)
 *     tau >  tau*:  Phi(c0 + c1 tau + c2 tau^2 + c3 tau^3)
 * Outside [tau_min, tau_max] the answer is 0 or 1.
 * variant: 0 no constant, 1 constant, 2 constant and trend.  T is not
 * used: the surfaces are asymptotic.
 *
 * Checked against Stata on the first comparison run for the constant
 * case, right-hand surface (dfuller on log airline passengers: p =
 * 0.45694779 here, 0.45694781 there).  The other five surfaces are from
 * the same published table; tools/compare pins them for the next run.
 * (Before v1.6.66 the p-value was interpolated between the 1, 5 and 10
 * percent critical values, which is good near them and poor elsewhere:
 * 0.431 in the case above.) */
static double mackinnon_p(int variant, long T, double tau){
    (void)T;
    static const double tau_star[3] = { -1.04, -1.61, -2.89 };
    static const double tau_min[3]  = { -19.04, -18.83, -16.18 };
    static const double tau_max[3]  = { INFINITY, 2.74, 0.70 };
    static const double smallp[3][3] = {
        { 0.6344, 1.2378, 3.2496e-2 },
        { 2.1659, 1.4412, 3.8269e-2 },
        { 3.2512, 1.6047, 4.9588e-2 } };
    static const double largep[3][4] = {
        { 0.4797, 9.3557e-1, -0.6999e-1,  3.3066e-2 },
        { 1.7339, 9.3202e-1, -1.2745e-1, -1.0368e-2 },
        { 2.5261, 6.1654e-1, -3.7956e-1, -6.0285e-2 } };
    if(variant < 0 || variant > 2) return SV_MISS;
    if(tau > tau_max[variant]) return 1.0;
    if(tau < tau_min[variant]) return 0.0;
    double z;
    if(tau <= tau_star[variant]){
        const double *b = smallp[variant];
        z = b[0] + b[1]*tau + b[2]*tau*tau;
    } else {
        const double *c = largep[variant];
        z = c[0] + c[1]*tau + c[2]*tau*tau + c[3]*tau*tau*tau;
    }
    return gsl_cdf_ugaussian_P(z);
}

/* shared DF-style regression builder.  aug = number of lagged
 * differences; trend/cons flags; returns T (rows used) and outputs. */
static long df_regression(Frame *f, int yi, int aug, int cons, int trend,
                          double *tau_out, double *rho_out, double *se_rho_out,
                          double **resid_out, long *K_out, int print_reg){
    size_t *rows = malloc(f->nobs * sizeof(size_t));
    int one = yi;
    long n = ts_sample(f, &one, 1, rows);
    if(n < 0){ free(rows); return -1; }
    long T = n - 1 - aug;             /* usable Delta-y rows */
    int K = 1 + aug + (cons?1:0) + (trend?1:0);
    if(T <= K + 1){ tea_err("unit-root test: insufficient observations\n"); free(rows); return -1; }
    double *X = malloc((size_t)T*K*sizeof(double));
    double *dy = malloc((size_t)T*sizeof(double));
    Variable *yv = &f->vars[yi];
    for(long t = 0; t < T; t++){
        long i = t + 1 + aug;         /* index into rows[] */
        dy[t] = yv->num[rows[i]] - yv->num[rows[i-1]];
        int col = 0;
        X[(size_t)col*T + t] = yv->num[rows[i-1]]; col++;      /* y_{t-1} */
        for(int l = 1; l <= aug; l++){
            X[(size_t)col*T + t] =
                yv->num[rows[i-l]] - yv->num[rows[i-l-1]]; col++;
        }
        if(trend){ X[(size_t)col*T + t] = (double)(t+1); col++; }
        if(cons){  X[(size_t)col*T + t] = 1.0; col++; }
    }
    double *b = calloc(K,sizeof(double)), *e = malloc((size_t)T*sizeof(double));
    double *Binv = calloc((size_t)K*K,sizeof(double));
    if(ts_ols(X,dy,T,K,b,e,Binv)){ tea_err("unit-root test: singular regression\n");
        free(rows);free(X);free(dy);free(b);free(e);free(Binv); return -1; }
    double s2 = 0; for(long t=0;t<T;t++) s2 += e[t]*e[t];
    s2 /= (T - K);
    double se0 = sqrt(s2 * Binv[0]);
    *tau_out = b[0] / se0;
    if(rho_out)    *rho_out = b[0];
    if(se_rho_out) *se_rho_out = se0;
    if(print_reg){
        printf("\n------------------------------------------------------------------------------\n");
        printf("        D.%s |   Estimate  Std. error      t p-value     lower 95%%   upper 95%%\n",
               f->vars[yi].name);
        printf("-------------+----------------------------------------------------------------\n");
        double tcrit = gsl_cdf_tdist_Pinv(0.975,(double)(T-K));
        for(int j=0;j<K;j++){
            char nm[40];
            int col=0;
            if(j==0) snprintf(nm,sizeof nm,"%s L1", f->vars[yi].name);
            else{
                col=j;
                if(col <= aug) snprintf(nm,sizeof nm,"LD%d", col);
                else if(trend && col == aug+1) snprintf(nm,sizeof nm,"_trend");
                else snprintf(nm,sizeof nm,"_cons");
            }
            double se = sqrt(s2 * Binv[(size_t)j*K+j]);
            double tt = b[j]/se;
            double p  = 2.0*(1.0 - gsl_cdf_tdist_P(fabs(tt),(double)(T-K)));
            printf("%12.12s | %10.6g  %10.6g %7.2f %6.3f    %10.6g  %10.6g\n",
                   nm, b[j], se, tt, p, b[j]-tcrit*se, b[j]+tcrit*se);
        }
        printf("------------------------------------------------------------------------------\n");
    }
    if(resid_out){ *resid_out = e; } else free(e);
    if(K_out) *K_out = K;
    free(rows); free(X); free(dy); free(b); free(Binv);
    return T;
}

/* ================= dfuller =========================================== */
int do_dfuller(Cmd *c);
int do_dfuller(Cmd *c){
    int *vv=NULL, nvv, ntp=0; const char *ve=NULL;
    nvv = tsop_expand_varlist(c->f, c->varlist, &vv, &ntp, &ve);
    if(nvv != 1){ tea_err("dfuller: one numeric variable required\n"); free(vv); return 111; }
    int yi = vv[0]; free(vv);
    char v[65]; snprintf(v,sizeof v,"%s",c->f->vars[yi].name);
    if(c->f->vars[yi].type!=VT_NUM){ tea_err("dfuller: numeric variable required\n");
        tsop_drop_temps(c->f,ntp); return 111; }
    char lb[16]=""; int aug = opt_value(c->options,"lags",lb,sizeof lb) ? atoi(lb) : 0;
    int trend = opt_present(c->options,"trend");
    int nocons = opt_present(c->options,"noconstant");
    int drift = opt_present(c->options,"drift");
    if(trend && nocons){ tea_err("dfuller: trend requires a constant\n"); return 198; }
    int cons = !nocons;
    int variant = nocons ? 0 : (trend ? 2 : 1);
    double tau; long T;
    T = df_regression(c->f, yi, aug, cons, trend, &tau, NULL, NULL, NULL, NULL,
                      opt_present(c->options,"regress"));
    if(T < 0) return 111;
    /* stored results: r(Zt), r(p), r(N), r(lags) */
    { char bb[40];
      double pval = drift ? gsl_cdf_tdist_P(tau, (double)(T - 1 - aug - 1)) : mackinnon_p(variant,T,tau);
      snprintf(bb,sizeof bb,"%.17g",tau);  mac_set(&c->ip->rret,"r(Zt)",bb);
      /* without a constant no approximate p-value is reported: r(p) is
       * missing (it held the no-constant surface's value in v1.6.66) */
      if(nocons && !drift) snprintf(bb,sizeof bb,"."); else snprintf(bb,sizeof bb,"%.17g",pval);
      mac_set(&c->ip->rret,"r(p)",bb);
      snprintf(bb,sizeof bb,"%ld",T);      mac_set(&c->ip->rret,"r(N)",bb);
      snprintf(bb,sizeof bb,"%d",aug);     mac_set(&c->ip->rret,"r(lags)",bb); }
    printf("\n%s unit-root test\n",
           aug>0 ? "Augmented Dickey-Fuller" : "Dickey-Fuller");
    printf("Variable: %-12s                    Observations   = %9ld\n", v, T);
    printf("%-42s Number of lags = %9d\n",
           trend?"Constant and trend":(nocons?"No constant or trend":"Constant only"), aug);
    printf("\n                  Test         1%% critical    5%% critical   10%% critical\n");
    printf("                 statistic         value          value          value\n");
    printf("------------------------------------------------------------------------------\n");
    if(drift){
        /* drift: the same regression, but Z(t) is t-distributed */
        long dfr = T - 1 - aug - 1;
        double p = gsl_cdf_tdist_P(tau, (double)dfr);   /* one-sided lower tail */
        printf(" Z(t)          %9.3f          (with drift, Z(t) is referred to a t(%ld) distribution)\n",
               tau, dfr);
        printf("------------------------------------------------------------------------------\n");
        printf("One-sided p-value: %6.4f\n", p);
    } else {
        printf(" Z(t)          %9.3f       %9.3f      %9.3f      %9.3f\n",
               tau,
               mackinnon_cv(variant,0,T),
               mackinnon_cv(variant,1,T),
               mackinnon_cv(variant,2,T));
        printf("------------------------------------------------------------------------------\n");
        if(nocons) printf("No approximate p-value is reported without a constant; compare Z(t) with the critical values.\n");
        else printf("Approximate p-value for Z(t) = %6.4f  (MacKinnon approximation)\n", mackinnon_p(variant,T,tau));
    }
    tsop_drop_temps(c->f,ntp);
    return 0;
}

/* ================= pperron =========================================== */
int do_pperron(Cmd *c);
int do_pperron(Cmd *c){
    int *vv=NULL, nvv, ntp=0; const char *ve=NULL;
    nvv = tsop_expand_varlist(c->f, c->varlist, &vv, &ntp, &ve);
    if(nvv != 1){ tea_err("pperron: one numeric variable required\n"); free(vv); return 111; }
    int yi = vv[0]; free(vv);
    char v[65]; snprintf(v,sizeof v,"%s",c->f->vars[yi].name);
    if(c->f->vars[yi].type!=VT_NUM){ tea_err("pperron: numeric variable required\n");
        tsop_drop_temps(c->f,ntp); return 111; }
    int trend = opt_present(c->options,"trend");
    int nocons = opt_present(c->options,"noconstant");
    int cons = !nocons;
    int variant = nocons ? 0 : (trend ? 2 : 1);
    double tau, rho, se_rho; double *e=NULL; long K;
    long T = df_regression(c->f, yi, 0, cons, trend, &tau, &rho, &se_rho, &e, &K,
                           opt_present(c->options,"regress"));
    if(T < 0) return 111;
    char lb[16]="";
    int L = opt_value(c->options,"lags",lb,sizeof lb) ? atoi(lb)
            : (int)floor(4.0*pow((double)T/100.0, 2.0/9.0));
    double g0 = 0; for(long t=0;t<T;t++) g0 += e[t]*e[t];
    double s2 = g0/(T-K);
    g0 /= T;
    double lrv = vce_lrvar(e,T,L);
    /* Z(t) = tau*sqrt(g0/lrv) - (lrv-g0)*T*se_rho/(2*lrv*sqrt(s2*T... )
     * standard PP correction: */
    double Zt = tau*sqrt(g0/lrv) - (lrv - g0)*(double)T*se_rho/(2.0*sqrt(lrv)*sqrt(s2));
    double Zrho = (double)T*rho - ((double)T*(double)T*se_rho*se_rho/s2)*(lrv-g0)/2.0;
    free(e);
    printf("\nPhillips-Perron unit-root test\n");
    printf("Variable: %-12s                    Observations   = %9ld\n", v, T);
    printf("%-42s Newey-West lags = %8d\n",
           trend?"Constant and trend":(nocons?"No constant or trend":"Constant only"), L);
    printf("\n                  Test         1%% critical    5%% critical   10%% critical\n");
    printf("                 statistic         value          value          value\n");
    printf("------------------------------------------------------------------------------\n");
    /* stored results: r(Zt), r(Zrho), r(p), r(N), r(lags) */
    { char bb[40];
      snprintf(bb,sizeof bb,"%.17g",Zt);   mac_set(&c->ip->rret,"r(Zt)",bb);
      snprintf(bb,sizeof bb,"%.17g",Zrho); mac_set(&c->ip->rret,"r(Zrho)",bb);
      if(nocons) snprintf(bb,sizeof bb,"."); else snprintf(bb,sizeof bb,"%.17g",mackinnon_p(variant,T,Zt));
      mac_set(&c->ip->rret,"r(p)",bb);
      snprintf(bb,sizeof bb,"%ld",T);      mac_set(&c->ip->rret,"r(N)",bb);
      snprintf(bb,sizeof bb,"%d",L);       mac_set(&c->ip->rret,"r(lags)",bb); }
    printf(" Z(rho)        %9.3f\n", Zrho);
    printf(" Z(t)          %9.3f       %9.3f      %9.3f      %9.3f\n",
           Zt, mackinnon_cv(variant,0,T), mackinnon_cv(variant,1,T), mackinnon_cv(variant,2,T));
    printf("------------------------------------------------------------------------------\n");
    if(nocons) printf("No approximate p-value is reported without a constant; compare Z(t) with the critical values.\n");
    else printf("Approximate p-value for Z(t) = %6.4f  (MacKinnon approximation)\n", mackinnon_p(variant,T,Zt));
    tsop_drop_temps(c->f,ntp);
    return 0;
}

/* ================= tsfilter ========================================== */
static double ts_default_lambda(const Frame *f){
    if(strstr(f->ts_fmt,"tq")) return 1600.0;
    if(strstr(f->ts_fmt,"tm")) return 129600.0;
    if(strstr(f->ts_fmt,"ty") || strstr(f->ts_fmt,"y")) return 100.0;
    return 1600.0;
}
static int ts_freq_scale(const Frame *f){   /* periods per year-ish */
    if(strstr(f->ts_fmt,"tq")) return 4;
    if(strstr(f->ts_fmt,"tm")) return 12;
    return 1;
}
int do_tsfilter(Cmd *c);
int do_tsfilter(Cmd *c){
    /* syntax: tsfilter METHOD new = var [, options] */
    char method[16]="", newv[65]="", eq[8]="", oldv[65]="";
    if(sscanf(c->args, "%15s %64s %7s %64s", method, newv, eq, oldv) < 4
       || strcmp(eq,"=") != 0){
        /* allow "new=var" without spaces */
        char rest[200]="";
        if(sscanf(c->args, "%15s %199s", method, rest)==2 && strchr(rest,'=')){
            char *p = strchr(rest,'=');
            *p = 0;
            snprintf(newv,sizeof newv,"%s",rest);
            snprintf(oldv,sizeof oldv,"%s",p+1);
            /* strip trailing option comma from oldv */
            char *q = strchr(oldv,','); if(q) *q=0;
        } else {
            tea_err("tsfilter: syntax is  tsfilter hp|bk|hamilton NEW = VAR [, options]\n");
            return 198;
        }
    }
    { char *q = strchr(oldv,','); if(q) *q=0; }
    int yi = var_find(c->f, oldv);
    if(yi<0 || c->f->vars[yi].type!=VT_NUM){ tea_err("tsfilter: variable %s not found\n", oldv); return 111; }
    if(var_find(c->f,newv) >= 0){ tea_err("tsfilter: %s already defined\n", newv); return 110; }
    size_t *rows = malloc(c->f->nobs*sizeof(size_t));
    long T = ts_sample(c->f, &yi, 1, rows);
    if(T < 0){ free(rows); return 111; }
    double *y = malloc((size_t)T*sizeof(double));
    for(long t=0;t<T;t++) y[t] = c->f->vars[yi].num[rows[t]];
    double *cyc = malloc((size_t)T*sizeof(double));
    for(long t=0;t<T;t++) cyc[t] = SV_MISS;
    double *tr = NULL;

    if(!strcmp(method,"hp")){
        char sb[32]="";
        double lam = opt_value(c->options,"smooth",sb,sizeof sb) ? atof(sb)
                     : ts_default_lambda(c->f);
        /* (I + lam D''D) tau = y ; D''D is pentadiagonal.  Banded solve. */
        /* build the full pentadiagonal explicitly to avoid pattern mistakes */
        double *P = calloc((size_t)T*T, sizeof(double));
        for(long i=0;i+2<T;i++){
            /* row i of D (second difference operator): +1 -2 +1 at i,i+1,i+2 */
            long a=i,b2=i+1,c2=i+2;
            double w[3]={1,-2,1}; long idx[3]={a,b2,c2};
            for(int p1=0;p1<3;p1++) for(int p2=0;p2<3;p2++)
                P[(size_t)idx[p1]*T+idx[p2]] += w[p1]*w[p2];
        }
        for(long i=0;i<(long)T;i++){
            for(long j=0;j<T;j++) P[(size_t)j*T+i] *= lam;
            P[(size_t)i*T+i] += 1.0;
        }
        /* banded copy for dgbsv */
        int kl=2, ku=2; int ldab2 = 2*kl+ku+1;
        double *ABn = calloc((size_t)ldab2*T, sizeof(double));
        for(long j=0;j<T;j++)
            for(long i= j-ku<0?0:j-ku; i<= (j+kl>=T?T-1:j+kl); i++)
                ABn[(size_t)j*ldab2 + (kl+ku+i-j)] = P[(size_t)j*T+i];
        tr = malloc((size_t)T*sizeof(double));
        memcpy(tr,y,(size_t)T*sizeof(double));
        int *ipiv = malloc((size_t)T*sizeof(int));
        int info = LAPACKE_dgbsv(LAPACK_COL_MAJOR,(int)T,kl,ku,1,ABn,ldab2,ipiv,tr,(int)T);
        free(P); free(ABn); free(ipiv);
        if(info!=0){ tea_err("tsfilter hp: solve failed\n");
            free(rows);free(y);free(cyc);free(tr); return 2000; }
        for(long t=0;t<T;t++) cyc[t] = y[t]-tr[t];
        printf("(hp filter: lambda = %g, %ld obs)\n", lam, T);
    } else if(!strcmp(method,"bk")){
        char b1[16]="",b2[16]="",b3[16]="";
        int scale = ts_freq_scale(c->f);
        double pl = opt_value(c->options,"minperiod",b1,sizeof b1)?atof(b1):1.5*scale;
        double pu = opt_value(c->options,"maxperiod",b2,sizeof b2)?atof(b2):8.0*scale;
        /* smaorder() is Stata's name for the order of the moving
         * average; k() is tea's older one */
        int Kk = opt_value(c->options,"smaorder",b3,sizeof b3)?atoi(b3)
               : opt_value(c->options,"k",b3,sizeof b3)?atoi(b3):3*scale;
        double wl = 2.0*M_PI/pu, wu = 2.0*M_PI/pl;
        double *w = malloc((size_t)(Kk+1)*sizeof(double));
        w[0] = (wu-wl)/M_PI;
        double sum = w[0];
        for(int j=1;j<=Kk;j++){ w[j]=(sin(wu*j)-sin(wl*j))/(M_PI*j); sum += 2*w[j]; }
        double theta = -sum/(2*Kk+1);
        for(long t=Kk;t<T-Kk;t++){
            double s = (w[0]+theta)*y[t];
            for(int j=1;j<=Kk;j++) s += (w[j]+theta)*(y[t-j]+y[t+j]);
            cyc[t]=s;
        }
        free(w);
        printf("(bk filter: periods %g-%g, K = %d, %ld obs)\n", pl, pu, Kk, T);
    } else if(!strcmp(method,"hamilton")){
        char b1[16]="",b2[16]="";
        int scale = ts_freq_scale(c->f);
        int h = opt_value(c->options,"h",b1,sizeof b1)?atoi(b1):2*scale;
        int p = opt_value(c->options,"p",b2,sizeof b2)?atoi(b2):scale;
        if(scale==4){ h=opt_value(c->options,"h",b1,sizeof b1)?atoi(b1):8;
                      p=opt_value(c->options,"p",b2,sizeof b2)?atoi(b2):4; }
        if(scale==12){ h=opt_value(c->options,"h",b1,sizeof b1)?atoi(b1):24;
                       p=opt_value(c->options,"p",b2,sizeof b2)?atoi(b2):12; }
        long Tn = T - h - (p-1);
        if(Tn < p+2){ tea_err("tsfilter hamilton: insufficient observations\n");
            free(rows);free(y);free(cyc); return 2000; }
        int K = p+1;
        double *X = malloc((size_t)Tn*K*sizeof(double));
        double *yy = malloc((size_t)Tn*sizeof(double));
        for(long t=0;t<Tn;t++){
            long base = t + (p-1);
            yy[t] = y[base+h];
            for(int j=0;j<p;j++) X[(size_t)j*Tn+t] = y[base-j];
            X[(size_t)(K-1)*Tn+t] = 1.0;
        }
        double *b=calloc(K,sizeof(double)), *e=malloc((size_t)Tn*sizeof(double));
        if(ts_ols(X,yy,Tn,K,b,e,NULL)){ tea_err("tsfilter hamilton: singular\n");
            free(X);free(yy);free(b);free(e);free(rows);free(y);free(cyc); return 2000; }
        for(long t=0;t<Tn;t++) cyc[t+(p-1)+h] = e[t];
        free(X);free(yy);free(b);free(e);
        printf("(hamilton filter: h = %d, p = %d, %ld obs)\n", h, p, Tn);
    } else {
        tea_err("tsfilter: method must be hp, bk, or hamilton\n");
        free(rows); free(y); free(cyc); free(tr); return 198;
    }
    Variable *nv = var_add(c->f, newv, VT_NUM);
    for(size_t r=0;r<c->f->nobs;r++) nv->num[r]=SV_MISS;
    for(long t=0;t<T;t++) nv->num[rows[t]] = cyc[t];
    char trname[65]="";
    if(tr && opt_value(c->options,"trend",trname,sizeof trname) && trname[0]){
        if(var_find(c->f,trname)>=0){ tea_err("tsfilter: %s already defined\n",trname); }
        else {
            Variable *tv2 = var_add(c->f, trname, VT_NUM);
            for(size_t r=0;r<c->f->nobs;r++) tv2->num[r]=SV_MISS;
            for(long t=0;t<T;t++) tv2->num[rows[t]] = tr[t];
        }
    }
    free(tr); free(rows); free(y); free(cyc);
    return 0;
}

/* ================= var / vargranger / irf ============================ */
#define VAR_MAXM 8
#define VAR_MAXP 8
static struct {
    int    valid;
    int    m, p;                       /* variables, highest lag */
    int    nl;                         /* lags in the model */
    int    lagv[VAR_MAXP];             /* which: 1 2, or 1 3, ... */
    char   names[VAR_MAXM][33];
    double A[VAR_MAXP][VAR_MAXM*VAR_MAXM];  /* A[l][i + m*j]: eq i, var j at lag l+1 */
    double cons_[VAR_MAXM];
    double Sigma[VAR_MAXM*VAR_MAXM];   /* ML (divisor T) */
    long   T;
    /* per-equation VCE over the stacked coef vector (for granger):
     * column li*m + j is variable j at the li-th lag of the model */
    int    Keq;                        /* m*nl + 1 */
    double *beq;                       /* m x Keq */
    double *Veq;                       /* m x Keq x Keq */
    /* irf storage */
    int    steps;
    double *irf;                       /* (steps+1) x m x m simple */
    double *oirf;                      /* (steps+1) x m x m orthogonalized */
} g_var = {0};

int do_var(Cmd *c);
int do_var(Cmd *c){
    int *vs=NULL, nv, n_temps=0; const char *vlerr=NULL;
    nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    if(nv < 2 || nv > VAR_MAXM){ tea_err("var: 2..%d variables required\n", VAR_MAXM);
        free(vs); tsop_drop_temps(c->f,n_temps); return 111; }
    /* lags(numlist): 2, 1/2, 1 3, 1/2 4 ... — the lags in the model.
     * Default 1 2. */
    int lagv[VAR_MAXP], nlag = 0, p = 0;
    char lb[64]="";
    if(opt_value(c->options,"lags",lb,sizeof lb) && lb[0]){
        char in[VAR_MAXP+1] = {0};
        char *sv2 = NULL; int bad = 0;
        for(char *t = strtok_r(lb, " ,", &sv2); t && !bad; t = strtok_r(NULL, " ,", &sv2)){
            char *e1 = NULL; long a = strtol(t, &e1, 10), b = a;
            if(e1 == t) bad = 1;
            else if(*e1 == '/'){ char *e2 = NULL; b = strtol(e1+1, &e2, 10); if(e2 == e1+1 || *e2) bad = 1; }
            else if(*e1) bad = 1;
            if(!bad && (a < 1 || b < a || b > VAR_MAXP)) bad = 1;
            for(long l = a; l <= b && !bad; l++) in[l] = 1;
        }
        if(bad){ tea_err("var: lags() takes lags between 1 and %d, as in lags(1/2) or lags(1 3)\n", VAR_MAXP);
            free(vs); tsop_drop_temps(c->f,n_temps); return 198; }
        for(int l = 1; l <= VAR_MAXP; l++) if(in[l]){ lagv[nlag++] = l; p = l; }
    } else { lagv[0] = 1; lagv[1] = 2; nlag = 2; p = 2; }
    if(nlag < 1){ tea_err("var: lags out of range\n"); free(vs); tsop_drop_temps(c->f,n_temps); return 198; }
    /* dfk: the residual covariance and the standard errors divide by
     * T - K rather than T; small: t rather than z */
    int o_dfk = opt_present(c->options, "dfk");
    int o_small = opt_present(c->options, "small");
    size_t *rows = malloc(c->f->nobs*sizeof(size_t));
    long n = ts_sample(c->f, vs, nv, rows);
    if(n < 0){ free(vs); free(rows); tsop_drop_temps(c->f,n_temps); return 111; }
    long T = n - p;
    int m = nv, K = m*nlag + 1;
    if(T <= K+1){ tea_err("var: insufficient observations\n");
        free(vs); free(rows); tsop_drop_temps(c->f,n_temps); return 2000; }
    double *X = malloc((size_t)T*K*sizeof(double));
    for(long t=0;t<T;t++){
        int col=0;
        for(int li=0;li<nlag;li++)
            for(int j=0;j<m;j++)
                X[(size_t)(col++)*T + t] = c->f->vars[vs[j]].num[rows[t+p-lagv[li]]];
        X[(size_t)(K-1)*T + t] = 1.0;
    }
    free(g_var.beq); free(g_var.Veq); free(g_var.irf); free(g_var.oirf);
    memset(&g_var, 0, sizeof g_var);
    g_var.m=m; g_var.p=p; g_var.T=T; g_var.Keq=K;
    g_var.nl=nlag; for(int li=0;li<nlag;li++) g_var.lagv[li]=lagv[li];
    for(int j=0;j<m;j++) snprintf(g_var.names[j],33,"%s",c->f->vars[vs[j]].name);
    g_var.beq = calloc((size_t)m*K, sizeof(double));
    g_var.Veq = calloc((size_t)m*K*K, sizeof(double));
    double *E = malloc((size_t)T*m*sizeof(double));
    double *Binv = calloc((size_t)K*K,sizeof(double));
    double loglik = 0; (void)loglik;
    double *r2 = calloc(m,sizeof(double)), *rmse = calloc(m,sizeof(double));
    double *rssv = calloc(m,sizeof(double));
    for(int i=0;i<m;i++){
        double *y = malloc((size_t)T*sizeof(double));
        for(long t=0;t<T;t++) y[t] = c->f->vars[vs[i]].num[rows[t+p]];
        double *b = g_var.beq + (size_t)i*K;
        double *e = E + (size_t)i*T;
        if(ts_ols(X,y,T,K,b,e,Binv)){ tea_err("var: singular system\n");
            free(y); free(X); free(E); free(Binv); free(vs); free(rows);
            free(r2); free(rmse); free(rssv); tsop_drop_temps(c->f,n_temps); return 2000; }
        double rss=0, tss=0, mean=0;
        for(long t=0;t<T;t++) mean += y[t]; mean/=T;
        for(long t=0;t<T;t++){ rss+=e[t]*e[t]; tss+=(y[t]-mean)*(y[t]-mean); }
        r2[i] = tss>0? 1.0-rss/tss : 0;
        rmse[i] = sqrt(rss/(T-K));
        rssv[i] = rss;
        /* the variance of the estimates uses the ML residual variance
         * (divisor T), or T - K with dfk */
        double s2 = o_dfk ? rss/(T-K) : rss/T;
        double *V = g_var.Veq + (size_t)i*K*K;
        for(int a=0;a<K;a++) for(int b2=0;b2<K;b2++)
            V[(size_t)a*K+b2] = s2*Binv[(size_t)a*K+b2];
        for(int li=0;li<nlag;li++) for(int j=0;j<m;j++)
            g_var.A[lagv[li]-1][i + m*j] = b[li*m + j];
        g_var.cons_[i] = b[K-1];
        free(y);
    }
    /* Sigma (ML) */
    for(int i=0;i<m;i++) for(int j=0;j<m;j++){
        double s=0; for(long t=0;t<T;t++) s += E[(size_t)i*T+t]*E[(size_t)j*T+t];
        g_var.Sigma[i + m*j] = s/T;
    }
    /* log likelihood, information criteria */
    double ll = 0, aic = 0, hq = 0, sb = 0, detml = 0;
    {
        double *Sg = malloc((size_t)m*m*sizeof(double));
        memcpy(Sg, g_var.Sigma, (size_t)m*m*sizeof(double));
        double ldet=0;
        if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'U',m,Sg,m)==0)
            for(int i=0;i<m;i++) ldet += 2.0*log(Sg[(size_t)i*m+i]);
        detml = exp(ldet);
        ll = -0.5*T*(m*log(2*M_PI) + m) - 0.5*T*ldet;
        aic = (-2.0*ll + 2.0*(double)m*K)/T;
        hq  = (-2.0*ll + 2.0*log(log((double)T))*(double)m*K)/T;
        sb  = (-2.0*ll + log((double)T)*(double)m*K)/T;
        free(Sg);
    }
    if(!c->quiet){
    printf("Vector autoregression\n\n");
    printf("Sample: %ld obs                                 Observations  = %8ld\n", T, T);
    printf("Log-likelihood = %10.4f                     AIC           = %10.5f\n", ll, aic);
    printf("                                                HQIC          = %10.5f\n", hq);
    printf("                                                SBIC          = %10.5f\n", sb);
    printf("\nEquation          Params      RMSE     R-sq\n");
    printf("--------------------------------------------\n");
    for(int i=0;i<m;i++)
        printf("%-18s %5d %9.4g %8.4f\n", g_var.names[i], K, rmse[i], r2[i]);
    printf("--------------------------------------------\n");
    double zc = o_small ? gsl_cdf_tdist_Pinv(0.975, (double)(T-K)) : gsl_cdf_ugaussian_Pinv(0.975);
    for(int i=0;i<m;i++){
        printf("\n------------------------------------------------------------------------------\n");
        printf("%12.12s |   Estimate  Std. error      %c p-value     lower 95%%   upper 95%%\n",
               g_var.names[i], o_small ? 't' : 'z');
        printf("-------------+----------------------------------------------------------------\n");
        double *b = g_var.beq + (size_t)i*K;
        double *V = g_var.Veq + (size_t)i*K*K;
        for(int col=0;col<K;col++){
            char nm[48];
            if(col==K-1) snprintf(nm,sizeof nm,"_cons");
            else snprintf(nm,sizeof nm,"%s L%d", g_var.names[col%m], lagv[col/m]);
            double se = sqrt(V[(size_t)col*K+col]);
            double z = b[col]/se;
            double pv = o_small ? 2.0*gsl_cdf_tdist_Q(fabs(z), (double)(T-K))
                                : 2.0*(1.0-gsl_cdf_ugaussian_P(fabs(z)));
            printf("%12.12s | %10.6g  %10.6g %7.2f %6.3f    %10.6g  %10.6g\n",
                   nm, b[col], se, z, pv, b[col]-zc*se, b[col]+zc*se);
        }
    }
    printf("------------------------------------------------------------------------------\n");
    if(o_dfk) printf("Residual covariance and standard errors divide by T - K (dfk).\n");
    }

    /* stored results */
    {
        char bb[48], key[120];
        #define VSET(name, fmt_, val) do{ snprintf(bb, sizeof bb, fmt_, val); mac_set(&c->ip->rret, name, bb); }while(0)
        mac_set(&c->ip->rret, "e(cmd)", "var");
        VSET("e(N)", "%ld", T);
        VSET("e(neqs)", "%d", m);
        VSET("e(k)", "%d", m*K);
        VSET("e(df_eq)", "%d", K);
        VSET("e(mlag)", "%d", p);
        VSET("e(ll)", "%.17g", ll);
        VSET("e(aic)", "%.17g", aic);
        VSET("e(hqic)", "%.17g", hq);
        VSET("e(sbic)", "%.17g", sb);
        VSET("e(detsig_ml)", "%.17g", detml);
        VSET("e(detsig)", "%.17g", o_dfk ? detml * pow((double)T/(double)(T-K), m) : detml);
        VSET("e(fpe)", "%.17g", detml * pow((double)(T+K)/(double)(T-K), m));
        if(o_small) VSET("e(df_r)", "%ld", T-K);
        if(c->f->ts_time >= 0){
            VSET("e(tmin)", "%.17g", c->f->vars[c->f->ts_time].num[rows[p]]);
            VSET("e(tmax)", "%.17g", c->f->vars[c->f->ts_time].num[rows[n-1]]);
        }
        {
            char dv[400] = ""; size_t pos = 0;
            for(int i=0;i<m && pos+34<sizeof dv;i++)
                pos += (size_t)snprintf(dv+pos, sizeof dv-pos, "%s%s", i?" ":"", g_var.names[i]);
            mac_set(&c->ip->rret, "e(depvar)", dv);
        }
        for(int i=0;i<m;i++){
            double *b = g_var.beq + (size_t)i*K;
            double *V = g_var.Veq + (size_t)i*K*K;
            snprintf(key,sizeof key,"e(rmse_%d)",i+1); VSET(key, "%.17g", rmse[i]);
            snprintf(key,sizeof key,"e(r2_%d)",i+1);   VSET(key, "%.17g", r2[i]);
            snprintf(key,sizeof key,"e(obs_%d)",i+1);  VSET(key, "%ld", T);
            snprintf(key,sizeof key,"e(k_%d)",i+1);    VSET(key, "%d", K);
            snprintf(key,sizeof key,"e(df_m%d)",i+1);  VSET(key, "%d", K-1);
            if(rssv[i] > 0){
                snprintf(key,sizeof key,"e(ll_%d)",i+1);
                VSET(key, "%.17g", -0.5*T*(1.0 + log(2*M_PI) + log(rssv[i]/T)));
                /* Wald test that every coefficient but the constant is 0:
                 * (TSS - RSS) / s2 with the s2 the standard errors use */
                double tss_i = r2[i] < 1 ? rssv[i]/(1.0-r2[i]) : 0;
                double s2 = o_dfk ? rssv[i]/(T-K) : rssv[i]/T;
                snprintf(key,sizeof key, o_small ? "e(F_%d)" : "e(chi2_%d)", i+1);
                VSET(key, "%.17g", o_small ? (tss_i-rssv[i])/s2/(K-1) : (tss_i-rssv[i])/s2);
            }
            /* _b[eq:L.var], _b[eq:L2.var], _b[eq:_cons] and their _se */
            for(int col=0;col<K;col++){
                char cn[80];
                if(col==K-1) snprintf(cn,sizeof cn,"_cons");
                else if(lagv[col/m]==1) snprintf(cn,sizeof cn,"L.%s",g_var.names[col%m]);
                else snprintf(cn,sizeof cn,"L%d.%s",lagv[col/m],g_var.names[col%m]);
                snprintf(key,sizeof key,"_b[%s:%s]",g_var.names[i],cn); VSET(key, "%.17g", b[col]);
                snprintf(key,sizeof key,"_se[%s:%s]",g_var.names[i],cn);
                VSET(key, "%.17g", sqrt(V[(size_t)col*K+col]));
            }
        }
        #undef VSET
        /* e(b), e(V), e(Sigma) (v1.6.93).  The coefficients of an equation
         * stand as Stata lists them: the lags of the first variable, the
         * lags of the second, ..., the constant.  The covariance between
         * two equations is Sigma[i,j] (X'X)^-1. */
        {
            int nl = nlag, KK = m*K;
            int *perm = malloc((size_t)K*sizeof(int));      /* Stata's place -> tea's column */
            { int q=0; for(int j=0;j<m;j++) for(int li=0;li<nl;li++) perm[q++] = li*m + j; perm[q] = K-1; }
            double *bv = malloc((size_t)KK*sizeof(double));
            double *Vv = malloc((size_t)KK*KK*sizeof(double));
            char (*cn)[33] = calloc((size_t)KK, 33);
            double sc = o_dfk ? (double)T/(double)(T-K) : 1.0;
            for(int i=0;i<m;i++) for(int a=0;a<K;a++){
                int col = perm[a];
                bv[i*K+a] = g_var.beq[(size_t)i*K + col];
                if(col==K-1) snprintf(cn[i*K+a],33,"%.20s:_cons",g_var.names[i]);
                else if(lagv[col/m]==1) snprintf(cn[i*K+a],33,"%.14s:L.%.14s",g_var.names[i],g_var.names[col%m]);
                else snprintf(cn[i*K+a],33,"%.13s:L%d.%.13s",g_var.names[i],lagv[col/m],g_var.names[col%m]);
                for(int i2=0;i2<m;i2++) for(int a2=0;a2<K;a2++)
                    Vv[(size_t)(i*K+a)*KK + (i2*K+a2)] =
                        sc * g_var.Sigma[i + m*i2] * Binv[(size_t)col*K + perm[a2]];
            }
            char rn1[1][33]; snprintf(rn1[0],33,"y1");
            tea_mat_set("e(b)", 1, KK, bv, (const char(*)[33])rn1, (const char(*)[33])cn);
            tea_mat_set("e(V)", KK, KK, Vv, (const char(*)[33])cn, (const char(*)[33])cn);
            double *Sg = malloc((size_t)m*m*sizeof(double));
            for(int i=0;i<m;i++) for(int j=0;j<m;j++) Sg[i*m+j] = sc * g_var.Sigma[i + m*j];
            tea_mat_set("e(Sigma)", m, m, Sg, (const char(*)[33])g_var.names, (const char(*)[33])g_var.names);
            free(perm); free(bv); free(Vv); free(cn); free(Sg);
        }
    }
    g_var.valid = 1;
    free(X); free(E); free(Binv); free(vs); free(rows); free(r2); free(rmse); free(rssv);
    tsop_drop_temps(c->f,n_temps);
    return 0;
}

/* The VAR is kept for vargranger and irf create.  It is theirs to use
 * while it is the current estimation: after  var / regress / vargranger
 * Stata has no VAR to test, and tea (until v1.6.93) tested the old one. */
static int var_current(Cmd *c){
    const char *ec = mac_get(c->ip->rret, "e(cmd)");
    return g_var.valid && ec && !strcmp(ec, "var");
}

int do_vargranger(Cmd *c);
int do_vargranger(Cmd *c){
    if(!var_current(c)){ tea_err("vargranger: the last estimation is not a var (run var first)\n"); return 301; }
    int m=g_var.m, p=g_var.nl, K=g_var.Keq;    /* p: the number of lags in the model */
    printf("Granger causality Wald tests\n");
    printf("------------------------------------------------------------------\n");
    printf("  Equation           Excluded             chi2     df      p-value\n");
    printf("------------------------------------------------------------------\n");
    /* r(gstats), as Stata has it: a row for each line of the table, in
     * the table's order, with the columns chi2, df and p (v1.6.92) */
    int grows = m*m, gi = 0;
    double *gst = calloc((size_t)grows*3, sizeof(double));
    char (*grn)[33] = calloc((size_t)grows, 33);
    for(int i=0;i<m;i++){
        double *b = g_var.beq + (size_t)i*K;
        double *V = g_var.Veq + (size_t)i*K*K;
        double all_chi2=0; int all_df=0;
        /* per excluded variable j != i: coefficients at cols l*m+j, l=0..p-1 */
        for(int j=0;j<m;j++){
            if(j==i) continue;
            int q=p;
            double *Vs=malloc((size_t)q*q*sizeof(double));
            double *bs=malloc((size_t)q*sizeof(double));
            for(int a=0;a<q;a++){
                bs[a]=b[a*m+j];
                for(int b2=0;b2<q;b2++)
                    Vs[(size_t)a*q+b2]=V[(size_t)(a*m+j)*K + (b2*m+j)];
            }
            double W=0;
            if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'U',q,Vs,q)==0){
                double *x=malloc((size_t)q*sizeof(double));
                memcpy(x,bs,(size_t)q*sizeof(double));
                LAPACKE_dpotrs(LAPACK_COL_MAJOR,'U',q,1,Vs,q,x,q);
                for(int a=0;a<q;a++) W+=bs[a]*x[a];
                free(x);
            }
            printf("  %-18s %-18s %8.3f  %5d  %10.3f\n",
                   g_var.names[i], g_var.names[j], W, q,
                   1.0-gsl_cdf_chisq_P(W,q));
            if(gi<grows){ gst[gi*3]=W; gst[gi*3+1]=q; gst[gi*3+2]=1.0-gsl_cdf_chisq_P(W,q);
                          snprintf(grn[gi],33,"%.15s:%.15s",g_var.names[i],g_var.names[j]); gi++; }
            all_chi2 += W; all_df += p;   /* block-diagonal approx not exact; do joint properly */
            free(Vs); free(bs);
        }
        /* joint ALL: all lags of all other variables */
        {
            int q=(m-1)*p;
            int *idx=malloc((size_t)q*sizeof(int)); int w=0;
            for(int l=0;l<p;l++) for(int j=0;j<m;j++) if(j!=i) idx[w++]=l*m+j;
            double *Vs=malloc((size_t)q*q*sizeof(double));
            double *bs=malloc((size_t)q*sizeof(double));
            for(int a=0;a<q;a++){ bs[a]=b[idx[a]];
                for(int b2=0;b2<q;b2++) Vs[(size_t)a*q+b2]=V[(size_t)idx[a]*K+idx[b2]]; }
            double W=0;
            if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'U',q,Vs,q)==0){
                double *x=malloc((size_t)q*sizeof(double));
                memcpy(x,bs,(size_t)q*sizeof(double));
                LAPACKE_dpotrs(LAPACK_COL_MAJOR,'U',q,1,Vs,q,x,q);
                for(int a=0;a<q;a++) W+=bs[a]*x[a];
                free(x);
            }
            printf("  %-18s %-18s %8.3f  %5d  %10.3f\n",
                   g_var.names[i], "ALL", W, q, 1.0-gsl_cdf_chisq_P(W,q));
            if(gi<grows){ gst[gi*3]=W; gst[gi*3+1]=q; gst[gi*3+2]=1.0-gsl_cdf_chisq_P(W,q);
                          snprintf(grn[gi],33,"%.15s:ALL",g_var.names[i]); gi++; }
            free(Vs); free(bs); free(idx);
        }
    }
    printf("------------------------------------------------------------------\n");
    {
        char gcn[3][33] = {"chi2","df","p"};
        tea_mat_drop_family('r');
        tea_mat_set("r(gstats)", gi, 3, gst, (const char(*)[33])grn, (const char(*)[33])gcn);
    }
    free(gst); free(grn);
    return 0;
}

/* The active irf file (irf set, or set() of irf create). */
static char g_irf_file[1024] = "";

/* FILE[, replace] -> the file name with .irf, and whether to replace */
static void irf_file_arg(const char *arg, char *fn, size_t n, int *replace){
    char buf[1024]; snprintf(buf,sizeof buf,"%s",arg);
    *replace = 0;
    char *cm = strchr(buf,',');
    if(cm){ *cm = 0; if(strstr(cm+1,"replace")) *replace = 1; }
    char *s = buf; while(*s==' ') s++;
    size_t L = strlen(s); while(L && s[L-1]==' ') s[--L] = 0;
    if(L>=2 && s[0]=='"' && s[L-1]=='"'){ s[L-1]=0; s++; }
    snprintf(fn,n,"%s",s);
    const char *sl = strrchr(fn,'/');
    if(fn[0] && !strchr(sl?sl:fn,'.') && strlen(fn)+5<n) strcat(fn,".irf");
}

/* Write the responses under the name nm into the irf file: a Stata
 * dataset with a row for each step, impulse and response, and the
 * variables irfname, step, impulse, response, irf, oirf, cirf, coirf,
 * fevd -- the names Stata's irf file has for them.  The standard errors
 * (stdirf, ...) are not there: tea does not compute them.  Returns rc. */
static int irf_write(Cmd *c, const char *nm, const char *fn, int file_replace, int name_replace){
    int m=g_var.m, H=g_var.steps;
    Frame *u = frame_create(c->ws, "__irf_file");
    FILE *fp = file_replace ? NULL : fopen(fn,"rb");
    if(fp){
        fclose(fp);
        const char *err=NULL;
        int lrc = tea_load_file(u, c->ws, fn, &err);
        if(lrc){ tea_err("irf create: %s is not an irf file tea can read%s%s\n", fn, err?": ":"", err?err:"");
                 tea_drop_frame(c->ws,u); return lrc; }
        static const char *need[] = {"irfname","step","impulse","response","irf","oirf","cirf","coirf","fevd"};
        for(int k=0;k<9;k++){
            int vi = var_find(u,need[k]);
            if(vi<0 || (u->vars[vi].type==VT_STR) != (k==0||k==2||k==3)){
                tea_err("irf create: %s holds no variable %s as an irf file of tea has it;\n"
                        "            set(%s, replace) starts the file anew\n", fn, need[k], fn);
                tea_drop_frame(c->ws,u); return 198; }
        }
        /* results of that name: an error, or replaced */
        Variable *nv = &u->vars[var_find(u,"irfname")];
        size_t keep=0, had=0;
        for(size_t r=0;r<u->nobs;r++) if(!strcmp(str_get(nv,r),nm)) had++;
        if(had && !name_replace){
            tea_err("irf create: irfname %s is already in %s (the option replace replaces it)\n", nm, fn);
            tea_drop_frame(c->ws,u); return 110; }
        if(had){
            for(size_t r=0;r<u->nobs;r++){
                nv = &u->vars[var_find(u,"irfname")];
                if(!strcmp(str_get(nv,r),nm)) continue;
                if(keep!=r) for(int j=0;j<u->nvar;j++){
                    Variable *v=&u->vars[j];
                    if(v->type==VT_NUM) v->num[keep]=v->num[r];
                    else { char *t=strdup(str_get(v,r)); str_set(v,keep,t); free(t); }
                }
                keep++;
            }
            frame_set_nobs(u,keep);
        }
    } else {
        var_add(u,"irfname",VT_STR); var_add(u,"step",VT_NUM);
        var_add(u,"impulse",VT_STR); var_add(u,"response",VT_STR);
        var_add(u,"irf",VT_NUM); var_add(u,"oirf",VT_NUM);
        var_add(u,"cirf",VT_NUM); var_add(u,"coirf",VT_NUM); var_add(u,"fevd",VT_NUM);
    }
    size_t r0 = u->nobs;
    frame_set_nobs(u, r0 + (size_t)(H+1)*m*m);
    /* variables an older file has and this one does not fill stay missing */
    size_t r = r0;
    for(int imp=0;imp<m;imp++) for(int res=0;res<m;res++){
        double ci=0, co=0, num=0;
        for(int h=0;h<=H;h++, r++){
            double x = g_var.irf [(size_t)h*m*m + res + m*imp];
            double o = g_var.oirf[(size_t)h*m*m + res + m*imp];
            ci += x; co += o;
            /* fevd at step h: the share of the impulse in the variance
             * of the h-step forecast error of the response (0 at step 0) */
            double fe = 0;
            if(h>0){
                double mse=0;
                for(int k=0;k<m;k++) for(int i=0;i<h;i++){
                    double t2 = g_var.oirf[(size_t)i*m*m + res + m*k]; mse += t2*t2; }
                fe = mse>0 ? num/mse : 0;
            }
            num += o*o;
            str_set(&u->vars[var_find(u,"irfname")], r, nm);
            u->vars[var_find(u,"step")].num[r] = h;
            str_set(&u->vars[var_find(u,"impulse")], r, g_var.names[imp]);
            str_set(&u->vars[var_find(u,"response")], r, g_var.names[res]);
            u->vars[var_find(u,"irf")].num[r] = x;
            u->vars[var_find(u,"oirf")].num[r] = o;
            u->vars[var_find(u,"cirf")].num[r] = ci;
            u->vars[var_find(u,"coirf")].num[r] = co;
            u->vars[var_find(u,"fevd")].num[r] = fe;
        }
    }
    const char *err=NULL;
    int wrc = dta_write(u, c->ws, fn, 118, &err);
    tea_drop_frame(c->ws,u);
    if(wrc){ tea_err("irf create: cannot write %s%s%s\n", fn, err?": ":"", err?err:""); return wrc; }
    return 0;
}

int do_irf(Cmd *c);
int do_irf(Cmd *c){
    char sub[16]=""; sscanf(c->args,"%15[a-z]",sub);
    if(!strcmp(sub,"set")){
        /* irf set FILE[, replace]: the file irf create writes to.  The
         * comma and replace are options to the parser. */
        const char *a = c->args; while(*a==' ') a++;
        a += 3; while(*a==' ') a++;
        if(!*a || *a==','){
            if(g_irf_file[0]) printf("(the active irf file is %s)\n", g_irf_file);
            else printf("(no irf file is active)\n");
            return 0;
        }
        int rpl=0; char fn[1024];
        irf_file_arg(a, fn, sizeof fn, &rpl);
        if(opt_present(c->options,"replace")) rpl = 1;
        if(rpl) remove(fn);
        snprintf(g_irf_file,sizeof g_irf_file,"%s",fn);
        if(!c->quiet) printf("(file %s now active)\n", fn);
        return 0;
    }
    if(!strcmp(sub,"create")){
        if(!var_current(c)){ tea_err("irf create: the last estimation is not a var (run var first)\n"); return 301; }
        char sb[16]="";
        int steps = opt_value(c->options,"step",sb,sizeof sb)? atoi(sb) : 8;
        if(steps<1 || steps>64){ tea_err("irf: step(#) out of range\n"); return 198; }
        /* irf create NAME [, set(FILE[, replace]) replace]: the responses
         * go to an irf file under that name, as in Stata.  With no name
         * (tea's older form) they are kept in memory for irf table. */
        char nm[64]="";
        { const char *a = c->args; while(*a==' ') a++;
          a += strcspn(a," ,");                 /* past the word create */
          while(*a==' ') a++;
          if(*a && *a!=',') sscanf(a,"%63[^ ,]",nm); }
        char setb[1024]=""; int have_set = opt_value(c->options,"set",setb,sizeof setb);
        int name_replace = opt_present(c->options,"replace");
        char fn[1024]=""; int file_replace=0;
        if(have_set) irf_file_arg(setb, fn, sizeof fn, &file_replace);
        else snprintf(fn,sizeof fn,"%s",g_irf_file);
        if(have_set && !nm[0]){ tea_err("irf create: set() names the file; the results need a name too:\n"
                                        "            irf create NAME, set(FILE)\n"); return 198; }
        if(nm[0] && !fn[0]){ tea_err("irf create: no irf file is active.  Name one:\n"
                                     "            irf create %s, set(FILE)      or      irf set FILE\n", nm); return 198; }
        if(have_set && !fn[0]){ tea_err("irf create: set() names no file\n"); return 198; }
        int m=g_var.m, p=g_var.p;
        free(g_var.irf); free(g_var.oirf);
        g_var.irf  = calloc((size_t)(steps+1)*m*m, sizeof(double));
        g_var.oirf = calloc((size_t)(steps+1)*m*m, sizeof(double));
        g_var.steps = steps;
        /* Phi_0 = I; Phi_h = sum_{l=1..min(h,p)} A_l Phi_{h-l} */
        double *Phi = g_var.irf;
        for(int i=0;i<m;i++) Phi[(size_t)0*m*m + i + m*i] = 1.0;
        for(int h=1;h<=steps;h++){
            double *Ph = Phi + (size_t)h*m*m;
            for(int l=1;l<=p && l<=h;l++){
                const double *Al = g_var.A[l-1];
                const double *Pl = Phi + (size_t)(h-l)*m*m;
                cblas_dgemm(CblasColMajor,CblasNoTrans,CblasNoTrans,m,m,m,
                            1.0,Al,m,Pl,m,1.0,Ph,m);
            }
        }
        /* Cholesky lower of Sigma; oirf_h = Phi_h * P */
        double *P = malloc((size_t)m*m*sizeof(double));
        memcpy(P,g_var.Sigma,(size_t)m*m*sizeof(double));
        if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'L',m,P,m)!=0){
            free(P); tea_err("irf: Sigma not positive definite\n"); return 2000; }
        for(int i=0;i<m;i++) for(int j=i+1;j<m;j++) P[(size_t)j*m+i]=0.0;
        for(int h=0;h<=steps;h++)
            cblas_dgemm(CblasColMajor,CblasNoTrans,CblasNoTrans,m,m,m,
                        1.0,g_var.irf+(size_t)h*m*m,m,P,m,0.0,
                        g_var.oirf+(size_t)h*m*m,m);
        free(P);
        if(nm[0]){
            int wrc = irf_write(c, nm, fn, file_replace, name_replace);
            if(wrc) return wrc;
            if(have_set) snprintf(g_irf_file,sizeof g_irf_file,"%s",fn);
            if(!c->quiet) printf("(file %s updated: irfname %s, %d steps, %d variables)\n", fn, nm, steps, m);
        } else if(!c->quiet)
            printf("(irfs computed: %d steps, %d variables, Cholesky order as given)\n",
                   steps, m);
        return 0;
    }
    if(!strcmp(sub,"table")){
        if(!g_var.irf){ tea_err("irf table: run irf create first\n"); return 301; }
        char kind[16]="oirf"; sscanf(c->args,"%*s %15s",kind);
        const double *R = strcmp(kind,"irf")? g_var.oirf : g_var.irf;
        int m=g_var.m;
        for(int imp=0;imp<m;imp++){
            printf("\nResponses to %s impulse (%s)\n", g_var.names[imp],
                   strcmp(kind,"irf")? "orthogonalized":"simple");
            printf("  step");
            for(int r=0;r<m;r++) printf(" %12.12s", g_var.names[r]);
            printf("\n");
            for(int h=0;h<=g_var.steps;h++){
                printf("  %4d", h);
                for(int r=0;r<m;r++)
                    printf(" %12.6g", R[(size_t)h*m*m + r + m*imp]);
                printf("\n");
            }
        }
        return 0;
    }
    tea_err("irf: tea has  irf set FILE[, replace]  |  irf create [NAME] [, set(FILE[, replace]) step(#) replace]\n"
            "              |  irf table [irf|oirf]\n");
    return 198;
}

/* ================= lpirf ============================================= */
int do_lpirf(Cmd *c);
int do_lpirf(Cmd *c){
    /* one variable: the response to its own shock.  A second name was
     * ignored without a word until v1.6.93. */
    char v[65]="", v2[65]="";
    int nvn = sscanf(c->varlist,"%64s %64s",v,v2);
    if(nvn<1){ tea_err("lpirf: a variable is required\n"); return 100; }
    if(nvn>1){ tea_err("lpirf: tea's lpirf takes one variable (the response to its own shock);\n"
                       "       it has no local projections between several variables\n"); return 103; }
    int yi = var_find(c->f, v);
    if(yi<0 || c->f->vars[yi].type!=VT_NUM){ tea_err("lpirf: numeric variable required\n"); return 111; }
    char sb[16]="", lb[32]="";
    int H = opt_value(c->options,"step",sb,sizeof sb)? atoi(sb) : 8;
    /* lags(1/#): the lags 1 to #.  lags(1/4) was read as lags(1) until
     * v1.6.93.  lags(#) with # above 1 is lag # alone in Stata, a model
     * tea's lpirf does not have; tea read it as lags 1 to # until
     * v1.6.93 and refuses it now.  With no lags(): the lags 1 and 2, as
     * in Stata (run 22; tea took 1 to 4 until v1.6.94).  step() is 8
     * unless given, in both. */
    int p = 2;
    if(opt_value(c->options,"lags",lb,sizeof lb)){
        char *e1=NULL; long a1=strtol(lb,&e1,10), b1=a1;
        int bad = (e1==lb), range = 0;
        if(!bad && *e1=='/'){ char *e2=NULL; b1=strtol(e1+1,&e2,10); range=1; if(e2==e1+1 || *e2 || a1!=1) bad=1; }
        else if(!bad && *e1) bad=1;
        if(bad){ tea_err("lpirf: lags() is lags(1/#): the lags 1 to #\n"); return 198; }
        if(!range && a1>1){
            tea_err("lpirf: lags(%ld) is lag %ld alone in Stata, a model tea's lpirf does not have.\n"
                    "       For the lags 1 to %ld write lags(1/%ld)\n", a1, a1, a1, a1);
            return 198; }
        p = (int)b1;
    }
    if(H<1||H>64||p<1||p>24){ tea_err("lpirf: step/lags out of range\n"); return 198; }
    /* As Stata estimates it (found from its results, run 21): the
     * response at step h is the coefficient of L.y in
     *       y[t+h-1]  on  L.y, L2.y, ..., Lp.y, constant
     * all steps on the same rows, the ones that have the furthest
     * lead; the variance divides by T.  The regressors are the same at
     * every step, so the covariance of two steps is that of a
     * multivariate regression: e_h'e_k / T times (X'X)^-1.
     * Until v1.6.93 tea regressed y[t+h] on y[t] and p lags, each step
     * on its own rows, with Newey-West errors.  The option newey (tea's
     * own) keeps those errors, at lag h; it estimates no covariance
     * between steps. */
    bool o_newey = opt_present(c->options,"newey");
    size_t *rows = malloc(c->f->nobs*sizeof(size_t));
    long n = ts_sample(c->f,&yi,1,rows);
    if(n<0){ free(rows); return 111; }
    long T = n - p - (H-1);
    int K = p + 1;
    if(T <= K){ tea_err("lpirf: %ld observations are too few for %d lags and %d steps\n", n, p, H);
                free(rows); return 2001; }
    Variable *yv=&c->f->vars[yi];
    double zc = gsl_cdf_ugaussian_Pinv(0.975);
    double *X=malloc((size_t)T*K*sizeof(double));
    for(long t=0;t<T;t++){
        long base=t+p;                                  /* the row of y[t] */
        for(int l=1;l<=p;l++) X[(size_t)(l-1)*T+t]=yv->num[rows[base-l]];
        X[(size_t)(K-1)*T+t]=1.0;
    }
    double *yy=malloc((size_t)T*sizeof(double));
    double *E=malloc((size_t)T*H*sizeof(double));       /* residuals, a column for each step */
    double *bk=calloc((size_t)K,sizeof(double));
    double *Binv=calloc((size_t)K*K,sizeof(double));
    double *bst = calloc((size_t)H, sizeof(double));
    double *vst = malloc((size_t)H*H*sizeof(double));
    for(int k=0;k<H*H;k++) vst[k] = NAN;
    int rc = 0;
    for(int h=1;h<=H && !rc;h++){
        for(long t=0;t<T;t++) yy[t]=yv->num[rows[t+p+h-1]];
        if(ts_ols(X,yy,T,K,bk,E+(size_t)(h-1)*T,Binv)){ tea_err("lpirf: singular at step %d\n",h); rc = 2000; break; }
        bst[h-1] = bk[0];
    }
    if(!rc){
        if(o_newey){
            double *S=malloc((size_t)T*K*sizeof(double));
            for(int h=1;h<=H;h++){
                const double *e = E+(size_t)(h-1)*T;
                for(int j=0;j<K;j++) for(long t=0;t<T;t++) S[(size_t)j*T+t]=e[t]*X[(size_t)j*T+t];
                double *V=vce_hac(Binv,S,T,K,h,vce_adj_ls_robust(T,K));
                vst[(size_t)(h-1)*H + (h-1)] = V[0];
                free(V);
            }
            free(S);
        } else {
            for(int h=0;h<H;h++) for(int k=0;k<H;k++){
                double sm=0; const double *eh=E+(size_t)h*T, *ek=E+(size_t)k*T;
                for(long t=0;t<T;t++) sm += eh[t]*ek[t];
                vst[(size_t)h*H+k] = sm/(double)T * Binv[0];
            }
        }
    }
    if(!rc && !c->quiet){
        printf("Local-projection impulse responses of %s to its own shock\n", v);
        printf("Lags: 1 to %d      Observations = %ld%s\n\n", p, T,
               o_newey ? "      Newey-West errors, lag = step" : "");
        printf("  step      estimate   std. error        z     lower 95%%   upper 95%%\n");
        printf("---------------------------------------------------------------------\n");
        for(int h=1;h<=H;h++){
            double se=sqrt(vst[(size_t)(h-1)*H + (h-1)]);
            printf("  %4d   %11.6g  %11.6g  %7.2f    %10.6g  %10.6g\n",
                   h, bst[h-1], se, bst[h-1]/se, bst[h-1]-zc*se, bst[h-1]+zc*se);
        }
        printf("---------------------------------------------------------------------\n");
    }
    free(X); free(yy); free(E); free(bk); free(Binv); free(rows);
    /* stored results: e(b), the responses at steps 1 .. H, and e(V) */
    if(!rc){
        char bb[48];
        char (*cn)[33] = calloc((size_t)H, 33);
        for(int h=1;h<=H;h++) snprintf(cn[h-1],33,"F%d.%.24s",h,v);
        char rn1[1][33]; snprintf(rn1[0],33,"y1");
        mac_set(&c->ip->rret, "e(cmd)", "lpirf");
        mac_set(&c->ip->rret, "e(depvar)", v);
        snprintf(bb,sizeof bb,"%d",H);  mac_set(&c->ip->rret, "e(step)", bb);
        snprintf(bb,sizeof bb,"%d",p);  mac_set(&c->ip->rret, "e(lags)", bb);
        snprintf(bb,sizeof bb,"%ld",T); mac_set(&c->ip->rret, "e(N)", bb);
        tea_mat_set("e(b)", 1, H, bst, (const char(*)[33])rn1, (const char(*)[33])cn);
        tea_mat_set("e(V)", H, H, vst, (const char(*)[33])cn, (const char(*)[33])cn);
        free(cn);
    }
    free(bst); free(vst);
    return rc;
}

/* ================= vecrank =========================================== */
int do_vecrank(Cmd *c);
int do_vecrank(Cmd *c){
    int *vs=NULL, nv, n_temps=0; const char *vlerr=NULL;
    nv = tsop_expand_varlist(c->f, c->varlist, &vs, &n_temps, &vlerr);
    if(nv<2 || nv>6){ tea_err("vecrank: 2..6 variables required\n"); free(vs); return 111; }
    char lb[16]="";
    int p = opt_value(c->options,"lags",lb,sizeof lb)? atoi(lb) : 2;   /* VAR lags */
    if(p<1||p>8){ tea_err("vecrank: lags out of range\n"); free(vs); return 198; }
    size_t *rows=malloc(c->f->nobs*sizeof(size_t));
    long n=ts_sample(c->f,vs,nv,rows);
    if(n<0){ free(vs); free(rows); tsop_drop_temps(c->f,n_temps); return 111; }
    int m=nv;
    long T=n-p;
    int Kz = m*(p-1)+1;                 /* lagged differences + constant */
    if(T <= m*p+2){ tea_err("vecrank: insufficient observations\n");
        free(vs); free(rows); tsop_drop_temps(c->f,n_temps); return 2000; }
    /* Z0 = D.y_t (T x m); Z1 = y_{t-1} (T x m); Z2 = [D.y lags, 1] (T x Kz) */
    double *Z0=malloc((size_t)T*m*sizeof(double));
    double *Z1=malloc((size_t)T*m*sizeof(double));
    double *Z2=malloc((size_t)T*Kz*sizeof(double));
    for(long t=0;t<T;t++){
        for(int j=0;j<m;j++){
            double yt = c->f->vars[vs[j]].num[rows[t+p]];
            double y1 = c->f->vars[vs[j]].num[rows[t+p-1]];
            Z0[(size_t)j*T+t]=yt-y1;
            Z1[(size_t)j*T+t]=y1;
        }
        int col=0;
        for(int l=1;l<p;l++)
            for(int j=0;j<m;j++){
                double a=c->f->vars[vs[j]].num[rows[t+p-l]];
                double b=c->f->vars[vs[j]].num[rows[t+p-l-1]];
                Z2[(size_t)(col++)*T+t]=a-b;
            }
        Z2[(size_t)(Kz-1)*T+t]=1.0;
    }
    /* residuals R0, R1 of Z0, Z1 on Z2 */
    double *R0=malloc((size_t)T*m*sizeof(double));
    double *R1=malloc((size_t)T*m*sizeof(double));
    {
        double *b=calloc(Kz,sizeof(double));
        for(int j=0;j<m;j++){
            ts_ols(Z2, Z0+(size_t)j*T, T, Kz, b, R0+(size_t)j*T, NULL);
            ts_ols(Z2, Z1+(size_t)j*T, T, Kz, b, R1+(size_t)j*T, NULL);
        }
        free(b);
    }
    /* Sij = Ri'Rj / T */
    double S00[36],S01[36],S11[36];
    cblas_dgemm(CblasColMajor,CblasTrans,CblasNoTrans,m,m,(int)T,1.0/T,R0,(int)T,R0,(int)T,0.0,S00,m);
    cblas_dgemm(CblasColMajor,CblasTrans,CblasNoTrans,m,m,(int)T,1.0/T,R0,(int)T,R1,(int)T,0.0,S01,m);
    cblas_dgemm(CblasColMajor,CblasTrans,CblasNoTrans,m,m,(int)T,1.0/T,R1,(int)T,R1,(int)T,0.0,S11,m);
    /* eigenvalues of S11^-1 S10 S00^-1 S01 via generalized symmetric problem:
       (S10 S00^-1 S01) v = lambda S11 v  — dsygv */
    double A[36], B[36], C1[36];
    memcpy(B,S11,(size_t)m*m*sizeof(double));
    /* C1 = S00^-1 S01  (solve S00 * C1 = S01) */
    memcpy(A,S00,(size_t)m*m*sizeof(double));
    memcpy(C1,S01,(size_t)m*m*sizeof(double));
    LAPACKE_dposv(LAPACK_COL_MAJOR,'U',m,m,A,m,C1,m);
    /* A = S10 * C1 = S01' * C1 */
    cblas_dgemm(CblasColMajor,CblasTrans,CblasNoTrans,m,m,m,1.0,S01,m,C1,m,0.0,A,m);
    double lam[6];
    if(LAPACKE_dsygv(LAPACK_COL_MAJOR,1,'N','U',m,A,m,B,m,lam)!=0){
        tea_err("vecrank: eigenproblem failed\n");
        free(Z0);free(Z1);free(Z2);free(R0);free(R1);free(vs);free(rows);
        tsop_drop_temps(c->f,n_temps); return 2000; }
    /* descending */
    for(int i=0;i<m/2;i++){ double t2=lam[i]; lam[i]=lam[m-1-i]; lam[m-1-i]=t2; }
    /* Osterwald-Lenum (1992) 5% trace CVs, unrestricted constant */
    static const double ol5[6] = {3.76, 15.41, 29.68, 47.21, 68.52, 94.15};
    printf("Johansen cointegration rank test\n");
    printf("Trend: constant                                 Observations  = %8ld\n", T);
    printf("Sample: %ld obs                                 Number of lags = %7d\n", T, p);
    printf("\n---------------------------------------------------------------\n");
    printf("    Rank                                 Trace       5%% critical\n");
    printf("   (max)   Params    Eigenvalue      statistic          value\n");
    printf("---------------------------------------------------------------\n");
    int sel = -1;
    for(int r=0;r<=m;r++){
        double tr=0;
        for(int i=r;i<m;i++) tr += log(1.0-lam[i]);
        tr *= -(double)T;
        int parms = m*(m*(p-1)+1) + r*(2*m-r);
        char ev[16];
        if(r==0) snprintf(ev,sizeof ev,"%10s","-");
        else     snprintf(ev,sizeof ev,"%10.5f",lam[r-1]);
        if(r<m){
            double cv = ol5[m-r-1];
            int star = (sel<0 && tr < cv);
            if(star) sel=r;
            printf("   %4d  %8d  %s   %12.4f%s  %12.2f\n",
                   r, parms, ev, tr, star? "*":" ", cv);
        } else {
            if(sel<0) sel=m;
            printf("   %4d  %8d  %s\n", r, parms, ev);
        }
    }
    printf("---------------------------------------------------------------\n");
    printf("* selected rank (trace test, 5%% level): %d\n", sel);
    /* stored results (v1.6.93), under Stata's names: the vectors
     * e(trace), e(max), e(lambda) (ranks 0 .. m-1) and e(k_rank), e(ll),
     * e(aic), e(hqic), e(sbic) (ranks 0 .. m), and the rank the trace
     * test selects at 5%, e(k_ce95).
     *   ll(r) = -T/2 [ m (1 + ln 2 pi) + ln|S00| + sum_{i<=r} ln(1 - lambda_i) ] */
    {
        double ld00 = 0;
        { double Ch[36]; memcpy(Ch,S00,(size_t)m*m*sizeof(double));
          if(LAPACKE_dpotrf(LAPACK_COL_MAJOR,'U',m,Ch,m)==0)
              for(int i=0;i<m;i++) ld00 += 2.0*log(Ch[(size_t)i*m+i]);
          else ld00 = NAN; }
        double trv[6], mxv[6], kr[7], llv[7], aicv[7], hqv[7], sbv[7];
        int best_sb=0, best_hq=0;
        for(int r=0;r<=m;r++){
            double s=0; for(int i=0;i<r;i++) s += log(1.0-lam[i]);
            llv[r] = -0.5*(double)T*(m*(1.0+log(2*M_PI)) + ld00 + s);
            kr[r]  = m*(m*(p-1)+1) + r*(2*m-r);
            aicv[r] = (-2.0*llv[r] + 2.0*kr[r])/T;
            hqv[r]  = (-2.0*llv[r] + 2.0*log(log((double)T))*kr[r])/T;
            sbv[r]  = (-2.0*llv[r] + log((double)T)*kr[r])/T;
            if(sbv[r] < sbv[best_sb]) best_sb = r;
            if(hqv[r] < hqv[best_hq]) best_hq = r;
            if(r<m){
                double tr=0; for(int i=r;i<m;i++) tr += log(1.0-lam[i]);
                trv[r] = -(double)T*tr;
                mxv[r] = -(double)T*log(1.0-lam[r]);
            }
        }
        char bb[48];
        #define VSET(name, fmt_, val) do{ snprintf(bb, sizeof bb, fmt_, val); mac_set(&c->ip->rret, name, bb); }while(0)
        mac_set(&c->ip->rret, "e(cmd)", "vecrank");
        mac_set(&c->ip->rret, "e(trend)", "constant");
        VSET("e(N)", "%ld", T);
        VSET("e(k_eq)", "%d", m);
        VSET("e(k_dv)", "%d", m);
        VSET("e(n_lags)", "%d", p);
        VSET("e(k_ce95)", "%d", sel);
        VSET("e(k_cesbic)", "%d", best_sb);
        VSET("e(k_cehqic)", "%d", best_hq);
        if(c->f->ts_time >= 0){
            VSET("e(tmin)", "%.17g", c->f->vars[c->f->ts_time].num[rows[p]]);
            VSET("e(tmax)", "%.17g", c->f->vars[c->f->ts_time].num[rows[n-1]]);
        }
        #undef VSET
        tea_mat_set("e(trace)",  1, m,   trv,  NULL, NULL);
        tea_mat_set("e(max)",    1, m,   mxv,  NULL, NULL);
        tea_mat_set("e(lambda)", 1, m,   lam,  NULL, NULL);
        tea_mat_set("e(k_rank)", 1, m+1, kr,   NULL, NULL);
        tea_mat_set("e(ll)",     1, m+1, llv,  NULL, NULL);
        tea_mat_set("e(aic)",    1, m+1, aicv, NULL, NULL);
        tea_mat_set("e(hqic)",   1, m+1, hqv,  NULL, NULL);
        tea_mat_set("e(sbic)",   1, m+1, sbv,  NULL, NULL);
    }
    free(Z0);free(Z1);free(Z2);free(R0);free(R1);free(vs);free(rows);
    tsop_drop_temps(c->f,n_temps);
    return 0;
}
