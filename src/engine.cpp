// Game Optimizer - the decision loop and the threading contract.
//
// See engine.h for the contract this file implements. Two things are worth repeating here
// because they are the parts a later edit is most likely to break:
//
//   * ComputeDesired and BuildTooltip are PURE. No Win32, no globals, no I/O. They are the
//     seam the unit tests drive with synthetic snapshots, which is the only way the
//     precedence rules get covered without a running game.
//   * The applier is NEVER called while the status mutex is held. OpenProcess on a busy
//     machine can block for milliseconds; the UI thread reads status under that same mutex
//     and must never be parked behind a syscall.
#define WIN32_LEAN_AND_MEAN
#include "engine.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>
#include <thread>

#include "agent_transition.h"
#include "applier.h"
#include "apply_rules.h"
#include "bgpause_policy.h"
#include "bgpause_text.h"
#include "dpc_monitor.h"
#include "procwatch.h"
#include "suspender.h"
#include "util.h"

namespace cd {

// ---------------------------------------------------------------------------
// Pure helpers
// ---------------------------------------------------------------------------

namespace {

// PIDs 0 (System Idle) and 4 (System) are never governed under any configuration, including
// a user-edited exclusion list that omits them.
inline bool IsReservedPid(DWORD pid) {
    return pid == 0 || pid == 4;
}

struct PriorityChange {
    DWORD pid = 0;
    ULONGLONG creationTime = 0;
    DWORD originalClass = 0;
};

struct Core0DodgeRecord {
    std::wstring profile;
    DWORD pid = 0;
    ULONGLONG creationTime = 0;
};

typedef std::pair<DWORD, ULONGLONG> PriorityKey;

bool CreationTimeOnHandle(HANDLE process, ULONGLONG& out) {
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return false;
    out = (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) |
          static_cast<ULONGLONG>(created.dwLowDateTime);
    return out != 0;
}

bool LiveProcessMatchesCreation(DWORD pid, ULONGLONG expectedCreationTime) {
    if (pid == 0 || expectedCreationTime == 0) return false;
    HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) return false;
    ULONGLONG liveCreation = 0;
    const bool matches = CreationTimeOnHandle(process, liveCreation) &&
                         liveCreation == expectedCreationTime;
    ::CloseHandle(process);
    return matches;
}

bool OpenPriorityProcess(DWORD pid, ULONGLONG expectedCreationTime,
                         HANDLE& process, DWORD& error) {
    process = nullptr;
    error = ERROR_SUCCESS;
    if (pid == 0 || expectedCreationTime == 0) {
        error = ERROR_INVALID_DATA;
        return false;
    }

    SetLastError(ERROR_SUCCESS);
    process = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION,
                           FALSE, pid);
    if (process == nullptr) {
        error = GetLastError();
        return false;
    }

    ULONGLONG liveCreationTime = 0;
    if (!CreationTimeOnHandle(process, liveCreationTime)) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
        CloseHandle(process);
        process = nullptr;
        return false;
    }
    if (liveCreationTime != expectedCreationTime) {
        error = ERROR_INVALID_DATA;
        CloseHandle(process);
        process = nullptr;
        return false;
    }
    return true;
}

void LogPriorityRefusalOnce(std::set<PriorityKey>& refusals,
                            DWORD pid, ULONGLONG creationTime,
                            const wchar_t* action, DWORD error) {
    if (!refusals.insert(std::make_pair(pid, creationTime)).second) return;
    LogLine(L"engine: %s priority for pid %lu was refused (err %lu); not retried this run",
            action, static_cast<unsigned long>(pid), static_cast<unsigned long>(error));
}

void LogCore0StateChange(const Core0HotState& state, bool dodged, bool gameMaskHasCore0,
                         bool maskCanDodge = true) {
    const std::wstring hint = Core0HintText(state, dodged, gameMaskHasCore0, maskCanDodge);
    if (hint.empty()) {
        LogLine(L"engine: Core 0 is cold");
    } else {
        LogLine(L"engine: %s", hint.c_str());
    }
}

#ifdef CD_TESTS
bool ConsumeSnapshotFailureForTests(std::atomic<int>& remaining) {
    int count = remaining.load(std::memory_order_relaxed);
    while (count > 0 &&
           !remaining.compare_exchange_weak(count, count - 1, std::memory_order_relaxed)) {
    }
    return count > 0;
}
#endif

// NOTIFYICONDATA::szTip is 128 wide chars INCLUDING the terminator. A longer string is
// silently rejected by the shell - the icon simply keeps its old tip - so truncate here
// rather than discovering it as a missing-tooltip bug.
std::wstring ClampTip(std::wstring s) {
    const size_t kMax = 127;
    if (s.size() <= kMax) return s;
    s.resize(kMax - 3);
    s += L"...";
    return s;
}

bool SameGoverned(const std::vector<GovernedProcess>& a,
                  const std::vector<GovernedProcess>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].pid != b[i].pid) return false;
        if (a[i].blocked != b[i].blocked) return false;
        if (a[i].applyResult != b[i].applyResult) return false;
        // Compared, or the settings window is never told that the auto-pinned SET moved while
        // the count and the masks stayed the same - which is the one transition the new
        // readout exists to show.
        if (a[i].autoPinned != b[i].autoPinned) return false;
        // Compared for exactly the reason autoPinned is. The extreme-mode sweep churns - a
        // background app starts, an installer exits - and if only the COUNT were compared the
        // window would keep showing the set it saw when the game launched.
        if (a[i].extremeSwept != b[i].extremeSwept) return false;
        if (a[i].maskName != b[i].maskName) return false;
        if (a[i].name != b[i].name) return false;
    }
    return true;
}

bool SamePausedGames(const std::vector<PausedGameInfo>& a,
                     const std::vector<PausedGameInfo>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].profile != b[i].profile || a[i].exeName != b[i].exeName ||
            a[i].pid != b[i].pid || a[i].manual != b[i].manual ||
            a[i].pausedBy != b[i].pausedBy) return false;
    }
    return true;
}

bool SamePausableGames(const std::vector<PausableGameInfo>& a,
                       const std::vector<PausableGameInfo>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].profile != b[i].profile || a[i].exeName != b[i].exeName ||
            a[i].pid != b[i].pid || a[i].paused != b[i].paused ||
            a[i].inFront != b[i].inFront) return false;
    }
    return true;
}

// Everything the tray would render. lastTickMs is deliberately excluded: it jitters by a
// millisecond on every tick and would otherwise post a window message four times a second
// forever.
bool StatusEquivalent(const EngineStatus& a, const EngineStatus& b) {
    return a.active == b.active
        && a.paused == b.paused
        && a.gamePid == b.gamePid
        && a.gameProcCount == b.gameProcCount
        && a.heavyCount == b.heavyCount
        && a.blockedCount == b.blockedCount
        && a.staleTopology == b.staleTopology
        // Included so the tray is told when AMD's agent appears or disappears mid-session.
        // It does not jitter - it changes only when a process starts or exits - so it cannot
        // cause the per-tick message storm lastTickMs would.
        && a.amdVCacheAgentActive == b.amdVCacheAgentActive
        && a.core0Hot == b.core0Hot
        && a.core0Dodged == b.core0Dodged
        && a.gameMaskCanDodge == b.gameMaskCanDodge
        && a.gamePriorityRaised == b.gamePriorityRaised
        && a.heavyPriorityCapped == b.heavyPriorityCapped
        && a.profileName == b.profileName
        && a.gameMaskName == b.gameMaskName
        && a.heavyMaskName == b.heavyMaskName
        && a.tooltip == b.tooltip
        && SameGoverned(a.governed, b.governed)
        && SamePausedGames(a.pausedGames, b.pausedGames)
        && SamePausableGames(a.pausableGames, b.pausableGames)
        && a.pauseNotice == b.pauseNotice
        && a.pauseNoticeSeq == b.pauseNoticeSeq;
}

// Resolve a mask NAME to CPU Set Ids. An empty name means "clear" and is legal. A non-empty
// name that is not in the config is a broken config: report it, do not guess, and above all
// do not fall through to the empty-ids path, which would silently CLEAR a process the user
// asked to have pinned.
// QueryPerformanceFrequency is fixed for the lifetime of the system (documented since
// Windows XP), so it is read once. Returned as ticks-per-microsecond so the hot path is a
// single division. A failed or absurd frequency degrades to 1.0, which produces obviously
// wrong numbers rather than a divide by zero.
double QpcTicksPerMicro() {
    static const double kPerUs = []() -> double {
        LARGE_INTEGER f;
        if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) return 1.0;
        return static_cast<double>(f.QuadPart) / 1000000.0;
    }();
    return kPerUs;
}

// The candidate executables a profile matches on.
//
// A profile has exactly one: Profile::game, verbatim. It may be a full path, and a path is
// never split - '|' is illegal in a Windows filename, which is why config.h uses it as the
// separator for its list-valued keys.
//
// IT STILL RETURNS A VECTOR, AND THAT OUTLIVED ITS CAUSE ON PURPOSE. Until v0.5.4 an All
// Games profile carried a PIPE-SEPARATED candidate list in this same field, which is why
// this returns a list and why LowestLiveGamePid loops. The list is gone; the shape stays,
// because both callers are correct as written and collapsing them to a single spec would be
// a change with no behavioural benefit and a real chance of breaking the lowest-pid rule.
std::vector<std::wstring> GameSpecs(const Profile& p) {
    std::vector<std::wstring> specs;
    if (p.game.empty()) return specs;
    specs.push_back(p.game);
    return specs;
}

// Whether a LIVE process belongs to this game, for SuspendOptions::isGameProcess: the matcher
// the tick's FindBySpec applies to the same specs, asked by the suspender against its own
// process table at each foreground check, so a process the game started after the last tick
// counts too (Council round 19b, 2026-12-10).
// ponytail: a path spec reads every live process's path at each check (one OpenProcess each,
// four checks per pause); a name spec reads none. Upgrade path: reuse the tick snapshot's
// cached paths for processes whose creation time it already holds.
std::function<bool(DWORD, const std::wstring&)> GameProcessMatcher(const Profile& profile) {
    const std::vector<std::wstring> specs = GameSpecs(profile);
    return [specs](DWORD pid, const std::wstring& name) {
        for (size_t s = 0; s < specs.size(); ++s) {
            const std::wstring path =
                SpecIsPath(specs[s]) ? ReadProcessImagePath(pid) : std::wstring();
            if (SpecMatchesProcess(specs[s], name, path)) return true;
        }
        return false;
    };
}

// Lowest live, non-reserved pid matching ANY of the profile's candidates, or false when the
// profile matches nothing. Lowest rather than first-seen so the choice is deterministic
// across ticks and across the two callers below.
bool LowestLiveGamePid(const ProcessSnapshot& snap, const Profile& p, DWORD& outPid) {
    outPid = 0;
    bool found = false;
    const std::vector<std::wstring> specs = GameSpecs(p);
    for (size_t s = 0; s < specs.size(); ++s) {
        const std::vector<DWORD> hits = snap.FindBySpec(specs[s]);
        for (size_t h = 0; h < hits.size(); ++h) {
            const DWORD pid = hits[h];
            if (IsReservedPid(pid)) continue;
            if (!found || pid < outPid) { outPid = pid; found = true; }
        }
    }
    if (!found) outPid = 0;
    return found;
}

std::vector<DWORD> MatchedGamePids(const ProcessSnapshot& snap, const Profile& profile) {
    std::vector<DWORD> matchedPids;
    const std::vector<std::wstring> specs = GameSpecs(profile);
    for (size_t s = 0; s < specs.size(); ++s) {
        const std::vector<DWORD> hits = snap.FindBySpec(specs[s]);
        matchedPids.insert(matchedPids.end(), hits.begin(), hits.end());
    }
    std::sort(matchedPids.begin(), matchedPids.end());
    matchedPids.erase(std::unique(matchedPids.begin(), matchedPids.end()), matchedPids.end());
    return matchedPids;
}

bool GameOwnsForeground(const ProcessSnapshot& snap, const std::vector<DWORD>& matchedPids,
                        DWORD foregroundPid) {
    if (foregroundPid == 0) return false;
    for (DWORD pid : matchedPids) {
        if (pid == foregroundPid) return true;
        const std::vector<DWORD> family = snap.Descendants(pid);
        if (std::find(family.begin(), family.end(), foregroundPid) != family.end()) return true;
    }
    return false;
}

std::vector<PauseCandidateProc> BuildPauseCandidates(
    const ProcessSnapshot& snap, const Config& cfg, const Profile& profile, DWORD foregroundPid,
    const std::set<DWORD>& selfFamily) {
    const std::vector<DWORD> matchedPids = MatchedGamePids(snap, profile);
    std::vector<PauseCandidateProc> candidates;
    candidates.reserve(matchedPids.size());
    for (size_t m = 0; m < matchedPids.size(); ++m) {
        const DWORD pid = matchedPids[m];
        const ProcInfo* pi = snap.Find(pid);
        if (pi == nullptr) continue;
        PauseCandidateProc candidate;
        candidate.pid = pid;
        candidate.creationTime = pi->creationTime;
        ReadWorkingSetBytes(pid, candidate.workingSetBytes);
        candidate.threadCount = pi->threadCount;
        candidate.hasWindow = !EnumGameWindows(pid).empty();
        candidate.isForeground = pid == foregroundPid;
        candidate.isSelfOrChild = selfFamily.count(pid) != 0;
        candidate.excluded = cfg.IsExcluded(pi->name);
        candidate.reserved = IsReservedPid(pid);
        candidates.push_back(candidate);
    }
    return candidates;
}

