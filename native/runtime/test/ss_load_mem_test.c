/* A load gives its memory back (GitHub #163): the unpacked state (about 100 MB in the game) is freed before the
 * loaded game goes on, not at the next load. The real savestate.c and ss_ctx.c save and load a made-up game
 * (36 MB of memory), stacks and jumps included; the parts behind them (os, gfx, fs, render) are the stubs below.
 * After every step the process's own address space is what it was before the first load. A block this large (over
 * glibc's highest mmap threshold, 32 MB) is unmapped by free, so a reader left behind would crash here. Built -m32 and -m64 by tools/run_host_tests.sh.
 *   ss_load_mem_test <scratch folder> */
#include "../savestate.c"
#include "../../platform/memstat.h"
#include "ssbuf_block.inc"   /* the state streams (runtime/pmem.c) */

static const char *T;
static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); puts(""); fails++; } } while (0)

/* ---- the made-up game */
char albw_data[16];
static uint32_t game_value;                /* the one saved range */
static uint8_t heap[2][18u << 20], vram[1u << 20], arena[4096];
static uint8_t os_tls[64];
static int bad_renderer, converted;

const char *albw_exe_path(void) { static char p[4096]; snprintf(p, sizeof p, "%s/exe", T); return p; }
int albw_rom_usa(void) { return 0; }
int albw_vram_fixed(void) { return 1; }
int pmem_fixed(void) { return 1; }
void *pmem_area(int area, size_t *size) { (void)area; *size = sizeof arena; return arena; }
size_t pmem_arena_used(void) { return sizeof arena; }
void pmem_arena_restore(const void *p, size_t n) { memcpy(arena, p, n); }
int albw_os_ss_park_all(int ms, char *why, size_t n) { (void)ms; (void)why; (void)n; return 0; }
void albw_os_ss_release_all(void) {}
int albw_os_ss_persistent(void) { return 1; }
uintptr_t albw_os_ss_canary(void) { return albw_canary_get(); }
size_t albw_os_ss_main_tls_size(void) { return sizeof os_tls; }
void albw_os_ss_main_tls(void *p, size_t n, int restore) { if (restore) memcpy(os_tls, p, n); else memcpy(p, os_tls, n); }
void albw_os_ss_thr_layout(uint32_t *a, uint32_t *b, uint32_t *c) { *a = *b = *c = 0; }
void albw_os_ss_write(SsBuf *b) { ss_section(b, 1, os_tls, sizeof os_tls); }
int albw_os_ss_check(SsBuf *b, char *why, size_t n) { size_t k; (void)why; (void)n; return ss_get_section(b, 1, &k) ? 0 : -1; }
void albw_os_ss_load(SsBuf *b) { size_t k; memcpy(os_tls, ss_get_section(b, 1, &k), sizeof os_tls); }
void albw_gfx_vram(uint8_t **p, size_t *n) { *p = vram; *n = sizeof vram; }
void albw_gfx_ss_write(SsBuf *b) { (void)b; }
int albw_gfx_ss_check(SsBuf *b, char *why, size_t n) { (void)b; (void)why; (void)n; return 0; }
void albw_gfx_ss_load(SsBuf *b) { (void)b; }
void albw_fs_ss_write(SsBuf *b) { (void)b; }
int albw_fs_ss_check(SsBuf *b, char *why, size_t n) { (void)b; (void)why; (void)n; return 0; }
void albw_fs_ss_load(SsBuf *b) { (void)b; }
int albw_mem_ss_region(int i, uint8_t **p, uint32_t *n) { *p = heap[i]; *n = sizeof heap[i]; return 0; }
int albw_mem_ss_resize(int i, uint32_t n) { (void)i; (void)n; return 0; }
static size_t export8(void **out) { *out = calloc(1, 8); return 8; }
size_t light_ss_export(void **out) { return export8(out); }
int light_ss_check(const void *p, size_t n) { (void)p; (void)n; return 0; }
int light_ss_import(const void *p, size_t n) { (void)p; (void)n; return 0; }
size_t render_pool_export(void **out) { return export8(out); }
int render_pool_check(const void *p, size_t n) { (void)p; (void)n; return bad_renderer ? -1 : 0; }
int render_pool_import(const void *p, size_t n) { (void)p; (void)n; return 0; }
size_t fraglight_export(void **out) { return export8(out); }
int fraglight_check(const void *p, size_t n) { (void)p; (void)n; return 0; }
int fraglight_import(const void *p, size_t n) { (void)p; (void)n; return 0; }
size_t h3d_ss_state(void *p, size_t n, int restore) { (void)p; (void)n; (void)restore; return 8; }
void render_ss_loaded(void) {}
/* another build's state: ss_convert puts a new buffer in place of the one read */
int ss_convert(SsBuf *b, const SsLayout *l, const SsRangeInfo *r, int n, char *why, size_t wl) {
    (void)l; (void)r; (void)n; (void)why; (void)wl;
    uint8_t *p = malloc(b->n);
    if (!p) return -1;
    memcpy(p, b->p, b->n);
    free(b->p);
    b->p = p;
    converted++;
    return 0;
}
void ss_convert_write_trailer(SsBuf *b, const SsLayout *l, const SsRangeInfo *r, int n) { (void)b; (void)l; (void)r; (void)n; }
/* the state repairs find nothing to repair in the made-up memory: no ROM is read */
const char *albw_rom_path(void) { return ""; }
int albw_fs_romfs_read(uint64_t off, void *p, size_t n) { (void)off; (void)p; (void)n; return -1; }
void runtime_fatal(const char *fmt, ...) { puts(fmt); exit(3); }

