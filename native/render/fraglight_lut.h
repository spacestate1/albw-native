/* One PICA fragment-lighting LUT data word (registers 0x1C8..0x1CF), decoded to the (value, delta)
 * pair of the fl_lut texture rows (fraglight.c: fl_lut_u / fl_lut_s compute value + delta * fraction).
 *
 *   bits  0-11  value, unsigned 0.12
 *   bits 12-23  delta to the next entry, SIGN-MAGNITUDE 1.11: bit 23 the sign, bits 12-22 the magnitude
 *
 * The delta is not two's complement (unlike the fog LUT's 13-bit delta, sdk/h3d.c): citro3d's
 * LightLut_FromArray writes 0x800 | |diff| * 0x800 for a negative difference, and the game's own LUT
 * files agree - every falling step of their tables is consistent with the next entry only when read
 * as sign-magnitude. Read as two's complement, a small fall (-m) became -(2048 - m) / 2047, about -1:
 * inside each entry the value dropped through the whole range and jumped back at the next entry, i.e.
 * one hard contour line per LUT entry wherever a table falls (stepped Fresnel / reflection / specular
 * gradients on rupees, weather vanes, water). Header only: no dependencies (host test
 * native/render/test/fraglight_lut_test.c). */
#pragma once
#include <stdint.h>

static inline void fraglight_lut_word(uint32_t w, float e[2]) {
    uint32_t d = (w >> 12) & 0xFFF;
    float mag = (float)(d & 0x7FF) / 2047.0f;
    e[0] = (float)(w & 0xFFF) / 4095.0f;
    e[1] = (d & 0x800) ? -mag : mag;
}

/* RED: not implemented yet */
static inline void fraglight_lut_repair_v1(float e[2]) { (void)e; }
