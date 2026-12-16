#include "text_backend.h"
#include "font_resolver.h"
#include "avogui.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include <hb-ft.h>
#include <hb.h>

#include <algorithm>
#include <cctype>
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
    int face_index = 0;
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

struct GraphemeCluster {
    size_t start = 0;
    size_t end = 0;
    std::vector<uint32_t> codepoints;
};

std::mutex text_mutex;
FT_Library ft_library;
bool ft_ready;
int64_t next_font_id = 1;
std::unordered_map<int64_t, std::shared_ptr<Face>> loaded_faces;
std::unordered_map<std::string, std::shared_ptr<Face>> face_cache;
std::unordered_map<std::string, std::shared_ptr<Face>> cluster_face_cache;

struct CachedMeasure {
    float width = 0.0f;
    float height = 0.0f;
    float baseline = 0.0f;
    int64_t lines = 0;
};
std::unordered_map<std::string, CachedMeasure> measure_cache;
constexpr size_t kMaxMeasureCacheEntries = 4096u;

bool initialize_freetype()
{
    if (ft_ready) return true;
    ft_ready = FT_Init_FreeType(&ft_library) == 0;
    return ft_ready;
}

std::string to_lower_ascii(std::string value)
{
    for (char &ch : value)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value;
}

std::shared_ptr<Face> load_face(const std::string &path, int face_index = 0)
{
    const std::string key = path + "#" + std::to_string(face_index);
    auto cached = face_cache.find(key);
    if (cached != face_cache.end()) return cached->second;
    auto result = std::make_shared<Face>();
    if (FT_New_Face(ft_library, path.c_str(), face_index, &result->face) != 0) {
        face_cache[key] = {};
        return {};
    }
    result->path = path;
    result->face_index = face_index;
    face_cache[key] = result;
    return result;
}

bool decode_utf8(const std::string &text, size_t pos, uint32_t &cp, size_t &step)
{
    if (pos >= text.size()) return false;
    const uint8_t first = static_cast<uint8_t>(text[pos]);
    cp = first;
    step = 1;
    if ((first & 0xE0) == 0xC0 && pos + 1 < text.size()) { cp = first & 0x1F; step = 2; }
    else if ((first & 0xF0) == 0xE0 && pos + 2 < text.size()) { cp = first & 0x0F; step = 3; }
    else if ((first & 0xF8) == 0xF0 && pos + 3 < text.size()) { cp = first & 0x07; step = 4; }
    for (size_t j = 1; j < step; ++j) cp = (cp << 6) | (static_cast<uint8_t>(text[pos + j]) & 0x3F);
    return true;
}

std::vector<uint32_t> decode_codepoints(const std::string &text)
{
    std::vector<uint32_t> result;
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        size_t step = 1;
        if (!decode_utf8(text, i, cp, step)) break;
        result.push_back(cp);
        i += step;
    }
    return result;
}

bool ignorable_for_coverage(uint32_t cp)
{
    return cp == 0x200C || cp == 0x200D ||
           (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0xE0100 && cp <= 0xE01EF) ||
           (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069);
}

FT_Int32 load_flags_for(FT_Face face)
{
    if (FT_HAS_COLOR(face)) return FT_LOAD_COLOR;
    if (FT_IS_SCALABLE(face)) return FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP;
    return FT_LOAD_DEFAULT;
}

// UAX #29 grapheme cluster property classification using HarfBuzz Unicode tables.
enum class GraphemeBreak {
    Other,
    CR,
    LF,
    Control,
    Extend,
    ZWJ,
    RegionalIndicator,
    SpacingMark,
    L,
    V,
    T,
    LV,
    LVT,
    ExtendedPictographic
};

bool is_extended_pictographic(uint32_t cp)
{
    return (cp >= 0x1F300 && cp <= 0x1FAFF) ||
           (cp >= 0x2600 && cp <= 0x27BF) ||
           (cp >= 0x2300 && cp <= 0x23FF) ||
           cp == 0x00A9 || cp == 0x00AE || cp == 0x203C || cp == 0x2049 ||
           cp == 0x2122 || cp == 0x2139 || (cp >= 0x2194 && cp <= 0x21AA) ||
           (cp >= 0x2B05 && cp <= 0x2B55) || cp == 0x3030 || cp == 0x303D ||
           cp == 0x3297 || cp == 0x3299;
}

