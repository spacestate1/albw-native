/* Frame interpolation, Phase 0: capture arena, versioned RTT dependency graph, retained-frame ring,
 * lock-free invalidation generations, deferred GL retirement and ALBW_INTERP_PERF telemetry.
 * See interp.h for the model; the GL side of capture and replay lives in render.c (it owns the
 * renderer state), this file never touches canonical renderer state.
 *
 * Threading: everything except interp_notify_* / interp_*_gen runs on the GL thread under the render
 * lock (render.c calls the capture hooks from its locked execution paths; interp_submission_* and
 * interp_replay_frame are GL-thread entry points). The generation counters are the only state other
 * threads touch, through __atomic builtins. */
#define _GNU_SOURCE
#include "interp.h"

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "../platform/gl.h"

/* ================================================================== GL entry points beyond gl.h
 * static (internal linkage, never in .dynsym: GitHub #82) with the GLPCS convention of platform/gl.h */

typedef struct InterpGLsync *InterpSync;
#define IGL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define IGL_ALREADY_SIGNALED 0x911A
#define IGL_CONDITION_SATISFIED 0x911C
#define IGL_TIME_ELAPSED 0x88BF
#define IGL_QUERY_RESULT 0x8866
#define IGL_QUERY_RESULT_AVAILABLE 0x8867

static InterpSync (GLPCS *igl_fence_sync)(GLenum, GLbitfield);
static GLenum (GLPCS *igl_client_wait_sync)(InterpSync, GLbitfield, uint64_t);
static void (GLPCS *igl_delete_sync)(InterpSync);
static void (GLPCS *igl_delete_vertex_arrays)(GLsizei, const GLuint *);
static void (GLPCS *igl_gen_queries)(GLsizei, GLuint *);
static void (GLPCS *igl_begin_query)(GLenum, GLuint);
static void (GLPCS *igl_end_query)(GLenum);
static void (GLPCS *igl_get_query_objectuiv)(GLuint, GLenum, GLuint *);
static void (GLPCS *igl_get_query_objectui64v)(GLuint, GLenum, uint64_t *);
static int g_igl_loaded;

static void ip_gl_load(void) {
    if (g_igl_loaded) return;
    g_igl_loaded = 1;
    igl_fence_sync = (InterpSync (GLPCS *)(GLenum, GLbitfield))SDL_GL_GetProcAddress("glFenceSync");
    igl_client_wait_sync = (GLenum (GLPCS *)(InterpSync, GLbitfield, uint64_t))SDL_GL_GetProcAddress("glClientWaitSync");
    igl_delete_sync = (void (GLPCS *)(InterpSync))SDL_GL_GetProcAddress("glDeleteSync");
    if (!igl_fence_sync || !igl_client_wait_sync || !igl_delete_sync) igl_fence_sync = NULL;
    igl_delete_vertex_arrays = (void (GLPCS *)(GLsizei, const GLuint *))SDL_GL_GetProcAddress("glDeleteVertexArrays");
    /* GL_TIME_ELAPSED: desktop GL 3.3 (ARB_timer_query in core); OpenGL ES has it only as an extension */
    if (!g_gl_es) {
        igl_gen_queries = (void (GLPCS *)(GLsizei, GLuint *))SDL_GL_GetProcAddress("glGenQueries");
        igl_begin_query = (void (GLPCS *)(GLenum, GLuint))SDL_GL_GetProcAddress("glBeginQuery");
        igl_end_query = (void (GLPCS *)(GLenum))SDL_GL_GetProcAddress("glEndQuery");
        igl_get_query_objectuiv = (void (GLPCS *)(GLuint, GLenum, GLuint *))SDL_GL_GetProcAddress("glGetQueryObjectuiv");
        igl_get_query_objectui64v = (void (GLPCS *)(GLuint, GLenum, uint64_t *))SDL_GL_GetProcAddress("glGetQueryObjectui64v");
        if (!igl_gen_queries || !igl_begin_query || !igl_end_query || !igl_get_query_objectuiv || !igl_get_query_objectui64v)
            igl_gen_queries = NULL;
    }
}

static InterpSync ip_fence_now(void) {
    ip_gl_load();
    return igl_fence_sync ? igl_fence_sync(IGL_SYNC_GPU_COMMANDS_COMPLETE, 0) : NULL;
}
static bool ip_fence_done(InterpSync s) {
    if (!s || !igl_client_wait_sync) return true;
    GLenum r = igl_client_wait_sync(s, 0, 0);
    return r == IGL_ALREADY_SIGNALED || r == IGL_CONDITION_SATISFIED;
}

/* ================================================================== configuration */

static int g_enabled = -1;     /* -1: ALBW_INTERP not read yet */
static int g_perf_on = -1;
static int g_seed_on = 1;
static size_t g_arena_max, g_stage_max;

