/* ss_convert.c symbol tables (GitHub #79): an unsized --defsym alias (tools/gen_names.py:
 * `func_004A12E0 sead_Framework_Run` -> STT_NOTYPE, st_size 0) took the span up to the next symbol
 * as its size, alignment padding included: 0x128 in one build, 0x12c in the next, and a state with
 * sead_Framework_Run on a saved stack was refused ("was running and changed in this build").
 *
 * Synthetic ELF32 and ELF64 symbol tables (built on -m32 and -m64 by tools/run_host_tests.sh):
 *   - a sized STT_FUNC (0x124) + co-located unsized aliases (listed BEFORE the function in the
 *     symbol table, so a stable sort keeps them first; STT_NOTYPE as GNU ld writes --defsym, and
 *     STT_FUNC st_size 0 as lld does in build/albw), next function at +0x128 / +0x12c;
 *   - a truly unsized label (no sized symbol at its address): the span to the next symbol;
 *   - an alias at a sized symbol's address but in another section: no inheritance;
 *   - an unsized STT_FUNC next to a sized STT_NOTYPE: only FUNC / OBJECT sizes are inherited;
 *   - an object alias in .rodata;
 *   - SHN_UNDEF / SHN_ABS / SHN_COMMON symbols at addresses inside a section: no symbols (they
 *     would cut the spans of the labels before them).
 * On 32-bit also end to end: the CODE writer's function size (self_func_of) and a return address
 * into the function mapped across the two builds (map_word), from a state whose CODE section
 * recorded the alias span (a build without the fix) and from one that recorded the real size;
 * a CODE record longer than the alias span (refused, not trimmed); a short CODE record whose
 * bytes end before an indirect call (after_call reads nothing past it); the state's SYMS trailer
 * at an unaligned address (old_image; the test is built with -fsanitize=alignment). */
#include "../ss_convert.c"

#include <stdio.h>

/* what ss_convert.c references from the rest of the runtime (only the 32-bit conversion) */
#if UINTPTR_MAX == 0xFFFFFFFFu
const char *albw_exe_path(void) { return "/nonexistent/albw"; }
void ss_section(SsBuf *b, uint32_t tag, const void *p, size_t n) { (void)b; (void)tag; (void)p; (void)n; }
int albw_mem_ss_region(int i, uint8_t **base, uint32_t *committed) { (void)i; (void)base; (void)committed; return -1; }
uint32_t g_ss_fp_tail_frame;
char albw_ss_fp_tail[1];
#endif

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fprintf(stderr, "ss_convert_test:%d: %s\n", __LINE__, #c); fails++; } } while (0)
#define CHECK_EQ(a, b, what) do { checks++; unsigned long long a_ = (a), b_ = (b); \
    if (a_ != b_) { fprintf(stderr, "ss_convert_test:%d: %s: got %#llx, want %#llx\n", __LINE__, what, a_, b_); fails++; } } while (0)

enum { TEXT = 1, RODATA = 2, TEXT2 = 3 };   /* section indices (st_shndx) */
#define TEXT_AT   0x00100000u
#define TEXT2_AT  0x00101000u
#define RODATA_AT 0x00200000u

typedef struct { const char *name; uint32_t value, size; int type, bind, shndx; } Spec;

/* one build: padding = where the function after func_004A12E0 starts (0x128 or 0x12c) */
static int specs(Spec *s, uint32_t padding) {
    int n = 0;
    s[n++] = (Spec){"", 0, 0, STT_NOTYPE, STB_LOCAL, SHN_UNDEF};
    s[n++] = (Spec){"framework.cpp", 0, 0, STT_FILE, STB_LOCAL, SHN_ABS};
    /* the aliases first: a stable sort by address alone keeps them before the function */
    s[n++] = (Spec){"sead_Framework_Run", TEXT_AT, 0, STT_NOTYPE, STB_GLOBAL, TEXT};
    s[n++] = (Spec){"sead_Framework_Run_alt", TEXT_AT, 0, STT_NOTYPE, STB_GLOBAL, TEXT};
    /* lld's --defsym alias of a function: STT_FUNC, st_size 0 (build/albw: sead_Framework_Run) */
    s[n++] = (Spec){"sead_Framework_Run_lld", TEXT_AT, 0, STT_FUNC, STB_GLOBAL, TEXT};
    s[n++] = (Spec){"func_004A12E0", TEXT_AT, 0x124, STT_FUNC, STB_GLOBAL, TEXT};
    s[n++] = (Spec){"func_004A1408", TEXT_AT + padding, 0x40, STT_FUNC, STB_GLOBAL, TEXT};
    /* a truly unsized label (asm): up to the next symbol */
    s[n++] = (Spec){"asm_label", TEXT_AT + 0x200, 0, STT_NOTYPE, STB_GLOBAL, TEXT};
    /* not symbols of the image: an undefined reference, an absolute value and a common block whose
     * values fall inside .text / .rodata (they would cut asm_label / str_label short) */
    s[n++] = (Spec){"undef_ref", TEXT_AT + 0x240, 0, STT_FUNC, STB_GLOBAL, SHN_UNDEF};
    s[n++] = (Spec){"abs_value", TEXT_AT + 0x240, 0, STT_NOTYPE, STB_GLOBAL, SHN_ABS};
    s[n++] = (Spec){"common_buf", RODATA_AT + 0x100, 0x10, STT_OBJECT, STB_GLOBAL, SHN_COMMON};
    s[n++] = (Spec){"after_label", TEXT_AT + 0x280, 0x10, STT_FUNC, STB_GLOBAL, TEXT};
    /* a sized STT_NOTYPE does not give its size to an unsized STT_FUNC */
    s[n++] = (Spec){"asm_func", TEXT_AT + 0x400, 0, STT_FUNC, STB_GLOBAL, TEXT};
    s[n++] = (Spec){"sized_notype", TEXT_AT + 0x400, 0x8, STT_NOTYPE, STB_GLOBAL, TEXT};
    s[n++] = (Spec){"after_asm_func", TEXT_AT + 0x480, 0x10, STT_FUNC, STB_GLOBAL, TEXT};
    /* the end label of .text (section TEXT) at the start of the next section: not an alias of
     * the sized function there (another section), the span to the next symbol */
    s[n++] = (Spec){"text_end", TEXT2_AT, 0, STT_NOTYPE, STB_GLOBAL, TEXT};
    s[n++] = (Spec){"text2_func", TEXT2_AT, 0x20, STT_FUNC, STB_GLOBAL, TEXT2};
    s[n++] = (Spec){"text2_next", TEXT2_AT + 0x100, 0x20, STT_FUNC, STB_GLOBAL, TEXT2};
    /* an object and its alias in .rodata */
    s[n++] = (Spec){"obj_alias", RODATA_AT, 0, STT_NOTYPE, STB_GLOBAL, RODATA};
    s[n++] = (Spec){"obj_table", RODATA_AT, 0x30, STT_OBJECT, STB_GLOBAL, RODATA};
    s[n++] = (Spec){"str_label", RODATA_AT + 0x40, 0, STT_NOTYPE, STB_GLOBAL, RODATA};
    return n;
}

