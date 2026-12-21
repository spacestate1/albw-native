/* Windows probe for windows/loader.c code that only Windows can check (tools/tests/win_probe_test.sh builds it with
 * MinGW and ALBW.exe's manifest, and runs it on Windows; it is never ALBW.exe and touches nothing but its own work
 * folder).
 *   win_probe <work folder>     0 = passed, 1 = failed, 77 = cannot run here (skipped)
 * open_linux (ALBW_OPEN_BLOCK): open(O_CREAT | O_EXCL) never follows a link at the name, a dangling symbolic link
 * included (GitHub #122: _open(_O_EXCL) followed it and created its target).
 * Folders named outside ASCII: HOME, USERPROFILE, APPDATA and LOCALAPPDATA are set for this process only (by
 * win_probe_test.sh, through WSLENV) to a folder ...\Zoë\データ; they must arrive as UTF-8 (the manifest's
 * code page), and win_data_paths (ALBW_DATAPATHS_BLOCK) must name rom_path and albw.log under it, installed and
 * portable, with files written and read back through the narrow API and their names the same through the wide one. */
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "open_block.inc"
#define ALBW_PATH_MAX 1040
#include "datapaths_block.inc"

#define L_RDONLY 0
#define L_WRONLY 1
#define L_CREAT 0x40
#define L_EXCL 0x80
#define L_TRUNC 0x200

static int fails;
static char work[1024];
static void check(int ok, const char *what) {
    if (!ok) { printf("win_probe: FAIL %s (errno %d)\n", what, errno); fails++; }
}
static const char *at(const char *name) {
    static char b[4][1100];
    static int i;
    char *p = b[i++ & 3];
    snprintf(p, 1100, "%s\\%s", work, name);
    return p;
}
static int exists(const char *p) { return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES; }
static int excl(const char *p) { errno = 0; return open_linux(p, L_WRONLY | L_CREAT | L_EXCL); }

static void t_open_excl(void) {
    int fd = excl(at("new.tmp"));
    check(fd >= 0, "O_EXCL creates a new file");
    if (fd >= 0) { check(_write(fd, "a\nb", 3) == 3, "write"); _close(fd); }
    fd = excl(at("new.tmp"));
    check(fd < 0 && errno == EEXIST, "O_EXCL on an existing file: EEXIST");
    if (fd >= 0) _close(fd);
    fd = open_linux(at("new.tmp"), L_RDONLY);   /* binary mode: 3 bytes back, no \r added */
    char buf[8] = "";
    check(fd >= 0 && _read(fd, buf, sizeof buf) == 3 && !memcmp(buf, "a\nb", 3), "the file reads back as written");
    if (fd >= 0) _close(fd);
    fd = open_linux(at("plain.tmp"), L_WRONLY | L_CREAT | L_TRUNC);
    check(fd >= 0, "O_CREAT | O_TRUNC without O_EXCL");
    if (fd >= 0) _close(fd);
    check(CreateDirectoryA(at("dir"), NULL), "make a folder");
    fd = excl(at("dir"));
    check(fd < 0 && errno == EEXIST, "O_EXCL on a folder: EEXIST");
    fd = excl(at("no-such-folder\\x.tmp"));
    check(fd < 0 && errno == ENOENT, "O_EXCL in a missing folder: ENOENT");

    /* links: symbolic links need Developer Mode (or the right) to be made without elevation */
    if (!CreateSymbolicLinkA(at("dangling"), at("target.tmp"), 2 /* SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE */)) {
        printf("win_probe: [skip] links: cannot make a symbolic link here (error %lu: Developer Mode off?)\n", GetLastError());
    } else {
        fd = excl(at("dangling"));
        check(fd < 0 && errno == EEXIST, "O_EXCL on a dangling symbolic link: EEXIST");
        if (fd >= 0) _close(fd);
        check(!exists(at("target.tmp")), "O_EXCL on a dangling symbolic link creates no target");
        DeleteFileA(at("target.tmp"));
        DeleteFileA(at("dangling"));
        if (CreateSymbolicLinkA(at("live"), at("new.tmp"), 2)) {
            fd = excl(at("live"));
            check(fd < 0 && errno == EEXIST, "O_EXCL on a symbolic link to a file: EEXIST");
            if (fd >= 0) _close(fd);
            DeleteFileA(at("live"));
        }
    }
    DeleteFileA(at("new.tmp"));
    DeleteFileA(at("plain.tmp"));
    RemoveDirectoryA(at("dir"));
}

