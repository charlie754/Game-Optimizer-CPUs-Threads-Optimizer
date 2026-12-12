// Game Optimizer - the Win32 background-game suspender and its crash journal.
#define WIN32_LEAN_AND_MEAN
#include "suspender.h"

#include "procwatch.h"
#include "util.h"

#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

namespace cd {

namespace {

using NtSuspendProcessFn = LONG(NTAPI*)(HANDLE);
using NtResumeProcessFn = LONG(NTAPI*)(HANDLE);
using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

const LONG kStatusInfoLengthMismatch = static_cast<LONG>(0xC0000004L);
const size_t kInitialSystemInfoBytes = 1024u * 1024u;
const size_t kMaxSystemInfoBytes = 64u * 1024u * 1024u;

struct NativeApi {
    NtSuspendProcessFn suspend = nullptr;
    NtResumeProcessFn resume = nullptr;
    NtQuerySystemInformationFn query = nullptr;
};

BOOL CALLBACK ResolveNativeApi(PINIT_ONCE, PVOID parameter, PVOID*) {
    NativeApi* api = static_cast<NativeApi*>(parameter);
    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) return TRUE;

    api->suspend = reinterpret_cast<NtSuspendProcessFn>(
        ::GetProcAddress(ntdll, "NtSuspendProcess"));
    api->resume = reinterpret_cast<NtResumeProcessFn>(
        ::GetProcAddress(ntdll, "NtResumeProcess"));
    api->query = reinterpret_cast<NtQuerySystemInformationFn>(
        ::GetProcAddress(ntdll, "NtQuerySystemInformation"));
    return TRUE;
}

NativeApi& Native() {
    static NativeApi* api = new NativeApi();
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    ::InitOnceExecuteOnce(&once, ResolveNativeApi, api, nullptr);
    return *api;
}

class Handle {
public:
    explicit Handle(HANDLE value = nullptr) : value_(value) {}
    ~Handle() {
        if (value_ != nullptr) ::CloseHandle(value_);
    }

    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value_(other.value_) { other.value_ = nullptr; }
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) {
            if (value_ != nullptr) ::CloseHandle(value_);
            value_ = other.value_;
            other.value_ = nullptr;
        }
        return *this;
    }

    HANDLE get() const { return value_; }
    bool valid() const { return value_ != nullptr && value_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE value_;
};

struct JournalLock {
    CRITICAL_SECTION cs;
    JournalLock() { ::InitializeCriticalSection(&cs); }
};

JournalLock& TheJournalLock() {
    // Deliberately leaked: shutdown reaches this lock while the process is still on the
    // wWinMain stack. A CRT destructor must never race a later function-local static teardown.
    static JournalLock* lock = new JournalLock();
    return *lock;
}

class JournalGuard {
public:
    JournalGuard() : cs_(&TheJournalLock().cs) { ::EnterCriticalSection(cs_); }
    ~JournalGuard() { ::LeaveCriticalSection(cs_); }

    JournalGuard(const JournalGuard&) = delete;
    JournalGuard& operator=(const JournalGuard&) = delete;

private:
    CRITICAL_SECTION* cs_;
};

#ifdef CD_TESTS
std::wstring& TestJournalPathSlot() {
    // The seam is also deliberately leaked so a late test shutdown cannot destroy it first.
    static std::wstring* path = new std::wstring();
    return *path;
}

std::atomic<bool>& TestCreationTimeReadableSlot() {
    static std::atomic<bool>* readable = new std::atomic<bool>(true);
    return *readable;
}

std::atomic<bool>& TestImageNameReadableSlot() {
    static std::atomic<bool>* readable = new std::atomic<bool>(true);
    return *readable;
}

std::atomic<bool>& TestForceExtraResumeFailSlot() {
    static std::atomic<bool>* fail = new std::atomic<bool>(false);
    return *fail;
}

std::atomic<bool>& TestPostSuspendResumeFailSlot() {
    static std::atomic<bool>* fail = new std::atomic<bool>(false);
    return *fail;
}

std::atomic<DWORD>& TestLiveForegroundPidSlot() {
    static std::atomic<DWORD>* pid = new std::atomic<DWORD>(0);
    return *pid;
}

std::atomic<bool>& TestProcessSnapshotFailSlot() {
    static std::atomic<bool>* fail = new std::atomic<bool>(false);
    return *fail;
}

std::atomic<bool>& TestProcessEnumerationErrorSlot() {
    static std::atomic<bool>* fail = new std::atomic<bool>(false);
    return *fail;
}

void (*&TestBeforeSuspendCallSlot())() {
    static void (*fn)() = nullptr;
    return fn;
}
#endif

std::wstring JournalPath() {
#ifdef CD_TESTS
    const std::wstring& testPath = TestJournalPathSlot();
    if (!testPath.empty()) return testPath;
#endif
    const std::wstring dir = GetConfigDir();
    if (dir.empty()) return std::wstring();
    return dir + L"\\suspended.journal";
}

bool ParseDecimalU64(const std::wstring& text, ULONGLONG& out) {
    if (text.empty() || text.size() > 20) return false;
    ULONGLONG value = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (c < L'0' || c > L'9') return false;
        const ULONGLONG digit = static_cast<ULONGLONG>(c - L'0');
        if (value > (std::numeric_limits<ULONGLONG>::max() - digit) / 10ull) return false;
        value = value * 10ull + digit;
    }
    out = value;
    return true;
}

bool ParseHexDword(const std::wstring& text, DWORD& out) {
    if (text.empty() || text.size() > 8) return false;
    DWORD value = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        DWORD digit = 0;
        if (c >= L'0' && c <= L'9') digit = static_cast<DWORD>(c - L'0');
        else if (c >= L'a' && c <= L'f') digit = static_cast<DWORD>(c - L'a' + 10);
        else if (c >= L'A' && c <= L'F') digit = static_cast<DWORD>(c - L'A' + 10);
        else return false;
        if (value > (std::numeric_limits<DWORD>::max() - digit) / 16u) return false;
        value = value * 16u + digit;
    }
    out = value;
    return true;
}

std::wstring DecimalU64(ULONGLONG value) {
    wchar_t buffer[32] = {};
    swprintf_s(buffer, _countof(buffer), L"%llu", value);
    return std::wstring(buffer);
}

