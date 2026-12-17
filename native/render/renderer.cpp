#include "renderer.h"
#include "renderer_backend.h"
#include "text_backend.h"
#include "avogui.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <blend2d/blend2d.h>
#include <lunasvg.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

// Initialize the static Blend2D runtime before constructing its global objects.
BLRuntimeInitializer blend2d_runtime;

struct Affine2D {
    float xx = 1.0f, xy = 0.0f, dx = 0.0f;
    float yx = 0.0f, yy = 1.0f, dy = 0.0f;
};

Affine2D mul_affine(const Affine2D &a, const Affine2D &b)
{
    return Affine2D{
        a.xx * b.xx + a.xy * b.yx,
        a.xx * b.xy + a.xy * b.yy,
        a.xx * b.dx + a.xy * b.dy + a.dx,
        a.yx * b.xx + a.yy * b.yx,
        a.yx * b.xy + a.yy * b.yy,
        a.yx * b.dx + a.yy * b.dy + a.dy
    };
}

struct RectF {
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    bool valid() const { return x1 > x0 && y1 > y0; }
};

RectF transform_rect(const Affine2D &m, float x, float y, float w, float h)
{
    const float xs[4] = { x, x + w, x, x + w };
    const float ys[4] = { y, y, y + h, y + h };
    RectF out{ 1e30f, 1e30f, -1e30f, -1e30f };
    for (int i = 0; i < 4; ++i) {
        const float px = m.xx * xs[i] + m.xy * ys[i] + m.dx;
        const float py = m.yx * xs[i] + m.yy * ys[i] + m.dy;
        out.x0 = std::min(out.x0, px);
        out.y0 = std::min(out.y0, py);
        out.x1 = std::max(out.x1, px);
        out.y1 = std::max(out.y1, py);
    }
    return out;
}

RectF union_rect(const RectF &a, const RectF &b)
{
    if (!a.valid()) return b;
    if (!b.valid()) return a;
    return RectF{
        std::min(a.x0, b.x0), std::min(a.y0, b.y0),
        std::max(a.x1, b.x1), std::max(a.y1, b.y1)
    };
}

bool rects_intersect(const RectF &a, const RectF &b)
{
    return a.valid() && b.valid() && a.x0 < b.x1 && a.x1 > b.x0 && a.y0 < b.y1 && a.y1 > b.y0;
}

uint64_t fnv_init() { return UINT64_C(14695981039346656037); }
void fnv_mix(uint64_t &h, const void *data, size_t len)
{
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= UINT64_C(1099511628211);
    }
}
template<typename T>
void fnv_val(uint64_t &h, const T &v) { fnv_mix(h, &v, sizeof(v)); }

uint8_t channel(float value)
{
    if (!std::isfinite(value) || value <= 0.0f) return 0;
    if (value >= 1.0f) return 255;
    return static_cast<uint8_t>(value * 255.0f + 0.5f);
}

BLRgba32 to_bl_rgba32(float r, float g, float b, float a)
{
    return BLRgba32((uint32_t(channel(a)) << 24) | (uint32_t(channel(r)) << 16) |
                    (uint32_t(channel(g)) << 8) | uint32_t(channel(b)));
}

enum class PaintKind { Solid, Linear, Radial };

struct PaintSpec {
    PaintKind kind = PaintKind::Solid;
    float color[4] = { 0, 0, 0, 1 };
    float grad[4] = { 0, 0, 0, 0 };
    std::vector<float> stops; // 5 floats per stop: at, r, g, b, a

    uint64_t hash() const
    {
        uint64_t h = fnv_init();
        int k = static_cast<int>(kind);
        fnv_val(h, k);
        if (kind == PaintKind::Solid) {
            fnv_mix(h, color, sizeof(color));
        } else {
            fnv_mix(h, grad, sizeof(grad));
            if (!stops.empty()) fnv_mix(h, stops.data(), stops.size() * sizeof(float));
        }
        return h;
    }
};

enum class CmdKind {
    FillRect,
    FillRoundedRect,
    FillPath,
    StrokePath,
    Shadow,
    Text,
    Image,
    PushClip,
    PopClip,
    PushTransform,
    PopTransform,
    PushLayer,
    PopLayer
};

struct RecordedCmd {
    CmdKind kind = CmdKind::FillRect;
    uint64_t hash = 0;
    RectF world_bounds{};
    float rect[4] = { 0, 0, 0, 0 };
    float radius = 0.0f;
    PaintSpec paint;
    std::vector<int32_t> verbs;
    std::vector<float> coords;
    int32_t fill_rule = 0;
    // Stroke
    float stroke_width = 1.0f;
    int32_t cap = 0, join = 0;
    float miter_limit = 4.0f, dash_offset = 0.0f;
    std::vector<float> dashes;
    // Shadow
    float shadow_offset[2] = { 0, 0 };
    float shadow_blur = 0.0f, shadow_spread = 0.0f;
    float shadow_color[4] = { 0, 0, 0, 0 };
    // Text
    std::string text_content, text_families;
    std::vector<int64_t> span_lengths, family_lengths, font_ids;
    std::vector<int32_t> text_attributes;
    std::vector<float> text_values;
    int64_t span_count = 0;
    // Image
    int64_t img_w = 0, img_h = 0;
    std::vector<uint8_t> img_rgba;
    // Transform / Layer
    Affine2D transform{};
    float opacity = 1.0f;
};

struct WindowHistory {
    int width = 0;
    int height = 0;
    float scale = 0.0f;
    bool was_gpu = false;
    std::vector<RecordedCmd> cmds;
    std::vector<uint32_t> cpu_pixels;
};

enum class SavedState { Clip, Transform, Layer };

struct ActiveFrame {
    int64_t window_id = 0;
    void *native_display = nullptr;
    uintptr_t native_handle = 0;
    int32_t surface_kind = AG_SURFACE_OFFSCREEN;
    uint32_t *cpu_pixels = nullptr;
    int width = 0;
    int height = 0;
    float scale = 1.0f;
    bool offscreen = false;
    PaintSpec current_fill;
    PaintSpec current_stroke;
    std::vector<SavedState> state_stack;
    std::vector<Affine2D> xform_stack;
    std::vector<RecordedCmd> cmds;
};

ActiveFrame frame_state;
std::unordered_map<int64_t, WindowHistory> window_history;
std::unordered_map<uint64_t, std::pair<int32_t, int32_t>> gpu_text_dims;

bool active(int64_t window)
{
    return window != 0 && window == frame_state.window_id;
}

