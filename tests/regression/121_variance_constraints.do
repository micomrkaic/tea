* v1.6.112: constraints on the variances of sspace's covariance form,
* under Stata's names: one fixed at a number, two tied by a ratio.
sysuse nile, clear
tsset year
constraint 1 [lev]L.lev = 1
constraint 2 [flow]lev = 1
constraint 3 [/state]var(lev) = 1444
constraint 4 [/observable]var(flow) = 15129
constraint 5 [/state]var(lev) = 0.1*[/observable]var(flow)
display "=== 1. a variance fixed at a number ==="
quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 3) covstate(diagonal)
scalar ll = e(ll)
scalar vo = _b[/observable:var(flow)]
display "fixed: " _b[/state:var(lev)] "  its standard error: " _se[/state:var(lev)] "  estimated: " e(rank)
* the same model in the error form: the coefficient of e.lev is 38
constraint 6 [lev]e.lev = 38
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2 6)
display "the error form with e.lev at 38: " (abs(ll - e(ll)) < 1e-5) " " (abs(vo/[flow]e.flow^2 - 1) < 1e-3)
display "=== 2. two variances tied by a ratio ==="
quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 5) covstate(diagonal)
scalar ll = e(ll)
display "the ratio holds: " (abs(_b[/state:var(lev)]/_b[/observable:var(flow)] - 0.1) < 1e-12) "  estimated: " e(rank) "  both have a standard error: " (_se[/state:var(lev)] > 0) " " (_se[/observable:var(flow)] > 0)
constraint 7 [lev]e.lev = 0.31622776601683794*[flow]e.flow
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2 7)
display "the error form with the same ratio: " (abs(ll - e(ll)) < 1e-5)
display "=== 3. together ==="
* fixed and tied: the other is fixed too
sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 3 5) covstate(diagonal) smstates(sm)
display "estimated: " e(rank) "  var(flow): " _b[/observable:var(flow)]
* every parameter fixed: the filter runs (Stata returns 3200, as in the error form)
quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 3 4) covstate(diagonal)
scalar ll = e(ll)
constraint 8 [flow]e.flow = 123
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1 2 6 8)
display "both fixed, the two forms: " (abs(ll - e(ll)) < 1e-8)
* said twice is said once
constraint 9 [/observable]var(flow) = 10*[/state]var(lev)
quietly sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 5 9) covstate(diagonal)
display "the same ratio twice: " e(rank)
display "=== 4. what is refused ==="
constraint 10 [/state]var(lev) = 1500
capture noisily sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 3 10) covstate(diagonal)
display _rc
constraint 11 [/state]var(lev) = 0
capture noisily sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 11) covstate(diagonal)
display _rc
constraint 12 [/state]var(lev) = [flow]lev
capture noisily sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 12) covstate(diagonal)
display _rc
constraint 13 [/state]var(lev) = -2*[/observable]var(flow)
capture noisily sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 13) covstate(diagonal)
display _rc
* with covstate(identity) the variance of a state is 1 and not a parameter
capture noisily sspace (lev L.lev, state noconstant) (flow lev, noconstant), constraints(1 2 3)
display _rc
constraint drop _all
