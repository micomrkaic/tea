* v1.6.111: a variable in a state equation of sspace's error form;
* noerror with e. terms is Stata's error 184 (it was ignored).
sysuse nile, clear
tsset year
generate double tt = (year - 1920)/50
generate byte dam = year >= 1899
generate byte one = 1
display "=== 1. a random walk whose drift is a variable ==="
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
quietly sspace (lev L.lev dam e.lev, state noconstant) (flow lev, noconstant), constraints(1 2)
scalar ll1 = e(ll)
scalar b1 = [lev]dam
matrix b = e(b)
display "e(b): the lagged state, the variable, the error, then the observation: " colsof(b) " " (b[1,1] == 1) " " (b[1,2] == b1) " " (b[1,3] == [lev]e.lev) " " (b[1,4] == 1)
* the same as a regression of the difference on the variable; the first period is diffuse
generate double dflow = D.flow
quietly regress dflow dam, noconstant
display "the coefficient is the regression's: " (abs(b1 - _b[dam]) < 1e-3) "  the log likelihood too: " (abs(ll1 - (e(ll) - 0.5*ln(2*_pi))) < 1e-5)

display "=== 2. a stationary state ==="
constraint 3 [flow]u = 1
* a variable that is 1 is the constant
quietly sspace (u L.u one e.u, state noconstant) (flow u, noconstant), constraints(3)
scalar lla = e(ll)
quietly sspace (u L.u e.u, state) (flow u, noconstant), constraints(3)
display "a variable that is 1 = the constant: " (abs(lla - e(ll)) < 1e-5)
* a trend.  The start is Stata's (run 35; v1.6.112): the period before the sample the state is at
* the mean it has with the variable at its sample mean, and the first period is one step from there
quietly sspace (u L.u tt e.u, state) (flow u, noconstant), constraints(3)
scalar ll = e(ll)
scalar phi = [u]L.u
scalar g = [u]tt
scalar c0 = [u]_cons
scalar sg = [u]e.u
generate double e = flow - (phi*L.flow + c0 + g*tt)
generate double lt = -0.5*(ln(2*_pi) + 2*ln(sg) + (e/sg)^2)
quietly summarize lt
scalar rest = r(sum)
scalar v0 = sg^2/(1 - phi^2)
quietly summarize tt
scalar m0 = phi*(c0 + g*r(mean))/(1 - phi) + c0 + g*tt[1]
display "the likelihood by hand, 99 periods and the first: " (abs(rest - 0.5*(ln(2*_pi) + ln(v0) + (flow[1] - m0)^2/v0) - ll) < 1e-6)
predict xb1
generate double d = abs(xb1 - (phi*L.flow + c0 + g*tt))
quietly summarize d
display "one-step xb is the equation's: " (r(max) < 1e-8) " over " r(N) "; the first is the start: " (abs(xb1[1] - m0) < 1e-8)
* a lagged variable: one period fewer
quietly sspace (u L.u L.tt e.u, state) (flow u, noconstant), constraints(3)
display "L.tt: " e(N) " periods"

display "=== 3. what is refused ==="
capture noisily sspace (u L.u u e.u, state) (flow u, noconstant)
display _rc
capture noisily sspace (u L.u nosuch e.u, state) (flow u, noconstant)
display _rc
capture noisily sspace (u L.u e.u, state) (flow u, noerror noconstant), constraints(3)
display _rc
capture noisily sspace (u L.u e.u, state noerror) (flow u, noconstant), constraints(3)
display _rc
replace tt = . in 40
capture noisily sspace (u L.u tt e.u, state) (flow u, noconstant), constraints(3)
display _rc

constraint drop _all