std::string env_renderer_mode()
{
#ifdef _WIN32
    char buf[64]{};
    DWORD len = GetEnvironmentVariableA("AVOCET_GUI_RENDERER", buf, static_cast<DWORD>(sizeof(buf)));
    if (len == 0 || len >= sizeof(buf)) return "auto";
    std::string s(buf, len);
#else
    const char *raw = std::getenv("AVOCET_GUI_RENDERER");
    if (!raw || !*raw) return "auto";
    std::string s(raw);
#endif
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    for (char &ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

const ag_gpu_backend *select_gpu_backend()
{
    const std::string mode = env_renderer_mode();
    if (mode == "cpu") return nullptr;
    const ag_gpu_backend *gpu = nullptr;
#ifdef _WIN32
    gpu = ag_d3d11_backend();
#else
    gpu = ag_vulkan_backend();
#endif
    if (gpu && gpu->initialize()) return gpu;
    return nullptr;
}

bool build_path(BLPath &path, const int32_t *verbs, int64_t verb_count,
                const float *coords, int64_t coord_count)
{
    if (!verbs || verb_count <= 0 || coord_count < 0 || (coord_count && !coords)) return false;
    int64_t index = 0;
    auto point = [&]() {
        if (index + 2 > coord_count || !std::isfinite(coords[index]) || !std::isfinite(coords[index + 1]))
            return false;
        index += 2;
        return true;
    };
    for (int64_t i = 0; i < verb_count; ++i) {
        switch (verbs[i]) {
        case 0:
            if (!point()) return false;
            path.move_to(coords[index - 2], coords[index - 1]);
            break;
        case 1:
            if (!point()) return false;
            path.line_to(coords[index - 2], coords[index - 1]);
            break;
        case 2:
            if (index + 4 > coord_count) return false;
            for (int j = 0; j < 4; ++j) if (!std::isfinite(coords[index + j])) return false;
            path.quad_to(coords[index], coords[index + 1], coords[index + 2], coords[index + 3]);
            index += 4;
            break;
        case 3:
            if (index + 6 > coord_count) return false;
            for (int j = 0; j < 6; ++j) if (!std::isfinite(coords[index + j])) return false;
            path.cubic_to(coords[index], coords[index + 1], coords[index + 2], coords[index + 3],
                          coords[index + 4], coords[index + 5]);
            index += 6;
            break;
        case 4:
            path.close();
            break;
        default:
            return false;
        }
    }
    return index == coord_count;
}

bool validate_stops(const float *stops, int64_t count)
{
    if (!stops || count < 2 || count > INT64_MAX / 5) return false;
    float previous = -1.0f;
    for (int64_t i = 0; i < count; ++i) {
        const float *stop = stops + i * 5;
        if (!std::isfinite(stop[0]) || stop[0] < 0.0f || stop[0] > 1.0f || stop[0] < previous ||
            !std::isfinite(stop[1]) || !std::isfinite(stop[2]) || !std::isfinite(stop[3]) ||
            !std::isfinite(stop[4])) return false;
        previous = stop[0];
    }
    return true;
}

bool apply_bl_paint(BLContext &ctx, const PaintSpec &paint, bool stroke)
{
    if (paint.kind == PaintKind::Solid) {
        BLRgba32 c = to_bl_rgba32(paint.color[0], paint.color[1], paint.color[2], paint.color[3]);
        return (stroke ? ctx.set_stroke_style(c) : ctx.set_fill_style(c)) == BL_SUCCESS;
    }
    const size_t count = paint.stops.size() / 5;
    std::vector<BLGradientStop> stops;
    stops.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const float *s = paint.stops.data() + i * 5;
        stops.emplace_back(s[0], to_bl_rgba32(s[1], s[2], s[3], s[4]));
    }
    BLGradient grad;
    if (paint.kind == PaintKind::Linear) {
        if (grad.create(BLLinearGradientValues(paint.grad[0], paint.grad[1], paint.grad[2], paint.grad[3]),
                        BL_EXTEND_MODE_PAD, stops.data(), stops.size()) != BL_SUCCESS) return false;
    } else {
        if (grad.create(BLRadialGradientValues(paint.grad[0], paint.grad[1], paint.grad[0], paint.grad[1],
                                               0.0, paint.grad[2]),
                        BL_EXTEND_MODE_PAD, stops.data(), stops.size()) != BL_SUCCESS) return false;
    }
    return (stroke ? ctx.set_stroke_style(grad) : ctx.set_fill_style(grad)) == BL_SUCCESS;
}

bool gaussian_blur(BLImage &image, double sigma)
{
    if (sigma <= 0.0) return true;
    const int width = image.width();
    const int height = image.height();
    BLImageData data;
    if (image.get_data(&data) != BL_SUCCESS || !data.pixel_data || data.format != BL_FORMAT_PRGB32)
        return false;
    const int radius = std::max(1, static_cast<int>(std::ceil(sigma * 3.0)));
    std::vector<double> kernel(static_cast<size_t>(radius * 2 + 1));
    double weight_sum = 0.0;
    for (int i = -radius; i <= radius; ++i) {
        const double weight = std::exp(-(double(i * i)) / (2.0 * sigma * sigma));
        kernel[static_cast<size_t>(i + radius)] = weight;
        weight_sum += weight;
    }
    for (double &weight : kernel) weight /= weight_sum;

    std::vector<uint8_t> horizontal(static_cast<size_t>(height) * static_cast<size_t>(width) * 4);
    const auto *source = static_cast<const uint8_t *>(data.pixel_data);
    for (int y = 0; y < height; ++y) {
        const uint8_t *row = source + static_cast<int64_t>(y) * data.stride;
        for (int x = 0; x < width; ++x) {
            const size_t dst = (static_cast<size_t>(y) * width + x) * 4;
            for (int c = 0; c < 4; ++c) {
                double value = 0.0;
                for (int k = -radius; k <= radius; ++k) {
                    const int sx = std::clamp(x + k, 0, width - 1);
                    value += row[sx * 4 + c] * kernel[static_cast<size_t>(k + radius)];
                }
                horizontal[dst + c] = static_cast<uint8_t>(std::clamp(std::lround(value), 0L, 255L));
            }
        }
    }
    for (int y = 0; y < height; ++y) {
        uint8_t *row = const_cast<uint8_t *>(source + static_cast<int64_t>(y) * data.stride);
        for (int x = 0; x < width; ++x) {
            const size_t dst = (static_cast<size_t>(y) * width + x) * 4;
            for (int c = 0; c < 4; ++c) {
                double value = 0.0;
                for (int k = -radius; k <= radius; ++k) {
                    const int sy = std::clamp(y + k, 0, height - 1);
                    const size_t src = (static_cast<size_t>(sy) * width + x) * 4;
                    value += horizontal[src + c] * kernel[static_cast<size_t>(k + radius)];
                }
                row[x * 4 + c] = static_cast<uint8_t>(std::clamp(std::lround(value), 0L, 255L));
            }
        }
    }
    return true;
}

// Compute dirty bounding box in logical coordinates between prev and current command lists.
// Returns false if frames are 100% identical (no redraw needed).
bool compute_dirty_region(const std::vector<RecordedCmd> &prev, const std::vector<RecordedCmd> &cur,
                          float logical_w, float logical_h, RectF &dirty_out)
{
    if (prev.size() == cur.size()) {
        bool identical = true;
        for (size_t i = 0; i < cur.size(); ++i) {
            if (prev[i].kind != cur[i].kind || prev[i].hash != cur[i].hash) {
                identical = false;
                break;
            }
        }
        if (identical) {
            dirty_out = {};
            return false;
        }
    }

    // Check if structural state ops (clip/transform/layer) changed; if so, redraw full viewport safely.
    const size_t common = std::min(prev.size(), cur.size());
    size_t first_diff = 0;
    while (first_diff < common && prev[first_diff].kind == cur[first_diff].kind &&
           prev[first_diff].hash == cur[first_diff].hash) {
        ++first_diff;
    }
    size_t tail = 0;
    while (first_diff + tail < common &&
           prev[prev.size() - 1 - tail].kind == cur[cur.size() - 1 - tail].kind &&
           prev[prev.size() - 1 - tail].hash == cur[cur.size() - 1 - tail].hash) {
        ++tail;
    }

    RectF dirty{};
    auto is_state_op = [](CmdKind k) {
        return k == CmdKind::PushClip || k == CmdKind::PopClip ||
               k == CmdKind::PushTransform || k == CmdKind::PopTransform ||
               k == CmdKind::PushLayer || k == CmdKind::PopLayer;
    };
    for (size_t i = first_diff; i < prev.size() - tail; ++i) {
        if (is_state_op(prev[i].kind)) {
            dirty_out = RectF{ 0.0f, 0.0f, logical_w, logical_h };
            return true;
        }
        dirty = union_rect(dirty, prev[i].world_bounds);
    }
    for (size_t i = first_diff; i < cur.size() - tail; ++i) {
        if (is_state_op(cur[i].kind)) {
            dirty_out = RectF{ 0.0f, 0.0f, logical_w, logical_h };
            return true;
        }
        dirty = union_rect(dirty, cur[i].world_bounds);
    }
    if (!dirty.valid()) {
        dirty_out = RectF{ 0.0f, 0.0f, logical_w, logical_h };
        return true;
    }
    // Expand by 2 logical pixels for antialiasing safety and clamp to viewport.
    dirty.x0 = std::max(0.0f, std::floor(dirty.x0 - 2.0f));
    dirty.y0 = std::max(0.0f, std::floor(dirty.y0 - 2.0f));
    dirty.x1 = std::min(logical_w, std::ceil(dirty.x1 + 2.0f));
    dirty.y1 = std::min(logical_h, std::ceil(dirty.y1 + 2.0f));
    dirty_out = dirty;
    return true;
}

BLRectI clamp_rect_i(int32_t x, int32_t y, int32_t w, int32_t h, int32_t max_w, int32_t max_h)
{
    if (w <= 0 || h <= 0 || max_w <= 0 || max_h <= 0) return BLRectI{ 0, 0, 0, 0 };
    const int64_t x0 = std::max<int64_t>(0, x);
    const int64_t y0 = std::max<int64_t>(0, y);
    const int64_t x1 = std::min<int64_t>(max_w, static_cast<int64_t>(x) + static_cast<int64_t>(w));
    const int64_t y1 = std::min<int64_t>(max_h, static_cast<int64_t>(y) + static_cast<int64_t>(h));
    if (x1 <= x0 || y1 <= y0) return BLRectI{ 0, 0, 0, 0 };
    return BLRectI{ static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0) };
}

BLRectI rectf_to_physical_px(const RectF &r, float scale, int32_t max_w, int32_t max_h)
{
    if (!r.valid() || max_w <= 0 || max_h <= 0) return BLRectI{ 0, 0, 0, 0 };
    const float s = scale > 0.0f ? scale : 1.0f;
    const int32_t x0 = static_cast<int32_t>(std::floor(r.x0 * s));
    const int32_t y0 = static_cast<int32_t>(std::floor(r.y0 * s));
    const int32_t x1 = static_cast<int32_t>(std::ceil(r.x1 * s));
    const int32_t y1 = static_cast<int32_t>(std::ceil(r.y1 * s));
    return clamp_rect_i(x0, y0, x1 - x0, y1 - y0, max_w, max_h);
}

BLRectI union_rect_i(const BLRectI &a, const BLRectI &b)
{
    if (a.w <= 0 || a.h <= 0) return b;
    if (b.w <= 0 || b.h <= 0) return a;
    const int x0 = std::min(a.x, b.x);
    const int y0 = std::min(a.y, b.y);
    const int x1 = std::max(a.x + a.w, b.x + b.w);
    const int y1 = std::max(a.y + a.h, b.y + b.h);
    return BLRectI{ x0, y0, x1 - x0, y1 - y0 };
}

