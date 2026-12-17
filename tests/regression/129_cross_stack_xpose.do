* v1.6.120: cross, stack, xpose, on the examples of Stata's manual;
* xtivreg, fe omits what does not vary within the panels; its chi2
* under vce(robust) and F with small (Stata's numbers of run 43).
display "=== 1. cross ==="
clear
input str6 sex
"male"
"female"
end
quietly save /tmp/tea_t129_sex.dta, replace
clear
input agecat
20
30
40
end
cross using /tmp/tea_t129_sex
list
generate id = _n
quietly save /tmp/tea_t129_m.dta, replace
keep agecat
generate str6 sex = "x"
cross using /tmp/tea_t129_sex
display "a variable in both keeps the values in memory: " _N " " sex[1] " " sex[12]
capture noisily cross using /tmp/tea_t129_nosuch
display _rc
capture noisily cross
display _rc
capture noisily cross using /tmp/tea_t129_sex, clear
display _rc
display "=== 2. stack ==="
clear
input a b c d
1 2 3 4
5 6 7 8
end
quietly save /tmp/tea_t129_abcd.dta, replace
stack a b c d, into(e f) clear
list
use /tmp/tea_t129_abcd, clear
stack a b a c, into(a bc) clear
list
use /tmp/tea_t129_abcd, clear
stack a b a c, group(2) clear
list
use /tmp/tea_t129_abcd, clear
stack a b c d, into(e f) clear wide
list
use /tmp/tea_t129_abcd, clear
stack a b a c, into(a bc) clear wide
list
use /tmp/tea_t129_abcd, clear
stack a b c d if a > 1, into(e f) clear
list
use /tmp/tea_t129_abcd, clear
generate str2 s = "xy"
generate str2 t = "zw"
stack a s b t, into(n w) clear
list
use /tmp/tea_t129_abcd, clear
generate str2 s = "xy"
capture noisily stack a b c s, into(e f) clear
display _rc " " _N
* without clear it runs, as in Stata's batch mode (v1.6.121)
capture noisily stack a b c d, into(e f)
display _rc " " _N
use /tmp/tea_t129_abcd, clear
capture noisily stack a b c d, into(e f g) clear
display _rc " " _N
capture noisily stack a b c d, into(e f) group(2) clear
display _rc " " _N
capture noisily stack a b c d, clear
display _rc " " _N
capture noisily stack a b c nosuch, into(e f) clear
display _rc " " _N
capture noisily stack a b c d, group(3) clear
display _rc " " _N
display "=== 3. xpose ==="
clear
input county year1 year2 year3
1 57.2 11.3 19.5
2 12.5 8.2 28.9
3 18 14.2 33.2
end
xpose, clear varname
list
xpose, clear
list
generate str3 s = "abc"
format year1 %12.3f
xpose, clear varname format
list
xpose, clear promote format(%9.2f)
list
capture noisily xpose
display _rc " " _N
capture noisily xpose county, clear
display _rc " " _N
capture noisily xpose, clear format(%9s)
display _rc " " _N
display "=== 4. xtivreg, fe ==="
sysuse grunfeld, clear
quietly xtset firm year
generate byte big = firm <= 5
xtivreg invest capital big (value = L.value), fe
display "ok: " (abs(_b[value] - .25737138) < 1e-7) * (abs(e(sigma_e) - 68.975055) < 1e-5) * (e(df_rz) == 178) * (_b[big] == 0) "   e(b): `: colnames e(b)'"
quietly xtivreg invest capital (value = L.value big), fe
display "an instrument that does not vary: " (abs(_b[value] - .25737138) < 1e-7)
capture noisily xtivreg invest big (value = big), fe
display _rc
quietly regress invest value capital big firm year
drop big
drop if firm == 3 & year > 1945
drop if firm == 7 & year < 1940
quietly xtivreg invest capital (value = L.value L2.value), fe vce(robust)
display "robust ok: " (abs(e(chi2) - 85.717976) < 1e-5) * (e(rank) == 2) * (abs(e(F_f) - 31.396079) < 1e-5) * (abs(e(chi2_p)/2.4354433e-19 - 1) < 1e-6)
xtivreg invest capital (value = L.value L2.value), fe small
display "small ok: " (abs(e(F) - 228.83851) < 1e-4) * (e(df_r) == 154) * (abs(e(F_p)/7.5316350e-47 - 1) < 1e-6) "   chi2: " e(chi2)
quietly xtivreg invest capital (value = L.value L2.value), re small vce(robust)
display "re small robust ok: " (abs(_se[value] - .03070639) < 1e-7) * (abs(e(F) - 66.185910) < 1e-5) * (e(df_r) == 10) * (e(df_rz) == 10) * (abs(e(m_p)/1.7095421e-06 - 1) < 1e-6)
quietly xtivreg invest capital (value = L.value L2.value), fe small vce(robust)
display "fe small robust ok: " (abs(e(F) - 82.21886) < 1e-5) * (e(rank) == 2) * (e(df_r) == 154) * (abs(e(F_p)/5.0840349e-25 - 1) < 1e-6)
erase /tmp/tea_t129_sex.dta
erase /tmp/tea_t129_m.dta
erase /tmp/tea_t129_abcd.dta
