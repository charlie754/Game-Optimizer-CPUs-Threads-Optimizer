#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <stdio.h>
#include <string>
#include <vector>

#include "applier.h"
#include "bgpause_policy.h"
#include "config.h"
#include "engine.h"
#include "procwatch.h"
#include "suspender.h"
#include "topology.h"

namespace {

using cd::Config;
using cd::Engine;
using cd::EngineStatus;
using cd::Profile;

volatile LONG g_stopRequested = 0;

BOOL WINAPI ConsoleHandler(DWORD signal) {
    if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT ||
        signal == CTRL_CLOSE_EVENT || signal == CTRL_LOGOFF_EVENT ||
        signal == CTRL_SHUTDOWN_EVENT) {
        InterlockedExchange(&g_stopRequested, 1);
        return TRUE;
    }
    return FALSE;
}

bool StopRequested() {
    return InterlockedCompareExchange(&g_stopRequested, 0, 0) != 0;
}

std::wstring JoinPath(const std::wstring& directory, const wchar_t* leaf) {
    if (directory.empty()) return std::wstring(leaf);
    if (directory[directory.size() - 1] == L'\\') return directory + leaf;
    return directory + L"\\" + leaf;
}

std::wstring QuoteArg(const std::wstring& value) {
    std::wstring quoted = L"\"";
    quoted += value;
    quoted += L"\"";
    return quoted;
}

ULONGLONG FileTimeValue(const FILETIME& time) {
    return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) |
           static_cast<ULONGLONG>(time.dwLowDateTime);
}

bool ProcessTimes(DWORD pid, ULONGLONG& creation, ULONGLONG& cpu) {
    creation = 0;
    cpu = 0;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) return false;
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    const BOOL ok = GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    if (!ok) return false;
    creation = FileTimeValue(created);
    cpu = FileTimeValue(kernel) + FileTimeValue(user);
    return creation != 0;
}

bool QueryImagePath(DWORD pid, std::wstring& path) {
    path.clear();
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) return false;
    wchar_t buffer[32768] = {};
    DWORD length = static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0]));
    const BOOL ok = QueryFullProcessImageNameW(process, 0, buffer, &length);
    CloseHandle(process);
    if (!ok) return false;
    path.assign(buffer, length);
    return true;
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    if (left.size() != right.size()) return false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (towlower(left[i]) != towlower(right[i])) return false;
    }
    return true;
}

bool MakeFreshTempDirectory(std::wstring& directory) {
    wchar_t temp[MAX_PATH] = {};
    const DWORD length = GetTempPathW(static_cast<DWORD>(sizeof(temp) / sizeof(temp[0])), temp);
    if (length == 0 || length >= sizeof(temp) / sizeof(temp[0])) return false;
    directory.assign(temp, length);
    if (!directory.empty() && directory[directory.size() - 1] == L'\\') directory.pop_back();
    directory += L"\\bgpgateb-" + std::to_wstring(GetCurrentProcessId());
    if (CreateDirectoryW(directory.c_str(), nullptr)) return true;
    return false;
}

bool DirectoryExists(const std::wstring& directory) {
    const DWORD attributes = GetFileAttributesW(directory.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool WriteTextFile(const std::wstring& path, const std::string& text) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
                              nullptr);
    CloseHandle(file);
    return ok != FALSE && written == text.size();
}

bool ReadTextFile(const std::wstring& path, std::string& text) {
    text.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || size.QuadPart > 64) {
        CloseHandle(file);
        return false;
    }
    text.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    const BOOL ok = ReadFile(file, text.empty() ? nullptr : &text[0],
                             static_cast<DWORD>(text.size()), &read, nullptr);
    CloseHandle(file);
    if (!ok) return false;
    text.resize(read);
    return true;
}

bool ParsePid(const std::string& text, DWORD& pid) {
    if (text.empty()) return false;
    unsigned long value = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        value = value * 10u + static_cast<unsigned long>(text[i] - '0');
        if (value > 0xfffffffful) return false;
    }
    if (value == 0) return false;
    pid = static_cast<DWORD>(value);
    return true;
}

void PumpMessages() {
    MSG message = {};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

bool PumpUntil(DWORD timeoutMs, const std::function<bool()>& condition) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (!StopRequested()) {
        if (condition()) return true;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return condition();
        const ULONGLONG remaining = deadline - now;
        // 5 ms slices: the condition must be re-sampled even when no message arrives, or a
        // latency check can only resolve whole seconds (measured 2026-12-05: S3 read 1011 ms
        // for a resume the engine log placed about 60 ms after the switch).
        const DWORD waitMs = remaining > 5 ? 5 : static_cast<DWORD>(remaining);
        const DWORD result = MsgWaitForMultipleObjectsEx(0, nullptr, waitMs, QS_ALLINPUT,
                                                         MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0) PumpMessages();
    }
    return false;
}

bool PumpFor(DWORD durationMs) {
    return PumpUntil(durationMs, []() { return false; });
}

class ChildProcess {
public:
    ChildProcess() = default;
    ~ChildProcess() { Close(); }

    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    bool Spawn(const std::wstring& executable, const std::wstring& arguments) {
        std::wstring command = QuoteArg(executable);
        if (!arguments.empty()) {
            command += L" ";
            command += arguments;
        }
        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process = {};
        if (!CreateProcessW(executable.c_str(), &command[0], nullptr, nullptr, FALSE,
                            CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &startup, &process)) {
            return false;
        }
        process_ = process;
        path_ = executable;
        owned_ = true;
        return true;
    }

    // Like Spawn, but Windows records `parent` (a handle with PROCESS_CREATE_PROCESS) as the new
    // process's parent, so a chain game -> launcher -> front can be built without changing the
    // dummy.
    bool SpawnUnder(const std::wstring& executable, const std::wstring& arguments, HANDLE parent,
                    DWORD extraFlags = 0) {
        std::wstring command = QuoteArg(executable);
        if (!arguments.empty()) {
            command += L" ";
            command += arguments;
        }
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (size == 0) return false;
        std::vector<unsigned char> buffer(size);
        LPPROC_THREAD_ATTRIBUTE_LIST list =
            reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return false;
        HANDLE parentHandle = parent;
        bool ok = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                            &parentHandle, sizeof(parentHandle), nullptr,
                                            nullptr) != FALSE;
        STARTUPINFOEXW startup = {};
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = list;
        PROCESS_INFORMATION process = {};
        ok = ok && CreateProcessW(executable.c_str(), &command[0], nullptr, nullptr, FALSE,
                                  CREATE_NEW_PROCESS_GROUP | EXTENDED_STARTUPINFO_PRESENT | extraFlags,
                                  nullptr, nullptr, &startup.StartupInfo, &process) != FALSE;
        DeleteProcThreadAttributeList(list);
        if (!ok) return false;
        process_ = process;
        path_ = executable;
        owned_ = true;
        return true;
    }

    bool Adopt(DWORD pid, const std::wstring& executable) {
        if (pid == 0 || pid == GetCurrentProcessId()) return false;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE |
                                         PROCESS_SUSPEND_RESUME | SYNCHRONIZE,
                                     FALSE, pid);
        if (process == nullptr) return false;
        process_.hProcess = process;
        process_.hThread = nullptr;
        process_.dwProcessId = pid;
        process_.dwThreadId = 0;
        path_ = executable;
        owned_ = true;
        return true;
    }

    DWORD Pid() const { return process_.dwProcessId; }

    bool Valid() const { return process_.hProcess != nullptr; }

    bool Running() const {
        return Valid() && WaitForSingleObject(process_.hProcess, 0) == WAIT_TIMEOUT;
    }

    bool Wait(DWORD timeoutMs) const {
        return Valid() && WaitForSingleObject(process_.hProcess, timeoutMs) == WAIT_OBJECT_0;
    }

    bool ExitCode(DWORD& exitCode) const {
        exitCode = 0;
        return Valid() && GetExitCodeProcess(process_.hProcess, &exitCode) != FALSE;
    }

    void Terminate() {
        if (!Valid()) return;
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (!Running()) break;
            TerminateProcess(process_.hProcess, 7);
            if (WaitForSingleObject(process_.hProcess, 3000) == WAIT_OBJECT_0) break;
        }
        Close();
    }

    void Close() {
        if (process_.hThread != nullptr) {
            CloseHandle(process_.hThread);
            process_.hThread = nullptr;
        }
        if (process_.hProcess != nullptr) {
            CloseHandle(process_.hProcess);
            process_.hProcess = nullptr;
        }
        owned_ = false;
        path_.clear();
        process_.dwProcessId = 0;
    }

