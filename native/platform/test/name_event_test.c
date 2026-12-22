/* Name Entry's events (menu.c ALBW_NE_EVENT_BLOCK, the box's own loop included, with ALBW_NE_EDIT_BLOCK; extracted by
 * tools/run_host_tests.sh): typed text reaches the name, and the box takes nothing more once it is confirmed or
 * cancelled. What is left in the queue is for whoever polls next (the game, the Esc menu), but text is dropped: the
 * settings search would add it to the query just confirmed. SDL, the window and the drawing are stand-ins; its queue
 * is a list of frames, as SDL_PollEvent ends one poll at the events pumped for it. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "name_chars.h"
#include "ui_layout.h"

#define MENU_NOINLINE __attribute__((noinline))

/* ---- SDL, as far as the box uses it */
enum {
    FRAME_END,   /* (not SDL's) */
    SDL_EVENT_QUIT, SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_TEXT_INPUT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP,
    SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_UP, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_FINGER_DOWN,
    SDL_EVENT_WINDOW_MOVED, SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_DISPLAY_CHANGED,
    SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED, SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WINDOW_FOCUS_GAINED,
    SDL_EVENT_WINDOW_MINIMIZED, SDL_EVENT_WINDOW_RESTORED,
};
enum { SDLK_RETURN = 1, SDLK_KP_ENTER, SDLK_ESCAPE, SDLK_AC_BACK, SDLK_BACKSPACE, SDLK_UP, SDLK_DOWN, SDLK_TAB, SDLK_F11 };
enum { SDL_KMOD_ALT = 1, SDL_KMOD_CTRL = 2, SDL_KMOD_GUI = 4 };
enum {
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_START,
    SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
    SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
};
enum { SDL_BUTTON_LEFT = 1 };
typedef int SDL_Window, SDL_Keycode, SDL_Keymod;
typedef struct {
    int type;
    struct { const char *text; } text;
    struct { int key, mod, scancode; bool repeat; } key;
    struct { int which, button; } gbutton;
    struct { int button, windowID; float x, y; } button;
    struct { int windowID; float x, y; } tfinger;
    struct { int windowID; } window;
} SDL_Event;

static SDL_Event queue[32];
static int queued;
static void queue_drop(int i) { memmove(queue + i, queue + i + 1, (size_t)(--queued - i) * sizeof *queue); }
static bool SDL_PollEvent(SDL_Event *e) {
    if (!queued) return false;
    *e = queue[0];
    queue_drop(0);
    return e->type != FRAME_END;
}
static __attribute__((unused)) void SDL_FlushEvent(int type) {
    for (int i = queued - 1; i >= 0; i--) if (queue[i].type == type) queue_drop(i);
}
static float SDL_GetWindowPixelDensity(SDL_Window *w) { (void)w; return 1.0f; }
static int SDL_GetWindowID(SDL_Window *w) { return *w; }
static int text_input;
static void SDL_StartTextInput(SDL_Window *w) { (void)w; text_input = 1; }
static void SDL_StopTextInput(SDL_Window *w) { (void)w; text_input = 0; }
static void SDL_GL_MakeCurrent(SDL_Window *w, int *c) { (void)w, (void)c; }
static void SDL_GL_SwapWindow(SDL_Window *w) { (void)w; }

/* ---- the platform layer */
enum { SCREEN_TOP, SCREEN_BOTTOM };
enum { RMB_PAUSE_NE };
typedef struct { int ww, wh; } Layout;
static Layout g_layout;
static int window = 1, context, *win = &window, *ctx = &context, g_separate, g_layout_cfg, g_quit_req, g_ui_touch_seen;
static int rumble_paused, fresh_press, other_events, drawn;
static SDL_Window *menu_window(void) { return win; }
static SDL_Window *plat_window_of(int s) { (void)s; return win; }
static int layout_separate_visible(const int *cfg, int s) { (void)cfg, (void)s; return 1; }
static void plat_window_layout(int s, Layout *l) { (void)s; *l = g_layout; }
static void plat_layout_update(void) {}
static void plat_composite(const Layout *l) { (void)l; }
static void menu_gl_init(void) {}
static void plat_qol_event(const SDL_Event *e) { (void)e; }
static void plat_fullscreen_toggle(int sc) { (void)sc; }
static void plat_window_geom_event(int id) { (void)id; }
static void plat_check_display_vsync(void) {}
static void plat_rumble_focus_sync(void) {}
static void plat_rumble_pause_set(int why, int on) { (void)why; rumble_paused = on; }
static void input_suppress_scancode_until_release(int sc) { (void)sc; }
static void input_handle_event(const SDL_Event *e) { (void)e; other_events++; }
static int input_menu_button(int which, int button) { (void)which; return button; }
static void input_require_fresh_press(void) { fresh_press++; }
static uint64_t plat_ticks_ns(void) { return 0; }
static void pace_restart(void) {}
static void pace_to(uint64_t now, int percent) {
    (void)now, (void)percent;
    if (!queued) { fprintf(stderr, "name_event_test: the box is still open after the last event\n"); exit(1); }
}

