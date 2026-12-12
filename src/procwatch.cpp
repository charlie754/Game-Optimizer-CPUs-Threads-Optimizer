// Game Optimizer - process discovery, the parent/child graph, CPU% sampling, foreground.
//
// See procwatch.h for the rationale behind polling rather than an event source. This TU is
// deliberately free of any tray/engine dependency so the unit-test harness can link it.
#include "procwatch.h"
#include "util.h"

#include <tlhelp32.h>

#include <climits>
#include <cwchar>
#include <atomic>
#include <set>
#include <vector>

namespace cd {

namespace {

// FILETIME is not naturally aligned inside the structures we read it from, so go through
// ULARGE_INTEGER rather than reinterpret_cast<ULONGLONG*>.
inline ULONGLONG FileTimeToU64(const FILETIME& ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

// Ordinal case-insensitive compare. Ordinal (not linguistic) is the right call for paths
// and image names: no locale can change the answer, and the Turkish-I problem cannot bite.
bool IEqualsOrdinal(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return true;
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()),
                                b.c_str(), static_cast<int>(b.size()),
                                TRUE) == CSTR_EQUAL;
}

// ---- Foreground tracking state ---------------------------------------------
// Written from the WinEvent callback (which runs on whichever UI thread installed the
// hook), read from the watcher thread. Interlocked, so no lock is needed on either side.
volatile LONG   g_foregroundPid = 0;
HWINEVENTHOOK   g_foregroundHook = nullptr;
std::atomic<HANDLE> g_foregroundChangeEvent(nullptr);

#ifdef CD_TESTS
std::atomic<bool> g_testForegroundWindowPidActive(false);
std::atomic<DWORD> g_testForegroundWindowPid(0);
#endif

using HungWindowFromGhostWindowFn = HWND(WINAPI*)(HWND);

struct GhostApi {
    HungWindowFromGhostWindowFn hungWindowFromGhostWindow = nullptr;
};

BOOL CALLBACK ResolveGhostApi(PINIT_ONCE, PVOID parameter, PVOID*) {
    GhostApi* api = static_cast<GhostApi*>(parameter);
    HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
        api->hungWindowFromGhostWindow = reinterpret_cast<HungWindowFromGhostWindowFn>(
            ::GetProcAddress(user32, "HungWindowFromGhostWindow"));
    }
    return TRUE;
}

GhostApi& TheGhostApi() {
    static GhostApi* api = new GhostApi();
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    ::InitOnceExecuteOnce(&once, ResolveGhostApi, api, nullptr);
    return *api;
}

void CALLBACK ForegroundWinEventProc(HWINEVENTHOOK /*hook*/,
                                     DWORD  event,
                                     HWND   hwnd,
                                     LONG   idObject,
                                     LONG   idChild,
                                     DWORD  /*idEventThread*/,
                                     DWORD  /*dwmsEventTime*/) {
    if (event != EVENT_SYSTEM_FOREGROUND) return;
    if (hwnd == nullptr) return;
    // Only the top-level window itself; ignore the child/element notifications that share
    // this event id, otherwise a control gaining focus would be read as a foreground change.
    if (idObject != OBJID_WINDOW) return;
    if (idChild != 0 /* CHILDID_SELF */) return;

    DWORD pid = ResolveGhostWindowPid(hwnd);
    if (pid == 0) GetWindowThreadProcessId(hwnd, &pid);
    if (pid != 0) {
        InterlockedExchange(&g_foregroundPid, static_cast<LONG>(pid));
        HANDLE event = g_foregroundChangeEvent.load(std::memory_order_acquire);
        if (event != nullptr) ::SetEvent(event);
    }
}

// ---- Remembered parent links (process-wide) ---------------------------------
// Fed by every successful ProcessSnapshot::Take, read by the snapshot it returns (Descendants) and
// by suspender.cpp's ProcessDescent through FindRememberedParent. Take runs on the watcher, the
// process detector and the Settings window, so one SRW lock guards it.
//
// ponytail: kMaxParentLinks only bounds the walk that keeps exited identities. The map holds about
// one link per live process plus the exited processes a live chain still passes through (measured
// shape: a few hundred processes); if a machine ever needs more, raise the bound.
const size_t kMaxParentLinks = 16384u;
SRWLOCK g_parentLinksLock = SRWLOCK_INIT;
// Snapshots are ordered by when their process table was captured. A sequence number, not
// GetTickCount64, whose ~16 ms steps give two threads' snapshots the same time; drawn under
// g_snapshotOrderLock together with CreateToolhelp32Snapshot, so a later sequence never names an
// earlier table.
SRWLOCK g_snapshotOrderLock = SRWLOCK_INIT;
std::atomic<unsigned long long> g_snapshotSequence(0);
#ifdef CD_TESTS
std::atomic<bool> g_testTakeWalkError(false);
#endif
unsigned long long g_parentLinksAppliedSequence = 0;   // guarded by g_parentLinksLock

