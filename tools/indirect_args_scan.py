#!/usr/bin/env python3
"""Dropped arguments of indirect (virtual / function-pointer) calls in the linked Ghidra texts
(BOOT_LOG 129: 0030D6D0 called the look-at virtual with two arguments, the ARM passes r2 too;
BOOT_LOG 228: 003103B4 and the 51 NPC walk-enter functions dropped r2 of vtable +0xAC).

usage: tools/indirect_args_scan.py <EU disassembly (llvm-objdump of eu_code.bin @0x100000)> [out]
  IAS_ALL=1  also scan functions a native/ file overrides (to prove a fix is detected without it)

For every linked stage-2 Ghidra text (not overridden by a native file): the indirect calls
`(**(code **)(...))(a, b, ...)` / `(*(code *)...)(...)` with their argument counts. In the EU
function (range from the EU/USA map) every `blx rN` / tail `bx rN` (N != lr) in a block reachable
from the entry, with the argument registers r0..r3 the ARM sets up for it, found on the
function's control-flow graph:

- reaching definitions: walking backwards from the call through every predecessor block (branch
  targets and fall-through), a register counts only when every path reaches a write of it before
  a call (bl / blx clobber r1..r3) or the function entry. So a write before a conditional branch
  (EU 3104C4 `mov r2, #0`, shared by the two calls after `beq`) and writes in both predecessors
  of a call at a merge point (EU 625808 `mvnge r2, #0` / 625818 `mvn r2, #0`) are seen;
- condition codes: a predicated instruction (`moveq r2, #7`, `blne`) executes on a path only when
  the condition facts known there imply its condition; otherwise the walk takes both outcomes (a
  predicated write is one reaching write and the walk goes on past it). Facts come from the
  edge taken into a block (`bge` taken: GE; its fall-through: LT; also `bxne` / `popeq {pc}`
  fall-through) and hold until a flag-setting instruction (cmp / cmn / tst / teq, an S-suffixed
  ALU op, vmrs APSR_nzcv, any call: AAPCS does not preserve NZCV across calls). So EU 625808
  `mvnge r2, #0; movge r0, r4; bge` is a definite write on the `bge`-taken edge, and a `blne`
  entered on an EQ edge is no clobber;
- register writes: every core destination, including both registers of `vmov rA, rB, dN`,
  `ldrd`, `umull` and the written-back base of `ldm rN!`, `ldr rT, [rN, #k]!` / `[rN], #k`;
- a write is not an argument when it belongs to the call target's load chain (`ldr r0, [r4]`;
  `ldr r3, [r0, #0xac]`) or when its value is read by something other than a call on a path from
  the write to this call (scratch: `ldrsb r1, [..]; cmp r1, #4`; a store on a branch that never
  reaches the call does not count); `mov rA, rX` into another argument register is a copy whose
  own reads on those paths are followed (`mov r2, #1; mov r1, r2`: both arguments; `mov r3, #0;
  movlt r0, r3; str r0, [..]`: a data use); the result of a flag-setting logical op (`orrs r3,
  r3, r6` / `ands` / `eors` / `bics` before `beq`) is a test, not an argument (an arithmetic
  `adds` / `subs` result is a value);
- a call through r1..r3 takes fewer register arguments than the target register's index.
Blocks not reachable from the entry (literal-pool words, dead code) are no predecessors and their
calls are not sites; switch tables (`addls pc, pc, rX, lsl #2` + `b` run, `ldrls pc, [pc, rX,
lsl #2]` + words) are followed, as many cases as the `cmp rX, #K` before them allows.

Sites are grouped by the call target's table offset (last `ldr rT, [rX, #o]`; Ghidra:
`*OBJ + o`). Within a group, sites whose r1 is the same constant on the ARM side (every reaching
write `mov`/`mvn r1, #imm`) and as Ghidra's second argument are paired first, whatever their
order (Ghidra prints the `beq` target of EU 3104D4 before its fall-through); the rest are
paired in order when the counts are equal, otherwise (a group whose ARM and Ghidra site counts
differ) every remaining ARM site setting more registers than the group's widest Ghidra call is
reported. A pair where the ARM sets r(k) with k >= the Ghidra argument count is a candidate (the
callee may still ignore it: check the callee). Float arguments (s0..) are not checked."""
import bisect
import json
import os
import re
import sys

