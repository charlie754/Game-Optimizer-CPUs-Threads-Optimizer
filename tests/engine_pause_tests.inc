// Game Optimizer - unit tests for the engine's background-pause integration (BuildTooltip's
// paused suffix, StatusEquivalent coverage through observable behaviour, FindBySpec globbing,
// ProcInfo::threadCount). Included by tests\test_main.cpp just before main(). Task T3 fills this.

#include "bgpause_text.h"

void RunT8jJournalRestoreLiveTest();
void RunT8jTrayRowOrderLiveTest();
void RunT8jAutomaticFailureManualRetryTest();
void RunT8jDisabledProfileResumeRowTest();
void RunT8kFailedSnapshotLiveTest();
void RunT8kEnginePausedUnverifiableLiveTest();
void RunT8kJournalGuardLiveTest();
void RunT9FrontWithoutPauseOthersLiveTest();
void RunT16eTickResumeAfterUnknownLiveTest();
void RunT18ToggleAfterLeavingTheGameTest();
void RunT18bAutomaticPauseAfterLeavingTheGameTest();
#include "bgpause_policy.h"
#include "dpc_monitor.h"
#include "engine.h"
#include "suspender.h"
#include <atomic>
#include <cstring>
#include <thread>

struct CreationTimeReadableGuard {
    CreationTimeReadableGuard() { cd::SetCreationTimeReadableForTests(true); }
    ~CreationTimeReadableGuard() { cd::SetCreationTimeReadableForTests(true); }
};

static void RunBgPauseTextTests() {
    Case("BE1 tray pause row text, app text, and enablement");
    CHECK_EQ(std::wstring(cd::TrayAppPauseText(false)), L"&Pause Game Optimizer");
    CHECK_EQ(std::wstring(cd::TrayAppPauseText(true)), L"&Resume Game Optimizer");
    cd::PausableGameInfo game;
    game.exeName = L"Game&.exe";
    CHECK_EQ(cd::TrayPauseRowText(game),
             L"Pause Game&.exe - no safe process to pause right now");
    CHECK(!cd::TrayPauseRowEnabled(game));
    game.inFront = true;
    CHECK_EQ(cd::TrayPauseRowText(game),
             L"Pause Game&.exe - switch to another window first");
    CHECK(!cd::TrayPauseRowEnabled(game));
    // A target pid with the game in front (its window owned by a child process) stays greyed
    // (Council round 18i, 2026-12-10).
    game.pid = 1234;
    CHECK_EQ(cd::TrayPauseRowText(game),
             L"Pause Game&.exe - switch to another window first");
    CHECK(!cd::TrayPauseRowEnabled(game));
    game.inFront = false;
    CHECK_EQ(cd::TrayPauseRowText(game), L"Pause Game&.exe (minimize + suspend)");
    CHECK(cd::TrayPauseRowEnabled(game));
    game.inFront = true;
    game.paused = true;
    CHECK_EQ(cd::TrayPauseRowText(game), L"Resume Game&.exe");
    game.pid = 0;
    CHECK(cd::TrayPauseRowEnabled(game));

    Case("BE2 tray pause notice truncation boundary");
    const std::wstring notice120(120, L'x');
    const std::wstring notice121(121, L'x');
    CHECK_EQ(cd::TrayNoticeRowText(notice120), notice120);
    CHECK_EQ(cd::TrayNoticeRowText(notice121), std::wstring(117, L'x') + L"...");
    CHECK_EQ(cd::TrayNoticeRowText(L"short notice"), L"short notice");

    Case("BE3 background pause checkbox and warning text");
    CHECK_EQ(std::wstring(cd::BgPauseCheckboxText()),
             L"Pause and minimize this game while another game is in front");
    const std::wstring gameExe = L"bgpause_dummy.exe";
    const std::wstring onHold = cd::AutoPinOnHoldText(gameExe);
    // Review W2-S (V12), 2026-12-06: both readings now say what is KEPT while the game is
    // behind, instead of only that it is behind; shortened to two lines in Council round 1.
    CHECK_EQ(onHold, L"On hold - bgpause_dummy.exe is not in front, so no new apps are tagged "
                     L"AUTO. Tagged ones stay put.");
    const std::wstring gamePaused = cd::AutoPinGamePausedText(gameExe);
    CHECK_EQ(gamePaused, L"On hold - bgpause_dummy.exe is paused by Game Optimizer. Its CPU sets "
                         L"and AUTO apps are kept.");
    CHECK(gamePaused != onHold);
    std::wstring statusWording = onHold;
    const size_t gameOffset = statusWording.find(gameExe);
    CHECK(gameOffset != std::wstring::npos);
    if (gameOffset != std::wstring::npos) statusWording.erase(gameOffset, gameExe.size());
    CHECK(statusWording.find(L"Pause") == std::wstring::npos);
    CHECK(statusWording.find(L"pause") == std::wstring::npos);
    CHECK_EQ(std::wstring(cd::BgPauseWarningText()),
             L"Automatic pause needs \"Pause other games\" ticked on the game in front; the tray can "
             L"pause it while it is not in front. Best for single-player games. Do not enable on online multiplayer or anti-cheat-"
             L"protected games: suspending can trigger disconnects or anti-cheat kicks. Audio may "
             L"loop briefly on some engines; save before alt-tabbing. If Game Optimizer crashes or is ended from "
             L"Task Manager while a game is paused, that game stays frozen until Game Optimizer starts "
             L"again.");

    Case("BE3b on-hold readings lead with the game and fit the two-line status row");
    // The status control is Dp(34) tall - two lines of about 64 characters at the narrowest
    // column - so both readings stay within 116 characters (128 less a word-wrap allowance)
    // with a realistic 30-character exe name (Council round 1, 2026-12-06), and both open
    // with the same prefix so the two states read as one family.
    {
        const std::wstring exe = L"CyberpunkPhantomLiberty207.exe";
        CHECK_EQ(static_cast<int>(exe.size()), 30);
        const std::wstring hold = cd::AutoPinOnHoldText(exe);
        const std::wstring kept = cd::AutoPinGamePausedText(exe);
        const std::wstring prefix = L"On hold - " + exe + L" ";
        CHECK(hold.compare(0, prefix.size(), prefix) == 0);
        CHECK(kept.compare(0, prefix.size(), prefix) == 0);
        CHECK(hold.size() <= 116);
        CHECK(kept.size() <= 116);
    }

    Case("BE4 suspended column outcomes");
    cd::ThreadSuspendState unknown;
    CHECK_EQ(std::wstring(cd::SuspendedColumnText(false, unknown)), L"unknown");
    CHECK_EQ(std::wstring(cd::SuspendedColumnText(true, unknown)), L"Yes (by Game Optimizer)");

    cd::ThreadSuspendState external;
    external.ok = true;
    external.threads = 4;
    external.suspendedThreads = 3;
    CHECK_EQ(std::wstring(cd::SuspendedColumnText(false, external)), L"Yes (external)");

    cd::ThreadSuspendState running;
    running.ok = true;
    running.threads = 4;
    running.suspendedThreads = 2;
    CHECK_EQ(std::wstring(cd::SuspendedColumnText(false, running)), L"No");
}

static void RunBgPauseTooltipTests() {
    Case("BE5 BuildTooltip paused suffixes and truncation");

    cd::EngineStatus idle;
    idle.pausedGames.push_back(cd::PausedGameInfo());
    idle.pausedGames[0].exeName = L"PBZ.exe";
    CHECK_EQ(cd::BuildTooltip(idle), L"Game Optimizer - idle (PBZ paused)");

    idle.pausedGames.push_back(cd::PausedGameInfo());
    idle.pausedGames[1].exeName = L"Second.exe";
    CHECK_EQ(cd::BuildTooltip(idle), L"Game Optimizer - idle (2 games paused)");

    cd::EngineStatus active;
    active.active = true;
    active.profileName = L"Overwatch";
    active.gameMaskName = L"Cache";
    active.heavyCount = 4;
    active.heavyMaskName = L"Freq";
    active.pausedGames.push_back(cd::PausedGameInfo());
    active.pausedGames[0].exeName = L"PBZ.exe";
    CHECK_EQ(cd::BuildTooltip(active), L"Overwatch: Cache - 4 processes on Freq (PBZ paused)");
    active.pausedGames.push_back(cd::PausedGameInfo());
    CHECK_EQ(cd::BuildTooltip(active), L"Overwatch: Cache - 4 processes on Freq (2 games paused)");

    cd::EngineStatus degraded = active;
    degraded.pausedGames.clear();
    degraded.pausedGames.push_back(cd::PausedGameInfo());
    degraded.pausedGames[0].exeName = L"PBZ.exe";
    degraded.blockedCount = 2;
    degraded.gameProcCount = 4;
    degraded.heavyCount = 2;
    CHECK_EQ(cd::BuildTooltip(degraded),
             L"Overwatch: Cache - 2 of 6 processes not moved (PBZ paused)");
    degraded.pausedGames.push_back(cd::PausedGameInfo());
    CHECK_EQ(cd::BuildTooltip(degraded),
             L"Overwatch: Cache - 2 of 6 processes not moved (2 games paused)");

    cd::EngineStatus longText;
    longText.active = true;
    longText.profileName = std::wstring(150, L'P');
    longText.gameMaskName = L"Cache";
    longText.heavyCount = 4;
    longText.heavyMaskName = L"Freq";
    longText.pausedGames.push_back(cd::PausedGameInfo());
    longText.pausedGames[0].exeName = L"PBZ.exe";
    const std::wstring tooltip = cd::BuildTooltip(longText);
    CHECK_EQ(static_cast<int>(tooltip.size()), 127);
    CHECK(tooltip.size() >= std::wstring(L" (PBZ paused)").size());
    CHECK(tooltip.compare(tooltip.size() - 13, 13, L" (PBZ paused)") == 0);

    Case("BE10 governing pill text and paused-profile helper");
    // Two states: the profile governs whether or not its game is in front (Council round 1,
    // 2026-12-06, which removed W2-S's ON HOLD state).
    CHECK_EQ(std::wstring(cd::GoverningPillText(true)), L"PAUSED");
    CHECK_EQ(std::wstring(cd::GoverningPillText(false)), L"NOW");

    cd::EngineStatus paused;
    paused.pausableGames.push_back(cd::PausableGameInfo());
    paused.pausableGames[0].profile = L"VGDummy";
    paused.pausableGames[0].paused = true;
    CHECK(cd::ProfileGamePausedByOptimizer(paused, L"vgdummy"));
    CHECK(cd::ProfileGamePausedByOptimizer(paused, L"VGDummy"));
    CHECK(!cd::ProfileGamePausedByOptimizer(paused, L"Other"));

    cd::EngineStatus running = paused;
    running.pausableGames[0].paused = false;
    CHECK(!cd::ProfileGamePausedByOptimizer(running, L"VGDummy"));

    cd::EngineStatus empty;
    CHECK(!cd::ProfileGamePausedByOptimizer(empty, L"VGDummy"));
}

static void RunBgPauseProcwatchTests() {
    Case("BE6 ProcessSnapshot glob matching and ghost resolution");
    cd::ProcessSnapshot snap;
    CHECK(snap.Take(nullptr, 250, 1, 0));
    CHECK(!snap.FindBySpec(L"cd_tests*.exe").empty());
    CHECK(!snap.FindBySpec(L"CD_TESTS.EXE").empty());
    CHECK(snap.FindBySpec(L"nomatch*.exe").empty());
    CHECK_EQ(cd::ResolveGhostWindowPid(nullptr), 0ul);
    CHECK_EQ(cd::ResolveGhostWindowPid(::GetConsoleWindow()), 0ul);
}

static void RunExtremePureTests() {
    Case("T7 pure extreme-mode helpers");

    struct PriorityExpectation {
        DWORD value;
        bool cap;
        bool raise;
    };
    const PriorityExpectation expectations[] = {
        { IDLE_PRIORITY_CLASS, false, true },
        { BELOW_NORMAL_PRIORITY_CLASS, false, true },
        { NORMAL_PRIORITY_CLASS, false, true },
        { ABOVE_NORMAL_PRIORITY_CLASS, true, true },
        { HIGH_PRIORITY_CLASS, true, false },
        { REALTIME_PRIORITY_CLASS, false, false },
        { 0, false, false },
        { 0x12345u, false, false }
    };
    for (size_t i = 0; i < _countof(expectations); ++i) {
        CHECK_EQ(cd::HeavyPriorityNeedsCap(expectations[i].value), expectations[i].cap);
        CHECK_EQ(cd::GamePriorityNeedsRaise(expectations[i].value), expectations[i].raise);
    }
    CHECK_EQ(cd::SkipCore0MaskName(L"All"), L"All (skip Core 0)");
    CHECK_EQ(cd::SkipCore0MaskName(L""), L" (skip Core 0)");

    Case("T8b synthetic Extreme Inspect mask resolves to base ids");
    cd::Topology topo;
    cd::CpuSetEntry core0;
    core0.Id = 256;
    core0.LogicalProcessorIndex = 0;
    core0.CoreIndex = 0;
    topo.entries.push_back(core0);
    cd::CpuSetEntry core1;
    core1.Id = 257;
    core1.LogicalProcessorIndex = 1;
    core1.CoreIndex = 1;
    topo.entries.push_back(core1);
    cd::Config cfg;
    cd::Mask base;
    base.name = L"All";
    base.ids.push_back(256);
    base.ids.push_back(257);
    cfg.masks.push_back(base);
    std::wstring baseName;
    std::vector<ULONG> ids;
    CHECK(cd::ResolveExtremeInspectMask(cfg, topo, L"All (skip Core 0)", baseName, ids));
    CHECK_EQ(baseName, L"All");
    CHECK_EQ(ids, std::vector<ULONG>({257u}));
}

