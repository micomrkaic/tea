* compare.do — one do-file, run once in tea and once in Stata.
*
* Every result worth comparing is printed on a line of its own:
*
*     PIN <name> <value>
*
* tools/compare/pins.py reads the two logs and lists the pins that differ.
* Nothing here depends on either program's table layout, only on stored
* results (r(), e(), _b[], _se[]) and on the data left in memory.
*
*   tea tools/compare/make_data.do            (once; writes the .dta files)
*   tea tools/compare/compare.do > tea.log 2>&1
*   stata-se -b do tools/compare/compare.do   (writes compare.log)
*   python3 tools/compare/pins.py tea.log compare.log
*
* Each block is run under `capture noisily', so a command one program
* does not have costs that block's pins and nothing else.  A pin named
* <block>.rc is the block's return code.
capture set more off
capture set linesize 200
* tea keeps every number as a double.  Stata's generate makes floats unless
* told otherwise, and a float differs from the double in the eighth digit.
capture set type double

* ======================= A. data management ============================
* A1. missing values in comparisons, _n and _N
clear
set obs 30
gen id = 1 + int((_n-1)/6)
gen t = 1 + mod(_n-1, 6)
gen x = mod(_n*7, 11) + _n/8
replace x = . if mod(_n, 7) == 0
gen y = 3 + 2*x - mod(_n*5, 13)
replace y = .a if mod(_n, 11) == 0
sort id t
quietly count if x > 5
display "PIN a1.count_gt " r(N)
quietly count if x < .
display "PIN a1.count_nonmiss " r(N)
quietly count if y >= .
display "PIN a1.count_miss_y " r(N)
quietly count if y == .a
display "PIN a1.count_dota " r(N)
quietly count if missing(x, y)
display "PIN a1.count_missing_fn " r(N)
gen byte big = x > 5
quietly summarize big
display "PIN a1.gt_sum " r(sum)

* A2. by: with _n, _N and subscripts
capture noisily by id: gen lagx = x[_n-1]
capture noisily by id: gen firstx = x[1]
capture noisily by id: gen lastx = x[_N]
capture noisily by id: gen run = sum(x)
capture noisily by id: gen pos = _n
capture noisily by id: gen size = _N
foreach v in lagx firstx lastx run pos size {
    capture noisily quietly summarize `v'
    display "PIN a2.`v'.n " r(N)
    display "PIN a2.`v'.sum " %21.15g r(sum)
}

* A3. egen
capture noisily egen e_total = total(x), by(id)
capture noisily egen e_mean = mean(x), by(id)
capture noisily egen e_sd = sd(x), by(id)
capture noisily egen e_med = median(x), by(id)
capture noisily egen e_min = min(x), by(id)
capture noisily egen e_max = max(x), by(id)
capture noisily egen e_cnt = count(x), by(id)
capture noisily egen e_p10 = pctile(x), p(10)
capture noisily egen e_p25 = pctile(x), p(25)
capture noisily egen e_p75 = pctile(x), p(75)
capture noisily egen e_p90 = pctile(x), p(90)
capture noisily egen e_iqr = iqr(x)
capture noisily egen e_rank = rank(x)
capture noisily egen e_grp = group(id t)
capture noisily egen e_tag = tag(id)
capture noisily egen e_rmean = rowmean(x y)
capture noisily egen e_rtot = rowtotal(x y)
capture noisily egen e_rmiss = rowmiss(x y)
capture noisily egen e_ifmean = mean(x) if t <= 3
foreach v in e_total e_mean e_sd e_med e_min e_max e_cnt e_p10 e_p25 e_p75 e_p90 e_iqr e_rank e_grp e_tag e_rmean e_rtot e_rmiss e_ifmean {
    capture noisily quietly summarize `v'
    display "PIN a3.`v'.n " r(N)
    display "PIN a3.`v'.sum " %21.15g r(sum)
}

