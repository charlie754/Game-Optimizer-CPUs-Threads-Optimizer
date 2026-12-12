// Game Optimizer - the decision loop.
//
// Threading contract, and it is not negotiable:
//   * The UI thread owns the tray icon, the settings window, the WinEvent hook and the
//     message loop. It NEVER calls the applier.
//   * The watcher thread owns snapshots, the CPU% table and the applier. It publishes an
//     immutable EngineStatus under a mutex and posts notifyMsg to notifyHwnd; the UI
//     thread only ever reads a copy.
//   * SetConfig swaps a whole immutable Config under the same mutex, so no tick can ever
//     observe a half-written config.
//   * Shutdown order is fixed: signal stop -> JOIN THE WATCHER -> clear every applied mask ->
//     truncate the journal -> remove the tray icon.
//     The join comes BEFORE the clear on purpose. Clearing while the watcher is still alive
//     races its own apply path: it can re-apply a mask microseconds after the shutdown path
//     cleared it, stranding that process with a mask and no journal entry - the exact failure
//     the journal exists to prevent, reintroduced by the cleanup.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "applier.h"
#include "config.h"
#include "procwatch.h"
#include "profile_select.h"
#include "topology.h"

namespace cd {

enum class Descent;

struct GovernedProcess {
    DWORD pid = 0;
    std::wstring name;
    std::wstring maskName;
    bool blocked = false;        // access denied - reported, never silently skipped
    // The setter's exact outcome. The UI must not turn autoPinned (rule intent) into a
    // success claim when the applier actually refused the process.
    ApplyResult applyResult = ApplyResult::OtherError;

    // This pid is on the heavy mask because RULE 4 CHOSE IT, not because the user named it.
    // Published because a working auto-pin and a broken one are otherwise indistinguishable
    // from the UI: maskName alone says "heavy mask" for both, so a user who never sees which
    // rows the app picked reasonably concludes the rule never fired. The set is decided in
    // ComputeDesired and carried here rather than re-derived by the window, which would be a
    // second implementation of rule 4 free to disagree with the first.
    bool autoPinned = false;

    // This pid is on the heavy mask because RULE 4b - EXTREME GAME MODE - swept it there:
    // nobody named it and nothing measured it, the blanket sweep simply took everything that
    // was not the game. Published for the same reason autoPinned is, and the operator's
    // complaint was sharper: extreme mode moves ~150 processes and NOT ONE of them appeared
    // anywhere in the window, so a working sweep and a switched-off one were indistinguishable
    // - "it's 0 show". Decided in ComputeDesired (rule 5 has already given gameSet, heavySet
    // and autoSet their precedence) and carried here rather than re-derived by the window,
    // which would be a second implementation of rule 4b free to disagree with the first.
    //
    // MUTUALLY EXCLUSIVE WITH autoPinned by construction: rule 5 inserts a pid into exactly
    // one of the two published sets, so a row can never claim both explanations.
    bool extremeSwept = false;
};

// ---- BACKGROUND GAME PAUSE, as the UI sees it (bgpause_policy.h has the rules) -------------

// A game THIS APP has minimized and suspended and not yet resumed.
struct PausedGameInfo {
    std::wstring profile;
    std::wstring exeName;
    DWORD pid = 0;                   // the suspended process (the primary target, never a stub)
    bool manual = false;             // paused from the tray rather than by the automatic rule
    std::wstring pausedBy;           // the profile whose game was in front; empty when none
};

// One running game whose profile has pause_in_background on: exactly the rows the tray menu
// offers "Pause <exe>" / "Resume <exe>" for. Listed in config-file profile order.
struct PausableGameInfo {
    std::wstring profile;
    std::wstring exeName;            // the primary target's basename
    DWORD pid = 0;                   // the primary target; 0 when no safe target exists right now
    bool paused = false;             // this app has it suspended
    bool inFront = false;            // a matched process or descendant owns the foreground this tick
};

struct EngineStatus {
    bool active = false;             // a profile's game is running
    bool paused = false;
    std::wstring profileName;
    std::wstring gameMaskName;
    std::wstring heavyMaskName;
    DWORD gamePid = 0;
    int gameProcCount = 0;           // game + descendants actually governed
    int heavyCount = 0;              // heavy list + auto-pinned + extreme-mode sweep
    int blockedCount = 0;
    bool staleTopology = false;      // an apply was rejected as an INVALID CPU Set Id
                                     // (ERROR_CPU_SET_INVALID, measured as 813): the stored
                                     // ids no longer match this machine and the topology
                                     // needs re-detecting. Raised by the watcher, never
                                     // acted on by it - re-detection is a user action.
    // AMD's V-Cache policy agent was running the last time a game was pinned. Re-checked on the
    // tick rather than only at startup, because the agent can appear after this app launched.
    bool amdVCacheAgentActive = false;
    int lastTickMs = 0;              // measured cost of the last tick, for --bench
    std::vector<GovernedProcess> governed;
    std::wstring tooltip;            // pre-rendered, <= 127 chars (NOTIFYICONDATA szTip)