GraphemeBreak classify_grapheme(hb_unicode_funcs_t *ufuncs, uint32_t cp)
{
    if (cp == 0x000D) return GraphemeBreak::CR;
    if (cp == 0x000A) return GraphemeBreak::LF;
    if (cp == 0x200D) return GraphemeBreak::ZWJ;
    if (cp >= 0x1F1E6 && cp <= 0x1F1FF) return GraphemeBreak::RegionalIndicator;
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0xA960 && cp <= 0xA97C)) return GraphemeBreak::L;
    if ((cp >= 0x1160 && cp <= 0x11A7) || (cp >= 0xD7B0 && cp <= 0xD7C6)) return GraphemeBreak::V;
    if ((cp >= 0x11A8 && cp <= 0x11FF) || (cp >= 0xD7CB && cp <= 0xD7FB)) return GraphemeBreak::T;
    if (cp >= 0xAC00 && cp <= 0xD7A3)
        return ((cp - 0xAC00) % 28 == 0) ? GraphemeBreak::LV : GraphemeBreak::LVT;
    if (cp == 0x200C || cp == 0x20E3 ||
        (cp >= 0xFE00 && cp <= 0xFE0F) ||
        (cp >= 0xE0100 && cp <= 0xE01EF) ||
        (cp >= 0x1F3FB && cp <= 0x1F3FF))
        return GraphemeBreak::Extend;

    const hb_unicode_general_category_t cat = hb_unicode_general_category(ufuncs, cp);
    if (cat == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
        cat == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK)
        return GraphemeBreak::Extend;
    if (cat == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK)
        return GraphemeBreak::SpacingMark;
    if (cat == HB_UNICODE_GENERAL_CATEGORY_CONTROL ||
        cat == HB_UNICODE_GENERAL_CATEGORY_LINE_SEPARATOR ||
        cat == HB_UNICODE_GENERAL_CATEGORY_PARAGRAPH_SEPARATOR)
        return GraphemeBreak::Control;
    if (is_extended_pictographic(cp)) return GraphemeBreak::ExtendedPictographic;
    return GraphemeBreak::Other;
}

std::vector<GraphemeCluster> segment_grapheme_clusters(const std::string &text)
{
    std::vector<GraphemeCluster> clusters;
    hb_unicode_funcs_t *ufuncs = hb_unicode_funcs_get_default();
    GraphemeBreak prev = GraphemeBreak::Other;
    bool in_picto = false;
    bool picto_zwj = false;
    int ri_run = 0;

    for (size_t pos = 0; pos < text.size();) {
        uint32_t cp = 0;
        size_t step = 1;
        if (!decode_utf8(text, pos, cp, step)) break;
        const GraphemeBreak cur = classify_grapheme(ufuncs, cp);

        bool join = false;
        if (!clusters.empty()) {
            if (prev == GraphemeBreak::CR && cur == GraphemeBreak::LF) {
                join = true;
            } else if (prev == GraphemeBreak::Control || prev == GraphemeBreak::CR || prev == GraphemeBreak::LF ||
                       cur == GraphemeBreak::Control || cur == GraphemeBreak::CR || cur == GraphemeBreak::LF) {
                join = false;
            } else if (prev == GraphemeBreak::L &&
                       (cur == GraphemeBreak::L || cur == GraphemeBreak::V ||
                        cur == GraphemeBreak::LV || cur == GraphemeBreak::LVT)) {
                join = true;
            } else if ((prev == GraphemeBreak::LV || prev == GraphemeBreak::V) &&
                       (cur == GraphemeBreak::V || cur == GraphemeBreak::T)) {
                join = true;
            } else if ((prev == GraphemeBreak::LVT || prev == GraphemeBreak::T) &&
                       cur == GraphemeBreak::T) {
                join = true;
            } else if (cur == GraphemeBreak::Extend || cur == GraphemeBreak::ZWJ || cur == GraphemeBreak::SpacingMark) {
                join = true;
            } else if (picto_zwj && cur == GraphemeBreak::ExtendedPictographic) {
                join = true;
            } else if (prev == GraphemeBreak::RegionalIndicator && cur == GraphemeBreak::RegionalIndicator &&
                       (ri_run % 2) == 1) {
                join = true;
            }
        }

        if (join) {
            clusters.back().end = pos + step;
            clusters.back().codepoints.push_back(cp);
        } else {
            GraphemeCluster cluster;
            cluster.start = pos;
            cluster.end = pos + step;
            cluster.codepoints.push_back(cp);
            clusters.push_back(std::move(cluster));
        }

        if (cur == GraphemeBreak::ExtendedPictographic) {
            in_picto = true;
            picto_zwj = false;
        } else if (cur == GraphemeBreak::Extend && in_picto) {
            picto_zwj = false;
        } else if (cur == GraphemeBreak::ZWJ && in_picto) {
            picto_zwj = true;
        } else {
            in_picto = false;
            picto_zwj = false;
        }

        if (cur == GraphemeBreak::RegionalIndicator) ri_run = join ? ri_run + 1 : 1;
        else ri_run = 0;

        prev = cur;
        pos += step;
    }
    return clusters;
}

