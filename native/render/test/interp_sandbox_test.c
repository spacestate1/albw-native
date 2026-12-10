/* Headless sandbox-leak gate for the frame-interpolation replay (render/interp.c, render.c render_replay_*):
 * frame A is captured, B replays it (identity, alpha 1), C is the next canonical frame.
 *
 * The mock GL is a small symbolic rasteriser: every texture / renderbuffer-like attachment has a content value
 * (real bytes for uploads, a hash of what was written for render targets), every draw has a digest of what it
 * would read (program + its uniform values, fixed-function state, bound textures' contents + parameters, the
 * vertices / indices it fetches through the bound VAO), and a blit / clear / draw updates its destination
 * content from those. GL object names never enter a content value, so runs that allocate different names
 * (B makes twins) still compare equal when they rendered the same thing.
 *
 *   1. B never writes (draw / clear / blit / upload) an object that exists outside the replay: live
 *      attachments are never writable in B; B draws only into twins, and its twin of the top display ends with
 *      exactly the canonical frame A's display content.
 *   2. B's fog / fragment-lighting LUTs and its presentation target are dedicated objects; every canonical
 *      texture (screens, surfaces, LUTs) has the same content after B as before.
 *   3. R.vbo_off / R.ibo_off, R.st, the deferred fills and the spec generations are unperturbed by B, and frame
 *      C after B is identical (every draw digest, every surface / display content) to C without B (fork).
 *   4. the exact closure prunes the bottom-screen-only pass; without seeding, a frame reading attachments from
 *      before the capture is rejected (UNCAPTURED_DEP); with seeding it replays exactly.
 *   5. invalidation / configuration generation bumps from another thread - during the capture, after the seal,
 *      in the middle of the replay - make the whole frame fall back (nothing partial is presented).
 *   6. a texture object a retained frame samples is never re-specified (tex_upload / tp_drain fork a new one);
 *      the old one is deleted only when no retained frame names it and its fence signalled.
 *   7. ALBW_INTERP_PERF=1 telemetry counters.
 */
#define _GNU_SOURCE
#include "../render.h"
#include "../texpack.h"
#include "../fraglight.h"
#include "../interp.h"
#include "../../platform/gl.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_failures;
#define CHECK(cond)                                                                           \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failures++;                                                                     \
        }                                                                                     \
    } while (0)

/* ================================================================== hashing */

static uint64_t h_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h *= 0xFF51AFD7ED558CCDull;
    return h ^ (h >> 29);
}
static uint64_t h_bytes(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t f = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) f = (f ^ b[i]) * 0x100000001b3ull;
    return h_mix(h_mix(h, f), n);
}
static uint64_t h_f(uint64_t h, float f) { uint32_t u; memcpy(&u, &f, 4); return h_mix(h, u); }

/* ================================================================== mock GL objects */

#define MAXN 65536
typedef struct {
    int alive, replay;       /* created while render_replaying() */
    int w, h;
    uint8_t *px; size_t pxn; /* real level-0 bytes (uploads), else NULL */
    uint64_t sym;            /* symbolic content when px == NULL */
    uint64_t mip;            /* other levels / faces */
    uint64_t par[12];        /* sampler parameters by slot */
    int deleted;
} MTex;
typedef struct { int alive, replay; GLuint color, depth; } MFbo;
typedef struct { int alive, replay; uint8_t *b; size_t n; } MBuf;
typedef struct {
    int en[16]; GLuint buf[16]; size_t off[16]; GLsizei stride[16]; GLint cnt[16]; GLenum type[16];
    GLuint ebo;
} MVao;
typedef struct { uint64_t u[32]; int set[32]; GLint fog0; } MProg;

static MTex *g_tex;
static MFbo *g_fbo;
static MBuf *g_buf;
static MVao *g_vao;
static MProg *g_prog;    /* by program id - 50000 */
static GLuint g_next_id = 10, g_next_prog = 50000;
static int g_fence_signaled = 1;
static unsigned g_fences;

static struct {
    GLuint draw_fbo, read_fbo, prog, vao, array_buf;
    int unit;
    GLuint t2d[8], tcube[8];
    float ga[16][4];
    int cap_blend, cap_logic, cap_depth, cap_stencil, cap_cull, cap_po, cap_scissor;
    GLint vp[4], sc[4];
    GLenum depth_func; int depth_mask; int cmask;
    GLenum bf[4], beq[2]; float bcol[4]; GLenum logic;
    GLenum sfunc; GLint sref; GLuint smask, swrite; GLenum sop[3];
    GLenum cull, front; float po_units; double dr[2];
} G;

/* B accounting */
static int g_in_b;               /* the test is between interp_replay_frame's begin and end (render_replaying) */
static unsigned g_live_writes, g_replay_writes, g_b_draws, g_draws;
static uint64_t g_draw_trace;    /* sequence hash of every draw (digest + destination) */
static GLuint g_deleted_last;

static int in_replay(void) { return render_replaying(); }

static GLuint new_name(void) {
    GLuint n = g_next_id++;
    if (n >= MAXN) { fprintf(stderr, "mock: out of names\n"); abort(); }
    return n;
}
static uint64_t tex_content(GLuint t) {
    if (!t || t >= MAXN || !g_tex[t].alive) return 0x5EED;
    const MTex *m = &g_tex[t];
    uint64_t base = m->px ? h_bytes(1, m->px, m->pxn) : m->sym;
    return h_mix(h_mix(base, m->mip), (uint64_t)m->w << 32 | (uint32_t)m->h);
}
static uint64_t tex_params(GLuint t) {
    if (!t || t >= MAXN || !g_tex[t].alive) return 0;
    uint64_t h = 7;
    for (int i = 0; i < 12; i++) h = h_mix(h, g_tex[t].par[i]);
    return h;
}
static void note_write_tex(GLuint t) {
    if (!t || t >= MAXN) return;
    if (in_replay()) {
        if (g_tex[t].replay) g_replay_writes++;
        else g_live_writes++;
    }
}
static void tex_set_sym(GLuint t, uint64_t v) {
    if (!t || t >= MAXN || !g_tex[t].alive) return;
    note_write_tex(t);
    free(g_tex[t].px);
    g_tex[t].px = NULL;
    g_tex[t].pxn = 0;
    g_tex[t].sym = v;
    g_tex[t].mip = 0;
}
static void tex_copy(GLuint dst, GLuint src) {
    if (!dst || dst >= MAXN || !g_tex[dst].alive) return;
    note_write_tex(dst);
    MTex *d = &g_tex[dst];
    const MTex *s = &g_tex[src];
    free(d->px);
    d->px = NULL; d->pxn = 0;
    if (s->px) { d->px = malloc(s->pxn); memcpy(d->px, s->px, s->pxn); d->pxn = s->pxn; }
    d->sym = s->sym;
    d->mip = s->mip;
}
static GLuint bound_tex(GLenum target) {
    if (target == 0x8513 || (target >= 0x8515 && target <= 0x851A)) return G.tcube[G.unit & 7];
    return G.t2d[G.unit & 7];
}

/* ================================================================== mock GL entry points */

int g_gl_es = 0;
#define U(x) (void)(x)