    // BACKGROUND GAME PAUSE. Both vectors are part of StatusEquivalent, so a pause or a resume
    // always reaches the tray.
    std::vector<PausedGameInfo> pausedGames;
    std::vector<PausableGameInfo> pausableGames;
    // The most recent pause/resume FAILURE as one sentence a user can act on, e.g.
    // "Could not pause PBZ.exe: access denied - the game runs as administrator and Game Optimizer
    // does not." Empty when nothing has failed this run. pauseNoticeSeq increases by one every
    // time a NEW notice is raised (never for a repeat of the same pid instance), so the UI shows
    // each one exactly once.
    std::wstring pauseNotice;
    unsigned pauseNoticeSeq = 0;

    // EXTREME GAME MODE AUTO-OPTIMISATIONS (E1-E3 below). The two Core-0 sample values move on
    // every sample, so they are deliberately NOT part of StatusEquivalent (they would repaint
    // the tray every 2 s); the four state fields are.
    bool core0Hot = false;            // Core0HotState::hot after the last sample (dpc_monitor.h)
    double core0IsrDpcPct = 0.0;      // that sample's Core-0 ISR+DPC %; 0 when nothing sampled
    double core0IrqPerSec = 0.0;      // that sample's maximum Core-0 LP IRQ rate
    bool core0Dodged = false;         // E1: the governing game's mask has Core 0 taken out now
    bool gameMaskHasCore0 = false;    // the governing game's applied mask currently includes it
    bool gameMaskCanDodge = false;    // the governing game's mask spans enough physical cores
    bool gamePriorityRaised = false;  // E2: the governing game's primary process is raised to High
    int heavyPriorityCapped = 0;      // E3: processes this app lowered from above Normal to Normal
};

// Pure decision function - no Win32 calls, no side effects. This is the seam the unit
// tests drive: given a snapshot, a config and the foreground pid, what mask name should
// each pid end up with? An empty mask name means "clear".
//
// Rules, in order:
//   1. EVERY enabled profile whose `game` matches a live process is a CANDIDATE,
//      and the one that owns the FOREGROUND wins - see profile_select.h for the whole of
//      that decision, including the three-second dwell that stops alt-tabbing from
//      re-pinning the machine twice a second. If none matches, the result is empty and the
//      engine clears everything.
//
//      IT USED TO BE "the first one in config-file order", and that is the bug this rule
//      was rewritten to fix: with two games running, the one further up config.ini took the
//      V-Cache mask whatever was on screen. WITH ONE GAME RUNNING THE BEHAVIOUR IS
//      IDENTICAL to what it always was, which is why this needed no new setting.
//   2. gameSet  = game pid + Descendants(game pid), minus Config::IsExcluded, minus
//      pids 0 and 4. Excluded descendants matter: an anti-cheat service IS a descendant
//      of the game and belongs on the full machine, not on the game CCD.
//   3. heavySet = every live process matching a `heavy` entry. An explicit heavy entry is
//      the user's own instruction and is honoured even if the name is also excluded.
//   4. autoSet  = when profile.autoPin AND the foreground pid is in gameSet: a qualifying
//      process admits its executable NAME, then every live FindBySpec(name) match is pinned
//      unless reserved, excluded, in gameSet, or in our own process subtree. `sticky`
//      carries admitted executable names so the group does not flap and later processes of
//      that app join automatically; an admitted name stays sticky until the game exits.
//   4b. extremeSet = EXTREME GAME MODE. Only when profile.extremeMode AND the profile has a
//      non-empty heavyMask: EVERY live process that ExtremeSweepEligible accepts also goes on
//      the heavy mask, whether it is busy or not and whether the user named it or not. This
//      is the rule that makes the game's group the game's alone; rules 3 and 4 only ever move
//      processes somebody named or something measured.
//   5. gameSet wins over heavySet wins over autoSet wins over extremeSet when a pid is in
//      more than one. Only the LABEL differs below rule 3 - heavy, auto and extreme all
//      resolve to the same heavyMask - but the label is what the UI reports, so a pid rule 4
//      chose must not be re-attributed to the blanket sweep.
//
// `selfPid` is THIS process, and passing it excludes selfPid plus every descendant from
// rule 4. MEASURED 2026-08-29: the app was auto-pinning the msedgewebview2.exe that renders
// its own sponsor panel, which is a child of GameOptimizer.exe. Excluding it BY NAME would
// have been wrong - Windows' own SearchHost.exe spawns an unrelated msedgewebview2 tree on
// this machine, and that one is a genuine background load the user may well want moved. The
// rule is PARENTAGE, resolved through ProcessSnapshot::Descendants so it inherits that
// function's pid-reuse guard rather than introducing a second tree walk with its own bugs.
// 0 means "no self process", which is what the tests pass and what pid 0 already means
// everywhere else here.
//
// `autoPinnedOut`, when non-null, receives exactly the pids whose mask in the returned map
// came from rule 4 - i.e. after gameSet and heavySet have taken precedence, so it is the set
// the UI can honestly label "the app chose this one".
//
// `extremeSweptOut`, when non-null, receives exactly the pids whose mask came from rule 4b,
// after every rule above it has taken precedence. The watcher uses it to keep the log
// readable: a blanket sweep of a whole desktop is REFUSED by every elevated process on it,
// which is the expected outcome rather than news, and one log line each would bury the
// failures that are news. Those processes are still counted and still named on the General
// page - see the blocked line there - so nothing is skipped silently.
//
// `selection`, when non-null, is the CALLER'S state for rule 1: which profile is currently
// governing, and how long a challenger has been holding the foreground. It is read and
// updated on every call, exactly as `sticky` is, and for exactly the same reason - this
// function has no statics and never will, so anything that has to survive a tick belongs to
// the watcher. Passing null is legal and means "no memory": the function then behaves as a
// single-shot chooser, which is what all but the rule-1 tests want. THE CODE PATH IS THE
// SAME either way - a null pointer is replaced by a local default-constructed state, so
// there is no second implementation of the rule to disagree with the first.
//
// The dwell length is NOT a parameter. It is derived from Config::pollMs through
// ForegroundSwitchDwellTicks, so the watcher cannot pass one number while sleeping on
// another; the watcher already overwrites its config copy's pollMs with the clamped value it
// actually sleeps on, and that is the value used here.
std::map<DWORD, std::wstring> ComputeDesired(const ProcessSnapshot& snap,
                                             const Config& cfg,
                                             DWORD foregroundPid,
                                             std::vector<std::wstring>& sticky,
                                             const Profile** matchedProfile,
                                             DWORD selfPid = 0,
                                             std::set<DWORD>* autoPinnedOut = nullptr,
                                             std::set<DWORD>* extremeSweptOut = nullptr,
                                             ProfileSelection* selection = nullptr);

// ---------------------------------------------------------------------------
// EXTREME GAME MODE - rule 4b, split out so the whole of it is one testable predicate.
// ---------------------------------------------------------------------------

// Pure. Is the blanket sweep switched on for this profile AT ALL?
//
// TWO conditions, and the second is not padding. A profile with an empty heavyMask resolves
// to "clear this process's assignment", and sweeping every process on the machine into a
// CLEAR would strip assignments this program never made - measured 2026-08-29, 49 of 289
// readable processes already carried a default CPU Set assignment with Game Optimizer not
// running. A blanket sweep to nowhere is not what "extreme game mode" means, so it is not
// what it does.
bool ExtremeSweepActive(const Profile& p);

// Pure. May the blanket sweep move THIS process? Every "no" here is a hard gate:
//
//   * pid 0 and pid 4 are never governed under any configuration.
//   * a process whose basename we could not read is NOT swept. The exclusion list is matched
//     BY NAME, so an unreadable name means the exclusion list could not be consulted - and a
//     rule that moves 200 processes must refuse the ones it cannot check rather than assume
//     they are safe. This is the one place the sweep is deliberately more cautious than
//     rules 3 and 4, which only ever look at processes somebody already named.
//   * the game's own set is not swept: it is already on the game mask and rule 5 says so.
//   * our own subtree is not swept, by PARENTAGE and not by name - see the long note on rule
//     4 below about the sponsor panel's msedgewebview2.exe children.
//   * an EXCLUDED name is not swept, and there is NO override. Rule 3 honours an explicit
//     heavy-list entry even when the name is excluded, because that is a user naming one
//     process; a blanket sweep is not a user naming anything. DefaultExclusions() exists
//     because moving those processes causes black screens, anti-cheat trips and live-audio
//     dropouts, and this rule is exactly the one that would otherwise reach all of them.
bool ExtremeSweepEligible(const Config& cfg,
                          DWORD pid,
                          const std::wstring& exeBaseName,
                          const std::set<DWORD>& gameSet,
                          const std::set<DWORD>& selfSet);

// ---------------------------------------------------------------------------
// EXTREME GAME MODE AUTO-OPTIMISATIONS (v0.7.0)
// ---------------------------------------------------------------------------
// Founder ruling 2026-12-04, verbatim: "When User activate Extreme-Game mode, our software should
// auto-optimize the game base on its environment to reach to goal of maximize game fps and
// stability. Whatever it helps win". It supersedes the 2026-09-09 "do not dodge DPC" ruling.
//
// Applied by the WATCHER only while a profile with extremeMode GOVERNS (it is `matched`, the
// engine is not paused). Every change is undone when that stops: the profile no longer governs,
// its game exits, extremeMode is switched off, the engine is paused, or Stop() runs.
//
//   E1 CORE-0 DODGE. While ANY profile governs, the watcher calls SampleLpPerf every
//      kCore0SampleMs (wall clock, not ticks) and feeds Core0Load + UpdateCore0Hot over Core0Lps.
//      When the governing profile has extremeMode, Core 0 is hot, and ShouldDodgeCore0(topo, ids
//      of its game mask) holds, the watcher adds a synthetic mask named
//      "<gameMask> (skip Core 0)" with ids StripCore0Ids(...) to ITS OWN CONFIG COPY and points
//      that copy's profile gameMask at it before ComputeDesired. STICKY: once dodged it stays
//      dodged until that game's process instance (pid + creation time) exits or the profile stops
//      governing - re-pinning a running game every time the interrupts ebb costs more than it
//      saves. Never written to the shared Config, never saved to disk.
//   E2 GAME PRIORITY. The governing game's primary process - EngineStatus::gamePid, never its
//      descendants (anti-cheat services ARE descendants) - is raised to HIGH_PRIORITY_CLASS when
//      it is below High. Undone by restoring the class it had, and only if it is STILL High: a
//      user or the game changing it meanwhile wins. A game is NEVER paused while raised: before
//      SuspendProcessSafe runs on a raised process the watcher undoes E2 first, so the suspend
//      journal records the game's true original class.
//   E3 HEAVY CAP. Every process on the heavy mask through rule 3 (explicit heavy entry) or rule 4
//      (auto-pinned) - NOT the rule 4b sweep, and never an excluded name - whose class is Above
//      normal or High is lowered to NORMAL_PRIORITY_CLASS while the game governs, and restored by
//      the same "only if still what we set" rule. Realtime is never touched.
//
// Priority changes open a PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION handle and
// check pid + creation time on that handle before acting (the applier's identity rule). A refusal
// (anti-cheat, elevated process) is logged ONCE per process instance and not retried that run.
// ponytail: priority changes are NOT journalled - a crash leaves the changed classes until those
// processes exit (a priority class dies with its process). Upgrade path: a priority.journal on
// the suspended.journal pattern, recovered at startup.

// Pure. The synthetic E1 mask name for a game mask name: name + L" (skip Core 0)".
std::wstring SkipCore0MaskName(const std::wstring& gameMaskName);

// Pure. A null-foreground episode may re-pause only when the engine is running and the current
// profile still has enabled background-pause settings; mirrors policy rule R1.c3 for the front
// game's "Pause other games" box.
bool ShouldRepauseNullForeground(bool enginePaused, const Profile* setting, bool manual,
                                 const Profile* pauser, const Profile* front = nullptr);

// Pure. True only for a key that is down now and was up in the previous 15 ms poll.
bool NullForegroundHasNewPress(unsigned previousInput, unsigned currentInput);

// Pure. When a null-foreground episode may decide that no paused game was chosen: 600 ms after
// the last NULL sample, never more than 10 s after the episode began, or 3 s when the last switch
// input (inputMs) is more than 2 s older than the episode.
ULONGLONG NullForegroundDeadline(ULONGLONG startedMs, ULONGLONG lastNullMs, ULONGLONG inputMs);

// Pure. A null-foreground episode keeps a resumed record only when the current foreground pid
// is the record root or one of its already-validated descendants. A null foreground owns none.
bool NullForegroundEntryOwnsForeground(DWORD foregroundPid, DWORD recordPid,
                                       const std::vector<DWORD>& recordDescendants);

// Pure. A NULL foreground resumes nothing. Direct foreground pid matches win over ancestry;
// otherwise only proven descendants resume their paused roots. Unknown ancestry leaves a paused
// game paused.
std::vector<size_t> SelectForegroundResumes(
    const std::vector<std::pair<DWORD, ULONGLONG>>& paused, DWORD foregroundPid,
    const std::function<Descent(DWORD, DWORD, ULONGLONG)>& descent);

// Pure. Resolve a synthetic Extreme game mask back to its saved base mask and Core-0-stripped ids.
bool ResolveExtremeInspectMask(const Config& cfg, const Topology& topo,
                               const std::wstring& maskName,
                               std::wstring& baseMaskName,
                               std::vector<ULONG>& ids);

// Pure. Should E3 lower this priority class? True only for ABOVE_NORMAL_PRIORITY_CLASS and
// HIGH_PRIORITY_CLASS. Normal, below, idle, Realtime and unknown values: false.
bool HeavyPriorityNeedsCap(DWORD priorityClass);

// Pure. Should E2 raise this priority class? True for IDLE, BELOW_NORMAL, NORMAL and ABOVE_NORMAL.
// High, Realtime, 0 (unreadable) and unknown values: false.
bool GamePriorityNeedsRaise(DWORD priorityClass);

// Pure. The auto-pinned processes AS A LIST OF EXECUTABLES, which is the shape the settings
// window shows them in: distinct basenames of every GovernedProcess::autoPinned entry,
// case-insensitively de-duplicated, sorted, with anything in `alreadyListed` removed.
//
// BY EXECUTABLE AND NOT BY PID, because a browser contributes a dozen pids of one name and a
// list of pid numbers answers no question a user has. It also makes the rows the same KIND of
// thing as the manual heavy list, which is a list of executables, so the two can sit in one
// control and be compared. `alreadyListed` is that manual list: an executable the user named
// themselves must not appear twice with two different explanations.
//
// The DISPLAY CAP is deliberately not applied here. How many rows fit is a layout question
// that belongs to the window; what the set IS belongs here, next to the rule that built it.
std::vector<std::wstring> AutoPinnedExeNames(const EngineStatus& st,
                                             const std::vector<std::wstring>& alreadyListed);

// Pure. THE EXTREME-MODE SWEEP AS A LIST OF EXECUTABLES WITH THEIR PROCESS COUNTS, which is
// the shape the settings window reports them in.
//
// BY EXECUTABLE AND WITH A COUNT, and the count is what makes this different from
// AutoPinnedExeNames rather than a copy of it. Rule 4 moves a handful of processes and naming
// the app is the whole answer; rule 4b moves the desktop, and "chrome.exe" alone would hide
// that fourteen of them moved. The pair (app, how many) is the smallest honest summary of a
// blanket sweep, and it is what lets the window print a count AND a list without pasting a
// hundred pid numbers nobody can read.
//
// Sorted by COUNT DESCENDING, then by the lowercased name, so a display that can only show
// the first few shows the ones that moved the most. AutoPinnedExeNames sorts alphabetically
// because its list is short enough to show whole; this one is not, so the order has to earn
// the cap.
//
// `alreadyListed` is the user's own heavy list: an executable they named themselves is their
// configuration and must not be reported a second time as something the sweep chose. Same
// argument, same parameter, as AutoPinnedExeNames.
//
// The DISPLAY CAP is deliberately not applied here - see AutoPinnedExeNames for why.
struct SweptExe {
    std::wstring name;   // the casing the snapshot reported
    size_t count = 0;    // live processes of that executable the sweep moved
};
std::vector<SweptExe> ExtremeSweptExes(const EngineStatus& st,
                                       const std::vector<std::wstring>& alreadyListed);

// Pure. How many PROCESSES rule 4b ASKED FOR, i.e. the total the list above is grouped from.
// Counted over the same GovernedProcess vector rather than summed from the grouped list,
// because a process whose name could not be read is dropped from the grouping and was still
// requested - reporting a total that excludes it would under-report what the app asked for.
//
// IT COUNTS REQUESTS, NOT PLACEMENTS, AND THE NAME OF THE FUNCTION IS THE ONLY PLACE THAT
// CAN SAY SO. This app runs unelevated on purpose and ~41 processes on this desktop refuse
// the assignment every time; a sentence built from this number alone therefore over-states,
// which is exactly what shipped in v0.4.3. Pair it with the refusal count below.
size_t ExtremeSweptProcessCount(const EngineStatus& st);

// Pure. Of those, how many did NOT get the assignment - `applyResult != Ok`.
//
// THREE DIFFERENT FAILURES ARE ONE NUMBER HERE, deliberately: Windows refused it
// (AccessDenied, the common case), the CPU Set Ids were rejected, or this app held the
// assignment back because its recovery record could not be written. The user cannot act on
// the difference and the log already carries it; what they need on this row is how much of
// the count above did not happen.
size_t ExtremeSweptNotAppliedCount(const EngineStatus& st);

// Pure. Builds the tooltip, truncated to 127 chars.
//   idle      "Game Optimizer - idle"
//   active    "Overwatch: Cache no SMT - 4 processes on Freq"
//   degraded  "Overwatch: Cache no SMT - 2 of 6 processes not moved"
// While games are paused, PausedTooltipSuffix (bgpause_policy.h) over pausedGames[].exeName is
// appended BEFORE the truncation, in every one of the three shapes:
//   "Overwatch: Cache - 4 processes on Freq (PBZ paused)"   "Game Optimizer - idle (PBZ paused)"
std::wstring BuildTooltip(const EngineStatus& st);

#ifdef CD_TESTS
enum NullForegroundInputKey {
    NullForegroundLeftButton = 1u << 0,
    NullForegroundRightButton = 1u << 1,
    NullForegroundMiddleButton = 1u << 2,
    NullForegroundMenu = 1u << 3,
    NullForegroundTab = 1u << 4,
    NullForegroundLeftWin = 1u << 5,
    NullForegroundRightWin = 1u << 6
};
#endif

class Engine {
public:
    Engine();
    // Releases this object's own resources only: signals the stop event, joins the watcher,
    // closes the handles. It touches no static, no file and no log, so it is safe to run at
    // CRT teardown. It is NOT a shutdown path.
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Spawns the watcher thread. The engine posts notifyMsg to notifyHwnd whenever the
    // status changes in a way the tray should reflect.
    void Start(HWND notifyHwnd, UINT notifyMsg);

