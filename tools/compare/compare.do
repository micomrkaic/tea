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
* <block>.rc is the block's return code.  Every pin that reads a stored
* result is under `capture noisily' too: run 4 stopped at a pin whose
* e() result is a matrix in Stata.
capture set more off
capture set linesize 200
* which tea wrote the log (in Stata the macro is empty and the line is
* blank after the word):
* pins.py compares it with the VERSION file of the checkout it runs from
display "TEAVERSION `c(tea_version)'"
* today's date as each program writes it (before the 10th of a month the
* day has a blank in front); pins.py compares the two logs
capture noisily display "CURRENTDATE [`c(current_date)']"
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
capture noisily display "PIN a1.count_gt " r(N)
quietly count if x < .
capture noisily display "PIN a1.count_nonmiss " r(N)
quietly count if y >= .
capture noisily display "PIN a1.count_miss_y " r(N)
quietly count if y == .a
capture noisily display "PIN a1.count_dota " r(N)
quietly count if missing(x, y)
capture noisily display "PIN a1.count_missing_fn " r(N)
gen byte big = x > 5
quietly summarize big
capture noisily display "PIN a1.gt_sum " r(sum)

* A2. by: with _n, _N and subscripts
capture noisily by id: gen lagx = x[_n-1]
capture noisily by id: gen firstx = x[1]
capture noisily by id: gen lastx = x[_N]
capture noisily by id: gen run = sum(x)
capture noisily by id: gen pos = _n
capture noisily by id: gen size = _N
foreach v in lagx firstx lastx run pos size {
    capture noisily quietly summarize `v'
    capture noisily display "PIN a2.`v'.n " r(N)
    capture noisily display "PIN a2.`v'.sum " %21.15g r(sum)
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
    capture noisily display "PIN a3.`v'.n " r(N)
    capture noisily display "PIN a3.`v'.sum " %21.15g r(sum)
}

