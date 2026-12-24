// Game Optimizer - string tables for Lang::English and Lang::Russian.
//
// L(id) returns the row for the current language. English is the default and the fallback:
// if a Russian row is ever accidentally empty, English shows instead of a blank UI.

#include "lang.h"

#include <windows.h>

namespace cd {

namespace {

// A row per language, indexed by StringId. The sentinel StringIdCount is never used.
const wchar_t* kEn[] = {
    // ---- app identity -------------------------------------------------------
    L"Game Optimizer",                                        // AppTitle

    // ---- main.cpp -----------------------------------------------------------
    L"Game Optimizer - CPU topology unavailable, nothing is governed",  // MsgTopologyUnavailable
    L"Game Optimizer could not create its message window and cannot start.",  // MsgStartupFailureWindow
    L"--bench needs a detected CPU topology, and detection failed.",  // MsgBenchNeedsTopology
    L"Game Optimizer started but its engine could not be started. Nothing "
    L"is being governed. See GameOptimizer.log in the config folder.",  // MsgEngineStartFailure
    L"Game Optimizer could not read this machine's CPU topology, so it cannot "
    L"derive any CPU Set masks.\n\nNothing will be governed. The tray icon stays "
    L"available so you can open Settings, the log and the config folder.",  // MsgCouldNotReadTopology
    L"This machine's CPU layout has changed since Game Optimizer last ran "
    L"- a BIOS update, a CPU swap or a core-count change will do it.\n\nThe CPU Set "
    L"masks have been re-derived from the live hardware. Your profiles were kept; "
    L"check that each one still names the mask you want.",  // MsgTopologyChanged
    L"Paused. All CPU Set assignments cleared.",  // MsgPaused
    L"Resumed.",  // MsgResumed
    L"Could not update the Windows startup entry.\n"
    L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run "
    L"could not be written.",  // MsgStartupEntryFailed
    L"Game Optimizer - benchmark",  // MsgBenchmarkTitle

    // ---- tray.cpp -----------------------------------------------------------
    L"&Settings...",                    // TraySettings
    L"&Pause Game Optimizer",           // TrayPause
    L"&Resume Game Optimizer",          // TrayResume
    L"Start with &Windows",             // TrayStartup
    L"&Open config folder",             // TrayOpenConfigFolder
    L"E&xit",                           // TrayExit

    // ---- bgpause_text.h -----------------------------------------------------
    L"Resume %s",                       // BgPauseResumeGame
    L"Pause %s - switch to another window first",  // BgPausePauseGameSwitch
    L"Pause %s (minimize + suspend)",   // BgPausePauseGameMinSuspend
    L"Pause %s - no safe process to pause right now",  // BgPausePauseGameNoProcess
    L"",                                // BgPauseNoticePrefix (unused, composed)
    L"Can't pause %s: access denied (it may run as administrator or be protected).",  // BgPauseCannotPauseAccessDenied
    L"Did not pause %s: the crash-safety record could not be written.",  // BgPauseDidNotPauseJournalFailed
    L"Did not pause %s: its window could not be minimized.",  // BgPauseDidNotPauseMinimizeFailed
    L"Could not pause %s: opening the process failed with Win32 error %s.",  // BgPauseCouldNotPauseOpenFailed
    L"Could not pause %s: %s.",         // BgPauseCouldNotPauseGeneric
    L"Could not resume %s (%s): retry from the tray or end the game.",  // BgPauseCouldNotResumeGeneric
    L"Pause and minimize this game while another game is in front",  // BgPauseCheckbox
    L"On hold - %s is not in front, so no new apps are tagged AUTO. Tagged ones stay put.",  // BgPauseAutoPinOnHoldNotFront
    L"On hold - %s is paused by Game Optimizer. Its CPU sets and AUTO apps are kept.",  // BgPauseAutoPinGamePaused
    L"PAUSED",                          // BgPauseGoverningPillPaused
    L"NOW",                             // BgPauseGoverningPillNow
    L"Automatic pause needs \"Pause other games\" ticked on the game in front; the tray can "
    L"pause it while it is not in front. Best for single-player games. Do not enable on online "
    L"multiplayer or anti-cheat-protected games: suspending can trigger disconnects or "
    L"anti-cheat kicks. Audio may loop briefly on some engines; save before alt-tabbing. If "
    L"Game Optimizer crashes or is ended from Task Manager while a game is paused, that game "
    L"stays frozen until Game Optimizer starts again.",  // BgPauseWarningTextId
    L"Pause other games while this one is in front",  // BgPausePauseOthersCheckbox
    L"Yes (by Game Optimizer)",         // BgPauseSuspendedYesUs
    L"unknown",                         // BgPauseSuspendedUnknown
    L"Yes (external)",                  // BgPauseSuspendedYesExternal
    L"No",                              // BgPauseSuspendedNo

    // ---- settings_pages.h ---------------------------------------------------
    L"Profiles",                        // TabProfiles
    L"CPU Core Map",                    // TabCoreMap
    L"GPU Assignment",                  // TabGpuAssignment
    L"Settings",                        // TabSettings

    // ---- settings.cpp: picker -----------------------------------------------
    L"Filter:",                         // PickerFilterLabel
    L"Search games...",                 // PickerSearchPlaceholder
    L"Select",                          // PickerButtonSelect
    L"Cancel",                          // PickerButtonCancel
    L"PID",                             // PickerColumnPid
    L"Process",                         // PickerColumnProcess
    L"CPU",                             // PickerColumnCpu
    L"Window title",                    // PickerColumnTitle
    L"%d of %d processes shown, busiest first. CPU%% is machine-wide.",  // PickerHintWithCpu
    L"%d of %d processes shown. CPU%% appears after the first refresh.",  // PickerHintNoCpu

    // ---- settings.cpp: page labels ------------------------------------------
    L"Profiles",                        // PageProfiles
    L"CPU Core Map",                    // PageCoreMap
    L"GPU Assignment",                  // PageGpuAssignment
    L"Settings",                        // PageSettings

    // ---- settings.cpp: labels / buttons -------------------------------------
    L"Game",                            // LblGame
    L"Heavy apps",                       // LblHeavyApps
    L"Game mask",                       // LblGameMask
    L"Heavy mask",                       // LblHeavyMask
    L"Auto-pin",                        // LblAutoPin
    L"Extreme game mode",               // LblExtremeMode
    L"Start with Windows",              // LblStartWithWindows
    L"Show notifications",              // LblNotifications
    L"Language",                        // LblLanguage
    L"Inspect processes",               // LblInspectProcesses
    L"Apply",                           // LblApply
    L"OK",                              // LblOK
    L"Cancel",                          // LblCancel
    L"Add",                             // LblAdd
    L"Add profile...",                  // LblAddProfile
    L"Duplicate",                       // LblDuplicate
    L"Remove",                          // LblRemove
    L"Rename",                          // LblRename
    L"Selected profile",                // LblSelectedProfile
    L"Profile enabled",                 // LblProfileEnabled
    L"Game:",                           // LblGameLabel
    L"Pick running...",                 // LblPickRunning
    L"Browse...",                       // LblBrowse
    L"Game mask:",                      // LblGameMaskLabel
    L"Heavy mask:",                      // LblHeavyMaskLabel
    L"Auto-pin busy background processes",  // LblAutoPinCaption
    L"Pin a process above",             // LblPctLabel
    L"Extreme game mode - move every other process to the background mask",  // LblExtremeModeCaption
    L"Editing mask:",                   // LblEditingMask
    L"Reset to detected",               // LblResetToDetected
    L"The CPU Core Map could not be created, so the per-core view is not available on this page. Everything else here still works. See GameOptimizer.log in the config folder.",  // CoreMapCreationFailed
    L"Add mask...",                     // LblAddMask
    L"Remove mask",                     // LblRemoveMask
    L"Open GPU Assignment",             // LblOpenGpuPanel
    L"Open interrupt/DPC readout",      // LblIrqOpen

    // ---- settings.cpp: status & info ----------------------------------------
    L"(no profile selected)",           // StatusAutoPinHidden
    L"Auto-pin is off for this profile.",  // StatusAutoPinOff
    L"Waiting - this profile is turned off, so the rule never runs.",  // StatusAutoPinProfileOff
    L"Waiting - no game executable is set for this profile, so the rule can never match anything.",  // StatusAutoPinNoGame
    L"Paused - Game Optimizer is paused, so no masks are being applied.",  // StatusAutoPinAppPaused
    L"Waiting - \"%s\" is the profile Game Optimizer matched, so this rule is not the one running.",  // StatusAutoPinAnotherProfile
    L"Waiting - this rule only runs while %s is running.",  // StatusAutoPinWaitingForGame
    L"Auto-pin is active: the game owns the foreground and busy apps are moving to the background mask.",  // StatusAutoPinActive
    L"Extreme game mode already covers every background process, so auto-pin adds nothing.",  // StatusAutoPinSuperseded
    L"Legend",                          // LblLegend

    // ---- settings_warning.h --------------------------------------------------
    L"Windows Game Mode is on. On a multi-CCD AMD part it applies a machine-wide CCD "
    L"preference to whatever it decides is the game. That is not per-game, and it competes "
    L"with the masks Game Optimizer applies. If your game ends up on the wrong CCD, check "
    L"this first.",  // WarnGameModeActionable
    L"Windows Game Mode is on. This CPU has a single cache domain, so Game Mode has no CCD "
    L"preference to apply here and is not competing with Game Optimizer.",  // WarnGameModeSingleDomain
    L"Warning - AMD 3D V-Cache is active. Game would not be fully optimized. "
    L"Please turn it off in Settings",  // AmdVCacheActiveWarning
    L"Nothing Game Optimizer tried to move was refused. It runs unelevated on purpose; a "
    L"process it is not allowed to move will be named here rather than skipped silently.",  // BlockedProcessesNone
    L"Blocked (access denied), %s processes in %s apps: %s. These are elevated or protected "
    L"processes; no mask was applied to them.",  // BlockedProcessesLine
    L"Extreme game mode also requested %s for %s",  // ExtremeSweptLineHead
    L"; %s were not applied",           // ExtremeSweptLineTail
    L", all of them apps you already listed above",  // ExtremeSweptAllListedAbove
    L"While this game is in front, processes that stay above the threshold move to the "
    L"background mask until the game exits. The list above tags them AUTO.",  // AutoPinInfoTip
    L"Not only the busy ones and not only the ones you named - everything except the game "
    L"and the exclusion list. Background apps can also be moved to another GPU on the GPU "
    L"Assignment tab.",  // ExtremeModeInfoTip

    // ---- settings_environment.h ---------------------------------------------
    L"Windows Game Mode: On",           // EnvGameModeOn
    L"Windows Game Mode: Off",          // EnvGameModeOff
    L"Windows Game Mode: Not determinable",  // EnvGameModeNotDeterminable
    L"Not installed",                   // EnvAmdVCacheNotInstalled
    L"Installed but stopped",           // EnvAmdVCacheInstalledStopped
    L"Running",                         // EnvAmdVCacheRunning
    L"Not determinable",                // EnvAmdVCacheNotDeterminable
    L"Game Optimizer recorded this driver's original Start value as %s. Turn this setting "
    L"off before deleting the app's settings folder, or that value is lost and the driver "
    L"stays disabled.",  // EnvVCacheRestoreHint
    L"Boot", L"System", L"Automatic", L"Manual", L"Disabled", L"Not determinable",  // EnvStart*
    L" - restart required",             // EnvRestartRequired

    // ---- firstrun.cpp -------------------------------------------------------
    L"Game Optimizer - 1 of 3: What we found",  // WizardTitlePage1
    L"Game Optimizer - 2 of 3: Windows Game Mode",  // WizardTitlePage2
    L"Game Optimizer - 3 of 3: Pick your first game",  // WizardTitlePage3
    L"What we found",                    // WizardHeadPage1
    L"Windows Game Mode",               // WizardHeadPage2
    L"Pick your first game",            // WizardHeadPage3
    L"Step 1 of 3", L"Step 2 of 3", L"Step 3 of 3",  // WizardStep*
    L"Looks right",                     // WizardBtnLooksRight
    L"Let me edit",                     // WizardBtnLetMeEdit
    L"Open Game Mode settings",         // WizardBtnOpenGameMode
    L"Browse...",                       // WizardBtnBrowse
    L"Use the Overwatch example",       // WizardBtnUseExample
    L"Skip",                            // WizardBtnSkip
    L"< Back",                          // WizardBtnBack
    L"Next >",                          // WizardBtnNext
    L"Finish",                          // WizardBtnFinish
    L"Selected: the shipped \"Overwatch\" example profile will be enabled. You can "
    L"edit or delete it in Settings.",  // WizardSelectedExample
    L"Selected: %s (a profile will be created for it, using the recommended masks)",  // WizardSelectedGame
    L"Nothing selected. Skip is fine - the tray works with zero profiles and simply reads "
    L"idle until you add one.",  // WizardNothingSelected
    L"Filter:",                         // WizardFilterLabel
    L"Detection summary",               // WizardCardDetectionSummary
    L"Masks derived for this CPU",      // WizardCardMasksDerived
    L"This wizard never changes either setting, and neither one stops you continuing.",  // WizardNoteEnv
    L"Confidence: High",                // WizardConfidenceHigh
    L"Confidence: Medium",              // WizardConfidenceMedium
    L"Confidence: None",                // WizardConfidenceNone
    L"No CCD split was found on this CPU: every logical processor shares one last-level "
    L"cache. There is no second cache domain to move background work onto, so this tool "
    L"cannot give a game an isolated CCD here. Only the SMT masks (\"All no SMT\") will "
    L"change anything, and the effect of those is much smaller. Nothing below will do more "
    L"than that on this machine.",  // WizardP1NoSplit
    L"Recommended for the game: ",      // WizardP1RecommendedGame
    L"Recommended for background apps: ",  // WizardP1RecommendedHeavy
    L"Detected %s: %d cache domain(s) across %d logical processors.",  // WizardP1DetectedFormat
    L"Detection confidence: High. The cache domains are clearly distinguishable, "
    L"so the masks below should be right as they stand.",  // WizardP1ConfidenceHighLong
    L"Detection confidence: MEDIUM. The cache domains report the same L3 size, so "
    L"which one is called \"CCD0\" is a guess and not a measurement. Look at the "
    L"map before you trust it, and edit it if the wrong cores are highlighted.",  // WizardP1ConfidenceMediumLong
    L"Detection confidence: NONE.",     // WizardP1ConfidenceNoneLong
    L" logical processors: ",           // WizardP1LogicalProcessors
    L"The CPU Core Map could not be created, so the per-core view is not shown. "
    L"The summary and mask text below still describe what was detected. See "
    L"GameOptimizer.log in the config folder.",  // WizardP1MapFail
    L"AMD 3D V-Cache Performance Optimizer service",  // WizardFactVCacheService
    L"Game",                            // WizardDefaultProfileName
    L"CPU: ",                           // Page2CpuPrefix
    L"(not reported by the registry)",  // Page2CpuNotReported
    L"Windows Game Mode is not determinable because the AutoGameModeEnabled "
    L"registry value could not be read for this account.",  // Page2GameModeNotDeterminable
    L"Windows Game Mode is ON "
    L"(HKCU\\Software\\Microsoft\\GameBar\\AutoGameModeEnabled = 1).\r\n\r\n"
    L"On a multi-CCD AMD part Game Mode applies its own GLOBAL CCD preference to "
    L"whatever it decides is the game. That is machine-wide, it is not per-game, "
    L"you do not choose which processes it covers, and it fights the per-game CPU "
    L"Sets this tool applies. If your game ends up on the wrong CCD anyway, this "
    L"is the first thing to check.\r\n\r\n"
    L"Game Optimizer will not change this setting for you. The button below just "
    L"opens the Windows page so you can decide.",  // Page2GameModeWarn
    L"Windows Game Mode is OFF "
    L"(HKCU\\Software\\Microsoft\\GameBar\\AutoGameModeEnabled = 0). It is not "
    L"applying a global CCD preference, so it is not competing with the per-game "
    L"CPU Sets this tool applies.",  // Page2GameModeOff
    L"Windows Game Mode is ON "
    L"(HKCU\\Software\\Microsoft\\GameBar\\AutoGameModeEnabled = 1), but this "
    L"machine is not a multi-CCD AMD part, so there is no CCD preference for it "
    L"to express. Nothing on this page needs your attention.",  // Page2GameModeOnNoConflict
    L"Separately, and regardless of the Game Mode setting above:\r\n\r\n",  // Page2VCacheLead
    L"AMD's 3D V-Cache Performance Optimizer is ACTIVE.\r\n\r\n"
    L"The part that does the work is a background process, amd3dvcacheUser.exe, "
    L"and it is running now. It watches which window has focus and tells firmware "
    L"which CCD to prefer - a second, independent influence on where your game "
    L"runs. It is not Windows Game Mode, and turning Game Mode off does not stop "
    L"it. If the CPU Core Map shows a parked CCD, this is the likeliest reason.\r\n\r\n"
    L"Game Optimizer does not start or configure it, and stops it only when you ask.",  // Page2VCacheActive
    L"The AMD 3D V-Cache Performance Optimizer state is not determinable.",  // Page2VCacheNotDeterminable
    L"AMD's 3D V-Cache Performance Optimizer is NOT installed on this machine, so "
    L"it is not influencing scheduling here.",  // Page2VCacheNotInstalled
    L"AMD's 3D V-Cache Performance Optimizer is INSTALLED but NOT ACTIVE.\r\n\r\n"
    L"The part that actually steers, amd3dvcacheUser.exe, is not running, so "
    L"nothing here is expressing a CCD preference. Its service and kernel driver "
    L"can both be running without it - they only launch it and carry its decision "
    L"to firmware.",  // Page2VCacheInstalledNotActive

    // ---- envwarning_text.h --------------------------------------------------
    L"Windows Game Mode is on. On a multi-CCD AMD part it applies a machine-wide CCD "
    L"preference to whatever it decides is the game. That is not per-game, and it competes "
    L"with the masks Game Optimizer applies. If your game ends up on the wrong CCD, check "
    L"this first.",  // PopupGameModeActionable
    L"Windows Game Mode is on. This CPU has a single cache domain, so Game Mode has no CCD "
    L"preference to apply here and is not competing with Game Optimizer.",  // PopupGameModeSingleDomain

    // ---- coremap.cpp --------------------------------------------------------
    L"All cores",                       // CoreMapAllCores
    L"P-cores",                         // CoreMapPCores
    L"E-cores",                         // CoreMapECores
    L"Class %d cores",                  // CoreMapClassCores
    L"Cache group",                     // CoreMapCacheGroup
    L"Freq group",                      // CoreMapFreqGroup
    L"Freq %d group",                   // CoreMapFreqGroupN
    L"CCD%d",                           // CoreMapCCD
    L"Domain %lu",                      // CoreMapDomain
    L"Processor group %u",              // CoreMapPGroup
    L"Unassigned - %d logical processors - no cache domain",  // CoreMapUnassigned
    L"Legend",                          // CoreMapLegend
    L"Selected - filled and ringed",    // CoreMapLegendSelected
    L"Not selected - outlined only",    // CoreMapLegendNotSelected
    L"Parked by Windows - diagonal hatch (a mask over parked cores does nothing)",  // CoreMapLegendParked
    L"Excluded or absent - dimmed and struck through",  // CoreMapLegendExcluded
    L"No CPU topology available.",       // CoreMapNoTopology
    L"Hover a cell for details",        // CoreMapHoverCell
    L"Absent - no logical processor here",  // CoreMapAbsentCell
    L"LP %lu - core %lu - L3 %s - parked: %s",  // CoreMapReadoutFormat
    L"unknown",                         // CoreMapReadoutUnknown
    L"yes", L"no",                      // CoreMapReadoutYes, CoreMapReadoutNo
    L" core types: ",                   // TopoCoreTypes
    L" logical processors are ",        // TopoLogicalProcessorsAre
    L" are ",                           // TopoAre
    L" core groups: ",                  // TopoCoreGroups
    L" logical processors",             // TopoLogicalProcessors

    // ---- gameprompt.cpp -----------------------------------------------------
    L"Optimize CPU for this game?",     // PromptTitle
    L"Game Optimizer can put ",         // PromptBodyPrefix
    L" on ",                            // PromptBodyMiddle
    L" and keep background apps off those cores.",  // PromptBodySuffix
    L"Apply",                           // PromptBtnApply
    L"Not now",                         // PromptBtnNotNow
    L"Never for this game",             // PromptBtnNever
    L"the game mask",                   // PromptGameMaskFallback

    // ---- gpuwindow.cpp ------------------------------------------------------
    L"Game Optimizer - GPU Assignment", // GpuTitle
    L"Auto-assign GPU for gaming",      // GpuBulkCaption
    L"No GPU information is available.", // GpuPlanNoInfo
    L"Nothing can be moved: %s.",       // GpuPlanNothingCanMove
    L"Games stay on %s.",               // GpuPlanGamesStayOn
    L"Windows' GPU preferences could not all be read, so some assignments may not be shown.",  // GpuPrefsIncomplete
    L"1 running program could not be opened to read its path, so it is not listed and "
    L"cannot be assigned.",             // GpuUnreadableOne
    L"%s running programs could not be opened to read their paths, so they are not listed "
    L"and cannot be assigned.",         // GpuUnreadableMany
    L"Auto-assign GPU for gaming is off while the main GPU is chosen - it only moves background apps off "
    L"that GPU. Tick applications and Assign to put them on the main GPU.",  // GpuStatusMainGpu
    L"Auto-assign GPU for gaming is off because Windows' GPU settings could not all be read, so an application "
    L"pinned to the main GPU might not be recognised. Tick applications by hand to change them.",  // GpuStatusIncompleteScan
    L"Every application that can be moved is already assigned to that GPU.",  // GpuNothingToMove
    L"Double-click a row, or press Space, to tick or untick it.",  // GpuDoubleClickHint
    L"Select a row to see the full path of its program.",  // GpuPathPlaceholder
    L"This tab could not be built completely, so nothing can be changed here.",  // GpuMsgThisTabBroken
    L"Close",                           // GpuBtnClose
    L"Apply",                           // GpuBtnApply
    L"Remove assignment",               // GpuBtnRemove
    L"Select all",                      // GpuBtnSelectAll
    L"Deselect all",                    // GpuBtnClearSelection

    // ---- irqwindow.cpp ------------------------------------------------------
    L"Measure again", L"Copy", L"Close", // IrqBtn*
    L"Interrupts and DPCs per core",    // IrqIntroTitle

    // ---- sponsor.cpp --------------------------------------------------------
    L"Support me on Ko-fi",             // SponsorKofiTitle
    L"@IRP_HongKong",                   // SponsorKofiHandle
    L"Star on GitHub",                  // SponsorGhLabel
    L"link not configured",             // SponsorNoLink
    L"GOAT Cam \u2014 your iPhone,",    // SponsorGoatCopy1
    L"NOW",                             // SponsorGoatNow
    L" your PC\u2019s webcam.",         // SponsorGoatCopy2
    L"GOAT Cam",                        // SponsorGoatName
    L"GOATPROJECT",                     // SponsorDaGoatName
    L"THE PEOPLE\u2019S COMPUTE COMMONS",  // SponsorDaGoatTag
    L"Goat Project - Help fight Cancer, Alzheimer’s, Parkinson’s, COVID-19, Dengue, "
    L"Hepatitis C etc.",                // SponsorDaGoatCopy1
    L"Contribute your idle compute to Earn GOAT.",  // SponsorDaGoatCopy2
    L"IPHONE APP", L"ON THE APP STORE", // SponsorGoatTag1, SponsorGoatTag2
    L"1080p \u00b7 60 fps",             // SponsorOsd
    L"", L"",                           // SponsorCopyLine1, CopyLine2 (filled at runtime)

    // ---- settings.cpp: supplementary ----------------------------------------
    L"Detection confidence: High - the cache domains are clearly distinguishable, so "
    L"the derived masks should be correct as they stand.",  // SettingsConfHigh
    L"Detection confidence: MEDIUM. The cache domains report the same L3 size, so "
    L"which one is \"CCD0\" is a guess, not a measurement. Check the map below and "
    L"edit it if the wrong cores are selected.",  // SettingsConfMedium
    L"Detection confidence: NONE. Only one cache domain was found, so there is no "
    L"CCD split for this tool to use. Only the SMT masks will change anything on this "
    L"machine.",  // SettingsConfNone
    L"Topology: %s, %d cache domain(s), %d logical processors.",  // SettingsTopologyFormat
    L"the game",                        // StatusAutoPinGameFallback
    L"the background mask",             // StatusAutoPinMaskFallback
    L"Active - %d %s above %d%% moved to %s, tagged AUTO above.",  // StatusAutoPinActiveCountFmt
    L"Active - processes above %d%% are being moved to %s.",  // StatusAutoPinActiveMovingFmt
    L"app", L"apps",                    // StatusAppSingular, StatusAppPlural
    L"Heavy apps and their CPU use:",   // SettingsHeavyAppsUse
    L"Kept: ", L"Now: ",                // StatusKeptPrefix, StatusNowPrefix
    L"Logical processors", L"on this machine", L"Cache domains",  // Stat*
    L"Environment", L"Processes",       // SectionEnvironment, SectionProcesses
    L"ACCESS DENIED", L"SOME DENIED",   // PillAccessDenied, PillSomeDenied
    L"AUTO FAILED", L"SOME FAILED",     // PillAutoFailed, PillSomeFailed
    L"DENIED", L"FAILED", L"SWEPT",     // PillDenied, PillFailed, PillSwept
    L"The AMD 3D V-Cache optimizer change did not complete. The current state is "
    L"shown here; see the log for details.",  // MsgVCacheChangeIncomplete
    L"A CPU Set assignment was refused as INVALID, which means the stored CPU Set Ids "
    L"no longer match this machine. Reset the masks to detected, or restart Game "
    L"Optimizer, so the topology is read again.",  // MsgSetIdsMismatch
    L"Some settings were repaired before saving:\r\n\r\n",  // MsgConfigRepairedFmt
    L"The configuration could not be saved.\r\n\r\n",  // MsgConfigSaveFailedFmt
    L"Name for the new profile:",       // DlgNewProfileName
    L"New profile",                     // DlgNewProfileDefault
    L"New name for this profile:",      // DlgRenameProfileName
    L" copy",                           // DlgCopySuffix
    L"This mask is not one of the masks derived for this machine, so there is "
    L"nothing detected to reset it to.",  // DlgMaskNotDerived
    L"Choose the mask to copy first. A new mask starts as a copy of the mask being "
    L"edited.",                         // DlgMaskCopyFirst
    L"Name for the new mask:",          // DlgNewMaskName
    L"The mask name is empty.",         // DlgMaskNameEmpty
    L"A mask with that name already exists. Mask names are compared without regard "
    L"to case.",                        // DlgMaskNameExists
    L"That name belongs to the \"%s\" entry in the mask lists, so a mask cannot be "
    L"called it. Choose a different name.",  // DlgMaskNameBelongsEntryFmt
    L"That name is reserved for the masks Game Optimizer detects on its own (All, "
    L"Cache, Freq, CCD0 and so on, P-cores, E-cores - each of those also has a "
    L"\"no SMT\" form). Choose a different name.",  // DlgMaskNameReserved
    L"Remove the mask \"%s\"?\r\n\r\nNo profile uses it. This cannot be undone once "
    L"the settings are applied.",       // DlgMaskRemoveAskFmt
    L"The mask \"%s\" is still used by ",  // DlgMaskUsedByFmt
    L"this profile:\r\n\r\n",           // DlgMaskUsedByOne
    L"these profiles:\r\n\r\n",         // DlgMaskUsedByMany
    L"\r\nPoint those profiles at another mask first, then remove this one.",  // DlgMaskUsedByTail
    L"Remove the profile \"%s\"?",      // DlgProfileRemoveAskFmt

    // ---- settings.cpp: remaining UI -----------------------------------------
    L"Pick a running process",          // PickerTitle
    L"Game Optimizer - Settings",       // SettingsWindowTitle
    L"The GPU Assignment panel could not be created, so GPU assignments cannot be "
    L"seen or changed on this page. Everything else in Settings still works. See "
    L"GameOptimizer.log in the config folder.",  // GpuPanelCreateFailed
    L"Stop AMD's 3D V-Cache optimizer",           // ChkVCacheStop
    L"Show the AMD 3D V-Cache warning at startup", // ChkVCacheWarn
    L"Also set which GPU CUDA uses",              // ChkCudaGpu
    L"Restore AMD's driver startup setting (requires a restart)",  // BtnVCacheRestore
    L"Poll interval (ms):",             // LblPollInterval
    L"Inspect processes...",            // BtnInspectEllipsis
    L"In this mask",                    // LblInThisMask
    L"Signature  ",                     // LblSignaturePrefix
    L"+%d more auto-pinned",            // MoreAutoPinnedFmt
    L"+%d more swept by extreme mode",  // MoreSweptFmt
    L"%d of %d processors in \"%s\" are currently parked - Windows may ignore this assignment.",  // MaskParkedMajorityFmt
    L"A mask must keep at least one processor. An empty selection is how a mask is "
    L"cleared, not how one is applied, so the last processor was put back.",  // MsgMaskNeedsOneProcessor
    L"The AMD 3D V-Cache driver restore did not complete. See the log for details.",  // MsgVCacheRestoreFailed
    L"AMD's 3D V-Cache driver startup setting has been restored. Restart Windows for "
    L"the change to take effect.",      // MsgVCacheRestoreDone
    L"Restart required",                // TitleRestartRequired
    L"The Run registry value could not be written, so \"Start with Windows\" was not "
    L"changed.",                        // MsgRunValueFailed
    L"% CPU",                           // LblCpuPercent
    L"Executables (*.exe)\0*.exe\0All files (*.*)\0*.*\0",  // DlgExeFilter
    L"Select a game executable",        // DlgSelectExeTitle
    L"What Game Optimizer assigned",    // InspectTitle
    L"This shows what Game Optimizer assigned and what Windows reports back. It "
    L"cannot show where a process is actually running: reading that would mean "
    L"running code inside the process, and this app never injects anything. A "
    L"matching read-back is not proof the assignment took effect - on the machine "
    L"Game Optimizer was developed on, Windows accepted a mask of 16 parked "
    L"processors, echoed all 16 back, and ran the threads on the other CCD "
    L"anyway. The parked and affinity lines are the two things that can prevent a "
    L"mask taking effect.",            // InspectIntro
    L"The engine is not running, so nothing is being governed.",  // InspectEngineNotRunning
    L"No processes are being governed right now, so there is nothing to inspect. "
    L"A profile has to be enabled and its game running before Game Optimizer "
    L"assigns anything.",              // InspectNothingGoverned
    L"Paused by Game Optimizer\r\n",    // InspectSectionPausedByUs
    L"%d of %d",                        // InspectSuspendCountFmt
    L"unknown",                         // InspectSuspendUnknown
    L"paused from the tray",            // InspectPausedFromTray
    L"paused while %s was in front",    // InspectPausedWhileFmt
    L"%s (pid %lu) - profile %s; %s; threads suspended: %s; priority: %s\r\n",  // InspectGameLineFmt
    L"Pause notice\r\n",                // InspectSectionPauseNotice
    L"Core 0 driver interrupts\r\n",    // InspectSectionCore0
    L"DPC+IRQ %d%% (%d IRQ/s)\r\n",     // InspectDpcLineFmt
    L"Game moved off Core 0 (stays until the game exits)\r\n",  // InspectGameMovedOffCore0
    L"Extreme game mode\r\n",           // InspectSectionExtreme
    L"Game priority: raised to High\r\n",  // InspectGamePriorityRaised
    L"Background apps lowered to Normal priority: %d\r\n",  // InspectBackgroundLoweredFmt
    L"(unnamed)",                       // InspectUnnamed
    L"%s (pid %lu)\r\n",                // InspectProcHeaderFmt
    L"    Suspended: %s\r\n",           // InspectSuspendedLineFmt
    L"    Priority: %s\r\n",            // InspectPriorityLineFmt
    L"    Mask for this process: none - this process is being cleared.\r\n\r\n",  // InspectMaskNone
    L"    Mask for this process: \"%s\" (not in the saved config; nothing applied).\r\n\r\n",  // InspectMaskMissingFmt
    L"    Mask for this process: \"%s\" (%d processors)\r\n",  // InspectMaskLineFmt
    L"    Moved by Extreme game mode: base mask \"%s\" without Core 0.\r\n",  // InspectExtremeMovedFmt
    L"    Not applied: the process is elevated or protected, so nothing was assigned.\r\n",  // InspectNotApplied
    L"    Read-back: could not open the process (access denied, or it has exited).\r\n",  // InspectReadbackOpenFailed
    L"    Read-back: Windows reports the same %d ids Game Optimizer assigned.\r\n",  // InspectReadbackMatchFmt
    L"    Read-back: Windows reports no default CPU sets; none assigned now.\r\n",  // InspectReadbackNone
    L"    Read-back: Windows reports %d other ids; something else changed its CPU sets.\r\n",  // InspectReadbackOtherFmt
    L"    Parked: all %d of this mask's processors are parked; Windows may ignore it.\r\n",  // InspectParkedAllFmt
    L"    Parked: %d of this mask's %d processors are parked; Windows may ignore it.\r\n",  // InspectParkedSomeFmt
    L"    Parked: none of this mask's %d processors are parked right now.\r\n",  // InspectParkedNoneFmt
    L"    Affinity mask: not readable for this process.\r\n",  // InspectAffinityUnreadable
    L"    Affinity mask: restricted by something else to %s of %s.\r\n",  // InspectAffinityRestrictedFmt
    L"    Windows puts an affinity mask above CPU Sets, so this can defeat the mask.\r\n",  // InspectAffinityDefeatNote
    L"    Affinity mask: none set - the process may use the whole machine.\r\n",  // InspectAffinityNone
    L"A matching read-back confirms the assignment was STORED; it is not evidence "
    L"that the scheduler is honoring it.\r\n",  // InspectMatchCaveat

    // ---- envwarning.cpp ------------------------------------------------------
    L"Game Optimizer - Environment",     // EnvWarnTitle
    L"Don't show this again",            // EnvWarnDontShowAgain
    L"Needs attention",                  // EnvWarnPillAttention
    L"For information",                  // EnvWarnPillInfo
    L"AMD 3D V-Cache",                   // EnvWarnHeadVCache
    L"The AMD 3D V-Cache optimizer change did not complete. See the log for details.",  // EnvWarnVCacheChangeFailed

    // ---- settings_environment.h: remaining prefixes --------------------------
    L"AMD 3D V-Cache Performance Optimizer: ",  // EnvVCachePrefix
    L"AMD 3D V-Cache Performance Optimizer service (amd3dvcacheSvc): ",  // EnvVCacheServicePrefix
    L", start type ",                    // EnvStartTypeWord
    L"It normally parks the non-cache CCD while a game is running. While that CCD "
    L"is parked, a background mask pointing at it is effectively inert.",  // EnvVCacheRunningEffect

    // ---- coremap.cpp: panel header detail and family tags --------------------
    L" - %d logical processors",         // CoreMapLogicalProcessorsSuffix
    L"no domain",                        // CoreMapTagNoDomain
    L"cache",                            // CoreMapTagCache
    L"freq",                             // CoreMapTagFreq
    L"perf",                             // CoreMapTagPerf
    L"eff",                              // CoreMapTagEff
    L"class",                            // CoreMapTagClass
    L"ccd",                              // CoreMapTagCcd
    L"all",                              // CoreMapTagAll
    L"domain",                           // CoreMapTagDomain

    // ---- settings_warning.h: remaining wording --------------------------------
    L"Warning: all %s processors in \"%s\" are currently parked. ",  // WarnParkedPrefixFmt
    L"The running AMD 3D V-Cache optimizer (amd3dvcacheUser.exe) is the likely cause. ",  // WarnParkedAgentCause
    L" Stopping the AMD service also stops this agent, and takes effect immediately. "
    L"Windows can accept assignments to that CCD and then ignore them.",  // WarnParkedAgentAfterEffect
    L"AMD's 3D V-Cache optimizer service or driver is running, but the part that "
    L"actively steers (amd3dvcacheUser.exe) is not, so this is probably not coming "
    L"from the optimizer. A BIOS option can park a CCD below the operating system. "
    L"Look for a game-aware or adaptive CCD parking setting - not the CCD or SMT "
    L"controls that disable a CCD at boot, which are a different feature. Windows can "
    L"accept assignments to a parked CCD and then ignore them.",  // WarnParkedServiceCause
    L"AMD's 3D V-Cache optimizer is installed, and neither its service nor its driver "
    L"is running, so nothing on the Windows side explains this. A BIOS option can "
    L"park a CCD below the operating system. Look for a game-aware or adaptive CCD "
    L"parking setting - not the CCD or SMT controls that disable a CCD at boot, "
    L"which are a different feature. Windows can accept assignments to a parked CCD "
    L"and then ignore them.",  // WarnParkedPresentCause
    L"Windows can accept an assignment to a fully parked mask and then ignore "
    L"it - the process keeps running elsewhere.",  // WarnParkedGenericTail
    L"(name unreadable)",                // NameUnreadable
    L" and %s more",                     // ListMoreFmt
    L"the background mask",              // BackgroundMaskFallback
    L" process",                         // ExtremeProcessOne
    L" processes",                       // ExtremeProcessMany
    L" in %s app: ",                     // ExtremeInAppsOne
    L" in %s apps: ",                    // ExtremeInAppsMany
    L" and %s more app",                 // ExtremeMoreAppsOne
    L" and %s more apps",                // ExtremeMoreAppsMany

    // ---- main.cpp: remaining notifications ------------------------------------
    L"%s is now managed on %s.",         // NotifyGameManagedFmt
    L"\n\nDetail: ",                     // MsgStartupDetailPrefix
    L"unknown exception during startup", // MsgStartupUnknownException

    // ---- irq_policy.h ----------------------------------------------------------
    L"This machine is in scope for the readings below.",  // IrqRefusalNone
    L"This machine reports more than one processor group. The values this page "
    L"decodes address one group only, so it cannot describe this machine "
    L"correctly.",                       // IrqRefusalMultiGroup
    L"This machine has more than 64 logical processors. The values this page "
    L"decodes cannot name a processor above 63, so it cannot describe this "
    L"machine correctly.",               // IrqRefusalTooManyProcessors
    L"This machine numbers its processors in a way this page has never been "
    L"tested against, so it cannot be sure which bit means which processor. It "
    L"will not guess.",                  // IrqRefusalProcessorNumbering
    L"Windows did not give this page the per-processor counters it needs, so "
    L"there is nothing to measure. Running lodctr /R from an administrator "
    L"command prompt rebuilds them.",    // IrqRefusalCountersUnavailable
    L"This machine is out of scope for a reason this page has no sentence for.",  // IrqRefusalUnknown
    L"no processors",                    // IrqNoProcessors
    L"processor",                        // IrqProcessorOne
    L"processors",                       // IrqProcessorMany
    L"CPUs %s (%s %s)",                  // IrqCpuListWithCountFmt
    L"This page could not read this device's interrupt keys. That is not the "
    L"same as there being nothing in them - it means the read failed.",  // IrqAgreementUnreadable
    L"Nothing on this device names a processor set. Windows places its "
    L"interrupts by its own default.",    // IrqAgreementNeitherPresent
    L"A policy on this device names %s. Windows has recorded no target set of its own for it.",  // IrqAgreementPolicyOnlyFmt
    L"This device carries no interrupt affinity policy, and Windows has "
    L"recorded a target set of its own naming %s. That set was written by "
    L"Windows, not by any policy on this device.",  // IrqAgreementTargetOnlyFmt
    L"The policy on this device and the target set Windows recorded for it "
    L"name the same processors: %s.",     // IrqAgreementAgreeFmt
    L"THESE TWO DISAGREE. The policy on this device names %s, and the target set "
    L"Windows recorded for it names %s. The policy is what somebody asked for; "
    L"the target set is what Windows wrote down. This page cannot tell you which "
    L"of them the hardware is following.",  // IrqAgreementDisagreeFmt
    L"This page has no sentence for the state these two keys are in.",  // IrqAgreementUnknown
    L"Not set. Windows chooses this device's interrupt processors.",  // IrqPolicyNotSet
    L"Set to %s. That is what the registry holds; it is not a statement about where "
    L"interrupts land.",                 // IrqPolicySetFmt
    L"This page could not read this device's interrupt policy. That is not the "
    L"same as there being none - it means the read failed.",  // IrqPolicyUnreadable
    L"This page has no sentence for this device's interrupt policy.",  // IrqPolicyUnknown
    L"the group your game is assigned to",  // IrqGameGroupLive
    L"this machine's default game group - no game is running right now",  // IrqGameGroupDefault
    L"a group this page could not identify",  // IrqGameGroupUnknown
    L"a group this page has no phrase for",  // IrqGameGroupFallback
    L"Windows CPU Sets move THREADS. A driver's deferred procedure call is not a thread - "
    L"it runs above every thread and interrupts whatever is on its processor. So when a "
    L"processor inside your game's group is spending its time on DPCs and on interrupt "
    L"service, moving processes around cannot reach it.\r\n"
    L"\r\n"
    L"This page only measures. It reads the per-processor counters Windows already "
    L"publishes, and it reads each PCI device's interrupt keys out of the registry. It "
    L"writes nothing, it changes nothing, and it asks for no administrator approval.\r\n"
    L"\r\n"
    L"Three things it cannot do. It cannot name the driver that owns a DPC - Windows does "
    L"not expose that to an ordinary program, and naming one needs a kernel trace, which "
    L"LatencyMon and Windows Performance Recorder can take. It cannot measure your game; "
    L"nothing on this page looks at a game at all. And it has never been shown - not here, "
    L"and not by the measurements this page was built on - that a high DPC percentage on "
    L"one processor changes anything you would notice while playing. A number on this page "
    L"is a number about your machine, not a verdict about your session.\r\n"
    L"\r\n"
    L"On the machine this was developed on, an interrupt affinity policy was written by "
    L"hand onto one graphics adapter and the DPC time did not move. The readout below is "
    L"why that is worth seeing: Windows keeps its OWN target set beside the policy, and on "
    L"that machine the two named different processors. So this page shows you both, and "
    L"says so when they disagree.",      // IrqBenchIntro
    L"Interrupts and DPCs",              // IrqCardHeading
    L"CPU Sets move threads. A driver's deferred procedure call is not a thread - it "
    L"runs above every thread on its processor - so the processor assignment this "
    L"window makes cannot move one. This opens a read-only readout of where interrupt "
    L"and DPC time is landing on this machine. It measures; it changes nothing.",  // IrqCardLine
    L"Interrupt readout...",             // IrqCardButton
    L"PCI devices, read-only. This page does not know which device owns the interrupt "
    L"time above and does not rank them - a ranking would be a guess dressed as a "
    L"measurement.",                    // IrqDeviceHeading
    L"No present PCI device could be enumerated, so there is nothing to read. The "
    L"per-processor measurements above do not depend on this list.",  // IrqNoDevices
    L"Windows chooses",                  // IrqWindowsChooses
    L"could not be read",                // IrqUnreadableColumn
    L"not recorded",                     // IrqNotRecorded
    L"not set",                          // IrqNotSet
    L"Collecting. The first collection primes the counters and is thrown away, and a "
    L"processor's figures appear once it has %s valid samples.",  // IrqNotStartedFmt
    L"collecting...",                    // IrqCollectingCell
    L"CPU %s spent %s% of the capture on DPCs and %s% on interrupt service (DPC range "
    L"%s-%s% over %s samples). It is in ",  // IrqHotCoreLeadFmt
    L". %s of the %s processors in that group stayed at or under %s%.",  // IrqHotCoreTailFmt
    L"Nothing in the game's group is above %s% of interrupt and DPC time together. "
    L"The highest is CPU %s at %s%.",    // IrqNoHotCoreFmt
    L"CPU %s spent %s% of the capture on DPCs and %s% on interrupt service. It is NOT in ",  // IrqHotCoreOutsideLeadFmt
    L", so it is outside the processors this page would warn about.",  // IrqHotCoreOutsideTail
    L"No processor in ",                 // IrqNoGroupMeasuredLead
    L", returned enough valid samples to report. That is not the same as those "
    L"processors being idle.",           // IrqNoGroupMeasuredTail
    L"CPU %s - not measured. Fewer than %s valid samples were returned for it. "
    L"That is not the same as 0.00%.",   // IrqNotMeasuredFmt
    L"Check this yourself: Get-Counter '\\Processor Information(*)\\% DPC Time',"
    L"'\\Processor Information(*)\\% Interrupt Time' -SampleInterval 1 -MaxSamples ",  // IrqReproLead
    L" - an instance named \"0,3\" is CPU 3 in processor group 0. This page throws away "
    L"the first collection, because a rate counter has nothing to compare against yet, "
    L"and averages the remaining ",      // IrqReproMiddle
    L".",                                 // IrqReproTail
    L"Measuring %s of %s...",            // IrqMeasuringFmt
    L"Measured against ",                // IrqMeasuredAgainst

    // ---- irqwindow.cpp ---------------------------------------------------------
    L"This page could not work out which processors your game's group holds, so it "
    L"cannot say whether anything below is inside it.",  // IrqGroupUnknown
    L" Windows reports a problem with this device (code ",  // IrqDeviceProblemPrefix
    L"), so its readings may not describe a device that is running.",  // IrqDeviceProblemSuffix
    L"Interrupt and DPC readout\r\n=========================\r\n\r\n",  // IrqReportTitle
    L"\tin the game's group",            // IrqInGroupReport
    L"CPU ",                             // IrqReportCpuPrefix
    L"\tISR ",                           // IrqReportIsrPrefix
    L"\tDPC ",                           // IrqReportDpcPrefix
    L"\tDPC range ",                     // IrqReportDpcRangePrefix
    L" samples",                         // IrqReportSamplesSuffix
    L"\r\n\tMessageNumberLimit: ",       // IrqReportLimitPrefix
    L"\r\n\tAffinity Policy: ",          // IrqReportPolicyPrefix
    L" (DevicePolicy ",                  // IrqReportDevicePolicyPrefix
    L")",                                // IrqReportDevicePolicySuffix
    L"\r\n\tAffinity Policy - Temporal: ",  // IrqReportTemporalPrefix
    L" (TargetGroup ",                   // IrqReportTargetGroupPrefix
    L")",                                // IrqReportTargetGroupSuffix
    L"Interrupt and DPC time, per processor",  // IrqHeadingCore
    L"Processor", L"Interrupt", L"DPC", L"DPC range", L"Group",  // IrqCol*
    L"PCI devices",                      // IrqHeadingDevices
    L"Device", L"Message limit", L"Policy", L"Windows target",  // IrqColDevice..IrqColWindowsTarget
    L"CPU ",                             // IrqCellCpuPrefix
    L"not measured",                     // IrqCellNotMeasured
    L"in the game's group",              // IrqCellInGroup
    L"ISR ",                             // IrqCellIsrPrefix
    L"DPC ",                             // IrqCellDpcPrefix
    L"Copy measurement",                 // IrqCopyCaption
    L"Copied",                           // IrqCopied
    L"Clipboard refused",                // IrqClipboardRefused
    L" without Core 0, moved by Extreme game mode",  // IrqExtremeGroupSuffix
    L"Game Optimizer - Interrupt and DPC readout",  // IrqWindowTitle

    // ---- gpuwindow.cpp + gpu_rows.h ------------------------------------------
    L"Windows: power saving",            // GpuNameWindowsPowerSaving
    L"Windows: high performance",        // GpuNameWindowsHighPerformance
    L"could not be read",                // GpuNameUnreadable
    L"lost its GPU when it updated",     // GpuRowNoteLost
    L" - was on ",                       // GpuRowNoteWasOnPrefix
    L"Main GPU: ",                       // GpuMainGpuPrefix
    L" (main GPU)",                      // GpuMainGpuSuffix
    L"another GPU",                      // GpuAnotherGpu
    L"   (a game in your profiles)",     // GpuTagProfileGame
    L"   (Windows or excluded - not moved automatically)",  // GpuTagSystem
    L"Assign ticked apps to:",           // GpuAssignLabel
    L"Assign",                           // GpuBtnAssign
    L"Back",                             // GpuBtnBack
    L"its automatic selection is no longer safe after reading Windows' GPU settings again; "
    L"review the row and tick it by hand to change it",  // GpuRefuseAutoUnsafe
    L"Nothing was changed.\r\n\r\nThe GPU shown beside \"Assign ticked apps to\" could not be "
    L"confirmed. Choose the GPU again, then tick the applications again.",  // GpuMsgTargetLost
    L"\r\n    and %s more - every one is in GameOptimizer.log",  // GpuListedMoreFmt
    L"its GPU assignment was left in place: ",  // GpuCudaLeftInPlacePrefix
    L"not tried: NVIDIA's settings could not be finished for an application before it",  // GpuCudaNotFinished
    L"its CUDA setting was taken out, but the record of it could not be updated",  // GpuCudaTakenOutRecordFailed
    L"its CUDA setting was put back, but the record of it could not be updated",  // GpuCudaPutBackRecordFailed
    L"its GPU assignment was left in place because which GPU CUDA uses could not be put back "
    L"for it",                           // GpuCudaLeftBecauseNotPutBack
    L"its CUDA setting was not changed, but the record still names it; Remove assignment will "
    L"report that as a change somebody else made",  // GpuCudaNotChangedRecordStillNames
    L"changed, but its previous value could not be added to the restore file",  // GpuChangedUnrecorded
    L"not tried: the restore file could not be started",  // GpuRefuseRestoreNotStarted
    L"Nothing was changed.\r\n\r\nThe restore file could not be started in %s, and nothing is "
    L"written without one.\r\n\r\nNot tried:",  // GpuMsgRestoreNotStartedFmt
    L"Not written:",                     // GpuHeadingNotWritten
    L"Not removed:",                     // GpuHeadingNotRemoved
    L"Nothing to remove, nothing written:",  // GpuHeadingNothingToRemove
    L"Windows' own GPU preference was already set, nothing written:",  // GpuHeadingAlreadySet
    L"Written, but not confirmed:",      // GpuHeadingWrittenUnconfirmed
    L"Changed, but not confirmed:",      // GpuHeadingChangedUnconfirmed
    L"Not tried:",                       // GpuHeadingNotTried
    L"\r\n\r\nThe application whose GPU setting or automatic-selection eligibility changed is unticked, "
    L"and the list is read again when this message closes. Tick it again to change it.",  // GpuChangedListedOne
    L"\r\n\r\nThe applications whose GPU setting or automatic-selection eligibility changed are unticked, "
    L"and the list is read again when this message closes. Tick one again to change it.",  // GpuChangedListedMany
    L"%s of %s assigned to %s.",         // GpuMsgAssignedFmt
    L"%s of %s assignment removed.",     // GpuMsgRemovedOne
    L"%s of %s assignments removed.",    // GpuMsgRemovedMany
    L"\r\n\r\nRestart those applications for the change to take effect. A running "
    L"application keeps the GPU it started on.",  // GpuRestartApps
    L" The same is true of which GPU CUDA uses: NVIDIA reads that when an application "
    L"starts as well.",                  // GpuRestartCuda
    L"\r\n\r\nThose applications return to Windows' default GPU choice the next time "
    L"they start.",                      // GpuRemoveReturnDefault
    L"the graphics adapters could not be read",  // GpuErrAdaptersUnreadable
    L"Some applications were left unticked because another version's GPU setting could not be read. "
    L"Auto-assign GPU for gaming also leaves main-GPU pins alone. Review the applications and tick them by hand "
    L"to change them.",                  // GpuNothingToMovePossiblePins
    L"Every application that can be moved is already assigned to that GPU or pinned to the main GPU. Auto-assign "
    L"GPU for gaming leaves applications pinned to the main GPU where they are.",  // GpuNothingToMovePinned
    L"1 app lost its GPU assignment after an update. It is listed first, marked in amber - tick it "
    L"and Assign to put it on the GPU chosen above.",  // GpuIsolateDriftedOne
    L"%s apps lost their GPU assignment after an update. They are listed first, marked in amber - tick them "
    L"and Assign to put them on the GPU chosen above.",  // GpuIsolateDriftedManyFmt
    L"1 background app can be moved to the GPU chosen above.",  // GpuIsolateMovableOne
    L"%s background apps can be moved to the GPU chosen above.",  // GpuIsolateMovableManyFmt
    L"Removing ",                        // GpuRunRemoving
    L"Assigning ",                       // GpuRunAssigning
    L" of ",                             // GpuRunOf
    L" NVIDIA's settings are saved once for each application, so this takes a moment.",  // GpuRunCudaNotice
    L"1 app lost its GPU assignment after an update. Choose a GPU above to assign it again.",  // GpuLostCanChooseOne
    L"%s apps lost their GPU assignment after an update. Choose a GPU above to assign them again.",  // GpuLostCanChooseManyFmt
    L"1 app lost its GPU assignment after an update. No GPU is available to assign it to right now.",  // GpuLostNoGpuOne
    L"%s apps lost their GPU assignment after an update. No GPU is available to assign them to right now.",  // GpuLostNoGpuManyFmt
    L"not assigned",                     // GpuRowNotAssigned
    L"unknown GPU",                      // GpuRowUnknownGpu
    L" -> running on ",                  // GpuRowRunningOnSuffix

    // ---- gpu_edit.h ----------------------------------------------------------
    L" (error %s)",                      // GpuEditErrorSuffixFmt
    L"it changed after it was read, so it was left alone",  // GpuEditRefusedChanged
    L"it could not be read again to check that nothing had changed, so it was left alone",  // GpuEditRefusedCheckUnreadable
    L"Windows cancelled the change (error 6704) - most likely another program changed Windows' GPU "
    L"settings at the same moment - so it was left alone",  // GpuEditRefusedNotCommitted6704
    L"Windows did not complete the change%s, so it was left alone",  // GpuEditRefusedNotCommittedFmt
    L"Windows could not start a protected change%s, so it was left alone",  // GpuEditRefusedUnavailableFmt
    L"another version of it may now be pinned to the main GPU, or Windows' GPU settings could not all "
    L"be read again, so it was left alone; tick it by hand to change it anyway",  // GpuEditRefusedNoLongerAllowed
    L"Windows refused the change%s, so it was left alone",  // GpuEditRefusedDefaultFmt
    L"not tried: the restore file could not record the change before it, so nothing more was changed",  // GpuEditStopRestore
    L"it has no GPU assignment to remove, so nothing was written",  // GpuEditNoAssignmentToRemove
    L"it already has exactly that setting, so nothing was written",  // GpuEditAlreadyExactly
    L"changed, but it could not be read back",  // GpuEditChangedUnreadableBack
    L"changed, but a different value reads back",  // GpuEditChangedDifferentBack
    L"not tried: which GPU CUDA uses was changed for an application before it and could not be put "
    L"back, so nothing more was changed",  // GpuEditStopCudaNotPutBack
    L"its current value could not be read, so it was left alone",  // GpuEditRefusedPrepareUnreadable
    L"its GPU setting changed after the list was shown, so it was left alone",  // GpuEditRefusedPrepareChanged
    L"its current value is in a form this does not edit, so it was left alone",  // GpuEditRefusedPrepareNotEditable
    L"An earlier GPU change left its record behind: Game Optimizer stopped while it was writing, or "
    L"could not delete the record when it finished.",  // GpuEditNoticeOne
    L"%s earlier GPU changes left their records behind: Game Optimizer stopped while it was writing, "
    L"or could not delete a record when a change finished.",  // GpuEditNoticeManyFmt
    L"Its restore file lists what it changed - open it to put those values back:",  // GpuEditNoticeRestoreLists
    L"An application it changed in the moment before it stopped may be missing from that file; that "
    L"application's previous value is in:",  // GpuEditNoticeMissingFromFile
    L"It left a restore file that could not be checked as complete, so do not open it:",  // GpuEditNoticeUncheckedRestore
    L"The previous value of every application it planned to change is in:",  // GpuEditNoticePreviousValueEvery
    L"It wrote no restore file, so it most likely changed nothing. If it changed an application in "
    L"the moment before it stopped, that application's previous value is in:",  // GpuEditNoticeNoRestore
    L"and %s more in the same folder.",  // GpuEditNoticeMoreFmt
    L"A .pending file is not a restore file and cannot be imported: it also lists applications that "
    L"were never changed - do not rename it or edit it into one. Do not open an older restore file "
    L"from the same folder to undo this. Delete each .pending file once you no longer need it.",  // GpuEditNoticePendingExplained
    L"\r\n\r\nThe previous values of the applications that changed were saved to:\r\n    %s"
    L"\r\nOpening that file puts those values back as they were before this change.",  // GpuEditRestoreSavedFmt
    L"\r\n\r\nMissing from that file, so nothing more was changed after it:",  // GpuEditRestoreMissingFmt
    L"\r\n\r\nNo restore file could be written, so nothing more was changed after this:",  // GpuEditRestoreNoFileFmt
    L"\r\n\r\nThe record of every planned value was kept at:\r\n    %s",  // GpuEditRestoreKeptAtFmt
    L"\r\nIt cannot be opened as a restore file; the previous value of each application named just "
    L"above is in it.",                   // GpuEditRestoreCannotOpenPrev
    L"\r\nIt cannot be opened as a restore file. Delete it once you no longer need it.",  // GpuEditRestoreCannotOpenDelete
    L"Assign %s application to %s?",      // GpuEditAssignConfirmOneFmt
    L"Assign %s applications to %s?",     // GpuEditAssignConfirmManyFmt
    L"This writes Windows' own per-application GPU preference for each one that does not already "
    L"have it, and keeps the previous value of each one it changes in a restore file. It takes "
    L"effect the next time each application starts. Remove assignment later returns an application "
    L"to Windows' default GPU choice.",   // GpuEditAssignExplain
    L"%s is the main GPU, where your games run: these applications will share it with them.",  // GpuEditAssignMainGpuFmt
    L"%s is an integrated GPU. Some applications can overload it - for example a browser showing a "
    L"3D model - and run slowly.",        // GpuEditAssignIntegratedFmt
    L"%s of them already has another GPU setting; it is replaced.",  // GpuEditAssignReplacingOneFmt
    L"%s of them already have another GPU setting; those are replaced.",  // GpuEditAssignReplacingManyFmt
    L"Remove the GPU assignment from %s application?",  // GpuEditRemoveConfirmOneFmt
    L"Remove the GPU assignment from %s applications?",  // GpuEditRemoveConfirmManyFmt
    L"Each returns to Windows' default GPU choice the next time it starts, and the previous value "
    L"of each one it changes is kept in a restore file. Ticked applications with no assignment are "
    L"left alone.",                       // GpuEditRemoveExplain

    // ---- gpu_cuda.h ----------------------------------------------------------
    L"this computer has no NVIDIA driver to ask",  // CudaNoNvidiaDriver
    L"NVIDIA's driver does not list that card",  // CudaNoNvidiaGpuForKey
    L"two NVIDIA cards report the same id, so they cannot be told apart",  // CudaAmbiguousIdenticalCards
    L"NVIDIA's driver gave no name for the other card",  // CudaNoIdForGpu
    L"NVIDIA's driver gave more than one name for the other card",  // CudaSeveralIdsForGpu
    L"there are more than two NVIDIA cards, which this cannot set yet",  // CudaSeveralToExclude
    L"NVIDIA's own settings could not be opened",  // CudaSessionRefused
    L"NVIDIA already keeps a settings entry for a program with that file name and that entry could "
    L"not be named, so set which GPU CUDA uses for it in NVIDIA Control Panel",  // CudaNameAlreadyInUse
    L"an NVIDIA settings entry already carries the name Game Optimizer gives its own, and Game "
    L"Optimizer has no record of making it",  // CudaProfileNameTaken
    L"an NVIDIA settings entry for it could not be made",  // CudaProfileNotCreated
    L"this NVIDIA driver offers no way to take a settings entry away again, so Game Optimizer made "
    L"none for it",                       // CudaNoWayToUndo
    L"this NVIDIA driver offers no way to list which settings an entry holds, so Game Optimizer "
    L"could never safely take one away again and made none for it",  // CudaNoWayToListSettings
    L"NVIDIA refused the change",         // CudaSettingNotWritten
    L"the NVIDIA settings entry for it holds other settings too, and NVIDIA refused to take Game "
    L"Optimizer's own CUDA setting out of it",  // CudaSettingNotRemoved
    L"NVIDIA's driver would not list which settings its entry for it holds, so Game Optimizer could "
    L"not tell whether taking that entry away would take somebody else's settings too",  // CudaSettingsUnknown
    L"NVIDIA's settings entry for it does not hold Game Optimizer's own CUDA setting of its own - "
    L"the value read back comes from NVIDIA's general settings - so the entry was left exactly as "
    L"it is",                             // CudaSettingNotOurs
    L"NVIDIA's own settings could not be saved",  // CudaNotSaved
    L"NVIDIA's driver would not say which GPU CUDA uses for it now",  // CudaCouldNotRead
    L"NVIDIA's driver would not say whether it already has settings of its own for it",  // CudaCouldNotLookUp
    L"NVIDIA's driver would not list every program that shares its settings",  // CudaMembershipUnknown
    L"the note of what Game Optimizer changed could not be read",  // CudaRecordUnreadable
    L"the note of what Game Optimizer changed is damaged",  // CudaRecordUnusable
    L"NVIDIA now keeps its settings under a different entry than the note names",  // CudaRecordedProfileChanged
    L"something else has changed which GPU CUDA uses for it since, so it was left alone",  // CudaChangedSinceWritten
    L"the NVIDIA settings entry Game Optimizer made for it could not be taken away again",  // CudaProfileNotRemoved
    L"the note Game Optimizer keeps for it could not be written, so which GPU CUDA uses was left as "
    L"it was",                            // CudaNotRecorded
    L"NVIDIA saved the change, and it did not read back",  // CudaNotConfirmed
    L"which GPU CUDA uses was changed for it, and the change could not be taken back out",  // CudaNotUndone
    L"NVIDIA keeps which GPU CUDA uses for it in its own settings entry \"%s\"",  // CudaManagesBaseFmt
    L", which Game Optimizer has no record of making",  // CudaManagesNoRecord
    L", which covers 1 other program as well",  // CudaManagesOneOther
    L", which covers %s other programs as well",  // CudaManagesManyOtherFmt
    L", so Game Optimizer left it alone; set that entry in NVIDIA Control Panel",  // CudaManagesSuffix
    L"NVIDIA already keeps which GPU CUDA uses for a program with that file name in its own settings "
    L"entry \"%s\"",                      // CudaNameInUseBaseFmt
    L"NVIDIA's driver would not list every program that shares its settings entry \"%s\", so Game "
    L"Optimizer left it alone; set that entry in NVIDIA Control Panel",  // CudaMembershipLineFmt
    L"NVIDIA still keeps a settings entry named \"%s\" for it, which Game Optimizer has no note of "
    L"making, so Game Optimizer left it alone and the GPU assignment was removed anyway; set or "
    L"remove that entry in NVIDIA Control Panel",  // CudaOrphanLineFmt
    L" - Game Optimizer keeps it as %s in %s, and a file named gpu-cuda-before-*.txt in that folder "
    L"counts as a note it cannot read; move any gpu-cuda-before-*.txt file out of that folder, keep "
    L"%s where it is, and try again",     // CudaRecordPlaceFmt
    L"This also asks NVIDIA to use %s for the CUDA work of any of them that use CUDA. Game Optimizer "
    L"only does that through a settings entry of its own, so a program NVIDIA already keeps its own "
    L"settings for - Chrome, Edge and others - is left to NVIDIA Control Panel. The result says "
    L"which ones changed.",               // CudaConfirmLineFmt
    L"Nothing is removed at all: %s. Game Optimizer does not take a GPU assignment away while the "
    L"NVIDIA settings entry it made for it has to stay, because that would leave no way back. Try "
    L"again when it can.",                // CudaRestoreBlockedFmt
    L"This also takes away the NVIDIA settings entry Game Optimizer made for %s of them, so which GPU "
    L"CUDA uses goes back to what it was before. The result says which ones changed.",  // CudaRestoreConfirmFmt
    L" Game Optimizer does that whether or not \"Also set which GPU CUDA uses\" is ticked, so a change "
    L"it made can always be undone.",     // CudaRestoreSettingOff
    L"\r\n\r\nWhich GPU CUDA uses was not changed for any of them: %s.",  // CudaApplyWholeFmt
    L"\r\n\r\n%s of them will use %s for CUDA as well.",  // CudaApplyChangedFmt
    L"\r\n\r\n%s already used it for CUDA, so nothing was written there.",  // CudaApplyAlreadyOneFmt
    L"\r\n\r\n%s already used it for CUDA, so nothing was written for those.",  // CudaApplyAlreadyManyFmt
    L"\r\n\r\nWhich GPU CUDA uses was changed and could NOT be put back for:%s"
    L"\r\nNothing after that was tried, for the GPU setting or for CUDA.",  // CudaUnresolvedHeadFmt
    L" What Game Optimizer made for each one is in:\r\n    %s"
    L"\r\nRemove assignment reads that file and can try again.",  // CudaUnresolvedRecordFmt
    L"\r\n\r\nWhich GPU CUDA uses was not changed for:%s",  // CudaApplyRefusedFmt
    L"\r\n\r\nThe NVIDIA settings entries Game Optimizer made are listed in:\r\n    %s"
    L"\r\nRemove assignment reads that file and takes them away again.",  // CudaApplyRecordFmt
    L"\r\n\r\nWhich GPU CUDA uses was not put back for any of them: %s, so no GPU assignment was "
    L"removed either.",                   // CudaRemoveWholeFmt
    L"\r\n\r\nWhich GPU CUDA uses was put back for %s of them.",  // CudaRemoveChangedFmt
    L"\r\n\r\n%s of them no longer has NVIDIA settings of its own, so there was nothing to put back.",  // CudaRemoveAlreadyOneFmt
    L"\r\n\r\n%s of them no longer have NVIDIA settings of their own, so there was nothing to put back.",  // CudaRemoveAlreadyManyFmt
    L"\r\n\r\n%s of those had other NVIDIA settings in the same entry, so only Game Optimizer's own "
    L"CUDA setting was taken out of it and the entry itself was left standing. Game Optimizer still "
    L"notes that entry as one it made, so assigning that application again can use it.",  // CudaRemoveKeptEntryOneFmt
    L"\r\n\r\n%s of those had other NVIDIA settings in the same entry, so only Game Optimizer's own "
    L"CUDA setting was taken out of each and those entries were left standing. Game Optimizer still "
    L"notes those entries as ones it made, so assigning those applications again can use them.",  // CudaRemoveKeptEntryManyFmt
    L"\r\n\r\n%s of them already had nothing of Game Optimizer's in its NVIDIA settings entry, so "
    L"there was nothing to put back and that entry was left alone.",  // CudaRemoveNothingOfOursOneFmt
    L"\r\n\r\n%s of them already had nothing of Game Optimizer's in their NVIDIA settings entries, so "
    L"there was nothing to put back and those entries were left alone.",  // CudaRemoveNothingOfOursManyFmt
    L"\r\n\r\n%s of them never had their CUDA GPU changed here, so there was nothing to put back.",  // CudaRemoveNoRecordFmt
    L"\r\n\r\nGame Optimizer has no note of changing which GPU CUDA uses for the applications below, "
    L"and NVIDIA still holds a settings entry named for Game Optimizer for each of them. Nothing was "
    L"done to those entries:%s",          // CudaRemoveOrphanFmt
    L"\r\n\r\nWhich GPU CUDA uses was not put back for the applications below, so their GPU "
    L"assignment was left in place and Remove assignment can try again:%s",  // CudaRemoveRefusedFmt
    L"\r\n\r\nPut back, but the record of it could not be updated, so Remove assignment may try these "
    L"again:%s",                          // CudaRemoveUnrecordedFmt

    // sentinel
    nullptr,
};

// Russian translations. Rows kept in the same order as kEn.
const wchar_t* kRu[] = {
    // ---- app identity -------------------------------------------------------
    L"Game Optimizer",                                        // AppTitle (brand name stays Latin)

    // ---- main.cpp -----------------------------------------------------------
    L"Game Optimizer - топология CPU недоступна, ничего не управляется",  // MsgTopologyUnavailable
    L"Game Optimizer не смог создать окно сообщения и не может запуститься.",  // MsgStartupFailureWindow
    L"--bench требует обнаруженной топологии CPU, и обнаружение не удалось.",  // MsgBenchNeedsTopology
    L"Game Optimizer запустился, но его движок не удалось запустить. Ничего не управляется. "
    L"См. GameOptimizer.log в папке конфигурации.",  // MsgEngineStartFailure
    L"Game Optimizer не смог прочитать топологию CPU этого компьютера, поэтому не может "
    L"создать наборы процессоров CPU.\n\nНичего не будет управляться. Значок в области "
    L"уведомлений остаётся доступным, чтобы открыть Настройки, журнал и папку конфигурации.",  // MsgCouldNotReadTopology
    L"Разметка CPU этого компьютера изменилась с последнего запуска Game Optimizer - "
    L"обновление BIOS, замена процессора или изменение количества ядер.\n\nНаборы процессоров "
    L"CPU пересозданы из текущего оборудования. Ваши профили сохранены; проверьте, что "
    L"каждый по-прежнему называет нужную маску.",  // MsgTopologyChanged
    L"Приостановлено. Все наборы процессоров CPU очищены.",  // MsgPaused
    L"Возобновлено.",  // MsgResumed
    L"Не удалось обновить запись autostart Windows.\n"
    L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run не удалось записать.",  // MsgStartupEntryFailed
    L"Game Optimizer - бенчмарк",  // MsgBenchmarkTitle

    // ---- tray.cpp -----------------------------------------------------------
    L"&Настройки...",                   // TraySettings
    L"&Приостановить Game Optimizer",   // TrayPause
    L"&Возобновить Game Optimizer",     // TrayResume
    L"Запуск с &Windows",               // TrayStartup
    L"&Открыть папку конфигурации",     // TrayOpenConfigFolder
    L"В&ыход",                          // TrayExit

    // ---- bgpause_text.h -----------------------------------------------------
    L"Возобновить %s",                  // BgPauseResumeGame
    L"Приостановить %s - сначала переключитесь на другое окно",  // BgPausePauseGameSwitch
    L"Приостановить %s (свернуть + приостановить)",  // BgPausePauseGameMinSuspend
    L"Приостановить %s - подходящего процесса сейчас нет",  // BgPausePauseGameNoProcess
    L"",                                // BgPauseNoticePrefix
    L"Не удалось приостановить %s: отказано в доступе (возможно, запущен от имени администратора или защищён).",  // BgPauseCannotPauseAccessDenied
    L"Не удалось приостановить %s: запись аварийного журнала не удалась.",  // BgPauseDidNotPauseJournalFailed
    L"Не удалось приостановить %s: окно не удалось свернуть.",  // BgPauseDidNotPauseMinimizeFailed
    L"Не удалось приостановить %s: открытие процесса не удалось, ошибка Win32 %s.",  // BgPauseCouldNotPauseOpenFailed
    L"Не удалось приостановить %s: %s.",  // BgPauseCouldNotPauseGeneric
    L"Не удалось возобновить %s (%s): повторите из области уведомлений или завершите игру.",  // BgPauseCouldNotResumeGeneric
    L"Приостановить и свернуть эту игру, когда активна другая игра",  // BgPauseCheckbox
    L"В ожидании - %s не активна, поэтому новые приложения не помечаются как AUTO. Помеченные остаются на месте.",  // BgPauseAutoPinOnHoldNotFront
    L"В ожидании - %s приостановлен Game Optimizer. Его наборы процессоров CPU и приложения AUTO сохранены.",  // BgPauseAutoPinGamePaused
    L"ПРИОСТАНОВЛЕНО",                  // BgPauseGoverningPillPaused
    L"СЕЙЧАС",                          // BgPauseGoverningPillNow
    L"Автопостановку на паузу можно использовать, если на игре спереди установлен флажок \"Приостанавливать другие игры\"; область уведомлений может поставить её на паузу, когда она не активна. Лучше для одиночных игр. Не включайте для онлайн-многопользовательских или защищённых античитами игр: приостановка может вызвать отключение или выброс античитом. Аудио может коротко зациклиться на некоторых движках; сохранитесь перед переключением окон. Если Game Optimizer аварийно завершится или будет остановлен из диспетчера задач, пока игра на паузе, игра останется замороженной до запуска Game Optimizer.",  // BgPauseWarningTextId
    L"Приостанавливать другие игры, пока эта активна",  // BgPausePauseOthersCheckbox
    L"Да (Game Optimizer)",              // BgPauseSuspendedYesUs
    L"неизвестно",                       // BgPauseSuspendedUnknown
    L"Да (внешнее)",                     // BgPauseSuspendedYesExternal
    L"Нет",                              // BgPauseSuspendedNo

    // ---- settings_pages.h ---------------------------------------------------
    L"Профили",                          // TabProfiles
    L"Карта ядер CPU",                   // TabCoreMap
    L"Назначение GPU",                   // TabGpuAssignment
    L"Настройки",                        // TabSettings

    // ---- settings.cpp: picker -----------------------------------------------
    L"Фильтр:",                          // PickerFilterLabel
    L"Поиск игр...",                     // PickerSearchPlaceholder
    L"Выбрать",                          // PickerButtonSelect
    L"Отмена",                           // PickerButtonCancel
    L"PID",                              // PickerColumnPid (technical, Latin)
    L"Процесс",                          // PickerColumnProcess
    L"CPU",                              // PickerColumnCpu (technical, Latin)
    L"Заголовок окна",                   // PickerColumnTitle
    L"%d из %d процессов показано, по нагрузке сначала. Процент CPU - для всей машины.",  // PickerHintWithCpu
    L"%d из %d процессов показано. Процент CPU появится после первого обновления.",  // PickerHintNoCpu

    // ---- settings.cpp: page labels ------------------------------------------
    L"Профили",                          // PageProfiles
    L"Карта ядер CPU",                   // PageCoreMap
    L"Назначение GPU",                   // PageGpuAssignment
    L"Настройки",                        // PageSettings

    // ---- settings.cpp: labels / buttons -------------------------------------
    L"Игра",                             // LblGame
    L"Фоновые приложения",               // LblHeavyApps
    L"Маска игры",                       // LblGameMask
    L"Маска фоновых",                    // LblHeavyMask
    L"Автозакрепление",                  // LblAutoPin
    L"Экстремальный режим игры",         // LblExtremeMode
    L"Запуск с Windows",                 // LblStartWithWindows
    L"Показывать уведомления",           // LblNotifications
    L"Язык",                             // LblLanguage
    L"Исследовать процессы",             // LblInspectProcesses
    L"Применить",                        // LblApply
    L"ОК",                               // LblOK
    L"Отмена",                           // LblCancel
    L"Добавить",                         // LblAdd
    L"Добавить профиль...",              // LblAddProfile
    L"Дублировать",                      // LblDuplicate
    L"Удалить",                          // LblRemove
    L"Переименовать",                    // LblRename
    L"Выбранный профиль",                // LblSelectedProfile
    L"Профиль включён",                  // LblProfileEnabled
    L"Игра:",                            // LblGameLabel
    L"Выбрать запущенную...",            // LblPickRunning
    L"Обзор...",                         // LblBrowse
    L"Маска игры:",                      // LblGameMaskLabel
    L"Маска фоновых:",                   // LblHeavyMaskLabel
    L"Автозакрепление занятых фоновых процессов",  // LblAutoPinCaption
    L"Закрепить процесс выше",           // LblPctLabel
    L"Экстремальный режим игры - переместить все остальные процессы на фоновую маску",  // LblExtremeModeCaption
    L"Редактирование маски:",            // LblEditingMask
    L"Сбросить к обнаруженным",          // LblResetToDetected
    L"Карту ядер CPU создать не удалось, поэтому детальный вид недоступен на этой странице. Всё остальное здесь работает. См. GameOptimizer.log в папке конфигурации.",  // CoreMapCreationFailed
    L"Добавить маску...",                // LblAddMask
    L"Удалить маску",                    // LblRemoveMask
    L"Открыть Назначение GPU",           // LblOpenGpuPanel
    L"Открыть считывание прерываний/DPC",// LblIrqOpen

    // ---- settings.cpp: status & info ----------------------------------------
    L"(профиль не выбран)",              // StatusAutoPinHidden
    L"Автозакрепление выключено для этого профиля.",  // StatusAutoPinOff
    L"Ожидание - этот профиль выключен, поэтому правило никогда не запускается.",  // StatusAutoPinProfileOff
    L"Ожидание - для этого профиля не задан исполняемый файл игры, поэтому правило не может ничего найти.",  // StatusAutoPinNoGame
    L"Приостановлено - Game Optimizer на паузе, поэтому маски не применяются.",  // StatusAutoPinAppPaused
    L"Ожидание - профиль \"%s\" тот, с которым Game Optimizer сравнился, поэтому это правило не работает.",  // StatusAutoPinAnotherProfile
    L"Ожидание - это правило работает только пока %s запущена.",  // StatusAutoPinWaitingForGame
    L"Автозакрепление активно: игра на переднем плане, занятые приложения перемещаются на фоновую маску.",  // StatusAutoPinActive
    L"Экстремальный режим уже покрывает все фоновые процессы, поэтому автозакрепление ничего не добавляет.",  // StatusAutoPinSuperseded
    L"Легенда",                          // LblLegend

    // ---- settings_warning.h --------------------------------------------------
    L"Режим игр Windows включён. На многочиповом процессоре AMD он применяет глобальное предпочтение чипа кэша к той игре, которую сам решит. Это не для каждой игры, и оно конкурирует с масками Game Optimizer. Если ваша игра окажется не на том чипе, проверьте это сначала.",  // WarnGameModeActionable
    L"Режим игр Windows включён. У этого процессора один домен кэша, поэтому у Режима игр нет предпочтения чипа кэша здесь и он не конкурирует с Game Optimizer.",  // WarnGameModeSingleDomain
    L"Предупреждение - активен AMD 3D V-Cache. Игра не будет полностью оптимизирована. Пожалуйста, выключите его в Настройках",  // AmdVCacheActiveWarning
    L"Ничего из того, что Game Optimizer попытался переместить, не было отказано. Он работает без повышения прав умышленно; процесс, к которому нет доступа, будет назван здесь, а не пропущен молча.",  // BlockedProcessesNone
    L"Заблокировано (отказано в доступе), %s процессов в %s приложениях: %s. Это привилегированные или защищённые процессы; им не была применена маска.",  // BlockedProcessesLine
    L"Экстремальный режим также запросил %s для %s",  // ExtremeSweptLineHead
    L"; %s не применено",                // ExtremeSweptLineTail
    L", все из них приложения, которые вы уже перечислили выше",  // ExtremeSweptAllListedAbove
    L"Пока игра на переднем плане, процессы, которые остаются выше порога, перемещаются на фоновую маску до выхода из игры. Список выше помечает их как AUTO.",  // AutoPinInfoTip
    L"Не только занятые и не только те, что вы назвали - всё, кроме игры и списка исключений. Фоновые приложения также могут быть перемещены на другую видеокарту на вкладке Назначение GPU.",  // ExtremeModeInfoTip

    // ---- settings_environment.h ---------------------------------------------
    L"Режим игр Windows: Вкл",           // EnvGameModeOn
    L"Режим игр Windows: Выкл",          // EnvGameModeOff
    L"Режим игр Windows: не определено",  // EnvGameModeNotDeterminable
    L"Не установлен",                    // EnvAmdVCacheNotInstalled
    L"Установлен, остановлен",           // EnvAmdVCacheInstalledStopped
    L"Запущен",                          // EnvAmdVCacheRunning
    L"Не определено",                    // EnvAmdVCacheNotDeterminable
    L"Game Optimizer записал исходное значение Start этого драйвера как %s. Выключите настройку перед удалением папки настроек приложения, иначе значение потеряется и драйвер останется выключенным.",  // EnvVCacheRestoreHint
    L"При загрузке", L"Система", L"Автоматически", L"Вручную", L"Отключено", L"Не определено",  // EnvStart*
    L" - требуется перезагрузка",        // EnvRestartRequired

    // ---- firstrun.cpp -------------------------------------------------------
    L"Game Optimizer - 1 из 3: Что мы нашли",  // WizardTitlePage1
    L"Game Optimizer - 2 из 3: Режим игр Windows",  // WizardTitlePage2
    L"Game Optimizer - 3 из 3: Выберите свою первую игру",  // WizardTitlePage3
    L"Что мы нашли",                     // WizardHeadPage1
    L"Режим игр Windows",                // WizardHeadPage2
    L"Выберите свою первую игру",        // WizardHeadPage3
    L"Шаг 1 из 3", L"Шаг 2 из 3", L"Шаг 3 из 3",  // WizardStep*
    L"Всё верно",                        // WizardBtnLooksRight
    L"Давайте я сам",                    // WizardBtnLetMeEdit
    L"Открыть настройки Режима игр",     // WizardBtnOpenGameMode
    L"Обзор...",                         // WizardBtnBrowse
    L"Использовать пример Overwatch",    // WizardBtnUseExample
    L"Пропустить",                       // WizardBtnSkip
    L"< Назад",                          // WizardBtnBack
    L"Далее >",                          // WizardBtnNext
    L"Завершить",                        // WizardBtnFinish
    L"Выбран: поставляемый пример профиля \"Overwatch\" будет включён. Вы можете отредактировать или удалить его в Настройках.",  // WizardSelectedExample
    L"Выбрано: %s (будет создан профиль для него, с рекомендуемыми масками)",  // WizardSelectedGame
    L"Ничего не выбрано. Пропуск в порядке вещей - трей работает с нулевыми профилями и просто читает простой до тех пор, пока вы не добавите один.",  // WizardNothingSelected
    L"Фильтр:",                          // WizardFilterLabel
    L"Сводка обнаружения",               // WizardCardDetectionSummary
    L"Маски, производные для этого CPU", // WizardCardMasksDerived
    L"Этот мастер никогда не меняет ни одну из настроек, и ни одна не останавливает вас.",  // WizardNoteEnv
    L"Уверенность: Высокая",             // WizardConfidenceHigh
    L"Уверенность: Средняя",             // WizardConfidenceMedium
    L"Уверенность: Нет",                 // WizardConfidenceNone
    L"Разделения чипа кэша не найдено на этом процессоре: каждый логический процессор делит один последний уровень кэша. Нет второго домена кэша, чтобы переместить на него фоновую работу, поэтому этот инструмент не может изолировать игру на чипе здесь. Только маски SMT (\"Все без SMT\") изменят что-либо, и эффект от них гораздо меньше. Ничто ниже не сделает больше этого на этом компьютере.",  // WizardP1NoSplit
    L"Рекомендуется для игры: ",         // WizardP1RecommendedGame
    L"Рекомендуется для фоновых приложений: ",  // WizardP1RecommendedHeavy
    L"Обнаружено %s: %d домен(ов) кэша, всего %d логических процессоров.",  // WizardP1DetectedFormat
    L"Уверенность обнаружения: высокая. Домены кэша чётко различимы, поэтому маски ниже должны быть верны как есть.",  // WizardP1ConfidenceHighLong
    L"Уверенность обнаружения: СРЕДНЯЯ. Домены кэша сообщают одинаковый размер L3, поэтому то, какой из них называется \"CCD0\", - это догадка, а не измерение. Посмотрите на карту, прежде чем доверять ей, и отредактируйте её, если выделены не те ядра.",  // WizardP1ConfidenceMediumLong
    L"Уверенность обнаружения: НЕТ.",   // WizardP1ConfidenceNoneLong
    L" логических процессоров: ",       // WizardP1LogicalProcessors
    L"Карту ядер CPU создать не удалось, поэтому детальный вид не показан. Сводка и текст масок ниже всё ещё описывают обнаруженное. См. GameOptimizer.log в папке конфигурации.",  // WizardP1MapFail
    L"Служба AMD 3D V-Cache Performance Optimizer",  // WizardFactVCacheService
    L"Игра",                            // WizardDefaultProfileName
    L"CPU: ",                           // Page2CpuPrefix
    L"(не указан в реестре)",           // Page2CpuNotReported
    L"Режим игр Windows невозможно определить, потому что значение реестра AutoGameModeEnabled не удалось прочитать для этой учётной записи.",  // Page2GameModeNotDeterminable
    L"Режим игр Windows ВКЛЮЧЁН "
    L"(HKCU\\Software\\Microsoft\\GameBar\\AutoGameModeEnabled = 1).\r\n\r\n"
    L"На многочиповом процессоре AMD Режим игр применяет собственное ГЛОБАЛЬНОЕ "
    L"предпочтение чипа кэша к тому, что он сочтёт игрой. Оно действует на всю "
    L"машину, не для каждой игры, вы не выбираете, какие процессы оно охватывает, "
    L"и оно конфликтует с наборами процессоров CPU для каждой игры, которые "
    L"применяет этот инструмент. Если ваша игра всё равно оказывается не на том "
    L"чипе, это первое, что стоит проверить.\r\n\r\n"
    L"Game Optimizer не изменит эту настройку за вас. Кнопка ниже просто открывает "
    L"страницу Windows, чтобы вы могли решить сами.",  // Page2GameModeWarn
    L"Режим игр Windows ВЫКЛЮЧЕН "
    L"(HKCU\\Software\\Microsoft\\GameBar\\AutoGameModeEnabled = 0). Он не "
    L"применяет глобальное предпочтение чипа кэша и не конкурирует с наборами "
    L"процессоров CPU для каждой игры, которые применяет этот инструмент.",  // Page2GameModeOff
    L"Режим игр Windows ВКЛЮЧЁН "
    L"(HKCU\\Software\\Microsoft\\GameBar\\AutoGameModeEnabled = 1), но эта машина "
    L"не является многочиповым процессором AMD, поэтому ему нечего выражать в виде "
    L"предпочтения чипа кэша. Ничто на этой странице не требует вашего внимания.",  // Page2GameModeOnNoConflict
    L"Отдельно, независимо от настройки Режима игр выше:\r\n\r\n",  // Page2VCacheLead
    L"AMD 3D V-Cache Performance Optimizer АКТИВЕН.\r\n\r\n"
    L"Часть, которая выполняет работу, - это фоновый процесс amd3dvcacheUser.exe, "
    L"и сейчас он запущен. Он следит за тем, какое окно имеет фокус, и сообщает "
    L"прошивке, какой чип кэша предпочесть, - это второе, независимое влияние на то, "
    L"где запускается ваша игра. Это не Режим игр Windows, и выключение Режима игр "
    L"не останавливает его. Если карта ядер CPU показывает припаркованный чип, это "
    L"наиболее вероятная причина.\r\n\r\n"
    L"Game Optimizer не запускает и не настраивает его и останавливает только по "
    L"вашей просьбе.",  // Page2VCacheActive
    L"Состояние AMD 3D V-Cache Performance Optimizer не определено.",  // Page2VCacheNotDeterminable
    L"AMD 3D V-Cache Performance Optimizer НЕ УСТАНОВЛЕН на этой машине, поэтому он "
    L"не влияет на планирование здесь.",  // Page2VCacheNotInstalled
    L"AMD 3D V-Cache Performance Optimizer УСТАНОВЛЕН, но НЕ АКТИВЕН.\r\n\r\n"
    L"Часть, которая фактически управляет, amd3dvcacheUser.exe, не запущена, "
    L"поэтому здесь ничто не выражает предпочтение чипа кэша. Его служба и ядерный "
    L"драйвер могут работать и без него - они только запускают его и передают его "
    L"решение в прошивку.",  // Page2VCacheInstalledNotActive

    // ---- envwarning_text.h --------------------------------------------------
    L"Режим игр Windows включён. На многочиповом процессоре AMD он применяет глобальное предпочтение чипа кэша к той игре, которую сам решит. Это не для каждой игры, и оно конкурирует с масками Game Optimizer. Если ваша игра окажется не на том чипе, проверьте это сначала.",  // PopupGameModeActionable
    L"Режим игр Windows включён. У этого процессора один домен кэша, поэтому у Режима игр нет предпочтения чипа кэша здесь и он не конкурирует с Game Optimizer.",  // PopupGameModeSingleDomain

    // ---- coremap.cpp --------------------------------------------------------
    L"Все ядра",                         // CoreMapAllCores
    L"P-ядра",                          // CoreMapPCores
    L"E-ядра",                          // CoreMapECores
    L"Ядра класса %d",                  // CoreMapClassCores
    L"Кэш-группа",                      // CoreMapCacheGroup
    L"Группа частоты",                  // CoreMapFreqGroup
    L"Группа частоты %d",               // CoreMapFreqGroupN
    L"CCD%d",                           // CoreMapCCD
    L"Домен %lu",                       // CoreMapDomain
    L"Группа процессоров %u",           // CoreMapPGroup
    L"Не назначенные - %d логических процессоров - нет домена кэша",  // CoreMapUnassigned
    L"Легенда",                          // CoreMapLegend
    L"Выбранные - закрашены и обведены кольцом",  // CoreMapLegendSelected
    L"Не выбранные - только контур",     // CoreMapLegendNotSelected
    L"Припарковано Windows - диагональная штриховка (маска над припаркованными ядрами ничего не делает)",  // CoreMapLegendParked
    L"Исключённые или отсутствующие - приглушённые и зачёркнутые",  // CoreMapLegendExcluded
    L"Топология CPU недоступна.",        // CoreMapNoTopology
    L"Наведите на ячейку для подробностей",  // CoreMapHoverCell
    L"Отсутствует - здесь нет логического процессора",  // CoreMapAbsentCell
    L"ЛП %lu - ядро %lu - кэш L3 %s - припарковано: %s",  // CoreMapReadoutFormat
    L"неизвестно",                       // CoreMapReadoutUnknown
    L"да", L"нет",                       // CoreMapReadoutYes, CoreMapReadoutNo
    L" типа ядер: ",                    // TopoCoreTypes
    L" логических процессоров — ",     // TopoLogicalProcessorsAre
    L", ",                              // TopoAre
    L" групп ядер: ",                   // TopoCoreGroups
    L" логических процессоров",         // TopoLogicalProcessors

    // ---- gameprompt.cpp -----------------------------------------------------
    L"Оптимизировать CPU для этой игры?",  // PromptTitle
    L"Game Optimizer может разместить ",  // PromptBodyPrefix
    L" на ",                             // PromptBodyMiddle
    L" и держать фоновые приложения подальше от этих ядер.",  // PromptBodySuffix
    L"Применить",                        // PromptBtnApply
    L"Не сейчас",                        // PromptBtnNotNow
    L"Больше не для этой игры",          // PromptBtnNever
    L"маска игры",                       // PromptGameMaskFallback

    // ---- gpuwindow.cpp ------------------------------------------------------
    L"Game Optimizer - Назначение GPU",  // GpuTitle
    L"Авто-назначение GPU для игр",      // GpuBulkCaption
    L"Информации о GPU нет.",            // GpuPlanNoInfo
    L"Ничего не переместить: %s.",       // GpuPlanNothingCanMove
    L"Игры остаются на %s.",             // GpuPlanGamesStayOn
    L"Не удалось прочитать все настройки GPU Windows, поэтому некоторые назначения могут не отображаться.",  // GpuPrefsIncomplete
    L"1 запущенная программа не удалось открыть для чтения пути, поэтому она не указана и не может быть назначена.",  // GpuUnreadableOne
    L"%s запущенных программ не удалось открыть для чтения путей, поэтому они не указаны и не могут быть назначены.",  // GpuUnreadableMany
    L"Авто-назначение GPU для игр выключено, пока выбран основной GPU — оно только перемещает фоновые приложения с этого GPU. Отметьте приложения и нажмите «Назначить», чтобы поместить их на основной GPU.",  // GpuStatusMainGpu
    L"Авто-назначение GPU для игр выключено, потому что не удалось прочитать все настройки GPU Windows, поэтому приложение, привязанное к основному GPU, может не распознаваться. Отметьте приложения вручную, чтобы изменить их.",  // GpuStatusIncompleteScan
    L"Каждое приложение, которое можно переместить, уже назначено на этот GPU.",  // GpuNothingToMove
    L"Дважды кликните по строке или нажмите Пробел, чтобы пометить или снять пометку.",  // GpuDoubleClickHint
    L"Выберите строку, чтобы увидеть полный путь к программе.",  // GpuPathPlaceholder
    L"Эта вкладка не может быть полностью собрана, поэтому здесь ничего нельзя изменить.",  // GpuMsgThisTabBroken
    L"Закрыть",                          // GpuBtnClose
    L"Применить",                        // GpuBtnApply
    L"Снять назначение",                 // GpuBtnRemove
    L"Выбрать всё",                      // GpuBtnSelectAll
    L"Снять всё",                        // GpuBtnClearSelection

    // ---- irqwindow.cpp ------------------------------------------------------
    L"Измерить снова", L"Копировать", L"Закрыть",  // IrqBtn*
    L"Прерывания и DPC по ядрам",        // IrqIntroTitle

    // ---- sponsor.cpp --------------------------------------------------------
    L"Поддержите меня на Ko-fi",        // SponsorKofiTitle
    L"@IRP_HongKong",                   // SponsorKofiHandle
    L"Поставить звезду на GitHub",      // SponsorGhLabel
    L"ссылка не настроена",             // SponsorNoLink
    L"GOAT Cam \u2014 ваш iPhone,",     // SponsorGoatCopy1
    L"СЕЙЧАС",                          // SponsorGoatNow
    L" ваша веб-камера ПК.",            // SponsorGoatCopy2
    L"GOAT Cam",                        // SponsorGoatName
    L"GOATPROJECT",                     // SponsorDaGoatName
    L"ОБЩЕСТВО ВЫЧИСЛЕНИЙ НАРОДА",      // SponsorDaGoatTag
    L"Goat Project - Помогите бороться с раком, болезнью Альцгеймера, болезнью Паркинсона, COVID-19, лихорадкой Денге, гепатитом С и т.д.",  // SponsorDaGoatCopy1
    L"Внесите свой неиспользуемый вычислительный ресурс, чтобы заработать GOAT.",  // SponsorDaGoatCopy2
    L"ИНФОРМАЦИОННОЕ ПРИЛОЖЕНИЕ ДЛЯ IPHONE", L"В МАГАЗИНЕ ПРИЛОЖЕНИЙ",  // SponsorGoatTag1, Tag2
    L"1080p \u00b7 60 fps",             // SponsorOsd
    L"", L"",                           // SponsorCopyLine1, CopyLine2

    // ---- settings.cpp: supplementary ----------------------------------------
    L"Уверенность обнаружения: высокая - домены кэша чётко различимы, поэтому производные маски должны быть верны как есть.",  // SettingsConfHigh
    L"Уверенность обнаружения: СРЕДНЯЯ. Домены кэша сообщают одинаковый размер L3, поэтому то, какой из них называется \"CCD0\", - это догадка, а не измерение. Проверьте карту ниже и отредактируйте её, если выбраны не те ядра.",  // SettingsConfMedium
    L"Уверенность обнаружения: НЕТ. Найден только один домен кэша, поэтому у этого инструмента нет разделения CCD. На этой машине что-либо изменят только маски SMT.",  // SettingsConfNone
    L"Топология: %s, доменов кэша: %d, логических процессоров: %d.",  // SettingsTopologyFormat
    L"игра",                             // StatusAutoPinGameFallback
    L"фоновая маска",                    // StatusAutoPinMaskFallback
    L"Активно - %d %s выше %d%% перемещено в %s, помечено AUTO выше.",  // StatusAutoPinActiveCountFmt
    L"Активно - процессы выше %d%% перемещаются в %s.",  // StatusAutoPinActiveMovingFmt
    L"приложение", L"приложений",        // StatusAppSingular, StatusAppPlural
    L"Фоновые приложения и их нагрузка CPU:",  // SettingsHeavyAppsUse
    L"Сохранено: ", L"Сейчас: ",         // StatusKeptPrefix, StatusNowPrefix
    L"Логические процессоры", L"на этой машине", L"Домены кэша",  // Stat*
    L"Окружение", L"Процессы",           // SectionEnvironment, SectionProcesses
    L"ДОСТУП ЗАПРЕЩЁН", L"ЧАСТИЧНО ЗАПРЕЩЕНО",  // PillAccessDenied, PillSomeDenied
    L"СБОЙ AUTO", L"ЧАСТИЧНЫЙ СБОЙ",     // PillAutoFailed, PillSomeFailed
    L"ЗАПРЕЩЕНО", L"СБОЙ", L"ОХВАЧЕНО",  // PillDenied, PillFailed, PillSwept
    L"Изменение оптимизатора AMD 3D V-Cache не завершено. Текущее состояние показано здесь; подробности см. в журнале.",  // MsgVCacheChangeIncomplete
    L"Назначение набора CPU было отклонено как INVALID, что означает, что сохранённые идентификаторы наборов CPU больше не соответствуют этой машине. Сбросьте маски к обнаруженным или перезапустите Game Optimizer, чтобы топология была прочитана заново.",  // MsgSetIdsMismatch
    L"Некоторые настройки были исправлены перед сохранением:\r\n\r\n",  // MsgConfigRepairedFmt
    L"Конфигурацию сохранить не удалось.\r\n\r\n",  // MsgConfigSaveFailedFmt
    L"Имя нового профиля:",              // DlgNewProfileName
    L"Новый профиль",                    // DlgNewProfileDefault
    L"Новое имя этого профиля:",         // DlgRenameProfileName
    L" копия",                           // DlgCopySuffix
    L"Эта маска не является одной из производных масок для этой машины, поэтому сбрасывать её не к чему.",  // DlgMaskNotDerived
    L"Сначала выберите маску для копирования. Новая маска начинается как копия редактируемой маски.",  // DlgMaskCopyFirst
    L"Имя новой маски:",                 // DlgNewMaskName
    L"Имя маски пустое.",                // DlgMaskNameEmpty
    L"Маска с таким именем уже существует. Имена масок сравниваются без учёта регистра.",  // DlgMaskNameExists
    L"Это имя принадлежит пункту \"%s\" в списках масок, поэтому маску нельзя так назвать. Выберите другое имя.",  // DlgMaskNameBelongsEntryFmt
    L"Это имя зарезервировано для масок, которые Game Optimizer определяет сам (Все, Кэш, Частота, CCD0 и т.д., P-ядра, E-ядра - у каждой также есть форма \"без SMT\"). Выберите другое имя.",  // DlgMaskNameReserved
    L"Удалить маску \"%s\"?\r\n\r\nНи один профиль её не использует. Это нельзя отменить после применения настроек.",  // DlgMaskRemoveAskFmt
    L"Маска \"%s\" всё ещё используется: ",  // DlgMaskUsedByFmt
    L"этим профилем:\r\n\r\n",           // DlgMaskUsedByOne
    L"этими профилями:\r\n\r\n",         // DlgMaskUsedByMany
    L"\r\nСначала переключите эти профили на другую маску, затем удалите эту.",  // DlgMaskUsedByTail
    L"Удалить профиль \"%s\"?",          // DlgProfileRemoveAskFmt

    // ---- settings.cpp: remaining UI -----------------------------------------
    L"Выбрать запущенный процесс",       // PickerTitle
    L"Game Optimizer - Настройки",       // SettingsWindowTitle
    L"Не удалось создать панель назначения GPU, поэтому назначения GPU не видны и не "
    L"могут быть изменены на этой странице. Остальные функции настроек работают. Подробности "
    L"см. в GameOptimizer.log в папке конфигурации.",  // GpuPanelCreateFailed
    L"Остановить оптимизатор AMD 3D V-Cache",         // ChkVCacheStop
    L"Показывать предупреждение об AMD 3D V-Cache при запуске",  // ChkVCacheWarn
    L"Также задавать, какой GPU использует CUDA",     // ChkCudaGpu
    L"Восстановить настройку запуска драйвера AMD (требуется перезапуск)",  // BtnVCacheRestore
    L"Интервал опроса (мс):",            // LblPollInterval
    L"Проверить процессы...",           // BtnInspectEllipsis
    L"В этой маске",                     // LblInThisMask
    L"Подпись  ",                        // LblSignaturePrefix
    L"+%d ещё закреплено автоматически",  // MoreAutoPinnedFmt
    L"+%d ещё охвачено экстремальным режимом",  // MoreSweptFmt
    L"%d из %d процессоров в \"%s\" сейчас припаркованы - Windows может проигнорировать это назначение.",  // MaskParkedMajorityFmt
    L"В маске должен остаться хотя бы один процессор. Пустой выбор - это способ очистить "
    L"маску, а не применить её, поэтому последний процессор был возвращён.",  // MsgMaskNeedsOneProcessor
    L"Восстановление настройки запуска драйвера AMD 3D V-Cache не завершено. Подробности см. в журнале.",  // MsgVCacheRestoreFailed
    L"Настройка запуска драйвера AMD 3D V-Cache восстановлена. Перезапустите Windows, чтобы "
    L"изменение вступило в силу.",       // MsgVCacheRestoreDone
    L"Требуется перезапуск",             // TitleRestartRequired
    L"Не удалось записать значение реестра Run, поэтому параметр \"Запускать с Windows\" не "
    L"изменён.",                         // MsgRunValueFailed
    L"% CPU",                            // LblCpuPercent
    L"Исполняемые файлы (*.exe)\0*.exe\0Все файлы (*.*)\0*.*\0",  // DlgExeFilter
    L"Выберите исполняемый файл игры",   // DlgSelectExeTitle
    L"Что назначил Game Optimizer",      // InspectTitle
    L"Здесь показано, что назначил Game Optimizer и что сообщает Windows в ответ. "
    L"Невозможно показать, где процесс на самом деле выполняется: для этого пришлось бы "
    L"выполнять код внутри процесса, а это приложение ничего не внедряет. Совпадающее "
    L"чтение не доказывает, что назначение сработало - на машине, где разрабатывался "
    L"Game Optimizer, Windows приняла маску из 16 припаркованных процессоров, вернула все "
    L"16 обратно, а потоки всё равно выполнялись на другом CCD. Строки о припаркованных "
    L"процессорах и сходстве - это две вещи, которые могут помешать маске сработать.",  // InspectIntro
    L"Движок не запущен, поэтому ничего не регулируется.",  // InspectEngineNotRunning
    L"Сейчас не регулируется ни один процесс, поэтому проверять нечего. Профиль должен быть "
    L"включён, а его игра запущена, прежде чем Game Optimizer что-либо назначит.",  // InspectNothingGoverned
    L"Приостановлено Game Optimizer\r\n",  // InspectSectionPausedByUs
    L"%d из %d",                         // InspectSuspendCountFmt
    L"неизвестно",                       // InspectSuspendUnknown
    L"приостановлено из области уведомлений",  // InspectPausedFromTray
    L"приостановлено, пока %s было на переднем плане",  // InspectPausedWhileFmt
    L"%s (pid %lu) - профиль %s; %s; приостановлено потоков: %s; приоритет: %s\r\n",  // InspectGameLineFmt
    L"Уведомление о паузе\r\n",          // InspectSectionPauseNotice
    L"Прерывания драйвера на ядре 0\r\n",  // InspectSectionCore0
    L"DPC+IRQ %d%% (%d IRQ/с)\r\n",      // InspectDpcLineFmt
    L"Игра уведена с ядра 0 (держится до выхода из игры)\r\n",  // InspectGameMovedOffCore0
    L"Экстремальный игровой режим\r\n",   // InspectSectionExtreme
    L"Приоритет игры: повышен до High\r\n",  // InspectGamePriorityRaised
    L"Фоновые приложения понижены до приоритета Normal: %d\r\n",  // InspectBackgroundLoweredFmt
    L"(без имени)",                      // InspectUnnamed
    L"%s (pid %lu)\r\n",                 // InspectProcHeaderFmt
    L"    Приостановлено: %s\r\n",       // InspectSuspendedLineFmt
    L"    Приоритет: %s\r\n",            // InspectPriorityLineFmt
    L"    Маска для этого процесса: нет - этот процесс очищается.\r\n\r\n",  // InspectMaskNone
    L"    Маска для этого процесса: \"%s\" (нет в сохранённой конфигурации; ничего не применено).\r\n\r\n",  // InspectMaskMissingFmt
    L"    Маска для этого процесса: \"%s\" (%d процессоров)\r\n",  // InspectMaskLineFmt
    L"    Перемещено экстремальным игровым режимом: базовая маска \"%s\" без ядра 0.\r\n",  // InspectExtremeMovedFmt
    L"    Не применено: процесс запущен с повышенными правами или защищён, поэтому ничего не назначено.\r\n",  // InspectNotApplied
    L"    Чтение: не удалось открыть процесс (доступ запрещён или он завершился).\r\n",  // InspectReadbackOpenFailed
    L"    Чтение: Windows сообщает те же %d идентификаторов, что назначил Game Optimizer.\r\n",  // InspectReadbackMatchFmt
    L"    Чтение: Windows не сообщает наборов CPU по умолчанию; сейчас ничего не назначено.\r\n",  // InspectReadbackNone
    L"    Чтение: Windows сообщает %d других идентификаторов; их наборы CPU изменило что-то ещё.\r\n",  // InspectReadbackOtherFmt
    L"    Припарковано: все %d процессоров этой маски припаркованы; Windows может её проигнорировать.\r\n",  // InspectParkedAllFmt
    L"    Припарковано: %d из %d процессоров этой маски припаркованы; Windows может её проигнорировать.\r\n",  // InspectParkedSomeFmt
    L"    Припарковано: ни один из %d процессоров этой маски сейчас не припаркован.\r\n",  // InspectParkedNoneFmt
    L"    Маска сходства: не читается для этого процесса.\r\n",  // InspectAffinityUnreadable
    L"    Маска сходства: ограничена чем-то ещё до %s из %s.\r\n",  // InspectAffinityRestrictedFmt
    L"    Windows ставит маску сходства выше наборов CPU, поэтому это может свести маску на нет.\r\n",  // InspectAffinityDefeatNote
    L"    Маска сходства: не задана - процесс может использовать всю машину.\r\n",  // InspectAffinityNone
    L"Совпадающее чтение подтверждает, что назначение СОХРАНЕНО; это не доказывает, что "
    L"планировщик его соблюдает.\r\n",   // InspectMatchCaveat

    // ---- envwarning.cpp ------------------------------------------------------
    L"Game Optimizer - Окружение",       // EnvWarnTitle
    L"Больше не показывать",            // EnvWarnDontShowAgain
    L"Требует внимания",                 // EnvWarnPillAttention
    L"Для информации",                   // EnvWarnPillInfo
    L"AMD 3D V-Cache",                   // EnvWarnHeadVCache
    L"Изменение оптимизатора AMD 3D V-Cache не завершено. Подробности см. в журнале.",  // EnvWarnVCacheChangeFailed

    // ---- settings_environment.h: remaining prefixes --------------------------
    L"Оптимизатор AMD 3D V-Cache Performance Optimizer: ",  // EnvVCachePrefix
    L"Служба AMD 3D V-Cache Performance Optimizer (amd3dvcacheSvc): ",  // EnvVCacheServicePrefix
    L", тип запуска ",                   // EnvStartTypeWord
    L"Обычно он припарковывает CCD без кэша, пока запущена игра. Пока этот CCD "
    L"припаркован, фоновая маска, указывающая на него, фактически бездействует.",  // EnvVCacheRunningEffect

    // ---- coremap.cpp: panel header detail and family tags --------------------
    L" - %d логических процессоров",     // CoreMapLogicalProcessorsSuffix
    L"нет домена",                       // CoreMapTagNoDomain
    L"кэш",                              // CoreMapTagCache
    L"частота",                          // CoreMapTagFreq
    L"произв.",                          // CoreMapTagPerf
    L"эфф.",                             // CoreMapTagEff
    L"класс",                            // CoreMapTagClass
    L"ccd",                              // CoreMapTagCcd
    L"все",                              // CoreMapTagAll
    L"домен",                            // CoreMapTagDomain

    // ---- settings_warning.h: remaining wording --------------------------------
    L"Предупреждение: все %s процессоров в \"%s\" сейчас припаркованы. ",  // WarnParkedPrefixFmt
    L"Вероятная причина - запущенный оптимизатор AMD 3D V-Cache (amd3dvcacheUser.exe). ",  // WarnParkedAgentCause
    L" Остановка службы AMD также останавливает этот агент и действует немедленно. "
    L"Windows может принять назначения для этого CCD, а затем игнорировать их.",  // WarnParkedAgentAfterEffect
    L"Служба или драйвер оптимизатора AMD 3D V-Cache запущены, но его часть, которая "
    L"активно управляет (amd3dvcacheUser.exe), не работает, так что, вероятно, причина "
    L"не в оптимизаторе. Параметр BIOS может припарковать CCD ниже уровня операционной "
    L"системы. Ищите настройку парковки CCD с учётом игр или адаптивную парковку - а не "
    L"элементы управления CCD или SMT, которые отключают CCD при загрузке; это другая "
    L"функция. Windows может принять назначения для припаркованного CCD, а затем "
    L"игнорировать их.",  // WarnParkedServiceCause
    L"Оптимизатор AMD 3D V-Cache установлен, но ни его служба, ни драйвер не запущены, "
    L"поэтому со стороны Windows это ничем не объясняется. Параметр BIOS может "
    L"припарковать CCD ниже уровня операционной системы. Ищите настройку парковки CCD "
    L"с учётом игр или адаптивную парковку - а не элементы управления CCD или SMT, "
    L"которые отключают CCD при загрузке; это другая функция. Windows может принять "
    L"назначения для припаркованного CCD, а затем игнорировать их.",  // WarnParkedPresentCause
    L"Windows может принять назначение для полностью припаркованной маски, а затем "
    L"проигнорировать его - процесс продолжит работать в другом месте.",  // WarnParkedGenericTail
    L"(имя не читается)",                // NameUnreadable
    L" и ещё %s",                        // ListMoreFmt
    L"фоновая маска",                    // BackgroundMaskFallback
    L" процесс",                         // ExtremeProcessOne
    L" процессов",                       // ExtremeProcessMany
    L" в %s приложении: ",               // ExtremeInAppsOne
    L" в %s приложениях: ",              // ExtremeInAppsMany
    L" и ещё %s приложение",             // ExtremeMoreAppsOne
    L" и ещё %s приложений",             // ExtremeMoreAppsMany

    // ---- main.cpp: remaining notifications ------------------------------------
    L"%s теперь управляется на %s.",     // NotifyGameManagedFmt
    L"\n\nПодробности: ",                // MsgStartupDetailPrefix
    L"неизвестное исключение при запуске",  // MsgStartupUnknownException

    // ---- irq_policy.h ----------------------------------------------------------
    L"Эта машина подходит для приведённых ниже измерений.",  // IrqRefusalNone
    L"Эта машина сообщает о нескольких группах процессоров. Значения, которые "
    L"декодирует эта страница, относятся только к одной группе, поэтому она не может "
    L"корректно описать эту машину.",    // IrqRefusalMultiGroup
    L"На этой машине более 64 логических процессоров. Значения, которые декодирует "
    L"эта страница, не могут назвать процессор с номером выше 63, поэтому она не "
    L"может корректно описать эту машину.",  // IrqRefusalTooManyProcessors
    L"Эта машина нумерует процессоры так, как эта страница ещё никогда не "
    L"проверялась, поэтому она не может быть уверена, какой бит означает какой "
    L"процессор. Она не будет угадывать.",  // IrqRefusalProcessorNumbering
    L"Windows не предоставила этой странице необходимые счётчики по процессорам, "
    L"поэтому измерять нечего. Запуск lodctr /R из командной строки с правами "
    L"администратора пересоздаёт их.",   // IrqRefusalCountersUnavailable
    L"Эта машина не подходит по причине, для которой у этой страницы нет описания.",  // IrqRefusalUnknown
    L"нет процессоров",                  // IrqNoProcessors
    L"процессор",                        // IrqProcessorOne
    L"процессоров",                      // IrqProcessorMany
    L"CPU %s (%s %s)",                   // IrqCpuListWithCountFmt
    L"Эта страница не смогла прочитать ключи прерываний этого устройства. Это не "
    L"означает, что их нет - это означает, что чтение не удалось.",  // IrqAgreementUnreadable
    L"Ничто на этом устройстве не называет набор процессоров. Windows размещает его "
    L"прерывания по своему усмотрению по умолчанию.",  // IrqAgreementNeitherPresent
    L"Политика на этом устройстве называет %s. Windows не записала для него собственный целевой набор.",  // IrqAgreementPolicyOnlyFmt
    L"На этом устройстве нет политики сходства прерываний, а Windows записала "
    L"собственный целевой набор, называющий %s. Этот набор была записан Windows, "
    L"а не какой-либо политикой на этом устройстве.",  // IrqAgreementTargetOnlyFmt
    L"Политика на этом устройстве и записанный Windows целевой набор для него "
    L"называют одни и те же процессоры: %s.",  // IrqAgreementAgreeFmt
    L"ЭТИ ДВА НАБОРА РАСХОДЯТСЯ. Политика на этом устройстве называет %s, а записанный "
    L"Windows целевой набор для него называет %s. Политика - это то, что кто-то "
    L"запросил; целевой набор - это то, что Windows записала. Эта страница не может "
    L"сказать, чему из них следует оборудование.",  // IrqAgreementDisagreeFmt
    L"У этой страницы нет описания для состояния, в котором находятся эти два ключа.",  // IrqAgreementUnknown
    L"Не задано. Windows выбирает процессоры прерываний для этого устройства.",  // IrqPolicyNotSet
    L"Задано: %s. Это то, что хранится в реестре; это не утверждение о том, куда "
    L"попадают прерывания.",             // IrqPolicySetFmt
    L"Эта страница не смогла прочитать политику прерываний этого устройства. Это не "
    L"означает, что её нет - это означает, что чтение не удалось.",  // IrqPolicyUnreadable
    L"У этой страницы нет описания для политики прерываний этого устройства.",  // IrqPolicyUnknown
    L"группа, к которой назначена ваша игра",  // IrqGameGroupLive
    L"группа игр по умолчанию для этой машины - сейчас ни одна игра не запущена",  // IrqGameGroupDefault
    L"группа, которую эта страница не смогла определить",  // IrqGameGroupUnknown
    L"группа, для которой у этой страницы нет названия",  // IrqGameGroupFallback
    L"Windows CPU Sets перемещают ПОТОКИ. Отложенный вызов процедуры драйвера не "
    L"является потоком - он выполняется выше любого потока и прерывает то, что "
    L"работает на его процессоре. Поэтому когда процессор в группе вашей игры тратит "
    L"время на DPC и обслуживание прерываний, перемещение процессов не может до него "
    L"добраться.\r\n"
    L"\r\n"
    L"Эта страница только измеряет. Она читает счётчики по процессорам, которые "
    L"Windows уже публикует, и читает ключи прерываний каждого устройства PCI из "
    L"реестра. Она ничего не записывает, ничего не меняет и не запрашивает права "
    L"администратора.\r\n"
    L"\r\n"
    L"Три вещи, которые она не умеет. Она не может назвать драйвер, которому "
    L"принадлежит DPC - Windows не предоставляет это обычной программе, а для этого "
    L"нужна трассировка ядра, которую могут снять LatencyMon и Windows Performance "
    L"Recorder. Она не может измерить вашу игру; эта страница вообще не смотрит на "
    L"игру. И никогда не было показано - ни здесь, ни измерениями, на которых эта "
    L"страница построена, - что высокий процент DPC на одном процессоре меняет "
    L"что-либо заметное во время игры. Число на этой странице - это число о вашей "
    L"машине, а не приговор вашей игровой сессии.\r\n"
    L"\r\n"
    L"На машине, где это разрабатывалось, политика сходства прерываний была вручную "
    L"записана для одного графического адаптера, и время DPC не изменилось. "
    L"Показания ниже объясняют, почему на это стоит смотреть: Windows хранит СВОЙ "
    L"целевой набор рядом с политикой, и на той машине они называли разные процессоры. "
    L"Поэтому эта страница показывает оба и сообщает, когда они расходятся.",  // IrqBenchIntro
    L"Прерывания и DPC",                 // IrqCardHeading
    L"CPU Sets перемещают потоки. Отложенный вызов процедуры драйвера не является "
    L"потоком - он выполняется выше любого потока на своём процессоре, - поэтому "
    L"назначение процессоров, которое делает это окно, не может его переместить. "
    L"Здесь открывается отчёт только для чтения о том, куда попадает время прерываний "
    L"и DPC на этой машине. Он измеряет; он ничего не меняет.",  // IrqCardLine
    L"Отчёт о прерываниях...",          // IrqCardButton
    L"Устройства PCI, только чтение. Эта страница не знает, какое устройство владеет "
    L"временем прерываний выше, и не ранжирует их - рейтинг был бы догадкой, поданной "
    L"как измерение.",                   // IrqDeviceHeading
    L"Не удалось перечислить ни одного присутствующего устройства PCI, поэтому читать "
    L"нечего. Измерения по процессорам выше не зависят от этого списка.",  // IrqNoDevices
    L"Windows выбирает",                 // IrqWindowsChooses
    L"не удалось прочитать",             // IrqUnreadableColumn
    L"не записано",                      // IrqNotRecorded
    L"не задано",                        // IrqNotSet
    L"Сбор данных. Первый сбор инициализирует счётчики и отбрасывается, а показатели "
    L"процессора появляются, когда у него будет %s действительных выборок.",  // IrqNotStartedFmt
    L"сбор данных...",                   // IrqCollectingCell
    L"CPU %s потратил %s% записи на DPC и %s% на обслуживание прерываний (диапазон DPC "
    L"%s-%s% на %s выборках). Он находится в ",  // IrqHotCoreLeadFmt
    L". %s из %s процессоров в этой группе оставались на уровне %s% или ниже.",  // IrqHotCoreTailFmt
    L"Ничто в группе игры не превышает %s% времени прерываний и DPC вместе. "
    L"Максимум - CPU %s с %s%.",         // IrqNoHotCoreFmt
    L"CPU %s потратил %s% записи на DPC и %s% на обслуживание прерываний. Он НЕ в ",  // IrqHotCoreOutsideLeadFmt
    L", то есть находится вне процессоров, о которых предупреждала бы эта страница.",  // IrqHotCoreOutsideTail
    L"Ни один процессор в ",             // IrqNoGroupMeasuredLead
    L", не вернул достаточно действительных выборок для отчёта. Это не то же самое, "
    L"что простой этих процессоров.",    // IrqNoGroupMeasuredTail
    L"CPU %s - не измерен. Для него вернулось меньше %s действительных выборок. Это "
    L"не то же самое, что 0,00%.",       // IrqNotMeasuredFmt
    L"Проверьте сами: Get-Counter '\\Processor Information(*)\\% DPC Time',"
    L"'\\Processor Information(*)\\% Interrupt Time' -SampleInterval 1 -MaxSamples ",  // IrqReproLead
    L" - экземпляр с именем \"0,3\" - это CPU 3 в группе процессоров 0. Эта страница "
    L"отбрасывает первый сбор, потому что скоростному счётчику ещё не с чем сравнить, "
    L"и усредняет оставшиеся ",         // IrqReproMiddle
    L".",                                 // IrqReproTail
    L"Измерение %s из %s...",            // IrqMeasuringFmt
    L"Измерено относительно ",          // IrqMeasuredAgainst

    // ---- irqwindow.cpp ---------------------------------------------------------
    L"Эта страница не смогла определить, какие процессоры входят в группу вашей "
    L"игры, поэтому не может сказать, находится ли что-либо ниже внутри неё.",  // IrqGroupUnknown
    L" Windows сообщает о проблеме с этим устройством (код ",  // IrqDeviceProblemPrefix
    L"), поэтому его показания могут не описывать работающее устройство.",  // IrqDeviceProblemSuffix
    L"Отчёт о прерываниях и DPC\r\n=================================\r\n\r\n",  // IrqReportTitle
    L"\tв группе игры",                  // IrqInGroupReport
    L"CPU ",                             // IrqReportCpuPrefix
    L"\tISR ",                           // IrqReportIsrPrefix
    L"\tDPC ",                           // IrqReportDpcPrefix
    L"\tДиапазон DPC ",                  // IrqReportDpcRangePrefix
    L" выборок",                         // IrqReportSamplesSuffix
    L"\r\n\tЛимит сообщений: ",          // IrqReportLimitPrefix
    L"\r\n\tПолитика сходства: ",        // IrqReportPolicyPrefix
    L" (DevicePolicy ",                  // IrqReportDevicePolicyPrefix
    L")",                                // IrqReportDevicePolicySuffix
    L"\r\n\tПолитика сходства - временная: ",  // IrqReportTemporalPrefix
    L" (TargetGroup ",                   // IrqReportTargetGroupPrefix
    L")",                                // IrqReportTargetGroupSuffix
    L"Время прерываний и DPC по процессорам",  // IrqHeadingCore
    L"Процессор", L"Прерывания", L"DPC", L"Диапазон DPC", L"Группа",  // IrqCol*
    L"Устройства PCI",                   // IrqHeadingDevices
    L"Устройство", L"Лимит сообщений", L"Политика", L"Цель Windows",  // IrqColDevice..IrqColWindowsTarget
    L"CPU ",                             // IrqCellCpuPrefix
    L"не измерено",                      // IrqCellNotMeasured
    L"в группе игры",                    // IrqCellInGroup
    L"ISR ",                             // IrqCellIsrPrefix
    L"DPC ",                             // IrqCellDpcPrefix
    L"Копировать измерения",             // IrqCopyCaption
    L"Скопировано",                      // IrqCopied
    L"Буфер обмена недоступен",          // IrqClipboardRefused
    L" без ядра 0, перемещено экстремальным игровым режимом",  // IrqExtremeGroupSuffix
    L"Game Optimizer - Прерывания и DPC",  // IrqWindowTitle

    // ---- gpuwindow.cpp + gpu_rows.h ------------------------------------------
    L"Windows: энергосбережение",        // GpuNameWindowsPowerSaving
    L"Windows: высокая производительность",  // GpuNameWindowsHighPerformance
    L"не удалось прочитать",             // GpuNameUnreadable
    L"потеряло назначение GPU при обновлении",  // GpuRowNoteLost
    L" — было на ",                      // GpuRowNoteWasOnPrefix
    L"Основной GPU: ",                   // GpuMainGpuPrefix
    L" (основной GPU)",                  // GpuMainGpuSuffix
    L"другой GPU",                       // GpuAnotherGpu
    L"   (игра из ваших профилей)",      // GpuTagProfileGame
    L"   (Windows или исключено — не перемещается автоматически)",  // GpuTagSystem
    L"Назначить отмеченные приложения на:",  // GpuAssignLabel
    L"Назначить",                        // GpuBtnAssign
    L"Назад",                            // GpuBtnBack
    L"его автоматический выбор больше не безопасен после повторного чтения настроек GPU Windows; "
    L"проверьте строку и отметьте её вручную, чтобы изменить",  // GpuRefuseAutoUnsafe
    L"Ничего не изменено.\r\n\r\nGPU, указанный рядом с «Назначить отмеченные приложения на», не удалось "
    L"подтвердить. Выберите GPU снова, затем снова отметьте приложения.",  // GpuMsgTargetLost
    L"\r\n    и ещё %s — все они есть в GameOptimizer.log",  // GpuListedMoreFmt
    L"назначение GPU оставлено без изменений: ",  // GpuCudaLeftInPlacePrefix
    L"не пробовалось: настройки NVIDIA не удалось завершить для предыдущего приложения",  // GpuCudaNotFinished
    L"настройка CUDA удалена, но запись о ней не удалось обновить",  // GpuCudaTakenOutRecordFailed
    L"настройка CUDA возвращена, но запись о ней не удалось обновить",  // GpuCudaPutBackRecordFailed
    L"назначение GPU оставлено без изменений, потому что не удалось вернуть выбор GPU для CUDA",  // GpuCudaLeftBecauseNotPutBack
    L"настройка CUDA не изменена, но запись всё ещё указывает на неё; «Снять назначение» сообщит "
    L"об этом как об изменении, сделанном кем-то другим",  // GpuCudaNotChangedRecordStillNames
    L"изменено, но прежнее значение не удалось добавить в файл восстановления",  // GpuChangedUnrecorded
    L"не пробовалось: файл восстановления не удалось запустить",  // GpuRefuseRestoreNotStarted
    L"Ничего не изменено.\r\n\r\nФайл восстановления не удалось запустить в %s, а без него ничего не "
    L"записывается.\r\n\r\nНе пробовалось:",  // GpuMsgRestoreNotStartedFmt
    L"Не записано:",                     // GpuHeadingNotWritten
    L"Не удалено:",                      // GpuHeadingNotRemoved
    L"Нечего удалять, ничего не записано:",  // GpuHeadingNothingToRemove
    L"Собственная настройка GPU Windows уже была задана, ничего не записано:",  // GpuHeadingAlreadySet
    L"Записано, но не подтверждено:",    // GpuHeadingWrittenUnconfirmed
    L"Изменено, но не подтверждено:",    // GpuHeadingChangedUnconfirmed
    L"Не пробовалось:",                  // GpuHeadingNotTried
    L"\r\n\r\nПриложение, чья настройка GPU или право на автоматический выбор изменились, снято с отметки, "
    L"а список будет прочитан заново после закрытия этого сообщения. Отметьте его снова, чтобы изменить.",  // GpuChangedListedOne
    L"\r\n\r\nПриложения, чьи настройки GPU или право на автоматический выбор изменились, сняты с отметки, "
    L"а список будет прочитан заново после закрытия этого сообщения. Отметьте нужное снова, чтобы изменить.",  // GpuChangedListedMany
    L"%s из %s назначено на %s.",        // GpuMsgAssignedFmt
    L"%s из %s назначения снято.",       // GpuMsgRemovedOne
    L"%s из %s назначений снято.",       // GpuMsgRemovedMany
    L"\r\n\r\nПерезапустите эти приложения, чтобы изменение вступило в силу. Запущенное приложение "
    L"сохраняет GPU, с которым оно стартовало.",  // GpuRestartApps
    L" То же верно и для выбора GPU для CUDA: NVIDIA читает его также при запуске приложения.",  // GpuRestartCuda
    L"\r\n\r\nЭти приложения вернутся к выбору GPU по умолчанию Windows при следующем запуске.",  // GpuRemoveReturnDefault
    L"не удалось прочитать графические адаптеры",  // GpuErrAdaptersUnreadable
    L"Некоторые приложения остались неотмеченными, потому что не удалось прочитать настройку GPU другой "
    L"версии. Авто-назначение GPU для игр также не трогает привязку к основному GPU. Просмотрите приложения "
    L"и отметьте их вручную, чтобы изменить.",  // GpuNothingToMovePossiblePins
    L"Каждое приложение, которое можно переместить, уже назначено на этот GPU или привязано к основному "
    L"GPU. Авто-назначение GPU для игр оставляет приложения, привязанные к основному GPU, на месте.",  // GpuNothingToMovePinned
    L"1 приложение потеряло назначение GPU после обновления. Оно указано первым, выделено янтарным — "
    L"отметьте его и нажмите «Назначить», чтобы поместить его на GPU, выбранный выше.",  // GpuIsolateDriftedOne
    L"%s приложений потеряли свои назначения GPU после обновления. Они указаны первыми, выделены "
    L"янтарным — отметьте их и нажмите «Назначить», чтобы поместить их на GPU, выбранный выше.",  // GpuIsolateDriftedManyFmt
    L"1 фоновое приложение можно переместить на GPU, выбранный выше.",  // GpuIsolateMovableOne
    L"%s фоновых приложений можно переместить на GPU, выбранный выше.",  // GpuIsolateMovableManyFmt
    L"Удаление ",                        // GpuRunRemoving
    L"Назначение ",                      // GpuRunAssigning
    L" из ",                             // GpuRunOf
    L" Настройки NVIDIA сохраняются один раз для каждого приложения, поэтому это занимает некоторое время.",  // GpuRunCudaNotice
    L"1 приложение потеряло назначение GPU после обновления. Выберите GPU выше, чтобы назначить его снова.",  // GpuLostCanChooseOne
    L"%s приложений потеряли назначение GPU после обновления. Выберите GPU выше, чтобы назначить их снова.",  // GpuLostCanChooseManyFmt
    L"1 приложение потеряло назначение GPU после обновления. Сейчас нет доступного GPU, чтобы назначить его.",  // GpuLostNoGpuOne
    L"%s приложений потеряли назначение GPU после обновления. Сейчас нет доступного GPU, чтобы назначить их.",  // GpuLostNoGpuManyFmt
    L"не назначено",                     // GpuRowNotAssigned
    L"неизвестный GPU",                  // GpuRowUnknownGpu
    L" -> выполняется на ",              // GpuRowRunningOnSuffix

    // ---- gpu_edit.h ----------------------------------------------------------
    L" (ошибка %s)",                     // GpuEditErrorSuffixFmt
    L"значение изменилось после чтения, поэтому оно оставлено без изменений",  // GpuEditRefusedChanged
    L"не удалось прочитать повторно, чтобы убедиться, что ничего не изменилось, поэтому оно оставлено без изменений",  // GpuEditRefusedCheckUnreadable
    L"Windows отменил изменение (ошибка 6704) — скорее всего, другая программа одновременно изменила "
    L"настройки GPU Windows — поэтому оно оставлено без изменений",  // GpuEditRefusedNotCommitted6704
    L"Windows не завершил изменение%s, поэтому оно оставлено без изменений",  // GpuEditRefusedNotCommittedFmt
    L"Windows не удалось запустить защищённое изменение%s, поэтому оно оставлено без изменений",  // GpuEditRefusedUnavailableFmt
    L"другая версия приложения теперь может быть привязана к основному GPU, либо не удалось снова "
    L"прочитать все настройки GPU Windows, поэтому оно оставлено без изменений; отметьте его вручную, "
    L"чтобы всё равно изменить",          // GpuEditRefusedNoLongerAllowed
    L"Windows отклонил изменение%s, поэтому оно оставлено без изменений",  // GpuEditRefusedDefaultFmt
    L"не пробовалось: файл восстановления не смог записать изменение перед этим, поэтому больше ничего "
    L"не изменено",                       // GpuEditStopRestore
    L"у него нет назначения GPU для удаления, поэтому ничего не записано",  // GpuEditNoAssignmentToRemove
    L"у него уже есть точно такая настройка, поэтому ничего не записано",  // GpuEditAlreadyExactly
    L"изменено, но не удалось прочитать обратно",  // GpuEditChangedUnreadableBack
    L"изменено, но обратно читается другое значение",  // GpuEditChangedDifferentBack
    L"не пробовалось: для предыдущего приложения выбор GPU для CUDA был изменён и не мог быть "
    L"возвращён, поэтому больше ничего не изменено",  // GpuEditStopCudaNotPutBack
    L"текущее значение не удалось прочитать, поэтому оно оставлено без изменений",  // GpuEditRefusedPrepareUnreadable
    L"настройка GPU изменилась после показа списка, поэтому оно оставлено без изменений",  // GpuEditRefusedPrepareChanged
    L"текущее значение имеет форму, которую это средство не редактирует, поэтому оно оставлено без изменений",  // GpuEditRefusedPrepareNotEditable
    L"Предыдущее изменение GPU оставило свою запись: Game Optimizer был остановлен во время записи или "
    L"не смог удалить запись после её завершения.",  // GpuEditNoticeOne
    L"Более ранние изменения GPU оставили свои записи (всего %s): Game Optimizer был остановлен во "
    L"время записи или не смог удалить запись после завершения изменения.",  // GpuEditNoticeManyFmt
    L"Его файл восстановления перечисляет изменённое — откройте его, чтобы вернуть те значения:",  // GpuEditNoticeRestoreLists
    L"Приложение, изменённое непосредственно перед остановкой, может отсутствовать в этом файле; его "
    L"прежнее значение находится в:",      // GpuEditNoticeMissingFromFile
    L"Он оставил файл восстановления, целостность которого не удалось проверить, поэтому не открывайте его:",  // GpuEditNoticeUncheckedRestore
    L"Прежнее значение каждого приложения, которое планировалось изменить, находится в:",  // GpuEditNoticePreviousValueEvery
    L"Он не записал файл восстановления, поэтому, скорее всего, ничего не изменено. Если приложение было "
    L"изменено непосредственно перед остановкой, его прежнее значение находится в:",  // GpuEditNoticeNoRestore
    L"и ещё %s в той же папке.",          // GpuEditNoticeMoreFmt
    L"Файл .pending не является файлом восстановления и не может быть импортирован: он также перечисляет "
    L"приложения, которые никогда не изменялись — не переименовывайте его и не превращайте в файл "
    L"восстановления. Не открывайте более старый файл восстановления из той же папки для отмены. Удаляйте "
    L"каждый файл .pending, когда он больше не нужен.",  // GpuEditNoticePendingExplained
    L"\r\n\r\nПрежние значения изменённых приложений сохранены в:\r\n    %s"
    L"\r\nОткрытие этого файла вернёт значения, бывшие до этого изменения.",  // GpuEditRestoreSavedFmt
    L"\r\n\r\nОтсутствует в этом файле, поэтому после этого больше ничего не изменено:",  // GpuEditRestoreMissingFmt
    L"\r\n\r\nФайл восстановления записать не удалось, поэтому после этого больше ничего не изменено:",  // GpuEditRestoreNoFileFmt
    L"\r\n\r\nЗапись каждого запланированного значения сохранена в:\r\n    %s",  // GpuEditRestoreKeptAtFmt
    L"\r\nЕго нельзя открыть как файл восстановления; прежнее значение каждого приложения, названного "
    L"чуть выше, находится в нём.",       // GpuEditRestoreCannotOpenPrev
    L"\r\nЕго нельзя открыть как файл восстановления. Удалите его, когда он больше не нужен.",  // GpuEditRestoreCannotOpenDelete
    L"Назначить %s приложение на %s?",    // GpuEditAssignConfirmOneFmt
    L"Назначить %s приложений на %s?",    // GpuEditAssignConfirmManyFmt
    L"Это запишет собственную настройку GPU Windows для каждого приложения, у которого её ещё нет, и "
    L"сохранит прежнее значение каждого изменённого приложения в файл восстановления. Изменение вступит "
    L"в силу при следующем запуске каждого приложения. Позже «Снять назначение» вернёт приложение к "
    L"выбору GPU по умолчанию Windows.",  // GpuEditAssignExplain
    L"%s — основной GPU, на котором работают ваши игры: эти приложения будут делить его с ними.",  // GpuEditAssignMainGpuFmt
    L"%s — встроенный GPU. Некоторые приложения могут перегрузить его — например, браузер с 3D-моделью — "
    L"и работать медленно.",              // GpuEditAssignIntegratedFmt
    L"У %s из них уже есть другая настройка GPU; она будет заменена.",  // GpuEditAssignReplacingOneFmt
    L"У %s из них уже есть другая настройка GPU; они будут заменены.",  // GpuEditAssignReplacingManyFmt
    L"Снять назначение GPU с %s приложения?",  // GpuEditRemoveConfirmOneFmt
    L"Снять назначение GPU с %s приложений?",  // GpuEditRemoveConfirmManyFmt
    L"Каждое вернётся к выбору GPU по умолчанию Windows при следующем запуске, а прежнее значение "
    L"каждого изменённого приложения будет сохранено в файле восстановления. Отмеченные приложения без "
    L"назначения не затрагиваются.",      // GpuEditRemoveExplain

    // ---- gpu_cuda.h ----------------------------------------------------------
    L"на этом компьютере нет драйвера NVIDIA, который можно спросить",  // CudaNoNvidiaDriver
    L"драйвер NVIDIA не перечисляет эту видеокарту",  // CudaNoNvidiaGpuForKey
    L"две видеокарты NVIDIA сообщают один и тот же id, поэтому их нельзя различить",  // CudaAmbiguousIdenticalCards
    L"драйвер NVIDIA не дал имени для другой видеокарты",  // CudaNoIdForGpu
    L"драйвер NVIDIA дал больше одного имени для другой видеокарты",  // CudaSeveralIdsForGpu
    L"видеокарт NVIDIA больше двух, а это средство пока не умеет с ними работать",  // CudaSeveralToExclude
    L"не удалось открыть собственные настройки NVIDIA",  // CudaSessionRefused
    L"NVIDIA уже хранит запись настроек для программы с таким именем файла, и эту запись не удалось "
    L"назвать, поэтому задайте выбор GPU для CUDA в Панели управления NVIDIA",  // CudaNameAlreadyInUse
    L"запись настроек NVIDIA уже носит имя, которое Game Optimizer даёт своей, и у Game Optimizer нет "
    L"записи о её создании",              // CudaProfileNameTaken
    L"запись настроек NVIDIA для него создать не удалось",  // CudaProfileNotCreated
    L"этот драйвер NVIDIA не предлагает способа снова удалить запись настроек, поэтому Game Optimizer "
    L"её не создавал",                    // CudaNoWayToUndo
    L"этот драйвер NVIDIA не предлагает способа перечислить настройки в записи, поэтому Game Optimizer "
    L"никогда не смог бы безопасно удалить её снова и не стал её создавать",  // CudaNoWayToListSettings
    L"NVIDIA отклонил изменение",         // CudaSettingNotWritten
    L"запись настроек NVIDIA для него содержит и другие настройки, и NVIDIA отказался удалять из неё "
    L"собственную настройку CUDA от Game Optimizer",  // CudaSettingNotRemoved
    L"драйвер NVIDIA не стал перечислять настройки в своей записи для него, поэтому Game Optimizer не "
    L"смог определить, удалит ли удаление этой записи чужие настройки",  // CudaSettingsUnknown
    L"запись настроек NVIDIA для него не содержит собственную настройку CUDA от Game Optimizer — "
    L"прочитанное обратно значение берётся из общих настроек NVIDIA — поэтому запись оставлена точно "
    L"как есть",                          // CudaSettingNotOurs
    L"не удалось сохранить собственные настройки NVIDIA",  // CudaNotSaved
    L"драйвер NVIDIA не стал сообщать, какой GPU CUDA использует для него сейчас",  // CudaCouldNotRead
    L"драйвер NVIDIA не стал сообщать, есть ли у него уже собственные настройки для него",  // CudaCouldNotLookUp
    L"драйвер NVIDIA не стал перечислять все программы, которые используют его настройки",  // CudaMembershipUnknown
    L"не удалось прочитать заметку о том, что изменил Game Optimizer",  // CudaRecordUnreadable
    L"заметка о том, что изменил Game Optimizer, повреждена",  // CudaRecordUnusable
    L"NVIDIA теперь хранит настройки под другой записью, не той, что указана в заметке",  // CudaRecordedProfileChanged
    L"с тех пор что-то ещё изменило выбор GPU для CUDA для него, поэтому оно оставлено без изменений",  // CudaChangedSinceWritten
    L"запись настроек NVIDIA, созданную Game Optimizer для него, не удалось снова удалить",  // CudaProfileNotRemoved
    L"заметку Game Optimizer для него не удалось записать, поэтому выбор GPU для CUDA оставлен как был",  // CudaNotRecorded
    L"NVIDIA сохранил изменение, но обратно оно не прочиталось",  // CudaNotConfirmed
    L"выбор GPU для CUDA был изменён для него, и изменение не удалось отменить",  // CudaNotUndone
    L"NVIDIA хранит выбор GPU для CUDA для него в собственной записи настроек \"%s\"",  // CudaManagesBaseFmt
    L", о создании которой у Game Optimizer нет записи",  // CudaManagesNoRecord
    L", которая также охватывает 1 другую программу",  // CudaManagesOneOther
    L", которая также охватывает %s других программ",  // CudaManagesManyOtherFmt
    L", поэтому Game Optimizer не трогал её; задайте эту запись в Панели управления NVIDIA",  // CudaManagesSuffix
    L"NVIDIA уже хранит выбор GPU для CUDA для программы с таким именем файла в собственной записи "
    L"настроек \"%s\"",                   // CudaNameInUseBaseFmt
    L"драйвер NVIDIA не стал перечислять все программы, использующие его запись настроек \"%s\", "
    L"поэтому Game Optimizer не трогал её; задайте эту запись в Панели управления NVIDIA",  // CudaMembershipLineFmt
    L"NVIDIA всё ещё хранит запись настроек с именем \"%s\" для него, о создании которой у Game "
    L"Optimizer нет заметки, поэтому Game Optimizer не трогал её, а назначение GPU всё равно было "
    L"снято; задайте или удалите эту запись в Панели управления NVIDIA",  // CudaOrphanLineFmt
    L" — Game Optimizer хранит её как %s в %s, а файл с именем gpu-cuda-before-*.txt в этой папке "
    L"считается заметкой, которую он не может прочитать; перенесите любой файл gpu-cuda-before-*.txt "
    L"из этой папки, оставьте %s на месте и повторите попытку",  // CudaRecordPlaceFmt
    L"Это также просит NVIDIA использовать %s для работы CUDA у тех из них, которые используют CUDA. "
    L"Game Optimizer делает это только через собственную запись настроек, поэтому программа, для "
    L"которой NVIDIA уже хранит свои настройки — Chrome, Edge и другие — остаётся на усмотрение Панели "
    L"управления NVIDIA. В результате будет указано, какие из них изменились.",  // CudaConfirmLineFmt
    L"Ничего не удаляется: %s. Game Optimizer не снимает назначение GPU, пока созданная им запись "
    L"настроек NVIDIA должна остаться, потому что это лишило бы способа вернуть всё обратно. Повторите "
    L"попытку, когда это станет возможно.",  // CudaRestoreBlockedFmt
    L"Это также удаляет запись настроек NVIDIA, созданную Game Optimizer для %s из них, поэтому выбор "
    L"GPU для CUDA вернётся к прежнему. В результате будет указано, какие из них изменились.",  // CudaRestoreConfirmFmt
    L" Game Optimizer делает это независимо от того, установлен ли флажок «Также задавать, какой GPU "
    L"использует CUDA», чтобы созданное им изменение всегда можно было отменить.",  // CudaRestoreSettingOff
    L"\r\n\r\nВыбор GPU для CUDA не был изменён ни для одного из них: %s.",  // CudaApplyWholeFmt
    L"\r\n\r\n%s из них будут использовать %s и для CUDA.",  // CudaApplyChangedFmt
    L"\r\n\r\n%s уже использовали его для CUDA, поэтому туда ничего не записано.",  // CudaApplyAlreadyOneFmt
    L"\r\n\r\n%s уже использовали его для CUDA, поэтому для них ничего не записано.",  // CudaApplyAlreadyManyFmt
    L"\r\n\r\nВыбор GPU для CUDA был изменён и НЕ смог быть возвращён для:%s"
    L"\r\nПосле этого ничего не пробовалось — ни для настройки GPU, ни для CUDA.",  // CudaUnresolvedHeadFmt
    L" Созданное Game Optimizer для каждого из них находится в:\r\n    %s"
    L"\r\n«Снять назначение» читает этот файл и может повторить попытку.",  // CudaUnresolvedRecordFmt
    L"\r\n\r\nВыбор GPU для CUDA не был изменён для:%s",  // CudaApplyRefusedFmt
    L"\r\n\r\nЗаписи настроек NVIDIA, созданные Game Optimizer, перечислены в:\r\n    %s"
    L"\r\n«Снять назначение» читает этот файл и снова удаляет их.",  // CudaApplyRecordFmt
    L"\r\n\r\nВыбор GPU для CUDA не был возвращён ни для одного из них: %s, поэтому назначение GPU "
    L"также не было снято.",              // CudaRemoveWholeFmt
    L"\r\n\r\nВыбор GPU для CUDA был возвращён для %s из них.",  // CudaRemoveChangedFmt
    L"\r\n\r\n%s из них больше не имеет собственных настроек NVIDIA, поэтому возвращать было нечего.",  // CudaRemoveAlreadyOneFmt
    L"\r\n\r\n%s из них больше не имеют собственных настроек NVIDIA, поэтому возвращать было нечего.",  // CudaRemoveAlreadyManyFmt
    L"\r\n\r\n%s из них имели другие настройки NVIDIA в той же записи, поэтому из неё была удалена "
    L"только собственная настройка CUDA от Game Optimizer, а сама запись осталась. Game Optimizer "
    L"по-прежнему отмечает эту запись как созданную им, поэтому повторное назначение этого приложения "
    L"может использовать её.",           // CudaRemoveKeptEntryOneFmt
    L"\r\n\r\n%s из них имели другие настройки NVIDIA в той же записи, поэтому из каждой была удалена "
    L"только собственная настройка CUDA от Game Optimizer, а сами записи остались. Game Optimizer "
    L"по-прежнему отмечает эти записи как созданные им, поэтому повторное назначение этих приложений "
    L"может использовать их.",            // CudaRemoveKeptEntryManyFmt
    L"\r\n\r\n%s из них уже не имели ничего от Game Optimizer в своей записи настроек NVIDIA, поэтому "
    L"возвращать было нечего, а запись осталась без изменений.",  // CudaRemoveNothingOfOursOneFmt
    L"\r\n\r\n%s из них уже не имели ничего от Game Optimizer в своих записях настроек NVIDIA, поэтому "
    L"возвращать было нечего, а записи остались без изменений.",  // CudaRemoveNothingOfOursManyFmt
    L"\r\n\r\n%s из них никогда не меняли выбор GPU для CUDA здесь, поэтому возвращать было нечего.",  // CudaRemoveNoRecordFmt
    L"\r\n\r\nУ Game Optimizer нет заметки об изменении выбора GPU для CUDA для приложений ниже, а "
    L"NVIDIA всё ещё хранит запись настроек с именем Game Optimizer для каждого из них. С этими "
    L"записями ничего не сделано:%s",     // CudaRemoveOrphanFmt
    L"\r\n\r\nВыбор GPU для CUDA не был возвращён для приложений ниже, поэтому их назначение GPU "
    L"оставлено на месте, и «Снять назначение» может повторить попытку:%s",  // CudaRemoveRefusedFmt
    L"\r\n\r\nВозвращено, но запись об этом не удалось обновить, поэтому «Снять назначение» может "
    L"попробовать их снова:%s",           // CudaRemoveUnrecordedFmt

    // sentinel
    nullptr,
};

}  // namespace

Lang g_lang = Lang::English;

Lang CurrentLanguage() {
    return g_lang;
}

void SetLanguage(Lang lang) {
    g_lang = lang;
}

Lang DetectSystemLanguage() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    if (::GetUserDefaultLocaleName(name, ARRAYSIZE(name)) > 0) {
        if (name[0] == L'r' && name[1] == L'u') return Lang::Russian;
    }
    return Lang::English;
}

const wchar_t* LangName(Lang lang) {
    switch (lang) {
        case Lang::Russian: return L"Русский";
        default:            return L"English";
    }
}

const wchar_t* L(StringId id) {
    const size_t i = static_cast<size_t>(id);
    const wchar_t* ru = kRu[i];
    if (g_lang == Lang::Russian && ru != nullptr && ru[0] != L'\0')
        return ru;
    return kEn[i];
}

}  // namespace cd
