/* The lookup of the menu's translations (menu_lang.h). ui_layout.c includes this file; a test that builds without
 * ui_layout.c compiles it itself. */
#include "menu_lang.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#ifdef MENU_LANG_DATA   /* menu_lang_test.c: a table of its own */
#include MENU_LANG_DATA
#else
#include "menu_lang_data.h"
#endif

static int g_menu_lang = ML_EN;
static int g_menu_lang_english;   /* menu_lang_force_english */

void menu_lang_set(int lang) { g_menu_lang = lang > ML_AUTO && lang < ML_COUNT ? lang : ML_EN; }
int menu_lang_get(void) { return g_menu_lang; }
const char *menu_lang_key(int lang) {
    static const char *const key[ML_COUNT] = { "auto", "en", "fr", "de", "it", "es", "ar", "pt", "zh" };
    return key[lang > ML_AUTO && lang < ML_COUNT ? lang : ML_AUTO];
}

const char *menu_lang_own_name(int lang) {
    static const char *const own[ML_COUNT] = {
        "", "English", "Français", "Deutsch", "Italiano", "Español", "العربية", "Português (Brasil)", "简体中文"
    };
    return own[lang > ML_AUTO && lang < ML_COUNT ? lang : ML_EN];
}

const char *menu_lang_english_name(int lang) {
    static const char *const english[ML_COUNT] = {
        "", "English", "French", "German", "Italian", "Spanish", "Arabic", "Portuguese", "Chinese"
    };
    return english[lang > ML_AUTO && lang < ML_COUNT ? lang : ML_EN];
}

const char *menu_lang_shown_name(int lang) {
    return g_menu_lang_english ? menu_lang_english_name(lang) : menu_lang_own_name(lang);
}

/* ------------------------------------------------------------------ the language to start in */

/* is `word` one of the tag's parts ("zh-Hant-TW": zh, Hant, TW)? */
static int tag_has(const char *tag, const char *word) {
    size_t len = strlen(word);
    while (*tag) {
        size_t part = strcspn(tag, "_-.@");
        if (part == len && !strncasecmp(tag, word, len)) return 1;
        tag += part;
        if (*tag) tag++;
    }
    return 0;
}

/* Traditional Chinese readers get their next language instead (SPEC 11, question 1). */
static int tag_is_traditional_chinese(const char *tag) {
    if (tag_has(tag, "Hans")) return 0;
    return tag_has(tag, "Hant") || tag_has(tag, "TW") || tag_has(tag, "HK") || tag_has(tag, "MO");
}

int menu_lang_from_tag(const char *tag) {
    if (!tag || strcspn(tag, "_-.@") != 2) return 0;
    for (int lang = ML_EN; lang < ML_COUNT; lang++) {
        if (strncasecmp(tag, menu_lang_key(lang), 2)) continue;
        return lang == ML_ZH && tag_is_traditional_chinese(tag) ? 0 : lang;
    }
    return 0;
}

static int locale_is_set(const char *s) {
    if (!s || !*s) return 0;
    return strcmp(s, "C") && strncmp(s, "C.", 2) && strcmp(s, "POSIX");
}

int menu_lang_linux_list(const char *language, const char *lc_all, const char *lc_messages, const char *lang,
                         char out[][MENU_LANG_TAG_BYTES], int max) {
    const char *base = locale_is_set(lc_all) ? lc_all : locale_is_set(lc_messages) ? lc_messages : lang;
    int n = 0;
    if (!locale_is_set(base)) return 0;
    for (const char *p = language ? language : ""; *p && n < max;) {
        size_t len = strcspn(p, ":");
        if (len) snprintf(out[n++], MENU_LANG_TAG_BYTES, "%.*s", (int)len, p);
        p += len;
        if (*p) p++;
    }
    if (n < max) snprintf(out[n++], MENU_LANG_TAG_BYTES, "%s", base);
    return n;
}

/* ALBW_LANGUAGE as the game reads it (sdk/services.c lang_code): a name's first two letters or a 3DS number.
 * 0: not set, or not one of the menu's languages. */
static int lang_from_albw_language(const char *s) {
    static const struct { const char *start; int lang; } names[] = {
        { "en", ML_EN }, { "fr", ML_FR }, { "de", ML_DE }, { "ge", ML_DE }, { "it", ML_IT }, { "es", ML_ES },
        { "sp", ML_ES }, { "ar", ML_AR }, { "pt", ML_PT }, { "portuguese", ML_PT }, { "zh", ML_ZH }, { "chinese", ML_ZH },
    };
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '"') s++;
    if (*s >= '0' && *s <= '9') {
        int number = *s - '0';
        if (s[1] >= '0' && s[1] <= '9') return 0;   /* 10 and 11: Russian, Taiwan */
        return number >= 1 && number <= 5 ? number : number == 6 ? ML_ZH : number == 9 ? ML_PT : 0;
    }
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (!strncasecmp(s, names[i].start, strlen(names[i].start))) return names[i].lang;
    return 0;
}

int menu_lang_resolve(int setting, const char *albw_language, int game_language,
                      const char *const *system_tags, int n, const char **why) {
    if (setting > ML_AUTO && setting < ML_COUNT) {
        *why = "chosen";
        return setting;
    }
    int lang = lang_from_albw_language(albw_language);
    if (lang) {
        *why = "auto: ALBW_LANGUAGE";
        return lang;
    }
    if (game_language > 0 && game_language < ML_COUNT) {
        *why = "auto: game language";
        return game_language;
    }
    for (int i = 0; i < n; i++) {
        lang = menu_lang_from_tag(system_tags[i]);
        if (!lang) continue;
        *why = "auto: system language";
        return lang;
    }
    *why = "auto: no known system language";
    return ML_EN;
}

int menu_lang_force_english(int on) {
    int before = g_menu_lang_english;
    g_menu_lang_english = on != 0;
    return before;
}

/* the translation of key, else other */
static const char *menu_lang_find(const char *key, const char *other) {
    if (g_menu_lang == ML_EN || g_menu_lang_english) return other;
    int lo = 0, hi = MENU_LANG_TEXTS - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2, c = strcmp(key, menu_lang_keys + menu_lang_key_at[mid]);
        if (!c) {
            uint32_t at = menu_lang_text_at[g_menu_lang][mid];   /* 0: not translated */
            return at ? menu_lang_text + at : other;
        }
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return other;
}

const char *albw_tr(const char *en) { return menu_lang_find(en, en); }
const char *albw_trf(const char *en) { return menu_lang_find(en, en); }

const char *albw_trc(const char *key) {
    const char *mark = strchr(key, '\004');
    return menu_lang_find(key, mark ? mark + 1 : key);
}

void ui_utf8_trim(char *s) {
    size_t n = strlen(s), i = n;
    while (i && n - i < 3 && ((unsigned char)s[i - 1] & 0xC0u) == 0x80u) i--;
    if (!i) return;
    unsigned char lead = (unsigned char)s[i - 1];
    size_t len = lead >= 0xF0u ? 4 : lead >= 0xE0u ? 3 : lead >= 0xC0u ? 2 : 1;
    if (n - i + 1 < len) s[i - 1] = 0;
}

int ui_fmt(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    if (n && k >= 0) ui_utf8_trim(buf);   /* also what an argument was cut to before */
    return k;
}
