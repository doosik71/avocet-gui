#include "a11y.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef AVOGUI_HAS_DBUS
#include <dbus/dbus.h>

/* AT-SPI2 Role enum values matching atspi-constants.h (AtspiRole). */
static dbus_uint32_t atspi_role(int32_t role)
{
    switch (role) {
    case AG_A11Y_ROLE_WINDOW: return 22;      /* ATSPI_ROLE_FRAME */
    case AG_A11Y_ROLE_PANEL: return 38;       /* ATSPI_ROLE_PANEL */
    case AG_A11Y_ROLE_TEXT: return 28;        /* ATSPI_ROLE_LABEL */
    case AG_A11Y_ROLE_IMAGE: return 26;       /* ATSPI_ROLE_IMAGE */
    case AG_A11Y_ROLE_BUTTON: return 43;      /* ATSPI_ROLE_PUSH_BUTTON */
    case AG_A11Y_ROLE_CHECKBOX: return 7;     /* ATSPI_ROLE_CHECK_BOX */
    case AG_A11Y_ROLE_RADIO: return 44;       /* ATSPI_ROLE_RADIO_BUTTON */
    case AG_A11Y_ROLE_TEXT_INPUT: return 61;  /* ATSPI_ROLE_TEXT */
    case AG_A11Y_ROLE_PROGRESS: return 42;    /* ATSPI_ROLE_PROGRESS_BAR */
    case AG_A11Y_ROLE_SEPARATOR: return 50;   /* ATSPI_ROLE_SEPARATOR */
    case AG_A11Y_ROLE_TAB_LIST: return 37;    /* ATSPI_ROLE_PAGE_TAB_LIST */
    case AG_A11Y_ROLE_TAB: return 36;         /* ATSPI_ROLE_PAGE_TAB */
    case AG_A11Y_ROLE_TREE: return 65;        /* ATSPI_ROLE_TREE */
    case AG_A11Y_ROLE_TREE_ITEM: return 88;   /* ATSPI_ROLE_TREE_ITEM */
    case AG_A11Y_ROLE_MENU_BAR: return 33;    /* ATSPI_ROLE_MENU_BAR */
    case AG_A11Y_ROLE_MENU: return 32;        /* ATSPI_ROLE_MENU */
    case AG_A11Y_ROLE_MENU_ITEM: return 34;   /* ATSPI_ROLE_MENU_ITEM */
    case AG_A11Y_ROLE_DIALOG: return 16;      /* ATSPI_ROLE_DIALOG */
    case AG_A11Y_ROLE_TOOLTIP: return 64;     /* ATSPI_ROLE_TOOL_TIP */
    case AG_A11Y_ROLE_ALERT: return 2;        /* ATSPI_ROLE_ALERT */
    case AG_A11Y_ROLE_LIST: return 30;        /* ATSPI_ROLE_LIST */
    case AG_A11Y_ROLE_LIST_ITEM: return 31;   /* ATSPI_ROLE_LIST_ITEM */
    case AG_A11Y_ROLE_TABLE: return 55;       /* ATSPI_ROLE_TABLE */
    case AG_A11Y_ROLE_CANVAS: return 6;       /* ATSPI_ROLE_CANVAS */
    case AG_A11Y_ROLE_SCROLL_AREA: return 48; /* ATSPI_ROLE_SCROLL_PANE */
    default: return 111;                      /* ATSPI_ROLE_GROUPING */
    }
}

