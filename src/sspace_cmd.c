/* tea — tiny econometric assistant
 * Copyright (C) 2026 Mico Mrkaic
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * sspace_cmd.c — the sspace subset (DESIGN_SSPACE.md Addendum A).
 *
 * sspace (s L.s ..., state [noerror]) ... (y s ... [, noerror noconstant]) ...
 *        [, constraints(#) covstate(identity|diagonal) covobs(diagonal)
 *           smstates(stub)]
 *
 * Time-invariant, stationary (Lyapunov + PD guard).  Identification
 * via the constraints subsystem.  Estimation/OIM/multistart: the
 * dfactor machinery.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <gsl/gsl_multimin.h>
#include <gsl/gsl_cdf.h>
#include <gsl/gsl_eigen.h>
#include <gsl/gsl_complex_math.h>
#include <gsl/gsl_errno.h>
#include "cmd.h"
#include "dataset.h"
#include "value.h"
#include "kalman.h"
#include "estimates.h"
#include "interp.h"
#include "expr.h"
#include "tsop.h"
#include <lapacke.h>

extern void store_coef_macros(Estimates *e, MacroKV **tbl);
extern int cns_build(Workspace *ws, const char *numlist, const char (*names)[33],
                     int K, double **Rout, double **rout, int *nc);
extern int cns_nullspace(const double *R, const double *r, int nc, int K,
                         double *theta_p, double **Nout, int *nfree);

static void tea_err(const char *fmt, ...){
    va_list ap; va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap);
}

#define SP_MAXS   8      /* state equations */
#define SP_MAXY   8      /* observation equations */
#define SP_MAXPAR 200

typedef struct {
    int ns, ny;
    char snames[SP_MAXS][33];
    int  serr[SP_MAXS];                 /* 1 unless noerror */
    int  ntr[SP_MAXS];                  /* # lagged states loaded */
    int  tr[SP_MAXS][SP_MAXS];          /* which state index each L.term hits */
    int  yi[SP_MAXY];
    int  yerr[SP_MAXY], ycons[SP_MAXY];
    int  nld[SP_MAXY];                  /* # states in obs eq */
    int  ld[SP_MAXY][SP_MAXS];
    int  covstate_diag;                 /* 0 identity (default), 1 diagonal */
    int  diffuse;                       /* 1: Pinf=I, no stationarity req */
    int  scons[SP_MAXS], i_sc[SP_MAXS], nscons;   /* a constant in a state equation (v1.6.109) */
    /* parameter layout (mean/constrainable first):
     * obs-eq state coefs | obs constants | state transition coefs
     * then variances: state (if diag & err) then obs (if err) */
    int Km, nvar_s, nvar_y;
    int i_ld[SP_MAXY][SP_MAXS];
    int i_c[SP_MAXY];
    int i_tr[SP_MAXS][SP_MAXS];
    int v_s[SP_MAXS], v_y[SP_MAXY];     /* psi index offsets (into var tail), -1 */
    /* Constraints on the variances (v1.6.112).  Variance i has the log
     * standard deviation vbase[i] + x[nfree + vslot[i]], or vbase[i] alone
     * where vslot[i] is -1 (fixed at a number).  Two variances tied by a
     * ratio share a slot.  Without constraints vslot[i] = i, vbase[i] = 0. */
    int  vslot[SP_MAXPAR]; double vbase[SP_MAXPAR]; int nvo;
    /* constraints reparam */
    double *tp, *Nb; int nfree, ncns;
    /* data */
    const double *y;  long Tn;
} SpSpec;

static int sp_state_idx(const SpSpec *sp, const char *nm){
    for(int i = 0; i < sp->ns; i++)
        if(!strcmp(sp->snames[i], nm)) return i;
    return -1;
}

/* The constants of the state equations (v1.6.109; until then a state
 * equation of the covariance form had none, with or without noconstant,
 * where Stata's has one unless noconstant).  As in the error form: the
 * states are a path without error, d(t) = c + T d(t-1), and a remainder
 * that the filter is run on; each observation less Z d(t).  The path
 * starts at d1: the mean of the part of the states that is stable, 0
 * along the directions that start diffuse (ss_start_roots). */
static int ss_start_roots(int m, int force_diffuse, const double *T, const double *R, int r, double *Pst, double *Pinf,
                    const double *cvec, double *d1);
static double sp_varval(const SpSpec *sp, const gsl_vector *x, int vi)
{
    return exp(2.0*(sp->vbase[vi] + (sp->vslot[vi] >= 0 ? gsl_vector_get(x, (size_t)(sp->nfree + sp->vslot[vi])) : 0.0)));
}
static int sp_detpath(int m, int ny, long Tn, const double *Z, const double *T, const double *cvec,
                      const double *d1, double *w, double *dpath)
{
    double d[SP_MAXS], dn[SP_MAXS];
    for(int i = 0; i < m; i++){ if(!isfinite(d1[i])) return 1; d[i] = d1[i]; }
    for(long t = 0; t < Tn; t++){
        if(dpath) memcpy(dpath + (size_t)t*m, d, (size_t)m*sizeof(double));
        for(int e = 0; e < ny; e++){
            if(isnan(w[(size_t)e*Tn + t])) continue;
            double v = 0;
            for(int j = 0; j < m; j++) v += Z[(size_t)j*ny + e]*d[j];
            w[(size_t)e*Tn + t] -= v;
        }
        for(int i = 0; i < m; i++){
            double v = cvec[i];
            for(int j = 0; j < m; j++) v += T[(size_t)j*m + i]*d[j];
            dn[i] = v;
        }
        memcpy(d, dn, (size_t)m*sizeof(double));
    }
    return 0;
}
/* The coefficients under Stata's names (v1.6.110): _b[lev:L.lev],
 * _b[lev:_cons], _b[flow:lev], _b[lev:e.lev], and for the variances of
 * the covariance form _b[/state:var(lev)] and _b[/observable:var(flow)].
 * The names tea has had, _b[lev_Llev] and the like, stay. */
