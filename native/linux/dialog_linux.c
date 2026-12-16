#include "backend.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef AVOGUI_HAS_DBUS
#include <dbus/dbus.h>
#endif

static char *dialog_result_buf;
static size_t dialog_result_len;
static uint64_t portal_token_seq;

void ag_dialog_release(void)
{
    free(dialog_result_buf);
    dialog_result_buf = NULL;
    dialog_result_len = 0;
}

const char *ag_dialog_result(int64_t offset)
{
    if (offset < 0 || !dialog_result_buf || (uint64_t)offset >= dialog_result_len) return NULL;
    return dialog_result_buf + offset;
}

static int store_result_paths(char *packed, size_t len, int32_t count)
{
    ag_dialog_release();
    if (count <= 0 || !packed || len == 0) {
        free(packed);
        return 0;
    }
    dialog_result_buf = packed;
    dialog_result_len = len;
    return count;
}

static bool append_packed_path(char **buf, size_t *len, const char *path)
{
    if (!path || !*path) return true;
    size_t n = strlen(path);
    if (n > SIZE_MAX - *len - 1) return false;
    char *grown = realloc(*buf, *len + n + 1);
    if (!grown) return false;
    memcpy(grown + *len, path, n + 1);
    *buf = grown;
    *len += n + 1;
    return true;
}

static void export_parent_handle(int64_t parent_id, char *out, size_t cap)
{
    out[0] = '\0';
    if (parent_id <= 0) return;
    struct ag_window *w = ag_find_window(parent_id);
    const struct ag_backend *active = ag_active_backend();
    if (w && active && active->export_handle) {
        if (active->export_handle(w, out, cap) < 0) out[0] = '\0';
    }
}

#ifdef AVOGUI_HAS_DBUS
static bool append_dict_string(DBusMessageIter *dict, const char *key, const char *val)
{
    DBusMessageIter entry, variant;
    if (!dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) return false;
    if (!dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key)) return false;
    if (!dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant)) return false;
    if (!dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &val)) return false;
    if (!dbus_message_iter_close_container(&entry, &variant)) return false;
    return dbus_message_iter_close_container(dict, &entry) != 0;
}

static bool append_dict_bool(DBusMessageIter *dict, const char *key, bool val)
{
    dbus_bool_t b = val ? TRUE : FALSE;
    DBusMessageIter entry, variant;
    if (!dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) return false;
    if (!dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key)) return false;
    if (!dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &variant)) return false;
    if (!dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &b)) return false;
    if (!dbus_message_iter_close_container(&entry, &variant)) return false;
    return dbus_message_iter_close_container(dict, &entry) != 0;
}

static bool append_dict_byte_path(DBusMessageIter *dict, const char *key, const char *path)
{
    DBusMessageIter entry, variant, arr;
    if (!dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) return false;
    if (!dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key)) return false;
    if (!dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "ay", &variant)) return false;
    if (!dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "y", &arr)) return false;
    size_t len = strlen(path) + 1; /* Portal expects NUL-terminated path bytes. */
    const unsigned char *bytes = (const unsigned char *)path;
    if (!dbus_message_iter_append_fixed_array(&arr, DBUS_TYPE_BYTE, &bytes, (int)len)) return false;
    if (!dbus_message_iter_close_container(&variant, &arr)) return false;
    if (!dbus_message_iter_close_container(&entry, &variant)) return false;
    return dbus_message_iter_close_container(dict, &entry) != 0;
}