static const char *atspi_role_name(int32_t role)
{
    switch (role) {
    case AG_A11Y_ROLE_WINDOW: return "frame";
    case AG_A11Y_ROLE_PANEL: return "panel";
    case AG_A11Y_ROLE_TEXT: return "label";
    case AG_A11Y_ROLE_IMAGE: return "image";
    case AG_A11Y_ROLE_BUTTON: return "push button";
    case AG_A11Y_ROLE_CHECKBOX: return "check box";
    case AG_A11Y_ROLE_RADIO: return "radio button";
    case AG_A11Y_ROLE_TEXT_INPUT: return "text";
    case AG_A11Y_ROLE_PROGRESS: return "progress bar";
    case AG_A11Y_ROLE_SEPARATOR: return "separator";
    case AG_A11Y_ROLE_TAB_LIST: return "page tab list";
    case AG_A11Y_ROLE_TAB: return "page tab";
    case AG_A11Y_ROLE_TREE: return "tree";
    case AG_A11Y_ROLE_TREE_ITEM: return "tree item";
    case AG_A11Y_ROLE_MENU_BAR: return "menu bar";
    case AG_A11Y_ROLE_MENU: return "menu";
    case AG_A11Y_ROLE_MENU_ITEM: return "menu item";
    case AG_A11Y_ROLE_DIALOG: return "dialog";
    case AG_A11Y_ROLE_TOOLTIP: return "tool tip";
    case AG_A11Y_ROLE_ALERT: return "alert";
    case AG_A11Y_ROLE_LIST: return "list";
    case AG_A11Y_ROLE_LIST_ITEM: return "list item";
    case AG_A11Y_ROLE_TABLE: return "table";
    case AG_A11Y_ROLE_CANVAS: return "canvas";
    case AG_A11Y_ROLE_SCROLL_AREA: return "scroll pane";
    default: return "grouping";
    }
}

/* AT-SPI2 StateType bit positions matching atspi-constants.h. */
static void set_state_bit(dbus_uint32_t bits[2], int bit)
{
    if (bit >= 0 && bit < 32) bits[0] |= (1u << bit);
    else if (bit >= 32 && bit < 64) bits[1] |= (1u << (bit - 32));
}

static void atspi_state_bits(uint32_t st, dbus_uint32_t bits[2])
{
    bits[0] = bits[1] = 0;
    set_state_bit(bits, 28); /* VISIBLE */
    set_state_bit(bits, 25); /* SHOWING */
    if (st & AG_A11Y_STATE_ENABLED) {
        set_state_bit(bits, 7);  /* ENABLED */
        set_state_bit(bits, 24); /* SENSITIVE */
    }
    if (st & AG_A11Y_STATE_FOCUSABLE) set_state_bit(bits, 10); /* FOCUSABLE */
    if (st & AG_A11Y_STATE_FOCUSED) set_state_bit(bits, 11);   /* FOCUSED */
    if (st & AG_A11Y_STATE_SELECTED) set_state_bit(bits, 23);  /* SELECTED */
    if (st & AG_A11Y_STATE_CHECKABLE) set_state_bit(bits, 39); /* CHECKABLE */
    if (st & AG_A11Y_STATE_CHECKED) set_state_bit(bits, 4);    /* CHECKED */
    if (st & AG_A11Y_STATE_EXPANDABLE) set_state_bit(bits, 8); /* EXPANDABLE */
    if (st & AG_A11Y_STATE_EXPANDED) set_state_bit(bits, 9);   /* EXPANDED */
    if (st & AG_A11Y_STATE_MODAL) set_state_bit(bits, 15);     /* MODAL */
    if (st & AG_A11Y_STATE_MULTILINE) set_state_bit(bits, 16); /* MULTI_LINE */
    else if (!(st & AG_A11Y_STATE_READONLY)) set_state_bit(bits, 26); /* SINGLE_LINE */
    if (!(st & AG_A11Y_STATE_READONLY)) set_state_bit(bits, 6); /* EDITABLE */
}

static DBusConnection *atspi_conn;
static bool atspi_attempted;
static bool atspi_connected;
static char atspi_bus_name[128];
static char registry_bus_name[128];
static char registry_root_path[128];
static dbus_int32_t atspi_app_id;

static const char *ROOT_PATH = "/org/a11y/atspi/accessible/root";

static void node_object_path(int64_t window_id, int32_t node_id, char *out, size_t cap)
{
    if (window_id <= 0) {
        snprintf(out, cap, "%s", ROOT_PATH);
    } else if (node_id <= 0) {
        snprintf(out, cap, "/org/a11y/atspi/accessible/w%lld", (long long)window_id);
    } else {
        snprintf(out, cap, "/org/a11y/atspi/accessible/w%lld/n%d", (long long)window_id, node_id);
    }
}