static void ip_cfg_load(void) {
    if (g_enabled >= 0) return;
    const char *e = getenv("ALBW_INTERP");
    g_enabled = e && *e && strcmp(e, "0") != 0;
    e = getenv("ALBW_INTERP_PERF");
    g_perf_on = e && *e && strcmp(e, "0") != 0;
    e = getenv("ALBW_INTERP_SEED");
    if (e && !strcmp(e, "0")) g_seed_on = 0;
    e = getenv("ALBW_INTERP_ARENA_MB");
    long mb = e ? atol(e) : 0;
    if (mb < 4 || mb > 1024) mb = 64;
    g_arena_max = (size_t)mb << 20;
    g_stage_max = (size_t)mb << 20;
}

void interp_set_enabled(int on) { ip_cfg_load(); g_enabled = on != 0; }
int interp_enabled(void) { ip_cfg_load(); return g_enabled; }
int interp_perf_enabled(void) { ip_cfg_load(); return g_perf_on; }
void interp_debug_set_seeding(int on) { ip_cfg_load(); g_seed_on = on != 0; }

static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) { fprintf(stderr, "interp: out of memory\n"); abort(); }
    return q;
}

static const char *const FB_NAME[INTERP_FB_COUNT] = {
    "none", "disabled", "no-frame", "alpha", "cfg-gen", "inval-gen", "no-output", "uncaptured-dep",
    "uncaptured-draw", "overflow", "missing-resource", "reentrant", "no-gl",
};
const char *interp_fallback_name(InterpFallback why) {
    return (unsigned)why < INTERP_FB_COUNT ? FB_NAME[why] : "?";
}

/* ================================================================== generations (lock-free) */

static uint32_t g_interp_inval_gen = 1;
static uint32_t g_interp_cfg_gen = 1;

void interp_notify_inval(void) { __atomic_fetch_add(&g_interp_inval_gen, 1, __ATOMIC_RELEASE); }
void interp_notify_cfg_change(void) { __atomic_fetch_add(&g_interp_cfg_gen, 1, __ATOMIC_RELEASE); }
uint32_t interp_inval_gen(void) { return __atomic_load_n(&g_interp_inval_gen, __ATOMIC_ACQUIRE); }
uint32_t interp_cfg_gen(void) { return __atomic_load_n(&g_interp_cfg_gen, __ATOMIC_ACQUIRE); }

/* ================================================================== frames */

enum { REC_ENTRY = 1, REC_CHUNK, REC_OP, REC_BLOCK, REC_DRAW, REC_FILL, REC_BLIT };
typedef struct { uint16_t type, kind; uint32_t len; } RecHdr;   /* payload follows, 8-aligned */

typedef struct { int32_t surf; uint32_t ver; uint8_t load; } NodeW;
typedef struct { int32_t surf; uint32_t ver; } NodeR;
typedef struct {
    uint8_t type;           /* REC_DRAW / REC_FILL / REC_BLIT */
    uint8_t nw, nr, keep;
    uint32_t rec;           /* payload offset in the arena */
    NodeW w[2];
    NodeR r[4];
} Node;

typedef struct {
    InterpSurfDesc d;
    uint32_t ver;           /* current version while capturing (0 = from before the capture) */
    uint8_t touched, need0, used, pad;
    uintptr_t seed;         /* render.c snapshot of version 0 (0 none) */
    uint32_t need_base;     /* closure scratch */
} Surf;

enum { FR_EMPTY = 0, FR_BUILDING, FR_SEALED };

typedef struct {
    int state;
    uint32_t submission_id, cfg_gen, inval_gen;
    int eligible, failed;
    InterpFallback why;
    uint8_t *arena; size_t alen, acap;
    uint8_t *vst; size_t vlen, vcap;
    uint8_t *ist; size_t ilen, icap;
    unsigned vbo, ibo; size_t vbo_cap, ibo_cap;
    Node *node; uint32_t nnode, capnode;
    Surf *surf; uint32_t nsurf, capsurf;
    uint32_t *tref; uint32_t ntref, captref;   /* open-addressing set of GL texture names */
    uint32_t last_blk[INTERP_BLK_COUNT];
    int32_t out_node, out_surf;
    uint32_t draws, kept, kept_draws, seeds_needed, ops;
    uint64_t t_begin;
} Frame;

static Frame g_fr[3];
static int g_curr = -1, g_prev = -1, g_build = -1;
static int g_cap_on;        /* a submission is open (g_build) */
static int g_replaying;
static unsigned g_out_tex;  /* replay_screen[0] after the last successful replay */
static void (*g_node_hook)(int node);
void interp_debug_set_node_hook(void (*fn)(int node)) { g_node_hook = fn; }

static InterpPerf g_perf;
static uint64_t ip_now_ns(void) { return SDL_GetTicksNS(); }

