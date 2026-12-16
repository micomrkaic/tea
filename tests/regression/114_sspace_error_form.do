* 114_sspace_error_form
* v1.6.106: sspace for a model written with e. terms (the error form):
* coefficients on the errors, regressors and lags of the dependent
* variable in the observation equation, if and in, constraints that
* hold scalars and products; predict, states smethod(smooth) with
* rmse(); estat ic.  The tables are not shown where their last digits
* could differ between the native and the browser build.
sysuse nile, clear
tsset year

display "=== 1. a local level: the same model as ucm, model(llevel) ==="
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
display %10.4f e(ll) " " e(N) " " e(rank) " " e(k)
matrix b = e(b)
display %8.1f b[1,2]^2 " " %8.1f b[1,4]^2 "   (the two variances)"
scalar ll_err = e(ll)
quietly ucm flow, model(llevel)
display %10.4f e(ll) "   (ucm)"
display abs(ll_err - e(ll)) < 1e-5

display "=== 2. the Hodrick-Prescott filter as a state-space model ==="
* trend with a second difference that is noise, and the ratio of the two
* standard deviations fixed at 40: the smoothed trend is the HP trend
* with smoothing 1600
scalar ratio = 40
constraint 1 [s1]L.s1 = 2
constraint 2 [s1]L.s2 = -1
constraint 3 [s2]L.s1 = 1
constraint 4 [flow]s1 = 1
constraint 5 [flow]e.flow = [s1]e.s1*ratio
quietly sspace (s1 L.s1 L.s2 e.s1, state noconstant) (s2 L.s1, state noconstant) (flow s1 e.flow, noconstant), constraints(1/5)
matrix b = e(b)
display %9.4f b[1,3] " " %9.3f b[1,6] " " %9.4f _se[s1_es1] " " colsof(b)
display %10.4f e(ll)
predict tr, states smethod(smooth) equation(s1) rmse(se)
tsfilter hp cyc = flow, smooth(1600) trend(hptr)
generate double d = abs(tr - hptr)
quietly summarize d
display "largest difference from the HP trend: " (r(max) < 1e-5)
list year tr se in 1/3
list year tr se in 98/100
* the standard error is the same at the two ends
display abs(se[1] - se[100]) < 1e-7
estat ic
matrix S = r(S)
display %10.3f S[1,5] " " %10.3f S[1,6] " " %3.0f S[1,4] " " %3.0f S[1,1]
display %10.3f r(aic) " " %10.3f -2*e(ll) + 2*e(rank)

display "=== 3. the scalar is read when the model is fitted ==="
scalar ratio = 10
quietly sspace (s1 L.s1 L.s2 e.s1, state noconstant) (s2 L.s1, state noconstant) (flow s1 e.flow, noconstant), constraints(1/5)
matrix b = e(b)
display %8.4f b[1,6]/b[1,3]
predict tr10, states smethod(smooth) equation(s1)
tsfilter hp cyc10 = flow, smooth(100) trend(hptr10)
generate double d10 = abs(tr10 - hptr10)
quietly summarize d10
display r(max) < 1e-5

display "=== 4. a regressor, a lag of the dependent variable, if ==="
generate byte dam = year >= 1899
constraint drop _all
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev dam e.flow, noconstant) if year >= 1880, constraints(1 2)
display e(N) " " e(rank)
matrix b = e(b)
display %8.1f b[1,4] " " colsof(b)
predict lv, states smethod(smooth)
count if lv < .
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev L.flow e.flow, noconstant) in 11/90, constraints(1 2)
display e(N) " " e(rank)
matrix b = e(b)
display %7.3f b[1,4]
* a stationary state: an AR(1) with a constant is arima's model
generate double dflow = D.flow
constraint 3 [dflow]u = 1
quietly sspace (u L.u e.u, state noconstant) (dflow u), constraints(3)
matrix b = e(b)
display %7.4f b[1,1] " " %7.2f b[1,2] " " %7.3f b[1,4]
scalar ll1 = e(ll)
display %10.4f ll1 " " e(N) " " e(rank)
quietly arima dflow, ar(1)
display %10.4f e(ll) " " %7.4f _b[ar1]
display abs(ll1 - e(ll)) < 1e-4

display "=== 5. what is refused, and how ==="
constraint drop _all
constraint 1 [lev]L.lev = 1
capture noisily sspace (lev L.lev e.lev, state) (flow lev e.flow, noconstant), constraints(1)
display _rc
capture noisily sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1) covstate(diagonal)
display _rc
capture noisily sspace (lev L.lev e.flow, state noconstant) (flow lev e.flow, noconstant), constraints(1)
display _rc
capture noisily sspace (lev L.lev dam e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1)
display _rc
capture noisily sspace (lev L.lev e.lev, state noconstant) (flow lev nosuch e.flow, noconstant), constraints(1)
display _rc
capture noisily sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant) if mod(year, 2) == 0, constraints(1)
display _rc
* roots on and inside the unit circle together
constraint 2 [cy]L.cy = .5
capture noisily sspace (lev L.lev e.lev, state noconstant) (cy L.cy e.cy, state noconstant) (flow lev cy, noconstant), constraints(1 2)
display _rc
* constraints
constraint 3 [flow]e.flow = [lev]e.lev*[lev]L.lev
capture noisily sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 3)
display _rc
constraint 3 [flow]e.flow = 3/[lev]e.lev
capture noisily sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 3)
display _rc
constraint 3 [flow]e.flow = nosuchscalar
capture noisily sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 3)
display _rc
constraint 3 [lev]L.lev = 2
capture noisily sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 3)
display _rc
* predict
constraint 2 [flow]lev = 1
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2)
capture noisily predict p1, states
display _rc
capture noisily predict p1, states smethod(filter)
display _rc
capture noisily predict p1
display _rc
capture noisily predict p1, states smethod(smooth) equation(nosuch)
display _rc
capture noisily predict p1 p2, states smethod(smooth)
display _rc
capture noisily predict p1 if year > 1900, states smethod(smooth)
display _rc
predict p*, states smethod(smooth) rmse(q*)
describe p1 q1
* the covariance form: if is said not to be there; predict says where the states are
capture noisily sspace (lev L.lev, state) (flow lev, noconstant) if year > 1900, constraints(1) diffuse
display _rc
quietly sspace (lev L.lev, state) (flow lev, noconstant), constraints(1 2) diffuse covstate(diagonal)
display %10.4f e(ll)
quietly estat ic
display %10.3f r(aic) " " r(df)
capture noisily predict p9, states smethod(smooth)
display _rc
* estat
capture noisily estat vif
display _rc
quietly summarize flow
clear
capture noisily estat ic
display _rc