int32_t execute_cpu(const ActiveFrame &f, uint32_t *pixels, bool partial, const BLRectI &dirty_px)
{
    if (!pixels) return AG_RENDER;
    BLImage target;
    if (target.create_from_data(f.width, f.height, BL_FORMAT_XRGB32, pixels,
                                static_cast<intptr_t>(f.width) * 4) != BL_SUCCESS)
        return AG_RENDER;
    BLContext root_ctx;
    if (root_ctx.begin(target) != BL_SUCCESS) return AG_RENDER;

    RectF cull{};
    const bool use_partial = partial && dirty_px.w > 0 && dirty_px.h > 0;
    if (use_partial) {
        /* Clip and clear in exact physical pixel coordinates before scaling to avoid 1 px DPI hairlines. */
        root_ctx.clip_to_rect(dirty_px);
        root_ctx.clear_rect(dirty_px);
        root_ctx.scale(f.scale, f.scale);
        const float inv_s = f.scale > 0.0f ? (1.0f / f.scale) : 1.0f;
        cull = RectF{
            static_cast<float>(dirty_px.x) * inv_s,
            static_cast<float>(dirty_px.y) * inv_s,
            static_cast<float>(dirty_px.x + dirty_px.w) * inv_s,
            static_cast<float>(dirty_px.y + dirty_px.h) * inv_s
        };
    } else {
        root_ctx.clear_all();
        root_ctx.scale(f.scale, f.scale);
    }

    struct Layer {
        BLImage img;
        BLContext *parent;
        std::unique_ptr<BLContext> child;
        double opacity;
    };
    struct Saved {
        SavedState kind;
        BLContextCookie cookie;
        BLContext *owner;
    };
    BLContext *ctx = &root_ctx;
    std::vector<Saved> saved;
    std::vector<Layer> layers;
    int32_t rc = 0;

    for (const RecordedCmd &cmd : f.cmds) {
        if (use_partial && layers.empty() && cmd.kind != CmdKind::PushClip && cmd.kind != CmdKind::PopClip &&
            cmd.kind != CmdKind::PushTransform && cmd.kind != CmdKind::PopTransform &&
            cmd.kind != CmdKind::PushLayer && cmd.kind != CmdKind::PopLayer) {
            if (!rects_intersect(cmd.world_bounds, cull)) continue;
        }
        switch (cmd.kind) {
        case CmdKind::FillRect:
            if (!apply_bl_paint(*ctx, cmd.paint, false) ||
                ctx->fill_rect(cmd.rect[0], cmd.rect[1], cmd.rect[2], cmd.rect[3]) != BL_SUCCESS)
                rc = AG_RENDER;
            break;
        case CmdKind::FillRoundedRect:
            if (!apply_bl_paint(*ctx, cmd.paint, false) ||
                ctx->fill_round_rect(cmd.rect[0], cmd.rect[1], cmd.rect[2], cmd.rect[3], cmd.radius) != BL_SUCCESS)
                rc = AG_RENDER;
            break;
        case CmdKind::FillPath: {
            BLPath path;
            if (!build_path(path, cmd.verbs.data(), static_cast<int64_t>(cmd.verbs.size()),
                            cmd.coords.data(), static_cast<int64_t>(cmd.coords.size())) ||
                !apply_bl_paint(*ctx, cmd.paint, false) ||
                ctx->set_fill_rule(cmd.fill_rule == 0 ? BL_FILL_RULE_NON_ZERO : BL_FILL_RULE_EVEN_ODD) != BL_SUCCESS ||
                ctx->fill_path(path) != BL_SUCCESS)
                rc = AG_RENDER;
            break;
        }
        case CmdKind::StrokePath: {
            BLPath path;
            const BLStrokeCap caps[] = { BL_STROKE_CAP_BUTT, BL_STROKE_CAP_ROUND, BL_STROKE_CAP_SQUARE };
            const BLStrokeJoin joins[] = { BL_STROKE_JOIN_MITER_CLIP, BL_STROKE_JOIN_ROUND, BL_STROKE_JOIN_BEVEL };
            BLArray<double> dash_arr;
            std::vector<double> dash_vals(cmd.dashes.begin(), cmd.dashes.end());
            if (!dash_vals.empty()) dash_arr.assign_data(BLArrayView<double>{ dash_vals.data(), dash_vals.size() });
            if (!build_path(path, cmd.verbs.data(), static_cast<int64_t>(cmd.verbs.size()),
                            cmd.coords.data(), static_cast<int64_t>(cmd.coords.size())) ||
                !apply_bl_paint(*ctx, cmd.paint, true) ||
                ctx->set_stroke_width(cmd.stroke_width) != BL_SUCCESS ||
                ctx->set_stroke_caps(caps[cmd.cap]) != BL_SUCCESS ||
                ctx->set_stroke_join(joins[cmd.join]) != BL_SUCCESS ||
                ctx->set_stroke_miter_limit(cmd.miter_limit) != BL_SUCCESS ||
                ctx->set_stroke_dash_offset(cmd.dash_offset) != BL_SUCCESS ||
                ctx->set_stroke_dash_array(dash_arr) != BL_SUCCESS ||
                ctx->stroke_path(path) != BL_SUCCESS)
                rc = AG_RENDER;
            break;
        }
        case CmdKind::Shadow: {
            BLPath path;
            BLImage shadow;
            if (!build_path(path, cmd.verbs.data(), static_cast<int64_t>(cmd.verbs.size()),
                            cmd.coords.data(), static_cast<int64_t>(cmd.coords.size())) ||
                shadow.create(f.width, f.height, BL_FORMAT_PRGB32) != BL_SUCCESS) {
                rc = AG_RENDER;
                break;
            }
            BLContext sctx(shadow);
            sctx.clear_all();
            sctx.set_transform(ctx->final_transform());
            sctx.translate(cmd.shadow_offset[0], cmd.shadow_offset[1]);
            BLRgba32 col = to_bl_rgba32(cmd.shadow_color[0], cmd.shadow_color[1], cmd.shadow_color[2], cmd.shadow_color[3]);
            sctx.set_fill_style(col);
            sctx.fill_path(path);
            if (cmd.shadow_spread > 0.0f) {
                sctx.set_stroke_style(col);
                sctx.set_stroke_width(double(cmd.shadow_spread) * 2.0);
                sctx.stroke_path(path);
            }
            sctx.end();
            const BLMatrix2D &xf = ctx->final_transform();
            const double sx = std::hypot(xf.m00, xf.m10);
            const double sy = std::hypot(xf.m01, xf.m11);
            if (!gaussian_blur(shadow, double(cmd.shadow_blur) * std::max(sx, sy))) {
                rc = AG_RENDER;
                break;
            }
            BLContextCookie cookie;
            ctx->save(cookie);
            const double old_alpha = ctx->global_alpha();
            ctx->reset_transform();
            ctx->set_global_alpha(old_alpha);
            ctx->blit_image(BLPointI(0, 0), shadow);
            ctx->restore(cookie);
            break;
        }
        case CmdKind::Text: {
            rc = ag_text_render(ctx, cmd.rect[0], cmd.rect[1], cmd.rect[2], cmd.rect[3],
                                cmd.text_content.data(), static_cast<int64_t>(cmd.text_content.size()),
                                cmd.span_lengths.data(), cmd.text_families.data(),
                                static_cast<int64_t>(cmd.text_families.size()), cmd.family_lengths.data(),
                                cmd.font_ids.data(), cmd.text_attributes.data(), cmd.text_values.data(),
                                cmd.span_count);
            break;
        }
        case CmdKind::Image: {
            BLImage image;
            BLImageData idata;
            if (image.create(static_cast<int>(cmd.img_w), static_cast<int>(cmd.img_h), BL_FORMAT_PRGB32) != BL_SUCCESS ||
                image.get_data(&idata) != BL_SUCCESS || !idata.pixel_data) {
                rc = AG_RENDER;
                break;
            }
            auto *dst = static_cast<uint8_t *>(idata.pixel_data);
            for (int64_t row = 0; row < cmd.img_h; ++row) {
                uint8_t *line = dst + row * idata.stride;
                for (int64_t col = 0; col < cmd.img_w; ++col) {
                    const size_t off = static_cast<size_t>((row * cmd.img_w + col) * 4);
                    const unsigned a = cmd.img_rgba[off + 3];
                    line[col * 4 + 0] = static_cast<uint8_t>((unsigned(cmd.img_rgba[off + 2]) * a + 127) / 255);
                    line[col * 4 + 1] = static_cast<uint8_t>((unsigned(cmd.img_rgba[off + 1]) * a + 127) / 255);
                    line[col * 4 + 2] = static_cast<uint8_t>((unsigned(cmd.img_rgba[off + 0]) * a + 127) / 255);
                    line[col * 4 + 3] = static_cast<uint8_t>(a);
                }
            }
            if (ctx->blit_image(BLRect(cmd.rect[0], cmd.rect[1], cmd.rect[2], cmd.rect[3]), image) != BL_SUCCESS)
                rc = AG_RENDER;
            break;
        }
        case CmdKind::PushClip: {
            BLContextCookie cookie;
            if (ctx->save(cookie) != BL_SUCCESS ||
                ctx->clip_to_rect(cmd.rect[0], cmd.rect[1], cmd.rect[2], cmd.rect[3]) != BL_SUCCESS) {
                rc = AG_RENDER;
            } else {
                saved.push_back(Saved{ SavedState::Clip, cookie, ctx });
            }
            break;
        }
        case CmdKind::PopClip:
            if (saved.empty() || saved.back().kind != SavedState::Clip || saved.back().owner != ctx) {
                rc = AG_INVALID;
            } else {
                ctx->restore(saved.back().cookie);
                saved.pop_back();
            }
            break;
        case CmdKind::PushTransform: {
            BLContextCookie cookie;
            const Affine2D &t = cmd.transform;
            if (ctx->save(cookie) != BL_SUCCESS ||
                ctx->apply_transform(BLMatrix2D(t.xx, t.yx, t.xy, t.yy, t.dx, t.dy)) != BL_SUCCESS) {
                rc = AG_RENDER;
            } else {
                saved.push_back(Saved{ SavedState::Transform, cookie, ctx });
            }
            break;
        }
        case CmdKind::PopTransform:
            if (saved.empty() || saved.back().kind != SavedState::Transform || saved.back().owner != ctx) {
                rc = AG_INVALID;
            } else {
                ctx->restore(saved.back().cookie);
                saved.pop_back();
            }
            break;
        case CmdKind::PushLayer: {
            BLImage limg;
            auto child = std::make_unique<BLContext>();
            if (limg.create(f.width, f.height, BL_FORMAT_PRGB32) != BL_SUCCESS ||
                child->begin(limg) != BL_SUCCESS) {
                rc = AG_RENDER;
                break;
            }
            child->clear_all();
            child->set_transform(ctx->final_transform());
            child->set_global_alpha(1.0);
            BLContext *parent = ctx;
            layers.push_back(Layer{ std::move(limg), parent, std::move(child), cmd.opacity });
            ctx = layers.back().child.get();
            saved.push_back(Saved{ SavedState::Layer, BLContextCookie{}, parent });
            break;
        }
        case CmdKind::PopLayer: {
            if (layers.empty() || saved.empty() || saved.back().kind != SavedState::Layer ||
                saved.back().owner != layers.back().parent || ctx != layers.back().child.get()) {
                rc = AG_INVALID;
                break;
            }
            Layer &layer = layers.back();
            layer.child->end();
            ctx = layer.parent;
            BLContextCookie cookie;
            ctx->save(cookie);
            const double prev_alpha = ctx->global_alpha();
            ctx->set_global_alpha(prev_alpha * layer.opacity);
            ctx->reset_transform();
            ctx->blit_image(BLPointI(0, 0), layer.img);
            ctx->restore(cookie);
            saved.pop_back();
            layers.pop_back();
            break;
        }
        }
        if (rc < 0) break;
    }

    while (!layers.empty()) {
        layers.back().child->end();
        ctx = layers.back().parent;
        layers.pop_back();
    }
    root_ctx.end();
    return rc == 0 && saved.empty() ? 0 : (rc < 0 ? rc : AG_INVALID);
}

// Build 256x1 premultiplied BGRA gradient ramp texture matching Blend2D sRGB stop interpolation.
std::vector<uint8_t> build_gradient_ramp(const PaintSpec &paint)
{
    std::vector<uint8_t> bgra(256 * 4, 0);
    const size_t count = paint.stops.size() / 5;
    if (count < 2) return bgra;
    for (int i = 0; i < 256; ++i) {
        const float t = static_cast<float>(i) / 255.0f;
        size_t s1 = 1;
        while (s1 < count - 1 && paint.stops[s1 * 5] < t) ++s1;
        const float *a = paint.stops.data() + (s1 - 1) * 5;
        const float *b = paint.stops.data() + s1 * 5;
        float f = 0.0f;
        if (t <= a[0]) f = 0.0f;
        else if (t >= b[0]) f = 1.0f;
        else if (b[0] > a[0]) f = (t - a[0]) / (b[0] - a[0]);
        // Blend2D interpolates premultiplied sRGB channels between stops.
        const float a0 = std::clamp(a[4], 0.0f, 1.0f), a1 = std::clamp(b[4], 0.0f, 1.0f);
        const float out_a = a0 + (a1 - a0) * f;
        const float pr = a[1] * a0 + (b[1] * a1 - a[1] * a0) * f;
        const float pg = a[2] * a0 + (b[2] * a1 - a[2] * a0) * f;
        const float pb = a[3] * a0 + (b[3] * a1 - a[3] * a0) * f;
        bgra[i * 4 + 0] = channel(pb);
        bgra[i * 4 + 1] = channel(pg);
        bgra[i * 4 + 2] = channel(pr);
        bgra[i * 4 + 3] = channel(out_a);
    }
    return bgra;
}

bool extract_bl_bgra(BLImage &img, std::vector<uint8_t> &out)
{
    BLImageData data;
    if (img.get_data(&data) != BL_SUCCESS || !data.pixel_data) return false;
    const int w = img.width(), h = img.height();
    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    const auto *src = static_cast<const uint8_t *>(data.pixel_data);
    for (int y = 0; y < h; ++y)
        std::memcpy(out.data() + static_cast<size_t>(y) * w * 4, src + static_cast<intptr_t>(y) * data.stride,
                    static_cast<size_t>(w) * 4);
    return true;
}

