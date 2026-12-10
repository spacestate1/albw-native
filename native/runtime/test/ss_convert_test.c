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
    free(im->by_idx);
    im->sym = NULL;
    im->hash = NULL;
    im->by_idx = NULL;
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

/* ------------------------------------------------------------------ relocation records (RELC)
 * same_code_rel / callsite_rel on synthetic old and new builds (both bitnesses: they compare Fn
 * views, not memory). One function `fn`, PIC like the native code:
 *   push %ebp; mov %esp,%ebp; push %ebx; call __x86.get_pc_thunk.bx; add $GOT+2,%ebx (GOTPC);
 *   lea -16(%esp),%esp; sub $0x10,%esp; test %eax,%eax; je retA;
 *   mov obj@GOTOFF(%ebx),%eax; add $obj2@GOTOFF,%ebp (81 C5: plat_end_frame's form);
 *   mov $"hello",%eax (.rodata section symbol); mov foreign@GOT(%ebx),%eax (GOT32X);
 *   call helper (a static function of the same section: no relocation); call callee (retA);
 *   call memcpy@PLT; call *0x7c(%eax) (icall); call callee (retB); jmp *jt(,%eax,4);
 *   L1: call callee2; L2: mov $0x100,%eax; mov $k8,%eax (an anonymous 8-byte constant); L3: ret
 * The new build moves everything (code, callees, the static helper, objects, strings, the jump
 * table, the constant, GOT and its slots, PLT entries); each variant changes one thing. */
enum { RS_NULL, RS_FILE, RS_SEC_RO, RS_GOT, RS_FN, RS_CALLEE, RS_CALLEE2, RS_THUNK, RS_X87, RS_OBJ, RS_OBJ2,
       RS_TINY, RS_MEMCPY, RS_MEMMOVE, RS_HELPER, RS_HELPER2, RS_FOREIGN, RS_N };
typedef struct {
    uint32_t text, fn, callee, callee2, thunk, x87, data, obj, obj2, tiny, tiny_sz, got, plt, plt_memcpy,
             plt_memmove, ro, hello, world, jt, jt2, helper, helper2, k8, gslot, gslot2;
} RLay;
/* helper2 (new) is as far from fn as helper is in the old build: a call to it has the old bytes */
static const RLay LAY_OLD = {0x00100000u, 0x00100100u, 0x00100400u, 0x00100500u, 0x00100600u, 0x00100700u,
                            0x00300000u, 0x00300010u, 0x00300040u, 0x00300080u, 8, 0x00400000u, 0x00180000u,
                            0x00180010u, 0x00180020u, 0x00200000u, 0x00200020u, 0x00200030u, 0x00200040u,
                            0x00200050u, 0x00100800u, 0x00100840u, 0x00200060u, 0x00400010u, 0x00400014u};
static const RLay LAY_NEW = {0x00110000u, 0x00110180u, 0x00110480u, 0x00110540u, 0x00110680u, 0x001107C0u,
                            0x00300100u, 0x00300130u, 0x00300160u, 0x003001A0u, 8, 0x00400100u, 0x00180100u,
                            0x00180120u, 0x00180110u, 0x00200400u, 0x00200460u, 0x00200420u, 0x00200480u,
                            0x00200490u, 0x00110900u, 0x00110880u, 0x002004A0u, 0x00400114u, 0x00400118u};
enum { V_BASE, V_CONST, V_CALLSWAP, V_PLTSWAP, V_STRING, V_JT, V_TINY, V_TINY_SHRUNK, V_X87, V_X87_ONE, V_TYPE,
       V_EXTRA_REL, V_FRAME, V_LEA_ADD, V_TRUNC, V_FAKE_E8, V_BRANCH_OUT, V_OBJ_OFF, V_GOTPC, V_STRING_LAST,
       V_STRING_TAIL, V_STRING_TAILOK, V_PREFIX_STACK, V_SUB_PC32, V_UNREL_OTHER, V_PLT16, V_GOT4, V_ZERO_WORD,
       V_LOCAL_RENUM, V_LOCAL_AMBIG, V_LOCAL_OTHER, V_JT_NOREL, V_JT_NOREL_OLD, V_PLT16_VER };
enum { LAB_RETA, LAB_L1, LAB_L2, LAB_L3, LAB_RETB, LAB_FAKE, LAB_ICALL, LAB_SUB, LAB_N };

typedef struct { uint8_t b[0x100]; uint32_t n, addr, got; RelE r[32]; uint32_t nr; } Code;

static void put(Code *c, const uint8_t *p, uint32_t n) { memcpy(c->b + c->n, p, n); c->n += n; }
/* opcode bytes op, then a 32-bit field designating t (relocated: type / sym, else just the value) */
static void put_rel(Code *c, const uint8_t *op, uint32_t opn, uint32_t type, uint32_t sym, uint32_t t, int rel) {
    put(c, op, opn);
    uint32_t pa = c->addr + c->n, v;
    switch (type) {
    case R_386_PC32: case R_386_PLT32: v = t - (pa + 4); break;
    case R_386_GOTOFF: case R_386_GOT32X: v = t - c->got; break;
    case R_386_GOTPC: v = t - pa; break;
    default: v = t; break;
    }
    if (rel) c->r[c->nr++] = (RelE){c->n, ELF32_R_INFO(sym, type), 0};
    memcpy(c->b + c->n, &v, 4);
    c->n += 4;
}

/* the function of one build (l), variant var; jl: the old build's labels (the je displacement) */
static void gen(Code *c, const RLay *l, int var, int is_new, const uint32_t *jl, uint32_t *lab) {
    memset(c, 0, sizeof *c);
    c->addr = l->fn;
    c->got = l->got;
    static const uint8_t pro[] = {0x55, 0x89, 0xE5, 0x53}, e8[] = {0xE8}, addbx[] = {0x81, 0xC3},
                         movgot[] = {0x8B, 0x83}, addbp[] = {0x81, 0xC5}, b8[] = {0xB8}, jmpt[] = {0xFF, 0x24, 0x85},
                         test[] = {0x85, 0xC0}, ret[] = {0xC3}, movabs[] = {0xC7, 0x05},
                         icall[] = {0xFF, 0x50, 0x7C}, subeax[] = {0x81, 0xE8};
    put(c, pro, sizeof pro);
    put_rel(c, e8, 1, R_386_PC32, RS_THUNK, l->thunk, 1);
    put_rel(c, addbx, 2, R_386_GOTPC, RS_GOT, l->got + (var == V_GOTPC && is_new ? 3 : 2), 1);
    uint8_t frame[7] = {0x8D, 0x64, 0x24, 0xF0, 0x83, 0xEC, 0x10};   /* lea -16(%esp),%esp; sub $0x10,%esp */
    if (var == V_FRAME && is_new) frame[6] = 0x18;
    if (var == V_LEA_ADD) { frame[5] = 0xC4; frame[6] = is_new ? 0xE0 : 0xF0; }   /* add $-0x10 -> $-0x20,%esp */
    put(c, frame, sizeof frame);
    put(c, test, sizeof test);
    uint32_t je_at = c->n;
    uint8_t je[2] = {0x74, (uint8_t)((var == V_BRANCH_OUT ? jl[LAB_L3] : jl[LAB_RETA]) - (je_at + 2))};
    put(c, je, sizeof je);
    if (var == V_TINY || var == V_TINY_SHRUNK) put_rel(c, movgot, 2, R_386_GOTOFF, RS_TINY, l->tiny + 4, 1);
    else put_rel(c, movgot, 2, R_386_GOTOFF, RS_OBJ, l->obj + (var == V_OBJ_OFF && is_new ? 4 : 0), 1);
    put_rel(c, addbp, 2, R_386_GOTOFF, RS_OBJ2, l->obj2, 1);
    put_rel(c, b8, 1, R_386_32, RS_SEC_RO, var == V_STRING && is_new ? l->world : l->hello, 1);
    /* foreign@GOT (V_GOT4: foreign@GOT+4, the next symbol's slot) */
    put_rel(c, movgot, 2, R_386_GOT32X, RS_FOREIGN, var == V_GOT4 && is_new ? l->gslot + 4 : l->gslot, 1);
    /* the static helper, no relocation (V_UNREL_OTHER: helper2, at the old distance) */
    put_rel(c, e8, 1, R_386_PC32, RS_HELPER, var == V_UNREL_OTHER && is_new ? l->helper2 : l->helper, 0);
    put_rel(c, e8, 1, R_386_PC32, RS_CALLEE, var == V_X87 || (var == V_X87_ONE && is_new) ? l->x87 : l->callee, 1);
    lab[LAB_RETA] = c->n;
    if (var == V_PLTSWAP && is_new) put_rel(c, e8, 1, R_386_PLT32, RS_MEMMOVE, l->plt_memmove, 1);
    else put_rel(c, e8, 1, R_386_PLT32, RS_MEMCPY, l->plt_memcpy + ((var == V_PLT16 || var == V_PLT16_VER) && is_new ? 16 : 0), 1);
    lab[LAB_FAKE] = 0;
    if (var == V_FAKE_E8 && is_new) {
        /* movl $imm32, disp32 whose disp32 ends in E8 and whose imm32 is a rel32 to callee: a
         * "call callee" no instruction makes (the byte scan of legacy_callsite_map counts it) */
        uint8_t fake[10];
        memcpy(fake, movabs, 2);
        fake[2] = 0x00, fake[3] = 0x00, fake[4] = 0x00, fake[5] = 0xE8;
        lab[LAB_FAKE] = c->n + 5;
        uint32_t rel = l->callee - (c->addr + lab[LAB_FAKE] + 5);
        memcpy(fake + 6, &rel, 4);
        put(c, fake, sizeof fake);
    }
    put(c, icall, sizeof icall);
    lab[LAB_ICALL] = c->n;
    if (var == V_PREFIX_STACK) {   /* the second call's argument area: sub $0x10 -> $0x20,%esp */
        uint8_t sub[3] = {0x83, 0xEC, is_new ? 0x20 : 0x10};
        put(c, sub, sizeof sub);
    }
    lab[LAB_SUB] = 0;
    if (var == V_SUB_PC32) {   /* sub $callee-.,%eax: an E8 byte (the ModRM) before a PC32 field */
        put_rel(c, subeax, 2, R_386_PC32, RS_CALLEE, l->callee, 1);
        lab[LAB_SUB] = c->n;
    }
    put_rel(c, e8, 1, R_386_PC32, RS_CALLEE, l->callee, 1);
    lab[LAB_RETB] = c->n;
    if ((var == V_TRUNC || var == V_BRANCH_OUT) && is_new) {   /* the new version ends here */
        put(c, ret, sizeof ret);
        lab[LAB_L1] = lab[LAB_L2] = lab[LAB_L3] = c->n;
        return;
    }
    put_rel(c, jmpt, 3, R_386_32, RS_SEC_RO, var == V_JT && is_new ? l->jt2 : l->jt, 1);
    lab[LAB_L1] = c->n;
    if (var == V_CALLSWAP && is_new) put_rel(c, e8, 1, R_386_PC32, RS_CALLEE, l->callee, 1);
    else put_rel(c, e8, 1, R_386_PC32, RS_CALLEE2, l->callee2, 1);
    lab[LAB_L2] = c->n;
    if (var == V_TYPE) {   /* mov $obj2,%eax (absolute) -> mov $obj2@GOTOFF,%eax */
        if (is_new) put_rel(c, b8, 1, R_386_GOTOFF, RS_OBJ2, l->obj2, 1);
        else put_rel(c, b8, 1, R_386_32, RS_OBJ2, l->obj2, 1);
    } else {
        put_rel(c, b8, 1, R_386_32, RS_NULL, var == V_CONST && is_new ? 0x108u : 0x100u, var == V_EXTRA_REL && is_new);
    }
    put_rel(c, b8, 1, R_386_32, RS_SEC_RO, l->k8, 1);
    lab[LAB_L3] = c->n;
    put(c, ret, sizeof ret);
}

