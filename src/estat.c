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
#include <lapacke.h>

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
    double *sw;            /* the square roots of the weights; NULL without weights.  Analytic weights are
                              scaled to sum to N; frequency weights are left, and sum to Neff */
    double Neff;           /* the number of observations: N, or with frequency weights their sum */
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
static int ed_load_cmd(Cmd *c, const char *what, ED *D, int weights_ok, const char *cmd);
static int ed_load(Cmd *c, const char *what, ED *D, int weights_ok)
{
    return ed_load_cmd(c, what, D, weights_ok, "regress");
}
/* cmd: regress, or ivregress (v1.6.115: the regressors are then the
 * instrumented variables and the exogenous ones, and the residuals
 * those of two-stage least squares) */
static int ed_load_cmd(Cmd *c, const char *what, ED *D, int weights_ok, const char *cmd)
{
    memset(D, 0, sizeof *D);
    Estimates *e = c->ws->last_est;
    if(!e){ tea_err("estat %s: no estimates available\n", what); return 301; }
    if(strcmp(e->cmd, cmd)){
        tea_err("estat %s: for the estimates of %s; the last are of %s\n", what, cmd, e->cmd); return 321; }
    char wname[300] = ""; int isfw = 0;
    {
        const char *wt = mac_get(c->ip->rret, "e(wtype)");
        if(wt && wt[0]){
            const char *wx = mac_get(c->ip->rret, "e(wexp)");
            if(!weights_ok){ tea_err("estat %s: not built after a regression with weights\n", what); return 198; }
            if(!strcmp(wt, "fweight") && weights_ok >= 2) isfw = 1;
            else if(strcmp(wt, "aweight")){
                tea_err("estat %s: after weights it is built for aweights%s (the regression had %ss)\n", what,
                        weights_ok >= 2 ? " and fweights" : " only", wt); return 198; }
            if(wx){ while(*wx == '=' || *wx == ' ') wx++; snprintf(wname, sizeof wname, "%s", wx); }
            if(!wname[0]){ tea_err("estat %s: the weights of the regression are not known\n", what); return 198; }
        }
    }
    if(!e->used || e->nobs_at_fit != c->f->nobs || strcmp(e->fitted_frame, c->f->name)){
        tea_err("estat %s: the data in memory are not those of the fit (observations added or dropped, or another frame)\n", what);
        return 459; }
    long N = 0;
    for(size_t r = 0; r < c->f->nobs; r++) if(e->used[r]) N++;
    if(N < 2 || (N != e->N && !isfw)){ tea_err("estat %s: the estimation sample cannot be found in the data\n", what); return 459; }
    int ns = 0, has_cons = 0;
    for(int j = 0; j < e->K; j++){
        if(e->omitted && e->omitted[j]) continue;
        if(!strcmp(e->xnames[j], "_cons")) has_cons = 1; else ns++;
    }
    D->N = N; D->Neff = (double)N; D->ns = ns; D->has_cons = has_cons; D->K = ns + has_cons;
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
            if(isfw){
                /* frequency weights (v1.6.116): each row stands for that many observations */
                D->Neff = sum;
                if(!rc && fabs(sum - (double)e->N) > 0.5){
                    tea_err("estat %s: the estimation sample cannot be found in the data\n", what); rc = 459; }
                for(long i = 0; i < N && !rc; i++) D->sw[i] = sqrt(D->sw[i]);
            } else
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
    /* ivregress keeps the residual variance: over N, or over N - K with small */
    double fit_rss = strcmp(cmd, "ivregress") ? e->rss : e->sigma2*(e->use_z ? (double)N : (double)(N - D->K));
    if(fabs(rss - fit_rss) > 1e-6*(fabs(fit_rss) + 1e-300) + 1e-12){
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
static int aux_ols_res(const double *Z, const double *y, long N, int K, int cons, const double *sw,
                       double *rss, double *tss, int *rank, double *res_out);
static int aux_ols(const double *Z, const double *y, long N, int K, int cons, const double *sw,
                   double *rss, double *tss, int *rank)
{
    return aux_ols_res(Z, y, N, K, cons, sw, rss, tss, rank, NULL);
}
/* res_out: the residuals too (as scaled, where sw is given) */
static int aux_ols_res(const double *Z, const double *y, long N, int K, int cons, const double *sw,
                       double *rss, double *tss, int *rank, double *res_out)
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
    if(res_out) memcpy(res_out, res, (size_t)N*sizeof(double));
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
    ED D; int rc = ed_load(c, "vif", &D, 2);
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
    ED D; int rc = ed_load(c, "hettest", &D, 2);         /* after aweights and fweights: the weighted one (Stata's, runs 38 and 40) */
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
    double s2 = D.rss/D.Neff;
    for(long i = 0; i < D.N; i++) u[i] = D.e[i]*D.e[i]/((o_iid || o_f) ? 1.0 : s2);
    double rss, tss; int rk;
    aux_ols(Z, u, D.N, q + 1, 1, D.sw, &rss, &tss, &rk);
    int df = rk - 1;
    if(df < 1){ tea_err("estat hettest: the variables do not vary in the estimation sample\n"); free(Z); free(u); ed_free(&D); return 198; }
    double stat, p; long dfr = (long)(D.Neff + 0.5) - df - 1;
    if(o_f){ stat = ((tss - rss)/df)/(rss/dfr); p = gsl_cdf_fdist_Q(stat, df, (double)dfr); }
    else if(o_iid){ stat = D.Neff*(1.0 - rss/tss); p = gsl_cdf_chisq_Q(stat, df); }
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
    ED D; int rc = ed_load(c, "ovtest", &D, 2);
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
        m = D.has_cons ? m/D.Neff : 0.0;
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
    int df = rk1 - D.K; long dfr = (long)(D.Neff + 0.5) - rk1;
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
    int white = opt_present(c->options, "white");
    {
        const char *wt = mac_get(c->ip->rret, "e(wtype)");
        if(wt && wt[0] && c->ws->last_est && !strcmp(c->ws->last_est->cmd, "regress")){
            tea_err("estat imtest: weights not allowed\n"); return 101; }      /* Stata's 101 (run 38) */
    }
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
    free(Z);
    if(df < 1 || D.N - rk < 1){
        tea_err("estat imtest: too few observations for the %d terms of White's test\n", q); free(u); ed_free(&D); return 2001; }
    double chi2 = D.N*(1.0 - rss/tss), p = gsl_cdf_chisq_Q(chi2, df);
    /* The decomposition of Cameron and Trivedi (v1.6.115, to Stata's
     * numbers of run 38).  With s2 = RSS/N:
     *   heteroskedasticity  White's statistic
     *   skewness   N times the uncentered R2 of e^3 - 3 s2 e on the
     *              regressors and the constant; df: the regressors
     *   kurtosis   N times the uncentered R2 of e^4 - 6 s2 e^2 + 3 s2^2
     *              on the constant; df 1 */
    double s2 = D.rss/D.N, rs, ts, m4 = 0, q4 = 0; int rks;
    for(long i = 0; i < D.N; i++){
        double e = D.e[i], k4 = e*e*e*e - 6.0*s2*e*e + 3.0*s2*s2;
        u[i] = e*e*e - 3.0*s2*e; m4 += k4; q4 += k4*k4;
    }
    aux_ols(D.X, u, D.N, D.K, 0, NULL, &rs, &ts, &rks);
    double chi_s = ts > 0 ? D.N*(1.0 - rs/ts) : NAN, chi_k = q4 > 0 ? m4*m4/q4 : NAN;
    int df_s = rks - 1;
    double chi_t = chi2 + chi_s + chi_k; int df_t = df + df_s + 1;
    free(u);
    if(!c->quiet){
        if(white){
            printf("\nWhite's test\n  H0: homoskedasticity\n  Ha: unrestricted heteroskedasticity\n");
            printf("\n      chi2(%d) = %9.2f\n   Prob > chi2 = %9.4f\n", df, chi2, p);
        }
        printf("\nCameron and Trivedi's decomposition of the information matrix test\n\n");
        printf("              Source |       chi2     df         p\n---------------------+-----------------------------\n");
        printf("  Heteroskedasticity | %10.2f  %5d    %6.4f\n", chi2, df, p);
        printf("            Skewness | %10.2f  %5d    %6.4f\n", chi_s, df_s, gsl_cdf_chisq_Q(chi_s, df_s));
        printf("            Kurtosis | %10.2f  %5d    %6.4f\n", chi_k, 1, gsl_cdf_chisq_Q(chi_k, 1));
        printf("---------------------+-----------------------------\n");
        printf("               Total | %10.2f  %5d    %6.4f\n", chi_t, df_t, gsl_cdf_chisq_Q(chi_t, df_t));
    }
    rset(c, "r(chi2_h)", chi2); rset(c, "r(df_h)", df);
    rset(c, "r(chi2_s)", chi_s); rset(c, "r(df_s)", df_s);
    rset(c, "r(chi2_k)", chi_k); rset(c, "r(df_k)", 1);
    rset(c, "r(chi2_t)", chi_t); rset(c, "r(df_t)", df_t);
    if(white){ rset(c, "r(chi2)", chi2); rset(c, "r(df)", df); rset(c, "r(p)", p); }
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
    ED D; int rc = ed_load(c, "dwatson", &D, 1);         /* after aweights: of the residuals as they are (Stata's, run 38) */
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

/* alt: Durbin's alternative test (v1.6.115, to Stata's number of run
 * 38): from the same regression, the F test of the lags of the
 * residual, F(p, n - K - p); the statistic is p F, chi2(p), or with
 * small the F itself. */
static int estat_bgodfrey(Cmd *c, int alt)
{
    const char *me = alt ? "durbinalt" : "bgodfrey";
    ED D; int rc = ed_load(c, me, &D, 1);                /* after aweights: of the residuals as they are (Stata's, run 40) */
    if(rc) return rc;
    if(c->ws->last_est->se_kind != SE_CLASSICAL){
        /* as Stata (198, run 37) */
        tea_err("estat %s: not allowed after robust or clustered standard errors\n", me); ed_free(&D); return 198; }
    int o_small = opt_present(c->options, "small");
    if(o_small && !alt){ tea_err("estat bgodfrey: small is not built in tea\n"); ed_free(&D); return 198; }
    if(alt && (opt_present(c->options, "robust") || opt_present(c->options, "force"))){
        tea_err("estat durbinalt: robust and force are not built in tea\n"); ed_free(&D); return 198; }
    int lags[24], nl = 0;
    rc = lag_list(c, me, lags, &nl);
    long *prev = NULL;
    if(!rc) rc = ts_prev(c, me, &D, &prev);
    if(rc){ ed_free(&D); return rc; }
    int nomiss0 = opt_present(c->options, "nomiss0");
    double chi2[24], pv[24], dfr_alt[24] = {0};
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
        if(n <= K1){ tea_err("estat %s: lags(%d): too few observations\n", me, p); rc = 2001; free(L); free(ok); break; }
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
        if(!alt){
            chi2[a] = tss > 0 ? n*(1.0 - rss/tss) : NAN;
            pv[a] = gsl_cdf_chisq_Q(chi2[a], p);
        } else {
            /* the same regression without the lags: its columns are the first K of Z, bar the constant, which is last */
            double *Z0 = malloc((size_t)n*(D.K > 0 ? D.K : 1)*sizeof(double));
            memcpy(Z0, Z, (size_t)n*D.ns*sizeof(double));
            if(D.has_cons) memcpy(Z0 + (size_t)D.ns*n, Z + (size_t)(K1 - 1)*n, (size_t)n*sizeof(double));
            double rss0, tss0; int rk0;
            aux_ols(Z0, y, n, D.K, D.has_cons, NULL, &rss0, &tss0, &rk0);
            free(Z0);
            long dfr = n - rk; int dfn = rk - rk0;
            double F = dfn > 0 && dfr > 0 ? ((rss0 - rss)/dfn)/(rss/dfr) : NAN;
            dfr_alt[a] = (double)dfr;
            if(o_small){ chi2[a] = F; pv[a] = gsl_cdf_fdist_Q(F, dfn, (double)dfr); }
            else { chi2[a] = dfn*F; pv[a] = gsl_cdf_chisq_Q(chi2[a], dfn); }
        }
        free(Z); free(y); free(L); free(ok);
    }
    if(!rc && !alt) lag_results(c, "Breusch-Godfrey LM test for autocorrelation", "no serial correlation", lags, chi2, pv, nl, &D);
    if(!rc && alt){
        lag_results(c, o_small ? "Durbin's alternative test for autocorrelation (F)" : "Durbin's alternative test for autocorrelation",
                    "no serial correlation", lags, chi2, pv, nl, &D);
        if(o_small){
            tea_mat_set("r(F)", 1, nl, chi2, NULL, NULL);
            tea_mat_set("r(df_r)", 1, nl, dfr_alt, NULL, NULL);
            tea_mat_drop("r(chi2)");
        }
    }
    free(prev); ed_free(&D);
    return rc;
}

static int estat_archlm(Cmd *c)
{
    ED D; int rc = ed_load(c, "archlm", &D, 1);
    if(rc) return rc;
    if(c->ws->last_est->se_kind != SE_CLASSICAL){
        /* as Stata (198, run 38) */
        tea_err("estat archlm: not allowed after robust or clustered standard errors\n"); ed_free(&D); return 198; }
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


/* ---- after ivregress 2sls (v1.6.115): firststage, endogenous, overid ----
 * y = Y b1 + X b2 + u, Y instrumented by Z (excluded) and X (the
 * exogenous regressors and the constant).  W = [Z X].
 *   firststage  each column of Y on W: R2, adjusted R2; the partial R2
 *               and the F of Z given X; the smallest eigenvalue of the
 *               matrix of Cragg and Donald (the F, with one column)
 *   endogenous  Q, the fall in the residual sum of squares of least
 *               squares of y on [Y X] when the first-stage residuals of
 *               Y are added.  Durbin: N Q / RSS, chi2(p).  Wu-Hausman:
 *               (Q/p) / ((RSS - Q)/(N - K - p)), F(p, N - K - p).
 *   overid      Sargan: N times the uncentered R2 of the 2SLS residuals
 *               on W, chi2(columns of Z less columns of Y).  Basmann:
 *               Sargan (N - columns of W)/(N - Sargan).
 * For the conventional covariance matrix; after robust or clustered
 * standard errors Stata gives other tests, which are not built. */
typedef struct {
    ED D;                  /* y, [Y X 1], the 2SLS residuals */
    int p;                 /* instrumented variables */
    int en[64];            /* their columns in D.X */
    int nz;                /* excluded instruments */
    double *Z;             /* N x nz */
    double *W; int Kw;     /* [Z X 1]: N x Kw */
    double *Xx; int Kx;    /* [X 1], the exogenous regressors: N x Kx */
} IVD;
static void iv_free(IVD *V){ free(V->Z); free(V->W); free(V->Xx); ed_free(&V->D); }
static int word_in(const char *list, const char *w)
{
    char buf[4000]; snprintf(buf, sizeof buf, "%s", list ? list : "");
    for(char *t = strtok(buf, " \t"); t; t = strtok(NULL, " \t")) if(!strcmp(t, w)) return 1;
    return 0;
}
/* robust_ok: the caller has Stata's test after vce(robust) (v1.6.116:
 * endogenous and overid, to its numbers of run 39) */
static int iv_load(Cmd *c, const char *what, IVD *V, int robust_ok)
{
    memset(V, 0, sizeof *V);
    int rc = ed_load_cmd(c, what, &V->D, 0, "ivregress");
    if(rc) return rc;
    ED *D = &V->D;
    int sk = c->ws->last_est->se_kind;
    if(sk == SE_CLUSTER && !strcmp(what, "overid")){
        /* Stata has no test of overidentifying restrictions after
         * clustered standard errors either, and says so with 498 (run 41) */
        tea_err("estat overid: no test of overidentifying restrictions after clustered standard errors\n");
        iv_free(V); return 498; }
    if(sk != SE_CLASSICAL && !(robust_ok && sk == SE_ROBUST) && !(robust_ok >= 2 && sk == SE_CLUSTER)){
        tea_err("estat %s: after %s standard errors Stata gives other tests; they are not built in tea\n", what,
                sk == SE_ROBUST ? "robust" : "clustered");
        iv_free(V); return 198; }
    const char *instd = mac_get(c->ip->rret, "e(instd)"), *excl = mac_get(c->ip->rret, "e(exclinst)");
    if(!instd || !excl || !instd[0] || !excl[0]){
        tea_err("estat %s: the lists of instrumented variables and of instruments are not there (fit the model again)\n", what);
        iv_free(V); return 301; }
    for(int j = 0; j < D->ns; j++) if(word_in(instd, D->names[j])){ if(V->p < 64) V->en[V->p++] = j; }
    if(V->p < 1){ tea_err("estat %s: no instrumented variable is among the regressors kept\n", what); iv_free(V); return 198; }
    char toks[64][64]; int nt = 0;
    { char buf[4000]; snprintf(buf, sizeof buf, "%s", excl);
      for(char *t = strtok(buf, " \t"); t; t = strtok(NULL, " \t")) if(nt < 64) snprintf(toks[nt++], 64, "%.63s", t); }
    V->nz = nt;
    V->Z = malloc((size_t)D->N*(nt > 0 ? nt : 1)*sizeof(double));
    for(int j = 0; j < nt && !rc; j++) rc = ed_column(c, what, toks[j], D, V->Z + (size_t)j*D->N, 0);
    if(rc){ iv_free(V); return rc; }
    int nxx = D->ns - V->p;
    V->Kx = nxx + D->has_cons; V->Kw = nt + V->Kx;
    V->Xx = malloc((size_t)D->N*(V->Kx > 0 ? V->Kx : 1)*sizeof(double));
    V->W  = malloc((size_t)D->N*V->Kw*sizeof(double));
    int q = 0;
    for(int j = 0; j < D->ns; j++){
        int isen = 0;
        for(int k = 0; k < V->p; k++) if(V->en[k] == j) isen = 1;
        if(!isen) memcpy(V->Xx + (size_t)(q++)*D->N, D->X + (size_t)j*D->N, (size_t)D->N*sizeof(double));
    }
    if(D->has_cons) for(long i = 0; i < D->N; i++) V->Xx[(size_t)q*D->N + i] = 1.0;
    memcpy(V->W, V->Z, (size_t)D->N*nt*sizeof(double));
    memcpy(V->W + (size_t)nt*D->N, V->Xx, (size_t)D->N*V->Kx*sizeof(double));
    return 0;
}

static double robust_wald(const double *A0, const double *y, long N, int K1, int p, const int *grp, int G);
static int *cluster_ids(Cmd *c, const char *what, const ED *D, int *G);
static int estat_firststage(Cmd *c)
{
    IVD V; int rc = iv_load(c, "firststage", &V, 2);
    if(rc) return rc;
    ED *D = &V.D; long N = D->N; int p = V.p;
    /* after clustered standard errors the F is the one robust to the
     * clusters, with clusters - 1 degrees of freedom below (Stata's of
     * run 42: 13.805629, F(3, 14)) */
    int clus = c->ws->last_est->se_kind == SE_CLUSTER, G = 0;
    int *grp = clus ? cluster_ids(c, "firststage", D, &G) : NULL;
    if(clus && !grp){ iv_free(&V); return 111; }
    int robust = c->ws->last_est->se_kind == SE_ROBUST || clus;
    double *E = malloc((size_t)N*p*sizeof(double)), *Yp = malloc((size_t)N*p*sizeof(double));
    double st[64*8]; int qz = 0; long dfr = 0;
    for(int k = 0; k < p; k++){
        const double *yk = D->X + (size_t)V.en[k]*N;
        double rf, tf, rr, tr; int kf, kr;
        aux_ols_res(V.W, yk, N, V.Kw, D->has_cons, NULL, &rf, &tf, &kf, E + (size_t)k*N);
        if(V.Kx > 0) aux_ols_res(V.Xx, yk, N, V.Kx, D->has_cons, NULL, &rr, &tr, &kr, Yp + (size_t)k*N);
        else { rr = tf; kr = 0; memcpy(Yp + (size_t)k*N, yk, (size_t)N*sizeof(double)); }
        qz = kf - kr; dfr = N - kf;
        double r2 = 1.0 - rf/tf, F = qz > 0 && dfr > 0 ? ((rr - rf)/qz)/(rf/dfr) : NAN;
        /* after vce(robust) the F is the robust one (v1.6.117, Stata's of run 40): the excluded instruments lead in W */
        if(robust) F = (qz == V.nz && kf == V.Kw) ? robust_wald(V.W, yk, N, V.Kw, V.nz, grp, G) : NAN;
        long dfF = clus ? G - 1 : dfr;
        st[k*8+0] = r2; st[k*8+1] = dfr > 0 ? 1.0 - (1.0 - r2)*(double)(N - D->has_cons)/dfr : NAN;
        st[k*8+2] = rr > 0 ? 1.0 - rf/rr : NAN; st[k*8+3] = F; st[k*8+4] = qz; st[k*8+5] = (double)dfF;
        st[k*8+6] = isnan(F) || dfF < 1 ? NAN : gsl_cdf_fdist_Q(F, qz, (double)dfF);
        st[k*8+7] = NAN;        /* Stata's matrix has an eighth column, missing in every case seen (runs 39 and 40) */
    }
    /* Cragg and Donald: the smallest eigenvalue of S^-1/2 (Yp'Yp - E'E) S^-1/2 / qz, S = E'E/dfr */
    double mineig = NAN;
    if(qz > 0 && dfr > 0 && !robust){
        double A[64*64], S[64*64];
        for(int a = 0; a < p; a++) for(int b = 0; b < p; b++){
            double ee = 0, yy = 0;
            for(long i = 0; i < N; i++){ ee += E[(size_t)a*N + i]*E[(size_t)b*N + i]; yy += Yp[(size_t)a*N + i]*Yp[(size_t)b*N + i]; }
            S[(size_t)b*p + a] = ee/dfr; A[(size_t)b*p + a] = (yy - ee)/qz;
        }
        if(LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'L', p, S, p) == 0){
            /* C = L^-1 A L^-T, by two triangular solves written out (small p) */
            double C[64*64];
            for(int b = 0; b < p; b++){                       /* M = L^-1 A, column by column */
                for(int a = 0; a < p; a++){
                    double v = A[(size_t)b*p + a];
                    for(int k = 0; k < a; k++) v -= S[(size_t)k*p + a]*C[(size_t)b*p + k];
                    C[(size_t)b*p + a] = v/S[(size_t)a*p + a];
                }
            }
            for(int a = 0; a < p; a++){                       /* then (M L^-T): row by row */
                for(int b = 0; b < p; b++){
                    double v = C[(size_t)b*p + a];
                    for(int k = 0; k < b; k++) v -= S[(size_t)k*p + b]*C[(size_t)k*p + a];
                    C[(size_t)b*p + a] = v/S[(size_t)b*p + b];
                }
            }
            double wv[64];
            for(int a = 0; a < p; a++) for(int b = 0; b < a; b++){ double m = 0.5*(C[(size_t)b*p + a] + C[(size_t)a*p + b]); C[(size_t)b*p + a] = C[(size_t)a*p + b] = m; }
            if(LAPACKE_dsyev(LAPACK_COL_MAJOR, 'N', 'L', p, C, p, wv) == 0) mineig = wv[0];
        }
    }
    if(!c->quiet){
        printf("\nFirst-stage regressions: each instrumented variable on the instruments\n\n");
        printf("             |            Adjusted     Partial\n");
        printf("    Variable |     R-sq.     R-sq.       R-sq.  %sF(%d,%ld)   Prob > F\n", robust ? "Robust " : "  ", qz, clus ? (long)G - 1 : dfr);
        printf("-------------+-------------------------------------------------------\n");
        for(int k = 0; k < p; k++)
            printf("%12.12s | %9.4f %9.4f   %9.4f  %9.4f     %6.4f\n", D->names[V.en[k]], st[k*8], st[k*8+1], st[k*8+2], st[k*8+3], st[k*8+6]);
        printf("-------------+-------------------------------------------------------\n");
        if(!robust){
            printf("Minimum eigenvalue statistic (Cragg-Donald) = %.4f\n", mineig);
            printf("(the critical values of Stock and Yogo are not shown)\n");
        }
    }
    char rn[64][33], cn[8][33] = { "rsq", "adjrsq", "pr2", "F", "df", "df_r", "pF", "c8" };
    for(int k = 0; k < p; k++) snprintf(rn[k], 33, "%s", D->names[V.en[k]]);
    if(!robust) rset(c, "r(mineig)", mineig); else rset(c, "r(df_r)", clus ? (double)(G - 1) : (double)dfr);
    tea_mat_set("r(singleresults)", p, 8, st, (const char (*)[33])rn, (const char (*)[33])cn);
    free(E); free(Yp); free(grp); iv_free(&V);
    return 0;
}

/* y on the K1 columns of A0 (N x K1): the Wald test that the first p
 * coefficients are 0, over p, with the covariance matrix robust to
 * heteroskedasticity (HC1: N/(N-K1)) or, with groups, to clusters
 * ((G/(G-1)) (N-1)/(N-K1)).  The columns are scaled to length 1 first;
 * the test does not change.  Returns NAN where it cannot be had. */
static double robust_wald(const double *A0, const double *y, long N, int K1, int p, const int *grp, int G)
{
    long dfd = N - K1;
    if(dfd < 1 || p < 1 || p > 64) return NAN;
    double *A = malloc((size_t)N*K1*sizeof(double)), *AtA = calloc((size_t)K1*K1, sizeof(double));
    double *b = calloc((size_t)K1, sizeof(double)), *M = calloc((size_t)K1*K1, sizeof(double)), *e = malloc((size_t)N*sizeof(double));
    double *Ay = calloc((size_t)K1, sizeof(double));
    double F = NAN;
    memcpy(A, A0, (size_t)N*K1*sizeof(double));
    for(int j = 0; j < K1; j++){
        double ss = 0;
        for(long i = 0; i < N; i++) ss += A[(size_t)j*N + i]*A[(size_t)j*N + i];
        ss = ss > 0 ? sqrt(ss) : 1.0;
        for(long i = 0; i < N; i++) A[(size_t)j*N + i] /= ss;
    }
    for(int a = 0; a < K1; a++) for(int b2 = 0; b2 <= a; b2++){
        double v = 0;
        for(long i = 0; i < N; i++) v += A[(size_t)a*N + i]*A[(size_t)b2*N + i];
        AtA[(size_t)b2*K1 + a] = AtA[(size_t)a*K1 + b2] = v;
    }
    if(LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'L', K1, AtA, K1) == 0 && LAPACKE_dpotri(LAPACK_COL_MAJOR, 'L', K1, AtA, K1) == 0){
        for(int a = 0; a < K1; a++) for(int b2 = 0; b2 < a; b2++) AtA[(size_t)a*K1 + b2] = AtA[(size_t)b2*K1 + a];
        for(int a = 0; a < K1; a++) for(long i = 0; i < N; i++) Ay[a] += A[(size_t)a*N + i]*y[i];
        for(int a = 0; a < K1; a++) for(int b2 = 0; b2 < K1; b2++) b[a] += AtA[(size_t)b2*K1 + a]*Ay[b2];
        for(long i = 0; i < N; i++){ double f = y[i]; for(int a = 0; a < K1; a++) f -= A[(size_t)a*N + i]*b[a]; e[i] = f; }
        double adj;
        if(grp && G > 1){
            double *S = calloc((size_t)G*K1, sizeof(double));
            for(long i = 0; i < N; i++) for(int a = 0; a < K1; a++) S[(size_t)grp[i]*K1 + a] += A[(size_t)a*N + i]*e[i];
            for(int g = 0; g < G; g++) for(int a = 0; a < K1; a++) for(int b2 = 0; b2 < K1; b2++)
                M[(size_t)b2*K1 + a] += S[(size_t)g*K1 + a]*S[(size_t)g*K1 + b2];
            free(S);
            adj = ((double)G/(G - 1))*((double)(N - 1)/(double)dfd);
        } else {
            for(int a = 0; a < K1; a++) for(int b2 = 0; b2 < K1; b2++){
                double v = 0;
                for(long i = 0; i < N; i++) v += A[(size_t)a*N + i]*A[(size_t)b2*N + i]*e[i]*e[i];
                M[(size_t)b2*K1 + a] = v;
            }
            adj = (double)N/(double)dfd;
        }
        double Vp[64*64], T1[64];
        for(int a = 0; a < p; a++) for(int b2 = 0; b2 < p; b2++){
            double v = 0;
            for(int k = 0; k < K1; k++){
                double w = 0;
                for(int l = 0; l < K1; l++) w += M[(size_t)l*K1 + k]*AtA[(size_t)b2*K1 + l];
                v += AtA[(size_t)k*K1 + a]*w;
            }
            Vp[(size_t)b2*p + a] = adj*v;
        }
        for(int a = 0; a < p; a++) T1[a] = b[a];
        if(LAPACKE_dposv(LAPACK_COL_MAJOR, 'L', p, 1, Vp, p, T1, p) == 0){
            double w = 0;
            for(int a = 0; a < p; a++) w += b[a]*T1[a];
            F = w/p;
        }
    }
    free(A); free(AtA); free(b); free(M); free(e); free(Ay);
    return F;
}
/* the clusters of the fit as numbers 0 .. G-1 over the rows of the sample; NULL if there are none */
static int *cluster_ids(Cmd *c, const char *what, const ED *D, int *G)
{
    Estimates *e = c->ws->last_est;
    *G = 0;
    if(e->se_kind != SE_CLUSTER || !e->cluster_var[0]) return NULL;
    int vi = var_find(c->f, e->cluster_var);
    if(vi < 0){ tea_err("estat %s: the cluster variable %s is not in the data\n", what, e->cluster_var); return NULL; }
    int *id = malloc((size_t)D->N*sizeof(int));
    Variable *v = &c->f->vars[vi];
    for(long i = 0; i < D->N; i++){
        int found = -1;
        for(long k = 0; k < i && found < 0; k++){
            if(v->type == VT_NUM ? v->num[D->row[k]] == v->num[D->row[i]] : !strcmp(v->str[D->row[k]], v->str[D->row[i]])) found = id[k];
        }
        id[i] = found >= 0 ? found : (*G)++;
    }
    return id;
}
/* After vce(robust) (v1.6.116, to Stata's numbers of run 39):
 *   the robust score test: the first-stage residuals less their
 *     regression on the regressors, times the least-squares residuals of
 *     y on the regressors; N less the residual sum of squares of 1 on
 *     those products; chi2(p)
 *   the robust regression F: y on the regressors and the first-stage
 *     residuals; the Wald test of the latter with the HC1 covariance
 *     matrix, over p; F(p, N - K - p) */