static void RunNullForegroundRepausePolicyTests() {
    Case("T8c null-foreground re-pause requires live background-pause setting");

    cd::Profile enabled;
    enabled.enabled = true;
    enabled.pauseInBackground = true;
    CHECK(cd::ShouldRepauseNullForeground(false, &enabled, false, nullptr));
    CHECK(!cd::ShouldRepauseNullForeground(true, &enabled, false, nullptr));

    cd::Profile disabled = enabled;
    disabled.enabled = false;
    CHECK(!cd::ShouldRepauseNullForeground(false, &disabled, false, nullptr));

    cd::Profile foregroundOnly = enabled;
    foregroundOnly.pauseInBackground = false;
    CHECK(!cd::ShouldRepauseNullForeground(false, &foregroundOnly, false, nullptr));
    CHECK(!cd::ShouldRepauseNullForeground(false, nullptr, false, nullptr));

    Case("T15b null-foreground re-pause respects the front game's box");
    cd::Profile setting;
    setting.enabled = true;
    setting.pauseInBackground = true;
    cd::Profile pauser;
    pauser.pauseOthers = true;
    cd::Profile front;
    front.enabled = true;
    front.pauseOthers = false;
    CHECK(!cd::ShouldRepauseNullForeground(false, &setting, false, &pauser, &front));
    CHECK(cd::ShouldRepauseNullForeground(false, &setting, true, &pauser, &front));
    front.pauseOthers = true;
    CHECK(cd::ShouldRepauseNullForeground(false, &setting, false, &pauser, &front));
    front.enabled = false;
    front.pauseOthers = false;
    CHECK(cd::ShouldRepauseNullForeground(false, &setting, false, &pauser, &front));
    CHECK(cd::ShouldRepauseNullForeground(false, &setting, false, &pauser, nullptr));
    CHECK(!cd::ShouldRepauseNullForeground(true, &setting, false, &pauser, nullptr));

    Case("T8f2 null-foreground timeout keeps the foreground owner");
    const std::vector<DWORD> descendants = { 202u, 303u };
    CHECK(cd::NullForegroundEntryOwnsForeground(101u, 101u, descendants));
    CHECK(cd::NullForegroundEntryOwnsForeground(202u, 101u, descendants));
    CHECK(!cd::NullForegroundEntryOwnsForeground(404u, 101u, descendants));
    CHECK(!cd::NullForegroundEntryOwnsForeground(0u, 101u, descendants));
}

static void RunT16ForegroundResumeSelectionTests() {
    Case("T16 foreground resume needs a proven descendant");
    const std::vector<std::pair<DWORD, ULONGLONG>> paused = {
        std::make_pair(101u, 1001ull), std::make_pair(202u, 2002ull),
        std::make_pair(303u, 3003ull)};
    const auto yes = [](DWORD, DWORD, ULONGLONG) { return cd::Descent::Yes; };
    CHECK(cd::SelectForegroundResumes(paused, 0u, yes).empty());
    CHECK(cd::SelectForegroundResumes(paused, 202u, yes) == std::vector<size_t>({1u}));

    const std::vector<cd::Descent> answers = {
        cd::Descent::Yes, cd::Descent::Unknown, cd::Descent::No};
    const auto mixed = [&answers](DWORD, DWORD ancestor, ULONGLONG) {
        return answers[(ancestor / 101u) - 1u];
    };
    CHECK(cd::SelectForegroundResumes(paused, 404u, mixed) == std::vector<size_t>({0u}));

    const auto unknown = [](DWORD, DWORD, ULONGLONG) { return cd::Descent::Unknown; };
    CHECK(cd::SelectForegroundResumes(paused, 404u, unknown).empty());
}

namespace bgpause_engine_test_detail {

HANDLE g_liveChildJob = nullptr;
HANDLE g_detachedChildJob = nullptr;
bool g_reportedStubProcessJob = false;
bool g_reportedDetachedWindowProcessJob = false;
bool g_reportedExtremeChildrenJob = false;
HWND g_notForegroundWindow = nullptr;
HINSTANCE g_notForegroundWindowInstance = nullptr;
bool g_notForegroundWindowClassRegistered = false;
std::wstring g_notForegroundWindowClassName;

class SuspendedChildWatchdog {
public:
    explicit SuspendedChildWatchdog(HANDLE child)
        : process_(nullptr), stopEvent_(::CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          finished_(false), caseName_(g_case), worker_() {
        if (child == nullptr || stopEvent_ == nullptr ||
            ::DuplicateHandle(::GetCurrentProcess(), child, ::GetCurrentProcess(), &process_,
                              PROCESS_SUSPEND_RESUME, FALSE, 0) == FALSE) {
            if (stopEvent_ != nullptr) {
                ::CloseHandle(stopEvent_);
                stopEvent_ = nullptr;
            }
            process_ = nullptr;
            return;
        }
        worker_ = std::thread([this]() { Watch(); });
    }

    ~SuspendedChildWatchdog() {
        finished_.store(true, std::memory_order_release);
        if (stopEvent_ != nullptr) ::SetEvent(stopEvent_);
        if (worker_.joinable()) worker_.join();
        if (process_ != nullptr) ::CloseHandle(process_);
        if (stopEvent_ != nullptr) ::CloseHandle(stopEvent_);
    }

    SuspendedChildWatchdog(const SuspendedChildWatchdog&) = delete;
    SuspendedChildWatchdog& operator=(const SuspendedChildWatchdog&) = delete;

private:
    typedef LONG (NTAPI *NtResumeProcessFn)(HANDLE);

    void Watch() {
        if (::WaitForSingleObject(stopEvent_, 15000) != WAIT_TIMEOUT) return;
        if (finished_.load(std::memory_order_acquire)) return;

        HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
        NtResumeProcessFn resume = ntdll == nullptr
                                       ? nullptr
                                       : reinterpret_cast<NtResumeProcessFn>(
                                             ::GetProcAddress(ntdll, "NtResumeProcess"));
        if (resume != nullptr) resume(process_);
        ++g_total;
        ++g_failed;
        std::printf("FAIL [%s] watchdog resumed a suspended test child after 15 s\n",
                    caseName_.c_str());
    }

    HANDLE process_;
    HANDLE stopEvent_;
    std::atomic<bool> finished_;
    std::string caseName_;
    std::thread worker_;
};

DWORD ForegroundPidForTests() {
    const HWND foreground = ::GetForegroundWindow();
    if (foreground == nullptr) return 0;
    DWORD pid = cd::ResolveGhostWindowPid(foreground);
    if (pid == 0) ::GetWindowThreadProcessId(foreground, &pid);
    return pid;
}

bool CreateNotForegroundWindow(std::string& reason) {
    if (g_notForegroundWindow != nullptr && ::IsWindow(g_notForegroundWindow)) return true;

    if (!g_notForegroundWindowClassRegistered) {
        g_notForegroundWindowInstance = ::GetModuleHandleW(nullptr);
        g_notForegroundWindowClassName =
            L"bgpause_test_not_foreground_" +
            std::to_wstring(static_cast<unsigned long>(::GetCurrentProcessId()));
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &::DefWindowProcW;
        windowClass.hInstance = g_notForegroundWindowInstance;
        windowClass.lpszClassName = g_notForegroundWindowClassName.c_str();
        if (::RegisterClassW(&windowClass) == 0) {
            reason = "RegisterClassW for foreground helper failed";
            return false;
        }
        g_notForegroundWindowClassRegistered = true;
    }

    g_notForegroundWindow = ::CreateWindowExW(
        0, g_notForegroundWindowClassName.c_str(), L"", WS_POPUP, 0, 0, 1, 1, nullptr,
        nullptr, g_notForegroundWindowInstance, nullptr);
    if (g_notForegroundWindow == nullptr) {
        reason = "CreateWindowExW for foreground helper failed";
        return false;
    }
    return true;
}

// Defined below: a visible, unowned top-level window. For the test page that is mshta's
// "Internet Explorer_Hidden" window, which only says the process is up: the page's own frame is
// an owned window [M 2026-12-09, scratchpad htawin_probe.cpp]. Never use it as the game's window.
HWND FindWindowForPid(DWORD pid);

void PumpForegroundHelperMessages() {
    MSG message = {};
    while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            ::PostQuitMessage(static_cast<int>(message.wParam));
            return;
        }
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
}

// A test window takes the foreground by itself whenever any process on the desktop holds an
// outstanding AllowSetForegroundWindow(ASFW_ANY) grant, until the next keyboard or mouse input
// [M 2026-12-09, scratchpad fggrant_probe.cpp: with no grant an mshta test window never took the
// foreground in 6 s; after a short-lived process granted ASFW_ANY and exited, each of two new test
// windows took it 31 and 47 ms after its start and kept it, desktop idle]. The Gate B harness
// grants ASFW_ANY (its own window switches fail without it) and this helper used to, so on an
// idle desktop the T8 windows took the foreground and the engine rightly refused to pause a game
// in front (Gate A on 1fa818e, run 1: T8b, both T8j and both T8k failed; the engine log says "no
// cached safe target" and "Aborted"). The page's frame is an owned window that stays hidden when
// the child starts hidden, as every T8 child does, and its caption becomes "T8b test window ready"
// about 1.2 s after the start, once the page's script and onload have run [M 2026-12-09, scratchpad
// htawin_probe.cpp, shown and hidden starts]. Until T17i the ready check read only the visible
// unowned window, mshta's caption-less "Internet Explorer_Hidden", so it never saw " ready" and
// waited the full 6 s in all 16 calls of each Gate A run on c4986d6; it now reads every top-level
// window of the process. A window can still take the foreground back after the helper moved it
// away (T8b failed that way under a planted grant on c4986d6; how it re-activates is not known),
// and the engine's pause target can be up to 2 s old, so a toggle right after the move may be
// refused (src\engine.cpp FastPath; the T8b retry covers it).
// So: wait until the page reports it has loaded, never grant ASFW_ANY here, and confirm the window
// stays out of front for a moment after the focus moves away. A window that takes the foreground
// back is reported (the caller prints SKIPPED), never read as an engine miss.
// ponytail: the ready wait is 6 s and the stay-out watch 300 ms; a test window that activates
// itself later still fails its pause check, and the fix then is a test window that never
// activates itself.
struct ReadyCaptionSearch {
    DWORD pid;
    bool ready;
};

BOOL CALLBACK FindReadyCaptionProc(HWND hwnd, LPARAM data) {
    ReadyCaptionSearch* search = reinterpret_cast<ReadyCaptionSearch*>(data);
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid) return TRUE;
    wchar_t title[64] = {};
    ::GetWindowTextW(hwnd, title, 64);  // another process's window: reads the caption, sends nothing
    if (std::wstring(title).find(L" ready") == std::wstring::npos) return TRUE;
    search->ready = true;
    return FALSE;
}

// True once any top-level window of the process, hidden or shown, owned or not, has a caption
// containing " ready": the page's frame after its onload (see above).
bool TestWindowReady(DWORD pid) {
    ReadyCaptionSearch search = { pid, false };
    ::EnumWindows(&FindReadyCaptionProc, reinterpret_cast<LPARAM>(&search));
    return search.ready;
}

bool EnsureNotForeground(DWORD childPid, std::string& reason) {
    reason.clear();
    const ULONGLONG readyDeadline = ::GetTickCount64() + 6000ull;
    while (::GetTickCount64() < readyDeadline && !TestWindowReady(childPid)) {
        PumpForegroundHelperMessages();
        ::Sleep(10);
    }
    if (!TestWindowReady(childPid)) {
        std::printf("TEST: EnsureNotForeground: the test page did not report loaded within 6 s\n");
    }
    const ULONGLONG settleDeadline = ::GetTickCount64() + 150ull;
    while (::GetTickCount64() < settleDeadline && ForegroundPidForTests() != childPid) {
        PumpForegroundHelperMessages();
        ::Sleep(5);
    }

    const auto staysOutFor = [&](ULONGLONG budgetMs) {
        const ULONGLONG deadline = ::GetTickCount64() + budgetMs;
        while (::GetTickCount64() < deadline) {
            PumpForegroundHelperMessages();
            if (ForegroundPidForTests() == childPid) return false;
            ::Sleep(5);
        }
        return true;
    };
    const auto staysOut = [&](const char* step) {
        if (staysOutFor(300ull)) return true;
        reason = std::string("the test window took the foreground back within 300 ms after step ") +
                 step + " (an outstanding foreground grant on this desktop)";
        std::printf("TEST: EnsureNotForeground: %s\n", reason.c_str());
        return false;
    };

    // Out of front now: done if it stays out; a late activation falls through to the helper.
    if (ForegroundPidForTests() != childPid && staysOutFor(300ull)) return true;
    if (!CreateNotForegroundWindow(reason)) return false;

    const HWND initialForeground = ::GetForegroundWindow();
    DWORD foregroundThreadId = 0;
    if (initialForeground != nullptr) {
        foregroundThreadId = ::GetWindowThreadProcessId(initialForeground, nullptr);
    }
    const DWORD helperThreadId = ::GetCurrentThreadId();
    const bool attachedToForeground =
        foregroundThreadId != 0 && foregroundThreadId != helperThreadId &&
        ::AttachThreadInput(helperThreadId, foregroundThreadId, TRUE) != FALSE;
    ::ShowWindowAsync(g_notForegroundWindow, SW_SHOWNA);
    ::SetForegroundWindow(g_notForegroundWindow);
    ::SwitchToThisWindow(g_notForegroundWindow, TRUE);
    ::SetForegroundWindow(g_notForegroundWindow);
    if (attachedToForeground) ::AttachThreadInput(helperThreadId, foregroundThreadId, FALSE);

    const auto pumpUntilMoved = [&](ULONGLONG budgetMs, const char* step) {
        const ULONGLONG deadline = ::GetTickCount64() + budgetMs;
        while (::GetTickCount64() < deadline) {
            MSG message = {};
            while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) {
                    ::PostQuitMessage(static_cast<int>(message.wParam));
                    reason = std::string("foreground helper received WM_QUIT after step ") + step;
                    return false;
                }
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
            if (ForegroundPidForTests() != childPid) {
                std::printf("TEST: EnsureNotForeground moved focus in step %s\n", step);
                return true;
            }
            ::Sleep(1);
        }
        return false;
    };

    if (pumpUntilMoved(500ull, "a")) return staysOut("a");
    if (!reason.empty()) return false;

    const HWND foreground = ::GetForegroundWindow();
    if (foreground != nullptr) ::ShowWindowAsync(foreground, SW_MINIMIZE);
    if (pumpUntilMoved(1000ull, "b")) return staysOut("b");
    if (reason.empty()) {
        reason = "foreground helper did not move focus after step a "
                 "(ShowWindow/SwitchToThisWindow/SetForegroundWindow) "
                 "and step b (ShowWindowAsync(SW_MINIMIZE)) within 1500 ms";
    }
    return false;
}