typedef struct { Image im; Elf32_Sym st[RS_N]; char *str; uint8_t ro[0x100]; SlotE slot[8]; RelE drel[4]; } RImg;

/* the image of one build: sections, symbol table (raw + sym[]), .rodata with the two strings, the
 * jump tables (jt: L1, L2; jt2: L2, L1 - absolute labels of fn) and the 8-byte constant k8 (a zero
 * word, then 1; V_ZERO_WORD: 2 in the new build); the PLT entries and GOT slots by name */
static int rimg(RImg *r, const RLay *l, uint32_t fnsz, const uint32_t *lab, int var, int is_new) {
    memset(r, 0, sizeof *r);
    Image *im = &r->im;
    im->nsec = 5;
    im->sec[0] = (Sec){l->text, 0x1000, SHF_ALLOC | SHF_EXECINSTR, ".text"};
    im->sec[1] = (Sec){l->ro, 0x100, SHF_ALLOC, ".rodata"};
    im->sec[2] = (Sec){l->data, 0x100, SHF_ALLOC, ".data"};
    im->sec[3] = (Sec){l->got, 0x40, SHF_ALLOC, ".got.plt"};
    im->sec[4] = (Sec){l->plt, 0x40, SHF_ALLOC | SHF_EXECINSTR, ".plt"};
    uint32_t tiny_sz = var == V_TINY_SHRUNK && is_new ? 4u : l->tiny_sz;
    /* obj2 as a function-local static (LLVM's module-wide ".N" uniquing suffix): RENUM renumbers
     * it in the new build, AMBIG also gives tiny the same stem there, OTHER renames its stem */
    int local2 = var == V_LOCAL_RENUM || var == V_LOCAL_AMBIG || var == V_LOCAL_OTHER;
    const char *obj2_nm = !local2 ? "obj2" : !is_new ? "fn.until.426" : var == V_LOCAL_OTHER ? "fn.shown.428" : "fn.until.428";
    const char *tiny_nm = var == V_LOCAL_AMBIG && is_new ? "fn.until.430" : "tiny";
    const Spec sp[RS_N] = {
        [RS_NULL] = {"", 0, 0, STT_NOTYPE, STB_LOCAL, SHN_UNDEF},
        [RS_FILE] = {"a.c", 0, 0, STT_FILE, STB_LOCAL, SHN_ABS},
        [RS_SEC_RO] = {"", l->ro, 0, STT_SECTION, STB_LOCAL, 2},
        [RS_GOT] = {"_GLOBAL_OFFSET_TABLE_", l->got, 0, STT_OBJECT, STB_LOCAL, 4},
        [RS_FN] = {"fn", l->fn, fnsz, STT_FUNC, STB_GLOBAL, 1},
        [RS_CALLEE] = {"callee", l->callee, 0x20, STT_FUNC, STB_GLOBAL, 1},
        [RS_CALLEE2] = {"callee2", l->callee2, 0x20, STT_FUNC, STB_GLOBAL, 1},
        [RS_THUNK] = {"__x86.get_pc_thunk.bx", l->thunk, 4, STT_FUNC, STB_GLOBAL, 1},
        [RS_X87] = {"callee__x87pop", l->x87, 0x10, STT_FUNC, STB_GLOBAL, 1},
        [RS_OBJ] = {"obj", l->obj, 16, STT_OBJECT, STB_GLOBAL, 3},
        [RS_OBJ2] = {obj2_nm, l->obj2, 16, STT_OBJECT, local2 ? STB_LOCAL : STB_GLOBAL, 3},
        [RS_TINY] = {tiny_nm, l->tiny, tiny_sz, STT_OBJECT, var == V_LOCAL_AMBIG && is_new ? STB_LOCAL : STB_GLOBAL, 3},
        [RS_MEMCPY] = {"memcpy@GLIBC_2.0", 0, 0, STT_FUNC, STB_GLOBAL, SHN_UNDEF},   /* GNU ld's .symtab name */
        [RS_MEMMOVE] = {"memmove", 0, 0, STT_FUNC, STB_GLOBAL, SHN_UNDEF},
        [RS_HELPER] = {"helper", l->helper, 0x20, STT_FUNC, STB_LOCAL, 1},
        [RS_HELPER2] = {"helper2", l->helper2, 0x20, STT_FUNC, STB_LOCAL, 1},
        [RS_FOREIGN] = {"foreign", 0, 0, STT_OBJECT, STB_GLOBAL, SHN_UNDEF},
    };
    g_strn = 0;
    for (int i = 0; i < RS_N; i++) {
        uint32_t nm = add_str(sp[i].name);
        r->st[i] = (Elf32_Sym){nm, sp[i].value, sp[i].size, (unsigned char)((sp[i].bind << 4) | sp[i].type), 0,
                               (uint16_t)sp[i].shndx};
    }
    r->str = malloc(g_strn);
    if (!r->str) return -1;
    memcpy(r->str, g_strtab, g_strn);
    if (image_syms(im, r->st, RS_N, r->str, g_strn)) return -1;
    image_got_init(im);
    memcpy(r->ro + (l->hello - l->ro), (var == V_STRING_LAST || var == V_STRING_TAIL) && is_new ? "hellp" : "hello", 6);
    memcpy(r->ro + (l->world - l->ro), "world", 6);
    uint32_t jt[2] = {l->fn + lab[LAB_L1], l->fn + lab[LAB_L2]}, jt2[2] = {jt[1], jt[0]};
    memcpy(r->ro + (l->jt - l->ro), jt, 8);
    memcpy(r->ro + (l->jt2 - l->ro), jt2, 8);
    r->ro[l->k8 - l->ro + 4] = var == V_ZERO_WORD && is_new ? 2 : 1;
    im->ro = r->ro;
    im->ro_addr = l->ro;
    im->ro_size = sizeof r->ro;
    /* the jump tables' words carry R_386_32 relocations (--emit-relocs .rel.rodata): the evidence
     * that they are labels (ro_label). V_JT_NOREL: none in the new build, V_JT_NOREL_OLD: none in
     * the old one (same bytes: words that only look like labels) */
    if (!((var == V_JT_NOREL && is_new) || (var == V_JT_NOREL_OLD && !is_new))) {
        uint32_t nd = 0;
        for (uint32_t k = 0; k < 2; k++) {
            r->drel[nd++] = (RelE){l->jt + 4 * k, ELF32_R_INFO(RS_FN, R_386_32), 0};
        }
        for (uint32_t k = 0; k < 2; k++) r->drel[nd++] = (RelE){l->jt2 + 4 * k, ELF32_R_INFO(RS_FN, R_386_32), 0};
        im->drel = r->drel;
        im->ndrel = nd;
    }
    /* the dynamic linking tables' view (slots_from_elf): memcpy / memmove entries, the entry after
     * memcpy's (memset in the new build: memcpy@PLT+16), foreign's and the next GOT slot */
    uint32_t ns = 0;
    r->slot[ns++] = (SlotE){l->plt_memcpy, 0, "memcpy"};
    r->slot[ns++] = (SlotE){l->plt_memmove, 0, "memmove"};
    /* V_PLT16_VER: the next entry is memcpy's too, of another symbol version (.dynsym: "memcpy") */
    if (is_new) r->slot[ns++] = (SlotE){l->plt_memcpy + 16, 0, var == V_PLT16_VER ? "memcpy" : "memset"};
    r->slot[ns++] = (SlotE){l->gslot, 0, "foreign"};
    r->slot[ns++] = (SlotE){l->gslot2, 0, "other"};
    qsort(r->slot, ns, sizeof *r->slot, cmp_slot);
    im->slot = r->slot;
    im->nslot = ns;
    return 0;
}
static void rimg_free(RImg *r) {
    free_image(&r->im);
    free(r->str);
}

/* the object starts relc_build sees in the old build's .rodata: hello, world, jt, jt2 (+ its end),
 * k8 and k8 + 4 (as if other code pointed at the constant's second word), its end */
