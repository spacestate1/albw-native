/* The save-state folder through the game's own lookup: runtime/savestate.c (albw_ss_slot_path, albw_ss_slot_info,
 * read_state) on top of sdk/fs.c's albw_rom_usa, which opens a made-up ROM header. One fresh process per case
 * (fork from a parent that never looks anything up), as at a game start (PR #168 review F5):
 *   - the first lookup names the folder from the ROM's region (states / states-usa), ALBW_STATE_DIR first;
 *   - a later lookup returns the same name, whatever the environment says by then (a load keeps this run's folder);
 *   - no folder is made by a lookup, only by a save.
 *   ss_slot_path_test <scratch folder> */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../savestate.c"

/* what the game's other parts give savestate.c and fs.c; nothing here is reached by a lookup */
const char *albw_exe_path(void) { return ""; }
int albw_arabic;
int cfg_language(void) { return 1; }
size_t arabic_archive_count(void) { return 0; }
size_t arabic_archive_size(const char *path) { (void)path; return 0; }
uint8_t *arabic_archive(const char *path, const uint8_t *src, size_t *size) { (void)path; (void)src; (void)size; return NULL; }
bool SDL_ShowSimpleMessageBox(uint32_t flags, const char *title, const char *text, void *window) { (void)flags; (void)title; (void)text; (void)window; return false; }

static const char *T;
static int is_dir(const char *p) { struct stat st; return !stat(p, &st) && S_ISDIR(st.st_mode); }
static int exists(const char *p) { struct stat st; return !stat(p, &st); }

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
/* a bare .cxi with an empty RomFS (as sdk/test/rom_usa_test.c): NCCH header, IVFC at 0x200, level 3 at 0x1200 */
static void make_rom(const char *path, const char *code) {
    static uint8_t b[0x2400];
    memset(b, 0, sizeof b);
    memcpy(b + 0x100, "NCCH", 4);
    memcpy(b + 0x150, code, strlen(code));
    put32(b + 0x1B0, 1);
    put32(b + 0x1B4, 0x11);
    memcpy(b + 0x200, "IVFC", 4);
    put32(b + 0x204, 0x10000);
    put32(b + 0x244, 0x1000);
    put32(b + 0x24C, 12);
    put32(b + 0x1200, 0x28);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(b, 1, sizeof b, f) != sizeof b || fclose(f)) { printf("ss_slot_path_test: cannot write %s\n", path); exit(2); }
}