int32_t compile_and_submit_gpu(const ActiveFrame &f, const ag_gpu_backend *gpu, bool visible,
                               uint8_t *offscreen_rgba, int64_t offscreen_bytes)
{
    std::vector<ag_gpu_quad> quads;
    std::vector<ag_gpu_op> ops;
    std::vector<std::vector<uint8_t>> upload_storage;
    std::vector<ag_gpu_texture_upload> uploads;
    std::unordered_map<uint64_t, bool> queued_keys;

    auto ensure_upload = [&](uint64_t key, int32_t w, int32_t h, auto &&producer) -> bool {
        if (gpu->has_texture(key) || queued_keys.count(key)) return true;
        std::vector<uint8_t> pixels;
        if (!producer(pixels) || pixels.empty()) return false;
        upload_storage.push_back(std::move(pixels));
        uploads.push_back(ag_gpu_texture_upload{ key, w, h, upload_storage.back().data() });
        queued_keys[key] = true;
        return true;
    };

    auto push_quad = [&](const ag_gpu_quad &q, uint64_t tex_key) {
        const uint32_t idx = static_cast<uint32_t>(quads.size());
        quads.push_back(q);
        if (!ops.empty() && ops.back().kind == AG_GPU_OP_DRAW_QUADS &&
            ops.back().texture_key == tex_key &&
            ops.back().first_quad + ops.back().quad_count == idx) {
            ops.back().quad_count += 1;
        } else {
            ag_gpu_op op{};
            op.kind = AG_GPU_OP_DRAW_QUADS;
            op.first_quad = idx;
            op.quad_count = 1;
            op.texture_key = tex_key;
            ops.push_back(op);
        }
    };

    struct ScissorRect { int32_t x, y, w, h; };
    std::vector<ScissorRect> clip_stack;
    clip_stack.push_back(ScissorRect{ 0, 0, f.width, f.height });
    std::vector<Affine2D> xform_stack;
    xform_stack.push_back(Affine2D{});
    std::vector<float> layer_opacities;

    auto emit_scissor = [&](const ScissorRect &sc) {
        ag_gpu_op op{};
        op.kind = AG_GPU_OP_SET_SCISSOR;
        op.scissor[0] = sc.x;
        op.scissor[1] = sc.y;
        op.scissor[2] = sc.w;
        op.scissor[3] = sc.h;
        ops.push_back(op);
    };

    for (const RecordedCmd &cmd : f.cmds) {
        const Affine2D &xf = xform_stack.back();
        switch (cmd.kind) {
        case CmdKind::FillRect:
        case CmdKind::FillRoundedRect: {
            if (cmd.rect[2] <= 0.0f || cmd.rect[3] <= 0.0f) break;
            ag_gpu_quad q{};
            q.rect[0] = cmd.rect[0]; q.rect[1] = cmd.rect[1];
            q.rect[2] = cmd.rect[2]; q.rect[3] = cmd.rect[3];
            q.xform0[0] = xf.xx; q.xform0[1] = xf.xy; q.xform0[2] = xf.dx;
            q.xform0[3] = (cmd.kind == CmdKind::FillRoundedRect) ? cmd.radius : 0.0f;
            q.xform1[0] = xf.yx; q.xform1[1] = xf.yy; q.xform1[2] = xf.dy;
            q.uv_rect[2] = 1.0f; q.uv_rect[3] = 1.0f;
            uint64_t tex_key = 0;
            if (cmd.paint.kind == PaintKind::Solid) {
                q.xform1[3] = AG_GPU_MODE_SOLID;
                std::memcpy(q.color, cmd.paint.color, sizeof(q.color));
            } else {
                q.xform1[3] = (cmd.paint.kind == PaintKind::Linear) ? AG_GPU_MODE_LINEAR : AG_GPU_MODE_RADIAL;
                std::memcpy(q.grad, cmd.paint.grad, sizeof(q.grad));
                q.color[3] = 1.0f;
                tex_key = cmd.paint.hash() ^ UINT64_C(0x4752414452414D50);
                if (!ensure_upload(tex_key, 256, 1, [&](std::vector<uint8_t> &out) {
                    out = build_gradient_ramp(cmd.paint);
                    return true;
                })) return AG_RENDER;
            }
            push_quad(q, tex_key);
            break;
        }
        case CmdKind::Image: {
            if (cmd.rect[2] <= 0.0f || cmd.rect[3] <= 0.0f || cmd.img_w <= 0 || cmd.img_h <= 0) break;
            uint64_t key = fnv_init();
            fnv_val(key, cmd.img_w);
            fnv_val(key, cmd.img_h);
            fnv_mix(key, cmd.img_rgba.data(), cmd.img_rgba.size());
            key ^= UINT64_C(0x494D4147454B4559);
            if (!ensure_upload(key, static_cast<int32_t>(cmd.img_w), static_cast<int32_t>(cmd.img_h),
                [&](std::vector<uint8_t> &out) {
                    out.resize(cmd.img_rgba.size());
                    const size_t pixels = cmd.img_rgba.size() / 4;
                    for (size_t i = 0; i < pixels; ++i) {
                        const unsigned a = cmd.img_rgba[i * 4 + 3];
                        out[i * 4 + 0] = static_cast<uint8_t>((unsigned(cmd.img_rgba[i * 4 + 2]) * a + 127) / 255);
                        out[i * 4 + 1] = static_cast<uint8_t>((unsigned(cmd.img_rgba[i * 4 + 1]) * a + 127) / 255);
                        out[i * 4 + 2] = static_cast<uint8_t>((unsigned(cmd.img_rgba[i * 4 + 0]) * a + 127) / 255);
                        out[i * 4 + 3] = static_cast<uint8_t>(a);
                    }
                    return true;
                })) return AG_RENDER;

            ag_gpu_quad q{};
            q.rect[0] = cmd.rect[0]; q.rect[1] = cmd.rect[1];
            q.rect[2] = cmd.rect[2]; q.rect[3] = cmd.rect[3];
            q.xform0[0] = xf.xx; q.xform0[1] = xf.xy; q.xform0[2] = xf.dx;
            q.xform1[0] = xf.yx; q.xform1[1] = xf.yy; q.xform1[2] = xf.dy;
            q.xform1[3] = AG_GPU_MODE_TEXTURE;
            q.color[0] = q.color[1] = q.color[2] = q.color[3] = 1.0f;
            q.uv_rect[2] = 1.0f; q.uv_rect[3] = 1.0f;
            push_quad(q, key);
            break;
        }
        case CmdKind::Text: {
            if (cmd.rect[2] <= 0.0f || cmd.rect[3] <= 0.0f || cmd.span_count == 0) break;
            const float eff_scale = std::max(0.5f, f.scale * std::max(std::hypot(xf.xx, xf.yx), std::hypot(xf.xy, xf.yy)));
            uint64_t key = cmd.hash;
            fnv_val(key, eff_scale);
            key ^= UINT64_C(0x5445585443414348);

            int32_t tex_w = 0, tex_h = 0;
            float tight_w = cmd.rect[2], tight_h = cmd.rect[3];
            auto dim_it = gpu_text_dims.find(key);
            if (dim_it != gpu_text_dims.end() && gpu->has_texture(key)) {
                tex_w = dim_it->second.first;
                tex_h = dim_it->second.second;
            } else {
                float mw = 0.0f, mh = 0.0f, mb = 0.0f;
                int64_t ml = 0;
                if (ag_text_measure_spans(cmd.text_content.data(), static_cast<int64_t>(cmd.text_content.size()),
                                          cmd.span_lengths.data(), cmd.text_families.data(),
                                          static_cast<int64_t>(cmd.text_families.size()), cmd.family_lengths.data(),
                                          cmd.font_ids.data(), cmd.text_attributes.data(), cmd.text_values.data(),
                                          cmd.span_count, cmd.rect[2], 1, &mw, &mh, &mb, &ml) == 0) {
                    tight_w = std::max(1.0f, std::min(cmd.rect[2], std::ceil(mw + 4.0f)));
                    tight_h = std::max(1.0f, std::min(cmd.rect[3], std::ceil(mh + 4.0f)));
                }
                const int32_t max_w = std::max<int32_t>(1, f.width * 2);
                const int32_t max_h = std::max<int32_t>(1, f.height * 2);
                tex_w = std::clamp<int32_t>(static_cast<int32_t>(std::ceil(tight_w * eff_scale)), 1, max_w);
                tex_h = std::clamp<int32_t>(static_cast<int32_t>(std::ceil(tight_h * eff_scale)), 1, max_h);
                if (!ensure_upload(key, tex_w, tex_h, [&](std::vector<uint8_t> &out) {
                    BLImage img;
                    if (img.create(tex_w, tex_h, BL_FORMAT_PRGB32) != BL_SUCCESS) return false;
                    BLContext ctx(img);
                    ctx.clear_all();
                    ctx.scale(eff_scale, eff_scale);
                    int32_t trc = ag_text_render(&ctx, 0.0f, 0.0f, tight_w, tight_h,
                                                 cmd.text_content.data(), static_cast<int64_t>(cmd.text_content.size()),
                                                 cmd.span_lengths.data(), cmd.text_families.data(),
                                                 static_cast<int64_t>(cmd.text_families.size()), cmd.family_lengths.data(),
                                                 cmd.font_ids.data(), cmd.text_attributes.data(), cmd.text_values.data(),
                                                 cmd.span_count);
                    ctx.end();
                    return trc == 0 && extract_bl_bgra(img, out);
                })) return AG_RENDER;
                if (gpu_text_dims.size() >= 4096) gpu_text_dims.clear();
                gpu_text_dims[key] = { tex_w, tex_h };
            }

            ag_gpu_quad q{};
            q.rect[0] = cmd.rect[0]; q.rect[1] = cmd.rect[1];
            q.rect[2] = static_cast<float>(tex_w) / eff_scale;
            q.rect[3] = static_cast<float>(tex_h) / eff_scale;
            q.xform0[0] = xf.xx; q.xform0[1] = xf.xy; q.xform0[2] = xf.dx;
            q.xform1[0] = xf.yx; q.xform1[1] = xf.yy; q.xform1[2] = xf.dy;
            q.xform1[3] = AG_GPU_MODE_TEXTURE;
            q.color[0] = q.color[1] = q.color[2] = q.color[3] = 1.0f;
            q.uv_rect[2] = 1.0f; q.uv_rect[3] = 1.0f;
            push_quad(q, key);
            break;
        }
        case CmdKind::FillPath:
        case CmdKind::StrokePath:
        case CmdKind::Shadow: {
            BLPath path;
            if (!build_path(path, cmd.verbs.data(), static_cast<int64_t>(cmd.verbs.size()),
                            cmd.coords.data(), static_cast<int64_t>(cmd.coords.size()))) return AG_INVALID;
            BLBox box{};
            if (path.get_bounding_box(&box) != BL_SUCCESS) break;
            double pad = 2.0;
            if (cmd.kind == CmdKind::StrokePath) {
                pad = std::max<double>(2.0, double(cmd.stroke_width) * std::max<double>(1.0, cmd.miter_limit) + 2.0);
            } else if (cmd.kind == CmdKind::Shadow) {
                pad = double(cmd.shadow_spread) + double(cmd.shadow_blur) * 3.0 + 4.0;
                box.x0 += cmd.shadow_offset[0]; box.x1 += cmd.shadow_offset[0];
                box.y0 += cmd.shadow_offset[1]; box.y1 += cmd.shadow_offset[1];
            }
            const float bx0 = static_cast<float>(std::floor(box.x0 - pad));
            const float by0 = static_cast<float>(std::floor(box.y0 - pad));
            const float bw = static_cast<float>(std::ceil(box.x1 + pad)) - bx0;
            const float bh = static_cast<float>(std::ceil(box.y1 + pad)) - by0;
            if (bw <= 0.0f || bh <= 0.0f) break;

            const float eff_scale = std::max(0.5f, f.scale * std::max(std::hypot(xf.xx, xf.yx), std::hypot(xf.xy, xf.yy)));
            const int32_t tex_w = std::clamp<int32_t>(static_cast<int32_t>(std::ceil(bw * eff_scale)), 1, f.width * 2);
            const int32_t tex_h = std::clamp<int32_t>(static_cast<int32_t>(std::ceil(bh * eff_scale)), 1, f.height * 2);
            uint64_t key = cmd.hash;
            fnv_val(key, tex_w);
            fnv_val(key, tex_h);
            fnv_val(key, eff_scale);
            key ^= UINT64_C(0x5041544843414348);

            if (!ensure_upload(key, tex_w, tex_h, [&](std::vector<uint8_t> &out) {
                BLImage img;
                if (img.create(tex_w, tex_h, BL_FORMAT_PRGB32) != BL_SUCCESS) return false;
                BLContext ctx(img);
                ctx.clear_all();
                ctx.scale(eff_scale, eff_scale);
                ctx.translate(-bx0, -by0);
                bool ok = true;
                if (cmd.kind == CmdKind::FillPath) {
                    ok = apply_bl_paint(ctx, cmd.paint, false) &&
                         ctx.set_fill_rule(cmd.fill_rule == 0 ? BL_FILL_RULE_NON_ZERO : BL_FILL_RULE_EVEN_ODD) == BL_SUCCESS &&
                         ctx.fill_path(path) == BL_SUCCESS;
                } else if (cmd.kind == CmdKind::StrokePath) {
                    const BLStrokeCap caps[] = { BL_STROKE_CAP_BUTT, BL_STROKE_CAP_ROUND, BL_STROKE_CAP_SQUARE };
                    const BLStrokeJoin joins[] = { BL_STROKE_JOIN_MITER_CLIP, BL_STROKE_JOIN_ROUND, BL_STROKE_JOIN_BEVEL };
                    BLArray<double> dash_arr;
                    std::vector<double> dash_vals(cmd.dashes.begin(), cmd.dashes.end());
                    if (!dash_vals.empty()) dash_arr.assign_data(BLArrayView<double>{ dash_vals.data(), dash_vals.size() });
                    ok = apply_bl_paint(ctx, cmd.paint, true) &&
                         ctx.set_stroke_width(cmd.stroke_width) == BL_SUCCESS &&
                         ctx.set_stroke_caps(caps[cmd.cap]) == BL_SUCCESS &&
                         ctx.set_stroke_join(joins[cmd.join]) == BL_SUCCESS &&
                         ctx.set_stroke_miter_limit(cmd.miter_limit) == BL_SUCCESS &&
                         ctx.set_stroke_dash_offset(cmd.dash_offset) == BL_SUCCESS &&
                         ctx.set_stroke_dash_array(dash_arr) == BL_SUCCESS &&
                         ctx.stroke_path(path) == BL_SUCCESS;
                } else {
                    ctx.translate(cmd.shadow_offset[0], cmd.shadow_offset[1]);
                    BLRgba32 col = to_bl_rgba32(cmd.shadow_color[0], cmd.shadow_color[1], cmd.shadow_color[2], cmd.shadow_color[3]);
                    ctx.set_fill_style(col);
                    ctx.fill_path(path);
                    if (cmd.shadow_spread > 0.0f) {
                        ctx.set_stroke_style(col);
                        ctx.set_stroke_width(double(cmd.shadow_spread) * 2.0);
                        ctx.stroke_path(path);
                    }
                    ctx.end();
                    return gaussian_blur(img, double(cmd.shadow_blur) * eff_scale) && extract_bl_bgra(img, out);
                }
                ctx.end();
                return ok && extract_bl_bgra(img, out);
            })) return AG_RENDER;

            ag_gpu_quad q{};
            q.rect[0] = bx0; q.rect[1] = by0;
            q.rect[2] = static_cast<float>(tex_w) / eff_scale;
            q.rect[3] = static_cast<float>(tex_h) / eff_scale;
            q.xform0[0] = xf.xx; q.xform0[1] = xf.xy; q.xform0[2] = xf.dx;
            q.xform1[0] = xf.yx; q.xform1[1] = xf.yy; q.xform1[2] = xf.dy;
            q.xform1[3] = AG_GPU_MODE_TEXTURE;
            q.color[0] = q.color[1] = q.color[2] = q.color[3] = 1.0f;
            q.uv_rect[2] = 1.0f; q.uv_rect[3] = 1.0f;
            push_quad(q, key);
            break;
        }
        case CmdKind::PushClip: {
            RectF tr = transform_rect(xf, cmd.rect[0], cmd.rect[1], cmd.rect[2], cmd.rect[3]);
            const ScissorRect &cur = clip_stack.back();
            int32_t x0 = std::max<int32_t>(cur.x, static_cast<int32_t>(std::floor(tr.x0 * f.scale)));
            int32_t y0 = std::max<int32_t>(cur.y, static_cast<int32_t>(std::floor(tr.y0 * f.scale)));
            int32_t x1 = std::min<int32_t>(cur.x + cur.w, static_cast<int32_t>(std::ceil(tr.x1 * f.scale)));
            int32_t y1 = std::min<int32_t>(cur.y + cur.h, static_cast<int32_t>(std::ceil(tr.y1 * f.scale)));
            ScissorRect next{ x0, y0, std::max<int32_t>(0, x1 - x0), std::max<int32_t>(0, y1 - y0) };
            clip_stack.push_back(next);
            emit_scissor(next);
            break;
        }
        case CmdKind::PopClip:
            if (clip_stack.size() <= 1) return AG_INVALID;
            clip_stack.pop_back();
            emit_scissor(clip_stack.back());
            break;
        case CmdKind::PushTransform:
            xform_stack.push_back(mul_affine(xf, cmd.transform));
            break;
        case CmdKind::PopTransform:
            if (xform_stack.size() <= 1) return AG_INVALID;
            xform_stack.pop_back();
            break;
        case CmdKind::PushLayer: {
            layer_opacities.push_back(cmd.opacity);
            ag_gpu_op op{};
            op.kind = AG_GPU_OP_PUSH_LAYER;
            ops.push_back(op);
            break;
        }
        case CmdKind::PopLayer: {
            if (layer_opacities.empty()) return AG_INVALID;
            ag_gpu_op op{};
            op.kind = AG_GPU_OP_POP_LAYER;
            op.opacity = layer_opacities.back();
            layer_opacities.pop_back();
            ops.push_back(op);
            break;
        }
        }
    }

    ag_gpu_frame gframe{};
    gframe.window_id = f.window_id;
    gframe.native_display = f.native_display;
    gframe.native_handle = f.native_handle;
    gframe.surface_kind = f.surface_kind;
    gframe.pixel_width = f.width;
    gframe.pixel_height = f.height;
    gframe.scale = f.scale;
    gframe.quads = quads.data();
    gframe.quad_count = quads.size();
    gframe.ops = ops.data();
    gframe.op_count = ops.size();
    gframe.uploads = uploads.data();
    gframe.upload_count = uploads.size();
    gframe.present_window = visible;

    if (f.offscreen) {
        return gpu->render_offscreen(&gframe, offscreen_rgba, offscreen_bytes);
    }
    return gpu->render_window(&gframe);
}

