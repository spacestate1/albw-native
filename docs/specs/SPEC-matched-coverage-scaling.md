# SPEC: Scaling Matched Decompilation Coverage Safely (32.5% toward 65-70%)

| | |
|---|---|
| Status | DRAFT rev 4 (2026-12-09): audited against `c2ec2a95`; review waves 1 (GPT 6.2 Sol) and 2 (Gemini 4 Neon) adjudicated; Sean's decisions D1-D5 in Section 6 |
| Base | `master` @ `c2ec2a95` (PR #90 merged: gated snapshot refresh to upstream `10a229df`) |
| Upstream reference | [7akeem0/albw-decomp-ai](https://github.com/7akeem0/albw-decomp-ai) @ `10a229df` (2026-11-29) |
| Related | PR #78 (`00513400` primary symbol), PR #87 (`003AB344` stack arg, `ctor_sweep`), PR #88 (`ss_convert` #79, `pmf_call_fix` gate, `--ghidra-alt` #64), PR #89 (`tanf` #69, `00339B54` `sret`), PR #90 (Phase 4 refresh), bugfix branch `fix/matched-abi-livein-00521060` (D5, in progress) |
| Decision owner | Sean |

All paths are relative to the repository root; links are written relative to this file. Line numbers
were checked against `c2ec2a95` and drift: prefer the named function when they disagree. *(verified)*
facts were re-derived from this checkout; *(reported)* facts come from the PR #90 Phase 4
classification or the D5 investigation and have no reproducible report in the repository yet.

**Guiding rule (Sean, 2026-12-09): a stable, accurate, clean code base, reached as cheaply as
possible.** No churn, no busywork: fix live bugs first, promote checks that already exist before
writing new ones, build new tooling only when a measured need justifies it, and say so in Section 7
when something is deliberately not built.

## 1. Problem and coverage gap

After PR #90 the snapshot ([decomp/jobs.json](../../decomp/jobs.json), [decomp/README.md](../../decomp/README.md)) has **26,219** rows: **8,522** matched sources (`decomp/src/src/`) and **17,697** Ghidra fallbacks (`decomp/src/ghidra_fallback/`), covering 26,558 address entries and 26,218 distinct addresses *(verified)*.

**Coverage is measured over distinct function addresses, not rows** (a Wave 3 `.cpp` row owns many addresses, so row ratios would fall as coverage rises). Two numbers, reported side by side:

- **Manifest coverage:** distinct addresses owned only by matched rows / distinct addresses. Today about `32.5%` (row ratio `8,522 / 26,219`; the address-based figure is computed in W0.1).
- **Effective-link coverage:** addresses whose final-link body is a matched object. Strong `native/` definitions override `84` of the `1,859` new matches and `163` of the kept ones (decomp/README.md), so roughly `31.6%`.

Upstream `10a229df` reports **18,667 `honest`** functions (`182` `hack`, `169` without source, `8` excluded library) *(verified against upstream's README status)*. The PR #90 classification puts **10,249** upstream-`honest` functions still on Ghidra fallback here *(reported)*:

1. **Files owning more than one address: 3,232 functions across 122 files.** The `users[e["path"]] == 1` filter in `main()` of [tools/build_decomp.py](../../tools/build_decomp.py) (lines 1545, 1556, 1563) and `matched_sources()` of [tools/matched_abi.py](../../tools/matched_abi.py) (lines 425-429) excludes them. Two different things share this bucket:
   - **Twins:** one shape-matched text reused for several addresses (comment at line 1531). They keep per-address Ghidra versions: **non-goal**.
   - **True multi-function translation units:** one `.cpp` defining several distinct functions. Wave 3.
2. **Single-file `honest` functions: 7,017.** **5,267** never re-evaluated under the PR #90 gates (PR #90 gated only the `3,474` candidates `10a229df` changed), plus PR #90's rejects: `1,411` compile/bind failures (`1,006` unresolvable nested Itanium names, `285` `no_primary`, `120` compiler errors) and `188` `matched_abi.py` rejections (the standalone report flagged `189` of `8,127`: `172` `call_args`, `15` `call_layout`, `4` `def_layout_float_order`, `3` `call_sret`, `3` `def_sret`).

**Honest ceiling and yield.** All candidates passing gives about `71.6%`. `65%` tolerates about `1,728` failures among the `10,249`; `70%` about `417`. PR #90 accepted `1,859 / 3,474 = 53.5%`, of which only `957` were fallback-to-matched additions, so `53.5%` is a proxy, not a measured backlog yield. W0.1 measures the real candidate set before any wave is sized.

PR #90 kept the narrowest surface and still shipped a crash (3.4). Every hazard below has already occurred in this port.

## 2. Goals and non-goals

Goals:

1. Raise effective-link coverage in measured waves without crashes, behaviour regressions or host-data corruption on 32-bit Linux, Windows and `armhf`/Android.
2. Fix the live defects this audit found (3.5) before promoting anything.
3. Gate the **existing** matched rows, not just new ones (`--snapshot` builds never re-gate today), and run the ROM-free gates in GitHub Actions.
4. Add closed-loop route and input-replay smokes under `ALBW_SANITIZE=1`, git-tracked under `tools/replays/` (D1).
5. Keep every `decomp/ghidra_alt/` address covered (`#64`).

Non-goals: importing upstream `hack` or `asm_semantic` matches without an ARM-verified `native/` override; promoting twins; retiring `native/` overrides before differential equivalence; x86-64 gameplay bring-up; cross-build save-state compatibility across a promoting minor release (D3; `ss_convert.c` refuses a state whose parked-stack functions changed; battery saves `Save_*.bin` stay compatible); a self-hosted CI runner (D2).

## 3. Taxonomy of observed regression risks

### 3.1 ARM byte-match (`armcc`) vs. native x86 (`clang` i386 `cdecl` / x86-64)

1. **Implicit live ARM register arguments.** Matched code omits a value that sat in `r0`-`r3` / `s0`-`s15`. Call side (a caller passes fewer registers than the callee's live-ins) is checked (`call_args`, `172` of `189` flags). **Definition side** (a definition declares fewer parameters than its own live-ins: `func_00521060()` with live-in `r0`, `func_00496FEC(char*)` with `r0, r1`) is **not checked**: the PR #90 crash class.
2. **Stack-slot and register-class mismatches that survive arg-count checks:**
   - `003AB344 -> 0018EDF8` (fixed in PR #87): `lv[0]` in an outgoing stack slot behind dummy `float` parameters; [tools/tests/stack_arg_hazard.py](../../tools/tests/stack_arg_hazard.py) detects C cases.
   - **Live on `master`:** [002A52D8_1.cpp](../../decomp/src/src/work8/sol2/variants/002A52D8_1.cpp) declares `func_002917A4(void*, f32, void*, int)` (line 30) and calls it (line 36); the effective callee is the native override [native/gameplay/func_002917A4.c](../../native/gameplay/func_002917A4.c) `(uint32_t, float*, uint8_t, float)`. Same ARM bytes, different i386 stack order (`ifii` vs `iiif`). The kept `9b615ded` source was never re-gated.
   - **Dropped parameters pass:** layout checks compare `set(mm) & set(gm)` / `set(mm) & set(cm)` (lines 343, 407), so `()` vs `(int)` has an empty intersection.
3. **`sret` and prototype drift:** `00339B54 -> 004A1B9C` (fixed in PR #89); `parse_ir()` sees direct `@symbol(...)` calls only (`RE_CALL`, line 79); `check()` never compares against `native/` override prototypes.
4. **ARM semantic idioms:** `returns_this`, `boolret` narrowing, float returns typed `void` (`tools/x87check.py`), computing `__asm {}` blocks (`asm_semantic()`, lines 134-157), strict aliasing at `-O1`, NaN compare polarity (`00514B30`), inlined `atan2Idx` decoded backwards (BOOT_LOG 160c/160d), fall-through tails (`tools/fallthrough_bin.py`).
5. **Three float environments.** The original runs every thread with `FPSCR = 0x03000000` (`FZ` + `DN`; `func_00106314`). The port's `albw_fp_set_3ds_mode()` ([native/sdk/os.c](../../native/sdk/os.c) lines 44-57) sets `FTZ` without `DAZ` on i386/x86-64 (BOOT_LOG 149) and is deliberately a **no-op on ARM** (IEEE). Denormals and NaN payloads legitimately differ between all three.
6. **ARM-ABI pointer-to-member functions:** [tools/pmf_call_fix.py](../../tools/pmf_call_fix.py) rewrites translation units, deliberately not headers, because a header PMF may hold an x86-layout value built by host or compiled C++ code (docstring, lines 16-19).

### 3.2 Linker, symbol-binding and memory-identity hazards

1. **Wrong primary symbol (`pick_primary()`, lines 790-823):** PR #78's `Owner_00513400::count()`; the `min(named, key=len)` fallback (line 816) still guesses, and `call_roots()` changes with inlining.
2. **Unowned extra globals and shadowing:** `001CB7F8` defining `func_001CB798`, `0054CDD4` defining `func_0054CE64`, 4 matches shadowed in link order (Phase 4).
3. **All decomp exports are weak** (`build_one()`, lines 987-1022), Ghidra objects too, so between two decomp objects **link order** decides; `tools/link.sh` later adds aliases, native overrides, `returns_this` thunks and `boolret` adapters. A symbol list cannot show which body binds.
4. **Private `.bss`/`.rodata` instead of `data_<ADDR>`:** `005582E8` (plus `003E2134`, `005B9CBC`). `build_one()` localizes every defined data symbol `canon_ref()` does not map (lines 975-986), which for C++ TUs includes `_ZTV`/`_ZTI`/`_ZTS`/`_ZGV` and class statics.
5. **`canon_ref()` (lines 740-756)** decides data vs code by address range; naive extension to `_ZN...`, `_ZTV..._<ADDR>` or `ct<ADDR>`/`dt<ADDR>` can bind a type-tag address. A game vtable pointer is the `_ZTV` symbol **+ 8** (the address point), so a mapping must say which one it binds.
6. **Address-map conflicts:** `133` of the `309` EU addresses in [native/extra_functions.json](../../native/extra_functions.json) are already starts in [decomp/eu_usa_map.json](../../decomp/eu_usa_map.json) (`128` naming a different USA function) *(verified)*; `gen_data.load_fn_of()` lets the extra file win. Which side is right is unknown per entry.

### 3.3 Platform and compatibility

1. **`layout64` gap (`#64`):** `560` of `4,335` layout-critical addresses have a `decomp/ghidra_alt/` file. `export_ghidra_alt()` ([tools/export_snapshot.py](../../tools/export_snapshot.py) line 91) **deletes and rebuilds** the directory from its input.
2. **Sanitizer reach:** `ALBW_SANITIZE=1` instruments the native layer only ([tools/link.sh](../../tools/link.sh) lines 36-39) and drops the fixed `.albw_*` section addresses (lines 270-276); `gen_ssmap` is non-strict there. Save states do not belong in sanitizer runs.

### 3.4 PR #90 `DungeonEast3` post-mortem (D5)

Windows playtest of PR #90 crashed (`0xc0000005` in `_Z8f_521064P8S_521064+0x4`, read of `0x3a0`) via `func_00521064 <- func_00521060`. The fix lands on `fix/matched-abi-livein-00521060`.

| # | Finding | Gate |
|---|---|---|
| F1 | `00521060` is `mov r0, r0` falling through into `00521064: ldr r0, [r0, #0x39c]`; PR #90 promoted [00521060.cpp](../../decomp/src/src/work8/lead/matched_1020/00521060.cpp) as `extern "C" void func_00521060(){ func_00521064(); }`, dropping `r0`. *(verified)* PR #90 added exactly **18** such forwarders; **all 18** have own live-in `final: ["r0"]` and callee `final: []`. | own-live-in check; F3 |
| F2 | [00496FEC.c](../../decomp/src/src/work8/lead/matched_1020/00496FEC.c) passes an uninitialised `void* heap;` (standing in for live-in `r1`) to `func_0010CEE0(0x22, heap, 4)`. *(verified)* | own-live-in check; `-Wuninitialized` |
| F3 | [livein.py](../../native/robust/tools/livein.py) trusts Capstone `regs_access()`, which drops the memory base register when it equals the destination. *(verified: Capstone 5.0.1 gives `ldr r0, [r0, #0x39c]` reads `[]`, writes `['r0']`)* `livein2.py` already patches other Capstone errors (`summarize_fixed()`, lines 61-112); add base/index reads for `ldr`/`str`/`ldrd`/`strd`/`vldr`/`vstr` (incl. writeback) there, unit-test it, regenerate `livein2.json` and `livein3.json`, publish the diff. | red test; diff report |
| F4 | `matched_abi.py` has no own-live-in check and no dropped-parameter check (`set(mm) & set(gm)`). It also reads `livein2.json` (line 50), missing `livein3.json`'s float-register fixes. | G1.2 |
| F5 | `RE_DEFINE` (line 78) is non-greedy, truncating at the first `)` (`dereferenceable(64)`); **1,988** C++ definitions miscounted *(reported)*. | balanced parsing (`split_top()`) + tests |
| F6 | The `133` EU conflicts (3.2 item 6). | each conflict reviewed; assertion: zero unreviewed |
| F7 | `6` PR #90 functions (`004E25B8`, `00521100`, `00555CFC`, `0056F89C`, `00325004`, `00383DF8`) and `27` `9b615ded` functions (`00361774`, `00556A04`, `00112D6C`, ...) flagged by the corrected checks, under triage *(reported)*. | re-gate (W0.4) |

Lesson: two independent errors reinforced each other. Every gate needs a **red test from a real past crash**, and must **fail closed** on inputs it could not analyse.

### 3.5 Live defects found by this audit (fix in Wave 0, before any promotion)

| # | Defect | Evidence | Fix |
|---|---|---|---|
| L1 | Snapshot export sweeps **local** `func_<ADDR>` helpers into `jobs.json` | `export_snapshot.py` lines 129-140 run `llvm-nm -A --defined-only` without `-g`. *(verified)* `jobs.json` has **11** multi-address matched rows (e.g. `0054CEC0.cpp` claims `0054CE64`, `00265734.cpp` claims `001534C0`), **33** duplicate addresses involving matched rows, and **25** addresses in both a matched and a Ghidra row | `-g`; rebuild those rows; hygiene assertion: each address in exactly one row |
| L2 | `boolret.py` small-return (`u8`/`s8`/`u16`/`s16`) adapters skip **3,419** of 8,522 matched rows | [tools/boolret.py](../../tools/boolret.py) line 168 takes the address from a `func_<ADDR>` object basename *(verified)* | take addresses from `jobs.json`; report how many adapters appear |
| L3 | Raw PMF calls in decomp headers used by matched TUs | e.g. `decomp/src/src/work7/gpt22/range.h` line 84 `(owner->*method)(p)` | triage each reachable site by where the PMF value comes from (ARM game data vs compiled C++); fix the ARM-data ones; add a hygiene list so new ones are reviewed |
| L4 | `ALBW_REPLAY` steps advance on keepalive presents | [native/sdk/gfx.c](../../native/sdk/gfx.c) line 412 presents every 100 ms even without a new game frame; `present_now()` -> `plat_end_frame()` -> `g_plat_frames++`, and replay consumes a step per change (qol_plat.c line 298) *(verified)*. Likely root cause of the drift in DIDNT_WORK iteration 17 | step record and replay on game frames (not keepalive presents) |
| L5 | The final link map cannot say which object won a weak symbol | `tools/link.sh` lines 198/204 run `ld.lld -r` into `albw_game.o` without `-Map` | add `-Map=$B/albw_game.map` |
| L6 | 002A52D8 ABI mismatch (3.1 item 2) and the 18 forwarders (F1) | — | fall back or fix with the D5 branch |

## 4. Prevention architecture

### 4.1 Layer 1: static and link-time gates

**Rules for every gate.** (1) A committed fixture in `tools/tests/` shows it going red on its incident. (2) Fail closed: every expected address gets a disposition (`checked`, `flagged`, `allow-listed: <reason>`, `not analysed: <reason>`); any `flagged` or `not analysed` outside the reviewed allow-list exits non-zero. (3) Each gate is *CI* (ROM-free, in [host-ci.yml](../../.github/workflows/host-ci.yml) via `tools/run_host_tests.sh`) or *local* (needs a ROM or a full link).

**Promote existing checks first (cheap):** `ALBW_STRICT_FALLTHROUGH=1` (`tools/fallthrough_bin.py`, [tools/link.sh](../../tools/link.sh) lines 324-331) and `tools/x87check.py` become blocking for newly promoted functions; `tools/proto_mismatch_scan.py` (ARG/RET/DBL mismatches, incl. `native/` overrides) runs on every promotion batch.

#### G1.1 Final-link binding gate (`tools/check_decomp_link.py`, *local*)

Two-stage provenance: `objs.txt` -> `build/albw_game.map` (L5: which `.final.o` won `func_<A>`, `func_<A>__impl`, `func_<A>__bool` inside `albw_game.o`) -> `build/albw.map` (whether `albw_game.o`, a `native/` object, `thunks.o` or the `boolret` adapters bound `func_<A>` in `build/albw`). For every `jobs.json` address the binding must be the intended one. Also: `missing_primary` (computed by `build_one()`, lines 1033-1034) added to `report.json` and required empty; no stub added to `build/stubs.c` (set difference; keep the `ALBW_*`/`albw_*` refusal and add the `rumble_*` check from AGENTS.md §4); no new private named data from a matched object.

#### G1.2 `tools/matched_abi.py` v2

1. **D5 fixes**, each with a red fixture (`00521060`, `00496FEC`, a `dereferenceable(64)` definition, `002A52D8`). `livein3.json` schema: per-register sets `final`, `strict`, `may`, `amb`; booleans `sure`, `proven`.
   - Switch the input to `livein3.json`.
   - *Own live-ins:* `regs_passed(def.kinds)` (counting hidden `this`/`sret`) must cover `set(final[a]) & ARG_REGS`; an address missing from the file or with `sure == false` is `not analysed`.
   - *Dropped parameters:* a definition or call with fewer argument slots than the effective callee's prototype fails, unless `proven == true` for the callee and the missing slot's ARM register is not in `may[callee]` (Ghidra invented an unused input).
   - Balanced parsing of `RE_DEFINE` parameters and call operands (F5).
2. **Effective callee first:** the `native/` override's prototype, then a matched definition, then Ghidra.
3. **Snapshot mode (*CI*):** `matched_abi.py --snapshot decomp` reads `decomp/jobs.json` instead of `../albw-decomp-ai/functions.json`.
   - Stage committed sources and `decomp/include` with `build_one()`'s defines and include order; cache IR by content hash + clang version (`actions/cache`).
   - Ghidra prototypes: a committed `decomp/ghidra_sigs.json` (prototype strings only) generated by `tools/export_snapshot.py` from the same dump precedence and `SIG_OVERRIDES` the build uses (`tools/build_decomp.py` lines 330-337), with a header naming dump and revision, and cross-checked against the committed `ghidra_fallback/` prototype lines.
   - `native/` prototypes: IR of the SDL-free override directories (`native/{game,robust,gameplay,compilefix,framework,core,hot,route}`); `native/{sdk,render}` need SDL3 headers that the runner lacks, so their `func_<ADDR>` prototypes are recorded as `not analysed` in CI and checked by G1.1 locally.
   - Full sweep on `master` and `release/*`; on PRs, only rows whose sources, headers or callees changed.
4. **Per-caller attribution:** flag the `caller` `parse_ir()` already records, not every owner of the file.
5. **Later, when the allow-list shows a need:** float-vs-pointer slot checks, indirect/virtual `sret`, generalised stack-slot checks, and `-Wuninitialized` on matched sources (measure F2's pattern first).

#### G1.3 Nested Itanium names (`canon_ref()` / `pick_primary()`, *CI* tests; Wave 2)

A new name pattern is accepted only with a name-to-address rule checked against the object's relocations (call targets in code; vtable/RTTI/data targets in `DATA_LO..DATA_HI`, with the `_ZTV` + 8 address point explicit). `pick_primary()` returns `None` instead of `min(named, key=len)` when candidates stay ambiguous. Every pattern gets positive and adversarial negative tests in [tools/tests/decomp_tools_test.py](../../tools/tests/decomp_tools_test.py).

#### G1.4 `ghidra_alt/` by address set (`#64`)

- A promotion whose new matched source `layout_check()` (line 459) flags for x86-64 writes `ptr32_rewrite()` of the **retiring** `decomp/src/ghidra_fallback/.../func_<ADDR>.c` (already in the repo) to `decomp/ghidra_alt/<ADDR>.c` and compile-tests it for `x86_64-linux-gnu`; no external dump needed.
- `export_ghidra_alt()` merges by address instead of `rmtree`.
- A committed `decomp/ghidra_alt.txt` lists covered addresses; [tools/tests/ghidra_alt_test.py](../../tools/tests/ghidra_alt_test.py) asserts each is still covered (by a file or an ordinary Ghidra row).

#### G1.5 Multi-function TUs (Wave 3 entry gates)

Whole-TU fallback is the only fallback: if any function in a TU is flagged, every address it owns stays Ghidra. Per-function fallback is not built (exports are weak, canonical names are weak aliases beside localized originals, and sibling calls reference those or the section directly; lines 1018-1020). Wave 3 starts only when:

1. `jobs.json` carries an explicit `{addr: symbol}` map for multi-function rows (`pick_primary()` cannot name methods by address);
2. G1.3 covers vtables, RTTI and class statics, so none is localized into private storage (3.2 item 4);
3. TUs with more than one static constructor are split or excluded (`static_init()`, lines 826-838, binds one `_GLOBAL__sub_I_*` per object);
4. `--add-symbol` aliases use the symbol's real section offset (lines 1013, 1020 hard-code `:0`);
5. `main()` places Ghidra fallbacks ahead of a partially replaced matched TU (lines 1636-1638 append them after it);
6. `boolret.py` and `x87check.py` find functions by `jobs.json`/symbol, not by file name (L2).

### 4.2 Layer 2: dynamic verification

#### G2.1 Route and replay smokes (`tools/replays/`, D1; *local* run, *CI* lint)

**What exists.**

- `ALBW_RECORD=<file>` writes a text step script of the finalized game input, one entry per **presented** frame (`g_plat_frames`): `wait N`, `hold BTN+BTN N [stick X Y] [touch X Y]`, and `mark X Y Z` every `ALBW_RECORD_MARK` frames (default `60`). The parser also accepts `press`, `touch`, `;`, hex masks and `#` comments ([native/platform/qol.c](../../native/platform/qol.c), [qol.h](../../native/platform/qol.h)). `ALBW.exe` recordings are LF (the Windows loader's `fopen` adds `b`).
- `ALBW_REPLAY=<file>` is **open-loop**. A `mark` whose 3D distance from Link exceeds `ALBW_REPLAY_TOL` (default `0.5`) prints `replay: diverged ...`; a parse error prints `replay: stopped: ...`; both quit through `quit_now()` -> `_exit(0)`, so **a failed replay exits 0**. An unreadable file only logs `replay: cannot read`. At the end the game keeps running (`replay: done after N frames; the controls are yours`).
- `ALBW_ROUTE='step;step;...'` ([native/platform/platform.c](../../native/platform/platform.c) lines 2445-2470) is **closed-loop**: `goto X Z` steers by Link's real position, `scene COURSE SCENE POINT` warps (e.g. `scene DungeonEast 3 0`), plus `press`, `wait`, `touch`, `log`, `quit`. It exists because open-loop scripts drifted (DIDNT_WORK iteration 17), and `tools/route_vane.sh` / `tools/robust_battery.sh` already use it.
- Host save states: `ALBW_SS_AT=<frame>:save|load:<slot>` (platform.c line 3330).

**Determinism traps:** keepalive presents advancing replay steps (L4); `sead::Random::init()` seeded from the system tick ([native/core/sead_random.c](../../native/core/sead_random.c)); host local time (`func_003DB398`); core-1 threads, async file loads, the audio thread and shader prewarm running on host timing; `layout.cfg`, popups and the update check changing what input means.

**Design (smallest thing that catches crashes):**

- **Closed-loop routes for mid-game content.** `S2`, `S4`, `S5`, `S7` are `ALBW_ROUTE` scripts stored as `tools/replays/<scenario>.route` (one step per line, joined by the runner): new game from boot, then `scene` to the target, then `goto`/`press` through it, then `quit`. They tolerate ASan slowdown, platform timing and combat randomness, and need **no save fixtures**, which settles D1a.
- **Open-loop replays only where frame-exact input matters and the route is short:** `S1` (boot, title, new game) and `S3` (wall-merge and items in a quiet room), as `tools/replays/<scenario>.replay` after L4 is fixed, `<= 10,800` frames, qualified by 5 consecutive baseline runs.
- **Pinned environment:** `ALBW_NO_POPUP=1`, `ALBW_NO_UPDATE_CHECK=1`, `ALBW_PLAYER_NAME`, `ALBW_AUDIO=0`, `ALBW_NO_PREWARM=1`, `ALBW_NO_STARTUP_PREWARM=1`; `ALBW_ROMFS_DIR`, `ALBW_INPUT_CFG`, `ALBW_TEXTURE_PACK` unset; a pinned `layout.cfg`. A fixed-seed switch for `sead::Random` is added only if a qualified route still diverges because of it.
- **Pass/fail:** a run passes when it reaches its end (`route: ... quit` or `replay: done` with the expected frame count), its final position check holds, and stderr has no `replay: diverged|stopped|cannot read`, `route: FAILED`, `ERROR: AddressSanitizer`, `runtime error:` or `CRASH`. **A crash fails the run even if a re-run passes.** Small code change in Wave 0: `ALBW_REPLAY_EXIT=1` sets an exit status through the shutdown path (`0` done, `4` diverged/stopped/unreadable; `3` is `ALBW_EXIT_BAD_ROM`) by setting `g_quit_req` on end and open failure and passing the status to `quit_now()`.
- **Isolation (runner `tools/replay_smoke.sh`):** a fresh temp dir for `HOME`, `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, `XDG_STATE_HOME`, `XDG_CACHE_HOME`, `ALBW_DATA_DIR`, `ALBW_STATE_DIR`, `ALBW_SAVE_DIR`, `ALBW_LAYOUT_CFG`, `ALBW_PROGRAM_CACHE`, `ALBW_PROGRAM_BIN`, `ALBW_SHOT_DIR`; explicit `ALBW_ROM` (hash checked against the script header); one instance at a time (on Windows, no running `ALBW*` process; AGENTS.md §7).
- **Files and lint:** header comments `# scenario:`, `# rom: sha256=`, `# recorded-at: <commit>`, `# env:`; LF; at most 256 KiB; recorded or written by maintainers, never derived from game data. `.gitattributes` gets `tools/replays/* text eol=lf` (and its comment stops listing "recordings" as binaries); `run_host_tests.sh` adds `.replay`/`.route` to `TEXT_EXT` (line 98) and a `replay_lint` built from `qol.c` that parses every `.replay` with a hard bound on expanded frames and checks `.route` step words against the `route_step()` list.
- **Sanitizer scope:** run all scenarios on `build/albw-san` except `S6`; `S6` (menus + `ALBW_SS_AT` save/reload) runs on the normal `build/albw`.
- **Rumble blind spot:** no controller means `rumble_hooks_read_game()` never runs (AGENTS.md §4); host tests cover it.

| Scenario | Kind | Coverage |
|---|---|---|
| `S1_boot_newgame` | replay | static constructors, title, file select, new game, first steps |
| `S2_overworld` | route | streaming, area edges, neighbour terrain, houses, Lorule portal |
| `S3_wallmerge_items` | replay | wall-merge corners; sword, bow, bombs, rods, hookshot, boomerang |
| `S4_dungeoneast3` | route | `scene DungeonEast 3`: the PR #90 crash area; enemies and damage |
| `S5_boss` | route | boss room phases, Irene bell warp |
| `S6_menus_savestate` | replay + `ALBW_SS_AT` | bottom screens, pause menu, save-state write and reload (normal build) |
| `S7_endgame` | route | final boss and credits (`#69` guard) |

#### G2.2 ARM-vs-x86 differential harness (deferred to before Wave 4)

Needed only to retire `native/` overrides (Wave 4) or to settle a specific semantic dispute. Then: Unicorn with the ARM11 MPCore model and `FPSCR = 0x03000000`, running the original EU bytes from the developer's own `build/rom/eu_code.bin`, against the linked i386 object under `FTZ`; compare return words, signed zero, NaN-ness, branch-relevant compares and written memory, with denormal expectations stated per mode pair (3.1 item 5). A ROM-free `qemu-arm` same-source variant is **not built**: it catches compiler-target differences, not the source-vs-original bugs that have actually broken this port.

### 4.3 Layer 3: rollout, bisection and releases

#### Wave roadmap

| Wave | Scope | Effective-link coverage, realistic / stretch | Exit |
|---|---|---|---|
| **Wave 0** | Measure, fix, re-gate. **W0.1** reproducible candidate tally with pinned inputs (address-based coverage, twins vs true multi-function TUs, the 5,267, per-class rejects). **W0.2** D5 branch: F1-F5 with red tests, `livein2/3.json` regenerated with diff. **W0.3** live defects L1-L5. **W0.4** `matched_abi.py --snapshot` in CI over all matched rows; F6 reviewed. **W0.5** promote existing checks (fallthrough, x87, proto scan); G1.1; G1.4. **W0.6** `ALBW_REPLAY_EXIT`, `replay_lint`, S1 and S4 qualified. | `31.6%` -> `~31.4%` / flat (re-gate fallbacks) | all CI gates green on `master`; S1 + S4 pass on `albw-san` |
| **Wave 1** | The 5,267 single-file candidates through the PR #90 pipeline + Wave 0 gates; batches of 500-1,000 by subsystem | `-> ~42%` / `~51%` | per-batch yield reported |
| **Wave 2** | Reject classes fixed by tooling: G1.3 nested names (`1,006`), `no_primary` (`285`), headers / `extern` (`117`), ABI flags with a mechanical fix | `-> ~45%` / `~58%` | each class fix has a red fixture |
| **Wave 3** | True multi-function TUs (count from W0.1), 10-20 TUs per batch | `-> ~52%` / `~65-70%` | G1.5 entry gates met |
| **Wave 4** | Optional `native/` override retirement | unchanged | G2.2 equivalence |

Realistic = `53.5%` yield on each wave's candidates; stretch = reject classes fixed, twins a small share. Both are recomputed from W0.1 and after every batch; Sean can stop a wave when its marginal yield drops. `65-70%` is the stretch target, not a commitment.

#### Bisection

A promotion batch that fails is split by **coherent promotion groups** (an address's source, its headers and metadata, its map entries), each step built in its own output directory (snapshot sources and objects are reused by mtime). Preconditions: the baseline passes; the candidate fails 3 of 3 with one failure signature. A step that fails to build or fails differently is inconclusive. This is a short script over `jobs.json`, written when the first batch fails; if both halves pass but the whole fails, the cause is an interaction and is resolved by hand or with delta debugging then.

#### Release cadence (D3)

- Promotions land on `release/v0.5`, `release/v0.6`, ... and ship only in minor releases (`VERSION` is `0.4.1`). `host-ci.yml` adds `release/*` to its `push` branches.
- Patch releases carry no promotions; a patch may **demote** a bad promotion (a crash fix), with a release note that states in that area may be refused.
- Minor release notes say save states from the previous minor may be refused; battery saves carry over.
- Before a minor release: Linux and Windows smokes, an Android build, and an `armhf` build with S1 on ARM hardware (D4).

## 5. Per-wave acceptance matrix

*CI* rows run in GitHub Actions; *local* rows are recorded with the tested SHA in the PR body ([.github/pull_request_template.md](../../.github/pull_request_template.md)).

| Check | Where | Required result |
|---|---|---|
| `bash tools/run_host_tests.sh` (17 always-on + 2 conditional suites; AGENTS.md §6 still says 13, fix in W0.3) incl. snapshot hygiene, `replay_lint` | CI | `0` failed |
| MinGW compile of `windows/loader.c` | CI | exit `0` |
| `matched_abi.py --snapshot decomp` (Wave 0+) | CI | `0` flagged / not analysed outside the allow-list |
| `git diff --check <base>...HEAD` | local | exit `0` |
| `build_decomp.py --snapshot decomp`, `tools/link.sh`, `ALBW_SANITIZE=1 tools/link.sh` with `ALBW_STRICT_FALLTHROUGH=1` | local | clean link; `never_blocks`, `.dynsym`, `gen_ssmap` pass |
| `tools/check_decomp_link.py` (G1.1) | local | intended binding for every address; `0` missing primaries; `0` new stubs |
| `bash windows/build_windows.sh`; S1 + S4 with `ALBW.exe` for gameplay promotions | local | `imports, all provided`; smokes pass |
| `build_decomp.py --snapshot decomp --arch x86_64` + `ld.lld -m elf_x86_64 -r` | local | compiles; every `ghidra_alt.txt` address covered |
| `tools/replay_smoke.sh` S1-S7 (S1, S4 from Wave 0) | local | all pass as defined in G2.1 |
| Android build; `armhf` build + S1 on ARM hardware | local, releases only | builds; S1 passes |

## 6. Decisions (Sean)

- **D1: replays are git-tracked under `tools/replays/` (decided).** Input scripts, route scripts and position checks only; zero ROM bytes. D1a (mid-game starts) is settled by closed-loop `scene` routes: no save fixtures.
- **D2: no self-hosted runner (decided).** GitHub Actions runs only ROM-free work: `tools/run_host_tests.sh` (now including snapshot hygiene and `replay_lint`), the MinGW loader compile, and `matched_abi.py --snapshot`. Builds, links, sanitizer runs and smokes are developer-run and recorded through the PR template.
- **D3: batch promotions into minor releases (decided).** 4.3 *Release cadence*.
- **D4: ARM hardware (decided: research and recommend).** 6.1.
- **D5: PR #90 merged (`c2ec2a95`); the crash fix lands on `fix/matched-abi-livein-00521060` (decided).** No promotion merges before W0.2-W0.4 are green.

### 6.1 D4: ARM hardware recommendation

**Requirements.** The `armhf` build ([tools/link.sh](../../tools/link.sh) lines 10-18, [tools/build_decomp.py](../../tools/build_decomp.py) line 41) is ARMv8 AArch32 hard-float on a 64-bit kernel. It needs (1) cores with **AArch32 at EL0** and `CONFIG_COMPAT` (mixed systems list capable cores in `/sys/devices/system/cpu/aarch32_el0`); (2) for the full game, a **32-bit** Mesa driver offering **OpenGL 3.3 core or ES 3.2** ([native/platform/platform.c](../../native/platform/platform.c) lines 1063-1065); (3) the README *ARM Linux* flow (32-bit container build, `tools/make_armhf_bundle.sh`).

**Float parity is not a reason to buy hardware:** the `armhf` port runs in IEEE mode on purpose (3.1 item 5), so a board reproduces the port, not the ARM11. ARM11 semantics come from Unicorn with `FPSCR = 0x03000000` (G2.2).

**AArch32 at EL0, per core.** Yes: Cortex-A55, A72, A76, A77, A78, X1, A710, A510 r1p0+ (optional); Neoverse N1, N2, V1. No: Cortex-A715, A520, X2 and later; Neoverse V2, V3, N3; Apple M-series (published for M1). **Correction to the brief:** the Raspberry Pi 5's Cortex-A76 does run AArch32 at EL0; the Pi 5 and RK3588 blocker is the GPU (Mesa V3D and Panfrost expose GL 3.1 / ES 3.1).

| Option | AArch32 EL0 | GPU path for the full game | Price (Dec 2026) | Whole-binary `armhf` |
|---|---|---|---|---|
| Unicorn / `qemu-arm` on x86 | emulated | none practical | free | no (Unicorn is the G2.2 oracle) |
| GitHub `ubuntu-24.04-arm` runners | mixed: Neoverse N2 yes, newer hosts no (Halide #9752) | none | free for public repos | flaky |
| **Radxa Dragon Q6A** (QCS6490: 1+3 A78, 4 A55; Adreno 643) | yes, all cores | Freedreno: desktop GL 4.5 / ES 3.2 per Mesa docs; the Thor's driver family. 32-bit accelerated SDL **not yet verified** | $149.99 (6 GB), $179.99 (8 GB) at Allnet; sold out when checked | likely; DTS in mainline 6.19 |
| Raspberry Pi 5 (4x A76) | yes | V3D GL 3.1 / ES 3.1: llvmpipe, or an unverified Zink path | $110 (4 GB), $175 (8 GB) | CPU-side only |
| Orange Pi 5 (RK3588S) | yes | Panfrost GL 3.1 / ES 3.1; ES 3.2 only via vendor blob | varies | CPU-side only |
| AYN Thor (Snapdragon 8 Gen 2) | some cores (`allow_mismatched_32bit_el0`) | Freedreno: works today | — | **yes**: the tested release reference |
| Apple M-series; boards with only X2+/A715/A520 cores | no | — | — | no |

**Recommendation.** (1) Buy nothing for differential testing; Unicorn covers it when G2.2 is needed. (2) Keep the AYN Thor as the `armhf` release reference. (3) If an always-on, headless `armhf` box becomes necessary (Wave 3 or release cadence makes the Thor a bottleneck), buy a **Radxa Dragon Q6A (6 GB)**: the only cheap headless board found whose every core runs AArch32 and whose open GPU driver clears GL 3.3 / ES 3.2. Buy it only when in stock and after confirming on the chosen OS image that `aarch32_el0` lists all cores, a native `armhf` ELF runs, and a 32-bit SDL program gets a GL 3.3 core or ES 3.2 context with renderer `FD643` (not `llvmpipe`). (4) A Raspberry Pi 5 (4 GB, $110) is the fallback only for CPU-side `armhf` builds and tests.

Sources: Arm Cortex-A76 and A78 TRMs; Arm KA006014 (execution states); Linux kernel docs, *Asymmetric 32-bit SoCs*; M. Juszkiewicz, *AArch64 cpu cores information table*; GitHub community discussion #127102 and halide/Halide#9752; Mesa docs (Freedreno, Panfrost, Zink); Collabora (Mali-G610); Igalia EOSS 2024 and Phoronix (Pi 5 V3D); Raspberry Pi 5 product brief, Tom's Hardware, PCWorld (prices); Radxa Q6A docs, Allnet store, CNX Software, sbc.compare, RootCommit; Unicorn 2 ARM CPU models.

## 7. Deliberately not built, and risks

Not built unless a measured need appears:

- per-function fallback inside multi-function TUs (G1.5);
- the ROM-free `qemu-arm` same-source differential harness (G2.2);
- a general bisection tool with automatic delta debugging (4.3);
- save-state fixtures for replays (G2.1 routes replace them);
- a fixed-seed RNG switch (only if a qualified route diverges on it);
- new hardware (D4).

Risks: gate false positives shrink yield (allow-lists carry reasons; growth reported per wave); route and replay upkeep after intended behaviour changes; `ghidra_sigs.json` is Ghidra output derived from the game, like the committed fallbacks (prototypes only); the *(reported)* counts are re-derived in W0.1 before any wave is sized.
