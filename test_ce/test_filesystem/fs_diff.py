#!/usr/bin/env python3
"""Compare logs of the filesystem test (test_ce/test_filesystem).

    fs_diff.py REF.LOG OTHER.LOG [--fuzzy] [--brief] [--mask-archive]
    e.g. fs_diff.py FS104_A.LOG FS104_C.LOG      native TOS floppy (reference) vs the CE drive, same TOS
         fs_diff.py FS104_A.LOG FS206_A.LOG      what changed between TOS versions on native drives

Every exact value ('=') of the reference must be in the other log with the same value. Fuzzy values ('~') are only
listed with --fuzzy. Tests only in one of the logs are listed too. Exit code 1 when an exact value differs.
--mask-archive: ignore the archive bit (0x20) in names lists and attr values, and skip the CRCs of name lists (they
include the attribs) - TOS 1.04+ sets the bit on every new file, the CE drive doesn't, this hides that one difference.
"""

import argparse
import re
import sys

ERRORS = {
    -1: "ERROR", -2: "EDRVNR", -3: "EUNCMD", -4: "E_CRC", -5: "EBADRQ", -6: "E_SEEK", -7: "EMEDIA", -8: "ESECNF",
    -10: "EWRITF", -11: "EREADF", -12: "EWRPRO", -14: "E_CHNG", -15: "EUNDEV", -32: "EINVFN", -33: "EFILNF",
    -34: "EPTHNF", -35: "ENHNDL", -36: "EACCDN", -37: "EIHNDL", -39: "ENSMEM", -40: "EIMBA", -46: "EDRIVE",
    -48: "ENSAME", -49: "ENMFIL", -64: "ERANGE", -65: "EINTRN", -66: "EPLFMT", -67: "EGSBF",
}

LINE = re.compile(r"^([0-9a-fA-F]{4}) ([#=~]) (.*)$")


class Log:
    def __init__(self, path):
        self.path = path
        self.comments = []
        self.names = {}         # test -> name
        self.order = []         # tests in log order
        self.values = {}        # (test, key) -> (cls, value)
        self.keys = {}          # test -> [keys in order]

        with open(path, "rb") as f:
            text = f.read().decode("latin-1")

        for raw in text.splitlines():
            line = raw.rstrip("\r\n")
            if line.startswith("## "):
                self.comments.append(line[3:])
                continue
            m = LINE.match(line)
            if not m:
                continue
            test, cls, rest = m.group(1).lower(), m.group(2), m.group(3)
            if cls == "#":
                if test not in self.names:
                    self.order.append(test)
                    self.keys[test] = []
                self.names[test] = rest
                continue
            key, _, value = rest.partition(" ")
            if test not in self.keys:
                self.order.append(test)
                self.keys[test] = []
                self.names[test] = "?"
            k = key
            n = 2
            while (test, k) in self.values:     # same key twice in one test - keep both
                k = "%s#%d" % (key, n)
                n += 1
            self.keys[test].append(k)
            self.values[(test, k)] = (cls, value)

    def comment(self, name):
        for c in self.comments:
            if c.startswith(name + " "):
                return c[len(name) + 1:]
        return "?"


def explain(value):
    try:
        num = int(value)
    except ValueError:
        return value
    if num in ERRORS:
        return "%s (%s)" % (value, ERRORS[num])
    return value


def mask_archive(key, value):
    if key.startswith("names"):
        return re.sub(r"/([0-9a-f])([0-9a-f]) ", lambda m: "/%x%s " % (int(m.group(1), 16) & 0xd, m.group(2)), value)
    if key.endswith("attr") and value.startswith("0x"):
        return "0x%08x" % (int(value, 16) & ~0x20)
    return value


def compare(ref, oth, fuzzy=False, brief=False, out=print, archive=True):
    """returns (tests with a difference, exact values differing, exact values compared)"""
    bad_tests = exact_bad = exact_count = 0

    for test in ref.order:
        lines = []
        if test not in oth.names:
            lines.append("    test missing in the other log")
        else:
            for key in ref.keys[test]:
                cls, rv = ref.values[(test, key)]
                ov = oth.values.get((test, key))
                if not archive:
                    if key.startswith("crc"):
                        continue
                    rv = mask_archive(key, rv)
                    if ov is not None:
                        ov = (ov[0], mask_archive(key, ov[1]))
                if cls == "=":
                    exact_count += 1
                    if ov is None:
                        exact_bad += 1
                        lines.append("    %-14s %-30s | missing" % (key, explain(rv)))
                    elif ov[1] != rv:
                        exact_bad += 1
                        lines.append("    %-14s %-30s | %s" % (key, explain(rv), explain(ov[1])))
                elif fuzzy and ov is not None and ov[1] != rv:
                    lines.append("  ~ %-14s %-30s | %s" % (key, explain(rv), explain(ov[1])))
            for key in oth.keys.get(test, []):
                if (test, key) not in ref.values and oth.values[(test, key)][0] == "=":
                    lines.append("    %-14s %-30s | %s" % (key, "missing", explain(oth.values[(test, key)][1])))
        if lines:
            if any(not l.startswith("  ~") for l in lines):
                bad_tests += 1
            out("%s %s" % (test, ref.names[test]))
            if not brief:
                for l in lines:
                    out(l)

    for test in oth.order:
        if test not in ref.names:
            out("%s %s  - only in the other log" % (test, oth.names[test]))

    return bad_tests, exact_bad, exact_count


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("reference")
    ap.add_argument("other")
    ap.add_argument("--fuzzy", action="store_true", help="also list differing fuzzy values")
    ap.add_argument("--brief", action="store_true", help="only the names of the tests that differ")
    ap.add_argument("--mask-archive", action="store_true", help="ignore the archive bit (see above)")
    args = ap.parse_args()

    ref = Log(args.reference)
    oth = Log(args.other)
    print("reference: %s  [tos %s, drive %s]" % (ref.path, ref.comment("tos"), ref.comment("drive")))
    print("other:     %s  [tos %s, drive %s]" % (oth.path, oth.comment("tos"), oth.comment("drive")))
    print("            %-14s %-30s | %s" % ("key", "reference", "other"))
    print()

    bad_tests, exact_bad, exact_count = compare(ref, oth, args.fuzzy, args.brief, archive=not args.mask_archive)
    print("\n%d tests differ, %d of %d exact values differ" % (bad_tests, exact_bad, exact_count))
    sys.exit(1 if exact_bad else 0)


if __name__ == "__main__":
    main()
