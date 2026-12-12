# SPEC: Progress Tracker and Save Inspector (Save Editing Later)

| | |
|---|---|
| Status | DRAFT rev 1 (2026-12-12), waiting for Sean's decisions (section 9) and a cross-family review |
| Base | `master` @ `e661675b` (v0.6.0) |
| Related | [save-layout-notes.md](../research/save-layout-notes.md) (the facts this SPEC relies on), [AGENTS.md](../../AGENTS.md) sections 1–2 (weak symbols, save-state guardrails), PR #76 (save sets, atomic writes), [SPEC-update-flow.md](SPEC-update-flow.md) (house style) |
| Decision owner | Sean |

All paths are relative to the repository root.

## 1. Why

On 2026-12-12 Sean spent a session chasing a "missing" Maiamai.

- **What happened:** a game guide plus a web save inspector suggested the Maiamai was under the rock next to save state slot 6.
- **What was true:** both remaining Maiamai were somewhere else. The port was fine; the guide had been misread.
- **What it cost:** an hour of investigation, done by hand. The notes record the flag decode, the ROM placement and the warp-and-lift checks.

The port already has the save, the ROM and the live game state. It could answer three questions directly:

1. **Which collectibles does this file still miss?** (Maiamai, heart pieces, chests, weather vanes, fissures…)
2. **Where are they?** Area, and on request the position, without spoilers by default.
3. **Is this the game or the port?** If a check is missing, a debug action should take you there so you can see whether it spawns.

Save **editing** (fixing a file, setting up test saves) is a natural follow-on. It carries more risk, so it is a separate, later phase (section 6).

## 2. What exists today (audited at `e661675b`)

- **No progress UI.** The pause menu (`native/platform/menu.c`) has six sections: File, Display, Screens, Controls, Support, Advanced (`menu.c:109-110`, `ui_layout.h:18-24`). Warp and spawn debug rows sit at the end of Advanced (`menu.c:1360-1362`).
- **The right-hand inspector card** (`menu.c:2488-2500`) shows a save-state preview or the live preview. It is the natural place for a progress panel.
- **The menu runs on the main thread inside `plat_end_frame`** (`platform.c:3459`), after `albw_sched_block_begin()` has released the app core (`platform.c:3441`).
  - Reading main-thread game state from the menu is consistent from frame to frame.
  - **Writing** live game memory from the menu is not safe. Two existing patterns queue the work instead: `dbg_tick()` (`debugtools.c:94-123`) and the save-state request at the top of `plat_end_frame`.
- **Safe guest reads:** `dbg_guest_ptr()` (`native/runtime/debug_spawn.c:28-43`) checks guest pointers. `albw_debug_player_pos()` reads the player-data root `data_0070FB60`, the same root as the save object `PD->m10`.
- **Save files** are `<ALBW_SAVE_DIR>/savedata/Save_{0,1,2}.bin` and `SaveCommon.bin` (`native/sdk/fs.c`). The game writes them in place.
  - Save sets (`menu.c:339-449`) are the only port code that edits these files. They back up to `save-backup/<time>/`, copy files with plain `copy_file` (no fsync, no rename), then call `plat_restart()`.
  - Durable temp + fsync + rename writes exist for configs and save states (`qol_fsync_file`, `qol.h:165`).
  - A zlib CRC-32 exists as `static qol_crc32` (`qol.c:756`).
- **RomFS, SARC and Yaz0 readers exist at runtime** (`native/assets/romfs.h`, `sarc.h`, `yaz0.h`). There is **no BYAML reader**.
  - The stage BYAMLs (`World/Byaml/*_stage.byaml`) are loose, uncompressed, little-endian BYAML v1: 330 files, 5.8 MB.
- **Tools:** `tools/item_save.py` writes test saves but fixes only the first of three CRCs.
- **Outside the repo** (section 8 covers what may be reused):
  - the albw.vitalya.me web inspector, with 452 checks derived from GPL-2.0 randomizer data;
  - the Brionjv editor (MIT): fixed bytes only, block-1 CRC only;
  - z17-randomizer (GPL-2.0).

## 3. Facts the design relies on

All are in [save-layout-notes.md](../research/save-layout-notes.md) with sources.

- **Save layout:** `Save_N.bin` is 0x1604 bytes in three CRC-32 blocks (CRCs at `0xDFC`, `0x13FC`, `0x15FC`).
  - Event flags are at `0x40` (1024 bits).
  - Course flags are at `0x560 + course*0x40`. Bytes `0x00..0x1F` are course-local, `0x20..0x2F` are shared flags 0x100+. Overworld courses share the shared block of entry 0 (Hyrule) or 1 (Lorule).
  - Maiamai found / on hand are at `0x190` / `0x191`.
- **Every placed collectible carries its flag in the ROM** as a (scope, number) pair: scope 3 is a course flag, scope 4 an event flag. Derived from the ROM and checked against an external oracle:

  | Category | ROM count | Matches oracle |
  |---|---|---|
  | Maiamai | 100 | 100 |
  | Weather vanes | 22 | 22 |
  | Fissures | 55 | 54 |
  | Heart containers | 10 | 10 |
  | Heart pieces (placed) | 20 | 20 of 28 |
  | Chests (+ appearing keys) | 177 | — |

  Script prizes (8 heart pieces, minigames, story, NPC gifts) have no placed object.
