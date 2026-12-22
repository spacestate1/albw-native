/* Host-side helpers of the right-eye pass wrapper (sdk/right_eye.c, docs/specs/SPEC-low-end-rendering.md
 * 4.1). Defined in sdk/gfx.c, whose statics are not saved in save states; right_eye.c keeps no state. */
#ifndef ALBW_SDK_GFX_RIGHT_EYE_H
#define ALBW_SDK_GFX_RIGHT_EYE_H

#include <stdint.h>

/* ALBW_RIGHT_EYE: 1 draws the right eye in full, as the 3DS does; default 0. Read once. */
int albw_gfx_right_eye_enabled(void);

/* ALBW_RIGHT_EYE_TRACE=1 (default off): counts the pass's runs and the ones that ran in full, and logs
 * each run that starts with captures waiting in the TaskRender object at `self`, with the stage and eye
 * of each. The left pass, just before, has already taken the left eye's. */
void albw_gfx_right_eye_trace(uint32_t self, int full);

#endif