ARGS = ("r0", "r1", "r2", "r3")
CLOBBER = ARGS + ("r12", "lr")
CCS = ("eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le")
COND = r"(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?"
LINE = re.compile(r"^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+(\S+)\s*(.*)$")
REG = r"(?:r\d+|sp|lr|pc)"
NEG = {"eq": "ne", "ne": "eq", "cs": "cc", "cc": "cs", "mi": "pl", "pl": "mi", "vs": "vc", "vc": "vs",
       "hi": "ls", "ls": "hi", "ge": "lt", "lt": "ge", "gt": "le", "le": "gt"}
# c -> conditions it implies (EQ: Z; HI: C & !Z; GT: !Z & N == V; ...)
IMPLIES = {"eq": ("ls", "le"), "hi": ("cs", "ne"), "gt": ("ge", "ne"), "cc": ("ls",), "lt": ("le",)}
# data-processing / multiply bases that take an S suffix (flag setting)
DP = r"mov|mvn|add|adc|sub|sbc|rsb|rsc|and|orr|eor|bic|mul|mla|lsl|lsr|asr|ror|rrx|umull|smull|umlal|smlal"
OP = re.compile(
    r"((?:%s)s?|mls|cmp|cmn|tst|teq|bl|blx|bx|b|(?:ldr|str)(?:ex)?(?:b|h|sb|sh|d)?t?|"
    r"(?:ldm|stm)(?:ia|ib|da|db|fd|ed|fa|ea)?|push|pop|clz|movw|movt|umaal|[su]xta?[bh]|[su]bfx|bf[ic]|"
    r"svc|mrs|msr|mrc|mcr|ldcl?|stcl?|cdp|pld|"
    r"v(?:ldr|str|ldm(?:ia|db)?|stm(?:ia|db)?|push|pop|mov|mrs|msr|cmpe?|add|sub|mul|div|neg|abs|sqrt|"
    r"n?mla|n?mls|nmul|fn?m[as]|cvtr?|sel))"
    r"(eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?(\.[\w.]+)?" % DP)

# a mnemonic outside the table above (coprocessor / media / saturating ops, mostly data words
# decoded as code): a trailing condition code; UNCOND lists the ones whose name only ends like one
GENERIC = re.compile(r"([a-z][a-z0-9]*?)(eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)(\.[\w.]+)?")
UNCOND = {"smmls", "smmlsr", "vcge", "vcgt", "vcle", "vclt", "vceq", "vtst", "vbsl", "vmlsl"}


def split_op(op):
    """(base mnemonic, condition or None): `mvnge` -> (mvn, ge), `vcmpels.f32` -> (vcmpe, ls),
    `ldrsheq` -> (ldrsh, eq), `teq` -> (teq, None), `bls` -> (b, ls); hs / lo -> cs / cc"""
    m = OP.fullmatch(op) or (op.split(".")[0] not in UNCOND and GENERIC.fullmatch(op))
    if not m:
        return op.split(".")[0], None
    c = m.group(2)
    c = {"hs": "cs", "lo": "cc", "al": None}.get(c, c)
    return m.group(1), c


def cond_of(op):
    return split_op(op)[1]


def executes(c, facts):
    """True / False when the condition facts decide whether condition c holds, else None"""
    if c is None:
        return True
    for f in facts:
        if f == c or c in IMPLIES.get(f, ()):
            return True
        n = NEG[c]
        if f == n or n in IMPLIES.get(f, ()):
            return False
    return None


def consistent(facts, more):
    return all(executes(g, facts) is not False for g in more)


def operands(args):
    """top-level comma-separated operands (a {reglist} / [address] stays one operand)"""
    out, cur, depth = [], "", 0
    for ch in args:
        if ch in "[{":
            depth += 1
        elif ch in "]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def is_reg(s):
    return re.fullmatch(REG, s) is not None


