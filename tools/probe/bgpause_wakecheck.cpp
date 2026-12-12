// Drives the real Engine (CD_TESTS seams) against two dummy games started minimized and never
// activated, so nothing here takes the desktop's focus. Journals go to this folder.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include "engine.h"
#include "config.h"
#include "topology.h"
#include "procwatch.h"
#include "suspender.h"
#include "applier.h"

static int g_fails = 0;
static void Check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fails;
}

static DWORD StartUnderShell(const std::wstring& exe, const wchar_t* args, HANDLE& process,
                             HANDLE* uiThread = nullptr) {   // set: visible, but off every screen
    DWORD shellPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    HANDLE shell = OpenProcess(PROCESS_CREATE_PROCESS, FALSE, shellPid);
    if (shell == nullptr) return 0;
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<BYTE> storage(bytes);
    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow = SW_SHOWMINNOACTIVE;
    if (uiThread != nullptr) {
        si.StartupInfo.wShowWindow = SW_SHOWNOACTIVATE;
        si.StartupInfo.dwFlags |= STARTF_USEPOSITION;
        si.StartupInfo.dwX = si.StartupInfo.dwY = static_cast<DWORD>(-20000);
    }
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &shell,
                              sizeof(shell), nullptr, nullptr);
    std::wstring command = L"\"" + exe + L"\" " + args;
    PROCESS_INFORMATION pi = {};
    const BOOL ok = CreateProcessW(exe.c_str(), &command[0], nullptr, nullptr, FALSE,
                                   EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                   &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(si.lpAttributeList);
    CloseHandle(shell);
    if (!ok) return 0;
    if (uiThread != nullptr) *uiThread = pi.hThread; else CloseHandle(pi.hThread);
    process = pi.hProcess;
    return pi.dwProcessId;
}

