// Game Optimizer - unit tests for suspender.h. Included by tests\test_main.cpp just before main();
// uses the real filesystem and child processes, never mocks. Every child is owned by TestChild,
// so a failed CHECK cannot leak a process or a handle into the next case.
#include "suspender.h"
#include "util.h"

#include <cwchar>
#include <tlhelp32.h>
#include <utility>

void Test_BS12_UnverifiedResumeChecksImageName();
void Test_BS14_OpenFailureMapping();
void Test_BS15_ForceExtraResumeFailureAfterFirstSuccess();
void Test_BS16_DescendantCreatedAfterSnapshotOwnsForeground();
void Test_BS17_UnknownDescendantAnswerFailsClosed();
void Test_BS18_WalkAncestryThreeWay();
void Test_BS19_EnumerationErrorIsUnknown();
void Test_BS20_RecheckAfterSuspend();
void Test_BS21_NullWindowUsesLiveWindowAndCache();
void Test_BS22_FailedCompensatingResumeLeavesPaused();
void Test_BS23_RememberedParentLinks();
void Test_BS24_OrphanedGrandchildKeepsGameInFront();
void Test_BS25_TakeReadsIdentityAndFailsClosed();
void Test_BS26_MinimizeSettlesBeforeSuspension();
void Test_BS27_WindowOpenedWhileMinimizing();
void Test_BS28_WindowOpenedRightBeforeSuspend();
void Test_T9_DescendantForegroundOwners();
void Test_T9b_SiblingRootForegroundOwners();

namespace suspender_test_detail {

struct TestChild {
    PROCESS_INFORMATION pi;

    TestChild() : pi() {}
    ~TestChild() {
        if (pi.hProcess != nullptr) {
            ::TerminateProcess(pi.hProcess, 0);
            ::WaitForSingleObject(pi.hProcess, 2000);
            ::CloseHandle(pi.hProcess);
            pi.hProcess = nullptr;
        }
        if (pi.hThread != nullptr) {
            ::CloseHandle(pi.hThread);
            pi.hThread = nullptr;
        }
    }

    bool Launch(const std::wstring& args, bool suspended) {
        std::wstring command = L"C:\\Windows\\System32\\cmd.exe ";
        command += args;
        std::vector<wchar_t> mutableCommand(command.begin(), command.end());
        mutableCommand.push_back(L'\0');

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        const DWORD flags = CREATE_NO_WINDOW | (suspended ? CREATE_SUSPENDED : 0u);
        return ::CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE, flags,
                                nullptr, nullptr, &si, &pi) != FALSE;
    }
};

struct OwnedProcess {
    HANDLE handle = nullptr;

    ~OwnedProcess() {
        if (handle != nullptr) {
            ::TerminateProcess(handle, 0);
            ::WaitForSingleObject(handle, 2000);
            ::CloseHandle(handle);
            handle = nullptr;
        }
    }

    bool Attach(DWORD pid) {
        handle = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        return handle != nullptr;
    }
};

std::wstring FreshPath() {
    wchar_t temp[MAX_PATH] = {};
    DWORD n = ::GetTempPathW(_countof(temp), temp);
    if (n == 0 || n >= _countof(temp)) return std::wstring();

    wchar_t file[MAX_PATH] = {};
    if (::GetTempFileNameW(temp, L"GOJ", 0, file) != 0) {
        ::DeleteFileW(file);
        return std::wstring(file);
    }
    std::wstring fallback(temp, n);
    fallback += L"gameoptimizer-suspended-";
    fallback += std::to_wstring(static_cast<unsigned long>(::GetCurrentProcessId()));
    fallback += L"-";
    fallback += std::to_wstring(static_cast<unsigned long>(::GetTickCount()));
    fallback += L".journal";
    ::DeleteFileW(fallback.c_str());
    return fallback;
}

struct JournalScope {
    std::wstring path;

    JournalScope() : path(FreshPath()) {
        cd::SuspendJournalSetPathForTests(path);
    }
    ~JournalScope() {
        cd::SuspendJournalSetPathForTests(L"");
        if (!path.empty()) {
            ::DeleteFileW(path.c_str());
            ::RemoveDirectoryW(path.c_str());
        }
    }
};

cd::SuspendRecord Record(DWORD pid, ULONGLONG creation, DWORD priority, bool lowered,
                         bool minimized, const wchar_t* exe, const wchar_t* profile) {
    cd::SuspendRecord r;
    r.pid = pid;
    r.creationTime = creation;
    r.originalPriority = priority;
    r.priorityLowered = lowered;
    r.minimizedByUs = minimized;
    r.exeName = exe;
    r.profile = profile;
    return r;
}

bool SameRecord(const cd::SuspendRecord& a, const cd::SuspendRecord& b) {
    return a.pid == b.pid && a.creationTime == b.creationTime &&
           a.originalPriority == b.originalPriority &&
           a.priorityLowered == b.priorityLowered && a.minimizedByUs == b.minimizedByUs &&
           a.exeName == b.exeName && a.profile == b.profile;
}

bool CreationTime(HANDLE process, ULONGLONG& out) {
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!::GetProcessTimes(process, &created, &exited, &kernel, &user)) return false;
    out = (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) |
          static_cast<ULONGLONG>(created.dwLowDateTime);
    return out != 0;
}

struct MinimizeTestWindowState {
    HANDLE restored;
    bool sawMinimize = false;
    bool openSecond = false;   // BS27: open one more window when the first goes down
};

LRESULT CALLBACK MinimizeTestWindowProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                            reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    } else if (message == WM_SIZE) {
        auto* state = reinterpret_cast<MinimizeTestWindowState*>(
            ::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (state != nullptr) {
            if (wp == SIZE_MINIMIZED) {
                state->sawMinimize = true;
                if (state->openSecond) {
                    state->openSecond = false;
                    ::SendMessageW(hwnd, WM_APP, 0, 0);
                }
            }
            else if (state->sawMinimize) ::SetEvent(state->restored);
        }
    }
    if (message == WM_APP) {   // open one more window
        ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"GOMinimizeTestWindow",
            L"Game Optimizer second test window", WS_POPUP | WS_VISIBLE, -30000, -30000,
            40, 40, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        return 0;
    }
    return ::DefWindowProcW(hwnd, message, wp, lp);
}

// BS28: the game opens a window after the last look at its windows, right before the suspend.
DWORD g_lateWindowPid = 0;
void OpenLateWindow() {
    const std::vector<cd::GameWindow> windows = cd::EnumGameWindows(g_lateWindowPid);
    if (!windows.empty()) ::PostMessageW(windows.front().hwnd, WM_APP, 0, 0);
    const ULONGLONG until = ::GetTickCount64() + 2000;
    while (cd::EnumGameWindows(g_lateWindowPid).size() < 2 && ::GetTickCount64() < until) ::Sleep(5);
}

int RunMinimizeTestWindow(const wchar_t* timerName) {
    const std::wstring restoredName = std::wstring(timerName) + L"-restored";
    const HANDLE restored = ::CreateEventW(nullptr, TRUE, FALSE, restoredName.c_str());
    if (restored == nullptr) return 1;
    const HANDLE timer = ::OpenWaitableTimerW(SYNCHRONIZE, FALSE, timerName);
    if (timer == nullptr) {
        ::CloseHandle(restored);
        return 1;
    }
    MinimizeTestWindowState state{restored};
    state.openSecond = std::wcsstr(timerName, L"-second") != nullptr;
    WNDCLASSW windowClass = {};
    windowClass.hInstance = ::GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"GOMinimizeTestWindow";
    windowClass.lpfnWndProc = MinimizeTestWindowProc;
    // Visible to EnumGameWindows but off-screen and non-activating. The parent controls
    // when this UI thread starts processing the queued minimize request.
    const HWND window = ::RegisterClassW(&windowClass) == 0 ? nullptr :
        ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, windowClass.lpszClassName,
            L"Game Optimizer minimize test", WS_POPUP | WS_VISIBLE, -30000, -30000, 40, 40,
            nullptr, nullptr, windowClass.hInstance, &state);
    const DWORD start = window == nullptr ? WAIT_FAILED : ::WaitForSingleObject(timer, 5000);
    ::CloseHandle(timer);
    if (start == WAIT_OBJECT_0) {
        MSG message = {};
        while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
            ::DispatchMessageW(&message);
        }
    }
    if (window != nullptr) ::DestroyWindow(window);
    ::CloseHandle(restored);
    return start == WAIT_OBJECT_0 ? 0 : 1;
}

DWORD& BeforeSuspendForegroundPidSlot() {
    static DWORD pid = 0;
    return pid;
}

void SetBeforeSuspendForeground() {
    cd::SetLiveForegroundPidForTests(BeforeSuspendForegroundPidSlot());
}

void SetSnapshotFailBeforeSuspend() {
    cd::SetProcessSnapshotFailForTests(true);
}

