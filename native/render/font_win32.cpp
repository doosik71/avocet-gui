#include "font_resolver.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwrite_2.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace {

std::string to_lower_ascii(std::string value)
{
    for (char &ch : value)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value;
}

std::wstring utf8_to_wide(const std::string &text)
{
    if (text.empty()) return {};
    const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (units <= 0) return {};
    std::wstring result(static_cast<size_t>(units), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), units);
    return result;
}

std::string wide_to_utf8(const wchar_t *text, size_t units)
{
    if (!text || units == 0) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(units), nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string result(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(units), result.data(), bytes, nullptr, nullptr);
    return result;
}

std::wstring codepoints_to_utf16(const uint32_t *codepoints, size_t count)
{
    std::wstring out;
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const uint32_t cp = codepoints[i];
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<wchar_t>(cp));
        } else if (cp <= 0x10FFFF) {
            const uint32_t v = cp - 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 | (v >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 | (v & 0x3FF)));
        }
    }
    return out;
}

DWRITE_FONT_WEIGHT to_dwrite_weight(int weight)
{
    const int clamped = std::clamp(weight, 100, 950);
    return static_cast<DWRITE_FONT_WEIGHT>(clamped);
}

DWRITE_FONT_STYLE to_dwrite_style(bool italic)
{
    return italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
}

class ClusterTextSource final : public IDWriteTextAnalysisSource {
public:
    ClusterTextSource(const wchar_t *text, UINT32 length, const wchar_t *locale)
        : text_(text), length_(length), locale_(locale) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override
    {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSource)) {
            *object = static_cast<IDWriteTextAnalysisSource *>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 position, const WCHAR **text_out,
                                                UINT32 *length_out) override
    {
        if (position >= length_) {
            *text_out = nullptr;
            *length_out = 0;
            return S_OK;
        }
        *text_out = text_ + position;
        *length_out = length_ - position;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 position, const WCHAR **text_out,
                                                    UINT32 *length_out) override
    {
        if (position == 0 || position > length_) {
            *text_out = nullptr;
            *length_out = 0;
            return S_OK;
        }
        *text_out = text_;
        *length_out = position;
        return S_OK;
    }

    DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override
    {
        return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    }

    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 position, UINT32 *length_out,
                                            const WCHAR **locale_out) override
    {
        *length_out = position < length_ ? length_ - position : 0;
        *locale_out = locale_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32 position, UINT32 *length_out,
                                                    IDWriteNumberSubstitution **sub_out) override
    {
        *length_out = position < length_ ? length_ - position : 0;
        *sub_out = nullptr;
        return S_OK;
    }

private:
    const wchar_t *text_;
    UINT32 length_;
    const wchar_t *locale_;
};

struct DirectWriteState {
    bool initialized = false;
    IDWriteFactory2 *factory = nullptr;
    IDWriteFontCollection *collection = nullptr;
    IDWriteFontFallback *fallback = nullptr;
    std::wstring ui_family;
    std::wstring locale;

    void ensure()
    {
        if (initialized) return;
        initialized = true;

        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0) &&
            metrics.lfMessageFont.lfFaceName[0] != L'\0') {
            ui_family = metrics.lfMessageFont.lfFaceName;
        }

        wchar_t locale_buf[LOCALE_NAME_MAX_LENGTH]{};
        if (GetUserDefaultLocaleName(locale_buf, LOCALE_NAME_MAX_LENGTH) > 0) {
            locale = locale_buf;
        } else {
            LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT),
                             locale_buf, LOCALE_NAME_MAX_LENGTH, 0);
            locale = locale_buf;
        }

        IUnknown *raw_factory = nullptr;
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), &raw_factory)) &&
            raw_factory) {
            factory = static_cast<IDWriteFactory2 *>(raw_factory);
            factory->GetSystemFontCollection(&collection, FALSE);
            factory->GetSystemFontFallback(&fallback);
        }
    }
};

DirectWriteState dwrite;

bool extract_font_location(IDWriteFont *font, AgResolvedFont &out)
{
    if (!font) return false;
    IDWriteFontFace *face = nullptr;
    if (FAILED(font->CreateFontFace(&face)) || !face) return false;

    bool ok = false;
    UINT32 file_count = 0;
    if (SUCCEEDED(face->GetFiles(&file_count, nullptr)) && file_count > 0) {
        std::vector<IDWriteFontFile *> files(file_count, nullptr);
        if (SUCCEEDED(face->GetFiles(&file_count, files.data())) && files[0]) {
            const void *ref_key = nullptr;
            UINT32 ref_key_size = 0;
            IDWriteFontFileLoader *loader = nullptr;
            if (SUCCEEDED(files[0]->GetReferenceKey(&ref_key, &ref_key_size)) &&
                SUCCEEDED(files[0]->GetLoader(&loader)) && loader) {
                IDWriteLocalFontFileLoader *local = nullptr;
                if (SUCCEEDED(loader->QueryInterface(__uuidof(IDWriteLocalFontFileLoader),
                                                     reinterpret_cast<void **>(&local))) && local) {
                    UINT32 path_len = 0;
                    if (SUCCEEDED(local->GetFilePathLengthFromKey(ref_key, ref_key_size, &path_len)) && path_len > 0) {
                        std::wstring path(static_cast<size_t>(path_len) + 1, L'\0');
                        if (SUCCEEDED(local->GetFilePathFromKey(ref_key, ref_key_size, path.data(), path_len + 1))) {
                            out.path = wide_to_utf8(path.data(), path_len);
                            out.face_index = static_cast<int>(face->GetIndex());
                            ok = !out.path.empty();
                        }
                    }
                    local->Release();
                }
                loader->Release();
            }
        }
        for (IDWriteFontFile *f : files) {
            if (f) f->Release();
        }
    }
    face->Release();
    return ok;
}

