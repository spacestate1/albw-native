/* Frame interpolation, Phase 0 (docs/specs/SPEC-frame-interpolation.md §5, §8.2): resolved capture of a
 * canonical submission, a complete replay sandbox and lock-free invalidation.
 *
 * Capture. Between interp_submission_begin() and interp_submission_seal() (GL thread) the renderer
 * (render.c, render/h3d.c) reports what it executes:
 *   - every leaf ROp it runs (render_exec_op, including the decoded / live-translated ops ext_call()
 *     of render/h3d.c emits), packed by op_len() into a grow-only byte arena (provenance for Phase 1);
 *   - the logical entry state of the submission (targets, viewport / scissor, fragment state, texture
 *     units, combiner, program / variant, vertex-shader registers, fog, fragment lighting);
 *   - every draw as a NORMALIZED RESOLVED PACKET (InterpDraw): after the 0x80 index-address repair and
 *     the vmin / vmax scan, with the resolved attribute layout and constants, the effective index type /
 *     count / base vertex, the compiled Program, the resolved texture objects and sampler state, and
 *     byte offsets into vertex / index staging that is uploaded ONCE, at seal, into a frame-owned GL
 *     VBO / IBO (replay draws through a replay-owned VAO and never re-enters vtx_upload_coalesced);
 *   - every render-target write (draws, fills, render_transfer, render_block_copy) as a node of a
 *     VERSIONED pass dependency graph: (surface, version) reads and writes with load / clear semantics.
 *
 * Seal computes the exact dependency closure of the selected top-screen output (the last transfer or
 * copy into the top display buffer): nodes outside it (bottom-screen passes, unused captures) are
 * pruned; a needed attachment version from BEFORE the capture must have been seeded (a GPU snapshot
 * taken at its first touch) or the frame is ineligible and the caller shows the canonical frame.
 *
 * Replay (interp_replay_frame, GL thread). Runs the kept nodes into REPLAY TWINS of every attachment
 * (explicit and inherited R.cur_c / R.cur_d alike: live game colour / depth-stencil surfaces are never
 * bound writable), with dedicated fog / fragment-lighting LUT textures (R.replay_fog_tex,
 * S.replay_tex), into R.replay_disp[0] and a dedicated replay_screen[0] presentation target: the
 * canonical display images, screens and shared LUT textures stay untouched. Strictly no upload or
 * validation of canonical resources while R.replaying; a missing or invalidated resource aborts the
 * WHOLE frame (never a single dropped draw). render_replay_end() restores the exact logical state and
 * invalidates every GL shadow cache; R.vbo_off / R.ibo_off, R.st, deferred fills and trace accumulators
 * are never touched by replay.
 *
 * Invalidation is lock-free: loaders and background hooks only bump atomic generations
 * (interp_notify_inval / interp_notify_cfg_change). They never take the render lock, never enter replay
 * and never delete GL objects: textures a retained frame references are replaced by a NEW GL object
 * (tex_upload / tp_drain) and the old one is retired through a deferred queue (GL thread, unreferenced
 * and past its fence).
 *
 * Phase 0 replays alpha == 1.0 only (exact identity, the sandbox-leak gate); Phase 1 adds the
 * submission-scoped interpolation, Phase 2 the display scheduling (gfx.c / plat_end_frame integration).
 * Host side: /native/render/ is outside save states (tools/gen_ssmap.py). */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "render.h"

/* ------------------------------------------------------------------ status */

typedef enum {
    INTERP_FB_NONE = 0,         /* replayed */
    INTERP_FB_DISABLED,         /* interpolation off (ALBW_INTERP=1 / interp_set_enabled) */
    INTERP_FB_NO_FRAME,         /* no sealed frame */
    INTERP_FB_ALPHA,            /* alpha other than 1.0 (Phase 0 replays the identity only) */
    INTERP_FB_CFG_GEN,          /* render configuration changed since the capture (scale, widescreen, display, state load) */
    INTERP_FB_INVAL_GEN,        /* loader / memory invalidation since the capture began */
    INTERP_FB_NO_OUTPUT,        /* no transfer / copy into the top display buffer */
    INTERP_FB_UNCAPTURED_DEP,   /* the top output needs an attachment version from before the capture (not seeded) */
    INTERP_FB_UNCAPTURED_DRAW,  /* a draw the capture could not resolve (debug probes, extension draw without layout) */
    INTERP_FB_OVERFLOW,         /* capture arena / staging limit */
    INTERP_FB_MISSING_RESOURCE, /* a retained program / texture / twin is gone, or replay tried to upload / validate */
    INTERP_FB_REENTRANT,        /* replay requested while capturing or replaying */
    INTERP_FB_NO_GL,            /* renderer not ready */
    INTERP_FB_COUNT
} InterpFallback;

