# Decompiled game sources (snapshot)

These sources come from **[albw-decomp-ai](https://github.com/7akeem0/albw-decomp-ai)** by
[7akeem0](https://github.com/7akeem0) and contributors (matched C/C++ functions, the EU <-> USA
function address map, shared headers), plus Ghidra decompiler output for functions not matched
yet. They are stored here as this port converts and compiles them, so the repository builds on its
own (`tools/export_snapshot.py` writes this folder, `tools/build_decomp.py --snapshot decomp`
compiles it).

Upstream is MIT licensed (`Copyright (c) 2026 albw-decomp-ai contributors`, commit `74ea4a6a`), with
an Acknowledgements section (`cb02f2b5`) and credits for the matches contributed by the Zamanax and
mmaupas forks (`2fd61a92`). The matched sources here are pinned to upstream `10a229df`
(2026-11-29); the port's own MIT license does not cover these files.

The refresh from `9b615ded` to `10a229df` only took upstream changes that pass the port's gates:
a single-file `honest` match replaces the previous source of its function (or the function's Ghidra
version) when it compiles for 32-bit x86 with no unresolvable or unlinkable name, binds its
function, passes `tools/matched_abi.py` (argument and ABI checks against the Ghidra callers),
`tools/pmf_call_fix.py` and `tools/tests/stack_arg_hazard.py`, adds no tripwire stub and keeps no
game global in private native storage. A candidate that fails keeps the function's previous source.
The 14 switch-case fragments upstream removed from its function table (`shared/not_starts.txt`) are
no longer built (`V4_NOT_FUNCTIONS` in `tools/build_decomp.py`). Of the 12 matches upstream
withdrew, `003AB344` and `00459F54` are dropped (native overrides in `native/compilefix/`); the
other 10 keep their previous matched source until a Ghidra version of them can be converted.
`eu_usa_map.json` is kept as it was: upstream no longer publishes the map.

`ghidra_alt/<ADDR>.c` (`tools/export_snapshot.py --ghidra-alt`, GitHub #64): Ghidra versions,
already converted for x86-64 (`tools/ptr32.py`), of matched functions that are layout-critical on
64-bit (pointer-sized words in game memory). `tools/build_decomp.py --snapshot decomp --arch x86_64`
compiles them instead of the matched source; the 32-bit build never reads them. Only functions
whose previous Ghidra version this snapshot had are bundled.

No game binaries or data are included: the game's data is read from your own ROM at build time.
