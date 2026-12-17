* v1.6.118: xtivreg, re -- G2SLS (the default), EC2SLS and nosa; the
* endogenous regressors first, as Stata orders them; z after fe and t
* with small; : colnames and : rownames.  The numbers are those of a
* numpy reference written from the formulas; the same code reproduces
* the example of Stata's manual to its printed digits (COMPATIBILITY.md).
* v1.6.119: sections 4 and 5 are at Stata's values of run 42 (the
* divisor of sigma_e on a balanced panel; the EC2SLS instruments).
sysuse grunfeld, clear
quietly xtset firm year
display "=== 1. G2SLS, balanced ==="
xtivreg invest capital (value = L.value), re
display "b ok: " (abs(_b[value] - .157488) < 1e-6) * (abs(_b[capital] - .289879) < 1e-6) * (abs(_b[_cons] + 106.913855) < 1e-5)
display "se ok: " (abs(_se[value] - .021483) < 1e-6) * (abs(_se[capital] - .021162) < 1e-6) * (abs(_se[_cons] - 30.658488) < 1e-5)
display "components ok: " (abs(e(sigma_u) - 85.924478) < 1e-5) * (abs(e(sigma_e) - 68.975055) < 1e-5)
display "chi2 " %9.2f e(chi2) "  df_m " e(df_m) "  model " "`e(model)'" "  rank " e(rank)
display "theta " %9.7f e(theta) "  (thta_min: " e(thta_min) ")"
local n : colnames e(b)
display "e(b): `n'  |  rows: `: rownames e(b)'  |  e(V) rows: `: rownames e(V)'"
quietly test capital value
display "test of both slopes is the Wald chi2: " (abs(r(chi2) - e(chi2)) < 1e-8) "  df " r(df)
display "=== 2. re is the default ==="
quietly xtivreg invest capital (value = L.value)
display "default ok: " (abs(_b[value] - .157488) < 1e-6) "  " "`e(model)'"
display "=== 3. EC2SLS and nosa ==="
quietly xtivreg invest capital (value = L.value), re ec2sls
display "ec2sls ok: " (abs(_b[value] - .123878) < 1e-6) * (abs(_b[capital] - .308425) < 1e-6) * (abs(_se[value] - .016638) < 1e-6) "  chi2 " %9.2f e(chi2) "  " "`e(model)'"
quietly xtivreg invest capital (value = L.value), re nosa
display "nosa ok: " (abs(_b[value] - .14702) < 1e-6) * (abs(e(sigma_u) - 71.38469) < 1e-5) * (abs(e(sigma_e) - 68.59079) < 1e-5) "  chi2 " %9.2f e(chi2)
display "=== 4. a regressor that does not vary within the panels ==="
generate byte big = firm <= 5
quietly xtivreg invest capital big (value = L.value), re
display "g2sls ok: " (abs(_b[value] - .18097166) < 1e-7) * (abs(_b[big] + 123.278455) < 1e-5) * (abs(e(sigma_u) - 92.906933) < 1e-5) * (abs(e(sigma_e) - 68.975055) < 1e-5) "  chi2 " %9.4f e(chi2) "  df_m " e(df_m)
quietly xtivreg invest capital big (value = L.value), re ec2sls
display "ec2sls ok: " (abs(_b[value] - .13943427) < 1e-7) * (abs(_b[big] + 64.700639) < 1e-5) * (abs(_se[value] - .02121933) < 1e-7)
drop big
display "=== 5. panels of different lengths ==="
drop if firm == 3 & year > 1945
drop if firm == 7 & year < 1940
xtivreg invest capital (value = L.value L2.value), re
display "g2sls ok: " (abs(_b[value] - .161135) < 1e-6) * (abs(_b[capital] - .314783) < 1e-6) * (abs(_se[_cons] - 34.150387) < 1e-5) * (abs(e(sigma_u) - 81.964568) < 1e-5) * (abs(e(sigma_e) - 55.913003) < 1e-5)
display "obs per panel " e(g_min) " " %5.1f e(g_avg) " " e(g_max) "   theta " %6.4f e(thta_min) " " %6.4f e(thta_50) " " %6.4f e(thta_max)
quietly xtivreg invest capital (value = L.value L2.value), re ec2sls
display "ec2sls ok: " (abs(_b[value] - .12869411) < 1e-7) * (abs(_b[capital] - .33906923) < 1e-7) * (abs(_se[value] - .01792095) < 1e-7) "  chi2 " %9.4f e(chi2)
display "=== 6. fe: Stata's order, z by default, t with small ==="
xtivreg invest capital (value = L.value L2.value), fe
local n : colnames e(b)
display "e(b): `n'"
quietly test capital
display "test after fe: chi2 " %9.4f r(chi2) "  df " r(df)
xtivreg invest capital (value = L.value L2.value), fe small
quietly test capital
display "test after fe small: F " %9.4f r(F) "  df " r(df) " " r(df_r)
quietly xtivreg invest capital (value = L.value L2.value), fe vce(robust)
scalar s1 = _se[value]
quietly xtivreg invest capital (value = L.value L2.value), fe robust
display "vce(robust) is robust: " (s1 == _se[value])
display "=== 7. what is refused ==="
capture noisily xtivreg invest capital (value = L.value), be
display _rc
capture noisily xtivreg invest capital (value = L.value), fd
display _rc
capture noisily xtivreg invest capital (value = L.value), re robust
display _rc
capture noisily xtivreg invest capital (value = L.value), re vce(bootstrap)
display _rc
capture noisily xtivreg invest capital (value = L.value), fe vce(cluster firm)
display _rc
capture noisily xtivreg invest capital (value = L.value), fe nosa
display _rc
capture noisily xtivreg invest capital (value = L.value), fe re
display _rc
capture noisily local n : colnames nosuch
display _rc
