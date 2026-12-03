#!/usr/bin/env python3
"""runner.py - runs a test matrix of Hatari + the CosmosEx device, gives pass / fail per case.

    ./runner.py [matrix ...] [-o out_dir] [-k name_filter]
    (default matrix: tests/boot.matrix, default out dir: out/<date-time>)

Matrix line: name, TOS image (in $TOS_DIR, default /shared/tos_images), machine, interface, VBLs, then optionally
"; item ; item ..." - item: text the console output must have, "!text" - must not have, "-driver" - drop the default
texts below (e.g. a case where CE_DD must not load), "@reset N" - warm reset at VBL N (VBLs = the whole run), "@input file" - keyboard / mouse script
(hatari/ce_input.c; the path relative to the matrix file), "@env NAME=value" - environment for the run (e.g. CE_MAC). Each case runs run.sh (one Hatari run, out_dir/<name>/:
conout.txt, screen.png, hatari.txt, ce.txt) and is checked:
    - the console text (Hatari --conout 2) has "Driver            : installed" and "CEPI cookie       : installed" + the extra texts
    - no CPU halt (double bus / address error) in Hatari's log
    - no TOS crash: the long at $380 isn't $12345678 (TOS writes it there + the registers when it shows bombs) -
      then crash.txt has the registers TOS saved
    - the screenshot exists (the emulation got to the end)
The cases run one after another - the CE host answers the discovery to UDP port 7201, one device at a time.
Exit code: 0 all passed, 1 some failed.
"""
import argparse
import datetime
import os
import re
import signal
import subprocess
import sys
import time

CASE_TIMEOUT = int(os.environ.get("CASE_TIMEOUT", 300))                  # s - a case takes < 1 min (Falcon warm reset ~45 s)

HERE = os.path.dirname(os.path.abspath(__file__))
TOS_DIR = os.environ.get("TOS_DIR", "/shared/tos_images")
ALWAYS = ["Driver            : installed", "CEPI cookie       : installed"]
CRASH_MAGIC = 0x12345678


def read_matrix(path):
    cases = []
    with open(path) as f:
        for n, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            main, *extra = [x.strip() for x in line.split(";")]
            parts = main.split()
            if len(parts) != 5:
                sys.exit(f"{path}:{n}: want: name tos machine interface vbls [; text ...]")
            name, tos, machine, iface, vbls = parts
            case = dict(name=name, tos=tos, machine=machine, iface=iface, vbls=int(vbls), expect=list(ALWAYS),
                        reject=[], reset=None)
            for e in extra:
                if not e:
                    continue
                if e == "-driver":
                    case["expect"] = [x for x in case["expect"] if x not in ALWAYS]
                elif e.startswith("@reset"):
                    case["reset"] = int(e.split()[1])
                elif e.startswith("@env"):
                    name, value = e.split(None, 1)[1].strip().split("=", 1)
                    case.setdefault("env", {})[name] = value
                elif e.startswith("@input"):
                    case["input"] = os.path.join(os.path.dirname(os.path.abspath(path)), e.split(None, 1)[1].strip())
                elif e.startswith("!"):
                    case["reject"].append(e[1:].strip())
                else:
                    case["expect"].append(e)
            cases.append(case)
    return cases


def read(path, binary=False):
    try:
        with open(path, "rb") as f:
            data = f.read()
        return data if binary else data.decode("latin-1")
    except FileNotFoundError:
        return b"" if binary else ""


def memdump(log):
    """the longs of the 'm l $380-$3f0' dump in hatari.txt -> {address: value}"""
    mem = {}
    for m in re.finditer(r"^([0-9A-F]{8}): ((?:[0-9A-F]{8} ?)+)", log, re.M):
        addr = int(m.group(1), 16)
        for i, v in enumerate(m.group(2).split()):
            mem[addr + 4 * i] = int(v, 16)
    return mem


def crash_text(mem):
    """TOS crash area: $380 magic, $384 D0-D7, $3A4 A0-A7, $3C4 PC (68000: exception number in the top byte),
    $3C8 USP, $3CC 16 words of the supervisor stack"""
    d = " ".join(f"D{i}={mem.get(0x384 + 4 * i, 0):08X}" for i in range(8))
    a = " ".join(f"A{i}={mem.get(0x3A4 + 4 * i, 0):08X}" for i in range(8))
    pc = mem.get(0x3C4, 0)
    stack = " ".join(f"{mem.get(0x3CC + 4 * i, 0):08X}" for i in range(8))
    return (f"TOS crash (bombs) - saved at $380:\n  PC field {pc:08X} (exception {pc >> 24}, PC {pc & 0xFFFFFF:06X} on 68000)"
            f"\n  {d}\n  {a}\n  USP={mem.get(0x3C8, 0):08X}\n  stack: {stack}\n")


