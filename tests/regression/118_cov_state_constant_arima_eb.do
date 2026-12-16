* v1.6.109: e(b) and e(V) of arima with sigma as the last column (Stata
* run 32); a constant in a state equation of sspace's covariance form
* (the default, as in Stata; noconstant leaves it out); the covariance
* form starts as the error form does, diffuse only where the transition
* has a root on the unit circle; a likelihood that cannot be evaluated
* is an error, not a table.
sysuse nile, clear
tsset year
display "=== 1. e(b) and e(V) of arima ==="
quietly arima flow, ar(1 3)
matrix b = e(b)
matrix V = e(V)
display "columns: " colsof(b) " " colsof(V) " " rowsof(V)
display "sigma is the last: " (abs(b[1,4] - e(sigma)) < 1e-10)
display "the others are _b[]: " (abs(b[1,2] - _b[ar1]) < 1e-12) " " (abs(b[1,3] - _b[ar3]) < 1e-12)
display "V's block is _se[]^2: " (abs(sqrt(V[2,2]) - _se[ar1]) < 1e-10)
quietly arima flow, ar(1) vce(oim)
matrix V = e(V)
* for a Gaussian model the standard error of sigma is near sigma/sqrt(2n)
display "se(sigma) near sigma/sqrt(2n): " (abs(sqrt(V[3,3])/(e(sigma)/sqrt(2*e(N))) - 1) < 0.01)
quietly regress flow year
matrix b = e(b)
display "after regress e(b) is its own: " colsof(b)

display "=== 2. a constant in a state equation, covariance form ==="
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
quietly sspace (lev L.lev, state) (flow lev, noconstant), constraints(1 2) covstate(diagonal) smstates(sm)
scalar llc = e(ll)
* (the likelihood is flat in the drift: the third decimal depends on the build)
display "a level with drift: ll " %10.4f e(ll) "  drift near -3.25: " (abs(_b[lev__cons] + 3.25) < 0.05) "  se near 3.51: " (abs(_se[lev__cons] - 3.51) < 0.05)
matrix b = e(b)
display "columns of e(b): " colsof(b)
* the same model in the error form
quietly sspace (lev L.lev e.lev, state) (flow lev e.flow, noconstant), constraints(1 2)
predict s2, states smethod(smooth)
display "same likelihood as the error form: " (abs(llc - e(ll)) < 1e-4)
generate double dsm = abs(sm_lev - s2)
quietly summarize dsm
* (the two forms stop at points a little apart on a flat likelihood: the level within 0.5 of a level near 900)
display "same smoothed level: " (r(max) < 0.5) " over " r(N)
* a stationary state: its constant gives the series its mean
generate double d = D.flow
constraint 3 [d]u = 1
quietly sspace (u L.u, state) (d u, noerror noconstant), constraints(3) covstate(diagonal)
scalar ll1 = e(ll)
quietly sspace (u L.u, state noconstant) (d u, noerror), constraints(3) covstate(diagonal)
display "constant in the state = constant in the observation: " (abs(ll1 - e(ll)) < 1e-4)
quietly sspace (u L.u, state noconstant) (d u, noerror noconstant), constraints(3) covstate(diagonal)
display "noconstant in both is another model: " (e(ll) < ll1 - 0.01)

display "=== 3. the start of the covariance form ==="
* a random walk: diffuse without the option, as in Stata; 1.6.108 printed ll = -1e30 and returned 0
capture noisily quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2) covstate(diagonal)
display "rc " _rc "  ll " %10.4f e(ll) "  var(lev) " %8.1f _b[var_lev]
scalar lla = e(ll)
quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2) covstate(diagonal) diffuse
display "the option diffuse gives the same here: " (abs(lla - e(ll)) < 1e-6)
* a level and a stationary state beside it: the error form's likelihood
constraint 4 [flow]c = 1
quietly sspace (lev L.lev, state noconstant) (c L.c, state noconstant) (flow lev c, noerror noconstant), constraints(1 2 4) covstate(diagonal)
scalar llm = e(ll)
quietly sspace (lev L.lev e.lev, state noconstant) (c L.c e.c, state noconstant) (flow lev c, noconstant), constraints(1 2 4)
display "level + AR(1), both forms: " (abs(llm - e(ll)) < 1e-3)

display "=== 4. no likelihood is an error ==="
constraint 5 [u]L.u = 2
constraint 6 [flow]u = 0
capture noisily sspace (u L.u, state noerror noconstant) (flow u, noerror noconstant), constraints(5 6)
display "rc " _rc
constraint drop _all
