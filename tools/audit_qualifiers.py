#!/usr/bin/env python3
"""audit_qualifiers.py - no command may silently ignore a qualifier.

A tea command line can carry `if exp`, `in range`, a `[weight=exp]` and a
`by varlist:` prefix.  A command that accepts one of these and then runs as
if it were not there prints an answer to a question nobody asked.  This
script runs each command below with and without each qualifier and
compares everything the run printed (plus a summary of the data it left
behind, and the graph it drew, if it drew one):

    output changed        the qualifier was honoured            ok
    a note or a warning   the run says what it did with it      ok
    command refused       return code not zero                  ok
    output identical      the qualifier was ignored             FAIL

Usage:  python3 tools/audit_qualifiers.py [path/to/tea]     (make qual-test)

The check is behavioural and knows nothing about the source, so a new
command is covered as soon as a line for it is added to one of the lists.
A command the binary does not have (the decaf build has no estimators) is
skipped.
"""
import os, subprocess, sys, tempfile

TEA = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./tea")

PANEL = ("sysuse grunfeld, clear\nquietly xtset firm year\n"
         "quietly gen w = 1 + mod(_n,3)\nquietly gen hi = invest > 100\n"
         "quietly gen s = string(firm)\nquietly gen cnt = round(invest/50)\n")
SERIES = ("sysuse airline, clear\nquietly gen t = _n\nquietly tsset t\n"
          "quietly gen w = 1 + mod(_n,3)\nquietly gen lp = ln(passengers)\n")
AFTER = "\nsummarize\ncount\ndescribe\n"

# (setup, command).  Estimation and reporting.
REPORT = [
    (PANEL, "regress invest value capital"),
    (PANEL, "ivregress 2sls invest (value = capital)"),
    (PANEL, "logit hi value capital"),
    (PANEL, "probit hi value capital"),
    (PANEL, "poisson cnt value capital"),
    (PANEL, "areg invest value capital, absorb(firm)"),
    (PANEL, "xtreg invest value capital, fe"),
    (PANEL, "xtreg invest value capital, re"),
    (PANEL, "xtreg invest value capital, be"),
    (PANEL, "xtivreg invest (value = capital), fe"),
    (PANEL, "xtabond invest value, noconstant"),
    (PANEL, "correlate invest value capital"),
    (PANEL, "pwcorr invest value capital"),
    (PANEL, "summarize invest value"),
    (PANEL, "summarize invest, detail"),
    (PANEL, "tabulate firm"),
    (PANEL, "tabulate firm hi"),
    (PANEL, "tabstat invest value, statistics(mean sd n)"),
    (PANEL, "ttest invest == 145"),
    (PANEL, "ttest invest, by(hi)"),
    (PANEL, "count"),
    (PANEL, "levelsof firm"),
    (PANEL, "codebook invest"),
    (PANEL, "xtdescribe"),
    (PANEL, "describe"),
    (PANEL, "list invest value"),
    (PANEL, "scatter invest value"),
    (PANEL, "line invest year"),
    (PANEL, "histogram invest"),
    (PANEL, "twoway scatter invest value"),
    (PANEL, "twoway (scatter invest value) (lfit invest value)"),
    (PANEL, "scatter invest value || lfit invest value"),
    (SERIES, "tsline lp"),
    (PANEL, "kdensity invest"),
    (PANEL, "twoway (histogram invest) (kdensity invest)"),
    (PANEL, "scatter invest value, by(hi)"),
    (PANEL, "graph bar invest, over(hi)"),
    (PANEL, "twoway (rarea invest value year)"),
    (PANEL, "twoway (line invest year) (scatter value year, yaxis(2))"),
    (SERIES, "arima lp, arima(1,1,0)"),
    (SERIES, "newey lp t, lag(2)"),
    (SERIES, "dfuller lp"),
    (SERIES, "pperron lp"),
    (SERIES, "var lp t, lags(1)"),
    (SERIES, "ucm lp, model(llevel)"),
    (SERIES, "tsfilter hp c = lp"),
    (SERIES, "regress lp t"),
    (SERIES + "constraint 1 [lev]L.lev = 1\nconstraint 2 [lp]lev = 1\n",
     "sspace (lev L.lev e.lev, state noconstant) (lp lev e.lp, noconstant), constraints(1 2)"),
]

# Commands that change the data (all on PANEL); judged by what is left.
DATA = [
    "generate z = invest*2", "replace invest = 0", "egen m = mean(invest)",
    "egen tot = total(invest), by(firm)", "drop", "keep", "recode hi (1=5)",
    "destring s, replace", "tostring year, replace",
    "collapse (mean) invest value, by(firm)", "collapse (sum) invest",
    "format invest %9.2f", "sort invest", "gsort -invest", "encode s, gen(s2)",
    "save o.dta, replace", "export delimited using o.csv, replace",
    "export excel using o.xlsx, replace",
    "order capital", "rename invest inv", "xtset firm year", "compress",
    "isid firm year", "pctile pq = invest, nquantiles(4)",
]
# After `regress invest value capital`.
POST = ["predict yhat", "test value", "margins, dydx(value)", "estimates store a"]

