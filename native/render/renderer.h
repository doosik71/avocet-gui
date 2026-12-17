#ifndef AVOGUI_RENDERER_H
#define AVOGUI_RENDERER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int32_t ag_renderer_begin_window(int64_t window, void *native_display, uintptr_t native_handle,
                                 int32_t surface_kind, uint32_t *cpu_pixels,
                                 int width, int height, float scale, bool *uses_gpu_out);
int32_t ag_renderer_begin(int64_t window, uint32_t *pixels, int width, int height, float scale);
int32_t ag_renderer_fill_rect(int64_t window, float x, float y, float width, float height,
                              float r, float g, float b, float a);
int32_t ag_renderer_fill_rect_current(int64_t window, float x, float y, float width, float height);
int32_t ag_renderer_fill_rects_batch(int64_t window, const float *rects, int64_t count);
const char *ag_renderer_name(void);
bool ag_renderer_is_gpu(void);
void ag_renderer_destroy_window(int64_t window);
void ag_renderer_invalidate_window(int64_t window);
int32_t ag_renderer_end_offscreen(uint8_t *rgba_out, int64_t byte_count);
int32_t ag_renderer_end_window(int64_t window, bool visible,
                               bool has_damage, int32_t damage_x, int32_t damage_y,
                               int32_t damage_w, int32_t damage_h,
                               bool *gpu_presented_out);
int32_t ag_renderer_copy_fill_to_stroke(int64_t window);
int32_t ag_renderer_set_solid_fill(int64_t window, float r, float g, float b, float a);
int32_t ag_renderer_set_linear_fill(int64_t window, float x0, float y0, float x1, float y1,
                                    const float *stops, int64_t stop_count);
int32_t ag_renderer_set_radial_fill(int64_t window, float cx, float cy, float radius,
                                    const float *stops, int64_t stop_count);
int32_t ag_renderer_fill_rounded_rect(int64_t window, float x, float y, float width, float height, float radius);
int32_t ag_renderer_fill_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                              const float *coords, int64_t coord_count, int32_t fill_rule);
int32_t ag_renderer_draw_shadow(int64_t window, const int32_t *verbs, int64_t verb_count,
                                const float *coords, int64_t coord_count,
                                float offset_x, float offset_y, float blur, float spread,
                                float r, float g, float b, float a);
int32_t ag_renderer_stroke_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                                const float *coords, int64_t coord_count, float width, int32_t cap,
                                int32_t join, float miter_limit, const float *dashes,
                                int64_t dash_count, float dash_offset);
int32_t ag_renderer_push_clip(int64_t window, float x, float y, float width, float height);
int32_t ag_renderer_pop_clip(int64_t window);
int32_t ag_renderer_push_transform(int64_t window, float xx, float xy, float yx, float yy, float dx, float dy);
int32_t ag_renderer_pop_transform(int64_t window);
int32_t ag_renderer_push_layer(int64_t window, float opacity);
int32_t ag_renderer_pop_layer(int64_t window);
int32_t ag_renderer_draw_image(int64_t window, int64_t image_width, int64_t image_height,
                               const uint8_t *rgba, int64_t byte_count,
                               float x, float y, float width, float height);
int32_t ag_renderer_end(int64_t window);
int32_t ag_renderer_cancel(int64_t window);
int32_t ag_image_encode_png(int64_t width, int64_t height, const uint8_t *rgba,
                            int64_t byte_count, uint8_t **png_out, size_t *png_size_out);

#ifdef __cplusplus
}
#endif

#endif
