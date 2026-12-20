/* windows/loader.c utf8_valid (the ALBW_UTF8_BLOCK, extracted by tools/run_host_tests.sh): with the UTF-8
 * manifest (windows/albw.manifest), a rom_path line that is not UTF-8 was saved by an older ALBW.exe in the
 * system's ANSI code page and is converted from it; a UTF-8 line is used as it is. */
#include <stdio.h>
#include <string.h>

#include "loader_utf8_block.inc"

static int fails;
static void check(const char *what, const char *s, int want) {
    int got = utf8_valid((const unsigned char *)s);
    if (got != want) {
        printf("FAIL %s: utf8_valid = %d, want %d\n", what, got, want);
        fails++;
    }
}

int main(void) {
    check("empty", "", 1);
    check("ASCII path", "C:/Users/Sean/roms/game.3ds", 1);
    check("UTF-8 Latin-1 letter", "C:/Users/Jos\xc3\xa9/game.3ds", 1);
    check("UTF-8 Cyrillic", "C:/\xd0\x98\xd0\xb3\xd1\x80\xd1\x8b/game.3ds", 1);
    check("UTF-8 CJK", "C:/\xe8\xa1\xa8/game.3ds", 1);
    check("UTF-8 4-byte", "C:/\xf0\x9f\x8e\xae/game.3ds", 1);
    check("cp1252 e-acute", "C:/Users/Jos\xe9/game.3ds", 0);
    check("cp1252 e-acute at the end", "C:/Users/Jos\xe9", 0);
    check("cp1251 Cyrillic", "C:/\xc8\xe3\xf0\xfb/game.3ds", 0);
    check("cp932 with a 0x5C trail byte", "C:/\x95\x5c/game.3ds", 0);
    check("overlong slash", "C:/\xc0\xaf", 0);
    check("overlong 3-byte", "C:/\xe0\x80\xaf", 0);
    check("UTF-16 surrogate", "C:/\xed\xa0\x80", 0);
    check("past U+10FFFF", "C:/\xf4\x90\x80\x80", 0);
    check("F5 lead byte", "C:/\xf5\x80\x80\x80", 0);
    check("cut-off sequence", "C:/\xe8\xa1", 0);
    check("lone continuation byte", "C:/\x80", 0);
    if (fails) return 1;
    printf("loader_utf8_test: ok\n");
    return 0;
}