    // Clears every applied mask, joins the watcher, truncates the journal.
    // ALSO RESUMES EVERY GAME THIS APP SUSPENDED (ResumeReason::Shutdown, windows left
    // minimized), after the join and before the CPU-set clear, so Exit, WM_QUERYENDSESSION and
    // WM_ENDSESSION can never leave a game frozen. A resume that fails keeps its
    // suspended.journal record for the next launch's RecoverSuspendedFromJournal.
    // Safe to call more than once - the second call repeats the clear and the truncate; it
    // is not a no-op. MUST be called while the program is still running: it reaches the
    // journal lock, the log lock and the config-dir string, all of which are function-local
    // statics destroyed before any namespace-scope object. Never call it from the destructor
    // of an object with static storage duration.
    void Stop();

    void SetConfig(const Config& c);
    void SetTopology(const Topology& t);
    void SetPaused(bool paused);      // clears all masks while paused, AND resumes every game this
                                      // app suspended (ResumeReason::EnginePaused); nothing is
                                      // paused automatically while the app itself is paused
    bool IsPaused() const;

    EngineStatus GetStatus() const;
    // Refresh foreground ownership for enabled Pause rows before the tray takes focus.
    EngineStatus GetTrayStatus() const;

    // BACKGROUND GAME PAUSE, manual. Called from the UI thread (tray menu); it NEVER touches the
    // target process itself. It queues the request under mu and signals the watcher's fast-path
    // event, and the WATCHER executes it: a paused game is resumed with ResumeMode::Force and its
    // windows restored (and is then held off the automatic rule until it owns the foreground -
    // PauseTimers::manualHold); a running game whose profile has pause_in_background on is paused
    // at once (no pause_delay_ms), recorded as manual. A name that matches no such profile, or a
    // game with no safe target, is logged and ignored. When no watcher is running (tests,
    // --bench) the next TickOnce executes the queue.
    void RequestPauseToggle(const std::wstring& profileName);