static char g_strtab[1024];
static uint32_t g_strn;
static Elf32_Sym g_t32[32];   /* the last ELF32 table build_image made (the SYMS trailer test) */
static int g_nt32 __attribute__((unused));

static uint32_t add_str(const char *s) {
    if (!g_strn) g_strn = 1;   /* index 0: the empty name */
    if (!*s) return 0;
    uint32_t o = g_strn;
    size_t l = strlen(s) + 1;
    memcpy(g_strtab + o, s, l);
    g_strn += (uint32_t)l;
    return o;
}

static void sections(Image *im, uint32_t text_at, uint32_t text2_at) {
    im->nsec = 3;
    im->sec[0] = (Sec){text_at, 0x1000, SHF_ALLOC | SHF_EXECINSTR, ".text"};
    im->sec[1] = (Sec){RODATA_AT, 0x1000, SHF_ALLOC, ".rodata"};
    im->sec[2] = (Sec){text2_at, 0x1000, SHF_ALLOC | SHF_EXECINSTR, ".text.other"};
}

/* an image of one build: ELF32 or ELF64 symbol table; text_at relocates .text (with every
 * symbol in it) - the end-to-end test puts the current build's .text in real memory */
static int build_image(Image *im, int elf64, uint32_t padding, uint32_t text_at) {
    Spec s[32];
    int n = specs(s, padding);
    memset(im, 0, sizeof *im);
    g_strn = 0;
    sections(im, text_at, text_at + (TEXT2_AT - TEXT_AT));
    Elf32_Sym *t32 = g_t32;
    static Elf64_Sym t64[32];
    for (int i = 0; i < n; i++) {
        uint32_t v = s[i].value;
        if (v >= TEXT_AT && v < RODATA_AT) v = v - TEXT_AT + text_at;
        uint32_t nm = add_str(s[i].name);
        unsigned char info = (unsigned char)((s[i].bind << 4) | s[i].type);
        if (elf64) t64[i] = (Elf64_Sym){nm, info, 0, (uint16_t)s[i].shndx, v, s[i].size};
        else t32[i] = (Elf32_Sym){nm, v, s[i].size, info, 0, (uint16_t)s[i].shndx};
    }
    if (!elf64) g_nt32 = n;
    char *str = malloc(g_strn);   /* the image's names point into it: kept for the test's life */
    if (!str) return -1;
    memcpy(str, g_strtab, g_strn);
    if (elf64) {
#ifdef SS_CONVERT_HAVE_SYMS64
        return image_syms64(im, t64, (uint32_t)n, str, g_strn);
#else
        fprintf(stderr, "ss_convert_test: no ELF64 symbol tables in this ss_convert.c\n");
        return -1;
#endif
    }
    return image_syms(im, t32, (uint32_t)n, str, g_strn);
}

static const Sym *by_name(const Image *im, const char *name) {
    for (int i = 0; i < im->nsym; i++)
        if (!strcmp(im->sym[i].name, name)) return &im->sym[i];
    return NULL;
}

static uint32_t size_of(const Image *im, const char *name) {
    const Sym *s = by_name(im, name);
    return s ? s->size : 0xDEADu;
}

/* what the CODE writer and the stack conversion see at address a: the first executable symbol
 * that holds a (self_func_of / map_word walk sym_at's aliases in order) */
static const Sym *func_at(const Image *im, uint32_t a) {
    int f, k = sym_at(im, a, &f);
    for (int i = 0; i < k; i++) {
        const Sym *s = &im->sym[f + i];
        if (s->exec && a - s->addr < s->size) return s;
    }
    return NULL;
}

static void free_image(Image *im) {
    free(im->sym);
    free(im->hash);
    im->sym = NULL;
    im->hash = NULL;
}