static void mk_glClear(GLbitfield m) { U(m); }
static void mk_glFlush(void) {}
static void mk_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p) {
    U(x); U(y); U(w); U(h); U(f); U(t); U(p);
}
static void mk_glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) { U(r); U(g); U(b); U(a); }
static void mk_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { G.vp[0] = x; G.vp[1] = y; G.vp[2] = w; G.vp[3] = h; }
static void mk_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { G.sc[0] = x; G.sc[1] = y; G.sc[2] = w; G.sc[3] = h; }
static void set_cap(GLenum cap, int on) {
    switch (cap) {
    case 0x0BE2: G.cap_blend = on; break;
    case 0x0BF2: G.cap_logic = on; break;
    case 0x0B71: G.cap_depth = on; break;
    case 0x0B90: G.cap_stencil = on; break;
    case 0x0B44: G.cap_cull = on; break;
    case 0x8037: G.cap_po = on; break;
    case 0x0C11: G.cap_scissor = on; break;
    default: break;
    }
}
static void mk_glEnable(GLenum c) { set_cap(c, 1); }
static void mk_glDisable(GLenum c) { set_cap(c, 0); }
static void mk_glBlendFunc(GLenum s, GLenum d) { G.bf[0] = G.bf[2] = s; G.bf[1] = G.bf[3] = d; }
static void mk_glDepthFunc(GLenum f) { G.depth_func = f; }
static void mk_glDepthMask(GLboolean m) { G.depth_mask = m; }
static const GLubyte *mk_glGetString(GLenum n) { U(n); return (const GLubyte *)"3.3.0 Mock"; }
static GLenum mk_glGetError(void) { return 0; }
static void mk_glGetIntegerv(GLenum p, GLint *v) {
    if (!v) return;
    *v = p == 0x0D33 ? 4096 : p == 0x84E0 ? (GLint)(0x84C0 + G.unit) : 0;
}
static void mk_glPixelStorei(GLenum p, GLint v) { U(p); U(v); }
static void mk_glGenTextures(GLsizei n, GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        GLuint t = new_name();
        memset(&g_tex[t], 0, sizeof g_tex[t]);
        g_tex[t].alive = 1;
        g_tex[t].replay = in_replay();
        g_tex[t].sym = 0xDEAD0000;   /* undefined storage: the same in every run */
        ids[i] = t;
    }
}
static void mk_glDeleteTextures(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        GLuint t = ids[i];
        if (!t || t >= MAXN) continue;
        free(g_tex[t].px);
        g_tex[t].px = NULL;
        g_tex[t].alive = 0;
        g_tex[t].deleted = 1;
        g_deleted_last = t;
        for (int u = 0; u < 8; u++) { if (G.t2d[u] == t) G.t2d[u] = 0; if (G.tcube[u] == t) G.tcube[u] = 0; }
    }
}
static void mk_glBindTexture(GLenum target, GLuint t) {
    if (target == 0x0DE1) G.t2d[G.unit & 7] = t;
    else if (target == 0x8513) G.tcube[G.unit & 7] = t;
}
static void mk_glActiveTexture(GLenum u) { G.unit = (int)(u - 0x84C0); }
static int fmt_bpp(GLenum fmt, GLenum ty) {
    if (ty == GL_UNSIGNED_BYTE && fmt == 0x1908) return 4;
    if (ty == GL_FLOAT && fmt == 0x8227) return 8;    /* RG */
    if (ty == GL_FLOAT && fmt == 0x1908) return 16;
    return 0;
}
static void mk_glTexImage2D(GLenum t, GLint l, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum ty, const void *p) {
    U(b);
    GLuint tex = bound_tex(t);
    if (!tex || tex >= MAXN || !g_tex[tex].alive) return;
    note_write_tex(tex);
    MTex *m = &g_tex[tex];
    int bpp = fmt_bpp(fmt, ty);
    if (l == 0 && (t == 0x0DE1 || t == 0x8515)) {
        m->w = w; m->h = h;
        free(m->px); m->px = NULL; m->pxn = 0;
        m->mip = 0;
        if (p && bpp) {
            m->pxn = (size_t)w * (size_t)h * (size_t)bpp;
            m->px = malloc(m->pxn);
            memcpy(m->px, p, m->pxn);
        } else {
            m->sym = h_mix(h_mix(0xA110C, (uint64_t)ifmt), p ? 1 : 0);
        }
    } else {
        uint64_t d = p && bpp ? h_bytes(0, p, (size_t)w * (size_t)h * (size_t)bpp) : 0;
        m->mip = h_mix(h_mix(h_mix(m->mip, (uint64_t)t), (uint64_t)l), d);
    }
}
static void mk_glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum ty, const void *p) {
    GLuint tex = bound_tex(t);
    if (!tex || tex >= MAXN || !g_tex[tex].alive || !p) return;
    note_write_tex(tex);
    MTex *m = &g_tex[tex];
    int bpp = fmt_bpp(fmt, ty);
    if (l == 0 && m->px && bpp && x >= 0 && y >= 0 && x + w <= m->w && y + h <= m->h &&
        m->pxn == (size_t)m->w * (size_t)m->h * (size_t)bpp) {
        for (int r = 0; r < h; r++)
            memcpy(m->px + ((size_t)(y + r) * (size_t)m->w + (size_t)x) * (size_t)bpp,
                   (const uint8_t *)p + (size_t)r * (size_t)w * (size_t)bpp, (size_t)w * (size_t)bpp);
    } else if (l == 0 && !m->px && bpp && x == 0 && y >= 0 && w == m->w && y + h <= m->h) {
        /* rows into undefined storage (LUT textures): become real bytes, zero elsewhere */
        m->pxn = (size_t)m->w * (size_t)m->h * (size_t)bpp;
        m->px = calloc(1, m->pxn);
        memcpy(m->px + (size_t)y * (size_t)m->w * (size_t)bpp, p, (size_t)w * (size_t)h * (size_t)bpp);
    } else {
        m->sym = h_mix(h_mix(m->sym, (uint64_t)x << 32 | (uint32_t)y), h_bytes(0, p, bpp ? (size_t)w * (size_t)h * (size_t)bpp : 4));
    }
}
static int par_slot(GLenum p) {
    switch (p) {
    case 0x2801: return 0;   /* MIN_FILTER */
    case 0x2800: return 1;   /* MAG_FILTER */
    case 0x2802: return 2;   /* WRAP_S */
    case 0x2803: return 3;   /* WRAP_T */
    case 0x813D: return 4;   /* MAX_LEVEL */
    case 0x813A: return 5;   /* MIN_LOD */
    case 0x8501: return 6;   /* LOD_BIAS */
    case 0x1004: return 7;   /* BORDER_COLOR */
    case 0x8E45: return 8;   /* SWIZZLE_A */
    case 0x813C: return 9;   /* BASE_LEVEL */
    default: return 10;
    }
}
static void mk_glTexParameteri(GLenum t, GLenum p, GLint v) {
    GLuint tex = bound_tex(t);
    if (tex && tex < MAXN) g_tex[tex].par[par_slot(p)] = h_mix(p, (uint64_t)(uint32_t)v);
}
static void mk_glTexParameterf(GLenum t, GLenum p, GLfloat v) {
    GLuint tex = bound_tex(t);
    if (tex && tex < MAXN) g_tex[tex].par[par_slot(p)] = h_f(p, v);
}
static void mk_glTexParameterfv(GLenum t, GLenum p, const GLfloat *v) {
    GLuint tex = bound_tex(t);
    if (tex && tex < MAXN) g_tex[tex].par[par_slot(p)] = h_bytes(p, v, 16);
}
static void mk_glGenBuffers(GLsizei n, GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        GLuint b = new_name();
        memset(&g_buf[b], 0, sizeof g_buf[b]);
        g_buf[b].alive = 1;
        g_buf[b].replay = in_replay();
        ids[i] = b;
    }
}
static void mk_glDeleteBuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++)
        if (ids[i] && ids[i] < MAXN) { free(g_buf[ids[i]].b); g_buf[ids[i]].b = NULL; g_buf[ids[i]].alive = 0; }
}
static GLuint *buf_binding(GLenum t) {
    if (t == 0x8892) return &G.array_buf;
    if (t == GL_ELEMENT_ARRAY_BUFFER) return &g_vao[G.vao].ebo;
    return NULL;
}
static void mk_glBindBuffer(GLenum t, GLuint b) { GLuint *p = buf_binding(t); if (p) *p = b; }
static void note_write_buf(GLuint b) {
    if (in_replay()) { if (g_buf[b].replay) g_replay_writes++; else g_live_writes++; }
}
static void mk_glBufferData(GLenum t, GLsizeiptr s, const void *d, GLenum u) {
    U(u);
    GLuint *p = buf_binding(t);
    if (!p || !*p || *p >= MAXN) return;
    MBuf *m = &g_buf[*p];
    note_write_buf(*p);
    free(m->b);
    m->n = (size_t)s;
    m->b = calloc(1, m->n ? m->n : 1);
    if (d) memcpy(m->b, d, m->n);
}
static void mk_glBufferSubData(GLenum t, GLintptr o, GLsizeiptr s, const void *d) {
    GLuint *p = buf_binding(t);
    if (!p || !*p || *p >= MAXN || !d) return;
    MBuf *m = &g_buf[*p];
    note_write_buf(*p);
    if ((size_t)o + (size_t)s <= m->n) memcpy(m->b + o, d, (size_t)s);
}
static void mk_glGenVertexArrays(GLsizei n, GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) { GLuint v = new_name(); memset(&g_vao[v], 0, sizeof g_vao[v]); ids[i] = v; }
}
static void mk_glBindVertexArray(GLuint v) { G.vao = v < MAXN ? v : 0; }
static void mk_glVertexAttribPointer(GLuint i, GLint s, GLenum t, GLboolean n, GLsizei st, const void *p) {
    U(n);
    if (i >= 16) return;
    MVao *v = &g_vao[G.vao];
    v->buf[i] = G.array_buf; v->off[i] = (size_t)(uintptr_t)p; v->stride[i] = st; v->cnt[i] = s; v->type[i] = t;
}
static void mk_glEnableVertexAttribArray(GLuint i) { if (i < 16) g_vao[G.vao].en[i] = 1; }
static void mk_glDisableVertexAttribArray(GLuint i) { if (i < 16) g_vao[G.vao].en[i] = 0; }
static void mk_glVertexAttrib4f(GLuint i, GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
    if (i < 16) { G.ga[i][0] = a; G.ga[i][1] = b; G.ga[i][2] = c; G.ga[i][3] = d; }
}
static GLuint mk_glCreateShader(GLenum t) { U(t); return new_name(); }
static void mk_glShaderSource(GLuint s, GLsizei c, const GLchar *const *str, const GLint *l) { U(s); U(c); U(str); U(l); }
static void mk_glCompileShader(GLuint s) { U(s); }
static void mk_glGetShaderiv(GLuint s, GLenum p, GLint *v) { U(s); U(p); if (v) *v = 1; }
static void mk_glGetShaderInfoLog(GLuint s, GLsizei m, GLsizei *l, GLchar *b) { U(s); if (l) *l = 0; if (b && m > 0) b[0] = 0; }
static void mk_glDeleteShader(GLuint s) { U(s); }
static GLuint new_prog(void) {
    GLuint p = g_next_prog++;
    if (p - 50000 >= 4096) abort();
    memset(&g_prog[p - 50000], 0, sizeof g_prog[0]);
    return p;
}
static GLuint mk_glCreateProgram(void) { return new_prog(); }
static void mk_glAttachShader(GLuint p, GLuint s) { U(p); U(s); }
static void mk_glLinkProgram(GLuint p) { U(p); }
static void mk_glGetProgramiv(GLuint p, GLenum pn, GLint *v) { U(p); U(pn); if (v) *v = 1; }
static void mk_glGetProgramInfoLog(GLuint p, GLsizei m, GLsizei *l, GLchar *b) { U(p); if (l) *l = 0; if (b && m > 0) b[0] = 0; }
static void mk_glUseProgram(GLuint p) { G.prog = p; }
static GLint mk_glGetUniformLocation(GLuint p, const GLchar *name) {
    U(p);
    static const char *names[] = {"c", "b", "tev_src", "tev_cmb", "tev_const", "tev_buf", "tev_bufcol", "alpha_test",
                                  "texcfg", "tex0", "tex1", "tex2", "texcube0", "res_scale", "u_ws", "fog", "fog_color",
                                  "fog_lut", "fl_cfg", "fl_in", "fl_scale", "fl_amb", "fl_l", "fl_lut", "scan_rot", "rot"};
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(name, names[i])) return (GLint)i + 1;
    return -1;
}
#define LOC_FOG 16
#define LOC_FL_L 23
static void uni_set(GLint l, uint64_t v) {
    if (G.prog < 50000 || G.prog - 50000 >= 4096 || l < 0 || l >= 32) return;
    MProg *p = &g_prog[G.prog - 50000];
    p->u[l] = v;
    p->set[l] = 1;
}
static void mk_glUniform2f(GLint l, GLfloat a, GLfloat b) { uni_set(l, h_f(h_f(2, a), b)); }
static void mk_glUniform3f(GLint l, GLfloat a, GLfloat b, GLfloat c) { uni_set(l, h_f(h_f(h_f(3, a), b), c)); }
static void mk_glUniform1i(GLint l, GLint a) { uni_set(l, h_mix(1, (uint32_t)a)); }
static void mk_glUniform1f(GLint l, GLfloat a) { uni_set(l, h_f(11, a)); }
static void mk_glUniform4fv(GLint l, GLsizei c, const GLfloat *v) { uni_set(l, h_bytes(4, v, (size_t)c * 16)); }
static void mk_glUniformMatrix4fv(GLint l, GLsizei c, GLboolean t, const GLfloat *v) { uni_set(l, h_bytes(t, v, (size_t)c * 64)); }
static void mk_glUniform1iv(GLint l, GLsizei c, const GLint *v) { uni_set(l, h_bytes(5, v, (size_t)c * 4)); }
static void mk_glUniform4iv(GLint l, GLsizei c, const GLint *v) { uni_set(l, h_bytes(6, v, (size_t)c * 16)); }
static void mk_glUniform2i(GLint l, GLint a, GLint b) {
    uni_set(l, h_mix(h_mix(7, (uint32_t)a), (uint32_t)b));
    if (l == LOC_FOG && G.prog >= 50000) g_prog[G.prog - 50000].fog0 = a;
}
static void mk_glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { uni_set(l, h_f(h_f(h_f(h_f(8, a), b), c), d)); }
static void mk_glGenFramebuffers(GLsizei n, GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        GLuint f = new_name();
        memset(&g_fbo[f], 0, sizeof g_fbo[f]);
        g_fbo[f].alive = 1;
        g_fbo[f].replay = in_replay();
        ids[i] = f;
    }
}
static void mk_glBindFramebuffer(GLenum t, GLuint f) {
    if (t == 0x8D40) G.draw_fbo = G.read_fbo = f;
    else if (t == 0x8CA8) G.read_fbo = f;
    else if (t == 0x8CA9) G.draw_fbo = f;
}
static void mk_glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint l) {
    U(tt); U(l);
    GLuint f = t == 0x8CA8 ? G.read_fbo : G.draw_fbo;
    if (!f || f >= MAXN) return;
    if (a == 0x8CE0) g_fbo[f].color = tex;
    else g_fbo[f].depth = tex;   /* DEPTH_STENCIL / DEPTH */
}
static GLenum mk_glCheckFramebufferStatus(GLenum t) { U(t); return 0x8CD5; }
static void mk_glGenRenderbuffers(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = new_name(); }
static void mk_glBindRenderbuffer(GLenum t, GLuint r) { U(t); U(r); }
static void mk_glRenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h) { U(t); U(f); U(w); U(h); }
static void mk_glFramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint r) { U(t); U(a); U(rt); U(r); }
static void mk_glDeleteFramebuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) if (ids[i] && ids[i] < MAXN) g_fbo[ids[i]].alive = 0;
}
static void mk_glDeleteRenderbuffers(GLsizei n, const GLuint *ids) { U(n); U(ids); }