static const uint32_t g_starts[] = {0x00200020u, 0x00200030u, 0x00200040u, 0x00200050u, 0x00200058u,
                                    0x00200060u, 0x00200064u, 0x00200068u};
#define NSTARTS ((uint32_t)(sizeof g_starts / sizeof *g_starts))
/* the extent relc_build records for a .rodata target of the old build: up to the next object
 * (g_hello_ext: as if other code pointed into "hello" - 6: right after its NUL, 1: at "ello") */
static uint32_t g_hello_ext;
static uint32_t old_ext(uint32_t t) {
    if (t == 0x00200020u && g_hello_ext) return g_hello_ext;
    for (uint32_t i = 0; i < NSTARTS; i++) if (g_starts[i] > t) return g_starts[i] - t;
    return 0x00200100u - t;
}

/* the ext field relc_build records for relocation i of the old build's c (rel_ext with g_starts;
 * g_hello_ext overrides the extent of "hello") */
static uint32_t old_rel_ext(const Code *c, const Image *im, uint32_t i) {
    uint32_t x, t, ext = rel_ext(im, c->r[i].info, c->r[i].off, c->addr, c->n, c->b, 1, g_starts, NSTARTS);
    if (rel_xt(im, ELF32_R_TYPE(c->r[i].info), c->b + c->r[i].off, c->addr + c->r[i].off, 1, &x, &t) &&
        t - LAY_OLD.ro < 0x100u) {
        ext = SS_EXT_RO(old_ext(t), SS_EXT_NLAB(ext));
    }
    return ext;
}
/* the ext fields of a build's relocations: the old one's as relc_build records them (.rodata
 * extents and jump-table labels, PLT / GOT entry offsets), the new one's as fn_view computes them */
static void fill_ext(Code *c, const Image *im, int old) {
    for (uint32_t i = 0; i < c->nr; i++)
        c->r[i].ext = old ? old_rel_ext(c, im, i) : rel_ext(im, c->r[i].info, c->r[i].off, c->addr, c->n, c->b, 0, NULL, 0);
}

/* variant var: same_code_rel's verdict (want_same), callsite_rel's mapping of the old retB (want_map:
 * 1 = the new retB, 0 = refused) */
static void rel_case(int var, int want_same, int want_map, const char *what) {
    static Code co, cn;
    uint32_t lo[LAB_N], ln[LAB_N], jl[LAB_N];
    g_hello_ext = var == V_STRING_LAST ? 6 : var == V_STRING_TAIL || var == V_STRING_TAILOK ? 1 : 0;
    gen(&co, &LAY_OLD, var, 0, (uint32_t[LAB_N]){0}, jl);       /* labels first (the je displacement) */
    gen(&co, &LAY_OLD, var, 0, jl, lo);
    gen(&cn, &LAY_NEW, var, 1, jl, ln);
    static RImg ro, rn;
    if (rimg(&ro, &LAY_OLD, co.n, lo, var, 0) || rimg(&rn, &LAY_NEW, cn.n, ln, var, 1)) { fails++; return; }
    fill_ext(&co, &ro.im, 1);
    fill_ext(&cn, &rn.im, 0);
    Fn fo = {&ro.im, co.addr, co.n, co.b, co.r, co.nr}, fn = {&rn.im, cn.addr, cn.n, cn.b, cn.r, cn.nr};
    char w[128];
    snprintf(w, sizeof w, "%s: same_code_rel", what);
    CHECK_EQ(same_code_rel(&fo, &fn), want_same, w);
    snprintf(w, sizeof w, "%s: callsite_rel(retB)", what);
    CHECK_EQ(callsite_rel(&fo, &fn, lo[LAB_RETB]), want_map ? LAY_NEW.fn + ln[LAB_RETB] : 0u, w);
    if (var == V_FAKE_E8) {
        /* the fixture is what it claims: a byte scan for E8 + rel32 to callee after retA finds the
         * fake call before the real one */
        uint32_t first = 0;
        for (uint32_t i = ln[LAB_RETA]; i + 5 <= cn.n && !first; i++)
            if (cn.b[i] == 0xE8 && cn.addr + i + 5 + rd32(cn.b + i + 1) == LAY_NEW.callee && i != ln[LAB_RETA]) first = i;
        CHECK_EQ(first, ln[LAB_FAKE], "fake E8 found first by a byte scan");
    }
    if (var == V_BASE) {
        /* after the indirect call (ff /2) and after the first call: the same prefix, mapped */
        CHECK_EQ(callsite_rel(&fo, &fn, lo[LAB_ICALL]), LAY_NEW.fn + ln[LAB_ICALL], "callsite_rel(after call *0x7c(%eax))");
        CHECK_EQ(callsite_rel(&fo, &fn, lo[LAB_RETA]), LAY_NEW.fn + ln[LAB_RETA], "callsite_rel(retA)");
        /* inside the call instruction (no instruction ends there) */
        CHECK_EQ(callsite_rel(&fo, &fn, lo[LAB_RETA] - 1), 0u, "callsite_rel inside a call instruction");
    }
    if (var == V_PREFIX_STACK) {   /* the change comes after the first call: retA still maps */
        CHECK_EQ(callsite_rel(&fo, &fn, lo[LAB_RETA]), LAY_NEW.fn + ln[LAB_RETA], "stack change after retA: callsite_rel(retA)");
    }
    if (var == V_SUB_PC32) {   /* right after `81 e8 <PC32 callee>`: not a call, never a return address */
        CHECK_EQ(callsite_rel(&fo, &fn, lo[LAB_SUB]), 0u, "81 e8 + PC32 operand: callsite_rel(after the sub)");
    }
    rimg_free(&ro);
    rimg_free(&rn);
}

static void test_relc_compare(void) {
    /* everything moved: callees, the static helper (no relocation: same key), objects (GOTOFF, also
     * as the 81 C5 add), GOT (GOTPC) and its slots, PLT entry, string literal and jump table
     * (content; labels relative to the function), the 8-byte constant */
    rel_case(V_BASE, 1, 1, "moved build (incl. an unrelocated call to a moved static helper)");
    rel_case(V_TINY, 1, 1, "interior offset of an object of unchanged size");
    rel_case(V_X87, 1, 1, "x87 adapter call in both builds");
    rel_case(V_CONST, 0, 1, "changed constant");                    /* after retB: callsite still maps */
    rel_case(V_CALLSWAP, 0, 1, "callee swap");
    rel_case(V_PLTSWAP, 0, 0, "PLT entry swap (memcpy -> memmove) before retB");
    rel_case(V_STRING, 0, 0, "different unnamed string");
    rel_case(V_JT, 0, 1, "jump table swap");
    rel_case(V_TINY_SHRUNK, 0, 0, "offset into a shrunken object");
    rel_case(V_X87_ONE, 0, 0, "x87 adapter in one build only");
    rel_case(V_TYPE, 0, 1, "relocation type mismatch (absolute -> GOT-relative)");
    rel_case(V_EXTRA_REL, 0, 1, "relocation set mismatch (extra relocation)");
    rel_case(V_FRAME, 0, 0, "frame size change (sub $0x10 -> $0x18 after the PIC thunk call)");
    rel_case(V_LEA_ADD, 0, 0, "frame size change (lea -16(%esp),%esp; add $-0x10 -> $-0x20,%esp)");
    rel_case(V_TRUNC, 0, 1, "function shortened after retB");
    rel_case(V_FAKE_E8, 0, 0, "stray E8 + rel32 to the callee inside an instruction before retB");
    rel_case(V_BRANCH_OUT, 0, 0, "branch past the new function's end before retB");
    rel_case(V_OBJ_OFF, 0, 0, "same object, other offset (addend)");
    rel_case(V_GOTPC, 0, 0, "GOTPC addend");
    rel_case(V_STRING_LAST, 0, 0, "string differing in its extent's last bytes");
    rel_case(V_STRING_TAIL, 0, 0, "string differing past its extent (tail-merged literal)");
    rel_case(V_STRING_TAILOK, 1, 1, "tail-merged literal compared through its NUL");
    rel_case(V_PREFIX_STACK, 0, 0, "sub $0x10 -> $0x20,%esp before the second call (ordinal mapping)");
    rel_case(V_SUB_PC32, 1, 1, "81 e8 + PC32 operand before retB (both builds)");
    rel_case(V_UNREL_OTHER, 0, 0, "unrelocated call: another static helper at the old distance");
    rel_case(V_PLT16, 0, 0, "memcpy@PLT -> memcpy@PLT+16 (another symbol's entry)");
    rel_case(V_GOT4, 0, 0, "foreign@GOT -> foreign@GOT+4 (another symbol's slot)");
    rel_case(V_PLT16_VER, 0, 0, "C3: memcpy@V1@PLT -> memcpy@V1@PLT+16, memcpy@V2's entry (bare names equal)");
    /* C5: k8 + 4 is another object's start (g_starts): k8's extent is its first word, the second
     * belongs to the other object and is compared by that object's references (exact extents) */
    rel_case(V_ZERO_WORD, 1, 1, "C5: constant 0 followed by a changed object (k8 + 4: another object start)");
    /* C5: jump-table words are labels only with relocation evidence in both builds */
    rel_case(V_JT_NOREL, 0, 0, "C5: jump table without .rodata relocations in the new build");
    rel_case(V_JT_NOREL_OLD, 0, 0, "C5: jump table without .rodata relocations in the old build");
    /* C4: no stem fallback - a renumbered function-local static is another key (refused,
     * conservatively); the parked functions keep no such statics (hoisted to file scope) */
    rel_case(V_LOCAL_RENUM, 0, 0, "C4: function-local static renumbered (fn.until.426 -> .428) refuses");
    rel_case(V_LOCAL_AMBIG, 0, 0, "renumbered local whose stem is not unique in the new build");
    rel_case(V_LOCAL_OTHER, 0, 0, "local static with another stem (fn.until.426 -> fn.shown.428)");
    g_hello_ext = 0;
}

