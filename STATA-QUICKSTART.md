# tea for Stata users — a five-minute quick start

*You already know how to use this program.  This document proves it.*

`tea` (tiny econometric assistant) is a free, open-source (GPLv3),
single-binary program that covers the slice of Stata applied economists
use daily — import, clean, `generate`, `reshape`, `regress`, `xtreg`,
`ivregress`, `logit`, `poisson`, `arima`, `var`, publication tables,
plots — with syntax inspired by Stata's and the same conventions for
missing values, `by:`, and time-series operators.  It runs on Linux and macOS — in a terminal or as a desktop
app — and **in any web browser with nothing installed**.  It ships with seven serious practice datasets embedded in
the binary, including the complete IMF World Economic Outlook database.

No license server.  No installation on locked-down machines.  No
telemetry — in the browser edition, your data never leaves the tab.

## Sixty seconds, zero installation

Open **<https://micomrkaic.github.io/tea/>** and type:

```stata
sysuse weo
keep if aggregate==0
xtset iso year
xtreg ngdp_rpch ggxwdg_ngdp if year<=2025, fe
```

That is the complete October-2026 World Economic Outlook — 197 economies,
145 indicators — and a growth-on-debt fixed-effects regression across
193 of them.  The output is a table you can read at a glance:

```
Panel regression, fixed effects (within)        Observations      =       5841
Panel variable: iso                             Number of panels  =        193

R-squared:                                      Obs per panel:
     Within  = 0.0104                           min               =         14
     Between = 0.0066                           avg               =       30.3
     Overall = 0.0085                           max               =         46

                                                F(1, 5647)        =      59.62
corr(u_i, Xb) = -0.1329                         p-value (F)       =     0.0000

------------------------------------------------------------------------------
   ngdp_rpch |   Estimate  Std. error      t p-value   lower 95%   upper 95%
-------------+----------------------------------------------------------------
 ggxwdg_ngdp |  -.0187255   .00242508   -7.72 0.000    -.0234795   -.0139714
-------------+----------------------------------------------------------------
     sigma_u |    1.68721   
     sigma_e |    5.63526   
         rho |   .0822668   (share of variance from the panel effects u_i)
------------------------------------------------------------------------------
Test that the panel effects are jointly zero:  F(192, 5647) = 3.68,  p = 0.0000
```

Add `scatter pcpipch lur if year==2024` and a publication-grade vector
plot appears beside the terminal.  Total elapsed time: about a minute,
none of it spent on IT tickets.

## Your muscle memory transfers

These are typed the way your fingers already type them:

```stata
generate lgdp = ln(gdp)
replace  lgdp = . if gdp <= 0
egen     mgdp = mean(gdp), by(country)
bysort country (year): gen g = gdp/gdp[_n-1] - 1
keep if year >= 2000 & !missing(gdp)
sort country year
reshape long gdp, i(country) j(year)
merge 1:1 id using other.dta
tsset year
xtset country year
regress y L.x D2.z i.region c.x#i.region [aw=pop], cluster(country)
ivregress 2sls y (x = z1 z2) w
logit employed education experience
poisson visits chronic income
arima y, arima(1 0 1)
var dy dx, lags(1/2)
twoway (scatter y x) (line yhat x, sort)
predict yhat
estimates store m1
estimates table m1 m2, se
estout m1 m2 using results.tex
display _b[x] " (" _se[x] ")"
foreach v in gdp inflation unemp {
    quietly summarize `v'
    display "`v': " r(mean)
}
```

tea follows Stata's documented conventions where they matter most:

- **Missing values** follow Stata's algebra — including the
  classic footgun that `if x > 5` *includes* missing, because missing
  sorts above every number.  Your defensive habits (`& !missing(x)`)
  carry over.
- **`by:`** errors on unsorted data, as in Stata; `bysort`
  sorts first; `by g (s):` groups by `g` sorting within by `s`.
- **Time-series operators** `L. F. D. S.` are gap-aware against the
  declared panel, not row-shifts.
- **Factor variables** `i.` `c.` `#` `##` expand in estimation
  varlists with Stata's coefficient naming.
- Weights (`fw aw pw iw`), `robust`, `cluster()`, `if`/`in` — all where
  you expect them.

## Batteries included: `sysuse` with real data

```
. sysuse dir
  grunfeld  Grunfeld (1958) investment panel: 10 US firms x 1935-1954 (xtreg, hausman)
  airline   Box-Jenkins airline passengers, monthly 1949-1960 (tsset, arima)
  nile      Nile annual flow at Aswan 1871-1970 - the Durbin-Koopman example (ucm)
  longley   Longley (1967) US macro, 16 obs: famously ill-conditioned (regress)
  nmes1988  Deb-Trivedi (1997) medical care demand, 4406 persons 66+ (poisson, logit)
  pwt       Penn World Table 10.0 sample: 22 countries x 1950-2019, CC BY 4.0 (growth)
  weo       IMF World Economic Outlook, October 2026: 197 countries + 13 aggregates, 145 indicators
```

