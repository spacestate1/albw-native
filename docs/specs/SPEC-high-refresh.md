# SPEC: Frame Rate 120 Beyond a Fixed 120 Hz Panel: VRR 2:1, the Fixed-Cadence Slips, and What Not to Build

| | |
|---|---|
| Status | DRAFT rev 1 (2026-12-16): written against `origin/master` @ `31a52708` (#166 merged); not yet reviewed; decisions D1-D9 open (section 11) |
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
   - The owner's panel had G-Sync on in both runs. At 120 fps on a 120 Hz panel G-Sync sits at its ceiling
     and behaves as V-Sync, so the cadence is fixed either way. The model reproduces it:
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
  [interp.c](../../native/render/interp.c) line 3415). The math accepts any alpha in (0, 1]; the plumbing
  is one replay a tick.
- **Swap interval.** The schedule asks for plain interval 1, never adaptive (`pace_vsync_ask`, pacing.h
  line 521; the reason in the comment above it: an adaptive swap returns at once, so a late tick is never
  seen). Any other interval is refused (`PACE_SUB_INTERVAL`, line 486).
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
  `SDL_SetWindowFullscreen(win, true)` (platform.c lines 1221, 1225) with no `SDL_SetWindowFullscreenMode`
  call, which SDL3 documents as borderless fullscreen desktop mode
  (<https://wiki.libsdl.org/SDL3/SDL_SetWindowFullscreenMode>, H).

So on an NVIDIA or AMD PC, VRR depends on that vendor's OpenGL driver presenting a borderless window
through a path VRR can use. On the Mesa fallback, which is the low-end case, it does not apply (4.3).

### 4.2 VRR on Windows

- Windows' own requirement is a flip-model DXGI swap chain with tearing allowed, presented with sync
  interval 0 and `DXGI_PRESENT_ALLOW_TEARING`, windowed or borderless
  (<https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/variable-refresh-rate-displays>, H). A
  flip-model window covering the screen can bypass the compositor (Independent Flip), which PresentMon
  shows (<https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/for-best-performance--use-dxgi-flip-model>,
  H). Windows 11's "Optimizations for windowed games" converts DX10 / 11 blt-model apps only, not OpenGL
  (H for DX10 / 11; M that OpenGL is excluded).
- **NVIDIA OpenGL.** G-Sync has a "full screen" and a "windowed and full screen" scope (driver 353.06 and
  later, <https://www.nvidia.com/en-us/geforce/news/g-sync-gets-even-better/>, H). Since driver 526.61 the
  control panel's "Vulkan/OpenGL present method" offers Auto, native, and "Prefer layered on DXGI
  swapchain"; Auto uses NVIDIA's native path, and the layered option presents GL through DXGI, which
  enables Independent Flip and VRR (<https://www.pcgamingwiki.com/wiki/Nvidia_Profile_Inspector>,
  <https://github.com/doitsujin/dxvk/issues/5171>, M). One measured report (mpv, OpenGL, fullscreen) got
  G-Sync only with the layered option, confirmed by PresentMon and the monitor's indicator
  (<https://github.com/the-database/mpv-AnimeJaNai/issues/224>, M). **So on Auto, G-Sync for our
  borderless GL window is not assured (L), and no log has shown that it ever engaged for this game.**
  The playtest 3 analysis's "VRR at 60 is smooth" is an assumption.
- **AMD OpenGL.** Since 23.7.1 AMD presents GL and Vulkan through DXGI only with Windows HDR on
  (<https://www.pcgamingwiki.com/wiki/Topic:Xxtxh91tem0bcfe1>, L); FreeSync reports for borderless windows
  conflict (L).

### 4.3 Mesa's Windows drivers (H, Mesa source, `src/gallium/winsys/d3d12/wgl/d3d12_wgl_framebuffer.cpp`)

- **d3d12 (GLOn12):** a `FLIP_SEQUENTIAL` swap chain with `ALLOW_TEARING`; an interval below 1 presents
  with `DXGI_PRESENT_ALLOW_TEARING`. That meets Windows' VRR requirement, so VRR is possible there.
- **softpipe / llvmpipe:** GDI copy presents (M): no VRR.
- The loader uses Mesa only where the system GL is missing or broken (4.1): those PCs are rarely VRR
  setups. **VRR does nothing for the project's main audience.**

### 4.4 Linux (H for the kernel and NVIDIA README; M for desktops)

- DRM: `vrr_capable` (connector, read-only) and `VRR_ENABLED` (CRTC, the compositor's hint); the range is
  not exposed (<https://docs.kernel.org/gpu/drm-kms.html>, "Variable Refresh Properties").
- NVIDIA README 580.95.05: `__GL_VRR_ALLOWED=0` turns VRR off per app; with `__GL_SYNC_TO_VBLANK` on the
  frame rate is limited to the monitor's maximum
  (<https://download.nvidia.com/XFree86/Linux-x86_64/580.95.05/README/openglenvvariables.html>). Our
  NVIDIA path is usually X11 / XWayland with GLX, so the window must be fullscreen and flipping.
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

- **SDL3: no.** The request was closed as not possible (<https://github.com/libsdl-org/SDL/issues/8772>,
  H). `SDL_DisplayMode.refresh_rate` is the mode's maximum.
- **DXGI** `DXGI_FEATURE_PRESENT_ALLOW_TEARING` says the display could tear, not that VRR is active, and a
  GL app has no swap chain to ask (H).
- **NVAPI** `NvAPI_Disp_GetVRRInfo` (R525+, Windows 10+) returns `bIsVRREnabled`, `bIsDisplayInVRRMode` and
  more (<https://github.com/NVIDIA/nvapi/blob/main/nvapi.h>, H). The only real "is VRR active" signal on
  Windows, NVIDIA only; untested from the 32-bit MinGW loader (it needs `nvapi_QueryInterface` with SDK
  IDs) (L for us).
- **AMD ADLX** reports the FreeSync setting, not activity (H).
- **Wayland presentation-time v3** has a per-frame `variable_rate` flag (H for the protocol); SDL3 does not
  expose it, and our NVIDIA path is usually X11.
- **From our own swaps (heuristic).** On a present path whose swaps return when their own picture latches
  (pacefix-r1 and 2f2-r1: canonical wait p50 8.27 ms at 120 Hz *(reported)*), a fixed 144 Hz cadence
  quantizes swap waits to [0, 6.94] ms, while VRR below its maximum gives waits near 0. On a path whose
  swaps never wait (r6) both look the same. So: **"not engaged" can be shown on blocking paths only;
  elsewhere the answer is "not confirmed".**
- **Correction to frame-interpolation 7.1 / D8.** "No platform provides presentation feedback" is too
  strong: Wayland presentation-time, GLX `OML_sync_control` and DXGI `GetFrameStatistics` do. None is
  reachable through SDL3's OpenGL path on Windows with a vendor GL driver, which is what matters here.
- **Weak evidence from the forced 144 Hz run (8.4 of the frame-interpolation SPEC):** swap-to-swap p50 /
  p95 / p99 of 8.73 / 16.87 / 18.29 ms are not multiples of 6.94 ms, which fits VRR (or swaps that never
  wait) better than a fixed 144 Hz cadence. Swap returns are not scanout, so this is L.

### 4.7 Prior art (H: read from source)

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
  latency offset covering the tick's work: an adaptive estimate of the submit p95 plus a margin, bounded
  to [`D_min`, T/2 − margin] so that `t_B` stays inside the tick and the next tick starts on time
  (PaceLate, pacing.h lines 299-365, is the model for the estimator). D = 0 (present at the submit) is the
  simpler variant: the 1-3 ms of work jitter then shows as frame-time jitter, which VRR displays
  faithfully.
- **Why a sleep before the canonical swap is required.** Without it, on a 144 Hz VRR panel with interval 1,
  the canonical picture would flip 6.94 ms after the in-between one (the panel's minimum spacing), and the
  next in-between one 9.72 ms later: an alpha-0.5 picture shown at 0.42 of the tick, a 60 Hz unevenness.
- **GPU completion.** On a driver whose swaps never wait (r6), the flip happens when the GPU finishes, not
  at the swap call. Before sleeping to `t_A`, wait on a fence after composite A (`glFenceSync` /
  `glClientWaitSync`, already resolved in platform.c lines 590-599 for async readback), so the call time is
  the flip time. This removes CPU / GPU overlap for the in-between picture in this mode only.
- **Swap interval 1, not 0** (D4). Below the maximum it costs nothing; it never tears when a late canonical
  picture lands within 1 / max of the in-between one; and if VRR is not engaged it judders instead of
  tearing, and on blocking paths that judder is measurable (4.6). The playtest 3 analysis proposed 0;
  interval 0 hides every late swap, the same reason adaptive was refused (pacing.h line 516).
- **Eligibility.** The opt-in (section 7) and a reported maximum of at least `PACE_VRR_MIN_HZ` (proposed
  128 Hz: two presents 8.33 ms apart then leave at least 0.5 ms above the panel's minimum spacing). A
  VRR panel with a 120 Hz maximum stays on the fixed 2:1 path (it is at the ceiling).
- **Alpha.** 0.5, unchanged: one replay a tick, the same GPU cost as today.
- **Removes F1.** There is no fixed slot phase.

Cost: a pacer-placed sleep and a fence wait inside `plat_sub_present`; a same-tick skip (6.2); a
VRR-not-engaged detector; the opt-in; telemetry; sims. No interp change. **Latency:** the canonical picture
appears at `vblank + D + T/2`, about 8.33 ms + (D − submit) after it would at frame_rate 60 on the same
VRR panel; the in-between picture shows half the motion at `vblank + D`. That is the same structure as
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
tick. Measured replay GPU time at internal scale 8 on an RTX 3090 is 3.75-4.84 ms p50 per window, 6.17 ms
worst p99 (pacefix-r1 `interp-perf`) *(reported)*: a three-replay tick needs 13-14 ms of GPU plus the
canonical render, over the 16.67 ms tick on the fastest GPU we have tested. Replay cost at scale 1-2 is
not measured. Every fallback (a skip, a drop) shows a picture at the wrong time, because 4 of 5 ticks have
no alpha-1 slot; at 2:1 the fallback is exact.

Verdict: **not worth doing.** It is the only option that helps a 144 Hz panel without VRR, but it costs
2.2 replays a tick, runs against the low-end niche, and that panel can usually be set to 120 Hz instead.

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

Cost: small (pacing.h and the window statistics #166 already keeps). Risk: the naive version of this
("tolerate one refresh") kept a 60 Hz display at 40 ticks a second and failed 36 checks (pacefix
investigation, frame-interpolation 8.4); the growth and one-vblank guards are what prevent that, and the
slow-display sims are its red tests. Swaps that never wait give no φ, so (i) does nothing there (they
showed no F1 slips either).

Verdict: **worth doing, after (a)**, because it helps every 120 Hz-maximum panel, VRR or not, at no GPU
cost.

## 6. Judging and loss rules per option

### 6.1 Summary

| Rule (today, pacing.h) | Fixed 2:1 + (f) | (a) VRR 2:1 | (b) / (e) fixed 144 (not built) |
|---|---|---|---|
| Deadline | next guest vblank (or after the game's own wait, `pace_sub_frame`) | `t_A` and `t_B`, the pacer's own targets | per-slot targets |
| Drop: `PACE_SUB_LATE_DROP_NS` 4 ms, drops the *next* in-between picture | kept; a steady φ delay is not late (f) | replaced by a **same-tick skip** (6.2); `drop_next` unused | more than half a 6.94 ms slot: re-expressed in slots |
| `pace_sub_late_present` allowance (submit + 1 R) | kept | not used: the targets are known, no slot to wait for | submit + (presents before the last) × R |
| Refresh fed to it (platform.c lines 3752, 3779) | panel R | **must not be the panel's** (6.94 ms at 144): the schedule's slot T/2 for telemetry | panel R |
| Loss: 6 within 120, backoff 60-300, forgive 300, grace 60 / 180 / 120 | kept | kept, counting persistent skips (work past `t_A` with D at its cap), not swap waits | re-tuned to 2-3 slots a tick |
| Slot-phase telemetry | input to (f) | spread by design; a tight phase is evidence VRR is *off* | would be the alpha source |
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
4. A swap that waits more than a quarter of 1/max is evidence of a fixed cadence (4.6), fed to the detector
   (7.3), not to the loss window.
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
- **Frame rate row status:** `120 Hz` (running), `120 Hz (VRR)` (running VRR 2:1), `120 Hz (inactive: VRR
  off)` on a panel above 120 Hz without the opt-in, `120 Hz (VRR not detected)` after the fallback,
  `120 Hz (60 for now)` while lost, as today.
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

Over windows of 240 ticks in VRR 2:1: if the canonical swap's wait p50 is above a quarter of 1/max and its
return phase modulo 1/max is tight (p10-p90 under 1 ms), declare "not engaged": the schedule goes inactive
with that reason until the display changes or the setting is toggled (no retry loop: the setup does not
change by itself). On a path whose swaps never wait the detector cannot fire; the log says "not confirmed"
once and VRR 2:1 keeps running on the user's word. A false "engaged" costs a 24 Hz judder (four pictures for
one refresh, the fifth for two), which the user sees and can turn off; a false "not engaged" costs only the
feature.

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
| **0: measure (no code, about 10 minutes of the owner's time)** | At 144 Hz: frame_rate 60 (vsync auto, interval 0), then `ALBW_FPS=120 ALBW_FPS_FORCE=1` with `ALBW_PACE_TRACE=1`; each with the NVIDIA present method on Auto and on "Prefer layered on DXGI swapchain"; G-Sync indicator on screen; a PresentMon capture (PresentMode, display-change intervals) | none | whether G-Sync engages, and under which setting; the swap-wait class at 144 |
| **1: VRR 2:1 (a)** | pacing.h targets, D estimator, same-tick skip, detector; platform.c sleep and fence in `plat_sub_present`, slot refresh for VRR; layout / menu / README; sims (10) | Phase 0 shows VRR engaging under some setting | sims green; headless gates; a playtest at 144 with the trace (10.3) |
| **2: steady-delay tolerance (f)** | pacing.h judging; `test_sub_sim_fixed_cadence_slips` flips | Phase 1 merged (or Phase 0 shows no VRR) | 0 F1 losses in the model at every φ; slow-display sims still lose; a 120 Hz playtest |
| Not built | (b), (c), (e), NVAPI | a measured need: e.g. replay cost at scale 1-2 low enough and users with 144 Hz non-VRR panels asking | |

**Recommendation.** Do Phase 0 first; it decides whether Phase 1 is worth any code. If G-Sync engages, build
(a): it is the cheapest route to 120 on modern panels, costs one replay a tick like today, and removes F1
there. Then (f), which removes F1 on every 120 Hz-maximum panel. If G-Sync does not engage under any
setting, skip Phase 1 and do (f) only; the owner keeps the panel at 120 Hz for frame rate 120. Fixed 144,
N:M and the RT64-style schedule are not worth doing for this project. In the frame-interpolation SPEC,
D8's reason should be rewritten from "needs feedback" to "costs 2.2 replays a tick".

## 10. Test plan

### 10.1 `pacing_test` ([pacing_test.c](../../native/platform/test/pacing_test.c), run by `tools/run_host_tests.sh`, also the `_win` build)

Unit:

- `test_sub_eligible` (line 957): 144 and 165 stay refused without the opt-in; with it, eligible at
  hz ≥ `PACE_VRR_MIN_HZ`; 120 with the opt-in is the fixed path.
- `test_vsync_ask` (line 1661): VRR 2:1 asks plain interval 1.
- New: the targets (`t_A`, `t_B`), D's bounds and hysteresis, the skip decision at `t_A`, `t_A + S`, past
  it; the detector on synthetic wait series (fixed 144 own-latch: fires; near-zero waits: "not confirmed";
  never fires on a VRR model).

Display model (`SimDisp` / `Sim120`, lines 1780-1940):

- Harness: a pacer-placed sleep before each swap, a GPU-completion delay before the flip (the fence), D,
  and a VRR panel at 144 Hz maximum (`floor` set, R = 6.94 ms).
- **Red first:** the F1 scenario (`test_sub_sim_fixed_cadence_slips`'s work and phases) on the VRR model
  with VRR 2:1: 0 losses, 0 skips, B − A latch spacing 8.33 ms ± 0.5 at p99, A-to-next-A 16.67 ms.
- VRR not engaged (a fixed 144 Hz own-latch panel with the opt-in on): the detector falls back within 2
  windows; the guest clock never re-anchored.
- Swaps that never wait (`nb`) at fixed 144: no false "not engaged", "not confirmed" reported.
- Heavy work over T/2: skips, then a loss with D at its cap; never a slowed guest clock.
- 120 Hz-maximum VRR panel: the fixed path runs (at the ceiling), unchanged behaviour.
- Phase 2: `test_sub_sim_fixed_cadence_slips` becomes red-then-green (0 losses at φ 5 and 6.5 ms, the 2:1
  one refresh later); `test_sub_sim_slow_display_real`, `test_sub_sim_slips`, `test_sub_sim_heavy`,
  `test_sub_sim_vrr_lost`, `test_sub_sim_hitch_slow` keep their results; a new check that a 60 Hz display
  read as 120 never runs the guest below 59.9 ticks a second (the naive rule's failure).

### 10.2 Route VERIFY (headless, Linux, software GL)

As in frame-interpolation 8.4: `ALBW_FPS=120 ALBW_FPS_FORCE=1 ALBW_VRR=1 ALBW_VRR_FORCE=1` under
`ALBW_SPEED=0`, `tools/overnight/route_press.txt` to frame 7000, with and without `ALBW_INTERP_VERIFY`; the
`ALBW_INTERP_HASH` file equals an off run's of its class; same-process (save 5600, load 6000) and
fresh-process save / load. Pacing must not change game state.

### 10.3 Playtest telemetry (`ALBW_PACE_TRACE=1`)

The pace-sub line adds, in VRR 2:1: the mode, D p50, the swap-call error against `t_A` / `t_B` (p50 / p99),
the B − A return spacing p50 / p99, A and B swap waits p50 / p99 (the detector's inputs), skips, the
detector's state. Alongside: the G-Sync indicator and a PresentMon capture of display-change intervals,
the only outside measurement of what the panel showed. In Phase 2: ticks excused as steady φ delay, and
the φ they were matched against.

Pass for Phase 1: at 144 Hz with VRR engaged, 10 minutes of play with no loss outside area loads, B − A
spacing p99 within 1 ms of 8.33, and the owner's verdict on smoothness against frame_rate 60.

## 11. Open decisions (Sean)

- **D1: run Phase 0 before any code.** Recommended: yes. It costs minutes and decides whether Phase 1 exists.
- **D2: if G-Sync engages only with "Prefer layered on DXGI swapchain".** (a) Ship VRR 2:1 with that
  documented as a requirement (recommended: the feature is opt-in and the README can say it plainly);
  (b) do not ship.
- **D3: opt-in UX.** (a) a separate `vrr 0|1` setting and Esc row (recommended); (b) a `frame_rate` value
  "120 VRR".
- **D4: swap interval in VRR 2:1.** (a) 1 (recommended: no tearing, lateness visible on blocking paths);
  (b) 0, as the playtest 3 analysis proposed.
- **D5: the latency offset D.** (a) adaptive from the work p95, bounded (recommended: even spacing, latency
  only as large as the work needs); (b) 0, present at the submit (lowest latency, work jitter visible);
  (c) a fixed value.
- **D6: fallback when VRR is not engaged.** (a) automatic on blocking paths, "not confirmed" elsewhere
  (recommended); (b) never automatic, log only.
- **D7: NVAPI VRR detection.** Recommended: not now. Revisit if users report the setting on and VRR off on
  paths the detector cannot see.
- **D8: F1 on a fixed 120 Hz cadence.** (a) steady-delay tolerance (f) as Phase 2 (recommended: +8.33 ms
  latency during the stretches where φ sits in the work band, instead of drops and losses); (b) accept
  the slips and keep measuring.
- **D9: fixed 144, N:M, RT64-style.** Recommended: keep them cut, and rewrite frame-interpolation D8's reason
  from presentation feedback to cost (2.2 replays a tick, against the low-end niche).

## 12. Risks

- VRR never engages for this window under the default driver setting (Phase 0 decides; D2).
- The detector is blind on swaps that never wait; there a user with VRR off sees a 24 Hz judder until they
  turn the setting off.
- The fence wait removes CPU / GPU overlap for the in-between picture in VRR mode, which may cost
  throughput on a GPU-bound scene; the skip rule then gives the picture back rather than slowing the game.
- (f) widens what the judging rule tolerates; its guards are only as good as the slow-display sims, which
  must stay red-first for every change to it.
- Everything here rests on one owner machine (RTX 3090, NVIDIA GL). AMD, Intel and Linux compositors are
  unmeasured; the README says so.