static int endog_robust(Cmd *c, IVD *V)
{
    ED *D = &V->D; long N = D->N; int p = V->p, K = D->K, K1 = K + p;
    double *Vr = malloc((size_t)N*p*sizeof(double)), *Gm = malloc((size_t)N*p*sizeof(double));
    double *ue = malloc((size_t)N*sizeof(double)), *one = malloc((size_t)N*sizeof(double));
    double r0, t0; int k0;
    aux_ols_res(D->X, D->y, N, K, D->has_cons, NULL, &r0, &t0, &k0, ue);
    for(int k = 0; k < p; k++){
        double rf, tf; int kf;
        aux_ols_res(V->W, D->X + (size_t)V->en[k]*N, N, V->Kw, D->has_cons, NULL, &rf, &tf, &kf, Vr + (size_t)k*N);
        aux_ols_res(D->X, Vr + (size_t)k*N, N, K, D->has_cons, NULL, &rf, &tf, &kf, Gm + (size_t)k*N);
        for(long i = 0; i < N; i++) Gm[(size_t)k*N + i] *= ue[i];
    }
    for(long i = 0; i < N; i++) one[i] = 1.0;
    double rs, ts; int kg;
    aux_ols(Gm, one, N, p, 0, NULL, &rs, &ts, &kg);
    double score = N - rs, ps = gsl_cdf_chisq_Q(score, kg);
    /* the regression with the first-stage residuals added; they are the leading columns */
    double *A = malloc((size_t)N*K1*sizeof(double));
    memcpy(A, Vr, (size_t)N*p*sizeof(double));
    memcpy(A + (size_t)p*N, D->X, (size_t)N*K*sizeof(double));
    int G = 0; int *grp = cluster_ids(c, "endogenous", D, &G);
    int clus = c->ws->last_est->se_kind == SE_CLUSTER;
    int rc = 0; long dfd = clus ? G - 1 : N - K1;
    double F = (clus && !grp) ? NAN : robust_wald(A, D->y, N, K1, p, grp, G);
    double pF = isnan(F) || dfd < 1 ? NAN : gsl_cdf_fdist_Q(F, p, (double)dfd);
    free(A); free(grp);
    if(isnan(F)){
        tea_err("estat endogenous: the regression with the first-stage residuals cannot be solved (the model is not identified)\n"); rc = 198; }
    if(!rc && clus){
        /* after clustered standard errors Stata leaves the regression F alone (run 40) */
        if(!c->quiet){
            printf("\nTest of endogeneity (robust to clusters in %s)\n  H0: the instrumented variables are exogenous\n\n", c->ws->last_est->cluster_var);
            printf("  Robust regression F(%d,%ld)  = %9.5g   (p = %6.4f)\n", p, dfd, F, pF);
        }
        rset(c, "r(df)", kg);
        rset(c, "r(regF)", F); rset(c, "r(p_regF)", pF); rset(c, "r(regFdf_n)", p); rset(c, "r(regFdf_d)", (double)dfd);
        free(Vr); free(Gm); free(ue); free(one);
        return 0;
    }
    if(!rc){
        if(!c->quiet){
            printf("\nTests of endogeneity (robust to heteroskedasticity)\n  H0: the instrumented variables are exogenous\n\n");
            printf("  Robust score chi2(%d)        = %9.5g   (p = %6.4f)\n", kg, score, ps);
            printf("  Robust regression F(%d,%ld)  = %9.5g   (p = %6.4f)\n", p, dfd, F, pF);
        }
        rset(c, "r(r_score)", score); rset(c, "r(p_r_score)", ps); rset(c, "r(df)", kg);
        rset(c, "r(regF)", F); rset(c, "r(p_regF)", pF); rset(c, "r(regFdf_n)", p); rset(c, "r(regFdf_d)", (double)dfd);
    }
    free(Vr); free(Gm); free(ue); free(one);
    return rc;
}
static int estat_endogenous(Cmd *c, const char *rest)
{
    for(const char *q = rest; *q; q++) if(!isspace((unsigned char)*q)){
        tea_err("estat endogenous: the test of some of the instrumented variables is not built; without a list it tests all\n"); return 198; }
    IVD V; int rc = iv_load(c, "endogenous", &V, 2);
    if(rc) return rc;
    ED *D = &V.D; long N = D->N; int p = V.p;
    if(c->ws->last_est->se_kind != SE_CLASSICAL){ rc = endog_robust(c, &V); iv_free(&V); return rc; }
    /* least squares of y on [Y X], then with the first-stage residuals added */
    int K1 = D->K + p;
    double *R = malloc((size_t)N*K1*sizeof(double));
    int q = 0;
    for(int j = 0; j < D->ns; j++) memcpy(R + (size_t)(q++)*N, D->X + (size_t)j*N, (size_t)N*sizeof(double));
    for(int k = 0; k < p; k++){
        double rf, tf; int kf;
        aux_ols_res(V.W, D->X + (size_t)V.en[k]*N, N, V.Kw, D->has_cons, NULL, &rf, &tf, &kf, R + (size_t)(q++)*N);
    }
    if(D->has_cons){ for(long i = 0; i < N; i++) R[(size_t)q*N + i] = 1.0; q++; }
    double rss_e, rss_u, t0; int k0, k1;
    aux_ols(D->X, D->y, N, D->K, D->has_cons, NULL, &rss_e, &t0, &k0);
    aux_ols(R, D->y, N, q, D->has_cons, NULL, &rss_u, &t0, &k1);
    free(R);
    int df = k1 - k0; long dfr = N - k1;
    if(df < 1 || dfr < 1){
        tea_err("estat endogenous: the first-stage residuals add nothing (the model is not identified), or no degrees of freedom are left\n");
        iv_free(&V); return 198; }
    double Q = rss_e - rss_u;
    double durbin = N*Q/rss_e, wu = (Q/df)/((rss_e - Q)/dfr);
    double pd = gsl_cdf_chisq_Q(durbin, df), pw = gsl_cdf_fdist_Q(wu, df, (double)dfr);
    if(!c->quiet){
        printf("\nTests of endogeneity\n  H0: the instrumented variables are exogenous\n\n");
        printf("  Durbin (score) chi2(%d)   = %9.5g   (p = %6.4f)\n", df, durbin, pd);
        printf("  Wu-Hausman F(%d,%ld)%*s= %9.5g   (p = %6.4f)\n", df, dfr, dfr < 10 ? 6 : (dfr < 100 ? 5 : 4), "", wu, pw);
    }
    rset(c, "r(durbin)", durbin); rset(c, "r(p_durbin)", pd); rset(c, "r(df)", df);
    rset(c, "r(wu)", wu); rset(c, "r(p_wu)", pw); rset(c, "r(wudf_r)", (double)dfr);
    iv_free(&V);
    return 0;
}

