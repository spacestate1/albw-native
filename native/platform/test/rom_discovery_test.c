/* windows/loader.c pick_rom: a .3ds / .cci found next to ALBW.exe is used only when it is the European or American
 * A Link Between Worlds (its ALBW_ROMCODE block, cut out by tools/run_host_tests.sh). Made-up ROM headers.
 *   rom_discovery_test <scratch folder> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rom_code_block.inc"

static int g_fail;
static char path[4096];

/* <name> <product code> <1 = .3ds (NCSD, partition 0 at first_media * 0x200), 0 = bare NCCH> */
static const char *make(const char *dir, const char *name, const char *code, int ncsd, unsigned first_media) {
    static unsigned char b[0x8000];
    memset(b, 0, sizeof b);
    unsigned base = 0;
    if (ncsd) {
        memcpy(b + 0x100, "NCSD", 4);
        for (int i = 0; i < 4; i++) b[0x120 + i] = (unsigned char)(first_media >> (8 * i));
        base = first_media * 0x200;
    }
    if (base + 0x200 <= sizeof b) {
        memcpy(b + base + 0x100, "NCCH", 4);
        memcpy(b + base + 0x150, code, strlen(code));
    }
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(b, 1, sizeof b, f) != sizeof b || fclose(f)) { perror(path); exit(1); }
    return path;
}

static void want(const char *dir, const char *name, const char *code, int ncsd, unsigned first, int ok) {
    int got = rom_is_albw(make(dir, name, code, ncsd, first));
    if (got != ok) {
        fprintf(stderr, "rom_discovery_test: %s (%s): %d, expected %d\n", name, code, got, ok);
        g_fail++;
    }
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    const char *d = argv[1];
    want(d, "eu.3ds", "CTR-P-BZLP", 1, 0x20, 1);
    want(d, "us.3ds", "CTR-P-BZLE", 1, 0x20, 1);
    want(d, "us.cci", "CTR-P-BZLE", 1, 0x01, 1);
    want(d, "jp.3ds", "CTR-P-BZLJ", 1, 0x20, 0);          /* the game refuses these: not picked */
    want(d, "kr.3ds", "CTR-P-BZLK", 1, 0x20, 0);
    want(d, "other.3ds", "CTR-P-AJRE", 1, 0x20, 0);       /* another game */
    want(d, "cut.3ds", "CTR-P-BZLE", 1, 0x7FFF, 0);       /* partition 0 past the end of the file */
    want(d, "bare.cci", "CTR-P-BZLE", 0, 0, 1);           /* a bare NCCH (.cxi) renamed: the game opens it too */
    snprintf(path, sizeof path, "%s/empty.3ds", d);
    FILE *f = fopen(path, "wb");
    if (!f || fclose(f)) return 1;
    if (rom_is_albw(path)) { fprintf(stderr, "rom_discovery_test: an empty file was picked\n"); g_fail++; }
    snprintf(path, sizeof path, "%s/missing.3ds", d);
    if (rom_is_albw(path)) { fprintf(stderr, "rom_discovery_test: a missing file was picked\n"); g_fail++; }
    if (g_fail) return 1;
    puts("rom_discovery_test: ok");
    return 0;
}
