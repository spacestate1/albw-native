# SPEC: Frame Rate 120 Beyond a Fixed 120 Hz Panel: VRR 2:1, the Fixed-Cadence Slips, and What Not to Build

| | |
|---|---|
| Status | DRAFT rev 2 (2026-12-16): written against `origin/master` @ `31a52708` (#166 merged). Rev 2: completeness critique (same model family as the draft; a cross-family review is still owed) - citations re-checked, the cadence detector and D's input fixed, replay cost and (f)'s latency corrected, deviations from frame-interpolation 7.1 listed (2.1), Phase 0 and the tests made concrete. Decisions D1-D10 open (section 11) |
| Base | `origin/master` @ `31a52708` |
| Related | [SPEC-frame-interpolation.md](SPEC-frame-interpolation.md) sections 7.1, 7.2, 8.4 (the 2:1 schedule, its loss rules, fork F1) and D8 (locked 144 Hz cut); PR #157 (frame_rate 120), #159 (vsync auto one refresh on Windows), #164 (2F.2), #166 (continuous late-present allowance + telemetry) |
| Decision owner | Sean |

All paths are relative to the repository root; links are written relative to this file. Line numbers
were checked against `31a52708` and drift: prefer the named symbol when they disagree. *(verified)* facts
were re-read in this checkout. *(reported)* facts come from the owner's playtest logs (r6, 2f2-r1,
pacefix-r1), which are not in the repository; their analysis is summarised in
[SPEC-frame-interpolation.md](SPEC-frame-interpolation.md) 8.4. Platform facts carry a confidence:
**H** (primary source or our own source code), **M** (community source or a single measured report),
**L** (inference or conflicting reports).

**Guiding rule.** The project's niche is low-end performance. Anything here is opt-in, costs nothing
when off (frame-interpolation D9), and is built only where a measurement says it will work.

## 1. Problem

Frame rate 120 (PR #157, #164, #166) presents two pictures per 60 Hz guest tick, locked 2:1: an
in-between picture at alpha 0.5, then the canonical one. It has two problems.

1. **It only runs on a display at about 120 Hz.** `pace_sub_eligible` refuses any rate with
   `pace_vsync_multiple(hz) != 2` ([pacing.h](../../native/platform/pacing.h) line 485, `PACE_SUB_HZ`)
   *(verified)*. The owner's panel is 144 Hz with G-Sync, which is now the common gaming panel (144, 165,
   170, 240 Hz, nearly all VRR). The owner's 120 tests were run with the panel set to 120 Hz. At 144
   (143.96 Hz as SDL reports it), frame_rate 120 stays inactive and vsync auto runs swap interval 0 plus
   the 60 Hz pacer (`pace_vsync_auto` returns 0 for a rate that is not a multiple of 60, pacing.h lines
   209-212; the comment above `plat_apply_vsync`, [platform.c](../../native/platform/platform.c) line
   1396) *(verified)*.