static void sp_alias(MacroKV **tbl, const char *eq, const char *par, double b, double var)
{
    char key[120], val[40];
    snprintf(key, sizeof key, "_b[%s:%s]", eq, par); snprintf(val, sizeof val, "%.17g", b);
    mac_set(tbl, key, val);
    snprintf(key, sizeof key, "_se[%s:%s]", eq, par); snprintf(val, sizeof val, "%.17g", var > 0 ? sqrt(var) : 0.0);
    mac_set(tbl, key, val);
}
static void sp_alias_model(MacroKV **tbl, char (*mnames)[33], int Km, const double *b, const double *V, int ldV)
{
    for(int i = 0; i < Km; i++){
        const char *br = strchr(mnames[i], ']');
        if(mnames[i][0] != '[' || !br) continue;
        char eq[34];
        snprintf(eq, sizeof eq, "%.*s", (int)(br - mnames[i] - 1), mnames[i] + 1);
        sp_alias(tbl, eq, br + 1, b[i], V[(size_t)i*ldV + i]);
    }
}
static double sp_negll(const gsl_vector *x, void *params)
{
    SpSpec *sp = params;
    int m = sp->ns, ny = sp->ny;
    double th[SP_MAXPAR];
    for(int i = 0; i < sp->Km; i++) th[i] = sp->tp[i];
    for(int j = 0; j < sp->nfree; j++){
        double pj = gsl_vector_get(x, j);
        for(int i = 0; i < sp->Km; i++) th[i] += sp->Nb[(size_t)j*sp->Km + i]*pj;
    }
    double Z[SP_MAXY*SP_MAXS] = {0}, T[SP_MAXS*SP_MAXS] = {0};
    double R[SP_MAXS*SP_MAXS] = {0}, Q[SP_MAXS*SP_MAXS] = {0};
    double Hd[SP_MAXY] = {0};
    double a1[SP_MAXS] = {0}, Pst[SP_MAXS*SP_MAXS], Pinf[SP_MAXS*SP_MAXS] = {0};
    double RQR[SP_MAXS*SP_MAXS] = {0};
    for(int e = 0; e < ny; e++)
        for(int j = 0; j < sp->nld[e]; j++)
            Z[(size_t)sp->ld[e][j]*ny + e] = th[sp->i_ld[e][j]];
    for(int s = 0; s < m; s++)
        for(int j = 0; j < sp->ntr[s]; j++)
            T[(size_t)sp->tr[s][j]*m + s] = th[sp->i_tr[s][j]];
    int r = 0;
    for(int s = 0; s < m; s++) if(sp->serr[s]){
        R[(size_t)r*m + s] = 1.0;
        double q = sp->covstate_diag ? sp_varval(sp, x, sp->v_s[s]) : 1.0;
        Q[(size_t)r*(r+1) + 0] = 0;      /* placeholder; set below with true r */
        RQR[(size_t)s*m + s] = q;
        r++;
    }
    /* Q as r x r diagonal */
    {
        int rr = 0;
        memset(Q, 0, sizeof Q);
        for(int s = 0; s < m; s++) if(sp->serr[s]){
            double q = sp->covstate_diag ? sp_varval(sp, x, sp->v_s[s]) : 1.0;
            Q[(size_t)rr*r + rr] = q;
            rr++;
        }
    }
    for(int e = 0; e < ny; e++)
        Hd[e] = sp->yerr[e] ? sp_varval(sp, x, sp->v_y[e]) : 0.0;
    /* The start (v1.6.109: as in the error form, and as in Stata).  Where
     * the transition has all its roots inside the circle, the stationary
     * covariance; where some are on it or outside, those directions start
     * diffuse and the rest at their stationary covariance.  Until 1.6.108
     * such a model needed the option diffuse, and without it every value
     * of the likelihood was refused: the command printed a table of its
     * starting values, a log likelihood of -1e30 and returned 0.  The
     * option still makes every state diffuse. */
    double cvec[SP_MAXS] = {0}, d1[SP_MAXS] = {0};
    for(int s = 0; s < m; s++) cvec[s] = sp->scons[s] ? th[sp->i_sc[s]] : 0.0;
    {
        double Rs[SP_MAXS*SP_MAXS] = {0};
        int rr = 0;
        for(int s = 0; s < m; s++) if(sp->serr[s]){ Rs[(size_t)rr*m + s] = sqrt(RQR[(size_t)s*m + s]); rr++; }
        int kd = ss_start_roots(m, sp->diffuse, T, Rs, r, Pst, Pinf, sp->nscons ? cvec : NULL, d1);
        if(kd < 0) return 1e30;
        if(kd == 0){
            double Pchk[SP_MAXS*SP_MAXS];
            memcpy(Pchk, Pst, (size_t)m*m*sizeof(double));
            for(int i = 0; i < m; i++) Pchk[(size_t)i*m + i] += 1e-10;
            if(LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', m, Pchk, m) != 0) return 1e30;
        }
    }
    SSModel M = { m, ny, r > 0 ? r : 1, Z, Hd, T, R, Q, a1, Pst, Pinf };
    long Tn = sp->Tn;
    double *w = malloc((size_t)ny*Tn*sizeof(double));
    for(int e = 0; e < ny; e++){
        double mu = sp->ycons[e] ? th[sp->i_c[e]] : 0.0;
        for(long t = 0; t < Tn; t++){
            double v = sp->y[(size_t)e*Tn + t];
            w[(size_t)e*Tn + t] = isnan(v) ? NAN : v - mu;
        }
    }
    if(sp->nscons && sp_detpath(m, ny, Tn, Z, T, cvec, d1, w, NULL)){ free(w); return 1e30; }
    long nsteps = 0, nval = 0;
    for(long q = 0; q < (long)ny*Tn; q++) if(!isnan(w[q])) nval++;
    double ll = ss_loglik(&M, w, Tn, NULL, &nsteps);
    free(w);
    if(!isfinite(ll)) return 1e30;
    /* as in the error form: an observation with no variance at all is
     * left out by the filter, and what is left is not this model's
     * likelihood (until 1.6.108 a model with no error anywhere printed a
     * log likelihood of 0 and returned 0) */
    if(nsteps < nval) return 1e30;
    return -ll;
}
static void sp_negll_df(const gsl_vector *x, void *params, gsl_vector *g)
{
    double h = 1e-5;
    gsl_vector *xp = gsl_vector_alloc(x->size);
    for(size_t i = 0; i < x->size; i++){
        gsl_vector_memcpy(xp, x);
        gsl_vector_set(xp, i, gsl_vector_get(x, i)+h);
        double fp = sp_negll(xp, params);
        gsl_vector_set(xp, i, gsl_vector_get(x, i)-h);
        double fm = sp_negll(xp, params);
        gsl_vector_set(g, i, (fp-fm)/(2*h));
    }
    gsl_vector_free(xp);
}
static void sp_negll_fdf(const gsl_vector *x, void *params, double *f, gsl_vector *g)
{ *f = sp_negll(x, params); sp_negll_df(x, params, g); }

static void sp_theta_to_psi(const SpSpec *sp, const double *th, double *psi)
{
    for(int j = 0; j < sp->nfree; j++){
        double s = 0;
        for(int i = 0; i < sp->Km; i++)
            s += sp->Nb[(size_t)j*sp->Km + i]*(th[i] - sp->tp[i]);
        psi[j] = s;
    }
}


/* ======================================================================
 * The error form (v1.6.106).
 *
 *   sspace (s1 L.s1 L.s2 e.s1, state noconstant)
 *          (s2 L.s1, state noconstant)
 *          (y s1 s2 L.y x1 x2 e.y, noconstant)
 *          [if] [in] [, constraints(numlist) covstate(identity) diffuse]
 *
 * An equation's error is written in it, e.NAME, and has a coefficient:
 * the errors themselves are independent with variance 1
 * (covstate(identity), covobs(identity)), so the coefficient is a
 * standard deviation, and its sign is not identified.  An equation
 * without an e. term has no error.  An equation has a constant unless
 * noconstant, a state equation too.  The observation equations take
 * variables beside the states: regressors, with time-series operators,
 * so also lags of the dependent variable.
 *
 * Every coefficient, those of the errors too, is a parameter that a
 * constraint can fix or tie to another.
 *
 * The states start at their stationary distribution where the roots of
 * the transition matrix are inside the unit circle and diffuse (exact,
 * Koopman and Durbin) where they are not: see em_start.  `diffuse'
 * makes every state start diffuse.
 *
 * The log likelihood is the one Stata reports (checked on thirty models
 * of a multivariate filter: twelve digits).
 * ====================================================================== */
#define EM_X 24
typedef struct {
    int ns, ny;
    char snames[SP_MAXS][33];
    int ntr[SP_MAXS], tr[SP_MAXS][SP_MAXS], i_tr[SP_MAXS][SP_MAXS];
    int serr[SP_MAXS], i_se[SP_MAXS];
    int scons[SP_MAXS], i_sc[SP_MAXS];      /* a constant in a state equation (v1.6.108) */
    int nscons;
    int nsx[SP_MAXS], i_sx[SP_MAXS][EM_X];  /* variables in a state equation (v1.6.111) */
    char sxtok[SP_MAXS][EM_X][40];
    double *sxdat[SP_MAXS][EM_X];           /* Tn values each */
    double sxbar[SP_MAXS][EM_X];            /* the mean of each over the sample */
    int nsxtot;
    int yi[SP_MAXY];
    int nld[SP_MAXY], ld[SP_MAXY][SP_MAXS], i_ld[SP_MAXY][SP_MAXS];
    int nx[SP_MAXY], i_x[SP_MAXY][EM_X];
    char xtok[SP_MAXY][EM_X][40];
    double *xdat[SP_MAXY][EM_X];            /* Tn values each */
    int ycons[SP_MAXY], i_c[SP_MAXY];
    int yerr[SP_MAXY], i_ye[SP_MAXY];
    int Km;
    double *tp, *Nb; int nfree, ncns;
    double us[SP_MAXPAR];                   /* the scale of each free direction */
    int force_diffuse;
    long Tn; double *y;                     /* ny*Tn, NAN where there is no observation */
} EmSpec;

/* the system matrices at the parameters th; returns r, the number of errors of the states */
static int em_system(const EmSpec *sp, const double *th, double *Z, double *T, double *R, double *Q, double *Hd)
{
    int m = sp->ns, ny = sp->ny;
    memset(Z, 0, (size_t)SP_MAXY*SP_MAXS*sizeof(double));
    memset(T, 0, (size_t)SP_MAXS*SP_MAXS*sizeof(double));
    memset(R, 0, (size_t)SP_MAXS*SP_MAXS*sizeof(double));
    memset(Q, 0, (size_t)SP_MAXS*SP_MAXS*sizeof(double));
    for(int e = 0; e < ny; e++){
        for(int j = 0; j < sp->nld[e]; j++) Z[(size_t)sp->ld[e][j]*ny + e] = th[sp->i_ld[e][j]];
        Hd[e] = sp->yerr[e] ? th[sp->i_ye[e]]*th[sp->i_ye[e]] : 0.0;
    }
    for(int s = 0; s < m; s++)
        for(int j = 0; j < sp->ntr[s]; j++) T[(size_t)sp->tr[s][j]*m + s] = th[sp->i_tr[s][j]];
    int r = 0;
    for(int s = 0; s < m; s++) if(sp->serr[s]){ R[(size_t)r*m + s] = th[sp->i_se[s]]; r++; }
    if(r == 0) r = 1;                       /* no error at all: one column of zeros */
    for(int k = 0; k < r; k++) Q[(size_t)k*r + k] = 1.0;
    return r;
}
/* How the states start.
 *
 * The roots of the transition matrix T are either inside the unit
 * circle (stable) or not.  The space of the states splits accordingly
 * into two subspaces that T maps into themselves: the one that belongs
 * to the stable roots and the one that belongs to the others.  With
 * orthonormal N spanning the second and S spanning the first,
 *
 *     state = N a + S b,
 *
 * b follows a stable autoregression of its own, and starts at its
 * stationary distribution, with variance V (a Lyapunov equation); a
 * starts diffuse.  So
 *
 *     Pinf = N N'        Pstar = S V S'
 *
 * All roots stable: Pinf = 0 and Pstar is the stationary variance of
 * the states.  None stable: Pinf = I.  A covariance between a and b at
 * the start has no effect on a diffuse likelihood, and is left at 0.
 *
 * The two subspaces are null spaces: of the product of (T - root) over
 * the stable roots, and of the same product over the others.  A root
 * within 1e-6 of the unit circle counts as on it and is put there: two
 * unit roots in one block (a trend with a slope) are computed only to
 * the square root of the rounding error.
 *
 * Returns the number of diffuse directions, or -1 if the start cannot
 * be computed.  (Until v1.6.106 a model with roots of both kinds was
 * refused.) */
static void em_polymat(const double *T, int m, const double *re, const double *im, const int *take, double *M)
{
    double A[SP_MAXS*SP_MAXS], B[SP_MAXS*SP_MAXS], T2[SP_MAXS*SP_MAXS];
    memset(M, 0, (size_t)m*m*sizeof(double));
    for(int i = 0; i < m; i++) M[(size_t)i*m + i] = 1.0;
    cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, m, m, m, 1.0, T, m, T, m, 0.0, T2, m);
    for(int e = 0; e < m; e++){
        if(!take[e]) continue;
        if(im[e] < 0) continue;                    /* the conjugate of a root taken with its pair */
        if(im[e] == 0){
            memcpy(A, T, (size_t)m*m*sizeof(double));
            for(int i = 0; i < m; i++) A[(size_t)i*m + i] -= re[e];
        } else {
            double mod2 = re[e]*re[e] + im[e]*im[e];
            for(int q = 0; q < m*m; q++) A[q] = T2[q] - 2.0*re[e]*T[q];
            for(int i = 0; i < m; i++) A[(size_t)i*m + i] += mod2;
        }
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, m, m, m, 1.0, M, m, A, m, 0.0, B, m);
        memcpy(M, B, (size_t)m*m*sizeof(double));
    }
}
/* the last `dim' right singular vectors of M: a basis of its null space when that has dimension dim */
static int em_nullbasis(const double *M, int m, int dim, double *basis)
{
    double A[SP_MAXS*SP_MAXS], sv[SP_MAXS], U[SP_MAXS*SP_MAXS], VT[SP_MAXS*SP_MAXS];
    memcpy(A, M, (size_t)m*m*sizeof(double));
    if(LAPACKE_dgesdd(LAPACK_COL_MAJOR, 'A', m, m, A, m, sv, U, m, VT, m) != 0) return -1;
    for(int j = 0; j < dim; j++)
        for(int i = 0; i < m; i++) basis[(size_t)j*m + i] = VT[(size_t)i*m + (m - dim + j)];
    return 0;
}
static int ss_start_roots(int m, int force_diffuse, const double *T, const double *R, int r, double *Pst, double *Pinf,
                    const double *cvec, double *d1)
{
    memset(Pinf, 0, (size_t)m*m*sizeof(double));
    memset(Pst, 0, (size_t)m*m*sizeof(double));
    /* d1: where the part of the states that the constants of the state
     * equations make starts (see em_detpath).  Along the diffuse
     * directions any start will do, and 0 is taken; the stable part
     * starts at its mean. */
    if(d1) memset(d1, 0, (size_t)m*sizeof(double));
    if(force_diffuse){
        for(int i = 0; i < m; i++) Pinf[(size_t)i*m + i] = 1.0;
        return m;
    }
    double re[SP_MAXS], im[SP_MAXS]; int uni[SP_MAXS], stab[SP_MAXS], k = 0;
    {
        gsl_matrix *A = gsl_matrix_alloc((size_t)m, (size_t)m);
        for(int i = 0; i < m; i++) for(int j = 0; j < m; j++) gsl_matrix_set(A, (size_t)i, (size_t)j, T[(size_t)j*m + i]);
        gsl_vector_complex *ev = gsl_vector_complex_alloc((size_t)m);
        gsl_eigen_nonsymm_workspace *wk = gsl_eigen_nonsymm_alloc((size_t)m);
        gsl_error_handler_t *oldh = gsl_set_error_handler_off();
        int st = gsl_eigen_nonsymm(A, ev, wk);
        gsl_set_error_handler(oldh);
        if(!st) for(int i = 0; i < m; i++){
            gsl_complex z = gsl_vector_complex_get(ev, (size_t)i);
            re[i] = GSL_REAL(z); im[i] = GSL_IMAG(z);
        }
        gsl_eigen_nonsymm_free(wk); gsl_vector_complex_free(ev); gsl_matrix_free(A);
        if(st) return -1;
    }
    for(int i = 0; i < m; i++){
        double mod = hypot(re[i], im[i]);
        if(!isfinite(mod)) return -1;
        uni[i] = mod >= 1.0 - 1e-6;
        stab[i] = !uni[i];
        if(uni[i]){
            k++;
            if(mod <= 1.0 + 1e-6){                  /* on the circle: put it there */
                if(fabs(im[i]) < 1e-6){ re[i] = re[i] < 0 ? -1.0 : 1.0; im[i] = 0.0; }
                else { re[i] /= mod; im[i] /= mod; }
            } else if(fabs(im[i]) < 1e-12) im[i] = 0.0;
        } else if(fabs(im[i]) < 1e-12) im[i] = 0.0;
    }
    /* a pair of conjugates must be whole: both of them, or neither, has an imaginary part */
    { int np = 0, nn = 0;
      for(int i = 0; i < m; i++){ if(im[i] > 0) np++; else if(im[i] < 0) nn++; }
      if(np != nn) return -1; }
    if(k == m){
        for(int i = 0; i < m; i++) Pinf[(size_t)i*m + i] = 1.0;
        return m;
    }
    double RQR[SP_MAXS*SP_MAXS] = {0};
    for(int a = 0; a < m; a++) for(int b = 0; b < m; b++){
        double v = 0;
        for(int q = 0; q < r; q++) v += R[(size_t)q*m + a]*R[(size_t)q*m + b];
        RQR[(size_t)b*m + a] = v;
    }
    if(k == 0){
        if(ss_lyapunov(T, RQR, m, Pst)) return -1;
        for(int i = 0; i < m*m; i++) if(!isfinite(Pst[i]) || fabs(Pst[i]) > 1e12) return -1;
        if(d1 && cvec){                             /* the mean: (I - T) d1 = c */
            double A[SP_MAXS*SP_MAXS]; int ip[SP_MAXS];
            for(int q = 0; q < m*m; q++) A[q] = -T[q];
            for(int i = 0; i < m; i++){ A[(size_t)i*m + i] += 1.0; d1[i] = cvec[i]; }
            if(LAPACKE_dgesv(LAPACK_COL_MAJOR, m, 1, A, m, ip, d1, m) != 0) return -1;
        }
        return 0;
    }
    /* roots of both kinds */
    int ms = m - k;
    double Mu[SP_MAXS*SP_MAXS], Ms[SP_MAXS*SP_MAXS];
    double W[SP_MAXS*SP_MAXS], Wi[SP_MAXS*SP_MAXS];
    em_polymat(T, m, re, im, uni, Mu);              /* its null space: where the roots on the circle act */
    em_polymat(T, m, re, im, stab, Ms);             /* its null space: where the stable roots act */
    if(em_nullbasis(Mu, m, k, W)) return -1;                    /* N: the first k columns of W */
    if(em_nullbasis(Ms, m, ms, W + (size_t)k*m)) return -1;     /* S: the rest */
    {
        double Wc[SP_MAXS*SP_MAXS]; int ip[SP_MAXS];
        memcpy(Wc, W, (size_t)m*m*sizeof(double));
        memset(Wi, 0, (size_t)m*m*sizeof(double));
        for(int i = 0; i < m; i++) Wi[(size_t)i*m + i] = 1.0;
        if(LAPACKE_dgesv(LAPACK_COL_MAJOR, m, m, Wc, m, ip, Wi, m) != 0) return -1;
    }
    /* b's autoregression: the lower right block of W^-1 T W, and of W^-1 RR' W^-T */
    double TW[SP_MAXS*SP_MAXS], Aw[SP_MAXS*SP_MAXS], GW[SP_MAXS*SP_MAXS], Sw[SP_MAXS*SP_MAXS];
    cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, m, m, m, 1.0, T, m, W, m, 0.0, TW, m);
    cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, m, m, m, 1.0, Wi, m, TW, m, 0.0, Aw, m);
    cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, m, m, m, 1.0, Wi, m, RQR, m, 0.0, GW, m);
    cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, m, m, m, 1.0, GW, m, Wi, m, 0.0, Sw, m);
    double A22[SP_MAXS*SP_MAXS], S22[SP_MAXS*SP_MAXS], V22[SP_MAXS*SP_MAXS];
    for(int a = 0; a < ms; a++) for(int b = 0; b < ms; b++){
        A22[(size_t)b*ms + a] = Aw[(size_t)(k + b)*m + (k + a)];
        S22[(size_t)b*ms + a] = 0.5*(Sw[(size_t)(k + b)*m + (k + a)] + Sw[(size_t)(k + a)*m + (k + b)]);
    }
    if(ss_lyapunov(A22, S22, ms, V22)) return -1;
    for(int i = 0; i < ms*ms; i++) if(!isfinite(V22[i]) || fabs(V22[i]) > 1e12) return -1;
    if(d1 && cvec){
        /* the mean of b: (I - A22) mu = (W^-1 c)_2;  d1 = S mu */
        double B[SP_MAXS*SP_MAXS], mu[SP_MAXS]; int ip[SP_MAXS];
        for(int a = 0; a < ms; a++){
            double v = 0;
            for(int j = 0; j < m; j++) v += Wi[(size_t)j*m + (k + a)]*cvec[j];
            mu[a] = v;
            for(int b = 0; b < ms; b++) B[(size_t)b*ms + a] = (a == b) - A22[(size_t)b*ms + a];
        }
        if(LAPACKE_dgesv(LAPACK_COL_MAJOR, ms, 1, B, ms, ip, mu, ms) != 0) return -1;
        for(int i = 0; i < m; i++){
            double v = 0;
            for(int a = 0; a < ms; a++) v += W[(size_t)(k + a)*m + i]*mu[a];
            d1[i] = v;
        }
    }
    /* Pstar = S V S',  Pinf = N N' */
    {
        const double *Sb = W + (size_t)k*m;
        double SV[SP_MAXS*SP_MAXS];
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, m, ms, ms, 1.0, Sb, m, V22, ms, 0.0, SV, m);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, m, m, ms, 1.0, SV, m, Sb, m, 0.0, Pst, m);
        cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, m, m, k, 1.0, W, m, W, m, 0.0, Pinf, m);
        for(int a = 0; a < m; a++) for(int b = a + 1; b < m; b++){
            double v = 0.5*(Pst[(size_t)b*m + a] + Pst[(size_t)a*m + b]); Pst[(size_t)b*m + a] = Pst[(size_t)a*m + b] = v;
            v = 0.5*(Pinf[(size_t)b*m + a] + Pinf[(size_t)a*m + b]); Pinf[(size_t)b*m + a] = Pinf[(size_t)a*m + b] = v;
        }
        /* clean the rounding of a subspace that lies along the axes */
        for(int q = 0; q < m*m; q++){ if(fabs(Pinf[q]) < 1e-13) Pinf[q] = 0.0; else if(fabs(Pinf[q] - 1.0) < 1e-13) Pinf[q] = 1.0; }
    }
    return k;
}
static int em_start(const EmSpec *sp, const double *T, const double *R, int r, double *Pst, double *Pinf,
                    const double *cvec, double *d1)
{
    return ss_start_roots(sp->ns, sp->force_diffuse, T, R, r, Pst, Pinf, cvec, d1);
}
static void em_theta(const EmSpec *sp, const double *u, double *th)
{
    for(int i = 0; i < sp->Km; i++) th[i] = sp->tp[i];
    for(int j = 0; j < sp->nfree; j++){
        double pj = u[j]*sp->us[j];
        for(int i = 0; i < sp->Km; i++) th[i] += sp->Nb[(size_t)j*sp->Km + i]*pj;
    }
}
/* the observations less constants and regressors */
static void em_adjust(const EmSpec *sp, const double *th, double *w)
{
    long Tn = sp->Tn;
    for(int e = 0; e < sp->ny; e++){
        double mu = sp->ycons[e] ? th[sp->i_c[e]] : 0.0;
        for(long t = 0; t < Tn; t++){
            double v = sp->y[(size_t)e*Tn + t];
            if(isnan(v)){ w[(size_t)e*Tn + t] = NAN; continue; }
            v -= mu;
            for(int j = 0; j < sp->nx[e]; j++) v -= th[sp->i_x[e][j]]*sp->xdat[e][j][t];
            w[(size_t)e*Tn + t] = v;
        }
    }
}
/* The constants of the state equations.  With them
 *
 *     state(t) = c + T state(t-1) + errors,
 *
 * and the states are a path d(t) that has no error in it, d(t) = c +
 * T d(t-1) from d(1), and a remainder that follows the same equations
 * without constants.  The filter is run on the remainder: each
 * observation less Z d(t).  dpath, when given, receives d(t), Tn x m,
 * to be added to the states that predict reports. */
/* What the constant and the variables of each state equation add to
 * the state in period t (v1.6.111: the variables; state(t) = T state(t-1)
 * + c + G x(t) + R e(t)). */
static void em_cvec(const EmSpec *sp, const double *th, long t, double *cvec)
{
    for(int s = 0; s < sp->ns; s++){
        double v = sp->scons[s] ? th[sp->i_sc[s]] : 0.0;
        for(int j = 0; j < sp->nsx[s]; j++) v += th[sp->i_sx[s][j]]*(t < 0 ? sp->sxbar[s][j] : sp->sxdat[s][j][t]);
        cvec[s] = v;
    }
}
/* The path without error.  Without variables in the state equations
 * d(1) = d1, the mean of the stable part of the state.  With them
 * (v1.6.112, Stata's start, found from run 35): d1 is the mean the
 * state would have were the variables at their means over the sample;
 * that is the state of the period before the sample, and d(1) = c(1) +
 * T d1.  (1.6.111 took the variables at their first values and no
 * step.)  Then d(t) = c(t) + T d(t-1). */
