# Save layout notes: Maiamai and collectible flags

Collected 2026-12-12 while checking Sean's report of a missing Maiamai under a rock (save state slot 6, v0.6.0 `e661675b`). The port was not at fault: both remaining Maiamai spawn and can be caught (section 5). These notes are input for [SPEC-progress-tracker.md](../specs/SPEC-progress-tracker.md).

Every offset was checked against Sean's own saves (copies) and the European ROM, unless marked *(external, unchecked)*.

## 1. Files

| File | Size | Integrity |
|---|---|---|
| `save/savedata/Save_N.bin` (N = 0..2, file slots 1..3) | 0x1604 | three blocks, each followed by its CRC-32 (zlib, little-endian): `0x0000..0x0DFB` → CRC at `0x0DFC`, `0x0E00..0x13FB` → `0x13FC`, `0x1400..0x15FB` → `0x15FC` |
| `save/savedata/SaveCommon.bin` | 0x200 | CRC-32 of `0x000..0x1FB` at `0x1FC` |

All four CRCs matched on Sean's `Save_0.bin` / `SaveCommon.bin`. `tools/item_save.py` only fixes the first CRC. That is enough for item edits, but an editor that touches flags in later blocks must fix all three.

## 2. Save_N.bin fields used here

| Offset | Meaning | Source |
|---|---|---|
| `0x0C` | ASCII area key, e.g. `LocationNameUpper/loc_name_MtHeb…` (the last area the file was saved in) | seen in Sean's save |
| `0x40..` | event flags (bit `n` at `0x40 + n/8`, bit `n%8`), e.g. 866 = Great Spin, 950 = Maiamai placements enabled | vitalya inspector; 950 seen in every Maiamai placement's `FLG` |
| `0xC0..0xDF` | hearts, bottles, sword, shield, item levels | `tools/item_save.py` docstring |
| `0x18E` | rupees (u16) | `tools/item_save.py` |
| `0x190` | **Maiamai found** (u8, 0..100; set to 0 on load if over 100) | game code: `func_00556A2C` returns live `PD->m10 + 0x508`, which is serialised to file `0x190`. Sean's save: 98 |
| `0x191` | Maiamai on hand, not yet given to Mother Maiamai (u8) | `func_00556A9C` returns live `+0x509`. Sean's save: 0. Nothing stores the handed-in count: the game works it out as found − on hand (`func_0054B9D8`) |
| `0x560 + c*0x40` | **course flags** for course `c` (64 bytes = 512 bits each) | vitalya inspector; matches the live flag block in the slot 6 state byte for byte |
| `0xD60..0xD75` | player name, UTF-16LE | inspector |
| `0xD76` | hero mode (non-zero) | inspector |

`SaveCommon.bin` `0x08`: a bitmask of file slots that have beaten the game.

Course numbers follow the game's course name table (`native/platform/debugtools.c` `dbg_courses`): 0 FieldLight (Hyrule), 1 FieldDark (Lorule), 2 IndoorLight, 3 IndoorDark, 4 CaveLight, 5 CaveDark, …

**Shared overworld flags:** course flags 0x100 and up are shared between a world's field, indoor and cave courses. A Hyrule flag ≥ 0x100 counts if it is set in course 0, 2 or 4. A Lorule flag counts if it is set in course 1, 3 or 5. This is the inspector's rule, and Sean's save agrees with it: with the rule, 98 Maiamai flags are set, the same as the counter at `0x190`.

## 3. Maiamai

### 3.1 Flag rule

Maiamai number `i` (1..50 per world) has the course flag `0x100 + i` (257..306) in course 0 (Hyrule) or 1 (Lorule), shared as above.

### 3.2 Placement data (ROM)

- The Maiamai are placed in `World/Byaml/<Course><N>_stage.byaml` → `Objs` as **stage-object ID 308** (`TYP` 4).
- Each placement has `ARG[0]` = Maiamai number `i`, `ARG[1]` = hiding place, `ARG[2]` = item (0 = the Maiamai itself; the randomizers patch this), and `FLG = [4, 0, 950, 0]`.
- There are exactly 100 such objects: 50 in Field/Cave/Indoor Light stages and 50 in Dark stages.
- The stage-object `ID` is **not** the actor profile number. ObjKinSta is profile 0x7F (`func_005A31C8` registers it, `func_0060B544` creates it, `func_00514DC0` constructs it), and its create parameter `+0x2a` is the hiding place (`this+0x548`).
- To get world coordinates, add the stage's `SET` position from `World/Byaml/FieldLight_course.byaml` to the object's local position (`SRT[6..8]`). Example: FieldLight4 sits at (-64, 0, -128), so its local (104, 0, 43.5) becomes world (40, 0, -84.5). That is exactly where the port's `actors` route step listed the live `ObjKinSta`.
- Every course file also has a `KST` table of 50 `[i, n]` pairs. `n` (0..8) was not decoded.