/* the case's child: 0 = as expected */
typedef struct {
    const char *name, *rom;      /* rom: a file in T */
    const char *xdg, *state_dir; /* NULL: unset */
    const char *want;            /* the folder, or NULL: no name (the lookup fails) */
} Case;
static int child(const Case *c) {
    char rom[4096], home[4096], path[4300], again[4300], info[200], why[200], p[4400];
    int bad = 0;
    snprintf(rom, sizeof rom, "%s/%s", T, c->rom);
    snprintf(home, sizeof home, "%s/home", T);
    setenv("ALBW_ROM", rom, 1);
    setenv("HOME", home, 1);
    if (c->xdg) setenv("XDG_DATA_HOME", c->xdg, 1); else unsetenv("XDG_DATA_HOME");
    if (c->state_dir) setenv("ALBW_STATE_DIR", c->state_dir, 1); else unsetenv("ALBW_STATE_DIR");

    int r = albw_ss_slot_path(0, path, sizeof path);   /* the first lookup (at a game start: qol_clean_tmp) */
    if (!c->want) {
        if (r == 0) { printf("ss_slot_path_test: %s: got %s, expected no name\n", c->name, path); bad = 1; }
    } else {
        snprintf(p, sizeof p, "%s/slot1.state", c->want);
        if (r != 0 || strcmp(path, p)) { printf("ss_slot_path_test: %s: %d %s, expected %s\n", c->name, r, r ? "" : path, p); bad = 1; }
    }
    /* a later lookup: the same folder, though the environment changed (the name is kept for the run) */
    snprintf(p, sizeof p, "%s/moved", T);
    setenv("XDG_DATA_HOME", p, 1);
    if (!c->state_dir) unsetenv("ALBW_STATE_DIR");
    r = albw_ss_slot_path(9, again, sizeof again);
    if (!c->want) {
        if (r == 0) { printf("ss_slot_path_test: %s: later lookup got %s, expected no name\n", c->name, again); bad = 1; }
    } else {
        snprintf(p, sizeof p, "%s/slot10.state", c->want);
        if (r != 0 || strcmp(again, p)) { printf("ss_slot_path_test: %s: later lookup %d %s, expected %s\n", c->name, r, r ? "" : again, p); bad = 1; }
    }
    /* the menu's slot line and a load read the same (empty) folder */
    albw_ss_slot_info(0, info, sizeof info);
    SsBuf b = {0};
    int other = 0;
    strcpy(why, "");
    if (read_state(0, &b, why, sizeof why, &other) == 0) { printf("ss_slot_path_test: %s: a load found a state\n", c->name); bad = 1; }
    if (c->want && strcmp(why, "empty")) { printf("ss_slot_path_test: %s: load: %s, expected empty\n", c->name, why); bad = 1; }
    /* nothing was made by a lookup */
    if (c->want && exists(c->want)) { printf("ss_slot_path_test: %s: %s made before a save\n", c->name, c->want); bad = 1; }
    snprintf(p, sizeof p, "%s/data/albw-port", T);
    if (exists(p)) { printf("ss_slot_path_test: %s: %s made before a save\n", c->name, p); bad = 1; }
    snprintf(p, sizeof p, "%s/home/.local", T);
    if (exists(p)) { printf("ss_slot_path_test: %s: %s made before a save\n", c->name, p); bad = 1; }
    return bad;
}
static int run(const Case *c) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }
    if (pid == 0) { int bad = child(c); fflush(stdout); _exit(bad); }
    int st;
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st)) { printf("ss_slot_path_test: %s: the child died\n", c->name); return 1; }
    return WEXITSTATUS(st) != 0;
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: ss_slot_path_test <scratch folder>\n"); return 2; }
    T = argv[1];
    char p[4400], data[4200], home_states[4200], home_usa[4200], data_states[4200], data_usa[4200], mine[4200];
    snprintf(p, sizeof p, "%s/home", T);
    if (mkdir(p, 0755) && !is_dir(p)) { printf("ss_slot_path_test: cannot make %s\n", p); return 2; }
    snprintf(p, sizeof p, "%s/eu.cxi", T);
    make_rom(p, "CTR-P-BZLP");
    snprintf(p, sizeof p, "%s/us.cxi", T);
    make_rom(p, "CTR-P-BZLE");
    snprintf(p, sizeof p, "%s/rebuilt.cxi", T);
    make_rom(p, "");   /* no product code: played as the European ROM */
    snprintf(data, sizeof data, "%s/data", T);
    snprintf(data_states, sizeof data_states, "%s/data/albw-port/states", T);
    snprintf(data_usa, sizeof data_usa, "%s/data/albw-port/states-usa", T);
    snprintf(home_states, sizeof home_states, "%s/home/.local/share/albw-port/states", T);
    snprintf(home_usa, sizeof home_usa, "%s/home/.local/share/albw-port/states-usa", T);
    snprintf(mine, sizeof mine, "%s/mine", T);

    const Case cases[] = {
        {"European ROM", "eu.cxi", data, NULL, data_states},
        {"American ROM", "us.cxi", data, NULL, data_usa},
        {"rebuilt image", "rebuilt.cxi", data, NULL, data_states},
        {"European ROM, no XDG_DATA_HOME", "eu.cxi", NULL, NULL, home_states},
        {"American ROM, no XDG_DATA_HOME", "us.cxi", NULL, NULL, home_usa},
        {"American ROM, ALBW_STATE_DIR", "us.cxi", data, mine, mine},
        {"European ROM, ALBW_STATE_DIR", "eu.cxi", data, mine, mine},
    };
    int fails = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) fails += run(&cases[i]);
    if (fails) return 1;
    printf("ss_slot_path_test: ok (%zu cases)\n", sizeof cases / sizeof cases[0]);
    return 0;
}