void DestroyNotForegroundWindow() {
    if (g_notForegroundWindow != nullptr) {
        ::DestroyWindow(g_notForegroundWindow);
        g_notForegroundWindow = nullptr;
    }
    if (g_notForegroundWindowClassRegistered) {
        ::UnregisterClassW(g_notForegroundWindowClassName.c_str(),
                           g_notForegroundWindowInstance);
        g_notForegroundWindowClassRegistered = false;
    }
    g_notForegroundWindowClassName.clear();
    g_notForegroundWindowInstance = nullptr;
}

HANDLE CreateLiveChildJob() {
    HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr) {
        std::printf("TEST: CreateJobObject failed (error %lu)\n",
                    static_cast<unsigned long>(::GetLastError()));
        return nullptr;
    }

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                   sizeof(limits))) {
        std::printf("TEST: SetInformationJobObject failed (error %lu)\n",
                    static_cast<unsigned long>(::GetLastError()));
        ::CloseHandle(job);
        return nullptr;
    }
    return job;
}

void AssignLiveChildToJob(HANDLE process, const char* childType) {
    if (process == nullptr) return;

    bool* reported = nullptr;
    HANDLE* job = &g_liveChildJob;
    if (std::strcmp(childType, "DetachedWindowProcess") == 0) {
        job = &g_detachedChildJob;
        reported = &g_reportedDetachedWindowProcessJob;
    } else if (std::strcmp(childType, "StubProcess") == 0) {
        reported = &g_reportedStubProcessJob;
    } else if (std::strcmp(childType, "ExtremeChildren") == 0) {
        reported = &g_reportedExtremeChildrenJob;
    }

    if (reported != nullptr && !*reported) {
        BOOL inJob = FALSE;
        const BOOL queryOk = ::IsProcessInJob(process, nullptr, &inJob);
        std::printf("TEST: IsProcessInJob(%s) query=%d inJob=%d\n", childType,
                    queryOk != FALSE, inJob != FALSE);
        *reported = true;
    }

    if (*job == nullptr) *job = CreateLiveChildJob();
    if (*job == nullptr) return;
    if (!::AssignProcessToJobObject(*job, process)) {
        const DWORD error = ::GetLastError();
        std::printf("TEST: AssignProcessToJobObject failed for %s (error %lu)\n", childType,
                    static_cast<unsigned long>(error));
    }
}

void DestroyLiveChildJob() {
    if (g_detachedChildJob != nullptr) {
        ::CloseHandle(g_detachedChildJob);
        g_detachedChildJob = nullptr;
    }
    if (g_liveChildJob != nullptr) {
        ::CloseHandle(g_liveChildJob);
        g_liveChildJob = nullptr;
    }
}

struct StubProcess {
    PROCESS_INFORMATION pi;
    std::wstring directory;
    std::wstring image;

    StubProcess() : pi(), directory(), image() {}
    ~StubProcess() {
        if (pi.hProcess != nullptr) {
            ::TerminateProcess(pi.hProcess, 0);
            ::WaitForSingleObject(pi.hProcess, 2000);
            ::CloseHandle(pi.hProcess);
        }
        if (pi.hThread != nullptr) ::CloseHandle(pi.hThread);
        if (!image.empty()) ::DeleteFileW(image.c_str());
        if (!directory.empty()) ::RemoveDirectoryW(directory.c_str());
    }

    bool Start() {
        const DWORD pid = ::GetCurrentProcessId();
        wchar_t temp[MAX_PATH] = {};
        const DWORD n = ::GetTempPathW(_countof(temp), temp);
        if (n == 0 || n >= _countof(temp)) return false;
        directory.assign(temp, n);
        directory += L"bgpt3-" + std::to_wstring(static_cast<unsigned long>(pid));
        if (!::CreateDirectoryW(directory.c_str(), nullptr) &&
            ::GetLastError() != ERROR_ALREADY_EXISTS) return false;
        image = directory + L"\\bgpstub" + std::to_wstring(static_cast<unsigned long>(pid)) +
                L".exe";
        if (!::CopyFileW(L"C:\\Windows\\System32\\cmd.exe", image.c_str(), TRUE)) return false;

        std::wstring command = L"\"" + image + L"\" /c ping -n 30 127.0.0.1 >nul";
        std::vector<wchar_t> mutableCommand(command.begin(), command.end());
        mutableCommand.push_back(L'\0');
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        const BOOL started = ::CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr,
                                              FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                                              &pi);
        if (started) AssignLiveChildToJob(pi.hProcess, "StubProcess");
        return started != FALSE;
    }
};

struct DetachedWindowProcess {
    PROCESS_INFORMATION pi;
    std::wstring directory;
    std::wstring image;
    std::wstring page;

    DetachedWindowProcess() : pi(), directory(), image(), page() {}
    ~DetachedWindowProcess() {
        if (pi.hProcess != nullptr) {
            ::TerminateProcess(pi.hProcess, 0);
            ::WaitForSingleObject(pi.hProcess, 2000);
            ::CloseHandle(pi.hProcess);
        }
        if (pi.hThread != nullptr) ::CloseHandle(pi.hThread);
        if (!image.empty()) ::DeleteFileW(image.c_str());
        if (!page.empty()) ::DeleteFileW(page.c_str());
        if (!directory.empty()) ::RemoveDirectoryW(directory.c_str());
    }

    // spawnPingChild: the page also starts a hidden `ping -n 30 127.0.0.1`, which is then a
    // child process of this window process (T16e uses it as the game's own child).
    bool Start(std::wstring& reason, bool showWindow = false, bool spawnPingChild = false) {
        wchar_t temp[MAX_PATH] = {};
        const DWORD n = ::GetTempPathW(_countof(temp), temp);
        if (n == 0 || n >= _countof(temp)) {
            reason = L"GetTempPathW failed";
            return false;
        }
        const std::wstring base = std::wstring(temp, n) + L"bgpt8b-" +
                                  std::to_wstring(static_cast<unsigned long>(
                                      ::GetCurrentProcessId()));
        for (unsigned suffix = 0; suffix < 100; ++suffix) {
            directory = base;
            if (suffix != 0) directory += L"-" + std::to_wstring(suffix);
            if (::CreateDirectoryW(directory.c_str(), nullptr)) break;
            if (::GetLastError() != ERROR_ALREADY_EXISTS) {
                reason = L"CreateDirectoryW failed";
                return false;
            }
            directory.clear();
        }
        if (directory.empty()) {
            reason = L"temporary test directory is busy";
            return false;
        }

        image = directory + L"\\bgpt8bwindow" +
                std::to_wstring(static_cast<unsigned long>(::GetCurrentProcessId())) + L".exe";
        if (!::CopyFileW(L"C:\\Windows\\System32\\mshta.exe", image.c_str(), TRUE)) {
            reason = L"CopyFileW(mshta.exe) failed";
            return false;
        }
        page = directory + L"\\bgpt8bwindow" +
               std::to_wstring(static_cast<unsigned long>(::GetCurrentProcessId())) + L".hta";
        {
            const std::string pagePath = Utf8(page);
            std::ofstream pageFile(pagePath.c_str(), std::ios::out | std::ios::binary);
            if (!pageFile) {
                reason = L"could not create the temporary test window page";
                return false;
            }
            pageFile << "<html><head><title>T8b test window</title></head><body>"
                        "T8b test window</body><script>window.resizeTo(500,300);"
                        "window.moveTo(100,100);";
            if (spawnPingChild) {
                pageFile << "try{new ActiveXObject('WScript.Shell').Run("
                            "'ping -n 30 127.0.0.1',0,false);}catch(t16eError){}";
            }
            pageFile << "var t8bHold=[];"
                        "for(var t8bBlock=0;t8bBlock<40;++t8bBlock){"
                        "var t8bData=new Array(262144);"
                        "for(var t8bIndex=0;t8bIndex<t8bData.length;++t8bIndex)"
                        "t8bData[t8bIndex]=t8bIndex;t8bHold.push(t8bData);}"
                        "window.onload=function(){document.title='T8b test window ready';};"
                        "setInterval(function(){},1000);</script></html>";
        }

        cd::ProcessSnapshot snapshot;
        snapshot.Take(nullptr, 100, 1, 0);
        HANDLE parent = nullptr;
        const std::vector<DWORD> shells = snapshot.FindBySpec(L"explorer.exe");
        for (size_t i = 0; i < shells.size() && parent == nullptr; ++i) {
            parent = ::OpenProcess(PROCESS_CREATE_PROCESS | PROCESS_QUERY_LIMITED_INFORMATION,
                                   FALSE, shells[i]);
        }
        if (parent == nullptr) {
            reason = L"no unelevated explorer.exe parent handle";
            return false;
        }

        SIZE_T attributeBytes = 0;
        ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
        std::vector<BYTE> attributeStorage(attributeBytes);
        STARTUPINFOEXW startup = {};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags |= STARTF_USESHOWWINDOW;
        startup.StartupInfo.wShowWindow = showWindow ? SW_SHOWNOACTIVATE : SW_HIDE;
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
            attributeStorage.data());
        if (!::InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0,
                                                 &attributeBytes)) {
            reason = L"InitializeProcThreadAttributeList failed";
            ::CloseHandle(parent);
            return false;
        }
        if (!::UpdateProcThreadAttribute(startup.lpAttributeList, 0,
                                         PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &parent,
                                         sizeof(parent), nullptr, nullptr)) {
            reason = L"UpdateProcThreadAttribute failed";
            ::DeleteProcThreadAttributeList(startup.lpAttributeList);
            ::CloseHandle(parent);
            return false;
        }

        const std::wstring commandText = L"\"" + image + L"\" \"" + page + L"\"";
        std::vector<wchar_t> command(commandText.begin(), commandText.end());
        command.push_back(L'\0');
        const DWORD flags = EXTENDED_STARTUPINFO_PRESENT | DETACHED_PROCESS;
        const BOOL started = ::CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
                                              flags, nullptr, nullptr, &startup.StartupInfo,
                                              &pi);
        ::DeleteProcThreadAttributeList(startup.lpAttributeList);
        ::CloseHandle(parent);
        if (!started) {
            reason = L"CreateProcessW with detached parent failed";
            return false;
        }
        AssignLiveChildToJob(pi.hProcess, "DetachedWindowProcess");
        return true;
    }
};

struct WindowSearch {
    DWORD pid;
    HWND window;
};

