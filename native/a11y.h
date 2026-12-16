#ifndef AVOGUI_A11Y_H
#define AVOGUI_A11Y_H

#include "backend.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

struct ag_a11y_node {
    int32_t id;
    int32_t parent_id;
    int32_t role;
    char *name;
    char *value;
    float x, y, w, h;
    uint32_t state;
};

struct ag_a11y_action_item {
    int32_t node_id;
    int32_t action;
};

struct ag_a11y_tree {
    int64_t window_id;
    char *title;
    bool active;
    struct ag_a11y_node *nodes;
    int32_t count;
    int32_t capacity;
    int32_t focused_id;
    int32_t prev_focused_id;
    uint64_t structure_hash;
    uint64_t prev_structure_hash;
    /* Staging buffer between ag_a11y_begin and ag_a11y_commit. */
    struct ag_a11y_node *staging;
    int32_t staging_count;
    int32_t staging_capacity;
    bool staging_active;
    /* Pending screen-reader actions. */
    struct ag_a11y_action_item *actions;
    int32_t action_count;
    int32_t action_capacity;
    struct ag_a11y_tree *next;
};

struct ag_a11y_tree *ag_a11y_trees(void);
struct ag_a11y_tree *ag_a11y_find_tree(int64_t window_id);
const struct ag_a11y_node *ag_a11y_find_node(const struct ag_a11y_tree *tree, int32_t node_id);
void ag_a11y_enqueue_action(int64_t window_id, int32_t node_id, int32_t action);

/* Platform bridge hooks (implemented by a11y_atspi.c on Linux and a11y_uia.cpp on Windows). */
void ag_a11y_platform_window_opened(struct ag_a11y_tree *tree);
void ag_a11y_platform_window_closed(int64_t window_id);
void ag_a11y_platform_window_focus(int64_t window_id, bool focused);
void ag_a11y_platform_commit(struct ag_a11y_tree *tree, bool structure_changed, bool focus_changed);
void ag_a11y_platform_pump(void);
const char *ag_a11y_platform_name(void);

#ifdef _WIN32
LRESULT ag_win32_a11y_get_object(struct ag_window *w, WPARAM wp, LPARAM lp);
#endif

#ifdef __cplusplus
}
#endif

#endif
