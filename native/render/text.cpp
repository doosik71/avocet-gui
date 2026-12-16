#include "text_backend.h"
#include "avogui.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <hb-ft.h>
#include <hb.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#else
#include <fontconfig/fontconfig.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

struct Face {
    FT_Face face = nullptr;
    std::string path;
    ~Face() { if (face) FT_Done_Face(face); }
};

struct Span {
    std::string text;
    std::string family;
    int64_t font_id;
    int weight;
    bool italic;
    int direction;
    bool has_line_height;
    bool has_color;
    float size;
    float line_height;
    float r, g, b, a;
};

struct LayoutState {
    double x = 0.0;
    double y = 0.0;
    double origin_x = 0.0;
    double origin_y = 0.0;
    double max_width = 0.0;
    double baseline = 0.0;
    double line_step = 0.0;
    int64_t lines = 0;
    bool has_text = false;
};

std::mutex text_mutex;
FT_Library ft_library;
bool ft_ready;
int64_t next_font_id = 1;
std::unordered_map<int64_t, std::shared_ptr<Face>> loaded_faces;
std::unordered_map<std::string, std::weak_ptr<Face>> face_cache;

bool initialize_freetype()
{
    if (ft_ready) return true;
    ft_ready = FT_Init_FreeType(&ft_library) == 0;
#if !defined(_WIN32)
    if (ft_ready) FcInit();
#endif
    return ft_ready;
}

std::shared_ptr<Face> load_face(const std::string &path)
{
    auto cached = face_cache.find(path);
    if (cached != face_cache.end()) {
        if (auto face = cached->second.lock()) return face;
    }
    auto result = std::make_shared<Face>();
    if (FT_New_Face(ft_library, path.c_str(), 0, &result->face) != 0) return {};
    result->path = path;
    face_cache[path] = result;
    return result;
}

std::vector<uint32_t> codepoints(const std::string &text)
{
    std::vector<uint32_t> result;
    for (size_t i = 0; i < text.size();) {
        const uint8_t first = static_cast<uint8_t>(text[i]);
        uint32_t cp = first;
        size_t count = 1;
        if ((first & 0xE0) == 0xC0 && i + 1 < text.size()) { cp = first & 0x1F; count = 2; }
        else if ((first & 0xF0) == 0xE0 && i + 2 < text.size()) { cp = first & 0x0F; count = 3; }
        else if ((first & 0xF8) == 0xF0 && i + 3 < text.size()) { cp = first & 0x07; count = 4; }
        for (size_t j = 1; j < count; ++j) cp = (cp << 6) | (static_cast<uint8_t>(text[i + j]) & 0x3F);
        result.push_back(cp);
        i += count;
    }
    return result;
}

bool ignorable_for_coverage(uint32_t cp)
{
    return cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0xE0100 && cp <= 0xE01EF) || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069);
}

size_t coverage(FT_Face face, const std::vector<uint32_t> &text)
{
    size_t score = 0;
    for (uint32_t cp : text)
        if (ignorable_for_coverage(cp) || FT_Get_Char_Index(face, cp) != 0) ++score;
    return score;
}

