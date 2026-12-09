# SPEC: Scaling Matched Decompilation Coverage Safely (32.5% to 65-70%)

| | |
|---|---|
| Status | DRAFT for review (2026-12-09) |
| Base | `master` @ `7bfa67fe` (with PR #90 @ `c9cb22b1` as the Phase 4 snapshot baseline) |
| Upstream reference | [7akeem0/albw-decomp-ai](https://github.com/7akeem0/albw-decomp-ai) @ `10a229df` (2026-11-29) |
| Related PRs & issues | PR #78 (`00513400` primary-symbol fix), PR #87 (`003AB344` stack arg + `ctor_sweep` + upstream audit), PR #88 (`#79` `ss_convert`, `pmf_call_fix` CI gate, `--ghidra-alt` `#64`), PR #89 (`#69` `tanf` null-`lr`, `00339B54` `sret` guard), PR #90 (Phase 4 gated single-file refresh) |
| Owner of decisions in Section 6 | Sean |

## 1. Problem and coverage gap

After PR #90 (`c9cb22b1`), the in-repo snapshot ([decomp/jobs.json](decomp/jobs.json), [decomp/README.md](decomp/README.md)) compiles **26,219** function jobs:

- **Matched sources (`src/`):** **8,522** (`32.5%`) — `6,663` kept from upstream `9b615ded` plus `1,859` gated updates/promotions from upstream `10a229df` (`1,775` live in the final 32-bit link after `native/` strong overrides).
- **Ghidra fallback (`src/ghidra_fallback/`):** **17,697** (`67.5%`).

Meanwhile, upstream `7akeem0/albw-decomp-ai` at `10a229df` reports **18,667 `honest`** functions (`71.2%` of our `26,219` jobs), alongside `182` `hack`, `169` `no_source`, and `8` `excluded_library`. Separating those `18,667` `honest` upstream functions against PR #90 shows **10,249** already-`honest` upstream functions still running Ghidra fallback in `albw-native`:

1. **Multi-function `.cpp` translation units — 3,232 functions across 122 files (~26.5 functions/TU):**
   Currently excluded wholesale because [tools/build_decomp.py](tools/build_decomp.py) (`users[e["path"]] == 1`, lines 1534 and 1563) and [tools/matched_abi.py](tools/matched_abi.py) (`matched_sources()`, lines 425-429) require a matched file to own a single address.
2. **Single-file `honest` functions — 7,017 functions:**
   - **5,267** unchanged single-file `honest` candidates still sitting behind `9b615ded` Ghidra fallbacks (`promote_was_honest_fb` in Phase 4 classification) — waiting on symbol canonicalization, header cleanup, or ABI verification rather than upstream matching.
   - **Phase 4 compile / bind / ABI rejects (out of 3,474 candidates evaluated):**
     - `1,411` compile or bind failures: `1,006` unresolvable nested Itanium C++ / vtable / ctor-dtor names (such as `_ZTV19SafeString_006F5980`, `_ZN3Npc13func_00520FC0Ev`, `_ZN4Vec3...`, `__cxxabiv1` RTTI vtables, and `Config_ct004FC6FC_dt004FC788` / `ActorFactory_ct0019B51C_dt0019B5EC` mangled types), `285` `no_primary`, and `120` compiler errors (`56` missing headers such as `armcc/.../stdarg.h`, `61` conflicting `extern` declarations, `3` other).
     - `188` matched ABI rejections flagged by `tools/matched_abi.py` (standalone Phase 4 ABI report recorded `189` flagged across `8,127` checked: `172` `call_args`, `15` `call_layout`, `4` `def_layout_float_order`, `3` `call_sret`, `3` `def_sret`), plus post-filter rejections (shadowed definitions, unowned extra globals, private `.bss` storage, PMF / `asm_semantic`).

Why a bulk snapshot copy cannot safely jump from `32.5%` to `65-70%`:

PR #90 stayed stable because it kept the narrowest possible surface — single-file TUs only, conservative fallback on any ABI or symbol doubt, and multi-round manual/scripted link audits. Unlocking the remaining `10,249` `honest` functions means opening **nested C++ symbol canonicalization**, **multi-function `.cpp` TUs**, and **older `9b615ded`-era backlog** where ARM `armcc` byte-equivalence does not guarantee native i386 `cdecl` or x86-64 correctness. Every regression class below has already occurred in `albw-native`.

## 2. Goals and non-goals

Goals:

1. **Raise live matched coverage safely from `32.5%` toward `65-70%`** in measured subsystem waves without introducing runtime crashes, visual/physics regressions, or host-data corruption on 32-bit Linux/Windows (or armhf/Android).
2. **Automate static and link-time invariants** so the manual checks learned during Phase 4 (unowned extra-global hijacking, shadowed objects, private `.bss` game globals, `stubs.c` regressions) run automatically before any promotion lands.
3. **Support per-function gating inside multi-function TUs** so a single ABI-broken function in a 30-function `.cpp` file falls back cleanly without either forcing all 29 siblings back to Ghidra or keeping a broken thunk in the link.
4. **Add dynamic & differential runtime verification** using deterministic `ALBW_REPLAY` routes under `ALBW_SANITIZE=1` plus targeted ARM-vs-x86 differential checks to catch semantic bugs invisible to static IR inspection.
5. **Preserve or improve 64-bit `layout64` fallback coverage (`#64`)** and provide **`O(log N)` failure isolation** via automated binary search on [decomp/jobs.json](decomp/jobs.json).

Non-goals:

- Auto-importing upstream `hack` or `asm_semantic` matches without an explicit, ARM-verified `native/` override.
- Retiring working hand-written overrides (`native/gameplay/`, `native/compilefix/`, `native/route/`) before differential equivalence is proven.
- Completing full x86-64 gameplay bring-up prior to 32-bit waves (only maintaining/improving `decomp/ghidra_alt/` coverage).
- Preserving cross-build save-state compatibility across major promotion waves (`native/runtime/ss_convert.c` intentionally rejects older states when active call-stack functions are swapped; normal `Save_*.bin` save files stay unaffected).

## 3. Taxonomy of observed regression risks

### 3.1 ARM byte-match (`armcc`) vs. native x86 (`clang` i386 `cdecl` / x86-64)

1. **Implicit live ARM register arguments (`call_args`):** Matched callers omit arguments that happened to still sit in ARM `r0`-`r3` / `s0`-`s15`; natively the callee reads stack garbage ([tools/matched_abi.py](tools/matched_abi.py#L7-L11)). This accounted for `172` of `189` flagged functions in the Phase 4 ABI audit.
2. **Outgoing stack-slot and register-class mismatches that survive arg-count checks:**
   - **Floating dummy stack hazard:** `003AB344 -> 0018EDF8` (fixed in PR #87 / [native/compilefix/func_003AB344.c](native/compilefix/func_003AB344.c)): `armcc` wrote local `lv[0]` into the outgoing stack slot while declaring dummy `float` params (VFP regs on ARM, stack slot 5 on i386). Detected for C single-file `lv[0]` cases by [tools/tests/stack_arg_hazard.py](tools/tests/stack_arg_hazard.py).
   - **Pre-existing pointer-vs-float mismatch (`ifii` vs `iiif`):** Still live on `master` in [decomp/src/src/work8/sol2/variants/002A52D8_1.cpp](decomp/src/src/work8/sol2/variants/002A52D8_1.cpp#L30-L36), which calls [decomp/src/ghidra_fallback/ghidra_analyzed5_v4/002/func_002917A4.c](decomp/src/ghidra_fallback/ghidra_analyzed5_v4/002/func_002917A4.c#L9) with `(void*, f32, void*, int)` while Ghidra defines `(int, float*, undefined4, float)`. In PR #90, `matched_abi.py` caught and rejected `10a229df`'s updated `002A52D8` for this exact `ifii vs iiif` mismatch, yet `decomp/jobs.json` retained the older `9b615ded` source (`002A52D8_1.cpp`) carrying the same bug because `ALBW_MATCHED_ABICHECK` is opt-in and `--snapshot` does not re-gate existing snapshot entries.
3. **AAPCS vs. i386 `cdecl` struct-return (`sret`) and `native/` prototype drift:**
   - **Direct `sret` mismatch (`00339B54 -> 004A1B9C`):** Fixed in PR #89 ([native/compilefix/func_00339B54.c](native/compilefix/func_00339B54.c)). Matched C++ returning a struct by value emits `ret $4` (popping the hidden result pointer), corrupting `esp` when the caller/callee side is Ghidra or `native/` (explicit pointer arg, plain `ret`).
   - **Static blind spots in [tools/matched_abi.py](tools/matched_abi.py):** First, `parse_ir()` / `check()` inspect **direct `@symbol(...)` IR calls only** (lines 26-28 and 390): indirect and C++ virtual `sret` calls (`vcall` returning a struct by value across a matched/Ghidra boundary) are unchecked. Second, `check()` compares calls against matched definitions (`mdef`) or Ghidra signatures (`sigs`), not the actual compiled C prototypes of `native/` overrides (`native/gameplay/`, `native/compilefix/`, `native/sdk/`, etc.).
4. **ARM calling-convention / semantic idioms:** `returns_this` constructors (`void` in C source, `r0 = this` on ARM), `boolret` 8-bit vs. 32-bit return narrowing, `float`-returning callees typed `void` by Ghidra (`FLOAT_RET_CALLS` / x87 `st(0)` leaks guarded by `tools/x87check.py`), `asm_semantic` `__asm {}` blocks (`tools/build_decomp.py:134-155`), strict-aliasing UB under `-O1`, and unordered NaN comparison polarity (`00514B30` ARM `vcmpe`/`bhi` vs. x86 `ucomiss`/`ja`).
5. **ARM-ABI pointer-to-member functions (PMFs):** State tables in `.albw_ro`/`.albw_rw` store ARM PMF `{addr_or_voff, adj}` pairs (e.g. `{0x10, 1}`), which x86 virtual dispatch misreads unless rewritten by [tools/pmf_call_fix.py](tools/pmf_call_fix.py) into `ALBW_PMF_CALL(...)`. Note that headers and templates shared across host and decomp TUs remain unrewritten by design (`pmf_call_fix.py:17-19`) and must be audited carefully when multi-function `.cpp` TUs expand.

### 3.2 Linker, symbol-binding, and memory-identity hazards

These hazards are minimal in single-function C files (`32.5%`) and become the primary failure mode when enabling nested Itanium C++ mangling and multi-function `.cpp` TUs (`3,232` functions):

1. **Wrong primary symbol selection (`pick_primary`):** PR #78 fixed the lifted boulder Maiamai bug where `Owner_00513400::count()` beat `f_00513400()` inside `pick_primary()` ([tools/build_decomp.py:790-823](tools/build_decomp.py#L790-L823)). In `.cpp` files containing 10-80 methods and helpers, ambiguous heuristic tie-breaking can bind a helper or method as the exported `func_<ADDR>`.
2. **Unowned extra-global hijacking & decomp shadowing:** During Phase 4 gating, manual inspection caught objects exporting unowned global symbols that hijacked other functions (`001CB7F8` defining `func_001CB798`, `0054CDD4` defining `func_0054CE64`), as well as 4 promoted matches silently shadowed earlier in link order.
3. **Private native `.bss` / `.rodata` breaking pointer identity:** Phase 4 caught `005582E8` placing a game global inside private native `.bss` instead of referencing `data_<ADDR>` in `gamedata.s` (plus dead `.bss` growth in `003E2134` and `005B9CBC`). Multi-function C++ TUs heavily use class statics, RTTI, and `_ZTV..._<ADDR>` vtables; if even one lands in private `.bss`/`.rodata` instead of its canonical `data_<ADDR>`, vtable equality checks (`this->vtbl == &data_...`), singleton identity, and save-state layout silently diverge.
4. **Over-broad `canon_ref()` regexes:** [tools/build_decomp.py:731-756](tools/build_decomp.py#L731-L756) intentionally handles only `base_name(_Z<len>...)` and `DATA_LO..DATA_HI` / code-range prefixes. Extending `canon_ref()` naively to nested `_ZN...` names, `_ZTV..._<ADDR>`, or `ct<ADDR>`/`dt<ADDR>` prefixes risks mistaking a type-encoded address inside a class name for a function or data target.

### 3.3 Platform, compatibility, and active field signals

1. **64-bit `layout64` gap (`#64`):** Only **560 of 4,335** distinct `layout64` matched addresses (`4,344` job entries) have a preserved fallback in `decomp/ghidra_alt/`, leaving **3,775** distinct addresses compiling with 32-bit pointer layouts under `--arch x86_64` ([decomp/README.md:57-61](decomp/README.md#L57-L61)). Promoting new Ghidra functions to matched C++ without archiving their prior Ghidra C source widens that 64-bit gap.
2. **Save-state invalidation churn:** Swapping functions that appear on parked call stacks makes cross-build save states non-loadable (`ss_convert.c` refuses mismatched frames). Frequent unbatched snapshot refreshes disrupt players' active save states even though `Save_*.bin` battery saves stay valid.
3. **Active PR #90 playtest crash signal (`DungeonEast3`):** Windows playtesting on `c9cb22b1` hit `CRASH 0xc0000005` in `_Z8f_521064P8S_521064+0x4` (`read of 0x3a0`, `eax 0x4`) called via `func_00521064` <- `func_00521060` (which PR #90 promoted from Ghidra fallback to `decomp/src/src/work8/lead/matched_1020/00521060.cpp`). Root cause is under separate investigation (`D5`); any newly discovered hazard class will be codified into Wave 0's static gates before further promotions proceed.

## 4. Three-layer prevention architecture

### 4.1 Layer 1 — Automated static & link-time gates

Before any wave touches `decomp/jobs.json`, the following checks must be enforced by tooling rather than manual audit:

#### G1.1 Link-ownership, shadowing & data-identity gate (`tools/check_decomp_link.py`)

Run against `build/decomp/report.json`, object `.final.o` files, `build/stubs.c`, and `build/albw.ssmap` vs. the baseline build:

- **Exact export ownership:** Every promoted matched `.o` exports strictly the `func_<ADDR>` (and `func_<ADDR>__impl` if in `decomp/returns_this.json`) declared for its `decomp/jobs.json` row, with **zero** unowned global `func_*` / `sub_*` / `f_*` symbols.
- **Zero decomp shadowing:** No promoted address appears as a weak/strong export in any earlier object in `decomp/jobs.json` link order.
- **Zero new tripwire stubs:** Diff `build/stubs.c` against baseline; any newly introduced `runtime_fatal` stub fails the gate (`ALBW_*` / `albw_*` already fail `tools/link.sh:263`).
- **Zero unintended private `.bss`/`.data` growth:** Diff `albw.ssmap` and object `.data`/`.bss` symbol exports against baseline; any new game-named data symbol or non-zero private `.bss` emitted by a matched TU (catching `005582E8`-style globals/vtables) fails until resolved to `data_<ADDR>`.

#### G1.2 `tools/matched_abi.py` v2 (per-function, multi-TU, `native/`-aware)

Upgrade [tools/matched_abi.py](tools/matched_abi.py) and enable `--abi` + `--args` gating on **all** matched sources (including existing `9b615ded` entries):

- **Per-caller attribution:** Record which defined `caller` function owns each call site in `parse_ir()` / `check()`, rather than blaming all `owners` of a file path on a single bad call.
- **Multi-function TU support + `.partial.o` fallback:** Drop the `users[path] == 1` filter once per-caller attribution is in place. When one function inside a multi-function `.cpp` file is flagged, build only that function from Ghidra fallback and localize/rename the offending function inside a sidecar `.partial.o` via [tools/build_decomp.py:1124-1140](tools/build_decomp.py#L1124-L1140) (`localize_impls` + `--redefine-sym` + `--localize-symbol` pattern), keeping the healthy sibling functions matched.
- **Verify against `native/` override prototypes:** Collect compiled LLVM IR signatures for `native/{render,sdk,game,robust,gameplay,compilefix,framework,core,route,hot}/*.c` so matched calls into `native/` overrides are checked against the *real* override ABI rather than stale Ghidra `sigs`.
- **Close known blind spots:**
  - Flag **float-vs-pointer scalar mismatches** explicitly (catching `002A52D8 -> 002917A4` across existing `9b615ded` entries too).
  - Flag **indirect and C++ virtual `sret` calls** (`sret` attribute on non-`@symbol` calls) wherever the target family cannot be proven 100% matched `sret`.
  - Generalize outgoing stack-argument checking (`stk0+`) in addition to [tools/tests/stack_arg_hazard.py](tools/tests/stack_arg_hazard.py).
  - Reserve a rule slot for whatever pattern emerges from the active `00521060`/`00521064` investigation (`D5`).

#### G1.3 Hardened `canon_ref()` / `pick_primary()` for nested Itanium C++

Expanding `canon_ref()` ([tools/build_decomp.py:740](tools/build_decomp.py#L740)) to unlock the `1,006` unresolvable C++ candidates (`_ZN...`, `_ZTV..._<ADDR>`, `ct<ADDR>`/`dt<ADDR>`) requires strict structural invariants:

- **Address-section validation:** Extracted hex addresses must match both range and symbol kind — `_ZTV` / data prefixes must fall inside `DATA_LO..DATA_HI` (`data_<ADDR>`); constructors (`C1`/`C2`), destructors (`D0`/`D1`/`D2`), and method/free calls must fall inside code text (`TEXT_LO..TEXT_HI`, `func_<ADDR>`), never binding an embedded type-tag address in a class name as a function call target.
- **Fail closed on ambiguity:** In `pick_primary()`, reject candidates (`no_primary`) rather than guessing with `min(named, key=len)` whenever multiple un-aliased exported symbols carry the target address and `canon_ref` + `call_roots` still disagree.
- **Mandatory regression tests:** Every new Itanium pattern added to `canon_ref()` or `pick_primary()` must add both positive and adversarial negative test cases to [tools/tests/decomp_tools_test.py](tools/tests/decomp_tools_test.py).

#### G1.4 Automatic `decomp/ghidra_alt/` archiving (`#64`)

Whenever a promotion wave converts a `ghidra_fallback` address to a matched source that `layout_check()` ([tools/build_decomp.py:459-487](tools/build_decomp.py#L459-L487)) flags on `--arch x86_64`, automatically stage/export the replaced `ptr32`-rewritten Ghidra `.c` into `decomp/ghidra_alt/<ADDR>.c` via [tools/export_snapshot.py](tools/export_snapshot.py) `--ghidra-alt`. Existing `560` `ghidra_alt/` coverage becomes a monotonic floor across waves.

### 4.2 Layer 2 — Dynamic & differential verification

#### G2.1 Deterministic replay smoke suite (`ALBW_RECORD` / `ALBW_REPLAY` + `ALBW_SANITIZE=1`)

The codebase already supports frame-exact input recording with periodic position checkpoints (`ALBW_RECORD=<file>` / `ALBW_REPLAY=<file>`, [README.md:202-203](README.md#L202-L203)) and an ASan/UBSan build mode (`ALBW_SANITIZE=1` in [tools/link.sh:36-60](tools/link.sh#L36-L60), which instruments the native layer and checks `malloc`/`memcpy`/`memset` from decomp objects).

Build a scripted replay smoke suite covering high-signal subsystems:

| Scenario | Primary stress coverage |
|---|---|
| `S1_boot_title_file` | 1,230 static ctors, Prepare task, title, file select, new-game start (`Demo1` -> `IndoorLight1`) |
| `S2_overworld_hyrule_lorule` | Overworld streaming, neighbouring terrain, area transitions, shops/houses, portal warp |
| `S3_wall_merge_items` | Wall merging/unmerging, corners/seams, sword/bow/bombs/rods/hookshot/boomerang |
| `S4_combat_crossbattle_e3` | Enemy AI/damage, shadow Link (`CrossBattle1`), Eastern Palace (`DungeonEast3`) |
| `S5_dungeon_boss_bell` | Multi-floor dungeon room transitions, switches, boss phase changes, Irene bell warp |
| `S6_menus_savestate_roundtrip` | Bottom screens (Items, Gear, Map, Maiamai), pause menu, save-state write + reload |
| `S7_endgame_credits` | Final boss sequence + post-boss cutscenes (`#69` regression guard) |

Operational constraints (per [AGENTS.md](AGENTS.md) §4 & §7):
- Always isolate `HOME`, `XDG_*`, `ALBW_DATA_DIR`, `ALBW_STATE_DIR`, `ALBW_SAVE_DIR`, `ALBW_LAYOUT_CFG`, `ALBW_PROGRAM_CACHE`, and `ALBW_PROGRAM_BIN` per test run so live user data is never touched.
- Never run concurrent GPU instances (`ALBW_REPLAY` runs sequentially).
- Pass criteria: clean termination (exit `0`), zero ASan/UBSan violations, and position checkpoints matching baseline.
- Headless/no-controller runs keep `rumble_is_active_target() == 0`; verify `rumble_hooks_read_game()` separately with an active rumble target in host tests or hardware checks ([AGENTS.md:23-26](AGENTS.md#L23-L26)).

#### G2.2 ARM-vs-x86 differential equivalence harness (pure / leaf / math / collision)

Complement existing C-level differential tests (`tools/tests/link_walk_test.sh`, `tools/tests/view_projection_test.sh` in [tools/run_host_tests.sh](tools/run_host_tests.sh)) with an optional host harness comparing original `eu_code.bin` ARM machine code (under Unicorn/QEMU-arm) against compiled i386 `.o` functions for pure/leaf functions across randomized and IEEE-754 edge inputs (`+0.0`, `-0.0`, `NaN`, `±inf`, `INT_MIN`/`INT_MAX`). Target candidate classes first: `boolret` leaves, math/curve helpers, and NaN-sensitive floating-point comparisons (`00514B30`).

### 4.3 Layer 3 — Phased rollout, `O(log N)` bisection & release cadence

#### Wave roadmap

| Wave | Scope | Estimated matched coverage | Entry / exit highlights |
|---|---|---|---|
| **Wave 0** | Gates & baseline hardening | `32.5%` (flat) | Land G1.1, G1.2, G1.4, G2.1 (`ALBW_REPLAY` + `ALBW_SANITIZE=1`), fix live `002A52D8 -> 002917A4`, fold PR #90 `00521060` crash fix/gate (`D5`). |
| **Wave 1** | Hardened C++ `canon_ref` + `core` / `sead` single-file backlog | `32.5% -> ~48-52%` | Batches of `500-1,000` single-file promotions (`core`, math, framework, low-risk utilities) gated by G1.1-G1.4 + G2.1. |
| **Wave 2** | Remaining single-file `gameplay` / actor / scene backlog | `~52% -> ~58-60%` | Subsystem-scoped batches of `500-1,000`; resolve safe `conflicting types` / missing headers cleanly. |
| **Wave 3** | `122` multi-function `.cpp` TUs (`3,232` functions) | `~60% -> ~66-70%` | Batches of `10-20` `.cpp` TUs ordered `core`/`sead` -> `gameplay` -> `scene`/UI, using per-function `matched_abi` + `.partial.o` fallback (G1.2) and strict G1.1 `.bss`/vtable checks. |
| **Wave 4** | Selective `native/` override retirement (optional) | Unchanged (replaces native with matched) | Only after G2.2 differential equivalence passes; preserve `native/compilefix/` ABI guards where upstream still relies on ARM quirks. |

#### Automated binary-search bisection (`tools/bisect_decomp.py`)

Because [decomp/jobs.json](decomp/jobs.json) is a flat, ordered per-function manifest (with PR #90 keeping row order stable), any crash or replay desync inside an $N$-function wave (`N <= 1,000`) can be isolated automatically without guessing:

1. Given `baseline_jobs.json`, `candidate_jobs.json`, and a failing command (e.g., `ALBW_REPLAY=S4.rec ./build/albw-san`), compute the $N$ changed rows (`delta`).
2. Split `delta` in half; synthesize a `jobs.json` with the first half set to candidate and second half reverted to baseline, run incremental `build_decomp.py --snapshot decomp` + `tools/link.sh` + reproducer.
3. Converge to the **exact single offending function in $\lceil \log_2 N \rceil$ steps** ($\le 10$ incremental relinks for $N = 1,000$).
4. Note: for a multi-function TU (`Wave 3`), bisect both at the TU level and then per-function inside the TU via `.partial.o` exclusion.

#### Save-state release policy

Every wave that swaps functions present on parked call stacks breaks cross-build save-state compatibility via `ss_convert.c`. Grouping Waves 1-3 behind planned minor releases (with explicit release-note callouts, while keeping `Save_*.bin` save files backward-compatible) avoids breaking players' active states between point updates.

## 5. Per-wave acceptance matrix

Every wave PR must pass all rows below on the final signed commit before merge:

| Check | Command / scope | Required result |
|---|---|---|
| LF & hygiene | `tools/run_host_tests.sh` (`scripts_and_metadata` LF tripwire) + `git diff --check` | Exit `0`, `0` CR bytes across tracked text files |
| Host unit & differential suites | `bash tools/run_host_tests.sh` (`32` & `64`) + `tools/tests/decomp_tools_test.py` | `100%` pass (`0` failed/skipped required tests) |
| Static ABI & PMF & stack-arg gates | `matched_abi.py` + `tools/pmf_call_fix.py --check` + `tools/tests/stack_arg_hazard.py` + `tools/tests/snapshot_hygiene.py` | Exit `0`, `0` unflagged live hazards |
| Link-ownership & data-identity gate (Wave 0+) | `tools/check_decomp_link.py` | Exact symbol ownership, `0` shadowing, `+0` stubs, `+0` unexpected `.bss`/`.data` |
| 32-bit Linux link + ASan link | `tools/build_decomp.py --snapshot decomp` + `tools/link.sh` + `ALBW_SANITIZE=1 tools/link.sh` | Clean link, `imports`/`.dynsym`/`never_blocks`/`gen_ssmap` pass |
| Windows cross-build | `bash windows/build_windows.sh` | Clean build, `imports, all provided` |
| 64-bit snapshot link parity | `tools/build_decomp.py --snapshot decomp --arch x86_64` + `ld.lld -m elf_x86_64 -r` | Zero compile errors, zero missing `ghidra_alt/` regressions vs baseline |
| Replay & sanitizer smoke (Wave 0+) | `ALBW_SANITIZE=1` + `ALBW_REPLAY` scenarios `S1`-`S7` | Exit `0`, `0` crashes, `0` ASan/UBSan hits, checkpoints match |

## 6. Open decisions for Sean

- **D1 (`ALBW_REPLAY` artifacts):** Store replay recordings (`S1`-`S7`, pure controller/key input logs with zero ROM bytes) in-repo under `tools/replays/` (versioned alongside tests) or in an external local test-data directory? *(Recommendation: `tools/replays/` in-repo so anyone with a legal ROM can run the exact regression suite.)*
- **D2 (Replay gate enforcement):** Run `ALBW_REPLAY` + `ALBW_SANITIZE=1` as a mandatory local pre-PR developer gate (requires user's ROM, cannot run on ROM-free GitHub-hosted runners), or also wire a self-hosted runner later?
- **D3 (Save-state release cadence):** Hold Wave 1-3 snapshot promotions on staging branches until planned minor releases (`v0.5.0`, `v0.6.0`), or land waves directly to `master`? *(Recommendation: batch into minor releases so players do not hit mid-milestone save-state breaks.)*
- **D4 (Differential ARM harness):** Invest in a lightweight Python/Unicorn ARM-vs-x86 leaf differential runner (`G2.2`), or rely on `G1` static gates + `G2.1` replay suite + hand-written C tests like `link_walk_test.sh`?
- **D5 (PR #90 `DungeonEast3` crash gate):** Fold the root-cause fix and new static gate rule from the active `00521060`/`00521064` investigation directly into PR #90 / Wave 0 before merging or bumping matched coverage.
