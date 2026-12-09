## Summary

<!-- What changes and why. Link the issue / BOOT_LOG entry / spec section. -->

## Risk

<!-- Tick what this PR touches; write "none" otherwise. AGENTS.md has the procedure for each. -->
- [ ] Decomp snapshot (`decomp/jobs.json`, `decomp/src/`) or gate tooling (`tools/build_decomp.py`, `tools/matched_abi.py`, livein data)
- [ ] Save-state paths: `ss_convert.c`, parked-frame functions, `never_blocks[]` (AGENTS.md §2)
- [ ] Linux GL exports / AppImage, Windows loader / imports (AGENTS.md §3, §5)
- [ ] Replays (`tools/replays/`): each re-recorded scenario says why in its header

## Tests

Host CI (GitHub Actions) runs only ROM-free checks: `bash tools/run_host_tests.sh` and the MinGW
compile of `windows/loader.c`. Anything needing a ROM or a full link is yours to run.

Tested commit: `<sha>` on `<Linux / WSL / Windows / ARM>`

- [ ] `bash tools/run_host_tests.sh`: `N passed, 0 failed`
- [ ] `git diff --check <base>...HEAD` clean; no CR bytes in touched text files
- [ ] Snapshot or native change: `python3 tools/build_decomp.py --snapshot decomp` + `tools/link.sh` (+ `bash windows/build_windows.sh` when Windows-relevant)
- [ ] Gameplay-affecting change: `ALBW_SANITIZE=1 tools/link.sh`, then `ALBW_REPLAY=<file>` on `build/albw-san` (the `tools/replays/` scenarios once they exist, spec G2.1). List scenarios; each must end `replay: done` with no `diverged`, sanitizer report or crash
- [ ] Not run, and why:

Isolate every local game run (AGENTS.md §7): temp directories for `HOME`, `XDG_*`, `ALBW_DATA_DIR`,
`ALBW_STATE_DIR`, `ALBW_SAVE_DIR`, `ALBW_LAYOUT_CFG`, `ALBW_PROGRAM_CACHE` and `ALBW_PROGRAM_BIN`;
an explicit `ALBW_ROM`; `ALBW_TEXTURE_PACK` unset; one game instance at a time (on Windows, check
`Get-Process -Name 'ALBW*'` is empty first). Your own saves and config stay untouched.

## Snapshot promotions only

See `docs/specs/SPEC-matched-coverage-scaling.md` Section 5 for the full gate list.

- [ ] Targets a `release/v0.N` staging branch, not a patch release (cross-build save states may be refused)
- [ ] Counts: promoted / demoted / overridden by `native/`; effective-link coverage before and after
- [ ] `matched_abi.py` and link-binding gates: flags and allow-list additions, each with a reason
- [ ] 64-bit snapshot build compiles; every `ghidra_alt` address still covered