size_t cluster_coverage(FT_Face face, const GraphemeCluster &cluster, size_t &required_out)
{
    size_t required = 0;
    size_t covered = 0;
    for (uint32_t cp : cluster.codepoints) {
        if (ignorable_for_coverage(cp)) continue;
        ++required;
        if (FT_Get_Char_Index(face, cp) != 0) ++covered;
    }
    required_out = required;
    return covered;
}

bool is_whitespace_cluster(const GraphemeCluster &cluster)
{
    if (cluster.codepoints.empty()) return false;
    for (uint32_t cp : cluster.codepoints) {
        if (cp != ' ' && cp != '\t') return false;
    }
    return true;
}

AgFontQuery query_for(const Span &span)
{
    return AgFontQuery{span.family, span.weight, span.italic};
}

std::shared_ptr<Face> default_face_for(const Span &span)
{
    if (span.font_id > 0) {
        auto it = loaded_faces.find(span.font_id);
        if (it != loaded_faces.end() && it->second) return it->second;
    }
    AgResolvedFont resolved;
    if (ag_font_resolve_default(query_for(span), resolved))
        return load_face(resolved.path, resolved.face_index);
    return {};
}

std::string cluster_cache_key(const Span &span, const GraphemeCluster &cluster)
{
    std::string key = to_lower_ascii(span.family) + "\n" + std::to_string(span.weight) + "\n" +
                      std::to_string(span.italic ? 1 : 0) + "\n";
    for (uint32_t cp : cluster.codepoints) {
        key += std::to_string(cp);
        key.push_back(',');
    }
    return key;
}

std::shared_ptr<Face> face_for_cluster(const Span &span, const GraphemeCluster &cluster,
                                       const std::shared_ptr<Face> &previous_face)
{
    size_t required = 0;
    if (span.font_id > 0) {
        auto it = loaded_faces.find(span.font_id);
        if (it != loaded_faces.end() && it->second) {
            const size_t covered = cluster_coverage(it->second->face, cluster, required);
            if (covered == required) return it->second;
        }
    }

    if (previous_face && is_whitespace_cluster(cluster)) {
        const size_t covered = cluster_coverage(previous_face->face, cluster, required);
        if (covered == required) return previous_face;
    }

    const std::string key = cluster_cache_key(span, cluster);
    auto cached = cluster_face_cache.find(key);
    if (cached != cluster_face_cache.end() && cached->second) return cached->second;

    const auto candidates = ag_font_resolve_cluster(query_for(span), cluster.codepoints.data(),
                                                    cluster.codepoints.size());
    std::shared_ptr<Face> best;
    size_t best_covered = 0;
    for (const auto &candidate : candidates) {
        auto face = load_face(candidate.path, candidate.face_index);
        if (!face) continue;
        const size_t covered = cluster_coverage(face->face, cluster, required);
        if (!best || covered > best_covered) {
            best = face;
            best_covered = covered;
        }
        if (covered == required) break;
    }

    if (!best) best = default_face_for(span);
    if (best) cluster_face_cache[key] = best;
    return best;
}

