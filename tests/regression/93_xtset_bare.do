* a bare xtset or tsset reports the settings; with nothing set it is an
* error (it printed nothing and returned 0 before v1.6.76)
clear
set obs 4
gen id = ceil(_n/2)
gen t = mod(_n-1,2) + 1
capture noisily xtset
display "bare xtset, nothing set: rc = " _rc
capture noisily tsset
display "bare tsset, nothing set: rc = " _rc
xtset id t
xtset
tsset
capture xtset
display "bare xtset, panel set: rc = " _rc
tsset t
tsset
