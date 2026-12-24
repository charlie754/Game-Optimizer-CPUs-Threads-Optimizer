// Game Optimizer - the Settings window, the running-process picker and the exe browser.
//
// No .rc dialog templates: every window here is built with CreateWindowExW out of the
// stock control classes, every coordinate is scaled by GetDpiForWindow()/96 and the font
// comes from SPI_GETNONCLIENTMETRICS, so 150% desktop scaling stays legible.
//
// The Settings window is MODELESS and single-instance. Because it is modeless the host
// message loop owns dispatch, and this file cannot assume the host calls
// IsDialogMessageW for it - so it installs a thread-local WH_GETMESSAGE hook that does
// exactly that for its own children and nothing else. Tab/Enter/Escape then behave.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <tlhelp32.h>
// WIN32_LEAN_AND_MEAN keeps windows.h from pulling this in, and the version label needs it.
#include <winver.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "ui.h"
#include "bgpause_text.h"
#include "lang.h"
#include "util.h"
#include "applier.h"
#include "config.h"
#include "dpc_monitor.h"
#include "engine.h"
#include "gpuwindow.h"
#include "irq_policy.h"
#include "mask_edit.h"
#include "procwatch.h"
#include "settings_environment.h"
#include "settings_heavy_order.h"
#include "settings_merge.h"
#include "settings_pages.h"
#include "settings_warning.h"
#include "sponsor.h"
#include "theme.h"
#include "theme_geom.h"
#include "topology.h"
#include "version_label.h"
#include "webview_host.h"

namespace cd {

namespace {

// ---------------------------------------------------------------------------
// Shared plumbing
// ---------------------------------------------------------------------------

void EnsureCommonControls() {
    static bool done = false;
    if (done) return;
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    // ICC_TAB_CLASSES is what registers TOOLTIPS_CLASS - the two (i) icons on the Profiles
    // page hang their hover text off one. Comctl32 v6 registers it on load anyway; asking
    // for it explicitly costs nothing and does not depend on that staying true.
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_TAB_CLASSES;
    InitCommonControlsEx(&icc);
    done = true;
}

int DpiOf(HWND h) {
    UINT d = h ? GetDpiForWindow(h) : 0;
    if (d == 0) d = GetDpiForSystem();
    if (d == 0) d = 96;
    return static_cast<int>(d);
}

// THE VERSION IN THE CORNER OF THE SETTINGS WINDOW, read from THIS binary's own resource.
//
// GetModuleFileNameW(nullptr) is the running .exe, so the label reports what the process
// actually is - not what a header said it was when some translation unit was compiled.
// src\GameOptimizer.rc stays the one place the number is written down, and there is no
// second representation of it anywhere in the C++ to drift out of step.
//
// EVERY FAILURE PATH RETURNS AN EMPTY STRING, and the caller draws nothing for an empty
// string. A stripped resource, a truncated buffer, a VerQueryValue that hands back the wrong
// length, a signature that is not VS_FFI_SIGNATURE: none of them are worth a message box and
// none of them may produce a guess. A missing version is harmless; a wrong one is not.
std::wstring ReadOwnVersionLabel() {
    wchar_t path[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(
                                           sizeof(path) / sizeof(path[0])));
    // n == capacity means the name was TRUNCATED (and on older Windows is not even
    // terminated), so this is a failure and not a long path we can still use.
    if (n == 0 || n >= sizeof(path) / sizeof(path[0])) return std::wstring();

    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &ignored);
    if (size == 0) return std::wstring();

    std::vector<BYTE> buf(size);
    if (!GetFileVersionInfoW(path, 0, size, buf.data())) return std::wstring();

    void* fixed = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\", &fixed, &len)) return std::wstring();
    if (fixed == nullptr || len < sizeof(VS_FIXEDFILEINFO)) return std::wstring();

    const VS_FIXEDFILEINFO* ffi = static_cast<const VS_FIXEDFILEINFO*>(fixed);
    if (ffi->dwSignature != 0xFEEF04BDu) return std::wstring();   // VS_FFI_SIGNATURE

    return FormatVersionLabel(ffi->dwFileVersionMS, ffi->dwFileVersionLS);
}

HFONT MakeUiFont(int dpi, bool bold) {
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof(lf));
    NONCLIENTMETRICSW ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        lf = ncm.lfMessageFont;
    } else {
        lf.lfHeight = -12;
        lf.lfCharSet = DEFAULT_CHARSET;
        lstrcpynW(lf.lfFaceName, L"Segoe UI", LF_FACESIZE);
    }
    UINT sys = GetDpiForSystem();
    if (sys == 0) sys = 96;
    lf.lfHeight = MulDiv(lf.lfHeight, dpi, static_cast<int>(sys));
    if (bold) lf.lfWeight = FW_SEMIBOLD;
    return CreateFontIndirectW(&lf);
}

struct FontApply { HFONT f; };

BOOL CALLBACK ApplyFontProc(HWND child, LPARAM lp) {
    const FontApply* fa = reinterpret_cast<const FontApply*>(lp);
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(fa->f), TRUE);
    return TRUE;
}

HWND Mk(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int id,
        DWORD exStyle = 0) {
    return CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
                           0, 0, 10, 10, parent,
                           reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
                           reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE)),
                           nullptr);
}

std::wstring GetText(HWND h) {
    if (!h) return std::wstring();
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return std::wstring();
    std::vector<wchar_t> buf(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(h, buf.data(), n + 1);
    return std::wstring(buf.data());
}

// tmHeight of the font a control actually draws with (its WM_GETFONT), in device pixels.
// `dc` may be null, in which case the control's own DC is borrowed for the measurement.
// Returns 0 when nothing can be measured; callers treat that as "keep the old geometry".
int ControlTextHeight(HWND ctl, HDC dc) {
    if (!ctl) return 0;
    HDC own = nullptr;
    if (!dc) {
        own = GetDC(ctl);
        dc = own;
    }
    if (!dc) return 0;
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(ctl, WM_GETFONT, 0, 0));
    HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
    TEXTMETRICW tm;
    ZeroMemory(&tm, sizeof(tm));
    const int h = GetTextMetricsW(dc, &tm) ? static_cast<int>(tm.tmHeight) : 0;
    if (old && old != HGDI_ERROR) SelectObject(dc, old);
    if (own) ReleaseDC(ctl, own);
    return h;
}

// THE PAINTED INPUT BOX AROUND A SINGLE-LINE EDIT (review W2-S, 2026-12-06). `box` is the
// rectangle the EDIT used to occupy, in parent client coordinates; the EDIT itself moves to
// theme::InputEditRect inside it so its text is vertically centred, and the parent paints the
// rounded frame in the band between the two (theme::DrawInputChrome). Returns where the EDIT
// goes. With no measurable font the EDIT simply keeps the whole box, which is today's look.
RECT InputEditPlacement(HWND edit, HDC dc, const RECT& box, int dpi) {
    const int th = ControlTextHeight(edit, dc);
    if (th <= 0) return box;
    return theme::InputEditRect(box, th, dpi);
}

// The box's border shows focus and the disabled state, and it is the PARENT's paint - so a
// focus change or an enable change has to invalidate the parent over the box. Inflated by 2 px
// so the whole rounded frame is included. No erase: the frame is repainted over itself in the
// same shape, and the picker window is not WS_CLIPCHILDREN, so an erase there would reach the
// EDIT's own pixels.
void InvalidateInputBox(HWND parent, const RECT& box) {
    if (!parent || IsRectEmpty(&box)) return;
    RECT r = box;
    InflateRect(&r, 2, 2);
    InvalidateRect(parent, &r, FALSE);
}

// A click on the painted margin of an input box lands on the PARENT, because the EDIT now sits
// inside the box; it focuses the EDIT, as a click there did when the EDIT filled the box
// (Council round 1, 2026-12-06). The caret goes to the end of the text. `lp` is the parent's
// WM_LBUTTONDOWN lParam. Returns whether the click was in the box.
bool FocusInputBoxAt(HWND edit, const RECT& box, LPARAM lp) {
    if (!edit || IsRectEmpty(&box) || !IsWindowVisible(edit) || !IsWindowEnabled(edit))
        return false;
    POINT pt;
    pt.x = static_cast<short>(LOWORD(lp));
    pt.y = static_cast<short>(HIWORD(lp));
    if (!PtInRect(&box, pt)) return false;
    SetFocus(edit);
    const int end = GetWindowTextLengthW(edit);
    SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(end), static_cast<LPARAM>(end));
    return true;
}

constexpr UINT_PTR kSearchSubclassId = 4;
constexpr wchar_t kSearchPlaceholder[] = L"Search games...";

void DrawSearchPlaceholder(HWND h, HDC dc) {
    RECT rc;
    if (!GetClientRect(h, &rc)) return;
    // The formatting rectangle's left edge is where typed text starts.
    RECT fmt = rc;
    SendMessageW(h, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&fmt));
    if (fmt.left > rc.left && fmt.left < rc.right) rc.left = fmt.left;
    const HFONT font = reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0));
    const HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
    const int oldMode = SetBkMode(dc, TRANSPARENT);
    const COLORREF oldColour = SetTextColor(dc, theme::P().textDim);
    ::DrawTextW(dc, L(PickerSearchPlaceholder), -1, &rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SetTextColor(dc, oldColour);
    SetBkMode(dc, oldMode);
    if (oldFont) SelectObject(dc, oldFont);
}

LRESULT CALLBACK SearchEditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id,
                                DWORD_PTR ref) {
    (void)ref;
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, SearchEditProc, id);
        return DefSubclassProc(h, msg, wp, lp);
    }
    const LRESULT r = DefSubclassProc(h, msg, wp, lp);
    // WM_SETTEXT too: ClearProfileFilter empties the box while it is unfocused, and the EDIT
    // may redraw that change itself rather than through WM_PAINT, which would leave the box
    // blank with no placeholder until the next repaint (Council round 4).
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_SETTEXT) {
        InvalidateRect(h, nullptr, TRUE);
    } else if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && GetWindowTextLengthW(h) == 0 &&
               GetFocus() != h) {
        // WM_PRINTCLIENT hands over the DC to print into (a capture that does not go through
        // the screen); WM_PAINT has already drawn to the screen, so the placeholder follows it.
        if (msg == WM_PRINTCLIENT) {
            if (wp) DrawSearchPlaceholder(h, reinterpret_cast<HDC>(wp));
        } else if (HDC dc = GetDC(h)) {
            DrawSearchPlaceholder(h, dc);
            ReleaseDC(h, dc);
        }
    }
    return r;
}

bool IsChecked(HWND h) {
    return h && SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void SetChecked(HWND h, bool on) {
    if (h) SendMessageW(h, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
}

// SplitLines / JoinLines were removed with the heavy-apps EDIT they existed for. The heavy
// list is a LISTBOX now, so its two directions are HeavyItems / SetHeavyItems and there is no
// CRLF blob to split any more.

// ---------------------------------------------------------------------------
// Running process enumeration (shared by the picker)
// ---------------------------------------------------------------------------

struct ProcRow {
    DWORD pid = 0;
    std::wstring name;
    std::wstring title;
    bool hasWindow = false;
    // Machine-wide CPU%, i.e. Task Manager's convention: 100.0 is every logical processor.
    // Filled from a ProcessSnapshot DELTA - it is 0 for every row until a second snapshot
    // exists, which is why the picker prints "-" rather than "0%" until then.
    double cpu = 0.0;
};

BOOL CALLBACK CollectTitlesProc(HWND h, LPARAM lp) {
    if (!IsWindowVisible(h)) return TRUE;
    if (GetWindow(h, GW_OWNER) != nullptr) return TRUE;
    wchar_t buf[256];
    int n = GetWindowTextW(h, buf, 256);
    if (n <= 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == 0) return TRUE;
    std::map<DWORD, std::wstring>* m = reinterpret_cast<std::map<DWORD, std::wstring>*>(lp);
    if (m->find(pid) == m->end()) (*m)[pid] = buf;
    return TRUE;
}

// CPU DESCENDING is the primary key now: the processes a user opens this dialog to find are
// the busy ones, and burying them under an alphabetical list of services is what made the
// list hard to use. Everything else is unchanged and becomes the tie-break - which also means
// the FIRST second, when no delta has been measured yet and every figure is exactly 0, still
// orders the list windowed-first exactly as it did before.
bool ProcRowLess(const ProcRow& a, const ProcRow& b) {
    if (a.cpu != b.cpu) return a.cpu > b.cpu;
    if (a.hasWindow != b.hasWindow) return a.hasWindow;
    std::wstring an = ToLower(a.name), bn = ToLower(b.name);
    if (an != bn) return an < bn;
    return a.pid < b.pid;
}

std::vector<ProcRow> EnumerateProcesses() {
    std::map<DWORD, std::wstring> titles;
    EnumWindows(CollectTitlesProc, reinterpret_cast<LPARAM>(&titles));

    std::vector<ProcRow> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe;
        ZeroMemory(&pe, sizeof(pe));
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (pe.th32ProcessID == 0 || pe.th32ProcessID == 4) continue;
                ProcRow r;
                r.pid = pe.th32ProcessID;
                r.name = pe.szExeFile;
                std::map<DWORD, std::wstring>::const_iterator it = titles.find(r.pid);
                if (it != titles.end()) {
                    r.title = it->second;
                    r.hasWindow = true;
                }
                out.push_back(r);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }
    std::sort(out.begin(), out.end(), ProcRowLess);
    return out;
}

// ---------------------------------------------------------------------------
// PickRunningProcess - a modal LISTVIEW with a live filter
// ---------------------------------------------------------------------------

enum : int {
    IDC_PK_FILTER = 1200,
    IDC_PK_LIST,
    IDC_PK_HINT
};

struct PickerState {
    std::vector<ProcRow> all;
    std::vector<size_t>  shown;
    HWND hFilterLabel = nullptr;
    HWND hFilter = nullptr;
    // The painted input box around hFilter, in this window's client coordinates. PickerLayout
    // sets it; WM_PAINT draws theme::DrawInputChrome there. Empty until the first layout.
    RECT filterBox = { 0, 0, 0, 0 };
    HWND hList = nullptr;
    HWND hHint = nullptr;
    HWND hOk = nullptr;
    HWND hCancel = nullptr;
    HFONT font = nullptr;
    int dpi = 96;
    std::wstring result;
    bool done = false;

    // ---- Live CPU% -----------------------------------------------------------
    // The SAME path the Heavy apps meters use in the Settings window
    // (SettingsState::cpuSnap / RefreshCpuTable): one ProcessSnapshot per interval, and the
    // percentage is the CPU-time delta between consecutive snapshots. That path opens
    // processes with PROCESS_QUERY_LIMITED_INFORMATION and nothing wider.
    ProcessSnapshot snap;
    bool tookOne = false;   // a snapshot exists, so the next Take has a predecessor
    bool haveCpu = false;   // a DELTA exists, so the figures mean something
};

const wchar_t kPickerClass[] = L"GameOptimizerPicker";
const UINT_PTR kPickerTimer = 1;
const int kPickerSampleMs = 1000;

enum : int { PK_COL_PID = 0, PK_COL_NAME, PK_COL_CPU, PK_COL_TITLE, PK_COL_COUNT };

// The pid currently selected, or 0. Read BEFORE re-sampling: `shown` indexes the CURRENT
// `all`, and re-sampling replaces `all` wholesale.
DWORD PickerSelectedPid(const PickerState* st) {
    if (!st->hList) return 0;
    const int sel = ListView_GetNextItem(st->hList, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= static_cast<int>(st->shown.size())) return 0;
    const size_t i = st->shown[static_cast<size_t>(sel)];
    if (i >= st->all.size()) return 0;
    return st->all[i].pid;
}

// Re-enumerates the process list and re-samples CPU. The FIRST call has no predecessor, so
// every cpuPercent in it is 0 BY CONSTRUCTION - that is a real "not measured yet", not a
// claim that nothing is busy, which is why haveCpu only becomes true on the second call and
// the column prints "-" until then.
void PickerSample(PickerState* st) {
    ProcessSnapshot next;
    // The last argument is the auto-pin threshold, which only drives ProcInfo::
    // aboveThresholdTicks. Nothing here reads that, so 100 is passed rather than a figure
    // this dialog would have to invent.
    if (!next.Take(st->tookOne ? &st->snap : nullptr, kPickerSampleMs,
                   GetTotalLogicalProcessors(), 100)) {
        return;   // transient enumeration failure; keep the previous table rather than zeroing
    }
    const bool hadPrev = st->tookOne;
    st->snap = next;
    st->tookOne = true;
    if (hadPrev) st->haveCpu = true;

    // The window titles still come from EnumWindows, which a ProcessSnapshot does not carry.
    std::vector<ProcRow> rows = EnumerateProcesses();
    if (rows.empty()) return;
    const std::map<DWORD, ProcInfo>& all = st->snap.All();
    for (size_t i = 0; i < rows.size(); ++i) {
        std::map<DWORD, ProcInfo>::const_iterator it = all.find(rows[i].pid);
        if (it == all.end()) continue;
        double v = it->second.cpuPercent;
        if (v < 0.0) v = 0.0;
        if (v > 100.0) v = 100.0;
        rows[i].cpu = v;
    }
    std::sort(rows.begin(), rows.end(), ProcRowLess);
    st->all.swap(rows);
}

// `keepPid` is the process to re-select afterwards, from PickerSelectedPid. The list re-sorts
// by CPU on every tick, so a row index means something different each second and restoring
// the ROW would move the selection onto a stranger.
void PickerFill(PickerState* st, DWORD keepPid) {
    std::wstring flt = ToLower(Trim(GetText(st->hFilter)));
    SendMessageW(st->hList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(st->hList);
    st->shown.clear();
    wchar_t cell[512];
    int reselect = -1;
    for (size_t i = 0; i < st->all.size(); ++i) {
        const ProcRow& r = st->all[i];
        if (!flt.empty()) {
            std::wstring hay = ToLower(r.name) + L" " + ToLower(r.title);
            if (hay.find(flt) == std::wstring::npos) continue;
        }
        int row = static_cast<int>(st->shown.size());
        wsprintfW(cell, L"%lu", static_cast<unsigned long>(r.pid));
        LVITEMW it;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT;
        it.iItem = row;
        it.iSubItem = PK_COL_PID;
        it.pszText = cell;
        ListView_InsertItem(st->hList, &it);
        lstrcpynW(cell, r.name.c_str(), 512);
        ListView_SetItemText(st->hList, row, PK_COL_NAME, cell);
        // NOT MEASURED YET AND IDLE ARE DIFFERENT STATES. Before the second snapshot exists
        // there is no delta at all, and printing "0%" would assert every process on the
        // machine is quiet - which is a claim, not an observation.
        if (st->haveCpu)
            wsprintfW(cell, L"%d%%", static_cast<int>(r.cpu + 0.5));
        else
            lstrcpynW(cell, L"-", 512);
        ListView_SetItemText(st->hList, row, PK_COL_CPU, cell);
        lstrcpynW(cell, r.title.c_str(), 512);
        ListView_SetItemText(st->hList, row, PK_COL_TITLE, cell);
        if (keepPid != 0 && r.pid == keepPid) reselect = row;
        st->shown.push_back(i);
    }
    if (reselect >= 0) {
        ListView_SetItemState(st->hList, reselect, LVIS_SELECTED | LVIS_FOCUSED,
                              LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(st->hList, reselect, FALSE);
    }
    SendMessageW(st->hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(st->hList, nullptr, TRUE);

    wchar_t hint[160];
    wsprintfW(hint,
              st->haveCpu
                  ? L(PickerHintWithCpu)
                  : L(PickerHintNoCpu),
              static_cast<int>(st->shown.size()), static_cast<int>(st->all.size()));
    SetWindowTextW(st->hHint, hint);
}

void PickerLayout(PickerState* st, HWND hwnd) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int cw = rc.right - rc.left;
    const int ch = rc.bottom - rc.top;
    const int dpi = st->dpi;
    const int M = MulDiv(10, dpi, 96);
    const int RH = MulDiv(23, dpi, 96);
    const int BW = MulDiv(90, dpi, 96);
    const int LBLW = MulDiv(44, dpi, 96);

    int y = M;
    MoveWindow(st->hFilterLabel, M, y + MulDiv(4, dpi, 96), LBLW, RH, TRUE);
    // The rect the filter EDIT used to fill is now its painted input box; the EDIT sits
    // inside it with its text vertically centred (see InputEditPlacement).
    SetRect(&st->filterBox, M + LBLW, y, cw - M, y + RH);
    {
        const RECT er = InputEditPlacement(st->hFilter, nullptr, st->filterBox, dpi);
        MoveWindow(st->hFilter, er.left, er.top, er.right - er.left, er.bottom - er.top, TRUE);
    }
    InvalidateRect(hwnd, nullptr, TRUE);
    y += RH + MulDiv(6, dpi, 96);

    int footer = RH + M;
    int hintH = MulDiv(18, dpi, 96);
    int listH = ch - y - footer - hintH - MulDiv(6, dpi, 96) - M;
    if (listH < MulDiv(60, dpi, 96)) listH = MulDiv(60, dpi, 96);
    MoveWindow(st->hList, M, y, cw - 2 * M, listH, TRUE);
    y += listH + MulDiv(3, dpi, 96);
    MoveWindow(st->hHint, M, y, cw - 2 * M, hintH, TRUE);

    int by = ch - M - RH;
    MoveWindow(st->hCancel, cw - M - BW, by, BW, RH, TRUE);
    MoveWindow(st->hOk, cw - M - 2 * BW - MulDiv(6, dpi, 96), by, BW, RH, TRUE);

    // Give the title column whatever is left over. CPU% is a fixed narrow right-aligned
    // column: it holds at most "100%", and letting it stretch would push the title off.
    int w0 = MulDiv(64, dpi, 96);
    int w1 = MulDiv(190, dpi, 96);
    int wc = MulDiv(64, dpi, 96);
    int total = cw - 2 * M - GetSystemMetrics(SM_CXVSCROLL) - MulDiv(4, dpi, 96);
    int w2 = total - w0 - w1 - wc;
    if (w2 < MulDiv(80, dpi, 96)) w2 = MulDiv(80, dpi, 96);
    ListView_SetColumnWidth(st->hList, PK_COL_PID, w0);
    ListView_SetColumnWidth(st->hList, PK_COL_NAME, w1);
    ListView_SetColumnWidth(st->hList, PK_COL_CPU, wc);
    ListView_SetColumnWidth(st->hList, PK_COL_TITLE, w2);
}

void PickerAccept(PickerState* st) {
    int sel = ListView_GetNextItem(st->hList, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= static_cast<int>(st->shown.size())) return;
    st->result = st->all[st->shown[static_cast<size_t>(sel)]].name;
    st->done = true;
}

// ---------------------------------------------------------------------------
// Dark theming for the picker
// ---------------------------------------------------------------------------
// Everything else in this app goes dark through WM_CTLCOLOR* and owner-draw. The LISTVIEW
// answers NEITHER of those: it ignores WM_CTLCOLOR entirely, and its HEADER is a separate
// child window parented by the LIST VIEW, not by this dialog, so a notification the header
// sends never reaches here on its own. Three documented mechanisms cover it:
//
//   1. LVM_SETBKCOLOR / LVM_SETTEXTBKCOLOR / LVM_SETTEXTCOLOR for the list's own surface,
//      including the empty band below the last row.
//   2. NM_CUSTOMDRAW on the LIST for the rows. Colour messages alone are not enough: the
//      theme engine draws a SELECTED row as a light bar and pays no attention to the text
//      background colour, so near-white text on it is unreadable. The row is drawn here and
//      the default is skipped.
//   3. NM_CUSTOMDRAW on the HEADER, reached by subclassing the list view purely to intercept
//      that one notification on its way to the list's own window procedure. Everything else
//      passes straight through, so column sizing, sorting clicks and HDN_* are untouched.
//      That subclass is theme::InstallDarkListHeader, shared with the First Run wizard's list.
//
// The undocumented uxtheme ordinals (SetPreferredAppMode / AllowDarkModeForWindow) are NOT
// used, for the reason recorded at the top of src\theme.h: they shift between Windows builds.
// The list's SCROLL BAR is darkened by theme::ApplyDarkScrollbars, the documented
// SetWindowTheme route (light again on a Windows without that theme class). The report-mode
// "unfolding" tooltip for a truncated cell stays light - nothing documented recolours it.
// CPU% is a number and is right-aligned in the header and in the rows alike. This mirrors the
// LVCFMT_RIGHT the column was created with; the custom draw does the alignment itself now, so
// the two have to agree.
bool PickerColumnIsRight(int col) { return col == PK_COL_CPU; }

// Fills rc with one solid colour. Every fill here is a flat colour, so a cached pen/brush
// layer would buy nothing over the two calls.
void PickerFillRect(HDC dc, const RECT& rc, COLORREF colour) {
    HBRUSH b = CreateSolidBrush(colour);
    if (!b) return;
    FillRect(dc, &rc, b);
    DeleteObject(b);
}

// One row, all four columns. The row rectangle and the per-column rectangles come from the
// control itself, so a column the user has resized or a horizontally scrolled list stays
// correct without this code tracking either.
void PickerDrawRow(PickerState* st, const NMLVCUSTOMDRAW* cd) {
    if (!st || !st->hList || !cd || !cd->nmcd.hdc) return;
    HWND hList = st->hList;
    HDC dc = cd->nmcd.hdc;
    const int item = static_cast<int>(cd->nmcd.dwItemSpec);
    RECT row;
    if (!ListView_GetItemRect(hList, item, &row, LVIR_BOUNDS)) return;

    const theme::Palette& p = theme::P();
    const UINT state = ListView_GetItemState(hList, item, LVIS_SELECTED | LVIS_FOCUSED);
    const bool selected = (state & LVIS_SELECTED) != 0;
    PickerFillRect(dc, row, selected ? p.cardBgAlt : p.cardBg);

    const int pad = theme::Dp(6, st->dpi);
    const int saved = SaveDC(dc);
    HFONT f = reinterpret_cast<HFONT>(SendMessageW(hList, WM_GETFONT, 0, 0));
    if (f) SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    wchar_t buf[512];
    for (int c = 0; c < PK_COL_COUNT; ++c) {
        RECT cr;
        if (c == 0) {
            // LVM_GETSUBITEMRECT with iSubItem 0 answers with the WHOLE row, so column 0 is
            // the row rect clipped to its own width instead.
            cr = row;
            cr.right = cr.left + ListView_GetColumnWidth(hList, 0);
        } else if (!ListView_GetSubItemRect(hList, item, c, LVIR_BOUNDS, &cr)) {
            continue;
        }
        if (cr.right - cr.left <= 2 * pad) continue;
        buf[0] = L'\0';
        ListView_GetItemText(hList, item, c, buf, 512);
        if (buf[0] == L'\0') continue;
        RECT tr = cr;
        tr.left += pad;
        tr.right -= pad;
        // The window title is context, not the identity the user is picking, so it stays a
        // step quieter - except on the selected row, where one colour reads best.
        SetTextColor(dc, (!selected && c == PK_COL_TITLE) ? p.textSecondary : p.textPrimary);
        DrawTextW(dc, buf, -1, &tr,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
                      (PickerColumnIsRight(c) ? DT_RIGHT : DT_LEFT));
    }
    if (saved) RestoreDC(dc, saved);

    // The default focus rectangle went with the default drawing, and keyboard users need to
    // see which row the arrow keys are on.
    if ((state & LVIS_FOCUSED) != 0 && GetFocus() == hList) {
        HBRUSH fr = CreateSolidBrush(p.borderStrong);
        if (fr) {
            FrameRect(dc, &row, fr);
            DeleteObject(fr);
        }
    }
}

// A 1px themed outline just OUTSIDE a child, drawn by the parent. It replaces the
// WS_EX_CLIENTEDGE the filter box and the list used to carry: that edge is drawn by the theme
// engine in the user's OS light/dark preference and cannot be recoloured, which left a pale
// rectangle around both dark controls.
void PickerFrameChild(HDC dc, HWND parent, HWND child, COLORREF colour) {
    if (!parent || !child || !IsWindowVisible(child)) return;
    RECT rc;
    GetWindowRect(child, &rc);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&rc), 2);
    InflateRect(&rc, 1, 1);
    HBRUSH b = CreateSolidBrush(colour);
    if (!b) return;
    FrameRect(dc, &rc, b);
    DeleteObject(b);
}

LRESULT CALLBACK PickerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PickerState* st =
        reinterpret_cast<PickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            break;
        }
        case WM_CREATE: {
            st = reinterpret_cast<PickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            st->dpi = DpiOf(hwnd);
            st->font = MakeUiFont(st->dpi, false);
            // The title bar and the frame, by the same documented DWM route the Settings
            // window uses. Everything inside is painted below.
            theme::ApplyDarkFrame(hwnd);

            st->hFilterLabel = Mk(hwnd, L"STATIC", L(PickerFilterLabel), SS_LEFT, -1);
            // No WS_EX_CLIENTEDGE on either of these: that edge is drawn by the theme engine
            // in the OS light/dark preference and no documented call recolours it, so it left
            // a pale rectangle around a dark control. PickerFrameChild draws ours instead.
            st->hFilter = Mk(hwnd, L"EDIT", L"", ES_AUTOHSCROLL, IDC_PK_FILTER);
            st->hList = Mk(hwnd, WC_LISTVIEWW, L"",
                           LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
                           IDC_PK_LIST);
            theme::ApplyDarkScrollbars(st->hList);
            st->hHint = Mk(hwnd, L"STATIC", L"", SS_LEFT, IDC_PK_HINT);
            // BS_OWNERDRAW and BS_DEFPUSHBUTTON share the low style nibble, so Select cannot
            // be both - the same trade the Settings window's OK button makes. Enter still
            // reaches IDOK: IsDialogMessageW falls back to it when the window reports no
            // default id, and RunModalLoop calls IsDialogMessageW on every message.
            st->hOk = Mk(hwnd, L"BUTTON", L(PickerButtonSelect), BS_OWNERDRAW | WS_TABSTOP, IDOK);
            st->hCancel = Mk(hwnd, L"BUTTON", L(PickerButtonCancel), BS_OWNERDRAW | WS_TABSTOP,
                             IDCANCEL);

            ListView_SetExtendedListViewStyle(st->hList,
                                              LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            // The list view's own surface. These three are the ONLY documented route to it:
            // it does not answer WM_CTLCOLOR*. The rows are drawn in NM_CUSTOMDRAW, but these
            // still matter for the empty band under the last row and while a filter matches
            // nothing at all.
            ListView_SetBkColor(st->hList, theme::P().cardBg);
            ListView_SetTextBkColor(st->hList, theme::P().cardBg);
            ListView_SetTextColor(st->hList, theme::P().textPrimary);
            LVCOLUMNW col;
            ZeroMemory(&col, sizeof(col));
            // LVCF_FMT has to be in the mask or LVCOLUMN::fmt is ignored, and column 0 of a
            // report-mode list view is always left-aligned whatever is asked for - which is
            // why CPU% is column 2 and not column 0.
            col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM | LVCF_FMT;
            LPWSTR h0 = const_cast<LPWSTR>(L(PickerColumnPid));
            col.pszText = h0; col.cx = 60; col.iSubItem = PK_COL_PID;
            col.fmt = LVCFMT_LEFT;
            ListView_InsertColumn(st->hList, PK_COL_PID, &col);
            LPWSTR h1 = const_cast<LPWSTR>(L(PickerColumnProcess));
            col.pszText = h1; col.cx = 180; col.iSubItem = PK_COL_NAME;
            col.fmt = LVCFMT_LEFT;
            ListView_InsertColumn(st->hList, PK_COL_NAME, &col);
            LPWSTR hc = const_cast<LPWSTR>(L(PickerColumnCpu));
            col.pszText = hc; col.cx = 64; col.iSubItem = PK_COL_CPU;
            col.fmt = LVCFMT_RIGHT;
            ListView_InsertColumn(st->hList, PK_COL_CPU, &col);
            LPWSTR h2 = const_cast<LPWSTR>(L(PickerColumnTitle));
            col.pszText = h2; col.cx = 260; col.iSubItem = PK_COL_TITLE;
            col.fmt = LVCFMT_LEFT;
            ListView_InsertColumn(st->hList, PK_COL_TITLE, &col);

            // AFTER the columns exist, because that is when the header control does. The
            // subclass exists only to catch the header's NM_CUSTOMDRAW, which the header
            // sends to the LIST VIEW and never to this dialog.
            theme::InstallDarkListHeader(st->hList);

            FontApply fa; fa.f = st->font;
            EnumChildWindows(hwnd, ApplyFontProc, reinterpret_cast<LPARAM>(&fa));

            // First snapshot: it has no predecessor, so every percentage is 0 and the column
            // reads "-". The delta arrives on the first timer tick.
            PickerSample(st);
            if (st->all.empty()) st->all = EnumerateProcesses();
            PickerFill(st, 0);
            PickerLayout(st, hwnd);
            SetTimer(hwnd, kPickerTimer, kPickerSampleMs, nullptr);
            SetFocus(st->hFilter);
            return 0;
        }
        case WM_TIMER:
            if (st && wp == kPickerTimer) {
                const DWORD keep = PickerSelectedPid(st);
                PickerSample(st);
                PickerFill(st, keep);
            }
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kPickerTimer);
            return 0;
        case WM_SIZE:
            if (st) PickerLayout(st, hwnd);
            return 0;
        case WM_ERASEBKGND: {
            RECT rc;
            GetClientRect(hwnd, &rc);
            theme::FillBackground(reinterpret_cast<HDC>(wp), rc);
            return 1;
        }
        case WM_LBUTTONDOWN:
            // A click on the filter box's painted margin focuses the filter (FocusInputBoxAt).
            if (st && FocusInputBoxAt(st->hFilter, st->filterBox, lp)) return 0;
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            if (dc && st) {
                const theme::Palette& p = theme::P();
                PickerFrameChild(dc, hwnd, st->hList, p.border);
                // The filter's painted input box. This window is NOT WS_CLIPCHILDREN, so the
                // EDIT's own rect is excluded from the clip first: the rounded fill may then
                // only reach the band between the box edge and the EDIT, never its text.
                if (st->hFilter && IsWindowVisible(st->hFilter) &&
                    !IsRectEmpty(&st->filterBox)) {
                    const int saved = SaveDC(dc);
                    RECT er;
                    GetWindowRect(st->hFilter, &er);
                    MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&er), 2);
                    ExcludeClipRect(dc, er.left, er.top, er.right, er.bottom);
                    theme::DrawInputChrome(dc, st->filterBox, st->dpi,
                                           GetFocus() == st->hFilter,
                                           !IsWindowEnabled(st->hFilter));
                    if (saved) RestoreDC(dc, saved);
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT* di = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
            if (!di || !st || di->CtlType != ODT_BUTTON) break;
            // Select is the primary action; Cancel is the quiet one.
            return theme::DrawButton(di,
                                     di->CtlID == IDOK ? theme::ButtonKind::Primary
                                                       : theme::ButtonKind::Secondary,
                                     st->dpi);
        }
        // The documented route for the controls that are not owner-drawn. Each one here sits
        // directly on the window background, which is exactly what the generic helper assumes,
        // so only the footer's colour needs an opinion of its own.
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wp);
            HWND ctl = reinterpret_cast<HWND>(lp);
            HBRUSH b = theme::OnCtlColor(msg, dc, ctl);
            if (st && dc && msg == WM_CTLCOLORSTATIC && ctl == st->hHint) {
                // The footer is a caption about the list, not a heading of its own.
                SetTextColor(dc, theme::P().textSecondary);
            }
            if (b) return reinterpret_cast<LRESULT>(b);
            break;
        }
        case WM_COMMAND: {
            if (!st) break;
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (id == IDC_PK_FILTER && code == EN_CHANGE) {
                PickerFill(st, PickerSelectedPid(st));
                return 0;
            }
            // The box's border carries the focus ring and is this window's paint.
            if (id == IDC_PK_FILTER && (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
                InvalidateInputBox(hwnd, st->filterBox);
                return 0;
            }
            if (id == IDOK) { PickerAccept(st); return 0; }
            if (id == IDCANCEL) { st->result.clear(); st->done = true; return 0; }
            break;
        }
        case WM_NOTIFY: {
            if (!st) break;
            const NMHDR* nh = reinterpret_cast<const NMHDR*>(lp);
            if (nh->idFrom == IDC_PK_LIST && nh->code == NM_DBLCLK) {
                PickerAccept(st);
                return 0;
            }
            if (nh->hwndFrom == st->hList && nh->code == NM_CUSTOMDRAW) {
                const NMLVCUSTOMDRAW* cd = reinterpret_cast<const NMLVCUSTOMDRAW*>(lp);
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    PickerDrawRow(st, cd);
                    return CDRF_SKIPDEFAULT;
                }
                return CDRF_DODEFAULT;
            }
            break;
        }
        case WM_CLOSE:
            if (st) { st->result.clear(); st->done = true; }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterPickerClass() {
    static bool done = false;
    if (done) return;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PickerProc;
    wc.hIcon = AppIcon();
    wc.hIconSm = AppIcon();
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;   // WM_ERASEBKGND paints appBg; no light flash
    wc.lpszClassName = kPickerClass;
    RegisterClassExW(&wc);
    done = true;
}

// ---------------------------------------------------------------------------
// Settings window
// ---------------------------------------------------------------------------

enum : int {
    IDC_PROFLIST = 1300,
    IDC_ADD, IDC_DUP, IDC_REMOVE, IDC_RENAME,
    IDC_ENABLED,
    IDC_GAME, IDC_GAMEPICK, IDC_GAMEBROWSE, IDC_GAMEMASK,
    IDC_HEAVY, IDC_HEAVYPICK, IDC_HEAVYMASK,
    IDC_AUTOPIN, IDC_PCT, IDC_SECS,
    IDC_MAPMASK, IDC_MAPRESET, IDC_MAP,
    IDC_STARTUP, IDC_POLL, IDC_NOTIFY,
    IDC_INSPECT,
    IDC_LANGUAGE,
    IDC_APPLY
};

// The page switcher and its pages. These ids are NEW - no existing id changed value - and
// they sit well above IDC_APPLY so the two blocks cannot collide.
//
// IDC_SECS above is deliberately still in the enum even though the seconds field is gone:
// removing it would silently renumber IDC_MAPMASK and everything after it, and those values
// are what WM_COMMAND dispatches on.
//
// IDC_NAV_RULES IS GONE. The Rules page no longer exists - the auto-pin rule is per-profile
// and now lives on the Profiles page - and these ids must stay contiguous and in page
// order, so the dead id could not simply be left in the middle.
//
// IDC_NAV_GPU IS INSERTED BEFORE IDC_NAV_GENERAL, NOT APPENDED AFTER IT (v0.5.6), and
// IDC_NAV_GENERAL moved from 1403 to 1404 to make room. Every IDC_NAV range test in WM_COMMAND
// ends at IDC_NAV_GENERAL, so keeping it LAST widens them all by itself; appended after it, the
// GPU Assignment tab would sit outside every range and silently do nothing. No file other than
// this one names these ids. The static_assert under the PAGE enum holds the order in place.
enum : int {
    IDC_NAV = 1400,
    IDC_NAV_PROFILES,     // page ids must stay contiguous and in page order
    IDC_NAV_COREMAP,
    IDC_NAV_GPU,
    IDC_NAV_GENERAL       // LAST: the range tests in WM_COMMAND end here
};

// Controls added this round. A separate block so nothing above it can shift.
enum : int {
    IDC_SEARCH = 1500,    // profile search EDIT
    // IDC_ADDGAME IS GONE, and the two ids below deliberately shifted down to fill the hole
    // rather than leaving a placeholder - the same call the IDC_NAV_RULES removal above made.
    // Nothing persists a control id: they are created and dispatched inside one process run,
    // and every use of these is by name. Verified by grep before removing it.
    IDC_HEAVYADD,         // type a heavy exe name
    IDC_HEAVYREM          // drop the selected heavy exe
};

// Added separately so the stable control ids above keep their numeric values.
enum : int { IDC_VCACHE_MANAGE = 1600, IDC_VCACHE_RESTORE = 1601, IDC_VCACHE_WARN = 1602,
             IDC_CUDA_GPU = 1603 };

// The Core map page's "Add mask..." / "Remove mask" buttons. Their own block, above every
// id that WM_COMMAND already dispatches on, so nothing existing shifts.
enum : int { IDC_MAPADD = 1700, IDC_MAPREMOVE = 1701 };

// The Setting page's interrupt-and-DPC readout. Its own block, above every id WM_COMMAND
// already dispatches on, so nothing existing shifts. NO NEW PAGE GOES WITH IT: no PAGE_*
// entry, no TabBarAddItem and no widening of the IDC_NAV range tests below, whose documented
// failure mode is a new tab that silently does nothing.
enum : int { IDC_IRQ_OPEN = 1800 };

// Extreme game mode's checkbox. Its own block above every id WM_COMMAND already dispatches
// on, so nothing existing shifts. NO NEW PAGE GOES WITH IT either: the rule is PER PROFILE
// and belongs beside the other per-profile rule, so there is no PAGE_* entry, no
// TabBarAddItem and no widening of the IDC_NAV range tests.
enum : int { IDC_EXTREME = 1900 };

// The two (i) icons that carry the explanatory text on hover. They are SS_OWNERDRAW |
// SS_NOTIFY statics: SS_OWNERDRAW because the glyph is drawn from the palette like every
// other mark on this page, and SS_NOTIFY because a plain STATIC answers WM_NCHITTEST with
// HTTRANSPARENT and would never see the mouse the tooltip needs. They receive clicks
// (STN_CLICKED) which WM_COMMAND deliberately ignores - the icon is not a button.
enum : int { IDC_AUTOINFO = 1901, IDC_EXTREMEINFO = 1902 };

// The extreme-mode sweep's live readout line. Its own value in the same block, above
// every id WM_COMMAND dispatches on. A STATIC needs no id to work - hAutoStatus and
// hVCacheActive both use -1 - but this one is given a real one so a UI probe can find
// it by id rather than by walking the children and guessing from their text.
enum : int { IDC_EXTREME_STATUS = 1903 };

// The "Optimize assignment of GPUs" button, beside Auto-pin on the Profiles page. Same block,
// next value, above every id WM_COMMAND already dispatches on, so nothing existing shifts.
// THE IDENTIFIER STILL SAYS ISOLATE_GPU, and hIsolateGpu keeps its name, for the same reason
// IDC_NAV_GENERAL kept its name under "Settings": v0.5.6 renamed and moved the button on screen
// (operator request) and no user ever reads an id. It switches to the GPU Assignment tab rather
// than growing this card, because what that tab shows is a list of every running application
// and this card has no room for one.
enum : int { IDC_ISOLATE_GPU = 1904 };

// The GPU Assignment tab's content: ONE child window (gpuwindow.cpp, CreateGpuPanel) holding
// every control of that tab, not a set of controls of this window. Its own id, next value in the
// same block, so the panel's Cancel notification (GPUN_CANCEL) cannot be mistaken for anything
// else WM_COMMAND receives. The PAGE is IDC_NAV_GPU / PAGE_GPU; this is only the control.
enum : int { IDC_GPU_PANEL = 1905 };

// Background pause's checkbox and its warning. Keep this block separate so existing ids stay
// stable; the warning is a STATIC and is shown only while the checkbox is checked.
enum : int { IDC_BGPAUSE = 1906, IDC_BGPAUSE_WARNING = 1907 };
// Per-profile permission for the active game to pause other games automatically.
enum : int { IDC_PAUSEOTHERS = 1908 };

enum : int { PAGE_PROFILES = 0, PAGE_COREMAP, PAGE_GPU, PAGE_GENERAL, PAGE_COUNT };

// settings.cpp is not in the unit-test build, so a compile-time check is the only thing that can
// fail when the tab ids, the pages and the labels drift apart. The IDC_NAV_GENERAL / PAGE_COUNT
// clause is the one a plain reorder check would miss: a new page appended after GENERAL in BOTH
// enums keeps every "id - IDC_NAV_PROFILES == page" true while every IDC_NAV range test in
// WM_COMMAND excludes the new id.
static_assert(PAGE_COUNT == 4 &&
                  IDC_NAV_COREMAP - IDC_NAV_PROFILES == PAGE_COREMAP &&
                  IDC_NAV_GPU - IDC_NAV_PROFILES == PAGE_GPU &&
                  IDC_NAV_GENERAL - IDC_NAV_PROFILES == PAGE_GENERAL &&
                  IDC_NAV_GENERAL - IDC_NAV_PROFILES == PAGE_COUNT - 1,
              "IDC_NAV_* and PAGE_* must stay contiguous, in the same order, with GENERAL last");
static_assert(ARRAYSIZE(kSettingsPageLabels) == PAGE_COUNT,
              "settings_pages.h must hold exactly one label per page");

const wchar_t kSettingsClass[] = L"GameOptimizerSettings";
const UINT_PTR kStatusTimer = 1;

// ---- the sponsor strip's patience timer -------------------------------------------------
// MEASURED 2026-08-29, and it is the reason this exists rather than a comment saying the
// swap is instant. WebView2 creation is asynchronous. On the success path here it completed
// fast enough that a capture three seconds after the window opened already showed the page.
// On a FAILING path - a user-data folder that could not be used - the controller callback
// took over ten seconds to arrive, and for that whole time the band was EMPTY: no web strip
// and no GDI strip, because the GDI one is created hidden.
//
// An empty band breaks the one rule this feature is not allowed to break. So the GDI strip is
// shown unconditionally once this fires, and hidden again only if the web strip turns up.
// Long enough that a normal success never flashes; short enough that a failure never leaves a
// hole anybody would notice.
const UINT_PTR kSponsorFallbackTimer = 2;
const UINT     kSponsorFallbackMs    = 700;

// ---------------------------------------------------------------------------
// WHY THE AUTO-PIN RULE IS OR IS NOT RUNNING RIGHT NOW.
//
// MEASURED, and it is the defect this exists for: the operator set the threshold to 1%, saw
// claude.exe sitting at 4% with a RED meter, and nothing ever happened. The rule was working
// exactly as designed. engine.cpp ComputeDesired rule 4 admits a new qualifier only when
//     (a) an ENABLED profile's game is a live process - otherwise gameSet is empty; AND
//     (b) the foreground pid is in that gameSet.
// Neither precondition appeared anywhere in this window, while the red meter actively implied
// the rule was about to fire. A red bar that means nothing is a lie told in colour.
//
// Every state below is DERIVED FROM EngineStatus, which the engine publishes and this window
// already reads once a second. The rule is not re-implemented here and nothing is guessed.
enum class AutoPinState {
    Hidden,    // no profile is selected, so there is nothing to describe
    Off,       // the rule is switched off for this profile
    Waiting,   // the rule CANNOT fire at all right now
    Paused,    // the game is running but does not own the foreground
    Active     // the game is running AND owns the foreground
};

// A heavy row is one executable but auto-pin admits by pid. Keep the counts so a grouped row
// can say all, none, or only some instances were applied without disturbing the independent
// Windows readback column (whose "Mixed" result is deliberately left as-is).
struct AutoApplySummary {
    size_t applied = 0;
    size_t accessDenied = 0;
    size_t failed = 0;
};

struct SettingsState {
    Config* out = nullptr;
    const Topology* topo = nullptr;
    Engine* engine = nullptr;
    Config work;
    Config baseline;  // Exact config at open: distinguishes tray additions from deletions here,
                      // so reconciling the measured stale snapshot cannot resurrect a profile.

    // A freshly detected copy of the machine, refreshed on the same 1 s timer that repaints
    // the core map. `topo` above is the topology the app STARTED with; Parked flags move
    // under load, so every parked warning and the Inspect action read this one instead.
    Topology live;
    bool haveLive = false;

    // CPU identity/elevation come from the full probe once. The two mutable scheduling
    // influences inside this value are refreshed query-only on the existing 1 s timer.
    EnvironmentInfo env;

    // The blocked-processes line grows by a paragraph when the engine reports a stale
    // topology, so the layout has to reserve more height for it. Tracked rather than
    // measured because the text is set from a timer and re-measuring every second is waste.
    bool blockedTall = false;
    // Drives the status dot beside the blocked line. Display only - derived from the same
    // EngineStatus the sentence itself is built from, never from a second source.
    bool blockedBad = false;

    int selProfile = -1;
    int dpi = 96;
    bool loading = false;

    // WINDOW CHROME, not page content: the running binary's own version, drawn in the
    // bottom-left corner on EVERY tab. Read once in WM_CREATE - a version resource does not
    // change while the process lives, and re-reading it from a paint handler would put a
    // file read on the redraw path. EMPTY MEANS DRAW NOTHING: if the resource could not be
    // read the label is simply absent, because a missing version is harmless and a wrong one
    // is not. See ReadOwnVersionLabel below and version_label.h for the format.
    std::wstring versionText;

    // The page switcher and the page it currently shows. There is no scroll offset any more:
    // one page is visible at a time and each page is laid out to fit the content area.
    //
    // hNav KEEPS ITS NAME and is now the theme::kTabBarClass strip across the TOP of the
    // window rather than the left rail. Operator decision: menu on top, no side panel. The
    // contract is identical apart from the notification code, so nothing else here changed.
    HWND hNav = nullptr;
    HWND hNavBtn[PAGE_COUNT] = { nullptr, nullptr, nullptr, nullptr };
    int  page = PAGE_PROFILES;
    // The page the user was on when the GPU Assignment tab was entered, so that tab's own Cancel
    // can hand them back to it (chair's call, v0.5.6). Set by SwitchPage on the way in only.
    int  pageBeforeGpu = PAGE_PROFILES;

    // ---- Profile list ordering and filtering --------------------------------
    // One entry per VISIBLE listbox row, holding the index into work.profiles. The list is
    // ordered by Config::ProfilesForDisplay and then filtered by the search box, so a row
    // index is NOT a profile index and the two must never be confused. The same value is
    // also stored on the item with LB_SETITEMDATA so the owner-draw handler can reach the
    // profile without this vector.
    std::vector<size_t> rows;
    // Draw the 1px divider under this row (the last recently-used one). -1 = no divider.
    int sepRow = -1;

    // ---- Live CPU% for the Heavy apps meters ---------------------------------
    // EngineStatus carries which processes are governed and which are blocked, but it has no
    // per-process CPU figure and engine.h is frozen this round - so the percentages are
    // sampled here, on the settings window's own 1 s timer, through the same ProcessSnapshot
    // the watcher uses. That path opens processes with PROCESS_QUERY_LIMITED_INFORMATION and
    // nothing wider, so it adds no new access right to this app.
    ProcessSnapshot cpuSnap;
    bool haveCpu = false;
    std::map<std::wstring, double> cpuByExe;   // lowercased basename -> machine-wide %
    std::vector<std::wstring> heavyCanonical;   // user's order, independent of display order

    // ---- Which mask each of those processes is ON, read back from Windows ----
    // Refreshed on the SAME 1 s beat and from the SAME snapshot as the percentages above -
    // one timer, one process enumeration - because a second timer would double the cost of a
    // window whose entire purpose is to save CPU.
    //
    // NOT DERIVED FROM ENGINESTATUS, and that is the whole point of the feature. EngineStatus
    // publishes the mask this app INTENDED for each pid; these two fields hold what
    // GetProcessDefaultCpuSets actually reports. Where they disagree the user sees the
    // readback, because the disagreement is the interesting case: Windows can accept an
    // assignment and ignore it, and other software writes this API too.
    std::map<std::wstring, CpuSetStageInfo> stageByHeavy;  // heavy list ENTRY (lowercased)
    std::map<std::wstring, AutoApplySummary> autoApplyByExe; // auto row basename (lowercased)
    CpuSetStageInfo targetStage;                           // the profile's game
    // Last drawn target label. The target's stage is painted by the PARENT, which repaints
    // only when something changed, so the previous string is what says whether it did.
    std::wstring targetStageText;

    // Which of the five auto-pin states the edited profile is in. Recomputed on the same 1 s
    // timer as everything else and cached here because BOTH the parent's paint (the status
    // dot) and the heavy list's owner-draw (the meter's colour ramp) read it.
    AutoPinState autoState = AutoPinState::Hidden;
    // The SELECTED profile's game is suspended by Game Optimizer right now
    // (ProfileGamePausedByOptimizer). Read where the auto-pin status reads the engine status,
    // on the same beat; the parent's "Now:" label beside the game mask reads "Kept:" while it
    // is set, because a paused game keeps its CPU sets rather than being on them "now".
    bool selectedGamePaused = false;

    // ---- What auto-pin has actually MOVED, as rows in the heavy list ---------
    // The defect this exists for: nothing in this window ever said which processes the rule
    // picked, so a working auto-pin and a broken one looked identical and the operator
    // reported the working one as broken. These are the row TEXTS currently appended to
    // hHeavy - including the trailing "+N more" caption when there is one - cached so the
    // list is only rebuilt when the set really moved. Rebuilding it every second would reset
    // the selection and the scroll position under the user's hand.
    //
    // THEY ARE NOT THE USER'S CONFIG AND MUST NEVER BECOME IT. Profile::heavy is written from
    // HeavyItems(), which reads back only rows stamped kHeavyRowManual; see the enum there.
    std::vector<std::wstring> autoRows;
    // WHICH KIND each of those rows is, one entry per autoRows entry, in the same order.
    // Carried beside the texts rather than recomputed because the tail is no longer one kind:
    // it is the auto-pin readback, then its caption, then the extreme-mode readback, then
    // ITS caption. Compared along with the texts, so a row that changed only its kind - an
    // executable the sweep took over from the auto-pin rule - still rebuilds the list.
    std::vector<LPARAM> autoRowKinds;
    // Distinct auto-pinned executables BEFORE the display cap, for the "+N more" row and for
    // the status sentence's count.
    size_t autoTotal = 0;

    // ---- What EXTREME GAME MODE moved, which is the other half of the same defect --------
    // The operator's words: "Extreme Mode should show what other application had been pinned
    // into heavy mask. Now, it's 0 show." Rule 4b sweeps ~150 processes and none of them
    // appeared anywhere in this window. These two counts are the sweep AS PUBLISHED BY THE
    // ENGINE (GovernedProcess::extremeSwept), never re-derived here - a second implementation
    // of rule 4b in the window would be free to disagree with the first, and the disagreement
    // would look exactly like the bug this exists to rule out.
    // The sweep, grouped by executable and sorted count-descending, BEFORE any display cap,
    // together with the process total it was grouped from.
    //
    // CACHED RATHER THAN RECOMPUTED BY THE SENTENCE, and that is a correctness requirement
    // rather than a saving. SyncAutoPinRows takes one EngineStatus and builds the listbox
    // rows from it; a sentence that took its own GetStatus a few instructions later could be
    // reading a NEWER status - the watcher publishes four times a second - and would then
    // name an executable the rows beside it do not show. One snapshot, one answer.
    std::vector<SweptExe> sweptExes;
    size_t extremeProcTotal = 0;   // processes REQUESTED, which is the bigger number
    size_t extremeNotApplied = 0;  // of those, how many the setter did not accept

    // ---- Which profile the ENGINE is actually governing ---------------------------------
    // Index into work.profiles, or -1. Cached on the same 1 s beat as everything else because
    // BOTH the profile list's owner-draw (the NOW pill, once per visible row) and the follow
    // rule below read it, and asking the engine once per row would take its mutex nine times
    // a paint.
    int governingProfile = -1;
    bool governingPaused = false;
    // The last EngineStatus::profileName seen. The follow latch is released when THIS changes
    // - i.e. when the operator swaps games - which is the event they asked to be followed.
    std::wstring governingName;
    // The operator moved the selection themselves since that last change. See
    // ShouldFollowGoverningProfile in settings_warning.h for why the latch exists and what
    // releases it.
    bool followPinned = false;

    // Owned. Returned from WM_CTLCOLOR* so a static/checkbox erases to the card it sits on
    // and an edit/listbox to the input surface. Deleted in WM_NCDESTROY.
    HBRUSH cardBrush = nullptr;
    HBRUSH inputBrush = nullptr;

    HWND hProfHdr = nullptr, hProfList = nullptr;
    HWND hSearch = nullptr;
    HWND hAdd = nullptr, hDup = nullptr, hRem = nullptr, hRen = nullptr;
    HWND hEditHdr = nullptr, hEnabled = nullptr;
    HWND hGameLbl = nullptr, hGame = nullptr, hGamePick = nullptr, hGameBrowse = nullptr;
    HWND hGameMaskLbl = nullptr, hGameMask = nullptr, hGameMaskWarn = nullptr;
    // hHeavy is now an owner-drawn LISTBOX, not the old multi-line EDIT: each row carries the
    // exe name plus a live CPU meter, which a text box cannot show.
    HWND hHeavyLbl = nullptr, hHeavy = nullptr, hHeavyPick = nullptr;
    HWND hHeavyAdd = nullptr, hHeavyRem = nullptr;
    HWND hHeavyMaskLbl = nullptr, hHeavyMask = nullptr, hHeavyMaskWarn = nullptr;
    // WHICH MASK THE PROFILES PAGE'S MASK COMBO WAS SHOWING BEFORE THE USER STARTED CHANGING IT.
    //
    // Both of those combos carry an "Add mask..." row, and choosing it needs two things the
    // notification itself cannot supply: the mask the new one is COPIED from, and the selection
    // to put BACK when the user cancels or the name is refused. Both are "whatever was showing a
    // moment ago" - and by the time CBN_SELCHANGE arrives the selection has already moved onto
    // the action, so it cannot be read from the control any more. Captured on CBN_DROPDOWN (the
    // mouse route, fired just before the list opens), on CBN_SETFOCUS (the keyboard route - the
    // arrow keys change a CBS_DROPDOWNLIST selection with no CBN_DROPDOWN at all), and refreshed
    // after every settled selection on a real mask. One field, because only one of the two
    // combos can have the focus that any of those three routes requires.
    std::wstring maskComboBeforeChange;
    // hAutoDesc IS GONE: the paragraph it carried is now the tooltip on hAutoInfo, the
    // small circled (i) that sits immediately after the check box caption. Operator request,
    // 2026-09-09.
    HWND hAutoPin = nullptr, hAutoInfo = nullptr;
    // The live "why is nothing happening" line under the percent field. See AutoPinState.
    // IT DID NOT MOVE BEHIND AN ICON and must not: it is the only thing on the page that
    // says why the rule is not firing, and a live answer is not an explanation.
    HWND hAutoStatus = nullptr;
    // THE AMD V-CACHE ROW: a SIBLING of hAutoStatus, never a replacement for it. Both can be
    // up at once and they answer different questions - "why is this rule not firing" and
    // "is something else steering this machine". It takes vertical space only while it has
    // something to say, exactly as the two parked-mask warnings do, so a machine with no AMD
    // optimizer on it never pays a blank row for the feature. See
    // ShowAmdVCacheActiveWarning / AmdVCacheActiveWarningText in settings_warning.h.
    HWND hVCacheActive = nullptr;
    // EXTREME GAME MODE: the checkbox and the (i) icon carrying its sentence on hover.
    //
    // IT USED TO HAVE THREE CONTROLS. The fixed sentence became ExtremeModeInfoTipText on
    // hExtremeInfo, and the LIVE parked-status line (hExtremeStatus) was DELETED outright on
    // the operator's instruction, 2026-09-09 - not hidden, not moved behind the icon. The
    // fact it reported is the effect; the AMD V-Cache warning row a few rows above reports
    // the CAUSE - the optimizer agent that parks the mask - and it is still on the page in
    // plain sight. Two rows for one fact is what was removed.
    HWND hExtreme = nullptr, hExtremeInfo = nullptr;
    // THE SWEEP'S LIVE READOUT, and it is NOT the parked-status line that was deleted on
    // 2026-09-09. That one reported whether the processors of a mask were parked - the effect
    // of AMD's optimizer, told a second time by the V-Cache row above. This one reports what
    // THIS APP DID: how many processes rule 4b moved, into how many apps they group, and the
    // busiest of those apps by name. Nothing else on this page carries that fact, which is
    // precisely the complaint.
    //
    // It takes height only while it has something to say, exactly as hVCacheActive does, so a
    // profile with extreme mode off never pays a blank row for it.
    HWND hExtremeStatus = nullptr;
    HWND hPauseOthers = nullptr;
    HWND hBgPause = nullptr, hBgPauseWarning = nullptr;
    // "OPTIMIZE ASSIGNMENT OF GPUs", on the auto-pin row. The only control the GPU feature puts on
    // this page - it switches to the GPU Assignment tab, and the sentence that points there is
    // hover text on hExtremeInfo, by operator instruction. The field keeps its pre-v0.5.6 name;
    // see IDC_ISOLATE_GPU.
    HWND hIsolateGpu = nullptr;
    // ONE tooltip control for the whole window, shared by both icons. Created in WM_CREATE,
    // owned by the settings window, so it is destroyed with it. TTF_SUBCLASS makes each icon
    // relay its own mouse messages: no timer, no polling, no per-frame cost.
    HWND hTip = nullptr;
    // The seconds field and its two captions are DELETED, not hidden - see Profile::
    // autoPinSeconds in config.h for why the model keeps the value the UI no longer edits.
    HWND hPctLbl = nullptr, hPct = nullptr;
    HWND hMapHdr = nullptr, hTopoText = nullptr;
    HWND hMapMaskLbl = nullptr, hMapMask = nullptr, hMapReset = nullptr, hMap = nullptr;
    // "Add mask..." names a copy of the selected mask; "Remove mask" is live only for a
    // mask the user made (CanRemoveMask). Neither places a thread anywhere.
    HWND hMapAdd = nullptr, hMapRemove = nullptr;
    // Stand-in shown in the core map's slot when the control could not be created. Exactly
    // one of hMap / hMapFail is ever non-null, and they occupy the same rectangle.
    HWND hMapFail = nullptr;
    // The GPU Assignment tab: its heading, and ONE child panel (gpuwindow.cpp) that owns every
    // other control of that tab and lays them out itself. hGpuPanel is null if the panel could not
    // be created; hGpuFail then says so in the panel's rectangle, exactly as hMapFail does for the
    // core map - exactly one of the two is ever non-null.
    HWND hGpuHdr = nullptr, hGpuPanel = nullptr, hGpuFail = nullptr;
    HWND hGenHdr = nullptr, hStartup = nullptr, hNotify = nullptr;
    HWND hLanguage = nullptr, hLanguageCombo = nullptr;
    // The checkbox carries no description paragraph - the operator removed it. Its caption
    // says what it does; the removed text repeated that and added driver detail that misled.
    HWND hVCacheManage = nullptr, hVCacheRestore = nullptr;
    HWND hVCacheWarn = nullptr;
    // v0.5.8: whether GPU Assignment also tells NVIDIA which GPU CUDA may use for an application.
    // An ordinary config preference, committed on OK/Apply like the two above it.
    HWND hCudaGpu = nullptr;
    HWND hPollLbl = nullptr, hPoll = nullptr;
    // THE PAINTED INPUT BOXES of the three single-line fields (hGame, hPct, hPoll), in this
    // window's client coordinates. Each is the rectangle the EDIT used to occupy; the EDIT
    // now sits inside it (InputEditPlacement) and WM_PAINT draws theme::DrawInputChrome here
    // while that EDIT is visible. Set by the layout pass only, so they always describe where
    // the EDIT actually is.
    RECT gameBox = { 0, 0, 0, 0 };
    RECT pctBox = { 0, 0, 0, 0 };
    RECT pollBox = { 0, 0, 0, 0 };
    // The search box is one too (Council round 2, 2026-12-06), with the magnifier in its left
    // gutter (theme::DrawSearchChrome) and the placeholder drawn by the EDIT (SearchEditProc).
    RECT searchBox = { 0, 0, 0, 0 };
    HWND hGameModeStatus = nullptr, hVCacheStatus = nullptr, hVCacheRestoreHint = nullptr;
    HWND hVCacheEffect = nullptr;
    HWND hBlocked = nullptr, hInspect = nullptr;
    // The interrupt-and-DPC readout card. The line is fixed text set once at creation - it
    // reports nothing about the live machine, so it costs the status timer nothing and no
    // second timer is introduced for it.
    HWND hIrqLine = nullptr, hIrqOpen = nullptr;
    // The sponsor strip. It belongs to the WINDOW, not to a page - it sits directly above the
    // footer on every page - so it is deliberately absent from PageControls.
    HWND hSponsor = nullptr;
    int  sponsorW = 0, sponsorH = 0;   // from cd::SponsorMeasure; 0 when the strip is absent
    // The same strip, rendered by an embedded WebView2 from the plugin's own HTML and CSS.
    // EXACTLY ONE of the two is ever visible. This one is created with the window and
    // destroyed with it - nothing web-related exists while the app sits in the tray - and
    // whenever it cannot be had, hSponsor above is shown in its place. See webview_host.h.
    WebSponsor* web = nullptr;
    bool webShowing = false;
    // The patience timer fired before WebView2 reported in, so the GDI control was shown to
    // keep the band from sitting empty. It matters to the LAYOUT as well as to visibility:
    // the two renderings are different shapes, and a GDI row laid out inside the web panel's
    // tall narrow rectangle is squeezed and clipped. While this is set the band is sized for
    // the control that is actually on screen. SponsorWebReady clears it if the page turns up
    // after all.
    bool webLate = false;
    HWND hOk = nullptr, hCancel = nullptr, hApply = nullptr;
};

HWND  g_hSettings = nullptr;
HHOOK g_msgHook = nullptr;

// Defined further down; declared here because the warning labels change the layout and the
// profile loader has to be able to trigger a re-layout when it swaps the mask selection.
void SettingsLayout(SettingsState* st, HWND hwnd);
bool UpdateEnvironmentSection(SettingsState* st);

// ---- how much room the sponsor panel needs ----------------------------------------------
// THE TWO RENDERINGS ARE DIFFERENT SHAPES, so the band cannot be one number.
//
//   WebView2  ONE ROW OF THREE GROUPS - Ko-fi, Star-on-Github, and the GOAT Cam banner (two
//             copy lines beside the espresso plate: coffee photo, GOAT mark, wordmark, App Store
//             QR) - kSponsorCssHeight = 76 logical px tall and as wide as the window gives it,
//             never narrower than kSponsorCssMinWidth. It was a 272 x 261 vertical stack, then a
//             fixed 831 x 65 row, then the GOATPROJECT row; the numbers are measured, see
//             tools\measure-panel.py.
//   GDI       the fallback in sponsor.cpp - the same three items in a row at its OWN natural
//             width, in the SAME 76 logical px band (sponsor.cpp kPlateH, set by the QR).
//
// The heights agree now; the widths and placements still do not. And the history is why the band
// follows the rendering rather than one constant: reserving a row's height for the old stack
// clipped three quarters of it, and the stack's height for a row opened 200px of dead space above
// the footer. So the band follows
// whichever rendering is actually in play, and `st->web` is the discriminator: non-null means
// WebView2 is live or still being built, null means we are on the GDI path - either because
// creation refused synchronously or because SponsorWebReady reported failure, and that
// function re-runs the layout precisely so this answer changes with it.
//
// THE cx IT RETURNS FOR THE WEBVIEW2 PANEL IS A FLOOR, NOT A WIDTH, and the two callers use it
// differently on purpose. WebSponsorMinSize hands back kSponsorCssMinWidth - the narrowest host
// the three groups fit in - because the panel itself has no width of its own any more: it fills
// whatever it is given. SettingsLayout therefore OVERRIDES cx with the full content row and uses
// this only to ask "is there a panel at all"; WM_GETMINMAXINFO is the one that has to respect it,
// and it does so through the window minimum. For the GDI strip cx really is its width.
//
// A zero comes back when there is nothing to show at all, and the caller collapses the band.
SIZE SponsorBandSize(const SettingsState* st, int dpi) {
    SIZE z;
    z.cx = 0;
    z.cy = 0;
    if (st == nullptr) return z;
    if (st->web != nullptr && !st->webLate) return WebSponsorMinSize(dpi);
    // The GDI control's own measure, cached when the control was created. Guarded on BOTH
    // axes: a measure with no width is not a strip, and must reserve no band.
    if (st->sponsorW > 0 && st->sponsorH > 0) {
        z.cx = st->sponsorW;
        z.cy = st->sponsorH;
    }
    return z;
}

// ---- which sponsor strip the user actually sees -----------------------------------------
// Delivered on the UI thread once WebView2 creation has finished or failed. This is the ONE
// place that decides between the two renderings, and its failure branch is the whole reason
// the GDI control in sponsor.cpp was kept rather than deleted: a machine without the WebView2
// runtime, or with a policy that blocks it, still gets a sponsor strip and a healthy window.
void SponsorWebReady(void* user, bool ok) {
    HWND hwnd = reinterpret_cast<HWND>(user);
    if (hwnd == nullptr || !IsWindow(hwnd)) return;
    SettingsState* st =
        reinterpret_cast<SettingsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (st == nullptr) return;

    KillTimer(hwnd, kSponsorFallbackTimer);

    if (ok) {
        st->webShowing = true;
        // The patience timer may already have shown the GDI strip. Exactly one of the two is
        // ever visible, so it goes away now that the real one is rendering.
        if (st->hSponsor != nullptr) ShowWindow(st->hSponsor, SW_HIDE);
        st->webLate = false;
        LogLine(L"[settings] sponsor strip: WebView2 (the plugin's own markup)");
        // The band was sized for the GDI row while the page was late; it is the panel's
        // again now, and the panel is four times as tall. Without this the page renders
        // correctly into a rectangle a quarter of its height and is clipped.
        SettingsLayout(st, hwnd);
        InvalidateRect(hwnd, nullptr, TRUE);
        return;
    }

    LogLine(L"[settings] sponsor strip: WebView2 unavailable - showing the GDI strip");
    WebSponsorDestroy(st->web);
    st->web = nullptr;
    st->webShowing = false;
    st->webLate = false;
    if (st->hSponsor != nullptr) {
        ShowWindow(st->hSponsor, SW_SHOWNA);
        InvalidateRect(st->hSponsor, nullptr, TRUE);
    }
    // THE BAND MUST FOLLOW THE GDI STRIP. It was reserving the web panel's rectangle for a
    // different control; when the two heights differed (a 150px panel over a 45px row) that
    // stranded 200px of dead space above the footer on exactly the machines that never get the
    // web panel at all. Both are 76 logical px tall now, but the GDI strip has its own natural
    // width and placement, so SponsorBandSize answers with the GDI measure and one re-layout
    // puts the band where that control actually is.
    SettingsLayout(st, hwnd);
    InvalidateRect(hwnd, nullptr, TRUE);
}
bool UpdateMaskWarnings(SettingsState* st);
void RefreshLiveTopology(SettingsState* st);
void ShowInspectReport(SettingsState* st, HWND owner);
void ApplyPageVisibility(SettingsState* st);
bool PromptName(HWND owner, const wchar_t* prompt, std::wstring& io);
// Returns true when the state or the sentence changed, i.e. the caller must repaint.
bool RefreshAutoPinStatus(SettingsState* st);
// Returns true when the row APPEARED or DISAPPEARED, i.e. the caller must re-lay out. Its
// text never changes, so there is no repaint-only case to report.
bool RefreshVCacheActiveWarning(SettingsState* st);
// Returns true when the auto-pin rows in the heavy list were rebuilt.
bool SyncAutoPinRows(SettingsState* st);
// Enables the heavy list's Remove only while a row it can act on is selected. Defined after
// HasSelectedProfile; called wherever the list or its selection changes.
void SyncHeavyRemoveEnable(SettingsState* st);
// Returns true when the extreme-mode sweep line APPEARED, DISAPPEARED or changed its text.
// Unlike hVCacheActive its wording is live (the counts move every tick), so the caller has to
// treat a text-only change as a repaint even when the row's height did not move.
bool RefreshExtremeSweptStatus(SettingsState* st);
// Recomputes which profile the engine is governing and, when the rule allows, moves the
// editor onto it. Returns true when the selection actually moved.
bool RefreshGoverningProfile(SettingsState* st, HWND hwnd);
// THE (i) ICONS' GEOMETRY. Defined further down with the rest of the icon's code - the
// painter and the tooltip that belong with it - but SettingsLayout, which sits above that
// block, is what places them. Declared rather than moved so the icon stays one story in
// one place.
int InfoIconSide(int dpi);
int CheckBoxContentWidth(HWND box, HDC dc, int dpi, int maxW);

// The owner-draw button kind, parked on the control itself. GWLP_USERDATA is zero for a
// control nobody stamped, so the stored value is kind+1 and 0 reads back as Secondary -
// a button that lost its kind is drawn quietly rather than as the primary action.
void SetButtonKind(HWND h, theme::ButtonKind k) {
    if (h) SetWindowLongPtrW(h, GWLP_USERDATA, static_cast<LONG_PTR>(static_cast<int>(k)) + 1);
}

theme::ButtonKind ButtonKindOf(HWND h) {
    LONG_PTR v = h ? GetWindowLongPtrW(h, GWLP_USERDATA) : 0;
    if (v <= 0) return theme::ButtonKind::Secondary;
    return static_cast<theme::ButtonKind>(static_cast<int>(v) - 1);
}

// A themed BS_AUTOCHECKBOX draws its own label with the visual style's text colour - near
// black - and ignores the colour set in WM_CTLCOLORBTN entirely. On a dark card that is an
// invisible label, and there is no way to recolour it while the control stays themed.
//
// SetWindowTheme(h, L"", L"") is the DOCUMENTED way off that path: the control falls back to
// classic drawing, which does honour WM_CTLCOLORBTN, so the label becomes readable. The cost
// is that the tick box itself is drawn classic (a light box) rather than themed. That is a
// deliberate, stated trade - the alternative routes are BS_OWNERDRAW, which silently breaks
// BM_SETCHECK/BM_GETCHECK on a checkbox and so would change behaviour, and the undocumented
// uxtheme ordinals that theme.h refuses on purpose.
//
// Bound at runtime rather than linked, so no new import is added to the exe.
void UseClassicChrome(HWND h) {
    typedef HRESULT(WINAPI * SetWindowThemeFn)(HWND, LPCWSTR, LPCWSTR);
    static SetWindowThemeFn fn = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        HMODULE m = LoadLibraryW(L"uxtheme.dll");   // kept for process life, as comctl32 does
        if (m) fn = reinterpret_cast<SetWindowThemeFn>(
                        reinterpret_cast<void*>(GetProcAddress(m, "SetWindowTheme")));
    }
    if (fn && h) fn(h, L"", L"");
}

// ---------------------------------------------------------------------------
// Owner-drawn check boxes
// ---------------------------------------------------------------------------
// WHY A SUBCLASS RATHER THAN BS_OWNERDRAW, AND THIS IS MEASURED, NOT ASSUMED:
// BS_CHECKBOX/BS_AUTOCHECKBOX and BS_OWNERDRAW share the low nibble of the button style, so
// `BS_AUTOCHECKBOX | BS_OWNERDRAW` is 0x03 | 0x0B == 0x0B - the auto-checkbox semantics are
// not combined, they are erased. A probe on this machine created all three variants and read
// the style back plus the check state:
//     BS_AUTOCHECKBOX               actual_low=0x03  set1_get=1  afterclick=1
//     BS_OWNERDRAW                  actual_low=0x0B  set1_get=0  afterclick=0
//     BS_AUTOCHECKBOX|BS_OWNERDRAW  actual_low=0x0B  set1_get=0  afterclick=0
// On a BS_OWNERDRAW button BM_SETCHECK is a no-op and BM_GETCHECK always answers 0, so there
// would be NO check state on the control to read - and these four boxes drive real settings
// (start-with-Windows, notifications, auto-pin, profile enabled). Drawing from a cached bool
// instead would let the picture disagree with what the app is actually configured to do.
//
// So the control keeps BS_AUTOCHECKBOX and every behaviour with it - click and space-bar
// toggling, BM_GETCHECK/BM_SETCHECK, tab order, BN_CLICKED - and only its PIXELS are taken
// over, in WM_PAINT, with the state read back out of the control on every paint.
//
// The one complication: a button repaints itself DIRECTLY, outside WM_PAINT, on BM_SETCHECK,
// clicks, focus changes and enable changes. Measured: a plain subclass that owns WM_PAINT
// still ends up with 169 system-drawn pixels on its surface after one BM_SETCHECK. Clearing
// WS_VISIBLE across the default handling gives that direct draw an empty visible region, and
// the InvalidateRect afterwards routes the repaint back through our WM_PAINT; with that in
// place the same probe reports 0 foreign pixels through set/click/space/focus/enable/text
// while the check state still reads 1/0/1/0 exactly as the stock control does. The style bit
// is restored immediately and never touched by ShowWindow, so nothing is actually hidden.
constexpr UINT_PTR kCheckSubclassId = 1;

LRESULT SilentDefault(HWND h, UINT msg, WPARAM wp, LPARAM lp, bool repaint) {
    const LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    const bool visible = (style & WS_VISIBLE) != 0;
    if (visible) SetWindowLongPtrW(h, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_VISIBLE));
    const LRESULT r = DefSubclassProc(h, msg, wp, lp);
    if (visible) SetWindowLongPtrW(h, GWL_STYLE, style);
    if (repaint) InvalidateRect(h, nullptr, FALSE);
    return r;
}

LRESULT CALLBACK CheckBoxProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id,
                              DWORD_PTR ref) {
    (void)ref;
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;                     // the whole surface is painted in WM_PAINT
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (dc) {
                RECT rc;
                GetClientRect(h, &rc);
                HWND parent = GetParent(h);

                // The card under this control is drawn by the PARENT, and WS_CLIPCHILDREN
                // keeps the parent's paint out of this rect, so there is nothing behind us to
                // preserve. Asking the parent for its WM_CTLCOLORBTN brush reproduces exactly
                // what the classic check box already did with that brush, so the background
                // colour is unchanged from before this owner-draw.
                HBRUSH bg = nullptr;
                if (parent)
                    bg = reinterpret_cast<HBRUSH>(
                        SendMessageW(parent, WM_CTLCOLORBTN, reinterpret_cast<WPARAM>(dc),
                                     reinterpret_cast<LPARAM>(h)));
                if (bg) FillRect(dc, &rc, bg);

                DRAWITEMSTRUCT di;
                ZeroMemory(&di, sizeof(di));
                di.CtlType    = ODT_BUTTON;
                di.CtlID      = static_cast<UINT>(GetDlgCtrlID(h));
                di.itemAction = ODA_DRAWENTIRE;
                di.hwndItem   = h;
                di.hDC        = dc;
                di.rcItem     = rc;
                if (!IsWindowEnabled(h)) di.itemState |= ODS_DISABLED;
                if (GetFocus() == h)     di.itemState |= ODS_FOCUS;

                // READ FROM THE CONTROL, every single paint - never from a cached bool.
                const bool checked = SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
                if (checked) di.itemState |= ODS_CHECKED;

                theme::DrawCheckBox(&di, checked, DpiOf(parent ? parent : h));
            }
            EndPaint(h, &ps);
            return 0;
        }
        // Everything that makes the stock control draw itself directly.
        case BM_SETCHECK:
        case BM_SETSTATE:
        case WM_ENABLE:
        case WM_SETTEXT:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_CHAR:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_CAPTURECHANGED:
            return SilentDefault(h, msg, wp, lp, true);
        // Suppressed as well, but without forcing a repaint: this control has no hover state
        // to show, and invalidating on every mouse move would repaint it dozens of times a
        // second for nothing.
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
            return SilentDefault(h, msg, wp, lp, false);
        case WM_NCDESTROY:
            RemoveWindowSubclass(h, CheckBoxProc, id);
            break;
        default:
            break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

// THE COMBO FRAME COVER-UP IS GONE (review W2-S, 2026-12-06). Every CBS_DROPDOWNLIST combo
// here now carries theme::InstallComboChrome, which paints the whole control itself - box,
// border, text and chevron - so there is no light system edge left to stroke over from the
// parent, and the old after-the-fact overdraw subclass went with it.

// Repaints only the chrome the PARENT draws - cards, headings, stat numbers, the ring
// gauge. The window has WS_CLIPCHILDREN, so no child is disturbed and nothing flickers.
// Use this when a drawn value changed but no control moved.
void RepaintChrome(HWND hwnd) {
    if (hwnd) InvalidateRect(hwnd, nullptr, TRUE);
}

// Repaint after a re-layout.
//
// InvalidateRect(hwnd, ...) marks only the PARENT's client area dirty. The scrolling children
// were just moved by SetWindowPos and keep whatever pixels they had, so statics smear and the
// owner-drawn core map never receives WM_PAINT at all. RDW_ALLCHILDREN is the part that fixes
// it - it pushes the invalidation down into every child - and RDW_UPDATENOW forces the paint
// out now rather than leaving a half-scrolled frame on screen until the next idle.
void RedrawSettings(HWND hwnd) {
    if (!hwnd) return;
    RedrawWindow(hwnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

// Re-runs the layout when a warning appeared or disappeared. The parent is fetched from a
// child rather than passed in, so callers that only hold the state can use it too.
void RelayoutIfWarningsChanged(SettingsState* st) {
    if (!UpdateMaskWarnings(st)) return;
    HWND parent = st->hGameMask ? GetParent(st->hGameMask) : nullptr;
    if (!parent) return;
    SettingsLayout(st, parent);
    RedrawSettings(parent);
}

LRESULT CALLBACK SettingsMsgHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && wp == PM_REMOVE && g_hSettings) {
        MSG* m = reinterpret_cast<MSG*>(lp);
        if (m->message >= WM_KEYFIRST && m->message <= WM_KEYLAST &&
            (m->hwnd == g_hSettings || IsChild(g_hSettings, m->hwnd))) {
            // 🔴 THE GPU ASSIGNMENT PANEL IS ASKED FIRST, FOR ENTER AND ESC. Nothing in the panel claims either
            // key, so IsDialogMessageW turns them into this window's IDOK and IDCANCEL - [M] a probe of this exact
            // shape (a WS_EX_CONTROLPARENT panel pumped through IsDialogMessageW of its parent) delivered id 1 for
            // Enter on the list and on an owner-draw button, and id 2 for Esc on the list and the closed picker.
            // Here IDOK saves config.ini and closes Settings, and IDCANCEL closes it; v0.5.5's own window did
            // nothing on Enter and closed only itself on Esc. Worse, [M] Esc in the read-only multiline path box
            // made the edit post WM_CLOSE to the panel, which destroyed it (the tab stays empty until Settings is
            // reopened). The panel answers both keys as its own Cancel and its focused button. It also takes Tab while
            // focus is in that path box, where [M] IsDialogMessageW hands Tab to the edit and focus never leaves it.
            if (GpuPanelKey(GetDlgItem(g_hSettings, IDC_GPU_PANEL), *m) || IsDialogMessageW(g_hSettings, m)) {
                m->message = WM_NULL;
                m->wParam = 0;
                m->lParam = 0;
            }
        }
    }
    return CallNextHookEx(g_msgHook, code, wp, lp);
}

std::wstring ConfidenceSentence(const Topology& t) {
    switch (t.confidence) {
        case Confidence::High:
            return L"Detection confidence: High - the cache domains are clearly "
                   L"distinguishable, so the derived masks should be correct as they stand.";
        case Confidence::Medium:
            return L"Detection confidence: MEDIUM. The cache domains report the same L3 "
                   L"size, so which one is \"CCD0\" is a guess, not a measurement. Check the "
                   L"map below and edit it if the wrong cores are selected.";
        default:
            return L"Detection confidence: NONE. Only one cache domain was found, so there "
                   L"is no CCD split for this tool to use. Only the SMT masks will change "
                   L"anything on this machine.";
    }
}

std::wstring TopologyBlock(const Topology& t) {
    std::wstring s = t.summary;
    if (s.empty()) {
        s = std::wstring(L"Topology: ") + KindName(t.kind) + L", " +
            std::to_wstring(t.domains.size()) + L" cache domain(s), " +
            std::to_wstring(t.totalLogicalProcessors) + L" logical processors.";
    }
    s += L"\r\n";
    s += ConfidenceSentence(t);
    return s;
}

// ---------------------------------------------------------------------------
// The mask combos
//
// WHAT A ROW IS, AND WHY THE ANSWER IS ITEM DATA RATHER THAN TEXT.
//
// The two Profiles-page combos carry one row that is NOT a mask: the "Add mask..." action, so a
// user can create a mask without walking over to the Core map page (which keeps its own button
// beside its own combo and therefore does NOT get the row). Every consumer of these combos -
// StoreUiToProfile above all - has to be able to tell that row from a mask.
//
// It is told apart by CB_SETITEMDATA / CB_GETITEMDATA, never by comparing the caption. A config
// can contain a mask literally named "Add mask...": ValidateNewMaskName refuses that name now,
// but a hand-edited file or one written by an older build can still hold one, and two rows
// carrying the same string are indistinguishable by text. The stamp is written by exactly one
// function - FillMaskCombo below - so it cannot be forged from the config.
//
// CB_GETITEMDATA on a row nobody stamped returns 0, so kMaskItemMask MUST be 0: an unstamped row
// then reads as a mask, which is the harmless direction (FindMask simply fails to find it). The
// dangerous direction - the action read back as configuration - needs the positive value.
enum : LPARAM {
    kMaskItemMask = 0,   // a mask from Config::masks
    kMaskItemAdd  = 1    // the "Add mask..." action; never a mask, never stored in a profile
};

// `withAddEntry` appends the "Add mask..." row LAST, after every real mask. `select` is matched
// against mask names only, so it can never land the selection on that row.
void FillMaskCombo(HWND combo, const Config& c, const std::wstring& select,
                   bool withAddEntry = false) {
    if (!combo) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    int sel = -1;
    for (size_t i = 0; i < c.masks.size(); ++i) {
        // The INDEX CB_ADDSTRING returns, not the loop counter: it is what CB_SETITEMDATA and
        // CB_SETCURSEL address, and it stays correct if an add is ever refused.
        const LRESULT item = SendMessageW(combo, CB_ADDSTRING, 0,
                                          reinterpret_cast<LPARAM>(c.masks[i].name.c_str()));
        if (item < 0) continue;   // CB_ERR / CB_ERRSPACE
        SendMessageW(combo, CB_SETITEMDATA, static_cast<WPARAM>(item), kMaskItemMask);
        if (!select.empty() && IEquals(c.masks[i].name, select)) sel = static_cast<int>(item);
    }
    if (withAddEntry) {
        const LRESULT item = SendMessageW(combo, CB_ADDSTRING, 0,
                                          reinterpret_cast<LPARAM>(AddMaskEntryCaption().c_str()));
        if (item >= 0)
            SendMessageW(combo, CB_SETITEMDATA, static_cast<WPARAM>(item), kMaskItemAdd);
    }
    SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
}

std::wstring ComboText(HWND combo) {
    if (!combo) return std::wstring();
    LRESULT sel = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR) return std::wstring();
    LRESULT len = SendMessageW(combo, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
    if (len <= 0) return std::wstring();
    std::vector<wchar_t> buf(static_cast<size_t>(len) + 1, L'\0');
    SendMessageW(combo, CB_GETLBTEXT, static_cast<WPARAM>(sel),
                 reinterpret_cast<LPARAM>(buf.data()));
    return std::wstring(buf.data());
}

// True when what is selected in `combo` is the "Add mask..." action rather than a mask. The
// stamp is the test; see the enum above for why the caption is not.
bool ComboSelectionIsAddMask(HWND combo) {
    if (!combo) return false;
    const LRESULT sel = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR) return false;
    return SendMessageW(combo, CB_GETITEMDATA, static_cast<WPARAM>(sel), 0) == kMaskItemAdd;
}

// The name of the MASK a combo has selected - empty when nothing is selected, and empty when
// the selection is the "Add mask..." action. Every caller that means "which mask did the user
// choose" wants this rather than ComboText, which would hand back the action's caption: a name
// no mask carries, which would then be written into a profile, refilled into a combo as a
// selection that matches nothing, or printed in a status sentence.
std::wstring SelectedMaskName(HWND combo) {
    if (ComboSelectionIsAddMask(combo)) return std::wstring();
    return ComboText(combo);
}

// ---------------------------------------------------------------------------
// The heavy-apps LISTBOX. It replaced a multi-line EDIT, so the two directions that used to
// be GetText/SetWindowText live here instead. Everything else - what a heavy entry MEANS,
// and Profile::heavy itself - is unchanged.
//
// IT NOW CARRIES TWO KINDS OF ROW, and the difference is load-bearing rather than cosmetic.
// The user's own entries are their configuration and are saved. The auto-pin rows are a LIVE
// READBACK of what rule 4 has moved this session; they are transient, they belong to no
// profile, and writing one into heavy= would silently turn a momentary observation into a
// permanent setting the user never asked for. The row's item data is what tells them apart,
// and HeavyItems - the one and only function that feeds Profile::heavy - filters on it.
// ---------------------------------------------------------------------------

// LB_GETITEMDATA on a row nobody stamped returns 0, so kHeavyRowManual MUST be 0: a row that
// somehow escaped its stamp is then treated as the user's, which is the harmless direction.
// The dangerous direction - an auto row read back as configuration - needs a positive value
// that only this file ever writes.
enum : LPARAM {
    kHeavyRowManual = 0,   // the user's entry; the ONLY kind that reaches Profile::heavy
    kHeavyRowAuto   = 1,   // auto-pin moved this executable; never saved
    kHeavyRowMore   = 2,   // the "+N more" caption; a sentence, not a process
    // EXTREME GAME MODE (rule 4b) swept this executable; never saved, and a DIFFERENT claim
    // from kHeavyRowAuto. Rule 4 picked its rows on measured CPU%; rule 4b took everything
    // that was not the game. Folding the two into one tag would credit the blanket sweep with
    // a decision the auto-pin rule made, and vice versa - see the note on extremeSweptOut in
    // engine.h for why the engine keeps the two sets apart in the first place.
    kHeavyRowExtreme = 3
};

// Row texts. manualOnly is the guard described above, not an optimisation.
std::vector<std::wstring> HeavyRows(const SettingsState* st, bool manualOnly) {
    std::vector<std::wstring> out;
    if (!st->hHeavy) return out;
    const LRESULT n = SendMessageW(st->hHeavy, LB_GETCOUNT, 0, 0);
    for (LRESULT i = 0; i < n; ++i) {
        const LRESULT origin = SendMessageW(st->hHeavy, LB_GETITEMDATA,
                                            static_cast<WPARAM>(i), 0);
        if (manualOnly && origin != kHeavyRowManual) continue;
        if (origin == kHeavyRowMore) continue;      // a caption is never a process name
        const LRESULT len = SendMessageW(st->hHeavy, LB_GETTEXTLEN,
                                         static_cast<WPARAM>(i), 0);
        if (len <= 0) continue;
        std::vector<wchar_t> buf(static_cast<size_t>(len) + 1, L'\0');
        const LRESULT got = SendMessageW(st->hHeavy, LB_GETTEXT, static_cast<WPARAM>(i),
                                         reinterpret_cast<LPARAM>(buf.data()));
        if (got <= 0) continue;
        std::wstring s = Trim(std::wstring(buf.data(), static_cast<size_t>(got)));
        if (!s.empty()) out.push_back(s);
    }
    return out;
}

// THE CONFIG-FACING DIRECTION. StoreUiToProfile writes Profile::heavy from this and from
// nothing else, so this is the single place the auto-pin rows have to be kept out of - and
// they are kept out by construction rather than by every caller remembering to.
std::vector<std::wstring> HeavyItems(const SettingsState* st) {
    return HeavyRows(st, true);
}

// How many rows at the FRONT of the list are the user's. The auto-pin rows are always a
// contiguous tail, which is what lets SyncAutoPinRows delete them without disturbing a single
// manual index, and what makes this a count rather than a search.
int ManualRowCount(const SettingsState* st) {
    if (!st->hHeavy) return 0;
    const LRESULT n = SendMessageW(st->hHeavy, LB_GETCOUNT, 0, 0);
    LRESULT i = 0;
    while (i < n &&
           SendMessageW(st->hHeavy, LB_GETITEMDATA, static_cast<WPARAM>(i), 0)
               == kHeavyRowManual) {
        ++i;
    }
    return static_cast<int>(i);
}

void SetHeavyItems(SettingsState* st, const std::vector<std::wstring>& v) {
    st->heavyCanonical = v;
    if (!st->hHeavy) return;
    std::set<std::wstring> running;
    for (const auto& entry : st->cpuByExe) running.insert(entry.first);
    std::vector<std::wstring> itemKeys;
    itemKeys.reserve(v.size());
    for (const auto& entry : v) itemKeys.push_back(ToLower(BaseName(Trim(entry))));
    // Profile load is the one safe settling point. Re-sorting on the status timer would make
    // rows dance when processes start or stop and could move one out from under a click.
    const std::vector<std::wstring> ordered = OrderHeavyByActivity(v, itemKeys, running);
    SendMessageW(st->hHeavy, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < ordered.size(); ++i) {
        const LRESULT row = SendMessageW(st->hHeavy, LB_ADDSTRING, 0,
                                         reinterpret_cast<LPARAM>(ordered[i].c_str()));
        if (row >= 0)
            SendMessageW(st->hHeavy, LB_SETITEMDATA, static_cast<WPARAM>(row),
                         kHeavyRowManual);
    }
    // The reset took the readback rows with it, so the cache no longer describes the
    // control. Left stale, the next sync would compare equal and never put them back.
    st->autoRows.clear();
    st->autoRowKinds.clear();
    st->autoTotal = 0;
    st->sweptExes.clear();
    st->extremeProcTotal = 0;
    st->extremeNotApplied = 0;
}

// Appends one entry, case-insensitively de-duplicated, and selects it.
void HeavyAppend(SettingsState* st, const std::wstring& raw) {
    std::wstring name = Trim(raw);
    if (name.empty() || !st->hHeavy) return;
    std::vector<std::wstring> v = HeavyItems(st);
    for (size_t i = 0; i < v.size(); ++i)
        if (IEquals(v[i], name)) return;
    // INSERTED at the end of the manual block, not appended to the list: the auto rows are a
    // tail and every other function here relies on that. LB_ADDSTRING would put the user's
    // new entry after them and break the invariant on the very first use of this button.
    const LRESULT row = SendMessageW(st->hHeavy, LB_INSERTSTRING,
                                     static_cast<WPARAM>(ManualRowCount(st)),
                                     reinterpret_cast<LPARAM>(name.c_str()));
    if (row < 0) return;
    st->heavyCanonical.push_back(name);
    SendMessageW(st->hHeavy, LB_SETITEMDATA, static_cast<WPARAM>(row), kHeavyRowManual);
    SendMessageW(st->hHeavy, LB_SETCURSEL, static_cast<WPARAM>(row), 0);
    // The executable the user has just named themselves must stop being reported as one the
    // app chose, or it sits in the list twice with two different explanations.
    SyncAutoPinRows(st);
    // The new row is selected, and LB_SETCURSEL sends no LBN_SELCHANGE.
    SyncHeavyRemoveEnable(st);
}

// ---------------------------------------------------------------------------
// Profile list: ordering, filtering, and the row <-> profile mapping
// ---------------------------------------------------------------------------

// The listbox row currently showing profile `profileIdx`, or -1 when the search box has
// filtered it out. Callers must never assume a row index IS a profile index.
int RowForProfile(const SettingsState* st, int profileIdx) {
    if (profileIdx < 0) return -1;
    for (size_t i = 0; i < st->rows.size(); ++i)
        if (st->rows[i] == static_cast<size_t>(profileIdx)) return static_cast<int>(i);
    return -1;
}

int ProfileForRow(const SettingsState* st, int row) {
    if (row < 0 || row >= static_cast<int>(st->rows.size())) return -1;
    return static_cast<int>(st->rows[static_cast<size_t>(row)]);
}

// Case-insensitive substring match over the profile NAME and its game exe - the two things a
// user would type to find a profile.
bool ProfileMatchesFilter(const Profile& p, const std::wstring& lowerFilter) {
    if (lowerFilter.empty()) return true;
    std::wstring hay = ToLower(p.name) + L" " + ToLower(p.game);
    return hay.find(lowerFilter) != std::wstring::npos;
}

void RefreshProfileList(SettingsState* st) {
    if (!st->hProfList) return;
    st->loading = true;
    SendMessageW(st->hProfList, LB_RESETCONTENT, 0, 0);
    st->rows.clear();
    st->sepRow = -1;

    // ORDER COMES FROM THE MODEL, not from vector order: recently-used profiles first, newest
    // at the top, then everything else. `sepAfter` is how many of those leading entries were
    // recently used, i.e. where the divider belongs - or -1 for "no divider".
    int sepAfter = -1;
    const std::vector<size_t> order = st->work.ProfilesForDisplay(&sepAfter);
    const std::wstring flt = ToLower(Trim(GetText(st->hSearch)));

    int keptRecent = 0;
    for (size_t k = 0; k < order.size(); ++k) {
        const size_t pi = order[k];
        if (pi >= st->work.profiles.size()) continue;
        const Profile& p = st->work.profiles[pi];
        if (!ProfileMatchesFilter(p, flt)) continue;
        const std::wstring label = (p.enabled ? L"[x] " : L"[ ] ") + p.name;
        const LRESULT row = SendMessageW(st->hProfList, LB_ADDSTRING, 0,
                                         reinterpret_cast<LPARAM>(label.c_str()));
        if (row < 0) continue;                       // LB_ERR / LB_ERRSPACE
        SendMessageW(st->hProfList, LB_SETITEMDATA, static_cast<WPARAM>(row),
                     static_cast<LPARAM>(pi));
        st->rows.push_back(pi);
        if (sepAfter >= 0 && static_cast<int>(k) < sepAfter) ++keptRecent;
    }
    // A divider under the last visible row would be a line with nothing under it, and a
    // divider above the first would have nothing over it, so both are suppressed.
    if (keptRecent > 0 && keptRecent < static_cast<int>(st->rows.size()))
        st->sepRow = keptRecent;

    if (st->selProfile >= static_cast<int>(st->work.profiles.size()))
        st->selProfile = static_cast<int>(st->work.profiles.size()) - 1;
    if (st->selProfile < 0 && !st->rows.empty())
        st->selProfile = static_cast<int>(st->rows[0]);
    // A filtered-out selection keeps the editor on the profile the user was editing rather
    // than silently jumping to another one; the list simply shows nothing selected.
    SendMessageW(st->hProfList, LB_SETCURSEL,
                 static_cast<WPARAM>(RowForProfile(st, st->selProfile)), 0);
    st->loading = false;
    InvalidateRect(st->hProfList, nullptr, TRUE);

    // The tab carries the count so it is readable without opening the page.
    if (st->hNav) {
        theme::TabBarSetBadge(st->hNav, IDC_NAV_PROFILES,
                              st->work.profiles.empty()
                                  ? std::wstring()
                                  : std::to_wstring(st->work.profiles.size()));
    }
}

// The one STATIC caption left beside the auto-pin percent field. It was three; the seconds
// field and its two captions are gone. The test is HWND identity, never a control-id range
// and never a walk over the children.
bool IsAutoPinLabel(const SettingsState* st, HWND ctl) {
    if (!st || !ctl) return false;
    return ctl == st->hPctLbl;
}

// Is a profile selected at all? Every per-profile control is dead without one, and three
// places needed the same three-line test.
bool HasSelectedProfile(const SettingsState* st) {
    return st && st->selProfile >= 0 &&
           st->selProfile < static_cast<int>(st->work.profiles.size());
}

// THE HEAVY LIST'S Remove IS LIVE ONLY WHEN IT CAN ACT (review W2-S, 2026-12-06). Remove
// deletes the selected row and refuses anything but one of the user's own entries
// (kHeavyRowManual) - see IDC_HEAVYREM - so a Danger button that is lit with nothing it could
// delete was a promise the click would not keep. The existing reason stays and is ANDed in:
// with no profile selected every per-profile control is greyed (LoadProfileToUi).
//
// Re-evaluated on LBN_SELCHANGE, after every rebuild of the list (SetHeavyItems through
// LoadProfileToUi, SyncAutoPinRows, HeavyAppend, the Remove itself) and on every profile
// switch - LB_SETCURSEL and LB_RESETCONTENT send no notification of their own.
void SyncHeavyRemoveEnable(SettingsState* st) {
    if (!st || !st->hHeavyRem) return;
    bool canAct = false;
    if (st->hHeavy) {
        const LRESULT row = SendMessageW(st->hHeavy, LB_GETCURSEL, 0, 0);
        canAct = row >= 0 &&
                 SendMessageW(st->hHeavy, LB_GETITEMDATA, static_cast<WPARAM>(row), 0) ==
                     kHeavyRowManual;
    }
    const bool want = HasSelectedProfile(st) && canAct;
    if ((IsWindowEnabled(st->hHeavyRem) != FALSE) != want)
        EnableWindow(st->hHeavyRem, want ? TRUE : FALSE);
}

// THE ONE PLACE THAT DECIDES WHETHER THE AUTO-PIN GROUP IS LIVE, so the check box, the
// icon, the caption, the percent field and the status line cannot disagree with each other.
// Two independent reasons switch it off, and neither is a stored setting being changed:
//   * no profile is selected - nothing to configure;
//   * extreme game mode is ticked - see AutoPinControlsEnabled in settings_warning.h for
//     why the rule is then a strict subset of a sweep that already ran.
bool AutoPinGroupLive(const SettingsState* st) {
    return HasSelectedProfile(st) && AutoPinControlsEnabled(IsChecked(st->hExtreme));
}

// True while the auto-pin rule is off, i.e. while that caption describes a field that has no
// effect. Derived from the check box and from the group's own live test, so the colour cannot
// drift out of step with the enabled state of the EDIT field.
bool AutoPinLabelsAreDim(const SettingsState* st) {
    return !(st && AutoPinGroupLive(st) && IsChecked(st->hAutoPin));
}

void SyncAutoPinEnable(SettingsState* st) {
    // THE WHOLE GROUP GREYS TOGETHER WHEN EXTREME MODE IS ON, AND NOTHING IS UNCHECKED.
    // BM_GETCHECK still answers on a disabled check box, so StoreUiToProfile keeps writing
    // the operator's own Profile::autoPin back out and turning extreme mode on and off again
    // leaves their setting exactly as it was. Unchecking here would have been one line
    // shorter and would silently destroy a saved preference.
    const bool group = AutoPinGroupLive(st);
    EnableWindow(st->hAutoPin, group ? TRUE : FALSE);
    // The icon is part of the group and dims with it - but it is NOT disabled, because a
    // disabled window receives no mouse messages and its tooltip would never appear. See
    // DrawInfoIcon: it reads hAutoPin's enabled state, so all this needs is the repaint.
    if (st->hAutoInfo) InvalidateRect(st->hAutoInfo, nullptr, TRUE);
    bool on = group && IsChecked(st->hAutoPin);
    // The EDIT field stays genuinely disabled: refusing keystrokes into a field that has no
    // effect is real interaction semantics, not decoration.
    EnableWindow(st->hPct, on);
    // Its input box's border shows that state and is the parent's paint.
    if (st->hPct) InvalidateInputBox(GetParent(st->hPct), st->pctBox);

    // The STATIC caption is NOT disabled. A disabled STATIC paints its caption twice - once
    // in COLOR_3DHILIGHT offset by one pixel, once in COLOR_GRAYTEXT - and that emboss happens
    // inside the control's own paint, where WM_CTLCOLORSTATIC cannot reach it. On a light
    // dialog it reads as "greyed out"; on this dark card the highlight pass is a near-white
    // ghost one pixel from every glyph, so the text looks smeared. It is left enabled and
    // dimmed to textDim in WM_CTLCOLORSTATIC instead. Nothing else repaints it when the rule
    // is toggled - its enabled state no longer changes - so ask for the repaint here.
    if (st->hPctLbl) InvalidateRect(st->hPctLbl, nullptr, TRUE);
    // Turning the rule on or off changes which of the five states it is in, and the status
    // line has to say so on the click rather than up to a second later.
    RefreshAutoPinStatus(st);
    // The "% CPU" unit and the status dot are both drawn by the PARENT, so they need the
    // parent's repaint rather than a child's.
    HWND parent = st->hAutoPin ? GetParent(st->hAutoPin) : nullptr;
    if (parent) InvalidateRect(parent, nullptr, TRUE);
    // The meters lose their colour ramp when the rule cannot fire.
    if (st->hHeavy) InvalidateRect(st->hHeavy, nullptr, TRUE);
}

void LoadProfileToUi(SettingsState* st) {
    st->loading = true;
    const bool has = HasSelectedProfile(st);
    Profile empty;
    const Profile& p = has ? st->work.profiles[static_cast<size_t>(st->selProfile)] : empty;

    SetChecked(st->hEnabled, p.enabled);
    SetWindowTextW(st->hGame, p.game.c_str());
    // true: these two combos carry the "Add mask..." row. The Core map's combo does not - it
    // has the button beside it already.
    FillMaskCombo(st->hGameMask, st->work, p.gameMask, true);
    SetHeavyItems(st, p.heavy);
    FillMaskCombo(st->hHeavyMask, st->work, p.heavyMask, true);
    // SetHeavyItems has just dropped the previous profile's readback rows along with its
    // entries. Refilled here rather than left to the timer: a second of a profile's heavy
    // list with the auto rows missing reads as "the rule has stopped", which is the exact
    // misreading this feature exists to prevent.
    SyncAutoPinRows(st);
    SetChecked(st->hAutoPin, p.autoPin);
    SetChecked(st->hExtreme, p.extremeMode);
    SetChecked(st->hPauseOthers, p.pauseOthers);
    SetChecked(st->hBgPause, p.pauseInBackground);
    if (st->hBgPauseWarning)
        ShowWindow(st->hBgPauseWarning,
                   has && p.pauseInBackground ? SW_SHOW : SW_HIDE);
    SetWindowTextW(st->hPct, std::to_wstring(p.autoPinPercent).c_str());
    // p.autoPinSeconds is deliberately NOT loaded: the seconds control is gone and this UI
    // neither reads nor writes that field any more.

    HWND editable[] = { st->hEnabled, st->hGame, st->hGamePick, st->hGameBrowse,
                        st->hGameMask, st->hHeavy, st->hHeavyPick, st->hHeavyAdd,
                        st->hHeavyRem, st->hHeavyMask, st->hAutoPin, st->hExtreme,
                        st->hPauseOthers,
                        st->hBgPause, st->hDup, st->hRem, st->hRen };
    for (HWND h : editable) EnableWindow(h, has ? TRUE : FALSE);
    // Remove additionally needs a selected row it can act on; SetHeavyItems above has just
    // reset the list, so this ANDs that in over the blanket enable.
    SyncHeavyRemoveEnable(st);
    // hGame's input box shows the disabled state in its border, which the parent paints.
    if (st->hGame) InvalidateInputBox(GetParent(st->hGame), st->gameBox);
    // The (i) icons are NOT in that list - see DrawInfoIcon for why they are never disabled.
    // They take their ink from the check box beside them, which just moved, so they need the
    // repaint an EnableWindow would not have given an owner-drawn STATIC anyway.
    if (st->hExtremeInfo) InvalidateRect(st->hExtremeInfo, nullptr, TRUE);
    if (st->hAutoInfo) InvalidateRect(st->hAutoInfo, nullptr, TRUE);
    st->loading = false;
    // SyncAutoPinEnable owns the percent field in every state now, the no-profile one
    // included, so the extra EnableWindow(hPct, FALSE) that used to sit here is gone rather
    // than left as a second opinion on the same control.
    // The readback belongs to the profile that was on screen a moment ago. Dropped rather
    // than left to expire on the next tick: a stage label sitting under a DIFFERENT game for
    // up to a second is a wrong answer, and this feature exists precisely so the user does
    // not have to wonder whether what they are reading is current.
    st->stageByHeavy.clear();
    st->targetStage = CpuSetStageInfo();
    st->targetStageText.clear();
    // SyncAutoPinEnable is called AFTER SetChecked(hExtreme, ...) above, which is what makes
    // the grey-out correct on the very first paint of a profile rather than only after the
    // user clicks something. The extreme-mode live line that used to be refreshed here no
    // longer exists.
    SyncAutoPinEnable(st);
    // Switching profile switches both mask selections, so the parked warnings belong to a
    // different pair of masks now.
    RelayoutIfWarningsChanged(st);
}

void StoreUiToProfile(SettingsState* st) {
    if (st->selProfile < 0 ||
        st->selProfile >= static_cast<int>(st->work.profiles.size())) return;
    Profile& p = st->work.profiles[static_cast<size_t>(st->selProfile)];
    p.enabled = IsChecked(st->hEnabled);
    p.game = Trim(GetText(st->hGame));
    // SelectedMaskName, NOT ComboText, AND THE DIFFERENCE IS THE POINT. Both mask combos carry
    // an "Add mask..." row; its caption is not a mask name. ComboText would hand it back like
    // any other string and this function would write it straight into the profile, leaving that
    // profile pointing at a mask that does not exist - a silently broken configuration the user
    // never typed. SelectedMaskName returns empty for that row (it tests the row's item data),
    // and the empty guard already here then leaves the stored mask untouched.
    std::wstring gm = SelectedMaskName(st->hGameMask);
    if (!gm.empty()) p.gameMask = gm;
    // Membership still comes from the listbox so adds and removes work. Order comes from the
    // user's canonical list so clicking between profiles can no longer silently rewrite it.
    p.heavy = RestoreCanonicalOrder(HeavyItems(st), st->heavyCanonical);
    // Same guard, same reason, for the heavy mask.
    std::wstring hm = SelectedMaskName(st->hHeavyMask);
    if (!hm.empty()) p.heavyMask = hm;
    p.autoPin = IsChecked(st->hAutoPin);
    p.extremeMode = IsChecked(st->hExtreme);
    p.pauseOthers = IsChecked(st->hPauseOthers);
    p.pauseInBackground = IsChecked(st->hBgPause);
    int v = 0;
    if (ParseIntW(Trim(GetText(st->hPct)), v)) p.autoPinPercent = v;
    // p.autoPinSeconds is left exactly as it was. ValidateAndRepair owns that field now.
}

// ---------------------------------------------------------------------------
// Live CPU% for the Heavy apps meters
// ---------------------------------------------------------------------------

// The threshold the meter marks. Read from the FIELD rather than the stored profile so the
// mark tracks what the user is typing, which is the whole point of showing it beside the
// live figure.
double AutoPinThreshold(const SettingsState* st) {
    int v = 0;
    if (st->hPct && ParseIntW(Trim(GetText(st->hPct)), v) && v > 0 && v <= 100)
        return static_cast<double>(v);
    if (st->selProfile >= 0 && st->selProfile < static_cast<int>(st->work.profiles.size()))
        return static_cast<double>(
            st->work.profiles[static_cast<size_t>(st->selProfile)].autoPinPercent);
    // THE MODEL DEFAULT, ASKED FOR RATHER THAN RESTATED. This is the last resort - nothing
    // typed in the box AND no profile selected - and it used to read a literal 8.0, which
    // was a second copy of Profile::autoPinPercent. When that default moved from 8 to 3,
    // this line would have gone on marking the meter at the OLD threshold, silently,
    // because nothing here said the two numbers were one fact. Two representations of one
    // fact drift, so ask the struct.
    return static_cast<double>(Profile().autoPinPercent);
}

// One snapshot per timer tick. The FIRST one has no predecessor, so every cpuPercent in it is
// 0 by construction and the meters stay empty until the second tick - that is a real "not
// measured yet", not a claim that nothing is busy.
void RefreshCpuTable(SettingsState* st) {
    ProcessSnapshot next;
    const int threshold = static_cast<int>(AutoPinThreshold(st) + 0.5);
    if (!next.Take(st->haveCpu ? &st->cpuSnap : nullptr, 1000,
                   GetTotalLogicalProcessors(), threshold)) {
        return;   // transient enumeration failure; keep the previous table rather than zeroing
    }
    st->cpuSnap = next;
    st->haveCpu = true;

    st->cpuByExe.clear();
    const std::map<DWORD, ProcInfo>& all = st->cpuSnap.All();
    for (std::map<DWORD, ProcInfo>::const_iterator it = all.begin(); it != all.end(); ++it) {
        // Summed across every instance of one executable, which is what a user reading
        // "chrome.exe 22%" expects and what the auto-pin rule effectively sees.
        st->cpuByExe[ToLower(it->second.name)] += it->second.cpuPercent;
    }
}

// `running` distinguishes "0% right now" from "not running at all" - the second draws the
// name dimmed, because a heavy entry naming an exe that is not on the machine is worth
// noticing rather than reporting as an idle process.
double CpuForExe(const SettingsState* st, const std::wstring& exe, bool& running) {
    running = false;
    const std::wstring key = ToLower(BaseName(Trim(exe)));
    if (key.empty()) return 0.0;
    std::map<std::wstring, double>::const_iterator it = st->cpuByExe.find(key);
    if (it == st->cpuByExe.end()) return 0.0;
    running = true;
    double v = it->second;
    if (v < 0.0) v = 0.0;
    if (v > 100.0) v = 100.0;
    return v;
}

// ---------------------------------------------------------------------------
// Which mask the target and each heavy app are CURRENTLY on
// ---------------------------------------------------------------------------
//
// READ BACK FROM WINDOWS, NEVER FROM WHAT WE MEANT TO APPLY. EngineStatus already publishes
// one mask name per governed pid and it would have been free to print - but that field is
// INTENT, and this app has measured Windows accepting an assignment and then ignoring it, and
// has measured other software holding CPU Set assignments it did not make. A row that showed
// intent would be right exactly when nobody needed to look at it.

// How many instances of one list entry are read back per tick.
//
// NOT A CPU BUDGET. MEASURED 2026-08-29 on this machine: one full readback - OpenProcess with
// PROCESS_QUERY_LIMITED_INFORMATION, the two-call GetProcessDefaultCpuSets, CloseHandle -
// costs 1.43-1.72 us, and every process on a 377-process desktop reads in about 0.6 ms. This
// is a ceiling on the pathological case (a browser or a build tool with a hundred children),
// and sixteen instances is far more than enough to notice that they disagree.
const size_t kStageProbePerEntry = 16;

// The pids paired with the creation time THIS snapshot recorded for each of them, which is
// what makes the readback pid-reuse-safe: the applier re-checks that creation time through
// the same handle it reads the mask through, and refuses to report on a pid that has been
// recycled since. It costs nothing here - the creation time is already in the snapshot the
// CPU meters just took, so there is no second enumeration and no extra syscall.
//
// A pid the snapshot does not hold is DROPPED rather than passed on with a zero creation
// time. Nothing here can vouch for it, and this row exists to answer a question about our
// process; the only such pid is the engine's game below, and one tick later our own snapshot
// has it.
std::vector<ObservedProc> ObservedFromSnapshot(const ProcessSnapshot& snap,
                                               const std::vector<DWORD>& pids) {
    std::vector<ObservedProc> out;
    out.reserve(pids.size());
    for (size_t i = 0; i < pids.size(); ++i) {
        const ProcInfo* pi = snap.Find(pids[i]);
        if (pi == nullptr) continue;
        ObservedProc o;
        o.pid = pi->pid;
        o.creationTime = pi->creationTime;   // 0 when the snapshot could not open it
        out.push_back(o);
    }
    return out;
}

// Re-reads which mask the target and every visible heavy entry are on. Costs one snapshot's
// worth of nothing extra: it reuses the ProcessSnapshot RefreshCpuTable just took, so no
// second enumeration and no second timer.
//
// Returns true when the TARGET's label changed. The heavy rows need no such answer - they are
// owner-drawn and the list is invalidated on every tick anyway - but the target's is painted
// by the parent, which only repaints when told something moved.
bool RefreshCpuSetStages(SettingsState* st) {
    const std::wstring was = st->targetStageText;
    st->stageByHeavy.clear();
    st->targetStage = CpuSetStageInfo();
    st->targetStageText.clear();
    if (!st->haveCpu) return !was.empty();   // no snapshot yet: there is nothing to ask

    // The masks the user has NAMES for, taken from the working config rather than from the
    // topology, so the answer is drawn from the same list the two combo boxes offer. A mask
    // the user hand-edited on the core map page is still their mask and still has their name.
    const std::vector<Mask>& masks = st->work.masks;

    // EVERY row, the auto-pin ones included: "which mask is it on RIGHT NOW" is the single
    // strongest piece of evidence that the rule did what it says, and a row that showed the
    // tag but no readback would be asking the user to take our word for it. HeavyRows(false)
    // rather than HeavyItems() - this direction only READS, so the config guard does not
    // apply, and applying it here would leave exactly the new rows blank.
    const std::vector<std::wstring> heavy = HeavyRows(st, false);
    for (size_t i = 0; i < heavy.size(); ++i) {
        const std::wstring key = ToLower(heavy[i]);
        if (st->stageByHeavy.find(key) != st->stageByHeavy.end()) continue;   // duplicate row
        // FindBySpec, not a basename lookup: it is the matcher the ENGINE uses, so a heavy
        // entry written as a full path is resolved here exactly as it is resolved when the
        // mask is applied, and the two cannot report different processes.
        st->stageByHeavy[key] = ReadCpuSetStage(
            ObservedFromSnapshot(st->cpuSnap, st->cpuSnap.FindBySpec(heavy[i])),
            masks, kStageProbePerEntry);
    }

    // NO PROFILE SELECTED LEAVES THE LABEL EMPTY, and LayoutPage then draws nothing. "-" is
    // reserved for a target we looked for and did not find; with no profile there is no
    // target to look for, and the two are not the same statement.
    const bool has = st->selProfile >= 0 &&
                     st->selProfile < static_cast<int>(st->work.profiles.size());
    if (!has) return was != st->targetStageText;

    std::vector<DWORD> gamePids;
    const std::wstring game = Trim(GetText(st->hGame));
    if (!game.empty()) {
        // The FIELD, not the stored profile - the same rule the CPU meters follow. What the
        // user is looking at is what the row has to describe.
        //
        // The GAME ONLY. Its descendants carry the game mask too, but this row is captioned
        // "Game:" and reporting a family under that caption would be answering a question
        // nobody asked with a value that can legitimately differ.
        //
        // AND THERE IS NO ELSE BRANCH ANY MORE. Until v0.5.4 an All Games profile named no
        // executable at all, so this asked the engine which game it had matched. Every
        // profile now names its own game, so an empty field means there is genuinely no
        // target to read a stage off, and the row correctly stays "-". The `p` binding this
        // function used to take went with that branch - it had no other reader.
        gamePids = st->cpuSnap.FindBySpec(game);
    }
    st->targetStage = ReadCpuSetStage(ObservedFromSnapshot(st->cpuSnap, gamePids),
                                      masks, kStageProbePerEntry);
    st->targetStageText = CpuSetStageLabel(st->targetStage);
    return was != st->targetStageText;
}

// ---------------------------------------------------------------------------
// The auto-pin status line
// ---------------------------------------------------------------------------

// Is the profile the engine matched the same one this editor is showing?
//
// The name is the primary key because that is what EngineStatus publishes. The game
// executable is a SECOND key, so a profile the user renamed but has not applied yet is still
// recognised as the running one instead of silently reporting "another profile is active".
bool StatusDescribesProfile(const EngineStatus& s, const Profile& p) {
    if (!s.active) return false;
    if (!s.profileName.empty() && IEquals(s.profileName, p.name)) return true;
    if (s.gamePid != 0 && !p.game.empty()) {
        const std::wstring want = ToLower(BaseName(Trim(p.game)));
        for (size_t i = 0; i < s.governed.size(); ++i) {
            if (s.governed[i].pid != s.gamePid) continue;
            return !want.empty() && IEquals(s.governed[i].name, want);
        }
    }
    return false;
}

// Does the game own the foreground? This is precondition (b) of ComputeDesired rule 4,
// evaluated against exactly what EngineStatus publishes.
//
// The game SET is the game pid plus its non-excluded descendants, and EngineStatus does not
// publish that set as a set - it publishes one mask name per governed pid. So a descendant is
// recognised by its mask name, and ONLY when the two mask names differ: if a profile points
// its game mask and its heavy mask at the same mask, a governed pid's mask name cannot say
// which set it came from, and the conservative answer there is "not the game", which
// under-claims rather than over-claims.
bool GameOwnsForeground(const EngineStatus& s) {
    const DWORD fg = GetForegroundPid();
    if (fg == 0) return false;
    if (s.gamePid != 0 && fg == s.gamePid) return true;
    if (s.gameMaskName.empty()) return false;
    if (IEquals(s.gameMaskName, s.heavyMaskName)) return false;
    for (size_t i = 0; i < s.governed.size(); ++i) {
        if (s.governed[i].pid != fg) continue;
        return IEquals(s.governed[i].maskName, s.gameMaskName);
    }
    return false;
}

// The exe this profile's rule waits on, for the sentence. A profile that names no game has
// nothing to wait on, and "the game" is the honest placeholder - the status line above
// already says in as many words that the rule can never match. Until v0.5.4 there was a
// third answer, "a detected game", for the All Games profile; nothing can produce it now.
std::wstring AutoPinGameLabel(const Profile& p) {
    const std::wstring g = BaseName(Trim(p.game));
    return g.empty() ? std::wstring(L"the game") : g;
}

// The mask the rule moves processes ONTO. Read from the combo so it tracks the editor, with
// the stored value as the fallback for the moment before the combo has a selection.
std::wstring AutoPinTargetMask(const SettingsState* st, const Profile& p) {
    // SelectedMaskName: while the "Add mask..." prompt is up that row IS the combo's selection,
    // and this window's 1 s timer keeps running behind the modal dialog. ComboText would put the
    // action's caption into the sentence as though it were a mask.
    std::wstring m = SelectedMaskName(st->hHeavyMask);
    if (m.empty()) m = p.heavyMask;
    return m.empty() ? std::wstring(L"the background mask") : m;
}

// ---------------------------------------------------------------------------
// The auto-pin rows
// ---------------------------------------------------------------------------

// HOW MANY AUTO ROWS ARE SHOWN AT ONCE, and why there is a limit at all.
//
// The set is unbounded in principle: rule 4 admits every process over the threshold and the
// user may set that threshold to 1%. The list has a minimum of Dp(52) and grows with the window -
// and the user's OWN entries are the editable half of it. Letting the readback grow without
// limit would push the rows they came here to edit out of view behind a scrollbar, so the
// feature that explains auto-pin would break the control it was added to.
//
// Scrolling was the alternative and it is worse: the manual rows stay reachable but only by
// scrolling past a readout, and the row a user is looking for moves every time the auto set
// changes. Capping keeps the editable rows where they were and costs one honest caption.
//
// Eight, and the caption, rather than three: the measured case had SEVEN governed processes,
// so a cap that hides the normal case would report the feature as busier than it is.
const size_t kAutoRowsShown = 8;

// HOW MANY EXTREME-MODE ROWS ARE SHOWN AT ONCE, and why it is SMALLER than the auto-pin cap
// rather than larger.
//
// The set is genuinely unbounded here rather than only in principle: [M] this machine's own
// log shows rule 4b refusing "44 processes in 38 apps" in a single tick, and the refusals are
// a SUBSET of what it moved. Six is what is left of the list once the user's own entries and
// the auto-pin readback have had their rows - the editable rows are the ones this control
// exists for, and a readback that pushes them behind a scrollbar breaks the control it was
// added to explain. The COUNT is not capped: the sentence under the check box carries the
// whole of it, which is the split the auto-pin feature already uses.
const size_t kExtremeRowsShown = 6;

// Rebuilds the auto-pin rows at the END of the heavy list from what the ENGINE published.
// Returns true when the rows actually moved.
//
// Called from the one 1 s status timer this window already runs - no second timer; this app
// exists to save CPU and a timer that fires four times a minute to redraw a list nobody is
// looking at would be the wrong kind of feature. Costs one GetStatus (a mutex and a copy)
// plus one pass over the governed vector, and touches the control at all only when the set
// differs from the cached one - LB_DELETESTRING/LB_ADDSTRING churn once a second would reset
// the selection and the scroll position while the user was reading the list.
bool SyncAutoPinRows(SettingsState* st) {
    if (!st || !st->hHeavy) return false;

    std::vector<std::wstring> rows;
    std::vector<LPARAM> kinds;
    std::vector<SweptExe> swept;
    st->autoApplyByExe.clear();
    size_t total = 0;
    size_t procTotal = 0;
    size_t notApplied = 0;
    bool haveMore = false;

    const bool has = st->selProfile >= 0 &&
                     st->selProfile < static_cast<int>(st->work.profiles.size());
    if (has && st->engine) {
        const Profile& p = st->work.profiles[static_cast<size_t>(st->selProfile)];
        const EngineStatus s = st->engine->GetStatus();
        // ONLY while the engine is actually running THIS profile. Rule 1 picks one profile
        // and the rest are inert, so listing another profile's auto-pinned processes under
        // this editor would attribute them to a rule that is not running. Paused governs
        // nothing at all, and the status sentence says so on its own line.
        if (!s.paused && StatusDescribesProfile(s, p)) {
            for (size_t i = 0; i < s.governed.size(); ++i) {
                const GovernedProcess& g = s.governed[i];
                if (!g.autoPinned) continue;
                const std::wstring key = ToLower(BaseName(Trim(g.name)));
                if (key.empty()) continue;
                AutoApplySummary& summary = st->autoApplyByExe[key];
                if (g.applyResult == ApplyResult::Ok) {
                    ++summary.applied;
                } else if (g.applyResult == ApplyResult::AccessDenied) {
                    ++summary.accessDenied;
                } else {
                    ++summary.failed;
                }
            }
            // The set comes from the ENGINE, collapsed to executables by the pure helper in
            // engine.h. Nothing about rule 4 is re-decided here: a second implementation in
            // the window would be free to disagree with the first, and the disagreement
            // would look exactly like the bug this feature exists to rule out.
            const std::vector<std::wstring> manual = HeavyItems(st);
            std::vector<std::wstring> names = AutoPinnedExeNames(s, manual);
            total = names.size();
            if (names.size() > kAutoRowsShown) {
                haveMore = true;
                names.resize(kAutoRowsShown);
            }
            for (size_t i = 0; i < names.size(); ++i) {
                rows.push_back(names[i]);
                kinds.push_back(kHeavyRowAuto);
            }
            if (haveMore) {
                rows.push_back(L"+" + std::to_wstring(total - kAutoRowsShown) +
                               L" more auto-pinned");
                kinds.push_back(kHeavyRowMore);
            }

            // ---- and the extreme-mode sweep, on the same terms --------------------------
            // Same source, same collapse-to-executables, same cap-plus-caption. The rows
            // carry ONLY the executable name and nothing else, deliberately: the row text is
            // what RefreshCpuSetStages hands to FindBySpec and what CpuForExe looks the
            // meter up by, so appending a count here would silently blank both columns on
            // exactly the rows this feature added. The per-executable counts live in the
            // sentence under the check box, which has room for them.
            swept = ExtremeSweptExes(s, manual);
            procTotal = ExtremeSweptProcessCount(s);
            notApplied = ExtremeSweptNotAppliedCount(s);
            const size_t sweptShown =
                swept.size() > kExtremeRowsShown ? kExtremeRowsShown : swept.size();
            for (size_t i = 0; i < sweptShown; ++i) {
                rows.push_back(swept[i].name);
                kinds.push_back(kHeavyRowExtreme);
            }
            if (swept.size() > sweptShown) {
                rows.push_back(L"+" + std::to_wstring(swept.size() - sweptShown) +
                               L" more swept by extreme mode");
                kinds.push_back(kHeavyRowMore);
            }
        }
    }

    st->autoTotal = total;
    st->sweptExes = swept;
    st->extremeProcTotal = procTotal;
    st->extremeNotApplied = notApplied;
    if (rows == st->autoRows && kinds == st->autoRowKinds) return false;
    st->autoRows = rows;
    st->autoRowKinds = kinds;

    const int sel = static_cast<int>(SendMessageW(st->hHeavy, LB_GETCURSEL, 0, 0));
    const int top = static_cast<int>(SendMessageW(st->hHeavy, LB_GETTOPINDEX, 0, 0));

    // Drop the old readback. It is a contiguous TAIL - HeavyAppend inserts the user's entries
    // in front of it - so this walks back from the end and stops at the first manual row, and
    // no manual index moves.
    for (int i = static_cast<int>(SendMessageW(st->hHeavy, LB_GETCOUNT, 0, 0)) - 1;
         i >= 0; --i) {
        if (SendMessageW(st->hHeavy, LB_GETITEMDATA, static_cast<WPARAM>(i), 0)
                == kHeavyRowManual) {
            break;
        }
        SendMessageW(st->hHeavy, LB_DELETESTRING, static_cast<WPARAM>(i), 0);
    }
    const int manual = static_cast<int>(SendMessageW(st->hHeavy, LB_GETCOUNT, 0, 0));

    for (size_t i = 0; i < rows.size(); ++i) {
        const LRESULT row = SendMessageW(st->hHeavy, LB_ADDSTRING, 0,
                                         reinterpret_cast<LPARAM>(rows[i].c_str()));
        if (row < 0) continue;                       // LB_ERR / LB_ERRSPACE
        // From the parallel vector, never re-derived from the position: the tail now holds
        // four kinds in a fixed order, and "the last row is the caption" - which is what this
        // said while there was one caption - is false the moment there are two.
        SendMessageW(st->hHeavy, LB_SETITEMDATA, static_cast<WPARAM>(row),
                     i < kinds.size() ? kinds[i] : kHeavyRowAuto);
    }

    // A selection on one of the user's rows is exactly where they left it. A selection that
    // was on an auto row is CLEARED rather than moved to whatever now occupies that index -
    // the Remove button acts on the selection, and silently sliding it onto a different
    // process is how a user deletes an entry they never selected.
    SendMessageW(st->hHeavy, LB_SETCURSEL,
                 static_cast<WPARAM>(sel >= 0 && sel < manual ? sel : -1), 0);
    if (top >= 0) SendMessageW(st->hHeavy, LB_SETTOPINDEX, static_cast<WPARAM>(top), 0);
    // LB_SETCURSEL sends no LBN_SELCHANGE, and the selection may just have been cleared.
    SyncHeavyRemoveEnable(st);
    return true;
}

// Recomputes the state and the sentence. Returns true when either changed - the status dot is
// drawn by the PARENT, so a colour change needs the parent's repaint, not the label's.
bool RefreshAutoPinStatus(SettingsState* st) {
    if (!st->hAutoStatus) return false;

    AutoPinState want = AutoPinState::Hidden;
    std::wstring line;
    bool keptPaused = false;

    const bool has = HasSelectedProfile(st);
    if (has) {
        const Profile& p = st->work.profiles[static_cast<size_t>(st->selProfile)];
        const std::wstring game = AutoPinGameLabel(p);
        const int pct = static_cast<int>(AutoPinThreshold(st) + 0.5);
        const std::wstring pctText = std::to_wstring(pct);
        // ONE status read for this whole function. It used to be taken only in the last
        // branch below; the "Kept:" flag needs it whatever the auto-pin rule is doing,
        // because a paused game keeps its CPU sets whether or not auto-pin is ticked.
        EngineStatus s;
        if (st->engine) s = st->engine->GetStatus();
        keptPaused = ProfileGamePausedByOptimizer(s, p.name);

        // The check box, not the stored field: the sentence has to describe what the user is
        // looking at, and the box is what they just clicked.
        //
        // EXTREME MODE IS TESTED FIRST, AND IT DOES NOT REPORT "off". The setting is not off
        // - it is stored, untouched, and simply cannot add anything to a sweep that already
        // moved everything (see AutoPinControlsEnabled). Leaving this branch out would have
        // left a greyed-out line still reading "Active - 3 apps above 8% moved to Freq",
        // which is a second answer to the question the grey is already answering. Reusing
        // AutoPinState::Off is what dims the sentence and the dot: WM_CTLCOLORSTATIC and
        // AutoPinDotColour both key on that state, so no new dimming path was introduced.
        if (!AutoPinControlsEnabled(IsChecked(st->hExtreme))) {
            want = AutoPinState::Off;
            line = AutoPinSupersededByExtremeText();
        } else if (!IsChecked(st->hAutoPin)) {
            want = AutoPinState::Off;
            line = L(StatusAutoPinOff);
        } else if (!IsChecked(st->hEnabled)) {
            want = AutoPinState::Waiting;
            line = L(StatusAutoPinProfileOff);
        } else if (Trim(p.game).empty()) {
            want = AutoPinState::Waiting;
            line = L(StatusAutoPinNoGame);
        } else {
            if (s.paused) {
                want = AutoPinState::Paused;
                line = L(StatusAutoPinAppPaused);
            } else if (StatusDescribesProfile(s, p)) {
                if (GameOwnsForeground(s)) {
                    want = AutoPinState::Active;
                    // WITH THE COUNT, once there is one. "processes above 1% are being moved"
                    // is a description of the rule; "3 apps above 1% are on Freq" is a report
                    // of what happened, and the operator's complaint was that the window only
                    // ever offered the first. The rows carry the names; this carries the
                    // number and teaches the tag those rows are marked with.
                    if (st->autoTotal > 0) {
                        line = L"Active - " + std::to_wstring(st->autoTotal) +
                               L" app" + (st->autoTotal == 1 ? L"" : L"s") + L" above " +
                               pctText + L"% moved to " + AutoPinTargetMask(st, p) +
                               L", tagged AUTO above.";
                    } else {
                        line = L"Active - processes above " + pctText +
                               L"% are being moved to " + AutoPinTargetMask(st, p) + L".";
                    }
                } else {
                    want = AutoPinState::Paused;
                    line = keptPaused ? AutoPinGamePausedText(game) : AutoPinOnHoldText(game);
                }
            } else if (s.active) {
                // Rule 1: the FIRST enabled profile whose game is live wins, so a different
                // winner means this rule cannot fire even if its own game is running too.
                want = AutoPinState::Waiting;
                line = F(StatusAutoPinAnotherProfile, s.profileName);
            } else {
                want = AutoPinState::Waiting;
                line = F(StatusAutoPinWaitingForGame, game);
            }
        }
    }

    // The "Kept:" label is the PARENT's paint, so a change of the flag alone is reported as a
    // change: every caller repaints the chrome when this returns true.
    const bool keptChanged = keptPaused != st->selectedGamePaused;
    st->selectedGamePaused = keptPaused;
    const bool changed = (want != st->autoState) || (GetText(st->hAutoStatus) != line);
    if (!changed) return keptChanged;
    // The heavy list's AUTO pill goes neutral while the rule is Paused (DrawHeavyItem), so a
    // change of state repaints it here rather than relying on every caller to.
    if (want != st->autoState && st->hHeavy) InvalidateRect(st->hHeavy, nullptr, TRUE);
    st->autoState = want;
    SetWindowTextW(st->hAutoStatus, line.c_str());
    // Same rule as the parked warnings: a Profiles-page control may only become visible while
    // that page is the one on screen, or it floats over whatever page actually is.
    ShowWindow(st->hAutoStatus,
               (!line.empty() && st->page == PAGE_PROFILES) ? SW_SHOW : SW_HIDE);
    return true;
}

// ---------------------------------------------------------------------------
// The extreme-mode sweep line
// ---------------------------------------------------------------------------

// HOW MANY EXECUTABLES THE SENTENCE MAY NAME, and the character budget that backs it up.
//
// The control is a STATIC of a FIXED height (kExtremeStatusDp below), so the promise "you can
// see which ones" is kept only if the string cannot outrun that height. Two caps, because
// neither is sufficient alone: a cap on the NUMBER of names says nothing about their length,
// and a cap on LENGTH alone would let one pathological name eat the budget.
//
// [M] The budget is derived, not guessed. At 96 dpi and the window's own minimum width this
// row's text width is iw - indent - Dp(18) = 487 - 20 - 18 = 449 px; Font::UiSmall averages
// about 7 px per character there, so a line holds roughly 64 characters and three lines hold
// about 192.
//
// RE-DERIVED 2026-09-09 WHEN THE SENTENCE STOPPED SAYING "MOVED", AND AGAIN THE SAME DAY WHEN
// THE REFUSAL CLAUSE MOVED TO THE END OF IT. The row's HEIGHT has not moved through either -
// it is a fixed Dp(48), i.e. three lines, and the formatter truncates the list to fit rather
// than the row growing to fit the list - so NEITHER WM_GETMINMAXINFO's needH NOR ShowSettings'
// wantH changes. What moves is the SPLIT between the fixed head and the fixed tail:
//
//   v0.4.3   head "Extreme game mode also moved 147 processes in 62 apps to Freq: "       63
//            tail " and 58 more apps."                                                    18
//                                                                          192 - 81  =  111
//            [M] It SHIPPED as 114, because that derivation estimated the head at "about
//            60" instead of counting it. The sentence was replaced before the 3 characters
//            of overdraft could clip anything - which is why the two figures below are
//            counted, not eyeballed.
//
//   v0.4.4   head "Extreme game mode also requested Freq for 147 processes in 62 apps;
//                  41 were not applied: "                                                 89
//            tail " and 58 more apps."                                                    18
//                                                                          192 - 107 =   85
//
//   now      head "Extreme game mode also requested Freq for 147 processes in 62 apps: "  68
//            tail " and 58 more apps" 17 + "; 41 were not applied" 21 + "." 1             39
//                                                                          192 - 107 =   85
//
// [M] Every count above is len() of the literal, computed 2026-09-09, not estimated.
//
// 🔴 THE CONSTANT DID NOT CHANGE AND THAT IS NOT A COINCIDENCE WORTH TRUSTING BLINDLY: the
// refusal clause was MOVED, not resized, so 89 + 18 and 68 + 39 are both 107 and the list's
// share is 85 either way. It is re-derived rather than copied because the next rewording will
// not be a pure move, and Test_AC4e asserts head + list + tail <= 192 rather than pinning 85 -
// so a head that grows fails the test instead of silently clipping the row.
//
// THE COST IS STILL ONE NAME against v0.4.3: at a typical 23 characters
// ("msedgewebview00.exe x12") 85 holds three names where 111 held four. That is the price of
// the sentence being true, and it is the right way round - the names are a courtesy, the
// count and the refusals are the claim.
const size_t kExtremeNamesShown = 4;
const size_t kExtremeListChars = 85;

// Rebuilds the sweep sentence from the set SyncAutoPinRows cached. Returns true when the
// text changed - which INCLUDES appearing and disappearing, because an empty string is how
// this row gives its height back.
//
// CALL IT AFTER SyncAutoPinRows, ALWAYS. That function is what decides whether the engine is
// running THIS profile at all (rule 1 picks one profile and the rest are inert) and leaves
// the cache empty when it is not, so this sentence cannot attribute another profile's sweep
// to the one being edited. It is also what pins the two to a single EngineStatus.
bool RefreshExtremeSweptStatus(SettingsState* st) {
    if (!st || !st->hExtremeStatus) return false;

    std::wstring line;
    if (HasSelectedProfile(st)) {
        const Profile& p = st->work.profiles[static_cast<size_t>(st->selProfile)];
        // The mask name comes from the same helper the auto-pin sentence uses, so the two
        // sentences on this card cannot name different masks for the same profile.
        line = FormatExtremeSweptLine(st->sweptExes, st->extremeProcTotal,
                                      st->extremeNotApplied, AutoPinTargetMask(st, p),
                                      kExtremeNamesShown, kExtremeListChars);
    }

    if (GetText(st->hExtremeStatus) == line) return false;
    SetWindowTextW(st->hExtremeStatus, line.c_str());
    // Same rule as every other conditional row here: a Profiles-page control may only become
    // visible while that page is the one on screen, or it floats over whatever page is.
    ShowWindow(st->hExtremeStatus,
               (!line.empty() && st->page == PAGE_PROFILES) ? SW_SHOW : SW_HIDE);
    return true;
}

// ---------------------------------------------------------------------------
// Following the profile the engine is actually governing
// ---------------------------------------------------------------------------

// Is the keyboard focus in a control the operator could be mid-edit in?
//
// EDIT, LISTBOX and COMBOBOX only. A button or the tab bar holding focus is not an edit in
// progress, and treating it as one would suppress the follow for the whole time the Settings
// window is simply open - which is most of the time the operator would be watching for it.
//
// GetFocus is THREAD-RELATIVE and that is a feature here, not a caveat: while the game is in
// the foreground this thread has no focus window at all, so it answers null and the follow is
// free to run, which is exactly the case the operator described.
bool ProfilePageEditFocused(const SettingsState* st) {
    const HWND f = GetFocus();
    if (f == nullptr) return false;
    const HWND edits[] = { st->hSearch, st->hGame, st->hPct, st->hProfList, st->hHeavy,
                           st->hGameMask, st->hHeavyMask };
    for (HWND h : edits)
        if (h != nullptr && f == h) return true;
    return false;
}

// Is either mask combo's list dropped open? A combo with its list down is a choice in
// progress, and CB_GETDROPPEDSTATE is the only thing that can see it - the combo's own window
// still looks idle.
bool ProfilePageDropdownOpen(const SettingsState* st) {
    const HWND combos[] = { st->hGameMask, st->hHeavyMask };
    for (HWND h : combos)
        if (h != nullptr && SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != 0) return true;
    return false;
}

// Which profile in the WORKING config the engine's status describes, or -1.
//
// StatusDescribesProfile is the existing answer to "is this profile the active one" and is
// used unchanged: it keys on the published profile NAME first and falls back to the game
// executable, so a profile the operator has renamed but not yet applied is still recognised.
// Re-deriving the match here would be a second implementation of rule 1.
//
// WHAT CHANGED IN v0.4.4 IS THE SEARCH, NOT THE MATCHER. This loop took the FIRST profile
// that answered yes, and "yes" includes the executable fallback - so with two profiles naming
// one executable it could return the wrong one while the exact name sat further down the
// list. The two kinds of match are now separated and ranked by PickGoverningProfile, which
// is where the rule is written and tested; this function only gathers the evidence.
int GoverningProfileIndex(const SettingsState* st, const EngineStatus& s) {
    if (s.paused) return -1;

    std::vector<bool> exact(st->work.profiles.size(), false);
    std::vector<bool> fallback(st->work.profiles.size(), false);
    for (size_t i = 0; i < st->work.profiles.size(); ++i) {
        const Profile& p = st->work.profiles[i];
        if (!StatusDescribesProfile(s, p)) continue;
        // The same test StatusDescribesProfile makes first, asked separately so the two
        // reasons it can answer yes stop being one answer.
        if (!s.profileName.empty() && IEquals(s.profileName, p.name)) exact[i] = true;
        else fallback[i] = true;
    }
    return PickGoverningProfile(exact, fallback);
}

bool RefreshGoverningProfile(SettingsState* st, HWND hwnd) {
    if (!st || !st->engine) return false;
    const EngineStatus s = st->engine->GetStatus();
    const int idx = GoverningProfileIndex(st, s);
    const bool governingPaused =
        idx >= 0 && static_cast<size_t>(idx) < st->work.profiles.size() &&
        ProfileGamePausedByOptimizer(s, st->work.profiles[static_cast<size_t>(idx)].name);

    // THE LATCH IS RELEASED BY THE ENGINE, NOT BY A TIMER. A change in the published profile
    // name is the operator swapping games, which is the one event they explicitly asked to be
    // followed - so whatever selection they made while the previous game was in front stops
    // suppressing it. Released on the way OUT of a profile too (name -> empty), because
    // "the game exited" is just as much a change of what is governing.
    const std::wstring nameNow = s.paused ? std::wstring() : s.profileName;
    if (nameNow != st->governingName) {
        st->governingName = nameNow;
        st->followPinned = false;
    }

    bool moved = false;
    if (idx != st->governingProfile || governingPaused != st->governingPaused) {
        st->governingProfile = idx;
        st->governingPaused = governingPaused;
        // The governing pill moved or changed between NOW and PAUSED, and the list only
        // repaints when told.
        if (st->hProfList) InvalidateRect(st->hProfList, nullptr, TRUE);
    }

    ProfileFollowInputs in;
    in.haveGoverning = (idx >= 0);
    in.governingIndex = idx;
    in.selectedIndex = st->selProfile;
    in.editingFocus = ProfilePageEditFocused(st);
    in.dropdownOpen = ProfilePageDropdownOpen(st);
    // A modal prompt disables this window - see RunModalLoop - and its own message pump keeps
    // this window's 1 s timer running behind it. Re-loading the editor under a rename box
    // would change the profile the name is about to be written to.
    in.modalUp = (hwnd != nullptr && IsWindowEnabled(hwnd) == FALSE);
    in.userChoseSelection = st->followPinned;

    if (!ShouldFollowGoverningProfile(in)) return false;

    // EXACTLY WHAT A MANUAL CLICK ON THE LIST DOES, in the same order, so an unsaved edit is
    // written back into the working config before the new profile is loaded over it. The edit
    // is not lost; it is where it always was, waiting for Apply.
    StoreUiToProfile(st);
    st->selProfile = idx;
    RefreshProfileList(st);
    LoadProfileToUi(st);
    moved = true;
    return moved;
}

// The colour of the status dot beside that sentence. Display only, derived from the same
// state the sentence itself is built from - never from a second source.
COLORREF AutoPinDotColour(const SettingsState* st) {
    const theme::Palette& pal = theme::P();
    switch (st->autoState) {
        case AutoPinState::Active: return pal.good;
        case AutoPinState::Paused: return pal.warn;
        default:                   return pal.textDim;
    }
}

// True while the rule could actually fire - now, or the moment the user alt-tabs back into
// the game. When this is FALSE the CPU meters drop their good/warn/danger ramp for a flat
// textDim, because a red bar next to a rule that cannot fire is a promise the app will not
// keep. Off and Waiting are both "cannot fire at all"; Paused is one alt-tab away, so it
// keeps the ramp.
bool AutoPinCanFire(const SettingsState* st) {
    return st->autoState == AutoPinState::Active || st->autoState == AutoPinState::Paused;
}

// theme::DrawCpuMeter with the ramp replaced by one flat colour. It is a local copy rather
// than a new theme entry point because theme.h is frozen this round; the geometry - track
// height, radius, 1px outline, the fill inside that outline, the tick spanning the track -
// is kept identical to theme.cpp's so the two cannot drift into different-looking meters.
void DrawCpuMeterDim(HDC dc, const RECT& rc, double pct, int dpi, double threshold) {
    if (!dc) return;
    const int availW = rc.right - rc.left;
    const int availH = rc.bottom - rc.top;
    if (availW <= 1 || availH <= 0) return;

    const theme::Palette& pal = theme::P();
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    if (threshold < 1.0) threshold = 1.0;
    if (threshold > 100.0) threshold = 100.0;

    int trackH = theme::Dp(6, dpi);
    if (trackH < 3) trackH = 3;
    if (trackH > availH) trackH = availH;

    RECT track;
    track.left = rc.left;
    track.right = rc.right;
    track.top = rc.top + (availH - trackH) / 2;
    track.bottom = track.top + trackH;
    const int trackW = track.right - track.left;
    const int radius = trackH / 2;

    theme::DrawRoundRect(dc, track, radius, pal.inputBg, pal.border);

    RECT inner = track;
    InflateRect(&inner, -1, -1);
    const int innerW = inner.right - inner.left;
    const int innerH = inner.bottom - inner.top;
    if (innerW > 0 && innerH > 0) {
        int fillW = static_cast<int>((pct / 100.0) * static_cast<double>(innerW) + 0.5);
        if (fillW > innerW) fillW = innerW;
        if (pct > 0.0 && fillW < innerH) fillW = innerW < innerH ? innerW : innerH;
        if (fillW > 0) {
            RECT f = inner;
            f.right = f.left + fillW;
            theme::FillRoundRect(dc, f, innerH / 2, pal.textDim);
        }
    }

    int tickW = theme::Dp(1, dpi);
    if (tickW < 1) tickW = 1;
    int tx = track.left +
             static_cast<int>((threshold / 100.0) * static_cast<double>(trackW) + 0.5);
    if (tx > track.right - tickW) tx = track.right - tickW;
    if (tx < track.left) tx = track.left;
    RECT tick;
    tick.left = tx;
    tick.right = tx + tickW;
    tick.top = track.top;
    tick.bottom = track.bottom;
    if (tick.right > tick.left && tick.bottom > tick.top) {
        HBRUSH tb = CreateSolidBrush(pal.textDim);
        if (tb) {
            FillRect(dc, &tick, tb);
            DeleteObject(tb);
        }
    }
}

void StoreGeneralToWork(SettingsState* st) {
    st->work.startWithWindows = IsChecked(st->hStartup);
    st->work.notifications = IsChecked(st->hNotify);
    st->work.showVCacheWarning = IsChecked(st->hVCacheWarn);
    st->work.setCudaGpu = IsChecked(st->hCudaGpu);
    st->work.language = static_cast<int>(CurrentLanguage());
    int v = 0;
    if (ParseIntW(Trim(GetText(st->hPoll)), v)) st->work.pollMs = v;
}

}  // namespace

// SHARED WITH THE STARTUP WARNING WINDOW, so it has external linkage and a declaration in
// ui.h. The anonymous namespace is closed around this one function rather than the function
// being moved to the bottom of the file: it belongs next to its only in-file caller,
// OnVCacheManageToggle, and moving it would have made the diff look like a rewrite of a
// working elevation path. Everything either side of it is still file-local.
bool LaunchVCacheSetElevated(bool disable, DWORD& outError) {
    outError = ERROR_SUCCESS;
    const std::wstring exe = GetExePath();
    if (exe.empty()) {
        outError = ERROR_FILE_NOT_FOUND;
        return false;
    }

    const std::wstring parameters = disable ? L"--vcache-set 1" : L"--vcache-set 0";
    SHELLEXECUTEINFOW sei;
    ::ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = parameters.c_str();
    sei.nShow = SW_HIDE;
    if (!::ShellExecuteExW(&sei)) {
        outError = ::GetLastError();
        return false;
    }
    if (sei.hProcess == nullptr) {
        outError = ERROR_INVALID_HANDLE;
        return false;
    }

    const DWORD waitResult = ::WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD exitCode = 1;
    const bool gotExitCode = waitResult == WAIT_OBJECT_0 &&
                             ::GetExitCodeProcess(sei.hProcess, &exitCode) != FALSE;
    if (!gotExitCode) outError = ::GetLastError();
    ::CloseHandle(sei.hProcess);
    if (!gotExitCode) return false;
    if (exitCode != 0) {
        outError = exitCode;
        return false;
    }
    return true;
}

bool LaunchVCacheRunElevated(bool run, DWORD& outError) {
    outError = ERROR_SUCCESS;
    const std::wstring exe = GetExePath();
    if (exe.empty()) {
        outError = ERROR_FILE_NOT_FOUND;
        return false;
    }

    const std::wstring parameters = run ? L"--vcache-run 1" : L"--vcache-run 0";
    SHELLEXECUTEINFOW sei;
    ::ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = parameters.c_str();
    sei.nShow = SW_HIDE;
    if (!::ShellExecuteExW(&sei)) {
        outError = ::GetLastError();
        if (outError == ERROR_CANCELLED) {
            LogLine(L"[vcache-run] user declined UAC prompt");
            outError = ERROR_CANCELLED;
            return false;
        }
        return false;
    }
    if (sei.hProcess == nullptr) {
        outError = ERROR_INVALID_HANDLE;
        return false;
    }

    const DWORD waitResult = ::WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD exitCode = 1;
    const bool gotExitCode = waitResult == WAIT_OBJECT_0 &&
                             ::GetExitCodeProcess(sei.hProcess, &exitCode) != FALSE;
    if (!gotExitCode) outError = ::GetLastError();
    ::CloseHandle(sei.hProcess);
    if (!gotExitCode) return false;
    if (exitCode != 0) {
        outError = exitCode;
        return false;
    }
    return true;
}

namespace {

void OnVCacheManageToggle(SettingsState* st, HWND hwnd) {
    // Checked means stopped; unchecked means running
    const bool checked = IsChecked(st->hVCacheManage);
    const bool run = !checked;  // true = start the service, false = stop it

    DWORD error = ERROR_SUCCESS;
    if (!LaunchVCacheRunElevated(run, error)) {
        // Even on failure, set the box from the real state, not from memory.
        // BS_AUTOCHECKBOX already flipped on the click, so this re-reads reality and corrects it.
        if (error == ERROR_CANCELLED) {
            LogLine(L"[settings] AMD V-Cache start/stop approval declined");
        } else {
            LogLine(L"[settings] AMD V-Cache start/stop failed, error=%lu", error);
            MessageBoxW(hwnd,
                        L"The AMD 3D V-Cache optimizer change did not complete. The current "
                        L"state is shown here; see the log for details.",
                        L"Game Optimizer", MB_OK | MB_ICONWARNING);
        }
        // Set the box from reality on both ERROR_CANCELLED and other failures
        SetChecked(st->hVCacheManage, cd::VCacheStopBoxChecked(ReadServiceStartValue(L"amd3dvcacheSvc")));
        RefreshEnvironmentStatus(st->env);
        if (UpdateEnvironmentSection(st)) SettingsLayout(st, hwnd);
        RedrawSettings(hwnd);
        return;
    }

    // The SCM accepts the request immediately, but the service takes time to stop/start.
    // Poll up to ~3 seconds to let it settle before re-reading.
    const auto startTime = std::chrono::high_resolution_clock::now();
    const auto timeout = std::chrono::milliseconds(3000);
    bool settledToRequestedState = false;
    while (true) {
        const auto elapsed = std::chrono::high_resolution_clock::now() - startTime;
        if (elapsed >= timeout) {
            break;
        }
        const bool isRunning = cd::IsAmdVCacheAgentRunning();
        if (isRunning == run) {
            // State has settled to the requested value
            settledToRequestedState = true;
            break;
        }
        // Sleep ~100 ms and re-check
        ::Sleep(100);
    }

    // Always set the box from the final real state, success or not
    SetChecked(st->hVCacheManage, cd::VCacheStopBoxChecked(ReadServiceStartValue(L"amd3dvcacheSvc")));
    RefreshEnvironmentStatus(st->env);
    if (UpdateEnvironmentSection(st)) SettingsLayout(st, hwnd);
    RedrawSettings(hwnd);

    if (settledToRequestedState) {
        LogLine(L"[settings] AMD V-Cache optimizer %s successfully",
                run ? L"started" : L"stopped");
    } else {
        LogLine(L"[settings] AMD V-Cache optimizer did not settle to requested state within timeout");
    }
}

// "Remove mask" follows the selection: live for a hand-made mask, dead for a derived one
// (design 5.4). Dead also for a hand-EDITED derived mask, which reports derived == false but
// still carries a name DeriveMasks emits for this machine: the merge that would bring it back
// runs only on a topology-signature change, so on the same hardware a removed derived name is
// gone for good and Add then refuses it as reserved. Same predicate as OnRemoveMask.
void SyncMapRemoveEnable(SettingsState* st) {
    if (!st->hMapRemove) return;
    const Mask* m = st->work.FindMask(ComboText(st->hMapMask));
    EnableWindow(st->hMapRemove, CanRemoveMask(m, DeriveMasks(*st->topo)) ? TRUE : FALSE);
}

void SelectMapMask(SettingsState* st) {
    SyncMapRemoveEnable(st);
    if (!st->hMap) return;
    std::wstring name = ComboText(st->hMapMask);
    const Mask* m = st->work.FindMask(name);
    std::vector<ULONG> ids;
    if (m) ids = m->ids;
    st->loading = true;
    CoreMapSetSelection(st->hMap, ids);
    st->loading = false;
}

// ---------------------------------------------------------------------------
// Parked-mask warnings.
//
// docs\spec\03-risks.md 2a: an assignment can be accepted and then ignored, and the setter
// and the getter both report success when it is. Parked processors are one of the two
// routes into that state we can actually SEE, so the warning is raised at the moment the
// user picks the mask rather than after they wonder why nothing changed.
//
// These strings say what is parked and that Windows MAY ignore the assignment. None of them
// says a mask is working, active or verified, because nothing here can establish that.
// ---------------------------------------------------------------------------

// Re-detect the machine. A failure is transient (the enumeration can fail under memory
// pressure); the previous snapshot is kept rather than reporting a machine with no parked
// processors, which would be a silently WRONG all-clear.
void RefreshLiveTopology(SettingsState* st) {
    Topology fresh;
    std::wstring err;
    if (!DetectTopology(fresh, &err)) return;
    st->live = fresh;
    st->haveLive = true;
}

// Empty string means "nothing worth saying". `maskName` is looked up in the WORKING config
// because this warns about the choice being made in the editor, not about what is applied.
std::wstring MaskParkedWarning(const SettingsState* st, const std::wstring& maskName) {
    if (!st->haveLive || maskName.empty()) return std::wstring();
    const Mask* m = st->work.FindMask(maskName);
    if (m == nullptr || m->ids.empty()) return std::wstring();

    int total = 0, parked = 0;
    for (size_t i = 0; i < m->ids.size(); ++i) {
        const CpuSetEntry* e = FindById(st->live, m->ids[i]);
        if (e == nullptr) continue;      // an id this machine does not have; not a park issue
        ++total;
        if (e->Parked) ++parked;
    }
    if (total == 0 || parked == 0) return std::wstring();

    const std::wstring n = std::to_wstring(total);
    const std::wstring p = std::to_wstring(parked);
    if (parked == total) {
        return FormatFullyParkedMaskWarning(maskName, total,
                                            st->env.amdVCacheAgentRunning,
                                            st->env.amdVCacheServiceRunning,
                                            st->env.amdVCacheDriverRunning,
                                            st->env.amdVCacheServicePresent ||
                                                st->env.amdVCacheDriverPresent);
    }
    if (parked * 2 > total) {
        return p + L" of " + n + L" processors in \"" + maskName +
               L"\" are currently parked - Windows may ignore this assignment.";
    }
    return std::wstring();
}

// THE AMD V-CACHE ROW ON THE PROFILES PAGE. Returns true when the row appeared or
// disappeared, which is the caller's cue to RE-LAY OUT - it takes no vertical space when it
// has nothing to say, so its arrival moves everything under it. Its text is a constant, so
// unlike RefreshAutoPinStatus there is no repaint-only case.
//
// TWO LIVE SOURCES, NEITHER OF THEM THE CHECKBOX, and the predicate that combines them is in
// settings_warning.h with the argument for why it is an OR. st->env is re-probed on this same
// timer beat by RefreshEnvironmentStatus (one process snapshot, already paid for), and the
// engine's own flag is read from the published status the watcher rebuilds each tick.
bool RefreshVCacheActiveWarning(SettingsState* st) {
    if (!st || !st->hVCacheActive) return false;

    bool engineSaw = false;
    if (st->engine) engineSaw = st->engine->GetStatus().amdVCacheAgentActive;

    const std::wstring want =
        ShowAmdVCacheActiveWarning(st->env.amdVCacheAgentRunning, engineSaw)
            ? AmdVCacheActiveWarningText()
            : std::wstring();

    if (GetText(st->hVCacheActive) == want) return false;
    SetWindowTextW(st->hVCacheActive, want.c_str());
    // Same rule as the parked warnings and the auto-pin line: a Profiles-page control may only
    // become visible while that page is the one on screen, or it floats over whatever page is.
    ShowWindow(st->hVCacheActive,
               (!want.empty() && st->page == PAGE_PROFILES) ? SW_SHOW : SW_HIDE);
    return true;
}

// Recomputes both labels. Returns true when either label's text changed, which is the
// caller's cue to re-run the layout: these rows take no vertical space when empty.
bool UpdateMaskWarnings(SettingsState* st) {
    bool changed = false;
    HWND pair[2] = { st->hGameMaskWarn, st->hHeavyMaskWarn };
    HWND combo[2] = { st->hGameMask, st->hHeavyMask };
    for (int i = 0; i < 2; ++i) {
        if (!pair[i]) continue;
        // SelectedMaskName: the "Add mask..." row is not a mask and has nothing to warn about.
        std::wstring want = MaskParkedWarning(st, SelectedMaskName(combo[i]));
        if (GetText(pair[i]) == want) continue;
        SetWindowTextW(pair[i], want.c_str());
        // A warning belongs to the Profiles page. It may only become visible while that page
        // is the one on screen, or it would float over whatever page actually is.
        ShowWindow(pair[i],
                   (!want.empty() && st->page == PAGE_PROFILES) ? SW_SHOW : SW_HIDE);
        changed = true;
    }
    return changed;
}

// Returns true when the line's height requirement changed, i.e. the caller must re-layout.
bool RefreshBlockedLine(SettingsState* st) {
    if (!st->hBlocked || !st->engine) return false;
    EngineStatus s = st->engine->GetStatus();
    std::vector<std::wstring> names;
    for (size_t i = 0; i < s.governed.size(); ++i) {
        if (s.governed[i].blocked) names.push_back(s.governed[i].name);
    }
    // GROUPED AND CAPPED, and extreme game mode is why. This used to paste every blocked
    // process name into one string, which is a short honest sentence at the handful of
    // processes rules 2-4 govern and a hundred names in a fixed Dp(52) control once rule 4b
    // sweeps the whole desktop - i.e. the promise in the empty-case sentence, that anything
    // this app cannot touch is named here "rather than skipped silently", broken by CLIPPING
    // while still reading as though it were kept. See FormatBlockedProcessesLine.
    //
    // TEN NAMES, and the figure is measured rather than picked: at the minimum client width
    // this window allows, the line has 806 logical px and three lines of Font::UiSmall to
    // fill, and the worst case of ten names plus the counts and both sentences wraps to two.
    std::wstring line = FormatBlockedProcessesLine(names, 10);
    // EngineStatus::staleTopology - the watcher saw an apply refused as an invalid CPU Set
    // Id. It deliberately does not re-detect on its own, so this is the only place the user
    // finds out that the stored ids stopped describing this machine.
    if (s.staleTopology) {
        line += L"\r\nA CPU Set assignment was refused as INVALID, which means the stored "
                L"CPU Set Ids no longer match this machine. Reset the masks to detected, or "
                L"restart Game Optimizer, so the topology is read again.";
    }
    SetWindowTextW(st->hBlocked, line.c_str());

    const bool tall = s.staleTopology;
    const bool bad = !names.empty();
    const bool changed = (tall != st->blockedTall) || (bad != st->blockedBad);
    st->blockedTall = tall;
    st->blockedBad = bad;
    return changed;
}

// Updates the Setting page's environment card from the already-probed running state and the
// current configured Start values. Returns true when either optional explanation appears or
// disappears, because those are the changes that alter the card's height and require layout.
bool UpdateEnvironmentSection(SettingsState* st) {
    if (!st) return false;

    const std::wstring game = FormatGameModeEnvironmentStatus(st->env.gameModeState);
    const int serviceStart = ReadServiceStartValue(L"amd3dvcacheSvc");
    // THE DRIVER LINE IS GONE ON PURPOSE - see FormatAmdVCacheComponentsEnvironmentStatus in
    // settings_environment.h. amd3dvcache.sys is PnP-loaded and runs whether or not the
    // service does, relays one value to firmware, and has no policy of its own, so its state
    // is noise the user cannot act on - and a Running driver beside a stopped service read as
    // "stopping it failed". st->env.amdVCacheDriverState is still probed; it is just not shown.
    // ONE line since review W2-S (2026-12-06): "AMD 3D V-Cache Performance Optimizer service
    // (amd3dvcacheSvc): <state>", composed in settings_environment.h where a test pins it.
    const std::wstring components =
        FormatAmdVCacheServiceEnvironmentLine(st->env.amdVCacheServiceState, serviceStart);
    const std::wstring effect =
        st->env.amdVCacheServiceState == AmdVCacheServiceState::Running
            ? AmdVCacheRunningEffectText()
            : std::wstring();
    // FROM THE LIVE CONFIG, NOT THE SNAPSHOT. The value is written by the elevated
    // `--vcache-set` child - the startup warning can now run it over this window - so the
    // copy taken when Settings opened goes stale the moment that happens, and a card that
    // reports a stale -1 hides the one sentence telling the user how to undo the change they
    // just made. ApplyChanges reconciles the same field on the way out; see settings_merge.h.
    const std::wstring restoreHint =
        FormatVCacheRestoreHint(st->out ? st->out->vcacheOriginalStart
                                        : st->work.vcacheOriginalStart);

    const bool hadEffect = st->hVCacheEffect &&
                           GetWindowTextLengthW(st->hVCacheEffect) > 0;
    const bool hasEffect = !effect.empty();
    const bool hadRestoreHint = st->hVCacheRestoreHint &&
                                GetWindowTextLengthW(st->hVCacheRestoreHint) > 0;
    const bool hasRestoreHint = !restoreHint.empty();

    if (st->hGameModeStatus && GetText(st->hGameModeStatus) != game)
        SetWindowTextW(st->hGameModeStatus, game.c_str());
    if (st->hVCacheStatus && GetText(st->hVCacheStatus) != components)
        SetWindowTextW(st->hVCacheStatus, components.c_str());
    if (st->hVCacheEffect && GetText(st->hVCacheEffect) != effect)
        SetWindowTextW(st->hVCacheEffect, effect.c_str());
    if (st->hVCacheRestoreHint && GetText(st->hVCacheRestoreHint) != restoreHint)
        SetWindowTextW(st->hVCacheRestoreHint, restoreHint.c_str());
    if (st->hVCacheEffect) {
        ShowWindow(st->hVCacheEffect,
                   hasEffect && st->page == PAGE_GENERAL ? SW_SHOW : SW_HIDE);
    }
    if (st->hVCacheRestoreHint) {
        ShowWindow(st->hVCacheRestoreHint,
                   hasRestoreHint && st->page == PAGE_GENERAL ? SW_SHOW : SW_HIDE);
    }

    // THE CHECKBOX IS A VIEW OF THE DRIVER, NOT A REMEMBERED CLICK - and until this line it
    // was only re-read at WM_CREATE, at the end of ApplyChanges, and after a failed toggle.
    // Nothing refreshed it while the window sat open, which was harmless while this window
    // owned the only route to that Start value. The startup warning now offers the same
    // disable, modally, over an open Settings window.
    //
    // A STALE UNCHECKED BOX IS NOT COSMETIC HERE. Clicking it asks the elevated child to
    // disable a driver that is ALREADY disabled, and the child records the driver's current
    // Start value as the original - so the real original (3, Manual) is overwritten with 4,
    // Disabled. A later restore then writes Disabled back and the driver never returns. Same
    // class as the stale-snapshot defect above, one doorway along. This costs nothing: both
    // Start values were already read at the top of this function, which the timer calls once
    // a second, so the control simply stops being able to lie.
    SetChecked(st->hVCacheManage, cd::VCacheStopBoxChecked(ReadServiceStartValue(L"amd3dvcacheSvc")));

    return hadEffect != hasEffect || hadRestoreHint != hasRestoreHint;
}

// ---------------------------------------------------------------------------
// Layout
//
// WHY THERE IS NO SCROLLBAR ANY MORE. This window used to be one tall column with
// WS_VSCROLL, and every child was positioned in content space with the scroll offset
// subtracted. Moving forty-odd children on every wheel tick is what produced the repaint
// corruption in the bug report: the copied bits of a moved window are stale, and a child
// that never receives WM_PAINT keeps whatever pixels it had. The sidebar removes the
// failure mode instead of patching it - one page is visible at a time, each page is laid
// out to fit the content area, and nothing moves unless the window is resized or the page
// is switched.
//
// ONE function computes the geometry for both consumers: SettingsLayout (which moves the
// children) and PaintSettings (which draws the cards behind them). They cannot drift apart
// because there is only one set of maths.
// ---------------------------------------------------------------------------

// Every child position for one pass, applied in ONE DeferWindowPos batch by Flush().
// Moving ~45 controls with 45 separate SetWindowPos calls lets the user see each
// intermediate state; one batch does not.
//
// SWP_NOCOPYBITS is what stops the ghosting. Without it SetWindowPos bit-blits a moved
// window's old pixels to its new position and only invalidates the difference, so when many
// controls move at once the copied bits are stale and leave doubled buttons and smeared
// labels.
struct PosBatch {
    enum { kMax = 96 };
    struct Move { HWND h; int x, y, w, h2; };
    int n;
    Move items[kMax];

    void operator()(HWND h, int x, int yy, int w, int hh) {
        if (!h) return;
        if (n >= kMax) {   // cannot happen with the current control count; stay correct
            SetWindowPos(h, nullptr, x, yy, w, hh, Flags());
            return;
        }
        Move m = { h, x, yy, w, hh };
        items[n++] = m;
    }
    static UINT Flags() { return SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS; }
    void Flush() {
        const UINT f = Flags();
        HDWP d = BeginDeferWindowPos(n);
        if (d) {
            for (int i = 0; i < n && d; ++i)
                d = DeferWindowPos(d, items[i].h, nullptr, items[i].x, items[i].y,
                                   items[i].w, items[i].h2, f);
            // A failed DeferWindowPos destroys the batch without having moved anything, so
            // the fallback below is still a complete layout rather than a partial one.
            if (d) {
                EndDeferWindowPos(d);
                n = 0;
                return;
            }
        }
        for (int i = 0; i < n; ++i)
            SetWindowPos(items[i].h, nullptr, items[i].x, items[i].y,
                         items[i].w, items[i].h2, f);
        n = 0;
    }
};

// The display list the parent paints behind its children: cards, drawn strings, status
// dots, pills and the one ring gauge. Built by LayoutPage, consumed by PaintSettings.
struct TextItem {
    RECT rc;
    std::wstring s;
    theme::Font f;
    COLORREF col;
    UINT fmt;
};
struct DotItem { int x, y, r; COLORREF col; };
// The Profiles page can now show FOUR at once - the auto-pin state, the AMD V-Cache row and
// both parked-mask warnings - which is exactly what the old literal 4 allowed. The guard at
// every call site drops a dot SILENTLY when the array is full, so the next row added to any
// page would have lost its dot with nothing on screen to say so. Named and given headroom
// for that reason.
const int kMaxDots = 6;
struct PillItem { RECT rc; std::wstring s; COLORREF bg, fg; };

struct Geom {
    // `sidebar` KEEPS ITS NAME and now holds the top tab bar's strip. Nothing paints it - the
    // bar is its own window - so it is geometry the two consumers agree on, nothing more.
    RECT sidebar, content, footer;
    // The version label's rectangle, bottom-left. EMPTY means "nothing to draw".
    //
    // IT IS NOT A `txt` ENTRY, and that is deliberate. `Say` silently drops anything past the
    // 28th item, and a page is free to use all 28 - a piece of WINDOW CHROME that appears on
    // every tab must not be able to fall off the end of a per-page array. It gets its own
    // field and its own draw call, which also keeps it out of every page's `nTxt` budget.
    RECT version;
    int  nCard;   RECT card[8];
    int  nStat;   RECT stat[3];
    int  nTxt;    TextItem txt[28];
    int  nDot;    DotItem  dot[kMaxDots];
    int  nPill;   PillItem pill[4];
    bool hasGauge;
    RECT gauge;
    double pct;
    std::wstring gaugeCentre, gaugeUnit;
    Geom() : nCard(0), nStat(0), nTxt(0), nDot(0), nPill(0), hasGauge(false), pct(0.0) {
        SetRectEmpty(&sidebar);
        SetRectEmpty(&content);
        SetRectEmpty(&footer);
        SetRectEmpty(&version);
        SetRectEmpty(&gauge);
    }
};

struct ProfileColumns {
    int leftW;
    int rightW;
};

ProfileColumns MeasureProfileColumns(int clientW, int dpi) {
    const int gap = theme::Dp(theme::metric::kGap, dpi);
    int contentW = clientW - 2 * gap;
    if (contentW < theme::Dp(240, dpi)) contentW = theme::Dp(240, dpi);

    ProfileColumns columns;
    columns.leftW = contentW * 38 / 100;
    if (columns.leftW < theme::Dp(260, dpi)) columns.leftW = theme::Dp(260, dpi);
    if (columns.leftW > theme::Dp(400, dpi)) columns.leftW = theme::Dp(400, dpi);
    if (columns.leftW > contentW - theme::Dp(320, dpi))
        columns.leftW = contentW - theme::Dp(320, dpi);
    if (columns.leftW < theme::Dp(200, dpi)) columns.leftW = theme::Dp(200, dpi);

    columns.rightW = contentW - columns.leftW - gap;
    if (columns.rightW < theme::Dp(240, dpi)) columns.rightW = theme::Dp(240, dpi);
    return columns;
}

struct WarningLayout {
    bool game;
    bool heavy;
    int gameH;
    int heavyH;
    int textW;
    int cardH;
};

// Measure wrapped static text using the control's actual font and assigned text width.
// Dp(36) keeps a comfortable minimum; Dp(96) bounds pathological narrow-width
// growth while leaving room for roughly six lines at the supported window widths.
int MeasureWrappedStaticHeight(HWND control, HDC dc, int textW, int dpi,
                               bool capHeight = true) {
    const int floorH = theme::Dp(36, dpi);
    const int capH = theme::Dp(96, dpi);
    int height = floorH;

    if (control && dc && textW > 0) {
        const std::wstring text = GetText(control);
        RECT measured = { 0, 0, textW, 0 };
        HFONT font = reinterpret_cast<HFONT>(
            SendMessageW(control, WM_GETFONT, 0, 0));
        if (!font) font = theme::GetFont(theme::Font::UiSmall, dpi);
        HGDIOBJ oldFont = SelectObject(dc, font);
        const int wrappedH = ::DrawTextW(dc, text.c_str(), static_cast<int>(text.size()),
                                         &measured, DT_CALCRECT | DT_WORDBREAK);
        SelectObject(dc, oldFont);
        if (wrappedH > height) height = wrappedH;
    }

    if (capHeight && height > capH) height = capH;
    return height;
}

WarningLayout MeasureWarningLayout(SettingsState* st, HDC dc, int cardW, int dpi) {
    WarningLayout warning = {};
    if (!st) return warning;

    warning.game = st->hGameMaskWarn && GetWindowTextLengthW(st->hGameMaskWarn) > 0;
    warning.heavy = st->hHeavyMaskWarn && GetWindowTextLengthW(st->hHeavyMaskWarn) > 0;

    const int pad = theme::Dp(theme::metric::kCardPad, dpi);
    const int gapTight = theme::Dp(theme::metric::kGapTight, dpi);
    warning.textW = cardW - 2 * pad - theme::Dp(18, dpi);
    if (warning.textW < 1) warning.textW = 1;

    if (warning.game)
        warning.gameH = MeasureWrappedStaticHeight(st->hGameMaskWarn, dc, warning.textW, dpi);
    if (warning.heavy)
        warning.heavyH = MeasureWrappedStaticHeight(st->hHeavyMaskWarn, dc, warning.textW, dpi);

    const int rows = (warning.game ? 1 : 0) + (warning.heavy ? 1 : 0);
    if (rows > 0)
        warning.cardH = 2 * pad + warning.gameH + warning.heavyH + (rows - 1) * gapTight;
    return warning;
}

// `put` may be null: PaintSettings needs the geometry without moving anything.
void LayoutPage(SettingsState* st, HWND hwnd, Geom& g, PosBatch* put, HDC measureDc) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int dpi = st->dpi;
    const theme::Palette& pal = theme::P();

    const int cw = rc.right - rc.left;
    const int ch = rc.bottom - rc.top;

    const int TABH  = theme::Dp(theme::metric::kTabBarH, dpi);
    const int PAD   = theme::Dp(theme::metric::kCardPad, dpi);
    const int GAP   = theme::Dp(theme::metric::kGap, dpi);
    const int GT    = theme::Dp(theme::metric::kGapTight, dpi);
    const int RH    = theme::Dp(theme::metric::kRowH, dpi);
    const int BH    = theme::Dp(theme::metric::kButtonH, dpi);
    const int BW    = theme::Dp(theme::metric::kButtonW, dpi);
    const int ROW   = BH;                       // one input row: tallest thing in it
    const int HH    = theme::Dp(22, dpi);       // a section heading line
    const int LH    = theme::Dp(18, dpi);       // one caption line
    const int LBL   = theme::Dp(104, dpi);
    const int CBW   = theme::Dp(200, dpi);      // combo width
    const int CBDROP= theme::Dp(240, dpi);      // combo height incl. its dropped list
    const int footerH = BH + 2 * GAP;

    const UINT kL   = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
    const UINT kBig = DT_LEFT | DT_SINGLELINE | DT_BOTTOM | DT_NOPREFIX;

    // Menu on TOP. The bar spans the full width; the content column below it and the footer
    // now both start at x = 0, so a page gets the whole window width.
    SetRect(&g.sidebar, 0, 0, cw, TABH);
    SetRect(&g.footer, 0, ch - footerH, cw, ch);
    SetRect(&g.content, 0, TABH, cw, ch - footerH);

    auto Put = [&](HWND h, int x, int yy, int w, int hh) { if (put) (*put)(h, x, yy, w, hh); };
    // A single-line EDIT with a painted input box (review W2-S, 2026-12-06). The rectangle
    // the EDIT used to fill becomes the BOX, stored in the state for WM_PAINT; the EDIT moves
    // inside it so its text is vertically centred. Only the layout pass stores, so a box
    // always describes where its EDIT really is.
    auto PutInput = [&](HWND h, RECT& stored, int x, int yy, int w, int hh) {
        if (!put || !h) return;
        SetRect(&stored, x, yy, x + w, yy + hh);
        const RECT er = InputEditPlacement(h, measureDc, stored, dpi);
        Put(h, er.left, er.top, er.right - er.left, er.bottom - er.top);
    };
    auto Say = [&](int l, int t, int r, int b, const std::wstring& s, theme::Font f,
                   COLORREF c, UINT fmt) {
        if (g.nTxt >= 28) return;
        TextItem ti;
        SetRect(&ti.rc, l, t, r, b);
        ti.s = s; ti.f = f; ti.col = c; ti.fmt = fmt;
        g.txt[g.nTxt++] = ti;
    };
    auto AddCard = [&](int top, int height, int left, int width) -> RECT {
        RECT c;
        SetRect(&c, left, top, left + width, top + height);
        if (g.nCard < 8) g.card[g.nCard++] = c;
        return c;
    };

    // The tab bar spans the full width across the top; the footer spans the full width too.
    Put(st->hNav, 0, 0, cw, TABH);
    if (!st->hNav) {
        // Fallback switcher, used only when the bar class could not be created. Without it
        // three of the four pages would be unreachable. Laid out horizontally so the fallback
        // occupies the same strip the bar would have.
        //
        // Dp(120) STILL FITS THE LONGEST LABEL. [M] v0.5.6, GetTextExtentPoint32W on Font::UiBody:
        // "GPU Assignment" is 88 px at 96 dpi (89 in the Segoe UI fallback) against a 100 px text
        // rect (120 less DrawButton's Dp(10) a side), and 109/133/177 px at 120/144/192 dpi
        // against 124/150/200. Four buttons need 510 px of the 880 minimum at 96 dpi.
        int bx = GAP;
        const int fbw = theme::Dp(120, dpi);
        for (int i = 0; i < PAGE_COUNT; ++i) {
            Put(st->hNavBtn[i], bx, (TABH - BH) / 2, fbw, BH);
            bx += fbw + GT;
        }
    }

    const int x0 = GAP;
    int W = cw - 2 * GAP;
    if (W < theme::Dp(240, dpi)) W = theme::Dp(240, dpi);

    // ---- the sponsor panel -------------------------------------------------------------
    // NO HEIGHT for it is written down in this file, and there is no natural width left to
    // write down. SponsorBandSize above returns whichever rendering is actually in play - the
    // WebView2 panel's measured floor and height, or the GDI control's own cd::SponsorMeasure -
    // so when either changes SIZE, this layout follows it instead of going stale silently. That
    // held through 272x261 -> 462x150 -> 831x65 without one line here being edited.
    //
    // IT DID NOT HOLD THIS TIME, and the reason is worth recording rather than glossing: the
    // panel did not change size, it changed KIND. It stopped having a width of its own, which is
    // a question about PLACEMENT, and placement has always lived here. A layout that reads a
    // measurement cannot follow a change in what the measurement means.
    //
    // THE TWO RENDERINGS ARE NOW PLACED DIFFERENTLY, AND THAT IS NOT AN INCONSISTENCY.
    //
    //   WebView2  FULL WIDTH, one kGap a side. Its centre line is the window's centre line by
    //             construction rather than by arithmetic - it spans the whole content row, so
    //             it cannot be anywhere else. The page is `.shell.is-open { width: 100% }` and
    //             spreads its three groups across whatever host it is given with
    //             `justify-content: space-between`, so the gaps between the groups grow with
    //             the window. Handing it anything narrower would shrink those gaps for no
    //             reason; handing it a right-anchored fixed width - which is what this did
    //             until 2026-08-29 - pins the whole panel back into the bottom-right corner.
    //             band.cx is that rendering's FLOOR and is DELIBERATELY UNUSED on this path -
    //             it is overwritten below. The floor's one consumer is WM_GETMINMAXINFO, which
    //             keeps the window wide enough that the full-width host is never narrower than
    //             it. band.cy is what this path takes from the measurement.
    //   GDI       ITS OWN NATURAL WIDTH, right-anchored, exactly as before: its right edge
    //             lines up with the right edge of the Apply button, the same cw - GAP margin
    //             the footer row below uses. It is a DIFFERENT CONTROL WITH A DIFFERENT DESIGN
    //             - sponsor.cpp packs its buttons from its own left edge and paints nothing
    //             behind them - so stretching it across the window would leave a wide empty
    //             strip with three buttons huddled at one end.
    //
    // When there is nothing to show the size is zero and the band collapses entirely.
    const SIZE band = SponsorBandSize(st, dpi);
    int spW = static_cast<int>(band.cx);
    int spH = static_cast<int>(band.cy);

    // WHICH RENDERING THE BAND WAS MEASURED FOR. This is the SAME expression SponsorBandSize
    // uses to choose, and it has to stay that way: if the two ever disagree the panel is laid
    // out to the other one's shape. `webLate` means the patience timer put the GDI strip on
    // screen because the page had not reported in, so the band is the GDI row's and so is the
    // placement.
    const bool webBand = (st->web != nullptr && !st->webLate);

    // IF IT DOES NOT FIT, IT CLIPS - it never pushes the footer or the page content. The footer
    // row and the gap above it are fixed points; the panel is decoration plus three links and is
    // the thing that gives. `avail` is everything between the tab bar and that gap, so at a DPI
    // or window size where it cannot fit, the user loses part of the panel rather than the OK
    // button.
    //
    // WHICH part has changed with the placement, and it is worth saying plainly. The old
    // fixed-width panel clipped at its own LEFT edge, so the lockup in the bottom-right survived.
    // A `space-between` row that runs out of room overflows its END edge, so what disappears
    // behind `.shell { overflow: hidden }` is the RIGHT-hand group - the GOAT Cam plate and its
    // App Store QR.
    // Nothing degrades gracefully any more; what prevents it is the window minimum staying above
    // kSponsorCssMinWidth, which is what WM_GETMINMAXINFO below is for.
    const int avail = (ch - footerH - GAP) - (TABH + GAP);
    if (spH > avail) spH = avail > 0 ? avail : 0;

    int spLeft;
    if (webBand) {
        // THE HOST WINDOW IS THE CONTENT ROW.
        spW = cw - 2 * GAP;
        spLeft = GAP;
    } else {
        if (spW > cw - 2 * GAP) spW = cw - 2 * GAP;
        spLeft = cw - GAP - spW;
    }
    if (spW < 0) {
        spW = 0;
        spLeft = GAP;
    }

    const int spTop = ch - footerH - GAP - spH;
    if (st->web != nullptr) {
        // The host window IS the panel - same rectangle, no margin, transparent behind it.
        // Parked at the WebView2 panel's own rectangle even when the GDI strip is the one on
        // screen (webLate): the host is hidden then, and keeping its full panel bounds stops
        // a late navigation from rendering into the 45px GDI strip slot before SponsorWebReady
        // re-runs this layout.
        const SIZE webMin = WebSponsorMinSize(dpi);
        int wW = cw - 2 * GAP;
        int wH = static_cast<int>(webMin.cy);
        if (wH > avail) wH = avail > 0 ? avail : 0;
        if (wW > 0 && wH > 0) {
            const int wLeft = webBand ? spLeft : GAP;
            RECT wr;
            ::SetRect(&wr, wLeft, ch - footerH - GAP - wH, wLeft + wW, ch - footerH - GAP);
            WebSponsorMove(st->web, wr);
        }
    }
    // THE FALLBACK IS PARKED AT ITS OWN RECTANGLE, NEVER THE PANEL'S. When the GDI strip is the
    // band, this is the rectangle of the band itself, so nothing moved. When the
    // WebView2 panel is up the strip is hidden - but SponsorWebReady and the patience timer both
    // call ShowWindow BEFORE they re-run this layout, so whatever position it is holding is what
    // the user sees for one frame. Until 2026-08-29 that was the panel's rectangle, which was at
    // least a strip-shaped one; the panel is now the whole content row, and the GDI strip - which
    // packs its items from its own left edge at its natural width - stretched across it is not.
    // Parking it where it actually belongs costs one SetWindowPos per layout.
    if (st->sponsorW > 0 && st->sponsorH > 0) {
        int gW = st->sponsorW;
        int gH = st->sponsorH;
        if (gW > cw - 2 * GAP) gW = cw - 2 * GAP;
        if (gH > avail) gH = avail > 0 ? avail : 0;
        if (gW > 0 && gH > 0)
            Put(st->hSponsor, cw - GAP - gW, ch - footerH - GAP - gH, gW, gH);
    }
    // The page content stops a gap above the panel; with no panel this is the old value
    // (ch - footerH - GAP) unchanged.
    const int bottom = spH > 0 ? spTop - GAP : ch - footerH - GAP;
    int y = TABH + GAP;

    {
        const int by = g.footer.top + GAP;
        const int right = cw - GAP;
        Put(st->hApply,  right - BW,              by, BW, BH);
        Put(st->hCancel, right - 2 * BW - GT,     by, BW, BH);
        Put(st->hOk,     right - 3 * BW - 2 * GT, by, BW, BH);

        // ---- the version, bottom-left ---------------------------------------------------
        //
        // IT LIVES IN THE FOOTER ROW, AND THAT IS THE WHOLE OF ITS CLIPPING ARGUMENT.
        //
        // The last thing this project shipped near the bottom of this window was a button
        // sliced flat by the sponsor strip, on a build that was 2136/2136 green with two
        // vendor code reviews passed - so the placement is argued rather than eyeballed:
        //
        //   * the footer is anchored to the client BOTTOM (g.footer.top = ch - footerH) and
        //     footerH is a constant BH + 2*GAP, so this row exists at every window height,
        //     including the enforced minimum.
        //   * the sponsor band is clipped to `avail`, which ENDS at ch - footerH - GAP. Its
        //     lowest possible pixel is therefore one full GAP above g.footer.top, and this
        //     label starts a further GAP below that. Nothing can reach it from above.
        //   * the page content stops at `bottom`, which is at or above the same line.
        //   * NO HEIGHT IS ADDED. The label occupies part of a row that already exists and
        //     was already empty on its left-hand side, so neither WM_GETMINMAXINFO's needH
        //     nor ShowSettings' wantH changes - this window is sized in both of those
        //     places, so a height added to one and not the other would disagree.
        //
        // Horizontally it stops a tight gap short of the OK button and draws with
        // DT_END_ELLIPSIS, so even an absurd version string can only ever shorten itself.
        if (!st->versionText.empty()) {
            const int stop = right - 3 * BW - 2 * GT - GT;
            if (stop > x0) SetRect(&g.version, x0, by, stop, by + BH);
        }
    }

    if (st->page == PAGE_PROFILES) {
        // TWO COLUMNS, because the page is now the full window width and it carries strictly
        // more than it used to: the search box, the game picker, the heavy-apps CPU list and
        // the auto-pin rule that used to have a page of its own. Stacked in one column that
        // does not fit the minimum window height; side by side it does, and the horizontal
        // space the rail used to occupy is what pays for it.
        const ProfileColumns columns = MeasureProfileColumns(cw, dpi);
        const int LW = columns.leftW;
        const int RX = x0 + LW + GAP;
        const int RW = columns.rightW;

        const WarningLayout warning = MeasureWarningLayout(st, measureDc, RW, dpi);
        const bool warnGame = warning.game;
        const bool warnHeavy = warning.heavy;
        const int warnRows = (warnGame ? 1 : 0) + (warnHeavy ? 1 : 0);
        const int warnCardH = warning.cardH;

        // ---- left column: the profile list ----------------------------------
        // Header row, search box, list, four buttons. The list takes every pixel the column
        // can spare, which is what the extra width buys us.
        {
            const int fixedL = 2 * PAD + BH + GT + RH + GT + GT + BH;
            int listH = bottom - y - fixedL;
            if (listH < theme::Dp(90, dpi)) listH = theme::Dp(90, dpi);

            RECT c = AddCard(y, fixedL + listH, x0, LW);
            int ix = c.left + PAD, iy = c.top + PAD, iw = LW - 2 * PAD;

            // "Profiles" and the "Add profile..." action share the header row. That slot
            // held "Add game..." until 2026-09-09; the button now in it is the SAME hAdd that
            // used to sit first in the bottom row, promoted rather than duplicated. The split
            // it creates is the reason it is worth doing: the header CREATES a profile, and
            // the bottom row only ever acts on the one already selected.
            //
            // [M] The width is unchanged at Dp(112) because the caption still fits. At 96 dpi
            // and the minimum client width (Dp 880) this button is 112 px and DrawButton insets
            // Dp(10) each side, leaving 92 px of text rect; "Add profile..." measures 68 px in
            // Segoe UI Variable Text 9pt (GetTextExtentPoint32W, 2026-09-09) against 63 px for
            // the caption it replaces. 24 px of slack, so DT_END_ELLIPSIS never fires.
            //
            // [M] AND THE CARD'S HEIGHT DOES NOT MOVE, which is why neither WM_GETMINMAXINFO's
            // needH nor ShowSettings' wantH is touched this round. fixedL below is
            // 2*PAD + BH + GT + RH + GT + GT + BH: the header row still contributes one BH and
            // the button row still contributes one BH, so the expression is unchanged at 136 px
            // at 96 dpi. listH is the sink for whatever is left over, exactly as before.
            int agw = theme::Dp(112, dpi);
            if (agw > iw / 2) agw = iw / 2;
            Put(st->hProfHdr, ix, iy + (BH - HH) / 2, iw - agw - GT, HH);
            Put(st->hAdd, ix + iw - agw, iy, agw, BH);
            iy += BH + GT;

            // A painted input box like hGame's (Council round 2, 2026-12-06): the EDIT sits
            // inside it, vertically centred, right of the magnifier in the box's left gutter.
            if (put && st->hSearch) {
                SetRect(&st->searchBox, ix, iy, ix + iw, iy + RH);
                RECT er = InputEditPlacement(st->hSearch, measureDc, st->searchBox, dpi);
                er.left = st->searchBox.left + theme::SearchTextInset(dpi);
                if (er.right < er.left) er.right = er.left;
                Put(st->hSearch, er.left, er.top, er.right - er.left, er.bottom - er.top);
            }
            iy += RH + GT;
            Put(st->hProfList, ix, iy, iw, listH);
            iy += listH + GT;
            {
                // THREE buttons and TWO gaps now that Add has moved to the header, so the
                // divisor moved with them. Leaving the /4 would have kept them at the old
                // narrower width with a button's worth of dead space on the right.
                //
                // [M] It also repairs a pre-existing clip. At 96 dpi and the minimum client
                // width iw is 293, so the old cap gave (293 - 18) / 4 = 68 px, a 48 px text
                // rect after DrawButton's Dp(10) insets - and "Duplicate" measures 50 px, so
                // it was ellipsised at the minimum window size. The new cap gives
                // (293 - 12) / 3 = 93 px, a 73 px text rect, and the longest of the three
                // captions now clears it by 23 px.
                int bw = BW;
                if (bw > (iw - 2 * GT) / 3) bw = (iw - 2 * GT) / 3;
                if (bw < theme::Dp(48, dpi)) bw = theme::Dp(48, dpi);
                int bx = ix;
                Put(st->hDup, bx, iy, bw, BH); bx += bw + GT;
                Put(st->hRem, bx, iy, bw, BH); bx += bw + GT;
                Put(st->hRen, bx, iy, bw, BH);
            }
        }

        // ---- right column: the selected profile ------------------------------
        int ry = y;
        {
            // EXTREME GAME MODE USED TO COST THREE ROWS, and the record of what they were
            // measured at is kept because it is what the arithmetic below is checked
            // against. At this page's narrowest column (467 logical px of text) the fixed
            // sentence wrapped to three lines of Font::UiSmall = 45 px and the longest live
            // sentence - every processor parked, a 32-character mask name - wrapped to two
            // = 30. Dp(48) and Dp(34) were those with a line's slack each.
            //
            // THE WINDOW MINIMUM AND THE CREATION HEIGHT ARE DELIBERATELY NOT CHANGED, and
            // that is a decision rather than the omission this project has already shipped
            // once. The arithmetic, at 96 dpi and the minimum window size: the card has
            // 736 px to fill, the worst case before this block needed 398 (fixedR) + 52 (the
            // list's floor) + 122 (two parked warnings and their gap) = 572, and this block
            // costs GT + ROW + GT + 48 + GT + 34 = 130. 34 px are left over, so the list
            // simply gets 130 fewer of the pixels it was absorbing and NOTHING is clipped.
            // Growing the minimum instead would have cost ~1101 px of window height on a
            // machine whose work area is 1032, which is a worse bug than the one it prevents.
            //
            // AMENDED 2026-09-08, AND THE DECISION ABOVE DID NOT SURVIVE THE NEXT ROW. The
            // AMD V-Cache row below consumes kGapTight + Dp(34) = 40 of those 34 leftover
            // px, so this time the minimum and the creation height WERE both grown, by that
            // same 40, and the leftover is 34 again. The reasoning above is kept because it
            // is still the right test - measure what is left before spending it - and
            // because it records that 34 px was the whole budget this row was checked
            // against. It is not still the outcome.
            //
            // AMENDED AGAIN 2026-09-09, AND THIS TIME THE PAGE GOT SHORTER. Three text
            // blocks left this card: the auto-pin paragraph (descH, Dp 34) and the
            // extreme-mode sentence (extremeDescH, Dp 48) became hover text on an (i), and
            // the extreme-mode live parked line (extremeStatusH, Dp 34) was deleted. With
            // their three kGapTight gaps that is 134 device px at 96 dpi off fixedR, so the
            // worst case now spends 608 of the card's 776 and THE SLACK IS 168 PX, not 34.
            // Nothing is clipped and nothing can be: the heavy list is the sink for slack.
            //
            // 🔴 AND NEITHER WM_GETMINMAXINFO's needH NOR ShowSettings' wantH MOVES, WHICH
            // IS A DECISION AND NOT THE OMISSION THIS PROJECT HAS SHIPPED ONCE. The rule
            // that caught that defect is "content grew, so both sizers must learn it"; the
            // hazard is a window too SHORT. Here content shrank, so no sizer can be too
            // short, and handing those 134 px back would be actively wrong for two measured
            // reasons:
            //   [M] THE PROFILES PAGE IS NO LONGER THE TALLEST PAGE. At 96 dpi and the
            //       minimum client width the Setting page's four cards need about 750 px of
            //       content against this page's new 620, and needH is currently about 14 px
            //       above what the Setting page requires. Cutting 134 would clip the
            //       interrupt card's button behind the sponsor band - the exact defect of
            //       2026-09-08, reintroduced from the other side.
            //   [M] wantH IS ONLY ~28 px ABOVE needH BY CONSTRUCTION ("the default should
            //       clear the minimum rather than open ON it"). Cutting it by 134 would put
            //       the request below the floor, where it is silently clamped and the
            //       deliberate clearance is gone.
            // Both figures therefore carry a comment saying they were re-examined and left
            // alone. Left alone WITHOUT that note is what the rule is really guarding
            // against.
            // The live status line. Two lines of UiSmall at the narrowest column this page
            // allows, because the longest sentence names an executable and a mask name.
            const int statusH = theme::Dp(34, dpi);
            // THE AMD V-CACHE ROW COSTS HEIGHT ONLY WHILE IT IS UP, unlike the three rows
            // above it. Reserving it unconditionally would open a permanent blank band
            // between the auto-pin sentence and the extreme-mode checkbox on every machine
            // with no AMD optimizer on it - the majority - to hold a row they will never see.
            // The parked-mask warnings below already work this way, and the card's total
            // height does not move either way: the heavy list absorbs the difference.
            //
            // Dp(34) IS THE SAME NUMBER ITS TWO SIBLINGS USE AND IT IS MEASURED, not copied.
            // [M] 2026-09-08, DrawTextW(DT_CALCRECT | DT_WORDBREAK) against Font::UiSmall at
            // 96 dpi: this row's text width at the minimum window size is
            // iw - indent - Dp(18) = 487 - 20 - 18 = 449 px, and the sentence wraps there to
            // exactly 30 px - two lines of a 15 px face. The same probe reproduced the two
            // figures already recorded above (extremeDescH 45, extremeStatusH 30) from the
            // same font, which is the positive control that says the measurement is real.
            // Dp(34) is that 30 with a margin, and unlike its siblings this sentence
            // INTERPOLATES NOTHING, so 30 is a constant rather than a worst case.
            const int vcacheStatusH = theme::Dp(34, dpi);
            const bool showVCacheRow =
                st->hVCacheActive != nullptr && GetWindowTextLengthW(st->hVCacheActive) > 0;
            // THE EXTREME-MODE SWEEP LINE, and it costs height only while it has something
            // to say - the same terms as the AMD V-Cache row above, and for the same reason:
            // a profile with extreme mode switched off, or whose game is not the one being
            // governed, would otherwise pay a permanent blank band for a row it never shows.
            //
            // Dp(48) IS THREE LINES OF Font::UiSmall AT 96 DPI, AND IT IS THE BUDGET THE
            // FORMATTER'S CHARACTER CAP WAS DERIVED FROM - see kExtremeListChars, which
            // computes 85 characters of list from this row's 449 px text width at the
            // minimum window size. Its two siblings use Dp(34) for two lines; this sentence
            // carries a list rather than a fixed clause, so it gets one line more and a cap
            // that keeps it inside it. Every other row on this page reserves height for a
            // sentence and then hopes; this one reserves height and then TRUNCATES TO FIT,
            // which is the difference between a promise and a clipped promise.
            const int extremeStatusH = theme::Dp(48, dpi);
            const bool showExtremeRow =
                st->hExtremeStatus != nullptr &&
                GetWindowTextLengthW(st->hExtremeStatus) > 0;
            const bool showBgPauseWarning =
                st->hBgPause != nullptr && st->hBgPauseWarning != nullptr &&
                IsChecked(st->hBgPause);
            const int bgPauseTextW =
                RW - 2 * PAD - theme::Dp(18, dpi);
            const int bgPauseWarningH =
                showBgPauseWarning
                    ? MeasureWrappedStaticHeight(st->hBgPauseWarning, measureDc,
                                                 bgPauseTextW, dpi, false)
                    : 0;
            const int minHeavy = theme::Dp(52, dpi);
            // header, enabled, game, game mask, heavy label, [heavy], heavy mask,
            // auto-pin, percent row, status row, [V-Cache row], extreme mode,
            // [extreme sweep row].
            const int fixedR = 2 * PAD + HH + GT + ROW + GT + ROW + GT + ROW + GT +
                               ROW + GT + GT + ROW + GT + GT + ROW + GT + ROW +
                               GT + statusH +
                               // the AMD V-Cache row, only while it is up
                               (showVCacheRow ? GT + vcacheStatusH : 0) +
                               // extreme game mode: separator and check box. Its sentence is
                               // hover text on an (i) now and its live parked line is
                               // deleted, so neither reserves a row here any more - but the
                               // SWEEP READOUT below the box does, while it is up.
                               GT + ROW +
                               // NO ROW FOR THE GPU BUTTON ANY MORE. v0.5.6 moved it onto the
                               // auto-pin row, which is already counted above, and its own
                               // GT + ROW went in the same edit - a reservation left here with
                               // nothing placed in it is a blank band that no test can see.
                               (showExtremeRow ? GT + extremeStatusH : 0) +
                               // Pause-other-games is a separate per-profile permission row.
                               GT + ROW +
                               // Background pause is deliberately independent of extreme mode
                               // and auto-pin, so its checkbox always gets its own row here.
                               GT + ROW +
                               (showBgPauseWarning ? GT + bgPauseWarningH : 0);
            int heavyH = minHeavy;
            int slack = bottom - ry - fixedR - minHeavy -
                        (warnRows > 0 ? warnCardH + GAP : 0);
            if (slack > 0) {
                int take = slack;
                heavyH += take;
            }

            RECT c = AddCard(ry, fixedR + heavyH, RX, RW);
            int ix = c.left + PAD, iy = c.top + PAD, iw = RW - 2 * PAD;
            Put(st->hEditHdr, ix, iy, iw, HH);
            iy += HH + GT;
            Put(st->hEnabled, ix, iy, iw, ROW);
            iy += ROW + GT;

            Put(st->hGameLbl, ix, iy + (ROW - LH) / 2, LBL, LH);
            {
                int ex = ix + LBL;
                int ew = iw - LBL - 2 * BW - 2 * GT;
                if (ew < theme::Dp(90, dpi)) ew = theme::Dp(90, dpi);
                PutInput(st->hGame, st->gameBox, ex, iy + (ROW - RH) / 2, ew, RH);
                Put(st->hGamePick, ex + ew + GT, iy, BW, BH);
                Put(st->hGameBrowse, ex + ew + GT + BW + GT, iy, BW, BH);
            }
            iy += ROW + GT;

            Put(st->hGameMaskLbl, ix, iy + (ROW - LH) / 2, LBL, LH);
            Put(st->hGameMask, ix + LBL, iy + (ROW - RH) / 2, CBW, CBDROP);
            // THE COMBO IS THE INTENT; THIS IS WHAT WINDOWS SAYS IS ACTUALLY IN FORCE. Drawn
            // by the parent rather than given a control of its own: it is one short word that
            // changes about as often as the game starts and stops, and a STATIC would have to
            // be created, themed, page-scoped and hidden on every other page to say it.
            //
            // Skipped entirely when the column is too narrow for it. The combo already
            // overruns this card at the minimum window width, and adding a second thing to
            // overrun it would turn a tight layout into an unreadable one.
            if (!st->targetStageText.empty()) {
                const int sx = ix + LBL + CBW + GT;
                const int sw = ix + iw - sx;
                // "Kept:" WHILE GAME OPTIMIZER HAS THIS GAME PAUSED (review V12, 2026-12-06): a
                // pause removes no CPU set, so the mask is being kept for the resume rather than
                // used "now". Presentation only; the readback itself is unchanged.
                const std::wstring stageLabel =
                    (st->selectedGamePaused ? L"Kept: " : L"Now: ") + st->targetStageText;
                // THE SKIP IS MEASURED ON THE TEXT ACTUALLY DRAWN, and a long custom mask name
                // is cut with an ellipsis, never hidden (Council round 1). The label is skipped
                // only when the column cannot hold the shorter of the whole measured label and
                // Dp(110) (sized for "Now: Cache no SMT", the longest label a derived mask
                // produces on the reference machine; also the width used with no DC). Past
                // that, DT_END_ELLIPSIS shortens it. At the window's own minimum width this
                // column measures ~165dp, so the skip is for a layout we do not ship.
                const int fullW =
                    measureDc ? static_cast<int>(theme::MeasureText(measureDc, stageLabel,
                                                                    theme::Font::UiSmall,
                                                                    dpi).cx)
                              : theme::Dp(110, dpi);
                const int needW = (std::min)(fullW, theme::Dp(110, dpi));
                if (sw >= needW) {
                    Say(sx, iy + (ROW - LH) / 2, sx + sw, iy + (ROW - LH) / 2 + LH,
                        stageLabel, theme::Font::UiSmall,
                        pal.textSecondary, kL | DT_END_ELLIPSIS);
                }
            }
            iy += ROW + GT;

            // Heavy apps: caption plus the three affordances that keep the list editable.
            {
                int bw = theme::Dp(96, dpi);
                if (bw > (iw - 2 * GT) / 4) bw = (iw - 2 * GT) / 4;
                if (bw < theme::Dp(52, dpi)) bw = theme::Dp(52, dpi);
                const int bandW = 3 * bw + 2 * GT;
                int capW = iw - bandW - GT;
                if (capW < theme::Dp(60, dpi)) capW = theme::Dp(60, dpi);
                Put(st->hHeavyLbl, ix, iy + (ROW - LH) / 2, capW, LH);
                int bx = ix + iw - bandW;
                Put(st->hHeavyPick, bx, iy, bw, BH); bx += bw + GT;
                Put(st->hHeavyAdd, bx, iy, bw, BH);  bx += bw + GT;
                Put(st->hHeavyRem, bx, iy, bw, BH);
            }
            iy += ROW + GT;
            Put(st->hHeavy, ix, iy, iw, heavyH);
            iy += heavyH + GT;

            Put(st->hHeavyMaskLbl, ix, iy + (ROW - LH) / 2, LBL, LH);
            Put(st->hHeavyMask, ix + LBL, iy + (ROW - RH) / 2, CBW, CBDROP);
            iy += ROW + GT;

            // ---- the auto-pin rule, which is PER PROFILE and so lives here now ----
            iy += GT;
            {
                // THE CHECK BOX IS SIZED TO ITS OWN CONTENT so the (i) lands immediately
                // after the caption, which is where the operator asked for it. It used to
                // take the full column width, which put the only place the icon could go at
                // the far right of the card - visually attached to nothing.
                //
                // Shrinking the control also shrinks its CLICK TARGET to the box plus the
                // words, which is the behaviour a user expects from a check box and not a
                // regression: clicking 200 px of empty card to the right of a label and
                // having a setting change is the surprising version.
                //
                // "OPTIMIZE ASSIGNMENT OF GPUs" SHARES THIS ROW - operator request, v0.5.6 - and
                // since review W2-S (2026-12-06) it sits FLUSH WITH THE CARD'S INNER RIGHT EDGE
                // rather than one GT after the (i), so it no longer reads as part of the auto-pin
                // label. If that would leave less than Dp(16) between the (i) and the button, it
                // falls back to the old place, one GT after the (i). The (i) stays exactly where
                // the caption ends. The button is sized to its own caption plus DrawButton's
                // Dp(10) padding a side and a Dp(8) margin, and the check box is capped so it can
                // never run under the button. [M] v0.5.6, GetTextExtentPoint32W on Font::UiBody
                // at the MINIMUM client width Dp(880), where iw is 487 / 609 / 731 / 974 px; the
                // last two columns are DERIVED from those measurements (iw - button, and that
                // minus "(i) ends"), not measured on screen:
                //   dpi   box+caption  (i) ends  button  button starts  gap after (i)
                //    96        222         240     183          304             64
                //   120        276         299     232          377             78
                //   144        336         363     279          452             89
                //   192        446         482     373          601            119
                // (captions 197/244/298/396 and 155/196/237/317 px; the Segoe UI fallback face
                // measures the button caption 2 px wider at 96 dpi and the same elsewhere.) The
                // cap is never reached at any of those sizes: 280 / 346 / 416 / 553, and every
                // gap clears the Dp(16) fallback threshold (16 / 20 / 24 / 32).
                const int side = InfoIconSide(dpi);
                const int lead = theme::Dp(4, dpi);
                // MEASURED ONLY WHEN THERE IS A DC. theme::MeasureText returns {0,0} without one,
                // which would size the button to its padding and ellipsize the whole caption.
                // Dp(190) is the 96 dpi need plus a margin; with it the check box takes the rest
                // of the row and the button ends flush with the card's inner edge.
                const int btnW =
                    measureDc
                        ? static_cast<int>(theme::MeasureText(measureDc, GetText(st->hIsolateGpu),
                                                              theme::Font::UiBody, dpi).cx) +
                              2 * theme::Dp(10, dpi) + theme::Dp(8, dpi)
                        : theme::Dp(190, dpi);
                const int capW = CheckBoxContentWidth(st->hAutoPin, measureDc, dpi,
                                                      iw - side - lead - GT - btnW);
                Put(st->hAutoPin, ix, iy, capW, ROW);
                Put(st->hAutoInfo, ix + capW + lead, iy + (ROW - side) / 2, side, side);
                // NOT part of the auto-pin group: SyncAutoPinEnable never greys it, because it
                // does not depend on the rule beside it.
                const int iconEnd = ix + capW + lead + side;
                int btnX = ix + iw - btnW;   // flush with the card's inner right edge
                if (btnX - iconEnd < theme::Dp(16, dpi)) btnX = iconEnd + GT;
                Put(st->hIsolateGpu, btnX, iy, btnW, ROW);
            }
            iy += ROW + GT;
            const int indent = theme::Dp(20, dpi);
            {
                int x = ix + indent;
                const int w1 = theme::Dp(120, dpi), w2 = theme::Dp(58, dpi);
                const int w3 = theme::Dp(56, dpi);
                Put(st->hPctLbl, x, iy + (ROW - LH) / 2, w1, LH); x += w1 + GT;
                PutInput(st->hPct, st->pctBox, x, iy + (ROW - RH) / 2, w2, RH);
                x += w2 + GT;
                // The unit is parent-drawn rather than a fourth STATIC: it never changes and
                // a control that only ever says "% CPU" is a control to keep in step for
                // nothing. It dims with the rule, exactly as hPctLbl does.
                Say(x, iy + (ROW - LH) / 2, x + w3, iy + (ROW - LH) / 2 + LH, L"% CPU",
                    theme::Font::UiSmall,
                    AutoPinLabelsAreDim(st) ? pal.textDim : pal.textSecondary, kL);
            }
            iy += ROW + GT;

            // ---- the live status line --------------------------------------
            // The two preconditions in ComputeDesired rule 4 are invisible from this window
            // otherwise, and a user who cannot see them reasonably concludes the feature is
            // broken. The dot is drawn by the parent, exactly like the blocked-processes dot
            // on the Setting page, so its colour comes from the cached state rather than from
            // a second evaluation of the rule.
            {
                const int dotR = theme::Dp(4, dpi);
                const int sx = ix + indent;
                DotItem d = { sx + dotR, iy + theme::Dp(9, dpi), dotR, AutoPinDotColour(st) };
                if (g.nDot < kMaxDots) g.dot[g.nDot++] = d;
                const int tx = sx + theme::Dp(18, dpi);
                int tw = ix + iw - tx;
                if (tw < 0) tw = 0;
                Put(st->hAutoStatus, tx, iy, tw, statusH);
            }
            iy += statusH + GT;

            // ---- AMD's V-Cache optimizer is running RIGHT NOW ----------------------------
            // A SIBLING of the line above, not a replacement: that one says why this profile's
            // rule is or is not firing, this one says something else is steering the machine.
            // Same indent, same dot geometry, same text width, so the two read as one status
            // area rather than as two unrelated designs. Warn-coloured - it is the same class
            // of fact as a parked mask, and it uses the palette's warn rather than a new
            // colour invented for it.
            if (showVCacheRow) {
                const int dotR = theme::Dp(4, dpi);
                const int sx = ix + indent;
                DotItem d = { sx + dotR, iy + theme::Dp(9, dpi), dotR, pal.warn };
                if (g.nDot < kMaxDots) g.dot[g.nDot++] = d;
                const int tx = sx + theme::Dp(18, dpi);
                int tw = ix + iw - tx;
                if (tw < 0) tw = 0;
                Put(st->hVCacheActive, tx, iy, tw, vcacheStatusH);
                iy += vcacheStatusH + GT;
            }

            // ---- extreme game mode, the other PER-PROFILE rule, so it lives here too ----
            // ONE ROW NOW: check box plus its (i). The sentence under it is hover text and
            // the live parked line beneath that is deleted - see the block above fixedR for
            // what those 134 px were spent on instead.
            {
                const int side = InfoIconSide(dpi);
                const int lead = theme::Dp(4, dpi);
                const int capW =
                    CheckBoxContentWidth(st->hExtreme, measureDc, dpi, iw - side - lead);
                Put(st->hExtreme, ix, iy, capW, ROW);
                Put(st->hExtremeInfo, ix + capW + lead, iy + (ROW - side) / 2, side, side);
            }
            iy += ROW;

            // ---- what the sweep actually moved -------------------------------------------
            // Under the check box it belongs to, at the SAME indent, dot geometry and text
            // width as the auto-pin sentence higher up the card, so the two readouts read as
            // one status area rather than as two designs. good-coloured: it reports a rule
            // doing its job, which is the same class of fact the auto-pin dot calls good.
            if (showExtremeRow) {
                iy += GT;
                const int dotR = theme::Dp(4, dpi);
                const int sx = ix + indent;
                DotItem d = { sx + dotR, iy + theme::Dp(9, dpi), dotR, pal.good };
                if (g.nDot < kMaxDots) g.dot[g.nDot++] = d;
                const int tx = sx + theme::Dp(18, dpi);
                int tw = ix + iw - tx;
                if (tw < 0) tw = 0;
                Put(st->hExtremeStatus, tx, iy, tw, extremeStatusH);
                iy += extremeStatusH;
            }
            iy += GT;
            Put(st->hPauseOthers, ix, iy, iw, ROW);
            iy += ROW;
            // Keep the safety warning directly under its checkbox. It is measured with the
            // actual control font and width so narrow supported layouts wrap instead of clip.
            iy += GT;
            Put(st->hBgPause, ix, iy, iw, ROW);
            iy += ROW;
            if (showBgPauseWarning) {
                iy += GT;
                const int warningX = ix + theme::Dp(18, dpi);
                int warningW = iw - theme::Dp(18, dpi);
                if (warningW < 1) warningW = 1;
                Put(st->hBgPauseWarning, warningX, iy, warningW, bgPauseWarningH);
                iy += bgPauseWarningH;
            }
            ry = c.bottom + GAP;
        }

        // The parked-mask warnings, in their own card behind a warn-coloured dot, under the
        // selected-profile card. The wording is untouched - it is a measured hazard, not
        // decoration.
        if (warnRows > 0) {
            RECT wc = AddCard(ry, warnCardH, RX, RW);
            const int dotR = theme::Dp(4, dpi);
            const int tx = wc.left + PAD + theme::Dp(18, dpi);
            int wy = wc.top + PAD;
            if (warnGame) {
                DotItem d = { wc.left + PAD + dotR, wy + theme::Dp(9, dpi), dotR, pal.warn };
                if (g.nDot < kMaxDots) g.dot[g.nDot++] = d;
                Put(st->hGameMaskWarn, tx, wy, warning.textW, warning.gameH);
                wy += warning.gameH + GT;
            }
            if (warnHeavy) {
                DotItem d = { wc.left + PAD + dotR, wy + theme::Dp(9, dpi), dotR, pal.warn };
                if (g.nDot < kMaxDots) g.dot[g.nDot++] = d;
                Put(st->hHeavyMaskWarn, tx, wy, warning.textW, warning.heavyH);
            }
            ry = wc.bottom + GAP;
        }
        y = ry;
    } else if (st->page == PAGE_COREMAP) {
        // --- the stat row: two numbers and the ring gauge -----------------------
        // The third card carries the ring, and the ring is what sets the row's height:
        // caption band, then a SQUARE for the gauge, then the card padding. Deriving the
        // height from the square rather than hardcoding it is what stops the ring being
        // squashed into a letterbox and clipped by the card edge.
        const int gaugeSide = theme::Dp(84, dpi);
        const int statH = 2 * PAD + LH + GT + gaugeSide;
        const int sw = (W - 2 * GAP) / 3;
        for (int i = 0; i < 3; ++i) {
            RECT s;
            SetRect(&s, x0 + i * (sw + GAP), y,
                    (i == 2 ? x0 + W : x0 + i * (sw + GAP) + sw), y + statH);
            g.stat[g.nStat++] = s;
        }
        {
            const RECT& r = g.stat[0];
            Say(r.left + PAD, r.top + PAD, r.right - PAD, r.top + PAD + LH,
                L"Logical processors", theme::Font::UiSmall, pal.textSecondary, kL);
            Say(r.left + PAD, r.top + PAD + LH, r.right - PAD, r.bottom - PAD - LH,
                std::to_wstring(st->topo->totalLogicalProcessors),
                theme::Font::MonoDisplay, pal.textPrimary, kBig);
            Say(r.left + PAD, r.bottom - PAD - LH, r.right - PAD, r.bottom - PAD,
                L"on this machine", theme::Font::UiSmall, pal.textDim, kL);
        }
        {
            const RECT& r = g.stat[1];
            Say(r.left + PAD, r.top + PAD, r.right - PAD, r.top + PAD + LH,
                L"Cache domains", theme::Font::UiSmall, pal.textSecondary, kL);
            Say(r.left + PAD, r.top + PAD + LH, r.right - PAD, r.bottom - PAD - LH,
                std::to_wstring(static_cast<unsigned long long>(st->topo->domains.size())),
                theme::Font::MonoDisplay, pal.good, kBig);
            Say(r.left + PAD, r.bottom - PAD - LH, r.right - PAD, r.bottom - PAD,
                KindName(st->topo->kind), theme::Font::MonoSmall, pal.textDim, kL);
        }
        {
            const RECT& r = g.stat[2];
            const std::wstring mname = ComboText(st->hMapMask);
            const Mask* m = st->work.FindMask(mname);
            int inMask = 0;
            if (m) {
                for (size_t i = 0; i < m->ids.size(); ++i)
                    if (FindById(*st->topo, m->ids[i]) != nullptr) ++inMask;
            }
            const int total = st->topo->totalLogicalProcessors;
            const double pct = total > 0 ? static_cast<double>(inMask) /
                                           static_cast<double>(total) : 0.0;
            // Band 1: the caption and the mask-name pill share one row at the top of the
            // card, and NOTHING else is allowed into it - the ring used to be handed the
            // whole padded interior, so its arc rode up over the pill and off the card.
            const int capTop = r.top + PAD;
            const int capBot = capTop + LH;
            int capR = r.right - PAD;
            if (!mname.empty() && g.nPill < 4) {
                int pw = theme::Dp(10, dpi) * static_cast<int>(mname.size()) +
                         theme::Dp(14, dpi);
                const int maxPw = (r.right - r.left) / 2;
                if (pw > maxPw) pw = maxPw;
                PillItem p;
                SetRect(&p.rc, r.right - PAD - pw, capTop, r.right - PAD, capBot);
                p.s = mname; p.bg = pal.cardBgAlt; p.fg = pal.textSecondary;
                g.pill[g.nPill++] = p;
                capR = p.rc.left - GT;
            }
            Say(r.left + PAD, capTop, capR, capBot,
                L"In this mask", theme::Font::UiSmall, pal.textSecondary, kL);

            // Band 2: everything BELOW the caption band, inset by the card padding, is the
            // gauge's. Take the largest square that fits there and centre it. DrawRingGauge
            // sizes its radius from min(w,h) and keeps the stroke inside the rect, so a
            // square that fits the padded interior cannot reach the card border.
            const int gTop  = capBot + GT;
            const int availH = (r.bottom - PAD) - gTop;
            const int availW = (r.right - PAD) - (r.left + PAD);
            int side = availH < availW ? availH : availW;
            if (side < 0) side = 0;
            const int gLeft = (r.left + r.right) / 2 - side / 2;
            const int gTop2 = gTop + (availH - side) / 2;
            g.hasGauge = true;
            SetRect(&g.gauge, gLeft, gTop2, gLeft + side, gTop2 + side);
            g.pct = pct;
            g.gaugeCentre = std::to_wstring(static_cast<int>(pct * 100.0 + 0.5));
            g.gaugeUnit = L"%";
        }
        y = g.stat[0].bottom + GAP;

        // --- the map card -------------------------------------------------------
        const int topoH = theme::Dp(56, dpi);
        const int fixed = 2 * PAD + HH + GT + topoH + GT + LH + GT + ROW + GT;
        const int minMap = theme::Dp(110, dpi);
        // No upper cap. The card runs to the bottom of the page - `bottom` is already the
        // top of the footer minus the gap - so the map gets every pixel the page can spare
        // instead of being squeezed to a fixed height above a band of dead space. The floor
        // stays: on a window too short for even that, the map scrolls rather than vanishes.
        int mapH = bottom - y - fixed;
        if (mapH < minMap) mapH = minMap;

        RECT c = AddCard(y, fixed + mapH, x0, W);
        int ix = c.left + PAD, iy = c.top + PAD, iw = W - 2 * PAD;
        Put(st->hMapHdr, ix, iy, iw, HH);
        iy += HH + GT;
        Put(st->hTopoText, ix, iy, iw, topoH);
        iy += topoH + GT;
        // The topology signature is the string a stale-id report is judged against, so it
        // is shown verbatim and in mono rather than paraphrased.
        Say(ix, iy, ix + iw, iy + LH, L"Signature  " + st->topo->signature,
            theme::Font::MonoSmall, pal.textDim, kL);
        iy += LH + GT;
        Put(st->hMapMaskLbl, ix, iy + (ROW - LH) / 2, LBL, LH);
        Put(st->hMapMask, ix + LBL, iy + (ROW - RH) / 2, CBW, CBDROP);
        {
            // Reset / Add / Remove share the rest of the row. Each is at most the width
            // Reset had alone, and never narrower than a readable caption.
            const int bx = ix + LBL + CBW + GT;
            const int avail = ix + iw - bx;
            int bw = (std::min)(theme::Dp(150, dpi), (avail - 2 * GT) / 3);
            bw = (std::max)(bw, theme::Dp(96, dpi));
            Put(st->hMapReset, bx, iy, bw, BH);
            Put(st->hMapAdd, bx + bw + GT, iy, bw, BH);
            Put(st->hMapRemove, bx + 2 * (bw + GT), iy, bw, BH);
        }
        iy += ROW + GT;
        Put(st->hMap, ix, iy, iw, mapH);
        Put(st->hMapFail, ix, iy, iw, mapH);   // only ever one of the two exists
        y = c.bottom + GAP;
    } else if (st->page == PAGE_GPU) {
        // ONE CARD from the top of the page down to `bottom`: the heading at its top, and the GPU
        // Assignment panel filling the rest, inset by the card padding. The panel is one child
        // window that lays out its own controls (gpuwindow.cpp), so this branch sizes a
        // rectangle and nothing else - 1 of 8 cards, 0 of 28 text items.
        //
        // THE HEADING IS INSIDE THE CARD, exactly as on the CPU Core Map and Setting pages, and that
        // is not styling: every STATIC here erases to cardBg (WM_CTLCOLORSTATIC), so a heading
        // on the bare window background would paint a card-coloured box around its own text.
        //
        // BOTH WINDOW SIZERS WERE CHECKED FOR THIS PAGE AND NEITHER CHANGED. The panel takes
        // whatever height the page offers, and the smallest offer is the Setting page's floor:
        // WM_GETMINMAXINFO records about 750 px of Setting content clearing its minimum by about
        // 14 px at 96 dpi, which leaves this panel roughly 824 x 700 px - above the Dp(760) x
        // Dp(460) minimum the old separate window enforced on ITSELF, frame included. That height
        // is derived from those recorded figures, not measured on screen.
        const int iw = W - 2 * PAD;
        int panelH = bottom - y - (2 * PAD + HH + GT);
        if (panelH < 0) panelH = 0;
        RECT c = AddCard(y, 2 * PAD + HH + GT + panelH, x0, W);
        const int ix = c.left + PAD, iy = c.top + PAD;
        Put(st->hGpuHdr, ix, iy, iw, HH);
        Put(st->hGpuPanel, ix, iy + HH + GT, iw, panelH);
        Put(st->hGpuFail, ix, iy + HH + GT, iw, panelH);   // only ever one of the two exists
        y = c.bottom + GAP;
    } else if (st->page == PAGE_GENERAL) {
        // EXPLICIT, NOT A BARE else. A bare else handed ANY page without its own branch the
        // Setting page's cards and headings - which is exactly what the GPU Assignment tab would
        // have shown before its branch above existed, with none of those cards' controls visible.
        int iw = W - 2 * PAD;
        // The startup warning preference is independent of stopping the optimizer, so it
        // gets its own row. Reserve that row in the card too, or the poll field spills out.
        const int cardH = 2 * PAD + HH + GT + ROW + GT + ROW + GT + ROW + GT + ROW + GT + ROW;
        RECT c = AddCard(y, cardH, x0, W);
        int ix = c.left + PAD, iy = c.top + PAD;
        Put(st->hGenHdr, ix, iy, iw, HH);
        iy += HH + GT;
        Put(st->hStartup, ix, iy, theme::Dp(200, dpi), ROW);
        Put(st->hNotify, ix + theme::Dp(212, dpi), iy, theme::Dp(240, dpi), ROW);
        iy += ROW + GT;
        Put(st->hVCacheManage, ix, iy, iw, ROW);
        iy += ROW + GT;
        Put(st->hVCacheWarn, ix, iy, iw, ROW);
        iy += ROW + GT;
        Put(st->hCudaGpu, ix, iy, iw, ROW);
        iy += ROW + GT;
        Put(st->hPollLbl, ix, iy + (ROW - LH) / 2, theme::Dp(150, dpi), LH);
        PutInput(st->hPoll, st->pollBox, ix + theme::Dp(150, dpi), iy + (ROW - RH) / 2,
                 theme::Dp(80, dpi), RH);
        y = c.bottom + GAP;

        // Live scheduling influences. The AMD block is ONE line now - the service only, with
        // the product name in front (review W2-S, 2026-12-06; the driver line went earlier) -
        // and it reserves two lines, so a wrap at a narrow width or a large font still fits.
        // It used to reserve three, for a heading line plus the service and driver lines;
        // the card is one line SHORTER for it, never taller, so neither window sizer can be
        // left too short by this. The explanation exists only while the
        // AMD service is RUNNING, and its pure wording is shared with the parked-mask warning.
        // The restore hint exists only while config carries an original driver Start value.
        const bool showEffect = st->hVCacheEffect &&
                                GetWindowTextLengthW(st->hVCacheEffect) > 0;
        const bool showRestoreHint = st->hVCacheRestoreHint &&
                                     GetWindowTextLengthW(st->hVCacheRestoreHint) > 0;
        const int vCacheH = 2 * LH;
        const int effectH = theme::Dp(34, dpi);
        const int restoreHintH = showRestoreHint
            ? MeasureWrappedStaticHeight(st->hVCacheRestoreHint, measureDc, iw, dpi)
            : 0;
        int envH = 2 * PAD + HH + GT + ROW + GT + vCacheH;
        if (showRestoreHint) envH += GT + restoreHintH;
        if (showEffect) envH += GT + effectH;
        RECT envCard = AddCard(y, envH, x0, W);
        ix = envCard.left + PAD; iy = envCard.top + PAD; iw = W - 2 * PAD;
        Say(ix, iy, ix + iw, iy + HH, L"Environment",
            theme::Font::UiHeading, pal.textPrimary, kL);
        iy += HH + GT;
        Put(st->hGameModeStatus, ix, iy + (ROW - LH) / 2, iw, LH);
        iy += ROW + GT;
        Put(st->hVCacheStatus, ix, iy, iw, vCacheH);
        if (showRestoreHint) {
            iy += vCacheH + GT;
            Put(st->hVCacheRestoreHint, ix, iy, iw, restoreHintH);
        }
        if (showEffect) {
            iy += (showRestoreHint ? restoreHintH : vCacheH) + GT;
            Put(st->hVCacheEffect, ix, iy, iw, effectH);
        }
        y = envCard.bottom + GAP;

        const int blockedH = theme::Dp(st->blockedTall ? 84 : 52, dpi);
        const int headRow = BH > HH ? BH : HH;
        RECT c2 = AddCard(y, 2 * PAD + headRow + GT + blockedH, x0, W);
        ix = c2.left + PAD; iy = c2.top + PAD; iw = W - 2 * PAD;
        const int insW = theme::Dp(160, dpi);
        Say(ix, iy, ix + iw - insW - GT, iy + headRow, L"Processes",
            theme::Font::UiHeading, pal.textPrimary, kL);
        Put(st->hInspect, ix + iw - insW, iy, insW, BH);
        iy += headRow + GT;
        {
            const int dotR = theme::Dp(4, dpi);
            const COLORREF dc = st->blockedBad ? pal.danger
                                               : (st->blockedTall ? pal.warn : pal.good);
            DotItem d = { ix + dotR, iy + theme::Dp(9, dpi), dotR, dc };
            if (g.nDot < kMaxDots) g.dot[g.nDot++] = d;
        }
        Put(st->hBlocked, ix + theme::Dp(18, dpi), iy, iw - theme::Dp(18, dpi), blockedH);
        y = c2.bottom + GAP;

        // The interrupt-and-DPC readout. ONE CARD, on this existing page - the page uses 3 of
        // 8 Geom cards, 2 of 28 Say() items and 1 of 4 dots before this, so a fourth card fits
        // with room to spare and nothing here needs a new page.
        iw = W - 2 * PAD;
        const int irqLineH =
            MeasureWrappedStaticHeight(st->hIrqLine, measureDc, iw, dpi);
        RECT c3 = AddCard(y, 2 * PAD + HH + GT + irqLineH + GT + BH, x0, W);
        ix = c3.left + PAD; iy = c3.top + PAD;
        Say(ix, iy, ix + iw, iy + HH, cd::IrqCardHeadingText(),
            theme::Font::UiHeading, pal.textPrimary, kL);
        iy += HH + GT;
        Put(st->hIrqLine, ix, iy, iw, irqLineH);
        iy += irqLineH + GT;
        Put(st->hIrqOpen, ix, iy, theme::Dp(190, dpi), BH);
        y = c3.bottom + GAP;
    }
    (void)y;
}

void SettingsLayout(SettingsState* st, HWND hwnd) {
    PosBatch put;
    put.n = 0;
    Geom g;
    HDC dc = GetDC(hwnd);
    LayoutPage(st, hwnd, g, &put, dc);
    if (dc) ReleaseDC(hwnd, dc);
    put.Flush();
}

// The parent's own paint: the cards, the drawn headings, the stat numbers, the status dots
// and the ring gauge. WS_CLIPCHILDREN keeps every control out of this DC, so a card can be
// drawn straight under the controls that sit on it.
void PaintSettings(SettingsState* st, HWND hwnd, HDC dc) {
    Geom g;
    LayoutPage(st, hwnd, g, nullptr, dc);
    const int dpi = st->dpi;
    const theme::Palette& pal = theme::P();

    for (int i = 0; i < g.nCard; ++i) theme::DrawCard(dc, g.card[i], dpi);
    for (int i = 0; i < g.nStat; ++i) theme::DrawCard(dc, g.stat[i], dpi);
    for (int i = 0; i < g.nTxt; ++i)
        theme::DrawText(dc, g.txt[i].rc, g.txt[i].s, g.txt[i].f, dpi,
                        g.txt[i].col, g.txt[i].fmt);
    for (int i = 0; i < g.nDot; ++i)
        theme::DrawStatusDot(dc, g.dot[i].x, g.dot[i].y, g.dot[i].r, g.dot[i].col);
    for (int i = 0; i < g.nPill; ++i)
        theme::DrawPill(dc, g.pill[i].rc, g.pill[i].s, dpi, g.pill[i].bg, g.pill[i].fg);
    if (g.hasGauge)
        theme::DrawRingGauge(dc, g.gauge, g.pct, dpi, pal.accent, pal.cardBgAlt,
                             g.gaugeCentre, g.gaugeUnit);

    // The painted input boxes (review W2-S, 2026-12-06), over the card they sit on. This DC
    // has every child rect clipped out (WS_CLIPCHILDREN), so the fill reaches only the gutter
    // around each EDIT and never its text. A hidden EDIT - another page - draws no box; the
    // rectangles are stored by the layout pass (PutInput), so they match where the EDITs are.
    struct { HWND edit; const RECT* box; } inputs[] = {
        { st->hGame, &st->gameBox }, { st->hPct, &st->pctBox }, { st->hPoll, &st->pollBox } };
    for (const auto& in : inputs) {
        if (!in.edit || !IsWindowVisible(in.edit) || IsRectEmpty(in.box)) continue;
        theme::DrawInputChrome(dc, *in.box, dpi, GetFocus() == in.edit,
                               !IsWindowEnabled(in.edit));
    }
    // The search box: the same frame plus the magnifier, in the same clipped gutter.
    if (st->hSearch && IsWindowVisible(st->hSearch) && !IsRectEmpty(&st->searchBox))
        theme::DrawSearchChrome(dc, st->searchBox, dpi, GetFocus() == st->hSearch);

    // The version, last and on its own. UiSmall on purpose: it is a fact about the build, not
    // a thing the user acts on, and the palette entry keeps it theme-aware with everything
    // else rather than freezing a colour here.
    //
    // textSecondary, NOT textDim, and the difference was MEASURED rather than judged by eye.
    // [M] 2026-09-09, sampled off a PrintWindow capture: textDim RGB(0x5D,0x66,0x75) on the
    // window ground RGB(15,17,21) is a contrast ratio of 3.26:1 - under WCAG AA's 4.5:1 for
    // body text, and identical to the colour this app uses for DISABLED text, so the version
    // read as greyed-out rather than merely incidental. textSecondary RGB(0x8A,0x93,0xA3)
    // measures 5.91:1 against the same ground, which is what every other ordinary label on
    // this page already uses.
    //
    // The point of putting a version on screen is that the operator can READ it. Three vision
    // seats all called the old colour "fully visible" and none of them checked legibility;
    // the number is what caught it.
    if (!IsRectEmpty(&g.version) && !st->versionText.empty()) {
        theme::DrawText(dc, g.version, st->versionText, theme::Font::UiSmall, dpi,
                        pal.textSecondary,
                        DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX |
                            DT_END_ELLIPSIS);
    }
}

// ---------------------------------------------------------------------------
// The two owner-drawn list boxes
//
// Both are drawn here rather than by theme::DrawListBoxItem because both carry more than a
// string: the profile list carries the governing tag and the recently-used divider, and the
// heavy list carries a live CPU meter. The generic helper still handles every other list.
// ---------------------------------------------------------------------------

// Shared row background: the selection surface plus the accent bar. Returns the rect left
// for content. Every brush created here is deleted here.
RECT DrawRowBackground(const DRAWITEMSTRUCT* di, int dpi, bool selected) {
    const theme::Palette& pal = theme::P();
    RECT rc = di->rcItem;
    HBRUSH bg = CreateSolidBrush(selected ? pal.cardBgAlt : pal.inputBg);
    if (bg) {
        FillRect(di->hDC, &rc, bg);
        DeleteObject(bg);
    }
    const int barW = theme::Dp(3, dpi);
    if (selected) {
        RECT bar = rc;
        bar.right = bar.left + barW;
        HBRUSH ab = CreateSolidBrush(pal.accent);
        if (ab) {
            FillRect(di->hDC, &bar, ab);
            DeleteObject(ab);
        }
    }
    RECT t = rc;
    t.left += barW + theme::Dp(8, dpi);
    t.right -= theme::Dp(8, dpi);
    if (t.right < t.left) t.right = t.left;
    return t;
}

BOOL DrawProfileItem(SettingsState* st, const DRAWITEMSTRUCT* di) {
    if (!di || !di->hDC) return FALSE;
    if (di->rcItem.right <= di->rcItem.left || di->rcItem.bottom <= di->rcItem.top)
        return FALSE;
    const int dpi = st->dpi;
    const theme::Palette& pal = theme::P();
    const bool selected = (di->itemState & ODS_SELECTED) != 0;
    RECT t = DrawRowBackground(di, dpi, selected);
    if (di->itemID == static_cast<UINT>(-1)) return TRUE;   // empty list: background only

    const LRESULT data = SendMessageW(di->hwndItem, LB_GETITEMDATA,
                                      static_cast<WPARAM>(di->itemID), 0);
    const Profile* p = nullptr;
    if (data >= 0 && static_cast<size_t>(data) < st->work.profiles.size())
        p = &st->work.profiles[static_cast<size_t>(data)];

    // WHICH PROFILE THE ENGINE IS ACTUALLY GOVERNING, marked in the list itself.
    //
    // Operator request: the panel should follow the game in front. It does now - but only
    // while the follow rule allows it, and the operator may have deliberately clicked another
    // profile to look at it. This tag is what keeps the answer visible in that state, and it
    // is the reason the follow can be suppressed without the feature disappearing.
    //
    // DRAWN FIRST, and since v0.5.4 it is the ONLY pill on this row: the ALL tag that used
    // to sit beside it went with the All Games profile. It still takes the rightmost slot
    // and still advances `t.right`, so a pill added later lands to its left rather than
    // fighting it for the same pixels. `good` rather than `accent`: accent is this window's
    // "selected / chosen by the app" colour and would read as a second selection bar on a
    // row that may not be selected at all.
    //
    // PAUSED, in `warn`, while Game Optimizer has this profile's game suspended: the engine
    // still governs it, but a green NOW beside "paused by Game Optimizer" read as "running".
    //
    // No ON HOLD state while another window is in front: the profile still governs (see
    // GoverningPillText). NOW and PAUSED take their text colour from theme::PillTextOn - dark
    // text on the bright fills (founder decision 2026-12-06, "Dark text").
    if (p && st->governingProfile >= 0 &&
        data == static_cast<LRESULT>(st->governingProfile)) {
        const wchar_t* pillText = GoverningPillText(st->governingPaused);
        const COLORREF pillBg = st->governingPaused ? pal.warn : pal.good;
        const COLORREF pillFg = theme::PillTextOn(pillBg);
        // MEASURED, NOT A CONSTANT. [M] A fixed Dp(40) drew "NO..." on the reference machine:
        // "NOW" is a wider word than the three-letter tag that width was copied from, and a
        // constant cannot know that. The AUTO pill in the heavy list already measures; this
        // is the same expression, so the two tags cannot drift into different sizes. It
        // measures the word actually drawn, NOW or PAUSED.
        // DrawPill consumes Dp(8) per side, and Dp(20) covers that Dp(16) plus slack.
        const int pw =
            theme::MeasureText(di->hDC, pillText, theme::Font::UiSmall, dpi).cx +
            theme::Dp(20, dpi);
        const int ph = theme::Dp(15, dpi);
        const int mid = (di->rcItem.top + di->rcItem.bottom) / 2;
        RECT pill;
        SetRect(&pill, t.right - pw, mid - ph / 2, t.right, mid - ph / 2 + ph);
        if (pill.left > t.left) {
            theme::DrawPill(di->hDC, pill, pillText, dpi, pillBg, pillFg);
            t.right = pill.left - theme::Dp(6, dpi);
        }
    }


    if (p && t.right > t.left) {
        const std::wstring label = (p->enabled ? L"[x] " : L"[ ] ") + p->name;
        theme::DrawText(di->hDC, t, label, theme::Font::MonoSmall, dpi,
                        p->enabled ? pal.textPrimary : pal.textDim,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                            DT_END_ELLIPSIS);
    }

    // The recently-used divider. sepRow is a count, so the line belongs at the bottom of the
    // row before it. 1px, never scaled - a hairline rule is a hairline at any DPI.
    if (st->sepRow > 0 && static_cast<int>(di->itemID) == st->sepRow - 1) {
        RECT ln = di->rcItem;
        ln.top = ln.bottom - 1;
        HBRUSH sb = CreateSolidBrush(pal.border);
        if (sb) {
            FillRect(di->hDC, &ln, sb);
            DeleteObject(sb);
        }
    }
    return TRUE;
}

BOOL DrawHeavyItem(SettingsState* st, const DRAWITEMSTRUCT* di) {
    if (!di || !di->hDC) return FALSE;
    if (di->rcItem.right <= di->rcItem.left || di->rcItem.bottom <= di->rcItem.top)
        return FALSE;
    const int dpi = st->dpi;
    const theme::Palette& pal = theme::P();
    const bool selected = (di->itemState & ODS_SELECTED) != 0;
    RECT t = DrawRowBackground(di, dpi, selected);
    if (di->itemID == static_cast<UINT>(-1)) return TRUE;

    std::wstring name;
    const LRESULT len = SendMessageW(di->hwndItem, LB_GETTEXTLEN,
                                     static_cast<WPARAM>(di->itemID), 0);
    if (len > 0) {
        std::vector<wchar_t> buf(static_cast<size_t>(len) + 1, L'\0');
        const LRESULT got = SendMessageW(di->hwndItem, LB_GETTEXT,
                                         static_cast<WPARAM>(di->itemID),
                                         reinterpret_cast<LPARAM>(buf.data()));
        if (got > 0) name.assign(buf.data(), static_cast<size_t>(got));
    }

    const LRESULT origin = SendMessageW(di->hwndItem, LB_GETITEMDATA,
                                        static_cast<WPARAM>(di->itemID), 0);

    // The "+N more" row is a SENTENCE, not a process. It gets no meter, no readback and no
    // percentage: every one of those would be a claim about a process this row does not name,
    // and an empty meter beside a caption reads as "that process is idle".
    if (origin == kHeavyRowMore) {
        if (t.right > t.left && !name.empty()) {
            // textSecondary, NOT textDim, AND THAT IS A FIX RATHER THAN A STYLE CHOICE. This
            // caption is the honest half of the display cap - "+83 more swept by extreme
            // mode" is the only thing on screen saying the list is not the whole list - so it
            // is text the operator must READ. [M] textDim measures 3.26:1 on this ground,
            // under WCAG AA's 4.5, and is the colour this app uses for DISABLED controls;
            // textSecondary measures 5.91:1. The row is still visibly quieter than a process
            // row: it carries no meter, no readback and no percentage.
            theme::DrawText(di->hDC, t, name, theme::Font::UiSmall, dpi, pal.textSecondary,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                                DT_END_ELLIPSIS);
        }
        return TRUE;
    }

    bool running = false;
    const double pct = CpuForExe(st, name, running);

    // Right to left inside the row: Dp(12) of padding from the ROW's own right edge (not
    // from t, which has already taken Dp(8) off), then Dp(40) reserved for the percentage,
    // then the track. The rect handed to DrawCpuMeter IS the track - Dp(96) x Dp(6),
    // vertically centred - so nothing about the meter's size is decided in two places.
    //
    // A BAR WITHOUT A NUMBER IS NOT READABLE for a threshold the user is asked to type into
    // the box below this list. "Roughly two thirds along" is not a value you can compare
    // against 8%, so the number is part of the meter, not decoration beside it.
    const int rowPad = theme::Dp(12, dpi);
    const int pctW   = theme::Dp(40, dpi);
    const int meterW = theme::Dp(96, dpi);
    const int meterH = theme::Dp(6, dpi);
    const int mid = (di->rcItem.top + di->rcItem.bottom) / 2;

    RECT num;
    SetRect(&num, di->rcItem.right - rowPad - pctW, di->rcItem.top,
            di->rcItem.right - rowPad, di->rcItem.bottom);
    RECT meter;
    SetRect(&meter, num.left - meterW, mid - meterH / 2,
            num.left, mid - meterH / 2 + meterH);

    if (meter.left > t.left + theme::Dp(48, dpi)) {
        // An entry naming an executable that is not running draws an EMPTY meter, not a
        // missing one: the row still has to show where the threshold sits. It prints NO
        // number though - ABSENT AND IDLE ARE DIFFERENT STATES. "0%" would assert that the
        // process is running and quiet, which is a different and wrong claim.
        //
        // AND THE RAMP IS EARNED, NOT AUTOMATIC. The good/warn/danger colours say "this
        // process is approaching, or has passed, the point where the rule moves it". When the
        // rule CANNOT fire - it is switched off, or its game is not running, or another
        // profile is the one the engine matched - that claim is false, so the meter drops to
        // a flat textDim. The operator read a red bar as "about to happen" while the rule had
        // no way of firing at all; a red bar that means nothing is a lie told in colour.
        if (AutoPinCanFire(st))
            theme::DrawCpuMeter(di->hDC, meter, running ? pct : 0.0, dpi,
                                AutoPinThreshold(st));
        else
            DrawCpuMeterDim(di->hDC, meter, running ? pct : 0.0, dpi, AutoPinThreshold(st));
        if (running) {
            wchar_t pctText[16];
            wsprintfW(pctText, L" %d%%", static_cast<int>(pct + 0.5));
            theme::DrawText(di->hDC, num, pctText, theme::Font::MonoSmall, dpi,
                            AutoPinCanFire(st) ? pal.textSecondary : pal.textDim,
                            DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        t.right = meter.left - theme::Dp(8, dpi);
        if (t.right < t.left) t.right = t.left;

        // The mask this entry's processes are on RIGHT NOW, between the name and the meter.
        // Read back from Windows on the same tick - never the heavy mask this profile is
        // configured with, which is intent and would say the same thing whether or not it
        // took. See RefreshCpuSetStages.
        //
        // textSecondary, never a ramp: this is a fact about where the process is, and giving
        // it good/warn colouring would imply a judgement the app cannot make. Dimmed only
        // when there is nothing to say - "-" for an entry that is not running.
        //
        // The column is RESERVED whether or not there is a word for it yet - for the one
        // tick after a profile switch there is not. Widening the name into it and taking it
        // back a moment later would make every row twitch once a second.
        const int stageW = theme::Dp(76, dpi);
        RECT stage;
        SetRect(&stage, t.right - stageW, di->rcItem.top, t.right, di->rcItem.bottom);
        if (stage.left > t.left + theme::Dp(56, dpi)) {
            const std::map<std::wstring, CpuSetStageInfo>::const_iterator si =
                st->stageByHeavy.find(ToLower(Trim(name)));
            if (si != st->stageByHeavy.end()) {
                const std::wstring word = CpuSetStageLabel(si->second);
                theme::DrawText(di->hDC, stage, word, theme::Font::MonoSmall, dpi,
                                si->second.stage == CpuSetStage::NotRunning ? pal.textDim
                                                                            : pal.textSecondary,
                                DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                                    DT_END_ELLIPSIS);
            }
            t.right = stage.left - theme::Dp(8, dpi);
            if (t.right < t.left) t.right = t.left;
        }
    }

    // WHICH KIND OF ROW IS THIS. The two are the same shape and carry the same three columns,
    // so without a mark the user cannot tell an entry they chose from one the app chose - and
    // the whole point of showing the second kind is that they are different things. An accent
    // pill is this window's existing idiom for exactly that: the profile list marks the
    // profile the engine is governing the same way, in the same place, with the same sizing.
    //
    // Anchored to the RIGHT edge of the name column, which is a fixed x for every row, so the
    // pills line up in a column and the names stay left-aligned. A leading badge would have
    // indented the auto rows' names away from the manual ones and made the list read ragged.
    // No gutter is reserved on manual rows: at the narrowest column this page allows, Dp(44)
    // taken from every name is the difference between reading an executable and reading an
    // ellipsis, and the rows that pay for the tag should be the rows that carry it.
    if (origin == kHeavyRowAuto) {
        std::wstring pillText = L"AUTO";
        COLORREF pillBg = pal.accent;
        bool failed = false;
        const std::map<std::wstring, AutoApplySummary>::const_iterator ai =
            st->autoApplyByExe.find(ToLower(BaseName(Trim(name))));
        if (ai != st->autoApplyByExe.end()) {
            const AutoApplySummary& summary = ai->second;
            if (summary.accessDenied > 0) {
                pillText = summary.applied == 0 && summary.failed == 0
                               ? L"ACCESS DENIED"
                               : L"SOME DENIED";
                pillBg = pal.danger;
                failed = true;
            } else if (summary.failed > 0) {
                pillText = summary.applied == 0 ? L"AUTO FAILED" : L"SOME FAILED";
                pillBg = pal.danger;
                failed = true;
            }
        }
        SIZE pillTextSize = theme::MeasureText(
            di->hDC, pillText, theme::Font::UiSmall, dpi);
        // DrawPill consumes Dp(8) per side; Dp(20) covers that Dp(16) plus slack.
        const int pillHorizontalPadding = theme::Dp(20, dpi);
        int pw = pillTextSize.cx + pillHorizontalPadding;
        // Failure is the important claim. If the full phrase would disappear at the
        // existing name-width floor, keep the reason visible in a shorter form instead.
        if (failed && t.right - pw <= t.left + theme::Dp(56, dpi)) {
            pillText = ai->second.accessDenied > 0 ? L"DENIED" : L"FAILED";
            pillTextSize = theme::MeasureText(
                di->hDC, pillText, theme::Font::UiSmall, dpi);
            pw = pillTextSize.cx + pillHorizontalPadding;
        }
        const int ph = theme::Dp(15, dpi);
        const int mid2 = (di->rcItem.top + di->rcItem.bottom) / 2;
        RECT pill;
        SetRect(&pill, t.right - pw, mid2 - ph / 2, t.right, mid2 - ph / 2 + ph);
        // Successful AUTO keeps the original name floor. A failure gets priority and needs
        // only enough remaining room to identify a short executable such as HYP.exe.
        const int nameFloor = theme::Dp(failed ? 32 : 56, dpi);
        // A SUCCESSFUL AUTO GOES NEUTRAL WHILE THE RULE IS ON HOLD (review V12, 2026-12-06):
        // with the game behind or paused the app stays where it was put, but the rule is not
        // adding anything, and an accent pill read as "being moved right now". Failure pills
        // keep their danger fill in every state - a refusal is news whether or not the game
        // is in front. Bright fills take dark text (theme::PillTextOn, founder 2026-12-06).
        const bool quiet = !failed && st->autoState == AutoPinState::Paused;
        if (quiet) pillBg = pal.cardBgAlt;
        const COLORREF pillFg = quiet ? pal.textSecondary : theme::PillTextOn(pillBg);
        if (pill.left > t.left + nameFloor) {
            theme::DrawPill(di->hDC, pill, pillText, dpi, pillBg, pillFg);
            t.right = pill.left - theme::Dp(6, dpi);
            if (t.right < t.left) t.right = t.left;
        }
    }

    // EXTREME GAME MODE'S OWN TAG, and it is a different claim from AUTO. AUTO means "this
    // app measured this process over your threshold and moved it"; SWEPT means "extreme game
    // mode took everything that was not the game, and this was one of them". A user who reads
    // the second as the first would conclude their threshold is far too low.
    //
    // warn-coloured rather than accent, for the same reason the two tags are separate words:
    // the accent pill is this window's idiom for "the app chose this one on purpose", and a
    // blanket sweep chose nothing about this row in particular. It is drawn in the same place
    // and the same shape as AUTO so the column still lines up.
    if (origin == kHeavyRowExtreme) {
        const std::wstring pillText = L"SWEPT";
        const SIZE pillTextSize =
            theme::MeasureText(di->hDC, pillText, theme::Font::UiSmall, dpi);
        const int pw = pillTextSize.cx + theme::Dp(20, dpi);
        const int ph = theme::Dp(15, dpi);
        const int mid2 = (di->rcItem.top + di->rcItem.bottom) / 2;
        RECT pill;
        SetRect(&pill, t.right - pw, mid2 - ph / 2, t.right, mid2 - ph / 2 + ph);
        if (pill.left > t.left + theme::Dp(56, dpi)) {
            theme::DrawPill(di->hDC, pill, pillText, dpi, pal.warn, theme::PillTextOn(pal.warn));
            t.right = pill.left - theme::Dp(6, dpi);
            if (t.right < t.left) t.right = t.left;
        }
    }

    if (t.right > t.left && !name.empty()) {
        theme::DrawText(di->hDC, t, name, theme::Font::MonoBody, dpi,
                        running ? pal.textPrimary : pal.textDim,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
                            DT_END_ELLIPSIS);
    }
    return TRUE;
}

// ---------------------------------------------------------------------------
// The (i) icons and the one tooltip control behind them
//
// Operator request, 2026-09-09: the two explanatory paragraphs on the Profiles page became
// hover text on a small circled "i" beside each check box. NOTHING ELSE MOVED - the live
// status lines and the AMD V-Cache warning row are still on the page, because a warning
// behind an icon is a warning that does not work.
//
// IT IS THE OS TOOLTIP AND IT IS ENTIRELY EVENT-DRIVEN. TTF_SUBCLASS makes the tooltip
// control subclass each icon and relay that icon's own mouse messages, so there is no timer,
// no polling and no per-frame cost; the show and hide delays are the user's own settings.
// ---------------------------------------------------------------------------

// The icon's side, in device pixels. ONE number, read by the layout and by the painter, so
// the rectangle the tooltip is anchored to and the circle drawn inside it cannot disagree.
int InfoIconSide(int dpi) { return theme::Dp(14, dpi); }

// Where a check box's own content ENDS, so the (i) can sit immediately after the caption
// rather than at the far edge of the card. The operator asked for "beside the label", and a
// full-width check box has no idea where its label stops.
//
// THE TWO CONSTANTS ARE A LOCAL COPY OF theme::DrawCheckBox's GEOMETRY - a Dp(15) box then a
// Dp(8) gap before the caption - for the same reason DrawCpuMeterDim keeps a local copy of
// the meter's: it is a measurement of a drawing routine, not an interface, and widening
// theme.h for two integers costs more than it saves. If that box or gap ever moves, the icon
// drifts by those pixels and nothing else breaks.
//
// [M] 2026-09-09, both captions on this page measured against Font::UiBody at 96/120/144/
// 168/192 dpi and at the MINIMUM window width, where the right column's inner width is 487
// device px at 96 dpi: the wider caption ("Extreme game mode - move every other process to
// the background mask") plus the icon needs 426 px and has 61 px to spare, and that margin
// GROWS with DPI. So the icon does not push either caption into an ellipsis at any size this
// window can be dragged to; maxW is the guard for a case that is not shipped, and for the
// null-DC path where nothing can be measured at all.
int CheckBoxContentWidth(HWND box, HDC dc, int dpi, int maxW) {
    if (maxW < 0) maxW = 0;
    if (!box || !dc) return maxW;
    const SIZE sz = theme::MeasureText(dc, GetText(box), theme::Font::UiBody, dpi);
    int w = theme::Dp(15, dpi) + theme::Dp(8, dpi) + static_cast<int>(sz.cx) +
            theme::Dp(2, dpi);
    if (w > maxW) w = maxW;
    return w;
}

// Dp-scaled and palette-coloured like every other mark on this page. The glyph is STROKED
// rather than typed: a font would have to be chosen, measured and centred inside a 14dp
// circle, and at 96 dpi there is no point size at which a real "i" is both legible and
// inside it. Two filled rectangles are exact at every DPI.
//
// 🔴 IT DIMS WITH ITS CHECK BOX BUT IS NEVER DISABLED, AND THAT IS A DELIBERATE READING OF
// "grey out the auto-pin group". Two of the five controls in that group - hPctLbl and
// hAutoStatus - already cannot be disabled here: a disabled STATIC paints its caption twice
// and embosses on a dark card (see SyncAutoPinEnable), so "disabled" on this page has always
// meant "left enabled and dimmed by the painter". The icon takes the same route for a
// stronger reason: WINDOWS DOES NOT DELIVER MOUSE MESSAGES TO A DISABLED CONTROL, so
// EnableWindow(FALSE) here would kill the tooltip - the icon's only function - and leave a
// grey circle that does nothing at all. Dim and hoverable says "this rule is inert" and
// still answers "what is this rule?", which is exactly what a user greys-out-first asks.
//
// The state comes from the OWNER check box rather than from a second copy of the rule, so
// the icon cannot drift out of step with the control it belongs to.
void DrawInfoIcon(const SettingsState* st, const DRAWITEMSTRUCT* di) {
    if (!st || !di || !di->hDC) return;
    const RECT rc = di->rcItem;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int side = w < h ? w : h;
    if (side <= 3) return;
    const theme::Palette& pal = theme::P();
    const int dpi = st->dpi;

    // The icon sits ON a card, and GDI cannot sample what is behind a child window, so the
    // surface is named rather than guessed - exactly as theme::DrawCheckBox leaves to its
    // caller. cardBrush is the same brush WM_CTLCOLORSTATIC hands every other static here.
    if (st->cardBrush) {
        RECT all = rc;
        FillRect(di->hDC, &all, st->cardBrush);
    }

    HWND owner = nullptr;
    if (di->hwndItem == st->hAutoInfo)         owner = st->hAutoPin;
    else if (di->hwndItem == st->hExtremeInfo) owner = st->hExtreme;
    const bool on = owner != nullptr && IsWindowEnabled(owner) != FALSE;
    const COLORREF ink = on ? pal.textSecondary : pal.textDim;

    RECT circle;
    circle.left   = rc.left;
    circle.top    = rc.top + (h - side) / 2;
    circle.right  = circle.left + side;
    circle.bottom = circle.top + side;

    int stroke = theme::Dp(1, dpi);
    if (stroke < 1) stroke = 1;
    HPEN pen = CreatePen(PS_SOLID, stroke, ink);
    if (pen) {
        HGDIOBJ oldPen = SelectObject(di->hDC, pen);
        HGDIOBJ oldBrush = SelectObject(di->hDC, GetStockObject(NULL_BRUSH));
        Ellipse(di->hDC, circle.left, circle.top, circle.right, circle.bottom);
        SelectObject(di->hDC, oldBrush);
        SelectObject(di->hDC, oldPen);
        DeleteObject(pen);
    }

    // The dot and the stem, as fractions of the circle so they scale WITH it rather than
    // with a second set of Dp() constants that could drift away from InfoIconSide.
    HBRUSH mark = CreateSolidBrush(ink);
    if (mark) {
        int mw = side * 2 / 14;
        if (mw < 1) mw = 1;
        const int cx = circle.left + side / 2;
        RECT dot;
        dot.left   = cx - mw / 2;
        dot.right  = dot.left + mw;
        dot.top    = circle.top + side * 3 / 14;
        dot.bottom = dot.top + mw;
        FillRect(di->hDC, &dot, mark);
        RECT stem;
        stem.left   = dot.left;
        stem.right  = dot.right;
        stem.top    = circle.top + side * 6 / 14;
        stem.bottom = circle.top + side * 11 / 14;
        if (stem.bottom <= stem.top) stem.bottom = stem.top + 1;
        FillRect(di->hDC, &stem, mark);
        DeleteObject(mark);
    }
}

// The two things about the tooltip that are DPI-dependent, in one place so WM_DPICHANGED and
// creation share it rather than each carrying its own copy.
void SyncInfoTipMetrics(SettingsState* st) {
    if (!st || !st->hTip) return;
    // WITHOUT THIS THE TIP IS ONE LINE, however long the sentence is: a ribbon of text
    // running off the side of the window. TTM_SETMAXTIPWIDTH is what turns wrapping ON at
    // all - it is not merely a cap on a tooltip that would otherwise wrap.
    SendMessageW(st->hTip, TTM_SETMAXTIPWIDTH, 0,
                 static_cast<LPARAM>(theme::Dp(320, st->dpi)));
    SendMessageW(st->hTip, WM_SETFONT,
                 reinterpret_cast<WPARAM>(theme::GetFont(theme::Font::UiSmall, st->dpi)),
                 TRUE);
}

// One tooltip control for the window, two tools on it. Called once, from WM_CREATE, after
// the icons exist.
//
// A FAILURE HERE IS DEGRADED, NEVER BROKEN: no tip means the icons are silent, and every
// control on the page still works. Nothing else in this file depends on st->hTip.
void CreateInfoTips(SettingsState* st, HWND hwnd) {
    if (!st || st->hTip) return;
    st->hTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                               WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                               CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                               hwnd, nullptr,
                               reinterpret_cast<HINSTANCE>(
                                   GetWindowLongPtrW(hwnd, GWLP_HINSTANCE)),
                               nullptr);
    if (!st->hTip) return;

    // STATIC STORAGE, DELIBERATELY. TTTOOLINFOW::lpszText is a POINTER the tooltip control
    // keeps; handing it the c_str() of a temporary std::wstring leaves it reading freed
    // memory the first time the user hovers. These two are constants, so one copy each for
    // the life of the process is the whole cost.
    static const std::wstring kAutoTip = AutoPinInfoTipText();
    static const std::wstring kExtremeTip = ExtremeModeInfoTipText();

    HWND ctl[2] = { st->hAutoInfo, st->hExtremeInfo };
    const std::wstring* text[2] = { &kAutoTip, &kExtremeTip };
    for (int i = 0; i < 2; ++i) {
        if (!ctl[i]) continue;
        TTTOOLINFOW ti;
        ZeroMemory(&ti, sizeof(ti));
        ti.cbSize = sizeof(ti);
        // TTF_IDISHWND, not a rectangle: the tool IS the icon window, so the tip follows it
        // through every relayout with no TTM_NEWTOOLRECT to keep in step, and it goes quiet
        // by itself when ApplyPageVisibility hides the icon with its page. A rect tool would
        // still fire over whatever page happened to be showing at those coordinates.
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = hwnd;
        ti.uId = reinterpret_cast<UINT_PTR>(ctl[i]);
        ti.lpszText = const_cast<wchar_t*>(text[i]->c_str());
        SendMessageW(st->hTip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }
    SyncInfoTipMetrics(st);
}

// The controls that belong to one page. nullptr entries are skipped by the caller, so a
// control that failed to create (the core map) simply is not in the set.
void PageControls(SettingsState* st, int page, HWND* out, int& n) {
    n = 0;
    // The auto-pin rule is on THIS page now: it is per profile, and a page of its own could
    // never say which profile it belonged to.
    HWND profiles[] = { st->hProfHdr, st->hAdd, st->hSearch, st->hProfList,
                        st->hDup, st->hRem, st->hRen, st->hEditHdr, st->hEnabled,
                        st->hGameLbl, st->hGame, st->hGamePick, st->hGameBrowse,
                        st->hGameMaskLbl, st->hGameMask, st->hGameMaskWarn, st->hHeavyLbl,
                        st->hHeavy, st->hHeavyPick, st->hHeavyAdd, st->hHeavyRem,
                        st->hHeavyMaskLbl, st->hHeavyMask, st->hHeavyMaskWarn,
                        st->hAutoPin, st->hAutoInfo, st->hPctLbl, st->hPct,
                        st->hAutoStatus, st->hVCacheActive,
                        st->hExtreme, st->hExtremeInfo, st->hExtremeStatus,
                        st->hPauseOthers,
                        st->hBgPause, st->hBgPauseWarning,
                        st->hIsolateGpu };
    HWND coremap[]  = { st->hMapHdr, st->hTopoText, st->hMapMaskLbl, st->hMapMask,
                        st->hMapReset, st->hMapAdd, st->hMapRemove, st->hMap, st->hMapFail };
    HWND general[]  = { st->hGenHdr, st->hStartup, st->hNotify,
                        st->hLanguage, st->hLanguageCombo,
                        st->hVCacheManage, st->hVCacheWarn, st->hCudaGpu, st->hPollLbl, st->hPoll,
                        st->hGameModeStatus, st->hVCacheStatus, st->hVCacheRestoreHint,
                        st->hVCacheEffect,
                        st->hBlocked, st->hInspect,
                        st->hIrqLine, st->hIrqOpen };
    // The panel is ONE window: showing or hiding it shows or hides every control of the tab. hGpuFail
    // stands in for it when it could not be created; at most one of the two exists.
    HWND gpu[]      = { st->hGpuHdr, st->hGpuPanel, st->hGpuFail };

    const HWND* src = nullptr;
    int count = 0;
    switch (page) {
        case PAGE_PROFILES: src = profiles; count = ARRAYSIZE(profiles); break;
        case PAGE_COREMAP:  src = coremap;  count = ARRAYSIZE(coremap);  break;
        case PAGE_GPU:      src = gpu;      count = ARRAYSIZE(gpu);      break;
        case PAGE_GENERAL:  src = general;  count = ARRAYSIZE(general);  break;
        // NOTHING, never the Setting list. That list used to be the default, so a page without
        // its own case was shown the Setting controls and then had them hidden again by the
        // PAGE_GENERAL pass - a blank page with a flicker, and no error anywhere.
        default:            return;
    }
    for (int i = 0; i < count; ++i)
        if (src[i]) out[n++] = src[i];
}

void ApplyPageVisibility(SettingsState* st) {
    HWND buf[48];
    for (int p = 0; p < PAGE_COUNT; ++p) {
        int n = 0;
        PageControls(st, p, buf, n);
        const bool on = (p == st->page);
        for (int i = 0; i < n; ++i) {
            HWND h = buf[i];
            bool show = on;
            // The two parked warnings and the auto-pin status line take part in the page's
            // visibility, but only when they actually have something to say.
            if (h == st->hGameMaskWarn || h == st->hHeavyMaskWarn ||
                h == st->hAutoStatus || h == st->hVCacheActive ||
                h == st->hExtremeStatus ||
                h == st->hBgPauseWarning ||
                h == st->hVCacheEffect ||
                h == st->hVCacheRestoreHint)
                show = on && GetWindowTextLengthW(h) > 0 &&
                       (h != st->hBgPauseWarning || IsChecked(st->hBgPause));
            ShowWindow(h, show ? SW_SHOW : SW_HIDE);
        }
    }
}

// Fonts are the loudest half of this style: proportional sans for prose and headings,
// MONOSPACE for everything numeric or technical - exe names, mask names, poll interval,
// percentages, seconds. theme::GetFont hands back a CACHED handle per (font, dpi), so
// nothing here is owned and nothing here may be deleted.
void ApplySettingsFonts(SettingsState* st, HWND hwnd) {
    const int dpi = st->dpi;
    HFONT body = theme::GetFont(theme::Font::UiBody, dpi);
    HFONT head = theme::GetFont(theme::Font::UiHeading, dpi);
    HFONT small = theme::GetFont(theme::Font::UiSmall, dpi);
    HFONT mono = theme::GetFont(theme::Font::MonoBody, dpi);
    HFONT monoSmall = theme::GetFont(theme::Font::MonoSmall, dpi);

    // EnumChildWindows RECURSES, so this also reaches every control inside the GPU Assignment
    // panel. That is harmless and was checked: it hands them Font::UiBody at this window's dpi,
    // which is the same cached handle the panel gives its own controls (gpuwindow.cpp, st->font).
    FontApply fa;
    fa.f = body;
    EnumChildWindows(hwnd, ApplyFontProc, reinterpret_cast<LPARAM>(&fa));

    // hGpuHdr is in this list AND in WM_CTLCOLORSTATIC's heading list. Either one alone gives
    // the tab a heading in the wrong font or the wrong colour.
    HWND heads[] = { st->hProfHdr, st->hEditHdr, st->hMapHdr, st->hGpuHdr, st->hGenHdr };
    for (HWND h : heads)
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(head), TRUE);

    // EnumChildWindows above sets the body font on every child, so a control left out of
    // this list silently gets the taller one - which is a CLIPPED control rather than a
    // style preference wherever the layout reserved a measured height.
    //
    // THE TWO EXTREME-MODE LINES USED TO BE THE WORKED EXAMPLE OF THAT and are no longer
    // in this list: the fixed sentence is now hover text on hExtremeInfo and the live
    // parked line is deleted. The tooltip takes its font from SyncInfoTipMetrics below,
    // not from EnumChildWindows - it is an owned popup, not a child.
    HWND smalls[] = { st->hGameLbl, st->hGameMaskLbl, st->hHeavyLbl, st->hHeavyMaskLbl,
                      st->hGameMaskWarn, st->hHeavyMaskWarn, st->hPctLbl,
                      st->hAutoStatus, st->hVCacheActive, st->hExtremeStatus,
                      st->hBgPauseWarning,
                      st->hTopoText, st->hMapMaskLbl,
                      st->hPollLbl, st->hVCacheRestoreHint,
                      st->hVCacheEffect,
                      st->hBlocked, st->hMapFail, st->hGpuFail, st->hIrqLine };
    for (HWND h : smalls)
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(small), TRUE);

    HWND monos[] = { st->hGame, st->hSearch, st->hPoll, st->hPct,
                     st->hGameMask, st->hHeavyMask, st->hMapMask };
    for (HWND h : monos)
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(mono), TRUE);

    // Both list boxes draw their own rows with theme fonts; the control font only decides
    // how LB_GETTEXT-sized geometry is measured, so the mono metrics keep the two in step.
    HWND lists[] = { st->hProfList, st->hHeavy };
    for (HWND h : lists)
        if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(monoSmall), TRUE);

    // The tooltip is an OWNED POPUP, so EnumChildWindows never reaches it and it would
    // keep the system font and the old wrap width across a DPI change. This is the one
    // call site both WM_CREATE and WM_DPICHANGED already share. No-op before the tip
    // exists, which is the state on the first call of all.
    SyncInfoTipMetrics(st);
}

// THE GPU ASSIGNMENT TAB'S RE-READ, in the order SwitchPage's comment below gives. Shared by SwitchPage and by the
// panel's GPUN_REFRESH, so a refresh the panel asks for after Apply or Remove reads exactly what entering the tab reads.
void ActivateGpuPage(SettingsState* st) {
    if (!st->hGpuPanel) return;
    StoreUiToProfile(st);
    // 🔴 THE SETTING PAGE'S CHECK BOXES REACH THE PANEL BEFORE OK IS PRESSED (v0.5.8). The panel is handed
    // `st->work`, and "Also set which GPU CUDA uses" lives on the Setting page: without this, ticking that
    // box and stepping straight to this tab would leave the panel acting on the value the window opened
    // with. ApplyChanges calls the same function again, so nothing here decides what is saved.
    StoreGeneralToWork(st);
    RefreshCpuTable(st);
    ActivateGpuPanel(st->hGpuPanel, st->work, st->cpuSnap);
}

void SwitchPage(SettingsState* st, HWND hwnd, int page) {
    if (page < 0 || page >= PAGE_COUNT || page == st->page) return;
    // Recorded on the way IN only, so the GPU Assignment tab's own Cancel can return the user to
    // the page they came from rather than always to Profiles.
    if (page == PAGE_GPU) st->pageBeforeGpu = st->page;
    st->page = page;
    // Set BEFORE telling the bar, so the notification it sends back finds the page already
    // current and returns above rather than recursing.
    if (st->hNav) theme::TabBarSetSelected(st->hNav, IDC_NAV_PROFILES + page);
    // Without the tab bar, the fallback row marks the current page the same way: stamped once at creation, it kept
    // "Profiles" highlighted on every page.
    for (int i = 0; !st->hNav && i < PAGE_COUNT; ++i) {
        if (!st->hNavBtn[i]) continue;
        SetButtonKind(st->hNavBtn[i], i == page ? theme::ButtonKind::Primary : theme::ButtonKind::Ghost);
        InvalidateRect(st->hNavBtn[i], nullptr, TRUE);
    }
    // THE GPU ASSIGNMENT TAB RE-READS EVERYTHING EACH TIME IT IS ENTERED, before it is shown or
    // laid out, so its first paint already holds this visit's rows. Three steps, in this order:
    //   * StoreUiToProfile - a game typed on the Profiles page is NOT in `work` until this runs,
    //     and the panel excludes the games of the profiles in `work`. It only copies controls into
    //     `work`; it moves no control and shows nothing.
    //   * RefreshCpuTable - cpuSnap is refreshed by the 1 s timer only while the heavy list is on
    //     screen, so a visit from another tab would otherwise list processes that may have exited.
    //   * ActivateGpuPanel - adapters, Windows' preferences, unfinished records, rows.
    // FOCUS IS DELIBERATELY NOT MOVED INTO THE PANEL HERE. Left/Right on the tab bar arrive through
    // this function too, and a panel that took focus would swallow the next arrow key.
    if (page == PAGE_GPU) ActivateGpuPage(st);
    ApplyPageVisibility(st);
    SettingsLayout(st, hwnd);
    RedrawSettings(hwnd);
    // Hiding the focused control leaves the keyboard nowhere to go; hand focus to the bar.
    HWND f = GetFocus();
    if (!f || !IsWindowVisible(f)) SetFocus(st->hNav ? st->hNav : hwnd);
}

void ApplyChanges(SettingsState* st, HWND hwnd) {
    StoreUiToProfile(st);
    StoreGeneralToWork(st);

    // Settings never edits these fields. Preserve their live values so a tray Pause or prompt
    // decline saved while this modeless window is open cannot be erased by its stale snapshot.
    //
    // vcacheOriginalStart JOINED THEM, and it is the one that costs the user something. It is
    // written by an elevated child process and now by the startup warning window too - both
    // outside this window's knowledge - so the snapshot taken when Settings opened must never
    // win over it. It is the only record of the driver's Start value before the app disabled
    // it; a stale -1 written over it leaves the driver disabled with nothing able to restore
    // it. Extracted into a pure helper so the rule is reachable by a test that can FAIL:
    // settings.cpp does not link into the unit-test harness. See settings_merge.h, group Q.
    PreserveFieldsSettingsNeverEdits(*st->out, st->work);

    // Compare caller-folded names against both the open baseline and the edited work copy. The
    // baseline is what keeps a profile deliberately deleted here from being resurrected.
    std::vector<std::wstring> liveProfileKeys;
    std::vector<std::wstring> baselineProfileKeys;
    std::vector<std::wstring> workProfileKeys;
    liveProfileKeys.reserve(st->out->profiles.size());
    baselineProfileKeys.reserve(st->baseline.profiles.size());
    workProfileKeys.reserve(st->work.profiles.size());
    for (size_t i = 0; i < st->out->profiles.size(); ++i)
        liveProfileKeys.push_back(ToLower(st->out->profiles[i].name));
    for (size_t i = 0; i < st->baseline.profiles.size(); ++i)
        baselineProfileKeys.push_back(ToLower(st->baseline.profiles[i].name));
    for (size_t i = 0; i < st->work.profiles.size(); ++i)
        workProfileKeys.push_back(ToLower(st->work.profiles[i].name));

    const std::vector<std::size_t> liveAdditions =
        IndicesAddedBehindTheWindow(liveProfileKeys, baselineProfileKeys, workProfileKeys);
    std::wstring recoveredProfiles;
    for (size_t i = 0; i < liveAdditions.size(); ++i) {
        const Profile& recovered = st->out->profiles[liveAdditions[i]];
        st->work.profiles.push_back(recovered);
        if (!recoveredProfiles.empty()) recoveredProfiles += L", ";
        recoveredProfiles += L"'" + recovered.name + L"'";
    }

    // Name every recovered profile in one record so another behind-window reconciliation is
    // visible in the app log instead of surfacing later as unexplained config churn.
    if (!recoveredProfiles.empty()) {
        LogLine(L"[settings] recovered live profile(s) added while Settings was open: %s",
                recoveredProfiles.c_str());
    }

    *st->out = st->work;
    std::vector<std::wstring> repairs = ValidateAndRepair(*st->out, *st->topo);
    st->work = *st->out;

    if (!repairs.empty()) {
        std::wstring m = L"Some settings were repaired before saving:\r\n\r\n";
        for (size_t i = 0; i < repairs.size(); ++i) m += L"  \x2022 " + repairs[i] + L"\r\n";
        MessageBoxW(hwnd, m.c_str(), L"Game Optimizer", MB_OK | MB_ICONINFORMATION);
    }

    if (st->engine) st->engine->SetConfig(*st->out);

    std::wstring err;
    if (!SaveConfig(GetConfigPath(), *st->out, &err)) {
        std::wstring m = L"The configuration could not be saved.\r\n\r\n" + err;
        MessageBoxW(hwnd, m.c_str(), L"Game Optimizer", MB_OK | MB_ICONWARNING);
    }

    // This also exposes recovered profiles. It retains selProfile unless that index is invalid,
    // so the refresh cannot redirect a subsequent edit to a different profile.
    RefreshProfileList(st);
    LoadProfileToUi(st);
    FillMaskCombo(st->hMapMask, st->work, ComboText(st->hMapMask));
    if (SendMessageW(st->hMapMask, CB_GETCURSEL, 0, 0) == CB_ERR && !st->work.masks.empty())
        SendMessageW(st->hMapMask, CB_SETCURSEL, 0, 0);
    SelectMapMask(st);
    SetWindowTextW(st->hPoll, std::to_wstring(st->work.pollMs).c_str());
    SetChecked(st->hNotify, st->work.notifications);
    SetChecked(st->hStartup, st->work.startWithWindows);
    SetChecked(st->hVCacheWarn, st->work.showVCacheWarning);
    SetChecked(st->hCudaGpu, st->work.setCudaGpu);
    SetChecked(st->hVCacheManage, cd::VCacheStopBoxChecked(ReadServiceStartValue(L"amd3dvcacheSvc")));
    RepaintChrome(hwnd);   // masks may have been repaired, so the stat row may have moved
}

// Clears the search box so a profile that was just created is actually visible in the list
// instead of being filtered out by whatever the user last typed.
void ClearProfileFilter(SettingsState* st) {
    if (st->hSearch && GetWindowTextLengthW(st->hSearch) > 0)
        SetWindowTextW(st->hSearch, L"");
}

// OnAddGame IS GONE, and so is cd::PickGame and the whole picker dialog behind it. It built
// a profile whose `game` came from DISCOVERED titles only, and that dialog had no free-text
// field - so for a game the scan had missed, Cancel was the only way out and NO profile could
// be created for it at all. The operator's workaround was to pick some arbitrary listed game
// and correct the exe here afterwards; one correction was missed, and two enabled profiles
// ended up naming one executable - the conflict IDC_DUP below already refuses to create.
// IDC_ADD plus the Game field's "Browse..." reaches any file on disk and is a strict
// superset of what this did.

void OnProfileButton(SettingsState* st, HWND hwnd, int id) {
    switch (id) {
        case IDC_ADD: {
            std::wstring name = L"New profile";
            if (!PromptName(hwnd, L"Name for the new profile:", name)) return;
            if (name.empty()) return;
            StoreUiToProfile(st);
            Profile p;
            p.name = name;
            // enabled and autoPin are LEFT AT THEIR MODEL DEFAULTS - both on. This used to
            // force enabled=false here, which quietly reversed the default config.h states;
            // see Profile::autoPin for why the operator chose on.
            p.gameMask = st->topo->defaultGameMask;
            p.heavyMask = st->topo->defaultHeavyMask;
            st->work.profiles.push_back(p);
            st->selProfile = static_cast<int>(st->work.profiles.size()) - 1;
            ClearProfileFilter(st);
            RefreshProfileList(st);
            LoadProfileToUi(st);
            break;
        }
        case IDC_DUP: {
            if (st->selProfile < 0) return;
            StoreUiToProfile(st);
            Profile p = st->work.profiles[static_cast<size_t>(st->selProfile)];
            p.name += L" copy";
            // A copy stays DISABLED, unlike a fresh profile: two enabled profiles naming the
            // same game is a conflict the user did not ask for, and only the first would ever
            // match. This is not the "default to enabled" rule being reversed - it is a copy,
            // not a new profile.
            p.enabled = false;
            st->work.profiles.push_back(p);
            st->selProfile = static_cast<int>(st->work.profiles.size()) - 1;
            ClearProfileFilter(st);
            RefreshProfileList(st);
            LoadProfileToUi(st);
            break;
        }
        case IDC_REMOVE: {
            if (st->selProfile < 0) return;
            std::wstring m = L"Remove the profile \"" +
                             st->work.profiles[static_cast<size_t>(st->selProfile)].name +
                             L"\"?";
            if (MessageBoxW(hwnd, m.c_str(), L"Game Optimizer",
                            MB_YESNO | MB_ICONQUESTION) != IDYES) return;
            st->work.profiles.erase(st->work.profiles.begin() + st->selProfile);
            if (st->selProfile >= static_cast<int>(st->work.profiles.size()))
                st->selProfile = static_cast<int>(st->work.profiles.size()) - 1;
            RefreshProfileList(st);
            LoadProfileToUi(st);
            break;
        }
        case IDC_RENAME: {
            if (st->selProfile < 0) return;
            std::wstring name = st->work.profiles[static_cast<size_t>(st->selProfile)].name;
            if (!PromptName(hwnd, L"New name for this profile:", name)) return;
            if (name.empty()) return;
            st->work.profiles[static_cast<size_t>(st->selProfile)].name = name;
            RefreshProfileList(st);
            break;
        }
        default:
            break;
    }
}

void OnResetMask(SettingsState* st, HWND hwnd) {
    std::wstring name = ComboText(st->hMapMask);
    if (name.empty()) return;
    std::vector<Mask> derived = DeriveMasks(*st->topo);
    const Mask* src = nullptr;
    for (size_t i = 0; i < derived.size(); ++i) {
        if (IEquals(derived[i].name, name)) { src = &derived[i]; break; }
    }
    if (!src) {
        MessageBoxW(hwnd,
                    L"This mask is not one of the masks derived for this machine, so there "
                    L"is nothing detected to reset it to.",
                    L"Game Optimizer", MB_OK | MB_ICONINFORMATION);
        return;
    }
    Mask* dst = st->work.FindMask(name);
    if (!dst) return;
    dst->ids = src->ids;
    dst->derived = true;
    SelectMapMask(st);
    RelayoutIfWarningsChanged(st);   // the reset mask may be a profile's game or heavy mask
    RepaintChrome(hwnd);             // and the "In this mask" gauge is drawn from its ids
}

// The mask list changed shape, so every combo that lists masks is rebuilt. The two profile
// combos keep whatever they showed (a profile references a mask by NAME, and the name of
// an existing mask never changes here); the map combo lands on `mapSelect`.
void RefillMaskCombos(SettingsState* st, const std::wstring& mapSelect) {
    // SelectedMaskName, not ComboText: the profile combos' current row may be the "Add mask..."
    // action (this is reached from that very action), and its caption matches no mask, so
    // ComboText would ask for a selection that cannot be satisfied and leave the combo blank.
    // Empty is the honest answer there, and the "Add mask..." caller re-selects explicitly.
    FillMaskCombo(st->hGameMask, st->work, SelectedMaskName(st->hGameMask), true);
    FillMaskCombo(st->hHeavyMask, st->work, SelectedMaskName(st->hHeavyMask), true);
    FillMaskCombo(st->hMapMask, st->work, mapSelect);
    if (SendMessageW(st->hMapMask, CB_GETCURSEL, 0, 0) == CB_ERR && !st->work.masks.empty())
        SendMessageW(st->hMapMask, CB_SETCURSEL, 0, 0);
}

// THE PROMPT-VALIDATE-CREATE SEQUENCE, AND THE ONLY COPY OF IT.
//
// Two things reach this: the Core map page's "Add mask..." BUTTON, and the "Add mask..." ROW
// inside each Profiles-page mask combo. They differ only in which mask is copied and what ends
// up selected where, so those are the caller's business and none of it is repeated here.
//
// A new mask starts as a copy of `copyFrom` (design 5.1 - an empty mask is not a usable start,
// and an empty assignment is how this app CLEARS a mask, see applier.cpp). It is derived ==
// false from birth: it was never derived from anything.
//
// Returns the created mask's name, or an EMPTY STRING when nothing was created - there is no
// mask to copy, the user cancelled the prompt, or the name was refused. The caller must treat
// empty as "restore whatever you had"; no combo is touched here.
std::wstring PromptAndCreateMask(SettingsState* st, HWND hwnd, const std::wstring& copyFrom) {
    const Mask* src = st->work.FindMask(copyFrom);
    if (!src) {
        MessageBoxW(hwnd,
                    L"Choose the mask to copy first. A new mask starts as a copy of the mask "
                    L"being edited.",
                    L"Game Optimizer", MB_OK | MB_ICONINFORMATION);
        return std::wstring();
    }
    std::wstring raw;
    if (!PromptName(hwnd, L"Name for the new mask:", raw)) return std::wstring();

    // std::wstring rather than the const wchar_t* this used to be, because one of the branches
    // below has to SPLICE the shared caption constant into its sentence instead of repeating it
    // as a literal. Empty means "no problem", exactly as nullptr did.
    std::wstring problem;
    switch (ValidateNewMaskName(raw, st->work.masks, DeriveMasks(*st->topo))) {
        case MaskNameProblem::None:
            break;
        case MaskNameProblem::Empty:
            problem = L"The mask name is empty.";
            break;
        case MaskNameProblem::Duplicate:
            problem = L"A mask with that name already exists. Mask names are compared "
                      L"without regard to case.";
            break;
        case MaskNameProblem::ReservedDerivedName:
            // ONE problem code, TWO reasons, so the sentence has to be CHOSEN rather than
            // assumed. ValidateNewMaskName returns this both for the derived vocabulary and for
            // the "Add mask..." caption, and the derived sentence would be simply untrue of the
            // second - it recites a list the typed name is not in, which reads as a bug. The
            // VALIDATOR still owns the decision; this only picks the wording, and it picks it
            // off the same constant the row is built from, so there is nothing here to drift.
            if (IEquals(TrimMaskName(raw), AddMaskEntryCaption())) {
                problem = std::wstring(L"That name belongs to the \"") + AddMaskEntryCaption() +
                          L"\" entry in the mask lists, so a mask cannot be called it. "
                          L"Choose a different name.";
                break;
            }
            // Do NOT recite the refused set item by item. The previous wording listed fewer
            // categories than IsDerivableMaskName actually refuses: it omitted Freq entirely
            // and showed "no SMT" on All alone, when every base has a "no SMT" form. Name the
            // bases, then say the suffix applies to all of them - a short true statement beats
            // a long list that drifts out of date the next time BaseGroups gains a label.
            problem = L"That name is reserved for the masks Game Optimizer detects on its own "
                      L"(All, Cache, Freq, CCD0 and so on, P-cores, E-cores - each of those "
                      L"also has a \"no SMT\" form). Choose a different name.";
            break;
    }
    if (!problem.empty()) {
        MessageBoxW(hwnd, problem.c_str(), L"Game Optimizer", MB_OK | MB_ICONWARNING);
        return std::wstring();
    }

    // Copy the ids BEFORE push_back: `src` points into the vector being grown.
    Mask added{ TrimMaskName(raw), src->ids, false };
    st->work.masks.push_back(added);
    return added.name;
}

// The Core map page's "Add mask..." BUTTON. Copies the mask that page is editing and leaves it
// editing the new one.
void OnAddMask(SettingsState* st, HWND hwnd) {
    const std::wstring added = PromptAndCreateMask(st, hwnd, ComboText(st->hMapMask));
    if (added.empty()) return;
    RefillMaskCombos(st, added);
    SelectMapMask(st);
    RelayoutIfWarningsChanged(st);
    RepaintChrome(hwnd);   // the stat row names and measures the selected mask
}

// Everything a settled selection in either Profiles-page mask combo requires. Factored out so
// the plain CBN_SELCHANGE path and the "Add mask..." row run the SAME code - a parked-mask
// warning that is refreshed on one route and not the other is a wrong answer on screen.
void ProfileMaskSelectionChanged(SettingsState* st, HWND hwnd) {
    RefreshLiveTopology(st);
    // The heavy mask is the mask the Active sentence names.
    const bool autoChanged = RefreshAutoPinStatus(st);
    if (UpdateMaskWarnings(st)) {
        SettingsLayout(st, hwnd);
        RedrawSettings(hwnd);
    } else if (autoChanged) {
        RepaintChrome(hwnd);
    }
}

// The "Add mask..." ROW inside a Profiles-page mask combo was chosen. `combo` is that combo -
// hGameMask or hHeavyMask.
//
// The mask to copy and the selection to fall back to are the same thing: whatever the combo was
// showing before the user started changing it, which is st->maskComboBeforeChange (see the
// field for why it cannot be read from the control at this point).
//
// THE ROW MUST NEVER STILL BE SELECTED WHEN THIS RETURNS. Cancel, an empty name, a duplicate, a
// reserved name and "nothing to copy" all land on the same restore, because in every one of
// them the user has changed nothing and the combo must say so.
void OnProfileMaskAdd(SettingsState* st, HWND hwnd, HWND combo) {
    const std::wstring previous = st->maskComboBeforeChange;
    const std::wstring added = PromptAndCreateMask(st, hwnd, previous);
    const std::wstring want = added.empty() ? previous : added;

    // Both profile combos are refilled either way: on success the list grew, and on failure
    // this one still has to lose the action row's selection. The one the action came from gets
    // `want`; the other keeps what it had.
    FillMaskCombo(st->hGameMask, st->work,
                  combo == st->hGameMask ? want : SelectedMaskName(st->hGameMask), true);
    FillMaskCombo(st->hHeavyMask, st->work,
                  combo == st->hHeavyMask ? want : SelectedMaskName(st->hHeavyMask), true);
    if (!added.empty()) {
        // The map combo lists masks too, so it has to see the new one - but its SELECTION is
        // the Core map's own editing target and this add did not come from there, so it keeps
        // the mask it had.
        FillMaskCombo(st->hMapMask, st->work, ComboText(st->hMapMask));
        if (SendMessageW(st->hMapMask, CB_GETCURSEL, 0, 0) == CB_ERR && !st->work.masks.empty())
            SendMessageW(st->hMapMask, CB_SETCURSEL, 0, 0);
        SelectMapMask(st);   // re-enables "Remove mask" against whatever the map now shows
    }
    // The snapshot is now stale by exactly one selection; make it the selection that stands.
    st->maskComboBeforeChange = want;
    ProfileMaskSelectionChanged(st, hwnd);
    if (!added.empty()) RepaintChrome(hwnd);   // the mask count on the Core map's stat row moved
}

// "Remove mask": only a hand-made mask, and never one a profile still names (design 5.4 -
// those profiles would drop onto a default mask, the exact harm a custom mask avoids).
void OnRemoveMask(SettingsState* st, HWND hwnd) {
    // A mask just picked in the Profiles page's Game/Heavy-mask combo is not in st->work until
    // StoreUiToProfile runs (neither SwitchPage nor CBN_SELCHANGE stores it), so without this
    // the reference check below could say "No profile uses it" for a mask the user can SEE
    // selected. No-op with no profile selected; st->work is the copy Cancel discards anyway.
    StoreUiToProfile(st);

    const std::wstring name = ComboText(st->hMapMask);
    const Mask* m = st->work.FindMask(name);
    if (!CanRemoveMask(m, DeriveMasks(*st->topo))) return;

    const std::vector<std::wstring> refs = ProfilesReferencingMask(st->work, name);
    if (!refs.empty()) {
        std::wstring msg = L"The mask \"" + name + L"\" is still used by ";
        msg += refs.size() == 1 ? L"this profile:\r\n\r\n" : L"these profiles:\r\n\r\n";
        for (const std::wstring& p : refs) msg += L"    " + p + L"\r\n";
        msg += L"\r\nPoint those profiles at another mask first, then remove this one.";
        MessageBoxW(hwnd, msg.c_str(), L"Game Optimizer", MB_OK | MB_ICONWARNING);
        return;
    }

    const std::wstring ask = L"Remove the mask \"" + name + L"\"?\r\n\r\nNo profile uses it. "
                             L"This cannot be undone once the settings are applied.";
    if (MessageBoxW(hwnd, ask.c_str(), L"Game Optimizer",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
        return;
    }

    for (size_t i = 0; i < st->work.masks.size(); ++i) {
        if (IEquals(st->work.masks[i].name, name)) {
            st->work.masks.erase(st->work.masks.begin() + static_cast<ptrdiff_t>(i));
            break;
        }
    }
    RefillMaskCombos(st, st->work.masks.empty() ? std::wstring() : st->work.masks[0].name);
    SelectMapMask(st);
    RelayoutIfWarningsChanged(st);   // a profile combo may now show no selection
    RepaintChrome(hwnd);
}

LRESULT CALLBACK SettingsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SettingsState* st =
        reinterpret_cast<SettingsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            break;
        }
        case WM_CREATE: {
            st = reinterpret_cast<SettingsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            st->dpi = DpiOf(hwnd);
            theme::ApplyDarkFrame(hwnd);
            st->cardBrush = CreateSolidBrush(theme::P().cardBg);
            st->inputBrush = CreateSolidBrush(theme::P().inputBg);

            // Read ONCE, here, and never again: a module's version resource cannot change
            // while the process is alive, and the alternative is a file read on the repaint
            // path. An empty result means the bottom-left label is simply not drawn.
            st->versionText = ReadOwnVersionLabel();

            // The tab bar across the TOP - operator decision, menu on top, no side panel.
            // Same contract as the rail it replaced apart from the notification code, so the
            // page switching below is unchanged.
            st->hNav = CreateWindowExW(
                0, theme::kTabBarClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(IDC_NAV)),
                GetModuleHandleW(nullptr), nullptr);
            if (st->hNav) {
                // ONE LABEL PER PAGE, IN PAGE ORDER, FROM settings_pages.h - the only place a
                // test can see them (AJ38), and the same array the fallback row and the page
                // headings read. Tabs appear in the order they are added.
                //
                // THE LABEL IS "Settings", THE IDENTIFIER IS STILL IDC_NAV_GENERAL, and the
                // split is deliberate. Operator instruction 2026-09-08 renamed the tab (to
                // "Setting"; founder decision 2026-12-06 made it "Settings"); the
                // ids, PAGE_GENERAL and the IDC_NAV range checks below are load-bearing
                // wiring that no user ever reads, and renaming them would touch five call
                // sites to change nothing on screen. Every USER-FACING "General" moved with
                // this one - the fallback button row below, the page's own heading, and the
                // extreme-mode sentence that sends the user there. v0.5.6 made the same split
                // twice more: "CPU Core Map" is still IDC_NAV_COREMAP, and the new
                // "GPU Assignment" tab is IDC_NAV_GPU, inserted before IDC_NAV_GENERAL.
                //
                // [M] v0.5.6, the four labels fit the minimum width with room to spare:
                // Font::UiBody measures 39 + 76 + 88 + 37 px at 96 dpi, so with kTabPadX a side
                // and kTabGap between them the bar needs 372 px plus the Profiles count badge,
                // against 880.
                for (int i = 0; i < PAGE_COUNT; ++i)
                    theme::TabBarAddItem(st->hNav, IDC_NAV_PROFILES + i, kSettingsPageLabels[i]);
                theme::TabBarSetSelected(st->hNav, IDC_NAV_PROFILES);
            } else {
                // Read GetLastError before anything else can overwrite it. Without a
                // switcher three of the four pages would be unreachable, so a plain button
                // row stands in rather than the window losing most of its content.
                const DWORD gle = GetLastError();
                LogLine(L"[settings] the tab bar could not be created "
                        L"(class %s), gle=%lu", theme::kTabBarClass, gle);
                for (int i = 0; i < PAGE_COUNT; ++i) {
                    st->hNavBtn[i] = Mk(hwnd, L"BUTTON", kSettingsPageLabels[i],
                                        BS_OWNERDRAW | WS_TABSTOP, IDC_NAV_PROFILES + i);
                    SetButtonKind(st->hNavBtn[i], i == 0 ? theme::ButtonKind::Primary
                                                         : theme::ButtonKind::Ghost);
                }
            }

            // Every page heading is its tab's label from settings_pages.h, so "matches the tab
            // character for character" (see hGenHdr below) holds by construction.
            st->hProfHdr  = Mk(hwnd, L"STATIC", kSettingsPageLabels[PAGE_PROFILES], SS_LEFT, -1);
            // CREATED HERE, BEFORE THE SEARCH BOX AND THE LIST, BECAUSE CREATION ORDER IS
            // TAB ORDER. This window runs IsDialogMessageW (see RunModalLoop), which walks
            // Z-order, and Z-order is the order controls are created in. The button is drawn
            // in the header row beside the heading, so it is created in the header's place
            // too - left where the bottom row used to hold it, Tab would reach the page's
            // primary action AFTER the list it exists to add to.
            //
            // "Add profile...", not the bare "Add" it carried in the bottom row: beside a
            // heading that already reads "Profiles", a lone "Add" has to be read against the
            // heading to mean anything, and the ellipsis is this app's standing convention
            // for a button that opens a dialog - which this one does (PromptName). The
            // phrase is the operator's own, from the request that removed "Add game...".
            st->hAdd = Mk(hwnd, L"BUTTON", L(LblAddProfile), BS_OWNERDRAW | WS_TABSTOP, IDC_ADD);
            // The search box is a PLAIN edit inside a painted input box: the frame and the
            // magnifier are PaintSettings' (theme::DrawSearchChrome), the placeholder is the
            // EDIT's own (SearchEditProc).
            st->hSearch = Mk(hwnd, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IDC_SEARCH);
            // Should the subclass not install, the system cue banner says the same thing, so the
            // box is never left unlabelled (Council round 3).
            if (st->hSearch &&
                !SetWindowSubclass(st->hSearch, SearchEditProc, kSearchSubclassId, 0))
                SendMessageW(st->hSearch, EM_SETCUEBANNER, FALSE,
                             reinterpret_cast<LPARAM>(kSearchPlaceholder));
            st->hProfList = Mk(hwnd, L"LISTBOX", L"",
                               LBS_NOTIFY | LBS_HASSTRINGS | LBS_OWNERDRAWFIXED |
                                   WS_VSCROLL | WS_TABSTOP,
                               IDC_PROFLIST);
            theme::ApplyDarkScrollbars(st->hProfList);
            st->hDup = Mk(hwnd, L"BUTTON", L(LblDuplicate), BS_OWNERDRAW | WS_TABSTOP, IDC_DUP);
            st->hRem = Mk(hwnd, L"BUTTON", L(LblRemove), BS_OWNERDRAW | WS_TABSTOP, IDC_REMOVE);
            st->hRen = Mk(hwnd, L"BUTTON", L(LblRename), BS_OWNERDRAW | WS_TABSTOP, IDC_RENAME);
            // Primary, because it inherited the header slot the Primary "Add game..." held and
            // creating a profile is this page's one constructive action. Remove stays Danger.
            SetButtonKind(st->hAdd, theme::ButtonKind::Primary);
            SetButtonKind(st->hDup, theme::ButtonKind::Secondary);
            SetButtonKind(st->hRem, theme::ButtonKind::Danger);
            SetButtonKind(st->hRen, theme::ButtonKind::Secondary);

            st->hEditHdr = Mk(hwnd, L"STATIC", L(LblSelectedProfile), SS_LEFT, -1);
            st->hEnabled = Mk(hwnd, L"BUTTON", L(LblProfileEnabled),
                              BS_AUTOCHECKBOX | WS_TABSTOP, IDC_ENABLED);

            st->hGameLbl = Mk(hwnd, L"STATIC", L(LblGameLabel), SS_LEFT, -1);
            st->hGame = Mk(hwnd, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IDC_GAME);
            st->hGamePick = Mk(hwnd, L"BUTTON", L(LblPickRunning),
                               BS_OWNERDRAW | WS_TABSTOP, IDC_GAMEPICK);
            st->hGameBrowse = Mk(hwnd, L"BUTTON", L(LblBrowse),
                                 BS_OWNERDRAW | WS_TABSTOP, IDC_GAMEBROWSE);
            SetButtonKind(st->hGamePick, theme::ButtonKind::Secondary);
            SetButtonKind(st->hGameBrowse, theme::ButtonKind::Secondary);

            st->hGameMaskLbl = Mk(hwnd, L"STATIC", L(LblGameMaskLabel), SS_LEFT, -1);
            st->hGameMask = Mk(hwnd, L"COMBOBOX", L"",
                               CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
                                   WS_VSCROLL | WS_TABSTOP,
                               IDC_GAMEMASK);
            st->hGameMaskWarn = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            if (st->hGameMaskWarn) ShowWindow(st->hGameMaskWarn, SW_HIDE);

            st->hHeavyLbl = Mk(hwnd, L"STATIC", L"Heavy apps and their CPU use:",
                               SS_LEFT, -1);
            // Was a multi-line EDIT of names. It is now an owner-drawn LISTBOX so each row
            // can carry a live CPU meter beside the name - a text box cannot show that.
            // Add / Pick running / Remove keep it every bit as editable as the box was.
            st->hHeavy = Mk(hwnd, L"LISTBOX", L"",
                            LBS_NOTIFY | LBS_HASSTRINGS | LBS_OWNERDRAWFIXED |
                                WS_VSCROLL | WS_TABSTOP,
                            IDC_HEAVY);
            theme::ApplyDarkScrollbars(st->hHeavy);
            st->hHeavyPick = Mk(hwnd, L"BUTTON", L(LblPickRunning),
                                BS_OWNERDRAW | WS_TABSTOP, IDC_HEAVYPICK);
            // "Browse..." rather than the old "Add...", and it now does what the name says:
            // it opens the exe browser. Operator's request. The id is unchanged so nothing
            // that dispatches on it moves.
            st->hHeavyAdd = Mk(hwnd, L"BUTTON", L(LblBrowse),
                               BS_OWNERDRAW | WS_TABSTOP, IDC_HEAVYADD);
            st->hHeavyRem = Mk(hwnd, L"BUTTON", L(LblRemove),
                               BS_OWNERDRAW | WS_TABSTOP, IDC_HEAVYREM);
            SetButtonKind(st->hHeavyPick, theme::ButtonKind::Secondary);
            SetButtonKind(st->hHeavyAdd, theme::ButtonKind::Secondary);
            SetButtonKind(st->hHeavyRem, theme::ButtonKind::Danger);

            st->hHeavyMaskLbl = Mk(hwnd, L"STATIC", L(LblHeavyMaskLabel), SS_LEFT, -1);
            st->hHeavyMask = Mk(hwnd, L"COMBOBOX", L"",
                                CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
                                    WS_VSCROLL | WS_TABSTOP,
                                IDC_HEAVYMASK);
            st->hHeavyMaskWarn = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            if (st->hHeavyMaskWarn) ShowWindow(st->hHeavyMaskWarn, SW_HIDE);

            st->hAutoPin = Mk(hwnd, L"BUTTON", L(LblAutoPinCaption),
                              BS_AUTOCHECKBOX | WS_TABSTOP, IDC_AUTOPIN);
            // THE PARAGRAPH IS NOW A TOOLTIP. It said the same three things it always said -
            // see AutoPinInfoTipText - but it no longer costs the card two permanent lines
            // next to a rule most users set once. The legend for the AUTO tag went with it,
            // which is why the tooltip and not the caption carries the word.
            //
            // SS_NOTIFY IS LOAD-BEARING, not decoration: a plain STATIC answers WM_NCHITTEST
            // with HTTRANSPARENT, the mouse goes to the parent instead, and the tooltip's
            // TTF_SUBCLASS hook never sees a WM_MOUSEMOVE. The tip would simply never appear.
            st->hAutoInfo = Mk(hwnd, L"STATIC", L"",
                               SS_OWNERDRAW | SS_NOTIFY, IDC_AUTOINFO);
            // "Optimize assignment of GPUs" - the operator's own caption, v0.5.6. CREATED HERE,
            // right after the (i), BECAUSE CREATION ORDER IS TAB ORDER and the button now sits on
            // the auto-pin row: created where it used to be, after the extreme-mode controls,
            // Tab would reach it three stops after the controls it sits beside. It switches to
            // the GPU Assignment tab. SECONDARY, not Primary: this card's one primary action is
            // Add profile, and a second accent button in the same card would compete with it.
            st->hIsolateGpu = Mk(hwnd, L"BUTTON", L(LblOpenGpuPanel),
                                 BS_OWNERDRAW | WS_TABSTOP, IDC_ISOLATE_GPU);
            SetButtonKind(st->hIsolateGpu, theme::ButtonKind::Secondary);
            st->hPctLbl = Mk(hwnd, L"STATIC", L(LblPctLabel), SS_LEFT, -1);
            st->hPct = Mk(hwnd, L"EDIT", L"", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                          IDC_PCT);
            // The live status line. Created empty and hidden; RefreshAutoPinStatus fills it
            // in and shows it, on the same beat as everything else on this window.
            st->hAutoStatus = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            if (st->hAutoStatus) ShowWindow(st->hAutoStatus, SW_HIDE);
            // Empty and hidden until RefreshVCacheActiveWarning has read the live state -
            // an empty row takes no height, so a machine with no AMD agent never shows it.
            st->hVCacheActive = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            if (st->hVCacheActive) ShowWindow(st->hVCacheActive, SW_HIDE);

            // ---- EXTREME GAME MODE ------------------------------------------------------
            // OFF unless the user switches it on, per profile, and the wording has to earn
            // that click rather than sell it. Two rules the strings below keep:
            //   * it says what the mode DOES, in the caption, without an adjective.
            //   * it promises NOTHING about frame rate. This project has never measured a
            //     frame rate and no string in it may imply otherwise.
            //
            // THE THIRD RULE WAS DROPPED WITH THE CONTROLS IT DESCRIBED, 2026-09-09. The
            // caption used to point at "Stop AMD's 3D V-Cache optimizer" on the Setting page
            // and a live line underneath used to report the mask's park state. Both are gone
            // on the operator's instruction: the AMD V-Cache warning row a few rows up this
            // same card already names the optimizer and what to do about it, and it is the
            // CAUSE rather than the effect. What was removed is one fact told three times.
            st->hExtreme = Mk(hwnd, L"BUTTON",
                              L(LblExtremeModeCaption),
                              BS_AUTOCHECKBOX | WS_TABSTOP, IDC_EXTREME);
            st->hExtremeInfo = Mk(hwnd, L"STATIC", L"",
                                  SS_OWNERDRAW | SS_NOTIFY, IDC_EXTREMEINFO);
            // Created empty and hidden. RefreshExtremeSweptStatus fills it on the same beat
            // as every other live element here; an empty row takes no height, so a profile
            // without extreme mode never shows it.
            //
            // SS_LEFT AND NOTHING ELSE, AND SS_ENDELLIPSIS IS DELIBERATELY ABSENT.
            // [M] Measured on this row's first build: with SS_ENDELLIPSIS the control stops
            // wrapping and lays the whole sentence out on ONE line, ellipsised - inside a
            // rectangle three lines tall. It was added as a backstop and it defeated the
            // thing it was backing up. The formatter's own character cap
            // (kExtremeListChars) is the guard; this control simply wraps, exactly as
            // hAutoStatus and hVCacheActive beside it do.
            st->hExtremeStatus = Mk(hwnd, L"STATIC", L"", SS_LEFT, IDC_EXTREME_STATUS);
            if (st->hExtremeStatus) ShowWindow(st->hExtremeStatus, SW_HIDE);
            st->hPauseOthers = Mk(hwnd, L"BUTTON", PauseOthersCheckboxText(),
                                  BS_AUTOCHECKBOX | WS_TABSTOP, IDC_PAUSEOTHERS);
            st->hBgPause = Mk(hwnd, L"BUTTON", BgPauseCheckboxText(),
                              BS_AUTOCHECKBOX | WS_TABSTOP, IDC_BGPAUSE);
            st->hBgPauseWarning = Mk(hwnd, L"STATIC", BgPauseWarningText(),
                                     SS_LEFT, IDC_BGPAUSE_WARNING);
            if (st->hBgPauseWarning) ShowWindow(st->hBgPauseWarning, SW_HIDE);

            st->hMapHdr = Mk(hwnd, L"STATIC", kSettingsPageLabels[PAGE_COREMAP], SS_LEFT, -1);
            st->hTopoText = Mk(hwnd, L"STATIC", TopologyBlock(*st->topo).c_str(),
                               SS_LEFT, -1);
            st->hMapMaskLbl = Mk(hwnd, L"STATIC", L(LblEditingMask), SS_LEFT, -1);
            st->hMapMask = Mk(hwnd, L"COMBOBOX", L"",
                              CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS |
                                  WS_VSCROLL | WS_TABSTOP,
                              IDC_MAPMASK);
            st->hMapReset = Mk(hwnd, L"BUTTON", L(LblResetToDetected),
                               BS_OWNERDRAW | WS_TABSTOP, IDC_MAPRESET);
            SetButtonKind(st->hMapReset, theme::ButtonKind::Secondary);
            // The same constant the Profiles page's combo row is built from: the button and the
            // row are the SAME action and must never end up captioned differently.
            st->hMapAdd = Mk(hwnd, L"BUTTON", L(LblAddMask),
                             BS_OWNERDRAW | WS_TABSTOP, IDC_MAPADD);
            SetButtonKind(st->hMapAdd, theme::ButtonKind::Secondary);
            st->hMapRemove = Mk(hwnd, L"BUTTON", L(LblRemoveMask),
                                BS_OWNERDRAW | WS_TABSTOP, IDC_MAPREMOVE);
            SetButtonKind(st->hMapRemove, theme::ButtonKind::Danger);
            EnableWindow(st->hMapRemove, FALSE);   // SelectMapMask enables it per mask
            st->hMap = CreateWindowExW(0, kCoreMapClass, L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                       0, 0, 10, 10, hwnd,
                                       reinterpret_cast<HMENU>(static_cast<UINT_PTR>(IDC_MAP)),
                                       GetModuleHandleW(nullptr), nullptr);
            if (st->hMap) {
                CoreMapSetTopology(st->hMap, st->topo);
                CoreMapSetEditable(st->hMap, true);
            } else {
                // Read GetLastError before anything else can overwrite it. A silent skip here
                // leaves a blank rectangle that reads as a layout bug, and the core map is the
                // only place a user can check or correct the detected topology - so say so on
                // screen as well as in the log.
                const DWORD gle = GetLastError();
                LogLine(L"[settings] the core map control could not be created "
                        L"(class %s), gle=%lu", kCoreMapClass, gle);
                st->hMapFail = Mk(hwnd, L"STATIC",
                                  L(CoreMapCreationFailed),
                                  SS_LEFT, -1);
            }

            // ---- the GPU Assignment tab ------------------------------------------------------
            // CREATED HERE, between the CPU Core Map controls and the Setting controls, because
            // creation order is Tab order and this is the page order. The panel is ONE child
            // window holding the whole tab (gpuwindow.cpp): created HIDDEN, holding controls
            // only, and reading nothing until SwitchPage activates it - so opening Settings costs
            // no GPU enumeration and shows no GPU notice on any other tab.
            st->hGpuHdr = Mk(hwnd, L"STATIC", kSettingsPageLabels[PAGE_GPU], SS_LEFT, -1);
            st->hGpuPanel = CreateGpuPanel(hwnd, IDC_GPU_PANEL);
            if (!st->hGpuPanel) {
                // Read GetLastError before anything else can overwrite it. The tab still exists.
                // A card holding only its heading read as a layout bug with no reason given
                // (Council review, v0.5.6), so the panel's place says why, as hMapFail does above.
                const DWORD gle = GetLastError();
                LogLine(L"[settings] the GPU Assignment panel could not be created, so that tab "
                        L"shows why instead, gle=%lu", gle);
                st->hGpuFail = Mk(hwnd, L"STATIC",
                                  L"The GPU Assignment panel could not be created, so GPU assignments "
                                  L"cannot be seen or changed on this page. Everything else in Settings "
                                  L"still works. See GameOptimizer.log in the config folder.",
                                  SS_LEFT, -1);
            }

            // Matches the tab above character for character, as hProfHdr and hMapHdr do.
            // A heading that still said "General" under a tab that says "Settings" is the
            // same class of defect as a control whose label and action name different
            // objects - the user cannot tell whether they are on the page they clicked.
            st->hGenHdr = Mk(hwnd, L"STATIC", kSettingsPageLabels[PAGE_GENERAL], SS_LEFT, -1);
            st->hStartup = Mk(hwnd, L"BUTTON", L(LblStartWithWindows),
                              BS_AUTOCHECKBOX | WS_TABSTOP, IDC_STARTUP);
            st->hNotify = Mk(hwnd, L"BUTTON", L(LblNotifications),
                             BS_AUTOCHECKBOX | WS_TABSTOP, IDC_NOTIFY);
            // Язык интерфейса: комбобокс с текущим языком; переключение применяется сразу,
            // без перезапуска, и сохраняется в config.ini.
            st->hLanguage = Mk(hwnd, L"STATIC", L(LblLanguage), SS_LEFT, -1);
            st->hLanguageCombo = Mk(hwnd, L"COMBOBOX", L"",
                                    CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP,
                                    IDC_LANGUAGE);
            SendMessageW(st->hLanguageCombo, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(LangName(Lang::English)));
            SendMessageW(st->hLanguageCombo, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(LangName(Lang::Russian)));
            SendMessageW(st->hLanguageCombo, CB_SETCURSEL,
                         static_cast<WPARAM>(CurrentLanguage() == Lang::Russian ? 1 : 0), 0);
            st->hVCacheManage = Mk(
                hwnd, L"BUTTON",
                L"Stop AMD's 3D V-Cache optimizer",
                BS_AUTOCHECKBOX | WS_TABSTOP, IDC_VCACHE_MANAGE);
            // This reverses the startup checkbox without changing whether AMD's optimizer
            // runs. It is an ordinary config preference, committed on OK/Apply below.
            st->hVCacheWarn = Mk(
                hwnd, L"BUTTON",
                L"Show the AMD 3D V-Cache warning at startup",
                BS_AUTOCHECKBOX | WS_TABSTOP, IDC_VCACHE_WARN);
            // v0.5.8. The caption says what it does and nothing else: Windows' per-application GPU
            // preference decides which GPU an application DRAWS on, and NVIDIA keeps which GPU its
            // CUDA work may use in its own settings. With this off, Apply touches only the first and
            // says nothing about the second.
            // 🔴 AND IT SAYS "ALSO SET", NOT "ALWAYS SET", WHICH IS THE TRUTH AFTER FOUNDER DECISION 22
            // (E1): Game Optimizer only sets CUDA through a settings entry it made itself, so a program
            // NVIDIA already keeps its own entry for - Chrome, Edge, Claude - is left to NVIDIA Control
            // Panel. Apply's own question says that in full, where the user is about to act on it.
            // 🔴 IT GATES APPLY'S WRITES ONLY, AND REMOVE'S UNDO IS DELIBERATELY NOT GATED (Council
            // round 1, F7): a switch that can turn a change on but not off is a trap. Remove assignment
            // always puts back what this product wrote, and its own question says so when the box is
            // clear.
            st->hCudaGpu = Mk(
                hwnd, L"BUTTON",
                L"Also set which GPU CUDA uses",
                BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CUDA_GPU);
            // No description STATIC under the stop checkbox - the operator removed the paragraph,
            // and the control went with it so the layout closes up instead of leaving a gap.
            // The restore control is a safety net for users who used the old disable feature.
            // It exists only when vcache_original_start is recorded (>= 0).
            if (cd::ShowVCacheRestoreControl(st->work.vcacheOriginalStart)) {
                st->hVCacheRestore = Mk(
                    hwnd, L"BUTTON",
                    L"Restore AMD's driver startup setting (requires a restart)",
                    BS_PUSHBUTTON | WS_TABSTOP, IDC_VCACHE_RESTORE);
            }
            st->hPollLbl = Mk(hwnd, L"STATIC", L"Poll interval (ms):", SS_LEFT, -1);
            st->hPoll = Mk(hwnd, L"EDIT", L"", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                           IDC_POLL);
            st->hGameModeStatus = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            st->hVCacheStatus = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            st->hVCacheRestoreHint = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            st->hVCacheEffect = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            if (st->hVCacheRestoreHint) ShowWindow(st->hVCacheRestoreHint, SW_HIDE);
            if (st->hVCacheEffect) ShowWindow(st->hVCacheEffect, SW_HIDE);
            st->hBlocked = Mk(hwnd, L"STATIC", L"", SS_LEFT, -1);
            st->hInspect = Mk(hwnd, L"BUTTON", L"Inspect processes...",
                              BS_OWNERDRAW | WS_TABSTOP, IDC_INSPECT);
            SetButtonKind(st->hInspect, theme::ButtonKind::Secondary);
            // The readout card. Its two strings live in irq_policy.h, not here, because the
            // wording gate in the unit suite pins the strings in that file and a sentence
            // written at this call site would sit outside the gate.
            st->hIrqLine = Mk(hwnd, L"STATIC", cd::IrqCardLineText(), SS_LEFT, -1);
            st->hIrqOpen = Mk(hwnd, L"BUTTON", cd::IrqCardButtonCaption(),
                              BS_OWNERDRAW | WS_TABSTOP, IDC_IRQ_OPEN);
            SetButtonKind(st->hIrqOpen, theme::ButtonKind::Secondary);

            // The sponsor strip, directly above the footer on every page. It owns its own
            // painting, its own hit test and its own URLs - this window neither handles its
            // clicks nor knows where it points.
            //
            // Created HIDDEN. The strip is normally rendered by a WebView2 showing the
            // plugin's own markup (below), and this control is the fallback that appears the
            // moment that cannot be had. Showing it first and swapping later would flash;
            // showing it only on failure costs nothing, because the failure is usually
            // synchronous - no loader DLL, no runtime - and the band is empty for a couple of
            // hundred milliseconds at worst when it is not.
            st->hSponsor = CreateWindowExW(
                0, kSponsorClass, L"", WS_CHILD, 0, 0, 10, 10, hwnd,
                nullptr, GetModuleHandleW(nullptr), nullptr);
            if (st->hSponsor) {
                const SIZE sz = SponsorMeasure(st->dpi);
                st->sponsorW = sz.cx > 0 ? static_cast<int>(sz.cx) : 0;
                st->sponsorH = sz.cy > 0 ? static_cast<int>(sz.cy) : 0;
                // A measure of zero would reserve a band nothing can be seen in, so the strip
                // is dropped rather than laid out at a size it did not ask for.
                if (st->sponsorH <= 0) {
                    DestroyWindow(st->hSponsor);
                    st->hSponsor = nullptr;
                    st->sponsorW = st->sponsorH = 0;
                }
            } else {
                // Read GetLastError before anything else can overwrite it. The strip is
                // decoration plus three links; losing it must not cost the window a band of
                // dead space, so sponsorH stays 0 and the layout collapses the band.
                const DWORD gle = GetLastError();
                LogLine(L"[settings] the sponsor strip could not be created "
                        L"(class %s), gle=%lu", kSponsorClass, gle);
            }

            // The WebView2 rendering of the same strip, from the plugin's own HTML and CSS.
            // It is attempted ONLY here, when the Settings window is built - never on the
            // startup path, and never while the app is sitting in the tray - and it is torn
            // down again in WM_DESTROY.
            //
            // A null return is a synchronous refusal: no loader DLL, no runtime, no host
            // window. Non-null means creation is in flight and SponsorWebReady below gets the
            // verdict. EITHER WAY the GDI control is what the user ends up looking at when
            // this does not work, which is why it was created above and not conditionally.
            //
            // It is attempted even when the GDI control above could NOT be created. The two
            // are independent renderings and either can fail on its own; gating the web panel
            // on the fallback's success would throw away the good one because the spare was
            // missing. If both fail the band collapses to nothing, which is the honest result.
            {
                RECT wr;
                SetRect(&wr, 0, 0, 10, 10);   // real bounds arrive with the first layout
                st->web = WebSponsorCreate(hwnd, wr, &SponsorWebReady, hwnd);
                if (st->web == nullptr) {
                    if (st->hSponsor != nullptr) ShowWindow(st->hSponsor, SW_SHOWNA);
                } else {
                    // Creation is asynchronous and can take a long time when it is going to
                    // fail. See kSponsorFallbackTimer: this is what guarantees the band is
                    // never empty, whatever the runtime decides to do.
                    SetTimer(hwnd, kSponsorFallbackTimer, kSponsorFallbackMs, nullptr);
                }
            }

            // BS_OWNERDRAW and BS_DEFPUSHBUTTON share the low style nibble, so OK cannot be
            // both. Enter still reaches IDOK: IsDialogMessageW falls back to IDOK when the
            // window reports no default id, which is exactly this case.
            st->hOk = Mk(hwnd, L"BUTTON", L"OK", BS_OWNERDRAW | WS_TABSTOP, IDOK);
            st->hCancel = Mk(hwnd, L"BUTTON", L"Cancel", BS_OWNERDRAW | WS_TABSTOP,
                             IDCANCEL);
            st->hApply = Mk(hwnd, L"BUTTON", L"Apply", BS_OWNERDRAW | WS_TABSTOP, IDC_APPLY);
            SetButtonKind(st->hOk, theme::ButtonKind::Primary);
            SetButtonKind(st->hCancel, theme::ButtonKind::Secondary);
            SetButtonKind(st->hApply, theme::ButtonKind::Secondary);

            ApplySettingsFonts(st, hwnd);
            // AFTER the controls exist and BEFORE the first layout: TTF_IDISHWND tools are
            // keyed on the icon HWNDs, so this cannot run any earlier.
            CreateInfoTips(st, hwnd);
            {
                // UseClassicChrome stays: it keeps the control off the themed hot-track path
                // so it stops asking to repaint on every mouse move. The pixels themselves
                // are now ours - see CheckBoxProc for why this is a subclass and not
                // BS_OWNERDRAW, which would destroy BM_GETCHECK on these controls.
                HWND checks[] = { st->hEnabled, st->hAutoPin, st->hExtreme, st->hPauseOthers,
                                  st->hBgPause,
                                  st->hStartup, st->hNotify, st->hVCacheManage,
                                  st->hVCacheWarn, st->hCudaGpu };
                for (HWND h : checks) {
                    UseClassicChrome(h);
                    if (h) SetWindowSubclass(h, CheckBoxProc, kCheckSubclassId, 0);
                }
                // Every CBS_DROPDOWNLIST combo paints itself on the card it sits on, and its
                // drop-down list gets the dark scrollbar (InstallComboChrome does both).
                HWND combos[] = { st->hGameMask, st->hHeavyMask, st->hMapMask,
                                  st->hLanguageCombo };
                for (HWND c : combos) theme::InstallComboChrome(c, theme::P().cardBg);
            }

            SetChecked(st->hStartup, st->work.startWithWindows);
            SetChecked(st->hNotify, st->work.notifications);
            SetChecked(st->hVCacheWarn, st->work.showVCacheWarning);
            SetChecked(st->hCudaGpu, st->work.setCudaGpu);
            SetChecked(st->hVCacheManage, cd::VCacheStopBoxChecked(ReadServiceStartValue(L"amd3dvcacheSvc")));
            SetWindowTextW(st->hPoll, std::to_wstring(st->work.pollMs).c_str());

            FillMaskCombo(st->hMapMask, st->work,
                          st->topo->defaultGameMask);
            if (SendMessageW(st->hMapMask, CB_GETCURSEL, 0, 0) == CB_ERR &&
                !st->work.masks.empty())
                SendMessageW(st->hMapMask, CB_SETCURSEL, 0, 0);

            RefreshProfileList(st);
            RefreshLiveTopology(st);   // before the first warning pass, or it has no data
            // LoadProfileToUi -> SetHeavyItems needs process presence before it builds the
            // rows; sampling afterwards made the first ordering pass see everything inactive.
            // The first snapshot has no predecessor, so every percentage in it is 0. The
            // meters fill in on the next timer tick; they never show a made-up figure.
            RefreshCpuTable(st);
            LoadProfileToUi(st);
            SelectMapMask(st);
            RefreshBlockedLine(st);
            UpdateEnvironmentSection(st);
            UpdateMaskWarnings(st);
            // st->env was probed in ShowSettings, so this has live state to read on the very
            // first layout - the row must not appear one second late, on the first tick.
            RefreshVCacheActiveWarning(st);
            // BEFORE the two sentences below, which describe whichever profile is selected:
            // opening Settings while a game is running should show THAT game's panel, and
            // the follow rule is what puts it there. Nothing is suppressing it yet - no
            // control has focus, no modal is up, the operator has chosen nothing - so this is
            // the one call that is expected to move the selection on the very first paint.
            RefreshGoverningProfile(st, hwnd);
            RefreshAutoPinStatus(st);
            SyncAutoPinRows(st);
            RefreshExtremeSweptStatus(st);
            ApplyPageVisibility(st);
            SettingsLayout(st, hwnd);
            SetTimer(hwnd, kStatusTimer, 1000, nullptr);
            return 0;
        }
        case WM_ENABLE:
            // Settings opens BEFORE the modal startup warning. That warning can save the
            // suppression while this window is disabled, so refresh the preference as the
            // owner is re-enabled; otherwise the next Apply would undo it from this stale
            // snapshot. Compare live to work first, so a modal closing with the preference
            // unchanged does not touch the checkbox at all. It compares, it does not arbitrate:
            // when the two genuinely disagree, live wins and an unsaved checkbox edit made
            // while this window was disabled is overwritten. That is the documented behaviour,
            // not a guarantee that such an edit is preserved.
            if (wp && st && st->out &&
                st->work.showVCacheWarning != st->out->showVCacheWarning) {
                st->work.showVCacheWarning = st->out->showVCacheWarning;
                SetChecked(st->hVCacheWarn, st->work.showVCacheWarning);
            }
            return 0;
        case WM_ACTIVATE:
            // Another window (usually the game) is in front: the sponsor strip stands still.
            if (st != nullptr) WebSponsorSetStill(st->web, LOWORD(wp) == WA_INACTIVE);
            break;
        case WM_SIZE:
            // The class deliberately has no CS_HREDRAW/CS_VREDRAW, so a resize only
            // invalidates the newly exposed strip. Every child just moved, so the repaint
            // has to be asked for explicitly here.
            if (st) {
                SettingsLayout(st, hwnd);
                RedrawSettings(hwnd);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            // The pages no longer scroll, so the window has to stay large enough to show
            // one. Below this the Profiles page - the tallest, and taller still while a
            // parked warning is up - would clip its last row.
            //
            // BOTH FIGURES GREW THIS ROUND. Width, because the Profiles page is now two
            // columns and the narrower of them still has to hold a combo and two buttons.
            // Height, because the tab bar takes a strip off the top and the auto-pin rule
            // moved onto that page from a page of its own.
            //
            // AND IT GREW AGAIN THIS ROUND, TWICE. The auto-pin card carries a status row it
            // did not have, and the sponsor strip takes a band above the footer - so the
            // minimum has to cover both or the strip collides with the page content or the
            // footer.
            //
            // THE PANEL'S CONTRIBUTION IS ITS OWN NATURAL SIZE, never a constant: needH is
            // the page's own requirement PLUS whatever SponsorBandSize reports plus the one
            // gap between them. It calls the SAME function LayoutPage does, so the minimum
            // and the layout cannot drift apart - and when the panel shrinks, or is replaced
            // by the much shorter GDI row, this minimum shrinks by exactly the same number of
            // pixels instead of leaving a band of dead space above the footer.
            //
            // AND IT SHRANK AGAIN ON 2026-08-29. The panel was re-grouped from the plugin's
            // 261px VERTICAL STACK into a single row, so this minimum dropped by ~111px. needH
            // adds only the panel's HEIGHT; the minimum WIDTH is argued separately below.
            MINMAXINFO* mm = reinterpret_cast<MINMAXINFO*>(lp);
            if (!mm) break;
            const int dpi = st ? st->dpi : DpiOf(hwnd);
            // 660 + the status row (Dp 34) + its gap (kGapTight, Dp 6). That
            // existing floor already budgets the old worst case: two Dp(36)
            // warning rows. Wrapped warnings can be taller, so add only the
            // measured excess over that legacy card at the minimum client width.
            const int minClientW = theme::Dp(880, dpi);
            const ProfileColumns minColumns = MeasureProfileColumns(minClientW, dpi);
            HDC measureDc = st ? GetDC(hwnd) : nullptr;
            const WarningLayout warning =
                MeasureWarningLayout(st, measureDc, minColumns.rightW, dpi);
            const int legacyWarningCardH =
                2 * theme::Dp(theme::metric::kCardPad, dpi) + 2 * theme::Dp(36, dpi) +
                theme::Dp(theme::metric::kGapTight, dpi);
            int needH = theme::Dp(700, dpi);
            if (warning.cardH > legacyWarningCardH)
                needH += warning.cardH - legacyWarningCardH;
            // Reserve the pause checkbox and its full warning before the first layout exists;
            // once controls exist, measure the same wrapped text used by LayoutPage.
            const int pauseTextW =
                minColumns.rightW - 2 * theme::Dp(theme::metric::kCardPad, dpi) -
                theme::Dp(18, dpi);
            const int pauseWarningH =
                st && st->hBgPauseWarning && measureDc
                    ? MeasureWrappedStaticHeight(st->hBgPauseWarning, measureDc,
                                                 pauseTextW, dpi, false)
                    : theme::Dp(96, dpi);
            needH += theme::Dp(theme::metric::kGapTight, dpi) +
                     theme::Dp(theme::metric::kButtonH, dpi) +
                     theme::Dp(theme::metric::kGapTight, dpi) +
                     theme::Dp(theme::metric::kButtonH, dpi) +
                     theme::Dp(theme::metric::kGapTight, dpi) + pauseWarningH;
            // THE AMD V-CACHE ROW, AND THIS IS ONE OF THE TWO PLACES THAT HAD TO LEARN IT.
            // The other is ShowSettings' wantH; forgetting that one is the defect this
            // project has already shipped once, so both were changed in the same edit and
            // by the same expression.
            //
            // RESERVED UNCONDITIONALLY EVEN THOUGH THE LAYOUT ONLY SPENDS IT WHEN THE ROW IS
            // UP, and that is the safe direction rather than an inconsistency: this is a
            // floor for RESIZING, so it has to hold for the state the window may be dragged
            // into, which is the state where the row is showing. A minimum that shrank when
            // the agent stopped would let the user drag the window to a height that clips the
            // moment the agent comes back - and the agent coming back is the whole point.
            //
            // [M] The arithmetic at 96 dpi and the minimum window size, continuing the block
            // in SettingsLayout: the right-hand card had 736 px to fill and the worst case
            // spent 702 of them, leaving 34. This row costs kGapTight + Dp(34) = 40, which is
            // 6 more than that slack - so without this line the card would overrun the
            // sponsor band by 6 px whenever the row was up. With it the card has 776 px, the
            // worst case spends 742, and THE SLACK IS 34 PX AGAIN - unchanged, deliberately.
            needH += theme::Dp(theme::metric::kGapTight, dpi) + theme::Dp(34, dpi);
            // 🔴 RE-EXAMINED 2026-09-09 AND DELIBERATELY NOT REDUCED. The Profiles page lost
            // 134 device px that day - two explanatory paragraphs became hover text on an (i)
            // and the extreme-mode live parked line was deleted - and the standing rule that
            // "both sizers must learn a content change" was applied by CHECKING both rather
            // than by editing both. It is a floor, so the hazard it guards is a window too
            // SHORT, and content shrinking cannot cause that.
            //
            // [M] It must not shrink either, because THE PROFILES PAGE IS NO LONGER THE
            // TALLEST PAGE. At 96 dpi and this minimum client width the Setting page's four
            // cards need about 750 px of content (198 + 232 + 152 + 132, with their kGap
            // separators) against the Profiles page's new 620, and the figure this function
            // returns clears the Setting page by only about 14 px. Handing the Profiles
            // page's 134 px back to the user would clip the interrupt card's button behind
            // the sponsor band: the defect of 2026-09-08 reintroduced from the other side.
            // The base Dp(700) below is now the SETTING page's floor, not this page's.
            // THE INTERRUPT READOUT CARD IS NEW ON THE GENERAL PAGE, so this floor - chosen
            // when the Profiles page was the tallest - has to grow by exactly what that card
            // takes. Measured against the control's own font at the minimum client width, the
            // same way the warning card above is, rather than reserved as a line count.
            {
                const int irqTextW =
                    minClientW - 2 * theme::Dp(theme::metric::kGap, dpi) -
                    2 * theme::Dp(theme::metric::kCardPad, dpi);
                const int irqCardH =
                    2 * theme::Dp(theme::metric::kCardPad, dpi) + theme::Dp(22, dpi) +
                    2 * theme::Dp(theme::metric::kGapTight, dpi) +
                    MeasureWrappedStaticHeight(st ? st->hIrqLine : nullptr, measureDc,
                                               irqTextW, dpi) +
                    theme::Dp(theme::metric::kButtonH, dpi);
                needH += irqCardH + theme::Dp(theme::metric::kGap, dpi);
            }
            // RELEASED HERE AND NOT EARLIER: both measurements above need it, and one of them
            // was added after the release used to sit. A measurement against a released DC
            // silently returns the floor rather than the height the text wants.
            if (measureDc) ReleaseDC(hwnd, measureDc);
            {
                const SIZE band = SponsorBandSize(st, dpi);
                if (band.cx > 0 && band.cy > 0)
                    needH += static_cast<int>(band.cy) + theme::Dp(theme::metric::kGap, dpi);
            }
            // THE MINIMUM WIDTH IS Dp(880), AND WHAT IT IS FOR HAS CHANGED. It used to be a
            // robustness choice with no clipping argument behind it, because the panel was a
            // fixed 831 CSS px card that could not be too wide for a window this size. THE PANEL
            // NOW FILLS THE WINDOW, so the question is the mirror image - is this minimum WIDE
            // ENOUGH for the panel? - and it is a hard requirement rather than a preference.
            //
            // The panel is one row of three groups spread with `justify-content: space-between`,
            // and it has a FLOOR: kSponsorCssMinWidth, the narrowest host at which the three
            // groups still fit. Below it the row overflows its end edge and
            // `.shell { overflow: hidden }` cuts the GOAT Cam plate and its App Store QR off,
            // silently, with no error anywhere.
            //
            // RE-DERIVED 2026-10-25 for the GOAT Cam strip, and the numbers are measured, not
            // reasoned about:
            //
            //   [M] kSponsorCssMinWidth = 848 (src\sponsor_html.h). tools\measure-panel.py
            //       renders the shipped page and sweeps the host width 1000px down to 640px in
            //       1px steps: the first break is at 847 (group-past-row), so the floor is 848.
            //       The generator's own --measure pass reports 847.41 intrinsic width from
            //       `width:max-content` - two independent routes, one answer.
            //   [M] It fits ONLY because Ko-fi and Star are drawn at 80% (the generator's
            //       BTN_ZOOM): at full size the master's own measurement of this row is 916.84,
            //       61 CSS px past what this minimum offers. The GOAT Cam banner itself is the
            //       master's goat--strip, unchanged in width.
            //   [M] The panel gets cw - 2 * theme::metric::kGap, so at this minimum it has
            //       880 - 2 * 12 = 856 CSS px. 848 fits with 8 to spare.
            //   [M] 856 is the CSS-px answer and not the guard: the three MulDiv calls round
            //       independently, so the largest floor that is safe at EVERY integer dpi from
            //       96 to 480 (custom scaling runs 100%..500%) is 855. 848 is inside it.
            //   [M] Sweeping every one of those 385 DPI values, the worst margin is 8 DEVICE px,
            //       at dpi 96; it GROWS with DPI (10 at 125%, 12 at 150%, 14 at 175%) because
            //       8 CSS px scale up while the rounding error stays at most 1px. The thin case
            //       is 100% and even there nothing rounds it away.
            //
            // COULD IT BE SMALLER? Yes: Dp(873) is the smallest minimum at which an 848px floor
            // is safe at every DPI. It is not taken. 880 costs 7 CSS px against 873, and buys:
            //   * headroom for the panel's floor to move. The floor is a MEASUREMENT of three
            //     groups' intrinsic widths and two gaps; a font-metric change moves it, and at
            //     873 the margin is zero, so the next re-measure would fail the generator's guard
            //     rather than absorb it.
            //   * defence in depth. What refuses an over-budget panel is a Python script's
            //     guard; a regression there is silent in a way this constant is not.
            //   * it is already the shipped minimum, so keeping it changes nothing for anyone.
            //
            // Not more than 880: at 150% scaling Dp(880) is 1320 device px and still fits a
            // 1366-wide screen with 30px spare. Dp(900) leaves exactly ZERO there; Dp(920)
            // does not fit at all - which is also why the full-size GOAT Cam row (it would need
            // about Dp(941)) was fitted by shrinking the buttons rather than by raising this.
            //
            // MIN_CLIENT_CSS_W in tools\gen-sponsor-html.py AND in tools\measure-panel.py is
            // this same 880. All three have to move together or the guard is measuring a window
            // that does not exist.
            RECT need = { 0, 0, minClientW, needH };
            AdjustWindowRectEx(&need, WS_OVERLAPPEDWINDOW, FALSE, 0);
            mm->ptMinTrackSize.x = need.right - need.left;
            mm->ptMinTrackSize.y = need.bottom - need.top;
            return 0;
        }
        case WM_ERASEBKGND: {
            RECT rc;
            GetClientRect(hwnd, &rc);
            theme::FillBackground(reinterpret_cast<HDC>(wp), rc);
            return 1;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            if (dc && st) PaintSettings(st, hwnd, dc);
            EndPaint(hwnd, &ps);
            // Nothing is drawn after EndPaint: the combos paint themselves
            // (theme::InstallComboChrome) and the search box is a painted input box.
            return 0;
        }
        case WM_LBUTTONDOWN:
            // A click on an input box's painted margin focuses its EDIT (FocusInputBoxAt).
            if (st && (FocusInputBoxAt(st->hSearch, st->searchBox, lp) ||
                       FocusInputBoxAt(st->hGame, st->gameBox, lp) ||
                       FocusInputBoxAt(st->hPct, st->pctBox, lp) ||
                       FocusInputBoxAt(st->hPoll, st->pollBox, lp)))
                return 0;
            break;
        case WM_MEASUREITEM: {
            MEASUREITEMSTRUCT* mi = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            if (!mi || !st) break;
            if (mi->CtlType == ODT_LISTBOX || mi->CtlType == ODT_COMBOBOX) {
                // The heavy list carries a meter as well as a name, so it gets a slightly
                // taller row; everything else stays on the standard one.
                const int h = (mi->CtlType == ODT_LISTBOX &&
                               mi->CtlID == static_cast<UINT>(IDC_HEAVY))
                                  ? theme::Dp(28, st->dpi)
                                  : theme::Dp(theme::metric::kRowH, st->dpi);
                mi->itemHeight = static_cast<UINT>(h);
                return TRUE;
            }
            break;
        }
        case WM_DRAWITEM: {
            const DRAWITEMSTRUCT* di = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
            if (!di || !st) break;
            if (di->CtlType == ODT_BUTTON)
                return theme::DrawButton(di, ButtonKindOf(di->hwndItem), st->dpi);
            if (di->CtlType == ODT_COMBOBOX)
                return theme::DrawComboBox(di, st->dpi);
            if (di->CtlType == ODT_LISTBOX) {
                // Two lists carry more than a string and draw themselves; the generic helper
                // still handles any other.
                if (di->hwndItem == st->hProfList) return DrawProfileItem(st, di);
                if (di->hwndItem == st->hHeavy)    return DrawHeavyItem(st, di);
                return theme::DrawListBoxItem(di, st->dpi);
            }
            // The only SS_OWNERDRAW statics in this window are the two (i) icons. Matched on
            // HWND rather than on control id: an id is a number two controls could one day
            // share, an HWND cannot be.
            if (di->CtlType == ODT_STATIC &&
                (di->hwndItem == st->hAutoInfo || di->hwndItem == st->hExtremeInfo)) {
                DrawInfoIcon(st, di);
                return TRUE;
            }
            break;
        }
        case WM_TIMER:
            if (st && wp == kSponsorFallbackTimer) {
                KillTimer(hwnd, kSponsorFallbackTimer);
                // The web strip has not reported in. Whether it eventually succeeds or fails,
                // the band gets a strip NOW; SponsorWebReady hides this one again if the
                // page does turn up.
                if (!st->webShowing && st->hSponsor != nullptr) {
                    // Size the band for the control that is about to be on screen. The two
                    // renderings are different shapes: the same 76px band, but the web panel
                    // fills the content row while the GDI strip has its own natural width and
                    // sits right-anchored, so the band has to be the GDI strip's.
                    st->webLate = true;
                    ShowWindow(st->hSponsor, SW_SHOWNA);
                    SettingsLayout(st, hwnd);
                    InvalidateRect(hwnd, nullptr, TRUE);
                }
                return 0;
            }
            if (st && wp == kStatusTimer) {
                // WM_ACTIVATE above is the quick path. This one settles what it cannot: a window
                // opened behind another program, or a message that never came.
                WebSponsorSetStill(st->web,
                                   GetAncestor(GetForegroundWindow(), GA_ROOT) != hwnd);
                bool relayout = RefreshBlockedLine(st);
                // Query-only live refresh: one Game Mode registry value and exactly the two
                // named AMD components. CPU brand/elevation stay on the full one-time probe;
                // no service enumeration and no second timer are introduced.
                RefreshEnvironmentStatus(st->env);
                if (UpdateEnvironmentSection(st)) relayout = true;
                // Parked state moves under load, so the warnings are re-checked on the same
                // beat as the core map's own parked refresh rather than only at selection.
                RefreshLiveTopology(st);
                if (UpdateMaskWarnings(st)) relayout = true;
                // AFTER RefreshEnvironmentStatus above, which is what re-reads the agent
                // process. A relayout, never a repaint: the row takes no height when it has
                // nothing to say, so its arrival and departure move the rows under it.
                if (RefreshVCacheActiveWarning(st)) relayout = true;
                // BEFORE the status sentence, which reports the count this sets. Same timer,
                // no second one: see kAutoRowsShown for what this costs and why it is not
                // behind the visibility guard the CPU sampling is - it opens no process and
                // enumerates nothing, so gating it would save nothing and let the rows go
                // stale for a second every time the page came back.
                // FIRST, because everything below describes the SELECTED profile and the
                // follow may change which one that is. Running it after would leave the
                // sentences and the readback rows describing the profile that was on screen a
                // moment ago, for a whole second - the same wrong-answer-for-a-beat this
                // window already refuses elsewhere (see LoadProfileToUi's stage clear).
                if (RefreshGoverningProfile(st, hwnd)) relayout = true;
                bool autoRowsMoved = SyncAutoPinRows(st);
                // AFTER SyncAutoPinRows, which is what refreshes the counts this reads. A
                // relayout rather than a repaint: the row takes no height when the sweep has
                // nothing to say, so its arrival and departure move the card under it.
                if (RefreshExtremeSweptStatus(st)) relayout = true;
                // The auto-pin state is live: the game starts, the user alt-tabs, another
                // profile takes over. The sentence and the dot both move with it, and so does
                // the meters' colour ramp - which is why the heavy list is invalidated below
                // whenever this reports a change, not only when a percentage moved.
                bool autoChanged = RefreshAutoPinStatus(st);
                if (autoRowsMoved) autoChanged = true;
                if (st->hMap) CoreMapRefreshParked(st->hMap);
                // The heavy-apps meters live on this same beat. Sampled only while their list
                // is actually on screen - a hidden page has nothing to show and the snapshot
                // is not free.
                if (st->hHeavy && IsWindowVisible(st->hHeavy)) {
                    RefreshCpuTable(st);
                    // Same beat, same snapshot, and behind the same visibility guard: no
                    // process is opened for a row that is not on screen. See
                    // RefreshCpuSetStages for the measured cost of one readback.
                    if (RefreshCpuSetStages(st)) autoChanged = true;
                    InvalidateRect(st->hHeavy, nullptr, TRUE);
                } else if (autoChanged && st->hHeavy) {
                    InvalidateRect(st->hHeavy, nullptr, TRUE);
                }
                if (relayout) {
                    SettingsLayout(st, hwnd);
                    RedrawSettings(hwnd);
                } else if (autoChanged) {
                    // The status dot and the target's "Now:" label are both drawn by the
                    // PARENT, so a state change with no layout change still needs the
                    // parent's chrome repainted.
                    RepaintChrome(hwnd);
                }
            }
            return 0;
        // Standard controls do not go dark on their own. WM_CTLCOLOR* is the documented
        // route for the ones that are not owner-drawn: STATIC, EDIT, LISTBOX and the
        // checkboxes' background.
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wp);
            HWND ctl = reinterpret_cast<HWND>(lp);
            HBRUSH b = theme::OnCtlColor(msg, dc, ctl);
            if (!st) {
                if (b) return reinterpret_cast<LRESULT>(b);
                break;
            }
            const theme::Palette& pal = theme::P();
            // A DISABLED EDIT asks WM_CTLCOLORSTATIC, not WM_CTLCOLOREDIT. The three EDITs below
            // (the search box is the fourth painted input box, but it is never disabled)
            // sit inside an inputBg box rather than on the card, so a
            // disabled one erases to inputBg - a cardBg patch inside the box would show - and
            // its text takes textDim, this app's disabled colour (review W2-S, 2026-12-06).
            if (msg == WM_CTLCOLORSTATIC && st->inputBrush &&
                (ctl == st->hGame || ctl == st->hPct || ctl == st->hPoll)) {
                SetBkColor(dc, pal.inputBg);
                SetTextColor(dc, pal.textDim);
                return reinterpret_cast<LRESULT>(st->inputBrush);
            }
            if (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) {
                // Every static and checkbox in this window sits ON a card, so it must erase
                // to cardBg whichever surface the generic helper assumed. A hollow brush
                // would show the card through but stop the control erasing at all, and the
                // blocked line rewrites itself once a second - that smears.
                if (st->cardBrush) {
                    SetBkColor(dc, pal.cardBg);
                    b = st->cardBrush;
                }
                COLORREF fg = pal.textSecondary;
                // hGpuHdr is here AND in ApplySettingsFonts' heads[]: a heading missing from this
                // list renders in textSecondary, dimmer than every other page heading.
                if (msg == WM_CTLCOLORBTN || ctl == st->hProfHdr || ctl == st->hEditHdr ||
                    ctl == st->hMapHdr || ctl == st->hGpuHdr || ctl == st->hGenHdr) {
                    fg = pal.textPrimary;
                } else if (ctl == st->hGameMaskWarn || ctl == st->hHeavyMaskWarn ||
                           ctl == st->hVCacheActive || ctl == st->hBgPauseWarning ||
                           ctl == st->hMapFail || ctl == st->hGpuFail) {
                    // The SAME pal.warn the parked-mask rows use. This row only exists when
                    // it has something to warn about, so unlike hAutoStatus it has no quiet
                    // state to colour differently.
                    fg = pal.warn;
                } else if (ctl == st->hAutoStatus) {
                    // The DOT carries the state; the sentence stays readable prose. It dims
                    // in AutoPinState::Off, which is both "the box is unticked" and "extreme
                    // game mode has superseded this rule" - the whole group greys together
                    // in the second case and this line is part of the group.
                    fg = (st->autoState == AutoPinState::Off) ? pal.textDim
                                                              : pal.textSecondary;
                } else if (ctl == st->hExtremeStatus) {
                    // textSecondary (5.91:1 on this ground), never textDim (3.26:1, below
                    // WCAG AA and this app's DISABLED colour). The whole point of this line
                    // is that the operator can READ which apps moved - see the version-label
                    // note in PaintSettings for the measurement that made that a rule here.
                    fg = pal.textSecondary;
                } else if (ctl == st->hVCacheRestoreHint || ctl == st->hVCacheEffect) {
                    fg = pal.textDim;
                } else if (IsAutoPinLabel(st, ctl) && AutoPinLabelsAreDim(st)) {
                    // This caption stays ENABLED on purpose - see SyncAutoPinEnable - so the
                    // "off" state has to be carried by the colour rather than by the control's
                    // own disabled painting, which embosses. AutoPinLabelsAreDim covers both
                    // ways the rule goes quiet: the box unticked, and extreme game mode on.
                    fg = pal.textDim;
                }
                SetTextColor(dc, fg);
            } else if (!b) {
                SetBkColor(dc, pal.inputBg);
                SetTextColor(dc, pal.textPrimary);
                b = st->inputBrush;
            }
            if (b) return reinterpret_cast<LRESULT>(b);
            break;
        }
        case WM_DPICHANGED: {
            if (!st) break;
            st->dpi = static_cast<int>(HIWORD(wp));
            // theme::GetFont caches per (font, dpi) and owns every handle, so the previous
            // set is not deleted here - doing so would free a handle other windows still use.
            ApplySettingsFonts(st, hwnd);
            // The strip's natural size is DPI-dependent, so the cached measure is stale now.
            if (st->hSponsor) {
                const SIZE sz = SponsorMeasure(st->dpi);
                st->sponsorW = sz.cx > 0 ? static_cast<int>(sz.cx) : 0;
                st->sponsorH = sz.cy > 0 ? static_cast<int>(sz.cy) : 0;
            }
            const RECT* nr = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd, nullptr, nr->left, nr->top, nr->right - nr->left,
                         nr->bottom - nr->top, SWP_NOZORDER | SWP_NOACTIVATE);
            SettingsLayout(st, hwnd);
            RedrawSettings(hwnd);
            return 0;
        }
        case WM_COMMAND: {
            if (!st) break;
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);

            // Page switch. The tab bar reports TABN_SELCHANGED; the stand-in buttons report a
            // plain click. Both land on the same page id, so both are handled here.
            if (code == static_cast<int>(theme::TABN_SELCHANGED)) {
                int sel = id;
                if (st->hNav) {
                    const int s2 = theme::TabBarGetSelected(st->hNav);
                    if (s2 >= IDC_NAV_PROFILES && s2 <= IDC_NAV_GENERAL) sel = s2;
                }
                if (sel >= IDC_NAV_PROFILES && sel <= IDC_NAV_GENERAL)
                    SwitchPage(st, hwnd, sel - IDC_NAV_PROFILES);
                return 0;
            }
            if (id >= IDC_NAV_PROFILES && id <= IDC_NAV_GENERAL) {
                SwitchPage(st, hwnd, id - IDC_NAV_PROFILES);
                return 0;
            }

            if (id == IDC_MAP && code == static_cast<int>(CMN_SELECTION_CHANGED)) {
                if (!st->loading && st->hMap) {
                    std::wstring name = ComboText(st->hMapMask);
                    Mask* m = st->work.FindMask(name);
                    if (m) {
                        std::vector<ULONG> picked = CoreMapGetSelection(st->hMap);
                        if (picked.empty()) {
                            // Design 5.5: an EMPTY id list is how this app CLEARS an
                            // assignment (applier.cpp, SetProcessDefaultCpuSets with no
                            // ids), so an empty mask would not apply nothing - it would
                            // read as a clear. Refuse it here, at edit time, and put the
                            // mask's current ids back on the map.
                            SelectMapMask(st);
                            MessageBoxW(hwnd,
                                        L"A mask must keep at least one processor. An empty "
                                        L"selection is how a mask is cleared, not how one is "
                                        L"applied, so the last processor was put back.",
                                        L"Game Optimizer", MB_OK | MB_ICONWARNING);
                            return 0;
                        }
                        m->ids = picked;
                        m->derived = false;
                        SyncMapRemoveEnable(st);   // flag flipped; a derived NAME stays unremovable
                        // The mask the user just hand-edited may be the game or heavy mask,
                        // so its parked count may have just changed.
                        RelayoutIfWarningsChanged(st);
                        // ...and the "In this mask" gauge is drawn from exactly these ids.
                        RepaintChrome(hwnd);
                    }
                }
                return 0;
            }
            switch (id) {
                case IDC_SEARCH:
                    // Live filter over the profile NAME and the game exe. The selection is
                    // deliberately not moved by typing - see RefreshProfileList.
                    if (code == EN_CHANGE && !st->loading) {
                        RefreshProfileList(st);
                    } else if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                        // The focus ring is the box's; the placeholder repaints with the EDIT.
                        InvalidateInputBox(hwnd, st->searchBox);
                    }
                    return 0;
                case IDC_PROFLIST:
                    // A LIST ROW IS NOT A PROFILE INDEX. The list is ordered by
                    // ProfilesForDisplay and filtered by the search box, so the row has to be
                    // mapped back through st->rows.
                    if (code == LBN_SELCHANGE && !st->loading) {
                        const int row = static_cast<int>(
                            SendMessageW(st->hProfList, LB_GETCURSEL, 0, 0));
                        const int pi = ProfileForRow(st, row);
                        if (pi >= 0) {
                            StoreUiToProfile(st);
                            st->selProfile = pi;
                            // THE OPERATOR CHOSE THIS ROW, so the panel stops following the
                            // engine until the governing profile changes again. Set even when
                            // they picked the governing profile itself: the latch means "this
                            // selection is theirs", and a later change of game is what
                            // releases it. See ShouldFollowGoverningProfile.
                            st->followPinned = true;
                            LoadProfileToUi(st);
                            // The two live sentences describe the selected profile, so they
                            // have to move on the click rather than up to a second later.
                            RefreshExtremeSweptStatus(st);
                            SettingsLayout(st, hwnd);
                            RedrawSettings(hwnd);
                        }
                    } else if (code == LBN_DBLCLK && !st->loading) {
                        if (st->selProfile >= 0 &&
                            st->selProfile < static_cast<int>(st->work.profiles.size())) {
                            Profile& p = st->work.profiles[static_cast<size_t>(st->selProfile)];
                            p.enabled = !p.enabled;
                            SetChecked(st->hEnabled, p.enabled);
                            RefreshProfileList(st);
                        }
                    }
                    return 0;
                case IDC_ENABLED:
                    if (!st->loading && st->selProfile >= 0 &&
                        st->selProfile < static_cast<int>(st->work.profiles.size())) {
                        st->work.profiles[static_cast<size_t>(st->selProfile)].enabled =
                            IsChecked(st->hEnabled);
                        RefreshProfileList(st);
                        // A disabled profile's rule can never run, and the status line says
                        // exactly that - so it has to move on the click.
                        if (RefreshAutoPinStatus(st)) {
                            if (st->hHeavy) InvalidateRect(st->hHeavy, nullptr, TRUE);
                            RepaintChrome(hwnd);
                        }
                    }
                    return 0;
                case IDC_PCT:
                    // The threshold appears in the Active sentence and as the meter's tick, so
                    // both track what is being typed rather than what was last applied.
                    if (code == EN_CHANGE && !st->loading) {
                        RefreshAutoPinStatus(st);
                        if (st->hHeavy) InvalidateRect(st->hHeavy, nullptr, TRUE);
                        RepaintChrome(hwnd);
                    } else if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
                        InvalidateInputBox(hwnd, st->pctBox);   // the focus ring is ours
                    }
                    return 0;
                case IDC_GAME:
                case IDC_POLL:
                    // The painted input box carries the focus ring, so it repaints on focus.
                    if (code == EN_SETFOCUS || code == EN_KILLFOCUS)
                        InvalidateInputBox(hwnd, id == IDC_GAME ? st->gameBox : st->pollBox);
                    return 0;
                case IDC_ADD:
                case IDC_DUP:
                case IDC_REMOVE:
                case IDC_RENAME:
                    OnProfileButton(st, hwnd, id);
                    return 0;
                case IDC_GAMEPICK: {
                    std::wstring pick = PickRunningProcess(hwnd);
                    if (!pick.empty()) SetWindowTextW(st->hGame, pick.c_str());
                    return 0;
                }
                case IDC_GAMEBROWSE: {
                    std::wstring path = BrowseForExe(hwnd);
                    if (!path.empty()) SetWindowTextW(st->hGame, path.c_str());
                    return 0;
                }
                case IDC_HEAVYPICK: {
                    std::wstring pick = PickRunningProcess(hwnd);
                    if (!pick.empty()) HeavyAppend(st, pick);
                    return 0;
                }
                case IDC_HEAVYADD: {
                    // "Browse..." - pick the executable off disk. A heavy entry is matched on
                    // the BASENAME (ProcessSnapshot::FindBySpec treats a spec containing a
                    // backslash as a full-path match), and a full path would stop matching the
                    // moment the app was reinstalled elsewhere, so only the basename is
                    // stored. This still adds apps that are NOT running right now, which is
                    // what the typed prompt this replaced was for.
                    std::wstring path = BrowseForExe(hwnd);
                    if (path.empty()) return 0;
                    HeavyAppend(st, BaseName(Trim(path)));
                    return 0;
                }
                case IDC_HEAVYREM: {
                    const int row = static_cast<int>(
                        SendMessageW(st->hHeavy, LB_GETCURSEL, 0, 0));
                    if (row < 0) return 0;
                    // An auto-pin row is a readback, not a setting: there is nothing in the
                    // profile to remove, and deleting it would put back a row the next tick
                    // while the user believed they had changed something. Refused silently -
                    // SyncAutoPinRows never leaves such a row selected, so reaching this
                    // needs a keyboard selection between two ticks.
                    if (SendMessageW(st->hHeavy, LB_GETITEMDATA,
                                     static_cast<WPARAM>(row), 0) != kHeavyRowManual) {
                        return 0;
                    }
                    SendMessageW(st->hHeavy, LB_DELETESTRING,
                                 static_cast<WPARAM>(row), 0);
                    // The selection follows the delete, but only within the user's OWN rows.
                    // Deleting the last manual entry used to leave the cursor on whatever
                    // occupied that index, which is now the first auto-pin row - a readback
                    // sitting under a Remove button that would refuse to act on it.
                    const int left = ManualRowCount(st);
                    if (left > 0) {
                        const int next = row < left ? row : left - 1;
                        SendMessageW(st->hHeavy, LB_SETCURSEL,
                                     static_cast<WPARAM>(next), 0);
                    } else {
                        SendMessageW(st->hHeavy, LB_SETCURSEL,
                                     static_cast<WPARAM>(-1), 0);
                    }
                    // LB_SETCURSEL sends no LBN_SELCHANGE, so Remove is re-judged here.
                    SyncHeavyRemoveEnable(st);
                    return 0;
                }
                case IDC_HEAVY:
                    // Selection only; the buttons above act on it. Remove is lit only while
                    // the selected row is one of the user's own (review W2-S, 2026-12-06).
                    if (code == LBN_SELCHANGE) SyncHeavyRemoveEnable(st);
                    return 0;
                case IDC_GAMEMASK:
                case IDC_HEAVYMASK: {
                    HWND combo = (id == IDC_GAMEMASK) ? st->hGameMask : st->hHeavyMask;
                    // The two routes by which a selection can start to move, both fired while
                    // the OLD selection is still current. CBN_DROPDOWN is the mouse; CBN_SETFOCUS
                    // is the keyboard, where the arrow keys retarget a CBS_DROPDOWNLIST without
                    // ever opening the list and so never send CBN_DROPDOWN at all. Missing
                    // either one would leave the "Add mask..." row with the wrong mask to copy.
                    if (code == CBN_DROPDOWN || code == CBN_SETFOCUS) {
                        st->maskComboBeforeChange = SelectedMaskName(combo);
                        return 0;
                    }
                    // Warn at the moment of choosing, not after the user wonders why the
                    // mask did nothing. The choice is never blocked - a parked CCD can
                    // un-park, and the user may be assigning it deliberately.
                    if (code == CBN_SELCHANGE && !st->loading) {
                        // Not a mask: the "Add mask..." action. It restores the selection
                        // itself on every outcome, and runs the same refresh afterwards.
                        if (ComboSelectionIsAddMask(combo)) {
                            OnProfileMaskAdd(st, hwnd, combo);
                            return 0;
                        }
                        // A settled choice IS the new "before" for the next change - the arrow
                        // keys can walk from mask to mask and reach the action without any
                        // further CBN_DROPDOWN or CBN_SETFOCUS to re-snapshot.
                        st->maskComboBeforeChange = SelectedMaskName(combo);
                        ProfileMaskSelectionChanged(st, hwnd);
                    }
                    return 0;
                }
                case IDC_INSPECT:
                    ShowInspectReport(st, hwnd);
                    return 0;
                case IDC_IRQ_OPEN:
                    // Modal over this window, and read-only: it writes no config, so nothing
                    // here has to be saved, reloaded or reconciled afterwards. `work` rather
                    // than `out` because the masks it names must be the ones on screen.
                    if (code == BN_CLICKED && st->topo)
                        ShowInterruptBench(hwnd, st->work, *st->topo, st->engine);
                    return 0;
                case IDC_ISOLATE_GPU:
                    // "Optimize assignment of GPUs": switch to the GPU Assignment tab (operator
                    // request, v0.5.6) - no window of its own any more. SwitchPage does the
                    // refresh: it stores the Profiles page's unsaved edits into `work` and takes a
                    // fresh cpuSnap before the panel reads either. The panel writes the REGISTRY
                    // and never the config, so nothing here has to be saved, reloaded or
                    // reconciled afterwards.
                    //
                    // FOCUS GOES INTO THE LIST HERE, AND ONLY HERE. The click hid the button, so
                    // SwitchPage parked focus on the tab bar; a user who pressed a button labelled
                    // for GPU assignment is sent to the applications list itself. SwitchPage does
                    // not do this for every entry, because arrowing along the tab bar enters the
                    // tab through it too.
                    if (code == BN_CLICKED) {
                        SwitchPage(st, hwnd, PAGE_GPU);
                        if (st->hGpuPanel) FocusGpuPanel(st->hGpuPanel);
                    }
                    return 0;
                case IDC_GPU_PANEL:
                    // The panel's own Cancel has already unticked every row and written nothing
                    // (founder decision: the tab keeps its own Apply and Cancel beside this
                    // window's OK / Cancel / Apply). What is left is the chair's routine call:
                    // hand the user back to the tab they came from, and the keyboard to the bar.
                    if (code == GPUN_CANCEL) {
                        const int back = st->pageBeforeGpu == PAGE_GPU ? PAGE_PROFILES : st->pageBeforeGpu;
                        SwitchPage(st, hwnd, back);
                        // Without a tab bar, the fallback button of the page returned to - never the bare frame.
                        SetFocus(st->hNav ? st->hNav : (st->hNavBtn[back] ? st->hNavBtn[back] : hwnd));
                    }
                    // Apply or Remove refused a row whose GPU choice changed after the list was shown, and the
                    // user has read the result: re-read the tab exactly as entering it does, since only this
                    // window holds `work` and cpuSnap. Sent from the panel's own buttons, so the tab is showing.
                    if (code == GPUN_REFRESH && st->page == PAGE_GPU) ActivateGpuPage(st);
                    return 0;
                case IDC_AUTOPIN:
                    SyncAutoPinEnable(st);
                    return 0;
                case IDC_EXTREME:
                    // THIS BOX NOW GREYS THE AUTO-PIN GROUP, and that is the whole of its
                    // side effect here. The click itself is stored by StoreUiToProfile on
                    // Apply, like every other per-profile field, and Profile::autoPin is not
                    // touched: turning extreme mode on and off again leaves the operator's
                    // auto-pin setting exactly where they left it.
                    //
                    // RepaintChrome unconditionally, not on a "did anything change" test: the
                    // percent field's caption, the "% CPU" unit and the status dot are all
                    // drawn by the PARENT from the state this just moved.
                    if (code == BN_CLICKED) {
                        SyncAutoPinEnable(st);
                        if (st->hExtremeInfo) InvalidateRect(st->hExtremeInfo, nullptr, TRUE);
                        RepaintChrome(hwnd);
                    }
                    return 0;
                case IDC_BGPAUSE:
                    if (code == BN_CLICKED && !st->loading) {
                        ShowWindow(st->hBgPauseWarning,
                                   IsChecked(st->hBgPause) ? SW_SHOW : SW_HIDE);
                        SettingsLayout(st, hwnd);
                        RedrawSettings(hwnd);
                    }
                    return 0;
                case IDC_PAUSEOTHERS:
                    if (code == BN_CLICKED && !st->loading) {
                        SettingsLayout(st, hwnd);
                        RedrawSettings(hwnd);
                    }
                    return 0;
                case IDC_MAPMASK:
                    if (code == CBN_SELCHANGE) {
                        SelectMapMask(st);
                        RepaintChrome(hwnd);   // the stat row names and measures this mask
                    }
                    return 0;
                case IDC_MAPRESET:
                    OnResetMask(st, hwnd);
                    return 0;
                case IDC_MAPADD:
                    OnAddMask(st, hwnd);
                    return 0;
                case IDC_MAPREMOVE:
                    OnRemoveMask(st, hwnd);
                    return 0;
                case IDC_VCACHE_MANAGE:
                    if (code == BN_CLICKED) OnVCacheManageToggle(st, hwnd);
                    return 0;
                case IDC_VCACHE_RESTORE:
                    if (code == BN_CLICKED) {
                        DWORD error = ERROR_SUCCESS;
                        if (!LaunchVCacheSetElevated(false, error)) {
                            if (error != ERROR_CANCELLED) {
                                MessageBoxW(hwnd,
                                            L"The AMD 3D V-Cache driver restore did not complete. "
                                            L"See the log for details.",
                                            L"Game Optimizer", MB_OK | MB_ICONWARNING);
                            }
                        } else {
                            MessageBoxW(hwnd,
                                        L"AMD's 3D V-Cache driver startup setting has been restored. "
                                        L"Restart Windows for the change to take effect.",
                                        L"Restart required", MB_OK | MB_ICONINFORMATION);
                        }
                    }
                    return 0;
                case IDC_STARTUP: {
                    bool on = IsChecked(st->hStartup);
                    st->work.startWithWindows = on;
                    if (!SetStartWithWindows(on)) {
                        MessageBoxW(hwnd,
                                    L"The Run registry value could not be written, so "
                                    L"\"Start with Windows\" was not changed.",
                                    L"Game Optimizer", MB_OK | MB_ICONWARNING);
                        SetChecked(st->hStartup, GetStartWithWindows());
                        st->work.startWithWindows = GetStartWithWindows();
                    }
                    return 0;
                }
                case IDC_LANGUAGE: {
                    const int sel = static_cast<int>(SendMessageW(st->hLanguageCombo,
                                                                  CB_GETCURSEL, 0, 0));
                    if (sel >= 0) {
                        SetLanguage(sel == 1 ? Lang::Russian : Lang::English);
                        st->work.language = static_cast<int>(CurrentLanguage());
                        ApplyChanges(st, hwnd);
                        // The new language takes effect the next time Settings is opened.
                        // Close this window so the user can reopen it in the new language.
                        SendMessageW(hwnd, WM_CLOSE, 0, 0);
                    }
                    return 0;
                }
                case IDC_APPLY:
                    ApplyChanges(st, hwnd);
                    return 0;
                case IDOK:
                    ApplyChanges(st, hwnd);
                    DestroyWindow(hwnd);
                    return 0;
                case IDCANCEL:
                    DestroyWindow(hwnd);
                    return 0;
                default:
                    break;
            }
            break;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kStatusTimer);
            KillTimer(hwnd, kSponsorFallbackTimer);
            // The browser goes when the window goes. This is rule 1 of webview_host.h: while
            // the app sits in the tray - which is nearly all of its life - there is no
            // WebView2, no user-data folder open and no extra process. Torn down HERE rather
            // than in WM_NCDESTROY because the child windows are still alive at this point.
            if (st != nullptr && st->web != nullptr) {
                WebSponsorDestroy(st->web);
                st->web = nullptr;
                st->webShowing = false;
            }
            return 0;
        case WM_NCDESTROY: {
            if (st) {
                // The two brushes are the only GDI objects this window owns; the fonts come
                // from theme::GetFont's cache and are freed by theme::Shutdown.
                if (st->cardBrush) DeleteObject(st->cardBrush);
                if (st->inputBrush) DeleteObject(st->inputBrush);
                delete st;
            }
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (g_hSettings == hwnd) {
                g_hSettings = nullptr;
                if (g_msgHook) { UnhookWindowsHookEx(g_msgHook); g_msgHook = nullptr; }
            }
            break;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterSettingsClass() {
    static bool done = false;
    if (done) return;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    // Registering the tab bar again is harmless - RegisterClassExW simply fails with
    // ERROR_CLASS_ALREADY_EXISTS - and it means this window does not depend on the host
    // having got there first.
    theme::TabBarRegister(hInst);
    // Same reasoning for the sponsor strip: registering twice is harmless - RegisterClassExW
    // simply fails with ERROR_CLASS_ALREADY_EXISTS - and it means this window does not depend
    // on the host having got there first.
    SponsorRegister(hInst);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SettingsProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;   // WM_ERASEBKGND paints appBg; no light flash
    wc.lpszClassName = kSettingsClass;
    RegisterClassExW(&wc);
    done = true;
}

// ---------------------------------------------------------------------------
// A tiny modal name prompt, because there is no stock "InputBox" in Win32 and
// pulling in a .rc template for one EDIT is not worth it.
// ---------------------------------------------------------------------------

struct PromptState {
    std::wstring text;
    std::wstring caption;
    HWND hLabel = nullptr, hEdit = nullptr, hOk = nullptr, hCancel = nullptr;
    HFONT font = nullptr;
    int dpi = 96;
    bool ok = false;
    bool done = false;
};

const wchar_t kPromptClass[] = L"GameOptimizerPrompt";

LRESULT CALLBACK PromptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PromptState* st = reinterpret_cast<PromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            break;
        }
        case WM_CREATE: {
            st = reinterpret_cast<PromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            st->dpi = DpiOf(hwnd);
            st->font = MakeUiFont(st->dpi, false);
            st->hLabel = Mk(hwnd, L"STATIC", st->caption.c_str(), SS_LEFT, -1);
            st->hEdit = Mk(hwnd, L"EDIT", st->text.c_str(), ES_AUTOHSCROLL | WS_TABSTOP,
                           100, WS_EX_CLIENTEDGE);
            st->hOk = Mk(hwnd, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
            st->hCancel = Mk(hwnd, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);
            FontApply fa; fa.f = st->font;
            EnumChildWindows(hwnd, ApplyFontProc, reinterpret_cast<LPARAM>(&fa));

            const int d = st->dpi;
            const int M = MulDiv(12, d, 96), RH = MulDiv(23, d, 96), BW = MulDiv(90, d, 96);
            RECT rc; GetClientRect(hwnd, &rc);
            int cw = rc.right - rc.left;
            MoveWindow(st->hLabel, M, M, cw - 2 * M, MulDiv(18, d, 96), TRUE);
            MoveWindow(st->hEdit, M, M + MulDiv(20, d, 96), cw - 2 * M, RH, TRUE);
            int by = M + MulDiv(20, d, 96) + RH + MulDiv(10, d, 96);
            MoveWindow(st->hCancel, cw - M - BW, by, BW, RH, TRUE);
            MoveWindow(st->hOk, cw - M - 2 * BW - MulDiv(6, d, 96), by, BW, RH, TRUE);
            SendMessageW(st->hEdit, EM_SETSEL, 0, -1);
            SetFocus(st->hEdit);
            return 0;
        }
        case WM_COMMAND: {
            if (!st) break;
            if (LOWORD(wp) == IDOK) {
                st->text = Trim(GetText(st->hEdit));
                st->ok = true;
                st->done = true;
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL) { st->ok = false; st->done = true; return 0; }
            break;
        }
        case WM_CTLCOLORSTATIC: {
            SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CLOSE:
            if (st) { st->ok = false; st->done = true; }
            return 0;
        case WM_NCDESTROY:
            if (st && st->font) { DeleteObject(st->font); st->font = nullptr; }
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Runs a nested modal loop for `hwnd` until `*done` becomes true.
void RunModalLoop(HWND hwnd, HWND owner, const bool* done) {
    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg;
    while (!*done && IsWindow(hwnd)) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got == 0) { PostQuitMessage(static_cast<int>(msg.wParam)); break; }
        if (got == -1) break;
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner) EnableWindow(owner, TRUE);
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    if (owner) SetActiveWindow(owner);
}

bool PromptName(HWND owner, const wchar_t* prompt, std::wstring& io) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PromptProc;
        wc.hIcon = AppIcon();
        wc.hIconSm = AppIcon();
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kPromptClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    PromptState st;
    st.text = io;
    st.caption = prompt;

    int dpi = DpiOf(owner ? owner : GetDesktopWindow());
    RECT want = { 0, 0, MulDiv(360, dpi, 96), MulDiv(112, dpi, 96) };
    AdjustWindowRectEx(&want, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
    int w = want.right - want.left, h = want.bottom - want.top;
    RECT orc = { 0, 0, 0, 0 };
    if (owner) GetWindowRect(owner, &orc); else SystemParametersInfoW(SPI_GETWORKAREA, 0, &orc, 0);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kPromptClass, L"Game Optimizer",
                                WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h,
                                owner, nullptr, GetModuleHandleW(nullptr), &st);
    if (!hwnd) return false;
    RunModalLoop(hwnd, owner, &st.done);
    if (st.ok) io = st.text;
    return st.ok;
}

// ---------------------------------------------------------------------------
// Inspect
//
// WHAT THIS WINDOW MAY AND MAY NOT SAY. There are three outcomes for a CPU Set assignment:
// applied, failed, and accepted-then-ignored. MEASURED on this machine
// (docs\spec\04-measurements.md 2.3 / 2.4) the setter returned TRUE, the getter echoed all
// 16 assigned ids, and the threads ran on the other CCD at full speed. So a matching
// read-back is NOT evidence that anything took effect, and no string below may say
// "working", "active" or "verified".
//
// Observing placement would mean sampling GetCurrentProcessorNumberEx from inside the
// target process. This app never injects anything and uses no undocumented calls, so it
// cannot do that and does not pretend to. What it reports instead is the assignment, plus
// the two OBSERVABLE hazards that are the documented routes into silent-ignore: assigned
// processors that are parked, and a restrictive affinity mask, which Microsoft documents as
// respected above a conflicting CPU Set assignment.
// ---------------------------------------------------------------------------

const wchar_t kInspectClass[] = L"GameOptimizerInspect";

struct InspectState {
    std::wstring body;
    HWND hIntro = nullptr, hText = nullptr, hClose = nullptr;
    HFONT font = nullptr;
    int dpi = 96;
    bool done = false;
};

std::wstring HexMask(ULONG_PTR v) {
    wchar_t buf[32];
    swprintf_s(buf, 32, L"0x%llX", static_cast<unsigned long long>(v));
    return std::wstring(buf);
}

// Builds the whole report. Pure string work over an engine status snapshot plus one
// InspectProcess call per governed process.
std::wstring BuildInspectReport(SettingsState* st) {
    std::wstring out;

    if (!st->engine) return L"The engine is not running, so nothing is being governed.";

    EngineStatus s = st->engine->GetStatus();
    const bool hasCore0Sample = s.core0IsrDpcPct > 0.0 || s.core0IrqPerSec > 0.0 ||
                                s.core0Hot || s.core0Dodged;
    if (s.governed.empty() && s.pausedGames.empty() && !hasCore0Sample &&
        s.pauseNotice.empty()) {
        return L"No processes are being governed right now, so there is nothing to inspect. "
               L"A profile has to be enabled and its game running before Game Optimizer "
               L"assigns anything.";
    }

    auto pausedByUs = [&s](DWORD pid) {
        for (const PausedGameInfo& game : s.pausedGames)
            if (game.pid == pid) return true;
        return false;
    };

    if (!s.pausedGames.empty()) {
        out += L"Paused by Game Optimizer\r\n";
        for (const PausedGameInfo& game : s.pausedGames) {
            const ThreadSuspendState suspend = QueryThreadSuspendState(game.pid);
            const std::wstring counts = suspend.ok
                                            ? std::to_wstring(suspend.suspendedThreads) +
                                                  L" of " + std::to_wstring(suspend.threads)
                                            : L"unknown";
            const std::wstring reason = game.manual
                                            ? L"paused from the tray"
                                            : L"paused while " + game.pausedBy +
                                                  L" was in front";
            out += game.exeName + L" (pid " +
                   std::to_wstring(static_cast<unsigned long>(game.pid)) +
                   L") - profile " + game.profile + L"; " + reason +
                   L"; threads suspended: " + counts + L"; priority: " +
                   PriorityClassName(ReadPriorityClass(game.pid)) + L"\r\n";
        }
        out += L"\r\n";
    }

    if (!s.pauseNotice.empty()) {
        out += L"Pause notice\r\n";
        out += s.pauseNotice + L"\r\n\r\n";
    }

    if (hasCore0Sample) {
        out += L"Core 0 driver interrupts\r\n";
        out += L"DPC+IRQ " + std::to_wstring(std::lround(s.core0IsrDpcPct)) +
               L"% (" + std::to_wstring(std::lround(s.core0IrqPerSec)) + L" IRQ/s)\r\n";
        Core0HotState core0;
        core0.hot = s.core0Hot;
        core0.lastIsrDpcPct = s.core0IsrDpcPct;
        core0.lastIrqPerSec = s.core0IrqPerSec;
        const std::wstring hint = Core0HintText(core0, s.core0Dodged, s.gameMaskHasCore0,
                                                s.gameMaskCanDodge);
        if (!hint.empty()) out += hint + L"\r\n";
        if (s.core0Dodged && !s.core0Hot) {
            out += L"Game moved off Core 0 (stays until the game exits)\r\n";
        }
        out += L"\r\n";
    }

    if (s.gamePriorityRaised || s.heavyPriorityCapped > 0) {
        out += L"Extreme game mode\r\n";
        if (s.gamePriorityRaised) out += L"Game priority: raised to High\r\n";
        if (s.heavyPriorityCapped > 0) {
            out += L"Background apps lowered to Normal priority: " +
                   std::to_wstring(s.heavyPriorityCapped) + L"\r\n";
        }
        out += L"\r\n";
    }

    // The EXPECTED ids come from the config the engine was last given (*out), not from the
    // working copy in the editor - otherwise an unsaved edit would be reported as a
    // mismatch against an assignment that was never made from it.
    const Config& applied = st->out ? *st->out : st->work;
    // Set when any row's read-back matched. The caveat that a match proves only storage is
    // said ONCE, after the last process, rather than on every matching row (review W2-S).
    bool anyMatched = false;

    // Per-process lines are kept to about 80 characters so each fits one line of the
    // dialog at its default width (review W2-S, 2026-12-06); a long fact takes two lines.
    for (size_t i = 0; i < s.governed.size(); ++i) {
        const GovernedProcess& g = s.governed[i];

        std::wstring nm = g.name.empty() ? std::wstring(L"(unnamed)") : g.name;
        out += nm + L" (pid " + std::to_wstring(static_cast<unsigned long>(g.pid)) + L")\r\n";

        const ThreadSuspendState suspend = QueryThreadSuspendState(g.pid);
        out += L"    Suspended: " +
               std::wstring(SuspendedColumnText(pausedByUs(g.pid), suspend)) + L"\r\n";
        out += L"    Priority: " +
               std::wstring(PriorityClassName(ReadPriorityClass(g.pid))) + L"\r\n";

        const Mask* m = applied.FindMask(g.maskName);
        std::wstring baseMaskName;
        std::vector<ULONG> extremeIds;
        const bool extremeMoved = !g.maskName.empty() && st->topo != nullptr &&
                                  ResolveExtremeInspectMask(applied, *st->topo, g.maskName,
                                                            baseMaskName, extremeIds);
        if (extremeMoved) m = applied.FindMask(baseMaskName);
        // "Mask for this process", not "Assigned mask": for an elevated or protected process
        // the next line says nothing was assigned, and "Assigned mask" above "so nothing was
        // assigned" read as a contradiction (visual gate round 7, final group, 2026-12-07).
        if (g.maskName.empty()) {
            out += L"    Mask for this process: none - this process is being cleared.\r\n\r\n";
            continue;
        }
        if (m == nullptr) {
            out += L"    Mask for this process: \"" + g.maskName +
                   L"\" (not in the saved config; nothing applied).\r\n\r\n";
            continue;
        }

        const std::vector<ULONG>& expectedIds = extremeMoved ? extremeIds : m->ids;
        InspectionResult r = InspectProcess(g.pid, expectedIds, st->live);

        out += L"    Mask for this process: \"" + g.maskName + L"\" (" +
               std::to_wstring(expectedIds.size()) + L" processors)\r\n";
        if (extremeMoved) {
            out += L"    Moved by Extreme game mode: base mask \"" + baseMaskName +
                   L"\" without Core 0.\r\n";
        }

        if (g.blocked) {
            out += L"    Not applied: the process is elevated or protected, so nothing was "
                   L"assigned.\r\n";
        }

        if (!r.opened) {
            out += L"    Read-back: could not open the process (access denied, or it has "
                   L"exited).\r\n";
        } else if (r.assignmentMatches) {
            anyMatched = true;
            out += L"    Read-back: Windows reports the same " +
                   std::to_wstring(r.actualIds.size()) + L" ids Game Optimizer assigned.\r\n";
        } else if (r.actualIds.empty()) {
            out += L"    Read-back: Windows reports no default CPU sets; none assigned now.\r\n";
        } else {
            out += L"    Read-back: Windows reports " + std::to_wstring(r.actualIds.size()) +
                   L" other ids; something else changed its CPU sets.\r\n";
        }

        if (r.totalInMask > 0 && r.parkedInMask == r.totalInMask) {
            out += L"    Parked: all " + std::to_wstring(r.totalInMask) +
                   L" of this mask's processors are parked; Windows may ignore it.\r\n";
        } else if (r.parkedInMask > 0) {
            out += L"    Parked: " + std::to_wstring(r.parkedInMask) + L" of this mask's " +
                   std::to_wstring(r.totalInMask) +
                   L" processors are parked; Windows may ignore it.\r\n";
        } else {
            out += L"    Parked: none of this mask's " + std::to_wstring(r.totalInMask) +
                   L" processors are parked right now.\r\n";
        }

        if (!r.opened) {
            out += L"    Affinity mask: not readable for this process.\r\n";
        } else if (r.hasRestrictiveAffinity) {
            out += L"    Affinity mask: restricted by something else to " +
                   HexMask(r.processAffinity) + L" of " + HexMask(r.systemAffinity) +
                   L".\r\n";
            out += L"    Windows puts an affinity mask above CPU Sets, so this can defeat "
                   L"the mask.\r\n";
        } else {
            out += L"    Affinity mask: none set - the process may use the whole machine.\r\n";
        }

        out += L"\r\n";
    }

    if (anyMatched) {
        out += L"A matching read-back confirms the assignment was STORED; it is not evidence "
               L"that the scheduler is honoring it.\r\n";
    }

    return out;
}

void InspectLayout(InspectState* st, HWND hwnd) {
    const int d = st->dpi;
    const int M = MulDiv(12, d, 96), RH = MulDiv(23, d, 96), BW = MulDiv(90, d, 96);
    int introH = MulDiv(92, d, 96);
    RECT rc; GetClientRect(hwnd, &rc);
    const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
    // The intro is measured, not trusted to fit a fixed 92 px: its wording grew (review W2-S,
    // 2026-12-06) and a STATIC clips its last line silently. Never SHORTER than 92 px, so a
    // short wrap leaves today's spacing; a taller wrap takes the room from the body below.
    if (st->hIntro && cw > 2 * M) {
        const std::wstring intro = GetText(st->hIntro);
        HDC mdc = GetDC(st->hIntro);
        if (mdc) {
            HFONT f = reinterpret_cast<HFONT>(SendMessageW(st->hIntro, WM_GETFONT, 0, 0));
            HGDIOBJ old = f ? SelectObject(mdc, f) : nullptr;
            RECT mr = { 0, 0, cw - 2 * M, 0 };
            DrawTextW(mdc, intro.c_str(), static_cast<int>(intro.size()), &mr,
                      DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS);
            if (old && old != HGDI_ERROR) SelectObject(mdc, old);
            ReleaseDC(st->hIntro, mdc);
            if (mr.bottom > introH) introH = mr.bottom;
        }
    }
    MoveWindow(st->hIntro, M, M, cw - 2 * M, introH, TRUE);
    int textTop = M + introH + MulDiv(6, d, 96);
    int textH = ch - textTop - M - RH - MulDiv(10, d, 96);
    if (textH < MulDiv(60, d, 96)) textH = MulDiv(60, d, 96);
    // A WHOLE NUMBER OF LINES (review W2-S, 2026-12-06), so the last visible line of the body
    // is never cut in half. The client edge costs what the EDIT's own window and client
    // heights differ by - measured, so it is right at every DPI (Council round 1: the system
    // metric is not per-monitor). The spare pixels are left below the EDIT. With no
    // measurable font the old height stands.
    const int lineH = ControlTextHeight(st->hText, nullptr);
    int frame = 2 * GetSystemMetrics(SM_CYEDGE);
    RECT wr, cr;
    if (GetWindowRect(st->hText, &wr) && GetClientRect(st->hText, &cr)) {
        const int measured = (wr.bottom - wr.top) - (cr.bottom - cr.top);
        if (measured >= 0) frame = measured;
    }
    if (lineH > 0) {
        const int lines = (textH - frame) / lineH;
        if (lines >= 1) textH = lines * lineH + frame;
    }
    MoveWindow(st->hText, M, textTop, cw - 2 * M, textH, TRUE);
    MoveWindow(st->hClose, cw - M - BW, ch - M - RH, BW, RH, TRUE);
}

LRESULT CALLBACK InspectProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    InspectState* st = reinterpret_cast<InspectState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            break;
        }
        case WM_CREATE: {
            st = reinterpret_cast<InspectState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            st->dpi = DpiOf(hwnd);
            st->font = MakeUiFont(st->dpi, false);
            st->hIntro = Mk(hwnd, L"STATIC",
                L"This shows what Game Optimizer assigned and what Windows reports back. It "
                L"cannot show where a process is actually running: reading that would mean "
                L"running code inside the process, and this app never injects anything. A "
                L"matching read-back is not proof the assignment took effect - on the machine "
                L"Game Optimizer was developed on, Windows accepted a mask of 16 parked "
                L"processors, echoed all 16 back, and ran the threads on the other CCD "
                L"anyway. The parked and "
                L"affinity lines are the two things that can prevent a mask taking effect.",
                SS_LEFT, -1);
            // CREATED EMPTY, THEN FILLED. With Extreme game mode on a busy machine the report
            // runs to hundreds of processes, and an EDIT created with that much initial text is
            // not created at all: the dialog showed its intro over an empty grey area (visual
            // gate round 7, 2026-12-07). [M] probe `scratchpad\edlong`: CreateWindowExW returns
            // null for 120,000 characters of initial text; created empty, with EM_SETLIMITTEXT 0
            // and then WM_SETTEXT, it holds all 120,000.
            st->hText = Mk(hwnd, L"EDIT", L"",
                           ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL |
                               WS_TABSTOP,
                           200, WS_EX_CLIENTEDGE);
            if (st->hText) {
                SendMessageW(st->hText, EM_SETLIMITTEXT, 0, 0);
                SetWindowTextW(st->hText, st->body.c_str());
            }
            st->hClose = Mk(hwnd, L"BUTTON", L"Close", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
            FontApply fa; fa.f = st->font;
            EnumChildWindows(hwnd, ApplyFontProc, reinterpret_cast<LPARAM>(&fa));
            InspectLayout(st, hwnd);
            SetFocus(st->hClose);
            return 0;
        }
        case WM_SIZE:
            if (st) InspectLayout(st, hwnd);
            return 0;
        case WM_COMMAND:
            if (st && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
                st->done = true;
                return 0;
            }
            break;
        case WM_CTLCOLORSTATIC: {
            SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CLOSE:
            if (st) st->done = true;
            return 0;
        case WM_NCDESTROY:
            if (st && st->font) { DeleteObject(st->font); st->font = nullptr; }
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowInspectReport(SettingsState* st, HWND owner) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = InspectProc;
        wc.hIcon = AppIcon();
        wc.hIconSm = AppIcon();
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kInspectClass;
        RegisterClassExW(&wc);
        registered = true;
    }

    // Parked state is read at the moment the window opens; the report is a snapshot and does
    // not update behind the user's back.
    RefreshLiveTopology(st);

    InspectState is;
    is.body = BuildInspectReport(st);

    int dpi = DpiOf(owner ? owner : GetDesktopWindow());
    RECT want = { 0, 0, MulDiv(620, dpi, 96), MulDiv(480, dpi, 96) };
    AdjustWindowRectEx(&want, WS_CAPTION | WS_SYSMENU | WS_SIZEBOX, FALSE,
                       WS_EX_DLGMODALFRAME);
    int w = want.right - want.left, h = want.bottom - want.top;
    RECT orc = { 0, 0, 0, 0 };
    if (owner) GetWindowRect(owner, &orc);
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &orc, 0);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kInspectClass,
                                L"What Game Optimizer assigned",
                                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_SIZEBOX,
                                x, y, w, h, owner, nullptr,
                                GetModuleHandleW(nullptr), &is);
    if (!hwnd) return;
    RunModalLoop(hwnd, owner, &is.done);
}

}  // namespace

// ---------------------------------------------------------------------------
// Public entry points
// ---------------------------------------------------------------------------

std::wstring PickRunningProcess(HWND owner) {
    EnsureCommonControls();
    RegisterPickerClass();

    PickerState st;
    int dpi = DpiOf(owner ? owner : GetDesktopWindow());
    RECT want = { 0, 0, MulDiv(620, dpi, 96), MulDiv(460, dpi, 96) };
    AdjustWindowRectEx(&want, WS_CAPTION | WS_SYSMENU | WS_SIZEBOX, FALSE,
                       WS_EX_DLGMODALFRAME);
    int w = want.right - want.left, h = want.bottom - want.top;
    RECT orc = { 0, 0, 0, 0 };
    if (owner) GetWindowRect(owner, &orc);
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &orc, 0);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kPickerClass,
                                L"Pick a running process",
                                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_SIZEBOX,
                                x, y, w, h, owner, nullptr,
                                GetModuleHandleW(nullptr), &st);
    if (!hwnd) return std::wstring();
    RunModalLoop(hwnd, owner, &st.done);
    return st.result;
}

std::wstring BrowseForExe(HWND owner) {
    wchar_t buf[1024];
    buf[0] = L'\0';
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Executables (*.exe)\0*.exe\0All files (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
    ofn.lpstrTitle = L"Select a game executable";
    ofn.lpstrDefExt = L"exe";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return std::wstring();
    return std::wstring(buf);
}

// The live Settings window, or nullptr when it is not open. IsWindow is not decoration:
// g_hSettings is cleared on WM_DESTROY, but handing a stale handle to a caller that then
// disables it would leave a dead window disabled forever.
HWND SettingsWindow() {
    return (g_hSettings && IsWindow(g_hSettings)) ? g_hSettings : nullptr;
}

void ShowSettings(HWND owner, Config& cfg, const Topology& topo, Engine& engine) {
    if (g_hSettings && IsWindow(g_hSettings)) {
        if (IsIconic(g_hSettings)) ShowWindow(g_hSettings, SW_RESTORE);
        SetForegroundWindow(g_hSettings);
        return;
    }
    EnsureCommonControls();
    RegisterSettingsClass();

    SettingsState* st = new SettingsState();
    st->out = &cfg;
    st->topo = &topo;
    st->engine = &engine;
    st->work = cfg;
    st->baseline = cfg;
    st->env = ProbeEnvironment();
    st->selProfile = st->work.profiles.empty() ? -1 : 0;

    int dpi = DpiOf(owner ? owner : GetDesktopWindow());
    RECT work = { 0, 0, 0, 0 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    // The rail's 208dip of width came back when the menu moved to the top, and the Profiles
    // page spends it on a second column. The default stays generous so neither column has to
    // start at its floor.
    int wantW = MulDiv(1000, dpi, 96);
    // The default should clear the minimum rather than open ON it - a window that starts at
    // its floor has every page at its tightest. 740dip is the page's own comfortable height
    // (the auto-pin card grew a status row this round).
    //
    // THE SPONSOR BAND IS ADDED FROM A MEASURE, NOT BAKED INTO THAT NUMBER, so this figure
    // stays right when either rendering changes shape.
    //
    // It asks for the WEB PANEL's height even though nothing has been created yet and the
    // runtime may well be missing. That is deliberate and it is the safe direction of the two:
    // the window is about to TRY WebView2, and a window that opens too short for the panel
    // shows it clipped on first paint. If the attempt fails, SponsorWebReady re-lays out with
    // the GDI row's much smaller band and the page content simply gains the space back - the
    // window is a little taller than it needed to be and nothing is hidden. The reverse
    // mistake cannot be repaired the same way.
    int wantH = MulDiv(740, dpi, 96);
    // 740dip PREDATES THE INTERRUPT READOUT CARD, and nothing here grew when that card was
    // added to the Setting page. WM_GETMINMAXINFO was taught the card; this was not, so the
    // window opened ~40dip short of what four cards need and the card's button was cut flat
    // by the sponsor band with its bottom border hidden behind it. Nothing in this project
    // could see that: the page does not scroll and the layout deliberately lets content
    // overrun the band rather than push the footer, so an overflow is silent everywhere
    // except on screen.
    //
    // WHY THE MINIMUM DID NOT CATCH IT EITHER. It is a floor for RESIZING. The first
    // WM_GETMINMAXINFO arrives before WM_NCCREATE, so `st` is still null there: the sponsor
    // band measures 0 (SponsorBandSize returns zero for a null state) and the wrapped line
    // falls back to its floor. [M] That floor came out at 844 device px of client at 96dpi
    // and the request below was 828, so the created window took the floor - still 40 short.
    // A minimum computed without the state cannot size the window that is being created.
    //
    // RESERVED, NOT MEASURED, and that is forced rather than lazy: no window and no controls
    // exist yet, so there is nothing to run MeasureWrappedStaticHeight against. This is the
    // SAME expression WM_GETMINMAXINFO builds for the card - card padding, heading, two tight
    // gaps, the wrapped line, the button - with the line at MeasureWrappedStaticHeight's own
    // Dp(36) floor, which is exactly what that call returns at creation time anyway.
    // ponytail: a constant reservation, not a measure. If the card ever grows a row, the
    // upgrade path is to measure the page's real extent once the controls exist and resize
    // from WM_CREATE, rather than to nudge this number again.
    wantH += 2 * theme::Dp(theme::metric::kCardPad, dpi) + theme::Dp(22, dpi) +
             2 * theme::Dp(theme::metric::kGapTight, dpi) + theme::Dp(36, dpi) +
             theme::Dp(theme::metric::kButtonH, dpi) + theme::Dp(theme::metric::kGap, dpi);
    // THE AMD V-CACHE ROW ON THE PROFILES PAGE - the SAME expression WM_GETMINMAXINFO adds,
    // written here because this is the computation that gets forgotten. The default is meant
    // to clear the minimum rather than open on it, and it kept exactly the 40 px of clearance
    // it had before only because both numbers moved together.
    //
    // [M] At 96 dpi this takes the default CLIENT height from 972 to 1012, and
    // AdjustWindowRectEx(WS_OVERLAPPEDWINDOW) adds exactly 39 - measured 2026-09-08, not
    // assumed - so the window asks for 1051. Two cases, and neither clips:
    //   * work area >= 1051. No clamp. [M] The reference machine's work area measured
    //     5120 x 1392 this turn, so the 1032 quoted in the comment above is a narrower
    //     display state, not this one.
    //   * work area 1032, i.e. a 1080p screen. The clamp below trims the window to 1032,
    //     leaving 993 px of client against a runtime minimum of 972 - still 21 px of room.
    // A window that opens at the work-area height is a cosmetic outcome; a card that
    // overruns the sponsor band is the defect this project is named for.
    wantH += theme::Dp(theme::metric::kGapTight, dpi) + theme::Dp(34, dpi);
    // ponytail: reserve the full warning at creation time. The upgrade path is to create the
    // controls before sizing the first window and use their measured wrapped height here too.
    wantH += theme::Dp(theme::metric::kGapTight, dpi) +
             theme::Dp(theme::metric::kButtonH, dpi) +
             theme::Dp(theme::metric::kGapTight, dpi) + theme::Dp(96, dpi);
    // 🔴 RE-EXAMINED 2026-09-09 AND DELIBERATELY NOT REDUCED, the same day and by the same
    // arithmetic as the minimum above - which is the point: this is the computation that gets
    // forgotten, so it gets the note even when the answer is "no change".
    //
    // The Profiles page shrank by 134 device px at 96 dpi. Two independent reasons this
    // number stays where it is:
    //   [M] The minimum did not move (see WM_GETMINMAXINFO), because the SETTING page is now
    //       the tallest and it did not change. A default below the floor is silently clamped
    //       to the floor, so subtracting 134 here would change nothing on screen while
    //       destroying the ~28 px of clearance the paragraph above exists to preserve - "the
    //       default should clear the minimum rather than open ON it".
    //   [M] Nothing on the Profiles page is left in dead space by the extra height. The
    //       right-hand card's heavy list is the sink for slack (see fixedR in
    //       SettingsLayout) and the core map's is the map, so the freed pixels are spent on
    //       the two controls that were competing for them, not on a blank band.
    {
        const SIZE sp = WebSponsorMinSize(dpi);
        if (sp.cx > 0 && sp.cy > 0)
            wantH += static_cast<int>(sp.cy) + theme::Dp(theme::metric::kGap, dpi);
    }
    RECT want = { 0, 0, wantW, wantH };
    AdjustWindowRectEx(&want, WS_OVERLAPPEDWINDOW, FALSE, 0);
    int w = want.right - want.left;
    int h = want.bottom - want.top;
    int availH = work.bottom - work.top;
    if (availH > 0 && h > availH) h = availH;
    int x = work.left + ((work.right - work.left) - w) / 2;
    int y = work.top + ((work.bottom - work.top) - h) / 2;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;

    // No WS_VSCROLL: the sidebar replaced the scrolling column outright.
    // An owned window is otherwise excluded from the taskbar and Alt+Tab. Keep the owner
    // deliberately: it keeps Settings above the tray window and preserves correct closing.
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, kSettingsClass, L"Game Optimizer - Settings",
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                x, y, w, h, owner, nullptr,
                                GetModuleHandleW(nullptr), st);
    if (!hwnd) {
        delete st;
        return;
    }
    g_hSettings = hwnd;
    g_msgHook = SetWindowsHookExW(WH_GETMESSAGE, SettingsMsgHook, nullptr,
                                  GetCurrentThreadId());
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);
}

}  // namespace cd
