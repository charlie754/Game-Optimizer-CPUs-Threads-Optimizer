// Game Optimizer - all Win32 UI. Tray, core map control, settings, first-run wizard.
//
// No .rc dialog templates and no image assets: every icon is drawn with GDI at runtime and
// every window is built from CreateWindowEx, so the repository carries no binary blobs and
// the exe stays DPI-scalable.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>
#include "config.h"
#include "engine.h"
#include "topology.h"

namespace cd {

// ---- App-wide messages -----------------------------------------------------
constexpr UINT WM_APP_TRAY   = WM_APP + 1;   // Shell_NotifyIcon callback
constexpr UINT WM_APP_STATUS = WM_APP + 2;   // engine -> UI, "status changed, redraw"

// ---- Tray menu command ids -------------------------------------------------
// Explorer uses the lowest resource id for the app icon, so keep this below the 40000+ menu ids.
constexpr UINT IDI_APPICON = 101;

// The app's icon, for a window class's hIcon and hIconSm. EVERY top-level window class sets
// both: a class without them shows Windows' generic window icon in its title bar (the IRQ
// readout and the First Run wizard did, visual gate round 6c, 2026-12-07). LoadIcon returns a
// shared icon that is never destroyed.
inline HICON AppIcon() {
    return LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON));
}

enum : UINT {
    IDM_STATUS = 40000,      // disabled, shows the status line
    IDM_SETTINGS,
    IDM_PAUSE,
    IDM_STARTUP,
    IDM_OPENFOLDER,
    IDM_EXIT
};

// BACKGROUND GAME PAUSE rows in the tray menu: one id per EngineStatus::pausableGames entry, in
// order, at most kTrayPauseMaxRows of them. A fixed block well clear of the enum above.
constexpr UINT IDM_BGPAUSE_FIRST = 40100;
constexpr UINT kTrayPauseMaxRows = 16;
constexpr UINT IDM_BGPAUSE_LAST  = IDM_BGPAUSE_FIRST + kTrayPauseMaxRows - 1;
inline bool IsTrayPauseCommand(UINT command) {
    return command >= IDM_BGPAUSE_FIRST && command <= IDM_BGPAUSE_LAST;
}

// ---- Tray ------------------------------------------------------------------
bool TrayInit(HWND hwnd, UINT callbackMsg);
void TrayShutdown();
void TrayUpdate(const EngineStatus& st);          // icon state + tooltip
// The menu also carries, between the status line and Settings: one row per
// st.pausableGames entry (capped at kTrayPauseMaxRows) - "Pause <exe> (minimize + suspend)" when
// !paused, "Resume <exe>" when paused, GRAYED when pid == 0 and !paused - and, when
// st.pauseNotice is non-empty, that sentence as a disabled row.
void TrayShowMenu(HWND hwnd, const EngineStatus& st, bool startWithWindows);
void TrayNotify(const std::wstring& title, const std::wstring& text);

// The profile name the menu row `cmdId` stood for, as captured by the LAST TrayShowMenu call
// (the menu is modal, so that is the menu the click came from). Empty when cmdId is outside
// IDM_BGPAUSE_FIRST..IDM_BGPAUSE_LAST or beyond the rows that menu had. main.cpp passes a
// non-empty answer to Engine::RequestPauseToggle.
std::wstring TrayPauseProfileForCommand(UINT cmdId);

// ---- Core map control ------------------------------------------------------
// A registered child window class. One cell per logical processor, grouped into a labelled
// panel per LLC domain (per processor group above 64 LPs), SMT siblings adjacent. Each cell
// shows its LogicalProcessorIndex; the panel header shows the domain's L3 size.
//
// Live `Parked` state is drawn, because a user staring at a fully parked CCD needs to see
// that rather than wonder why the mask "did nothing" - see docs\spec\03-risks.md §3.
extern const wchar_t* kCoreMapClass;
constexpr WORD CMN_SELECTION_CHANGED = 0x8001;    // sent to the parent as WM_COMMAND