/* C2: unrelocated branches compare by what they reach. Where decoding stops (`66 e8 rel16`) the
 * comparison refuses (it used to scan the rest for E8 / E9 to a function start and compare the
 * remaining bytes); a decodable E8 / E9 / EB out of the function must reach the start of the same
 * function in both builds - not an interior address of two different helpers at the same distance,
 * not an address no function starts at */
static void test_ubr(void) {
    static RImg ro, rn;
    uint32_t lab[LAB_N] = {0};
    if (rimg(&ro, &LAY_OLD, 0x10, lab, V_BASE, 0) || rimg(&rn, &LAY_NEW, 0x10, lab, V_BASE, 1)) { fails++; return; }
    struct { int undec; uint8_t op; uint32_t old_t, new_t; int want; const char *what; } cs[] = {
        {1, 0xE8, LAY_OLD.helper, LAY_NEW.helper2, 0, "after an undecodable instruction: another helper at the old distance"},
        {1, 0xE8, LAY_OLD.helper, LAY_NEW.helper, 0, "C2: after an undecodable instruction: refused (no byte scan)"},
        {1, 0xE8, LAY_OLD.fn + 0x812, LAY_NEW.fn + 0x812, 0, "C2: after an undecodable instruction, E8 to no function start"},
        {0, 0xE8, LAY_OLD.helper, LAY_NEW.helper, 1, "unrelocated call to a moved static helper"},
        {0, 0xE8, LAY_OLD.helper + 4, LAY_NEW.helper2 + 4, 0, "C2: equal call bytes into two different helpers' interiors"},
        {0, 0xE9, LAY_OLD.helper + 4, LAY_NEW.helper + 4, 0, "C2: jmp into a helper's interior (no function start)"},
        {0, 0xE9, LAY_OLD.fn + 0x812, LAY_NEW.fn + 0x812, 0, "C2: jmp to an address no function starts at, equal bytes"},
        {0, 0xEB, LAY_OLD.fn - 0x10, LAY_NEW.fn - 0x10, 0, "C2: short jmp out of the function to no function start"},
        {0, 0xE9, LAY_OLD.callee, LAY_NEW.callee, 1, "unrelocated tail jump to a moved function"},
        {0, 0xE9, LAY_OLD.callee, LAY_NEW.callee2, 0, "unrelocated tail jump to another function"},
    };
    for (size_t k = 0; k < sizeof cs / sizeof *cs; k++) {
        uint8_t ob[0x10], nb[0x10];
        memset(ob, 0xC3, sizeof ob);
        memset(nb, 0xC3, sizeof nb);
        uint32_t at = 0;
        if (cs[k].undec) {
            static const uint8_t head[] = {0x66, 0xE8, 0x00, 0x00};
            memcpy(ob, head, 4);
            memcpy(nb, head, 4);
            at = 4;
        }
        ob[at] = nb[at] = cs[k].op;
        if (cs[k].op == 0xEB) {
            ob[at + 1] = (uint8_t)(cs[k].old_t - (LAY_OLD.fn + at + 2));
            nb[at + 1] = (uint8_t)(cs[k].new_t - (LAY_NEW.fn + at + 2));
        } else {
            uint32_t ro_ = cs[k].old_t - (LAY_OLD.fn + at + 5), rn_ = cs[k].new_t - (LAY_NEW.fn + at + 5);
            memcpy(ob + at + 1, &ro_, 4);
            memcpy(nb + at + 1, &rn_, 4);
        }
        Fn fo = {&ro.im, LAY_OLD.fn, sizeof ob, ob, NULL, 0}, fn = {&rn.im, LAY_NEW.fn, sizeof nb, nb, NULL, 0};
        if (cs[k].undec) CHECK_EQ(fn_decode(&fo, sizeof ob, NULL, NULL, NULL), 0u, "66 e8: not decoded");
        CHECK_EQ(same_code_rel(&fo, &fn), cs[k].want, cs[k].what);
    }
    rimg_free(&ro);
    rimg_free(&rn);
}

/* C1: callsite_rel maps a return address only when the call is reached through the compared prefix
 * alone. Functions of LAY_OLD / LAY_NEW (an unrelocated call to callee, which both builds have):
 *   ROTATED  push %ebp; jmp X; call callee; add $16,%esp; pop %ebp; ret; X: sub $16,%esp; jmp call
 *            (new: $32 at X and after the call: the prefix through the call is the same, the frame
 *            at the call is not - refused);
 *   LOOP     push %ebp; L: call callee; dec %eax; jne L; pop %ebp; ret (the call inside a loop whose
 *            back edge lies after it; new: another instruction after the call - refused);
 *   COND     push %ebp; je past; call callee; past: ...: a prefix branch leaving it - mapped;
 *   PRELOOP  push %ebp; L: dec %eax; jne L; call callee; ...: a loop before the call - mapped;
 *   END      the new function ends right after the call (the return would run into the next
 *            function) - refused;
 *   IJMP     an indirect jump without a provable table after the call - refused;
 *   MIDCALL  a prefix branch into the middle of the call instruction - refused. */
enum { C1_ROTATED, C1_LOOP, C1_COND, C1_PRELOOP, C1_END, C1_IJMP, C1_MIDCALL };
static uint32_t c1_code(uint8_t *b, int v, int is_new, uint32_t fa, uint32_t callee, uint32_t *ce) {
    uint32_t n = 0, call_at;
    b[n++] = 0x55;
    if (v == C1_ROTATED) { b[n++] = 0xEB; b[n++] = 0; }               /* jmp X (patched) */
    if (v == C1_COND) { b[n++] = 0x74; b[n++] = 5; }                   /* je past the call */
    if (v == C1_MIDCALL) { b[n++] = 0x74; b[n++] = 2; }                /* je into the call */
    if (v == C1_PRELOOP) { b[n++] = 0x48; b[n++] = 0x75; b[n++] = 0xFD; }
    call_at = n;
    b[n++] = 0xE8;
    uint32_t rel = callee - (fa + n + 4);
    memcpy(b + n, &rel, 4);
    n += 4;
    *ce = n;
    if (v == C1_END && is_new) return n;
    if (v == C1_LOOP) {
        b[n++] = is_new ? 0x40 : 0x48;   /* inc / dec %eax */
        b[n++] = 0x75;
        b[n] = (uint8_t)(call_at - (n + 1));
        n++;
    }
    if (v == C1_IJMP) { b[n++] = 0xFF; b[n++] = 0xE0; }
    b[n++] = 0x83; b[n++] = 0xC4; b[n++] = v == C1_ROTATED && is_new ? 0x20 : 0x10;
    b[n++] = 0x5D;
    b[n++] = 0xC3;
    if (v == C1_ROTATED) {
        b[2] = (uint8_t)(n - 3);
        b[n++] = 0x83; b[n++] = 0xEC; b[n++] = is_new ? 0x20 : 0x10;
        b[n++] = 0xEB;
        b[n] = (uint8_t)(call_at - (n + 1));
        n++;
    }
    return n;
}
static void test_callsite_flow(void) {
    static RImg ro, rn;
    uint32_t lab[LAB_N] = {0};
    if (rimg(&ro, &LAY_OLD, 0x40, lab, V_BASE, 0) || rimg(&rn, &LAY_NEW, 0x40, lab, V_BASE, 1)) { fails++; return; }
    struct { int v, want; const char *what; } cs[] = {
        {C1_ROTATED, 0, "C1: rotated loop (frame set up past the call, jump back to it)"},
        {C1_LOOP, 0, "C1: call inside a loop whose back edge follows it"},
        {C1_COND, 1, "conditional call (a prefix branch leaving the prefix)"},
        {C1_PRELOOP, 1, "a loop wholly before the call"},
        {C1_END, 0, "C1: return address at the new function's end"},
        {C1_IJMP, 0, "C1: indirect jump without a provable jump table"},
        {C1_MIDCALL, 0, "a branch into the middle of the call instruction"},
    };
    for (size_t k = 0; k < sizeof cs / sizeof *cs; k++) {
        uint8_t ob[0x40], nb[0x40];
        uint32_t ceo, cen;
        memset(ob, 0xCC, sizeof ob);
        memset(nb, 0xCC, sizeof nb);
        uint32_t on = c1_code(ob, cs[k].v, 0, LAY_OLD.fn, LAY_OLD.callee, &ceo);
        uint32_t nn = c1_code(nb, cs[k].v, 1, LAY_NEW.fn, LAY_NEW.callee, &cen);
        Fn fo = {&ro.im, LAY_OLD.fn, on, ob, NULL, 0}, fn = {&rn.im, LAY_NEW.fn, nn, nb, NULL, 0};
        CHECK_EQ(ceo, cen, "C1 fixture: the call ends at one offset");
        CHECK_EQ(callsite_rel(&fo, &fn, ceo), cs[k].want ? LAY_NEW.fn + ceo : 0u, cs[k].what);
    }
    rimg_free(&ro);
    rimg_free(&rn);
}

/* I4: same_code_onesided - an old function without relocation records against the current one with
 * them (the legacy path's pairing of <name> with <name>__decomp). Functions of LAY_OLD / LAY_NEW:
 * push %ebp; call callee (PC32); sub $0x10,%esp; mov obj,%eax (R_386_32); call helper (unrelocated);
 * pop %ebp; ret */
