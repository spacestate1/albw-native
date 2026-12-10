/* Host test of the render-then-present wrapper (native/sdk/render_early.c): the decompiled body,
 * the GSP / nngx calls and the sdk/gfx.c helpers are mocks that log each call, so the test checks
 * when the wrapper runs the bound list and which display buffers it swaps, in which order.
 *
 *   clang -std=gnu11 -O1 -Wall -Wextra -Werror native/sdk/render_early.c \
 *         native/sdk/test/render_early_test.c -o render_early_test && ./render_early_test */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../gfx_early.h"

uint32_t func_0032259C(int32_t *param_1, uint32_t param_2, uint32_t param_3);

/* ------------------------------------------------------------------ mocks */

enum { C_DECOMP = 1, C_FLUSH, C_RUN, C_ACTIVE, C_BIND, C_SWAP, C_MARK };
typedef struct { int kind; uint32_t a, b; } Call;
static Call g_log[64];
static int g_n;
static int g_enabled = 1, g_pending = 1;
static uint32_t g_decomp_ret;
static int32_t *g_decomp_self;
static uint32_t g_decomp_p2, g_decomp_p3;
static char g_devmem[16];

static void log_call(int kind, uint32_t a, uint32_t b) {
    if (g_n < (int)(sizeof g_log / sizeof g_log[0])) g_log[g_n] = (Call){kind, a, b};
    g_n++;
}

uint32_t func_0032259C__decomp(int32_t *param_1, uint32_t param_2, uint32_t param_3) {
    g_decomp_self = param_1, g_decomp_p2 = param_2, g_decomp_p3 = param_3;
    log_call(C_DECOMP, param_2, param_3);
    return g_decomp_ret;
}
void *func_0010EE40(void) { return g_devmem; }
uint32_t func_001022F4(void) { return sizeof g_devmem; }
uint32_t func_003E35DC(const void *addr, uint32_t size) {
    log_call(C_FLUSH, addr == g_devmem, size);
    return 0;
}
void func_00601390(void) { log_call(C_RUN, 0, 0); }
void func_005FEF2C(uint32_t display) { log_call(C_ACTIVE, display, 0); }
void func_005FF5DC(uint32_t id) { log_call(C_BIND, id, 0); }
void func_00601658(uint32_t display) { log_call(C_SWAP, display, 0); }
int albw_gfx_render_early_enabled(void) { return g_enabled; }
int albw_gfx_bound_has_pending(void) { return g_pending; }
void albw_gfx_mark_early_submission(uint32_t top, uint32_t bot) { log_call(C_MARK, top, bot); }

/* ------------------------------------------------------------------ helpers */

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static int32_t g_self[0x70];   /* the framework object, 0x1C0 bytes (fields up to 0x59, byte 0x18A) */

static void reset(void) {
    memset(g_log, 0, sizeof g_log);
    g_n = 0;
    g_enabled = 1, g_pending = 1, g_decomp_ret = 0;
    g_decomp_self = NULL;
    memset(g_self, 0, sizeof g_self);
    for (int i = 0; i < 3; i++) {
        g_self[0x4C + i] = 0x100 + i;   /* top */
        g_self[0x4F + i] = 0x200 + i;   /* bottom */
        g_self[0x57 + i] = 0x300 + i;   /* top right eye */
    }
    g_self[0x53] = 1;
}

static void set_gate(uint8_t v) { ((uint8_t *)g_self)[0x18A] = v; }

static int is(int k, int kind, uint32_t a, uint32_t b) {
    return k < g_n && g_log[k].kind == kind && g_log[k].a == a && g_log[k].b == b;
}

static void expect_passthrough(const char *what) {
    if (g_n != 1 || !is(0, C_DECOMP, 0x11, 0x22)) {
        fprintf(stderr, "FAIL %s: expected only the decompiled call, got %d calls\n", what, g_n);
        g_fail++;
    }
}

/* ------------------------------------------------------------------ tests */

static void test_boot_frame(void) {
    reset();
    g_self[0x53] = 0;
    g_decomp_ret = 0;
    CHECK(func_0032259C(g_self, 0x11, 0x22) == 0);
    expect_passthrough("frame 0");
    g_self[0x53] = -1;
    g_n = 0;
    func_0032259C(g_self, 0x11, 0x22);
    expect_passthrough("frames < 0");
}