size_t CountOccurrences(const std::wstring& text, const std::wstring& needle) {
    size_t count = 0;
    if (needle.empty()) return 0;
    for (size_t at = text.find(needle); at != std::wstring::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

// How many times `needle` was written to the shared log between two reads of it. LogLine
// (src\util.cpp) truncates the file to zero (CREATE_ALWAYS) before appending once it passes
// kMaxLogBytes, so when the second read is shorter than the first the file holds only lines
// written after the first read, and every match in it is new. Otherwise the file only grew.
int LogLineDelta(const std::wstring& before, const std::wstring& after,
                 const std::wstring& needle) {
    const size_t now = CountOccurrences(after, needle);
    if (after.size() < before.size()) return static_cast<int>(now);
    return static_cast<int>(now) - static_cast<int>(CountOccurrences(before, needle));
}

bool FindPingChild(DWORD parentPid, DWORD& childPid) {
    childPid = 0;
    HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (::Process32FirstW(snapshot, &entry) == FALSE) {
        ::CloseHandle(snapshot);
        return false;
    }
    do {
        if (entry.th32ParentProcessID == parentPid &&
            ::_wcsicmp(entry.szExeFile, L"PING.EXE") == 0) {
            childPid = entry.th32ProcessID;
            ::CloseHandle(snapshot);
            return true;
        }
    } while (::Process32NextW(snapshot, &entry) != FALSE);
    ::CloseHandle(snapshot);
    return false;
}

std::vector<cd::SuspendRecord> ReadJournal() {
    bool readable = false;
    std::vector<cd::SuspendRecord> records = cd::SuspendJournalRead(&readable);
    CHECK(readable);
    return records;
}

void AddAndCheck(const cd::SuspendRecord& r) {
    CHECK(cd::SuspendJournalAdd(r));
    std::vector<cd::SuspendRecord> records = ReadJournal();
    CHECK_EQ(static_cast<int>(records.size()), 1);
    if (records.size() == 1) CHECK(SameRecord(records[0], r));
}

}  // namespace suspender_test_detail

using suspender_test_detail::AddAndCheck;
using suspender_test_detail::ReadJournal;

void Test_BS1_SuspendJournalSerializeParseRoundTrip() {
    Case("BS1 suspend journal serialize/parse round trip and exact format");

    const cd::SuspendRecord first = suspender_test_detail::Record(
        42, 1234567890123ull, 0x20, false, true, L"one\tname\rline\n.exe", L"profile\tA\rB\nC");
    const cd::SuspendRecord second = suspender_test_detail::Record(
        43, 9876543210987ull, 0x4000, true, false, L"second.exe", L"Second");
    std::vector<cd::SuspendRecord> source;
    source.push_back(first);
    source.push_back(second);

    const std::wstring exact = cd::SerializeSuspendJournal(std::vector<cd::SuspendRecord>(1, first));
    CHECK_EQ(exact, L"S1\t42\t1234567890123\t20\t0\t1\tone name line .exe\tprofile A B C\r\n");

    const std::vector<cd::SuspendRecord> parsed = cd::ParseSuspendJournal(
        cd::SerializeSuspendJournal(source));
    CHECK_EQ(static_cast<int>(parsed.size()), 2);
    if (parsed.size() == 2) {
        const cd::SuspendRecord sanitized = suspender_test_detail::Record(
            first.pid, first.creationTime, first.originalPriority, first.priorityLowered,
            first.minimizedByUs, L"one name line .exe", L"profile A B C");
        CHECK(suspender_test_detail::SameRecord(parsed[0], sanitized));
        CHECK(suspender_test_detail::SameRecord(parsed[1], second));
    }
}

void Test_BS2_SuspendJournalParserDropsMalformedLines() {
    Case("BS2 suspend journal parser drops malformed lines and keeps valid trailing lines");
    const std::wstring text =
        L"wrong\t1\t1\t20\t0\t0\tx\ty\r\n"
        L"S1\t0\t1\t20\t0\t0\tx\ty\n"
        L"S1\t1\t0\t20\t0\t0\tx\ty\n"
        L"S1\t2\t2\tnothex\t0\t0\tx\ty\n"
        L"S1\tno\t2\t20\t0\t0\tx\ty\n"
        L"S1\t3\t3\t20\t0\t0\tx\ty\textra\n"
        L"S1\t4\t4\t20\t2\t0\tx\ty\n"
        L"S1\t5\t5\t20\t0\t0\tx\n"
        L"\n"
        L"S1\t6\t6\t20\t1\t0\tvalid-crlf\tprofile\r\n"
        L"S1\t7\t7\t4000\t0\t1\tvalid-lf\tprofile";

    const std::vector<cd::SuspendRecord> parsed = cd::ParseSuspendJournal(text);
    CHECK_EQ(static_cast<int>(parsed.size()), 2);
    if (parsed.size() == 2) {
        CHECK_EQ(parsed[0].pid, 6ul);
        CHECK_EQ(parsed[1].pid, 7ul);
        CHECK_EQ(parsed[1].originalPriority, 0x4000ul);
        CHECK(parsed[1].minimizedByUs);
    }
}

void Test_BS3_SuspendJournalFileSemantics() {
    suspender_test_detail::JournalScope journal;
    Case("BS3 suspend journal add replace remove and unreadable failures");

    const cd::SuspendRecord first = suspender_test_detail::Record(
        101, 11, 0x20, true, false, L"first.exe", L"first");
    const cd::SuspendRecord replacement = suspender_test_detail::Record(
        101, 11, 0x4000, false, true, L"replacement.exe", L"replacement");
    const cd::SuspendRecord samePidDifferentTime = suspender_test_detail::Record(
        101, 12, 0x20, false, false, L"second-instance.exe", L"second");

    AddAndCheck(first);
    CHECK(cd::SuspendJournalAdd(replacement));
    CHECK(cd::SuspendJournalAdd(samePidDifferentTime));
    std::vector<cd::SuspendRecord> records = ReadJournal();
    CHECK_EQ(static_cast<int>(records.size()), 2);
    if (records.size() == 2) {
        CHECK(suspender_test_detail::SameRecord(records[0], replacement));
        CHECK(suspender_test_detail::SameRecord(records[1], samePidDifferentTime));
    }

    CHECK(cd::SuspendJournalRemove(999, 999));
    CHECK(cd::SuspendJournalRemove(101, 11));
    records = ReadJournal();
    CHECK_EQ(static_cast<int>(records.size()), 1);
    if (records.size() == 1) CHECK(suspender_test_detail::SameRecord(records[0], samePidDifferentTime));

    ::DeleteFileW(journal.path.c_str());
    ::CreateDirectoryW(journal.path.c_str(), nullptr);
    const cd::SuspendRecord directoryRecord = suspender_test_detail::Record(
        202, 22, 0x20, false, false, L"directory.exe", L"directory");
    CHECK(!cd::SuspendJournalAdd(directoryRecord));
    bool readable = true;
    CHECK(cd::SuspendJournalRead(&readable).empty());
    CHECK(!readable);
    CHECK(!cd::SuspendJournalRemove(101, 12));
    ::RemoveDirectoryW(journal.path.c_str());

    const std::wstring missingParent = journal.path + L"-missing\\suspended.journal";
    cd::SuspendJournalSetPathForTests(missingParent);
    CHECK(!cd::SuspendJournalAdd(directoryRecord));
    cd::SuspendJournalSetPathForTests(journal.path);
}

void Test_BS4_SuspendPureHelpers() {
    Case("BS4 suspend pure helpers cover thresholds and names");
    CHECK(!cd::ThreadsMostlySuspended(cd::ThreadSuspendState()));

    cd::ThreadSuspendState state;
    state.ok = true;
    state.threads = 0;
    CHECK(!cd::ThreadsMostlySuspended(state));
    state.threads = 2;
    state.suspendedThreads = 1;
    CHECK(!cd::ThreadsMostlySuspended(state));
    state.threads = 3;
    state.suspendedThreads = 2;
    CHECK(cd::ThreadsMostlySuspended(state));
    state.threads = 3;
    state.suspendedThreads = 3;
    CHECK(cd::ThreadsMostlySuspended(state));

    CHECK_EQ(std::wstring(cd::PriorityClassName(0)), L"Unknown");
    CHECK_EQ(std::wstring(cd::PriorityClassName(0x12345)), L"Unknown");
    CHECK_EQ(std::wstring(cd::PriorityClassName(IDLE_PRIORITY_CLASS)), L"Idle");
    CHECK_EQ(std::wstring(cd::PriorityClassName(BELOW_NORMAL_PRIORITY_CLASS)), L"Below normal");
    CHECK_EQ(std::wstring(cd::PriorityClassName(NORMAL_PRIORITY_CLASS)), L"Normal");
    CHECK_EQ(std::wstring(cd::PriorityClassName(ABOVE_NORMAL_PRIORITY_CLASS)), L"Above normal");
    CHECK_EQ(std::wstring(cd::PriorityClassName(HIGH_PRIORITY_CLASS)), L"High");
    CHECK_EQ(std::wstring(cd::PriorityClassName(REALTIME_PRIORITY_CLASS)), L"Realtime");

    const cd::SuspendResult results[] = {
        cd::SuspendResult::Ok, cd::SuspendResult::AccessDenied, cd::SuspendResult::Gone,
        cd::SuspendResult::IdentityMismatch, cd::SuspendResult::IdentityUnverified,
        cd::SuspendResult::Foreground,
        cd::SuspendResult::Aborted, cd::SuspendResult::JournalFailed,
        cd::SuspendResult::ApiUnavailable, cd::SuspendResult::NtFailed};
    for (size_t i = 0; i < _countof(results); ++i) {
        const wchar_t* name = cd::SuspendResultName(results[i]);
        CHECK(name != nullptr && name[0] != L'\0');
        for (size_t j = 0; j < i; ++j) CHECK(std::wcscmp(name, cd::SuspendResultName(results[j])) != 0);
    }
}

void Test_BS5_QueryThreadSuspendStateLive() {
    Case("BS5 live thread suspend state query");
    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c exit", true));
    if (child.pi.hProcess != nullptr) {
        const cd::ThreadSuspendState childState = cd::QueryThreadSuspendState(child.pi.dwProcessId);
        CHECK(childState.ok);
        CHECK(childState.threads >= 1ul);
        CHECK_EQ(childState.suspendedThreads, childState.threads);
    }

    const cd::ThreadSuspendState self = cd::QueryThreadSuspendState(::GetCurrentProcessId());
    CHECK(self.ok);
    CHECK_EQ(self.suspendedThreads, 0ul);
    CHECK(!cd::QueryThreadSuspendState(0xFFFFFFF0u).ok);
}

void Test_BS6_SuspendResumeLiveCycle() {
    suspender_test_detail::JournalScope journal;
    Case("BS6 live suspend lower resume restore and journal cycle");
    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) return;

    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = true;
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"live", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    CHECK(suspended.record.pid == child.pi.dwProcessId);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK_EQ(cd::ReadPriorityClass(child.pi.dwProcessId), BELOW_NORMAL_PRIORITY_CLASS);
    std::vector<cd::SuspendRecord> records = ReadJournal();
    CHECK_EQ(static_cast<int>(records.size()), 1);
    if (records.size() == 1) {
        CHECK_EQ(records[0].originalPriority, NORMAL_PRIORITY_CLASS);
        CHECK(records[0].priorityLowered);
    }

    const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
        suspended.record, suspended.windows, false, cd::ResumeMode::Once);
    CHECK(resumed.result == cd::SuspendResult::Ok);
    CHECK_EQ(resumed.resumeCalls, 1);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK_EQ(cd::ReadPriorityClass(child.pi.dwProcessId), NORMAL_PRIORITY_CLASS);
    CHECK(ReadJournal().empty());
}

void Test_BS7_SuspendIdentityAndGone() {
    suspender_test_detail::JournalScope journal;
    Case("BS7 live suspend identity mismatch and gone process");
    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) return;

    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    cd::SuspendOutcome mismatch = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created + 1, L"cmd.exe", L"identity", options);
    CHECK(mismatch.result == cd::SuspendResult::IdentityMismatch);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));

    mismatch = cd::SuspendProcessSafe(child.pi.dwProcessId, 0, L"cmd.exe", L"identity", options);
    CHECK(mismatch.result == cd::SuspendResult::IdentityMismatch);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));

    suspender_test_detail::TestChild exited;
    CHECK(exited.Launch(L"/c exit", false));
    if (exited.pi.hProcess != nullptr) {
        ULONGLONG exitedCreation = 0;
        CHECK(suspender_test_detail::CreationTime(exited.pi.hProcess, exitedCreation));
        CHECK(::WaitForSingleObject(exited.pi.hProcess, 5000) == WAIT_OBJECT_0);
        const cd::SuspendOutcome gone = cd::SuspendProcessSafe(
            exited.pi.dwProcessId, exitedCreation, L"cmd.exe", L"gone", options);
        CHECK(gone.result == cd::SuspendResult::Gone);
    }
}

void Test_BS8_SuspendForceUnwindsNestedSuspend() {
    suspender_test_detail::JournalScope journal;
    Case("BS8 force resume unwinds an additional external suspend");
    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) return;

    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"force", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    using NtSuspendProcessFn = LONG(NTAPI*)(HANDLE);
    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    NtSuspendProcessFn ntSuspend = reinterpret_cast<NtSuspendProcessFn>(
        ::GetProcAddress(ntdll, "NtSuspendProcess"));
    CHECK(ntSuspend != nullptr);
    if (ntSuspend != nullptr) CHECK(ntSuspend(child.pi.hProcess) == 0);

    const cd::ResumeOutcome once = cd::ResumeProcessSafe(
        suspended.record, suspended.windows, false, cd::ResumeMode::Once);
    CHECK(once.result == cd::SuspendResult::Ok);
    CHECK_EQ(once.resumeCalls, 1);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));

    const cd::ResumeOutcome force = cd::ResumeProcessSafe(
        suspended.record, suspended.windows, false, cd::ResumeMode::Force);
    CHECK(force.result == cd::SuspendResult::Ok);
    CHECK(force.resumeCalls >= 1);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(ReadJournal().empty());
}