static void test_tables(int elf64) {
    const char *cls = elf64 ? "ELF64" : "ELF32";
    Image a, b;
    if (build_image(&a, elf64, 0x128, TEXT_AT) || build_image(&b, elf64, 0x12c, TEXT_AT)) {
        fprintf(stderr, "ss_convert_test: %s: image_syms failed\n", cls);
        fails++;
        return;
    }
    /* the aliases have the function's own size in both builds, not 0x128 / 0x12c */
    CHECK_EQ(size_of(&a, "func_004A12E0"), 0x124, "func_004A12E0 size (padding 0x128)");
    CHECK_EQ(size_of(&a, "sead_Framework_Run"), 0x124, "sead_Framework_Run size (padding 0x128)");
    CHECK_EQ(size_of(&b, "sead_Framework_Run"), 0x124, "sead_Framework_Run size (padding 0x12c)");
    CHECK_EQ(size_of(&a, "sead_Framework_Run_alt"), 0x124, "second alias size (padding 0x128)");
    CHECK_EQ(size_of(&b, "sead_Framework_Run_alt"), 0x124, "second alias size (padding 0x12c)");
    CHECK_EQ(size_of(&a, "sead_Framework_Run_lld"), 0x124, "STT_FUNC st_size 0 alias (padding 0x128)");
    CHECK_EQ(size_of(&b, "sead_Framework_Run_lld"), 0x124, "STT_FUNC st_size 0 alias (padding 0x12c)");
    CHECK_EQ(size_of(&a, "sead_Framework_Run"), size_of(&b, "sead_Framework_Run"), "alias size across builds");
    /* the function's symbol comes first at its address, whatever the symbol-table order */
    const Sym *fa = func_at(&a, TEXT_AT + 0x11), *fb = func_at(&b, TEXT_AT + 0x11);
    CHECK(fa && fb);
    if (fa && fb) {
        CHECK(!strcmp(fa->name, "func_004A12E0"));
        CHECK_EQ(fa->size, 0x124, "function at a return address (padding 0x128)");
        CHECK_EQ(fb->size, 0x124, "function at a return address (padding 0x12c)");
    }
    /* the padding after the function belongs to no function */
    CHECK(func_at(&a, TEXT_AT + 0x125) == NULL);
    CHECK(func_at(&b, TEXT_AT + 0x128) == NULL);
    /* the symbols at one address: the sized one, then the aliases in symbol-table order */
    int f, k = sym_at(&a, TEXT_AT + 4, &f);
    CHECK_EQ(k, 4, "symbols at func_004A12E0");
    if (k == 4) {
        CHECK(!strcmp(a.sym[f].name, "func_004A12E0"));
        CHECK(!strcmp(a.sym[f + 1].name, "sead_Framework_Run"));
        CHECK(!strcmp(a.sym[f + 2].name, "sead_Framework_Run_alt"));
        CHECK(!strcmp(a.sym[f + 3].name, "sead_Framework_Run_lld"));
    }
    /* truly unsized: the span to the next symbol */
    CHECK_EQ(size_of(&a, "asm_label"), 0x80, "unsized label (no sized symbol at its address)");
    /* only STT_FUNC / STT_OBJECT sizes are inherited */
    CHECK_EQ(size_of(&a, "sized_notype"), 0x8, "sized STT_NOTYPE keeps its size");
    CHECK_EQ(size_of(&a, "asm_func"), 0x80, "unsized STT_FUNC beside a sized STT_NOTYPE");
    /* another section: no inheritance */
    CHECK_EQ(size_of(&a, "text2_func"), 0x20, "text2_func size");
    CHECK_EQ(size_of(&a, "text_end"), 0x100, "label of another section at text2_func's address");
    /* an object alias */
    CHECK_EQ(size_of(&a, "obj_alias"), 0x30, "object alias size");
    const Sym *oa = by_name(&a, "obj_alias");
    CHECK(oa && oa->sized);
    CHECK_EQ(size_of(&a, "str_label"), 0x1000 - 0x40, "unsized label up to the section end");
    /* SHN_UNDEF / SHN_ABS / SHN_COMMON: not in the image */
    CHECK(by_name(&a, "undef_ref") == NULL);
    CHECK(by_name(&a, "abs_value") == NULL);
    CHECK(by_name(&a, "common_buf") == NULL);
    /* aliases are still found by name (the conversion maps by name + file) */
    Sym key = {0};
    key.name = "sead_Framework_Run";
    const Sym *ka = find_key(&a, &key), *kb = find_key(&b, &key);
    CHECK(ka && kb && ka->size == kb->size);
    free_image(&a);
    free_image(&b);
}

#if UINTPTR_MAX == 0xFFFFFFFFu
/* the function's bytes: push ebp; mov ebp, esp; sub $0x10, esp; ...; call rel32 at +0x0c
 * (return address +0x11); nops up to 0x124, int3 padding after */
static void fill_code(uint8_t *p, uint32_t len) {
    static const uint8_t pro[] = {0x55, 0x89, 0xE5, 0x83, 0xEC, 0x10};
    memset(p, 0xCC, len);
    memset(p, 0x90, 0x124);
    memcpy(p, pro, sizeof pro);
    p[0x0C] = 0xE8;
    uint32_t rel = 0x7000;   /* a callee no symbol covers: callsite_map has nothing to go by */
    memcpy(p + 0x0D, &rel, 4);
    p[0x123] = 0xC3;
}

/* the CODE writer: the function's size, not the alias span */
static void test_code_writer(void) {
    Image a;
    if (build_image(&a, 0, 0x128, TEXT_AT)) { fails++; return; }
    g_self = a;
    g_self_ok = 1;
    uint32_t st = 0, sz = self_func_of(TEXT_AT + 0x11, &st);
    CHECK_EQ(st, TEXT_AT, "self_func_of start");
    CHECK_EQ(sz, 0x124, "self_func_of size (the CODE section's bytes)");
    free_image(&g_self);
    g_self_ok = -1;
}

/* a return address into func_004A12E0 on a saved stack, old build padding 0x128, current build
 * padding 0x12c (in real memory: same_code reads the current code); recorded: the CODE size the
 * old build's writer used (0x128 = an unfixed build's alias span, 0x124 = the function) */
static void test_return_address(uint32_t recorded) {
    static uint8_t cur_mem[0x3000] __attribute__((aligned(16)));
    uint32_t cur_text = (uint32_t)(uintptr_t)cur_mem;
    Conv c;
    memset(&c, 0, sizeof c);
    Image cur;
    if (build_image(&c.old, 0, 0x128, TEXT_AT) || build_image(&cur, 0, 0x12c, cur_text)) { fails++; return; }
    c.cur = &cur;
    c.old_lo = TEXT_AT;
    c.old_hi = TEXT2_AT + 0x1000;
    fill_code(cur_mem, 0x200);
    uint8_t rec[8 + 0x128];
    memcpy(rec, &(uint32_t){TEXT_AT}, 4);
    memcpy(rec + 4, &recorded, 4);
    fill_code(rec + 8, 0x128);
    c.old.code = rec;
    c.old.code_n = 8 + recorded;
    uint8_t slot[4];
    uint32_t v = TEXT_AT + 0x11, w = map_word(&c, slot, v, P_STACK);
    char what[96];
    snprintf(what, sizeof what, "return address mapped (CODE recorded %#x bytes)", recorded);
    CHECK_EQ(w, cur_text + 0x11, what);
    CHECK_EQ(c.err, 0, "no refusal");
    if (c.err) fprintf(stderr, "  refused: %s\n", c.why);
    free_image(&c.old);
    free_image(&cur);
}