* A4. summarize, detail
capture noisily quietly summarize x, detail
foreach s in N mean sd Var min max sum p1 p5 p10 p25 p50 p75 p90 p95 p99 skewness kurtosis {
    capture noisily display "PIN a4.`s' " %21.15g r(`s')
}
capture noisily quietly summarize x [fweight = t], detail
foreach s in N mean sd p25 p50 p75 skewness kurtosis {
    capture noisily display "PIN a4.fw.`s' " %21.15g r(`s')
}
capture noisily quietly summarize x [aweight = t], detail
foreach s in N mean sd p25 p50 p75 skewness kurtosis sum_w {
    capture noisily display "PIN a4.aw.`s' " %21.15g r(`s')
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
    capture noisily display "PIN a5.`v'.n " r(N)
    capture noisily display "PIN a5.`v'.sum " %21.15g r(sum)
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
    capture noisily display "PIN a5.`v'.sum " %21.15g r(sum)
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
    capture noisily display "PIN a5.`v'.sum " %21.15g r(sum)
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
    capture noisily display "PIN a6.`v'.n " r(N)
    capture noisily display "PIN a6.`v'.sum " %21.15g r(sum)
}

* A7. drop and keep, group by group
sort id t
preserve
capture noisily by id: keep if _n == 1
display "PIN a7.keep_first.N " _N
quietly summarize x
capture noisily display "PIN a7.keep_first.sum " %21.15g r(sum)
restore
preserve
capture noisily by id: drop if _n == _N
display "PIN a7.drop_last.N " _N
quietly summarize x
capture noisily display "PIN a7.drop_last.sum " %21.15g r(sum)
restore

* A8. collapse
preserve
capture noisily collapse (mean) m = x (median) med = x (sd) sd = x (sum) tot = x (count) n = x (min) lo = x (max) hi = x (p25) q1 = x (p75) q3 = x (iqr) iq = x (first) f = y (last) l = y (firstnm) fn = y (lastnm) ln = y, by(id)
display "PIN a8.rc " _rc
display "PIN a8.N " _N
foreach v in m med sd tot n lo hi q1 q3 iq f l fn ln {
    capture noisily quietly summarize `v'
    capture noisily display "PIN a8.`v'.n " r(N)
    capture noisily display "PIN a8.`v'.sum " %21.15g r(sum)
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
capture noisily display "PIN a8.if.sum " %21.15g r(sum)
restore

* A9. correlate and ttest
capture noisily quietly correlate x y
capture noisily display "PIN a9.corr.rho " %21.15g r(rho)
capture noisily display "PIN a9.corr.N " r(N)
capture noisily quietly ttest x == 5
foreach s in t df_t p p_l p_u se N_1 mu_1 sd_1 {
    capture noisily display "PIN a9.tt1.`s' " %21.15g r(`s')
}
capture noisily quietly ttest x == y
foreach s in t df_t p se {
    capture noisily display "PIN a9.ttp.`s' " %21.15g r(`s')
}
gen byte grp2 = id <= 2
capture noisily quietly ttest x, by(grp2)
foreach s in t df_t p se N_1 N_2 mu_1 mu_2 {
    capture noisily display "PIN a9.tt2.`s' " %21.15g r(`s')
}
capture noisily quietly ttest x, by(grp2) unequal
foreach s in t df_t p se {
    capture noisily display "PIN a9.tt2u.`s' " %21.15g r(`s')
}
capture noisily quietly ttest x, by(grp2) welch
foreach s in t df_t p {
    capture noisily display "PIN a9.tt2w.`s' " %21.15g r(`s')
}

* A10. export and import
capture noisily export delimited using compare_tmp.csv, replace
capture noisily import delimited using compare_tmp.csv, clear
display "PIN a10.csv.rc " _rc
display "PIN a10.csv.N " _N
capture noisily quietly summarize x
capture noisily display "PIN a10.csv.x.n " r(N)
capture noisily display "PIN a10.csv.x.sum " %21.15g r(sum)
capture noisily quietly summarize f_exp
capture noisily display "PIN a10.csv.f_exp.sum " %21.15g r(sum)

* ======================= B. linear models ==============================
use grunfeld, clear
gen lninv = ln(invest)
gen w = 1 + mod(_n, 4)
gen t = year - 1934

* B1. regress
capture noisily quietly regress invest value capital
display "PIN b1.ols.rc " _rc
foreach s in N r2 r2_a rmse F df_m df_r {
    capture noisily display "PIN b1.ols.`s' " %21.15g e(`s')
}
foreach v in value capital _cons {
    capture noisily display "PIN b1.ols.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.ols.se.`v' " %21.15g _se[`v']
}
capture noisily quietly test value capital
capture noisily display "PIN b1.ols.test.F " %21.15g r(F)
capture noisily display "PIN b1.ols.test.p " %21.15g r(p)
capture noisily quietly test value = capital
capture noisily display "PIN b1.ols.test_eq.F " %21.15g r(F)
capture noisily quietly lincom value + capital
capture noisily display "PIN b1.ols.lincom.est " %21.15g r(estimate)
capture noisily display "PIN b1.ols.lincom.se " %21.15g r(se)
capture noisily predict yhat
capture noisily predict res, residuals
foreach v in yhat res {
    capture noisily quietly summarize `v'
    capture noisily display "PIN b1.ols.`v'.sd " %21.15g r(sd)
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
capture noisily display "PIN b1.nocons.r2 " %21.15g e(r2)
foreach v in value capital {
    capture noisily display "PIN b1.nocons.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.nocons.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital [aweight = w]
capture noisily display "PIN b1.aw.rmse " %21.15g e(rmse)
foreach v in value capital _cons {
    capture noisily display "PIN b1.aw.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.aw.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital [fweight = w]
capture noisily display "PIN b1.fw.N " %21.15g e(N)
foreach v in value capital _cons {
    capture noisily display "PIN b1.fw.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b1.fw.se.`v' " %21.15g _se[`v']
}
capture noisily quietly regress invest value capital if year >= 1945
capture noisily display "PIN b1.if.N " %21.15g e(N)
capture noisily display "PIN b1.if.b.value " %21.15g _b[value]

* B2. ivregress 2sls
capture noisily quietly ivregress 2sls invest t (value = capital)
display "PIN b2.iv.rc " _rc
foreach s in N r2 rmse {
    capture noisily display "PIN b2.iv.`s' " %21.15g e(`s')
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
capture noisily display "PIN b2.iv_small.rmse " %21.15g e(rmse)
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
    capture noisily display "PIN b4.fe.`s' " %21.15g e(`s')
}
capture noisily estimates store fe
capture noisily quietly xtreg invest value capital, fe vce(robust)
foreach v in value capital _cons {
    capture noisily display "PIN b4.fe_robust.se.`v' " %21.15g _se[`v']
}
* panels are not nested within years: both programs should refuse
capture noisily quietly xtreg invest value capital, fe vce(cluster year)
display "PIN b4.fe_cluster_year.rc " _rc
capture noisily quietly xtreg invest value capital, re
foreach v in value capital _cons {
    capture noisily display "PIN b4.re.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN b4.re.se.`v' " %21.15g _se[`v']
}
foreach s in sigma_u sigma_e rho r2_w r2_b r2_o {
    capture noisily display "PIN b4.re.`s' " %21.15g e(`s')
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
capture noisily display "PIN b4.hausman.chi2 " %21.15g r(chi2)
capture noisily display "PIN b4.hausman.df " %21.15g r(df)
capture noisily display "PIN b4.hausman.p " %21.15g r(p)

* ======================= C. limited dependent variables ================
use nmes1988, clear
capture noisily quietly describe
gen byte anyvis = visits > 0
capture noisily quietly logit anyvis chronic age school
display "PIN c1.logit.rc " _rc
capture noisily display "PIN c1.logit.N " %21.15g e(N)
capture noisily display "PIN c1.logit.ll " %21.15g e(ll)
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
capture noisily display "PIN c2.probit.ll " %21.15g e(ll)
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
capture noisily display "PIN c3.poisson.ll " %21.15g e(ll)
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
capture noisily display "PIN d2.dfuller.Zt " %21.15g r(Zt)
capture noisily display "PIN d2.dfuller.p " %21.15g r(p)
capture noisily display "PIN d2.dfuller.N " %21.15g r(N)
capture noisily quietly dfuller lp, lags(2) trend
capture noisily display "PIN d2.dfuller_trend.Zt " %21.15g r(Zt)
capture noisily display "PIN d2.dfuller_trend.p " %21.15g r(p)
capture noisily quietly dfuller lp, lags(2) noconstant
capture noisily display "PIN d2.dfuller_nocons.Zt " %21.15g r(Zt)
capture noisily display "PIN d2.dfuller_nocons.p " %21.15g r(p)
* the same three on the differenced series, where the statistic sits in
* the left tail
gen dlp0 = D.lp
capture noisily quietly dfuller dlp0, lags(12)
capture noisily display "PIN d2.dfuller_diff.Zt " %21.15g r(Zt)
capture noisily display "PIN d2.dfuller_diff.p " %21.15g r(p)
capture noisily quietly dfuller dlp0, lags(12) trend
capture noisily display "PIN d2.dfuller_diff_trend.p " %21.15g r(p)
capture noisily quietly dfuller dlp0, lags(12) noconstant
capture noisily display "PIN d2.dfuller_diff_nocons.p " %21.15g r(p)
capture noisily quietly pperron lp
capture noisily display "PIN d3.pperron.Zt " %21.15g r(Zt)
capture noisily display "PIN d3.pperron.Zrho " %21.15g r(Zrho)
capture noisily display "PIN d3.pperron.p " %21.15g r(p)
capture noisily quietly pperron lp, trend
capture noisily display "PIN d3.pperron_trend.Zt " %21.15g r(Zt)
capture noisily display "PIN d3.pperron_trend.p " %21.15g r(p)
* arima.  (An ARIMA(1,1,1) on this series was here in the first run.  Its
* likelihood has two maxima, an interior one and a higher one at the
* edge where the MA root is one; the two programs stopped at different
* ones, which says nothing about either.  These two models have one.)
capture noisily quietly arima lp, arima(0,1,1)
display "PIN d4.ima.rc " _rc
capture noisily display "PIN d4.ima.ll " %21.15g e(ll)
capture noisily display "PIN d4.ima.N " %21.15g e(N)
capture noisily display "PIN d4.ima.sigma " %21.15g e(sigma)
capture noisily display "PIN d4.ima.b.ma " %21.15g _b[ARMA:L.ma]
capture noisily display "PIN d4.ima.se.ma " %21.15g _se[ARMA:L.ma]
capture noisily display "PIN d4.ima.b.cons " %21.15g _b[lp:_cons]
capture noisily quietly arima lp, arima(0,1,1) sarima(0,1,1,12)
display "PIN d4.airline.rc " _rc
capture noisily display "PIN d4.airline.ll " %21.15g e(ll)
capture noisily display "PIN d4.airline.N " %21.15g e(N)
capture noisily display "PIN d4.airline.sigma " %21.15g e(sigma)
capture noisily display "PIN d4.airline.b.ma " %21.15g _b[ARMA:L.ma]
capture noisily display "PIN d4.airline.se.ma " %21.15g _se[ARMA:L.ma]
capture noisily display "PIN d4.airline.b.sma " %21.15g _b[ARMA12:L.ma]
capture noisily display "PIN d4.airline.se.sma " %21.15g _se[ARMA12:L.ma]
capture noisily quietly arima lp, arima(2,1,0)
capture noisily display "PIN d4.ari.ll " %21.15g e(ll)
capture noisily display "PIN d4.ari.b.ar1 " %21.15g _b[ARMA:L.ar]
capture noisily display "PIN d4.ari.b.ar2 " %21.15g _b[ARMA:L2.ar]
capture noisily display "PIN d4.ari.se.ar2 " %21.15g _se[ARMA:L2.ar]

* D7. The same three models with Stata's convergence tolerances
* tightened.  In sixteen runs the coefficients above have differed
* from tea's by 1e-5 to 2e-4 with the same log likelihood to ten
* digits.  tea's reading: the likelihood is flat at its top, Stata's
* default rule stops a little short of the maximum, and tea, which
* takes Newton steps to the end, is on it (checked for the first model
* against a 40-digit computation).  If Stata's coefficients land on
* tea's here, that is shown with Stata's own output.  tea reads the
* options and has nothing to tighten.  iterate() is a cap, in case
* Stata cannot meet the tolerances.
capture noisily quietly arima lp, arima(0,1,1) tolerance(1e-12) ltolerance(1e-14) nrtolerance(1e-13) iterate(300)
display "PIN d7.ima.rc " _rc
capture noisily display "PIN d7.ima.ll " %21.15g e(ll)
capture noisily display "PIN d7.ima.sigma " %21.15g e(sigma)
capture noisily display "PIN d7.ima.b.ma " %21.15g _b[ARMA:L.ma]
capture noisily display "PIN d7.ima.se.ma " %21.15g _se[ARMA:L.ma]
capture noisily display "PIN d7.ima.b.cons " %21.15g _b[lp:_cons]
capture noisily quietly arima lp, arima(0,1,1) sarima(0,1,1,12) tolerance(1e-12) ltolerance(1e-14) nrtolerance(1e-13) iterate(300)
display "PIN d7.airline.rc " _rc
capture noisily display "PIN d7.airline.ll " %21.15g e(ll)
capture noisily display "PIN d7.airline.sigma " %21.15g e(sigma)
capture noisily display "PIN d7.airline.b.ma " %21.15g _b[ARMA:L.ma]
capture noisily display "PIN d7.airline.se.ma " %21.15g _se[ARMA:L.ma]
capture noisily display "PIN d7.airline.b.sma " %21.15g _b[ARMA12:L.ma]
capture noisily display "PIN d7.airline.se.sma " %21.15g _se[ARMA12:L.ma]
capture noisily quietly arima lp, arima(2,1,0) tolerance(1e-12) ltolerance(1e-14) nrtolerance(1e-13) iterate(300)
display "PIN d7.ari.rc " _rc
capture noisily display "PIN d7.ari.ll " %21.15g e(ll)
capture noisily display "PIN d7.ari.b.ar1 " %21.15g _b[ARMA:L.ar]
capture noisily display "PIN d7.ari.b.ar2 " %21.15g _b[ARMA:L2.ar]
capture noisily display "PIN d7.ari.se.ar2 " %21.15g _se[ARMA:L2.ar]
capture noisily quietly regress lp L.lp t
foreach v in t _cons {
    capture noisily display "PIN d5.lag.b.`v' " %21.15g _b[`v']
}
capture noisily display "PIN d5.lag.N " %21.15g e(N)
gen dlp = D.lp
gen l12 = L12.lp
gen f1 = F.lp
gen s12 = S12.lp
foreach v in dlp l12 f1 s12 {
    capture noisily quietly summarize `v'
    capture noisily display "PIN d6.`v'.n " r(N)
    capture noisily display "PIN d6.`v'.sum " %21.15g r(sum)
}

* ======================= E. unbalanced panels ==========================
* Grunfeld with holes: every seventh row gone, firm 3 stops in 1944,
* firm 8 starts in 1940.  158 rows, 10 panels of 8 to 18 years.
use grunfeld, clear
drop if mod(_n, 7) == 0
drop if firm == 3 & year > 1944
drop if firm == 8 & year < 1940
xtset firm year
display "PIN e1.N " _N
* E1. fixed effects
capture noisily quietly xtreg invest value capital, fe
display "PIN e1.fe.rc " _rc
foreach v in value capital _cons {
    capture noisily display "PIN e1.fe.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN e1.fe.se.`v' " %21.15g _se[`v']
}
foreach s in N N_g g_min g_avg g_max sigma_u sigma_e rho r2_w r2_b r2_o F F_f corr df_r df_m {
    capture noisily display "PIN e1.fe.`s' " %21.15g e(`s')
}
capture noisily quietly test value capital
capture noisily display "PIN e1.fe.test.F " %21.15g r(F)
capture noisily display "PIN e1.fe.test.df_r " %21.15g r(df_r)
capture noisily quietly xtreg invest value capital, fe vce(robust)
foreach v in value capital _cons {
    capture noisily display "PIN e1.fe_r.se.`v' " %21.15g _se[`v']
}
capture noisily quietly xtreg invest value capital, fe vce(cluster firm)
foreach v in value capital _cons {
    capture noisily display "PIN e1.fe_cl.se.`v' " %21.15g _se[`v']
}
* E2. random effects: one theta per panel size
capture noisily quietly xtreg invest value capital, re
display "PIN e2.re.rc " _rc
foreach v in value capital _cons {
    capture noisily display "PIN e2.re.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN e2.re.se.`v' " %21.15g _se[`v']
}
foreach s in N N_g g_min g_avg g_max sigma_u sigma_e rho r2_w r2_b r2_o chi2 thta_min thta_50 thta_max {
    capture noisily display "PIN e2.re.`s' " %21.15g e(`s')
}
capture noisily quietly test value capital
capture noisily display "PIN e2.re.test.chi2 " %21.15g r(chi2)
capture noisily display "PIN e2.re.test.p " %21.15g r(p)
capture noisily quietly test value = capital
capture noisily display "PIN e2.re.test1.chi2 " %21.15g r(chi2)
capture noisily quietly lincom value + capital
capture noisily display "PIN e2.re.lincom.est " %21.15g r(estimate)
capture noisily display "PIN e2.re.lincom.se " %21.15g r(se)
capture noisily display "PIN e2.re.lincom.p " %21.15g r(p)
capture noisily quietly xtreg invest value capital, re vce(robust)
foreach v in value capital _cons {
    capture noisily display "PIN e2.re_r.se.`v' " %21.15g _se[`v']
}
* E3. between
capture noisily quietly xtreg invest value capital, be
display "PIN e3.be.rc " _rc
foreach v in value capital _cons {
    capture noisily display "PIN e3.be.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN e3.be.se.`v' " %21.15g _se[`v']
}
foreach s in N N_g r2_b rmse F df_m df_r {
    capture noisily display "PIN e3.be.`s' " %21.15g e(`s')
}
* E4. Hausman
capture noisily quietly xtreg invest value capital, fe
capture noisily estimates store ufe
capture noisily quietly xtreg invest value capital, re
capture noisily estimates store ure
capture noisily quietly hausman ufe ure
display "PIN e4.hausman.rc " _rc
capture noisily display "PIN e4.hausman.chi2 " %21.15g r(chi2)
capture noisily display "PIN e4.hausman.df " %21.15g r(df)
capture noisily display "PIN e4.hausman.p " %21.15g r(p)
* E5. areg and pooled OLS on the same rows
capture noisily quietly areg invest value capital, absorb(firm)
display "PIN e5.areg.rc " _rc
foreach v in value capital _cons {
    capture noisily display "PIN e5.areg.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN e5.areg.se.`v' " %21.15g _se[`v']
}
capture noisily display "PIN e5.areg.r2 " %21.15g e(r2)
capture noisily display "PIN e5.areg.N " %21.15g e(N)
* E6. lags and differences do not reach across a hole
gen li = L.invest
gen l2i = L2.invest
gen di = D.invest
gen fi = F.invest
foreach v in li l2i di fi {
    capture noisily quietly summarize `v'
    capture noisily display "PIN e6.`v'.n " r(N)
    capture noisily display "PIN e6.`v'.sum " %21.15g r(sum)
}
capture noisily quietly regress invest L.invest value
capture noisily display "PIN e6.lagreg.N " %21.15g e(N)
foreach v in value _cons {
    capture noisily display "PIN e6.lagreg.b.`v' " %21.15g _b[`v']
}
capture noisily display "PIN e6.lagreg.b.Linvest " %21.15g _b[L.invest]
capture noisily quietly xtreg invest L.invest value, fe
capture noisily display "PIN e6.lagfe.N " %21.15g e(N)
capture noisily display "PIN e6.lagfe.N_g " %21.15g e(N_g)
capture noisily display "PIN e6.lagfe.g_min " %21.15g e(g_min)
capture noisily display "PIN e6.lagfe.b.Linvest " %21.15g _b[L.invest]
capture noisily display "PIN e6.lagfe.se.value " %21.15g _se[value]
* E7. the balanced panel: results the earlier blocks did not read
use grunfeld, clear
xtset firm year
capture noisily quietly xtreg invest value capital, fe
foreach s in corr F_f g_min g_avg g_max df_r F {
    capture noisily display "PIN e7.fe.`s' " %21.15g e(`s')
}
capture noisily quietly xtreg invest value capital, re
foreach s in chi2 g_avg thta_min thta_50 thta_max {
    capture noisily display "PIN e7.re.`s' " %21.15g e(`s')
}
capture noisily quietly test value capital
capture noisily display "PIN e7.re.test.chi2 " %21.15g r(chi2)
capture noisily quietly lincom value - capital
capture noisily display "PIN e7.re.lincom.p " %21.15g r(p)
capture noisily quietly areg invest value capital, absorb(firm)
capture noisily display "PIN e7.areg.b.cons " %21.15g _b[_cons]
capture noisily display "PIN e7.areg.se.cons " %21.15g _se[_cons]
foreach s in r2 r2_a rmse df_r df_m N {
    capture noisily display "PIN e7.areg.`s' " %21.15g e(`s')
}
capture noisily quietly regress invest value capital
foreach s in rank mss rss ll ll_0 {
    capture noisily display "PIN e7.ols.`s' " %21.15g e(`s')
}
* E8. stored results the third comparison left open: e(df_m) of the
* fixed-effects fit under each variance estimator, and e(theta)
capture noisily quietly xtreg invest value capital, fe
capture noisily display "PIN e8.fe.df_m " %21.15g e(df_m)
capture noisily display "PIN e8.fe.df_a " %21.15g e(df_a)
capture noisily display "PIN e8.fe.rank " %21.15g e(rank)
capture noisily quietly xtreg invest value capital, fe vce(robust)
capture noisily display "PIN e8.fe_r.df_m " %21.15g e(df_m)
capture noisily display "PIN e8.fe_r.df_r " %21.15g e(df_r)
capture noisily quietly xtreg invest value capital, fe vce(cluster firm)
capture noisily display "PIN e8.fe_cl.df_m " %21.15g e(df_m)
capture noisily display "PIN e8.fe_cl.N_clust " %21.15g e(N_clust)
capture noisily quietly xtreg invest value capital, re
capture noisily display "PIN e8.re.theta " %21.15g e(theta)
capture noisily display "PIN e8.re.df_m " %21.15g e(df_m)
capture noisily display "PIN e8.re.Tbar " %21.15g e(Tbar)
capture noisily quietly xtreg invest value capital, be
capture noisily display "PIN e8.be.g_avg " %21.15g e(g_avg)
capture noisily display "PIN e8.be.r2 " %21.15g e(r2)
drop if mod(_n, 7) == 0
capture noisily quietly xtreg invest value capital, re
capture noisily display "PIN e8.re_unbal.Tbar " %21.15g e(Tbar)
capture noisily display "PIN e8.re_unbal.thta_5 " %21.15g e(thta_5)
capture noisily display "PIN e8.re_unbal.thta_95 " %21.15g e(thta_95)
capture noisily quietly xtreg invest value capital, fe
capture noisily display "PIN e8.fe_unbal.df_m " %21.15g e(df_m)
* E9. clustered standard errors: tests on (clusters - 1) degrees of freedom
use grunfeld, clear
xtset firm year
capture noisily quietly regress invest value capital, vce(cluster firm)
foreach s in df_r df_m F N_clust rmse {
    capture noisily display "PIN e9.ols_cl.`s' " %21.15g e(`s')
}
capture noisily quietly test value
capture noisily display "PIN e9.ols_cl.test.F " %21.15g r(F)
capture noisily display "PIN e9.ols_cl.test.df_r " %21.15g r(df_r)
capture noisily display "PIN e9.ols_cl.test.p " %21.15g r(p)
capture noisily quietly test value capital
capture noisily display "PIN e9.ols_cl.test2.F " %21.15g r(F)
capture noisily display "PIN e9.ols_cl.test2.p " %21.15g r(p)
capture noisily quietly lincom value + capital
capture noisily display "PIN e9.ols_cl.lincom.p " %21.15g r(p)
capture noisily quietly regress invest value capital, vce(robust)
capture noisily display "PIN e9.ols_r.df_r " %21.15g e(df_r)
capture noisily display "PIN e9.ols_r.F " %21.15g e(F)
capture noisily quietly xtreg invest value capital, fe vce(robust)
foreach s in df_r df_m F rank N_clust {
    capture noisily display "PIN e9.fe_r.`s' " %21.15g e(`s')
}
capture noisily quietly test value
capture noisily display "PIN e9.fe_r.test.F " %21.15g r(F)
capture noisily display "PIN e9.fe_r.test.df_r " %21.15g r(df_r)
capture noisily display "PIN e9.fe_r.test.p " %21.15g r(p)
capture noisily quietly xtreg invest value, fe vce(robust)
capture noisily display "PIN e9.fe_r1.df_m " %21.15g e(df_m)
capture noisily display "PIN e9.fe_r1.F " %21.15g e(F)
capture noisily quietly xtreg invest value capital year, fe vce(robust)
capture noisily display "PIN e9.fe_r3.df_m " %21.15g e(df_m)
capture noisily display "PIN e9.fe_r3.df_r " %21.15g e(df_r)
capture noisily display "PIN e9.fe_r3.F " %21.15g e(F)
capture noisily quietly xtreg invest value capital year, fe
capture noisily display "PIN e9.fe3.df_m " %21.15g e(df_m)
capture noisily quietly xtreg invest value capital, fe vce(cluster firm)
capture noisily display "PIN e9.fe_cl.df_r " %21.15g e(df_r)
capture noisily display "PIN e9.fe_cl.F " %21.15g e(F)
capture noisily quietly areg invest value capital, absorb(firm) vce(cluster firm)
capture noisily display "PIN e9.areg_cl.df_r " %21.15g e(df_r)
capture noisily quietly test value
capture noisily display "PIN e9.areg_cl.test.p " %21.15g r(p)
capture noisily quietly areg invest value capital, absorb(firm) vce(robust)
capture noisily display "PIN e9.areg_r.df_r " %21.15g e(df_r)
capture noisily quietly xtreg invest value capital, re vce(cluster firm)
capture noisily display "PIN e9.re_cl.chi2 " %21.15g e(chi2)
capture noisily quietly test value
capture noisily display "PIN e9.re_cl.test.chi2 " %21.15g r(chi2)

* ======================= F. factor variables ===========================
use grunfeld, clear
gen byte big = value > 1000
gen byte late = year >= 1945
gen byte era = 1 + (year >= 1942) + (year >= 1949)
* F1. i.var: levels, base level, joint tests
capture noisily quietly regress invest value i.firm
display "PIN f1.rc " _rc
foreach l in 2 3 10 {
    capture noisily display "PIN f1.b.`l' " %21.15g _b[`l'.firm]
    capture noisily display "PIN f1.se.`l' " %21.15g _se[`l'.firm]
}
capture noisily display "PIN f1.b.value " %21.15g _b[value]
capture noisily display "PIN f1.b.base " %21.15g _b[1b.firm]
capture noisily display "PIN f1.b.base_plain " %21.15g _b[1.firm]
foreach s in N df_m df_r rank r2 rss {
    capture noisily display "PIN f1.`s' " %21.15g e(`s')
}
capture noisily quietly test 2.firm 3.firm
display "PIN f1.test.rc " _rc
capture noisily display "PIN f1.test.F " %21.15g r(F)
capture noisily display "PIN f1.test.df " %21.15g r(df)
capture noisily quietly test 2.firm = 3.firm
capture noisily display "PIN f1.test_eq.F " %21.15g r(F)
capture noisily quietly testparm i.firm
display "PIN f1.testparm.rc " _rc
capture noisily display "PIN f1.testparm.F " %21.15g r(F)
capture noisily display "PIN f1.testparm.df " %21.15g r(df)
capture noisily display "PIN f1.testparm.p " %21.15g r(p)
* F2. choosing the base level
capture noisily quietly regress invest value ib3.firm
capture noisily display "PIN f2.ib3.b.1 " %21.15g _b[1.firm]
capture noisily display "PIN f2.ib3.b.cons " %21.15g _b[_cons]
capture noisily quietly regress invest value ib(last).firm
display "PIN f2.iblast.rc " _rc
capture noisily display "PIN f2.iblast.b.1 " %21.15g _b[1.firm]
capture noisily display "PIN f2.iblast.b.cons " %21.15g _b[_cons]
capture noisily quietly regress invest ibn.era, noconstant
display "PIN f2.ibn.rc " _rc
foreach l in 1 2 3 {
    capture noisily display "PIN f2.ibn.b.`l' " %21.15g _b[`l'.era]
}
capture noisily display "PIN f2.ibn.df_m " %21.15g e(df_m)
* F3. the levels are those of the estimation sample
capture noisily quietly regress invest value i.firm if firm >= 3 & firm <= 5
display "PIN f3.sub.rc " _rc
capture noisily display "PIN f3.sub.b.4 " %21.15g _b[4.firm]
capture noisily display "PIN f3.sub.b.5 " %21.15g _b[5.firm]
capture noisily display "PIN f3.sub.b.cons " %21.15g _b[_cons]
capture noisily display "PIN f3.sub.df_m " %21.15g e(df_m)
capture noisily display "PIN f3.sub.rank " %21.15g e(rank)
xtset firm year
capture noisily quietly regress D.invest i.year if firm <= 2
display "PIN f3.lag.rc " _rc
capture noisily display "PIN f3.lag.N " %21.15g e(N)
capture noisily display "PIN f3.lag.df_m " %21.15g e(df_m)
capture noisily display "PIN f3.lag.b.1937 " %21.15g _b[1937.year]
capture noisily display "PIN f3.lag.b.1954 " %21.15g _b[1954.year]
capture noisily display "PIN f3.lag.b.cons " %21.15g _b[_cons]
* F4. interactions of two factors
capture noisily quietly regress invest i.big#i.late
display "PIN f4.cells.rc " _rc
capture noisily display "PIN f4.cells.df_m " %21.15g e(df_m)
capture noisily display "PIN f4.cells.rss " %21.15g e(rss)
capture noisily display "PIN f4.cells.b.01 " %21.15g _b[0.big#1.late]
capture noisily display "PIN f4.cells.b.10 " %21.15g _b[1.big#0.late]
capture noisily display "PIN f4.cells.b.11 " %21.15g _b[1.big#1.late]
capture noisily display "PIN f4.cells.b.cons " %21.15g _b[_cons]
capture noisily quietly regress invest i.big##i.late
capture noisily display "PIN f4.full.df_m " %21.15g e(df_m)
capture noisily display "PIN f4.full.b.big " %21.15g _b[1.big]
capture noisily display "PIN f4.full.b.late " %21.15g _b[1.late]
capture noisily display "PIN f4.full.b.11 " %21.15g _b[1.big#1.late]
capture noisily display "PIN f4.full.se.11 " %21.15g _se[1.big#1.late]
capture noisily quietly regress invest i.era i.era#i.big
display "PIN f4.nested.rc " _rc
capture noisily display "PIN f4.nested.df_m " %21.15g e(df_m)
capture noisily display "PIN f4.nested.rss " %21.15g e(rss)
capture noisily display "PIN f4.nested.b.era2 " %21.15g _b[2.era]
capture noisily display "PIN f4.nested.b.11 " %21.15g _b[1.era#1.big]
capture noisily display "PIN f4.nested.b.31 " %21.15g _b[3.era#1.big]
capture noisily quietly regress invest ib2.era##i.big
capture noisily display "PIN f4.ib2.df_m " %21.15g e(df_m)
capture noisily display "PIN f4.ib2.b.31 " %21.15g _b[3.era#1.big]
capture noisily display "PIN f4.ib2.b.cons " %21.15g _b[_cons]
capture noisily quietly regress invest era#big
display "PIN f4.bare.rc " _rc
capture noisily display "PIN f4.bare.df_m " %21.15g e(df_m)
capture noisily display "PIN f4.bare.rss " %21.15g e(rss)
* F5. a factor and a continuous variable
capture noisily quietly regress invest i.big#c.value
display "PIN f5.slopes.rc " _rc
capture noisily display "PIN f5.slopes.df_m " %21.15g e(df_m)
capture noisily display "PIN f5.slopes.rss " %21.15g e(rss)
capture noisily display "PIN f5.slopes.b.0 " %21.15g _b[0.big#c.value]
capture noisily display "PIN f5.slopes.b.1 " %21.15g _b[1.big#c.value]
capture noisily display "PIN f5.slopes.b.cons " %21.15g _b[_cons]
capture noisily quietly regress invest i.big##c.value
capture noisily display "PIN f5.full.df_m " %21.15g e(df_m)
capture noisily display "PIN f5.full.b.value " %21.15g _b[value]
capture noisily display "PIN f5.full.b.big " %21.15g _b[1.big]
capture noisily display "PIN f5.full.b.inter " %21.15g _b[1.big#c.value]
capture noisily display "PIN f5.full.se.inter " %21.15g _se[1.big#c.value]
capture noisily quietly regress invest i.era i.era#c.value capital
capture noisily display "PIN f5.sep.df_m " %21.15g e(df_m)
capture noisily display "PIN f5.sep.rss " %21.15g e(rss)
capture noisily display "PIN f5.sep.b.1 " %21.15g _b[1.era#c.value]
capture noisily display "PIN f5.sep.b.3 " %21.15g _b[3.era#c.value]
capture noisily quietly testparm i.era#c.value
capture noisily display "PIN f5.sep.testparm.F " %21.15g r(F)
capture noisily display "PIN f5.sep.testparm.df " %21.15g r(df)
capture noisily quietly regress invest c.value##c.value
capture noisily display "PIN f5.sq.df_m " %21.15g e(df_m)
capture noisily display "PIN f5.sq.b.value " %21.15g _b[value]
capture noisily display "PIN f5.sq.b.sq " %21.15g _b[c.value#c.value]
capture noisily quietly regress invest c.value#c.capital value capital
capture noisily display "PIN f5.cc.b " %21.15g _b[c.value#c.capital]
capture noisily display "PIN f5.cc.se " %21.15g _se[c.value#c.capital]
capture noisily quietly regress invest i.era##i.big##c.value
display "PIN f5.three.rc " _rc
capture noisily display "PIN f5.three.df_m " %21.15g e(df_m)
capture noisily display "PIN f5.three.rss " %21.15g e(rss)
capture noisily display "PIN f5.three.b " %21.15g _b[3.era#1.big#c.value]
* F6. which of two collinear variables goes
gen vc = value + capital
capture noisily quietly regress invest value capital vc
display "PIN f6.sum.rc " _rc
capture noisily display "PIN f6.sum.df_m " %21.15g e(df_m)
capture noisily display "PIN f6.sum.rank " %21.15g e(rank)
capture noisily display "PIN f6.sum.b.value " %21.15g _b[value]
capture noisily display "PIN f6.sum.b.capital " %21.15g _b[capital]
capture noisily quietly regress invest vc value capital
capture noisily display "PIN f6.sum2.b.vc " %21.15g _b[vc]
capture noisily display "PIN f6.sum2.b.value " %21.15g _b[value]
gen byte d1 = firm <= 5
gen byte d2 = firm > 5
capture noisily quietly regress invest d1 d2
capture noisily display "PIN f6.trap.df_m " %21.15g e(df_m)
capture noisily display "PIN f6.trap.b.d1 " %21.15g _b[d1]
capture noisily display "PIN f6.trap.b.cons " %21.15g _b[_cons]
capture noisily quietly logit big d1 d2 capital
display "PIN f6.logit.rc " _rc
capture noisily display "PIN f6.logit.b.d1 " %21.15g _b[d1]
capture noisily display "PIN f6.logit.b.cons " %21.15g _b[_cons]
* F7. factor variables in other estimators
capture noisily quietly logit big i.era capital
display "PIN f7.logit.rc " _rc
capture noisily display "PIN f7.logit.ll " %21.15g e(ll)
foreach l in 2 3 {
    capture noisily display "PIN f7.logit.b.`l' " %21.15g _b[`l'.era]
    capture noisily display "PIN f7.logit.se.`l' " %21.15g _se[`l'.era]
}
capture noisily quietly test 2.era 3.era
capture noisily display "PIN f7.logit.test.chi2 " %21.15g r(chi2)
capture noisily display "PIN f7.logit.test.p " %21.15g r(p)
capture noisily display "PIN f7.logit.test.df " %21.15g r(df)
capture noisily quietly testparm i.era
capture noisily display "PIN f7.logit.testparm.chi2 " %21.15g r(chi2)
capture noisily quietly xtreg invest value i.late, fe
capture noisily display "PIN f7.fe.b.late " %21.15g _b[1.late]
capture noisily display "PIN f7.fe.se.late " %21.15g _se[1.late]
capture noisily quietly xtreg invest value i.era#c.capital, re
display "PIN f7.re.rc " _rc
foreach l in 1 2 3 {
    capture noisily display "PIN f7.re.b.`l' " %21.15g _b[`l'.era#c.capital]
}
capture noisily quietly poisson era i.big value
capture noisily display "PIN f7.poisson.b.big " %21.15g _b[1.big]
capture noisily display "PIN f7.poisson.ll " %21.15g e(ll)
* F8. margins: derivatives through interactions, and for a factor level
* the change from its base level
capture noisily quietly logit big i.era##c.capital invest
capture noisily quietly margins, dydx(*) post
display "PIN f8.logit.rc " _rc
foreach v in capital invest {
    capture noisily display "PIN f8.logit.b.`v' " %21.15g _b[`v']
    capture noisily display "PIN f8.logit.se.`v' " %21.15g _se[`v']
}
foreach l in 2 3 {
    capture noisily display "PIN f8.logit.b.`l' " %21.15g _b[`l'.era]
    capture noisily display "PIN f8.logit.se.`l' " %21.15g _se[`l'.era]
}
capture noisily quietly regress invest c.value##c.value i.era
capture noisily quietly margins, dydx(value) post
display "PIN f8.ols.rc " _rc
capture noisily display "PIN f8.ols.b.value " %21.15g _b[value]
capture noisily display "PIN f8.ols.se.value " %21.15g _se[value]
capture noisily quietly probit big i.era capital
capture noisily quietly margins, dydx(*) post
capture noisily display "PIN f8.probit.b.capital " %21.15g _b[capital]
capture noisily display "PIN f8.probit.se.capital " %21.15g _se[capital]
capture noisily display "PIN f8.probit.b.3 " %21.15g _b[3.era]
capture noisily display "PIN f8.probit.se.3 " %21.15g _se[3.era]
capture noisily quietly poisson era value i.big
capture noisily quietly margins, dydx(*) post
capture noisily display "PIN f8.poisson.b.value " %21.15g _b[value]
capture noisily display "PIN f8.poisson.se.value " %21.15g _se[value]
capture noisily display "PIN f8.poisson.b.big " %21.15g _b[1.big]
capture noisily display "PIN f8.poisson.se.big " %21.15g _se[1.big]
capture noisily quietly logit big capital invest
capture noisily quietly margins, dydx(*) atmeans post
capture noisily display "PIN f8.atmeans.b.capital " %21.15g _b[capital]
capture noisily display "PIN f8.atmeans.se.invest " %21.15g _se[invest]
* F9. which collinear variable goes.  The third comparison showed that it
* is not simply the later one (value capital vc: Stata omits capital).
* Each pin is three digits, one per regressor in the order written, 1
* where the coefficient is exactly 0 (omitted).
use grunfeld, clear
xtset firm year
gen byte big = value > 1000
gen vc = value + capital
gen v2 = 2*value
gen vh = value/1000
gen vdup = value
gen byte e1 = year < 1942
gen byte e2 = year >= 1942 & year < 1949
gen byte e3 = year >= 1949
foreach l in "capital value vc" "vc capital value" "capital vc value" "value vc capital" {
    local a : word 1 of `l'
    local b : word 2 of `l'
    local c : word 3 of `l'
    capture noisily quietly regress invest `l'
    capture noisily display "PIN f9.sum.`a'_`b'_`c' " (_b[`a']==0) (_b[`b']==0) (_b[`c']==0)
}
foreach l in "value v2" "v2 value" "value vh" "vh value" "value vdup" "vdup value" {
    local a : word 1 of `l'
    local b : word 2 of `l'
    capture noisily quietly regress invest `l' capital
    capture noisily display "PIN f9.copy.`a'_`b' " (_b[`a']==0) (_b[`b']==0) (_b[capital]==0)
}
foreach l in "e1 e2 e3" "e3 e2 e1" "e3 e1 e2" "e2 e3 e1" {
    local a : word 1 of `l'
    local b : word 2 of `l'
    local c : word 3 of `l'
    capture noisily quietly regress invest `l'
    capture noisily display "PIN f9.dummies.`a'_`b'_`c' " (_b[`a']==0) (_b[`b']==0) (_b[`c']==0)
}
capture noisily quietly regress invest value capital vc, noconstant
capture noisily display "PIN f9.nocons " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest e1 e2 e3, noconstant
capture noisily display "PIN f9.nocons_dummies " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0)
capture noisily quietly xtreg invest value capital vc, fe
capture noisily display "PIN f9.fe " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly xtreg invest value capital vc, re
capture noisily display "PIN f9.re " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
* (a logit of big on these stops in Stata: big is value > 1000, which
* value predicts perfectly; hi is not a function of the regressors)
gen byte hi = invest > 100
capture noisily quietly logit hi capital vc value
capture noisily display "PIN f9.logit_hi " (_b[capital]==0) (_b[vc]==0) (_b[value]==0)
capture noisily quietly probit hi value capital vc
capture noisily display "PIN f9.probit_hi " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly poisson year e1 e2 e3
capture noisily display "PIN f9.poisson_dummies " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0)
capture noisily quietly logit big e3 e2 e1
capture noisily display "PIN f9.logit_dummies " (_b[e3]==0) (_b[e2]==0) (_b[e1]==0)
capture noisily quietly areg invest value capital vc, absorb(firm)
display "PIN f9.areg.rc " _rc
capture noisily display "PIN f9.areg " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
* F10. what tells the readings of F9 apart: the sign of y reversed, y
* shifted, weights, a fourth regressor.  (Run 6: the dependent variable
* has no part in it.  regress leaves out the same variable with -y.)
gen ny = -invest
gen sy = invest - 1000
capture noisily quietly regress ny value capital vc
capture noisily display "PIN f10.neg.sum " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress ny e1 e2 e3
capture noisily display "PIN f10.neg.dummies " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0)
capture noisily quietly regress ny e3 e2 e1
capture noisily display "PIN f10.neg.dummies_rev " (_b[e3]==0) (_b[e2]==0) (_b[e1]==0)
capture noisily quietly regress sy value capital vc
capture noisily display "PIN f10.shift.sum " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress sy vc capital value
capture noisily display "PIN f10.shift.sum_rev " (_b[vc]==0) (_b[capital]==0) (_b[value]==0)
capture noisily quietly regress sy value capital vc, noconstant
capture noisily display "PIN f10.shift.nocons " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest e1 e2 e3 value
capture noisily display "PIN f10.dummies_x " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0)
capture noisily quietly regress invest value capital vc [aweight = year]
capture noisily display "PIN f10.aw " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest value capital vc, vce(cluster firm)
capture noisily display "PIN f10.cluster " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest value capital vc v2
capture noisily display "PIN f10.two " (_b[value]==0) (_b[capital]==0) (_b[vc]==0) (_b[v2]==0)
capture noisily quietly xtreg invest vc capital value, fe
capture noisily display "PIN f10.fe_rev " (_b[vc]==0) (_b[capital]==0) (_b[value]==0)
capture noisily quietly xtreg invest e1 e2 e3, fe
capture noisily display "PIN f10.fe_dummies " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0)
* collinear regressors in ivregress: tea refuses (198); if Stata drops
* one, its return code is 0 and the pins after it say which
capture noisily quietly ivregress 2sls invest capital vc (value = L.value)
display "PIN f10.iv.rc " _rc
capture noisily display "PIN f10.iv " (_b[capital]==0) (_b[vc]==0) (_b[value]==0)

* F11. more of the same, to tell a rule from a coincidence.  tea now
* does what reproduces every regress outcome of F9 and F10: cross
* products in deviations from the means, then the sweep operator, each
* time on the variable with the most left on the diagonal.  When two
* variables have exactly as much left in exact arithmetic (value and
* capital, once their sum is in), the last digits of a double sum decide.
* The 26 outcomes so far could be matched by luck; these cannot all be.
* q1-q4 and year, firm, yf are the cases where the sums are exact and
* the order of the list should decide (the first of the tied goes in).
gen iv = invest + value
gen ic = invest + capital
gen vy = value + year
gen cy = capital + year
gen yf = year + firm
gen dvc = value - capital
gen s3 = invest + value + capital
gen w23 = 2*value + 3*capital
gen byte g1 = firm <= 3
gen byte g2 = firm >= 4 & firm <= 7
gen byte g3 = firm >= 8
gen byte q1 = year < 1940
gen byte q2 = year >= 1940 & year < 1945
gen byte q3 = year >= 1945 & year < 1950
gen byte q4 = year >= 1950
capture noisily quietly regress capital invest value iv
capture noisily display "PIN f11.iv.a " (_b[invest]==0) (_b[value]==0) (_b[iv]==0)
capture noisily quietly regress capital iv value invest
capture noisily display "PIN f11.iv.b " (_b[iv]==0) (_b[value]==0) (_b[invest]==0)
capture noisily quietly regress value invest capital ic
capture noisily display "PIN f11.ic.a " (_b[invest]==0) (_b[capital]==0) (_b[ic]==0)
capture noisily quietly regress value ic capital invest
capture noisily display "PIN f11.ic.b " (_b[ic]==0) (_b[capital]==0) (_b[invest]==0)
capture noisily quietly regress invest value year vy
capture noisily display "PIN f11.vy.a " (_b[value]==0) (_b[year]==0) (_b[vy]==0)
capture noisily quietly regress invest vy year value
capture noisily display "PIN f11.vy.b " (_b[vy]==0) (_b[year]==0) (_b[value]==0)
capture noisily quietly regress invest capital year cy
capture noisily display "PIN f11.cy " (_b[capital]==0) (_b[year]==0) (_b[cy]==0)
capture noisily quietly regress invest year firm yf
capture noisily display "PIN f11.yf.a " (_b[year]==0) (_b[firm]==0) (_b[yf]==0)
capture noisily quietly regress invest yf firm year
capture noisily display "PIN f11.yf.b " (_b[yf]==0) (_b[firm]==0) (_b[year]==0)
capture noisily quietly regress invest firm year yf
capture noisily display "PIN f11.yf.c " (_b[firm]==0) (_b[year]==0) (_b[yf]==0)
capture noisily quietly regress invest value capital dvc
capture noisily display "PIN f11.dvc.a " (_b[value]==0) (_b[capital]==0) (_b[dvc]==0)
capture noisily quietly regress invest dvc capital value
capture noisily display "PIN f11.dvc.b " (_b[dvc]==0) (_b[capital]==0) (_b[value]==0)
capture noisily quietly regress year invest value capital s3
capture noisily display "PIN f11.s3.a " (_b[invest]==0) (_b[value]==0) (_b[capital]==0) (_b[s3]==0)
capture noisily quietly regress year s3 capital value invest
capture noisily display "PIN f11.s3.b " (_b[s3]==0) (_b[capital]==0) (_b[value]==0) (_b[invest]==0)
capture noisily quietly regress invest value capital w23
capture noisily display "PIN f11.w23 " (_b[value]==0) (_b[capital]==0) (_b[w23]==0)
capture noisily quietly regress invest g1 g2 g3
capture noisily display "PIN f11.g.a " (_b[g1]==0) (_b[g2]==0) (_b[g3]==0)
capture noisily quietly regress invest g3 g2 g1
capture noisily display "PIN f11.g.b " (_b[g3]==0) (_b[g2]==0) (_b[g1]==0)
capture noisily quietly regress invest g1 g3 g2
capture noisily display "PIN f11.g.c " (_b[g1]==0) (_b[g3]==0) (_b[g2]==0)
capture noisily quietly regress invest q1 q2 q3 q4
capture noisily display "PIN f11.q.a " (_b[q1]==0) (_b[q2]==0) (_b[q3]==0) (_b[q4]==0)
capture noisily quietly regress invest q4 q3 q2 q1
capture noisily display "PIN f11.q.b " (_b[q4]==0) (_b[q3]==0) (_b[q2]==0) (_b[q1]==0)
capture noisily quietly regress invest q2 q1 q4 q3
capture noisily display "PIN f11.q.c " (_b[q2]==0) (_b[q1]==0) (_b[q4]==0) (_b[q3]==0)
capture noisily quietly regress invest q1 q2 q3 q4 value
capture noisily display "PIN f11.q.x " (_b[q1]==0) (_b[q2]==0) (_b[q3]==0) (_b[q4]==0) (_b[value]==0)
capture noisily quietly regress invest g1 g2 g3 capital
capture noisily display "PIN f11.g.x " (_b[g1]==0) (_b[g2]==0) (_b[g3]==0) (_b[capital]==0)
capture noisily quietly regress invest value capital vc if firm <= 5
capture noisily display "PIN f11.if.firm " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest value capital vc if year >= 1945
capture noisily display "PIN f11.if.year " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest value capital vc in 1/100
capture noisily display "PIN f11.in " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest capital value vc if firm != 1
capture noisily display "PIN f11.if.not1 " (_b[capital]==0) (_b[value]==0) (_b[vc]==0)
capture noisily quietly regress invest capital value vc, vce(robust)
capture noisily display "PIN f11.robust " (_b[capital]==0) (_b[value]==0) (_b[vc]==0)
capture noisily quietly regress invest value capital vc [fweight = firm]
capture noisily display "PIN f11.fw " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest value capital vc [aweight = value]
capture noisily display "PIN f11.aw " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
capture noisily quietly regress invest g1 g2 g3 [aweight = year]
capture noisily display "PIN f11.aw.g " (_b[g1]==0) (_b[g2]==0) (_b[g3]==0)
capture noisily quietly regress invest value capital dvc, noconstant
capture noisily display "PIN f11.nocons.dvc " (_b[value]==0) (_b[capital]==0) (_b[dvc]==0)
capture noisily quietly regress capital invest value iv, noconstant
capture noisily display "PIN f11.nocons.iv " (_b[invest]==0) (_b[value]==0) (_b[iv]==0)
capture noisily quietly regress invest year firm yf, noconstant
capture noisily display "PIN f11.nocons.yf " (_b[year]==0) (_b[firm]==0) (_b[yf]==0)
* areg and ivregress take the variables in order (run 6); ivregress
* takes the endogenous ones first
capture noisily quietly areg invest vc capital value, absorb(firm)
capture noisily display "PIN f11.areg.rev " (_b[vc]==0) (_b[capital]==0) (_b[value]==0)
capture noisily quietly areg invest e1 e2 e3, absorb(firm)
capture noisily display "PIN f11.areg.dummies " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0)
capture noisily quietly ivregress 2sls invest vc capital (value = L.value)
display "PIN f11.iv.rev.rc " _rc
capture noisily display "PIN f11.iv.rev " (_b[vc]==0) (_b[capital]==0) (_b[value]==0)
capture noisily quietly ivregress 2sls invest capital (value vc = L.value L.capital)
display "PIN f11.iv.endog.rc " _rc
capture noisily display "PIN f11.iv.endog " (_b[capital]==0) (_b[value]==0) (_b[vc]==0)
capture noisily quietly ivregress 2sls invest capital vc (value = L.value)
capture noisily display "PIN f11.iv.b.capital " %21.15g _b[capital]
capture noisily display "PIN f11.iv.se.value " %21.15g _se[value]
capture noisily display "PIN f11.iv.N " %21.15g e(N)
capture noisily quietly ivregress 2sls invest capital (value = L.value), small vce(cluster firm)
capture noisily display "PIN f11.iv.cluster.df_r " %21.15g e(df_r)
capture noisily quietly lincom capital + value
capture noisily display "PIN f11.iv.cluster.lincom_p " %21.15g r(p)
* a storage type before the name in predict
capture noisily quietly regress invest value capital
capture noisily quietly predict double pxb
capture noisily quietly summarize pxb
capture noisily display "PIN f11.predict_double.mean " %21.15g r(mean)
* other data: 4406 observations, and 16
use nmes1988, clear
gen vs = visits + nvisits
gen as = age + school
gen ci = chronic + income
gen byte c0 = chronic == 0
gen byte c1 = chronic == 1
gen byte c2 = chronic >= 2
capture noisily quietly regress hospital visits nvisits vs
capture noisily display "PIN f11.nmes.vs.a " (_b[visits]==0) (_b[nvisits]==0) (_b[vs]==0)
capture noisily quietly regress hospital vs nvisits visits
capture noisily display "PIN f11.nmes.vs.b " (_b[vs]==0) (_b[nvisits]==0) (_b[visits]==0)
capture noisily quietly regress visits age school as
capture noisily display "PIN f11.nmes.as " (_b[age]==0) (_b[school]==0) (_b[as]==0)
capture noisily quietly regress visits chronic income ci
capture noisily display "PIN f11.nmes.ci " (_b[chronic]==0) (_b[income]==0) (_b[ci]==0)
capture noisily quietly regress visits c0 c1 c2
capture noisily display "PIN f11.nmes.c.a " (_b[c0]==0) (_b[c1]==0) (_b[c2]==0)
capture noisily quietly regress visits c2 c1 c0
capture noisily display "PIN f11.nmes.c.b " (_b[c2]==0) (_b[c1]==0) (_b[c0]==0)
capture noisily quietly regress visits c0 c1 c2 income
capture noisily display "PIN f11.nmes.c.x " (_b[c0]==0) (_b[c1]==0) (_b[c2]==0) (_b[income]==0)
use longley, clear
gen ge = gnp + employed
gen pa = population + armedforces
capture noisily quietly regress unemployed gnp employed ge
capture noisily display "PIN f11.longley.ge " (_b[gnp]==0) (_b[employed]==0) (_b[ge]==0)
capture noisily quietly regress unemployed population armedforces pa
capture noisily display "PIN f11.longley.pa " (_b[population]==0) (_b[armedforces]==0) (_b[pa]==0)
capture noisily quietly regress unemployed pa armedforces population
capture noisily display "PIN f11.longley.pa.rev " (_b[pa]==0) (_b[armedforces]==0) (_b[population]==0)

* ======================= G. tabulate ===================================
use nmes1988, clear
* G1. one variable
capture noisily quietly tabulate health
display "PIN g1.rc " _rc
capture noisily display "PIN g1.N " r(N)
capture noisily display "PIN g1.r " r(r)
capture noisily quietly tabulate health if visits > 3
capture noisily display "PIN g1.if.N " r(N)
capture noisily quietly tabulate chronic
capture noisily display "PIN g1.num.N " r(N)
capture noisily display "PIN g1.num.r " r(r)
capture noisily quietly tabulate health [aweight = chronic]
display "PIN g1.aw.rc " _rc
capture noisily display "PIN g1.aw.N " %21.15g r(N)
capture noisily quietly tabulate health [fweight = chronic]
display "PIN g1.fw.rc " _rc
capture noisily display "PIN g1.fw.N " r(N)
capture noisily display "PIN g1.fw.r " r(r)
* G2. two variables, and the tests of independence
capture noisily quietly tabulate health gender, chi2 lrchi2 V
display "PIN g2.rc " _rc
foreach s in N r c chi2 p chi2_lr p_lr CramersV {
    capture noisily display "PIN g2.`s' " %21.15g r(`s')
}
capture noisily quietly tabulate chronic insurance, chi2
display "PIN g2.num.rc " _rc
foreach s in N r c chi2 p {
    capture noisily display "PIN g2.num.`s' " %21.15g r(`s')
}
capture noisily quietly tabulate gender insurance, chi2 V
foreach s in N r c chi2 p CramersV {
    capture noisily display "PIN g2.two.`s' " %21.15g r(`s')
}
capture noisily quietly tabulate health gender if visits > 3 & chronic < 3, chi2
foreach s in N chi2 p {
    capture noisily display "PIN g2.if.`s' " %21.15g r(`s')
}
capture noisily quietly tabulate health gender [fweight = chronic], chi2
display "PIN g2.fw.rc " _rc
foreach s in N chi2 {
    capture noisily display "PIN g2.fw.`s' " %21.15g r(`s')
}
capture noisily quietly tabulate health gender, row column cell nofreq
display "PIN g2.pct.rc " _rc
capture noisily display "PIN g2.pct.N " r(N)
capture noisily tabulate health gender region
display "PIN g2.three.rc " _rc
* G3. missing values
use grunfeld, clear
gen byte era = 1 + (year >= 1942) + (year >= 1949)
replace era = . if firm == 10 & year > 1950
gen byte big = value > 1000
capture noisily quietly tabulate era
capture noisily display "PIN g3.N " r(N)
capture noisily display "PIN g3.r " r(r)
capture noisily quietly tabulate era, missing
capture noisily display "PIN g3.miss.N " r(N)
capture noisily display "PIN g3.miss.r " r(r)
capture noisily quietly tabulate era big, chi2
capture noisily display "PIN g3.two.N " r(N)
capture noisily display "PIN g3.two.chi2 " %21.15g r(chi2)
capture noisily quietly tabulate era big, missing chi2
capture noisily display "PIN g3.two_miss.N " r(N)
capture noisily display "PIN g3.two_miss.r " r(r)
capture noisily display "PIN g3.two_miss.chi2 " %21.15g r(chi2)
* G4. indicator variables
capture noisily quietly tabulate era, generate(e_)
display "PIN g4.rc " _rc
foreach v in e_1 e_2 e_3 {
    capture noisily quietly summarize `v'
    capture noisily display "PIN g4.`v'.n " r(N)
    capture noisily display "PIN g4.`v'.sum " %21.15g r(sum)
}
capture noisily quietly tabulate firm, generate(f_)
capture noisily quietly summarize f_10
capture noisily display "PIN g4.f_10.sum " %21.15g r(sum)
quietly describe
capture noisily display "PIN g4.k " r(k)

* ======================= H. merge and reshape ==========================
* a firm-level file: firm 4 is not in it, firm 77 is in it alone
use grunfeld, clear
collapse (mean) mval = value (count) nyr = invest, by(firm)
drop if firm == 4
local n1 = _N + 1
set obs `n1'
replace firm = 77 in `n1'
replace mval = 1 in `n1'
save cmp_firms, replace
* H1. m:1
use grunfeld, clear
drop if firm == 9
capture noisily quietly merge m:1 firm using cmp_firms
display "PIN h1.rc " _rc
display "PIN h1.N " _N
forvalues m = 1/3 {
    quietly count if _merge == `m'
    capture noisily display "PIN h1.merge`m' " r(N)
}
quietly summarize mval
capture noisily display "PIN h1.mval.n " r(N)
capture noisily display "PIN h1.mval.sum " %21.15g r(sum)
quietly summarize invest
capture noisily display "PIN h1.invest.n " r(N)
quietly describe
capture noisily display "PIN h1.k " r(k)
* a second merge finds _merge in the way
capture noisily quietly merge m:1 firm using cmp_firms
display "PIN h1.again.rc " _rc
* H2. keep(), keepusing(), generate(), nogenerate
use grunfeld, clear
capture noisily quietly merge m:1 firm using cmp_firms, keep(match) nogenerate
display "PIN h2.match.rc " _rc
display "PIN h2.match.N " _N
quietly describe
capture noisily display "PIN h2.match.k " r(k)
use grunfeld, clear
capture noisily quietly merge m:1 firm using cmp_firms, keep(master match) keepusing(mval) generate(mm)
display "PIN h2.kept.N " _N
quietly describe
capture noisily display "PIN h2.kept.k " r(k)
quietly count if mm == 1
capture noisily display "PIN h2.kept.master " r(N)
use grunfeld, clear
capture noisily quietly merge m:1 firm using cmp_firms, keep(using)
display "PIN h2.using.N " _N
* H3. the keys must identify the rows where 1 is claimed
use grunfeld, clear
capture noisily merge 1:1 firm using cmp_firms
display "PIN h3.notunique.rc " _rc
display "PIN h3.notunique.N " _N
use grunfeld, clear
capture noisily merge 1:m firm using cmp_firms
display "PIN h3.notunique2.rc " _rc
use cmp_firms, clear
capture noisily quietly merge 1:m firm using grunfeld
display "PIN h3.onem.rc " _rc
display "PIN h3.onem.N " _N
forvalues m = 1/3 {
    quietly count if _merge == `m'
    capture noisily display "PIN h3.onem.merge`m' " r(N)
}
use grunfeld, clear
capture noisily quietly merge 1:1 firm year using grunfeld
display "PIN h3.self.rc " _rc
quietly count if _merge == 3
capture noisily display "PIN h3.self.match " r(N)
* H4. assert()
use grunfeld, clear
capture noisily merge m:1 firm using cmp_firms, assert(match)
display "PIN h4.assert.rc " _rc
use grunfeld, clear
drop if firm == 4
capture noisily quietly merge m:1 firm using cmp_firms, assert(match using)
display "PIN h4.assert_ok.rc " _rc
display "PIN h4.assert_ok.N " _N
* H5. update and replace
use grunfeld, clear
keep if year == 1935
keep firm invest value
replace value = . if firm <= 3
replace invest = 0 if firm == 5
save cmp_holes, replace
use grunfeld, clear
keep if year == 1935
keep firm invest value capital
capture noisily quietly merge 1:1 firm using cmp_holes
display "PIN h5.plain.rc " _rc
quietly summarize invest
capture noisily display "PIN h5.plain.invest " %21.15g r(sum)
use grunfeld, clear
keep if year == 1935
keep firm invest value capital
save cmp_1935, replace
use cmp_holes, clear
capture noisily quietly merge 1:1 firm using cmp_1935, update
display "PIN h5.update.rc " _rc
forvalues m = 1/5 {
    quietly count if _merge == `m'
    capture noisily display "PIN h5.update.merge`m' " r(N)
}
quietly summarize value
capture noisily display "PIN h5.update.value.n " r(N)
capture noisily display "PIN h5.update.value.sum " %21.15g r(sum)
quietly summarize invest
capture noisily display "PIN h5.update.invest.sum " %21.15g r(sum)
use cmp_holes, clear
capture noisily quietly merge 1:1 firm using cmp_1935, update replace
display "PIN h5.replace.rc " _rc
forvalues m = 3/5 {
    quietly count if _merge == `m'
    capture noisily display "PIN h5.replace.merge`m' " r(N)
}
quietly summarize invest
capture noisily display "PIN h5.replace.invest.sum " %21.15g r(sum)
* H6. reshape wide, with a hole, and back
use grunfeld, clear
keep if year <= 1938
drop if firm == 3 & year == 1936
capture noisily quietly reshape wide invest value capital, i(firm) j(year)
display "PIN h6.wide.rc " _rc
display "PIN h6.wide.N " _N
quietly describe
capture noisily display "PIN h6.wide.k " r(k)
quietly summarize invest1936
capture noisily display "PIN h6.wide.invest1936.n " r(N)
capture noisily display "PIN h6.wide.invest1936.sum " %21.15g r(sum)
quietly summarize capital1938
capture noisily display "PIN h6.wide.capital1938.sum " %21.15g r(sum)
* the order of the new variables: how many lie from invest1935 to invest1936
preserve
capture noisily keep invest1935-invest1936
quietly describe
capture noisily display "PIN h6.wide.span " r(k)
restore
capture noisily quietly reshape long invest value capital, i(firm) j(year)
display "PIN h6.long.rc " _rc
display "PIN h6.long.N " _N
quietly count if missing(invest)
capture noisily display "PIN h6.long.missing " r(N)
foreach v in invest value capital year {
    quietly summarize `v'
    capture noisily display "PIN h6.long.`v'.n " r(N)
    capture noisily display "PIN h6.long.`v'.sum " %21.15g r(sum)
}
display "PIN h6.long.first " firm[1] " " year[1] " " firm[5] " " year[5]
* H7. what reshape refuses
use grunfeld, clear
capture noisily reshape wide invest, i(firm) j(year)
display "PIN h7.notconstant.rc " _rc
display "PIN h7.notconstant.N " _N
use grunfeld, clear
keep firm year invest
replace year = 1935 if year == 1936 & firm == 2
capture noisily reshape wide invest, i(firm) j(year)
display "PIN h7.notunique.rc " _rc
use grunfeld, clear
keep firm year invest
capture noisily quietly reshape wide invest, i(year) j(firm)
display "PIN h7.byfirm.rc " _rc
display "PIN h7.byfirm.N " _N
quietly describe
capture noisily display "PIN h7.byfirm.k " r(k)
quietly summarize invest10
capture noisily display "PIN h7.byfirm.invest10.sum " %21.15g r(sum)
capture noisily quietly reshape long invest, i(year) j(firm)
display "PIN h7.back.N " _N
quietly summarize invest
capture noisily display "PIN h7.back.invest.sum " %21.15g r(sum)
* H8. a string j
use grunfeld, clear
keep if year <= 1937
keep firm year invest
gen str5 yr = "y" + string(year)
drop year
capture noisily quietly reshape wide invest, i(firm) j(yr) string
display "PIN h8.wide.rc " _rc
display "PIN h8.wide.N " _N
capture noisily quietly summarize investy1936
capture noisily display "PIN h8.wide.sum " %21.15g r(sum)
capture noisily quietly reshape long invest, i(firm) j(yr) string
display "PIN h8.long.rc " _rc
display "PIN h8.long.N " _N
capture noisily quietly count if yr == "y1937"
capture noisily display "PIN h8.long.y1937 " r(N)

* ======================= I. vector autoregressions =====================
use grunfeld, clear
keep if firm == 1
tsset year
* I1. three variables, two lags
capture noisily quietly var invest value capital, lags(1/2)
display "PIN i1.rc " _rc
foreach s in N ll aic hqic sbic fpe detsig detsig_ml neqs mlag tmin tmax {
    capture noisily display "PIN i1.`s' " %21.15g e(`s')
}
foreach s in rmse_1 r2_1 ll_1 chi2_1 k_1 obs_1 rmse_2 r2_2 chi2_3 {
    capture noisily display "PIN i1.`s' " %21.15g e(`s')
}
capture noisily display "PIN i1.b.inv.L1inv " %21.15g _b[invest:L.invest]
capture noisily display "PIN i1.se.inv.L1inv " %21.15g _se[invest:L.invest]
capture noisily display "PIN i1.b.inv.L2val " %21.15g _b[invest:L2.value]
capture noisily display "PIN i1.se.inv.L2val " %21.15g _se[invest:L2.value]
capture noisily display "PIN i1.b.val.cons " %21.15g _b[value:_cons]
capture noisily display "PIN i1.se.val.cons " %21.15g _se[value:_cons]
capture noisily display "PIN i1.b.cap.L2cap " %21.15g _b[capital:L2.capital]
capture noisily display "PIN i1.se.cap.L2cap " %21.15g _se[capital:L2.capital]
* I2. the default lags, one lag, and a lag list with a hole
capture noisily quietly var invest value
capture noisily display "PIN i2.default.N " %21.15g e(N)
capture noisily display "PIN i2.default.ll " %21.15g e(ll)
capture noisily display "PIN i2.default.mlag " %21.15g e(mlag)
capture noisily quietly var invest value, lags(1)
capture noisily display "PIN i2.one.N " %21.15g e(N)
capture noisily display "PIN i2.one.ll " %21.15g e(ll)
capture noisily display "PIN i2.one.aic " %21.15g e(aic)
capture noisily display "PIN i2.one.b " %21.15g _b[invest:L.value]
capture noisily display "PIN i2.one.se " %21.15g _se[invest:L.value]
capture noisily quietly var invest value, lags(1 3)
display "PIN i2.gap.rc " _rc
capture noisily display "PIN i2.gap.N " %21.15g e(N)
capture noisily display "PIN i2.gap.ll " %21.15g e(ll)
capture noisily display "PIN i2.gap.mlag " %21.15g e(mlag)
capture noisily display "PIN i2.gap.b.L3 " %21.15g _b[invest:L3.invest]
capture noisily display "PIN i2.gap.b.L1 " %21.15g _b[invest:L.value]
* I3. small-sample variants
capture noisily quietly var invest value, lags(1/2) dfk
display "PIN i3.dfk.rc " _rc
capture noisily display "PIN i3.dfk.ll " %21.15g e(ll)
capture noisily display "PIN i3.dfk.detsig " %21.15g e(detsig)
capture noisily display "PIN i3.dfk.detsig_ml " %21.15g e(detsig_ml)
capture noisily display "PIN i3.dfk.se " %21.15g _se[invest:L.invest]
capture noisily quietly var invest value, lags(1/2) small
display "PIN i3.small.rc " _rc
capture noisily display "PIN i3.small.b " %21.15g _b[invest:L.invest]
capture noisily display "PIN i3.small.se " %21.15g _se[invest:L.invest]
capture noisily display "PIN i3.small.df_r " %21.15g e(df_r)
* I4. differences
capture noisily quietly var D.invest D.value, lags(1)
display "PIN i4.diff.rc " _rc
capture noisily display "PIN i4.diff.N " %21.15g e(N)
capture noisily display "PIN i4.diff.ll " %21.15g e(ll)
capture noisily display "PIN i4.diff.sbic " %21.15g e(sbic)

* ======================= J. c() values ===============================
* J1. the ones tea has (v1.6.75).  Date, time and folder change from run
* to run, so the pins are about their shape; the date itself is on the
* CURRENTDATE line at the top, which pins.py compares between two logs
* written on the same day.
capture noisily display "PIN j1.date.len " strlen("`c(current_date)'")
capture noisily display "PIN j1.date.blanks " (substr("`c(current_date)'",3,1)==" ") (substr("`c(current_date)'",7,1)==" ")
capture noisily display "PIN j1.date.expr " (c(current_date) == "`c(current_date)'")
capture noisily display "PIN j1.time.len " strlen("`c(current_time)'")
capture noisily display "PIN j1.time.colons " (substr(c(current_time),3,1)==":") (substr(c(current_time),6,1)==":")
capture noisily display "PIN j1.pwd " (substr("`c(pwd)'",1,1)=="/") ("`c(pwd)'" == c(pwd))
capture noisily display "PIN j1.os " (c(os)=="Unix" | c(os)=="MacOSX" | c(os)=="Windows") ("`c(os)'" == c(os))
capture noisily display "PIN j1.dirsep " ("`c(dirsep)'" == "/") (c(dirsep) == "/")
capture noisily display "PIN j1.N_k " c(N) + c(k) - `c(N)' - `c(k)'
capture noisily display "PIN j1.pi " %21.15g c(pi)

* ======================= K. reading text files and workbooks ==========
* K1. import delimited: which columns are text, and what is left in them.
* A column with one cell that is not a number is text, and the other
* cells should then be as they stand in the file: 001 stays 001.  (tea
* wrote them back from the numbers until v1.6.75: 001 became 1.)  The
* other columns ask what counts as a number: a quoted 7, a blank beside
* the digits, a lone period, NA, inf, nan, 1e3.  (Run 10: a quoted number
* and a number with blanks are numbers; a lone period is a missing value
* in a numeric column; NA, inf and nan make the column text.)
capture file close fh
file open fh using k1.csv, write replace
file write fh "id,code,zip,big,x,sci,q,sp,dot,na,mix,late,infc,nanc" _n
file write fh `"1,001,02138,123456789012,1.50,1e3,"7", 4,.,NA,5,,1,1"' _n
file write fh `"2,002,10001,123456789013,2,2.5e-1,"8",5 ,2,3,x,,2,2"' _n
file write fh `"3,A01,N/A,123456789014,-3,3E2,"9",6,3,4,7,,inf,nan"' _n
file write fh `"4,004,00501,x9,y,4,"10",7,4,5,8,9,4,4"' _n
file close fh
capture noisily import delimited k1.csv, clear
display "PIN k1.rc " _rc
capture noisily display "PIN k1.N " _N
capture noisily display "PIN k1.k " c(k)
foreach v in id code zip big x sci q sp dot na mix late infc nanc {
    capture confirm string variable `v'
    display "PIN k1.str.`v' " (_rc == 0)
}
capture noisily display "PIN k1.len.code " strlen(code[1]) strlen(code[4])
capture noisily display "PIN k1.len.zip " strlen(zip[1]) strlen(zip[4])
capture noisily display "PIN k1.len.big " strlen(big[1])
capture noisily display "PIN k1.len.x " strlen(x[1]) strlen(x[2])
capture noisily display "PIN k1.len.mix " strlen(mix[1])
capture noisily display "PIN k1.sci " %21.15g sci[1] + sci[2] + sci[3] + sci[4]
capture noisily display "PIN k1.q " %21.15g q[1] + q[4]
capture noisily display "PIN k1.sp " %21.15g sp[1] + sp[2]
capture noisily display "PIN k1.dot " %21.15g dot[2] + dot[4]
capture noisily display "PIN k1.dot1 " (dot[1] >= .)
capture noisily display "PIN k1.late " %21.15g late[4]
capture noisily display "PIN k1.late1 " (late[1] >= .)
capture noisily display "PIN k1.infc.cat " infc[1] + infc[4]
capture noisily display "PIN k1.nanc.cat " nanc[1] + nanc[4]
* K2. rows with more and with fewer fields than the header
capture file close fh
file open fh using k2.csv, write replace
file write fh "a,b" _n
file write fh "1,2,3,extra" _n
file write fh "4,5," _n
file write fh "6" _n
file close fh
capture noisily import delimited k2.csv, clear
display "PIN k2.rc " _rc
capture noisily display "PIN k2.N " _N
capture noisily display "PIN k2.k " c(k)
capture confirm variable v3
display "PIN k2.v3 " (_rc == 0)
capture confirm string variable v4
display "PIN k2.v4.str " (_rc == 0)
capture noisily display "PIN k2.b3 " (b[3] >= .)
* K3. a workbook: a text column that looks numeric stays text
clear
set obs 3
gen str3 code = "00" + string(_n)
gen n = _n
gen str1 mixed = cond(_n == 3, "x", string(_n))
capture noisily export excel k3.xlsx, replace firstrow(variables)
display "PIN k3.export.rc " _rc
capture noisily import excel k3.xlsx, clear firstrow
display "PIN k3.import.rc " _rc
foreach v in code n mixed {
    capture confirm string variable `v'
    display "PIN k3.str.`v' " (_rc == 0)
}
capture noisily display "PIN k3.len.code " strlen(code[1])
capture noisily display "PIN k3.n " %21.15g n[1] + n[3]
capture noisily import excel k3.xlsx, clear
capture noisily display "PIN k3.nohdr.N " _N
capture confirm string variable A
display "PIN k3.nohdr.A.str " (_rc == 0)
capture confirm string variable B
display "PIN k3.nohdr.B.str " (_rc == 0)
* K4. a format of the wrong kind in display.  Run 11: Stata sets the
* format aside and prints the value.  tea stops with code 120, on
* purpose (COMPATIBILITY.md, "Stricter than Stata"): these four pins
* differ and are meant to.
capture display %9.2f "abc"
display "PIN k4.numfmt.string.rc " _rc
capture display %9s 5
display "PIN k4.strfmt.number.rc " _rc
capture noisily display "PIN k4.numfmt.string [" %9.2f "abc" "]"
capture noisily display "PIN k4.strfmt.number [" %9s 5 "]"

* ======================= L. conditions, types, long text ==============
* L1. a missing value as a condition.  True is "not 0", and missing is
* not 0.  (tea counted missing as false until v1.6.76.)
clear
set obs 4
gen f = _n - 2
replace f = . in 4
capture noisily count if f
capture noisily display "PIN l1.count.if " r(N)
capture noisily count if !f
capture noisily display "PIN l1.count.ifnot " r(N)
capture noisily count if f > 0
capture noisily display "PIN l1.count.gt " r(N)
capture noisily gen g3 = cond(f, 1, 0)
capture noisily display "PIN l1.cond3 " g3[1] g3[2] g3[3] g3[4]
capture noisily gen g4 = cond(f, 1, 0, 9)
capture noisily display "PIN l1.cond4 " g4[1] g4[2] g4[3] g4[4]
capture noisily gen ga = f & 1
capture noisily display "PIN l1.and " ga[1] ga[2] ga[3] ga[4]
capture noisily gen go = f | 0
capture noisily display "PIN l1.or " go[1] go[2] go[3] go[4]
capture noisily gen gn = !f
capture noisily display "PIN l1.not " gn[1] gn[2] gn[3] gn[4]
local t 0
if f[4] {
    local t 1
}
display "PIN l1.blockif `t'"
capture noisily keep if f
capture noisily display "PIN l1.keep.N " _N
* L2. a string where a number is needed, and the other way round: the
* return code of each (109 is "type mismatch"), then two that are fine
clear
set obs 2
gen s = "ab"
gen x = _n
capture drop z
capture gen z = s * 2
display "PIN l2.dup " _rc
capture drop z
capture gen z = s - 1
display "PIN l2.minus " _rc
capture drop z
capture gen z = s + x
display "PIN l2.plus " _rc
capture drop z
capture gen z = s / 2
display "PIN l2.div " _rc
capture drop z
capture gen z = -s
display "PIN l2.neg " _rc
capture drop z
capture gen z = !s
display "PIN l2.not " _rc
capture drop z
capture gen z = s & 1
display "PIN l2.and " _rc
capture drop z
capture gen z = s > 0
display "PIN l2.gt " _rc
capture drop z
capture gen z = x == "a"
display "PIN l2.eq " _rc
capture drop z
capture count if s > 0
display "PIN l2.keepgt " _rc
capture drop z
capture count if x == "a"
display "PIN l2.keepeq " _rc
capture drop z
capture count if s
display "PIN l2.ifstr " _rc
capture drop z
capture gen z = strlen(x)
display "PIN l2.strlen " _rc
capture drop z
capture gen z = sqrt(s)
display "PIN l2.sqrt " _rc
capture drop z
capture gen z = upper(x)
display "PIN l2.upper " _rc
capture drop z
capture gen z = substr(x, 1, 1)
display "PIN l2.substr " _rc
capture drop z
capture gen z = real(x)
display "PIN l2.real " _rc
capture drop z
capture gen z = string(s)
display "PIN l2.string " _rc
capture drop z
capture gen z = cond(s, 1, 2)
display "PIN l2.cond1 " _rc
capture drop z
capture gen z = cond(x, "a", 2)
display "PIN l2.cond23 " _rc
capture drop z
capture gen z = max(s, 1)
display "PIN l2.max " _rc
capture drop z
capture gen z = inlist(s, 1, 2)
display "PIN l2.inlist " _rc
capture drop z
capture gen z = inrange(x, "a", "b")
display "PIN l2.inrange " _rc
capture drop z
capture gen z = missing(s)
display "PIN l2.missing " _rc
capture drop z
capture replace x = "a"
display "PIN l2.replnum " _rc
capture drop z
capture replace s = 1
display "PIN l2.replstr " _rc
capture drop z
capture gen str3 z = 1
display "PIN l2.genstr " _rc
capture drop z
capture gen byte z = "a"
display "PIN l2.genbyte " _rc
capture drop z
capture gen z = x[s]
display "PIN l2.subscript " _rc
capture drop z
capture gen z = abs(s)
display "PIN l2.abs " _rc
capture drop z
capture gen z = strpos(s, 1)
display "PIN l2.strpos " _rc
capture drop z
capture gen z = mdy(s, 1, 2000)
display "PIN l2.mdy " _rc
capture drop z
capture gen z = strlen(s) + x
display "PIN l2.ok.strnum " _rc
capture drop z
capture gen z = s > "a"
display "PIN l2.ok.cmpstr " _rc
capture drop z
capture noisily gen z = s * 3
capture noisily display "PIN l2.dup.len " strlen(z[1])
capture noisily display "PIN l2.dup.expr " strlen("ab" * 3) strlen(2 * "xyz") strlen("q" * 0)
capture noisily display "PIN l2.x.unchanged " x[1] + x[2]
* L3. long text: a macro of 900 words, the same as a string literal
local h "c1"
forvalues j = 2/900 {
    local h "`h' c`j'"
}
local n : word count `h'
display "PIN l3.words `n'"
capture noisily display "PIN l3.len " strlen("`h'")
capture noisily display "PIN l3.pos " strpos("`h'", "c900")
global gh "`h'"
capture noisily display "PIN l3.global " strlen("$gh")

* ---------------------------------------------------------------------------
* M. What the fertility replication turned up (v1.6.79)
* ---------------------------------------------------------------------------
* M1. ipolate: within groups, with epolate, rows with the same x
clear
set obs 14
gen g = 1 + (_n>7)
gen x = _n - 7*(g-1)
replace x = 5 if x==7
gen y = .
replace y = 10 if x==2 & g==1
replace y = 40 if x==5 & g==1 & _n==5
replace y = 50 if x==5 & g==1 & _n==7
replace y = 7  if x==3 & g==2
replace y = 9.5 if x==6 & g==2
sort g x
by g: ipolate y x, gen(yi)
by g: ipolate y x, gen(ye) epolate
ipolate y x, generate(yall)
forvalues i = 1/14 {
    display "PIN m1.yi.`i' " %21.15g yi[`i']
    display "PIN m1.ye.`i' " %21.15g ye[`i']
    display "PIN m1.yall.`i' " %21.15g yall[`i']
}
capture ipolate y x, gen(yi)
display "PIN m1.exists.rc " _rc
* M2. duplicates tag; isid and duplicates on strings longer than 160
clear
set obs 6
gen id = 1 + (_n>2) + (_n>3)
duplicates tag id, generate(tg)
display "PIN m2.tag " tg[1] tg[2] tg[3] tg[4] tg[5] tg[6]
gen str s = "a"
replace s = 200*"x" + "1" in 1
replace s = 200*"x" + "2" in 2
replace s = 200*"x" + "3" in 3
replace s = "b" in 4
replace s = "c" in 5
capture isid s
display "PIN m2.isid.long.rc " _rc
capture duplicates drop s
display "PIN m2.dupdrop.noforce.rc " _rc
quietly duplicates drop s, force
display "PIN m2.dupdrop.long.N " _N
* M3. label define: a set that exists needs replace, modify or add
capture label drop yn
label define yn 0 "no" 1 "yes"
capture label define yn 2 "maybe"
display "PIN m3.exists.rc " _rc
label define yn 2 "maybe", add
label define yn 1 "YES", modify
display "PIN m3.modify `: label yn 1' `: label yn 2' `: label yn 7'"
label define yn 5 "five", replace
display "PIN m3.replace `: label yn 5' `: label yn 1'"
* M4. extended macro functions inside a line
use grunfeld, clear
label var invest "Gross investment"
gen byte big = invest > 100
label define bg 0 "small" 1 "large"
label values big bg
display "PIN m4.varlabel `: var label invest'"
display "PIN m4.variable.label `: variable label invest'"
display "PIN m4.value.label `: value label big'"
display "PIN m4.label.var `: label (big) 1'"
sort big firm year
display "PIN m4.sortedby `: sortedby'"
local lst a b "c d" e
display "PIN m4.word.count `: word count `lst''"
display "PIN m4.word.of `: word 3 of `lst''"
display "PIN m4.length `: length local lst'"
display "PIN m4.display [`: display %6.2f 3.14159']"
global m4g : word 2 of `lst'
display "PIN m4.global $m4g"
* M5. stored results written as macros
quietly summarize invest
display "PIN m5.rN `r(N)'"
display "PIN m5.unset [`r(nosuch)']"
quietly regress invest value
display "PIN m5.ecmd `e(cmd)' `e(depvar)' `e(N)' `e(df_r)'"
* M6. xtset lasts: through a sort, a dropped variable, a rename
use grunfeld, clear
quietly xtset firm year
display "PIN m6.r.panelvar `r(panelvar)' `r(timevar)'"
quietly xtreg invest value capital, fe
display "PIN m6.ref " %21.15g _b[value]
sort invest
capture quietly xtreg invest value capital, fe
display "PIN m6.sorted.rc " _rc
capture noisily display "PIN m6.sorted.b " %21.15g _b[value]
capture noisily display "PIN m6.sorted.Ng " e(N_g)
gen z = 1
drop z
capture quietly xtreg invest value capital, fe
display "PIN m6.dropvar.rc " _rc
rename firm id
capture quietly xtreg invest value capital, fe
display "PIN m6.rename.rc " _rc
capture noisily display "PIN m6.rename.b " %21.15g _b[value]
rename id firm
* xtreg with none of fe, re, be
capture quietly xtreg invest value capital
display "PIN m6.default.rc " _rc
capture noisily display "PIN m6.default.b " %21.15g _b[value]
capture noisily display "PIN m6.default.cons " %21.15g _b[_cons]
* M7. e(sample) follows the rows
use grunfeld, clear
quietly regress invest value capital if year > 1940
sort invest
quietly count if e(sample) & year <= 1940
display "PIN m7.sort " r(N)
quietly drop if firm == 1
quietly count if e(sample)
display "PIN m7.drop " r(N)
quietly count if e(sample) & year <= 1940
display "PIN m7.drop.out " r(N)
* M8. xtsum on a panel with holes; pwcorr with if
use grunfeld, clear
quietly xtset firm year
quietly drop if firm == 3 & year > 1940
quietly drop if firm == 7 & year < 1950
quietly xtsum invest
display "PIN m8.xtsum.N " r(N) " " r(n)
display "PIN m8.xtsum.Tbar " %21.15g r(Tbar)
display "PIN m8.xtsum.mean " %21.15g r(mean)
display "PIN m8.xtsum.sd " %21.15g r(sd)
display "PIN m8.xtsum.sd_b " %21.15g r(sd_b)
display "PIN m8.xtsum.sd_w " %21.15g r(sd_w)
display "PIN m8.xtsum.min_b " %21.15g r(min_b)
display "PIN m8.xtsum.max_b " %21.15g r(max_b)
display "PIN m8.xtsum.min_w " %21.15g r(min_w)
display "PIN m8.xtsum.max_w " %21.15g r(max_w)
quietly pwcorr invest value if year > 1940
display "PIN m8.pwcorr.two.rho " %21.15g r(rho)
display "PIN m8.pwcorr.two.N " r(N)
quietly pwcorr invest value capital if year > 1940, sig
display "PIN m8.pwcorr.three.rho " %21.15g r(rho)
display "PIN m8.pwcorr.three.N " r(N)
* M9. a continued line inside a block; rename with an abbreviated name
foreach v in invest value {
    quietly summarize `v' ///
        if year > 1940
    display "PIN m9.block.`v' " r(N)
}
capture rename inv investment
display "PIN m9.rename.abbrev.rc " _rc
capture rename investment invest
* M10. the xtset a .dta file carries.  Stata saves a file here; tea, run
* afterwards in the same folder, reads it.  (tea prints the pin only when
* the file is there, so the first run in an empty folder shows it as a pin
* of the reference alone: run the two programs once more.)
local istea = "`c(tea_version)'" != ""
use grunfeld, clear
quietly xtset firm year
if !`istea' {
    quietly save m10_from_stata, replace
    display "PIN m10.xtset.read firm year"
}
if `istea' {
    capture confirm file m10_from_stata.dta
    if !_rc {
        use m10_from_stata, clear
        capture quietly xtset
        display "PIN m10.xtset.read `r(panelvar)' `r(timevar)'"
    }
}


* ---------------------------------------------------------------------------
* N. After run 11 and the paper's table (v1.6.80)
* ---------------------------------------------------------------------------
* N1. comments and the continuation mark.  A star comment with the mark
* on it takes the next line; so the local below stays 0.
local n1s 0
* a comment that runs on ///
local n1s 1
display "PIN n1.star.cont `n1s'"
local n1m 0
* the mark in the middle /// of a comment
local n1m 1
display "PIN n1.star.mid `n1m'"
* does a double-slash comment run on the same way?
local n1d 0
// a comment that runs on ///
local n1d 1
display "PIN n1.slash.cont `n1d'"
* a continued line that begins with a star is a product
use grunfeld, clear
capture gen n1y = 2 ///
    * 3
display "PIN n1.star.product.rc " _rc
capture noisily display "PIN n1.star.product " n1y[1]
* N2. a regressor that does not vary within panels
quietly xtset firm year
gen byte big = firm <= 3
quietly xtreg invest value capital, fe
display "PIN n2.fe.plain.se " %21.15g _se[value]
display "PIN n2.fe.plain.sigma_e " %21.15g e(sigma_e)
display "PIN n2.fe.plain.df_r " e(df_r)
display "PIN n2.fe.plain.F " %21.15g e(F)
quietly xtreg invest value capital big, fe
display "PIN n2.fe.big.se " %21.15g _se[value]
display "PIN n2.fe.big.sigma_e " %21.15g e(sigma_e)
display "PIN n2.fe.big.df_r " e(df_r)
display "PIN n2.fe.big.F " %21.15g e(F)
display "PIN n2.fe.big.df_m " e(df_m)
quietly xtreg invest value capital big, fe vce(cluster firm)
display "PIN n2.fe.big.cl.se " %21.15g _se[value]
* random effects on a panel with holes, the same regressor in it
quietly drop if firm == 3 & year > 1940
quietly drop if firm == 7 & year < 1950
quietly drop if firm == 9 & year != 1944
quietly xtreg invest value capital big, re
display "PIN n2.re.b.value " %21.15g _b[value]
display "PIN n2.re.b.capital " %21.15g _b[capital]
display "PIN n2.re.b.big " %21.15g _b[big]
display "PIN n2.re.b.cons " %21.15g _b[_cons]
display "PIN n2.re.se.value " %21.15g _se[value]
display "PIN n2.re.se.big " %21.15g _se[big]
display "PIN n2.re.sigma_u " %21.15g e(sigma_u)
display "PIN n2.re.sigma_e " %21.15g e(sigma_e)
display "PIN n2.re.rho " %21.15g e(rho)
display "PIN n2.re.N " e(N) " " e(N_g)
quietly xtreg invest value capital, re
display "PIN n2.re.plain.b.value " %21.15g _b[value]
display "PIN n2.re.plain.sigma_u " %21.15g e(sigma_u)
display "PIN n2.re.plain.sigma_e " %21.15g e(sigma_e)
* N3. numbers below one under a g format
display "PIN n3.g.half [" %9.0g .5 "]"
display "PIN n3.g.neg [" %9.0g -.5 "]"
display "PIN n3.g.wide [" %21.15g .931021530849239 "]"
display "PIN n3.f.half [" %9.2f .5 "]"
display "PIN n3.e.half [" %10.3e .5 "]"


* ---------------------------------------------------------------------------
* O. Stored results and macros at full precision; row order (v1.6.81)
* ---------------------------------------------------------------------------
* O1. a number written into a macro
local o1a = 1/3
local o1b = 2/3
local o1c = 0.5
local o1d = -0.25
local o1e = 1234567.891
local o1f = 0.1 + 0.2
local o1g = 1e-5 / 3
local o1h = 123456789012
display "PIN o1.third [`o1a']"
display "PIN o1.twothirds [`o1b']"
display "PIN o1.half [`o1c']"
display "PIN o1.negquarter [`o1d']"
display "PIN o1.million [`o1e']"
display "PIN o1.sum [`o1f']"
display "PIN o1.small [`o1g']"
display "PIN o1.bigint [`o1h']"
display "PIN o1.inline [`=2/3']"
use grunfeld, clear
quietly summarize invest
display "PIN o1.r.sd [`r(sd)']"
display "PIN o1.r.min [`r(min)']"
display "PIN o1.r.sd.num " %21.15g r(sd)
quietly regress invest value capital
* (the sixteenth digit of e(rmse) is the last bit of a sum and differs
* between the two programs: compared as a number, not as text)
display "PIN o1.e.rmse.num " %21.15g `e(rmse)'
display "PIN o1.b.value " %21.15g _b[value]
display "PIN o1.se.value " %21.15g _se[value]
* O2. display with no format.  Run 12 gave Stata's rule (%10.0g: nine
* characters, eight digits, d.ddde+XX outside 1e-4 to 1e8), which tea
* follows from v1.6.82.
display "PIN o2.third [" 1/3 "]"
display "PIN o2.twothirds [" 2/3 "]"
display "PIN o2.neghalf [" -0.5 "]"
display "PIN o2.thousandth [" 1/3000 "]"
display "PIN o2.small [" 1e-5/3 "]"
display "PIN o2.tiny [" 1e-12/3 "]"
display "PIN o2.hundreds [" 1000/3 "]"
display "PIN o2.million [" 1234567.891 "]"
display "PIN o2.hundredmillion [" 123456789.5 "]"
display "PIN o2.tenbillion [" 1e10/3 "]"
display "PIN o2.huge [" 1e15/3 "]"
display "PIN o2.int8 [" 12345678 "]"
display "PIN o2.int12 [" 123456789012 "]"
* O3. a panel command when the rows are not in panel order
use grunfeld, clear
quietly xtset firm year
sort invest
gen long o3pos = _n
quietly xtreg invest value capital if year > 1940, fe
display "PIN o3.b " %21.15g _b[value]
quietly count if o3pos != _n
display "PIN o3.moved " r(N)
display "PIN o3.sortedby [`: sortedby']"
quietly count if e(sample) & year <= 1940
display "PIN o3.esample.out " r(N)
predict double o3u if e(sample), u
quietly count if o3pos != _n
display "PIN o3.predict.moved " r(N)
sort firm year
display "PIN o3.u.first " %21.15g o3u[7]
display "PIN o3.u.last " %21.15g o3u[200]
* `in' and _n with the rows out of panel order.  (invest has ten tied
* values and Stata orders ties at random, so the sort names firm and year
* too and the positions are taken again: in run 13 the ten rows showed
* up as "moved" by a command that had not moved them.)
sort invest firm year
quietly replace o3pos = _n
capture quietly xtreg invest value in 1/50, fe
display "PIN o3.in.rc " _rc
quietly xtreg invest value capital in 1/120, fe
display "PIN o3.in.b " %21.15g _b[value]
display "PIN o3.in.N " e(N) " " e(N_g)
quietly xtreg invest value capital if _n <= 120, fe
display "PIN o3.n.b " %21.15g _b[value]
quietly count if o3pos != _n
display "PIN o3.in.moved " r(N)
* O5. the general format at its edges.  Run 13: 12 of tea's 18 guesses
* were right; a whole number has no rule of its own, and plain notation
* goes down to 1e-5.  The last four are new.
display "PIN o5.int16 [" %18.0g 1234567890123456 "]"
display "PIN o5.exp6.macro [" %18.0g 1/300000 "]"
display "PIN o5.negint9 [" -123456789 "]"
display "PIN o5.int8.neg [" -12345678 "]"
display "PIN o5.int9 [" 123456789 "]"
display "PIN o5.int10 [" 2^30 "]"
display "PIN o5.e8 [" 1e8 "]"
display "PIN o5.e10 [" 1e10 "]"
display "PIN o5.exp5 [" 1/30000 "]"
display "PIN o5.negthird [" -1/3 "]"
display "PIN o5.roundup [" 99999999.99 "]"
display "PIN o5.roundup1 [" 9.99999999 "]"
display "PIN o5.exp100 [" 1e-100/3 "]"
display "PIN o5.neg.e [" -1e-5/3 "]"
display "PIN o5.g9 [" %9.0g 1/3 "]"
display "PIN o5.g12 [" %12.0g 1/3 "]"
display "PIN o5.g12.big [" %12.0g 123456789.5 "]"
display "PIN o5.g8 [" %8.0g 12345.678 "]"
local o5a = 1/30000
local o5b = 1e17/3
local o5c = 12345678901234567
local o5d = -1e-100/3
display "PIN o5.macro.exp5 [`o5a']"
display "PIN o5.macro.e17 [`o5b']"
display "PIN o5.macro.int17 [`o5c']"
display "PIN o5.macro.exp100 [`o5d']"
* O4. egen with a storage type before the name
capture egen double o4m = mean(invest)
display "PIN o4.egen.double.rc " _rc

* O6. stored results at sixteen digits, the way return list shows them
* from v1.6.84.  In brackets, so the comparison is of the text.  Run 15:
* Stata's sum, mean and variance are the exactly rounded ones
* (29191.65 where tea had 29191.64999999998); tea's are too from
* v1.6.88.  R-squared and the root MSE were pinned here as well and
* differed in the sixteenth digit; that digit is the linear algebra
* library's, and the two pins are gone (b1 compares them to 1e-7).
use grunfeld, clear
quietly summarize invest
display "PIN o6.sum [" %18.0g r(sum) "]"
display "PIN o6.mean [" %18.0g r(mean) "]"
display "PIN o6.var [" %18.0g r(Var) "]"
display "PIN o6.sd [" %18.0g r(sd) "]"
local o6m = r(mean)
display "PIN o6.macro.mean [`o6m']"
quietly summarize value
display "PIN o6.value.sum [" %18.0g r(sum) "]"
display "PIN o6.value.mean [" %18.0g r(mean) "]"
* one observation, and none (tea stored `nan' and display stopped on it)
quietly summarize invest in 1/1
display "PIN o6.one " r(N) " " r(sd) " " r(Var)
quietly summarize invest if invest < 0
display "PIN o6.none " r(N) " " r(mean) " " r(sum)

* Q. Commands compared for the first time (v1.6.87): xtabond, xtivreg,
* tsfilter, ucm, sspace, dfactor, and encode, decode, destring,
* tostring, gsort.  Each estimation is under capture and its return
* code is a pin, so a command the other program does not take in this
* form shows as a difference in rc and the do-file goes on.  A
* coefficient is read into a scalar under capture, by each name it may
* have, so that neither program stops on a name it does not use.  (The
* scalar is called zzpin because a scalar gives way to a variable its
* name abbreviates: `q' was read as the variable q2lv.)

* Q0. a coefficient the model does not have is an error
use grunfeld, clear
quietly regress invest value
capture display _b[capital]
display "PIN q0.b.unknown.rc " _rc
capture display _se[capital]
display "PIN q0.se.unknown.rc " _rc

* Q1. xtabond.  noconstant: tea has no constant in this model.  The
* data are a panel of 100 by 8 made from residues of squares, the same
* in both programs: Grunfeld's ten firms give 173 instruments, and the
* last digits then depend on the linear algebra.
clear
set obs 800
generate id = ceil(_n/8)
generate t = _n - 8*(id - 1)
quietly xtset id t
generate double a = mod(id*id*7919 + id*104729, 1009)/1009 - .5
generate double x = mod(_n*_n*7907 + _n*104723, 997)/997 - .5
generate double e = mod(_n*_n*7901 + _n*104717, 991)/991 - .5
generate double y = a + x + e
forvalues s = 2/8 {
    quietly replace y = .5*L.y + x + a + e if t == `s'
}
quietly summarize y
display "PIN q1.data.y " %21.15g r(sum) " " %21.15g r(sd)
capture noisily quietly xtabond y x, lags(1) noconstant
display "PIN q1.p1.rc " _rc
scalar zzpin = .
capture scalar zzpin = _b[L.y]
display "PIN q1.p1.b.Ly " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[L.y]
display "PIN q1.p1.se.Ly " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[x]
display "PIN q1.p1.b.x " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[x]
display "PIN q1.p1.se.x " %21.15g zzpin
display "PIN q1.p1.N " e(N) " " e(N_g)
display "PIN q1.p1.sargan " %21.15g e(sargan)
capture noisily quietly xtabond y x, lags(1) noconstant twostep
display "PIN q1.ab2.rc " _rc
scalar zzpin = .
capture scalar zzpin = _b[L.y]
display "PIN q1.ab2.b.Ly " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[L.y]
display "PIN q1.ab2.se.Ly " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[x]
display "PIN q1.ab2.b.x " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[x]
display "PIN q1.ab2.se.x " %21.15g zzpin
display "PIN q1.ab2.sargan " %21.15g e(sargan)
* The default.  Run 15: Stata reports a constant here and the other
* coefficients are those of noconstant.  tea, whose model has no
* constant, refuses the command without the option (198, on purpose).
capture noisily quietly xtabond y x, lags(1)
display "PIN q1.abc.rc " _rc

* Q2. xtivreg, fe, with a lag made by hand as the instrument
use grunfeld, clear
quietly xtset firm year
generate double q2lv = L.value
capture noisily quietly xtivreg invest capital (value = q2lv), fe
display "PIN q2.iv.rc " _rc
scalar zzpin = .
capture scalar zzpin = _b[value]
display "PIN q2.iv.b.value " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[value]
display "PIN q2.iv.se.value " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[capital]
display "PIN q2.iv.b.capital " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[capital]
display "PIN q2.iv.se.capital " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[_cons]
display "PIN q2.iv.b.cons " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[_cons]
display "PIN q2.iv.se.cons " %21.15g zzpin
display "PIN q2.iv.N " e(N) " " e(N_g)

* Q3. tsfilter
use airline, clear
generate t = _n
capture noisily quietly tsset t
generate lp = ln(passengers)
capture noisily quietly tsfilter hp q3c = lp, smooth(1600) trend(q3t)
display "PIN q3.hp.rc " _rc
capture noisily display "PIN q3.hp.c50 " %21.15g q3c[50]
capture noisily display "PIN q3.hp.t50 " %21.15g q3t[50]
capture quietly summarize q3c
display "PIN q3.hp.sd " %21.15g r(sd)
capture noisily quietly tsfilter bk q3b = lp, minperiod(6) maxperiod(32) smaorder(12)
display "PIN q3.bk.rc " _rc
capture quietly summarize q3b
display "PIN q3.bk.N " r(N)
display "PIN q3.bk.sd " %21.15g r(sd)
capture noisily display "PIN q3.bk.c50 " %21.15g q3b[50]

* Q4. ucm: the log likelihood and the variances
use nile, clear
capture noisily quietly tsset year
capture noisily quietly ucm flow, model(llevel)
display "PIN q4.nile.rc " _rc
display "PIN q4.nile.ll " %21.15g e(ll)
display "PIN q4.nile.N " e(N)
scalar zzpin = .
capture scalar zzpin = _b[var_level]
capture scalar zzpin = _b[var(level):_cons]
capture scalar zzpin = _b[/var(level)]
display "PIN q4.nile.var.level " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[var_e]
capture scalar zzpin = _b[var(flow):_cons]
capture scalar zzpin = _b[/var(flow)]
display "PIN q4.nile.var.obs " %21.15g zzpin
use airline, clear
generate t = _n
capture noisily quietly tsset t
generate lp = ln(passengers)
capture noisily quietly ucm lp, model(rwalk)
display "PIN q4.rwalk.rc " _rc
display "PIN q4.rwalk.ll " %21.15g e(ll)
capture noisily quietly ucm lp, model(lltrend)
display "PIN q4.lltrend.rc " _rc
display "PIN q4.lltrend.ll " %21.15g e(ll)
* Run 15: 112.141247 in tea, 111.220233 in Stata.  The model contains
* the random walk with drift (slope variance 0, no noise), so its
* likelihood cannot be below that model's: the next four pins show the
* variances each program stopped at, and the drift model on its own.
scalar zzpin = .
capture scalar zzpin = _b[var_level]
capture scalar zzpin = _b[var(level):_cons]
capture scalar zzpin = _b[/var(level)]
display "PIN q4.lltrend.var.level " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[var_slope]
capture scalar zzpin = _b[var(slope):_cons]
capture scalar zzpin = _b[/var(slope)]
display "PIN q4.lltrend.var.slope " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[var_e]
capture scalar zzpin = _b[var(lp):_cons]
capture scalar zzpin = _b[/var(lp)]
display "PIN q4.lltrend.var.obs " %21.15g zzpin
capture noisily quietly ucm lp, model(rwdrift)
display "PIN q4.rwdrift.rc " _rc
display "PIN q4.rwdrift.ll " %21.15g e(ll)
capture noisily quietly ucm lp, model(rwdrift) seasonal(12)
display "PIN q4.seas.rc " _rc
display "PIN q4.seas.ll " %21.15g e(ll)

* Q5. sspace: an AR(1) with a constant, which arima estimates too
generate dlp = D.lp
capture constraint drop _all
constraint 1 [dlp]u = 1
capture noisily quietly sspace (u L.u, state noconstant) (dlp u, noerror), constraints(1) covstate(diagonal)
display "PIN q5.ss.rc " _rc
display "PIN q5.ss.ll " %21.15g e(ll)
display "PIN q5.ss.N " e(N)
scalar zzpin = .
capture scalar zzpin = _b[u_Lu]
capture scalar zzpin = _b[u:L.u]
display "PIN q5.ss.b.ar " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[dlp__cons]
capture scalar zzpin = _b[dlp:_cons]
display "PIN q5.ss.b.cons " %21.15g zzpin
capture noisily quietly arima dlp, arima(1,0,0)
display "PIN q5.arima.rc " _rc
display "PIN q5.arima.ll " %21.15g e(ll)
capture constraint drop _all

* Q6. dfactor, on numbers both programs make the same way: residues of
* t squared, which are exact in a double
clear
set obs 200
generate t = _n
capture noisily quietly tsset t
generate double e0 = mod(t*t*7919 + t*104729, 1009)/1009 - .5
generate double e1 = mod(t*t*7907 + t*104723, 997)/997 - .5
generate double e2 = mod(t*t*7901 + t*104717, 991)/991 - .5
generate double e3 = mod(t*t*7883 + t*104711, 983)/983 - .5
generate double f = e0
forvalues i = 2/200 {
    quietly replace f = .7*f[`i'-1] + e0 in `i'
}
generate double y1 = f + .6*e1
generate double y2 = .8*f + .8*e2
generate double y3 = .5*f + .5*e3
quietly summarize f
display "PIN q6.data.f " %21.15g r(sum) " " %21.15g r(sd)
quietly summarize y3
display "PIN q6.data.y3 " %21.15g r(sum)
capture noisily quietly dfactor (y1 y2 y3 = , noconstant) (f1 = , ar(1))
display "PIN q6.df.rc " _rc
display "PIN q6.df.ll " %21.15g e(ll)
display "PIN q6.df.N " e(N)

* Q7. encode, decode, destring, tostring, gsort
use grunfeld, clear
generate str8 q7s = "f" + string(firm)
encode q7s, generate(q7e)
quietly summarize q7e
display "PIN q7.encode.sum " r(sum)
display "PIN q7.encode.f10 " q7e[181]
decode q7e, generate(q7d)
quietly count if q7d == q7s
display "PIN q7.decode.same " r(N)
tostring year, generate(q7y)
display "PIN q7.tostring [" q7y[1] "]"
destring q7y, generate(q7n)
quietly count if q7n == year
display "PIN q7.destring.same " r(N)
gsort -invest
display "PIN q7.gsort.top " invest[1] " " firm[1] " " year[1]
gsort firm -year
display "PIN q7.gsort.two " firm[1] " " year[1] " " firm[200] " " year[200]
sort firm year

* R1. while (tea has it from v1.6.88)
local r1i = 0
local r1s = 0
while `r1i' < 5 {
    local ++r1i
    local r1s = `r1s' + `r1i'
}
display "PIN r1.while.count `r1i' `r1s'"
scalar r1k = 10
while r1k > 7 {
    scalar r1k = r1k - 1
}
display "PIN r1.while.scalar " r1k
local r1n = 0
while 0 {
    local ++r1n
}
display "PIN r1.while.never `r1n'"
local r1a = 0
local r1c = 0
while `r1a' < 3 {
    local ++r1a
    local r1b = 0
    while `r1b' < 2 {
        local ++r1b
        local ++r1c
    }
}
display "PIN r1.while.nested `r1c'"

* P1. exit in a do-file ends that do-file, and the one that ran it goes
* on (tea until v1.6.85 ended everything).  The inner do-files are
* written here; no macro is used inside them.
tempname p1h
file open `p1h' using p1_inner.do, write replace text
file write `p1h' "scalar p1a = 1" _n "exit" _n "scalar p1a = 2" _n
file close `p1h'
scalar p1a = 0
do p1_inner.do
display "PIN p1.exit.stopped " p1a
display "PIN p1.exit.returned 1"
* exit inside a loop.  Run 16: in Stata it ends the loop (the pass is
* not finished, no pass follows) and the line after the loop runs; in
* an if block that is in no loop it ends the do-file.  tea does the
* same from v1.6.89; it used to end the do-file in a loop too.
*   a: passes begun   b: passes finished   c: the line after the loop
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "forvalues i = 1/5 {" _n "scalar p1la = p1la + 1" _n "exit" _n
file write `p1h' "scalar p1lb = p1lb + 1" _n "}" _n "scalar p1lc = 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lb = 0
scalar p1lc = 0
do p1_loop.do
display "PIN p1.loop.plain " p1la " " p1lb " " p1lc
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "forvalues i = 1/5 {" _n "scalar p1la = p1la + 1" _n "if p1la == 2 {" _n "exit" _n "}" _n
file write `p1h' "scalar p1lb = p1lb + 1" _n "}" _n "scalar p1lc = 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lb = 0
scalar p1lc = 0
do p1_loop.do
display "PIN p1.loop.inif " p1la " " p1lb " " p1lc
* and in an if block that is in no loop
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "if 1 {" _n "scalar p1la = 1" _n "exit" _n "scalar p1lb = 1" _n "}" _n "scalar p1lc = 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lb = 0
scalar p1lc = 0
do p1_loop.do
display "PIN p1.ifblock " p1la " " p1lb " " p1lc
* Run 17: with one loop inside another, exit ends both and the line
* after the outer one runs (tea 1.6.89 ended the inner one only); a
* while loop, exit with a code in a loop (the loop ends with that return
* code) and a quietly block in no loop (the do-file ends) were as tea
* had them.
*   outer passes, inner passes, the line after
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "forvalues i = 1/3 {" _n "scalar p1la = p1la + 1" _n "forvalues j = 1/3 {" _n
file write `p1h' "scalar p1lb = p1lb + 1" _n "exit" _n "}" _n "}" _n "scalar p1lc = 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lb = 0
scalar p1lc = 0
do p1_loop.do
display "PIN p1.loop.nested " p1la " " p1lb " " p1lc
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "while 1 {" _n "scalar p1la = p1la + 1" _n "if p1la == 3 {" _n "exit" _n "}" _n "}" _n "scalar p1lc = 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lc = 0
do p1_loop.do
display "PIN p1.loop.while " p1la " " p1lc
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "forvalues i = 1/3 {" _n "scalar p1la = p1la + 1" _n "exit 9" _n "}" _n "scalar p1lc = 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lc = 0
capture do p1_loop.do
display "PIN p1.loop.code " _rc " " p1la " " p1lc
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "quietly {" _n "scalar p1la = 1" _n "exit" _n "scalar p1lb = 1" _n "}" _n "scalar p1lc = 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lb = 0
scalar p1lc = 0
do p1_loop.do
display "PIN p1.quietly " p1la " " p1lb " " p1lc
* A loop that runs a do-file whose own loop has the exit: the exit ends
* the inner do-file's loop, and the loop that ran the do-file goes on
* (3 3 3; confirmed in run 18).
file open `p1h' using p1_loop.do, write replace text
file write `p1h' "forvalues j = 1/3 {" _n "scalar p1lb = p1lb + 1" _n "exit" _n "}" _n "scalar p1lc = p1lc + 1" _n
file close `p1h'
scalar p1la = 0
scalar p1lb = 0
scalar p1lc = 0
forvalues p1i = 1/3 {
    scalar p1la = p1la + 1
    do p1_loop.do
}
display "PIN p1.loop.dofile " p1la " " p1lb " " p1lc
* with a return code
file open `p1h' using p1_code.do, write replace text
file write `p1h' "scalar p1c = 1" _n "exit 7" _n "scalar p1c = 2" _n
file close `p1h'
capture do p1_code.do
display "PIN p1.code.rc " _rc
display "PIN p1.code.stopped " p1c
* a do-file that runs a do-file that exits
file open `p1h' using p1_outer.do, write replace text
file write `p1h' "do p1_inner.do" _n "scalar p1d = 5" _n
file close `p1h'
scalar p1d = 0
do p1_outer.do
display "PIN p1.nested.went.on " p1d
capture erase p1_inner.do
capture erase p1_loop.do
capture erase p1_code.do
capture erase p1_outer.do
* a brace inside a string is text (tea until v1.6.85 opened a block)
local p1e "{"
display "PIN p1.brace.len " strlen("`p1e'")
local p1f = strpos("a}b", "}")
display "PIN p1.brace.pos `p1f'"

* T1. matrix: a copy of a stored matrix, and its elements (tea has this
* much of matrix from v1.6.92: no matrix expressions).  And r(gstats),
* which vargranger leaves.
use grunfeld, clear
quietly regress invest value capital
matrix t1b = e(b)
matrix t1V = e(V)
display "PIN t1.b.dim " rowsof(t1b) " " colsof(t1b)
display "PIN t1.b.1 " %21.15g t1b[1,1]
display "PIN t1.b.3 " %21.15g t1b[1,3]
display "PIN t1.V.22 " %21.15g t1V[2,2]
display "PIN t1.V.13 " %21.15g t1V[1,3]
display "PIN t1.V.dim " rowsof(t1V) " " colsof(t1V)
local t1k = colsof(t1b)
local t1s = 0
forvalues j = 1/`t1k' {
    local t1s = `t1s' + t1b[1,`j']
}
display "PIN t1.b.sum " %21.15g `t1s'
scalar t1x = 2*t1b[1,2]
display "PIN t1.b.scalar " %21.15g t1x
matrix t1A = (1, 2 \ 3, 4 \ 5, .)
display "PIN t1.lit " rowsof(t1A) " " colsof(t1A) " " t1A[2,1] " " t1A[3,2]
matrix t1C = t1A
display "PIN t1.copy " t1C[3,1]
* past the last column: an error, or a missing value?
capture display t1b[1,4]
display "PIN t1.range.rc " _rc
keep if firm <= 2
keep firm year invest
quietly reshape wide invest, i(year) j(firm)
quietly tsset year
capture noisily quietly var invest1 invest2, lags(1/2)
display "PIN t1.var.rc " _rc
capture noisily quietly vargranger
display "PIN t1.granger.rc " _rc
matrix t1g = r(gstats)
display "PIN t1.granger.dim " rowsof(t1g) " " colsof(t1g)
display "PIN t1.granger.chi2 " %21.15g t1g[1,1]
display "PIN t1.granger.df " t1g[1,2]
display "PIN t1.granger.p " %21.15g t1g[1,3]
display "PIN t1.granger.eq2 " %21.15g t1g[3,1]
display "PIN t1.granger.all2 " %21.15g t1g[4,1]
matrix drop t1b t1V t1A t1C t1g

* T2. What the VAR follow-ups leave (tea stores these from v1.6.93):
* e(b), e(V), e(Sigma) of var; the vectors of vecrank; e(b) of lpirf;
* the irf file of irf create.  Which of the names Stata has, and how
* its vectors lie, is what the pins find out: every line that could
* fail is under capture, and a vector is read at [1,1] and at its
* second element, wherever that is.
use grunfeld, clear
keep if firm <= 2
keep firm year invest
quietly reshape wide invest, i(year) j(firm)
quietly tsset year
capture noisily quietly var invest1 invest2, lags(1/2)
display "PIN t2.var.rc " _rc
capture matrix drop t2b
capture matrix t2b = e(b)
display "PIN t2.var.b.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(t2b)
scalar zzc = .
capture scalar zzc = colsof(t2b)
display "PIN t2.var.b.dim " zzr " " zzc
* the order within an equation: the lags of a variable stand together
scalar zzpin = .
capture scalar zzpin = (t2b[1,2] == _b[invest1:L2.invest1]) + (t2b[1,3] == _b[invest1:L.invest2]) + (t2b[1,10] == _b[invest2:_cons])
display "PIN t2.var.b.order " zzpin
capture matrix drop t2V
capture matrix t2V = e(V)
display "PIN t2.var.V.rc " _rc
scalar zzpin = .
capture scalar zzpin = abs(sqrt(t2V[2,2]) - _se[invest1:L2.invest1]) < 1e-10*_se[invest1:L2.invest1]
display "PIN t2.var.V.diag " zzpin
scalar zzpin = .
capture scalar zzpin = t2V[1,6]
display "PIN t2.var.V.cross " %21.15g zzpin
capture matrix drop t2S
capture matrix t2S = e(Sigma)
display "PIN t2.var.Sigma.rc " _rc
scalar zzpin = .
capture scalar zzpin = t2S[1,1]
display "PIN t2.var.Sigma.11 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = t2S[2,1]
display "PIN t2.var.Sigma.21 " %21.15g zzpin

capture noisily quietly vecrank invest1 invest2, lags(2)
display "PIN t2.vecrank.rc " _rc
display "PIN t2.vecrank.N " e(N) " " e(n_lags) " " e(k_ce95)
capture matrix drop t2m
capture matrix t2m = e(trace)
display "PIN t2.vecrank.trace.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(t2m)
scalar zzc = .
capture scalar zzc = colsof(t2m)
display "PIN t2.vecrank.trace.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = t2m[1,1]
display "PIN t2.vecrank.trace.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = t2m[`zr',`zc']
display "PIN t2.vecrank.trace.2 " %21.15g zzpin
capture matrix drop t2m
capture matrix t2m = e(max)
display "PIN t2.vecrank.max.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(t2m)
scalar zzc = .
capture scalar zzc = colsof(t2m)
display "PIN t2.vecrank.max.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = t2m[1,1]
display "PIN t2.vecrank.max.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = t2m[`zr',`zc']
display "PIN t2.vecrank.max.2 " %21.15g zzpin
capture matrix drop t2m
capture matrix t2m = e(lambda)
display "PIN t2.vecrank.lambda.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(t2m)
scalar zzc = .
capture scalar zzc = colsof(t2m)
display "PIN t2.vecrank.lambda.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = t2m[1,1]
display "PIN t2.vecrank.lambda.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = t2m[`zr',`zc']
display "PIN t2.vecrank.lambda.2 " %21.15g zzpin
capture matrix drop t2m
capture matrix t2m = e(ll)
display "PIN t2.vecrank.ll.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(t2m)
scalar zzc = .
capture scalar zzc = colsof(t2m)
display "PIN t2.vecrank.ll.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = t2m[1,1]
display "PIN t2.vecrank.ll.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = t2m[`zr',`zc']
display "PIN t2.vecrank.ll.2 " %21.15g zzpin
capture matrix drop t2m
capture matrix t2m = e(k_rank)
display "PIN t2.vecrank.k_rank.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(t2m)
scalar zzc = .
capture scalar zzc = colsof(t2m)
display "PIN t2.vecrank.k_rank.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = t2m[1,1]
display "PIN t2.vecrank.k_rank.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = t2m[`zr',`zc']
display "PIN t2.vecrank.k_rank.2 " %21.15g zzpin