bool ResolveMask(const Config& cfg, const std::wstring& name, std::vector<ULONG>& ids) {
    ids.clear();
    if (name.empty()) return true;
    const Mask* m = cfg.FindMask(name);
    if (!m) return false;
    ids = m->ids;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// ComputeDesired - pure
// ---------------------------------------------------------------------------

bool ExtremeSweepActive(const Profile& p) {
    return p.extremeMode && !p.heavyMask.empty();
}

std::wstring SkipCore0MaskName(const std::wstring& gameMaskName) {
    return gameMaskName + L" (skip Core 0)";
}

bool ShouldRepauseNullForeground(bool enginePaused, const Profile* setting, bool manual,
                                const Profile* pauser, const Profile* front) {
    if (!manual && front != nullptr && front->enabled && !front->pauseOthers) return false;
    return !enginePaused && setting != nullptr && setting->enabled &&
           setting->pauseInBackground &&
           (manual || pauser == nullptr || pauser->pauseOthers);
}

bool NullForegroundHasNewPress(unsigned previousInput, unsigned currentInput) {
    return (currentInput & ~previousInput) != 0;
}

bool NullForegroundEntryOwnsForeground(
    DWORD foregroundPid, DWORD recordPid, const std::vector<DWORD>& recordDescendants) {
    if (foregroundPid == 0) return false;
    if (foregroundPid == recordPid) return true;
    return std::find(recordDescendants.begin(), recordDescendants.end(), foregroundPid) !=
           recordDescendants.end();
}

// Windows reports NO foreground window from the moment a game is chosen until that game's own
// window thread takes the activation. So while it stays NULL the switch is still pending, and the
// decision waits: 600 ms after the last NULL sample, at most 10 s after the episode began. A fixed
// 600 ms from the start suspended a large game again before it could answer (nine times in a row
// for PBZ on 2026-12-11, until the operator used the tray). With no switch input (mouse button,
// Alt, Tab, Win) in the 2 s before the episode or during it, the NULL is more likely a display
// change than a choice: at most 3 s, which still covers a switch made with a controller.
// ponytail: the bounds do not tell a slow game from a foreground that belongs to nobody. Probe the
// game's window with WM_NULL to tell them apart if that ever matters.
ULONGLONG NullForegroundDeadline(ULONGLONG startedMs, ULONGLONG lastNullMs, ULONGLONG inputMs) {
    const ULONGLONG cap = inputMs + 2000ull >= startedMs ? 10000ull : 3000ull;
    return (std::min)(lastNullMs + 600ull, startedMs + cap);
}

std::vector<size_t> SelectForegroundResumes(
    const std::vector<std::pair<DWORD, ULONGLONG>>& paused, DWORD foregroundPid,
    const std::function<Descent(DWORD, DWORD, ULONGLONG)>& descent) {
    std::vector<size_t> selected;
    if (foregroundPid == 0) return selected;

    for (size_t i = 0; i < paused.size(); ++i) {
        if (paused[i].first == foregroundPid) selected.push_back(i);
    }
    if (!selected.empty()) return selected;

    for (size_t i = 0; i < paused.size(); ++i) {
        if (descent(foregroundPid, paused[i].first, paused[i].second) == Descent::Yes) {
            selected.push_back(i);
        }
    }
    return selected;
}

// The synthetic E1 name is intentionally absent from the saved Config. Settings and the
// Inspect view still need the exact ids that the watcher assigned, so resolve that name back
// to its saved base mask and apply the same topology transform E1 used.
bool ResolveExtremeInspectMask(const Config& cfg, const Topology& topo,
                               const std::wstring& maskName,
                               std::wstring& baseMaskName,
                               std::vector<ULONG>& ids) {
    const std::wstring suffix = L" (skip Core 0)";
    if (maskName.size() <= suffix.size() ||
        !IEquals(maskName.substr(maskName.size() - suffix.size()), suffix)) {
        return false;
    }
    const std::wstring baseName = maskName.substr(0, maskName.size() - suffix.size());
    const Mask* base = cfg.FindMask(baseName);
    if (base == nullptr) return false;
    baseMaskName = base->name;
    ids = StripCore0Ids(topo, base->ids);
    return true;
}

namespace {

bool IsNormalInputDesktop() {
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (desktop == nullptr) return false;

    wchar_t name[64] = {};
    DWORD needed = 0;
    const bool read = GetUserObjectInformationW(desktop, UOI_NAME, name,
                                                static_cast<DWORD>(sizeof(name)), &needed) != FALSE;
    const bool normal = read && IEquals(name, L"Default");
    CloseDesktop(desktop);
    return normal;
}

}  // namespace

bool HeavyPriorityNeedsCap(DWORD priorityClass) {
    return priorityClass == ABOVE_NORMAL_PRIORITY_CLASS ||
           priorityClass == HIGH_PRIORITY_CLASS;
}

bool GamePriorityNeedsRaise(DWORD priorityClass) {
    return priorityClass == IDLE_PRIORITY_CLASS ||
           priorityClass == BELOW_NORMAL_PRIORITY_CLASS ||
           priorityClass == NORMAL_PRIORITY_CLASS ||
           priorityClass == ABOVE_NORMAL_PRIORITY_CLASS;
}

bool ExtremeSweepEligible(const Config& cfg,
                          DWORD pid,
                          const std::wstring& exeBaseName,
                          const std::set<DWORD>& gameSet,
                          const std::set<DWORD>& selfSet) {
    if (IsReservedPid(pid)) return false;
    // No name means the exclusion list could not be consulted. See engine.h.
    if (exeBaseName.empty()) return false;
    if (gameSet.find(pid) != gameSet.end()) return false;
    if (selfSet.find(pid) != selfSet.end()) return false;
    if (cfg.IsExcluded(exeBaseName)) return false;
    return true;
}

std::map<DWORD, std::wstring> ComputeDesired(const ProcessSnapshot& snap,
                                             const Config& cfg,
                                             DWORD foregroundPid,
                                             std::vector<std::wstring>& sticky,
                                             const Profile** matchedProfile,
                                             DWORD selfPid,
                                             std::set<DWORD>* autoPinnedOut,
                                             std::set<DWORD>* extremeSweptOut,
                                             ProfileSelection* selection) {
    std::map<DWORD, std::wstring> desired;
    if (matchedProfile) *matchedProfile = nullptr;
    if (autoPinnedOut) autoPinnedOut->clear();
    if (extremeSweptOut) extremeSweptOut->clear();

    // A caller with no state of its own gets a fresh one. ONE code path, not two: every rule
    // below runs against `sel` whether the watcher owns it or this line invented it, so a
    // stateless call cannot drift away from the stateful one.
    ProfileSelection localSel;
    ProfileSelection& sel = selection ? *selection : localSel;

    // --- Rule 1: the ENABLED SPECIFIC profile that owns the FOREGROUND. -------------------
    //
    // EVERY matching profile is gathered, not just the first. Stopping at the first one - in
    // config-file order - is exactly the defect this rule was rewritten to fix: on the
    // reference machine Palworld sits above Overwatch 2 in config.ini, so with both games
    // alive Palworld took the V-Cache mask no matter which one was on screen.
    std::vector<SelectionCandidate> cands;
    std::vector<const Profile*> candProf;
    std::vector<DWORD> candPid;
    for (size_t i = 0; i < cfg.profiles.size(); ++i) {
        const Profile& p = cfg.profiles[i];
        if (!p.enabled) continue;
        if (p.game.empty()) continue;
        DWORD pid = 0;
        if (!LowestLiveGamePid(snap, p, pid)) continue;
        SelectionCandidate c;
        c.name = p.name;
        c.ownsForeground = false;
        cands.push_back(c);
        candProf.push_back(&p);
        candPid.push_back(pid);
    }


    // WHOSE WINDOW IS ON SCREEN. The foreground window is very often NOT the game process
    // itself - a launcher, a child window, an anti-cheat shim or a second executable the
    // game spawned - so membership is tested against the game's whole family.
    //
    // Descendants() is reused rather than re-walked, for the same reason rule 4 reuses it:
    // it is the one place that knows a ppid is only an edge when the parent is live AND was
    // created no later than the child, and a second walk would be a second chance to get the
    // pid-reuse guard wrong.
    //
    // THE WALK IS SKIPPED ENTIRELY BELOW TWO CANDIDATES, and that is a proof rather than an
    // optimisation: with one candidate ChooseProfile returns index 0 whether or not it owns
    // the foreground - there is no incumbent to defend and no challenger to prefer - so the
    // flag cannot change the answer. ONE GAME RUNNING THEREFORE COSTS EXACTLY NOTHING, which
    // is the strongest form of "the single-game behaviour is unchanged". Test AA13 pins the
    // invariant this rests on, so the shortcut cannot outlive its own justification.
    //
    // ponytail: Descendants() rebuilds its child index on every call, so the worst case here
    // is one index build per candidate on the ticks where the foreground belongs to none of
    // them (a browser, the desktop). Measured shape: ~250 processes, and it stops at the
    // first owner. If a machine ever runs enough enabled profiles for that to show in
    // lastTickMs, the upgrade is one shared child index built per tick and passed in.
    if (cands.size() > 1 && foregroundPid != 0 && !IsReservedPid(foregroundPid)) {
        for (size_t i = 0; i < cands.size(); ++i) {
            if (candPid[i] == foregroundPid) { cands[i].ownsForeground = true; break; }
            const std::vector<DWORD> fam = snap.Descendants(candPid[i]);
            bool owns = false;
            for (size_t f = 0; f < fam.size(); ++f) {
                if (fam[f] == foregroundPid) { owns = true; break; }
            }
            if (owns) { cands[i].ownsForeground = true; break; }
        }
    }

    const int pick = ChooseProfile(cands, ForegroundSwitchDwellTicks(cfg.pollMs), sel);

    const Profile* prof = nullptr;
    DWORD gamePid = 0;
    if (pick >= 0) {
        prof = candProf[static_cast<size_t>(pick)];
        gamePid = candPid[static_cast<size_t>(pick)];
    }

    // No profile matches: nothing is governed anywhere, and the sticky auto-pin list is
    // dropped. This is what makes "no game running means no masks anywhere" true rather
    // than merely usually true.
    if (!prof) {
        sticky.clear();
        return desired;
    }
    if (matchedProfile) *matchedProfile = prof;

    // --- Rule 2: gameSet = game pid + descendants, minus exclusions. ---------------------
    // The game ROOT is included even when its own basename is on the exclusion list: the
    // user named it as the game, which is an explicit instruction and outranks the generic
    // list. Excluded DESCENDANTS are dropped - an anti-cheat service is a child of the game
    // and belongs on the whole machine.
    std::set<DWORD> gameSet;
    gameSet.insert(gamePid);
    {
        std::vector<DWORD> fam = snap.Descendants(gamePid);
        for (size_t i = 0; i < fam.size(); ++i) {
            DWORD pid = fam[i];
            if (pid == gamePid) continue;
            if (IsReservedPid(pid)) continue;
            const ProcInfo* pi = snap.Find(pid);
            if (!pi) continue;
            if (cfg.IsExcluded(pi->name)) continue;
            gameSet.insert(pid);
        }
    }

    // --- Rule 3: heavySet, honoured even when the name is also excluded. -----------------
    std::set<DWORD> heavySet;
    for (size_t i = 0; i < prof->heavy.size(); ++i) {
        const std::wstring& spec = prof->heavy[i];
        if (spec.empty()) continue;
        std::vector<DWORD> hits = snap.FindBySpec(spec);
        for (size_t h = 0; h < hits.size(); ++h) {
            DWORD pid = hits[h];
            if (IsReservedPid(pid)) continue;
            heavySet.insert(pid);
        }
    }

    // --- Rule 4: autoSet. ----------------------------------------------------------------
    //
    // OUR OWN SUBTREE IS NEVER A CANDIDATE. GameOptimizer.exe is on the default exclusion
    // list, but an exclusion is matched by NAME and our children do not share our name: the
    // sponsor panel runs in msedgewebview2.exe, which spawns children of its own, and every
    // one of them was being auto-pinned. Adding that name to the exclusion list would spare
    // the wrong processes - the same executable hosts unrelated trees under Windows' own
    // SearchHost.exe - so the test is descent from selfPid, not the image name.
    //
    // Descendants() is reused rather than re-walked here on purpose: it is the one place
    // that knows a ppid is only an edge when the parent is live AND was created no later
    // than the child, and a second walk would be a second chance to get that wrong.
    std::set<DWORD> selfSet;
    if (selfPid != 0 && !IsReservedPid(selfPid) && snap.Find(selfPid) != nullptr) {
        const std::vector<DWORD> mine = snap.Descendants(selfPid);
        selfSet.insert(mine.begin(), mine.end());
    }

    std::set<DWORD> autoSet;
    if (prof->autoPin) {
        // FIXED DEBOUNCE, in ticks. autoPinSeconds is no longer a user setting - the seconds
        // control is gone from the UI - so the qualification is a constant number of
        // consecutive above-threshold samples (config.h::kAutoPinDebounceTicks) rather than a
        // wall-clock dwell derived from pollMs. The debounce still exists because auto-pin is
        // STICKY: firing on a single sample would let a momentary spike strand a process on
        // the background mask for the whole session.

        // New qualifiers are only ADMITTED while the foreground window belongs to the game.
        const bool gameHasForeground = (gameSet.find(foregroundPid) != gameSet.end());
        if (gameHasForeground) {
            const std::map<DWORD, ProcInfo>& all = snap.All();
            for (std::map<DWORD, ProcInfo>::const_iterator it = all.begin(); it != all.end(); ++it) {
                DWORD pid = it->first;
                if (IsReservedPid(pid)) continue;
                if (gameSet.find(pid) != gameSet.end()) continue;
                if (selfSet.find(pid) != selfSet.end()) continue;
                if (cfg.IsExcluded(it->second.name)) continue;
                if (it->second.aboveThresholdTicks < kAutoPinDebounceTicks) continue;

                // Admission is per executable because that is the unit the settings list
                // presents and rule 3 already uses. Keep the snapshot's basename verbatim;
                // FindBySpec applies the same ordinal case-insensitive matching as rule 3.
                const std::wstring& exeName = it->second.name;
                if (exeName.empty()) continue;
                bool alreadyAdmitted = false;
                for (size_t i = 0; i < sticky.size(); ++i) {
                    if (IEquals(sticky[i], exeName)) { alreadyAdmitted = true; break; }
                }
                if (!alreadyAdmitted) sticky.push_back(exeName);
            }
        }

        // Once admitted, an executable name stays sticky while the game runs, regardless of
        // current CPU%, foreground, or whether all of its processes briefly exit. Expanding
        // through the same matcher as rule 3 every tick makes later processes join without
        // attaching session state to a reusable pid. Every group member is then vetted on
        // its own: expansion must not smuggle a reserved, game, excluded, or self pid in.
        for (size_t i = 0; i < sticky.size(); ++i) {
            const std::vector<DWORD> hits = snap.FindBySpec(sticky[i]);
            for (size_t h = 0; h < hits.size(); ++h) {
                const DWORD pid = hits[h];
                if (IsReservedPid(pid)) continue;
                if (gameSet.find(pid) != gameSet.end()) continue;
                if (selfSet.find(pid) != selfSet.end()) continue;
                const ProcInfo* pi = snap.Find(pid);
                if (!pi || cfg.IsExcluded(pi->name)) continue;
                autoSet.insert(pid);
            }
        }
    } else {
        sticky.clear();
    }

    // --- Rule 4b: EXTREME GAME MODE. -----------------------------------------------------
    //
    // THE ONE RULE THAT MOVES A PROCESS NOBODY NAMED AND NOTHING MEASURED. Rules 3 and 4
    // between them still leave the whole rest of the machine unmasked - measured on the
    // reference desktop, 226 live processes of which 135 had used CPU time - and every one of
    // those is free to be scheduled onto the game's own group. This rule closes that gap by
    // putting EVERY remaining process on the profile's heavy mask for as long as the profile
    // is governing.
    //
    // IT ONLY RUNS WHILE A PROFILE IS GOVERNING. That is not a check written here: control
    // never reaches this point unless `prof` matched, because the no-match path returned an
    // empty map far above. Stop the game and the diff in Engine::Impl::Tick clears every one
    // of these on the next tick, exactly as it does for rules 3 and 4.
    //
    // EVERY exclusion is honoured, default and user, with no override - see
    // ExtremeSweepEligible. That is the single most important line in this rule.
    std::set<DWORD> extremeSet;
    if (ExtremeSweepActive(*prof)) {
        const std::map<DWORD, ProcInfo>& all = snap.All();
        for (std::map<DWORD, ProcInfo>::const_iterator it = all.begin(); it != all.end(); ++it) {
            if (!ExtremeSweepEligible(cfg, it->first, it->second.name, gameSet, selfSet))
                continue;
            extremeSet.insert(it->first);
        }
    }

    // --- Rule 5: gameSet beats heavySet beats autoSet beats extremeSet. ------------------
    for (std::set<DWORD>::const_iterator it = gameSet.begin(); it != gameSet.end(); ++it)
        desired[*it] = prof->gameMask;
    for (std::set<DWORD>::const_iterator it = heavySet.begin(); it != heavySet.end(); ++it) {
        if (gameSet.find(*it) != gameSet.end()) continue;
        desired[*it] = prof->heavyMask;
    }
    for (std::set<DWORD>::const_iterator it = autoSet.begin(); it != autoSet.end(); ++it) {
        if (gameSet.find(*it) != gameSet.end()) continue;
        if (heavySet.find(*it) != heavySet.end()) continue;
        desired[*it] = prof->heavyMask;
        // Reported HERE and not from autoSet, so the published set is exactly the pids whose
        // mask this rule actually decided. A pid autoSet also holds but gameSet or heavySet
        // won would otherwise be labelled "the app chose this" in the UI when the user did.
        if (autoPinnedOut) autoPinnedOut->insert(*it);
    }
    for (std::set<DWORD>::const_iterator it = extremeSet.begin(); it != extremeSet.end(); ++it) {
        if (gameSet.find(*it) != gameSet.end()) continue;
        if (heavySet.find(*it) != heavySet.end()) continue;
        if (autoSet.find(*it) != autoSet.end()) continue;
        desired[*it] = prof->heavyMask;
        // Same reasoning as autoPinnedOut, and it matters more here: a process rule 4 picked
        // on measured CPU% carries the AUTO tag the settings window shows, and re-attributing
        // it to the blanket sweep would take that tag away from the rule that earned it.
        if (extremeSweptOut) extremeSweptOut->insert(*it);
    }

    return desired;
}

// ---------------------------------------------------------------------------
// AutoPinnedExeNames - pure
// ---------------------------------------------------------------------------

std::vector<std::wstring> AutoPinnedExeNames(const EngineStatus& st,
                                             const std::vector<std::wstring>& alreadyListed) {
    std::set<std::wstring> skip;
    for (size_t i = 0; i < alreadyListed.size(); ++i) {
        const std::wstring key = ToLower(BaseName(Trim(alreadyListed[i])));
        if (!key.empty()) skip.insert(key);
    }

    // Keyed on the lowercased basename, valued with the casing the SNAPSHOT reported, so the
    // row reads "NVIDIA Broadcast.exe" rather than a flattened one. Sorted by the key, which
    // is what makes the order stable across ticks: a list that re-ordered itself once a
    // second would be unreadable, and this is redrawn once a second.
    std::map<std::wstring, std::wstring> byKey;
    for (size_t i = 0; i < st.governed.size(); ++i) {
        const GovernedProcess& g = st.governed[i];
        if (!g.autoPinned) continue;
        const std::wstring name = BaseName(Trim(g.name));
        if (name.empty()) continue;                   // unreadable: nothing honest to print
        const std::wstring key = ToLower(name);
        if (skip.find(key) != skip.end()) continue;
        if (byKey.find(key) == byKey.end()) byKey[key] = name;
    }

    std::vector<std::wstring> out;
    out.reserve(byKey.size());
    for (std::map<std::wstring, std::wstring>::const_iterator it = byKey.begin();
         it != byKey.end(); ++it) {
        out.push_back(it->second);
    }
    return out;
}

// ---------------------------------------------------------------------------
// ExtremeSweptExes / ExtremeSweptProcessCount - pure
// ---------------------------------------------------------------------------

namespace {

// Count-descending, then by the LOWERCASED name so the order cannot change when the same
// executable is reported with different casing by two snapshots. A stable, total order
// matters more than it looks: this list is rebuilt once a second and a tie broken by
// anything unstable would make the rows dance.
bool SweptExeLess(const SweptExe& a, const SweptExe& b) {
    if (a.count != b.count) return a.count > b.count;
    return ToLower(a.name) < ToLower(b.name);
}

}  // namespace

std::vector<SweptExe> ExtremeSweptExes(const EngineStatus& st,
                                       const std::vector<std::wstring>& alreadyListed) {
    std::set<std::wstring> skip;
    for (size_t i = 0; i < alreadyListed.size(); ++i) {
        const std::wstring key = ToLower(BaseName(Trim(alreadyListed[i])));
        if (!key.empty()) skip.insert(key);
    }

    // Keyed on the lowercased basename, valued with the casing the SNAPSHOT reported - the
    // same rule AutoPinnedExeNames follows, so "NVIDIA Broadcast.exe" reads as itself.
    std::map<std::wstring, SweptExe> byKey;
    for (size_t i = 0; i < st.governed.size(); ++i) {
        const GovernedProcess& g = st.governed[i];
        if (!g.extremeSwept) continue;
        const std::wstring name = BaseName(Trim(g.name));
        if (name.empty()) continue;                   // unreadable: nothing honest to print
        const std::wstring key = ToLower(name);
        if (skip.find(key) != skip.end()) continue;
        std::map<std::wstring, SweptExe>::iterator it = byKey.find(key);
        if (it == byKey.end()) {
            SweptExe e;
            e.name = name;
            e.count = 1;
            byKey[key] = e;
        } else {
            ++it->second.count;
        }
    }

    std::vector<SweptExe> out;
    out.reserve(byKey.size());
    for (std::map<std::wstring, SweptExe>::const_iterator it = byKey.begin();
         it != byKey.end(); ++it) {
        out.push_back(it->second);
    }
    std::stable_sort(out.begin(), out.end(), SweptExeLess);
    return out;
}

size_t ExtremeSweptProcessCount(const EngineStatus& st) {
    size_t n = 0;
    for (size_t i = 0; i < st.governed.size(); ++i)
        if (st.governed[i].extremeSwept) ++n;
    return n;
}

size_t ExtremeSweptNotAppliedCount(const EngineStatus& st) {
    size_t n = 0;
    for (size_t i = 0; i < st.governed.size(); ++i) {
        // applyResult, never `blocked`. They agree today, but `blocked` is a flag the UI
        // reads and the setter's own answer is the fact - and a row the engine never even
        // attempted carries the default OtherError with blocked still false.
        if (st.governed[i].extremeSwept &&
            st.governed[i].applyResult != ApplyResult::Ok) ++n;
    }
    return n;
}

// ---------------------------------------------------------------------------
// BuildTooltip - pure
// ---------------------------------------------------------------------------

std::wstring BuildTooltip(const EngineStatus& st) {
    std::wstring base;
    if (st.paused || !st.active) {
        base = L"Game Optimizer - idle";
    } else {
        std::wstring head = st.profileName + L": " + st.gameMaskName;
        // PROCESSES, NOT APPS: every count here is of processes (one app can run many),
        // and the Profiles page counts "N processes in M apps". The degraded shape said
        // "apps blocked" until the founder's 2026-12-07 decision ("Say processes").

        if (st.blockedCount > 0) {
            int total = st.gameProcCount + st.heavyCount;
            base = head + L" - " + std::to_wstring(st.blockedCount)
                   + L" of " + std::to_wstring(total) + L" processes not moved";
        } else {
            base = head + L" - " + std::to_wstring(st.heavyCount)
                   + L" processes on " + st.heavyMaskName;
        }
    }

    std::vector<std::wstring> pausedNames;
    for (size_t i = 0; i < st.pausedGames.size(); ++i) {
        pausedNames.push_back(st.pausedGames[i].exeName);
    }
    const std::wstring suffix = PausedTooltipSuffix(pausedNames);
    if (base.size() + suffix.size() <= 127) return base + suffix;

    // Keep the pause fact visible even when a profile name is unusually long. Truncating the
    // combined string would otherwise cut the only part of the tooltip that explains why the
    // background game stopped rendering.
    if (suffix.size() >= 127) return suffix.substr(suffix.size() - 127);
    const size_t baseLimit = 127 - suffix.size();
    if (baseLimit <= 3) return suffix;
    std::wstring shortened = base.substr(0, baseLimit - 3) + L"...";
    return shortened + suffix;
}

// ---------------------------------------------------------------------------
// Engine::Impl
// ---------------------------------------------------------------------------

struct Engine::Impl {
    // What we believe about one pid. `blocked` means the apply itself failed, so nothing
    // landed on that process THIS TIME - we keep the record anyway so the failure is
    // reported instead of silently retried four times a second.
    //
    // IT HAS TO CARRY THREE FACTS THAT ARE NOT THE SAME FACT. Until v0.4.4 it carried only
    // the LATEST ATTEMPT, which made a failed re-assignment indistinguishable from "nothing
    // is assigned" - and "blocked" was then read as "there is nothing on this process",
    // which is false for any pid whose EARLIER assignment succeeded. See apply_rules.h.
    struct AppliedRec {
        // The LATEST ATTEMPT: which mask this pid was last asked to move to, and how that
        // attempt ended. The two together are the gate that stops an identical mask being
        // re-issued every tick, so they must track the attempt and not the success.
        //
        // 🔴 BOTH THE NAME AND THE IDS, AND THE IDS ARE THE HALF THAT WAS MISSING. Until
        // v0.4.4 only the name was kept, so editing mask "Cache" on the Core map and
        // keeping its name left every already-governed process on the OLD processors for
        // the life of the run - the gate compared "Cache" with "Cache" and skipped. See
        // rule 5 in apply_rules.h. Stored NORMALISED (ascending, unique) so the comparison
        // is a plain vector == on every tick that changes nothing.
        std::wstring maskName;
        std::vector<ULONG> maskIds;
        std::wstring name;
        ULONGLONG creationTime = 0;
        bool blocked = false;
        ApplyResult applyResult = ApplyResult::OtherError;

        // THE LAST SUCCESSFUL ASSIGNMENT, tracked apart from the latest attempt. A process
        // moved to Cache and then REFUSED a move to Freq is still on Cache: the attempt
        // failed, the assignment did not go away, and something has to know that before
        // this pid stops being wanted or the mask is never taken off.
        bool everApplied = false;        // a setter has succeeded for this pid at least once
        std::wstring liveMaskName;       // the mask that succeeded; empty until one does

        // Is there a recovery record on disk for this pid RIGHT NOW? The journal is the
        // only thing that can undo an assignment after an unclean exit, and this is what
        // lets a later attempt notice that an earlier failure took the record away.
        bool journalled = false;
    };

    struct ActivePause {
        Profile profile;
        std::wstring exeName;
        SuspendRecord record;
        std::vector<GameWindow> windows;
        bool manual = false;
        std::wstring pausedBy;
        ULONGLONG resumeFailedAtMs = 0;
    };

    struct PauseTargetCache {
        std::vector<std::pair<DWORD, ULONGLONG>> key;
        DWORD pid = 0;
        ULONGLONG creationTime = 0;
        std::wstring exeName;
        ULONGLONG computedAtMs = 0;
        // The foreground the target was chosen under. A game in front has no target (rule R2),
        // so the target is chosen again when the foreground changes, not up to 2 s later (C109).
        DWORD foregroundPid = 0;
        bool live = false;
        bool hasTarget = false;
    };

    struct NullForegroundEpisode {
        bool holding = false;
        ULONGLONG lastHoldingMs = 0;
        bool active = false;
        ULONGLONG startedMs = 0;
        ULONGLONG deadlineMs = 0;
        bool latched = false;
        std::map<std::wstring, ActivePause> resumed;
    };

    // --- guarded by mu ---------------------------------------------------------------
    mutable std::mutex mu;
    Config cfg;
    Topology topo;
    EngineStatus status;
    double lastTickMicros = 0.0;   // QPC-measured cost of the most recent tick
    bool paused = false;
    HWND notifyHwnd = nullptr;
    UINT notifyMsg = 0;
    std::vector<std::wstring> pendingToggles;

    // --- guarded by tickMu (tick-local state; TickOnce may run on a foreign thread) ----
    std::mutex tickMu;
    ProcessSnapshot prevSnap;
    bool havePrev = false;
    std::vector<std::wstring> sticky;
    std::map<DWORD, AppliedRec> applied;
    std::wstring lastProfileName;
    DWORD lastPublishedGamePid = 0;
    ULONGLONG lastPublishedGameCreationTime = 0;

    // Extreme game mode state. These fields are watcher/tick state and are never read while
    // `mu` is held; priority work is deliberately kept outside the status lock.
    Core0HotState core0HotState;
    std::vector<LpPerfSample> previousCore0Perf;
    ULONGLONG lastCore0SampleMs = 0;
    bool haveCore0Sample = false;
    std::atomic<int> core0HotOverride{-1};
    Core0DodgeRecord core0Dodge;
    bool hasCore0Dodge = false;

    bool gamePriorityActive = false;
    PriorityChange gamePriority;
    std::map<DWORD, PriorityChange> heavyPriority;
    std::set<PriorityKey> heavyExamined;
    std::set<PriorityKey> priorityRefusals;

    PauseTimers pauseTimers;
    std::map<std::wstring, ActivePause> activePauses;
    // Lowercased profiles whose matched process or descendant owned the foreground in the
    // current tick. Written and read only by the watcher while tickMu is held.
    std::set<std::wstring> pauseProfilesInFront;
    // Written only while tickMu is held. The watcher reads it atomically to decide whether the
    // 15 ms null-foreground safety check is needed; an empty pause map has no polling cost.
    std::atomic<int> activePauseCount{0};
    std::atomic<int> nullForegroundEpisodeActive{0};
    // Games a pause failed for. retryAtMs 0 refuses until the process is gone. Only a window that
    // did not minimize in time is tried again, because a game that is loading answers late: three
    // more times, 30 s apart, each of which can hold the watcher for about a second.
    struct FailedPause {
        int minimizeTries = 0;
        ULONGLONG retryAtMs = 0;
    };
    std::map<std::pair<DWORD, ULONGLONG>, FailedPause> failedPauses;
    bool PauseRefused(DWORD pid, ULONGLONG creationTime) const {
        const auto it = failedPauses.find(std::make_pair(pid, creationTime));
        return it != failedPauses.end() &&
               (it->second.retryAtMs == 0 || GetTickCount64() < it->second.retryAtMs);
    }
    std::map<std::wstring, PauseTargetCache> pauseTargets;
    std::wstring pauseNotice;
    unsigned pauseNoticeSeq = 0;
    std::pair<DWORD, ULONGLONG> pauseNoticeIdentity;
    bool pauseNoticeIdentityValid = false;
    NullForegroundEpisode nullForeground;
    unsigned nullForegroundPreviousInput = 0;
    ULONGLONG nullForegroundInputMs = 0;   // last poll that saw a switch input held or pressed
#ifdef CD_TESTS
    std::atomic<int> snapshotFailCount{0};
    std::atomic<int> nullForegroundTestInput{-1};
    std::atomic<int> nullForegroundTestForegroundPid{-1};
#endif
    bool snapshotFailureLogged = false;

    // RULE 1's memory: which profile is governing, and how long a challenger has held the
    // foreground. It lives HERE and not in ComputeDesired because that function has no
    // statics and must not grow one - see profile_select.h. Tick-local, so tickMu guards it
    // exactly as it guards `sticky`, which it sits beside for the same reason.
    ProfileSelection selection;

    // What the last completed probe said about AMD's V-Cache agent, so the tick logs the
    // transition and not the state. Starts Never: the first probe of a run is itself news.
    AgentSeen lastAgentSeen = AgentSeen::Never;

    // Raised when an apply is rejected as an invalid CPU Set Id, and STICKY for the rest of
    // this run. Sticky on purpose: after the first rejection the pid is recorded blocked and
    // the mask name stops changing, so nothing re-applies and a per-tick flag would clear
    // itself on the very next tick - the user would see the warning flicker once and vanish.
    // Cleared only by Stop(), i.e. by a restart after the topology has been re-detected.
    bool staleTopology = false;

    // --- thread plumbing ---------------------------------------------------------------
    HANDLE stopEvent = nullptr;   // manual-reset
    HANDLE wakeEvent = nullptr;   // auto-reset; SetConfig/SetTopology/SetPaused ring it
    HANDLE fastEvent = nullptr;   // auto-reset; foreground changes and tray toggles ring it
    std::thread worker;

    Impl() {
        status.tooltip = BuildTooltip(status);
    }

    int PollMs() const {
        int p = cfg.pollMs;
        if (p < 100) p = 100;
        if (p > 2000) p = 2000;
        return p;
    }

    int Tick();
    void WatcherLoop();
    void FastPath();
    void NullForegroundCheck();
    unsigned NullForegroundInput() const;
    DWORD NullForegroundPid() const;
    void PublishPauseStatus(const Config& cfgCopy);
    void BuildPauseStatus(EngineStatus& st, const Config& cfg) const;
    void ResetCore0State(bool gameMaskHasCore0 = true);
    bool GameMaskHasCore0ForLog(const Topology& topoCopy, const Config& cfgCopy) const;
    bool GameMaskCanDodgeForLog(const Topology& topoCopy, const Config& cfgCopy) const;
    void EndCore0Dodge(const wchar_t* why);
    void SampleCore0(const Topology& topoCopy, const Config& cfgCopy,
                     bool previousGoverned, ULONGLONG nowMs);
    void PrepareCore0Dodge(Config& cfgCopy, const Topology& topoCopy,
                           const ProcessSnapshot& fresh);
    void ReconcileCore0Dodge(const Profile* matched, const ProcessSnapshot& fresh);
    bool RestorePriority(const PriorityChange& change, DWORD changedClass,
                         const wchar_t* action);
    void RestoreGamePriorityForPause(DWORD pid, ULONGLONG creationTime);
    void RestoreExtremePriorities();
    void ApplyExtremePriorities(const ProcessSnapshot& fresh, const Config& cfgCopy,
                                const std::map<DWORD, std::wstring>& desired,
                                const std::set<DWORD>& extremeSwept,
                                const Profile* matched,
                                const std::vector<PauseCandidateProc>& gameCandidates,
                                bool pausedCopy);
    bool ExecutePause(const Profile& profile, const PauseTargetCache& target,
                      const std::wstring& pausedBy, bool manual, const Config& cfg,
                      ULONGLONG nowMs, const ProcessSnapshot* snap);
    bool ExecuteResume(const std::wstring& profileKey, ResumeReason reason,
                       bool manualHold, ResumeMode mode, ULONGLONG nowMs);
    bool ExecuteResume(const std::wstring& profileKey, ResumeReason reason,
                       bool manualHold, ResumeMode mode, ULONGLONG nowMs,
                       bool restoreWindows);
    void RaisePauseNotice(const std::wstring& text, DWORD pid, ULONGLONG creationTime);
    void LogPauseAction(const std::wstring& profile, const std::wstring& exeName, DWORD pid,
                        const wchar_t* reason, SuspendResult result, ULONGLONG elapsedMs);
    bool RepauseNullForeground(const Config& cfgCopy, const std::wstring& keepKey,
                               bool enginePaused, ULONGLONG nowMs, int& repaused, int& kept);
    // Returns the pids whose recovery record may now leave the journal: cleared, or gone.
    // A pid whose clear FAILED is not in the list and its record is KEPT - see Stop().
    std::vector<DWORD> ClearAllApplied();   // caller holds tickMu
};

// Clears every mask we believe we applied. The journal is rewritten ONCE by the caller with
// the pids this returns, so no per-pid JournalRemove here - that would rewrite the file once
// per process.
//
// IT NO LONGER CLEARS THE WHOLE MAP. A clear that FAILED leaves a live process still on our
// mask; discarding its record and then truncating the journal - which is exactly what this
// pair did until v0.4.4 - throws away the only two things that could ever undo it. Those
// records stay, so the next launch's RecoverFromJournal finds them.
std::vector<DWORD> Engine::Impl::ClearAllApplied() {
    std::vector<DWORD> done;
    std::map<DWORD, AppliedRec>::iterator it = applied.begin();
    while (it != applied.end()) {
        const DWORD pid = it->first;
        const AppliedRec& rec = it->second;

        ApplyResult clearResult = ApplyResult::Ok;   // the "there was nothing to clear" answer
        if (NeedsClearOnLeaving(rec.everApplied)) {
            ApplyOutcome oc = ClearCpuSets(pid, rec.creationTime);
            clearResult = oc.result;
            if (oc.result != ApplyResult::Ok && oc.result != ApplyResult::Gone) {
                LogLine(L"engine: shutdown clear of pid %lu failed: %s (err %lu) - mask '%s' "
                        L"is STILL APPLIED; its journal entry is kept so the next launch "
                        L"undoes it",
                        static_cast<unsigned long>(pid),
                        ApplyResultName(oc.result),
                        static_cast<unsigned long>(oc.lastError),
                        rec.liveMaskName.c_str());
            }
        }

        if (MayDropRecoveryRecord(rec.everApplied, clearResult)) {
            done.push_back(pid);
            applied.erase(it++);
        } else {
            ++it;
        }
    }
    return done;
}

void Engine::Impl::RaisePauseNotice(const std::wstring& text, DWORD pid,
                                    ULONGLONG creationTime) {
    pauseNotice = text;
    pauseNoticeIdentity = std::make_pair(pid, creationTime);
    pauseNoticeIdentityValid = true;
    ++pauseNoticeSeq;
}

void Engine::Impl::LogPauseAction(const std::wstring& profile,
                                  const std::wstring& exeName,
                                  DWORD pid,
                                  const wchar_t* reason,
                                  SuspendResult result,
                                  ULONGLONG elapsedMs) {
    LogLine(L"engine: pause action profile='%s' exe='%s' pid=%lu reason=%s result=%s ms=%llu",
            profile.c_str(), exeName.c_str(), static_cast<unsigned long>(pid), reason,
            SuspendResultName(result), elapsedMs);
}

void Engine::Impl::BuildPauseStatus(EngineStatus& st, const Config& cfg) const {
    st.pausedGames.clear();
    st.pausableGames.clear();

    std::set<std::wstring> listedPaused;
    for (size_t i = 0; i < cfg.profiles.size(); ++i) {
        const Profile& profile = cfg.profiles[i];
        const std::wstring key = ToLower(profile.name);
        std::map<std::wstring, ActivePause>::const_iterator active = activePauses.find(key);
        if (active != activePauses.end()) {
            PausedGameInfo info;
            info.profile = active->second.profile.name;
            info.exeName = active->second.exeName;
            info.pid = active->second.record.pid;
            info.manual = active->second.manual;
            info.pausedBy = active->second.pausedBy;
            st.pausedGames.push_back(info);
            listedPaused.insert(key);
        }
    }
    for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
         it != activePauses.end(); ++it) {
        if (listedPaused.count(it->first) != 0) continue;
        PausedGameInfo info;
        info.profile = it->second.profile.name;
        info.exeName = it->second.exeName;
        info.pid = it->second.record.pid;
        info.manual = it->second.manual;
        info.pausedBy = it->second.pausedBy;
        st.pausedGames.push_back(info);
    }

    std::set<std::wstring> listedPausable;

    for (size_t i = 0; i < cfg.profiles.size(); ++i) {
        const Profile& profile = cfg.profiles[i];
        const std::wstring key = ToLower(profile.name);
        if (listedPausable.count(key) != 0) continue;
        std::map<std::wstring, ActivePause>::const_iterator active = activePauses.find(key);
        if (active != activePauses.end()) {
            PausableGameInfo info;
            info.profile = active->second.profile.name;
            info.exeName = active->second.exeName;
            info.pid = active->second.record.pid;
            info.paused = true;
            info.inFront = pauseProfilesInFront.count(key) != 0;
            st.pausableGames.push_back(info);
            listedPausable.insert(key);
            continue;
        }
        if (!profile.enabled || !profile.pauseInBackground) continue;
        std::map<std::wstring, PauseTargetCache>::const_iterator target = pauseTargets.find(key);
        if (target == pauseTargets.end() || !target->second.live) continue;

        PausableGameInfo info;
        info.profile = profile.name;
        info.exeName = profile.game;
        if (target != pauseTargets.end() && !target->second.exeName.empty()) {
            info.exeName = target->second.exeName;
        }
        if (target != pauseTargets.end() && target->second.hasTarget &&
                   !PauseRefused(target->second.pid, target->second.creationTime)) {
            info.pid = target->second.pid;
        }
        info.inFront = pauseProfilesInFront.count(key) != 0;
        st.pausableGames.push_back(info);
        listedPausable.insert(key);
    }

    for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
         it != activePauses.end(); ++it) {
        if (listedPausable.count(it->first) != 0) continue;
        PausableGameInfo info;
        info.profile = it->second.profile.name;
        info.exeName = it->second.exeName;
        info.pid = it->second.record.pid;
        info.paused = true;
        info.inFront = pauseProfilesInFront.count(it->first) != 0;
        st.pausableGames.push_back(info);
    }

    st.pauseNotice = pauseNotice;
    st.pauseNoticeSeq = pauseNoticeSeq;
    st.tooltip = BuildTooltip(st);
}