def writeback(args):
    """the base register a load / store writes back: `rN!, {..}`, `[rN, #k]!`, `[rN], #k`"""
    m = re.match(r"(%s)!" % REG, args) or re.search(r"\[(%s)[^\]]*\]!" % REG, args) \
        or re.search(r"\[(%s)\],\s*\S" % REG, args)
    return {m.group(1)} if m else set()


def dests(op, args):
    """every core register the instruction writes (r0..r12, sp, lr, pc)"""
    b, _ = split_op(op)
    ops = operands(args)
    if b.startswith(("ldm", "pop")):
        regs = re.search(r"\{([^}]*)\}", args)
        out = set(re.findall(REG, regs.group(1))) if regs else set()
        return out | writeback(args)
    if b.startswith("strex"):
        return ({ops[0]} if ops and is_reg(ops[0]) else set()) | writeback(args)
    if b.startswith(("str", "stm", "push", "vstr", "vstm", "vpush", "vldr", "vldm", "vpop", "pld")):
        return writeback(args) if b not in ("push", "vpush", "vpop") else set()
    if b in ("cmp", "cmn", "tst", "teq", "b", "bl", "blx", "bx", "svc", "mcr", "cdp", "msr") \
            or b.startswith(("stc", "ldc")):
        return set()
    if b == "vmov":
        out = set()
        for o in ops:                      # vmov rA, rB, dN / vmov rA, sN: the leading core registers
            if not is_reg(o):
                break
            out.add(o)
        return out if len(out) < len(ops) else set()
    if b == "vmrs":
        return {ops[0]} if ops and is_reg(ops[0]) else set()
    if b.startswith("v"):
        return set()
    if b == "mrc":
        return {ops[2]} if len(ops) > 2 and is_reg(ops[2]) else set()
    if b.startswith("ldr"):
        out = {ops[0]} if ops and is_reg(ops[0]) else set()
        if b.startswith(("ldrd", "ldrexd")) and len(ops) > 1 and is_reg(ops[1]):
            out.add(ops[1])
        return out | writeback(args)
    out = {ops[0]} if ops and is_reg(ops[0]) else set()
    if b.rstrip("s") in ("umull", "smull", "umlal", "smlal") or b == "umaal":
        if len(ops) > 1 and is_reg(ops[1]):
            out.add(ops[1])
    return out


def written(op, args):
    """argument registers ("0".."3") an instruction writes"""
    return {r[1] for r in dests(op, args) if r in ARGS}


def writes(op, args, reg):
    """does the instruction write `reg` (any core register: the call target may be r12 / lr)"""
    return reg in dests(op, args)


def reads(op, args, reg):
    """does the instruction read `reg` (e.g. "r2")"""
    def has(s):
        return re.search(r"\b%s\b" % reg, s) is not None
    b, _ = split_op(op)
    ops = operands(args)
    if b.startswith(("pop", "ldm", "vldm", "vpop")):
        return re.match(r"%s!?," % reg, args) is not None          # the base register only
    if b.startswith(("push", "stm", "str", "vstr", "vstm", "vpush", "cmp", "cmn", "tst", "teq", "movt",
                     "umlal", "smlal", "umaal")):
        return has(args)                                             # every operand is a source
    if b == "vmov":
        d = dests(op, args)
        return any(has(o) for o in ops[len(d):])                    # after the core destinations
    if b.startswith("v") and re.match(r"[sd]\d", args):
        return has(args)                                             # VFP destination: core registers are sources
    if b.startswith(("umull", "smull", "ldrd", "ldrexd")):
        return any(has(o) for o in ops[2:])                          # two destinations
    return any(has(o) for o in ops[1:])                              # destination, sources


def sets_flags(op, args):
    """the instruction (when it executes) changes the condition flags: compares, S-suffixed ALU
    ops, vmrs APSR_nzcv, msr of the flags, and calls (AAPCS: NZCV not preserved)"""
    b, _ = split_op(op)
    if b in ("cmp", "cmn", "tst", "teq", "bl", "blx"):
        return True
    if re.fullmatch(r"(?:%s)s" % DP, b):
        return True
    if b == "vmrs" and args.lower().startswith("apsr"):
        return True
    return b == "msr"


