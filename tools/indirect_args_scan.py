#!/usr/bin/env python3
"""Dropped arguments of indirect (virtual / function-pointer) calls in the linked Ghidra texts
(BOOT_LOG 129: 0030D6D0 called the look-at virtual with two arguments, the ARM passes r2 too;
BOOT_LOG 228: 003103B4 and the 51 NPC walk-enter functions dropped r2 of vtable +0xAC).

usage: tools/indirect_args_scan.py <EU disassembly (llvm-objdump of eu_code.bin @0x100000)> [out]
  IAS_ALL=1  also scan functions a native/ file overrides (to prove a fix is detected without it)

For every linked stage-2 Ghidra text (not overridden by a native file): the indirect calls
`(**(code **)(...))(a, b, ...)` / `(*(code *)...)(...)` with their argument counts. In the EU
function (range from the EU/USA map) every `blx rN` / tail `bx rN` (N != lr) with the argument
registers r0..r3 the ARM sets up for it, found on the function's control-flow graph:

- reaching definitions: walking backwards from the call through every predecessor block (branch
  targets and fall-through), a register counts only when every path reaches a write of it before
  a call (bl / blx clobber r1..r3) or the function entry. So a write before a conditional branch
  (EU 3104C4 `mov r2, #0`, shared by the two calls after `beq`) and writes in both predecessors
  of a call at a merge point (EU 625808 `mvnge r2, #0` / 625818 `mvn r2, #0`) are seen;
- a write is not an argument when it belongs to the call target's load chain (`ldr r0, [r4]`;
  `ldr r3, [r0, #0xac]`) or when its value has a consumer other than a call on any forward path
  before it is overwritten (scratch: `ldrsb r1, [..]; cmp r1, #4`); `mov rA, rX` into another
  argument register is a copy followed through that register; a flag-setting ALU result
  (`orrs r3, r3, r6` before `beq`) is not an argument either. Conditional writes count as writes;
- a call through r1..r3 takes fewer register arguments than the target register's index.
Blocks not reachable from the entry (literal-pool words) are no predecessors; switch tables
(`addls pc, pc, rX, lsl #2` + `b` run, `ldrls pc, [pc, rX, lsl #2]` + words) are followed.

Sites are grouped by the call target's table offset (last `ldr rT, [rX, #o]`; Ghidra:
`*OBJ + o`). Within a group, sites whose r1 is the same constant on the ARM side (every reaching
write `mov`/`mvn r1, #imm`) and as Ghidra's second argument are paired first, whatever their
order (Ghidra prints the `beq` target of EU 3104D4 before its fall-through); the rest are
paired in order when the counts are equal, otherwise only ARM sites setting more registers than
any Ghidra call of the group are reported. A pair where the ARM sets r(k) with k >= the Ghidra
argument count is a candidate (the callee may still ignore it: check the callee). Float
arguments (s0..) are not checked."""
import bisect
import json
import os
import re
import sys

ARGS = ("r0", "r1", "r2", "r3")
NOWRITE = ("str", "vstr", "vstm", "vpush", "cmp", "cmn", "tst", "teq", "push", "stm", "vcmp", "vmrs", "b", "bl", "blx", "bx", "pld")
LINE = re.compile(r"^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+(\S+)\s*(.*)$")
COND = r"(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?"


class Dis:
    """The EU disassembly: ins[addr] = (mnemonic, operands), word[addr] = the raw word,
    addresses in order."""

    def __init__(self, lines):
        self.ins, self.word, self.order = {}, {}, []
        for line in lines:
            m = LINE.match(line)
            if m:
                a = int(m.group(1), 16)
                self.ins[a] = (m.group(3), re.sub(r"<[^>]*>", "", m.group(4).split("@")[0]).strip())
                self.word[a] = int(m.group(2), 16)
                self.order.append(a)
        self.idx = {a: i for i, a in enumerate(self.order)}

    def range(self, start, end):
        i = self.idx.get(start)
        out = []
        while i is not None and i < len(self.order) and self.order[i] < end:
            out.append(self.order[i])
            i += 1
        return out