/* ---- writes: clears, blits, draws */

static uint64_t ff_state(void) {
    uint64_t h = 0xF00D;
    int caps = G.cap_blend | G.cap_logic << 1 | G.cap_depth << 2 | G.cap_stencil << 3 | G.cap_cull << 4 | G.cap_po << 5 |
               G.cap_scissor << 6;
    h = h_mix(h, (uint64_t)caps);
    h = h_bytes(h, G.vp, sizeof G.vp);
    if (G.cap_scissor) h = h_bytes(h, G.sc, sizeof G.sc);
    h = h_mix(h_mix(h_mix(h, G.depth_func), (uint64_t)G.depth_mask), (uint64_t)G.cmask);
    if (G.cap_blend) { h = h_bytes(h, G.bf, sizeof G.bf); h = h_bytes(h, G.beq, sizeof G.beq); h = h_bytes(h, G.bcol, sizeof G.bcol); }
    if (G.cap_logic) h = h_mix(h, G.logic);
    if (G.cap_stencil) {
        h = h_mix(h_mix(h_mix(h_mix(h, G.sfunc), (uint64_t)G.sref), G.smask), G.swrite);
        h = h_bytes(h, G.sop, sizeof G.sop);
    }
    if (G.cap_cull) h = h_mix(h_mix(h, G.cull), G.front);
    if (G.cap_po) h = h_f(h, G.po_units);
    h = h_bytes(h, G.dr, sizeof G.dr);
    return h;
}
static void mk_ClearBufferfv(GLenum b, GLint i, const GLfloat *v) {
    U(i);
    GLuint f = G.draw_fbo;
    if (!f || f >= MAXN || b != 0x1800) return;
    GLuint t = g_fbo[f].color;
    if (!t) return;
    uint64_t c = h_bytes(0xC1EA, v, 16);
    if (G.cmask != 15) c = h_mix(c, (uint64_t)G.cmask);
    if (G.cap_scissor) tex_set_sym(t, h_mix(h_bytes(tex_content(t), G.sc, sizeof G.sc), c));
    else if (G.cmask != 15) tex_set_sym(t, h_mix(tex_content(t), c));
    else tex_set_sym(t, c);
}
static void mk_ClearBufferfi(GLenum b, GLint i, GLfloat d, GLint s) {
    U(b); U(i);
    GLuint f = G.draw_fbo;
    if (!f || f >= MAXN) return;
    GLuint t = g_fbo[f].depth;
    if (!t) return;
    uint64_t c = h_mix(h_f(0xDE77, d), (uint64_t)(uint32_t)s);
    if (G.cap_scissor) tex_set_sym(t, h_mix(h_bytes(tex_content(t), G.sc, sizeof G.sc), c));
    else tex_set_sym(t, c);
}
static void blit_one(GLuint src, GLuint dst, const GLint r[8], GLenum filter) {
    if (!src || !dst || !g_tex[src].alive || !g_tex[dst].alive) return;
    const MTex *s = &g_tex[src], *d = &g_tex[dst];
    int full = r[4] == 0 && r[5] == 0 && r[6] == d->w && r[7] == d->h && !G.cap_scissor;
    if (full && r[0] == 0 && r[1] == 0 && r[2] == s->w && r[3] == s->h && s->w == d->w && s->h == d->h && filter == 0x2600) {
        tex_copy(dst, src);   /* an exact copy */
        return;
    }
    uint64_t v = h_bytes(h_mix(tex_content(src), filter), r, 8 * sizeof(GLint));
    if (G.cap_scissor) v = h_bytes(v, G.sc, sizeof G.sc);
    tex_set_sym(dst, full ? v : h_mix(tex_content(dst), v));
}
static void mk_BlitFramebuffer(GLint a, GLint b, GLint c, GLint d, GLint e, GLint f, GLint g, GLint h, GLbitfield m, GLenum fl) {
    GLint r[8] = {a, b, c, d, e, f, g, h};
    GLuint rf = G.read_fbo, df = G.draw_fbo;
    if (!rf || !df || rf >= MAXN || df >= MAXN) return;
    if (m & 0x4000) blit_one(g_fbo[rf].color, g_fbo[df].color, r, fl);
    if (m & 0x0100) blit_one(g_fbo[rf].depth, g_fbo[df].depth, r, fl);
}
static uint64_t fetch_attr(uint64_t h, const MVao *v, int i, int64_t vtx) {
    static const int tsz[] = {1, 1, 2, 2, 4, 4, 4};   /* BYTE UBYTE SHORT USHORT INT UINT FLOAT */
    GLenum t = v->type[i];
    int es = (t >= 0x1400 && t <= 0x1406 ? tsz[t - 0x1400] : 4) * v->cnt[i];
    size_t st = v->stride[i] ? (size_t)v->stride[i] : (size_t)es;
    const MBuf *b = &g_buf[v->buf[i]];
    size_t o = v->off[i] + (size_t)vtx * st;
    if (vtx < 0 || !b->b || o + (size_t)es > b->n) return h_mix(h, 0xBAD);
    return h_bytes(h_mix(h, t), b->b + o, (size_t)es);
}
static uint64_t draw_digest(GLenum mode, GLsizei count, int indexed, GLenum itype, size_t ioff, GLint base, GLint first) {
    uint64_t h = h_mix(h_mix(0xD7A3, mode), (uint64_t)count);
    h = h_mix(h, G.prog);
    if (G.prog >= 50000) {
        const MProg *p = &g_prog[G.prog - 50000];
        for (int l = 0; l < 32; l++) if (p->set[l]) h = h_mix(h_mix(h, (uint64_t)l), p->u[l]);
    }
    h = h_mix(h, ff_state());
    for (int u = 0; u < 3; u++) h = h_mix(h_mix(h, tex_content(G.t2d[u])), tex_params(G.t2d[u]));
    const MProg *p = G.prog >= 50000 ? &g_prog[G.prog - 50000] : NULL;
    if (p && p->fog0 == 5) h = h_mix(h, tex_content(G.t2d[6]));
    if (p && p->set[LOC_FL_L]) h = h_mix(h, tex_content(G.t2d[4]));
    const MVao *v = &g_vao[G.vao];
    for (GLsizei k = 0; k < count; k++) {
        int64_t vtx = first + k;
        if (indexed) {
            const MBuf *eb = &g_buf[v->ebo];
            size_t isz = itype == GL_UNSIGNED_SHORT ? 2 : 1, o = ioff + (size_t)k * isz;
            if (!eb->b || o + isz > eb->n) { h = h_mix(h, 0xBADE); break; }
            uint32_t ix = isz == 2 ? (uint32_t)(eb->b[o] | eb->b[o + 1] << 8) : eb->b[o];
            vtx = (int64_t)ix + base;
        }
        for (int i = 0; i < 12; i++) {
            if (v->en[i]) h = fetch_attr(h, v, i, vtx);
            else if (k == 0) h = h_bytes(h, G.ga[i], 16);
        }
    }
    return h;
}
static void do_draw(uint64_t dg) {
    GLuint f = G.draw_fbo;
    g_draws++;
    if (in_replay()) g_b_draws++;
    if (!f || f >= MAXN) return;
    if (g_fbo[f].color && G.cmask) tex_set_sym(g_fbo[f].color, h_mix(tex_content(g_fbo[f].color), dg));
    if (g_fbo[f].depth) tex_set_sym(g_fbo[f].depth, h_mix(tex_content(g_fbo[f].depth), dg));
    g_draw_trace = h_mix(h_mix(g_draw_trace, dg), g_fbo[f].color ? tex_content(g_fbo[f].color) : 0);
}
static void mk_glDrawArrays(GLenum m, GLint first, GLsizei c) { do_draw(draw_digest(m, c, 0, 0, 0, 0, first)); }
static void mk_glDrawElements(GLenum m, GLsizei c, GLenum t, const void *i) {
    do_draw(draw_digest(m, c, 1, t, (size_t)(uintptr_t)i, 0, 0));
}
static void mk_DrawElementsBaseVertex(GLenum m, GLsizei c, GLenum t, const void *i, GLint b) {
    do_draw(draw_digest(m, c, 1, t, (size_t)(uintptr_t)i, b, 0));
}

