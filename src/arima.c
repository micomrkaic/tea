/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * arima.c — ARIMA(p,d,q) via EXACT maximum likelihood on the
 * state-space engine (kalman.c), per DESIGN_SSPACE.md §8.2.
 *
 * Syntax:
 *   arima y [exog_varlist] [if] [in], arima(p d q) [noconstant]
 *
 *   y           dependent (time-series) variable
 *   exog        optional exogenous regressors (ARIMAX)
 *   p           AR order
 *   d           difference order (0..2 typical)
 *   q           MA order
 *
 * Model after d-th differencing:
 *   y*_t = μ + β'x_t + ε_t
 *   ε_t  = Σ_{i=1..p} φ_i (y*_{t-i} - μ - β'x_{t-i})
 *        + Σ_{j=1..q} θ_j ε_{t-j} + u_t
 *   u_t ~ N(0, σ²)
 *
 * Method: the ARMA(p,q) process on the d-times-differenced,
 * mean/regression-adjusted series is cast in Harvey companion form
 * (m = max(p, q+1) states) with stationary Lyapunov initialization,
 * and the exact Gaussian likelihood is evaluated by the univariate
 * Kalman filter.  Optimization is BFGS2 with central-difference
 * gradients from three deterministic starting points, over
 * transformed parameters: Monahan's partial-autocorrelation transform
 * for the AR and MA polynomials (stationarity and invertibility
 * enforced), log-sigma for the scale.  Standard errors are the
 * observed information matrix (numerical Hessian of the exact
 * likelihood in the transformed space, delta method back to the
 * reported scale).  COMPATIBILITY.md records the conventions:
 * Stata differences first and reports the regression-intercept
 * (mean-form) constant — both matched here — but defaults to
 * OPG/BHHH standard errors, which differ from OIM in finite samples.
 *
 * The conditional-SSR recursion (arima_ssr) is retained only to seed
 * the variance starting value.
 *
 * Remaining limitations:
 *   - No seasonal terms (sarima) yet; staged per the design note.
 */
#define _GNU_SOURCE
#include "interp.h"
#include "cmd.h"
#include "estimates.h"
#include "matrix.h"
#include "stats.h"
#include "tsop.h"
#include <lapacke.h>
#include <gsl/gsl_multimin.h>
#include "kalman.h"
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* Forward declaration of helper from regress.c */
extern void store_coef_macros(Estimates *e, MacroKV **tbl);

#define MAX_AR 8
#define MAX_MA 8
#define MAX_EXOG 64

/* Pack/unpack parameters into a single vector.
 *
 * Layout: [μ, β_1, ..., β_K_ex, φ_1, ..., φ_p, θ_1, ..., θ_q]
 *   K_total = (has_cons?1:0) + K_ex + p + q
 */
typedef struct {
    int has_cons;
    int K_ex;          /* number of exog regressors */
    int p, q;
    long n;            /* number of obs in differenced series */
    const double *y;   /* differenced y, length n */
    const double *X;   /* n × K_ex column-major; NULL if K_ex == 0 */
} ArimaCtx;

static int K_total(const ArimaCtx *c){
    return c->has_cons + c->K_ex + c->p + c->q;
}

/* Compute residuals u_t given parameter vector θ_vec.  Returns SSR. */
static double arima_ssr(const ArimaCtx *c, const double *theta, double *resid_out)
{
    int K_ex = c->K_ex;
    int p = c->p, q = c->q;
    int hc = c->has_cons;
    long n = c->n;
    /* unpack */
    double mu = hc ? theta[0] : 0.0;
    const double *beta = theta + hc;                  /* K_ex values */
    const double *phi  = theta + hc + K_ex;           /* p values */
    const double *thq  = theta + hc + K_ex + p;       /* q values */

    /* Compute the "mean-adjusted" series w_t = y_t - μ - β' x_t. */
    double *w = malloc(n * sizeof(double));
    for(long t = 0; t < n; t++){
        double m = mu;
        for(int k = 0; k < K_ex; k++) m += beta[k] * c->X[(size_t)k*n + t];
        w[t] = c->y[t] - m;
    }
    /* Recursive residuals u_t.
     * u_t = w_t - Σ_i φ_i w_{t-i} - Σ_j θ_j u_{t-j}
     * with w_{<0} = 0 and u_{<0} = 0  (conditional assumption). */
    double *u = resid_out ? resid_out : malloc(n * sizeof(double));
    double ssr = 0;
    for(long t = 0; t < n; t++){
        double ut = w[t];
        for(int i = 1; i <= p; i++){
            if(t - i >= 0) ut -= phi[i-1] * w[t-i];
            /* else w_{<0} = 0, contributes nothing */
        }
        for(int j = 1; j <= q; j++){
            if(t - j >= 0) ut -= thq[j-1] * u[t-j];
        }
        u[t] = ut;
        ssr += ut * ut;
    }
    free(w);
    if(!resid_out) free(u);
    return ssr;
}

/* Difference y d times: y[t] -> Δ^d y[t].  Returns new length. */
static long difference_series(double *y, long n, int d)
{
    for(int k = 0; k < d; k++){
        for(long t = n - 1; t >= 1; t--) y[t] = y[t] - y[t-1];
        /* drop first observation; shift everything left */
        for(long t = 0; t < n - 1; t++) y[t] = y[t+1];
        n--;
    }
    return n;
}

/* Numerical gradient of SSR at theta via forward differences.
 * grad[k] = (SSR(θ + h e_k) - SSR(θ)) / h.
 * h is scaled by |θ_k| if non-trivial. */

/* Approximate Hessian via finite differences of the gradient.
 * For Gauss-Newton, we'd use J'J where J is the residual Jacobian; for
 * simplicity we use the SSR Hessian directly.  v1.0 uses central
 * differences of the gradient. */

/* ---- parse arima(p d q) option ----------------------------------------- */

/* ---- exact ML via the state-space engine (DESIGN_SSPACE.md §8.2) ----
 *
 * Parameterization (Decision 7): AR and MA polynomials through
 * Monahan's partial-autocorrelation transform (stationarity and
 * invertibility enforced during optimization), variance as log-sigma.
 * Unconstrained z maps to partials r = z/sqrt(1+z^2) in (-1,1), then
 * the Durbin-Levinson recursion maps partials to coefficients. */
static void pacf_to_coef(const double *r, int k, double *out)
{
    double work[16];
    for(int i = 0; i < k; i++){
        out[i] = r[i];
        for(int j = 0; j < i; j++) work[j] = out[j] - r[i]*out[i-1-j];
        for(int j = 0; j < i; j++) out[j] = work[j];
    }
}
static void z_to_coef(const double *z, int k, double *out)
{
    double r[16];
    for(int i = 0; i < k; i++) r[i] = z[i]/sqrt(1.0 + z[i]*z[i]);
    pacf_to_coef(r, k, out);
}
/* inverse Durbin-Levinson: coefficients -> partials -> z (for starting
 * values); clips partials into the open interval */
static void coef_to_z(const double *coef, int k, double *z)
{
    double a[16], b[16];
    memcpy(a, coef, (size_t)k*sizeof(double));
    for(int i = k-1; i >= 0; i--){
        double r = a[i];
        if(r >  0.95) r =  0.95;
        if(r < -0.95) r = -0.95;
        z[i] = r/sqrt(1.0 - r*r);
        if(i > 0){
            double den = 1.0 - r*r;
            for(int j = 0; j < i; j++)
                b[j] = (a[j] + r*a[i-1-j])/den;
            memcpy(a, b, (size_t)i*sizeof(double));
        }
    }
}

/* A list of lags with a gap: ar(1 3) is an AR(3) whose second
 * coefficient is 0 (v1.6.108; refused until then).  The orders p and q
 * stay the numbers of coefficients estimated; g_gap_ar holds the lag of
 * each and g_gap_ar_top the highest (0: the lags are 1 to p, the usual
 * case).  With a gap the coefficients are the parameters themselves --
 * the transform through partial autocorrelations cannot hold a
 * coefficient at 0 -- and a point outside the stationary (for ma, the
 * invertible) region is turned away by the likelihood. */
static int g_gap_ar[16], g_gap_ar_top = 0, g_gap_ma[16], g_gap_ma_top = 0;
/* are the roots of 1 - a1 z - ... - ak z^k outside the unit circle?  (the step-down recursion) */
static int coef_stationary(const double *coef, int k, double sign)
{
    double a[16], b[16];
    for(int i = 0; i < k; i++) a[i] = sign*coef[i];
    for(int i = k-1; i >= 0; i--){
        double r = a[i];
        if(!(fabs(r) < 1.0 - 1e-8)) return 0;
        if(i > 0){
            double den = 1.0 - r*r;
            for(int j = 0; j < i; j++) b[j] = (a[j] + r*a[i-1-j])/den;
            memcpy(a, b, (size_t)i*sizeof(double));
        }
    }
    return 1;
}
typedef struct {
    const double *y;      /* differenced series */
    const double *X;      /* exog, col-major n x K_ex */
    long n;
    int K_ex, hc, p, q;
    int P, Q2, s2;        /* seasonal orders and period (0 if none) */
    double *llt;          /* when set: receives each period's log likelihood */
} ExactCtx;

/* expand phi(L)*PHI(L^s) into a plus-convention coefficient array of
 * length p + P*s (same for the MA side with plus signs throughout) */
static void seas_expand_ar(const double *phi, int p, const double *PHI, int P,
                           int s, double *out, int *len)
{
    int L = p + P*s;
    for(int i = 0; i < L; i++) out[i] = 0;
    for(int i = 0; i < p; i++) out[i] += phi[i];
    for(int j = 0; j < P; j++) out[(j+1)*s - 1] += PHI[j];
    for(int i = 0; i < p; i++) for(int j = 0; j < P; j++)
        out[i + (j+1)*s] -= phi[i]*PHI[j];
    *len = L;
}
static void seas_expand_ma(const double *th, int q, const double *TH, int Q,
                           int s, double *out, int *len)
{
    int L = q + Q*s;
    for(int i = 0; i < L; i++) out[i] = 0;
    for(int i = 0; i < q; i++) out[i] += th[i];
    for(int j = 0; j < Q; j++) out[(j+1)*s - 1] += TH[j];
    for(int i = 0; i < q; i++) for(int j = 0; j < Q; j++)
        out[i + (j+1)*s] += th[i]*TH[j];
    *len = L;
}

/* psi layout: [mu (if hc), beta (K_ex), zAR (p), zMA (q), log sigma] */
static double exact_negll(const gsl_vector *x, void *params)
{
    ExactCtx *e = params;
    int p = e->p, q = e->q;
    double psi[40];
    for(size_t i = 0; i < x->size; i++) psi[i] = gsl_vector_get(x, i);
    double mu = e->hc ? psi[0] : 0.0;
    const double *beta = psi + e->hc;
    double phi0[16] = {0}, thq0[16] = {0}, PHI0[16] = {0}, THQ0[16] = {0};
    int off = e->hc + e->K_ex;
    int pf = p, qf = q;                  /* the highest lag on each side */
    if(p && g_gap_ar_top){
        for(int k = 0; k < p; k++) phi0[g_gap_ar[k] - 1] = psi[off + k];
        pf = g_gap_ar_top;
        if(!coef_stationary(phi0, pf, 1.0)) return 1e30;
    } else if(p) z_to_coef(psi + off, p, phi0);
    if(e->P) z_to_coef(psi + off + p, e->P, PHI0);
    if(q && g_gap_ma_top){
        for(int k = 0; k < q; k++) thq0[g_gap_ma[k] - 1] = psi[off + p + e->P + k];
        qf = g_gap_ma_top;
        if(!coef_stationary(thq0, qf, -1.0)) return 1e30;
    } else if(q) z_to_coef(psi + off + p + e->P, q, thq0);
    if(e->Q2) z_to_coef(psi + off + p + e->P + q, e->Q2, THQ0);
    double phi[16] = {0}, thq[16] = {0};
    int pT = pf, qT = qf;
    if(e->s2){
        seas_expand_ar(phi0, p, PHI0, e->P, e->s2, phi, &pT);
        seas_expand_ma(thq0, q, THQ0, e->Q2, e->s2, thq, &qT);
    } else {
        memcpy(phi, phi0, sizeof phi0);
        memcpy(thq, thq0, sizeof thq0);
    }
    p = pT; q = qT;
    int m = (p > q+1) ? p : q+1;
    double s2 = exp(2.0*psi[off + e->p + e->P + e->q + e->Q2]);
    /* Harvey-form ARMA state space */
    double Z[16] = {0}, T[256] = {0}, R[256] = {0}, H[1] = {0};
    double a1[16] = {0}, Pst[256], Pinf[256] = {0}, RQR[256] = {0};
    Z[0] = 1.0;
    for(int j = 0; j < p; j++) T[j] = phi[j];               /* first column */
    for(int j = 0; j < m-1; j++) T[(size_t)(j+1)*m + j] = 1.0;
    /* R: m x 1 disturbance loading [1, th1, ..., th_{m-1}]' */
    R[0] = 1.0;
    for(int j = 0; j < q; j++) R[j+1] = thq[j];
    double Q1[1] = { s2 };
    for(int r2 = 0; r2 < m; r2++) for(int c2 = 0; c2 < m; c2++)
        RQR[(size_t)c2*m + r2] = R[r2]*R[c2]*s2;
    if(ss_lyapunov(T, RQR, m, Pst)) return 1e30;
    for(int i = 0; i < m*m; i++) if(!isfinite(Pst[i])) return 1e30;
    SSModel M = { m, 1, 1, Z, H, T, R, Q1, a1, Pst, Pinf };
    double w_stack[4096];
    double *w = e->n <= 4096 ? w_stack : malloc((size_t)e->n*sizeof(double));
    for(long t = 0; t < e->n; t++){
        double mm = mu;
        for(int k = 0; k < e->K_ex; k++) mm += beta[k]*e->X[(size_t)k*e->n + t];
        w[t] = e->y[t] - mm;
    }
    double ll;
    if(e->llt){
        SSFilterOut fo = {0}; fo.llt = e->llt;
        ll = ss_filter(&M, w, e->n, &fo) ? NAN : fo.loglik;
    } else ll = ss_loglik(&M, w, e->n, NULL, NULL);
    if(w != w_stack) free(w);
    if(!isfinite(ll)) return 1e30;
    return -ll;
}
static void exact_negll_df(const gsl_vector *x, void *params, gsl_vector *g)
{
    double h = 1e-5;
    gsl_vector *xp = gsl_vector_alloc(x->size);
    for(size_t i = 0; i < x->size; i++){
        gsl_vector_memcpy(xp, x);
        gsl_vector_set(xp, i, gsl_vector_get(x,i)+h);
        double fp = exact_negll(xp, params);
        gsl_vector_set(xp, i, gsl_vector_get(x,i)-h);
        double fm = exact_negll(xp, params);
        gsl_vector_set(g, i, (fp-fm)/(2*h));
    }
    gsl_vector_free(xp);
}
static void exact_negll_fdf(const gsl_vector *x, void *params, double *f, gsl_vector *g)
{
    *f = exact_negll(x, params); exact_negll_df(x, params, g);
}

/* untransformed coefficient vector [mu, beta, phi, thq] from psi */
static void psi_to_theta(const ExactCtx *e, const double *psi, double *theta)
{
    int idx = 0, off = e->hc + e->K_ex;
    if(e->hc) theta[idx++] = psi[0];
    for(int k = 0; k < e->K_ex; k++) theta[idx++] = psi[e->hc + k];
    double tmp[16];
    if(e->p && g_gap_ar_top){ for(int k = 0; k < e->p; k++) theta[idx++] = psi[off + k]; }
    else if(e->p){ z_to_coef(psi + off, e->p, tmp);
              for(int k = 0; k < e->p; k++) theta[idx++] = tmp[k]; }
    if(e->P){ z_to_coef(psi + off + e->p, e->P, tmp);
              for(int k = 0; k < e->P; k++) theta[idx++] = tmp[k]; }
    if(e->q && g_gap_ma_top){ for(int k = 0; k < e->q; k++) theta[idx++] = psi[off + e->p + e->P + k]; }
    else if(e->q){ z_to_coef(psi + off + e->p + e->P, e->q, tmp);
              for(int k = 0; k < e->q; k++) theta[idx++] = tmp[k]; }
    if(e->Q2){ z_to_coef(psi + off + e->p + e->P + e->q, e->Q2, tmp);
               for(int k = 0; k < e->Q2; k++) theta[idx++] = tmp[k]; }
}

/* The model of the last arima, kept for predict. */
static struct {
    int valid; long serial;
    int hc, K_ex, p, P, q, Q2, s2, d, D2;
    int gap_ar[16], gap_ar_top, gap_ma[16], gap_ma_top;   /* the lags, when a list has a gap */
    char dep[64]; char exn[MAX_EXOG][64];
    double theta[MAX_EXOG + 40];
} g_ar;

/* predict newvar [, xb | y | residuals | yresiduals] after arima.
 *
 * xb: the one-step-ahead prediction of the (differenced) series, from
 * the Kalman filter over the rows of the data in time order, started at
 * the stationary distribution.  A row with no value is passed over, so
 * the rows after the last observation hold the forecasts and the rows
 * before the first hold the mean.  y: the same for the level, with one
 * regular difference undone.  residuals, yresiduals: the value less its
 * prediction. */
int arima_predict(Cmd *c, Estimates *e);
int arima_predict(Cmd *c, Estimates *e)
{
    if(!g_ar.valid || g_ar.serial != e->serial){
        fprintf(stderr, "predict: the arima these estimates came from is no longer at hand (run arima again)\n");
        return 301;
    }
    char newvar[33] = ""; sscanf(c->varlist, "%32s", newvar);
    if(!newvar[0]){ fprintf(stderr, "predict: new variable name required\n"); return 198; }
    if(var_find(c->f, newvar) >= 0){ fprintf(stderr, "predict: %s already exists\n", newvar); return 110; }
    int want = 0, nwant = 0;                 /* 0 xb, 1 y, 2 residuals, 3 yresiduals */
    if(opt_present(c->options, "xb")){ want = 0; nwant++; }
    if(opt_present(c->options, "y")){ want = 1; nwant++; }
    if(opt_present(c->options, "yresiduals") || opt_present(c->options, "yr")){ want = 3; nwant++; }
    { static const char full[] = "residuals";
      for(size_t L = 1; L <= sizeof full - 1; L++){
          char ab[12]; snprintf(ab, sizeof ab, "%.*s", (int)L, full);
          if(opt_present(c->options, ab)){ want = 2; nwant++; break; }
      } }
    if(nwant > 1){ fprintf(stderr, "predict: at most one of xb, y, residuals, yresiduals\n"); return 198; }
    { static const char *const no[] = { "mse", "dynamic", "t0", "structural", "stdp", NULL };
      for(int k = 0; no[k]; k++){
          char tb[64];
          if(opt_present(c->options, no[k]) || opt_value(c->options, no[k], tb, sizeof tb)){
              fprintf(stderr, "predict: %s is not available after arima (tea has xb, y, residuals, yresiduals)\n", no[k]);
              return 198;
          }
      } }
    if(g_ar.D2 > 0){
        fprintf(stderr, "predict: not available after an arima with a seasonal difference\n"); return 198; }
    if((want == 1 || want == 3) && g_ar.d > 1){
        fprintf(stderr, "predict: y and yresiduals are available for arima(p 0 q) and arima(p 1 q); use xb for the differenced series\n"); return 198; }
    Frame *f = c->f;
    int yi = var_find(f, g_ar.dep);
    if(yi < 0 || f->vars[yi].type != VT_NUM){ fprintf(stderr, "predict: %s not in the data\n", g_ar.dep); return 111; }
    int xi[MAX_EXOG];
    for(int k = 0; k < g_ar.K_ex; k++){
        xi[k] = var_find(f, g_ar.exn[k]);
        if(xi[k] < 0){ fprintf(stderr, "predict: %s not in the data\n", g_ar.exn[k]); return 111; }
    }
    size_t N = f->nobs;
    const double *th = g_ar.theta;
    double mu = g_ar.hc ? th[0] : 0.0;
    const double *beta = th + g_ar.hc;
    int off = g_ar.hc + g_ar.K_ex;
    double phi[16] = {0}, thq[16] = {0};
    int pT = g_ar.p, qT = g_ar.q;
    if(g_ar.s2){
        seas_expand_ar(th + off, g_ar.p, th + off + g_ar.p, g_ar.P, g_ar.s2, phi, &pT);
        seas_expand_ma(th + off + g_ar.p + g_ar.P, g_ar.q, th + off + g_ar.p + g_ar.P + g_ar.q, g_ar.Q2, g_ar.s2, thq, &qT);
    } else {
        if(g_ar.gap_ar_top){ for(int k = 0; k < g_ar.p; k++) phi[g_ar.gap_ar[k] - 1] = th[off + k]; pT = g_ar.gap_ar_top; }
        else memcpy(phi, th + off, (size_t)g_ar.p * sizeof(double));
        if(g_ar.gap_ma_top){ for(int k = 0; k < g_ar.q; k++) thq[g_ar.gap_ma[k] - 1] = th[off + g_ar.p + g_ar.P + k]; qT = g_ar.gap_ma_top; }
        else memcpy(thq, th + off + g_ar.p + g_ar.P, (size_t)g_ar.q * sizeof(double));
    }
    int m = (pT > qT + 1) ? pT : qT + 1;
    double s2 = e->sigma2;
    double T[256] = {0}, RQR[256] = {0}, P[256], R[16] = {0}, a[16] = {0};
    for(int j = 0; j < pT; j++) T[j] = phi[j];                   /* column-major, as in exact_negll */
    for(int j = 0; j < m - 1; j++) T[(size_t)(j + 1)*m + j] = 1.0;
    R[0] = 1.0; for(int j = 0; j < qT; j++) R[j + 1] = thq[j];
    for(int r2 = 0; r2 < m; r2++) for(int c2 = 0; c2 < m; c2++) RQR[(size_t)c2*m + r2] = R[r2]*R[c2]*s2;
    if(ss_lyapunov(T, RQR, m, P)){ fprintf(stderr, "predict: the fitted arima is not stationary\n"); return 498; }
    /* the differenced series, and the part the regressors explain */
    double *ys = malloc((N ? N : 1) * sizeof *ys), *out = malloc((N ? N : 1) * sizeof *out);
    const double *Y = f->vars[yi].num;
    for(size_t t = 0; t < N; t++){
        double v = SV_MISS;
        if(g_ar.d == 0) v = Y[t];
        else if(g_ar.d == 1){ if(t >= 1 && !sv_is_miss(Y[t]) && !sv_is_miss(Y[t-1])) v = Y[t] - Y[t-1]; }
        else { if(t >= 2 && !sv_is_miss(Y[t]) && !sv_is_miss(Y[t-1]) && !sv_is_miss(Y[t-2])) v = Y[t] - 2*Y[t-1] + Y[t-2]; }
        ys[t] = v;
    }
    double ylev_prev = SV_MISS;                  /* y and yresiduals with d = 1: the level the prediction stands on */
    const double *tvv = f->ts_time >= 0 ? f->vars[f->ts_time].num : NULL;
    for(size_t t = 0; t < N; t++){
        /* a row with no time is in no period: nothing is predicted for it */
        if(tvv && sv_is_miss(tvv[t])){ out[t] = SV_MISS; continue; }
        double mm = mu; int xmiss = 0;
        for(int k = 0; k < g_ar.K_ex; k++){
            double xv = f->vars[xi[k]].num[t];
            if(sv_is_miss(xv)){ xmiss = 1; break; }
            mm += beta[k]*xv;
        }
        double pred = xmiss ? SV_MISS : mm + a[0];
        int have = !xmiss && !sv_is_miss(ys[t]);
        double res = SV_MISS;
        if(want == 0) res = pred;
        else if(want == 2) res = have ? ys[t] - pred : SV_MISS;
        else {
            double ypred = pred;
            if(g_ar.d == 1){
                double base = (t >= 1 && !sv_is_miss(Y[t-1])) ? Y[t-1] : ylev_prev;
                ypred = (sv_is_miss(pred) || sv_is_miss(base)) ? SV_MISS : pred + base;
                ylev_prev = !sv_is_miss(Y[t]) ? Y[t] : ypred;
            }
            res = want == 1 ? ypred : ((sv_is_miss(Y[t]) || sv_is_miss(ypred)) ? SV_MISS : Y[t] - ypred);
        }
        out[t] = res;
        /* the value of this row, when it has one, corrects the state */
        if(have){
            double F = P[0];
            if(F > 0){
                double v = (ys[t] - mm) - a[0], K[16];
                for(int j = 0; j < m; j++) K[j] = P[(size_t)0*m + j] / F;     /* P[row j, col 0] */
                for(int j = 0; j < m; j++) a[j] += K[j]*v;
                for(int r2 = 0; r2 < m; r2++) for(int c2 = 0; c2 < m; c2++) P[(size_t)c2*m + r2] -= K[r2]*K[c2]*F;
            }
        }
        /* and the state moves on a period: a = T a, P = T P T' + RQR */
        { double a2[16], TP[256], P2[256];
          for(int r2 = 0; r2 < m; r2++){ double sv = 0; for(int k = 0; k < m; k++) sv += T[(size_t)k*m + r2]*a[k]; a2[r2] = sv; }
          for(int r2 = 0; r2 < m; r2++) for(int c2 = 0; c2 < m; c2++){
              double sv = 0; for(int k = 0; k < m; k++) sv += T[(size_t)k*m + r2]*P[(size_t)c2*m + k]; TP[(size_t)c2*m + r2] = sv; }
          for(int r2 = 0; r2 < m; r2++) for(int c2 = 0; c2 < m; c2++){
              double sv = 0; for(int k = 0; k < m; k++) sv += TP[(size_t)k*m + r2]*T[(size_t)k*m + c2]; P2[(size_t)c2*m + r2] = sv + RQR[(size_t)c2*m + r2]; }
          memcpy(a, a2, sizeof a2); memcpy(P, P2, (size_t)m*m*sizeof(double)); }
    }
    Variable *nv = var_add(f, newvar, VT_NUM);
    size_t nmiss = 0;
    for(size_t t = 0; t < N; t++){ nv->num[t] = out[t]; if(sv_is_miss(out[t])) nmiss++; }
    snprintf(nv->vlabel, sizeof nv->vlabel, "%s", want == 0 ? "xb prediction, one-step" : want == 1 ? "y prediction, one-step"
                                                 : want == 2 ? "residual, one-step" : "y residual, one-step");
    if(!c->quiet && nmiss) printf("(%zu missing value%s generated)\n", nmiss, nmiss == 1 ? "" : "s");
    free(ys); free(out);
    return 0;
}

static int parse_pdq(const char *spec, int *p, int *d, int *q)
{
    *p = *d = *q = 0;
    /* Accept "p d q" or "p, d, q" formats. */
    char buf[64]; snprintf(buf, sizeof buf, "%s", spec);
    char *sp = NULL;
    int n = 0;
    int vals[3] = {0, 0, 0};
    for(char *t = strtok_r(buf, " ,", &sp); t && n < 3; t = strtok_r(NULL, " ,", &sp)){
        vals[n++] = atoi(t);
    }
    if(n < 3) return -1;
    *p = vals[0]; *d = vals[1]; *q = vals[2];
    if(*p < 0 || *p > MAX_AR) return -1;
    if(*d < 0 || *d > 5) return -1;
    if(*q < 0 || *q > MAX_MA) return -1;
    return 0;
}

/* ---- main entry -------------------------------------------------------- */

int do_arima(Cmd *c)
{
    if(!c->varlist[0]){
        fprintf(stderr,"arima: depvar required\n");
        return 198;
    }
    /* Parse arima(p d q), or ar(numlist) and ma(numlist) */
    char pdq[64] = "";
    int p = 0, d = 0, q = 0;
    g_gap_ar_top = 0; g_gap_ma_top = 0;
    if(!opt_value(c->options, "arima", pdq, sizeof pdq)){
        /* ar(1/2) ma(1): the lags 1 to p and 1 to q, as arima(p 0 q)
         * (v1.6.105).  A list with a gap, ar(1 4), is another model, which
         * tea does not have, and is refused. */
        char al[64] = "", ml[64] = "";
        int has_ar = opt_value(c->options, "ar", al, sizeof al) && al[0];
        int has_ma = opt_value(c->options, "ma", ml, sizeof ml) && ml[0];
        if(!has_ar && !has_ma){
            fprintf(stderr,"arima: arima(p d q), or ar(1/p) and ma(1/q), is required\n");
            return 198;
        }
        for(int which = 0; which < 2; which++){
            const char *lst = which ? ml : al;
            if(!lst[0]) continue;
            int seen[16] = {0}, top = 0, bad = 0;
            char lb[64]; snprintf(lb, sizeof lb, "%s", lst);
            char *sp3 = NULL;
            for(char *t = strtok_r(lb, " ,", &sp3); t && !bad; t = strtok_r(NULL, " ,", &sp3)){
                char *sl = strchr(t, '/');
                int a = atoi(t), b = sl ? atoi(sl + 1) : a;
                if(a < 1 || b < a || b > 15){ bad = 1; break; }
                for(int k = a; k <= b; k++){ seen[k] = 1; if(k > top) top = k; }
            }
            if(bad || !top){
                fprintf(stderr, "arima: %s(%s) is a list of lags from 1 to 15, e.g. %s(1/2) or %s(1 4)\n",
                    which ? "ma" : "ar", lst, which ? "ma" : "ar", which ? "ma" : "ar");
                return 198;
            }
            int gap = 0, cnt = 0;
            for(int k = 1; k <= top; k++){ if(seen[k]) cnt++; else gap = 1; }
            if(gap){
                /* the lags of the list, in order; the order is the number of them */
                int *gl = which ? g_gap_ma : g_gap_ar, w2 = 0;
                for(int k = 1; k <= top; k++) if(seen[k]) gl[w2++] = k;
                if(which){ g_gap_ma_top = top; q = cnt; } else { g_gap_ar_top = top; p = cnt; }
            } else { if(which) q = top; else p = top; }
        }
    } else if(parse_pdq(pdq, &p, &d, &q) < 0){
        fprintf(stderr,"arima: arima() must contain three nonnegative integers, e.g. arima(1 1 1)\n");
        return 198;
    }
    if(p == 0 && q == 0 && d == 0){
        fprintf(stderr,"arima: arima(0 0 0) is just a constant — use regress\n");
        return 198;
    }
    int P = 0, D2 = 0, Q2 = 0, s2 = 0;
    char sar[64] = "";
    if(opt_value(c->options, "sarima", sar, sizeof sar) && sar[0]){
        if(g_gap_ar_top || g_gap_ma_top){
            fprintf(stderr, "arima: a list of lags with a gap together with sarima() is not available\n");
            return 198;
        }
        char sb[64]; snprintf(sb, sizeof sb, "%s", sar);
        char *sp2 = NULL; int nn2 = 0; int vals[4] = {0,0,0,0};
        for(char *t = strtok_r(sb, " ,", &sp2); t && nn2 < 4; t = strtok_r(NULL, " ,", &sp2))
            vals[nn2++] = atoi(t);
        if(nn2 < 4 || vals[3] < 2){
            fprintf(stderr,"arima: sarima(P D Q s) needs four integers with s >= 2\n");
            return 198;
        }
        P = vals[0]; D2 = vals[1]; Q2 = vals[2]; s2 = vals[3];
        if(p + P*s2 > 15 || q + Q2*s2 > 15 || D2 < 0 || D2 > 2){
            fprintf(stderr,"arima: seasonal model too large (p+P*s and q+Q*s must be <= 15)\n");
            return 198;
        }
    }
    bool noconst = opt_present(c->options, "noconstant") || opt_present(c->options, "nocons");
    /* Stata's convergence options.  tea has nothing to tighten: after
     * BFGS it takes Newton steps until the gradient is at rounding
     * level (v1.6.66), which is tighter than any tolerance one would
     * write here.  They are read so that a do-file that gives them
     * runs; an iterate() too low to converge is refused, since tea
     * would not stop there. */
    { char tb[32];
      (void)opt_value(c->options, "tolerance", tb, sizeof tb);
      (void)opt_value(c->options, "ltolerance", tb, sizeof tb);
      (void)opt_value(c->options, "nrtolerance", tb, sizeof tb);
      if(opt_value(c->options, "iterate", tb, sizeof tb) && atoi(tb) < 100){
          fprintf(stderr, "arima: iterate(%s): tea runs to convergence and takes no cap below 100\n", tb);
          return 198;
      }
    }
    /* vce(opg), the default, or vce(oim) */
    bool vce_opg = true;
    { char vce[32] = "";
      if(opt_value(c->options, "vce", vce, sizeof vce)){
          if(!strcmp(vce, "oim")) vce_opg = false;
          else if(strcmp(vce, "opg")){
              fprintf(stderr, "arima: vce(%s) is not available; use vce(opg) or vce(oim)\n", vce);
              return 198;
          }
      } }
    bool has_cons = !noconst;

    /* Require xtset or tsset so we have a time variable for ordering */
    if(c->f->ts_time < 0){
        fprintf(stderr,"arima: must tsset (or xtset) first\n");
        return 459;
    }
    if(c->f->ts_panel >= 0){
        fprintf(stderr,"arima: panel ARIMA not supported in v1.0; use single time series\n");
        return 198;
    }

    /* Parse depvar and optional exog. */
    char vbuf[1024]; snprintf(vbuf, sizeof vbuf, "%s", c->varlist);
    char *sp = NULL;
    char *dep_tok = strtok_r(vbuf, " ", &sp);
    char *exog_spec = strtok_r(NULL, "", &sp);
    if(!dep_tok || !dep_tok[0]){
        fprintf(stderr,"arima: depvar required\n");
        return 198;
    }
    int yi = var_find(c->f, dep_tok);
    if(yi < 0){
        fprintf(stderr,"arima: depvar %s not found\n", dep_tok);
        return 111;
    }
    /* Resolve exog vars */
    int K_ex = 0;
    int *exi = NULL;
    int n_temps = 0;
    if(exog_spec){
        while(*exog_spec == ' ') exog_spec++;
        if(*exog_spec){
            const char *vlerr = NULL;
            K_ex = tsop_expand_varlist(c->f, exog_spec, &exi, &n_temps, &vlerr);
            if(K_ex < 0){
                fprintf(stderr,"arima: bad exog: %s\n", vlerr?vlerr:"resolution failed");
                tsop_drop_temps(c->f, n_temps); return 198;
            }
            if(K_ex > MAX_EXOG){
                fprintf(stderr,"arima: too many exog vars (max %d)\n", MAX_EXOG);
                free(exi); tsop_drop_temps(c->f, n_temps); return 198;
            }
        }
    }

    /* Extract y and X.  Listwise deletion: any row with missing depvar
     * or any missing exog drops out.  Order is the frame's current
     * order — tsset has already sorted by time. */
    size_t Nfull = c->f->nobs;
    char *used = calloc(Nfull, 1);
    long n = 0;
    for(size_t i = 0; i < Nfull; i++){
        double yv = c->f->vars[yi].num[i];
        if(sv_is_miss(yv)) continue;
        bool any_miss = false;
        for(int k = 0; k < K_ex; k++){
            double xv = c->f->vars[exi[k]].num[i];
            if(sv_is_miss(xv)){ any_miss = true; break; }
        }
        if(any_miss) continue;
        used[i] = 1; n++;
    }
    if(n < 1){
        fprintf(stderr,"arima: no observations\n");
        free(used); free(exi); tsop_drop_temps(c->f, n_temps); return 2000;
    }
    /* The rows that are used are taken as one period after another.  With
     * a row missing between them they are not, and the model fitted would
     * be of another series: refused (v1.6.105; until then such a sample
     * was closed up and fitted without a word).  Missing values before
     * the first and after the last observation are no hole. */
    { long first = -1, last = -1;
      for(size_t i = 0; i < Nfull; i++) if(used[i]){ if(first < 0) first = (long)i; last = (long)i; }
      const double *tv = c->f->vars[c->f->ts_time].num;
      int step = c->f->ts_delta > 0 ? c->f->ts_delta : 1;
      for(long i = first; i <= last; i++){
          int hole = !used[i] || (i > first && tv[i] - tv[i-1] != (double)step);
          if(hole){
              fprintf(stderr, "arima: the sample has a gap (a missing value, or a period that is not in the data, between the first\n"
                              "       and the last observation); tea's arima fits a series without gaps\n");
              free(used); free(exi); tsop_drop_temps(c->f, n_temps); return 198;
          }
      } }
    double *y = malloc(n * sizeof(double));
    double *X = K_ex ? malloc((size_t)n * K_ex * sizeof(double)) : NULL;
    long row = 0;
    for(size_t i = 0; i < Nfull; i++){
        if(!used[i]) continue;
        y[row] = c->f->vars[yi].num[i];
        for(int k = 0; k < K_ex; k++)
            X[(size_t)k * n + row] = c->f->vars[exi[k]].num[i];
        row++;
    }

    /* Difference y d times.  Also difference exog if d > 0 (we model
     * the differenced series; exog should be differenced consistently).
     * For simplicity, in v1.0 we difference y but assume exog enters
     * the differenced model directly.  Users who want exog differenced
     * should pre-difference using gen. */
    long n_d = difference_series(y, n, d);
    /* Seasonal differencing (sarima): D applications of (1 - L^s). */
    for(int k2 = 0; k2 < D2; k2++){
        for(long t = n_d - 1; t >= s2; t--) y[t] = y[t] - y[t - s2];
        for(long t = 0; t < n_d - s2; t++) y[t] = y[t + s2];
        n_d -= s2;
    }
    /* For exog: just drop the first d (+ D*s) observations to align. */
    if(K_ex && (d > 0 || D2 > 0)){
        long drop = (n - (d > 0 ? 0 : 0)) - n_d;   /* total dropped */
        for(int k = 0; k < K_ex; k++){
            for(long t = 0; t < n - drop; t++)
                X[(size_t)k * n + t] = X[(size_t)k * n + t + drop];
        }
    }
    /* Effective sample for the estimator: n_d. */
    if(n_d < p + q + K_ex + has_cons + 1){
        fprintf(stderr,"arima: not enough observations (%ld) after differencing for the model\n", n_d);
        free(y); free(X); free(used); free(exi);
        tsop_drop_temps(c->f, n_temps); return 2000;
    }
    /* Realloc X to actual size if needed (we use leading n_d rows). */
    double *X_use = NULL;
    if(K_ex){
        X_use = malloc((size_t)n_d * K_ex * sizeof(double));
        for(int k = 0; k < K_ex; k++)
            for(long t = 0; t < n_d; t++)
                X_use[(size_t)k * n_d + t] = X[(size_t)k * n + t];
        free(X);
    }

    /* Set up the context. */
    ArimaCtx ctx = {0};
    ctx.has_cons = has_cons ? 1 : 0;
    ctx.K_ex = K_ex;
    ctx.p = p; ctx.q = q;
    ctx.n = n_d;
    ctx.y = y;
    ctx.X = X_use;
    int K = K_total(&ctx) + P + Q2;

    /* Starting values.
     *
     * (a) μ_0 = ȳ if has_cons, else 0
     * (b) β_0 = OLS of (y - μ_0) on X
     * (c) φ_0 = OLS coefficients from regressing y* on its lags
     *           where y* = y - μ_0 - β_0' X
     * (d) θ_0 = 0
     */
    double *theta = calloc(K, sizeof(double));
    double ybar = 0;
    if(has_cons){
        for(long t = 0; t < n_d; t++) ybar += y[t];
        ybar /= n_d;
        theta[0] = ybar;
    }
    /* Quick AR(p) starting values via OLS on lags (after mean-subtraction).
     * We skip MA cross-effects for the starting fit. */
    if(p > 0){
        long n_ols = n_d - p;
        if(n_ols > p){
            double *A = malloc((size_t)n_ols * p * sizeof(double));
            double *b = malloc(n_ols * sizeof(double));
            for(long t = 0; t < n_ols; t++){
                b[t] = y[t + p] - ybar;
                for(int k = 0; k < p; k++)
                    A[(size_t)k * n_ols + t] = y[t + p - k - 1] - ybar;
            }
            int info = LAPACKE_dgels(LAPACK_COL_MAJOR, 'N', n_ols, p, 1, A, n_ols, b, n_ols);
            if(info == 0){
                for(int k = 0; k < p; k++) theta[has_cons + K_ex + k] = b[k];
            }
            free(A); free(b);
        }
    }
    /* θ_0 stays zero. */

    /* Exact ML via the state-space engine (BFGS2 on transformed
     * parameters, central-difference gradients, deterministic
     * multistart — the ucm pattern; DESIGN_SSPACE.md Decisions 6/7). */
    ExactCtx ectx = { y, ctx.X, n_d, K_ex, has_cons, p, q, P, Q2, s2, NULL };
    int Kp = K + 1;                       /* + log sigma */
    double psi0[40] = {0};
    {
        int idx = 0;
        if(has_cons) psi0[idx++] = theta[0];
        for(int k = 0; k < K_ex; k++) psi0[idx++] = theta[has_cons + k];
        if(p && g_gap_ar_top){
            for(int k = 0; k < p; k++) psi0[idx++] = 0.0;      /* the coefficients themselves: from 0 */
        } else if(p){
            double zar[16];
            coef_to_z(theta + has_cons + K_ex, p, zar);
            for(int k = 0; k < p; k++) psi0[idx++] = zar[k];
        }
        for(int k = 0; k < P; k++) psi0[idx++] = 0.0;
        for(int k = 0; k < q; k++) psi0[idx++] = 0.0;
        for(int k = 0; k < Q2; k++) psi0[idx++] = 0.0;
        /* sigma start: conditional SSR without seasonal terms, else the
         * sample variance of the (fully differenced) series */
        if(s2 == 0){
            double ssr0 = arima_ssr(&ctx, theta, NULL);
            psi0[idx] = 0.5*log((isfinite(ssr0) && ssr0 > 0 ? ssr0 : 1.0)/n_d);
        } else {
            double sy = 0, syy = 0;
            for(long t2 = 0; t2 < n_d; t2++){ sy += y[t2]; syy += y[t2]*y[t2]; }
            double vv = (syy - sy*sy/n_d)/(n_d > 1 ? n_d - 1 : 1);
            psi0[idx] = 0.5*log(vv > 0 ? vv : 1.0);
        }
    }
    double psi[40]; double ll = -1e300; int iter = 0;
    {
        double starts[3][40];
        int nstarts = (p + q) > 0 ? 3 : 1;
        memcpy(starts[0], psi0, sizeof psi0);
        memcpy(starts[1], psi0, sizeof psi0);
        memcpy(starts[2], psi0, sizeof psi0);
        for(int k = 0; k < p + P + q + Q2; k++){
            starts[1][has_cons + K_ex + k] =  0.75;   /* partials ~ +0.6 */
            starts[2][has_cons + K_ex + k] = -0.75;
        }
        gsl_multimin_function_fdf F =
            { exact_negll, exact_negll_df, exact_negll_fdf, (size_t)Kp, &ectx };
        for(int s0 = 0; s0 < nstarts; s0++){
            gsl_multimin_fdfminimizer *s =
                gsl_multimin_fdfminimizer_alloc(
                    gsl_multimin_fdfminimizer_vector_bfgs2, Kp);
            gsl_vector *x0 = gsl_vector_alloc(Kp);
            for(int i = 0; i < Kp; i++) gsl_vector_set(x0, i, starts[s0][i]);
            gsl_multimin_fdfminimizer_set(s, &F, x0, 0.1, 1e-4);
            int status = GSL_CONTINUE, it = 0;
            double f_prev = 1e300;
            while(status == GSL_CONTINUE && it < 300){
                it++;
                status = gsl_multimin_fdfminimizer_iterate(s);
                if(status) break;
                if(fabs(f_prev - s->f) < 1e-10*(1.0 + fabs(s->f))) break;
                f_prev = s->f;
                status = gsl_multimin_test_gradient(s->gradient, 1e-7);
            }
            iter += it;
            if(-s->f > ll){
                ll = -s->f;
                for(int i = 0; i < Kp; i++) psi[i] = gsl_vector_get(s->x, i);
            }
            gsl_multimin_fdfminimizer_free(s);
            gsl_vector_free(x0);
        }
    }
    /* Polish.  BFGS stops when the likelihood stops changing, and the
     * likelihood is flat at its maximum: the coefficients are then right
     * to four or five digits only.  A few Newton steps from there, with
     * the gradient and Hessian by central differences, bring them to nine
     * or ten.  A step is kept only if it does not lower the likelihood.
     * (Added in v1.6.66; ARIMA(0,1,1) on the log airline series had
     * theta = 0.272123 where the maximum is at 0.272150.) */
    if(ll > -1e299){
        for(int pass = 0; pass < 8; pass++){
            double g[40], H[1600], dn[40];
            gsl_vector_view pv = gsl_vector_view_array(psi, Kp);
            gsl_vector_view gv = gsl_vector_view_array(g, Kp);
            exact_negll_df(&pv.vector, &ectx, &gv.vector);
            double h = 1e-4;
            for(int i = 0; i < Kp; i++) for(int j = 0; j <= i; j++){
                double tpp[40], tpm[40], tmp2[40], tmm[40];
                memcpy(tpp, psi, sizeof psi); memcpy(tpm, psi, sizeof psi);
                memcpy(tmp2, psi, sizeof psi); memcpy(tmm, psi, sizeof psi);
                tpp[i] += h; tpp[j] += h;  tpm[i] += h; tpm[j] -= h;
                tmp2[i] -= h; tmp2[j] += h; tmm[i] -= h; tmm[j] -= h;
                gsl_vector_view v2;
                double fpp, fpm, fmp, fmm;
                v2 = gsl_vector_view_array(tpp, Kp);  fpp = exact_negll(&v2.vector, &ectx);
                v2 = gsl_vector_view_array(tpm, Kp);  fpm = exact_negll(&v2.vector, &ectx);
                v2 = gsl_vector_view_array(tmp2, Kp); fmp = exact_negll(&v2.vector, &ectx);
                v2 = gsl_vector_view_array(tmm, Kp);  fmm = exact_negll(&v2.vector, &ectx);
                H[(size_t)i*Kp + j] = H[(size_t)j*Kp + i] = (fpp - fpm - fmp + fmm)/(4*h*h);
            }
            int finite = 1;
            for(int i = 0; i < Kp; i++){ dn[i] = g[i]; if(!isfinite(g[i])) finite = 0; }
            for(int i = 0; i < Kp*Kp && finite; i++) if(!isfinite(H[i])) finite = 0;
            if(!finite) break;
            if(LAPACKE_dposv(LAPACK_COL_MAJOR, 'U', Kp, 1, H, Kp, dn, Kp) != 0) break;   /* not at a maximum */
            double f0 = -ll, step = 1.0; int moved = 0;
            for(int halve = 0; halve < 6 && !moved; halve++, step *= 0.5){
                double trial[40]; memcpy(trial, psi, sizeof psi);
                for(int i = 0; i < Kp; i++) trial[i] -= step * dn[i];
                gsl_vector_view tv = gsl_vector_view_array(trial, Kp);
                double f1 = exact_negll(&tv.vector, &ectx);
                if(isfinite(f1) && f1 <= f0 + 1e-12*(1.0 + fabs(f0))){
                    memcpy(psi, trial, sizeof psi);
                    if(f1 < f0) ll = -f1;
                    moved = 1;
                }
            }
            iter++;
            if(!moved) break;
            double big = 0;
            for(int i = 0; i < Kp; i++){
                double r = fabs(step * 2.0 * dn[i]) / (1.0 + fabs(psi[i]));   /* step was halved once past the one taken */
                if(r > big) big = r;
            }
            if(big < 1e-9) break;
        }
    }
    psi_to_theta(&ectx, psi, theta);
    double sigma2 = exp(2.0*psi[K]);
    double rmse = sqrt(sigma2);
    double loglik = ll;

    /* OIM standard errors: numerical Hessian of -ll in psi-space
     * (always inside the stationary region), inverted, then mapped to
     * the reported [mu, beta, phi, thq] scale by the delta method with
     * a finite-difference Jacobian.  (COMPATIBILITY.md: Stata's arima
     * default is OPG/BHHH, so SEs differ slightly in finite samples;
     * point estimates and the log likelihood are the comparable
     * quantities.) */
    double *V = malloc((size_t)K * K * sizeof(double));
    /* e(b) and e(V) as Stata has them: sigma is the last column (v1.6.109;
     * Stata's e(b) of ar(1 3) with a constant has 4 columns, run 32).
     * Vx is V with a row and a column for sigma: from the variance of
     * log sigma, sigma^2 var(log sigma), and its covariances likewise. */
    double *Vx = calloc((size_t)(K + 1) * (K + 1), sizeof(double));
    int have_Vx = 0;
    {
        double Hp[1600];
        double h = 1e-4;
        if(vce_opg){
            /* Outer product of gradients: the information matrix is
             * estimated by S'S, S holding each period's score (the
             * derivative of that period's log likelihood, by central
             * differences).  This is the default; vce(oim) asks for the
             * observed information instead.  The two agree in large
             * samples and can differ by a fifth or more in small ones. */
            double hs = 1e-5;
            double *S = malloc((size_t)n_d * Kp * sizeof(double));
            double *lp = malloc((size_t)n_d * sizeof(double));
            double *lm = malloc((size_t)n_d * sizeof(double));
            for(int i = 0; i < Kp; i++){
                double tp[40], tm[40];
                memcpy(tp, psi, sizeof psi); memcpy(tm, psi, sizeof psi);
                tp[i] += hs; tm[i] -= hs;
                gsl_vector_view v2;
                ectx.llt = lp; v2 = gsl_vector_view_array(tp, Kp); (void)exact_negll(&v2.vector, &ectx);
                ectx.llt = lm; v2 = gsl_vector_view_array(tm, Kp); (void)exact_negll(&v2.vector, &ectx);
                for(long t2 = 0; t2 < n_d; t2++) S[(size_t)i*n_d + t2] = (lp[t2] - lm[t2])/(2*hs);
            }
            ectx.llt = NULL;
            for(int i = 0; i < Kp; i++) for(int j = 0; j <= i; j++){
                double acc = 0;
                for(long t2 = 0; t2 < n_d; t2++) acc += S[(size_t)i*n_d + t2]*S[(size_t)j*n_d + t2];
                Hp[(size_t)i*Kp + j] = Hp[(size_t)j*Kp + i] = acc;
            }
            free(S); free(lp); free(lm);
        } else
        for(int i = 0; i < Kp; i++) for(int j = 0; j <= i; j++){
            double tpp[40], tpm[40], tmp2[40], tmm[40];
            memcpy(tpp, psi, sizeof psi); memcpy(tpm, psi, sizeof psi);
            memcpy(tmp2, psi, sizeof psi); memcpy(tmm, psi, sizeof psi);
            tpp[i] += h; tpp[j] += h;  tpm[i] += h; tpm[j] -= h;
            tmp2[i] -= h; tmp2[j] += h; tmm[i] -= h; tmm[j] -= h;
            gsl_vector_view vv2;
            double fpp, fpm, fmp, fmm;
            vv2 = gsl_vector_view_array(tpp, Kp); fpp = exact_negll(&vv2.vector, &ectx);
            vv2 = gsl_vector_view_array(tpm, Kp); fpm = exact_negll(&vv2.vector, &ectx);
            vv2 = gsl_vector_view_array(tmp2, Kp); fmp = exact_negll(&vv2.vector, &ectx);
            vv2 = gsl_vector_view_array(tmm, Kp); fmm = exact_negll(&vv2.vector, &ectx);
            double hij = (fpp - fpm - fmp + fmm)/(4*h*h);
            Hp[(size_t)i*Kp + j] = Hp[(size_t)j*Kp + i] = hij;
        }
        int okH = (LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', Kp, Hp, Kp) == 0)
               && (LAPACKE_dpotri(LAPACK_COL_MAJOR, 'U', Kp, Hp, Kp) == 0);
        if(!okH){
            fprintf(stderr, "arima: information matrix not positive definite — SEs unavailable\n");
            memset(V, 0, (size_t)K*K*sizeof(double));
        } else {
            for(int i = 0; i < Kp; i++) for(int j = i+1; j < Kp; j++)
                Hp[(size_t)i*Kp + j] = Hp[(size_t)j*Kp + i];
            /* J: K x Kp Jacobian of theta(psi) */
            double J[640];
            double hj = 1e-6;
            double thp[40], thm[40];
            for(int j = 0; j < Kp; j++){
                double pp[40], pm[40];
                memcpy(pp, psi, sizeof psi); memcpy(pm, psi, sizeof psi);
                pp[j] += hj; pm[j] -= hj;
                psi_to_theta(&ectx, pp, thp);
                psi_to_theta(&ectx, pm, thm);
                for(int i = 0; i < K; i++)
                    J[(size_t)j*K + i] = (thp[i] - thm[i])/(2*hj);
            }
            /* V = J Hinv J' */
            double JH[640];
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, K, Kp, Kp,
                        1.0, J, K, Hp, Kp, 0.0, JH, K);
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, K, K, Kp,
                        1.0, JH, K, J, K, 0.0, V, K);
            {
                double sg = exp(psi[Kp - 1]);
                for(int i = 0; i < K; i++){
                    for(int j = 0; j < K; j++) Vx[(size_t)j*(K+1) + i] = V[(size_t)j*K + i];
                    double cv = sg*JH[(size_t)(Kp - 1)*K + i];
                    Vx[(size_t)K*(K+1) + i] = Vx[(size_t)i*(K+1) + K] = cv;
                }
                Vx[(size_t)K*(K+1) + K] = sg*sg*Hp[(size_t)(Kp - 1)*Kp + (Kp - 1)];
                have_Vx = 1;
            }
        }
    }

    /* Build coefficient names. */
    int hc = ctx.has_cons;
    char (*xnames)[33] = malloc(K * sizeof *xnames);
    int idx = 0;
    if(hc){ snprintf(xnames[idx++], 33, "_cons"); }
    for(int k = 0; k < K_ex; k++){
        snprintf(xnames[idx++], 33, "%s", c->f->vars[exi[k]].name);
    }
    for(int k = 0; k < p; k++) snprintf(xnames[idx++], 33, "ar%d", g_gap_ar_top ? g_gap_ar[k] : k+1);
    for(int k = 0; k < P; k++) snprintf(xnames[idx++], 33, "sar%d", k+1);
    for(int k = 0; k < q; k++) snprintf(xnames[idx++], 33, "ma%d", g_gap_ma_top ? g_gap_ma[k] : k+1);
    for(int k = 0; k < Q2; k++) snprintf(xnames[idx++], 33, "sma%d", k+1);

    /* Print Stata-style header + coefficient table. */
    if(!c->quiet){
        printf("\n");
        printf("ARIMA model                                     Observations    = %8ld\n", n_d);
        if(d > 0) printf("                                                D.%s                 \n", c->f->vars[yi].name);
        printf("Sample (after differencing): %ld obs\n", n_d);
        printf("Log-likelihood = %.4f                          \n", loglik);
        printf("\n");
        printf("------------------------------------------------------------------------------\n");
        printf("%12s |   Estimate  Std. error      z p-value   lower 95%%   upper 95%%\n",
               c->f->vars[yi].name);
        printf("-------------+----------------------------------------------------------------\n");
        if(hc || K_ex > 0){
            printf("%-12s |\n", "ARMA model");
            double zcrit = tea_invnormal(0.975);
            int ki = 0;
            for(; ki < hc + K_ex; ki++){
                double v = V[(size_t)ki*K + ki];
                double se = v > 0 ? sqrt(v) : 0;
                double z = se > 0 ? theta[ki]/se : 0;
                double pv = se > 0 ? 2.0*(1.0 - tea_normal_cdf(fabs(z))) : 1.0;
                double lo = theta[ki] - zcrit*se;
                double hi = theta[ki] + zcrit*se;
                printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", xnames[ki], gfit(theta[ki],9), gfit(se,9), z, pv, gfit(lo,9), gfit(hi,9));
            }
        }
        if(p + P > 0){
            double zcrit = tea_invnormal(0.975);
            for(int k = 0; k < p + P; k++){
                if(k == 0 && p > 0) printf("%-12s |\n", "AR");
                if(k == p) printf("%-12s |\n", "AR seasonal");
                int ki = hc + K_ex + k;
                double v = V[(size_t)ki*K + ki];
                double se = v > 0 ? sqrt(v) : 0;
                double z = se > 0 ? theta[ki]/se : 0;
                double pv = se > 0 ? 2.0*(1.0 - tea_normal_cdf(fabs(z))) : 1.0;
                double lo = theta[ki] - zcrit*se;
                double hi = theta[ki] + zcrit*se;
                printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", xnames[ki], gfit(theta[ki],9), gfit(se,9), z, pv, gfit(lo,9), gfit(hi,9));
            }
        }
        if(q + Q2 > 0){
            double zcrit = tea_invnormal(0.975);
            for(int k = 0; k < q + Q2; k++){
                if(k == 0 && q > 0) printf("%-12s |\n", "MA");
                if(k == q) printf("%-12s |\n", "MA seasonal");
                int ki = hc + K_ex + p + P + k;
                double v = V[(size_t)ki*K + ki];
                double se = v > 0 ? sqrt(v) : 0;
                double z = se > 0 ? theta[ki]/se : 0;
                double pv = se > 0 ? 2.0*(1.0 - tea_normal_cdf(fabs(z))) : 1.0;
                double lo = theta[ki] - zcrit*se;
                double hi = theta[ki] + zcrit*se;
                printf("%12s | %10s  %10s %7.2f %5.3f   %10s  %10s\n", xnames[ki], gfit(theta[ki],9), gfit(se,9), z, pv, gfit(lo,9), gfit(hi,9));
            }
        }
        printf("%-12s |\n", "/sigma");
        printf("%12s | %10s\n", "sigma", gfit(rmse,9));
        printf("------------------------------------------------------------------------------\n");
        printf("Iterations: %d.  Exact ML via the Kalman filter (state-space engine).\n", iter);
        printf("Standard errors: %s.\n", vce_opg ? "outer product of gradients (vce(oim) for the observed information)"
                                                  : "observed information");
    }

    /* Stash an Estimates struct. */
    Estimates *e = est_new();
    snprintf(e->cmd, sizeof e->cmd, "arima");
    snprintf(e->depvar, sizeof e->depvar, "%s", c->f->vars[yi].name);
    e->K = K;
    e->xnames = xnames;
    e->omitted = calloc(K, sizeof(int));
    e->b = malloc(K * sizeof(double));
    memcpy(e->b, theta, K * sizeof(double));
    e->V = V;
    e->N = n_d;
    e->df_r = (int)(n_d - K);
    e->df_m = K - hc;
    e->has_cons = hc;
    e->use_z = 1;
    e->rmse = rmse;
    e->sigma2 = sigma2;
    e->se_kind = SE_CLASSICAL;
    e->nobs_at_fit = c->f->nobs;
    e->used = used;
    snprintf(e->fitted_frame, sizeof e->fitted_frame, "%s", c->f->name);
    est_free(c->ws->last_est);
    c->ws->last_est = e;
    /* the model, for predict */
    memset(&g_ar, 0, sizeof g_ar);
    g_ar.valid = 1; g_ar.serial = e->serial;
    g_ar.hc = hc; g_ar.K_ex = K_ex; g_ar.p = p; g_ar.P = P; g_ar.q = q; g_ar.Q2 = Q2; g_ar.s2 = s2; g_ar.d = d; g_ar.D2 = D2;
    memcpy(g_ar.gap_ar, g_gap_ar, sizeof g_gap_ar); g_ar.gap_ar_top = g_gap_ar_top;
    memcpy(g_ar.gap_ma, g_gap_ma, sizeof g_gap_ma); g_ar.gap_ma_top = g_gap_ma_top;
    snprintf(g_ar.dep, sizeof g_ar.dep, "%s", c->f->vars[yi].name);
    for(int k = 0; k < K_ex; k++) snprintf(g_ar.exn[k], sizeof g_ar.exn[k], "%s", c->f->vars[exi[k]].name);
    memcpy(g_ar.theta, theta, (size_t)K * sizeof(double));

    /* r() macros */
    char bb[32];
    snprintf(bb,sizeof bb,"%ld",n_d); mac_set(&c->ip->rret,"e(N)",bb);
    snprintf(bb,sizeof bb,"%.17g",loglik); mac_set(&c->ip->rret,"e(ll)",bb);
    /* the number of parameters estimated, sigma with them: for estat ic (v1.6.106) */
    snprintf(bb,sizeof bb,"%d",Kp); mac_set(&c->ip->rret,"e(rank)",bb);
    snprintf(bb,sizeof bb,"%.17g",sigma2); mac_set(&c->ip->rret,"e(sigma2)",bb);
    snprintf(bb,sizeof bb,"%d",iter); mac_set(&c->ip->rret,"e(iter)",bb);
    snprintf(bb,sizeof bb,"%.17g",rmse); mac_set(&c->ip->rret,"e(sigma)",bb);
    {
        double bx[41]; char cn[41][33]; char rn[1][33] = { "y1" };
        for(int k = 0; k < K; k++){ bx[k] = theta[k]; snprintf(cn[k], 33, "%s", xnames[k]); }
        bx[K] = rmse; snprintf(cn[K], 33, "sigma");
        tea_mat_set("e(b)", 1, K + 1, bx, (const char(*)[33])rn, (const char(*)[33])cn);
        if(have_Vx) tea_mat_set("e(V)", K + 1, K + 1, Vx, (const char(*)[33])cn, (const char(*)[33])cn);
        if(have_Vx && Vx[(size_t)K*(K+1) + K] > 0){
            snprintf(bb,sizeof bb,"%.17g",sqrt(Vx[(size_t)K*(K+1) + K])); mac_set(&c->ip->rret,"e(se_sigma)",bb);
        }
    }
    free(Vx);
    store_coef_macros(e, &c->ip->rret);
    /* The coefficients are also reachable under equation-style names, so
     * that _b[ARMA:L.ar], _b[ARMA:L2.ma], _b[ARMA12:L.ma] and
     * _b[depvar:_cons] work alongside _b[ar1], _b[ma2], _b[sma1] and
     * _b[_cons]. */
    {
        int at = 0;
        char key[96], val[40];
        #define ARIMA_ALIAS(fmt_b, fmt_se, ...) do{ \
            double se_ = e->V[(size_t)at*K + at] > 0 ? sqrt(e->V[(size_t)at*K + at]) : 0; \
            snprintf(key, sizeof key, fmt_b, __VA_ARGS__); snprintf(val, sizeof val, "%.17g", e->b[at]); \
            mac_set(&c->ip->rret, key, val); \
            snprintf(key, sizeof key, fmt_se, __VA_ARGS__); snprintf(val, sizeof val, "%.17g", se_); \
            mac_set(&c->ip->rret, key, val); at++; }while(0)
        char lag[8];
        if(hc) ARIMA_ALIAS("_b[%s:_cons]", "_se[%s:_cons]", e->depvar);
        for(int k = 0; k < K_ex; k++)
            ARIMA_ALIAS("_b[%s:%s]", "_se[%s:%s]", e->depvar, c->f->vars[exi[k]].name);
        #define ARIMA_LAG(k) do{ if((k) == 0) snprintf(lag, sizeof lag, "L"); else snprintf(lag, sizeof lag, "L%d", (k)+1); }while(0)
        for(int k = 0; k < p;  k++){ ARIMA_LAG(g_gap_ar_top ? g_gap_ar[k] - 1 : k); ARIMA_ALIAS("_b[ARMA:%s.ar]", "_se[ARMA:%s.ar]", lag); }
        for(int k = 0; k < P;  k++){ ARIMA_LAG(k); ARIMA_ALIAS("_b[ARMA%d:%s.ar]", "_se[ARMA%d:%s.ar]", s2, lag); }
        for(int k = 0; k < q;  k++){ ARIMA_LAG(g_gap_ma_top ? g_gap_ma[k] - 1 : k); ARIMA_ALIAS("_b[ARMA:%s.ma]", "_se[ARMA:%s.ma]", lag); }
        for(int k = 0; k < Q2; k++){ ARIMA_LAG(k); ARIMA_ALIAS("_b[ARMA%d:%s.ma]", "_se[ARMA%d:%s.ma]", s2, lag); }
        #undef ARIMA_LAG
        #undef ARIMA_ALIAS
    }

    free(theta); free(y); free(X_use); free(exi);
    tsop_drop_temps(c->f, n_temps);
    return 0;
}
