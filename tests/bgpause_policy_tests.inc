// Game Optimizer - unit tests for bgpause_policy.h, the new config keys and GlobMatchI.
// Included by tests\test_main.cpp just before main(); uses its CHECK / CHECK_EQ helpers.
// Task T1a fills this file. Expectations come from the HEADER COMMENTS (bgpause_policy.h,
// config.h, util.h), never from the implementation - see the note at the top of test_main.cpp.

#include "bgpause_policy.h"
#include "engine.h"

void Test_BP12_ResumeMayBypassIdentityOrigins();
void Test_BP13_PauseIdentityGoneTriState();
void Test_BP15_ForegroundOwnersAreOrderIndependent();
void Test_T9_BgPausePolicy();
#include "ui.h"

static cd::PauseCandidateProc BpCandidate(DWORD pid, ULONGLONG workingSet,
                                           DWORD threads, bool hasWindow) {
    cd::PauseCandidateProc p;
    p.pid = pid;
    p.creationTime = 1;
    p.workingSetBytes = workingSet;
    p.threadCount = threads;
    p.hasWindow = hasWindow;
    return p;
}

static cd::PauseGameView BpLive(const wchar_t* profile, bool pausable, bool foreground,
                                bool pausesOthers = true) {
    cd::PauseGameView v;
    v.profile = profile;
    v.pausable = pausable;
    v.pausesOthers = pausesOthers;
    v.ownsForeground = foreground;
    return v;
}

static cd::PausedGameView BpPaused(const wchar_t* profile, const wchar_t* pausedBy,
                                   bool manual, bool alive, bool settingOn, bool resumeOnExit,
                                   bool pauserAllowsPause = true) {
    cd::PausedGameView v;
    v.profile = profile;
    v.pausedBy = pausedBy;
    v.manual = manual;
    v.processAlive = alive;
    v.settingStillOn = settingOn;
    v.pauserAllowsPause = pauserAllowsPause;
    v.resumeOnFgExit = resumeOnExit;
    return v;
}

static int BpCountToken(const std::wstring& text, const std::wstring& token) {
    int count = 0;
    size_t at = 0;
    while ((at = text.find(token, at)) != std::wstring::npos) {
        ++count;
        at += token.size();
    }
    return count;
}

static void BpCheckResume(const std::vector<cd::PauseAction>& actions, size_t index,
                          const wchar_t* profile, cd::ResumeReason reason) {
    CHECK(index < actions.size());
    if (index >= actions.size()) return;
    CHECK_EQ((int)actions[index].kind, (int)cd::PauseActionKind::Resume);
    CHECK_EQ(actions[index].profile, std::wstring(profile));
    CHECK_EQ((int)actions[index].reason, (int)reason);
}

static void BpCheckPause(const std::vector<cd::PauseAction>& actions, size_t index,
                         const wchar_t* profile, const wchar_t* pausedBy) {
    CHECK(index < actions.size());
    if (index >= actions.size()) return;
    CHECK_EQ((int)actions[index].kind, (int)cd::PauseActionKind::Pause);
    CHECK_EQ(actions[index].profile, std::wstring(profile));
    CHECK_EQ(actions[index].pausedBy, std::wstring(pausedBy));
}