bool resolve_family_from_collection(const std::wstring &family_name, int weight, bool italic, AgResolvedFont &out)
{
    if (!dwrite.collection || family_name.empty()) return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(dwrite.collection->FindFamilyName(family_name.c_str(), &index, &exists)) || !exists)
        return false;
    IDWriteFontFamily *family = nullptr;
    if (FAILED(dwrite.collection->GetFontFamily(index, &family)) || !family) return false;
    IDWriteFont *font = nullptr;
    const bool matched = SUCCEEDED(family->GetFirstMatchingFont(
        to_dwrite_weight(weight), DWRITE_FONT_STRETCH_NORMAL, to_dwrite_style(italic), &font)) && font;
    const bool ok = matched && extract_font_location(font, out);
    if (font) font->Release();
    family->Release();
    return ok;
}

void push_unique(std::vector<AgResolvedFont> &list, const AgResolvedFont &item)
{
    if (item.path.empty()) return;
    const std::string key = to_lower_ascii(item.path);
    for (const auto &existing : list) {
        if (existing.face_index == item.face_index && to_lower_ascii(existing.path) == key) return;
    }
    list.push_back(item);
}

std::wstring base_family_for(const AgFontQuery &query)
{
    if (!ag_font_is_default_family(query.family)) {
        const std::wstring explicit_name = utf8_to_wide(query.family);
        if (!explicit_name.empty()) return explicit_name;
    }
    return dwrite.ui_family;
}

} // namespace

bool ag_font_is_default_family(const std::string &family)
{
    const std::string lower = to_lower_ascii(family);
    return lower.empty() || lower == "system-ui" || lower == "sans" || lower == "sans-serif";
}

bool ag_font_resolve_default(const AgFontQuery &query, AgResolvedFont &out)
{
    dwrite.ensure();
    if (!dwrite.collection) return false;

    const std::wstring requested = base_family_for(query);
    if (resolve_family_from_collection(requested, query.weight, query.italic, out)) return true;
    if (requested != dwrite.ui_family &&
        resolve_family_from_collection(dwrite.ui_family, query.weight, query.italic, out))
        return true;

    const UINT32 count = dwrite.collection->GetFontFamilyCount();
    for (UINT32 i = 0; i < count; ++i) {
        IDWriteFontFamily *family = nullptr;
        if (FAILED(dwrite.collection->GetFontFamily(i, &family)) || !family) continue;
        IDWriteFont *font = nullptr;
        const bool ok = SUCCEEDED(family->GetFirstMatchingFont(
            to_dwrite_weight(query.weight), DWRITE_FONT_STRETCH_NORMAL, to_dwrite_style(query.italic), &font)) &&
            font && extract_font_location(font, out);
        if (font) font->Release();
        family->Release();
        if (ok) return true;
    }
    return false;
}

std::vector<AgResolvedFont> ag_font_resolve_cluster(const AgFontQuery &query,
                                                    const uint32_t *codepoints,
                                                    size_t count)
{
    dwrite.ensure();
    std::vector<AgResolvedFont> candidates;
    if (!dwrite.collection || !codepoints || count == 0) {
        AgResolvedFont fallback_font;
        if (ag_font_resolve_default(query, fallback_font)) push_unique(candidates, fallback_font);
        return candidates;
    }

    const std::wstring utf16 = codepoints_to_utf16(codepoints, count);
    const std::wstring base_family = base_family_for(query);
    if (dwrite.fallback && !utf16.empty()) {
        ClusterTextSource source(utf16.data(), static_cast<UINT32>(utf16.size()), dwrite.locale.c_str());
        UINT32 position = 0;
        while (position < static_cast<UINT32>(utf16.size())) {
            UINT32 mapped_length = 0;
            IDWriteFont *mapped_font = nullptr;
            FLOAT scale = 1.0f;
            const HRESULT hr = dwrite.fallback->MapCharacters(
                &source, position, static_cast<UINT32>(utf16.size()) - position,
                dwrite.collection,
                base_family.empty() ? nullptr : base_family.c_str(),
                to_dwrite_weight(query.weight),
                to_dwrite_style(query.italic),
                DWRITE_FONT_STRETCH_NORMAL,
                &mapped_length, &mapped_font, &scale);
            if (FAILED(hr) || mapped_length == 0) {
                if (mapped_font) mapped_font->Release();
                break;
            }
            if (mapped_font) {
                AgResolvedFont resolved;
                if (extract_font_location(mapped_font, resolved))
                    push_unique(candidates, resolved);
                mapped_font->Release();
            }
            position += mapped_length;
        }
    }

    AgResolvedFont default_font;
    if (ag_font_resolve_default(query, default_font)) push_unique(candidates, default_font);
    return candidates;
}