bool svg_data(const uint8_t *data, int64_t size)
{
    int64_t i = 0;
    while (i < size && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' || data[i] == '\n')) ++i;
    return i < size && data[i] == '<';
}

int32_t image_dimensions(int64_t source_width, int64_t source_height, int64_t requested_width,
                        int64_t requested_height, int64_t *width_out, int64_t *height_out)
{
    if (source_width <= 0 || source_height <= 0 || !width_out || !height_out) return AG_DECODE;
    if (requested_width < 0 || requested_height < 0 || requested_width > 32767 || requested_height > 32767)
        return AG_INVALID;
    int64_t width = requested_width, height = requested_height;
    if (width == 0 && height == 0) {
        width = source_width;
        height = source_height;
    } else if (width == 0) {
        width = std::max<int64_t>(1, static_cast<int64_t>(std::floor(double(height) * source_width / source_height + 0.5)));
    } else if (height == 0) {
        height = std::max<int64_t>(1, static_cast<int64_t>(std::floor(double(width) * source_height / source_width + 0.5)));
    }
    if (width <= 0 || height <= 0 || width > 32767 || height > 32767 || width * height > 67108864)
        return AG_RENDER;
    *width_out = width;
    *height_out = height;
    return 0;
}

int32_t decode_image(const uint8_t *data, int64_t byte_count, int32_t format, int64_t requested_width,
                     int64_t requested_height, int64_t *width_out, int64_t *height_out,
                     uint8_t *output, int64_t output_count)
{
    if (!data || byte_count <= 0 || format < AG_IMAGE_AUTO || format > AG_IMAGE_SVG) return AG_INVALID;
    bool svg = format == AG_IMAGE_SVG || (format == AG_IMAGE_AUTO && svg_data(data, byte_count));
    int64_t out_width = 0, out_height = 0;

    if (svg) {
        if (format != AG_IMAGE_AUTO && format != AG_IMAGE_SVG) return AG_DECODE;
        auto document = lunasvg::Document::loadFromData(reinterpret_cast<const char *>(data),
                                                         static_cast<size_t>(byte_count));
        if (!document) return AG_DECODE;
        int32_t status = image_dimensions(static_cast<int64_t>(std::floor(document->width() + 0.5f)),
                                         static_cast<int64_t>(std::floor(document->height() + 0.5f)),
                                         requested_width, requested_height, &out_width, &out_height);
        if (status < 0) return status;
        if (output) {
            if (output_count != out_width * out_height * 4) return AG_INVALID;
            lunasvg::Bitmap bitmap = document->renderToBitmap(static_cast<int>(out_width), static_cast<int>(out_height));
            if (bitmap.isNull()) return AG_RENDER;
            bitmap.convertToRGBA();
            const int stride = bitmap.stride();
            const auto *pixels = bitmap.data();
            if (!pixels || stride < out_width * 4) return AG_RENDER;
            for (int64_t row = 0; row < out_height; ++row)
                std::memcpy(output + row * out_width * 4, pixels + row * stride, static_cast<size_t>(out_width * 4));
        }
    } else {
        if (format == AG_IMAGE_SVG) return AG_DECODE;
        const bool png = byte_count >= 8 && std::memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0;
        const bool jpeg = byte_count >= 2 && data[0] == 0xFF && data[1] == 0xD8;
        if ((format == AG_IMAGE_PNG && !png) || (format == AG_IMAGE_JPEG && !jpeg) || (!png && !jpeg))
            return AG_DECODE;
        BLImage source;
        if (source.read_from_data(data, static_cast<size_t>(byte_count)) != BL_SUCCESS) return AG_DECODE;
        const int64_t source_width = source.width(), source_height = source.height();
        int32_t status = image_dimensions(source_width, source_height, requested_width, requested_height,
                                         &out_width, &out_height);
        if (status < 0) return status;
        if (output) {
            if (output_count != out_width * out_height * 4) return AG_INVALID;
            if (source.convert(BL_FORMAT_PRGB32) != BL_SUCCESS) return AG_RENDER;
            BLImage resized;
            BLImage *pixels_image = &source;
            if (out_width != source_width || out_height != source_height) {
                if (resized.create(static_cast<int>(out_width), static_cast<int>(out_height), BL_FORMAT_PRGB32) != BL_SUCCESS)
                    return AG_RENDER;
                BLContext resize_context(resized);
                if (resize_context.blit_image(BLRect(0, 0, double(out_width), double(out_height)), source,
                                              BLRectI(0, 0, static_cast<int>(source_width), static_cast<int>(source_height))) != BL_SUCCESS ||
                    resize_context.end() != BL_SUCCESS) return AG_RENDER;
                pixels_image = &resized;
            }
            BLImageData image_data;
            if (pixels_image->get_data(&image_data) != BL_SUCCESS || !image_data.pixel_data) return AG_RENDER;
            const auto *pixels = static_cast<const uint8_t *>(image_data.pixel_data);
            for (int64_t row = 0; row < out_height; ++row) {
                const uint8_t *line = pixels + row * image_data.stride;
                for (int64_t col = 0; col < out_width; ++col) {
                    const uint8_t b = line[col * 4];
                    const uint8_t g = line[col * 4 + 1];
                    const uint8_t r = line[col * 4 + 2];
                    const uint8_t a = line[col * 4 + 3];
                    const int64_t offset = (row * out_width + col) * 4;
                    output[offset] = a ? static_cast<uint8_t>(std::min(255, (int(r) * 255 + a / 2) / a)) : 0;
                    output[offset + 1] = a ? static_cast<uint8_t>(std::min(255, (int(g) * 255 + a / 2) / a)) : 0;
                    output[offset + 2] = a ? static_cast<uint8_t>(std::min(255, (int(b) * 255 + a / 2) / a)) : 0;
                    output[offset + 3] = a;
                }
            }
        }
    }
    if (width_out) *width_out = out_width;
    if (height_out) *height_out = out_height;
    return 0;
}

void reset_active_frame()
{
    frame_state = ActiveFrame{};
}

} // namespace

