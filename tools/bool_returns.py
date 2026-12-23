"""Which i386 / x86-64 functions return a C bool with undefined bits above %al (tools/boolret.py, GitHub #151).

returns_dirty_bool() follows the values in the registers along every path of a function. A value is a set of the kinds it
can have, one per path:
    CLEAN   the whole register is 0 or 1
    DIRTY   the low byte is 0 or 1, the bits above it are not known
    CALL    the result of a call, passed on as it came
    WIDE0   not a truth value, but the bits above the low byte are 0 (movzbl)
    OTHER   anything else
A function that can return DIRTY and otherwise anything but OTHER returns a bool: a caller that reads the whole %eax can
take false for true. An int function never leaves DIRTY in %eax, so its result is not changed by a zero-extending adapter."""
import re

CLEAN, DIRTY, CALL, WIDE0, OTHER = 'clean', 'dirty', 'call', 'wide0', 'other'
TRUTH = {CLEAN, DIRTY}
ANY = frozenset([OTHER])

REGISTERS = {}   # name -> (register, width in bytes)
for _r, _names in {'a': ('al', 'ax', 'eax', 'rax'), 'b': ('bl', 'bx', 'ebx', 'rbx'), 'c': ('cl', 'cx', 'ecx', 'rcx'),
                   'd': ('dl', 'dx', 'edx', 'rdx'), 'si': ('sil', 'si', 'esi', 'rsi'), 'di': ('dil', 'di', 'edi', 'rdi'),
                   'bp': ('bpl', 'bp', 'ebp', 'rbp')}.items():
    for _name, _width in zip(_names, (1, 2, 4, 8)):
        REGISTERS[_name] = (_r, _width)
for _n in range(8, 16):
    for _suffix, _width in (('b', 1), ('w', 2), ('d', 4), ('', 8)):
        REGISTERS['r%d%s' % (_n, _suffix)] = ('r%d' % _n, _width)
HIGH_BYTES = {'ah': 'a', 'bh': 'b', 'ch': 'c', 'dh': 'd'}
SAVED_BY_CALLS = {'b', 'si', 'di', 'bp', 'r12', 'r13', 'r14', 'r15'}   # (x86-64 may lose si / di: they only get OTHER sooner)

NO_RESULT = ('cmp', 'test', 'push', 'nop', 'bt', 'ucomis', 'comis', 'ptest', 'fuc', 'fuco', 'fco', 'fst', 'fld', 'int3',
             'cld', 'std', 'fxch', 'fnstcw', 'fldcw', 'prefetch', 'endbr')
IMPLICIT = {'cltd': 'd', 'cdq': 'd', 'cqto': 'd', 'cwtl': 'a', 'cwtd': 'd', 'cbtw': 'a', 'cltq': 'a', 'fnstsw': 'a'}
WIDE_MULDIV = re.compile(r'(mul|imul|div|idiv)[lqwb]?$')


def operands(arg):
    """the operands of an AT&T instruction: commas inside a memory operand's brackets do not count"""
    return [o.strip() for o in re.split(r',\s*(?![^()]*\))', arg)] if arg else []


def register(operand):
    return REGISTERS.get(operand[1:]) if operand.startswith('%') else None


def immediate(operand):
    m = re.fullmatch(r'\$(-?)(0x[0-9a-f]+|\d+)', operand)
    return None if not m else int(m.group(2), 0) * (-1 if m.group(1) else 1)


def byte_written(old, is_truth):
    """a register's kinds after its low byte was written"""
    clear_above = {CLEAN, WIDE0}
    if is_truth:
        return frozenset(CLEAN if k in clear_above else DIRTY for k in old)
    return frozenset(WIDE0 if k in clear_above else OTHER for k in old)


def combined(op, a, b):
    """and / or / xor of two whole registers"""
    if op == 'and' and (a == {CLEAN} or b == {CLEAN}):
        return frozenset([CLEAN])
    if op == 'and' and (a <= TRUTH or b <= TRUTH):   # anything & 0 or 1, in the low byte
        return frozenset([DIRTY])
    if not (a | b) <= TRUTH:
        return ANY
    return frozenset([CLEAN]) if a | b == {CLEAN} else frozenset([DIRTY])


def moved(op, src, src_kinds, width, old):
    value = immediate(src)
    if width == 1:
        return byte_written(old, value in (0, 1) or bool(src_kinds and src_kinds <= TRUTH))
    if value is not None:
        return frozenset([CLEAN]) if value in (0, 1) else ANY
    return src_kinds if src_kinds is not None and width >= 4 else ANY


def logic(op, src, src_reg, src_kinds, width, reg, old):
    value = immediate(src)
    if width == 1:
        src_truth = value in (0, 1) or bool(src_kinds and src_kinds <= TRUTH)
        if op == 'and':
            return byte_written(old, src_truth or old <= TRUTH)
        flipped_call = op == 'xor' and value == 1 and old == {CALL}   # `return !f();`, f a bool
        return byte_written(old, flipped_call or (src_truth and old <= TRUTH))
    if op == 'and' and value == 1:
        return frozenset([CLEAN])
    if value is not None:
        return old if value in (0, 1) and op != 'and' and old <= TRUTH else ANY
    if op == 'xor' and src_reg == reg:
        return frozenset([CLEAN])
    return combined(op, src_kinds, old) if src_kinds is not None else ANY


