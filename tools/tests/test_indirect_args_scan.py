#!/usr/bin/env python3
"""Unit tests for tools/indirect_args_scan.py (BOOT_LOG 129 / 228): reaching argument-register
writes across the control-flow graph and the per-offset pairing of ARM and Ghidra call sites.
The fixtures are small llvm-objdump-style listings modeled on the two blind spots of the first
scanner: EU 00310390 (003103B4, `mov r2, #0` before the `beq` that splits two animation calls;
Ghidra prints the `beq` target first) and EU 006257DC (00625804, the call at the merge point of
two predecessors that each write r2 = -1). No ROM, no build, no disassembler.

  python3 tools/tests/test_indirect_args_scan.py
"""
import contextlib
import io
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import indirect_args_scan as ias  # noqa: E402  (import must not run the CLI)


def dis(text):
    """llvm-objdump lines from `addr: [word] mnemonic operands` (word 00000000 when omitted)"""
    lines = []
    for line in text.strip().splitlines():
        addr, rest = line.split(":", 1)
        rest = rest.strip()
        word = "00000000"
        if rest[:8].strip() and all(c in "0123456789abcdef" for c in rest[:8]) and rest[8:9] == " ":
            word, rest = rest[:8], rest[9:].strip()
        op, _, args = rest.partition(" ")
        lines.append("  %s: %s     \t%s\t%s" % (addr.strip(), word, op, args.strip()))
    return ias.Dis(lines)


def scan(listing, start, end, text):
    d = dis(listing)
    arm = ias.arm_sites(d, start, end)
    cands, _ = ias.match_sites(arm, ias.ghidra_sites(text))
    return arm, [(a[0], a[1], g[0]) for a, g in cands]


# EU 00310390 shape: r2 = 0 written once before `beq`, shared by the anim-4 / anim-6 calls
SHOP_ARM = """
1000: push {r4, r7, lr}
1004: mov r7, r0
1008: ldrb r0, [r0, #0xae8]
100c: cmp r0, #0
1010: beq 0x1034
1014: ldr r0, [r7]
1018: mov r2, #0
101c: mov r1, #5
1020: ldr r3, [r0, #0xac]
1024: mov r0, r7
1028: blx r3
102c: pop {r4, r7, pc}
1030: 00706e20 rsbseq r2, r0, r0, lsr #28
1034: ldr r0, [r7, #0xad8]
1038: mov r2, #0
103c: cmp r0, #2
1040: ldr r0, [r7]
1044: ldr r3, [r0, #0xac]
1048: beq 0x105c
104c: mov r1, #4
1050: mov r0, r7
1054: blx r3
1058: pop {r4, r7, pc}
105c: mov r1, #6
1060: mov r0, r7
1064: blx r3
1068: pop {r4, r7, pc}
"""
SHOP_GHIDRA = """
void func_x(int *param_1)
{
  if ((char)param_1[0x2ba] != '\\0') {
    (**(code **)(*param_1 + 0xac))(param_1,5,0);
    return;
  }
  if (param_1[0x2b6] == 2) {
    (**(code **)(*param_1 + 0xac))(param_1,6,0);
  }
  else {
    (**(code **)(*param_1 + 0xac))(param_1,4);
  }
}
"""

# EU 006257DC shape: blx at the merge of `mvnge r2, #0; bge` and the default `mvn r2, #0` path
WALK_ARM = """
2000: push {r4, r5, r6, lr}
2004: mov r4, r0
2008: ldrb r1, [r0, #0x857]
200c: ldr r0, [r0]
2010: cmp r1, #2
2014: add r5, r4, #2048
2018: ldr r3, [r0, #0xac]
201c: bne 0x2034
2020: ldrsb r1, [r5, #92]
2024: cmp r1, #4
2028: mvnge r2, #0
202c: movge r0, r4
2030: bge 0x2040
2034: mov r0, r4
2038: mvn r2, #0
203c: mov r1, #3
2040: blx r3
2044: ldr r0, [r4]
2048: ldr r1, [r0, #0x98]
204c: mov r0, r4
2050: pop {r4, r5, r6, lr}
2054: bx r1
"""
WALK_GHIDRA = """
undefined4 func_y(int *param_1)
{
  int iVar2;
  if ((*(char *)((int)param_1 + 0x857) != '\\x02') || (iVar2 = (int)(char)param_1[0x217], iVar2 < 4))
  {
    iVar2 = 3;
  }
  (**(code **)(*param_1 + 0xac))(param_1,iVar2);
  return (**(code **)(*param_1 + 0x98))(param_1);
}
"""


