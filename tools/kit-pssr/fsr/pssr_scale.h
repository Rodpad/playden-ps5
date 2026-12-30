/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_PSSR_SCALE_H
#define PLAYDEN_PSSR_SCALE_H
/* The player's own scales in place of a quality mode's (PW_PSSR_SCALE, which Playden writes): plain arithmetic, tested
 * on any machine (tests/fsr_pssr_map_test.cpp). FSR and XeSS share the names. */
#include <stdbool.h>
#include <stdint.h>

typedef enum PssrPreset {
  PSSR_ULTRA_PERFORMANCE,
  PSSR_PERFORMANCE,
  PSSR_BALANCED,
  PSSR_QUALITY,
  PSSR_ULTRA_QUALITY,
  PSSR_ULTRA_QUALITY_PLUS,
  PSSR_PRESETS,
  PSSR_NATIVE = PSSR_PRESETS, /* only the fixed scale changes it */
} PssrPreset;

/* What the output's size is divided by; 0 where the game's own stays. */
typedef struct PssrScales {
  float fixed;
  float preset[PSSR_PRESETS];
} PssrScales;

/* "all:2.5" for every mode, or a list like "p:3.0,q:1.7" (up, p, b, q, uq, uqp). Scales are 1 to 3. False, with no
 * scale set, for anything else. */
bool pssr_scales_parse(const char *text, PssrScales *scales);
/* The scale to draw at for a mode whose own is given. scales may be NULL. */
float pssr_scale(const PssrScales *scales, PssrPreset preset, float own);
bool pssr_scales_set(const PssrScales *scales);

#endif