#if !defined(_WIN32)
std::vector<std::string> font_paths(const Span &span, const std::vector<uint32_t> &text)
{
    FcPattern *pattern = FcPatternCreate();
    if (!pattern) return {};
    const char *family = span.family.empty() ? "sans-serif" : span.family.c_str();
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family));
    FcPatternAddInteger(pattern, FC_WEIGHT, FcWeightFromOpenType(span.weight));
    FcPatternAddInteger(pattern, FC_SLANT, span.italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcCharSet *charset = FcCharSetCreate();
    if (charset) {
        for (uint32_t cp : text) if (!ignorable_for_coverage(cp)) FcCharSetAddChar(charset, cp);
        FcPatternAddCharSet(pattern, FC_CHARSET, charset);
    }
    FcResult match_result;
    FcFontSet *set = FcFontSort(nullptr, pattern, FcTrue, nullptr, &match_result);
    std::vector<std::string> paths;
    if (set) {
        for (int i = 0; i < set->nfont; ++i) {
            FcChar8 *file = nullptr;
            if (FcPatternGetString(set->fonts[i], FC_FILE, 0, &file) == FcResultMatch && file)
                paths.emplace_back(reinterpret_cast<const char *>(file));
        }
        FcFontSetDestroy(set);
    }
    if (charset) FcCharSetDestroy(charset);
    FcPatternDestroy(pattern);
    return paths;
}
#else
std::vector<std::string> font_paths(const Span &span, const std::vector<uint32_t> &text)
{
    (void)text;
    wchar_t directory[MAX_PATH + 1]{};
    if (!GetWindowsDirectoryW(directory, MAX_PATH)) return {};
    const std::filesystem::path fonts = std::filesystem::path(directory) / L"Fonts";
    std::vector<std::string> paths;
    const auto append = [&paths](const std::filesystem::path &path) {
        const auto utf8 = path.u8string();
        paths.emplace_back(reinterpret_cast<const char *>(utf8.data()), utf8.size());
    };
    // A specialty font can cover all requested characters and win a directory-order scan.
    if (span.family.empty() || span.family == "Segoe UI" || span.family == "system-ui" ||
        span.family == "sans" || span.family == "sans-serif") {
        append(fonts / L"segoeui.ttf");
        append(fonts / L"arial.ttf");
    }
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(fonts, ec)) {
        if (ec || !entry.is_regular_file(ec)) continue;
        const auto ext = entry.path().extension().wstring();
        if (ext != L".ttf" && ext != L".otf" && ext != L".ttc") continue;
        append(entry.path());
    }
    return paths;
}
#endif

std::shared_ptr<Face> find_face(const Span &span, const std::vector<uint32_t> &text)
{
    const std::string key = span.family + "\n" + std::to_string(span.weight) + "\n" +
                            std::to_string(span.italic) + "\n" + span.text;
    auto cached = face_cache.find(key);
    if (cached != face_cache.end()) {
        if (auto face = cached->second.lock()) return face;
    }
    auto paths = font_paths(span, text);
    std::shared_ptr<Face> best;
    size_t best_score = 0;
    for (const auto &path : paths) {
        auto face = load_face(path);
        if (!face) continue;
        const size_t score = coverage(face->face, text);
        if (score > best_score) {
            best_score = score;
            best = std::move(face);
        }
        if (best_score == text.size()) break;
    }
    if (best) face_cache[key] = best;
    return best;
}

std::shared_ptr<Face> face_for(const Span &span)
{
    if (span.font_id > 0) {
        auto it = loaded_faces.find(span.font_id);
        if (it != loaded_faces.end() && coverage(it->second->face, codepoints(span.text)) == codepoints(span.text).size())
            return it->second;
    }
    return find_face(span, codepoints(span.text));
}

bool rtl_text(const std::string &text)
{
    for (uint32_t cp : codepoints(text)) {
        if ((cp >= 0x0590 && cp <= 0x08FF) || (cp >= 0xFB1D && cp <= 0xFEFC)) return true;
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= 0xAC00 && cp <= 0xD7A3)) return false;
    }
    return false;
}

struct ShapedLine {
    std::shared_ptr<Face> face;
    hb_font_t *font = nullptr;
    hb_buffer_t *buffer = nullptr;
    double width = 0.0;
    double ascent = 0.0;
    double line_height = 0.0;
    ~ShapedLine() {
        if (buffer) hb_buffer_destroy(buffer);
        if (font) hb_font_destroy(font);
    }
};