ParentLinkMap& TheParentLinks() {
    static ParentLinkMap* links = new ParentLinkMap();
    return *links;
}

class ParentLinksLock {
public:
    explicit ParentLinksLock(bool exclusive) : exclusive_(exclusive) {
        if (exclusive_) ::AcquireSRWLockExclusive(&g_parentLinksLock);
        else ::AcquireSRWLockShared(&g_parentLinksLock);
    }
    ~ParentLinksLock() {
        if (exclusive_) ::ReleaseSRWLockExclusive(&g_parentLinksLock);
        else ::ReleaseSRWLockShared(&g_parentLinksLock);
    }
    ParentLinksLock(const ParentLinksLock&) = delete;
    ParentLinksLock& operator=(const ParentLinksLock&) = delete;

private:
    bool exclusive_;
};

bool IsLiveIdentity(const std::map<DWORD, ProcInfo>& procs, const ProcessIdentity& id) {
    std::map<DWORD, ProcInfo>::const_iterator it = procs.find(id.first);
    return it != procs.end() && it->second.creationTime == id.second;
}

// Applies `live` to the process-wide links unless a snapshot captured later has already been
// applied (Take runs on several threads and a slow one can finish last). Either way it returns the
// links built from the memory and `live`, so a snapshot never pairs its own table with links a
// newer table taught.
ParentLinkMap RememberParentLinks(const std::map<DWORD, ProcInfo>& live, unsigned long long sequence) {
    ParentLinksLock lock(true);
    ParentLinkMap& links = TheParentLinks();
    ParentLinkMap next = NextParentLinks(links, live);
    if (sequence > g_parentLinksAppliedSequence) {
        links = next;
        g_parentLinksAppliedSequence = sequence;
    }
    return next;
}

}  // namespace

// ---- Remembered parent links: pure parts ---------------------------------------

ParentLinkMap NextParentLinks(const ParentLinkMap& previous, const std::map<DWORD, ProcInfo>& live) {
    ParentLinkMap next;
    std::vector<ProcessIdentity> exited;   // parent identities that a kept link names, not live
    for (std::map<DWORD, ProcInfo>::const_iterator it = live.begin(); it != live.end(); ++it) {
        const ProcInfo& child = it->second;
        if (child.creationTime == 0) continue;                     // no identity to key on
        if (child.ppid == 0 || child.ppid == 4 || child.ppid == child.pid) continue;
        const ProcessIdentity childId(child.pid, child.creationTime);
        std::map<DWORD, ProcInfo>::const_iterator pit = live.find(child.ppid);
        if (pit != live.end() && pit->second.creationTime != 0 &&
            pit->second.creationTime <= child.creationTime) {
            next[childId] = ProcessIdentity(child.ppid, pit->second.creationTime);  // validated now
            continue;
        }
        // The live edge is gone or unreadable. A parent pid is fixed for a process's lifetime, so a
        // remembered link that names a different pid is not this process's and is not carried.
        ParentLinkMap::const_iterator old = previous.find(childId);
        if (old == previous.end() || old->second.first != child.ppid) continue;
        next[childId] = old->second;
        if (!IsLiveIdentity(live, old->second)) exited.push_back(old->second);
    }
    for (size_t i = 0; i < exited.size() && next.size() < kMaxParentLinks; ++i) {
        const ProcessIdentity id = exited[i];                       // copy: push_back below
        if (next.find(id) != next.end()) continue;
        ParentLinkMap::const_iterator old = previous.find(id);
        if (old == previous.end()) continue;                        // the chain ends here
        next[id] = old->second;
        if (!IsLiveIdentity(live, old->second)) exited.push_back(old->second);
    }
    return next;
}