static void ip_tref_add(Frame *f, uint32_t tex) {
    if (!tex) return;
    if ((f->ntref + 1) * 2 > f->captref) {
        uint32_t ncap = f->captref ? f->captref * 2 : 256, *old = f->tref, ocap = f->captref;
        f->tref = calloc(ncap, sizeof *f->tref);
        if (!f->tref) abort();
        f->captref = ncap;
        f->ntref = 0;
        for (uint32_t i = 0; i < ocap; i++) if (old[i]) ip_tref_add(f, old[i]);
        free(old);
    }
    uint32_t m = f->captref - 1;
    for (uint32_t i = (tex * 2654435761u) & m;; i = (i + 1) & m) {
        if (f->tref[i] == tex) return;
        if (!f->tref[i]) { f->tref[i] = tex; f->ntref++; return; }
    }
}
static bool ip_tref_has(const Frame *f, uint32_t tex) {
    if (!f->captref || !tex) return false;
    uint32_t m = f->captref - 1;
    for (uint32_t i = (tex * 2654435761u) & m;; i = (i + 1) & m) {
        if (f->tref[i] == tex) return true;
        if (!f->tref[i]) return false;
    }
}

/* forget a frame's contents (keeps its allocations and GL buffers for reuse) */
static void ip_frame_clear(Frame *f) {
    for (uint32_t i = 0; i < f->nsurf; i++)
        if (f->surf[i].seed) { render_replay_seed_free(f->surf[i].seed); f->surf[i].seed = 0; }
    f->state = FR_EMPTY;
    f->alen = 8;   /* offset 0 is never a record ("none") */
    f->vlen = f->ilen = 0;
    f->nnode = f->nsurf = 0;
    if (f->tref) memset(f->tref, 0, f->captref * sizeof *f->tref);
    f->ntref = 0;
    memset(f->last_blk, 0, sizeof f->last_blk);
    f->eligible = f->failed = 0;
    f->why = INTERP_FB_NONE;
    f->out_node = f->out_surf = -1;
    f->draws = f->kept = f->kept_draws = f->seeds_needed = f->ops = 0;
}

static Frame *ip_building(void) { return g_cap_on && g_build >= 0 ? &g_fr[g_build] : NULL; }

/* ================================================================== retirement queue */

enum { RET_TEX = 1, RET_BUF, RET_VAO, RET_FBO };
typedef struct { uint8_t kind; unsigned name; InterpSync fence; } Retired;
static Retired *g_ret; static size_t g_nret, g_capret;

static void ip_retire(int kind, unsigned name) {
    if (!name) return;
    if (g_nret == g_capret) { g_capret = g_capret ? g_capret * 2 : 64; g_ret = xrealloc(g_ret, g_capret * sizeof *g_ret); }
    /* the GPU may still read it from commands issued so far */
    g_ret[g_nret++] = (Retired){(uint8_t)kind, name, ip_fence_now()};
    if (kind == RET_TEX) g_perf.tex_retired++;
}
void interp_retire_texture(unsigned tex) { ip_retire(RET_TEX, tex); }
void interp_retire_buffer(unsigned buf) { ip_retire(RET_BUF, buf); }
void interp_retire_vao(unsigned vao) { ip_retire(RET_VAO, vao); }
void interp_retire_fbo(unsigned fbo) { ip_retire(RET_FBO, fbo); }
size_t interp_retire_pending(void) { return g_nret; }

int interp_active_texture_referenced(unsigned tex) {
    if (!tex) return 0;
    for (int i = 0; i < 3; i++)
        if (g_fr[i].state != FR_EMPTY && ip_tref_has(&g_fr[i], tex)) return 1;
    return 0;
}

static void ip_retire_process(void) {
    size_t k = 0;
    for (size_t i = 0; i < g_nret; i++) {
        Retired *r = &g_ret[i];
        if ((r->kind == RET_TEX && interp_active_texture_referenced(r->name)) || !ip_fence_done(r->fence)) {
            g_ret[k++] = *r;
            g_perf.retire_deferred++;
            continue;
        }
        if (r->fence && igl_delete_sync) igl_delete_sync(r->fence);
        GLuint n = r->name;
        switch (r->kind) {
        case RET_TEX: glDeleteTextures(1, &n); g_perf.tex_deleted++; break;
        case RET_BUF: glDeleteBuffers(1, &n); break;
        case RET_VAO: if (igl_delete_vertex_arrays) igl_delete_vertex_arrays(1, &n); break;
        case RET_FBO: glDeleteFramebuffers(1, &n); break;
        default: break;
        }
    }
    g_nret = k;
}

/* ================================================================== capture */

int interp_capturing(void) {
    Frame *f = ip_building();
    return f && !f->failed;
}

void interp_cap_fail(InterpFallback why) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    f->failed = 1;
    f->why = why;
}

static size_t ip_align8(size_t n) { return (n + 7) & ~(size_t)7; }