void Test_BS9_SuspendRecovery() {
    suspender_test_detail::JournalScope journal;
    Case("BS9 suspended journal recovery validates identity and resumes once");

    suspender_test_detail::TestChild exited;
    CHECK(exited.Launch(L"/c exit", false));
    ULONGLONG exitedCreation = 0;
    if (exited.pi.hProcess != nullptr) {
        CHECK(suspender_test_detail::CreationTime(exited.pi.hProcess, exitedCreation));
        CHECK(::WaitForSingleObject(exited.pi.hProcess, 5000) == WAIT_OBJECT_0);
    }
    const DWORD selfPid = ::GetCurrentProcessId();
    ULONGLONG selfCreation = 0;
    CHECK(suspender_test_detail::CreationTime(::GetCurrentProcess(), selfCreation));
    CHECK(exited.pi.hProcess != nullptr);
    CHECK(cd::SuspendJournalAdd(suspender_test_detail::Record(
        exited.pi.dwProcessId, exitedCreation, NORMAL_PRIORITY_CLASS, false, false,
        L"exited.exe", L"recovery")));
    CHECK(cd::SuspendJournalAdd(suspender_test_detail::Record(
        selfPid, selfCreation + 1, NORMAL_PRIORITY_CLASS, false, false,
        L"self.exe", L"recovery")));

    suspender_test_detail::TestChild suspendedChild;
    CHECK(suspendedChild.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (suspendedChild.pi.hProcess == nullptr) return;
    ULONGLONG childCreation = 0;
    CHECK(suspender_test_detail::CreationTime(suspendedChild.pi.hProcess, childCreation));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        suspendedChild.pi.dwProcessId, childCreation, L"cmd.exe", L"recovery", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(suspendedChild.pi.dwProcessId)));

    const cd::ThreadSuspendState selfBefore = cd::QueryThreadSuspendState(selfPid);
    const int resumed = cd::RecoverSuspendedFromJournal();
    CHECK_EQ(resumed, 1);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(suspendedChild.pi.dwProcessId)));
    const cd::ThreadSuspendState selfAfter = cd::QueryThreadSuspendState(selfPid);
    CHECK(selfBefore.ok && selfAfter.ok);
    CHECK_EQ(selfAfter.suspendedThreads, selfBefore.suspendedThreads);
    CHECK(ReadJournal().empty());
}

void Test_BS10_UnreadableCreationKeepsResumeRecord() {
    suspender_test_detail::JournalScope journal;
    Case("BS10 unreadable creation time keeps the suspended process and journal record");
    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) return;

    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"unverified", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result != cd::SuspendResult::Ok) {
        cd::SetCreationTimeReadableForTests(true);
        cd::SetImageNameReadableForTests(true);
        return;
    }

    cd::SetCreationTimeReadableForTests(false);
    const cd::ResumeOutcome blocked = cd::ResumeProcessSafe(
        suspended.record, suspended.windows, false, cd::ResumeMode::Once);
    CHECK(blocked.result == cd::SuspendResult::IdentityUnverified);
    CHECK_EQ(blocked.resumeCalls, 0);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    const std::vector<cd::SuspendRecord> kept = ReadJournal();
    CHECK_EQ(static_cast<int>(kept.size()), 1);
    cd::SetCreationTimeReadableForTests(true);

    const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
        suspended.record, suspended.windows, false, cd::ResumeMode::Once);
    CHECK(resumed.result == cd::SuspendResult::Ok);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(ReadJournal().empty());
}

void Test_BS11_UnreadableCreationCanResumeWhenExplicitlyAllowed() {
    suspender_test_detail::JournalScope journal;
    Case("BS11 unreadable creation time resumes only with the explicit bypass");
    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) return;

    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"unverified-resume", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result != cd::SuspendResult::Ok) return;

    cd::SetCreationTimeReadableForTests(false);
    const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
        suspended.record, suspended.windows, false, cd::ResumeMode::Once,
        cd::UnverifiedIdentity::Resume);
    CHECK(resumed.result == cd::SuspendResult::Ok);
    CHECK(resumed.identityUnverified);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(ReadJournal().empty());
    cd::SetCreationTimeReadableForTests(true);
}

void Test_BS12_UnverifiedResumeChecksImageName() {
    suspender_test_detail::JournalScope journal;
    Case("BS12 unverified resume checks the image name on the process handle");
    cd::SetCreationTimeReadableForTests(true);
    cd::SetImageNameReadableForTests(true);
    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) return;

    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"unverified-image", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result != cd::SuspendResult::Ok) {
        cd::SetCreationTimeReadableForTests(true);
        cd::SetImageNameReadableForTests(true);
        return;
    }

    cd::SuspendRecord current = suspended.record;
    bool stillSuspended = true;
    const auto cleanup = [&]() {
        cd::SetCreationTimeReadableForTests(true);
        cd::SetImageNameReadableForTests(true);
        if (!stillSuspended) return;
        const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
            current, std::vector<cd::GameWindow>(), false, cd::ResumeMode::Once);
        CHECK(resumed.result == cd::SuspendResult::Ok);
        stillSuspended = false;
    };

    cd::SetCreationTimeReadableForTests(false);
    cd::SuspendRecord wrongName = current;
    wrongName.exeName = L"another-name.exe";
    const cd::ResumeOutcome mismatch = cd::ResumeProcessSafe(
        wrongName, std::vector<cd::GameWindow>(), false, cd::ResumeMode::Once,
        cd::UnverifiedIdentity::Resume);
    CHECK(mismatch.result == cd::SuspendResult::IdentityMismatch);
    CHECK_EQ(mismatch.resumeCalls, 0);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(ReadJournal().empty());
    cleanup();

    cd::SetCreationTimeReadableForTests(true);
    cd::SetImageNameReadableForTests(true);
    suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"unverified-image", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result != cd::SuspendResult::Ok) {
        cleanup();
        return;
    }
    current = suspended.record;
    stillSuspended = true;
    cd::SetCreationTimeReadableForTests(false);
    const cd::ResumeOutcome rightName = cd::ResumeProcessSafe(
        current, std::vector<cd::GameWindow>(), false, cd::ResumeMode::Once,
        cd::UnverifiedIdentity::Resume);
    CHECK(rightName.result == cd::SuspendResult::Ok);
    CHECK(rightName.identityUnverified);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(ReadJournal().empty());
    stillSuspended = false;

    cd::SetCreationTimeReadableForTests(true);
    cd::SetImageNameReadableForTests(true);
    suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"unverified-image", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result != cd::SuspendResult::Ok) {
        cd::SetCreationTimeReadableForTests(true);
        cd::SetImageNameReadableForTests(true);
        return;
    }
    current = suspended.record;
    stillSuspended = true;
    cd::SetCreationTimeReadableForTests(false);
    cd::SetImageNameReadableForTests(false);
    const cd::ResumeOutcome imageUnreadable = cd::ResumeProcessSafe(
        current, std::vector<cd::GameWindow>(), false, cd::ResumeMode::Once,
        cd::UnverifiedIdentity::Resume);
    CHECK(imageUnreadable.result == cd::SuspendResult::IdentityUnverified);
    CHECK_EQ(imageUnreadable.resumeCalls, 0);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK_EQ(static_cast<int>(ReadJournal().size()), 1);
    cleanup();
}

void Test_BS13_JournalHasIdentityMatchesBothFields() {
    Case("BS13 journal identity helper requires pid and creation time");
    const std::vector<cd::SuspendRecord> empty;
    CHECK(!cd::JournalHasIdentity(empty, 101, 11));
    const cd::SuspendRecord exact = suspender_test_detail::Record(
        101, 11, 0x20, false, false, L"game.exe", L"profile");
    const std::vector<cd::SuspendRecord> records(1, exact);
    CHECK(cd::JournalHasIdentity(records, 101, 11));
    CHECK(!cd::JournalHasIdentity(records, 101, 12));
    CHECK(!cd::JournalHasIdentity(records, 102, 11));
}

void RunSuspenderTests() {
    const int checksBefore = g_total;
    Test_BS1_SuspendJournalSerializeParseRoundTrip();
    Test_BS2_SuspendJournalParserDropsMalformedLines();
    Test_BS3_SuspendJournalFileSemantics();
    Test_BS4_SuspendPureHelpers();
    Test_BS5_QueryThreadSuspendStateLive();
    Test_BS6_SuspendResumeLiveCycle();
    Test_BS7_SuspendIdentityAndGone();
    Test_BS8_SuspendForceUnwindsNestedSuspend();
    Test_BS9_SuspendRecovery();
    Test_BS10_UnreadableCreationKeepsResumeRecord();
    Test_BS11_UnreadableCreationCanResumeWhenExplicitlyAllowed();
    Test_BS12_UnverifiedResumeChecksImageName();
    Test_BS13_JournalHasIdentityMatchesBothFields();
    Test_BS14_OpenFailureMapping();
    Test_BS15_ForceExtraResumeFailureAfterFirstSuccess();
    Test_BS16_DescendantCreatedAfterSnapshotOwnsForeground();
    Test_BS17_UnknownDescendantAnswerFailsClosed();
    Test_BS18_WalkAncestryThreeWay();
    Test_BS19_EnumerationErrorIsUnknown();
    Test_BS20_RecheckAfterSuspend();
    Test_BS21_NullWindowUsesLiveWindowAndCache();
    Test_BS22_FailedCompensatingResumeLeavesPaused();
    Test_BS23_RememberedParentLinks();
    Test_BS24_OrphanedGrandchildKeepsGameInFront();
    Test_BS25_TakeReadsIdentityAndFailsClosed();
    Test_BS26_MinimizeSettlesBeforeSuspension();
    Test_BS27_WindowOpenedWhileMinimizing();
    Test_BS28_WindowOpenedRightBeforeSuspend();
    Test_T9_DescendantForegroundOwners();
    Test_T9b_SiblingRootForegroundOwners();
    std::printf("BS CHECKS %d\n", g_total - checksBefore);
}

