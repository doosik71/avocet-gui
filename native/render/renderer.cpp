#include "renderer.h"
#include "text_backend.h"
#include "avogui.h"

#include <blend2d/blend2d.h>
#include <lunasvg.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

// Initialize the static Blend2D runtime before constructing its global objects.
BLRuntimeInitializer blend2d_runtime;
BLImage target;
BLContext root_context;
BLContext *context = &root_context;
int64_t active_window;
enum class SavedState { Clip, Transform, Layer };
struct SavedContextState {
    SavedState kind;
    BLContextCookie cookie;
    BLContext *owner;
};
struct LayerFrame {
    BLImage image;
    BLContext *parent;
    std::unique_ptr<BLContext> child;
    double opacity;
};
std::vector<SavedContextState> saved_states;
std::vector<LayerFrame> layers;

uint8_t channel(float value)
{
    if (!std::isfinite(value) || value <= 0.0f) return 0;
    if (value >= 1.0f) return 255;
    return static_cast<uint8_t>(value * 255.0f + 0.5f);
}

bool active(int64_t window)
{
    return window != 0 && window == active_window;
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

bool build_stops(std::vector<BLGradientStop> &result, const float *stops, int64_t count)
{
    if (!stops || count < 2 || count > INT64_MAX / 5) return false;
    result.reserve(static_cast<size_t>(count));
    float previous = -1.0f;
    for (int64_t i = 0; i < count; ++i) {
        const float *stop = stops + i * 5;
        if (!std::isfinite(stop[0]) || stop[0] < 0.0f || stop[0] > 1.0f || stop[0] < previous ||
            !std::isfinite(stop[1]) || !std::isfinite(stop[2]) || !std::isfinite(stop[3]) ||
            !std::isfinite(stop[4])) return false;
        previous = stop[0];
        BLRgba32 color((uint32_t(channel(stop[4])) << 24) | (uint32_t(channel(stop[1])) << 16) |
                       (uint32_t(channel(stop[2])) << 8) | uint32_t(channel(stop[3])));
        result.emplace_back(stop[0], color);
    }
    return true;
}

int32_t push_state(SavedState kind)
{
    BLContextCookie cookie;
    if (context->save(cookie) != BL_SUCCESS) return -6;
    saved_states.push_back(SavedContextState{kind, cookie, context});
    return 0;
}

int32_t pop_state(SavedState kind)
{
    if (saved_states.empty() || saved_states.back().kind != kind || saved_states.back().owner != context)
        return -2;
    BLContextCookie cookie = saved_states.back().cookie;
    saved_states.pop_back();
    return context->restore(cookie) == BL_SUCCESS ? 0 : -6;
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

} // namespace

extern "C" int32_t ag_renderer_begin(int64_t window, uint32_t *pixels, int width, int height, float scale)
{
    if (active_window || !pixels || width <= 0 || height <= 0 || !std::isfinite(scale) || scale <= 0.0f)
        return -2;

    if (target.create_from_data(width, height, BL_FORMAT_XRGB32, pixels,
                                static_cast<intptr_t>(width) * 4) != BL_SUCCESS)
        return -6;
    if (root_context.begin(target) != BL_SUCCESS) {
        target.reset();
        return -6;
    }

    context = &root_context;
    context->clear_all();
    context->scale(scale, scale);
    saved_states.clear();
    layers.clear();
    active_window = window;
    return 0;
}

extern "C" int32_t ag_renderer_fill_rect(int64_t window, float x, float y, float width, float height,
                                          float r, float g, float b, float a)
{
    if (window != active_window || !active_window) return -2;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) ||
        !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) || !std::isfinite(a))
        return -2;
    if (width <= 0.0f || height <= 0.0f) return 0;

    BLRgba32 color((uint32_t(channel(a)) << 24) | (uint32_t(channel(r)) << 16) |
                   (uint32_t(channel(g)) << 8) | uint32_t(channel(b)));
    return context->fill_rect(double(x), double(y), double(width), double(height), color) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_fill_rect_current(int64_t window, float x, float y, float width, float height)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || width < 0.0f || height < 0.0f) return -2;
    return context->fill_rect(x, y, width, height) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_copy_fill_to_stroke(int64_t window)
{
    if (!active(window)) return -2;
    BLVar style;
    if (context->get_fill_style(style) != BL_SUCCESS) return -6;
    return context->set_stroke_style(style) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_set_solid_fill(int64_t window, float r, float g, float b, float a)
{
    if (!active(window) || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) || !std::isfinite(a))
        return -2;
    BLRgba32 color((uint32_t(channel(a)) << 24) | (uint32_t(channel(r)) << 16) |
                   (uint32_t(channel(g)) << 8) | uint32_t(channel(b)));
    return context->set_fill_style(color) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_set_linear_fill(int64_t window, float x0, float y0, float x1, float y1,
                                                 const float *stops, int64_t stop_count)
{
    if (!active(window) || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1))
        return -2;
    std::vector<BLGradientStop> values;
    if (!build_stops(values, stops, stop_count)) return -2;
    BLGradient gradient;
    if (gradient.create(BLLinearGradientValues(x0, y0, x1, y1), BL_EXTEND_MODE_PAD,
                        values.data(), values.size()) != BL_SUCCESS) return -6;
    return context->set_fill_style(gradient) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_set_radial_fill(int64_t window, float cx, float cy, float radius,
                                                 const float *stops, int64_t stop_count)
{
    if (!active(window) || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(radius) || radius <= 0.0f)
        return -2;
    std::vector<BLGradientStop> values;
    if (!build_stops(values, stops, stop_count)) return -2;
    BLGradient gradient;
    if (gradient.create(BLRadialGradientValues(cx, cy, cx, cy, 0.0, radius), BL_EXTEND_MODE_PAD,
                        values.data(), values.size()) != BL_SUCCESS) return -6;
    return context->set_fill_style(gradient) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_fill_rounded_rect(int64_t window, float x, float y, float width,
                                                   float height, float radius)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || !std::isfinite(radius) || width < 0.0f || height < 0.0f || radius < 0.0f)
        return -2;
    return context->fill_round_rect(x, y, width, height, radius) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_fill_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                                           const float *coords, int64_t coord_count, int32_t fill_rule)
{
    if (!active(window) || (fill_rule != 0 && fill_rule != 1)) return -2;
    BLPath path;
    if (!build_path(path, verbs, verb_count, coords, coord_count)) return -2;
    if (context->set_fill_rule(fill_rule == 0 ? BL_FILL_RULE_NON_ZERO : BL_FILL_RULE_EVEN_ODD) != BL_SUCCESS)
        return -6;
    return context->fill_path(path) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_draw_shadow(int64_t window, const int32_t *verbs, int64_t verb_count,
                                              const float *coords, int64_t coord_count,
                                              float offset_x, float offset_y, float blur, float spread,
                                              float r, float g, float b, float a)
{
    if (!active(window) || !std::isfinite(offset_x) || !std::isfinite(offset_y) || !std::isfinite(blur) ||
        !std::isfinite(spread) || !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b) ||
        !std::isfinite(a) || blur < 0.0f || spread < 0.0f || blur > 256.0f || spread > 256.0f)
        return -2;
    BLPath path;
    if (!build_path(path, verbs, verb_count, coords, coord_count)) return -2;
    BLImage shadow;
    if (shadow.create(target.width(), target.height(), BL_FORMAT_PRGB32) != BL_SUCCESS) return -6;
    BLContext shadow_context(shadow);
    if (shadow_context.clear_all() != BL_SUCCESS ||
        shadow_context.set_transform(context->final_transform()) != BL_SUCCESS ||
        shadow_context.translate(offset_x, offset_y) != BL_SUCCESS) return -6;
    BLRgba32 color((uint32_t(channel(a)) << 24) | (uint32_t(channel(r)) << 16) |
                   (uint32_t(channel(g)) << 8) | uint32_t(channel(b)));
    if (shadow_context.set_fill_style(color) != BL_SUCCESS || shadow_context.fill_path(path) != BL_SUCCESS)
        return -6;
    if (spread > 0.0f &&
        (shadow_context.set_stroke_style(color) != BL_SUCCESS ||
         shadow_context.set_stroke_width(double(spread) * 2.0) != BL_SUCCESS ||
         shadow_context.stroke_path(path) != BL_SUCCESS)) return -6;
    if (shadow_context.end() != BL_SUCCESS) return -6;
    const BLMatrix2D &transform = context->final_transform();
    const double scale_x = std::hypot(transform.m00, transform.m10);
    const double scale_y = std::hypot(transform.m01, transform.m11);
    if (!gaussian_blur(shadow, double(blur) * std::max(scale_x, scale_y))) return -6;

    BLContextCookie cookie;
    if (context->save(cookie) != BL_SUCCESS) return -6;
    const double old_alpha = context->global_alpha();
    BLResult result = context->reset_transform();
    if (result == BL_SUCCESS) result = context->set_global_alpha(old_alpha);
    if (result == BL_SUCCESS) result = context->blit_image(BLPointI(0, 0), shadow);
    BLResult restore_result = context->restore(cookie);
    return result == BL_SUCCESS && restore_result == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_stroke_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                                             const float *coords, int64_t coord_count, float width, int32_t cap,
                                             int32_t join, float miter_limit, const float *dashes,
                                             int64_t dash_count, float dash_offset)
{
    if (!active(window) || !std::isfinite(width) || width <= 0.0f || cap < 0 || cap > 2 || join < 0 || join > 2 ||
        !std::isfinite(miter_limit) || miter_limit <= 0.0f || dash_count < 0 ||
        (dash_count && (!dashes || (dash_count % 2) != 0)) || !std::isfinite(dash_offset)) return -2;
    BLPath path;
    if (!build_path(path, verbs, verb_count, coords, coord_count)) return -2;
    const BLStrokeCap caps[] = { BL_STROKE_CAP_BUTT, BL_STROKE_CAP_ROUND, BL_STROKE_CAP_SQUARE };
    const BLStrokeJoin joins[] = { BL_STROKE_JOIN_MITER_CLIP, BL_STROKE_JOIN_ROUND, BL_STROKE_JOIN_BEVEL };
    for (int64_t i = 0; i < dash_count; ++i)
        if (!std::isfinite(dashes[i]) || dashes[i] <= 0.0f) return -2;
    if (context->set_stroke_width(width) != BL_SUCCESS || context->set_stroke_caps(caps[cap]) != BL_SUCCESS ||
        context->set_stroke_join(joins[join]) != BL_SUCCESS || context->set_stroke_miter_limit(miter_limit) != BL_SUCCESS ||
        context->set_stroke_dash_offset(dash_offset) != BL_SUCCESS) return -6;
    BLArray<double> dash_array;
    std::vector<double> dash_values;
    dash_values.reserve(static_cast<size_t>(dash_count));
    for (int64_t i = 0; i < dash_count; ++i) dash_values.push_back(dashes[i]);
    if (dash_count && dash_array.assign_data(BLArrayView<double>{dash_values.data(), dash_values.size()}) != BL_SUCCESS)
        return -6;
    if (context->set_stroke_dash_array(dash_array) != BL_SUCCESS) return -6;
    return context->stroke_path(path) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_push_clip(int64_t window, float x, float y, float width, float height)
{
    if (!active(window) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) ||
        !std::isfinite(height) || width < 0.0f || height < 0.0f) return -2;
    int32_t rc = push_state(SavedState::Clip);
    if (rc < 0) return rc;
    if (context->clip_to_rect(x, y, width, height) != BL_SUCCESS) {
        pop_state(SavedState::Clip);
        return -6;
    }
    return 0;
}

