#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#define NOMINMAX
#include <windows.h>
#include <shobjidl.h>
#include <objbase.h>
#include <string>
#include <vector>
#include <cstdlib>
#include <cstring>

extern "C" {
#include "backend.h"
HWND ag_win32_hwnd(int64_t window_id);
}

namespace {

std::string g_dialog_result;

std::wstring to_wide(const char *utf8)
{
    if (!utf8 || !*utf8) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
    return out;
}

std::string to_utf8(const wchar_t *wide)
{
    if (!wide || !*wide) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), n, nullptr, nullptr);
    return out;
}

struct ComScope {
    bool initialized = false;
    ComScope()
    {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        initialized = SUCCEEDED(hr);
    }
    ~ComScope()
    {
        if (initialized) CoUninitialize();
    }
};

struct WideFilter {
    std::wstring name;
    std::wstring spec;
};

std::vector<WideFilter> unpack_filters(const char *packed, int64_t len)
{
    std::vector<WideFilter> out;
    if (!packed || len <= 0) return out;
    size_t pos = 0, limit = static_cast<size_t>(len);
    while (pos < limit) {
        const char *name = packed + pos;
        size_t nlen = strnlen(name, limit - pos);
        pos += nlen + 1;
        if (pos > limit) break;
        std::wstring spec;
        while (pos < limit && packed[pos] != '\0') {
            const char *ext = packed + pos;
            size_t elen = strnlen(ext, limit - pos);
            pos += elen + 1;
            if (elen > 0) {
                if (!spec.empty()) spec += L";";
                spec += L"*.";
                spec += to_wide(ext);
            }
        }
        if (pos < limit && packed[pos] == '\0') ++pos;
        if (!spec.empty()) {
            out.push_back(WideFilter{ to_wide(name), spec });
        }
    }
    return out;
}

void apply_filters(IFileDialog *dlg, const char *packed, int64_t len)
{
    auto filters = unpack_filters(packed, len);
    if (filters.empty()) return;
    std::vector<COMDLG_FILTERSPEC> specs;
    specs.reserve(filters.size());
    for (const auto &f : filters) {
        specs.push_back(COMDLG_FILTERSPEC{ f.name.c_str(), f.spec.c_str() });
    }
    dlg->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
}

void apply_initial_dir(IFileDialog *dlg, const char *dir)
{
    if (!dir || !*dir) return;
    std::wstring wdir = to_wide(dir);
    IShellItem *folder = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(wdir.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
        dlg->SetFolder(folder);
        folder->Release();
    }
}

} // namespace

extern "C" {

void ag_dialog_release(void)
{
    g_dialog_result.clear();
    g_dialog_result.shrink_to_fit();
}

const char *ag_dialog_result(int64_t offset)
{
    if (offset < 0 || static_cast<size_t>(offset) >= g_dialog_result.size()) return nullptr;
    return g_dialog_result.data() + offset;
}

int32_t ag_dialog_open_files(int64_t parent_id, const char *title, const char *initial_dir,
                             const char *filters_packed, int64_t filters_len,
                             int32_t multiple, int32_t directories)
{
    ag_dialog_release();
    if (parent_id < 0 || filters_len < 0) return AG_INVALID;
    HWND owner = nullptr;
    if (parent_id > 0) {
        owner = ag_win32_hwnd(parent_id);
        if (!owner) return AG_CLOSED;
    }
    ComScope com;
    IFileOpenDialog *dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) return AG_UNAVAILABLE;

    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        opts |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
        if (directories) opts |= FOS_PICKFOLDERS;
        else opts |= FOS_FILEMUSTEXIST;
        if (multiple) opts |= FOS_ALLOWMULTISELECT;
        dlg->SetOptions(opts);
    }
    if (title && *title) dlg->SetTitle(to_wide(title).c_str());
    apply_initial_dir(dlg, initial_dir);
    if (!directories) apply_filters(dlg, filters_packed, filters_len);

    hr = dlg->Show(owner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        dlg->Release();
        return 0;
    }
    if (FAILED(hr)) {
        dlg->Release();
        return AG_IO;
    }

    IShellItemArray *items = nullptr;
    hr = dlg->GetResults(&items);
    int32_t count = 0;
    if (SUCCEEDED(hr) && items) {
        DWORD total = 0;
        items->GetCount(&total);
        for (DWORD i = 0; i < total; ++i) {
            IShellItem *item = nullptr;
            if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    std::string utf8 = to_utf8(path);
                    CoTaskMemFree(path);
                    if (!utf8.empty()) {
                        g_dialog_result.append(utf8);
                        g_dialog_result.push_back('\0');
                        ++count;
                    }
                }
                item->Release();
            }
        }
        items->Release();
    }
    dlg->Release();
    return count;
}

