#!/usr/bin/env python3
"""route_gate.py -- one-command real-game regression check (docs/specs/SPEC-route-gate.md)

  tools/route_gate.sh check [ROUTE|SET ...] [--runs N] [--variant 'VAR=val ...'] [--pairs N] [--strict-class]
                            [--bin PATH] [--keep]
  tools/route_gate.sh save  [ROUTE ...] [--accept-class NAME [--run DIR]] [--rebaseline] [--runs N]
  tools/route_gate.sh list

Runs scripted routes (tools/routes/NAME.route: ALBW_PRESS / ALBW_ROUTE inputs, expected and forbidden log
lines) headless (SDL offscreen, llvmpipe) in a fully isolated environment (env -i, its own HOME / XDG_* /
save / state / shader-cache folders under build/route-gate/<stamp>/), and gives each route a verdict:

  1. exit status 0 and "route: quit" reached; no forbidden line (crash, FAILED, unknown step, hash or save-state
     failure, stub call); every expect= line
  2. hash=classes: the ALBW_INTERP_HASH file is complete, its first <prefix> lines match the recorded prefix and
     the whole file is one of the recorded outcome classes (tools/routes/NAME.classes, per GL renderer).
     Prefix match + unlisted file = UNDECIDED: the route is run again (up to --runs); exit 3 if no run lands
     in a listed class (look at the contact sheet, then `save NAME --accept-class E`).
  3. save=compare: the game's own save files are valid (sizes, CRCs, backup/latest) and equal, under the mask,
     to tools/routes/NAME.save; save=unchanged: equal to the save the route started from (from=ROUTE).
  4. check=ssstress: every save-state request saved, the load loaded, no temp files left, address space and
     open files did not grow over the route's limits (sampled from /proc on each save).

Sets: quick = r7000; states = ss ssfresh; bugs = death death_quit ssstress; all = every route not marked experimental;
default (no ROUTE) = vane. Exit status: 0 PASS, 1 FAIL, 2 setup / no reference, 3 UNDECIDED.

Environment: ALBW_ROM (else ~/.config/albw-port/rom_path; nothing else there is read), ALBW_GATE_BIN (default
build/albw), ALBW_GATE_REF (reference store, default ${XDG_DATA_HOME:-~/.local/share}/albw-route-gate: raw
hash files, shots and saves; ROM-derived, never committed), ALBW_GATE_TIMEOUT_SCALE (default 1).
Linux (WSL) only: the game is never launched on Windows. Standard library only.
"""
import argparse
import dataclasses
import datetime
import hashlib
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROUTES = os.path.join('tools', 'routes')
SETS = {'quick': ['r7000'], 'states': ['ss', 'ssfresh'], 'bugs': ['death', 'death_quit', 'ssstress']}
DEFAULT = ['vane']
DEFAULT_FORBID = [r'==== ALBW crash', r'^route: FAILED', r'^route: unknown step', r'interp-hash-fail:',
                  r'interp-verify-fail:',
                  r'stub \S+ called', r'Save state \d+ failed', r'Cannot (save|load) state']
# variables the isolated environment owns: a route's env= cannot set them
OWNED = {'PATH', 'HOME', 'USER', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_STATE_HOME', 'XDG_CACHE_HOME',
         'XDG_RUNTIME_DIR', 'ALBW_DATA_DIR', 'ALBW_ROM', 'ALBW_SAVE_DIR', 'ALBW_STATE_DIR', 'ALBW_LAYOUT_CFG',
         'ALBW_PROGRAM_CACHE', 'ALBW_PROGRAM_BIN', 'ALBW_TEXTURE_PACK', 'ALBW_SHOT_DIR', 'ALBW_INTERP_HASH',
         'ALBW_PRESS', 'ALBW_ROUTE', 'ALBW_SHOT', 'LD_LIBRARY_PATH', 'LD_PRELOAD', 'WSLENV', 'ALBW_INPUT_CFG'}
# path-valued variables the game reads (files or folders it writes or reads): a route's env= value names a path
# in the run folder (a relative one is taken from there), never outside it (Codex review F7). Any other
# variable whose value looks like a path ("/" or "~" in it) must be an absolute path in the run folder.
PATH_VARS = {'ALBW_PROFILE', 'ALBW_LOG_FILE', 'ALBW_CRASH_LOG', 'ALBW_RECORD', 'ALBW_REPLAY', 'ALBW_AUDIO_WAV',
             'ALBW_TEX_DUMP_DIR', 'ALBW_ROMFS_DIR', 'ALBW_INTERP_VERIFY_DUMP', 'ALBW_QOL_SCRIPT', 'ALBW_EXE',
             'ALBW_EFT_DUMP', 'ALBW_H3D_DUMP_BIN', 'ALBW_DUMP_DVLB', 'ALBW_TOUCH_DEVICE', 'ALBW_SS_CONVERT_LOG',
             'ALBW_UPD_BOOT_MARKER', 'ALBW_UPD_REQ_FILE', 'ALBW_INTERP_CAMTRACE'}
PASS, FAIL, UNDECIDED, SETUP = 'PASS', 'FAIL', 'UNDECIDED', 'SETUP'


class RouteError(Exception):
    pass


# ----------------------------------------------------------------------------------------- route files
@dataclasses.dataclass
class Route:
    name: str
    desc: str = ''
    press: str = ''
    route: str = ''
    env: dict = dataclasses.field(default_factory=dict)
    shots: str = ''
    timeout: int = 1500
    expect: list = dataclasses.field(default_factory=list)
    forbid: list = dataclasses.field(default_factory=list)
    end_after: object = None   # the log's end: the lines after the last one matching it (expect_end / forbid_end)
    expect_end: list = dataclasses.field(default_factory=list)
    forbid_end: list = dataclasses.field(default_factory=list)
    hash: str = 'off'
    lines: int = 0
    prefix: int = 2667
    save: str = 'off'
    from_route: str = ''
    state: str = ''
    save_patch: dict = dataclasses.field(default_factory=dict)
    check: str = ''
    params: dict = dataclasses.field(default_factory=dict)
    experimental: bool = False


INT_KEYS = {'timeout', 'lines', 'prefix', 'saves', 'loads', 'vm_growth_mb', 'fd_growth'}


def _expand_press(v, root):
    if not v.startswith('@'):
        return v
    path, _, n = v[1:].rpartition(':')
    if not path or not n.isdigit():
        path, n = v[1:], ''
    full = os.path.join(root, path)
    try:
        items = open(full).read().strip().split(',')
    except OSError as e:
        raise RouteError(f'press={v}: {e}')
    return ','.join(items[:int(n)] if n else items)


