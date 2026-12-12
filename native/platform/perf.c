/* Performance metrics, Phase 1a (docs/specs/SPEC-perf-metrics.md): the rolling "perf:" summary line, the
 * ALBW_FRAME_MS slow-frame breakdown and the "perf: total" line at shutdown. #included by platform.c (after
 * qol_plat.c): a module save states never capture, so none of this state is saved and no timestamp lives in a
 * plat_end_frame local. The arithmetic, attribution, state machine and strings are perfstats.h (host-tested);
 * this file is the glue: the clock (plat_ticks_ns), the hooks, the counters' snapshots and stderr.
 *
 *   ALBW_PERF=0|1|2        summary off / on (default; printed per the D3 policy) / every window
 *   ALBW_PERF_INTERVAL=<s> summary window, whole seconds 1..3600 (default 10)
 *   ALBW_FRAME_MS=<ms>     a "frame-ms:" breakdown for every frame longer than that (at most 1000 lines)
 *
 * Hooks run on the main/GL thread only (the one that ran plat_init; any other caller is ignored). With
 * ALBW_PERF=0 and no ALBW_FRAME_MS every hook returns on one static flag. */
#include <pthread.h>
#include "perfstats.h"

/* the off-thread producers' counters (sdk/os.c, sdk/fs.c, render/texpack.c); zeros without them */
__attribute__((weak)) void albw_os_main_waits(uint64_t out[3]) { out[0] = out[1] = out[2] = 0; }
__attribute__((weak)) void albw_fs_romfs_stats(uint32_t out[4]) { out[0] = out[1] = out[2] = out[3] = 0; }
__attribute__((weak)) uint32_t albw_texpack_worker_us(void) { return 0; }
extern int albw_mem_ss_region(int i, uint8_t **base, uint32_t *committed) __attribute__((weak));

#define PERF_FRAME_MS_LINES 1000

static struct {
    int on;                 /* any hook does anything (summary or ALBW_FRAME_MS) */
    int summary, every;     /* ALBW_PERF != 0, == 2 */
    long frame_ms_lim;      /* ALBW_FRAME_MS, -1 = off */
    uint64_t interval_ns;
    uint64_t t_init;
    pthread_t tid;          /* the main/GL thread */
    int gpu_sw;             /* llvmpipe / softpipe */
    int done;               /* the total line was printed */
    long fm_lines;
    /* counter snapshots: at the last present (any thread) and at the frame start (main thread) */
    uint32_t rfs_prev[4], tpw_prev, rfs_main_start;
    uint64_t tex_prev, mw_start[3];
    uint64_t pace_t0;
    /* perf.c's own cost */
    uint64_t self_frame, self_sum, self_max;
    long self_n;
} g_perf;
static PsFrameState g_pf;
static PsWindow g_pwin;
static PsPolicy g_ppol;
static PsSession g_psess;

#define PERF_MAIN() (g_perf.on && pthread_self() == g_perf.tid)

void albw_perf_scope_begin(int id) {
    if (PERF_MAIN()) ps_scope_push(&g_pf.sc, id, plat_ticks_ns());
}
void albw_perf_scope_end(int id) {
    if (PERF_MAIN()) ps_scope_pop(&g_pf.sc, id, plat_ticks_ns());
}
void albw_perf_shader_note(int binary) {
    if (PERF_MAIN()) ps_frame_shader(&g_pf, binary);
}
/* pace_restart (Esc menu, name entry, prewarm, plat_init, state load, background pause): every pause path */
void albw_perf_discontinuity(void) {
    if (g_perf.on) ps_frame_discontinuity(&g_pf);
}
/* albw_ss_committed (do_save, synchronously on the main thread): the frame in progress saved a state */
void albw_perf_ss_saved(void) {
    if (g_perf.on) ps_frame_saved(&g_pf);
}

/* the pacer's mode, in the "pace:" names (pace_trace) */
static const char *perf_mode(void) {
    int speed = g_dbg_speed;
    int locked = speed == 100 && g_vsync_lock && g_pace.locked;
    return g_pcfg.legacy ? (locked ? "legacy-vsync-lock" : "legacy")
         : speed <= 0 ? "unlimited" : speed != 100 ? "speed" : locked ? "vsync-lock" : g_vsync_k ? "soft+vsync" : "soft";
}
/* the pacer's period P (pace_frame_after), 0 when unlimited */
static uint64_t perf_period_ns(void) {
    int speed = g_dbg_speed;
    if (speed <= 0) return 0;
    int locked = speed == 100 && g_vsync_lock && g_pace.locked;
    return locked ? pace_lock_period(g_vsync_k, g_vsync_hz) : pace_grid_ns(1, speed);
}