std::unique_ptr<ShapedLine> shape_line(const Span &span, const std::string &line)
{
    Span part = span;
    part.text = line;
    auto face = span.font_id > 0 ? loaded_faces[span.font_id] : find_face(part, codepoints(line));
    if (!face) face = find_face(part, codepoints(line));
    if (!face || FT_Set_Char_Size(face->face, 0, static_cast<FT_F26Dot6>(std::max(1.0f, span.size) * 64.0f), 72, 72) != 0)
        return {};
    auto result = std::make_unique<ShapedLine>();
    result->face = std::move(face);
    result->font = hb_ft_font_create_referenced(result->face->face);
    result->buffer = hb_buffer_create();
    if (!result->font || !result->buffer) return {};
    hb_font_set_scale(result->font, static_cast<int>(span.size * 64.0f), static_cast<int>(span.size * 64.0f));
    hb_buffer_set_cluster_level(result->buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf8(result->buffer, line.data(), static_cast<int>(line.size()), 0, static_cast<int>(line.size()));
    if (span.direction == 2 || (span.direction == 0 && rtl_text(line)))
        hb_buffer_set_direction(result->buffer, HB_DIRECTION_RTL);
    else
        hb_buffer_set_direction(result->buffer, HB_DIRECTION_LTR);
    hb_buffer_guess_segment_properties(result->buffer);
    hb_shape(result->font, result->buffer, nullptr, 0);
    unsigned count = 0;
    const hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(result->buffer, &count);
    for (unsigned i = 0; i < count; ++i) result->width += std::abs(double(positions[i].x_advance) / 64.0);
    result->ascent = double(result->face->face->size->metrics.ascender) / 64.0;
    result->line_height = span.has_line_height ? span.line_height :
        double(result->face->face->size->metrics.height) / 64.0;
    if (result->line_height <= 0.0) result->line_height = span.size * 1.2;
    return result;
}

struct OutlineState { BLPath *path; double x; double baseline; };
static FT_Error outline_move(const FT_Vector *to, void *user)
{
    auto &state = *static_cast<OutlineState *>(user);
    return state.path->move_to(state.x + double(to->x) / 64.0, state.baseline - double(to->y) / 64.0);
}
static FT_Error outline_line(const FT_Vector *to, void *user)
{
    auto &state = *static_cast<OutlineState *>(user);
    return state.path->line_to(state.x + double(to->x) / 64.0, state.baseline - double(to->y) / 64.0);
}
static FT_Error outline_conic(const FT_Vector *control, const FT_Vector *to, void *user)
{
    auto &state = *static_cast<OutlineState *>(user);
    return state.path->quad_to(state.x + double(control->x) / 64.0, state.baseline - double(control->y) / 64.0,
                               state.x + double(to->x) / 64.0, state.baseline - double(to->y) / 64.0);
}
static FT_Error outline_cubic(const FT_Vector *c1, const FT_Vector *c2, const FT_Vector *to, void *user)
{
    auto &state = *static_cast<OutlineState *>(user);
    return state.path->cubic_to(state.x + double(c1->x) / 64.0, state.baseline - double(c1->y) / 64.0,
                                state.x + double(c2->x) / 64.0, state.baseline - double(c2->y) / 64.0,
                                state.x + double(to->x) / 64.0, state.baseline - double(to->y) / 64.0);
}

BLRgba32 rgba(const Span &span)
{
    auto byte = [](float value) { return static_cast<uint32_t>(std::clamp(std::lround(value * 255.0f), 0L, 255L)); };
    return BLRgba32((byte(span.a) << 24) | (byte(span.r) << 16) | (byte(span.g) << 8) | byte(span.b));
}

int32_t paint_line(BLContext *context, ShapedLine &line, const Span &span, double x, double baseline)
{
    hb_buffer_t *buffer = line.buffer;
    unsigned count = 0;
    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buffer, &count);
    const hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buffer, &count);
    FT_Outline_Funcs funcs{outline_move, outline_line, outline_conic, outline_cubic, 0, 0};
    for (unsigned i = 0; i < count; ++i) {
        if (FT_Load_Glyph(line.face->face, infos[i].codepoint, FT_LOAD_COLOR) != 0) continue;
        FT_GlyphSlot slot = line.face->face->glyph;
        const double gx = x + double(positions[i].x_offset) / 64.0;
        const double gy = baseline - double(positions[i].y_offset) / 64.0;
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE) {
            BLPath outline;
            OutlineState state{&outline, gx, gy};
            if (FT_Outline_Decompose(&slot->outline, &funcs, &state) != 0) return AG_RENDER;
            if (context->fill_path(outline, rgba(span)) != BL_SUCCESS) return AG_RENDER;
        } else if (slot->format == FT_GLYPH_FORMAT_BITMAP && slot->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA &&
                   slot->bitmap.width > 0 && slot->bitmap.rows > 0) {
            BLImage bitmap;
            if (bitmap.create(static_cast<int>(slot->bitmap.width), static_cast<int>(slot->bitmap.rows), BL_FORMAT_PRGB32) != BL_SUCCESS)
                return AG_RENDER;
            BLImageData data;
            if (bitmap.get_data(&data) != BL_SUCCESS || !data.pixel_data) return AG_RENDER;
            auto *dst = static_cast<uint8_t *>(data.pixel_data);
            for (uint32_t y = 0; y < slot->bitmap.rows; ++y) {
                const uint32_t source_y = slot->bitmap.pitch >= 0 ? y : slot->bitmap.rows - 1 - y;
                const uint8_t *src = slot->bitmap.buffer + static_cast<int64_t>(source_y) * std::abs(slot->bitmap.pitch);
                std::memcpy(dst + static_cast<int64_t>(y) * data.stride, src, slot->bitmap.width * 4);
            }
            if (context->blit_image(BLRect(gx + slot->bitmap_left, gy - slot->bitmap_top,
                                           slot->bitmap.width, slot->bitmap.rows), bitmap) != BL_SUCCESS)
                return AG_RENDER;
        }
        x += double(positions[i].x_advance) / 64.0;
    }
    return 0;
}

