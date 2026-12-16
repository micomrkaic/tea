#!/usr/bin/env python3
"""pins.py - compare the PIN lines of two logs of tools/compare/compare.do.

    python3 tools/compare/pins.py tea.log compare.log [--tol 1e-7] [--all]
                                                      [--subset] [--plain]

A PIN line is `PIN <name> <value>`.  The first log is taken to be tea's,
the second the reference (Stata's).  Two values agree when both are
missing, or when they differ by at most tol * max(1, |a|, |b|).

The report has four parts: pins that differ, pins only tea printed, pins
only the reference printed, and a count of the ones that agree (listed in
full with --all).  The exit code is 1 if anything differs or is missing
on one side, else 0.

A reference line may end in `tol=1e-3` to give that pin its own tolerance.
stata19.pins uses this for the ARIMA estimates, where the two programs'
optimizers stop a few parts in 100,000 apart.

With --subset the reference may hold fewer pins than tea prints: pins
only in tea's log are counted but are not a failure.  `make compare-test`
uses this against tools/compare/stata19.pins, the results confirmed in
Stata so far.

A pin may carry several values (`PIN name 76 722.02 .1298`).  They are
compared one by one, each with the tolerance; until v1.6.105 such a pin
was compared as text, so two logs that printed the same numbers to
sixteen digits agreed and two that differed in the tenth did not.

With --plain the two logs need not be logs of compare.do: the warnings
about its last pin and about the version of tea are left out.  Any
do-file that prints PIN lines can be compared this way.

The default tolerance is 1e-7.  Until v1.6.80 tea kept its stored
results to ten significant digits, and the values in stata19.pins were
recorded then; from v1.6.81 it keeps the double, so two raw logs can be
compared more closely (--tol 1e-10).
"""
import math
import re
import sys

PIN = re.compile(r"^PIN\s+(\S+)\s*(.*?)\s*$")
TOL = re.compile(r"\s+tol=(\S+)$")


def read(path, tols=None):
    pins, order = {}, []
    with open(path, errors="replace") as fh:
        for raw in fh:
            m = PIN.match(raw.rstrip("\n"))
            if not m:
                continue
            name, text = m.group(1), m.group(2)
            t = TOL.search(text)
            if t:
                text = text[:t.start()]
                if tols is not None:
                    tols[name] = float(t.group(1))
            if name not in pins:
                order.append(name)
            pins[name] = text            # a repeated pin: the last one counts
    return pins, order


def number(text):
    """float, None for a missing value, or the text itself if neither"""
    t = text.strip()
    if t == "" or re.fullmatch(r"\.[a-z]?", t):
        return None
    if re.fullmatch(r"0[01]+", t):       # 010: which of three variables is omitted
        return t
    try:
        return float(t.replace(",", ""))
    except ValueError:
        return t


def agree(a, b, tol):
    if a is None or b is None:
        return a is None and b is None
    if isinstance(a, str) and isinstance(b, str):
        # several values on one pin: each against its counterpart
        ta, tb = a.split(), b.split()
        if len(ta) > 1 and len(ta) == len(tb):
            return all(agree(number(x), number(y), tol) for x, y in zip(ta, tb))
        return a == b
    if isinstance(a, str) or isinstance(b, str):
        return a == b
    if math.isnan(a) or math.isnan(b):
        return math.isnan(a) and math.isnan(b)
    return abs(a - b) <= tol * max(1.0, abs(a), abs(b))


def show(v):
    if v is None:
        return "."
    if isinstance(v, str):
        return v
    return "%.10g" % v


def stale(path):
    """A warning if the log was written by a tea other than the one this
    script sits next to (the binary on the PATH was not the one just
    built), else None."""
    import os
    vfile = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "VERSION")
    try:
        want = open(vfile).read().strip()
    except OSError:
        return None
    got = None
    with open(path, errors="replace") as fh:
        for raw in fh:
            m = re.match(r"^TEAVERSION\s*(\S*)", raw)
            if m:
                got = m.group(1)
                break
    if got is None:
        return ("WARNING: %s does not say which tea wrote it (a tea older than 1.6.73?); "
                "this checkout is %s.  Check `which tea` and `tea --version`." % (path, want))
    if got != want:
        return ("WARNING: %s was written by tea %s, but this checkout is %s: the tea on the "
                "PATH is not the one just built.  Check `which tea`." % (path, got or "?", want))
    return None