def step(op, arg, regs):
    """the registers' kinds after one instruction (no jump, no return)"""
    get = lambda r: regs.get(r, ANY)   # noqa: E731
    new = dict(regs)
    if op.startswith('call'):
        new = {r: k for r, k in regs.items() if r in SAVED_BY_CALLS}
        new['a'] = frozenset([CALL])
        return new
    if op.startswith('rep'):
        return {r: k for r, k in regs.items() if r not in ('a', 'c', 'si', 'di')}
    if op in IMPLICIT:
        new[IMPLICIT[op]] = ANY
        return new
    if op.startswith(NO_RESULT):
        return new
    ops = operands(arg)
    if WIDE_MULDIV.match(op) and len(ops) == 1:
        new['a'] = new['d'] = ANY
        return new
    if op.startswith(('xchg', 'cmpxchg', 'xadd', 'cpuid')):
        return {}
    if not ops:
        return new
    dst = register(ops[-1])
    if dst is None:
        if ops[-1][1:] in HIGH_BYTES:
            new[HIGH_BYTES[ops[-1][1:]]] = ANY
        return new
    reg, width = dst
    src = ops[0] if len(ops) == 2 else ''
    src_reg = register(src) if src else None
    src_kinds = get(src_reg[0]) if src_reg else None
    logic_op = re.fullmatch(r'(and|or|xor)[bwlq]?', op)
    if op.startswith('set'):
        new[reg] = byte_written(get(reg), True)
    elif op.startswith(('movzb', 'movzx')):
        truth = bool(src_kinds and src_kinds <= TRUTH)
        new[reg] = frozenset([CLEAN if truth else WIDE0]) if width >= 4 else ANY
    elif op.startswith('cmov'):
        new[reg] = get(reg) | (src_kinds or ANY)
    elif re.fullmatch(r'mov(abs)?[bwlq]?', op) and len(ops) == 2:
        new[reg] = moved(op, src, src_kinds, width, get(reg))
    elif logic_op and len(ops) == 2:
        new[reg] = logic(logic_op.group(1), src, src_reg and src_reg[0], src_kinds, width, reg, get(reg))
    elif op.startswith('shr') and immediate(src) == 31 and width == 4:
        new[reg] = frozenset([CLEAN])
    else:
        new[reg] = byte_written(get(reg), False) if width == 1 else ANY
    return new


def joined(a, b):
    """what is known where two paths meet"""
    return {r: a[r] | b[r] for r in a.keys() & b.keys()}


def returned_kinds(ins):
    """the kinds of %eax over every return of a function, or None when a jump cannot be followed.
    ins: [(mnemonic, operands, address)] in the order of the code"""
    at = {address: i for i, (_, _, address) in enumerate(ins)}
    known, todo, result = {0: {}}, [0], set()
    while todo:
        i = todo.pop()
        op, arg, _ = ins[i]
        after, following = known[i], []
        if op.startswith('ret'):
            if arg:
                return None   # pops its own arguments (a struct result): an adapter would unbalance the stack
            result |= after.get('a', ANY)
        elif op.startswith('j'):
            if arg.startswith('*'):
                return None
            target = at.get(int(re.match(r'(?:0x)?([0-9a-f]+)', arg).group(1), 16))
            if target is not None:   # else a tail call: that function's own result
                following.append(target)
            if not op.startswith('jmp'):
                following.append(i + 1)
        elif not op.startswith(('ud2', 'hlt')):
            after = step(op, arg, after)
            following.append(i + 1)
        for n in following:
            if n >= len(ins):
                continue
            state = joined(known[n], after) if n in known else after
            if n not in known or state != known[n]:
                known[n] = state
                todo.append(n)
    return result


def returns_dirty_bool(ins):
    kinds = returned_kinds(ins) if ins else None
    return bool(kinds) and DIRTY in kinds and OTHER not in kinds


def functions(disassembly, symbols):
    """[(names, instructions)] of an object. disassembly: llvm-objdump -d --no-show-raw-insn; symbols: llvm-objdump --syms.
    A function has every name at its address: a matched C++ source has its own name there besides func_<ADDR>."""
    names, section, out = {}, None, []
    for line in symbols.splitlines():
        m = re.match(r'^([0-9a-f]+) .{7} (\S+)\s+[0-9a-f]+ (?:\.hidden )?(\S+)$', line)
        if m:
            names.setdefault((m.group(2), int(m.group(1), 16)), set()).add(m.group(3))
    for line in disassembly.splitlines():
        m = re.match(r'^Disassembly of section (.+):$', line)
        if m:
            section = m.group(1)
            continue
        m = re.match(r'^([0-9a-f]+) <(.+)>:$', line)
        if m:
            out.append((names.get((section, int(m.group(1), 16)), set()) | {m.group(2)}, []))
            continue
        m = re.match(r'^\s+([0-9a-f]+):\s+(\S+)\s*(.*)$', line)
        if m and out:
            out[-1][1].append((m.group(2), m.group(3).split('#')[0].strip(), int(m.group(1), 16)))
    return out