The datasets live *inside* the binary — email one file to a colleague
and they have the program *and* the data.  They are chosen so the
classics reproduce:

```stata
sysuse grunfeld
xtset firm year
quietly xtreg invest value capital, fe
estimates store fe
quietly xtreg invest value capital, re
estimates store re
hausman
```

```
Hausman specification test: fixed effects against random effects

             |         fe            re         fe - re       s.e. of
             |   (within)         (GLS)      difference    difference
-------------+----------------------------------------------------------------
       value |    .110124       .109785      .000338967     .00549325
     capital |    .310065       .308146       .00191976     .00247942
------------------------------------------------------------------------------
fe stays consistent when the panel effects are correlated with the regressors.
re is efficient when they are not, and inconsistent when they are.

Null hypothesis: fe and re differ only by sampling error (re is adequate).

    chi2(2) = d' [V_fe - V_re]^(-1) d,   d = fe - re
            =     2.07
    p-value =   0.3551
```

Those are the textbook Grunfeld numbers, to the digit.  `longley`
reproduces the certified solution of the famously ill-conditioned
regression; `nmes1988` is real health-economics microdata for count
and binary models; the WEO's World and regional aggregates are one
`keep if aggregate==1` away.

## Three things tea gives you

1. **A browser edition.**  The same program compiled to WebAssembly:
   same commands, same estimators, same data, and output that matches
   the native build byte for byte.  Send a colleague a link instead of
   an installation guide.  Uploaded `.dta`/`.csv` files stay in the
   tab — there is no server.
2. **Reproducibility by construction.**  tea is engineered to print
   *byte-identical* output across machines, CPUs, and BLAS libraries
   (degenerate-case zeros are handled deterministically), and every
   release is checked by running the entire regression suite on two
   very different numerical stacks: gcc + OpenBLAS natively and
   clang + reference BLAS in WebAssembly.  Referee asks "does this
   replicate?" — the answer is `diff`.
3. **A single 5 MB binary of free software.**  GPLv3: no license file,
   no seat count, no expiry, readable source on GitHub.

## Honesty section: what tea is not

tea is a deliberately small tool, not a Stata replacement.  It has no
`mixed`, no general `gmm` (only Arellano–Bond via `xtabond`), no
`tobit`/`qreg`/ordered or multinomial models, no Bayesian suite, no
survey (`svy:`) machinery, no matrix language (`mata`), no `program
define` or ado-files, and — today — no `append` and no `while`.
`merge m:m` is refused on purpose.  The full differences list ships as
`COMPATIBILITY.md`.  For anything outside scope, the escape hatch is
built in:

```stata
export delimited handoff.csv
shell python3 analyze.py handoff.csv
```

If your day is 80% data-prep and standard estimators — which is most
applied days — tea covers it.  For the other 20%, it hands off cleanly.

## Getting it

- **Try now, install nothing:** <https://micomrkaic.github.io/tea/>
- **Native binary:**

  ```
  git clone https://github.com/micomrkaic/tea
  cd tea && make && make test     # every test must pass
  make install                    # ~/.local/bin, no sudo; then: man tea
  ```

- **Desktop app:** `make gui` builds `tea-qt` (Qt6) — console, data
  browser, do-file editor and plots in one window.
- **Data management only:** `make decaf` builds `tea-decaf`, the same
  program with the estimation tier compiled out; it also runs in the
  browser at <https://micomrkaic.github.io/tea/decaf/>.
- **Manual:** `tea-manual.pdf` — the full command and function
  reference, generated from the program itself so it cannot drift from
  the implementation.

Found a bug, or a missing feature you cannot live without?  Open an
issue — this project moves fast, and field reports drive it.

*tea is an independent open-source project by Mico Mrkaic, not
affiliated with, endorsed by, or sponsored by StataCorp LLC.  Stata is
a registered trademark of StataCorp LLC, used here only to describe
what tea is modelled on; tea contains no StataCorp code or
documentation and is not certified as compatible with any Stata
release.  tea comes with no warranty (GPLv3).  Bundled datasets retain
their original licenses and citations (`data/SOURCES.md`).  WEO data —
Source: International Monetary Fund, World Economic Outlook Database,
October 2026, <https://data.imf.org/Datasets/WEO>; reshaped and rounded
for bundling; its inclusion does not imply IMF endorsement.*
