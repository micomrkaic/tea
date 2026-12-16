* 117_state_constant_arima_gaps
* v1.6.108: a constant in a state equation of sspace (the default, as in
* Stata; noconstant leaves it out); arima with a list of lags that has
* a gap.
sysuse nile, clear
tsset year
display "=== 1. a local level with a drift ==="
* Stata's log likelihood for this model on the Nile is -633.07357 (run 30)
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
quietly sspace (lev L.lev e.lev, state) (flow lev e.flow, noconstant), constraints(1 2)
display %12.5f e(ll) " " e(N) " " e(rank) " " e(k)
matrix b = e(b)
display %8.3f b[1,2] " " %8.2f b[1,3] " " %8.2f b[1,5]
* without the drift
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
display %12.5f e(ll) " " e(rank)
display "=== 2. the drift is in the states that predict gives ==="
quietly sspace (lev L.lev e.lev, state) (flow lev e.flow, noconstant), constraints(1 2)
matrix b = e(b)
predict f, states smethod(filter)
predict p, states
predict s, states smethod(smooth)
* a prediction is the filtered state of the period before, and the drift
display abs(p[50] - (f[49] + b[1,2])) < 1e-8 " " abs(f[100] - s[100]) < 1e-8
display "=== 3. a constant in a stationary state is the mean of the series ==="
generate double d = D.flow
constraint 3 [d]u = 1
quietly sspace (u L.u e.u, state) (d u, noconstant), constraints(3)
matrix b = e(b)
scalar ll1 = e(ll)
display %12.5f ll1 " " %8.5f b[1,1] " " %9.4f b[1,2]/(1 - b[1,1]) " " colsof(b)
quietly sspace (u L.u e.u, state noconstant) (d u), constraints(3)
matrix b = e(b)
display %12.5f e(ll) " " %8.5f b[1,1] " " %9.4f b[1,4]
display abs(ll1 - e(ll)) < 1e-6
* and with a level beside it: roots of both kinds, and a constant in each equation
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [flow]u = 1
constraint 4 [u]_cons = 0
quietly sspace (lev L.lev e.lev, state) (u L.u e.u, state) (flow lev u, noconstant), constraints(1/4)
display %12.4f e(ll) " " e(rank)
display "=== 4. arima with a gap in the list of lags ==="
* ar(1 3): an AR(3) whose second coefficient is 0.  The same model written
* as a state space has the same likelihood and the same coefficients.
sysuse nile, clear
tsset year
quietly arima flow, ar(1 3)
scalar ll1 = e(ll)
display %12.5f ll1 " " e(rank) " " %8.5f _b[ar1] " " %8.5f _b[ar3] " " %9.3f _b[_cons]
display _b[ARMA:L3.ar] == _b[ar3]
capture noisily display _b[ar2]
predict f, xb
display abs(f[50] - (_b[_cons] + _b[ar1]*(flow[49] - _b[_cons]) + _b[ar3]*(flow[47] - _b[_cons]))) < 1e-8
constraint drop _all
constraint 1 [u2]L.u1 = 1
constraint 2 [u3]L.u2 = 1
constraint 3 [flow]u1 = 1
quietly sspace (u1 L.u1 L.u3 e.u1, state noconstant) (u2 L.u1, state noconstant) (u3 L.u2, state noconstant) (flow u1), constraints(1/3)
matrix b = e(b)
display %12.5f e(ll) " " %8.5f b[1,1] " " %8.5f b[1,2] " " %9.3f b[1,7]
display abs(ll1 - e(ll)) < 1e-6
* ma(1 3); the likelihood at these estimates is that of the covariance
* matrix of the series, computed apart (numpy): -643.62271
quietly arima flow, ma(1 3)
display %12.5f e(ll) " " e(rank) " " %8.5f _b[ma1] " " %8.5f _b[ma3]
quietly arima flow, ar(2) ma(1 4)
display e(rank) " " %8.4f _b[ar2] " " %8.4f _b[ma1] " " %8.4f _b[ma4]
quietly arima flow, ar(1/3)
display e(rank) " " (e(ll) >= ll1)
capture noisily arima flow, ar(1 3) sarima(1 0 0 4)
display _rc
capture noisily arima flow, ar(0 2)
display _rc