def written(op, args):
    """argument registers ("0".."3") an instruction writes"""
    if op.startswith(NOWRITE) and not op.startswith(("bic",)):
        return set()
    if op.startswith(("vldm", "vld", "vpop", "vmov", "vcvt", "vadd", "vsub", "vmul", "vdiv", "vneg", "vabs", "vsqrt", "vmla", "vmls", "vnm", "vfm")):
        # VFP ops write only s/d registers; vmov rX, sY writes rX
        m = re.match(r"r([0-3])\b", args) if op.startswith("vmov") else None
        return {m.group(1)} if m else set()
    if op.startswith(("ldm", "pop")):
        regs = re.search(r"\{([^}]*)\}", args)
        return set(re.findall(r"\br([0-3])\b", regs.group(1))) if regs else set()
    m = re.match(r"r([0-3])\b", args)
    out = {m.group(1)} if m else set()
    if op.startswith(("umull", "smull", "umlal", "smlal", "ldrd")):   # two destination registers
        m2 = re.match(r"r\d+,\s*r([0-3])\b", args)
        if m2:
            out.add(m2.group(1))
    return out


def writes(op, args, reg):
    """does the instruction write `reg` (any core register: the call target may be r12 / lr)"""
    if reg in ARGS:
        return reg[1:] in written(op, args)
    if op.startswith(NOWRITE) and not op.startswith(("bic",)):
        return False
    if op.startswith(("ldm", "pop")):
        regs = re.search(r"\{([^}]*)\}", args)
        return regs is not None and re.search(r"\b%s\b" % reg, regs.group(1)) is not None
    if op.startswith("v") and not op.startswith("vmov"):
        return False
    return re.match(r"%s\b(?!!?,\s*\{)" % reg, args) is not None


def reads(op, args, reg):
    """does the instruction read `reg` (e.g. "r2")"""
    def has(s):
        return re.search(r"\b%s\b" % reg, s) is not None
    if op.startswith(("pop", "ldm", "vldm", "vpop")):
        return re.match(r"%s!?," % reg, args) is not None          # the base register only
    if op.startswith(("push", "stm", "str", "vstr", "vstm", "vpush", "cmp", "cmn", "tst", "teq", "movt",
                      "umlal", "smlal")):
        return has(args)                                             # every operand is a source
    if op.startswith("v") and re.match(r"[sd]\d", args):
        return has(args)                                             # VFP destination: core registers are sources
    if op.startswith(("umull", "smull", "ldrd")):
        parts = args.split(",", 2)                                   # two destinations
        return has(parts[2]) if len(parts) > 2 else False
    parts = args.split(",", 1)                                       # destination, sources
    return has(parts[1]) if len(parts) > 1 else False


def flag_only(op, args):
    """a flag-setting ALU op (`orrs r3, r3, r6` before `beq`): computed for its flags, the register
    result is incidental (`movs` / `mvns` copies stay: `movs r0, r5; blne`)"""
    return re.fullmatch(r"(?:and|orr|eor|bic|add|adc|sub|sbc|rsb|rsc|lsl|lsr|asr|ror|mul|mla)s" + COND, op) is not None


def is_call(op, args):
    """bl / blx (immediate or register): consumes r0..r3, clobbers r1..r3, defines r0"""
    return re.fullmatch(r"blx?" + COND, op) is not None


def is_indirect(op, args):
    """indirect call site: blx rN, or a tail bx rN (N != lr)"""
    return re.fullmatch(r"(?:blx|bx)" + COND, op) is not None and re.fullmatch(r"r\d+", args) is not None and args != "lr"


def branch_target(op, args):
    if re.fullmatch(r"b" + COND, op):
        m = re.match(r"0x([0-9a-f]+)", args)
        if m:
            return int(m.group(1), 16)
    return None


def ends_flow(op, args):
    """no fall-through after this instruction (unconditional branch / return / tail jump)"""
    if op in ("b", "bal", "bx") or op == "bxal":
        return True
    if op in ("pop", "ldm", "ldmia", "ldmfd") and re.search(r"\bpc\b", args):
        return True
    if op in ("mov", "ldr", "add") and args.startswith("pc,"):
        return True
    return False


def jump_table(cfg_ops, addrs, pos, i, word):
    """indices of the targets of a switch at instruction i: `addls pc, pc, rX, lsl #2` followed by
    a run of `b` instructions (the default first), or `ldrls pc, [pc, rX, lsl #2]` followed by
    address words"""
    op, args = cfg_ops[i]
    out = []
    if re.fullmatch(r"add" + COND, op) and re.match(r"pc,\s*pc,\s*r\d+,\s*lsl #2$", args):
        j = i + 1
        while j < len(cfg_ops) and cfg_ops[j][0] == "b":
            out.append(j)
            j += 1
    elif re.fullmatch(r"ldr" + COND, op) and re.match(r"pc,\s*\[pc,\s*r\d+,\s*lsl #2\]$", args):
        j = i + 2
        while j < len(cfg_ops) and word(addrs[j]) in pos:
            out.append(pos[word(addrs[j])])
            j += 1
    return out