def run_case(case, out):
    cdir = os.path.join(out, case["name"])
    tos = os.path.join(TOS_DIR, case["tos"])
    if not os.path.exists(tos):
        return "SKIP", [f"no TOS image {tos}"], 0.0

    start = time.time()
    try:
        env = dict(os.environ)
        if case["reset"]:
            env["RESET_VBL"] = str(case["reset"])
        env.pop("CE_INPUT", None)
        if case.get("input"):
            env["CE_INPUT"] = case["input"]
        env.update(case.get("env", {}))
        # own process group: on a timeout Hatari (run.sh's child) must go too - it keeps the pipe open otherwise, e.g. when
        # it waits in an error dialog ("TOS versions 1.06 and 1.62 are for Atari STE only")
        proc = subprocess.Popen([os.path.join(HERE, "run.sh"), tos, case["machine"], cdir, case["iface"], str(case["vbls"])],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, start_new_session=True)
        runner_out = proc.communicate(timeout=CASE_TIMEOUT)[0].decode("latin-1")
    except subprocess.TimeoutExpired:
        os.killpg(proc.pid, signal.SIGKILL)
        proc.communicate()
        errors = [l.strip() for l in read(os.path.join(cdir, "hatari.txt")).splitlines() if l.startswith("ERROR")]
        return "FAIL", [f"timeout ({CASE_TIMEOUT} s)"] + errors[-1:], time.time() - start
    secs = time.time() - start

    conout = read(os.path.join(cdir, "conout.txt")).replace("\r", "")
    log = read(os.path.join(cdir, "hatari.txt"))
    why = []

    for text in case["expect"]:
        if text not in conout:
            why.append(f"no '{text}'")
    for text in case["reject"]:
        if text in conout:
            why.append(f"has '{text}'")

    if "CPU halted" in log:
        m = re.search(r".*(?:Bus|Address) Error.*PC=\$([0-9a-f]+).*\n(?:.*\n)*?.*CPU halted", log)
        why.append("CPU halted" + (f" (last error at PC ${m.group(1)})" if m else ""))

    mem = memdump(log)
    if mem.get(0x380) == CRASH_MAGIC:
        why.append(f"TOS crash, exception {mem.get(0x3C4, 0) >> 24} - crash.txt")
        with open(os.path.join(cdir, "crash.txt"), "w") as f:
            f.write(crash_text(mem))

    if not os.path.exists(os.path.join(cdir, "screen.png")):
        why.append("no screenshot (emulation didn't get to the end)")

    for line in runner_out.splitlines():
        if "hatari exit code" in line:
            why.append(line.strip())

    return ("FAIL" if why else "PASS"), why, secs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("matrix", nargs="*", default=[os.path.join(HERE, "tests", "boot.matrix")])
    ap.add_argument("-o", "--out", default=os.path.join(HERE, "out", datetime.datetime.now().strftime("%Y%m%d-%H%M%S")))
    ap.add_argument("-k", "--filter", default="", help="only the cases with this text in the name")
    args = ap.parse_args()

    cases = [c for m in args.matrix for c in read_matrix(m) if args.filter in c["name"]]
    if not cases:
        sys.exit("no cases")
    if not os.path.exists(os.path.join(HERE, "build", "hatari", "src", "hatari")):
        sys.exit("no Hatari build - run ./build.sh first")

    os.makedirs(args.out, exist_ok=True)
    results = []
    for c in cases:
        print(f"{c['name']:<18} {c['tos']:<36} {c['machine']:<7} {c['iface']:<5} ... ", end="", flush=True)
        state, why, secs = run_case(c, args.out)
        print(f"{state} {secs:5.1f} s" + (f"  - {'; '.join(why)}" if why else ""), flush=True)
        results.append((c, state, why, secs))

    passed = sum(1 for r in results if r[1] == "PASS")
    failed = sum(1 for r in results if r[1] == "FAIL")
    skipped = len(results) - passed - failed

    with open(os.path.join(args.out, "summary.txt"), "w") as f:
        for c, state, why, secs in results:
            f.write(f"{state:<4}  {c['name']:<18} {c['tos']:<36} {c['machine']:<7} {c['iface']:<5} {secs:5.1f} s"
                    + (f"  - {'; '.join(why)}" if why else "") + "\n")
        f.write(f"\n{passed} passed, {failed} failed, {skipped} skipped\n")

    print(f"\n{passed} passed, {failed} failed, {skipped} skipped - {args.out}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
