* 116_sspace_mixed_roots
* v1.6.107: sspace in the error form with roots on the unit circle and
* roots inside it together (a partly diffuse start); predict, states
* with smethod(onestep), the default, and smethod(filter); if and in on
* that predict.  v1.6.106 refused each of them.
sysuse nile, clear
tsset year
display "=== 1. a level that moves by a stationary AR(1): arima(1,1,0) without a constant ==="
* the likelihood of the levels with a diffuse level is that of the
* differences, and one diffuse observation: -ln(2 pi)/2
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [lev]L.u = 1
constraint 3 [flow]lev = 1
quietly sspace (lev L.lev L.u, state noconstant) (u L.u e.u, state noconstant) (flow lev, noconstant), constraints(1/3)
scalar ll1 = e(ll)
matrix b = e(b)
display %12.5f ll1 " " e(N) " " e(rank) " " %8.5f b[1,3] " " %9.3f b[1,4]
generate double dflow = D.flow
quietly arima dflow, ar(1) noconstant
display %12.5f e(ll) - .5*ln(2*_pi) " " %8.5f _b[ar1] " " %9.3f e(sigma)
display abs(ll1 - (e(ll) - .5*ln(2*_pi))) < 1e-5

display "=== 2. a local level and a stationary AR(1) beside it ==="
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [flow]u = 1
quietly sspace (lev L.lev e.lev, state noconstant) (u L.u e.u, state noconstant) (flow lev u, noconstant), constraints(1/3)
display %11.4f e(ll) " " e(rank)
matrix b = e(b)
display %8.3f b[1,2] " " %7.4f b[1,3] " " %8.3f b[1,4]
predict a b, states smethod(smooth) rmse(ra rb)
generate double d = abs(flow - a - b)
quietly summarize d
display "the two states add up to the series: " (r(max) < 1e-8)
* while a state is diffuse as a period begins, onestep and filter leave
* every state of that period missing, as Stata does (run 31)
predict a1 b1, states rmse(ra1 rb1)
display (a1[1] >= .) " " (b1[1] >= .) " " (ra1[1] >= .) " " (rb1[1] >= .) " " (a1[2] < .) " " (rb1[2] < .)
* with every state diffuse the likelihood is another
quietly sspace (lev L.lev e.lev, state noconstant) (u L.u e.u, state noconstant) (flow lev u, noconstant), constraints(1/3) diffuse
display %11.4f e(ll)

display "=== 3. predict: onestep, filter, smooth ==="
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
predict p1, states rmse(r1)
predict p2, states smethod(filter) rmse(r2)
predict p3, states smethod(smooth) rmse(r3)
* (two decimals: the seventh digit of an estimate differs between the
* native and the browser build)
format p1 r1 p2 r2 p3 r3 %9.2f
list year flow p1 r1 p2 r2 p3 r3 in 1/3
list year flow p1 r1 p2 r2 p3 r3 in 99/100
* a random walk: the prediction for a period is the filtered state of the one before;
* at the last period filtered and smoothed are one
display abs(p1[51] - p2[50]) < 1e-8 " " abs(p2[100] - p3[100]) < 1e-8 " " abs(r2[100] - r3[100]) < 1e-8
display abs(r1[51]^2 - r2[50]^2 - _b[lev_elev]^2) < 1e-6
predict q1 if year > 1900, states smethod(sm)
count if q1 < .
predict q2 in 1/10, states smethod(one)
count if q2 < .
capture noisily predict q3, states smethod(x)
display _rc
capture noisily predict q3 if year > "a", states
display _rc
display "=== 4. format with several variables ==="
* (format x y %9.2f gave x the "format" y and left y alone, without a word)
sysuse grunfeld, clear
format invest value %9.1f
list invest value in 1/2
format %12.3f inv* cap*
list invest capital in 1/1
capture noisily format invest value
display _rc
capture noisily format invest %9.1f %9.2f
display _rc
capture noisily format nosuch %9.1f
display _rc