def flag_only(op, args):
    """a flag-setting logical op (`orrs r3, r3, r6` / `ands` / `eors` / `bics` before `beq`): a test
    whose register result is incidental. Arithmetic S ops (`adds`, `subs`, `muls`, shifts) keep
    their value (`adds r2, r2, #1` passed as an argument); `movs` / `mvns` copies stay too."""
    return re.fullmatch(r"(?:and|orr|eor|bic)s", split_op(op)[0]) is not None


def is_call(op, args):
    """bl / blx (immediate or register): consumes r0..r3, clobbers r1..r3, defines r0"""
    return split_op(op)[0] in ("bl", "blx")


def is_indirect(op, args):
    """indirect call site: blx rN, or a tail bx rN (N != lr)"""
    return split_op(op)[0] in ("blx", "bx") and re.fullmatch(r"r\d+", args) is not None and args != "lr"


def branch_target(op, args):
    if split_op(op)[0] == "b":
        m = re.match(r"0x([0-9a-f]+)", args)
        if m:
            return int(m.group(1), 16)
    return None


def jumps_away(op, args):
    """control leaves without falling through when the instruction executes: b, bx, a pop / ldm of
    pc, a write of pc (mov / ldr / add / sub pc, ..)"""
    b, _ = split_op(op)
    if b in ("b", "bx"):
        return True
    if b.startswith(("pop", "ldm")) and re.search(r"\{[^}]*\bpc\b", args):
        return True
    return b in ("mov", "ldr", "add", "sub") and args.startswith("pc,")


def ends_flow(op, args):
    """no fall-through after this instruction (unconditional branch / return / tail jump)"""
    return jumps_away(op, args) and cond_of(op) is None


def jump_table(cfg_ops, addrs, pos, i, word):
    """indices of the targets of a switch at instruction i: `addls pc, pc, rX, lsl #2` followed by
    a run of `b` instructions (the default first), or `ldrls pc, [pc, rX, lsl #2]` followed by
    address words; a `cmp rX, #K` just before bounds it to K + 1 cases"""
    op, args = cfg_ops[i]
    m = (re.fullmatch(r"add" + COND, op) and re.match(r"pc,\s*pc,\s*(r\d+),\s*lsl #2$", args)) \
        or (re.fullmatch(r"ldr" + COND, op) and re.match(r"pc,\s*\[pc,\s*(r\d+),\s*lsl #2\]$", args))
    if not m:
        return []
    idx, bound = m.group(1), None
    for j in range(i - 1, max(-1, i - 5), -1):
        o, a = cfg_ops[j]
        mc = re.fullmatch(r"(r\d+),\s*#(0x[0-9a-f]+|\d+)", a) if split_op(o) == ("cmp", None) else None
        if mc and mc.group(1) == idx:
            bound = int(mc.group(2), 0) + 1
            break
        if writes(o, a, idx) or sets_flags(o, a):
            break
    out = []
    if op.startswith("add"):
        j = i + 1
        while j < len(cfg_ops) and cfg_ops[j][0] == "b" and (bound is None or j - i <= bound + 1):
            out.append(j)
            j += 1
    else:
        j = i + 2
        while j < len(cfg_ops) and word(addrs[j]) in pos and (bound is None or j - i - 2 < bound):
            out.append(pos[word(addrs[j])])
            j += 1
    return out


