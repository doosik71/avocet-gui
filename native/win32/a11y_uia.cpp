#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#define NOMINMAX
#include <windows.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <atomic>
#include <string>
#include <vector>

extern "C" {
#include "a11y.h"
HWND ag_win32_hwnd(int64_t window_id);
}

namespace {

std::wstring utf8_to_wide(const char *s)
{
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

CONTROLTYPEID uia_control_type(int32_t role)
{
    switch (role) {
    case AG_A11Y_ROLE_WINDOW: return UIA_WindowControlTypeId;
    case AG_A11Y_ROLE_PANEL: return UIA_PaneControlTypeId;
    case AG_A11Y_ROLE_TEXT: return UIA_TextControlTypeId;
    case AG_A11Y_ROLE_IMAGE: return UIA_ImageControlTypeId;
    case AG_A11Y_ROLE_BUTTON: return UIA_ButtonControlTypeId;
    case AG_A11Y_ROLE_CHECKBOX: return UIA_CheckBoxControlTypeId;
    case AG_A11Y_ROLE_RADIO: return UIA_RadioButtonControlTypeId;
    case AG_A11Y_ROLE_TEXT_INPUT: return UIA_EditControlTypeId;
    case AG_A11Y_ROLE_PROGRESS: return UIA_ProgressBarControlTypeId;
    case AG_A11Y_ROLE_SEPARATOR: return UIA_SeparatorControlTypeId;
    case AG_A11Y_ROLE_TAB_LIST: return UIA_TabControlTypeId;
    case AG_A11Y_ROLE_TAB: return UIA_TabItemControlTypeId;
    case AG_A11Y_ROLE_TREE: return UIA_TreeControlTypeId;
    case AG_A11Y_ROLE_TREE_ITEM: return UIA_TreeItemControlTypeId;
    case AG_A11Y_ROLE_MENU_BAR: return UIA_MenuBarControlTypeId;
    case AG_A11Y_ROLE_MENU: return UIA_MenuControlTypeId;
    case AG_A11Y_ROLE_MENU_ITEM: return UIA_MenuItemControlTypeId;
    case AG_A11Y_ROLE_DIALOG: return UIA_WindowControlTypeId;
    case AG_A11Y_ROLE_TOOLTIP: return UIA_ToolTipControlTypeId;
    case AG_A11Y_ROLE_ALERT: return UIA_StatusBarControlTypeId;
    case AG_A11Y_ROLE_LIST: return UIA_ListControlTypeId;
    case AG_A11Y_ROLE_LIST_ITEM: return UIA_ListItemControlTypeId;
    case AG_A11Y_ROLE_TABLE: return UIA_TableControlTypeId;
    case AG_A11Y_ROLE_CANVAS: return UIA_CustomControlTypeId;
    case AG_A11Y_ROLE_SCROLL_AREA: return UIA_PaneControlTypeId;
    default: return UIA_GroupControlTypeId;
    }
}

class AgUiaProvider;

AgUiaProvider *make_provider(int64_t window_id, int32_t node_id);

class AgUiaProvider final : public IRawElementProviderSimple,
                            public IRawElementProviderFragment,
                            public IRawElementProviderFragmentRoot,
                            public IInvokeProvider,
                            public IValueProvider,
                            public IToggleProvider,
                            public ISelectionItemProvider,
                            public IExpandCollapseProvider {
public:
    AgUiaProvider(int64_t window_id, int32_t node_id)
        : ref_count_(1), window_id_(window_id), node_id_(node_id) {}

    // IUnknown
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++ref_count_; }
    IFACEMETHODIMP_(ULONG) Release() override
    {
        ULONG c = --ref_count_;
        if (c == 0) delete this;
        return c;
    }
    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IRawElementProviderSimple) {
            *ppv = static_cast<IRawElementProviderSimple *>(this);
        } else if (riid == IID_IRawElementProviderFragment) {
            *ppv = static_cast<IRawElementProviderFragment *>(this);
        } else if (riid == IID_IRawElementProviderFragmentRoot && node_id_ == 0) {
            *ppv = static_cast<IRawElementProviderFragmentRoot *>(this);
        } else if (riid == IID_IInvokeProvider) {
            *ppv = static_cast<IInvokeProvider *>(this);
        } else if (riid == IID_IValueProvider) {
            *ppv = static_cast<IValueProvider *>(this);
        } else if (riid == IID_IToggleProvider) {
            *ppv = static_cast<IToggleProvider *>(this);
        } else if (riid == IID_ISelectionItemProvider) {
            *ppv = static_cast<ISelectionItemProvider *>(this);
        } else if (riid == IID_IExpandCollapseProvider) {
            *ppv = static_cast<IExpandCollapseProvider *>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions *ret) override
    {
        if (!ret) return E_POINTER;
        *ret = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }

