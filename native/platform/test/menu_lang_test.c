/* The lookup of the menu's translations (menu_lang.c) on the table that tools/gen_menu_lang.py makes of its fixture
 * (tools/tests/menu_lang_fixture: French and Italian), ui_fmt and ui_utf8_trim. run_host_tests.sh compiles menu_lang.c
 * with -DMENU_LANG_DATA="<the fixture's header>". */
#include "menu_lang.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void is(const char *what, const char *got, const char *want) {
    if (!strcmp(got, want)) return;
    fprintf(stderr, "menu_lang_test: %s: \"%s\", want \"%s\"\n", what, got, want);
    failures++;
}
static void num(const char *what, int got, int want) {
    if (got == want) return;
    fprintf(stderr, "menu_lang_test: %s: %d, want %d\n", what, got, want);
    failures++;
}

#define NB "\302\240"   /* the no-break space the script puts in */

static void lookup(void) {
    static const char off[] = "Off";
    char buf[80];
    /* English, the start: the argument itself */
    num("the first language", menu_lang_get(), ML_EN);
    num("English is the argument itself", TR(VALUE, off) == off, 1);
    is("English, context", TRC(VALUE, "show fps", "Title"), "Title");
    is("English, table with a context", TRV(NC_(VALUE, "show fps", "Title")), "Title");
    is("English, table", TRV(N_(VALUE, "Off")), "Off");

    menu_lang_set(ML_FR);
    num("French", menu_lang_get(), ML_FR);
    is("found", TR(VALUE, "Off"), "Non");
    is("the first key", TR(HELP, "Brightness of the picture (50% to 150%)."),
       "Luminosité de l'image (de 50" NB "% à 150" NB "%).");
    is("the last key", TRC(VALUE, "show fps", "Title"), "Titre");
    is("quotes", TR(NOTE, "Lost on \"Reset\": are you sure?"), "Perdu avec «" NB "Reset" NB "»" NB ": êtes-vous sûr" NB "?");
    is("table", TRV(N_(VALUE, "Off")), "Non");
    is("table with a context", TRV(NC_(VALUE, "bug report", "Save")), "Créer");
    ui_fmt(buf, sizeof buf, TRF(VALUE, "Slot %d"), 3);
    is("format", buf, "Emplacement 3");
    ui_fmt(buf, sizeof buf, TRFV(NF_(NOTE, "Zoom %d%% saved")), 120);
    is("format with a percent sign", buf, "Zoom 120" NB "% enregistré");
    /* missing: English. A word that only has entries with a context is missing without it, and in another context */
    is("missing", TR(VALUE, "Not in the table"), "Not in the table");
    is("before the first key", TR(VALUE, "A"), "A");
    is("after the last key", TR(VALUE, "zzz"), "zzz");
    is("empty", TR(VALUE, ""), "");
    is("without its context", TR(VALUE, "Title"), "Title");
    is("in another context", TRC(VALUE, "vibration", "Title"), "Title");

    menu_lang_set(ML_IT);
    is("Italian", TR(VALUE, "Off"), "No");
    menu_lang_set(ML_ZH);   /* no file yet */
    is("a language without translations", TR(VALUE, "Off"), "Off");
    menu_lang_set(ML_COUNT);
    num("not a language", menu_lang_get(), ML_EN);
    menu_lang_set(ML_AUTO);
    num("Auto is no language", menu_lang_get(), ML_EN);
    is("the first key", menu_lang_key(ML_AUTO), "auto");
    is("English's key", menu_lang_key(ML_EN), "en");
    is("Arabic's key", menu_lang_key(ML_AR), "ar");
    is("the last key", menu_lang_key(ML_ZH), "zh");
    is("no language's key", menu_lang_key(ML_COUNT), "auto");
}

static void force_english(void) {
    menu_lang_set(ML_FR);
    num("not forced before", menu_lang_force_english(1), 0);
    is("forced", TR(VALUE, "Off"), "Off");
    is("forced, context", TRC(VALUE, "bug report", "Save"), "Save");
    is("forced, format", TRF(VALUE, "Slot %d"), "Slot %d");
    num("the language stays", menu_lang_get(), ML_FR);
    num("forced twice", menu_lang_force_english(1), 1);   /* inside another: it restores what it found */
    num("the inner one ends", menu_lang_force_english(1), 1);
    is("still forced", TR(VALUE, "Off"), "Off");
    num("the outer one ends", menu_lang_force_english(0), 1);
    is("French again", TR(VALUE, "Off"), "Non");
    menu_lang_set(ML_EN);
}

