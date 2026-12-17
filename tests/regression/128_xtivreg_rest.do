* v1.6.119: the rest of xtivreg, to Stata's numbers of run 42.
*  (1) re: vce(robust), small, e(theta), predict's u, e, ue, xbu
*  (2) fe: what it leaves in e(), its robust standard errors, predict
*  (3) estat firststage after clustered standard errors
sysuse grunfeld, clear
quietly xtset firm year
display "=== 1. re ==="
xtivreg invest capital (value = L.value), re vce(robust)
display "robust ok: " (abs(_se[value] - .02523559) < 1e-7) * (abs(_se[capital] - .04395845) < 1e-7) * (abs(_se[_cons] - 58.226254) < 1e-5) * (abs(e(chi2) - 48.4741) < 1e-3) "  `e(vce)' " e(N_clust)
xtivreg invest capital (value = L.value), re small
display "small ok: " (abs(_se[value] - .02148344) < 1e-7) * (abs(e(F) - 257.856352) < 1e-5) "  " e(df_m) " " e(df_r) " " e(df_rz)
quietly test capital
display "test after small: F " %9.4f r(F) "  df " r(df) " " r(df_r)
quietly xtivreg invest capital (value = L.value), re
display "theta ok: " (abs(e(theta) - .8188844) < 1e-7) "  Tcon " e(Tcon) "  `e(vce)'"
foreach o in ue xbu u e {
    capture drop p
    quietly predict double p, `o'
    quietly summarize p
    display "predict `o': " r(N) " " %10.5f abs(round(r(mean), 1e-5)) " " %12.6f r(sd)
}
display "Stata:      ue 2.508970 114.622890   xbu 149.811526 216.438924   u 0 103.712801   e 0 52.505732"
drop p
display "=== 2. fe, on panels of different lengths ==="
drop if firm == 3 & year > 1945
drop if firm == 7 & year < 1940
xtivreg invest capital (value = L.value L2.value), fe
display "components ok: " (abs(e(sigma_u) - 137.44604) < 1e-5) * (abs(e(sigma_e) - 55.913003) < 1e-6) * (abs(e(rho) - .85801119) < 1e-8) * (abs(e(corr) + .78397049) < 1e-8) * (abs(e(sigma) - 148.38355) < 1e-5)
display "R-squared ok: " (abs(e(r2_w) - .75937113) < 1e-8) * (abs(e(r2_b) - .84808111) < 1e-8) * (abs(e(r2_o) - .85092774) < 1e-8) * (abs(e(rss) - 481444.64) < 1e-2)
display "chi2 ok: " (abs(e(chi2) - 1757.4926) < 1e-4) "  " e(df_b) " " e(df_m) " " e(df_a) " " e(df_rz) " " e(rank) " " e(N_clust)
display "F_f ok: " (abs(e(F_f) - 31.396079) < 1e-6) * (abs(e(F_fp)/1.2176066e-30 - 1) < 1e-6)
foreach o in ue xbu u e {
    capture drop p
    quietly predict double p, `o'
    quietly summarize p
    display "predict `o': " r(N) " " %10.5f abs(round(r(mean), 1e-5)) " " %12.6f r(sd)
}
drop p
xtivreg invest capital (value = L.value L2.value), fe vce(robust)
display "robust ok: " (abs(_se[value] - .02552553) < 1e-7) * (abs(_se[capital] - .03630739) < 1e-7) * (abs(_se[_cons] - 27.207397) < 1e-5) "  `e(vce)'"
quietly xtivreg invest capital (value = L.value L2.value), re vce(robust)
display "re robust, panels of different lengths: " %10.8f _se[value] "  thta " %6.4f e(thta_min) " " %6.4f e(thta_max) "  theta: " e(theta) "  Tcon " e(Tcon) "  df_rz " e(df_rz) "  chi2 ok " (abs(e(chi2) - 132.37182) < 1e-5)
display "=== 3. estat firststage after clustered standard errors ==="
sysuse longley, clear
quietly tsset year
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(cluster year)
estat firststage
matrix F = r(singleresults)
display "ok: " (abs(F[1,4] - 13.805629) < 1e-6) * (F[1,6] == 14) * (abs(F[1,7] - .00018209855) < 1e-10)
capture noisily estat overid
display _rc