def parse_route(text, name, root=ROOT):
    r = Route(name=name)
    routes = []
    for no, raw in enumerate(text.splitlines(), 1):
        ln = raw.strip()
        if not ln or ln.startswith('#'):
            continue
        if '=' not in ln:
            raise RouteError(f'{name}.route:{no}: not key=value: {ln}')
        k, v = ln.split('=', 1)
        k, v = k.strip(), v.strip()
        try:
            if k == 'desc':
                r.desc = (r.desc + ' ' + v).strip()
            elif k == 'press':
                r.press = _expand_press(v, root)
            elif k == 'route':
                routes.append(v.strip(';'))
            elif k == 'env':
                ek, _, ev = v.partition('=')
                if not _ or not ek:
                    raise RouteError(f'{name}.route:{no}: env= needs VAR=value')
                r.env[ek] = ev
            elif k == 'shots':
                r.shots = v
            elif k in ('expect', 'forbid', 'expect_end', 'forbid_end'):
                getattr(r, k).append(re.compile(v, re.M))
            elif k == 'end_after':
                r.end_after = re.compile(v, re.M)
            elif k == 'hash':
                if v not in ('classes', 'record', 'off'):
                    raise RouteError(f'{name}.route:{no}: hash= classes, record or off')
                r.hash = v
            elif k == 'save':
                if v not in ('compare', 'unchanged', 'off'):
                    raise RouteError(f'{name}.route:{no}: save= compare, unchanged or off')
                r.save = v
            elif k == 'from':
                r.from_route = v
            elif k == 'state':
                if not re.fullmatch(r'[\w-]+:\d+', v):
                    raise RouteError(f'{name}.route:{no}: state=ROUTE:SLOT')
                r.state = v
            elif k == 'save_patch':
                for item in v.split():
                    a, eq, b = item.partition('=')
                    if not eq:
                        raise RouteError(f'{name}.route:{no}: save_patch= OFFSET=VALUE ...')
                    r.save_patch[int(a, 0)] = int(b, 0)
            elif k == 'check':
                if v not in ('ssstress',):
                    raise RouteError(f'{name}.route:{no}: check= ssstress')
                r.check = v
            elif k == 'experimental':
                r.experimental = v not in ('0', '', 'no')
            elif k in INT_KEYS:
                if k in ('timeout', 'lines', 'prefix'):
                    setattr(r, k, int(v))
                else:
                    r.params[k] = int(v)
            else:
                raise RouteError(f'{name}.route:{no}: unknown key {k}')
        except re.error as e:
            raise RouteError(f'{name}.route:{no}: bad regex: {e}')
        except ValueError as e:
            raise RouteError(f'{name}.route:{no}: {e}')
    r.route = ';'.join(routes)
    if r.hash == 'classes' and r.lines <= 0:
        raise RouteError(f'{name}.route: hash=classes needs lines=')
    if (r.expect_end or r.forbid_end) and r.end_after is None:
        raise RouteError(f'{name}.route: expect_end= / forbid_end= need end_after=')
    if r.save == 'unchanged' and not r.from_route:
        raise RouteError(f'{name}.route: save=unchanged needs from=')
    if r.check == 'ssstress':
        for k, d in (('saves', 1), ('loads', 0), ('vm_growth_mb', 64), ('fd_growth', 8)):
            r.params.setdefault(k, d)
        if r.params['saves'] < MIN_STRESS_SAMPLES:   # fewer saves: growth is never judged
            raise RouteError(f'{name}.route: check=ssstress needs saves= {MIN_STRESS_SAMPLES} or more')
    return r


def route_path(name, root, ext):
    return os.path.join(root, ROUTES, name + ext)


def list_routes(root=ROOT):
    d = os.path.join(root, ROUTES)
    return sorted(f[:-6] for f in os.listdir(d) if f.endswith('.route')) if os.path.isdir(d) else []


def load_route(name, root=ROOT):
    p = route_path(name, root, '.route')
    if not os.path.isfile(p):
        raise RouteError(f'no route {name} ({p})')
    return parse_route(open(p).read(), name, root)


def expand_targets(args, root=ROOT):
    names = list_routes(root)
    out = []
    for a in args or DEFAULT:
        if a == 'all':
            items = [n for n in names if not load_route(n, root).experimental]
        elif a in SETS:
            items = SETS[a]
        elif a in names:
            items = [a]
        else:
            raise RouteError(f'unknown route or set: {a} (routes: {" ".join(names)}; sets: all {" ".join(SETS)})')
        out += [i for i in items if i not in out]
    return out


# ----------------------------------------------------------------------------------------- classes
@dataclasses.dataclass
class Cls:
    name: str
    lines: int
    md5: str
    first_diff: str


@dataclasses.dataclass
class ClassBlock:
    renderer: str
    prefix_lines: int
    prefix_md5: str
    classes: list


def parse_classes(text):
    """renderer <key> / prefix <lines> <md5> / <NAME> <lines> <md5> <first line it differs from the previous>"""
    blocks, cur = {}, None
    for raw in text.splitlines():
        ln = raw.split('#', 1)[0].strip()
        if not ln:
            continue
        if ln.startswith('renderer '):
            cur = ClassBlock(ln[9:].strip(), 0, md10(b''), [])
            blocks[cur.renderer] = cur
            continue
        p = ln.split()
        if cur is None:
            raise RouteError(f'classes: "{ln}" before any renderer line')
        if p[0] == 'prefix' and len(p) == 3:
            cur.prefix_lines, cur.prefix_md5 = int(p[1]), p[2]
        elif len(p) == 4:
            cur.classes.append(Cls(p[0], int(p[1]), p[2], p[3]))
        else:
            raise RouteError(f'classes: bad line "{ln}"')
    return blocks


def format_classes(blocks, header=''):
    out = [header.rstrip()] if header else []
    for b in blocks.values():
        out += [f'renderer {b.renderer}', f'prefix {b.prefix_lines} {b.prefix_md5}']
        out += [f'{c.name} {c.lines} {c.md5} {c.first_diff}' for c in b.classes]
        out.append('')
    return '\n'.join(out)


CLASSES_HEADER = """# Outcome classes of this route's ALBW_INTERP_HASH file (tools/route_gate.py, SPEC-route-gate 4.2), per GL
# renderer (the log's "GL: vendor | renderer" without the version). prefix: md5 (10 hex) of hash-file lines
# 1..N, shared by every class; then NAME LINES md5-of-the-whole-file first-line-it-differs-from-the-previous.
# Written by `tools/route_gate.sh save NAME --accept-class X | --rebaseline`."""


def load_classes(name, root=ROOT):
    p = route_path(name, root, '.classes')
    return parse_classes(open(p).read()) if os.path.isfile(p) else {}


def load_save_expect(name, root=ROOT):
    """tools/routes/NAME.save (masked md5s + decoded facts, save_compare.make_expect); None when absent"""
    import save_compare
    p = route_path(name, root, '.save')
    if not os.path.isfile(p):
        return None
    try:
        return save_compare.parse_expect(open(p).read())
    except ValueError as e:
        raise RouteError(f'{name}.save: {e}')


def md10(data):
    return hashlib.md5(data).hexdigest()[:10]


def head_lines(data, n):
    if n <= 0:
        return b''
    lines = data.splitlines(True)
    return b''.join(lines[:n])


def first_diff(a, b):
    la, lb = a.splitlines(), b.splitlines()
    for i, (x, y) in enumerate(zip(la, lb), 1):
        if x != y:
            return i
    return None if len(la) == len(lb) else min(len(la), len(lb)) + 1


@dataclasses.dataclass
class Verdict:
    status: str
    cls: str = ''
    fp: str = ''
    why: str = ''


def classify(data, block, lines):
    n = data.count(b'\n')
    if n != lines:
        return Verdict(FAIL, fp=md10(data), why=f'hash file has {n} lines, the route makes {lines}')
    pm = md10(head_lines(data, block.prefix_lines))
    if pm != block.prefix_md5:
        return Verdict(FAIL, fp=md10(data), why=f'prefix (lines 1..{block.prefix_lines}) md5 {pm}, recorded '
                                                f'{block.prefix_md5}: a real change before the timing classes branch')
    fp = md10(data)
    for c in block.classes:
        if c.md5 == fp and c.lines == lines:
            return Verdict(PASS, cls=c.name, fp=fp)
    return Verdict(UNDECIDED, fp=fp, why=f'prefix matches, whole file {fp} is no recorded class')


def renderer_key(log):
    m = re.search(r'^GL: ([^|\n]+?) \| ([^|\n]+?) \|', log, re.M)
    if not m:
        return None
    ren = re.sub(r'\s*\(.*?\)', '', m.group(2)).strip()
    return f'{m.group(1).strip()} | {ren}'


