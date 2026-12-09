* 83_by_groups — by: counts within the group.
* Before v1.6.65 a subscript under by: reached into the first rows of
* the dataset, egen ignored the by: prefix, and drop/keep ignored it too.
clear
set obs 7
gen id = 1 + (_n > 3) + (_n > 5)
gen x = _n * 10
sort id
by id: gen lagx = x[_n-1]
by id: gen firstx = x[1]
by id: gen lastx = x[_N]
by id: gen growth = x / x[_n-1] - 1 if _n > 1
by id: egen tot = total(x)
bysort id: egen med = median(x)
list
* egen with by() leaves the rows where they were
clear
set obs 6
gen row = _n
gen g = mod(_n, 2)
gen x = _n * 10
egen m = mean(x), by(g)
list
* drop and keep, group by group
clear
set obs 7
gen id = 1 + (_n > 3) + (_n > 5)
gen x = _n * 10
sort id
preserve
by id: keep if _n == 1
list
restore
preserve
by id: drop if _n == _N
list
restore
by id: keep if x > x[1]
list