bool Engine::Impl::GameMaskHasCore0ForLog(const Topology& topoCopy,
                                           const Config& cfgCopy) const {
    if (lastProfileName.empty()) return true;
    const Profile* matched = cfgCopy.FindProfile(lastProfileName);
    if (matched == nullptr) return true;
    const Mask* gameMask = cfgCopy.FindMask(matched->gameMask);
    return gameMask != nullptr &&
           StripCore0Ids(topoCopy, gameMask->ids).size() != gameMask->ids.size();
}

bool Engine::Impl::GameMaskCanDodgeForLog(const Topology& topoCopy,
                                          const Config& cfgCopy) const {
    if (lastProfileName.empty()) return true;
    const Profile* matched = cfgCopy.FindProfile(lastProfileName);
    if (matched == nullptr) return true;
    const Mask* gameMask = cfgCopy.FindMask(matched->gameMask);
    return gameMask != nullptr && ShouldDodgeCore0(topoCopy, gameMask->ids);
}

void Engine::Impl::EndCore0Dodge(const wchar_t* why) {
    if (!hasCore0Dodge) return;
    LogLine(L"engine: Core-0 dodge off for profile '%s' pid %lu (%s)",
            core0Dodge.profile.c_str(), static_cast<unsigned long>(core0Dodge.pid), why);
    hasCore0Dodge = false;
    core0Dodge = Core0DodgeRecord();
}