enum { OS_SAME, OS_FRAME, OS_CALLEE2, OS_OBJ4, OS_HELPER2 };
static uint32_t os_code(uint8_t *b, const RLay *l, int v, int is_new, RelE *r, uint32_t *nr) {
    uint32_t n = 0;
    *nr = 0;
    b[n++] = 0x55;
    b[n++] = 0xE8;
    r[(*nr)++] = (RelE){n, ELF32_R_INFO(v == OS_CALLEE2 && is_new ? RS_CALLEE2 : RS_CALLEE, R_386_PC32), 0};
    uint32_t v32 = (v == OS_CALLEE2 && is_new ? l->callee2 : l->callee) - (l->fn + n + 4);
    memcpy(b + n, &v32, 4), n += 4;
    b[n++] = 0x83, b[n++] = 0xEC, b[n++] = v == OS_FRAME && is_new ? 0x18 : 0x10;
    b[n++] = 0xA1;
    r[(*nr)++] = (RelE){n, ELF32_R_INFO(RS_OBJ, R_386_32), 0};
    v32 = l->obj + (v == OS_OBJ4 && is_new ? 4 : 0);
    memcpy(b + n, &v32, 4), n += 4;
    b[n++] = 0xE8;
    v32 = (v == OS_HELPER2 && is_new ? l->helper2 : l->helper) - (l->fn + n + 4);
    memcpy(b + n, &v32, 4), n += 4;
    b[n++] = 0x5D, b[n++] = 0xC3;
    return n;
}
static void test_onesided(void) {
    static RImg ro, rn;
    uint32_t lab[LAB_N] = {0};
    if (rimg(&ro, &LAY_OLD, 0x20, lab, V_BASE, 0) || rimg(&rn, &LAY_NEW, 0x20, lab, V_BASE, 1)) { fails++; return; }
    struct { int v, want; const char *what; } cs[] = {
        {OS_SAME, 1, "one-sided: moved code, callee, object and static helper"},
        {OS_FRAME, 0, "I4: one-sided: sub $0x10 -> $0x18,%esp (legacy_same_code took it as a moved field)"},
        {OS_CALLEE2, 0, "one-sided: a call to another function"},
        {OS_OBJ4, 0, "one-sided: another offset of the object"},
        {OS_HELPER2, 0, "one-sided: unrelocated call to another helper at the old distance"},
    };
    for (size_t k = 0; k < sizeof cs / sizeof *cs; k++) {
        uint8_t ob[0x20], nb[0x20];
        RelE orl[4], nrl[4];
        uint32_t on, nn, onr, nnr;
        on = os_code(ob, &LAY_OLD, cs[k].v, 0, orl, &onr);
        nn = os_code(nb, &LAY_NEW, cs[k].v, 1, nrl, &nnr);
        Fn fo = {&ro.im, LAY_OLD.fn, on, ob, NULL, 0}, fn = {&rn.im, LAY_NEW.fn, nn, nb, nrl, nnr};
        CHECK_EQ(same_code_onesided(&fo, &fn), cs[k].want, cs[k].what);
    }
    rimg_free(&ro);
    rimg_free(&rn);
}

/* TLS: a relocation type without an address compares by symbol name and field bytes; against a
 * section symbol (or a nameless one) the bytes alone do not say which variable they reach */
static void test_raw_refs(void) {
    static RImg r;
    uint32_t lab[LAB_N] = {0};
    if (rimg(&r, &LAY_OLD, 0x10, lab, V_BASE, 0)) { fails++; return; }
    uint8_t b[8] = {0xFC, 0xFF, 0xFF, 0xFF, 0xC3};
    Fn f = {&r.im, LAY_OLD.fn, 5, b, NULL, 0};
    RelE e = {0, ELF32_R_INFO(RS_OBJ, 17u /* R_386_TLS_LE */), 0};
    Ref ref;
    CHECK_EQ(rel_ref(&f, &e, &ref), 1, "TLS_LE against a named symbol: by name + bytes");
    CHECK_EQ(ref.kind, REF_RAW, "TLS_LE: REF_RAW");
    e.info = ELF32_R_INFO(RS_SEC_RO, 17u);
    CHECK_EQ(rel_ref(&f, &e, &ref), 0, "TLS_LE against a section symbol: not provable");
    rimg_free(&r);
}

/* C3: PLT / GOT ownership. rel_slot_ext: a slot named by its dynamic relocation is the symbol's only
 * when no other entry of the section has that name (versions are not in .dynsym names); a slot's
 * static contents name an owner only when no dynamic relocation names one */
static void test_slot_owner(void) {
    static RImg r;
    uint32_t lab[LAB_N] = {0};
    if (rimg(&r, &LAY_OLD, 0x10, lab, V_BASE, 0)) { fails++; return; }
    SlotE sl[3] = {{LAY_OLD.gslot, 0, "foreign"}, {LAY_OLD.gslot2, LAY_OLD.obj, "other"}, {LAY_OLD.gslot2 + 4, LAY_OLD.obj, NULL}};
    r.im.slot = sl;
    r.im.nslot = 3;
    uint8_t f[4];
    uint32_t v = LAY_OLD.gslot2 - LAY_OLD.got, info = ELF32_R_INFO(RS_OBJ, R_386_GOT32X);
    memcpy(f, &v, 4);
    CHECK_EQ(rel_slot_ext(&r.im, info, f, 0x1000), 0u, "C3: static contents do not override another dynamic owner");
    v = LAY_OLD.gslot2 + 4 - LAY_OLD.got;
    memcpy(f, &v, 4);
    CHECK_EQ(rel_slot_ext(&r.im, info, f, 0x1000), SS_EXT_SLOT, "a slot no dynamic relocation names: its static contents");
    v = LAY_OLD.gslot - LAY_OLD.got;
    memcpy(f, &v, 4);
    CHECK_EQ(rel_slot_ext(&r.im, ELF32_R_INFO(RS_FOREIGN, R_386_GOT32X), f, 0x1000), SS_EXT_SLOT, "foreign@GOT: its own slot");
    sl[1].name = "foreign";   /* two versions of foreign imported */
    CHECK_EQ(rel_slot_ext(&r.im, ELF32_R_INFO(RS_FOREIGN, R_386_GOT32X), f, 0x1000), 0u, "C3: two slots named foreign: ambiguous");
    rimg_free(&r);
}

#ifndef SHT_PROGBITS
#define SHT_PROGBITS 1
#endif
#ifndef SHT_STRTAB
#define SHT_STRTAB 3
#endif
#ifndef SHF_WRITE
#define SHF_WRITE 1
#endif
/* C3: slots_from_elf names a PLT entry by the `jmp *slot` it starts with (after an endbr32 and / or
 * bnd only): a minimal ELF32 with .plt (PLT0, foo, a ret followed by an unreachable `ff 25 bar`,
 * endbr32 + bnd jmp bar), .got.plt, .rel.plt (JMP_SLOT foo, bar), .dynsym, .dynstr */
static void test_slots_elf(void) {
    static uint8_t f[0x400];
    memset(f, 0, sizeof f);
    enum { SH_NULL, SH_SHSTR, SH_DYNSYM, SH_DYNSTR, SH_RELPLT, SH_GOTPLT, SH_PLT, SH_N };
    static const char shstr[] = "\0.shstrtab\0.dynsym\0.dynstr\0.rel.plt\0.got.plt\0.plt";
    static const char dynstr[] = "\0foo\0bar";
    const uint32_t GOT = 0x00400000u, PLT = 0x00180000u;
    uint32_t o_shstr = 0x40, o_dynsym = 0x80, o_dynstr = 0xC0, o_rel = 0xD0, o_got = 0xF0, o_plt = 0x110, o_sh = 0x200;
    memcpy(f + o_shstr, shstr, sizeof shstr);
    Elf32_Sym ds[3];
    memset(ds, 0, sizeof ds);
    ds[1].st_name = 1, ds[1].st_info = (STB_GLOBAL << 4) | STT_FUNC;
    ds[2].st_name = 5, ds[2].st_info = (STB_GLOBAL << 4) | STT_FUNC;
    memcpy(f + o_dynsym, ds, sizeof ds);
    memcpy(f + o_dynstr, dynstr, sizeof dynstr);
    uint32_t rel[4] = {GOT + 12, ELF32_R_INFO(1u, SS_R_386_JMP_SLOT), GOT + 16, ELF32_R_INFO(2u, SS_R_386_JMP_SLOT)};
    memcpy(f + o_rel, rel, sizeof rel);
    uint8_t *plt = f + o_plt;
    static const uint8_t plt0[] = {0xFF, 0x35, 0, 0, 0, 0, 0xFF, 0x25, 0, 0, 0, 0};
    memcpy(plt, plt0, sizeof plt0);
    uint32_t a = GOT + 12;
    plt[16] = 0xFF, plt[17] = 0x25, memcpy(plt + 18, &a, 4);                 /* foo: jmp *foo@GOT */
    a = GOT + 16;
    plt[32] = 0xC3, plt[33] = 0xFF, plt[34] = 0x25, memcpy(plt + 35, &a, 4); /* ret; ff 25 bar (unreachable) */
    static const uint8_t eb[] = {0xF3, 0x0F, 0x1E, 0xFB, 0xF2, 0xFF, 0x25};
    memcpy(plt + 48, eb, sizeof eb), memcpy(plt + 55, &a, 4);                /* endbr32; bnd jmp *bar@GOT */
    Elf32_Shdr sh[SH_N];
    memset(sh, 0, sizeof sh);
    sh[SH_SHSTR] = (Elf32_Shdr){1, SHT_STRTAB, 0, 0, o_shstr, sizeof shstr, 0, 0, 1, 0};
    sh[SH_DYNSYM] = (Elf32_Shdr){11, SHT_DYNSYM, SHF_ALLOC, 0, o_dynsym, sizeof ds, SH_DYNSTR, 1, 4, sizeof(Elf32_Sym)};
    sh[SH_DYNSTR] = (Elf32_Shdr){19, SHT_STRTAB, SHF_ALLOC, 0, o_dynstr, sizeof dynstr, 0, 0, 1, 0};
    sh[SH_RELPLT] = (Elf32_Shdr){27, SHT_REL, SHF_ALLOC, 0, o_rel, sizeof rel, SH_DYNSYM, SH_GOTPLT, 4, 8};
    sh[SH_GOTPLT] = (Elf32_Shdr){36, SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, GOT, o_got, 0x14, 0, 0, 4, 4};
    sh[SH_PLT] = (Elf32_Shdr){45, SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, PLT, o_plt, 0x40, 0, 0, 16, 16};
    memcpy(f + o_sh, sh, sizeof sh);
    Elf32_Ehdr eh;
    memset(&eh, 0, sizeof eh);
    memcpy(eh.e_ident, ELFMAG, SELFMAG);
    eh.e_ident[EI_CLASS] = ELFCLASS32;
    eh.e_shoff = o_sh;
    eh.e_shnum = SH_N;
    eh.e_shstrndx = SH_SHSTR;
    eh.e_shentsize = sizeof(Elf32_Shdr);
    memcpy(f, &eh, sizeof eh);
    SlotE *sl = NULL;
    uint32_t ns = 0;
    CHECK_EQ(slots_from_elf(f, sizeof f, &sl, &ns), 1, "slots_from_elf(synthetic)");
    Image im;
    memset(&im, 0, sizeof im);
    im.slot = sl;
    im.nslot = ns;
    const SlotE *e;
    CHECK((e = slot_find(&im, PLT)) && !e->name);
    CHECK((e = slot_find(&im, PLT + 16)) && e->name && !strcmp(e->name, "foo"));
    e = slot_find(&im, PLT + 32);
    CHECK_EQ(e && !e->name, 1, "C3: `ret; ff 25 bar` is not bar's PLT entry");
    CHECK((e = slot_find(&im, PLT + 48)) && e->name && !strcmp(e->name, "bar"));
    CHECK((e = slot_find(&im, GOT + 12)) && e->name && !strcmp(e->name, "foo"));
    free(sl);
}

