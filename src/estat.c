/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * estat: what is asked of the last estimates, beyond estat ic (which is
 * in commands.c).  v1.6.113.
 *
 * After regress (without weights):
 *   estat vif [, uncentered]        variance inflation factors
 *   estat hettest [varlist] [, rhs normal iid fstat]
 *                                   Breusch-Pagan / Cook-Weisberg
 *   estat ovtest [, rhs]            Ramsey's RESET
 *   estat dwatson                   Durbin-Watson d             (tsset)
 *   estat bgodfrey [, lags(numlist) nomiss0]
 *                                   Breusch-Godfrey LM          (tsset)
 *   estat archlm [, lags(numlist)]  Engle's LM test for ARCH    (tsset)
 * After any estimates:
 *   estat summarize                 the variables of the model, over the sample
 *   estat vce [, correlation]       the covariance matrix of the estimates
 *
 * Each rebuilds the regression from the data in memory: the dependent
 * variable and the regressors over the rows the fit used.  If the
 * residual sum of squares so found is not the fit's, the data have
 * changed since, and the command says so instead of testing another
 * regression.
 *
 * The statistics are the textbook ones:
 *   vif        1/(1 - R2 of the regressor on the others)
 *   hettest    half the explained sum of squares of e^2/(RSS/N) on z
 *              (normal); N R2 of e^2 on z (iid); the F of that
 *              regression (fstat).  z: the fitted values, the
 *              regressors (rhs), or the variables named.
 *   ovtest     the F test of the powers 2, 3, 4 of the fitted values
 *              (rhs: of every regressor) added to the regression
 *   dwatson    sum (e(t) - e(t-1))^2 / sum e(t)^2
 *   bgodfrey   N R2 of e(t) on the regressors and e(t-1) .. e(t-p), the
 *              lags before the sample taken as 0 (nomiss0: those
 *              periods left out)
 *   archlm     n R2 of e(t)^2 on e(t-1)^2 .. e(t-p)^2, over the n periods
 *              that have every lag
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <gsl/gsl_cdf.h>
#include "cmd.h"
#include "dataset.h"
#include "value.h"
#include "estimates.h"
#include "interp.h"
#include "expr.h"
#include "tsop.h"
#include "matrix.h"

int estat_more(Cmd *c, const char *sub);
static void tea_err(const char *fmt, ...){
    va_list ap; va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap);
}

typedef struct {
    long   N;              /* rows of the fit */
    int    K;              /* columns of X: the regressors kept, then the constant if there is one */
    int    ns;             /* regressors (K less the constant) */
    int    has_cons;
    double *X, *y, *e, *yhat;      /* X column-major N x K */
    size_t *row;           /* the row of the data each observation is */
    char   (*names)[33];   /* ns names */
    double rss;            /* of the fit; with weights, the weighted one */
    double *sw;            /* the square roots of the weights, their squares summing to N; NULL without weights */
} ED;

static void ed_free(ED *D)
{
    free(D->X); free(D->y); free(D->e); free(D->yhat); free(D->row); free(D->names); free(D->sw);
    memset(D, 0, sizeof *D);
}

/* One variable (a name, or a name with time-series operators) over the
 * rows of the fit.  Returns 0, or a return code after a message. */
static int ed_column(Cmd *c, const char *what, const char *tok, const ED *D, double *out, int allow_missing)
{
    int *idx = NULL, nt = 0; const char *err = NULL;
    int n = tsop_expand_varlist(c->f, tok, &idx, &nt, &err);
    if(n < 0){ tea_err("estat %s: %s: %s\n", what, tok, err ? err : "variable not found"); return 111; }
    if(n != 1){ tea_err("estat %s: %s: one variable to a name\n", what, tok); free(idx); tsop_drop_temps(c->f, nt); return 198; }
    Variable *v = &c->f->vars[idx[0]];
    int rc = 0;
    if(v->type != VT_NUM){ tea_err("estat %s: %s is a string variable\n", what, tok); rc = 109; }
    for(long i = 0; i < D->N && !rc; i++){
        double x = v->num[D->row[i]];
        if(sv_is_miss(x)){
            if(!allow_missing){
                tea_err("estat %s: %s is missing in an observation of the estimation sample\n", what, tok); rc = 198; break; }
            x = NAN;
        }
        out[i] = x;
    }
    free(idx);
    tsop_drop_temps(c->f, nt);
    return rc;
}

/* The regression of the last estimates, from the data in memory.
 * weights_ok: the caller has the test for analytic weights (v1.6.114:
 * vif and ovtest, to Stata's numbers of run 37); the others refuse. */