void Engine::Impl::ResetCore0State(bool gameMaskHasCore0) {
    const bool wasHot = core0HotState.hot;
    core0HotState = Core0HotState();
    previousCore0Perf.clear();
    lastCore0SampleMs = 0;
    haveCore0Sample = false;
    if (wasHot) LogCore0StateChange(core0HotState, false, gameMaskHasCore0);
}

void Engine::Impl::SampleCore0(const Topology& topoCopy, const Config& cfgCopy,
                               bool previousGoverned, ULONGLONG nowMs) {
    if (!previousGoverned) {
        ResetCore0State(true);
        const int overrideValue = core0HotOverride.load(std::memory_order_relaxed);
        if (overrideValue >= 0) {
            core0HotState.hot = overrideValue != 0;
            if (core0HotState.hot) {
                LogCore0StateChange(core0HotState, false, true,
                                    GameMaskCanDodgeForLog(topoCopy, cfgCopy));
            }
        }
        return;
    }

    const int overrideValue = core0HotOverride.load(std::memory_order_relaxed);
    if (overrideValue < 0) {
        const bool due = !haveCore0Sample ||
                         nowMs - lastCore0SampleMs >=
                             static_cast<ULONGLONG>(kCore0SampleMs);
        if (due) {
            std::vector<LpPerfSample> current;
            if (SampleLpPerf(current)) {
                if (haveCore0Sample) {
                    const double elapsedMs = static_cast<double>(nowMs - lastCore0SampleMs);
                    const std::vector<LpLoad> loads =
                        ComputeLpLoads(previousCore0Perf, current, elapsedMs);
                    double isrDpcPct = 0.0;
                    double irqPerSec = 0.0;
                    Core0Load(loads, Core0Lps(topoCopy), &isrDpcPct, &irqPerSec);
                    int dpcWarnThresholdPct = static_cast<int>(kCore0HotEnterPct);
                    {
                        std::lock_guard<std::mutex> lk(mu);
                        dpcWarnThresholdPct = cfg.dpcWarnThresholdPct;
                    }
                    if (UpdateCore0Hot(core0HotState, isrDpcPct, irqPerSec,
                                       static_cast<double>(dpcWarnThresholdPct))) {
                         LogCore0StateChange(core0HotState, hasCore0Dodge,
                                            GameMaskHasCore0ForLog(topoCopy, cfgCopy),
                                            GameMaskCanDodgeForLog(topoCopy, cfgCopy));
                    }
                }
                previousCore0Perf.swap(current);
                haveCore0Sample = true;
                lastCore0SampleMs = nowMs;
            } else {
                // A failed sample is not a usable interval. Drop it and wait for a fresh
                // baseline instead of stretching a stale interval across repeated failures.
                if (core0HotState.hot) {
                    ResetCore0State(GameMaskHasCore0ForLog(topoCopy, cfgCopy));
                } else {
                    ResetCore0State();
                }
                lastCore0SampleMs = nowMs;
            }
        }
    } else {
        const bool wantedHot = overrideValue != 0;
        if (core0HotState.hot != wantedHot) {
            core0HotState.hot = wantedHot;
            core0HotState.streak = 0;
            LogCore0StateChange(core0HotState, hasCore0Dodge,
                                GameMaskHasCore0ForLog(topoCopy, cfgCopy),
                                GameMaskCanDodgeForLog(topoCopy, cfgCopy));
        }
    }
}

void Engine::Impl::PrepareCore0Dodge(Config& cfgCopy, const Topology& topoCopy,
                                     const ProcessSnapshot& fresh) {
    if (!hasCore0Dodge) {
        const Profile* previousProfile = cfgCopy.FindProfile(lastProfileName);
        const ProcInfo* previousGame = prevSnap.Find(lastPublishedGamePid);
        const ProcInfo* liveGame = fresh.Find(lastPublishedGamePid);
        if (previousProfile != nullptr && previousProfile->enabled &&
            previousProfile->extremeMode && core0HotState.hot &&
            lastPublishedGamePid != 0 && lastPublishedGameCreationTime != 0 &&
            previousGame != nullptr &&
            previousGame->creationTime == lastPublishedGameCreationTime &&
            liveGame != nullptr && liveGame->creationTime == lastPublishedGameCreationTime) {
            const Mask* gameMask = cfgCopy.FindMask(previousProfile->gameMask);
            if (gameMask != nullptr &&
                ShouldDodgeCore0(topoCopy, gameMask->ids)) {
                core0Dodge.profile = previousProfile->name;
                core0Dodge.pid = lastPublishedGamePid;
                core0Dodge.creationTime = lastPublishedGameCreationTime;
                hasCore0Dodge = true;
                LogLine(L"engine: Core-0 dodge on for profile '%s' pid %lu: Core 0 is hot; "
                        L"the game now runs on mask '%s'", previousProfile->name.c_str(),
                        static_cast<unsigned long>(core0Dodge.pid),
                        SkipCore0MaskName(previousProfile->gameMask).c_str());
            }
        }
    }

    if (!hasCore0Dodge) return;

    Profile* profile = nullptr;
    for (size_t i = 0; i < cfgCopy.profiles.size(); ++i) {
        if (IEquals(cfgCopy.profiles[i].name, core0Dodge.profile)) {
            profile = &cfgCopy.profiles[i];
            break;
        }
    }
    const ProcInfo* liveGame = fresh.Find(core0Dodge.pid);
    if (profile == nullptr || !profile->enabled) {
        EndCore0Dodge(L"profile changed");
        return;
    }
    if (!profile->extremeMode) {
        EndCore0Dodge(L"Extreme mode off");
        return;
    }
    if (liveGame == nullptr || liveGame->creationTime != core0Dodge.creationTime) {
        EndCore0Dodge(L"game exited");
        return;
    }

    const Mask* gameMask = cfgCopy.FindMask(profile->gameMask);
    if (gameMask == nullptr) {
        EndCore0Dodge(L"mask missing");
        return;
    }

    const std::wstring syntheticName = SkipCore0MaskName(profile->gameMask);
    const std::vector<ULONG> stripped = StripCore0Ids(topoCopy, gameMask->ids);
    if (cfgCopy.FindMask(syntheticName) == nullptr) {
        Mask synthetic;
        synthetic.name = syntheticName;
        synthetic.ids = stripped;
        synthetic.derived = true;
        cfgCopy.masks.push_back(synthetic);
    }
    profile = nullptr;
    for (size_t i = 0; i < cfgCopy.profiles.size(); ++i) {
        if (IEquals(cfgCopy.profiles[i].name, core0Dodge.profile)) {
            profile = &cfgCopy.profiles[i];
            break;
        }
    }
    if (profile != nullptr) profile->gameMask = syntheticName;
}

void Engine::Impl::ReconcileCore0Dodge(const Profile* matched,
                                        const ProcessSnapshot& fresh) {
    if (!hasCore0Dodge) return;
    const ProcInfo* liveGame = fresh.Find(core0Dodge.pid);
    if (matched == nullptr || !IEquals(matched->name, core0Dodge.profile)) {
        EndCore0Dodge(L"profile changed");
    } else if (!matched->extremeMode) {
        EndCore0Dodge(L"Extreme mode off");
    } else if (liveGame == nullptr || liveGame->creationTime != core0Dodge.creationTime) {
        EndCore0Dodge(L"game exited");
    }
}

bool Engine::Impl::RestorePriority(const PriorityChange& change, DWORD changedClass,
                                   const wchar_t* action) {
    HANDLE process = nullptr;
    DWORD error = ERROR_SUCCESS;
    if (!OpenPriorityProcess(change.pid, change.creationTime, process, error)) {
        LogPriorityRefusalOnce(priorityRefusals, change.pid, change.creationTime, action, error);
        return false;
    }

    const DWORD current = GetPriorityClass(process);
    if (current == 0) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
        CloseHandle(process);
        LogPriorityRefusalOnce(priorityRefusals, change.pid, change.creationTime, action, error);
        return false;
    }
    if (current == changedClass &&
        SetPriorityClass(process, change.originalClass) == FALSE) {
        error = GetLastError();
        CloseHandle(process);
        LogPriorityRefusalOnce(priorityRefusals, change.pid, change.creationTime, action, error);
        return false;
    }
    CloseHandle(process);
    return true;
}

void Engine::Impl::RestoreGamePriorityForPause(DWORD pid, ULONGLONG creationTime) {
    if (!gamePriorityActive || gamePriority.pid != pid ||
        gamePriority.creationTime != creationTime) return;
    const PriorityChange change = gamePriority;
    gamePriorityActive = false;
    gamePriority = PriorityChange();
    RestorePriority(change, HIGH_PRIORITY_CLASS, L"game restore");
}

void Engine::Impl::RestoreExtremePriorities() {
    if (gamePriorityActive) {
        const PriorityChange change = gamePriority;
        gamePriorityActive = false;
        gamePriority = PriorityChange();
        RestorePriority(change, HIGH_PRIORITY_CLASS, L"game restore");
    }

    for (std::map<DWORD, PriorityChange>::iterator it = heavyPriority.begin();
         it != heavyPriority.end();) {
        const PriorityChange change = it->second;
        RestorePriority(change, NORMAL_PRIORITY_CLASS, L"heavy restore");
        heavyPriority.erase(it++);
    }
    heavyExamined.clear();
}

void Engine::Impl::ApplyExtremePriorities(
    const ProcessSnapshot& fresh, const Config& cfgCopy,
    const std::map<DWORD, std::wstring>& desired,
    const std::set<DWORD>& extremeSwept, const Profile* matched,
    const std::vector<PauseCandidateProc>& gameCandidates, bool pausedCopy) {
    if (pausedCopy || matched == nullptr || !matched->extremeMode) {
        RestoreExtremePriorities();
        return;
    }

    DWORD gamePid = 0;
    int selected = -1;
    if (!gameCandidates.empty()) {
        selected = SelectPrimaryGameProcess(gameCandidates);
    }
    if (selected >= 0) {
        gamePid = gameCandidates[static_cast<size_t>(selected)].pid;
    } else if (!LowestLiveGamePid(fresh, *matched, gamePid)) {
        gamePid = 0;
    }
    const ProcInfo* game = fresh.Find(gamePid);
    const PriorityKey gameKey = std::make_pair(gamePid, game == nullptr ? 0ull
                                                                        : game->creationTime);

    if (gamePriorityActive &&
        (gamePriority.pid != gameKey.first || gamePriority.creationTime != gameKey.second)) {
        const PriorityChange change = gamePriority;
        gamePriorityActive = false;
        gamePriority = PriorityChange();
        RestorePriority(change, HIGH_PRIORITY_CLASS, L"game restore");
    }
    bool gameIsPaused = false;
    for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
         it != activePauses.end(); ++it) {
        if (it->second.record.pid == gameKey.first &&
            it->second.record.creationTime == gameKey.second) {
            gameIsPaused = true;
            break;
        }
    }
    if (gameIsPaused && gamePriorityActive) {
        const PriorityChange change = gamePriority;
        gamePriorityActive = false;
        gamePriority = PriorityChange();
        RestorePriority(change, HIGH_PRIORITY_CLASS, L"game restore");
    }
    if (!gameIsPaused && !gamePriorityActive && gameKey.first != 0 && gameKey.second != 0 &&
        priorityRefusals.count(gameKey) == 0) {
        HANDLE process = nullptr;
        DWORD error = ERROR_SUCCESS;
        if (!OpenPriorityProcess(gameKey.first, gameKey.second, process, error)) {
            LogPriorityRefusalOnce(priorityRefusals, gameKey.first, gameKey.second,
                                   L"game", error);
        } else {
            const DWORD current = GetPriorityClass(process);
            if (current == 0) {
                error = GetLastError();
                if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
                LogPriorityRefusalOnce(priorityRefusals, gameKey.first, gameKey.second,
                                       L"game", error);
            } else if (GamePriorityNeedsRaise(current)) {
                if (SetPriorityClass(process, HIGH_PRIORITY_CLASS) != FALSE) {
                    gamePriority.pid = gameKey.first;
                    gamePriority.creationTime = gameKey.second;
                    gamePriority.originalClass = current;
                    gamePriorityActive = true;
                } else {
                    LogPriorityRefusalOnce(priorityRefusals, gameKey.first, gameKey.second,
                                           L"game", GetLastError());
                }
            }
            CloseHandle(process);
        }
    }

    std::set<DWORD> gameSet;
    const std::vector<std::wstring> gameSpecs = GameSpecs(*matched);
    for (size_t s = 0; s < gameSpecs.size(); ++s) {
        const std::vector<DWORD> roots = fresh.FindBySpec(gameSpecs[s]);
        for (size_t r = 0; r < roots.size(); ++r) {
            const std::vector<DWORD> descendants = fresh.Descendants(roots[r]);
            gameSet.insert(descendants.begin(), descendants.end());
        }
    }

    std::set<DWORD> pausedPids;
    for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
         it != activePauses.end(); ++it) {
        pausedPids.insert(it->second.record.pid);
    }

    std::set<PriorityKey> currentHeavy;
    for (std::map<DWORD, std::wstring>::const_iterator it = desired.begin();
         it != desired.end(); ++it) {
        if (extremeSwept.find(it->first) != extremeSwept.end()) continue;
        if (gameSet.find(it->first) != gameSet.end()) continue;
        if (pausedPids.find(it->first) != pausedPids.end()) continue;
        const ProcInfo* pi = fresh.Find(it->first);
        if (pi == nullptr || cfgCopy.IsExcluded(pi->name)) continue;
        currentHeavy.insert(std::make_pair(pi->pid, pi->creationTime));
    }

    for (std::map<DWORD, PriorityChange>::iterator it = heavyPriority.begin();
         it != heavyPriority.end();) {
        const PriorityKey key = std::make_pair(it->second.pid, it->second.creationTime);
        if (currentHeavy.find(key) == currentHeavy.end()) {
            const PriorityChange change = it->second;
            RestorePriority(change, NORMAL_PRIORITY_CLASS, L"heavy restore");
            heavyPriority.erase(it++);
        } else {
            ++it;
        }
    }
    for (std::set<PriorityKey>::iterator it = heavyExamined.begin();
         it != heavyExamined.end();) {
        if (currentHeavy.find(*it) == currentHeavy.end()) {
            heavyExamined.erase(it++);
        } else {
            ++it;
        }
    }

    for (std::set<PriorityKey>::const_iterator it = currentHeavy.begin();
         it != currentHeavy.end(); ++it) {
        const DWORD pid = it->first;
        const ULONGLONG creationTime = it->second;
        std::map<DWORD, PriorityChange>::const_iterator capped = heavyPriority.find(pid);
        if (capped != heavyPriority.end() && capped->second.creationTime == creationTime)
            continue;
        if (!heavyExamined.insert(*it).second) continue;
        if (priorityRefusals.count(*it) != 0) continue;

        HANDLE process = nullptr;
        DWORD error = ERROR_SUCCESS;
        if (!OpenPriorityProcess(pid, creationTime, process, error)) {
            LogPriorityRefusalOnce(priorityRefusals, pid, creationTime, L"heavy", error);
            continue;
        }
        const DWORD current = GetPriorityClass(process);
        if (current == 0) {
            error = GetLastError();
            if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
            LogPriorityRefusalOnce(priorityRefusals, pid, creationTime, L"heavy", error);
        } else if (HeavyPriorityNeedsCap(current)) {
            if (SetPriorityClass(process, NORMAL_PRIORITY_CLASS) != FALSE) {
                PriorityChange change;
                change.pid = pid;
                change.creationTime = creationTime;
                change.originalClass = current;
                heavyPriority[pid] = change;
            } else {
                LogPriorityRefusalOnce(priorityRefusals, pid, creationTime, L"heavy",
                                       GetLastError());
            }
        }
        CloseHandle(process);
    }
}

