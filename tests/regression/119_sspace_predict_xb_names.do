* v1.6.110: predict after sspace for the observed variables (xb, the
* default; residuals; rstandard); Stata's names of the coefficients,
* _b[eq:name] and [eq]name; e(b) of the covariance form in Stata's
* order (state equations first).
sysuse nile, clear
tsset year
display "=== 1. a stationary state with a mean: arima's AR(1) ==="
constraint 1 [flow]u = 1
quietly sspace (u L.u e.u, state) (flow u, noconstant), constraints(1)
scalar ll = e(ll)
predict xb1
predict r1, residuals rmse(f1)
predict z1, rstandard
* the likelihood is the sum over the periods of the density of the standardized residual
generate double term = -0.5*(ln(2*_pi) + 2*ln(f1) + z1^2)
quietly summarize term
display "ll from the standardized residuals: " (abs(r(sum) - ll) < 1e-6) " over " r(N)
generate double chk = abs(flow - xb1 - r1)
quietly summarize chk
display "y = xb + residual: " (r(max) < 1e-9)
predict rs, residuals smethod(smooth)
quietly summarize rs
display "no observation error: the smoothed residuals are 0: " (abs(r(max)) + abs(r(min)) < 1e-8)
display "names: " (_b[u:L.u] == [u]L.u) " " (_b[u:_cons] == [u]_cons) " " (_b[u:e.u] == _b[u_eu]) " " (_se[u:L.u] == _se[u_Lu])
scalar phi = [u]L.u
quietly arima flow, ar(1)
predict xa, xb
generate double dx = abs(xa - xb1)
quietly summarize dx
display "one-step xb is arima's: " (r(max) < 0.01) " over " r(N) "; the coefficient too: " (abs(phi - [ARMA]L.ar) < 1e-4)

display "=== 2. a local level: the first period is diffuse ==="
constraint 2 [lev]L.lev = 1
constraint 3 [flow]lev = 1
constraint 4 [lev]e.lev = 38
constraint 5 [flow]e.flow = 123
* every parameter fixed: the numbers below are the filter's alone
sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(2 3 4 5)
predict xl, rmse(sxl)
predict sl, states rmse(ssl)
predict rl, residuals rmse(fl)
predict zl, rstandard
predict xf, xb smethod(filter) rmse(sxf)
predict xm, xb smethod(smooth) rmse(sxm)
predict rm, residuals smethod(smooth)
generate double d1 = abs(xl - sl)
quietly summarize d1
display "xb is the predicted level: " (r(max) < 1e-9) " over " r(N)
* rmse(): Stata's has the observation's error in it, for xb as for the residuals (run 35; v1.6.112)
display "rmse of xb^2 = rmse of the level^2 + 123^2: " (abs(sxl[50]^2 - ssl[50]^2 - 123^2) < 1e-6) "; the residual's is the same: " (abs(fl[50] - sxl[50]) < 1e-9)
generate double t2 = -0.5*(ln(2*_pi) + 2*ln(fl) + zl^2)
quietly summarize t2
* the diffuse period adds -ln(2 pi)/2 (the convention confirmed in run 30)
display "ll from the 99 standardized residuals: " (abs(r(sum) - 0.5*ln(2*_pi) - e(ll)) < 1e-6)
format xl sxl rl fl zl xf sxf xm sxm rm %9.3f
list year xl sxl rl fl zl in 1/3
list year xf sxf xm sxm rm in 49/51

display "=== 3. what is not there says so ==="
capture noisily predict q1, rstandard smethod(smooth)
display _rc
* rmse() of smoothed residuals: that of smoothed xb (Stata's, run 35; refused until v1.6.111)
capture noisily predict q1, residuals smethod(smooth) rmse(q2)
display _rc " " (abs(q2[50] - sxm[50]) < 1e-9)
drop q1 q2
capture noisily predict q1, xb equation(lev)
display _rc
capture noisily predict q1, xb equation(nosuch)
display _rc
capture noisily predict q1, xb residuals
display _rc
capture noisily predict q1, xb dynamic(1950)
display _rc
capture noisily predict q1 q2, xb
display _rc
predict q3 if year > 1950, xb
count if !missing(q3)

display "=== 4. the covariance form: Stata's order and names ==="
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [lev]_cons = -3
quietly sspace (lev L.lev, state) (flow lev, noconstant), constraints(1 2 3) covstate(diagonal)
matrix b = e(b)
display "e(b): the state equation, the observation equation, the variances: " (b[1,1] == 1) " " (b[1,2] == -3) " " (b[1,3] == 1) " " (b[1,4] == _b[/state:var(lev)]) " " (b[1,5] == _b[/observable:var(flow)])
display "names: " (_b[lev:_cons] == -3) " " ([lev]_cons == -3) " " (_b[lev__cons] == -3) " " ([/state]var(lev) == _b[var_lev]) " " (_se[/observable:var(flow)] == _se[var_eflow])
* [eq]name in a constraint still names the parameter, and a string keeps its brackets
constraint 4 [lev]_cons = 0
display "[lev]_cons in a string"
constraint drop _all