private:
    PROCESS_INFORMATION process_ = {};
    std::wstring path_;
    bool owned_ = false;
};

struct ScenarioResult {
    enum State { Pass, Fail, Skipped } state = Fail;
    std::string detail;
};

ScenarioResult Pass(const std::string& detail) {
    ScenarioResult result;
    result.state = ScenarioResult::Pass;
    result.detail = detail;
    return result;
}

ScenarioResult Fail(const std::string& detail) {
    ScenarioResult result;
    result.state = ScenarioResult::Fail;
    result.detail = detail;
    return result;
}

ScenarioResult SkipFg(const std::string& detail) {
    ScenarioResult result;
    result.state = ScenarioResult::Skipped;
    result.detail = std::string("SKIPPED-FG: ") + detail;
    return result;
}

class GateHarness {
public:
    GateHarness(const std::wstring& root, const std::wstring& dummyPath)
        : root_(root),
          gameExe_(JoinPath(root, L"bgpause_game.exe")),
          frontExe_(JoinPath(root, L"bgpause_front.exe")),
          otherExe_(JoinPath(root, L"bgpause_other.exe")),
          crashPidFile_(JoinPath(root, L"crash.pid")),
          dummyPath_(dummyPath) {}

    ~GateHarness() { Cleanup(); }

    bool InstallDummyCopies() {
        if (!CopyFileW(dummyPath_.c_str(), gameExe_.c_str(), FALSE)) return false;
        if (!CopyFileW(dummyPath_.c_str(), frontExe_.c_str(), FALSE)) return false;
        if (!CopyFileW(dummyPath_.c_str(), otherExe_.c_str(), FALSE)) return false;
        return true;
    }

    ScenarioResult RunScenario(int number) {
        CleanupScenario();
        dummySetupFailed_ = false;
        switch (number) {
            case 1: return ScenarioSelection();
            case 2: return ScenarioAutoPause();
            case 3: return ScenarioForegroundResume();
            case 4: return ScenarioManualToggle();
            case 5: return ScenarioOtherGameExit();
            case 6: return ScenarioEnginePause();
            case 7: return ScenarioShutdown();
            case 8: return ScenarioCrashRecovery();
            case 9: return ScenarioStubOnly();
            case 10: return ScenarioFrontPauseOthersToggle();
            case 11: return ScenarioOrphanedFront();
            case 12: return ScenarioRowGoneAfterExit();
            case 13: return ScenarioSiblingFrontBlocksToggle();
            case 14: return ScenarioSlowWakeSwitch();
            default: return Fail("invalid scenario");
        }
    }

    void Cleanup() {
        CleanupScenario();
        AdoptMatchingDummyProcesses();
        ForceResumeOwned();
        TerminateChildren();
        TerminateMatchingDummyProcesses();
        DeleteFileW(crashPidFile_.c_str());
        DeleteFileW(gameExe_.c_str());
        DeleteFileW(frontExe_.c_str());
        DeleteFileW(otherExe_.c_str());
        RemoveDirectoryW(root_.c_str());
    }

    int RunCrashChild() {
        if (!InstallChildEngine()) TerminateProcess(GetCurrentProcess(), 9);

        ChildProcess* game = StartDummy(gameExe_, L"--game 8 300", true);
        if (game == nullptr || !game->Valid()) {
            TerminateProcess(GetCurrentProcess(), 9);
        }
        const DWORD gamePid = game->Pid();
        WriteTextFile(crashPidFile_, std::to_string(static_cast<unsigned long>(gamePid)));
        PumpUntil(3000, [gamePid]() { return !cd::EnumGameWindows(gamePid).empty(); });

        ChildProcess* other = StartDummy(otherExe_, L"--front", true);
        if (other == nullptr || !other->Valid()) TerminateProcess(GetCurrentProcess(), 9);
        std::string foregroundReason;
        if (!SwitchToPid(other->Pid(), foregroundReason)) {
            // Exit code 6: the window switch failed, which the parent reports as SKIPPED-FG.
            // With exit 9 an open Windows search panel read as an engine FAIL (5b899b7 run 1).
            TerminateProcess(GetCurrentProcess(), 6);
        }

        if (!PumpUntil(4000, [this, gamePid]() { return HasPausableGame(gamePid, true); })) {
            TerminateProcess(GetCurrentProcess(), 9);
        }
        engine_->RequestPauseToggle(gameProfileName_);
        PumpUntil(4000, [this, gamePid]() { return IsPaused(gamePid); });
        TerminateProcess(GetCurrentProcess(), 9);
        return 9;
    }

private:
    const std::wstring root_;
    const std::wstring gameExe_;
    const std::wstring frontExe_;
    const std::wstring otherExe_;
    const std::wstring crashPidFile_;
    const std::wstring dummyPath_;
    const std::wstring gameProfileName_ = L"GateB game";
    const std::wstring frontProfileName_ = L"GateB front";
    std::vector<std::unique_ptr<ChildProcess>> children_;
    std::unique_ptr<Engine> engine_;
    cd::Topology topology_;
    Config config_;
    bool dummySetupFailed_ = false;

    void CleanupScenario() {
        if (engine_ != nullptr) {
            engine_->Stop();
            engine_.reset();
        }
        AdoptMatchingDummyProcesses();
        ForceResumeOwned();
        TerminateChildren();
        TerminateMatchingDummyProcesses();
        DeleteFileW(crashPidFile_.c_str());
    }

    void TerminateChildren() {
        for (size_t i = 0; i < children_.size(); ++i) {
            if (children_[i] != nullptr) children_[i]->Terminate();
        }
        children_.clear();
    }

