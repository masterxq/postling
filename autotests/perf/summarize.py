#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Table of the samples written by libpostling-perf.so (POSTLING_PERF_OUT):
median / max per step, in ms.
    summarize.py FILE...                 one table
    summarize.py FILE... --vs FILE...    before / after, side by side
"""

import statistics
import sys

COLS = ["call", "first", "ready", "settle", "worst"]


def read(paths):
    rows = {}
    order = []
    for path in paths:
        try:
            lines = open(path, encoding="utf-8").read().splitlines()
        except OSError:
            continue
        for line in lines:
            f = line.split("\t")
            if len(f) < 10:
                continue
            key = (f[0], f[1])
            if key not in rows:
                rows[key] = []
                order.append(key)
            rows[key].append([float(x) for x in f[2:7]] + [int(f[7]), int(f[8]), int(f[9])])
    return rows, order


def compare(before, after):
    rb, ob = read(before)
    ra, oa = read(after)
    print("| run | step | call before | call after | first frame before | first frame after | done before | done after |")
    print("|---|---|---|---|---|---|---|---|")
    for key in ob + [k for k in oa if k not in rb]:
        def cell(rows, i):
            if key not in rows:
                return "–"
            v = [s[i] for s in rows[key]]
            return "%.1f / %.1f" % (statistics.median(v), max(v))
        if key[1].startswith("Scrollen"):
            continue
        print("| %s | %s | %s | %s | %s | %s | %s | %s |" % (key[0], key[1], cell(rb, 0), cell(ra, 0), cell(rb, 1), cell(ra, 1), cell(rb, 2), cell(ra, 2)))


def main():
    if "--vs" in sys.argv:
        i = sys.argv.index("--vs")
        compare(sys.argv[1:i], sys.argv[i + 1:])
        return
    rows, order = read(sys.argv[1:])
    if not order:
        print("summarize: no samples")
        return
    print("| Lauf | Schritt | n | Aufruf (GUI blockiert) | erstes Bild | fertig | Übergang Ende | längste Lücke | Bilder >33 ms |")
    print("|---|---|---|---|---|---|---|---|---|")
    for key in order:
        samples = rows[key]

        def col(i):
            v = [s[i] for s in samples]
            return "%.1f / %.1f" % (statistics.median(v), max(v))

        over33 = sum(s[6] for s in samples)
        timeouts = sum(s[7] for s in samples)
        if key[1].startswith("Scrollen"):
            # call: frames per second, first: median frame time, ready: 95th percentile, settle: rows fetched
            s = samples[-1]
            print("| %s | %s | %d | %.0f Bilder/s | Median-Bild %.1f | 95%%-Bild %.1f | %d Zeilen nachgeladen | %.1f | %d (>16 ms: %d) |"
                  % (key[0], key[1], len(samples), s[0], s[1], s[2], s[3], s[4], s[6], s[5]))
            continue
        if key[1].startswith("fetchMore") or key[1].startswith("  davon"):
            print("| %s | %s | %d | %s | | | | | |" % (key[0], key[1], len(samples), col(0)))
            continue
        print("| %s | %s | %d | %s | %s | %s | %s | %s | %d%s |" % (key[0], key[1], len(samples), col(0), col(1), col(2), col(3), col(4), over33,
                                                                  " (Zeitüberschreitung %d)" % timeouts if timeouts else ""))


if __name__ == "__main__":
    main()