void Test_BS26_MinimizeSettlesBeforeSuspension() {
    using namespace suspender_test_detail;
    Case("BS26 a delayed minimize completes before the settle wait; a timeout leaves the game awake");
    if (!cd::SuspendApiAvailable()) {
        CHECK(false);
        return;
    }
    wchar_t executable[MAX_PATH] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, executable, _countof(executable));
    CHECK(length != 0 && length < _countof(executable));
    if (length == 0 || length >= _countof(executable)) return;

    JournalScope journal;
    const std::wstring timerName = L"Local\\GOMinimizeTest-" +
                                   std::to_wstring(::GetCurrentProcessId());
    for (const bool shouldMinimize : {true, false}) {
        const HANDLE timer = ::CreateWaitableTimerW(nullptr, TRUE, timerName.c_str());
        CHECK(timer != nullptr);
        if (timer == nullptr) return;
        TestChild child;
        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        std::wstring command = L"\"" + std::wstring(executable) + L"\" --minimize-test-window " +
                               timerName;
        const bool launched = ::CreateProcessW(executable, &command[0], nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child.pi) != FALSE;
        CHECK(launched);
        const DWORD pid = child.pi.dwProcessId;
        ULONGLONG creation = 0;
        std::vector<cd::GameWindow> windows;
        const ULONGLONG readyUntil = ::GetTickCount64() + 3000;
        while (launched && (windows = cd::EnumGameWindows(pid)).empty() &&
               ::GetTickCount64() < readyUntil) {
            ::Sleep(10);
        }
        const bool ready = launched && !windows.empty() && !windows.front().wasIconic &&
                           CreationTime(child.pi.hProcess, creation);
        CHECK(ready);
        LARGE_INTEGER due = {};
        due.QuadPart = shouldMinimize ? -4500000ll : -18000000ll;
        const bool armed = ready && ::SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        CHECK(armed);
        ::CloseHandle(timer);
        if (!armed) continue;

        cd::SuspendOptions options;
        options.minimizeWaitMs = 150;
        cd::SetLiveForegroundPidForTests(::GetCurrentProcessId());
        const ULONGLONG started = ::GetTickCount64();
        const cd::SuspendOutcome outcome = cd::SuspendProcessSafe(
            pid, creation, L"cd_tests.exe", L"MinimizeTest", options);
        cd::SetLiveForegroundPidForTests(0);
        if (shouldMinimize) {
            CHECK(outcome.result == cd::SuspendResult::Ok);
            if (outcome.result != cd::SuspendResult::Ok) continue;
            CHECK(::IsIconic(windows.front().hwnd));
            // GetTickCount64 is coarse. Allow one scheduler tick at the lower bound.
            CHECK(::GetTickCount64() - started >= 580);
            CHECK(cd::ResumeProcessSafe(outcome.record, outcome.windows, false,
                cd::ResumeMode::Once).result == cd::SuspendResult::Ok);
        } else {
            CHECK(outcome.result == cd::SuspendResult::MinimizeFailed);
            CHECK_EQ(outcome.lastError, DWORD{ERROR_TIMEOUT});
            // Wait until the late pump has processed both queued requests. Checking the
            // original non-iconic state immediately after the timeout would miss a late minimize.
            const std::wstring restoredName = timerName + L"-restored";
            const HANDLE restored = ::OpenEventW(SYNCHRONIZE, FALSE, restoredName.c_str());
            CHECK(restored != nullptr);
            if (restored != nullptr) {
                CHECK_EQ(::WaitForSingleObject(restored, 2500), DWORD{WAIT_OBJECT_0});
                ::CloseHandle(restored);
            }
            CHECK(::IsWindowVisible(windows.front().hwnd) && !::IsIconic(windows.front().hwnd));
            const cd::ThreadSuspendState threads = cd::QueryThreadSuspendState(pid);
            CHECK(threads.ok && !cd::ThreadsMostlySuspended(threads));
            CHECK_EQ(::GetPriorityClass(child.pi.hProcess), DWORD{NORMAL_PRIORITY_CLASS});
        }
        bool journalReadable = false;
        CHECK(cd::SuspendJournalRead(&journalReadable).empty());
        CHECK(journalReadable);
    }
}

void Test_BS27_WindowOpenedWhileMinimizing() {
    using namespace suspender_test_detail;
    Case("BS27 a window the game opens while it is minimized blocks the pause; the next try takes both");
    wchar_t executable[MAX_PATH] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, executable, _countof(executable));
    CHECK(length != 0 && length < _countof(executable));
    if (length == 0 || length >= _countof(executable)) return;

    JournalScope journal;
    const std::wstring timerName = L"Local\\GOMinimizeTest-" +
                                   std::to_wstring(::GetCurrentProcessId()) + L"-second";
    const HANDLE timer = ::CreateWaitableTimerW(nullptr, TRUE, timerName.c_str());
    CHECK(timer != nullptr);
    if (timer == nullptr) return;
    TestChild child;
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    std::wstring command = L"\"" + std::wstring(executable) + L"\" --minimize-test-window " +
                           timerName;
    const bool launched = ::CreateProcessW(executable, &command[0], nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child.pi) != FALSE;
    const DWORD pid = child.pi.dwProcessId;
    ULONGLONG creation = 0;
    const ULONGLONG readyUntil = ::GetTickCount64() + 3000;
    while (launched && cd::EnumGameWindows(pid).empty() && ::GetTickCount64() < readyUntil) {
        ::Sleep(10);
    }
    LARGE_INTEGER due = {};
    due.QuadPart = -100000ll;
    const bool ready = launched && cd::EnumGameWindows(pid).size() == 1 &&
                       CreationTime(child.pi.hProcess, creation) &&
                       ::SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    CHECK(ready);
    ::CloseHandle(timer);
    if (!ready) return;

    cd::SuspendOptions options;
    options.minimizeWaitMs = 150;
    cd::SetLiveForegroundPidForTests(::GetCurrentProcessId());
    const cd::SuspendOutcome first = cd::SuspendProcessSafe(
        pid, creation, L"cd_tests.exe", L"MinimizeTest", options);
    CHECK(first.result == cd::SuspendResult::MinimizeFailed);
    if (first.result == cd::SuspendResult::Ok) {
        cd::ResumeProcessSafe(first.record, first.windows, false, cd::ResumeMode::Once);
        cd::SetLiveForegroundPidForTests(0);
        return;
    }
    const cd::ThreadSuspendState threads = cd::QueryThreadSuspendState(pid);
    CHECK(threads.ok && !cd::ThreadsMostlySuspended(threads));

    const cd::SuspendOutcome second = cd::SuspendProcessSafe(
        pid, creation, L"cd_tests.exe", L"MinimizeTest", options);
    cd::SetLiveForegroundPidForTests(0);
    CHECK(second.result == cd::SuspendResult::Ok);
    CHECK_EQ(static_cast<int>(second.windows.size()), 2);
    if (second.result == cd::SuspendResult::Ok) {
        CHECK(cd::ResumeProcessSafe(second.record, second.windows, false,
            cd::ResumeMode::Once).result == cd::SuspendResult::Ok);
    }
}

void Test_BS28_WindowOpenedRightBeforeSuspend() {
    using namespace suspender_test_detail;
    Case("BS28 a window opened right before the suspend is seen after it, and the game is woken");
    wchar_t executable[MAX_PATH] = {};
    const DWORD length = ::GetModuleFileNameW(nullptr, executable, _countof(executable));
    CHECK(length != 0 && length < _countof(executable));
    if (length == 0 || length >= _countof(executable)) return;

    JournalScope journal;
    const std::wstring timerName = L"Local\\GOMinimizeTest-" +
                                   std::to_wstring(::GetCurrentProcessId()) + L"-late";
    const HANDLE timer = ::CreateWaitableTimerW(nullptr, TRUE, timerName.c_str());
    CHECK(timer != nullptr);
    if (timer == nullptr) return;
    TestChild child;
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    std::wstring command = L"\"" + std::wstring(executable) + L"\" --minimize-test-window " +
                           timerName;
    const bool launched = ::CreateProcessW(executable, &command[0], nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child.pi) != FALSE;
    const DWORD pid = child.pi.dwProcessId;
    ULONGLONG creation = 0;
    const ULONGLONG readyUntil = ::GetTickCount64() + 3000;
    while (launched && cd::EnumGameWindows(pid).empty() && ::GetTickCount64() < readyUntil) {
        ::Sleep(10);
    }
    LARGE_INTEGER due = {};
    due.QuadPart = -100000ll;
    const bool ready = launched && cd::EnumGameWindows(pid).size() == 1 &&
                       CreationTime(child.pi.hProcess, creation) &&
                       ::SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    CHECK(ready);
    ::CloseHandle(timer);
    if (!ready) return;

    cd::SuspendOptions options;
    options.minimizeWaitMs = 150;
    g_lateWindowPid = pid;
    cd::SetLiveForegroundPidForTests(::GetCurrentProcessId());
    cd::SetBeforeSuspendCallForTests(OpenLateWindow);
    const cd::SuspendOutcome outcome = cd::SuspendProcessSafe(
        pid, creation, L"cd_tests.exe", L"MinimizeTest", options);
    cd::SetBeforeSuspendCallForTests(nullptr);
    cd::SetLiveForegroundPidForTests(0);
    CHECK_EQ(static_cast<int>(cd::EnumGameWindows(pid).size()), 2);
    CHECK(outcome.ntStatus == 0);   // the suspend itself ran
    CHECK(outcome.result == cd::SuspendResult::Aborted);
    const cd::ThreadSuspendState threads = cd::QueryThreadSuspendState(pid);
    CHECK(threads.ok && !cd::ThreadsMostlySuspended(threads));
    CHECK_EQ(::GetPriorityClass(child.pi.hProcess), DWORD{NORMAL_PRIORITY_CLASS});
    bool journalReadable = false;
    CHECK(cd::SuspendJournalRead(&journalReadable).empty());
    CHECK(journalReadable);
    if (outcome.result == cd::SuspendResult::Ok) {
        cd::ResumeProcessSafe(outcome.record, outcome.windows, false, cd::ResumeMode::Once);
    }
}

void Test_BS14_OpenFailureMapping() {
    Case("BS14 OpenFailureResult maps transient errors to OpenFailed (item 8)");
    CHECK(cd::OpenFailureResult(ERROR_ACCESS_DENIED) == cd::SuspendResult::AccessDenied);
    CHECK(cd::OpenFailureResult(ERROR_INVALID_PARAMETER) == cd::SuspendResult::Gone);
    CHECK(cd::OpenFailureResult(ERROR_INVALID_HANDLE) == cd::SuspendResult::OpenFailed);
    CHECK(cd::OpenFailureResult(static_cast<DWORD>(1450)) == cd::SuspendResult::OpenFailed);
    const wchar_t* name = cd::SuspendResultName(cd::SuspendResult::OpenFailed);
    CHECK(name != nullptr);
    CHECK(name[0] != L'\0');
    CHECK(std::wcscmp(name, cd::SuspendResultName(cd::SuspendResult::Gone)) != 0);
}

void Test_BS15_ForceExtraResumeFailureAfterFirstSuccess() {
    suspender_test_detail::JournalScope journal;
    Case("BS15 Force resume keeps success after an extra resume failure (item 3)");
    suspender_test_detail::TestChild child;
    cd::SuspendRecord record;
    bool haveRecord = false;
    const auto cleanup = [&]() {
        cd::SetForceExtraResumeFailForTests(false);
        if (!haveRecord || child.pi.hProcess == nullptr) return;
        for (int i = 0; i < 6; ++i) {
            if (!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId))) {
                break;
            }
            cd::ResumeProcessSafe(record, std::vector<cd::GameWindow>(), false,
                                  cd::ResumeMode::Force);
            ::Sleep(20);
        }
    };

    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) {
        cleanup();
        return;
    }
    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"bs15", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result != cd::SuspendResult::Ok) {
        cleanup();
        return;
    }
    record = suspended.record;
    haveRecord = true;

    using NtSuspendProcessFn = LONG(NTAPI*)(HANDLE);
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    const NtSuspendProcessFn ntSuspend = reinterpret_cast<NtSuspendProcessFn>(
        ::GetProcAddress(ntdll, "NtSuspendProcess"));
    CHECK(ntSuspend != nullptr);
    if (ntSuspend == nullptr) {
        cleanup();
        return;
    }
    CHECK(ntSuspend(child.pi.hProcess) == 0);

    cd::SetForceExtraResumeFailForTests(true);
    const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
        record, suspended.windows, false, cd::ResumeMode::Force);
    CHECK(resumed.result == cd::SuspendResult::Ok);
    CHECK(resumed.resumeCalls >= 2);
    CHECK(ReadJournal().empty());
    cleanup();
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
}