std::wstring HexDword(DWORD value) {
    wchar_t buffer[16] = {};
    swprintf_s(buffer, _countof(buffer), L"%lX", static_cast<unsigned long>(value));
    return std::wstring(buffer);
}

std::wstring SanitizeField(const std::wstring& text) {
    std::wstring out = text;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == L'\t' || out[i] == L'\r' || out[i] == L'\n') out[i] = L' ';
    }
    return out;
}

std::vector<std::wstring> SplitFields(const std::wstring& line) {
    std::vector<std::wstring> fields;
    size_t start = 0;
    for (;;) {
        const size_t tab = line.find(L'\t', start);
        if (tab == std::wstring::npos) {
            fields.push_back(line.substr(start));
            return fields;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

struct JournalContents {
    FileReadResult status = FileReadResult::Missing;
    std::vector<SuspendRecord> records;
};

JournalContents ReadJournalLocked() {
    JournalContents contents;
    std::wstring text;
    contents.status = ReadFileUtf8Checked(JournalPath(), text);
    if (contents.status == FileReadResult::Ok) contents.records = ParseSuspendJournal(text);
    return contents;
}

bool WriteJournalLocked(const std::vector<SuspendRecord>& records) {
    return WriteFileUtf8Atomic(JournalPath(), SerializeSuspendJournal(records));
}

bool CreationTimeOnHandle(HANDLE process, ULONGLONG& out) {
#ifdef CD_TESTS
    if (!TestCreationTimeReadableSlot().load(std::memory_order_relaxed)) {
        ::SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }
#endif
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!::GetProcessTimes(process, &created, &exited, &kernel, &user)) return false;
    out = (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) |
          static_cast<ULONGLONG>(created.dwLowDateTime);
    return out != 0;
}

bool ProcessIsActive(HANDLE process) {
    DWORD exitCode = 0;
    return ::GetExitCodeProcess(process, &exitCode) != FALSE && exitCode == STILL_ACTIVE;
}

DWORD LiveForegroundPid() {
#ifdef CD_TESTS
    const DWORD testPid = TestLiveForegroundPidSlot().load(std::memory_order_relaxed);
    if (testPid != 0) return testPid;
#endif
    return GetForegroundPid();
}

bool ReadProcessCreationTime(DWORD pid, ULONGLONG& out) {
    Handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid()) return false;
    return CreationTimeOnHandle(process.get(), out);
}

bool CaptureProcessTable(std::vector<ProcessParentEntry>& parents,
                         std::vector<std::wstring>* names);

static bool TargetOwnsForeground(DWORD pid, ULONGLONG creationTime,
                                 const SuspendOptions& options) {
    const DWORD foregroundPid = LiveForegroundPid();
    if (foregroundPid == 0) return false;
    if (foregroundPid == pid) return true;
    const std::vector<DWORD>& owners = options.foregroundOwners;
    for (size_t i = 0; i < owners.size(); ++i) {
        if (owners[i] == foregroundPid) return true;
    }
    if (!options.isGameProcess) return ProcessDescendsFrom(foregroundPid, pid, creationTime);

    // One process table for the target and every process of the game, matched NOW: a
    // launcher's game window can belong to a child of a process other than the one being
    // paused, and that process may have started after the engine's last tick (Council rounds
    // 19 and 19b, 2026-12-10). Every doubt counts as in front: a table that could not be read
    // whole, or a tree walk that could not finish (Unknown).
    std::vector<ProcessParentEntry> parents;
    std::vector<std::wstring> names;
    if (!CaptureProcessTable(parents, &names)) return true;
    if (WalkAncestry(parents, foregroundPid, pid, creationTime, ReadProcessCreationTime,
                     FindRememberedParent) != Descent::No) {
        return true;
    }
    for (size_t i = 0; i < parents.size(); ++i) {
        const DWORD candidate = parents[i].pid;
        if (candidate == 0 || candidate == 4 || candidate == pid) continue;
        if (!options.isGameProcess(candidate, names[i])) continue;
        if (candidate == foregroundPid) return true;
        // Unreadable: the walk then meets an ancestor whose time it cannot read and answers
        // Unknown, which counts as in front.
        ULONGLONG candidateTime = 0;
        ReadProcessCreationTime(candidate, candidateTime);
        if (WalkAncestry(parents, foregroundPid, candidate, candidateTime,
                         ReadProcessCreationTime, FindRememberedParent) != Descent::No) {
            return true;
        }
    }
    return false;
}

bool WindowBelongsTo(HWND window, DWORD pid) {
    DWORD owner = 0;
    ::GetWindowThreadProcessId(window, &owner);
    return owner == pid;
}

bool NeedsMinimize(HWND window, DWORD pid) {
    return WindowBelongsTo(window, pid) && ::IsWindowVisible(window) && !::IsIconic(window);
}

// Looked up again at every call: a game can open another window while the first ones go down.
bool AnyWindowOnScreen(DWORD pid) {
    const std::vector<GameWindow> current = EnumGameWindows(pid);
    return std::any_of(current.begin(), current.end(), [&](const GameWindow& window) {
        return NeedsMinimize(window.hwnd, pid);
    });
}

void RestoreMinimizedWindows(const std::vector<HWND>& requests, DWORD pid) {
    for (HWND window : requests) {
        if (WindowBelongsTo(window, pid)) {
            ::ShowWindowAsync(window, SW_RESTORE);
        }
    }
}

DWORD WaitForPauseDelay(HANDLE cancelEvent, DWORD waitMs) {
    if (cancelEvent == nullptr) {
        if (waitMs != 0) ::Sleep(waitMs);
        return ERROR_SUCCESS;
    }
    const DWORD result = ::WaitForSingleObject(cancelEvent, waitMs);
    if (result == WAIT_TIMEOUT) return ERROR_SUCCESS;
    return result == WAIT_OBJECT_0 ? ERROR_CANCELLED : ::GetLastError();
}

DWORD MinimizeAndSettle(const std::vector<GameWindow>& windows, DWORD pid,
                        const SuspendOptions& options, std::vector<HWND>& requests) {
    for (const GameWindow& window : windows) {
        if (window.wasIconic || !NeedsMinimize(window.hwnd, pid)) continue;
        if (::ShowWindowAsync(window.hwnd, SW_MINIMIZE)) {
            requests.push_back(window.hwnd);
        } else if (NeedsMinimize(window.hwnd, pid)) {
            return ERROR_NOT_READY;
        }
    }

    // A posted request only proves delivery to the UI queue. Start the configured settle delay
    // after the game window leaves the screen. Bound the wait so a hung game cannot stall shutdown.
    const ULONGLONG deadline = ::GetTickCount64() + 1000;
    while (AnyWindowOnScreen(pid)) {
        // The user went back to the game: stop at once instead of holding the watcher.
        if (LiveForegroundPid() == pid) return ERROR_CANCELLED;
        const ULONGLONG now = ::GetTickCount64();
        if (now >= deadline) return ERROR_TIMEOUT;
        const DWORD error = WaitForPauseDelay(options.cancelEvent,
            static_cast<DWORD>((std::min)(deadline - now, 10ull)));
        if (error != ERROR_SUCCESS) return error;
    }

    const DWORD waitMs = options.minimizeWaitMs <= 0
                             ? 0u : static_cast<DWORD>(options.minimizeWaitMs);
    const DWORD error = WaitForPauseDelay(options.cancelEvent, waitMs);
    if (error != ERROR_SUCCESS) return error;
    return AnyWindowOnScreen(pid) ? ERROR_NOT_READY : ERROR_SUCCESS;
}

SuspendOutcome FinishSuspend(DWORD pid, const std::wstring& exe, SuspendOutcome outcome) {
    LogLine(L"suspend: pid %lu (%s): %s err=%lu nt=%ld",
            static_cast<unsigned long>(pid), exe.c_str(), SuspendResultName(outcome.result),
            static_cast<unsigned long>(outcome.lastError), static_cast<long>(outcome.ntStatus));
    return outcome;
}

ResumeOutcome FinishResume(const SuspendRecord& record, ResumeOutcome outcome) {
    LogLine(L"resume: pid %lu (%s): %s calls=%d err=%lu nt=%ld",
            static_cast<unsigned long>(record.pid), record.exeName.c_str(),
            SuspendResultName(outcome.result), outcome.resumeCalls,
            static_cast<unsigned long>(outcome.lastError), static_cast<long>(outcome.ntStatus));
    return outcome;
}

#pragma pack(push, 1)
struct RawSystemProcessInformation {
    ULONG nextEntryOffset;
    ULONG numberOfThreads;
    BYTE reserved[0x48];
    ULONGLONG uniqueProcessId;
    BYTE tail[0xA8];
};

struct RawSystemThreadInformation {
    BYTE reserved[0x44];
    ULONG threadState;
    ULONG waitReason;
    BYTE tail[0x04];
};
#pragma pack(pop)

static_assert(sizeof(RawSystemProcessInformation) == 0x100,
              "SYSTEM_PROCESS_INFORMATION x64 size changed");
static_assert(offsetof(RawSystemProcessInformation, numberOfThreads) == 0x04,
              "SYSTEM_PROCESS_INFORMATION thread count offset changed");
static_assert(offsetof(RawSystemProcessInformation, uniqueProcessId) == 0x50,
              "SYSTEM_PROCESS_INFORMATION pid offset changed");
static_assert(sizeof(RawSystemThreadInformation) == 0x50,
              "SYSTEM_THREAD_INFORMATION x64 size changed");
static_assert(offsetof(RawSystemThreadInformation, threadState) == 0x44,
              "SYSTEM_THREAD_INFORMATION state offset changed");
static_assert(offsetof(RawSystemThreadInformation, waitReason) == 0x48,
              "SYSTEM_THREAD_INFORMATION wait reason offset changed");

struct EnumWindowsContext {
    DWORD pid;
    std::vector<GameWindow>* windows;
};

BOOL CALLBACK CollectGameWindow(HWND hwnd, LPARAM parameter) {
    EnumWindowsContext* context = reinterpret_cast<EnumWindowsContext*>(parameter);
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    if (pid != context->pid) return TRUE;
    if (!::IsWindowVisible(hwnd) && !::IsIconic(hwnd)) return TRUE;
    wchar_t caption[2] = {};
    if (::GetWindowTextW(hwnd, caption, _countof(caption)) <= 0) return TRUE;

    GameWindow window;
    window.hwnd = hwnd;
    window.wasIconic = ::IsIconic(hwnd) != FALSE;
    context->windows->push_back(window);
    return TRUE;
}

}  // namespace