void RunBgPausePolicyTests() {
    Case("BP1 launcher stub rule");
    CHECK(cd::IsLauncherStub(BpCandidate(1, 63ull * 1024ull * 1024ull, 2, false)));
    CHECK(!cd::IsLauncherStub(BpCandidate(2, 9ull * 1024ull * 1024ull, 3, false)));
    CHECK(!cd::IsLauncherStub(BpCandidate(3, 64ull * 1024ull * 1024ull, 1, false)));

    Case("BP2 primary pause target safety and measured selection");
    const cd::PauseCandidateProc stub = BpCandidate(21788, 9ull * 1024ull * 1024ull, 1, false);
    const cd::PauseCandidateProc game = BpCandidate(27360, 10989ull * 1024ull * 1024ull, 198, true);
    CHECK_EQ(cd::SelectPrimaryPauseTarget(std::vector<cd::PauseCandidateProc>{stub, game}), 1);
    CHECK_EQ(cd::SelectPrimaryPauseTarget(std::vector<cd::PauseCandidateProc>{game, stub}), 0);
    CHECK_EQ(cd::SelectPrimaryPauseTarget(std::vector<cd::PauseCandidateProc>()), -1);

    std::vector<cd::PauseCandidateProc> candidates;
    candidates.push_back(BpCandidate(10, 100, 10, false));
    candidates.back().isForeground = true;
    CHECK_EQ(cd::SelectPrimaryPauseTarget(candidates), -1);
    candidates.clear();
    candidates.push_back(BpCandidate(11, 100, 1, false));
    CHECK_EQ(cd::SelectPrimaryPauseTarget(candidates), -1);
    candidates.clear();
    candidates.push_back(BpCandidate(12, 100, 10, false));
    candidates.back().reserved = true;
    candidates.push_back(BpCandidate(13, 200, 10, false));
    candidates.back().isSelfOrChild = true;
    candidates.push_back(BpCandidate(14, 300, 10, false));
    candidates.back().excluded = true;
    candidates.push_back(BpCandidate(15, 400, 10, false));
    candidates.back().creationTime = 0;
    candidates.push_back(BpCandidate(16, 500, 10, false));
    CHECK_EQ(cd::SelectPrimaryPauseTarget(candidates), 4);

    candidates.clear();
    candidates.push_back(BpCandidate(20, 999, 999, false));
    candidates.push_back(BpCandidate(21, 1, 10, true));
    CHECK_EQ(cd::SelectPrimaryPauseTarget(candidates), 1);
    candidates.clear();
    candidates.push_back(BpCandidate(22, 100, 10, false));
    candidates.push_back(BpCandidate(23, 200, 10, false));
    CHECK_EQ(cd::SelectPrimaryPauseTarget(candidates), 1);
    candidates.clear();
    candidates.push_back(BpCandidate(24, 100, 10, false));
    candidates.push_back(BpCandidate(25, 100, 11, false));
    CHECK_EQ(cd::SelectPrimaryPauseTarget(candidates), 1);
    candidates.clear();
    candidates.push_back(BpCandidate(27, 100, 10, false));
    candidates.push_back(BpCandidate(26, 100, 10, false));
    CHECK_EQ(cd::SelectPrimaryPauseTarget(candidates), 1);

    Case("BP3 pause delay, resume ordering, and profile identity");
    std::vector<cd::PauseGameView> live;
    live.push_back(BpLive(L"Foreground", false, true));
    live.push_back(BpLive(L"Background", true, false));
    cd::PauseTimers timers;
    std::vector<cd::PauseAction> actions =
        cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 0, 1500, timers);
    CHECK_EQ((int)actions.size(), 0);
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 1499, 1500,
                                     timers);
    CHECK_EQ((int)actions.size(), 0);
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 1500, 1500,
                                     timers);
    CHECK_EQ((int)actions.size(), 1);
    BpCheckPause(actions, 0, L"Background", L"Foreground");

    timers = cd::PauseTimers();
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 0, 1500, timers);
    live[0].ownsForeground = false;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 1000, 1500,
                                     timers);
    CHECK_EQ((int)actions.size(), 0);
    CHECK(timers.pendingSinceMs.empty());
    live[0].ownsForeground = true;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 1200, 1500,
                                     timers);
    CHECK_EQ((int)actions.size(), 0);
    CHECK_EQ(timers.pendingSinceMs[L"background"], 1200ull);
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 2699, 1500,
                                     timers);
    CHECK_EQ((int)actions.size(), 0);
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 2700, 1500,
                                     timers);
    CHECK_EQ((int)actions.size(), 1);

    live.clear();
    live.push_back(BpLive(L"Paused", false, true));
    actions = cd::DecidePauseActions(live,
                                     std::vector<cd::PausedGameView>{
                                         BpPaused(L"Paused", L"Other", false, true, true, true)},
                                     false, 0, 1500, timers);
    BpCheckResume(actions, 0, L"Paused", cd::ResumeReason::Foreground);
    actions = cd::DecidePauseActions(std::vector<cd::PauseGameView>(),
                                     std::vector<cd::PausedGameView>{
                                         BpPaused(L"Gone", L"Other", false, false, true, true)},
                                     false, 0, 1500, timers);
    BpCheckResume(actions, 0, L"Gone", cd::ResumeReason::ProcessGone);
    actions = cd::DecidePauseActions(std::vector<cd::PauseGameView>(),
                                     std::vector<cd::PausedGameView>{
                                         BpPaused(L"Off", L"Other", false, true, false, true)},
                                     false, 0, 1500, timers);
    BpCheckResume(actions, 0, L"Off", cd::ResumeReason::SettingOff);

    live.clear();
    live.push_back(BpLive(L"Target", true, false));
    actions = cd::DecidePauseActions(
        live, std::vector<cd::PausedGameView>{BpPaused(L"Paused", L"Exited", false, true, true, true)},
        false, 0, 1500, timers);
    CHECK_EQ((int)actions.size(), 1);
    BpCheckResume(actions, 0, L"Paused", cd::ResumeReason::ForegroundGameExited);
    live[0].profile = L"Exited";
    actions = cd::DecidePauseActions(
        live, std::vector<cd::PausedGameView>{BpPaused(L"Paused", L"Exited", false, true, true, true)},
        false, 0, 1500, timers);
    CHECK_EQ((int)actions.size(), 0);
    live.clear();
    live.push_back(BpLive(L"Other", false, true));
    actions = cd::DecidePauseActions(
        live, std::vector<cd::PausedGameView>{BpPaused(L"Paused", L"Exited", true, true, true, true)},
        false, 0, 1500, timers);
    CHECK_EQ((int)actions.size(), 0);
    actions = cd::DecidePauseActions(
        live, std::vector<cd::PausedGameView>{BpPaused(L"Paused", L"Exited", false, true, true, false)},
        false, 0, 1500, timers);
    CHECK_EQ((int)actions.size(), 0);

    Case("BP7 manual hold requires an observed foreground exit");
    live.clear();
    live.push_back(BpLive(L"Held", true, true));
    live.push_back(BpLive(L"Other", false, false));
    timers = cd::PauseTimers();
    timers.manualHold.insert(L"held");
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 0, 0, timers);
    CHECK_EQ((int)actions.size(), 0);
    CHECK(timers.manualHold.count(L"held") != 0);
    CHECK(timers.manualHoldArmed.empty());

    live[0].ownsForeground = false;
    live[1].ownsForeground = true;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 1, 0, timers);
    CHECK_EQ((int)actions.size(), 0);
    CHECK(timers.manualHold.count(L"held") != 0);
    CHECK(timers.manualHoldArmed.count(L"held") != 0);
    CHECK(timers.pendingSinceMs.empty());
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 2, 0, timers);
    CHECK_EQ((int)actions.size(), 0);
    CHECK(timers.manualHold.count(L"held") != 0);
    CHECK(timers.manualHoldArmed.count(L"held") != 0);

    live[0].ownsForeground = true;
    live[1].ownsForeground = false;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 3, 0, timers);
    CHECK_EQ((int)actions.size(), 0);
    CHECK(timers.manualHold.empty());
    CHECK(timers.manualHoldArmed.empty());

    live[0].ownsForeground = false;
    live[1].ownsForeground = true;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 4, 0, timers);
    CHECK_EQ((int)actions.size(), 1);
    BpCheckPause(actions, 0, L"Held", L"Other");

    timers.manualHoldArmed.insert(L"stale");
    actions = cd::DecidePauseActions(std::vector<cd::PauseGameView>(),
                                     std::vector<cd::PausedGameView>(), false, 5, 0, timers);
    CHECK_EQ((int)actions.size(), 0);
    CHECK(timers.manualHoldArmed.empty());

    timers.pendingSinceMs[L"held"] = 5;
    timers.manualHold.insert(L"held");
    timers.manualHoldArmed.insert(L"held");
    actions = cd::DecidePauseActions(live,
                                     std::vector<cd::PausedGameView>{
                                         BpPaused(L"Old", L"", false, true, true, true)},
                                     true, 3, 1500, timers);
    CHECK_EQ((int)actions.size(), 1);
    BpCheckResume(actions, 0, L"Old", cd::ResumeReason::EnginePaused);
    CHECK(timers.pendingSinceMs.empty());
    CHECK(timers.manualHold.count(L"held") != 0);
    CHECK(timers.manualHoldArmed.count(L"held") != 0);

    live.clear();
    live.push_back(BpLive(L"Other", false, true));
    live.push_back(BpLive(L"WillPause", true, false));
    actions = cd::DecidePauseActions(
        live, std::vector<cd::PausedGameView>{BpPaused(L"WillResume", L"", false, false, true, true)},
        false, 0, 0, timers);
    CHECK_EQ((int)actions.size(), 2);
    BpCheckResume(actions, 0, L"WillResume", cd::ResumeReason::ProcessGone);
    BpCheckPause(actions, 1, L"WillPause", L"Other");
    CHECK_NE(actions[0].profile, actions[1].profile);

    live.clear();
    live.push_back(BpLive(L"FORE", false, true));
    live.push_back(BpLive(L"target", true, false));
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 10, -5, timers);
    CHECK_EQ((int)actions.size(), 1);
    BpCheckPause(actions, 0, L"target", L"FORE");
    live.push_back(BpLive(L"NotPausable", false, false));
    live[1].ownsForeground = true;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 11, 0, timers);
    CHECK_EQ((int)actions.size(), 0);

    Case("BP4 resume labels and tooltip");
    const cd::ResumeReason reasons[] = {
        cd::ResumeReason::None, cd::ResumeReason::Foreground,
        cd::ResumeReason::ForegroundGameExited, cd::ResumeReason::SettingOff,
        cd::ResumeReason::Manual, cd::ResumeReason::EnginePaused,
        cd::ResumeReason::Shutdown, cd::ResumeReason::ProcessGone};
    for (size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); ++i) {
        CHECK(std::wstring(cd::ResumeReasonText(reasons[i])).size() != 0);
        CHECK_EQ(cd::ResumeRestoresWindow(reasons[i]),
                 reasons[i] == cd::ResumeReason::Foreground || reasons[i] == cd::ResumeReason::Manual);
        for (size_t j = i + 1; j < sizeof(reasons) / sizeof(reasons[0]); ++j) {
            CHECK_NE(std::wstring(cd::ResumeReasonText(reasons[i])),
                     std::wstring(cd::ResumeReasonText(reasons[j])));
        }
    }
    CHECK_EQ(cd::PausedTooltipSuffix(std::vector<std::wstring>()), std::wstring());
    CHECK_EQ(cd::PausedTooltipSuffix(std::vector<std::wstring>{L"PBZ.exe"}),
             std::wstring(L" (PBZ paused)"));
    CHECK_EQ(cd::PausedTooltipSuffix(std::vector<std::wstring>{L"Game.EXE"}),
             std::wstring(L" (Game paused)"));
    CHECK_EQ(cd::PausedTooltipSuffix(std::vector<std::wstring>{L"tool"}),
             std::wstring(L" (tool paused)"));
    CHECK_EQ(cd::PausedTooltipSuffix(std::vector<std::wstring>{L"a", L"b"}),
             std::wstring(L" (2 games paused)"));

    Case("BP5 case-insensitive glob matching");
    CHECK(cd::GlobMatchI(L"NVIDIA Broadcast*.exe", L"nvidia broadcast 1.exe"));
    CHECK(!cd::GlobMatchI(L"NVIDIA Broadcast*.exe", L"NVIDIA Broadcaster.dll"));
    CHECK(cd::GlobMatchI(L"a?c", L"AbC"));
    CHECK(!cd::GlobMatchI(L"a?c", L"ac"));
    CHECK(cd::GlobMatchI(L"a*b", L"ab"));
    CHECK(cd::GlobMatchI(L"*abc", L"xxABC"));
    CHECK(cd::GlobMatchI(L"abc*", L"ABCxx"));
    CHECK(cd::GlobMatchI(L"a**b", L"aZZb"));
    CHECK(cd::GlobMatchI(L"", L""));
    CHECK(!cd::GlobMatchI(L"", L"x"));
    CHECK(cd::GlobMatchI(L"***", L""));
    CHECK(!cd::GlobMatchI(L"*a", L"bbb"));
    CHECK(!cd::GlobMatchI(L"a", L"ab"));
    CHECK(!cd::GlobMatchI(L"*a*a*a*a*b", std::wstring(40, L'a')));

    Case("BP6 background pause config keys");
    cd::Config config;
    config.pauseDelayMs = 4321;
    config.pauseMinimizeWaitMs = 876;
    cd::Profile profile;
    profile.name = L"PauseProfile";
    profile.pauseInBackground = true;
    profile.pauseMinimize = false;
    profile.pauseLowerPriority = false;
    profile.resumeOnFgExit = false;
    profile.pauseOthers = true;
    config.profiles.push_back(profile);
    const std::wstring serialized = cd::SerializeConfig(config);
    CHECK_EQ(BpCountToken(serialized, L"pause_delay_ms="), 1);
    CHECK_EQ(BpCountToken(serialized, L"pause_minimize_wait_ms="), 1);
    CHECK_EQ(BpCountToken(serialized, L"pause_in_background="), 1);
    CHECK_EQ(BpCountToken(serialized, L"pause_other_games="), 1);
    CHECK_EQ(BpCountToken(serialized, L"pause_minimize="), 1);
    CHECK_EQ(BpCountToken(serialized, L"pause_lower_priority="), 1);
    CHECK_EQ(BpCountToken(serialized, L"resume_on_fg_exit="), 1);
    cd::Config parsed;
    std::wstring error;
    CHECK(cd::ParseConfig(serialized, parsed, &error));
    CHECK(error.empty());
    CHECK_EQ(parsed.pauseDelayMs, 4321);
    CHECK_EQ(parsed.pauseMinimizeWaitMs, 876);
    CHECK_EQ(BpCountToken(serialized, L"dpc_warn_threshold_pct="), 1);
    CHECK_EQ(parsed.dpcWarnThresholdPct, 15);
    CHECK_EQ((int)parsed.profiles.size(), 1);
    CHECK(parsed.profiles[0].pauseInBackground);
    CHECK(parsed.profiles[0].pauseOthers);
    CHECK(!parsed.profiles[0].pauseMinimize);
    CHECK(!parsed.profiles[0].pauseLowerPriority);
    CHECK(!parsed.profiles[0].resumeOnFgExit);
    CHECK(parsed.unknown.empty());

    cd::Config defaults;
    CHECK(cd::ParseConfig(L"[general]\nversion=1\n[profile:Defaults]\nextreme_mode=0\n",
                          defaults, &error));
    CHECK_EQ(defaults.pauseDelayMs, 1500);
    CHECK_EQ(defaults.pauseMinimizeWaitMs, 150);
    CHECK_EQ(defaults.dpcWarnThresholdPct, 15);
    CHECK(!defaults.profiles[0].pauseInBackground);
    CHECK(!defaults.profiles[0].pauseOthers);
    CHECK(defaults.profiles[0].pauseMinimize);
    CHECK(defaults.profiles[0].pauseLowerPriority);
    CHECK(defaults.profiles[0].resumeOnFgExit);
    CHECK(defaults.unknown.empty());

    defaults.dpcWarnThresholdPct = 42;
    const std::wstring dpcSerialized = cd::SerializeConfig(defaults);
    cd::Config dpcParsed;
    CHECK(cd::ParseConfig(dpcSerialized, dpcParsed, &error));
    CHECK_EQ(dpcParsed.dpcWarnThresholdPct, 42);
    defaults.dpcWarnThresholdPct = 1;
    std::vector<std::wstring> dpcRepairs = cd::ValidateAndRepair(defaults, cd::Topology());
    CHECK_EQ(defaults.dpcWarnThresholdPct, 5);
    CHECK(!dpcRepairs.empty());
    defaults.dpcWarnThresholdPct = 100;
    dpcRepairs = cd::ValidateAndRepair(defaults, cd::Topology());
    CHECK_EQ(defaults.dpcWarnThresholdPct, 95);
    CHECK(!dpcRepairs.empty());

    Case("BP8 tray pause command boundaries");
    CHECK(cd::IsTrayPauseCommand(cd::IDM_BGPAUSE_FIRST));
    CHECK(cd::IsTrayPauseCommand(cd::IDM_BGPAUSE_LAST));
    CHECK(!cd::IsTrayPauseCommand(cd::IDM_BGPAUSE_FIRST - 1));
    CHECK(!cd::IsTrayPauseCommand(cd::IDM_BGPAUSE_LAST + 1));

    defaults.profiles.clear();
    defaults.exclusions.push_back(L"safe.exe");
    defaults.pauseDelayMs = -5;
    defaults.pauseMinimizeWaitMs = 5000;
    std::vector<std::wstring> repairs = cd::ValidateAndRepair(defaults, cd::Topology());
    CHECK_EQ(defaults.pauseDelayMs, 0);
    CHECK_EQ(defaults.pauseMinimizeWaitMs, 2000);
    CHECK_EQ((int)repairs.size(), 2);
    CHECK(repairs[0].find(L"-5") != std::wstring::npos);
    CHECK(repairs[1].find(L"5000") != std::wstring::npos);

    defaults.pauseDelayMs = 999999;
    repairs = cd::ValidateAndRepair(defaults, cd::Topology());
    CHECK_EQ(defaults.pauseDelayMs, 60000);
    CHECK(!repairs.empty());
    CHECK(repairs[0].find(L"60000") != std::wstring::npos);

    Case("BP9 E2 selects the real game over a lower-pid launcher stub");
    const cd::PauseCandidateProc lowPidStub =
        BpCandidate(100, 9ull * 1024ull * 1024ull, 1, false);
    const cd::PauseCandidateProc realGame =
        BpCandidate(200, 512ull * 1024ull * 1024ull, 8, true);
    const std::vector<cd::PauseCandidateProc> e2Candidates{lowPidStub, realGame};
    CHECK_EQ(cd::SelectPrimaryGameProcess(e2Candidates), 1);
    CHECK_EQ(cd::SelectPrimaryPauseTarget(e2Candidates), 1);

    cd::PauseCandidateProc foregroundGame =
        BpCandidate(200, 512ull * 1024ull * 1024ull, 8, true);
    foregroundGame.isForeground = true;
    CHECK_EQ(cd::SelectPrimaryGameProcess(std::vector<cd::PauseCandidateProc>{
                  lowPidStub, foregroundGame}), 1);
    CHECK_EQ(cd::SelectPrimaryPauseTarget(std::vector<cd::PauseCandidateProc>{
                  lowPidStub, foregroundGame}), -1);

    Case("BP10 pause identity liveness distinguishes gone and recycled pids");
    CHECK(!cd::PauseIdentityGone(101, 11, true, 11));
    CHECK(cd::PauseIdentityGone(101, 11, false, 0));
    CHECK(cd::PauseIdentityGone(101, 11, true, 12));

    Case("BP11 resume identity bypass is limited to explicit origins");
    CHECK(cd::ResumeMayBypassIdentity(cd::ResumeReason::Manual));
    CHECK(cd::ResumeMayBypassIdentity(cd::ResumeReason::Shutdown));
    CHECK(!cd::ResumeMayBypassIdentity(cd::ResumeReason::Foreground));
    CHECK(!cd::ResumeMayBypassIdentity(cd::ResumeReason::ProcessGone));
    Test_BP12_ResumeMayBypassIdentityOrigins();
    Test_BP13_PauseIdentityGoneTriState();
    Test_T9_BgPausePolicy();
    Test_BP15_ForegroundOwnersAreOrderIndependent();
}

