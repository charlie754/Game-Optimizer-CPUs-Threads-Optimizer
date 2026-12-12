// Game Optimizer - the sponsor strip, rendered by an embedded WebView2.
// See webview_host.h for why this exists and the four rules it has to keep.
//
// ============================================================================
// THE COM DECLARATIONS BELOW ARE TRANSCRIBED, NOT REMEMBERED
// ============================================================================
// There is no WebView2.h on this machine. The interfaces are declared here by hand, and the
// two things that make that safe rather than a guess are the IID and the METHOD ORDER. Both
// were read out of Microsoft's own generated bindings:
//
//   D:\cargo\registry\src\index.crates.io-1949cf8c6b5b557f\webview2-com-sys-0.38.2\src\bindings.rs
//
// A wrong IID fails a QueryInterface, which is survivable. A method declared out of order is
// a call through the WRONG VTABLE SLOT: it compiles, it links, and it corrupts the stack at
// run time. So every interface below lists EVERY method up to the last one this file calls,
// in the order the bindings list them, including the ones that are never called - they are
// there to hold their slots. Parameter types for uncalled methods are deliberately loose
// (void*), because a slot's position is what matters, not its signature.
#include "webview_host.h"
#include "banner_host.h"

#include <objbase.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <new>
#include <string>
#include <string.h>

#include "goatcam_qr.h"
#include "qr_magnifier.h"
#include "sponsor.h"
#include "sponsor_html.h"
#include "theme.h"
#include "util.h"
#include "webview_message.h"