static int ed_load(Cmd *c, const char *what, ED *D, int weights_ok)
{
    memset(D, 0, sizeof *D);
    Estimates *e = c->ws->last_est;
    if(!e){ tea_err("estat %s: no estimates available\n", what); return 301; }
    if(strcmp(e->cmd, "regress")){
        tea_err("estat %s: for the estimates of regress; the last are of %s\n", what, e->cmd); return 321; }
    char wname[300] = "";
    {
        const char *wt = mac_get(c->ip->rret, "e(wtype)");
        if(wt && wt[0]){
            const char *wx = mac_get(c->ip->rret, "e(wexp)");
            if(!weights_ok){ tea_err("estat %s: not built after a regression with weights\n", what); return 198; }
            if(strcmp(wt, "aweight")){ tea_err("estat %s: after weights it is built for aweights only (the regression had %ss)\n", what, wt); return 198; }
            if(wx){ while(*wx == '=' || *wx == ' ') wx++; snprintf(wname, sizeof wname, "%s", wx); }
            if(!wname[0]){ tea_err("estat %s: the weights of the regression are not known\n", what); return 198; }
        }
    }
    if(!e->used || e->nobs_at_fit != c->f->nobs || strcmp(e->fitted_frame, c->f->name)){
        tea_err("estat %s: the data in memory are not those of the fit (observations added or dropped, or another frame)\n", what);
        return 459; }
    long N = 0;
    for(size_t r = 0; r < c->f->nobs; r++) if(e->used[r]) N++;
    if(N < 2 || N != e->N){ tea_err("estat %s: the estimation sample cannot be found in the data\n", what); return 459; }
    int ns = 0, has_cons = 0;
    for(int j = 0; j < e->K; j++){
        if(e->omitted && e->omitted[j]) continue;
        if(!strcmp(e->xnames[j], "_cons")) has_cons = 1; else ns++;
    }
    D->N = N; D->ns = ns; D->has_cons = has_cons; D->K = ns + has_cons;
    D->row = malloc((size_t)N*sizeof(size_t));
    { long i = 0; for(size_t r = 0; r < c->f->nobs; r++) if(e->used[r]) D->row[i++] = r; }
    D->X = malloc((size_t)N*(D->K > 0 ? D->K : 1)*sizeof(double));
    D->y = malloc((size_t)N*sizeof(double));
    D->e = malloc((size_t)N*sizeof(double));
    D->yhat = calloc((size_t)N, sizeof(double));
    D->names = calloc(ns > 0 ? ns : 1, 33);
    int rc = ed_column(c, what, e->depvar, D, D->y, 0);
    if(!rc && wname[0]){
        /* a variable: an expression in the weights is not rebuilt here */
        if(var_find(c->f, wname) < 0){
            tea_err("estat %s: the weights of the regression, %s, are not a variable of the data\n", what, wname); rc = 198; }
        else {
            D->sw = malloc((size_t)N*sizeof(double));
            rc = ed_column(c, what, wname, D, D->sw, 0);
            double sum = 0;
            for(long i = 0; i < N && !rc; i++){
                if(!(D->sw[i] > 0)){ tea_err("estat %s: a weight of the estimation sample is not positive\n", what); rc = 198; break; }
                sum += D->sw[i];
            }
            for(long i = 0; i < N && !rc; i++) D->sw[i] = sqrt(D->sw[i]*N/sum);
        }
    }
    int q = 0;
    for(int j = 0; j < e->K && !rc; j++){
        if(e->omitted && e->omitted[j]) continue;
        if(!strcmp(e->xnames[j], "_cons")){
            for(long i = 0; i < N; i++) D->yhat[i] += e->b[j];
            continue;
        }
        double *col = D->X + (size_t)q*N;
        rc = ed_column(c, what, e->xnames[j], D, col, 0);
        if(rc) break;
        for(long i = 0; i < N; i++) D->yhat[i] += e->b[j]*col[i];
        snprintf(D->names[q], 33, "%s", e->xnames[j]);
        q++;
    }
    if(rc){ ed_free(D); return rc; }
    if(has_cons) for(long i = 0; i < N; i++) D->X[(size_t)ns*N + i] = 1.0;
    double rss = 0;
    for(long i = 0; i < N; i++){ D->e[i] = D->y[i] - D->yhat[i]; rss += D->e[i]*D->e[i]*(D->sw ? D->sw[i]*D->sw[i] : 1.0); }
    D->rss = rss;
    if(fabs(rss - e->rss) > 1e-6*(fabs(e->rss) + 1e-300) + 1e-12){
        tea_err("estat %s: the data have changed since the regression was fitted (its residuals are not those of the data now)\n", what);
        ed_free(D); return 459; }
    return 0;
}

/* y on the columns of Z (the last a constant, if cons): the residual sum
 * of squares, the total about the mean (or about 0 without a constant)
 * and the rank.  With sw, every row is first multiplied by its entry:
 * weighted least squares, and the mean a weighted one (the total is
 * what is left of y after its regression on the constant's column).
 * Z and y are left as they are. */
static int aux_ols(const double *Z, const double *y, long N, int K, int cons, const double *sw,
                   double *rss, double *tss, int *rank)
{
    double *Zc = malloc((size_t)N*(K > 0 ? K : 1)*sizeof(double)), *yc = malloc((size_t)N*sizeof(double));
    double *b = calloc(K > 0 ? K : 1, sizeof(double)), *res = malloc((size_t)N*sizeof(double));
    int *om = calloc(K > 0 ? K : 1, sizeof(int));
    for(long i = 0; i < N; i++){
        double f = sw ? sw[i] : 1.0;
        yc[i] = y[i]*f;
        for(int k = 0; k < K; k++) Zc[(size_t)k*N + i] = Z[(size_t)k*N + i]*f;
    }
    double t = 0;
    if(cons && K > 0){
        double sy = 0, ss = 0;
        for(long i = 0; i < N; i++){ double z = Zc[(size_t)(K-1)*N + i]; sy += z*yc[i]; ss += z*z; }
        double m = ss > 0 ? sy/ss : 0.0;
        for(long i = 0; i < N; i++){ double d = yc[i] - m*Zc[(size_t)(K-1)*N + i]; t += d*d; }
    } else for(long i = 0; i < N; i++) t += yc[i]*yc[i];
    int rk = 0;
    int rc = tea_ols(Zc, yc, N, K, b, res, om, &rk);
    double sres = 0;
    for(long i = 0; i < N; i++) sres += res[i]*res[i];
    *rss = sres; *tss = t; *rank = rk;
    free(Zc); free(yc); free(b); free(res); free(om);
    return rc;
}