namespace {

bool TableParent(const std::vector<ProcessParentEntry>& table, DWORD pid, DWORD& parentPid) {
    for (size_t i = 0; i < table.size(); ++i) {
        if (table[i].pid == pid) {
            parentPid = table[i].parentPid;
            return true;
        }
    }
    return false;
}

}  // namespace

Descent WalkAncestry(const std::vector<ProcessParentEntry>& table, DWORD pid,
                    DWORD ancestorPid, ULONGLONG ancestorCreationTime,
                    const std::function<bool(DWORD, ULONGLONG&)>& readCreationTime,
                    const RememberedParentReader& rememberedParent) {
    if (pid == 0 || ancestorPid == 0 || pid == ancestorPid) return Descent::No;

    std::vector<DWORD> visited;
    visited.reserve(32u);
    DWORD childPid = pid;
    // While set, childPid names the identity (childPid, rememberedTime) reached through a
    // remembered link: a process that has exited, or whose pid now names a newer process.
    bool onRemembered = false;
    ULONGLONG rememberedTime = 0;
    for (size_t step = 0; step < 32u; ++step) {
        if (childPid == 0 || childPid == 4) return Descent::No;
        if (std::find(visited.begin(), visited.end(), childPid) != visited.end()) {
            return Descent::Unknown;
        }
        visited.push_back(childPid);

        if (onRemembered) {
            DWORD nextPid = 0;
            ULONGLONG nextTime = 0;
            if (rememberedParent && rememberedParent(childPid, rememberedTime, nextPid, nextTime)) {
                if (nextPid == ancestorPid) {
                    return nextTime == ancestorCreationTime ? Descent::Yes : Descent::No;
                }
                rememberedTime = nextTime;
                childPid = nextPid;
                continue;
            }
            // No link of its own: the chain continues in the live table only when this identity
            // is the live process at that pid.
            DWORD unusedParent = 0;
            ULONGLONG liveTime = 0;
            if (!TableParent(table, childPid, unusedParent) ||
                !readCreationTime(childPid, liveTime) || liveTime != rememberedTime) {
                return Descent::No;
            }
            onRemembered = false;
        }

        DWORD parentPid = 0;
        const bool found = TableParent(table, childPid, parentPid);
        if (!found || parentPid == 0 || parentPid == 4) return Descent::No;

        ULONGLONG childCreationTime = 0;
        ULONGLONG parentCreationTime = 0;
        const bool childReadable = readCreationTime(childPid, childCreationTime);
        const bool parentReadable = readCreationTime(parentPid, parentCreationTime);
        const bool parentNewer =
            childReadable && parentReadable && parentCreationTime > childCreationTime;
        DWORD unusedGrandparent = 0;
        const bool parentGone =
            parentPid != ancestorPid && !TableParent(table, parentPid, unusedGrandparent);
        if ((parentNewer || parentGone) && childReadable && rememberedParent) {
            DWORD linkPid = 0;
            ULONGLONG linkTime = 0;
            if (rememberedParent(childPid, childCreationTime, linkPid, linkTime) &&
                linkPid == parentPid) {
                if (linkPid == ancestorPid) {
                    return linkTime == ancestorCreationTime ? Descent::Yes : Descent::No;
                }
                onRemembered = true;
                rememberedTime = linkTime;
                childPid = linkPid;
                continue;
            }
        }
        if (parentNewer) return Descent::No;
        if (parentPid == ancestorPid) {
            if (!parentReadable) return Descent::Unknown;
            return parentCreationTime == ancestorCreationTime ? Descent::Yes : Descent::No;
        }
        childPid = parentPid;
    }
    return Descent::Unknown;
}