2. **On a fixed 120 Hz cadence it slips (fork F1).** The display's refresh slot sits at a phase φ after
   the guest vblank that drifts slowly with the two crystals. When φ falls inside the range of the tick's
   submit time, a tick submitted after φ shows its in-between picture a refresh later. The tick comes back
   φ past its deadline, which drops the next in-between picture, and six such ticks within 120 lose the
   schedule for 1-5 s *(reported)*:
   - pacefix-r1 (1083 s, #166): 15 losses (1440 ticks at 60), **10 of them F1 slips** while φ was 4.2-6.9 ms
     and work 4-6 ms; 325 in-between pictures dropped; φ fell in a straight line at about -18 µs/s, with
     no re-phasing at area changes. Windows with φ under 4 ms or over 7 ms had no losses.
   - 2f2-r1 (292 s): 12 losses, 10 of them F1 slips, φ at -17 µs/s.
   - The owner's panel had G-Sync on in both runs, yet φ drifted as on a fixed cadence. Two readings fit: at
     120 fps on a 120 Hz panel G-Sync sits at its ceiling and behaves as V-Sync, or G-Sync never engaged for
     this GL window at all (4.2). Either way the cadence was fixed. The model reproduces it:
     `test_sub_sim_fixed_cadence_slips` ([pacing_test.c](../../native/platform/test/pacing_test.c) line
     2258) loses at φ 5 and 6.5 ms and not at 3.5 or 8 ms *(verified)*.

What the owner sees is one irregularity about every 2 s: switches to 60 and back, 25 ms holds, cut frames.
"60 feels most consistent" follows from that.

## 2. Goals and non-goals

Goals:

1. Frame rate 120 on a VRR panel whose maximum is above 120 Hz (144, 165, 240 ...), when VRR actually
   engages, with evenly spaced pictures.
2. No F1 slips there (no fixed slot), and a designed fix for F1 on a fixed 120 Hz cadence (non-VRR 120 Hz
   panels, and VRR panels whose maximum is 120 Hz, where 120 fps sits at the ceiling).
3. Never worse than today when VRR is not engaged: detect it where the swap timing can show it, and
   otherwise say so in the log rather than guess.
4. The guest 60 Hz clock, record / replay determinism, audio and save states unchanged (frame-interpolation
   7.1 two-clock contract).
5. Zero cost when off, and no change at all to frame_rate 60.

Non-goals:

- **Fixed 144 Hz** (uneven 2 / 3 presents a tick with an alpha sequence) and **general N:M**: costed in
  section 5 and not built.
- **Automatic VRR detection** through vendor APIs (NVAPI, ADLX): section 4.4; not now.
- **Exclusive fullscreen.** We keep SDL3's borderless desktop fullscreen.
- **A presenter thread.** Frame-interpolation section 9 keeps it out; nothing here needs one.
- **Interpolating the projection or camera TexMtx** (the vertical-judder hypotheses of the playtest 3
  analysis): separate work, independent of the display rate.
- **Android and the Qt frontend** (frame-interpolation D9).

### 2.1 Where this departs from SPEC-frame-interpolation.md

This SPEC designs the "later, best effort" Free mode that frame-interpolation 7.1 and D8 left open. It keeps
the two-clock contract (7.1), the drop-remaining-sub-frames rule (7.1), the budget accounting (7.2) and the
zero-cost opt-in (D9) unchanged, and departs from that SPEC's design record in these places, each argued
where it is made:

| Frame-interpolation says | This SPEC says | Where |
|---|---|---|
| 7.1 Free mode: `swap_interval = 0` | interval 1 (D4) | 5.1 |
| 7.1 Free mode: user caps `120`, `144`, `Unlocked` | 120 only (one replay a tick); 144 and unlocked are (b) / (e), not built | 5.2, 5.5 |
| 7.1 Free mode: wake early by `replay_est + composite_est` before the slot | the tick's work already precedes the present; the pacer instead *delays* the in-between swap to `vblank + D` | 5.1 |
| 7.1 / D8: locked 144 Hz is cut because "no platform provides presentation feedback" | cut because of cost (11 replays per 5 ticks); feedback is not needed (RT64, Ship of Harkinian) and exists on some platforms | 4.6, 4.7, D9 |
| 8.4 F1 candidates (i) / (ii) / (iii), "the owner's call" | (i), made concrete as (f), recommended, independent of (a) | 5.6, D8 |

If D8 and D9 here are taken, frame-interpolation 7.1's Free-mode paragraph and its D8 should point here.

## 3. How frame rate 120 presents today *(verified)*

- **Schedule.** `plat_sub_show` (platform.c line 3621) makes one yes / no decision a tick through
  `pace_sub_show` (pacing.h line 662). `plat_sub_present` (platform.c line 3640) swaps the in-between
  picture, draws the second composite (`g_comp_repeat = 1`) and returns; the canonical swap follows at
  platform.c line 3956. **There is no sleep between the two swaps**: the 8.33 ms spacing comes from swap
  interval 1 on a 120 Hz panel.
- **Guest clock.** `pace_soft(g_dbg_speed, 1)` (platform.c line 3803), the software grid with late-now. No
  present moves it.
- **Alpha.** `PACE_SUB_ALPHA` is 0.5 (pacing.h line 452). `plat_sub_alpha` (platform.c line 3555) calls
  `interp_subframe_alpha` once a tick for the next tick; the replay runs in `present_now` (sdk/gfx.c) before
  `plat_end_frame` and publishes one texture (`interp_present_take`,
  [interp.c](../../native/render/interp.c) line 3415). `interp_subframe_alpha` (interp.c line 3399) accepts
  any alpha in the open interval (0, 1) (alpha 1 is the canonical picture itself); the plumbing is one
  replay a tick.
- **Swap interval.** The schedule asks for plain interval 1, never adaptive (`pace_vsync_ask`, pacing.h
  line 521; the reason in the comment above it, lines 517-520: an adaptive swap that misses its refresh
  tears and returns at once, so a late tick is never seen). A non-negative interval other than 1 reported
  back by the driver is refused (`PACE_SUB_INTERVAL`, line 486).
- **Judging.** A sub-frame tick back more than `PACE_SUB_LATE_DROP_NS` (4 ms) past its deadline drops the
  next in-between picture; 6 ticks late *from the presents* within 120 lose the schedule; backoff 60, 120,
  240, 300 ticks; grace 60 (180 at most) after a hitch or snap (pacing.h lines 435-451). "Late from the
  presents" is `pace_sub_late_present` (line 807): the canonical swap's return past the later of the next
  guest vblank and the submit plus one refresh. The refresh is the panel's (platform.c lines 3752, 3779).
- **Telemetry.** `ALBW_PACE_TRACE=1` prints the pace-sub line every 600 ticks with, since #166, the slot
  phase φ (`pace_sub_slot_phase`, pacing.h line 819), the canonical swap wait p50 (the present-path class)
  and submit-to-return figures.

## 4. Platform facts

### 4.1 What the Windows build presents through *(verified, H)*

- **The GL driver is the system's.** `choose_gl` ([windows/loader.c](../../windows/loader.c) line 2186)
  keeps the system `opengl32.dll` unless it offers only "GDI Generic" or OpenGL below 2.0, or
  `ALBW_SOFTWARE_GL=1` / `--software-gl` is given (`--system-gl` forces the system driver). The bundled
  `mesa/` (`opengl32.dll`, `libgallium_wgl.dll`) is a fallback through `SDL_OPENGL_LIBRARY`; it keeps
  Mesa's Direct3D 12 driver when a hardware adapter exists and uses softpipe otherwise. `albw.log` says
  which: `albw: OpenGL: system driver - <renderer>`. On the owner's machine that is NVIDIA's driver
  (GL 4.6, a 3.3 context) *(reported)*.
- **The window layer is SDL3**, `SDL3.dll` next to the executable. Fullscreen is
  `SDL_SetWindowFullscreen(win, ...)` at start-up (platform.c lines 1221, 1225) and from Esc > Display,
  F11 or Alt+Enter (`plat_fullscreen_set`, line 2113), with no `SDL_SetWindowFullscreenMode` call anywhere
  in `native/`. SDL3: "By default a window in fullscreen state uses borderless fullscreen desktop mode"
  (<https://wiki.libsdl.org/SDL3/SDL_SetWindowFullscreen>; a NULL mode is the same,
  <https://wiki.libsdl.org/SDL3/SDL_SetWindowFullscreenMode>, H). So the game is always a window to
  Windows, fullscreen or not: VRR depends on the windowed / borderless path below.

So on an NVIDIA or AMD PC, VRR depends on that vendor's OpenGL driver presenting a borderless window
through a path VRR can use. On the Mesa fallback, which is the low-end case, it does not apply (4.3).

### 4.2 VRR on Windows

- Windows' own requirement for DXGI apps is a flip-model swap chain (`DXGI_SWAP_EFFECT_FLIP_*`) with
  `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING`, presented at sync interval 0 with `DXGI_PRESENT_ALLOW_TEARING`
  "in a windowed mode - including border-less fullscreen mode"
  (<https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/variable-refresh-rate-displays>, H). A
  flip-model window covering the screen can bypass the compositor (DirectFlip, then Independent Flip), and
  PresentMon shows which mode was used
  (<https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/for-best-performance--use-dxgi-flip-model>,
  H). Windows 11's "Optimizations for windowed games" moves windowed and borderless DX10 / DX11 games from
  blt to flip model, which unlocks VRR for them; it does not name OpenGL
  (<https://devblogs.microsoft.com/directx/updates-in-graphics-and-gaming/>, H for DX10 / 11; M that OpenGL
  is excluded, from its scope and third-party guides).
- **NVIDIA OpenGL.** Driver 353.06 added G-Sync in windowed mode ("Enable G-SYNC for windowed and full
  screen mode", <https://www.nvidia.com/en-us/geforce/news/g-sync-gets-even-better/>, H); the control
  panel's other choice, full screen only, is not in that article (M). Since driver 526.61 the control
  panel's "Vulkan/OpenGL present method" offers Auto, native, and "Prefer layered on DXGI swapchain",
  which presents GL and Vulkan through a DXGI swap chain (<https://www.pcgamingwiki.com/wiki/Nvidia_Profile_Inspector>,
  M; the version is PCGamingWiki's, not seen in NVIDIA's release notes). The default is Auto, and one
  report believes Auto falls back to a GDI-copy present (<https://github.com/doitsujin/dxvk/issues/5171>,
  L: a user's guess, about DXVK, not about VRR). One measured report (mpv, OpenGL, fullscreen) got no
  G-Sync on Auto ("monitor shows Normal") and G-Sync with the layered option, confirmed by PresentMon
  ("Hardware: Independent Flip", 237 of 237 presents) and the monitor's indicator
  (<https://github.com/the-database/mpv-AnimeJaNai/issues/224>, M). **So on Auto, G-Sync for our
  borderless GL window is not assured (L), and no log has shown that it ever engaged for this game.**
  The playtest 3 analysis's "VRR at 60 is smooth" is an assumption.
- **AMD OpenGL.** Since 23.7.1 AMD presents GL and Vulkan through DXGI only with Windows HDR on
  (<https://www.pcgamingwiki.com/wiki/Topic:Xxtxh91tem0bcfe1>, L); FreeSync reports for borderless windows
  conflict (L).

### 4.3 Mesa's Windows drivers (H, Mesa source, `src/gallium/winsys/d3d12/wgl/d3d12_wgl_framebuffer.cpp`, main branch)

- **d3d12 (GLOn12):** a `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL` swap chain created with `ALLOW_TEARING` (lines
  186, 195); an interval below 1 presents `Present(0, DXGI_PRESENT_ALLOW_TEARING)`, otherwise
  `Present(interval, 0)` (lines 368-371). That meets Windows' VRR requirement, so VRR is possible there
  (whether the bundled Mesa build matches main is not checked).
- **softpipe / llvmpipe:** GDI copy presents (M): no VRR.
- The loader uses Mesa only where the system GL is missing or broken (4.1): those PCs are rarely VRR
  setups. **VRR does nothing for the project's main audience.**

### 4.4 Linux (H for the kernel and NVIDIA README; M for desktops)

- DRM: `vrr_capable` (connector, read-only) and `VRR_ENABLED` (CRTC, the compositor's hint); the range is
  not exposed (<https://docs.kernel.org/gpu/drm-kms.html>, "Variable Refresh Properties").
- NVIDIA README 580.95.05: `__GL_VRR_ALLOWED=0` "disables VRR flipping for the application"; with
  `__GL_SYNC_TO_VBLANK` on "the frame rate is limited to the monitor's maximum refresh rate"
  (<https://download.nvidia.com/XFree86/Linux-x86_64/580.95.05/README/openglenvvariables.html>, H). Our
  NVIDIA path is usually X11 / XWayland with GLX; that VRR there needs a fullscreen, flipping window is
  general X11 knowledge, not in this README (M).
- X11 + AMD: Mesa's `adaptive_sync` driconf (on by default for radeonsi) plus the DDX's `VariableRefresh`
  option and a flipping fullscreen window. KDE: Adaptive sync Never / Automatic (fullscreen only) /
  Always. GNOME: VRR out of experimental in 50, off by default (M).

### 4.5 Swap interval under VRR

| Interval | Below the VRR maximum | At or above it |
|---|---|---|
| 1 | The panel refreshes when a picture arrives, but not sooner than 1 / max after the last one (M) | V-Sync: fixed cadence at the maximum, swaps may block (H, NVIDIA README) |
| 0 | The panel follows the presents | Tears (H) |
| -1 (adaptive) | As 1 when on time | Late swaps tear (H, `WGL_EXT_swap_control_tear`) |

Interval 1 costs nothing below the maximum, never tears, and keeps the minimum spacing 1 / max between two
presents. `pacing_test`'s display model already has exactly this panel (`SimDisp.floor`, pacing_test.c
line 1782: a refresh when a frame comes, not sooner than R after the last) *(verified)*.

### 4.6 Can the game tell whether VRR is engaged?

- **SDL3: no.** The request was closed as "not planned" in October 2024, the maintainer writing "it
  sounds like this isn't currently possible" (VRR can switch at any time, and Wayland's feedback is per
  surface and frame) (<https://github.com/libsdl-org/SDL/issues/8772>, H). `SDL_DisplayMode.refresh_rate`
  is the mode's rate, which on a VRR panel is its maximum.
- **DXGI** `DXGI_FEATURE_PRESENT_ALLOW_TEARING` says the display could tear, not that VRR is active, and a
  GL app has no swap chain to ask (H).
- **NVAPI** `NvAPI_Disp_GetVRRInfo` ("since Release: 525", "Windows 10 and higher") returns
  `bIsVRREnabled` ("Set if VRR Mode is currently active on given display"), `bIsVRRPossible`,
  `bIsVRRRequested`, `bIsVRRIndicatorEnabled` and `bIsDisplayInVRRMode`
  (<https://github.com/NVIDIA/nvapi/blob/main/nvapi.h>, H). The only real "is VRR active" signal on
  Windows, NVIDIA only; untested from the 32-bit MinGW loader (it needs `nvapi_QueryInterface` with SDK
  IDs) (L for us).
- **AMD ADLX** reports the FreeSync setting, not activity (H).
- **Wayland presentation-time v3** has a per-frame `variable_rate` flag (H for the protocol); SDL3 does not
  expose it, and our NVIDIA path is usually X11.
- **From our own swaps (heuristic).** On a present path whose swaps return when their own picture latches
  (pacefix-r1 and 2f2-r1: canonical wait p50 8.27 ms at 120 Hz *(reported)*), a fixed 144 Hz cadence
  quantizes swap waits to [0, 6.94] ms and puts every interval between swap returns on a multiple of
  6.94 ms, while VRR below its maximum gives waits near 0 (for presents at least 1 / max apart) and return
  intervals that follow the pacer. On a path whose swaps never wait (r6) both look the same. So: **"not
  engaged" can be shown on blocking paths only; elsewhere the answer is "not confirmed".** Note that the
  slot phase #166 logs (`pace_sub_slot_phase`: the return modulo the refresh, from the tick's *guest*
  vblank) is tight only when the refresh divides the tick: at a fixed 144 Hz (2.4 refreshes a tick) it
  steps through five values, so it cannot be the detector's input (7.3).
- **Correction to frame-interpolation 7.1 / D8.** "No platform provides presentation feedback" is too
  strong: Wayland presentation-time, GLX `OML_sync_control` and DXGI `GetFrameStatistics` do. None is
  reachable through SDL3's OpenGL path on Windows with a vendor GL driver, which is what matters here.
- **Weak evidence from the forced 144 Hz run (8.4 of the frame-interpolation SPEC):** swap-to-swap p50 /
  p95 / p99 of 8.73 / 16.87 / 18.29 ms are not multiples of 6.94 ms, which fits VRR (or swaps that never
  wait) better than a fixed 144 Hz cadence. But the canonical swap waited up to a 144 Hz refresh for the
  in-between one (p99 6.83 ms), which fits both a fixed cadence and VRR's minimum spacing of 1 / max (the
  current schedule swaps the two back to back). Swap returns are not scanout, so this is L either way.

### 4.7 Prior art (H: read from source by the rev 1 research at the commits named; not re-read in rev 2)

- **RT64 / Zelda64Recomp** (rt64 `d9817c68`, Zelda64Recomp `b65c482e`): the game runs on its own 60 Hz VI
  clock; RT64 presents on another thread at the display's refresh by default. An integer tick accumulator
  sets 2 or 3 display frames per game frame at 144 (12 per 5), with evenly spaced interpolation weights
  between the previous and current game frame. It sleeps to `lastPresent + 1/rate` and presents with
  V-Sync, skips in-between frames that would miss their window, and has no lost mode, no presentation
  feedback and no VRR detection. Its in-between frames are cheap: it re-runs vertex transforms on the GPU.
- **Ship of Harkinian / libultraship** (Shipwright `bc1cc040`, libultraship `759b1340`): the same
  accumulator; its DXGI backend estimates the vblank interval from `GetFrameStatistics`, its SDL / OpenGL
  backend uses interval 1 plus a timer.
- **RetroArch, Dolphin, Ryujinx, Azahar:** no interpolation; they rely on VRR or a cap
  (<https://docs.libretro.com/guides/optimal-vsync/>, M).

**What that changes.** Open-loop scheduling (V-Sync plus a timer, uneven frame counts, evenly spaced
alphas) works in shipped ports without presentation feedback. So D8's reason for cutting locked 144 Hz
("needs feedback no platform provides") is the wrong reason. The cost reason (5.2) stands.

## 5. Design options

T = 16.67 ms (one guest tick); R = the panel's refresh period.

### 5.1 (a) VRR 2:1: 120 pictures a second inside the VRR range

Run the existing 2:1 schedule on a VRR panel whose maximum is above 120 Hz, and place both presents with the
pacer instead of the panel's slots:

- **Targets.** The in-between picture at `t_A = vblank + D`, the canonical one at `t_B = t_A + T/2`. D is a
  latency offset covering the tick's work *up to the GPU finishing composite A*: the input is the time
  from the guest vblank to composite A's fence signalling (CPU work, the replay's and the composite's GPU
  time), not the CPU submit alone. D is an adaptive p95 of that plus a margin, bounded to [`D_min`, T/2 −
  margin] so that `t_B` stays inside the tick and the next tick starts on time (PaceLate, pacing.h lines
  299-365, is the model for the estimator). D = 0 (present as soon as the fence signals) is the simpler
  variant: the work jitter then shows as frame-time jitter, which VRR displays faithfully.
- **How much room D has: unmeasured.** At internal scale 8 on the RTX 3090 (pacefix-r1, *reported*) the
  tick's CPU work was 4-6 ms in play and the replay alone about 4.1 ms of GPU time (5.2). If those added,
  vblank-to-fence would be 8-10 ms, past D's cap of about 8 ms, and (a) would skip often at scale 8. They
  overlap at least in part (fixed 2:1 kept 99.2 % of in-between pictures at that scale, and its in-between
  picture must also be done before a slot), but by how much is not known. So Phase 1 starts by adding the
  vblank-to-fence time of composite A to the fixed 2:1 trace, which costs one fence a tick while
  `ALBW_PACE_TRACE` is on, and reads it at scales 1, 4 and 8 before writing the scheduler.
- **Why a sleep before the canonical swap is required.** Without it, on a 144 Hz VRR panel with interval 1,
  the canonical picture would flip 6.94 ms after the in-between one (the panel's minimum spacing), and the
  next in-between one 9.72 ms later: an alpha-0.5 picture shown at 0.42 of the tick, a 60 Hz unevenness.
- **GPU completion.** On a driver whose swaps never wait (r6), the flip happens when the GPU finishes, not
  at the swap call. Before sleeping to `t_A`, wait on a fence after composite A (`glFenceSync` /
  `glClientWaitSync`, already resolved in platform.c lines 590-599 for async readback), so the call time is
  the flip time. This removes CPU / GPU overlap for the in-between picture in this mode only.
- **Swap interval 1, not 0** (D4). Below the maximum it costs nothing; it never tears when a late canonical
  picture lands within 1 / max of the in-between one; and if VRR is not engaged it judders instead of
  tearing, and on blocking paths that judder is measurable (4.6). The playtest 3 analysis and
  frame-interpolation 7.1's Free mode proposed 0; interval 0 hides every late swap, the same reason
  adaptive was refused (pacing.h lines 517-520). Interval 1 also keeps the swap-interval contract of the
  lost state (`pace_sub_asks_interval1`, line 507: a loss never changes the interval).
- **Eligibility.** The opt-in (section 7), VSync Auto or On (as today, `pace_sub_eligible`), and a
  reported maximum of at least `PACE_VRR_MIN_HZ` (proposed 128 Hz, an engineering pick, not from research:
  two presents 8.33 ms apart then stay at least 0.5 ms above the panel's minimum spacing of 7.81 ms; in
  practice it means 144 Hz and up, D10). A VRR panel with a 120 Hz maximum stays on the fixed 2:1 path (it
  is at the ceiling).
- **Alpha.** 0.5, unchanged: one replay a tick, the same GPU cost as today.
- **Removes F1.** There is no fixed slot phase.

Cost: a pacer-placed sleep and a fence wait inside `plat_sub_present` (both inside
`albw_sched_block_begin`, platform.c line 3951, so other game threads run meanwhile, and no registry lock
held: 7.2's rule); a same-tick skip (6.2); a VRR-not-engaged detector; the opt-in; telemetry; sims.
Estimated size: pacing.h about 150-250 lines plus 400-600 lines of sims, platform.c about 100 lines,
layout / menu / README about 50. No interp change; GPU cost as today (one replay a tick).

**Latency:** the canonical picture appears at `vblank + D + T/2`, about 8.33 ms + (D − the tick's work)
after it would at frame_rate 60 on the same VRR panel; the in-between picture shows half the motion at `vblank + D`. That is the same structure as
fixed 2:1 (frame-interpolation 4.3: about 7.5 ms first, 16 ms full response).

Risks: VRR may not engage at all for a borderless GL window on NVIDIA's default present method (4.2),
which Phase 0 settles before any code; on swaps that never wait, the game cannot confirm VRR (4.6); the
work budget is the same as fixed 2:1 (a tick whose work exceeds about T/2 cannot keep the schedule).

### 5.2 (b) Fixed 144 Hz: 2 or 3 presents a tick with an alpha sequence

144 Hz is 2.4 refreshes a tick: 12 presents per 5 ticks, for example 3, 2, 3, 2, 2 (2, 3, 2, 3, 2 is a
rotation of it), alpha stepping by 5/12: 1, 0.417, 0.833, 0.25, 0.667, 0.083, 0.5, 0.917, 0.333, 0.75,
0.167, 0.583. 143.96 Hz against the 60.000 Hz guest grid slides the pattern by a whole slot every 25 s.

What it needs: a replay **per present** inside `plat_sub_present` (a new interp API: replay at a given
alpha, return a texture), a target reused after each swap or a third target, a concurrency review (the
replay would run inside `albw_sched_block` while game threads run, and takes the render lock; 7.2 forbids
registry locks across swaps), a present-count schedule, per-present alpha, and every loss rule re-tuned to
6.94 ms slots.

Cost: **11 replays per 5 ticks** (only one present in 12 is the exact canonical picture), up to 3 in one
tick. Measured replay GPU time (`GL_TIME_ELAPSED` around the replay, the `gpu` field of `interp-perf`) at
internal scale 8 on an RTX 3090, over the 107 windows of 512 replays in pacefix-r1 *(reported)*: window p50
median 4.1 ms, 3.5-4.8 ms for the middle 90 % of windows, 5.7 ms the worst window; window p99 median 4.8
ms, 8.2 ms the worst. (The playtest 3 analysis's "about 3.5 ms" is the low end.) A three-replay tick then
needs about 12-15 ms of GPU for the replays alone, plus the canonical render and two composites, against
the 16.67 ms tick on the fastest GPU we have tested. Replay cost at scale 1-2 is not measured. Every
fallback (a skip, a drop) shows a picture at the wrong time, because 4 of 5 ticks have no alpha-1 slot; at
2:1 the fallback is exact.

Verdict: **not worth doing.** It is the only option that helps a 144 Hz panel without VRR, but it costs
2.2 replays a tick, runs against the low-end niche, and that panel can usually be set to 120 Hz instead.
Size, for the record: a new interp API, a third target or reuse protocol, a concurrency review, a new
schedule and re-tuned loss rules - larger than (a) and (f) together.

### 5.3 (c) General N:M

- **n:1 at 180 / 240 Hz** is a clean generalization of 2:1 (n − 1 replays a tick, alphas k/n). At 240 it is
  3 replays in 4.17 ms slots, which does not fit at scale 8. 180 Hz panels are rare. A 240 Hz VRR panel can
  run (a) instead.
- **Non-integer rates** (144, 165) are (b).

Verdict: **not built.** (a) covers every VRR panel with a maximum of 128 Hz or more at one replay a tick.

### 5.4 (d) VRR at 60 only (what exists)

Frame rate 60 at 144 Hz: vsync auto runs interval 0 plus the 60 Hz pacer. With VRR engaged the panel
refreshes at 60 and each picture is held evenly; without it, interval 0 can tear. Cost: nothing.
Unverified: whether VRR engages (4.2). This SPEC leaves it unchanged; Phase 0 measures it.

### 5.5 (e) RT64-style open-loop schedule at the display's refresh

The way (b) would actually be built: a timer to `lastPresent + 1/rate`, interval 1, a tick accumulator for
2 / 3 presents, alphas from display time, skip what misses its window, no lost mode. It needs no
presentation feedback (4.7), so it differs from (b) as the frame-interpolation SPEC described it (which
wanted a phase estimate), but it has (b)'s replay cost exactly. RT64 can afford it because its in-between
frames are cheap; ours are a full resolved-draw replay. **Not worth doing** for the same reason as (b).

### 5.6 (f) The fixed-cadence slips on a 120 Hz panel (fork F1)

(a) removes F1 only where VRR runs below its maximum. On a fixed 120 Hz cadence (non-VRR 120 Hz panels;
120 Hz-maximum VRR panels and TVs) F1 stays. The physical steady state is already benign: on a blocking
path, once a tick slips, its canonical swap returns at `next vblank + φ`, the next tick starts there
(late-now), submits after its own φ slot, and presents one slot later too. Every tick then runs 2:1 one
refresh later (+8.33 ms latency), evenly. What turns this into drops and losses is the judging rule, which
reads the steady φ as lateness.

Candidate (i) from the frame-interpolation SPEC 8.4, made concrete: **tolerate a steady sub-refresh delay**
when all of these hold over the loss window:

- the path is blocking (canonical wait p50 within 1 ms of R, measured per window, as #166's telemetry
  does);
- the tick's lateness is within ±0.3 ms of the measured slot phase φ, and φ < R;
- the lateness does not grow from tick to tick (a slow display's grows by its deficit every tick: 16.67 ms
  a tick for a 60 Hz panel read as 120, 3.33 ms for 100 Hz);
- the guest steps exactly one vblank between presents.

Such a tick is judged against `deadline + φ`: no drop, no count. Anything else is judged as today.

**What it costs in latency (derived from the model; to be confirmed by a Phase 2 sim, 10.1).** The late
state is self-sustaining: a tick that starts at the slot (`vblank + φ`) always submits after it, so every
following tick is one refresh later too. Only a tick without an in-between picture (a drop, a snap, a menu,
a hitch) returns it to the early state. Today the drop does that whenever φ > 4 ms; when φ is below the
work range, today's rule already runs the late state without a word (`test_sub_sim_fixed_cadence_slips` at
φ 3.5 ms: no loss, every tick one refresh later). With (f) the late state, once entered, lasts until φ
drifts down through 0 and wraps (one cycle took about 450 s in pacefix-r1: wraps at about 165, 615 and 1060 s) or
something else drops a picture. So the +8.33 ms on the canonical picture can hold for most of a drift cycle,
not only while φ is inside the work range. The alternative is today's: the early state with a drop and
a 25 ms hold per slip, and a loss when they bunch. Frame-interpolation 8.4's candidate (ii) (present the
in-between picture at the slot after φ on purpose) lands in the same late state; (f) gets there without a
phase estimate.

Cost: small (pacing.h and the window statistics #166 already keeps; about 50-100 lines plus sims). Risk:
the naive version of this ("tolerate one refresh") kept a 60 Hz display at 40 ticks a second and failed 36 checks (pacefix
investigation, frame-interpolation 8.4); the growth and one-vblank guards are what prevent that, and the
slow-display sims are its red tests. Swaps that never wait give no φ, so (i) does nothing there (they
showed no F1 slips either).

Verdict: **worth doing, independent of (a)** (it can go first), because it helps every 120 Hz-maximum
panel, VRR or not, at no GPU cost, and F1 caused 10 of the 15 losses in the owner's last run. The trade is
latency for evenness (D8): the owner's playtest has to say whether a steady +8.33 ms feels better than
today's irregularity about every 2 s.

## 6. Judging and loss rules per option

### 6.1 Summary

| Rule (today, pacing.h) | Fixed 2:1 + (f) | (a) VRR 2:1 | (b) / (e) fixed 144 (not built) |
|---|---|---|---|
| Deadline | next guest vblank (or after the game's own wait, `pace_sub_frame`) | `t_A` and `t_B`, the pacer's own targets | per-slot targets |
| Drop: `PACE_SUB_LATE_DROP_NS` 4 ms, drops the *next* in-between picture | kept; a steady φ delay is not late (f) | replaced by a **same-tick skip** (6.2); `drop_next` unused | more than half a 6.94 ms slot: re-expressed in slots |
| `pace_sub_late_present` allowance (submit + 1 R) | kept | not used: the targets are known, no slot to wait for | submit + (presents before the last) × R |
| Refresh fed to it (platform.c lines 3752, 3779) | panel R | **must not be the panel's** (6.94 ms at 144): the schedule's slot T/2 for telemetry | panel R |
| Loss: 6 within 120, backoff 60-300, forgive 300, grace 60 / 180 / 120 | kept | kept, counting persistent skips (work past `t_A` with D at its cap), not swap waits | re-tuned to 2-3 slots a tick |
| Slot-phase telemetry (`pace_sub_slot_phase`, from the guest vblank) | input to (f) | not used: at a fixed 144 Hz it steps through five values a tick, so it cannot show VRR off; the detector reads return intervals instead (7.3) | would be the alpha source |
| Gap rule (`count == last + 1`), the game's vblank wait (`pace_sub_frame`) | kept | kept | kept |
| F1 slips | removed by (f) on blocking paths | gone (no fixed slot) | worse (three phases a tick) |

### 6.2 VRR 2:1 in detail

1. After composite A, wait on its fence (bounded by `t_A + S`), then let `t` = now.
   - `t ≤ t_A`: sleep to `t_A`, swap A.
   - `t_A < t ≤ t_A + S`: swap A at once. S = T/2 − 1/max − 0.3 ms (about 1.1 ms at 144 Hz) keeps the
     spacing to B above the panel's minimum.
   - `t > t_A + S`: **skip A** in this tick: no swap; composite B draws over it. Counted as a skip (work
     late), not a drop. This is possible because the decision is taken at present time; the fixed path can
     only drop the next tick's picture, since it learns of the slip from the swap's return.
2. After composite B, sleep to `t_B` and swap. Past `t_B`: swap at once; the tick is late by its own work.
3. D adapts upward on skips and downward slowly (hysteresis), within its bounds. A skip with D at its cap
   counts toward the loss window (6 within 120). A hitch or snap opens the usual grace.
4. A swap that waits more than a quarter of 1/max, called at least 1/max + 0.3 ms after the previous swap's
   return, is evidence of a fixed cadence (4.6), fed to the detector (7.3), not to the loss window. (A
   swap called sooner may wait for VRR's own minimum spacing, which says nothing about VRR.)
5. While lost (or VRR not engaged): one present a tick on the same software grid at interval 1, as today
   (`pace_sub_asks_interval1`); on a VRR panel that is VRR at 60.

## 7. Detection and opt-in UX

### 7.1 Settings

- **layout.cfg `vrr 0 | 1`** (default 0) and an Esc > Display row **"Variable refresh (G-Sync / FreeSync):
  Off / On"**, next to Frame rate. It changes only what frame_rate 120 does on a panel above 120 Hz; it is
  ignored at frame_rate 60 and on a 120 Hz panel. Rationale: VRR is a property of the user's display setup
  the game cannot read (4.6), so the user states it once; a new `frame_rate` value ("120 VRR") would mix
  the setting with the setup.
- **Env vars for one run:** `ALBW_VRR=0|1` (over layout.cfg, as `ALBW_FPS` is). Debug only:
  `ALBW_VRR_D_US=<n>` (a fixed D, 0 = present at submit) and `ALBW_VRR_FORCE=1` (skip the detector), for
  sims-to-playtest comparisons. Nothing else.
- **Frame rate row status:** today the row shows `120 Hz`, `120 Hz (60 for now)` while lost and
  `120 Hz (inactive)` ([menu.c](../../native/platform/menu.c) lines 1095-1098). New: `120 Hz (VRR)`
  (running VRR 2:1), `120 Hz (inactive: VRR off)` on a panel above 120 Hz without the opt-in, `120 Hz (VRR
  not detected)` after the fallback. VRR 2:1 also needs VSync Auto or On, as frame rate 120 does today.
- **README** (the 120 Hz section): the two ways to get 120: set the display to 120 Hz, or turn VRR on in the
  game and in the driver. On NVIDIA: G-Sync "windowed and full screen", and, if the G-Sync indicator stays
  off, "Vulkan/OpenGL present method: Prefer layered on DXGI swapchain" (if Phase 0 shows it is needed).

### 7.2 Log lines

- At apply: `platform: frame rate 120: 143.96 Hz display, VRR 2:1 (user setting; VRR not confirmed)`.
- On confirmation (blocking path, swap waits near 0 for 600 ticks): `... VRR 2:1: swaps never wait for a
  refresh (VRR engaged)`.
- On fallback: `... VRR 2:1 off: swap waits follow a fixed 143.96 Hz cadence (VRR not engaged): 60 Hz
  pacing`.

### 7.3 Fallback when the cadence shows VRR is not engaged

Over windows of 240 ticks in VRR 2:1, counting only swaps called at least 1/max + 0.3 ms after the previous
return (6.2 step 4): if the swap wait p50 is above a quarter of 1/max **and** the intervals between
consecutive swap returns sit on multiples of 1/max (each interval's distance to the nearest multiple: p90
under 0.5 ms, where the pacer's 8.33 ms on a 144 Hz VRR panel gives 1.39 ms), declare "not engaged". (Not
the slot phase from the guest vblank: at 144 Hz it steps through five values, 4.6.) The schedule goes inactive
with that reason until the display changes or the setting is toggled (no retry loop: the setup does not
change by itself). On a path whose swaps never wait the detector cannot fire; the log says "not confirmed"
once and VRR 2:1 keeps running on the user's word. A false "engaged" costs a 24 Hz judder (four pictures for
one refresh, the fifth for two), which the user sees and can turn off; a false "not engaged" costs only the
feature.

At a maximum that is a multiple of 120 (240 Hz), 8.33 ms is itself a multiple of 1/max, so the interval
test cannot separate the two; the wait test still can on blocking paths, and a fixed 240 Hz cadence shows
120 pictures a second evenly anyway (it is fixed 2:1 with a 4.17 ms slot, where F1 can return in a smaller
form).

NVAPI detection (4.6) is not built now (D7).

## 8. Effect on low-end machines

- **Cost when off:** none. The eligibility check gains one flag; no per-tick work is added at frame_rate 60
  or on fixed 2:1.
- **Who benefits:** (a) needs a VRR panel above 120 Hz and a GPU with headroom for one replay a tick (4-5
  ms at scale 8 on an RTX 3090). (f) helps any 120 Hz-maximum panel at no GPU cost. Low-end PCs usually
  have 60 Hz panels, often no VRR, and the Mesa fallback where VRR is unavailable or unlikely (4.3): **this
  SPEC does nothing for them, and does not cost them anything.**
- **What would hurt them:** (b) / (e) at 2.2 replays a tick. Not built.
- **A budget 144 Hz laptop without VRR** gets nothing from (a). If its panel offers 120 Hz, fixed 2:1 with
  (f) applies; otherwise frame_rate 120 stays inactive, as today. This is the honest gap (b) would fill, at
  a cost such machines cannot pay.

## 9. Phasing and recommendation

| Phase | Scope | Gate to start | Exit |
|---|---|---|---|
| **0: measure (no code, 10-20 minutes of the owner's time)** | the protocol in 9.1 | none | whether G-Sync engages, under which present method and window mode; the swap-wait class at 144 |
| **1: VRR 2:1 (a)** | first: vblank-to-fence of composite A in the fixed 2:1 trace, read at scales 1 / 4 / 8 (5.1); then pacing.h targets, D estimator, same-tick skip, detector; platform.c sleep and fence in `plat_sub_present`, slot refresh for VRR; layout / menu / README; sims (10) | Phase 0 shows VRR engaging under some setting | sims green; headless gates; a playtest at 144 with the trace (10.3) |
| **2: steady-delay tolerance (f)** | pacing.h judging; `test_sub_sim_fixed_cadence_slips` flips | none: it does not depend on Phase 0 or 1, and may go first (D8) | 0 F1 losses in the model at every φ; slow-display sims still lose; a 120 Hz playtest (10.3) |
| Not built | (b), (c), (e), NVAPI | a measured need: e.g. replay cost at scale 1-2 low enough and users with 144 Hz non-VRR panels asking | |

### 9.1 Phase 0 protocol

Setup: the panel at 144 Hz; NVIDIA Control Panel > Set up G-SYNC: "Enable G-SYNC for windowed and full screen
mode"; Display > "G-SYNC Compatible Indicator" (or "G-SYNC Indicator") on; the game fullscreen (layout.cfg
`fullscreen 1`); PresentMon (<https://github.com/GameTechDev/PresentMon>) capturing `ALBW.exe`.

Runs, about 60 s each in the same outdoor area, standing still for 10 s and then walking:

| Run | Present method (Manage 3D settings) | Game | What to note |
|---|---|---|---|
| 1 | Auto | frame_rate 60 | indicator on / off; PresentMon `PresentMode` |
| 2 | Auto | `$env:ALBW_FPS='120'; $env:ALBW_FPS_FORCE='1'; $env:ALBW_PACE_TRACE='1'; .\ALBW.exe` (PowerShell) | indicator; PresentMode; `albw.log` |
| 3 | Prefer layered on DXGI swapchain | as run 1 | as run 1 |
| 4 | Prefer layered on DXGI swapchain | as run 2 | as run 2 |
| 5 (only if 3 / 4 engage and 1 / 2 do not) | the one that engaged | as run 2, windowed | whether borderless is required |

Reading it: VRR engages if the indicator shows it and PresentMon reports a flip mode ("Hardware: Independent
Flip" or "Hardware Composed: Independent Flip") with `MsBetweenDisplayChange` following the presents rather
than multiples of 6.94 ms. "Composed: Copy with GPU GDI" or "Composed: Flip" mean DWM composition, where VRR
is not expected. The trace adds the swap-wait class (the canonical wait p50 about 0 or about a refresh).
The forced run 2 / 4 shows the current schedule's uneven 6.94 / 9.72 ms spacing even with VRR engaged; that
is expected and is what Phase 1 fixes. The outcome decides D2 and whether Phase 1 starts.

**Recommendation.** Do Phase 0 first; it costs minutes and decides whether Phase 1 is worth any code.

- **(f) is the change with the surest payoff.** It addresses what the owner's runs actually lost (10 of
  15 schedules in pacefix-r1), on the setup that works today (the panel at 120 Hz), with no driver setting
  and no GPU cost. Its price is latency (5.6), which only a playtest can judge. It does not need Phase 0,
  so it can go first.
- **(a) only if Phase 0 shows G-Sync engaging.** It is the cheapest route to 120 on a panel left at 144 Hz
  and removes F1 there, at one replay a tick like today. Its honest value is convenience: the same
  owner can already get frame rate 120 by setting the panel to 120 Hz, so (a) saves a display-settings
  switch and keeps the panel's 144 Hz for the desktop and other games. If G-Sync engages only with the
  layered present method, D2 decides.
- **If G-Sync does not engage under any setting:** skip Phase 1; the owner keeps the panel at 120 Hz for
  frame rate 120, with (f).
- **Not worth doing:** fixed 144, N:M and the RT64-style schedule (cost, against the low-end niche). In
  the frame-interpolation SPEC, D8's reason should be rewritten from "needs feedback" to "costs 2.2
  replays a tick".

## 10. Test plan

### 10.1 `pacing_test` ([pacing_test.c](../../native/platform/test/pacing_test.c), run by `tools/run_host_tests.sh`, also the `_win` build)

Unit:

- `test_sub_eligible` (line 957): 144 and 165 stay refused without the opt-in; with it, eligible at
  hz ≥ `PACE_VRR_MIN_HZ`; 120 with the opt-in is the fixed path.
- `test_vsync_ask` (line 1661): VRR 2:1 asks plain interval 1.
- New: the targets (`t_A`, `t_B`), D's bounds and hysteresis, the skip decision at `t_A`, `t_A + S`, past
  it; the detector on synthetic series of swap calls and returns (fixed 144 own-latch: fires; near-zero
  waits: "not confirmed"; returns 8.33 ms apart with waits near 0: never fires; a wait after a call
  sooner than 1 / max + 0.3 ms: not counted).

Display model (`SimDisp` / `Sim120`, lines 1780-1940):

- Harness: `sim120_tick` gains a VRR mode with a pacer-placed sleep before each swap, a GPU-completion
  delay between the submit and the fence (a per-tick GPU time drawn like the work), D, and a VRR panel at
  144 Hz maximum (`floor` set to the panel's minimum rate, R = 6.94 ms).
- **Red first, `test_sub_sim_vrr21_f1`:** the F1 scenario (`test_sub_sim_fixed_cadence_slips`'s seed, work
  4-7.5 ms and grid phases 3.5 / 5 / 6.5 / 8 ms) on the 144 Hz VRR model with the opt-in on. Pass: eligible
  (`pace_sub_eligible` OK at 143.96 Hz), 0 losses, 0 skips, B − A latch spacing 8.33 ± 0.5 ms at p99,
  A-to-next-A latch 16.67 ± 0.5 ms at p99, guest clock never re-anchored. It is red on master twice over:
  `pace_sub_eligible` refuses 143.96 Hz (`PACE_SUB_HZ`), and with the force flag the back-to-back swaps
  latch B 6.94 ms after A.
- `test_sub_sim_vrr21_not_engaged`: a fixed 144 Hz own-latch panel with the opt-in on: the detector falls
  back within 2 windows (480 ticks), the status says "VRR not detected", the guest clock never re-anchored,
  60 ticks a second throughout.
- `test_sub_sim_vrr21_nonblocking`: swaps that never wait (`nb`) at fixed 144: no "not engaged" in 3600
  ticks; "not confirmed" reported once.
- `test_sub_sim_vrr21_heavy`: GPU completion past `t_A + S` on every third tick, then on every tick: skips
  (not drops), D rises to its cap, then a loss; never fewer than 59.9 ticks a second.
- `test_sub_sim_vrr21_late_b`: a canonical swap past `t_B` that lands within 1 / max of the next A: that A's
  wait is not counted by the detector (6.2 step 4).
- `test_sub_sim_vrr21_240`: a 240 Hz VRR panel: as the red-first test, S = 3.9 ms.
- 120 Hz-maximum VRR panel with the opt-in: the fixed path runs (at the ceiling), every existing sim's
  result unchanged.
- Phase 2: `test_sub_sim_fixed_cadence_slips` becomes red-then-green (0 losses at φ 5 and 6.5 ms, the 2:1
  one refresh later); a new check that the late state's +8.33 ms lasts as section 5.6 derives (count the
  ticks in it per φ); `test_sub_sim_slow_display_real`, `test_sub_sim_display_capacity`,
  `test_sub_sim_slips`, `test_sub_sim_heavy`, `test_sub_sim_vrr_lost`, `test_sub_sim_hitch_slow` keep their
  results; a new check that a 60 Hz display read as 120 never runs the guest below 59.9 ticks a second
  (the naive rule's failure: 40 ticks a second).

### 10.2 Route VERIFY (headless, Linux, software GL)

As in frame-interpolation 8.4: `ALBW_FPS=120 ALBW_FPS_FORCE=1 ALBW_VRR=1 ALBW_VRR_FORCE=1` under
`ALBW_SPEED=0`, `tools/overnight/route_press.txt` to frame 7000, with and without `ALBW_INTERP_VERIFY`; the
`ALBW_INTERP_HASH` file equals an off run's of its class; same-process (save 5600, load 6000) and
fresh-process save / load. Pacing must not change game state. (The headless gates run unlimited,
`ALBW_SPEED=0`, where the pacer does not wait in real time, so this gate proves that the VRR path leaves
game state alone, not its timing; the sims and the playtest cover timing.)

### 10.3 Playtest telemetry (`ALBW_PACE_TRACE=1`)

The pace-sub line adds, in VRR 2:1: the mode, D p50, the swap-call error against `t_A` / `t_B` (p50 / p99),
the B − A return spacing p50 / p99, A and B swap waits p50 / p99 (the detector's inputs), skips, the
detector's state. Alongside: the G-Sync indicator and a PresentMon capture of display-change intervals,
the only outside measurement of what the panel showed. In Phase 2: ticks excused as steady φ delay, and
the φ they were matched against.

Pass for Phase 1: at 144 Hz with VRR engaged (indicator on, PresentMon in a flip mode), 10 minutes of play
with no loss outside area loads, B − A spacing p99 within 1 ms of 8.33, PresentMon's
`MsBetweenDisplayChange` p50 8.33 ± 0.5 ms in play, skips under 1 % of ticks outside loads, and the owner's
verdict on smoothness against frame_rate 60 at 144 Hz. Fail on any of these keeps the feature off by
default and unadvertised in the README.

Pass for Phase 2: at 120 Hz, at least 15 minutes (about two φ drift cycles) with 0 F1 losses (a
loss while φ is inside the work band), the excused-tick count matching the time spent in the late state,
and the owner's verdict on the +8.33 ms stretches against the hitches of today.

## 11. Open decisions (Sean)

Each decision lists the choices and what follows from each. "Rec." marks the recommendation.

- **D1: run Phase 0 before any VRR code.**
  - (a) Yes (rec.): 10-20 minutes of the owner's time; if G-Sync never engages, Phase 1 (about 300-450
    lines plus sims) is never written.
  - (b) No, build (a) straight away: saves the minutes, risks building a mode that cannot engage on the
    owner's driver default.
- **D2: if G-Sync engages only with "Prefer layered on DXGI swapchain".**
  - (a) Ship VRR 2:1 and document the setting (rec.): the feature is opt-in; the README says plainly that
    NVIDIA users must change a global driver setting (which also changes how every other GL / Vulkan app
    presents) and that the setting reportedly resets with driver updates (one forum report,
    <https://steamcommunity.com/app/392160/discussions/0/3830918083255323164/>, L).
  - (b) Do not ship (a): no driver-setting support burden; 144 Hz owners set the panel to 120 Hz instead.
- **D3: opt-in UX.**
  - (a) A separate `vrr 0|1` setting and Esc row (rec.): one more row; `frame_rate` keeps meaning "pictures
    a second", and the VRR fact about the setup is stated once.
  - (b) A `frame_rate` value "120 VRR": no new row; but the row then mixes a rate with a display fact, and
    switching panels means re-picking the rate.
- **D4: swap interval in VRR 2:1.**
  - (a) 1 (rec.): never tears; a late canonical picture within 1 / max of the in-between one waits instead;
    on blocking paths "VRR not engaged" is detectable.
  - (b) 0 (the playtest 3 analysis, frame-interpolation 7.1 Free mode): no swap ever waits, so a late
    picture tears, and the detector has no wait to read (VRR off can never be shown).
- **D5: the latency offset D.**
  - (a) Adaptive, from the p95 of vblank-to-fence of composite A, bounded (rec.): even spacing; latency
    only as large as the work needs; the most code of the three.
  - (b) 0, present when the fence signals: lowest latency; the work's jitter (1-3 ms) shows as uneven frame
    times, which VRR displays faithfully.
  - (c) Fixed (for example 6 ms): simplest; too high wastes latency on light scenes, too low skips on heavy
    ones.
- **D6: fallback when VRR is not engaged.**
  - (a) Automatic on blocking paths, "not confirmed" elsewhere (rec.): a user with VRR off gets 60 Hz pacing
    and a status line instead of a 24 Hz judder; a false "not engaged" costs only the feature until the
    setting is toggled.
  - (b) Log only: never wrong about the user's setup, but a wrong opt-in judders until the user notices.
- **D7: NVAPI VRR detection.**
  - (a) Not now (rec.): no NVIDIA-only code path in the 32-bit MinGW loader; the blind spot stays on
    non-blocking paths.
  - (b) Build it: the only real "VRR active" signal on Windows, NVIDIA only; unknown effort, untested from
    our loader.
- **D8: F1 on a fixed 120 Hz cadence.**
  - (a) Build (f), independent of (a) and before it (rec.): removes the losses that dominated the owner's
    runs, at no GPU cost; the price is +8.33 ms on the canonical picture from the first slip in the work
    band until φ wraps (5.6: possibly most of a 7-8 minute drift cycle), instead of today's hitch and
    drop per slip.
  - (b) Build (f) after (a), as rev 1 had it: same result later.
  - (c) Accept the slips and keep measuring: no code, no latency change; about 8 losses per 10 minutes
    stay.
- **D9: fixed 144, N:M, RT64-style.**
  - (a) Keep them cut, and rewrite frame-interpolation D8's reason from presentation feedback to cost
    (rec.): 2.2 replays a tick, against the low-end niche.
  - (b) Revisit if replay cost at scale 1-2 is measured low and 144 Hz non-VRR users ask.
- **D10: `PACE_VRR_MIN_HZ`.**
  - (a) 128 Hz (rec., an engineering pick, not researched): 0.52 ms of spacing margin; in practice 144 Hz
    and up are eligible.
  - (b) 144 Hz: the same panels in practice, a simpler rule to explain; rejects a 143.96 Hz report unless
    the comparison has slack.

## 12. Risks

- VRR never engages for this window under the default driver setting (Phase 0 decides; D2).
- The detector is blind on swaps that never wait; there a user with VRR off sees a 24 Hz judder until they
  turn the setting off.
- The fence wait removes CPU / GPU overlap for the in-between picture in VRR mode, which may cost
  throughput on a GPU-bound scene; the skip rule then gives the picture back rather than slowing the game.
- (f) widens what the judging rule tolerates; its guards are only as good as the slow-display sims, which
  must stay red-first for every change to it.
- (f) holds the +8.33 ms late state far longer than "while φ is in the work band" (5.6). If the owner
  feels it, the fallback is D8 (c), or a later rule that drops one in-between picture on purpose once φ
  leaves the work band to return to the early state.
- At internal scale 8, vblank-to-fence of composite A may exceed D's cap (5.1), so (a) may skip often
  there; Phase 1's first step measures it, and a lower scale is the user's remedy, as for fixed 2:1.
- Everything here rests on one owner machine (RTX 3090, NVIDIA GL). AMD, Intel and Linux compositors are
  unmeasured; the README says so.
