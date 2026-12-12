// Game Optimizer - BACKGROUND GAME PAUSE, the PURE half.
//
// What the feature is: a user keeps a heavy single-player game open (PBZ.exe, Cyberpunk2077.exe)
// while playing another game in front of it. Pinning the background game to the other CCD does
// not protect the foreground frame rate when both games share ONE GPU. [M] 2026-12-02, reference
// machine: PBZ.exe capped at 5 fps in the background still took 10.4% of the RTX 5090's 3D engine
// (five ~20 ms UE5 + DLSS frames a second) and Overwatch fell from 240 to ~200 fps. Minimizing and
// then suspending PBZ.exe took its 3D share to 0.0% and its CPU to 0.0%.
//
// OPT-IN PER PROFILE (Profile::pauseInBackground, default OFF). Suspending an online or
// anti-cheat-protected game can disconnect it or trip the anti-cheat, so nothing here ever runs
// for a profile the user did not switch on.
//
// This header holds every DECISION and no Win32 call, so the unit harness drives it with no
// build-script edit: which of several same-named processes is the real game (the launcher-stub
// bug), and when a background game is paused or resumed. The Win32 half - minimize, priority,
// NtSuspendProcess, the crash journal - is suspender.h. The engine owns the state and the
// thread; see engine.h.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "util.h"