namespace cd {
namespace {

const wchar_t* const kHostClass = L"cd_SponsorWeb";

// The loader's filename, in ONE place.
//
// It is a named constant so the fallback can actually be TESTED rather than reasoned about:
// point this at a name that does not exist, rebuild, and every one of the three probes below
// misses, which is precisely the machine-without-WebView2 case. Reasoning about that path is
// not proof - it protects every user whose machine differs from the build machine, and it is
// the path that must never take the app down with it.
const wchar_t* const kLoaderDll = L"WebView2Loader.dll";

// ===========================================================================
// IIDs - transcribed from bindings.rs, line numbers as of webview2-com-sys 0.38.2.
// ===========================================================================
// 0x4e8a3389_c9d8_4bd2_b6b5_124fee6cc14d
const GUID kIID_EnvCompleted =
    { 0x4e8a3389, 0xc9d8, 0x4bd2, { 0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d } };
// 0x6c4819f3_c9b7_4260_8127_c9f5bde7f68c
const GUID kIID_CtrlCompleted =
    { 0x6c4819f3, 0xc9b7, 0x4260, { 0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c } };
// 0x9adbe429_f36d_432b_9ddc_f8881fbd76e3
const GUID kIID_NavStartingHandler =
    { 0x9adbe429, 0xf36d, 0x432b, { 0x9d, 0xdc, 0xf8, 0x88, 0x1f, 0xbd, 0x76, 0xe3 } };
// 0xd4c185fe_c81c_4989_97af_2d3fa7ab5651
const GUID kIID_NewWindowHandler =
    { 0xd4c185fe, 0xc81c, 0x4989, { 0x97, 0xaf, 0x2d, 0x3f, 0xa7, 0xab, 0x56, 0x51 } };
// 0xc979903e_d4ca_4228_92eb_47ee3fa96eab
const GUID kIID_Controller2 =
    { 0xc979903e, 0xd4ca, 0x4228, { 0x92, 0xeb, 0x47, 0xee, 0x3f, 0xa9, 0x6e, 0xab } };
// 0x57213f19_00e6_49fa_8e07_898ea01ecbd2 - ICoreWebView2WebMessageReceivedEventHandler,
// bindings.rs line 37470.
const GUID kIID_WebMessageHandler =
    { 0x57213f19, 0x00e6, 0x49fa, { 0x8e, 0x07, 0x89, 0x8e, 0xa0, 0x1e, 0xcb, 0xd2 } };
// 0xd33a35bf_1c49_4f98_93ab_006e0533fe1c - ICoreWebView2NavigationCompletedEventHandler.
const GUID kIID_NavigationCompletedHandler =
    { 0xd33a35bf, 0x1c49, 0x4f98, { 0x93, 0xab, 0x00, 0x6e, 0x05, 0x33, 0xfe, 0x1c } };

// ===========================================================================
// Interfaces.
// ===========================================================================

// bindings.rs: pub struct COREWEBVIEW2_COLOR { A, R, G, B } - alpha FIRST.
struct WvColor {
    BYTE A;
    BYTE R;
    BYTE G;
    BYTE B;
};

struct IWvSettings : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_IsScriptEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsScriptEnabled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsWebMessageEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsWebMessageEnabled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AreDefaultScriptDialogsEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_AreDefaultScriptDialogsEnabled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsStatusBarEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsStatusBarEnabled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AreDevToolsEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_AreDevToolsEnabled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AreDefaultContextMenusEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_AreDefaultContextMenusEnabled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AreHostObjectsAllowed(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_AreHostObjectsAllowed(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsZoomControlEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsZoomControlEnabled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsBuiltInErrorPageEnabled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsBuiltInErrorPageEnabled(BOOL) = 0;
};

// ICoreWebView2NavigationStartingEventArgs.
struct IWvNavStartingArgs : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Uri(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsUserInitiated(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsRedirected(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RequestHeaders(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Cancel(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Cancel(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_NavigationId(UINT64*) = 0;
};

// ICoreWebView2NewWindowRequestedEventArgs.
struct IWvNewWindowArgs : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Uri(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_NewWindow(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_NewWindow(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Handled(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Handled(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsUserInitiated(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeferral(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_WindowFeatures(void**) = 0;
};

// ICoreWebView2WebMessageReceivedEventArgs (IID 0x0f99a40c_e962_4207_9e92_e3d542eff849,
// bindings.rs line 37256): Source, WebMessageAsJson, TryGetWebMessageAsString - in that order.
struct IWvWebMessageArgs : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Source(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_WebMessageAsJson(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetWebMessageAsString(LPWSTR*) = 0;
};

// ICoreWebView2NavigationCompletedEventArgs (IID 0x30d68b7d_20d9_4752_a9ca_ec8448fbb5c1,
// bindings.rs line 23312): IsSuccess, WebErrorStatus, NavigationId - in that order.
struct IWvNavigationCompletedArgs : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_IsSuccess(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_WebErrorStatus(INT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_NavigationId(UINT64*) = 0;
};

// ICoreWebView2. Every slot up to add_NewWindowRequested is listed; the ones this file never
// calls are here only to hold their positions.
struct IWvWebView : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Settings(IWvSettings**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Source(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Navigate(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE NavigateToString(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationStarting(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationStarting(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ContentLoading(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ContentLoading(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SourceChanged(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SourceChanged(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_HistoryChanged(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_HistoryChanged(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationCompleted(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationCompleted(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationStarting(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationStarting(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationCompleted(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationCompleted(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ScriptDialogOpening(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ScriptDialogOpening(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PermissionRequested(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PermissionRequested(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ProcessFailed(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ProcessFailed(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddScriptToExecuteOnDocumentCreated(LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveScriptToExecuteOnDocumentCreated(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteScript(LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CapturePreview(INT32, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reload() = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsJson(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsString(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_WebMessageReceived(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WebMessageReceived(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE CallDevToolsProtocolMethod(LPCWSTR, LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BrowserProcessId(UINT32*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CanGoBack(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CanGoForward(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GoBack() = 0;
    virtual HRESULT STDMETHODCALLTYPE GoForward() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDevToolsProtocolEventReceiver(LPCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NewWindowRequested(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NewWindowRequested(INT64) = 0;
};

// ICoreWebView2Controller.
struct IWvController : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_IsVisible(BOOL*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsVisible(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Bounds(RECT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Bounds(RECT) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ZoomFactor(double*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ZoomFactor(double) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ZoomFactorChanged(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ZoomFactorChanged(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBoundsAndZoomFactor(RECT, double) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveFocus(INT32) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_MoveFocusRequested(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_MoveFocusRequested(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_GotFocus(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_GotFocus(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LostFocus(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LostFocus(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AcceleratorKeyPressed(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AcceleratorKeyPressed(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ParentWindow(HWND*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ParentWindow(HWND) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyParentWindowPositionChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CoreWebView2(IWvWebView**) = 0;
};

// ICoreWebView2Controller2 - derives from ICoreWebView2Controller, so its two methods sit
// AFTER the whole base vtable. Declaring the inheritance is what puts them there.
struct IWvController2 : public IWvController {
    virtual HRESULT STDMETHODCALLTYPE get_DefaultBackgroundColor(WvColor*) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DefaultBackgroundColor(WvColor) = 0;
};

// ICoreWebView2Environment.
struct IWvEnvironment : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2Controller(HWND, IUnknown*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateWebResourceResponse(void*, INT32, LPCWSTR, LPCWSTR,
                                                                void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_BrowserVersionString(LPWSTR*) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NewBrowserVersionAvailable(IUnknown*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NewBrowserVersionAvailable(INT64) = 0;
};

typedef HRESULT(STDAPICALLTYPE* PFN_CreateEnv)(PCWSTR browserFolder, PCWSTR userDataFolder,
                                               void* options, IUnknown* handler);

// ===========================================================================
// The loader DLL.
//
// LoadLibraryW, never a static import: an exe that names WebView2Loader.dll in its import
// table will not START on a machine that does not have it, which is exactly the failure this
// whole design exists to avoid. The exe's own directory first, so the copy tools\build.bat
// puts next to the binary wins; then the installed runtime folder; then the default search
// path, which finds a machine-wide or side-by-side copy if one exists.
//
// The handle is deliberately NOT freed. Chromium spins up background threads inside this DLL
// and unloading it while they run is a crash; the same reason the WebView2 samples never call
// FreeLibrary either. It is one module, loaded at most once, only on a Settings open.
// ===========================================================================
PFN_CreateEnv ResolveCreateEnv() {
    static PFN_CreateEnv fn = nullptr;
    if (fn != nullptr) return fn;

    HMODULE mod = nullptr;

    const std::wstring exe = GetExePath();
    const size_t slash = exe.find_last_of(L'\\');
    if (slash != std::wstring::npos) {
        const std::wstring dir = exe.substr(0, slash + 1);
        const std::wstring beside = dir + kLoaderDll;
        mod = ::LoadLibraryExW(beside.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (mod == nullptr) {
            const DWORD besideErr = ::GetLastError();
            const std::wstring repoCopy = dir + L"..\\third_party\\webview2\\x64\\" + kLoaderDll;
            mod = ::LoadLibraryExW(repoCopy.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (mod == nullptr) {
                LogLine(L"[sponsor] no loader beside the exe (%s), gle=%lu", beside.c_str(),
                        besideErr);
            }
        }
    }
    if (mod == nullptr) {
        // Some deployments drop the loader into the installed runtime's own folder. Probing
        // it costs nothing and is the documented second place to look.
        const std::wstring runtimeCopy =
            std::wstring(L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application\\") +
            kLoaderDll;
        mod = ::LoadLibraryExW(runtimeCopy.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    }
    if (mod == nullptr) mod = ::LoadLibraryW(kLoaderDll);
    if (mod == nullptr) {
        LogLine(L"[sponsor] WebView2Loader.dll not found anywhere - using the GDI strip");
        return nullptr;
    }

    fn = reinterpret_cast<PFN_CreateEnv>(
        reinterpret_cast<void*>(::GetProcAddress(mod, "CreateCoreWebView2EnvironmentWithOptions")));
    if (fn == nullptr) {
        LogLine(L"[sponsor] the loader has no CreateCoreWebView2EnvironmentWithOptions export");
    }
    return fn;
}

// ===========================================================================
// The page.
// ===========================================================================
// The page is COMPLETE as generated - no placeholders, no run-time substitution.
//
// It used to carry {{URL_KOFI}} and friends, patched here from sponsor.h. That was one
// mechanism too many: the generator already knows the three destinations, and a placeholder
// the generator forgot to emit fails SILENTLY - the substitution simply matches nothing, the
// button renders perfectly and does nothing when clicked. Measured: that is exactly what had
// happened to the Ko-fi and GitHub buttons, whose {{URL_*}} markers were not in the page at
// all while this function dutifully "substituted" them.
//
// So the URLs are baked in at generation time, and tools\gen-sponsor-html.py FAILS if they
// disagree with sponsor.h's constants - which is what OpenIfKnown below checks every
// navigation against. Two places still hold the URLs, but they are now verified equal by a
// build-time step rather than by hope.
std::wstring BuildPage() {
    std::wstring html;
    AppendSponsorHtml(html);
    return html;
}

bool StartsWithI(const std::wstring& s, const wchar_t* prefix) {
    const size_t n = ::wcslen(prefix);
    if (s.size() < n) return false;
    return _wcsnicmp(s.c_str(), prefix, n) == 0;
}

// The browser normalises "https://goatcam.dagoat.io" to "https://goatcam.dagoat.io/" before the
// navigation event fires, so an exact compare against the constant in sponsor.h would MISS the
// GOAT Cam plate - the one link most likely to be clicked. One optional trailing slash, on
// either side, is the whole tolerance; nothing else is forgiven - not a path, not a query, and
// not another host (dagoat.io, the old destination, is refused now).
bool SameTarget(std::wstring a, std::wstring b) {
    if (!a.empty() && a[a.size() - 1] == L'/') a.erase(a.size() - 1);
    if (!b.empty() && b[b.size() - 1] == L'/') b.erase(b.size() - 1);
    return a.size() == b.size() &&
           ::CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// The GDI and WebView2 paths share the same pure decision. Fixed destinations open their
// canonical literal; an online banner may additionally authorize exactly its current signed
// link. The page-supplied spelling is never opened for the dynamic case.
bool OpenIfKnown(HWND owner, const std::wstring& uri) {
    const ob::Model current = BannerHostCurrent();
    if (!SponsorLinkAllowed(uri, current)) {
        LogLine(L"[sponsor] refused an unexpected navigation target");
        return false;
    }
    const wchar_t* const fixed[] = { sponsor_url::kKofi, sponsor_url::kGitHub,
                                     sponsor_url::kGoatCam, sponsor_url::kDaGoat };
    for (const wchar_t* target : fixed) {
        if (SameTarget(uri, target)) {
            LogLine(L"[sponsor] opening %s in the default browser", target);
            ::ShellExecuteW(owner, L"open", target, nullptr, nullptr, SW_SHOWNORMAL);
            return true;
        }
    }
    const std::wstring signedTarget = Widen(current.banner.link);
    if (current.online && !signedTarget.empty() && SameTarget(uri, signedTarget)) {
        std::string verified;
        if (!BannerHostClick(&verified)) return false;
        const std::wstring clickedTarget = Widen(verified);
        if (!SponsorLinkAllowed(clickedTarget, BannerHostCurrent()) ||
            !SameTarget(clickedTarget, signedTarget)) return false;
        LogLine(L"[sponsor] opening the verified online banner link");
        ::ShellExecuteW(owner, L"open", clickedTarget.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    return false;  // defensive: SponsorLinkAllowed and this canonicalisation must agree.
}

}  // namespace

// ===========================================================================
// The object.
// ===========================================================================
struct WebSponsor {
    LONG ref = 1;            // one reference for the owner; handlers add their own
    bool closed = false;     // WebSponsorDestroy has run; pending callbacks must do nothing
    bool reported = false;   // `ready` is called exactly once
    bool still = false;      // the strip's animations are held; see WebSponsorSetStill
    bool stillSent = false;  // the browser took the last script; false makes the next call retry
    bool firstSuccessfulNavigation = false;

    HWND parent = nullptr;
    HWND host = nullptr;
    RECT rc = { 0, 0, 0, 0 };

    IWvController* controller = nullptr;
    IWvWebView* webview = nullptr;

    WebSponsorReadyFn ready = nullptr;
    void* user = nullptr;

    bool qrShown = false;    // this view has the QR magnifier up (qr_magnifier.h)
    int bannerToken = 0;

#if defined(CD_WEBVIEW_HARNESS)
    bool forceFirstNavigationFailure = false;
    bool testCaptureDone = false;
    bool testCaptureOk = false;
    bool testScriptDone = false;
    bool testScriptOk = false;
#endif

    // The magnifier comes down at once whenever the view moves, hides or goes away: the tile it
    // points at is not where it was.
    void DropQr() {
        if (qrShown) QrMagnifierHideNow();
        qrShown = false;
    }

    // ... and fades out on "leave", or on ANY message it cannot act on: a stale popup must not
    // outlive a refresh that failed.
    void HideQr() {
        if (qrShown) QrMagnifierHide();
        qrShown = false;
    }

    void AddRef() { ::InterlockedIncrement(&ref); }
    void Release() {
        if (::InterlockedDecrement(&ref) == 0) delete this;
    }

    void Report(bool ok) {
        if (reported) return;
        reported = true;
        if (ready != nullptr) ready(user, ok);
    }

    // Everything that touches the runtime, in one place, so the failure path and the destroy
    // path cannot drift apart.
    void Teardown() {
        DropQr();
        if (bannerToken != 0) {
            BannerHostVisible(bannerToken, false);
            BannerHostUnsubscribe(bannerToken);
            bannerToken = 0;
        }
        if (webview != nullptr) {
            webview->Release();
            webview = nullptr;
        }
        if (controller != nullptr) {
            controller->Close();
            controller->Release();
            controller = nullptr;
        }
        if (host != nullptr) {
            ::DestroyWindow(host);
            host = nullptr;
        }
    }
};

#if defined(CD_WEBVIEW_HARNESS)

bool g_forceFirstNavigationFailure = false;

const GUID kIID_HarnessCapturePreviewHandler =
    { 0x697e05e9, 0x3d8f, 0x45fa, { 0x96, 0xf4, 0x8f, 0xfe, 0x1e, 0xde, 0xda, 0xf5 } };
const GUID kIID_HarnessExecuteScriptHandler =
    { 0x49511172, 0xcc67, 0x4bca, { 0x99, 0x23, 0x13, 0x71, 0x12, 0xf4, 0xc4, 0xcc } };

class HarnessCaptureHandler : public IUnknown {
public:
    HarnessCaptureHandler(WebSponsor* owner, IStream* stream)
        : owner_(owner), stream_(stream) {
        owner_->AddRef();
        stream_->AddRef();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) return E_POINTER;
        if (!::IsEqualGUID(riid, IID_IUnknown) &&
            !::IsEqualGUID(riid, kIID_HarnessCapturePreviewHandler)) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        *out = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(::InterlockedIncrement(&ref_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = ::InterlockedDecrement(&ref_);
        if (n == 0) delete this;
        return static_cast<ULONG>(n);
    }

    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode) {
        owner_->testCaptureOk = SUCCEEDED(errorCode);
        owner_->testCaptureDone = true;
        return S_OK;
    }

private:
    ~HarnessCaptureHandler() {
        stream_->Release();
        owner_->Release();
    }

    LONG ref_ = 1;
    WebSponsor* owner_;
    IStream* stream_;
};

class HarnessScriptHandler : public IUnknown {
public:
    explicit HarnessScriptHandler(WebSponsor* owner) : owner_(owner) {
        owner_->AddRef();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) return E_POINTER;
        if (!::IsEqualGUID(riid, IID_IUnknown) &&
            !::IsEqualGUID(riid, kIID_HarnessExecuteScriptHandler)) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        *out = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(::InterlockedIncrement(&ref_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = ::InterlockedDecrement(&ref_);
        if (n == 0) delete this;
        return static_cast<ULONG>(n);
    }

    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, LPCWSTR resultObjectAsJson) {
        (void)resultObjectAsJson;
        owner_->testScriptOk = SUCCEEDED(errorCode);
        owner_->testScriptDone = true;
        return S_OK;
    }

private:
    ~HarnessScriptHandler() { owner_->Release(); }

    LONG ref_ = 1;
    WebSponsor* owner_;
};

#endif

namespace {

void PostBannerModel(WebSponsor* owner) {
    if (owner == nullptr || owner->closed || owner->webview == nullptr) return;
    const std::wstring message = PageMessageJson(BannerHostCurrent());
    const HRESULT hr = owner->webview->PostWebMessageAsJson(message.c_str());
    if (FAILED(hr)) {
        LogLine(L"[sponsor] PostWebMessageAsJson failed, hr=0x%08lx",
                static_cast<unsigned long>(hr));
    }
}

// One style element in the page's shadow root, present while the strip is held still. It is
// applied from here and not written into the page, so the signed sponsor page stays as generated.
void ApplyStill(WebSponsor* owner) {
    if (owner == nullptr || owner->closed) return;
    owner->stillSent = false;
    if (owner->webview == nullptr) return;
    const HRESULT hr = owner->webview->ExecuteScript(
        owner->still
            ? L"(()=>{const r=document.getElementById('h')?.shadowRoot;"
              L"if(!r||r.getElementById('go-still'))return;"
              L"const s=document.createElement('style');s.id='go-still';"
              L"s.textContent='*,*::before,*::after{animation-play-state:paused!important}';"
              L"r.appendChild(s);})()"
            : L"document.getElementById('h')?.shadowRoot?.getElementById('go-still')?.remove()",
        nullptr);
    owner->stillSent = SUCCEEDED(hr);
    if (FAILED(hr)) {
        LogLine(L"[sponsor] holding the strip %s failed, hr=0x%08lx",
                owner->still ? L"still" : L"live", static_cast<unsigned long>(hr));
    }
}

// ===========================================================================
// Handlers. Each is a COM object this file owns; each holds a reference on the WebSponsor so
// a Settings window that closes mid-creation cannot leave a callback pointing at freed
// memory. `closed` is what they check, not the pointer.
// ===========================================================================
// ---------------------------------------------------------------------------
// THE DESTRUCTOR HERE IS NOT VIRTUAL, AND THAT IS DELIBERATE.
//
// A virtual destructor declared in this base would take a vtable slot immediately after
// AddRef and Release, pushing each derived class's Invoke from slot 3 to slot 4. WebView2
// calls slot 3. That mistake compiles, links, and then calls the wrong function pointer at
// run time. Release() deletes through TSelf*, so the correct derived destructor still runs
// and nothing leaks - the virtual dispatch is simply not needed here.
//
// Members of a dependent base are referred to as this->owner_ / this->Qi(...) throughout,
// because /permissive- turns on real two-phase lookup and the unqualified names would not
// resolve.
// ---------------------------------------------------------------------------
template <typename TSelf>
class HandlerBase : public IUnknown {
public:
    explicit HandlerBase(WebSponsor* o) : owner_(o) { owner_->AddRef(); }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(::InterlockedIncrement(&ref_));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = ::InterlockedDecrement(&ref_);
        if (n == 0) delete static_cast<TSelf*>(this);
        return static_cast<ULONG>(n);
    }

protected:
    ~HandlerBase() { owner_->Release(); }

    HRESULT Qi(REFIID riid, const GUID& own, void** out) {
        if (out == nullptr) return E_POINTER;
        *out = nullptr;
        if (::IsEqualGUID(riid, __uuidof(IUnknown)) || ::IsEqualGUID(riid, own)) {
            *out = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    WebSponsor* owner_;

private:
    LONG ref_ = 1;
};

class NavStartingHandler : public HandlerBase<NavStartingHandler> {
public:
    explicit NavStartingHandler(WebSponsor* o) : HandlerBase(o) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        return this->Qi(riid, kIID_NavStartingHandler, out);
    }
    // Invoke(sender, args). The host's NavigateToString load may surface as an internal
    // about:blank/data: navigation before the generated document settles; those navigations
    // must remain untouched. External HTTP(S) navigations are cancelled, and only a
    // user-initiated, allow-listed target is handed to the user's real browser.
    virtual HRESULT STDMETHODCALLTYPE Invoke(IWvWebView* sender, IWvNavStartingArgs* args) {
        (void)sender;
        if (args == nullptr) return E_POINTER;
        LPWSTR uri = nullptr;
        const HRESULT uriHr = args->get_Uri(&uri);
        if (FAILED(uriHr) || uri == nullptr) {
            if (FAILED(uriHr)) {
                LogLine(L"[sponsor] NavigationStarting get_Uri failed, hr=0x%08lx",
                        static_cast<unsigned long>(uriHr));
            }
            // An address that cannot be read is refused too, once our own page is up.
            return this->owner_->firstSuccessfulNavigation ? args->put_Cancel(TRUE) : S_OK;
        }
        const std::wstring u(uri);
        ::CoTaskMemFree(uri);
        // Our own page is the only document this view ever shows: once it has loaded, anything
        // that is not a web address is refused as well, not only left unopened.
        const bool webAddress = StartsWithI(u, L"http://") || StartsWithI(u, L"https://");
        if (!webAddress && !this->owner_->firstSuccessfulNavigation) return S_OK;

        const HRESULT cancelHr = args->put_Cancel(TRUE);
        if (FAILED(cancelHr)) {
            LogLine(L"[sponsor] NavigationStarting put_Cancel failed, hr=0x%08lx",
                    static_cast<unsigned long>(cancelHr));
            return cancelHr;
        }

        BOOL userInitiated = FALSE;
        const HRESULT userHr = args->get_IsUserInitiated(&userInitiated);
        if (FAILED(userHr)) {
            LogLine(L"[sponsor] NavigationStarting get_IsUserInitiated failed, hr=0x%08lx",
                    static_cast<unsigned long>(userHr));
            return S_OK;
        }
        if (webAddress && userInitiated == TRUE && !this->owner_->closed) {
            OpenIfKnown(this->owner_->host, u);
        }
        return S_OK;
    }
};

class NewWindowHandler : public HandlerBase<NewWindowHandler> {
public:
    explicit NewWindowHandler(WebSponsor* o) : HandlerBase(o) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        return this->Qi(riid, kIID_NewWindowHandler, out);
    }
    // target="_blank" arrives here instead of NavigationStarting, which is why both are
    // handled. Marking it handled without supplying a window is what stops WebView2 opening
    // one of its own.
    virtual HRESULT STDMETHODCALLTYPE Invoke(IWvWebView* sender, IWvNewWindowArgs* args) {
        (void)sender;
        if (args == nullptr) return E_POINTER;
        const HRESULT handledHr = args->put_Handled(TRUE);
        if (FAILED(handledHr)) {
            LogLine(L"[sponsor] NewWindowRequested put_Handled failed, hr=0x%08lx",
                    static_cast<unsigned long>(handledHr));
            return handledHr;
        }
        BOOL userInitiated = FALSE;
        const HRESULT userHr = args->get_IsUserInitiated(&userInitiated);
        if (FAILED(userHr)) {
            LogLine(L"[sponsor] NewWindowRequested get_IsUserInitiated failed, hr=0x%08lx",
                    static_cast<unsigned long>(userHr));
            return S_OK;
        }
        LPWSTR uri = nullptr;
        const HRESULT uriHr = args->get_Uri(&uri);
        if (FAILED(uriHr) || uri == nullptr) {
            if (FAILED(uriHr)) {
                LogLine(L"[sponsor] NewWindowRequested get_Uri failed, hr=0x%08lx",
                        static_cast<unsigned long>(uriHr));
            }
            return S_OK;
        }
        const std::wstring u(uri);
        ::CoTaskMemFree(uri);
        if (userInitiated == TRUE && !this->owner_->closed) {
            OpenIfKnown(this->owner_->host, u);
        }
        return S_OK;
    }
};

int HostDpi(HWND hwnd) {
    typedef UINT(WINAPI * PFN_GetDpiForWindow)(HWND);
    static PFN_GetDpiForWindow fn = []() -> PFN_GetDpiForWindow {
        HMODULE u = ::GetModuleHandleW(L"user32.dll");
        if (u == nullptr) return nullptr;
        return reinterpret_cast<PFN_GetDpiForWindow>(
            reinterpret_cast<void*>(::GetProcAddress(u, "GetDpiForWindow")));
    }();
    if (fn != nullptr && hwnd != nullptr) {
        const UINT d = fn(hwnd);
        if (d != 0) return static_cast<int>(d);
    }
    return 96;
}

bool JsonWideToUtf8(const wchar_t* value, std::size_t length, std::string* out) {
    if (value == nullptr || out == nullptr || length == 0 ||
        length > cd::webview_message::kMaxJsonChars) return false;
    if (length > static_cast<std::size_t>(INT_MAX)) return false;
    const int boundedLength = static_cast<int>(length);
    const int bytes = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, boundedLength,
                                            nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return false;
    out->assign(static_cast<size_t>(bytes), '\0');
    return ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, boundedLength, &(*out)[0], bytes,
                                 nullptr, nullptr) == bytes;
}

const ob::json::Value* JsonMember(const ob::json::Value& object, const char* key) {
    for (const auto& member : object.members) {
        if (member.first == key) return &member.second;
    }
    return nullptr;
}

bool HasBannerMessageKey(const std::string& json) {
    ob::json::Value root;
    if (ob::json::Parse(json, static_cast<int>(json.size()), &root) != nullptr ||
        root.type != ob::json::Type::Object) return false;
    return JsonMember(root, "goatcamBanner") != nullptr;
}

bool ParseBannerInput(const std::string& utf8, bool* isPointer, bool* value) {
    if (isPointer == nullptr || value == nullptr) return false;
    ob::json::Value root;
    if (ob::json::Parse(utf8, static_cast<int>(utf8.size()), &root) != nullptr ||
        root.type != ob::json::Type::Object || root.members.size() != 2) return false;
    const ob::json::Value* event = JsonMember(root, "goatcamBanner");
    if (event == nullptr || event->type != ob::json::Type::String) return false;
    if (event->text == "pointer") {
        const ob::json::Value* over = JsonMember(root, "over");
        if (over == nullptr || over->type != ob::json::Type::Bool) return false;
        *isPointer = true;
        *value = over->b;
        return true;
    }
    if (event->text == "focus") {
        const ob::json::Value* inside = JsonMember(root, "inside");
        if (inside == nullptr || inside->type != ob::json::Type::Bool) return false;
        *isPointer = false;
        *value = inside->b;
        return true;
    }
    return false;
}

// The page's QR hover report - the ONLY message this view accepts. goatcam_qr.h parses it
// strictly (two keys, four finite numbers, nothing else). "enter" shows the native QR magnifier
// above the tile, "leave" hides it. The rect is CSS px inside the view; it becomes device px with
// the view's bounds, the window's dpi and the zoom factor, and a rect the view cannot be showing
// is refused rather than trusted. Anything refused - a malformed message, a failed getter, bounds
// or zoom that cannot be read, a dpi or zoom outside its sane range, a rect outside the view -
// hides this view's popup and does nothing else. Nothing here navigates or opens anything: the
// allow-list above is untouched.
class WebMessageHandler : public HandlerBase<WebMessageHandler> {
public:
    explicit WebMessageHandler(WebSponsor* o) : HandlerBase(o) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        return this->Qi(riid, kIID_WebMessageHandler, out);
    }
    virtual HRESULT STDMETHODCALLTYPE Invoke(IWvWebView* sender, IWvWebMessageArgs* args) {
        (void)sender;
        WebSponsor* const o = this->owner_;
        if (o->closed) return S_OK;   // Teardown has already taken the popup down
        // Every refusal below HIDES this view's popup: a stale popup must not survive an invalid
        // refresh. The JSON is freed whenever the getter handed a pointer back, even with a
        // failure code.
        LPWSTR json = nullptr;
        const HRESULT got = (args != nullptr) ? args->get_WebMessageAsJson(&json) : E_POINTER;
        const bool bounded = SUCCEEDED(got) && json != nullptr &&
                             cd::webview_message::WithinLimit(json);
        const std::size_t jsonLength = bounded ? cd::webview_message::BoundedLength(json) : 0;
        std::string utf8;
        if (bounded && JsonWideToUtf8(json, jsonLength, &utf8)) {
            if (HasBannerMessageKey(utf8)) {
                bool isPointer = false;
                bool value = false;
                const bool accepted = ParseBannerInput(utf8, &isPointer, &value);
                ::CoTaskMemFree(json);
                if (accepted) {
                    if (isPointer) BannerHostPointer(value);
                    else BannerHostFocus(value);
                } else {
                    o->HideQr();
                }
                return S_OK;
            }
        }
        goatcam_qr::QrMessage m;
        const bool parsed = bounded && goatcam_qr::ParseQrMessage(json, &m);
        if (json != nullptr) ::CoTaskMemFree(json);
        if (!parsed || m.event == goatcam_qr::QrEvent::kLeave || o->host == nullptr || o->controller == nullptr) {
            o->HideQr();
            return S_OK;
        }
        RECT b;
        double zoom = 1.0;
        long l = 0, t = 0, r = 0, bt = 0;
        const int dpi = HostDpi(o->host);
        if (FAILED(o->controller->get_Bounds(&b)) || FAILED(o->controller->get_ZoomFactor(&zoom)) ||
            !goatcam_qr::QrCssRectToClient(m, b.left, b.top, b.right, b.bottom, dpi, zoom, &l, &t, &r, &bt)) {
            o->HideQr();
            return S_OK;
        }
        RECT tile = { l, t, r, bt };
        ::SetLastError(0);
        if (::MapWindowPoints(o->host, nullptr, reinterpret_cast<POINT*>(&tile), 2) == 0 &&
            ::GetLastError() != 0) {
            o->HideQr();   // fail closed if client-to-screen mapping fails
            return S_OK;
        }
        // An identical rect while the popup is up is coalesced inside QrMagnifierShow (no move, no
        // fade restart). It refuses a hidden or minimised owner, or one it cannot watch, so record
        // what actually happened rather than what was asked.
        QrMagnifierShow(o->host, tile, dpi);
        o->qrShown = QrMagnifierIsShown();
        return S_OK;
    }
};

class NavigationCompletedHandler : public HandlerBase<NavigationCompletedHandler> {
public:
    explicit NavigationCompletedHandler(WebSponsor* o) : HandlerBase(o) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        return this->Qi(riid, kIID_NavigationCompletedHandler, out);
    }
    virtual HRESULT STDMETHODCALLTYPE Invoke(IWvWebView* sender, IWvNavigationCompletedArgs* args) {
        (void)sender;
        WebSponsor* const o = this->owner_;
        if (o->closed) return S_OK;
        BOOL success = FALSE;
        if (args == nullptr || FAILED(args->get_IsSuccess(&success)) || !success) {
            // A failed completion is stale only after a real page navigation has succeeded.
            // `reported` is not the gate: ControllerHandler used to report ready immediately
            // after NavigateToString, which could hide a genuine first-load failure.
            if (o->firstSuccessfulNavigation) return S_OK;
            std::wstring source;
            LPWSTR sourceRaw = nullptr;
            if (sender != nullptr && SUCCEEDED(sender->get_Source(&sourceRaw)) && sourceRaw != nullptr) {
                source.assign(sourceRaw);
                ::CoTaskMemFree(sourceRaw);
            }
            LogLine(L"[sponsor] banner navigation failure before first success source=%ls",
                    source.empty() ? L"<unknown>" : source.c_str());
            LogLine(L"[sponsor] banner page navigation failed - using the GDI strip");
            o->Teardown();
            o->Report(false);
            return S_OK;
        }
        o->firstSuccessfulNavigation = true;
        PostBannerModel(o);
        if (o->still) ApplyStill(o);
        if (o->controller != nullptr) o->controller->put_IsVisible(TRUE);
        if (o->host != nullptr) {
            ::ShowWindow(o->host, SW_SHOWNA);
            if (::IsWindowVisible(o->host) && o->bannerToken != 0)
                BannerHostVisible(o->bannerToken, true);
        }
        LogLine(L"[sponsor] WebView2 banner page ready");
        o->Report(true);
        return S_OK;
    }
};

class ControllerHandler : public HandlerBase<ControllerHandler> {
public:
    explicit ControllerHandler(WebSponsor* o) : HandlerBase(o) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        return this->Qi(riid, kIID_CtrlCompleted, out);
    }
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, IWvController* controller);
};

class EnvironmentHandler : public HandlerBase<EnvironmentHandler> {
public:
    explicit EnvironmentHandler(WebSponsor* o) : HandlerBase(o) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        return this->Qi(riid, kIID_EnvCompleted, out);
    }
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, IWvEnvironment* env) {
        WebSponsor* const o = this->owner_;
        if (o->closed) return S_OK;
        if (FAILED(hr) || env == nullptr) {
            LogLine(L"[sponsor] WebView2 environment creation failed, hr=0x%08lx - "
                    L"falling back to the GDI strip", static_cast<unsigned long>(hr));
            o->Teardown();
            o->Report(false);
            return S_OK;
        }
        ControllerHandler* h = new (std::nothrow) ControllerHandler(o);
        if (h == nullptr) {
            o->Teardown();
            o->Report(false);
            return S_OK;
        }
        const HRESULT chr = env->CreateCoreWebView2Controller(o->host, h);
        h->Release();
        if (FAILED(chr)) {
            LogLine(L"[sponsor] CreateCoreWebView2Controller failed, hr=0x%08lx",
                    static_cast<unsigned long>(chr));
            o->Teardown();
            o->Report(false);
        }
        return S_OK;
    }
};

HRESULT STDMETHODCALLTYPE ControllerHandler::Invoke(HRESULT hr, IWvController* controller) {
    // The base member is reached through this-> once, here; /permissive- two-phase lookup
    // will not find an unqualified name that lives in a dependent base.
    WebSponsor* const owner = this->owner_;
    if (owner->closed) {
        // The Settings window went away while the controller was being built. Close the one
        // we were handed rather than leaking a browser nobody can see.
        if (SUCCEEDED(hr) && controller != nullptr) controller->Close();
        return S_OK;
    }
    if (FAILED(hr) || controller == nullptr) {
        LogLine(L"[sponsor] WebView2 controller creation failed, hr=0x%08lx - "
                L"falling back to the GDI strip", static_cast<unsigned long>(hr));
        owner->Teardown();
        owner->Report(false);
        return S_OK;
    }

    controller->AddRef();
    owner->controller = controller;

    // Transparent, so the dark card behind the strip shows through and the page needs no
    // background of its own. Controller2 is the interface that carries it; if it is not
    // available the page would sit on white, which is worse than the GDI strip, so the whole
    // attempt is abandoned rather than shipped looking wrong.
    IWvController2* c2 = nullptr;
    if (SUCCEEDED(controller->QueryInterface(kIID_Controller2, reinterpret_cast<void**>(&c2))) &&
        c2 != nullptr) {
        WvColor clear;
        clear.A = 0;
        clear.R = 0;
        clear.G = 0;
        clear.B = 0;
        const HRESULT bhr = c2->put_DefaultBackgroundColor(clear);
        c2->Release();
        if (FAILED(bhr)) {
            LogLine(L"[sponsor] put_DefaultBackgroundColor failed, hr=0x%08lx - GDI strip",
                    static_cast<unsigned long>(bhr));
            owner->Teardown();
            owner->Report(false);
            return S_OK;
        }
    } else {
        LogLine(L"[sponsor] ICoreWebView2Controller2 unavailable, so the strip cannot be "
                L"transparent - falling back to the GDI strip");
        owner->Teardown();
        owner->Report(false);
        return S_OK;
    }

    IWvWebView* web = nullptr;
    if (FAILED(controller->get_CoreWebView2(&web)) || web == nullptr) {
        owner->Teardown();
        owner->Report(false);
        return S_OK;
    }
    owner->webview = web;

    IWvSettings* s = nullptr;
    if (SUCCEEDED(web->get_Settings(&s)) && s != nullptr) {
        s->put_AreDevToolsEnabled(FALSE);
        s->put_IsStatusBarEnabled(FALSE);
        s->put_AreDefaultContextMenusEnabled(FALSE);
        s->put_IsZoomControlEnabled(FALSE);
        s->put_IsWebMessageEnabled(TRUE);   // the page's QR hover report; see WebMessageHandler
        s->Release();
    }
    bool handlersOk = true;
    {
        INT64 token = 0;
        WebMessageHandler* wm = new (std::nothrow) WebMessageHandler(owner);
        if (wm == nullptr) {
            handlersOk = false;
            LogLine(L"[sponsor] WebMessageReceived handler allocation failed - GDI strip");
        } else {
            const HRESULT hr = web->add_WebMessageReceived(static_cast<IUnknown*>(wm), &token);
            wm->Release();
            if (FAILED(hr)) {
                handlersOk = false;
                LogLine(L"[sponsor] add_WebMessageReceived failed, hr=0x%08lx - GDI strip",
                        static_cast<unsigned long>(hr));
            }
        }
    }

    {
        INT64 token = 0;
        NewWindowHandler* nw = new (std::nothrow) NewWindowHandler(owner);
        if (nw == nullptr) {
            handlersOk = false;
            LogLine(L"[sponsor] NewWindowRequested handler allocation failed - GDI strip");
        } else {
            const HRESULT hr = web->add_NewWindowRequested(static_cast<IUnknown*>(nw), &token);
            nw->Release();
            if (FAILED(hr)) {
                handlersOk = false;
                LogLine(L"[sponsor] add_NewWindowRequested failed, hr=0x%08lx - GDI strip",
                        static_cast<unsigned long>(hr));
            }
        }
    }
    {
        INT64 token = 0;
        NavStartingHandler* ns = new (std::nothrow) NavStartingHandler(owner);
        if (ns == nullptr) {
            handlersOk = false;
            LogLine(L"[sponsor] NavigationStarting handler allocation failed - GDI strip");
        } else {
            const HRESULT hr = web->add_NavigationStarting(static_cast<IUnknown*>(ns), &token);
            ns->Release();
            if (FAILED(hr)) {
                handlersOk = false;
                LogLine(L"[sponsor] add_NavigationStarting failed, hr=0x%08lx - GDI strip",
                        static_cast<unsigned long>(hr));
            }
        }
    }
    {
        INT64 token = 0;
        NavigationCompletedHandler* nc = new (std::nothrow) NavigationCompletedHandler(owner);
        if (nc == nullptr) {
            handlersOk = false;
            LogLine(L"[sponsor] NavigationCompleted handler allocation failed - GDI strip");
        } else {
            const HRESULT hr = web->add_NavigationCompleted(static_cast<IUnknown*>(nc), &token);
            nc->Release();
            if (FAILED(hr)) {
                handlersOk = false;
                LogLine(L"[sponsor] add_NavigationCompleted failed, hr=0x%08lx - GDI strip",
                        static_cast<unsigned long>(hr));
            }
        }
    }

    if (!handlersOk) {
        owner->Teardown();
        owner->Report(false);
        return S_OK;
    }

    RECT client;
    ::SetRect(&client, 0, 0, owner->rc.right - owner->rc.left,
              owner->rc.bottom - owner->rc.top);
    controller->put_Bounds(client);
    const std::wstring page = BuildPage();
    HRESULT nhr = S_OK;
#if defined(CD_WEBVIEW_HARNESS)
    if (owner->forceFirstNavigationFailure) {
        owner->forceFirstNavigationFailure = false;
        nhr = web->Navigate(L"file:///__game_optimizer_first_navigation_failure__.html");
    } else {
        nhr = web->NavigateToString(page.c_str());
    }
#else
    nhr = web->NavigateToString(page.c_str());
#endif
    if (FAILED(nhr)) {
        LogLine(L"[sponsor] NavigateToString failed, hr=0x%08lx - GDI strip",
                static_cast<unsigned long>(nhr));
        owner->Teardown();
        owner->Report(false);
        return S_OK;
    }

    return S_OK;
}

// THE HOST OWNS ITS OWN PIXELS, AND UNTIL 2026-09-09 IT PAINTED NONE OF THEM. That is the
// whole of the vertical-resize ghosting bug, so the reasoning is written down rather than
// left as an unexplained FillRect.
//
// [M] MEASURED, not deduced. Grow the Settings window 260 px, shrink it back, capture with
// PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT) - the window's OWN buffer, so nothing about the
// result is a screen-compositing artefact. The capture showed the taller layout's
// "Heavy mask:" label and its "Freq" combo still drawn inside the sponsor band, at the
// coordinates they had held while the window was tall. Filling THIS window's client area
// from outside the process, with nothing else changed, removed them and left the rendered
// sponsor page untouched. That is the artifact that identifies the owner.
//
// THE CHAIN, and every link is needed to produce the defect:
//
//   1. The Settings window is WS_CLIPCHILDREN, so its own WM_PAINT is clipped OUT of every
//      child rectangle - this one included. The parent therefore cannot repaint the band,
//      however hard it asks: RDW_ALLCHILDREN reaches the child, not the parent's ink under it.
//   2. This window painted nothing at all - hbrBackground was null, WM_ERASEBKGND returned 1
//      and there was no WM_PAINT case, so DefWindowProc merely validated the region.
//   3. The page is deliberately TRANSPARENT (put_DefaultBackgroundColor with A = 0, above),
//      so wherever its own markup does not draw, whatever is underneath shows through.
//   4. The band is anchored to the client BOTTOM, so shrinking the window moves this host UP
//      over rows the parent and its GDI children had drawn a moment earlier.
//
// So the stale rows had no owner: the parent was clipped out, this window declined, and the
// page was see-through. Painting the ground colour here gives them one. It cannot flicker the
// strip: the page is composited over this surface rather than into it, which is exactly what
// the probe above demonstrated when the fill left the rendered page intact.
//
// appBg, because that is the colour the Settings window's own background paints either side
// of the band - the strip sits on the window ground, not on a card - so a repaint of this
// rectangle is indistinguishable from the parent having painted it.
void PaintHostGround(HWND hwnd, HDC dc) {
    if (dc == nullptr) return;
    RECT rc;
    if (!::GetClientRect(hwnd, &rc)) return;
    // Created per call rather than cached in a static: this runs on a resize, not on a frame,
    // and a cached HBRUSH would be one more thing to own for the life of the process.
    HBRUSH br = ::CreateSolidBrush(theme::P().appBg);
    if (br == nullptr) return;
    ::FillRect(dc, &rc, br);
    ::DeleteObject(br);
}

LRESULT CALLBACK HostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WebSponsor* owner = reinterpret_cast<WebSponsor*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const CREATESTRUCTW* create = reinterpret_cast<const CREATESTRUCTW*>(lp);
        owner = static_cast<WebSponsor*>(create->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(owner));
    }
    if (owner != nullptr && msg == kBannerHostChanged) {
        PostBannerModel(owner);
        return 0;
    }
    if (owner != nullptr && msg == WM_SHOWWINDOW && owner->bannerToken != 0) {
        BannerHostVisible(owner->bannerToken, wp != FALSE);
    }
    // BOTH, and not one or the other. BeginPaint only sends WM_ERASEBKGND when the update
    // region was invalidated WITH an erase, so an erase-only handler would miss every
    // RDW_INVALIDATE that did not ask for one; and a paint-only handler would leave the
    // window flashing its previous contents between the erase and the paint. Each fills the
    // same rectangle with the same colour, so running both is idempotent.
    if (msg == WM_ERASEBKGND) {
        PaintHostGround(hwnd, reinterpret_cast<HDC>(wp));
        return 1;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = ::BeginPaint(hwnd, &ps);
        if (dc != nullptr) {
            PaintHostGround(hwnd, dc);
            ::EndPaint(hwnd, &ps);
        }
        return 0;
    }
    const LRESULT result = ::DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_NCDESTROY) ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return result;
}

void RegisterHostClass() {
    static bool done = false;
    if (done) return;
    done = true;
    WNDCLASSEXW wc;
    ::ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    // NULL ON PURPOSE, AND NO LONGER THE SAME STATEMENT IT USED TO BE: HostProc's
    // WM_ERASEBKGND fills the client area itself, from the live palette. A class brush is
    // fixed at registration time and this class is registered once for the life of the
    // process, so it could not follow a palette change; the handler can.
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kHostClass;
    ::RegisterClassExW(&wc);
}

// %LOCALAPPDATA%\GameOptimizer\webview2. It sits beside config.ini rather than in a temp
// folder so a user who wants the app gone can delete one directory and be done.
std::wstring UserDataFolder() {
    const std::wstring dir = GetConfigDir();
    if (dir.empty()) return std::wstring();
    std::wstring full = dir + L"\\webview2";
    ::CreateDirectoryW(full.c_str(), nullptr);
#if defined(CD_WEBVIEW_HARNESS)
    // The F1 negative case and the real capture must not race the same WebView2 profile while
    // the first controller is being torn down.
    full += g_forceFirstNavigationFailure ? L"\\harness-force-" : L"\\harness-normal-";
    full += std::to_wstring(::GetCurrentProcessId());
    ::CreateDirectoryW(full.c_str(), nullptr);
#endif
    return full;
}

}  // namespace

// ===========================================================================
// Public API.
// ===========================================================================
SIZE WebSponsorMinSize(int dpi) {
    // MulDiv rather than a float: it rounds to nearest and cannot overflow on the ranges dpi
    // takes, and it is what every other size in this project is scaled with. The window
    // minimum and theme::metric::kGap go through the SAME call, which is the only reason the
    // fit can be reasoned about in CSS px at all - see the budget block in
    // tools\gen-sponsor-html.py.
    //
    // cx is the FLOOR, not the width to draw at. SettingsLayout hands the host the whole
    // content row and only WM_GETMINMAXINFO cares about this number.
    if (dpi <= 0) dpi = 96;
    SIZE s;
    s.cx = ::MulDiv(kSponsorCssMinWidth, dpi, 96);
    s.cy = ::MulDiv(kSponsorCssHeight, dpi, 96);
    return s;
}

WebSponsor* WebSponsorCreate(HWND parent, const RECT& rc, WebSponsorReadyFn ready, void* user) {
    if (parent == nullptr) return nullptr;

    PFN_CreateEnv create = ResolveCreateEnv();
    if (create == nullptr) return nullptr;

    const std::wstring udf = UserDataFolder();
    if (udf.empty()) {
        LogLine(L"[sponsor] no writable user-data folder - using the GDI strip");
        return nullptr;
    }

    RegisterHostClass();

    WebSponsor* w = new (std::nothrow) WebSponsor();
    if (w == nullptr) return nullptr;
    w->parent = parent;
    w->rc = rc;
    w->ready = ready;
    w->user = user;
#if defined(CD_WEBVIEW_HARNESS)
    w->forceFirstNavigationFailure = g_forceFirstNavigationFailure;
    g_forceFirstNavigationFailure = false;
#endif

    // Created hidden. It is shown only once the page is actually rendering, so a failed
    // creation never leaves a hole where the strip should be.
    w->host = ::CreateWindowExW(0, kHostClass, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                                parent, nullptr, ::GetModuleHandleW(nullptr), w);
    if (w->host == nullptr) {
        LogLine(L"[sponsor] the webview host window could not be created, gle=%lu",
                ::GetLastError());
        w->Release();
        return nullptr;
    }
    w->bannerToken = BannerHostSubscribe(w->host, kBannerHostChanged);

    EnvironmentHandler* h = new (std::nothrow) EnvironmentHandler(w);
    if (h == nullptr) {
        w->Teardown();
        w->Release();
        return nullptr;
    }
    const HRESULT hr = create(nullptr, udf.c_str(), nullptr, static_cast<IUnknown*>(h));
    h->Release();
    if (FAILED(hr)) {
        LogLine(L"[sponsor] CreateCoreWebView2EnvironmentWithOptions failed, hr=0x%08lx - "
                L"using the GDI strip", static_cast<unsigned long>(hr));
        w->Teardown();
        w->Release();
        return nullptr;
    }
    return w;
}

void WebSponsorMove(WebSponsor* w, const RECT& rc) {
    if (w == nullptr || w->closed) return;
    w->DropQr();
    w->rc = rc;
    if (w->host != nullptr) {
        // Match settings.cpp's PosBatch: NOCOPYBITS prevents moved child pixels from ghosting.
        ::SetWindowPos(w->host, nullptr, rc.left, rc.top, rc.right - rc.left,
                       rc.bottom - rc.top,
                       SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    }
    if (w->controller != nullptr) {
        RECT client;
        ::SetRect(&client, 0, 0, rc.right - rc.left, rc.bottom - rc.top);
        w->controller->put_Bounds(client);
        w->controller->NotifyParentWindowPositionChanged();
    }
}

void WebSponsorSetStill(WebSponsor* w, bool still) {
    if (w == nullptr || w->closed || (w->still == still && w->stillSent)) return;
    w->still = still;
    ApplyStill(w);
}

void WebSponsorDestroy(WebSponsor* w) {
    if (w == nullptr) return;
    w->closed = true;
    w->ready = nullptr;      // no verdict after the owner has gone
    w->Teardown();
    w->Release();
}

HWND WebSponsorWindow(const WebSponsor* w) {
    return w == nullptr ? nullptr : w->host;
}

#if defined(CD_WEBVIEW_HARNESS)
void WebSponsorForceFirstNavigationFailureForTest() {
    g_forceFirstNavigationFailure = true;
}

bool WebSponsorCapturePreviewForTest(WebSponsor* w, const wchar_t* path) {
    if (w == nullptr || w->closed || w->webview == nullptr || path == nullptr || *path == L'\0') {
        return false;
    }
    IStream* stream = nullptr;
    if (FAILED(::SHCreateStreamOnFileEx(path, STGM_READWRITE | STGM_CREATE,
                                       FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream)) ||
        stream == nullptr) {
        return false;
    }
    w->testCaptureDone = false;
    w->testCaptureOk = false;
    HarnessCaptureHandler* handler = new (std::nothrow) HarnessCaptureHandler(w, stream);
    if (handler == nullptr) {
        stream->Release();
        return false;
    }
    const HRESULT hr = w->webview->CapturePreview(0, stream,
                                                  static_cast<IUnknown*>(handler));
    handler->Release();
    stream->Release();
    return SUCCEEDED(hr);
}

bool WebSponsorCaptureDoneForTest(const WebSponsor* w, bool* ok) {
    if (w == nullptr) return false;
    if (ok != nullptr) *ok = w->testCaptureOk;
    return w->testCaptureDone;
}

bool WebSponsorExecuteScriptForTest(WebSponsor* w, const wchar_t* script) {
    if (w == nullptr || w->closed || w->webview == nullptr || script == nullptr) return false;
    HarnessScriptHandler* handler = new (std::nothrow) HarnessScriptHandler(w);
    if (handler == nullptr) return false;
    w->testScriptDone = false;
    w->testScriptOk = false;
    const HRESULT hr = w->webview->ExecuteScript(script, static_cast<IUnknown*>(handler));
    handler->Release();
    return SUCCEEDED(hr);
}

bool WebSponsorScriptDoneForTest(const WebSponsor* w, bool* ok) {
    if (w == nullptr) return false;
    if (ok != nullptr) *ok = w->testScriptOk;
    return w->testScriptDone;
}

bool WebSponsorPostMessageForTest(WebSponsor* w, const wchar_t* json) {
    if (w == nullptr || w->closed || w->webview == nullptr || json == nullptr) return false;
    return SUCCEEDED(w->webview->PostWebMessageAsJson(json));
}
#endif

}  // namespace cd