std::vector<Span> parse_spans(const char *content, int64_t content_bytes, const int64_t *span_lengths,
                              const char *families, int64_t family_bytes, const int64_t *family_lengths,
                              const int64_t *font_ids, const int32_t *attributes, const float *values,
                              int64_t span_count)
{
    std::vector<Span> spans;
    if (!content || !families || !span_lengths || !family_lengths || !font_ids || !attributes || !values ||
        content_bytes < 0 || family_bytes < 0 || span_count < 0 || span_count > 65536) return {};
    int64_t text_offset = 0, family_offset = 0;
    spans.reserve(static_cast<size_t>(span_count));
    for (int64_t i = 0; i < span_count; ++i) {
        const int64_t text_length = span_lengths[i];
        const int64_t family_length = family_lengths[i];
        if (text_length < 0 || text_offset + text_length > content_bytes || family_length < -1 ||
            (family_length >= 0 && family_offset + family_length > family_bytes)) return {};
        Span span;
        span.text.assign(content + text_offset, static_cast<size_t>(text_length));
        if (span.text.find('\0') != std::string::npos) return {};
        if (family_length >= 0) {
            span.family.assign(families + family_offset, static_cast<size_t>(family_length));
            family_offset += family_length;
        }
        text_offset += text_length;
        span.font_id = font_ids[i];
        span.weight = attributes[i * 5];
        span.italic = attributes[i * 5 + 1] != 0;
        span.direction = attributes[i * 5 + 2];
        span.has_line_height = attributes[i * 5 + 3] != 0;
        span.has_color = attributes[i * 5 + 4] != 0;
        span.size = values[i * 6];
        span.line_height = values[i * 6 + 1];
        span.r = values[i * 6 + 2]; span.g = values[i * 6 + 3];
        span.b = values[i * 6 + 4]; span.a = values[i * 6 + 5];
        if (span.weight < 100 || span.weight > 900 || span.direction < 0 || span.direction > 2 ||
            !std::isfinite(span.size) || span.size <= 0.0f || span.size > 512.0f ||
            (span.has_line_height && (!std::isfinite(span.line_height) || span.line_height <= 0.0f)) ||
            !std::isfinite(span.r) || !std::isfinite(span.g) || !std::isfinite(span.b) || !std::isfinite(span.a))
            return {};
        spans.push_back(std::move(span));
    }
    return text_offset == content_bytes && family_offset == family_bytes ? spans : std::vector<Span>{};
}

template<typename Paint>
int32_t layout(const std::vector<Span> &spans, double max_width, LayoutState &state, Paint paint, bool draw)
{
    for (const Span &span : spans) {
        auto face = face_for(span);
        if (!face) return AG_UNAVAILABLE;
        auto points = codepoints(span.text);
        for (size_t pos = 0; pos < span.text.size();) {
            if (span.text[pos] == '\n') {
                if (state.lines == 0) state.lines = 1;
                state.max_width = std::max(state.max_width, state.x - state.origin_x);
                state.x = state.origin_x;
                state.y += state.line_step > 0.0 ? state.line_step : span.size * 1.2;
                state.lines++;
                ++pos;
                continue;
            }
            size_t end = pos;
            while (end < span.text.size() && span.text[end] != ' ' && span.text[end] != '\t' && span.text[end] != '\n') {
                const uint8_t c = static_cast<uint8_t>(span.text[end]);
                end += c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
            }
            while (end < span.text.size() && (span.text[end] == ' ' || span.text[end] == '\t')) ++end;
            if (end == pos) ++end;
            const std::string token = span.text.substr(pos, end - pos);
            auto shaped = shape_line(span, token);
            if (!shaped) return AG_RENDER;
            if (max_width > 0.0 && state.x > state.origin_x &&
                state.x - state.origin_x + shaped->width > max_width) {
                state.max_width = std::max(state.max_width, state.x - state.origin_x);
                state.x = state.origin_x;
                state.y += state.line_step > 0.0 ? state.line_step : shaped->line_height;
                state.lines++;
            }
            if (state.lines == 0) state.lines = 1;
            if (state.baseline == 0.0) state.baseline = state.y - state.origin_y + shaped->ascent;
            state.line_step = std::max(state.line_step, shaped->line_height);
            if (draw) {
                const int32_t rc = paint(*shaped, span, state.x, state.y + shaped->ascent);
                if (rc < 0) return rc;
            }
            state.x += shaped->width;
            state.max_width = std::max(state.max_width, state.x - state.origin_x);
            state.has_text = true;
            pos = end;
        }
        (void)points;
    }
    state.max_width = std::max(state.max_width, state.x - state.origin_x);
    return 0;
}

} // namespace