class Cfg:
    """basic blocks of one function: instructions in address order, with predecessor and
    successor indices (calls do not end blocks; they are handled by the walks). Blocks not
    reachable from the entry (literal-pool words decoded as instructions, dead code) are in no
    predecessor list and not in `live`."""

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
        self.live = live = {0}
        todo = [0]
        while todo:
            for x in self.succ[todo.pop()]:
                if x not in live:
                    live.add(x)
                    todo.append(x)
        for b, ss in enumerate(self.succ):
            if b in live:
                for x in ss:
                    self.pred[x].append(b)
        # the entry segment of a block: up to and including its first flag-setting instruction,
        # where the facts of the edge taken into the block still hold
        self.first_setter = []
        for b in range(len(self.lead)):
            s, e = self.block_range(b)
            self.first_setter.append(next((k for k in range(s, e) if sets_flags(*self.ops[k])), e))

    def block_range(self, b):
        s = self.lead[b]
        e = self.lead[b + 1] if b + 1 < len(self.lead) else len(self.addrs)
        return s, e

    def edge_cond(self, p, b):
        """the condition known to hold on the edge p -> b (a conditional branch taken, or the
        fall-through of a conditional jump), or None"""
        e = self.block_range(p)[1] - 1
        op, args = self.ops[e]
        c = cond_of(op)
        if c is None or e in self.tables:
            return None
        t = branch_target(op, args)
        taken = t is not None and t in self.pos and self.block_of[self.pos[t]] == b
        fall = e + 1 < len(self.ops) and self.block_of[e + 1] == b
        if taken and not fall:
            return c
        if fall and not taken and jumps_away(op, args):
            return NEG[c]
        return None

    def succs(self, k):
        op, args = self.ops[k]
        out = []
        t = branch_target(op, args)
        if t is not None and t in self.pos:
            out.append(self.pos[t])
        out += self.tables.get(k, [])
        if not ends_flow(op, args) and k + 1 < len(self.ops):
            out.append(k + 1)
        return out

    def reaching(self, i, reg):
        """the writes of `reg` reaching instruction i: a set of instruction indices, plus None when a
        path reaches a call (r1..r3 clobbered) or the function entry without a write. Path state:
        `after` = condition facts holding after instruction k, `entry` = the facts of the chosen
        edge into the block (valid up to its first flag setter), `via` = that predecessor."""
        out, seen = set(), set()
        c0 = cond_of(self.ops[i][0])
        stack = [(self.block_of[i], i - 1, frozenset([c0] if c0 else ()), None, None)]
        while stack:
            b, k, after, entry, via = stack.pop()
            s, e = self.block_range(b)
            fs = self.first_setter[b]
            if via is None and k <= fs:
                # the entry segment (up to the first flag setter): choose the edge into the block;
                # its facts hold before every instruction up to fs, the facts after k as well when
                # k < fs (no setter between), so an edge contradicting them is not a path
                if s == 0 or not self.pred[b]:
                    stack.append((b, k, after, frozenset(), -1))
                for p in self.pred[b]:
                    ec = self.edge_cond(p, b)
                    en = frozenset([ec] if ec else ())
                    if k >= fs or consistent(after, en):
                        stack.append((b, k, after, en, p))
                continue
            done = False
            while k >= s:
                op, args = self.ops[k]
                c = cond_of(op)
                setter = sets_flags(op, args)
                before = (entry if entry is not None and k <= fs else frozenset()) | (after if not setter else frozenset())
                ex = executes(c, before)
                if ex is False:
                    k -= 1
                    continue
                call = is_call(op, args)
                if (call and reg in CLOBBER) or writes(op, args, reg):
                    out.add(None if call and reg != "r0" else k)
                    if ex:
                        done = True
                        break
                    after = after | {NEG[c]}             # the path on which it did not execute
                elif jumps_away(op, args) and k != e - 1:   # (the block's own last branch is the edge taken)
                    if ex:
                        done = True                      # a block-internal exit taken: not on a path to i
                        break
                    after = after | {NEG[c]}
                elif setter:
                    after = frozenset()
                k -= 1
                if via is None and k <= fs:
                    stack.append((b, k, after, entry, via))
                    done = True
                    break
            if done:
                continue
            if via == -1:
                out.add(None)                            # the function entry (incoming registers) / unknown predecessor
            elif via is not None:
                nf = after | (entry or frozenset())
                key = (via, nf)
                if key not in seen:
                    seen.add(key)
                    stack.append((via, self.block_range(via)[1] - 1, nf, None, None))
        return out

    def other_consumer(self, d, reg, target, within=None, depth=0):
        """is the value the write at index d puts in `reg` read by something other than a call on a
        path from d to the call at `target` (within=None), or within the region `within` (a copy's
        reads, on the paths of the value it copies)? A `mov rA, reg` copy into another argument
        register is followed through rA instead (`mov r2, #1; mov r1, r2`: both arguments; `mov r3,
        #0; movlt r0, r3; str r0, [..]`: a data use)."""
        if depth > 4:
            return True
        region, edges, stack = set(), {}, list(self.succs(d))
        while stack:
            k = stack.pop()
            if k in region:
                continue
            region.add(k)
            op, args = self.ops[k]
            if k == target or is_call(op, args) or is_indirect(op, args) \
                    or (writes(op, args, reg) and cond_of(op) is None):
                edges[k] = []                    # consumed by a call / overwritten: the value ends here
                continue
            edges[k] = self.succs(k)
            stack.extend(edges[k])
        if within is None:
            on = {target} if target in region else set()
            grew = True
            while grew:
                grew = False
                for k in region:
                    if k not in on and any(x in on for x in edges[k]):
                        on.add(k)
                        grew = True
        else:
            on = region & within
        for k in sorted(on):
            op, args = self.ops[k]
            if k == target or is_call(op, args) or is_indirect(op, args) or not reads(op, args, reg):
                continue
            m = re.fullmatch(r"r([0-3]),\s*(r\d+)", args)
            if re.fullmatch(r"mov" + COND, op) and m and m.group(2) == reg and m.group(1) != reg[1:] \
                    and not self.other_consumer(k, "r" + m.group(1), target, within if within is not None else on, depth + 1):
                continue
            return True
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
            m = split_op(op)[0] in ("mov", "mvn") and re.fullmatch(r"r\d+,\s*#(-?(?:0x[0-9a-f]+|\d+))", args)
            if not m:
                return None
            v = int(m.group(1), 0)
            vals.add(~v if op.startswith("mvn") else v)
        return vals.pop() if len(vals) == 1 else None