* lpirf: one variable, the response to its own shock
capture noisily quietly lpirf invest1, lags(1/2) step(3)
display "PIN t2.lpirf.rc " _rc
capture matrix drop t2m
capture matrix t2m = e(b)
display "PIN t2.lpirf.b.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(t2m)
scalar zzc = .
capture scalar zzc = colsof(t2m)
display "PIN t2.lpirf.b.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = t2m[1,1]
display "PIN t2.lpirf.b.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = t2m[`zr',`zc']
display "PIN t2.lpirf.b.2 " %21.15g zzpin
capture matrix drop t2m
capture matrix t2m = e(V)
scalar zzpin = .
capture scalar zzpin = sqrt(t2m[1,1])
display "PIN t2.lpirf.se.1 " %21.15g zzpin
* (run 21: Stata's lpirf regresses y[t+h-1] on the lags, every step on
* the same rows, and divides the variance by T; tea 1.6.94 does so.)
* The covariance of two steps, the number of rows, and the defaults of
* step() and lags().
scalar zzpin = .
capture scalar zzpin = t2m[1,2]
display "PIN t2.lpirf.V.12 " %21.15g zzpin
display "PIN t2.lpirf.N " e(N)
capture noisily quietly lpirf invest1
display "PIN t2.lpirf.default.rc " _rc
capture matrix drop t2m
capture matrix t2m = e(b)
scalar zzc = .
capture scalar zzc = colsof(t2m)
display "PIN t2.lpirf.default.steps " zzc
scalar zzpin = .
capture scalar zzpin = t2m[1,1]
display "PIN t2.lpirf.default.b1 " %21.15g zzpin