bool rtl_text(const std::string &text)
{
    for (uint32_t cp : decode_codepoints(text)) {
        if ((cp >= 0x0590 && cp <= 0x08FF) || (cp >= 0xFB1D && cp <= 0xFEFC)) return true;
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= 0xAC00 && cp <= 0xD7A3)) return false;
    }
    return false;
}

struct ShapedRun {
    std::shared_ptr<Face> face;
    hb_font_t *font = nullptr;
    hb_buffer_t *buffer = nullptr;
    double width = 0.0;
    double ascent = 0.0;
    double line_height = 0.0;
    ~ShapedRun() {
        if (buffer) hb_buffer_destroy(buffer);
        if (font) hb_font_destroy(font);
    }
};

struct ShapedToken {
    std::vector<std::unique_ptr<ShapedRun>> runs;
    double width = 0.0;
    double ascent = 0.0;
    double line_height = 0.0;
    bool rtl = false;
};

bool select_face_size(FT_Face face, float pixel_size)
{
    const float clamped = std::max(1.0f, pixel_size);
    if (FT_IS_SCALABLE(face)) {
        return FT_Set_Char_Size(face, 0, static_cast<FT_F26Dot6>(clamped * 64.0f), 72, 72) == 0;
    }
    if (face->num_fixed_sizes > 0) {
        int best_index = 0;
        double best_diff = std::abs(double(face->available_sizes[0].height) - clamped);
        for (int i = 1; i < face->num_fixed_sizes; ++i) {
            const double diff = std::abs(double(face->available_sizes[i].height) - clamped);
            if (diff < best_diff) {
                best_diff = diff;
                best_index = i;
            }
        }
        return FT_Select_Size(face, best_index) == 0;
    }
    return false;
}