bool Engine::Impl::ExecutePause(const Profile& profile,
                                const PauseTargetCache& target,
                                const std::wstring& pausedBy,
                                bool manual,
                                const Config& cfg,
                                ULONGLONG nowMs,
                                const ProcessSnapshot* snap) {
    if (!target.hasTarget) return false;
    const std::wstring profileKey = ToLower(profile.name);
    const std::pair<DWORD, ULONGLONG> targetIdentity(target.pid, target.creationTime);
    bool alreadyPaused = activePauses.find(profileKey) != activePauses.end();
    if (!alreadyPaused) {
        for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
             it != activePauses.end(); ++it) {
            if (it->second.record.pid == targetIdentity.first &&
                it->second.record.creationTime == targetIdentity.second) {
                alreadyPaused = true;
                break;
            }
        }
    }
    if (alreadyPaused) {
        LogLine(L"engine: pause skipped for profile '%s': already paused (pid %lu)",
                profile.name.c_str(), static_cast<unsigned long>(target.pid));
        return false;
    }
    const std::pair<DWORD, ULONGLONG> identity(target.pid, target.creationTime);
    bool journalReadable = false;
    const std::vector<SuspendRecord> journal = SuspendJournalRead(&journalReadable);
    if (journalReadable && JournalHasIdentity(journal, targetIdentity.first, targetIdentity.second)) {
        if (failedPauses.insert(std::make_pair(identity, FailedPause())).second) {
            LogLine(L"engine: pause skipped for profile '%s': pid %lu is already in the "
                    L"suspend journal", profile.name.c_str(),
                    static_cast<unsigned long>(target.pid));
        }
        return false;
    }
    if (PauseRefused(identity.first, identity.second)) return false;

    LARGE_INTEGER qpc0 = {}, qpc1 = {};
    QueryPerformanceCounter(&qpc0);
    SuspendOptions options;
    options.minimize = profile.pauseMinimize;
    options.lowerPriority = profile.pauseLowerPriority;
    options.minimizeWaitMs = cfg.pauseMinimizeWaitMs;
    options.cancelEvent = stopEvent;
    // Every process of this game, matched live at each of the suspender's foreground checks: a
    // window of another process of the game, or of its child, in front blocks the pause, also
    // one started after the last tick (Council rounds 19 and 19b, 2026-12-10).
    options.isGameProcess = GameProcessMatcher(profile);
    if (snap != nullptr) {
        const ProcInfo* found = snap->Find(target.pid);
        if (found != nullptr &&
            !PauseIdentityGone(target.pid, target.creationTime, true, found->creationTime)) {
            options.foregroundOwners = snap->Descendants(target.pid);
        }
    }
    // E2 is restored before the suspender opens its own handle, so the suspend journal captures
    // the game's true class rather than a class this feature temporarily raised.
    RestoreGamePriorityForPause(target.pid, target.creationTime);
    const SuspendOutcome outcome = SuspendProcessSafe(target.pid, target.creationTime,
                                                      target.exeName, profile.name, options);
    QueryPerformanceCounter(&qpc1);
    const ULONGLONG elapsed = static_cast<ULONGLONG>(
        (static_cast<double>(qpc1.QuadPart - qpc0.QuadPart) / QpcTicksPerMicro()) / 1000.0);
    LogPauseAction(profile.name, target.exeName, target.pid,
                   manual ? L"Manual" : L"Automatic", outcome.result, elapsed);

    if (outcome.result == SuspendResult::Ok) {
        ActivePause active;
        active.profile = profile;
        active.exeName = target.exeName;
        active.record = outcome.record;
        active.windows = outcome.windows;
        active.manual = manual;
        active.pausedBy = pausedBy;
        active.resumeFailedAtMs = 0;
        activePauses[ToLower(profile.name)] = active;
        activePauseCount.store(static_cast<int>(activePauses.size()), std::memory_order_release);
        if (failedPauses.erase(identity) != 0 && pauseNoticeIdentityValid &&
            pauseNoticeIdentity == identity) {
            pauseNotice.clear();   // "Did not pause ..." is no longer true
            pauseNoticeIdentityValid = false;
        }
        return true;
    }

    if (outcome.result == SuspendResult::Foreground ||
        outcome.result == SuspendResult::Gone || outcome.result == SuspendResult::Aborted) {
        return false;
    }

    const bool firstFailure = failedPauses.count(identity) == 0;
    FailedPause& failed = failedPauses[identity];
    failed.retryAtMs = outcome.result == SuspendResult::MinimizeFailed && ++failed.minimizeTries < 4
                           ? GetTickCount64() + 30000ull : 0ull;
    if (firstFailure || outcome.result != SuspendResult::MinimizeFailed) {
        RaisePauseNotice(BuildPauseNotice(target.exeName, outcome.result, outcome.lastError),
                         target.pid, target.creationTime);
        return true;
    }
    (void)nowMs;
    return false;
}

bool Engine::Impl::ExecuteResume(const std::wstring& profileKey,
                                 ResumeReason reason,
                                 bool manualHold,
                                 ResumeMode mode,
                                 ULONGLONG nowMs,
                                 bool restoreWindows) {
    std::map<std::wstring, ActivePause>::iterator it = activePauses.find(profileKey);
    if (it == activePauses.end()) return false;
    if (reason != ResumeReason::Shutdown && reason != ResumeReason::Manual &&
        it->second.resumeFailedAtMs != 0 &&
        nowMs - it->second.resumeFailedAtMs < 2000ull) return false;

    const ActivePause active = it->second;
    LARGE_INTEGER qpc0 = {}, qpc1 = {};
    QueryPerformanceCounter(&qpc0);
    const bool bypassIdentity = ResumeMayBypassIdentity(reason);
    const ResumeOutcome outcome = ResumeProcessSafe(
        active.record, active.windows, restoreWindows, mode,
        bypassIdentity ? UnverifiedIdentity::Resume : UnverifiedIdentity::Keep);
    QueryPerformanceCounter(&qpc1);
    const ULONGLONG elapsed = static_cast<ULONGLONG>(
        (static_cast<double>(qpc1.QuadPart - qpc0.QuadPart) / QpcTicksPerMicro()) / 1000.0);
    LogPauseAction(active.profile.name, active.exeName, active.record.pid,
                   ResumeReasonText(reason), outcome.result, elapsed);
    if (outcome.identityUnverified) {
        LogLine(L"engine: resume pid %lu reason=%s identity unverified",
                static_cast<unsigned long>(active.record.pid), ResumeReasonText(reason));
    }

    const bool resumedButJournalStayed = outcome.result == SuspendResult::NtFailed &&
                                         outcome.resumeCalls >= 1 &&
                                         outcome.ntStatus == 0;
    const bool drop = outcome.result == SuspendResult::Ok ||
                      outcome.result == SuspendResult::Gone ||
                      outcome.result == SuspendResult::IdentityMismatch ||
                      resumedButJournalStayed;
    if (drop) {
        if (resumedButJournalStayed) {
            LogLine(L"engine: resume of pid %lu succeeded but its suspend journal record "
                    L"could not be removed; dropping the active pause and never resuming it "
                    L"again",
                    static_cast<unsigned long>(active.record.pid));
        }
        if (pauseNoticeIdentityValid &&
            pauseNoticeIdentity == std::make_pair(active.record.pid, active.record.creationTime)) {
            pauseNotice.clear();
            pauseNoticeIdentityValid = false;
        }
        activePauses.erase(it);
        activePauseCount.store(static_cast<int>(activePauses.size()), std::memory_order_release);
        if (manualHold) pauseTimers.manualHold.insert(profileKey);
        return true;
    }

    if (manualHold) pauseTimers.manualHold.insert(profileKey);
    const bool firstFailure = active.resumeFailedAtMs == 0;
    it = activePauses.find(profileKey);
    if (it != activePauses.end()) it->second.resumeFailedAtMs = nowMs;
    if (firstFailure) {
        RaisePauseNotice(BuildResumeFailureNotice(active.exeName, outcome.result),
                         active.record.pid, active.record.creationTime);
        return true;
    }
    return false;
}

bool Engine::Impl::ExecuteResume(const std::wstring& profileKey,
                                 ResumeReason reason,
                                 bool manualHold,
                                 ResumeMode mode,
                                 ULONGLONG nowMs) {
    return ExecuteResume(profileKey, reason, manualHold, mode, nowMs,
                         ResumeRestoresWindow(reason));
}