- **Event-flag ids below 741 are remapped** to save bits by `ro_0069BC52` (`func_00120B44`). Every flag in the ROM catalogue above is 741 or higher, so it can be read raw. Anything else must go through the table.
- **Not all live state is in the file.** While Link is in a course, that course's flags live in the course object (`+0x11C`, `+0x15C`). They are copied into the table only when the course is left or the game saves (`func_001BC07C`).

## 4. Goals and non-goals

**Goals**

- G1 **Live progress.** Totals per category, updated while you play, with no in-game save needed.
- G2 **No spoilers by default.** Counts first. The list of missing checks, their areas and positions appear one opt-in level deeper.
- G3 **Clean data.** The check catalogue is built from the user's own ROM at start-up. No list taken from GPL or unlicensed sources ships in this MIT repo (section 8).
- G4 **Help with port-or-game questions.** Under Advanced, "Go to" a missing check: a scene change plus warp, as the route steps already do.
- G5 **A host tool** that decodes a save file the same way. It doubles as the test oracle.

**Non-goals (for now)**

- Editing live memory.
- Randomizer or Archipelago integration.
- A PopTracker/UAT feed (section 9, Q6).
- Item and quest-log tracking beyond what is already in the save (items are already on the game's own screens).
- Checks given by scripts, until Q3 is decided.

## 5. Design

### 5.1 Check catalogue (`native/platform/progress_catalog.c`, new)

- **At first use** (not at boot, to keep start-up time), it reads every `World/Byaml/*_stage.byaml` through `romfs_read`, with a minimal BYAML v1 reader (`native/assets/byaml.c`, new, about 200 lines, read-only, bounds-checked).
- **It keeps objects whose stage-object ID is in a small rule table**, the only hand-written data:

  | Category | ID | Flag |
  |---|---|---|
  | Maiamai | 308 | course flag `0x100 + ARG[0]`, world from the course |
  | Small chest | 35 | `ARG[5]`/`ARG[7]` |
  | Big chest | 34 | `ARG[5]`/`ARG[7]` |
  | Appearing key | 36 | `ARG[5]`/`ARG[7]` |
  | Heart piece | 99 | `ARG[5]`/`ARG[7]` |
  | Heart container | 50 | `ARG[5]`/`ARG[7]` |
  | Weather vane | 165, 464 | `ARG[4]`/`ARG[6]` |
  | Fissure | 8 with `ARG[4]==4` | `ARG[4]`/`ARG[6]` |

  - The flags are facts, written down from our own ROM analysis.
  - Chests whose scope is not 3 or 4 are left out and logged. Chests in minigame courses (`Attraction*`) are left out, because they reset by design.
- **Each entry keeps:** category, course, scene, UNQ, world position (stage-local `SRT` plus the course `SET` offset), the flag (scope, course, number), and for chests the item code `ARG[0]`.
- **Region label:** the `loc_name_*` area name read at runtime from the ROM's message archive, falling back to "FieldLight4"-style names. No Nintendo text is committed.
- **Cost:** the catalogue is cached in memory for the session. Target: under 150 ms to build, under 200 KB.

### 5.2 Progress snapshot (`native/platform/progress.c`, new)

- **Where `progress_read(&snap)` reads from:**
  - **In game:** the live data. Event flags from the live array. Course flags from the course table, overlaid with the current course object's live bytes. Maiamai counters from `PD->m10+0x508/0x509`. Every guest pointer goes through `dbg_guest_ptr`.
  - **At title or file select:** the selected `Save_N.bin` on disk, after its three CRCs pass.
- **When it runs:** when the menu opens, and at most every 30 frames while the panel is visible. Nothing runs while the panel is closed.
- **Save-state rule:** the code lives in `native/platform/` (host side, not part of save states). It holds no pointers between calls, so it is correct after a save-state load.
- **No writes.** No game function is called; only memory is read.

### 5.3 UI

- **Esc > File > Progress** row (ACTION). It switches the inspector card to the progress panel.
  - **Level 1:** a bar per category (found / total) plus an overall %. Maiamai also show on hand and handed in.
  - **Level 2:** opened with A on a category, behind a one-time "show spoilers?" confirm. It lists missing checks grouped by region, with the item for chests.
  - Filters: world (Hyrule / Lorule / dungeons), a fissure toggle, "hide found".
- **Advanced > Debug: go to missing check** (G4). It uses the selected Level-2 entry and is queued through `dbg_tick` as `scene` + `warp`, like the route steps.
- **No new top-level tab.** A seventh tab does not fit the compact layout (`ui_layout.c:400`).
- **Toast** on area change (optional, off by default): "Death Mountain: 1 Maiamai left".

### 5.4 Host tool `tools/save_inspect.py` (new)

```
save_inspect.py SAVE_DIR [--slot N] [--romfs DIR] [--json] [--missing]
```

- Checks all three CRCs. Prints the summary (hearts, rupees, Maiamai found / on hand, cleared flag).
- With `--romfs` (an extracted RomFS), it builds the same catalogue with a Python BYAML reader and lists missing checks.
- Never writes.
- `tools/item_save.py` is changed to fix all three CRCs.

## 6. Phase 3: save editing (later, separate approval)

- **Offline only:** title or file select, before a file is loaded. Live edits are out (the game holds course flags in course objects and saves field by field).
- **Writes:** to a temp file, fsync, rename. The old file goes to `save-backup/<time>/` first, as save sets do. All three CRCs are recomputed. Then `plat_restart()`.
- **Edits keep the save consistent:**
  - Maiamai found = number of set Maiamai flags; on hand ≤ found.
  - Heart pieces 0..3.
  - Every value inside the range the load check enforces (`func_002554A0`), so nothing is zeroed silently.
- **Scope of the first editor:** set or clear one catalogue check, plus the counters it implies. Raw byte editing stays in `tools/item_save.py`.

## 7. Tests and gates

- **Host tests** (`tools/run_host_tests.sh`):
  - BYAML reader on a synthetic fixture.
  - Catalogue rule table on a synthetic stage.
  - CRC fix-up on a synthetic `Save_N.bin`, generated in the test.
  - **No ROM data and no player saves are committed.**
- **ROM-backed check** (local, not CI). On the EU ROM the catalogue must give:
  - 100 Maiamai, 22 weather vanes, 55 fissures (54 + 1 story fissure), 10 heart containers;
  - chest totals logged.

  The C catalogue and the Python tool must agree exactly.
- **Repro of this session's case:**
  - On a copy of a 98/100 save, Progress shows Maiamai 98/100.
  - The two missing checks are FieldLight4 UNQ 64 and FieldLight8 UNQ 29.
  - "Go to" lands next to each one.
  - Lifting the rock and catching it raises the count to 99 without saving.
- **Guardrails:**
  - `never_blocks[]` unchanged.
  - Same-build save states load.
  - 0 exported GL symbols.
  - Windows imports all provided (BYAML reading needs no new libc calls).
  - LF only.
- **Performance:** with the panel closed, no per-frame cost; checked with `ALBW_PERF`.

## 8. Data sources and licensing (not legal advice)

| Source | Use |
|---|---|
| Our ROM analysis (stage BYAMLs, decomp) | **Yes.** The rule table, offsets and flag numbers are facts we derived. |
| Brionjv editor (MIT) | Offsets as facts, with attribution in the notes. No code. |
| vitalya inspector | No license file, so no code. Its UX ideas only (category %, hide found, world filter, fissure toggle). |
| `checks.js`, z17-randomizer, albw-archipelago (GPL-2.0) | **Not in the repo,** not even transliterated. Totals may be used privately as an oracle to cross-check our ROM-derived counts, and the notes say so. |
| Game text (area and item names) | Read at runtime from the user's ROM. Never committed. |

Hand-written names, for example for script prizes if Q3 is "yes", go in their own file written by us, with provenance recorded.

## 9. Decisions for Sean

- **Q1 Placement:** File > Progress card (recommended), or a seventh tab, or a bottom-screen overlay in dual-screen mode?
- **Q2 Spoilers:** counts first, list behind a one-time confirm (recommended), or list shown directly?
- **Q3 Script prizes:** add a small hand-written MIT list (8 heart pieces, minigames, NPC gifts; flags to be found in the decomp), or leave them out of v1 (recommended: leave out, say so in the UI)?
- **Q4 Go to:** debug-only under Advanced (recommended), or a player feature?
- **Q5 Editor:** build phase 3 at all? If yes, offline only (recommended)?
- **Q6 PopTracker/UAT feed** for community trackers: later, or never?

## 10. Open technical questions

1. **Chest scopes 0 and 2** (one chest each), and why IndoorLight12 UNQ 48 uses scope 2. Settle it from the flag-scope switch in the decomp.
2. **The address of the current course object** (the live `+0x11C` / `+0x15C` bytes) from a stable root. The research found the copy functions but not the root. It must be confirmed live (gdb or a route `log` step) before 5.2 can overlay it.
3. **Whether the game re-reads `Save_N.bin` at file select.** If it does, phase 3 might not need a restart.
4. **The `ARG[0]` item code → `item_name_*` table** in game code, so chest contents can be named.
5. **Second fissure flag `ARG[7]`, heart piece flag 990 placed twice, and the `KST` values.** None of these block v1.

## 11. Plan

| PR | Content | Size |
|---|---|---|
| 1 | `byaml.c` + catalogue + `save_inspect.py` + host tests + `item_save.py` CRC fix. No UI. | M |
| 2 | Progress snapshot (live and file) + File > Progress card Level 1. | M |
| 3 | Level 2 list, filters, Advanced "Go to". | S–M |
| 4 | (optional, after Q5) offline editor. | M |

Each PR gets a cross-family review before merge, as usual.