std::unique_ptr<ShapedRun> shape_run(const Span &span, std::shared_ptr<Face> face,
                                     const std::string &segment, bool rtl)
{
    if (!face || !select_face_size(face->face, span.size)) return {};
    auto result = std::make_unique<ShapedRun>();
    result->face = std::move(face);
    result->font = hb_ft_font_create_referenced(result->face->face);
    result->buffer = hb_buffer_create();
    if (!result->font || !result->buffer) return {};
    hb_ft_font_set_load_flags(result->font, load_flags_for(result->face->face));
    hb_font_set_scale(result->font, static_cast<int>(span.size * 64.0f), static_cast<int>(span.size * 64.0f));
    hb_buffer_set_cluster_level(result->buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
    hb_buffer_add_utf8(result->buffer, segment.data(), static_cast<int>(segment.size()), 0, static_cast<int>(segment.size()));
    hb_buffer_set_direction(result->buffer, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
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

std::unique_ptr<ShapedToken> shape_token(const Span &span, const std::string &token)
{
    auto result = std::make_unique<ShapedToken>();
    result->rtl = span.direction == 2 || (span.direction == 0 && rtl_text(token));

    const auto clusters = segment_grapheme_clusters(token);
    struct RunSlice {
        std::shared_ptr<Face> face;
        size_t start;
        size_t end;
    };
    std::vector<RunSlice> slices;
    std::shared_ptr<Face> previous_face;

    for (const GraphemeCluster &cluster : clusters) {
        auto face = face_for_cluster(span, cluster, previous_face);
        if (!face) return {};
        if (!slices.empty() && slices.back().face.get() == face.get()) {
            slices.back().end = cluster.end;
        } else {
            slices.push_back(RunSlice{face, cluster.start, cluster.end});
        }
        previous_face = std::move(face);
    }

    for (const RunSlice &slice : slices) {
        auto run = shape_run(span, slice.face, token.substr(slice.start, slice.end - slice.start), result->rtl);
        if (!run) return {};
        result->width += run->width;
        result->ascent = std::max(result->ascent, run->ascent);
        result->line_height = std::max(result->line_height, run->line_height);
        result->runs.push_back(std::move(run));
    }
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

int32_t paint_run(BLContext *context, ShapedRun &run, const Span &span, double x, double baseline)
{
    if (!select_face_size(run.face->face, span.size)) return AG_RENDER;
    hb_buffer_t *buffer = run.buffer;
    unsigned count = 0;
    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buffer, &count);
    const hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buffer, &count);
    FT_Outline_Funcs funcs{outline_move, outline_line, outline_conic, outline_cubic, 0, 0};
    const FT_Int32 flags = load_flags_for(run.face->face);
    const BLRgba32 color = rgba(span);
    for (unsigned i = 0; i < count; ++i) {
        if (FT_Load_Glyph(run.face->face, infos[i].codepoint, flags) != 0) continue;
        FT_GlyphSlot slot = run.face->face->glyph;
        const double gx = x + double(positions[i].x_offset) / 64.0;
        const double gy = baseline - double(positions[i].y_offset) / 64.0;
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE) {
            BLPath outline;
            OutlineState state{&outline, gx, gy};
            if (FT_Outline_Decompose(&slot->outline, &funcs, &state) != 0) return AG_RENDER;
            if (context->fill_path(outline, color) != BL_SUCCESS) return AG_RENDER;
        } else if (slot->format == FT_GLYPH_FORMAT_BITMAP && slot->bitmap.width > 0 && slot->bitmap.rows > 0) {
            BLImage bitmap;
            if (bitmap.create(static_cast<int>(slot->bitmap.width), static_cast<int>(slot->bitmap.rows), BL_FORMAT_PRGB32) != BL_SUCCESS)
                return AG_RENDER;
            BLImageData data;
            if (bitmap.get_data(&data) != BL_SUCCESS || !data.pixel_data) return AG_RENDER;
            auto *dst = static_cast<uint8_t *>(data.pixel_data);
            const uint32_t base_r = (color.value >> 16) & 0xFF;
            const uint32_t base_g = (color.value >> 8) & 0xFF;
            const uint32_t base_b = color.value & 0xFF;
            const uint32_t base_a = (color.value >> 24) & 0xFF;
            for (uint32_t y = 0; y < slot->bitmap.rows; ++y) {
                const uint32_t source_y = slot->bitmap.pitch >= 0 ? y : slot->bitmap.rows - 1 - y;
                const uint8_t *src = slot->bitmap.buffer + static_cast<int64_t>(source_y) * std::abs(slot->bitmap.pitch);
                uint8_t *out = dst + static_cast<int64_t>(y) * data.stride;
                if (slot->bitmap.pixel_mode == FT_PIXEL_MODE_BGRA) {
                    std::memcpy(out, src, slot->bitmap.width * 4);
                } else if (slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
                    for (uint32_t col = 0; col < slot->bitmap.width; ++col) {
                        const uint32_t alpha = (src[col] * base_a + 127) / 255;
                        out[col * 4 + 0] = static_cast<uint8_t>((base_b * alpha + 127) / 255);
                        out[col * 4 + 1] = static_cast<uint8_t>((base_g * alpha + 127) / 255);
                        out[col * 4 + 2] = static_cast<uint8_t>((base_r * alpha + 127) / 255);
                        out[col * 4 + 3] = static_cast<uint8_t>(alpha);
                    }
                } else if (slot->bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
                    for (uint32_t col = 0; col < slot->bitmap.width; ++col) {
                        const bool set = (src[col / 8] & (0x80u >> (col % 8))) != 0;
                        const uint32_t alpha = set ? base_a : 0;
                        out[col * 4 + 0] = static_cast<uint8_t>((base_b * alpha + 127) / 255);
                        out[col * 4 + 1] = static_cast<uint8_t>((base_g * alpha + 127) / 255);
                        out[col * 4 + 2] = static_cast<uint8_t>((base_r * alpha + 127) / 255);
                        out[col * 4 + 3] = static_cast<uint8_t>(alpha);
                    }
                }
            }
            if (context->blit_image(BLRect(gx + slot->bitmap_left, gy - slot->bitmap_top,
                                           slot->bitmap.width, slot->bitmap.rows), bitmap) != BL_SUCCESS)
                return AG_RENDER;
        }
        x += double(positions[i].x_advance) / 64.0;
    }
    return 0;
}

int32_t paint_token(BLContext *context, ShapedToken &token, const Span &span, double x, double baseline)
{
    if (token.rtl) {
        for (size_t i = token.runs.size(); i > 0; --i) {
            ShapedRun &run = *token.runs[i - 1];
            const int32_t rc = paint_run(context, run, span, x, baseline);
            if (rc < 0) return rc;
            x += run.width;
        }
        return 0;
    }
    for (auto &run : token.runs) {
        const int32_t rc = paint_run(context, *run, span, x, baseline);
        if (rc < 0) return rc;
        x += run->width;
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
        if (!default_face_for(span)) return AG_UNAVAILABLE;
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
            auto shaped = shape_token(span, token);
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
    auto face = load_face(path, 0);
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

    std::string cache_key;
    if (content && families && span_lengths && family_lengths && font_ids && attributes && values &&
        content_bytes >= 0 && family_bytes >= 0 && span_count >= 0 && span_count <= 64) {
        cache_key.reserve(static_cast<size_t>(content_bytes + family_bytes + span_count * 48 + 16));
        cache_key.append(reinterpret_cast<const char *>(&has_max_width), sizeof(has_max_width));
        if (has_max_width) cache_key.append(reinterpret_cast<const char *>(&max_width), sizeof(max_width));
        cache_key.append(reinterpret_cast<const char *>(&span_count), sizeof(span_count));
        cache_key.append(content, static_cast<size_t>(content_bytes));
        cache_key.push_back('\0');
        cache_key.append(families, static_cast<size_t>(family_bytes));
        cache_key.append(reinterpret_cast<const char *>(span_lengths), static_cast<size_t>(span_count) * sizeof(int64_t));
        cache_key.append(reinterpret_cast<const char *>(family_lengths), static_cast<size_t>(span_count) * sizeof(int64_t));
        cache_key.append(reinterpret_cast<const char *>(font_ids), static_cast<size_t>(span_count) * sizeof(int64_t));
        cache_key.append(reinterpret_cast<const char *>(attributes), static_cast<size_t>(span_count) * 5 * sizeof(int32_t));
        for (int64_t i = 0; i < span_count; ++i) {
            // Only size and line_height affect measurement (skip RGBA color values).
            cache_key.append(reinterpret_cast<const char *>(values + i * 6), 2 * sizeof(float));
        }
        auto cached = measure_cache.find(cache_key);
        if (cached != measure_cache.end()) {
            *width_out = cached->second.width;
            *height_out = cached->second.height;
            *baseline_out = cached->second.baseline;
            *lines_out = cached->second.lines;
            return 0;
        }
    }

    auto spans = parse_spans(content, content_bytes, span_lengths, families, family_bytes, family_lengths,
                             font_ids, attributes, values, span_count);
    if (span_count && spans.empty()) return AG_INVALID;
    LayoutState state;
    int32_t rc = layout(spans, has_max_width ? max_width : 0.0, state,
                        [](ShapedToken &, const Span &, double, double) { return 0; }, false);
    if (rc < 0) return rc;
    *width_out = static_cast<float>(state.max_width);
    *height_out = static_cast<float>(state.lines == 0 ? 0 : state.y + (state.line_step > 0 ? state.line_step : 0));
    *baseline_out = static_cast<float>(state.baseline);
    *lines_out = state.lines;
    if (!cache_key.empty()) {
        if (measure_cache.size() >= kMaxMeasureCacheEntries) measure_cache.clear();
        measure_cache.emplace(std::move(cache_key), CachedMeasure{ *width_out, *height_out, *baseline_out, *lines_out });
    }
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
    int32_t rc = clip == BL_SUCCESS ? layout(spans, width, state,
        [context](ShapedToken &token, const Span &span, double draw_x, double baseline) {
            return paint_token(context, token, span, draw_x, baseline);
        }, true) : AG_RENDER;
    context->restore(cookie);
    return rc;
}
