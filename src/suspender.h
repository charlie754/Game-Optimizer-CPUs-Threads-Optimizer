// Game Optimizer - BACKGROUND GAME PAUSE, the Win32 half: minimize, priority, suspend, resume,
// and the crash journal that guarantees no game is ever left frozen.
//
// The decisions live in bgpause_policy.h. Only the WATCHER THREAD calls the mutating functions
// here (engine.h threading contract), plus main.cpp's startup recovery, which runs before the
// watcher exists. The UI thread may call the read-only functions (QueryThreadSuspendState,
// ReadPriorityClass, EnumGameWindows) for the Inspect report.
//
// INVARIANTS THAT ARE NOT NEGOTIABLE
//   * No DLL injection, no hooks into game memory, no kernel driver, no elevation. The process
//     runs asInvoker. A game launched elevated refuses PROCESS_SUSPEND_RESUME with
//     ERROR_ACCESS_DENIED (5): that is REPORTED (AccessDenied), never swallowed and never
//     "fixed" by asking for elevation.
//   * Least privilege, ONE PURPOSE PER HANDLE:
//       suspend/resume  PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION
//       priority        PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, opened
//                       SEPARATELY so a refused priority change never aborts the suspend or the
//                       resume, and vice versa.
//     Never PROCESS_ALL_ACCESS, PROCESS_VM_*, PROCESS_TERMINATE, PROCESS_CREATE_THREAD.
//   * NtSuspendProcess / NtResumeProcess are resolved with GetProcAddress from ntdll.dll at run
//     time. No ntdll.lib link dependency, no undocumented import in the import table.
//   * IDENTITY: a pid is not an identity (applier.h explains why, at length). Every operation
//     takes the creation time the caller observed and checks it with GetProcessTimes ON THE
//     SAME HANDLE that performs the operation. Creation time 0 is REFUSED (IdentityMismatch),
//     never treated as "nothing to check".
//   * Windows of another process are minimized and restored with ShowWindowAsync, NEVER
//     ShowWindow: a hung window would deadlock the watcher thread on a synchronous call.
//   * WRITE-AHEAD: the journal record is on disk BEFORE NtSuspendProcess is called. If it cannot
//     be written the process is NOT suspended (JournalFailed). A crash, a Task Manager kill or a
//     power loss therefore can never leave a game frozen with nothing on disk to unfreeze it.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace cd {

// ---- The crash journal: %LOCALAPPDATA%\GameOptimizer\suspended.journal ----
// A SEPARATE FILE from applied.journal, on purpose: Engine::Stop truncates applied.journal and
// every released binary's parser drops lines it does not know before rewriting it, so a suspend
// record kept there could be destroyed by the CPU-set recovery path.
//
// One line per suspended process, TAB-separated, CRLF-terminated, UTF-8:
//     S1 \t <pid> \t <creationTime> \t <originalPriorityHex> \t <priorityLowered 0|1>
//        \t <minimizedByUs 0|1> \t <exeName> \t <profile>
// `S1` is the format tag; a line with any other tag, the wrong field count, a pid of 0, a
// creation time of 0, or an unparsable number is MALFORMED and is DROPPED by the parser - an
// interrupted write must never make recovery fail. Tab, CR and LF inside exeName and profile
// are replaced by a space when serialised. originalPriorityHex is the GetPriorityClass value in
// hex without a prefix (e.g. "20" for NORMAL_PRIORITY_CLASS, 0x20), or "0" when unknown.
struct SuspendRecord {
    DWORD pid = 0;
    ULONGLONG creationTime = 0;
    DWORD originalPriority = 0;      // 0 = unknown / not read
    bool priorityLowered = false;    // this app set BELOW_NORMAL and must restore originalPriority
    bool minimizedByUs = false;      // this app minimized at least one of its windows
    std::wstring exeName;
    std::wstring profile;
};

// Pure. A journal identity matches only when both pid and creation time match.
inline bool JournalHasIdentity(const std::vector<SuspendRecord>& records, DWORD pid,
                               ULONGLONG creationTime) {
    for (size_t i = 0; i < records.size(); ++i) {
        if (records[i].pid == pid && records[i].creationTime == creationTime) return true;
    }
    return false;
}

// Pure.
std::wstring SerializeSuspendJournal(const std::vector<SuspendRecord>& records);
std::vector<SuspendRecord> ParseSuspendJournal(const std::wstring& text);