/* ---- the rest of the fixed-function state */
static void mk_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { G.cmask = (r ? 1 : 0) | (g ? 2 : 0) | (b ? 4 : 0) | (a ? 8 : 0); }
static void mk_ColorMaski(GLuint i, GLboolean r, GLboolean g, GLboolean b, GLboolean a) { if (!i) mk_ColorMask(r, g, b, a); }
static void mk_StencilFunc(GLenum f, GLint r, GLuint m) { G.sfunc = f; G.sref = r; G.smask = m; }
static void mk_StencilOp(GLenum a, GLenum b, GLenum c) { G.sop[0] = a; G.sop[1] = b; G.sop[2] = c; }
static void mk_StencilMask(GLuint m) { G.swrite = m; }
static void mk_BlendFuncSeparate(GLenum a, GLenum b, GLenum c, GLenum d) { G.bf[0] = a; G.bf[1] = b; G.bf[2] = c; G.bf[3] = d; }
static void mk_BlendEquationSeparate(GLenum a, GLenum b) { G.beq[0] = a; G.beq[1] = b; }
static void mk_BlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { G.bcol[0] = r; G.bcol[1] = g; G.bcol[2] = b; G.bcol[3] = a; }
static void mk_CullFace(GLenum m) { G.cull = m; }
static void mk_FrontFace(GLenum m) { G.front = m; }
static void mk_PolygonOffset(GLfloat f, GLfloat u) { U(f); G.po_units = u; }
static void mk_DepthRange(double n, double f) { G.dr[0] = n; G.dr[1] = f; }
static void mk_LogicOp(GLenum o) { G.logic = o; }
static void mk_BindAttribLocation(GLuint p, GLuint i, const GLchar *n) { U(p); U(i); U(n); }
static void mk_BindFragDataLocation(GLuint p, GLuint i, const GLchar *n) { U(p); U(i); U(n); }
static void mk_DrawBuffers(GLsizei n, const GLenum *b) { U(n); U(b); }
static void mk_GetBooleanv(GLenum p, GLboolean *v) { U(p); if (v) *v = 0; }
static void mk_GetFloatv(GLenum p, GLfloat *v) { U(p); if (v) *v = 0; }
static GLboolean mk_IsEnabled(GLenum c) { U(c); return 0; }
static void mk_ReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p) { mk_glReadPixels(x, y, w, h, f, t, p); }
static void mk_DeleteFramebuffers(GLsizei n, const GLuint *ids) { mk_glDeleteFramebuffers(n, ids); }
static void mk_DeleteVertexArrays(GLsizei n, const GLuint *ids) { U(n); U(ids); }
static void mk_GenerateMipmap(GLenum t) { U(t); }
/* fences / timer queries (interp.c) */
static void *mk_FenceSync(GLenum c, GLbitfield f) { U(c); U(f); g_fences++; return (void *)(uintptr_t)g_fences; }
static GLenum mk_ClientWaitSync(void *s, GLbitfield f, uint64_t t) { U(s); U(f); U(t); return g_fence_signaled ? 0x911A : 0x911B; }
static void mk_DeleteSync(void *s) { U(s); }
static void mk_GenQueries(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = new_name(); }
static void mk_BeginQuery(GLenum t, GLuint q) { U(t); U(q); }
static void mk_EndQuery(GLenum t) { U(t); }
static void mk_GetQueryObjectuiv(GLuint q, GLenum p, GLuint *v) { U(q); U(p); if (v) *v = 1; }
static void mk_GetQueryObjectui64v(GLuint q, GLenum p, uint64_t *v) { U(q); U(p); if (v) *v = 250000; }