def route_decision(statuses):
    if not statuses:
        return SETUP
    if FAIL in statuses:
        return FAIL
    if SETUP in statuses:
        return SETUP
    return PASS if PASS in statuses else UNDECIDED


def exit_code(route_results):
    if FAIL in route_results:
        return 1
    if SETUP in route_results:
        return 2
    if UNDECIDED in route_results:
        return 3
    return 0


def strict_pair_ok(base, var):
    """base / var: [(class, hash bytes)]; one same-class pair whose hash files are identical"""
    return any(cb == cv and hb == hv for cb, hb in base for cv, hv in var if cb)


def accept_class(blocks, renderer, name, data, lines, prev_hash=None):
    """add an UNDECIDED run's file as class NAME; prev_hash: the last listed class's hash file (for the
    first-differs column, '?' without it)"""
    blocks = {k: dataclasses.replace(v, classes=list(v.classes)) for k, v in blocks.items()}
    b = blocks.get(renderer)
    if b is None:
        raise RouteError(f'no classes recorded for renderer "{renderer}": use --rebaseline')
    if any(c.name == name for c in b.classes):
        raise RouteError(f'class {name} already exists')
    v = classify(data, b, lines)
    if v.status == FAIL:
        raise RouteError(f'not accepted: {v.why}')
    if v.status == PASS:
        raise RouteError(f'already class {v.cls}')
    fd = '-'
    if b.classes:
        fd = str(first_diff(prev_hash, data)) if prev_hash is not None else '?'
    b.classes.append(Cls(name, lines, md10(data), fd))
    return blocks


def rebaseline(blocks, renderer, datas, lines, prefix_lines):
    """a new block for renderer from fresh runs: the distinct files become classes A, B, ... in order"""
    blocks = dict(blocks)
    pms = {md10(head_lines(d, prefix_lines)) for d in datas}
    if len(pms) != 1:
        raise RouteError(f'the runs differ before line {prefix_lines + 1}: not a timing class, look first')
    for d in datas:
        if d.count(b'\n') != lines:
            raise RouteError(f'a run has {d.count(chr(10).encode())} hash lines, the route makes {lines}')
    seen = []
    for d in datas:
        if all(md10(d) != md10(s) for s in seen):
            seen.append(d)
    cls = []
    for i, d in enumerate(seen):
        name = chr(ord('A') + i)
        cls.append(Cls(name, lines, md10(d), '-' if i == 0 else str(first_diff(seen[i - 1], d))))
    blocks[renderer] = ClassBlock(renderer, prefix_lines, pms.pop(), cls)
    return blocks


# ----------------------------------------------------------------------------------------- log checks
def hash_summary(log):
    m = None
    for m in re.finditer(r'^interp-producer: [^\n]*?hash-summary lines=(\d+) .*?status=(\w+)', log, re.M):
        pass
    return (int(m.group(1)), m.group(2)) if m else None


def verify_summary(log):
    """the last interp verify-summary's status (ALBW_INTERP_VERIFY), None without one"""
    m = None
    for m in re.finditer(r'^interp-producer: [^\n]*?verify-summary [^\n]*?status=(\w+)', log, re.M):
        pass
    return m.group(1) if m else None


def _on(env, k):
    v = env.get(k)
    return bool(v) and v != '0'


def check_log(log, r, rc, env=None):
    """env: the variables the run was given (the route's env= and a --variant's; default the route's)"""
    env = r.env if env is None else env
    probs = []
    if rc != 0:
        probs.append(f'exit status {rc}')
    if not re.search(r'^route: quit at f=', log, re.M):
        probs.append('route never reached quit')
    for pat in [re.compile(p, re.M) for p in DEFAULT_FORBID] + r.forbid:
        m = pat.search(log)
        if m:
            start = log.rfind('\n', 0, m.start()) + 1
            end = log.find('\n', m.start())
            probs.append(f'forbidden: {log[start:end if end >= 0 else None].strip()[:200]}')
    for pat in r.expect:
        if not pat.search(log):
            probs.append(f'expected line missing: /{pat.pattern}/')
    if r.end_after is not None and (r.expect_end or r.forbid_end):   # in order: what the route ends with
        last = None
        for last in r.end_after.finditer(log):
            pass
        if last is None:
            probs.append(f'no line /{r.end_after.pattern}/: the end of the route is not checked')
        else:
            nl = log.find('\n', last.end())
            tail = log[nl + 1:] if nl >= 0 else ''
            for pat in r.expect_end:
                if not pat.search(tail):
                    probs.append(f'expected after the last /{r.end_after.pattern}/: /{pat.pattern}/')
            for pat in r.forbid_end:
                m = pat.search(tail)
                if m:
                    e = tail.find('\n', m.start())
                    line = tail[tail.rfind('\n', 0, m.start()) + 1:e if e >= 0 else None].strip()[:200]
                    probs.append(f'forbidden after the last /{r.end_after.pattern}/: {line}')
    if r.hash != 'off':
        hs = hash_summary(log)
        if hs is None:
            probs.append('no hash-summary line (ALBW_INTERP_HASH)')
        else:
            if hs[1] != 'COMPLETE':
                probs.append(f'hash-summary status={hs[1]}')
            if r.lines and hs[0] != r.lines:
                probs.append(f'hash-summary lines={hs[0]}, the route makes {r.lines}')
    if _on(env, 'ALBW_INTERP_VERIFY'):   # Codex review F11: verification asked for must have run and passed
        vs = verify_summary(log)
        if vs != 'PASS':
            probs.append(f'verify-summary status={vs}' if vs else
                         'no verify-summary line (ALBW_INTERP_VERIFY set, but the verification never ran)')
    return probs


def crash_excerpt(log, n=40):
    i = log.find('==== ALBW crash')
    return '\n'.join(log[i:].splitlines()[:n]) if i >= 0 else ''


# ----------------------------------------------------------------------------------------- stress check
@dataclasses.dataclass
class Sample:
    vm_kb: int
    rss_kb: int
    fds: int
    save: int = 0   # the save (1, 2, ...) whose "Saved state" line it was read after


def parse_proc_status(text, fds):
    def kb(k):
        m = re.search(rf'^{k}:\s*(\d+)', text, re.M)
        return int(m.group(1)) if m else 0
    return Sample(kb('VmSize'), kb('VmRSS'), fds)


# growth is judged from at least this many samples: then the early window (saves 2..half) and the late one
# (the last third, at least 3) never overlap; with fewer (4 samples: the last 3 took in save 2) a leak passed
MIN_STRESS_SAMPLES = 9
# an address-space level is judged when it has at least this many samples in each window
MIN_BAND_SAMPLES = 3