static void em_detpath(const EmSpec *sp, const double *th, const double *Z, const double *T, const double *d1,
                       double *w, double *dpath)
{
    double cvec[SP_MAXS];
    int m = sp->ns, ny = sp->ny; long Tn = sp->Tn;
    double d[SP_MAXS], dn[SP_MAXS];
    memcpy(d, d1, (size_t)m*sizeof(double));
    if(sp->nsxtot){
        em_cvec(sp, th, 0, cvec);
        for(int i = 0; i < m; i++){
            double v = cvec[i];
            for(int j = 0; j < m; j++) v += T[(size_t)j*m + i]*d1[j];
            d[i] = v;
        }
    }
    for(long t = 0; t < Tn; t++){
        if(dpath) memcpy(dpath + (size_t)t*m, d, (size_t)m*sizeof(double));
        for(int e = 0; e < ny; e++){
            if(isnan(w[(size_t)e*Tn + t])) continue;
            double v = 0;
            for(int j = 0; j < m; j++) v += Z[(size_t)j*ny + e]*d[j];
            w[(size_t)e*Tn + t] -= v;
        }
        if(t + 1 < Tn) em_cvec(sp, th, t + 1, cvec);
        for(int i = 0; i < m; i++){
            double v = cvec[i];
            for(int j = 0; j < m; j++) v += T[(size_t)j*m + i]*d[j];
            dn[i] = v;
        }
        memcpy(d, dn, (size_t)m*sizeof(double));
    }
}
static double em_negll_u(const EmSpec *sp, const double *u)
{
    double th[SP_MAXPAR];
    em_theta(sp, u, th);
    double Z[SP_MAXY*SP_MAXS], T[SP_MAXS*SP_MAXS], R[SP_MAXS*SP_MAXS], Q[SP_MAXS*SP_MAXS], Hd[SP_MAXY];
    double a1[SP_MAXS] = {0}, Pst[SP_MAXS*SP_MAXS], Pinf[SP_MAXS*SP_MAXS];
    int r = em_system(sp, th, Z, T, R, Q, Hd);
    double cvec[SP_MAXS], d1[SP_MAXS];
    int det = sp->nscons || sp->nsxtot;
    em_cvec(sp, th, -1, cvec);                      /* the variables at their means */
    if(em_start(sp, T, R, r, Pst, Pinf, det ? cvec : NULL, d1) < 0) return 1e30;
    SSModel M = { sp->ns, sp->ny, r, Z, Hd, T, R, Q, a1, Pst, Pinf };
    double *w = malloc((size_t)sp->ny*sp->Tn*sizeof(double));
    em_adjust(sp, th, w);
    if(det) em_detpath(sp, th, Z, T, d1, w, NULL);
    long nsteps = 0, nval = 0;
    for(long q = 0; q < (long)sp->ny*sp->Tn; q++) if(!isnan(w[q])) nval++;
    double ll = ss_loglik(&M, w, sp->Tn, NULL, &nsteps);
    free(w);
    if(!isfinite(ll)) return 1e30;
    /* an observation with no variance at all (every error at 0) is left
     * out by the filter; such a point is not a likelihood to compare */
    if(nsteps < nval) return 1e30;
    return -ll;
}
static double em_negll(const gsl_vector *x, void *params)
{
    const EmSpec *sp = params;
    double u[SP_MAXPAR];
    for(int j = 0; j < sp->nfree; j++) u[j] = gsl_vector_get(x, j);
    return em_negll_u(sp, u);
}
/* gradient and Hessian of the negative log likelihood, by central differences */
static void em_grad(const EmSpec *sp, const double *u, double h, double *g)
{
    double x[SP_MAXPAR]; int n = sp->nfree;
    memcpy(x, u, (size_t)n*sizeof(double));
    for(int i = 0; i < n; i++){
        double hi = h*(1.0 + fabs(u[i]));
        x[i] = u[i] + hi; double fp = em_negll_u(sp, x);
        x[i] = u[i] - hi; double fm = em_negll_u(sp, x);
        x[i] = u[i];
        g[i] = (fp - fm)/(2*hi);
    }
}
static void em_hess(const EmSpec *sp, const double *u, double h, double *H)
{
    int n = sp->nfree;
    double x[SP_MAXPAR], hh[SP_MAXPAR];
    memcpy(x, u, (size_t)n*sizeof(double));
    for(int i = 0; i < n; i++) hh[i] = h*(1.0 + fabs(u[i]));
    double f0 = em_negll_u(sp, u);
    for(int i = 0; i < n; i++){
        x[i] = u[i] + hh[i]; double fp = em_negll_u(sp, x);
        x[i] = u[i] - hh[i]; double fm = em_negll_u(sp, x);
        x[i] = u[i];
        H[(size_t)i*n + i] = (fp - 2*f0 + fm)/(hh[i]*hh[i]);
        for(int j = 0; j < i; j++){
            x[i] = u[i] + hh[i]; x[j] = u[j] + hh[j]; double fpp = em_negll_u(sp, x);
            x[j] = u[j] - hh[j];                      double fpm = em_negll_u(sp, x);
            x[i] = u[i] - hh[i];                      double fmm = em_negll_u(sp, x);
            x[j] = u[j] + hh[j];                      double fmp = em_negll_u(sp, x);
            x[i] = u[i]; x[j] = u[j];
            H[(size_t)i*n + j] = H[(size_t)j*n + i] = (fpp - fpm - fmp + fmm)/(4*hh[i]*hh[j]);
        }
    }
}
/* maximize from u (in place): simplex, then Newton steps until the gradient is at rounding level */
static double em_maximize(const EmSpec *sp, double *u, int *iters)
{
    int n = sp->nfree;
    *iters = 0;
    if(n == 0) return em_negll_u(sp, u);
    gsl_multimin_function F = { em_negll, (size_t)n, (void*)sp };
    gsl_vector *x = gsl_vector_alloc(n), *ss = gsl_vector_alloc(n);
    for(int pass = 0; pass < 3; pass++){
        for(int j = 0; j < n; j++){ gsl_vector_set(x, j, u[j]); gsl_vector_set(ss, j, pass == 0 ? 0.5 : 0.05); }
        gsl_multimin_fminimizer *mz = gsl_multimin_fminimizer_alloc(gsl_multimin_fminimizer_nmsimplex2, n);
        gsl_multimin_fminimizer_set(mz, &F, x, ss);
        for(int it = 0; it < 4000; it++){
            if(gsl_multimin_fminimizer_iterate(mz)) break;
            (*iters)++;
            if(gsl_multimin_test_size(gsl_multimin_fminimizer_size(mz), 1e-7) == GSL_SUCCESS) break;
        }
        if(mz->fval < 1e29) for(int j = 0; j < n; j++) u[j] = gsl_vector_get(mz->x, j);
        gsl_multimin_fminimizer_free(mz);
    }
    gsl_vector_free(x); gsl_vector_free(ss);
    double f = em_negll_u(sp, u);
    double g[SP_MAXPAR], *H = malloc((size_t)n*n*sizeof(double)), step[SP_MAXPAR], un[SP_MAXPAR];
    for(int it = 0; it < 40 && f < 1e29; it++){
        em_grad(sp, u, 1e-5, g);
        double gmax = 0; for(int j = 0; j < n; j++) if(fabs(g[j]) > gmax) gmax = fabs(g[j]);
        if(gmax < 1e-8*(1.0 + fabs(f))) break;
        em_hess(sp, u, 1e-4, H);
        for(int j = 0; j < n; j++) step[j] = -g[j];
        int *ip = malloc((size_t)n*sizeof(int));
        double *Hc = malloc((size_t)n*n*sizeof(double));
        memcpy(Hc, H, (size_t)n*n*sizeof(double));
        int bad = LAPACKE_dposv(LAPACK_COL_MAJOR, 'U', n, 1, Hc, n, step, n) != 0;
        free(ip); free(Hc);
        if(bad){ for(int j = 0; j < n; j++) step[j] = -g[j]*1e-2; }
        double lam = 1.0; int moved = 0;
        for(int k = 0; k < 25; k++){
            for(int j = 0; j < n; j++) un[j] = u[j] + lam*step[j];
            double fn = em_negll_u(sp, un);
            if(fn < f){ memcpy(u, un, (size_t)n*sizeof(double)); f = fn; moved = 1; break; }
            lam *= 0.5;
        }
        (*iters)++;
        if(!moved) break;
    }
    free(H);
    return f;
}

/* The model of the last error-form sspace, kept for predict. */
static struct {
    int valid; long serial;
    int m, ny, r;
    double Z[SP_MAXY*SP_MAXS], T[SP_MAXS*SP_MAXS], R[SP_MAXS*SP_MAXS], Q[SP_MAXS*SP_MAXS], Hd[SP_MAXY];
    double Pst[SP_MAXS*SP_MAXS], Pinf[SP_MAXS*SP_MAXS];
    char snames[SP_MAXS][33];
    long Tn; size_t first; size_t nobs;
    double *w;
    double *dpath;      /* Tn x m: what the constants of the state equations add to the states; NULL if there are none */
    double *y;          /* ny x Tn: the observed variables as they are (v1.6.110, for xb and residuals) */
    double *det;        /* ny x Tn: the constant and the variables of each observation equation */
    char ynames[SP_MAXY][33];
} g_em;

static int em_has_error_terms(char (*eqs)[256], int neq)
{
    for(int e = 0; e < neq; e++){
        const char *p = eqs[e];
        const char *comma = strchr(p, ',');
        for(const char *q = p; *q && (!comma || q < comma); q++)
            if(q[0] == 'e' && q[1] == '.' && (q == p || q[-1] == ' ' || q[-1] == '\t')) return 1;
    }
    return 0;
}
static int em_opt_word(const char *opts, const char *word)
{
    if(!opts) return 0;
    size_t L = strlen(word);
    for(const char *p = opts; (p = strstr(p, word)); p += L){
        int lead = (p == opts) || !(isalnum((unsigned char)p[-1]) || p[-1] == '_');
        int tail = !(isalnum((unsigned char)p[L]) || p[L] == '_');
        if(lead && tail) return 1;
    }
    return 0;
}
static void em_free(EmSpec *sp)
{
    for(int e = 0; e < sp->ny; e++) for(int j = 0; j < sp->nx[e]; j++) free(sp->xdat[e][j]);
    for(int q = 0; q < sp->ns; q++) for(int j = 0; j < sp->nsx[q]; j++) free(sp->sxdat[q][j]);
    free(sp->tp); free(sp->Nb); free(sp->y);
}