#define GL_DEF(ret, name, args) ret (GLPCS *name) args = NULL;
GL_FUNCS(GL_DEF)
#undef GL_DEF

typedef void (*VoidFn)(void);
VoidFn SDL_GL_GetProcAddress(const char *name);
VoidFn SDL_GL_GetProcAddress(const char *name) {
#define PROC(n) if (!strcmp(name, "gl" #n)) return (VoidFn)mk_##n;
    PROC(BlitFramebuffer) PROC(ColorMask) PROC(ColorMaski) PROC(StencilFunc) PROC(StencilOp)
    PROC(StencilMask) PROC(BlendFuncSeparate) PROC(BlendEquationSeparate) PROC(BlendColor)
    PROC(CullFace) PROC(FrontFace) PROC(PolygonOffset) PROC(DepthRange) PROC(LogicOp)
    PROC(ClearBufferfv) PROC(ClearBufferfi) PROC(DeleteFramebuffers) PROC(ReadPixels)
    PROC(DrawElementsBaseVertex) PROC(BindAttribLocation) PROC(BindFragDataLocation)
    PROC(DrawBuffers) PROC(GetBooleanv) PROC(GetFloatv) PROC(IsEnabled) PROC(DeleteVertexArrays)
    PROC(GenerateMipmap) PROC(FenceSync) PROC(ClientWaitSync) PROC(DeleteSync) PROC(GenQueries)
    PROC(BeginQuery) PROC(EndQuery) PROC(GetQueryObjectuiv) PROC(GetQueryObjectui64v)
#undef PROC
#define PROC2(n) if (!strcmp(name, #n)) return (VoidFn)mk_##n;
    PROC2(glUniform1iv) PROC2(glUniform4iv) PROC2(glUniform2i) PROC2(glUniform3f) PROC2(glUniform4f)
    PROC2(glVertexAttrib4f) PROC2(glDisableVertexAttribArray) PROC2(glTexParameterfv) PROC2(glTexParameterf)
#undef PROC2
    return NULL;
}
static void init_mock_gl(void) {
    g_tex = calloc(MAXN, sizeof *g_tex);
    g_fbo = calloc(MAXN, sizeof *g_fbo);
    g_buf = calloc(MAXN, sizeof *g_buf);
    g_vao = calloc(MAXN, sizeof *g_vao);
    g_prog = calloc(4096, sizeof *g_prog);
    if (!g_tex || !g_fbo || !g_buf || !g_vao || !g_prog) abort();
    G.cmask = 15;
    G.depth_mask = 1;
#define ASSIGN(ret, name, args) name = mk_##name;
    GL_FUNCS(ASSIGN)
#undef ASSIGN
}

/* ================================================================== SDL / platform / texpack / weak-symbol stubs */

void *SDL_GL_GetCurrentContext(void);
void *SDL_GL_GetCurrentContext(void) { return (void *)(uintptr_t)1; }
uint64_t SDL_GetTicksNS(void) { static uint64_t t = 1000000; t += 1000; return t; }
uint64_t plat_ticks_ns(void);
uint64_t plat_ticks_ns(void) { return SDL_GetTicksNS(); }
int plat_prewarm_progress(int done, int total);
int plat_prewarm_progress(int done, int total) { U(done); U(total); return 0; }
void plat_screen_size(int screen, int *w, int *h);
void plat_screen_size(int screen, int *w, int *h) { *w = screen == 0 ? 400 : 320; *h = 240; }
const char *layout_default_path(void);
const char *layout_default_path(void) { return "/tmp/interp_sandbox_mock_layout.cfg"; }
/* weak references of render.c (strong here: Mach-O cannot leave them undefined) */
int g_dbg_fog_off = 0;
long g_plat_frames = 0;
void albw_view_refresh(void);
void albw_view_refresh(void) {}
void plat_frame_end_hook(void);
void plat_frame_end_hook(void) {}
void h3d_init(void);
void h3d_init(void) {}

static struct {
    int active, async;
    int nreq;
    struct { uint64_t tag; uint32_t seq; } req[64];
    int nready;
    TexpackResult ready[8];
} g_tp;
int texpack_active(void) { return g_tp.active; }
uint8_t *texpack_load(int fmt, int w, int h, const void *src, size_t bytes, int *out_w, int *out_h) {
    U(fmt); U(w); U(h); U(src); U(bytes); U(out_w); U(out_h);
    return NULL;
}
int texpack_async_enabled(void) { return g_tp.active && g_tp.async; }
int texpack_request(int fmt, int w, int h, const void *raw, size_t rawsize, uint64_t tag, uint32_t seq) {
    U(fmt); U(w); U(h); U(raw); U(rawsize);
    if (g_tp.nreq >= 64) return TEXPACK_SYNC;
    g_tp.req[g_tp.nreq].tag = tag;
    g_tp.req[g_tp.nreq].seq = seq;
    g_tp.nreq++;
    return TEXPACK_QUEUED;
}
int texpack_poll(TexpackResult *out) {
    if (!g_tp.nready) return 0;
    *out = g_tp.ready[0];
    memmove(g_tp.ready, g_tp.ready + 1, (size_t)(--g_tp.nready) * sizeof g_tp.ready[0]);
    return 1;
}