BOOL CALLBACK FindWindowForPidProc(HWND hwnd, LPARAM data) {
    WindowSearch* search = reinterpret_cast<WindowSearch*>(data);
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    if (pid == search->pid && ::GetWindow(hwnd, GW_OWNER) == nullptr &&
        ::IsWindowVisible(hwnd)) {
        search->window = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND FindWindowForPid(DWORD pid) {
    WindowSearch search = { pid, nullptr };
    ::EnumWindows(&FindWindowForPidProc, reinterpret_cast<LPARAM>(&search));
    return search.window;
}

bool IsDescendantOfCurrentProcess(DWORD pid) {
    cd::ProcessSnapshot snapshot;
    if (!snapshot.Take(nullptr, 100, 1, 0)) return true;
    const std::vector<DWORD> descendants = snapshot.Descendants(::GetCurrentProcessId());
    return std::find(descendants.begin(), descendants.end(), pid) != descendants.end();
}

bool DetectTestTopology(cd::Topology& topo) {
    std::wstring error;
    if (!cd::DetectTopology(topo, &error)) return false;
    return topo.totalLogicalProcessors > 0;
}

cd::Config MakePauseTestConfig(const std::wstring& gameName, const cd::Topology& topo,
                               const wchar_t* profileName, bool extreme) {
    cd::Config cfg;
    cfg.masks = cd::DeriveMasks(topo);
    cd::Profile profile;
    profile.name = profileName;
    profile.game = gameName;
    profile.gameMask = topo.defaultGameMask;
    profile.heavyMask = topo.defaultHeavyMask;
    profile.autoPin = false;
    profile.extremeMode = extreme;
    profile.pauseInBackground = true;
    profile.pauseOthers = true;
    cfg.profiles.push_back(profile);
    return cfg;
}

std::wstring TestJournalPath(const wchar_t* name) {
    wchar_t temp[MAX_PATH] = {};
    const DWORD n = ::GetTempPathW(_countof(temp), temp);
    if (n == 0 || n >= _countof(temp)) return std::wstring();
    return std::wstring(temp, n) + name + std::to_wstring(::GetCurrentProcessId()) + L".journal";
}

struct JournalRedirect {
    std::wstring cpu;
    std::wstring suspend;

    JournalRedirect(const std::wstring& cpuPath, const std::wstring& suspendPath)
        : cpu(cpuPath), suspend(suspendPath) {
        cd::JournalSetPathForTests(cpu);
        cd::SuspendJournalSetPathForTests(suspend);
    }
    ~JournalRedirect() {
        cd::JournalSetPathForTests(L"");
        cd::SuspendJournalSetPathForTests(L"");
        if (!cpu.empty()) ::DeleteFileW(cpu.c_str());
        if (!suspend.empty()) ::DeleteFileW(suspend.c_str());
    }
};

struct ExtremeChildren {
    PROCESS_INFORMATION game;
    PROCESS_INFORMATION sibling;
    PROCESS_INFORMATION heavy;
    std::wstring directory;
    std::wstring gameImage;
    std::wstring heavyImage;

    ExtremeChildren() : game(), sibling(), heavy(), directory(), gameImage(), heavyImage() {}
    ~ExtremeChildren() {
        if (game.hProcess != nullptr) {
            ::TerminateProcess(game.hProcess, 0);
            ::WaitForSingleObject(game.hProcess, 2000);
            ::CloseHandle(game.hProcess);
        }
        if (game.hThread != nullptr) ::CloseHandle(game.hThread);
        if (sibling.hProcess != nullptr) {
            ::TerminateProcess(sibling.hProcess, 0);
            ::WaitForSingleObject(sibling.hProcess, 2000);
            ::CloseHandle(sibling.hProcess);
        }
        if (sibling.hThread != nullptr) ::CloseHandle(sibling.hThread);
        if (heavy.hProcess != nullptr) {
            ::TerminateProcess(heavy.hProcess, 0);
            ::WaitForSingleObject(heavy.hProcess, 2000);
            ::CloseHandle(heavy.hProcess);
        }
        if (heavy.hThread != nullptr) ::CloseHandle(heavy.hThread);
        if (!gameImage.empty()) ::DeleteFileW(gameImage.c_str());
        if (!heavyImage.empty()) ::DeleteFileW(heavyImage.c_str());
        if (!directory.empty()) ::RemoveDirectoryW(directory.c_str());
    }

    static bool Launch(const std::wstring& image, bool aboveNormal,
                       PROCESS_INFORMATION& out) {
        const std::wstring command = L"\"" + image +
                                     L"\" /c ping -n 60 127.0.0.1 >nul";
        std::vector<wchar_t> mutableCommand(command.begin(), command.end());
        mutableCommand.push_back(L'\0');
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        DWORD flags = CREATE_NO_WINDOW;
        if (aboveNormal) flags |= ABOVE_NORMAL_PRIORITY_CLASS;
        const BOOL started = ::CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr,
                                              FALSE, flags, nullptr, nullptr, &si, &out);
        if (started) AssignLiveChildToJob(out.hProcess, "ExtremeChildren");
        return started != FALSE;
    }

    bool Start() {
        wchar_t temp[MAX_PATH] = {};
        const DWORD n = ::GetTempPathW(_countof(temp), temp);
        if (n == 0 || n >= _countof(temp)) return false;

        const std::wstring base = std::wstring(temp, n) + L"bgpt7-" +
                                  std::to_wstring(static_cast<unsigned long>(
                                      ::GetCurrentProcessId()));
        for (unsigned suffix = 0; suffix < 100; ++suffix) {
            directory = base;
            if (suffix != 0) directory += L"-" + std::to_wstring(suffix);
            if (::CreateDirectoryW(directory.c_str(), nullptr)) break;
            if (::GetLastError() != ERROR_ALREADY_EXISTS) return false;
            directory.clear();
        }
        if (directory.empty()) return false;

        gameImage = directory + L"\\bgpt7game" +
                    std::to_wstring(static_cast<unsigned long>(::GetCurrentProcessId())) +
                    L".exe";
        heavyImage = directory + L"\\bgpt7heavy" +
                     std::to_wstring(static_cast<unsigned long>(::GetCurrentProcessId())) +
                     L".exe";
        if (!::CopyFileW(L"C:\\Windows\\System32\\cmd.exe", gameImage.c_str(), TRUE))
            return false;
        if (!::CopyFileW(L"C:\\Windows\\System32\\cmd.exe", heavyImage.c_str(), TRUE))
            return false;
        return Launch(gameImage, false, game) && Launch(gameImage, true, sibling) &&
               Launch(heavyImage, true, heavy);
    }
};

bool GameHasNoCore0(const cd::Topology& topo, HANDLE process) {
    std::set<ULONG> core0Ids;
    const std::vector<ULONG> core0Lps = cd::Core0Lps(topo);
    for (size_t i = 0; i < topo.entries.size(); ++i) {
        for (size_t j = 0; j < core0Lps.size(); ++j) {
            if (topo.entries[i].LogicalProcessorIndex == core0Lps[j])
                core0Ids.insert(topo.entries[i].Id);
        }
    }

    ULONG required = 0;
    ::GetProcessDefaultCpuSets(process, nullptr, 0, &required);
    if (required == 0) return true;
    std::vector<ULONG> ids(required);
    ULONG written = required;
    if (!::GetProcessDefaultCpuSets(process, ids.data(), required, &written)) return false;
    for (ULONG i = 0; i < written; ++i) {
        if (core0Ids.find(ids[i]) != core0Ids.end()) return false;
    }
    return true;
}

}  // namespace bgpause_engine_test_detail

static void RunNoDoubleSuspendLiveTest() {
    Case("T8c live pause guard prevents double suspend");

    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8c-double-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8c-double-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8c double-suspend detached window process: %s\n",
                    Utf8(reason).c_str());
        return;
    }

    HWND window = nullptr;
    for (int i = 0; i < 100 && window == nullptr; ++i) {
        window = bgpause_engine_test_detail::FindWindowForPid(child.pi.dwProcessId);
        if (window == nullptr) ::Sleep(10);
    }

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) return;
    const bool isDescendant =
        bgpause_engine_test_detail::IsDescendantOfCurrentProcess(child.pi.dwProcessId);
    CHECK(!isDescendant);
    if (isDescendant) return;

    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    const std::wstring profileName = L"T8c double-suspend";
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    cd::Engine engine;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId, foregroundReason)) {
        std::printf("SKIPPED: T8c live pause guard prevents double suspend: %s\n",
                    foregroundReason.c_str());
        engine.Stop();
        return;
    }
    engine.RequestPauseToggle(profileName);
    engine.TickOnce();

    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    if (engine.GetStatus().pausedGames.size() != 1) {
        engine.Stop();
        return;
    }

    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId, foregroundReason)) {
        std::printf("SKIPPED: T8c live pause guard prevents double suspend: %s\n",
                    foregroundReason.c_str());
        engine.Stop();
        return;
    }
    CHECK(!engine.PauseAgainForTests(profileName));

    engine.RequestPauseToggle(profileName);
    engine.TickOnce();
    bool resumed = false;
    const ULONGLONG deadline = ::GetTickCount64() + 1000ull;
    while (::GetTickCount64() < deadline) {
        if (!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId))) {
            resumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(resumed);
    engine.Stop();
}

static void RunExtremeLiveEngineTest() {
    Case("T7/T8b live Extreme mode dodge, paused-game skip, sibling game set, and Stop restore");

    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt7-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt7-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    CHECK(!cpuJournal.empty());
    CHECK(!suspendJournal.empty());
    if (cpuJournal.empty() || suspendJournal.empty()) return;

    bgpause_engine_test_detail::ExtremeChildren children;
    CHECK(children.Start());
    if (children.game.hProcess == nullptr || children.sibling.hProcess == nullptr ||
        children.heavy.hProcess == nullptr) return;

    const bool gameIsLowerPid = children.game.dwProcessId < children.sibling.dwProcessId;
    CHECK(::SetPriorityClass(children.game.hProcess,
                             gameIsLowerPid ? NORMAL_PRIORITY_CLASS : ABOVE_NORMAL_PRIORITY_CLASS));
    CHECK(::SetPriorityClass(children.sibling.hProcess,
                             gameIsLowerPid ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS));

    cd::Topology topo;
    std::wstring error;
    CHECK(cd::DetectTopology(topo, &error));
    if (topo.totalLogicalProcessors <= 0) return;

    cd::Config cfg;
    cfg.masks = cd::DeriveMasks(topo);
    cd::Profile profile;
    profile.name = L"T7 isolated game";
    profile.game = children.gameImage.substr(children.gameImage.find_last_of(L'\\') + 1);
    profile.gameMask = L"All";
    profile.heavy.push_back(
        children.heavyImage.substr(children.heavyImage.find_last_of(L'\\') + 1));
    profile.heavyMask = L"";
    profile.autoPin = false;
    profile.extremeMode = true;
    cfg.profiles.push_back(profile);

    CHECK_EQ(::GetPriorityClass(gameIsLowerPid ? children.game.hProcess : children.sibling.hProcess),
             static_cast<DWORD>(NORMAL_PRIORITY_CLASS));
    CHECK_EQ(::GetPriorityClass(gameIsLowerPid ? children.sibling.hProcess : children.game.hProcess),
             static_cast<DWORD>(ABOVE_NORMAL_PRIORITY_CLASS));
    CHECK_EQ(::GetPriorityClass(children.heavy.hProcess),
             static_cast<DWORD>(ABOVE_NORMAL_PRIORITY_CLASS));

    {
        cd::Engine engine;
        engine.SetTopology(topo);
        engine.SetConfig(cfg);
        engine.SetCore0HotForTests(1);
        for (int i = 0; i < 8; ++i) {
            engine.TickOnce();
            ::Sleep(50);
        }

        const cd::EngineStatus status = engine.GetStatus();
        CHECK(status.gamePid == children.game.dwProcessId ||
              status.gamePid == children.sibling.dwProcessId);
        const HANDLE governing = status.gamePid == children.game.dwProcessId
                                     ? children.game.hProcess
                                     : children.sibling.hProcess;
        const HANDLE otherGame = status.gamePid == children.game.dwProcessId
                                     ? children.sibling.hProcess
                                     : children.game.hProcess;
        CHECK_EQ(::GetPriorityClass(governing), static_cast<DWORD>(HIGH_PRIORITY_CLASS));
        CHECK_EQ(::GetPriorityClass(otherGame),
                 static_cast<DWORD>(ABOVE_NORMAL_PRIORITY_CLASS));
        CHECK_EQ(::GetPriorityClass(children.heavy.hProcess),
                 static_cast<DWORD>(NORMAL_PRIORITY_CLASS));
        CHECK(status.gamePriorityRaised);
        CHECK_EQ(status.heavyPriorityCapped, 1);

        const cd::Mask* all = cfg.FindMask(L"All");
        const bool shouldDodge = all != nullptr && cd::ShouldDodgeCore0(topo, all->ids);
        if (shouldDodge) {
            CHECK(status.core0Dodged);
            CHECK_EQ(status.gameMaskName, L"All (skip Core 0)");
            CHECK(bgpause_engine_test_detail::GameHasNoCore0(topo, children.game.hProcess));
        } else {
            CHECK(!status.core0Dodged);
        }

        engine.SetPaused(true);
        engine.TickOnce();
        const cd::EngineStatus paused = engine.GetStatus();
        CHECK_EQ(::GetPriorityClass(children.game.hProcess),
                 static_cast<DWORD>(gameIsLowerPid ? NORMAL_PRIORITY_CLASS
                                                   : ABOVE_NORMAL_PRIORITY_CLASS));
        CHECK_EQ(::GetPriorityClass(children.sibling.hProcess),
                 static_cast<DWORD>(gameIsLowerPid ? ABOVE_NORMAL_PRIORITY_CLASS
                                                   : NORMAL_PRIORITY_CLASS));
        CHECK_EQ(::GetPriorityClass(children.heavy.hProcess),
                 static_cast<DWORD>(ABOVE_NORMAL_PRIORITY_CLASS));
        CHECK(!paused.core0Dodged);

        engine.SetPaused(false);
        engine.TickOnce();
        engine.Stop();
        CHECK_EQ(::GetPriorityClass(children.game.hProcess),
                 static_cast<DWORD>(gameIsLowerPid ? NORMAL_PRIORITY_CLASS
                                                   : ABOVE_NORMAL_PRIORITY_CLASS));
        CHECK_EQ(::GetPriorityClass(children.heavy.hProcess),
                 static_cast<DWORD>(ABOVE_NORMAL_PRIORITY_CLASS));
    }
}

static void RunExtremePausedGameSkipTest() {
    Case("T8b E2 does not raise an actively paused governing game");

    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8b-e2-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8b-e2-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8b E2 detached window process: %s\n", Utf8(reason).c_str());
        return;
    }

    HWND window = nullptr;
    for (int i = 0; i < 100 && window == nullptr; ++i) {
        window = bgpause_engine_test_detail::FindWindowForPid(child.pi.dwProcessId);
        if (window == nullptr) ::Sleep(10);
    }
    CHECK(window != nullptr);
    if (window == nullptr) return;

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) return;
    CHECK(!bgpause_engine_test_detail::IsDescendantOfCurrentProcess(child.pi.dwProcessId));
    if (bgpause_engine_test_detail::IsDescendantOfCurrentProcess(child.pi.dwProcessId)) return;

    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, L"T8b E2 paused", true);
    {
        cd::Engine engine;
        engine.SetTopology(topo);
        engine.SetConfig(cfg);
        std::string foregroundReason;
        if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                             foregroundReason)) {
            std::printf("SKIPPED: T8b E2 does not raise an actively paused governing game: %s\n",
                        foregroundReason.c_str());
            engine.Stop();
            return;
        }
        engine.RequestPauseToggle(L"T8b E2 paused");
        engine.TickOnce();
        const cd::EngineStatus paused = engine.GetStatus();
        CHECK_EQ(static_cast<int>(paused.pausedGames.size()), 1);
        if (paused.pausedGames.size() != 1) {
            engine.Stop();
            return;
        }
        CHECK(::GetPriorityClass(child.pi.hProcess) != HIGH_PRIORITY_CLASS);

        engine.TickOnce();
        const cd::EngineStatus after = engine.GetStatus();
        CHECK(::GetPriorityClass(child.pi.hProcess) != HIGH_PRIORITY_CLASS);
        CHECK(!after.gamePriorityRaised);
        engine.Stop();
    }
}

