#ifndef AVOGUI_TEXT_BACKEND_H
#define AVOGUI_TEXT_BACKEND_H

#include <blend2d/blend2d.h>
#include <stdint.h>

int32_t ag_text_render(BLContext *context, float x, float y, float width, float height,
                       const char *content, int64_t content_bytes, const int64_t *span_lengths,
                       const char *families, int64_t family_bytes, const int64_t *family_lengths,
                       const int64_t *font_ids, const int32_t *attributes, const float *values,
                       int64_t span_count);

#endif
