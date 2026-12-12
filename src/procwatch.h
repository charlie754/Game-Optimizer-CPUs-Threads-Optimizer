// Game Optimizer - process discovery, the parent/child graph, CPU% sampling, foreground.
//
// Why polling and not an event source: WMI __InstanceCreationEvent has 1-2 s latency,
// Win32_ProcessStartTrace and the ETW kernel process provider both require administrator,
// and elevation is a product non-goal. A TH32CS_SNAPPROCESS snapshot at 250 ms bounds the
// exposure window for a newly spawned child to one tick without any privilege at all.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace cd {

struct ProcInfo {
    DWORD pid = 0;
    DWORD ppid = 0;
    std::wstring name;             // basename, e.g. "Overwatch.exe"
    std::wstring fullPath;         // empty when it could not be read (access denied)
    ULONGLONG creationTime = 0;    // FILETIME as ULONGLONG; 0 when unreadable
    ULONGLONG cpuTime = 0;         // kernel+user, 100ns units, 0 when unreadable
    double cpuPercent = 0.0;       // machine-wide %, i.e. 100.0 means every logical processor
    int  aboveThresholdTicks = 0;  // consecutive ticks at or above the auto-pin threshold
    bool accessDenied = false;     // OpenProcess for QUERY_LIMITED_INFORMATION failed
    DWORD threadCount = 0;         // PROCESSENTRY32W::cntThreads from the same Toolhelp snapshot;
                                   // free, and what the launcher-stub rule in bgpause_policy.h
                                   // needs. 0 only when the snapshot did not report one.
};

// A process identity. A pid alone is not one: Windows reuses pids, so a pid names a process only
// together with that process's creation time.
typedef std::pair<DWORD, ULONGLONG> ProcessIdentity;   // (pid, creationTime)

// REMEMBERED PARENT LINKS: child identity -> parent identity. Toolhelp reports only a parent pid,
// and once that parent exits the link is gone, so a game's grandchild whose middle process has
// exited stopped counting as the game's. Each link here was VALIDATED while both ends were in one
// snapshot: both creation times readable, the parent created no later than the child. A link is
// kept while its child is live, or while a kept link still passes through it, so a link is never
// invented: a chain that lost its middle process between two snapshots was never observed and stays
// unlinked.
typedef std::map<ProcessIdentity, ProcessIdentity> ParentLinkMap;

// PURE. The links after the complete snapshot `live`, given the links before it:
//   * a live child whose live parent passes the pid-reuse guard gets that link (validated now);
//   * a live child whose parent has exited, or whose parent pid now names a newer process, keeps
//     the link it had in `previous`, when that link names the same parent pid;
//   * an exited identity keeps its link only while a kept link passes through it.
// Everything else is dropped, so the map stays about the size of the live process table.
ParentLinkMap NextParentLinks(const ParentLinkMap& previous, const std::map<DWORD, ProcInfo>& live);

// PURE. `root` plus every transitive descendant in `procs`. An edge from a live child to its live
// parent is honoured under the pid-reuse guard (ProcessSnapshot::Descendants). When that edge is
// gone, the child's remembered link in `links` joins it to its parent identity, live or exited, and
// exited identities join through their own links. Only live pids (and `root`) are returned.
std::vector<DWORD> DescendantsOf(const std::map<DWORD, ProcInfo>& procs, const ParentLinkMap& links,
                                 DWORD root);

// Thread-safe and process-wide: the links every complete ProcessSnapshot::Take has fed in (a
// snapshot whose table was captured before the last one applied is not applied). True, with the
// parent identity, when the identity (pid, creationTime) has a remembered link.
bool FindRememberedParent(DWORD pid, ULONGLONG creationTime, DWORD& parentPid,
                          ULONGLONG& parentCreationTime);

#ifdef CD_TESTS
void ClearRememberedParentLinksForTests();
size_t RememberedParentLinkCountForTests();
// Feeds `live` to the memory as a complete Take with this sequence does, and returns the links that
// snapshot keeps.
ParentLinkMap ApplyParentLinksForTests(const std::map<DWORD, ProcInfo>& live,
                                       unsigned long long sequence);
// While on, every Take's walk reads as stopped before the end (Process32NextW failing early).
void SetTakeWalkErrorForTests(bool on);
#endif

// True when a process with this basename and full path matches a profile's `game` or `heavy`
// entry, by the rules ProcessSnapshot::FindBySpec documents (FindBySpec calls it). The path is
// compared only for a spec that contains a backslash (SpecIsPath); an empty path never matches
// one, and an empty spec matches nothing.
bool SpecIsPath(const std::wstring& spec);
bool SpecMatchesProcess(const std::wstring& spec, const std::wstring& name,
                        const std::wstring& fullPath);
// The live image path of `pid` (QueryFullProcessImageNameW), empty when it cannot be read.
std::wstring ReadProcessImagePath(DWORD pid);

class ProcessSnapshot {
public:
    // Take a snapshot of every process. When `prev` is non-null, cpuPercent is computed
    // from the CPU-time delta over pollMs and aboveThresholdTicks is carried forward for
    // pids that persist. Pass the machine's total logical processor count so cpuPercent
    // uses Task Manager's convention (100% == the whole machine, not one core).
    //
    // A pid is only carried forward from `prev` when its creationTime, read on every Take,
    // matches, so a RECYCLED pid starts its CPU history from scratch instead of inheriting a
    // stranger's. Returns false, with an empty table, when the walk could not start or stopped
    // before the end.
    bool Take(const ProcessSnapshot* prev, int pollMs, int totalLogicalProcessors,
              int autoPinPercent);

