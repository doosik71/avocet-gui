#include "font_resolver.h"

#include <fontconfig/fontconfig.h>

#include <cctype>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

bool fc_ready = false;

void ensure_fontconfig()
{
    if (fc_ready) return;
    FcInit();
    fc_ready = true;
}

std::string to_lower_ascii(std::string value)
{
    for (char &ch : value)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value;
}

std::string linux_locale_tag()
{
    const char *raw = std::getenv("LC_ALL");
    if (!raw || !*raw) raw = std::getenv("LC_CTYPE");
    if (!raw || !*raw) raw = std::getenv("LANG");
    if (!raw || !*raw) return {};
    std::string tag(raw);
    const size_t dot = tag.find('.');
    if (dot != std::string::npos) tag.resize(dot);
    const size_t at = tag.find('@');
    if (at != std::string::npos) tag.resize(at);
    if (tag == "C" || tag == "POSIX") return {};
    for (char &ch : tag) {
        if (ch == '_') ch = '-';
        else ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return tag;
}

bool ignorable_codepoint(uint32_t cp)
{
    return cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) ||
           (cp >= 0xE0100 && cp <= 0xE01EF) || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069);
}

FcPattern *create_pattern(const AgFontQuery &query, const uint32_t *codepoints, size_t count)
{
    FcPattern *pattern = FcPatternCreate();
    if (!pattern) return nullptr;
    const char *family = ag_font_is_default_family(query.family) ? "sans-serif" : query.family.c_str();
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family));
    FcPatternAddInteger(pattern, FC_WEIGHT, FcWeightFromOpenType(query.weight));
    FcPatternAddInteger(pattern, FC_SLANT, query.italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    const std::string locale = linux_locale_tag();
    if (!locale.empty())
        FcPatternAddString(pattern, FC_LANG, reinterpret_cast<const FcChar8 *>(locale.c_str()));
    if (codepoints && count > 0) {
        FcCharSet *charset = FcCharSetCreate();
        if (charset) {
            bool added = false;
            for (size_t i = 0; i < count; ++i) {
                if (!ignorable_codepoint(codepoints[i])) {
                    FcCharSetAddChar(charset, codepoints[i]);
                    added = true;
                }
            }
            if (added) FcPatternAddCharSet(pattern, FC_CHARSET, charset);
            FcCharSetDestroy(charset);
        }
    }
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    return pattern;
}

bool extract_pattern_font(FcPattern *font, AgResolvedFont &out)
{
    if (!font) return false;
    FcChar8 *file = nullptr;
    if (FcPatternGetString(font, FC_FILE, 0, &file) != FcResultMatch || !file) return false;
    int index = 0;
    if (FcPatternGetInteger(font, FC_INDEX, 0, &index) != FcResultMatch || index < 0) index = 0;
    out.path = reinterpret_cast<const char *>(file);
    out.face_index = index;
    return !out.path.empty();
}

} // namespace

bool ag_font_is_default_family(const std::string &family)
{
    const std::string lower = to_lower_ascii(family);
    return lower.empty() || lower == "system-ui" || lower == "sans" || lower == "sans-serif";
}

bool ag_font_resolve_default(const AgFontQuery &query, AgResolvedFont &out)
{
    ensure_fontconfig();
    FcPattern *pattern = create_pattern(query, nullptr, 0);
    if (!pattern) return false;
    FcResult result = FcResultMatch;
    FcPattern *matched = FcFontMatch(nullptr, pattern, &result);
    const bool ok = extract_pattern_font(matched, out);
    if (matched) FcPatternDestroy(matched);
    FcPatternDestroy(pattern);
    return ok;
}

std::vector<AgResolvedFont> ag_font_resolve_cluster(const AgFontQuery &query,
                                                    const uint32_t *codepoints,
                                                    size_t count)
{
    ensure_fontconfig();
    std::vector<AgResolvedFont> candidates;
    FcPattern *pattern = create_pattern(query, codepoints, count);
    if (!pattern) return candidates;
    FcResult result = FcResultMatch;
    FcFontSet *set = FcFontSort(nullptr, pattern, FcTrue, nullptr, &result);
    std::unordered_set<std::string> seen;
    if (set) {
        for (int i = 0; i < set->nfont; ++i) {
            AgResolvedFont resolved;
            if (extract_pattern_font(set->fonts[i], resolved)) {
                const std::string key = resolved.path + "#" + std::to_string(resolved.face_index);
                if (seen.insert(key).second) candidates.push_back(std::move(resolved));
            }
        }
        FcFontSetDestroy(set);
    }
    FcPatternDestroy(pattern);
    return candidates;
}