* irf create: the file.  Stata's irf file is a dataset; tea writes one
* with the variables irfname step impulse response irf oirf cirf coirf fevd.
capture noisily quietly var invest1 invest2, lags(1/2)
capture noisily quietly irf create zz1, set(zzirf, replace) step(4)
display "PIN t2.irf.create.rc " _rc
capture use zzirf.irf, clear
display "PIN t2.irf.use.rc " _rc
display "PIN t2.irf.N " _N
capture quietly summarize irf if irfname == "zz1" & impulse == "invest1" & response == "invest2" & step == 2
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.irf " %21.15g zzpin
capture quietly summarize irf if impulse == "invest2" & response == "invest1" & step == 3
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.irf.b " %21.15g zzpin
capture quietly summarize oirf if impulse == "invest1" & response == "invest2" & step == 0
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.oirf.0 " %21.15g zzpin
capture quietly summarize oirf if impulse == "invest1" & response == "invest2" & step == 2
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.oirf.2 " %21.15g zzpin
capture quietly summarize cirf if impulse == "invest1" & response == "invest1" & step == 4
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.cirf " %21.15g zzpin
capture quietly summarize coirf if impulse == "invest2" & response == "invest2" & step == 4
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.coirf " %21.15g zzpin
capture quietly summarize fevd if impulse == "invest1" & response == "invest2" & step == 1
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.fevd.1 " %21.15g zzpin
capture quietly summarize fevd if impulse == "invest2" & response == "invest2" & step == 4
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.fevd.4 " %21.15g zzpin
capture quietly summarize fevd if impulse == "invest1" & response == "invest2" & step == 0
scalar zzpin = cond(_rc == 0, r(mean), .)
display "PIN t2.irf.fevd.0 " %21.15g zzpin
capture erase zzirf.irf
capture matrix drop t2b t2V t2S t2m