static bool append_dict_filters(DBusMessageIter *dict, const char *packed, int64_t packed_len)
{
    if (!packed || packed_len <= 0) return true;
    const char *key = "filters";
    DBusMessageIter entry, variant, filters_arr;
    if (!dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry)) return false;
    if (!dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key)) return false;
    if (!dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(sa(us))", &variant)) return false;
    if (!dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "(sa(us))", &filters_arr)) return false;

    size_t pos = 0, limit = (size_t)packed_len;
    while (pos < limit) {
        const char *name = packed + pos;
        size_t nlen = strnlen(name, limit - pos);
        pos += nlen + 1;
        if (pos > limit) break;
        DBusMessageIter filter_struct, patterns_arr;
        if (!dbus_message_iter_open_container(&filters_arr, DBUS_TYPE_STRUCT, NULL, &filter_struct)) return false;
        if (!dbus_message_iter_append_basic(&filter_struct, DBUS_TYPE_STRING, &name)) return false;
        if (!dbus_message_iter_open_container(&filter_struct, DBUS_TYPE_ARRAY, "(us)", &patterns_arr)) return false;
        while (pos < limit && packed[pos] != '\0') {
            const char *ext = packed + pos;
            size_t elen = strnlen(ext, limit - pos);
            pos += elen + 1;
            char glob[256];
            if (elen > 0 && elen < sizeof(glob) - 3) {
                snprintf(glob, sizeof glob, "*.%s", ext);
                const char *pat = glob;
                dbus_uint32_t kind = 0; /* 0 = glob pattern */
                DBusMessageIter rule_struct;
                if (!dbus_message_iter_open_container(&patterns_arr, DBUS_TYPE_STRUCT, NULL, &rule_struct)) return false;
                if (!dbus_message_iter_append_basic(&rule_struct, DBUS_TYPE_UINT32, &kind)) return false;
                if (!dbus_message_iter_append_basic(&rule_struct, DBUS_TYPE_STRING, &pat)) return false;
                if (!dbus_message_iter_close_container(&patterns_arr, &rule_struct)) return false;
            }
        }
        if (pos < limit && packed[pos] == '\0') ++pos;
        if (!dbus_message_iter_close_container(&filter_struct, &patterns_arr)) return false;
        if (!dbus_message_iter_close_container(&filters_arr, &filter_struct)) return false;
    }

    if (!dbus_message_iter_close_container(&variant, &filters_arr)) return false;
    if (!dbus_message_iter_close_container(&entry, &variant)) return false;
    return dbus_message_iter_close_container(dict, &entry) != 0;
}

static int portal_file_dialog(bool is_save, int64_t parent_id, const char *title,
                              const char *initial_dir, const char *suggested_name,
                              const char *filters_packed, int64_t filters_len,
                              bool multiple, bool directories)
{
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        if (conn) { dbus_connection_close(conn); dbus_connection_unref(conn); }
        return AG_UNAVAILABLE;
    }
    const char *unique = dbus_bus_get_unique_name(conn);
    if (!unique || unique[0] != ':') {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        return AG_UNAVAILABLE;
    }
    char sender_sanitized[128];
    size_t si = 0;
    for (const char *p = unique + 1; *p && si + 1 < sizeof(sender_sanitized); ++p) {
        sender_sanitized[si++] = (*p == '.') ? '_' : *p;
    }
    sender_sanitized[si] = '\0';

    char token[64];
    snprintf(token, sizeof token, "avogui_%ld_%llu", (long)getpid(), (unsigned long long)++portal_token_seq);
    char expected_path[320];
    snprintf(expected_path, sizeof expected_path, "/org/freedesktop/portal/desktop/request/%s/%s",
             sender_sanitized, token);

    char match_rule[448];
    snprintf(match_rule, sizeof match_rule,
             "type='signal',sender='org.freedesktop.portal.Desktop',"
             "interface='org.freedesktop.portal.Request',member='Response',path='%s'",
             expected_path);
    dbus_bus_add_match(conn, match_rule, &err);
    if (dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        return AG_UNAVAILABLE;
    }

    DBusMessage *msg = dbus_message_new_method_call(
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.FileChooser",
        is_save ? "SaveFile" : "OpenFile");
    if (!msg) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        return AG_UNAVAILABLE;
    }

    char parent_handle[256];
    export_parent_handle(parent_id, parent_handle, sizeof parent_handle);
    const char *parent_arg = parent_handle;
    const char *title_arg = (title && *title) ? title : (is_save ? "Save File" : "Open File");

    DBusMessageIter args, dict;
    dbus_message_iter_init_append(msg, &args);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &parent_arg);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &title_arg);
    bool ok = dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &dict) != 0;
    ok = ok && append_dict_string(&dict, "handle_token", token);
    if (parent_id > 0) ok = ok && append_dict_bool(&dict, "modal", true);
    if (!is_save) {
        ok = ok && append_dict_bool(&dict, "multiple", multiple);
        ok = ok && append_dict_bool(&dict, "directory", directories);
    } else if (suggested_name && *suggested_name) {
        ok = ok && append_dict_string(&dict, "current_name", suggested_name);
    }
    if (initial_dir && *initial_dir) {
        ok = ok && append_dict_byte_path(&dict, "current_folder", initial_dir);
    }
    if (filters_packed && filters_len > 0) {
        ok = ok && append_dict_filters(&dict, filters_packed, filters_len);
    }
    ok = ok && dbus_message_iter_close_container(&args, &dict) != 0;
    if (!ok) {
        dbus_message_unref(msg);
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        return AG_INVALID;
    }

    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 5000, &err);
    dbus_message_unref(msg);
    if (!reply || dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        if (reply) dbus_message_unref(reply);
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        return AG_UNAVAILABLE;
    }
    const char *req_path = NULL;
    char actual_path[320];
    if (dbus_message_get_args(reply, &err, DBUS_TYPE_OBJECT_PATH, &req_path, DBUS_TYPE_INVALID) && req_path) {
        snprintf(actual_path, sizeof actual_path, "%s", req_path);
    } else {
        dbus_error_free(&err);
        snprintf(actual_path, sizeof actual_path, "%s", expected_path);
    }
    dbus_message_unref(reply);

    int rc = 0;
    for (;;) {
        if (!dbus_connection_read_write(conn, 250)) {
            rc = AG_IO;
            break;
        }
        DBusMessage *incoming = dbus_connection_pop_message(conn);
        if (!incoming) continue;
        bool matched = dbus_message_is_signal(incoming, "org.freedesktop.portal.Request", "Response") &&
                       dbus_message_get_path(incoming) &&
                       strcmp(dbus_message_get_path(incoming), actual_path) == 0;
        if (!matched) {
            dbus_message_unref(incoming);
            continue;
        }
        DBusMessageIter iter;
        dbus_uint32_t response_code = 2;
        if (dbus_message_iter_init(incoming, &iter) &&
            dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_UINT32) {
            dbus_message_iter_get_basic(&iter, &response_code);
        }
        if (response_code == 0 && dbus_message_iter_next(&iter) &&
            dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_ARRAY) {
            char *packed = NULL;
            size_t packed_len = 0;
            int32_t count = 0;
            DBusMessageIter dict_iter;
            dbus_message_iter_recurse(&iter, &dict_iter);
            while (dbus_message_iter_get_arg_type(&dict_iter) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter kv, var;
                dbus_message_iter_recurse(&dict_iter, &kv);
                const char *k = NULL;
                dbus_message_iter_get_basic(&kv, &k);
                if (k && strcmp(k, "uris") == 0 && dbus_message_iter_next(&kv) &&
                    dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                    dbus_message_iter_recurse(&kv, &var);
                    if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                        DBusMessageIter uris;
                        dbus_message_iter_recurse(&var, &uris);
                        while (dbus_message_iter_get_arg_type(&uris) == DBUS_TYPE_STRING) {
                            const char *uri = NULL;
                            dbus_message_iter_get_basic(&uris, &uri);
                            if (uri) {
                                char *decoded = ag_linux_decode_file_uri(uri, strlen(uri));
                                const char *path = decoded ? decoded : uri;
                                if (append_packed_path(&packed, &packed_len, path)) ++count;
                                free(decoded);
                            }
                            dbus_message_iter_next(&uris);
                        }
                    }
                }
                dbus_message_iter_next(&dict_iter);
            }
            rc = store_result_paths(packed, packed_len, count);
        } else {
            rc = 0; /* Cancelled or closed. */
        }
        dbus_message_unref(incoming);
        break;
    }

    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    return rc;
}
#endif