extern "C" const char *ag_renderer_name(void)
{
    const ag_gpu_backend *gpu = select_gpu_backend();
    return gpu ? gpu->name() : "cpu";
}

extern "C" bool ag_renderer_is_gpu(void)
{
    return select_gpu_backend() != nullptr;
}

extern "C" void ag_renderer_destroy_window(int64_t window)
{
    window_history.erase(window);
    const ag_gpu_backend *gpu = select_gpu_backend();
    if (gpu) gpu->destroy_window(window);
}

extern "C" void ag_renderer_invalidate_window(int64_t window)
{
    auto it = window_history.find(window);
    if (it != window_history.end()) {
        it->second.cmds.clear();
        it->second.cpu_pixels.clear();
    }
}

extern "C" int32_t ag_renderer_begin_window(int64_t window, void *native_display, uintptr_t native_handle,
                                            int32_t surface_kind, uint32_t *cpu_pixels,
                                            int width, int height, float scale, bool *uses_gpu_out)
{
    if (frame_state.window_id || !window || width <= 0 || height <= 0 || !std::isfinite(scale) || scale <= 0.0f)
        return AG_INVALID;
    const bool use_gpu = select_gpu_backend() != nullptr && native_handle != 0 && surface_kind != AG_SURFACE_OFFSCREEN;
    if (uses_gpu_out) *uses_gpu_out = use_gpu;
    if (!use_gpu && !cpu_pixels) return 0; // Caller allocates cpu_pixels and retries.

    frame_state = ActiveFrame{};
    frame_state.window_id = window;
    frame_state.native_display = native_display;
    frame_state.native_handle = native_handle;
    frame_state.surface_kind = surface_kind;
    frame_state.cpu_pixels = cpu_pixels;
    frame_state.width = width;
    frame_state.height = height;
    frame_state.scale = scale;
    frame_state.offscreen = false;
    frame_state.xform_stack.push_back(Affine2D{});
    return 0;
}

extern "C" int32_t ag_renderer_begin(int64_t window, uint32_t *pixels, int width, int height, float scale)
{
    if (frame_state.window_id || !window || !pixels || width <= 0 || height <= 0 || !std::isfinite(scale) || scale <= 0.0f)
        return AG_INVALID;
    frame_state = ActiveFrame{};
    frame_state.window_id = window;
    frame_state.cpu_pixels = pixels;
    frame_state.width = width;
    frame_state.height = height;
    frame_state.scale = scale;
    frame_state.offscreen = (window < 0);
    frame_state.xform_stack.push_back(Affine2D{});
    return 0;
}

extern "C" int32_t ag_renderer_fill_rect(int64_t window, float x, float y, float width, float height,
                                          float r, float g, float b, float a)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) ||
        !std::isfinite(a) || width < 0.0f || height < 0.0f) return AG_INVALID;
    if (width == 0.0f || height == 0.0f) return 0;
    RecordedCmd cmd;
    cmd.kind = CmdKind::FillRect;
    cmd.rect[0] = x; cmd.rect[1] = y; cmd.rect[2] = width; cmd.rect[3] = height;
    cmd.paint.kind = PaintKind::Solid;
    cmd.paint.color[0] = r; cmd.paint.color[1] = g; cmd.paint.color[2] = b; cmd.paint.color[3] = a;
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(), x, y, width, height);
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, cmd.rect, sizeof(cmd.rect));
    fnv_val(h, cmd.paint.hash());
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_fill_rects_batch(int64_t window, const float *rects, int64_t count)
{
    if (!active(window) || count < 0 || (count > 0 && !rects)) return AG_INVALID;
    frame_state.cmds.reserve(frame_state.cmds.size() + static_cast<size_t>(count));
    const Affine2D &xf = frame_state.xform_stack.back();
    for (int64_t i = 0; i < count; ++i) {
        const float *v = rects + i * 9;
        for (int j = 0; j < 9; ++j) if (!std::isfinite(v[j])) return AG_INVALID;
        if (v[2] < 0.0f || v[3] < 0.0f || v[4] < 0.0f) return AG_INVALID;
        if (v[2] == 0.0f || v[3] == 0.0f) continue;
        RecordedCmd cmd;
        cmd.kind = (v[4] > 0.0f) ? CmdKind::FillRoundedRect : CmdKind::FillRect;
        cmd.rect[0] = v[0]; cmd.rect[1] = v[1]; cmd.rect[2] = v[2]; cmd.rect[3] = v[3];
        cmd.radius = v[4];
        cmd.paint.kind = PaintKind::Solid;
        cmd.paint.color[0] = v[5]; cmd.paint.color[1] = v[6]; cmd.paint.color[2] = v[7]; cmd.paint.color[3] = v[8];
        cmd.world_bounds = transform_rect(xf, v[0], v[1], v[2], v[3]);
        uint64_t h = fnv_init();
        fnv_val(h, cmd.kind);
        fnv_mix(h, cmd.rect, sizeof(cmd.rect));
        fnv_val(h, cmd.radius);
        fnv_val(h, cmd.paint.hash());
        cmd.hash = h;
        frame_state.cmds.push_back(std::move(cmd));
    }
    return 0;
}

extern "C" int32_t ag_renderer_fill_rect_current(int64_t window, float x, float y, float width, float height)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || width < 0.0f || height < 0.0f) return AG_INVALID;
    if (width == 0.0f || height == 0.0f) return 0;
    RecordedCmd cmd;
    cmd.kind = CmdKind::FillRect;
    cmd.rect[0] = x; cmd.rect[1] = y; cmd.rect[2] = width; cmd.rect[3] = height;
    cmd.paint = frame_state.current_fill;
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(), x, y, width, height);
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, cmd.rect, sizeof(cmd.rect));
    fnv_val(h, cmd.paint.hash());
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_copy_fill_to_stroke(int64_t window)
{
    if (!active(window)) return AG_INVALID;
    frame_state.current_stroke = frame_state.current_fill;
    return 0;
}

extern "C" int32_t ag_renderer_set_solid_fill(int64_t window, float r, float g, float b, float a)
{
    if (!active(window) || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) || !std::isfinite(a))
        return AG_INVALID;
    frame_state.current_fill.kind = PaintKind::Solid;
    frame_state.current_fill.color[0] = r;
    frame_state.current_fill.color[1] = g;
    frame_state.current_fill.color[2] = b;
    frame_state.current_fill.color[3] = a;
    frame_state.current_fill.stops.clear();
    return 0;
}

extern "C" int32_t ag_renderer_set_linear_fill(int64_t window, float x0, float y0, float x1, float y1,
                                                 const float *stops, int64_t stop_count)
{
    if (!active(window) || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) ||
        !validate_stops(stops, stop_count)) return AG_INVALID;
    frame_state.current_fill.kind = PaintKind::Linear;
    frame_state.current_fill.grad[0] = x0; frame_state.current_fill.grad[1] = y0;
    frame_state.current_fill.grad[2] = x1; frame_state.current_fill.grad[3] = y1;
    frame_state.current_fill.stops.assign(stops, stops + stop_count * 5);
    return 0;
}

extern "C" int32_t ag_renderer_set_radial_fill(int64_t window, float cx, float cy, float radius,
                                                 const float *stops, int64_t stop_count)
{
    if (!active(window) || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(radius) || radius <= 0.0f ||
        !validate_stops(stops, stop_count)) return AG_INVALID;
    frame_state.current_fill.kind = PaintKind::Radial;
    frame_state.current_fill.grad[0] = cx; frame_state.current_fill.grad[1] = cy;
    frame_state.current_fill.grad[2] = radius; frame_state.current_fill.grad[3] = 0.0f;
    frame_state.current_fill.stops.assign(stops, stops + stop_count * 5);
    return 0;
}

