* 84_collapse — statistics, if/in, weights, renamed results, failures.
* Before v1.6.65: (median) and any unknown word gave the mean, if/in were
* ignored, and a weight that was not a plain variable name was ignored.
sysuse grunfeld, clear
gen w = 1 + mod(_n,3)
preserve
collapse (mean) invest (median) med = invest (p25) q1 = invest (p75) q3 = invest (iqr) iqr = invest (sd) sd = invest (count) n = invest (sum) tot = invest (min) lo = invest (max) hi = invest (first) f = value (last) l = value if year >= 1950, by(firm)
list in 1/3
restore
preserve
collapse (mean) invest (sd) sd = invest (sum) tot = invest (count) n = invest (p50) med = invest [fweight=w]
display round(invest[1], 1e-6) " " round(sd[1], 1e-6) " " round(tot[1], 1e-4) " " n[1] " " med[1]
restore
preserve
collapse (mean) invest (sd) sd = invest (sum) tot = invest (count) n = invest (p50) med = invest [aweight=w+0]
display round(invest[1], 1e-6) " " round(sd[1], 1e-6) " " round(tot[1], 1e-4) " " n[1] " " med[1]
restore
preserve
collapse (mean) invest in 1/20
display round(invest[1], 1e-6) "  rows: " _N
restore
* a group with no selected rows leaves no row
preserve
collapse (count) n = invest if firm <= 2, by(firm)
list
restore
* failures leave the data alone
capture noisily collapse (semean) invest
display "unknown statistic rc=" _rc
capture noisily collapse (mean) invest (sd) invest
display "name clash        rc=" _rc
capture noisily collapse (mean) invest nosuch
display "unknown variable  rc=" _rc
count