/* I1: the decoder refuses encodings it cannot measure instead of reading them as legacy opcodes:
 * `vpshufd $0xe8,%xmm0,%xmm1; mov $0x44332211,%eax` (c5 f9 70 c8 e8 | b8 ..) read as LDS + jo + an
 * E8 "call" ending inside the mov; with identical old and new bytes callsite_rel mapped a return
 * address after that call */
static void test_decoder(void) {
    static Image oi, ni;
    memset(&oi, 0, sizeof oi);
    memset(&ni, 0, sizeof ni);
    static const uint8_t vex[] = {0xC5, 0xF9, 0x70, 0xC8, 0xE8, 0xB8, 0x11, 0x22, 0x33, 0x44, 0xC3};
    uint8_t ob[sizeof vex], nb[sizeof vex];
    memcpy(ob, vex, sizeof vex);
    memcpy(nb, vex, sizeof vex);
    Fn fo = {&oi, 0x1000, sizeof ob, ob, NULL, 0}, fn = {&ni, 0x2000, sizeof nb, nb, NULL, 0};
    CHECK_EQ(fn_decode(&fo, sizeof ob, NULL, NULL, NULL), 0u, "I1: VEX (c5, register ModRM) not decoded");
    CHECK_EQ(callsite_rel(&fo, &fn, 9), 0u, "I1: no call invented inside a VEX instruction + mov");
    struct { uint8_t b[8]; uint32_t n, want; const char *what; } cs[] = {
        {{0xC4, 0xE2, 0x79, 0x18, 0xC0}, 5, 0, "VEX3 (c4, register ModRM)"},
        {{0x62, 0xF1, 0x7C, 0x48, 0x28, 0xC1}, 6, 0, "EVEX (62, register ModRM)"},
        {{0x8F, 0xE8, 0x78, 0xC2, 0xC0, 0x01}, 6, 0, "XOP (8f, reg != 0)"},
        {{0x0F, 0x0F, 0xC1, 0xB4}, 4, 0, "3DNow! (0f 0f)"},
        {{0xC7, 0xF8, 0x00, 0x00, 0x00, 0x00}, 6, 0, "xbegin rel32"},
        {{0xD6}, 1, 0, "salc"},
        {{0xFF, 0x18}, 2, 0, "far call"},
        {{0xC4, 0x06}, 2, 2, "les (%esi),%eax"},
        {{0x8F, 0x00}, 2, 2, "pop (%eax)"},
        {{0x62, 0x06}, 2, 2, "bound (%esi),%eax"},
        {{0xC7, 0xC0, 0x01, 0x00, 0x00, 0x00}, 6, 6, "mov $1,%eax (c7 /0)"},
    };
    for (size_t k = 0; k < sizeof cs / sizeof *cs; k++) {
        Fn f = {&oi, 0x1000, cs[k].n, cs[k].b, NULL, 0};
        CHECK_EQ(fn_decode(&f, cs[k].n, NULL, NULL, NULL), cs[k].want, cs[k].what);
    }
    Insn d;
    static const uint8_t jt[] = {0xFF, 0x24, 0x85, 0, 0, 0, 0}, jr[] = {0xFF, 0xE1};
    CHECK(x86_insn(jt, sizeof jt, 0, &d) && d.ijmp && d.next == 7);
    CHECK(x86_insn(jr, sizeof jr, 0, &d) && d.ijmp && d.next == 2);
}

/* anonymous .rodata rules (anon_same) on raw bytes: old .rodata at 0x1000, new at 0x2000, the
 * object at +0x10 in both; o / n: the bytes there; ext: the recorded extent */
static int anon_case(const char *o, const char *n, uint32_t len, uint32_t ext) {
    static uint8_t ob[0x40], nb[0x40];
    memset(ob, 0, sizeof ob);
    memset(nb, 0, sizeof nb);
    memcpy(ob + 0x10, o, len);
    memcpy(nb + 0x10, n, len);
    Image oi, ni;
    memset(&oi, 0, sizeof oi);
    memset(&ni, 0, sizeof ni);
    oi.ro = ob, oi.ro_addr = 0x1000, oi.ro_size = sizeof ob;
    ni.ro = nb, ni.ro_addr = 0x2000, ni.ro_size = sizeof nb;
    Fn fo = {&oi, 0x100, 0x10, ob, NULL, 0}, fn = {&ni, 0x200, 0x10, nb, NULL, 0};
    return anon_same(&fo, 0x1010, ext, &fn, 0x2010);
}
static void test_anon_rules(void) {
    CHECK_EQ(anon_case("\0x\0", "\0y\0", 3, 1), 1, "\"\" (one NUL): its byte only");
    CHECK_EQ(anon_case("ab\0x\0", "ab\0y\0", 5, 3), 1, "a complete string: its extent");
    CHECK_EQ(anon_case("abcx\0", "abcy\0", 5, 3), 0, "a string head past its extent: through its NUL");
    CHECK_EQ(anon_case("abc\0", "abd\0", 4, 4), 0, "a string changed inside its extent");
    /* C5: exactly the extent for anything else; the bytes after it are another object's */
    CHECK_EQ(anon_case("\0\0\0\0\0\1", "\0\0\0\0\0\2", 6, 4), 1, "C5: zero word, another object changed after it");
    CHECK_EQ(anon_case("\0\0\0\0\0\1", "\0\0\0\0\0\2", 6, 6), 0, "C5: a change inside the extent");
    CHECK_EQ(anon_case("\0\0\0\0\1\0", "\0\0\0\0\2\0", 6, 4), 1, "C5: zero word, the next object's first byte changed");
    CHECK_EQ(anon_case("\0\0\x80\x3f\7\0", "\0\0\x80\x3f\5\0", 6, 4), 1, "C5: 1.0f, another object changed after it");
    CHECK_EQ(anon_case("\0\0\x80\x3f", "\0\0\x00\x40", 4, 4), 0, "1.0f -> 2.0f");
    /* C5: a word that looks like a label of the function (0x100 + 4 old, 0x200 + 4 new) but carries
     * no relocation is a constant: compared by its bytes */
    CHECK_EQ(anon_case("\x04\x01\0\0", "\x04\x02\0\0", 4, 4), 0, "C5: label-looking word without relocation evidence");
    CHECK_EQ(anon_case("\x04\x01\0\0", "\x04\x02\0\0", 4, SS_EXT_RO(4u, 1u)), 0,
             "C5: a label word the old build proved, none in the new build");
}

/* the RELC section relc_build writes is what fn_relc reads back: offsets, r_info, extents */
static void test_relc_roundtrip(void) {
    static Code co;
    uint32_t lab[LAB_N], jl[LAB_N];
    gen(&co, &LAY_OLD, V_BASE, 0, (uint32_t[LAB_N]){0}, jl);
    gen(&co, &LAY_OLD, V_BASE, 0, jl, lab);
    static RImg r;
    if (rimg(&r, &LAY_OLD, co.n, lab, V_BASE, 0)) { fails++; return; }
    RelE rel[32];
    for (uint32_t i = 0; i < co.nr; i++) rel[i] = (RelE){co.addr + co.r[i].off, co.r[i].info, 0};
    r.im.rel = rel;
    r.im.nrel = co.nr;
    uint32_t fa = co.addr, fs = co.n;
    const uint8_t *fc = co.b;
    size_t n = relc_build(&r.im, 1, &fa, &fs, &fc, g_starts, NSTARTS, NULL);
    CHECK_EQ(n, 8 + 12 + 12 * (size_t)co.nr, "RELC size");
    uint8_t *buf = calloc(1, n + 1);
    if (!buf) { fails++; rimg_free(&r); return; }
    uint8_t *odd = buf + 1;   /* the trailer is unaligned in a state */
    CHECK_EQ(relc_build(&r.im, 1, &fa, &fs, &fc, g_starts, NSTARTS, odd), n, "RELC bytes written");
    Image old = r.im;
    old.relc = odd;
    old.relc_n = n;
    Fn f;
    CHECK_EQ(fn_relc(&old, fa, co.b, fs, &f), 1, "fn_relc finds the function");
    CHECK_EQ(f.nr, co.nr, "relocations read back");
    for (uint32_t i = 0; i < f.nr && i < co.nr; i++) {
        CHECK_EQ(f.r[i].off, co.r[i].off, "offset read back");
        CHECK_EQ(f.r[i].info, co.r[i].info, "r_info read back");
        uint32_t want = rel_ext(&r.im, co.r[i].info, co.r[i].off, co.addr, co.n, co.b, 1, g_starts, NSTARTS);
        CHECK_EQ(f.r[i].ext, want, "extent read back");
        if (ELF32_R_TYPE(co.r[i].info) == R_386_PLT32 || ELF32_R_TYPE(co.r[i].info) == R_386_GOT32X)
            CHECK_EQ(f.r[i].ext, SS_EXT_SLOT, "PLT / GOT reference: offset 0 in its own entry");
    }
    free(f.r);
    CHECK_EQ(fn_relc(&old, fa, co.b, fs - 1, &f), 0, "a CODE record of another size has no relocations");
    CHECK_EQ(fn_relc(&old, fa + 1, co.b, fs, &f), 0, "another function has none");
    old.relc_n = n - 1;
    CHECK_EQ(fn_relc(&old, fa, co.b, fs, &f), 0, "truncated RELC");
    old.relc_n = n;
    odd[0] = (uint8_t)(SS_RELC_VERSION + 1);
    CHECK_EQ(fn_relc(&old, fa, co.b, fs, &f), 0, "RELC of another version");
    free(buf);
    rimg_free(&r);
}