// One Toolhelp process table: (pid, parent pid) per process and, when `names` is not null, each
// process's basename at the same index. False when the walk could not start or stopped before
// the end: a partial table is not the whole tree, so every caller fails closed. In the same
// unnamed namespace as its declaration above TargetOwnsForeground.
namespace {
bool CaptureProcessTable(std::vector<ProcessParentEntry>& parents,
                         std::vector<std::wstring>* names) {
#ifdef CD_TESTS
    if (TestProcessSnapshotFailSlot().load(std::memory_order_relaxed)) return false;
#endif
    Handle snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot.valid()) return false;

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (::Process32FirstW(snapshot.get(), &entry) == FALSE) return false;
    do {
        ProcessParentEntry parent = {entry.th32ProcessID, entry.th32ParentProcessID};
        parents.push_back(parent);
        if (names != nullptr) names->push_back(entry.szExeFile);
#ifdef CD_TESTS
        if (TestProcessEnumerationErrorSlot().load(std::memory_order_relaxed) &&
            parents.size() == 1u) {
            ::SetLastError(ERROR_ACCESS_DENIED);
            break;
        }
#endif
    } while (::Process32NextW(snapshot.get(), &entry) != FALSE);
    return ::GetLastError() == ERROR_NO_MORE_FILES;
}
}  // namespace

Descent ProcessDescent(DWORD pid, DWORD ancestorPid, ULONGLONG ancestorCreationTime) {
    if (pid == 0 || ancestorPid == 0 || pid == ancestorPid) return Descent::No;
    std::vector<ProcessParentEntry> parents;
    if (!CaptureProcessTable(parents, nullptr)) return Descent::Unknown;
    return WalkAncestry(parents, pid, ancestorPid, ancestorCreationTime,
                        ReadProcessCreationTime, FindRememberedParent);
}

bool ProcessDescendsFrom(DWORD pid, DWORD ancestorPid, ULONGLONG ancestorCreationTime) {
    return ProcessDescent(pid, ancestorPid, ancestorCreationTime) != Descent::No;
}

SuspendResult OpenFailureResult(DWORD error) {
    if (error == ERROR_ACCESS_DENIED) return SuspendResult::AccessDenied;
    if (error == ERROR_INVALID_PARAMETER) return SuspendResult::Gone;
    return SuspendResult::OpenFailed;
}

std::wstring SerializeSuspendJournal(const std::vector<SuspendRecord>& records) {
    std::wstring text;
    for (size_t i = 0; i < records.size(); ++i) {
        const SuspendRecord& record = records[i];
        text += L"S1\t";
        text += DecimalU64(static_cast<ULONGLONG>(record.pid));
        text += L"\t";
        text += DecimalU64(record.creationTime);
        text += L"\t";
        text += HexDword(record.originalPriority);
        text += L"\t";
        text += record.priorityLowered ? L"1" : L"0";
        text += L"\t";
        text += record.minimizedByUs ? L"1" : L"0";
        text += L"\t";
        text += SanitizeField(record.exeName);
        text += L"\t";
        text += SanitizeField(record.profile);
        text += L"\r\n";
    }
    return text;
}

std::vector<SuspendRecord> ParseSuspendJournal(const std::wstring& text) {
    std::vector<SuspendRecord> records;
    size_t position = 0;
    while (position < text.size()) {
        const size_t newline = text.find(L'\n', position);
        std::wstring line;
        if (newline == std::wstring::npos) {
            line = text.substr(position);
            position = text.size();
        } else {
            line = text.substr(position, newline - position);
            position = newline + 1;
        }
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.empty()) continue;

        const std::vector<std::wstring> fields = SplitFields(line);
        if (fields.size() != 8 || fields[0] != L"S1") continue;

        ULONGLONG pidValue = 0;
        ULONGLONG creation = 0;
        DWORD priority = 0;
        if (!ParseDecimalU64(fields[1], pidValue) || pidValue == 0 || pidValue > 0xFFFFFFFFull)
            continue;
        if (!ParseDecimalU64(fields[2], creation) || creation == 0) continue;
        if (!ParseHexDword(fields[3], priority)) continue;
        if ((fields[4] != L"0" && fields[4] != L"1") ||
            (fields[5] != L"0" && fields[5] != L"1")) continue;

        SuspendRecord record;
        record.pid = static_cast<DWORD>(pidValue);
        record.creationTime = creation;
        record.originalPriority = priority;
        record.priorityLowered = fields[4] == L"1";
        record.minimizedByUs = fields[5] == L"1";
        record.exeName = fields[6];
        record.profile = fields[7];
        records.push_back(record);
    }
    return records;
}