def arm_sites(dis, eu, end):
    """[(addr, number of argument registers set up, target table offset or None, r1 constant or None)]
    for every indirect call in a reachable block of EU eu..end"""
    cfg = Cfg(dis, eu, end)
    sites = []
    for i, (op, args) in enumerate(cfg.ops):
        if not is_indirect(op, args) or cfg.block_of[i] not in cfg.live:
            continue
        chain = cfg.chain(i, args)
        live = set()
        for r in ARGS:
            if r == args:
                continue
            defs = cfg.reaching(i, r)
            if not defs or None in defs:
                continue
            if any(d in chain or flag_only(*cfg.ops[d]) or cfg.other_consumer(d, r, i) for d in defs):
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
    """[(argument count, call text, table offset or None, second-argument literal or None)]: the
    `(**(code **)(..))(..)` / `(*(code *)..)(..)` calls, and calls through a variable declared
    `code *pcVarN` (`(*pcVar13)(piVar3,0)`: the member-function-pointer calls, EU 13A960; their
    table offset is unknown)"""
    res = []
    fnvars = set(re.findall(r"\bcode\s*\*\s*(\w+)\s*;", text))
    calls = list(CALL.finditer(text))
    if fnvars:
        calls += list(re.finditer(r"\(\*(?:%s)\)(?=\s*\()" % "|".join(map(re.escape, sorted(fnvars))), text))
        calls.sort(key=lambda m: m.start())
    for mm in calls:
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
        if mm.re is not CALL:
            off = None                           # (*pcVarN)(..): a function pointer variable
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
        unequal = len(ao) != len(go)
        widest = max(go, key=lambda y: y[0])    # the group's widest Ghidra call, before any pairing
        n_len += unequal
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
        # 2. the rest in order (equal counts), else every remaining ARM site wider than the group
        if not unequal:
            pairs += list(zip(ao, go))
        else:
            pairs += [(x, widest) for x in ao if x[1] > widest[0]]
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