static void RunNullForegroundResumeTest() {
    Case("T8b null foreground resumes a minimized suspended game");

    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8b-null-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8b-null-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8b null foreground detached window process: %s\n",
                    Utf8(reason).c_str());
        return;
    }
    bgpause_engine_test_detail::SuspendedChildWatchdog watchdog(child.pi.hProcess);

    HWND window = nullptr;
    for (int i = 0; i < 100 && window == nullptr; ++i) {
        window = bgpause_engine_test_detail::FindWindowForPid(child.pi.dwProcessId);
        if (window == nullptr) ::Sleep(10);
    }
    CHECK(window != nullptr);
    if (window == nullptr) return;

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) return;
    CHECK(!bgpause_engine_test_detail::IsDescendantOfCurrentProcess(child.pi.dwProcessId));
    if (bgpause_engine_test_detail::IsDescendantOfCurrentProcess(child.pi.dwProcessId)) return;

    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, L"T8b null foreground", false);
    // The window goes out of front BEFORE the engine starts, as in the other T8 cases. Started
    // first, the engine computed its pause target while the window was in front, kept it for up
    // to 2 s (the target is recomputed only on a process change or after 2 s, src\engine.cpp),
    // and refused the first toggle: under a planted foreground grant on c4986d6 and on bcfd003.
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId, foregroundReason)) {
        std::printf("SKIPPED: T8b null foreground resumes a minimized suspended game: %s\n",
                    foregroundReason.c_str());
        return;
    }
    cd::Engine engine;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.Start(nullptr, 0);
    engine.RequestPauseToggle(L"T8b null foreground");

    const ULONGLONG pauseDeadline = ::GetTickCount64() + 3000ull;
    while (::GetTickCount64() < pauseDeadline) {
        if (engine.GetStatus().pausedGames.size() == 1) break;
        ::Sleep(10);
    }
    // ponytail: keep the live watcher as the first path; a slow opening tick may starve this
    // test-only manual event, so one synchronous retry preserves the coverage ceiling.
    if (engine.GetStatus().pausedGames.empty()) {
        engine.RequestPauseToggle(L"T8b null foreground");
        engine.TickOnce();
    }
    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    if (engine.GetStatus().pausedGames.size() != 1) {
        engine.Stop();
        return;
    }

    engine.SetNullForegroundInputForTests(0);
    engine.SetNullForegroundForegroundForTests(0);

    bool resumed = false;
    const ULONGLONG resumeDeadline = ::GetTickCount64() + 1000ull;
    while (::GetTickCount64() < resumeDeadline) {
        if (engine.GetStatus().pausedGames.empty()) {
            resumed = true;
            break;
        }
        ::Sleep(10);
    }
    engine.SetNullForegroundInputForTests(-1);
    engine.SetNullForegroundForegroundForTests(-1);
    CHECK(resumed);
    engine.Stop();
}

static void RunNullForegroundLatchLiveTest() {
    Case("T8f2 null-foreground latch re-arms only on a new press");

    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8f2-latch-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8f2-latch-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    cd::Engine engine;
    const auto cleanup = [&]() {
        engine.SetNullForegroundInputForTests(-1);
        engine.SetNullForegroundForegroundForTests(-1);
        engine.Stop();
    };

    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8f2 null-foreground latch detached window process: %s\n",
                    Utf8(reason).c_str());
        cleanup();
        return;
    }

    HWND window = nullptr;
    for (int i = 0; i < 100 && window == nullptr; ++i) {
        window = bgpause_engine_test_detail::FindWindowForPid(child.pi.dwProcessId);
        if (window == nullptr) ::Sleep(10);
    }
    CHECK(window != nullptr);
    if (window == nullptr) {
        cleanup();
        return;
    }

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    const bool isDescendant =
        bgpause_engine_test_detail::IsDescendantOfCurrentProcess(child.pi.dwProcessId);
    CHECK(!isDescendant);
    if (isDescendant) {
        cleanup();
        return;
    }

    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    const std::wstring profileName = L"T8f2 null-foreground latch";
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);

    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8f2 null-foreground latch: %s\n", foregroundReason.c_str());
        cleanup();
        return;
    }

    engine.SetNullForegroundForegroundForTests(0);
    engine.SetNullForegroundInputForTests(0);
    engine.Start(nullptr, 0);
    engine.RequestPauseToggle(profileName);

    const auto waitForPausedCount = [&](size_t expected, ULONGLONG budgetMs) {
        const ULONGLONG deadline = ::GetTickCount64() + budgetMs;
        while (::GetTickCount64() < deadline) {
            if (engine.GetStatus().pausedGames.size() == expected) return true;
            ::Sleep(10);
        }
        return engine.GetStatus().pausedGames.size() == expected;
    };

    CHECK(waitForPausedCount(1, 3000ull));
    if (engine.GetStatus().pausedGames.size() != 1) {
        cleanup();
        return;
    }

    bool resumed = false;
    const ULONGLONG resumeDeadline = ::GetTickCount64() + 1000ull;
    while (::GetTickCount64() < resumeDeadline) {
        if (engine.GetStatus().pausedGames.empty()) {
            resumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(resumed);
    if (!resumed) {
        cleanup();
        return;
    }

    // Press before the timeout re-pause publishes the status, so this key is already held when
    // the latch is set. A press after the status update would be a legitimate new edge.
    engine.SetNullForegroundInputForTests(1);
    // The foreground stays NULL after a press, so the switch is still pending: the game must be awake
    // long past the old fixed 600 ms, and the episode must still end at about 10 s.
    CHECK(!waitForPausedCount(1, 3000ull));
    CHECK(waitForPausedCount(1, 9000ull));
    if (engine.GetStatus().pausedGames.size() != 1) {
        cleanup();
        return;
    }

    bool sawUnexpectedResume = false;
    const ULONGLONG holdDeadline = ::GetTickCount64() + 300ull;
    while (::GetTickCount64() < holdDeadline) {
        if (engine.GetStatus().pausedGames.empty()) {
            sawUnexpectedResume = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(!sawUnexpectedResume);

    for (int i = 0; i < 8; ++i) {
        engine.SetNullForegroundInputForTests(0);
        ::Sleep(10);
    }
    engine.SetNullForegroundInputForTests(1);
    bool newEpisodeResumed = false;
    const ULONGLONG newPressDeadline = ::GetTickCount64() + 300ull;
    while (::GetTickCount64() < newPressDeadline) {
        if (engine.GetStatus().pausedGames.empty()) {
            newEpisodeResumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(newEpisodeResumed);

    const bool timeoutRepaused = waitForPausedCount(1, 12000ull);
    CHECK(timeoutRepaused);
    CHECK(engine.NullForegroundLatchedForTests());
    if (!timeoutRepaused || !engine.NullForegroundLatchedForTests()) {
        cleanup();
        return;
    }

    engine.RequestPauseToggle(profileName);
    bool trayResumed = false;
    const ULONGLONG trayResumeDeadline = ::GetTickCount64() + 1000ull;
    while (::GetTickCount64() < trayResumeDeadline) {
        if (engine.GetStatus().pausedGames.empty()) {
            trayResumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(trayResumed);
    if (!trayResumed) {
        cleanup();
        return;
    }
    bool latchCleared = false;
    const ULONGLONG latchClearDeadline = ::GetTickCount64() + 300ull;
    while (::GetTickCount64() < latchClearDeadline) {
        if (!engine.NullForegroundLatchedForTests()) {
            latchCleared = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(latchCleared);
    cleanup();
}

static void RunUnverifiableTrayResumeLiveTest() {
    Case("T8h tray resume thaws an unverifiable identity");

    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8h-unverified-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8h-unverified-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    cd::Engine engine;
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        engine.Stop();
    };

    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8h tray resume detached window process: %s\n",
                    Utf8(reason).c_str());
        cleanup();
        return;
    }

    HWND window = nullptr;
    for (int i = 0; i < 100 && window == nullptr; ++i) {
        window = bgpause_engine_test_detail::FindWindowForPid(child.pi.dwProcessId);
        if (window == nullptr) ::Sleep(10);
    }
    CHECK(window != nullptr);
    if (window == nullptr) {
        cleanup();
        return;
    }

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    const bool isDescendant =
        bgpause_engine_test_detail::IsDescendantOfCurrentProcess(child.pi.dwProcessId);
    CHECK(!isDescendant);
    if (isDescendant) {
        cleanup();
        return;
    }

    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    const std::wstring profileName = L"T8h unverifiable identity";
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);

    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8h tray resume unverifiable identity: %s\n",
                    foregroundReason.c_str());
        cleanup();
        return;
    }

    engine.Start(nullptr, 0);
    engine.RequestPauseToggle(profileName);
    bool paused = false;
    const ULONGLONG pauseDeadline = ::GetTickCount64() + 3000ull;
    while (::GetTickCount64() < pauseDeadline) {
        if (engine.GetStatus().pausedGames.size() == 1) {
            paused = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(paused);
    if (!paused) {
        cleanup();
        return;
    }

    cd::SetCreationTimeReadableForTests(false);
    engine.RequestPauseToggle(profileName);
    bool resumed = false;
    const ULONGLONG resumeDeadline = ::GetTickCount64() + 1000ull;
    while (::GetTickCount64() < resumeDeadline) {
        if (engine.GetStatus().pausedGames.empty()) {
            resumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(resumed);
    const cd::ThreadSuspendState state =
        cd::QueryThreadSuspendState(child.pi.dwProcessId);
    CHECK(state.ok);
    CHECK_EQ(state.suspendedThreads, 0ul);
    bool journalReadable = false;
    CHECK(cd::SuspendJournalRead(&journalReadable).empty());
    CHECK(journalReadable);
    cleanup();
}

static void RunBgPauseNoticeBuilderTests() {
    Case("BE9 background pause notice builders stay within the tray limit");
    const std::wstring exeName(40, L'X');
    const cd::SuspendResult results[] = {
        cd::SuspendResult::Ok, cd::SuspendResult::AccessDenied, cd::SuspendResult::Gone,
        cd::SuspendResult::IdentityMismatch, cd::SuspendResult::IdentityUnverified,
        cd::SuspendResult::Foreground, cd::SuspendResult::Aborted,
        cd::SuspendResult::JournalFailed, cd::SuspendResult::OpenFailed,
        cd::SuspendResult::ApiUnavailable,
        cd::SuspendResult::NtFailed};
    for (size_t i = 0; i < _countof(results); ++i) {
        CHECK(cd::BuildPauseNotice(exeName, results[i]).size() <= 120);
        CHECK(cd::BuildResumeFailureNotice(exeName, results[i]).size() <= 120);
    }
    CHECK_EQ(cd::BuildPauseNotice(L"game.exe", cd::SuspendResult::AccessDenied),
             L"Can't pause game.exe: access denied (it may run as administrator or be protected).");
    CHECK_EQ(cd::BuildPauseNotice(L"game.exe", cd::SuspendResult::JournalFailed),
             L"Did not pause game.exe: the crash-safety record could not be written.");
    CHECK_EQ(cd::BuildPauseNotice(L"game.exe", cd::SuspendResult::OpenFailed, 1450),
             L"Could not pause game.exe: opening the process failed with Win32 error 1450.");
    CHECK_EQ(cd::BuildResumeFailureNotice(L"game.exe", cd::SuspendResult::AccessDenied),
             L"Could not resume game.exe (AccessDenied): retry from the tray or end the game.");
}

static void RunBgPauseLiveEngineTest() {
    Case("BE7 live engine does not suspend a launcher stub");
    bgpause_engine_test_detail::StubProcess child;
    CHECK(child.Start());
    if (child.pi.hProcess == nullptr || child.image.empty()) return;

    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt3-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt3-suspend-");
    cd::JournalSetPathForTests(cpuJournal);
    cd::SuspendJournalSetPathForTests(suspendJournal);

    cd::Topology topo;
    std::wstring error;
    CHECK(cd::DetectTopology(topo, &error));
    if (topo.totalLogicalProcessors <= 0) {
        cd::JournalSetPathForTests(L"");
        cd::SuspendJournalSetPathForTests(L"");
        return;
    }

    cd::Config cfg;
    cfg.masks = cd::DeriveMasks(topo);
    cd::Profile profile;
    profile.name = L"T3 stub";
    profile.game = child.image.substr(child.image.find_last_of(L'\\') + 1);
    profile.gameMask = topo.defaultGameMask;
    profile.heavyMask = topo.defaultHeavyMask;
    profile.autoPin = false;
    profile.pauseInBackground = true;
    cfg.profiles.push_back(profile);

    {
        cd::Engine engine;
        engine.SetTopology(topo);
        engine.SetConfig(cfg);
        std::string reason;
        if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId, reason)) {
            std::printf("SKIPPED: BE7 live engine does not suspend a launcher stub: %s\n",
                        reason.c_str());
            engine.Stop();
            return;
        }
        engine.RequestPauseToggle(profile.name);
        engine.TickOnce();
        engine.TickOnce();

        const cd::EngineStatus status = engine.GetStatus();
        CHECK_EQ(static_cast<int>(status.pausedGames.size()), 0);
        CHECK_EQ(static_cast<int>(status.pausableGames.size()), 1);
        if (status.pausableGames.size() == 1) {
            CHECK_EQ(status.pausableGames[0].pid, 0ul);
            CHECK(!status.pausableGames[0].paused);
        }
        const cd::ThreadSuspendState suspendState =
            cd::QueryThreadSuspendState(child.pi.dwProcessId);
        CHECK(suspendState.ok);
        CHECK_EQ(suspendState.suspendedThreads, 0ul);
        engine.Stop();
    }

    cd::JournalSetPathForTests(L"");
    cd::SuspendJournalSetPathForTests(L"");
    ::DeleteFileW(cpuJournal.c_str());
    ::DeleteFileW(suspendJournal.c_str());
}

static void RunNullForegroundDeadlineTests() {
    Case("T8i the null-foreground deadline: 600 ms after the last NULL, capped (arithmetic only)");
    // The episode began at 9000 and a key was down at 7000 or later: never past 19000.
    CHECK_EQ(cd::NullForegroundDeadline(9000ull, 9000ull, 9000ull), 9600ull);
    CHECK_EQ(cd::NullForegroundDeadline(9000ull, 12000ull, 7000ull), 12600ull);
    CHECK_EQ(cd::NullForegroundDeadline(9000ull, 18400ull, 8990ull), 19000ull);
    CHECK_EQ(cd::NullForegroundDeadline(9000ull, 28000ull, 11000ull), 19000ull);
    // No switch input near the start: never past 12000.
    CHECK_EQ(cd::NullForegroundDeadline(9000ull, 9000ull, 6999ull), 9600ull);
    CHECK_EQ(cd::NullForegroundDeadline(9000ull, 11900ull, 0ull), 12000ull);
}

static void RunNullForegroundInputEdgeTests() {
    Case("T8f null-foreground latch releases only on a new input press");
    CHECK(cd::NullForegroundHasNewPress(0, cd::NullForegroundLeftButton));
    CHECK(cd::NullForegroundHasNewPress(0, cd::NullForegroundMenu));
    CHECK(!cd::NullForegroundHasNewPress(cd::NullForegroundLeftButton,
                                         cd::NullForegroundLeftButton));
    CHECK(!cd::NullForegroundHasNewPress(cd::NullForegroundLeftButton, 0));
    CHECK(cd::NullForegroundHasNewPress(cd::NullForegroundLeftButton,
                                       cd::NullForegroundRightButton));
}

static void RunBgPauseNoLiveEngineTest() {
    Case("BE8 no-live-game toggle and Stop are safe");
    cd::Engine engine;
    engine.RequestPauseToggle(L"nope");
    engine.TickOnce();
    CHECK(engine.GetStatus().pausedGames.empty());
    engine.Stop();
}

void RunEnginePauseTests() {
    bgpause_engine_test_detail::g_liveChildJob =
        bgpause_engine_test_detail::CreateLiveChildJob();
    RunBgPauseTextTests();
    RunBgPauseTooltipTests();
    RunBgPauseProcwatchTests();
    RunExtremePureTests();
    RunNullForegroundRepausePolicyTests();
    RunT16ForegroundResumeSelectionTests();
    RunNoDoubleSuspendLiveTest();
    RunExtremeLiveEngineTest();
    RunExtremePausedGameSkipTest();
    RunNullForegroundResumeTest();
    RunNullForegroundLatchLiveTest();
    RunUnverifiableTrayResumeLiveTest();
    RunBgPauseLiveEngineTest();
    RunBgPauseNoLiveEngineTest();
    RunNullForegroundInputEdgeTests();
    RunNullForegroundDeadlineTests();
    RunBgPauseNoticeBuilderTests();
    RunT8jJournalRestoreLiveTest();
    RunT8jTrayRowOrderLiveTest();
    RunT8jAutomaticFailureManualRetryTest();
    RunT8jDisabledProfileResumeRowTest();
    RunT8kFailedSnapshotLiveTest();
    RunT8kEnginePausedUnverifiableLiveTest();
    RunT8kJournalGuardLiveTest();
    RunT16eTickResumeAfterUnknownLiveTest();
    RunT18ToggleAfterLeavingTheGameTest();
    RunT18bAutomaticPauseAfterLeavingTheGameTest();
    RunT9FrontWithoutPauseOthersLiveTest();
    bgpause_engine_test_detail::DestroyNotForegroundWindow();
    bgpause_engine_test_detail::DestroyLiveChildJob();
}

void RunT8jJournalRestoreLiveTest() {
    Case("T8j journal row restored as a tray Resume");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-restore-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-restore-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    cd::Engine engine;
    cd::SuspendOutcome suspended;
    bool suspendedChild = false;
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        engine.Stop();
        if (suspendedChild) {
            cd::ResumeProcessSafe(suspended.record, suspended.windows, false, cd::ResumeMode::Once);
            suspendedChild = false;
        }
    };
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8j journal restore detached window process: %s\n",
                    Utf8(reason).c_str());
        cleanup();
        return;
    }

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8j journal restore: %s\n", foregroundReason.c_str());
        cleanup();
        return;
    }
    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    ULONGLONG created = 0;
    FILETIME createdFile = {}, exitedFile = {}, kernelFile = {}, userFile = {};
    CHECK(::GetProcessTimes(child.pi.hProcess, &createdFile, &exitedFile,
                            &kernelFile, &userFile));
    created = (static_cast<ULONGLONG>(createdFile.dwHighDateTime) << 32) |
              static_cast<ULONGLONG>(createdFile.dwLowDateTime);
    CHECK(created != 0);
    suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, imageName, L"T8j journal-only profile", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result != cd::SuspendResult::Ok) {
        cleanup();
        return;
    }
    suspendedChild = true;
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));

    cd::SetCreationTimeReadableForTests(false);

    const std::wstring profileName = L"T8j journal-only profile";
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        L"does-not-match-t8j.exe", topo, L"unrelated profile", false);
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.Start(nullptr, 0);

    bool restored = false;
    const ULONGLONG restoreDeadline = ::GetTickCount64() + 3000ull;
    while (::GetTickCount64() < restoreDeadline) {
        const cd::EngineStatus status = engine.GetStatus();
        for (size_t i = 0; i < status.pausableGames.size(); ++i) {
            if (status.pausableGames[i].paused &&
                status.pausableGames[i].profile == profileName &&
                status.pausableGames[i].pid == child.pi.dwProcessId) {
                restored = true;
                break;
            }
        }
        if (restored) break;
        ::Sleep(10);
    }
    CHECK(restored);
    if (!restored) {
        cleanup();
        return;
    }

    bool noticePublished = false;
    const ULONGLONG noticeDeadline = ::GetTickCount64() + 1000ull;
    while (::GetTickCount64() < noticeDeadline) {
        if (!engine.GetStatus().pauseNotice.empty()) {
            noticePublished = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(noticePublished);
    if (!noticePublished) {
        cleanup();
        return;
    }

    engine.RequestPauseToggle(profileName);
    bool resumed = false;
    const ULONGLONG resumeDeadline = ::GetTickCount64() + 2000ull;
    while (::GetTickCount64() < resumeDeadline) {
        if (!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)) &&
            engine.GetStatus().pausableGames.empty()) {
            resumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(resumed);
    bool journalReadable = false;
    CHECK(cd::SuspendJournalRead(&journalReadable).empty());
    CHECK(journalReadable);
    suspendedChild = !resumed;
    cleanup();
}

void RunT8jTrayRowOrderLiveTest() {
    Case("T8j tray Resume row order stays in config order");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-order-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-order-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess first;
    bgpause_engine_test_detail::DetachedWindowProcess second;
    std::wstring reason;
    CHECK(first.Start(reason));
    if (first.pi.hProcess == nullptr) return;
    CHECK(second.Start(reason));
    if (second.pi.hProcess == nullptr) return;

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) return;
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(first.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8j tray row order first child: %s\n",
                    foregroundReason.c_str());
        return;
    }
    if (!bgpause_engine_test_detail::EnsureNotForeground(second.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8j tray row order second child: %s\n",
                    foregroundReason.c_str());
        return;
    }

    const std::wstring firstProfile = L"T8j row order first";
    const std::wstring secondProfile = L"T8j row order second";
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        first.image, topo, firstProfile.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    cd::Profile secondConfig = cfg.profiles[0];
    secondConfig.name = secondProfile;
    secondConfig.game = second.image;
    cfg.profiles.push_back(secondConfig);

    cd::Engine engine;
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        if (!engine.GetStatus().pausedGames.empty()) {
            engine.RequestPauseToggle(secondProfile);
            engine.TickOnce();
        }
        engine.Stop();
    };
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.TickOnce();
    cd::EngineStatus beforePause = engine.GetStatus();
    CHECK_EQ(static_cast<int>(beforePause.pausableGames.size()), 2);
    if (beforePause.pausableGames.size() != 2) {
        cleanup();
        return;
    }
    CHECK_EQ(beforePause.pausableGames[0].profile, firstProfile);
    CHECK_EQ(beforePause.pausableGames[1].profile, secondProfile);

    engine.RequestPauseToggle(secondProfile);
    engine.TickOnce();
    const cd::EngineStatus afterPause = engine.GetStatus();
    CHECK_EQ(static_cast<int>(afterPause.pausableGames.size()), 2);
    if (afterPause.pausableGames.size() == 2) {
        CHECK_EQ(afterPause.pausableGames[0].profile, firstProfile);
        CHECK_EQ(afterPause.pausableGames[1].profile, secondProfile);
        CHECK(afterPause.pausableGames[1].paused);
        CHECK_EQ(afterPause.pausableGames[1].pid, second.pi.dwProcessId);
    }
    cleanup();
}

