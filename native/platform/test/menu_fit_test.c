/* Every label and value of the Esc menu's rows, in every language, fits its place in the common windows. Where the
 * English does not fit either, the translation is no wider than the English. The texts come from
 * "gen_menu_lang.py extract" (menu_fit_texts.inc, tools/run_host_tests.sh). */
#include "../ui_layout.c"

static const struct { const char *slot, *key; } g_text[] = {
#include "menu_fit_texts.inc"
};

static const struct { int w, h; float pd, ds; } g_window[] = {
    { 1920, 1080, 1, 1 }, { 1280, 800, 1, 1 }, { 1280, 720, 1, 1 }, { 1080, 2400, 1, 2.625f }, { 2400, 1080, 1, 2.625f },
};

/* A row's English, or its translation, with the longest usual thing in place of each %s and %d */
static void fill(char *out, size_t n, const char *key) {
    const char *s = albw_trc(key);
    size_t at = 0;
    while (*s && at + 24 < n) {
        if (s[0] != '%' || !strchr("sd%", s[1]) || !s[1]) { out[at++] = *s++; continue; }
        at += (size_t)snprintf(out + at, n - at, "%s", s[1] == 's' ? "v0.10.12" : s[1] == 'd' ? "10" : "%");
        s += 2;
    }
    out[at] = 0;
}

static UiWorkspaceLayout g_layout;
static float g_room;

/* the text's width less its room, at the size the menu draws it */
static float excess(const char *slot, const char *key) {
    char s[400];
    const UiMetrics *m = &g_layout.m;
    fill(s, sizeof s, key);
    int is_label = !strcmp(slot, "label");
    g_room = is_label ? g_layout.rows[0].label.w - 14.0f * m->scale : g_layout.rows[0].value_pill.w - 16.0f * m->scale;
    float px = is_label ? ui_label_px(m, s, g_room) : ui_value_px(m, s, g_room);
    return ui_text_width(s, px) - g_room;
}

int main(void) {
    int failed = 0, texts = (int)(sizeof g_text / sizeof *g_text);
    for (size_t w = 0; w < sizeof g_window / sizeof *g_window; w++) {
        UiMetrics m;
        UiRowSpec row = { .kind = UI_ROW_CYCLE, .enabled = 1, .has_stepper = 1 };
        menu_lang_set(ML_EN);
        ui_compute_metrics(&m, g_window[w].w, g_window[w].h, g_window[w].pd, g_window[w].ds, 100, 0, 0, 0, 0, 0, 0);
        ui_workspace_compute(&g_layout, &m, &row, 1, 0.0f, 0);
        for (int i = 0; i < texts; i++) {
            if (!strcmp(g_text[i].key, "Auto: %s")) continue;   /* a language's name: never cut (menu_draw) */
            menu_lang_set(ML_EN);
            float english = excess(g_text[i].slot, g_text[i].key);
            for (int lang = ML_FR; lang < ML_COUNT; lang++) {
                menu_lang_set(lang);
                float over = excess(g_text[i].slot, g_text[i].key);
                if (over <= 0.0f || over <= english) continue;
                failed++;
                fprintf(stderr, "menu_fit_test: %dx%d, %s, %s: %.0f px too wide for %.0f: \"%s\"\n", g_window[w].w, g_window[w].h,
                        menu_lang_key(lang), g_text[i].slot, over, g_room, albw_trc(g_text[i].key));
            }
        }
    }
    if (failed || texts < 150) { fprintf(stderr, "menu_fit_test: %d of %d texts do not fit\n", failed, texts); return 1; }
    printf("menu_fit_test: %d labels and values fit in every language\n", texts);
    return 0;
}