    IFACEMETHODIMP GetPatternProvider(PATTERNID pattern_id, IUnknown **ret) override
    {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        const struct ag_a11y_node *node = lookup_node();
        if (!node) return S_OK;
        if (pattern_id == UIA_InvokePatternId &&
            (node->role == AG_A11Y_ROLE_BUTTON || node->role == AG_A11Y_ROLE_MENU_ITEM)) {
            *ret = static_cast<IInvokeProvider *>(this);
            AddRef();
        } else if (pattern_id == UIA_ValuePatternId &&
                   (node->role == AG_A11Y_ROLE_TEXT_INPUT || node->role == AG_A11Y_ROLE_PROGRESS)) {
            *ret = static_cast<IValueProvider *>(this);
            AddRef();
        } else if (pattern_id == UIA_TogglePatternId && (node->state & AG_A11Y_STATE_CHECKABLE)) {
            *ret = static_cast<IToggleProvider *>(this);
            AddRef();
        } else if (pattern_id == UIA_SelectionItemPatternId &&
                   (node->role == AG_A11Y_ROLE_TAB || node->role == AG_A11Y_ROLE_RADIO ||
                    node->role == AG_A11Y_ROLE_LIST_ITEM)) {
            *ret = static_cast<ISelectionItemProvider *>(this);
            AddRef();
        } else if (pattern_id == UIA_ExpandCollapsePatternId && (node->state & AG_A11Y_STATE_EXPANDABLE)) {
            *ret = static_cast<IExpandCollapseProvider *>(this);
            AddRef();
        }
        return S_OK;
    }