void CoreMapRegister(HINSTANCE hInst);
void CoreMapSetTopology(HWND hMap, const Topology* t);          // borrowed, must outlive
void CoreMapSetSelection(HWND hMap, const std::vector<ULONG>& ids);
std::vector<ULONG> CoreMapGetSelection(HWND hMap);
void CoreMapSetEditable(HWND hMap, bool editable);
void CoreMapRefreshParked(HWND hMap);              // re-reads Parked flags and repaints

// ---- Windows ---------------------------------------------------------------
// Modeless, single-instance; brings an existing window forward. Writes `cfg` back and calls
// Engine::SetConfig on OK/Apply.
void ShowSettings(HWND owner, Config& cfg, const Topology& topo, Engine& engine);

// The live Settings window, or nullptr when it is not open. Used to parent a modal over it.
HWND SettingsWindow();

// The one elevated action this app offers: relaunches this exe as `--vcache-set 1|0` under
// the `runas` verb and waits for it to exit. Defined in settings.cpp, beside the Settings
// checkbox that was its first caller; the startup warning window offers the same disable.
//
// THE ELEVATED CHILD - NOT THE CALLER - WRITES THE UNDO RECORD. Before it disables anything
// it reads the driver's current Start value and saves it to config.ini as
// vcache_original_start, so a caller must never compose that value itself. It must, though,
// re-read config.ini afterwards: the child wrote to DISK, and every in-memory Config this
// process holds is stale from that moment.
//
// Returns false and sets outError. ERROR_CANCELLED means the user declined the UAC prompt,
// which changed nothing at all and is not a failure to report.
bool LaunchVCacheSetElevated(bool disable, DWORD& outError);
bool LaunchVCacheRunElevated(bool run, DWORD& outError);

// The interrupt and DPC readout, opened from one card on the Settings General page.
//
// MODAL over Settings: it runs its own message loop and does not return until its window is
// destroyed, so `cfg` and `topo` are BORROWED LIVE rather than copied - sound only because
// the call is modal, exactly as envwarning.h documents for the same shape.
//
// IT IS READ-ONLY, AND THAT IS THE WHOLE CONTRACT. It samples two per-processor PDH counters
// and reads three registry subkeys under each present PCI device's Device Parameters key,
// with KEY_QUERY_VALUE and nothing wider. It writes no registry value, asks for no elevation,
// restarts no device and changes nothing about scheduling - which is why `cfg` is const and
// why there is no Apply, no journal and no undo: there is nothing to undo.
//
// `engine` may be null. When it is non-null and a profile's game is actually running, the
// group the readout is measured against is that profile's own game mask; otherwise it is the
// machine's default game mask, and the page says which of the two it used.
void ShowInterruptBench(HWND owner, const Config& cfg, const Topology& topo, Engine* engine);

// Three pages: topology confirmation, the Game Mode advisory, first profile.
// Returns false only if the user closed it outright; `cfg.firstRunDone` is set either way
// so it does not reappear every launch.
bool RunFirstRunWizard(HWND owner, Config& cfg, const Topology& topo);

// Modal pickers. Both return an empty string on cancel.
std::wstring PickRunningProcess(HWND owner);   // returns the exe basename
std::wstring BrowseForExe(HWND owner);         // returns a full path

// ---- "We noticed you started a game" prompt --------------------------------
// Shown when the engine detects a running process that looks like a game and no enabled
// profile already covers it.
//
// RULES THIS PROMPT MUST FOLLOW, because an optimiser that interrupts a match is worse than
// one that does nothing:
//   * It NEVER steals focus from a fullscreen game. It is a tray balloon or a small
//     bottom-right toast window with WS_EX_NOACTIVATE, never a modal dialog.
//   * Cancel is remembered. Declining for a given executable must not ask again for that
//     executable unless the user clears it in Settings.
//   * It appears once per game, not once per launch.
//   * Nothing is applied until Apply is pressed. Detection alone never changes scheduling.
enum class GamePromptResult { Dismissed, Apply, Never };

// Modeless; posts WM_APP_GAMEPROMPT to `notify` with the result in wParam and a heap-allocated
// std::wstring* of the exe in lParam, which the receiver takes ownership of and deletes.
void ShowGamePrompt(HWND notify, const std::wstring& exeBaseName,
                    const std::wstring& displayName, const std::wstring& maskName);
constexpr UINT WM_APP_GAMEPROMPT = WM_APP + 3;

}  // namespace cd
