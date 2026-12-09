## Summary

<!-- What changes and why. Link the issue / BOOT_LOG entry / spec section. -->

## Risk

<!-- Tick what this PR touches; say "none" otherwise. -->
- [ ] Decomp snapshot (`decomp/jobs.json`, `decomp/src/`): promotions, fallbacks, re-gating
- [ ] Gate tooling (`tools/build_decomp.py`, `tools/matched_abi.py`, `tools/pmf_call_fix.py`, livein data)
- [ ] Save-state paths (`native/runtime/ss_convert.c`, parked-frame functions, `never_blocks[]`): see AGENTS.md §2
- [ ] Windows loader / imports, GL exports, AppImage packaging: see AGENTS.md §3 and §5
- [ ] Replays (`tools/replays/`): re-recorded scenarios say why in their header

## Tests

GitHub Actions (`Host CI`) runs only ROM-free checks: `tools/run_host_tests.sh` and the MinGW
compile of `windows/loader.c`. Everything that needs a ROM or a full link is run by you; say what
you ran, where (Linux, WSL, Windows, ARM), and on which commit.

- [ ] `bash tools/run_host_tests.sh`: `N passed, 0 failed`
- [ ] `git diff --cached --check` clean; no CR bytes in touched text files
- [ ] Snapshot or native change: `python3 tools/build_decomp.py --snapshot decomp` + `tools/link.sh` (and `bash windows/build_windows.sh` if Windows-relevant)
- [ ] Gameplay-affecting change: `ALBW_SANITIZE=1 tools/link.sh`, then `ALBW_REPLAY=<file>` runs on `build/albw-san` (the `tools/replays/` scenarios once they exist, `docs/specs/SPEC-matched-coverage-scaling.md` G2.1): which ones, all ended `replay: done`, no `diverged`, no sanitizer reports
- [ ] Not run (and why):

Isolate every local game run (AGENTS.md §7): point `HOME`, `XDG_*`, `ALBW_DATA_DIR`, `ALBW_STATE_DIR`,
`ALBW_SAVE_DIR`, `ALBW_LAYOUT_CFG`, `ALBW_PROGRAM_CACHE` and `ALBW_PROGRAM_BIN` at a temp directory,
leave `ALBW_TEXTURE_PACK` unset, and run one game instance at a time, so your own saves
(`~/.local/share/albw-port`) and config (`~/.config/albw-port`) stay untouched.

## Snapshot promotions only

- [ ] Targets a `release/v0.N` staging branch, not a patch release (cross-build save states may be refused)
- [ ] Counts: promoted / fallen back / overridden by `native/`; `ghidra_alt/` count not lower
- [ ] `matched_abi.py` flags and any allow-list additions, each with a reason