static char g_ne_text[128], g_ne_old[128];
static unsigned g_ne_max;
static int g_ne_ok, g_ne_fresh, g_ne_font, g_ne_base, g_ne_arabic_ok, g_ne_page, g_ne_open;
static UiNeLayout g_ne_layout;
static void ne_draw(int ww, int wh) { (void)ww, (void)wh; drawn++; }

#include "ne_edit_block.inc"
#include "ne_event_block.inc"

#define ACUTE "\xCC\x81"   /* U+0301 */
#define KEY(k) {.type = SDL_EVENT_KEY_DOWN, .key = {.key = SDLK_##k}}
#define KEY_UP(k) {.type = SDL_EVENT_KEY_UP, .key = {.key = SDLK_##k}}
#define TEXT(s) {.type = SDL_EVENT_TEXT_INPUT, .text = {s}}
#define PAD(b) {.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN, .gbutton = {0, SDL_GAMEPAD_BUTTON_##b}}
#define NEXT_FRAME {.type = FRAME_END}

static int line, fails;
/* the box over these events; then its answer, and the events still in the queue */
static void box(const SDL_Event *e, int n, int ok, const char *want, const int *left, int nleft) {
    memcpy(queue, e, (size_t)n * sizeof *e);
    queued = n;
    fresh_press = g_quit_req = g_ne_ok = 0;
    ne_begin("Link", 10, NAME_FONT_STOCK);
    ne_run();
    int same = queued == nleft;
    for (int i = 0; same && i < nleft; i++) same = queue[i].type == left[i];
    if (g_ne_ok != ok || strcmp(g_ne_text, want) || !same) {
        fprintf(stderr, "name_event_test.c:%d: result %d (want %d), \"%s\" (want \"%s\"), %d event(s) left (want %d%s)\n",
                line, g_ne_ok, ok, g_ne_text, want, queued, nleft, queued == nleft && !same ? ", others" : "");
        fails++;
    }
    assert(!text_input && !rumble_paused && fresh_press == 1);
}
#define EVENTS(...) (const SDL_Event[]){__VA_ARGS__}, (int)(sizeof((const SDL_Event[]){__VA_ARGS__}) / sizeof(SDL_Event))
#define LEFT(...) (const int[]){__VA_ARGS__}, (int)(sizeof((const int[]){__VA_ARGS__}) / sizeof(int))
#define NOTHING NULL, 0
#define BOX line = __LINE__, box

int main(void) {
    /* typed text, also in several frames */
    BOX(EVENTS(TEXT("Zo\xC3\xAB"), KEY(RETURN)), 1, "Zo\xC3\xAB", NOTHING);
    BOX(EVENTS(TEXT("e"), NEXT_FRAME, TEXT(ACUTE), TEXT("a@"), NEXT_FRAME, KEY(BACKSPACE), PAD(START)), 1, "\xC3\xA9", NOTHING);
    BOX(EVENTS(TEXT("a"), KEY(ESCAPE)), 0, "Link", NOTHING);

    /* the first answer stands, whatever the same frame still brings */
    BOX(EVENTS(TEXT("e"), KEY(RETURN), TEXT(ACUTE)), 1, "e", NOTHING);
    BOX(EVENTS(TEXT("e"), KEY(RETURN), KEY(BACKSPACE)), 1, "e", LEFT(SDL_EVENT_KEY_DOWN));
    BOX(EVENTS(TEXT("e"), PAD(START), PAD(BACK)), 1, "e", LEFT(SDL_EVENT_GAMEPAD_BUTTON_DOWN));
    BOX(EVENTS(TEXT("a"), KEY(ESCAPE), KEY(RETURN)), 0, "Link", LEFT(SDL_EVENT_KEY_DOWN));
    assert(queue[0].key.key == SDLK_RETURN);

    g_ne_layout = (UiNeLayout){.fb_w = 100, .fb_h = 100, .ok_btn = {50, 50, 50, 50}};
    BOX(EVENTS(TEXT("e"), {.type = SDL_EVENT_FINGER_DOWN, .tfinger = {0, 0.75f, 0.75f}}, TEXT(ACUTE), {.type = SDL_EVENT_FINGER_DOWN}),
        1, "e", LEFT(SDL_EVENT_FINGER_DOWN));
    assert(g_ui_touch_seen);

    /* a key let go (input.c's bookkeeping) and a closed window reach the next one who polls */
    int others = other_events;
    BOX(EVENTS(KEY(RETURN), TEXT("x"), KEY_UP(RETURN), TEXT("y"), {.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED}, {.type = SDL_EVENT_QUIT}),
        1, "Link", LEFT(SDL_EVENT_KEY_UP, SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_QUIT));
    assert(!g_quit_req && other_events == others);

    /* the window closed under the box: cancelled, and the game is told */
    BOX(EVENTS(TEXT("a"), {.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED}, KEY(RETURN)), 0, "Link", LEFT(SDL_EVENT_KEY_DOWN));
    assert(g_quit_req);

    /* one window per screen: the same loop */
    g_separate = 1;
    drawn = 0;
    BOX(EVENTS(TEXT("a"), NEXT_FRAME, KEY(RETURN), TEXT("b")), 1, "a", NOTHING);
    assert(drawn == 2);

    if (fails) return 1;
    puts("name events: typed text, one answer, the rest left in the queue: passed");
    return 0;
}