static int sspace_errform(Cmd *c, char (*eqs)[256], int neq)
{
    EmSpec *spp = calloc(1, sizeof *spp);
    #define sp (*spp)
    #define EM_FAIL(code) do { em_free(spp); free(spp); free(mnames); free(xall); return (code); } while(0)
    char (*mnames)[33] = NULL;
    double **xall = NULL;
    Frame *f = c->f;
    /* ---- the state equations, by name ---- */
    int is_state[SP_MAXS + SP_MAXY] = {0};
    for(int e = 0; e < neq; e++){
        char *comma = strchr(eqs[e], ',');
        if(comma && em_opt_word(comma+1, "state")){
            is_state[e] = 1;
            if(sp.ns >= SP_MAXS){ tea_err("sspace: too many state equations\n"); EM_FAIL(198); }
            char head[256]; snprintf(head, sizeof head, "%.*s", (int)(comma - eqs[e]), eqs[e]);
            char *tok = strtok(head, " \t");
            if(!tok){ tea_err("sspace: empty state equation\n"); EM_FAIL(198); }
            if(var_find(f, tok) >= 0){ tea_err("sspace: state %s: a variable of that name is in the data\n", tok); EM_FAIL(110); }
            snprintf(sp.snames[sp.ns], 33, "%.32s", tok);
            /* a state equation has a constant unless noconstant, as in Stata
             * (v1.6.106 and v1.6.107 asked for noconstant) */
            sp.scons[sp.ns] = !(em_opt_word(comma+1, "noconstant") || em_opt_word(comma+1, "nocons"));
            if(sp.scons[sp.ns]) sp.nscons++;
            sp.ns++;
        }
    }
    if(!sp.ns){ tea_err("sspace: no state equations (mark with `, state')\n"); EM_FAIL(198); }
    /* ---- the terms ---- */
    char xlist[SP_MAXY][600]; memset(xlist, 0, sizeof xlist);
    int si = 0;
    for(int e = 0; e < neq; e++){
        char *comma = strchr(eqs[e], ',');
        char head[256];
        if(comma) snprintf(head, sizeof head, "%.*s", (int)(comma - eqs[e]), eqs[e]);
        else snprintf(head, sizeof head, "%s", eqs[e]);
        char *tok = strtok(head, " \t");
        if(is_state[e]){
            const char *own = sp.snames[si];
            for(tok = strtok(NULL, " \t"); tok; tok = strtok(NULL, " \t")){
                if(!strncmp(tok, "e.", 2)){
                    if(strcmp(tok+2, own)){ tea_err("sspace: state equation %s: its error is e.%s (got %s)\n", own, own, tok); EM_FAIL(198); }
                    if(sp.serr[si]){ tea_err("sspace: state equation %s: e.%s twice\n", own, own); EM_FAIL(198); }
                    sp.serr[si] = 1;
                } else if(!strncmp(tok, "L.", 2)){
                    int idx = -1;
                    for(int k = 0; k < sp.ns; k++) if(!strcmp(sp.snames[k], tok+2)) idx = k;
                    if(idx < 0 && var_find(f, tok+2) >= 0){
                        /* L.x of a variable x: a variable of the equation, lagged (v1.6.111) */
                        if(sp.nsx[si] >= EM_X){ tea_err("sspace: too many variables in state equation %s\n", own); EM_FAIL(198); }
                        if(strlen(tok) > 39){ tea_err("sspace: %s: the term is too long\n", tok); EM_FAIL(198); }
                        snprintf(sp.sxtok[si][sp.nsx[si]], 40, "%s", tok);
                        sp.nsx[si]++; sp.nsxtot++;
                        continue;
                    }
                    if(idx < 0){ tea_err("sspace: state equation %s: %s: no such state\n", own, tok+2); EM_FAIL(198); }
                    if(sp.ntr[si] >= SP_MAXS){ tea_err("sspace: too many terms\n"); EM_FAIL(198); }
                    sp.tr[si][sp.ntr[si]++] = idx;
                } else {
                    /* a variable (v1.6.111; refused until 1.6.110).  The name of a
                     * state without L. is not one: a state equation has lagged states. */
                    for(int k = 0; k < sp.ns; k++) if(!strcmp(sp.snames[k], tok)){
                        tea_err("sspace: state equation %s: %s is a state; a state equation takes it lagged, L.%s\n", own, tok, tok);
                        EM_FAIL(198); }
                    if(sp.nsx[si] >= EM_X){ tea_err("sspace: too many variables in state equation %s\n", own); EM_FAIL(198); }
                    if(strlen(tok) > 39){ tea_err("sspace: %s: the term is too long\n", tok); EM_FAIL(198); }
                    snprintf(sp.sxtok[si][sp.nsx[si]], 40, "%s", tok);
                    sp.nsx[si]++; sp.nsxtot++;
                }
            }
            /* noerror belongs to the covariance form; Stata refuses it here (184, run 34) */
            if(comma && em_opt_word(comma+1, "noerror")){
                tea_err("sspace: state equation %s: noerror is for the form without e. terms; here an equation\n"
                        "        without an error is one written without e.%s\n", own, own);
                EM_FAIL(184); }
            si++;
        } else {
            if(sp.ny >= SP_MAXY){ tea_err("sspace: too many observation equations\n"); EM_FAIL(198); }
            int e2 = sp.ny;
            if(!tok){ tea_err("sspace: empty equation\n"); EM_FAIL(198); }
            int vi = var_find(f, tok);
            if(vi < 0){ tea_err("sspace: variable %s not found\n", tok); EM_FAIL(111); }
            if(f->vars[vi].type != VT_NUM){ tea_err("sspace: %s is a string variable\n", tok); EM_FAIL(109); }
            sp.yi[e2] = vi;
            sp.ycons[e2] = !(comma && (em_opt_word(comma+1, "noconstant") || em_opt_word(comma+1, "nocons")));
            if(comma && em_opt_word(comma+1, "noerror")){
                tea_err("sspace: equation %s: noerror is for the form without e. terms; here an equation\n"
                        "        without an error is one written without e.%s\n", f->vars[vi].name, f->vars[vi].name);
                EM_FAIL(184); }
            for(tok = strtok(NULL, " \t"); tok; tok = strtok(NULL, " \t")){
                int idx = -1;
                for(int k = 0; k < sp.ns; k++) if(!strcmp(sp.snames[k], tok)) idx = k;
                if(idx >= 0){
                    if(sp.nld[e2] >= SP_MAXS){ tea_err("sspace: too many terms\n"); EM_FAIL(198); }
                    sp.ld[e2][sp.nld[e2]++] = idx;
                } else if(!strncmp(tok, "e.", 2)){
                    if(strcmp(tok+2, f->vars[vi].name)){
                        tea_err("sspace: equation %s: its error is e.%s (got %s)\n", f->vars[vi].name, f->vars[vi].name, tok); EM_FAIL(198); }
                    if(sp.yerr[e2]){ tea_err("sspace: equation %s: e.%s twice\n", f->vars[vi].name, f->vars[vi].name); EM_FAIL(198); }
                    sp.yerr[e2] = 1;
                } else {
                    if(sp.nx[e2] >= EM_X){ tea_err("sspace: too many regressors in equation %s\n", f->vars[vi].name); EM_FAIL(198); }
                    if(strlen(tok) > 39){ tea_err("sspace: %s: the term is too long\n", tok); EM_FAIL(198); }
                    snprintf(sp.xtok[e2][sp.nx[e2]], 40, "%s", tok);
                    sp.nx[e2]++;
                }
            }
            sp.ny++;
        }
    }
    if(!sp.ny){ tea_err("sspace: no observation equations\n"); EM_FAIL(198); }
    /* ---- options ---- */
    { char a[32] = "";
      if(opt_value(c->options, "covstate", a, sizeof a) && strcmp(a, "identity")){
          tea_err("sspace: covstate(%s): a model written with e. terms has covstate(identity)\n", a); EM_FAIL(198); }
      a[0] = 0;
      if(opt_value(c->options, "covobs", a, sizeof a) && strcmp(a, "identity")){
          tea_err("sspace: covobs(%s): a model written with e. terms has covobs(identity)\n", a); EM_FAIL(198); }
      if(opt_value(c->options, "smstates", a, sizeof a)){
          tea_err("sspace: smstates() is not for a model written with e. terms; use  predict NAME, states smethod(smooth)\n"); EM_FAIL(198); } }
    sp.force_diffuse = opt_present(c->options, "diffuse") ? 1 : 0;
    /* ---- the parameters, in the order of the equations ---- */
    int Km = 0;
    for(int s = 0; s < sp.ns; s++){
        for(int j = 0; j < sp.ntr[s]; j++) sp.i_tr[s][j] = Km++;
        for(int j = 0; j < sp.nsx[s]; j++) sp.i_sx[s][j] = Km++;
        sp.i_sc[s] = sp.scons[s] ? Km++ : -1;
        sp.i_se[s] = sp.serr[s] ? Km++ : -1;
    }
    for(int e = 0; e < sp.ny; e++){
        for(int j = 0; j < sp.nld[e]; j++) sp.i_ld[e][j] = Km++;
        for(int j = 0; j < sp.nx[e]; j++) sp.i_x[e][j] = Km++;
        sp.i_c[e] = sp.ycons[e] ? Km++ : -1;
        sp.i_ye[e] = sp.yerr[e] ? Km++ : -1;
    }
    sp.Km = Km;
    if(Km > SP_MAXPAR){ tea_err("sspace: model too large\n"); EM_FAIL(198); }
    mnames = calloc(Km > 0 ? Km : 1, 33);
    {
        int toolong = 0;
        #define EM_NAME(i, ...) do { char nb[120]; snprintf(nb, sizeof nb, __VA_ARGS__); \
            if(strlen(nb) > 32){ if(!toolong) tea_err("sspace: the name of the parameter %s is longer than 32 characters; rename the variable\n", nb); toolong = 1; } \
            snprintf(mnames[i], 33, "%.32s", nb); } while(0)
        for(int s = 0; s < sp.ns; s++){
            for(int j = 0; j < sp.ntr[s]; j++) EM_NAME(sp.i_tr[s][j], "[%s]L.%s", sp.snames[s], sp.snames[sp.tr[s][j]]);
            for(int j = 0; j < sp.nsx[s]; j++) EM_NAME(sp.i_sx[s][j], "[%s]%s", sp.snames[s], sp.sxtok[s][j]);
            if(sp.scons[s]) EM_NAME(sp.i_sc[s], "[%s]_cons", sp.snames[s]);
            if(sp.serr[s]) EM_NAME(sp.i_se[s], "[%s]e.%s", sp.snames[s], sp.snames[s]);
        }
        for(int e = 0; e < sp.ny; e++){
            const char *yn = f->vars[sp.yi[e]].name;
            for(int j = 0; j < sp.nld[e]; j++) EM_NAME(sp.i_ld[e][j], "[%s]%s", yn, sp.snames[sp.ld[e][j]]);
            for(int j = 0; j < sp.nx[e]; j++) EM_NAME(sp.i_x[e][j], "[%s]%s", yn, sp.xtok[e][j]);
            if(sp.ycons[e]) EM_NAME(sp.i_c[e], "[%s]_cons", yn);
            if(sp.yerr[e]) EM_NAME(sp.i_ye[e], "[%s]e.%s", yn, yn);
        }
        #undef EM_NAME
        if(toolong) EM_FAIL(198);
    }
    /* ---- the sample ---- */
    if(f->ts_time < 0){ tea_err("sspace: data not tsset\n"); EM_FAIL(111); }
    if(f->ts_panel >= 0){ tea_err("sspace: panel data not supported\n"); EM_FAIL(111); }
    size_t nobs = f->nobs;
    /* the regressors, each as a column over all rows */
    int nxobs = 0; for(int e = 0; e < sp.ny; e++) nxobs += sp.nx[e];
    int nxall = nxobs + sp.nsxtot;                 /* those of the state equations come after */
    xall = calloc(nxall > 0 ? nxall : 1, sizeof *xall);
    {
        int k = 0, temps = 0, bad = 0;
        for(int e = 0; e < sp.ny && !bad; e++) for(int j = 0; j < sp.nx[e] && !bad; j++){
            int *idx = NULL, nt = 0; const char *err = NULL;
            int n = tsop_expand_varlist(f, sp.xtok[e][j], &idx, &nt, &err);
            if(n < 0){ tea_err("sspace: %s: %s\n", sp.xtok[e][j], err ? err : "not found"); bad = 111; break; }
            temps += nt;
            if(n != 1){ tea_err("sspace: %s: one variable to a term\n", sp.xtok[e][j]); free(idx); bad = 198; break; }
            if(f->vars[idx[0]].type != VT_NUM){ tea_err("sspace: %s is a string variable\n", sp.xtok[e][j]); free(idx); bad = 109; break; }
            xall[k] = malloc((nobs ? nobs : 1)*sizeof(double));
            memcpy(xall[k], f->vars[idx[0]].num, nobs*sizeof(double));
            k++;
            free(idx);
        }
        for(int q = 0; q < sp.ns && !bad; q++) for(int j = 0; j < sp.nsx[q] && !bad; j++){
            int *idx = NULL, nt = 0; const char *err = NULL;
            int n = tsop_expand_varlist(f, sp.sxtok[q][j], &idx, &nt, &err);
            if(n < 0){ tea_err("sspace: state equation %s: %s: %s\n", sp.snames[q], sp.sxtok[q][j], err ? err : "not found"); bad = 111; break; }
            temps += nt;
            if(n != 1){ tea_err("sspace: %s: one variable to a term\n", sp.sxtok[q][j]); free(idx); bad = 198; break; }
            if(f->vars[idx[0]].type != VT_NUM){ tea_err("sspace: %s is a string variable\n", sp.sxtok[q][j]); free(idx); bad = 109; break; }
            xall[k] = malloc((nobs ? nobs : 1)*sizeof(double));
            memcpy(xall[k], f->vars[idx[0]].num, nobs*sizeof(double));
            k++;
            free(idx);
        }
        tsop_drop_temps(f, temps);
        if(bad){ for(int q = 0; q < nxall; q++) free(xall[q]); free(xall); xall = NULL; EM_FAIL(bad); }
    }
    /* rows that if and in leave */
    char *sel = malloc(nobs ? nobs : 1);
    {
        Node *ifn = NULL;
        if(c->ifexp[0]){
            const char *perr = NULL;
            ifn = expr_parse(c->ifexp, f, &perr);
            if(!ifn){ tea_err("sspace: if: %s\n", perr ? perr : c->ifexp); free(sel);
                      for(int q = 0; q < nxall; q++) free(xall[q]); free(xall); xall = NULL; EM_FAIL(198); }
        }
        EvalCtx ec = {0}; ec.f = f;
        for(size_t r = 0; r < nobs; r++){
            int keep = 1;
            if(c->in_lo > 0 && (long)r+1 < c->in_lo) keep = 0;
            if(c->in_hi > 0 && (long)r+1 > c->in_hi) keep = 0;
            if(keep && ifn){
                ec.i = r; ec.n = (long)r+1; ec.N = (long)nobs;
                EVal v = expr_eval(ifn, &ec);
                keep = !v.is_str && (sv_is_miss(v.num) || v.num != 0);
                eval_free(&v);
            }
            if(keep && sv_is_miss(f->vars[f->ts_time].num[r])) keep = 0;
            sel[r] = (char)keep;
        }
        if(ifn) node_free(ifn);
        tsidx_free(ec.tsidx); accs_free(&ec.accs);
    }
    /* an equation has an observation in a row when its variable and its regressors are there */
    long first = -1, last = -1;
    {
        int k0 = 0;
        char *any = calloc(nobs ? nobs : 1, 1);
        for(int e = 0; e < sp.ny; e++){
            for(size_t r = 0; r < nobs; r++){
                if(!sel[r]) continue;
                int ok = !sv_is_miss(f->vars[sp.yi[e]].num[r]);
                for(int j = 0; j < sp.nx[e] && ok; j++) if(sv_is_miss(xall[k0 + j][r])) ok = 0;
                if(ok) any[r] = 1;
            }
            k0 += sp.nx[e];
        }
        /* a period is in the sample only with every variable of the state equations */
        for(size_t r = 0; r < nobs; r++)
            for(int q = nxobs; q < nxall && any[r]; q++) if(sv_is_miss(xall[q][r])) any[r] = 0;
        for(size_t r = 0; r < nobs; r++) if(any[r]){ if(first < 0) first = (long)r; last = (long)r; }
        free(any);
    }
    #define EM_FAIL2(code) do { free(sel); for(int q = 0; q < nxall; q++) free(xall[q]); free(xall); xall = NULL; EM_FAIL(code); } while(0)
    if(first < 0){ tea_err("sspace: no observations\n"); EM_FAIL2(2000); }
    {
        const double *tv = f->vars[f->ts_time].num;
        for(long r = first; r < last; r++){
            if(sv_is_miss(tv[r+1]) || tv[r+1] != tv[r] + f->ts_delta){
                tea_err("sspace: the sample has a gap in time (a period that is not in the data)\n"); EM_FAIL2(198); }
            if(!sel[r+1]){
                tea_err("sspace: if and in leave out periods inside the sample; tea fits one stretch of periods\n"); EM_FAIL2(198); }
        }
        {
            int qx = nxobs;
            for(int s2 = 0; s2 < sp.ns; s2++) for(int j = 0; j < sp.nsx[s2]; j++, qx++)
                for(long r = first; r <= last; r++) if(sv_is_miss(xall[qx][r])){
                    tea_err("sspace: state equation %s: %s is missing in a period inside the sample;\n"
                            "        a variable in a state equation must be there in every period\n", sp.snames[s2], sp.sxtok[s2][j]);
                    EM_FAIL2(198); }
        }
    }
    long Tn = last - first + 1;
    sp.Tn = Tn;
    sp.y = malloc((size_t)sp.ny*Tn*sizeof(double));
    double ysd[SP_MAXY] = {0}, ymean[SP_MAXY] = {0}, dsd[SP_MAXY] = {0};
    long nper = 0;
    {
        int k0 = 0;
        char *anyt = calloc((size_t)Tn, 1);
        for(int e = 0; e < sp.ny; e++){
            long cnt = 0; double s1 = 0, s2 = 0;
            for(int j = 0; j < sp.nx[e]; j++){
                sp.xdat[e][j] = malloc((size_t)Tn*sizeof(double));
                for(long t = 0; t < Tn; t++){ double v = xall[k0 + j][first + t]; sp.xdat[e][j][t] = sv_is_miss(v) ? 0.0 : v; }
            }
            for(long t = 0; t < Tn; t++){
                double v = f->vars[sp.yi[e]].num[first + t];
                int ok = !sv_is_miss(v);
                for(int j = 0; j < sp.nx[e] && ok; j++) if(sv_is_miss(xall[k0 + j][first + t])) ok = 0;
                if(!ok){ sp.y[(size_t)e*Tn + t] = NAN; continue; }
                sp.y[(size_t)e*Tn + t] = v; cnt++; s1 += v; s2 += v*v; anyt[t] = 1;
            }
            ymean[e] = cnt ? s1/cnt : 0;
            ysd[e] = cnt > 1 ? sqrt(fmax(0.0, (s2 - s1*s1/cnt)/(cnt - 1))) : 1.0;
            { long dc = 0; double d1 = 0, d2 = 0;
              for(long t = 1; t < Tn; t++){
                  double a = sp.y[(size_t)e*Tn + t], b = sp.y[(size_t)e*Tn + t - 1];
                  if(isnan(a) || isnan(b)) continue;
                  dc++; d1 += a - b; d2 += (a - b)*(a - b);
              }
              dsd[e] = dc > 1 ? sqrt(fmax(0.0, (d2 - d1*d1/dc)/(dc - 1))) : ysd[e]; }
            if(!(ysd[e] > 0)) ysd[e] = 1.0;
            if(!(dsd[e] > 0)) dsd[e] = ysd[e];
            k0 += sp.nx[e];
        }
        for(long t = 0; t < Tn; t++) if(anyt[t]) nper++;
        free(anyt);
    }
    /* the scale of each parameter, and where the search starts */
    double sc[SP_MAXPAR], th0[SP_MAXPAR];
    for(int s = 0; s < sp.ns; s++){
        for(int j = 0; j < sp.ntr[s]; j++){ sc[sp.i_tr[s][j]] = 1.0; th0[sp.i_tr[s][j]] = sp.tr[s][j] == s ? 0.5 : 0.1; }
        if(sp.serr[s]){ sc[sp.i_se[s]] = dsd[0]; th0[sp.i_se[s]] = 0.5*dsd[0]; }
        if(sp.scons[s]){ sc[sp.i_sc[s]] = dsd[0]; th0[sp.i_sc[s]] = 0.0; }
    }
    {
        int q = nxobs;
        for(int s = 0; s < sp.ns; s++) for(int j = 0; j < sp.nsx[s]; j++, q++){
            sp.sxdat[s][j] = malloc((size_t)Tn*sizeof(double));
            double s1 = 0, s2 = 0;
            for(long t = 0; t < Tn; t++){ double v = xall[q][first + t]; sp.sxdat[s][j][t] = v; s1 += v; s2 += v*v; }
            sp.sxbar[s][j] = s1/Tn;
            double xsd = Tn > 1 ? sqrt(fmax(0.0, (s2 - s1*s1/Tn)/(Tn - 1))) : 0, xm = fabs(s1/Tn);
            double xs = xsd > 0 ? xsd : (xm > 0 ? xm : 1.0);
            sc[sp.i_sx[s][j]] = dsd[0]/xs; th0[sp.i_sx[s][j]] = 0.0;
        }
    }
    {
        int k0 = 0;
        for(int e = 0; e < sp.ny; e++){
            for(int j = 0; j < sp.nld[e]; j++){ sc[sp.i_ld[e][j]] = 1.0; th0[sp.i_ld[e][j]] = 1.0; }
            for(int j = 0; j < sp.nx[e]; j++){
                long cnt = 0; double s1 = 0, s2 = 0;
                for(long t = 0; t < Tn; t++){ if(isnan(sp.y[(size_t)e*Tn + t])) continue; double v = sp.xdat[e][j][t]; cnt++; s1 += v; s2 += v*v; }
                double xsd = cnt > 1 ? sqrt(fmax(0.0, (s2 - s1*s1/cnt)/(cnt - 1))) : 0;
                double xm = cnt ? fabs(s1/cnt) : 0;
                double xs = xsd > 0 ? xsd : (xm > 0 ? xm : 1.0);
                sc[sp.i_x[e][j]] = ysd[e]/xs; th0[sp.i_x[e][j]] = 0.0;
            }
            if(sp.ycons[e]){ sc[sp.i_c[e]] = fmax(fabs(ymean[e]), ysd[e]); th0[sp.i_c[e]] = ymean[e]; }   /* (0 where the equation had states, until v1.6.107: a stationary state was then pushed to a unit root to carry the mean) */
            if(sp.yerr[e]){ sc[sp.i_ye[e]] = dsd[e]; th0[sp.i_ye[e]] = 0.5*dsd[e]; }
            k0 += sp.nx[e];
        }
        (void)k0;
    }
    free(sel); sel = NULL;
    for(int q = 0; q < nxall; q++) free(xall[q]);
    free(xall); xall = NULL;
    #undef EM_FAIL2
    /* ---- constraints ---- */
    char cnl[256] = "";
    sp.tp = calloc(Km > 0 ? Km : 1, sizeof(double));
    if(opt_value(c->options, "constraints", cnl, sizeof cnl) && cnl[0]){
        double *Rc = NULL, *rc2 = NULL; int nc = 0;
        if(cns_build(c->ws, cnl, (const char (*)[33])mnames, Km, &Rc, &rc2, &nc)) EM_FAIL(198);
        int rk = cns_nullspace(Rc, rc2, nc, Km, sp.tp, &sp.Nb, &sp.nfree);
        /* the constraints must be consistent */
        if(rk >= 0){
            for(int i = 0; i < nc; i++){
                double v = -rc2[i]; double big = fabs(rc2[i]);
                for(int k = 0; k < Km; k++){ v += Rc[(size_t)k*nc + i]*sp.tp[k]; big += fabs(Rc[(size_t)k*nc + i]*sp.tp[k]); }
                if(fabs(v) > 1e-8*(1.0 + big)){ tea_err("sspace: the constraints contradict one another\n"); rk = -2; break; }
            }
        }
        free(Rc); free(rc2);
        if(rk == -1) tea_err("sspace: constraint decomposition failed\n");
        if(rk < 0) EM_FAIL(198);
        sp.ncns = rk;
    } else {
        sp.Nb = calloc((size_t)(Km > 0 ? Km : 1)*(Km > 0 ? Km : 1), sizeof(double));
        for(int i = 0; i < Km; i++) sp.Nb[(size_t)i*Km + i] = 1.0;
        sp.nfree = Km;
    }
    int nf = sp.nfree;
    /* each free direction on the scale of the parameters it moves */
    double u0[SP_MAXPAR];
    for(int j = 0; j < nf; j++){
        double s = 0, proj = 0;
        for(int i = 0; i < Km; i++){
            double nb = sp.Nb[(size_t)j*Km + i];
            s += nb*nb*sc[i]*sc[i];
            proj += nb*(th0[i] - sp.tp[i]);
        }
        sp.us[j] = s > 0 ? sqrt(s) : 1.0;
        u0[j] = proj/sp.us[j];
    }
    /* ---- is the start one tea has? ---- */
    {
        double th[SP_MAXPAR]; em_theta(&sp, u0, th);
        double Z[SP_MAXY*SP_MAXS], T[SP_MAXS*SP_MAXS], R[SP_MAXS*SP_MAXS], Q[SP_MAXS*SP_MAXS], Hd[SP_MAXY];
        double Pst[SP_MAXS*SP_MAXS], Pinf[SP_MAXS*SP_MAXS];
        int r = em_system(&sp, th, Z, T, R, Q, Hd);
        if(em_start(&sp, T, R, r, Pst, Pinf, NULL, NULL) < 0){
            tea_err("sspace: the distribution the states start from could not be computed at the starting values\n"
                    "        (the roots of the transition matrix, or the stationary variance of its stable part)\n");
            EM_FAIL(430);
        }
    }
    /* ---- maximize, from three starts ---- */
    double ubest[SP_MAXPAR], fbest = 1e300; int iters = 0;
    for(int st = 0; st < 3; st++){
        double u[SP_MAXPAR];
        double scal = st == 0 ? 1.0 : (st == 1 ? 0.2 : 4.0);
        for(int j = 0; j < nf; j++) u[j] = u0[j]*scal;
        int it = 0;
        double fv = em_maximize(&sp, u, &it);
        iters += it;
        if(fv < fbest - 1e-9*(1.0 + fabs(fv))){ fbest = fv; memcpy(ubest, u, (size_t)(nf > 0 ? nf : 1)*sizeof(double)); }
        if(nf == 0) break;
    }
    if(!(fbest < 1e29)){
        tea_err("sspace: the likelihood could not be evaluated at any of the starting values\n");
        EM_FAIL(430);
    }
    double ll = -fbest;
    double th[SP_MAXPAR];
    em_theta(&sp, ubest, th);
    /* the sign of an error's coefficient is not identified: the first free one is made positive */
    for(int i = 0; i < Km; i++){
        const char *br = strchr(mnames[i], ']');
        if(br && !strncmp(br+1, "e.", 2)){
            int fixed = 1;
            for(int j = 0; j < nf; j++) if(fabs(sp.Nb[(size_t)j*Km + i]) > 1e-12) fixed = 0;
            if(fixed) continue;
            if(th[i] < 0){
                /* turn every error coefficient that moves with this one */
                double un[SP_MAXPAR]; memcpy(un, ubest, (size_t)nf*sizeof(double));
                for(int j = 0; j < nf; j++){
                    int only_err = 1;
                    for(int k = 0; k < Km; k++){
                        const char *b2 = strchr(mnames[k], ']');
                        if(fabs(sp.Nb[(size_t)j*Km + k]) > 1e-12 && !(b2 && !strncmp(b2+1, "e.", 2))) only_err = 0;
                    }
                    if(only_err && fabs(sp.Nb[(size_t)j*Km + i]) > 1e-12) un[j] = -un[j];
                }
                double fn = em_negll_u(&sp, un);
                if(fabs(fn - fbest) <= 1e-9*(1.0 + fabs(fbest))){ memcpy(ubest, un, (size_t)nf*sizeof(double)); em_theta(&sp, ubest, th); }
            }
            break;
        }
    }
    /* ---- the observed information ---- */
    double *V = calloc((size_t)(Km > 0 ? Km : 1)*(Km > 0 ? Km : 1), sizeof(double));
    int have_V = 0;
    if(nf > 0){
        double *H = malloc((size_t)nf*nf*sizeof(double));
        em_hess(&sp, ubest, 1e-4, H);
        int okH = (LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', nf, H, nf) == 0)
               && (LAPACKE_dpotri(LAPACK_COL_MAJOR, 'U', nf, H, nf) == 0);
        if(!okH) tea_err("sspace: information matrix not positive definite: standard errors unavailable"
                         " (is the model identified?  see constraints())\n");
        else {
            for(int i = 0; i < nf; i++) for(int j = i+1; j < nf; j++) H[(size_t)i*nf + j] = H[(size_t)j*nf + i];
            double *J = calloc((size_t)Km*nf, sizeof(double)), *JH = malloc((size_t)Km*nf*sizeof(double));
            for(int i = 0; i < Km; i++) for(int j = 0; j < nf; j++) J[(size_t)j*Km + i] = sp.Nb[(size_t)j*Km + i]*sp.us[j];
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, Km, nf, nf, 1.0, J, Km, H, nf, 0.0, JH, Km);
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, Km, Km, nf, 1.0, JH, Km, J, Km, 0.0, V, Km);
            free(J); free(JH);
            have_V = 1;
        }
        free(H);
    }
    /* ---- the table ---- */
    if(!c->quiet){
        printf("State-space model                               Number of obs  = %8ld\n", nper);
        printf("Log likelihood = %.6f\n", ll);
        if(sp.ncns) printf("Constraints imposed: %d\n", sp.ncns);
        printf("------------------------------------------------------------------------------\n");
        printf("             |   Estimate  Std. error      z p-value     lower 95%%   upper 95%%\n");
        double zc = gsl_cdf_ugaussian_Pinv(0.975);
        char cureq[34] = "";
        for(int i = 0; i < Km; i++){
            char eqn[34], par[34];
            const char *br = strchr(mnames[i], ']');
            snprintf(eqn, sizeof eqn, "%.*s", (int)(br - mnames[i] - 1), mnames[i]+1);
            snprintf(par, sizeof par, "%s", br+1);
            if(strcmp(cureq, eqn)){
                printf("-------------+----------------------------------------------------------------\n");
                printf("%-12.12s |\n", eqn);
                snprintf(cureq, sizeof cureq, "%s", eqn);
            }
            int fixed = 1;
            for(int j = 0; j < nf; j++) if(fabs(sp.Nb[(size_t)j*Km + i]) > 1e-12) fixed = 0;
            double se = have_V && V[(size_t)i*Km + i] > 0 ? sqrt(V[(size_t)i*Km + i]) : 0;
            if(fixed) printf("%12.12s | %10.6g  (constrained)\n", par, th[i]);
            else if(!(se > 0)) printf("%12.12s | %10.6g           .\n", par, th[i]);
            else {
                double z = th[i]/se;
                printf("%12.12s | %10.6g  %10.6g %7.2f %6.3f    %10.6g  %10.6g\n", par, th[i], se, z,
                       2.0*(1.0 - gsl_cdf_ugaussian_P(fabs(z))), th[i] - zc*se, th[i] + zc*se);
            }
        }
        printf("------------------------------------------------------------------------------\n");
        printf("Note: the errors have variance 1; the coefficient of an error is its standard deviation.\n");
    }
    /* ---- for predict ---- */
    {
        free(g_em.w); free(g_em.dpath); free(g_em.y); free(g_em.det); memset(&g_em, 0, sizeof g_em);
        g_em.m = sp.ns; g_em.ny = sp.ny;
        g_em.r = em_system(&sp, th, g_em.Z, g_em.T, g_em.R, g_em.Q, g_em.Hd);
        double cvec[SP_MAXS], d1[SP_MAXS];
        int det = sp.nscons || sp.nsxtot;
        em_cvec(&sp, th, -1, cvec);
        em_start(&sp, g_em.T, g_em.R, g_em.r, g_em.Pst, g_em.Pinf, det ? cvec : NULL, d1);
        for(int s = 0; s < sp.ns; s++) snprintf(g_em.snames[s], 33, "%s", sp.snames[s]);
        g_em.Tn = Tn; g_em.first = (size_t)first; g_em.nobs = nobs;
        g_em.w = malloc((size_t)sp.ny*Tn*sizeof(double));
        em_adjust(&sp, th, g_em.w);
        g_em.y = malloc((size_t)sp.ny*Tn*sizeof(double));
        g_em.det = malloc((size_t)sp.ny*Tn*sizeof(double));
        memcpy(g_em.y, sp.y, (size_t)sp.ny*Tn*sizeof(double));
        for(int e = 0; e < sp.ny; e++){
            snprintf(g_em.ynames[e], 33, "%s", f->vars[sp.yi[e]].name);
            for(long t = 0; t < Tn; t++){
                double v = sp.ycons[e] ? th[sp.i_c[e]] : 0.0;
                for(int j = 0; j < sp.nx[e]; j++) v += th[sp.i_x[e][j]]*sp.xdat[e][j][t];
                g_em.det[(size_t)e*Tn + t] = v;
            }
        }
        if(det){
            g_em.dpath = malloc((size_t)Tn*sp.ns*sizeof(double));
            em_detpath(&sp, th, g_em.Z, g_em.T, d1, g_em.w, g_em.dpath);
        }
    }
    /* ---- the estimates ---- */
    {
        Estimates *ee = est_new();
        snprintf(ee->cmd, 16, "sspace");
        snprintf(ee->depvar, 33, "%s", f->vars[sp.yi[0]].name);
        ee->K = Km;
        ee->xnames = calloc(Km > 0 ? Km : 1, 33);
        for(int i = 0; i < Km; i++){
            char nm[40]; int o = 0;
            for(const char *p = mnames[i]; *p && o < 32; p++){
                if(*p == '[') continue;
                if(*p == ']'){ nm[o++] = '_'; continue; }
                if(*p == '.') continue;
                nm[o++] = *p;
            }
            nm[o] = 0;
            snprintf(ee->xnames[i], 33, "%s", nm);
        }
        ee->omitted = calloc(Km > 0 ? Km : 1, sizeof(int));
        ee->b = malloc((size_t)(Km > 0 ? Km : 1)*sizeof(double));
        memcpy(ee->b, th, (size_t)Km*sizeof(double));
        ee->V = malloc((size_t)(Km > 0 ? Km : 1)*(Km > 0 ? Km : 1)*sizeof(double));
        memcpy(ee->V, V, (size_t)Km*Km*sizeof(double));
        ee->N = nper;
        ee->use_z = 1;
        ee->df_r = (int)(nper - nf);
        ee->df_m = nf;
        ee->has_cons = 0;
        ee->se_kind = SE_CLASSICAL;
        ee->nobs_at_fit = nobs;
        ee->used = calloc(nobs ? nobs : 1, 1);
        for(long t = 0; t < Tn; t++){
            int any = 0;
            for(int e = 0; e < sp.ny; e++) if(!isnan(sp.y[(size_t)e*Tn + t])) any = 1;
            if(any) ee->used[first + t] = 1;
        }
        snprintf(ee->fitted_frame, 33, "%s", f->name);
        est_free(c->ws->last_est);
        c->ws->last_est = ee;
        store_coef_macros(ee, &c->ip->rret);
        sp_alias_model(&c->ip->rret, mnames, Km, ee->b, ee->V, Km);
        g_em.valid = 1; g_em.serial = ee->serial;
        char bb[40];
        snprintf(bb, sizeof bb, "%.17g", ll);   mac_set(&c->ip->rret, "e(ll)", bb);
        snprintf(bb, sizeof bb, "%ld", nper);   mac_set(&c->ip->rret, "e(N)", bb);
        snprintf(bb, sizeof bb, "%d", nf);      mac_set(&c->ip->rret, "e(rank)", bb);
        snprintf(bb, sizeof bb, "%d", Km);      mac_set(&c->ip->rret, "e(k)", bb);
        snprintf(bb, sizeof bb, "%d", iters);   mac_set(&c->ip->rret, "e(ic)", bb);
    }
    free(V);
    em_free(spp); free(spp); free(mnames);
    #undef sp
    #undef EM_FAIL
    return 0;
}

