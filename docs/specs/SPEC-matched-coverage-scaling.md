# SPEC: Scaling Matched Decompilation Coverage Safely (32.5% toward 65-70%)

| | |
|---|---|
| Status | DRAFT rev 2 for review (2026-12-09); Sean's decisions D1-D5 recorded in Section 6 |
| Base | `master` @ `c2ec2a95` (PR #90 merged: gated snapshot refresh to upstream `10a229df`) |
| Upstream reference | [7akeem0/albw-decomp-ai](https://github.com/7akeem0/albw-decomp-ai) @ `10a229df` (2026-11-29) |
| Related | PR #78 (`00513400` primary symbol), PR #87 (`003AB344` stack arg, `ctor_sweep`), PR #88 (`ss_convert` #79, `pmf_call_fix` gate, `--ghidra-alt` #64), PR #89 (`tanf` #69, `00339B54` `sret`), PR #90 (Phase 4 refresh), bugfix branch `fix/matched-abi-livein-00521060` (D5, in progress) |
| Decision owner | Sean |

All paths below are relative to the repository root; links are written relative to this file.
Line numbers were checked against `c2ec2a95` and drift: prefer the named function when they disagree.

## 1. Problem and coverage gap

After PR #90 the snapshot ([decomp/jobs.json](../../decomp/jobs.json), [decomp/README.md](../../decomp/README.md)) compiles **26,219** objects (26,558 address entries, 26,218 distinct addresses; 340 rows carry more than one address):

- **Matched sources (`decomp/src/src/`):** **8,522** (`32.5%`): `6,663` kept from upstream `9b615ded` plus `1,859` gated `10a229df` matches (`1,775` of those are selected in the final 32-bit link; `84` are overridden by strong `native/` definitions, as are `163` of the kept ones).
- **Ghidra fallback (`decomp/src/ghidra_fallback/`):** **17,697** (`67.5%`).

Upstream `10a229df` reports **18,667 `honest`** functions (`182` `hack`, `169` `no_source`, `8` `excluded_library`). The PR #90 Phase 4 classification (run against an upstream clone at `../albw-decomp-ai`; not reproducible from this checkout alone, see G1.2 *snapshot mode*) puts **10,249** upstream-`honest` functions still on Ghidra fallback here:

1. **Files that own more than one address — 3,232 functions across 122 files.** Excluded wholesale by the `users[e["path"]] == 1` filter in `main()` of [tools/build_decomp.py](../../tools/build_decomp.py) (lines 1545, 1556, 1563) and in `matched_sources()` of [tools/matched_abi.py](../../tools/matched_abi.py) (lines 425-429). **This bucket mixes two different things** that the plan treats differently:
   - **Twins:** one shape-matched text reused for several addresses with different callees/data per address. The filter exists for these (comment at line 1531: *"files shared by many addresses ("twins") match shape only"*); they must keep per-address Ghidra versions and are a **non-goal**.
   - **True multi-function translation units:** one `.cpp` defining several distinct functions (class implementation files). These are Wave 3.
   The split between the two is not yet measured; Wave 0 produces it (deliverable W0.6).
2. **Single-file `honest` functions — 7,017:**
   - **5,267** upstream-`honest` single-file functions that were never re-evaluated under the PR #90 gates (`promote_was_honest_fb`): they sat behind `9b615ded`-era Ghidra fallbacks, and PR #90 only gated the `3,474` candidates `10a229df` changed.
   - **Phase 4 rejects out of the 3,474 evaluated:** `1,411` compile/bind failures (`1,006` unresolvable nested Itanium names such as `_ZTV19SafeString_006F5980`, `_ZN3Npc13func_00520FC0Ev`, `__cxxabiv1` RTTI, `Config_ct004FC6FC_dt004FC788`; `285` `no_primary`; `120` compiler errors: `56` missing headers such as `armcc/.../stdarg.h`, `61` conflicting `extern` declarations, `3` other) and `188` `matched_abi.py` rejections (the standalone Phase 4 report flagged `189` of `8,127` checked: `172` `call_args`, `15` `call_layout`, `4` `def_layout_float_order`, `3` `call_sret`, `3` `def_sret`), plus post-filter rejections (shadowing, unowned extra globals, private `.bss`, PMF, `asm_semantic`).

**Honest ceiling.** `8,522 + 7,017 + 3,232 = 18,771` (`71.6%`) is the upper bound if every candidate passed. PR #90's observed yield was `1,859 / 3,474 = 53.5%`. At that yield the single-file backlog alone lands near **`46%`**; `65-70%` is reachable only if the dominant reject classes (nested C++ names, missing headers, ABI flags) are fixed by tooling rather than skipped. Section 4.3 plans for that and reports realistic and stretch numbers separately.

Why a bulk copy cannot jump from `32.5%` to `65-70%`: PR #90 stayed stable by keeping the narrowest surface (single-file TUs, fallback on any doubt, manual link audits), and it *still* shipped a crash (Section 3.4). Every hazard class below has already occurred in this port.

## 2. Goals and non-goals

Goals:

1. Raise live matched coverage from `32.5%` in measured waves without crashes, behaviour regressions or host-data corruption on 32-bit Linux, Windows and `armhf`/Android.
2. Turn every manual Phase 4 audit and every PR #90 post-mortem finding into an automated gate, and run the ROM-free subset in GitHub Actions.
3. Gate the **existing** `8,522` matched entries, not just new ones (`--snapshot` builds never re-gate today).
4. Add dynamic verification (git-tracked `ALBW_REPLAY` routes under `ALBW_SANITIZE=1`) and targeted ARM-vs-x86 differential tests.
5. Keep `decomp/ghidra_alt/` (`#64`) coverage monotonic, and isolate any regression in `O(log N)` relinks.

Non-goals:

- Importing upstream `hack` or `asm_semantic` matches without an ARM-verified `native/` override.
- Promoting **twins** (Section 1, item 1).
- Retiring hand-written overrides (`native/gameplay/`, `native/compilefix/`, `native/route/`) before differential equivalence is shown.
- x86-64 gameplay bring-up (only `ghidra_alt/` coverage is maintained).
- Cross-build save-state compatibility *inside* a minor release that promotes functions (D3): `native/runtime/ss_convert.c` refuses a state when a function on a parked stack changed (`"%s was running and changed in this build"`). Battery saves (`Save_*.bin`) stay compatible.
- A self-hosted CI runner (D2).

## 3. Taxonomy of observed regression risks

### 3.1 ARM byte-match (`armcc`) vs. native x86 (`clang` i386 `cdecl` / x86-64)

1. **Implicit live ARM register arguments.** Matched code omits a value that happened to sit in `r0`-`r3` / `s0`-`s15`; natively the callee reads garbage ([tools/matched_abi.py](../../tools/matched_abi.py) docstring, `args`). Two directions exist and the current tool checks only one:
   - *call side:* a matched caller passes fewer registers than the callee's `livein2.json` `final` set (checked: `call_args`, `172` of `189` Phase 4 flags);
   - *definition side:* a matched **definition** declares fewer parameters than its own ARM live-ins (`func_00521060()` with live-in `r0`; `func_00496FEC(char*)` with live-ins `r0, r1`). **Not checked today** — the PR #90 crash class (3.4).
2. **Outgoing stack-slot and register-class mismatches that survive arg-count checks:**
   - `003AB344 -> 0018EDF8` (fixed in PR #87, [native/compilefix/func_003AB344.c](../../native/compilefix/func_003AB344.c)): `armcc` stored local `lv[0]` into the outgoing stack slot behind dummy `float` parameters. Detected for C `lv[0]` cases by [tools/tests/stack_arg_hazard.py](../../tools/tests/stack_arg_hazard.py).
   - **Live on `master`:** [decomp/src/src/work8/sol2/variants/002A52D8_1.cpp](../../decomp/src/src/work8/sol2/variants/002A52D8_1.cpp) (prototype line 30, call line 35) calls `func_002917A4(void*, f32, void*, int)` while the Ghidra definition ([func_002917A4.c](../../decomp/src/ghidra_fallback/ghidra_analyzed5_v4/002/func_002917A4.c) line 9) is `(int, float*, undefined4, float)`. On ARM both put the float in `s0`, so the bytes match; on i386 the stack order differs (`ifii` vs `iiif`). PR #90 rejected `10a229df`'s copy of `002A52D8` for exactly this, but the kept `9b615ded` source has the same bug because `--snapshot` does not re-gate.
   - **Dropped-parameter blind spot:** the definition-vs-Ghidra and call-vs-callee layout checks compare `set(mm) & set(gm)` (lines 343, 407), so a matched `()` against a Ghidra `(int)` has an empty intersection and passes.
3. **`sret` and prototype drift:**
   - `00339B54 -> 004A1B9C` (fixed in PR #89, [native/compilefix/func_00339B54.c](../../native/compilefix/func_00339B54.c)): matched C++ returning a struct by value pops the hidden pointer (`ret $4`).
   - `parse_ir()` records direct `@symbol(...)` calls only (docstring; `RE_CALL`, line 79): indirect and virtual `sret` calls are unchecked.
   - `check()` compares against matched definitions or Ghidra `sigs`, never against the real prototypes of `native/` overrides.
4. **ARM semantic idioms:** `returns_this` constructors, `boolret` narrowing, float-returning callees typed `void` (`tools/x87check.py`), computing `__asm {}` blocks (`asm_semantic()`, [tools/build_decomp.py](../../tools/build_decomp.py) lines 134-157), strict aliasing at `-O1`, NaN compare polarity (`00514B30`), and inlined `atan2Idx` blocks Ghidra decoded backwards (BOOT_LOG 160c/160d).
5. **Float environment.** Every game thread runs `vmsr fpscr, 0x03000000` (`FZ` + `DN`, round to nearest; `func_00106314` in [native/sdk/os.c](../../native/sdk/os.c)). The i386 port uses MXCSR `FTZ` **without** `DAZ` (BOOT_LOG 149: `DAZ` read float-typed integer flags as zero) and cannot emulate `DN`. Denormal *inputs* and NaN payloads therefore legitimately differ between ARM and x86: differential tests must model this (G2.2).
6. **ARM-ABI pointer-to-member functions:** state tables store ARM PMFs (`{0x10, 1}`); [tools/pmf_call_fix.py](../../tools/pmf_call_fix.py) rewrites translation units, deliberately not headers (docstring). Multi-function `.cpp` TUs make header PMF use more likely.

### 3.2 Linker, symbol-binding and memory-identity hazards

Minimal for single-function C files, dominant for nested C++ names and multi-function TUs:

1. **Wrong primary symbol (`pick_primary()`, lines 790-823).** PR #78 fixed `Owner_00513400::count()` beating `f_00513400()`. The fallback `return min(named, key=len)` (line 816) still guesses.
2. **Unowned extra globals and shadowing:** Phase 4 caught `001CB7F8` defining `func_001CB798`, `0054CDD4` defining `func_0054CE64`, and 4 promoted matches shadowed earlier in link order.
3. **Private native `.bss`/`.rodata` instead of `data_<ADDR>`:** `005582E8` (plus dead `.bss` in `003E2134`, `005B9CBC`). Class statics, RTTI and `_ZTV..._<ADDR>` vtables in C++ TUs break vtable equality, singleton identity and save-state layout if they land in private storage.
4. **`canon_ref()` (lines 740-756)** handles `base_name(_Z<len>...)` plus `func_`/`g_`/`f_`-style and `DAT_`-style names, deciding data vs code by address range. Extending it to `_ZN...`, `_ZTV..._<ADDR>` or `ct<ADDR>`/`dt<ADDR>` naively can bind a type-tag address inside a class name as a call target.
5. **Address-map drift:** [native/extra_functions.json](../../native/extra_functions.json) has `309` entries; **`133`** of their EU addresses are already function starts in [decomp/eu_usa_map.json](../../decomp/eu_usa_map.json) (`128` naming a *different* USA function, `5` identical). `gen_data.load_fn_of()` applies the extra file with `fn_of.update(...)`, so for those 128 the extra file silently wins when data words are relocated to `func_<USA>` symbols.

### 3.3 Platform and compatibility

1. **64-bit `layout64` gap (`#64`):** `560` of `4,335` layout-critical distinct addresses have a `decomp/ghidra_alt/` fallback; `3,775` compile their 32-bit-layout matched source on x86-64 (decomp/README.md, *64-bit layout*). Promoting a Ghidra function without archiving its Ghidra text widens the gap.
2. **Save-state churn:** see D3.

### 3.4 PR #90 `DungeonEast3` post-mortem (D5)

Windows playtest of PR #90 crashed with `0xc0000005` in `_Z8f_521064P8S_521064+0x4` (read of `0x3a0`, `eax 0x4`) via `func_00521064 <- func_00521060`. The root-cause fix lands separately on `fix/matched-abi-livein-00521060`; this spec folds in the hazard classes it exposed. Facts marked *(verified)* were re-checked on `c2ec2a95` for this revision; the rest are reported by the investigation.

| # | Finding | Gate that would have caught it |
|---|---|---|
| F1 | `00521060` is `mov r0, r0` (NOP) falling through into `00521064: ldr r0, [r0, #0x39c]`. PR #90 promoted [00521060.cpp](../../decomp/src/src/work8/lead/matched_1020/00521060.cpp) as `extern "C" void func_00521060(){ func_00521064(); }`, which drops `r0`/`this` on i386. *(verified)* PR #90 added exactly **18** such zero-argument forwarders (`func_X(){ func_X+4(); }`), and **all 18** have own live-in `final: ["r0"]` with callee `final: []`. | G1.2 own-live-in check; F3 fix |
| F2 | [00496FEC.c](../../decomp/src/src/work8/lead/matched_1020/00496FEC.c) declares `void* heap;` uninitialised as a stand-in for live-in `r1` and passes it to `func_0010CEE0(0x22, heap, 4)`. *(verified: live-ins `r0, r1`; definition takes one parameter)* | G1.2 own-live-in check; `-Werror=uninitialized` signal |
| F3 | [native/robust/tools/livein.py](../../native/robust/tools/livein.py) trusts Capstone 5.0.1 `regs_access()`, which omits the memory base register when it equals the destination (`ldr r0, [r0, #0x39c]` reports `reads=[]`). *(verified)* `00521064` has `final: []` in both `livein2.json` and `livein3.json` (`livein3` is derived from `livein2`). Fix: add `ins.operands[i].mem.base` reads, then regenerate `livein2.json` **and** `livein3.json`. | Unit test on the instruction; regenerate + diff report |
| F4 | `tools/matched_abi.py` lacks (a) the definition-side own-live-in check (`regs_passed(def.kinds) >= {r0..r3, s0..s15} & livein[a].final`) and (b) a dropped-parameter check (the `set(mm) & set(gm)` intersection, lines 343/407, passes `()` vs `(int)`). | G1.2 |
| F5 | `RE_DEFINE` (line 78) uses non-greedy `(?P<params>.*?)\)`, truncating at the first `)` of e.g. `dereferenceable(64)`; the investigation counts **1,988** C++ definitions whose parameter count is wrong. Fix: balanced-parenthesis parsing (reuse `split_top()`). | Unit tests in `tools/tests/decomp_tools_test.py` |
| F6 | `133` stale EU collisions between `native/extra_functions.json` and `decomp/eu_usa_map.json` *(verified, 3.2 item 5)*. | New `snapshot_hygiene` assertion: zero EU collisions |
| F7 | `6` PR #90 functions (`004E25B8`, `00521100`, `00555CFC`, `0056F89C`, `00325004`, `00383DF8`) and `27` pre-existing `9b615ded` functions (`00361774`, `00556A04`, `00112D6C`, ...) flagged by the corrected checks, under triage on the bugfix branch. | Re-gate of all matched entries (W0.3) |

Lesson: PR #90's gates passed because two independent errors cancelled (the callee looked like it read nothing, and nothing checked the definition's own inputs). Each gate therefore needs a **red test built from a real past crash** before it is trusted (G1 *gate acceptance rule*).

## 4. Three-layer prevention architecture

### 4.1 Layer 1 — static and link-time gates

**Gate acceptance rule.** A gate counts only when a test shows it going red on the incident it was written for (`00521060`, `00496FEC`, `002A52D8`, `003AB344`, `00339B54`, `005582E8`, `001CB7F8`, ...), committed as a fixture in `tools/tests/`.

**Where gates run (D2).** Each gate is tagged *CI* (ROM-free; runs in [.github/workflows/host-ci.yml](../../.github/workflows/host-ci.yml) through `tools/run_host_tests.sh`) or *local* (needs `build/rom/eu_code.bin`, which `--snapshot` builds read for static constructors, or a full link).

#### G1.1 Link-ownership, shadowing and data-identity gate (`tools/check_decomp_link.py`, *local*)

Against `build/decomp/report.json`, the objects it lists, `build/stubs.c` and `build/albw.ssmap`, diffed with the previous release's build:

- **Exact export ownership:** every matched object exports only the `func_<ADDR>` of its `jobs.json` row (plus `func_<ADDR>__impl` when in `decomp/returns_this.json`); zero other global `func_*` / `sub_*` / `f_*`.
- **Zero shadowing:** no promoted address is exported by an earlier object in link order.
- **Zero new tripwire stubs:** `build/stubs.c` diff empty (`tools/link.sh` already fails on stubbed `ALBW_*`/`albw_*`, lines 261-264).
- **No private game data:** no new named `.data`/`.bss`/`.rodata` symbol from a matched object that should be `data_<ADDR>`; `albw.ssmap` ranges unchanged.

#### G1.2 `tools/matched_abi.py` v2

1. **D5 fixes first:** own-live-in check (F4a), dropped-parameter check (F4b), balanced `RE_DEFINE` (F5), all with red tests built from `00521060`, `00496FEC` and a `dereferenceable(64)` definition.
2. **Snapshot mode (*CI*):** `matched_abi.py --snapshot decomp` reads `decomp/jobs.json` instead of `../albw-decomp-ai/functions.json` (today `matched_sources()` and `main()` need the upstream clone and `import_ghidra`). Ghidra prototypes come from a new committed `decomp/ghidra_sigs.json` (prototype strings only, written by `tools/export_snapshot.py`; no ROM bytes, the same provenance as the committed `ghidra_fallback/` texts). Inputs are then all in git (`decomp/`, `native/robust/tools/livein2.json`), so the check runs in GitHub Actions over **all** matched entries, existing `9b615ded` ones included.
3. **Per-caller attribution:** keep the `caller` that `parse_ir()` already records and flag that function rather than every owner of the file (needed for multi-function TUs).
4. **`native/` prototypes:** compare calls into addresses that `native/` overrides against the override's compiled IR signature, not Ghidra's.
5. **Remaining blind spots:** explicit float-vs-pointer slot mismatches (catches `002A52D8`); indirect/virtual calls carrying `sret`; generalised outgoing stack-slot checks beyond `stack_arg_hazard.py`.
6. **Cheap source signal:** compile matched sources with `-Wuninitialized -Wsometimes-uninitialized` and fail on an uninitialised local passed as an argument (F2's pattern). Measure the hit count in Wave 0 before making it blocking.

#### G1.3 Nested Itanium names in `canon_ref()` / `pick_primary()` (*CI* unit tests)

- **Kind-checked addresses:** `_ZTV`/data names must resolve inside `DATA_LO..DATA_HI`; `C1`/`C2`/`D0`/`D1`/`D2` and method names inside code; never take an address embedded in a *type* name as a call target.
- **Fail closed:** in `pick_primary()`, return `None` (`no_primary`) instead of `min(named, key=len)` when `canon_ref` and `call_roots` leave more than one candidate.
- **Tests:** every new pattern gets positive and adversarial negative cases in [tools/tests/decomp_tools_test.py](../../tools/tests/decomp_tools_test.py).

#### G1.4 Automatic `ghidra_alt/` archiving (`#64`, *local*)

When a wave converts a fallback address to a matched source that `layout_check()` (line 459) flags for x86-64, export its `ptr32`-converted Ghidra text to `decomp/ghidra_alt/<ADDR>.c` (`tools/export_snapshot.py --ghidra-alt`). `560` is a floor; [tools/tests/ghidra_alt_test.py](../../tools/tests/ghidra_alt_test.py) asserts it never drops.

#### G1.5 Per-function fallback inside multi-function TUs (Wave 3 only)

`localize_impls()` (lines 1124-1139) is the wrong primitive for an ABI-broken function: localizing keeps the TU's own calls on the broken body (its docstring: *"The object's own calls keep reaching its body under the new name"*). Use instead:

1. `llvm-objcopy --weaken-symbol=func_<ADDR>` on the TU object and link the Ghidra version as the strong definition, so every relocation against the global symbol (including calls from siblings under `-ffunction-sections`) reaches the Ghidra body;
2. rebuild that TU with `-fno-inline-functions` (or mark the function `noinline`), because a body clang already inlined into a sibling cannot be redirected;
3. fall back the **whole TU** when the flagged function is `static`, inlined anyway, or owns class statics/vtables; start with whole-TU fallback and add (1)-(2) only when the yield justifies it.

### 4.2 Layer 2 — dynamic and differential verification

#### G2.1 Git-tracked replay smoke suite (`tools/replays/`, D1; *local*, D2)

**What exists** ([native/platform/qol_plat.c](../../native/platform/qol_plat.c), [native/platform/qol.c](../../native/platform/qol.c), [qol.h](../../native/platform/qol.h)):

- `ALBW_RECORD=<file>` writes a **text step script** of the finalized game input (after single-screen remaps), one line per run of identical frames: `wait N`, `hold BTN+BTN N [stick X Y] [touch X Y]`, `press BTN [N]`, `touch X Y [N]`, plus `mark X Y Z` position checkpoints every `ALBW_RECORD_MARK` frames (default `60`, `0` = none) and `#` comments. Buttons use the `ALBW_ROUTE` names (`A`, `B`, `START`, `CUP`, ...); circle pad `-156..156`; touch `0..319 x 0..239`.
- `ALBW_REPLAY=<file>` injects those frames once per game frame. A `mark` further than `ALBW_REPLAY_TOL` (default `0.5`, ground plane and height) from Link's position (`route_player_pos()`, the game's `00520FC0`) prints `replay: diverged at line L (frame F) ...` and sets `g_quit_req`. A parse error prints `replay: stopped: line L: ...` and quits. **At the end of the script the game does not quit**: it prints `replay: done after N frames; the controls are yours` and keeps running.
- The parser accepts `\r` as whitespace, but `ALBW_RECORD` opens its file in text mode (`fopen(rec, "w")`), so a recording made by `ALBW.exe` on Windows has CRLF line endings.

**Determinism traps (why replays are not frame-exact by default):**

1. *Open-loop timing drift:* [native/DIDNT_WORK.md](../../native/DIDNT_WORK.md) (iteration 17) records Link's position at frame ~14,400 differing between runs with identical input (load and pacing variance). The closed-loop `ALBW_ROUTE` (`goto X Z`) exists because of this. Long replays will diverge without any code change; `ALBW_SANITIZE=1` (slower) makes it worse.
2. *Host clock:* `func_003DB398` ([native/sdk/boot_extra.c](../../native/sdk/boot_extra.c)) returns host local time (Play Coin date). Anything date-driven differs between runs.
3. *Start state:* a replay starts at process start, so it replays boot, title and file select; it can only reach mid-game content by replaying the whole way there, or from a battery save in an isolated `ALBW_SAVE_DIR` (D1a).
4. *Blocking UI:* first-run and name-entry popups (`ALBW_NO_POPUP=1`, `ALBW_PLAYER_NAME`), the update check (`ALBW_NO_UPDATE_CHECK=1`) and the user's `layout.cfg` change what the input means; background pause is already skipped while replaying.
5. *Sanitizer layout:* the `ALBW_SANITIZE=1` link drops the fixed `.albw_ro/.albw_rw/.albw_zi` addresses ([tools/link.sh](../../tools/link.sh) lines 270-276; i386 ASan needs that range), so save states never cross between `build/albw` and `build/albw-san`.

**Design:**

- **Short, mark-dense segments:** each scenario at most ~5 minutes (`<= 18,000` frames), marks every 60 frames, `ALBW_REPLAY_TOL` left at the default. Re-record a scenario when an intended behaviour change moves Link, in the same PR, with the reason in its header.
- **File format and hygiene:** `tools/replays/<scenario>.replay`, plain LF text (`.gitattributes`: add `tools/replays/*.replay text eol=lf`, and correct the comment that lists "recordings" among byte-exact binaries). Header comments carry `# scenario:`, `# start: boot` or `# start: save sha256=<hex>`, `# recorded-at: <commit>`, `# build: linux-i386|albw-san|windows`. Hard cap **256 KiB** per file. Only the step words above are allowed, so a file can carry **no ROM bytes**. Strip CRs from Windows recordings before committing (the `scripts_and_metadata` CR tripwire enforces it).
- **CI lint (*CI*, ROM-free):** a `tools/run_host_tests.sh` check compiles `native/platform/qol.c` (as `platform_standalone` already does for `qol_test`) into a small `replay_lint` that parses every `tools/replays/*.replay` to `QOL_RP_END` with no `QOL_RP_ERROR`, and checks size, LF and header fields.
- **Exit semantics (small code change, Wave 0):** `ALBW_REPLAY_EXIT=1` quits with status `0` at script end and status `4` on divergence or parse error (`3` is taken by `ALBW_EXIT_BAD_ROM`). Until then the runner must parse stderr and kill the process after `replay: done`.
- **Runner `tools/replay_smoke.sh` (*local*):** per scenario, a fresh temp dir for `HOME`, `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, `XDG_STATE_HOME`, `XDG_CACHE_HOME`, `ALBW_DATA_DIR`, `ALBW_STATE_DIR`, `ALBW_SAVE_DIR`, `ALBW_LAYOUT_CFG`, `ALBW_PROGRAM_CACHE`, `ALBW_PROGRAM_BIN`, `ALBW_SHOT_DIR`; `ALBW_TEXTURE_PACK` unset; `ALBW_ROM` pointing at the developer's own ROM; `ALBW_NO_POPUP=1`, `ALBW_NO_UPDATE_CHECK=1`; one instance at a time (never concurrent GPU runs, AGENTS.md §7); a wall-clock timeout. **Pass** = `replay: done` reached, no `replay: diverged|stopped|cannot read`, no `ERROR: AddressSanitizer` / `runtime error:` lines, no `CRASH`. A divergence is re-run twice before it counts (trap 1).
- **Rumble blind spot:** headless runs without a controller keep `rumble_is_active_target() == 0`, so `rumble_hooks_read_game()` stays untested (AGENTS.md §4); keep it in host tests.

| Scenario | Start | Coverage |
|---|---|---|
| `S1_boot_newgame` | boot | static constructors, title, file select, new game (`Demo1` -> `IndoorLight1`), first overworld steps |
| `S2_overworld` | save | streaming, area edges and neighbour terrain, houses/shops, Lorule portal |
| `S3_wallmerge_items` | save | wall merge corners/seams; sword, bow, bombs, rods, hookshot, boomerang |
| `S4_dungeoneast3` | save | Eastern Palace incl. the PR #90 `DungeonEast3` crash route; enemy AI and damage |
| `S5_boss_warp` | save | multi-floor dungeon, switches, boss phases, Irene bell warp |
| `S6_menus_savestate` | save | bottom screens (Items, Gear, Map, Maiamai), pause menu, save-state write + reload in one build |
| `S7_endgame` | save | final boss and credits (`#69` guard) |

#### G2.2 ARM-vs-x86 differential harness (leaf / math / collision functions)

Two complementary oracles, both on an x86-64 host:

- **ROM-free, *CI*:** compile the *same* matched source twice — `--target=armv7a-linux-gnueabihf` with the build's `ARM_FLAGS` (`-march=armv8-a -mfpu=neon-fp-armv8 -mfloat-abi=hard -fsigned-char -ffp-contract=off`, [tools/build_decomp.py](../../tools/build_decomp.py) line 41) and i386 with the build's SSE flags — and run both on generated inputs, the ARM side under `qemu-arm` user mode (`qemu-user-static` in the GitHub runner). Catches target-dependent C semantics (UB, signedness, float contraction, NaN compares) with no game bytes.
- **ROM-backed, *local*:** load the developer's own `build/rom/eu_code.bin` into Unicorn (an ARMv6K/VFPv2 CPU model, `FPSCR = 0x03000000` as `func_00106314` sets it) and call the original function's EU address; compare with the linked i386 object. Catches source-vs-original divergence (a dropped live-in such as F1 shows up as an output that depends on the random `r0`).

Inputs: random plus IEEE-754 edges (`+-0.0`, NaN, `+-inf`, `FLT_MIN`, denormals, `INT_MIN`/`INT_MAX`). Comparison rule (3.1 item 5): any NaN equals any NaN (ARM `DN`), and results for denormal *inputs* are reported separately (x86 has no `DAZ`) rather than failing. First targets: `boolret` leaves, math/curve helpers, `00514B30`-style NaN compares, the inlined `atan2Idx` replacements.

Where physical ARM hardware fits is D4.

### 4.3 Layer 3 — phased rollout, bisection and releases

#### Wave roadmap

Waves are ordered by **cost per verified function**: no new tooling before tooling-heavy work, re-gating before promoting.

| Wave | Scope | Matched coverage (realistic / stretch) | Entry -> exit |
|---|---|---|---|
| **Wave 0** | D5 fixes and gates; re-gate everything already matched | `32.5%` -> `~32.3%` (fallbacks from re-gating: the 18 forwarders unless fixed, F7's 33, `002A52D8`) | W0.1 land `fix/matched-abi-livein-00521060` (F1-F5 with red tests); W0.2 regenerate `livein2.json`/`livein3.json` and diff; W0.3 `matched_abi.py --snapshot` in CI over all 8,522 entries; W0.4 F6 assertion; W0.5 G1.1 + G1.4; W0.6 measure twins vs true multi-function TUs; W0.7 `tools/replays/` S1-S4, `replay_lint`, `ALBW_REPLAY_EXIT`; W0.8 G2.2 ROM-free harness skeleton |
| **Wave 1** | The 5,267 never-re-gated single-file candidates through the existing PR #90 pipeline plus Wave 0 gates; batches of 500-1,000 by subsystem (`core`/`sead`/math first) | `-> ~43%` / `~52%` | No tooling change needed; yield measured per batch |
| **Wave 2** | Reject classes fixed by tooling: G1.3 nested names (`1,006`), `no_primary` (`285`), missing headers / conflicting `extern` (`117`), ABI flags with a mechanical fix | `-> ~47%` / `~58%` | G1.3 tests green; every class fix has a red fixture |
| **Wave 3** | True multi-function TUs (count from W0.6, at most 3,232 functions), 10-20 TUs per batch, `core` -> `gameplay` -> scene/UI | `-> ~52-55%` / `~66-70%` | Per-caller G1.2; G1.5 whole-TU fallback first; G1.1 vtable/statics identity |
| **Wave 4** | Optional retirement of `native/` overrides | unchanged | Only after G2.2 equivalence; keep `native/compilefix/` ABI guards |

The stretch column assumes reject classes are fixed rather than skipped; the realistic column applies PR #90's `53.5%` yield. Report both after every batch so Sean can stop a wave when its marginal yield falls.

#### Bisection (`tools/bisect_decomp.py`, *local*)

`decomp/jobs.json` is a flat manifest whose row order PR #90 preserved, so a failing batch of `N` changed rows can be bisected:

1. Confirm the failure reproduces 3 of 3 times (replay drift, trap 1, is not a bisectable failure).
2. Build a `jobs.json` with the first half of the changed rows from the candidate and the rest from the baseline; `build_decomp.py --snapshot decomp` (incremental) + `tools/link.sh` + the reproducer.
3. Recurse: `ceil(log2 N)` relinks (`<= 10` for `N = 1,000`).
4. If both halves pass but the whole fails, the cause is an interaction (a caller/callee pair that only agrees when both are promoted, or both fall back): switch to delta debugging (`ddmin`) over the remaining set.
5. Wave 3: bisect TUs first, then functions inside the TU with G1.5.

#### Release cadence (D3)

Wave 1-3 promotions land on a staging branch (`release/v0.5`, then `release/v0.6`) and reach players only in planned minor releases (`v0.5.0`, `v0.6.0`; `VERSION` is `0.4.1` today). Patch releases (`v0.5.x`) carry no snapshot promotions. Each minor release note says that save states from the previous minor may be refused (`ss_convert.c`), while battery saves (`Save_*.bin`) carry over.

## 5. Per-wave acceptance matrix

Every wave PR passes all rows on its final signed commit; *CI* rows run in GitHub Actions, *local* rows are recorded in the PR body (template: [.github/pull_request_template.md](../../.github/pull_request_template.md)).

| Check | Where | Command | Required result |
|---|---|---|---|
| Host suites, LF tripwire, snapshot hygiene, `decomp_tools`, `ghidra_alt` | CI | `bash tools/run_host_tests.sh` (17 always-on suites + 2 optional differential suites; AGENTS.md §6 still says 13) | `0` failed |
| Windows loader compile | CI | MinGW step in `host-ci.yml` | exit `0` |
| Snapshot ABI gate (Wave 0+) | CI | `matched_abi.py --snapshot decomp` | `0` flags outside the reviewed allow-list |
| Replay lint (Wave 0+) | CI | `replay_lint` in `run_host_tests.sh` | every `tools/replays/*.replay` parses, LF, `<= 256 KiB` |
| Whitespace | local | `git diff --cached --check` | exit `0` |
| 32-bit link + ASan link | local | `build_decomp.py --snapshot decomp`, `tools/link.sh`, `ALBW_SANITIZE=1 tools/link.sh` | clean link; `never_blocks`, `.dynsym`, `gen_ssmap` pass |
| Link ownership / data identity | local | `tools/check_decomp_link.py` | exact ownership, `0` shadowing, `+0` stubs, `+0` private data |
| Windows build | local | `bash windows/build_windows.sh` | `imports, all provided` |
| 64-bit snapshot | local | `build_decomp.py --snapshot decomp --arch x86_64` + `ld.lld -m elf_x86_64 -r` | compiles; `ghidra_alt/` count not lower |
| Replay smoke | local | `ALBW_SANITIZE=1` + `tools/replay_smoke.sh` S1-S7 (S1-S4 in Wave 0) | all `done`, `0` sanitizer reports, `0` divergences after 2 re-runs |
| `armhf` smoke (Wave 3, releases) | local, ARM | `ALBW_ARCH=armhf` build + S1 on ARM hardware (D4) | boots to field, S1 `done` |

## 6. Decisions (Sean)

- **D1 — Replays are git-tracked under `tools/replays/` (decided).** Pure input + position-mark text, zero ROM bytes, format and hygiene as in G2.1. **D1a (open):** scenarios S2-S7 need a mid-game start. Options: (a) keep battery-save fixtures local and identify them by `sha256` in the replay header (fits D1 as written); (b) also commit `Save_*.bin` fixtures (no ROM bytes, but binary game state, outside D1's wording); (c) reach mid-game by chaining replays from boot (long, drift-prone). *Recommendation: (a) now; revisit (b) if fixtures drift between developers.*
- **D2 — No self-hosted runner (decided).** GitHub Actions (`host-ci.yml`) runs only ROM-free work: `tools/run_host_tests.sh`, the MinGW loader compile, and the new ROM-free gates (snapshot ABI gate, replay lint, ROM-free differential harness). `ALBW_SANITIZE=1` + `ALBW_REPLAY` and everything needing a ROM or a full link is developer-run guidance, recorded through the PR template.
- **D3 — Batch promotions into minor releases (decided).** As in 4.3 *Release cadence*.
- **D4 — ARM hardware (decided: research and recommend).** See 6.1.
- **D5 — PR #90 is merged (`c2ec2a95`); the crash fix lands on `fix/matched-abi-livein-00521060` (decided).** Wave 0 starts by landing it with the gates in 3.4; no promotion PR merges before W0.1-W0.3 are green.

### 6.1 D4 — ARM hardware recommendation

**What the port needs from an ARM box.** The `armhf` build ([tools/link.sh](../../tools/link.sh) lines 10-18, [tools/build_decomp.py](../../tools/build_decomp.py) line 41) is ARMv8 in AArch32 with `-mfpu=neon-fp-armv8 -mfloat-abi=hard`, run on a 64-bit kernel. That needs (1) a core with **AArch32 at EL0** and a kernel with `CONFIG_COMPAT`; (2) for whole-game runs, a GPU driver offering **OpenGL 3.3 core or OpenGL ES 3.2** ([native/platform/platform.c](../../native/platform/platform.c) lines 1063-1065); (3) a 32-bit Mesa userland (README *ARM Linux*: build in a 32-bit container, ship with `tools/make_armhf_bundle.sh`).

Float parity is not the deciding factor: any ARMv8 core in AArch32 executes the scalar VFP instructions with IEEE single precision and honours `FPSCR.FZ`/`DN`, so with the game's `FPSCR = 0x03000000` it matches the 3DS ARM11 (VFPv2) on the scalar operations the recompiled code uses. Short-vector VFP mode is not available in ARMv8 AArch32, which does not matter because the hardware runs recompiled code, not the 3DS binary.

Correction to the brief: the Raspberry Pi 5's Cortex-A76 **does** run AArch32 at EL0 (Arm A76 TRM: "AArch32 Execution state at EL0 only"), as do the A78, A710, A510 and Neoverse N1/N2. Cores that dropped it: Cortex-A715, A520, X2 and later, Neoverse V2/V3/N3, and all Apple silicon. The Pi 5 and RK3588 problem is the **GPU**: Mesa V3D and Panfrost expose only OpenGL 3.1 / ES 3.1, below the port's requirement.

| Option | AArch32 EL0 | GPU for the full game | Price (Dec 2026) | Leaf differential | Whole-binary `armhf` |
|---|---|---|---|---|---|
| **Unicorn** on the x86 dev box | emulated (ARMv6K/VFPv2 model) | n/a | free | **best**: original bytes, settable `FPSCR`, scriptable, fast enough for leaves | no |
| **`qemu-arm` user mode** (local or GitHub runner) | emulated | only llvmpipe, emulated: impractical | free | good for the ROM-free variant (same source, two targets) | host unit tests only |
| GitHub `ubuntu-24.04-arm` runners | mixed: Neoverse N2 hosts yes, newer V3 hosts no (Halide #9752) | none | free for public repos | flaky for AArch32 | no |
| **Radxa Dragon Q6A** (QCS6490: 1+3 Cortex-A78, 4 A55; Adreno 643) | yes, all 8 cores | Freedreno: OpenGL 4.5+ / ES 3.2 (same driver family as the AYN Thor) | ~$115-150 (6 GB) | native, fast | **yes**; mainline DTS from Linux 6.19 |
| Raspberry Pi 5 (BCM2712, 4x A76) | yes | V3D: GL 3.1 / ES 3.1 (below 3.3/3.2: llvmpipe or unsupported overrides) | $110 (4 GB), $175 (8 GB) | native, fast; best OS/docs | CPU-side only |
| Orange Pi 5 / RK3588 (4x A76, 4x A55) | yes | Panfrost: GL 3.1 / ES 3.1; GLES 3.2 only via the vendor blob | ~$100-200 | native | CPU-side only without the blob |
| Raspberry Pi 4 (4x A72) | yes (all ELs) | V3D 4.2: GL 3.1 / ES 3.1 | — | slower | CPU-side only |
| AYN Thor (Snapdragon 8 Gen 2) | some cores (`allow_mismatched_32bit_el0`, README) | Freedreno: works today | — | — | **yes**: the port's tested `armhf` device; a handheld, not an always-on box |
| Apple silicon, Cortex-X2+/A715/A520 SBCs, Neoverse V2/V3 | **no** | — | — | no | no |

**Recommendation.**

1. **Do not buy hardware for the differential harness.** Unicorn (ROM-backed, local) and `qemu-arm` (ROM-free, in GitHub Actions) cover leaf fuzzing better than any board: the CI variant needs no device and no ROM, and Unicorn runs the *original* ARM11 bytes, which no ARMv8 board can do faithfully.
2. **For whole-binary `armhf` validation (Wave 3 and every minor release), buy a Radxa Dragon Q6A (6 or 8 GB) plus a 32-64 GB eMMC or NVMe.** It is the cheapest headless board that meets all three requirements: AArch32 on every core (no core pinning as on the Thor), a Freedreno GPU above GL 3.3 / ES 3.2 using the same driver family as the already-working Thor bundle, and SSH/Docker headless use (`--platform linux/arm/v7` containers run natively on an arm64 host with AArch32 EL0). Before buying, confirm the target image's kernel has `CONFIG_COMPAT=y`.
3. **Pick a Raspberry Pi 5 4 GB instead only if** documentation and OS polish matter more than running the full game on its GPU: it is fine for building `armhf`, CPU-side tests and native differential runs, but the game falls back to llvmpipe there.
4. If a Thor is already at hand, it covers release smoke today; the Q6A is the always-on, scriptable complement, not an urgent purchase. Buy it when Wave 3 starts.

Sources: Arm Cortex-A76 TRM (supported standards); Marcin Juszkiewicz, *AArch64 cpu cores information table*; GitHub community discussion #127102 and halide/Halide#9752 (Arm runners); Mesa Panfrost docs and Collabora (G610 GL/ES 3.1); Igalia EOSS 2024 and Phoronix (Pi 5 V3D GL/ES 3.1); Tom's Hardware / PCWorld (Pi 5 prices); CNX Software, sbc.compare and RootCommit (Dragon Q6A price, mainline); SBCwiki (QCS6490 Freedreno); Arm Cortex-A78 TRM.

## 7. Risks of this plan

- **Gate false positives** shrink yield; every gate keeps a reviewed allow-list with a reason per entry, and allow-list growth is reported per wave.
- **Replay maintenance cost**: re-recording after intended behaviour changes is real work; short segments keep it bounded.
- **`ghidra_sigs.json` provenance**: it is Ghidra output derived from the game, like the committed fallbacks; it carries prototypes only, no code or data bytes.
- **The upstream-derived counts in Section 1** depend on the Phase 4 classification files, not on this checkout; Wave 0 re-derives them in snapshot mode.