typedef enum { INTERP_CANONICAL = 0, INTERP_REPLAYED = 1 } InterpStatus;

const char *interp_fallback_name(InterpFallback why);

/* ------------------------------------------------------------------ lifecycle (GL thread) */

/* ALBW_INTERP=1 at first use; off by default (then every hook is one predictable branch) */
void interp_set_enabled(int on);
int interp_enabled(void);

/* open a canonical submission (a complete frame of the proven frame producer; keepalive presents and
 * utility kicks are not submissions). An unsealed previous one is aborted. */
void interp_submission_begin(uint32_t submission_id);
/* close it: `top_display` = the top screen's display buffer (nngx DisplaybufferStorage address) it was
 * transferred into. Computes the closure, uploads the staging, rotates prev / curr. Returns 1 if the
 * sealed frame is eligible for replay. */
int interp_submission_seal(uintptr_t top_display);
void interp_submission_abort(void);

/* Replay the current frame at `alpha` into the sandbox and scan its top screen out into
 * replay_screen[0] (out_w x out_h; 0: no scan-out). INTERP_CANONICAL: show the canonical frame
 * (`why`). Phase 0: alpha == 1.0f only. */
InterpStatus interp_replay_frame(float alpha, int out_w, int out_h, InterpFallback *why);
/* replay_screen[0]'s texture after INTERP_REPLAYED (0 after a fallback) */
unsigned interp_replay_output_tex(void);

/* GL thread, once per host frame (render_frame_end): deferred retirement + ALBW_INTERP_PERF report */
void interp_frame_maintenance(void);
/* GL thread: drop every captured frame (their retained resources go to the retirement queue) */
void interp_reset(void);

/* ------------------------------------------------------------------ invalidation (any thread, lock-free) */

/* loader / memory invalidation: h3d_forget_range, h3d_register_file_body (through h3d_forget_range and
 * h3d_blob_set), h3d_blob_set / _drop / _set_texaddr, render_mem_written, render_display_unregister,
 * fog / fragment-lighting LUT registration. One atomic add (release); never locks, never touches GL. */
void interp_notify_inval(void);
/* render configuration: resize / scale / widescreen / zoom / state load / pause / display change */
void interp_notify_cfg_change(void);
uint32_t interp_inval_gen(void);   /* acquire loads */
uint32_t interp_cfg_gen(void);     /* "render_cfg_gen" of the spec */

/* ------------------------------------------------------------------ retained GL resources (GL thread) */

/* 1 when a building or retained frame references GL texture `tex`: replace it with a new GL object
 * instead of re-specifying it in place (tex_upload, tp_drain) and retire the old one */
int interp_active_texture_referenced(unsigned tex);
/* deferred deletion: deleted by interp_frame_maintenance once no retained frame references it and the
 * fence inserted at retirement has signalled */
void interp_retire_texture(unsigned tex);
void interp_retire_buffer(unsigned buf);
void interp_retire_vao(unsigned vao);
void interp_retire_fbo(unsigned fbo);
size_t interp_retire_pending(void);

/* ------------------------------------------------------------------ telemetry (ALBW_INTERP_PERF=1) */