/* predict NAME [NAME2 ...] | stub*, states smethod(smooth) [equation(states)] [rmse(names | stub*)]
 * after a model written in the error form: the smoothed states, and
 * with rmse() the square roots of their variances, in the rows of the
 * estimation sample. */
/* predict after sspace for the observed variables (v1.6.110):
 *   xb         the constant and the variables of the equation, and Z times the state
 *   residuals  the variable less xb
 *   rstandard  the one-step residuals made to have unit variance
 * each from the states of smethod(): given the periods before (onestep),
 * up to (filter) or all (smooth).  As for the states, the periods in
 * which a state is still diffuse have no value under onestep and filter.
 * rmse(): the root of Z P Z' + H, P the variance of the state by the
 * method, for xb and the residuals alike (Stata's, run 35).  Takes keep,
 * and frees it. */
static int sspace_predict_obs(Cmd *c, int stat, int method, char *keep)
{
    Frame *f = c->f;
    int m = g_em.m, ny = g_em.ny; long Tn = g_em.Tn;
    static const char *const sname[] = { "states", "xb", "residuals", "rstandard" };
    #define PO_FAIL(code) do { free(keep); return (code); } while(0)
    if(stat == 3 && method != 0){
        /* Stata's 184 (run 35); tea said 198 */
        tea_err("predict: rstandard is from the one-step residuals; it may not be combined with smethod(%s)\n",
                method == 1 ? "filter" : "smooth"); PO_FAIL(184); }
    int which[SP_MAXY], nw = 0;
    char eqa[300] = "";
    if(opt_value(c->options, "equation", eqa, sizeof eqa) && eqa[0]){
        for(char *t = strtok(eqa, " ,\t"); t; t = strtok(NULL, " ,\t")){
            int idx = -1;
            for(int k = 0; k < ny; k++) if(!strcmp(g_em.ynames[k], t)) idx = k;
            if(idx < 0){
                int st = 0;
                for(int k = 0; k < m; k++) if(!strcmp(g_em.snames[k], t)) st = 1;
                if(st) tea_err("predict: equation(%s): %s is a state; %s is for the observed variables (predict NAME, states equation(%s))\n",
                               t, t, sname[stat], t);
                else tea_err("predict: equation(%s): no such observation equation\n", t);
                PO_FAIL(303);
            }
            if(nw >= SP_MAXY){ tea_err("predict: too many equations\n"); PO_FAIL(198); }
            which[nw++] = idx;
        }
    }
    char names[SP_MAXY][33], rnames[SP_MAXY][33]; int nn = 0, nr = 0;
    {
        char vl[512]; snprintf(vl, sizeof vl, "%s", c->varlist);
        for(char *t = strtok(vl, " \t"); t; t = strtok(NULL, " \t")){
            if(!strcmp(t, "double") || !strcmp(t, "float") || !strcmp(t, "long") || !strcmp(t, "int") || !strcmp(t, "byte")) continue;
            size_t L = strlen(t);
            if(L > 1 && t[L-1] == '*'){
                int k = nw ? nw : ny;
                for(int j = 0; j < k && nn < SP_MAXY; j++) snprintf(names[nn++], 33, "%.*s%d", (int)(L-1 > 28 ? 28 : L-1), t, j+1);
            } else if(nn < SP_MAXY) snprintf(names[nn++], 33, "%.32s", t);
            else { tea_err("predict: too many names\n"); PO_FAIL(103); }
        }
    }
    if(!nn){ tea_err("predict: new variable name required\n"); PO_FAIL(198); }
    if(!nw){ for(int j = 0; j < nn && j < ny; j++) which[nw++] = j; }
    if(nn != nw){ tea_err("predict: %d name%s for %d equation%s\n", nn, nn == 1 ? "" : "s", nw, nw == 1 ? "" : "s"); PO_FAIL(nn < nw ? 102 : 103); }
    char ra[300] = "";
    if(opt_value(c->options, "rmse", ra, sizeof ra) && ra[0]){
        for(char *t = strtok(ra, " ,\t"); t; t = strtok(NULL, " ,\t")){
            size_t L = strlen(t);
            if(L > 1 && t[L-1] == '*'){
                for(int j = 0; j < nw && nr < SP_MAXY; j++) snprintf(rnames[nr++], 33, "%.*s%d", (int)(L-1 > 28 ? 28 : L-1), t, j+1);
            } else if(nr < SP_MAXY) snprintf(rnames[nr++], 33, "%.32s", t);
        }
        if(nr != nw){ tea_err("predict: rmse(): %d name%s for %d equation%s\n", nr, nr == 1 ? "" : "s", nw, nw == 1 ? "" : "s"); PO_FAIL(nr < nw ? 102 : 103); }
    }
    for(int j = 0; j < nn; j++) if(var_find(f, names[j]) >= 0){ tea_err("predict: %s already exists\n", names[j]); PO_FAIL(110); }
    for(int j = 0; j < nr; j++) if(var_find(f, rnames[j]) >= 0){ tea_err("predict: %s already exists\n", rnames[j]); PO_FAIL(110); }
    for(int j = 0; j < nn; j++) for(int k = 0; k < nr; k++) if(!strcmp(names[j], rnames[k])){ tea_err("predict: %s twice\n", names[j]); PO_FAIL(110); }
    double a1[SP_MAXS] = {0};
    SSModel M = { m, ny, g_em.r, g_em.Z, g_em.Hd, g_em.T, g_em.R, g_em.Q, a1, g_em.Pst, g_em.Pinf };
    double *ahat = malloc((size_t)Tn*m*sizeof(double));
    double *Vt = malloc((size_t)Tn*m*m*sizeof(double));
    double *Vinf = calloc((size_t)Tn*m*m, sizeof(double));
    char *dif = calloc((size_t)(Tn > 0 ? Tn : 1), 1);
    if(method == 2) ss_smooth(&M, g_em.w, Tn, ahat, Vt, NULL, NULL);
    else {
        SSFilterOut fo = {0};
        fo.Pip = Vinf;
        if(method == 0){ fo.ap = ahat; fo.Pp = Vt; }
        else           { fo.af = ahat; fo.Pf = Vt; }
        ss_filter(&M, g_em.w, Tn, &fo);
        for(long t = 0; t < Tn; t++)
            for(int q = 0; q < m*m; q++) if(fabs(Vinf[(size_t)t*m*m + q]) > 1e-9){ dif[t] = 1; break; }
    }
    if(g_em.dpath) for(long q = 0; q < Tn*m; q++) ahat[q] += g_em.dpath[q];
    /* out[e][t], se[e][t] for every equation; then the ones asked for */
    double *out = malloc((size_t)ny*Tn*sizeof(double)), *se = malloc((size_t)ny*Tn*sizeof(double));
    for(long t = 0; t < Tn; t++){
        const double *a = ahat + (size_t)t*m, *P = Vt + (size_t)t*m*m;
        double xb[SP_MAXY], F[SP_MAXY*SP_MAXY], ZP[SP_MAXY*SP_MAXS];
        for(int e = 0; e < ny; e++){
            double v = g_em.det[(size_t)e*Tn + t];
            for(int j = 0; j < m; j++) v += g_em.Z[(size_t)j*ny + e]*a[j];
            xb[e] = v;
            for(int j = 0; j < m; j++){
                double q = 0;
                for(int k = 0; k < m; k++) q += g_em.Z[(size_t)k*ny + e]*P[(size_t)j*m + k];
                ZP[(size_t)j*ny + e] = q;
            }
        }
        for(int e = 0; e < ny; e++) for(int e2 = 0; e2 < ny; e2++){
            double q = 0;
            for(int j = 0; j < m; j++) q += ZP[(size_t)j*ny + e]*g_em.Z[(size_t)j*ny + e2];
            F[(size_t)e2*ny + e] = q;                                   /* Z P Z' */
        }
        for(int e = 0; e < ny; e++){
            size_t at = (size_t)e*Tn + t;
            double yv = g_em.y[at], zpz = F[(size_t)e*ny + e];
            out[at] = se[at] = NAN;
            if(dif[t]) continue;
            /* rmse(): Stata's, for xb and for the residuals alike and with
             * every smethod(), is the root of Z P Z' + H, P the variance of
             * the state by that method (run 35).  Until 1.6.111 tea gave
             * Z P Z' alone for xb, and nothing for the residuals but one-step. */
            double v = zpz + g_em.Hd[e];
            if(stat == 1){ out[at] = xb[e]; se[at] = v > 0 ? sqrt(v) : 0.0; }
            else if(stat == 2){
                if(!isnan(yv)) out[at] = yv - xb[e];
                se[at] = v > 0 ? sqrt(v) : 0.0;
            }
        }
        if(stat == 3 && !dif[t]){
            /* the residuals of the period that are there, through the
             * inverse of the Cholesky factor of their variance */
            int ix[SP_MAXY], k = 0;
            for(int e = 0; e < ny; e++) if(!isnan(g_em.y[(size_t)e*Tn + t])) ix[k++] = e;
            if(k){
                double L[SP_MAXY*SP_MAXY], v[SP_MAXY];
                for(int a2 = 0; a2 < k; a2++){
                    v[a2] = g_em.y[(size_t)ix[a2]*Tn + t] - xb[ix[a2]];
                    for(int b2 = 0; b2 < k; b2++)
                        L[(size_t)b2*k + a2] = F[(size_t)ix[b2]*ny + ix[a2]] + (a2 == b2 ? g_em.Hd[ix[a2]] : 0.0);
                }
                if(LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'L', k, L, k) == 0){
                    for(int a2 = 0; a2 < k; a2++){                 /* L z = v, forward */
                        double q = v[a2];
                        for(int b2 = 0; b2 < a2; b2++) q -= L[(size_t)b2*k + a2]*v[b2];
                        v[a2] = q/L[(size_t)a2*k + a2];
                    }
                    for(int a2 = 0; a2 < k; a2++){ out[(size_t)ix[a2]*Tn + t] = v[a2]; se[(size_t)ix[a2]*Tn + t] = 1.0; }
                }
            }
        }
    }
    size_t miss = 0; int bad = 0;
    for(int j = 0; j < nw && !bad; j++){
        Variable *nv = var_add(f, names[j], VT_NUM);
        if(!nv){ bad = 1; break; }
        for(size_t r = 0; r < f->nobs; r++) nv->num[r] = SV_MISS;
        for(long t = 0; t < Tn; t++){
            double v = out[(size_t)which[j]*Tn + t];
            if(keep[g_em.first + t] && !isnan(v)) nv->num[g_em.first + t] = v;
        }
        if(j == 0) for(size_t r = 0; r < f->nobs; r++) if(sv_is_miss(nv->num[r])) miss++;
    }
    for(int j = 0; j < nr && !bad; j++){
        Variable *nv = var_add(f, rnames[j], VT_NUM);
        if(!nv){ bad = 1; break; }
        for(size_t r = 0; r < f->nobs; r++) nv->num[r] = SV_MISS;
        for(long t = 0; t < Tn; t++){
            double v = se[(size_t)which[j]*Tn + t];
            if(keep[g_em.first + t] && !isnan(v)) nv->num[g_em.first + t] = v;
        }
    }
    free(ahat); free(Vt); free(Vinf); free(dif); free(out); free(se); free(keep);
    #undef PO_FAIL
    if(bad) return 111;
    if(!c->quiet && miss) printf("(%zu missing value%s generated)\n", miss, miss == 1 ? "" : "s");
    return 0;
}