bool SuspendJournalAdd(const SuspendRecord& record) {
    if (record.pid == 0 || record.creationTime == 0) return false;

    JournalGuard guard;
    JournalContents contents = ReadJournalLocked();
    if (contents.status == FileReadResult::Unreadable) return false;

    bool replaced = false;
    for (size_t i = 0; i < contents.records.size(); ++i) {
        if (contents.records[i].pid == record.pid &&
            contents.records[i].creationTime == record.creationTime) {
            contents.records[i] = record;
            replaced = true;
            break;
        }
    }
    if (!replaced) contents.records.push_back(record);
    return WriteJournalLocked(contents.records);
}

bool SuspendJournalRemove(DWORD pid, ULONGLONG creationTime) {
    if (pid == 0 || creationTime == 0) return false;

    JournalGuard guard;
    JournalContents contents = ReadJournalLocked();
    if (contents.status == FileReadResult::Unreadable) return false;

    std::vector<SuspendRecord> kept;
    kept.reserve(contents.records.size());
    bool found = false;
    for (size_t i = 0; i < contents.records.size(); ++i) {
        if (contents.records[i].pid == pid && contents.records[i].creationTime == creationTime) {
            found = true;
        } else {
            kept.push_back(contents.records[i]);
        }
    }
    if (!found) return true;
    return WriteJournalLocked(kept);
}

std::vector<SuspendRecord> SuspendJournalRead(bool* readable) {
    JournalGuard guard;
    const JournalContents contents = ReadJournalLocked();
    if (readable) *readable = contents.status != FileReadResult::Unreadable;
    return contents.records;
}

int RecoverSuspendedFromJournal() {
    JournalGuard guard;
    JournalContents contents = ReadJournalLocked();
    if (contents.status == FileReadResult::Unreadable) {
        LogLine(L"suspend-recovery: FAILED journal unreadable");
        return 0;
    }
    if (contents.records.empty()) return 0;

    std::vector<SuspendRecord> keep;
    keep.reserve(contents.records.size());
    int resumed = 0;
    NativeApi& api = Native();

    for (size_t i = 0; i < contents.records.size(); ++i) {
        const SuspendRecord& record = contents.records[i];
        bool keepRecord = false;
        std::wstring reason;

        if (record.pid == 0 || record.creationTime == 0 || api.resume == nullptr) {
            keepRecord = true;
            reason = api.resume == nullptr ? L"ApiUnavailable" : L"IdentityMismatch";
        } else {
            ::SetLastError(ERROR_SUCCESS);
            Handle process(::OpenProcess(PROCESS_SUSPEND_RESUME |
                                             PROCESS_QUERY_LIMITED_INFORMATION,
                                         FALSE, record.pid));
            const DWORD openError = process.valid() ? ERROR_SUCCESS : ::GetLastError();
            if (!process.valid()) {
                if (openError == ERROR_INVALID_PARAMETER) {
                    reason = L"process gone";
                } else {
                    keepRecord = true;
                    reason = openError == ERROR_ACCESS_DENIED ? L"AccessDenied" : L"open failed";
                }
            } else if (!ProcessIsActive(process.get())) {
                reason = L"process gone";
            } else {
                ULONGLONG liveCreation = 0;
                if (!CreationTimeOnHandle(process.get(), liveCreation)) {
                    keepRecord = true;
                    reason = L"creation time unreadable";
                } else if (liveCreation != record.creationTime) {
                    reason = L"pid recycled";
                } else {
                    const LONG status = api.resume(process.get());
                    if (status != 0) {
                        keepRecord = true;
                        reason = L"NtResumeProcess failed";
                    } else {
                        ++resumed;
                        if (record.priorityLowered) {
                            const DWORD restorePriority = record.originalPriority == 0
                                                               ? NORMAL_PRIORITY_CLASS
                                                               : record.originalPriority;
                            Handle priority(::OpenProcess(PROCESS_SET_INFORMATION |
                                                              PROCESS_QUERY_LIMITED_INFORMATION,
                                                          FALSE, record.pid));
                            if (!priority.valid()) {
                                LogLine(L"suspend-recovery: priority restore open failed pid %lu error %lu",
                                        static_cast<unsigned long>(record.pid),
                                        static_cast<unsigned long>(::GetLastError()));
                            } else if (::SetPriorityClass(priority.get(), restorePriority) == FALSE) {
                                LogLine(L"suspend-recovery: priority restore failed pid %lu error %lu",
                                        static_cast<unsigned long>(record.pid),
                                        static_cast<unsigned long>(::GetLastError()));
                            }
                        }
                    }
                }
            }
        }

        if (keepRecord) {
            keep.push_back(record);
            LogLine(L"suspend-recovery: FAILED pid %lu (%s): %s",
                    static_cast<unsigned long>(record.pid), record.exeName.c_str(), reason.c_str());
        } else if (reason == L"process gone" || reason == L"pid recycled") {
            LogLine(L"suspend-recovery: dropped pid %lu (%s): %s",
                    static_cast<unsigned long>(record.pid), record.exeName.c_str(), reason.c_str());
        } else {
            LogLine(L"suspend-recovery: resumed pid %lu (%s)",
                    static_cast<unsigned long>(record.pid), record.exeName.c_str());
        }
    }

    WriteJournalLocked(keep);
    return resumed;
}

#ifdef CD_TESTS
void SuspendJournalSetPathForTests(const std::wstring& path) {
    JournalGuard guard;
    TestJournalPathSlot() = path;
}

void SetCreationTimeReadableForTests(bool readable) {
    TestCreationTimeReadableSlot().store(readable, std::memory_order_relaxed);
}

void SetImageNameReadableForTests(bool readable) {
    TestImageNameReadableSlot().store(readable, std::memory_order_relaxed);
}

void SetForceExtraResumeFailForTests(bool fail) {
    TestForceExtraResumeFailSlot().store(fail, std::memory_order_relaxed);
}

void SetPostSuspendResumeFailForTests(bool fail) {
    TestPostSuspendResumeFailSlot().store(fail, std::memory_order_relaxed);
}

void SetLiveForegroundPidForTests(DWORD pid) {
    TestLiveForegroundPidSlot().store(pid, std::memory_order_relaxed);
}

void SetProcessSnapshotFailForTests(bool fail) {
    TestProcessSnapshotFailSlot().store(fail, std::memory_order_relaxed);
}

void SetProcessEnumerationErrorForTests(bool fail) {
    TestProcessEnumerationErrorSlot().store(fail, std::memory_order_relaxed);
}

