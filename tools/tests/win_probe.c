/* Windows probe for windows/loader.c code that only Windows can check (tools/tests/win_probe_test.sh builds it with
 * MinGW and ALBW.exe's manifest, and runs it on Windows; it is never ALBW.exe and touches nothing but its own work
 * folder).
 *   win_probe <work folder>     0 = passed, 1 = failed, 77 = cannot run here (skipped)
 * open_linux (ALBW_OPEN_BLOCK): open(O_CREAT | O_EXCL) never follows a link at the name, a dangling symbolic link
 * included (GitHub #122: _open(_O_EXCL) followed it and created its target). */
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "open_block.inc"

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

int main(int argc, char **argv) {
    if (argc != 2 || snprintf(work, sizeof work, "%s", argv[1]) >= (int)sizeof work) { printf("usage: win_probe <work folder>\n"); return 2; }
    if (GetACP() != CP_UTF8) { printf("win_probe: [skip] the manifest's UTF-8 code page is not in effect (GetACP %u: Windows before 10 1903?)\n", GetACP()); return 77; }
    CreateDirectoryA(work, NULL);
    t_open_excl();
    printf("win_probe: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