/* append a record; returns its payload offset (0: overflow, the frame is failed) */
static uint32_t ip_arena_put(Frame *f, uint16_t type, uint16_t kind, const void *p, size_t n) {
    size_t at = ip_align8(f->alen), need = at + sizeof(RecHdr) + ip_align8(n);
    if (need > g_arena_max || need > 0xFFFFFFF0u) { interp_cap_fail(INTERP_FB_OVERFLOW); return 0; }
    if (need > f->acap) {
        size_t c = f->acap ? f->acap : 65536;
        while (c < need) c *= 2;
        f->arena = xrealloc(f->arena, c);
        f->acap = c;
    }
    RecHdr h = {type, kind, (uint32_t)n};
    memcpy(f->arena + at, &h, sizeof h);
    if (n) memcpy(f->arena + at + sizeof h, p, n);
    if (ip_align8(n) > n) memset(f->arena + at + sizeof h + n, 0, ip_align8(n) - n);
    f->alen = need;
    return (uint32_t)(at + sizeof h);
}
static const RecHdr *ip_rec_hdr(const Frame *f, uint32_t off) { return (const RecHdr *)(const void *)(f->arena + off - sizeof(RecHdr)); }

void interp_cap_chunk(uintptr_t addr, uint32_t size) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    struct { uint64_t addr; uint32_t size, pad; } c = {(uint64_t)addr, size, 0};
    ip_arena_put(f, REC_CHUNK, 0, &c, sizeof c);
}

void interp_cap_op(const ROp *op, size_t len) {
    Frame *f = ip_building();
    if (!f || f->failed || !op) return;
    if (len > sizeof *op) len = sizeof *op;
    if (ip_arena_put(f, REC_OP, op->type, op, len)) f->ops++;
}

void interp_cap_entry(const void *state, size_t n, int32_t surf_c, int32_t surf_d) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    uint8_t *tmp = xrealloc(NULL, n + 8);
    memcpy(tmp, &surf_c, 4);
    memcpy(tmp + 4, &surf_d, 4);
    memcpy(tmp + 8, state, n);
    ip_arena_put(f, REC_ENTRY, 0, tmp, n + 8);
    free(tmp);
}

uint32_t interp_cap_block(int kind, const void *p, size_t n) {
    Frame *f = ip_building();
    if (!f || f->failed || kind < 0 || kind >= INTERP_BLK_COUNT) return 0;
    uint32_t last = f->last_blk[kind];
    if (last && ip_rec_hdr(f, last)->len == n && !memcmp(f->arena + last, p, n)) return last;
    uint32_t off = ip_arena_put(f, REC_BLOCK, (uint16_t)kind, p, n);
    if (off) f->last_blk[kind] = off;
    return off;
}

int interp_cap_surface(const InterpSurfDesc *d) {
    Frame *f = ip_building();
    if (!f || f->failed) return -1;
    for (uint32_t i = f->nsurf; i-- > 0;) {
        const InterpSurfDesc *e = &f->surf[i].d;
        if (e->key == d->key && e->addr == d->addr && e->w == d->w && e->h == d->h && e->ph == d->ph &&
            e->fmt == d->fmt && e->depth == d->depth && e->display == d->display && e->scale == d->scale)
            return (int)i;
    }
    if (f->nsurf == f->capsurf) {
        f->capsurf = f->capsurf ? f->capsurf * 2 : 32;
        f->surf = xrealloc(f->surf, f->capsurf * sizeof *f->surf);
    }
    Surf *s = &f->surf[f->nsurf];
    memset(s, 0, sizeof *s);
    s->d = *d;
    return (int)f->nsurf++;
}

int interp_cap_first_touch(int surf, int how) {
    Frame *f = ip_building();
    if (!f || f->failed || surf < 0 || (uint32_t)surf >= f->nsurf) return 0;
    Surf *s = &f->surf[surf];
    if (s->touched) return 0;
    s->touched = 1;
    return s->ver == 0 && how != INTERP_TOUCH_FULL && g_seed_on;
}

void interp_cap_seed(int surf, uintptr_t seed) {
    Frame *f = ip_building();
    if (!f || surf < 0 || (uint32_t)surf >= f->nsurf) { if (seed) render_replay_seed_free(seed); return; }
    Surf *s = &f->surf[surf];
    if (s->seed) render_replay_seed_free(s->seed);
    s->seed = seed;
    g_perf.seeds_taken++;
}

static int64_t ip_stage_put(Frame *f, uint8_t **buf, size_t *len, size_t *cap, const void *src, size_t n) {
    if (!f || f->failed) return -1;
    size_t at = (*len + 15) & ~(size_t)15;
    if (at + n > g_stage_max || at + n > 0x7FFFFFF0u) { interp_cap_fail(INTERP_FB_OVERFLOW); return -1; }
    if (at + n > *cap) {
        size_t c = *cap ? *cap : 1u << 20;
        while (c < at + n) c *= 2;
        *buf = xrealloc(*buf, c);
        *cap = c;
    }
    if (at > *len) memset(*buf + *len, 0, at - *len);
    if (n) memcpy(*buf + at, src, n);
    *len = at + n;
    return (int64_t)at;
}
int64_t interp_cap_vtx(const void *src, size_t n) {
    Frame *f = ip_building();
    return f ? ip_stage_put(f, &f->vst, &f->vlen, &f->vcap, src, n) : -1;
}
int64_t interp_cap_idx(const void *src, size_t n) {
    Frame *f = ip_building();
    return f ? ip_stage_put(f, &f->ist, &f->ilen, &f->icap, src, n) : -1;
}