int Engine::Impl::Tick() {
    // QPC, not GetTickCount64: a whole tick is smaller than one timer-interrupt period, so
    // the millisecond clock cannot resolve it.
    LARGE_INTEGER qpc0;
    qpc0.QuadPart = 0;
    QueryPerformanceCounter(&qpc0);

    // Immutable copies, taken once. Nothing below this block reads the shared state, so no
    // tick can observe a half-written config and the applier is never called under mu.
    Config cfgCopy;
    Topology topoCopy;
    bool pausedCopy = false;
    HWND hwnd = nullptr;
    UINT msg = 0;
    int pollMs = 250;
    {
        std::lock_guard<std::mutex> lk(mu);
        cfgCopy = cfg;
        topoCopy = topo;
        pausedCopy = paused;
        hwnd = notifyHwnd;
        msg = notifyMsg;
        pollMs = PollMs();
    }
    // Keep the copy self-consistent with the clamp the watcher actually sleeps on. The
    // auto-pin debounce no longer reads it - that is kAutoPinDebounceTicks now - but anything
    // downstream that asks the config for the poll period should get the effective value.
    cfgCopy.pollMs = pollMs;

    int totalLp = topoCopy.totalLogicalProcessors;
    if (totalLp <= 0) totalLp = GetTotalLogicalProcessors();
    if (totalLp <= 0) totalLp = 1;

    // The CPU% threshold belongs to a profile, but the snapshot needs it BEFORE the profile
    // is known. Prefer the profile matched on the previous tick; fall back to the first
    // enabled one; fall back to the documented default.
    //
    // 0 means "the CPU% rule is off this tick", and it is what lets ProcessSnapshot::Take
    // skip the per-process OpenProcess/GetProcessTimes pair for pids it already knows -
    // cpuPercent is the only consumer of cpuTime. It is only safe to pass when NO ENABLED
    // profile can auto-pin, because any enabled profile may be the one that matches on this
    // tick, and ComputeDesired reads aboveThresholdTicks for whichever one does.
    int autoPct = 0;
    {
        bool anyAutoPin = false;
        for (size_t i = 0; i < cfgCopy.profiles.size(); ++i) {
            if (cfgCopy.profiles[i].enabled && cfgCopy.profiles[i].autoPin) {
                anyAutoPin = true;
                break;
            }
        }
        if (anyAutoPin) {
            autoPct = 8;
            const Profile* pref = nullptr;
            if (!lastProfileName.empty()) pref = cfgCopy.FindProfile(lastProfileName);
            if (!pref) {
                for (size_t i = 0; i < cfgCopy.profiles.size(); ++i) {
                    if (cfgCopy.profiles[i].enabled) { pref = &cfgCopy.profiles[i]; break; }
                }
            }
            if (pref && pref->autoPinPercent > 0) autoPct = pref->autoPinPercent;
        }
    }

    ProcessSnapshot fresh;
    bool snapshotOk = fresh.Take(havePrev ? &prevSnap : nullptr, pollMs, totalLp, autoPct);
#ifdef CD_TESTS
    if (ConsumeSnapshotFailureForTests(snapshotFailCount)) {
        snapshotOk = false;
        fresh = ProcessSnapshot();
    }
#endif
    if (!snapshotOk) {
        if (!snapshotFailureLogged) {
            LogLine(L"engine: process snapshot failed; skipping this tick");
            snapshotFailureLogged = true;
        }
        return 0;
    }
    snapshotFailureLogged = false;

    const auto pauseIdentityIsGone = [&fresh](const std::pair<DWORD, ULONGLONG>& identity) {
        const ProcInfo* live = fresh.Find(identity.first);
        return PauseIdentityGone(identity.first, identity.second, live != nullptr,
                                 live == nullptr ? 0 : live->creationTime);
    };
    for (auto it = failedPauses.begin(); it != failedPauses.end();) {
        if (pauseIdentityIsGone(it->first)) {
            it = failedPauses.erase(it);
        } else {
            ++it;
        }
    }
    if (pauseNoticeIdentityValid && pauseIdentityIsGone(pauseNoticeIdentity)) {
        pauseNotice.clear();
        pauseNoticeIdentityValid = false;
    }

    const bool previousGoverned = !pausedCopy && !lastProfileName.empty();
    SampleCore0(topoCopy, cfgCopy, previousGoverned, GetTickCount64());

    const DWORD foregroundPid = GetForegroundPid();
    const Profile* matched = nullptr;
    std::map<DWORD, std::wstring> desired;
    std::set<DWORD> autoPinned;
    std::set<DWORD> extremeSwept;
    if (pausedCopy) {
        // Paused means "govern nothing". An empty desired map makes the diff below clear
        // every applied mask on this very tick, and keeps clearing it until resumed.
        //
        // The selection is dropped for the same reason the sticky list is: on resume the
        // game in front should be pinned AT ONCE, not three seconds later, and a stale
        // incumbent left over from before the pause would be defended by rule 4 against the
        // game that is actually on screen.
        sticky.clear();
        selection = ProfileSelection();
    } else {
        // GetCurrentProcessId is the ONE impure input ComputeDesired needs, and it is passed
        // in rather than asked for: rule 4 must not pin the app's own sponsor-panel browser
        // subtree, and the pure function is told which pid is ours instead of calling Win32.
        // Until v0.5.4 a second impure half sat here, refreshing the All Games candidate list
        // on the watcher's own config copy; it went with the feature.
        PrepareCore0Dodge(cfgCopy, topoCopy, fresh);
        desired = ComputeDesired(fresh, cfgCopy, foregroundPid, sticky, &matched,
                                 GetCurrentProcessId(), &autoPinned, &extremeSwept,
                                 &selection);
    }

    ReconcileCore0Dodge(matched, fresh);
    if (matched == nullptr) {
        if (hasCore0Dodge) {
            hasCore0Dodge = false;
            core0Dodge = Core0DodgeRecord();
        }
        ResetCore0State();
    }
    std::set<DWORD> selfFamily;
    const DWORD selfPid = GetCurrentProcessId();
    selfFamily.insert(selfPid);
    if (!IsReservedPid(selfPid) && fresh.Find(selfPid) != nullptr) {
        const std::vector<DWORD> descendants = fresh.Descendants(selfPid);
        selfFamily.insert(descendants.begin(), descendants.end());
    }
    std::vector<PauseCandidateProc> matchedCandidates;
    const bool matchedCandidatesBuilt = !pausedCopy && matched != nullptr &&
                                        matched->extremeMode;
    if (matchedCandidatesBuilt) {
        matchedCandidates = BuildPauseCandidates(fresh, cfgCopy, *matched, foregroundPid,
                                                 selfFamily);
    }
    ApplyExtremePriorities(fresh, cfgCopy, desired, extremeSwept, matched, matchedCandidates,
                           pausedCopy);

    // GAME DETECTION SIGNAL (operator request 9) is NOT implemented, on purpose.
    // Noticing "a live process looks like a game and no enabled profile covers it" is cheap
    // from this thread - games.h::GuessGame is exactly that test - but there is nowhere to PUT
    // the answer. EngineStatus is frozen for this round and has no field for it, and a global
    // shared between the watcher thread and the UI thread without a lock is precisely the bug
    // class this design refuses to introduce; it would be far worse than the feature being
    // late. It needs one field on EngineStatus (candidate pid + exe + display name), published
    // under the same mutex as the rest of the status, after which this is about ten lines.

    // BACKGROUND GAME PAUSE. The snapshot and the foreground answer are shared by the CPU-set
    // policy and this policy. Reading the foreground once is important: a taskbar click between
    // two reads must not make one half decide "in front" while the other half decides "behind".
    const ULONGLONG pauseNowMs = GetTickCount64();
    std::vector<PauseGameView> livePauseViews;
    std::vector<std::wstring> toggleRequests;
    pauseProfilesInFront.clear();
    {
        std::lock_guard<std::mutex> lk(mu);
        toggleRequests.swap(pendingToggles);
    }

    for (size_t i = 0; i < cfgCopy.profiles.size(); ++i) {
        const Profile& profile = cfgCopy.profiles[i];
        if (!profile.enabled) continue;

        const std::vector<DWORD> matchedPids = MatchedGamePids(fresh, profile);
        if (matchedPids.empty()) {
            // The game is not running: drop its cached target, or the tray keeps offering a
            // Pause row for a game that has closed (Council round 19, 2026-12-10).
            pauseTargets.erase(ToLower(profile.name));
            continue;
        }

        PauseGameView view;
        view.profile = profile.name;
        view.pausesOthers = profile.pauseOthers;
        view.ownsForeground = GameOwnsForeground(fresh, matchedPids, foregroundPid);

        if (profile.pauseInBackground) {
            const std::wstring key = ToLower(profile.name);
            PauseTargetCache cache;
            std::map<std::wstring, PauseTargetCache>::iterator old = pauseTargets.find(key);
            if (old != pauseTargets.end()) cache = old->second;

            std::vector<std::pair<DWORD, ULONGLONG>> identityKey;
            for (size_t m = 0; m < matchedPids.size(); ++m) {
                const ProcInfo* pi = fresh.Find(matchedPids[m]);
                identityKey.push_back(std::make_pair(
                    matchedPids[m], pi == nullptr ? 0ull : pi->creationTime));
            }
            std::sort(identityKey.begin(), identityKey.end());
            const bool cacheExpired = old == pauseTargets.end() ||
                                      cache.key != identityKey ||
                                      cache.foregroundPid != foregroundPid ||
                                      pauseNowMs - cache.computedAtMs >= 2000ull;
            if (cacheExpired) {
                cache = PauseTargetCache();
                cache.key = identityKey;
                cache.foregroundPid = foregroundPid;
                cache.live = !identityKey.empty();

                std::vector<PauseCandidateProc> candidates;
                if (matchedCandidatesBuilt && matched != nullptr &&
                    IEquals(profile.name, matched->name)) {
                    candidates = matchedCandidates;
                } else {
                    candidates = BuildPauseCandidates(fresh, cfgCopy, profile, foregroundPid,
                                                       selfFamily);
                }
                // view.ownsForeground also counts a foreground window owned by a CHILD of a
                // matched process (a launcher whose game window is its child), which no
                // candidate's isForeground sees. A game in front has no pause target, so its
                // tray row stays greyed and a tray toggle waits (Council round 18i, 2026-12-10).
                const int selected =
                    view.ownsForeground ? -1 : SelectPrimaryPauseTarget(candidates);
                if (selected >= 0) {
                    const PauseCandidateProc& candidate =
                        candidates[static_cast<size_t>(selected)];
                    cache.pid = candidate.pid;
                    cache.creationTime = candidate.creationTime;
                    const ProcInfo* pi = fresh.Find(candidate.pid);
                    cache.exeName = pi == nullptr ? std::wstring() : pi->name;
                    cache.hasTarget = true;
                }
                cache.computedAtMs = pauseNowMs;
            }
            pauseTargets[key] = cache;
            // Nothing is paused automatically during a null-foreground episode: the foreground
            // answer above is the CACHED one while Windows reports none, so the automatic rule
            // would see the previous game in front and suspend the one the user just chose.
            view.pausable = cache.hasTarget &&
                            !PauseRefused(cache.pid, cache.creationTime) &&
                            !nullForeground.active;
        } else {
            view.pausable = false;
        }
        if (view.ownsForeground) pauseProfilesInFront.insert(ToLower(profile.name));
        livePauseViews.push_back(view);
    }

    // Tray toggles are consumed before the pure decision function so a manual action wins over
    // the automatic delay on the same tick. The actual Win32 operation remains on the watcher.
    for (size_t i = 0; i < toggleRequests.size(); ++i) {
        const std::wstring requested = toggleRequests[i];
        const std::wstring key = ToLower(requested);
        std::map<std::wstring, ActivePause>::iterator active = activePauses.find(key);
        if (active != activePauses.end()) {
            ExecuteResume(key, ResumeReason::Manual, true, ResumeMode::Force, pauseNowMs);
            continue;
        }

        const Profile* profile = cfgCopy.FindProfile(requested);
        if (profile == nullptr || !profile->enabled || !profile->pauseInBackground) {
            LogLine(L"engine: ignored pause toggle for profile '%s': no enabled background-pause "
                    L"profile", requested.c_str());
            continue;
        }
        std::map<std::wstring, PauseTargetCache>::const_iterator target = pauseTargets.find(key);
        if (target == pauseTargets.end() || !target->second.live) {
            LogLine(L"engine: ignored pause toggle for profile '%s': game is not live",
                    profile->name.c_str());
            continue;
        }
        if (!target->second.hasTarget ||
            PauseRefused(target->second.pid, target->second.creationTime)) {
            LogLine(L"engine: ignored pause toggle for profile '%s': no safe pause target",
                    profile->name.c_str());
            continue;
        }

        std::wstring pausedBy;
        for (size_t v = 0; v < livePauseViews.size(); ++v) {
            if (livePauseViews[v].ownsForeground &&
                !IEquals(livePauseViews[v].profile, profile->name)) {
                pausedBy = livePauseViews[v].profile;
                break;
            }
        }
        pauseTimers.manualHold.erase(key);
        ExecutePause(*profile, target->second, pausedBy, true, cfgCopy, pauseNowMs, &fresh);
    }

    std::vector<PausedGameView> pausedPauseViews;
    for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
         it != activePauses.end(); ++it) {
        PausedGameView view;
        view.profile = it->second.profile.name;
        view.pausedBy = it->second.pausedBy;
        view.manual = it->second.manual;
        const ProcInfo* live = fresh.Find(it->second.record.pid);
        view.processAlive = !PauseIdentityGone(
            it->second.record.pid, it->second.record.creationTime, live != nullptr,
            live == nullptr ? 0 : live->creationTime);
        const Profile* setting = cfgCopy.FindProfile(it->second.profile.name);
        view.settingStillOn = setting != nullptr && setting->enabled && setting->pauseInBackground;
        const Profile* pauser = it->second.pausedBy.empty()
                                    ? nullptr
                                    : cfgCopy.FindProfile(it->second.pausedBy);
        view.pauserAllowsPause = it->second.manual || pauser == nullptr || pauser->pauseOthers;
        view.resumeOnFgExit = setting == nullptr ? true : setting->resumeOnFgExit;
        pausedPauseViews.push_back(view);
    }

    const std::vector<PauseAction> pauseActions = DecidePauseActions(
        livePauseViews, pausedPauseViews, pausedCopy, pauseNowMs, cfgCopy.pauseDelayMs,
        pauseTimers);
    for (size_t i = 0; i < pauseActions.size(); ++i) {
        const PauseAction& action = pauseActions[i];
        const std::wstring key = ToLower(action.profile);
        if (action.kind == PauseActionKind::Resume) {
            ExecuteResume(key, action.reason, false, ResumeMode::Once, pauseNowMs);
            continue;
        }
        const Profile* profile = cfgCopy.FindProfile(action.profile);
        std::map<std::wstring, PauseTargetCache>::const_iterator target = pauseTargets.find(key);
        if (profile != nullptr && target != pauseTargets.end() && target->second.hasTarget) {
            ExecutePause(*profile, target->second, action.pausedBy, false, cfgCopy, pauseNowMs,
                         &fresh);
        }
    }

    // --- diff: pids that left the desired set (including pids that exited) ---------------
    std::vector<DWORD> toClear;
    for (std::map<DWORD, AppliedRec>::const_iterator it = applied.begin();
         it != applied.end(); ++it) {
        if (desired.find(it->first) == desired.end()) toClear.push_back(it->first);
    }
    // The pids whose recovery record may now leave the file. IT IS NOT `toClear`: a clear
    // that failed leaves the mask on a live process, and its record is the only thing that
    // can still undo it. See MayDropRecoveryRecord in apply_rules.h.
    std::vector<DWORD> clearedPids;
    for (size_t i = 0; i < toClear.size(); ++i) {
        const DWORD pid = toClear[i];
        std::map<DWORD, AppliedRec>::iterator a = applied.find(pid);
        if (a == applied.end()) continue;
        const AppliedRec& rec = a->second;

        ApplyResult clearResult = ApplyResult::Ok;   // the "there was nothing to clear" answer
        // NOT "was it blocked". A pid whose LAST attempt failed may still be carrying an
        // EARLIER mask that succeeded, and the old test skipped its clear entirely.
        if (NeedsClearOnLeaving(rec.everApplied)) {
            ApplyOutcome oc = ClearCpuSets(pid, rec.creationTime);
            clearResult = oc.result;
            if (oc.identityMismatch) {
                LogLine(L"engine: pid %lu was recycled before its mask could be cleared; "
                        L"the process behind that pid now is a stranger and is left alone",
                        static_cast<unsigned long>(pid));
            } else if (oc.result != ApplyResult::Ok && oc.result != ApplyResult::Gone) {
                LogLine(L"engine: clear pid %lu failed: %s (err %lu) - mask '%s' is STILL "
                        L"APPLIED, so its record and journal entry are kept and the next "
                        L"tick tries again",
                        static_cast<unsigned long>(pid),
                        ApplyResultName(oc.result),
                        static_cast<unsigned long>(oc.lastError),
                        rec.liveMaskName.c_str());
            }
        }

        // ponytail: a permanently un-clearable live pid is retried every tick for the life
        // of the run - one OpenProcess each. If that is ever measured as a cost, cap the
        // retries per pid; it is not capped now because giving up means abandoning a process
        // on half the machine, which is the worse failure.
        if (MayDropRecoveryRecord(rec.everApplied, clearResult)) {
            clearedPids.push_back(pid);
            applied.erase(a);
        }
    }
    // ONE rewrite for the whole batch, AFTER every clear. Per-pid JournalRemove cost 4-7 ms
    // each (see applier.h), which is invisible at the six processes rules 2-4 govern and is
    // 0.8 s of watcher thread at the ~200 extreme game mode governs - and this loop runs in
    // full the moment the game exits or the profile changes.
    //
    // AFTER the clears, not before, because that ordering IS the journal's contract: an entry
    // may only leave the file once the assignment it records is gone. Removing first and
    // crashing mid-loop would leave processes masked with nothing on disk to recover them.
    JournalRemoveMany(clearedPids);

    // --- diff: new pids, and pids whose desired mask CONTENT changed ---------------------
    // Re-issuing an identical mask every 250 ms would be pointless syscall traffic, so a
    // pid whose record already says what is wanted is skipped - but "what is wanted" is the
    // NAME AND THE PROCESSORS, never the name alone. See rule 5 in apply_rules.h for the
    // bug that cost: a mask edited in place, keeping its name, never reached a single
    // already-governed process.
    //
    // TWO PASSES SINCE EXTREME GAME MODE, and the split is a cost fix rather than a redesign.
    // The first pass decides what to do and journals EVERY new pid in one rewrite; the second
    // does the applying. The journal-before-apply guarantee is unchanged and is in fact
    // stronger - every entry is on disk before the FIRST setter call, rather than each one
    // just before its own - and the 4-7 ms per-entry cost measured in applier.h is paid once
    // instead of once per process.
    struct Pending {
        DWORD pid;
        std::wstring want;
        std::vector<ULONG> ids;
        bool needsRecord;      // a recovery record must reach disk before the setter may run
        std::wstring name;
        ULONGLONG creationTime;
    };
    std::vector<Pending> pending;
    std::vector<JournalEntry> toJournal;
    pending.reserve(desired.size());

    // THE RESOLVE HAS TO HAPPEN BEFORE THE GATE NOW, because the gate compares processors
    // and a name cannot supply them. Done naively that is one ResolveMask per DESIRED
    // PROCESS per tick - ~200 scans of the mask list every 250 ms under extreme game mode,
    // for an answer that is the same every time. Memoised per mask NAME instead, so the
    // cost is one resolve per DISTINCT mask - a governing profile names at most two, plus
    // the empty "clear" name - however many processes it governs.
    //
    // Tick-local by construction: it is declared here and dies at the end of the tick, so a
    // config edit between ticks is always seen. That is the whole point of the fix and a
    // memo that outlived the tick would re-introduce the bug it exists to close.
    struct ResolvedMask {
        bool ok = false;
        std::vector<ULONG> ids;   // normalised: ascending, no duplicates
    };
    std::map<std::wstring, ResolvedMask> resolvedByName;

    // Hoisted so the gate call below allocates nothing for a pid that has no record yet.
    const std::wstring kNoMaskName;
    const std::vector<ULONG> kNoMaskIds;

    for (std::map<DWORD, std::wstring>::const_iterator it = desired.begin();
         it != desired.end(); ++it) {
        const DWORD pid = it->first;
        const std::wstring& want = it->second;

        std::map<std::wstring, ResolvedMask>::iterator r = resolvedByName.find(want);
        if (r == resolvedByName.end()) {
            ResolvedMask rm;
            std::vector<ULONG> raw;
            rm.ok = ResolveMask(cfgCopy, want, raw);
            // NORMALISED ONCE, HERE. config.ini is hand-editable and ParseMaskValue keeps a
            // mask's ids in file order, so "8,1,3" arrives verbatim; normalising at the one
            // place they are read keeps the gate's comparison a plain vector == and makes
            // an order-only edit correctly a non-change. The setter takes these ids as a
            // SET (applier.cpp - SetProcessDefaultCpuSets), so ordering them changes what
            // is asked of Windows not at all.
            if (rm.ok) rm.ids = NormalizedMaskIds(raw);
            r = resolvedByName.insert(std::make_pair(want, rm)).first;
            // ONE line per distinct missing mask per tick, not one per process: the sweep
            // can hold two hundred pids and they would all name the same absent mask.
            if (!rm.ok) {
                LogLine(L"engine: profile names mask '%s' which is not in the config; "
                        L"the processes it would govern are left alone",
                        want.c_str());
            }
        }
        if (!r->second.ok) continue;
        const std::vector<ULONG>& wantIds = r->second.ids;

        std::map<DWORD, AppliedRec>::iterator a = applied.find(pid);
        const bool haveRecord = (a != applied.end());
        if (!NeedsReissue(haveRecord,
                          haveRecord ? a->second.maskName : kNoMaskName,
                          haveRecord ? a->second.maskIds : kNoMaskIds,
                          want, wantIds)) {
            continue;
        }

        Pending p;
        p.pid = pid;
        p.want = want;
        p.ids = wantIds;

        const ProcInfo* pi = fresh.Find(pid);
        p.name = pi ? pi->name : std::wstring();
        p.creationTime = pi ? pi->creationTime : 0;

        // 🔴 NOT "is this pid new to the map". A pid whose FIRST assignment was refused
        // keeps a map entry - blocked - and LOSES its journal entry, so `isNew` said false
        // on the next attempt and a later success was never recorded. The question the
        // journal actually asks is whether a record exists on disk.
        //
        // A record keyed on a creation time of ZERO is not a record: recovery matches on pid
        // AND creation time, so such an entry could never be matched to anything and would
        // sit in the file for ever. We do not write one - and nothing can land without one,
        // because the setter itself REFUSES a process it cannot identify (see applier.h).
        const bool recordable = (p.creationTime != 0);
        p.needsRecord = recordable &&
                        NeedsRecoveryRecord(haveRecord, haveRecord && a->second.journalled);
        pending.push_back(p);

        if (p.needsRecord) {
            JournalEntry e;
            e.pid = pid;
            e.creationTime = p.creationTime;
            e.name = p.name;
            toJournal.push_back(e);
        }
    }

    // 🔴 WRITTEN BEFORE ANY APPLY BELOW, AND THE RESULT IS OBEYED. Ordering alone was never
    // the guarantee: this call returned void until v0.4.4 and only LOGGED a failed write, so
    // a full disk still pinned every process in the batch with nothing on disk to undo them.
    // A false here holds those assignments back - see MayApplyAssignment in apply_rules.h.
    const bool journalOk = JournalAddMany(toJournal);

    // The blanket sweep's refusals, collected rather than logged one line each - see the note
    // on extremeSweptOut in engine.h.
    std::vector<std::wstring> extremeDenied;
    // Pids whose entry has to come back OUT: the process was gone, or the apply was refused
    // and NOTHING OF OURS HAS EVER LANDED ON IT. Batched like the adds, and the window that
    // opens between the failure and the removal is safe in the one direction that matters -
    // the journal briefly names a pid that carries no assignment, so a crash inside it costs
    // a redundant clear on the next launch.
    //
    // THE REVERSE MISTAKE - a masked process with no journal entry - USED TO BE REACHABLE
    // FROM HERE, in two ways, and a comment claiming otherwise is what let both survive
    // since v0.3.4. Both are now closed: an entry is only dropped when `everApplied` is
    // false, and an assignment is only attempted when its record reached disk.
    std::vector<DWORD> journalDrop;
    // Assignments not even attempted because their recovery record could not be written.
    int heldBack = 0;

    for (size_t i = 0; i < pending.size(); ++i) {
        const Pending& p = pending[i];

        if (!MayApplyAssignment(p.needsRecord, journalOk)) {
            // NOT recorded in `applied`, deliberately: nothing was attempted and nothing
            // landed, so the next tick must see this pid exactly as this one did and try
            // the journal write again. The process is left ON ALL CORES, which is the
            // machine's own default and needs no recovery record to undo.
            ++heldBack;
            continue;
        }

        std::map<DWORD, AppliedRec>::const_iterator prev = applied.find(p.pid);
        // CARRIED, NOT REBUILT. everApplied / liveMaskName / journalled describe history
        // this attempt does not erase - a failed move does not un-apply the mask that is
        // already on the process, nor delete the record that can undo it.
        AppliedRec rec;
        if (prev != applied.end()) rec = prev->second;
        rec.maskName = p.want;
        // 🔴 WITH the name, never instead of it. This is the value the next tick's gate
        // compares against a freshly resolved mask, so a mask edited in place stops looking
        // identical the moment its processors change.
        rec.maskIds = p.ids;
        rec.name = p.name;
        rec.creationTime = p.creationTime;
        rec.blocked = false;
        if (p.needsRecord) rec.journalled = true;   // the batch write above is on disk

        ApplyOutcome oc = p.want.empty() ? ClearCpuSets(p.pid, p.creationTime)
                                         : ApplyCpuSets(p.pid, p.ids, p.creationTime);
        rec.applyResult = oc.result;
        if (oc.result == ApplyResult::Ok) {
            rec.everApplied = true;
            rec.liveMaskName = p.want;
            applied[p.pid] = rec;
        } else if (oc.result == ApplyResult::Gone) {
            journalDrop.push_back(p.pid);
            applied.erase(p.pid);
        } else {
            // AccessDenied / InvalidParameter / OtherError. Recorded, never silently
            // skipped: it is counted into blockedCount and listed by name in Settings.
            rec.blocked = true;
            // ONLY when nothing of ours has ever landed on this pid. If an earlier mask
            // succeeded it is still on the process, and its record is the only thing that
            // can take it off again.
            if (!rec.everApplied) {
                journalDrop.push_back(p.pid);
                rec.journalled = false;
            }
            applied[p.pid] = rec;

            // ONE LINE PER PROCESS IS RIGHT FOR RULES 2-4 AND WRONG FOR RULE 4b. An app the
            // user named, or one the CPU% rule measured, being refused is news. A blanket
            // sweep of the whole desktop being refused by every elevated process on it is the
            // EXPECTED outcome - this app runs unelevated on purpose - and a hundred identical
            // AccessDenied lines would bury the failures that are news, in a log that rotates
            // by truncation. Those are counted here and summarised in one line below. They are
            // still counted into blockedCount and still named on the General page, so the
            // promise that nothing is skipped silently is kept where the user reads it.
            const bool sweptAndDenied =
                (oc.result == ApplyResult::AccessDenied) &&
                (extremeSwept.find(p.pid) != extremeSwept.end());
            if (sweptAndDenied) {
                extremeDenied.push_back(p.name.empty() ? std::wstring(L"(unnamed)") : p.name);
            } else {
                LogLine(L"engine: apply pid %lu mask '%s' failed: %s (err %lu)",
                        static_cast<unsigned long>(p.pid), p.want.c_str(),
                        ApplyResultName(oc.result),
                        static_cast<unsigned long>(oc.lastError));
            }

            // InvalidParameter from the SETTER means the CPU Set Ids themselves were
            // refused (ERROR_CPU_SET_INVALID / ERROR_INVALID_PARAMETER) - the stored ids no
            // longer describe this machine, which is what a topology change looks like from
            // here. The flag is raised for the UI; re-detection is NOT attempted from the
            // watcher thread, because silently re-deriving a user's hand-edited masks
            // behind their back is a worse outcome than telling them.
            if (oc.result == ApplyResult::InvalidParameter) {
                if (!staleTopology) {
                    LogLine(L"engine: pid %lu mask '%s' rejected as an invalid CPU Set Id "
                            L"(err %lu). The stored CPU Set Ids no longer match this "
                            L"machine; the topology needs re-detecting. Not re-detecting "
                            L"automatically - flag raised for the UI.",
                            static_cast<unsigned long>(p.pid), p.want.c_str(),
                            static_cast<unsigned long>(oc.lastError));
                }
                staleTopology = true;
            }
        }
    }
    JournalRemoveMany(journalDrop);

    if (heldBack > 0) {
        // ONE LINE, AND IT IS NEWS EVERY TIME. A journal write that fails is a disk or a
        // permission problem, not an expected refusal, and the user is entitled to know that
        // the app deliberately did nothing rather than that it quietly did the wrong thing.
        LogLine(L"engine: %d assignment(s) NOT applied this tick - their recovery records "
                L"could not be written, and an assignment that cannot be undone after a "
                L"crash is not one this app will make. Those processes stay on all cores.",
                heldBack);
    }

    if (!extremeDenied.empty()) {
        // Distinct executables, so the line says what a user can act on rather than repeating
        // one name forty times. The count is of PROCESSES and the list is of APPS, and the
        // sentence says which is which.
        std::set<std::wstring> distinct;
        for (size_t i = 0; i < extremeDenied.size(); ++i) distinct.insert(extremeDenied[i]);
        std::wstring names;
        size_t shown = 0;
        for (std::set<std::wstring>::const_iterator it = distinct.begin();
             it != distinct.end() && shown < 12; ++it, ++shown) {
            if (!names.empty()) names += L", ";
            names += *it;
        }
        if (distinct.size() > shown)
            names += L" and " + std::to_wstring(distinct.size() - shown) + L" more";
        LogLine(L"engine: extreme game mode - %d processes in %d apps refused the mask "
                L"(access denied; this app runs unelevated on purpose): %s",
                static_cast<int>(extremeDenied.size()),
                static_cast<int>(distinct.size()), names.c_str());
    }

    // --- rebuild the published status ----------------------------------------------------
    EngineStatus st;
    st.paused = pausedCopy;
    st.active = (matched != nullptr);
    st.staleTopology = staleTopology;
    st.core0Hot = core0HotState.hot;
    st.core0IsrDpcPct = core0HotState.lastIsrDpcPct;
    st.core0IrqPerSec = core0HotState.lastIrqPerSec;
    st.core0Dodged = hasCore0Dodge && matched != nullptr &&
                     IEquals(matched->name, core0Dodge.profile);
    st.gamePriorityRaised = gamePriorityActive;
    st.heavyPriorityCapped = static_cast<int>(heavyPriority.size());
    if (matched) {
        st.profileName = matched->name;
        st.gameMaskName = matched->gameMask;
        st.heavyMaskName = matched->heavyMask;
        const Mask* gameMask = cfgCopy.FindMask(matched->gameMask);
        st.gameMaskHasCore0 = gameMask != nullptr &&
                              StripCore0Ids(topoCopy, gameMask->ids).size() != gameMask->ids.size();
        st.gameMaskCanDodge = gameMask != nullptr &&
                              ShouldDodgeCore0(topoCopy, gameMask->ids);
        // THE SAME MATCHER ComputeDesired USED, deliberately, and not a raw FindBySpec. This
        // one skips reserved pids and takes the LOWEST match, so the pid reported here is the
        // pid the masks were actually built around rather than a second opinion that can
        // disagree with the first. Its original reason - that an All Games profile carried a
        // pipe-separated list a raw lookup could not match at all - went in v0.5.4; this one
        // did not.
        DWORD pid = 0;
        if (LowestLiveGamePid(fresh, *matched, pid)) st.gamePid = pid;
    }

    // AMD's V-Cache policy agent, RE-CHECKED HERE and not only at startup. amd3dvcacheSvc
    // launches amd3dvcacheUser.exe into the interactive session, so the agent can appear after
    // this app did and a startup-only probe would never notice. Probed ONLY while a profile's
    // game is actually governed: that is the moment two schedulers would be steering the same
    // threads, and it keeps the process snapshot off the idle path. Reuses this tick's snapshot
    // instead of taking a second one.
    //
    // THIS RAISES NOTHING. The watcher thread owns the applier and publishes an immutable
    // status; it does not own the UI and must never open a window, least of all during a game.
    // The entire visible effect is this field and one log line per transition.
    if (st.active) {
        const std::vector<DWORD> agentPids = fresh.FindBySpec(kVCacheAgentImage);
        bool agentNow = false;
        for (size_t i = 0; i < agentPids.size(); ++i) {
            if (IsProcessInOurSession(agentPids[i])) { agentNow = true; break; }
        }
        st.amdVCacheAgentActive = agentNow;
        if (ShouldLogAgentChange(lastAgentSeen, agentNow)) {
            const wchar_t* who =
                st.profileName.empty() ? L"(unnamed profile)" : st.profileName.c_str();
            if (agentNow) {
                LogLine(L"engine: AMD V-Cache agent now running while '%s' is governed", who);
            } else if (lastAgentSeen == AgentSeen::Present) {
                LogLine(L"engine: AMD V-Cache agent no longer running");
            } else {
                LogLine(L"engine: AMD V-Cache agent not running while '%s' is governed", who);
            }
        }
        lastAgentSeen = AgentSeenFrom(agentNow);
    }
    // No probe while idle, so lastAgentSeen is deliberately left alone: it records what was
    // last MEASURED, and going idle measures nothing. The published flag stays false because
    // nothing is pinned for the agent to be fighting over.

    std::set<DWORD> gameFamily;
    if (st.gamePid != 0) {
        std::vector<DWORD> fam = fresh.Descendants(st.gamePid);
        for (size_t i = 0; i < fam.size(); ++i) gameFamily.insert(fam[i]);
        gameFamily.insert(st.gamePid);
    }

    st.governed.reserve(desired.size());
    for (std::map<DWORD, std::wstring>::const_iterator it = desired.begin();
         it != desired.end(); ++it) {
        GovernedProcess g;
        g.pid = it->first;
        g.maskName = it->second;
        const ProcInfo* pi = fresh.Find(it->first);
        if (pi) g.name = pi->name;
        g.autoPinned = (autoPinned.find(it->first) != autoPinned.end());
        // From the set rule 4b actually decided, never re-derived here. The two flags cannot
        // both be true: ComputeDesired's rule-5 loops insert each pid into at most one of the
        // published sets.
        g.extremeSwept = (extremeSwept.find(it->first) != extremeSwept.end());
        std::map<DWORD, AppliedRec>::const_iterator a = applied.find(it->first);
        g.blocked = (a != applied.end() && a->second.blocked);
        g.applyResult = a != applied.end() ? a->second.applyResult
                                           : ApplyResult::OtherError;
        if (g.blocked) ++st.blockedCount;
        if (gameFamily.find(it->first) != gameFamily.end()) ++st.gameProcCount;
        else ++st.heavyCount;
        st.governed.push_back(g);
    }

    BuildPauseStatus(st, cfgCopy);

    LARGE_INTEGER qpc1;
    qpc1.QuadPart = 0;
    QueryPerformanceCounter(&qpc1);
    const double micros =
        static_cast<double>(qpc1.QuadPart - qpc0.QuadPart) / QpcTicksPerMicro();

    st.lastTickMs = static_cast<int>(micros / 1000.0);
    st.tooltip = BuildTooltip(st);

    // MRU STAMPING. The watcher has just selected a profile that differs from the last one.
    //
    // The stamp itself is deliberately left to the UI. EngineStatus is frozen for this round,
    // so there is no field to publish "I stamped it" through - but the UI does not need one:
    // it already reads EngineStatus::profileName on every notify and can see this exact
    // transition itself. It is also the only side that CAN do the job, because it owns the
    // authoritative Config and the save path. Stamping cfgCopy here would be worse than
    // useless - cfgCopy is a per-tick copy, the shared cfg is overwritten wholesale by the
    // next SetConfig, and Config::MarkProfileUsed would never reach disk.
    //
    // What the watcher CAN do without a header change is make the transition visible, so a
    // missing stamp is diagnosable from the log rather than by guesswork.
    //
    // AND IT SAYS WHY. With two games running the profile can change because one of them
    // just started, because one of them just exited, or because the operator alt-tabbed and
    // held the other game in front for the full dwell - and those three read identically in
    // a log that only names the winner. The reason comes from ComputeDesired's own decision
    // (ProfileSelection::reason), so the log cannot describe a rule the engine did not run.
    if (st.profileName != lastProfileName && !st.profileName.empty()) {
        LogLine(L"engine: profile '%s' selected (was '%s'), reason: %s; "
                L"MRU stamp is the UI's to write",
                st.profileName.c_str(),
                lastProfileName.empty() ? L"(none)" : lastProfileName.c_str(),
                SelectReasonText(selection.reason));
    }
    lastProfileName = st.profileName;
    lastPublishedGamePid = st.gamePid;
    lastPublishedGameCreationTime = 0;
    const ProcInfo* publishedGame = fresh.Find(st.gamePid);
    if (publishedGame != nullptr) lastPublishedGameCreationTime = publishedGame->creationTime;

    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(mu);
        changed = !StatusEquivalent(status, st);
        status = st;
        lastTickMicros = micros;
    }
    if (changed && hwnd != nullptr) {
        PostMessage(hwnd, msg, 0, 0);
    }

    prevSnap = fresh;
    havePrev = true;
    return st.lastTickMs;
}