void Test_BS16_DescendantCreatedAfterSnapshotOwnsForeground() {
    suspender_test_detail::JournalScope journal;
    Case("BS16 a descendant created after the snapshot owns the foreground");
    suspender_test_detail::TestChild target;
    struct ForegroundReset {
        ForegroundReset() { cd::SetLiveForegroundPidForTests(0); }
        ~ForegroundReset() { cd::SetLiveForegroundPidForTests(0); }
    } foregroundReset;

    CHECK(target.Launch(L"/c ping -n 30 127.0.0.1 > nul", false));
    if (target.pi.hProcess == nullptr) return;

    ULONGLONG targetCreation = 0;
    CHECK(suspender_test_detail::CreationTime(target.pi.hProcess, targetCreation));
    DWORD pingPid = 0;
    const ULONGLONG deadline = ::GetTickCount64() + 3000ull;
    while (pingPid == 0 && ::GetTickCount64() < deadline) {
        suspender_test_detail::FindPingChild(target.pi.dwProcessId, pingPid);
        if (pingPid == 0) ::Sleep(20);
    }
    if (pingPid == 0) {
        std::printf("SKIPPED: BS16 PING.EXE child did not appear within 3 seconds\n");
        return;
    }

    suspender_test_detail::OwnedProcess ping;
    CHECK(ping.Attach(pingPid));
    if (ping.handle == nullptr) return;
    ULONGLONG pingCreation = 0;
    CHECK(suspender_test_detail::CreationTime(ping.handle, pingCreation));
    CHECK(cd::ProcessDescendsFrom(pingPid, target.pi.dwProcessId, targetCreation));
    CHECK(!cd::ProcessDescendsFrom(target.pi.dwProcessId, pingPid, pingCreation));
    CHECK(!cd::ProcessDescendsFrom(pingPid, target.pi.dwProcessId, targetCreation + 1ull));

    cd::SetLiveForegroundPidForTests(pingPid);
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome foreground = cd::SuspendProcessSafe(
        target.pi.dwProcessId, targetCreation, L"cmd.exe", L"BS16", options);
    CHECK(foreground.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(target.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    if (foreground.result == cd::SuspendResult::Ok) {
        const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
            foreground.record, foreground.windows, false, cd::ResumeMode::Once);
        CHECK(resumed.result == cd::SuspendResult::Ok);
    }
}

void Test_BS17_UnknownDescendantAnswerFailsClosed() {
    suspender_test_detail::JournalScope journal;
    Case("BS17 unknown descendant answers fail closed before suspend");
    struct ForegroundAndSnapshotReset {
        ForegroundAndSnapshotReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetProcessSnapshotFailForTests(false);
            cd::SetProcessEnumerationErrorForTests(false);
            cd::SetBeforeSuspendCallForTests(nullptr);
        }
        ~ForegroundAndSnapshotReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetProcessSnapshotFailForTests(false);
            cd::SetProcessEnumerationErrorForTests(false);
            cd::SetBeforeSuspendCallForTests(nullptr);
        }
    } reset;

    suspender_test_detail::TestChild child;
    suspender_test_detail::TestChild unrelated;
    CHECK(child.Launch(L"/c ping -n 30 127.0.0.1 > nul", false));
    CHECK(unrelated.Launch(L"/c ping -n 30 127.0.0.1 > nul", false));
    if (child.pi.hProcess == nullptr || unrelated.pi.hProcess == nullptr) return;

    ULONGLONG childCreation = 0;
    ULONGLONG unrelatedCreation = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, childCreation));
    CHECK(suspender_test_detail::CreationTime(unrelated.pi.hProcess, unrelatedCreation));
    if (childCreation == 0 || unrelatedCreation == 0) return;

    cd::SetProcessSnapshotFailForTests(true);
    CHECK(cd::ProcessDescent(child.pi.dwProcessId, unrelated.pi.dwProcessId,
                             unrelatedCreation) == cd::Descent::Unknown);
    CHECK(cd::ProcessDescendsFrom(child.pi.dwProcessId, unrelated.pi.dwProcessId,
                                  unrelatedCreation));

    cd::SetLiveForegroundPidForTests(unrelated.pi.dwProcessId);
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome refused = cd::SuspendProcessSafe(
        child.pi.dwProcessId, childCreation, L"cmd.exe", L"BS17", options);
    CHECK(refused.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));

    cd::SetProcessSnapshotFailForTests(false);
    CHECK(!cd::ProcessDescendsFrom(child.pi.dwProcessId, unrelated.pi.dwProcessId,
                                   unrelatedCreation));
}

void Test_BS18_WalkAncestryThreeWay() {
    Case("BS18 WalkAncestry distinguishes proven, disproven, and unknown ancestry");
    std::vector<std::pair<DWORD, ULONGLONG>> times;
    bool unreadable20 = false;
    bool unreadable10 = false;
    const auto readCreationTime = [&times, &unreadable20, &unreadable10](
                                      DWORD pid, ULONGLONG& out) {
        if ((pid == 20u && unreadable20) || (pid == 10u && unreadable10)) return false;
        for (size_t i = 0; i < times.size(); ++i) {
            if (times[i].first == pid) {
                out = times[i].second;
                return true;
            }
        }
        return false;
    };

    const std::vector<cd::ProcessParentEntry> chain = {{30u, 20u}, {20u, 10u}};
    times = {{30u, 30ull}, {20u, 20ull}, {10u, 10ull}};
    CHECK(cd::WalkAncestry(chain, 30u, 10u, 10ull, readCreationTime) == cd::Descent::Yes);
    CHECK(cd::WalkAncestry(chain, 30u, 10u, 11ull, readCreationTime) == cd::Descent::No);
    unreadable10 = true;
    CHECK(cd::WalkAncestry(chain, 30u, 10u, 10ull, readCreationTime) == cd::Descent::Unknown);
    unreadable10 = false;
    unreadable20 = true;
    CHECK(cd::WalkAncestry(chain, 30u, 10u, 10ull, readCreationTime) == cd::Descent::Yes);
    unreadable20 = false;

    // In a pid cycle whose creation times are readable and distinct, some parent is newer than
    // its child (here 30 against 20), so the newer-parent rule answers No before the walk
    // revisits a pid. When no step shows a newer parent (here: the times are unreadable; equal
    // times would do the same), the cycle guard answers Unknown.
    const std::vector<cd::ProcessParentEntry> cycle = {{30u, 20u}, {20u, 30u}};
    CHECK(cd::WalkAncestry(cycle, 30u, 10u, 10ull, readCreationTime) == cd::Descent::No);
    const auto savedTimes = times;
    times.clear();
    CHECK(cd::WalkAncestry(cycle, 30u, 10u, 10ull, readCreationTime) == cd::Descent::Unknown);
    times = savedTimes;

    std::vector<cd::ProcessParentEntry> longChain;
    for (DWORD pid = 40u; pid > 0u; --pid) {
        longChain.push_back({pid, pid - 1u});
    }
    CHECK(cd::WalkAncestry(longChain, 40u, 999u, 999ull, readCreationTime) ==
          cd::Descent::Unknown);

    CHECK(cd::WalkAncestry({{30u, 4u}}, 30u, 10u, 10ull, readCreationTime) ==
          cd::Descent::No);
    CHECK(cd::WalkAncestry({{30u, 20u}}, 30u, 10u, 10ull, readCreationTime) ==
          cd::Descent::No);
    // Parent 20 is newer than child 30. Without the newer-parent rule this walk would go on to
    // ancestor 10, whose time matches, and answer Yes; every parent is in the table, so only
    // that rule can answer No here.
    times = {{30u, 10ull}, {20u, 11ull}, {10u, 5ull}};
    CHECK(cd::WalkAncestry(chain, 30u, 10u, 5ull, readCreationTime) == cd::Descent::No);
    CHECK(cd::WalkAncestry(chain, 20u, 10u, 5ull, readCreationTime) == cd::Descent::Yes);
    CHECK(cd::WalkAncestry(chain, 10u, 10u, 10ull, readCreationTime) == cd::Descent::No);
    CHECK(cd::WalkAncestry(chain, 0u, 10u, 10ull, readCreationTime) == cd::Descent::No);
}

void Test_BS19_EnumerationErrorIsUnknown() {
    suspender_test_detail::JournalScope journal;
    Case("BS19 process enumeration errors are unknown and fail closed");
    struct AncestryReset {
        AncestryReset() {
            cd::SetProcessSnapshotFailForTests(false);
            cd::SetProcessEnumerationErrorForTests(false);
        }
        ~AncestryReset() {
            cd::SetProcessSnapshotFailForTests(false);
            cd::SetProcessEnumerationErrorForTests(false);
        }
    } reset;

    suspender_test_detail::TestChild child;
    suspender_test_detail::TestChild unrelated;
    CHECK(child.Launch(L"/c ping -n 30 127.0.0.1 > nul", false));
    CHECK(unrelated.Launch(L"/c ping -n 30 127.0.0.1 > nul", false));
    if (child.pi.hProcess == nullptr || unrelated.pi.hProcess == nullptr) return;
    ULONGLONG unrelatedCreation = 0;
    CHECK(suspender_test_detail::CreationTime(unrelated.pi.hProcess, unrelatedCreation));
    if (unrelatedCreation == 0) return;

    cd::SetProcessEnumerationErrorForTests(true);
    CHECK(cd::ProcessDescent(child.pi.dwProcessId, unrelated.pi.dwProcessId,
                             unrelatedCreation) == cd::Descent::Unknown);
    CHECK(cd::ProcessDescendsFrom(child.pi.dwProcessId, unrelated.pi.dwProcessId,
                                  unrelatedCreation));
    cd::SetProcessEnumerationErrorForTests(false);
    CHECK(cd::ProcessDescent(child.pi.dwProcessId, unrelated.pi.dwProcessId,
                             unrelatedCreation) == cd::Descent::No);
}

void Test_BS20_RecheckAfterSuspend() {
    suspender_test_detail::JournalScope journal;
    Case("BS20 rechecks the foreground after suspending");
    struct ForegroundAndCallbackReset {
        ForegroundAndCallbackReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetBeforeSuspendCallForTests(nullptr);
            suspender_test_detail::BeforeSuspendForegroundPidSlot() = 0;
            cd::SetProcessSnapshotFailForTests(false);
        }
        ~ForegroundAndCallbackReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetBeforeSuspendCallForTests(nullptr);
            suspender_test_detail::BeforeSuspendForegroundPidSlot() = 0;
            cd::SetProcessSnapshotFailForTests(false);
        }
    } reset;

    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 > nul", false));
    if (child.pi.hProcess == nullptr) return;
    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    if (created == 0) return;

    suspender_test_detail::BeforeSuspendForegroundPidSlot() = child.pi.dwProcessId;
    cd::SetLiveForegroundPidForTests(::GetCurrentProcessId());
    cd::SetBeforeSuspendCallForTests(suspender_test_detail::SetBeforeSuspendForeground);
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome aborted = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS20", options);
    CHECK(aborted.result == cd::SuspendResult::Aborted);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    // The same race with priority lowering on: the Aborted undo after the suspend must also
    // put the priority class back. Minimizing needs a game window and stays untested here.
    const DWORD priorityBefore = ::GetPriorityClass(child.pi.hProcess);
    CHECK(priorityBefore != 0);
    cd::SetLiveForegroundPidForTests(::GetCurrentProcessId());
    options.lowerPriority = true;
    const cd::SuspendOutcome abortedLowered = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS20", options);
    CHECK(abortedLowered.result == cd::SuspendResult::Aborted);
    CHECK_EQ(::GetPriorityClass(child.pi.hProcess), priorityBefore);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    // The recheck cannot read the process tree: a foreign pid (this test) stays in front, and
    // the before-suspend call makes ancestry Unknown. Unknown counts as the game's own window,
    // so the suspend is undone (C71, the fail-safe side).
    options.lowerPriority = false;
    cd::SetLiveForegroundPidForTests(::GetCurrentProcessId());
    cd::SetBeforeSuspendCallForTests(suspender_test_detail::SetSnapshotFailBeforeSuspend);
    const cd::SuspendOutcome abortedUnknown = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS20", options);
    CHECK(abortedUnknown.result == cd::SuspendResult::Aborted);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    // Control: the same call with the tree readable suspends, so the Aborted above came from
    // the Unknown answer and not from the foreground pid itself.
    cd::SetProcessSnapshotFailForTests(false);
    cd::SetBeforeSuspendCallForTests(nullptr);
    const cd::SuspendOutcome control = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS20", options);
    CHECK(control.result == cd::SuspendResult::Ok);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    if (control.result != cd::SuspendResult::Ok) return;
    const cd::ResumeOutcome controlResumed = cd::ResumeProcessSafe(
        control.record, std::vector<cd::GameWindow>(), false, cd::ResumeMode::Once);
    CHECK(controlResumed.result == cd::SuspendResult::Ok);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());
}