    const std::map<DWORD, ProcInfo>& All() const { return procs_; }
    const ProcInfo* Find(DWORD pid) const;
    size_t Count() const { return procs_.size(); }

    // Match a profile's `game` or `heavy` entry. When `spec` contains a backslash it is
    // matched against fullPath, otherwise against name. Case-insensitive either way.
    // When `spec` contains '*' or '?' the comparison is GlobMatchI (util.h) against the same
    // field instead of an exact comparison: "NVIDIA Broadcast*.exe" matches
    // "NVIDIA Broadcast 1.exe". A spec with neither character behaves exactly as before.
    std::vector<DWORD> FindBySpec(const std::wstring& spec) const;

    // `root` plus every transitive descendant.
    //
    // PID-REUSE GUARD, and it is load-bearing: a ppid is honoured only when the parent is
    // live, readable, AND parent.creationTime <= child.creationTime. Without it, a long-uptime desktop
    // recycles a pid, an unrelated process inherits the game's ppid, and something random
    // gets pinned to the game CCD.
    //
    // REMEMBERED LINKS: when a child's live edge is gone (its parent exited, or the parent pid now
    // names a newer process), the link this snapshot built at Take from the process-wide memory and its own table
    // joins it instead (DescendantsOf). A snapshot built without Take has no links.
    std::vector<DWORD> Descendants(DWORD root) const;

    // The remembered parent links built at Take (empty for a snapshot built any other way).
    const ParentLinkMap& Links() const { return links_; }

    // Wall-clock milliseconds actually elapsed since `prev` was taken. Used instead of the
    // nominal pollMs when computing cpuPercent, because a loaded machine oversleeps.
    int ElapsedMs() const { return elapsedMs_; }

private:
    std::map<DWORD, ProcInfo> procs_;
    ParentLinkMap links_;
    ULONGLONG takenAt_ = 0;
    int elapsedMs_ = 0;
};

// ---- Foreground tracking ---------------------------------------------------
// SetWinEventHook(EVENT_SYSTEM_FOREGROUND, WINEVENT_OUTOFCONTEXT) - no elevation, no
// injection. Install and remove on the UI thread only.
void  StartForegroundTracking();
void  StopForegroundTracking();
// Reads GetForegroundWindow() on every call and resolves a DWM ghost window (a hung window's
// stand-in) to the hung window's owner through ResolveGhostWindowPid, just as the hook does.
// A live window owned by another process beats the cached hook value because the hook can miss
// a foreground change (measured 2026-12-06); a live window of our own or no window leaves the
// cache in charge.
DWORD GetForegroundPid();

// Publishes `live` only when `slot` still contains `expected`, so a newer hook update cannot be
// overwritten by a stale GetForegroundPid read. Returns true when it stored `live`.
bool PublishForegroundIfUnchanged(volatile LONG* slot, LONG expected, DWORD live);

#ifdef CD_TESTS
// Test-only live-window and cache seams. An active window seam uses `pid` as the live window
// pid; zero represents a NULL foreground window.
void SetForegroundWindowPidForTests(bool active, DWORD pid);
void SetForegroundCacheForTests(DWORD pid);
#endif

// When `hwnd` is a DWM ghost window (window class name exactly "Ghost", the stand-in Windows
// shows for a hung window) the pid owning the HUNG window it stands for, through
// user32!HungWindowFromGhostWindow resolved once with GetProcAddress; otherwise 0 (not a ghost,
// a null hwnd, or the export is missing). A suspended game's window can be ghosted, and the
// foreground test must see the game, not dwm.exe.
DWORD ResolveGhostWindowPid(HWND hwnd);

// The BACKGROUND GAME PAUSE fast path. When non-null, the WinEvent callback SetEvent()s this
// handle on EVERY foreground change (after updating the cached pid), so the watcher can resume a
// paused game the user just switched to within milliseconds instead of at the next poll. Set by
// Engine::Start, cleared (nullptr) by Engine::Stop before the handle is closed. Safe to call from
// any thread; the hook reads it atomically.
void SetForegroundChangeEvent(HANDLE ev);

// PURE, and the whole of the decision GetForegroundPid makes - separated out so it can be
// unit-tested, because nothing about a WinEvent hook can be.
//
// OUR OWN WINDOWS ARE NOT A FOREGROUND CHANGE. That is not a new policy: the hook above is
// installed with WINEVENT_SKIPOWNPROCESS precisely so that opening Settings or the tray menu
// leaves `cached` holding the last foreground that was NOT ours. GetForegroundWindow() answers
// with our own Settings window quite happily, so treating our live window as the answer would
// close the foreground gate just because the user opened the window to watch the auto-pin rule.
// The hook can also miss a foreground change (measured 2026-12-06), so a live foreign window must
// beat a possibly stale cache.
//
//   live != 0 and live is not ours -> live.
//   otherwise                      -> cached if non-zero, else 0.
DWORD ResolveForegroundPid(DWORD cached, DWORD live, DWORD selfPid);

// Total logical processors across all groups, cached.
int GetTotalLogicalProcessors();

}  // namespace cd