class Cfg:
    """basic blocks of one function: instructions in address order, with predecessor and
    successor indices (calls do not end blocks; they are handled by the walks). Blocks not
    reachable from the entry (literal-pool words decoded as instructions) are no predecessors."""

    def __init__(self, dis, start, end):
        self.addrs = dis.range(start, end)
        self.ops = [dis.ins[a] for a in self.addrs]
        self.pos = {a: i for i, a in enumerate(self.addrs)}
        n = len(self.addrs)
        lead = {0}
        self.tables = tables = {}
        for i, (op, args) in enumerate(self.ops):
            t = branch_target(op, args)
            if t is not None and t in self.pos:
                lead.add(self.pos[t])
            jt = jump_table(self.ops, self.addrs, self.pos, i, lambda a: dis.word.get(a))
            if jt:
                self.tables[i] = jt
                lead.update(jt)
            if (t is not None or jt or ends_flow(op, args) or is_indirect(op, args)) and i + 1 < n:
                lead.add(i + 1)
        self.lead = sorted(lead)
        self.block_of = [0] * n
        for b, s in enumerate(self.lead):
            e = self.lead[b + 1] if b + 1 < len(self.lead) else n
            for i in range(s, e):
                self.block_of[i] = b
        self.succ = [[] for _ in self.lead]
        self.pred = [[] for _ in self.lead]
        for b, s in enumerate(self.lead):
            e = (self.lead[b + 1] if b + 1 < len(self.lead) else n) - 1
            op, args = self.ops[e]
            t = branch_target(op, args)
            if t is not None and t in self.pos:
                self.succ[b].append(self.block_of[self.pos[t]])
            if not ends_flow(op, args) and e + 1 < n:
                self.succ[b].append(b + 1)
            for j in tables.get(e, ()):
                self.succ[b].append(self.block_of[j])
        live, todo = {0}, [0]
        while todo:
            for x in self.succ[todo.pop()]:
                if x not in live:
                    live.add(x)
                    todo.append(x)
        for b, ss in enumerate(self.succ):
            if b in live:
                for x in ss:
                    self.pred[x].append(b)

    def block_range(self, b):
        s = self.lead[b]
        e = self.lead[b + 1] if b + 1 < len(self.lead) else len(self.addrs)
        return s, e

    def reaching(self, i, reg):
        """the writes of `reg` reaching instruction i: a set of instruction indices, plus None when a
        path reaches a call (r1..r3 clobbered) or the function entry without a write"""
        out, seen = set(), set()
        stack = [(self.block_of[i], i - 1)]
        while stack:
            b, k = stack.pop()
            s, _ = self.block_range(b)
            found = False
            while k >= s:
                op, args = self.ops[k]
                if is_call(op, args) and reg in ARGS + ("r12", "lr"):
                    if reg == "r0":
                        out.add(k)        # the result register
                    else:
                        out.add(None)     # clobbered by the call (r4..r11 are preserved)
                    found = True
                    break
                if writes(op, args, reg):
                    out.add(k)
                    found = True
                    break
                k -= 1
            if found:
                continue
            if s == 0 or not self.pred[b]:
                out.add(None)             # the function entry (incoming registers) / unknown predecessor
            for p in self.pred[b]:
                if p not in seen:
                    seen.add(p)
                    ps, pe = self.block_range(p)
                    stack.append((p, pe - 1))
        return out

    def other_consumer(self, d, reg, depth=0):
        """does the write of `reg` at index d reach a read other than a call on some forward path
        before being overwritten? A `mov rA, reg` copy into another argument register is followed
        through rA instead (`mov r2, #1; mov r1, r2`: both arguments; `mov r3, #0; movlt r0, r3;
        str r0, [..]`: a data use)."""
        if depth > 4:
            return True
        seen = set()
        stack = [d + 1]
        while stack:
            k = stack.pop()
            while k < len(self.ops):
                op, args = self.ops[k]
                if is_call(op, args) or is_indirect(op, args):
                    break                              # an argument consumer; r1..r3 dead after it
                if reads(op, args, reg):
                    w = written(op, args)
                    m = re.fullmatch(r"r([0-3]),\s*(r\d+)", args)
                    if not (re.fullmatch(r"mov" + COND, op) and m and m.group(2) == reg and m.group(1) != reg[1:]
                            and not self.other_consumer(k, "r" + m.group(1), depth + 1)):
                        return True
                if writes(op, args, reg):
                    break
                t = branch_target(op, args)
                for j in ([self.pos[t]] if t is not None and t in self.pos else []) + self.tables.get(k, []):
                    if j not in seen:
                        seen.add(j)
                        stack.append(j)
                if ends_flow(op, args):
                    if op.startswith(("pop", "ldm", "bx")) and reg == "r0" and not is_indirect(op, args):
                        return True                    # returned value
                    break
                k += 1
        return False

    def chain(self, i, target):
        """instruction indices of the call target's load chain (ldr rT, [rX, #o] <- ldr rX, [..])"""
        out, want = set(), [(i, target)]
        while want:
            at, r = want.pop()
            for d in self.reaching(at, r):
                if d is None or d in out:
                    continue
                op, args = self.ops[d]
                out.add(d)
                m = re.search(r"\[(r\d+)", args) if op.startswith("ldr") else None
                if m and m.group(1) != "pc":
                    want.append((d, m.group(1)))
        return out

    def const(self, i, reg):
        vals = set()
        for d in self.reaching(i, reg):
            if d is None:
                return None
            op, args = self.ops[d]
            m = re.fullmatch(r"(mov|mvn)" + COND + r"\s*", op) and re.fullmatch(r"r\d+,\s*#(-?(?:0x[0-9a-f]+|\d+))", args)
            if not m:
                return None
            v = int(m.group(1), 0)
            vals.add(~v if op.startswith("mvn") else v)
        return vals.pop() if len(vals) == 1 else None