static Node *ip_node_new(Frame *f, uint8_t type, uint32_t rec) {
    if (f->nnode == f->capnode) {
        f->capnode = f->capnode ? f->capnode * 2 : 1024;
        f->node = xrealloc(f->node, f->capnode * sizeof *f->node);
    }
    Node *n = &f->node[f->nnode++];
    memset(n, 0, sizeof *n);
    n->type = type;
    n->rec = rec;
    return n;
}
static bool ip_surf_ok(const Frame *f, int32_t s) { return s >= 0 && (uint32_t)s < f->nsurf; }
static void ip_node_read(Frame *f, Node *n, int32_t s) {
    if (!ip_surf_ok(f, s) || n->nr >= 4) return;
    n->r[n->nr++] = (NodeR){s, f->surf[s].ver};
}
static void ip_node_write(Frame *f, Node *n, int32_t s, int load) {
    if (!ip_surf_ok(f, s) || n->nw >= 2) return;
    f->surf[s].ver++;
    n->w[n->nw++] = (NodeW){s, f->surf[s].ver, (uint8_t)(load != 0)};
}

void interp_cap_fill(const InterpFill *fl) {
    Frame *f = ip_building();
    if (!f || f->failed || !ip_surf_ok(f, fl->surf)) return;
    uint32_t off = ip_arena_put(f, REC_FILL, 0, fl, sizeof *fl);
    if (!off) return;
    Node *n = ip_node_new(f, REC_FILL, off);
    ip_node_write(f, n, fl->surf, 0);   /* whole-surface clear: no load */
}

void interp_cap_blit(const InterpBlit *b) {
    Frame *f = ip_building();
    if (!f || f->failed || !ip_surf_ok(f, b->src) || !ip_surf_ok(f, b->dst)) return;
    uint32_t off = ip_arena_put(f, REC_BLIT, b->kind, b, sizeof *b);
    if (!off) return;
    Node *n = ip_node_new(f, REC_BLIT, off);
    ip_node_read(f, n, b->src);
    ip_node_write(f, n, b->dst, !b->full_dst);
    if (b->post_clear) ip_node_write(f, n, b->src, 1);   /* scissor clear of the copied rows */
}

void interp_cap_draw(const InterpDraw *d) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    uint32_t off = ip_arena_put(f, REC_DRAW, (uint16_t)d->kind, d, sizeof *d);
    if (!off) return;
    Node *n = ip_node_new(f, REC_DRAW, off);
    for (int i = 0; i < 3; i++) {
        const InterpUnit *u = &d->unit[i];
        if (u->mode == INTERP_UNIT_RTT) ip_node_read(f, n, u->surf);
        else if (u->mode == INTERP_UNIT_TEX2D || u->mode == INTERP_UNIT_CUBE) ip_tref_add(f, u->tex);
    }
    /* a draw blends / tests against what the attachment held: load */
    if (ip_surf_ok(f, d->surf_c)) ip_node_write(f, n, d->surf_c, 1);
    if (ip_surf_ok(f, d->surf_d)) ip_node_write(f, n, d->surf_d, 1);
    f->draws++;
    g_perf.draws_captured++;
}

/* ================================================================== submissions */

static void ip_perf_fallback(InterpFallback why) {
    if ((unsigned)why < INTERP_FB_COUNT) g_perf.fallback[why]++;
}

void interp_submission_abort(void) {
    if (!g_cap_on) return;
    g_cap_on = 0;
    if (g_build >= 0) ip_frame_clear(&g_fr[g_build]);
    g_build = -1;
    g_perf.aborted++;
}

void interp_submission_begin(uint32_t submission_id) {
    ip_cfg_load();
    if (!g_enabled || g_replaying) return;
    if (g_cap_on) interp_submission_abort();
    int b = 0;
    while (b == g_curr || b == g_prev) b++;
    Frame *f = &g_fr[b];
    ip_frame_clear(f);
    f->state = FR_BUILDING;
    f->submission_id = submission_id;
    f->cfg_gen = interp_cfg_gen();
    f->inval_gen = interp_inval_gen();
    f->t_begin = ip_now_ns();
    g_build = b;
    g_cap_on = 1;
    g_perf.submissions++;
    render_cap_entry();   /* inherited targets and logical state */
}