void Test_BP12_ResumeMayBypassIdentityOrigins() {
    Case("BP12 resume identity bypass allows only Manual, EnginePaused, and Shutdown");
    const cd::ResumeReason allowed[] = {
        cd::ResumeReason::Manual, cd::ResumeReason::EnginePaused, cd::ResumeReason::Shutdown};
    for (size_t i = 0; i < _countof(allowed); ++i) {
        CHECK(cd::ResumeMayBypassIdentity(allowed[i]));
    }
    const cd::ResumeReason denied[] = {
        cd::ResumeReason::None, cd::ResumeReason::Foreground,
        cd::ResumeReason::ForegroundGameExited, cd::ResumeReason::SettingOff,
        cd::ResumeReason::ProcessGone};
    for (size_t i = 0; i < _countof(denied); ++i) {
        CHECK(!cd::ResumeMayBypassIdentity(denied[i]));
    }
}

void Test_BP13_PauseIdentityGoneTriState() {
    Case("BP13 pause identity liveness treats unknown creation time as present");
    CHECK(cd::PauseIdentityGone(101, 11, false, 0));
    CHECK(cd::PauseIdentityGone(0, 11, true, 11));
    CHECK(!cd::PauseIdentityGone(101, 11, true, 11));
    CHECK(!cd::PauseIdentityGone(101, 11, true, 0));
    CHECK(!cd::PauseIdentityGone(101, 0, true, 11));
    CHECK(cd::PauseIdentityGone(101, 11, true, 12));
}