void RunT8jAutomaticFailureManualRetryTest() {
    Case("T8j tray Resume retries immediately after an automatic failure");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-retry-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-retry-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) return;

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) return;
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8j tray Resume retry: %s\n", foregroundReason.c_str());
        return;
    }
    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    const std::wstring profileName = L"T8j retry profile";
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    cd::Engine engine;
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        if (!engine.GetStatus().pausedGames.empty()) {
            engine.RequestPauseToggle(profileName);
            engine.TickOnce();
        }
        engine.Stop();
    };
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.RequestPauseToggle(profileName);
    engine.TickOnce();
    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    if (engine.GetStatus().pausedGames.size() != 1) {
        cleanup();
        return;
    }

    cd::SetCreationTimeReadableForTests(false);
    cfg.profiles[0].pauseInBackground = false;
    engine.SetConfig(cfg);
    engine.TickOnce();
    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    CHECK(!engine.GetStatus().pauseNotice.empty());

    engine.RequestPauseToggle(profileName);
    engine.TickOnce();
    CHECK(engine.GetStatus().pausedGames.empty());
    CHECK(engine.GetStatus().pauseNotice.empty());
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    cleanup();
}

void RunT8jDisabledProfileResumeRowTest() {
    Case("T8j disabled profile keeps its Resume tray row after failure");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-disabled-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8j-disabled-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) return;

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) return;
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8j disabled profile Resume row: %s\n", foregroundReason.c_str());
        return;
    }
    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    const std::wstring profileName = L"T8j disabled profile";
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    cd::Engine engine;
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        if (!engine.GetStatus().pausedGames.empty()) {
            engine.RequestPauseToggle(profileName);
            engine.TickOnce();
        }
        engine.Stop();
    };
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.RequestPauseToggle(profileName);
    engine.TickOnce();
    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    if (engine.GetStatus().pausedGames.size() != 1) {
        cleanup();
        return;
    }

    cd::SetCreationTimeReadableForTests(false);
    cfg.profiles[0].pauseInBackground = false;
    engine.SetConfig(cfg);
    engine.TickOnce();
    const cd::EngineStatus status = engine.GetStatus();
    CHECK_EQ(static_cast<int>(status.pausableGames.size()), 1);
    if (status.pausableGames.size() == 1) {
        CHECK(status.pausableGames[0].paused);
        CHECK_EQ(status.pausableGames[0].pid, child.pi.dwProcessId);
        CHECK_EQ(status.pausableGames[0].profile, profileName);
    }

    engine.RequestPauseToggle(profileName);
    engine.TickOnce();
    CHECK(engine.GetStatus().pausedGames.empty());
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    cleanup();
}

void RunT8kFailedSnapshotLiveTest() {
    Case("T8k failed snapshot keeps a paused game paused (item 1)");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8k-snapshot-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8k-snapshot-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    cd::Engine engine;
    const std::wstring profileName = L"T8k failed snapshot";
    const auto cleanup = [&]() {
        engine.SetSnapshotFailForTests(0);
        if (!engine.GetStatus().pausedGames.empty()) {
            engine.RequestPauseToggle(profileName);
            const ULONGLONG deadline = ::GetTickCount64() + 2000ull;
            while (::GetTickCount64() < deadline &&
                   !engine.GetStatus().pausedGames.empty()) {
                ::Sleep(10);
            }
        }
        engine.Stop();
    };

    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8k failed snapshot child: %s\n", Utf8(reason).c_str());
        cleanup();
        return;
    }
    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8k failed snapshot: %s\n", foregroundReason.c_str());
        cleanup();
        return;
    }
    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    // Some other window is in front for the whole test; with none, a pending switch would wake the
    // game for up to 3 s and this test would measure that instead.
    engine.SetNullForegroundForegroundForTests(static_cast<int>(::GetCurrentProcessId()));
    engine.Start(nullptr, 0);
    engine.RequestPauseToggle(profileName);
    bool paused = false;
    const ULONGLONG pauseDeadline = ::GetTickCount64() + 3000ull;
    while (::GetTickCount64() < pauseDeadline) {
        if (engine.GetStatus().pausedGames.size() == 1) {
            paused = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(paused);
    if (!paused) {
        cleanup();
        return;
    }

    engine.SetSnapshotFailForTests(5);
    const ULONGLONG failureDeadline = ::GetTickCount64() + 1800ull;
    while (::GetTickCount64() < failureDeadline) ::Sleep(25);
    CHECK(engine.SnapshotFailRemainingForTests() < 5);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    bool journalReadable = false;
    const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&journalReadable);
    CHECK(journalReadable);
    CHECK_EQ(static_cast<int>(rows.size()), 1);

    engine.SetSnapshotFailForTests(0);
    engine.RequestPauseToggle(profileName);
    bool resumed = false;
    const ULONGLONG resumeDeadline = ::GetTickCount64() + 2000ull;
    while (::GetTickCount64() < resumeDeadline) {
        if (engine.GetStatus().pausedGames.empty() &&
            !cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId))) {
            resumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(resumed);
    cleanup();
}