std::vector<DWORD> DescendantsOf(const std::map<DWORD, ProcInfo>& procs, const ParentLinkMap& links,
                                 DWORD root) {
    std::vector<DWORD> out;
    std::map<DWORD, ProcInfo>::const_iterator rit = procs.find(root);
    if (rit == procs.end()) {
        out.push_back(root);      // not live: no edge can name it
        return out;
    }

    // Build the child index once, honouring the PID-REUSE GUARD on every edge.
    //
    // THIS IS THE LOAD-BEARING LINE OF THIS FILE. Windows recycles pids aggressively on a
    // long-uptime desktop. A ppid field is just a number that was never invalidated, so an
    // unrelated process can carry the game's old pid as its parent. An edge is only real
    // when the claimed parent is still live AND was created no later than the child - or, once
    // that parent has gone, when the child's REMEMBERED link (validated by that same rule while
    // both were live) names the parent's identity. Nodes are identities, so an exited parent and a
    // newer process that reuses its pid are different nodes.
    std::map<ProcessIdentity, std::vector<ProcessIdentity> > children;
    for (std::map<DWORD, ProcInfo>::const_iterator it = procs.begin(); it != procs.end(); ++it) {
        const ProcInfo& child = it->second;
        if (child.ppid == 0) continue;                 // no parent claimed
        if (child.ppid == child.pid) continue;         // self-edge in a malformed table
        const ProcessIdentity childId(child.pid, child.creationTime);
        std::map<DWORD, ProcInfo>::const_iterator pit = procs.find(child.ppid);
        // An unreadable parent (creation time 0) confirms nothing, as NextParentLinks never learns
        // a link from one: 0 would otherwise read as older than every child under its pid.
        if (pit != procs.end() && pit->second.creationTime != 0 &&
            pit->second.creationTime <= child.creationTime) {
            children[ProcessIdentity(child.ppid, pit->second.creationTime)].push_back(childId);
            continue;
        }
        // Parent not live, unreadable, or younger than the child: the live edge is stale.
        if (child.creationTime == 0) continue;
        ParentLinkMap::const_iterator lit = links.find(childId);
        if (lit != links.end() && lit->second.first == child.ppid) {
            children[lit->second].push_back(childId);
        }
    }
    // Exited identities a remembered chain passes through keep it joined.
    for (ParentLinkMap::const_iterator lit = links.begin(); lit != links.end(); ++lit) {
        if (IsLiveIdentity(procs, lit->first)) continue;   // a live child is indexed above
        children[lit->second].push_back(lit->first);
    }

    // Breadth-first from root, root included. The visited set both de-duplicates and caps
    // the walk, so a cyclic or malformed graph cannot hang the watcher thread.
    std::set<ProcessIdentity> visited;
    std::vector<ProcessIdentity> queue;
    const ProcessIdentity rootId(root, rit->second.creationTime);
    queue.push_back(rootId);
    visited.insert(rootId);
    out.push_back(root);

    const size_t cap = procs.size() + 1;
    for (size_t i = 0; i < queue.size() && out.size() < cap; ++i) {
        std::map<ProcessIdentity, std::vector<ProcessIdentity> >::const_iterator cit =
            children.find(queue[i]);
        if (cit == children.end()) continue;
        for (size_t k = 0; k < cit->second.size(); ++k) {
            const ProcessIdentity& child = cit->second[k];
            if (!visited.insert(child).second) continue;
            queue.push_back(child);
            if (IsLiveIdentity(procs, child)) out.push_back(child.first);
        }
    }
    return out;
}

bool FindRememberedParent(DWORD pid, ULONGLONG creationTime, DWORD& parentPid,
                          ULONGLONG& parentCreationTime) {
    if (creationTime == 0) return false;
    ParentLinksLock lock(false);
    const ParentLinkMap& links = TheParentLinks();
    ParentLinkMap::const_iterator it = links.find(ProcessIdentity(pid, creationTime));
    if (it == links.end()) return false;
    parentPid = it->second.first;
    parentCreationTime = it->second.second;
    return true;
}

#ifdef CD_TESTS
void ClearRememberedParentLinksForTests() {
    ParentLinksLock lock(true);
    TheParentLinks().clear();
    g_parentLinksAppliedSequence = 0;
}

size_t RememberedParentLinkCountForTests() {
    ParentLinksLock lock(false);
    return TheParentLinks().size();
}

ParentLinkMap ApplyParentLinksForTests(const std::map<DWORD, ProcInfo>& live,
                                       unsigned long long sequence) {
    return RememberParentLinks(live, sequence);
}

void SetTakeWalkErrorForTests(bool on) {
    g_testTakeWalkError.store(on, std::memory_order_relaxed);
}
#endif

