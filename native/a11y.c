#include "a11y.h"
#include <stdlib.h>
#include <string.h>

static struct ag_a11y_tree *trees;

static char *dup_str(const char *s)
{
    if (!s) s = "";
    size_t n = strlen(s);
    char *copy = malloc(n + 1);
    if (copy) memcpy(copy, s, n + 1);
    return copy;
}

static void free_nodes(struct ag_a11y_node *nodes, int32_t count)
{
    if (!nodes) return;
    for (int32_t i = 0; i < count; ++i) {
        free(nodes[i].name);
        free(nodes[i].value);
    }
    free(nodes);
}

static uint64_t hash_nodes(const struct ag_a11y_node *nodes, int32_t count)
{
    uint64_t h = UINT64_C(14695981039346656037);
    for (int32_t i = 0; i < count; ++i) {
        h ^= (uint64_t)(uint32_t)nodes[i].id; h *= UINT64_C(1099511628211);
        h ^= (uint64_t)(uint32_t)nodes[i].parent_id; h *= UINT64_C(1099511628211);
        h ^= (uint64_t)(uint32_t)nodes[i].role; h *= UINT64_C(1099511628211);
        if (nodes[i].name) {
            for (const unsigned char *p = (const unsigned char *)nodes[i].name; *p; ++p) {
                h ^= *p; h *= UINT64_C(1099511628211);
            }
        }
    }
    return h;
}

struct ag_a11y_tree *ag_a11y_trees(void)
{
    return trees;
}

struct ag_a11y_tree *ag_a11y_find_tree(int64_t window_id)
{
    for (struct ag_a11y_tree *t = trees; t; t = t->next) {
        if (t->window_id == window_id) return t;
    }
    return NULL;
}

static struct ag_a11y_tree *ensure_tree(int64_t window_id)
{
    struct ag_a11y_tree *t = ag_a11y_find_tree(window_id);
    if (t) return t;
    t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->window_id = window_id;
    t->title = dup_str("Avocet");
    t->next = trees;
    trees = t;
    return t;
}

const struct ag_a11y_node *ag_a11y_find_node(const struct ag_a11y_tree *tree, int32_t node_id)
{
    if (!tree || node_id <= 0) return NULL;
    for (int32_t i = 0; i < tree->count; ++i) {
        if (tree->nodes[i].id == node_id) return &tree->nodes[i];
    }
    return NULL;
}

void ag_a11y_enqueue_action(int64_t window_id, int32_t node_id, int32_t action)
{
    struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    if (!tree || node_id <= 0 || action <= AG_A11Y_ACTION_NONE) return;
    if (tree->action_count == tree->action_capacity) {
        int32_t next = tree->action_capacity ? tree->action_capacity * 2 : 8;
        struct ag_a11y_action_item *grown = realloc(tree->actions, (size_t)next * sizeof *grown);
        if (!grown) return;
        tree->actions = grown;
        tree->action_capacity = next;
    }
    tree->actions[tree->action_count++] = (struct ag_a11y_action_item){ node_id, action };
    ag_request_redraw(window_id);
}

void ag_a11y_window_opened(struct ag_window *w, const char *title)
{
    if (!w) return;
    struct ag_a11y_tree *tree = ensure_tree(w->id);
    if (!tree) return;
    free(tree->title);
    tree->title = dup_str(title);
    tree->active = w->focused;
    ag_a11y_platform_window_opened(tree);
}

void ag_a11y_window_closed(int64_t window_id)
{
    ag_a11y_platform_window_closed(window_id);
    struct ag_a11y_tree **link = &trees;
    while (*link && (*link)->window_id != window_id) link = &(*link)->next;
    if (!*link) return;
    struct ag_a11y_tree *t = *link;
    *link = t->next;
    free(t->title);
    free_nodes(t->nodes, t->count);
    free_nodes(t->staging, t->staging_count);
    free(t->actions);
    free(t);
}