def stress_verdict(log, samples, state_files, p, unsampled=0):
    """unsampled: saves without a /proc sample of their own (read in one log chunk with a later save, or
    after the game ended); a /proc read that failed is a missing sample. A route of MIN_STRESS_SAMPLES saves
    or more needs that many samples and at most a quarter of its saves unsampled, or the growth is not judged
    (a problem: a host that starves the log reader must not turn the check into a PASS)"""
    probs = []
    saved = len(re.findall(r'^savestate: Saved state \d+', log, re.M))
    loaded = len(re.findall(r'^savestate: Loaded state \d+', log, re.M))
    if saved != p['saves']:
        probs.append(f'{saved} states saved, {p["saves"]} requested')
    if loaded != p['loads']:
        probs.append(f'{loaded} states loaded, {p["loads"]} requested')
    tmp = [f for f in state_files if '.tmp.' in f]
    if tmp:
        probs.append(f'temp files left in the state folder: {" ".join(tmp)}')
    if not any(f.endswith('.state') for f in state_files):
        probs.append('no .state file in the state folder')
    judged = p['saves'] >= MIN_STRESS_SAMPLES
    if len(samples) < p['saves'] - unsampled:
        probs.append(f'{len(samples)} /proc samples for {p["saves"]} saves ({unsampled} without their own)')
    elif judged and unsampled > p['saves'] // 4:
        probs.append(f'{unsampled} of {p["saves"]} saves without a /proc sample of their own (limit '
                     f'{p["saves"] // 4}): growth not judged')
    elif judged and len(samples) < MIN_STRESS_SAMPLES:
        probs.append(f'{len(samples)} /proc samples for {p["saves"]} saves: too few to judge growth '
                     f'(at least {MIN_STRESS_SAMPLES})')
    elif len(samples) >= MIN_STRESS_SAMPLES:
        g = stress_growth(samples, p['vm_growth_mb'])
        windows = f'saves 2..{g["half"]} and the last {g["tail"]} saves'
        if g['vm_mb'] is not None and g['vm_mb'] > p['vm_growth_mb']:
            probs.append(f'address space grew {g["vm_mb"]:.0f} MB at the {g["level_mb"]:.0f} MB level (lowest '
                         f'of saves 2..{g["half"]} -> lowest of the last {g["tail"]} saves; limit '
                         f'{p["vm_growth_mb"]} MB)')
        if g['shift']:
            lo, hi = g['shift']
            probs.append(f'address space grew: the {lo:.0f} MB level (saves 2..{g["half"]} only) gave way to '
                         f'{hi:.0f} MB (the last {g["tail"]} saves only; levels MB early/late: {g["levels"]})')
        elif g['vm_mb'] is None:
            probs.append(f'no address-space level seen at least {MIN_BAND_SAMPLES} times in both {windows} '
                         f'(levels MB early/late: {g["levels"]}): growth not judged')
        if g['fds'] > p['fd_growth']:
            probs.append(f'open files grew {g["fds"]} (limit {p["fd_growth"]})')
    return probs


def stress_bands(values_mb, gap_mb):
    """the sorted values split at every gap wider than gap_mb: [(low, high), ...] address-space levels"""
    bands = []
    for v in sorted(values_mb):
        if bands and v - bands[-1][1] <= gap_mb:
            bands[-1][1] = v
        else:
            bands.append([v, v])
    return [tuple(b) for b in bands]


