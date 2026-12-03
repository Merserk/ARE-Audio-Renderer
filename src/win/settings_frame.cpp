#include "win/settings_frame.hpp"
#include "win/property_page.hpp"
#include "win/dialog_theme.hpp"
#include "../../resources/resource.h"
#include <algorithm>

namespace are::win {
namespace {
constexpr UINT refit_frame = WM_APP + 1;

class Frame final : public IPropertyPageSite {
public:
    explicit Frame(bool dark) : theme(dark) {}
    ComPtr<IPropertyPage> page;
    DialogTheme theme;
    HWND window{};
    HRESULT result{S_OK};
    STDMETHODIMP QueryInterface(REFIID iid,void** out) override {
        if (!out) return E_POINTER; *out=nullptr;
        if (iid!=IID_IUnknown && iid!=IID_IPropertyPageSite) return E_NOINTERFACE;
        *out=static_cast<IPropertyPageSite*>(this); AddRef(); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override { return --refs; } // Stack lifetime contains the modal page.
    STDMETHODIMP OnStatusChange(DWORD flags) override {
        if (window) EnableWindow(GetDlgItem(window,ID_APPLY),(flags&PROPPAGESTATUS_DIRTY)!=0); return S_OK;
    }
    STDMETHODIMP GetLocaleID(LCID* out) override { if (!out) return E_POINTER; *out=GetUserDefaultLCID(); return S_OK; }
    STDMETHODIMP GetPageContainer(IUnknown** out) override { if (!out) return E_POINTER; *out=nullptr; return E_NOINTERFACE; }
    STDMETHODIMP TranslateAccelerator(MSG*) override { return S_FALSE; }
    static INT_PTR CALLBACK proc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto* frame=reinterpret_cast<Frame*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_INITDIALOG) {
            frame=reinterpret_cast<Frame*>(lp); frame->window=window; SetWindowLongPtrW(window,GWLP_USERDATA,lp);
            frame->theme.initialize(window);
            frame->fit(true);
            const auto rect = frame->layout();
            frame->result=frame->page->Activate(window,&rect,TRUE);
            if (FAILED(frame->result)) { EndDialog(window,IDCANCEL); return TRUE; }
            frame->active = true;
            frame->page->Show(SW_SHOW); EnableWindow(GetDlgItem(window,ID_APPLY),FALSE);
            return TRUE;
        }
        if (!frame) return FALSE;
        if (const auto handled=frame->theme.message(window,message,wp,lp)) return *handled;
        if (message == WM_SIZE && frame->active) {
            const auto rect = frame->layout();
            frame->page->Move(&rect);
        }
        if (message == WM_DPICHANGED || message == WM_DISPLAYCHANGE ||
            (message == WM_SETTINGCHANGE && wp == SPI_SETWORKAREA))
            PostMessageW(window, refit_frame, 0, 0);
        if (message == refit_frame) {
            frame->fit(false);
            const auto rect = frame->layout();
            frame->page->Move(&rect);
            return TRUE;
        }
        if (message==WM_COMMAND) {
            if (LOWORD(wp)==IDOK || LOWORD(wp)==ID_APPLY) {
                if (frame->page->IsPageDirty()==S_OK && FAILED(frame->page->Apply())) return TRUE;
                if (LOWORD(wp)==IDOK) EndDialog(window,IDOK);
                return TRUE;
            }
            if (LOWORD(wp)==IDCANCEL) { EndDialog(window,IDCANCEL); return TRUE; }
        }
        if (message==WM_CLOSE) { EndDialog(window,IDCANCEL); return TRUE; }
        return FALSE;
    }
private:
    RECT layout() const {
        RECT viewport{8, 20, 0, SETTINGS_HEIGHT}, buttons{6, SETTINGS_HEIGHT + 27, 48, 14};
        RECT design{0, 0, 0, SETTINGS_HEIGHT + 48}, client{};
        MapDialogRect(window, &viewport);
        MapDialogRect(window, &buttons);
        MapDialogRect(window, &design);
        GetClientRect(window, &client);
        const LONG height_delta = client.bottom - design.bottom;
        const LONG y = buttons.top + height_delta;
        LONG right = client.right - viewport.left;
        for (const int id : {ID_APPLY, IDCANCEL, IDOK}) {
            MoveWindow(GetDlgItem(window, id), right - buttons.right, y, buttons.right, buttons.bottom, TRUE);
            right -= buttons.right + buttons.left;
        }
        return {viewport.left, viewport.top, std::max(viewport.left, client.right - viewport.left),
            viewport.top + std::max(0L, viewport.bottom + height_delta)};
    }

    void fit(bool center) const {
        const auto owner = GetWindow(window, GW_OWNER);
        const auto work = settings_work_area(center && owner ? owner : window);
        RECT bounds{}, client{}, desired{0, 0, SETTINGS_WIDTH + 16, SETTINGS_HEIGHT + 48};
        GetWindowRect(window, &bounds);
        GetClientRect(window, &client);
        MapDialogRect(window, &desired);
        const LONG ideal_height = desired.bottom + bounds.bottom - bounds.top - client.bottom;
        const LONG height = std::min(work.bottom - work.top, ideal_height);
        const auto scrollbar = height < ideal_height ? GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(window)) : 0;
        const LONG width = std::min(work.right - work.left, desired.right + bounds.right - bounds.left - client.right + scrollbar);
        if (width <= 0 || height <= 0) return;
        RECT anchor = work;
        if (center && owner) GetWindowRect(owner, &anchor);
        const LONG x = center ? anchor.left + (anchor.right - anchor.left - width) / 2 : bounds.left;
        const LONG y = center ? anchor.top + (anchor.bottom - anchor.top - height) / 2 : bounds.top;
        SetWindowPos(window, nullptr, std::clamp(x, work.left, work.right - width),
            std::clamp(y, work.top, work.bottom - height), width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    bool active{};
    std::atomic<ULONG> refs{1};
};
}
HRESULT show_settings_frame(HWND owner,IUnknown* object,bool dark) {
    if (!object) return E_POINTER;
    Frame frame(dark); frame.page.Attach(new(std::nothrow) SettingsPage);
    if (!frame.page) return E_OUTOFMEMORY;
    auto result=frame.page->SetObjects(1,&object); if (FAILED(result)) return result;
    result=frame.page->SetPageSite(&frame); if (FAILED(result)) return result;
    const auto modal=DialogBoxParamW(module_handle,MAKEINTRESOURCEW(IDD_SETTINGS_FRAME),owner,Frame::proc,reinterpret_cast<LPARAM>(&frame));
    frame.page->Deactivate(); frame.page->SetObjects(0,nullptr); frame.page->SetPageSite(nullptr);
    return modal==-1 ? HRESULT_FROM_WIN32(GetLastError()) : frame.result;
}
}
extern "C" HRESULT WINAPI AREShowSettings(HWND owner,IUnknown* object) {
    try { return are::win::show_settings_frame(owner,object,are::win::dialog_is_dark(owner)); }
    catch (...) { return E_OUTOFMEMORY; }
}