/* a RELC section is used only consistent as a whole (relc_valid): two CODE functions (0x1000, 4
 * bytes; 0x2000, 8 bytes), records of both in CODE's order; a partial / damaged / other-version
 * section is ignored (the legacy comparison). w: the words of the section, nw of them */
static size_t relc_words(uint8_t *b, const uint32_t *w, size_t nw) {
    memcpy(b, w, nw * 4);
    return nw * 4;
}
static void test_relc_valid(void) {
    uint8_t code[8 + 4 + 8 + 8 + 8], b[96];
    memset(code, 0x90, sizeof code);
    memcpy(code, (uint32_t[2]){0x1000, 4}, 8);
    memcpy(code + 12, (uint32_t[2]){0x2000, 8}, 8);
    const size_t cn = 8 + 4 + 8 + 8;
    const uint32_t V = SS_RELC_VERSION, R32 = ELF32_R_INFO(2u, R_386_32);
#define W(...) relc_words(b, (const uint32_t[]){__VA_ARGS__}, sizeof((const uint32_t[]){__VA_ARGS__}) / 4)
    size_t n = W(V, 2, 0x1000, 4, 1, 0, R32, 0, 0x2000, 8, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 1, "RELC valid");
    CHECK_EQ(relc_valid(b, n - 1, code, cn, 3), 0, "RELC truncated in its last record");
    CHECK_EQ(relc_valid(b, n + 4, code, cn, 3), 0, "RELC with bytes after its last record");
    CHECK_EQ(relc_valid(b, n, code, cn - 1, 3), 0, "CODE truncated");
    CHECK_EQ(relc_valid(b, n, code, 12, 3), 0, "RELC of a function CODE does not have");
    CHECK_EQ(relc_valid(b, n, code, cn + 5, 3), 0, "I2: CODE with a partial record header after its last record");
    n = W(V, 1, 0x1000, 4, 1, 0, R32, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "RELC of only the first CODE function (partial)");
    n = W(V, 2, 0x1000, 4, 1, 0, R32, 0, 0x1000, 4, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "I2: RELC records A twice, B missing");
    n = W(V, 2, 0x2000, 8, 0, 0x1000, 4, 1, 0, R32, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "RELC records in another order than CODE's");
    n = W(V, 2, 0x1000, 4, 1, 0, ELF32_R_INFO(3u, R_386_32), 0, 0x2000, 8, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "RELC symbol index past the SYMS table");
    n = W(V, 2, 0x1000, 4, 1, 4, R32, 0, 0x2000, 8, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "RELC offset past its function");
    n = W(V, 2, 0x1000, 4, 0, 0x2000, 8, 1, 6, R32, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "I2: a relocated field straddling its function's end");
    n = W(V, 2, 0x1000, 4, 0, 0x2000, 8, 2, 0, R32, 0, 2, R32, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "I2: overlapping relocated fields");
    n = W(V, 2, 0x1000, 4, 0, 0x2000, 8, 2, 0, R32, 0, 4, R32, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 1, "adjacent relocated fields");
    n = W(V, 2, 0x1000, 4, 1, 0, R32, 0, 0x2000, 12, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "RELC function size other than CODE's");
    n = W(1, 2, 0x1000, 4, 1, 0, R32, 0, 0x2000, 8, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "RELC version 1 (PLT / GOT extents not recorded)");
    n = W(2, 2, 0x1000, 4, 1, 0, R32, 0, 0x2000, 8, 0);
    CHECK_EQ(relc_valid(b, n, code, cn, 3), 0, "RELC version 2 (no jump-table label evidence)");
    /* CODE holding one function twice (the writer never does): refused whatever RELC says */
    uint8_t dup[24];
    memset(dup, 0x90, sizeof dup);
    memcpy(dup, (uint32_t[2]){0x1000, 4}, 8);
    memcpy(dup + 12, (uint32_t[2]){0x1000, 4}, 8);
    n = W(V, 2, 0x1000, 4, 0, 0x1000, 4, 0);
    CHECK_EQ(relc_valid(b, n, dup, sizeof dup, 3), 0, "I2: CODE with one function twice");
    CHECK_EQ(relc_valid(b, 8, NULL, 0, 3), 0, "RELC header claiming 2 functions, no CODE");
    n = W(V, 0);
    CHECK_EQ(relc_valid(b, n, NULL, 0, 3), 1, "empty RELC, no CODE");
#undef W
}

#if UINTPTR_MAX == 0xFFFFFFFFu
/* slots_from_elf on a real linked i386 executable (this test, on Linux): the PLT entry and the GOT
 * slot of a libc function it calls are named by their dynamic relocations */
static void test_slots_self(void) {
    FILE *f = fopen("/proc/self/exe", "rb");
    if (!f) { printf("ss_convert_test: no /proc/self/exe: slots_from_elf on a real binary skipped\n"); return; }
    static uint8_t *buf;
    size_t cap = 0, n = 0, k;
    uint8_t tmp[65536];
    while ((k = fread(tmp, 1, sizeof tmp, f)) > 0) {
        if (n + k > cap) {
            cap = (n + k) * 2;
            uint8_t *nb = realloc(buf, cap);
            if (!nb) { fclose(f); fails++; return; }
            buf = nb;
        }
        memcpy(buf + n, tmp, k);
        n += k;
    }
    fclose(f);
    SlotE *sl = NULL;
    uint32_t ns = 0;
    CHECK_EQ(slots_from_elf(buf, n, &sl, &ns), 1, "slots_from_elf(/proc/self/exe)");
    int named = 0, calloc_n = 0;
    for (uint32_t i = 0; i < ns; i++) {
        if (i) CHECK(sl[i - 1].addr <= sl[i].addr);
        if (sl[i].name) named++;
        if (sl[i].name && name_eq_nover(sl[i].name, "calloc")) calloc_n++;
    }
    CHECK(named > 0);
    CHECK(calloc_n >= 2);   /* calloc: its GOT slot and its PLT entry */
    if (calloc_n < 2)
        for (uint32_t i = 0; i < ns; i++) fprintf(stderr, "  slot %08x %08x %s\n", sl[i].addr, sl[i].value, sl[i].name ? sl[i].name : "-");
    free(sl);
    free(buf);
    buf = NULL;
}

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

/* an image from sp; its symbol table (raw entries, which relocations index) stays allocated in
 * *st_out with the names in *str_out */
static int make_custom_image(Image *im, const Spec *sp, int n, uint32_t text_at, char **str_out, Elf32_Sym **st_out) {
    memset(im, 0, sizeof *im);
    g_strn = 0;
    sections(im, text_at, text_at + (TEXT2_AT - TEXT_AT));
    Elf32_Sym *t32 = calloc((size_t)n, sizeof *t32);
    if (!t32) return -1;
    for (int i = 0; i < n; i++) {
        uint32_t nm = add_str(sp[i].name);
        unsigned char info = (unsigned char)((sp[i].bind << 4) | sp[i].type);
        t32[i] = (Elf32_Sym){nm, sp[i].value, sp[i].size, info, 0, (uint16_t)sp[i].shndx};
    }
    char *str = malloc(g_strn);
    if (!str) { free(t32); return -1; }
    memcpy(str, g_strtab, g_strn);
    if (image_syms(im, t32, (uint32_t)n, str, g_strn)) { free(str); free(t32); return -1; }
    *str_out = str;
    *st_out = t32;
    return 0;
}

enum { WRAP_OK_SIZED = 0, WRAP_OK_UNSIZED, WRAP_CALLSITE, WRAP_STACK_SETUP, WRAP_REFUSE_CHANGED_WRAPPER };

/* Pre-wrap & post-wrap saved return addresses when func_004A12E0 is wrapped in native/wraps.txt
 * with func_004A12E0__decomp exported by tools/link.sh --add-symbol, end to end through map_word:
 * relc = 0 a state without relocation records (every earlier release) and this binary's
 * relocations (same_code_onesided), relc = 1 a state with them (same_code_rel / callsite_rel).
 *   OK_SIZED / OK_UNSIZED: the old function is __decomp moved (its call relocated): ret-decomp;
 *   CALLSITE: __decomp grew after the call: ret-decomp-callsite with RELC; refused without (no
 *     call-site mapping across names on the legacy path);
 *   STACK_SETUP: __decomp's `sub $0x10 -> $0x18, %esp`: refused in both (I4: legacy_same_code's
 *     window rule read the imm8 as a moved field and mapped it - master never paired the names);
 *   REFUSE_CHANGED_WRAPPER: the state's wrapper changed (another size): refused in both. */