def stress_growth(samples, gap_mb=64):
    """steady-state growth over the saves, between the early window (saves 2..half; save 1 allocates the save
    buffers once) and the late one (the last third, at least 3; not the later half, where a leak that starts
    after the middle kept the old floor: Codex review F8; one that starts in the last third is not seen).
    A sample is read after the "Saved state" line, before or after the save has freed its buffers: the address
    space has two levels about 230 MB apart (unspiked and spiked), and the poll decides which one each window
    sees (at 250 ms mostly unspiked, at 50 ms mostly spiked). Comparing the lowest value of each window mixed
    them (a spiked early window and one unspiked late sample hid a 250 MB leak; an unspiked early sample and a
    spiked late window failed a clean run). So the samples of both windows are split into levels at every gap
    wider than gap_mb (the growth limit: a step within it is measured, a wider one is a new level), and a level
    with MIN_BAND_SAMPLES samples in each window is judged: the lowest of its late samples against the lowest
    of its early ones (the largest growth of such levels). vm_mb is None when no level qualifies. shift: a
    level seen MIN_BAND_SAMPLES times only early lies below one seen that often only late (a leak about the
    size of the spike: its late unspiked level is the early spiked one). Not seen (SPEC 10.4): a leak about
    the spike's size (within gap_mb of it, roughly 165-293 MB) when the early window has MIN_BAND_SAMPLES
    spiked samples and the late one MIN_BAND_SAMPLES unspiked ones, and either the early window has no unspiked
    level or the late window no spiked one (the late unspiked samples land on the early spiked level and are
    judged ~0 growth; every other mix is caught by shift); the values cannot tell it
    from a poll that caught up. Future work: label the samples with a second /proc read after the save has
    freed its buffers. Also the floor and the largest spike (peak - floor), for #163."""
    half = max(2, len(samples) // 2)
    tail = max(3, (len(samples) - 1) // 3)
    assert len(samples) - tail >= half, 'early and late windows overlap: MIN_STRESS_SAMPLES samples first'
    early, late = samples[1:half], samples[-tail:]
    em, lm = [x.vm_kb / 1024 for x in early], [x.vm_kb / 1024 for x in late]
    vm, level, early_only, late_only, levels = None, None, [], [], []
    for lo, hi in stress_bands(em + lm, gap_mb):
        e = [v for v in em if lo <= v <= hi]
        l = [v for v in lm if lo <= v <= hi]
        levels.append(f'{lo:.0f}{"" if hi - lo < 1 else f"-{hi:.0f}"} {len(e)}/{len(l)}')
        if len(e) >= MIN_BAND_SAMPLES and len(l) >= MIN_BAND_SAMPLES:
            if vm is None or min(l) - min(e) > vm:
                vm, level = min(l) - min(e), min(e)
        elif len(e) >= MIN_BAND_SAMPLES and not l:
            early_only.append(lo)
        elif len(l) >= MIN_BAND_SAMPLES and not e:
            late_only.append(lo)
    floor = min(x.vm_kb for x in early)
    return {'half': half, 'tail': tail, 'vm_mb': vm, 'level_mb': level, 'levels': ', '.join(levels),
            'shift': (min(early_only), max(late_only)) if early_only and late_only and max(late_only) > min(early_only)
            else None,
            'fds': min(x.fds for x in late) - min(x.fds for x in early),
            'spike_mb': (max(x.vm_kb for x in samples[1:]) - floor) / 1024,
            'floor_mb': floor / 1024, 'peak_mb': max(x.vm_kb for x in samples) / 1024}


# ----------------------------------------------------------------------------------------- isolation
def find_rom(environ):
    """an absolute path (the game runs from the build tree): ALBW_ROM relative to the caller's folder,
    rom_path's contents relative to its own folder"""
    rom = environ.get('ALBW_ROM')
    if rom:
        return os.path.abspath(rom) if os.path.isfile(rom) else None
    cfg = environ.get('XDG_CONFIG_HOME') or os.path.join(environ.get('HOME', ''), '.config')
    try:
        p = open(os.path.join(cfg, 'albw-port', 'rom_path')).read().strip()
    except OSError:
        return None
    p = os.path.join(cfg, 'albw-port', p) if p else ''
    return os.path.abspath(p) if p and os.path.isfile(p) else None


def _in_run(run, k, v):
    """v as a path in the run folder (PATH_VARS: relative to it), else RouteError"""
    p = v if os.path.isabs(v) else os.path.join(run, v)
    base, real = os.path.realpath(run), os.path.realpath(p)
    if '~' in v or os.path.commonpath([base, real]) != base:
        raise RouteError(f'env= {k}={v}: a path outside the run folder {run} (isolation)')
    return p


def build_env(run, rom, tree, extra, hash_file, shots, press='', route=''):
    bad = sorted(set(extra) & OWNED)
    if bad:
        raise RouteError(f'env= cannot set {" ".join(bad)}: the gate owns them (isolation)')
    extra = dict(extra)
    for k, v in extra.items():
        if k in PATH_VARS and v:
            extra[k] = _in_run(run, k, v)
        elif '/' in v or '~' in v:
            if not os.path.isabs(v):
                raise RouteError(f'env= {k}={v}: a path-like value must be absolute, in the run folder (isolation)')
            _in_run(run, k, v)
    j = lambda *p: os.path.join(run, *p)  # noqa: E731
    for d in ('home', 'cfg', 'data', 'state', 'cache', 'run', 'save', 'states', 'shots', 'adata'):
        os.makedirs(j(d), exist_ok=True)
    os.chmod(j('run'), 0o700)
    env = {'PATH': '/usr/bin:/bin', 'HOME': j('home'), 'USER': 'routegate', 'XDG_CONFIG_HOME': j('cfg'),
           'XDG_DATA_HOME': j('data'), 'XDG_STATE_HOME': j('state'), 'XDG_CACHE_HOME': j('cache'),
           'XDG_RUNTIME_DIR': j('run'), 'ALBW_DATA_DIR': j('adata'), 'ALBW_ROM': rom, 'ALBW_SAVE_DIR': j('save'),
           'ALBW_STATE_DIR': j('states'), 'ALBW_LAYOUT_CFG': j('cfg', 'layout.cfg'),
           'ALBW_INPUT_CFG': j('cfg', 'input.cfg'),
           'ALBW_PROGRAM_CACHE': j('cache', 'prog'), 'ALBW_PROGRAM_BIN': j('cache', 'progbin'),
           'ALBW_TEXTURE_PACK': j('none'), 'ALBW_SHOT_DIR': j('shots'), 'ALBW_NO_UPDATE_CHECK': '1',
           'ALBW_NO_POPUP': '1', 'ALBW_AUDIO': '0', 'ALBW_PLAYER_NAME': 'Link', 'SDL_VIDEO_DRIVER': 'offscreen',
           'LIBGL_ALWAYS_SOFTWARE': '1', 'ALBW_SPEED': '0', 'ALBW_RENDER_SCALE': '1', 'WSLENV': ''}
    sdl = os.path.join(tree, 'build', 'deps', 'sdl3-i686', 'lib')
    if os.path.isdir(sdl):
        env['LD_LIBRARY_PATH'] = sdl
    if hash_file:
        env['ALBW_INTERP_HASH'] = hash_file
    if shots:
        env['ALBW_SHOT'] = shots
    if press:
        env['ALBW_PRESS'] = press
    if route:
        env['ALBW_ROUTE'] = route
    env.update(extra)
    return env


def is_linux_elf(path):
    """only an ELF file is launched: WSL interop runs a PE file (ALBW.exe) as a Windows process, which gets
    none of the isolated variables (only WSLENV ones cross) and uses the signed-in user's profile"""
    try:
        with open(path, 'rb') as f:
            return f.read(4) == b'\x7fELF'
    except OSError:
        return False


def make_base(parent, stamp):
    """this invocation's own run folder: <stamp>, else <stamp>-2, -3, ... (created here, never shared)"""
    os.makedirs(parent, exist_ok=True)
    i = 1
    while True:
        d = os.path.join(parent, stamp if i == 1 else f'{stamp}-{i}')
        try:
            os.mkdir(d)
            return d
        except FileExistsError:
            i += 1


def take_lock(path):
    """an exclusive lock (flock) on path, held while the returned file stays open; None when another
    process holds it"""
    import fcntl
    os.makedirs(os.path.dirname(path), exist_ok=True)
    f = open(path, 'a')
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        return None
    return f


def running_instances(binary):
    """pids whose command line runs this build tree's binary"""
    out = []
    real = os.path.realpath(binary)
    for pid in os.listdir('/proc'):
        if not pid.isdigit():
            continue
        try:
            argv0 = open(f'/proc/{pid}/cmdline', 'rb').read().split(b'\0')[0].decode(errors='replace')
            exe = os.path.realpath(f'/proc/{pid}/exe')
        except OSError:
            continue
        if exe == real or os.path.realpath(argv0) == real:
            out.append(int(pid))
    return out


# ----------------------------------------------------------------------------------------- one run
@dataclasses.dataclass
class Run:
    route: str
    dir: str
    rc: int = 0
    secs: float = 0
    status: str = ''
    cls: str = ''
    fp: str = ''
    problems: list = dataclasses.field(default_factory=list)
    samples: list = dataclasses.field(default_factory=list)
    unsampled: int = 0
    renderer: str = ''
    hard: list = dataclasses.field(default_factory=list)   # problems that FAIL the run whatever its class
    env: dict = None   # the route's env= and the --variant's (None: the route's)
    judged: bool = False   # launched and judged (not a setup refusal before the launch)
    vm_growth_mb: int = 64   # the route's address-space limit (and level gap) for the stress report


STOP_EARLY = re.compile(rb'^(route: FAILED|route: unknown step|==== ALBW crash)', re.M)
SAVED = re.compile(rb'^savestate: Saved state \d+', re.M)


class SaveSampler:
    """/proc samples for the log's "Saved state" lines: one read per log chunk that has any (the saves in
    one chunk share the moment: the earlier ones count as unsampled, not as samples of their own), none for
    lines read after the game ended (unsampled)"""

    def __init__(self, read):
        self.read, self.samples, self.saves, self.unsampled = read, [], 0, 0

    def feed(self, chunk, alive=True):
        n = len(SAVED.findall(chunk))
        if not n:
            return
        self.saves += n
        s = self.read() if alive else None
        if s is not None:
            s.save = self.saves
            self.samples.append(s)
            self.unsampled += n - 1
        elif not alive:
            self.unsampled += n


def read_proc(pid):
    try:
        st = open(f'/proc/{pid}/status').read()
        return parse_proc_status(st, len(os.listdir(f'/proc/{pid}/fd')))
    except OSError:
        return None


def _kill_group(p):
    for sig in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.killpg(p.pid, sig)
        except OSError:
            return
        try:
            p.wait(timeout=5)
            return
        except subprocess.TimeoutExpired:
            pass


def launch(binary, rom, env, log_path, timeout, sample_saves=False):
    """run the game in its own process group. Reads the log as it grows: with sample_saves, /proc for the
    "Saved state" lines (SaveSampler; every 50 ms, then the rest of the log after the game ends); a failed or
    unknown route step or a crash stops the run 10 s later (the route is over; the crash handler has written
    its report), the time limit kills it. -> (rc, samples, secs, unsampled saves)"""
    t0 = time.time()
    stop_at, note = None, ''
    with open(log_path, 'wb') as log:
        p = subprocess.Popen([binary, '--rom', rom], env=env, cwd=os.path.dirname(os.path.dirname(binary)),
                             stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, start_new_session=True)
        sampler = SaveSampler(lambda: read_proc(p.pid))
        pos, rc = 0, None
        while rc is None:
            try:
                rc = p.wait(timeout=0.05 if sample_saves else 1)
            except subprocess.TimeoutExpired:
                pass
            if rc is not None:
                break
            with open(log_path, 'rb') as f:
                f.seek(pos)
                chunk = f.read()
            chunk = chunk[:chunk.rfind(b'\n') + 1]
            pos += len(chunk)
            if sample_saves:
                sampler.feed(chunk)
            if stop_at is None and STOP_EARLY.search(chunk):
                stop_at = time.time() + 10
            now = time.time()
            if now - t0 > timeout or (stop_at and now > stop_at):
                note = f'timeout after {timeout} s' if now - t0 > timeout else 'route over (failed step or crash)'
                _kill_group(p)
                rc = 124 if now - t0 > timeout else (p.returncode if p.returncode is not None else 125)
    if sample_saves:   # what the game wrote after the last read
        with open(log_path, 'rb') as f:
            f.seek(pos)
            sampler.feed(f.read(), alive=False)
    if note:
        with open(log_path, 'ab') as f:
            f.write(f'\n[route-gate: {note}: killed]\n'.encode())
    return rc, sampler.samples, time.time() - t0, sampler.unsampled


class Gate:
    def __init__(self, tree, binary, rom, ref, stamp, out=print, timeout_scale=1.0):
        self.tree, self.bin, self.rom, self.ref, self.out = tree, binary, rom, ref, out
        self.base = make_base(os.path.join(tree, 'build', 'route-gate'), stamp)
        self.scale = timeout_scale
        self.passed = {}   # (route, side) -> latest passing Run (inputs for from= / state=); side: base or var

    def ref_dir(self, route, renderer=None):
        return os.path.join(self.ref, route, renderer.replace(' | ', '_').replace(' ', '_')) if renderer \
            else os.path.join(self.ref, route)

    # a route that passed in this check gives its own save / state or none (never an older reference); the
    # variant runs of a --variant check take the variant run's, the baseline runs the baseline's
    def _input_save(self, name, side='base'):
        run = self.passed.get((name, side))
        p = os.path.join(run.dir, 'save') if run else os.path.join(self.ref, name, 'save')
        return p if os.path.isdir(os.path.join(p, 'savedata')) else None

    def _input_state(self, name, slot, side='base'):
        run = self.passed.get((name, side))
        p = os.path.join(run.dir if run else os.path.join(self.ref, name), 'states', f'slot{slot}.state')
        return p if os.path.isfile(p) else None

    def run_once(self, r, tag, variant=None, side='base'):
        d = os.path.join(self.base, f'{r.name}-{tag}')
        os.makedirs(d)   # tags are unique per invocation and the base is its own: never another run's folder
        run = Run(r.name, d)
        extra = dict(r.env)
        extra.update(variant or {})
        run.env = extra
        try:
            env = build_env(d, self.rom, self.tree, extra, os.path.join(d, 'hash.txt') if r.hash != 'off' else None,
                            r.shots, r.press, r.route)
        except RouteError as e:
            run.status, run.problems = SETUP, [str(e)]
            return run
        if r.from_route:
            src = self._input_save(r.from_route, side)
            if not src:
                run.status, run.problems = SETUP, [f'no save from route {r.from_route} (run it in the same check, '
                                                   f'or `save {r.from_route}` once)']
                return run
            shutil.copytree(src, os.path.join(d, 'save'), dirs_exist_ok=True)
            shutil.copytree(src, os.path.join(d, 'save-input'))
            if r.save_patch:
                import save_compare
                save_compare.patch_dir(os.path.join(d, 'save'), r.save_patch, slots=[0, 1, 2])
                shutil.rmtree(os.path.join(d, 'save-input'))
                shutil.copytree(os.path.join(d, 'save'), os.path.join(d, 'save-input'))
        if r.state:
            sr, slot = r.state.split(':')
            st = self._input_state(sr, int(slot), side)
            if not st:
                run.status, run.problems = SETUP, [f'no state slot {slot} from route {sr}']
                return run
            shutil.copy(st, os.path.join(d, 'states', f'slot{slot}.state'))
        with open(os.path.join(d, 'cmd.txt'), 'w') as f:
            for k in sorted(env):
                f.write(f"{k}='{env[k]}'\n")
        run.rc, run.samples, run.secs, run.unsampled = launch(self.bin, self.rom, env, os.path.join(d, 'log.txt'),
                                               int(r.timeout * self.scale), r.check == 'ssstress')
        self.judge(r, run)
        return run

    def judge(self, r, run):
        d = run.dir
        log = open(os.path.join(d, 'log.txt'), 'rb').read().decode('utf-8', 'replace')
        run.renderer = renderer_key(log) or ''
        probs = check_log(log, r, run.rc, run.env)
        hard = list(probs)   # everything but the class verdict and a missing .save expectation (Codex review F1)
        status = PASS
        if r.hash == 'classes' and not os.path.isfile(os.path.join(d, 'hash.txt')):
            probs.append('no hash file (ALBW_INTERP_HASH): the class is not checked')
            hard.append(probs[-1])
        if r.hash != 'off' and os.path.isfile(os.path.join(d, 'hash.txt')):
            data = open(os.path.join(d, 'hash.txt'), 'rb').read()
            run.fp = md10(data)
            if r.hash == 'classes':   # also after a failed log check: the class is still worth knowing
                blocks = load_classes(r.name, self.tree)
                b = blocks.get(run.renderer)
                if probs:
                    run.cls = classify(data, b, r.lines).cls if b else ''
                elif b is None:
                    status = SETUP
                    probs.append(f'no classes recorded for renderer "{run.renderer}" '
                                 f'(tools/route_gate.sh save {r.name} --rebaseline)')
                else:
                    v = classify(data, b, r.lines)
                    run.cls = v.cls
                    if v.status != PASS:
                        status = v.status
                        probs.append(v.why)
                        for c in b.classes:   # hint only: where it leaves each class (local reference files)
                            ref = os.path.join(self.ref_dir(r.name, run.renderer), f'hash_{c.name}.txt')
                            if os.path.isfile(ref):
                                probs.append(f'hint: first differs from class {c.name} at line '
                                             f'{first_diff(open(ref, "rb").read(), data)}')
        if r.save != 'off':
            import save_compare
            sd = os.path.join(d, 'save')
            sp = save_compare.validate_dir(sd)
            no_expect = None
            if r.save == 'compare':
                exp = load_save_expect(r.name, self.tree)
                if exp is None:
                    no_expect = f'save: no tools/routes/{r.name}.save (tools/route_gate.sh save {r.name})'
                else:
                    sp += save_compare.check_expect(exp, sd)
                    raw = os.path.join(self.ref, r.name, 'save')
                    if sp and os.path.isdir(raw):   # name the fields against the raw reference
                        sp += ['vs reference: ' + x for x in save_compare.compare_dirs(raw, sd, self.rom)]
            else:
                sp += save_compare.compare_dirs(os.path.join(d, 'save-input'), sd, self.rom)
            probs += ['save: ' + x for x in sp]
            hard += ['save: ' + x for x in sp]
            if no_expect:   # a first `save`: setup, unless something else is wrong
                probs.append(no_expect)
                status = SETUP if status == PASS and not hard else status
        if r.check == 'ssstress':
            files = sorted(os.listdir(os.path.join(d, 'states')))
            run.vm_growth_mb = r.params['vm_growth_mb']
            sv = ['stress: ' + x for x in stress_verdict(log, run.samples, files, r.params, run.unsampled)]
            probs += sv
            hard += sv
            with open(os.path.join(d, 'samples.txt'), 'w') as f:
                for i, s in enumerate(run.samples, 1):
                    f.write(f'save {s.save or i}: VmSize {s.vm_kb} kB VmRSS {s.rss_kb} kB fds {s.fds}\n')
        if hard or (probs and status == PASS):   # a bad save or stress result FAILs an unlisted class too
            status = FAIL
        run.status, run.problems, run.hard, run.judged = status, probs, hard, True
        with open(os.path.join(d, 'verdict.txt'), 'w') as f:
            f.write(f'{status} class={run.cls or "-"} fp={run.fp or "-"} renderer={run.renderer}\n')
            f.write(''.join(p + '\n' for p in probs))
        if status in (FAIL, UNDECIDED):
            self.contact_sheet(d)

    def contact_sheet(self, d):
        shots = os.path.join(d, 'shots')
        if os.path.isdir(shots) and any(f.endswith('.ppm') for f in os.listdir(shots)):
            subprocess.run([sys.executable, os.path.join(self.tree, 'tools', 'contact_sheet.py'), shots,
                            os.path.join(d, 'sheet.png')], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def report(self, run):
        extra = ''
        if len(run.samples) >= MIN_STRESS_SAMPLES:
            g = stress_growth(run.samples, run.vm_growth_mb)
            growth = 'not judged' if g['vm_mb'] is None else f'{g["vm_mb"]:+.0f} MB'
            extra = (f' address space floor {g["floor_mb"]:.0f} MB, growth {growth}, peak {g["peak_mb"]:.0f} MB '
                     f'(+{g["spike_mb"]:.0f} MB while saving), fds {run.samples[0].fds}->{run.samples[-1].fds}')
        self.out(f'{run.route} {os.path.basename(run.dir).rsplit("-", 1)[-1]} {run.status} '
                 f'class={run.cls or "-"} fp={run.fp or "-"} exit={run.rc} {run.secs:.0f} s{extra}  ({run.dir})')
        for p in run.problems:
            self.out(f'    {p}')
        log = os.path.join(run.dir, 'log.txt')
        if os.path.isfile(log):
            ce = crash_excerpt(open(log, 'rb').read().decode('utf-8', 'replace'))
            if ce:
                self.out('    ' + ce.replace('\n', '\n    '))
        if os.path.isfile(os.path.join(run.dir, 'sheet.png')):
            self.out(f'    contact sheet: {os.path.join(run.dir, "sheet.png")}')

    def check_route(self, r, runs):
        results = []
        for i in range(1, max(1, runs) + 1):
            run = self.run_once(r, f'r{i}')
            self.report(run)
            results.append(run)
            if run.status != UNDECIDED:
                break
        st = route_decision([x.status for x in results])
        if st == PASS:
            self.passed[(r.name, 'base')] = next(x for x in results if x.status == PASS)
            und = [x for x in results if x.status == UNDECIDED]
            for x in und:
                self.out(f'    warning: {r.name} run {x.dir} landed in an unrecorded class {x.fp}')
        if r.check or r.from_route:
            self.out(f'    replay by hand: ALBW_PRESS=\'{r.press}\' ALBW_ROUTE=\'{r.route}\''
                     + ''.join(f' {k}=\'{v}\'' for k, v in r.env.items()))
        return st, results


def _cmd_check(a, gate, names, root):
    results = {}
    order = _order(names, root)
    for n in order:
        r = load_route(n, root)
        if a.variant:
            results[n] = _variant(a, gate, r)
        else:
            st, _ = gate.check_route(r, a.runs if r.hash == 'classes' else 1)
            results[n] = st
        gate.out(f'route-gate: {n} {results[n]}')
    overall = exit_code(list(results.values()))
    gate.out(f'route-gate: {"PASS" if overall == 0 else {1: "FAIL", 2: "SETUP", 3: "UNDECIDED"}[overall]} '
             f'({" ".join(f"{k}={v}" for k, v in results.items())})')
    return overall


def _variant(a, gate, r):
    var = dict(kv.split('=', 1) for kv in a.variant.split())
    statuses, base, vv, base_runs, var_runs = [], [], [], [], []
    for i in range(1, a.pairs + 1):
        out = {}
        t1 = threading.Thread(target=lambda: out.__setitem__('b', gate.run_once(r, f'base{i}')))
        t2 = threading.Thread(target=lambda: out.__setitem__('v', gate.run_once(r, f'var{i}', var, side='var')))
        t1.start(), t2.start(), t1.join(), t2.join()
        base_runs.append(out['b'])
        var_runs.append(out['v'])
        for k in ('b', 'v'):
            gate.report(out[k])
            statuses.append(out[k].status)
            hp = os.path.join(out[k].dir, 'hash.txt')
            (base if k == 'b' else vv).append((out[k].cls, open(hp, 'rb').read() if os.path.isfile(hp) else b''))
    st = FAIL if FAIL in statuses else SETUP if SETUP in statuses else UNDECIDED if UNDECIDED in statuses else PASS
    if st == PASS and a.strict_class and not strict_pair_ok(base, vv):
        gate.out('    strict: no baseline / variant pair in the same class with identical hash files')
        st = UNDECIDED
    if st == PASS:   # the inputs of a dependent route (state= / from=), per side
        gate.passed[(r.name, 'base')], gate.passed[(r.name, 'var')] = base_runs[0], var_runs[0]
    return st


def _order(names, root):
    """dependencies (from= / state=) first"""
    out = []

    def visit(n, stack=()):
        if n in out:
            return
        if n in stack:
            raise RouteError(f'route dependency loop at {n}')
        r = load_route(n, root)
        for dep in filter(None, [r.from_route, r.state.split(':')[0] if r.state else '']):
            if dep in names:
                visit(dep, stack + (n,))
        out.append(n)
    for n in names:
        visit(n)
    return out


def _why_not_saved(r, run, blocks, rebaseline_on):
    """'' when the run may become the reference (Codex review F2): it PASSed, or its only problems are an
    unlisted class or a renderer without classes while a block is (re)written, or a first save of a
    save=compare route (no .save yet); else the first reason it may not"""
    if not run.judged:   # refused before the launch: SETUP
        return f'{run.status}: ' + ('; '.join(run.problems) or 'not run')
    if run.hard:
        return run.hard[0]
    if run.status == PASS:
        return ''
    new_block = r.hash == 'classes' and (rebaseline_on or run.renderer not in blocks)
    for p in run.problems:
        if not (p.startswith(f'save: no tools/routes/{r.name}.save') or (new_block and _class_only(p))):
            return p
    return ''


def _swap_dir(src, dst):
    """dst becomes a copy of src as a whole: copied beside dst first, then renamed into place, so a copy that
    fails part-way leaves the old dst as it was"""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp, old = f'{dst}.new-{os.getpid()}', f'{dst}.old-{os.getpid()}'
    shutil.rmtree(tmp, ignore_errors=True)
    try:
        shutil.copytree(src, tmp)
    except BaseException:
        shutil.rmtree(tmp, ignore_errors=True)
        raise
    if os.path.lexists(dst):
        os.rename(dst, old)
    os.rename(tmp, dst)
    shutil.rmtree(old, ignore_errors=True)


def _write_file(path, data):
    """written beside path, then renamed over it"""
    tmp = f'{path}.new-{os.getpid()}'
    with open(tmp, 'wb') as f:
        f.write(data.encode() if isinstance(data, str) else data)
    os.replace(tmp, path)


def _cmd_save(a, gate, names, root):
    rc = 0
    for n in _order(names, root):
        r = load_route(n, root)
        if a.accept_class:
            rc |= _accept(a, gate, r, root)
            continue
        runs = [gate.run_once(r, f's{i}') for i in range(1, (a.runs if a.rebaseline else 1) + 1)]
        for run in runs:
            gate.report(run)
        blocks = load_classes(n, root) if r.hash == 'classes' else {}
        why = next((f'{x.dir}: {w}' for x in runs for w in [_why_not_saved(r, x, blocks, a.rebaseline)] if w), '')
        if why:
            gate.out(f'route-gate: {n}: not saved, the reference is unchanged ({why})')
            rc = 1
            continue
        good = runs[0]
        gate.passed[(n, 'base')] = good
        rd = gate.ref_dir(n, good.renderer)
        os.makedirs(rd, exist_ok=True)
        if r.hash == 'classes' and (a.rebaseline or good.renderer not in blocks):
            datas = [open(os.path.join(x.dir, 'hash.txt'), 'rb').read() for x in runs]
            blocks = rebaseline(blocks, good.renderer, datas, r.lines, r.prefix)
            for c in blocks[good.renderer].classes:
                _write_file(os.path.join(rd, f'hash_{c.name}.txt'), next(dd for dd in datas if md10(dd) == c.md5))
            _write_file(route_path(n, root, '.classes'), format_classes(blocks, CLASSES_HEADER))
            gate.out(f'route-gate: {n}: classes for "{good.renderer}" written: '
                     + ' '.join(f'{c.name}={c.md5}' for c in blocks[good.renderer].classes))
        if os.path.isdir(os.path.join(good.dir, 'shots')):
            _swap_dir(os.path.join(good.dir, 'shots'), os.path.join(rd, 'shots'))
        if r.save != 'off' or os.path.isdir(os.path.join(good.dir, 'save', 'savedata')):
            _swap_dir(os.path.join(good.dir, 'save'), os.path.join(gate.ref, n, 'save'))
        st = os.path.join(good.dir, 'states')
        if os.path.isdir(st) and os.listdir(st):
            _swap_dir(st, os.path.join(gate.ref, n, 'states'))
        if r.save == 'compare':
            import save_compare
            _write_file(route_path(n, root, '.save'),
                        f'# {n}: masked md5 (10 hex) of each save file and decoded facts after the route\n'
                        f'# (tools/save_compare.py; written by `tools/route_gate.sh save {n}`)\n'
                        + save_compare.make_expect(os.path.join(good.dir, 'save')))
            gate.out(f'route-gate: {n}: {os.path.relpath(route_path(n, root, ".save"), root)} written')
        gate.out(f'route-gate: {n}: reference in {rd}')
    return rc


def _accept(a, gate, r, root):
    rd = a.run or _latest_undecided(gate.tree, r.name)
    if not rd:
        gate.out(f'route-gate: {r.name}: no UNDECIDED run found (give --run DIR)')
        return 2
    vp = os.path.join(rd, 'verdict.txt')
    verdict = open(vp).read().splitlines() if os.path.isfile(vp) else []
    bad = [x for x in verdict[1:] if not _class_only(x)]
    if not verdict or not verdict[0].startswith(UNDECIDED) or bad:   # Codex review F1
        gate.out(f'route-gate: {r.name}: {rd} is not a clean UNDECIDED run (only an unlisted class may be wrong): '
                 f'not accepted' + ''.join(f'\n    {x}' for x in (bad or verdict[:1] or ['no verdict.txt'])))
        return 1
    data = open(os.path.join(rd, 'hash.txt'), 'rb').read()
    log = open(os.path.join(rd, 'log.txt'), 'rb').read().decode('utf-8', 'replace')
    ren = renderer_key(log)
    blocks = load_classes(r.name, root)
    prev = None
    if blocks.get(ren) and blocks[ren].classes:
        p = os.path.join(gate.ref_dir(r.name, ren), f'hash_{blocks[ren].classes[-1].name}.txt')
        prev = open(p, 'rb').read() if os.path.isfile(p) else None
    blocks = accept_class(blocks, ren, a.accept_class, data, r.lines, prev)
    with open(route_path(r.name, root, '.classes'), 'w', newline='\n') as f:
        f.write(format_classes(blocks, CLASSES_HEADER))
    os.makedirs(gate.ref_dir(r.name, ren), exist_ok=True)
    shutil.copy(os.path.join(rd, 'hash.txt'), os.path.join(gate.ref_dir(r.name, ren), f'hash_{a.accept_class}.txt'))
    gate.out(f'route-gate: {r.name}: class {a.accept_class} = {md10(data)} added for "{ren}"')
    return 0


def _class_only(problem):
    """a problem line of the class verdict alone (judge): the unlisted class, its hints, no classes yet"""
    return problem.startswith(('prefix matches, whole file ', 'hint: first differs from class ',
                               'no classes recorded for renderer '))


def _latest_undecided(tree, name):
    base = os.path.join(tree, 'build', 'route-gate')
    cands = []
    for stamp in sorted(os.listdir(base)) if os.path.isdir(base) else []:
        if not os.path.isdir(os.path.join(base, stamp)):   # the lock file
            continue
        for d in os.listdir(os.path.join(base, stamp)):
            p = os.path.join(base, stamp, d)
            if d.startswith(name + '-') and os.path.isfile(os.path.join(p, 'verdict.txt')) and \
                    open(os.path.join(p, 'verdict.txt')).readline().startswith(UNDECIDED):
                cands.append(p)
    return cands[-1] if cands else None


def main(argv=None, platform=None, environ=None):
    platform = platform or sys.platform
    environ = os.environ if environ is None else environ
    ap = argparse.ArgumentParser(prog='route_gate.sh', description=__doc__.split('\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    for c in ('check', 'save', 'list'):
        p = sub.add_parser(c)
        if c == 'list':
            continue
        p.add_argument('routes', nargs='*')
        p.add_argument('--runs', type=int, default=2)
        p.add_argument('--bin')
        p.add_argument('--keep', action='store_true', help='(runs are always kept under build/route-gate/)')
        if c == 'check':
            p.add_argument('--variant')
            p.add_argument('--pairs', type=int, default=1)
            p.add_argument('--strict-class', action='store_true')
        else:
            p.add_argument('--accept-class')
            p.add_argument('--run')
            p.add_argument('--rebaseline', action='store_true')
    a = ap.parse_args(argv)
    root = ROOT
    try:
        if a.cmd == 'list':
            for n in list_routes(root):
                r = load_route(n, root)
                print(f'{n:12} hash={r.hash:8} save={r.save:9}{" experimental" if r.experimental else ""}  {r.desc}')
            return 0
        names = expand_targets(a.routes, root)
    except RouteError as e:
        print(f'route-gate: {e}')
        return 2
    if not platform.startswith('linux'):
        print('route-gate: Linux (WSL) only: the game is never launched here; tools/save_compare.py can still '
              'judge saves copied from a run')
        return 2
    binary = os.path.abspath(a.bin or environ.get('ALBW_GATE_BIN') or os.path.join(root, 'build', 'albw'))
    if not os.path.isfile(binary):
        print(f'route-gate: no game binary {binary} (./build.sh first)')
        return 2
    rom = find_rom(environ)
    if not rom:
        print('route-gate: no ROM (set ALBW_ROM, or ~/.config/albw-port/rom_path)')
        return 2
    if not is_linux_elf(binary):
        print(f'route-gate: {binary} is not a Linux ELF binary (a Windows ALBW.exe would run through WSL interop '
              f'without the isolated folders): refused')
        return 2
    tree_lock = take_lock(os.path.join(root, 'build', 'route-gate', '.lock'))
    if tree_lock is None:
        print('route-gate: another check or save runs in this tree: not starting another')
        return 2
    others = running_instances(binary)
    if others:
        print(f'route-gate: {binary} already runs (pid {" ".join(map(str, others))}): not starting another')
        return 2
    ref = environ.get('ALBW_GATE_REF') or os.path.join(
        environ.get('XDG_DATA_HOME') or os.path.join(environ.get('HOME', '/root'), '.local', 'share'), 'albw-route-gate')
    ref_lock = take_lock(os.path.join(ref, '.lock')) if a.cmd == 'save' else tree_lock
    if ref_lock is None:
        print(f'route-gate: another save writes to {ref}: not starting')
        return 2
    stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
    gate = Gate(root, binary, rom, ref, stamp, out=lambda s: print(s, flush=True),
                timeout_scale=float(environ.get('ALBW_GATE_TIMEOUT_SCALE', '1')))
    print(f'route-gate: {a.cmd} {" ".join(names)} with {binary} (runs in {gate.base})', flush=True)
    try:
        return _cmd_check(a, gate, names, root) if a.cmd == 'check' else _cmd_save(a, gate, names, root)
    except RouteError as e:
        print(f'route-gate: {e}')
        return 2


if __name__ == '__main__':
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    sys.exit(main())