static cd::Engine* g_engine = nullptr;
static bool Paused(DWORD pid) {
    const cd::EngineStatus status = g_engine->GetStatus();
    for (const auto& row : status.pausedGames) if (row.pid == pid) return true;
    return false;
}
// Milliseconds until the game's pause state is `want`, or -1 when it never was within `budget`.
static long long WaitPaused(DWORD pid, bool want, ULONGLONG budget) {
    const ULONGLONG start = GetTickCount64();
    do {
        if (Paused(pid) == want) return static_cast<long long>(GetTickCount64() - start);
        Sleep(5);
    } while (GetTickCount64() - start < budget);
    return -1;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    const std::wstring dir = argv[1];
    cd::JournalSetPathForTests(dir + L"\\applied.journal");
    cd::SuspendJournalSetPathForTests(dir + L"\\suspended.journal");
    const std::wstring gameExe = dir + L"\\wake_game.exe", frontExe = dir + L"\\wake_front.exe";
    HANDLE game = nullptr, front = nullptr;
    const DWORD gamePid = StartUnderShell(gameExe, L"--game 4 64", game);
    const DWORD frontPid = StartUnderShell(frontExe, L"--front", front);
    if (gamePid == 0 || frontPid == 0) { printf("FAIL setup\n"); return 2; }
    Sleep(700);

    cd::Topology topo;
    std::wstring error;
    if (!cd::DetectTopology(topo, &error)) return 2;
    cd::Config cfg;
    cfg.pollMs = 100;
    cfg.pauseDelayMs = 300;
    cfg.pauseMinimizeWaitMs = 0;
    cfg.masks = cd::DeriveMasks(topo);
    cfg.exclusions.clear();
    cd::Profile g, f;
    g.name = L"Wake game"; g.game = L"wake_game.exe"; g.gameMask = cfg.masks[0].name;
    g.autoPin = false; g.extremeMode = false; g.pauseInBackground = true;
    g.pauseOthers = false;
    f.name = L"Wake front"; f.game = L"wake_front.exe"; f.gameMask = cfg.masks[0].name;
    f.autoPin = false; f.extremeMode = false; f.pauseInBackground = false; f.pauseOthers = true;
    cfg.profiles.push_back(g);
    cfg.profiles.push_back(f);

    cd::SetForegroundCacheForTests(frontPid);
    cd::SetForegroundWindowPidForTests(true, frontPid);
    cd::Engine engine;
    g_engine = &engine;
    engine.SetNullForegroundInputForTests(0);
    engine.SetNullForegroundForegroundForTests(static_cast<int>(frontPid));
    engine.SetTopology(topo);
    engine.SetConfig(cfg);
    engine.Start(nullptr, 0);

    const auto foreground = [&](DWORD pid) {   // 0 is "Windows reports no foreground window"
        cd::SetForegroundWindowPidForTests(true, pid);
        engine.SetNullForegroundForegroundForTests(static_cast<int>(pid));
    };

    long long ms = WaitPaused(gamePid, true, 4000);
    printf("      auto pause after %lld ms\n", ms);
    Check(ms >= 0, "setup: the game behind is paused");

    // 0. Nobody pressed anything (a display change): awake for at most about 3 s.
    Sleep(200);
    foreground(0);
    Check(WaitPaused(gamePid, false, 1000) >= 0, "a NULL with no key or click wakes the game too");
    ms = WaitPaused(gamePid, true, 13000);
    printf("      re-paused after %lld ms of NULL with no input\n", ms);
    Check(ms >= 2700 && ms <= 3800, "and is bounded at about 3 s");
    foreground(frontPid);
    Sleep(300);

    // 1. The user clicks the game; its window thread needs 2.5 s before it takes the focus.
    engine.SetNullForegroundInputForTests(1);
    Sleep(60);
    engine.SetNullForegroundInputForTests(0);
    foreground(0);
    ms = WaitPaused(gamePid, false, 1000);
    printf("      woke after %lld ms\n", ms);
    Check(ms >= 0, "a NULL foreground wakes the game");
    const long long again = WaitPaused(gamePid, true, 2500);
    printf("      re-paused after %lld ms (-1: never)\n", again);
    Check(again < 0, "the game stays awake while the foreground is still NULL (2.5 s)");
    foreground(gamePid);
    if (again >= 0) WaitPaused(gamePid, false, 1000);
    Check(WaitPaused(gamePid, true, 1200) < 0, "the game stays awake once it is in front");

    // 2. The foreground is NULL for a moment and the front game has it back: pause again soon.
    foreground(frontPid);
    Check(WaitPaused(gamePid, true, 3000) >= 0, "back to the front game: paused by the normal rule");
    foreground(0);
    Check(WaitPaused(gamePid, false, 1000) >= 0, "a short NULL wakes the game");
    foreground(frontPid);
    ms = WaitPaused(gamePid, true, 3000);
    printf("      re-paused %lld ms after the front game had the foreground back\n", ms);
    Check(ms >= 0 && ms <= 1100, "a short NULL ends with the game paused again within 1.1 s");

    // 3. The foreground stays NULL for good: bounded. (One poll with the front game first.)
    Sleep(200);
    engine.SetNullForegroundInputForTests(1);
    Sleep(60);
    engine.SetNullForegroundInputForTests(0);
    foreground(0);
    Check(WaitPaused(gamePid, false, 1000) >= 0, "a lasting NULL after a click wakes the game");
    ms = WaitPaused(gamePid, true, 13000);
    printf("      re-paused after %lld ms of NULL\n", ms);
    Check(ms >= 9000 && ms <= 11500, "a lasting NULL is bounded at about 10 s");
    Check(WaitPaused(gamePid, false, 600) < 0, "and latched: no new wake without a new press");
    engine.SetNullForegroundInputForTests(1);
    Check(WaitPaused(gamePid, false, 600) >= 0, "a new press wakes it again");

    // 3b. The process list cannot be read when the episode ends: the episode cannot pause the game
    // again, and the normal rule does it as soon as the list is back.
    foreground(gamePid);
    WaitPaused(gamePid, false, 1000);
    engine.SetNullForegroundInputForTests(0);
    foreground(frontPid);
    Check(WaitPaused(gamePid, true, 3000) >= 0, "setup: the game behind is paused again");
    Sleep(200);
    foreground(0);
    WaitPaused(gamePid, false, 1000);
    engine.SetSnapshotFailForTests(1000);
    foreground(frontPid);
    Check(WaitPaused(gamePid, true, 1300) < 0, "no process list: the episode ends without a pause");
    engine.SetSnapshotFailForTests(0);
    ms = WaitPaused(gamePid, true, 4000);
    printf("      paused %lld ms after the list could be read again\n", ms);
    Check(ms >= 0, "and the normal rule pauses the game, so it is not left awake");

    // 4. A game whose window thread does not answer (a loading screen) cannot be minimized in time.
    engine.SetNullForegroundInputForTests(0);
    foreground(frontPid);
    HANDLE slow = nullptr, slowUi = nullptr;
    const DWORD slowPid = StartUnderShell(dir + L"\\wake_slow.exe", L"--game 2 64", slow, &slowUi);
    for (int i = 0; i < 100 && cd::EnumGameWindows(slowPid).empty(); ++i) Sleep(20);
    Check(!cd::EnumGameWindows(slowPid).empty(), "setup: the slow game has a window");
    SuspendThread(slowUi);
    FILETIME created = {}, unused = {};
    GetProcessTimes(slow, &created, &unused, &unused, &unused);
    const ULONGLONG slowCreated = (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) |
                                  created.dwLowDateTime;

    // 4a. The user goes back to it during the wait: give up at once, not after a second.
    std::thread back([&]() { Sleep(200); cd::SetLiveForegroundPidForTests(slowPid); });
    const ULONGLONG asked = GetTickCount64();
    cd::SetLiveForegroundPidForTests(frontPid);
    cd::SuspendOptions options;
    const cd::SuspendOutcome gaveUp = cd::SuspendProcessSafe(slowPid, slowCreated, L"wake_slow.exe",
                                                             L"Wake slow", options);
    const ULONGLONG took = GetTickCount64() - asked;
    back.join();
    cd::SetLiveForegroundPidForTests(0);
    printf("      %S after %llu ms\n", cd::SuspendResultName(gaveUp.result), took);
    Check(gaveUp.result == cd::SuspendResult::Aborted && took < 600,
          "going back to the game ends the minimize wait at once");

    // 4b. It stays behind: the first try fails, and the game is paused once its window answers.
    cd::Profile s = g;
    s.name = L"Wake slow"; s.game = L"wake_slow.exe"; s.pauseMinimize = true;
    cfg.profiles.push_back(s);
    engine.SetConfig(cfg);
    Check(WaitPaused(slowPid, true, 5000) < 0, "a window that does not answer is not paused");
    ResumeThread(slowUi);
    ms = WaitPaused(slowPid, true, 40000);
    printf("      paused %lld ms after its window answered again\n", ms);
    Check(ms >= 0, "and is tried again, so the game does get paused");

    engine.Stop();
    Check(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(slowPid)), "slow: awake after Stop");
    TerminateProcess(slow, 0);
    Check(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(gamePid)), "awake after Stop");
    cd::SetForegroundWindowPidForTests(false, 0);
    TerminateProcess(game, 0);
    TerminateProcess(front, 0);
    CloseHandle(game);
    CloseHandle(front);
    printf("WAKECHECK FAILS=%d\n", g_fails);
    return g_fails == 0 ? 0 : 1;
}