void Test_T9_BgPausePolicy() {
    Case("T9 R2 requires the foreground profile's pause-other-games box");
    cd::PauseGameView front = BpLive(L"Front", false, true, false);
    const cd::PauseGameView background = BpLive(L"Background", true, false);
    std::vector<cd::PauseGameView> live{front, background};
    cd::PauseTimers timers;
    std::vector<cd::PauseAction> actions =
        cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 0, 100, timers);
    CHECK(actions.empty());
    CHECK(timers.pendingSinceMs.empty());
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 100, 100,
                                     timers);
    CHECK(actions.empty());
    CHECK(timers.pendingSinceMs.empty());
    live[0].pausesOthers = true;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 200, 100,
                                     timers);
    CHECK(actions.empty());
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 300, 100,
                                     timers);
    CHECK_EQ(static_cast<int>(actions.size()), 1);
    BpCheckPause(actions, 0, L"Background", L"Front");
    live.push_back(BpLive(L"NotPausable", false, false));
    live[1].ownsForeground = true;
    live[0].ownsForeground = false;
    actions = cd::DecidePauseActions(live, std::vector<cd::PausedGameView>(), false, 400, 0,
                                     timers);
    CHECK(actions.empty());

    Case("T9 R1.c2 resumes only automatic pauses when their pauser unticks the box");
    const cd::PausedGameView autoDisallowed =
        BpPaused(L"Background", L"Front", false, true, true, true, false);
    actions = cd::DecidePauseActions(std::vector<cd::PauseGameView>(),
                                     std::vector<cd::PausedGameView>{autoDisallowed}, false, 0, 0,
                                     timers);
    BpCheckResume(actions, 0, L"Background", cd::ResumeReason::SettingOff);
    const cd::PausedGameView manualDisallowed =
        BpPaused(L"Background", L"Front", true, true, true, true, false);
    actions = cd::DecidePauseActions(std::vector<cd::PauseGameView>(),
                                     std::vector<cd::PausedGameView>{manualDisallowed}, false, 0,
                                     0, timers);
    CHECK(actions.empty());
    actions = cd::DecidePauseActions(
        std::vector<cd::PauseGameView>{BpLive(L"Background", false, true)},
        std::vector<cd::PausedGameView>{autoDisallowed}, false, 0, 0, timers);
    BpCheckResume(actions, 0, L"Background", cd::ResumeReason::Foreground);
    const cd::PausedGameView gone = BpPaused(L"Background", L"Front", false, false, true, true,
                                             false);
    actions = cd::DecidePauseActions(std::vector<cd::PauseGameView>(),
                                     std::vector<cd::PausedGameView>{gone}, false, 0, 0, timers);
    BpCheckResume(actions, 0, L"Background", cd::ResumeReason::ProcessGone);

    Case("BP14 D15 a front game without Pause other games resumes automatic pauses");
    const cd::PausedGameView autoPaused = BpPaused(L"A", L"B", false, true, true, true);
    actions = cd::DecidePauseActions(
        std::vector<cd::PauseGameView>{BpLive(L"B", false, false),
                                       BpLive(L"C", false, true, false)},
        std::vector<cd::PausedGameView>{autoPaused}, false, 0, 0, timers);
    CHECK_EQ(static_cast<int>(actions.size()), 1);
    BpCheckResume(actions, 0, L"A", cd::ResumeReason::SettingOff);

    actions = cd::DecidePauseActions(
        std::vector<cd::PauseGameView>{BpLive(L"C", false, true, false)},
        std::vector<cd::PausedGameView>{autoPaused}, false, 0, 0, timers);
    CHECK_EQ(static_cast<int>(actions.size()), 1);
    BpCheckResume(actions, 0, L"A", cd::ResumeReason::SettingOff);

    actions = cd::DecidePauseActions(
        std::vector<cd::PauseGameView>{BpLive(L"C", false, true, true)},
        std::vector<cd::PausedGameView>{autoPaused}, false, 0, 0, timers);
    CHECK(actions.empty());

    actions = cd::DecidePauseActions(
        std::vector<cd::PauseGameView>{BpLive(L"C", false, false, false)},
        std::vector<cd::PausedGameView>{autoPaused}, false, 0, 0, timers);
    CHECK_EQ(static_cast<int>(actions.size()), 1);
    BpCheckResume(actions, 0, L"A", cd::ResumeReason::ForegroundGameExited);

    const cd::PausedGameView manualPaused = BpPaused(L"A", L"B", true, true, true, true);
    actions = cd::DecidePauseActions(
        std::vector<cd::PauseGameView>{BpLive(L"C", false, true, false)},
        std::vector<cd::PausedGameView>{manualPaused}, false, 0, 0, timers);
    CHECK(actions.empty());

    actions = cd::DecidePauseActions(
        std::vector<cd::PauseGameView>{BpLive(L"B", false, true, true)},
        std::vector<cd::PausedGameView>{autoPaused}, false, 0, 0, timers);
    CHECK(actions.empty());

    Case("T9 ShouldRepauseNullForeground honors manual and pauser permission");
    cd::Profile setting;
    setting.enabled = true;
    setting.pauseInBackground = true;
    cd::Profile pauser;
    CHECK(cd::ShouldRepauseNullForeground(false, &setting, true, &pauser));
    CHECK(!cd::ShouldRepauseNullForeground(false, &setting, false, &pauser));
    CHECK(cd::ShouldRepauseNullForeground(false, &setting, false, nullptr));
    pauser.pauseOthers = true;
    CHECK(cd::ShouldRepauseNullForeground(false, &setting, false, &pauser));
    CHECK(!cd::ShouldRepauseNullForeground(true, &setting, false, &pauser));
}