/* a state whose CODE record of func_004A12E0 is 0x1124 bytes, the next symbol at +0x128: not an
 * unfixed build's alias span (0x128), so not trimmed to the function: a live return address into
 * it is refused */
static void test_bad_record(void) {
    static uint8_t cur_mem[0x3000] __attribute__((aligned(16)));
    static uint8_t rec[8 + 0x1124];
    uint32_t cur_text = (uint32_t)(uintptr_t)cur_mem, recorded = 0x1124;
    Conv c;
    memset(&c, 0, sizeof c);
    Image cur;
    if (build_image(&c.old, 0, 0x128, TEXT_AT) || build_image(&cur, 0, 0x12c, cur_text)) { fails++; return; }
    c.cur = &cur;
    c.old_lo = TEXT_AT;
    c.old_hi = TEXT2_AT + 0x1000;
    fill_code(cur_mem, 0x200);
    memset(rec, 0xCC, sizeof rec);
    memcpy(rec, &(uint32_t){TEXT_AT}, 4);
    memcpy(rec + 4, &recorded, 4);
    fill_code(rec + 8, 0x128);
    c.old.code = rec;
    c.old.code_n = sizeof rec;
    uint8_t slot[4];
    uint32_t v = TEXT_AT + 0x11, w = map_word(&c, slot, v, P_STACK);
    CHECK_EQ(w, v, "return address left unmapped (CODE record 0x1124, next symbol at +0x128)");
    CHECK_EQ(c.err, 1, "refused");
    CHECK(strstr(c.why, "code record") != NULL);
    free_image(&c.old);
    free_image(&cur);
}

/* the PIC `call <next instruction>` (E8 00 00 00 00) of an oversized CODE record: a stale word,
 * passed through untouched before the record's size is judged */
static void test_pic_in_bad_record(void) {
    static uint8_t cur_mem[0x3000] __attribute__((aligned(16)));
    static uint8_t rec[8 + 0x1124];
    uint32_t cur_text = (uint32_t)(uintptr_t)cur_mem, recorded = 0x1124;
    Conv c;
    memset(&c, 0, sizeof c);
    Image cur;
    if (build_image(&c.old, 0, 0x128, TEXT_AT) || build_image(&cur, 0, 0x12c, cur_text)) { fails++; return; }
    c.cur = &cur;
    c.old_lo = TEXT_AT;
    c.old_hi = TEXT2_AT + 0x1000;
    fill_code(cur_mem, 0x200);
    memset(rec, 0xCC, sizeof rec);
    memcpy(rec, &(uint32_t){TEXT_AT}, 4);
    memcpy(rec + 4, &recorded, 4);
    fill_code(rec + 8, 0x128);
    rec[8 + 0x20] = 0xE8;   /* call +0 at +0x20: returns to +0x25 */
    memset(rec + 8 + 0x21, 0, 4);
    c.old.code = rec;
    c.old.code_n = sizeof rec;
    uint8_t slot[4];
    uint32_t v = TEXT_AT + 0x25, w = map_word(&c, slot, v, P_STACK);
    CHECK_EQ(w, v, "PIC return word in an oversized CODE record kept");
    CHECK_EQ(c.err, 0, "no refusal for the PIC word");
    free_image(&c.old);
    free_image(&cur);
}

/* an indirect call (ff /2) ending at +0x20 lies past a 0x10-byte CODE record: after_call does not
 * read it, so the word is not a return address of the recorded code */
static void test_short_record(void) {
    uint8_t code[0x40];
    memset(code, 0x90, sizeof code);
    code[0x1E] = 0xFF;   /* call *(%eax) */
    code[0x1F] = 0x10;
    CHECK_EQ(after_call(code, 0x1000, 0x40, 0x1020), 1, "indirect call inside the record");
    CHECK_EQ(after_call(code, 0x1000, 0x10, 0x1020), 0, "indirect call past a short record");
    CHECK_EQ(after_call(code, 0x1000, 0x10, 0x1011), 0, "one byte past a short record");

    static uint8_t cur_mem[0x3000] __attribute__((aligned(16)));
    uint32_t cur_text = (uint32_t)(uintptr_t)cur_mem, recorded = 0x10;
    Conv c;
    memset(&c, 0, sizeof c);
    Image cur;
    if (build_image(&c.old, 0, 0x128, TEXT_AT) || build_image(&cur, 0, 0x12c, cur_text)) { fails++; return; }
    c.cur = &cur;
    c.old_lo = TEXT_AT;
    c.old_hi = TEXT2_AT + 0x1000;
    fill_code(cur_mem, 0x200);
    uint8_t rec[8 + 0x40];
    memcpy(rec, &(uint32_t){TEXT_AT}, 4);
    memcpy(rec + 4, &recorded, 4);
    memcpy(rec + 8, code, sizeof code);   /* bytes after the record: what an over-read would see */
    c.old.code = rec;
    c.old.code_n = 8 + recorded;
    uint8_t slot[4];
    uint32_t v = TEXT_AT + 0x20, w = map_word(&c, slot, v, P_STACK);
    CHECK_EQ(w, v, "word past a short CODE record kept");
    CHECK_EQ(c.err, 0, "no refusal for a word past a short CODE record");
    free_image(&c.old);
    free_image(&cur);
}