GLuint gl_program(const char *vs, const char *fs);
GLuint gl_program(const char *vs, const char *fs) { U(vs); U(fs); return new_prog(); }
int gl_program_binary_supported(void);
int gl_program_binary_supported(void) { return 0; }
int gl_load_program_binary(GLuint p, GLenum f, const void *d, GLsizei l);
int gl_load_program_binary(GLuint p, GLenum f, const void *d, GLsizei l) { U(p); U(f); U(d); U(l); return 0; }
int gl_get_program_binary(GLuint p, GLsizei cap, GLsizei *len, GLenum *fmt, void *out);
int gl_get_program_binary(GLuint p, GLsizei cap, GLsizei *len, GLenum *fmt, void *out) { U(p); U(cap); U(len); U(fmt); U(out); return 0; }
void gl_delete_program(GLuint p);
void gl_delete_program(GLuint p) { U(p); }
int gl_has_parallel_compile(void);
int gl_has_parallel_compile(void) { return 0; }
GLuint gl_shader_start(GLenum type, const char *src);
GLuint gl_shader_start(GLenum type, const char *src) { U(type); U(src); return new_name(); }
int gl_shader_finish(GLuint s, const char *src, int fatal);
int gl_shader_finish(GLuint s, const char *src, int fatal) { U(s); U(src); U(fatal); return 1; }
GLuint gl_program_start(GLuint vs, GLuint fs, int retrievable);
GLuint gl_program_start(GLuint vs, GLuint fs, int retrievable) { U(vs); U(fs); U(retrievable); return new_prog(); }
int gl_program_poll_ready(GLuint p);
int gl_program_poll_ready(GLuint p) { U(p); return 1; }
int gl_program_finish(GLuint p, GLuint vs, GLuint fs, int fatal);
int gl_program_finish(GLuint p, GLuint vs, GLuint fs, int fatal) { U(p); U(vs); U(fs); U(fatal); return 1; }

size_t render_debug_tex_count(void);
int render_debug_tex_info(size_t i, uintptr_t *addr, int *w, int *h, int *fmt, int *cube, int *dirty);

/* ================================================================== the game's frame */

#define TOP_W 240
#define TOP_H 400
static uint8_t g_main[TOP_W * TOP_H * 4], g_depth[TOP_W * TOP_H * 4];
static uint8_t g_bot[TOP_W * 320 * 4], g_rtt[64 * 64 * 4];
static uint8_t g_disp_top[TOP_W * TOP_H * 4], g_disp_bot[TOP_W * 320 * 4];
static uint8_t g_tex1[16 * 16 * 4], g_tex2[32 * 32 * 4];
static float g_pos[4 * 3] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0};
static float g_col[4 * 4] = {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 1, 1};
static float g_uv[4 * 2] = {0, 0, 1, 0, 0, 1, 1, 1};
static uint16_t g_idx[6] = {0, 1, 2, 2, 1, 3};
static const char MOCK_H3D_VS[] = "void main(){ gl_Position = vec4(0.0); }\n";
static void mock_h3d_defines(int variant, char *out, size_t n) { snprintf(out, n, "#define MOCK_VAR %d\n", variant); }

static RTexUnit tex_unit(const void *addr, int w, int h) {
    RTexUnit u;
    memset(&u, 0, sizeof u);
    u.addr = (uintptr_t)addr;
    u.w = (uint16_t)w;
    u.h = (uint16_t)h;
    u.min = 3;
    u.mag = 1;
    return u;
}
static void geometry(void) {
    render_disable_attribs();
    render_set_attrib(0, g_pos, RATTR_FLOAT, 3, 12);
    render_set_attrib(1, g_col, RATTR_FLOAT, 4, 16);
    render_set_attrib(2, g_uv, RATTR_FLOAT, 2, 8);
}

/* one game frame. flags: 1 = the main pass starts without clearing (reads the previous frame's attachments) */
static void game_frame(int flags) {
    /* bottom screen (pruned from the top output's closure) */
    render_fill(g_bot, sizeof g_bot, 0x203040FFu, 32);
    render_set_target((uintptr_t)g_bot, RFMT_RGBA8, 0, 0, TOP_W, 320);
    render_set_viewport(0, 0, TOP_W, 320);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    render_transfer(g_bot, TOP_W, 320, RFMT_RGBA8, g_disp_bot, TOP_W, 320, RFMT_RGBA8, 0, 0);

    /* render-to-texture pass sampling a CPU texture */
    render_fill(g_rtt, sizeof g_rtt, 0x000000FFu, 32);
    render_set_target((uintptr_t)g_rtt, RFMT_RGBA8, 0, 0, 64, 64);
    render_set_viewport(0, 0, 64, 64);
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit u1 = tex_unit(g_tex1, 16, 16);
    render_set_texunit(0, &u1);
    render_set_texconfig(1, 0);
    geometry();
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);

    /* main pass: fog, fragment lighting, the render-to-texture result and a second CPU texture */
    if (!(flags & 1)) {
        render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
        render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
    }
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, (uintptr_t)g_depth, RDEPTH_D24S8, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 1; f->depth_func = 4; f->depth_write = 1; f->blend_enable = 1;
    render_frag_dirty();
    ROp fog;
    memset(&fog, 0, sizeof fog);
    fog.type = ROP_FOG;
    fog.u.fog.mode = 5;
    fog.u.fog.rgb[0] = 200; fog.u.fog.rgb[1] = 40;
    fog.u.fog.key = 0x51515151u;
    render_exec_op(&fog);
    RenderExt ext;
    memset(&ext, 0, sizeof ext);
    ext.h3d_vs_body = MOCK_H3D_VS;
    ext.h3d_defines = mock_h3d_defines;
    render_set_ext(&ext);
    render_set_program_variant(RPROG_H3D_DEFAULT, 0);
    FLEnv env;
    memset(&env, 0, sizeof env);
    env.enable = 1; env.nlights = 1; env.ambient[0] = 30;
    ROp fl = fraglight_op(FL_ENV, &env, sizeof env);
    render_exec_op(&fl);
    FLLutBind lb = {0, {0}, fraglight_lut_find(0x7777)};
    ROp flb = fraglight_op(FL_LUT, &lb, sizeof lb);
    render_exec_op(&flb);
    RTev tev;
    memset(&tev, 0, sizeof tev);
    for (int i = 0; i < 6; i++) { tev.stage[i].src_rgb[0] = i ? 15 : 1; tev.stage[i].src_a[0] = i ? 15 : 0; tev.stage[i].scale_rgb = 1; tev.stage[i].scale_a = 1; }
    render_set_tev(&tev);
    RTexUnit ur = tex_unit(g_rtt, 64, 64);
    render_set_texunit(0, &ur);
    RTexUnit u2 = tex_unit(g_tex2, 32, 32);
    render_set_texunit(1, &u2);
    render_set_texconfig(3, 0);
    float c[4] = {0.5f, 0.25f, 0.125f, 1.0f};
    render_set_vs_float(10, c, 1);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    float c2[4] = {0.75f, 0.5f, 0.25f, 1.0f};   /* uniforms differ between the draws */
    render_set_vs_float(10, c2, 1);
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    render_draw(RPRIM_TRIANGLES, 1, 3);
    fog.u.fog.mode = 0;
    render_exec_op(&fog);
    f = render_frag_state();
    f->blend_enable = 0;
    render_frag_dirty();

    /* the top screen's transfer (post-clear of the copied rows included) */
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
}

static int captured_frame(uint32_t id, int flags) {
    interp_submission_begin(id);
    game_frame(flags);
    return interp_submission_seal((uintptr_t)g_disp_top);
}

/* ================================================================== snapshots */

static uint64_t canonical_textures_hash(void) {   /* every texture B did not create */
    uint64_t h = 1;
    for (GLuint t = 1; t < g_next_id; t++)
        if (g_tex[t].alive && !g_tex[t].replay) h = h_mix(h_mix(h, t), tex_content(t));
    return h;
}
typedef struct {
    size_t vbo_off, ibo_off;
    RStats st;
    uint64_t pend, sgen, cgen;
} Canon;
static void canon_get(Canon *c) {
    memset(c, 0, sizeof *c);
    render_debug_stream_offsets(&c->vbo_off, &c->ibo_off);
    c->st = render_debug_stats();
    c->pend = render_debug_pending_fills_hash();
    render_debug_spec_gens(&c->sgen, &c->cgen);
}
static uint64_t frame_result_hash(void) {
    uint64_t h = 3;
    h = h_mix(h, tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL)));
    h = h_mix(h, tex_content(render_debug_display_tex((uintptr_t)g_disp_bot, NULL)));
    unsigned t = 0;
    render_debug_surface_fbo((uintptr_t)g_main, 0, &t); h = h_mix(h, tex_content(t));
    render_debug_surface_fbo((uintptr_t)g_depth, 1, &t); h = h_mix(h, tex_content(t));
    render_debug_surface_fbo((uintptr_t)g_rtt, 0, &t); h = h_mix(h, tex_content(t));
    render_debug_surface_fbo((uintptr_t)g_bot, 0, &t); h = h_mix(h, tex_content(t));
    return h;
}