extern "C" int32_t ag_text_load_font(const char *path, int64_t *identity_out)
{
    if (!path || !identity_out) return AG_INVALID;
    std::lock_guard<std::mutex> guard(text_mutex);
    if (!initialize_freetype()) return AG_UNAVAILABLE;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::path(path), ec)) return AG_IO;
    auto face = load_face(path);
    if (!face) return AG_DECODE;
    const int64_t identity = next_font_id++;
    loaded_faces.emplace(identity, std::move(face));
    *identity_out = identity;
    return 0;
}

extern "C" int32_t ag_text_measure_spans(const char *content, int64_t content_bytes, const int64_t *span_lengths,
                                           const char *families, int64_t family_bytes, const int64_t *family_lengths,
                                           const int64_t *font_ids, const int32_t *attributes, const float *values,
                                           int64_t span_count, float max_width, int32_t has_max_width,
                                           float *width_out, float *height_out, float *baseline_out, int64_t *lines_out)
{
    if (!width_out || !height_out || !baseline_out || !lines_out || has_max_width < 0 || has_max_width > 1 ||
        (has_max_width && (!std::isfinite(max_width) || max_width <= 0.0f))) return AG_INVALID;
    std::lock_guard<std::mutex> guard(text_mutex);
    if (!initialize_freetype()) return AG_UNAVAILABLE;
    auto spans = parse_spans(content, content_bytes, span_lengths, families, family_bytes, family_lengths,
                             font_ids, attributes, values, span_count);
    if (span_count && spans.empty()) return AG_INVALID;
    LayoutState state;
    int32_t rc = layout(spans, has_max_width ? max_width : 0.0, state,
                        [](ShapedLine &, const Span &, double, double) { return 0; }, false);
    if (rc < 0) return rc;
    *width_out = static_cast<float>(state.max_width);
    *height_out = static_cast<float>(state.lines == 0 ? 0 : state.y + (state.line_step > 0 ? state.line_step : 0));
    *baseline_out = static_cast<float>(state.baseline);
    *lines_out = state.lines;
    return 0;
}

int32_t ag_text_render(BLContext *context, float x, float y, float width, float height,
                      const char *content, int64_t content_bytes, const int64_t *span_lengths,
                      const char *families, int64_t family_bytes, const int64_t *family_lengths,
                      const int64_t *font_ids, const int32_t *attributes, const float *values,
                      int64_t span_count)
{
    if (!context || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) ||
        width < 0.0f || height < 0.0f) return AG_INVALID;
    std::lock_guard<std::mutex> guard(text_mutex);
    if (!initialize_freetype()) return AG_UNAVAILABLE;
    auto spans = parse_spans(content, content_bytes, span_lengths, families, family_bytes, family_lengths,
                             font_ids, attributes, values, span_count);
    if (span_count && spans.empty()) return AG_INVALID;
    BLContextCookie cookie;
    if (context->save(cookie) != BL_SUCCESS) return AG_RENDER;
    BLResult clip = context->clip_to_rect(x, y, width, height);
    LayoutState state;
    state.x = state.origin_x = x;
    state.y = state.origin_y = y;
    const int32_t rc = clip == BL_SUCCESS ? layout(spans, width,
        state, [context](ShapedLine &line, const Span &span, double px, double baseline) {
            return paint_line(context, line, span, px, baseline);
        }, true) : AG_RENDER;
    const BLResult restored = context->restore(cookie);
    if (rc < 0) return rc;
    return restored == BL_SUCCESS ? 0 : AG_RENDER;
}