/* the state's SYMS trailer at an odd address (it follows other trailer sections byte for byte) */
static void test_unaligned_syms(void) {
    Image tmp;
    if (build_image(&tmp, 0, 0x128, TEXT_AT)) { fails++; return; }
    static uint8_t buf[1 + 4 + 3 * sizeof(Sec) + 4 + sizeof g_t32 + 4 + sizeof g_strtab];
    uint8_t *p = buf + 1, *q = p;
    uint32_t nsec = (uint32_t)tmp.nsec, nsym = (uint32_t)g_nt32, strn = g_strn;
    memcpy(q, &nsec, 4); q += 4;
    memcpy(q, tmp.sec, nsec * sizeof(Sec)); q += nsec * sizeof(Sec);
    memcpy(q, &nsym, 4); q += 4;
    memcpy(q, g_t32, nsym * sizeof(Elf32_Sym)); q += nsym * sizeof(Elf32_Sym);
    memcpy(q, &strn, 4); q += 4;
    memcpy(q, g_strtab, strn); q += strn;
    static Parse ps;
    memset(&ps, 0, sizeof ps);
    ps.syms = p;
    ps.syms_n = (size_t)(q - p);
    Conv c;
    memset(&c, 0, sizeof c);
    CHECK_EQ(old_image(&c, &ps), 0, "old_image of an unaligned SYMS trailer");
    CHECK_EQ(c.old.nsym, tmp.nsym, "symbols read from the unaligned trailer");
    CHECK_EQ(size_of(&c.old, "sead_Framework_Run"), 0x124, "alias size from the unaligned trailer");
    CHECK_EQ(size_of(&c.old, "asm_label"), 0x80, "label span from the unaligned trailer");
    free_image(&c.old);
    free_image(&tmp);
}

static void fill_sym_code(uint8_t *p, uint32_t len, uint32_t code_sz, uint8_t sub_imm,
                          uint32_t self_addr, uint32_t call_off, uint32_t target_addr) {
    uint8_t pro[6] = {0x55, 0x89, 0xE5, 0x83, 0xEC, sub_imm};
    memset(p, 0xCC, len);
    memset(p, 0x90, code_sz);
    memcpy(p, pro, sizeof pro);
    p[call_off] = 0xE8;
    uint32_t rel = target_addr - (self_addr + call_off + 5);
    memcpy(p + call_off + 1, &rel, 4);
    p[code_sz - 1] = 0xC3;
}

static int make_custom_image(Image *im, const Spec *sp, int n, uint32_t text_at, char **str_out) {
    memset(im, 0, sizeof *im);
    g_strn = 0;
    sections(im, text_at, text_at + (TEXT2_AT - TEXT_AT));
    Elf32_Sym t32[16];
    for (int i = 0; i < n; i++) {
        uint32_t nm = add_str(sp[i].name);
        unsigned char info = (unsigned char)((sp[i].bind << 4) | sp[i].type);
        t32[i] = (Elf32_Sym){nm, sp[i].value, sp[i].size, info, 0, (uint16_t)sp[i].shndx};
    }
    char *str = malloc(g_strn);
    if (!str) return -1;
    memcpy(str, g_strtab, g_strn);
    if (image_syms(im, t32, (uint32_t)n, str, g_strn)) { free(str); return -1; }
    *str_out = str;
    return 0;
}

enum {
    WRAP_OK_SIZED = 0,
    WRAP_OK_UNSIZED,
    WRAP_CALLSITE_PRIO,
    WRAP_REFUSE_STACK_SETUP,
    WRAP_REFUSE_OPCODE,
    WRAP_REFUSE_CHANGED_WRAPPER,
    WRAP_REFUSE_PUSH_IN_NOP,
    WRAP_REFUSE_SUB_IMM32,
    WRAP_OK_PIC_GOT_9090,
    WRAP_REFUSE_ESP_DISP,
    WRAP_REFUSE_EBP_DISP,
    WRAP_OK_PIC_CALL_PRE_SUB,
    WRAP_CALLSITE_PIC_PRE_SUB,
    WRAP_REFUSE_REG_FRAME,
    WRAP_REFUSE_MOV_ESP_IMM,
    WRAP_REFUSE_EBP_SIB_DISP,
    WRAP_REFUSE_PIC_CALL_ZERO,
    WRAP_REFUSE_PIC_CALL_OTHER,
    WRAP_REFUSE_PIC_CALL_SWAP,
    WRAP_REFUSE_PIC_GOT_SKEW,
    WRAP_REFUSE_LEA_SUB,
    WRAP_REFUSE_BODY_CONST,
    WRAP_REFUSE_BODY_CALL_SWAP,
    WRAP_OK_BODY_DATA_SYM,
};

/* Pre-wrap & post-wrap saved return addresses when func_004A12E0 is wrapped in native/wraps.txt
 * with func_004A12E0__decomp exported by tools/link.sh --add-symbol. */