static void test_wrapped_decomp_return(int mode, int relc) {
    static uint8_t cur_mem[0x3000] __attribute__((aligned(16)));
    uint32_t cur_text = (uint32_t)(uintptr_t)cur_mem;
    static const uint32_t decomp_off = 0x500, helper_off_old = 0x800, helper_off_cur = 0x900, call_off = 0x0C;
    int post = mode == WRAP_REFUSE_CHANGED_WRAPPER;
    uint32_t old_sz = post ? 0x40u : 0x124u, cur_wrap_sz = post ? 0x44u : 0x40u;
    uint32_t cur_decomp_sz = mode == WRAP_CALLSITE ? 0x128u : 0x124u;
    Conv c;
    memset(&c, 0, sizeof c);
    char *old_str = NULL, *cur_str = NULL;
    Elf32_Sym *old_st = NULL, *cur_st = NULL;
    /* symbol-table indices: old 2 = __decomp, 3 = helper_fn; current 1 = wrapper, 2 = __decomp, 4 = helper_fn */
    Spec old_sp[4] = {
        {"", 0, 0, STT_NOTYPE, STB_LOCAL, SHN_UNDEF},
        {"func_004A12E0", TEXT_AT, old_sz, STT_FUNC, STB_GLOBAL, TEXT},
        {"func_004A12E0__decomp", TEXT_AT + decomp_off, 0x124u, STT_FUNC, STB_GLOBAL, TEXT},
        {"helper_fn", TEXT_AT + helper_off_old, 0x20u, STT_FUNC, STB_GLOBAL, TEXT},
    };
    Spec cur_sp[5] = {
        {"", 0, 0, STT_NOTYPE, STB_LOCAL, SHN_UNDEF},
        {"func_004A12E0", cur_text, cur_wrap_sz, STT_FUNC, STB_GLOBAL, TEXT},
        {"func_004A12E0__decomp", cur_text + decomp_off, mode == WRAP_OK_UNSIZED ? 0u : cur_decomp_sz,
         STT_FUNC, STB_GLOBAL, TEXT},
        {"after_decomp", cur_text + decomp_off + 0x140u, 0x20u, STT_FUNC, STB_GLOBAL, TEXT},
        {"helper_fn", cur_text + helper_off_cur, 0x20u, STT_FUNC, STB_GLOBAL, TEXT},
    };
    Image cur;
    memset(&cur, 0, sizeof cur);
    if (make_custom_image(&c.old, old_sp, 4, TEXT_AT, &old_str, &old_st) ||
        make_custom_image(&cur, cur_sp, 5, cur_text, &cur_str, &cur_st)) {
        fails++;
        goto done;
    }
    c.cur = &cur;
    c.old_lo = TEXT_AT;
    c.old_hi = TEXT2_AT + 0x1000;
    /* the new wrapper: calls helper_fn (pre-wrap) or __decomp (post-wrap) at +0x0C */
    fill_sym_code(cur_mem, 0x44, cur_wrap_sz, 0x10, cur_text, call_off,
                  post ? cur_text + decomp_off : cur_text + helper_off_cur);
    cur_mem[0x20] = 0x89;
    fill_sym_code(cur_mem + decomp_off, 0x140, cur_decomp_sz, mode == WRAP_STACK_SETUP ? 0x18 : 0x10,
                  cur_text + decomp_off, call_off, cur_text + helper_off_cur);
    static uint8_t rec[8 + 0x124];
    memcpy(rec, &(uint32_t){TEXT_AT}, 4);
    memcpy(rec + 4, &old_sz, 4);
    fill_sym_code(rec + 8, old_sz, old_sz, 0x10, TEXT_AT, call_off,
                  post ? TEXT_AT + decomp_off : TEXT_AT + helper_off_old);
    c.old.code = rec;
    c.old.code_n = 8 + old_sz;
    /* relocation records: the old function's call (RELC), the current calls (.rel.text) */
    static uint8_t relc_buf[8 + 12 + 12];
    RelE cur_rel[2] = {
        {cur_text + call_off + 1, ELF32_R_INFO(post ? 2u : 4u, R_386_PC32), 0},
        {cur_text + decomp_off + call_off + 1, ELF32_R_INFO(4u, R_386_PC32), 0},
    };
    cur.rel = cur_rel;   /* this binary's relocations (--emit-relocs) */
    cur.nrel = 2;
    if (relc) {
        uint32_t w[8] = {SS_RELC_VERSION, 1, TEXT_AT, old_sz, 1, call_off + 1, ELF32_R_INFO(post ? 2u : 3u, R_386_PC32), 0};
        memcpy(relc_buf, w, sizeof relc_buf);
        c.old.relc = relc_buf;
        c.old.relc_n = sizeof relc_buf;
    }

    uint8_t slot[4];
    uint32_t v = TEXT_AT + call_off + 5u, w = map_word(&c, slot, v, P_STACK);
    char what[96];
    if (mode == WRAP_OK_SIZED || mode == WRAP_OK_UNSIZED || (mode == WRAP_CALLSITE && relc)) {
        snprintf(what, sizeof what, "pre-wrap return mapped to __decomp (mode %d, relc %d)", mode, relc);
        CHECK_EQ(w, cur_text + decomp_off + call_off + 5u, what);
        CHECK_EQ(c.err, 0, "no refusal for a __decomp match");
    } else {
        snprintf(what, sizeof what, "divergent wrapped return refused (mode %d, relc %d)", mode, relc);
        CHECK_EQ(w, v, what);
        CHECK_EQ(c.err, 1, "divergent wrapped return sets error");
    }
done:
    free(old_str);
    free(cur_str);
    free(old_st);
    free(cur_st);
    free_image(&c.old);
    free_image(&cur);
}

/* I2: a RELC section whose length runs past the end of the state (a truncated file): parse_body
 * refuses the state cleanly ("damaged state"), as it does for any truncated section and as master
 * does for this one (an unknown tag there) - nothing is read past the buffer */
static void test_parse_truncated_relc(void) {
    static const Lay L = {1, 8, 0, 4, 8, 0, 4, 4};
    uint8_t st[4 + 8 + 8 + 10];
    memset(st, 0, sizeof st);
    memcpy(st, "MAIN", 4);                            /* MainHdr: stack length 0 */
    memcpy(st + 12, "RELC", 4);
    memcpy(st + 16, &(uint32_t){100}, 4);             /* 100 bytes claimed, 10 there */
    static Parse ps;
    char why[80] = "";
    CHECK_EQ(parse_body(st, sizeof st, &L, &ps, why, sizeof why), (uint32_t)-1, "I2: truncated RELC: refused");
    CHECK(strstr(why, "damaged") != NULL);
    memcpy(st + 16, &(uint32_t){10}, 4);
    CHECK_EQ(parse_body(st, sizeof st, &L, &ps, why, sizeof why), 0u, "whole RELC: parsed");
    CHECK(ps.relc == st + 20 && ps.relc_n == 10);
}

/* the state's RELC section is read only in a version this build knows (old_image) */
static void test_relc_version(void) {
    Image tmp;
    if (build_image(&tmp, 0, 0x128, TEXT_AT)) { fails++; return; }
    static uint8_t buf[4 + 3 * sizeof(Sec) + 4 + sizeof g_t32 + 4 + sizeof g_strtab];
    uint8_t *q = buf;
    uint32_t nsec = (uint32_t)tmp.nsec, nsym = (uint32_t)g_nt32, strn = g_strn;
    memcpy(q, &nsec, 4); q += 4;
    memcpy(q, tmp.sec, nsec * sizeof(Sec)); q += nsec * sizeof(Sec);
    memcpy(q, &nsym, 4); q += 4;
    memcpy(q, g_t32, nsym * sizeof(Elf32_Sym)); q += nsym * sizeof(Elf32_Sym);
    memcpy(q, &strn, 4); q += 4;
    memcpy(q, g_strtab, strn); q += strn;
    for (uint32_t ver = 1; ver <= SS_RELC_VERSION + 1; ver++) {
        uint32_t relc[2] = {ver, 0};
        static Parse ps;
        memset(&ps, 0, sizeof ps);
        ps.syms = buf;
        ps.syms_n = (size_t)(q - buf);
        ps.relc = (const uint8_t *)relc;
        ps.relc_n = sizeof relc;
        Conv c;
        memset(&c, 0, sizeof c);
        CHECK_EQ(old_image(&c, &ps), 0, "old_image with RELC");
        CHECK_EQ(c.old.relc != NULL, ver == SS_RELC_VERSION, "RELC used only in its version");
        free_image(&c.old);
    }
    /* a RELC header claiming a function the state has no CODE for: damaged, the legacy comparison */
    {
        uint32_t relc[2] = {SS_RELC_VERSION, 1};
        static Parse ps;
        memset(&ps, 0, sizeof ps);
        ps.syms = buf;
        ps.syms_n = (size_t)(q - buf);
        ps.relc = (const uint8_t *)relc;
        ps.relc_n = sizeof relc;
        Conv c;
        memset(&c, 0, sizeof c);
        CHECK_EQ(old_image(&c, &ps), 0, "old_image with a damaged RELC");
        CHECK(c.old.relc == NULL);
        free_image(&c.old);
    }
    free_image(&tmp);
}
#endif

int main(void) {
    test_tables(0);
    test_tables(1);
    test_relc_compare();
    test_decoder();
    test_anon_rules();
    test_ubr();
    test_callsite_flow();
    test_slot_owner();
    test_onesided();
    test_raw_refs();
    test_slots_elf();
    test_relc_roundtrip();
    test_relc_valid();
#if UINTPTR_MAX == 0xFFFFFFFFu
    test_slots_self();
    test_code_writer();
    test_return_address(0x128);
    test_return_address(0x124);
    test_bad_record();
    test_pic_in_bad_record();
    test_short_record();
    test_unaligned_syms();
    test_relc_version();
    test_parse_truncated_relc();
    for (int relc = 0; relc < 2; relc++) {
        test_wrapped_decomp_return(WRAP_OK_SIZED, relc);
        test_wrapped_decomp_return(WRAP_OK_UNSIZED, relc);
        test_wrapped_decomp_return(WRAP_CALLSITE, relc);
        test_wrapped_decomp_return(WRAP_STACK_SETUP, relc);
        test_wrapped_decomp_return(WRAP_REFUSE_CHANGED_WRAPPER, relc);
    }
#endif
    if (fails) {
        fprintf(stderr, "ss_convert_test (%d-bit): %d of %d checks FAILED\n", (int)(sizeof(void *) * 8), fails, checks);
        return 1;
    }
    printf("ss_convert_test (%d-bit): %d checks ok\n", (int)(sizeof(void *) * 8), checks);
    return 0;
}