def today(path):
    """The text of the log's CURRENTDATE line (c(current_date) in brackets),
    or None."""
    try:
        with open(path, errors="replace") as fh:
            for raw in fh:
                m = re.match(r"^CURRENTDATE \[(.*)\]\s*$", raw)
                if m:
                    return m.group(1)
    except OSError:
        pass
    return None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    tol, want_all = 1e-7, "--all" in sys.argv
    subset = "--subset" in sys.argv
    plain = "--plain" in sys.argv
    if "--tol" in sys.argv:
        tol = float(sys.argv[sys.argv.index("--tol") + 1])
        args = [a for a in args if a != sys.argv[sys.argv.index("--tol") + 1]]
    if len(args) != 2:
        sys.exit(__doc__)
    own = {}
    tea, tea_order = read(args[0])
    ref, ref_order = read(args[1], own)
    # compare.do ends with `PIN z.done 1'.  A log without it stopped early:
    # every pin after the stop is missing, which the lists below show only
    # as "only in" the other log.
    if "z.done" not in tea and not plain:
        print("WARNING: %s did not reach the end of compare.do (no `PIN z.done'): "
              "tea stopped part way.  Look at the end of that log." % args[0])
        print()
    if "z.done" not in ref and not subset and not plain:
        print("WARNING: %s did not reach the end of compare.do (no `PIN z.done'): "
              "the reference run stopped part way, at an error.  Look at the end of that log; "
              "the pins after that point are missing from it." % args[1])
        print()
    warn = None if plain else stale(args[0])
    if warn:
        print(warn)
    if not tea:
        sys.exit("pins: no PIN lines in %s" % args[0])
    if not ref:
        sys.exit("pins: no PIN lines in %s" % args[1])

    differ, same = [], []
    for name in tea_order:
        if name not in ref:
            continue
        a, b = number(tea[name]), number(ref[name])
        (same if agree(a, b, own.get(name, tol)) else differ).append((name, a, b))
    only_tea = [n for n in tea_order if n not in ref]
    only_ref = [n for n in ref_order if n not in tea]

    width = max([len(n) for n in tea_order + ref_order] + [4])
    if differ:
        print("DIFFERENT (%d)" % len(differ))
        print("  %-*s  %18s  %18s  %10s" % (width, "pin", "tea", "reference", "rel. diff"))
        for name, a, b in differ:
            rel = ""
            if isinstance(a, float) and isinstance(b, float) and max(abs(a), abs(b)) > 0:
                rel = "%.2e" % (abs(a - b) / max(abs(a), abs(b)))
            print("  %-*s  %18s  %18s  %10s" % (width, name, show(a), show(b), rel))
        print()
    if only_tea and not subset:
        print("ONLY IN TEA'S LOG (%d)" % len(only_tea))
        for n in only_tea:
            print("  %-*s  %18s" % (width, n, tea[n]))
        print()
    if only_ref:
        print("ONLY IN THE REFERENCE LOG (%d)" % len(only_ref))
        for n in only_ref:
            print("  %-*s  %18s" % (width, n, ref[n]))
        print()
    if want_all and same:
        print("SAME (%d)" % len(same))
        for name, a, b in same:
            print("  %-*s  %18s  %18s" % (width, name, show(a), show(b)))
        print()
    blocks = {}
    for name, _, _ in same:
        blocks.setdefault(name.split(".")[0], [0, 0])[0] += 1
    for name, _, _ in differ:
        blocks.setdefault(name.split(".")[0], [0, 0])[1] += 1
    print("by block:  " + "   ".join("%s %d/%d" % (k, v[0], v[0] + v[1])
                                      for k, v in sorted(blocks.items())))
    print("pins: %d agree, %d differ, %d only in tea, %d only in the reference (tolerance %g)"
          % (len(same), len(differ), len(only_tea), len(only_ref), tol))
    d1, d2 = today(args[0]), today(args[1])
    if d1 is not None and d2 is not None:
        if d1 == d2:
            print("c(current_date): [%s] in both logs" % d1)
        else:
            print("NOTE: c(current_date) is [%s] in %s and [%s] in %s "
                  "(a difference, unless the logs were written on different days)"
                  % (d1, args[0], d2, args[1]))
    if warn:
        print(warn)
    sys.exit(1 if differ or only_ref or (only_tea and not subset) else 0)


if __name__ == "__main__":
    main()