* U1. expand, fillin, tsfill, xtile, split (tea has them from v1.6.95).
* Every one under capture; what they leave is read through scalars and
* macros, so that a variable Stata did not make stops no line.
clear
input str5 u1name u1n u1w
"a" 2 1.5
"b" 0 2
"c" 3 .
"d" -1 4
"e" . 5
"f" 2.6 6
end
capture noisily expand u1n, generate(u1dup)
display "PIN u1.expand.rc " _rc
display "PIN u1.expand.N " _N
* the copies stand below the data, those of the first row first
local zs ""
capture local zs = u1name[7] + u1name[8] + u1name[9] + u1name[10] + u1name[11]
display "PIN u1.expand.order [`zs']"
scalar zzpin = .
capture scalar zzpin = u1dup[1] + 10*u1dup[6] + 100*u1dup[7] + 1000*u1dup[11]
display "PIN u1.expand.gen " zzpin
capture noisily expand 2 if u1name == "b"
display "PIN u1.expand.if " _rc " " _N
capture noisily expand =1.4 in 1
display "PIN u1.expand.round.down " _rc " " _N
capture noisily expand =1.6 in 1
display "PIN u1.expand.round.up " _rc " " _N
capture expand 2, generate(u1dup)
display "PIN u1.expand.gen.exists.rc " _rc

clear
input u1id u1year u1x
1 2000 10
1 2002 12
2 2001 21
3 2000 30
end
capture noisily fillin u1id u1year
display "PIN u1.fillin.rc " _rc
display "PIN u1.fillin.N " _N
scalar zzpin = .
capture quietly summarize _fillin
capture scalar zzpin = r(sum)
display "PIN u1.fillin.sum " zzpin
* sorted by the variables: row 2 is id 1, year 2001, added
scalar zzpin = .
capture scalar zzpin = u1id[2]*10000 + u1year[2] + 100000*_fillin[2]
display "PIN u1.fillin.row2 " zzpin
scalar zzpin = .
capture scalar zzpin = u1id[9]*10000 + u1year[9] + 100000*_fillin[9]
display "PIN u1.fillin.row9 " zzpin
scalar zzpin = .
capture scalar zzpin = missing(u1x[2]) + 10*(u1x[3] == 12)
display "PIN u1.fillin.x " zzpin
capture fillin u1id u1year
display "PIN u1.fillin.again.rc " _rc

capture drop _fillin
keep if u1x < .
capture noisily quietly tsset u1id u1year
display "PIN u1.tsset.panel.rc " _rc
capture noisily tsfill
display "PIN u1.tsfill.rc " _rc
display "PIN u1.tsfill.N " _N
scalar zzpin = .
capture scalar zzpin = u1id[2]*10000 + u1year[2] + 100000*missing(u1x[2])
display "PIN u1.tsfill.row2 " zzpin
capture noisily tsfill, full
display "PIN u1.tsfill.full.rc " _rc
display "PIN u1.tsfill.full.N " _N
scalar zzpin = .
capture scalar zzpin = u1id[4]*10000 + u1year[4] + 100000*missing(u1x[4])
display "PIN u1.tsfill.full.row4 " zzpin
clear
input u1t u1y
1 5
2 6
5 9
7 11
end
capture noisily quietly tsset u1t
capture noisily tsfill
display "PIN u1.tsfill.ts " _rc " " _N
scalar zzpin = .
capture scalar zzpin = u1t[3] + 10*u1t[6] + 100*missing(u1y[4])
display "PIN u1.tsfill.ts.rows " zzpin

clear
input u1v u1f
1 1
2 1
3 2
4 1
5 1
6 3
7 1
8 1
9 1
. 1
end
capture noisily xtile u1q2 = u1v
display "PIN u1.xtile.rc " _rc
scalar zzpin = .
capture scalar zzpin = u1q2[1] + 10*u1q2[5] + 100*u1q2[6] + 1000*u1q2[9] + 10000*missing(u1q2[10])
display "PIN u1.xtile.q2 " zzpin
capture noisily xtile u1q4 = u1v, nquantiles(4)
scalar zzpin = .
capture scalar zzpin = u1q4[3] + 10*u1q4[4] + 100*u1q4[5] + 1000*u1q4[6] + 10000*u1q4[7] + 100000*u1q4[8]
display "PIN u1.xtile.q4 " zzpin
capture noisily xtile u1q3 = u1v, nq(3)
scalar zzpin = .
capture scalar zzpin = u1q3[3] + 10*u1q3[4] + 100*u1q3[6] + 1000*u1q3[7]
display "PIN u1.xtile.q3 " zzpin
capture noisily xtile u1qw = u1v [fweight=u1f], nq(4)
display "PIN u1.xtile.fw.rc " _rc
scalar zzpin = .
capture scalar zzpin = u1qw[3] + 10*u1qw[4] + 100*u1qw[5] + 1000*u1qw[6] + 10000*u1qw[7]
display "PIN u1.xtile.fw " zzpin
capture noisily xtile u1qi = u1v if u1v > 2, nq(2)
scalar zzpin = .
capture scalar zzpin = missing(u1qi[2]) + 10*u1qi[3] + 100*u1qi[6] + 1000*u1qi[7]
display "PIN u1.xtile.if " zzpin
capture generate u1cp = 3 in 1
capture replace u1cp = 6 in 2
capture noisily xtile u1qc = u1v, cutpoints(u1cp)
display "PIN u1.xtile.cut.rc " _rc
scalar zzpin = .
capture scalar zzpin = u1qc[3] + 10*u1qc[4] + 100*u1qc[6] + 1000*u1qc[7]
display "PIN u1.xtile.cut " zzpin
capture xtile u1q2 = u1v
display "PIN u1.xtile.exists.rc " _rc

clear
input str20 u1s
"a b c"
"  d  e "
"f,g,,h"
""
"10 20 30"
"1,2,x"
"p, q"
"u;v,w"
"t,u,"
end
capture noisily split u1s
display "PIN u1.split.rc " _rc
display "PIN u1.split.nvars " r(nvars) " [`r(varlist)']"
local zs ""
capture local zs = u1s1[1] + "|" + u1s2[1] + "|" + u1s3[1]
display "PIN u1.split.row1 [`zs']"
* two blanks between two words: an empty part between them, or not?
local zs ""
capture local zs = u1s1[2] + "|" + u1s2[2] + "|" + u1s3[2]
display "PIN u1.split.twoblanks [`zs']"
capture noisily split u1s, parse(,) generate(u1c)
display "PIN u1.split.comma " _rc " " r(nvars)
local zs ""
capture local zs = u1c1[3] + "|" + u1c2[3] + "|" + u1c3[3] + "|" + u1c4[3]
display "PIN u1.split.comma.empty [`zs']"
* the part after "p," keeps its blank
local zs ""
capture local zs = "<" + u1c1[7] + "><" + u1c2[7] + ">"
display "PIN u1.split.comma.blank [`zs']"
capture noisily split u1s, parse(, ";") generate(u1m) limit(2)
display "PIN u1.split.limit " _rc " " r(nvars)
* limit(2): is the second variable the second part, or all that is left?
local zs ""
capture local zs = u1m1[3] + "|" + u1m2[3]
display "PIN u1.split.limit.row3 [`zs']"
local zs ""
capture local zs = u1m1[8] + "|" + u1m2[8]
display "PIN u1.split.two.parse [`zs']"
capture noisily split u1s in 5, generate(u1n) destring
display "PIN u1.split.destring " _rc " " r(nvars)
scalar zzpin = .
capture scalar zzpin = u1n1[5] + u1n2[5] + u1n3[5] + missing(u1n1[1])
display "PIN u1.split.destring.sum " zzpin
capture split u1s, generate(u1c)
display "PIN u1.split.exists.rc " _rc
* (run 23: at blanks, two in a row are one break.)  And when the blank
* is named in parse()?  And notrim, when splitting at blanks?
capture noisily split u1s, parse(" ") generate(u1p)
display "PIN u1.split.parse.blank " _rc " " r(nvars)
local zs ""
capture local zs = u1p1[2] + "|" + u1p2[2] + "|" + u1p3[2]
display "PIN u1.split.parse.blank.row2 [`zs']"
capture split u1s, notrim generate(u1z)
display "PIN u1.split.notrim.blank.rc " _rc
capture noisily split u1s, parse(,) notrim generate(u1y)
local zs ""
capture local zs = "<" + u1y1[2] + ">"
display "PIN u1.split.notrim.comma [`zs']"
* (run 24: parse(" ") is not the default: two blanks have an empty part
* between them.)  And notrim with it?
capture split u1s, parse(" ") notrim generate(u1x)
display "PIN u1.split.notrim.parse.blank " _rc " " r(nvars)
* (run 25: five, not six: the blank at the very end has no part after
* it.)  The same at a comma: "t,u," is two parts?
capture split u1s in 9, parse(,) generate(u1w)
display "PIN u1.split.trailing " _rc " " r(nvars)