int32_t ag_dialog_save_file(int64_t parent_id, const char *title, const char *initial_dir,
                            const char *suggested_name, const char *filters_packed,
                            int64_t filters_len)
{
    ag_dialog_release();
    if (parent_id < 0 || filters_len < 0) return AG_INVALID;
    HWND owner = nullptr;
    if (parent_id > 0) {
        owner = ag_win32_hwnd(parent_id);
        if (!owner) return AG_CLOSED;
    }
    ComScope com;
    IFileSaveDialog *dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) return AG_UNAVAILABLE;

    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        opts |= FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST;
        dlg->SetOptions(opts);
    }
    if (title && *title) dlg->SetTitle(to_wide(title).c_str());
    if (suggested_name && *suggested_name) dlg->SetFileName(to_wide(suggested_name).c_str());
    apply_initial_dir(dlg, initial_dir);
    apply_filters(dlg, filters_packed, filters_len);

    hr = dlg->Show(owner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        dlg->Release();
        return 0;
    }
    if (FAILED(hr)) {
        dlg->Release();
        return AG_IO;
    }

    IShellItem *item = nullptr;
    int32_t count = 0;
    if (SUCCEEDED(dlg->GetResult(&item)) && item) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
            std::string utf8 = to_utf8(path);
            CoTaskMemFree(path);
            if (!utf8.empty()) {
                g_dialog_result.append(utf8);
                g_dialog_result.push_back('\0');
                count = 1;
            }
        }
        item->Release();
    }
    dlg->Release();
    return count;
}

int32_t ag_dialog_show_message(int64_t parent_id, const char *title, const char *message,
                               int32_t kind, int32_t buttons)
{
    if (parent_id < 0 || kind < AG_DIALOG_INFO || kind > AG_DIALOG_QUESTION ||
        buttons < AG_DIALOG_BTN_OK || buttons > AG_DIALOG_BTN_YES_NO) return AG_INVALID;
    HWND owner = nullptr;
    if (parent_id > 0) {
        owner = ag_win32_hwnd(parent_id);
        if (!owner) return AG_CLOSED;
    }
    UINT flags = 0;
    switch (kind) {
    case AG_DIALOG_WARNING: flags |= MB_ICONWARNING; break;
    case AG_DIALOG_ERROR: flags |= MB_ICONERROR; break;
    case AG_DIALOG_QUESTION: flags |= MB_ICONQUESTION; break;
    default: flags |= MB_ICONINFORMATION; break;
    }
    switch (buttons) {
    case AG_DIALOG_BTN_OK_CANCEL: flags |= MB_OKCANCEL; break;
    case AG_DIALOG_BTN_YES_NO: flags |= MB_YESNO; break;
    default: flags |= MB_OK; break;
    }
    std::wstring wtitle = to_wide((title && *title) ? title : "Avocet");
    std::wstring wmsg = to_wide(message ? message : "");
    int res = MessageBoxW(owner, wmsg.c_str(), wtitle.c_str(), flags);
    switch (res) {
    case IDOK: return AG_DIALOG_OK;
    case IDYES: return AG_DIALOG_YES;
    case IDNO: return AG_DIALOG_NO;
    case IDCANCEL: return AG_DIALOG_CANCEL;
    default: return AG_IO;
    }
}

} // extern "C"