/* ================================================================== B */

static int g_hook_calls, g_hook_bump_at = -1, g_hook_cfg;
static void *bump_thread(void *arg) {
    if (arg) interp_notify_cfg_change(); else interp_notify_inval();
    return NULL;
}
static void bump_from_thread(int cfg) {
    pthread_t th;
    pthread_create(&th, NULL, bump_thread, cfg ? (void *)1 : NULL);
    pthread_join(th, NULL);
}
static void node_hook(int node) {
    U(node);
    if (g_hook_calls++ == g_hook_bump_at) bump_from_thread(g_hook_cfg);
}
static InterpStatus run_b(InterpFallback *why) {
    g_live_writes = g_replay_writes = g_b_draws = 0;
    g_hook_calls = 0;
    g_in_b = 1;
    InterpStatus s = interp_replay_frame(1.0f, 400, 240, why);
    g_in_b = 0;
    return s;
}

/* ================================================================== tests */

static void test_sandbox_and_exactness(void) {
    /* warm-up frame: creates every surface and program (not captured) */
    game_frame(0);
    render_frame_end();

    CHECK(captured_frame(1, 0) == 1);
    InterpFrameInfo fi;
    CHECK(interp_debug_frame_info(0, &fi) && fi.sealed && fi.eligible);
    uint64_t top_canon = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    uint64_t canon_before = canonical_textures_hash();
    unsigned fog_canon = render_debug_fog_tex(0), fl_canon = fraglight_debug_tex(0);
    uint64_t fog_c0 = tex_content(fog_canon), fl_c0 = tex_content(fl_canon);
    Canon c0, c1;
    canon_get(&c0);
    GLuint prog_before = G.prog;

    InterpFallback why = INTERP_FB_COUNT;
    interp_debug_set_node_hook(node_hook);
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(why == INTERP_FB_NONE);

    /* 1. live attachments never writable in B; twins used, and exact */
    CHECK(g_live_writes == 0);
    CHECK(g_replay_writes > 0);
    CHECK(g_b_draws > 0);
    unsigned twin_top = render_replay_disp_tex(0);
    CHECK(twin_top != 0 && twin_top != render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(g_tex[twin_top].replay);
    CHECK(tex_content(twin_top) == top_canon);
    /* every replayed attachment ends as its canonical surface did (render_transfer's post-clear included) */
    {
        unsigned ct = 0;
        render_debug_surface_fbo((uintptr_t)g_main, 0, &ct);
        CHECK(render_debug_twin_tex((uintptr_t)g_main, 0) != 0 && tex_content(render_debug_twin_tex((uintptr_t)g_main, 0)) == tex_content(ct));
        render_debug_surface_fbo((uintptr_t)g_depth, 1, &ct);
        CHECK(render_debug_twin_tex((uintptr_t)g_depth, 1) != 0 && tex_content(render_debug_twin_tex((uintptr_t)g_depth, 1)) == tex_content(ct));
        render_debug_surface_fbo((uintptr_t)g_rtt, 0, &ct);
        CHECK(render_debug_twin_tex((uintptr_t)g_rtt, 0) != 0 && tex_content(render_debug_twin_tex((uintptr_t)g_rtt, 0)) == tex_content(ct));
        CHECK(render_debug_twin_tex((uintptr_t)g_bot, 0) == 0);   /* pruned: never made */
    }

    /* 2. dedicated LUTs + presentation target; canonical textures untouched */
    CHECK(render_debug_fog_tex(1) != 0 && render_debug_fog_tex(1) != fog_canon && g_tex[render_debug_fog_tex(1)].replay);
    CHECK(fraglight_debug_tex(1) != 0 && fraglight_debug_tex(1) != fl_canon && g_tex[fraglight_debug_tex(1)].replay);
    CHECK(tex_content(fog_canon) == fog_c0 && tex_content(fl_canon) == fl_c0);
    CHECK(tex_content(render_debug_fog_tex(1)) == fog_c0);   /* the same LUT, in its own object */
    CHECK(interp_replay_output_tex() == render_replay_screen_tex(0) && interp_replay_output_tex() != 0);
    CHECK(g_tex[interp_replay_output_tex()].replay);
    CHECK(canonical_textures_hash() == canon_before);

    /* 3. canonical bookkeeping unperturbed */
    canon_get(&c1);
    CHECK(c1.vbo_off == c0.vbo_off && c1.ibo_off == c0.ibo_off);
    CHECK(!memcmp(&c1.st, &c0.st, sizeof c1.st));
    CHECK(c1.pend == c0.pend);
    CHECK(c1.sgen == c0.sgen && c1.cgen == c0.cgen);
    U(prog_before);

    /* 4. closure: the bottom pass is pruned, every kept node replayed */
    CHECK(fi.kept < fi.nodes);
    CHECK(fi.kept_draws < fi.draws);
    CHECK(g_hook_calls == (int)fi.kept);
    interp_debug_set_node_hook(NULL);
}

/* 3 (second half): C after B == C without B */
typedef struct { uint64_t result, trace; Canon canon; unsigned draws; int ok; } CResult;
static void run_c_child(int with_b, CResult *out) {
    CHECK(captured_frame(10, 0) == 1);
    if (with_b) {
        InterpFallback why;
        CHECK(run_b(&why) == INTERP_REPLAYED);
        CHECK(g_live_writes == 0);
    }
    render_frame_end();
    g_draw_trace = 0;
    unsigned d0 = g_draws;
    /* C: a changed vertex colour and texture bytes (the retained frame's texture is forked) */
    g_col[0] = 0.25f;
    g_tex1[5] ^= 0x5A;
    render_mem_written(g_tex1, sizeof g_tex1);
    CHECK(captured_frame(11, 0) == 1);
    render_frame_end();
    out->result = frame_result_hash();
    out->trace = g_draw_trace;
    out->draws = g_draws - d0;
    canon_get(&out->canon);
    out->ok = g_failures == 0;
}
static void test_c_identical_without_b(void) {
    CResult *res = mmap(NULL, 2 * sizeof(CResult), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(res != MAP_FAILED);
    if (res == MAP_FAILED) return;
    memset(res, 0, 2 * sizeof *res);
    for (int k = 0; k < 2; k++) {
        fflush(stdout); fflush(stderr);
        pid_t pid = fork();
        if (pid == 0) { run_c_child(k, &res[k]); _exit(0); }
        int st = 0;
        waitpid(pid, &st, 0);
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
    CHECK(res[0].ok && res[1].ok);
    CHECK(res[0].draws > 0 && res[0].draws == res[1].draws);
    CHECK(res[0].trace == res[1].trace);
    CHECK(res[0].result == res[1].result);
    CHECK(res[0].canon.vbo_off == res[1].canon.vbo_off && res[0].canon.ibo_off == res[1].canon.ibo_off);
    CHECK(!memcmp(&res[0].canon.st, &res[1].canon.st, sizeof res[0].canon.st));
    CHECK(res[0].canon.pend == res[1].canon.pend);
    CHECK(res[0].canon.sgen == res[1].canon.sgen && res[0].canon.cgen == res[1].canon.cgen);
    munmap(res, 2 * sizeof(CResult));
}

/* 4 (second half): reads of attachments from before the capture */
static void test_uncaptured_dependencies(void) {
    InterpFrameInfo fi;
    interp_debug_set_seeding(0);
    CHECK(captured_frame(20, 1) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_UNCAPTURED_DEP);
    InterpFallback why;
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_UNCAPTURED_DEP);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();

    interp_debug_set_seeding(1);
    CHECK(captured_frame(21, 1) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.seeds_needed > 0);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(g_live_writes == 0);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);   /* seeded: still exact */
    render_frame_end();
}

/* 5. concurrent generation bumps */
static void *capture_bump_thread(void *arg) { U(arg); interp_notify_inval(); return NULL; }
static void test_concurrent_generations(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    Canon c0, c1;

    /* during the capture (another thread: a loader) */
    interp_submission_begin(30);
    game_frame(0);
    pthread_t th;
    pthread_create(&th, NULL, capture_bump_thread, NULL);
    pthread_join(th, NULL);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && fi.why == INTERP_FB_INVAL_GEN);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_INVAL_GEN);
    render_frame_end();

    /* after the seal: configuration */
    CHECK(captured_frame(31, 0) == 1);
    bump_from_thread(1);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_CFG_GEN);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();

    /* in the middle of the replay: the whole frame falls back, the canonical state is untouched */
    for (int cfg = 0; cfg < 2; cfg++) {
        CHECK(captured_frame(32 + (uint32_t)cfg, 0) == 1);
        canon_get(&c0);
        uint64_t canon_before = canonical_textures_hash();
        interp_debug_set_node_hook(node_hook);
        g_hook_bump_at = 2;
        g_hook_cfg = cfg;
        CHECK(run_b(&why) == INTERP_CANONICAL);
        CHECK(why == (cfg ? INTERP_FB_CFG_GEN : INTERP_FB_INVAL_GEN));
        CHECK(g_hook_calls == 3);   /* stopped right at the next node */
        CHECK(interp_replay_output_tex() == 0);
        CHECK(g_live_writes == 0);
        canon_get(&c1);
        CHECK(!memcmp(&c0, &c1, sizeof c0));
        CHECK(canonical_textures_hash() == canon_before);
        g_hook_bump_at = -1;
        interp_debug_set_node_hook(NULL);
        render_frame_end();
    }

    /* renderer-side producers bump without the render lock held by the caller */
    uint32_t g0 = interp_inval_gen(), k0 = interp_cfg_gen();
    render_mem_written(g_tex2, 16);
    CHECK(interp_inval_gen() == g0 + 1);
    render_set_widescreen(427);
    CHECK(interp_cfg_gen() != k0);
    render_set_widescreen(400);
    render_frame_end();
    game_frame(0);   /* widescreen surfaces re-made */
    render_frame_end();
}