namespace cd {

// ---------------------------------------------------------------------------
// 1. WHICH PROCESS TO SUSPEND - the launcher-stub rule.
// ---------------------------------------------------------------------------
// [M] 2026-12-02: launching PBZ.exe from Steam leaves TWO processes named PBZ.exe - a 9 MB,
// 1-thread Steam stub and the 10,989 MB, 198-thread Unreal Engine game. The prototype took the
// first match, suspended the stub, and left the real game running at 100%. Picking "the first
// pid" or "the lowest pid" is therefore WRONG for this feature even though rule 1 in engine.h
// uses the lowest pid to identify the game family.

// A process is a launcher stub when it has AT MOST kStubMaxThreads threads AND a working set
// BELOW kStubMaxWorkingSetBytes. Both conditions, not either: a real game always has more than
// two threads, and a tiny-but-busy helper is not what the stub rule is about.
constexpr DWORD     kStubMaxThreads = 2;
constexpr ULONGLONG kStubMaxWorkingSetBytes = 64ull * 1024ull * 1024ull;   // 64 MB

// One live process whose name matched the profile's `game` spec, as the engine observed it.
struct PauseCandidateProc {
    DWORD pid = 0;
    ULONGLONG creationTime = 0;      // FILETIME as ULONGLONG; 0 = unreadable = NO IDENTITY
    ULONGLONG workingSetBytes = 0;   // 0 when it could not be read
    DWORD threadCount = 0;           // from the Toolhelp snapshot (cntThreads)
    bool hasWindow = false;          // owns a titled, visible-or-iconic top-level window
    bool isForeground = false;       // owns the current foreground window
    bool isSelfOrChild = false;      // this app's own pid or one of its descendants
    bool excluded = false;           // Config::IsExcluded(basename)
    bool reserved = false;           // pid 0 or pid 4
};

// Pure. True when `p` is a launcher stub by the rule above.
inline bool IsLauncherStub(const PauseCandidateProc& p) {
    return p.threadCount <= kStubMaxThreads && p.workingSetBytes < kStubMaxWorkingSetBytes;
}

// Pure. The index in `procs` of the ONE game process to use for E2, or -1 when none is safe.
// Rule 1 (foreground ownership) is deliberately not part of this selector: E2 must identify
// the game even when its process is in front so it can raise the correct process.
//
// Rules 2-4:
//   2. Drop every candidate that is reserved, isSelfOrChild, excluded, or has creationTime 0
//      (no identity means the later resume could not prove it is touching the same process).
//   3. Drop every launcher stub. If nothing is left -> -1.
//   4. Of what is left, prefer hasWindow == true; then the LARGEST workingSetBytes; then the
//      LARGEST threadCount; then the LOWEST pid, so the answer is deterministic.
inline int SelectPrimaryGameProcess(const std::vector<PauseCandidateProc>& procs) {
    int best = -1;
    for (size_t i = 0; i < procs.size(); ++i) {
        const PauseCandidateProc& p = procs[i];
        if (p.reserved || p.isSelfOrChild || p.excluded || p.creationTime == 0 ||
            IsLauncherStub(p)) {
            continue;
        }
        if (best < 0) {
            best = static_cast<int>(i);
            continue;
        }

        const PauseCandidateProc& b = procs[static_cast<size_t>(best)];
        if (p.hasWindow != b.hasWindow) {
            if (p.hasWindow) best = static_cast<int>(i);
        } else if (p.workingSetBytes != b.workingSetBytes) {
            if (p.workingSetBytes > b.workingSetBytes) best = static_cast<int>(i);
        } else if (p.threadCount != b.threadCount) {
            if (p.threadCount > b.threadCount) best = static_cast<int>(i);
        } else if (p.pid < b.pid) {
            best = static_cast<int>(i);
        }
    }
    return best;
}

// Pure. The index in `procs` of the ONE process to suspend, or -1 when nothing is safe.
// Rule 1 remains exclusive to the pause selector: a foreground candidate blocks pausing the
// entire family, while E2 uses SelectPrimaryGameProcess to choose the real game process.
inline int SelectPrimaryPauseTarget(const std::vector<PauseCandidateProc>& procs) {
    for (size_t i = 0; i < procs.size(); ++i) {
        if (procs[i].isForeground) return -1;
    }
    return SelectPrimaryGameProcess(procs);
}

// ---------------------------------------------------------------------------
// 2. WHEN TO PAUSE AND WHEN TO RESUME.
// ---------------------------------------------------------------------------
// The engine builds these views every tick from its snapshot; this function only decides.

// One ENABLED profile whose game is live this tick.
struct PauseGameView {
    std::wstring profile;            // Profile::name - the identity, compared case-insensitively
    bool pausable = false;           // pauseInBackground is on AND SelectPrimaryPauseTarget found a
                                     // target AND that exact process instance has not already
                                     // failed a pause (the engine remembers failures)
    bool pausesOthers = false;       // Profile::pauseOthers
    bool ownsForeground = false;     // the foreground pid is one of this game's matched processes
                                     // or a descendant of one
};

// One game THIS APP has suspended and not yet resumed.
struct PausedGameView {
    std::wstring profile;
    std::wstring pausedBy;           // the profile that owned the foreground when it was paused;
                                     // empty for a manual pause made with no game in front
    bool manual = false;             // paused from the tray, not by the automatic rule
    bool processAlive = true;        // the SUSPENDED process instance (pid + creation time) is live
    bool settingStillOn = true;      // its profile still exists, is enabled, and pauseInBackground
    bool pauserAllowsPause = true;   // automatic pauser still has pauseOthers enabled
    bool resumeOnFgExit = true;      // Profile::resumeOnFgExit
};

enum class PauseActionKind { Pause, Resume };

enum class ResumeReason {
    None,                  // not a resume
    Foreground,            // the user switched back to the paused game (taskbar, Alt-Tab)
    ForegroundGameExited,  // the game that caused the pause exited and nothing governed is in front
    SettingOff,            // the profile was disabled, deleted, or pause_in_background turned off
    Manual,                // tray Resume
    EnginePaused,          // the whole app was paused from the tray (IDM_PAUSE)
    Shutdown,              // the app is exiting or the session is ending
    ProcessGone            // the suspended process no longer exists; there is only a record to drop
};

// Pure. An unreadable creation time may be bypassed only from an explicit resume origin.
// EnginePaused is user-originated: Engine::SetPaused is called only by the tray Pause item
// (src/main.cpp IDM_PAUSE) and at startup from the user's saved paused state; the watcher only
// re-issues that request each tick.
inline bool ResumeMayBypassIdentity(ResumeReason reason) {
    return reason == ResumeReason::Manual || reason == ResumeReason::EnginePaused ||
           reason == ResumeReason::Shutdown;
}

// Pure. Unknown creation time is not evidence that a present process is gone.
inline bool PauseIdentityGone(DWORD pid, ULONGLONG creationTime, bool observed,
                              ULONGLONG observedCreationTime) {
    if (pid == 0 || !observed) return true;
    return creationTime != 0 && observedCreationTime != 0 &&
           creationTime != observedCreationTime;
}

struct PauseAction {
    PauseActionKind kind = PauseActionKind::Pause;
    std::wstring profile;
    std::wstring pausedBy;                    // Pause only: the profile that owns the foreground
    ResumeReason reason = ResumeReason::None; // Resume only
};

// Caller-owned state that must survive across ticks. ComputeDesired's rule for state applies:
// no statics, the watcher owns the storage. Keys are LOWERCASED profile names.
struct PauseTimers {
    // When the "another governed game is in front" condition was first seen for a profile, in
    // the caller's millisecond clock. Erased the moment the condition stops holding, so the
    // delay is CONTINUOUS holding, never an accumulated total.
    std::map<std::wstring, ULONGLONG> pendingSinceMs;
    // Profiles the user resumed BY HAND. The automatic rule does not pause them again until
    // their own game has owned the foreground after being observed not to own it since the hold
    // began - otherwise a tray Resume's own window activation would remove the hold immediately.
    std::set<std::wstring> manualHold;
    // Keys of `manualHold` that have been observed NOT owning the foreground since the hold began.
    std::set<std::wstring> manualHoldArmed;
};

// Pure. Every action to take this tick: ALL Resume actions first, then Pause actions.
// Never both a Pause and a Resume for one profile in one call. `timers` is read and updated.
//
// The rules, in order:
//   R0. enginePaused -> Resume(EnginePaused) for every paused game; clear pendingSinceMs (keep
//       manualHold and manualHoldArmed); emit NO Pause. Return.
//   R1. For each paused game P (first matching condition wins):
//       a. !processAlive                                  -> Resume(ProcessGone)
//       b. a live view with P's profile ownsForeground    -> Resume(Foreground)  - IMMEDIATE,
//          no delay, this is the taskbar-click / Alt-Tab path
//       c. !settingStillOn                                -> Resume(SettingOff)
//       c2. !manual && !pauserAllowsPause                 -> Resume(SettingOff)
//       c3. !manual && O (the live foreground owners other than P) is non-empty and ANY view in
//           O has pausesOthers == false                       -> Resume(SettingOff)
//       d. !manual && resumeOnFgExit && pausedBy is non-empty && O is empty && no live view has
//          profile == pausedBy                              -> Resume(ForegroundGameExited)
//          (P stays paused only when the governed game in front may pause others: resuming it only
//          for the automatic rule to pause it again pauseDelayMs later would be pointless churn.)
//       e. otherwise no action.
//   R2. F = all live views with ownsForeground. For each live view V that is pausable, NOT
//       currently paused, and does NOT own the foreground:
//       - if V's profile is in manualHold -> no pause (and no timer);
//       - else if F is non-empty, no view in F has V's profile, and EVERY view in F pausesOthers:
//         start the timer at nowMs if absent; when nowMs - pendingSince >= max(pauseDelayMs, 0)
//         -> Pause(V, pausedBy = the first view in F) and erase the timer. pauseDelayMs <= 0
//         pauses on the first tick.
//       - else erase V's timer (the desktop, a browser or this app's own window in front is
//         NOT another game: it never pauses anything).
//   R3. Housekeeping: erase pendingSinceMs entries for any profile that is not a live,
//       pausable, unpaused, non-foreground view after R2. A manualHold entry is armed by a live
//       view that does not own the foreground; erase the hold and its armed entry only when a
//       later live view for that profile owns the foreground.
inline std::vector<PauseAction> DecidePauseActions(const std::vector<PauseGameView>& live,
                                                   const std::vector<PausedGameView>& paused,
                                                   bool enginePaused,
                                                   ULONGLONG nowMs,
                                                   int pauseDelayMs,
                                                   PauseTimers& timers) {
    std::vector<PauseAction> actions;
    for (std::set<std::wstring>::iterator it = timers.manualHoldArmed.begin();
         it != timers.manualHoldArmed.end();) {
        if (timers.manualHold.count(*it) == 0) {
            it = timers.manualHoldArmed.erase(it);
        } else {
            ++it;
        }
    }
    if (enginePaused) {
        timers.pendingSinceMs.clear();
        for (size_t i = 0; i < paused.size(); ++i) {
            PauseAction action;
            action.kind = PauseActionKind::Resume;
            action.profile = paused[i].profile;
            action.reason = ResumeReason::EnginePaused;
            actions.push_back(action);
        }
        return actions;
    }

    const auto sameProfile = [](const std::wstring& a, const std::wstring& b) {
        return IEquals(a, b);
    };
    const auto profileKey = [](const std::wstring& profile) {
        return ToLower(profile);
    };

    std::set<std::wstring> pausedProfiles;
    std::set<std::wstring> resumedProfiles;
    for (size_t i = 0; i < paused.size(); ++i) {
        pausedProfiles.insert(profileKey(paused[i].profile));

        ResumeReason reason = ResumeReason::None;
        if (!paused[i].processAlive) {
            reason = ResumeReason::ProcessGone;
        } else {
            bool ownsForeground = false;
            for (size_t j = 0; j < live.size(); ++j) {
                if (sameProfile(live[j].profile, paused[i].profile) && live[j].ownsForeground) {
                    ownsForeground = true;
                    break;
                }
            }
            if (ownsForeground) {
                reason = ResumeReason::Foreground;
            } else if (!paused[i].settingStillOn) {
                reason = ResumeReason::SettingOff;
            } else if (!paused[i].manual && !paused[i].pauserAllowsPause) {
                reason = ResumeReason::SettingOff;
            } else if (!paused[i].manual) {
                bool otherForeground = false;
                bool anyOtherDisallowsPause = false;
                for (size_t j = 0; j < live.size(); ++j) {
                    if (live[j].ownsForeground &&
                        !sameProfile(live[j].profile, paused[i].profile)) {
                        otherForeground = true;
                        if (!live[j].pausesOthers) anyOtherDisallowsPause = true;
                    }
                }

                if (otherForeground && anyOtherDisallowsPause) {
                    reason = ResumeReason::SettingOff;
                } else if (!otherForeground && paused[i].resumeOnFgExit &&
                           !paused[i].pausedBy.empty()) {
                    bool pausedByLive = false;
                    for (size_t j = 0; j < live.size(); ++j) {
                        if (sameProfile(live[j].profile, paused[i].pausedBy)) {
                            pausedByLive = true;
                            break;
                        }
                    }
                    if (!pausedByLive) {
                        reason = ResumeReason::ForegroundGameExited;
                    }
                }
            }
        }

        if (reason != ResumeReason::None) {
            PauseAction action;
            action.kind = PauseActionKind::Resume;
            action.profile = paused[i].profile;
            action.reason = reason;
            actions.push_back(action);
            resumedProfiles.insert(profileKey(paused[i].profile));
        }
    }

    const PauseGameView* firstForeground = nullptr;
    bool allForegroundPauseOthers = true;
    for (size_t i = 0; i < live.size(); ++i) {
        if (live[i].ownsForeground) {
            if (firstForeground == nullptr) firstForeground = &live[i];
            if (!live[i].pausesOthers) allForegroundPauseOthers = false;
        }
    }

    std::set<std::wstring> timerKeysToKeep;
    const int delay = pauseDelayMs < 0 ? 0 : pauseDelayMs;
    for (size_t i = 0; i < live.size(); ++i) {
        const PauseGameView& view = live[i];
        const std::wstring key = profileKey(view.profile);
        if (!view.pausable || view.ownsForeground || pausedProfiles.count(key) != 0 ||
            resumedProfiles.count(key) != 0) {
            timers.pendingSinceMs.erase(key);
            continue;
        }
        if (timers.manualHold.count(key) != 0) {
            timers.pendingSinceMs.erase(key);
            continue;
        }
        bool foregroundOwnsProfile = false;
        for (size_t j = 0; j < live.size(); ++j) {
            if (live[j].ownsForeground && sameProfile(live[j].profile, view.profile)) {
                foregroundOwnsProfile = true;
                break;
            }
        }
        if (firstForeground == nullptr || foregroundOwnsProfile || !allForegroundPauseOthers) {
            timers.pendingSinceMs.erase(key);
            continue;
        }

        std::map<std::wstring, ULONGLONG>::iterator pending = timers.pendingSinceMs.find(key);
        if (pending == timers.pendingSinceMs.end()) {
            pending = timers.pendingSinceMs.insert(std::make_pair(key, nowMs)).first;
        }
        if (nowMs - pending->second >= static_cast<ULONGLONG>(delay)) {
            PauseAction action;
            action.kind = PauseActionKind::Pause;
            action.profile = view.profile;
            action.pausedBy = firstForeground->profile;
            actions.push_back(action);
            timers.pendingSinceMs.erase(key);
        } else {
            timerKeysToKeep.insert(key);
        }
    }

    for (std::map<std::wstring, ULONGLONG>::iterator it = timers.pendingSinceMs.begin();
         it != timers.pendingSinceMs.end();) {
        if (timerKeysToKeep.count(it->first) == 0) {
            it = timers.pendingSinceMs.erase(it);
        } else {
            ++it;
        }
    }

    for (size_t i = 0; i < live.size(); ++i) {
        const std::wstring key = profileKey(live[i].profile);
        if (timers.manualHold.count(key) == 0) continue;
        if (!live[i].ownsForeground) {
            timers.manualHoldArmed.insert(key);
        } else if (timers.manualHoldArmed.count(key) != 0) {
            timers.manualHoldArmed.erase(key);
            timers.manualHold.erase(key);
        }
    }
    return actions;
}

// Pure. Whether a resume for this reason also restores the windows this app minimized.
// True ONLY for Foreground and Manual: the user is switching to the game. Every other reason
// resumes it where it is, minimized on the taskbar - popping a game window over whatever the
// user is doing (another game, at shutdown, after a crash) is never wanted.
inline bool ResumeRestoresWindow(ResumeReason r) {
    return r == ResumeReason::Foreground || r == ResumeReason::Manual;
}

// Pure. The words a log line uses. Non-empty for every enumerator; distinct for every one.
inline const wchar_t* ResumeReasonText(ResumeReason r) {
    switch (r) {
        case ResumeReason::None: return L"None";
        case ResumeReason::Foreground: return L"Foreground";
        case ResumeReason::ForegroundGameExited: return L"ForegroundGameExited";
        case ResumeReason::SettingOff: return L"SettingOff";
        case ResumeReason::Manual: return L"Manual";
        case ResumeReason::EnginePaused: return L"EnginePaused";
        case ResumeReason::Shutdown: return L"Shutdown";
        case ResumeReason::ProcessGone: return L"ProcessGone";
    }
    return L"Unknown";
}

// ---------------------------------------------------------------------------
// 3. WHAT THE TOOLTIP SAYS ABOUT IT.
// ---------------------------------------------------------------------------
// Pure. The suffix BuildTooltip appends while games are paused, built from the paused games'
// executable basenames with any trailing ".exe" removed (case-insensitive):
//   none                 -> L""
//   one   {"PBZ.exe"}    -> L" (PBZ paused)"
//   two or more          -> L" (2 games paused)"   (the count, never a list)
inline std::wstring PausedTooltipSuffix(const std::vector<std::wstring>& pausedExeNames) {
    if (pausedExeNames.empty()) return std::wstring();
    if (pausedExeNames.size() >= 2) {
        return L" (" + std::to_wstring(pausedExeNames.size()) + L" games paused)";
    }
    std::wstring name = pausedExeNames[0];
    if (name.size() >= 4 && IEquals(name.substr(name.size() - 4), L".exe")) {
        name.erase(name.size() - 4);
    }
    return L" (" + name + L" paused)";
}

}  // namespace cd
