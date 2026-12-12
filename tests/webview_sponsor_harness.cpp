// Windows integration check for the production sponsor host and the installed WebView2 runtime.
// Include the host implementation so the test can drive its opaque controller without exposing
// any new API in the app.
#include "../src/webview_host.cpp"

#include <cstdio>

namespace {

struct ReadyState {
    unsigned reports = 0;
    bool ok = false;
};

template <typename Done>
bool PumpUntil(DWORD timeoutMs, Done done) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    do {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (done()) return true;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    } while (GetTickCount64() < deadline);
    return false;
}

class ObserveDeniedNavigation : public cd::HandlerBase<ObserveDeniedNavigation> {
public:
    explicit ObserveDeniedNavigation(cd::WebSponsor* sponsor)
        : HandlerBase(sponsor) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        return Qi(iid, cd::kIID_NavigationCompletedHandler, out);
    }

    virtual HRESULT STDMETHODCALLTYPE Invoke(cd::IWvWebView*, cd::IWvNavigationCompletedArgs* args) {
        BOOL success = TRUE;
        cancelled = args && SUCCEEDED(args->get_IsSuccess(&success)) && !success;
        completed = true;
        return S_OK;
    }

    bool completed = false;
    bool cancelled = false;
};

class ObserveDocument : public cd::HandlerBase<ObserveDocument> {
public:
    explicit ObserveDocument(cd::WebSponsor* sponsor) : HandlerBase(sponsor) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        const GUID handlerId = {0x49511172, 0xcc67, 0x4bca,
                                {0x99, 0x23, 0x13, 0x71, 0x12, 0xf4, 0xc4, 0xcc}};
        return Qi(iid, handlerId, out);
    }

    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, LPCWSTR json) {
        hasBanner = SUCCEEDED(hr) && json && std::wstring(json) == L"true";
        completed = true;
        return S_OK;
    }

    bool completed = false;
    bool hasBanner = false;
};

std::wstring CurrentSource(cd::IWvWebView* webview) {
    LPWSTR value = nullptr;
    const HRESULT hr = webview->get_Source(&value);
    std::wstring source;
    if (SUCCEEDED(hr) && value) source = value;
    CoTaskMemFree(value);
    return source;
}

bool PageSays(cd::WebSponsor* sponsor, const wchar_t* expression) {
    auto* answer = new ObserveDocument(sponsor);
    const HRESULT hr = sponsor->webview->ExecuteScript(expression, static_cast<IUnknown*>(answer));
    const bool yes = SUCCEEDED(hr) && PumpUntil(5000, [&] { return answer->completed; }) &&
                     answer->hasBanner;
    answer->Release();
    return yes;
}

// The strip runs, stands still with nothing left animating, and runs again.
bool VerifyStill(cd::WebSponsor* sponsor) {
    const wchar_t* running =
        L"document.getElementById('h').shadowRoot.getAnimations()"
        L".some(a => a.playState === 'running')";
    const std::wstring none = std::wstring(L"!(") + running + L")";
    // main asked for still before the page existed, as for a window opened behind a game.
    const bool early = PageSays(sponsor, none.c_str());
    cd::WebSponsorSetStill(sponsor, false);
    const bool live = PageSays(sponsor, running);
    cd::WebSponsorSetStill(sponsor, true);
    const bool still = PageSays(sponsor, none.c_str());
    cd::WebSponsorSetStill(sponsor, false);
    const bool again = PageSays(sponsor, running);
    const bool passed = early && live && still && again;
    std::printf("WEBVIEW STILL %s early=%d live=%d still=%d again=%d\n", passed ? "PASS" : "FAIL",
                early, live, still, again);
    return passed;
}

int Verify(cd::WebSponsor* sponsor, ReadyState& ready) {
    if (!sponsor || !PumpUntil(15000, [&] { return ready.reports != 0; }) ||
        !ready.ok || !cd::WebSponsorWindow(sponsor) || !sponsor->webview) {
        std::printf("WEBVIEW INIT FAIL reports=%u ready=%d\n", ready.reports, ready.ok);
        return 1;
    }
    std::puts("WEBVIEW INIT PASS");

    auto* document = new ObserveDocument(sponsor);
    const HRESULT script = sponsor->webview->ExecuteScript(
        L"document.readyState === 'complete' && "
        L"!!document.getElementById('h')?.shadowRoot?.querySelector('.shell .go-row')",
        static_cast<IUnknown*>(document));
    const bool loaded = SUCCEEDED(script) && PumpUntil(5000, [&] { return document->completed; }) &&
                        document->hasBanner;
    document->Release();
    std::puts(loaded ? "WEBVIEW DOM PASS built-in sponsor document loaded" : "WEBVIEW DOM FAIL");
    if (!loaded) return 5;
    if (!VerifyStill(sponsor)) return 6;

    const std::wstring original = CurrentSource(sponsor->webview);
    auto* observed = new ObserveDeniedNavigation(sponsor);
    INT64 token = 0;
    const HRESULT added = sponsor->webview->add_NavigationCompleted(
        static_cast<IUnknown*>(observed), &token);
    const bool requested = SUCCEEDED(added) &&
        SUCCEEDED(sponsor->webview->Navigate(L"data:text/plain,blocked"));
    const bool completed = requested && PumpUntil(5000, [&] { return observed->completed; });
    const bool passed = completed && observed->cancelled && ready.reports == 1 &&
                        cd::WebSponsorWindow(sponsor) && sponsor->webview && !original.empty() &&
                        CurrentSource(sponsor->webview) == original;
    if (SUCCEEDED(added) && sponsor->webview)
        sponsor->webview->remove_NavigationCompleted(token);
    observed->Release();
    std::puts(passed ? "WEBVIEW CANCEL PASS original panel still present"
                     : "WEBVIEW CANCEL FAIL");
    return passed ? 0 : 2;
}

}  // namespace

int main() {
    if (FAILED(OleInitialize(nullptr))) return 3;
    HWND parent = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
                                  WS_POPUP, -32000, -32000, 1000, 210,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!parent) {
        OleUninitialize();
        return 4;
    }
    ReadyState ready;
    RECT bounds = {0, 0, 1000, 210};
    cd::WebSponsor* sponsor = cd::WebSponsorCreate(parent, bounds, [](void* context, bool ok) {
        auto& state = *static_cast<ReadyState*>(context);
        ++state.reports;
        state.ok = ok;
    }, &ready);
    cd::WebSponsorSetStill(sponsor, true);
    const int result = Verify(sponsor, ready);
    cd::WebSponsorDestroy(sponsor);
    DestroyWindow(parent);
    OleUninitialize();
    return result;
}
