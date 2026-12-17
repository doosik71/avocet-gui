#ifndef AVOGUI_FONT_RESOLVER_H
#define AVOGUI_FONT_RESOLVER_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct AgFontQuery {
    std::string family;
    int weight = 400;
    bool italic = false;
};

struct AgResolvedFont {
    std::string path;
    int face_index = 0;
};

bool ag_font_is_default_family(const std::string &family);
bool ag_font_resolve_default(const AgFontQuery &query, AgResolvedFont &out);
std::vector<AgResolvedFont> ag_font_resolve_cluster(const AgFontQuery &query,
                                                    const uint32_t *codepoints,
                                                    size_t count);

#endif