/* ---- the steps. A load goes on from the saved step's frame: what must outlive it is static and volatile. */
typedef struct { char op; int slot; const char *want; } Step;   /* s save, l load, o make it another build's, b / g bad / good renderer data */
static const Step steps[] = {
    {'s', 0, "Saved"}, {'l', 0, "Loaded state 1"}, {'l', 0, "Loaded state 1"},              /* a load straight after a load */
    {'s', 1, "Saved"}, {'l', 1, "Loaded state 2"}, {'s', 1, "Saved"}, {'l', 0, "Loaded state 1"},   /* save straight after, slots */
    {'l', 2, "Cannot load state 3: empty"}, {'l', 1, "Loaded state 2"},
    {'b', 0, NULL}, {'l', 1, "Cannot load state 2: damaged state (renderer)"}, {'g', 0, NULL},      /* refused once unpacked */
    {'l', 1, "Loaded state 2"}, {'o', 0, NULL}, {'l', 0, "Loaded state 1"}, {'s', 0, "Saved"}, {'l', 0, "Loaded state 1"},
};
static volatile int at;
static volatile long base_kb;
static volatile uint32_t slot_value[SS_SLOTS];

static long vm_kb(void) { MemStat m; return mem_stat(&m) ? -1 : m.vm_kb; }

static void other_build(int slot) {   /* the file's build number changed (FileHdr) */
    char p[4096];
    FILE *f = albw_ss_slot_path(slot, p, sizeof p) ? NULL : fopen(p, "r+b");
    if (!f || fseek(f, offsetof(FileHdr, build), SEEK_SET) || fputc('x', f) == EOF || fclose(f)) { puts("cannot edit the state"); exit(2); }
}

static __attribute__((noinline)) void frames(void) {
    albw_ss_set_main_base((uintptr_t)__builtin_frame_address(0));
    while (at < (int)(sizeof steps / sizeof steps[0])) {
        const Step *s = &steps[at];
        if (s->op == 'b' || s->op == 'g') bad_renderer = s->op == 'b';
        else if (s->op == 'o') other_build(s->slot);
        else {
            if (s->op == 's') slot_value[s->slot] = game_value = 1000 + (uint32_t)at;
            else game_value = 7;
            heap[1][5] = (uint8_t)game_value;
            albw_ss_request(s->op == 's' ? SS_SAVE : SS_LOAD, s->slot);
            albw_ss_frame_point();
            s = &steps[at];   /* a load comes back here in the frame of the step that saved */
            int refused = !strncmp(s->want, "Cannot", 6);
            CHECK(!strncmp(albw_ss_note(), s->want, strlen(s->want)), "step %d: \"%s\", not \"%s\"", at, albw_ss_note(), s->want);
            CHECK(game_value == (refused ? 7 : slot_value[s->slot]) && heap[1][5] == (uint8_t)game_value,
                  "step %d: the game's memory is %u", at, game_value);
            long vm = vm_kb();
            if (!at) base_kb = vm;   /* after a first save: its one-time allocations are made */
            CHECK(vm > 0 && vm - base_kb < 4096, "step %d (%c %d): %ld MB of address space more than after the first save",
                  at, s->op, s->slot + 1, (vm - base_kb) / 1024);
        }
        at++;
    }
}

int main(int argc, char **argv) {
    char p[4096];
    if (argc != 2) return 2;
    T = argv[1];
    setenv("ALBW_STATE_DIR", T, 1);
    setenv("ALBW_SS_NO_ROMFS_REPAIR", "1", 1);   /* no mounted RomFS in albw_data */
    snprintf(p, sizeof p, "%s.ssmap", albw_exe_path());
    FILE *f = fopen(p, "w");
    if (!f || fprintf(f, "albw_data %lx\n%lx %lx game\n", (unsigned long)(uintptr_t)albw_data,
                      (unsigned long)(uintptr_t)&game_value, (unsigned long)sizeof game_value) < 0 || fclose(f)) return 2;
    if (!(f = fopen(albw_exe_path(), "w")) || fclose(f)) return 2;
    srand(1);
    for (size_t i = 0; i < sizeof heap[0]; i += 4096) heap[0][i] = (uint8_t)rand();
    frames();
    CHECK(converted == 1, "%d states converted, not 1", converted);
    printf("ss_load_mem_test (%zu-bit): %s (%d failures)\n", sizeof(size_t) * 8, fails ? "FAILED" : "ok", fails);
    return fails != 0;
}