static void names(void) {
    is("own name", menu_lang_own_name(ML_ZH), "简体中文");
    is("own name, Arabic", menu_lang_own_name(ML_AR), "العربية");
    is("no language's own name", menu_lang_own_name(ML_COUNT), "English");
    is("shown name", menu_lang_shown_name(ML_ZH), "简体中文");
    menu_lang_force_english(1);
    is("shown name in the bug report", menu_lang_shown_name(ML_ZH), "Chinese");
    menu_lang_force_english(0);
}

static void tags(void) {
    static const struct { const char *tag; int lang; } t[] = {
        {"en", ML_EN}, {"en_US.UTF-8", ML_EN}, {"EN-gb", ML_EN}, {"fr_FR.UTF-8", ML_FR}, {"de_DE@euro", ML_DE}, {"it", ML_IT},
        {"es-419", ML_ES}, {"ar_EG", ML_AR}, {"pt-BR", ML_PT}, {"pt_PT", ML_PT},
        {"zh", ML_ZH}, {"zh_CN", ML_ZH}, {"zh_SG", ML_ZH}, {"zh_MY", ML_ZH}, {"zh_Hans_CN", ML_ZH}, {"zh_Hans_HK", ML_ZH},
        {"zh_TW", 0}, {"zh_HK", 0}, {"zh_MO", 0}, {"zh-Hant", 0}, {"zh-hant-CN", 0}, {"zh_TW.UTF-8", 0},
        {"ja_JP", 0}, {"C", 0}, {"POSIX", 0}, {"", 0}, {"fro", 0}, {"english", 0},
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) num(t[i].tag, menu_lang_from_tag(t[i].tag), t[i].lang);
    num("no tag", menu_lang_from_tag(NULL), 0);
}

static void linux_list(const char *language, const char *lc_all, const char *lc_messages, const char *lang, const char *want) {
    char out[4][MENU_LANG_TAG_BYTES], got[128] = "";
    int n = menu_lang_linux_list(language, lc_all, lc_messages, lang, out, 4);
    for (int i = 0; i < n; i++) {
        if (i) strcat(got, " ");
        strcat(got, out[i]);
    }
    is("the environment's languages", got, want);
}

static void environment(void) {
    linux_list(NULL, "C", NULL, "es_ES.UTF-8", "es_ES.UTF-8");
    linux_list("fr:en", NULL, NULL, "de_DE", "fr en de_DE");
    linux_list(NULL, "C.UTF-8", NULL, NULL, "");
    linux_list("fr", NULL, NULL, "C", "");
    linux_list("", "", "it_IT", "de_DE", "it_IT");
    linux_list("::fr:", "POSIX", "", "de_DE", "fr de_DE");
    linux_list("a:b:c:d:e", NULL, NULL, "de_DE", "a b c d");
    linux_list(NULL, NULL, NULL, NULL, "");
}

static void start(int setting, const char *forced, int game, const char *tag1, const char *tag2, const char *tag3, int want) {
    const char *const list[] = {tag1, tag2, tag3};
    const char *why = NULL;
    char what[120];
    int n = tag1 ? tag2 ? tag3 ? 3 : 2 : 1 : 0;
    snprintf(what, sizeof what, "setting %d, ALBW_LANGUAGE %s, game %d, system %s", setting, forced ? forced : "-", game,
             tag1 ? tag1 : "-");
    num(what, menu_lang_resolve(setting, forced, game, list, n, &why), want);
    num("a reason for the log", why != NULL, 1);
}