static void rset(Cmd *c, const char *name, double v)
{
    char bb[40]; snprintf(bb, sizeof bb, "%.17g", v);
    mac_set(&c->ip->rret, name, bb);
}

/* ---- vif ---- */
static int estat_vif(Cmd *c)
{
    ED D; int rc = ed_load(c, "vif", &D, 1);
    if(rc) return rc;
    int unc = opt_present(c->options, "uncentered");
    if(!D.has_cons && !unc){
        /* Stata's return code here is 301 (run 37) */
        tea_err("estat vif: the regression has no constant; the factors about the mean are not defined (estat vif, uncentered)\n");
        ed_free(&D); return 301; }
    int nv = unc ? D.K : D.ns;
    if(D.ns < 1 || nv < 2){
        tea_err("estat vif: with one regressor there is nothing to inflate its variance\n"); ed_free(&D); return 198; }
    double *vif = malloc((size_t)nv*sizeof(double));
    double *Z = malloc((size_t)D.N*D.K*sizeof(double));
    for(int j = 0; j < nv; j++){
        /* column j on the others; the constant stays last */
        int q = 0;
        for(int k = 0; k < D.K; k++) if(k != j) memcpy(Z + (size_t)(q++)*D.N, D.X + (size_t)k*D.N, (size_t)D.N*sizeof(double));
        double rss, tss; int rk;
        int cons = D.has_cons && j != D.ns && !unc;
        aux_ols(Z, D.X + (size_t)j*D.N, D.N, D.K - 1, cons, D.sw, &rss, &tss, &rk);
        vif[j] = rss > 0 ? tss/rss : NAN;
    }
    int *ord = malloc((size_t)nv*sizeof(int));
    for(int j = 0; j < nv; j++) ord[j] = j;
    for(int a = 1; a < nv; a++){ int t = ord[a], b = a - 1; while(b >= 0 && !(vif[ord[b]] >= vif[t])){ ord[b+1] = ord[b]; b--; } ord[b+1] = t; }
    double mean = 0;
    for(int j = 0; j < nv; j++) mean += vif[j];
    mean /= nv;
    if(!c->quiet){
        printf("\n    Variable |       VIF       1/VIF\n-------------+----------------------\n");
        for(int a = 0; a < nv; a++){
            int j = ord[a];
            printf("%12.12s | %9.2f    %8.6f\n", j < D.ns ? D.names[j] : "intercept", vif[j], 1.0/vif[j]);
        }
        printf("-------------+----------------------\n    Mean VIF | %9.2f\n", mean);
    }
    for(int a = 0; a < nv; a++){
        char nm[40];
        snprintf(nm, sizeof nm, "r(vif_%d)", a + 1); rset(c, nm, vif[ord[a]]);
        snprintf(nm, sizeof nm, "r(name_%d)", a + 1);
        mac_set(&c->ip->rret, nm, ord[a] < D.ns ? D.names[ord[a]] : "_cons");     /* Stata's r(name_#); the table says intercept */
    }
    free(vif); free(Z); free(ord); ed_free(&D);
    return 0;
}