    // Runs exactly one tick on the CALLING thread, for --bench and for tests.
    // Returns the tick cost in milliseconds.
    int TickOnce();

#ifdef CD_TESTS
    // TEST-ONLY SEAM for E1 (only tools\build-tests.bat and the Gate B harnesses define CD_TESTS).
    // -1 (the default) = measure Core 0 with SampleLpPerf as production does; 0 = treat Core 0 as
    // cold; 1 = treat it as hot. Applied on the next tick; it replaces the measured hot/cold state
    // and nothing else, so the dodge decision itself (extremeMode, ShouldDodgeCore0, stickiness)
    // runs exactly as in production.
    void SetCore0HotForTests(int hot);

    // TEST-ONLY seam: make the next `count` watcher snapshots report failure.
    void SetSnapshotFailForTests(int count);
    int SnapshotFailRemainingForTests() const;

    // TEST-ONLY SEAM for the double-suspend regression: call ExecutePause for the cached target
    // while holding tickMu, as the tray pause path does after it has selected the target.
    bool PauseAgainForTests(const std::wstring& profileName);

    // TEST-ONLY seam for the 15 ms null-foreground poll. A non-negative mask supplies the
    // current key-down state; -1 restores GetAsyncKeyState. The edge detector remains in the
    // engine so held keys do not release a latch.
    void SetNullForegroundInputForTests(int mask);

    // TEST-ONLY seam for null-foreground ownership. -1 restores GetForegroundWindow(); 0 forces
    // a NULL foreground; any other value supplies the foreground pid.
    void SetNullForegroundForegroundForTests(int pid);

    // TEST-ONLY seam for the null-foreground timeout latch.
    bool NullForegroundLatchedForTests() const;

    // TEST-ONLY seam: run the watcher's fast path once on the calling thread, as a foreground
    // change or a tray toggle does between ticks.
    void FastPathOnceForTests();
#endif

    // Cost of the most recent tick in MICROSECONDS, from QueryPerformanceCounter.
    // The millisecond figure above cannot measure a tick at all: GetTickCount64 advances
    // once per timer interrupt (~15.6 ms here), which is larger than a whole tick, so it
    // can only ever report 0 or ~15.6 depending on whether the tick straddled one.
    double LastTickMicros() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cd
