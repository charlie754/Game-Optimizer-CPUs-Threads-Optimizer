// Game Optimizer - pure text and row predicates for background game pause.
#pragma once

#include <string>

#include "engine.h"
#include "lang.h"
#include "suspender.h"

namespace cd {

inline const wchar_t* TrayAppPauseText(bool appPaused) {
    return appPaused ? L(TrayResume) : L(TrayPause);
}

// A game in front is never offered for pausing, even when the engine reports a target for
// it: inFront is checked before pid (Council round 18i, 2026-12-10).
inline std::wstring TrayPauseRowText(const PausableGameInfo& g) {
    if (g.paused) return F(BgPauseResumeGame, g.exeName);
    if (g.inFront) return F(BgPausePauseGameSwitch, g.exeName);
    if (g.pid != 0) return F(BgPausePauseGameMinSuspend, g.exeName);
    return F(BgPausePauseGameNoProcess, g.exeName);
}

inline bool TrayPauseRowEnabled(const PausableGameInfo& g) {
    return g.paused || (g.pid != 0 && !g.inFront);
}

inline std::wstring TrayNoticeRowText(const std::wstring& notice) {
    if (notice.size() <= 120) return notice;
    return notice.substr(0, 117) + L"...";
}

inline std::wstring BuildPauseNotice(const std::wstring& exeName, SuspendResult result,
                                     DWORD lastError = 0) {
    if (result == SuspendResult::AccessDenied) {
        return F(BgPauseCannotPauseAccessDenied, exeName);
    }
    if (result == SuspendResult::JournalFailed) {
        return F(BgPauseDidNotPauseJournalFailed, exeName);
    }
    if (result == SuspendResult::MinimizeFailed) {
        return F(BgPauseDidNotPauseMinimizeFailed, exeName);
    }
    if (result == SuspendResult::OpenFailed) {
        return F(BgPauseCouldNotPauseOpenFailed, exeName) +
               std::to_wstring(lastError) + L".";
    }
    return F(BgPauseCouldNotPauseGeneric, exeName) + L": " + SuspendResultName(result) + L".";
}

inline std::wstring BuildResumeFailureNotice(const std::wstring& exeName,
                                             SuspendResult result) {
    return F(BgPauseCouldNotResumeGeneric, exeName, SuspendResultName(result)) +
           L": retry from the tray or end the game.";
}

inline const wchar_t* BgPauseCheckboxText() {
    return L(BgPauseCheckbox);
}

// The two "On hold" readings say what is KEPT, because that is what the user is wondering
// about while the game is behind (founder review V12, 2026-12-06). Engine facts they rest on:
// rule 4 admits a new auto-pin qualifier only while the game owns the foreground, and names it
// has admitted stay sticky until the game exits (engine.cpp ComputeDesired, the auto-pin
// block); a pause removes no CPU set (engine.cpp ExecutePause).
// TWO LINES, WITH A REAL EXE NAME (Council round 1, 2026-12-06): the status line is Dp(34) tall
// = two lines of Font::UiSmall, and at the narrowest column a line holds about 64 characters
// (the [M] derivation above FormatExtremeStatus in settings.cpp). Test BE3b holds both texts to
// 116 characters with a 30-character exe name: 128 less a word-wrap allowance.
inline std::wstring AutoPinOnHoldText(const std::wstring& game) {
    return F(BgPauseAutoPinOnHoldNotFront, game) +
           L" Tagged ones stay put.";
}

inline std::wstring AutoPinGamePausedText(const std::wstring& game) {
    return F(BgPauseAutoPinGamePaused, game) +
           L" Its CPU sets and AUTO apps are kept.";
}

inline bool ProfileGamePausedByOptimizer(const EngineStatus& s,
                                         const std::wstring& profileName) {
    for (const PausableGameInfo& game : s.pausableGames) {
        if (game.paused && IEquals(game.profile, profileName)) return true;
    }
    return false;
}

// The governing profile's pill: PAUSED while Game Optimizer has the game suspended, else NOW.
// NO "ON HOLD" STATE (Council round 1, 2026-12-06): a profile governs whether or not its game
// is in front - the foreground only picks between running profiles (engine.cpp rule 1) and
// gates new auto-pin admissions (rule 4) - and Settings itself is in front whenever the user
// reads this pill. The auto-pin status line says "On hold", because for rule 4 it is true.
inline const wchar_t* GoverningPillText(bool gamePaused) {
    return gamePaused ? L(BgPauseGoverningPillPaused) : L(BgPauseGoverningPillNow);
}

inline const wchar_t* BgPauseWarningText() {
    return L(BgPauseWarningTextId);
}

inline const wchar_t* PauseOthersCheckboxText() {
    return L(BgPausePauseOthersCheckbox);
}

inline const wchar_t* SuspendedColumnText(bool pausedByUs, const ThreadSuspendState& s) {
    if (pausedByUs) return L(BgPauseSuspendedYesUs);
    if (!s.ok) return L(BgPauseSuspendedUnknown);
    if (s.ok && s.threads > 0 && s.suspendedThreads * 2 > s.threads)
        return L(BgPauseSuspendedYesExternal);
    return L(BgPauseSuspendedNo);
}

}  // namespace cd