static void test_wrapped_decomp_return(int mode) {
    static uint8_t cur_mem[0x3000] __attribute__((aligned(16)));
    uint32_t cur_text = (uint32_t)(uintptr_t)cur_mem;
    static const uint32_t decomp_off = 0x500, helper_off_old = 0x800, helper_off_cur = 0x900;
    int is_post_wrap = (mode == WRAP_REFUSE_CHANGED_WRAPPER);
    int is_pic_pre_sub = (mode == WRAP_OK_PIC_CALL_PRE_SUB || mode == WRAP_CALLSITE_PIC_PRE_SUB ||
                          mode == WRAP_REFUSE_PIC_CALL_ZERO || mode == WRAP_REFUSE_PIC_CALL_OTHER ||
                          mode == WRAP_REFUSE_PIC_CALL_SWAP || mode == WRAP_REFUSE_PIC_GOT_SKEW);
    int unsym_callee = (mode == WRAP_REFUSE_OPCODE || mode == WRAP_REFUSE_PUSH_IN_NOP ||
                        mode == WRAP_REFUSE_SUB_IMM32 || mode == WRAP_REFUSE_ESP_DISP ||
                        mode == WRAP_REFUSE_EBP_DISP || mode == WRAP_OK_PIC_CALL_PRE_SUB ||
                        mode == WRAP_REFUSE_REG_FRAME || mode == WRAP_REFUSE_MOV_ESP_IMM ||
                        mode == WRAP_REFUSE_EBP_SIB_DISP || mode == WRAP_REFUSE_PIC_CALL_ZERO ||
                        mode == WRAP_REFUSE_PIC_CALL_OTHER || mode == WRAP_REFUSE_PIC_CALL_SWAP ||
                        mode == WRAP_REFUSE_PIC_GOT_SKEW || mode == WRAP_REFUSE_BODY_CONST ||
                        mode == WRAP_REFUSE_BODY_CALL_SWAP);
    uint32_t old_sz = is_post_wrap ? 0x40u : 0x124u;
    /* 0x128: __decomp differs in size, so only the callsite fallback (callsite_map) can map */
    uint32_t cur_decomp_sz = (mode == WRAP_CALLSITE_PRIO || mode == WRAP_CALLSITE_PIC_PRE_SUB ||
                              mode == WRAP_REFUSE_LEA_SUB) ? 0x128u : 0x124u;

    Conv c;
    memset(&c, 0, sizeof c);
    char *old_str = NULL, *cur_str = NULL;
    uint32_t old_target = unsym_callee ? (TEXT_AT + 0x7011u)
                        : is_post_wrap ? (TEXT_AT + decomp_off) : (TEXT_AT + helper_off_old);
    Spec old_sp[5] = {
        {"", 0, 0, STT_NOTYPE, STB_LOCAL, SHN_UNDEF},
        {"func_004A12E0", TEXT_AT, old_sz, STT_FUNC, STB_GLOBAL, TEXT},
        {"func_004A12E0__decomp", TEXT_AT + decomp_off, 0x124u, STT_FUNC, STB_GLOBAL, TEXT},
        {"helper_fn", TEXT_AT + helper_off_old, 0x20u, STT_FUNC, STB_GLOBAL, TEXT},
        {"__x86.get_pc_thunk.bx", TEXT_AT + 0xA00u, 4u, STT_FUNC, STB_GLOBAL, TEXT},
    };
    Spec cur_sp[6] = {
        {"", 0, 0, STT_NOTYPE, STB_LOCAL, SHN_UNDEF},
        {"func_004A12E0", cur_text, 0x40u, STT_FUNC, STB_GLOBAL, TEXT},
        {"func_004A12E0__decomp", cur_text + decomp_off,
         (mode == WRAP_OK_UNSIZED) ? 0u : cur_decomp_sz, STT_FUNC, STB_GLOBAL, TEXT},
        {"after_decomp", cur_text + decomp_off + 0x140u, 0x20u, STT_FUNC, STB_GLOBAL, TEXT},
        {"helper_fn", cur_text + helper_off_cur, 0x20u, STT_FUNC, STB_GLOBAL, TEXT},
        {"__x86.get_pc_thunk.bx", cur_text + 0xA00u, 4u, STT_FUNC, STB_GLOBAL, TEXT},
    };
    Image cur;
    memset(&cur, 0, sizeof cur);
    if (make_custom_image(&c.old, old_sp, 5, TEXT_AT, &old_str) ||
        make_custom_image(&cur, cur_sp, 6, cur_text, &cur_str)) {
        fails++;
        free(old_str);
        free(cur_str);
        free_image(&c.old);
        free_image(&cur);
        return;
    }
    /* GOTs placed so the PIC fixtures' `add $0x9090 -> $0x290a0, %ebx` is exactly the GOT's move
     * relative to the function (old at TEXT_AT, new __decomp at cur_text + decomp_off), and a .data
     * holding the GOT-relative operand `0x9090 -> 0x29090(%ebx)` in both builds */
    uint32_t got_o = 0x00300000u, got_n = got_o + 0x20010u + (cur_text + decomp_off - TEXT_AT);
    c.old.sec[c.old.nsec++] = (Sec){got_o, 0x100, SHF_ALLOC, ".got.plt"};
    c.old.sec[c.old.nsec++] = (Sec){got_o + 0x9090u, 0x100, SHF_ALLOC, ".data"};
    cur.sec[cur.nsec++] = (Sec){got_n, 0x100, SHF_ALLOC, ".got.plt"};
    cur.sec[cur.nsec++] = (Sec){got_n + 0x29090u, 0x100, SHF_ALLOC, ".data"};
    c.cur = &cur;
    c.old_lo = TEXT_AT;
    c.old_hi = TEXT2_AT + 0x1000;

    /* New wrapper shares the same prologue and calls helper_fn at +0x0C (or __decomp for post-wrap). */
    fill_sym_code(cur_mem, 0x40, 0x40, 0x10, cur_text, 0x0C,
                  is_post_wrap ? (cur_text + decomp_off) : (cur_text + helper_off_cur));
    cur_mem[0x20] = 0x89;   /* differs from old wrapper (and simulates swapped %ebp/%edi after call) */

    uint32_t old_call_off = is_pic_pre_sub ? 0x14u : 0x0Cu;
    uint32_t decomp_call_off = (mode == WRAP_CALLSITE_PRIO) ? 0x10u
                             : (mode == WRAP_CALLSITE_PIC_PRE_SUB) ? 0x18u : old_call_off;
    uint32_t decomp_target = unsym_callee ? (cur_text + decomp_off + 0x7011u)
                                          : (cur_text + helper_off_cur);
    fill_sym_code(cur_mem + decomp_off, 0x140, cur_decomp_sz,
                  (mode == WRAP_REFUSE_STACK_SETUP) ? 0x18 : 0x10,
                  cur_text + decomp_off, decomp_call_off, decomp_target);

    static uint8_t rec[8 + 0x124] __attribute__((aligned(4)));
    memcpy(rec, &(uint32_t){TEXT_AT}, 4);
    memcpy(rec + 4, &old_sz, 4);
    fill_sym_code(rec + 8, old_sz, old_sz, 0x10, TEXT_AT, old_call_off, old_target);
    if (mode == WRAP_REFUSE_OPCODE) cur_mem[decomp_off + 8] ^= 0xFF; /* NOP 0x90 -> 0x6F */
    if (mode == WRAP_REFUSE_PUSH_IN_NOP) cur_mem[decomp_off + 6] = 0x53; /* NOP -> push %ebx */
    if (mode == WRAP_REFUSE_SUB_IMM32) {
        static const uint8_t s0[6] = {0x81, 0xEC, 0x00, 0x01, 0x00, 0x00}; /* sub $0x100, %esp */
        static const uint8_t s1[6] = {0x81, 0xEC, 0x08, 0x01, 0x00, 0x00}; /* sub $0x108, %esp */
        memcpy(rec + 8 + 0x24, s0, 6);
        memcpy(cur_mem + decomp_off + 0x24, s1, 6);
    }
    if (mode == WRAP_OK_PIC_GOT_9090) {
        /* 81 C3 <imm32>: add $0x9090 -> $0x290a0, %ebx; 8B 83 <disp32>: mov 0x9090 -> 0x29090(%ebx), %eax */
        static const uint8_t p0[12] = {0x81, 0xC3, 0x90, 0x90, 0x00, 0x00,
                                       0x8B, 0x83, 0x90, 0x90, 0x00, 0x00};
        static const uint8_t p1[12] = {0x81, 0xC3, 0xA0, 0x90, 0x02, 0x00,
                                       0x8B, 0x83, 0x90, 0x90, 0x02, 0x00};
        memcpy(rec + 8 + 0x14, p0, 12);
        memcpy(cur_mem + decomp_off + 0x14, p1, 12);
    }
    if (mode == WRAP_REFUSE_ESP_DISP) {
        static const uint8_t e0[7] = {0x8B, 0x84, 0x24, 0x00, 0x01, 0x00, 0x00}; /* mov 0x100(%esp), %eax */
        static const uint8_t e1[7] = {0x8B, 0x84, 0x24, 0x08, 0x01, 0x00, 0x00}; /* mov 0x108(%esp), %eax */
        memcpy(rec + 8 + 0x24, e0, 7);
        memcpy(cur_mem + decomp_off + 0x24, e1, 7);
    }
    if (mode == WRAP_REFUSE_EBP_DISP) {
        static const uint8_t b0[6] = {0x8B, 0x85, 0x00, 0xFF, 0xFF, 0xFF}; /* mov -0x100(%ebp), %eax */
        static const uint8_t b1[6] = {0x8B, 0x85, 0xF8, 0xFE, 0xFF, 0xFF}; /* mov -0x108(%ebp), %eax */
        memcpy(rec + 8 + 0x24, b0, 6);
        memcpy(cur_mem + decomp_off + 0x24, b1, 6);
    }
    if (mode == WRAP_REFUSE_REG_FRAME) {
        /* register-sized frame in place of `sub $0x10, %esp` (+3): mov $0x100 -> $0x108, %eax;
         * sub %eax, %esp (B8 imm32 must not relocate) */
        static const uint8_t r0[7] = {0xB8, 0x00, 0x01, 0x00, 0x00, 0x29, 0xC4};
        static const uint8_t r1[7] = {0xB8, 0x08, 0x01, 0x00, 0x00, 0x29, 0xC4};
        memcpy(rec + 8 + 3, r0, 7);
        memcpy(cur_mem + decomp_off + 3, r1, 7);
    }
    if (mode == WRAP_REFUSE_MOV_ESP_IMM) {
        static const uint8_t m0[5] = {0xBC, 0x00, 0x01, 0x00, 0x00}; /* mov $0x100, %esp */
        static const uint8_t m1[5] = {0xBC, 0x08, 0x01, 0x00, 0x00}; /* mov $0x108, %esp */
        memcpy(rec + 8 + 3, m0, 5);
        memcpy(cur_mem + decomp_off + 3, m1, 5);
    }
    if (mode == WRAP_REFUSE_EBP_SIB_DISP) {
        static const uint8_t b0[7] = {0x8B, 0x84, 0x25, 0x00, 0x01, 0x00, 0x00}; /* mov 0x100(%ebp,%eiz), %eax */
        static const uint8_t b1[7] = {0x8B, 0x84, 0x25, 0x08, 0x01, 0x00, 0x00}; /* mov 0x108(%ebp,%eiz), %eax */
        memcpy(rec + 8 + 0x24, b0, 7);
        memcpy(cur_mem + decomp_off + 0x24, b1, 7);
    }
    if (mode == WRAP_REFUSE_BODY_CONST) {
        /* after the frame setup: mov $0x100 -> $0x108, %eax (a constant, not an address) */
        static const uint8_t k0[5] = {0xB8, 0x00, 0x01, 0x00, 0x00};
        static const uint8_t k1[5] = {0xB8, 0x08, 0x01, 0x00, 0x00};
        memcpy(rec + 8 + 0x24, k0, 5);
        memcpy(cur_mem + decomp_off + 0x24, k1, 5);
    }
    if (mode == WRAP_REFUSE_BODY_CALL_SWAP || mode == WRAP_OK_BODY_DATA_SYM) {
        /* SWAP: a second call at +0x24 to helper_fn in the old build, to the thunk in the new one.
         * DATA_SYM: mov $helper_fn, %eax at +0x24 in both builds (relocated by its symbol). */
        int call = (mode == WRAP_REFUSE_BODY_CALL_SWAP);
        uint32_t ov = call ? (helper_off_old - 0x29u) : (TEXT_AT + helper_off_old);
        uint32_t nv = call ? (0xA00u - (decomp_off + 0x29u)) : (cur_text + helper_off_cur);
        rec[8 + 0x24] = call ? 0xE8 : 0xB8;
        cur_mem[decomp_off + 0x24] = call ? 0xE8 : 0xB8;
        memcpy(rec + 8 + 0x25, &ov, 4);
        memcpy(cur_mem + decomp_off + 0x25, &nv, 4);
    }
    if (mode == WRAP_REFUSE_LEA_SUB) {
        /* lea -16(%esp), %esp (unchanged) before sub $0x10 -> $0x18, %esp: the callsite fallback
         * must compare through the sub, not stop at the lea */
        static const uint8_t l0[7] = {0x8D, 0x64, 0x24, 0xF0, 0x83, 0xEC, 0x10};
        static const uint8_t l1[7] = {0x8D, 0x64, 0x24, 0xF0, 0x83, 0xEC, 0x18};
        memcpy(rec + 8 + 3, l0, 7);
        memcpy(cur_mem + decomp_off + 3, l1, 7);
    }
    if (is_pic_pre_sub) {
        /* push %ebp; mov %esp, %ebp; push %ebx; call rel32; add $imm32, %ebx; sub $0x10, %esp.
         * Old and new calls reach __x86.get_pc_thunk.bx (+0xA00 in both builds); REFUSE_*: the new
         * call is `call .+0`, an unsymbolized target (+0xA10), or the old call went to helper_fn
         * (SWAP); GOT_SKEW: the GOT offset moved 8 bytes more than the GOT did. */
        uint8_t pic0[18] = {0x55, 0x89, 0xE5, 0x53, 0xE8, 0x00, 0x00, 0x00, 0x00,
                            0x81, 0xC3, 0x90, 0x90, 0x00, 0x00, 0x83, 0xEC, 0x10};
        uint8_t pic1[18] = {0x55, 0x89, 0xE5, 0x53, 0xE8, 0x00, 0x00, 0x00, 0x00,
                            0x81, 0xC3, 0xA0, 0x90, 0x02, 0x00, 0x83, 0xEC, 0x10};
        if (mode == WRAP_REFUSE_PIC_GOT_SKEW) pic1[11] = 0xA8;
        static const uint8_t thunk[4] = {0x8B, 0x1C, 0x24, 0xC3};
        memcpy(cur_mem + 0xA00, thunk, sizeof thunk);
        memset(cur_mem + 0xA10, 0x90, 4);
        uint32_t otgt = (mode == WRAP_REFUSE_PIC_CALL_SWAP) ? helper_off_old : 0xA00u;
        uint32_t orel = otgt - 9u;
        uint32_t tgt = (mode == WRAP_REFUSE_PIC_CALL_OTHER) ? 0xA10u : 0xA00u;
        uint32_t rel = (mode == WRAP_REFUSE_PIC_CALL_ZERO) ? 0u : tgt - (decomp_off + 9u);
        memcpy(pic0 + 5, &orel, 4);
        memcpy(pic1 + 5, &rel, 4);
        memcpy(rec + 8, pic0, sizeof pic0);
        memcpy(cur_mem + decomp_off, pic1, sizeof pic1);
    }
    c.old.code = rec;
    c.old.code_n = 8 + old_sz;

    uint8_t slot[4];
    uint32_t v = TEXT_AT + old_call_off + 5u, w = map_word(&c, slot, v, P_STACK);
    if (mode == WRAP_OK_SIZED || mode == WRAP_OK_UNSIZED || mode == WRAP_OK_BODY_DATA_SYM ||
        mode == WRAP_OK_PIC_GOT_9090 || mode == WRAP_OK_PIC_CALL_PRE_SUB) {
        CHECK_EQ(w, cur_text + decomp_off + old_call_off + 5u, "pre-wrap return mapped to __decomp");
        CHECK_EQ(c.err, 0, "no refusal for __decomp match");
    } else if (mode == WRAP_CALLSITE_PRIO || mode == WRAP_CALLSITE_PIC_PRE_SUB) {
        CHECK_EQ(w, cur_text + decomp_off + decomp_call_off + 5u, "ret-decomp-callsite beats wrapper");
        CHECK_EQ(c.err, 0, "no refusal for ret-decomp-callsite");
    } else {
        CHECK_EQ(w, v, "divergent wrapped return refused");
        CHECK_EQ(c.err, 1, "divergent wrapped return sets error");
    }
    free(old_str);
    free(cur_str);
    free_image(&c.old);
    free_image(&cur);
}
#endif