/* exact dependency closure of the top output (see interp.h) */
static void ip_closure(Frame *f, uintptr_t top_display) {
    f->out_node = -1;
    for (uint32_t i = f->nnode; i-- > 0;) {
        const Node *n = &f->node[i];
        if (n->type != REC_BLIT || !n->nw) continue;
        const Surf *s = &f->surf[n->w[0].surf];
        if (s->d.display && s->d.addr == top_display) { f->out_node = (int32_t)i; f->out_surf = n->w[0].surf; break; }
    }
    if (f->out_node < 0) { f->eligible = 0; f->why = INTERP_FB_NO_OUTPUT; return; }
    /* needed (surface, version) bitmap: versions 0 .. surf.ver of every surface */
    uint32_t total = 0;
    for (uint32_t i = 0; i < f->nsurf; i++) { f->surf[i].need_base = total; total += f->surf[i].ver + 1; f->surf[i].used = 0; }
    uint8_t *need = calloc(total ? total : 1, 1);
    if (!need) abort();
#define NEED(s, v) need[f->surf[s].need_base + (v)]
    for (uint32_t i = 0; i < f->nnode; i++) f->node[i].keep = 0;
    for (int32_t i = f->out_node; i >= 0; i--) {
        Node *n = &f->node[i];
        bool keep = i == f->out_node;
        for (int k = 0; k < n->nw && !keep; k++) keep = NEED(n->w[k].surf, n->w[k].ver) != 0;
        if (!keep) continue;
        n->keep = 1;
        for (int k = 0; k < n->nw; k++) {
            f->surf[n->w[k].surf].used = 1;
            if (n->w[k].load) NEED(n->w[k].surf, n->w[k].ver - 1) = 1;
        }
        for (int k = 0; k < n->nr; k++) {
            f->surf[n->r[k].surf].used = 1;
            NEED(n->r[k].surf, n->r[k].ver) = 1;
        }
    }
    f->eligible = 1;
    for (uint32_t s = 0; s < f->nsurf; s++) {
        Surf *sf = &f->surf[s];
        sf->need0 = NEED(s, 0) && sf->used;
        if (!sf->need0) continue;
        if (sf->seed) { f->seeds_needed++; continue; }
        f->eligible = 0;
        f->why = INTERP_FB_UNCAPTURED_DEP;
    }
#undef NEED
    free(need);
    for (uint32_t i = 0; i < f->nnode; i++) {
        if (f->node[i].keep) { f->kept++; if (f->node[i].type == REC_DRAW) f->kept_draws++; }
    }
}

int interp_submission_seal(uintptr_t top_display) {
    Frame *f = ip_building();
    if (!f) return 0;
    uint64_t t0 = ip_now_ns();
    g_cap_on = 0;
    g_perf.submit_ns += t0 - f->t_begin;
    if (t0 - f->t_begin > g_perf.submit_ns_max) g_perf.submit_ns_max = t0 - f->t_begin;
    if (f->failed) {
        f->eligible = 0;
    } else if (interp_cfg_gen() != f->cfg_gen) {
        f->eligible = 0; f->why = INTERP_FB_CFG_GEN;
    } else if (interp_inval_gen() != f->inval_gen) {
        f->eligible = 0; f->why = INTERP_FB_INVAL_GEN;   /* invalidated while it was captured */
    } else {
        ip_closure(f, top_display);
    }
    if (f->eligible) {
        render_replay_upload(0, f->vst, f->vlen, &f->vbo, &f->vbo_cap);
        render_replay_upload(1, f->ist, f->ilen, &f->ibo, &f->ibo_cap);
        g_perf.eligible++;
        g_perf.nodes_kept += f->kept;
        g_perf.nodes_pruned += f->nnode - f->kept;
    } else {
        ip_perf_fallback(f->why);
    }
    f->state = FR_SEALED;
    if (f->alen > g_perf.arena_bytes_max) g_perf.arena_bytes_max = f->alen;
    if (f->vlen > g_perf.vtx_bytes_max) g_perf.vtx_bytes_max = f->vlen;
    if (f->ilen > g_perf.idx_bytes_max) g_perf.idx_bytes_max = f->ilen;
    /* rotate: the old previous frame is dropped (its texture references released) */
    if (g_prev >= 0) ip_frame_clear(&g_fr[g_prev]);
    g_prev = g_curr;
    g_curr = g_build;
    g_build = -1;
    g_perf.sealed++;
    ip_retire_process();
    uint64_t t1 = ip_now_ns();
    g_perf.seal_ns += t1 - t0;
    if (t1 - t0 > g_perf.seal_ns_max) g_perf.seal_ns_max = t1 - t0;
    return f->eligible;
}

void interp_reset(void) {
    interp_submission_abort();
    for (int i = 0; i < 3; i++) {
        Frame *f = &g_fr[i];
        ip_frame_clear(f);
        ip_retire(RET_BUF, f->vbo);
        ip_retire(RET_BUF, f->ibo);
        f->vbo = f->ibo = 0;
        f->vbo_cap = f->ibo_cap = 0;
    }
    g_curr = g_prev = g_build = -1;
    g_out_tex = 0;
    ip_retire_process();
}