typedef struct {
    uint64_t submissions, sealed, eligible, aborted;
    uint64_t replays, replayed, fallbacks;
    uint64_t fallback[INTERP_FB_COUNT];   /* by reason (ineligible seals count under their reason too) */
    uint64_t submit_ns, submit_ns_max;    /* CPU: begin .. seal (canonical execution + capture) */
    uint64_t seal_ns, seal_ns_max;        /* CPU: closure + staging upload */
    uint64_t replay_ns, replay_ns_max;    /* CPU: interp_replay_frame */
    uint64_t gpu_ns, gpu_samples;         /* GL_TIME_ELAPSED of replays (where available) */
    uint64_t draws_captured, draws_replayed, nodes_kept, nodes_pruned;
    uint64_t arena_bytes_max, vtx_bytes_max, idx_bytes_max;
    uint64_t seeds_taken, tex_retired, tex_deleted, retire_deferred;
} InterpPerf;
int interp_perf_enabled(void);
void interp_perf_get(InterpPerf *out);
void interp_perf_reset(void);
void interp_perf_report(FILE *f);

/* ------------------------------------------------------------------ test hooks (interp_sandbox_test) */

typedef struct {
    int valid, sealed, eligible;
    InterpFallback why;
    uint32_t submission_id, cfg_gen, inval_gen;
    uint32_t nodes, kept, draws, kept_draws, surfaces, seeds_needed, texrefs, ops;
    size_t arena_bytes, vtx_bytes, idx_bytes;
} InterpFrameInfo;
/* which: 0 current, 1 previous, 2 building */
int interp_debug_frame_info(int which, InterpFrameInfo *out);
/* seed version-0 attachments at their first touch (default on) */
void interp_debug_set_seeding(int on);
/* called before each kept node during replay (index in capture order) */
void interp_debug_set_node_hook(void (*fn)(int node));

/* ================================================================== renderer <-> interp contract
 * Everything below runs on the GL thread under the render lock. */

/* identity of a canonical render target as the capture saw it */
typedef struct {
    uintptr_t key;           /* canonical Surface * (identity only, never dereferenced by interp.c) */
    uintptr_t addr;
    int32_t w, h, ph, fmt, scale;
    uint8_t depth, display;  /* display: a Display image (transfer / copy destination) */
    uint8_t pad[2];
} InterpSurfDesc;

enum { INTERP_TOUCH_READ = 1, INTERP_TOUCH_LOAD, INTERP_TOUCH_FULL };
enum { INTERP_BLK_STATE = 0, INTERP_BLK_VSF, INTERP_BLK_FL, INTERP_BLK_COUNT };
enum { INTERP_UNIT_NONE = 0, INTERP_UNIT_TEX2D, INTERP_UNIT_CUBE, INTERP_UNIT_RTT };
enum { INTERP_DRAW_ARRAYS = 1, INTERP_DRAW_INDEXED, INTERP_DRAW_EXT };
enum { INTERP_BLIT_TRANSFER = 1, INTERP_BLIT_COPY };

typedef struct {
    uint8_t mode;            /* INTERP_UNIT_*; CUBE binds unit 3 and keeps unit i's 2D binding */
    uint8_t pad[3];
    int32_t surf;            /* RTT: graph surface (exact-base bind_unit match) */
    uint32_t tex;            /* TEX2D / CUBE: the GL texture object (retained version) */
    int32_t eff, minl;       /* TEX2D / CUBE: levels sampled (MAX_LEVEL = eff - 1), MIN_LOD */
    RTexUnit u;              /* the unit as the draw saw it (wrap / filter / border / LOD bias) */
} InterpUnit;

typedef struct {
    uint8_t enabled, count, type, buf;   /* buf: input only (render_cap_ext_draw: source buffer) */
    uint32_t stride;
    uint32_t offset;                     /* byte offset in the frame VBO (input: in its buffer) */
    float k[4];                          /* constant value when !enabled */
} InterpAttr;

typedef struct {
    uint32_t kind;                       /* INTERP_DRAW_* */
    int32_t surf_c, surf_d;              /* graph surfaces of the bound attachments (-1 none) */
    uint32_t blk[INTERP_BLK_COUNT];      /* arena offsets of the deduplicated state blocks (0 none) */
    uintptr_t prog;                      /* render.c Program * (resolved / specialised) */
    uint32_t prog_name;                  /* its GL program at capture (validated, never rebuilt) */
    uint8_t prim, index_type, behind, pad;   /* index_type 0 none, 1 u8, 2 u16 */
    float behind_units;                  /* render_draw_behind */
    uint32_t count;
    int32_t basevertex;
    uint32_t ioff;                       /* byte offset in the frame IBO */
    InterpAttr attr[RENDER_MAX_ATTRIBS];
    InterpUnit unit[3];
} InterpDraw;