extern "C" int32_t ag_renderer_fill_rounded_rect(int64_t window, float x, float y, float width,
                                                   float height, float radius)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || !std::isfinite(radius) || width < 0.0f || height < 0.0f || radius < 0.0f)
        return AG_INVALID;
    if (width == 0.0f || height == 0.0f) return 0;
    RecordedCmd cmd;
    cmd.kind = CmdKind::FillRoundedRect;
    cmd.rect[0] = x; cmd.rect[1] = y; cmd.rect[2] = width; cmd.rect[3] = height;
    cmd.radius = radius;
    cmd.paint = frame_state.current_fill;
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(), x, y, width, height);
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, cmd.rect, sizeof(cmd.rect));
    fnv_val(h, cmd.radius);
    fnv_val(h, cmd.paint.hash());
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_fill_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                                           const float *coords, int64_t coord_count, int32_t fill_rule)
{
    if (!active(window) || (fill_rule != 0 && fill_rule != 1)) return AG_INVALID;
    BLPath path;
    if (!build_path(path, verbs, verb_count, coords, coord_count)) return AG_INVALID;
    BLBox box{};
    path.get_bounding_box(&box);
    RecordedCmd cmd;
    cmd.kind = CmdKind::FillPath;
    cmd.verbs.assign(verbs, verbs + verb_count);
    cmd.coords.assign(coords, coords + coord_count);
    cmd.fill_rule = fill_rule;
    cmd.paint = frame_state.current_fill;
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(), static_cast<float>(box.x0),
                                      static_cast<float>(box.y0), static_cast<float>(box.x1 - box.x0),
                                      static_cast<float>(box.y1 - box.y0));
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_val(h, fill_rule);
    fnv_mix(h, verbs, static_cast<size_t>(verb_count) * sizeof(int32_t));
    if (coord_count > 0) fnv_mix(h, coords, static_cast<size_t>(coord_count) * sizeof(float));
    fnv_val(h, cmd.paint.hash());
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_draw_shadow(int64_t window, const int32_t *verbs, int64_t verb_count,
                                              const float *coords, int64_t coord_count,
                                              float offset_x, float offset_y, float blur, float spread,
                                              float r, float g, float b, float a)
{
    if (!active(window) || !std::isfinite(offset_x) || !std::isfinite(offset_y) || !std::isfinite(blur) ||
        !std::isfinite(spread) || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) ||
        !std::isfinite(a) || blur < 0.0f || spread < 0.0f || blur > 256.0f || spread > 256.0f)
        return AG_INVALID;
    BLPath path;
    if (!build_path(path, verbs, verb_count, coords, coord_count)) return AG_INVALID;
    BLBox box{};
    path.get_bounding_box(&box);
    const float pad = spread + blur * 3.0f + 2.0f;
    RecordedCmd cmd;
    cmd.kind = CmdKind::Shadow;
    cmd.verbs.assign(verbs, verbs + verb_count);
    cmd.coords.assign(coords, coords + coord_count);
    cmd.shadow_offset[0] = offset_x; cmd.shadow_offset[1] = offset_y;
    cmd.shadow_blur = blur; cmd.shadow_spread = spread;
    cmd.shadow_color[0] = r; cmd.shadow_color[1] = g; cmd.shadow_color[2] = b; cmd.shadow_color[3] = a;
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(),
        static_cast<float>(box.x0) + offset_x - pad, static_cast<float>(box.y0) + offset_y - pad,
        static_cast<float>(box.x1 - box.x0) + pad * 2.0f, static_cast<float>(box.y1 - box.y0) + pad * 2.0f);
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, verbs, static_cast<size_t>(verb_count) * sizeof(int32_t));
    if (coord_count > 0) fnv_mix(h, coords, static_cast<size_t>(coord_count) * sizeof(float));
    fnv_mix(h, cmd.shadow_offset, sizeof(cmd.shadow_offset));
    fnv_val(h, blur); fnv_val(h, spread);
    fnv_mix(h, cmd.shadow_color, sizeof(cmd.shadow_color));
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_stroke_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                                             const float *coords, int64_t coord_count, float width, int32_t cap,
                                             int32_t join, float miter_limit, const float *dashes,
                                             int64_t dash_count, float dash_offset)
{
    if (!active(window) || !std::isfinite(width) || width <= 0.0f || cap < 0 || cap > 2 || join < 0 || join > 2 ||
        !std::isfinite(miter_limit) || miter_limit <= 0.0f || dash_count < 0 ||
        (dash_count && (!dashes || (dash_count % 2) != 0)) || !std::isfinite(dash_offset)) return AG_INVALID;
    BLPath path;
    if (!build_path(path, verbs, verb_count, coords, coord_count)) return AG_INVALID;
    for (int64_t i = 0; i < dash_count; ++i)
        if (!std::isfinite(dashes[i]) || dashes[i] <= 0.0f) return AG_INVALID;
    BLBox box{};
    path.get_bounding_box(&box);
    const float pad = width * std::max(1.0f, miter_limit) + 2.0f;
    RecordedCmd cmd;
    cmd.kind = CmdKind::StrokePath;
    cmd.verbs.assign(verbs, verbs + verb_count);
    cmd.coords.assign(coords, coords + coord_count);
    cmd.paint = frame_state.current_stroke;
    cmd.stroke_width = width; cmd.cap = cap; cmd.join = join;
    cmd.miter_limit = miter_limit; cmd.dash_offset = dash_offset;
    if (dash_count > 0) cmd.dashes.assign(dashes, dashes + dash_count);
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(),
        static_cast<float>(box.x0) - pad, static_cast<float>(box.y0) - pad,
        static_cast<float>(box.x1 - box.x0) + pad * 2.0f, static_cast<float>(box.y1 - box.y0) + pad * 2.0f);
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, verbs, static_cast<size_t>(verb_count) * sizeof(int32_t));
    if (coord_count > 0) fnv_mix(h, coords, static_cast<size_t>(coord_count) * sizeof(float));
    fnv_val(h, width); fnv_val(h, cap); fnv_val(h, join); fnv_val(h, miter_limit); fnv_val(h, dash_offset);
    if (dash_count > 0) fnv_mix(h, dashes, static_cast<size_t>(dash_count) * sizeof(float));
    fnv_val(h, cmd.paint.hash());
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_push_clip(int64_t window, float x, float y, float width, float height)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || width < 0.0f || height < 0.0f) return AG_INVALID;
    frame_state.state_stack.push_back(SavedState::Clip);
    RecordedCmd cmd;
    cmd.kind = CmdKind::PushClip;
    cmd.rect[0] = x; cmd.rect[1] = y; cmd.rect[2] = width; cmd.rect[3] = height;
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, cmd.rect, sizeof(cmd.rect));
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_pop_clip(int64_t window)
{
    if (!active(window) || frame_state.state_stack.empty() || frame_state.state_stack.back() != SavedState::Clip)
        return AG_INVALID;
    frame_state.state_stack.pop_back();
    RecordedCmd cmd;
    cmd.kind = CmdKind::PopClip;
    cmd.hash = UINT64_C(0x504F50434C4950);
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_push_transform(int64_t window, float xx, float xy, float yx, float yy,
                                                 float dx, float dy)
{
    if (!active(window) || !std::isfinite(xx) || !std::isfinite(xy) || !std::isfinite(yx) ||
        !std::isfinite(yy) || !std::isfinite(dx) || !std::isfinite(dy)) return AG_INVALID;
    Affine2D next{ xx, xy, dx, yx, yy, dy };
    frame_state.state_stack.push_back(SavedState::Transform);
    frame_state.xform_stack.push_back(mul_affine(frame_state.xform_stack.back(), next));
    RecordedCmd cmd;
    cmd.kind = CmdKind::PushTransform;
    cmd.transform = next;
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_val(h, next);
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_pop_transform(int64_t window)
{
    if (!active(window) || frame_state.state_stack.empty() || frame_state.state_stack.back() != SavedState::Transform ||
        frame_state.xform_stack.size() <= 1) return AG_INVALID;
    frame_state.state_stack.pop_back();
    frame_state.xform_stack.pop_back();
    RecordedCmd cmd;
    cmd.kind = CmdKind::PopTransform;
    cmd.hash = UINT64_C(0x504F5058464F524D);
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_push_layer(int64_t window, float opacity)
{
    if (!active(window) || !std::isfinite(opacity) || opacity < 0.0f || opacity > 1.0f) return AG_INVALID;
    frame_state.state_stack.push_back(SavedState::Layer);
    RecordedCmd cmd;
    cmd.kind = CmdKind::PushLayer;
    cmd.opacity = opacity;
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_val(h, opacity);
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_pop_layer(int64_t window)
{
    if (!active(window) || frame_state.state_stack.empty() || frame_state.state_stack.back() != SavedState::Layer)
        return AG_INVALID;
    frame_state.state_stack.pop_back();
    RecordedCmd cmd;
    cmd.kind = CmdKind::PopLayer;
    cmd.hash = UINT64_C(0x504F504C41594552);
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_draw_image(int64_t window, int64_t image_width, int64_t image_height,
                                            const uint8_t *rgba, int64_t byte_count,
                                            float x, float y, float width, float height)
{
    if (!active(window) || !rgba || image_width <= 0 || image_height <= 0 || image_width > 32767 ||
        image_height > 32767 || image_width * image_height > 67108864 ||
        byte_count != image_width * image_height * 4 || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(width) || !std::isfinite(height) || width < 0.0f || height < 0.0f) return AG_INVALID;
    if (width == 0.0f || height == 0.0f) return 0;
    RecordedCmd cmd;
    cmd.kind = CmdKind::Image;
    cmd.rect[0] = x; cmd.rect[1] = y; cmd.rect[2] = width; cmd.rect[3] = height;
    cmd.img_w = image_width; cmd.img_h = image_height;
    cmd.img_rgba.assign(rgba, rgba + byte_count);
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(), x, y, width, height);
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, cmd.rect, sizeof(cmd.rect));
    fnv_val(h, image_width); fnv_val(h, image_height);
    fnv_mix(h, rgba, static_cast<size_t>(byte_count));
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_draw_text(int64_t window, float x, float y, float width, float height,
                                            const char *content, int64_t content_bytes,
                                            const int64_t *span_lengths, const char *families,
                                            int64_t family_bytes, const int64_t *family_lengths,
                                            const int64_t *font_ids, const int32_t *attributes,
                                            const float *values, int64_t span_count)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || width < 0.0f || height < 0.0f || content_bytes < 0 || family_bytes < 0 ||
        span_count < 0 || span_count > 65536 || !content || !families || !span_lengths ||
        !family_lengths || !font_ids || !attributes || !values) return AG_INVALID;
    if (span_count == 0 || width == 0.0f || height == 0.0f) return 0;
    RecordedCmd cmd;
    cmd.kind = CmdKind::Text;
    cmd.rect[0] = x; cmd.rect[1] = y; cmd.rect[2] = width; cmd.rect[3] = height;
    cmd.text_content.assign(content, static_cast<size_t>(content_bytes));
    cmd.text_families.assign(families, static_cast<size_t>(family_bytes));
    cmd.span_lengths.assign(span_lengths, span_lengths + span_count);
    cmd.family_lengths.assign(family_lengths, family_lengths + span_count);
    cmd.font_ids.assign(font_ids, font_ids + span_count);
    cmd.text_attributes.assign(attributes, attributes + span_count * 5);
    cmd.text_values.assign(values, values + span_count * 6);
    cmd.span_count = span_count;
    cmd.world_bounds = transform_rect(frame_state.xform_stack.back(), x, y, width, height);
    uint64_t h = fnv_init();
    fnv_val(h, cmd.kind);
    fnv_mix(h, cmd.rect, sizeof(cmd.rect));
    if (content_bytes > 0) fnv_mix(h, content, static_cast<size_t>(content_bytes));
    if (family_bytes > 0) fnv_mix(h, families, static_cast<size_t>(family_bytes));
    fnv_mix(h, span_lengths, static_cast<size_t>(span_count) * sizeof(int64_t));
    fnv_mix(h, family_lengths, static_cast<size_t>(span_count) * sizeof(int64_t));
    fnv_mix(h, font_ids, static_cast<size_t>(span_count) * sizeof(int64_t));
    fnv_mix(h, attributes, static_cast<size_t>(span_count) * 5 * sizeof(int32_t));
    fnv_mix(h, values, static_cast<size_t>(span_count) * 6 * sizeof(float));
    cmd.hash = h;
    frame_state.cmds.push_back(std::move(cmd));
    return 0;
}

extern "C" int32_t ag_renderer_end_window(int64_t window, bool visible,
                                          bool has_damage, int32_t damage_x, int32_t damage_y,
                                          int32_t damage_w, int32_t damage_h,
                                          bool *gpu_presented_out)
{
    if (!active(window) || frame_state.offscreen) return AG_INVALID;
    if (gpu_presented_out) *gpu_presented_out = false;
    if (!frame_state.state_stack.empty()) {
        reset_active_frame();
        return AG_INVALID;
    }

    const ag_gpu_backend *gpu = select_gpu_backend();
    const bool can_gpu = gpu && frame_state.native_handle != 0 && frame_state.surface_kind != AG_SURFACE_OFFSCREEN;
    WindowHistory &hist = window_history[window];
    const bool same_geom = hist.width == frame_state.width && hist.height == frame_state.height &&
                           hist.scale == frame_state.scale;

    const BLRectI os_damage = has_damage
        ? clamp_rect_i(damage_x, damage_y, damage_w, damage_h, frame_state.width, frame_state.height)
        : BLRectI{ 0, 0, 0, 0 };
    const bool has_os_damage = os_damage.w > 0 && os_damage.h > 0;

    RectF dirty{};
    bool changed = true;
    if (same_geom && hist.was_gpu == can_gpu && !hist.cmds.empty()) {
        changed = compute_dirty_region(hist.cmds, frame_state.cmds,
                                       static_cast<float>(frame_state.width) / frame_state.scale,
                                       static_cast<float>(frame_state.height) / frame_state.scale,
                                       dirty);
    }

    int32_t rc = 0;
    bool gpu_used = false;
    if (can_gpu) {
        if (!changed && !has_os_damage && visible) {
            gpu_used = true;
            rc = 0;
        } else {
            rc = compile_and_submit_gpu(frame_state, gpu, visible, nullptr, 0);
            if (rc == 0) {
                gpu_used = true;
            } else if (rc == AG_UNAVAILABLE && frame_state.cpu_pixels) {
                // Automatic CPU fallback when a GPU surface cannot be created.
                rc = execute_cpu(frame_state, frame_state.cpu_pixels, false, BLRectI{ 0, 0, 0, 0 });
                gpu_used = false;
            }
        }
    } else {
        const size_t pixel_count = static_cast<size_t>(frame_state.width) * static_cast<size_t>(frame_state.height);
        if (!changed && !has_os_damage && hist.cpu_pixels.size() == pixel_count && frame_state.cpu_pixels) {
            std::memcpy(frame_state.cpu_pixels, hist.cpu_pixels.data(), pixel_count * sizeof(uint32_t));
            rc = 0;
        } else {
            BLRectI dirty_px = changed
                ? rectf_to_physical_px(dirty, frame_state.scale, frame_state.width, frame_state.height)
                : BLRectI{ 0, 0, 0, 0 };
            if (has_os_damage) dirty_px = union_rect_i(dirty_px, os_damage);
            const bool covers_all = dirty_px.x == 0 && dirty_px.y == 0 &&
                                    dirty_px.w == frame_state.width && dirty_px.h == frame_state.height;
            const bool partial = same_geom && !hist.was_gpu && hist.cpu_pixels.size() == pixel_count &&
                                 dirty_px.w > 0 && dirty_px.h > 0 && !covers_all && frame_state.cpu_pixels;
            if (partial) {
                std::memcpy(frame_state.cpu_pixels, hist.cpu_pixels.data(), pixel_count * sizeof(uint32_t));
            }
            rc = execute_cpu(frame_state, frame_state.cpu_pixels, partial, dirty_px);
        }
    }

    if (rc == 0) {
        hist.width = frame_state.width;
        hist.height = frame_state.height;
        hist.scale = frame_state.scale;
        hist.was_gpu = gpu_used;
        hist.cmds = std::move(frame_state.cmds);
        if (!gpu_used && frame_state.cpu_pixels) {
            const size_t pixel_count = static_cast<size_t>(hist.width) * static_cast<size_t>(hist.height);
            hist.cpu_pixels.assign(frame_state.cpu_pixels, frame_state.cpu_pixels + pixel_count);
        } else {
            hist.cpu_pixels.clear();
        }
        if (gpu_presented_out) *gpu_presented_out = gpu_used;
    }
    reset_active_frame();
    return rc;
}

extern "C" int32_t ag_renderer_end_offscreen(uint8_t *rgba_out, int64_t byte_count)
{
    if (!active(-1) || !frame_state.offscreen || !rgba_out) {
        reset_active_frame();
        return AG_INVALID;
    }
    if (!frame_state.state_stack.empty()) {
        reset_active_frame();
        return AG_INVALID;
    }
    const ag_gpu_backend *gpu = select_gpu_backend();
    int32_t rc = AG_UNAVAILABLE;
    if (gpu) {
        rc = compile_and_submit_gpu(frame_state, gpu, false, rgba_out, byte_count);
    }
    if (!gpu || rc == AG_UNAVAILABLE) {
        rc = execute_cpu(frame_state, frame_state.cpu_pixels, false, BLRectI{ 0, 0, 0, 0 });
        if (rc == 0) {
            const size_t count = static_cast<size_t>(frame_state.width) * static_cast<size_t>(frame_state.height);
            for (size_t i = 0; i < count; ++i) {
                const uint32_t pixel = frame_state.cpu_pixels[i];
                rgba_out[i * 4 + 0] = static_cast<uint8_t>(pixel >> 16);
                rgba_out[i * 4 + 1] = static_cast<uint8_t>(pixel >> 8);
                rgba_out[i * 4 + 2] = static_cast<uint8_t>(pixel);
                rgba_out[i * 4 + 3] = 255;
            }
        }
    }
    reset_active_frame();
    return rc;
}

extern "C" int32_t ag_renderer_end(int64_t window)
{
    if (!active(window)) return AG_INVALID;
    if (!frame_state.state_stack.empty()) {
        reset_active_frame();
        return AG_INVALID;
    }
    int32_t rc = execute_cpu(frame_state, frame_state.cpu_pixels, false, BLRectI{ 0, 0, 0, 0 });
    reset_active_frame();
    return rc;
}

extern "C" int32_t ag_renderer_cancel(int64_t window)
{
    if (!active(window)) return AG_INVALID;
    reset_active_frame();
    return 0;
}

extern "C" int32_t ag_image_dimensions(const uint8_t *data, int64_t byte_count, int32_t format,
                                         int64_t requested_width, int64_t requested_height,
                                         int64_t *width_out, int64_t *height_out)
{
    if (!width_out || !height_out) return AG_INVALID;
    return decode_image(data, byte_count, format, requested_width, requested_height,
                        width_out, height_out, nullptr, 0);
}

extern "C" int32_t ag_image_decode_rgba(const uint8_t *data, int64_t byte_count, int32_t format,
                                          int64_t width, int64_t height, uint8_t *pixels, int64_t pixel_count)
{
    if (!pixels || width <= 0 || height <= 0 || width > 32767 || height > 32767 || width * height > 67108864 ||
        pixel_count != width * height * 4) return AG_INVALID;
    int64_t decoded_width = 0, decoded_height = 0;
    return decode_image(data, byte_count, format, width, height, &decoded_width, &decoded_height,
                        pixels, pixel_count);
}

extern "C" int32_t ag_image_encode_png(int64_t width, int64_t height, const uint8_t *rgba,
                                         int64_t byte_count, uint8_t **png_out, size_t *png_size_out)
{
    if (!rgba || !png_out || !png_size_out || width <= 0 || height <= 0 || width > 32767 || height > 32767 ||
        width * height > 67108864 || byte_count != width * height * 4) return AG_INVALID;
    *png_out = nullptr;
    *png_size_out = 0;
    BLImage image;
    if (image.create(static_cast<int>(width), static_cast<int>(height), BL_FORMAT_PRGB32) != BL_SUCCESS)
        return AG_RENDER;
    BLImageData image_data;
    if (image.get_data(&image_data) != BL_SUCCESS || !image_data.pixel_data) return AG_RENDER;
    auto *destination = static_cast<uint8_t *>(image_data.pixel_data);
    for (int64_t row = 0; row < height; ++row) {
        uint8_t *line = destination + row * image_data.stride;
        for (int64_t col = 0; col < width; ++col) {
            const int64_t offset = (row * width + col) * 4;
            const unsigned alpha = rgba[offset + 3];
            line[col * 4] = static_cast<uint8_t>((unsigned(rgba[offset + 2]) * alpha + 127) / 255);
            line[col * 4 + 1] = static_cast<uint8_t>((unsigned(rgba[offset + 1]) * alpha + 127) / 255);
            line[col * 4 + 2] = static_cast<uint8_t>((unsigned(rgba[offset]) * alpha + 127) / 255);
            line[col * 4 + 3] = static_cast<uint8_t>(alpha);
        }
    }
    BLImageCodec codec;
    if (codec.find_by_name("PNG") != BL_SUCCESS) return AG_UNSUPPORTED;
    BLArray<uint8_t> encoded;
    if (image.write_to_data(encoded, codec) != BL_SUCCESS || encoded.size() == 0) return AG_RENDER;
    auto *copy = static_cast<uint8_t *>(std::malloc(encoded.size()));
    if (!copy) return AG_IO;
    std::memcpy(copy, encoded.data(), encoded.size());
    *png_out = copy;
    *png_size_out = encoded.size();
    return 0;
}