int sspace_predict(Cmd *c, Estimates *e);
int sspace_predict(Cmd *c, Estimates *e)
{
    if(!g_em.valid || g_em.serial != e->serial){
        tea_err("predict: after sspace, predict is for a model written in the error form (with e. terms),\n"
                "         and that fit must be the last one; for the others, sspace's smstates(stub) saves the smoothed states\n");
        return 301;
    }
    Frame *f = c->f;
    if(f->nobs != g_em.nobs){ tea_err("predict: the data have changed since sspace was run (run it again)\n"); return 459; }
    /* The statistic (v1.6.110): xb, the default as in Stata, residuals
     * and rstandard are for the observed variables; states for the
     * states.  Until 1.6.109 only states was there. */
    int stat = 0;                                   /* 0 states, 1 xb, 2 residuals, 3 rstandard */
    {
        int n = 0;
        if(opt_present(c->options, "states")){ stat = 0; n++; }
        if(opt_present(c->options, "xb")){ stat = 1; n++; }
        if(opt_present(c->options, "residuals") || opt_present(c->options, "resid") || opt_present(c->options, "res")){ stat = 2; n++; }
        if(opt_present(c->options, "rstandard") || opt_present(c->options, "rsta")){ stat = 3; n++; }
        if(n == 0) stat = 1;
        if(n > 1){ tea_err("predict: one of xb, states, residuals, rstandard\n"); return 198; }
        if(opt_present(c->options, "dynamic")){
            tea_err("predict: dynamic() after sspace is not built in tea\n"); return 198; }
    }
    /* smethod: the state of a period given the data before it (onestep,
     * the default, as in Stata), up to it (filter), or all of them (smooth) */
    char sm[32] = ""; int method = 0;
    if(opt_value(c->options, "smethod", sm, sizeof sm) && sm[0]){
        size_t L = strlen(sm);
        if(L >= 2 && !strncmp(sm, "onestep", L)) method = 0;
        else if(L >= 2 && !strncmp(sm, "filter", L)) method = 1;
        else if(L >= 2 && !strncmp(sm, "smooth", L)) method = 2;
        else { tea_err("predict: smethod(%s): onestep, filter or smooth\n", sm); return 198; }
    }
    /* if and in: the rows that get a value (the states are computed on the estimation sample as a whole) */
    char *keep = malloc(f->nobs ? f->nobs : 1);
    {
        Node *ifn = NULL;
        if(c->ifexp[0]){
            const char *perr = NULL;
            ifn = expr_parse(c->ifexp, f, &perr);
            if(!ifn){ tea_err("predict: if: %s\n", perr ? perr : c->ifexp); free(keep); return 198; }
        }
        EvalCtx ec = {0}; ec.f = f;
        for(size_t r = 0; r < f->nobs; r++){
            int k = 1;
            if(c->in_lo > 0 && (long)r+1 < c->in_lo) k = 0;
            if(c->in_hi > 0 && (long)r+1 > c->in_hi) k = 0;
            if(k && ifn){
                ec.i = r; ec.n = (long)r+1; ec.N = (long)f->nobs;
                EVal v = expr_eval(ifn, &ec);
                k = !v.is_str && (sv_is_miss(v.num) || v.num != 0);
                eval_free(&v);
            }
            keep[r] = (char)k;
        }
        if(ifn) node_free(ifn);
        tsidx_free(ec.tsidx); accs_free(&ec.accs);
    }
    #define PRED_FAIL(code) do { free(keep); return (code); } while(0)
    int m = g_em.m;
    if(stat) return sspace_predict_obs(c, stat, method, keep);
    /* the states asked for */
    int which[SP_MAXS], nw = 0;
    char eqa[300] = "";
    if(opt_value(c->options, "equation", eqa, sizeof eqa) && eqa[0]){
        for(char *t = strtok(eqa, " ,\t"); t; t = strtok(NULL, " ,\t")){
            int idx = -1;
            for(int k = 0; k < m; k++) if(!strcmp(g_em.snames[k], t)) idx = k;
            if(idx < 0){ tea_err("predict: equation(%s): no such state\n", t); PRED_FAIL(303); }
            if(nw >= SP_MAXS){ tea_err("predict: too many states\n"); PRED_FAIL(198); }
            which[nw++] = idx;
        }
    }
    /* the names */
    char names[SP_MAXS][33], rnames[SP_MAXS][33]; int nn = 0, nr = 0;
    {
        char vl[512]; snprintf(vl, sizeof vl, "%s", c->varlist);
        for(char *t = strtok(vl, " \t"); t; t = strtok(NULL, " \t")){
            if(!strcmp(t, "double") || !strcmp(t, "float") || !strcmp(t, "long") || !strcmp(t, "int") || !strcmp(t, "byte")) continue;
            size_t L = strlen(t);
            if(L > 1 && t[L-1] == '*'){
                int k = nw ? nw : m;
                for(int j = 0; j < k && nn < SP_MAXS; j++) snprintf(names[nn++], 33, "%.*s%d", (int)(L-1 > 28 ? 28 : L-1), t, j+1);
            } else if(nn < SP_MAXS) snprintf(names[nn++], 33, "%.32s", t);
            else { tea_err("predict: too many names\n"); PRED_FAIL(103); }
        }
    }
    if(!nn){ tea_err("predict: new variable name required\n"); PRED_FAIL(198); }
    if(!nw){ for(int j = 0; j < nn && j < m; j++) which[nw++] = j; }
    if(nn != nw){ tea_err("predict: %d name%s for %d state%s\n", nn, nn == 1 ? "" : "s", nw, nw == 1 ? "" : "s"); PRED_FAIL(nn < nw ? 102 : 103); }
    char ra[300] = "";
    if(opt_value(c->options, "rmse", ra, sizeof ra) && ra[0]){
        for(char *t = strtok(ra, " ,\t"); t; t = strtok(NULL, " ,\t")){
            size_t L = strlen(t);
            if(L > 1 && t[L-1] == '*'){
                for(int j = 0; j < nw && nr < SP_MAXS; j++) snprintf(rnames[nr++], 33, "%.*s%d", (int)(L-1 > 28 ? 28 : L-1), t, j+1);
            } else if(nr < SP_MAXS) snprintf(rnames[nr++], 33, "%.32s", t);
        }
        if(nr != nw){ tea_err("predict: rmse(): %d name%s for %d state%s\n", nr, nr == 1 ? "" : "s", nw, nw == 1 ? "" : "s"); PRED_FAIL(nr < nw ? 102 : 103); }
    }
    for(int j = 0; j < nn; j++) if(var_find(f, names[j]) >= 0){ tea_err("predict: %s already exists\n", names[j]); PRED_FAIL(110); }
    for(int j = 0; j < nr; j++) if(var_find(f, rnames[j]) >= 0){ tea_err("predict: %s already exists\n", rnames[j]); PRED_FAIL(110); }
    for(int j = 0; j < nn; j++) for(int k = 0; k < nr; k++) if(!strcmp(names[j], rnames[k])){ tea_err("predict: %s twice\n", names[j]); PRED_FAIL(110); }
    double a1[SP_MAXS] = {0};
    SSModel M = { m, g_em.ny, g_em.r, g_em.Z, g_em.Hd, g_em.T, g_em.R, g_em.Q, a1, g_em.Pst, g_em.Pinf };
    long Tn = g_em.Tn;
    double *ahat = malloc((size_t)Tn*m*sizeof(double));
    double *Vt = malloc((size_t)Tn*m*m*sizeof(double));
    /* Under onestep and filter the periods in which a state is still
     * diffuse when the period begins have no value, state or rmse, as in
     * Stata (run 31: the first period of a local level is missing under
     * both).  v1.6.107 gave the filter's numbers there. */
    double *Vinf = calloc((size_t)Tn*m*m, sizeof(double));   /* the diffuse part of the variance as each period begins */
    char *dif = calloc((size_t)(Tn > 0 ? Tn : 1), 1);
    if(method == 2) ss_smooth(&M, g_em.w, Tn, ahat, Vt, NULL, NULL);
    else {
        SSFilterOut fo = {0};
        fo.Pip = Vinf;
        if(method == 0){ fo.ap = ahat; fo.Pp = Vt; }
        else           { fo.af = ahat; fo.Pf = Vt; }
        ss_filter(&M, g_em.w, Tn, &fo);
        for(long t = 0; t < Tn; t++)
            for(int q = 0; q < m*m; q++) if(fabs(Vinf[(size_t)t*m*m + q]) > 1e-9){ dif[t] = 1; break; }
    }
    if(g_em.dpath) for(long q = 0; q < Tn*m; q++) ahat[q] += g_em.dpath[q];
    size_t miss = 0;
    for(int j = 0; j < nw; j++){
        Variable *nv = var_add(f, names[j], VT_NUM);
        if(!nv){ free(ahat); free(Vt); free(Vinf); free(dif); PRED_FAIL(111); }
        for(size_t r = 0; r < f->nobs; r++) nv->num[r] = SV_MISS;
        for(long t = 0; t < Tn; t++) if(keep[g_em.first + t] && !dif[t]) nv->num[g_em.first + t] = ahat[(size_t)t*m + which[j]];
        if(j == 0) for(size_t r = 0; r < f->nobs; r++) if(sv_is_miss(nv->num[r])) miss++;
    }
    for(int j = 0; j < nr; j++){
        Variable *nv = var_add(f, rnames[j], VT_NUM);
        if(!nv){ free(ahat); free(Vt); free(Vinf); free(dif); PRED_FAIL(111); }
        for(size_t r = 0; r < f->nobs; r++) nv->num[r] = SV_MISS;
        for(long t = 0; t < Tn; t++){
            if(!keep[g_em.first + t] || dif[t]) continue;
            double v = Vt[(size_t)t*m*m + (size_t)which[j]*m + which[j]];
            nv->num[g_em.first + t] = v > 0 ? sqrt(v) : 0.0;
        }
    }
    free(ahat); free(Vt); free(Vinf); free(keep); free(dif);
    #undef PRED_FAIL
    if(!c->quiet && miss) printf("(%zu missing value%s generated)\n", miss, miss == 1 ? "" : "s");
    return 0;
}

