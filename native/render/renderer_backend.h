#ifndef AVOGUI_RENDERER_BACKEND_H
#define AVOGUI_RENDERER_BACKEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AG_SURFACE_OFFSCREEN 0
#define AG_SURFACE_WIN32 1
#define AG_SURFACE_WAYLAND 2
#define AG_SURFACE_X11 3

#define AG_GPU_MODE_SOLID 0.0f
#define AG_GPU_MODE_LINEAR 1.0f
#define AG_GPU_MODE_RADIAL 2.0f
#define AG_GPU_MODE_TEXTURE 3.0f

struct ag_gpu_quad {
    float rect[4];      /* x, y, w, h in logical pixels */
    float xform0[4];    /* xx, xy, dx, radius */
    float xform1[4];    /* yx, yy, dy, mode */
    float color[4];     /* straight sRGB RGBA (or opacity in color[3] for texture) */
    float grad[4];      /* linear: (x0,y0,x1,y1), radial: (cx,cy,radius,0) */
    float uv_rect[4];   /* u0, v0, u1, v1 */
};

enum ag_gpu_op_kind {
    AG_GPU_OP_DRAW_QUADS = 0,
    AG_GPU_OP_SET_SCISSOR = 1,
    AG_GPU_OP_PUSH_LAYER = 2,
    AG_GPU_OP_POP_LAYER = 3
};

struct ag_gpu_op {
    int32_t kind;
    uint32_t first_quad;
    uint32_t quad_count;
    uint64_t texture_key;
    int32_t scissor[4]; /* physical pixels: x, y, w, h */
    float opacity;
};

struct ag_gpu_texture_upload {
    uint64_t key;
    int32_t width;
    int32_t height;
    const uint8_t *bgra; /* premultiplied BGRA8, stride = width * 4 */
};

struct ag_gpu_frame {
    int64_t window_id;
    void *native_display;
    uintptr_t native_handle;
    int32_t surface_kind;
    int32_t pixel_width;
    int32_t pixel_height;
    float scale;
    bool has_dirty;
    int32_t dirty_rect[4];
    const struct ag_gpu_quad *quads;
    size_t quad_count;
    const struct ag_gpu_op *ops;
    size_t op_count;
    const struct ag_gpu_texture_upload *uploads;
    size_t upload_count;
    bool present_window;
};

struct ag_gpu_backend {
    const char *(*name)(void);
    bool (*initialize)(void);
    bool (*has_texture)(uint64_t key);
    int32_t (*render_window)(const struct ag_gpu_frame *frame);
    int32_t (*render_offscreen)(const struct ag_gpu_frame *frame, uint8_t *rgba_out, int64_t byte_count);
    void (*destroy_window)(int64_t window_id);
    void (*shutdown)(void);
};

#ifdef _WIN32
const struct ag_gpu_backend *ag_d3d11_backend(void);
#else
const struct ag_gpu_backend *ag_vulkan_backend(void);
#endif

#ifdef __cplusplus
}
#endif

#endif