/* 6. retained texture objects: tex_upload / tp_drain fork; deferred deletion (references + fence) */
static void test_texture_retirement(void) {
    g_tp.active = 1;
    g_tp.async = 1;
    g_tp.nreq = 0;
    g_tex2[0] ^= 0x33;
    render_mem_written(g_tex2, sizeof g_tex2);   /* re-upload: queues a texture-pack request */
    CHECK(captured_frame(40, 0) == 1);
    InterpFrameInfo fi;
    CHECK(interp_debug_frame_info(0, &fi) && fi.texrefs > 0);
    CHECK(g_tp.nreq > 0);
    /* the texture entry of g_tex2 and its GL object */
    size_t n = render_debug_tex_count(), idx = (size_t)-1;
    for (size_t i = 0; i < n; i++) {
        uintptr_t a = 0;
        render_debug_tex_info(i, &a, NULL, NULL, NULL, NULL, NULL);
        if (a == (uintptr_t)g_tex2) idx = i;
    }
    CHECK(idx != (size_t)-1);
    if (idx == (size_t)-1) return;
    GLuint old = render_debug_tex_gl(idx);
    CHECK(interp_active_texture_referenced(old));
    uint64_t old_content = tex_content(old);
    uint32_t seq = 0;
    for (int i = 0; i < g_tp.nreq; i++) if (g_tp.req[i].tag == idx) seq = g_tp.req[i].seq;
    CHECK(seq != 0);
    TexpackResult r = {idx, seq, 64, 64, calloc(64 * 64, 4)};
    g_tp.ready[g_tp.nready++] = r;
    unsigned long forks0 = render_debug_tex_forks();
    g_fence_signaled = 0;
    render_frame_end();   /* tp_drain: the replacement goes into a NEW object */
    CHECK(render_debug_tex_forks() == forks0 + 1);
    GLuint now = render_debug_tex_gl(idx);
    CHECK(now != old && g_tex[now].alive && g_tex[now].w == 64);
    CHECK(g_tex[old].alive && !g_tex[old].deleted && tex_content(old) == old_content);
    CHECK(interp_retire_pending() > 0);
    InterpFallback why;
    CHECK(run_b(&why) == INTERP_REPLAYED);   /* the retained frame still samples the old object */
    CHECK(g_live_writes == 0);
    /* two more frames: the frame naming `old` is dropped, but the fence has not signalled */
    g_tp.active = 0;
    CHECK(captured_frame(41, 0) == 1);
    render_frame_end();
    CHECK(captured_frame(42, 0) == 1);
    render_frame_end();
    CHECK(!interp_active_texture_referenced(old));
    CHECK(g_tex[old].alive && !g_tex[old].deleted);
    g_fence_signaled = 1;
    render_frame_end();   /* interp_frame_maintenance */
    CHECK(g_tex[old].deleted);
    CHECK(interp_retire_pending() == 0 || !g_tex[old].alive);
}

/* 7. telemetry */
static void test_perf(void) {
    InterpPerf p;
    interp_perf_get(&p);
    CHECK(interp_perf_enabled());
    CHECK(p.submissions >= 8 && p.sealed >= 8 && p.eligible >= 5);
    CHECK(p.replays >= 6 && p.replayed >= 3 && p.fallbacks >= 4);
    CHECK(p.fallback[INTERP_FB_INVAL_GEN] >= 2 && p.fallback[INTERP_FB_CFG_GEN] >= 2 && p.fallback[INTERP_FB_UNCAPTURED_DEP] >= 1);
    CHECK(p.draws_captured > 0 && p.draws_replayed > 0 && p.nodes_kept > 0 && p.nodes_pruned > 0);
    CHECK(p.seeds_taken > 0 && p.tex_retired > 0 && p.tex_deleted > 0 && p.retire_deferred > 0);
    CHECK(p.replay_ns > 0 && p.submit_ns > 0 && p.seal_ns > 0);
    CHECK(p.gpu_samples > 0 && p.gpu_ns >= 250000);
    CHECK(p.arena_bytes_max > 0 && p.vtx_bytes_max > 0 && p.idx_bytes_max > 0);
    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (f) {
        interp_perf_report(f);
        CHECK(ftell(f) > 0);
        fclose(f);
    }
    interp_perf_reset();
    interp_perf_get(&p);
    CHECK(p.replays == 0);
}

int main(void) {
    setenv("ALBW_NO_PROGRAM_CACHE", "1", 1);
    setenv("ALBW_NO_PROGRAM_BIN", "1", 1);
    setenv("ALBW_NO_PREWARM", "1", 1);
    setenv("ALBW_INTERP", "1", 1);
    setenv("ALBW_INTERP_PERF", "1", 1);
    unsetenv("ALBW_NO_SPEC");
    unsetenv("ALBW_NO_GLSHADOW");
    init_mock_gl();
    CHECK(render_ready() == 1);
    CHECK(interp_enabled());

    /* load time (before any capture): LUTs, displays, texture bytes */
    float lut[128][2], fl[256][2];
    for (int i = 0; i < 128; i++) { lut[i][0] = (float)i / 128.0f; lut[i][1] = 0.001f; }
    for (int i = 0; i < 256; i++) { fl[i][0] = (float)i / 256.0f; fl[i][1] = 0.0f; }
    render_fog_lut_set(0x51515151u, lut);
    fraglight_lut_set(0x7777, (const float(*)[2])fl);
    render_display_register(g_disp_top, sizeof g_disp_top, TOP_W, TOP_H, RFMT_RGBA8);
    render_display_register(g_disp_bot, sizeof g_disp_bot, TOP_W, 320, RFMT_RGBA8);
    for (size_t i = 0; i < sizeof g_tex1; i++) g_tex1[i] = (uint8_t)(i * 7);
    for (size_t i = 0; i < sizeof g_tex2; i++) g_tex2[i] = (uint8_t)(i * 13 + 1);

    test_sandbox_and_exactness();
    test_c_identical_without_b();
    test_uncaptured_dependencies();
    test_concurrent_generations();
    test_texture_retirement();
    test_perf();

    if (g_failures) {
        fprintf(stderr, "interp_sandbox_test (%zu-bit): %d FAILED\n", sizeof(void *) * 8, g_failures);
        return 1;
    }
    printf("interp_sandbox_test (%zu-bit): ALL PASSED\n", sizeof(void *) * 8);
    return 0;
}
