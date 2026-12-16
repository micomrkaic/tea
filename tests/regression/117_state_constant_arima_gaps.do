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
