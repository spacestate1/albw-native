/* Checks for native/compilefix/func_00383DF8.c: the selector (ARM r1 at entry) reaches 003838A8
 * (the matched source passed an uninitialised `in_r1` instead), and the call sequence follows the
 * EU 00383DD4 disassembly: 003838A8, 002C11E8 -> 0016898C(+0x1C), 002C11E8 -> 0016898C(+0x20),
 * 00169A80(+0x1C), 00168E9C(+0x1C, [+0x14], 0), 00169A80(+0x20), 00168E9C(+0x20, [+0x14], 0). */
#include <stdio.h>
#include <string.h>
#include "gameplay.h"
#include "lowmem.h"

void func_00383DF8(int param_1, unsigned int param_2);
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char log_[512];
static void logf_(const char *s, uint32_t a, uint32_t b, uint32_t c) {
    char t[64]; snprintf(t, sizeof t, "%s(%x,%x,%x) ", s, a, b, c); strncat(log_, t, sizeof log_ - strlen(log_) - 1);
}
static unsigned char *selres;
static void *seen_buf[2]; static int nconv;
unsigned char *func_003838A8(unsigned char *self, unsigned int sel) { logf_("A8", gp_u32(self), sel, 0); return selres; }
unsigned char *func_002C11E8(unsigned char *buf, unsigned char *src, int a, int b) {
    logf_("E8", src == selres, a, b); if (nconv < 2) seen_buf[nconv] = buf; nconv++; return buf + 4;
}
void func_0016898C(unsigned char *obj, unsigned char *v) { logf_("8C", gp_u32(obj), v == (unsigned char *)seen_buf[nconv - 1] + 4, 0); }
void func_00169A80(unsigned char *obj) { logf_("80", gp_u32(obj), 0, 0); }
void func_00168E9C(unsigned char *obj, unsigned char *v, unsigned int z) { logf_("9C", gp_u32(obj), gp_u32(v), z); }

int main(void) {
    char *self = lowalloc(0x40);
    selres = lowalloc(0x10);
    FLD(self, 0x14, uint32_t) = 0x1400; FLD(self, 0x1C, uint32_t) = 0x1C00; FLD(self, 0x20, uint32_t) = 0x2000;
    char want[512];
    for (unsigned sel = 0; sel <= 0x18; sel += 0x18) {
        log_[0] = 0; nconv = 0;
        func_00383DF8((int)gp_u32(self), sel);
        snprintf(want, sizeof want, "A8(%x,%x,0) E8(1,1,0) 8C(1c00,1,0) E8(1,1,0) 8C(2000,1,0) 80(1c00,0,0) "
                 "9C(1c00,1400,0) 80(2000,0,0) 9C(2000,1400,0) ", gp_u32(self), sel);
        CHECK(strcmp(log_, want) == 0);
        if (strcmp(log_, want)) printf("  got  %s\n  want %s\n", log_, want);
        CHECK(nconv == 2 && seen_buf[0] == seen_buf[1]);   /* one frame buffer, reused */
    }
    printf("selector383_test: %s (%d failures)\n", fails ? "FAILED" : "ok", fails);
    return fails != 0;
}