void SetBeforeSuspendCallForTests(void (*fn)()) {
    TestBeforeSuspendCallSlot() = fn;
}
#endif

ThreadSuspendState QueryThreadSuspendState(DWORD pid) {
    ThreadSuspendState answer;
    if (pid == 0) return answer;

    NativeApi& api = Native();
    if (api.query == nullptr) return answer;

    size_t capacity = kInitialSystemInfoBytes;
    std::vector<BYTE> buffer(capacity);
    ULONG returned = 0;
    LONG status = 0;
    for (;;) {
        status = api.query(5u, buffer.data(), static_cast<ULONG>(buffer.size()), &returned);
        if (status != kStatusInfoLengthMismatch) break;
        if (capacity >= kMaxSystemInfoBytes) return answer;
        capacity = std::min(capacity * 2u, kMaxSystemInfoBytes);
        buffer.resize(capacity);
    }
    if (status != 0 || returned < sizeof(RawSystemProcessInformation) ||
        returned > buffer.size()) return answer;

    const BYTE* base = buffer.data();
    const BYTE* end = base + returned;
    size_t offset = 0;
    while (offset + sizeof(RawSystemProcessInformation) <= returned) {
        const RawSystemProcessInformation* process =
            reinterpret_cast<const RawSystemProcessInformation*>(base + offset);
        const BYTE* threadBase = base + offset + sizeof(RawSystemProcessInformation);
        const size_t remaining = static_cast<size_t>(end - threadBase);
        const size_t count = static_cast<size_t>(process->numberOfThreads);
        if (count > remaining / sizeof(RawSystemThreadInformation)) return answer;

        if (process->uniqueProcessId == static_cast<ULONGLONG>(pid)) {
            answer.ok = true;
            answer.threads = process->numberOfThreads;
            for (size_t i = 0; i < count; ++i) {
                const RawSystemThreadInformation* thread =
                    reinterpret_cast<const RawSystemThreadInformation*>(
                        threadBase + i * sizeof(RawSystemThreadInformation));
                if (thread->threadState == 5u && thread->waitReason == 5u) {
                    ++answer.suspendedThreads;
                }
            }
            return answer;
        }

        const ULONG next = process->nextEntryOffset;
        if (next == 0) break;
        if (next < sizeof(RawSystemProcessInformation) || next > returned - offset) break;
        offset += next;
    }
    return ThreadSuspendState();
}

bool ThreadsMostlySuspended(const ThreadSuspendState& state) {
    return state.ok && state.threads > 0 &&
           static_cast<ULONGLONG>(state.suspendedThreads) * 2ull > state.threads;
}

DWORD ReadPriorityClass(DWORD pid) {
    if (pid == 0) return 0;
    Handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid()) return 0;
    return ::GetPriorityClass(process.get());
}

const wchar_t* PriorityClassName(DWORD priorityClass) {
    switch (priorityClass) {
    case IDLE_PRIORITY_CLASS:         return L"Idle";
    case BELOW_NORMAL_PRIORITY_CLASS: return L"Below normal";
    case NORMAL_PRIORITY_CLASS:       return L"Normal";
    case ABOVE_NORMAL_PRIORITY_CLASS: return L"Above normal";
    case HIGH_PRIORITY_CLASS:         return L"High";
    case REALTIME_PRIORITY_CLASS:     return L"Realtime";
    default:                          return L"Unknown";
    }
}

bool ReadWorkingSetBytes(DWORD pid, ULONGLONG& out) {
    out = 0;
    if (pid == 0) return false;
    Handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.valid()) return false;

    PROCESS_MEMORY_COUNTERS counters = {};
    if (!::GetProcessMemoryInfo(process.get(), &counters, sizeof(counters))) return false;
    out = static_cast<ULONGLONG>(counters.WorkingSetSize);
    return true;
}

std::vector<GameWindow> EnumGameWindows(DWORD pid) {
    std::vector<GameWindow> windows;
    if (pid == 0) return windows;
    EnumWindowsContext context;
    context.pid = pid;
    context.windows = &windows;
    ::EnumWindows(CollectGameWindow, reinterpret_cast<LPARAM>(&context));
    return windows;
}

bool SuspendApiAvailable() {
    const NativeApi& api = Native();
    return api.suspend != nullptr && api.resume != nullptr && api.query != nullptr;
}

const wchar_t* SuspendResultName(SuspendResult result) {
    switch (result) {
    case SuspendResult::Ok:               return L"Ok";
    case SuspendResult::AccessDenied:     return L"AccessDenied";
    case SuspendResult::Gone:             return L"Gone";
    case SuspendResult::OpenFailed:       return L"OpenFailed";
    case SuspendResult::IdentityMismatch: return L"IdentityMismatch";
    case SuspendResult::IdentityUnverified:return L"IdentityUnverified";
    case SuspendResult::Foreground:       return L"Foreground";
    case SuspendResult::Aborted:          return L"Aborted";
    case SuspendResult::MinimizeFailed:   return L"MinimizeFailed";
    case SuspendResult::JournalFailed:    return L"JournalFailed";
    case SuspendResult::ApiUnavailable:   return L"ApiUnavailable";
    case SuspendResult::NtFailed:         return L"NtFailed";
    default:                              return L"Unknown";
    }
}