#define ZOE "Zo\xc3\xab"                                   /* Zoë */
#define DATA "\xe3\x83\x87\xe3\x83\xbc\xe3\x82\xbf"           /* データ */
#define GAME "\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0"             /* ゲーム */
static int ends_with(const char *s, const char *tail) {
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && !memcmp(s + a - b, tail, b);
}
static int is_dir(const char *p) {
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static void mkdirs(const char *path) {   /* every folder of a file's path (windows/update_check.h albw_win_upd_mkdirs) */
    char d[ALBW_PATH_MAX];
    snprintf(d, sizeof d, "%s", path);
    for (char *q = d + 3; *q; q++)
        if (*q == '/') { *q = 0; CreateDirectoryA(d, NULL); *q = '/'; }
}
static void put_line(const char *path, const char *line) {
    mkdirs(path);
    FILE *f = fopen(path, "w");
    check(f != NULL, path);
    if (!f) return;
    fprintf(f, "%s\n", line);
    fclose(f);
    char back[ALBW_PATH_MAX] = "";
    f = fopen(path, "r");
    if (f) { if (fgets(back, sizeof back, f)) back[strcspn(back, "\r\n")] = 0; fclose(f); }
    check(!strcmp(back, line), "a file under the folder reads back as written");
}
/* the last name in path, as the wide API lists it, is the UTF-8 name it was made with */
static void wide_name(const char *path, const char *name) {
    WCHAR w[ALBW_PATH_MAX];
    WIN32_FIND_DATAW fd;
    char u[ALBW_PATH_MAX] = "";
    HANDLE h = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, ALBW_PATH_MAX) > 0 ? FindFirstFileW(w, &fd)
                                                                                                   : INVALID_HANDLE_VALUE;
    if (h != INVALID_HANDLE_VALUE) {
        FindClose(h);
        WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, u, sizeof u, NULL, NULL);
    }
    if (strcmp(u, name)) { printf("win_probe: FAIL %s is listed as \"%s\", expected \"%s\"\n", path, u, name); fails++; }
}
static void t_nonascii(void) {
    const char *tail = "\\" ZOE "\\" DATA;
    const char *vars[] = {"HOME", "USERPROFILE"};
    for (int i = 0; i < 2; i++) {
        const char *v = getenv(vars[i]);
        if (!v || !ends_with(v, tail)) { printf("win_probe: FAIL %s is \"%s\", expected ...%s (UTF-8)\n", vars[i], v ? v : "(unset)", tail); fails++; return; }
    }
    char home[ALBW_PATH_MAX], exe[ALBW_PATH_MAX], want[ALBW_PATH_MAX + 64], line[ALBW_PATH_MAX];
    snprintf(home, sizeof home, "%s", getenv("HOME"));
    for (char *q = home; *q; q++) if (*q == '\\') *q = '/';   /* as the loader's slashes() */
    check(is_dir(home), "HOME is a folder (narrow API, UTF-8 name)");
    wide_name(home, DATA);
    snprintf(exe, sizeof exe, "%s/" GAME " " ZOE, home);
    check(CreateDirectoryA(exe, NULL), "make the game folder");
    WinDataPaths p;

    /* installed: rom_path under HOME, a ROM path outside ASCII kept byte for byte */
    check(!win_data_paths(&p, NULL, exe, is_dir, NULL, home) && !p.portable, "installed paths");
    snprintf(want, sizeof want, "%s/.config/albw-port/rom_path", home);
    check(!strcmp(p.rom_cfg, want), "installed: rom_path under HOME");
    snprintf(line, sizeof line, "C:/" GAME "/" ZOE ".3ds");
    put_line(p.rom_cfg, line);
    wide_name(p.rom_cfg, "rom_path");
    snprintf(want, sizeof want, "%s/.config/albw-port/" DATA ".tmp", home);
    int fd = excl(want);
    check(fd >= 0, "O_EXCL in the folder");
    if (fd >= 0) _close(fd);
    wide_name(want, DATA ".tmp");

    /* portable: an albw-data folder in the game folder; rom_path and albw.log inside it */
    snprintf(want, sizeof want, "%s/albw-data", exe);
    check(CreateDirectoryA(want, NULL), "make albw-data");
    check(!win_data_paths(&p, "", exe, is_dir, NULL, home) && p.portable && !strcmp(p.base, want), "portable paths");
    check(ends_with(p.rom_cfg, "/albw-data/config/albw-port/rom_path") && !strncmp(p.rom_cfg, exe, strlen(exe)), "portable: rom_path in albw-data");
    put_line(p.rom_cfg, line);
    snprintf(want, sizeof want, "%s/albw.log", p.log_dir);
    check(!strncmp(want, exe, strlen(exe)), "portable: albw.log in albw-data");
    put_line(want, "albw: log started");
}

int main(int argc, char **argv) {
    if (argc != 2 || snprintf(work, sizeof work, "%s", argv[1]) >= (int)sizeof work) { printf("usage: win_probe <work folder>\n"); return 2; }
    if (GetACP() != CP_UTF8) { printf("win_probe: [skip] the manifest's UTF-8 code page is not in effect (GetACP %u: Windows before 10 1903?)\n", GetACP()); return 77; }
    CreateDirectoryA(work, NULL);
    t_open_excl();
    t_nonascii();
    printf("win_probe: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