// ---- ProcessSnapshot --------------------------------------------------------

const ProcInfo* ProcessSnapshot::Find(DWORD pid) const {
    std::map<DWORD, ProcInfo>::const_iterator it = procs_.find(pid);
    if (it == procs_.end()) return nullptr;
    return &it->second;
}

bool ProcessSnapshot::Take(const ProcessSnapshot* prev, int pollMs, int totalLogicalProcessors,
                           int autoPinPercent) {
    procs_.clear();
    links_.clear();

    // Real elapsed wall clock, not the nominal poll interval. A loaded machine oversleeps,
    // and dividing a real CPU-time delta by a too-small interval inflates every cpuPercent.
    const ULONGLONG now = GetTickCount64();
    if (prev != nullptr) {
        ULONGLONG delta = (now >= prev->takenAt_) ? (now - prev->takenAt_) : 0ULL;
        if (delta == 0ULL) delta = 1ULL;                       // never divide by zero
        if (delta > static_cast<ULONGLONG>(INT_MAX)) delta = static_cast<ULONGLONG>(INT_MAX);
        elapsedMs_ = static_cast<int>(delta);
    } else {
        elapsedMs_ = pollMs;
    }
    takenAt_ = now;

    // The sequence and the table it names are taken together, so a thread that drew a later
    // sequence cannot have captured an earlier table.
    unsigned long long sequence = 0;
    HANDLE snap = INVALID_HANDLE_VALUE;
    AcquireSRWLockExclusive(&g_snapshotOrderLock);
    sequence = ++g_snapshotSequence;
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    ReleaseSRWLockExclusive(&g_snapshotOrderLock);
    if (snap == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32W pe;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);

    if (!Process32FirstW(snap, &pe)) {
        CloseHandle(snap);
        return false;
    }

    // One buffer for the whole walk; the extended-length path limit is 32767 characters.
    std::vector<wchar_t> pathBuf(32768);

    const double denomBase =
        static_cast<double>(elapsedMs_) * 10000.0 * static_cast<double>(totalLogicalProcessors);
    const bool canComputePercent = (elapsedMs_ > 0) && (totalLogicalProcessors > 0);

    do {
        ProcInfo info;
        info.pid  = pe.th32ProcessID;
        info.ppid = pe.th32ParentProcessID;
        info.name = pe.szExeFile;
        info.threadCount = pe.cntThreads;

        const ProcInfo* old = (prev != nullptr) ? prev->Find(info.pid) : nullptr;

        // A pid we already read successfully last tick, still reporting the same image name
        // and the same parent pid: its path is carried when the creation time read below
        // matches. accessDenied entries are deliberately excluded so a process that becomes
        // readable is picked up rather than being written off forever.
        const bool known = (old != nullptr)
                        && !old->accessDenied
                        && old->creationTime != 0
                        && old->ppid == info.ppid
                        && old->name == info.name;

        // IDENTITY IS READ EVERY TICK, NEVER CARRIED. A pid reused by the same program under the
        // same parent pid shows the same name and parent pid, and a carried creation time would
        // make it the old process: Descendants would join the old process's still-live children
        // to it, and the remembered parent links would trust it. [M] 2026-12-08, 438 processes:
        // OpenProcess + GetProcessTimes + CloseHandle for all of them cost 0.91 ms a tick (what
        // the CPU% rule always paid), against 10.4 ms with the path read, which stays carried.
        //
        // PROCESS_QUERY_LIMITED_INFORMATION and nothing wider. No VM_READ, no VM_WRITE,
        // no VM_OPERATION, no ALL_ACCESS: an anti-cheat watching handle rights must see
        // a request that cannot be used to read or alter the game's memory.
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info.pid);
        if (h == nullptr) {
            // Keep the entry. A process we cannot read is still part of the tree, and the
            // user needs to be told it is blocked rather than have it silently vanish.
            info.accessDenied = true;
        } else {
            FILETIME ftCreate, ftExit, ftKernel, ftUser;
            if (GetProcessTimes(h, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
                info.creationTime = FileTimeToU64(ftCreate);
                info.cpuTime      = FileTimeToU64(ftKernel) + FileTimeToU64(ftUser);
            }

            // QueryFullProcessImageNameW dominates the cost of a tick. The path cannot
            // change under a live pid, so it is only read for a pid we have never seen
            // or one whose creationTime does NOT match the one we hold - i.e. exactly
            // the recycled-pid case, which must not inherit the old path.
            if (known && info.creationTime != 0 && info.creationTime == old->creationTime) {
                info.fullPath = old->fullPath;
            } else {
                DWORD chars = static_cast<DWORD>(pathBuf.size());
                if (QueryFullProcessImageNameW(h, 0, &pathBuf[0], &chars) && chars > 0) {
                    info.fullPath.assign(&pathBuf[0], chars);
                }
            }
            CloseHandle(h);
        }

        // CARRY-FORWARD GUARD: same pid is not the same process. Only inherit CPU history
        // when creationTime matches, so a recycled pid starts clean instead of inheriting a
        // stranger's CPU time and being auto-pinned on its very first tick.
        if (old != nullptr && old->creationTime == info.creationTime) {
            info.aboveThresholdTicks = old->aboveThresholdTicks;
            // old->cpuTime == 0 means there is no usable baseline: GetProcessTimes failed
            // last tick. Measuring against it would charge this process its whole lifetime
            // of CPU in one tick.
            if (canComputePercent && old->cpuTime != 0 && info.cpuTime > old->cpuTime) {
                const double used = static_cast<double>(info.cpuTime - old->cpuTime);
                double pct = (used / denomBase) * 100.0;
                if (pct < 0.0)   pct = 0.0;
                if (pct > 100.0) pct = 100.0;
                info.cpuPercent = pct;
            }
        }

        // With the rule off, no dwell accrues at all. Without this guard cpuPercent 0.0 >= 0
        // is true, so every process on the machine would bank a tick of dwell each poll and
        // the whole machine would qualify for auto-pinning the instant the rule came back on.
        if (autoPinPercent > 0 && info.cpuPercent >= static_cast<double>(autoPinPercent)) {
            ++info.aboveThresholdTicks;
        } else {
            info.aboveThresholdTicks = 0;
        }

        procs_[info.pid] = info;
    } while (Process32NextW(snap, &pe));
    DWORD walkEnd = GetLastError();   // ERROR_NO_MORE_FILES when the walk reached the end
#ifdef CD_TESTS
    if (g_testTakeWalkError.load(std::memory_order_relaxed)) walkEnd = ERROR_ACCESS_DENIED;
#endif

    CloseHandle(snap);
    if (walkEnd != ERROR_NO_MORE_FILES) {
        // A walk that stopped early is not the whole table: a process it missed reads as exited,
        // and a parent it missed breaks every live edge below it. Fail closed, as a snapshot that
        // could not start does, and teach the memory nothing.
        procs_.clear();
        return false;
    }
    // Every complete snapshot teaches the process-wide parent-link memory, and keeps the links built
    // from that memory and its own table for Descendants.
    links_ = RememberParentLinks(procs_, sequence);
    return true;
}

