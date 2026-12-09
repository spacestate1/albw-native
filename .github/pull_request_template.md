## Summary

<!-- What changes and why. Link the issue / BOOT_LOG entry / spec section. -->

## Risk

<!-- Tick what this PR touches; write "none" otherwise. AGENTS.md has the procedure for each. -->
- [ ] Decomp snapshot (`decomp/jobs.json`, `decomp/src/`) or gate tooling (`tools/build_decomp.py`, `tools/matched_abi.py`, livein data)
- [ ] Game-to-host data paths: `GameFS`, save paths, host config (AGENTS.md §1)
- [ ] Save-state paths: `ss_convert.c`, parked-frame functions, `never_blocks[]` (AGENTS.md §2)
- [ ] Linux GL exports / AppImage, Windows loader / imports (AGENTS.md §3, §5)
- [ ] Rumble or controller paths (AGENTS.md §4: no smoke reaches them without a controller)
- [ ] Replays or routes (`tools/replays/`): each re-recorded scenario says why in its header

## Tests

Host CI (GitHub Actions) runs only ROM-free checks: `bash tools/run_host_tests.sh` and the MinGW
compile of `windows/loader.c` (plus `matched_abi.py --snapshot` once spec Wave 0 lands). Anything
needing a ROM or a full link is yours to run.

Tested commit: `<sha>` on `<Linux / WSL / Windows / ARM>`

- [ ] `bash tools/run_host_tests.sh`: `N passed, 0 failed`
- [ ] `git diff --check <base>...HEAD` clean; no CR bytes in touched text files
- [ ] Snapshot or native change: `python3 tools/build_decomp.py --snapshot decomp` + `tools/link.sh` (+ `bash windows/build_windows.sh` when Windows-relevant)
- [ ] Gameplay-affecting change: `ALBW_SANITIZE=1 tools/link.sh`, then the `tools/replays/` scenarios on `build/albw-san` (spec G2.1; S6 on `build/albw`). List scenarios. Until `ALBW_REPLAY_EXIT` exists a failed replay still exits `0`: read stderr for `replay: diverged|stopped|cannot read`, `route: FAILED`, a sanitizer report or a crash
- [ ] Not run, and why:

Isolate every local game run (AGENTS.md §7): temp directories for `HOME`, `XDG_*`, `ALBW_DATA_DIR`,
`ALBW_STATE_DIR`, `ALBW_SAVE_DIR`, `ALBW_LAYOUT_CFG`, `ALBW_PROGRAM_CACHE` and `ALBW_PROGRAM_BIN`;
an explicit `ALBW_ROM`; `ALBW_ROMFS_DIR`, `ALBW_INPUT_CFG` and `ALBW_TEXTURE_PACK` unset; one game
instance at a time (on Windows, check `Get-Process -Name 'ALBW*'` is empty first). Your own saves
and config stay untouched.

## Snapshot promotions only

See `docs/specs/SPEC-matched-coverage-scaling.md` Section 5 for the full gate list.

- [ ] Targets a `release/v0.N` staging branch, not a patch release (cross-build save states may be refused)
- [ ] Counts: promoted / demoted / overridden by `native/`; effective-link coverage (distinct addresses) before and after
- [ ] `matched_abi.py` and link-binding gates (Wave 0+): flags and allow-list additions, each with a reason
- [ ] 64-bit snapshot build compiles; every `ghidra_alt` address still covered