/* ---- hettest ---- */
static int estat_hettest(Cmd *c, const char *rest)
{
    ED D; int rc = ed_load(c, "hettest", &D, 0);
    if(rc) return rc;
    if(c->ws->last_est->se_kind != SE_CLASSICAL){
        /* as Stata (498, run 37) */
        tea_err("estat hettest: not appropriate after robust or clustered standard errors\n"); ed_free(&D); return 498; }
    int o_iid = opt_present(c->options, "iid"), o_f = opt_present(c->options, "fstat"), o_rhs = opt_present(c->options, "rhs");
    if(o_iid && o_f){ tea_err("estat hettest: one of normal, iid, fstat\n"); ed_free(&D); return 198; }
    if(opt_present(c->options, "mtest")){ tea_err("estat hettest: mtest() is not built in tea\n"); ed_free(&D); return 198; }
    /* z: the variables named, the regressors (rhs), or the fitted values */
    char toks[64][64]; int nt = 0;
    { char buf[1024]; snprintf(buf, sizeof buf, "%s", rest);
      for(char *t = strtok(buf, " \t"); t; t = strtok(NULL, " \t")){
          if(nt >= 64){ tea_err("estat hettest: too many variables\n"); ed_free(&D); return 103; }
          snprintf(toks[nt++], 64, "%.63s", t); } }
    int nz = nt + (o_rhs ? D.ns : 0);
    if(nz == 0) nz = 1;
    double *Z = malloc((size_t)D.N*(nz + 1)*sizeof(double));
    int q = 0;
    if(nt == 0 && !o_rhs) memcpy(Z, D.yhat, (size_t)D.N*sizeof(double)), q = 1;
    for(int j = 0; j < nt && !rc; j++) rc = ed_column(c, "hettest", toks[j], &D, Z + (size_t)(q++)*D.N, 0);
    if(rc){ free(Z); ed_free(&D); return rc; }
    if(o_rhs) for(int j = 0; j < D.ns; j++) memcpy(Z + (size_t)(q++)*D.N, D.X + (size_t)j*D.N, (size_t)D.N*sizeof(double));
    for(long i = 0; i < D.N; i++) Z[(size_t)q*D.N + i] = 1.0;
    double *u = malloc((size_t)D.N*sizeof(double));
    double s2 = D.rss/D.N;
    for(long i = 0; i < D.N; i++) u[i] = D.e[i]*D.e[i]/((o_iid || o_f) ? 1.0 : s2);
    double rss, tss; int rk;
    aux_ols(Z, u, D.N, q + 1, 1, NULL, &rss, &tss, &rk);
    int df = rk - 1;
    if(df < 1){ tea_err("estat hettest: the variables do not vary in the estimation sample\n"); free(Z); free(u); ed_free(&D); return 198; }
    double stat, p; long dfr = D.N - df - 1;
    if(o_f){ stat = ((tss - rss)/df)/(rss/dfr); p = gsl_cdf_fdist_Q(stat, df, (double)dfr); }
    else if(o_iid){ stat = D.N*(1.0 - rss/tss); p = gsl_cdf_chisq_Q(stat, df); }
    else { stat = (tss - rss)/2.0; p = gsl_cdf_chisq_Q(stat, df); }
    if(!c->quiet){
        Estimates *e = c->ws->last_est;
        printf("\nBreusch-Pagan / Cook-Weisberg test for heteroskedasticity\n");
        printf("  H0: constant variance\n");
        printf("  Errors: %s\n", o_f ? "i.i.d. (F test)" : (o_iid ? "i.i.d." : "normal"));
        if(nt == 0 && !o_rhs) printf("  Variable: fitted values of %s\n", e->depvar);
        else {
            printf("  Variables:");
            for(int j = 0; j < nt; j++) printf(" %s", toks[j]);
            if(o_rhs) for(int j = 0; j < D.ns; j++) printf(" %s", D.names[j]);
            printf("\n");
        }
        if(o_f) printf("\n     F(%d, %ld) = %9.2f\n      Prob > F = %9.4f\n", df, dfr, stat, p);
        else    printf("\n       chi2(%d) = %9.2f\n   Prob > chi2 = %9.4f\n", df, stat, p);
    }
    if(o_f){ rset(c, "r(F)", stat); rset(c, "r(df_m)", df); rset(c, "r(df_r)", (double)dfr); }
    else { rset(c, "r(chi2)", stat); rset(c, "r(df)", df); }
    rset(c, "r(p)", p);
    free(Z); free(u); ed_free(&D);
    return 0;
}

/* ---- ovtest ---- */
static int estat_ovtest(Cmd *c)
{
    ED D; int rc = ed_load(c, "ovtest", &D, 1);
    if(rc) return rc;
    int o_rhs = opt_present(c->options, "rhs");
    int nb = o_rhs ? D.ns : 1;                 /* what is raised to the powers */
    if(nb < 1){ tea_err("estat ovtest: the regression has no regressors\n"); ed_free(&D); return 198; }
    int K1 = D.K + 3*nb;
    double *Z = malloc((size_t)D.N*K1*sizeof(double));
    int q = 0;
    for(int j = 0; j < D.ns; j++) memcpy(Z + (size_t)(q++)*D.N, D.X + (size_t)j*D.N, (size_t)D.N*sizeof(double));
    for(int b = 0; b < nb; b++){
        const double *src = o_rhs ? D.X + (size_t)b*D.N : D.yhat;
        /* scaled, and about the mean where the regression has a constant: the
         * powers are then well apart; the test is the same (the space the
         * columns span is) */
        double m = 0, s = 0;
        for(long i = 0; i < D.N; i++) m += src[i]*(D.sw ? D.sw[i]*D.sw[i] : 1.0);
        m = D.has_cons ? m/D.N : 0.0;
        for(long i = 0; i < D.N; i++) s += (src[i] - m)*(src[i] - m);
        s = s > 0 ? sqrt(s/D.N) : 1.0;
        for(int pw = 2; pw <= 4; pw++){
            double *col = Z + (size_t)(q++)*D.N;
            for(long i = 0; i < D.N; i++) col[i] = pow((src[i] - m)/s, pw);
        }
    }
    if(D.has_cons){ for(long i = 0; i < D.N; i++) Z[(size_t)q*D.N + i] = 1.0; q++; }
    double rss1, tss1; int rk1;
    aux_ols(Z, D.y, D.N, q, D.has_cons, D.sw, &rss1, &tss1, &rk1);
    int df = rk1 - D.K; long dfr = D.N - rk1;
    free(Z);
    if(df < 1 || dfr < 1){
        tea_err("estat ovtest: the powers add nothing to the regression (they are collinear with the regressors), or no degrees of freedom are left\n");
        ed_free(&D); return 198; }
    double F = ((D.rss - rss1)/df)/(rss1/dfr), p = gsl_cdf_fdist_Q(F, df, (double)dfr);
    if(!c->quiet){
        printf("\nRamsey RESET test for omitted variables\n");
        printf("  H0: the model has no omitted variables\n");
        printf("  Added: the powers 2, 3, 4 of %s%s\n", o_rhs ? "the regressors" : "the fitted values of ", o_rhs ? "" : c->ws->last_est->depvar);
        printf("\n     F(%d, %ld) = %9.2f\n      Prob > F = %9.4f\n", df, dfr, F, p);
    }
    rset(c, "r(F)", F); rset(c, "r(df)", df); rset(c, "r(df_r)", (double)dfr); rset(c, "r(p)", p);
    ed_free(&D);
    return 0;
}