* V1. eststo, estpost tabstat, estadd matrix, esttab: the estout package
* (in Stata: ssc install estout), as far as a table of summary
* statistics needs it; and a matrix divided or multiplied by a number.
* tea has these from v1.6.97.  Without the package every pin here is an
* error code in Stata, and the rest of the file runs.
use grunfeld, clear
capture which eststo
display "PIN v1.which.rc " _rc
capture eststo clear
capture noisily quietly estpost tabstat invest value capital, statistics(mean sd count) columns(statistics)
display "PIN v1.estpost.rc " _rc
display "PIN v1.estpost.N " e(N)
display "PIN v1.estpost.cmd [`e(cmd)'] [`e(subcmd)']"
display "PIN v1.estpost.stats [`e(stats)']"
display "PIN v1.estpost.vars [`e(vars)']"
capture matrix drop v1m
capture matrix v1m = e(mean)
display "PIN v1.estpost.mean.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(v1m)
scalar zzc = .
capture scalar zzc = colsof(v1m)
display "PIN v1.estpost.mean.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = v1m[1,1]
display "PIN v1.estpost.mean.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = v1m[`zr',`zc']
display "PIN v1.estpost.mean.2 " %21.15g zzpin
capture matrix drop v1m
capture matrix v1m = e(sd)
display "PIN v1.estpost.sd.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(v1m)
scalar zzc = .
capture scalar zzc = colsof(v1m)
display "PIN v1.estpost.sd.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = v1m[1,1]
display "PIN v1.estpost.sd.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = v1m[`zr',`zc']
display "PIN v1.estpost.sd.2 " %21.15g zzpin
capture matrix drop v1m
capture matrix v1m = e(count)
display "PIN v1.estpost.count.rc " _rc
scalar zzr = .
capture scalar zzr = rowsof(v1m)
scalar zzc = .
capture scalar zzc = colsof(v1m)
display "PIN v1.estpost.count.dim " zzr " " zzc
scalar zzpin = .
capture scalar zzpin = v1m[1,1]
display "PIN v1.estpost.count.1 " %21.15g zzpin
local zr = min(2, zzr)
local zc = min(2, zzc)
scalar zzpin = .
capture scalar zzpin = v1m[`zr',`zc']
display "PIN v1.estpost.count.2 " %21.15g zzpin
* a matrix divided by a number, and multiplied
capture matrix drop v1c
capture matrix v1c = e(count) / 20
display "PIN v1.matdiv.rc " _rc
scalar zzpin = .
capture scalar zzpin = v1c[1,1] + 100*colsof(v1c)
display "PIN v1.matdiv " zzpin
capture matrix drop v1d
capture matrix v1d = 3 * v1c
scalar zzpin = .
capture scalar zzpin = v1d[1,1]
display "PIN v1.matmul.left " _rc " " zzpin
capture matrix drop v1d
capture matrix v1d = v1c * 0.5
scalar zzpin = .
capture scalar zzpin = v1d[1,1]
display "PIN v1.matmul.right " _rc " " zzpin
capture estadd matrix count = v1c
display "PIN v1.estadd.exists.rc " _rc
capture noisily quietly estadd matrix count = v1c, replace
display "PIN v1.estadd.rc " _rc
capture matrix drop v1m
capture matrix v1m = e(count)
scalar zzpin = .
capture scalar zzpin = v1m[1,1]
display "PIN v1.estadd.count " zzpin
capture eststo v1all
display "PIN v1.eststo.rc " _rc
capture noisily quietly estpost tabstat invest value capital if firm <= 3, statistics(mean sd count) columns(statistics)
capture matrix drop v1c
capture matrix v1c = e(count) / 20
capture noisily quietly estadd matrix count = v1c, replace
capture eststo v1big
* a variable with no observation on the rows chosen: its count and mean
capture generate v1z = invest if firm > 5
capture noisily quietly estpost tabstat invest v1z if firm <= 3, statistics(mean count)
display "PIN v1.estpost.empty.rc " _rc
capture matrix drop v1m
capture matrix v1m = e(count)
scalar zzpin = -1
capture scalar zzpin = v1m[1,2]
display "PIN v1.estpost.empty.count " zzpin
capture matrix drop v1m
capture matrix v1m = e(mean)
scalar zzpin = -1
capture scalar zzpin = v1m[1,2]
display "PIN v1.estpost.empty.mean " zzpin
* the table, tab-separated, read back as text: ten rows, four columns
capture noisily quietly esttab v1all v1big using v1.tsv, replace tab cells("mean(fmt(2)) sd(fmt(2)) count(fmt(0))") label nostar nonumbers collabels("Mean" "SD" "Firms") mtitles("All" "Big") refcat(invest "Flows" value "Stocks", nolabel)
display "PIN v1.esttab.rc " _rc
capture import delimited using v1.tsv, delimiter(tab) varnames(nonames) stringcols(_all) clear
display "PIN v1.tsv.import.rc " _rc
display "PIN v1.tsv.N " _N
capture local zs = v7[1]
display "PIN v1.tsv.v7.rc " _rc
capture local zs = v8[1]
display "PIN v1.tsv.v8.rc " _rc
forvalues r = 1/10 {
    local zs ""
    capture local zs = v1[`r'] + "|" + v2[`r'] + "|" + v3[`r'] + "|" + v4[`r'] + "|" + v5[`r']
    display "PIN v1.tsv.row`r' [`zs']"
}
* the same with the model numbers, no labels, and the cells below one another
use grunfeld, clear
capture noisily quietly esttab v1all v1big using v1.tsv, replace tab cells(mean(fmt(1)) sd(fmt(3))) noobs
display "PIN v1.esttab2.rc " _rc
capture import delimited using v1.tsv, delimiter(tab) varnames(nonames) stringcols(_all) clear
display "PIN v1.tsv2.N " _N
capture local zs = v3[1]
display "PIN v1.tsv2.v3.rc " _rc
capture local zs = v4[1]
display "PIN v1.tsv2.v4.rc " _rc
forvalues r = 1/8 {
    local zs ""
    capture local zs = v1[`r'] + "|" + v2[`r'] + "|" + v3[`r']
    display "PIN v1.tsv2.row`r' [`zs']"
}
capture erase v1.tsv
capture eststo clear
capture matrix drop v1c v1d v1m

* S1. input, append, levelsof, ds, tempvar (tea has them from v1.6.91).
* Kept near the end of the file: if Stata reads an input block
* otherwise than tea, the lines after it are taken for commands and the
* run stops here, as it did in run 19.
clear
input str8 s1name s1age float s1w
alice 30 1.5
"bob b" 41 .
carol . 2.25
end
display "PIN s1.input.new " _N " [" s1name[2] "] " s1age[3] " " s1w[3]
save s1_a, replace
clear
input str12 s1name s1age str3 s1sex
dave 50 m
erin 61 f
end
* new variables beside the rows there are: one row for each, and input
* ends by itself.  (Run 19 stopped here: tea 1.6.91 wanted an `end',
* which Stata, having read its two rows, took for a command.)
input byte s1k str2 s1code
1 aa
2 bb
display "PIN s1.input.beside " _N " " s1k[2] " [" s1code[1] "]"
* rows below, no variable named
input
frank 70 m 3 cc
end
display "PIN s1.input.below " _N " [" s1name[3] "] " s1age[3] " [" s1code[3] "]"
* (input with a variable that exists is an error in both programs, and
* is not pinned: after the error Stata would take the rows for commands)
drop s1k s1code
drop in 3
save s1_b, replace
use s1_a, clear
append using s1_b, generate(s1src)
display "PIN s1.append.N " _N
quietly summarize s1src
display "PIN s1.append.src " r(sum) " " r(N)
display "PIN s1.append.row4 [" s1name[4] "] " s1age[4] " " s1w[4] " [" s1sex[4] "] [" s1sex[1] "]"
quietly ds
display "PIN s1.ds.all [`r(varlist)']"
quietly ds, has(type string)
display "PIN s1.ds.str [`r(varlist)']"
quietly ds, not(type string)
display "PIN s1.ds.num [`r(varlist)']"
quietly levelsof s1age
display "PIN s1.levelsof.num " r(r) " [`r(levels)']"
quietly levelsof s1name, local(s1l)
display `"PIN s1.levelsof.str [`s1l']"'
quietly levelsof s1name, clean
display "PIN s1.levelsof.clean [`r(levels)']"
quietly levelsof s1sex, missing
display `"PIN s1.levelsof.missing [`r(levels)']"'
quietly levelsof s1w, missing
display "PIN s1.levelsof.nummiss [`r(levels)']"
quietly levelsof s1age if s1age > 35, local(s1big)
local s1n = 0
foreach s1a of local s1big {
    local s1n = `s1n' + `s1a'
}
display "PIN s1.levelsof.loop `s1n'"
* a value that is no whole number: how is it written?
generate double s1third = s1age/3
quietly levelsof s1third
display "PIN s1.levelsof.real [`r(levels)']"
tempvar s1t
generate `s1t' = s1age*2
quietly summarize `s1t'
display "PIN s1.tempvar.sum " r(sum)
* two files; a file to nothing; keep()
use s1_a, clear
append using s1_a s1_b
display "PIN s1.append.two " _N
clear
append using s1_a
display "PIN s1.append.empty " _N
append using s1_b, keep(s1name)
capture confirm variable s1sex
display "PIN s1.append.keep " _rc " " _N
* a string here, a number there
clear
input s1name
7
end
capture append using s1_b
display "PIN s1.append.clash.rc " _rc " " _N
capture append using s1_b, force
display "PIN s1.append.force " _rc " " _N " " s1name[1] " " s1name[2]
capture erase s1_a.dta
capture erase s1_b.dta

* ---- w1. histogram, and the single-plot commands --------------------------
* What is accepted and what is refused: the return codes.  Stata's
* histogram leaves nothing in r() (run 28), so the bins themselves are
* compared in block w2, through twoway__histogram_gen.  Every graph is
* made with nodraw and under capture: a Stata without a graph window
* must not stop the do-file here.
use grunfeld, clear
capture noisily histogram invest, nodraw
display "PIN w1.hist.rc " _rc
* the number of bins when sqrt(N) is no whole number: 45, 74, 150 rows
capture histogram invest in 1/45, nodraw
display "PIN w1.hist.bins45.rc " _rc
capture histogram invest in 1/74, nodraw
display "PIN w1.hist.bins74.rc " _rc
capture histogram invest in 1/150, nodraw
display "PIN w1.hist.bins150.rc " _rc
capture histogram invest if firm == 1, nodraw
display "PIN w1.hist.bins20.rc " _rc
capture histogram invest, bin(8) frequency nodraw
display "PIN w1.hist.bin8.rc " _rc
capture histogram invest, width(100) start(0) percent nodraw
display "PIN w1.hist.widthopt.rc " _rc
capture histogram invest, width(100) nodraw
display "PIN w1.hist.width.nostart.rc " _rc
capture histogram invest, bin(10) start(-100) fraction nodraw
display "PIN w1.hist.startopt.rc " _rc
capture histogram invest, bin(10) normal nodraw
display "PIN w1.hist.normal.rc " _rc
capture histogram year, discrete nodraw
display "PIN w1.hist.discrete.rc " _rc
generate w1half = year/2
capture histogram w1half, discrete fraction nodraw
display "PIN w1.hist.discrete.half.rc " _rc
capture histogram year, discrete width(2) frequency nodraw
display "PIN w1.hist.discrete.width.rc " _rc
capture histogram invest if firm == 2 & year > 1950, bin(3) nodraw
display "PIN w1.hist.few.rc " _rc
* what is refused
capture histogram invest, bin(8) width(100) nodraw
display "PIN w1.hist.binwidth.rc " _rc
capture histogram invest, start(100) nodraw
display "PIN w1.hist.startabove.rc " _rc
capture histogram invest, frequency percent nodraw
display "PIN w1.hist.twoscales.rc " _rc
capture histogram invest, discrete bin(4) nodraw
display "PIN w1.hist.discretebin.rc " _rc
capture histogram invest value, nodraw
display "PIN w1.hist.twovars.rc " _rc
capture histogram invest if firm > 99, nodraw
display "PIN w1.hist.noobs.rc " _rc
generate str3 w1s = "a"
capture histogram w1s, nodraw
display "PIN w1.hist.string.rc " _rc
* the single-plot commands: what is accepted
capture scatter invest value capital year if firm == 1, nodraw
display "PIN w1.scatter.many.rc " _rc
capture line invest value year if firm == 1, lcolor(navy maroon) lpattern(solid dash) nodraw
display "PIN w1.line.many.rc " _rc
capture scatter invest value if firm == 1 || lfit invest value if firm == 1 || qfit invest value if firm == 1, nodraw
display "PIN w1.bars.fits.rc " _rc
capture twoway scatter invest value in 1/10 || line invest value in 5/20, sort nodraw
display "PIN w1.bars.in.rc " _rc
capture graph twoway (scatter invest value) (lfit invest value) in 1/20, nodraw
display "PIN w1.graphtwoway.rc " _rc
capture scatter invest, nodraw
display "PIN w1.scatter.one.rc " _rc
capture line invest w1nosuch, nodraw
display "PIN w1.line.nosuch.rc " _rc
capture scatter invest w1s, nodraw
display "PIN w1.scatter.string.rc " _rc
* weights: a scatter and a fit take them, a line does not
capture scatter invest value [aweight=capital], nodraw
display "PIN w1.weight.scatter.rc " _rc
capture twoway (scatter invest value) (lfit invest value) [aweight=capital], nodraw
display "PIN w1.weight.twoway.rc " _rc
capture scatter invest value [fweight=firm] || qfit invest value [pweight=capital], nodraw
display "PIN w1.weight.kinds.rc " _rc
capture line invest year [aweight=capital], nodraw
display "PIN w1.weight.line.rc " _rc
capture twoway (lowess invest value [aweight=capital]), nodraw
display "PIN w1.weight.lowess.rc " _rc
capture scatter invest value [iweight=capital], nodraw
display "PIN w1.weight.iweight.rc " _rc
generate w1neg = capital - 300
capture scatter invest value [aweight=w1neg], nodraw
display "PIN w1.weight.negative.rc " _rc
capture twoway (connected invest year if firm == 1 [aweight=capital]), nodraw
display "PIN w1.weight.connected.rc " _rc
capture twoway (bar invest year if firm == 1 [aweight=capital]), nodraw
display "PIN w1.weight.bar.rc " _rc
capture twoway (area invest year if firm == 1 [aweight=capital]), nodraw
display "PIN w1.weight.area.rc " _rc
capture twoway (lfit invest value [aweight=w1neg]), nodraw
display "PIN w1.weight.negative.lfit.rc " _rc
capture twoway (qfit invest value [aweight=w1neg]), nodraw
display "PIN w1.weight.negative.qfit.rc " _rc
capture twoway (scatter invest value [aweight=capital]) (lfit invest value [aweight=capital]), nodraw
display "PIN w1.weight.inplots.rc " _rc
capture histogram invest [fweight=firm], nodraw
display "PIN w1.weight.hist.rc " _rc
capture histogram invest [fweight=firm], frequency bin(6) nodraw
display "PIN w1.weight.hist.freq.rc " _rc
capture histogram invest [aweight=capital], nodraw
display "PIN w1.weight.hist.aweight.rc " _rc
generate w1frac = firm + .5
capture histogram invest [fweight=w1frac], nodraw
display "PIN w1.weight.hist.fraction.rc " _rc
* the plots and options of 1.6.102: what is accepted
capture histogram invest, kdensity normal addlabels gap(10) nodraw
display "PIN w1.hist.overlays.rc " _rc
capture histogram invest if firm <= 3, by(firm) nodraw
display "PIN w1.hist.by.rc " _rc
capture scatter invest value, by(firm) nodraw
display "PIN w1.by.scatter.rc " _rc
capture twoway (scatter invest value) (lfit invest value), by(firm, total rows(2)) nodraw
display "PIN w1.by.twoway.rc " _rc
capture scatter invest value, by(w1nosuch) nodraw
display "PIN w1.by.nosuch.rc " _rc
capture twoway (bar invest year if firm == 1, barwidth(.6)) (area capital year if firm == 1) (line value year if firm == 1), nodraw
display "PIN w1.twoway.bararea.rc " _rc
capture twoway (histogram invest, bin(10)) (kdensity invest), nodraw
display "PIN w1.twoway.histkde.rc " _rc
capture twoway (histogram invest value), nodraw
display "PIN w1.twoway.hist2.rc " _rc
capture graph bar invest capital, over(firm) nodraw
display "PIN w1.bar.rc " _rc
capture graph bar (median) invest, over(year) over(firm) nodraw
display "PIN w1.bar.median.rc " _rc
capture graph hbar (sum) invest, over(firm) asyvars stack nodraw
display "PIN w1.hbar.rc " _rc
capture graph bar, over(firm) nodraw
display "PIN w1.bar.novar.rc " _rc
capture graph bar (count), over(firm) nodraw
display "PIN w1.bar.count.rc " _rc
capture graph bar (w1bogus) invest, over(firm) nodraw
display "PIN w1.bar.badstat.rc " _rc
capture graph bar invest, over(w1nosuch) nodraw
display "PIN w1.bar.nosuch.rc " _rc
keep if firm == 1
capture tsline invest, nodraw
display "PIN w1.tsline.notset.rc " _rc
quietly tsset year
capture tsline invest value, nodraw
display "PIN w1.tsline.rc " _rc
capture tsline invest [aweight=capital], nodraw
display "PIN w1.weight.tsline.rc " _rc
capture twoway (histogram D.invest), nodraw
display "PIN w1.twoway.hist.tsop.rc " _rc
capture kdensity D.invest, nograph
display "PIN w1.kdensity.tsop.rc " _rc
capture twoway (tsline invest) (scatter value year), nodraw
display "PIN w1.tsline.twoway.rc " _rc
capture line D.invest year, nodraw
display "PIN w1.line.tsop.rc " _rc
capture histogram D.invest, bin(4) nodraw
display "PIN w1.hist.tsop.rc " _rc

* ---- w2. the bins of a histogram, as numbers --------------------------------
* twoway__histogram_gen is Stata's command for them: r() and, with gen(),
* the heights and the centers of the bins.
use grunfeld, clear
* Run 29: Stata's twoway__histogram_gen leaves nothing in r() either (as
* called here), and gen() writes a row for each bin that holds anything,
* none for an empty one.  So each case is compared through gen(): the
* return code, the number of rows, the first and the last center, the
* first height, and the sum of the heights.  The first bin holds the
* minimum and the last the maximum, so the width and the number of bins
* follow from the two centers.
capture twoway__histogram_gen invest
display "PIN w2.default.rc " _rc
* (not a name that w2h, the height variable below, is short for: Stata takes
* an abbreviation, and run 30 read this variable where w2h did not exist)
generate w2zz = year/2
local w2k1 "default"
local w2c1 "invest,"
local w2k2 "n45"
local w2c2 "invest in 1/45,"
local w2k3 "n74"
local w2c3 "invest in 1/74,"
local w2k4 "n150"
local w2c4 "invest in 1/150,"
local w2k5 "n20"
local w2c5 "invest if firm == 1,"
local w2k6 "bin8"
local w2c6 "invest, bin(8) frequency"
local w2k7 "widthstart"
local w2c7 "invest, width(100) start(0) percent"
local w2k8 "width"
local w2c8 "invest, width(100)"
local w2k9 "binstart"
local w2c9 "invest, bin(10) start(-100) fraction"
local w2k10 "discrete"
local w2c10 "year, discrete"
local w2k11 "discretehalf"
local w2c11 "w2zz, discrete fraction"
local w2k12 "discretewidth"
local w2c12 "year, discrete width(2) frequency"
local w2k13 "few"
local w2c13 "invest if firm == 2 & year > 1950, bin(3)"
local w2k14 "fweight"
local w2c14 "invest [fweight=firm],"
local w2k15 "fweightfreq"
local w2c15 "invest [fweight=firm], frequency bin(6)"
local w2k16 "startabove"
local w2c16 "invest, start(100) frequency"
local w2k17 "noobs"
local w2c17 "invest if firm > 99,"
forvalues i = 1/17 {
    capture drop w2h w2x
    capture twoway__histogram_gen `w2c`i'' gen(w2h w2x)
    local w2rc = _rc
    scalar zzpin = .
    scalar zzpin2 = .
    scalar zzpin3 = .
    scalar zzpin4 = .
    scalar zzpin5 = .
    capture confirm variable w2h
    if _rc == 0 {
        quietly count if w2h < .
        scalar zzpin = r(N)
        capture scalar zzpin2 = w2x[1]
        capture scalar zzpin3 = w2x[zzpin]
        capture scalar zzpin4 = w2h[1]
        quietly summarize w2h
        scalar zzpin5 = r(sum)
    }
    display "PIN w2g.`w2k`i'' `w2rc' " zzpin " " %14.8f zzpin2 " " %14.8f zzpin3 " " %16.10f zzpin4 " " %16.8f zzpin5
}
capture drop w2h w2x
* is anything left in r() with display, or with an option to ask for it?
* (PROBE lines are not pins: tea leaves its r() in any case)
capture twoway__histogram_gen invest, display
display "PIN w2.probe.display.rc " _rc
display "PROBE w2.display.rbin " r(bin) " " r(N)
capture twoway__histogram_gen invest, return
display "PROBE w2.return.rc " _rc " " r(bin)
* the heights and the centers
foreach w2s in density fraction frequency percent {
    capture drop w2h w2x
    scalar zzpin = .
    scalar zzpin2 = .
    scalar zzpin3 = .
    scalar zzpin4 = .
    capture twoway__histogram_gen invest, bin(8) `w2s' gen(w2h w2x)
    local w2rc = _rc
    capture scalar zzpin = w2h[1]
    capture scalar zzpin2 = w2h[3]
    capture scalar zzpin3 = w2x[1]
    * six of the eight bins hold something: the last row is the sixth
    capture scalar zzpin4 = w2x[6]
    scalar zzpin5 = .
    capture scalar zzpin5 = w2x[7]
    display "PIN w2.gen6.`w2s' `w2rc' " %14.10f zzpin " " %14.10f zzpin2 " " %12.6f zzpin3 " " %12.6f zzpin4 " " zzpin5
}
capture drop w2h w2x
scalar zzpin = .
scalar zzpin2 = .
scalar zzpin3 = .
capture twoway__histogram_gen year, discrete frequency gen(w2h w2x)
local w2rc = _rc
capture scalar zzpin = w2h[1]
capture scalar zzpin2 = w2x[1]
capture scalar zzpin3 = w2x[20]
display "PIN w2.gen.discrete `w2rc' " zzpin " " zzpin2 " " zzpin3
capture count if w2h < .
display "PIN w2.gen.rows " _rc " " r(N)
capture twoway__histogram_gen invest, bin(5) gen(w2h w2x)
display "PIN w2.gen.exists.rc " _rc
capture twoway__histogram_gen invest, bin(5) gen(w2h w2x, replace)
display "PIN w2.gen.replace.rc " _rc
* what is refused
capture twoway__histogram_gen invest, bin(8) width(100)
display "PIN w2.binwidth.rc " _rc
capture twoway__histogram_gen invest, frequency percent
display "PIN w2.twoscales.rc " _rc
capture twoway__histogram_gen invest, discrete bin(4)
display "PIN w2.discretebin.rc " _rc

* ---- x1. kdensity ---------------------------------------------------------
* The density at given points is a number two programs can be compared
* on: at() with generate(), for each kernel, with a width that is given.
* Then the width when none is given, and the points when none are.
clear
input x1v x1w
1 1
2 2
4 1
7 3
11 1
end
generate x1p = 2 in 1
replace x1p = 5 in 2
foreach x1k in epanechnikov epan2 biweight cosine gaussian parzen rectangle triangle {
    capture drop x1d
    scalar zzpin = .
    scalar zzpin2 = .
    capture kdensity x1v, kernel(`x1k') bwidth(3) at(x1p) generate(x1d) nograph
    local x1rc = _rc
    capture scalar zzpin = x1d[1]
    capture scalar zzpin2 = x1d[2]
    display "PIN x1.kernel.`x1k' `x1rc' " %12.8f zzpin " " %12.8f zzpin2
}
capture drop x1d
scalar zzpin = .
capture kdensity x1v [fweight=x1w], kernel(gaussian) bwidth(2) at(x1p) generate(x1d) nograph
local x1rc = _rc
capture scalar zzpin = x1d[1]
display "PIN x1.fweight.at `x1rc' " %12.8f zzpin
capture drop x1d
scalar zzpin = .
capture kdensity x1v [aweight=x1w], kernel(gaussian) bwidth(2) at(x1p) generate(x1d) nograph
local x1rc = _rc
capture scalar zzpin = x1d[1]
display "PIN x1.aweight.at `x1rc' " %12.8f zzpin
* the width and the points when none are given
capture kdensity x1v, nograph
display "PIN x1.default.rc " _rc
display "PIN x1.default.bwidth " %12.8f r(bwidth)
display "PIN x1.default.n " r(n)
display "PIN x1.default.scale " %12.8f r(scale)
display "PIN x1.default.kernel [`r(kernel)']"
capture kdensity x1v [fweight=x1w], nograph
display "PIN x1.fweight.bwidth " _rc " " %12.8f r(bwidth) " " r(n)
capture kdensity x1v [aweight=x1w], nograph
display "PIN x1.aweight.bwidth " _rc " " %12.8f r(bwidth)
scalar zzpin = .
scalar zzpin2 = .
scalar zzpin3 = .
capture kdensity x1v, generate(x1gx x1gd) nograph
local x1rc = _rc
capture scalar zzpin = x1gx[1]
capture scalar zzpin2 = x1gx[5]
capture scalar zzpin3 = x1gd[3]
display "PIN x1.points.ends `x1rc' " %12.6f zzpin " " %12.6f zzpin2
display "PIN x1.points.density " %12.8f zzpin3
capture kdensity x1v, n(3) generate(x1hx x1hd) nograph
local x1rc = _rc
scalar zzpin = .
capture scalar zzpin = x1hx[2]
display "PIN x1.points.n3 `x1rc' " r(n) " " %12.6f zzpin
use grunfeld, clear
capture kdensity invest, nograph
display "PIN x1.grunfeld " _rc " " %12.6f r(bwidth) " " r(n) " " %14.10f r(scale)
capture kdensity invest, kernel(gaussian) nograph
display "PIN x1.grunfeld.gaussian " _rc " " %12.6f r(bwidth) " [`r(kernel)']"
capture kdensity invest, gaussian nograph
display "PIN x1.grunfeld.oldname " _rc " [`r(kernel)']"
capture kdensity invest, kernel(epan) nograph
display "PIN x1.grunfeld.abbrev " _rc " [`r(kernel)']"
capture kdensity invest, normal nodraw
display "PIN x1.normal.rc " _rc
* what is refused
capture kdensity invest, kernel(x1nosuch) nograph
display "PIN x1.badkernel.rc " _rc
capture kdensity invest value, nograph
display "PIN x1.twovars.rc " _rc
capture kdensity invest [pweight=firm], nograph
display "PIN x1.pweight.rc " _rc
capture kdensity invest, generate(year x1z) nograph
display "PIN x1.exists.rc " _rc
capture kdensity invest, n(500) generate(x1a x1b) nograph
display "PIN x1.toomany.rc " _rc
display "PIN x1.toomany.n " r(n)
capture count if x1b < .
display "PIN x1.toomany.rows " _rc " " r(N)
generate x1at = 100*_n in 1/5
capture kdensity invest, at(x1at) generate(x1c) nograph
display "PIN x1.at.r " _rc " " r(n) " " %14.8f r(scale)
display "PIN x1.at.n " r(n)
capture kdensity invest if firm > 99, nograph
display "PIN x1.noobs.rc " _rc
capture kdensity invest, bwidth(-1) nograph
display "PIN x1.badwidth.rc " _rc

* ---- x2. in beyond the data; labels and import ----------------------------
* in 250/260 on 200 rows: tea selects no row and goes on.  What does Stata?
use grunfeld, clear
capture summarize invest in 250/260
display "PIN x2.in.beyond.rc " _rc
capture summarize invest in 190/260
display "PIN x2.in.straddle.rc " _rc
capture count in 300/l
display "PIN x2.in.count.rc " _rc
capture list invest in 201/205
display "PIN x2.in.list.rc " _rc
capture generate x2a = 1 in 190/210
display "PIN x2.in.generate.rc " _rc
capture regress invest value in 150/250
display "PIN x2.in.regress.rc " _rc
capture summarize invest in 0/5
display "PIN x2.in.zero.rc " _rc
capture summarize invest in 10/5
display "PIN x2.in.backward.rc " _rc
capture summarize invest in -5/l
display "PIN x2.in.negative " _rc " " r(N)
capture summarize invest in 200
display "PIN x2.in.last " _rc " " r(N)
capture summarize invest in 201
display "PIN x2.in.pastlast.rc " _rc
* value labels when import replaces the data
label define x2lab 0 "a" 1 "b"
quietly export delimited using x2_tmp.csv, replace
import delimited using x2_tmp.csv, clear
capture label define x2lab 0 "a" 1 "b"
display "PIN x2.labels.import.rc " _rc
capture erase x2_tmp.csv

* Y1. What a research project needed, and the commands of v1.6.105:
* do-file arguments and args, the do-file's own locals, #delimit in a
* block, describe short, tsappend, predict after arima, joinby, pctile,
* _pctile, xtabond twostep with robust standard errors (Windmeijer),
* and the graph options of that release (all nodraw).
tempname y1h
file open `y1h' using y1_sub.do, write replace text
file write `y1h' "args first second third" _n
file write `y1h' "global y1first \`first'" _n
file write `y1h' "global y1second \`second'" _n
file write `y1h' "global y1third \`third'" _n
file write `y1h' "global y1seen [\`mine']" _n
file write `y1h' "local y1leak 7" _n
file close `y1h'
local mine "caller"
capture do y1_sub.do alpha "two words"
display "PIN y1.do.args.rc " _rc
display "PIN y1.do.args.first $y1first"
display "PIN y1.do.args.second $y1second"
display "PIN y1.do.args.third [$y1third]"
display "PIN y1.do.locals.seen $y1seen"
display "PIN y1.do.locals.left [`y1leak'] [`first']"
capture do y1_sub
display "PIN y1.do.noext.rc " _rc
capture erase y1_sub.do
forvalues i = 1/2 {
    #delimit ;
    display "PIN y1.delimit.block."
        `i' " " `i'*10 ;
    #delimit cr
}
use grunfeld, clear
capture describe, short
display "PIN y1.describe.short " _rc " " r(N) " " r(k)
capture noisily quietly export excel firm year invest using y1_tmp.xls if year == 1935, firstrow(variables) replace
display "PIN y1.export.xls.rc " _rc
capture erase y1_tmp.xls
* tsappend, and predict after arima.  (Run 29: on the series of
* v1.6.105, a sine and a trend, Stata's arima stopped with 1400; the
* Nile is a series both programs fit.)
use nile, clear
quietly tsset year
capture tsappend, add(4)
display "PIN y1.tsappend.rc " _rc
quietly count
display "PIN y1.tsappend.N " r(N)
quietly count if flow < .
display "PIN y1.tsappend.nonmissing " r(N)
capture quietly arima flow, ar(1/2)
display "PIN y1.arima.numlist.rc " _rc
capture predict double y1f, xb
display "PIN y1.arima.xb.rc " _rc
capture quietly count if y1f < .
display "PIN y1.arima.xb.n " r(N)
capture predict double y1r, r
display "PIN y1.arima.resid.rc " _rc
capture quietly count if y1r < .
display "PIN y1.arima.resid.n " r(N)
scalar zzpin = .
capture scalar zzpin = y1r[10] - (flow[10] - y1f[10])
display "PIN y1.arima.resid.identity " %9.6f zzpin
* the forecast two periods past the data, from the estimates themselves
scalar zzpin = .
capture scalar zzpin = y1f[102] - (_b[_cons] + _b[ARMA:L.ar]*(y1f[101] - _b[_cons]) + _b[ARMA:L2.ar]*(flow[100] - _b[_cons]))
display "PROBE y1.arima.forecast.identity " %9.6f zzpin
capture quietly arima flow, arima(1,1,0)
capture predict double y1fy, y
display "PIN y1.arima.y.rc " _rc
capture predict double y1fd, xb
scalar zzpin = .
capture scalar zzpin = y1fy[20] - (flow[19] + y1fd[20])
display "PIN y1.arima.y.identity " %9.6f zzpin
capture quietly arima flow, ar(1 3)
display "PIN y1.arima.gaplist.rc " _rc
* joinby
clear
input id str1 a x
1 "p" 10
1 "q" 11
2 "r" 20
4 "s" 40
end
quietly save y1_m.dta, replace
clear
input id y str2 b
1 100 "aa"
1 101 "bb"
1 102 "cc"
2 200 "dd"
3 300 "ee"
end
quietly save y1_u.dta, replace
use y1_m.dta, clear
capture joinby id using y1_u.dta
display "PIN y1.joinby.rc " _rc
quietly count
display "PIN y1.joinby.N " r(N)
quietly summarize y
display "PIN y1.joinby.y " r(N) " " r(sum)
quietly summarize x
display "PIN y1.joinby.x " r(N) " " r(sum)
use y1_m.dta, clear
capture joinby id using y1_u.dta, unmatched(both)
display "PIN y1.joinby.both.rc " _rc
quietly count
display "PIN y1.joinby.both.N " r(N)
forvalues k = 1/3 {
    capture quietly count if _merge == `k'
    display "PIN y1.joinby.both.merge`k' " r(N)
}
use y1_m.dta, clear
capture joinby using y1_u.dta, unmatched(master) _merge(mm)
display "PIN y1.joinby.master.rc " _rc
quietly count
display "PIN y1.joinby.master.N " r(N)
capture quietly count if mm == 1
display "PIN y1.joinby.master.only " r(N)
use y1_m.dta, clear
capture joinby id using y1_u.dta, unmatched(using)
quietly count
display "PIN y1.joinby.using.N " r(N)
use y1_m.dta, clear
capture joinby nosuch using y1_u.dta
display "PIN y1.joinby.nokey.rc " _rc
capture erase y1_m.dta
capture erase y1_u.dta
* pctile, _pctile
use grunfeld, clear
capture pctile y1dec = invest, nquantiles(10) genp(y1pc)
display "PIN y1.pctile.rc " _rc
foreach k in 1 5 9 {
    scalar zzpin = .
    capture scalar zzpin = y1dec[`k']
    display "PIN y1.pctile.dec`k' " %21.15g zzpin
}
scalar zzpin = .
capture scalar zzpin = y1pc[3]
display "PIN y1.pctile.genp3 " %21.15g zzpin
capture quietly count if y1dec < .
display "PIN y1.pctile.n " r(N)
capture pctile y1med = invest
scalar zzpin = .
capture scalar zzpin = y1med[1]
display "PIN y1.pctile.default " %21.15g zzpin
capture pctile y1aw = invest [aweight=capital], nquantiles(4)
display "PIN y1.pctile.aw.rc " _rc
forvalues k = 1/3 {
    scalar zzpin = .
    capture scalar zzpin = y1aw[`k']
    display "PIN y1.pctile.aw`k' " %21.15g zzpin
}
capture pctile y1dec = invest
display "PIN y1.pctile.exists.rc " _rc
capture _pctile invest, percentiles(10 50 90)
display "PIN y1._pctile.p.rc " _rc
display "PIN y1._pctile.p " %21.15g r(r1) " " %21.15g r(r2) " " %21.15g r(r3)
capture _pctile invest, nquantiles(4)
display "PIN y1._pctile.nq " %21.15g r(r1) " " %21.15g r(r2) " " %21.15g r(r3)
capture _pctile invest
display "PIN y1._pctile.default " _rc " " %21.15g r(r1)
generate int y1fw = firm + 1
capture _pctile invest if firm <= 3 [fweight=y1fw], p(25(25)75)
display "PIN y1._pctile.fw " _rc " " %21.15g r(r1) " " %21.15g r(r2) " " %21.15g r(r3)
capture _pctile invest, percentiles(0 50)
display "PIN y1._pctile.zero.rc " _rc
capture _pctile invest, percentiles(50 100)
display "PIN y1._pctile.hundred.rc " _rc
* xtabond, twostep with robust standard errors.  The data of block q1.
clear
set obs 800
generate id = ceil(_n/8)
generate t = _n - 8*(id - 1)
quietly xtset id t
generate double a = mod(id*id*7919 + id*104729, 1009)/1009 - .5
generate double x = mod(_n*_n*7907 + _n*104723, 997)/997 - .5
generate double e = mod(_n*_n*7901 + _n*104717, 991)/991 - .5
generate double y = a + x + e
forvalues s = 2/8 {
    quietly replace y = .5*L.y + x + a + e if t == `s'
}
capture noisily quietly xtabond y x, lags(1) noconstant twostep vce(robust)
display "PIN y1.abr.rc " _rc
scalar zzpin = .
capture scalar zzpin = _b[L.y]
display "PIN y1.abr.b.Ly " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[L.y]
display "PIN y1.abr.se.Ly " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[x]
display "PIN y1.abr.b.x " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[x]
display "PIN y1.abr.se.x " %21.15g zzpin
capture noisily quietly xtabond y x, lags(1) noconstant twostep robust
display "PIN y1.abr.robust.rc " _rc
scalar zzpin = .
capture scalar zzpin = _se[L.y]
display "PIN y1.abr.robust.se.Ly " %21.15g zzpin
capture noisily quietly xtabond y x, lags(1) noconstant vce(robust)
display "PIN y1.ab1r.rc " _rc
scalar zzpin = .
capture scalar zzpin = _se[L.y]
display "PIN y1.ab1r.se.Ly " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[x]
display "PIN y1.ab1r.se.x " %21.15g zzpin
* the graph options of v1.6.105: return codes
use grunfeld, clear
quietly keep if firm == 1
generate y1lo = invest - 100
generate y1hi = invest + 100
foreach k in rarea rline rcap rspike rbar {
    capture twoway (`k' y1lo y1hi year), nodraw
    display "PIN y1.graph.`k'.rc " _rc
}
capture twoway (rarea y1lo year), nodraw
display "PIN y1.graph.rarea.twovars.rc " _rc
capture twoway (rcap y1lo y1hi invest year), nodraw
display "PIN y1.graph.rcap.fourvars.rc " _rc
capture twoway (rarea y1lo y1hi year [aweight=invest]), nodraw
display "PIN y1.graph.rarea.weight.rc " _rc
foreach k in rline rcap rspike rbar {
    capture twoway (`k' y1lo y1hi year [aweight=invest]), nodraw
    display "PIN y1.graph.`k'.weight.rc " _rc
}
capture twoway (line invest year) (scatter capital year, yaxis(2)), ytitle("b", axis(2)) ylabel(0(1000)3000, axis(2)) nodraw
display "PIN y1.graph.yaxis2.rc " _rc
capture twoway (line invest year, lw(thick) lc(red) lp(longdash_dot)) (line capital year), leg(pos(8) ring(0) col(1)) ysc(r(0 3000)) xli(1945) yti("a") nodraw
display "PIN y1.graph.short.rc " _rc
capture twoway (line invest year, lp(nosuchpattern)), nodraw
display "PIN y1.graph.badpattern.rc " _rc
capture twoway (line invest year), nodraw
capture graph save y1_a, replace
display "PIN y1.graph.save.rc " _rc
capture twoway (line capital year), nodraw
capture graph save y1_b.gph, replace
display "PIN y1.graph.save.gph.rc " _rc
capture graph save y1_b.gph
display "PIN y1.graph.save.exists.rc " _rc
capture graph combine y1_a.gph y1_b.gph, rows(2) cols(1) nodraw
display "PIN y1.graph.combine.gph.rc " _rc
capture erase y1_a.gph
capture erase y1_b.gph
capture erase y1_a.svg
capture erase y1_b.svg

* Y2. sspace for a model written with e. terms (tea has it from
* v1.6.106), predict states smethod(smooth) with rmse(), estat ic,
* constraints that hold scalars and products.  The coefficient of an
* error has no sign of its own: its absolute value is compared.  Where
* Stata stops a little before the maximum, as with arima, the estimates
* differ in the sixth digit and the log likelihood agrees.
use nile, clear
quietly tsset year
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
display "PIN y2.llevel.rc " _rc
display "PIN y2.llevel.ll " %21.15g e(ll)
display "PIN y2.llevel.N " e(N)
capture matrix y2b = e(b)
scalar zzpin = .
capture scalar zzpin = colsof(y2b)
display "PIN y2.llevel.k " zzpin
forvalues j = 1/4 {
    scalar zzpin = .
    capture scalar zzpin = abs(y2b[1,`j'])
    display "PIN y2.llevel.b`j' " %21.15g zzpin
}
capture estat ic
display "PIN y2.llevel.estat.rc " _rc
capture matrix y2s = r(S)
forvalues j = 1/6 {
    scalar zzpin = .
    capture scalar zzpin = y2s[1,`j']
    display "PIN y2.llevel.ic`j' " %21.15g zzpin
}
capture predict double y2lv, states smethod(smooth) rmse(y2se)
display "PIN y2.llevel.predict.rc " _rc
capture quietly summarize y2lv
display "PIN y2.llevel.state " r(N) " " %21.15g r(sum) " " %21.15g r(sd)
capture quietly summarize y2se
display "PIN y2.llevel.rmse " r(N) " " %21.15g r(sum) " " %21.15g r(sd)
scalar zzpin = .
capture scalar zzpin = y2se[1]
display "PIN y2.llevel.rmse1 " %21.15g zzpin
* the Hodrick-Prescott filter as a state-space model: the ratio of the
* two standard deviations is a scalar, read when the model is fitted
scalar y2ratio = 40
constraint 1 [s1]L.s1 = 2
constraint 2 [s1]L.s2 = -1
constraint 3 [s2]L.s1 = 1
constraint 4 [flow]s1 = 1
constraint 5 [flow]e.flow = [s1]e.s1*y2ratio
forvalues r = 1/2 {
    if `r' == 2 scalar y2ratio = 10*(1 + .5)
    capture noisily quietly sspace (s1 L.s1 L.s2 e.s1, state noconstant) (s2 L.s1, state noconstant) (flow s1 e.flow, noconstant), constraints(1/5)
    display "PIN y2.hp`r'.rc " _rc
    display "PIN y2.hp`r'.ll " %21.15g e(ll)
    capture matrix y2b = e(b)
    scalar zzpin = .
    capture scalar zzpin = colsof(y2b)
    display "PIN y2.hp`r'.k " zzpin
    forvalues j = 1/6 {
        scalar zzpin = .
        capture scalar zzpin = abs(y2b[1,`j'])
        display "PIN y2.hp`r'.b`j' " %21.15g zzpin
    }
    capture drop y2tr y2sv
    capture predict double y2tr, states smethod(smooth) equation(s1) rmse(y2sv)
    display "PIN y2.hp`r'.predict.rc " _rc
    capture quietly summarize y2tr
    display "PIN y2.hp`r'.trend " r(N) " " %21.15g r(sum) " " %21.15g r(sd)
    capture quietly summarize y2sv
    display "PIN y2.hp`r'.rmse " r(N) " " %21.15g r(sum) " " %21.15g r(sd)
    scalar zzpin = .
    scalar zzpin2 = .
    capture scalar zzpin = y2sv[1]
    capture scalar zzpin2 = y2sv[100]
    display "PIN y2.hp`r'.rmse.ends " %21.15g zzpin " " %21.15g zzpin2
}
* a regressor, a lag of the dependent variable, if; the order of e(b)
generate byte y2dam = year >= 1899
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (flow lev y2dam e.flow, noconstant) if year >= 1880, constraints(1 2)
display "PIN y2.reg.rc " _rc
display "PIN y2.reg.ll " %21.15g e(ll)
display "PIN y2.reg.N " e(N)
capture matrix y2b = e(b)
scalar zzpin = .
capture scalar zzpin = colsof(y2b)
display "PIN y2.reg.k " zzpin
scalar zzpin = .
capture scalar zzpin = y2b[1,4]
display "PIN y2.reg.b.dam " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = abs(y2b[1,5])
display "PIN y2.reg.b.eflow " %21.15g zzpin
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (flow lev L.flow e.flow, noconstant) in 11/90, constraints(1 2)
display "PIN y2.lag.rc " _rc
display "PIN y2.lag.ll " %21.15g e(ll)
display "PIN y2.lag.N " e(N)
capture matrix y2b = e(b)
scalar zzpin = .
capture scalar zzpin = y2b[1,4]
display "PIN y2.lag.b.Lflow " %21.15g zzpin
* a stationary state, and a constant in the observation equation
generate double y2d = D.flow
constraint 3 [y2d]u = 1
capture noisily quietly sspace (u L.u e.u, state noconstant) (y2d u), constraints(3)
display "PIN y2.ar1.rc " _rc
display "PIN y2.ar1.ll " %21.15g e(ll)
display "PIN y2.ar1.N " e(N)
capture matrix y2b = e(b)
scalar zzpin = .
capture scalar zzpin = colsof(y2b)
display "PIN y2.ar1.k " zzpin
scalar zzpin = .
capture scalar zzpin = y2b[1,1]
display "PIN y2.ar1.b.Lu " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = abs(y2b[1,2])
display "PIN y2.ar1.b.eu " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = y2b[1,3]
display "PIN y2.ar1.b3 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = y2b[1,4]
display "PIN y2.ar1.b4 " %21.15g zzpin
* what tea refuses: does Stata?  (PROBE lines, not pins)
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
capture quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
constraint 3 [flow]e.flow = [lev]e.lev*[lev]L.lev
capture quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2 3)
display "PROBE y2.constraint.product.rc " _rc
constraint drop _all

* Y3. sspace with roots on the unit circle and roots inside it together
* (tea from v1.6.107: the stable part starts at its stationary
* distribution, the rest diffuse), and predict, states with the three
* smethod()s, with if.
use nile, clear
quietly tsset year
* a level that moves by a stationary AR(1): arima(1,1,0) without a constant
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [lev]L.u = 1
constraint 3 [flow]lev = 1
capture noisily quietly sspace (lev L.lev L.u, state noconstant) (u L.u e.u, state noconstant) (flow lev, noconstant), constraints(1/3)
display "PIN y3.ari.rc " _rc
display "PIN y3.ari.ll " %21.15g e(ll)
display "PIN y3.ari.N " e(N)
capture matrix y3b = e(b)
scalar zzpin = .
capture scalar zzpin = y3b[1,3]
display "PIN y3.ari.b.Lu " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = abs(y3b[1,4])
display "PIN y3.ari.b.eu " %21.15g zzpin
* a local level and a stationary AR(1) beside it
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [flow]u = 1
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (u L.u e.u, state noconstant) (flow lev u, noconstant), constraints(1/3)
display "PIN y3.levar.rc " _rc
display "PIN y3.levar.ll " %21.15g e(ll)
capture matrix y3b = e(b)
scalar zzpin = .
capture scalar zzpin = abs(y3b[1,2])
display "PIN y3.levar.b.elev " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = y3b[1,3]
display "PIN y3.levar.b.Lu " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = abs(y3b[1,4])
display "PIN y3.levar.b.eu " %21.15g zzpin
capture predict double y3a y3u, states smethod(smooth) rmse(y3ra y3ru)
display "PIN y3.levar.predict.rc " _rc
foreach v in y3a y3u y3ra y3ru {
    capture quietly summarize `v'
    display "PIN y3.levar.`v' " r(N) " " %21.15g r(sum) " " %21.15g r(sd)
}
* the stable part does not lie along the axes of the states: the level
* feeds the second state
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [u]L.lev = .1
constraint 3 [flow]u = 1
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (u L.lev L.u e.u, state noconstant) (flow u, noconstant), constraints(1/3)
display "PIN y3.fed.rc " _rc
display "PIN y3.fed.ll " %21.15g e(ll)
* predict: the three methods on a local level
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
capture predict double y3p1, states rmse(y3r1)
display "PIN y3.onestep.rc " _rc
capture predict double y3p2, states smethod(filter) rmse(y3r2)
display "PIN y3.filter.rc " _rc
capture predict double y3p3, states smethod(smooth) rmse(y3r3)
display "PIN y3.smooth.rc " _rc
foreach v in y3p1 y3r1 y3p2 y3r2 y3p3 y3r3 {
    scalar zzpin = .
    scalar zzpin2 = .
    scalar zzpin3 = .
    capture scalar zzpin = `v'[1]
    capture scalar zzpin2 = `v'[2]
    capture scalar zzpin3 = `v'[100]
    display "PIN y3.first.`v' " %21.15g zzpin " " %21.15g zzpin2 " " %21.15g zzpin3
    capture quietly summarize `v' in 3/100
    display "PIN y3.rest.`v' " r(N) " " %21.15g r(sum) " " %21.15g r(sd)
}
capture predict double y3q1 if year > 1900, states smethod(smooth)
display "PIN y3.predict.if.rc " _rc
capture quietly count if y3q1 < .
display "PIN y3.predict.if.n " r(N)
constraint drop _all

* Y4. A constant in a state equation of sspace (tea from v1.6.108), what
* predict leaves in the periods in which a state is still diffuse, and
* arima with a gap in the list of lags (tea from v1.6.108).
use nile, clear
quietly tsset year
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
capture noisily quietly sspace (lev L.lev e.lev, state) (flow lev e.flow, noconstant), constraints(1 2)
display "PIN y4.drift.rc " _rc
display "PIN y4.drift.ll " %21.15g e(ll)
capture matrix y4b = e(b)
scalar zzpin = .
capture scalar zzpin = colsof(y4b)
display "PIN y4.drift.k " zzpin
scalar zzpin = .
capture scalar zzpin = y4b[1,1]
display "PIN y4.drift.b1 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = y4b[1,2]
display "PIN y4.drift.b2 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = abs(y4b[1,3])
display "PIN y4.drift.b3 " %21.15g zzpin
capture predict double y4s, states smethod(smooth)
capture quietly summarize y4s
display "PIN y4.drift.smooth " r(N) " " %21.15g r(sum) " " %21.15g r(sd)
capture predict double y4p, states
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y4p[1]
capture scalar zzpin2 = y4p[2]
display "PIN y4.drift.onestep " %21.15g zzpin " " %21.15g zzpin2
* a constant in a stationary state
generate double y4d = D.flow
constraint 3 [y4d]u = 1
capture noisily quietly sspace (u L.u e.u, state) (y4d u, noconstant), constraints(3)
display "PIN y4.statcons.rc " _rc
display "PIN y4.statcons.ll " %21.15g e(ll)
capture matrix y4b = e(b)
scalar zzpin = .
capture scalar zzpin = y4b[1,1]
display "PIN y4.statcons.b1 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = y4b[1,2]
display "PIN y4.statcons.b2 " %21.15g zzpin
* a level and a stationary state: which states are missing in the first
* period under onestep and under filter?
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [flow]u = 1
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (u L.u e.u, state noconstant) (flow lev u, noconstant), constraints(1/3)
capture predict double y4a1 y4u1, states rmse(y4ra1 y4ru1)
display "PIN y4.mixed.onestep.rc " _rc
capture predict double y4a2 y4u2, states smethod(filter)
foreach v in y4a1 y4u1 y4ra1 y4ru1 y4a2 y4u2 {
    capture quietly count if `v' < .
    display "PIN y4.mixed.n.`v' " r(N)
}
* arima with a gap in the list of lags
capture noisily quietly arima flow, ar(1 3)
display "PIN y4.argap.rc " _rc
display "PIN y4.argap.ll " %21.15g e(ll)
scalar zzpin = .
capture scalar zzpin = _b[ARMA:L.ar]
display "PIN y4.argap.b.ar1 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[ARMA:L3.ar]
display "PIN y4.argap.b.ar3 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _se[ARMA:L3.ar]
display "PIN y4.argap.se.ar3 " %21.15g zzpin
capture matrix y4b = e(b)
scalar zzpin = .
capture scalar zzpin = colsof(y4b)
display "PIN y4.argap.k " zzpin
capture predict double y4f, xb
scalar zzpin = .
capture scalar zzpin = y4f[50] - (_b[_cons] + _b[ARMA:L.ar]*(flow[49] - _b[_cons]) + _b[ARMA:L3.ar]*(flow[47] - _b[_cons]))
display "PIN y4.argap.xb.identity " %9.6f zzpin
capture noisily quietly arima flow, ma(1 3)
display "PIN y4.magap.rc " _rc
display "PIN y4.magap.ll " %21.15g e(ll)
scalar zzpin = .
capture scalar zzpin = _b[ARMA:L.ma]
display "PIN y4.magap.b.ma1 " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = _b[ARMA:L3.ma]
display "PIN y4.magap.b.ma3 " %21.15g zzpin
capture noisily quietly arima flow, ar(2) ma(1 4)
display "PIN y4.armagap.rc " _rc
display "PIN y4.armagap.ll " %21.15g e(ll)
constraint drop _all

* Y5. e(b) and e(V) of arima with sigma as their last column (tea from
* v1.6.109), and a constant in a state equation of sspace written in
* the covariance form (tea from v1.6.109; the default, as in Stata).
use nile, clear
quietly tsset year
capture noisily quietly arima flow, ar(1) vce(oim)
capture matrix y5b = e(b)
capture matrix y5v = e(V)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = colsof(y5b)
capture scalar zzpin2 = colsof(y5v)
display "PIN y5.arima.eb.cols " zzpin " " zzpin2
scalar zzpin = .
capture scalar zzpin = y5b[1,3]
display "PIN y5.arima.eb.sigma " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = sqrt(y5v[3,3])
display "PIN y5.arima.se.sigma " %21.15g zzpin
scalar zzpin = .
capture scalar zzpin = sqrt(y5v[2,2])
display "PIN y5.arima.se.ar " %21.15g zzpin
* the covariance form: a level with a drift, and a stationary state with a mean
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
capture noisily quietly sspace (lev L.lev, state) (flow lev, noconstant), constraints(1 2) covstate(diagonal)
display "PIN y5.cov.drift.rc " _rc
display "PIN y5.cov.drift.ll " %14.5f e(ll)
capture matrix y5b = e(b)
scalar zzpin = .
capture scalar zzpin = colsof(y5b)
display "PIN y5.cov.drift.k " zzpin
generate double y5d = D.flow
constraint 3 [y5d]u = 1
capture noisily quietly sspace (u L.u, state) (y5d u, noerror noconstant), constraints(3) covstate(diagonal)
display "PIN y5.cov.statcons.rc " _rc
display "PIN y5.cov.statcons.ll " %14.5f e(ll)
capture noisily quietly sspace (u L.u, state noconstant) (y5d u, noerror noconstant), constraints(3) covstate(diagonal)
display "PIN y5.cov.nocons.ll " %14.5f e(ll)
* a random walk in the covariance form without a constant: the start is
* diffuse without an option (tea from v1.6.109; tea's option diffuse is not Stata's)
capture noisily quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2) covstate(diagonal)
display "PIN y5.cov.rw.rc " _rc
display "PIN y5.cov.rw.ll " %14.5f e(ll)
* a level and a stationary state beside it
constraint 4 [flow]c = 1
capture noisily quietly sspace (lev L.lev, state noconstant) (c L.c, state noconstant) (flow lev c, noerror noconstant), constraints(1 2 4) covstate(diagonal)
display "PIN y5.cov.mixed.rc " _rc
display "PIN y5.cov.mixed.ll " %14.4f e(ll)
* what Stata calls the columns of e(b) in the covariance form with a state constant
capture noisily quietly sspace (lev L.lev, state) (flow lev, noconstant), constraints(1 2) covstate(diagonal)
local zzn ""
capture local zzn : colfullnames e(b)
display "PROBE y5.cov.names `zzn'"
constraint drop _all

* Y6. predict after sspace for the observed variables: xb (the default),
* residuals, rstandard, with smethod() and rmse() (tea from v1.6.110);
* Stata's names of the coefficients, _b[eq:name] and [eq]name, and the
* order of e(b) in the covariance form (tea from v1.6.110); a variable
* in a state equation (tea from v1.6.111).  Rewritten for run 35: in
* run 34 Stata refused the model with every parameter fixed (3200) and
* noerror in the error form (184), and gave nothing on predict.
use nile, clear
quietly tsset year
* every parameter fixed: Stata's 3200, tea runs it
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [lev]e.lev = 38
constraint 4 [flow]e.flow = 123
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2 3 4)
display "PIN y6.fixed.rc " _rc
* a local level with its two standard deviations estimated
capture noisily quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
display "PIN y6.ll.rc " _rc
display "PIN y6.ll.ll " %14.5f e(ll)
capture predict double y6x, rmse(y6xs)
display "PIN y6.ll.xb.rc " _rc
capture predict double y6r, residuals rmse(y6rs)
display "PIN y6.ll.res.rc " _rc
capture predict double y6z, rstandard
display "PIN y6.ll.rstd.rc " _rc
capture predict double y6xf, xb smethod(filter) rmse(y6xfs)
display "PIN y6.ll.xb.filter.rc " _rc
capture predict double y6xm, xb smethod(smooth) rmse(y6xms)
capture predict double y6rf, residuals smethod(filter)
display "PIN y6.ll.res.filter.rc " _rc
capture predict double y6rm, residuals smethod(smooth) rmse(y6rms)
display "PIN y6.ll.res.smooth.rc " _rc
foreach v in y6x y6xs y6r y6rs y6z y6xf y6xfs y6xm y6xms y6rf y6rm y6rms {
    capture confirm variable `v'
    if _rc == 0 {
        quietly summarize `v'
        display "PIN y6.ll.`v' " r(N) " " %14.4f r(sd) " " %14.4f `v'[50] " " %14.4f `v'[100]
    }
    else {
        display "PIN y6.ll.`v' . . . ."
    }
}
capture predict double y6q1, rstandard smethod(smooth)
display "PIN y6.rstd.smooth.rc " _rc
capture predict double y6q2, rstandard smethod(filter)
display "PIN y6.rstd.filter.rc " _rc
capture drop y6*
* an AR(1) with a mean; xb and the residuals are arima's
constraint drop _all
constraint 1 [flow]u = 1
capture noisily quietly sspace (u L.u e.u, state) (flow u, noconstant), constraints(1)
display "PIN y6.ar.rc " _rc
display "PIN y6.ar.ll " %14.5f e(ll)
capture predict double y6x
capture predict double y6z, rstandard
capture predict double y6s, states smethod(smooth)
foreach v in y6x y6z y6s {
    capture confirm variable `v'
    if _rc == 0 {
        quietly summarize `v'
        display "PIN y6.ar.`v' " r(N) " " %14.3f r(mean) " " %14.3f r(sd)
    }
    else {
        display "PIN y6.ar.`v' . . ."
    }
}
* the names
scalar zzpin = .
capture scalar zzpin = _b[u:L.u] - [u]L.u
display "PIN y6.names.error.same " zzpin
scalar zzpin = .
capture scalar zzpin = (_b[u:_cons] == [u]_cons) + (_b[u:e.u] == [u]e.u) + (_se[u:L.u] > 0)
display "PIN y6.names.error.three " zzpin
capture drop y6*
* noerror with e. terms: Stata's 184 in run 34 (tea from v1.6.111)
capture noisily quietly sspace (u L.u e.u, state) (flow u, noerror noconstant), constraints(1)
display "PIN y6.noerror.rc " _rc
* the covariance form: the order of e(b) and the names
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
capture noisily quietly sspace (lev L.lev, state) (flow lev, noconstant), constraints(1 2) covstate(diagonal)
capture matrix y6b = e(b)
scalar zzpin = .
capture scalar zzpin = (y6b[1,1] == 1) + (abs(y6b[1,2] - _b[lev:_cons]) < 1e-12) + (y6b[1,3] == 1) + (abs(y6b[1,4] - _b[/state:var(lev)]) < 1e-12) + (abs(y6b[1,5] - _b[/observable:var(flow)]) < 1e-12)
display "PIN y6.cov.order " zzpin
scalar zzpin = .
capture scalar zzpin = [lev]_cons - _b[lev:_cons]
display "PIN y6.cov.bracket " zzpin
* a variable in a state equation (tea from v1.6.111).  With a unit root
* the start does not matter: a random walk whose drift is a variable.
generate byte y6dam = year >= 1899
capture noisily quietly sspace (lev L.lev y6dam e.lev, state noconstant) (flow lev, noconstant), constraints(1 2)
display "PIN y6.statex.rw.rc " _rc
display "PIN y6.statex.rw.ll " %14.5f e(ll)
scalar zzpin = .
capture scalar zzpin = _b[lev:y6dam]
display "PIN y6.statex.rw.b " %12.4f zzpin
* with a stationary state the start matters: the log likelihood and the
* estimates, to find how Stata starts the state
generate double y6t = (year - 1920)/50
constraint drop _all
constraint 1 [flow]u = 1
capture noisily quietly sspace (u L.u y6t e.u, state) (flow u, noconstant), constraints(1)
local zzrc = _rc
display "PIN y6.statex.rc `zzrc'"
display "PIN y6.statex.ll " %14.5f e(ll)
* (run 35: Stata's log likelihood, -635.00071, is that of a state that
* is, the period before the sample, at the mean it has with the variable
* at its sample mean; tea from v1.6.112.  The estimates, to see it again.)
matrix y6b = e(b)
display "PIN y6.statex.b " %12.4f y6b[1,1] " " %12.3f y6b[1,2] " " %12.3f y6b[1,3] " " %12.3f abs(y6b[1,4])
capture predict double y6x1
scalar zzpin = .
capture scalar zzpin = y6x1[1]
display "PIN y6.statex.xb1 " %12.3f zzpin
capture drop y6x1
* two variables, and a sample that starts later
capture noisily quietly sspace (u L.u y6t y6dam e.u, state) (flow u, noconstant) if year >= 1880, constraints(1)
display "PIN y6.statex2.rc " _rc
display "PIN y6.statex2.ll " %14.5f e(ll)
display "PIN y6.statex2.n " e(N)
drop y6t y6dam
constraint drop _all

* Y7. constraints on the variances of the covariance form of sspace
* (tea from v1.6.112): one fixed at a number, two tied by a ratio.
use nile, clear
quietly tsset year
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [/state]var(lev) = 1444
constraint 4 [/state]var(lev) = 0.1*[/observable]var(flow)
capture noisily quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 3) covstate(diagonal)
display "PIN y7.fix.rc " _rc
display "PIN y7.fix.ll " %14.5f e(ll)
scalar zzpin = .
capture scalar zzpin = _b[/state:var(lev)]
display "PIN y7.fix.var " zzpin
scalar zzpin = .
capture scalar zzpin = _b[/observable:var(flow)]
display "PIN y7.fix.varobs " %12.1f zzpin
capture noisily quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 4) covstate(diagonal)
display "PIN y7.ratio.rc " _rc
display "PIN y7.ratio.ll " %14.5f e(ll)
scalar zzpin = .
capture scalar zzpin = _b[/state:var(lev)]/_b[/observable:var(flow)]
display "PIN y7.ratio.ratio " %10.6f zzpin
scalar zzpin = .
capture scalar zzpin = _b[/observable:var(flow)]
display "PIN y7.ratio.varobs " %12.1f zzpin
constraint drop _all

* Y8. estat after regress (tea from v1.6.113): vif, hettest, ovtest,
* dwatson, bgodfrey, archlm; summarize and vce.
use longley, clear
quietly tsset year
quietly regress employed gnp unemployed armedforces
capture noisily quietly estat vif
display "PIN y8.vif.rc " _rc
display "PIN y8.vif " %12.6f r(vif_1) " " %12.6f r(vif_2) " " %12.6f r(vif_3) " `r(name_1)' `r(name_3)'"
quietly regress employed gnp unemployed armedforces
capture noisily quietly estat vif, uncentered
display "PIN y8.vif.unc " %12.5f r(vif_1) " " %12.5f r(vif_2) " " %12.5f r(vif_4) " `r(name_2)'"
quietly regress employed gnp unemployed armedforces
capture noisily quietly estat hettest
display "PIN y8.het.rc " _rc
display "PIN y8.het " %12.7f r(chi2) " " r(df) " " %10.7f r(p)
capture noisily quietly estat hettest, rhs
display "PIN y8.het.rhs " %12.7f r(chi2) " " r(df) " " %10.7f r(p)
capture noisily quietly estat hettest gnp, iid
display "PIN y8.het.iid " %12.7f r(chi2) " " r(df) " " %10.7f r(p)
capture noisily quietly estat hettest gnp armedforces
display "PIN y8.het.vars " %12.7f r(chi2) " " r(df) " " %10.7f r(p)
capture noisily quietly estat hettest, fstat
display "PIN y8.het.f.rc " _rc
display "PIN y8.het.f " %12.7f r(F) " " %10.7f r(p)
display "PROBE y8.het.f.df " r(df_m) " " r(df_r) " " r(df)
capture noisily quietly estat ovtest
display "PIN y8.reset.rc " _rc
display "PIN y8.reset " %12.7f r(F) " " r(df) " " r(df_r) " " %10.7f r(p)
capture noisily quietly estat ovtest, rhs
display "PIN y8.reset.rhs " %12.6f r(F) " " r(df) " " r(df_r) " " %10.7f r(p)
capture noisily quietly estat dwatson
display "PIN y8.dw.rc " _rc
display "PIN y8.dw " %12.8f r(dw) " " r(k) " " r(N)
capture noisily quietly estat bgodfrey
display "PIN y8.bg.rc " _rc
capture matrix y8a = r(chi2)
capture matrix y8p = r(p)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y8a[1,1]
capture scalar zzpin2 = y8p[1,1]
display "PIN y8.bg1 " %12.7f zzpin " " %10.7f zzpin2
capture noisily quietly estat bgodfrey, lags(1 2)
capture matrix y8a = r(chi2)
capture matrix y8p = r(p)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y8a[1,2]
capture scalar zzpin2 = y8p[1,2]
display "PIN y8.bg2 " %12.7f zzpin " " %10.7f zzpin2 " " colsof(y8a)
capture noisily quietly estat bgodfrey, lags(2) nomiss0
capture matrix y8a = r(chi2)
scalar zzpin = .
capture scalar zzpin = y8a[1,1]
display "PIN y8.bg2.nomiss0 " %12.7f zzpin
capture noisily quietly estat archlm, lags(1 2)
display "PIN y8.arch.rc " _rc
capture matrix drop y8a
capture matrix y8a = r(arch)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y8a[1,1]
capture scalar zzpin2 = y8a[1,2]
display "PIN y8.arch " %12.8f zzpin " " %12.8f zzpin2
capture noisily quietly estat summarize
display "PIN y8.summ.rc " _rc
capture matrix drop y8a
capture matrix y8a = r(stats)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y8a[2,1]
capture scalar zzpin2 = y8a[2,2]
display "PIN y8.summ " rowsof(y8a) " " colsof(y8a) " " %12.6f zzpin " " %12.6f zzpin2
capture noisily quietly estat vce
display "PIN y8.vce.rc " _rc
capture matrix drop y8a
capture matrix y8a = r(V)
scalar zzpin = .
capture scalar zzpin = y8a[2,1]/_se[gnp]/_se[unemployed]
display "PIN y8.vce " %12.8f zzpin
capture noisily quietly estat vce, correlation
capture matrix drop y8a
capture matrix y8a = r(V)
scalar zzpin = .
capture scalar zzpin = y8a[2,1]
display "PROBE y8.vce.corr " %12.8f zzpin
* a regression through the origin: vif about the mean is refused
quietly regress employed gnp unemployed armedforces, noconstant
capture noisily quietly estat vif
display "PIN y8.vif.nocons.rc " _rc
* asked of Stata: the tests after robust standard errors, and after weights
quietly regress employed gnp unemployed armedforces, vce(robust)
capture noisily quietly estat hettest
display "PROBE y8.robust.het.rc " _rc
capture noisily quietly estat ovtest
display "PROBE y8.robust.reset.rc " _rc
capture noisily quietly estat vif
display "PROBE y8.robust.vif.rc " _rc
capture noisily quietly estat bgodfrey
display "PROBE y8.robust.bg.rc " _rc
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily quietly estat hettest
display "PROBE y8.weights.het.rc " _rc
capture noisily quietly estat vif
display "PROBE y8.weights.vif.rc " _rc " " %10.5f r(vif_1)
capture noisily quietly estat ovtest
display "PROBE y8.weights.reset.rc " _rc " " %10.5f r(F)
* a longer series, with lags among the regressors
use nile, clear
quietly tsset year
quietly regress flow L.flow L2.flow
capture noisily quietly estat bgodfrey, lags(1/3)
capture matrix drop y8a
capture matrix y8a = r(chi2)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y8a[1,1]
capture scalar zzpin2 = y8a[1,3]
display "PIN y8.nile.bg " %12.7f zzpin " " %12.7f zzpin2
capture noisily quietly estat dwatson
display "PIN y8.nile.dw " %12.8f r(dw) " " r(k) " " r(N)
capture noisily quietly estat archlm
capture matrix drop y8a
capture matrix y8a = r(arch)
scalar zzpin = .
capture scalar zzpin = y8a[1,1]
display "PIN y8.nile.arch " %12.7f zzpin
capture noisily quietly estat hettest
display "PIN y8.nile.het " %12.7f r(chi2) " " %10.7f r(p)
capture noisily quietly estat ovtest
display "PIN y8.nile.reset " %12.7f r(F) " " r(df) " " r(df_r)
* asked of Stata: subcommands tea does not have
capture noisily quietly estat imtest, white
display "PROBE y8.imtest.rc " _rc " " %12.6f r(chi2) " " r(df)
capture noisily quietly estat durbinalt
capture matrix drop y8a
capture matrix y8a = r(chi2)
scalar zzpin = .
capture scalar zzpin = y8a[1,1]
display "PROBE y8.durbinalt " %12.7f zzpin

* Y9. estat after regress, second part (tea from v1.6.114): what Stata
* refuses after robust standard errors; vif and ovtest after analytic
* weights; White's test.
use longley, clear
quietly tsset year
quietly regress employed gnp unemployed armedforces, vce(robust)
capture noisily quietly estat hettest
display "PIN y9.robust.het.rc " _rc
capture noisily quietly estat bgodfrey
display "PIN y9.robust.bg.rc " _rc
capture noisily quietly estat ovtest
display "PIN y9.robust.reset " _rc " " %10.3f r(F)
capture noisily quietly estat vif
display "PIN y9.robust.vif " _rc " " %10.5f r(vif_1)
capture noisily quietly estat dwatson
display "PROBE y9.robust.dw.rc " _rc
capture noisily quietly estat archlm
display "PROBE y9.robust.arch.rc " _rc
capture noisily quietly estat imtest, white
display "PROBE y9.robust.white.rc " _rc
quietly regress employed gnp unemployed armedforces, vce(cluster year)
capture noisily quietly estat hettest
display "PIN y9.cluster.het.rc " _rc
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily quietly estat vif
display "PIN y9.aw.vif " _rc " " %10.5f r(vif_1) " " %10.5f r(vif_2) " " %10.5f r(vif_3)
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily quietly estat ovtest
display "PIN y9.aw.reset " _rc " " %10.3f r(F) " " r(df) " " r(df_r)
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily quietly estat hettest
display "PROBE y9.aw.het " _rc " " %12.7f r(chi2) " " r(df)
capture noisily quietly estat hettest, iid
display "PROBE y9.aw.het.iid " _rc " " %12.7f r(chi2) " " r(df)
capture noisily quietly estat imtest, white
display "PROBE y9.aw.white " _rc " " %12.6f r(chi2) " " r(df)
capture noisily quietly estat dwatson
display "PROBE y9.aw.dw " _rc " " %12.8f r(dw)
generate int y9fw = round(population)
quietly regress employed gnp unemployed armedforces [fweight = y9fw]
capture noisily quietly estat vif
display "PROBE y9.fw.vif " _rc " " %10.5f r(vif_1)
capture noisily quietly estat ovtest
display "PROBE y9.fw.reset " _rc " " %10.4f r(F) " " r(df) " " r(df_r)
drop y9fw
* White's test
quietly regress employed gnp unemployed armedforces
capture noisily quietly estat imtest, white
display "PIN y9.white.rc " _rc
display "PIN y9.white " %10.4f r(chi2) " " r(df) " " %8.4f r(p)
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y9.white.r.`s' " %14.8g r(`s')
}
quietly regress employed gnp unemployed armedforces
capture noisily quietly estat imtest
display "PROBE y9.imtest.rc " _rc
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y9.imtest.r.`s' " %14.8g r(`s')
}
use nile, clear
quietly tsset year
quietly regress flow L.flow L2.flow
capture noisily quietly estat imtest, white
display "PIN y9.nile.white " %10.4f r(chi2) " " r(df) " " %8.4f r(p)
quietly regress flow L.flow L2.flow
capture noisily quietly estat imtest
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y9.nile.imtest.r.`s' " %14.8g r(`s')
}
quietly regress flow L.flow L2.flow
capture noisily quietly estat durbinalt
local zzrc = _rc
capture matrix drop y9a
capture matrix y9a = r(chi2)
scalar zzpin = .
capture scalar zzpin = y9a[1,1]
display "PROBE y9.durbinalt `zzrc' " %12.7f zzpin
capture noisily quietly estat durbinalt, small
local zzrc = _rc
capture matrix drop y9a
capture matrix y9a = r(F)
scalar zzpin = .
capture scalar zzpin = y9a[1,1]
display "PROBE y9.durbinalt.small `zzrc' " %12.7f zzpin