extern "C" int32_t ag_renderer_pop_clip(int64_t window)
{
    return active(window) ? pop_state(SavedState::Clip) : -2;
}

extern "C" int32_t ag_renderer_push_transform(int64_t window, float xx, float xy, float yx, float yy,
                                                 float dx, float dy)
{
    if (!active(window) || !std::isfinite(xx) || !std::isfinite(xy) || !std::isfinite(yx) ||
        !std::isfinite(yy) || !std::isfinite(dx) || !std::isfinite(dy)) return -2;
    int32_t rc = push_state(SavedState::Transform);
    if (rc < 0) return rc;
    if (context->apply_transform(BLMatrix2D(xx, yx, xy, yy, dx, dy)) != BL_SUCCESS) {
        pop_state(SavedState::Transform);
        return -6;
    }
    return 0;
}

extern "C" int32_t ag_renderer_pop_transform(int64_t window)
{
    return active(window) ? pop_state(SavedState::Transform) : -2;
}

extern "C" int32_t ag_renderer_push_layer(int64_t window, float opacity)
{
    if (!active(window) || !std::isfinite(opacity) || opacity < 0.0f || opacity > 1.0f) return -2;
    BLImage layer_image;
    if (layer_image.create(target.width(), target.height(), BL_FORMAT_PRGB32) != BL_SUCCESS) return -6;
    auto child = std::make_unique<BLContext>();
    if (child->begin(layer_image) != BL_SUCCESS) return -6;
    child->clear_all();
    if (child->set_transform(context->final_transform()) != BL_SUCCESS || child->set_global_alpha(1.0) != BL_SUCCESS) {
        child->end();
        return -6;
    }
    BLContext *parent = context;
    layers.push_back(LayerFrame{std::move(layer_image), parent, std::move(child), opacity});
    context = layers.back().child.get();
    saved_states.push_back(SavedContextState{SavedState::Layer, BLContextCookie{}, parent});
    return 0;
}