/* ================================================================== replay */

static uintptr_t *g_twins; static size_t g_captwins;
static GLuint g_tq[2]; static int g_tq_pending[2], g_tq_next;

static void ip_gpu_timer_poll(void) {
    if (!igl_gen_queries) return;
    for (int i = 0; i < 2; i++) {
        if (!g_tq_pending[i]) continue;
        GLuint avail = 0;
        igl_get_query_objectuiv(g_tq[i], IGL_QUERY_RESULT_AVAILABLE, &avail);
        if (!avail) continue;
        uint64_t ns = 0;
        igl_get_query_objectui64v(g_tq[i], IGL_QUERY_RESULT, &ns);
        g_perf.gpu_ns += ns;
        g_perf.gpu_samples++;
        g_tq_pending[i] = 0;
    }
}

static InterpStatus ip_replay_fail(InterpFallback r, InterpFallback *why) {
    g_perf.fallbacks++;
    ip_perf_fallback(r);
    g_out_tex = 0;
    if (why) *why = r;
    return INTERP_CANONICAL;
}

static InterpFallback ip_gens_check(const Frame *f) {
    if (interp_cfg_gen() != f->cfg_gen) return INTERP_FB_CFG_GEN;
    if (interp_inval_gen() != f->inval_gen) return INTERP_FB_INVAL_GEN;
    return INTERP_FB_NONE;
}

InterpStatus interp_replay_frame(float alpha, int out_w, int out_h, InterpFallback *why) {
    ip_cfg_load();
    uint64_t t0 = ip_now_ns();
    g_perf.replays++;
    if (why) *why = INTERP_FB_NONE;
    if (!g_enabled) return ip_replay_fail(INTERP_FB_DISABLED, why);
    if (g_replaying || g_cap_on) return ip_replay_fail(INTERP_FB_REENTRANT, why);
    if (!(alpha == 1.0f)) return ip_replay_fail(INTERP_FB_ALPHA, why);
    Frame *f = g_curr >= 0 ? &g_fr[g_curr] : NULL;
    if (!f || f->state != FR_SEALED) return ip_replay_fail(INTERP_FB_NO_FRAME, why);
    if (!f->eligible) return ip_replay_fail(f->why ? f->why : INTERP_FB_NO_FRAME, why);
    InterpFallback g = ip_gens_check(f);
    if (g) return ip_replay_fail(g, why);
    if (!render_replay_begin()) return ip_replay_fail(INTERP_FB_NO_GL, why);
    g_replaying = 1;
    ip_gl_load();
    ip_gpu_timer_poll();
    int tq = -1;
    if (igl_gen_queries && !g_tq_pending[g_tq_next]) {
        if (!g_tq[g_tq_next]) igl_gen_queries(1, &g_tq[g_tq_next]);
        tq = g_tq_next;
        igl_begin_query(IGL_TIME_ELAPSED, g_tq[tq]);
    }
    InterpFallback r = INTERP_FB_NONE;
    if (f->nsurf > g_captwins) { g_captwins = f->nsurf * 2; g_twins = xrealloc(g_twins, g_captwins * sizeof *g_twins); }
    for (uint32_t s = 0; s < f->nsurf && !r; s++) {
        g_twins[s] = 0;
        if (!f->surf[s].used) continue;
        g_twins[s] = render_replay_twin(&f->surf[s].d, f->surf[s].need0 ? f->surf[s].seed : 0);
        if (!g_twins[s]) r = INTERP_FB_MISSING_RESOURCE;
    }
    uint32_t draws = 0;
    for (uint32_t i = 0; i < f->nnode && !r; i++) {
        const Node *n = &f->node[i];
        if (!n->keep) continue;
        /* validated before every node: an invalidation mid-frame drops the WHOLE replay */
        if (g_node_hook) g_node_hook((int)i);
        if ((r = ip_gens_check(f)) != INTERP_FB_NONE) break;
        int ok = 0;
        switch (n->type) {
        case REC_DRAW: {
            InterpDraw d;
            memcpy(&d, f->arena + n->rec, sizeof d);
            ok = render_replay_draw(&d, f->arena, g_twins, f->vbo, f->ibo);
            draws++;
            break;
        }
        case REC_FILL: {
            InterpFill fl;
            memcpy(&fl, f->arena + n->rec, sizeof fl);
            ok = render_replay_fill(g_twins[fl.surf], &fl);
            break;
        }
        case REC_BLIT: {
            InterpBlit b;
            memcpy(&b, f->arena + n->rec, sizeof b);
            ok = render_replay_blit(&b, g_twins);
            break;
        }
        default: break;
        }
        if (!ok) r = INTERP_FB_MISSING_RESOURCE;
    }
    if (!r) {
        render_replay_set_output(0, g_twins[f->out_surf]);
        if (out_w > 0 && out_h > 0 && !render_replay_scanout(0, out_w, out_h)) r = INTERP_FB_MISSING_RESOURCE;
    }
    if (tq >= 0) {
        igl_end_query(IGL_TIME_ELAPSED);
        g_tq_pending[tq] = 1;
        g_tq_next ^= 1;
    }
    if (!render_replay_end() && !r) r = INTERP_FB_MISSING_RESOURCE;
    g_replaying = 0;
    uint64_t dt = ip_now_ns() - t0;
    g_perf.replay_ns += dt;
    if (dt > g_perf.replay_ns_max) g_perf.replay_ns_max = dt;
    if (r) return ip_replay_fail(r, why);
    g_out_tex = out_w > 0 && out_h > 0 ? render_replay_screen_tex(0) : 0;
    g_perf.replayed++;
    g_perf.draws_replayed += draws;
    return INTERP_REPLAYED;
}