void Test_BS21_NullWindowUsesLiveWindowAndCache() {
    suspender_test_detail::JournalScope journal;
    Case("BS21 NULL foreground resolves through the live window and cache");
    struct ForegroundReset {
        ForegroundReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetForegroundWindowPidForTests(false, 0);
            cd::SetForegroundCacheForTests(0);
        }
        ~ForegroundReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetForegroundWindowPidForTests(false, 0);
            cd::SetForegroundCacheForTests(0);
        }
    } reset;

    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 > nul", false));
    if (child.pi.hProcess == nullptr) return;
    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    if (created == 0) return;

    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    cd::SetForegroundCacheForTests(child.pi.dwProcessId);
    cd::SetForegroundWindowPidForTests(true, 0);
    cd::SuspendOutcome nullWindow = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS21", options);
    CHECK(nullWindow.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    cd::SetForegroundCacheForTests(child.pi.dwProcessId);
    cd::SetForegroundWindowPidForTests(true, ::GetCurrentProcessId());
    const cd::SuspendOutcome selfWindow = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS21", options);
    CHECK(selfWindow.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    // Negative control: a live foreign window that is not the child's beats the cached child
    // pid, so the same call now suspends. Without this, the two Foreground results above could
    // come from something other than the window and cache seams.
    suspender_test_detail::TestChild other;
    CHECK(other.Launch(L"/c ping -n 60 127.0.0.1 > nul", false));
    if (other.pi.hProcess == nullptr) return;
    cd::SetForegroundCacheForTests(child.pi.dwProcessId);
    cd::SetForegroundWindowPidForTests(true, other.pi.dwProcessId);
    const cd::SuspendOutcome foreignWindow = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS21", options);
    CHECK(foreignWindow.result == cd::SuspendResult::Ok);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    if (foreignWindow.result != cd::SuspendResult::Ok) return;
    const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
        foreignWindow.record, std::vector<cd::GameWindow>(), false, cd::ResumeMode::Once);
    CHECK(resumed.result == cd::SuspendResult::Ok);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());
}

void Test_BS22_FailedCompensatingResumeLeavesPaused() {
    suspender_test_detail::JournalScope journal;
    Case("BS22 a failed compensating resume leaves the game paused and journaled");
    struct ForegroundAndCallbackReset {
        ForegroundAndCallbackReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetBeforeSuspendCallForTests(nullptr);
            suspender_test_detail::BeforeSuspendForegroundPidSlot() = 0;
            cd::SetPostSuspendResumeFailForTests(false);
        }
        ~ForegroundAndCallbackReset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetBeforeSuspendCallForTests(nullptr);
            suspender_test_detail::BeforeSuspendForegroundPidSlot() = 0;
            cd::SetPostSuspendResumeFailForTests(false);
        }
    } reset;

    suspender_test_detail::TestChild child;
    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 > nul", false));
    if (child.pi.hProcess == nullptr) return;
    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    if (created == 0) return;

    // The log is shared with every earlier run (and the product), so count this child's line
    // before the call: a stale line from an earlier run with a reused pid must not satisfy it.
    const std::wstring needle = L"pid " + std::to_wstring(child.pi.dwProcessId) +
                                L" (cmd.exe): foreground after suspend; compensating resume failed";
    std::wstring logBefore;
    if (!cd::ReadFileUtf8(cd::GetLogPath(), logBefore)) logBefore.clear();  // no log file yet

    suspender_test_detail::BeforeSuspendForegroundPidSlot() = child.pi.dwProcessId;
    cd::SetLiveForegroundPidForTests(::GetCurrentProcessId());
    cd::SetBeforeSuspendCallForTests(suspender_test_detail::SetBeforeSuspendForeground);
    cd::SetPostSuspendResumeFailForTests(true);
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"BS22", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    CHECK_EQ(suspended.record.pid, child.pi.dwProcessId);
    CHECK_EQ(suspended.record.creationTime, created);
    CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    const std::vector<cd::SuspendRecord> records = suspender_test_detail::ReadJournal();
    CHECK_EQ(static_cast<int>(records.size()), 1);
    if (records.size() == 1) {
        CHECK_EQ(records[0].pid, child.pi.dwProcessId);
        CHECK_EQ(records[0].creationTime, created);
    }
    // Ok, suspended and journaled is also what a plain suspend returns; the log line is the one
    // observable that only the failed-compensation branch produces. The test binary logs to the
    // same GetLogPath() file as the product.
    std::wstring logText;
    CHECK(cd::ReadFileUtf8(cd::GetLogPath(), logText));
    // Exactly one new line, also across a log rotation (LogLineDelta).
    CHECK_EQ(suspender_test_detail::LogLineDelta(logBefore, logText, needle), 1);

    cd::SetLiveForegroundPidForTests(0);
    cd::SetBeforeSuspendCallForTests(nullptr);
    suspender_test_detail::BeforeSuspendForegroundPidSlot() = 0;
    cd::SetPostSuspendResumeFailForTests(false);
    const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
        suspended.record, std::vector<cd::GameWindow>(), false, cd::ResumeMode::Once);
    CHECK(resumed.result == cd::SuspendResult::Ok);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());
}

void Test_BS23_RememberedParentLinks() {
    Case("BS23 remembered parent links keep an orphan joined to its game, by identity");
    typedef std::map<DWORD, cd::ProcInfo> Table;
    const auto proc = [](Table& t, DWORD pid, DWORD ppid, ULONGLONG created) {
        cd::ProcInfo p;
        p.pid = pid;
        p.ppid = ppid;
        p.creationTime = created;
        t[pid] = p;
    };
    const auto has = [](const std::vector<DWORD>& v, DWORD pid) {
        return std::find(v.begin(), v.end(), pid) != v.end();
    };
    const auto linkOf = [](const cd::ParentLinkMap& links, DWORD pid, ULONGLONG created) {
        const cd::ParentLinkMap::const_iterator it = links.find(cd::ProcessIdentity(pid, created));
        return it == links.end() ? cd::ProcessIdentity(0u, 0ull) : it->second;
    };
    const auto reader = [](const cd::ParentLinkMap& links) {
        return cd::RememberedParentReader(
            [&links](DWORD pid, ULONGLONG created, DWORD& parentPid, ULONGLONG& parentCreated) {
                const cd::ParentLinkMap::const_iterator it =
                    links.find(cd::ProcessIdentity(pid, created));
                if (it == links.end()) return false;
                parentPid = it->second.first;
                parentCreated = it->second.second;
                return true;
            });
    };
    const auto timesOf = [](const Table& t) {
        return [&t](DWORD pid, ULONGLONG& out) {
            const Table::const_iterator it = t.find(pid);
            if (it == t.end()) return false;
            out = it->second.creationTime;
            return true;
        };
    };

    // 5 started game 10, which started launcher 20, which started 30. 40 is unrelated; its parent
    // 99 was never seen.
    Table live1;
    proc(live1, 5u, 4u, 50ull);
    proc(live1, 10u, 5u, 100ull);
    proc(live1, 20u, 10u, 200ull);
    proc(live1, 30u, 20u, 300ull);
    proc(live1, 40u, 99u, 150ull);
    const cd::ParentLinkMap links1 = cd::NextParentLinks(cd::ParentLinkMap(), live1);
    CHECK_EQ(static_cast<int>(links1.size()), 3);   // 10->5, 20->10, 30->20; 5 and 40 have none
    CHECK(linkOf(links1, 30u, 300ull) == cd::ProcessIdentity(20u, 200ull));

    // The launcher exits: 30's link is carried, and 20's is kept because 30's passes through it.
    Table live2 = live1;
    live2.erase(20u);
    const cd::ParentLinkMap links2 = cd::NextParentLinks(links1, live2);
    CHECK_EQ(static_cast<int>(links2.size()), 3);
    CHECK(linkOf(links2, 20u, 200ull) == cd::ProcessIdentity(10u, 100ull));
    CHECK(has(cd::DescendantsOf(live2, links2, 10u), 30u));
    CHECK(!has(cd::DescendantsOf(live2, cd::ParentLinkMap(), 10u), 30u));   // control: no memory
    CHECK(!has(cd::DescendantsOf(live2, links2, 10u), 40u));
    CHECK(!has(cd::DescendantsOf(live2, links2, 40u), 30u));
    // A chain first seen after its middle process exited is never invented.
    CHECK(linkOf(cd::NextParentLinks(cd::ParentLinkMap(), live2), 30u, 300ull) ==
          cd::ProcessIdentity(0u, 0ull));

    // Pid 20 is reused by a newer child of 40: 30 stays the game's, the newcomer is 40's.
    Table live3 = live2;
    proc(live3, 20u, 40u, 400ull);
    const cd::ParentLinkMap links3 = cd::NextParentLinks(links2, live3);
    CHECK(linkOf(links3, 30u, 300ull) == cd::ProcessIdentity(20u, 200ull));
    CHECK(linkOf(links3, 20u, 200ull) == cd::ProcessIdentity(10u, 100ull));
    CHECK(linkOf(links3, 20u, 400ull) == cd::ProcessIdentity(40u, 150ull));
    const std::vector<DWORD> game3 = cd::DescendantsOf(live3, links3, 10u);
    CHECK(has(game3, 30u));
    CHECK(!has(game3, 20u));
    const std::vector<DWORD> other3 = cd::DescendantsOf(live3, links3, 40u);
    CHECK(has(other3, 20u));
    CHECK(!has(other3, 30u));

    // A link naming another parent pid than the table's is not this process's, and is not carried.
    cd::ParentLinkMap forged;
    forged[cd::ProcessIdentity(30u, 300ull)] = cd::ProcessIdentity(10u, 100ull);
    CHECK(!has(cd::DescendantsOf(live2, forged, 10u), 30u));
    CHECK(cd::NextParentLinks(forged, live2).count(cd::ProcessIdentity(30u, 300ull)) == 0u);

    // Expiry: once 30 exits, nothing passes through the exited 20, so its link goes.
    Table live4 = live3;
    live4.erase(30u);
    const cd::ParentLinkMap links4 = cd::NextParentLinks(links3, live4);
    CHECK_EQ(static_cast<int>(links4.size()), 2);   // 10->5 and the newcomer 20->40
    CHECK(linkOf(links4, 20u, 200ull) == cd::ProcessIdentity(0u, 0ull));

    // The suspender's walk over the same chains.
    const std::vector<cd::ProcessParentEntry> table2 = {{5u, 4u}, {10u, 5u}, {30u, 20u}, {40u, 99u}};
    const auto read2 = timesOf(live2);
    CHECK(cd::WalkAncestry(table2, 30u, 10u, 100ull, read2) == cd::Descent::No);   // control
    CHECK(cd::WalkAncestry(table2, 30u, 10u, 100ull, read2, reader(links2)) == cd::Descent::Yes);
    CHECK(cd::WalkAncestry(table2, 30u, 10u, 101ull, read2, reader(links2)) == cd::Descent::No);
    CHECK(cd::WalkAncestry(table2, 30u, 5u, 50ull, read2, reader(links2)) == cd::Descent::Yes);
    CHECK(cd::WalkAncestry(table2, 40u, 10u, 100ull, read2, reader(links2)) == cd::Descent::No);
    CHECK(cd::WalkAncestry(table2, 30u, 10u, 100ull, read2, reader(forged)) == cd::Descent::No);
    // A remembered chain that reaches a live process with no link of its own goes on in the table.
    cd::ParentLinkMap partial = links2;
    partial.erase(cd::ProcessIdentity(10u, 100ull));
    CHECK(cd::WalkAncestry(table2, 30u, 5u, 50ull, read2, reader(partial)) == cd::Descent::Yes);
    // Pid reuse: 20 now names 40's newer child, so the live link reads as a newer parent.
    const std::vector<cd::ProcessParentEntry> table3 = {
        {5u, 4u}, {10u, 5u}, {30u, 20u}, {40u, 99u}, {20u, 40u}};
    const auto read3 = timesOf(live3);
    CHECK(cd::WalkAncestry(table3, 30u, 10u, 100ull, read3) == cd::Descent::No);   // control
    CHECK(cd::WalkAncestry(table3, 30u, 10u, 100ull, read3, reader(links3)) == cd::Descent::Yes);
    CHECK(cd::WalkAncestry(table3, 20u, 10u, 100ull, read3, reader(links3)) == cd::Descent::No);
    CHECK(cd::WalkAncestry(table3, 20u, 40u, 150ull, read3, reader(links3)) == cd::Descent::Yes);

    // Why Take reads every creation time (BS25 proves it does): a reused pid that shows the old
    // process's name and parent pid would, under the old time, be the old process. The memory
    // below holds the game 10, its exited middle 20 and the orphan 30.
    cd::ParentLinkMap memory;
    memory[cd::ProcessIdentity(10u, 100ull)] = cd::ProcessIdentity(5u, 50ull);
    memory[cd::ProcessIdentity(20u, 200ull)] = cd::ProcessIdentity(10u, 100ull);
    memory[cd::ProcessIdentity(30u, 300ull)] = cd::ProcessIdentity(20u, 200ull);
    // (a) The orphan 30 exited; its pid went to a new process of the same name started by an
    // unrelated newer process that now holds pid 20. Under 30's old time it inherits 30's link.
    Table staleChild;
    proc(staleChild, 5u, 4u, 50ull);
    proc(staleChild, 10u, 5u, 100ull);
    proc(staleChild, 20u, 99u, 450ull);
    proc(staleChild, 30u, 20u, 300ull);
    CHECK(has(cd::DescendantsOf(staleChild, cd::NextParentLinks(memory, staleChild), 10u), 30u));   // the hazard
    Table realChild = staleChild;
    realChild[30u].creationTime = 500ull;   // what Take reads
    const cd::ParentLinkMap linksChild = cd::NextParentLinks(memory, realChild);
    CHECK(!has(cd::DescendantsOf(realChild, linksChild, 10u), 30u));
    CHECK(has(cd::DescendantsOf(realChild, linksChild, 20u), 30u));   // it is the new 20's child
    // (b) The game 10 exited and its pid went to a new process of the same name and parent pid; the
    // old game's orphan 30 is still live. Under the old time the new 10 adopts it.
    Table staleRoot;
    proc(staleRoot, 5u, 4u, 50ull);
    proc(staleRoot, 10u, 5u, 100ull);
    proc(staleRoot, 30u, 20u, 300ull);
    CHECK(has(cd::DescendantsOf(staleRoot, cd::NextParentLinks(memory, staleRoot), 10u), 30u));   // the hazard
    Table realRoot = staleRoot;
    realRoot[10u].creationTime = 600ull;
    CHECK(!has(cd::DescendantsOf(realRoot, cd::NextParentLinks(memory, realRoot), 10u), 30u));
    // (c) Both ends live: the new 10 (same name, same parent pid) and the old game's still-live
    // child 20 under pid 10. Under the old time the live edge itself adopts 20; the real time does not.
    Table staleBoth;
    proc(staleBoth, 5u, 4u, 50ull);
    proc(staleBoth, 10u, 5u, 100ull);
    proc(staleBoth, 20u, 10u, 200ull);
    CHECK(has(cd::DescendantsOf(staleBoth, cd::NextParentLinks(memory, staleBoth), 10u), 20u));   // the hazard
    Table realBoth = staleBoth;
    realBoth[10u].creationTime = 600ull;
    const cd::ParentLinkMap linksBoth = cd::NextParentLinks(memory, realBoth);
    CHECK(!has(cd::DescendantsOf(realBoth, linksBoth, 10u), 20u));
    CHECK(linkOf(linksBoth, 20u, 200ull) == cd::ProcessIdentity(10u, 100ull));   // still the old game's
    // An unreadable parent (creation time 0) confirms no live edge, as no link is ever learned with an
    // unreadable end: 0 would otherwise read as older than every child under its pid.
    Table zero;
    proc(zero, 40u, 4u, 0ull);
    proc(zero, 41u, 40u, 410ull);
    const cd::ParentLinkMap zeroLinks = cd::NextParentLinks(cd::ParentLinkMap(), zero);
    CHECK(zeroLinks.empty());
    CHECK(!has(cd::DescendantsOf(zero, zeroLinks, 40u), 41u));
    Table readable = zero;
    readable[40u].creationTime = 400ull;   // control: the same table with the parent readable
    CHECK(has(cd::DescendantsOf(readable, cd::NextParentLinks(cd::ParentLinkMap(), readable), 40u), 41u));
}