* Y10. estat, third part (tea from v1.6.115): after ivregress 2sls,
* firststage, endogenous and overid; after regress, the decomposition
* of estat imtest, durbinalt, hettest and dwatson after analytic
* weights, and Stata's refusals found in run 38.
use longley, clear
quietly tsset year
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp)
capture noisily quietly estat firststage
display "PIN y10.first.rc " _rc
scalar zzpin = r(mineig)
capture matrix drop y10a
capture matrix y10a = r(singleresults)
display "PIN y10.first.mineig " %12.6f zzpin
scalar zzpin = .
scalar zzpin2 = .
scalar zzpin3 = .
scalar zzpin4 = .
capture scalar zzpin = y10a[1,1]
capture scalar zzpin2 = y10a[1,2]
capture scalar zzpin3 = y10a[1,3]
capture scalar zzpin4 = y10a[1,4]
display "PIN y10.first " %10.7f zzpin " " %10.7f zzpin2 " " %10.7f zzpin3 " " %12.6f zzpin4
display "PROBE y10.first.shape " rowsof(y10a) " " colsof(y10a) " " y10a[1,5] " " y10a[1,6] " " %9.7f y10a[1,7]
local zzn ""
capture local zzn : colnames y10a
display "PROBE y10.first.colnames `zzn'"
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp)
capture noisily quietly estat endogenous
display "PIN y10.endog.rc " _rc
display "PIN y10.endog " %10.7f r(durbin) " " %9.7f r(p_durbin) " " %10.7f r(wu) " " %9.7f r(p_wu)
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y10.endog.r.`s' " %14.8g r(`s')
}
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp)
capture noisily quietly estat overid
display "PIN y10.overid.rc " _rc
display "PIN y10.overid " %10.7f r(sargan) " " %9.7f r(p_sargan) " " %10.7f r(basmann) " " %9.7f r(p_basmann) " " r(df)
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y10.overid.r.`s' " %14.8g r(`s')
}
* two instrumented variables
quietly ivregress 2sls employed (gnp population = unemployed armedforces L.gnp)
capture noisily quietly estat firststage
display "PIN y10.two.mineig " %12.6f r(mineig)
quietly ivregress 2sls employed (gnp population = unemployed armedforces L.gnp)
capture noisily quietly estat endogenous
display "PIN y10.two.endog " %10.7f r(durbin) " " %10.7f r(wu) " " r(df)
quietly ivregress 2sls employed (gnp population = unemployed armedforces L.gnp)
capture noisily quietly estat overid
display "PIN y10.two.overid " %10.7f r(sargan) " " %10.7f r(basmann) " " r(df)
* asked of Stata: as many instruments as instrumented variables; small; robust
quietly ivregress 2sls employed population (gnp = unemployed)
capture noisily quietly estat overid
display "PROBE y10.exact.overid.rc " _rc " " r(df)
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), small
capture noisily quietly estat endogenous
display "PROBE y10.small.endog " _rc " " %10.7f r(durbin) " " %10.7f r(wu)
capture noisily quietly estat overid
display "PROBE y10.small.overid " _rc " " %10.7f r(sargan) " " %10.7f r(basmann)
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(robust)
capture noisily quietly estat endogenous
display "PROBE y10.robust.endog.rc " _rc
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y10.robust.endog.r.`s' " %14.8g r(`s')
}
capture noisily quietly estat overid
display "PROBE y10.robust.overid.rc " _rc
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y10.robust.overid.r.`s' " %14.8g r(`s')
}
capture noisily quietly estat firststage
display "PROBE y10.robust.first.rc " _rc " " %12.6f r(mineig)
* after regress
quietly regress employed gnp unemployed armedforces
capture noisily quietly estat imtest
display "PIN y10.imtest.rc " _rc
display "PIN y10.imtest " %10.5f r(chi2_h) " " r(df_h) " " %10.5f r(chi2_s) " " r(df_s) " " %10.5f r(chi2_k) " " r(df_k) " " %10.4f r(chi2_t) " " r(df_t)
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily quietly estat hettest
display "PIN y10.aw.het " _rc " " %10.6f r(chi2) " " r(df)
capture noisily quietly estat hettest, iid
display "PIN y10.aw.het.iid " _rc " " %10.6f r(chi2)
capture noisily quietly estat hettest, rhs fstat
display "PIN y10.aw.het.f " _rc " " %10.5f r(F) " " r(df_m) " " r(df_r)
capture noisily quietly estat dwatson
display "PIN y10.aw.dw " _rc " " %12.8f r(dw)
capture noisily quietly estat imtest
display "PIN y10.aw.imtest.rc " _rc
capture noisily quietly estat bgodfrey
display "PROBE y10.aw.bg.rc " _rc
capture noisily quietly estat archlm
display "PROBE y10.aw.arch.rc " _rc
quietly regress employed gnp unemployed armedforces, vce(robust)
capture noisily quietly estat archlm
display "PIN y10.robust.arch.rc " _rc
capture noisily quietly estat durbinalt
display "PROBE y10.robust.durbinalt.rc " _rc
use nile, clear
quietly tsset year
quietly regress flow L.flow L2.flow
capture noisily quietly estat imtest, white
display "PIN y10.nile.imtest " %10.5f r(chi2_h) " " %10.5f r(chi2_s) " " r(df_s) " " %10.5f r(chi2_k) " " %10.4f r(chi2_t) " " r(df_t) " " %10.5f r(chi2)
quietly regress flow L.flow L2.flow
capture noisily quietly estat durbinalt, lags(1 2)
display "PIN y10.durbinalt.rc " _rc
capture matrix drop y10a
capture matrix y10a = r(chi2)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y10a[1,1]
capture scalar zzpin2 = y10a[1,2]
display "PIN y10.durbinalt " %10.7f zzpin " " %10.7f zzpin2
capture noisily quietly estat durbinalt, small lags(1 2)
capture matrix drop y10a
capture matrix y10a = r(F)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y10a[1,1]
capture scalar zzpin2 = y10a[1,2]
display "PIN y10.durbinalt.small " %10.7f zzpin " " %10.7f zzpin2