unsigned interp_replay_output_tex(void) { return g_out_tex; }

/* ================================================================== maintenance / telemetry */

void interp_frame_maintenance(void) {
    if (g_nret) ip_retire_process();
    if (g_enabled > 0) ip_gpu_timer_poll();
    if (g_perf_on > 0) {
        static uint32_t n;
        if (++n % 600 == 0) interp_perf_report(stderr);
    }
}

void interp_perf_get(InterpPerf *out) { if (out) *out = g_perf; }
void interp_perf_reset(void) { memset(&g_perf, 0, sizeof g_perf); }

void interp_perf_report(FILE *fp) {
    if (!fp) return;
    const InterpPerf *p = &g_perf;
    double sub = p->sealed ? (double)p->submit_ns / (double)p->sealed / 1e6 : 0.0;
    double seal = p->sealed ? (double)p->seal_ns / (double)p->sealed / 1e6 : 0.0;
    double rep = p->replays ? (double)p->replay_ns / (double)p->replays / 1e6 : 0.0;
    double gpu = p->gpu_samples ? (double)p->gpu_ns / (double)p->gpu_samples / 1e6 : -1.0;
    fprintf(fp, "interp-perf: submissions %llu sealed %llu eligible %llu aborted %llu | replays %llu ok %llu fallback %llu |"
            " submit %.3f ms (max %.3f) seal %.3f ms (max %.3f) replay %.3f ms (max %.3f) gpu %.3f ms |"
            " draws %llu/%llu nodes kept %llu pruned %llu | arena %llu KiB vtx %llu KiB idx %llu KiB | seeds %llu"
            " tex retired %llu deleted %llu deferred %llu\n",
            (unsigned long long)p->submissions, (unsigned long long)p->sealed, (unsigned long long)p->eligible,
            (unsigned long long)p->aborted, (unsigned long long)p->replays, (unsigned long long)p->replayed,
            (unsigned long long)p->fallbacks, sub, (double)p->submit_ns_max / 1e6, seal, (double)p->seal_ns_max / 1e6,
            rep, (double)p->replay_ns_max / 1e6, gpu, (unsigned long long)p->draws_replayed,
            (unsigned long long)p->draws_captured, (unsigned long long)p->nodes_kept, (unsigned long long)p->nodes_pruned,
            (unsigned long long)(p->arena_bytes_max >> 10), (unsigned long long)(p->vtx_bytes_max >> 10),
            (unsigned long long)(p->idx_bytes_max >> 10), (unsigned long long)p->seeds_taken,
            (unsigned long long)p->tex_retired, (unsigned long long)p->tex_deleted, (unsigned long long)p->retire_deferred);
    fprintf(fp, "interp-perf: fallback reasons:");
    for (int i = 1; i < INTERP_FB_COUNT; i++)
        if (p->fallback[i]) fprintf(fp, " %s %llu", FB_NAME[i], (unsigned long long)p->fallback[i]);
    fputc('\n', fp);
}

int interp_debug_frame_info(int which, InterpFrameInfo *out) {
    int idx = which == 0 ? g_curr : which == 1 ? g_prev : g_build;
    memset(out, 0, sizeof *out);
    if (idx < 0 || g_fr[idx].state == FR_EMPTY) return 0;
    const Frame *f = &g_fr[idx];
    out->valid = 1;
    out->sealed = f->state == FR_SEALED;
    out->eligible = f->eligible;
    out->why = f->why;
    out->submission_id = f->submission_id;
    out->cfg_gen = f->cfg_gen;
    out->inval_gen = f->inval_gen;
    out->nodes = f->nnode;
    out->kept = f->kept;
    out->draws = f->draws;
    out->kept_draws = f->kept_draws;
    out->surfaces = f->nsurf;
    out->seeds_needed = f->seeds_needed;
    out->texrefs = f->ntref;
    out->ops = f->ops;
    out->arena_bytes = f->alen;
    out->vtx_bytes = f->vlen;
    out->idx_bytes = f->ilen;
    return 1;
}