static int estat_overid(Cmd *c)
{
    IVD V; int rc = iv_load(c, "overid", &V, 1);
    if(rc) return rc;
    ED *D = &V.D; long N = D->N;
    double rw, tw; int kw;
    aux_ols(V.W, D->e, N, V.Kw, 0, NULL, &rw, &tw, &kw);
    int df = kw - D->K;                     /* instruments less regressors */
    if(df < 1){
        /* Stata's 498 (run 39); tea returned 0 with a note */
        tea_err("estat overid: no overidentifying restrictions (as many instruments as instrumented variables)\n");
        iv_free(&V); return 498; }
    if(c->ws->last_est->se_kind == SE_ROBUST){
        /* Wooldridge's score test, robust to heteroskedasticity: df of
         * the excluded instruments on the fitted instrumented variables
         * and the exogenous regressors; their residuals times the 2SLS
         * residuals; N less the residual sum of squares of 1 on those
         * products.  (It does not matter which df instruments.) */
        int p = V.p;
        double *Xh = malloc((size_t)N*D->K*sizeof(double)), *G = malloc((size_t)N*df*sizeof(double)), *one = malloc((size_t)N*sizeof(double));
        int q = 0;
        for(int k = 0; k < p; k++){
            double rf, tf; int kf; double *col = Xh + (size_t)(q++)*N;
            aux_ols_res(V.W, D->X + (size_t)V.en[k]*N, N, V.Kw, D->has_cons, NULL, &rf, &tf, &kf, col);
            for(long i = 0; i < N; i++) col[i] = D->X[(size_t)V.en[k]*N + i] - col[i];        /* fitted */
        }
        memcpy(Xh + (size_t)q*N, V.Xx, (size_t)N*V.Kx*sizeof(double));
        for(int j = 0; j < df; j++){
            double rf, tf; int kf;
            aux_ols_res(Xh, V.Z + (size_t)j*N, N, D->K, D->has_cons, NULL, &rf, &tf, &kf, G + (size_t)j*N);
            for(long i = 0; i < N; i++) G[(size_t)j*N + i] *= D->e[i];
        }
        for(long i = 0; i < N; i++) one[i] = 1.0;
        double rs, ts; int kg;
        aux_ols(G, one, N, df, 0, NULL, &rs, &ts, &kg);
        double score = N - rs, ps = gsl_cdf_chisq_Q(score, kg);
        free(Xh); free(G); free(one);
        if(!c->quiet){
            printf("\nTest of overidentifying restrictions (robust to heteroskedasticity)\n\n");
            printf("  Score chi2(%d) = %9.6g  (p = %6.4f)\n", kg, score, ps);
        }
        rset(c, "r(score)", score); rset(c, "r(p_score)", ps); rset(c, "r(df)", kg);
        iv_free(&V);
        return 0;
    }
    double sargan = N*(1.0 - rw/tw), basmann = sargan*(double)(N - kw)/(N - sargan);
    double ps = gsl_cdf_chisq_Q(sargan, df), pb = gsl_cdf_chisq_Q(basmann, df);
    if(!c->quiet){
        printf("\nTests of overidentifying restrictions\n\n");
        printf("  Sargan (score) chi2(%d) = %9.6g  (p = %6.4f)\n", df, sargan, ps);
        printf("  Basmann chi2(%d)        = %9.6g  (p = %6.4f)\n", df, basmann, pb);
    }
    rset(c, "r(score)", sargan); rset(c, "r(p_score)", ps);         /* Stata leaves Sargan's under both names */
    rset(c, "r(sargan)", sargan); rset(c, "r(p_sargan)", ps);
    rset(c, "r(basmann)", basmann); rset(c, "r(p_basmann)", pb); rset(c, "r(df)", df);
    iv_free(&V);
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
    if(IS("endogenous", 5)) return estat_endogenous(c, rb);
    if(!novars && (IS("firststage", 5) || IS("overid", 4))){
        tea_err("estat %s: takes no variables (got%s)\n", sub, rb); return 198; }
    if(IS("firststage", 5)) return estat_firststage(c);
    if(IS("overid", 4)) return estat_overid(c);
    if(!novars && (IS("vif", 3) || IS("ovtest", 3) || IS("dwatson", 3) || IS("bgodfrey", 3) || IS("durbinalt", 3) || IS("archlm", 4) || IS("imtest", 3)
                   || IS("summarize", 2) || IS("vce", 3))){
        tea_err("estat %s: takes no variables (got%s)\n", sub, rb); return 198; }
    if(IS("vif", 3)) return estat_vif(c);
    if(IS("ovtest", 3)) return estat_ovtest(c);
    if(IS("imtest", 3)) return estat_imtest(c);
    if(IS("dwatson", 3)) return estat_dwatson(c);
    if(IS("bgodfrey", 3)) return estat_bgodfrey(c, 0);
    if(IS("durbinalt", 3)) return estat_bgodfrey(c, 1);
    if(IS("archlm", 4)) return estat_archlm(c);
    if(IS("summarize", 2)) return estat_summarize(c);
    if(IS("vce", 3)) return estat_vce(c);
    #undef IS
    tea_err("estat %s: not available; tea has  estat ic, summarize, vce;\n"
            "        after regress: vif, hettest, ovtest, imtest, dwatson, bgodfrey, durbinalt, archlm;\n"
            "        after ivregress: firststage, endogenous, overid\n",
            sub[0] ? sub : "(nothing)");
    return 198;
}