void Engine::Impl::PublishPauseStatus(const Config& cfgCopy) {
    HWND hwnd = nullptr;
    UINT msg = 0;
    EngineStatus st;
    {
        std::lock_guard<std::mutex> lk(mu);
        hwnd = notifyHwnd;
        msg = notifyMsg;
        st = status;
    }
    BuildPauseStatus(st, cfgCopy);
    st.tooltip = BuildTooltip(st);

    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(mu);
        changed = !StatusEquivalent(status, st);
        status = st;
    }
    if (changed && hwnd != nullptr) PostMessage(hwnd, msg, 0, 0);
}

unsigned Engine::Impl::NullForegroundInput() const {
#ifdef CD_TESTS
    const int forced = nullForegroundTestInput.load(std::memory_order_relaxed);
    if (forced >= 0) return static_cast<unsigned>(forced);
#endif
    unsigned input = 0;
    if ((::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) input |= 1u << 0;
    if ((::GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) input |= 1u << 1;
    if ((::GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0) input |= 1u << 2;
    if ((::GetAsyncKeyState(VK_MENU) & 0x8000) != 0) input |= 1u << 3;
    if ((::GetAsyncKeyState(VK_TAB) & 0x8000) != 0) input |= 1u << 4;
    if ((::GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) input |= 1u << 5;
    if ((::GetAsyncKeyState(VK_RWIN) & 0x8000) != 0) input |= 1u << 6;
    return input;
}

DWORD Engine::Impl::NullForegroundPid() const {
#ifdef CD_TESTS
    const int forced = nullForegroundTestForegroundPid.load(std::memory_order_relaxed);
    if (forced >= 0) return static_cast<DWORD>(forced);
#endif
    const HWND foreground = ::GetForegroundWindow();
    if (foreground == nullptr) return 0;
    DWORD foregroundPid = ResolveGhostWindowPid(foreground);
    if (foregroundPid == 0) ::GetWindowThreadProcessId(foreground, &foregroundPid);
    return foregroundPid;
}

bool Engine::Impl::RepauseNullForeground(const Config& cfgCopy,
                                         const std::wstring& keepKey,
                                         bool enginePaused,
                                         ULONGLONG nowMs,
                                         int& repaused,
                                         int& kept) {
    repaused = 0;
    kept = 0;
    bool changed = false;

    const DWORD foregroundPid = NullForegroundPid();
    ProcessSnapshot fresh;
    bool snapshotOk = false;
    if (foregroundPid != 0) {
        int totalLp = GetTotalLogicalProcessors();
        if (totalLp <= 0) totalLp = 1;
        snapshotOk = fresh.Take(nullptr, 30, totalLp, 0);
#ifdef CD_TESTS
        if (ConsumeSnapshotFailureForTests(snapshotFailCount)) snapshotOk = false;
#endif
    }

    if (foregroundPid != 0 && !snapshotOk) {
        LogLine(L"engine: null-foreground re-pause skipped: process snapshot failed");
        for (std::map<std::wstring, ActivePause>::const_iterator it =
                 nullForeground.resumed.begin();
             it != nullForeground.resumed.end(); ++it) {
            ++kept;
        }
        return false;
    }

    const Profile* front = nullptr;
    if (!keepKey.empty()) {
        const std::map<std::wstring, ActivePause>::const_iterator frontEntry =
            nullForeground.resumed.find(keepKey);
        if (frontEntry != nullForeground.resumed.end())
            front = cfgCopy.FindProfile(frontEntry->second.profile.name);
    }

    for (std::map<std::wstring, ActivePause>::const_iterator it =
             nullForeground.resumed.begin();
         it != nullForeground.resumed.end(); ++it) {
        if (!keepKey.empty() && it->first == keepKey) {
            ++kept;
            continue;
        }

        const ActivePause& old = it->second;
        const std::vector<DWORD> noDescendants;
        bool ownsForeground = NullForegroundEntryOwnsForeground(
            foregroundPid, old.record.pid, noDescendants);
        if (!ownsForeground && snapshotOk) {
            const ProcInfo* root = fresh.Find(old.record.pid);
            if (root != nullptr && root->creationTime == old.record.creationTime) {
                const std::vector<DWORD> descendants = fresh.Descendants(old.record.pid);
                ownsForeground = NullForegroundEntryOwnsForeground(
                    foregroundPid, old.record.pid, descendants);
            }
        }
        if (ownsForeground) {
            ++kept;
            continue;
        }
        const Profile* setting = cfgCopy.FindProfile(old.profile.name);
        const Profile* pauser = old.pausedBy.empty() ? nullptr : cfgCopy.FindProfile(old.pausedBy);
        if (!ShouldRepauseNullForeground(enginePaused, setting, old.manual, pauser, front)) {
            ++kept;
            continue;
        }

        PauseTargetCache target;
        target.pid = old.record.pid;
        target.creationTime = old.record.creationTime;
        target.exeName = old.exeName;
        target.live = true;
        target.hasTarget = true;
        changed = ExecutePause(*setting, target, old.pausedBy, old.manual,
                               cfgCopy, nowMs, snapshotOk ? &fresh : nullptr) || changed;
        std::map<std::wstring, ActivePause>::const_iterator active =
            activePauses.find(it->first);
        if (active != activePauses.end() &&
            active->second.record.pid == old.record.pid &&
            active->second.record.creationTime == old.record.creationTime) {
            ++repaused;
        } else {
            ++kept;
        }
    }
    return changed;
}

void Engine::Impl::NullForegroundCheck() {
    if (activePauseCount.load(std::memory_order_acquire) == 0 && !nullForeground.active) {
        nullForeground.latched = false;
        nullForeground.holding = false;
        nullForeground.lastHoldingMs = 0;
        return;
    }

    const unsigned input = NullForegroundInput();
    const bool newPress = NullForegroundHasNewPress(nullForegroundPreviousInput, input);
    nullForegroundPreviousInput = input;
    if (nullForeground.latched && newPress) {
        nullForeground.latched = false;
        nullForeground.holding = false;
        nullForeground.lastHoldingMs = 0;
    }

    const ULONGLONG nowMs = GetTickCount64();
    if (input != 0) nullForegroundInputMs = nowMs;
    const DWORD foregroundPid = NullForegroundPid();

    if (foregroundPid != 0) {
        if (nullForeground.latched) nullForeground.latched = false;
        nullForeground.holding = false;
        nullForeground.lastHoldingMs = 0;

        if (!nullForeground.active) return;

        int totalLp = GetTotalLogicalProcessors();
        if (totalLp <= 0) totalLp = 1;
        ProcessSnapshot fresh;
        std::wstring targetKey;
        for (std::map<std::wstring, ActivePause>::const_iterator it =
                 nullForeground.resumed.begin();
             it != nullForeground.resumed.end(); ++it) {
            const ActivePause& old = it->second;
            if (foregroundPid == old.record.pid) {
                if (LiveProcessMatchesCreation(old.record.pid, old.record.creationTime)) {
                    targetKey = it->first;
                    break;
                }
                continue;
            }
        }
        if (targetKey.empty() && fresh.Take(nullptr, 30, totalLp, 0)) {
            for (std::map<std::wstring, ActivePause>::const_iterator it =
                     nullForeground.resumed.begin();
                 it != nullForeground.resumed.end(); ++it) {
                const ActivePause& old = it->second;
                const ProcInfo* root = fresh.Find(old.record.pid);
                if (root == nullptr || root->creationTime != old.record.creationTime) continue;

                const std::vector<DWORD> descendants = fresh.Descendants(old.record.pid);
                const bool owns = NullForegroundEntryOwnsForeground(
                    foregroundPid, old.record.pid, descendants);
                if (owns) {
                    targetKey = it->first;
                    break;
                }
            }
        }
        if (!targetKey.empty()) {
            Config cfgCopy;
            bool pausedCopy = false;
            {
                std::lock_guard<std::mutex> lk(mu);
                cfgCopy = cfg;
                pausedCopy = paused;
            }

            int repaused = 0;
            int kept = 0;
            bool changed = RepauseNullForeground(cfgCopy, targetKey, pausedCopy,
                                                 nowMs, repaused, kept);

            std::wstring targetProfile = L"none";
            const std::map<std::wstring, ActivePause>::const_iterator target =
                nullForeground.resumed.find(targetKey);
            if (target != nullForeground.resumed.end())
                targetProfile = target->second.profile.name;
            LogLine(L"engine: null-foreground episode resumed=%d target='%s' "
                    L"re-paused=%d kept=%d elapsed_ms=%llu",
                    static_cast<int>(nullForeground.resumed.size()), targetProfile.c_str(),
                    repaused, kept, static_cast<unsigned long long>(nowMs -
                                                              nullForeground.startedMs));
            nullForeground.active = false;
            nullForegroundEpisodeActive.store(0, std::memory_order_release);
            nullForeground.resumed.clear();
            nullForeground.holding = false;
            nullForeground.lastHoldingMs = 0;
            if (changed) PublishPauseStatus(cfgCopy);
            return;
        }
    }

    if (nullForeground.active) {
        // A UAC prompt or the lock screen also reads as NULL: that one is nobody's switch.
        if (foregroundPid == 0 && IsNormalInputDesktop()) {
            nullForeground.deadlineMs = NullForegroundDeadline(nullForeground.startedMs, nowMs,
                                                               nullForegroundInputMs);
        }
        if (nowMs < nullForeground.deadlineMs) return;

        Config cfgCopy;
        bool pausedCopy = false;
        {
            std::lock_guard<std::mutex> lk(mu);
            cfgCopy = cfg;
            pausedCopy = paused;
        }
        int repaused = 0;
        int kept = 0;
        const bool changed = RepauseNullForeground(cfgCopy, std::wstring(), pausedCopy,
                                                   nowMs, repaused, kept);
        LogLine(L"engine: null-foreground episode resumed=%d target='none' re-paused=%d "
                L"kept=%d elapsed_ms=%llu front_pid=%lu input_age_ms=%llu",
                static_cast<int>(nullForeground.resumed.size()), repaused, kept,
                static_cast<unsigned long long>(nowMs - nullForeground.startedMs),
                static_cast<unsigned long>(foregroundPid),
                static_cast<unsigned long long>(nowMs - nullForegroundInputMs));
        nullForeground.active = false;
        nullForegroundEpisodeActive.store(0, std::memory_order_release);
        nullForeground.resumed.clear();
        nullForeground.holding = false;
        nullForeground.lastHoldingMs = 0;
        nullForeground.latched = true;
        if (changed) PublishPauseStatus(cfgCopy);
        return;
    }

    if (nullForeground.latched || !IsNormalInputDesktop()) {
        nullForeground.holding = false;
        nullForeground.lastHoldingMs = 0;
        return;
    }

    if (!nullForeground.holding) {
        nullForeground.holding = true;
        nullForeground.lastHoldingMs = nowMs;
        return;
    }
    if (nowMs - nullForeground.lastHoldingMs < 25ull) return;

    nullForeground.active = true;
    nullForegroundEpisodeActive.store(1, std::memory_order_release);
    nullForeground.startedMs = nowMs;
    nullForeground.deadlineMs = NullForegroundDeadline(nowMs, nowMs, nullForegroundInputMs);
    nullForeground.holding = false;
    nullForeground.lastHoldingMs = 0;

    bool pausedAtStart = false;
    {
        std::lock_guard<std::mutex> lk(mu);
        pausedAtStart = paused;
    }
    LogLine(L"engine: null-foreground episode started paused=%d",
            pausedAtStart ? 1 : 0);

    std::vector<std::wstring> pausedProfiles;
    for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
         it != activePauses.end(); ++it) {
        pausedProfiles.push_back(it->first);
    }
    for (size_t i = 0; i < pausedProfiles.size(); ++i) {
        const std::wstring& key = pausedProfiles[i];
        const std::map<std::wstring, ActivePause>::const_iterator old =
            activePauses.find(key);
        if (old == activePauses.end()) continue;
        const ActivePause copy = old->second;
        const bool changed = ExecuteResume(key, ResumeReason::Foreground, false,
                                           ResumeMode::Once, nowMs, false);
        if (activePauses.find(key) == activePauses.end()) {
            nullForeground.resumed[key] = copy;
        }
        if (changed) {
            Config cfgCopy;
            {
                std::lock_guard<std::mutex> lk(mu);
                cfgCopy = cfg;
            }
            PublishPauseStatus(cfgCopy);
        }
    }
}

void Engine::Impl::FastPath() {
    Config cfgCopy;
    EngineStatus before;
    std::vector<std::wstring> toggleRequests;
    {
        std::lock_guard<std::mutex> lk(mu);
        cfgCopy = cfg;
        before = status;
        toggleRequests.swap(pendingToggles);
    }

    const ULONGLONG nowMs = GetTickCount64();
    bool anythingChanged = false;
    std::vector<std::wstring> deferred;
    for (size_t i = 0; i < toggleRequests.size(); ++i) {
        const std::wstring key = ToLower(toggleRequests[i]);
        std::map<std::wstring, ActivePause>::iterator active = activePauses.find(key);
        if (active != activePauses.end()) {
            anythingChanged = ExecuteResume(key, ResumeReason::Manual, true,
                                            ResumeMode::Force, nowMs) || anythingChanged;
            continue;
        }

        const Profile* profile = cfgCopy.FindProfile(toggleRequests[i]);
        if (profile == nullptr || !profile->enabled || !profile->pauseInBackground) {
            LogLine(L"engine: ignored pause toggle for profile '%s': no enabled background-pause "
                    L"profile", toggleRequests[i].c_str());
            continue;
        }
        // The cache was filled by the last tick, which may have run while this game was in front
        // (no target then). The fast path takes no process snapshot, so it cannot choose a target
        // itself: the request goes back on the queue and the next tick, which chooses again under
        // the foreground it reads, pauses the game or logs why not (C109).
        std::map<std::wstring, PauseTargetCache>::const_iterator target = pauseTargets.find(key);
        if (target == pauseTargets.end() || !target->second.live ||
            !target->second.hasTarget) {
            LogLine(L"engine: pause toggle for profile '%s' waits for the next tick: no cached "
                    L"safe target", profile->name.c_str());
            deferred.push_back(toggleRequests[i]);
            continue;
        }
        pauseTimers.manualHold.erase(key);
        std::wstring pausedBy;
        if (before.active && !IEquals(before.profileName, profile->name)) {
            pausedBy = before.profileName;
        }
        anythingChanged = ExecutePause(*profile, target->second, pausedBy, true, cfgCopy, nowMs,
                                       nullptr) ||
                          anythingChanged;
    }
    if (!deferred.empty()) {
        // Ahead of anything queued since the swap above, so the requests keep their order.
        std::lock_guard<std::mutex> lk(mu);
        pendingToggles.insert(pendingToggles.begin(), deferred.begin(), deferred.end());
    }

    const DWORD foregroundPid = GetForegroundPid();
    std::vector<std::pair<DWORD, ULONGLONG>> paused;
    std::vector<std::wstring> pausedKeys;
    for (std::map<std::wstring, ActivePause>::const_iterator it = activePauses.begin();
         it != activePauses.end(); ++it) {
        paused.push_back(std::make_pair(it->second.record.pid, it->second.record.creationTime));
        pausedKeys.push_back(it->first);
    }
    const std::vector<size_t> foregroundResumes =
        SelectForegroundResumes(paused, foregroundPid, ProcessDescent);
    for (size_t i = 0; i < foregroundResumes.size(); ++i) {
        anythingChanged = ExecuteResume(pausedKeys[foregroundResumes[i]],
                                        ResumeReason::Foreground, false,
                                        ResumeMode::Once, nowMs) || anythingChanged;
    }

    if (!anythingChanged) return;
    PublishPauseStatus(cfgCopy);
}

void Engine::Impl::WatcherLoop() {
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(tickMu);
            Tick();
        }
        int p;
        {
            std::lock_guard<std::mutex> lk(mu);
            p = PollMs();
        }
        // The stop event doubles as the sleep, so Stop() is immediate. A foreground change or
        // tray toggle takes the fast path and waits only for the REST of this period; starting
        // a fresh full period here would make the next normal tick late and corrupt the
        // tick-counted CPU dwell/debounce.
        const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(p);
        for (;;) {
            const ULONGLONG now = GetTickCount64();
            const ULONGLONG remaining = deadline > now ? deadline - now : 0ull;
            const bool needNullForegroundCheck =
                activePauseCount.load(std::memory_order_acquire) > 0 ||
                nullForegroundEpisodeActive.load(std::memory_order_acquire) != 0 ||
                nullForeground.latched;
            ULONGLONG waitMs = remaining;
            // 15 ms, not 30: the wait and GetTickCount64 both step in ~15.6 ms ticks, so a 30 ms
            // cap sampled every ~31 ms and the click-to-resume latency read 70-86 ms against a
            // 100 ms budget (Gate B S3, 2026-12-05). The 25 ms debounce is unchanged.
            if (needNullForegroundCheck && waitMs > 15ull) waitMs = 15ull;
            HANDLE h[3] = { stopEvent, wakeEvent, fastEvent };
            const DWORD w = WaitForMultipleObjects(
                3, h, FALSE, static_cast<DWORD>(waitMs > 0xFFFFFFFFull
                                                    ? 0xFFFFFFFFull
                                                    : waitMs));
            if (w == WAIT_OBJECT_0) return;
            if (w == WAIT_OBJECT_0 + 2) {
                std::lock_guard<std::mutex> lk(tickMu);
                FastPath();
                continue;
            }
            if (w == WAIT_TIMEOUT && needNullForegroundCheck) {
                std::lock_guard<std::mutex> lk(tickMu);
                NullForegroundCheck();
                if (GetTickCount64() < deadline) continue;
            }
            // wakeEvent means a configuration or engine-pause change: run a normal tick now.
            // WAIT_TIMEOUT also starts the next cadence tick.
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------

Engine::Engine() : impl_(new Impl()) {}

Engine::~Engine() {
    // RESOURCE RELEASE ONLY. A destructor may run at CRT teardown, where every
    // function-local static this program owns is already destroyed. Shutdown WORK - mask
    // restoration, journal truncation, logging - belongs to Stop(), which must be called
    // while the program is still running. The join is mandatory: ~std::thread on a joinable
    // thread calls std::terminate.
    if (impl_->stopEvent) SetEvent(impl_->stopEvent);
    if (impl_->worker.joinable()) impl_->worker.join();
    SetForegroundChangeEvent(nullptr);
    if (impl_->stopEvent) { CloseHandle(impl_->stopEvent); impl_->stopEvent = nullptr; }
    if (impl_->wakeEvent) { CloseHandle(impl_->wakeEvent); impl_->wakeEvent = nullptr; }
    if (impl_->fastEvent) { CloseHandle(impl_->fastEvent); impl_->fastEvent = nullptr; }
}

void Engine::Start(HWND notifyHwnd, UINT notifyMsg) {
    if (impl_->worker.joinable()) return;   // already running; Start is not a restart

    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->notifyHwnd = notifyHwnd;
        impl_->notifyMsg = notifyMsg;
    }

    if (!impl_->stopEvent) impl_->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!impl_->wakeEvent) impl_->wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl_->fastEvent) impl_->fastEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl_->stopEvent || !impl_->wakeEvent || !impl_->fastEvent) {
        LogLine(L"engine: CreateEvent failed (err %lu); watcher not started",
                static_cast<unsigned long>(GetLastError()));
        return;
    }
    ResetEvent(impl_->stopEvent);
    SetForegroundChangeEvent(impl_->fastEvent);

    bool journalReadable = false;
    const std::vector<SuspendRecord> journal = SuspendJournalRead(&journalReadable);
    if (journalReadable) {
        std::lock_guard<std::mutex> tickLock(impl_->tickMu);
        Config cfgCopy;
        {
            std::lock_guard<std::mutex> lk(impl_->mu);
            cfgCopy = impl_->cfg;
        }
        for (size_t i = 0; i < journal.size(); ++i) {
            const SuspendRecord& record = journal[i];
            const std::wstring key = ToLower(record.profile);
            if (impl_->activePauses.find(key) != impl_->activePauses.end()) {
                LogLine(L"engine: skipped restored paused pid %lu (%s): profile already active",
                        static_cast<unsigned long>(record.pid), record.exeName.c_str());
                continue;
            }
            Impl::ActivePause active;
            const Profile* configured = cfgCopy.FindProfile(record.profile);
            if (configured != nullptr) {
                active.profile = *configured;
            } else {
                active.profile.name = record.profile;
            }
            active.exeName = record.exeName;
            active.record = record;
            active.windows.clear();
            active.manual = false;
            active.pausedBy = L"previous run";
            impl_->activePauses[key] = active;
            LogLine(L"engine: restored paused pid %lu (%s) from the suspend journal",
                    static_cast<unsigned long>(record.pid), record.exeName.c_str());
        }
        impl_->activePauseCount.store(static_cast<int>(impl_->activePauses.size()),
                                      std::memory_order_release);
    }

    Impl* p = impl_.get();
    impl_->worker = std::thread([p]() { p->WatcherLoop(); });
}