bool SpecIsPath(const std::wstring& spec) {
    return spec.find(L'\\') != std::wstring::npos;
}

bool SpecMatchesProcess(const std::wstring& spec, const std::wstring& name,
                        const std::wstring& fullPath) {
    if (spec.empty()) return false;
    const std::wstring& field = SpecIsPath(spec) ? fullPath : name;
    if (field.empty()) return false;          // unreadable path cannot match a path spec
    if (spec.find_first_of(L"*?") != std::wstring::npos) return GlobMatchI(spec, field);
    return IEqualsOrdinal(field, spec);
}

std::wstring ReadProcessImagePath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) return std::wstring();
    std::wstring path;
    wchar_t small[MAX_PATH * 2];
    DWORD chars = static_cast<DWORD>(sizeof(small) / sizeof(small[0]));
    if (QueryFullProcessImageNameW(h, 0, small, &chars) && chars > 0) {
        path.assign(small, chars);
    } else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        std::vector<wchar_t> large(32768);
        chars = static_cast<DWORD>(large.size());
        if (QueryFullProcessImageNameW(h, 0, &large[0], &chars) && chars > 0) {
            path.assign(&large[0], chars);
        }
    }
    CloseHandle(h);
    return path;
}

std::vector<DWORD> ProcessSnapshot::FindBySpec(const std::wstring& spec) const {
    std::vector<DWORD> out;
    if (spec.empty()) return out;
    for (std::map<DWORD, ProcInfo>::const_iterator it = procs_.begin(); it != procs_.end(); ++it) {
        const ProcInfo& p = it->second;
        if (SpecMatchesProcess(spec, p.name, p.fullPath)) out.push_back(p.pid);
    }
    return out;
}