void RunT8kEnginePausedUnverifiableLiveTest() {
    Case("T8k engine pause thaws an unverifiable identity (item 5)");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8k-enginepaused-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8k-enginepaused-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    cd::Engine engine;
    const std::wstring profileName = L"T8k engine paused";
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        engine.SetPaused(false);
        engine.Stop();
    };

    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8k engine-paused child: %s\n", Utf8(reason).c_str());
        cleanup();
        return;
    }
    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8k engine-paused: %s\n", foregroundReason.c_str());
        cleanup();
        return;
    }
    const std::wstring imageName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.Start(nullptr, 0);
    engine.RequestPauseToggle(profileName);
    bool paused = false;
    const ULONGLONG pauseDeadline = ::GetTickCount64() + 3000ull;
    while (::GetTickCount64() < pauseDeadline) {
        if (engine.GetStatus().pausedGames.size() == 1) {
            paused = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(paused);
    if (!paused) {
        cleanup();
        return;
    }

    cd::SetCreationTimeReadableForTests(false);
    engine.SetPaused(true);
    bool thawed = false;
    const ULONGLONG thawDeadline = ::GetTickCount64() + 1500ull;
    while (::GetTickCount64() < thawDeadline) {
        if (engine.GetStatus().pausedGames.empty() &&
            !cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId))) {
            thawed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(thawed);
    bool journalReadable = false;
    CHECK(cd::SuspendJournalRead(&journalReadable).empty());
    CHECK(journalReadable);
    cleanup();
}

void RunT8kJournalGuardLiveTest() {
    Case("T8k pause refused when the journal holds the identity (item 11)");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8k-guard-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt8k-guard-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess child;
    cd::Engine engine;
    const std::wstring profileName = L"T8k journal guard";
    bool rowAdded = false;
    cd::SuspendRecord row;
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        engine.Stop();
        if (rowAdded) {
            cd::SuspendJournalRemove(row.pid, row.creationTime);
            rowAdded = false;
        }
    };

    std::wstring reason;
    CHECK(child.Start(reason));
    if (child.pi.hProcess == nullptr) {
        std::printf("SKIPPED: T8k journal guard child: %s\n", Utf8(reason).c_str());
        cleanup();
        return;
    }
    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(child.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T8k journal guard: %s\n", foregroundReason.c_str());
        cleanup();
        return;
    }
    FILETIME createdFile = {}, exitedFile = {}, kernelFile = {}, userFile = {};
    CHECK(::GetProcessTimes(child.pi.hProcess, &createdFile, &exitedFile,
                            &kernelFile, &userFile));
    row.pid = child.pi.dwProcessId;
    row.creationTime = (static_cast<ULONGLONG>(createdFile.dwHighDateTime) << 32) |
                       static_cast<ULONGLONG>(createdFile.dwLowDateTime);
    row.exeName = child.image.substr(child.image.find_last_of(L'\\') + 1);
    row.profile = profileName;
    CHECK(row.creationTime != 0);

    const std::wstring imageName = row.exeName;
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseMinimize = false;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.Start(nullptr, 0);
    CHECK(cd::SuspendJournalAdd(row));
    rowAdded = true;
    engine.RequestPauseToggle(profileName);
    ::Sleep(500);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    bool journalReadable = false;
    const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&journalReadable);
    CHECK(journalReadable);
    CHECK_EQ(static_cast<int>(rows.size()), 1);
    CHECK(engine.GetStatus().pausedGames.empty());
    cleanup();
}

void RunT9FrontWithoutPauseOthersLiveTest() {
    Case("T9 front game without the box does not pause");
    CreationTimeReadableGuard creationTimeGuard;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt9-front-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt9-front-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess front;
    bgpause_engine_test_detail::DetachedWindowProcess background;
    cd::Engine engine;
    const std::wstring frontName = L"T9 front";
    const std::wstring backgroundName = L"T9 background";
    cd::Config cfg;
    bool configured = false;
    const auto cleanup = [&]() {
        if (configured) {
            cfg.profiles[0].pauseOthers = false;
            engine.SetConfig(cfg);
        }
        engine.Stop();
        bool readable = false;
        const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&readable);
        if (readable) {
            for (size_t i = 0; i < rows.size(); ++i) {
                if (rows[i].profile == backgroundName) {
                    cd::ResumeProcessSafe(rows[i], std::vector<cd::GameWindow>(), false,
                                          cd::ResumeMode::Once);
                }
            }
        }
    };

    std::wstring reason;
    CHECK(front.Start(reason, true));
    if (front.pi.hProcess == nullptr || front.image.empty()) {
        cleanup();
        return;
    }
    CHECK(background.Start(reason, false));
    if (background.pi.hProcess == nullptr || background.image.empty()) {
        cleanup();
        return;
    }
    std::string foregroundReason;
    if (!bgpause_engine_test_detail::EnsureNotForeground(background.pi.dwProcessId,
                                                         foregroundReason)) {
        std::printf("SKIPPED: T9 front game foreground setup: %s\n", foregroundReason.c_str());
        cleanup();
        return;
    }
    // The window the engine treats as the game's (visible or minimized, with a caption): for the
    // test page, its frame, shown once the page's script has run. FindWindowForPid finds mshta's
    // "Internet Explorer_Hidden" window instead [M 2026-12-09, scratchpad htawin_probe.cpp], and
    // this case put that window in front until T17i: T9 was SKIPPED in 17 of the 52 saved Gate A
    // logs that reached a total, including both runs on c4986d6.
    HWND frontWindow = nullptr;
    const ULONGLONG frontDeadline = ::GetTickCount64() + 10000ull;
    while (frontWindow == nullptr && ::GetTickCount64() < frontDeadline) {
        const std::vector<cd::GameWindow> frontWindows = cd::EnumGameWindows(front.pi.dwProcessId);
        if (!frontWindows.empty()) {
            frontWindow = frontWindows.front().hwnd;
        } else {
            ::Sleep(20);
        }
    }
    CHECK(frontWindow != nullptr);
    if (frontWindow == nullptr) {
        cleanup();
        return;
    }
    ::ShowWindowAsync(frontWindow, SW_SHOW);
    ::SetForegroundWindow(frontWindow);
    ::Sleep(100);
    if (bgpause_engine_test_detail::ForegroundPidForTests() != front.pi.dwProcessId) {
        std::printf("SKIPPED: T9 front game without the box does not pause: front child did not "
                    "own the foreground after SetForegroundWindow (actual pid %lu)\n",
                    static_cast<unsigned long>(
                        bgpause_engine_test_detail::ForegroundPidForTests()));
        cleanup();
        return;
    }

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    cfg.pauseDelayMs = 100;
    cfg.masks = cd::DeriveMasks(topo);
    cd::Profile frontProfile;
    frontProfile.name = frontName;
    frontProfile.game = front.image;
    frontProfile.gameMask = topo.defaultGameMask;
    frontProfile.heavyMask = topo.defaultHeavyMask;
    frontProfile.autoPin = false;
    frontProfile.pauseOthers = false;
    cd::Profile backgroundProfile;
    backgroundProfile.name = backgroundName;
    backgroundProfile.game = background.image;
    backgroundProfile.gameMask = topo.defaultGameMask;
    backgroundProfile.heavyMask = topo.defaultHeavyMask;
    backgroundProfile.autoPin = false;
    backgroundProfile.pauseInBackground = true;
    backgroundProfile.pauseMinimize = false;
    backgroundProfile.pauseLowerPriority = false;
    cfg.profiles.push_back(frontProfile);
    cfg.profiles.push_back(backgroundProfile);
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    configured = true;
    engine.Start(nullptr, 0);

    const ULONGLONG noPauseDeadline = ::GetTickCount64() + 3ull * cfg.pauseDelayMs + 500ull;
    while (::GetTickCount64() < noPauseDeadline) {
        if (cd::ThreadsMostlySuspended(
                cd::QueryThreadSuspendState(background.pi.dwProcessId))) {
            break;
        }
        ::Sleep(10);
    }
    if (bgpause_engine_test_detail::ForegroundPidForTests() != front.pi.dwProcessId) {
        std::printf("SKIPPED: T9 front game without the box does not pause: front child lost "
                    "the foreground before the no-pause assertion\n");
        cleanup();
        return;
    }
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(background.pi.dwProcessId)));

    cfg.profiles[0].pauseOthers = true;
    engine.SetConfig(cfg);
    bool suspended = false;
    const ULONGLONG pauseDeadline = ::GetTickCount64() + cfg.pauseDelayMs + 1500ull;
    while (::GetTickCount64() < pauseDeadline) {
        if (cd::ThreadsMostlySuspended(
                cd::QueryThreadSuspendState(background.pi.dwProcessId))) {
            suspended = true;
            break;
        }
        ::Sleep(10);
    }
    if (bgpause_engine_test_detail::ForegroundPidForTests() != front.pi.dwProcessId) {
        std::printf("SKIPPED: T9 front game without the box does not pause: front child lost "
                    "the foreground before the suspended assertion\n");
        cleanup();
        return;
    }
    CHECK(suspended);

    cfg.profiles[0].pauseOthers = false;
    engine.SetConfig(cfg);
    bool resumed = false;
    const ULONGLONG resumeDeadline = ::GetTickCount64() + 1500ull;
    while (::GetTickCount64() < resumeDeadline) {
        bool readable = false;
        const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&readable);
        if (!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(background.pi.dwProcessId)) &&
            readable && rows.empty()) {
            resumed = true;
            break;
        }
        ::Sleep(10);
    }
    CHECK(resumed);
    cleanup();
}

// C70's trade-off, end to end at the engine: while the fast path cannot read the process tree
// (Unknown), a paused game whose CHILD process is in front is not resumed by the fast path's
// selector, and the next tick resumes it from its own process snapshot. Foreground and ancestry
// come from seams, so the test never takes the real foreground.
void RunT16eTickResumeAfterUnknownLiveTest() {
    Case("T16e the tick resumes a paused game whose child is in front while ancestry is Unknown");
    CreationTimeReadableGuard creationTimeGuard;
    struct SeamReset {
        SeamReset() { Clear(); }
        ~SeamReset() { Clear(); }
        static void Clear() {
            cd::SetProcessSnapshotFailForTests(false);
            cd::SetLiveForegroundPidForTests(0);
            cd::SetForegroundWindowPidForTests(false, 0);
            cd::SetForegroundCacheForTests(0);
        }
    } seams;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt16e-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt16e-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess game;
    bgpause_engine_test_detail::StubProcess other;
    cd::Engine engine;
    const std::wstring profileName = L"T16e tick resume";
    const auto cleanup = [&]() {
        SeamReset::Clear();
        engine.Stop();
        bool readable = false;
        const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&readable);
        if (readable) {
            for (size_t i = 0; i < rows.size(); ++i) {
                if (rows[i].profile == profileName) {
                    cd::ResumeProcessSafe(rows[i], std::vector<cd::GameWindow>(), false,
                                          cd::ResumeMode::Once);
                }
            }
        }
    };

    std::wstring reason;
    CHECK(game.Start(reason, false, true));
    if (game.pi.hProcess == nullptr || game.image.empty()) {
        cleanup();
        return;
    }
    CHECK(other.Start());
    if (other.pi.hProcess == nullptr) {
        cleanup();
        return;
    }
    DWORD childPid = 0;
    for (int i = 0; i < 500; ++i) {
        if (suspender_test_detail::FindPingChild(game.pi.dwProcessId, childPid)) break;
        ::Sleep(10);
    }
    CHECK(childPid != 0);
    ULONGLONG gameCreated = 0;
    CHECK(suspender_test_detail::CreationTime(game.pi.hProcess, gameCreated));
    if (childPid == 0 || gameCreated == 0) {
        cleanup();
        return;
    }

    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    const std::wstring imageName = game.image.substr(game.image.find_last_of(L'\\') + 1);
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseOthers = false;
    cfg.profiles[0].pauseMinimize = false;
    cfg.profiles[0].pauseLowerPriority = false;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);

    // A foreign process is in front for both the engine and the suspender: the tray pause runs.
    cd::SetForegroundWindowPidForTests(true, other.pi.dwProcessId);
    cd::SetLiveForegroundPidForTests(other.pi.dwProcessId);
    engine.RequestPauseToggle(profileName);
    engine.TickOnce();
    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(game.pi.dwProcessId)));
    if (engine.GetStatus().pausedGames.size() != 1) {
        cleanup();
        return;
    }

    // The ping child is a proven descendant while the tree reads (control), and Unknown under the
    // snapshot-fail seam; with Unknown the fast path's selector resumes nothing.
    const std::vector<std::pair<DWORD, ULONGLONG>> paused = {
        std::make_pair(game.pi.dwProcessId, gameCreated)};
    CHECK(cd::ProcessDescent(childPid, game.pi.dwProcessId, gameCreated) == cd::Descent::Yes);
    CHECK(cd::SelectForegroundResumes(paused, childPid, cd::ProcessDescent) ==
          std::vector<size_t>({0u}));
    cd::SetProcessSnapshotFailForTests(true);
    CHECK(cd::ProcessDescent(childPid, game.pi.dwProcessId, gameCreated) ==
          cd::Descent::Unknown);
    CHECK(cd::SelectForegroundResumes(paused, childPid, cd::ProcessDescent).empty());

    // The child takes the foreground. One tick, from its own process snapshot, finds the child
    // among the game's descendants and resumes the game. The game must still be alive and paused
    // before the tick, and alive after it: a game that exited is also dropped from pausedGames
    // (ResumeReason::ProcessGone), and a dead process's thread state reads as not suspended.
    // ExecuteResume logs "pid=N reason=Foreground result=Ok" for the resume this test expects.
    CHECK(::WaitForSingleObject(game.pi.hProcess, 0) == WAIT_TIMEOUT);
    CHECK_EQ(static_cast<int>(engine.GetStatus().pausedGames.size()), 1);
    const std::wstring resumeNeedle = L" pid=" + std::to_wstring(game.pi.dwProcessId) +
                                      L" reason=Foreground result=Ok";
    std::wstring logBefore;
    if (!cd::ReadFileUtf8(cd::GetLogPath(), logBefore)) logBefore.clear();  // no log file yet
    cd::SetForegroundWindowPidForTests(true, childPid);
    cd::SetLiveForegroundPidForTests(childPid);
    engine.TickOnce();
    CHECK(::WaitForSingleObject(game.pi.hProcess, 0) == WAIT_TIMEOUT);
    const cd::ThreadSuspendState afterTick = cd::QueryThreadSuspendState(game.pi.dwProcessId);
    CHECK(afterTick.ok);
    CHECK(!cd::ThreadsMostlySuspended(afterTick));
    CHECK(engine.GetStatus().pausedGames.empty());
    std::wstring logAfter;
    CHECK(cd::ReadFileUtf8(cd::GetLogPath(), logAfter));
    CHECK_EQ(suspender_test_detail::LogLineDelta(logBefore, logAfter, resumeNeedle), 1);
    bool readable = false;
    const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&readable);
    CHECK(readable);
    CHECK(rows.empty());
    cleanup();
}