static bool parse_object_path(const char *path, bool *is_root, int64_t *window_id, int32_t *node_id)
{
    *is_root = false;
    *window_id = 0;
    *node_id = 0;
    if (!path) return false;
    if (strcmp(path, ROOT_PATH) == 0) {
        *is_root = true;
        return true;
    }
    long long wid = 0;
    int nid = 0;
    if (sscanf(path, "/org/a11y/atspi/accessible/w%lld/n%d", &wid, &nid) == 2 && wid > 0 && nid > 0) {
        *window_id = (int64_t)wid;
        *node_id = (int32_t)nid;
        return true;
    }
    if (sscanf(path, "/org/a11y/atspi/accessible/w%lld", &wid) == 1 && wid > 0) {
        *window_id = (int64_t)wid;
        *node_id = 0;
        return true;
    }
    return false;
}

static void append_obj_ref(DBusMessageIter *iter, const char *bus, const char *path)
{
    DBusMessageIter st;
    dbus_message_iter_open_container(iter, DBUS_TYPE_STRUCT, NULL, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &bus);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_OBJECT_PATH, &path);
    dbus_message_iter_close_container(iter, &st);
}

static int32_t count_tree_children(const struct ag_a11y_tree *tree, int32_t parent_id)
{
    int32_t n = 0;
    for (int32_t i = 0; i < tree->count; ++i) {
        if (tree->nodes[i].parent_id == parent_id) ++n;
    }
    return n;
}

static const struct ag_a11y_node *nth_tree_child(const struct ag_a11y_tree *tree, int32_t parent_id, int32_t index)
{
    int32_t seen = 0;
    for (int32_t i = 0; i < tree->count; ++i) {
        if (tree->nodes[i].parent_id == parent_id) {
            if (seen == index) return &tree->nodes[i];
            ++seen;
        }
    }
    return NULL;
}

static bool node_is_actionable(int32_t role)
{
    return role == AG_A11Y_ROLE_BUTTON || role == AG_A11Y_ROLE_CHECKBOX ||
           role == AG_A11Y_ROLE_RADIO || role == AG_A11Y_ROLE_TAB ||
           role == AG_A11Y_ROLE_MENU_ITEM || role == AG_A11Y_ROLE_TREE_ITEM ||
           role == AG_A11Y_ROLE_LIST_ITEM;
}

