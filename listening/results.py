#!/usr/bin/env python3
# openat3 - the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later
"""results.py: the blind test's results, from every file in results/ (one listener's ratings each, as the page gives them).

A listener who rated the hidden original under 90 in more than 15% of the clips is left out, as ITU-R BS.1534 says.
The interval is the 95% one over the listeners' means (Student's t).
"""
import glob, json, os, statistics as st

T = [0, 12.71, 4.30, 3.18, 2.78, 2.57, 2.45, 2.36, 2.31, 2.26, 2.23, 2.20, 2.18, 2.16, 2.14, 2.13, 2.12, 2.11, 2.10, 2.09, 2.09]
KEYS = ["original", "openat3", "reference", "atracdenc", "anchor"]


def kept(ratings):
    return sum(r["original"] < 90 for r in ratings) <= 0.15 * len(ratings)


def summary(values):
    n = len(values)
    if n < 2:
        return "%.1f" % values[0]
    return "%.1f ± %.1f" % (st.mean(values), (T[n - 1] if n <= len(T) else 2.09) * st.stdev(values) / n ** .5)


if __name__ == "__main__":
    assert kept([{"original": 100}] * 7 + [{"original": 50}]) and not kept([{"original": 100}] * 6 + [{"original": 50}] * 2)
    here = os.path.dirname(os.path.abspath(__file__))
    data = [json.load(open(p)) for p in sorted(glob.glob(here + "/results/*.json"))]
    for mode in ("lp2", "lp4"):
        all_ = [d["ratings"] for d in data if d["mode"] == mode]
        good = [r for r in all_ if kept(r)]
        print("%s: %d listeners, %d left out" % (mode.upper(), len(good), len(all_) - len(good)))
        for k in KEYS if good else []:
            print("  %-10s %s" % (k, summary([st.mean(x[k] for x in r) for r in good])))
