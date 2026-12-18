#pragma once
#include <stdint.h>

/* Single-screen mode's description popup (menu_control.c): the keys and the contact the player holds, and those the
 * game must not see until let go. The player's hands, not game state: menu_gesture.c is kept out of save states
 * (tools/gen_ssmap.py), so a load keeps a held key or contact the popup's until let go, and a key or contact the
 * saved popup held cannot take a press made after the save. */
typedef struct {
    uint32_t keys, eaten;   /* as last held; presses the game must not see (KEY_TOUCH: the contact too) */
    uint32_t touch_read;    /* albw_input_reads when the contact was pressed: the game has read it once this moves */
    int cancel;             /* a contact the game had read, taken: shown off its button until the game reads that */
    int cancel_x, cancel_y;
    uint32_t cancel_read;   /* albw_input_reads when it was taken */
} AlbwMenuHands;

extern AlbwMenuHands albw_menu_hands;
