#include "win/interfaces.hpp"
#include "win/mpc_ui.hpp"
#include "win/settings.hpp"
#include "win/dialog_theme.hpp"
#include "preferences_lock.hpp"
#include "../resources/resource.h"
#include <commctrl.h>
#include <filesystem>
#include <iostream>
#include <functional>
#include <stdexcept>
#include <fstream>
#include <thread>
#include <atomic>

using namespace are::win;
void require(bool value, const char* reason) { if (!value) throw std::runtime_error(reason); }
int forwarded{}, modal_count{}, idle_button_id{9854};
void idle_update(HWND button) {
    // MPC-HC's command UI handler targets its audio gear's resource ID. An
    // external renderer command has no internal update handler.
    if (GetDlgCtrlID(button) == idle_button_id) EnableWindow(button, FALSE);
}
std::wstring modal_playback;
bool test_dark{}, modal_dark{};
HBRUSH test_dark_brush{};
COLORREF modal_background{};
HWND destroy_page_during_modal{};
HWND latency_page{}, latency_button{};
bool painted_disabled{};
void save_dialog(HWND window,const wchar_t* filename) {
    RECT rect{}; GetWindowRect(window,&rect);
    const auto width=rect.right-rect.left, height=rect.bottom-rect.top;
    BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=width; info.bmiHeader.biHeight=-height; info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
    const auto source=GetWindowDC(window), dc=CreateCompatibleDC(source);
    void* pixels{}; const auto bitmap=CreateDIBSection(source,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if (bitmap) {
        const auto previous=SelectObject(dc,bitmap);
        if (PrintWindow(window,dc,0)) {
            BITMAPFILEHEADER header{}; header.bfType=0x4d42; header.bfOffBits=sizeof(header)+sizeof(BITMAPINFOHEADER);
            const auto bytes=DWORD(width*height*4); header.bfSize=header.bfOffBits+bytes;
            std::ofstream output(std::filesystem::path(filename),std::ios::binary);
            output.write(reinterpret_cast<const char*>(&header),sizeof(header));
            output.write(reinterpret_cast<const char*>(&info.bmiHeader),sizeof(BITMAPINFOHEADER));
            output.write(static_cast<const char*>(pixels),bytes);
        }
        SelectObject(dc,previous); DeleteObject(bitmap);
    }
    DeleteDC(dc); ReleaseDC(window,source);
}
BOOL CALLBACK read_page(HWND window, LPARAM) {
    if (auto label = GetDlgItem(window, IDC_PLAYBACK)) {
        wchar_t value[128]{}; GetWindowTextW(label, value, 128); modal_playback = value;
    }
    return TRUE;
}
BOOL CALLBACK close_modal(HWND window, LPARAM owner) {
    if (IsWindowVisible(window) && GetWindow(window, GW_OWNER) == reinterpret_cast<HWND>(owner) && mpc::class_is(window, L"#32770") && !GetPropW(window, L"ARE.Test.Closing")) {
        SetPropW(window, L"ARE.Test.Closing", reinterpret_cast<HANDLE>(1));
        EnumChildWindows(window, read_page, 0);
        ++modal_count;
        modal_dark=GetPropW(window,dark_property)!=nullptr;
        if (modal_count==4) save_dialog(window,L"mpc-settings-dark.bmp");
        if (modal_count==5) save_dialog(window,L"mpc-settings-light.bmp");
        const auto dc=GetDC(window);
        LOGBRUSH brush{};
        const auto background=reinterpret_cast<HBRUSH>(SendMessageW(window,WM_CTLCOLORDLG,reinterpret_cast<WPARAM>(dc),reinterpret_cast<LPARAM>(window)));
        if (background && GetObjectW(background,sizeof(brush),&brush)) modal_background=brush.lbColor;
        ReleaseDC(window,dc);
        if (destroy_page_during_modal) DestroyWindow(std::exchange(destroy_page_during_modal, nullptr));
        PostMessageW(window, WM_COMMAND, IDCANCEL, 0);
    }
    return TRUE;
}
LRESULT CALLBACK fixture_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_PAINT && window == latency_page &&
        (!IsWindowEnabled(latency_button) || !GetPropW(window, mpc::binding_property))) painted_disabled = true;
    if (message==WM_CTLCOLORDLG) return reinterpret_cast<LRESULT>(test_dark ? test_dark_brush : GetSysColorBrush(COLOR_3DFACE));
    if (message == WM_COMMAND && HIWORD(wp) == BN_CLICKED) ++forwarded;
    if (message == WM_TIMER) EnumThreadWindows(GetCurrentThreadId(), close_modal, reinterpret_cast<LPARAM>(window));
    return DefWindowProcW(window, message, wp, lp);
}
void pump_until(const std::function<bool()>& check, const char* failure, ULONGLONG timeout_ms = 7000) {
    const auto deadline = GetTickCount64() + timeout_ms;
    while (!check() && GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        Sleep(10);
    }
    require(check(), failure);
}
struct MpcIntegrationGuard {
    bool had_value{};
    DWORD previous{1};
    MpcIntegrationGuard() {
        DWORD size = sizeof(previous);
        had_value = RegGetValueW(HKEY_CURRENT_USER, settings_registry_path, L"MpcIntegration",
            RRF_RT_REG_DWORD, nullptr, &previous, &size) == ERROR_SUCCESS;
    }
    ~MpcIntegrationGuard() {
        if (had_value) save_mpc_integration_enabled(previous != 0);
        else {
            RegKey key;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, settings_registry_path, 0, KEY_WRITE, key.put()) == ERROR_SUCCESS)
                RegDeleteValueW(key.get(), L"MpcIntegration");
        }
    }
};
struct Registration {
    HMODULE library{};
    std::wstring previous;
    using Register = HRESULT(WINAPI*)();
    Registration(const wchar_t* path) {
        const auto key = L"Software\\Classes\\CLSID\\" + guid_string(clsid_renderer) + L"\\InprocServer32";
        wchar_t value[32768]{}; DWORD size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) previous = value;
        library = LoadLibraryW(path); require(library != nullptr, "cannot load integration DLL");
        const auto install = reinterpret_cast<Register>(GetProcAddress(library, "DllRegisterServer"));
        require(install && SUCCEEDED(install()), "test registration failed");
    }
    ~Registration() {
        if (!library) return;
        const auto uninstall = reinterpret_cast<Register>(GetProcAddress(library, "DllUnregisterServer"));
        if (uninstall) uninstall();
        if (!previous.empty()) {
            if (auto old = LoadLibraryW(previous.c_str())) {
                if (auto restore = reinterpret_cast<Register>(GetProcAddress(old, "DllRegisterServer"))) restore();
                FreeLibrary(old);
            }
        }
        FreeLibrary(library);
    }
};
struct Watcher {
    PROCESS_INFORMATION process{};
    Watcher(const wchar_t* path) {
        // Windows PowerShell's Start-Process can add trailing whitespace.
        // Quoted flags must also be accepted by the GUI entry point.
        std::wstring command = L"\"" + std::wstring(path) + L"\" \"--mpc-integration\" \t";
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        require(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != FALSE, "helper launch failed");
    }
    ~Watcher() {
        Handle stop(OpenEventW(EVENT_MODIFY_STATE, FALSE, mpc::stop_name)); if (stop) SetEvent(stop.get());
        if (process.hProcess) { WaitForSingleObject(process.hProcess, 7000); CloseHandle(process.hProcess); CloseHandle(process.hThread); }
    }
};
DWORD WINAPI small_stack_hook(void* data) {
    const auto library = static_cast<HMODULE>(data);
    const auto callback = reinterpret_cast<HOOKPROC>(GetProcAddress(library, "AREMpcSettingsHook"));
    if (!callback) return ERROR_PROC_NOT_FOUND;
    const auto window = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return ERROR_INVALID_WINDOW_HANDLE;
    const auto hook = SetWindowsHookExW(WH_CALLWNDPROC, callback, library, GetCurrentThreadId());
    if (!hook) { DestroyWindow(window); return ERROR_INVALID_HOOK_HANDLE; }
    const auto returned = reinterpret_cast<HOOKPROC>(GetProcAddress(library, "AREMpcSettingsReturnHook"));
    const auto return_hook = returned ? SetWindowsHookExW(WH_CALLWNDPROCRET, returned, library, GetCurrentThreadId()) : nullptr;
    if (returned && !return_hook) { UnhookWindowsHookEx(hook); DestroyWindow(window); return ERROR_INVALID_HOOK_HANDLE; }
    for (int i = 0; i < 100; ++i) SendMessageW(window, WM_NULL, 0, 0);
    if (return_hook) UnhookWindowsHookEx(return_hook);
    UnhookWindowsHookEx(hook); DestroyWindow(window);
    return ERROR_SUCCESS;
}
void check_hook_stack(HMODULE library) {
    // The 0.3.1 hook reserved over 64 KiB even for unrelated messages. Exercise
    // the real Windows callback on a UI thread with only a 64 KiB reservation.
    Handle thread(CreateThread(nullptr, 64 * 1024, small_stack_hook, library, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    require(thread && WaitForSingleObject(thread.get(), 10000) == WAIT_OBJECT_0, "small-stack hook thread failed");
    DWORD result{};
    require(GetExitCodeThread(thread.get(), &result) && result == ERROR_SUCCESS, "small-stack hook callback failed");
}
int discovery_child() {
    try {
        const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES}; InitCommonControlsEx(&controls);
        WNDCLASSW klass{}; klass.lpfnWndProc = fixture_proc; klass.hInstance = GetModuleHandleW(nullptr);
        klass.lpszClassName = L"ARE.MPC.ColdStart.Test";
        require(RegisterClassW(&klass) != 0, "cold-start fixture class failed");
        const auto start = GetTickCount64();
        const auto root = CreateWindowW(klass.lpszClassName, L"New player discovery", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
            100, 100, 720, 400, nullptr, nullptr, klass.hInstance, nullptr);
        require(root != nullptr, "cold-start root failed");
        pump_until([&] { return GetPropW(root, mpc::watching_property) != nullptr; }, "new player was not discovered");
        const auto elapsed = GetTickCount64() - start;
        require(elapsed < 700, "new-player discovery still waits for periodic scanning");
        const auto page = CreateWindowW(klass.lpszClassName, L"Output", WS_CHILD, 0, 0, 680, 300,
            root, nullptr, klass.hInstance, nullptr);
        const auto combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            30, 110, 500, 150, page, reinterpret_cast<HMENU>(120), klass.hInstance, nullptr);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(renderer_name));
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        RECT input{}; GetWindowRect(combo, &input); MapWindowPoints(nullptr, page, reinterpret_cast<POINT*>(&input), 2);
        const auto button = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_DISABLED | BS_PUSHBUTTON,
            input.right + 12, input.top, 28, input.bottom - input.top, page, reinterpret_cast<HMENU>(121), klass.hInstance, nullptr);
        latency_page = page; latency_button = button;
        ShowWindow(page, SW_SHOWNOACTIVATE);
        require(IsWindowEnabled(button) && GetPropW(page, mpc::binding_property), "new player's first Output page waited for polling");
        InvalidateRect(page, nullptr, FALSE); UpdateWindow(page);
        require(!painted_disabled, "new player's first Output paint had a disabled gear");
        DestroyWindow(root);
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
void check_new_player() {
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    require(length && length < path.size(), "fixture executable path unavailable"); path.resize(length);
    auto command = L"\"" + path + L"\" --discovery-child";
    STARTUPINFOW startup{}; startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    require(CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &child) != FALSE, "new-player fixture launch failed");
    Handle process(child.hProcess), thread(child.hThread);
    pump_until([&] { return WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0; }, "new-player fixture did not finish");
    DWORD result{};
    require(GetExitCodeProcess(process.get(), &result) && result == 0, "new-player event discovery/first-paint regression failed");
}
ComPtr<IBaseFilter> create_renderer(HMODULE library) {
    using GetClass = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    const auto get_class = reinterpret_cast<GetClass>(GetProcAddress(library, "DllGetClassObject"));
    require(get_class != nullptr, "DllGetClassObject missing");
    ComPtr<IClassFactory> factory;
    require(SUCCEEDED(get_class(clsid_renderer, IID_PPV_ARGS(factory.GetAddressOf()))), "factory failed");
    ComPtr<IBaseFilter> filter;
    require(SUCCEEDED(factory->CreateInstance(nullptr, IID_PPV_ARGS(filter.GetAddressOf()))), "renderer failed");
    return filter;
}
int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && !wcscmp(argv[1], L"--discovery-child")) return discovery_child();
    if (argc != 3) return 2;
    if (FAILED(OleInitialize(nullptr))) return 1;
    int result{};
    try {
        are::test::PreferencesLock preferences;
        MpcIntegrationGuard integration_guard;
        Handle running(OpenMutexW(SYNCHRONIZE, FALSE, mpc::mutex_name));
        require(!running, "Stop the installed ARE MPC integration helper before running this UI fixture");
        Registration registration(argv[1]);
        const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES}; InitCommonControlsEx(&controls);
        check_hook_stack(registration.library);

        // Before any MPC-HC window exists, the optional --mpc-integration helper
        // must exit immediately instead of staying resident in the background.
        {
            Watcher idle_watcher(argv[2]);
            require(WaitForSingleObject(idle_watcher.process.hProcess, 5000) == WAIT_OBJECT_0,
                "helper stayed running when no MPC-HC player was open");
            DWORD exit_code = 1;
            require(GetExitCodeProcess(idle_watcher.process.hProcess, &exit_code) && exit_code == 0,
                "idle helper exit returned an error");
        }

        test_dark_brush=CreateSolidBrush(RGB(32,32,32));
        WNDCLASSW klass{}; klass.lpfnWndProc = fixture_proc; klass.hInstance = GetModuleHandleW(nullptr); klass.lpszClassName = L"ARE.MPC.Test";
        require(RegisterClassW(&klass) != 0, "fixture class failed");
        // Ignore Windows 11 system overlay tool windows (e.g. UAC_InputIndicatorOverlayWnd)
        // when locating the real player window.
        const auto overlay = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, klass.lpszClassName, L"Overlay",
            WS_POPUP | WS_VISIBLE, 0, 0, 10, 10, nullptr, nullptr, klass.hInstance, nullptr);
        require(overlay != nullptr && !mpc::player_window(overlay), "overlay tool window was misidentified as a player window");
        const auto root = CreateWindowW(klass.lpszClassName, L"MPC integration regression", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 720, 400, nullptr, nullptr, klass.hInstance, nullptr);
        require(root != nullptr, "fixture root failed");
        const auto page = CreateWindowW(klass.lpszClassName, L"Output", WS_CHILD | WS_VISIBLE, 0, 0, 680, 300, root, nullptr, klass.hInstance, nullptr);
        const auto combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 30, 110, 500, 150, page, reinterpret_cast<HMENU>(7341), klass.hInstance, nullptr);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(renderer_name));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"System Default"));
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        RECT input{}; GetWindowRect(combo, &input); MapWindowPoints(nullptr, page, reinterpret_cast<POINT*>(&input), 2);
        const auto button = CreateWindowW(L"BUTTON", L"Gear", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, input.right + 12, input.top, 28, input.bottom - input.top, page, reinterpret_cast<HMENU>(9854), klass.hInstance, nullptr);
        EnableWindow(button, FALSE);
        require(mpc::settings_button(combo) == button, "layout discovery failed");

        // -NoMpcIntegration preference disables in-process gear integration.
        require(SUCCEEDED(save_mpc_integration_enabled(false)), "could not save disabled integration preference");
        {
            auto filter = create_renderer(registration.library);
            require(!GetPropW(root, mpc::inproc_watching_property) && !GetPropW(page, mpc::binding_property) && !IsWindowEnabled(button),
                "-NoMpcIntegration preference did not disable in-process integration");
        }
        require(SUCCEEDED(save_mpc_integration_enabled(true)), "could not save enabled integration preference");

        // Primary 0.3.6 mode: in-process integration activated from a worker
        // thread (matching MPC-HC's DirectShow open thread), with zero external
        // ARE-Audio-Renderer-Settings.exe process running.
        {
            std::atomic<bool> worker_ok{false};
            std::thread open_thread([&] {
                if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
                    auto filter = create_renderer(registration.library);
                    worker_ok.store(filter != nullptr);
                    filter.Reset();
                    CoUninitialize();
                }
            });
            pump_until([&] {
                return GetPropW(root, mpc::inproc_watching_property) != nullptr &&
                    IsWindowEnabled(button) && GetPropW(page, mpc::binding_property);
            }, "in-process integration from worker thread did not enable disabled gear");
            open_thread.join();
            require(worker_ok.load(), "worker-thread renderer creation failed");
        }

        // Verify full gear UX purely in-process (no external watcher process).
        for (int i = 0; i < 10; ++i) idle_update(button);
        require(IsWindowEnabled(button) != FALSE, "MPC command updates disabled ARE gear again");
        SetTimer(root, 1, 100, nullptr);
        SendMessageW(button, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
        for (int i = 0; i < 10; ++i) idle_update(button);
        require(modal_count == 0, "idle disable completed an unfinished mouse press");
        SendMessageW(button, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
        if (modal_count != 1 || modal_playback != L"No playback" || forwarded != 0)
            std::wcerr << L"modal=" << modal_count << L", playback=" << modal_playback << L", forwarded=" << forwarded << L'\n';
        require(modal_count == 1 && modal_playback == L"No playback" && forwarded == 0, "gear did not open ARE configuration before playback");
        {
            auto filter = create_renderer(registration.library);
            ComPtr<IFilterGraph> graph; require(SUCCEEDED(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(graph.GetAddressOf()))), "graph failed");
            require(SUCCEEDED(graph->AddFilter(filter.Get(), renderer_name)), "graph attach failed");
            SendMessageW(button, BM_CLICK, 0, 0);
            require(modal_count == 2 && modal_playback == L"No audio", "gear opened a separate instance instead of the active graph renderer");
            require(SUCCEEDED(graph->RemoveFilter(filter.Get())), "graph detach failed");
        }
        SendMessageW(button, WM_KEYDOWN, VK_SPACE, 0);
        for (int i = 0; i < 10; ++i) idle_update(button);
        SendMessageW(button, WM_KEYUP, VK_SPACE, 0);
        require(modal_count == 3 && modal_playback == L"No playback", "gear retained a stale graph instance");
        require(!modal_dark,"light player opened dark settings");
        test_dark=true;
        SendMessageW(button,BM_CLICK,0,0);
        require(modal_count==4 && modal_dark && modal_background==DialogTheme::background,"dark player did not open a fully dark settings frame");
        test_dark=false;
        SendMessageW(button,BM_CLICK,0,0);
        require(modal_count==5 && !modal_dark,"theme changes were not followed on reopen");
        SendMessageW(button, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
        for (int i = 0; i < 100; ++i) idle_update(button);
        SendMessageW(button, WM_CANCELMODE, 0, 0);
        require(GetCapture() != button && !(SendMessageW(button, BM_GETSTATE, 0, 0) & BST_PUSHED), "native press was not cancelled");
        SendMessageW(button, WM_LBUTTONUP, 0, MAKELPARAM(-10, -10));
        require(modal_count == 5, "native click cancellation was bypassed");
        SendMessageW(combo, CB_SETCURSEL, 1, 0);
        SendMessageW(page, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(combo), CBN_SELCHANGE), reinterpret_cast<LPARAM>(combo));
        idle_update(button);
        require(!IsWindowEnabled(button), "integration changed another renderer's gear");
        SendMessageW(page, WM_COMMAND, MAKEWPARAM(9854, BN_CLICKED), reinterpret_cast<LPARAM>(button));
        require(forwarded == 1, "another renderer's click was intercepted");
        pump_until([&] { return !GetPropW(page, mpc::binding_property); }, "selection change did not detach integration");
        SendMessageW(combo, CB_SETCURSEL, 0, 0);
        require(GetPropW(page, mpc::binding_property) != nullptr && IsWindowEnabled(button),
            "reselecting ARE did not re-enable gear synchronously");

        // Owned top-level Options sheet (matching real MPC-HC's modal property
        // sheet whose GW_OWNER is the main player window).
        {
            const auto owned_options = CreateWindowW(klass.lpszClassName, L"Options", WS_POPUP | WS_CAPTION,
                140, 140, 680, 320, root, nullptr, klass.hInstance, nullptr);
            require(owned_options != nullptr, "owned options sheet failed");
            const auto owned_page = CreateWindowW(klass.lpszClassName, L"Output", WS_CHILD | WS_VISIBLE,
                0, 0, 660, 280, owned_options, nullptr, klass.hInstance, nullptr);
            const auto owned_combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                30, 110, 500, 150, owned_page, reinterpret_cast<HMENU>(7401), klass.hInstance, nullptr);
            SendMessageW(owned_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(renderer_name));
            SendMessageW(owned_combo, CB_SETCURSEL, 0, 0);
            RECT owned_input{}; GetWindowRect(owned_combo, &owned_input);
            MapWindowPoints(nullptr, owned_page, reinterpret_cast<POINT*>(&owned_input), 2);
            const auto owned_button = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_DISABLED | BS_PUSHBUTTON,
                owned_input.right + 12, owned_input.top, 28, owned_input.bottom - owned_input.top,
                owned_page, reinterpret_cast<HMENU>(7402), klass.hInstance, nullptr);
            latency_page = owned_page; latency_button = owned_button; painted_disabled = false;
            ShowWindow(owned_options, SW_SHOWNOACTIVATE);
            require(IsWindowEnabled(owned_button) && GetPropW(owned_page, mpc::binding_property),
                "owned top-level Options sheet did not attach synchronously");
            InvalidateRect(owned_page, nullptr, FALSE); UpdateWindow(owned_page);
            require(!painted_disabled, "owned top-level Options sheet painted disabled gear");
            latency_page = nullptr; latency_button = nullptr;
            DestroyWindow(owned_options);
        }

        // Destroying Output page during modal + recreated Output controls with
        // changed IDs + retained older DLL binding safety, all purely in-process.
        destroy_page_during_modal = page;
        SendMessageW(button, BM_CLICK, 0, 0);
        require(!IsWindow(page) && modal_count == 6, "destroying the Output page during properties failed");
        const auto sheet = CreateWindowW(klass.lpszClassName, L"Options", WS_CHILD,
            0, 0, 680, 300, root, nullptr, klass.hInstance, nullptr);
        const auto replacement = CreateWindowW(klass.lpszClassName, L"Ausgabe", WS_CHILD | WS_VISIBLE,
            0, 0, 680, 300, sheet, nullptr, klass.hInstance, nullptr);
        const auto new_combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            30, 110, 500, 150, replacement, reinterpret_cast<HMENU>(22063), klass.hInstance, nullptr);
        SendMessageW(new_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(renderer_name));
        SendMessageW(new_combo, CB_SETCURSEL, 0, 0);
        RECT new_input{}; GetWindowRect(new_combo, &new_input);
        MapWindowPoints(nullptr, replacement, reinterpret_cast<POINT*>(&new_input), 2);
        idle_button_id = 11121;
        const auto new_button = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_DISABLED | BS_PUSHBUTTON,
            new_input.right + 12, new_input.top, 28, new_input.bottom - new_input.top,
            replacement, reinterpret_cast<HMENU>(INT_PTR(idle_button_id)), klass.hInstance, nullptr);
        // Simulate a binding owned by a retained older DLL, using a pointer
        // that must never be dereferenced or detached by the new module.
        SetPropW(replacement, mpc::binding_property, reinterpret_cast<HANDLE>(1));
        ShowWindow(sheet, SW_SHOWNOACTIVATE);
        require(!IsWindowEnabled(new_button) && GetPropW(replacement, mpc::binding_property) == reinterpret_cast<HANDLE>(1),
            "integration replaced or dereferenced another DLL's binding");
        RemovePropW(replacement, mpc::binding_property);
        ShowWindow(sheet, SW_HIDE);
        latency_page = replacement; latency_button = new_button; painted_disabled = false;
        LARGE_INTEGER start{}, finish{}, frequency{};
        QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&start);
        ShowWindow(sheet, SW_SHOWNOACTIVATE);
        QueryPerformanceCounter(&finish);
        require(IsWindowEnabled(new_button) && GetPropW(replacement, mpc::binding_property),
            "recreated Output page did not attach synchronously");
        InvalidateRect(replacement, nullptr, FALSE); UpdateWindow(replacement);
        require(!painted_disabled, "the first Output paint displayed a disabled gear");
        std::cout << "Output show + synchronous in-process gear attachment: "
            << 1000.0 * double(finish.QuadPart - start.QuadPart) / double(frequency.QuadPart) << " ms.\n";
        for (int i = 0; i < 10; ++i) idle_update(new_button);
        require(IsWindowEnabled(new_button) != FALSE, "changed control ID disabled the new gear");
        SendMessageW(new_button, BM_CLICK, 0, 0);
        require(modal_count == 7, "settings failed after Output controls were recreated with changed IDs");
        latency_page = nullptr; latency_button = nullptr;

        // Switching to a hidden property page via WM_SHOWWINDOW (before WS_VISIBLE
        // flips) must attach synchronously even without a WM_WINDOWPOSCHANGED.
        {
            const auto hidden_page = CreateWindowW(klass.lpszClassName, L"HiddenOutput", WS_CHILD,
                0, 0, 680, 300, sheet, nullptr, klass.hInstance, nullptr);
            const auto hidden_combo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                30, 110, 500, 150, hidden_page, reinterpret_cast<HMENU>(22064), klass.hInstance, nullptr);
            SendMessageW(hidden_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(renderer_name));
            SendMessageW(hidden_combo, CB_SETCURSEL, 0, 0);
            RECT hidden_input{}; GetWindowRect(hidden_combo, &hidden_input);
            MapWindowPoints(nullptr, hidden_page, reinterpret_cast<POINT*>(&hidden_input), 2);
            const auto hidden_button = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_DISABLED | BS_PUSHBUTTON,
                hidden_input.right + 12, hidden_input.top, 28, hidden_input.bottom - hidden_input.top,
                hidden_page, reinterpret_cast<HMENU>(22065), klass.hInstance, nullptr);
            SendMessageW(hidden_page, WM_SHOWWINDOW, TRUE, 0);
            require(GetPropW(hidden_page, mpc::binding_property) != nullptr && IsWindowEnabled(hidden_button),
                "WM_SHOWWINDOW on a newly activated hidden Output page did not attach");
            DestroyWindow(hidden_page);
        }

        // Clean in-process detach restores original gear state; direct UI-thread
        // creation re-attaches synchronously with zero worker thread.
        const auto discovery = RegisterWindowMessageW(mpc::discover_message);
        SendMessageW(root, discovery, mpc::discover_inproc_stop, 0);
        require(!GetPropW(root, mpc::inproc_watching_property) && !GetPropW(replacement, mpc::binding_property) && !IsWindowEnabled(new_button),
            "in-process detach did not restore original gear state");
        {
            auto filter = create_renderer(registration.library);
            require(GetPropW(root, mpc::inproc_watching_property) != nullptr &&
                GetPropW(replacement, mpc::binding_property) != nullptr && IsWindowEnabled(new_button),
                "direct UI-thread renderer creation did not attach synchronously");
        }
        SendMessageW(root, discovery, mpc::discover_inproc_stop, 0);
        require(!GetPropW(root, mpc::inproc_watching_property) && !GetPropW(replacement, mpc::binding_property) && !IsWindowEnabled(new_button),
            "second in-process detach failed");

        // Future/ambiguous layouts must be left alone instead of choosing a wrong button.
        const auto duplicate = CreateWindowW(L"BUTTON", L"Other", WS_CHILD | WS_VISIBLE, new_input.right + 45, new_input.top, 28, new_input.bottom - new_input.top, replacement, nullptr, klass.hInstance, nullptr);
        require(!mpc::settings_button(new_combo), "ambiguous layout was accepted");
        DestroyWindow(duplicate);

        // Optional manual --mpc-integration helper: attaches while MPC-HC is
        // running, discovers new players, restores state on stop, and exits
        // automatically once all MPC-HC windows close.
        {
            Watcher watcher(argv[2]);
            pump_until([&] { return GetPropW(replacement, mpc::binding_property) != nullptr && IsWindowEnabled(new_button); },
                "manual helper did not attach to running player");
            check_new_player();
            Handle stop(OpenEventW(EVENT_MODIFY_STATE, FALSE, mpc::stop_name));
            require(stop && SetEvent(stop.get()), "stop event unavailable");
            pump_until([&] { return WaitForSingleObject(watcher.process.hProcess, 0) == WAIT_OBJECT_0; }, "helper shutdown failed");
            require(!GetPropW(replacement, mpc::binding_property) && !IsWindowEnabled(new_button),
                "helper shutdown did not restore original gear state");
        }
        {
            Watcher auto_exit_watcher(argv[2]);
            pump_until([&] { return GetPropW(root, mpc::watching_property) != nullptr; },
                "auto-exit helper did not attach to running player");
            DestroyWindow(sheet);
            DestroyWindow(root);
            DestroyWindow(overlay);
            // Without signalling stop_name, closing the last MPC-HC window must
            // cause the helper to shut itself down automatically.
            pump_until([&] { return WaitForSingleObject(auto_exit_watcher.process.hProcess, 0) == WAIT_OBJECT_0; },
                "helper did not exit automatically after MPC-HC closed");
        }
        DeleteObject(test_dark_brush);
        std::cout << "MPC settings integration: idle helper exit, -NoMpcIntegration opt-out, worker/UI in-process attachment, owned Options sheet, native clicks, idle updates, active graph, theme, detach, reselect, changed IDs, ambiguous layout, and auto-exit on player close passed.\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; result = 1; }
    OleUninitialize(); return result;
}