* Y11. (tea from v1.6.116) estat endogenous and overid after ivregress
* with vce(robust); estat overid with nothing to test; estat vif and
* ovtest after frequency weights; xtivreg with time-series operators
* and with exogenous regressors after the parentheses.
use longley, clear
quietly tsset year
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(robust)
capture noisily quietly estat endogenous
display "PIN y11.robust.endog " _rc " " %10.7f r(r_score) " " %9.7f r(p_r_score) " " %10.7f r(regF) " " %9.7f r(p_regF) " " r(regFdf_n) " " r(regFdf_d)
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(robust)
capture noisily quietly estat overid
display "PIN y11.robust.overid " _rc " " %10.7f r(score) " " %9.7f r(p_score) " " r(df)
quietly ivregress 2sls employed (gnp population = unemployed armedforces L.gnp), vce(robust)
capture noisily quietly estat endogenous
display "PIN y11.robust.two.endog " _rc " " %10.6f r(r_score) " " %10.6f r(regF) " " r(regFdf_n) " " r(regFdf_d)
quietly ivregress 2sls employed (gnp population = unemployed armedforces L.gnp), vce(robust)
capture noisily quietly estat overid
display "PIN y11.robust.two.overid " _rc " " %10.6f r(score) " " r(df)
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp)
capture noisily quietly estat overid
display "PIN y11.overid.score " %10.7f r(score) " " %9.7f r(p_score)
quietly ivregress 2sls employed population (gnp = unemployed)
capture noisily quietly estat overid
display "PIN y11.exact.overid.rc " _rc
* asked of Stata: firststage after robust, the eighth column, and the clustered tests
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp)
capture noisily quietly estat firststage
capture matrix drop y11a
capture matrix y11a = r(singleresults)
scalar zzpin = .
capture scalar zzpin = y11a[1,8]
display "PROBE y11.first.col8 " %14.8g zzpin
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(robust)
capture noisily quietly estat firststage
capture matrix drop y11a
capture matrix y11a = r(singleresults)
forvalues j = 1/8 {
    scalar zzpin = .
    capture scalar zzpin = y11a[1,`j']
    display "PROBE y11.robust.first.c`j' " %14.8g zzpin
}
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(cluster year)
capture noisily quietly estat endogenous
display "PROBE y11.cluster.endog.rc " _rc
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y11.cluster.endog.r.`s' " %14.8g r(`s')
}
* frequency weights
generate int y11fw = round(population)
quietly regress employed gnp unemployed armedforces [fweight = y11fw]
capture noisily quietly estat vif
display "PIN y11.fw.vif " _rc " " %10.5f r(vif_1) " " %10.5f r(vif_2) " " %10.5f r(vif_3)
quietly regress employed gnp unemployed armedforces [fweight = y11fw]
capture noisily quietly estat ovtest
display "PIN y11.fw.reset " _rc " " %10.2f r(F) " " r(df) " " r(df_r)
capture noisily quietly estat hettest
display "PROBE y11.fw.het " _rc " " %12.7f r(chi2) " " r(df)
drop y11fw
* asked of Stata: bgodfrey and archlm after analytic weights
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily quietly estat bgodfrey
capture matrix drop y11a
capture matrix y11a = r(chi2)
scalar zzpin = .
capture scalar zzpin = y11a[1,1]
display "PROBE y11.aw.bg " %12.7f zzpin
capture noisily quietly estat archlm
capture matrix drop y11a
capture matrix y11a = r(arch)
scalar zzpin = .
capture scalar zzpin = y11a[1,1]
display "PROBE y11.aw.arch " %12.7f zzpin
* xtivreg
use grunfeld, clear
quietly xtset firm year
capture noisily quietly xtivreg invest (value = L.value) capital, fe
display "PIN y11.xtiv.lag.rc " _rc
display "PIN y11.xtiv.lag " e(N) " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.8f _se[value]
capture noisily quietly xtivreg invest L.capital (value = L.value L2.value), fe
display "PIN y11.xtiv.lag2 " _rc " " e(N) " " %12.8f _b[value] " " %12.8f _b[L.capital] " " %12.8f _se[value]

* Y12. (tea from v1.6.117) estat to Stata's numbers of run 40: the
* robust F of estat firststage, estat endogenous after clustered
* standard errors, hettest after frequency weights, bgodfrey and archlm
* after analytic weights; and table, which leaves nothing to pin but
* that it runs.
use longley, clear
quietly tsset year
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(robust)
capture noisily quietly estat firststage
capture matrix drop y12a
capture matrix y12a = r(singleresults)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y12a[1,4]
capture scalar zzpin2 = y12a[1,7]
display "PIN y12.robust.first " %12.6f zzpin " " %12.9f zzpin2 " " colsof(y12a)
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(cluster year)
capture noisily quietly estat endogenous
display "PIN y12.cluster.endog " _rc " " %10.7f r(regF) " " %10.8f r(p_regF) " " r(regFdf_n) " " r(regFdf_d)
capture noisily quietly estat overid
display "PROBE y12.cluster.overid.rc " _rc
local zzs ""
capture local zzs : r(scalars)
foreach s of local zzs {
    display "PROBE y12.cluster.overid.r.`s' " %14.8g r(`s')
}
generate int y12fw = round(population)
quietly regress employed gnp unemployed armedforces [fweight = y12fw]
capture noisily quietly estat hettest
display "PIN y12.fw.het " _rc " " %14.7f r(chi2) " " r(df)
capture noisily quietly estat hettest, iid
display "PIN y12.fw.het.iid " _rc " " %14.6f r(chi2)
drop y12fw
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily quietly estat bgodfrey, lags(1 2)
capture matrix drop y12a
capture matrix y12a = r(chi2)
scalar zzpin = .
scalar zzpin2 = .
capture scalar zzpin = y12a[1,1]
capture scalar zzpin2 = y12a[1,2]
display "PIN y12.aw.bg " %12.7f zzpin " " %12.7f zzpin2
capture noisily quietly estat archlm
capture matrix drop y12a
capture matrix y12a = r(arch)
scalar zzpin = .
capture scalar zzpin = y12a[1,1]
display "PIN y12.aw.arch " %12.7f zzpin
capture noisily quietly estat durbinalt
capture matrix drop y12a
capture matrix y12a = r(chi2)
scalar zzpin = .
capture scalar zzpin = y12a[1,1]
display "PIN y12.aw.durbinalt " _rc " " %12.7f zzpin
* table: the forms tea has
use grunfeld, clear
generate byte y12big = value > 1000
capture noisily quietly table firm
display "PIN y12.table.one.rc " _rc
capture noisily quietly table y12big firm
display "PIN y12.table.two.rc " _rc
capture noisily quietly table y12big, statistic(mean invest) statistic(sd invest) statistic(frequency) statistic(percent)
display "PIN y12.table.stats.rc " _rc
capture noisily quietly table (y12big) (firm), statistic(median invest) nformat(%9.2f) nototals
display "PIN y12.table.paren.rc " _rc
capture noisily quietly table () (y12big), statistic(mean invest value)
display "PIN y12.table.colonly.rc " _rc
capture noisily quietly table y12big, statistic(p25 invest) statistic(q3 invest) statistic(iqr invest) statistic(count invest) statistic(total invest) statistic(semean invest) statistic(cv invest) statistic(range invest) statistic(variance invest)
display "PIN y12.table.names.rc " _rc
drop y12big

* Y13. (tea from v1.6.118) xtivreg, re: G2SLS, EC2SLS and nosa on the
* balanced panel, on one with panels of different lengths and with a
* regressor that does not vary within the panels; re as the default
* estimator; the order of e(b); z statistics after fe, t with small.
use grunfeld, clear
quietly xtset firm year
capture noisily quietly xtivreg invest capital (value = L.value), re
display "PIN y13.re.rc " _rc
display "PIN y13.re.b " e(N) " " e(N_g) " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[_cons]
display "PIN y13.re.se " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons]
display "PIN y13.re.comp " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f e(rho)
display "PIN y13.re.fit " %12.4f e(chi2) " " e(df_m) " " %10.7f e(r2_w) " " %10.7f e(r2_b) " " %10.7f e(r2_o)
local zzn : colnames e(b)
display "PIN y13.re.names `zzn'"
display "PROBE y13.re.model `e(model)' `e(chi2type)' `e(vce)'"
display "PROBE y13.re.theta " %10.7f e(thta_min) " " %10.7f e(thta_5) " " %10.7f e(thta_50) " " %10.7f e(thta_95) " " %10.7f e(thta_max)
local zzs ""
capture local zzs : e(scalars)
foreach s of local zzs {
    display "PROBE y13.re.e.`s' " %14.8g e(`s')
}
capture noisily quietly test capital
scalar zzpin = .
capture scalar zzpin = r(chi2)
display "PIN y13.re.test " %12.6f zzpin " " r(df)
capture drop y13xb
capture noisily quietly predict double y13xb
quietly summarize y13xb
display "PIN y13.re.xb " r(N) " " %12.6f r(mean) " " %12.6f r(sd)
drop y13xb
foreach o in ue xbu u e {
    capture drop y13p
    capture noisily quietly predict double y13p, `o'
    local zzrc = _rc
    scalar zzpin = .
    scalar zzpin2 = .
    if `zzrc' == 0 {
        quietly summarize y13p
        scalar zzpin = r(mean)
        scalar zzpin2 = r(sd)
    }
    display "PROBE y13.re.predict.`o' " `zzrc' " " %12.6f zzpin " " %12.6f zzpin2
}
capture drop y13p
capture noisily quietly xtivreg invest capital (value = L.value)
display "PIN y13.default " _rc " " %12.8f _b[value] " " %12.6f e(sigma_u)
capture noisily quietly xtivreg invest capital (value = L.value), re ec2sls
display "PIN y13.ec.b " _rc " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[_cons]
display "PIN y13.ec.se " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons] " " %12.4f e(chi2)
display "PROBE y13.ec.model `e(model)'"
capture noisily quietly xtivreg invest capital (value = L.value), re nosa
display "PIN y13.nosa.b " _rc " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[_cons]
display "PIN y13.nosa.comp " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f e(rho) " " %12.4f e(chi2)
* a regressor that does not vary within the panels
generate byte y13big = firm <= 5
capture noisily quietly xtivreg invest capital y13big (value = L.value), re
display "PIN y13.inv.b " _rc " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[y13big] " " %12.6f _b[_cons]
display "PIN y13.inv.comp " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.4f e(chi2) " " e(df_m)
capture noisily quietly xtivreg invest capital y13big (value = L.value), re ec2sls
display "PIN y13.inv.ec " _rc " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[y13big] " " %12.8f _se[value]
drop y13big
* what is not built for re: the rc and the numbers, for later
capture noisily quietly xtivreg invest capital (value = L.value), re vce(robust)
display "PROBE y13.re.robust " _rc " " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons] " " %12.4f e(chi2)
capture noisily quietly xtivreg invest capital (value = L.value), re small
display "PROBE y13.re.small " _rc " " %12.8f _se[value] " " %12.6f e(F) " " e(df_m) " " e(df_r) " " e(df_rz)
capture noisily quietly xtivreg invest capital (value = L.value), re robust
display "PROBE y13.re.robustword.rc " _rc
* panels of different lengths
drop if firm == 3 & year > 1945
drop if firm == 7 & year < 1940
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re
display "PIN y13.unb.b " _rc " " e(N) " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[_cons]
display "PIN y13.unb.se " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons]
display "PIN y13.unb.comp " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f e(rho) " " %12.4f e(chi2)
display "PIN y13.unb.r2 " %10.7f e(r2_w) " " %10.7f e(r2_b) " " %10.7f e(r2_o) " " e(g_min) " " %8.4f e(g_avg) " " e(g_max)
display "PROBE y13.unb.theta " %10.7f e(thta_min) " " %10.7f e(thta_5) " " %10.7f e(thta_50) " " %10.7f e(thta_95) " " %10.7f e(thta_max)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re ec2sls
display "PIN y13.unb.ec.b " _rc " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[_cons]
display "PIN y13.unb.ec.se " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons] " " %12.4f e(chi2)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re nosa
display "PIN y13.unb.nosa " _rc " " %12.8f _b[value] " " %12.6f e(sigma_u) " " %12.6f e(sigma_e)
* fe: the order of e(b), z by default, t with small
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe
local zzn : colnames e(b)
display "PIN y13.fe.names `zzn'"
capture noisily quietly test capital
scalar zzpin = .
capture scalar zzpin = r(chi2)
display "PIN y13.fe.test " %12.6f zzpin " " r(df)
local zzs ""
capture local zzs : e(scalars)
foreach s of local zzs {
    display "PROBE y13.fe.e.`s' " %14.8g e(`s')
}
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe small
capture noisily quietly test capital
scalar zzpin = .
capture scalar zzpin = r(F)
display "PIN y13.fe.small.test " %12.6f zzpin " " r(df) " " r(df_r)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe vce(robust)
display "PROBE y13.fe.vcerobust " _rc " " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons]
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe robust
display "PROBE y13.fe.robustword.rc " _rc
* estat after ivregress with clustered standard errors: overid is 498
* in Stata (run 41); what firststage does there is not known yet
use longley, clear
quietly tsset year
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(cluster year)
capture noisily quietly estat overid
display "PIN y13.cluster.overid.rc " _rc
capture noisily quietly estat firststage
local zzrc = _rc
capture matrix drop y13a
capture matrix y13a = r(singleresults)
display "PROBE y13.cluster.first.rc `zzrc'"
forvalues j = 1/8 {
    scalar zzpin = .
    capture scalar zzpin = y13a[1,`j']
    display "PROBE y13.cluster.first.c`j' " %14.8g zzpin
}
capture matrix drop y13a

* Y14. (tea from v1.6.119) the rest of xtivreg, to Stata's numbers of
* run 42: vce(robust) and small with re, theta, predict's u, e, ue and
* xbu, the stored results and the robust standard errors of fe; estat
* firststage after clustered standard errors.  Then what run 42 left
* open: which divisor sigma_e has when a regressor does not vary within
* panels of different lengths, or is a factor variable.
use grunfeld, clear
quietly xtset firm year
capture noisily quietly xtivreg invest capital (value = L.value), re vce(robust)
display "PIN y14.re.robust " _rc " " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons] " " %12.4f e(chi2)
display "PIN y14.re.robust.vce `e(vce)' " e(N_clust)
capture noisily quietly xtivreg invest capital (value = L.value), re small
display "PIN y14.re.small " _rc " " %12.8f _se[value] " " %12.6f e(F) " " e(df_m) " " e(df_r) " " e(df_rz)
capture noisily quietly test capital
scalar zzpin = .
capture scalar zzpin = r(F)
display "PIN y14.re.small.test " %12.6f zzpin " " r(df) " " r(df_r)
capture noisily quietly xtivreg invest capital (value = L.value), re robust
display "PIN y14.re.robustword.rc " _rc
capture noisily quietly xtivreg invest capital (value = L.value), re
display "PIN y14.re.extra " %10.7f e(theta) " " e(Tcon) " " e(df_rz) " " e(N_clust) " `e(vce)'"
foreach o in ue xbu u e {
    capture drop y14p
    capture noisily quietly predict double y14p, `o'
    local zzrc = _rc
    scalar zzpin = .
    scalar zzpin2 = .
    scalar zzpin3 = .
    if `zzrc' == 0 {
        quietly summarize y14p
        scalar zzpin = r(N)
        scalar zzpin2 = round(r(mean), 1e-5)
        scalar zzpin3 = r(sd)
    }
    display "PIN y14.re.predict.`o' " `zzrc' " " zzpin " " %10.5f abs(zzpin2) " " %12.6f zzpin3
}
capture drop y14p
* a regressor that does not vary within the panels: balanced, as a
* factor variable, with nosa; then on panels of different lengths
generate byte y14big = firm <= 5
capture noisily quietly xtivreg invest capital i.y14big (value = L.value), re
display "PIN y14.inv.factor " _rc " " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f _b[value]
capture noisily quietly xtivreg invest capital y14big (value = L.value), re nosa
display "PIN y14.inv.nosa " _rc " " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f _b[value]
capture noisily quietly xtivreg invest capital y14big (value = L.value), fe
local zzrc = _rc
local zzn ""
capture local zzn : colnames e(b)
display "PROBE y14.inv.fe `zzrc' " %12.8f _b[value] " " %12.6f e(sigma_e) " " e(df_rz) " names: `zzn'"
drop if firm == 3 & year > 1945
drop if firm == 7 & year < 1940
capture noisily quietly xtivreg invest capital y14big (value = L.value L2.value), re
display "PIN y14.inv.unb " _rc " " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f _b[value] " " %12.6f _b[y14big]
capture noisily quietly xtivreg invest capital i.y14big (value = L.value L2.value), re
display "PIN y14.inv.unb.factor " _rc " " %12.6f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f _b[value]
capture noisily quietly xtivreg invest capital y14big (value = L.value L2.value), re ec2sls
display "PIN y14.inv.unb.ec " _rc " " %12.8f _b[value] " " %12.8f _b[capital] " " %12.6f _b[y14big] " " %12.8f _se[value]
drop y14big
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re vce(robust)
display "PIN y14.unb.robust " _rc " " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons] " " %12.4f e(chi2)
display "PIN y14.unb.theta " %10.7f e(thta_min) " " %10.7f e(thta_5) " " %10.7f e(thta_50) " " %10.7f e(thta_95) " " %10.7f e(thta_max) " " e(Tcon)
* fe: what it leaves, its robust standard errors, predict
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe
display "PIN y14.fe.comp " _rc " " %12.5f e(sigma_u) " " %12.6f e(sigma_e) " " %12.8f e(rho) " " %12.8f e(corr) " " %12.5f e(sigma)
display "PIN y14.fe.r2 " %12.8f e(r2_w) " " %12.8f e(r2_b) " " %12.8f e(r2_o) " " %12.2f e(rss)
display "PIN y14.fe.chi2 " %12.4f e(chi2) " " e(df_b) " " e(df_m) " " e(df_a) " " e(df_rz) " " e(rank) " " e(N_clust)
display "PIN y14.fe.F " %12.6f e(F_f) " " %12.6g e(F_fp) " " e(g_min) " " %6.2f e(g_avg) " " e(g_max)
display "PROBE y14.fe.model `e(model)' `e(vce)' `e(chi2type)'"
foreach o in ue xbu u e {
    capture drop y14p
    capture noisily quietly predict double y14p, `o'
    local zzrc = _rc
    scalar zzpin = .
    scalar zzpin2 = .
    scalar zzpin3 = .
    if `zzrc' == 0 {
        quietly summarize y14p
        scalar zzpin = r(N)
        scalar zzpin2 = round(r(mean), 1e-5)
        scalar zzpin3 = r(sd)
    }
    display "PIN y14.fe.predict.`o' " `zzrc' " " zzpin " " %10.5f abs(zzpin2) " " %12.6f zzpin3
}
capture drop y14p
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe vce(robust)
display "PIN y14.fe.robust " _rc " " %12.8f _se[value] " " %12.8f _se[capital] " " %12.6f _se[_cons]
local zzs ""
capture local zzs : e(scalars)
foreach s of local zzs {
    display "PROBE y14.fe.robust.e.`s' " %14.8g e(`s')
}
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe small
local zzs ""
capture local zzs : e(scalars)
foreach s of local zzs {
    display "PROBE y14.fe.small.e.`s' " %14.8g e(`s')
}
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re small vce(robust)
display "PROBE y14.re.small.robust " _rc " " %12.8f _se[value] " " %12.6f e(F) " " e(df_m) " " e(df_r)
* estat firststage after clustered standard errors
use longley, clear
quietly tsset year
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(cluster year)
capture noisily quietly estat firststage
local zzrc = _rc
capture matrix drop y14a
capture matrix y14a = r(singleresults)
scalar zzpin = .
scalar zzpin2 = .
scalar zzpin3 = .
capture scalar zzpin = y14a[1,4]
capture scalar zzpin2 = y14a[1,6]
capture scalar zzpin3 = y14a[1,7]
display "PIN y14.cluster.first `zzrc' " %12.6f zzpin " " zzpin2 " " %14.11f zzpin3
capture matrix drop y14a

* Y15. (tea from v1.6.120) cross, stack and xpose, on the examples of
* Stata's manual; then what run 43 showed of xtivreg: fe omits what
* does not vary within the panels, its chi2 under vce(robust), its F
* with small, and re with small and vce(robust) together.
clear
input str6 y15sex
"male"
"female"
end
quietly save y15_sex, replace
clear
input y15age
20
30
40
end
capture noisily cross using y15_sex
display "PIN y15.cross " _rc " " _N " " c(k) " " y15age[1] " " y15age[2] " " y15age[4] " " y15sex[3] " " y15sex[4] " " y15sex[6]
quietly ds
display "PIN y15.cross.vars `r(varlist)'"
drop y15sex
generate str6 y15sex = "x"
capture noisily cross using y15_sex
display "PIN y15.cross.common " _rc " " _N " " y15sex[1] " " y15sex[12]
capture noisily cross using y15_nosuchfile
display "PIN y15.cross.nofile.rc " _rc
clear
input a b c d
1 2 3 4
5 6 7 8
end
quietly save y15_abcd, replace
capture noisily stack a b c d, into(e f) clear
display "PIN y15.stack.1 " _rc " " _N " " _stack[1] e[1] f[1] " " _stack[2] e[2] f[2] " " _stack[3] e[3] f[3] " " _stack[4] e[4] f[4]
quietly ds
display "PIN y15.stack.1.vars `r(varlist)'"
use y15_abcd, clear
capture noisily stack a b a c, into(a bc) clear
display "PIN y15.stack.2 " _rc " " _N " " _stack[1] a[1] bc[1] " " _stack[2] a[2] bc[2] " " _stack[3] a[3] bc[3] " " _stack[4] a[4] bc[4]
use y15_abcd, clear
capture noisily stack a b a c, group(2) clear
display "PIN y15.stack.group " _rc " " _N " " _stack[3] a[3] b[3] " " _stack[4] a[4] b[4]
use y15_abcd, clear
capture noisily stack a b c d, into(e f) clear wide
display "PIN y15.stack.wide " _rc " " _N " " e[1] f[1] a[1] b[1] c[1] d[1] " " e[4] f[4] a[4] b[4] c[4] d[4]
quietly ds
display "PIN y15.stack.wide.vars `r(varlist)'"
use y15_abcd, clear
capture noisily stack a b a c, into(a bc) clear wide
display "PIN y15.stack.wide2 " _rc " " _N " " a[1] bc[1] b[1] c[1] " " a[3] bc[3] b[3] c[3]
quietly ds
display "PIN y15.stack.wide2.vars `r(varlist)'"
use y15_abcd, clear
capture noisily stack a b c d if a > 1, into(e f) clear
display "PIN y15.stack.if " _rc " " _N " " _stack[1] e[1] f[1] " " _stack[2] e[2] f[2]
use y15_abcd, clear
capture noisily stack a b c d, into(e f g) clear
display "PIN y15.stack.bad.rc " _rc " " _N
capture noisily stack a b c d, into(e f) group(2) clear
display "PIN y15.stack.both.rc " _rc " " _N
capture noisily stack a b c d, into(e f)
display "PROBE y15.stack.noclear.rc " _rc " " _N
clear
input county year1 year2 year3
1 57.5 11.25 19.5
2 12.5 8.25 28.75
3 18 14.25 33.25
end
quietly save y15_cty, replace
capture noisily xpose, clear varname
display "PIN y15.xpose " _rc " " _N " " c(k) " " v1[1] " " v1[2] " " v2[3] " " v3[4] " " _varname[1] " " _varname[4]
quietly ds
display "PIN y15.xpose.vars `r(varlist)'"
capture noisily xpose, clear
display "PIN y15.xpose.back " _rc " " _N " " c(k) " " county[3] " " year1[1] " " year3[2]
quietly ds
display "PIN y15.xpose.back.vars `r(varlist)'"
use y15_cty, clear
generate str3 s = "abc"
capture noisily xpose, clear
display "PIN y15.xpose.string " _rc " " _N " " c(k) " " v1[4] " " v2[5] " " v3[5]
use y15_cty, clear
capture noisily xpose
display "PIN y15.xpose.noclear.rc " _rc " " _N
capture noisily xpose, clear format(%9.2f)
local zzf : format v1
display "PROBE y15.xpose.format `zzf' `: type v1'"
* xtivreg, to run 43
use grunfeld, clear
quietly xtset firm year
generate byte y15big = firm <= 5
capture noisily quietly xtivreg invest capital y15big (value = L.value), fe
local zzrc = _rc
local zzn ""
capture local zzn : colnames e(b)
display "PIN y15.fe.inv `zzrc' " %12.8f _b[value] " " %12.6f e(sigma_e) " " e(df_rz) " `zzn'"
display "PROBE y15.fe.inv.e " e(rank) " " e(df_b) " " e(df_m) " " %12.4f e(chi2) " " _b[y15big] " " _se[y15big]
capture noisily quietly xtivreg invest capital (value = L.value y15big), fe
display "PIN y15.fe.invinst " _rc " " %12.8f _b[value]
drop y15big
drop if firm == 3 & year > 1945
drop if firm == 7 & year < 1940
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe vce(robust)
display "PIN y15.fe.robust " _rc " " %12.6f e(chi2) " " %12.6g e(chi2_p) " " e(rank) " " %12.6f e(F_f)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe small
display "PIN y15.fe.small " _rc " " %12.5f e(F) " " %12.6g e(F_p) " " e(df_r) " " e(rank)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re small vce(robust)
display "PIN y15.re.small.robust " _rc " " %12.8f _se[value] " " %12.6f e(F) " " e(df_m) " " e(df_r)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe small vce(robust)
local zzs ""
capture local zzs : e(scalars)
foreach s of local zzs {
    display "PROBE y15.fe.small.robust.e.`s' " %14.8g e(`s')
}
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re small vce(robust)
local zzs ""
capture local zzs : e(scalars)
foreach s of local zzs {
    display "PROBE y15.re.small.robust.e.`s' " %14.8g e(`s')
}

* Y16. (tea from v1.6.121) what run 44 showed: stack runs without
* clear; e(df_rz) of re with small and vce(robust); fe with the two.
* And two questions: the storage type xpose gives its variables, and
* what re leaves with vce(robust) alone.
use y15_abcd, clear
capture noisily stack a b c d, into(e f)
display "PIN y16.stack.noclear " _rc " " _N " " _stack[3] e[3] f[3]
clear
input double x1 double x2
57.2 11.3
12.4 8.1
end
capture noisily xpose, clear
display "PIN y16.xpose.double " _rc " " %20.15f v1[1] " " %20.15f v2[2]
display "PROBE y16.xpose.double.type `: type v1'"
clear
input x1 x2
57.2 11.3
12.4 8.1
end
capture noisily xpose, clear
display "PROBE y16.xpose.float " _rc " " %20.15f v1[1] " `: type v1'"
capture noisily xpose, clear promote
display "PROBE y16.xpose.promote " _rc " " %20.15f v1[1] " `: type v1'"
use grunfeld, clear
quietly xtset firm year
drop if firm == 3 & year > 1945
drop if firm == 7 & year < 1940
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re small vce(robust)
display "PIN y16.re.small.robust " _rc " " e(df_r) " " e(df_rz) " " %12.6g e(m_p) " " e(rank)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), fe small vce(robust)
display "PIN y16.fe.small.robust " _rc " " e(rank) " " %12.5f e(F) " " %12.6g e(F_p) " " e(df_r)
capture noisily quietly xtivreg invest capital (value = L.value L2.value), re vce(robust)
display "PIN y16.re.robust.dfrz " _rc " " e(df_rz) " " e(rank) " " %12.5f e(chi2)
local zzs ""
capture local zzs : e(scalars)
foreach s of local zzs {
    display "PROBE y16.re.robust.e.`s' " %14.8g e(`s')
}

display "PIN z.done 1"