    IFACEMETHODIMP GetPropertyValue(PROPERTYID prop_id, VARIANT *ret) override
    {
        if (!ret) return E_POINTER;
        VariantInit(ret);
        const struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id_);
        const struct ag_a11y_node *node = (tree && node_id_ > 0) ? ag_a11y_find_node(tree, node_id_) : nullptr;
        if (prop_id == UIA_ControlTypePropertyId) {
            ret->vt = VT_I4;
            ret->lVal = node ? uia_control_type(node->role) : UIA_WindowControlTypeId;
        } else if (prop_id == UIA_NamePropertyId) {
            const char *name = node ? node->name : (tree && tree->title ? tree->title : "Avocet");
            std::wstring w = utf8_to_wide(name);
            ret->vt = VT_BSTR;
            ret->bstrVal = SysAllocString(w.c_str());
        } else if (prop_id == UIA_IsEnabledPropertyId) {
            ret->vt = VT_BOOL;
            ret->boolVal = (!node || (node->state & AG_A11Y_STATE_ENABLED)) ? VARIANT_TRUE : VARIANT_FALSE;
        } else if (prop_id == UIA_IsKeyboardFocusablePropertyId) {
            ret->vt = VT_BOOL;
            ret->boolVal = (node && (node->state & AG_A11Y_STATE_FOCUSABLE)) ? VARIANT_TRUE : VARIANT_FALSE;
        } else if (prop_id == UIA_HasKeyboardFocusPropertyId) {
            ret->vt = VT_BOOL;
            ret->boolVal = (node && (node->state & AG_A11Y_STATE_FOCUSED)) ? VARIANT_TRUE : VARIANT_FALSE;
        } else if (prop_id == UIA_IsControlElementPropertyId || prop_id == UIA_IsContentElementPropertyId) {
            ret->vt = VT_BOOL;
            ret->boolVal = VARIANT_TRUE;
        } else if (prop_id == UIA_IsDialogPropertyId) {
            ret->vt = VT_BOOL;
            ret->boolVal = (node && (node->role == AG_A11Y_ROLE_DIALOG || (node->state & AG_A11Y_STATE_MODAL)))
                ? VARIANT_TRUE : VARIANT_FALSE;
        } else if (prop_id == UIA_ProviderDescriptionPropertyId) {
            ret->vt = VT_BSTR;
            ret->bstrVal = SysAllocString(L"Avocet GUI UIA Provider");
        }
        return S_OK;
    }

    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple **ret) override
    {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (node_id_ == 0) {
            HWND hwnd = ag_win32_hwnd(window_id_);
            if (hwnd) return UiaHostProviderFromHwnd(hwnd, ret);
        }
        return S_OK;
    }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment **ret) override
    {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        const struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id_);
        if (!tree) return S_OK;

        if (dir == NavigateDirection_Parent) {
            if (node_id_ == 0) return S_OK;
            const struct ag_a11y_node *cur = ag_a11y_find_node(tree, node_id_);
            if (!cur) return S_OK;
            *ret = make_provider(window_id_, cur->parent_id > 0 ? cur->parent_id : 0);
            return S_OK;
        }
        if (dir == NavigateDirection_FirstChild || dir == NavigateDirection_LastChild) {
            int32_t target = 0;
            for (int32_t i = 0; i < tree->count; ++i) {
                if (tree->nodes[i].parent_id == node_id_) {
                    target = tree->nodes[i].id;
                    if (dir == NavigateDirection_FirstChild) break;
                }
            }
            if (target > 0) *ret = make_provider(window_id_, target);
            return S_OK;
        }
        if ((dir == NavigateDirection_NextSibling || dir == NavigateDirection_PreviousSibling) && node_id_ > 0) {
            const struct ag_a11y_node *cur = ag_a11y_find_node(tree, node_id_);
            if (!cur) return S_OK;
            int32_t prev = 0;
            bool seen = false;
            for (int32_t i = 0; i < tree->count; ++i) {
                if (tree->nodes[i].parent_id != cur->parent_id) continue;
                if (tree->nodes[i].id == node_id_) {
                    if (dir == NavigateDirection_PreviousSibling && prev > 0) {
                        *ret = make_provider(window_id_, prev);
                        return S_OK;
                    }
                    seen = true;
                } else if (seen && dir == NavigateDirection_NextSibling) {
                    *ret = make_provider(window_id_, tree->nodes[i].id);
                    return S_OK;
                } else {
                    prev = tree->nodes[i].id;
                }
            }
        }
        return S_OK;
    }

    IFACEMETHODIMP GetRuntimeId(SAFEARRAY **ret) override
    {
        if (!ret) return E_POINTER;
        int ids[3] = { UiaAppendRuntimeId, static_cast<int>(window_id_ & 0x7fffffff), node_id_ };
        SAFEARRAY *sa = SafeArrayCreateVector(VT_I4, 0, 3);
        if (!sa) return E_OUTOFMEMORY;
        for (LONG i = 0; i < 3; ++i) SafeArrayPutElement(sa, &i, &ids[i]);
        *ret = sa;
        return S_OK;
    }

    IFACEMETHODIMP get_BoundingRectangle(UiaRect *ret) override
    {
        if (!ret) return E_POINTER;
        *ret = UiaRect{ 0, 0, 0, 0 };
        HWND hwnd = ag_win32_hwnd(window_id_);
        struct ag_window *w = ag_find_window(window_id_);
        if (!hwnd || !w) return S_OK;
        if (node_id_ == 0) {
            RECT r{};
            if (GetWindowRect(hwnd, &r)) {
                ret->left = r.left; ret->top = r.top;
                ret->width = r.right - r.left; ret->height = r.bottom - r.top;
            }
            return S_OK;
        }
        const struct ag_a11y_node *node = lookup_node();
        if (!node) return S_OK;
        POINT pt{ static_cast<LONG>(node->x * w->scale), static_cast<LONG>(node->y * w->scale) };
        ClientToScreen(hwnd, &pt);
        ret->left = pt.x;
        ret->top = pt.y;
        ret->width = node->w * w->scale;
        ret->height = node->h * w->scale;
        return S_OK;
    }

    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY **ret) override
    {
        if (ret) *ret = nullptr;
        return S_OK;
    }

    IFACEMETHODIMP SetFocus() override
    {
        if (node_id_ > 0) ag_a11y_enqueue_action(window_id_, node_id_, AG_A11Y_ACTION_FOCUS);
        return S_OK;
    }

    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot **ret) override
    {
        if (!ret) return E_POINTER;
        *ret = make_provider(window_id_, 0);
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment **ret) override
    {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        HWND hwnd = ag_win32_hwnd(window_id_);
        struct ag_window *w = ag_find_window(window_id_);
        const struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id_);
        if (!hwnd || !w || !tree) return S_OK;
        POINT pt{ static_cast<LONG>(x), static_cast<LONG>(y) };
        ScreenToClient(hwnd, &pt);
        float lx = pt.x / w->scale, ly = pt.y / w->scale;
        for (int32_t i = tree->count - 1; i >= 0; --i) {
            const struct ag_a11y_node *n = &tree->nodes[i];
            if (lx >= n->x && lx <= n->x + n->w && ly >= n->y && ly <= n->y + n->h) {
                *ret = make_provider(window_id_, n->id);
                return S_OK;
            }
        }
        *ret = make_provider(window_id_, 0);
        return S_OK;
    }

    IFACEMETHODIMP GetFocus(IRawElementProviderFragment **ret) override
    {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        const struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id_);
        if (tree && tree->focused_id > 0) {
            *ret = make_provider(window_id_, tree->focused_id);
        }
        return S_OK;
    }

    // IInvokeProvider
    IFACEMETHODIMP Invoke() override
    {
        if (node_id_ > 0) ag_a11y_enqueue_action(window_id_, node_id_, AG_A11Y_ACTION_INVOKE);
        return S_OK;
    }

    // IValueProvider
    IFACEMETHODIMP SetValue(LPCWSTR val) override { (void)val; return UIA_E_NOTSUPPORTED; }
    IFACEMETHODIMP get_Value(BSTR *ret) override
    {
        if (!ret) return E_POINTER;
        const struct ag_a11y_node *node = lookup_node();
        std::wstring w = utf8_to_wide(node && node->value ? node->value : "");
        *ret = SysAllocString(w.c_str());
        return S_OK;
    }
    IFACEMETHODIMP get_IsReadOnly(BOOL *ret) override
    {
        if (!ret) return E_POINTER;
        const struct ag_a11y_node *node = lookup_node();
        *ret = (node && (node->state & AG_A11Y_STATE_READONLY)) ? TRUE : FALSE;
        return S_OK;
    }

    // IToggleProvider
    IFACEMETHODIMP Toggle() override { return Invoke(); }
    IFACEMETHODIMP get_ToggleState(ToggleState *ret) override
    {
        if (!ret) return E_POINTER;
        const struct ag_a11y_node *node = lookup_node();
        *ret = (node && (node->state & AG_A11Y_STATE_CHECKED)) ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

    // ISelectionItemProvider
    IFACEMETHODIMP Select() override { return Invoke(); }
    IFACEMETHODIMP AddToSelection() override { return Invoke(); }
    IFACEMETHODIMP RemoveFromSelection() override { return UIA_E_NOTSUPPORTED; }
    IFACEMETHODIMP get_IsSelected(BOOL *ret) override
    {
        if (!ret) return E_POINTER;
        const struct ag_a11y_node *node = lookup_node();
        *ret = (node && (node->state & AG_A11Y_STATE_SELECTED)) ? TRUE : FALSE;
        return S_OK;
    }
    IFACEMETHODIMP get_SelectionContainer(IRawElementProviderSimple **ret) override
    {
        if (ret) *ret = nullptr;
        return S_OK;
    }

    // IExpandCollapseProvider
    IFACEMETHODIMP Expand() override { return Invoke(); }
    IFACEMETHODIMP Collapse() override { return Invoke(); }
    IFACEMETHODIMP get_ExpandCollapseState(ExpandCollapseState *ret) override
    {
        if (!ret) return E_POINTER;
        const struct ag_a11y_node *node = lookup_node();
        *ret = (node && (node->state & AG_A11Y_STATE_EXPANDED))
            ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
        return S_OK;
    }

private:
    const struct ag_a11y_node *lookup_node() const
    {
        const struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id_);
        return (tree && node_id_ > 0) ? ag_a11y_find_node(tree, node_id_) : nullptr;
    }

    std::atomic<ULONG> ref_count_;
    int64_t window_id_;
    int32_t node_id_;
};