/* SPEC-menu-language 3.2 */
static void starts_in(void) {
    start(ML_AUTO, NULL, 0, "de_DE", NULL, NULL, ML_DE);
    start(ML_AUTO, NULL, 0, "zh_CN", "en_US", NULL, ML_ZH);
    start(ML_AUTO, NULL, 0, "zh_TW", "ja_JP", "fr_FR", ML_FR);
    start(ML_AUTO, NULL, 0, "zh_TW", NULL, NULL, ML_EN);
    start(ML_AUTO, NULL, 0, "zh_Hans_HK", NULL, NULL, ML_ZH);
    start(ML_AUTO, NULL, 0, "ja_JP", NULL, NULL, ML_EN);
    start(ML_AUTO, NULL, 0, NULL, NULL, NULL, ML_EN);
    start(ML_AUTO, NULL, 0, "pt_PT", NULL, NULL, ML_PT);
    start(ML_AUTO, NULL, ML_IT, "de_DE", NULL, NULL, ML_IT);
    start(ML_AUTO, NULL, ML_EN, "zh_CN", NULL, NULL, ML_EN);
    start(ML_AUTO, NULL, ML_ZH, "en_US", NULL, NULL, ML_ZH);
    start(ML_AUTO, NULL, ML_DE, "en_US", NULL, NULL, ML_DE);
    start(ML_AUTO, "ar", ML_FR, "de_DE", NULL, NULL, ML_AR);
    start(ML_AUTO, "9", 0, "de_DE", NULL, NULL, ML_PT);
    start(ML_AUTO, "6", 0, "de_DE", NULL, NULL, ML_ZH);
    start(ML_AUTO, "11", 0, "de_DE", NULL, NULL, ML_DE);
    start(ML_AUTO, "Chinese", 0, "de_DE", NULL, NULL, ML_ZH);
    start(ML_AUTO, "ru", ML_FR, "de_DE", NULL, NULL, ML_FR);
    start(ML_AUTO, "xx", 0, "de_DE", NULL, NULL, ML_DE);
    start(ML_EN, "ar", ML_FR, "zh_CN", NULL, NULL, ML_EN);
    start(ML_ZH, NULL, 0, "en_US", NULL, NULL, ML_ZH);
}

/* s cut to n bytes, then trimmed */
static void trim(const char *s, size_t n, const char *want) {
    char b[64], what[80];
    snprintf(b, sizeof b, "%s", s);
    b[n] = 0;
    ui_utf8_trim(b);
    snprintf(what, sizeof what, "\"%s\" cut to %zu bytes", s, n);
    is(what, b, want);
}

static void cut_text(void) {
    trim("", 0, "");
    trim("abc", 3, "abc");
    trim("é", 2, "é"), trim("é", 1, "");
    trim("a中", 4, "a中"), trim("a中", 3, "a"), trim("a中", 2, "a");
    trim("中文", 6, "中文"), trim("中文", 5, "中"), trim("中文", 4, "中"), trim("中文", 3, "中");
    trim("a😀", 5, "a😀"), trim("a😀", 4, "a"), trim("a😀", 3, "a"), trim("a😀", 2, "a");
    trim("مرحبا", 9, "مرحب");
    trim("a\x80\x80\x80\x80", 5, "a\x80\x80\x80\x80");   /* no start of a character: left alone */

    /* every buffer size: ui_fmt gives the longest start of the text that ends with a whole character, and
     * snprintf's answer (the whole length) */
    static const char all[] = "Écran 中文 é 5";
    for (size_t n = 1; n <= sizeof all; n++) {
        char b[64], want[64], what[40];
        memset(b, 'x', sizeof b);
        num("ui_fmt's answer", ui_fmt(b, n, "%s %s 5", "Écran 中文", "é"), (int)sizeof all - 1);
        snprintf(want, sizeof want, "%s", all);
        size_t end = n - 1;
        while (end && ((unsigned char)all[end] & 0xC0) == 0x80) end--;
        want[end] = 0;
        snprintf(what, sizeof what, "ui_fmt into %zu bytes", n);
        is(what, b, want);
    }
    char half[8], b[32];
    snprintf(half, sizeof half, "%.7s", "中文字");   /* a list cut before, inside a letter */
    ui_fmt(b, sizeof b, "%s", half);
    is("a text that ends in half a character", b, "中文");
    char none = 'x';
    num("no buffer", ui_fmt(&none, 0, "%d", 12), 2);
    num("no buffer is not written", none, 'x');
}

int main(void) {
    lookup();
    force_english();
    names();
    tags();
    environment();
    starts_in();
    cut_text();
    if (failures) {
        fprintf(stderr, "menu_lang_test: %d failed\n", failures);
        return 1;
    }
    printf("menu_lang_test: ok\n");
    return 0;
}