std::vector<DWORD> ProcessSnapshot::Descendants(DWORD root) const {
    return DescendantsOf(procs_, links_, root);
}

// ---- Foreground tracking ----------------------------------------------------

void StartForegroundTracking() {
    if (g_foregroundHook != nullptr) return;   // already installed
    // WINEVENT_OUTOFCONTEXT: no DLL is injected into any other process, which is exactly
    // what we want next to an anti-cheat. WINEVENT_SKIPOWNPROCESS: our own tray window
    // coming forward is not a foreground game change.
    g_foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                       nullptr, &ForegroundWinEventProc, 0, 0,
                                       WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    // SEED IT. The hook only reports CHANGES, so until something moves the foreground there
    // is nothing cached and every read falls through to GetForegroundWindow(). This runs at
    // startup, before any window of ours can be in front, so whatever is there now is a real
    // answer and recording it means the fallback is never needed on the one path where it
    // gives the wrong one - the user opening Settings as the first thing they do.
    HWND hwnd = GetForegroundWindow();
    if (hwnd == nullptr) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != 0 && pid != GetCurrentProcessId())
        InterlockedExchange(&g_foregroundPid, static_cast<LONG>(pid));
}

void StopForegroundTracking() {
    if (g_foregroundHook != nullptr) {
        UnhookWinEvent(g_foregroundHook);
        g_foregroundHook = nullptr;
    }
    InterlockedExchange(&g_foregroundPid, 0);
}

DWORD ResolveForegroundPid(DWORD cached, DWORD live, DWORD selfPid) {
    if (live != 0 && (selfPid == 0 || live != selfPid)) return live;
    if (cached != 0) return cached;
    return 0;
}

bool PublishForegroundIfUnchanged(volatile LONG* slot, LONG expected, DWORD live) {
    return InterlockedCompareExchange(slot, static_cast<LONG>(live), expected) == expected;
}

DWORD GetForegroundPid() {
    const LONG cached = InterlockedCompareExchange(&g_foregroundPid, 0, 0);
    DWORD live = 0;
#ifdef CD_TESTS
    if (g_testForegroundWindowPidActive.load(std::memory_order_relaxed)) {
        live = g_testForegroundWindowPid.load(std::memory_order_relaxed);
    } else
#endif
    {
        HWND hwnd = GetForegroundWindow();
        if (hwnd != nullptr) {
            live = ResolveGhostWindowPid(hwnd);
            if (live == 0) GetWindowThreadProcessId(hwnd, &live);
        }
    }

    const DWORD selfPid = GetCurrentProcessId();
    const DWORD resolved = ResolveForegroundPid(static_cast<DWORD>(cached), live, selfPid);
    if (live != 0 && (selfPid == 0 || live != selfPid))
        PublishForegroundIfUnchanged(&g_foregroundPid, cached, live);
    return resolved;
}

#ifdef CD_TESTS
void SetForegroundWindowPidForTests(bool active, DWORD pid) {
    g_testForegroundWindowPid.store(pid, std::memory_order_relaxed);
    g_testForegroundWindowPidActive.store(active, std::memory_order_relaxed);
}

void SetForegroundCacheForTests(DWORD pid) {
    InterlockedExchange(&g_foregroundPid, static_cast<LONG>(pid));
}
#endif

void SetForegroundChangeEvent(HANDLE event) {
    g_foregroundChangeEvent.store(event, std::memory_order_release);
}

DWORD ResolveGhostWindowPid(HWND hwnd) {
    if (hwnd == nullptr) return 0;

    wchar_t className[32] = {};
    const int length = ::GetClassNameW(hwnd, className, _countof(className));
    if (length <= 0 || std::wcscmp(className, L"Ghost") != 0) return 0;

    GhostApi& api = TheGhostApi();
    if (api.hungWindowFromGhostWindow == nullptr) return 0;
    const HWND hung = api.hungWindowFromGhostWindow(hwnd);
    if (hung == nullptr) return 0;

    DWORD pid = 0;
    ::GetWindowThreadProcessId(hung, &pid);
    return pid;
}

int GetTotalLogicalProcessors() {
    // ALL_PROCESSOR_GROUPS, so a >64-thread machine is counted whole rather than one group.
    static const int kCount = []() -> int {
        const DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        return (n == 0) ? 1 : static_cast<int>(n);
    }();
    return kCount;
}

}  // namespace cd