AgUiaProvider *make_provider(int64_t window_id, int32_t node_id)
{
    return new AgUiaProvider(window_id, node_id);
}

} // namespace

extern "C" {

LRESULT ag_win32_a11y_get_object(struct ag_window *w, WPARAM wp, LPARAM lp)
{
    if (!w || static_cast<LONG>(lp) != UiaRootObjectId) return 0;
    HWND hwnd = ag_win32_hwnd(w->id);
    if (!hwnd) return 0;
    AgUiaProvider *root = make_provider(w->id, 0);
    LRESULT res = UiaReturnRawElementProvider(hwnd, wp, lp, static_cast<IRawElementProviderSimple *>(root));
    root->Release();
    return res;
}

void ag_a11y_platform_window_opened(struct ag_a11y_tree *tree) { (void)tree; }

void ag_a11y_platform_window_closed(int64_t window_id)
{
    HWND hwnd = ag_win32_hwnd(window_id);
    if (hwnd) UiaReturnRawElementProvider(hwnd, 0, 0, nullptr);
}

void ag_a11y_platform_window_focus(int64_t window_id, bool focused)
{
    if (!focused || !UiaClientsAreListening()) return;
    const struct ag_a11y_tree *tree = ag_a11y_find_tree(window_id);
    if (!tree) return;
    AgUiaProvider *prov = make_provider(window_id, tree->focused_id > 0 ? tree->focused_id : 0);
    UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple *>(prov), UIA_AutomationFocusChangedEventId);
    prov->Release();
}

void ag_a11y_platform_commit(struct ag_a11y_tree *tree, bool structure_changed, bool focus_changed)
{
    if (!tree || !UiaClientsAreListening()) return;
    if (structure_changed) {
        AgUiaProvider *root = make_provider(tree->window_id, 0);
        int rid[2] = { UiaAppendRuntimeId, static_cast<int>(tree->window_id & 0x7fffffff) };
        UiaRaiseStructureChangedEvent(static_cast<IRawElementProviderSimple *>(root),
                                      StructureChangeType_ChildrenInvalidated, rid, 2);
        root->Release();
    }
    if (focus_changed && tree->focused_id > 0) {
        AgUiaProvider *focused = make_provider(tree->window_id, tree->focused_id);
        UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple *>(focused), UIA_AutomationFocusChangedEventId);
        focused->Release();
    }
}

void ag_a11y_platform_pump(void) {}

const char *ag_a11y_platform_name(void)
{
    return "uia";
}

} // extern "C"