Hiding places (`ARG[1]`). The names come from the randomizer location list, matched by stage and `UNQ`:

| ARG[1] | Where | Count |
|---|---|---|
| 0 | stuck on a wall or ledge, in view | 33 |
| 1 | bonk: dash into a tree or pillar | 7 |
| 2 | in a tree (dash) | 11 |
| 3 | **under a small liftable object** (rock, skull) | 11 |
| 4 | in water | 14 |
| 5 | buried in sand (Sand Rod) | 3 |
| 6 | in grass or a bush | 6 |
| 7 | under floor tiles | 3 |
| 8 | under a big rock (Power Glove, bombs) | 12 |

### 3.3 Sean's save, 2026-12-12

98 of 100 found, 0 on hand. The two missing ones:

| Maiamai | Flag | Stage / UNQ | World position | Hiding place |
|---|---|---|---|---|
| Rosso's Ore Mine | course 0, 263 (`i` = 7) | FieldLight4 / 64 | (40, 0, -84.5): the ring of small rocks by the rope bridge, not the rock outside the mine door in slot 6 | 3 |
| Lost Woods Path Rock | course 0, 267 (`i` = 11) | FieldLight8 / 29 | (-104.5, 3, -41) | 3 |

Slot 6 left Link at (82.5, 5, -101.3), next to a different rock, about 45 units from the Rosso's Ore Mine Maiamai.

## 4. Game functions

Addresses are USA. "Read" means the code was read; "inferred" means the conclusion is unconfirmed. The source is the research pass behind the SPEC.

### Save file and live object

- **The live object is not a copy of the file image.** The player-data object is `*data_0070FB60`, and its save part is `PD->m10`. On commit, `func_004C3BB8` writes the file field by field (read), and `func_0025538C` lays out the fields. Examples:

  | File | Live (`PD->m10`) |
  |---|---|
  | `0xC0..0xC2` hearts / heart pieces | `+0x598..0x59A` |
  | `0xC8 + i` item levels | `+0x434 + 4i` (u32) |
  | `0x18E` rupees | `+0x4FC` |
  | `0x190` / `0x191` Maiamai | `+0x508` / `+0x509` |

- **Loading checks ranges** (`func_002554A0`). Out-of-range values are set to 0 without a warning: item levels over 5, counters over 99, Maiamai over 100.
- **Block 1 CRC:** `func_004A143C(buf, 0xDFC)`, stored at `0xDFC`.

### Flags

- **Event flags** (live bit array at `+0x48`, 1024 bits, saved to file `0x40`):
  - `func_00584B94(obj, id)` tests a flag, `func_004CDF40(obj, id, on)` sets or clears one, and `func_00584A80(obj, bit)` tests a raw bit.
  - **The ids the game uses are not the saved bit numbers.** `bit = func_00120B44(id) = ro_0069BC52[id]`, a permutation of 0..1016. Ids 741..1016 map to themselves; ids 7..740 are shuffled. Every flag in these notes (866, 950, 920..992, 801..857) is 741 or higher, so it can be read as a raw bit. Flags from ROM data below 741 must go through the table.
- **Course flags.** Each course has a 64-byte entry at file `0x560 + c*0x40`.
  - Bytes `0x00..0x1F` hold course-local flags 0..255. Bytes `0x20..0x2F` hold shared flags 0x100..0x17F.
  - Courses 0..5 and 0x16..0x1A all use the shared block of entry 0 (Hyrule) or entry 1 (Lorule). `func_001BC07C` copies flags from the live course object to the table and `func_001BBF3C` copies them back (read).
  - In Sean's save, the shared bytes of entries 2..5 are all zero, so the "OR courses 0/2/4" rule in section 2 does no harm but does nothing either. Dungeons keep their own shared block.
