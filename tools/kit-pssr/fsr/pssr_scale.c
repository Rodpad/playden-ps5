/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pssr_scale.h"

#include <string.h>

/* Digits with one point at most: strtof follows the locale. */
static bool number(const char *text, size_t length, float *value) {
  float whole = 0, step = 1;
  bool point = false, digit = false;
  if (length > 8) return false;
  for (size_t i = 0; i < length; i++) {
    if (text[i] == '.' && !point) {
      point = true;
    } else if (text[i] >= '0' && text[i] <= '9') {
      digit = true;
      whole = whole * 10 + (float)(text[i] - '0');
      if (point) step *= 10;
    } else {
      return false;
    }
  }
  *value = whole / step;
  return digit && *value >= 1.0f && *value <= 3.0f;
}

bool pssr_scales_parse(const char *text, PssrScales *scales) {
  static const char *const names[PSSR_PRESETS] = {"up", "p", "b", "q", "uq", "uqp"};
  PssrScales read;
  memset(&read, 0, sizeof(read));
  memset(scales, 0, sizeof(*scales));
  while (text) {
    const char *const comma = strchr(text, ','), *const colon = strchr(text, ':');
    const char *const end = comma ? comma : text + strlen(text);
    float *into = NULL;
    if (!colon || colon >= end) return false;
    const size_t length = (size_t)(colon - text);
    if (length == 3 && !memcmp(text, "all", 3)) into = &read.fixed;
    for (int i = 0; i < PSSR_PRESETS; i++) {
      if (length == strlen(names[i]) && !memcmp(text, names[i], length)) into = &read.preset[i];
    }
    if (!into || !number(colon + 1, (size_t)(end - colon - 1), into)) return false;
    text = comma ? comma + 1 : NULL;
  }
  *scales = read;
  return pssr_scales_set(scales);
}

float pssr_scale(const PssrScales *scales, PssrPreset preset, float own) {
  if (!scales || own == 0.0f) return own;
  if (scales->fixed != 0.0f) return scales->fixed;
  return preset < PSSR_PRESETS && scales->preset[preset] != 0.0f ? scales->preset[preset] : own;
}

bool pssr_scales_set(const PssrScales *scales) {
  bool set = scales->fixed != 0.0f;
  for (int i = 0; i < PSSR_PRESETS; i++) set = set || scales->preset[i] != 0.0f;
  return set;
}