void Test_BS25_TakeReadsIdentityAndFailsClosed() {
    Case("BS25 Take reads every creation time, fails closed on a stopped walk, and a late snapshot "
         "keeps the links of its own table");
    struct Reset {
        Reset() {
            cd::SetTakeWalkErrorForTests(false);
            cd::ClearRememberedParentLinksForTests();
        }
        ~Reset() {
            cd::SetTakeWalkErrorForTests(false);
            cd::ClearRememberedParentLinksForTests();
        }
    } reset;
    const DWORD self = GetCurrentProcessId();
    const wchar_t* const sentinel = L"C:\\carried-sentinel.exe";

    cd::ProcessSnapshot first;
    CHECK(first.Take(nullptr, 30, 1, 0));
    const cd::ProcInfo* me = first.Find(self);
    CHECK(me != nullptr && me->creationTime != 0 && !me->fullPath.empty());
    if (me == nullptr || me->creationTime == 0) return;
    const ULONGLONG realTime = me->creationTime;
    const std::wstring realPath = me->fullPath;

    // Control: the same identity carries its path, so a carry is visible here.
    cd::ProcessSnapshot same = first;
    access::Procs(same)[self].fullPath = sentinel;
    cd::ProcessSnapshot afterSame;
    CHECK(afterSame.Take(&same, 30, 1, 0));
    CHECK(afterSame.Find(self) != nullptr && afterSame.Find(self)->fullPath == sentinel);
    // A reused pid as the old fast path saw it: same name, same parent pid, an older creation time,
    // and the CPU% rule off (autoPinPercent 0). Take reads the real time and re-reads the path.
    cd::ProcessSnapshot stale = first;
    access::Procs(stale)[self].creationTime = realTime - 10000000ull;   // one second older
    access::Procs(stale)[self].fullPath = sentinel;
    cd::ProcessSnapshot afterStale;
    CHECK(afterStale.Take(&stale, 30, 1, 0));
    const cd::ProcInfo* again = afterStale.Find(self);
    CHECK(again != nullptr && again->creationTime == realTime);
    CHECK(again != nullptr && again->fullPath == realPath);

    // A walk that stops before the end fails closed: no table, and the memory learns nothing.
    cd::ClearRememberedParentLinksForTests();
    cd::SetTakeWalkErrorForTests(true);
    cd::ProcessSnapshot stopped;
    CHECK(!stopped.Take(nullptr, 30, 1, 0));
    CHECK_EQ(static_cast<int>(stopped.Count()), 0);
    CHECK_EQ(static_cast<int>(cd::RememberedParentLinkCountForTests()), 0);
    cd::SetTakeWalkErrorForTests(false);
    cd::ProcessSnapshot whole;
    CHECK(whole.Take(nullptr, 30, 1, 0));   // control: a whole walk teaches it
    CHECK(cd::RememberedParentLinkCountForTests() > 0u);

    // Order: a table captured before the last one applied does not overwrite it, and the snapshot
    // keeps the links of its own table, not the newer table's.
    cd::ClearRememberedParentLinksForTests();
    std::map<DWORD, cd::ProcInfo> newer;
    std::map<DWORD, cd::ProcInfo> older;
    const auto put = [](std::map<DWORD, cd::ProcInfo>& t, DWORD pid, DWORD ppid, ULONGLONG time) {
        cd::ProcInfo p;
        p.pid = pid;
        p.ppid = ppid;
        p.creationTime = time;
        t[pid] = p;
    };
    put(newer, 5u, 4u, 50ull);
    put(newer, 10u, 5u, 100ull);
    put(newer, 20u, 10u, 200ull);
    put(older, 5u, 4u, 50ull);
    put(older, 10u, 5u, 100ull);
    put(older, 30u, 10u, 300ull);
    const cd::ParentLinkMap applied = cd::ApplyParentLinksForTests(newer, 10ull);
    CHECK(applied.count(cd::ProcessIdentity(20u, 200ull)) == 1u);
    const cd::ParentLinkMap late = cd::ApplyParentLinksForTests(older, 5ull);
    CHECK(late.count(cd::ProcessIdentity(30u, 300ull)) == 1u);   // its own table's link
    CHECK(late.count(cd::ProcessIdentity(20u, 200ull)) == 0u);   // not the newer table's
    DWORD parentPid = 0;
    ULONGLONG parentTime = 0;
    CHECK(cd::FindRememberedParent(20u, 200ull, parentPid, parentTime) && parentPid == 10u &&
          parentTime == 100ull);                                   // the newer table stays applied
    CHECK(!cd::FindRememberedParent(30u, 300ull, parentPid, parentTime));
    cd::ApplyParentLinksForTests(older, 11ull);                    // control: a later one applies
    CHECK(cd::FindRememberedParent(30u, 300ull, parentPid, parentTime));
}