enum class Descent {
    Yes,
    No,
    Unknown
};

struct ProcessParentEntry {
    DWORD pid;
    DWORD parentPid;
};

// Reads a remembered parent link: true, with the parent identity, when (pid, creationTime) has one
// (procwatch.h FindRememberedParent).
typedef std::function<bool(DWORD pid, ULONGLONG creationTime, DWORD& parentPid,
                           ULONGLONG& parentCreationTime)>
    RememberedParentReader;

// When a step's live link is broken - the parent is missing from `table`, or its pid now names a
// process created after the child - and `rememberedParent` holds a link for the child's identity
// that names the same parent pid, the walk follows remembered links from there: exited identities
// through their own links, back to the live table once a link names a live process with no link of
// its own. An empty reader leaves the walk as it was before remembered links existed.
Descent WalkAncestry(const std::vector<ProcessParentEntry>& table, DWORD pid,
                    DWORD ancestorPid, ULONGLONG ancestorCreationTime,
                    const std::function<bool(DWORD, ULONGLONG&)>& readCreationTime,
                    const RememberedParentReader& rememberedParent = RememberedParentReader());
Descent ProcessDescent(DWORD pid, DWORD ancestorPid, ULONGLONG ancestorCreationTime);

// Returns true when pid is a live descendant of the ancestor identity. Unknown ancestry - a
// snapshot or first-entry failure, an enumeration error, a cycle, the 32-step limit, or an
// unreadable matching ancestor creation time - also returns true because refusing a suspend is
// the safe outcome. A completed walk returns false when it reaches pid 0 or 4 or a parent is
// missing from the snapshot with no remembered link (procwatch.h ParentLinkMap), or when creation
// time proves pid reuse and no remembered link joins the chain: a parent was created after its
// child, or the ancestor pid has a different creation time.
bool ProcessDescendsFrom(DWORD pid, DWORD ancestorPid, ULONGLONG ancestorCreationTime);

// Disk. Thread-safe (one internal lock). Each mutation is one atomic rewrite through
// WriteFileUtf8Atomic and returns whether the on-disk state NOW matches the request - the same
// contract as JournalAdd in applier.h: a FALSE means the caller must not proceed.
//   * Add of a record whose (pid, creationTime) is already present replaces it (no duplicate).
//   * Remove of a record that is not present is TRUE (nothing to do).
//   * An UNREADABLE journal (FileReadResult::Unreadable) is NEVER rewritten: Add and Remove
//     return false and the file is left exactly as it was.
bool SuspendJournalAdd(const SuspendRecord& r);
bool SuspendJournalRemove(DWORD pid, ULONGLONG creationTime);
// `readable` (optional) receives false when the file exists but could not be read.
std::vector<SuspendRecord> SuspendJournalRead(bool* readable);

// Startup recovery, called from main.cpp BEFORE the engine starts, beside RecoverFromJournal.
// For every record: open the pid; if the process is gone or its creation time differs (pid
// RECYCLED) drop the record and log it; otherwise NtResumeProcess ONCE, restore the original
// priority when priorityLowered, and drop the record. Windows are NOT restored (see
// ResumeRestoresWindow in bgpause_policy.h). A record whose resume FAILED (access denied, NT
// failure) is KEPT so a later launch can try again, and logged as FAILED. Returns how many
// processes were resumed. Every outcome is one LogLine:
//   "suspend-recovery: resumed pid <pid> (<exe>)" / "... FAILED pid <pid> (<exe>): <why>" /
//   "... dropped pid <pid> (<exe>): process gone" / "... dropped ...: pid recycled".
int RecoverSuspendedFromJournal();

#ifdef CD_TESTS
// TEST-ONLY SEAM (only tools\build-tests.bat and the Gate B harness define CD_TESTS). Redirects
// the journal to `path`; an empty string restores the default location.
void SuspendJournalSetPathForTests(const std::wstring& path);
void SetCreationTimeReadableForTests(bool readable);
void SetImageNameReadableForTests(bool readable);
void SetForceExtraResumeFailForTests(bool fail);
void SetLiveForegroundPidForTests(DWORD pid);
void SetProcessSnapshotFailForTests(bool fail);
void SetProcessEnumerationErrorForTests(bool fail);
void SetBeforeSuspendCallForTests(void (*fn)());
void SetPostSuspendResumeFailForTests(bool fail);
#endif