class ReachingWrites(unittest.TestCase):
    def test_pre_branch_write_and_reordered_ghidra(self):
        arm, cands = scan(SHOP_ARM, 0x1000, 0x106C, SHOP_GHIDRA)
        self.assertEqual([(a, n, o, c) for a, n, o, c in arm],
                         [(0x1028, 3, 0xAC, 5), (0x1054, 3, 0xAC, 4), (0x1064, 3, 0xAC, 6)])
        # paired by r1 constant: the anim-4 call (EU 3104E0), not the anim-6 one Ghidra printed second
        self.assertEqual(cands, [(0x1054, 3, 2)])

    def test_merge_point(self):
        arm, cands = scan(WALK_ARM, 0x2000, 0x2058, WALK_GHIDRA)
        self.assertEqual([(a, n, o) for a, n, o, _ in arm], [(0x2040, 3, 0xAC), (0x2054, 1, 0x98)])
        self.assertEqual(cands, [(0x2040, 3, 2)])

    def test_fixed_texts_are_clean(self):
        _, cands = scan(SHOP_ARM, 0x1000, 0x106C, SHOP_GHIDRA.replace("(param_1,4)", "(param_1,4,0)"))
        self.assertEqual(cands, [])
        _, cands = scan(WALK_ARM, 0x2000, 0x2058, WALK_GHIDRA.replace("(param_1,iVar2)", "(param_1,iVar2,-1)"))
        self.assertEqual(cands, [])

    def test_order_pairing_alone_would_misplace(self):
        # without the r1 constants the in-order pairing would flag the anim-6 site instead
        d = dis(SHOP_ARM)
        arm = [(a, n, o, None) for a, n, o, _ in ias.arm_sites(d, 0x1000, 0x106C)]
        g = [(n, s, o, None) for n, s, o, _ in ias.ghidra_sites(SHOP_GHIDRA)]
        cands, _ = ias.match_sites(arm, g)
        self.assertEqual([a[0] for a, _ in cands], [0x1064])


ONE_ARG = "void f(int *param_1) { (**(code **)(*param_1 + 0x10))(param_1,1); }"


