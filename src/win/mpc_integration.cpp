#include "win/mpc_integration.hpp"
#include "win/mpc_ui.hpp"
#include "win/filter.hpp"
#include "win/settings.hpp"
#include "win/settings_frame.hpp"
#include "win/dialog_theme.hpp"
#include "win/mpc_diagnostics.hpp"
#include <commctrl.h>
#include <prsht.h>
#include <mutex>
#include <vector>

extern "C" LRESULT CALLBACK AREMpcSettingsHook(int code, WPARAM wp, LPARAM lp);
extern "C" LRESULT CALLBACK AREMpcSettingsReturnHook(int code, WPARAM wp, LPARAM lp);

namespace are::win {
void write_mpc_diagnostic(DWORD caller) noexcept;
bool is_mpc_process() noexcept;
namespace {
std::mutex renderers_mutex;
std::vector<Renderer*> renderers;
struct Binding {
    HWND page, combo, button;
    bool opening{};
    bool originally_enabled{};
    bool removed{};
    unsigned callbacks{};
    LONG_PTR original_id{}, managed_id{};
};
struct CallbackScope {
    Binding* binding;
    explicit CallbackScope(Binding* value) : binding(value) { ++binding->callbacks; }
    ~CallbackScope() { if (!--binding->callbacks && binding->removed) delete binding; }
};
constexpr UINT_PTR subclass_id = 0x415245;
LRESULT CALLBACK page_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
void detach(Binding* binding) noexcept {
    if (binding->removed) return;
    binding->removed = true;
    RemovePropW(binding->page, mpc::binding_property);
    RemovePropW(binding->page, mpc::binding_owner_property);
    RemoveWindowSubclass(binding->page, page_proc, subclass_id);
    if (IsWindow(binding->button) && GetParent(binding->button) == binding->page &&
        GetWindowLongPtrW(binding->button, GWLP_ID) == binding->managed_id) {
        SetWindowLongPtrW(binding->button, GWLP_ID, binding->original_id);
        EnableWindow(binding->button, binding->originally_enabled);
    }
    if (!binding->callbacks) delete binding;
}
LRESULT CALLBACK page_proc(HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto* binding = reinterpret_cast<Binding*>(data);
    CallbackScope scope(binding);
    if (binding->removed) return DefSubclassProc(window, message, wp, lp);
    if (message == WM_NCDESTROY) {
        detach(binding);
        return DefSubclassProc(window, message, wp, lp);
    }
    static const auto attachment = RegisterWindowMessageW(mpc::attach_message);
    if (attachment && message == attachment && lp == 0) {
        // A modal property frame still needs the binding until it returns.
        detach(binding);
        return 0;
    }
    if (message == WM_COMMAND && HIWORD(wp) == CBN_SELCHANGE && reinterpret_cast<HWND>(lp) == binding->combo) {
        const auto result = DefSubclassProc(window, message, wp, lp);
        if (!binding->removed && !mpc::selected(binding->combo)) detach(binding);
        return result;
    }
    if (message == WM_COMMAND && HIWORD(wp) == BN_CLICKED &&
        reinterpret_cast<HWND>(lp) == binding->button && mpc::selected(binding->combo)) {
        if (binding->opening) return 0;
        binding->opening = true;
        const auto com = OleInitialize(nullptr);
        HRESULT result = com;
        if (SUCCEEDED(com)) {
            try {
                auto filter = settings_renderer();
                if (!filter) filter.Attach(new Renderer);
                result = show_settings_frame(GetAncestor(window, GA_ROOT),filter.Get(),dialog_is_dark(window));
            } catch (...) { result = E_OUTOFMEMORY; }
            OleUninitialize();
        }
        binding->opening = false;
        if (binding->removed) return 0;
        if (FAILED(result)) MessageBoxW(GetAncestor(window, GA_ROOT),
            L"Could not open ARE settings. Restart MPC-HC after installing the renderer.",
            renderer_name, MB_OK | MB_ICONERROR);
        return 0;
    }
    return DefSubclassProc(window, message, wp, lp);
}
void attach(HWND page, HWND combo, HWND button) noexcept {
    if (GetPropW(page, mpc::binding_property)) return;
    DWORD process{};
    if (GetWindowThreadProcessId(page, &process) != GetCurrentThreadId() || process != GetCurrentProcessId() ||
        GetParent(combo) != page || GetParent(button) != page || mpc::settings_button(combo) != button) return;
    LONG_PTR managed_id = 0x7ffe;
    while (managed_id >= 0x7000 && GetDlgItem(page, int(managed_id))) --managed_id;
    if (managed_id < 0x7000) return;
    auto* binding = new(std::nothrow) Binding{page, combo, button};
    if (!binding) return;
    binding->originally_enabled = IsWindowEnabled(button) != FALSE;
    binding->original_id = GetWindowLongPtrW(button, GWLP_ID);
    binding->managed_id = managed_id;
    if (!SetWindowSubclass(page, page_proc, subclass_id, reinterpret_cast<DWORD_PTR>(binding))) { delete binding; return; }
    if (!SetPropW(page, mpc::binding_property, binding)) { detach(binding); return; }
    if (!SetPropW(page, mpc::binding_owner_property, module_handle)) { detach(binding); return; }
    // Windows can unload a hook DLL as soon as its installer removes the hook.
    // Subclass callbacks must remain valid until the player exits.
    HMODULE pinned{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&attach), &pinned)) { detach(binding); return; }
    // MPC-HC routes its idle enable command by the original control ID and
    // recognizes only internal audio renderers. Temporarily own this command
    // while ARE is selected, rather than fighting EnableWindow or replacing
    // native mouse, focus, capture, keyboard or theme behavior. Other controls
    // keep their normal update handlers; detach restores the original ID/state.
    SetLastError(ERROR_SUCCESS);
    if (!SetWindowLongPtrW(button, GWLP_ID, managed_id) && GetLastError() != ERROR_SUCCESS) { detach(binding); return; }
    EnableWindow(button, TRUE);
}
// These run on the player's UI thread. Never wait for the helper's next
// discovery interval when the Output page is shown or ARE is selected.
void scan_page(HWND page, bool showing = false) noexcept {
    if (auto* binding = static_cast<Binding*>(GetPropW(page, mpc::binding_property))) {
        // An older DLL may still be pinned in a player during an upgrade. Its
        // subclass owns this pointer and may use a different Binding layout.
        if (GetPropW(page, mpc::binding_owner_property) != module_handle) return;
        if (mpc::selected(binding->combo)) return;
        detach(binding);
    }
    if (!showing && !IsWindowVisible(page)) return;
    for (auto child = GetWindow(page, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (auto button = mpc::settings_button(child)) {
            attach(page, child, button);
            return;
        }
    }
}
constexpr LPARAM discover_mode_scan = 0;
constexpr LPARAM discover_mode_stop = 1;
constexpr LPARAM discover_mode_showing = 2;
BOOL CALLBACK discover_child(HWND window, LPARAM mode) {
    if (mode == discover_mode_stop) {
        if (GetPropW(window, mpc::binding_owner_property) == module_handle)
            if (auto* binding = static_cast<Binding*>(GetPropW(window, mpc::binding_property))) detach(binding);
    } else if (mode == discover_mode_showing) {
        if (GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) scan_page(window, true);
    } else scan_page(window);
    return TRUE;
}
struct ThreadDiscover { HWND root; bool stopping; };
BOOL CALLBACK discover_thread_window(HWND window, LPARAM data) {
    const auto& context = *reinterpret_cast<const ThreadDiscover*>(data);
    if (GetAncestor(window, GA_ROOTOWNER) == context.root) {
        const auto mode = context.stopping ? discover_mode_stop : discover_mode_scan;
        discover_child(window, mode);
        EnumChildWindows(window, discover_child, mode);
    }
    return TRUE;
}
void discover(HWND root, bool stopping) noexcept {
    if (stopping) RemovePropW(root, mpc::watching_property);
    else SetPropW(root, mpc::watching_property, reinterpret_cast<HANDLE>(1));
    ThreadDiscover context{root, stopping};
    EnumThreadWindows(GetCurrentThreadId(), discover_thread_window, reinterpret_cast<LPARAM>(&context));
}
struct InprocThread {
    HHOOK return_hook{};
    unsigned roots{};
};
thread_local InprocThread inproc_thread{};
std::atomic<unsigned> inproc_active_roots{};
std::atomic<bool> inproc_bootstrapping{};
constexpr UINT_PTR root_subclass_id = 0x415246;
LRESULT CALLBACK root_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
void detach_inproc_root(HWND root) noexcept {
    if (GetPropW(root, mpc::inproc_watching_property) != module_handle) return;
    RemovePropW(root, mpc::inproc_watching_property);
    RemoveWindowSubclass(root, root_proc, root_subclass_id);
    discover(root, true);
    if (inproc_thread.roots && --inproc_thread.roots == 0) {
        if (inproc_thread.return_hook) {
            UnhookWindowsHookEx(inproc_thread.return_hook);
            inproc_thread.return_hook = nullptr;
        }
    }
    inproc_active_roots.fetch_sub(1, std::memory_order_acq_rel);
}
LRESULT CALLBACK root_proc(HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (message == WM_NCDESTROY) {
        detach_inproc_root(window);
        return DefSubclassProc(window, message, wp, lp);
    }
    static const auto discovery = RegisterWindowMessageW(mpc::discover_message);
    if (discovery && message == discovery && wp == mpc::discover_inproc_stop) {
        detach_inproc_root(window);
        return 0;
    }
    return DefSubclassProc(window, message, wp, lp);
}
bool attach_inproc_ui_thread(HWND root) noexcept {
    if (!IsWindow(root) || !is_mpc_process() || !load_mpc_integration_enabled()) return false;
    DWORD process{};
    if (GetWindowThreadProcessId(root, &process) != GetCurrentThreadId() ||
        process != GetCurrentProcessId()) return false;
    if (GetPropW(root, mpc::inproc_watching_property) == module_handle) {
        discover(root, false);
        return true;
    }
    // Leave an already-pinned older module's in-process integration intact.
    if (GetPropW(root, mpc::inproc_watching_property)) return true;
    // Pin the DLL before installing the thread hook and root subclass so
    // callbacks remain valid until the player exits.
    HMODULE pinned{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&attach_inproc_ui_thread), &pinned)) return false;
    const bool created_hook = !inproc_thread.return_hook;
    if (created_hook) {
        inproc_thread.return_hook = SetWindowsHookExW(
            WH_CALLWNDPROCRET, AREMpcSettingsReturnHook, module_handle, GetCurrentThreadId());
        if (!inproc_thread.return_hook) return false;
    }
    if (!SetWindowSubclass(root, root_proc, root_subclass_id, 0)) {
        if (created_hook) {
            UnhookWindowsHookEx(inproc_thread.return_hook);
            inproc_thread.return_hook = nullptr;
        }
        return false;
    }
    if (!SetPropW(root, mpc::inproc_watching_property, module_handle)) {
        RemoveWindowSubclass(root, root_proc, root_subclass_id);
        if (created_hook) {
            UnhookWindowsHookEx(inproc_thread.return_hook);
            inproc_thread.return_hook = nullptr;
        }
        return false;
    }
    ++inproc_thread.roots;
    inproc_active_roots.fetch_add(1, std::memory_order_acq_rel);
    discover(root, false);
    return true;
}
struct OwnTarget { HWND root; DWORD thread; };
BOOL CALLBACK find_own_player(HWND window, LPARAM data) {
    if (!mpc::player_window(window)) return TRUE;
    DWORD process{};
    const auto thread = GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId()) return TRUE;
    auto& targets = *reinterpret_cast<std::vector<OwnTarget>*>(data);
    if (std::none_of(targets.begin(), targets.end(), [&](const OwnTarget& item) { return item.root == window; }))
        targets.push_back({window, thread});
    return TRUE;
}
void filter_preferred_targets(std::vector<OwnTarget>& targets) {
    const bool has_mpc_frame = std::any_of(targets.begin(), targets.end(), [](const OwnTarget& item) {
        return mpc::class_is(item.root, L"MediaPlayerClassicW");
    });
    if (has_mpc_frame) {
        std::erase_if(targets, [](const OwnTarget& item) {
            return !mpc::class_is(item.root, L"MediaPlayerClassicW");
        });
    }
}
DWORD WINAPI inproc_bootstrap_proc(LPVOID param) {
    const auto self = static_cast<HMODULE>(param);
    const auto discovery = RegisterWindowMessageW(mpc::discover_message);
    for (int attempt = 0; attempt < 60 && discovery; ++attempt) {
        if (!load_mpc_integration_enabled()) break;
        std::vector<OwnTarget> targets;
        EnumWindows(find_own_player, reinterpret_cast<LPARAM>(&targets));
        filter_preferred_targets(targets);
        bool all_attached = !targets.empty();
        for (const auto& target : targets) {
            if (GetPropW(target.root, mpc::inproc_watching_property)) continue;
            const auto temp = SetWindowsHookExW(WH_CALLWNDPROC, AREMpcSettingsHook, module_handle, target.thread);
            if (temp) {
                DWORD_PTR result{};
                SendMessageTimeoutW(target.root, discovery, mpc::discover_inproc, 0,
                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &result);
                UnhookWindowsHookEx(temp);
            }
            if (!GetPropW(target.root, mpc::inproc_watching_property)) all_attached = false;
        }
        if (all_attached) break;
        Sleep(50);
    }
    inproc_bootstrapping.store(false, std::memory_order_release);
    FreeLibraryAndExitThread(self, 0);
}
void after_ui_message(HWND window, UINT message, WPARAM wp, LPARAM lp) noexcept {
    // The hook sees all sent messages, including messages generated while
    // inspecting controls. Keep both the filter and the reentrancy guard small.
    const bool page_activated = message == WM_NOTIFY && lp &&
        reinterpret_cast<const NMHDR*>(lp)->code == PSN_SETACTIVE;
    const bool showing = message == WM_SHOWWINDOW && wp != 0;
    if (message != WM_INITDIALOG && message != WM_SHOWWINDOW && message != WM_WINDOWPOSCHANGED &&
        message != CB_SETCURSEL && !(message == WM_COMMAND && HIWORD(wp) == CBN_SELCHANGE) &&
        !page_activated) return;
    static thread_local bool scanning{};
    if (scanning || !is_mpc_process()) return;
    scanning = true;
    scan_page(window, showing);
    if (mpc::class_is(window, L"ComboBox") || mpc::class_is(window, L"Button")) scan_page(GetParent(window), showing);
    else if (showing || IsWindowVisible(window)) {
        // A property page can already have WS_VISIBLE while its Options
        // sheet is hidden. Showing the sheet makes descendants visible without
        // sending those descendants their own WM_SHOWWINDOW notification.
        EnumChildWindows(window, discover_child, showing ? discover_mode_showing : discover_mode_scan);
    }
    scanning = false;
}
}
void update_settings_renderer(Renderer* renderer, bool in_graph) {
    std::lock_guard lock(renderers_mutex);
    if (in_graph) {
        if (std::find(renderers.begin(), renderers.end(), renderer) == renderers.end()) renderers.push_back(renderer);
    } else std::erase(renderers, renderer);
}
ULONG release_settings_renderer(Renderer* renderer, std::atomic<ULONG>& refs) noexcept {
    std::lock_guard lock(renderers_mutex);
    const auto count = --refs;
    if (!count) std::erase(renderers, renderer);
    return count;
}
ComPtr<IBaseFilter> settings_renderer() {
    std::lock_guard lock(renderers_mutex);
    return renderers.empty() ? ComPtr<IBaseFilter>{} : ComPtr<IBaseFilter>{renderers.back()};
}
void ensure_mpc_integration() noexcept {
    if (!is_mpc_process() || !load_mpc_integration_enabled()) return;
    if (inproc_active_roots.load(std::memory_order_acquire) > 0) return;
    try {
        // Fast path: when already on the player's UI thread, attach directly
        // without spawning a bootstrap thread or sending a cross-thread hook.
        std::vector<OwnTarget> current_thread_targets;
        EnumThreadWindows(GetCurrentThreadId(), find_own_player, reinterpret_cast<LPARAM>(&current_thread_targets));
        filter_preferred_targets(current_thread_targets);
        bool attached_here = false;
        for (const auto& target : current_thread_targets) {
            if (attach_inproc_ui_thread(target.root)) attached_here = true;
        }
        if (attached_here) return;
    } catch (...) { return; }
    if (inproc_bootstrapping.exchange(true, std::memory_order_acq_rel)) return;
    HMODULE self{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
        reinterpret_cast<LPCWSTR>(&inproc_bootstrap_proc), &self)) {
        inproc_bootstrapping.store(false, std::memory_order_release);
        return;
    }
    const auto thread = CreateThread(nullptr, 0, inproc_bootstrap_proc, self, 0, nullptr);
    if (!thread) {
        inproc_bootstrapping.store(false, std::memory_order_release);
        FreeLibrary(self);
        return;
    }
    CloseHandle(thread);
}
bool is_mpc_process() noexcept {
    static const bool matching = []() noexcept {
        try {
            // Resolve the image once, on the heap. A 32K wchar_t local in the
            // hook reserved 64 KiB for every intercepted UI message, including
            // nested Windows callbacks while the Options page was created.
            std::wstring path(32768, L'\0');
            const auto length = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
            if (!length || length >= path.size()) return false;
            path.resize(length);
            const auto separator = path.find_last_of(L'\\');
            const auto* name = path.c_str() + (separator == std::wstring::npos ? 0 : separator + 1);
            return !_wcsicmp(name, L"mpc-hc64.exe") || !_wcsicmp(name, L"mpc-hc.exe");
        } catch (...) { return false; }
    }();
    return matching;
}
}
extern "C" LRESULT CALLBACK AREMpcSettingsHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && lp) {
        static const auto diagnostic = RegisterWindowMessageW(are::win::mpc::diagnostic_message);
        static const auto attachment = RegisterWindowMessageW(are::win::mpc::attach_message);
        static const auto discovery = RegisterWindowMessageW(are::win::mpc::discover_message);
        const auto& message = *reinterpret_cast<const CWPSTRUCT*>(lp);
        if (diagnostic && message.message == diagnostic) {
            if (are::win::is_mpc_process())
                are::win::write_mpc_diagnostic(DWORD(message.wParam));
        }
        if (attachment && message.message == attachment && message.lParam) {
            if (are::win::is_mpc_process())
                are::win::attach(message.hwnd, reinterpret_cast<HWND>(message.wParam), reinterpret_cast<HWND>(message.lParam));
        }
        if (discovery && message.message == discovery && are::win::is_mpc_process()) {
            if (message.wParam == are::win::mpc::discover_inproc)
                are::win::attach_inproc_ui_thread(message.hwnd);
            else if (message.wParam == are::win::mpc::discover_inproc_stop)
                are::win::detach_inproc_root(message.hwnd);
            else if (message.wParam == are::win::mpc::discover_external)
                are::win::discover(message.hwnd, false);
            else if (message.wParam == are::win::mpc::discover_stop &&
                     !GetPropW(message.hwnd, are::win::mpc::inproc_watching_property))
                are::win::discover(message.hwnd, true);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
extern "C" LRESULT CALLBACK AREMpcSettingsReturnHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && lp) {
        const auto& message = *reinterpret_cast<const CWPRETSTRUCT*>(lp);
        are::win::after_ui_message(message.hwnd, message.message, message.wParam, message.lParam);
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