// ---- Read-only observation ---------------------------------------------------

// NtQuerySystemInformation(SystemProcessInformation = 5), unelevated. A thread counts as
// suspended when ThreadState == 5 (Waiting) AND WaitReason == 5 (Suspended). `ok` is false when
// the pid is not in the list or the query failed - "could not ask" is never folded into "no".
struct ThreadSuspendState {
    bool ok = false;
    DWORD threads = 0;
    DWORD suspendedThreads = 0;
};
ThreadSuspendState QueryThreadSuspendState(DWORD pid);

// Pure. ok && threads > 0 && suspendedThreads * 2 > threads  (strictly more than half).
bool ThreadsMostlySuspended(const ThreadSuspendState& s);

// GetPriorityClass through PROCESS_QUERY_LIMITED_INFORMATION; 0 when it could not be read.
DWORD ReadPriorityClass(DWORD pid);

// Pure. "Idle", "Below normal", "Normal", "Above normal", "High", "Realtime" for the six
// priority-class constants; "Unknown" for anything else including 0.
const wchar_t* PriorityClassName(DWORD priorityClass);

// GetProcessMemoryInfo(WorkingSetSize) through PROCESS_QUERY_LIMITED_INFORMATION.
bool ReadWorkingSetBytes(DWORD pid, ULONGLONG& out);

// Every top-level window of `pid` that has a non-empty title and is visible OR iconic
// (EnumWindows - never a single "main window" handle, which is NULL for minimized and
// multi-window apps). `wasIconic` is IsIconic at enumeration time.
struct GameWindow {
    HWND hwnd = nullptr;
    bool wasIconic = false;
};
std::vector<GameWindow> EnumGameWindows(DWORD pid);

// (The ghost-window resolution the foreground test needs is ResolveGhostWindowPid in
// procwatch.h, so every build that links procwatch.cpp has it without linking this file.)

// True when both ntdll entry points resolved. Resolved once, thread-safely.
bool SuspendApiAvailable();

// ---- Mutation (watcher thread / startup recovery only) -------------------------

enum class SuspendResult {
    Ok,
    AccessDenied,      // OpenProcess refused PROCESS_SUSPEND_RESUME - elevated/protected game
    Gone,              // the process exited
    OpenFailed,        // OpenProcess failed with an error other than access denied or invalid
                       // parameter; nothing was touched; the journal record is kept
    IdentityMismatch,  // creation time differs (pid recycled) or the caller passed 0
    IdentityUnverified, // creation time could not be read; the journal record is kept
    Foreground,        // the target owns the foreground; refused before anything was touched
    Aborted,           // the cancel event fired, or the target became foreground during the
                       // minimize settle wait; everything done so far was rolled back
    MinimizeFailed,    // a game window remained visible; no suspension attempted
    JournalFailed,     // the write-ahead record could not be persisted; NOT suspended
    ApiUnavailable,    // ntdll entry points missing
    NtFailed           // NtSuspendProcess / NtResumeProcess returned a failure NTSTATUS
};
// Distinct, non-empty name for each value.
const wchar_t* SuspendResultName(SuspendResult r);
SuspendResult OpenFailureResult(DWORD error);

struct SuspendOptions {
    bool minimize = true;          // Profile::pauseMinimize
    bool lowerPriority = true;     // Profile::pauseLowerPriority
    int  minimizeWaitMs = 150;     // Config::pauseMinimizeWaitMs; the DWM swapchain settle wait
    HANDLE cancelEvent = nullptr;  // when signalled during the settle wait -> Aborted
    // other pids whose window in front means this game is in front (the target's descendants); empty = the target pid only
    std::vector<DWORD> foregroundOwners;
    // Whether a LIVE process belongs to this game: (pid, basename) -> true when it matches the
    // game's profile. Asked at every foreground check, for each process in a fresh process
    // table, so a process the game started after the engine's last tick counts too: a window
    // of a matching process, or of a live descendant of one, in front means this game is in
    // front (Council rounds 19 and 19b, 2026-12-10). Empty: the target and its descendants only.
    std::function<bool(DWORD pid, const std::wstring& exeName)> isGameProcess;
};