class Negatives(unittest.TestCase):
    def test_call_clobbers(self):
        _, cands = scan("""
3000: push {r4, lr}
3004: mov r4, r0
3008: mov r2, #0
300c: bl 0x9000
3010: ldr r0, [r4]
3014: ldr r3, [r0, #0x10]
3018: mov r1, #1
301c: mov r0, r4
3020: blx r3
3024: pop {r4, pc}
""", 0x3000, 0x3028, ONE_ARG)
        self.assertEqual(cands, [])

    def test_clobbered_on_one_path(self):
        arm, cands = scan("""
3100: push {r4, lr}
3104: mov r4, r0
3108: mov r2, #0
310c: cmp r1, #0
3110: beq 0x3118
3114: bl 0x9000
3118: ldr r0, [r4]
311c: ldr r3, [r0, #0x10]
3120: mov r1, #1
3124: mov r0, r4
3128: blx r3
312c: pop {r4, pc}
""", 0x3100, 0x3130, ONE_ARG)
        self.assertEqual(arm[0][1], 2)
        self.assertEqual(cands, [])

    def test_scratch_compare(self):
        _, cands = scan("""
3200: push {r4, lr}
3204: mov r4, r0
3208: ldr r2, [r4, #0x8]
320c: cmp r2, #0
3210: popeq {r4, pc}
3214: ldr r0, [r4]
3218: ldr r3, [r0, #0x10]
321c: mov r1, #1
3220: mov r0, r4
3224: blx r3
3228: pop {r4, pc}
""", 0x3200, 0x322C, ONE_ARG)
        self.assertEqual(cands, [])

    def test_scratch_copy_and_flags(self):
        # `mov r3, #0; movlt r0, r3; str r0, ..` is a data use through the copy; `orrs` sets flags
        _, cands = scan("""
3300: push {r4, r5, r6, lr}
3304: mov r4, r0
3308: orrs r3, r5, r6
330c: beq 0x331c
3310: mov r3, #0
3314: movlt r0, r3
3318: str r0, [r4, #0x2dc]
331c: ldr r0, [r4]
3320: ldr r2, [r0, #0x10]
3324: mov r1, #1
3328: mov r0, r4
332c: blx r2
3330: pop {r4, r5, r6, pc}
""", 0x3300, 0x3334, ONE_ARG)
        self.assertEqual(cands, [])

    def test_copy_into_argument_register_counts(self):
        _, cands = scan("""
3400: push {r4, lr}
3404: mov r4, r0
3408: ldr r0, [r4]
340c: ldr r3, [r0, #0x10]
3410: mov r2, #1
3414: mov r1, r2
3418: mov r0, r4
341c: blx r3
3420: pop {r4, pc}
""", 0x3400, 0x3424, ONE_ARG)
        self.assertEqual(cands, [(0x341C, 3, 2)])

    def test_unreachable_pool_word_is_no_predecessor(self):
        # the pool word at 3508 decodes as a write of r3 and falls through to the call block
        _, cands = scan("""
3500: push {r4, lr}
3504: b 0x350c
3508: 019830b8 ldrheq r3, [r8], -r8
350c: ldr r0, [r4]
3510: ldr r2, [r0, #0x10]
3514: mov r1, #1
3518: mov r0, r4
351c: blx r2
3520: pop {r4, pc}
""", 0x3500, 0x3524, ONE_ARG)
        self.assertEqual(cands, [])

    def test_target_register_bounds_arity(self):
        # EU 3BD164 shape: a dead `ldr r3` before `blx r1` is no fourth argument
        arm, cands = scan("""
3800: push {r4, lr}
3804: ldr r3, [r0, #0xc]
3808: ldr r1, [r0]
380c: ldr r1, [r1, #0x14]
3810: blx r1
3814: pop {r4, pc}
""", 0x3800, 0x3818, "void f(int *p) { (**(code **)(*p + 0x14))(p); }")
        self.assertEqual(arm[0][1], 0)
        self.assertEqual(cands, [])

    def test_vtable_target_in_r12(self):
        arm, _ = scan("""
3600: push {r4, lr}
3604: ldr r0, [r4, #0x144]
3608: ldr r12, [r0]
360c: ldr r12, [r12, #0x60]
3610: mov r1, #2
3614: blx r12
3618: pop {r4, pc}
""", 0x3600, 0x361C, ONE_ARG)
        self.assertEqual([(n, o) for _, n, o, _ in arm], [(2, 0x60)])


class SwitchAndParsing(unittest.TestCase):
    def test_jump_table_case_reaches_pre_switch_write(self):
        _, cands = scan("""
3700: push {r4, lr}
3704: mov r4, r0
3708: mov r2, #7
370c: cmp r1, #2
3710: addls pc, pc, r1, lsl #2
3714: b 0x3740
3718: b 0x3724
371c: b 0x3740
3720: b 0x3740
3724: ldr r0, [r4]
3728: ldr r3, [r0, #0x10]
372c: mov r1, #1
3730: mov r0, r4
3734: blx r3
3738: pop {r4, pc}
373c: 00000000 andeq r0, r0, r0
3740: pop {r4, pc}
""", 0x3700, 0x3744, ONE_ARG)
        self.assertEqual(cands, [(0x3734, 3, 2)])

    def test_ghidra_sites(self):
        g = ias.ghidra_sites("(**(code **)(*p + 0xac))(p,4); (**(code **)*q)(q,-1,0xffffffff); "
                             "(*(code *)r[2])();")
        self.assertEqual([(n, o, c) for n, _, o, c in g], [(2, 0xAC, 4), (3, 0, -1), (0, None, None)])

    def test_import_has_no_side_effects(self):
        self.assertTrue(callable(ias.main))
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(ias.main(["indirect_args_scan.py"]), 2)   # usage, no file I/O
        self.assertIn("usage:", err.getvalue())


if __name__ == "__main__":
    unittest.main(verbosity=1)