int main(void) {
    test_tables(0);
    test_tables(1);
#if UINTPTR_MAX == 0xFFFFFFFFu
    test_code_writer();
    test_return_address(0x128);
    test_return_address(0x124);
    test_bad_record();
    test_pic_in_bad_record();
    test_short_record();
    test_unaligned_syms();
    test_wrapped_decomp_return(WRAP_OK_SIZED);
    test_wrapped_decomp_return(WRAP_OK_UNSIZED);
    test_wrapped_decomp_return(WRAP_CALLSITE_PRIO);
    test_wrapped_decomp_return(WRAP_REFUSE_STACK_SETUP);
    test_wrapped_decomp_return(WRAP_REFUSE_OPCODE);
    test_wrapped_decomp_return(WRAP_REFUSE_CHANGED_WRAPPER);
    test_wrapped_decomp_return(WRAP_REFUSE_PUSH_IN_NOP);
    test_wrapped_decomp_return(WRAP_REFUSE_SUB_IMM32);
    test_wrapped_decomp_return(WRAP_OK_PIC_GOT_9090);
    test_wrapped_decomp_return(WRAP_REFUSE_ESP_DISP);
    test_wrapped_decomp_return(WRAP_REFUSE_EBP_DISP);
    test_wrapped_decomp_return(WRAP_OK_PIC_CALL_PRE_SUB);
    test_wrapped_decomp_return(WRAP_CALLSITE_PIC_PRE_SUB);
    test_wrapped_decomp_return(WRAP_REFUSE_REG_FRAME);
    test_wrapped_decomp_return(WRAP_REFUSE_MOV_ESP_IMM);
    test_wrapped_decomp_return(WRAP_REFUSE_EBP_SIB_DISP);
    test_wrapped_decomp_return(WRAP_REFUSE_PIC_CALL_ZERO);
    test_wrapped_decomp_return(WRAP_REFUSE_PIC_CALL_OTHER);
    test_wrapped_decomp_return(WRAP_REFUSE_PIC_CALL_SWAP);
    test_wrapped_decomp_return(WRAP_REFUSE_PIC_GOT_SKEW);
    test_wrapped_decomp_return(WRAP_REFUSE_LEA_SUB);
    test_wrapped_decomp_return(WRAP_REFUSE_BODY_CONST);
    test_wrapped_decomp_return(WRAP_REFUSE_BODY_CALL_SWAP);
    test_wrapped_decomp_return(WRAP_OK_BODY_DATA_SYM);
#endif
    if (fails) {
        fprintf(stderr, "ss_convert_test (%d-bit): %d of %d checks FAILED\n", (int)(sizeof(void *) * 8), fails, checks);
        return 1;
    }
    printf("ss_convert_test (%d-bit): %d checks ok\n", (int)(sizeof(void *) * 8), checks);
    return 0;
}