/* the scene manager's {course, scene} (data_00709DF8: a guest pointer; +0x18 s8, +0x1C s32), validated as
 * runtime/debug_spawn.c dbg_guest_ptr does; -1 when there is none */
static int32_t perf_area(void) {
    extern char data_00709DF8[];
    uint32_t mgr = 0;
    memcpy(&mgr, data_00709DF8, 4);
    if (!mgr) return -1;
    const uint8_t *mp = NULL;
    if (albw_mem_ss_region) {
        for (int r = 0; r < 2 && !mp; r++) {
            uint8_t *base = NULL;
            uint32_t committed = 0;
            if (albw_mem_ss_region(r, &base, &committed) != 0 || !base || committed < 0x20u) continue;
            uint64_t rva = (uint64_t)(uintptr_t)base;
            if ((uint64_t)mgr >= rva && (uint64_t)mgr - rva <= (uint64_t)committed - 0x20u) mp = base + ((uint64_t)mgr - rva);
        }
        if (!mp) return -1;
    } else mp = (const uint8_t *)(uintptr_t)mgr;
    int32_t scene = 0;
    memcpy(&scene, mp + 0x1C, 4);
    return PS_AREA((int8_t)mp[0x18], scene);
}

static void perf_env_notice(const char *name, const char *v, const char *want) {
    fprintf(stderr, "platform: perf: ignoring %s=%.16s (%s)\n", name, v, want);
}

/* plat_init, the GL context current: settings (read once), the main thread, the clock origin */
static void perf_init(void) {
    int bad = 0;
    const char *e = getenv("ALBW_PERF");
    long mode = ps_env_long(e, 0, 2, 1, &bad);
    if (bad) perf_env_notice("ALBW_PERF", e, "0, 1 or 2");
    bad = 0;
    e = getenv("ALBW_PERF_INTERVAL");
    long iv = ps_env_long(e, 1, 3600, 10, &bad);
    if (bad) perf_env_notice("ALBW_PERF_INTERVAL", e, "whole seconds 1..3600");
    bad = 0;
    e = getenv("ALBW_FRAME_MS");
    long fm = ps_env_long(e, 0, 100000, -1, &bad);
    if (bad) perf_env_notice("ALBW_FRAME_MS", e, "milliseconds 0..100000");
    memset(&g_perf, 0, sizeof g_perf);
    g_perf.summary = mode != 0;
    g_perf.every = mode == 2;
    g_perf.frame_ms_lim = fm;
    g_perf.interval_ns = (uint64_t)iv * 1000000000ull;
    g_perf.on = g_perf.summary || fm >= 0;
    g_perf.tid = pthread_self();
    g_perf.t_init = plat_ticks_ns();
    const char *rnd = (const char *)glGetString(GL_RENDERER);
    g_perf.gpu_sw = rnd && (strstr(rnd, "llvmpipe") || strstr(rnd, "softpipe"));
    ps_frame_init(&g_pf);
    ps_window_reset(&g_pwin);
    memset(&g_ppol, 0, sizeof g_ppol);
    memset(&g_psess, 0, sizeof g_psess);
    if (!g_perf.summary) fprintf(stderr, "platform: perf: summary off (ALBW_PERF=0)\n");
    else if (g_perf.every) fprintf(stderr, "platform: perf: every summary window printed (ALBW_PERF=2)\n");
    if (g_perf.summary && iv != 10) fprintf(stderr, "platform: perf: summary window %ld s (ALBW_PERF_INTERVAL)\n", iv);
    if (fm >= 0) fprintf(stderr, "platform: perf: slow-frame breakdown over %ld ms (ALBW_FRAME_MS)\n", fm);
}