typedef struct {
    int32_t src, dst;
    uint8_t kind, linear, post_clear, full_dst;
    int32_t s[4], d[4];                  /* physical blit rectangles x0 y0 x1 y1 (as passed to GL) */
    int32_t pc[4];                       /* post-transfer scissor clear of the source: x y w h */
} InterpBlit;

typedef struct {
    int32_t surf;
    uint32_t value;
    int32_t bits;
} InterpFill;

typedef struct { const void *src; uint32_t bytes; } InterpVSrc;

/* -- capture hooks (interp.c; render.c / render/h3d.c call them) */
int interp_capturing(void);
void interp_cap_fail(InterpFallback why);
void interp_cap_chunk(uintptr_t addr, uint32_t size);           /* render_exec_cmds range */
void interp_cap_op(const ROp *op, size_t len);                  /* leaf op, len = op_len(op) */
void interp_cap_entry(const void *state, size_t n, int32_t surf_c, int32_t surf_d);
uint32_t interp_cap_block(int kind, const void *p, size_t n);   /* deduplicated vs the previous block */
int interp_cap_surface(const InterpSurfDesc *d);                /* graph surface index (-1: failed) */
int interp_cap_first_touch(int surf, int how);                  /* 1: take a seed snapshot now */
void interp_cap_seed(int surf, uintptr_t seed);
int64_t interp_cap_vtx(const void *src, size_t n);              /* staging offset (-1: overflow) */
int64_t interp_cap_idx(const void *src, size_t n);
void interp_cap_fill(const InterpFill *f);
void interp_cap_blit(const InterpBlit *b);
void interp_cap_draw(const InterpDraw *d);

/* -- renderer backend (render.c) */
void render_cap_entry(void);                                     /* interp_submission_begin */
/* render/h3d.c, between render_draw_bind and its draw: the mesh layout (attr[].offset relative to
 * bufs[attr[].buf], disabled attributes carry their constant) and the index buffer */
void render_cap_ext_draw(int prim, uint32_t count, int u16, const void *indices,
                         const InterpVSrc *bufs, int nbufs, const InterpAttr attr[RENDER_MAX_ATTRIBS]);
int render_replay_begin(void);                                   /* 0: no GL */
int render_replay_end(void);                                     /* 0: a no-upload / no-validate violation */
uintptr_t render_replay_twin(const InterpSurfDesc *d, uintptr_t seed);
int render_replay_fill(uintptr_t twin, const InterpFill *f);
int render_replay_blit(const InterpBlit *b, const uintptr_t *twins);
int render_replay_draw(const InterpDraw *d, const uint8_t *arena, const uintptr_t *twins, unsigned vbo, unsigned ibo);
void render_replay_set_output(int screen, uintptr_t twin);       /* R.replay_disp[screen] */
int render_replay_scanout(int screen, int w, int h);            /* R.replay_disp[screen] -> replay_screen[screen] */
unsigned render_replay_screen_tex(int screen);
unsigned render_replay_disp_tex(int screen);
int render_replaying(void);
void render_replay_seed_free(uintptr_t seed);
/* frame-owned VBO / IBO: (re)specified once per seal with VAO 0 bound */
void render_replay_upload(int index_buffer, const void *data, size_t n, unsigned *buf, size_t *cap);

/* render.c debug / test accessors (interp_sandbox_test): canonical state the replay must leave alone */
void render_debug_stream_offsets(size_t *vbo_off, size_t *ibo_off);
uint64_t render_debug_pending_fills_hash(void);
void render_debug_spec_gens(uint64_t *state_gen, uint64_t *cache_gen);
RStats render_debug_stats(void);
unsigned render_debug_surface_fbo(uintptr_t addr, int depth, unsigned *tex);
unsigned render_debug_display_tex(uintptr_t mem, unsigned *fbo);
unsigned render_debug_fog_tex(int replay);
unsigned long render_debug_tex_forks(void);
unsigned render_debug_tex_gl(size_t i);
unsigned render_debug_twin_tex(uintptr_t addr, int depth);   /* the replay twin of a (non-display) surface */