void Test_BS24_OrphanedGrandchildKeepsGameInFront() {
    suspender_test_detail::JournalScope journal;
    Case("BS24 a live grandchild whose middle process exited still keeps its game in front");
    struct Reset {
        Reset() {
            cd::SetLiveForegroundPidForTests(0);
            cd::SetProcessSnapshotFailForTests(false);
            cd::ClearRememberedParentLinksForTests();
        }
        ~Reset() { cd::SetLiveForegroundPidForTests(0); }
    } reset;

    // The "game" runs a launcher (cmd) that starts a 60 s ping in the background, waits about
    // 3 s and exits, leaving that ping orphaned: its parent pid names a process that is gone.
    suspender_test_detail::TestChild game;
    CHECK(game.Launch(L"/d /c cmd.exe /d /c \"start /b ping -n 60 127.0.0.1 >nul & "
                      L"ping -n 4 127.0.0.1 >nul\" & ping -n 60 127.0.0.1 >nul",
                      false));
    if (game.pi.hProcess == nullptr) return;
    const DWORD gamePid = game.pi.dwProcessId;
    ULONGLONG gameCreation = 0;
    CHECK(suspender_test_detail::CreationTime(game.pi.hProcess, gameCreation));

    // Real snapshots, each of which feeds the process-wide parent-link memory, until the launcher
    // has started its pings and exited.
    suspender_test_detail::OwnedProcess owned[6];
    size_t ownedCount = 0;
    const auto own = [&owned, &ownedCount](DWORD pid) {
        if (ownedCount < 6u) owned[ownedCount++].Attach(pid);
    };
    DWORD launcherPid = 0;
    std::vector<DWORD> launcherPings;
    bool launcherGone = false;
    const ULONGLONG deadline = ::GetTickCount64() + 10000ull;
    while (!launcherGone && ::GetTickCount64() < deadline) {
        cd::ProcessSnapshot snap;
        if (snap.Take(nullptr, 30, 1, 0)) {
            if (launcherPid == 0) {
                for (const auto& kv : snap.All()) {
                    if (kv.second.ppid == gamePid && _wcsicmp(kv.second.name.c_str(), L"cmd.exe") == 0) {
                        launcherPid = kv.first;
                        break;
                    }
                }
            } else if (snap.Find(launcherPid) == nullptr) {
                launcherGone = true;
            } else {
                for (const auto& kv : snap.All()) {
                    if (kv.second.ppid == launcherPid &&
                        _wcsicmp(kv.second.name.c_str(), L"PING.EXE") == 0 &&
                        std::find(launcherPings.begin(), launcherPings.end(), kv.first) ==
                            launcherPings.end()) {
                        launcherPings.push_back(kv.first);
                        own(kv.first);
                    }
                }
            }
        }
        if (!launcherGone) ::Sleep(50);
    }

    cd::ProcessSnapshot after;
    CHECK(after.Take(nullptr, 30, 1, 0));
    for (const auto& kv : after.All()) {
        if (kv.second.ppid == gamePid && _wcsicmp(kv.second.name.c_str(), L"PING.EXE") == 0) {
            own(kv.first);   // the game's own ping, so it does not outlive the test
        }
    }
    if (!launcherGone || launcherPings.empty()) {
        std::printf("SKIPPED: BS24 the launcher did not start a ping and exit within 10 seconds\n");
        return;
    }
    DWORD orphanPid = 0;
    ULONGLONG orphanCreation = 0;
    for (size_t i = 0; i < launcherPings.size(); ++i) {
        const cd::ProcInfo* p = after.Find(launcherPings[i]);
        if (p != nullptr && p->ppid == launcherPid) {
            orphanPid = p->pid;
            orphanCreation = p->creationTime;
            break;
        }
    }
    CHECK(orphanPid != 0);
    if (orphanPid == 0) return;
    CHECK(after.Find(launcherPid) == nullptr);   // Toolhelp itself has lost the middle link

    // Both ancestry paths join the orphan to the game through the remembered links.
    CHECK(cd::ProcessDescent(orphanPid, gamePid, gameCreation) == cd::Descent::Yes);
    const std::vector<DWORD> family = after.Descendants(gamePid);
    CHECK(std::find(family.begin(), family.end(), orphanPid) != family.end());
    CHECK(cd::ProcessDescent(gamePid, orphanPid, orphanCreation) == cd::Descent::No);
    CHECK(cd::ProcessDescent(orphanPid, gamePid, gameCreation + 1ull) == cd::Descent::No);

    // With the orphan in front, the game is not paused.
    cd::SetLiveForegroundPidForTests(orphanPid);
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    const cd::SuspendOutcome outcome =
        cd::SuspendProcessSafe(gamePid, gameCreation, L"cmd.exe", L"BS24", options);
    CHECK(outcome.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(gamePid)));
    CHECK(suspender_test_detail::ReadJournal().empty());
    if (outcome.result == cd::SuspendResult::Ok) {
        const cd::ResumeOutcome resumed =
            cd::ResumeProcessSafe(outcome.record, outcome.windows, false, cd::ResumeMode::Once);
        CHECK(resumed.result == cd::SuspendResult::Ok);
    }
    cd::SetLiveForegroundPidForTests(0);

    // Control: without the remembered links the same live chain reads No, and a new snapshot
    // cannot learn it again because the launcher is gone. This is the case the links fix.
    cd::ClearRememberedParentLinksForTests();
    CHECK(cd::ProcessDescent(orphanPid, gamePid, gameCreation) == cd::Descent::No);
    cd::ProcessSnapshot relearn;
    CHECK(relearn.Take(nullptr, 30, 1, 0));
    const std::vector<DWORD> lost = relearn.Descendants(gamePid);
    CHECK(std::find(lost.begin(), lost.end(), orphanPid) == lost.end());
    // And the suspender, which refused above, now pauses the game with the same orphan in front.
    cd::SetLiveForegroundPidForTests(orphanPid);
    const cd::SuspendOutcome control =
        cd::SuspendProcessSafe(gamePid, gameCreation, L"cmd.exe", L"BS24", options);
    cd::SetLiveForegroundPidForTests(0);
    CHECK(control.result == cd::SuspendResult::Ok);
    if (control.result == cd::SuspendResult::Ok) {
        const cd::ResumeOutcome resumedControl =
            cd::ResumeProcessSafe(control.record, control.windows, false, cd::ResumeMode::Once);
        CHECK(resumedControl.result == cd::SuspendResult::Ok);
    }
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(gamePid)));
    CHECK(suspender_test_detail::ReadJournal().empty());
    for (const auto& kv : relearn.All()) {
        if (kv.second.ppid == gamePid && _wcsicmp(kv.second.name.c_str(), L"PING.EXE") == 0) {
            own(kv.first);   // the game's own ping, if it started after the first scan
        }
    }
}

void Test_T9_DescendantForegroundOwners() {
    suspender_test_detail::JournalScope journal;
    Case("T9 descendant foreground owner aborts before suspend");
    suspender_test_detail::TestChild child;
    cd::SetLiveForegroundPidForTests(0);
    cd::SuspendRecord record;
    bool haveRecord = false;
    const auto cleanup = [&]() {
        cd::SetLiveForegroundPidForTests(0);
        if (haveRecord && child.pi.hProcess != nullptr) {
            cd::ResumeProcessSafe(record, std::vector<cd::GameWindow>(), false,
                                  cd::ResumeMode::Once);
            haveRecord = false;
        }
    };

    CHECK(child.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (child.pi.hProcess == nullptr) {
        cleanup();
        return;
    }
    ULONGLONG created = 0;
    CHECK(suspender_test_detail::CreationTime(child.pi.hProcess, created));
    const DWORD fakePid = child.pi.dwProcessId == 0xFFFFFFFFu
                              ? 1u
                              : child.pi.dwProcessId + 1u;
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    options.foregroundOwners.push_back(fakePid);
    cd::SetLiveForegroundPidForTests(fakePid);
    const cd::SuspendOutcome foreground = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"T9 descendant", options);
    CHECK(foreground.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    options.foregroundOwners.clear();
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        child.pi.dwProcessId, created, L"cmd.exe", L"T9 descendant", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result == cd::SuspendResult::Ok) {
        record = suspended.record;
        haveRecord = true;
        CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
        const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
            record, suspended.windows, false, cd::ResumeMode::Once);
        CHECK(resumed.result == cd::SuspendResult::Ok);
        if (resumed.result == cd::SuspendResult::Ok &&
            !cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId))) {
            haveRecord = false;
        }
        CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(child.pi.dwProcessId)));
        CHECK(suspender_test_detail::ReadJournal().empty());
    }
    cleanup();
}

// Council round 19, 2026-12-10: the game's OTHER matched processes count for the foreground
// check. The target is child A; the "sibling" root is this test process, and child B (its child,
// not A's) is put in front. Without a root covering B the suspend proceeds - the gap round 19 found.
void Test_T9b_SiblingRootForegroundOwners() {
    suspender_test_detail::JournalScope journal;
    Case("T9b another process of the game, or its child, in front aborts before suspend (matched live)");
    suspender_test_detail::TestChild target;
    suspender_test_detail::TestChild sibling;
    cd::SetLiveForegroundPidForTests(0);
    cd::SuspendRecord record;
    bool haveRecord = false;
    const auto cleanup = [&]() {
        cd::SetLiveForegroundPidForTests(0);
        if (haveRecord && target.pi.hProcess != nullptr) {
            cd::ResumeProcessSafe(record, std::vector<cd::GameWindow>(), false,
                                  cd::ResumeMode::Once);
            haveRecord = false;
        }
    };

    CHECK(target.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    CHECK(sibling.Launch(L"/c ping -n 60 127.0.0.1 >nul", false));
    if (target.pi.hProcess == nullptr || sibling.pi.hProcess == nullptr) {
        cleanup();
        return;
    }
    ULONGLONG targetCreated = 0;
    CHECK(suspender_test_detail::CreationTime(target.pi.hProcess, targetCreated));
    const DWORD targetPid = target.pi.dwProcessId;
    const DWORD siblingPid = sibling.pi.dwProcessId;
    const DWORD self = ::GetCurrentProcessId();

    // The game's processes, read by the matcher at each check: a pid added AFTER the options
    // were built still counts, as a process the game starts after the engine's last tick does
    // (Council round 19b).
    std::vector<DWORD> gamePids;
    gamePids.push_back(targetPid);
    std::vector<std::wstring> namesSeen;
    cd::SuspendOptions options;
    options.minimize = false;
    options.lowerPriority = false;
    options.isGameProcess = [&gamePids, &namesSeen, siblingPid](DWORD pid,
                                                                const std::wstring& name) {
        if (pid == siblingPid) namesSeen.push_back(name);
        for (size_t i = 0; i < gamePids.size(); ++i) {
            if (gamePids[i] == pid) return true;
        }
        return false;
    };

    // 1. Another process of the game in front, added after the options were built.
    gamePids.push_back(siblingPid);
    cd::SetLiveForegroundPidForTests(siblingPid);
    const cd::SuspendOutcome siblingFront = cd::SuspendProcessSafe(
        targetPid, targetCreated, L"cmd.exe", L"T9b sibling", options);
    CHECK(siblingFront.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(targetPid)));
    // The matcher is given each process's basename from the same table.
    CHECK(!namesSeen.empty() && cd::IEquals(namesSeen[0], L"cmd.exe"));

    // 2. A CHILD of a process of the game in front: B descends from this test process, not from A.
    gamePids.clear();
    gamePids.push_back(targetPid);
    gamePids.push_back(self);
    const cd::SuspendOutcome childFront = cd::SuspendProcessSafe(
        targetPid, targetCreated, L"cmd.exe", L"T9b sibling", options);
    CHECK(childFront.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(targetPid)));
    CHECK(suspender_test_detail::ReadJournal().empty());

    // 3. Only the target belongs to the game: B in front is neither the game nor a child of it,
    //    so the suspend proceeds.
    gamePids.clear();
    gamePids.push_back(targetPid);
    const cd::SuspendOutcome suspended = cd::SuspendProcessSafe(
        targetPid, targetCreated, L"cmd.exe", L"T9b sibling", options);
    CHECK(suspended.result == cd::SuspendResult::Ok);
    if (suspended.result == cd::SuspendResult::Ok) {
        record = suspended.record;
        haveRecord = true;
        CHECK(cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(targetPid)));
        const cd::ResumeOutcome resumed = cd::ResumeProcessSafe(
            record, suspended.windows, false, cd::ResumeMode::Once);
        CHECK(resumed.result == cd::SuspendResult::Ok);
        if (resumed.result == cd::SuspendResult::Ok &&
            !cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(targetPid))) {
            haveRecord = false;
        }
        CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(targetPid)));
        CHECK(suspender_test_detail::ReadJournal().empty());
    }

    // 4. A table that cannot be read counts as in front.
    gamePids.push_back(self);
    cd::SetProcessSnapshotFailForTests(true);
    const cd::SuspendOutcome noTable = cd::SuspendProcessSafe(
        targetPid, targetCreated, L"cmd.exe", L"T9b sibling", options);
    cd::SetProcessSnapshotFailForTests(false);
    CHECK(noTable.result == cd::SuspendResult::Foreground);
    CHECK(!cd::ThreadsMostlySuspended(cd::QueryThreadSuspendState(targetPid)));
    cleanup();
}