/* ---- imtest, white: White's test (v1.6.114) ----
 * N R2 of the squared residuals on the regressors, their squares and
 * their products two by two, the columns that add nothing dropped
 * (the square of a dummy is the dummy).  The decomposition of the
 * information matrix test that estat imtest gives without the option
 * is not built. */
static int estat_imtest(Cmd *c)
{
    if(!opt_present(c->options, "white")){
        tea_err("estat imtest: the decomposition of the information matrix test is not built in tea;\n"
                "        estat imtest, white  gives White's test for heteroskedasticity\n");
        return 198; }
    ED D; int rc = ed_load(c, "imtest", &D, 0);
    if(rc) return rc;
    if(D.ns < 1 || !D.has_cons){
        tea_err("estat imtest: for a regression with a constant and at least one regressor\n"); ed_free(&D); return 198; }
    int K1 = D.ns + D.ns*(D.ns + 1)/2 + 1;
    double *Z = malloc((size_t)D.N*K1*sizeof(double)), *u = calloc((size_t)D.N, sizeof(double));
    int q = 0;
    for(int j = 0; j < D.ns; j++) memcpy(Z + (size_t)(q++)*D.N, D.X + (size_t)j*D.N, (size_t)D.N*sizeof(double));
    for(int j = 0; j < D.ns; j++) for(int k = j; k < D.ns; k++){
        double *col = Z + (size_t)(q++)*D.N;
        for(long i = 0; i < D.N; i++) col[i] = D.X[(size_t)j*D.N + i]*D.X[(size_t)k*D.N + i];
    }
    for(long i = 0; i < D.N; i++){ Z[(size_t)q*D.N + i] = 1.0; u[i] = D.e[i]*D.e[i]; }
    double rss, tss; int rk;
    aux_ols(Z, u, D.N, q + 1, 1, NULL, &rss, &tss, &rk);
    int df = rk - 1;
    free(Z); free(u);
    if(df < 1 || D.N - rk < 1){
        tea_err("estat imtest: too few observations for the %d terms of White's test\n", q); ed_free(&D); return 2001; }
    double chi2 = D.N*(1.0 - rss/tss), p = gsl_cdf_chisq_Q(chi2, df);
    if(!c->quiet){
        printf("\nWhite's test\n  H0: homoskedasticity\n  Ha: unrestricted heteroskedasticity\n");
        printf("\n      chi2(%d) = %9.2f\n   Prob > chi2 = %9.4f\n", df, chi2, p);
    }
    rset(c, "r(chi2)", chi2); rset(c, "r(df)", df); rset(c, "r(p)", p);
    ed_free(&D);
    return 0;
}

/* ---- the tests on the order of the residuals in time ---- */
/* et[i]: the position, among the observations of the fit, of the one a
 * period before observation i, or -1. */
static int ts_prev(Cmd *c, const char *what, const ED *D, long **prev_out)
{
    Frame *f = c->f;
    if(f->ts_time < 0){ tea_err("estat %s: the data are not tsset\n", what); return 111; }
    if(f->ts_panel >= 0){ tea_err("estat %s: for one time series; the data are a panel\n", what); return 198; }
    const double *tv = f->vars[f->ts_time].num;
    double delta = f->ts_delta > 0 ? f->ts_delta : 1;
    long *prev = malloc((size_t)D->N*sizeof(long));
    for(long i = 0; i < D->N; i++){
        double t = tv[D->row[i]];
        if(sv_is_miss(t)){ tea_err("estat %s: the time variable is missing in the estimation sample\n", what); free(prev); return 198; }
        prev[i] = -1;
        /* the data are in the order of time after tsset: look just before, then everywhere */
        if(i > 0 && tv[D->row[i-1]] == t - delta) prev[i] = i - 1;
        else for(long k = 0; k < D->N; k++) if(tv[D->row[k]] == t - delta){ prev[i] = k; break; }
    }
    *prev_out = prev;
    return 0;
}
/* the list of lags: lags(1 2 4), lags(1/4); 1 without the option */
static int lag_list(Cmd *c, const char *what, int *lags, int *nl)
{
    char a[200] = "";
    *nl = 0;
    if(!opt_value(c->options, "lags", a, sizeof a) || !a[0]){ lags[0] = 1; *nl = 1; return 0; }
    for(char *t = strtok(a, " ,\t"); t; t = strtok(NULL, " ,\t")){
        int lo, hi; char tail;
        if(sscanf(t, "%d/%d%c", &lo, &hi, &tail) == 2 && lo >= 1 && hi >= lo){
            for(int p = lo; p <= hi; p++){ if(*nl >= 24){ tea_err("estat %s: too many lags\n", what); return 198; } lags[(*nl)++] = p; }
        } else if(sscanf(t, "%d%c", &lo, &tail) == 1 && lo >= 1){
            if(*nl >= 24){ tea_err("estat %s: too many lags\n", what); return 198; }
            lags[(*nl)++] = lo;
        } else { tea_err("estat %s: lags(%s): positive whole numbers\n", what, t); return 198; }
    }
    if(!*nl){ lags[0] = 1; *nl = 1; }
    return 0;
}
static void lag_results(Cmd *c, const char *title, const char *h0, const int *lags, const double *chi2, const double *pv, int nl, const ED *D)
{
    rset(c, "r(N)", (double)D->N); rset(c, "r(k)", D->K);
    if(!c->quiet){
        printf("\n%s\n  H0: %s\n", title, h0);
        printf("---------------------------------------------------------------------------\n");
        printf("    lags(p)  |          chi2               df                 Prob > chi2\n");
        printf("-------------+-------------------------------------------------------------\n");
        for(int a = 0; a < nl; a++) printf("    %4d     |      %10.3f            %4d                   %6.4f\n", lags[a], chi2[a], lags[a], pv[a]);
        printf("---------------------------------------------------------------------------\n");
    }
    double lg[24], df[24];
    for(int a = 0; a < nl; a++){ lg[a] = lags[a]; df[a] = lags[a]; }
    tea_mat_set("r(lags)", 1, nl, lg, NULL, NULL);
    tea_mat_set("r(chi2)", 1, nl, chi2, NULL, NULL);
    tea_mat_set("r(df)",   1, nl, df, NULL, NULL);
    tea_mat_set("r(p)",    1, nl, pv, NULL, NULL);
    /* matrices only, one column to a lag, as in Stata: a scalar r(chi2)
     * beside the matrix would be what `matrix a = r(chi2)' reads */
}

