#!/usr/bin/env python3
"""fs_report.py - summary of a tests/fs.matrix run (test_ce/test_filesystem logs).

    ./fs_report.py out/<dir> [-v] [--mask-archive]

Each case dir has FS<tos>_A.LOG (native TOS floppy = reference) and FS<tos>_C.LOG (CE drive). Prints:
  - per case: how many tests / exact values differ between C: and A: (fs_diff.py rules)
  - a table: test -> per case '.' (same), 'X' (C: differs from A:), '-' (missing); and in the 'TOS' column whether the
    native A: logs differ between TOS versions (then the reference itself depends on the TOS version)
--mask-archive: ignore the archive bit (TOS 1.04+ sets it on new files, CE doesn't - see fs_diff.py).
With -v also the full diff of each case (into <case>/diff_A_C.txt in any case).
"""
import argparse
import glob
import io
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "test_ce", "test_filesystem"))
import fs_diff  # noqa: E402


def exact_values(log, test):
    return {k: log.values[(test, k)][1] for k in log.keys.get(test, []) if log.values[(test, k)][0] == "="}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("outdir")
    ap.add_argument("-v", "--verbose", action="store_true")
    ap.add_argument("--mask-archive", action="store_true")
    args = ap.parse_args()

    cases = []
    for cdir in sorted(glob.glob(os.path.join(args.outdir, "*"))):
        a = glob.glob(os.path.join(cdir, "FS*_A.LOG"))
        c = glob.glob(os.path.join(cdir, "FS*_C.LOG"))
        if not c:
            continue
        cases.append((os.path.basename(cdir), cdir, fs_diff.Log(a[0]) if a else None, fs_diff.Log(c[0])))

    if not cases:
        sys.exit("no FS*_C.LOG in " + args.outdir)

    print("%-16s %-6s %s" % ("case", "tos", "C: vs A:"))
    differs = {}                                    # case -> set of tests where C differs from A
    for name, cdir, a, c in cases:
        if a is None:
            print("%-16s %-6s no A: log (native run didn't happen / crashed)" % (name, c.comment("tos").split()[0]))
            differs[name] = None
            continue
        buf = io.StringIO()
        bad_tests, exact_bad, exact_count = fs_diff.compare(a, c, out=lambda s: buf.write(s + "\n"), archive=not args.mask_archive)
        with open(os.path.join(cdir, "diff_A_C.txt"), "w") as f:
            f.write(buf.getvalue())
        tests = set(l.split()[0] for l in buf.getvalue().splitlines() if l and not l.startswith(" "))
        differs[name] = tests
        end_a = "end" if "end" in a.comments else "INCOMPLETE"
        end_c = "end" if "end" in c.comments else "INCOMPLETE"
        print("%-16s %-6s %3d tests, %3d of %4d exact values differ   (A: %s, C: %s)"
              % (name, a.comment("tos").split()[0], bad_tests, exact_bad, exact_count, end_a, end_c))
        if args.verbose:
            print(buf.getvalue())

    # all tests, in order of first appearance
    order, names = [], {}
    for _, _, a, c in cases:
        for log in (a, c):
            if log is None:
                continue
            for t in log.order:
                if t not in names:
                    order.append(t)
                    names[t] = log.names[t]

    natives = [a for _, _, a, _ in cases if a is not None]
    print("\n%-5s %s  %-3s  %s" % ("test", " ".join("%-3s" % n[:3] for n, *_ in cases), "TOS", "name"))
    print("      " + " ".join(c.comment("tos").split()[0][:3] for *_, c in cases))
    for t in order:
        cols = []
        for name, _, a, c in cases:
            if t not in c.names:
                cols.append("-  ")
            elif differs[name] is None:
                cols.append("?  ")
            else:
                cols.append("X  " if t in differs[name] else ".  ")
        vals = [tuple(sorted(exact_values(a, t).items())) for a in natives if t in a.names]
        tos_dep = "dep" if len(set(vals)) > 1 else "   "
        if any(x.startswith("X") for x in cols) or tos_dep.strip():
            print("%-5s %s %s  %s" % (t, " ".join(cols), tos_dep, names[t]))


if __name__ == "__main__":
    main()