static DBusHandlerResult handle_atspi_message(DBusConnection *conn, DBusMessage *msg, void *user_data)
{
    (void)user_data;
    if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    const char *path = dbus_message_get_path(msg);
    const char *iface = dbus_message_get_interface(msg);
    const char *member = dbus_message_get_member(msg);
    bool is_root = false;
    int64_t wid = 0;
    int32_t nid = 0;
    if (!parse_object_path(path, &is_root, &wid, &nid)) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    struct ag_a11y_tree *tree = is_root ? NULL : ag_a11y_find_tree(wid);
    const struct ag_a11y_node *node = (tree && nid > 0) ? ag_a11y_find_node(tree, nid) : NULL;
    if (!is_root && (!tree || (nid > 0 && !node))) {
        DBusMessage *err = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_OBJECT, "Accessible node not found");
        if (err) { dbus_connection_send(conn, err, NULL); dbus_message_unref(err); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    DBusMessage *reply = dbus_message_new_method_return(msg);
    if (!reply) return DBUS_HANDLER_RESULT_NEED_MEMORY;
    DBusMessageIter out;
    dbus_message_iter_init_append(reply, &out);

    /* org.freedesktop.DBus.Properties.Get */
    if (iface && strcmp(iface, "org.freedesktop.DBus.Properties") == 0 && member && strcmp(member, "Get") == 0) {
        const char *prop_iface = NULL, *prop_name = NULL;
        DBusError derr;
        dbus_error_init(&derr);
        if (!dbus_message_get_args(msg, &derr, DBUS_TYPE_STRING, &prop_iface, DBUS_TYPE_STRING, &prop_name, DBUS_TYPE_INVALID)) {
            dbus_error_free(&derr);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        DBusMessageIter var;
        if (strcmp(prop_iface, "org.a11y.atspi.Accessible") == 0) {
            if (strcmp(prop_name, "Name") == 0) {
                const char *val = is_root ? "Avocet GUI" : (node ? node->name : tree->title);
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
                dbus_message_iter_close_container(&out, &var);
            } else if (strcmp(prop_name, "Description") == 0) {
                const char *val = (node && node->value) ? node->value : "";
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
                dbus_message_iter_close_container(&out, &var);
            } else if (strcmp(prop_name, "ChildCount") == 0) {
                dbus_int32_t count = 0;
                if (is_root) {
                    for (struct ag_a11y_tree *t = ag_a11y_trees(); t; t = t->next) ++count;
                } else if (!node) {
                    count = count_tree_children(tree, 0);
                } else {
                    count = count_tree_children(tree, node->id);
                }
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "i", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &count);
                dbus_message_iter_close_container(&out, &var);
            } else if (strcmp(prop_name, "Parent") == 0) {
                char ppath[128];
                const char *pbus = atspi_bus_name;
                if (is_root) {
                    pbus = registry_bus_name[0] ? registry_bus_name : "";
                    snprintf(ppath, sizeof ppath, "%s", registry_root_path[0] ? registry_root_path : "/org/a11y/atspi/null");
                } else if (!node) {
                    snprintf(ppath, sizeof ppath, "%s", ROOT_PATH);
                } else {
                    node_object_path(wid, node->parent_id, ppath, sizeof ppath);
                }
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "(so)", &var);
                append_obj_ref(&var, pbus, ppath);
                dbus_message_iter_close_container(&out, &var);
            } else {
                const char *empty = "";
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &empty);
                dbus_message_iter_close_container(&out, &var);
            }
        } else if (strcmp(prop_iface, "org.a11y.atspi.Application") == 0) {
            if (strcmp(prop_name, "ToolkitName") == 0) {
                const char *val = "Avocet GUI";
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
                dbus_message_iter_close_container(&out, &var);
            } else if (strcmp(prop_name, "Version") == 0) {
                const char *val = "0.1.7";
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
                dbus_message_iter_close_container(&out, &var);
            } else if (strcmp(prop_name, "Id") == 0) {
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "i", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &atspi_app_id);
                dbus_message_iter_close_container(&out, &var);
            } else {
                const char *empty = "";
                dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &empty);
                dbus_message_iter_close_container(&out, &var);
            }
        } else if (strcmp(prop_iface, "org.a11y.atspi.Action") == 0 && strcmp(prop_name, "NActions") == 0) {
            dbus_int32_t n = (node && node_is_actionable(node->role)) ? 1 : 0;
            dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "i", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &n);
            dbus_message_iter_close_container(&out, &var);
        } else if (strcmp(prop_iface, "org.a11y.atspi.Text") == 0 && strcmp(prop_name, "CharacterCount") == 0) {
            const char *txt = (node && node->value && *node->value) ? node->value : (node ? node->name : "");
            dbus_int32_t n = (dbus_int32_t)strlen(txt);
            dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "i", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &n);
            dbus_message_iter_close_container(&out, &var);
        } else {
            const char *empty = "";
            dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &empty);
            dbus_message_iter_close_container(&out, &var);
        }
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    /* org.a11y.atspi.Accessible */
    if (iface && strcmp(iface, "org.a11y.atspi.Accessible") == 0) {
        if (strcmp(member, "GetRole") == 0) {
            dbus_uint32_t r = is_root ? 75 /* APPLICATION */ : (node ? atspi_role(node->role) : atspi_role(AG_A11Y_ROLE_WINDOW));
            dbus_message_iter_append_basic(&out, DBUS_TYPE_UINT32, &r);
        } else if (strcmp(member, "GetRoleName") == 0) {
            const char *rn = is_root ? "application" : (node ? atspi_role_name(node->role) : "frame");
            dbus_message_iter_append_basic(&out, DBUS_TYPE_STRING, &rn);
        } else if (strcmp(member, "GetState") == 0) {
            dbus_uint32_t bits[2] = { 0, 0 };
            if (is_root) {
                set_state_bit(bits, 7);
            } else if (!node) {
                set_state_bit(bits, 7);
                set_state_bit(bits, 24);
                set_state_bit(bits, 25);
                set_state_bit(bits, 28);
                if (tree->active) set_state_bit(bits, 1); /* ACTIVE */
            } else {
                atspi_state_bits(node->state, bits);
            }
            DBusMessageIter arr;
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "u", &arr);
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_UINT32, &bits[0]);
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_UINT32, &bits[1]);
            dbus_message_iter_close_container(&out, &arr);
        } else if (strcmp(member, "GetChildAtIndex") == 0) {
            dbus_int32_t idx = 0;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_INT32, &idx, DBUS_TYPE_INVALID);
            char cpath[128] = "/org/a11y/atspi/null";
            const char *cbus = "";
            if (is_root) {
                dbus_int32_t i = 0;
                for (struct ag_a11y_tree *t = ag_a11y_trees(); t; t = t->next, ++i) {
                    if (i == idx) {
                        node_object_path(t->window_id, 0, cpath, sizeof cpath);
                        cbus = atspi_bus_name;
                        break;
                    }
                }
            } else {
                const struct ag_a11y_node *child = nth_tree_child(tree, node ? node->id : 0, idx);
                if (child) {
                    node_object_path(wid, child->id, cpath, sizeof cpath);
                    cbus = atspi_bus_name;
                }
            }
            append_obj_ref(&out, cbus, cpath);
        } else if (strcmp(member, "GetIndexInParent") == 0) {
            dbus_int32_t idx = -1;
            if (!is_root && !node) {
                dbus_int32_t i = 0;
                for (struct ag_a11y_tree *t = ag_a11y_trees(); t; t = t->next, ++i) {
                    if (t == tree) { idx = i; break; }
                }
            } else if (node) {
                dbus_int32_t seen = 0;
                for (int32_t i = 0; i < tree->count; ++i) {
                    if (tree->nodes[i].parent_id == node->parent_id) {
                        if (tree->nodes[i].id == node->id) { idx = seen; break; }
                        ++seen;
                    }
                }
            }
            dbus_message_iter_append_basic(&out, DBUS_TYPE_INT32, &idx);
        } else if (strcmp(member, "GetInterfaces") == 0) {
            DBusMessageIter arr;
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "s", &arr);
            const char *i_acc = "org.a11y.atspi.Accessible";
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &i_acc);
            if (is_root) {
                const char *i_app = "org.a11y.atspi.Application";
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &i_app);
            } else {
                const char *i_comp = "org.a11y.atspi.Component";
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &i_comp);
                if (node && node_is_actionable(node->role)) {
                    const char *i_act = "org.a11y.atspi.Action";
                    dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &i_act);
                }
                if (node && (node->role == AG_A11Y_ROLE_TEXT || node->role == AG_A11Y_ROLE_TEXT_INPUT)) {
                    const char *i_txt = "org.a11y.atspi.Text";
                    dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &i_txt);
                }
            }
            dbus_message_iter_close_container(&out, &arr);
        } else if (strcmp(member, "GetAttributes") == 0) {
            DBusMessageIter arr;
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{ss}", &arr);
            dbus_message_iter_close_container(&out, &arr);
        } else {
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    /* org.a11y.atspi.Component */
    if (iface && strcmp(iface, "org.a11y.atspi.Component") == 0 && !is_root) {
        dbus_int32_t rx = node ? (dbus_int32_t)node->x : 0;
        dbus_int32_t ry = node ? (dbus_int32_t)node->y : 0;
        dbus_int32_t rw = node ? (dbus_int32_t)node->w : 0;
        dbus_int32_t rh = node ? (dbus_int32_t)node->h : 0;
        if (!node) {
            struct ag_window *w = ag_find_window(wid);
            if (w) { rw = (dbus_int32_t)w->width; rh = (dbus_int32_t)w->height; }
        }
        if (strcmp(member, "GetExtents") == 0) {
            DBusMessageIter st;
            dbus_message_iter_open_container(&out, DBUS_TYPE_STRUCT, NULL, &st);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &rx);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &ry);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &rw);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &rh);
            dbus_message_iter_close_container(&out, &st);
        } else if (strcmp(member, "GrabFocus") == 0) {
            dbus_bool_t ok = FALSE;
            if (node && (node->state & AG_A11Y_STATE_FOCUSABLE)) {
                ag_a11y_enqueue_action(wid, node->id, AG_A11Y_ACTION_FOCUS);
                ok = TRUE;
            }
            dbus_message_iter_append_basic(&out, DBUS_TYPE_BOOLEAN, &ok);
        } else if (strcmp(member, "Contains") == 0) {
            dbus_int32_t px = 0, py = 0;
            dbus_uint32_t coord_type = 0;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_INT32, &px, DBUS_TYPE_INT32, &py,
                                  DBUS_TYPE_UINT32, &coord_type, DBUS_TYPE_INVALID);
            dbus_bool_t inside = (px >= rx && px <= rx + rw && py >= ry && py <= ry + rh) ? TRUE : FALSE;
            dbus_message_iter_append_basic(&out, DBUS_TYPE_BOOLEAN, &inside);
        } else if (strcmp(member, "GetAccessibleAtPoint") == 0) {
            dbus_int32_t px = 0, py = 0;
            dbus_uint32_t coord_type = 0;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_INT32, &px, DBUS_TYPE_INT32, &py,
                                  DBUS_TYPE_UINT32, &coord_type, DBUS_TYPE_INVALID);
            char cpath[128] = "/org/a11y/atspi/null";
            const char *cbus = "";
            for (int32_t i = tree->count - 1; i >= 0; --i) {
                const struct ag_a11y_node *cand = &tree->nodes[i];
                if (px >= (int32_t)cand->x && px <= (int32_t)(cand->x + cand->w) &&
                    py >= (int32_t)cand->y && py <= (int32_t)(cand->y + cand->h)) {
                    node_object_path(wid, cand->id, cpath, sizeof cpath);
                    cbus = atspi_bus_name;
                    break;
                }
            }
            append_obj_ref(&out, cbus, cpath);
        } else {
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    /* org.a11y.atspi.Action */
    if (iface && strcmp(iface, "org.a11y.atspi.Action") == 0 && node) {
        if (strcmp(member, "GetName") == 0) {
            const char *act = "click";
            dbus_message_iter_append_basic(&out, DBUS_TYPE_STRING, &act);
        } else if (strcmp(member, "GetDescription") == 0) {
            const char *desc = "Activate widget";
            dbus_message_iter_append_basic(&out, DBUS_TYPE_STRING, &desc);
        } else if (strcmp(member, "DoAction") == 0) {
            dbus_bool_t ok = FALSE;
            if ((node->state & AG_A11Y_STATE_ENABLED) && node_is_actionable(node->role)) {
                ag_a11y_enqueue_action(wid, node->id, AG_A11Y_ACTION_INVOKE);
                ok = TRUE;
            }
            dbus_message_iter_append_basic(&out, DBUS_TYPE_BOOLEAN, &ok);
        } else {
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    /* org.a11y.atspi.Text */
    if (iface && strcmp(iface, "org.a11y.atspi.Text") == 0 && node) {
        if (strcmp(member, "GetText") == 0) {
            dbus_int32_t start = 0, end = -1;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_INT32, &start, DBUS_TYPE_INT32, &end, DBUS_TYPE_INVALID);
            const char *src = (node->value && *node->value) ? node->value : (node->name ? node->name : "");
            size_t len = strlen(src);
            if (start < 0) start = 0;
            if (end < 0 || (size_t)end > len) end = (dbus_int32_t)len;
            if (start > end) start = end;
            size_t sub_len = (size_t)(end - start);
            char *slice = malloc(sub_len + 1);
            if (slice) {
                memcpy(slice, src + start, sub_len);
                slice[sub_len] = '\0';
                const char *res = slice;
                dbus_message_iter_append_basic(&out, DBUS_TYPE_STRING, &res);
                free(slice);
            } else {
                const char *empty = "";
                dbus_message_iter_append_basic(&out, DBUS_TYPE_STRING, &empty);
            }
            dbus_connection_send(conn, reply, NULL);
            dbus_message_unref(reply);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    }

    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static const DBusObjectPathVTable atspi_vtable = {
    .unregister_function = NULL,
    .message_function = handle_atspi_message
};

static void emit_atspi_signal(const char *path, const char *iface, const char *member,
                              const char *detail, dbus_int32_t d1, dbus_int32_t d2)
{
    if (!atspi_connected || !atspi_conn) return;
    DBusMessage *sig = dbus_message_new_signal(path, iface, member);
    if (!sig) return;
    DBusMessageIter iter, var, props;
    dbus_message_iter_init_append(sig, &iter);
    const char *det = detail ? detail : "";
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &det);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &d1);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &d2);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_VARIANT, "i", &var);
    dbus_int32_t zero = 0;
    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &zero);
    dbus_message_iter_close_container(&iter, &var);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &props);
    dbus_message_iter_close_container(&iter, &props);
    dbus_connection_send(atspi_conn, sig, NULL);
    dbus_message_unref(sig);
}