SuspendOutcome SuspendProcessSafe(DWORD pid, ULONGLONG expectedCreationTime,
                                  const std::wstring& exeName, const std::wstring& profile,
                                  const SuspendOptions& options) {
    SuspendOutcome outcome;
    if (expectedCreationTime == 0) {
        outcome.result = SuspendResult::IdentityMismatch;
        return FinishSuspend(pid, exeName, outcome);
    }

    NativeApi& api = Native();
    if (api.suspend == nullptr || api.resume == nullptr || api.query == nullptr) {
        outcome.result = SuspendResult::ApiUnavailable;
        return FinishSuspend(pid, exeName, outcome);
    }

    ::SetLastError(ERROR_SUCCESS);
    Handle process(::OpenProcess(PROCESS_SUSPEND_RESUME |
                                     PROCESS_QUERY_LIMITED_INFORMATION,
                                 FALSE, pid));
    if (!process.valid()) {
        outcome.lastError = ::GetLastError();
        outcome.result = OpenFailureResult(outcome.lastError);
        return FinishSuspend(pid, exeName, outcome);
    }

    ULONGLONG liveCreation = 0;
    if (!CreationTimeOnHandle(process.get(), liveCreation)) {
        outcome.lastError = ::GetLastError();
        outcome.result = SuspendResult::IdentityMismatch;
        return FinishSuspend(pid, exeName, outcome);
    }
    if (liveCreation != expectedCreationTime) {
        outcome.result = SuspendResult::IdentityMismatch;
        return FinishSuspend(pid, exeName, outcome);
    }
    if (!ProcessIsActive(process.get())) {
        outcome.lastError = ::GetLastError();
        outcome.result = SuspendResult::Gone;
        return FinishSuspend(pid, exeName, outcome);
    }
    if (TargetOwnsForeground(pid, expectedCreationTime, options)) {
        outcome.result = SuspendResult::Foreground;
        return FinishSuspend(pid, exeName, outcome);
    }

    outcome.windows = EnumGameWindows(pid);
    std::vector<HWND> minimizeRequests;
    if (options.minimize) {
        const DWORD error = MinimizeAndSettle(outcome.windows, pid, options, minimizeRequests);
        const bool foreground = TargetOwnsForeground(pid, expectedCreationTime, options);
        if (error != ERROR_SUCCESS || foreground) {
            RestoreMinimizedWindows(minimizeRequests, pid);
            outcome.result = (foreground || error == ERROR_CANCELLED)
                                 ? SuspendResult::Aborted : SuspendResult::MinimizeFailed;
            outcome.lastError = error;
            return FinishSuspend(pid, exeName, outcome);
        }
    }

    DWORD priorityError = 0;
    DWORD originalPriority = 0;
    bool priorityLowered = false;
    Handle priority;
    if (options.lowerPriority) {
        ::SetLastError(ERROR_SUCCESS);
        priority = Handle(::OpenProcess(PROCESS_SET_INFORMATION |
                                            PROCESS_QUERY_LIMITED_INFORMATION,
                                        FALSE, pid));
        if (!priority.valid()) {
            priorityError = ::GetLastError();
        } else {
            originalPriority = ::GetPriorityClass(priority.get());
            if (originalPriority == 0) {
                priorityError = ::GetLastError();
            } else if (::SetPriorityClass(priority.get(), BELOW_NORMAL_PRIORITY_CLASS) != FALSE) {
                priorityLowered = true;
            } else {
                priorityError = ::GetLastError();
            }
        }
    }
    if (priorityError != 0) outcome.lastError = priorityError;

    SuspendRecord record;
    record.pid = pid;
    record.creationTime = expectedCreationTime;
    record.originalPriority = originalPriority;
    record.priorityLowered = priorityLowered;
    record.minimizedByUs = !minimizeRequests.empty();
    record.exeName = exeName;
    record.profile = profile;

    if (!SuspendJournalAdd(record)) {
        outcome.lastError = ::GetLastError();
        if (priorityLowered && priority.valid()) {
            ::SetPriorityClass(priority.get(), originalPriority == 0 ? NORMAL_PRIORITY_CLASS
                                                                     : originalPriority);
        }
        RestoreMinimizedWindows(minimizeRequests, pid);
        outcome.result = SuspendResult::JournalFailed;
        return FinishSuspend(pid, exeName, outcome);
    }

    if (TargetOwnsForeground(pid, expectedCreationTime, options)) {
        const DWORD removeError = SuspendJournalRemove(record.pid, record.creationTime)
                                      ? 0u
                                      : ::GetLastError();
        if (removeError != 0) outcome.lastError = removeError;
        if (priorityLowered && priority.valid()) {
            ::SetPriorityClass(priority.get(), originalPriority == 0 ? NORMAL_PRIORITY_CLASS
                                                                     : originalPriority);
        }
        RestoreMinimizedWindows(minimizeRequests, pid);
        outcome.result = SuspendResult::Aborted;
        return FinishSuspend(pid, exeName, outcome);
    }

#ifdef CD_TESTS
    if (TestBeforeSuspendCallSlot() != nullptr) TestBeforeSuspendCallSlot()();
#endif
    const LONG status = api.suspend(process.get());
    outcome.ntStatus = status;
    if (status != 0) {
        const DWORD removeError = SuspendJournalRemove(record.pid, record.creationTime)
                                       ? 0u
                                       : ::GetLastError();
        if (removeError != 0) outcome.lastError = removeError;
        if (priorityLowered && priority.valid()) {
            ::SetPriorityClass(priority.get(), originalPriority == 0 ? NORMAL_PRIORITY_CLASS
                                                                     : originalPriority);
        }
        RestoreMinimizedWindows(minimizeRequests, pid);
        outcome.result = SuspendResult::NtFailed;
        return FinishSuspend(pid, exeName, outcome);
    }

    // A suspended game can open no more windows, so this look is final.
    if (TargetOwnsForeground(pid, expectedCreationTime, options) ||
        (options.minimize && AnyWindowOnScreen(pid))) {
#ifdef CD_TESTS
        const LONG resumeStatus = TestPostSuspendResumeFailSlot().load(std::memory_order_relaxed)
                                      ? static_cast<LONG>(0xC0000022L)
                                      : api.resume(process.get());
#else
        const LONG resumeStatus = api.resume(process.get());
#endif
        if (resumeStatus == 0) {
            const DWORD removeError = SuspendJournalRemove(record.pid, record.creationTime)
                                          ? 0u
                                          : ::GetLastError();
            if (removeError != 0) outcome.lastError = removeError;
            if (priorityLowered && priority.valid()) {
                ::SetPriorityClass(priority.get(), originalPriority == 0 ? NORMAL_PRIORITY_CLASS
                                                                         : originalPriority);
            }
            RestoreMinimizedWindows(minimizeRequests, pid);
            outcome.result = SuspendResult::Aborted;
            return FinishSuspend(pid, exeName, outcome);
        }
        outcome.record = record;
        outcome.result = SuspendResult::Ok;
        LogLine(L"suspend: pid %lu (%s): foreground after suspend; compensating resume failed nt=%ld; left paused",
                static_cast<unsigned long>(pid), exeName.c_str(), static_cast<long>(resumeStatus));
        return FinishSuspend(pid, exeName, outcome);
    }

    outcome.record = record;
    outcome.result = SuspendResult::Ok;
    return FinishSuspend(pid, exeName, outcome);
}