void Engine::Stop() {
    // Fixed shutdown order: stop accepting work, join the watcher so nothing can apply
    // behind us, clear every applied mask, then truncate the journal. Clearing before the
    // join would race the watcher's own apply path.
    if (impl_->stopEvent) SetEvent(impl_->stopEvent);
    if (impl_->worker.joinable()) impl_->worker.join();
    SetForegroundChangeEvent(nullptr);

    std::vector<DWORD> cleared;
    size_t stillApplied = 0;
    {
        std::lock_guard<std::mutex> lk(impl_->tickMu);
        impl_->RestoreExtremePriorities();
        const ULONGLONG nowMs = GetTickCount64();
        std::vector<std::wstring> pausedProfiles;
        for (std::map<std::wstring, Impl::ActivePause>::const_iterator it =
                 impl_->activePauses.begin(); it != impl_->activePauses.end(); ++it) {
            pausedProfiles.push_back(it->first);
        }
        for (size_t i = 0; i < pausedProfiles.size(); ++i) {
            impl_->ExecuteResume(pausedProfiles[i], ResumeReason::Shutdown, false,
                                 ResumeMode::Once, nowMs);
        }
        impl_->activePauses.clear();
        impl_->activePauseCount.store(0, std::memory_order_release);
        if (impl_->nullForeground.active) {
            LogLine(L"engine: null-foreground episode abandoned at stop resumed=%d",
                    static_cast<int>(impl_->nullForeground.resumed.size()));
        }
        impl_->nullForegroundEpisodeActive.store(0, std::memory_order_release);
        impl_->pauseTimers = PauseTimers();
        impl_->failedPauses.clear();
        impl_->pauseTargets.clear();
        impl_->pauseNotice.clear();
        impl_->pauseNoticeSeq = 0;
        impl_->pauseNoticeIdentity = std::make_pair(0ul, 0ull);
        impl_->pauseNoticeIdentityValid = false;
        impl_->nullForeground = Impl::NullForegroundEpisode();
        impl_->nullForegroundPreviousInput = 0;
        impl_->nullForegroundInputMs = 0;
        cleared = impl_->ClearAllApplied();
        // Read under the lock that guards it, like everything else in this block. The
        // watcher is joined by now, but a count sampled outside its own lock is a habit
        // this file does not have.
        stillApplied = impl_->applied.size();
        impl_->sticky.clear();
        impl_->havePrev = false;
        impl_->lastProfileName.clear();
        impl_->lastPublishedGamePid = 0;
        impl_->lastPublishedGameCreationTime = 0;
        impl_->ResetCore0State();
        impl_->hasCore0Dodge = false;
        impl_->core0Dodge = Core0DodgeRecord();
        impl_->core0HotOverride.store(-1, std::memory_order_relaxed);
        impl_->priorityRefusals.clear();
        impl_->staleTopology = false;
        // Rule 1's memory is session state like the rest of this block, and leaving it
        // behind would let a reused Engine object defend an incumbent from the last run.
        impl_->selection = ProfileSelection();
    }
    // 🔴 TRUNCATE ONLY WHEN THERE IS PROVABLY NOTHING LEFT TO RECOVER. This used to be an
    // unconditional JournalClearAll(), which threw away the recovery record of every process
    // whose clear had just FAILED - the one case where the file is the only thing standing
    // between the user and a process pinned to half the machine until they notice.
    if (stillApplied == 0) {
        JournalClearAll();
    } else {
        JournalRemoveMany(cleared);
        LogLine(L"engine: shutdown left %d assignment(s) that could not be cleared; their "
                L"journal entries are kept so the next launch undoes them",
                static_cast<int>(stillApplied));
    }

    if (impl_->stopEvent) { CloseHandle(impl_->stopEvent); impl_->stopEvent = nullptr; }
    if (impl_->wakeEvent) { CloseHandle(impl_->wakeEvent); impl_->wakeEvent = nullptr; }
    if (impl_->fastEvent) { CloseHandle(impl_->fastEvent); impl_->fastEvent = nullptr; }

    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->pendingToggles.clear();
    }

    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->notifyHwnd = nullptr;
        impl_->notifyMsg = 0;
        EngineStatus fresh;
        fresh.paused = impl_->paused;
        fresh.tooltip = BuildTooltip(fresh);
        impl_->status = fresh;
    }
}

void Engine::SetConfig(const Config& c) {
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->cfg = c;            // whole immutable copy swapped in one move
    }
    if (impl_->wakeEvent) SetEvent(impl_->wakeEvent);
}

void Engine::SetTopology(const Topology& t) {
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->topo = t;
    }
    if (impl_->wakeEvent) SetEvent(impl_->wakeEvent);
}

void Engine::SetPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        if (impl_->paused == paused) return;
        impl_->paused = paused;
    }
    // Waking the watcher is how "clears every applied mask immediately" is honoured without
    // the calling (UI) thread ever entering the applier. When no watcher is running - tests
    // and --bench - the next TickOnce does it.
    if (impl_->wakeEvent) SetEvent(impl_->wakeEvent);
}

void Engine::RequestPauseToggle(const std::wstring& profileName) {
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->pendingToggles.push_back(profileName);
    }
    if (impl_->fastEvent) SetEvent(impl_->fastEvent);
}

bool Engine::IsPaused() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->paused;
}

EngineStatus Engine::GetStatus() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->status;
}

EngineStatus Engine::GetTrayStatus() const {
    EngineStatus status;
    Config cfg;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        status = impl_->status;
        if (std::none_of(status.pausableGames.begin(), status.pausableGames.end(),
                         [](const PausableGameInfo& row) { return !row.paused && row.pid != 0; })) {
            return status;
        }
        cfg = impl_->cfg;
    }

    // Refresh the menu outside the status lock. Only the watcher picks a pause target.
    ProcessSnapshot processes;
    const bool haveSnapshot = processes.Take(nullptr, 0, 0, 0);
    const DWORD foregroundPid = GetForegroundPid();
    for (PausableGameInfo& row : status.pausableGames) {
        if (row.paused || row.pid == 0) continue;
        const Profile* profile = cfg.FindProfile(row.profile);
        if (!haveSnapshot || profile == nullptr || !profile->enabled || !profile->pauseInBackground) {
            row.pid = 0;
            continue;
        }
        const std::vector<DWORD> matchedPids = MatchedGamePids(processes, *profile);
        row.inFront = GameOwnsForeground(processes, matchedPids, foregroundPid);
        if (!std::binary_search(matchedPids.begin(), matchedPids.end(), row.pid)) row.pid = 0;
    }
    return status;
}

int Engine::TickOnce() {
    std::lock_guard<std::mutex> lk(impl_->tickMu);
    return impl_->Tick();
}

#ifdef CD_TESTS
void Engine::SetCore0HotForTests(int hot) {
    if (hot < 0) hot = -1;
    impl_->core0HotOverride.store(hot == 0 ? 0 : hot == 1 ? 1 : -1,
                                  std::memory_order_relaxed);
}

void Engine::SetSnapshotFailForTests(int count) {
    if (count < 0) count = 0;
    impl_->snapshotFailCount.store(count, std::memory_order_relaxed);
}

int Engine::SnapshotFailRemainingForTests() const {
    return impl_->snapshotFailCount.load(std::memory_order_relaxed);
}

bool Engine::PauseAgainForTests(const std::wstring& profileName) {
    std::lock_guard<std::mutex> tickLock(impl_->tickMu);
    Config cfgCopy;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        cfgCopy = impl_->cfg;
    }

    const std::wstring key = ToLower(profileName);
    const Profile* profile = cfgCopy.FindProfile(profileName);
    if (profile == nullptr || !profile->enabled || !profile->pauseInBackground) return false;
    const std::map<std::wstring, Impl::PauseTargetCache>::const_iterator target =
        impl_->pauseTargets.find(key);
    if (target == impl_->pauseTargets.end() || !target->second.live ||
        !target->second.hasTarget ||
        impl_->PauseRefused(target->second.pid, target->second.creationTime)) {
        return false;
    }
    impl_->pauseTimers.manualHold.erase(key);
    return impl_->ExecutePause(*profile, target->second, std::wstring(), true,
                               cfgCopy, GetTickCount64(), nullptr);
}

void Engine::SetNullForegroundInputForTests(int mask) {
    impl_->nullForegroundTestInput.store(mask, std::memory_order_relaxed);
}

void Engine::SetNullForegroundForegroundForTests(int pid) {
    impl_->nullForegroundTestForegroundPid.store(pid, std::memory_order_relaxed);
}

bool Engine::NullForegroundLatchedForTests() const {
    std::lock_guard<std::mutex> tickLock(impl_->tickMu);
    return impl_->nullForeground.latched;
}

void Engine::FastPathOnceForTests() {
    std::lock_guard<std::mutex> tickLock(impl_->tickMu);
    impl_->FastPath();
}
#endif

double Engine::LastTickMicros() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->lastTickMicros;
}

}  // namespace cd
