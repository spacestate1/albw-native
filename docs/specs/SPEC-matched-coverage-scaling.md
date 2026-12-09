# SPEC: Scaling Matched Decompilation Coverage Safely (32.5% toward 65-70%)

| | |
|---|---|
| Status | DRAFT rev 3 (2026-12-09): audited against `c2ec2a95`, review wave 1 (GPT 6.2 Sol) adjudicated; Sean's decisions D1-D5 in Section 6 |
| Base | `master` @ `c2ec2a95` (PR #90 merged: gated snapshot refresh to upstream `10a229df`) |
| Upstream reference | [7akeem0/albw-decomp-ai](https://github.com/7akeem0/albw-decomp-ai) @ `10a229df` (2026-11-29) |
| Related | PR #78 (`00513400` primary symbol), PR #87 (`003AB344` stack arg, `ctor_sweep`), PR #88 (`ss_convert` #79, `pmf_call_fix` gate, `--ghidra-alt` #64), PR #89 (`tanf` #69, `00339B54` `sret`), PR #90 (Phase 4 refresh), bugfix branch `fix/matched-abi-livein-00521060` (D5, in progress) |
| Decision owner | Sean |

All paths below are relative to the repository root; links are written relative to this file.
Line numbers were checked against `c2ec2a95` and drift: prefer the named function when they disagree.
Facts marked *(verified)* were re-derived from this checkout; *(reported)* facts come from the PR #90
Phase 4 classification or the D5 investigation and have no reproducible report in the repository yet.

## 1. Problem and coverage gap

After PR #90 the snapshot ([decomp/jobs.json](../../decomp/jobs.json), [decomp/README.md](../../decomp/README.md)) compiles **26,219** objects (26,558 address entries, 26,218 distinct addresses; 340 rows carry more than one address) *(verified)*:

- **Matched sources (`decomp/src/src/`):** **8,522** rows (`32.5%`): `6,663` kept from upstream `9b615ded` plus `1,859` gated `10a229df` matches.
- **Ghidra fallback (`decomp/src/ghidra_fallback/`):** **17,697** rows (`67.5%`).

Two coverage numbers matter and are reported separately from now on:

- **Manifest coverage:** matched rows / all rows = `8,522 / 26,219 = 32.5%`.
- **Effective-link coverage:** matched functions actually selected in the final 32-bit link. Strong `native/` definitions override `84` of the `1,859` new matches and `163` of the kept ones (decomp/README.md), so it is about `8,275 / 26,219 = 31.6%`.

Upstream `10a229df` reports **18,667 `honest`** functions (`182` `hack`, `169` without source, `8` excluded library) *(verified against upstream's README status)*. The PR #90 Phase 4 classification, run against an upstream clone at `../albw-decomp-ai`, puts **10,249** upstream-`honest` functions still on Ghidra fallback here *(reported)*:

1. **Files that own more than one address: 3,232 functions across 122 files.** The `users[e["path"]] == 1` filter in `main()` of [tools/build_decomp.py](../../tools/build_decomp.py) (lines 1545, 1556, 1563) and in `matched_sources()` of [tools/matched_abi.py](../../tools/matched_abi.py) (lines 425-429) excludes them all. **This bucket mixes two different things:**
   - **Twins:** one shape-matched text reused for several addresses with different callees/data per address. The filter exists for these (comment at line 1531: *"files shared by many addresses ("twins") match shape only"*). They keep per-address Ghidra versions and are a **non-goal**.
   - **True multi-function translation units:** one `.cpp` defining several distinct functions. These are Wave 3.
   The split is not measured yet; Wave 0 produces it (W0.6).
2. **Single-file `honest` functions: 7,017.**
   - **5,267** single-file candidates never re-evaluated under the PR #90 gates (`promote_was_honest_fb`): PR #90 gated only the `3,474` candidates `10a229df` changed.
   - **Phase 4 rejects out of those 3,474:** `1,411` compile/bind failures (`1,006` unresolvable nested Itanium names such as `_ZTV19SafeString_006F5980`, `_ZN3Npc13func_00520FC0Ev`, `__cxxabiv1` RTTI, `Config_ct004FC6FC_dt004FC788`; `285` `no_primary`; `120` compiler errors: `56` missing headers such as `armcc/.../stdarg.h`, `61` conflicting `extern` declarations, `3` other) and `188` `matched_abi.py` rejections (the standalone report flagged `189` of `8,127` checked: `172` `call_args`, `15` `call_layout`, `4` `def_layout_float_order`, `3` `call_sret`, `3` `def_sret`), plus post-filter rejections (shadowing, unowned extra globals, private `.bss`, PMF, `asm_semantic`).

**Honest ceiling and yield.** `8,522 + 10,249 = 18,771` rows (`71.6%`) is the upper bound if every candidate passed. Reaching `65%` needs `8,521` more rows, so at most `1,728` of the `10,249` may fail; `70%` allows only `417` failures, before any re-gating losses. PR #90 accepted `1,859 / 3,474 = 53.5%`, but only `957` of those were fallback-to-matched additions: `53.5%` is a proxy, not a measured backlog yield. Section 4.3 therefore reports a realistic and a stretch column and makes the stretch conditional on yield measured per candidate class.

Why a bulk copy cannot jump from `32.5%` to `65-70%`: PR #90 kept the narrowest surface (single-file TUs, fallback on any doubt, manual link audits) and *still* shipped a crash (Section 3.4). Every hazard class below has already occurred in this port.

## 2. Goals and non-goals

Goals:

1. Raise effective-link coverage in measured waves without crashes, behaviour regressions or host-data corruption on 32-bit Linux, Windows and `armhf`/Android.
2. Turn every manual Phase 4 audit and every PR #90 post-mortem finding into an automated gate, and run the ROM-free subset in GitHub Actions.
3. Gate the **existing** `8,522` matched rows, not just new ones (`--snapshot` builds never re-gate today).
4. Add dynamic verification (git-tracked `ALBW_REPLAY` routes under `ALBW_SANITIZE=1`) and targeted ARM-vs-x86 differential tests.
5. Keep every `decomp/ghidra_alt/` address covered (`#64`) and isolate a single reproducible regression in `O(log N)` relinks.

Non-goals:

- Importing upstream `hack` or `asm_semantic` matches without an ARM-verified `native/` override.
- Promoting **twins** (Section 1, item 1).
- Retiring hand-written overrides (`native/gameplay/`, `native/compilefix/`, `native/route/`) before differential equivalence is shown.
- x86-64 gameplay bring-up (only `ghidra_alt/` coverage is maintained).
- Cross-build save-state compatibility across a minor release that promotes functions (D3): `native/runtime/ss_convert.c` refuses a state when a function on a parked stack changed (`"%s was running and changed in this build"`). Battery saves (`Save_*.bin`) stay compatible.
- A self-hosted CI runner (D2).

## 3. Taxonomy of observed regression risks

### 3.1 ARM byte-match (`armcc`) vs. native x86 (`clang` i386 `cdecl` / x86-64)

1. **Implicit live ARM register arguments.** Matched code omits a value that sat in `r0`-`r3` / `s0`-`s15`; natively the callee reads garbage ([tools/matched_abi.py](../../tools/matched_abi.py) docstring, `args`). Two directions exist and the tool checks one:
   - *call side:* a matched caller passes fewer registers than the callee's `livein2.json` `final` set (checked: `call_args`, `172` of `189` Phase 4 flags);
   - *definition side:* a matched **definition** declares fewer parameters than its own ARM live-ins (`func_00521060()` with live-in `r0`; `func_00496FEC(char*)` with live-ins `r0, r1`). **Not checked today:** the PR #90 crash class (3.4).
2. **Outgoing stack-slot and register-class mismatches that survive arg-count checks:**
   - `003AB344 -> 0018EDF8` (fixed in PR #87, [native/compilefix/func_003AB344.c](../../native/compilefix/func_003AB344.c)): `armcc` stored local `lv[0]` into the outgoing stack slot behind dummy `float` parameters. Detected for C `lv[0]` cases by [tools/tests/stack_arg_hazard.py](../../tools/tests/stack_arg_hazard.py).
   - **Live on `master`:** [decomp/src/src/work8/sol2/variants/002A52D8_1.cpp](../../decomp/src/src/work8/sol2/variants/002A52D8_1.cpp) declares `func_002917A4(void*, f32, void*, int)` (line 30) and calls it (line 36). The effective strong callee is the native override [native/gameplay/func_002917A4.c](../../native/gameplay/func_002917A4.c) `(uint32_t, float*, uint8_t, float)`; the Ghidra fallback is `(int, float*, undefined4, float)`. On ARM both put the float in `s0`, so the bytes match; on i386 the stack order differs (`ifii` vs `iiif`). PR #90 rejected `10a229df`'s copy of `002A52D8` for this, but the kept `9b615ded` source has the same bug because `--snapshot` does not re-gate.
   - **Dropped-parameter blind spot:** the definition-vs-Ghidra and call-vs-callee layout checks compare `set(mm) & set(gm)` / `set(mm) & set(cm)` (lines 343, 407), so a matched `()` against a Ghidra `(int)` has an empty intersection and passes.
3. **`sret` and prototype drift:**
   - `00339B54 -> 004A1B9C` (fixed in PR #89, [native/compilefix/func_00339B54.c](../../native/compilefix/func_00339B54.c)): matched C++ returning a struct by value pops the hidden pointer (`ret $4`).
   - `parse_ir()` records direct `@symbol(...)` calls only (docstring; `RE_CALL`, line 79): indirect and virtual `sret` calls are unchecked.
   - `check()` compares against matched definitions or Ghidra `sigs`, never against the prototypes of `native/` overrides (`002A52D8` above).
4. **ARM semantic idioms:** `returns_this` constructors, `boolret` narrowing, float-returning callees typed `void` (`tools/x87check.py`), computing `__asm {}` blocks (`asm_semantic()`, [tools/build_decomp.py](../../tools/build_decomp.py) lines 134-157), strict aliasing at `-O1`, NaN compare polarity (`00514B30`), and inlined `atan2Idx` blocks Ghidra decoded backwards (BOOT_LOG 160c/160d).
5. **Float environment: three different modes.** The original game runs every thread with `vmsr fpscr, 0x03000000` (`FZ` + `DN`, round to nearest; `func_00106314`). The port's `albw_fp_set_3ds_mode()` ([native/sdk/os.c](../../native/sdk/os.c) lines 44-57) sets MXCSR `FTZ` **without** `DAZ` on i386/x86-64 (BOOT_LOG 149: `DAZ` read float-typed integer flags as zero) and is **deliberately a no-op on ARM** (IEEE mode: ARM `FZ` would also flush inputs, the `DAZ` problem again). So original ARM11, the i386 port and the `armhf` port all differ on denormals, and only the original uses default NaN. Differential tests must name which pair they compare (G2.2).
6. **ARM-ABI pointer-to-member functions:** state tables store ARM PMFs (`{0x10, 1}`); [tools/pmf_call_fix.py](../../tools/pmf_call_fix.py) rewrites translation units, deliberately not headers (docstring). Multi-function `.cpp` TUs make header PMF use more likely.

### 3.2 Linker, symbol-binding and memory-identity hazards

Minimal for single-function C files, dominant for nested C++ names and multi-function TUs:

1. **Wrong primary symbol (`pick_primary()`, lines 790-823).** PR #78 fixed `Owner_00513400::count()` beating `f_00513400()`. The fallback `return min(named, key=len)` (line 816) still guesses, and `call_roots()` changes with inlining.
2. **Unowned extra globals and shadowing:** Phase 4 caught `001CB7F8` defining `func_001CB798`, `0054CDD4` defining `func_0054CE64`, and 4 promoted matches shadowed earlier in link order.
3. **All decomp exports are weak.** `build_one()` weakens or adds every `func_<ADDR>` export as weak (lines 987-1022: *"exports are weak: a native SDK replacement defining the same func_<ADDR> wins at link time"*), and Ghidra objects are weak too, so between two decomp objects **link order** decides. A symbol-list diff cannot show which body the final ELF binds; `tools/link.sh` later adds aliases (`native/names.txt`), native overrides and `returns_this` thunks.
4. **Private native `.bss`/`.rodata` instead of `data_<ADDR>`:** `005582E8` (plus dead `.bss` in `003E2134`, `005B9CBC`). Class statics, RTTI and `_ZTV..._<ADDR>` vtables in C++ TUs break vtable equality, singleton identity and save-state layout if they land in private storage.
5. **`canon_ref()` (lines 740-756)** handles `base_name(_Z<len>...)` plus `func_`/`g_`/`f_`-style and `DAT_`-style names, deciding data vs code by address range. Extending it to `_ZN...`, `_ZTV..._<ADDR>` or `ct<ADDR>`/`dt<ADDR>` naively can bind a type-tag address inside a class name as a call target.
6. **Address-map conflicts:** [native/extra_functions.json](../../native/extra_functions.json) has `309` entries; **`133`** of their EU addresses are already function starts in [decomp/eu_usa_map.json](../../decomp/eu_usa_map.json) (`128` naming a *different* USA function, `5` identical) *(verified)*. `gen_data.load_fn_of()` applies the extra file with `fn_of.update(...)`, so for those 128 the extra name wins when data words are relocated to `func_<USA>`. Which side is right is not yet known per entry.

### 3.3 Platform and compatibility

1. **64-bit `layout64` gap (`#64`):** `560` of `4,335` layout-critical distinct addresses have a `decomp/ghidra_alt/` fallback; `3,775` compile their 32-bit-layout matched source on x86-64 (decomp/README.md, *64-bit layout*). `tools/export_snapshot.py --ghidra-alt` **deletes and rebuilds** `decomp/ghidra_alt/` from whatever its input directory holds (`export_ghidra_alt()`, line 91), so a re-export from a thinner input silently drops coverage.
2. **Save-state churn:** see D3.
3. **Sanitizer reach:** `ALBW_SANITIZE=1` instruments the native layer only; matched and Ghidra objects stay uninstrumented (ASan still checks their `malloc`/`memcpy`/`memset` calls) ([tools/link.sh](../../tools/link.sh) lines 36-39). A clean ASan replay says little about a promoted function's own memory accesses.

### 3.4 PR #90 `DungeonEast3` post-mortem (D5)

Windows playtest of PR #90 crashed with `0xc0000005` in `_Z8f_521064P8S_521064+0x4` (read of `0x3a0`, `eax 0x4`) via `func_00521064 <- func_00521060`. The fix lands on `fix/matched-abi-livein-00521060`; this spec folds in the hazard classes it exposed.

| # | Finding | Gate that would have caught it |
|---|---|---|
| F1 | `00521060` is `mov r0, r0` (NOP) falling through into `00521064: ldr r0, [r0, #0x39c]`. PR #90 promoted [00521060.cpp](../../decomp/src/src/work8/lead/matched_1020/00521060.cpp) as `extern "C" void func_00521060(){ func_00521064(); }`, dropping `r0`/`this` on i386. *(verified)* PR #90 added exactly **18** zero-argument forwarders `func_X(){ func_X+4(); }`; **all 18** have own live-in `final: ["r0"]` and callee `final: []`. | G1.2 own-live-in check; F3 fix |
| F2 | [00496FEC.c](../../decomp/src/src/work8/lead/matched_1020/00496FEC.c) declares `void* heap;` uninitialised as a stand-in for live-in `r1` and passes it to `func_0010CEE0(0x22, heap, 4)`. *(verified: live-ins `r0, r1`; the definition takes one parameter)* | G1.2 own-live-in check; `-Wuninitialized` signal |
| F3 | [native/robust/tools/livein.py](../../native/robust/tools/livein.py) trusts Capstone `regs_access()`, which omits the memory base register when it equals the destination. *(verified: Capstone 5.0.1 decodes `ldr r0, [r0, #0x39c]` with `regs_access()` = reads `[]`, writes `['r0']`)* `00521064` has `final: []` in both `livein2.json` and `livein3.json` (`tools/livein3.py` derives from `livein2`). Fix: add `ins.operands[i].mem.base`/`.index` to the read set, add a unit test on that instruction, regenerate `livein2.json` **and** `livein3.json`, and publish the diff (which addresses gained which registers). | Red test on the instruction; regenerate + diff report |
| F4 | `tools/matched_abi.py` lacks (a) a definition-side own-live-in check and (b) a dropped-parameter check (`set(mm) & set(gm)` passes `()` vs `(int)`). See G1.2 for the directional rules. | G1.2 |
| F5 | `RE_DEFINE` (line 78) uses non-greedy `(?P<params>.*?)\)`, truncating at the first `)` of e.g. `dereferenceable(64)`; the investigation counts **1,988** C++ definitions with a wrong parameter count *(reported)*. Fix: balanced-parenthesis extraction (reuse `split_top()`) for definitions and call operands. | Unit tests in `tools/tests/decomp_tools_test.py` |
| F6 | `133` EU conflicts between `native/extra_functions.json` and `decomp/eu_usa_map.json` *(verified, 3.2 item 6)*. | `snapshot_hygiene` assertion: zero *unreviewed* conflicts (each kept one carries a reason) |
| F7 | `6` PR #90 functions (`004E25B8`, `00521100`, `00555CFC`, `0056F89C`, `00325004`, `00383DF8`) and `27` pre-existing `9b615ded` functions (`00361774`, `00556A04`, `00112D6C`, ...) flagged by the corrected checks, under triage *(reported)*. | Re-gate of all matched rows (W0.3) |

Lesson: PR #90's gates passed because two independent errors reinforced each other (the callee looked like it read nothing, and nothing checked the definition's own inputs). Every gate therefore needs a **red test built from a real past crash** before it is trusted (G1 *gate acceptance rule*), and every gate must **fail closed** on inputs it could not analyse.

## 4. Three-layer prevention architecture

### 4.1 Layer 1: static and link-time gates

**Gate acceptance rule.** A gate counts only when a committed fixture in `tools/tests/` shows it going red on the incident it was written for (`00521060`, `00496FEC`, `002A52D8`, `003AB344`, `00339B54`, `005582E8`, `001CB7F8`, ...).

**Fail-closed rule.** A gate reports a disposition for **every** expected address (`checked`, `flagged`, `allow-listed: <reason>`, or `not analysed: <reason>`), exits non-zero on any `flagged` or `not analysed` entry outside a reviewed allow-list, and prints counts of each.

**Where gates run (D2).** Each gate is *CI* (ROM-free; runs in [.github/workflows/host-ci.yml](../../.github/workflows/host-ci.yml) through `tools/run_host_tests.sh`) or *local* (needs `build/rom/eu_code.bin`, which `--snapshot` builds read for static constructors, or a full link).

#### G1.1 Final-link binding and data-identity gate (`tools/check_decomp_link.py`, *local*)

Against the **final linked ELF** (`build/albw`, and `build/win/albw` for Windows), `build/decomp/report.json`, `build/stubs.c` and `build/albw.ssmap`, compared with the previous release's build:

- **Binding:** for every `jobs.json` address, `func_<ADDR>` in the final ELF resolves to the intended body: the row's object, or a listed `native/` override, or the `returns_this` thunk calling the row's `__impl`. Bodies are identified by section/object provenance from the link map (`-Wl,-Map`), not by symbol names alone (3.2 item 3).
- **Primary symbols:** `snapshot_main()` adds `build_one()`'s `missing_primary` (line 1033) to `report.json`; any non-empty entry fails.
- **Exclusive exports:** a matched object exports only its row's `func_<ADDR>` (+ `func_<ADDR>__impl`); zero other global `func_*` / `sub_*` / `f_*`.
- **Stubs:** no stub added to `build/stubs.c` (set difference, not byte identity); keep the existing `ALBW_*`/`albw_*` refusal (`tools/link.sh` lines 261-264) and add the `rumble_*` check from AGENTS.md §4.
- **No private game data:** no new named `.data`/`.bss`/`.rodata` symbol from a matched object that should be `data_<ADDR>`; for C++ TUs, every vtable/RTTI/class-static relocation resolves into `.albw_ro/.albw_rw/.albw_zi`.

#### G1.2 `tools/matched_abi.py` v2

1. **D5 fixes first**, each with a red fixture (`00521060`, `00496FEC`, a `dereferenceable(64)` definition, `002A52D8`):
   - *Own live-ins (directional):* the definition must receive every register in its own `livein2.json` `final` set that `proven` marks as an argument: `regs_passed(def.kinds) >= final[a] & ARG_REGS`, with hidden parameters (`this`, `sret`) counted.
   - *Dropped parameters (directional):* a definition or call with **fewer** argument slots than the effective callee's prototype fails unless the extra Ghidra parameter is absent from the callee's `may` set (Ghidra invented an unused input); a missing slot is no longer hidden by the empty intersection.
   - *Balanced parsing* for `RE_DEFINE` parameters and call operands (F5).
2. **Effective-callee prototypes:** compare calls against the body that actually binds: a `native/` override's compiled IR signature first (`002A52D8 -> native/gameplay/func_002917A4.c`), then a matched definition, then Ghidra.
3. **Snapshot mode (*CI*):** `matched_abi.py --snapshot decomp` reads `decomp/jobs.json` instead of `../albw-decomp-ai/functions.json` (today `matched_sources()` and `main()` need the upstream clone and `import_ghidra`):
   - stage the snapshot's committed sources and `decomp/include` into a clean temp tree with `build_one()`'s defines and include order; key any IR cache on source, header and flag hashes plus the clang version (not mtimes);
   - Ghidra prototypes come from a new committed `decomp/ghidra_sigs.json` (prototype strings only) written by `tools/export_snapshot.py`, with a header naming its generator, Ghidra dump and upstream revision, a coverage check (every matched address has a prototype or an explicit `none`), and a cross-check against the prototype line of every committed `ghidra_fallback/` text;
   - apply the fail-closed rule: missing IR, parse failures, missing primary definitions, missing prototypes, missing `livein2.json` entries (8 matched addresses have none today *(Sol, wave 1)*) and unresolved callees are dispositions, not silent skips;
   - inputs are then all in git, so the check runs in GitHub Actions over **all** matched rows, existing `9b615ded` ones included. It cannot reconstruct the historical Phase 4 classification; that tally is published separately with its pinned inputs (W0.6).
4. **Per-caller attribution:** keep the `caller` that `parse_ir()` already records and flag that function, not every owner of the file (needed for multi-function TUs).
5. **Remaining blind spots:** explicit float-vs-pointer slot mismatches; indirect/virtual calls carrying `sret`; generalised outgoing stack-slot checks beyond `stack_arg_hazard.py`.
6. **Cheap source signal:** compile matched sources with `-Wuninitialized -Wsometimes-uninitialized` and report an uninitialised local passed as an argument (F2's pattern). Measure the hit count in Wave 0 before making it blocking.

#### G1.3 Nested Itanium names in `canon_ref()` / `pick_primary()` (*CI* unit tests)

- **Authoritative mapping:** a new C++ name pattern is accepted only with a name-to-address rule that is checked against the object's relocations (call targets in code, vtable/RTTI/data targets in `DATA_LO..DATA_HI`). A unique address substring is not enough: it can come from a type name.
- **Fail closed:** `pick_primary()` returns `None` (`no_primary`) instead of `min(named, key=len)` when `canon_ref` and `call_roots` leave more than one candidate.
- **Tests:** every new pattern gets positive and adversarial negative cases in [tools/tests/decomp_tools_test.py](../../tools/tests/decomp_tools_test.py).

#### G1.4 `ghidra_alt/` coverage by address set (`#64`, *local* export, *CI* check)

- When a wave converts a fallback address to a matched source that `layout_check()` (line 459) flags for x86-64, its `ptr32`-converted Ghidra text joins `decomp/ghidra_alt/<ADDR>.c`.
- `export_ghidra_alt()` must **merge by address** instead of `rmtree` + rebuild.
- Commit `decomp/ghidra_alt.txt` (the covered address list). [tools/tests/ghidra_alt_test.py](../../tools/tests/ghidra_alt_test.py) asserts that every listed address still has a `ghidra_alt/` file or is now built from an ordinary Ghidra row. A count can hide a loss; an address set cannot.

#### G1.5 Multi-function TU fallback (Wave 3 only)

- **Default: whole-TU fallback.** When any function in a TU is flagged, every address the TU owns falls back to Ghidra. This is always correct and needs no new linker tricks.
- **Per-function fallback is deferred** until a relocation-level fixture proves it. It is not a matter of weakening a symbol: exports are already weak (3.2 item 3), a method's canonical `func_<ADDR>` is often a weak alias added beside a localized original name (lines 1018-1020), and sibling calls or address-taking can reference that local name or the section directly, so neither `--weaken-symbol` nor `noinline` retargets them. The fixture must cover exact names, mangled aliases, address-taking, `__impl` thunks and the caller ABI, and check the final link with G1.1's binding rule. Build it only if W0.6 shows enough healthy siblings to pay for it.

### 4.2 Layer 2: dynamic and differential verification

#### G2.1 Git-tracked replay smoke suite (`tools/replays/`, D1; *local* run, *CI* lint)

**What exists** ([native/platform/qol_plat.c](../../native/platform/qol_plat.c), [native/platform/qol.c](../../native/platform/qol.c), [qol.h](../../native/platform/qol.h)):

- `ALBW_RECORD=<file>` writes a **text step script** of the finalized game input (after single-screen remaps), sampled at the input poll once per **presented frame** (`g_plat_frames`), not per simulation update. The recorder emits `wait N`, `hold BTN+BTN N [stick X Y] [touch X Y]` and, every `ALBW_RECORD_MARK` frames (default `60`; `0` = none), `mark X Y Z` (skipped while no player exists). The parser additionally accepts `press BTN [N]` and `touch X Y [N]` (one released frame after each), `;` separators, hex button masks (`0x40000`) and `#` comments. Buttons use the `ALBW_ROUTE` names (`A`, `B`, `START`, `CUP`, ...); circle pad `-156..156`; touch `0..319 x 0..239`. The Windows loader's `fopen` shim adds `b`, so `ALBW.exe` recordings are LF too.
- `ALBW_REPLAY=<file>` injects those frames. A `mark` whose **3D Euclidean** distance from Link's position (`route_player_pos()`, the game's `00520FC0`) exceeds `ALBW_REPLAY_TOL` (default `0.5`) prints `replay: diverged at line L (frame F) ...`; a parse error prints `replay: stopped: line L: ...`. Both set `g_quit_req`, and the normal quit path ends in `_exit(0)` (`quit_now()`, [native/sdk/gfx.c](../../native/sdk/gfx.c)): **a failed replay exits with status 0.** An unreadable file only logs `replay: cannot read` and the game runs on with live input. At the end of the script the game does not quit: it prints `replay: done after N frames; the controls are yours`.
- Host save states are not game input: `ALBW_SS_AT=<frame>:save|load:<slot>` (platform.c line 3330) or `ALBW_QOL_SCRIPT` drives them in headless runs.

**Determinism traps:**

1. *Open-loop timing drift:* [native/DIDNT_WORK.md](../../native/DIDNT_WORK.md) (iteration 17) records Link's position at frame ~14,400 differing between runs with identical input (load and pacing variance). The closed-loop `ALBW_ROUTE` (`goto X Z`) exists because of this. `ALBW_SANITIZE=1` (slower) makes it worse.
2. *Randomness from the clock:* `sead::Random::init()` (`func_0010FD28`, [native/core/sead_random.c](../../native/core/sead_random.c)) seeds from the system tick, and `func_003DB398` ([native/sdk/boot_extra.c](../../native/sdk/boot_extra.c)) returns host local time. Enemy behaviour and anything date-driven differ between runs.
3. *Start state:* a replay starts at process start (boot, title, file select). Mid-game content needs a battery save in an isolated `ALBW_SAVE_DIR` (D1a).
4. *Environment:* first-run and name-entry popups (`ALBW_NO_POPUP=1`, `ALBW_PLAYER_NAME`), the update check (`ALBW_NO_UPDATE_CHECK=1`), `layout.cfg` (single-screen remaps change what input means), locale, pacing (`ALBW_PACING_LEGACY`) and CPU load. Background pause is already skipped while replaying.
5. *Sanitizer layout:* the `ALBW_SANITIZE=1` link drops the fixed `.albw_ro/.albw_rw/.albw_zi` addresses ([tools/link.sh](../../tools/link.sh) lines 270-276), so save states never cross between `build/albw` and `build/albw-san`.

**Design:**

- **Qualified, short, mark-dense routes.** A scenario is committed only after **5 consecutive baseline runs** on the release build reach `done` (cold and warm program cache); length at most ~3 minutes (`<= 10,800` frames, well under the ~14,400-frame drift seen), marks every 60 frames, default tolerance. Each route ends with an **outcome assertion** (a final `mark` at the destination and the expected scene in the log, e.g. `DungeonEast3` for S4), so "input exhausted" is not mistaken for "reached the code". Re-record on intended behaviour changes in the same PR, with the reason in the header.
- **File format and hygiene:** `tools/replays/<scenario>.replay`, LF text (`.gitattributes`: add `tools/replays/*.replay text eol=lf`, and correct the comment that lists "recordings" among byte-exact binaries). Required header comments: `# scenario:`, `# start: boot` or `# start: save sha256=<hex> slot=<n>`, `# rom: sha256=<hex of the decrypted code.bin>`, `# recorded-at: <commit>`, `# build:`, `# env:` (pinned `layout.cfg` options, `ALBW_PLAYER_NAME`). Cap **256 KiB** per file. Fixtures are recorded by maintainers with `ALBW_RECORD`, never hand-written from game data.
- **CI lint (`replay_lint`, ROM-free):** built from `native/platform/qol.c` the way `platform_standalone` builds `qol_test`; parses every `tools/replays/*.replay` to `QOL_RP_END` with no `QOL_RP_ERROR` while summing expanded frames with a hard bound (a 10-byte `wait 2147483647` must fail fast, not loop), and rejects NUL bytes, CRs, oversize or empty files, missing headers, and routes that do not end with a `mark`.
- **Exit semantics (small code change, Wave 0):** `ALBW_REPLAY_EXIT=1` carries a result through the existing shutdown path: status `0` at script end, status `4` on divergence, parse error **or** an unreadable/short-read script (`3` is `ALBW_EXIT_BAD_ROM`). The runner still requires the `done` line and the expected frame count.
- **Runner `tools/replay_smoke.sh` (*local*):** per scenario, a fresh temp dir for `HOME`, `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, `XDG_STATE_HOME`, `XDG_CACHE_HOME`, `ALBW_DATA_DIR`, `ALBW_STATE_DIR`, `ALBW_SAVE_DIR`, `ALBW_LAYOUT_CFG`, `ALBW_PROGRAM_CACHE`, `ALBW_PROGRAM_BIN`, `ALBW_SHOT_DIR`; `ALBW_TEXTURE_PACK` unset; explicit `ALBW_ROM` (hash checked against the header); the save fixture copied in and hash-checked; `ALBW_NO_POPUP=1`, `ALBW_NO_UPDATE_CHECK=1`; one instance at a time (never concurrent GPU runs; on Windows, no `ALBW*` process running, AGENTS.md §7); a wall-clock timeout. **Pass** = status `0`, `replay: done` with the expected frame count, the outcome assertion, and no `replay: diverged|stopped|cannot read`, `ERROR: AddressSanitizer`, `runtime error:` or `CRASH`. **A crash is a failure even if a re-run passes.** A divergence without a crash is re-run twice; a route that diverges on the baseline too is *inconclusive* and must be re-qualified, not counted as a pass.
- **Rumble blind spot:** headless runs without a controller keep `rumble_is_active_target() == 0`, so `rumble_hooks_read_game()` stays untested (AGENTS.md §4); keep it in host tests.

| Scenario | Start | Coverage |
|---|---|---|
| `S1_boot_newgame` | boot | static constructors, title, file select, new game (`Demo1` -> `IndoorLight1`), first overworld steps |
| `S2_overworld` | save | streaming, area edges and neighbour terrain, houses/shops, Lorule portal |
| `S3_wallmerge_items` | save | wall merge corners/seams; sword, bow, bombs, rods, hookshot, boomerang |
| `S4_dungeoneast3` | save | Eastern Palace incl. the PR #90 `DungeonEast3` crash route; enemy AI and damage |
| `S5_boss_warp` | save | multi-floor dungeon, switches, boss phases, Irene bell warp |
| `S6_menus_savestate` | save | bottom screens (Items, Gear, Map, Maiamai), pause menu; save-state write + reload in one build via `ALBW_SS_AT` |
| `S7_endgame` | save | final boss and credits (`#69` guard) |

#### G2.2 ARM-vs-x86 differential harness (leaf / math / collision functions)

Two oracles, both on an x86-64 host. Start with a handful of self-contained leaves; add memory setup (object pointers, globals) only after those work.

- **Same source, two port targets (ROM-free, *CI*):** compile one matched source for `armhf` with the build's `ARM_FLAGS` ([tools/build_decomp.py](../../tools/build_decomp.py) line 41) and for i386 with its SSE flags, each with the port's own FP mode (`armhf`: IEEE; i386: `FTZ`), and run both on generated inputs, the ARM side under `qemu-arm` user mode. Needs a pinned `armhf` clang target plus a static runtime or sysroot in the runner. Catches target-dependent C semantics (UB, signedness, contraction, NaN compares) with no game bytes. Denormal results are an *expected* difference here and are reported, not failed.
- **Original bytes vs. the i386 port (ROM-backed, *local*):** load the developer's own `build/rom/eu_code.bin` into Unicorn with the ARM11 MPCore CPU model and `FPSCR = 0x03000000`, call the original EU address, and compare with the linked i386 object under `FTZ`. Catches source-vs-original divergence (F1's dropped `r0` shows up as an output that depends on the random `r0`).

Compare return words, signed zero, NaN-ness (any NaN equals any NaN only where `DN` applies), branch-relevant comparisons and the memory the function writes. Inputs: random plus IEEE-754 edges (`+-0.0`, NaN, `+-inf`, `FLT_MIN`, denormals, `INT_MIN`/`INT_MAX`), with denormal expectations stated per mode pair (3.1 item 5). First targets: `boolret` leaves, math/curve helpers, `00514B30`-style NaN compares, the inlined `atan2Idx` replacements.

Where physical ARM hardware fits is D4.

### 4.3 Layer 3: phased rollout, bisection and releases

#### Wave roadmap

Waves are ordered by **cost per verified function**: re-gate before promoting, no new tooling before tooling-heavy work.

| Wave | Scope | Effective-link coverage, realistic / stretch | Entry -> exit |
|---|---|---|---|
| **Wave 0** | D5 fixes and gates; re-gate everything already matched | `31.6%` -> `~31.4%` / flat (fallbacks from re-gating: the 18 forwarders unless fixed, F7's 33, `002A52D8`) | W0.1 land `fix/matched-abi-livein-00521060` (F1-F5 with red tests); W0.2 regenerate `livein2/3.json` and publish the diff; W0.3 `matched_abi.py --snapshot` in CI over all matched rows; W0.4 F6 review and assertion; W0.5 G1.1 binding gate + G1.4 address-set floor; W0.6 publish the reproducible candidate tally (twins vs true multi-function TUs, the 5,267, per-class rejects) with pinned inputs; W0.7 `ALBW_REPLAY_EXIT`, `replay_lint`, qualified S1 and S4; W0.8 G2.2 skeleton on 3 leaves |
| **Wave 1** | The 5,267 never-re-gated single-file candidates through the PR #90 pipeline plus Wave 0 gates; batches of 500-1,000 by subsystem (`core`/`sead`/math first) | `-> ~42%` / `~51%` | No tooling change; yield measured per batch and class |
| **Wave 2** | Reject classes fixed by tooling: G1.3 nested names (`1,006`), `no_primary` (`285`), missing headers / conflicting `extern` (`117`), ABI flags with a mechanical fix | `-> ~45%` / `~58%` | G1.3 tests green; every class fix has a red fixture |
| **Wave 3** | True multi-function TUs (count from W0.6, at most 3,232 functions), 10-20 TUs per batch, `core` -> `gameplay` -> scene/UI | `-> ~52%` / `~65-70%` | Per-caller G1.2; G1.5 whole-TU fallback; G1.1 vtable/statics identity |
| **Wave 4** | Optional retirement of `native/` overrides | unchanged | Only after G2.2 equivalence; keep `native/compilefix/` ABI guards |

The realistic column applies a `53.5%` yield to each wave's candidates; the stretch column assumes reject classes are fixed rather than skipped and twins are a small share. Both are recomputed from W0.6 and after every batch, so Sean can stop a wave when its marginal yield falls. The `65-70%` title is the stretch target, not a commitment.

#### Bisection (`tools/bisect_decomp.py`, *local*)

1. **Preconditions:** the baseline build passes the reproducer; the candidate fails it 3 of 3 times with one **failure signature** (same crash site or same divergence line). Replay drift (trap 1) is not bisectable.
2. **Unit of change:** a coherent *promotion group* (an address's source, the headers and metadata it brought, its map entries), not a raw `jobs.json` row: rows have been removed, merged and given multiple addresses between snapshots, and the same path can hold different text.
3. **Isolated builds:** each step builds in its own output directory (or with source copies whose mtimes are refreshed), because `snapshot_main()` reuses sources and objects by mtime.
4. **Recurse:** `ceil(log2 N)` relinks (`<= 10` for `N = 1,000`) for a single cause. A step that fails to build, skips the route or crashes with a *different* signature is inconclusive, not a verdict.
5. **Interactions:** if both halves pass but the whole fails, the failure needs a combination of changes (for example a matched caller and a matched callee whose prototypes each agree with the other side's Ghidra version but not with each other): switch to delta debugging (`ddmin`).
6. Wave 3 bisects whole TUs (G1.5).

#### Release cadence (D3)

- Wave 1-3 promotions land on a staging branch (`release/v0.5`, then `release/v0.6`) and reach players only in planned minor releases (`v0.5.0`, `v0.6.0`; `VERSION` is `0.4.1` today).
- Patch releases (`v0.5.x`) carry no promotions. A patch that **demotes** a bad promotion back to Ghidra (a crash fix) is allowed; its release note says that save states taken in the affected area on the previous patch may be refused.
- Every minor release note says that save states from the previous minor may be refused (`ss_convert.c`), while battery saves (`Save_*.bin`) carry over.
- Before a minor release: Linux and Windows replay smokes, an Android build, and an `armhf` build with S1 on ARM hardware (D4).

## 5. Per-wave acceptance matrix

Every wave PR passes all rows on its final signed commit; *CI* rows run in GitHub Actions, *local* rows are recorded with the tested SHA in the PR body (template: [.github/pull_request_template.md](../../.github/pull_request_template.md)).

| Check | Where | Command | Required result |
|---|---|---|---|
| Host suites, LF tripwire, snapshot hygiene, `decomp_tools`, `ghidra_alt` | CI | `bash tools/run_host_tests.sh` (17 always-on suites + 2 conditional differential suites; AGENTS.md §6 still says 13) | `0` failed |
| Windows loader compile | CI | MinGW step in `host-ci.yml` | exit `0` |
| Snapshot ABI gate (Wave 0+) | CI | `matched_abi.py --snapshot decomp` | `0` flagged or not-analysed outside the reviewed allow-list |
| Replay lint (Wave 0+) | CI | `replay_lint` in `run_host_tests.sh` | every `tools/replays/*.replay` passes |
| Whitespace | local | `git diff --check <base>...HEAD` | exit `0` |
| 32-bit link + ASan link | local | `build_decomp.py --snapshot decomp`, `tools/link.sh`, `ALBW_SANITIZE=1 tools/link.sh` | clean link; `never_blocks`, `.dynsym`, `gen_ssmap` pass |
| Final-link binding / data identity | local | `tools/check_decomp_link.py` | every address bound as intended, `0` missing primaries, `0` new stubs, `0` private game data |
| Windows build + smoke | local | `bash windows/build_windows.sh`; S1 and S4 with `ALBW.exe` for gameplay promotions | `imports, all provided`; replays pass |
| 64-bit snapshot | local | `build_decomp.py --snapshot decomp --arch x86_64` + `ld.lld -m elf_x86_64 -r` | compiles; `ghidra_alt.txt` addresses all covered |
| Replay smoke | local | `ALBW_SANITIZE=1` + `tools/replay_smoke.sh` S1-S7 (S1 and S4 from Wave 0), plus S1 on normal `build/albw` | all pass as defined in G2.1 |
| Release only | local | Android build; `ALBW_ARCH=armhf` build + S1 on ARM hardware (D4) | builds; S1 passes |

## 6. Decisions (Sean)

- **D1: replays are git-tracked under `tools/replays/` (decided).** Input + position-mark text only, zero ROM bytes, format and hygiene as in G2.1. **D1a (open):** S2-S7 need a mid-game start. Options: (a) battery-save fixtures stay local, identified by `sha256` and slot in the replay header (fits D1 as written); (b) also commit `Save_*.bin` fixtures (no ROM bytes, but binary game state outside D1's wording); (c) chain replays from boot (long, drift-prone). *Recommendation: (a).*
- **D2: no self-hosted runner (decided).** GitHub Actions (`host-ci.yml`) runs only ROM-free work: `tools/run_host_tests.sh`, the MinGW loader compile, and the new ROM-free gates (snapshot ABI gate, replay lint, same-source differential harness). `ALBW_SANITIZE=1` + `ALBW_REPLAY` and everything needing a ROM or a full link is developer-run, recorded through the PR template.
- **D3: batch promotions into minor releases (decided).** As in 4.3 *Release cadence*.
- **D4: ARM hardware (decided: research and recommend).** See 6.1.
- **D5: PR #90 is merged (`c2ec2a95`); the crash fix lands on `fix/matched-abi-livein-00521060` (decided).** Wave 0 starts by landing it with the gates in 3.4; no promotion PR merges before W0.1-W0.3 are green.

### 6.1 D4: ARM hardware recommendation

**What the port needs from an ARM box.** The `armhf` build ([tools/link.sh](../../tools/link.sh) lines 10-18, [tools/build_decomp.py](../../tools/build_decomp.py) line 41) is ARMv8 in AArch32 with `-mfpu=neon-fp-armv8 -mfloat-abi=hard`, run on a 64-bit kernel. It needs (1) cores with **AArch32 at EL0** and a kernel with `CONFIG_COMPAT` (on mixed systems Linux lists the capable cores in `/sys/devices/system/cpu/aarch32_el0`); (2) for whole-game runs, a GPU driver offering **OpenGL 3.3 core or OpenGL ES 3.2** ([native/platform/platform.c](../../native/platform/platform.c) lines 1063-1065), reached from a **32-bit** Mesa userland; (3) the README *ARM Linux* flow (build in a 32-bit container, ship with `tools/make_armhf_bundle.sh`).

**Float parity is not a reason to buy hardware.** The `armhf` port runs in IEEE mode on purpose (3.1 item 5), not in the 3DS's `FZ`/`DN` mode, so real ARM hardware reproduces the *port's* ARM behaviour, not the ARM11's. Original-ARM11 semantics come from Unicorn with `FPSCR = 0x03000000`.

**AArch32 at EL0, per core.** Yes: Cortex-A55, A72 (also at higher ELs), A76, A77, A78, X1, A710, A510 r1p0+ (optional); Neoverse N1, N2, V1. No: Cortex-A715, A520, X2 and later; Neoverse V2, V3, N3; Apple M-series (published evidence for M1). A board whose fastest cores lack AArch32 can still run `armhf` on its other cores. **Correction to the brief:** the Raspberry Pi 5's Cortex-A76 does run AArch32 at EL0; its blocker, like the RK3588's, is the GPU (Mesa V3D and Panfrost expose OpenGL 3.1 / ES 3.1, below the port's requirement).

| Option | AArch32 EL0 | GPU path for the full game | Price (Dec 2026) | Leaf differential | Whole-binary `armhf` |
|---|---|---|---|---|---|
| **Unicorn** on the x86 dev box | emulated (ARM11 MPCore model) | n/a | free | **best** for original bytes: settable `FPSCR`, scriptable | no |
| **`qemu-arm` user mode** (local or GitHub runner) | emulated | none practical (llvmpipe under emulation) | free | **best** for the ROM-free same-source variant; runs in CI | host unit tests only |
| GitHub `ubuntu-24.04-arm` runners | mixed: Neoverse N2 hosts yes, newer hosts (likely Neoverse V3) no (Halide #9752) | none | free for public repos | flaky for AArch32 | no |
| **Radxa Dragon Q6A** (QCS6490: 1+3 Cortex-A78, 4 A55; Adreno 643) | yes, all 8 cores | Freedreno: desktop GL 4.5 / ES 3.2 in Mesa docs; same driver family as the Thor bundle. 32-bit accelerated SDL on a chosen image **not yet verified** | $149.99 (6 GB), $179.99 (8 GB) at Allnet, sold out when checked | native | **likely**; board DTS in mainline Linux 6.19 |
| Raspberry Pi 5 (BCM2712, 4x A76) | yes | V3D: GL 3.1 / ES 3.1; only llvmpipe or a Zink-on-Vulkan route (unverified for 32-bit) | $110 (4 GB), $175 (8 GB) list | native; best OS and docs | CPU-side, unless Zink works |
| Orange Pi 5 (RK3588S: 4x A76, 4x A55) | yes | Panfrost: GL 3.1 / ES 3.1; GLES 3.2 only via the vendor blob | varies by seller and RAM | native | CPU-side, unless Zink or the blob works |
| Raspberry Pi 4 (4x A72) | yes | V3D 4.2: GL 3.1 / ES 3.1 | — | slower | CPU-side |
| AYN Thor (Snapdragon 8 Gen 2; the Thor Lite is a different SoC) | on some cores (`allow_mismatched_32bit_el0`, README) | Freedreno: works today | — | — | **yes**: the port's tested `armhf` device and release reference; a handheld, not an always-on box |
| Apple M-series, boards built only on Cortex-X2+/A715/A520, Neoverse V2/V3 | **no** | — | — | no | no |

**Recommendation.**

1. **Do not buy hardware for the differential harness.** `qemu-arm` (ROM-free, in GitHub Actions) and Unicorn (original bytes, local) cover leaf testing better than any board; no ARMv8 board runs ARM11 code in the 3DS's FP mode by default.
2. **Keep the AYN Thor as the `armhf` release reference** while one is available.
3. **For an always-on, headless `armhf` box (Wave 3 and minor releases), the Radxa Dragon Q6A is the candidate to buy, conditionally**: it is the only cheap headless board found whose every core runs AArch32 *and* whose open GPU driver exceeds GL 3.3 / ES 3.2, in the Thor's driver family. Buy when it is in stock and only after confirming, on the chosen OS image: `CONFIG_COMPAT=y` and `aarch32_el0` listing all cores, a native `armhf` ELF runs, and a 32-bit SDL program gets a GL 3.3 core or ES 3.2 context whose renderer is `FD643` (not `llvmpipe`). Ask the vendor or community for that probe before ordering; otherwise order one, run the probe, and return it if it fails.
4. **A Raspberry Pi 5 (4 GB, $110) is the fallback** if documentation and OS polish matter more than running the full game accelerated: good for `armhf` builds, CPU-side tests and native differential runs; the full game there needs a verified Zink path or runs on llvmpipe.

Sources: Arm Cortex-A76 and A78 TRMs (supported standards); Arm knowledge article KA006014 (execution states); Linux kernel docs, *Asymmetric 32-bit SoCs*; Marcin Juszkiewicz, *AArch64 cpu cores information table*; GitHub community discussion #127102 and halide/Halide#9752 (Arm runners); Mesa docs for Freedreno, Panfrost and Zink; Collabora (Mali-G610 ES 3.1); Igalia EOSS 2024 and Phoronix (Pi 5 V3D GL/ES 3.1); Raspberry Pi 5 product brief, Tom's Hardware, PCWorld (Pi 5 prices); Radxa Dragon Q6A docs, Allnet store, CNX Software, sbc.compare, RootCommit (Q6A specs, price, mainline); Unicorn 2 ARM CPU models.

## 7. Risks of this plan

- **Gate false positives** shrink yield; every gate keeps a reviewed allow-list with a reason per entry, and allow-list growth is reported per wave.
- **Replay maintenance cost:** re-recording after intended behaviour changes is real work; short, qualified routes keep it bounded.
- **`ghidra_sigs.json` provenance:** Ghidra output derived from the game, like the committed fallbacks; prototypes only, no code or data bytes.
- **The `(reported)` counts in Sections 1 and 3.4** have no reproducible report in this checkout; W0.6 re-derives them with pinned inputs before any wave is sized from them.