    void TerminateMatchingDummyProcesses() {
        for (int attempt = 0; attempt < 3; ++attempt) {
            bool found = false;
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot == INVALID_HANDLE_VALUE) return;
            PROCESSENTRY32W entry = {};
            entry.dwSize = sizeof(entry);
            if (Process32FirstW(snapshot, &entry)) {
                do {
                    if (entry.th32ProcessID == GetCurrentProcessId()) continue;
                    std::wstring path;
                    if (!QueryImagePath(entry.th32ProcessID, path)) continue;
                    if (!SamePath(path, gameExe_) && !SamePath(path, frontExe_) &&
                        !SamePath(path, otherExe_)) continue;
                    found = true;
                    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE |
                                                     SYNCHRONIZE,
                                                 FALSE, entry.th32ProcessID);
                    if (process == nullptr) continue;
                    for (int terminateAttempt = 0; terminateAttempt < 3; ++terminateAttempt) {
                        if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) break;
                        TerminateProcess(process, 7);
                        if (WaitForSingleObject(process, 3000) == WAIT_OBJECT_0) break;
                    }
                    CloseHandle(process);
                } while (Process32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
            if (!found) return;
            Sleep(50);
        }
    }

    void AdoptMatchingDummyProcesses() {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return;
        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry)) {
            do {
                if (entry.th32ProcessID == GetCurrentProcessId()) continue;
                std::wstring path;
                if (!QueryImagePath(entry.th32ProcessID, path)) continue;
                if (!SamePath(path, gameExe_) && !SamePath(path, frontExe_) &&
                    !SamePath(path, otherExe_)) continue;
                bool alreadyKnown = false;
                for (size_t i = 0; i < children_.size(); ++i) {
                    if (children_[i] != nullptr && children_[i]->Pid() == entry.th32ProcessID) {
                        alreadyKnown = true;
                        break;
                    }
                }
                if (alreadyKnown) continue;
                std::unique_ptr<ChildProcess> adopted(new ChildProcess());
                if (adopted->Adopt(entry.th32ProcessID, path)) children_.push_back(std::move(adopted));
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }

    void ForceResumeOwned() {
        bool readable = true;
        const std::vector<cd::SuspendRecord> records = cd::SuspendJournalRead(&readable);
        if (!readable) return;
        for (size_t i = 0; i < records.size(); ++i) {
            bool owned = false;
            for (size_t j = 0; j < children_.size(); ++j) {
                if (children_[j] != nullptr && children_[j]->Pid() == records[i].pid) {
                    owned = true;
                    break;
                }
            }
            if (!owned) continue;
            cd::ResumeProcessSafe(records[i], cd::EnumGameWindows(records[i].pid), false,
                                  cd::ResumeMode::Force);
        }
    }

    bool InstallChildEngine() {
        if (!DetectAndBuildConfig()) return false;
        engine_.reset(new Engine());
        engine_->SetTopology(topology_);
        engine_->SetConfig(config_);
        engine_->Start(nullptr, 0);
        cd::StartForegroundTracking();
        return true;
    }

    bool DetectAndBuildConfig() {
        std::wstring error;
        if (!cd::DetectTopology(topology_, &error)) return false;
        config_ = Config();
        config_.pollMs = 100;
        config_.pauseDelayMs = 300;
        config_.pauseMinimizeWaitMs = 0;
        config_.paused = false;
        config_.masks = cd::DeriveMasks(topology_);
        config_.exclusions.clear();
        if (config_.masks.empty()) return false;

        Profile game;
        game.name = gameProfileName_;
        game.game = L"bgpause_game.exe";
        game.gameMask = config_.masks[0].name;
        game.heavy.clear();
        game.heavyMask.clear();
        game.autoPin = false;
        game.extremeMode = false;
        game.pauseInBackground = true;
        game.pauseMinimize = true;
        game.pauseLowerPriority = true;
        game.resumeOnFgExit = true;

        Profile front;
        front.name = frontProfileName_;
        front.game = L"bgpause_front.exe";
        front.gameMask = config_.masks[0].name;
        front.heavy.clear();
        front.heavyMask.clear();
        front.autoPin = false;
        front.extremeMode = false;
        front.pauseInBackground = false;
        front.pauseOthers = true;
        front.pauseMinimize = true;
        front.pauseLowerPriority = true;
        front.resumeOnFgExit = true;

        config_.profiles.push_back(game);
        config_.profiles.push_back(front);
        return true;
    }

    // A dummy is started as a child of the shell (the process that owns GetShellWindow), the
    // parent a game launched from the desktop has, never under this harness. The engine runs
    // inside this harness and treats the harness's descendants as itself (`selfFamily`: never a
    // pause target). Since T17 a process stays a descendant through a parent link
    // remembered while the chain was live, even after a launcher in between has exited, so the
    // old route (a "--detach" launcher that exits) made a dummy the harness's own whenever an
    // engine snapshot caught the launcher alive, and its automatic pause never came [M 2026-12-09
    // probe: with snapshots spinning during the launch, 6 of 6 games were remembered as the
    // harness's own and none paused in 4,000 ms with the front window held; 3 of 3 paused once
    // the links were cleared]. The check below fails setup if a dummy is ever the harness's own.
    ChildProcess* StartDummy(const std::wstring& executable, const std::wstring& arguments,
                             bool hasWindow) {
        DWORD shellPid = 0;
        const HWND shellWindow = GetShellWindow();
        if (shellWindow != nullptr) GetWindowThreadProcessId(shellWindow, &shellPid);
        HANDLE shell = shellPid == 0 ? nullptr : OpenProcess(PROCESS_CREATE_PROCESS, FALSE, shellPid);
        if (shell == nullptr) {
            dummySetupFailed_ = true;
            return nullptr;
        }
        std::unique_ptr<ChildProcess> child(new ChildProcess());
        // A "--stub" dummy stays pre-worker (one suspended thread), as the old launcher made it.
        const DWORD extraFlags = arguments == L"--stub" ? CREATE_SUSPENDED : 0;
        const bool spawned = child->SpawnUnder(executable, arguments, shell, extraFlags);
        CloseHandle(shell);
        if (!spawned) {
            dummySetupFailed_ = true;
            return nullptr;
        }
        const DWORD pid = child->Pid();
        cd::ProcessSnapshot snap;
        if (!snap.Take(nullptr, 100, 1, 0)) {
            child->Terminate();
            dummySetupFailed_ = true;
            return nullptr;
        }
        const std::vector<DWORD> own = snap.Descendants(GetCurrentProcessId());
        if (std::find(own.begin(), own.end(), pid) != own.end()) {
            child->Terminate();
            dummySetupFailed_ = true;
            return nullptr;
        }
        ChildProcess* result = child.get();
        children_.push_back(std::move(child));
        if (hasWindow) {
            PumpUntil(3000, [result]() {
                return result->Valid() && !cd::EnumGameWindows(result->Pid()).empty();
            });
        }
        return result;
    }

    HWND WindowFor(DWORD pid) const {
        const std::vector<cd::GameWindow> windows = cd::EnumGameWindows(pid);
        return windows.empty() ? nullptr : windows[0].hwnd;
    }

    bool ForegroundBelongsTo(DWORD pid) const {
        HWND foreground = GetForegroundWindow();
        if (foreground == nullptr) return false;
        DWORD foregroundPid = 0;
        GetWindowThreadProcessId(foreground, &foregroundPid);
        return foregroundPid == pid;
    }

    // "pid N (image.exe)" for the foreground window's process, for a detail line. No window title.
    std::string ForegroundOwner() const {
        HWND foreground = GetForegroundWindow();
        if (foreground == nullptr) return "no foreground window";
        DWORD foregroundPid = 0;
        GetWindowThreadProcessId(foreground, &foregroundPid);
        std::string name = "image unreadable";
        std::wstring path;
        if (QueryImagePath(foregroundPid, path)) {
            const size_t slash = path.find_last_of(L"\\/");
            const std::wstring base = path.substr(slash == std::wstring::npos ? 0 : slash + 1);
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, base.c_str(), static_cast<int>(base.size()),
                                                  nullptr, 0, nullptr, nullptr);
            if (bytes > 0) {
                name.assign(static_cast<size_t>(bytes), '\0');
                WideCharToMultiByte(CP_UTF8, 0, base.c_str(), static_cast<int>(base.size()), &name[0],
                                    bytes, nullptr, nullptr);
            }
        }
        return "pid " + std::to_string(foregroundPid) + " (" + name + ")";
    }

    // Whether one window kept the foreground across a wait, sampled on every pump: its longest
    // unbroken stretch, and its first loss (when, and to which process). Started right after the
    // window was brought forward, so the first stretch starts at once.
    struct ForegroundWatch {
        ULONGLONG start = 0;
        ULONGLONG stretchStart = 0;
        ULONGLONG longestMs = 0;
        ULONGLONG firstLossMs = 0;
        bool owning = true;
        bool lost = false;
        std::string lostTo;
    };

    static ForegroundWatch StartForegroundWatch() {
        ForegroundWatch watch;
        watch.start = GetTickCount64();
        watch.stretchStart = watch.start;
        return watch;
    }

    void SampleForeground(ForegroundWatch& watch, DWORD pid) const {
        const ULONGLONG now = GetTickCount64();
        if (ForegroundBelongsTo(pid)) {
            if (!watch.owning) {
                watch.owning = true;
                watch.stretchStart = now;
            }
            if (now - watch.stretchStart > watch.longestMs) watch.longestMs = now - watch.stretchStart;
            return;
        }
        // The stretch ends at the sample that sees it lost, so it is counted up to then: at most one
        // pump interval longer than the window held, where the last owning sample would count it up
        // to one interval short and turn a 2,000 ms hold into a skip.
        if (watch.owning && now - watch.stretchStart > watch.longestMs) {
            watch.longestMs = now - watch.stretchStart;
        }
        watch.owning = false;
        if (!watch.lost) {
            watch.lost = true;
            watch.firstLossMs = now - watch.start;
            watch.lostTo = ForegroundOwner();
        }
    }

    // Waits for an automatic pause while sampling who owns the foreground. Rule R2 pauses nothing
    // while a window the engine does not govern is in front, so a pause wait proves an engine
    // failure only once the front window has held the foreground `overdueMs` unbroken (pollMs 100,
    // pauseDelayMs 300). A wait with no such stretch is a skip. One more sample after the timeout
    // closes the stretch still running.
    // A pause after a loss is a skip too, as in S11: the samples cannot say whether it landed
    // while another window was in front, which R2 forbids, so it proves nothing either way (T17k,
    // Council round 14). A pass says the front window never lost the foreground.
    ScenarioResult WaitForAutoPause(DWORD frontPid, DWORD timeoutMs, ULONGLONG overdueMs,
                                    const std::function<bool()>& paused, const std::string& failure,
                                    const std::string& success) {
        ForegroundWatch watch = StartForegroundWatch();
        if (PumpUntil(timeoutMs, [&]() {
                SampleForeground(watch, frontPid);
                return paused();
            })) {
            if (watch.lost) {
                return SkipFg("paused, but the front window lost the foreground " +
                              std::to_string(watch.firstLossMs) + " ms into the wait, to " +
                              watch.lostTo + ", before the pause was seen");
            }
            return Pass(success + "; the front window kept the foreground (" +
                        std::to_string(GetTickCount64() - watch.start) + " ms)");
        }
        SampleForeground(watch, frontPid);
        const std::string losses = watch.lost ? "; first lost " + std::to_string(watch.firstLossMs) +
                                                    " ms into the wait, to " + watch.lostTo
                                              : std::string("; never lost");
        if (watch.longestMs < overdueMs) {
            return SkipFg("the front window never held the foreground " + std::to_string(overdueMs) +
                          " ms unbroken (longest " + std::to_string(watch.longestMs) + " ms)" + losses);
        }
        return Fail(failure + "; the front window held the foreground " + std::to_string(watch.longestMs) +
                    " ms unbroken" + losses);
    }

    bool SwitchToPid(DWORD pid, std::string& reason) {
        HWND window = WindowFor(pid);
        if (window == nullptr) {
            reason = "no visible or iconic titled window";
            return false;
        }
        // ASFW_ANY is what lets these switches land: granting only the target's pid made them
        // fail [M 2026-12-09: on 5b899b7, 8 SKIPPED-FG in each of 5 idle runs; ASFW_ANY on
        // 1fa818e, 11 of 11 in 5 idle runs; the Claude app in front in both]. The grant outlives
        // this harness until the next keyboard or mouse input, so a test run after Gate B must
        // tolerate a window that takes the foreground by itself (EnsureNotForeground in
        // tests\engine_pause_tests.inc). T17g's pid-only grant, reverted in T17h.
        AllowSetForegroundWindow(ASFW_ANY);
        SwitchToThisWindow(window, TRUE);
        SetForegroundWindow(window);
        if (PumpUntil(1000, [this, pid]() { return ForegroundBelongsTo(pid); })) return true;
        reason = "GetForegroundWindow did not resolve to the requested pid";
        return false;
    }

    bool IsPaused(DWORD pid, bool requireManual = false) const {
        if (engine_ == nullptr) return false;
        const EngineStatus status = engine_->GetStatus();
        for (size_t i = 0; i < status.pausedGames.size(); ++i) {
            if (status.pausedGames[i].pid == pid &&
                (!requireManual || status.pausedGames[i].manual)) return true;
        }
        return false;
    }

    bool HasPausableGame(DWORD pid, bool requireOnlyPid) const {
        if (engine_ == nullptr) return false;
        const EngineStatus status = engine_->GetStatus();
        for (size_t i = 0; i < status.pausableGames.size(); ++i) {
            if (status.pausableGames[i].profile != gameProfileName_) continue;
            if (requireOnlyPid && status.pausableGames[i].pid != pid) continue;
            return true;
        }
        return false;
    }

    bool IsIconic(DWORD pid) const {
        const std::vector<cd::GameWindow> windows = cd::EnumGameWindows(pid);
        if (windows.empty()) return false;
        for (size_t i = 0; i < windows.size(); ++i) {
            if (::IsIconic(windows[i].hwnd)) return true;
        }
        return false;
    }

    bool IsNotIconic(DWORD pid) const {
        const std::vector<cd::GameWindow> windows = cd::EnumGameWindows(pid);
        if (windows.empty()) return false;
        for (size_t i = 0; i < windows.size(); ++i) {
            if (::IsIconic(windows[i].hwnd)) return false;
        }
        return true;
    }

    bool JournalHas(DWORD pid, size_t expectedCount) const {
        bool readable = true;
        const std::vector<cd::SuspendRecord> records = cd::SuspendJournalRead(&readable);
        if (!readable) return false;
        size_t matches = 0;
        for (size_t i = 0; i < records.size(); ++i) {
            if (records[i].pid == pid) ++matches;
        }
        return matches == expectedCount;
    }

    bool JournalEmpty() const {
        bool readable = true;
        const std::vector<cd::SuspendRecord> records = cd::SuspendJournalRead(&readable);
        return readable && records.empty();
    }

    bool MostlySuspended(DWORD pid) const {
        return cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(pid));
    }

    bool StartEngineAndGame(ChildProcess*& game, bool startFront, ChildProcess** frontOut,
                            const wchar_t* gameArguments = L"--game 8 300") {
        if (!InstallChildEngine()) return false;
        game = StartDummy(gameExe_, gameArguments, true);
        if (game == nullptr || !game->Valid() || WindowFor(game->Pid()) == nullptr) return false;
        if (startFront) {
            ChildProcess* front = StartDummy(frontExe_, L"--front", true);
            if (front == nullptr || !front->Valid() || WindowFor(front->Pid()) == nullptr) return false;
            if (frontOut != nullptr) *frontOut = front;
        } else if (frontOut != nullptr) {
            *frontOut = nullptr;
        }
        return true;
    }

    ChildProcess* SpawnWithParent(const std::wstring& executable, const std::wstring& arguments,
                                  const ChildProcess* parent) {
        if (parent == nullptr || !parent->Valid()) return nullptr;
        HANDLE parentHandle = OpenProcess(PROCESS_CREATE_PROCESS, FALSE, parent->Pid());
        if (parentHandle == nullptr) return nullptr;
        std::unique_ptr<ChildProcess> child(new ChildProcess());
        const bool spawned = child->SpawnUnder(executable, arguments, parentHandle);
        CloseHandle(parentHandle);
        if (!spawned) return nullptr;
        ChildProcess* result = child.get();
        children_.push_back(std::move(child));
        return result;
    }

    // S11: a governed front window whose own parent - a launcher the game started - has exited.
    // Toolhelp then reports a parent pid that names no live process, so only a parent link the
    // engine remembered while the launcher was live joins the front window to the game. With the
    // front window up, the game must stay unpaused. Control: once the remembered links are cleared,
    // the same live processes must pause the game, or the hold proves nothing.
    ScenarioResult ScenarioOrphanedFront() {
        ChildProcess* game = nullptr;
        if (!StartEngineAndGame(game, false, nullptr)) return Fail("harness setup failed");
        ChildProcess* launcher = SpawnWithParent(otherExe_, L"--stub", game);
        if (launcher == nullptr) return Fail("harness setup failed: launcher under the game");
        PumpFor(400);
        ChildProcess* front = SpawnWithParent(frontExe_, L"--front", launcher);
        if (front == nullptr) return Fail("harness setup failed: front window under the launcher");
        if (!PumpUntil(3000, [this, front]() { return WindowFor(front->Pid()) != nullptr; })) {
            return Fail("harness setup failed: front window did not appear");
        }
        PumpFor(400);   // pollMs 100: several engine snapshots see game, launcher and front live
        const DWORD launcherPid = launcher->Pid();
        const DWORD gamePid = game->Pid();
        const DWORD frontPid = front->Pid();
        launcher->Terminate();
        ULONGLONG gameCreation = 0;
        {
            cd::ProcessSnapshot check;
            if (!check.Take(nullptr, 30, 1, 0)) return Fail("harness: process snapshot failed");
            const cd::ProcInfo* frontInfo = check.Find(frontPid);
            const cd::ProcInfo* gameInfo = check.Find(gamePid);
            if (frontInfo == nullptr || frontInfo->ppid != launcherPid ||
                check.Find(launcherPid) != nullptr || gameInfo == nullptr || gameInfo->creationTime == 0) {
                return Fail("harness: front's parent is not the exited launcher");
            }
            gameCreation = gameInfo->creationTime;
            const std::vector<DWORD> family = check.Descendants(gamePid);
            if (std::find(family.begin(), family.end(), frontPid) == family.end()) {
                return Fail("orphaned front: the game's Descendants do not contain the orphaned front");
            }
        }
        if (cd::ProcessDescent(frontPid, gamePid, gameCreation) != cd::Descent::Yes) {
            return Fail("orphaned front: the suspender's ancestry walk does not join it to the game");
        }
        std::string reason;
        if (!SwitchToPid(frontPid, reason)) return SkipFg(reason);
        // pollMs 100 and pauseDelayMs 300: S2 shows an automatic pause well inside this hold. The
        // front window must hold the foreground for all of it, or the hold proves nothing.
        ForegroundWatch hold = StartForegroundWatch();
        const bool pausedBehindFront = PumpUntil(2500, [&]() {
            SampleForeground(hold, frontPid);
            return IsPaused(gamePid) || MostlySuspended(gamePid);
        });
        // Any loss first: a hold the front window did not keep proves nothing either way, paused or not.
        SampleForeground(hold, frontPid);
        if (hold.lost) {
            return SkipFg("the front window lost the foreground " + std::to_string(hold.firstLossMs) +
                          " ms into the hold, to " + hold.lostTo +
                          (pausedBehindFront ? " (the game was paused)" : " (the game was not paused)"));
        }
        if (pausedBehindFront) {
            return Fail("orphaned front: the game was paused behind its own grandchild's window");
        }
        cd::ClearRememberedParentLinksForTests();
        if (cd::ProcessDescent(frontPid, gamePid, gameCreation) != cd::Descent::No) {
            return Fail("control: with the links cleared the ancestry walk still joins the front to the game");
        }
        const ULONGLONG controlStart = GetTickCount64();
        ForegroundWatch control = StartForegroundWatch();
        if (!PumpUntil(4000, [&]() {
                SampleForeground(control, frontPid);
                return IsPaused(gamePid);
            })) {
            if (control.lost) {
                return SkipFg("control: the front window lost the foreground " +
                              std::to_string(control.firstLossMs) + " ms into the wait, to " + control.lostTo);
            }
            return Fail("control: with the remembered links cleared the game was not paused");
        }
        const ULONGLONG controlMs = GetTickCount64() - controlStart;
        SampleForeground(control, frontPid);
        if (control.lost) {   // a pause the loss may have delayed: its time proves nothing
            return SkipFg("control: the front window lost the foreground " +
                          std::to_string(control.firstLossMs) + " ms into the wait, to " + control.lostTo +
                          " (paused after " + std::to_string(controlMs) + " ms)");
        }
        if (controlMs >= 2500ull) {
            return Fail("control: the pause took " + std::to_string(controlMs) +
                        " ms, as long as the hold, so the hold proves nothing");
        }
        return Pass("held 2500 ms unpaused behind the orphaned front; paused " +
                    std::to_string(controlMs) + " ms after the links were cleared");
    }

    ScenarioResult PrepareAutoPause(ChildProcess*& game, ChildProcess*& front,
                                    const wchar_t* gameArguments = L"--game 8 300") {
        if (!StartEngineAndGame(game, true, &front, gameArguments)) return Fail("harness setup failed");
        std::string reason;
        if (!SwitchToPid(front->Pid(), reason)) return SkipFg(reason);
        const DWORD gamePid = game->Pid();
        return WaitForAutoPause(front->Pid(), 4000, 2000, [this, gamePid]() { return IsPaused(gamePid); },
                                "engine not wired: pausedGames did not contain the game",
                                "auto pause established");
    }

    ScenarioResult ScenarioSelection() {
        if (!InstallChildEngine()) return Fail("harness setup failed");
        ChildProcess* stub = StartDummy(gameExe_, L"--stub", false);
        ChildProcess* game = StartDummy(gameExe_, L"--game 8 300", true);
        if (stub == nullptr || game == nullptr || !stub->Valid() || !game->Valid() ||
            WindowFor(game->Pid()) == nullptr) {
            return Fail(dummySetupFailed_ ? "harness setup failed"
                                         : "could not start dummy selection processes");
        }
        ChildProcess* other = StartDummy(otherExe_, L"--front", true);
        if (other == nullptr || !other->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start other dummy");
        }
        std::string reason;
        if (!SwitchToPid(other->Pid(), reason)) return SkipFg(reason);
        const DWORD gamePid = game->Pid();
        if (!PumpUntil(4000, [this, gamePid]() { return HasPausableGame(gamePid, true); })) {
            return Fail("engine not wired: pausableGames did not select the real game");
        }
        const EngineStatus status = engine_->GetStatus();
        for (size_t i = 0; i < status.pausableGames.size(); ++i) {
            if (status.pausableGames[i].pid == stub->Pid()) {
                return Fail("harness or selection bug: stub pid was offered");
            }
        }
        return Pass("pausableGames selected GAME pid");
    }

    // Council round 19, 2026-12-10: a game that exits must lose its tray Pause row. Before the
    // fix the cached target stayed live and the row stayed enabled for a closed game.
    ScenarioResult ScenarioRowGoneAfterExit() {
        if (!InstallChildEngine()) return Fail("harness setup failed");
        ChildProcess* game = StartDummy(gameExe_, L"--game 8 300", true);
        if (game == nullptr || !game->Valid() || WindowFor(game->Pid()) == nullptr) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start game dummy");
        }
        ChildProcess* other = StartDummy(otherExe_, L"--front", true);
        if (other == nullptr || !other->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start other dummy");
        }
        std::string reason;
        if (!SwitchToPid(other->Pid(), reason)) return SkipFg(reason);
        const DWORD gamePid = game->Pid();
        if (!PumpUntil(4000, [this, gamePid]() { return HasPausableGame(gamePid, true); })) {
            return Fail("engine not wired: pausableGames never listed the game");
        }
        game->Terminate();
        if (!PumpUntil(4000, [this, gamePid]() { return !HasPausableGame(gamePid, false); })) {
            return Fail("engine bug: a closed game kept its tray Pause row");
        }
        return Pass("tray row dropped after the game exited");
    }

    // Council round 19b, 2026-12-10: a second process of the same game that starts after the
    // engine's last tick and comes to the front must stop a tray pause of the first. Before the
    // fix the tray path checked only the processes the last tick had seen. When a tick runs
    // between the switch and the request the engine defers the request and pauses nothing, so
    // fixed code passes either way; the old code failed only when the request won that race.
    ScenarioResult ScenarioSiblingFrontBlocksToggle() {
        if (!InstallChildEngine()) return Fail("harness setup failed");
        Config quiet = config_;
        quiet.pauseDelayMs = 60000;   // the automatic rule stays out: only the tray can pause
        engine_->SetConfig(quiet);
        ChildProcess* game = StartDummy(gameExe_, L"--game 8 300", true);
        if (game == nullptr || !game->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start game dummy");
        }
        ChildProcess* other = StartDummy(otherExe_, L"--front", true);
        if (other == nullptr || !other->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start other dummy");
        }
        std::string reason;
        if (!SwitchToPid(other->Pid(), reason)) return SkipFg(reason);
        const DWORD gamePid = game->Pid();
        if (!PumpUntil(4000, [this, gamePid]() { return HasPausableGame(gamePid, true); })) {
            return Fail("engine not wired: pausableGames did not select the real game");
        }
        // Smaller, so the first copy stays the picked target (a window, then the most memory).
        ChildProcess* sibling = StartDummy(gameExe_, L"--game 1 16", true);
        if (sibling == nullptr || !sibling->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start second game dummy");
        }
        const DWORD siblingPid = sibling->Pid();
        if (!SwitchToPid(siblingPid, reason)) return SkipFg(reason);
        engine_->RequestPauseToggle(gameProfileName_);
        PumpFor(1000);
        if (IsPaused(gamePid) || MostlySuspended(gamePid)) {
            return Fail("engine bug: a tray pause froze the game while its second process was in front");
        }
        if (IsPaused(siblingPid) || MostlySuspended(siblingPid)) {
            return Fail("engine bug: the process in front was suspended");
        }
        return Pass("second process of the game in front: tray pause refused");
    }

    ScenarioResult ScenarioAutoPause() {
        ChildProcess* game = nullptr;
        ChildProcess* front = nullptr;
        ScenarioResult prepared = PrepareAutoPause(game, front);
        if (prepared.state != ScenarioResult::Pass) return prepared;

        const DWORD pid = game->Pid();
        if (!MostlySuspended(pid)) return Fail("suspender bug: game is not mostly suspended");
        if (!IsIconic(pid)) return Fail("suspender bug: game window was not minimized");
        if (cd::ReadPriorityClass(pid) != BELOW_NORMAL_PRIORITY_CLASS) {
            return Fail("suspender bug: priority is not BELOW_NORMAL");
        }
        ULONGLONG first = 0;
        ULONGLONG creation = 0;
        if (!ProcessTimes(pid, creation, first)) return Fail("could not read game CPU time");
        PumpFor(1000);
        ULONGLONG second = 0;
        if (!ProcessTimes(pid, creation, second)) return Fail("could not read game CPU time twice");
        if (second < first || second - first >= 15ull * 10000ull) {
            return Fail("suspender bug: suspended CPU time grew by 15 ms or more");
        }
        if (!JournalHas(pid, 1)) return Fail("suspender bug: suspended.journal lacks the game");
        return Pass("paused, minimized, BELOW_NORMAL, CPU stable, journaled");
    }

    ScenarioResult ScenarioForegroundResume() {
        ChildProcess* game = nullptr;
        ChildProcess* front = nullptr;
        ScenarioResult prepared = PrepareAutoPause(game, front);
        if (prepared.state != ScenarioResult::Pass) return prepared;

        std::string reason;
        LARGE_INTEGER frequency = {};
        LARGE_INTEGER start = {};
        LARGE_INTEGER finish = {};
        // Trace which resume path this run exercised: a minimized suspended window makes the
        // foreground NULL (measured 2026-12-05, tools\probe\fg-suspend-probe.ps1), which only the
        // engine's null-foreground episode can resolve.
        const bool iconicAtSwitch = IsIconic(game->Pid());
        bool sawNullForeground = false;
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&start);
        {
            HWND window = WindowFor(game->Pid());
            if (window == nullptr) return SkipFg("no visible or iconic titled window");
            AllowSetForegroundWindow(ASFW_ANY);  // as in SwitchToPid (T17h)
            SwitchToThisWindow(window, TRUE);
            SetForegroundWindow(window);
            const DWORD gamePid = game->Pid();
            if (!PumpUntil(1000, [this, gamePid, &sawNullForeground]() {
                    if (GetForegroundWindow() == nullptr) sawNullForeground = true;
                    return ForegroundBelongsTo(gamePid);
                })) {
                return SkipFg("GetForegroundWindow did not resolve to the requested pid");
            }
        }
        const bool resumed = PumpUntil(1500, [this, game]() { return !MostlySuspended(game->Pid()); });
        QueryPerformanceCounter(&finish);
        const double latency = frequency.QuadPart == 0
                                   ? 9999.0
                                   : (static_cast<double>(finish.QuadPart - start.QuadPart) * 1000.0 /
                                      static_cast<double>(frequency.QuadPart));
        const int latencyMs = static_cast<int>(latency + 0.5);
        if (!resumed) {
            char detail[128] = {};
            sprintf_s(detail, sizeof(detail), "engine not wired: resume timeout latency_ms=%d",
                      latencyMs);
            return Fail(detail);
        }
        // Each restore check is reported on its own; the window gets a short grace because the
        // game processes its queued activation only after it is resumed.
        const bool restored = PumpUntil(300, [this, game]() { return IsNotIconic(game->Pid()); });
        const DWORD priority = cd::ReadPriorityClass(game->Pid());
        const bool journalEmpty = JournalEmpty();
        if (latency >= 100.0 || !restored || priority != NORMAL_PRIORITY_CLASS || !journalEmpty) {
            char detail[200] = {};
            sprintf_s(detail, sizeof(detail),
                      "suspender bug: latency_ms=%d notIconic=%d priority=0x%lX journalEmpty=%d",
                      latencyMs, restored ? 1 : 0, static_cast<unsigned long>(priority),
                      journalEmpty ? 1 : 0);
            return Fail(detail);
        }
        char detail[128] = {};
        sprintf_s(detail, sizeof(detail), "latency_ms=%d iconicAtSwitch=%d sawNullForeground=%d",
                  latencyMs, iconicAtSwitch ? 1 : 0, sawNullForeground ? 1 : 0);
        return Pass(detail);
    }

    // S14: the same switch as S3, to a game whose window thread needs 1,500 ms awake before it
    // takes messages, as a large game does after a long pause. Windows reports no foreground
    // window until then, so one switch must be enough: the game stays awake until it is in front.
    // With the fixed 600 ms limit it was suspended again first and never got there (PBZ,
    // 2026-12-11).
    ScenarioResult ScenarioSlowWakeSwitch() {
        ChildProcess* game = nullptr;
        ChildProcess* front = nullptr;
        ScenarioResult prepared = PrepareAutoPause(game, front, L"--game 8 300 1500");
        if (prepared.state != ScenarioResult::Pass) return prepared;
        // The dummy knows it was suspended by a gap of more than 400 ms.
        PumpUntil(800, []() { return false; });

        const DWORD pid = game->Pid();
        HWND window = WindowFor(pid);
        if (window == nullptr) return SkipFg("no visible or iconic titled window");
        AllowSetForegroundWindow(ASFW_ANY);  // as in SwitchToPid (T17h)
        SwitchToThisWindow(window, TRUE);
        SetForegroundWindow(window);

        const ULONGLONG start = GetTickCount64();
        ULONGLONG last = start;
        ULONGLONG nullMs = 0;
        ULONGLONG wokeMs = 0;
        ULONGLONG pausedAgainMs = 0;
        std::string other;
        const bool landed = PumpUntil(6000, [&]() {
            const ULONGLONG now = GetTickCount64();
            const HWND foreground = GetForegroundWindow();
            if (foreground == nullptr) nullMs += now - last;
            last = now;
            const bool paused = IsPaused(pid);
            if (!paused && wokeMs == 0) wokeMs = now - start + 1;
            if (paused && wokeMs != 0 && pausedAgainMs == 0) pausedAgainMs = now - start;
            if (ForegroundBelongsTo(pid)) return true;
            if (foreground != nullptr && !ForegroundBelongsTo(front->Pid()) && other.empty()) {
                other = ForegroundOwner();
            }
            return pausedAgainMs != 0;
        });
        const std::string trace = "woke_ms=" + std::to_string(wokeMs) + " null_ms=" +
                                  std::to_string(nullMs) + " wait_ms=" +
                                  std::to_string(GetTickCount64() - start);
        if (pausedAgainMs != 0) {
            return Fail("the game was suspended again " + std::to_string(pausedAgainMs) +
                        " ms into the switch, before it was in front; " + trace);
        }
        if (!landed) {
            if (!other.empty()) return SkipFg("another window took the foreground: " + other);
            return Fail("the game never came to the front; " + trace);
        }
        if (GetTickCount64() - start < 1000 || nullMs < 600) {
            return Fail("no slow switch through a NULL foreground, so this proves nothing; " + trace);
        }
        if (PumpUntil(1000, [this, pid]() { return IsPaused(pid); })) {
            if (!ForegroundBelongsTo(pid)) return SkipFg("the game lost the foreground");
            return Fail("the game was suspended while in front; " + trace);
        }
        return Pass("one switch to a slow game: awake until it was in front; " + trace);
    }

    ScenarioResult ScenarioManualToggle() {
        if (!InstallChildEngine()) return Fail("harness setup failed");
        ChildProcess* game = StartDummy(gameExe_, L"--game 8 300", true);
        if (game == nullptr || !game->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start game dummy");
        }
        std::string reason;
        ChildProcess* other = StartDummy(otherExe_, L"--front", true);
        if (other == nullptr || !other->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start other dummy");
        }
        if (!SwitchToPid(other->Pid(), reason)) return SkipFg(reason);

        if (!PumpUntil(4000, [this, game]() { return HasPausableGame(game->Pid(), true); })) {
            return Fail("engine not wired: pausableGames did not select the real game");
        }
        engine_->RequestPauseToggle(gameProfileName_);
        if (!PumpUntil(4000, [this, game]() { return IsPaused(game->Pid(), true); })) {
            return Fail("engine not wired: manual pause did not appear");
        }
        engine_->RequestPauseToggle(gameProfileName_);
        if (!PumpUntil(1800, [this, game]() {
                return !IsPaused(game->Pid()) && !MostlySuspended(game->Pid());
            })) {
            return Fail("engine not wired: manual resume did not appear");
        }
        if (!IsNotIconic(game->Pid())) return Fail("suspender bug: manual resume did not restore window");
        if (!SwitchToPid(other->Pid(), reason)) return SkipFg(reason);

        ChildProcess* front = StartDummy(frontExe_, L"--front", true);
        if (front == nullptr || !front->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start front dummy");
        }
        if (!SwitchToPid(front->Pid(), reason)) return SkipFg(reason);
        PumpFor(900);
        if (MostlySuspended(game->Pid())) return Fail("policy bug: manual hold re-paused the game");

        if (!SwitchToPid(game->Pid(), reason)) return SkipFg(reason);
        // A user who returns to the game stays there; the engine samples the foreground once per
        // tick (pollMs 100 here), so a 1 ms visit is not a return. Dwell four ticks.
        PumpFor(400);
        if (!SwitchToPid(front->Pid(), reason)) return SkipFg(reason);
        const DWORD gamePid = game->Pid();
        return WaitForAutoPause(front->Pid(), 4000, 2000, [this, gamePid]() { return IsPaused(gamePid); },
                                "engine not wired: automatic rule did not re-arm",
                                "manual pause/resume and manual hold sequence");
    }

    ScenarioResult ScenarioOtherGameExit() {
        ChildProcess* game = nullptr;
        ChildProcess* front = nullptr;
        ScenarioResult prepared = PrepareAutoPause(game, front);
        if (prepared.state != ScenarioResult::Pass) return prepared;
        HWND frontWindow = WindowFor(front->Pid());
        if (frontWindow == nullptr) return SkipFg("front window disappeared before close");
        PostMessageW(frontWindow, WM_CLOSE, 0, 0);
        if (!PumpUntil(1000, [front]() { return !front->Running(); })) {
            return Fail("dummy front did not close");
        }
        if (!PumpUntil(1500, [this, game]() { return !MostlySuspended(game->Pid()); })) {
            return Fail("engine not wired: foreground-game exit did not resume");
        }
        if (!IsIconic(game->Pid())) return Fail("policy bug: foreground-game exit restored the window");
        return Pass("resumed on front exit and stayed iconic");
    }

    ScenarioResult ScenarioEnginePause() {
        ChildProcess* game = nullptr;
        ChildProcess* front = nullptr;
        ScenarioResult prepared = PrepareAutoPause(game, front);
        if (prepared.state != ScenarioResult::Pass) return prepared;
        engine_->SetPaused(true);
        if (!PumpUntil(1500, [this, game]() { return !MostlySuspended(game->Pid()); })) {
            return Fail("engine not wired: SetPaused(true) did not resume");
        }
        PumpFor(900);
        if (MostlySuspended(game->Pid())) return Fail("engine pause bug: game re-paused while engine paused");
        engine_->SetPaused(false);
        return Pass("SetPaused resumed and held automatic rule off");
    }

    ScenarioResult ScenarioShutdown() {
        ChildProcess* game = nullptr;
        ChildProcess* front = nullptr;
        ScenarioResult prepared = PrepareAutoPause(game, front);
        if (prepared.state != ScenarioResult::Pass) return prepared;
        engine_->Stop();
        engine_.reset();
        if (MostlySuspended(game->Pid())) return Fail("engine not wired: Stop left game suspended");
        if (!IsIconic(game->Pid())) return Fail("policy bug: shutdown restored the window");
        if (!JournalEmpty()) return Fail("suspender bug: shutdown left a journal record");
        return Pass("Stop resumed the game and left it iconic");
    }

    ScenarioResult ScenarioCrashRecovery() {
        ChildProcess crash;
        const std::wstring self = CurrentExecutable();
        if (self.empty()) return Fail("could not locate harness executable");
        std::wstring arguments = L"--crash-child " + QuoteArg(root_);
        if (!crash.Spawn(self, arguments)) return Fail("could not spawn crash child");
        if (!PumpUntil(10000, [&crash]() { return !crash.Running(); })) {
            crash.Terminate();
            return Fail("crash child did not terminate");
        }
        DWORD crashExit = 0;
        if (crash.ExitCode(crashExit) && crashExit == 6) {
            return SkipFg("crash child: GetForegroundWindow did not resolve to the requested pid");
        }
        std::string pidText;
        DWORD gamePid = 0;
        if (!ReadTextFile(crashPidFile_, pidText) || !ParsePid(pidText, gamePid)) {
            return Fail("crash child did not publish its dummy pid");
        }
        std::wstring gamePath;
        if (!QueryImagePath(gamePid, gamePath) || !SamePath(gamePath, gameExe_)) {
            return Fail("crash child pid was not the owned dummy game");
        }
        std::unique_ptr<ChildProcess> adopted(new ChildProcess());
        if (!adopted->Adopt(gamePid, gameExe_)) return Fail("could not adopt crash dummy");
        children_.push_back(std::move(adopted));
        if (!MostlySuspended(gamePid)) {
            return Fail("engine not wired: crash child toggle did not suspend the game");
        }
        if (!JournalHas(gamePid, 1)) return Fail("suspender bug: crash journal record missing");
        const int recovered = cd::RecoverSuspendedFromJournal();
        if (recovered != 1 || MostlySuspended(gamePid) || !JournalEmpty()) {
            return Fail("suspender bug: journal recovery result or state was wrong");
        }
        return Pass("recovered one suspended dummy from the shared journal");
    }

    ScenarioResult ScenarioStubOnly() {
        if (!InstallChildEngine()) return Fail("harness setup failed");
        ChildProcess* stub = StartDummy(gameExe_, L"--stub", false);
        if (stub == nullptr || !stub->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed" : "could not start stub dummy");
        }
        engine_->RequestPauseToggle(gameProfileName_);
        if (!PumpUntil(4000, [this]() {
                const EngineStatus status = engine_->GetStatus();
                for (size_t i = 0; i < status.pausableGames.size(); ++i) {
                    if (status.pausableGames[i].profile == gameProfileName_) {
                        return status.pausableGames[i].pid == 0;
                    }
                }
                return false;
            })) {
            return Fail("engine not wired: stub-only pausableGames row was not safe");
        }
        const EngineStatus status = engine_->GetStatus();
        bool found = false;
        for (size_t i = 0; i < status.pausableGames.size(); ++i) {
            if (status.pausableGames[i].profile == gameProfileName_) {
                found = true;
                if (status.pausableGames[i].pid != 0) {
                    return Fail("policy bug: stub-only profile exposed a nonzero pid");
                }
            }
        }
        if (!found) return Fail("engine not wired: stub-only pausableGames row missing");
        if (!JournalEmpty()) return Fail("suspender bug: stub-only toggle wrote a journal");
        return Pass("stub-only profile has pid 0 and no suspension");
    }

    ScenarioResult ScenarioFrontPauseOthersToggle() {
        if (!InstallChildEngine()) return Fail("harness setup failed");
        ChildProcess* game = StartDummy(gameExe_, L"--game 8 300", true);
        ChildProcess* front = StartDummy(frontExe_, L"--front", true);
        if (game == nullptr || front == nullptr || !game->Valid() || !front->Valid()) {
            return Fail(dummySetupFailed_ ? "harness setup failed"
                                         : "could not start toggle dummies");
        }
        std::string reason;
        if (!SwitchToPid(front->Pid(), reason)) return SkipFg(reason);

        config_.profiles[1].pauseOthers = false;
        engine_->SetConfig(config_);
        PumpFor(3 * config_.pauseDelayMs + 500);
        if (MostlySuspended(game->Pid())) {
            return Fail("policy bug: front without pause-other-games still paused the game");
        }

        config_.profiles[1].pauseOthers = true;
        engine_->SetConfig(config_);
        // The front window already held the foreground 3 x pauseDelayMs + 500 ms above, so once
        // pause-other-games is on the pause is overdue after pauseDelayMs + 1000 ms unbroken.
        const DWORD gamePid = game->Pid();
        ScenarioResult enabled = WaitForAutoPause(
            front->Pid(), config_.pauseDelayMs + 1500, config_.pauseDelayMs + 1000,
            [this, gamePid]() { return MostlySuspended(gamePid); },
            "engine not wired: enabling pause-other-games did not pause the game", "enabled");
        if (enabled.state != ScenarioResult::Pass) return enabled;

        config_.profiles[1].pauseOthers = false;
        engine_->SetConfig(config_);
        if (!PumpUntil(1500, [this, game]() {
                return !MostlySuspended(game->Pid()) && JournalEmpty();
            })) {
            return Fail("engine not wired: disabling pause-other-games did not resume the game");
        }
        return Pass("front permission off/on/off gates automatic pause and resume");
    }

    std::wstring CurrentExecutable() const {
        wchar_t buffer[32768] = {};
        const DWORD length = GetModuleFileNameW(nullptr, buffer,
                                                static_cast<DWORD>(sizeof(buffer) /
                                                                   sizeof(buffer[0])));
        return length == 0 ? std::wstring() : std::wstring(buffer, length);
    }
};