# by firm: on data sorted by firm year.
BY = [
    "generate z = _n", "replace invest = _N", "egen m = mean(invest)",
    "egen r = rank(invest)", "egen t = total(invest)", "summarize invest",
    "summarize invest, detail", "drop if _n==1", "keep if _n<=2",
    "list invest in 1/3", "count", "count if invest>100", "tabulate hi",
    "tabstat invest, statistics(mean)", "regress invest value",
    "correlate invest value", "ttest invest == 100", "collapse (mean) invest",
    "logit hi value", "poisson cnt value", "areg invest value, absorb(year)",
    "ivregress 2sls invest (value = capital)", "pwcorr invest value",
    "codebook invest", "describe", "recode hi (1=5)", "scatter invest value",
    "histogram invest", "sort year", "egen g = group(year)",
    "egen tg = tag(year)", "xtreg invest value, fe", "xtdescribe",
    "export delimited using o.csv, replace", "save o.dta, replace",
    "display 1", "local a 1", "assert _n >= 1",
]

QUALS = [("if", "if _n > 60"), ("in", "in 61/l"),
         ("aweight", "[aweight=w]"), ("fweight", "[fweight=w]")]


def word(cmd):
    """the command word of a line: up to the first space or comma"""
    return cmd.replace(",", " ").split()[0]


def run(text):
    for f in ("o.dta", "o.csv", "o.xlsx", "tea_graph.svg"):
        if os.path.exists(f):
            os.remove(f)
    with open("a.do", "w") as fh:
        fh.write(text)
    r = subprocess.run([TEA, "a.do"], capture_output=True, text=True, timeout=300)
    # What the run said on the error stream counts too.  Where Stata itself
    # takes a qualifier and does nothing with it (a weight on a line), tea
    # takes it and says so in a note: that is not silence, and there is
    # no list of exceptions here.
    out = r.stdout + r.stderr
    # a graph command prints one line whatever it drew: the graph is its output
    if os.path.exists("tea_graph.svg"):
        with open("tea_graph.svg") as fh:
            out += fh.read()
    return r.returncode, out


def with_qual(cmd, q):
    if "," in cmd:
        head, tail = cmd.split(",", 1)
        return head.rstrip() + " " + q + "," + tail
    return cmd + " " + q


def known_commands():
    _, out = run("help _names\n")
    return set(out.split())


def main():
    if not os.access(TEA, os.X_OK):
        sys.exit("audit_qualifiers: %s is not an executable" % TEA)
    os.chdir(tempfile.mkdtemp(prefix="tea_qual_"))
    have = known_commands()
    ignored, checked, skipped = [], 0, 0

    def judge(label, base_text, test_text):
        nonlocal checked
        rc0, out0 = run(base_text)
        if rc0 != 0:
            sys.exit("audit_qualifiers: the plain form of `%s` fails (rc=%d); "
                     "fix the list" % (label, rc0))
        rc, out = run(test_text)
        checked += 1
        return rc == 0 and out == out0

    for setup, cmd in REPORT:
        if word(cmd) not in have:
            skipped += 1
            continue
        series = setup is SERIES
        for name, q in QUALS:
            if name == "if" and series:
                q = "if t > 60"
            if judge(cmd, setup + cmd + AFTER, setup + with_qual(cmd, q) + AFTER):
                ignored.append("%-8s %s" % (name, cmd))
    for pre, cmds in (("", DATA), ("quietly regress invest value capital\n", POST)):
        for cmd in cmds:
            if word(cmd) not in have or (pre and "regress" not in have):
                skipped += 1
                continue
            for name, q in QUALS:
                if judge(cmd, PANEL + pre + cmd + AFTER,
                         PANEL + pre + with_qual(cmd, q) + AFTER):
                    ignored.append("%-8s %s" % (name, cmd))
    own = {"display", "local", "assert"}
    for cmd in BY:
        if word(cmd) not in have and word(cmd) not in own:
            skipped += 1
            continue
        base = PANEL + "sort firm year\n"
        if judge(cmd, base + cmd + AFTER, base + "by firm: " + cmd + AFTER):
            ignored.append("%-8s %s" % ("by:", cmd))

    if ignored:
        print("qualifiers ignored (%d):" % len(ignored))
        for line in ignored:
            print("  " + line)
        print("qualifier audit: FAIL")
        sys.exit(1)
    print("qualifier audit: PASS (%d checks, %d commands not in this build)"
          % (checked, skipped))


if __name__ == "__main__":
    main()