static int estat_dwatson(Cmd *c)
{
    ED D; int rc = ed_load(c, "dwatson", &D, 0);
    if(rc) return rc;
    long *prev = NULL;
    rc = ts_prev(c, "dwatson", &D, &prev);
    if(rc){ ed_free(&D); return rc; }
    double num = 0, den = 0; long gaps = 0;
    for(long i = 0; i < D.N; i++){
        den += D.e[i]*D.e[i];
        if(prev[i] >= 0){ double d = D.e[i] - D.e[prev[i]]; num += d*d; }
        else if(i > 0) gaps++;
    }
    double dw = den > 0 ? num/den : NAN;
    if(!c->quiet){
        if(gaps) printf("(the sample has %ld gap%s in time)\n", gaps, gaps == 1 ? "" : "s");
        printf("\nDurbin-Watson d-statistic(%d, %ld) = %9.6f\n", D.K, D.N, dw);
    }
    rset(c, "r(dw)", dw); rset(c, "r(k)", D.K); rset(c, "r(N)", (double)D.N); rset(c, "r(N_gaps)", (double)gaps);
    free(prev); ed_free(&D);
    return 0;
}

static int estat_bgodfrey(Cmd *c)
{
    ED D; int rc = ed_load(c, "bgodfrey", &D, 0);
    if(rc) return rc;
    if(c->ws->last_est->se_kind != SE_CLASSICAL){
        /* as Stata (198, run 37) */
        tea_err("estat bgodfrey: not allowed after robust or clustered standard errors\n"); ed_free(&D); return 198; }
    if(opt_present(c->options, "small")){ tea_err("estat bgodfrey: small is not built in tea\n"); ed_free(&D); return 198; }
    int lags[24], nl = 0;
    rc = lag_list(c, "bgodfrey", lags, &nl);
    long *prev = NULL;
    if(!rc) rc = ts_prev(c, "bgodfrey", &D, &prev);
    if(rc){ ed_free(&D); return rc; }
    int nomiss0 = opt_present(c->options, "nomiss0");
    double chi2[24], pv[24];
    for(int a = 0; a < nl && !rc; a++){
        int p = lags[a];
        /* the lags of the residual, by walking back a period at a time */
        double *L = malloc((size_t)D.N*p*sizeof(double));
        char *ok = malloc((size_t)D.N);
        long n = 0;
        for(long i = 0; i < D.N; i++){
            long k = i; ok[i] = 1;
            for(int j = 0; j < p; j++){
                k = k >= 0 ? prev[k] : -1;
                if(k < 0){ L[(size_t)j*D.N + i] = 0.0; ok[i] = 0; }
                else L[(size_t)j*D.N + i] = D.e[k];
            }
            if(!nomiss0) ok[i] = 1;
            if(ok[i]) n++;
        }
        int K1 = D.K + p;
        if(n <= K1){ tea_err("estat bgodfrey: lags(%d): too few observations\n", p); rc = 2001; free(L); free(ok); break; }
        double *Z = malloc((size_t)n*K1*sizeof(double)), *y = malloc((size_t)n*sizeof(double));
        long r = 0;
        for(long i = 0; i < D.N; i++){
            if(!ok[i]) continue;
            int q = 0;
            for(int j = 0; j < D.ns; j++) Z[(size_t)(q++)*n + r] = D.X[(size_t)j*D.N + i];
            for(int j = 0; j < p; j++)    Z[(size_t)(q++)*n + r] = L[(size_t)j*D.N + i];
            if(D.has_cons)                Z[(size_t)(q++)*n + r] = 1.0;
            y[r++] = D.e[i];
        }
        double rss, tss; int rk;
        aux_ols(Z, y, n, K1, D.has_cons, NULL, &rss, &tss, &rk);
        chi2[a] = tss > 0 ? n*(1.0 - rss/tss) : NAN;
        pv[a] = gsl_cdf_chisq_Q(chi2[a], p);
        free(Z); free(y); free(L); free(ok);
    }
    if(!rc) lag_results(c, "Breusch-Godfrey LM test for autocorrelation", "no serial correlation", lags, chi2, pv, nl, &D);
    free(prev); ed_free(&D);
    return rc;
}