/* immediately before the primary swap: frame n's record, the slow-frame line, the summary window */
static void perf_present_begin(void) {
    if (!g_perf.on) return;
    uint64_t t = plat_ticks_ns();
    PsIn in;
    memset(&in, 0, sizeof in);
    in.frame = g_plat_frames;
    uint64_t mw[3];
    albw_os_main_waits(mw);
    for (int k = 0; k < 3; k++) in.os_wait_ns[k] = mw[k] > g_perf.mw_start[k] ? mw[k] - g_perf.mw_start[k] : 0;
    uint32_t rf[4];
    albw_fs_romfs_stats(rf);
    in.romfs_n = ps_d32(rf[0], g_perf.rfs_prev[0]);
    in.romfs_kb = ps_d32(rf[1], g_perf.rfs_prev[1]) / 1024u;
    in.romfs_ns = (uint64_t)ps_d32(rf[2], g_perf.rfs_prev[2]) * 1000u;
    in.romfs_main_ns = (uint64_t)ps_d32(rf[3], g_perf.rfs_main_start) * 1000u;
    uint32_t tw = albw_texpack_worker_us();
    in.texpack_worker_ns = (uint64_t)ps_d32(tw, g_perf.tpw_prev) * 1000u;
    uint64_t tex = render_stats().tex_uploads;
    in.tex_n = (uint32_t)(tex - g_perf.tex_prev);
    in.period_ns = perf_period_ns();
    in.speed = g_dbg_speed;
    in.area = perf_area();
    memcpy(g_perf.rfs_prev, rf, sizeof rf);
    g_perf.tpw_prev = tw;
    g_perf.tex_prev = tex;
    PsFrame fr;
    ps_frame_present(&g_pf, t, &in, &fr);
    char line[512];
    if (g_perf.frame_ms_lim >= 0 && !(fr.flags & PF_X) && fr.frame_ms > (double)g_perf.frame_ms_lim) {
        if (g_perf.fm_lines < PERF_FRAME_MS_LINES) {
            ps_format_frame_ms(line, sizeof line, &fr);
            fprintf(stderr, "%s\n", line);
        } else if (g_perf.fm_lines == PERF_FRAME_MS_LINES) fprintf(stderr, "frame-ms: further lines suppressed\n");
        g_perf.fm_lines++;
    }
    if (g_perf.summary) {
        PsStats st;
        ps_session_add(&g_psess, &fr);
        if (ps_window_add(&g_pwin, &fr, g_perf.interval_ns, &st) && ps_policy_print(&g_ppol, &st, t, g_perf.every)) {
            ps_format_summary(line, sizeof line, (long)((t - g_perf.t_init) / 1000000000ull), &st, perf_mode(),
                              g_dbg_speed, g_perf.gpu_sw);
            fprintf(stderr, "%s\n", line);
        }
    }
    /* perf.c's own cost this frame (present_begin, present_end, the pace and frame-start stamps) */
    g_perf.self_frame += plat_ticks_ns() - t;
    g_perf.self_sum += g_perf.self_frame;
    if (g_perf.self_frame > g_perf.self_max) g_perf.self_max = g_perf.self_frame;
    g_perf.self_n++;
    g_perf.self_frame = 0;
}
/* after the primary swap returned */
static void perf_present_end(void) {
    if (!g_perf.on) return;
    uint64_t t = plat_ticks_ns();
    ps_frame_swapped(&g_pf, t);
    g_perf.self_frame += plat_ticks_ns() - t;
}
/* around frame_pace (the pacer's sleep, spin and late-start delay) */
static void perf_pace_begin(void) {
    if (g_perf.on) g_perf.pace_t0 = plat_ticks_ns();
}
static void perf_pace_end(void) {
    if (!g_perf.on) return;
    uint64_t t = plat_ticks_ns();
    ps_frame_paced(&g_pf, t > g_perf.pace_t0 ? t - g_perf.pace_t0 : 0);
}
/* the last statement of plat_end_frame, after albw_sched_block_end: the next frame's work starts */
static void perf_frame_start(void) {
    if (!g_perf.on) return;
    uint64_t t = plat_ticks_ns();
    ps_frame_start(&g_pf, t);
    albw_os_main_waits(g_perf.mw_start);
    uint32_t rf[4];
    albw_fs_romfs_stats(rf);
    g_perf.rfs_main_start = rf[3];
    g_perf.self_frame += plat_ticks_ns() - t;
}
/* plat_ss_loaded: the loading process's open scopes are gone; the frame is excluded */
static void perf_ss_loaded(void) {
    if (g_perf.on) ps_frame_loaded(&g_pf);
}
/* plat_shutdown (window close, quit, ALBW_ROUTE ...;quit, the update handoff, Reset game): the session */
static void perf_shutdown(void) {
    if (!g_perf.summary || g_perf.done) return;
    g_perf.done = 1;
    PsStats st;
    ps_session_stats(&g_psess, &st);
    char line[512];
    ps_format_total(line, sizeof line, (long)((plat_ticks_ns() - g_perf.t_init) / 1000000000ull), &st, perf_mode(),
                    g_perf.self_n ? (double)g_perf.self_sum / (double)g_perf.self_n / 1000.0 : 0.0,
                    (double)g_perf.self_max / 1000.0);
    fprintf(stderr, "%s\n", line);
}