int do_sspace(Cmd *c);
int do_sspace(Cmd *c)
{
    SpSpec sp; memset(&sp, 0, sizeof sp);
    /* ---- parse parenthesized equations ---- */
    char eqs[SP_MAXS + SP_MAXY][256]; int neq = 0;
    {
        const char *p = c->varlist; const char *st = NULL; int depth = 0;
        for(; *p; p++){
            if(*p == '('){ if(!depth) st = p+1; depth++; }
            else if(*p == ')'){
                depth--;
                if(!depth && st && neq < SP_MAXS + SP_MAXY)
                    snprintf(eqs[neq++], 256, "%.*s", (int)(p-st), st);
            }
        }
        if(neq < 2){
            tea_err("sspace: need at least one state and one observation equation\n");
            return 198;
        }
    }
    /* a model written with e. terms: the error form */
    if(em_has_error_terms(eqs, neq)) return sspace_errform(c, eqs, neq);
    if(c->ifexp[0] || c->in_lo > 0 || c->in_hi > 0){
        tea_err("sspace: if and in are available for a model written in the error form (with e. terms);\n"
                "        this one, in the covariance form, is fitted on all the data\n");
        return 198;
    }
    g_em.valid = 0;
    /* two passes: register state names first */
    int is_state[SP_MAXS + SP_MAXY] = {0};
    for(int e = 0; e < neq; e++){
        char *comma = strchr(eqs[e], ',');
        if(comma && strstr(comma+1, "state")){
            is_state[e] = 1;
            if(sp.ns >= SP_MAXS){ tea_err("sspace: too many state equations\n"); return 198; }
            char head[256];
            snprintf(head, sizeof head, "%.*s", (int)(comma - eqs[e]), eqs[e]);
            char *tok = strtok(head, " \t");
            if(!tok){ tea_err("sspace: empty state equation\n"); return 198; }
            snprintf(sp.snames[sp.ns], 33, "%s", tok);
            sp.serr[sp.ns] = strstr(comma+1, "noerror") ? 0 : 1;
            sp.scons[sp.ns] = !(em_opt_word(comma+1, "noconstant") || em_opt_word(comma+1, "nocons"));
            if(sp.scons[sp.ns]) sp.nscons++;
            sp.ns++;
        }
    }
    if(!sp.ns){ tea_err("sspace: no state equations (mark with `, state')\n"); return 198; }
    /* second pass: fill loadings/transitions, obs eqs */
    int si = 0;
    for(int e = 0; e < neq; e++){
        char *comma = strchr(eqs[e], ',');
        char head[256];
        if(comma) snprintf(head, sizeof head, "%.*s", (int)(comma - eqs[e]), eqs[e]);
        else snprintf(head, sizeof head, "%s", eqs[e]);
        char *tok = strtok(head, " \t");
        if(is_state[e]){
            tok = strtok(NULL, " \t");    /* skip own name */
            while(tok){
                if(strncmp(tok, "L.", 2)){
                    tea_err("sspace: state equation %s: only L.state terms allowed (got %s)\n",
                            sp.snames[si], tok);
                    return 198;
                }
                int idx = sp_state_idx(&sp, tok+2);
                if(idx < 0){ tea_err("sspace: unknown state %s\n", tok+2); return 198; }
                if(sp.ntr[si] >= SP_MAXS){ tea_err("sspace: too many terms\n"); return 198; }
                sp.tr[si][sp.ntr[si]++] = idx;
                tok = strtok(NULL, " \t");
            }
            si++;
        } else {
            if(sp.ny >= SP_MAXY){ tea_err("sspace: too many observation equations\n"); return 198; }
            int e2 = sp.ny;
            int vi = var_find(c->f, tok);
            if(vi < 0){ tea_err("sspace: variable %s not found\n", tok); return 198; }
            sp.yi[e2] = vi;
            sp.yerr[e2] = comma && strstr(comma+1, "noerror") ? 0 : 1;
            sp.ycons[e2] = comma && strstr(comma+1, "nocons") ? 0 : 1;
            tok = strtok(NULL, " \t");
            while(tok){
                int idx = sp_state_idx(&sp, tok);
                if(idx < 0){ tea_err("sspace: obs equation %s: unknown state %s\n",
                                     c->f->vars[vi].name, tok); return 198; }
                if(sp.nld[e2] >= SP_MAXS){ tea_err("sspace: too many terms\n"); return 198; }
                sp.ld[e2][sp.nld[e2]++] = idx;
                tok = strtok(NULL, " \t");
            }
            sp.ny++;
        }
    }
    if(!sp.ny){ tea_err("sspace: no observation equations\n"); return 198; }
    /* options */
    char cvs[16] = "";
    if(opt_value(c->options, "covstate", cvs, sizeof cvs)){
        if(!strcmp(cvs, "diagonal")) sp.covstate_diag = 1;
        else if(strcmp(cvs, "identity")){
            tea_err("sspace: covstate(identity|diagonal) only\n"); return 198;
        }
    }
    sp.diffuse = opt_present(c->options, "diffuse") ? 1 : 0;
        char cvo[16] = "";
    if(opt_value(c->options, "covobs", cvo, sizeof cvo) && strcmp(cvo, "diagonal")){
        tea_err("sspace: covobs(diagonal) only (H must be diagonal; DESIGN_SSPACE.md §1)\n");
        return 198;
    }
    /* ---- parameter layout ---- */
    /* The order of e(b) is Stata's (v1.6.110; the probe of run 33): the
     * state equations first, each with its lagged states and then its
     * constant; then the observation equations, each with its states and
     * then its constant; then the variances.  Until 1.6.109 the
     * observation equations came first. */
    int Km = 0;
    for(int s = 0; s < sp.ns; s++){
        for(int j = 0; j < sp.ntr[s]; j++) sp.i_tr[s][j] = Km++;
        sp.i_sc[s] = sp.scons[s] ? Km++ : -1;
    }
    for(int e = 0; e < sp.ny; e++){
        for(int j = 0; j < sp.nld[e]; j++) sp.i_ld[e][j] = Km++;
        sp.i_c[e] = sp.ycons[e] ? Km++ : -1;
    }
    sp.Km = Km;
    sp.nvar_s = 0;
    for(int s = 0; s < sp.ns; s++)
        sp.v_s[s] = (sp.serr[s] && sp.covstate_diag) ? sp.nvar_s++ : -1;
    sp.nvar_y = 0;
    for(int e = 0; e < sp.ny; e++)
        sp.v_y[e] = sp.yerr[e] ? sp.nvar_s + sp.nvar_y++ : -1;
    int nvar = sp.nvar_s + sp.nvar_y;
    if(Km + nvar > SP_MAXPAR){ tea_err("sspace: model too large\n"); return 198; }
    char (*mnames)[33] = calloc(Km, 33);
    for(int e = 0; e < sp.ny; e++){
        const char *yn = c->f->vars[sp.yi[e]].name;
        for(int j = 0; j < sp.nld[e]; j++)
            snprintf(mnames[sp.i_ld[e][j]], 33, "[%s]%s", yn, sp.snames[sp.ld[e][j]]);
        if(sp.ycons[e]) snprintf(mnames[sp.i_c[e]], 33, "[%s]_cons", yn);
    }
    for(int s = 0; s < sp.ns; s++)
        for(int j = 0; j < sp.ntr[s]; j++)
            snprintf(mnames[sp.i_tr[s][j]], 33, "[%s]L.%s",
                     sp.snames[s], sp.snames[sp.tr[s][j]]);
    for(int s = 0; s < sp.ns; s++)
        if(sp.scons[s]) snprintf(mnames[sp.i_sc[s]], 33, "[%s]_cons", sp.snames[s]);
    /* ---- constraints ---- */
    char cnl[256] = "";
    sp.ncns = 0;
    for(int i = 0; i < nvar; i++){ sp.vslot[i] = i; sp.vbase[i] = 0.0; }
    sp.nvo = nvar;
    if(opt_value(c->options, "constraints", cnl, sizeof cnl) && cnl[0]){
        /* The variances are parameters a constraint can name, under Stata's
         * names (v1.6.112): [/state]var(lev) = 1444 fixes one, and
         * [/state]var(lev) = 0.01*[/observable]var(flow) ties two.  The
         * constraints are read over the coefficients and the variances
         * together, then split: those on the coefficients as before. */
        int Kx = Km + nvar;
        char (*xn)[33] = calloc(Kx > 0 ? Kx : 1, 33);
        memcpy(xn, mnames, (size_t)Km*33);
        for(int s = 0; s < sp.ns; s++) if(sp.v_s[s] >= 0) snprintf(xn[Km + sp.v_s[s]], 33, "[/state]var(%.20s)", sp.snames[s]);
        for(int e = 0; e < sp.ny; e++) if(sp.v_y[e] >= 0) snprintf(xn[Km + sp.v_y[e]], 33, "[/observable]var(%.16s)", c->f->vars[sp.yi[e]].name);
        double *R = NULL, *r = NULL; int nc = 0;
        if(cns_build(c->ws, cnl, (const char (*)[33])xn, Kx, &R, &r, &nc)){
            free(xn); free(mnames); return 198;
        }
        double *Rt = calloc((size_t)(nc > 0 ? nc : 1)*(Km > 0 ? Km : 1), sizeof(double)), *rt = calloc(nc > 0 ? nc : 1, sizeof(double));
        int nct = 0, bad = 0;
        /* The constraints on the variances are relations between their
         * logarithms: one fixed, or two a fixed distance apart.  Kept as a
         * forest: log v[i] = log v[par[i]] + off[i]; a root is free or has
         * its logarithm in fixl[].  A constraint that says again what the
         * others say is taken; one that contradicts them is an error. */
        int par[SP_MAXPAR]; double off[SP_MAXPAR], fixl[SP_MAXPAR];
        for(int i = 0; i < nvar; i++){ par[i] = i; off[i] = 0.0; fixl[i] = NAN; }
        #define VC_FIND(i, root, acc) do { (root) = (i); (acc) = 0.0; \
            while(par[(root)] != (root)){ (acc) += off[(root)]; (root) = par[(root)]; } } while(0)
        for(int i = 0; i < nc && !bad; i++){
            int nzt = 0, nzv = 0, v1 = -1, v2 = -1;
            for(int k = 0; k < Km; k++) if(R[(size_t)k*nc + i] != 0) nzt++;
            for(int k = 0; k < nvar; k++) if(R[(size_t)(Km + k)*nc + i] != 0){ if(nzv == 0) v1 = k; else v2 = k; nzv++; }
            if(nzv == 0){ nct++; continue; }
            double a1 = R[(size_t)(Km + v1)*nc + i];
            if(nzt == 0 && nzv == 1){
                double val = r[i]/a1;
                if(!(val > 0) || !isfinite(val)){
                    tea_err("sspace: %s is fixed at %g; a variance is positive (an equation without an error has noerror)\n", xn[Km + v1], val + 0.0);
                    bad = 1; break; }
                int r1; double o1; VC_FIND(v1, r1, o1);
                double want = log(val) - o1;
                if(!isnan(fixl[r1]) && fabs(fixl[r1] - want) > 1e-9){
                    tea_err("sspace: the constraints give %s two values, %g and %g\n", xn[Km + v1], exp(fixl[r1] + o1), val); bad = 1; break; }
                fixl[r1] = want;
            } else if(nzt == 0 && nzv == 2 && r[i] == 0){
                double a2 = R[(size_t)(Km + v2)*nc + i];
                if(!(-a2/a1 > 0)){
                    tea_err("sspace: a constraint ties %s to %s with a negative ratio\n", xn[Km + v1], xn[Km + v2]); bad = 1; break; }
                double lr = log(-a2/a1);                      /* log v1 = lr + log v2 */
                int r1, r2; double o1, o2; VC_FIND(v1, r1, o1); VC_FIND(v2, r2, o2);
                if(r1 == r2){
                    if(fabs(o1 - (lr + o2)) > 1e-9){
                        tea_err("sspace: the constraints give two ratios of %s to %s\n", xn[Km + v1], xn[Km + v2]); bad = 1; break; }
                } else {
                    double d = lr + o2 - o1;                  /* log v[r1] = log v[r2] + d */
                    if(!isnan(fixl[r1])){
                        double want = fixl[r1] - d;
                        if(!isnan(fixl[r2]) && fabs(fixl[r2] - want) > 1e-9){
                            tea_err("sspace: the constraints fix %s and %s and give them another ratio\n", xn[Km + v1], xn[Km + v2]); bad = 1; break; }
                        fixl[r2] = want; fixl[r1] = NAN;
                    }
                    par[r1] = r2; off[r1] = d;
                }
            } else {
                tea_err("sspace: a constraint on a variance fixes it at a number or ties it to one other variance by a ratio;\n"
                        "        one that mixes variances with coefficients, or three variances, is not built\n");
                bad = 1; break;
            }
        }
        /* the rows on the coefficients */
        if(!bad){
            int q = 0;
            for(int i = 0; i < nc; i++){
                int nzv = 0;
                for(int k = 0; k < nvar; k++) if(R[(size_t)(Km + k)*nc + i] != 0) nzv++;
                if(nzv) continue;
                for(int k = 0; k < Km; k++) Rt[(size_t)k*nct + q] = R[(size_t)k*nc + i];
                rt[q] = r[i]; q++;
            }
        }
        free(R); free(r); free(xn);
        if(bad){ free(Rt); free(rt); free(mnames); return 198; }
        {
            int slot_of[SP_MAXPAR], ns2 = 0;
            for(int i = 0; i < nvar; i++) slot_of[i] = -1;
            for(int i = 0; i < nvar; i++){
                int r1; double o1; VC_FIND(i, r1, o1);
                if(!isnan(fixl[r1])){ sp.vslot[i] = -1; sp.vbase[i] = 0.5*(fixl[r1] + o1); }
                else {
                    if(slot_of[r1] < 0) slot_of[r1] = ns2++;
                    sp.vslot[i] = slot_of[r1]; sp.vbase[i] = 0.5*o1;
                }
            }
            sp.nvo = ns2;
        }
        #undef VC_FIND
        int nvc = nvar - sp.nvo;
        sp.tp = calloc(Km > 0 ? Km : 1, sizeof(double));
        if(nct > 0){
            int rk = cns_nullspace(Rt, rt, nct, Km, sp.tp, &sp.Nb, &sp.nfree);
            if(rk < 0){ tea_err("sspace: constraint decomposition failed\n");
                free(Rt); free(rt); free(sp.tp); free(mnames); return 198; }
            sp.ncns = rk;
        } else {
            sp.Nb = calloc((size_t)(Km > 0 ? Km : 1)*(Km > 0 ? Km : 1), sizeof(double));
            for(int i = 0; i < Km; i++) sp.Nb[(size_t)i*Km + i] = 1.0;
            sp.nfree = Km;
        }
        free(Rt); free(rt);
        sp.ncns += nvc;
    } else {
        sp.tp = calloc(Km, sizeof(double));
        sp.Nb = calloc((size_t)Km*Km, sizeof(double));
        for(int i = 0; i < Km; i++) sp.Nb[(size_t)i*Km + i] = 1.0;
        sp.nfree = Km;
    }
    int Kp = sp.nfree + sp.nvo;
    /* ---- sample ---- */
    if(c->f->ts_time < 0){ tea_err("sspace: data not tsset\n");
        free(sp.tp); free(sp.Nb); free(mnames); return 111; }
    if(c->f->ts_panel >= 0){ tea_err("sspace: panel data not supported\n");
        free(sp.tp); free(sp.Nb); free(mnames); return 111; }
    Variable *tv = &c->f->vars[c->f->ts_time];
    long first = -1, last = -1;
    for(size_t r2 = 0; r2 < c->f->nobs; r2++){
        if(sv_is_miss(tv->num[r2])) continue;
        if(first < 0) first = (long)r2;
        last = (long)r2;
    }
    if(first < 0){ tea_err("sspace: no observations\n");
        free(sp.tp); free(sp.Nb); free(mnames); return 2000; }
    for(long r2 = first; r2 < last; r2++)
        if(tv->num[r2+1] != tv->num[r2] + c->f->ts_delta){
            tea_err("sspace: time variable has gaps\n");
            free(sp.tp); free(sp.Nb); free(mnames); return 111; }
    long Tn = last - first + 1;
    double *y = malloc((size_t)sp.ny*Tn*sizeof(double));
    long nobs_scalar = 0;
    double ymean[SP_MAXY] = {0}, ysd[SP_MAXY] = {0}; long ycnt[SP_MAXY] = {0};
    for(int e = 0; e < sp.ny; e++){
        for(long t = 0; t < Tn; t++){
            double v = c->f->vars[sp.yi[e]].num[first+t];
            if(sv_is_miss(v)) y[(size_t)e*Tn + t] = NAN;
            else { y[(size_t)e*Tn + t] = v; ymean[e] += v; ycnt[e]++; nobs_scalar++; }
        }
        ymean[e] /= ycnt[e] > 0 ? ycnt[e] : 1;
        for(long t = 0; t < Tn; t++){
            double v = y[(size_t)e*Tn + t];
            if(!isnan(v)) ysd[e] += (v-ymean[e])*(v-ymean[e]);
        }
        ysd[e] = sqrt(ysd[e]/(ycnt[e] > 1 ? ycnt[e]-1 : 1));
    }
    sp.y = y; sp.Tn = Tn;
    /* ---- deterministic starting values ---- */
    double th0[SP_MAXPAR] = {0};
    for(int e = 0; e < sp.ny; e++){
        for(int j = 0; j < sp.nld[e]; j++) th0[sp.i_ld[e][j]] = 1.0;
        if(sp.ycons[e]) th0[sp.i_c[e]] = ymean[e];
    }
    for(int s = 0; s < sp.ns; s++)
        for(int j = 0; j < sp.ntr[s]; j++)
            th0[sp.i_tr[s][j]] = sp.tr[s][j] == s ? 0.5 : 0.1;
    double lv0[SP_MAXPAR];
    for(int s = 0; s < sp.ns; s++) if(sp.v_s[s] >= 0)
        lv0[sp.v_s[s]] = log(0.7*(ysd[0] > 0 ? ysd[0] : 1.0));
    for(int e = 0; e < sp.ny; e++) if(sp.v_y[e] >= 0)
        lv0[sp.v_y[e]] = log(0.5*(ysd[e] > 0 ? ysd[e] : 1.0));
    /* ---- BFGS2 multistart ---- */
    double psi[SP_MAXPAR]; double ll = -1e300;
    memset(psi, 0, sizeof psi);
    if(Kp == 0){
        /* constraints fix everything: the filter runs once (as the error form does; Stata returns 3200) */
        gsl_vector_view v0 = gsl_vector_view_array(psi, 1);
        ll = -sp_negll(&v0.vector, &sp);
    } else {
        double s0[SP_MAXPAR];
        sp_theta_to_psi(&sp, th0, s0);
        gsl_multimin_function_fdf F =
            { sp_negll, sp_negll_df, sp_negll_fdf, (size_t)Kp, &sp };
        for(int st2 = 0; st2 < 3; st2++){
            gsl_multimin_fdfminimizer *mz =
                gsl_multimin_fdfminimizer_alloc(
                    gsl_multimin_fdfminimizer_vector_bfgs2, Kp);
            gsl_vector *x0 = gsl_vector_alloc(Kp);
            double scal = st2 == 0 ? 1.0 : (st2 == 1 ? 0.5 : 1.5);
            for(int j = 0; j < sp.nfree; j++) gsl_vector_set(x0, j, s0[j]*scal);
            for(int i = 0; i < nvar; i++) if(sp.vslot[i] >= 0)
                gsl_vector_set(x0, (size_t)(sp.nfree + sp.vslot[i]), lv0[i] - sp.vbase[i] + (st2 == 2 ? -1.0 : 0.0));
            gsl_multimin_fdfminimizer_set(mz, &F, x0, 0.1, 1e-4);
            int status = GSL_CONTINUE, it = 0;
            double f_prev = 1e300;
            while(status == GSL_CONTINUE && it < 400){
                it++;
                status = gsl_multimin_fdfminimizer_iterate(mz);
                if(status) break;
                if(fabs(f_prev - mz->f) < 1e-10*(1.0 + fabs(mz->f))) break;
                f_prev = mz->f;
                status = gsl_multimin_test_gradient(mz->gradient, 1e-6);
            }
            if(-mz->f > ll){
                ll = -mz->f;
                for(int j = 0; j < Kp; j++) psi[j] = gsl_vector_get(mz->x, j);
            }
            gsl_multimin_fdfminimizer_free(mz);
            gsl_vector_free(x0);
        }
    }
    if(!(ll > -1e29)){
        /* no value of the likelihood at any start: an error, not a table (v1.6.109) */
        tea_err("sspace: the likelihood could not be evaluated at any of the starting values\n");
        free(mnames); free(sp.tp); free(sp.Nb); free(y);
        return 430;
    }
    double th[SP_MAXPAR];
    for(int i = 0; i < Km; i++){
        th[i] = sp.tp[i];
        for(int j = 0; j < sp.nfree; j++) th[i] += sp.Nb[(size_t)j*Km + i]*psi[j];
    }
    double var_out[SP_MAXPAR];
    for(int i = 0; i < nvar; i++) var_out[i] = exp(2.0*(sp.vbase[i] + (sp.vslot[i] >= 0 ? psi[sp.nfree + sp.vslot[i]] : 0.0)));
    /* ---- OIM ---- */
    int Krep = Km + nvar;
    double *V = calloc((size_t)Krep*Krep, sizeof(double));
    if(Kp > 0){
        double *Hp = malloc((size_t)Kp*Kp*sizeof(double));
        double h = 1e-4;
        for(int i = 0; i < Kp; i++) for(int j = 0; j <= i; j++){
            double tpp[SP_MAXPAR], tpm[SP_MAXPAR], tmp2[SP_MAXPAR], tmm[SP_MAXPAR];
            memcpy(tpp, psi, sizeof psi); memcpy(tpm, psi, sizeof psi);
            memcpy(tmp2, psi, sizeof psi); memcpy(tmm, psi, sizeof psi);
            tpp[i] += h; tpp[j] += h;  tpm[i] += h; tpm[j] -= h;
            tmp2[i] -= h; tmp2[j] += h; tmm[i] -= h; tmm[j] -= h;
            gsl_vector_view vv2;
            double fpp, fpm, fmp, fmm;
            vv2 = gsl_vector_view_array(tpp, Kp); fpp = sp_negll(&vv2.vector, &sp);
            vv2 = gsl_vector_view_array(tpm, Kp); fpm = sp_negll(&vv2.vector, &sp);
            vv2 = gsl_vector_view_array(tmp2, Kp); fmp = sp_negll(&vv2.vector, &sp);
            vv2 = gsl_vector_view_array(tmm, Kp); fmm = sp_negll(&vv2.vector, &sp);
            Hp[(size_t)i*Kp + j] = Hp[(size_t)j*Kp + i] =
                (fpp - fpm - fmp + fmm)/(4*h*h);
        }
        int okH = (LAPACKE_dpotrf(LAPACK_COL_MAJOR, 'U', Kp, Hp, Kp) == 0)
               && (LAPACKE_dpotri(LAPACK_COL_MAJOR, 'U', Kp, Hp, Kp) == 0);
        if(!okH){
            tea_err("sspace: information matrix not positive definite — SEs unavailable"
                    " (is the model identified?  see constraints())\n");
        } else {
            for(int i = 0; i < Kp; i++) for(int j = i+1; j < Kp; j++)
                Hp[(size_t)i*Kp + j] = Hp[(size_t)j*Kp + i];
            double *J = calloc((size_t)Krep*Kp, sizeof(double));
            for(int i = 0; i < Km; i++)
                for(int j = 0; j < sp.nfree; j++)
                    J[(size_t)j*Krep + i] = sp.Nb[(size_t)j*Km + i];
            for(int i = 0; i < nvar; i++) if(sp.vslot[i] >= 0)
                J[(size_t)(sp.nfree + sp.vslot[i])*Krep + (Km + i)] = 2.0*var_out[i];
            double *JH = malloc((size_t)Krep*Kp*sizeof(double));
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasNoTrans, Krep, Kp, Kp,
                        1.0, J, Krep, Hp, Kp, 0.0, JH, Krep);
            cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, Krep, Krep, Kp,
                        1.0, JH, Krep, J, Krep, 0.0, V, Krep);
            free(J); free(JH);
        }
        free(Hp);
    }
    /* ---- output ---- */
    if(!c->quiet){
        printf("State-space model\n");
        printf("States: %d (%d stochastic)   Observation equations: %d\n",
               sp.ns, sp.nvar_s + (sp.covstate_diag ? 0 : 0), sp.ny);
        printf("\nSample: %ld periods (%ld scalar obs)          Log-likelihood = %.5f\n",
               Tn, nobs_scalar, ll);
        if(sp.ncns) printf("Constraints imposed: %d (rank)\n", sp.ncns);
        printf("------------------------------------------------------------------------------\n");
        printf("             |   Estimate  Std. error      z p-value     lower 95%%   upper 95%%\n");
        double zc = gsl_cdf_ugaussian_Pinv(0.975);
        char cureq[34] = "";
        for(int i = 0; i < Km; i++){
            char eqn[34], par[34];
            const char *br = strchr(mnames[i], ']');
            snprintf(eqn, sizeof eqn, "%.*s", (int)(br - mnames[i] - 1), mnames[i]+1);
            snprintf(par, sizeof par, "%s", br+1);
            if(strcmp(cureq, eqn)){
                printf("-------------+----------------------------------------------------------------\n");
                printf("%-12.12s |\n", eqn);
                snprintf(cureq, sizeof cureq, "%s", eqn);
            }
            double se = V[(size_t)i*Krep + i] > 0 ? sqrt(V[(size_t)i*Krep + i]) : 0;
            int constrained = 0;
            if(sp.ncns && se < 1e-12){
                double nn = 0;
                for(int j = 0; j < sp.nfree; j++)
                    nn += fabs(sp.Nb[(size_t)j*Km + i]);
                if(nn < 1e-10) constrained = 1;
            }
            if(constrained)
                printf("%12.12s | %10.6g  (constrained)\n", par, th[i]);
            else {
                double z = se > 0 ? th[i]/se : 0;
                printf("%12.12s | %10.6g  %10.6g %7.2f %6.3f    %10.6g  %10.6g\n",
                       par, th[i], se, z,
                       se > 0 ? 2.0*(1.0 - gsl_cdf_ugaussian_P(fabs(z))) : 1.0,
                       th[i] - zc*se, th[i] + zc*se);
            }
        }
        if(nvar){
            printf("-------------+----------------------------------------------------------------\n");
            printf("%-12.12s |\n", "Variance");
            int vi2 = 0;
            for(int s = 0; s < sp.ns; s++) if(sp.v_s[s] >= 0){
                double se = V[(size_t)(Km+vi2)*Krep + (Km+vi2)] > 0
                          ? sqrt(V[(size_t)(Km+vi2)*Krep + (Km+vi2)]) : 0;
                char lab[40]; snprintf(lab, sizeof lab, "var(%s)", sp.snames[s]);
                if(sp.vslot[vi2] < 0) printf("%12.12s | %10.6g  (constrained)\n", lab, var_out[vi2]);
                else printf("%12.12s | %10.6g  %10.6g\n", lab, var_out[vi2], se);
                vi2++;
            }
            for(int e = 0; e < sp.ny; e++) if(sp.v_y[e] >= 0){
                double se = V[(size_t)(Km+vi2)*Krep + (Km+vi2)] > 0
                          ? sqrt(V[(size_t)(Km+vi2)*Krep + (Km+vi2)]) : 0;
                char lab[40];
                /* Stata's label, var(flow) (v1.6.111, from the column name of run 33); it was var(e.flow) */
                snprintf(lab, sizeof lab, "var(%s)", c->f->vars[sp.yi[e]].name);
                if(sp.vslot[vi2] < 0) printf("%12.12s | %10.6g  (constrained)\n", lab, var_out[vi2]);
                else printf("%12.12s | %10.6g  %10.6g\n", lab, var_out[vi2], se);
                vi2++;
            }
        }
        printf("------------------------------------------------------------------------------\n");
        if(!sp.covstate_diag)
            printf("Note: covstate(identity) — state disturbance variances fixed at 1.\n");
    }
    /* ---- smstates(stub) ---- */
    char stub[33] = "";
    if(opt_value(c->options, "smstates", stub, sizeof stub) && stub[0]){
        gsl_vector_view pv = gsl_vector_view_array(psi, Kp > 0 ? Kp : 1);
        (void)pv;
        /* rebuild system at optimum (reuse sp_negll's construction inline) */
        int m = sp.ns, ny = sp.ny;
        double Z[SP_MAXY*SP_MAXS] = {0}, T[SP_MAXS*SP_MAXS] = {0};
        double R[SP_MAXS*SP_MAXS] = {0}, Q[SP_MAXS*SP_MAXS] = {0};
        double Hd[SP_MAXY] = {0}, a1[SP_MAXS] = {0};
        double Pst[SP_MAXS*SP_MAXS], Pinf[SP_MAXS*SP_MAXS] = {0};
        double RQR[SP_MAXS*SP_MAXS] = {0};
        for(int e = 0; e < ny; e++)
            for(int j = 0; j < sp.nld[e]; j++)
                Z[(size_t)sp.ld[e][j]*ny + e] = th[sp.i_ld[e][j]];
        for(int s = 0; s < m; s++)
            for(int j = 0; j < sp.ntr[s]; j++)
                T[(size_t)sp.tr[s][j]*m + s] = th[sp.i_tr[s][j]];
        int r3 = 0;
        for(int s = 0; s < m; s++) if(sp.serr[s]){
            R[(size_t)r3*m + s] = 1.0;
            double q = sp.v_s[s] >= 0 ? var_out[sp.v_s[s]] : 1.0;
            RQR[(size_t)s*m + s] = q;
            r3++;
        }
        {
            int rr = 0;
            for(int s = 0; s < m; s++) if(sp.serr[s]){
                double q = sp.v_s[s] >= 0 ? var_out[sp.v_s[s]] : 1.0;
                Q[(size_t)rr*r3 + rr] = q; rr++;
            }
        }
        for(int e = 0; e < ny; e++)
            Hd[e] = sp.v_y[e] >= 0 ? var_out[sp.v_y[e]] : 0.0;
        int init_ok = 1;
        double cvec[SP_MAXS] = {0}, d1[SP_MAXS] = {0};
        for(int s2 = 0; s2 < m; s2++) cvec[s2] = sp.scons[s2] ? th[sp.i_sc[s2]] : 0.0;
        {
            double Rs[SP_MAXS*SP_MAXS] = {0};
            int rr = 0;
            for(int s2 = 0; s2 < m; s2++) if(sp.serr[s2]){ Rs[(size_t)rr*m + s2] = sqrt(RQR[(size_t)s2*m + s2]); rr++; }
            init_ok = ss_start_roots(m, sp.diffuse, T, Rs, r3, Pst, Pinf, sp.nscons ? cvec : NULL, d1) >= 0;
        }
        if(init_ok){
            SSModel M = { m, ny, r3 > 0 ? r3 : 1, Z, Hd, T, R, Q, a1, Pst, Pinf };
            double *w = malloc((size_t)ny*Tn*sizeof(double));
            for(int e = 0; e < ny; e++){
                double mu = sp.ycons[e] ? th[sp.i_c[e]] : 0.0;
                for(long t = 0; t < Tn; t++){
                    double v = y[(size_t)e*Tn + t];
                    w[(size_t)e*Tn + t] = isnan(v) ? NAN : v - mu;
                }
            }
            double *ahat = malloc((size_t)Tn*m*sizeof(double));
            double *dpath = NULL;
            if(sp.nscons){
                dpath = malloc((size_t)Tn*m*sizeof(double));
                if(sp_detpath(m, ny, Tn, Z, T, cvec, d1, w, dpath)){ free(dpath); dpath = NULL; }
            }
            ss_smooth(&M, w, Tn, ahat, NULL, NULL, NULL);
            if(dpath){ for(long q = 0; q < Tn*m; q++) ahat[q] += dpath[q]; free(dpath); }
            for(int s = 0; s < m; s++){
                char vn[65];
                snprintf(vn, sizeof vn, "%s_%s", stub, sp.snames[s]);
                if(var_find(c->f, vn) >= 0){
                    tea_err("sspace: %s already defined (smstates skipped)\n", vn);
                    break;
                }
                Variable *nv2 = var_add(c->f, vn, VT_NUM);
                for(size_t r4 = 0; r4 < c->f->nobs; r4++) nv2->num[r4] = SV_MISS;
                for(long t = 0; t < Tn; t++) nv2->num[first+t] = ahat[(size_t)t*m + s];
            }
            free(ahat); free(w);
            if(!c->quiet) printf("(smoothed states saved as %s_*)\n", stub);
        }
    }
    /* ---- Estimates post ---- */
    {
        Estimates *ee = est_new();
        snprintf(ee->cmd, 16, "sspace");
        snprintf(ee->depvar, 33, "%s", c->f->vars[sp.yi[0]].name);
        ee->K = Krep;
        ee->xnames = calloc(Krep, 33);
        for(int i = 0; i < Km; i++){
            char nm[40]; int o = 0;
            for(const char *p = mnames[i]; *p && o < 32; p++){
                if(*p == '[') continue;
                if(*p == ']'){ nm[o++] = '_'; continue; }
                if(*p == '.') continue;
                nm[o] = *p; o++;
            }
            nm[o] = 0;
            snprintf(ee->xnames[i], 33, "%s", nm);
        }
        {
            int vi2 = 0;
            for(int s = 0; s < sp.ns; s++) if(sp.v_s[s] >= 0)
                snprintf(ee->xnames[Km + vi2++], 33, "var_%s", sp.snames[s]);
            for(int e = 0; e < sp.ny; e++) if(sp.v_y[e] >= 0)
                snprintf(ee->xnames[Km + vi2++], 33, "var_e%s",
                         c->f->vars[sp.yi[e]].name);
        }
        ee->omitted = calloc(Krep, sizeof(int));
        ee->b = malloc((size_t)Krep*sizeof(double));
        memcpy(ee->b, th, (size_t)Km*sizeof(double));
        for(int i = 0; i < nvar; i++) ee->b[Km + i] = var_out[i];
        ee->V = malloc((size_t)Krep*Krep*sizeof(double));
        memcpy(ee->V, V, (size_t)Krep*Krep*sizeof(double));
        ee->N = nobs_scalar;
        ee->use_z = 1;
        ee->df_r = (int)(nobs_scalar - Krep);
        ee->df_m = Krep;
        ee->has_cons = 0;
        ee->se_kind = SE_CLASSICAL;
        ee->nobs_at_fit = c->f->nobs;
        ee->used = calloc(c->f->nobs, 1);
        for(long t = 0; t < Tn; t++){
            int any = 0;
            for(int e = 0; e < sp.ny; e++)
                if(!isnan(y[(size_t)e*Tn + t])) any = 1;
            if(any) ee->used[first+t] = 1;
        }
        snprintf(ee->fitted_frame, 33, "%s", c->f->name);
        est_free(c->ws->last_est);
        c->ws->last_est = ee;
        store_coef_macros(ee, &c->ip->rret);
        sp_alias_model(&c->ip->rret, mnames, Km, ee->b, ee->V, Krep);
        {
            int vi3 = 0;
            for(int s2 = 0; s2 < sp.ns; s2++) if(sp.v_s[s2] >= 0){
                char par[48]; snprintf(par, sizeof par, "var(%s)", sp.snames[s2]);
                sp_alias(&c->ip->rret, "/state", par, ee->b[Km + vi3], ee->V[(size_t)(Km + vi3)*Krep + (Km + vi3)]);
                vi3++;
            }
            for(int e2 = 0; e2 < sp.ny; e2++) if(sp.v_y[e2] >= 0){
                char par[48]; snprintf(par, sizeof par, "var(%s)", c->f->vars[sp.yi[e2]].name);
                sp_alias(&c->ip->rret, "/observable", par, ee->b[Km + vi3], ee->V[(size_t)(Km + vi3)*Krep + (Km + vi3)]);
                vi3++;
            }
        }
        char bb[32];
        snprintf(bb, sizeof bb, "%.17g", ll);
        mac_set(&c->ip->rret, "e(ll)", bb);
        /* the number of parameters estimated, for estat ic (v1.6.106) */
        snprintf(bb, sizeof bb, "%d", Kp);
        mac_set(&c->ip->rret, "e(rank)", bb);
        {   /* e(N): the periods used (v1.6.87) */
            long nu = 0;
            for(size_t r = 0; r < ee->nobs_at_fit; r++) if(ee->used[r]) nu++;
            ee->N = nu;
            snprintf(bb, sizeof bb, "%ld", nu);
            mac_set(&c->ip->rret, "e(N)", bb);
        }
    }
    free(V); free(mnames); free(sp.tp); free(sp.Nb); free(y);
    return 0;
}