* A4. summarize, detail
capture noisily quietly summarize x, detail
foreach s in N mean sd Var min max sum p1 p5 p10 p25 p50 p75 p90 p95 p99 skewness kurtosis {
    display "PIN a4.`s' " %21.15g r(`s')
}
capture noisily quietly summarize x [fweight = t], detail
foreach s in N mean sd p25 p50 p75 skewness kurtosis {
    display "PIN a4.fw.`s' " %21.15g r(`s')
}
capture noisily quietly summarize x [aweight = t], detail
foreach s in N mean sd p25 p50 p75 skewness kurtosis sum_w {
    display "PIN a4.aw.`s' " %21.15g r(`s')
}

* A5. functions
gen f_round = round(x, .25)
gen f_floor = floor(x)
gen f_ceil = ceil(x)
gen f_int = int(-x)
gen f_mod = mod(_n, 4)
gen f_abs = abs(y - 10)
gen f_exp = exp(x/10)
gen f_ln = ln(x + 1)
gen f_sqrt = sqrt(x)
gen f_min = min(x, y)
gen f_max = max(x, y)
gen f_cond = cond(x > 5, 1, 2, 3)
gen f_inrange = inrange(x, 2, 6)
gen f_inlist = inlist(t, 1, 3, 5)
gen f_miss = missing(y)
gen f_pow = x^1.5
gen f_div = y/x
gen f_log10 = log10(x + 1)
foreach v in f_round f_floor f_ceil f_int f_mod f_abs f_exp f_ln f_sqrt f_min f_max f_cond f_inrange f_inlist f_miss f_pow f_div f_log10 {
    capture noisily quietly summarize `v'
    display "PIN a5.`v'.n " r(N)
    display "PIN a5.`v'.sum " %21.15g r(sum)
}
* strings
gen str20 s = "Tea " + string(id) + "-" + string(t)
gen s_len = length(s)
gen s_pos = strpos(s, "-")
gen s_up = upper(substr(s, 1, 3)) == "TEA"
gen s_real = real(substr(s, 5, 1))
gen s_word = word(s, 2) == string(id) + "-" + string(t)
foreach v in s_len s_pos s_up s_real s_word {
    capture noisily quietly summarize `v'
    display "PIN a5.`v'.sum " %21.15g r(sum)
}
* dates
gen d = mdy(1 + mod(_n, 12), 1 + mod(_n*3, 28), 1990 + _n)
gen d_year = year(d)
gen d_month = month(d)
gen d_day = day(d)
gen d_dow = dow(d)
gen d_ym = ym(year(d), month(d))
gen d_yq = yq(year(d), quarter(d))
foreach v in d d_year d_month d_day d_dow d_ym d_yq {
    capture noisily quietly summarize `v'
    display "PIN a5.`v'.sum " %21.15g r(sum)
}
display "PIN a5.td_literal " td(15mar2020)
display "PIN a5.tm_literal " tm(2020m3)
display "PIN a5.tq_literal " tq(2020q3)

* A6. recode
gen r1 = t
capture noisily recode r1 (1 2 = 10) (3/4 = 20) (5/max = 30)
gen r2 = t
capture noisily recode r2 (min/2 = 1) (else = 0) if id <= 3
capture noisily recode t (1 = 100) (nonmissing = 0) if id == 1, generate(r3)
foreach v in r1 r2 r3 {
    capture noisily quietly summarize `v'
    display "PIN a6.`v'.n " r(N)
    display "PIN a6.`v'.sum " %21.15g r(sum)
}

* A7. drop and keep, group by group
sort id t
preserve
capture noisily by id: keep if _n == 1
display "PIN a7.keep_first.N " _N
quietly summarize x
display "PIN a7.keep_first.sum " %21.15g r(sum)
restore
preserve
capture noisily by id: drop if _n == _N
display "PIN a7.drop_last.N " _N
quietly summarize x
display "PIN a7.drop_last.sum " %21.15g r(sum)
restore

* A8. collapse
preserve
capture noisily collapse (mean) m = x (median) med = x (sd) sd = x (sum) tot = x (count) n = x (min) lo = x (max) hi = x (p25) q1 = x (p75) q3 = x (iqr) iq = x (first) f = y (last) l = y (firstnm) fn = y (lastnm) ln = y, by(id)
display "PIN a8.rc " _rc
display "PIN a8.N " _N
foreach v in m med sd tot n lo hi q1 q3 iq f l fn ln {
    capture noisily quietly summarize `v'
    display "PIN a8.`v'.n " r(N)
    display "PIN a8.`v'.sum " %21.15g r(sum)
}
restore
preserve
capture noisily collapse (mean) m = x (sd) sd = x (sum) tot = x (count) n = x (median) med = x [fweight = t]
display "PIN a8.fw.rc " _rc
foreach v in m sd tot n med {
    capture noisily display "PIN a8.fw.`v' " %21.15g `v'[1]
}
restore
preserve
capture noisily collapse (mean) m = x (sd) sd = x (sum) tot = x (count) n = x (median) med = x [aweight = t]
display "PIN a8.aw.rc " _rc
foreach v in m sd tot n med {
    capture noisily display "PIN a8.aw.`v' " %21.15g `v'[1]
}
restore
preserve
capture noisily collapse (mean) m = x if t <= 3, by(id)
display "PIN a8.if.N " _N
capture noisily quietly summarize m
display "PIN a8.if.sum " %21.15g r(sum)
restore

* A9. correlate and ttest
capture noisily quietly correlate x y
display "PIN a9.corr.rho " %21.15g r(rho)
display "PIN a9.corr.N " r(N)
capture noisily quietly ttest x == 5
foreach s in t df_t p p_l p_u se N_1 mu_1 sd_1 {
    display "PIN a9.tt1.`s' " %21.15g r(`s')
}
capture noisily quietly ttest x == y
foreach s in t df_t p se {
    display "PIN a9.ttp.`s' " %21.15g r(`s')
}
gen byte grp2 = id <= 2
capture noisily quietly ttest x, by(grp2)
foreach s in t df_t p se N_1 N_2 mu_1 mu_2 {
    display "PIN a9.tt2.`s' " %21.15g r(`s')
}
capture noisily quietly ttest x, by(grp2) unequal
foreach s in t df_t p se {
    display "PIN a9.tt2u.`s' " %21.15g r(`s')
}
capture noisily quietly ttest x, by(grp2) welch
foreach s in t df_t p {
    display "PIN a9.tt2w.`s' " %21.15g r(`s')
}

* A10. export and import
capture noisily export delimited using compare_tmp.csv, replace
capture noisily import delimited using compare_tmp.csv, clear
display "PIN a10.csv.rc " _rc
display "PIN a10.csv.N " _N
capture noisily quietly summarize x
display "PIN a10.csv.x.n " r(N)
display "PIN a10.csv.x.sum " %21.15g r(sum)
capture noisily quietly summarize f_exp
display "PIN a10.csv.f_exp.sum " %21.15g r(sum)

* ======================= B. linear models ==============================
use grunfeld, clear
gen lninv = ln(invest)
gen w = 1 + mod(_n, 4)
gen t = year - 1934

* B1. regress
capture noisily quietly regress invest value capital
display "PIN b1.ols.rc " _rc
foreach s in N r2 r2_a rmse F df_m df_r {
    display "PIN b1.ols.`s' " %21.15g e(`s')
}
foreach v in value capital _cons {
    capture noisily display "PIN b1.ols.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.ols.se.`v' " %21.15g _se[`v']
}
capture noisily quietly test value capital
display "PIN b1.ols.test.F " %21.15g r(F)
display "PIN b1.ols.test.p " %21.15g r(p)
capture noisily quietly test value = capital
display "PIN b1.ols.test_eq.F " %21.15g r(F)
capture noisily quietly lincom value + capital
display "PIN b1.ols.lincom.est " %21.15g r(estimate)
display "PIN b1.ols.lincom.se " %21.15g r(se)
capture noisily predict yhat
capture noisily predict res, residuals
foreach v in yhat res {
    capture noisily quietly summarize `v'
    display "PIN b1.ols.`v'.sd " %21.15g r(sd)
}
capture noisily quietly regress invest value capital, vce(robust)
foreach v in value capital _cons {
    capture noisily display "PIN b1.robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital, vce(cluster firm)
foreach v in value capital _cons {
    capture noisily display "PIN b1.cluster.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital, noconstant
display "PIN b1.nocons.r2 " %21.15g e(r2)
foreach v in value capital {
    capture noisily display "PIN b1.nocons.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.nocons.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital [aweight = w]
display "PIN b1.aw.rmse " %21.15g e(rmse)
foreach v in value capital _cons {
    capture noisily display "PIN b1.aw.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.aw.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital [fweight = w]
display "PIN b1.fw.N " %21.15g e(N)
foreach v in value capital _cons {
    capture noisily display "PIN b1.fw.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.fw.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital if year >= 1945
display "PIN b1.if.N " %21.15g e(N)
capture noisily display "PIN b1.if.b.value " %21.15g _b[value]

* B2. ivregress 2sls
capture noisily quietly ivregress 2sls invest t (value = capital)
display "PIN b2.iv.rc " _rc
foreach s in N r2 rmse {
    display "PIN b2.iv.`s' " %21.15g e(`s')
}
foreach v in value t _cons {
    capture noisily display "PIN b2.iv.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b2.iv.se.`v' " %21.15g _se[`v']
}
capture noisily quietly ivregress 2sls invest t (value = capital), vce(robust)
foreach v in value t _cons {
    capture noisily display "PIN b2.iv_robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly ivregress 2sls invest t (value = capital), vce(cluster firm)
foreach v in value t _cons {
    capture noisily display "PIN b2.iv_cluster.se.`v' " %21.15g _se[`v']
}

capture noisily quietly ivregress 2sls invest t (value = capital), small
display "PIN b2.iv_small.rmse " %21.15g e(rmse)
foreach v in value t _cons {
    capture noisily display "PIN b2.iv_small.se.`v' " %21.15g _se[`v']
}
capture noisily quietly ivregress 2sls invest t (value = capital), small vce(robust)
foreach v in value t _cons {
    capture noisily display "PIN b2.iv_small_robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly ivregress 2sls invest t (value = capital), small vce(cluster firm)
foreach v in value t _cons {
    capture noisily display "PIN b2.iv_small_cluster.se.`v' " %21.15g _se[`v']
}

* B3. areg
capture noisily quietly areg invest value capital, absorb(firm)
display "PIN b3.areg.rc " _rc
foreach v in value capital {
    capture noisily display "PIN b3.areg.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b3.areg.se.`v' " %21.15g _se[`v']
}
capture noisily quietly areg invest value capital, absorb(firm) vce(robust)
foreach v in value capital {
    capture noisily display "PIN b3.areg_robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly areg invest value capital, absorb(firm) vce(cluster year)
foreach v in value capital {
    capture noisily display "PIN b3.areg_cluster_year.se.`v' " %21.15g _se[`v']
}
capture noisily quietly areg invest value capital, absorb(firm) vce(cluster firm)
foreach v in value capital {
    capture noisily display "PIN b3.areg_cluster_firm.se.`v' " %21.15g _se[`v']
}

* B4. xtreg
capture noisily quietly xtset firm year
capture noisily quietly xtreg invest value capital, fe
display "PIN b4.fe.rc " _rc
foreach v in value capital _cons {
    capture noisily display "PIN b4.fe.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b4.fe.se.`v' " %21.15g _se[`v']
}
foreach s in sigma_u sigma_e rho r2_w r2_b r2_o {
    display "PIN b4.fe.`s' " %21.15g e(`s')
}
capture noisily estimates store fe
capture noisily quietly xtreg invest value capital, fe vce(robust)
foreach v in value capital _cons {
    capture noisily display "PIN b4.fe_robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly xtreg invest value capital, fe vce(cluster year)
foreach v in value capital _cons {
    capture noisily display "PIN b4.fe_cluster_year.se.`v' " %21.15g _se[`v']
}
capture noisily quietly xtreg invest value capital, re
foreach v in value capital _cons {
    capture noisily display "PIN b4.re.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b4.re.se.`v' " %21.15g _se[`v']
}
foreach s in sigma_u sigma_e rho r2_w r2_b r2_o {
    display "PIN b4.re.`s' " %21.15g e(`s')
}
capture noisily estimates store re
capture noisily quietly xtreg invest value capital, re vce(robust)
foreach v in value capital _cons {
    capture noisily display "PIN b4.re_robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly xtreg invest value capital, be
foreach v in value capital _cons {
    capture noisily display "PIN b4.be.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b4.be.se.`v' " %21.15g _se[`v']
}
capture noisily quietly hausman fe re
display "PIN b4.hausman.chi2 " %21.15g r(chi2)
display "PIN b4.hausman.df " %21.15g r(df)
display "PIN b4.hausman.p " %21.15g r(p)

* ======================= C. limited dependent variables ================
use nmes1988, clear
capture noisily quietly describe
gen byte anyvis = visits > 0
capture noisily quietly logit anyvis chronic age school
display "PIN c1.logit.rc " _rc
display "PIN c1.logit.N " %21.15g e(N)
display "PIN c1.logit.ll " %21.15g e(ll)
foreach v in chronic age school _cons {
    capture noisily display "PIN c1.logit.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN c1.logit.se.`v' " %21.15g _se[`v']
}
capture noisily quietly logit anyvis chronic age school, vce(robust)
foreach v in chronic age school _cons {
    capture noisily display "PIN c1.logit_robust.se.`v' " %21.15g _se[`v']
}
gen cl = mod(_n, 40)
capture noisily quietly logit anyvis chronic age school, vce(cluster cl)
foreach v in chronic age school _cons {
    capture noisily display "PIN c1.logit_cluster.se.`v' " %21.15g _se[`v']
}
capture noisily quietly probit anyvis chronic age school
display "PIN c2.probit.ll " %21.15g e(ll)
foreach v in chronic age school _cons {
    capture noisily display "PIN c2.probit.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN c2.probit.se.`v' " %21.15g _se[`v']
}
capture noisily quietly probit anyvis chronic age school, vce(robust)
foreach v in chronic age school _cons {
    capture noisily display "PIN c2.probit_robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly probit anyvis chronic age school, vce(cluster cl)
foreach v in chronic age school _cons {
    capture noisily display "PIN c2.probit_cluster.se.`v' " %21.15g _se[`v']
}
capture noisily quietly poisson visits chronic age school
display "PIN c3.poisson.ll " %21.15g e(ll)
foreach v in chronic age school _cons {
    capture noisily display "PIN c3.poisson.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN c3.poisson.se.`v' " %21.15g _se[`v']
}
capture noisily quietly poisson visits chronic age school, vce(robust)
foreach v in chronic age school _cons {
    capture noisily display "PIN c3.poisson_robust.se.`v' " %21.15g _se[`v']
}
capture noisily quietly poisson visits chronic age school, vce(cluster cl)
foreach v in chronic age school _cons {
    capture noisily display "PIN c3.poisson_cluster.se.`v' " %21.15g _se[`v']
}

* ======================= D. time series ================================
use airline, clear
gen t = _n
capture noisily quietly tsset t
gen lp = ln(passengers)
capture noisily quietly newey lp t, lag(4)
display "PIN d1.newey.rc " _rc
foreach v in t _cons {
    capture noisily display "PIN d1.newey.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN d1.newey.se.`v' " %21.15g _se[`v']
}
capture noisily quietly dfuller lp, lags(2)
display "PIN d2.dfuller.Zt " %21.15g r(Zt)
display "PIN d2.dfuller.p " %21.15g r(p)
display "PIN d2.dfuller.N " %21.15g r(N)
capture noisily quietly dfuller lp, lags(2) trend
display "PIN d2.dfuller_trend.Zt " %21.15g r(Zt)
display "PIN d2.dfuller_trend.p " %21.15g r(p)
capture noisily quietly dfuller lp, lags(2) noconstant
display "PIN d2.dfuller_nocons.Zt " %21.15g r(Zt)
display "PIN d2.dfuller_nocons.p " %21.15g r(p)
* the same three on the differenced series, where the statistic sits in
* the left tail
gen dlp0 = D.lp
capture noisily quietly dfuller dlp0, lags(12)
display "PIN d2.dfuller_diff.Zt " %21.15g r(Zt)
display "PIN d2.dfuller_diff.p " %21.15g r(p)
capture noisily quietly dfuller dlp0, lags(12) trend
display "PIN d2.dfuller_diff_trend.p " %21.15g r(p)
capture noisily quietly dfuller dlp0, lags(12) noconstant
display "PIN d2.dfuller_diff_nocons.p " %21.15g r(p)
capture noisily quietly pperron lp
display "PIN d3.pperron.Zt " %21.15g r(Zt)
display "PIN d3.pperron.Zrho " %21.15g r(Zrho)
display "PIN d3.pperron.p " %21.15g r(p)
capture noisily quietly pperron lp, trend
display "PIN d3.pperron_trend.Zt " %21.15g r(Zt)
display "PIN d3.pperron_trend.p " %21.15g r(p)
* arima.  (An ARIMA(1,1,1) on this series was here in the first run.  Its
* likelihood has two maxima, an interior one and a higher one at the
* edge where the MA root is one; the two programs stopped at different
* ones, which says nothing about either.  These two models have one.)
capture noisily quietly arima lp, arima(0,1,1)
display "PIN d4.ima.rc " _rc
display "PIN d4.ima.ll " %21.15g e(ll)
display "PIN d4.ima.N " %21.15g e(N)
display "PIN d4.ima.sigma " %21.15g e(sigma)
capture noisily display "PIN d4.ima.b.ma " %21.15g _b[ARMA:L.ma]
capture noisily display "PIN d4.ima.se.ma " %21.15g _se[ARMA:L.ma]
capture noisily display "PIN d4.ima.b.cons " %21.15g _b[lp:_cons]
capture noisily quietly arima lp, arima(0,1,1) sarima(0,1,1,12)
display "PIN d4.airline.rc " _rc
display "PIN d4.airline.ll " %21.15g e(ll)
display "PIN d4.airline.N " %21.15g e(N)
display "PIN d4.airline.sigma " %21.15g e(sigma)
capture noisily display "PIN d4.airline.b.ma " %21.15g _b[ARMA:L.ma]
capture noisily display "PIN d4.airline.se.ma " %21.15g _se[ARMA:L.ma]
capture noisily display "PIN d4.airline.b.sma " %21.15g _b[ARMA12:L.ma]
capture noisily display "PIN d4.airline.se.sma " %21.15g _se[ARMA12:L.ma]
capture noisily quietly arima lp, arima(2,1,0)
display "PIN d4.ari.ll " %21.15g e(ll)
capture noisily display "PIN d4.ari.b.ar1 " %21.15g _b[ARMA:L.ar]
capture noisily display "PIN d4.ari.b.ar2 " %21.15g _b[ARMA:L2.ar]
capture noisily display "PIN d4.ari.se.ar2 " %21.15g _se[ARMA:L2.ar]
capture noisily quietly regress lp L.lp t
foreach v in t _cons {
    capture noisily display "PIN d5.lag.b.`v' " %21.15g _b[`v']
}
display "PIN d5.lag.N " %21.15g e(N)
gen dlp = D.lp
gen l12 = L12.lp
gen f1 = F.lp
gen s12 = S12.lp
foreach v in dlp l12 f1 s12 {
    capture noisily quietly summarize `v'
    display "PIN d6.`v'.n " r(N)
    display "PIN d6.`v'.sum " %21.15g r(sum)
}

display "PIN z.done 1"