// C109, end to end at the engine. A game in front has no pause target, and the engine used to keep
// that answer for up to 2 s after the game left the foreground: a tray pause in that time was
// dropped by the fast path ("no cached safe target") and refused by the tick. Now the tick that
// reads a new foreground chooses the target again, and a toggle that reaches the fast path first
// waits for that tick, also across a tick whose snapshot failed. The last stage is the reverse
// case: a target chosen while the game was behind must not pause the game once it is back in front.
// Foreground comes from seams, so the test never takes the real foreground.
void RunT18ToggleAfterLeavingTheGameTest() {
    Case("T18 a tray pause right after the game leaves the foreground waits for the tick, then pauses");
    CreationTimeReadableGuard creationTimeGuard;
    struct SeamReset {
        SeamReset() { Clear(); }
        ~SeamReset() { Clear(); }
        static void Clear() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetForegroundWindowPidForTests(false, 0);
            cd::SetForegroundCacheForTests(0);
        }
    } seams;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt18-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt18-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess game;
    bgpause_engine_test_detail::StubProcess other;
    cd::Engine engine;
    const std::wstring profileName = L"T18 toggle after front";
    const auto cleanup = [&]() {
        SeamReset::Clear();
        engine.Stop();
        bool readable = false;
        const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&readable);
        if (readable) {
            for (size_t i = 0; i < rows.size(); ++i) {
                if (rows[i].profile == profileName) {
                    cd::ResumeProcessSafe(rows[i], std::vector<cd::GameWindow>(), false,
                                          cd::ResumeMode::Once);
                }
            }
        }
    };

    std::wstring reason;
    CHECK(game.Start(reason, false, false));
    if (game.pi.hProcess == nullptr || game.image.empty()) {
        cleanup();
        return;
    }
    CHECK(other.Start());
    if (other.pi.hProcess == nullptr) {
        cleanup();
        return;
    }
    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    const std::wstring imageName = game.image.substr(game.image.find_last_of(L'\\') + 1);
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.profiles[0].pauseOthers = false;
    cfg.profiles[0].pauseMinimize = false;
    cfg.profiles[0].pauseLowerPriority = false;
    engine.SetTopology(topo);
    engine.SetConfig(cfg);

    // The game is in front: the tick chooses no pause target, so the tray row is greyed.
    cd::SetForegroundWindowPidForTests(true, game.pi.dwProcessId);
    cd::SetLiveForegroundPidForTests(game.pi.dwProcessId);
    const ULONGLONG firstTickMs = ::GetTickCount64();
    engine.TickOnce();
    {
        const cd::EngineStatus st = engine.GetStatus();
        CHECK_EQ(static_cast<int>(st.pausableGames.size()), 1);
        if (st.pausableGames.size() != 1) {
            cleanup();
            return;
        }
        CHECK(st.pausableGames[0].inFront);
        CHECK_EQ(static_cast<int>(st.pausableGames[0].pid), 0);
        CHECK(!st.pausableGames[0].paused);
    }

    // Another window takes the foreground and the tray pause reaches the fast path before the next
    // tick. The fast path holds only the game-in-front tick's answer (no target): it must keep the
    // request, not drop it.
    cd::SetForegroundWindowPidForTests(true, other.pi.dwProcessId);
    cd::SetLiveForegroundPidForTests(other.pi.dwProcessId);
    const std::wstring waitsNeedle =
        L"pause toggle for profile '" + profileName + L"' waits for the next tick";
    const std::wstring ignoredNeedle = L"ignored pause toggle for profile '" + profileName + L"'";
    std::wstring logBefore;
    if (!cd::ReadFileUtf8(cd::GetLogPath(), logBefore)) logBefore.clear();  // no log file yet
    engine.RequestPauseToggle(profileName);
    engine.FastPathOnceForTests();
    CHECK(engine.GetStatus().pausedGames.empty());
    std::wstring logAfterFast;
    CHECK(cd::ReadFileUtf8(cd::GetLogPath(), logAfterFast));
    CHECK_EQ(suspender_test_detail::LogLineDelta(logBefore, logAfterFast, waitsNeedle), 1);
    CHECK_EQ(suspender_test_detail::LogLineDelta(logBefore, logAfterFast, ignoredNeedle), 0);

    // A tick whose snapshot fails returns before it takes the queue, so the request waits on.
    engine.SetSnapshotFailForTests(1);
    engine.TickOnce();
    CHECK_EQ(engine.SnapshotFailRemainingForTests(), 0);
    CHECK(engine.GetStatus().pausedGames.empty());

    // The next tick reads the new foreground, chooses the target again and runs the waiting
    // request. Only a tick inside the 2 s the old answer was kept tells the fix from the old
    // expiry: a later one is a skip, and nothing after it is asserted.
    engine.TickOnce();
    const ULONGLONG pauseTickMs = ::GetTickCount64() - firstTickMs;
    if (pauseTickMs >= 2000ull) {
        std::printf("SKIPPED: T18 the pausing tick came %llu ms after the first, past the old 2 s "
                    "expiry, so this run cannot tell the fix from the old code\n",
                    pauseTickMs);
        cleanup();
        return;
    }
    {
        const cd::EngineStatus after = engine.GetStatus();
        CHECK_EQ(static_cast<int>(after.pausedGames.size()), 1);
        CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(game.pi.dwProcessId)));
        CHECK_EQ(static_cast<int>(after.pausableGames.size()), 1);
        if (after.pausableGames.size() == 1) CHECK(after.pausableGames[0].paused);
        std::wstring logAfterTick;
        CHECK(cd::ReadFileUtf8(cd::GetLogPath(), logAfterTick));
        CHECK_EQ(suspender_test_detail::LogLineDelta(logBefore, logAfterTick, ignoredNeedle), 0);
        if (after.pausedGames.size() != 1) {
            cleanup();
            return;
        }
    }

    // The reverse case. A tray Resume, then a tick with the other window still in front, so the
    // cached target is the game; then the game comes back in front and a tray pause reaches the
    // fast path before any tick. The fast path uses that cached target, and the suspender's own
    // live-foreground check must refuse it: the game in front is never paused.
    engine.RequestPauseToggle(profileName);
    engine.TickOnce();
    CHECK(engine.GetStatus().pausedGames.empty());
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(game.pi.dwProcessId)));
    engine.TickOnce();
    {
        const cd::EngineStatus st = engine.GetStatus();
        CHECK_EQ(static_cast<int>(st.pausableGames.size()), 1);
        if (st.pausableGames.size() == 1) CHECK(st.pausableGames[0].pid != 0);
    }
    cd::SetForegroundWindowPidForTests(true, game.pi.dwProcessId);
    {
        const cd::EngineStatus menu = engine.GetTrayStatus();
        CHECK_EQ(static_cast<int>(menu.pausableGames.size()), 1);
        if (menu.pausableGames.size() == 1) {
            CHECK(menu.pausableGames[0].inFront);
            CHECK(!cd::TrayPauseRowEnabled(menu.pausableGames[0]));
        }
    }
    // The popup is ours. The suspender must still see the game that owned focus before it.
    cd::SetLiveForegroundPidForTests(0);
    cd::SetForegroundWindowPidForTests(true, ::GetCurrentProcessId());
    engine.RequestPauseToggle(profileName);
    engine.FastPathOnceForTests();
    CHECK(engine.GetStatus().pausedGames.empty());
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(game.pi.dwProcessId)));
    engine.TickOnce();
    CHECK(engine.GetStatus().pausedGames.empty());
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(game.pi.dwProcessId)));
    bool readable = false;
    const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&readable);
    CHECK(readable);
    CHECK(rows.empty());
    cleanup();
}

// C109's automatic half. With "Pause other games" on the governed game in front and no pause
// delay, rule R2 pauses a background game on the first tick that sees it behind; before the fix
// that tick still held the "no target" chosen while the game was in front, for up to 2 s. The
// game itself in front is never paused. Foreground comes from seams.
void RunT18bAutomaticPauseAfterLeavingTheGameTest() {
    Case("T18b the automatic pause starts on the first tick after the game leaves the foreground");
    CreationTimeReadableGuard creationTimeGuard;
    struct SeamReset {
        SeamReset() { Clear(); }
        ~SeamReset() { Clear(); }
        static void Clear() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetForegroundWindowPidForTests(false, 0);
            cd::SetForegroundCacheForTests(0);
        }
    } seams;
    const std::wstring cpuJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt18b-cpu-");
    const std::wstring suspendJournal =
        bgpause_engine_test_detail::TestJournalPath(L"bgpt18b-suspend-");
    bgpause_engine_test_detail::JournalRedirect journals(cpuJournal, suspendJournal);
    bgpause_engine_test_detail::DetachedWindowProcess game;
    bgpause_engine_test_detail::StubProcess front;
    cd::Engine engine;
    const std::wstring profileName = L"T18b background game";
    const std::wstring frontName = L"T18b front game";
    const auto cleanup = [&]() {
        SeamReset::Clear();
        engine.Stop();
        bool readable = false;
        const std::vector<cd::SuspendRecord> rows = cd::SuspendJournalRead(&readable);
        if (readable) {
            for (size_t i = 0; i < rows.size(); ++i) {
                if (rows[i].profile == profileName) {
                    cd::ResumeProcessSafe(rows[i], std::vector<cd::GameWindow>(), false,
                                          cd::ResumeMode::Once);
                }
            }
        }
    };

    std::wstring reason;
    CHECK(game.Start(reason, false, false));
    if (game.pi.hProcess == nullptr || game.image.empty()) {
        cleanup();
        return;
    }
    CHECK(front.Start());
    if (front.pi.hProcess == nullptr || front.image.empty()) {
        cleanup();
        return;
    }
    cd::Topology topo;
    CHECK(bgpause_engine_test_detail::DetectTestTopology(topo));
    if (topo.totalLogicalProcessors <= 0) {
        cleanup();
        return;
    }
    const std::wstring imageName = game.image.substr(game.image.find_last_of(L'\\') + 1);
    cd::Config cfg = bgpause_engine_test_detail::MakePauseTestConfig(
        imageName, topo, profileName.c_str(), false);
    cfg.pauseDelayMs = 0;
    cfg.profiles[0].pauseOthers = false;
    cfg.profiles[0].pauseMinimize = false;
    cfg.profiles[0].pauseLowerPriority = false;
    cd::Profile frontProfile;
    frontProfile.name = frontName;
    frontProfile.game = front.image;
    frontProfile.gameMask = topo.defaultGameMask;
    frontProfile.heavyMask = topo.defaultHeavyMask;
    frontProfile.autoPin = false;
    frontProfile.pauseOthers = true;
    cfg.profiles.push_back(frontProfile);
    engine.SetTopology(topo);
    engine.SetConfig(cfg);

    // The game is in front: no target, no pause, whatever the governed front could ask.
    cd::SetForegroundWindowPidForTests(true, game.pi.dwProcessId);
    cd::SetLiveForegroundPidForTests(game.pi.dwProcessId);
    const ULONGLONG firstTickMs = ::GetTickCount64();
    engine.TickOnce();
    CHECK(engine.GetStatus().pausedGames.empty());
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(game.pi.dwProcessId)));

    // The governed game with "Pause other games" takes the foreground: the next tick pauses the
    // background game at once (no delay), inside the 2 s the old answer was kept.
    cd::SetForegroundWindowPidForTests(true, front.pi.dwProcessId);
    cd::SetLiveForegroundPidForTests(front.pi.dwProcessId);
    engine.TickOnce();
    const ULONGLONG pauseTickMs = ::GetTickCount64() - firstTickMs;
    if (pauseTickMs >= 2000ull) {
        std::printf("SKIPPED: T18b the second tick came %llu ms after the first, past the old 2 s "
                    "expiry, so this run cannot tell the fix from the old code\n",
                    pauseTickMs);
        cleanup();
        return;
    }
    const cd::EngineStatus after = engine.GetStatus();
    CHECK_EQ(static_cast<int>(after.pausedGames.size()), 1);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(game.pi.dwProcessId)));
    cleanup();
}
