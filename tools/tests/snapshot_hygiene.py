#!/usr/bin/env python3
"""Snapshot hygiene gate (no ROM, no build): what decomp/jobs.json compiles must not hold

  a. a raw pointer-to-member operator (`->*` / `.*`, comments and literals ignored) in a matched
     C++ source (.cpp / .cc / .cxx in jobs.json): the x86 ABI would read the game's ARM PMFs
     (tools/pmf_call_fix.py rewrites calls into ALBW_PMF_CALL; tools/build_decomp.py and
     tools/export_snapshot.py apply it). Headers are not checked: a header PMF may be a host PMF
     (tools/pmf_call_fix.py docstring);
  b. a V4_NOT_FUNCTIONS address (tools/build_decomp.py: switch-case fragments, not functions)
     as a job address or a func_<ADDR> source;
  c. a live `lv[0]` + float-dummy-argument stack-argument hazard (tools/tests/stack_arg_hazard.py);
  d. a test for equality with a decimal that no float has, in a linked converted text (BOOT_LOG 246). Ghidra prints an
     integer it took for a float, and the constants, with 6 to 8 digits: 4.2039e-45 is the 3 of a `cmp r0, #3`. In C the
     literal is a double, so `==` never holds and `!=` always does. Compare the bits (ALBW_AS_U32(x) != 3) or write the
     float (-3.4028235e+38f). Not looked at: the port's own code (render/, sdk/), where a double may be meant.

    python3 tools/tests/snapshot_hygiene.py [--snapshot decomp]

Exit 1 with every violation listed."""
import argparse
import json
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import pmf_call_fix  # noqa: E402
import stack_arg_hazard  # noqa: E402

# converted texts where it makes no difference: address -> why
DECIMAL_ALLOW = {"001B546C": "a tie at 2^-23", "001E98DC": "after -r <= x", "00327D4C": "after -r <= x"}
DECIMAL_DIRS = [d for d in stack_arg_hazard.OVERRIDE_DIRS if d not in ("render", "sdk")]
# the literal as a whole operand, in brackets or not: neither `== 0.1 + y` nor `y - 0.1 ==`
_DEC = r"((?:[-+]\s*)?(?:\d+\.\d*|\.\d+|\d+(?=[eE]))(?:[eE][-+]?\d+)?)(?![\w.])"
RE_DEC_EQ = re.compile(r"[=!]=\s*(?:\(\s*)*%s(?!\s*[-+*/%%])|(?:^|[(,;{}?:&|=]|\breturn\b)\s*%s\s*(?:\)\s*)*[=!]=" % (_DEC, _DEC), re.M)


def v4_not_functions():
    import build_decomp
    return set(build_decomp.V4_NOT_FUNCTIONS)


def check_pmf(snap, jobs):
    """[message] for raw pointer-to-member operators in the matched C++ sources (their texts are
    final: none may be left)"""
    bad = []
    src = os.path.join(snap, "src")
    for rel in sorted({rel for rel, _ in jobs if pmf_call_fix.applies(rel)}):
        p = os.path.join(src, rel)
        if not os.path.isfile(p):
            bad.append("%s: listed in jobs.json, missing" % rel)
            continue
        with open(p, encoding="utf-8", errors="replace") as fh:
            text = fh.read()
        if not pmf_call_fix.needs_scan(text):
            continue
        for line, col, op, snip in pmf_call_fix.raw_ops(text):
            bad.append("%s:%d:%d: raw `%s` (%s)" % (rel, line, col, op, snip))
    return bad


def check_v4(jobs, not_functions):
    bad = []
    for rel, addrs in jobs:
        for a in addrs:
            if a.upper() in not_functions:
                bad.append("%s: job address %s is in V4_NOT_FUNCTIONS" % (rel, a))
        for a in re.findall(r"func_([0-9A-Fa-f]{8})", rel):
            if a.upper() in not_functions:
                bad.append("%s: source of V4_NOT_FUNCTIONS address %s" % (rel, a))
    return bad


def check_stack_args(snap):
    bad = []
    for rel, addrs, hits in stack_arg_hazard.scan_snapshot(snap):
        for addr in addrs:
            if stack_arg_hazard.overridden(addr) or addr in stack_arg_hazard.ALLOW:
                continue
            bad.append("%s (%s): lv[0] as the stack argument of %s" % (rel, addr, ", ".join("%s line %d" % h for h in hits)))
    return bad


def decimal_tests(text):
    """[(line, literal)] of the == and != against a decimal literal without the value of a float"""
    out = []
    if not RE_DEC_EQ.search(text):
        return out
    text = pmf_call_fix.mask_source(text)          # comments and strings are none
    for m in RE_DEC_EQ.finditer(text):
        g = 1 if m.group(1) else 2
        x = float("".join(m.group(g).split()))
        try:
            is_float = struct.unpack("<f", struct.pack("<f", x))[0] == x
        except OverflowError:                      # larger than any float
            is_float = False
        if not is_float:
            out.append((text.count("\n", 0, m.start(g)) + 1, m.group(g)))
    return out


def check_decimals(snap, jobs, root=ROOT):
    files = [(rel, os.path.join(snap, "src", rel), addrs) for rel, addrs in jobs if rel.startswith("ghidra_fallback/")]
    for d in DECIMAL_DIRS:
        top = os.path.join(root, "native", d)
        if not os.path.isdir(top):
            continue
        files += [("native/%s/%s" % (d, f), os.path.join(top, f), []) for f in sorted(os.listdir(top)) if f.endswith((".c", ".cpp", ".h"))]
    bad = []
    for rel, p, addrs in files:
        try:
            with open(p, encoding="utf-8", errors="replace") as fh:
                text = fh.read()
        except OSError:
            continue
        hits = decimal_tests(text)
        if hits and not (addrs and all(a in DECIMAL_ALLOW or stack_arg_hazard.overridden(a) for a in addrs)):
            bad += ["%s:%d: compared with %s" % ((rel,) + h) for h in hits]
    return bad


def run(snap, not_functions=None, root=ROOT):
    with open(os.path.join(snap, "jobs.json")) as fh:
        jobs = json.load(fh)
    nf = v4_not_functions() if not_functions is None else not_functions
    return {"pmf": check_pmf(snap, jobs), "v4_not_functions": check_v4(jobs, nf),
            "stack_arg": check_stack_args(snap), "decimal": check_decimals(snap, jobs, root)}, len(jobs)


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--snapshot", default=os.path.join(ROOT, "decomp"))
    a = ap.parse_args(argv)
    res, n = run(os.path.abspath(a.snapshot))
    fails = 0
    for k, msgs in res.items():
        for m in msgs:
            print("HYGIENE %s: %s" % (k, m), file=sys.stderr)
        fails += len(msgs)
    print("snapshot hygiene: %d jobs; raw PMF %d, V4_NOT_FUNCTIONS %d, live stack-arg hazards %d, decimal tests %d"
          % (n, len(res["pmf"]), len(res["v4_not_functions"]), len(res["stack_arg"]), len(res["decimal"])))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