static bool connect_atspi(void)
{
    if (atspi_attempted) return atspi_connected;
    atspi_attempted = true;

    char addr_buf[512] = { 0 };
    const char *env_addr = getenv("AT_SPI_BUS_ADDRESS");
    if (env_addr && *env_addr) {
        snprintf(addr_buf, sizeof addr_buf, "%s", env_addr);
    } else {
        DBusError err;
        dbus_error_init(&err);
        DBusConnection *session = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
        if (session && !dbus_error_is_set(&err)) {
            DBusMessage *req = dbus_message_new_method_call(
                "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress");
            if (req) {
                DBusMessage *rep = dbus_connection_send_with_reply_and_block(session, req, 500, &err);
                dbus_message_unref(req);
                if (rep && !dbus_error_is_set(&err)) {
                    const char *addr = NULL;
                    if (dbus_message_get_args(rep, &err, DBUS_TYPE_STRING, &addr, DBUS_TYPE_INVALID) && addr && *addr) {
                        snprintf(addr_buf, sizeof addr_buf, "%s", addr);
                    }
                    dbus_message_unref(rep);
                }
            }
            dbus_connection_close(session);
            dbus_connection_unref(session);
        }
        dbus_error_free(&err);
    }
    if (!addr_buf[0]) return false;

    DBusError err;
    dbus_error_init(&err);
    atspi_conn = dbus_connection_open_private(addr_buf, &err);
    if (!atspi_conn || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        if (atspi_conn) { dbus_connection_close(atspi_conn); dbus_connection_unref(atspi_conn); atspi_conn = NULL; }
        return false;
    }
    if (!dbus_bus_register(atspi_conn, &err) || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        dbus_connection_close(atspi_conn);
        dbus_connection_unref(atspi_conn);
        atspi_conn = NULL;
        return false;
    }
    const char *unique = dbus_bus_get_unique_name(atspi_conn);
    if (!unique) {
        dbus_connection_close(atspi_conn);
        dbus_connection_unref(atspi_conn);
        atspi_conn = NULL;
        return false;
    }
    snprintf(atspi_bus_name, sizeof atspi_bus_name, "%s", unique);
    dbus_connection_register_fallback(atspi_conn, "/org/a11y/atspi/accessible", &atspi_vtable, NULL);

    /* Embed application root into the AT-SPI2 registry. */
    DBusMessage *embed = dbus_message_new_method_call(
        "org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root",
        "org.a11y.atspi.Socket", "Embed");
    if (embed) {
        DBusMessageIter args;
        dbus_message_iter_init_append(embed, &args);
        append_obj_ref(&args, atspi_bus_name, ROOT_PATH);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(atspi_conn, embed, 500, &err);
        dbus_message_unref(embed);
        if (rep && !dbus_error_is_set(&err)) {
            DBusMessageIter riter, st;
            if (dbus_message_iter_init(rep, &riter) && dbus_message_iter_get_arg_type(&riter) == DBUS_TYPE_STRUCT) {
                dbus_message_iter_recurse(&riter, &st);
                const char *rbus = NULL, *rpath = NULL;
                if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&st, &rbus);
                    if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_OBJECT_PATH) {
                        dbus_message_iter_get_basic(&st, &rpath);
                    }
                }
                if (rbus) snprintf(registry_bus_name, sizeof registry_bus_name, "%s", rbus);
                if (rpath) snprintf(registry_root_path, sizeof registry_root_path, "%s", rpath);
            }
            dbus_message_unref(rep);
        }
        dbus_error_free(&err);
    }
    atspi_connected = true;
    return true;
}