ResumeOutcome ResumeProcessSafe(const SuspendRecord& record,
                                const std::vector<GameWindow>& windows,
                                bool restoreWindows, ResumeMode mode,
                                UnverifiedIdentity unverifiedIdentity) {
    ResumeOutcome outcome;
    if (record.pid == 0 || record.creationTime == 0) {
        outcome.result = SuspendResult::IdentityMismatch;
        SuspendJournalRemove(record.pid, record.creationTime);
        return FinishResume(record, outcome);
    }

    NativeApi& api = Native();
    if (api.resume == nullptr) {
        outcome.result = SuspendResult::ApiUnavailable;
        return FinishResume(record, outcome);
    }

    ::SetLastError(ERROR_SUCCESS);
    Handle process(::OpenProcess(PROCESS_SUSPEND_RESUME |
                                     PROCESS_QUERY_LIMITED_INFORMATION,
                                 FALSE, record.pid));
    if (!process.valid()) {
        outcome.lastError = ::GetLastError();
        outcome.result = OpenFailureResult(outcome.lastError);
        if (outcome.result == SuspendResult::Gone) {
            SuspendJournalRemove(record.pid, record.creationTime);
        }
        return FinishResume(record, outcome);
    }

    if (!ProcessIsActive(process.get())) {
        outcome.lastError = ::GetLastError();
        outcome.result = SuspendResult::Gone;
        SuspendJournalRemove(record.pid, record.creationTime);
        return FinishResume(record, outcome);
    }

    ULONGLONG liveCreation = 0;
    if (!CreationTimeOnHandle(process.get(), liveCreation)) {
        outcome.lastError = ::GetLastError();
        if (unverifiedIdentity == UnverifiedIdentity::Resume) {
            std::wstring imagePath;
#ifdef CD_TESTS
            if (!TestImageNameReadableSlot().load(std::memory_order_relaxed)) {
                ::SetLastError(ERROR_ACCESS_DENIED);
            } else
#endif
            {
                std::vector<wchar_t> buffer(MAX_PATH + 1, L'\0');
                DWORD length = static_cast<DWORD>(buffer.size());
                bool read = ::QueryFullProcessImageNameW(process.get(), 0, buffer.data(), &length) != FALSE;
                if (!read && ::GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
                    buffer.assign(32768, L'\0');
                    length = static_cast<DWORD>(buffer.size());
                    read = ::QueryFullProcessImageNameW(process.get(), 0, buffer.data(), &length) != FALSE;
                }
                if (read) imagePath.assign(buffer.data(), length);
            }
            if (imagePath.empty()) {
                outcome.lastError = ::GetLastError();
                outcome.result = SuspendResult::IdentityUnverified;
                return FinishResume(record, outcome);
            }
            const size_t imageSlash = imagePath.find_last_of(L"\\/");
            const size_t recordSlash = record.exeName.find_last_of(L"\\/");
            const std::wstring imageBase = imageSlash == std::wstring::npos
                                               ? imagePath
                                               : imagePath.substr(imageSlash + 1);
            const std::wstring recordBase = recordSlash == std::wstring::npos
                                                ? record.exeName
                                                : record.exeName.substr(recordSlash + 1);
            if (::CompareStringOrdinal(imageBase.c_str(), -1, recordBase.c_str(), -1, TRUE) !=
                CSTR_EQUAL) {
                outcome.result = SuspendResult::IdentityMismatch;
                SuspendJournalRemove(record.pid, record.creationTime);
                return FinishResume(record, outcome);
            }
            outcome.identityUnverified = true;
        } else {
            outcome.result = SuspendResult::IdentityUnverified;
            return FinishResume(record, outcome);
        }
    } else if (liveCreation != record.creationTime) {
        outcome.result = SuspendResult::IdentityMismatch;
        SuspendJournalRemove(record.pid, record.creationTime);
        return FinishResume(record, outcome);
    }

    LONG status = api.resume(process.get());
    outcome.resumeCalls = 1;
    outcome.ntStatus = status;
    if (status != 0) {
        outcome.result = SuspendResult::NtFailed;
        return FinishResume(record, outcome);
    }

    if (mode == ResumeMode::Force) {
        for (int extra = 0; extra < 4; ++extra) {
            if (!ThreadsMostlySuspended(QueryThreadSuspendState(record.pid))) break;
            ::Sleep(75);
#ifdef CD_TESTS
            if (TestForceExtraResumeFailSlot().load(std::memory_order_relaxed)) {
                status = static_cast<LONG>(0xC0000001L);
            } else {
                status = api.resume(process.get());
            }
#else
            status = api.resume(process.get());
#endif
            ++outcome.resumeCalls;
            if (status != 0) {
                LogLine(L"suspender: extra resume %d for pid %lu failed status 0x%08lX; "
                        L"the first resume succeeded", extra + 1,
                        static_cast<unsigned long>(record.pid),
                        static_cast<unsigned long>(static_cast<DWORD>(status)));
                break;
            }
        }
    }

    if (record.priorityLowered) {
        const DWORD restorePriority = record.originalPriority == 0
                                           ? NORMAL_PRIORITY_CLASS
                                           : record.originalPriority;
        ::SetLastError(ERROR_SUCCESS);
        Handle priority(::OpenProcess(PROCESS_SET_INFORMATION |
                                          PROCESS_QUERY_LIMITED_INFORMATION,
                                      FALSE, record.pid));
        if (!priority.valid()) {
            outcome.lastError = ::GetLastError();
        } else if (::SetPriorityClass(priority.get(), restorePriority) != FALSE) {
            outcome.priorityRestored = true;
        } else {
            outcome.lastError = ::GetLastError();
        }
    }

    if (restoreWindows) {
        for (size_t i = 0; i < windows.size(); ++i) {
            if (!windows[i].wasIconic && ::IsWindow(windows[i].hwnd)) {
                ::ShowWindowAsync(windows[i].hwnd, SW_RESTORE);
                ++outcome.windowsRestored;
            }
        }
    }

    if (!SuspendJournalRemove(record.pid, record.creationTime)) {
        outcome.lastError = ::GetLastError();
        outcome.result = SuspendResult::NtFailed;
        return FinishResume(record, outcome);
    }
    outcome.result = SuspendResult::Ok;
    return FinishResume(record, outcome);
}

}  // namespace cd