- **Catching a Maiamai** runs two separate code paths:
  - `func_005136F4` (an ObjKinSta state) calls `func_001BACF8`, which sets flag `0x100 + i`.
  - Get-item `0x32` → `func_00344834` → `func_00255A4C` adds 1 to both found and on hand.
  
  The per-region remaining counts (the 9 `KST` groups) are rebuilt from the flags on load (`func_001BB788`). An editor must keep the flags and the counters in step.

### Other functions

- **`func_00556A2C` / `func_00556A9C`:** Maiamai found / on hand.
- **`func_00426EFC`:** picks the get-item message. Case 0x1A (Maiamai): if found is 100 (`'d'`) and none are on hand, the message is `kinstacomplete`; otherwise `kinstaFlagOn_00` / `_01`.
- **`func_0055696C(PD, i)`:** returns the item level in slot `i` (file `0xC8 + i`), not a flag bit. Slot 0x1A picks charm or courage.

## 4a. Other collectibles in the ROM

Every placed collectible carries its own flag as a (scope, number) pair. Scope 3 is a course flag of the stage's course; scope 4 is an event flag. Counts below come from the ROM and were checked against the inspector's totals, used only as an oracle:

| Category | Stage-object ID | Flag field | ROM count | Matches oracle |
|---|---|---|---|---|
| Maiamai | 308 | course (world) `0x100 + ARG[0]` | 100 | 100 |
| Small chest | 35 | `ARG[5]` scope, `ARG[7]` flag | 143 objects / 142 flags | 138 |
| Big chest | 34 | same | 20 | 16 (the inspector lists 4 fewer) |
| Small key that appears | 36 | same | 15 | 15 |
| Heart piece (placed) | 99 | scope 4, `ARG[7]` = event 978..992 | 21 objects / 20 flags | 20 of 28 |
| Heart container | 50 | `ARG[5]` / `ARG[7]` | 10 | 10 |
| Weather vane | 165 (Hyrule), 464 (Lorule) | scope 4, `ARG[6]` = event 920..944 | 22 | 22 |
| Fissure | 8 when `ARG[4] == 4` | `ARG[6]` = event 801..857 | 55 | 54 (one extra, probably a story fissure) |

Notes on the table:
- Silver and gold rupees are chest contents (`ARG[0]` 46 / 45), not separate objects.
- The 8 heart pieces not placed in the world, and the minigame, story and NPC prizes, are given by scripts. They have no placed object, so a tracker needs a hand-written list for them.
- Each course file's `ICN` table holds map icons using the same (scope, flag) pattern: type 22 fissure, 21 weather vane, 0 chest in dungeons.
- **Names:** the message archives `EU_English/*.szs` are SARCs with hashed names. They include `loc_name_*` area names and `item_name_*` item names, but no names for individual checks.

## 5. Repro

Each run used Sean's slot 6 on a copy, on the v0.6.0 `e661675b` Windows build copied to scratch, with an isolated `ALBW_DATA_DIR`:

- `ALBW_ROUTE='at 120;load 5;…'`. Route `load` and `save` count from 0, so `load 5` loads `slot6.state`.
- Rosso's Ore Mine: `warp 40 0 -82` faces the small rock ring. Lift the rock to the north, throw it, and press A at the Maiamai. The game shows "You caught a lost Maiamai."
- Lost Woods: `scene FieldLight 8 0`, then `warp -104.5 3 -39`. Lift the rock to the north. The same message appears.
- Cross-scene `warp` alone snaps Link back to the old scene; use `scene` first.
- The Linux build at the same commit refuses this Windows state (`albw_os_ss_park_all was running and changed in this build`). Use the Windows build that wrote the state.

## 6. External references (read only)

- <https://albw.vitalya.me/> (`src/save.js`, `src/checks.js`): the block and CRC layout, the course flag rule and the shared-flag rule. Its check list says it is "derived from randomsalience/albw-archipelago and rickfay/z17-randomizer (GPL-2.0)". **Do not copy that list into this MIT repository.** Derive the checks from the ROM instead (section 3.2 shows this works for the Maiamai).
- <https://github.com/Brionjv/TLOZ-A-Link-Between-Worlds-Save-Editor> (`Form1.vb`): the item offsets in `tools/item_save.py`; `0x190` lost Maiamai; `0x4E0` "dungeon Maiamai" *(external, unchecked)*.
- <https://github.com/rickfay/z17-randomizer> (GPL-2.0): `@Maiamai(scene[unq])` location names; `Patch::Maiamai` rewrites `ARG[2]`.