void ag_a11y_platform_window_opened(struct ag_a11y_tree *tree)
{
    if (!tree || !connect_atspi()) return;
    emit_atspi_signal(ROOT_PATH, "org.a11y.atspi.Event.Object", "ChildrenChanged", "add", 0, 0);
    dbus_connection_flush(atspi_conn);
}

void ag_a11y_platform_window_closed(int64_t window_id)
{
    (void)window_id;
    if (!atspi_connected) return;
    emit_atspi_signal(ROOT_PATH, "org.a11y.atspi.Event.Object", "ChildrenChanged", "remove", 0, 0);
    dbus_connection_flush(atspi_conn);
}

void ag_a11y_platform_window_focus(int64_t window_id, bool focused)
{
    if (!atspi_connected) return;
    char wpath[128];
    node_object_path(window_id, 0, wpath, sizeof wpath);
    emit_atspi_signal(wpath, "org.a11y.atspi.Event.Window", focused ? "Activate" : "Deactivate", "", 0, 0);
    dbus_connection_flush(atspi_conn);
}

void ag_a11y_platform_commit(struct ag_a11y_tree *tree, bool structure_changed, bool focus_changed)
{
    if (!tree || !connect_atspi()) return;
    char wpath[128];
    node_object_path(tree->window_id, 0, wpath, sizeof wpath);
    if (structure_changed) {
        emit_atspi_signal(wpath, "org.a11y.atspi.Event.Object", "ChildrenChanged", "add", 0, 0);
    }
    if (focus_changed) {
        if (tree->prev_focused_id > 0) {
            char prev_path[128];
            node_object_path(tree->window_id, tree->prev_focused_id, prev_path, sizeof prev_path);
            emit_atspi_signal(prev_path, "org.a11y.atspi.Event.Object", "StateChanged", "focused", 0, 0);
        }
        if (tree->focused_id > 0) {
            char cur_path[128];
            node_object_path(tree->window_id, tree->focused_id, cur_path, sizeof cur_path);
            emit_atspi_signal(cur_path, "org.a11y.atspi.Event.Object", "StateChanged", "focused", 1, 0);
        }
    }
    dbus_connection_flush(atspi_conn);
}

void ag_a11y_platform_pump(void)
{
    if (!atspi_connected || !atspi_conn) return;
    dbus_connection_read_write_dispatch(atspi_conn, 0);
}

const char *ag_a11y_platform_name(void)
{
    return connect_atspi() ? "at-spi2" : "at-spi2 (offline)";
}

#else

void ag_a11y_platform_window_opened(struct ag_a11y_tree *tree) { (void)tree; }
void ag_a11y_platform_window_closed(int64_t window_id) { (void)window_id; }
void ag_a11y_platform_window_focus(int64_t window_id, bool focused) { (void)window_id; (void)focused; }
void ag_a11y_platform_commit(struct ag_a11y_tree *tree, bool sc, bool fc) { (void)tree; (void)sc; (void)fc; }
void ag_a11y_platform_pump(void) {}
const char *ag_a11y_platform_name(void) { return "none"; }

#endif