struct SuspendOutcome {
    SuspendResult result = SuspendResult::NtFailed;
    DWORD lastError = 0;            // Win32 error of the failing step, 0 when none
    LONG  ntStatus = 0;             // NTSTATUS of NtSuspendProcess when it was called
    SuspendRecord record;           // what was journalled (valid when result == Ok)
    std::vector<GameWindow> windows;// the windows found at step 2 (wasIconic as found)
};

// The exact §3.3 sequence. Order matters: a suspended process cannot process WM_SYSCOMMAND.
//   1. Refuse if expectedCreationTime == 0 (IdentityMismatch) or the API is unavailable.
//      Open PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION; check the creation time
//      on that handle. Refuse if the foreground window's pid is `pid`, one of opt.foregroundOwners,
//      a descendant of `pid`, or a process opt.isGameProcess matches now or a descendant of one
//      (Foreground). The answer is GetForegroundPid's (procwatch.h): the live window, or the last
//      other program while there is none or the window in front is our own.
//   2. EnumGameWindows(pid).
//   3. If opt.minimize: request minimize for each originally visible, non-iconic window.
//      Allow up to 1 second for those windows to leave the screen, then wait opt.minimizeWaitMs.
//      On cancellation, or when the game is in front again (pid itself at once, the rest of
//      step 1's test after the waits), return Aborted. If a window
//      fails to minimize or comes back during the delay, return MinimizeFailed. In both failure
//      paths, request restore for the windows this call requested to minimize.
//   4. If opt.lowerPriority: on a SEPARATE handle read the priority class and set
//      BELOW_NORMAL_PRIORITY_CLASS; a refusal here is logged and the sequence CONTINUES with
//      priorityLowered = false.
//   5. SuspendJournalAdd(record). On false: undo step 4 and step 3, return JournalFailed.
//   6. Final foreground check, then NtSuspendProcess. On a failure status: SuspendJournalRemove,
//      undo steps 4 and 3, return NtFailed with ntStatus set.
// Every return path logs one line naming pid, exe and the result.
SuspendOutcome SuspendProcessSafe(DWORD pid, ULONGLONG expectedCreationTime,
                                  const std::wstring& exeName, const std::wstring& profile,
                                  const SuspendOptions& opt);

enum class ResumeMode {
    Once,    // automatic: exactly ONE NtResumeProcess - this app suspended exactly once
    Force    // manual tray Resume: NtResumeProcess, then up to 4 more, sleeping 75 ms and
             // re-reading QueryThreadSuspendState between calls, stopping as soon as
             // ThreadsMostlySuspended is false - unwinds suspensions made by other tools too
};

enum class UnverifiedIdentity {
    Keep,
    Resume
};

struct ResumeOutcome {
    SuspendResult result = SuspendResult::NtFailed;   // Ok, Gone, IdentityMismatch,
                                                      // IdentityUnverified, AccessDenied,
                                                      // ApiUnavailable, NtFailed
    DWORD lastError = 0;
    LONG  ntStatus = 0;
    int   resumeCalls = 0;          // NtResumeProcess calls actually made
    bool  identityUnverified = false;
    bool  priorityRestored = false;
    int   windowsRestored = 0;      // ShowWindowAsync(SW_RESTORE) calls made
};

// The exact §3.4 sequence:
//   1. Open PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION and check the creation
//      time on that handle. Gone or IdentityMismatch -> SuspendJournalRemove and return (the
//      process we suspended no longer exists; there is nothing to resume).
//   2. NtResumeProcess per `mode`.
//   3. If rec.priorityLowered: restore rec.originalPriority (NORMAL_PRIORITY_CLASS when it is
//      0) on a separate PROCESS_SET_INFORMATION handle; a refusal is logged, not fatal.
//   4. If restoreWindows: ShowWindowAsync(h, SW_RESTORE) for every window in `windows` whose
//      wasIconic is false (this app minimized it) and that IsWindow still accepts.
//   5. On Ok: SuspendJournalRemove. On IdentityUnverified, AccessDenied / NtFailed the record is
//      KEPT so the engine or startup recovery can try again.
// Every return path logs one line naming pid, exe, result and resumeCalls.
ResumeOutcome ResumeProcessSafe(const SuspendRecord& rec,
                                const std::vector<GameWindow>& windows,
                                bool restoreWindows,
                                ResumeMode mode,
                                UnverifiedIdentity unverifiedIdentity = UnverifiedIdentity::Keep);

}  // namespace cd