def arm_sites(dis, eu, end):
    """[(addr, number of argument registers set up, target table offset or None, r1 constant or None)]
    for every indirect call in EU eu..end"""
    cfg = Cfg(dis, eu, end)
    sites = []
    for i, (op, args) in enumerate(cfg.ops):
        if not is_indirect(op, args):
            continue
        chain = cfg.chain(i, args)
        live = set()
        for r in ARGS:
            if r == args:
                continue
            defs = cfg.reaching(i, r)
            if not defs or None in defs:
                continue
            if any(d in chain or flag_only(*cfg.ops[d]) or cfg.other_consumer(d, r) for d in defs):
                continue
            live.add(int(r[1]))
        if args in ARGS[1:]:
            # the target register holds the callee's own address: the callee takes fewer register
            # arguments than its index (a dead `ldr r3, [..]` before `blx r1` is no third argument)
            live = {r for r in live if r < int(args[1])}
        n = max(live) + 1 if live else 0
        offs = set()
        for d in cfg.reaching(i, args):
            m = re.search(r"\[r\d+(?:, #(0x[0-9a-f]+|\d+))?\]$", cfg.ops[d][1]) if d is not None and cfg.ops[d][0].startswith("ldr") else None
            offs.add(int(m.group(1) or "0", 0) if m else None)
        off = offs.pop() if len(offs) == 1 else None
        sites.append((cfg.addrs[i], n, off, cfg.const(i, "r1") if n > 1 else None))
    return sites


def split_args(s):
    depth, cur, outl = 0, "", []
    for ch in s:
        if ch == "(":
            depth += 1
        if ch == ")":
            depth -= 1
        if ch == "," and depth == 0:
            outl.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        outl.append(cur)
    return outl


def literal(s):
    s = s.strip()
    m = re.fullmatch(r"(-?)(0x[0-9a-fA-F]+|\d+)[uUlL]*", s)
    if not m:
        return None
    v = int(m.group(2), 0) * (-1 if m.group(1) else 1)
    return v - (1 << 32) if v >= 1 << 31 else v


CALL = re.compile(r"\(\*+\(code \*+\)\s*")