static void test_normal_tick(void) {
    for (uint32_t i = 0; i < 3; i++) {
        reset();
        g_self[0x49] = (int32_t)i;
        g_self[0x53] = 3;
        g_decomp_ret = 0xABCD0000u + i;
        CHECK(func_0032259C(g_self, 0x11, 0x22) == 0xABCD0000u + i);
        CHECK(g_decomp_self == g_self && g_decomp_p2 == 0x11 && g_decomp_p3 == 0x22);
        CHECK(g_n == 11);
        CHECK(is(0, C_DECOMP, 0x11, 0x22));
        CHECK(is(1, C_FLUSH, 1, sizeof g_devmem));
        CHECK(is(2, C_RUN, 0, 0));
        CHECK(is(3, C_ACTIVE, 0x400, 0));
        CHECK(is(4, C_BIND, 0x100 + i, 0));
        CHECK(is(5, C_ACTIVE, 0x410, 0));
        CHECK(is(6, C_BIND, 0x300 + i, 0));
        CHECK(is(7, C_ACTIVE, 0x401, 0));
        CHECK(is(8, C_BIND, 0x200 + i, 0));
        CHECK(is(9, C_SWAP, 0x402, 0));
        CHECK(is(10, C_MARK, 0x100 + i, 0x200 + i));
    }
}

static void test_bottom_gate(void) {
    for (uint32_t i = 0; i < 3; i++) {
        reset();
        g_self[0x49] = (int32_t)i;
        set_gate(1);
        g_decomp_ret = 7;
        CHECK(func_0032259C(g_self, 0x11, 0x22) == 7);
        CHECK(g_n == 9);
        CHECK(is(0, C_DECOMP, 0x11, 0x22));
        CHECK(is(1, C_FLUSH, 1, sizeof g_devmem));
        CHECK(is(2, C_RUN, 0, 0));
        CHECK(is(3, C_ACTIVE, 0x400, 0));
        CHECK(is(4, C_BIND, 0x100 + i, 0));
        CHECK(is(5, C_ACTIVE, 0x410, 0));
        CHECK(is(6, C_BIND, 0x300 + i, 0));
        CHECK(is(7, C_SWAP, 0x400, 0));
        CHECK(is(8, C_MARK, 0x100 + i, 0));
        for (int k = 0; k < g_n; k++) CHECK(!(g_log[k].kind == C_ACTIVE && g_log[k].a == 0x401));
    }
    /* only the byte at +0x18A gates: its neighbours in the same word do not */
    reset();
    ((uint8_t *)g_self)[0x188] = 1;
    ((uint8_t *)g_self)[0x189] = 1;
    ((uint8_t *)g_self)[0x18B] = 1;
    func_0032259C(g_self, 0x11, 0x22);
    CHECK(g_n == 11 && is(9, C_SWAP, 0x402, 0));
}

static void test_already_drained(void) {
    reset();
    g_pending = 0;   /* HOME / sleep: 00322944 / 0032274C ran the list through 00322BF0 */
    g_decomp_ret = 3;
    CHECK(func_0032259C(g_self, 0x11, 0x22) == 3);
    expect_passthrough("drained");
}

static void test_disabled(void) {
    reset();
    g_enabled = 0;
    g_decomp_ret = 9;
    CHECK(func_0032259C(g_self, 0x11, 0x22) == 9);
    expect_passthrough("ALBW_RENDER_EARLY=0");
}

static void test_guards(void) {
    static const int32_t bad[] = {3, 4, 0x7FFFFFFF, -1, (int32_t)0x80000000};
    for (unsigned k = 0; k < sizeof bad / sizeof bad[0]; k++) {
        reset();
        g_self[0x49] = bad[k];
        g_decomp_ret = 5;
        CHECK(func_0032259C(g_self, 0x11, 0x22) == 5);
        expect_passthrough("slot out of range");
    }
    reset();
    g_decomp_ret = 0xFFFFFFFFu;
    CHECK(func_0032259C(NULL, 0x11, 0x22) == 0xFFFFFFFFu);
    expect_passthrough("NULL self");
    CHECK(g_decomp_self == NULL);
}

int main(void) {
    test_boot_frame();
    test_normal_tick();
    test_bottom_gate();
    test_already_drained();
    test_disabled();
    test_guards();
    if (g_fail) {
        fprintf(stderr, "render_early_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("render_early_test: OK\n");
    return 0;
}