void ag_a11y_window_focus(int64_t window_id, bool focused)
{
    struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    if (tree) tree->active = focused;
    ag_a11y_platform_window_focus(window_id, focused);
}

void ag_a11y_pump(void)
{
    ag_a11y_platform_pump();
}

int32_t ag_a11y_begin(int64_t window_id)
{
    if (window_id <= 0) return AG_INVALID;
    struct ag_a11y_tree *tree = ensure_tree(window_id);
    if (!tree) return AG_UNAVAILABLE;
    free_nodes(tree->staging, tree->staging_count);
    tree->staging = NULL;
    tree->staging_count = 0;
    tree->staging_capacity = 0;
    tree->staging_active = true;
    return 0;
}

int32_t ag_a11y_push_node(int64_t window_id, int32_t id, int32_t parent_id, int32_t role,
                          const char *name, const char *value,
                          float x, float y, float w, float h, uint32_t state_flags)
{
    if (window_id <= 0 || id <= 0) return AG_INVALID;
    struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    if (!tree || !tree->staging_active) return AG_INVALID;
    if (tree->staging_count == tree->staging_capacity) {
        int32_t next = tree->staging_capacity ? tree->staging_capacity * 2 : 32;
        struct ag_a11y_node *grown = realloc(tree->staging, (size_t)next * sizeof *grown);
        if (!grown) return AG_UNAVAILABLE;
        tree->staging = grown;
        tree->staging_capacity = next;
    }
    struct ag_a11y_node *node = &tree->staging[tree->staging_count++];
    node->id = id;
    node->parent_id = parent_id;
    node->role = role;
    node->name = dup_str(name);
    node->value = dup_str(value);
    node->x = x;
    node->y = y;
    node->w = w;
    node->h = h;
    node->state = state_flags;
    return 0;
}

int32_t ag_a11y_commit(int64_t window_id, int32_t focused_id)
{
    if (window_id <= 0) return AG_INVALID;
    struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    if (!tree || !tree->staging_active) return AG_INVALID;
    free_nodes(tree->nodes, tree->count);
    tree->nodes = tree->staging;
    tree->count = tree->staging_count;
    tree->capacity = tree->staging_capacity;
    tree->staging = NULL;
    tree->staging_count = 0;
    tree->staging_capacity = 0;
    tree->staging_active = false;

    tree->prev_focused_id = tree->focused_id;
    tree->focused_id = focused_id;
    tree->prev_structure_hash = tree->structure_hash;
    tree->structure_hash = hash_nodes(tree->nodes, tree->count);

    bool structure_changed = (tree->structure_hash != tree->prev_structure_hash);
    bool focus_changed = (tree->focused_id != tree->prev_focused_id);
    ag_a11y_platform_commit(tree, structure_changed, focus_changed);
    return 0;
}

int32_t ag_a11y_poll_action(int64_t window_id, int32_t *node_id_out, int32_t *action_out)
{
    ag_a11y_platform_pump();
    if (window_id <= 0) return AG_INVALID;
    struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    if (!tree || tree->action_count == 0) {
        if (node_id_out) *node_id_out = 0;
        if (action_out) *action_out = AG_A11Y_ACTION_NONE;
        return 0;
    }
    struct ag_a11y_action_item item = tree->actions[0];
    if (tree->action_count > 1) {
        memmove(tree->actions, tree->actions + 1, (size_t)(tree->action_count - 1) * sizeof *tree->actions);
    }
    --tree->action_count;
    if (node_id_out) *node_id_out = item.node_id;
    if (action_out) *action_out = item.action;
    return 1;
}

int32_t ag_a11y_node_count(int64_t window_id)
{
    struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    return tree ? tree->count : 0;
}

int32_t ag_a11y_focused_node(int64_t window_id)
{
    struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    return tree ? tree->focused_id : 0;
}

const char *ag_a11y_backend_name(void)
{
    return ag_a11y_platform_name();
}