def ghidra_sites(text):
    """[(argument count, call text, table offset or None, second-argument literal or None)]"""
    res = []
    for mm in CALL.finditer(text):
        # skip to the end of the callee expression: the matching ')' of the opening '('
        i = mm.start()
        depth = 0
        while i < len(text):
            if text[i] == "(":
                depth += 1
            elif text[i] == ")":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        j = i + 1
        while j < len(text) and text[j] in " \n":
            j += 1
        if j >= len(text) or text[j] != "(":
            continue
        k = j
        depth = 0
        while k < len(text):
            if text[k] == "(":
                depth += 1
            elif text[k] == ")":
                depth -= 1
                if depth == 0:
                    break
            k += 1
        callee = text[mm.end():i]
        mo = re.match(r"\(\*.*\+ (0x[0-9a-f]+|\d+)\)$", callee.strip()) or None
        off = int(mo.group(1), 0) if mo else (0 if re.match(r"\*\w+$", callee.strip()) else None)
        args = split_args(text[j + 1:k])
        res.append((len(args), re.sub(r"\s+", " ", text[mm.start():k + 1])[:110], off,
                    literal(args[1]) if len(args) > 1 else None))
    return res


def match_sites(arm, ghidra):
    """[(arm site, ghidra site)] candidate pairs: the ARM sets more argument registers than the
    Ghidra call passes. Returns (candidates, number of offset groups with unequal site counts)."""
    cands, n_len = [], 0
    for o in sorted({x[2] for x in arm} | {x[2] for x in ghidra}, key=lambda v: (v is None, v or 0)):
        ao = [x for x in arm if x[2] == o]
        go = [x for x in ghidra if x[2] == o]
        if not ao or not go:
            continue
        pairs = []
        # 1. the same r1 constant on both sides, unique within the group on both sides
        for a in list(ao):
            if a[3] is None or sum(1 for x in ao if x[3] == a[3]) != 1:
                continue
            gs = [g for g in go if g[3] == a[3]]
            if len(gs) == 1:
                pairs.append((a, gs[0]))
                ao.remove(a)
                go.remove(gs[0])
        # 2. the rest in order
        if len(ao) == len(go):
            pairs += list(zip(ao, go))
        elif ao and go:
            n_len += 1
            # unequal counts: flag ARM sites setting more registers than any Ghidra call at this offset
            mx = max(go, key=lambda y: y[0])
            pairs += [(x, mx) for x in ao if x[1] > mx[0]]
        cands += [(a, g) for a, g in pairs if a[1] > g[0]]
    cands.sort(key=lambda p: p[0][0])
    return cands, n_len


def native_overrides(root="native"):
    out = set()
    for d in os.listdir(root):
        p = os.path.join(root, d)
        if os.path.isdir(p):
            for f in os.listdir(p):
                mm = re.match(r"func_([0-9A-Fa-f]{8})\.c$", f)
                if mm:
                    out.add(mm.group(1).upper())
    return out


def main(argv):
    if len(argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from build_decomp import virtual_this

    with open(argv[1]) as f:
        dis = Dis(f)
    with open("../albw-decomp-ai/shared/eu_usa_map.json") as f:
        u2e = {k: int(v["eu"], 16) for k, v in json.load(f).items()}
    starts = sorted(u2e.values())
    native = native_overrides()
    with open("build/decomp/report.json") as f:
        objs = json.load(f)["objects"]
    out = open(argv[2], "w") if len(argv) > 2 else sys.stdout
    n_fn = n_cand = n_len = 0
    for o in objs:
        rel = o.split("/build/decomp/obj/", 1)[-1][: -len(".final.o")]
        if not rel.startswith("ghidra_fallback/"):
            continue
        usa = os.path.basename(rel)[5:13].upper()
        if (usa in native and not os.environ.get("IAS_ALL")) or usa not in u2e:
            continue
        try:
            with open("build/decomp/" + rel, errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        text = virtual_this(text)   # the build passes OBJ as `this` for `(**(code **)(*OBJ + K))()`
        g = ghidra_sites(text)
        if not g:
            continue
        eu = u2e[usa]
        if eu not in dis.idx:
            continue
        k = bisect.bisect_right(starts, eu)
        end = starts[k] if k < len(starts) else eu + 0x4000
        n_fn += 1
        cands, nl = match_sites(arm_sites(dis, eu, end), g)
        n_len += nl
        for (addr, na, _, _), (ng, s, _, _) in cands:
            n_cand += 1
            out.write("%s EU %06x: ARM sets r0..r%d, Ghidra passes %d: %s\n" % (usa, addr, na - 1, ng, s))
    if out is not sys.stdout:
        out.close()
    sys.stderr.write("%d functions with indirect calls, %d candidates, %d offset groups with unequal site counts\n" % (n_fn, n_cand, n_len))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