static bool executable_in_path(const char *name)
{
    const char *path = getenv("PATH");
    if (!path) return false;
    const char *p = path;
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t dir_len = colon ? (size_t)(colon - p) : strlen(p);
        if (dir_len > 0 && dir_len + strlen(name) + 2 < PATH_MAX) {
            char full[PATH_MAX];
            memcpy(full, p, dir_len);
            full[dir_len] = '/';
            strcpy(full + dir_len + 1, name);
            if (access(full, X_OK) == 0) return true;
        }
        if (!colon) break;
        p = colon + 1;
    }
    return false;
}

static int run_helper_process(char *const argv[], char **stdout_out, size_t *len_out)
{
    int pipefd[2];
    if (pipe(pipefd) < 0) return AG_IO;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return AG_IO;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pipefd[1]);
    char *buf = NULL;
    size_t len = 0, cap = 0;
    char tmp[1024];
    for (;;) {
        ssize_t n = read(pipefd[0], tmp, sizeof tmp);
        if (n > 0) {
            if (len + (size_t)n + 1 > cap) {
                size_t next = cap ? cap * 2 : 1024;
                while (next < len + (size_t)n + 1) next *= 2;
                char *grown = realloc(buf, next);
                if (!grown) { free(buf); close(pipefd[0]); waitpid(pid, NULL, 0); return AG_IO; }
                buf = grown;
                cap = next;
            }
            memcpy(buf + len, tmp, (size_t)n);
            len += (size_t)n;
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (buf) buf[len] = '\0';
    if (stdout_out) *stdout_out = buf;
    else free(buf);
    if (len_out) *len_out = len;
    if (!WIFEXITED(status)) return AG_IO;
    return WEXITSTATUS(status);
}

static int zenity_file_dialog(bool is_save, const char *title, const char *initial_dir,
                              const char *suggested_name, const char *filters_packed,
                              int64_t filters_len, bool multiple, bool directories)
{
    if (!executable_in_path("zenity")) return AG_UNAVAILABLE;
    char *argv[128];
    char *owned[64];
    int argc = 0, owned_count = 0;
    argv[argc++] = "zenity";
    argv[argc++] = "--file-selection";
    if (title && *title) {
        argv[argc++] = "--title";
        argv[argc++] = (char *)title;
    }
    if (is_save) {
        argv[argc++] = "--save";
        argv[argc++] = "--confirm-overwrite";
    } else {
        if (multiple) {
            argv[argc++] = "--multiple";
            argv[argc++] = "--separator=\n";
        }
        if (directories) argv[argc++] = "--directory";
    }
    if ((initial_dir && *initial_dir) || (is_save && suggested_name && *suggested_name)) {
        char combined[PATH_MAX];
        if (initial_dir && *initial_dir && is_save && suggested_name && *suggested_name) {
            snprintf(combined, sizeof combined, "%s/%s", initial_dir, suggested_name);
        } else if (initial_dir && *initial_dir) {
            snprintf(combined, sizeof combined, "%s/", initial_dir);
        } else {
            snprintf(combined, sizeof combined, "%s", suggested_name);
        }
        char *dup = strdup(combined);
        if (dup && owned_count < 64 && argc + 2 < 127) {
            owned[owned_count++] = dup;
            argv[argc++] = "--filename";
            argv[argc++] = dup;
        } else {
            free(dup);
        }
    }
    if (filters_packed && filters_len > 0) {
        size_t pos = 0, limit = (size_t)filters_len;
        while (pos < limit && owned_count < 64 && argc + 2 < 127) {
            const char *name = filters_packed + pos;
            size_t nlen = strnlen(name, limit - pos);
            pos += nlen + 1;
            if (pos > limit) break;
            char spec[512];
            int w = snprintf(spec, sizeof spec, "%s |", name);
            while (pos < limit && filters_packed[pos] != '\0') {
                const char *ext = filters_packed + pos;
                size_t elen = strnlen(ext, limit - pos);
                pos += elen + 1;
                if (w > 0 && (size_t)w + elen + 4 < sizeof spec) {
                    w += snprintf(spec + w, sizeof(spec) - (size_t)w, " *.%s", ext);
                }
            }
            if (pos < limit && filters_packed[pos] == '\0') ++pos;
            char *dup = strdup(spec);
            if (dup) {
                owned[owned_count++] = dup;
                argv[argc++] = "--file-filter";
                argv[argc++] = dup;
            }
        }
    }
    argv[argc] = NULL;

    char *out = NULL;
    size_t out_len = 0;
    int code = run_helper_process(argv, &out, &out_len);
    for (int i = 0; i < owned_count; ++i) free(owned[i]);
    if (code < 0 || code == 127) { free(out); return AG_UNAVAILABLE; }
    if (code != 0 || !out || out_len == 0) { free(out); return 0; }

    char *packed = NULL;
    size_t packed_len = 0;
    int32_t count = 0;
    size_t pos = 0;
    while (pos < out_len) {
        size_t end = pos;
        while (end < out_len && out[end] != '\n' && out[end] != '\r') ++end;
        if (end > pos) {
            out[end] = '\0';
            if (append_packed_path(&packed, &packed_len, out + pos)) ++count;
        }
        pos = end + 1;
        while (pos < out_len && (out[pos] == '\n' || out[pos] == '\r')) ++pos;
    }
    free(out);
    return store_result_paths(packed, packed_len, count);
}

int32_t ag_dialog_open_files(int64_t parent_id, const char *title, const char *initial_dir,
                             const char *filters_packed, int64_t filters_len,
                             int32_t multiple, int32_t directories)
{
    ag_dialog_release();
    if (parent_id < 0 || filters_len < 0) return AG_INVALID;
    if (parent_id > 0 && !ag_find_window(parent_id)) return AG_CLOSED;
#ifdef AVOGUI_HAS_DBUS
    int rc = portal_file_dialog(false, parent_id, title, initial_dir, NULL,
                                filters_packed, filters_len, multiple != 0, directories != 0);
    if (rc != AG_UNAVAILABLE) return rc;
#endif
    return zenity_file_dialog(false, title, initial_dir, NULL,
                              filters_packed, filters_len, multiple != 0, directories != 0);
}

int32_t ag_dialog_save_file(int64_t parent_id, const char *title, const char *initial_dir,
                            const char *suggested_name, const char *filters_packed,
                            int64_t filters_len)
{
    ag_dialog_release();
    if (parent_id < 0 || filters_len < 0) return AG_INVALID;
    if (parent_id > 0 && !ag_find_window(parent_id)) return AG_CLOSED;
#ifdef AVOGUI_HAS_DBUS
    int rc = portal_file_dialog(true, parent_id, title, initial_dir, suggested_name,
                                filters_packed, filters_len, false, false);
    if (rc != AG_UNAVAILABLE) return rc;
#endif
    return zenity_file_dialog(true, title, initial_dir, suggested_name,
                              filters_packed, filters_len, false, false);
}

int32_t ag_dialog_show_message(int64_t parent_id, const char *title, const char *message,
                               int32_t kind, int32_t buttons)
{
    if (parent_id < 0 || kind < AG_DIALOG_INFO || kind > AG_DIALOG_QUESTION ||
        buttons < AG_DIALOG_BTN_OK || buttons > AG_DIALOG_BTN_YES_NO) return AG_INVALID;
    if (parent_id > 0 && !ag_find_window(parent_id)) return AG_CLOSED;
    const char *t = (title && *title) ? title : "Avocet";
    const char *m = message ? message : "";

    if (executable_in_path("zenity")) {
        char *argv[16];
        int argc = 0;
        argv[argc++] = "zenity";
        if (buttons == AG_DIALOG_BTN_YES_NO) {
            argv[argc++] = "--question";
            argv[argc++] = "--ok-label=Yes";
            argv[argc++] = "--cancel-label=No";
        } else if (buttons == AG_DIALOG_BTN_OK_CANCEL) {
            argv[argc++] = "--question";
            argv[argc++] = "--ok-label=OK";
            argv[argc++] = "--cancel-label=Cancel";
        } else {
            switch (kind) {
            case AG_DIALOG_WARNING: argv[argc++] = "--warning"; break;
            case AG_DIALOG_ERROR: argv[argc++] = "--error"; break;
            case AG_DIALOG_QUESTION: argv[argc++] = "--question"; break;
            default: argv[argc++] = "--info"; break;
            }
        }
        argv[argc++] = "--no-markup";
        argv[argc++] = "--title";
        argv[argc++] = (char *)t;
        argv[argc++] = "--text";
        argv[argc++] = (char *)m;
        argv[argc] = NULL;
        int code = run_helper_process(argv, NULL, NULL);
        if (code < 0 || code == 127) return AG_UNAVAILABLE;
        if (buttons == AG_DIALOG_BTN_YES_NO) return code == 0 ? AG_DIALOG_YES : AG_DIALOG_NO;
        if (buttons == AG_DIALOG_BTN_OK_CANCEL) return code == 0 ? AG_DIALOG_OK : AG_DIALOG_CANCEL;
        return code == 0 ? AG_DIALOG_OK : AG_DIALOG_CANCEL;
    }

    if (executable_in_path("kdialog")) {
        char *argv[12];
        int argc = 0;
        argv[argc++] = "kdialog";
        argv[argc++] = "--title";
        argv[argc++] = (char *)t;
        if (buttons == AG_DIALOG_BTN_YES_NO) {
            argv[argc++] = "--yesno";
        } else if (buttons == AG_DIALOG_BTN_OK_CANCEL) {
            argv[argc++] = "--warningcontinuecancel";
        } else if (kind == AG_DIALOG_ERROR) {
            argv[argc++] = "--error";
        } else if (kind == AG_DIALOG_WARNING) {
            argv[argc++] = "--sorry";
        } else {
            argv[argc++] = "--msgbox";
        }
        argv[argc++] = (char *)m;
        argv[argc] = NULL;
        int code = run_helper_process(argv, NULL, NULL);
        if (code < 0 || code == 127) return AG_UNAVAILABLE;
        if (buttons == AG_DIALOG_BTN_YES_NO) return code == 0 ? AG_DIALOG_YES : AG_DIALOG_NO;
        if (buttons == AG_DIALOG_BTN_OK_CANCEL) return code == 0 ? AG_DIALOG_OK : AG_DIALOG_CANCEL;
        return code == 0 ? AG_DIALOG_OK : AG_DIALOG_CANCEL;
    }

    return AG_UNAVAILABLE;
}
