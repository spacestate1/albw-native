/* How the name box opens (menu.c ALBW_NE_OPEN_BLOCK with ALBW_NE_EDIT_BLOCK, extracted by tools/run_host_tests.sh):
 * plat_name_entry goes by the font that is mounted (sdk/fs.c albw_name_font), plat_text_entry (the settings search)
 * never does, and only the Arabic font opens on the Arabic keypad and has a switch key. Both ways in: on the thread
 * that draws, and asked from a game thread; the suite also builds this with ThreadSanitizer, which sees whether that
 * request hands over the box's text and font (Codex review F2, F3). The window, SDL's mutexes, the drawing loop
 * (ne_run) and the mounted font are stand-ins. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "name_chars.h"
#include "ui_layout.h"

typedef pthread_mutex_t SDL_Mutex;
typedef pthread_cond_t SDL_Condition;
static SDL_Mutex *SDL_CreateMutex(void) { SDL_Mutex *m = malloc(sizeof *m); if (m) pthread_mutex_init(m, NULL); return m; }
static SDL_Condition *SDL_CreateCondition(void) { SDL_Condition *c = malloc(sizeof *c); if (c) pthread_cond_init(c, NULL); return c; }
#define SDL_LockMutex pthread_mutex_lock
#define SDL_UnlockMutex pthread_mutex_unlock
#define SDL_WaitCondition pthread_cond_wait
#define SDL_BroadcastCondition pthread_cond_broadcast
static int window, context, *win = &window, *ctx = &context;
static _Thread_local int *current;   /* the thread that draws has the context */
static int *SDL_GL_GetCurrentContext(void) { return current; }
static void albw_sched_block_begin(void) {}
static void albw_sched_block_end(void) {}

static int mounted, asked;           /* the font of the mounted RomFS; how often it was asked for */
int albw_name_font(void) { asked++; return mounted; }

static char g_ne_text[128], g_ne_old[128];
static unsigned g_ne_max;
static int g_ne_state, g_ne_ok, g_ne_fresh, g_ne_font, g_ne_base, g_ne_arabic_ok, g_ne_page;
static SDL_Mutex *g_ne_mu;
static SDL_Condition *g_ne_cv;

#include "ne_edit_block.inc"

static int page, switched, runs;     /* the page the box opened on, and the one the switch key gives */
static void ne_run(void) {
    runs++;
    page = g_ne_page;
    ne_switch_page();
    switched = g_ne_page;
    ne_switch_page();
    ne_type("a\xC3\xA9\xD8\xA8@");   /* a, e with acute, beh, at sign */
    if (page == UI_NE_ARABIC) ne_cycle(1), ne_cycle(-1);
    ne_type(" ");
    ne_del();
    g_ne_ok = 1;
}

#include "ne_open_block.inc"

static atomic_int done;
static struct { int search; char out[64]; int ok; } ask;
static void *game_thread(void *arg) {
    (void)arg;
    ask.ok = (ask.search ? plat_text_entry : plat_name_entry)("Link", ask.out, sizeof ask.out, 10);
    atomic_store_explicit(&done, 1, memory_order_relaxed);   /* no order given: the box must not need this one */
    return NULL;
}

static int fails;
static void open_with(int font, int search, int want_page, int want_switched, const char *want) {
    for (int threaded = 0; threaded < 2; threaded++) {
        mounted = font;
        asked = runs = 0;
        page = switched = -1;
        memset(&ask, 0, sizeof ask);
        ask.search = search;
        atomic_store(&done, 0);
        if (threaded) {
            pthread_t t;
            if (pthread_create(&t, NULL, game_thread, NULL)) abort();
            while (!atomic_load_explicit(&done, memory_order_relaxed)) { ne_service(); usleep(200); }
            pthread_join(t, NULL);
        } else {
            game_thread(NULL);
        }
        if (page != want_page || switched != want_switched || strcmp(ask.out, want) || ask.ok != 1 || runs != 1 || asked != !search) {
            fprintf(stderr, "FAIL font %d%s%s: page %d (want %d), after the switch key %d (want %d), \"%s\" (want \"%s\"), "
                    "result %d, box shown %d time(s), font asked for %d time(s)\n", font, search ? ", the settings search" : "",
                    threaded ? ", from a game thread" : "", page, want_page, switched, want_switched, ask.out, want, ask.ok, runs, asked);
            fails++;
        }
    }
}

int main(void) {
    current = ctx;
    open_with(NAME_FONT_STOCK, 0, UI_NE_LATIN, UI_NE_LATIN, "a\xC3\xA9");
    open_with(NAME_FONT_ARABIC, 0, UI_NE_ARABIC, UI_NE_LATIN_SWITCH, "a\xC3\xA9\xD8\xA8");
    open_with(NAME_FONT_REPLACED, 0, UI_NE_LATIN, UI_NE_LATIN, "a");
    for (int font = NAME_FONT_STOCK; font <= NAME_FONT_REPLACED; font++)   /* NAME_FONT_NONE, whatever is mounted */
        open_with(font, 1, UI_NE_LATIN, UI_NE_LATIN, "a@");
    if (fails) return 1;
    puts("name open: the mounted font, the page and the letters, on both threads: passed");
    return 0;
}
