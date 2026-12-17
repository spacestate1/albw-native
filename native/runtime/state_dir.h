/* The save-state folder (runtime/savestate.c; tested by native/runtime/test/state_dir_test.c, no game needed).
 *
 * ALBW_STATE_DIR wins. Otherwise the folder follows the ROM's region (states load only with the ROM they were
 * saved with, so each release gets its own slots):
 *   European ROM  <data>/albw-port/states        (the folder every earlier version used: no migration)
 *   American ROM  <data>/albw-port/states-usa
 * <data> is XDG_DATA_HOME, else ~/.local/share. Portable mode (ALBW_DATA_DIR or an albw-data folder) sets
 * XDG_DATA_HOME first thing in main (runtime/entry.c albw_portable_dirs), Android points it at its data folder
 * (platform/android.c) and the Windows loader sets HOME to the user folder when it is unset, so the states follow
 * each of them. This only names the folder: do_save creates it (mkdirs) at the first save, not at startup. */
#ifndef ALBW_STATE_DIR_H
#define ALBW_STATE_DIR_H
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

static void ss_state_dir_for(char *out, size_t n, int usa) {
    const char *e = getenv("ALBW_STATE_DIR");
    if (e && *e) { snprintf(out, n, "%s", e); return; }
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    const char *leaf = usa ? "states-usa" : "states";
    if (x && *x) snprintf(out, n, "%s/albw-port/%s", x, leaf);
    else snprintf(out, n, "%s/.local/share/albw-port/%s", h ? h : ".", leaf);
}

/* mkdir -p: 0 when the folder exists afterwards */
static int mkdirs(const char *p) {
    char t[4096];
    snprintf(t, sizeof t, "%s", p);
    for (char *q = t + 1; *q; q++)
        if (*q == '/') { *q = 0; mkdir(t, 0755); *q = '/'; }
    return mkdir(t, 0755) == 0 || errno == EEXIST ? 0 : -1;
}
#endif