static int estat_archlm(Cmd *c)
{
    ED D; int rc = ed_load(c, "archlm", &D, 0);
    if(rc) return rc;
    int lags[24], nl = 0;
    rc = lag_list(c, "archlm", lags, &nl);
    long *prev = NULL;
    if(!rc) rc = ts_prev(c, "archlm", &D, &prev);
    if(rc){ ed_free(&D); return rc; }
    double chi2[24], pv[24];
    for(int a = 0; a < nl && !rc; a++){
        int p = lags[a];
        double *Z = malloc((size_t)D.N*(p + 1)*sizeof(double)), *y = malloc((size_t)D.N*sizeof(double));
        double *row = malloc((size_t)p*sizeof(double));
        long n = 0;
        /* first the count, then the columns (column-major needs n) */
        char *ok = malloc((size_t)D.N);
        for(long i = 0; i < D.N; i++){
            long k = i; ok[i] = 1;
            for(int j = 0; j < p; j++){ k = k >= 0 ? prev[k] : -1; if(k < 0){ ok[i] = 0; break; } }
            if(ok[i]) n++;
        }
        if(n <= p + 1){ tea_err("estat archlm: lags(%d): too few observations\n", p); rc = 2001; free(Z); free(y); free(row); free(ok); break; }
        long r = 0;
        for(long i = 0; i < D.N; i++){
            if(!ok[i]) continue;
            long k = i;
            for(int j = 0; j < p; j++){ k = prev[k]; Z[(size_t)j*n + r] = D.e[k]*D.e[k]; }
            Z[(size_t)p*n + r] = 1.0;
            y[r++] = D.e[i]*D.e[i];
        }
        double rss, tss; int rk;
        aux_ols(Z, y, n, p + 1, 1, NULL, &rss, &tss, &rk);
        chi2[a] = tss > 0 ? n*(1.0 - rss/tss) : NAN;
        pv[a] = gsl_cdf_chisq_Q(chi2[a], p);
        free(Z); free(y); free(row); free(ok);
    }
    if(!rc){
        lag_results(c, "LM test for autoregressive conditional heteroskedasticity (ARCH)", "no ARCH effects", lags, chi2, pv, nl, &D);
        tea_mat_set("r(arch)", 1, nl, chi2, NULL, NULL);        /* Stata's name for the statistics of this test */
    }
    free(prev); ed_free(&D);
    return rc;
}

/* ---- summarize: the variables of the model over the estimation sample ---- */
static int estat_summarize(Cmd *c)
{
    Estimates *e = c->ws->last_est;
    if(!e){ tea_err("estat summarize: no estimates available\n"); return 301; }
    if(!e->used || e->nobs_at_fit != c->f->nobs || strcmp(e->fitted_frame, c->f->name)){
        tea_err("estat summarize: the data in memory are not those of the fit (observations added or dropped, or another frame)\n");
        return 459; }
    ED D; memset(&D, 0, sizeof D);
    for(size_t r = 0; r < c->f->nobs; r++) if(e->used[r]) D.N++;
    if(D.N < 1){ tea_err("estat summarize: the estimation sample cannot be found in the data\n"); return 459; }
    D.row = malloc((size_t)D.N*sizeof(size_t));
    { long i = 0; for(size_t r = 0; r < c->f->nobs; r++) if(e->used[r]) D.row[i++] = r; }
    int nv = 0;
    char (*nm)[33] = calloc((size_t)e->K + 1, 33);
    if(e->depvar[0] && var_find(c->f, e->depvar) >= 0) snprintf(nm[nv++], 33, "%s", e->depvar);
    for(int j = 0; j < e->K; j++){
        if(e->omitted && e->omitted[j]) continue;
        if(!strcmp(e->xnames[j], "_cons")) continue;
        int dup = 0;
        for(int k = 0; k < nv; k++) if(!strcmp(nm[k], e->xnames[j])) dup = 1;
        if(!dup) snprintf(nm[nv++], 33, "%s", e->xnames[j]);
    }
    double *st = calloc((size_t)(nv > 0 ? nv : 1)*4, sizeof(double)), *col = malloc((size_t)D.N*sizeof(double));
    char (*rn)[33] = calloc(nv > 0 ? nv : 1, 33);
    int rc = 0, kept = 0;
    for(int k = 0; k < nv; k++){
        /* a name that is not a variable of the data (a parameter of sspace, say) is left out */
        int *idx = NULL, nt = 0; const char *err = NULL;
        int n = tsop_expand_varlist(c->f, nm[k], &idx, &nt, &err);
        if(n != 1){ if(n >= 0){ free(idx); tsop_drop_temps(c->f, nt); } continue; }
        free(idx); tsop_drop_temps(c->f, nt);
        rc = ed_column(c, "summarize", nm[k], &D, col, 1);
        if(rc) break;
        double s = 0, s2 = 0, mn = INFINITY, mx = -INFINITY; long n2 = 0;
        for(long i = 0; i < D.N; i++){ if(isnan(col[i])) continue; n2++; s += col[i]; if(col[i] < mn) mn = col[i]; if(col[i] > mx) mx = col[i]; }
        double m = n2 ? s/n2 : NAN;
        for(long i = 0; i < D.N; i++) if(!isnan(col[i])) s2 += (col[i] - m)*(col[i] - m);
        st[(size_t)kept*4 + 0] = m; st[(size_t)kept*4 + 1] = n2 > 1 ? sqrt(s2/(n2 - 1)) : NAN;
        st[(size_t)kept*4 + 2] = mn; st[(size_t)kept*4 + 3] = mx;
        snprintf(rn[kept], 33, "%s", nm[k]);
        kept++;
    }
    if(!rc && kept == 0){ tea_err("estat summarize: the estimates name no variable of the data\n"); rc = 198; }
    if(!rc){
        if(!c->quiet){
            printf("\n  Estimation sample %-16s        Number of obs = %10ld\n\n", e->cmd, D.N);
            printf("    Variable |       Mean   Std. dev.         Min         Max\n-------------+------------------------------------------------\n");
            for(int k = 0; k < kept; k++)
                printf("%12.12s | %10.6g  %10.6g  %10.6g  %10.6g\n", rn[k], st[(size_t)k*4], st[(size_t)k*4+1], st[(size_t)k*4+2], st[(size_t)k*4+3]);
            printf("-------------+------------------------------------------------\n");
        }
        char cn[4][33] = { "mean", "sd", "min", "max" };
        rset(c, "r(N)", (double)D.N);           /* before the matrix: the first r() of a command clears the r() matrices */
        tea_mat_set("r(stats)", kept, 4, st, (const char (*)[33])rn, (const char (*)[33])cn);     /* row-major, as st is */
    }
    free(st); free(col); free(rn); free(nm); free(D.row);
    return rc;
}