extern "C" int32_t ag_renderer_pop_layer(int64_t window)
{
    if (!active(window) || layers.empty() || saved_states.empty()) return -2;
    LayerFrame &layer = layers.back();
    if (saved_states.back().kind != SavedState::Layer || saved_states.back().owner != layer.parent ||
        context != layer.child.get()) return -2;

    if (layer.child->end() != BL_SUCCESS) return -6;
    context = layer.parent;
    BLContextCookie cookie;
    if (context->save(cookie) != BL_SUCCESS) return -6;
    const double previous_alpha = context->global_alpha();
    BLResult result = context->set_global_alpha(previous_alpha * layer.opacity);
    if (result == BL_SUCCESS) result = context->reset_transform();
    if (result == BL_SUCCESS) result = context->blit_image(BLPointI(0, 0), layer.image);
    BLResult restore_result = context->restore(cookie);
    saved_states.pop_back();
    layers.pop_back();
    return result == BL_SUCCESS && restore_result == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_draw_image(int64_t window, int64_t image_width, int64_t image_height,
                                            const uint8_t *rgba, int64_t byte_count,
                                            float x, float y, float width, float height)
{
    if (!active(window) || !rgba || image_width <= 0 || image_height <= 0 || image_width > 32767 ||
        image_height > 32767 || image_width * image_height > 67108864 ||
        byte_count != image_width * image_height * 4 || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(width) || !std::isfinite(height) || width < 0.0f || height < 0.0f) return -2;
    BLImage image;
    if (image.create(static_cast<int>(image_width), static_cast<int>(image_height), BL_FORMAT_PRGB32) != BL_SUCCESS)
        return -6;
    BLImageData image_data;
    if (image.get_data(&image_data) != BL_SUCCESS || !image_data.pixel_data) return -6;
    auto *destination = static_cast<uint8_t *>(image_data.pixel_data);
    for (int64_t row = 0; row < image_height; ++row) {
        uint8_t *line = destination + row * image_data.stride;
        for (int64_t col = 0; col < image_width; ++col) {
            const int64_t offset = (row * image_width + col) * 4;
            const unsigned alpha = rgba[offset + 3];
            line[col * 4] = static_cast<uint8_t>((unsigned(rgba[offset + 2]) * alpha + 127) / 255);
            line[col * 4 + 1] = static_cast<uint8_t>((unsigned(rgba[offset + 1]) * alpha + 127) / 255);
            line[col * 4 + 2] = static_cast<uint8_t>((unsigned(rgba[offset]) * alpha + 127) / 255);
            line[col * 4 + 3] = static_cast<uint8_t>(alpha);
        }
    }
    return context->blit_image(BLRect(x, y, width, height), image) == BL_SUCCESS ? 0 : -6;
}

extern "C" int32_t ag_renderer_draw_text(int64_t window, float x, float y, float width, float height,
                                            const char *content, int64_t content_bytes,
                                            const int64_t *span_lengths, const char *families,
                                            int64_t family_bytes, const int64_t *family_lengths,
                                            const int64_t *font_ids, const int32_t *attributes,
                                            const float *values, int64_t span_count)
{
    if (!active(window)) return -2;
    return ag_text_render(context, x, y, width, height, content, content_bytes, span_lengths,
                          families, family_bytes, family_lengths, font_ids, attributes, values, span_count);
}

extern "C" int32_t ag_renderer_end(int64_t window)
{
    if (window != active_window || !active_window) return -2;
    bool root_ended = context == &root_context;
    BLResult result = context->end();
    bool balanced = saved_states.empty() && layers.empty();
    while (!layers.empty()) {
        LayerFrame &layer = layers.back();
        if (layer.child.get() != context) layer.child->end();
        context = layer.parent;
        layers.pop_back();
        if (context != &root_context) context->end();
    }
    if (!root_ended) root_context.end();
    saved_states.clear();
    target.reset();
    context = &root_context;
    active_window = 0;
    return result == BL_SUCCESS ? (balanced ? 0 : -2) : -6;
}

extern "C" int32_t ag_renderer_cancel(int64_t window)
{
    if (!active(window)) return -2;
    bool root_ended = context == &root_context;
    context->end();
    while (!layers.empty()) {
        BLContext *parent = layers.back().parent;
        layers.pop_back();
        context = parent;
        if (context != &root_context) context->end();
    }
    if (!root_ended) root_context.end();
    target.reset();
    saved_states.clear();
    context = &root_context;
    active_window = 0;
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