void Test_BP15_ForegroundOwnersAreOrderIndependent() {
    Case("BP15 foreground owner policy is order-independent");
    const cd::PauseGameView x = BpLive(L"X", false, true, true);
    const cd::PauseGameView yDisallowed = BpLive(L"Y", false, true, false);
    const cd::PauseGameView yAllowed = BpLive(L"Y", false, true, true);

    const std::vector<std::vector<cd::PauseGameView> > mixedOrders = {
        std::vector<cd::PauseGameView>{x, yDisallowed},
        std::vector<cd::PauseGameView>{yDisallowed, x},
    };
    for (size_t i = 0; i < mixedOrders.size(); ++i) {
        std::vector<cd::PauseGameView> live = mixedOrders[i];
        live.push_back(BpLive(L"V", true, false));
        cd::PauseTimers timers;
        std::vector<cd::PauseAction> actions = cd::DecidePauseActions(
            live, std::vector<cd::PausedGameView>(), false, 0, 0, timers);
        CHECK(actions.empty());

        actions = cd::DecidePauseActions(
            mixedOrders[i], std::vector<cd::PausedGameView>{
                               BpPaused(L"P", L"X", false, true, true, true)},
            false, 0, 0, timers);
        CHECK_EQ(static_cast<int>(actions.size()), 1);
        BpCheckResume(actions, 0, L"P", cd::ResumeReason::SettingOff);
    }

    const std::vector<std::vector<cd::PauseGameView> > allowedOrders = {
        std::vector<cd::PauseGameView>{x, yAllowed},
        std::vector<cd::PauseGameView>{yAllowed, x},
    };
    for (size_t i = 0; i < allowedOrders.size(); ++i) {
        std::vector<cd::PauseGameView> live = allowedOrders[i];
        live.push_back(BpLive(L"V", true, false));
        cd::PauseTimers timers;
        std::vector<cd::PauseAction> actions = cd::DecidePauseActions(
            live, std::vector<cd::PausedGameView>(), false, 0, 0, timers);
        CHECK_EQ(static_cast<int>(actions.size()), 1);
        BpCheckPause(actions, 0, L"V", allowedOrders[i][0].profile.c_str());
        if (actions.size() != 1) continue;

        const cd::PausedGameView pausedV = BpPaused(
            L"V", actions[0].pausedBy.c_str(), false, true, true, true);
        actions = cd::DecidePauseActions(
            live, std::vector<cd::PausedGameView>{pausedV}, false, 0, 0, timers);
        CHECK(actions.empty());
    }
}