/* ---- vce: the covariance matrix of the estimates ---- */
static int estat_vce(Cmd *c)
{
    Estimates *e = c->ws->last_est;
    if(!e){ tea_err("estat vce: no estimates available\n"); return 301; }
    int corr = opt_present(c->options, "correlation") || opt_present(c->options, "corr");
    int K = e->K;
    if(K < 1 || !e->V){ tea_err("estat vce: the last estimates (%s) have no covariance matrix\n", e->cmd); return 321; }
    double *M = malloc((size_t)K*K*sizeof(double));
    for(int i = 0; i < K; i++) for(int j = 0; j < K; j++){
        double v = e->V[(size_t)i*K + j];
        if(corr){
            double d = e->V[(size_t)i*K + i]*e->V[(size_t)j*K + j];
            v = d > 0 ? v/sqrt(d) : (i == j ? 1.0 : 0.0);
        }
        M[(size_t)j*K + i] = v;
    }
    if(!c->quiet){
        printf("\n%s matrix of the coefficients of the %s model\n\n", corr ? "Correlation" : "Covariance", e->cmd);
        for(int j0 = 0; j0 < K; j0 += 5){
            int j1 = j0 + 5 < K ? j0 + 5 : K;
            printf("%12s |", "");
            for(int j = j0; j < j1; j++) printf(" %11.11s", e->xnames[j]);
            printf("\n-------------+");
            for(int j = j0; j < j1; j++) printf("------------");
            printf("\n");
            for(int i = j0; i < K; i++){
                printf("%12.12s |", e->xnames[i]);
                for(int j = j0; j < j1 && j <= i; j++) printf(corr ? " %11.4f" : " %11.5g", M[(size_t)j*K + i]);
                printf("\n");
            }
            if(j1 < K) printf("\n");
        }
    }
    tea_mat_set("r(V)", K, K, M, (const char (*)[33])e->xnames, (const char (*)[33])e->xnames);
    free(M);
    return 0;
}

/* The subcommands other than ic.  rest: what follows the subcommand's
 * name in the command, before the comma. */
int estat_more(Cmd *c, const char *sub)
{
    const char *rest = c->args;
    while(*rest == ' ' || *rest == '\t') rest++;
    while(*rest && *rest != ' ' && *rest != '\t' && *rest != ',') rest++;
    char rb[1024]; snprintf(rb, sizeof rb, "%s", rest);
    { char *cm = strchr(rb, ','); if(cm) *cm = 0; }
    size_t n = strlen(sub);
    #define IS(full, min) (n >= (size_t)(min) && n <= strlen(full) && !strncmp(sub, full, n))
    int novars = 1;
    for(const char *p = rb; *p; p++) if(!isspace((unsigned char)*p)) novars = 0;
    if(IS("hettest", 4)) return estat_hettest(c, rb);
    if(!novars && (IS("vif", 3) || IS("ovtest", 3) || IS("dwatson", 3) || IS("bgodfrey", 3) || IS("archlm", 4) || IS("imtest", 3)
                   || IS("summarize", 2) || IS("vce", 3))){
        tea_err("estat %s: takes no variables (got%s)\n", sub, rb); return 198; }
    if(IS("vif", 3)) return estat_vif(c);
    if(IS("ovtest", 3)) return estat_ovtest(c);
    if(IS("imtest", 3)) return estat_imtest(c);
    if(IS("dwatson", 3)) return estat_dwatson(c);
    if(IS("bgodfrey", 3)) return estat_bgodfrey(c);
    if(IS("archlm", 4)) return estat_archlm(c);
    if(IS("summarize", 2)) return estat_summarize(c);
    if(IS("vce", 3)) return estat_vce(c);
    #undef IS
    tea_err("estat %s: not available; tea has  estat ic, vif, hettest, ovtest, imtest (white), dwatson, bgodfrey, archlm, summarize, vce\n",
            sub[0] ? sub : "(nothing)");
    return 198;
}