void PrintScenario(int number, const ScenarioResult& result) {
    const char* state = result.state == ScenarioResult::Pass
                            ? "PASS"
                            : (result.state == ScenarioResult::Skipped ? "SKIPPED" : "FAIL");
    printf("BGP_S%d=%s %s\n", number, state,
           result.detail.empty() ? "no detail" : result.detail.c_str());
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const bool crashChild = argc >= 3 && _wcsicmp(argv[1], L"--crash-child") == 0;
    std::wstring root;
    if (crashChild) {
        root = argv[2];
        if (!DirectoryExists(root)) return 2;
    } else {
        if (argc != 2 || !MakeFreshTempDirectory(root)) return 2;
    }

    const std::wstring appliedJournal = JoinPath(root, L"applied.journal");
    const std::wstring suspendedJournal = JoinPath(root, L"suspended.journal");
    cd::JournalSetPathForTests(appliedJournal);
    cd::SuspendJournalSetPathForTests(suspendedJournal);

    GateHarness harness(root, crashChild ? JoinPath(root, L"bgpause_dummy.exe") : argv[1]);
    if (crashChild) return harness.RunCrashChild();

    if (!SetConsoleCtrlHandler(&ConsoleHandler, TRUE)) {
        harness.Cleanup();
        return 2;
    }
    if (!harness.InstallDummyCopies()) {
        harness.Cleanup();
        return 2;
    }
    cd::StartForegroundTracking();

    int passCount = 0;
    int failCount = 0;
    int skippedCount = 0;
    for (int scenario = 1; scenario <= 14; ++scenario) {
        ScenarioResult result;
        try {
            result = harness.RunScenario(scenario);
        } catch (...) {
            result = Fail("harness exception");
        }
        PrintScenario(scenario, result);
        if (result.state == ScenarioResult::Pass) {
            ++passCount;
        } else if (result.state == ScenarioResult::Skipped) {
            ++skippedCount;
        } else {
            ++failCount;
        }
        if (StopRequested()) {
            for (int remaining = scenario + 1; remaining <= 14; ++remaining) {
                ScenarioResult skipped;
                skipped.state = ScenarioResult::Skipped;
                skipped.detail = "stopped by Ctrl+C";
                PrintScenario(remaining, skipped);
                ++skippedCount;
            }
            break;
        }
    }

    cd::StopForegroundTracking();
    harness.Cleanup();
    SetConsoleCtrlHandler(&ConsoleHandler, FALSE);
    printf("BGPAUSE GATE B: PASS=%d FAIL=%d SKIPPED=%d\n", passCount, failCount,
           skippedCount);
    // 0: every scenario passed. 1: a FAIL. 3: no FAIL but a SKIP, which proves nothing, so a script
    // that reads only the exit code never takes it for a pass. 2: the harness could not set up.
    if (failCount > 0) return 1;
    return skippedCount > 0 ? 3 : 0;
}
